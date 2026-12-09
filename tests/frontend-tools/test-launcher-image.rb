#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of image manifests, cm2-launcher image-seal and runs on a sealed image
# (design-frontend.md sections 5.4, 6.7, 6.8 and 7.1):
#
# - the manifest's parser: what its writer produces round-trips; a corpus
#   of refusals, each naming its rule; the tag checked before any value
#   is read, under the label "cm2 image manifest" only; a foreign
#   manifest written again under this key keeps every byte before its
#   tag line; and a property test over mutated manifests, which are
#   refused with ManifestRefused or read back as exactly the writer's
#   text;
# - cm2-launcher image-seal through the launcher with the fake cm2-emu:
#   the seal's values and tag, the key it creates, the exact modes under
#   umask 077, a missing key's directories under umask 277, and its
#   refusals (a manifest that exists, even as a dangling link, an image
#   header that names a backing file or sets the data file bit, an unsafe
#   key, an image or directory others can write, a directory that is not
#   private, an image that is a symbolic link, a busy session, a session
#   clock of 2^31); adoption, which rewrites only the tag and replaces a
#   linked manifest rather than writing through it; and a seal or an
#   adoption cancelled during the manifest's flush, which leaves the image
#   directory as it was;
# - cm2-launcher run -g and sessions on an image, against the fake
#   cm2-emu, QEMU and qemu-img: the clock base taken from guest-clock-end,
#   the overlay, its mode under umask 277 and its removal after a failure
#   or a signal, QEMU's vector, a batch run with the guest network, whose
#   guest files and identity are a run's without it, the refusal of -O
#   with -N, an image directory reached through a link, and every refusal
#   before QEMU starts (a tampered tag, a tampered image byte, another
#   user's key, no key, no manifest, other guest files, a header that
#   names another file, a session whose image changed, an image or a
#   session disk that is a symbolic link or that others can write, a clock
#   within a day of 2038), with what each leaves of a session; a foreign
#   tag or a damaged image refused before a configuration the guest files
#   cannot describe; and a blank-disk run on such a configuration;
# - with CM2_QEMU naming a cm2-qemu installation, a batch run and a
#   session on a sealed image with the real QEMU, at the firmware prompt;
#   skipped, with a message, when it is unset.
#
#     ruby tests/frontend-tools/test-launcher-image.rb

require_relative "launcher-support"
require_relative "qcow2-layers"
require "openssl"
require "cm2fe/guest_config"
require "cm2fe/host"
require "cm2fe/image"
require "cm2fe/image_seal"
require "cm2fe/session"
require "stringio"

Image = Cm2fe::Image

KEY = (0..31).to_a.pack("C*").freeze
OTHER_KEY = (32..63).to_a.pack("C*").freeze
LABEL = "cm2 image manifest"

# The worked example's clock of design-frontend.md section 6.7.
CLOCK_END_S = 802_010_000
CLOCK_END_RTC = "base=1995-06-01T12:33:20,clock=vm"

SHIPPED_HOSTNAME = "cmfe"
SHIPPED_SETTINGS = File.readlines(SHIPPED_CONFIG).grep(/\Amachine\./)
                       .map do |line|
  key, value = line.split
  [key.delete_prefix("machine."), value]
end
SHIPPED_GUEST_CONFIG = Cm2fe::GuestConfig.generate(SHIPPED_SETTINGS,
                                                   SHIPPED_HOSTNAME).sha256

# The tag as the format defines it, computed here with OpenSSL itself
# rather than through the key module: HMAC-SHA-256 under key of the
# label, a NUL byte and the bytes before the tag line.
def oracle_tag(key, tagged, label: LABEL)
  OpenSSL::HMAC.hexdigest("SHA256", key, "#{label}\0#{tagged}")
end

def manifest_body(image_sha256: "1" * 64, guest_config_sha256: "2" * 64,
                  clock: CLOCK_END_S.to_s)
  "cm2-image 1\nimage-sha256 #{image_sha256}\n" \
    "guest-config-sha256 #{guest_config_sha256}\nguest-clock-end #{clock}\n"
end

def tagged_manifest(body, key = KEY)
  "#{body}tag #{oracle_tag(key, body)}\n"
end

SAMPLE = Image::Manifest.new(image_sha256: "1" * 64,
                             guest_config_sha256: "2" * 64,
                             guest_clock_end_s: CLOCK_END_S)

def sample_with_clock(clock_s)
  SAMPLE.dup.tap { |manifest| manifest.guest_clock_end_s = clock_s }
end

# text with the last hex digit of its tag line changed.
def flip_last_tag_digit(text)
  text.sub(/(\h)\n\z/) { "#{Regexp.last_match(1) == '0' ? '1' : '0'}\n" }
end

def manifest_refusal(text, key = KEY)
  Image.verify_manifest(text, key)
  nil
rescue Image::ManifestRefused => e
  e
end

# ---- The parser ---------------------------------------------------------

written = Image.manifest_text(SAMPLE, KEY)
check("the writer's text is the format's, tagged as the oracle tags it",
      written == tagged_manifest(manifest_body), written)
check("a written manifest verifies and reads back its values",
      Image.verify_manifest(written, KEY) == SAMPLE)
check("it reads back without its tag checked too",
      Image.parse_unverified_manifest(written) == SAMPLE)
check("the clock may be 0 and 2^31 - 1",
      [0, (1 << 31) - 1].all? do |clock|
        values = sample_with_clock(clock)
        Image.verify_manifest(Image.manifest_text(values, KEY), KEY) == values
      end)
check("the writer refuses a clock the format cannot hold",
      raised(ArgumentError) do
        Image.manifest_text(sample_with_clock(1 << 31), KEY)
      end)

body = manifest_body
lines = body.lines
VALUE_CORPUS = {
  "another version line" =>
    [body.sub("cm2-image 1", "cm2-image 2"), "line 1 is not"],
  "a missing key" => [lines.values_at(0, 1, 3).join, "3 lines"],
  "keys out of order" => [lines.values_at(0, 2, 1, 3).join, "line 2 is not"],
  "a key twice" => [lines.values_at(0, 1, 1, 2, 3).join, "5 lines"],
  "an unknown line" => ["#{body}comment x\n", "5 lines"],
  "an empty line" => ["#{body}\n", "5 lines"],
  "uppercase hex" =>
    [manifest_body(image_sha256: "A" * 64), "image-sha256 is not"],
  "63 hex digits" =>
    [manifest_body(guest_config_sha256: "2" * 63), "guest-config-sha256 is"],
  "two spaces after a key" =>
    [body.sub("image-sha256 ", "image-sha256  "), "image-sha256 is not"],
  "a key without its value" =>
    [body.sub("guest-clock-end #{CLOCK_END_S}", "guest-clock-end"),
     "line 4 is not"],
  "a clock with a leading zero" =>
    [manifest_body(clock: "0#{CLOCK_END_S}"), "guest-clock-end is not"],
  "a clock of 2^31" =>
    [manifest_body(clock: (1 << 31).to_s), "guest-clock-end is not"],
  "a negative clock" => [manifest_body(clock: "-1"), "guest-clock-end is not"],
  "a clock of eleven digits" =>
    [manifest_body(clock: "10000000000"), "guest-clock-end is not"],
  "an empty clock" => [manifest_body(clock: ""), "guest-clock-end is not"]
}.freeze
VALUE_CORPUS.each do |name, (bad_body, rule)|
  refusal = manifest_refusal(tagged_manifest(bad_body))
  check("a manifest with #{name}, correctly tagged, is refused, naming " \
        "the rule",
        refusal && !refusal.is_a?(Image::ForeignTag) &&
        refusal.message.include?(rule),
        refusal&.message)
end

STRUCTURE_CORPUS = {
  "CRLF line endings" =>
    [tagged_manifest(body).gsub("\n", "\r\n"), "byte 0x0d"],
  "a NUL byte" => [tagged_manifest(body.sub("cm2", "c\0m2")), "byte 0x00"],
  "a byte above 0x7e" =>
    [tagged_manifest(body.sub("cm2", "cm\xc3\xa92".b)), "byte 0xc3"],
  "a tab" => [tagged_manifest(body.sub("image-sha256 ", "image-sha256\t")),
              "line 2 holds the byte 0x09"],
  "no final line feed" => [tagged_manifest(body).chomp, "line feed"],
  "nothing at all" => ["", "line feed"],
  "a lone line feed" => ["\n", "last line is not"],
  "more than 4096 bytes" =>
    [tagged_manifest(body + ("x" * 4096) + "\n"), "more than 4096"],
  "no tag line" => [body, "last line is not"],
  "an uppercase tag" => [tagged_manifest(body).sub(/tag (\h+)/) do
    "tag #{Regexp.last_match(1).upcase}"
  end, "last line is not"],
  "a 63-digit tag" =>
    [tagged_manifest(body).sub(/\h\n\z/, "\n"), "last line is not"],
  "a line after the tag" =>
    ["#{tagged_manifest(body)}guest-clock-end 1\n", "last line is not"]
}.freeze
STRUCTURE_CORPUS.each do |name, (text, rule)|
  refusal = manifest_refusal(text)
  check("a manifest with #{name} is refused before its tag is checked",
        refusal && !refusal.is_a?(Image::ForeignTag) &&
        refusal.message.include?(rule),
        refusal&.message)
end

valid = tagged_manifest(body)
TAG_CORPUS = {
  "a value changed after tagging" =>
    valid.sub("guest-clock-end #{CLOCK_END_S}",
              "guest-clock-end #{CLOCK_END_S + 1}"),
  "the tag's last digit changed" => flip_last_tag_digit(valid),
  "a tag under another key" => tagged_manifest(body, OTHER_KEY),
  "a tag without the label" =>
    "#{body}tag #{OpenSSL::HMAC.hexdigest('SHA256', KEY, body)}\n",
  "a tag under the snapshot label" =>
    "#{body}tag #{oracle_tag(KEY, body, label: 'cm2 snapshot')}\n"
}.freeze
TAG_CORPUS.each do |name, text|
  refusal = manifest_refusal(text)
  check("a manifest with #{name} is refused by its tag",
        refusal.is_a?(Image::ForeignTag) &&
        refusal.message.include?("cm2-launcher image-seal -a"),
        refusal&.message)
end

bad_clock = tagged_manifest(manifest_body(clock: "99999999999"), OTHER_KEY)
refusal = manifest_refusal(bad_clock, KEY)
check("the tag is checked before any value is read: a bad value under " \
      "another key is refused by its tag",
      refusal.is_a?(Image::ForeignTag), refusal&.message)
refusal = manifest_refusal(bad_clock, OTHER_KEY)
check("the same manifest under its own key is refused by its value",
      refusal && !refusal.is_a?(Image::ForeignTag) &&
      refusal.message.include?("guest-clock-end"),
      refusal&.message)

# Adoption writes the manifest again from the values it read, unverified,
# so the bytes before the tag line must come back unchanged.
foreign = tagged_manifest(body, OTHER_KEY)
retagged = Image.manifest_text(Image.parse_unverified_manifest(foreign), KEY)
check("a foreign manifest's values, written again, keep every byte before " \
      "the tag line and are tagged anew",
      retagged == valid && retagged.start_with?(body) &&
      Image.verify_manifest(retagged, KEY) == SAMPLE &&
      manifest_refusal(retagged, OTHER_KEY).is_a?(Image::ForeignTag))
check("reading without the tag still refuses a manifest that breaks the " \
      "format",
      raised(Image::ManifestRefused) do
        Image.parse_unverified_manifest(
          tagged_manifest(manifest_body(clock: "x"))
        )
      end)

# Mutated manifests: bytes flipped, cut, appended or inserted. Each is
# refused with ManifestRefused, never another exception; one that reads
# back unverified is the writer's text for its values, since the format
# has one spelling of each value.
random = Random.new(1729)
mutation_failures = []
2000.times do |round|
  text = valid.b.dup
  case round % 4
  when 0
    text.setbyte(random.rand(text.bytesize), random.rand(256))
  when 1
    text = text.byteslice(0, random.rand(text.bytesize))
  when 2
    text << random.bytes(random.rand(1..8))
  else
    text.insert(random.rand(text.bytesize), random.bytes(random.rand(1..4)))
  end
  begin
    parsed = Image.parse_unverified_manifest(text)
    tagged_bytes = text.byteslice(0, text.rindex("tag "))
    unless Image.manifest_text(parsed, KEY).start_with?(tagged_bytes)
      mutation_failures << [:accepted, text]
    end
  rescue Image::ManifestRefused
    nil
  rescue StandardError => e
    mutation_failures << [e.class, text]
  end
end
check("2000 mutated manifests are refused or read back as the writer's text",
      mutation_failures.empty?, mutation_failures.first(3).inspect)

refusal = raised(Cm2fe::Session::Refused) do
  Cm2fe::Session.record_on_image("/images/a\nb", "1" * 64, CLOCK_END_S)
end
check("a session on an image refuses an image directory path holding a " \
      "control byte",
      refusal&.message&.include?("control byte"), refusal&.message)

# ---- The image's hash and header ---------------------------------------

def image_bytes(header = CREATED_HEADER)
  header.b.ljust(8192, "\0")
end

def with_backing_name(header)
  header.b.dup.tap { |bytes| bytes[8, 8] = [0x200].pack("Q>") }
end

def with_data_file_bit(header)
  header.b.dup.tap { |bytes| bytes[72, 8] = [1 << 2].pack("Q>") }
end

Dir.mktmpdir("cm2-li", SCRATCH_PARENT) do |scratch|
  path = File.join(scratch, "image.qcow2")
  File.binwrite(path, image_bytes)
  sha256, virtual_size = Image.hash_image(path, interrupt: -> {})
  check("hash_image returns the image's SHA-256 and virtual size",
        sha256 == Digest::SHA256.file(path).hexdigest &&
        virtual_size == 64 << 20)
  {
    "a backing file" => [with_backing_name(CREATED_HEADER), "backing file"],
    "the data file bit" => [with_data_file_bit(CREATED_HEADER), "bit 2"]
  }.each do |name, (header, rule)|
    File.binwrite(path, image_bytes(header))
    refusal = raised(Image::Refused) do
      Image.hash_image(path, interrupt: -> {})
    end
    check("hash_image refuses a header with #{name}, naming the image",
          refusal&.message&.include?(rule) &&
          refusal.message.include?(path),
          refusal&.message)
  end
end

# ---- cm2-launcher image-seal and runs on an image, with the fakes -------

# One scenario's directories under scratch/name: a fake installation, a
# run directory, the per-user state directory (empty, so the key does
# not exist yet), an image directory holding image.qcow2 with header,
# and a launcher configuration.
Case = Struct.new(:dir, :installation, :run_dir, :state, :image_dir,
                  :config, :runs)

def private_dir(path)
  Dir.mkdir(path, 0o700)
  File.chmod(0o700, path)
  path
end

def make_case(scratch, name, header: CREATED_HEADER, config_changes: {},
              qemu_mode: "yields 3")
  dir = private_dir(File.join(scratch, name))
  image_dir = private_dir(File.join(dir, "image"))
  File.binwrite(File.join(image_dir, "image.qcow2"), image_bytes(header))
  Case.new(dir, make_installation(File.join(dir, "inst"), qemu_mode: qemu_mode),
           make_run_dir(dir), private_dir(File.join(dir, "state")), image_dir,
           write_config(File.join(dir, "launcher.conf"), config_changes), 0)
end

# Run the block with the process's umask set to mask, which the
# launchers it starts inherit.
def with_umask(mask)
  saved = File.umask(mask)
  yield
ensure
  File.umask(saved)
end

# Whether the lock file at path is free: this process can take it
# without waiting.
def lock_free?(path)
  File.open(path) { |lock| lock.flock(File::LOCK_EX | File::LOCK_NB) } != false
end

def image_path(kase)
  File.join(kase.image_dir, "image.qcow2")
end

def manifest_path(kase)
  File.join(kase.image_dir, "manifest")
end

def key_path(kase)
  File.join(kase.state, "cm2", "key")
end

# A session made by hand, as a blank-disk run leaves one, with its clock
# at clock_s: the session the image builder seals from.
def make_seal_session(kase, clock_s = CLOCK_END_S)
  session = private_dir(File.join(kase.dir, "built"))
  File.write(File.join(session, "session"),
             "cm2-session 1\nimage-dir none\nimage-sha256 none\n" \
             "clock #{clock_s}\nstate clean\n")
  File.write(File.join(session, "lock"), "")
  File.binwrite(File.join(session, "disk.qcow2"), image_bytes)
  Dir.children(session).each do |name|
    File.chmod(0o600, File.join(session, name))
  end
  session
end

def launcher_env(kase, extra = {})
  { "XDG_STATE_HOME" => kase.state }.merge(extra)
end

def seal(kase, session, env: {})
  run_launcher(kase.dir, ["image-seal", "-S", session, "-c", kase.config,
                          kase.image_dir], env: launcher_env(kase, env))
end

def adopt(kase, env: {})
  run_launcher(kase.dir, ["image-seal", "-a", kase.image_dir],
               env: launcher_env(kase, env))
end

# Run cm2-launcher run on the image: a batch run without session, or a run on
# session, with -g when image is true. Each run gets a fresh run
# directory.
def run_on_image(kase, *extra, session: nil, image: true, env: {})
  launcher = start_on_image(kase, *extra, session: session, image: image,
                                          env: env)
  launcher.wait
  launcher
end

# The same, returning the launcher once it has started.
def start_on_image(kase, *extra, session: nil, image: true, env: {})
  kase.runs += 1
  run_dir = make_run_dir(kase.dir, "run#{kase.runs}")
  arguments = ["run", *(session ? ["-S", session] : []),
               *(image ? ["-g", kase.image_dir] : []), "-c", kase.config,
               "-q", kase.installation, "-w", run_dir, *extra]
  start_launcher(kase.dir, arguments, env: launcher_env(kase, env),
                                      run_dir: run_dir)
end

# A file's bytes, or "" when it does not exist, so that a check on it
# fails rather than the test.
def read_or_empty(path)
  File.exist?(path) ? File.binread(path) : ""
end

def manifest_lines(kase)
  File.read(manifest_path(kase)).split("\n").to_h { |line| line.split(" ", 2) }
end

def argument_after(argv, flag, prefix = "")
  argv.each_cons(2).find { |a, b| a == flag && b.start_with?(prefix) }&.last
end

def sealed_case(scratch, name, **options)
  kase = make_case(scratch, name, **options)
  sealer = seal(kase, make_seal_session(kase))
  raise "the seal of #{name} failed: #{sealer.stderr}" \
    unless sealer.status.success?

  kase
end

# Whether the launch was refused in its third step, the image's and the
# session's, with message in its standard error: before QEMU started,
# and before the run directory was admitted, so -w's directory is left
# empty, without a result file.
def refused_at_launch?(launcher, message)
  launcher.status.exitstatus == 1 && launcher.qemu_report.nil? &&
    Dir.empty?(launcher.run_dir) && launcher.stderr.include?(message)
end

# A cancel that arrives while publish flushes the manifest's temporary
# file: with $cancel_manifest_flush set, the flush sends this process
# SIGTERM once it has flushed a file whose name is a manifest's
# temporary name.
module CancelDuringManifestFlush
  def flush_durable(io, **options)
    super
    return unless $cancel_manifest_flush &&
                  File.basename(io.path).start_with?(".manifest.")

    Process.kill("TERM", Process.pid)
  end
end
Cm2fe::Host.singleton_class.prepend(CancelDuringManifestFlush)
$cancel_manifest_flush = false

# Run cm2-launcher image-seal in this process, the request built from
# kase, with a SIGTERM sent during the manifest's flush. The command's signal
# handlers are this process's for the run, and the ones it had are put
# back after. Returns the exit status and what the command printed.
def image_seal_cancelled_in_flush(kase, request)
  names = Cm2fe::Signals::HANDLED + ["CHLD"]
  saved = names.to_h { |name| [name, Signal.trap(name, "DEFAULT")] }
  saved.each { |name, handler| Signal.trap(name, handler || "DEFAULT") }
  err = StringIO.new
  $cancel_manifest_flush = true
  status = Cm2fe::ImageSeal.new(request, env: launcher_env(kase,
                                                           "CM2_EMU" =>
                                                             FAKE_EMU),
                                         err: err).main
  [status, err.string]
ensure
  $cancel_manifest_flush = false
  saved&.each { |name, handler| Signal.trap(name, handler || "DEFAULT") }
end

# Give kase's user a key of key's bytes, as another user's state would
# hold its own.
def install_key(kase, key)
  dir = File.join(kase.state, "cm2")
  private_dir(dir) unless File.directory?(dir)
  File.unlink(key_path(kase)) if File.exist?(key_path(kase))
  File.binwrite(key_path(kase), key)
  File.chmod(0o600, key_path(kase))
end

Dir.mktmpdir("cm2-lim", SCRATCH_PARENT) do |scratch|
  scratch = File.realpath(scratch)

  # ---- The command's arguments -------------------------------------------

  {
    %w[image-seal] => "takes one image directory",
    %w[image-seal -a -S s img] => "-a takes no -S and no -c",
    %w[image-seal -S s img] => "needs -S sessiondir and -c config",
    %w[run -c conf] => "needs -S sessiondir, or -g imagedir",
    %w[run -c conf -B 64 -g img] => "-B needs -S",
    %w[run -c conf -S s -B 64 -g img] => "-B and -g both",
    %w[run -c conf -g img -N -O snap] =>
      "-O and -N exclude each other: a run with the guest network takes " \
      "no paired snapshot"
  }.each do |arguments, message|
    launcher = run_launcher(scratch, arguments)
    check("cm2-launcher #{arguments.join(' ')} is a usage error: #{message}",
          launcher.status.exitstatus == 1 &&
          launcher.stderr.include?(message) &&
          launcher.stderr.include?("usage:"),
          launcher.stderr)
  end

  # ---- Sealing ---------------------------------------------------------

  sealed = make_case(scratch, "seal")
  sealer = seal(sealed, make_seal_session(sealed))
  check("cm2-launcher image-seal exits 0", sealer.status.success?,
        sealer.stderr)
  values = File.exist?(manifest_path(sealed)) ? manifest_lines(sealed) : {}
  check("the manifest records the image's hash, the shipped guest files' " \
        "hash and the session's clock",
        values["image-sha256"] ==
          Digest::SHA256.file(image_path(sealed)).hexdigest &&
        values["guest-config-sha256"] == SHIPPED_GUEST_CONFIG &&
        values["guest-clock-end"] == CLOCK_END_S.to_s,
        values)
  key = read_or_empty(key_path(sealed))
  text = read_or_empty(manifest_path(sealed))
  tagged = text.sub(/tag \h{64}\n\z/, "")
  check("the seal creates the key, mode 0600, and tags under it",
        key.bytesize == 32 &&
        (File.stat(key_path(sealed)).mode & 0o7777) == 0o600 &&
        values["tag"] == oracle_tag(key, tagged))
  check("the manifest is mode 0444 and the seal leaves no temporary file",
        (File.stat(manifest_path(sealed)).mode & 0o7777) == 0o444 &&
        Dir.children(sealed.image_dir).sort == %w[image.qcow2 manifest])

  before = File.binread(manifest_path(sealed))
  again = seal(sealed, File.join(sealed.dir, "built"))
  check("a second seal is refused: the manifest exists",
        again.status.exitstatus == 1 &&
        again.stderr.include?("already exists") &&
        File.binread(manifest_path(sealed)) == before,
        again.stderr)

  {
    "a backing file" => [with_backing_name(CREATED_HEADER), "backing file"],
    "the data file bit" => [with_data_file_bit(CREATED_HEADER), "bit 2"]
  }.each do |name, (header, rule)|
    hostile = make_case(scratch, "seal-#{rule.tr(' ', '-')}", header: header)
    sealer = seal(hostile, make_seal_session(hostile))
    check("the seal refuses an image whose header has #{name}",
          sealer.status.exitstatus == 1 && sealer.stderr.include?(rule) &&
          !File.exist?(manifest_path(hostile)),
          sealer.stderr)
  end

  unsafe = make_case(scratch, "seal-unsafe-key")
  install_key(unsafe, KEY)
  File.chmod(0o644, key_path(unsafe))
  sealer = seal(unsafe, make_seal_session(unsafe))
  check("the seal refuses a key that others can read",
        sealer.status.exitstatus == 1 && sealer.stderr.include?("mode 0644") &&
        !File.exist?(manifest_path(unsafe)),
        sealer.stderr)

  no_session = make_case(scratch, "seal-no-session")
  sealer = seal(no_session, File.join(no_session.dir, "absent"))
  check("the seal refuses a session that does not exist",
        sealer.status.exitstatus == 1 &&
        !File.exist?(manifest_path(no_session)),
        sealer.stderr)

  # ---- A batch run --------------------------------------------------------

  launcher = run_on_image(sealed)
  result = launcher.result
  check("a batch run on the sealed image exits 0",
        launcher.status&.success?, [launcher.stderr, result])
  check("its clock base is the image's guest-clock-end (rule 2), its clock " \
        "end none, and its guest-config the manifest's",
        result && result["clock-base"] == CLOCK_END_S.to_s &&
        result["clock-end"] == "none" &&
        result["guest-config"] == SHIPPED_GUEST_CONFIG,
        result)
  report = launcher.qemu_report
  argv = report ? report["argv"] : []
  overlay = File.join(launcher.run_dir, "overlay.qcow2")
  check("QEMU starts the clock there and boots an overlay on the image",
        argument_after(argv, "-rtc") == CLOCK_END_RTC &&
        argv.include?("driver=file,node-name=base-file,filename=" \
                      "#{image_path(sealed)},read-only=on") &&
        argv.include?("driver=file,node-name=sys-file,filename=#{overlay}") &&
        argv.include?("driver=qcow2,node-name=sys,file=sys-file,backing=base"),
        argv)
  check("QEMU holds no session lock: descriptors 0 to 3 only",
        report && report["descriptors"] == [0, 1, 2, 3],
        report&.fetch("descriptors"))
  img_log = File.join(sealed.installation, "qemu-img.log")
  creates = read_or_empty(img_log).lines.map { |line| JSON.parse(line) }
  check("qemu-img made the overlay with the image's virtual size and no " \
        "backing name",
        creates == [["create", "-q", "-f", "qcow2", overlay,
                     (64 << 20).to_s]],
        creates)
  check("the overlay is removed at the run's end, and the image is unchanged",
        !File.exist?(overlay) &&
        Digest::SHA256.file(image_path(sealed)).hexdigest ==
          values["image-sha256"])
  launcher = run_on_image(sealed)
  check("every batch run of the image starts at the same time",
        launcher.result&.fetch("clock-base") == CLOCK_END_S.to_s)

  # The guest network changes nothing that names the machine or the
  # front end (invariant I16): the image's guest files, checked against
  # its manifest, and the identity are those of a run without it.
  plain_identity = launcher.result&.fetch("identity")
  launcher = run_on_image(sealed, "-N")
  result = launcher.result
  check("a batch run with -N on the image exits 0, with the guest-config " \
        "and identity of a run without it, and network user",
        launcher.status&.success? && result &&
        result["guest-config"] == SHIPPED_GUEST_CONFIG &&
        result["identity"] == plain_identity && result["network"] == "user",
        [launcher.stderr, result, plain_identity])

  # ---- A session on the image -------------------------------------------

  session = File.join(sealed.dir, "sess")
  launcher = run_on_image(sealed, session: session)
  result = launcher.result
  check("a run with -S and -g creates a session on the image and exits 0",
        launcher.status&.success?, [launcher.stderr, result])
  check("the session records the image's directory and hash",
        session_file(session).include?("image-dir #{sealed.image_dir}\n") &&
        session_file(session).include?(
          "image-sha256 #{values['image-sha256']}\n"
        ),
        session_file(session))
  check("creating it says that the overlay belongs to the user",
        launcher.stderr.include?("the overlay belongs to you"),
        launcher.stderr)
  check("the session's first run starts at guest-clock-end, and its clean " \
        "end sets H = B + ceil(F) + 1",
        result && result["clock-base"] == CLOCK_END_S.to_s &&
        result["clock-end"] == "clean" &&
        session_clock(session) == CLOCK_END_S + 2 &&
        session_state(session) == "clean",
        [result, session_file(session)])
  report = launcher.qemu_report
  argv = report ? report["argv"] : []
  check("QEMU boots the session's disk as an overlay on the image and " \
        "holds the session's lock",
        argv.include?("driver=file,node-name=sys-file,filename=" \
                      "#{session}/disk.qcow2") &&
        argv.include?("driver=qcow2,node-name=sys,file=sys-file," \
                      "backing=base") &&
        report["descriptors"] == [0, 1, 2, 3, 4],
        argv)

  launcher = run_on_image(sealed, session: session, image: false)
  check("a second session run checks the image again and starts at the " \
        "session's mark",
        launcher.status&.success? &&
        launcher.result&.fetch("clock-base") == (CLOCK_END_S + 2).to_s,
        [launcher.stderr, launcher.result])
  launcher = run_on_image(sealed, session: session)
  check("-g for a session that exists is refused",
        refused_at_launch?(launcher, "-g is for a new session"),
        launcher.stderr)

  # -y's default on a session run: the session's recorded image directory's
  # paris-ucode.mis, with no -g, so every run of a session names routines.
  symbols = File.join(sealed.image_dir, "paris-ucode.mis")
  File.write(symbols, "")
  emu_log_path = File.join(sealed.dir, "panel-emu.log")
  viewer = File.join(sealed.dir, "viewer.rb")
  File.write(viewer, <<~SCRIPT)
    File.write(#{"#{viewer}.pid".inspect}, Process.pid.to_s)
    $fake_viewer_steps = %w[hello url close eof].freeze
    load #{File.expand_path('fake-panel-viewer.rb', __dir__).inspect}
  SCRIPT
  launcher = run_on_image(sealed, "-P", "0", session: session, image: false,
                          env: { "FAKE_EMU_LOG" => emu_log_path,
                                 "CM2_TEST_PANEL_VIEWER" => viewer })
  serve_event = emu_log(emu_log_path).find { |event| event["args"] }
  serve_args = serve_event ? serve_event["args"] : []
  check("a session run with -P and without -g or -y passes cm2-emu the " \
        "recorded image's paris-ucode.mis",
        launcher.status&.success? &&
        argument_after(serve_args, "-y") == symbols,
        [launcher.stderr, serve_args])
  File.delete(symbols)

  # ---- Refusals at launch -------------------------------------------------

  tampered_tag = sealed_case(scratch, "tampered-tag")
  text = File.read(manifest_path(tampered_tag))
  File.chmod(0o644, manifest_path(tampered_tag))
  File.write(manifest_path(tampered_tag), flip_last_tag_digit(text))
  launcher = run_on_image(tampered_tag)
  check("a tampered tag refuses the launch before QEMU, naming image-seal -a",
        refused_at_launch?(launcher, "does not verify") &&
        launcher.stderr.include?("cm2-launcher image-seal -a"),
        launcher.stderr)

  tampered_image = sealed_case(scratch, "tampered-image")
  File.open(image_path(tampered_image), "r+b") do |file|
    file.seek(4096)
    file.write("x")
  end
  launcher = run_on_image(tampered_image)
  check("a tampered image byte refuses the launch before QEMU, naming " \
        "both hashes",
        refused_at_launch?(launcher, "but its manifest records") &&
        launcher.stderr.include?(
          manifest_lines(tampered_image)["image-sha256"]
        ),
        launcher.stderr)
  temporary = Dir.children(tampered_image.dir).grep(/\A\.cm2-session\./)
  launcher = run_on_image(tampered_image,
                          session: File.join(tampered_image.dir, "sess"))
  check("so does it for a new session, which is not made",
        refused_at_launch?(launcher, "but its manifest records") &&
        !File.exist?(File.join(tampered_image.dir, "sess")) &&
        Dir.children(tampered_image.dir).grep(/\A\.cm2-session\./) == temporary,
        launcher.stderr)

  wrong_key = sealed_case(scratch, "wrong-key")
  install_key(wrong_key, OTHER_KEY)
  launcher = run_on_image(wrong_key)
  check("a manifest under another key refuses the launch before QEMU",
        refused_at_launch?(launcher, "does not verify under your per-user " \
                                       "key"),
        launcher.stderr)

  File.unlink(key_path(wrong_key))
  launcher = run_on_image(wrong_key)
  check("a missing key refuses the launch, saying images must be sealed " \
        "first, and makes no key",
        refused_at_launch?(launcher, "images must be sealed or adopted " \
                                       "first") &&
        !File.exist?(key_path(wrong_key)),
        launcher.stderr)

  unsealed = make_case(scratch, "unsealed")
  launcher = run_on_image(unsealed)
  check("an image without a manifest is refused, naming cm2-mkimage",
        refused_at_launch?(launcher, "has no manifest: cm2-mkimage"),
        launcher.stderr)

  other_guest = sealed_case(scratch, "other-guest",
                            config_changes: {
                              "frontend.hostname" => "frontend.hostname other"
                            })
  File.write(other_guest.config, File.read(SHIPPED_CONFIG))
  launcher = run_on_image(other_guest)
  check("an image built for other guest files is refused, naming both " \
        "hashes and suggesting a rebuild (I7)",
        refused_at_launch?(launcher, "rebuild the image") &&
        launcher.stderr.include?(SHIPPED_GUEST_CONFIG) &&
        launcher.stderr.include?(
          manifest_lines(other_guest)["guest-config-sha256"]
        ),
        launcher.stderr)

  # A hostile header with a manifest that records its hash under this
  # user's key: only the header check stands between it and QEMU.
  {
    "a backing file" => [with_backing_name(CREATED_HEADER), "backing file"],
    "the data file bit" => [with_data_file_bit(CREATED_HEADER), "bit 2"]
  }.each do |name, (header, rule)|
    hostile = make_case(scratch, "launch-#{rule.tr(' ', '-')}", header: header)
    install_key(hostile, KEY)
    hostile_values = Image::Manifest.new(
      image_sha256: Digest::SHA256.file(image_path(hostile)).hexdigest,
      guest_config_sha256: SHIPPED_GUEST_CONFIG, guest_clock_end_s: CLOCK_END_S
    )
    File.write(manifest_path(hostile), Image.manifest_text(hostile_values, KEY))
    launcher = run_on_image(hostile)
    check("a launch refuses an image whose header has #{name}, though its " \
          "manifest verifies",
          refused_at_launch?(launcher, rule), launcher.stderr)
    adopter = adopt(hostile)
    check("adoption refuses it too",
          adopter.status.exitstatus == 1 && adopter.stderr.include?(rule),
          adopter.stderr)
  end

  changed = sealed_case(scratch, "changed")
  changed_session = File.join(changed.dir, "sess")
  launcher = run_on_image(changed, session: changed_session)
  File.unlink(manifest_path(changed))
  File.open(image_path(changed), "r+b") do |file|
    file.seek(4096)
    file.write("y")
  end
  resealed = seal(changed, File.join(changed.dir, "built"))
  launcher = run_on_image(changed, session: changed_session, image: false)
  check("a session whose image was replaced, even by a sealed one, is refused",
        resealed.status.success? &&
        refused_at_launch?(launcher, "is an overlay on the image with sha256"),
        [resealed.stderr, launcher.stderr])

  # An existing session on an image refused in step 3 is left as found:
  # its file and its clock unchanged, and its lock free again.
  kept = sealed_case(scratch, "kept-session")
  kept_session = File.join(kept.dir, "sess")
  run_on_image(kept, session: kept_session)
  session_before = session_file(kept_session)
  File.chmod(0o644, manifest_path(kept))
  File.write(manifest_path(kept),
             flip_last_tag_digit(File.read(manifest_path(kept))))
  launcher = run_on_image(kept, session: kept_session, image: false)
  check("an existing image session refused at step 3 keeps its file and " \
        "clock, and its lock is free afterwards",
        refused_at_launch?(launcher, "does not verify") &&
        session_file(kept_session) == session_before &&
        session_clock(kept_session) == CLOCK_END_S + 2 &&
        lock_free?(File.join(kept_session, "lock")),
        [launcher.stderr, session_file(kept_session)])

  # ---- Failures after step 3, modes and edges -----------------------------

  failing = sealed_case(scratch, "batch-fails")
  launcher = run_on_image(failing,
                          env: { "FAKE_EMU_MODE" => "fail-before-ready" })
  check("a batch run whose machine fails before ready ends launch-failed " \
        "and leaves no overlay",
        launcher.status.exitstatus == 1 &&
        launcher.result&.fetch("end") == "launch-failed" &&
        launcher.result&.fetch("clock-end") == "none" &&
        !File.exist?(File.join(launcher.run_dir, "overlay.qcow2")),
        [launcher.result, launcher.stderr])
  new_session = File.join(failing.dir, "sess")
  launcher = run_on_image(failing, session: new_session,
                          env: { "FAKE_EMU_MODE" => "fail-before-ready" })
  check("a new session on the image is undone when the launch fails",
        launcher.status.exitstatus == 1 && !File.exist?(new_session) &&
        Dir.children(failing.dir).grep(/\A\.cm2-session\./).empty?,
        [launcher.stderr, Dir.children(failing.dir)])

  signalled = sealed_case(scratch, "batch-signal", qemu_mode: "until-term")
  launcher = start_on_image(signalled)
  overlay = File.join(launcher.run_dir, "overlay.qcow2")
  begin
    started = wait_until(RUN_LIMIT_S) do
      File.exist?(File.join(launcher.run_dir, "fake-qemu.hello"))
    end
    overlay_during = File.exist?(overlay)
    launcher.signal("TERM")
    launcher.wait
  ensure
    launcher.kill_everything if launcher.status.nil?
  end
  check("a batch run ended by SIGTERM removes its overlay",
        started && overlay_during && !File.exist?(overlay) &&
        launcher.result&.fetch("end") == "interrupted",
        [launcher.result, launcher.stderr])

  near_2038 = make_case(scratch, "near-2038")
  install_key(near_2038, KEY)
  File.write(manifest_path(near_2038), Image.manifest_text(
    Image::Manifest.new(
      image_sha256: Digest::SHA256.file(image_path(near_2038)).hexdigest,
      guest_config_sha256: SHIPPED_GUEST_CONFIG,
      guest_clock_end_s: (1 << 31) - 1 - 3600
    ), KEY
  ))
  launcher = run_on_image(near_2038)
  check("an image whose guest-clock-end is within a day of 2^31 is refused " \
        "by rule 6",
        refused_at_launch?(launcher, "January 2038"), launcher.stderr)

  # The generator refuses febi-vme-base 0; the fake machine takes it.
  unmappable = make_case(scratch, "unmappable",
                         config_changes: {
                           "machine.febi-vme-base" =>
                             "machine.febi-vme-base 0"
                         })
  launcher = run_on_image(unmappable, "-B", "64",
                          session: File.join(unmappable.dir, "sess"),
                          image: false)
  check("a blank-disk run whose configuration the guest files cannot " \
        "describe still runs, naming no guest configuration",
        launcher.status&.success? &&
        launcher.result&.fetch("guest-config") == "none",
        [launcher.stderr, launcher.result])

  # The image is checked before the guest files are generated, so a
  # configuration the generator cannot map hides no fault of the image.
  unmappable_config = { "machine.febi-vme-base" => "machine.febi-vme-base 0" }
  foreign_unmappable = sealed_case(scratch, "foreign-unmappable")
  write_config(foreign_unmappable.config, unmappable_config)
  install_key(foreign_unmappable, OTHER_KEY)
  launcher = run_on_image(foreign_unmappable)
  check("a foreign tag is refused before an unmappable configuration is " \
        "noticed",
        refused_at_launch?(launcher, "cm2-launcher image-seal -a"),
        launcher.stderr)
  damaged_unmappable = sealed_case(scratch, "damaged-unmappable")
  write_config(damaged_unmappable.config, unmappable_config)
  File.open(image_path(damaged_unmappable), "r+b") do |file|
    file.seek(4096)
    file.write("x")
  end
  launcher = run_on_image(damaged_unmappable)
  check("a damaged image is refused before an unmappable configuration is " \
        "noticed",
        refused_at_launch?(launcher, "but its manifest records"),
        launcher.stderr)
  File.open(image_path(damaged_unmappable), "r+b") do |file|
    file.seek(4096)
    file.write("\0")
  end
  launcher = run_on_image(damaged_unmappable)
  check("once the image passes, the unmappable configuration is refused",
        launcher.status.exitstatus == 1 && launcher.qemu_report.nil? &&
        !launcher.stderr.include?("but its manifest records") &&
        launcher.stderr.include?("febi-vme-base"),
        launcher.stderr)

  linked = sealed_case(scratch, "linked-image")
  link = File.join(linked.dir, "image-link")
  File.symlink(linked.image_dir, link)
  linked_session = File.join(linked.dir, "sess")
  linked_run = make_run_dir(linked.dir, "linked-run")
  launcher = run_launcher(linked.dir,
                          ["run", "-S", linked_session, "-g", link,
                           "-c", linked.config, "-q", linked.installation,
                           "-w", linked_run],
                          env: launcher_env(linked), run_dir: linked_run)
  check("a session made on an image directory reached through a link " \
        "records the real path",
        launcher.status&.success? &&
        session_file(linked_session).include?(
          "image-dir #{linked.image_dir}\n"
        ),
        [launcher.stderr, session_file(linked_session)])

  writable = sealed_case(scratch, "writable")
  File.chmod(0o666, image_path(writable))
  launcher = run_on_image(writable)
  check("a launch refuses an image others can write",
        refused_at_launch?(launcher, "is writable by others (mode 0666)"),
        launcher.stderr)
  File.chmod(0o644, image_path(writable))
  File.chmod(0o770, writable.image_dir)
  launcher = run_on_image(writable)
  check("a launch refuses an image directory others can write",
        refused_at_launch?(launcher, "image directory " \
                                     "#{writable.image_dir} is writable " \
                                     "by others"),
        launcher.stderr)
  File.chmod(0o755, writable.image_dir)
  launcher = run_on_image(writable)
  check("a launch refuses an image directory others can read, naming " \
        "chmod 700",
        refused_at_launch?(launcher, "image directory " \
                                     "#{writable.image_dir} is not " \
                                     "private (mode 0755)") &&
        launcher.stderr.include?("chmod 700"),
        launcher.stderr)
  File.chmod(0o700, writable.image_dir)
  open_seal = make_case(scratch, "open-seal")
  File.chmod(0o711, open_seal.image_dir)
  sealer = seal(open_seal, make_seal_session(open_seal))
  check("the seal refuses an image directory that is not private",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("is not private (mode 0711)") &&
        !File.exist?(manifest_path(open_seal)),
        sealer.stderr)

  # An image.qcow2 that is a link to the user's own copy, mode 0444, in
  # a directory others could write: the copy is outside the directory
  # checked, so another user could replace it before QEMU opens it.
  redirected = sealed_case(scratch, "redirected-image")
  shared = FileUtils.mkdir_p(File.join(redirected.dir, "shared")).first
  File.chmod(0o777, shared)
  copy = File.join(shared, "image.qcow2")
  File.rename(image_path(redirected), copy)
  File.chmod(0o444, copy)
  File.symlink(copy, image_path(redirected))
  launcher = run_on_image(redirected)
  check("a launch refuses an image.qcow2 that is a symbolic link",
        refused_at_launch?(launcher, "image.qcow2 is a symbolic link"),
        launcher.stderr)
  redirected_seal = make_case(scratch, "redirected-seal")
  File.rename(image_path(redirected_seal),
              File.join(redirected_seal.dir, "elsewhere.qcow2"))
  File.symlink(File.join(redirected_seal.dir, "elsewhere.qcow2"),
               image_path(redirected_seal))
  sealer = seal(redirected_seal, make_seal_session(redirected_seal))
  check("the seal refuses an image.qcow2 that is a symbolic link",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("image.qcow2 is a symbolic link") &&
        !File.exist?(manifest_path(redirected_seal)),
        sealer.stderr)

  # A session's disk, which QEMU opens to write, under the same rules.
  disk_rules = sealed_case(scratch, "session-disk-rules")
  disk_session = File.join(disk_rules.dir, "sess")
  run_on_image(disk_rules, session: disk_session)
  disk = File.join(disk_session, "disk.qcow2")
  File.chmod(0o602, disk)
  launcher = run_on_image(disk_rules, session: disk_session, image: false)
  check("a launch refuses a session disk others can write",
        refused_at_launch?(launcher, "session disk #{disk} is writable by " \
                                     "others (mode 0602)"),
        launcher.stderr)
  File.chmod(0o600, disk)
  elsewhere = File.join(disk_rules.dir, "disk-elsewhere.qcow2")
  File.rename(disk, elsewhere)
  File.symlink(elsewhere, disk)
  launcher = run_on_image(disk_rules, session: disk_session, image: false)
  check("a launch refuses a session disk that is a symbolic link",
        refused_at_launch?(launcher, "session disk #{disk} is a symbolic " \
                                     "link"),
        launcher.stderr)
  File.unlink(disk)
  File.rename(elsewhere, disk)
  launcher = run_on_image(disk_rules, session: disk_session, image: false)
  check("the same session runs again with its disk restored",
        launcher.status&.success?, launcher.stderr)

  writable_seal = make_case(scratch, "writable-seal")
  File.chmod(0o646, image_path(writable_seal))
  sealer = seal(writable_seal, make_seal_session(writable_seal))
  check("the seal refuses an image others can write",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("writable by others") &&
        !File.exist?(manifest_path(writable_seal)),
        sealer.stderr)

  masked = make_case(scratch, "umask")
  masked_built = make_seal_session(masked)
  sealer = with_umask(0o077) { seal(masked, masked_built) }
  check("under umask 077 the manifest is still mode 0444",
        sealer.status.success? &&
        (File.stat(manifest_path(masked)).mode & 0o7777) == 0o444,
        sealer.stderr)
  masked_session = File.join(masked.dir, "sess")
  launcher = with_umask(0o277) do
    run_on_image(masked, "-B", "64", session: masked_session, image: false)
  end
  check("under umask 277 the session and result files are still mode 0600",
        launcher.status&.success? &&
        (File.stat(File.join(masked_session, "session")).mode & 0o7777) ==
          0o600 &&
        (File.stat(File.join(launcher.run_dir, "result")).mode & 0o7777) ==
          0o600,
        launcher.stderr)

  # A missing key under umask 277: every directory made for it, the state
  # directory XDG_STATE_HOME names included, is set to 0700, or the key
  # could not be written into it.
  key_masked = make_case(scratch, "umask-key")
  key_masked_built = make_seal_session(key_masked)
  deep_state = File.join(key_masked.state, "deep")
  sealer = with_umask(0o277) do
    seal(key_masked, key_masked_built, env: { "XDG_STATE_HOME" => deep_state })
  end
  key_dirs = [deep_state, File.join(deep_state, "cm2")]
  check("under umask 277 the seal creates the key in directories of mode 0700",
        sealer.status.success? &&
        File.size?(File.join(deep_state, "cm2", "key")) == 32 &&
        key_dirs.all? { |dir| (File.stat(dir).mode & 0o7777) == 0o700 },
        sealer.stderr)
  key_masked_adopt = sealed_case(scratch, "umask-key-adopt")
  adopt_state = File.join(key_masked_adopt.state, "adopting")
  adopter = with_umask(0o277) do
    adopt(key_masked_adopt, env: { "XDG_STATE_HOME" => adopt_state })
  end
  check("under umask 277 adoption creates a missing key too",
        adopter.status.success? &&
        File.size?(File.join(adopt_state, "cm2", "key")) == 32,
        adopter.stderr)

  masked_batch = sealed_case(scratch, "umask-batch")
  launcher = with_umask(0o277) { run_on_image(masked_batch) }
  check("under umask 277 a batch run's overlay is still writable by QEMU",
        launcher.status&.success?, [launcher.stderr, launcher.result])

  busy = make_case(scratch, "busy-session")
  busy_built = make_seal_session(busy)
  sealer = File.open(File.join(busy_built, "lock")) do |lock|
    lock.flock(File::LOCK_EX)
    seal(busy, busy_built)
  end
  check("the seal refuses a session whose lock another process holds",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("session is in use") &&
        !File.exist?(manifest_path(busy)),
        sealer.stderr)
  sealer = seal(busy, busy_built)
  check("a seal that succeeds leaves the session's lock free",
        sealer.status.success? && lock_free?(File.join(busy_built, "lock")),
        sealer.stderr)

  late = make_case(scratch, "late-clock")
  sealer = seal(late, make_seal_session(late, 1 << 31))
  check("the seal refuses a session clock of 2^31",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("is not below 2^31") &&
        !File.exist?(manifest_path(late)),
        sealer.stderr)

  dangling = make_case(scratch, "dangling")
  File.symlink(File.join(dangling.dir, "absent"), manifest_path(dangling))
  sealer = seal(dangling, make_seal_session(dangling))
  check("the seal refuses a manifest that is a dangling link",
        sealer.status.exitstatus == 1 &&
        sealer.stderr.include?("already exists") &&
        File.symlink?(manifest_path(dangling)),
        sealer.stderr)
  launcher = run_on_image(dangling)
  check("a launch reads a dangling manifest link as no manifest",
        refused_at_launch?(launcher, "has no manifest"), launcher.stderr)

  # ---- Adoption -----------------------------------------------------------

  # The image arrives from a builder whose key is not this user's.
  adopted = sealed_case(scratch, "adopt")
  before = File.binread(manifest_path(adopted))
  install_key(adopted, OTHER_KEY)
  launcher = run_on_image(adopted)
  check("an image sealed by another user's key is refused, naming " \
        "image-seal -a",
        refused_at_launch?(launcher, "cm2-launcher image-seal -a"),
        launcher.stderr)
  adopter = adopt(adopted)
  after = File.binread(manifest_path(adopted))
  after_tagged = after.sub(/tag \h{64}\n\z/, "")
  check("adoption exits 0, saying the contents are unchecked",
        adopter.status.success? &&
        adopter.stderr.include?("contents have not been checked"),
        adopter.stderr)
  check("adoption rewrites only the tag, under this user's key, mode 0444",
        after_tagged == before.sub(/tag \h{64}\n\z/, "") && after != before &&
        after.end_with?("tag #{oracle_tag(OTHER_KEY, after_tagged)}\n") &&
        (File.stat(manifest_path(adopted)).mode & 0o7777) == 0o444,
        [before, after])
  launcher = run_on_image(adopted)
  check("the adopted image then runs",
        launcher.status&.success?, [launcher.stderr, launcher.result])

  keyless = sealed_case(scratch, "adopt-keyless")
  FileUtils.rm_r(File.join(keyless.state, "cm2"))
  adopter = adopt(keyless)
  check("adoption creates a missing key and tags under it",
        adopter.status.success? &&
        manifest_lines(keyless)["tag"] ==
          oracle_tag(File.binread(key_path(keyless)),
                     File.read(manifest_path(keyless))
                         .sub(/tag \h{64}\n\z/, "")),
        adopter.stderr)

  # A manifest that is a link to a file elsewhere: adoption replaces the
  # link with its own file and leaves the file it named alone.
  adopt_linked = sealed_case(scratch, "adopt-linked")
  install_key(adopt_linked, OTHER_KEY)
  elsewhere = File.join(adopt_linked.dir, "manifest-elsewhere")
  File.rename(manifest_path(adopt_linked), elsewhere)
  File.symlink(elsewhere, manifest_path(adopt_linked))
  elsewhere_before = File.binread(elsewhere)
  adopter = adopt(adopt_linked)
  check("adoption replaces a linked manifest rather than writing through it",
        adopter.status.success? &&
        !File.symlink?(manifest_path(adopt_linked)) &&
        File.binread(elsewhere) == elsewhere_before &&
        manifest_lines(adopt_linked)["tag"] ==
          oracle_tag(OTHER_KEY, File.read(manifest_path(adopt_linked))
                                    .sub(/tag \h{64}\n\z/, "")),
        adopter.stderr)

  adopt_tampered = sealed_case(scratch, "adopt-tampered")
  before = File.binread(manifest_path(adopt_tampered))
  File.open(image_path(adopt_tampered), "r+b") do |file|
    file.seek(4096)
    file.write("z")
  end
  adopter = adopt(adopt_tampered)
  check("adoption refuses an image whose hash differs, leaving the manifest",
        adopter.status.exitstatus == 1 &&
        adopter.stderr.include?("but its manifest records") &&
        File.binread(manifest_path(adopt_tampered)) == before,
        adopter.stderr)

  cancelled = make_case(scratch, "seal-cancelled")
  status, said = image_seal_cancelled_in_flush(
    cancelled,
    Cm2fe::ImageSealRequest.new(image_dir: cancelled.image_dir,
                                session_dir: make_seal_session(cancelled),
                                config_path: cancelled.config)
  )
  check("a seal cancelled during the manifest's flush publishes nothing " \
        "and leaves no temporary file",
        status == 1 && said.include?("SIGTERM") &&
        Dir.children(cancelled.image_dir) == ["image.qcow2"],
        [said, Dir.children(cancelled.image_dir)])

  adopt_cancelled = sealed_case(scratch, "adopt-cancelled")
  install_key(adopt_cancelled, OTHER_KEY)
  before = File.binread(manifest_path(adopt_cancelled))
  status, said = image_seal_cancelled_in_flush(
    adopt_cancelled,
    Cm2fe::ImageSealRequest.new(image_dir: adopt_cancelled.image_dir,
                                adopt: true)
  )
  check("an adoption cancelled during the manifest's flush keeps the old " \
        "manifest and leaves no temporary file",
        status == 1 && said.include?("SIGTERM") &&
        File.binread(manifest_path(adopt_cancelled)) == before &&
        Dir.children(adopt_cancelled.image_dir).sort ==
          %w[image.qcow2 manifest],
        [said, Dir.children(adopt_cancelled.image_dir)])

  adopt_malformed = make_case(scratch, "adopt-malformed")
  File.write(manifest_path(adopt_malformed),
             tagged_manifest(manifest_body(clock: "x")))
  adopter = adopt(adopt_malformed)
  check("adoption refuses a malformed manifest, naming it and the rule",
        adopter.status.exitstatus == 1 &&
        adopter.stderr.include?("manifest #{manifest_path(adopt_malformed)}") &&
        adopter.stderr.include?("guest-clock-end is not"),
        adopter.stderr)
end

# ---- The real QEMU ------------------------------------------------------

QEMU_DIR = ENV.fetch("CM2_QEMU", "")
if QEMU_DIR.empty?
  puts "skip: CM2_QEMU is unset, so runs on a sealed image are not tried " \
       "with the real QEMU"
  finish("test-launcher-image")
end

PROMPT_LIMIT_S = 120

# Run the real launcher on the sealed image in kase until the firmware's
# prompt, then quit QEMU through its monitor.
def run_to_prompt(kase, env, session: nil, image: true)
  kase.runs += 1
  run_dir = make_run_dir(kase.dir, "run#{kase.runs}")
  arguments = ["run", "-f", *(session ? ["-S", session] : []),
               *(image ? ["-g", kase.image_dir] : []), "-c", SHIPPED_CONFIG,
               "-w", run_dir]
  launcher = start_launcher(kase.dir, arguments,
                            env: env, run_dir: run_dir,
                            program: File.join(TOOLS_DIR, "cm2-launcher"))
  begin
    console = connect_console(run_dir, 30)
    transcript = console ? read_until(console, /^0 > /, PROMPT_LIMIT_S) : ""
    quit_qemu(run_dir) if console
    launcher.wait(PROMPT_LIMIT_S)
  ensure
    launcher.kill_everything if launcher.status.nil?
  end
  [launcher, transcript]
end

Dir.mktmpdir("cm2-liq", SCRATCH_PARENT) do |scratch|
  scratch = File.realpath(scratch)
  kase = Case.new(scratch, QEMU_DIR, nil,
                  private_dir(File.join(scratch, "state")),
                  private_dir(File.join(scratch, "image")), SHIPPED_CONFIG, 0)
  qemu_img = File.join(QEMU_DIR, "bin", "qemu-img")
  made = run_tool(qemu_img, ["create", "-q", "-f", "qcow2",
                             image_path(kase), "64M"])
  emu = ENV.fetch("CM2_EMU", "")
  env = { "CM2_EMU" => emu.empty? ? FAKE_EMU : emu, "CM2_QEMU" => QEMU_DIR,
          "XDG_STATE_HOME" => kase.state }
  sealer = run_launcher(scratch, ["image-seal", "-S", make_seal_session(kase),
                                  "-c", SHIPPED_CONFIG, kase.image_dir],
                        env: env)
  check("the real qemu-img's image is sealed",
        made && sealer.status.success?, sealer.stderr)

  launcher, transcript = run_to_prompt(kase, env)
  check("a batch run on it reaches the firmware prompt with the real QEMU",
        transcript.match?(/^0 > /), transcript[-2000..])
  check("and ends exit, clock base guest-clock-end, no clock end",
        launcher.status&.success? &&
        launcher.result&.values_at("end", "clock-base", "clock-end") ==
          ["exit", CLOCK_END_S.to_s, "none"],
        [launcher.result, launcher.stderr])

  session = File.join(scratch, "sess")
  launcher, transcript = run_to_prompt(kase, env, session: session)
  check("a session on the image reaches the firmware prompt with the real QEMU",
        transcript.match?(/^0 > /), transcript[-2000..])
  check("and ends with a clean clock past guest-clock-end",
        clean_exit?(launcher) &&
        launcher.result["clock-base"] == CLOCK_END_S.to_s &&
        session_clock(session).to_i > CLOCK_END_S,
        [launcher.result, launcher.stderr, session_file(session)])
end

finish("test-launcher-image")
