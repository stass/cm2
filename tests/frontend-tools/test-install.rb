# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# make install and make uninstall (design-frontend.md section 7.7), into
# a staging DESTDIR with PREFIX /usr/local, run from the tree under
# umask 077, so that no mode is the installer's umask's:
#
# - a relative PREFIX, one with a ".." component or a space, and a build
#   other than the default are refused, with nothing written; install
#   and uninstall refuse a directory of cm2's own that is a symbolic
#   link, and remove nothing through it;
# - the layout: the native tools and the user commands' relative links in
#   bin, the Ruby tools in the tree's layout in libexec/cm2 with its
#   revision file, the configurations in share/cm2/conf and the README,
#   licence and third-party notices in share/doc/cm2, nothing else,
#   every file 0755 or 0644 and every directory 0755;
# - every installed file is ASCII but the native tools and what
#   tests/check-ascii.sh exempts in the tree, Markdown and the vendored
#   three.js; and no installed file, the native tools included, names
#   the tree it was built in;
# - a second install over the first exits 0 and writes the same files;
# - the installed commands, from an environment that holds none of cm2's
#   variables and a PATH of the installed bin, a directory holding only
#   Ruby, and the system's directories: each prints its usage,
#   cm2-fetch -L lists the media, cm2-xchg packs and unpacks a file, and
#   cm2-launcher run -c cm2-8k and cm2-mkimage -c cm2-8k read the shipped
#   configuration, the launcher through cm2-emu config, and stop at the
#   missing cm2-qemu installation or media;
# - with the installed bin off PATH, cm2-launcher still finds the
#   installed cm2-emu beside it, and fails naming where it looked once
#   that cm2-emu is gone; a bare name with no shipped file is refused
#   naming the file;
# - make uninstall leaves no file of cm2's and no directory of its own,
#   and leaves another program's file in bin.
#
# It installs the default build, and skips when that build lacks a tool.
#
#     ruby tests/frontend-tools/test-install.rb

require_relative "support"
require "fileutils"
require "open3"
require "rbconfig"
require "tmpdir"

TEST_NAME = "test-install"
REPO_DIR = File.expand_path("../..", __dir__)
PREFIX = "/usr/local"
NATIVE_TOOLS = %w[cm2-assets cm2-bench cm2-dis cm2-emu cm2-nano].freeze
COMMANDS = %w[cm2-fetch cm2-launcher cm2-mkimage cm2-xchg].freeze
DOCS = %w[README.md LICENSE softfloat-COPYING.txt
          freebsd-sha2-NOTICE.txt].freeze

missing = NATIVE_TOOLS.reject do |name|
  File.executable?(File.join(REPO_DIR, "build", "default", "bin", name))
end
unless missing.empty?
  puts "skip: build/default lacks #{missing.join(', ')}; build it with " \
       "make first"
  finish(TEST_NAME)
end

# The caller's environment without make's own variables, so the nested
# make starts afresh, and without any of cm2's, so the installed copy is
# shown to need none.
def clean_env(path: nil)
  unset = ENV.keys.select do |name|
    name.start_with?("CM2_") ||
      %w[MAKEFLAGS MFLAGS MAKELEVEL MAKEOVERRIDES RUBYLIB RUBYOPT VARIANT
         XDG_STATE_HOME].include?(name)
  end
  env = unset.to_h { |name| [name, nil] }
  path ? env.merge("PATH" => path) : env
end

# make with the default build whatever the caller's VARIANT, then
# settings, which may override it.
def run_make(target, destdir, *settings, prefix: PREFIX)
  Open3.capture2e(clean_env, "make", "-C", REPO_DIR, "--no-print-directory",
                  target, "VARIANT=default", "DESTDIR=#{destdir}",
                  "PREFIX=#{prefix}", *settings, umask: 0o077)
end

# Every file and link under dir, as paths relative to it, sorted; with
# directories: true, every directory instead.
def tree_entries(dir, directories: false)
  return [] unless File.directory?(dir)

  Dir.glob("**/*", File::FNM_DOTMATCH, base: dir).select do |entry|
    path = File.join(dir, entry)
    next false if File.basename(entry) == "."

    directories == (File.directory?(path) && !File.symlink?(path))
  end.sort
end

def mode_of(path)
  File.lstat(path).mode & 0o7777
end

# What the tree says make install writes into libexec/cm2.
def expected_libexec
  frontend = COMMANDS.map { |name| "tools/frontend/#{name}" } +
             Dir.glob("tools/frontend/lib/cm2fe/*.rb", base: REPO_DIR) +
             ["tools/frontend/guest/setup.sh"]
  panel = ["tools/panel/cm2-panel"] +
          Dir.glob("tools/panel/lib/cm2panel/*.rb", base: REPO_DIR) +
          Dir.glob("tools/panel/web/*", base: REPO_DIR)
  threejs = Dir.glob("third_party/threejs/**/*", base: REPO_DIR).select do |entry|
    File.file?(File.join(REPO_DIR, entry))
  end
  (frontend + panel + threejs + ["revision"]).sort
end

def expected_files
  confs = Dir.glob("tools/frontend/conf/*.conf", base: REPO_DIR).map do |entry|
    "share/cm2/conf/#{File.basename(entry)}"
  end
  bin = (NATIVE_TOOLS + COMMANDS).map { |name| "bin/#{name}" }
  libexec = expected_libexec.map { |entry| "libexec/cm2/#{entry}" }
  docs = DOCS.map { |name| "share/doc/cm2/#{name}" }
  (bin + libexec + confs + docs).sort
end

# The status of a program that could not be started.
NotStarted = Struct.new(:exitstatus) do
  def success?
    false
  end
end

# Run an installed program, by an argument vector and never a shell; one
# that cannot be started, such as a command missing from PATH, reads as a
# failure with the reason.
def run_installed(env, program, *args, chdir:)
  Open3.capture3(env, [program, File.basename(program)], *args,
                 chdir: chdir, stdin_data: "")
rescue SystemCallError => e
  ["", "#{program}: #{e.message}", NotStarted.new(nil)]
end

# Under /tmp, since cm2-mkimage refuses an output whose runs' socket
# paths would pass the platform's limit.
Dir.mktmpdir("cm2-install-", "/tmp") do |scratch|
  destdir = File.join(scratch, "x")
  root = File.join(destdir, PREFIX.delete_prefix("/"))
  bin = File.join(root, "bin")
  work = File.join(scratch, "work")
  FileUtils.mkdir_p(work)

  output, status = run_make("install", destdir, prefix: "usr/local")
  check("make install refuses a relative PREFIX",
        !status.success? && output.include?("PREFIX must be an absolute " \
                                            "path") &&
          !File.exist?(destdir),
        output)
  output, status = run_make("install", destdir, prefix: "/usr/../local")
  check("make install refuses a PREFIX with a .. component",
        !status.success? && output.include?("no .. component") &&
          !File.exist?(destdir),
        output)
  output, status = run_make("install", destdir, prefix: "/usr/lo cal")
  check("make install refuses a PREFIX the shell would read as more than " \
        "a word",
        !status.success? && !File.exist?(destdir), output)
  elsewhere = File.join(scratch, "elsewhere")
  FileUtils.mkdir_p([File.join(root, "share", "cm2"), elsewhere])
  File.symlink(elsewhere, File.join(root, "share", "cm2", "conf"))
  output, status = run_make("install", destdir)
  check("make install refuses a directory of cm2's own that is a " \
        "symbolic link",
        !status.success? && output.include?("is a symbolic link") &&
          Dir.empty?(elsewhere),
        output)
  File.write(File.join(elsewhere, "cm2-8k.conf"), "")
  output, status = run_make("uninstall", destdir)
  check("make uninstall refuses it too, and removes nothing through it",
        !status.success? && output.include?("is a symbolic link") &&
          File.exist?(File.join(elsewhere, "cm2-8k.conf")),
        output)
  FileUtils.rm_rf([destdir, elsewhere])
  output, status = run_make("install", destdir, "VARIANT=asan")
  check("make install refuses a build other than the default",
        !status.success? && output.include?("takes the default build") &&
          !File.exist?(destdir),
        output)

  output, status = run_make("install", destdir)
  check("make install exits 0", status.success?, output)

  installed = tree_entries(root)
  check("make install writes exactly the layout's files",
        installed == expected_files,
        "extra: #{installed - expected_files}\n" \
        "missing: #{expected_files - installed}")


  links_ok = COMMANDS.all? do |name|
    path = File.join(bin, name)
    File.symlink?(path) &&
      File.readlink(path) == "../libexec/cm2/tools/frontend/#{name}" &&
      File.file?(path)
  end
  check("each user command in bin is a relative link to libexec/cm2",
        links_ok, COMMANDS.map { |name| File.join(bin, name) })

  executable = NATIVE_TOOLS.map { |name| "bin/#{name}" } +
               (COMMANDS.map { |name| "libexec/cm2/tools/frontend/#{name}" } +
                ["libexec/cm2/tools/panel/cm2-panel"])
  wrong_modes = installed.to_h do |entry|
    path = File.join(root, entry)
    [entry, File.symlink?(path) ? :link : mode_of(path)]
  end
  wrong_modes.reject! do |entry, mode|
    mode == :link || mode == (executable.include?(entry) ? 0o755 : 0o644)
  end
  check("under umask 077, programs are installed 0755 and every other " \
        "file 0644",
        wrong_modes.empty?, wrong_modes)
  wrong_dirs = tree_entries(destdir, directories: true).reject do |entry|
    mode_of(File.join(destdir, entry)) == 0o755
  end
  check("under umask 077, every directory install makes is 0755",
        wrong_dirs.empty?, wrong_dirs)

  native = NATIVE_TOOLS.map { |name| "bin/#{name}" }
  not_ascii = installed.reject do |entry|
    path = File.join(root, entry)
    native.include?(entry) || File.symlink?(path) ||
      entry.end_with?(".md") ||
      entry.start_with?("libexec/cm2/third_party/threejs/") ||
      File.binread(path).bytes.all? { |byte| byte < 0x80 }
  end
  check("every installed file but the native tools, Markdown and three.js " \
        "is ASCII",
        not_ascii.empty?, not_ascii)

  tree_names = [REPO_DIR, File.realpath(REPO_DIR)].uniq
  naming_tree = installed.select do |entry|
    path = File.join(root, entry)
    next false if File.symlink?(path)

    bytes = File.binread(path)
    tree_names.any? { |name| bytes.include?(name.b) }
  end
  check("no installed file names the tree it was built in",
        naming_tree.empty?, naming_tree)

  revision_path = File.join(root, "libexec/cm2/revision")
  revision = File.file?(revision_path) ? File.read(revision_path) : ""
  check("the revision file holds one revision line",
        revision.match?(/\A[0-9A-Za-z._-]{1,128}\n\z/), revision.inspect)

  output, status = run_make("install", destdir)
  check("make install over an installed copy exits 0 and writes the " \
        "same files",
        status.success? && tree_entries(root) == expected_files, output)

  # Ruby alone, in a directory of its own, so that the installed
  # commands' "#!/usr/bin/env ruby" finds it and nothing else of cm2's
  # comes with it.
  ruby_dir = File.join(scratch, "ruby")
  Dir.mkdir(ruby_dir)
  File.symlink(RbConfig.ruby, File.join(ruby_dir, "ruby"))
  system_path = [ruby_dir, "/usr/bin", "/bin"].join(":")
  others = %w[/usr/bin /bin].select { |dir| File.exist?(File.join(dir, "cm2-emu")) }
  check("no cm2-emu is on the test's system PATH", others.empty?, others)
  env = clean_env(path: "#{bin}:#{system_path}")

  # The Ruby commands print their usage when given nothing; the native
  # tools, given an unknown option (cm2-bench with no options would run).
  (COMMANDS + NATIVE_TOOLS).each do |name|
    args = NATIVE_TOOLS.include?(name) ? ["-%"] : []
    out, err, st = run_installed(env, name, *args, chdir: work)
    check("installed #{name} prints its usage",
          !st.success? && "#{out}#{err}".include?("usage: #{name}"),
          [st, out, err])
  end

  media = File.join(work, "media")
  Dir.mkdir(media)
  out, err, st = run_installed(env, "cm2-fetch", "-L", "media", chdir: work)
  check("installed cm2-fetch -L lists the media without fetching",
        st.success? && out.include?("solaris112sparc.iso") &&
          Dir.empty?(media),
        [st, out, err])

  _, err, st = run_installed(env, "cm2-mkimage", "-c", "cm2-8k", "-m",
                             "media", "-o", "image", chdir: work)
  check("installed cm2-mkimage -c cm2-8k reads the shipped configuration " \
        "and stops at the missing media",
        st.exitstatus == 1 && err.include?("solaris112sparc.iso") &&
          !err.include?("cm2-8k"),
        [st, err])

  File.write(File.join(work, "hello.txt"), "hello\n")
  _, err, st = run_installed(env, "cm2-xchg", "pack", "-o", "x.disk",
                             "hello.txt", chdir: work)
  check("installed cm2-xchg packs a file", st.success?, err)
  _, err, st = run_installed(env, "cm2-xchg", "unpack", "x.disk", "out",
                             chdir: work)
  unpacked = File.join(work, "out", "hello.txt")
  check("installed cm2-xchg unpacks it",
        st.success? && File.file?(unpacked) && File.read(unpacked) == "hello\n",
        err)

  no_qemu = "no cm2-qemu installation: give -q or set CM2_QEMU"
  _, err, st = run_installed(env, "cm2-launcher", "run", "-c", "cm2-8k",
                             "-S", "session", chdir: work)
  check("installed cm2-launcher run -c cm2-8k reads the shipped " \
        "configuration and runs cm2-emu config, then stops at cm2-qemu",
        st.exitstatus == 1 && err.include?(no_qemu), [st, err])

  _, err, st = run_installed(env, "cm2-launcher", "run", "-c", "cm2-99k",
                             "-S", "session", chdir: work)
  conf = File.join(root, "share/cm2/conf/cm2-99k.conf")
  check("a bare name with no shipped configuration is refused naming " \
        "its file",
        st.exitstatus == 1 && err.include?(conf) && !err.include?(no_qemu),
        [st, err])

  off_path = clean_env(path: system_path)
  launcher = File.join(bin, "cm2-launcher")
  _, err, st = run_installed(off_path, launcher, "run", "-c", "cm2-8k",
                             "-S", "session", chdir: work)
  check("with bin off PATH, the launcher finds the cm2-emu installed " \
        "beside it",
        st.exitstatus == 1 && err.include?(no_qemu), [st, err])

  emu = File.join(bin, "cm2-emu")
  File.rename(emu, "#{emu}.away") if File.exist?(emu)
  _, err, st = run_installed(off_path, launcher, "run", "-c", "cm2-8k",
                             "-S", "session", chdir: work)
  File.rename("#{emu}.away", emu) if File.exist?("#{emu}.away")
  check("with no cm2-emu beside it either, the launcher fails naming " \
        "where it looked",
        st.exitstatus == 1 &&
          err.include?("no cm2-emu on PATH or at #{File.realpath(bin)}/"),
        [st, err])
  check("no launch made a session or a run directory",
        Dir.children(work).sort == %w[hello.txt media out x.disk],
        Dir.children(work))

  foreign = File.join(bin, "another-program")
  File.write(foreign, "")
  output, status = run_make("uninstall", destdir)
  check("make uninstall exits 0", status.success?, output)
  left = tree_entries(root)
  check("make uninstall leaves no file of cm2's, and another program's",
        left == ["bin/another-program"], left)
  own_dirs = %w[libexec/cm2 share/cm2 share/doc/cm2].select do |dir|
    File.exist?(File.join(root, dir))
  end
  check("make uninstall removes the directories of cm2's own",
        own_dirs.empty?, own_dirs)
end

finish(TEST_NAME)
