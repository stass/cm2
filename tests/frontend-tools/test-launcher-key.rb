#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the launcher's per-user key, key.rb (design-snapshot.md
# sections 5.6, 6.6 and 11.2):
#
# - the HMAC primitive the key module uses, OpenSSL::HMAC called here:
#   RFC 4231's test cases 1 to 7, keys at SHA-256's block boundary and the
#   plain HMAC of "abc" (values computed with OpenSSL's own command);
# - the tags: under key bytes 0x00 to 0x1f, the labelled tags of "abc"
#   that design-snapshot.md section 11.2 records from OpenSSL's command;
#   a tag is the HMAC of the label, a NUL and the message, over random
#   keys and messages; a tag for one use never verifies for another; the
#   label table; the constant-time comparison, against every one-bit
#   change; and no file of the library but key.rb names HMAC;
# - the key's directory: XDG_STATE_HOME when absolute, HOME otherwise,
#   and the refusals of an unset or relative HOME;
# - creation and reuse: an empty state directory gets a key of mode 0600
#   in directories of mode 0700; a missing key is not made without
#   create; concurrent first uses in separate processes end with one key;
#   stale temporaries are removed and fresh ones kept; after the link a
#   failing removal warns and the key loads; a failing link is refused
#   and leaves nothing;
# - refusals, each naming the path and the rule and never the key's
#   bytes: a symbolic link, modes other than 0600, another owner, 31 and
#   33 bytes, a FIFO without a writer and a directory in the key's place,
#   and a directory that is a link, another user's or writable by others.
#
#     ruby tests/frontend-tools/test-launcher-key.rb

require_relative "support"
require "cm2fe/key"
require "fileutils"
require "openssl"
require "ripper"
require "stringio"
require "timeout"
require "tmpdir"

Key = Cm2fe::Key

def unhex(hex)
  [hex].pack("H*")
end

def hex(bytes)
  bytes.unpack1("H*")
end

# ---- The HMAC primitive ---------------------------------------------------

# RFC 4231 section 4: test cases 1 to 7 for HMAC-SHA-256. Case 5's MAC is
# truncated to 128 bits, so only its first 16 bytes are compared.
RFC4231_CASES = [
  { name: "test case 1", key: "\x0b".b * 20, data: "Hi There",
    mac: "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7" },
  { name: "test case 2, a key shorter than the MAC", key: "Jefe",
    data: "what do ya want for nothing?",
    mac: "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843" },
  { name: "test case 3", key: "\xaa".b * 20, data: "\xdd".b * 50,
    mac: "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe" },
  { name: "test case 4", key: (1..25).map(&:chr).join.b,
    data: "\xcd".b * 50,
    mac: "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b" },
  { name: "test case 5, truncated to 128 bits", key: "\x0c".b * 20,
    data: "Test With Truncation", mac: "a3b6167473100ee06e0c796c2955552b" },
  { name: "test case 6, a key longer than a block", key: "\xaa".b * 131,
    data: "Test Using Larger Than Block-Size Key - Hash Key First",
    mac: "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54" },
  { name: "test case 7, key and data longer than a block",
    key: "\xaa".b * 131,
    data: "This is a test using a larger than block-size key and a " \
          "larger than block-size data. The key needs to be hashed " \
          "before being used by the HMAC algorithm.",
    mac: "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2" }
].freeze

RFC4231_CASES.each do |c|
  mac = hex(OpenSSL::HMAC.digest("SHA256", c[:key], c[:data]))
  check("RFC 4231 #{c[:name]}", mac.start_with?(c[:mac]),
        "MAC #{mac}, expected #{c[:mac]}")
end

# Keys at the block boundary: one of exactly 64 bytes is used as it is,
# one of 65 is hashed first; an empty key and message are allowed. The
# MACs are those of `openssl mac -digest SHA256 HMAC`.
[
  { key_bytes: 0, data: "",
    mac: "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad" },
  { key_bytes: 64, data: "Hi There",
    mac: "ebef34e13d0a0fe04593d043bc7a865106db0604211d404c18206d862e5d7852" },
  { key_bytes: 65, data: "Hi There",
    mac: "00af6c42340b99e2e1d9a1cdf1547be431fe2e9bab3215c68d013ba858891927" }
].each do |c|
  mac = hex(OpenSSL::HMAC.digest("SHA256", "\xaa".b * c[:key_bytes],
                                 c[:data]))
  check("a key of #{c[:key_bytes]} bytes gives OpenSSL's MAC",
        mac == c[:mac], "MAC #{mac}, expected #{c[:mac]}")
end

# ---- Tags -----------------------------------------------------------------

# design-snapshot.md section 11.2: under the key of bytes 0x00 to 0x1f,
# the tags of "abc" under each label, and its plain HMAC, as OpenSSL's
# `openssl mac` command computed them.
VECTOR_KEY = (0..31).map(&:chr).join.b.freeze
PLAIN_ABC_MAC =
  "f0133729c4163dede81e21cd47839256da58171238c8a0d874397c73b14e1e47"
LABELLED_ABC_TAGS = {
  snapshot:
    "732cf3e67cecd3ac7019728ad1d1cb04ffaa661a5011c127915f1573951c7c86",
  image_manifest:
    "d61a3f42d70abd10f75438f26c74e64a9fcb86d1bdc1bc55432b256f4fc83ed2"
}.freeze

plain = hex(OpenSSL::HMAC.digest("SHA256", VECTOR_KEY, "abc"))
check("the plain HMAC of abc under bytes 0x00 to 0x1f is OpenSSL's",
      plain == PLAIN_ABC_MAC, "MAC #{plain}, expected #{PLAIN_ABC_MAC}")
LABELLED_ABC_TAGS.each do |use, expected|
  tag = Key.tag(VECTOR_KEY, use, "abc")
  check("the #{use} tag of abc under bytes 0x00 to 0x1f is OpenSSL's",
        hex(tag) == expected, "tag #{hex(tag)}, expected #{expected}")
end
check("the use table has exactly the labels the design names",
      Key::LABELS == { image_manifest: "cm2 image manifest",
                       snapshot: "cm2 snapshot" }, Key::LABELS)

labels = Key::LABELS.values
check("every label is non-empty and holds no NUL, so the NUL after it " \
      "ends it",
      labels.all? { |label| !label.empty? && !label.include?("\0") },
      labels)
check("no two uses share a label", labels.uniq.size == labels.size, labels)

check("a use with no label is refused",
      raised(KeyError) { Key.tag(VECTOR_KEY, :session, "abc") })
check("a key of 31 bytes is refused as a launcher bug",
      raised(ArgumentError) { Key.tag(VECTOR_KEY[0, 31], :snapshot, "abc") })

# The independent oracle: OpenSSL's incremental HMAC fed the label, a NUL
# and the message in three updates, against Key.tag's one-shot form of the
# joined bytes, over random keys and messages of lengths around SHA-256's
# 64-byte block. The same tags checked across uses: a tag made for one use
# never verifies for another (SN11).
random = Random.new(2153)
property_failures = []
200.times do |round|
  key = random.bytes(Key::KEY_BYTES)
  message = random.bytes(random.rand(0..200))
  tags = Key::LABELS.to_h do |use, label|
    hmac = OpenSSL::HMAC.new(key, "SHA256")
    hmac.update(label)
    hmac.update("\0")
    hmac.update(message)
    tag = Key.tag(key, use, message)
    unless tag == hmac.digest
      property_failures << "round #{round}: the #{use} tag of a message " \
                           "of #{message.bytesize} bytes is not the HMAC " \
                           "of label, NUL and message"
    end
    [use, tag]
  end
  next if tags.values.combination(2).none? { |a, b| Key.tags_equal?(a, b) }

  property_failures << "round #{round}: a tag for one use verifies for " \
                       "another"
end
check("200 random keys and messages: each tag is the HMAC of label, NUL " \
      "and message, and no use's tag verifies for another",
      property_failures.empty?, property_failures.join("\n"))

manifest_tag = Key.tag(VECTOR_KEY, :image_manifest, "same bytes")
snapshot_tag = Key.tag(VECTOR_KEY, :snapshot, "same bytes")
unlabelled = OpenSSL::HMAC.digest("SHA256", VECTOR_KEY, "same bytes")
check("a manifest tag never verifies as a snapshot tag, nor the reverse, " \
      "and a tag computed without a label verifies as neither",
      !Key.tags_equal?(manifest_tag, snapshot_tag) &&
      !Key.tags_equal?(snapshot_tag, manifest_tag) &&
      !Key.tags_equal?(unlabelled, manifest_tag) &&
      !Key.tags_equal?(unlabelled, snapshot_tag))

# The comparison tells equal tags from tags that differ in any one bit,
# the last byte's included, and a string of another length is no tag.
tag = Key.tag(VECTOR_KEY, :snapshot, "abc")
check("equal tags compare equal", Key.tags_equal?(tag, tag.dup))
single_bit_misses = []
(0...Key::TAG_BYTES).each do |byte|
  8.times do |bit|
    changed = tag.dup
    changed.setbyte(byte, changed.getbyte(byte) ^ (1 << bit))
    single_bit_misses << [byte, bit] if Key.tags_equal?(tag, changed)
  end
end
check("a tag that differs in any one bit, the last byte's included, " \
      "is refused", single_bit_misses.empty?, single_bit_misses)
check("a string of 31 or 33 bytes equals no tag, and the comparison does " \
      "not raise",
      !Key.tags_equal?(tag, tag[0, 31]) && !Key.tags_equal?(tag[0, 31], tag) &&
      !Key.tags_equal?(tag, "#{tag}\0"))

# SN11: the key module is the only file of the library that names HMAC.
# Ripper's tokens leave comments out, so a comment that mentions HMAC is
# no offence; a constant HMAC anywhere in code is.
library_files = Dir.glob(File.join(LIBRARY_DIR, "cm2fe", "*.rb")).sort
hmac_files = library_files.select do |path|
  Ripper.lex(File.read(path)).any? do |_, type, text|
    type == :on_const && text == "HMAC"
  end
end.map { |path| File.basename(path) }
check("no file of the library but key.rb names OpenSSL::HMAC",
      hmac_files == ["key.rb"], hmac_files)

# ---- The key's directory --------------------------------------------------

{
  "an absolute XDG_STATE_HOME" =>
    [{ "XDG_STATE_HOME" => "/state", "HOME" => "/home/u" }, "/state/cm2"],
  "an absolute XDG_STATE_HOME with HOME unset" =>
    [{ "XDG_STATE_HOME" => "/state" }, "/state/cm2"],
  "a relative XDG_STATE_HOME, ignored" =>
    [{ "XDG_STATE_HOME" => "state", "HOME" => "/home/u" },
     "/home/u/.local/state/cm2"],
  "an empty XDG_STATE_HOME, ignored" =>
    [{ "XDG_STATE_HOME" => "", "HOME" => "/home/u" },
     "/home/u/.local/state/cm2"],
  "no XDG_STATE_HOME" =>
    [{ "HOME" => "/home/u" }, "/home/u/.local/state/cm2"]
}.each do |name, (env, expected)|
  directory = Key.directory(env)
  check("the key's directory under #{name} is #{expected}",
        directory == expected, directory)
end
{
  "an unset HOME" => {},
  "an empty HOME" => { "HOME" => "" },
  "an unset HOME beside a relative XDG_STATE_HOME" =>
    { "XDG_STATE_HOME" => "state" },
  "a relative HOME" => { "HOME" => "home/u" }
}.each do |name, env|
  message = raised(Key::Error) { Key.directory(env) }&.message
  check("#{name} is refused, naming HOME", message&.include?("HOME"),
        message.inspect)
end

# ---- Creation and reuse ---------------------------------------------------

# Run the block with a scratch state home: env names it, and the key's
# directory is "cm2" inside it, which does not exist yet.
def with_state_home
  Dir.mktmpdir("launcher-key-test") do |scratch|
    state_home = File.join(scratch, "state")
    yield({ "XDG_STATE_HOME" => state_home }, File.join(state_home, "cm2"))
  end
end

def mode_of(path)
  File.lstat(path).mode & 0o7777
end

def temporaries_in(dir)
  Dir.children(dir).select { |name| Key::TEMPORARY_NAME.match?(name) }
end

with_state_home do |env, dir|
  missing = raised(Key::Missing) { Key.load(create: false, env: env) }
  check("without create a missing key is refused as missing, naming the " \
        "directory, and nothing is made",
        missing&.message&.include?(dir) && !File.exist?(File.dirname(dir)),
        missing.inspect)

  err = StringIO.new
  key = Key.load(create: true, env: env, err: err)
  path = File.join(dir, "key")
  check("creation in an empty state directory gives 32 bytes, the file's",
        key.bytesize == 32 && File.binread(path) == key)
  check("the key file has mode 0600 and the state home and the key's " \
        "directory mode 0700",
        mode_of(path) == 0o600 && mode_of(dir) == 0o700 &&
        mode_of(File.dirname(dir)) == 0o700,
        [mode_of(path), mode_of(dir), mode_of(File.dirname(dir))])
  check("creation leaves no temporary and prints no warning",
        temporaries_in(dir).empty? && err.string.empty?,
        [Dir.children(dir), err.string])
  check("a later load without create gives the same key",
        Key.load(create: false, env: env) == key)
  check("a later load with create reuses the key",
        Key.load(create: true, env: env) == key)
  check("the key is frozen binary", key.frozen? &&
        key.encoding == Encoding::BINARY)
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  missing = raised(Key::Missing) { Key.load(create: false, env: env) }
  check("without create a missing key in an existing directory is " \
        "refused as missing, naming the key",
        missing&.message&.include?(File.join(dir, "key")) &&
        Dir.empty?(dir), missing.inspect)
end

# Concurrent first uses: several processes, released together, each load
# with create from the same empty state home. Each reports the key it
# loaded; all must agree with each other and with the file, whichever
# process won the link. Several rounds give the race several chances.
CREATORS = 8
ROUNDS = 5
disagreements = []
ROUNDS.times do |round|
  with_state_home do |env, dir|
    go_reader, go_writer = IO.pipe
    results_reader, results_writer = IO.pipe
    pids = Array.new(CREATORS) do
      Process.fork do
        go_writer.close
        results_reader.close
        go_reader.read
        begin
          line = hex(Key.load(create: true, env: env, err: StringIO.new))
        rescue Key::Error => e
          line = "error: #{e.message}"
        end
        results_writer.write("#{line}\n")
        exit!(0)
      end
    end
    go_reader.close
    results_writer.close
    go_writer.close
    results = results_reader.read.split("\n")
    results_reader.close
    pids.each { |pid| Process.waitpid(pid) }
    on_disk = hex(File.binread(File.join(dir, "key")))
    unless results.size == CREATORS && results.uniq == [on_disk] &&
           temporaries_in(dir).empty?
      disagreements << [round, results, on_disk, Dir.children(dir)]
    end
  end
end
check("#{CREATORS} processes creating at once, #{ROUNDS} times, end with " \
      "one key that every process loads and no temporary",
      disagreements.empty?, disagreements.inspect)

with_state_home do |env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  two_hours_ago = Time.now - 7200
  stale = File.join(dir, "key.0123456789abcdef")
  fresh = File.join(dir, "key.fedcba9876543210")
  misnamed = File.join(dir, "key.0123456789abcdeg")
  stale_link = File.join(dir, "key.1111111111111111")
  [stale, fresh, misnamed].each { |path| File.write(path, "x") }
  File.symlink(stale, stale_link)
  File.utime(two_hours_ago, two_hours_ago, stale)
  File.utime(two_hours_ago, two_hours_ago, misnamed)
  File.lutime(two_hours_ago, two_hours_ago, stale_link)
  Key.load(create: true, env: env)
  survivors = Dir.children(dir).sort
  check("creation removes the user's own temporaries older than an hour " \
        "and keeps a fresh one, a link and a name that does not match",
        survivors == %w[key key.0123456789abcdeg key.1111111111111111
                        key.fedcba9876543210], survivors)
end

# Another user's stale temporary: the test cannot make a file another user
# owns, so Process.euid answers as another user while the removal looks
# at a stale temporary of the test's own.
module ForeignEuid
  class << self
    attr_accessor :active
  end

  def euid
    ForeignEuid.active ? super + 1 : super
  end
end
Process.singleton_class.prepend(ForeignEuid)

with_state_home do |_env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  stale = File.join(dir, "key.0123456789abcdef")
  File.write(stale, "x")
  File.utime(Time.now - 7200, Time.now - 7200, stale)
  ForeignEuid.active = true
  begin
    Key.send(:remove_stale_temporaries, dir)
  ensure
    ForeignEuid.active = false
  end
  check("a stale temporary another user owns is kept", File.exist?(stale))
end

# Stand-ins for File.unlink and File.link that fail on demand, so that
# creation can be checked when the system refuses a step. Each fails only
# while its switch is on and only for the key module's own names.
module FailingKeySteps
  class << self
    attr_accessor :fail_temporary_removal, :fail_link
  end

  def self.temporary?(path)
    Cm2fe::Key::TEMPORARY_NAME.match?(File.basename(path))
  end

  def unlink(*paths)
    if FailingKeySteps.fail_temporary_removal &&
       paths.any? { |path| FailingKeySteps.temporary?(path) }
      raise Errno::EACCES, paths.first
    end

    super
  end

  def link(source, target)
    raise Errno::EXDEV, target if FailingKeySteps.fail_link

    super
  end
end
File.singleton_class.prepend(FailingKeySteps)

# A stand-in for Files.flush_directory that fails on demand, for the
# warning after the link.
module FailingDirectoryFlush
  class << self
    attr_accessor :active
  end

  def flush_directory(path)
    raise Errno::EIO, path if FailingDirectoryFlush.active

    super
  end
end
Cm2fe::Files.singleton_class.prepend(FailingDirectoryFlush)

with_state_home do |env, dir|
  err = StringIO.new
  FailingKeySteps.fail_temporary_removal = true
  begin
    key = Key.load(create: true, env: env, err: err)
  ensure
    FailingKeySteps.fail_temporary_removal = false
  end
  left = temporaries_in(dir)
  check("once the link has succeeded, a failing removal of the temporary " \
        "warns, naming it, and the key loads",
        key.bytesize == 32 && left.size == 1 &&
        err.string.start_with?("cm2-launcher: warning: cannot remove ") &&
        err.string.include?(left.first) &&
        Key.load(create: false, env: env) == key, [key, left, err.string])
end

with_state_home do |env, dir|
  err = StringIO.new
  FailingDirectoryFlush.active = true
  begin
    key = Key.load(create: true, env: env, err: err)
  ensure
    FailingDirectoryFlush.active = false
  end
  check("once the link has succeeded, a failing flush of the directory " \
        "warns, naming it, and the key loads with no temporary left",
        key.bytesize == 32 && temporaries_in(dir).empty? &&
        err.string == "cm2-launcher: warning: cannot flush the directory " \
                      "#{dir}: Input/output error\n" &&
        Key.load(create: false, env: env) == key, [key, err.string])
end

with_state_home do |env, dir|
  FailingKeySteps.fail_link = true
  begin
    failure = raised(Key::Error) { Key.load(create: true, env: env) }
  ensure
    FailingKeySteps.fail_link = false
  end
  check("a link that fails other than for an existing key is refused, " \
        "naming the key and the error, and leaves neither key nor " \
        "temporary",
        failure&.message&.include?("cannot link the key #{dir}/key") &&
        failure.message.include?("Cross-device") && Dir.empty?(dir),
        [failure.inspect, Dir.children(dir)])
end

# ---- Refusals -------------------------------------------------------------

KNOWN_KEY = (0x40..0x5f).map(&:chr).join.b.freeze

# The key file in a fresh private key directory, written with bytes and
# mode. Yields env, the directory and the key's path.
def with_key_file(bytes: KNOWN_KEY, mode: 0o600)
  with_state_home do |env, dir|
    FileUtils.mkdir_p(dir, mode: 0o700)
    path = File.join(dir, "key")
    File.binwrite(path, bytes)
    File.chmod(mode, path)
    yield env, dir, path
  end
end

# The Error a load raises, with or without create; nil when it loads.
def load_refusal(env, create: false)
  raised(Key::Error) { Key.load(create: create, env: env) }
end

# Whether message leaks the known key's bytes, raw or in hex.
def leaks_key?(message)
  message.b.include?(KNOWN_KEY) || message.include?(hex(KNOWN_KEY)) ||
    message.include?(hex(KNOWN_KEY).upcase)
end

with_key_file do |env, _dir, _path|
  check("a key of 32 bytes, mode 0600, in a private directory loads",
        Key.load(create: false, env: env) == KNOWN_KEY)
end

with_key_file do |env, dir, _path|
  File.chmod(0o755, dir)
  check("a directory that others may read but not write is accepted",
        Key.load(create: false, env: env) == KNOWN_KEY)
end

[0o640, 0o644, 0o400, 0o700].each do |mode|
  shown = Kernel.format("%04o", mode)
  with_key_file(mode: mode) do |env, _dir, path|
    failure = load_refusal(env, create: true)
    message = failure&.message.to_s
    check("a key of mode #{shown} is refused, with create too, naming " \
          "the path and the mode, never the key's bytes",
          failure && message.include?(path) &&
          message.include?("has mode #{shown}, not 0600") &&
          !leaks_key?(message) && File.binread(path) == KNOWN_KEY, message)
  end
end

[31, 33].each do |size|
  with_key_file(bytes: "k" * size) do |env, _dir, path|
    message = load_refusal(env).to_s
    expected = size == 31 ? "is 31 bytes, not 32" : "33 bytes, more than"
    check("a key of #{size} bytes is refused, naming the path and the size",
          message.include?(path) && message.include?(expected), message)
  end
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  target = File.join(dir, "elsewhere")
  File.binwrite(target, KNOWN_KEY)
  File.chmod(0o600, target)
  File.symlink(target, File.join(dir, "key"))
  message = load_refusal(env, create: true).to_s
  check("a symbolic link in the key's place, to a valid key, is refused " \
        "as a link, with create too",
        message.include?("#{dir}/key is a symbolic link") &&
        !leaks_key?(message), message)
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  File.symlink(File.join(dir, "nowhere"), File.join(dir, "key"))
  message = load_refusal(env, create: true).to_s
  check("a dangling symbolic link in the key's place is refused, not " \
        "created through",
        message.include?("is a symbolic link") &&
        !File.exist?(File.join(dir, "nowhere")), message)
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(dir, mode: 0o700)
  File.mkfifo(File.join(dir, "key"), 0o600)
  message = Timeout.timeout(time_bound(5)) do
    load_refusal(env, create: true)
  end.to_s
  check("a FIFO without a writer in the key's place is refused at once " \
        "as not a regular file",
        message.include?("#{dir}/key: not a regular file"), message)
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(File.join(dir, "key"), mode: 0o700)
  message = load_refusal(env, create: true).to_s
  check("a directory in the key's place is refused as not a regular file",
        message.include?("#{dir}/key: not a regular file"), message)
end

# Another user's key and directory: the test cannot make a file another
# user owns, so the owner checks are given the real stat of a valid key
# and of its directory, with another user's id as the owner required.
with_key_file do |_env, dir, path|
  stranger = Process.euid + 1
  failure = raised(Key::Error) do
    Key.send(:check_key_file, path, File.stat(path), stranger)
  end
  check("a key another user owns is refused, naming the path",
        failure&.message == "key #{path} is not owned by you",
        failure.inspect)
  failure = raised(Key::Error) { Key.send(:check_directory, dir, stranger) }
  check("a key directory another user owns is refused, naming it",
        failure&.message == "key directory #{dir} is not owned by you",
        failure.inspect)
end

[0o770, 0o702].each do |mode|
  with_key_file do |env, dir, _path|
    File.chmod(mode, dir)
    message = load_refusal(env, create: true).to_s
    check(Kernel.format("a key directory of mode %04o is refused as " \
                        "writable by others", mode),
          message.include?(Kernel.format("key directory %s is writable by " \
                                         "others (mode %04o)", dir, mode)),
          message)
    File.chmod(0o700, dir)
  end
end

with_state_home do |env, dir|
  real = "#{dir}-real"
  FileUtils.mkdir_p(real, mode: 0o700)
  File.symlink(real, dir)
  message = load_refusal(env, create: true).to_s
  check("a key directory that is a symbolic link is refused, and no key " \
        "is made through it",
        message.include?("key directory #{dir} is a symbolic link") &&
        Dir.empty?(real), message)
end

with_state_home do |env, dir|
  FileUtils.mkdir_p(File.dirname(dir), mode: 0o700)
  File.write(dir, "")
  message = load_refusal(env, create: true).to_s
  check("a file in the key directory's place is refused",
        message.include?(dir), message)
end

finish("test-launcher-key")
