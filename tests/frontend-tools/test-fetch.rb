# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-fetch, which downloads the image's media
# (design-frontend.md section 6.9), without the network: the tool runs
# as a program over a table of small synthetic media, with a stand-in
# curl first on PATH that serves files from a directory of the test.
# They cover a good fetch, a download of the wrong size, of the wrong
# hash and of a known bad copy, a file the server lacks, a file already
# present and one of the wrong bytes under the right name, -b and -L, a
# rerun, an interrupted download, the exit status, the command line, and
# the curl arguments. The shared media table's own rules are checked
# against the real table.

require_relative "support"
require "cm2fe/fetch"
require "cm2fe/media"
require "digest"
require "fileutils"
require "json"
require "open3"
require "rbconfig"
require "tmpdir"

FETCH = File.join(TOOLS_DIR, "cm2-fetch")
Medium = Cm2fe::Media::Medium
MEDIA = Cm2fe::Media::MEDIA

# ---- the shared table -------------------------------------------------------

check("every medium has its own plain file name, which cm2-fetch can " \
      "store it under in the directory",
      MEDIA.map(&:file).uniq.size == MEDIA.size &&
        MEDIA.all? { |medium| medium.file.match?(/\A[A-Za-z0-9][A-Za-z0-9._-]*\z/) },
      MEDIA.map(&:file).inspect)
check("every medium is fetched over https, from an address with no " \
      "space or quote in it",
      MEDIA.all? { |medium| medium.url.match?(%r{\Ahttps://[!#-&(-~]+\z}) },
      MEDIA.map(&:url).inspect)
check("no two media have one size",
      MEDIA.map(&:bytes).uniq.size == MEDIA.size)

# ---- the stand-in curl ------------------------------------------------------

# The stand-in: it appends its arguments, as one JSON array, to the log
# FAKE_CURL_LOG names, and writes to its standard output the file of
# FAKE_CURL_SERVED named as the last path component of its last
# argument, the address. A file the directory lacks makes it exit 22 as
# curl --fail does for a 404. The address whose last component
# FAKE_CURL_INTERRUPT names gets half its file, then the stand-in sends
# SIGINT to its process group, as a Ctrl-C at the terminal would, and
# waits for it. The address whose last component FAKE_CURL_FLAKY names
# gets half its file and exit status 28, a stalled transfer, the first
# time, and the whole file after that.
FAKE_CURL = <<~RUBY
  #!#{RbConfig.ruby}
  require "json"
  File.open(ENV.fetch("FAKE_CURL_LOG"), "a") { |log| log.puts(JSON.generate(ARGV)) }
  name = File.basename(ARGV.last)
  path = File.join(ENV.fetch("FAKE_CURL_SERVED"), name)
  unless File.file?(path)
    warn "curl: (22) The requested URL returned error: 404"
    exit 22
  end
  bytes = File.binread(path)
  $stdout.binmode
  flaky_mark = "\#{ENV.fetch('FAKE_CURL_LOG')}.flaky"
  if name == ENV["FAKE_CURL_FLAKY"] && !File.exist?(flaky_mark)
    File.write(flaky_mark, "")
    $stdout.write(bytes.byteslice(0, bytes.bytesize / 2))
    warn "curl: (28) Operation too slow."
    exit 28
  end
  if name == ENV["FAKE_CURL_INTERRUPT"]
    $stdout.write(bytes.byteslice(0, bytes.bytesize / 2))
    $stdout.flush
    Process.kill("INT", 0)
    sleep 30
    exit 1
  end
  $stdout.write(bytes)
RUBY

# A medium of the test's own, served by the stand-in: name, its file, the
# bytes it must hold, whether the build needs it, and its known bad
# copies.
def test_medium(name, file, contents, required:, known_bad: {})
  Medium.new(name: name, file: file, what: "the test's #{name}",
             installs: "the test's #{name} software", bytes: contents.bytesize,
             sha256: Digest::SHA256.hexdigest(contents), required: required,
             url: "https://media.invalid/pub/#{file}", known_bad: known_bad)
end

GOOD = "the required medium's bytes\n"
OPTIONAL = "an optional medium's bytes\n"
SHORT = "a medium the server serves cut short\n"
LONG = "a medium the server serves with more\n!"
HASHED = "a medium the server serves altered\n"
DAMAGED = "the damaged copy's bytes, one size\n"
KNOWN_BAD = "the damaged copy's bytez, one size\n"
UNSERVED = "a medium the server lacks, of no size else\n"

MEDIA_UNDER_TEST = [
  test_medium("good", "good.bin", GOOD, required: true),
  test_medium("optional", "optional.bin", OPTIONAL, required: false),
  test_medium("short", "short.bin", SHORT, required: false),
  test_medium("long", "long.bin", LONG, required: false),
  test_medium("hashed", "hashed.bin", HASHED, required: false),
  test_medium("damaged", "damaged.bin", DAMAGED, required: false,
              known_bad: { Digest::SHA256.hexdigest(KNOWN_BAD) => "is the damaged copy" }),
  test_medium("unserved", "unserved.bin", UNSERVED, required: false)
].freeze

# What the stand-in serves for each medium: the right bytes for good and
# optional, and for the others what their names say.
SERVED = {
  "good.bin" => GOOD, "optional.bin" => OPTIONAL,
  "short.bin" => SHORT.byteslice(0, 10), "long.bin" => "#{LONG}and more",
  "hashed.bin" => HASHED.tr("a", "b"), "damaged.bin" => KNOWN_BAD
}.freeze

# One run of cm2-fetch: its standard output and error, its exit status,
# and the stand-in's invocations, each its argument list.
Run = Data.define(:out, :err, :status, :calls)

# A world for the runs: the stand-in on PATH, the files it serves, its
# log, and the driver that runs cm2-fetch over the test's media.
class World
  attr_reader :root

  def initialize(root)
    @root = root
    bin = File.join(root, "bin")
    @served = File.join(root, "served")
    @log = File.join(root, "curl.log")
    @driver = File.join(root, "driver.rb")
    [bin, @served].each { |dir| Dir.mkdir(dir) }
    File.write(File.join(bin, "curl"), FAKE_CURL)
    File.chmod(0o755, File.join(bin, "curl"))
    SERVED.each { |name, bytes| File.binwrite(File.join(@served, name), bytes) }
    File.binwrite(File.join(root, "media.marshal"), Marshal.dump(MEDIA_UNDER_TEST))
    File.write(@driver, <<~RUBY)
      load #{FETCH.inspect}
      exit main(ARGV, Marshal.load(File.binread(#{File.join(root, 'media.marshal').inspect})))
    RUBY
    @path = "#{bin}:#{ENV.fetch('PATH')}"
  end

  # Run cm2-fetch with argv in its own process group, so that the
  # stand-in's SIGINT reaches it and not the test; interrupt names the
  # file whose download the stand-in interrupts, flaky the one whose
  # first download stalls, and path the PATH cm2-fetch finds curl on.
  def fetch(*argv, interrupt: nil, flaky: nil, path: @path)
    File.write(@log, "")
    env = { "PATH" => path, "FAKE_CURL_LOG" => @log,
            "FAKE_CURL_SERVED" => @served, "FAKE_CURL_INTERRUPT" => interrupt,
            "FAKE_CURL_FLAKY" => flaky }
    out, err, status = Open3.capture3(env, RbConfig.ruby, @driver, *argv,
                                      chdir: @root, pgroup: true)
    calls = File.readlines(@log).map { |line| JSON.parse(line) }
    Run.new(out: out, err: err, status: status, calls: calls)
  end

  # The files a run asked the stand-in for, by name.
  def self.fetched(run)
    run.calls.map { |call| File.basename(call.last) }
  end
end

def contents(dir)
  Dir.children(dir).sort
end

Dir.mktmpdir("fetch-") do |tmp|
  world = World.new(File.realpath(tmp))
  media = File.join(world.root, "media")

  # A first run into a directory it makes: the good media are fetched,
  # every bad download is removed, and only an optional medium failed,
  # so the run succeeds. The first download of good.bin stalls half way.
  run = world.fetch(media, flaky: "good.bin")
  check("a first run fetches every medium and succeeds when only optional " \
        "ones fail", run.status.exitstatus.zero?, run.err)
  check("it asks for each medium in the table's order, trying a failed " \
        "download #{Cm2fe::Fetch::ATTEMPTS} times in all",
        World.fetched(run) ==
          ["good.bin", *MEDIA_UNDER_TEST.map(&:file),
           *(["unserved.bin"] * (Cm2fe::Fetch::ATTEMPTS - 1))],
        run.calls.inspect)
  check("a download tried again after a stall starts the file afresh",
        run.err.include?("curl: (28) Operation too slow.\n") &&
          !run.err.include?("good.bin: ") &&
          File.binread(File.join(media, "good.bin")) == GOOD,
        run.err)
  check("only the media whose bytes matched are kept, under their file " \
        "names, and no temporary file is left",
        contents(media) == %w[good.bin optional.bin] &&
          File.binread(File.join(media, "good.bin")) == GOOD &&
          File.binread(File.join(media, "optional.bin")) == OPTIONAL,
        contents(media).inspect)
  total = MEDIA_UNDER_TEST.sum(&:bytes)
  check("it prints the total first, then each file's name, size and " \
        "address before it fetches it",
        run.out.lines.first == "fetching 7 files, #{total} bytes\n" &&
          MEDIA_UNDER_TEST.all? do |medium|
            run.out.include?("#{medium.file}, #{medium.bytes} bytes, " \
                             "#{medium.what}, from #{medium.url}\n")
          end,
        run.out)
  short, long, hashed, damaged, unserved = MEDIA_UNDER_TEST.drop(2)
  check("a download of the wrong size is removed, with its size",
        run.err.include?("cm2-fetch: short.bin: removed: 10 bytes, not " \
                         "the #{short.bytes} it must have\n"), run.err)
  check("a download longer than its size is removed",
        run.err.include?("cm2-fetch: long.bin: removed: " \
                         "#{SERVED['long.bin'].bytesize} bytes, not the " \
                         "#{long.bytes} it must have\n"), run.err)
  check("a download of the wrong hash is removed, with both hashes",
        run.err.include?("cm2-fetch: hashed.bin: removed: " \
                         "#{hashed.unmatched_text(Digest::SHA256.hexdigest(SERVED['hashed.bin']))}\n"),
        run.err)
  check("a known bad copy is removed, with the reason it is refused",
        run.err.include?("cm2-fetch: damaged.bin: removed: is the damaged copy\n"),
        run.err)
  check("a download curl fails is reported, with curl's own message",
        run.err.include?("curl: (22) The requested URL returned error: 404\n") &&
          run.err.include?("cm2-fetch: unserved.bin: curl failed (exit 22)\n"),
        run.err)
  check("the media directory is made", File.directory?(media))

  first_call = run.calls.first
  check("curl reads no configuration file, fails on an HTTP error, " \
        "follows redirects over https only, leaves retries to cm2-fetch, " \
        "gives up on a stall, and stops past the " \
        "medium's size",
        first_call.first == "-q" &&
          %w[--fail --location].all? { |flag| first_call.include?(flag) } &&
          first_call.each_cons(2).include?(["--proto", "=https"]) &&
          first_call.each_cons(2).include?(["--proto-redir", "=https"]) &&
          !first_call.include?("--retry") &&
          first_call.include?("--speed-limit") && first_call.include?("--speed-time") &&
          first_call.each_cons(2).include?(["--max-filesize", GOOD.bytesize.to_s]) &&
          first_call.last == MEDIA_UNDER_TEST.first.url,
        first_call.inspect)

  # A rerun checks what is there and fetches only what is missing.
  run = world.fetch(media)
  check("a rerun fetches only the media still missing",
        run.status.exitstatus.zero? &&
          World.fetched(run) ==
            [short, long, hashed, damaged].map(&:file) +
            [unserved.file] * Cm2fe::Fetch::ATTEMPTS,
        run.calls.inspect)
  check("a rerun names each medium already present",
        run.out.include?("good.bin: present\n") &&
          run.out.include?("optional.bin: present\n") &&
          run.out.include?("fetching 5 files, #{[short, long, hashed, damaged, unserved].sum(&:bytes)} bytes\n"),
        run.out)

  # -L lists and fetches nothing; -b takes the base media alone.
  FileUtils.rm_f(File.join(media, "good.bin"))
  run = world.fetch("-L", media)
  check("-L fetches nothing", run.status.exitstatus.zero? && run.calls.empty? &&
                                contents(media) == %w[optional.bin], run.inspect)
  check("-L lists what a run would fetch, with each file's size and address",
        run.out.lines.first(2) == ["optional.bin: present\n",
                                   "would fetch 6 files, #{total - OPTIONAL.bytesize} bytes\n"] &&
          run.out.include?("good.bin, #{GOOD.bytesize} bytes, the test's good, " \
                           "from https://media.invalid/pub/good.bin\n") &&
          !run.out.include?("optional.bin,"),
        run.out)
  run = world.fetch("-Lb", media)
  check("-Lb lists the required media alone",
        run.calls.empty? &&
          run.out == "would fetch 1 file, #{GOOD.bytesize} bytes\n" \
                     "good.bin, #{GOOD.bytesize} bytes, the test's good, " \
                     "from https://media.invalid/pub/good.bin\n",
        run.out)
  other = File.join(world.root, "other")
  run = world.fetch("-L", other)
  check("-L makes no directory", run.status.exitstatus.zero? && !File.exist?(other),
        run.inspect)
  run = world.fetch("-b", media)
  check("-b fetches the base media alone",
        run.status.exitstatus.zero? && World.fetched(run) == ["good.bin"] &&
          contents(media) == %w[good.bin optional.bin],
        run.inspect)

  # A wrong file under a medium's name is left alone, and a required one
  # fails the run.
  File.binwrite(File.join(media, "good.bin"), "not the good bytes\n")
  File.binwrite(File.join(media, "damaged.bin"), KNOWN_BAD)
  run = world.fetch(media)
  check("a wrong file under a medium's name is reported and left alone, " \
        "not fetched again",
        File.binread(File.join(media, "good.bin")) == "not the good bytes\n" &&
          File.binread(File.join(media, "damaged.bin")) == KNOWN_BAD &&
          !World.fetched(run).include?("good.bin") &&
          !World.fetched(run).include?("damaged.bin") &&
          run.err.include?("cm2-fetch: leaving good.bin alone: 19 bytes, " \
                           "not the #{GOOD.bytesize} it must have\n") &&
          run.err.include?("cm2-fetch: leaving damaged.bin alone: is the damaged copy\n"),
        run.err)
  check("a required medium still missing at the end fails the run, " \
        "naming it",
        run.status.exitstatus == 1 &&
          run.err.end_with?("cm2-fetch: #{media} lacks the media the build " \
                            "needs: good.bin\n"),
        run.err)

  # A required medium the server lacks fails the run too.
  FileUtils.rm_f(File.join(media, "good.bin"))
  FileUtils.rm_f(File.join(world.root, "served", "good.bin"))
  run = world.fetch("-b", media)
  check("a required medium that cannot be fetched fails the run",
        run.status.exitstatus == 1 && !File.exist?(File.join(media, "good.bin")) &&
          run.err.include?("cm2-fetch: good.bin: curl failed (exit 22)\n"),
        run.err)
  File.binwrite(File.join(world.root, "served", "good.bin"), GOOD)

  # A Ctrl-C during a download leaves neither the file nor a temporary.
  run = world.fetch("-b", media, interrupt: "good.bin")
  check("an interrupted download leaves no file under its name and no " \
        "temporary file",
        run.status.exitstatus == 1 && World.fetched(run) == ["good.bin"] &&
          contents(media) == %w[damaged.bin optional.bin] &&
          run.err.end_with?("cm2-fetch: interrupted by SIGINT\n"),
        [run.err, contents(media)].inspect)
  run = world.fetch("-b", media)
  check("the run after an interruption fetches the file",
        run.status.exitstatus.zero? &&
          File.binread(File.join(media, "good.bin")) == GOOD,
        run.inspect)

  # A curl that cannot be started fails the download, and leaves nothing.
  FileUtils.rm_f(File.join(media, "good.bin"))
  run = world.fetch("-b", media, path: File.join(world.root, "served"))
  check("a curl that cannot be started is reported, and leaves no file",
        run.status.exitstatus == 1 &&
          run.err.include?("cm2-fetch: good.bin: cannot run curl: No such file or directory\n") &&
          contents(media) == %w[damaged.bin optional.bin],
        [run.err, contents(media)].inspect)

  # A symbolic link to the medium is the medium; a directory under its
  # name is left alone.
  File.symlink(File.join(world.root, "served", "good.bin"), File.join(media, "good.bin"))
  FileUtils.rm_f(File.join(media, "optional.bin"))
  Dir.mkdir(File.join(media, "optional.bin"))
  run = world.fetch(media)
  check("a symbolic link to the medium counts as the medium",
        run.out.include?("good.bin: present\n") && !World.fetched(run).include?("good.bin"),
        run.out)
  check("a directory under a medium's name is left alone",
        run.err.include?("cm2-fetch: leaving optional.bin alone: " \
                         "#{File.join(media, 'optional.bin')}: not a regular file\n") &&
          File.directory?(File.join(media, "optional.bin")) &&
          !World.fetched(run).include?("optional.bin"),
        run.err)

  # A dangling symbolic link under a medium's name is left alone.
  FileUtils.rm_f(File.join(media, "good.bin"))
  File.symlink(File.join(world.root, "nowhere"), File.join(media, "good.bin"))
  run = world.fetch("-b", media)
  check("a dangling symbolic link under a medium's name is left alone",
        run.status.exitstatus == 1 && run.calls.empty? &&
          File.symlink?(File.join(media, "good.bin")) &&
          run.err.include?("cm2-fetch: leaving good.bin alone: No such file or directory\n"),
        run.err)
  FileUtils.rm_f(File.join(media, "good.bin"))

  # The command line.
  run = world.fetch("-L", "--", "-media")
  check("-- ends the flags, so a directory may start with a dash",
        run.status.exitstatus.zero? && run.out.start_with?("would fetch "), run.inspect)
  run = world.fetch("-b", "~media")
  check("a directory that starts with a tilde is a relative name, not a home",
        run.status.exitstatus.zero? &&
          File.binread(File.join(world.root, "~media", "good.bin")) == GOOD,
        run.inspect)
  {
    [] => "cm2-fetch: one directory is needed",
    [media, media] => "cm2-fetch: one directory is needed",
    ["-x", media] => "cm2-fetch: unknown option -x",
    ["-L-", media] => "cm2-fetch: unknown option --",
    [""] => "cm2-fetch: the directory has no name"
  }.each do |argv, message|
    run = world.fetch(*argv)
    check("cm2-fetch #{argv.join(' ')}: refused with #{message.inspect}",
          run.status.exitstatus == 1 && run.calls.empty? &&
            run.err == "#{message}\nusage: cm2-fetch [-bL] dir\n",
          run.err)
  end
  run = world.fetch("-bL", media)
  check("flags combine in either order", run.status.exitstatus.zero? && run.calls.empty?,
        run.inspect)
end

finish("test-fetch")
