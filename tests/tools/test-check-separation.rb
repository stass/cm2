#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
# check-separation: exempt (its fixtures name the paths the checker looks for)
#
# Tests for tests/check-separation.rb. Each case builds a throwaway cm2
# checkout, with or without a historical repository beside it that
# CM2_HISTORICAL_DIR names, and runs the checker inside it. Git runs
# without the user's global and system configuration.
#
#     ruby tests/tools/test-check-separation.rb

require "digest"
require "fileutils"
require "open3"
require "tmpdir"

CHECKER = File.expand_path("../check-separation.rb", __dir__)
GIT_ENV = {"GIT_CONFIG_GLOBAL" => File::NULL, "GIT_CONFIG_NOSYSTEM" => "1"}.freeze

def run!(dir, *argv)
  out, status = Open3.capture2e(GIT_ENV, *argv, chdir: dir)
  raise "#{argv.join(' ')} failed in #{dir}:\n#{out}" unless status.success?

  out
end

# Creates a git repository at dir and commits files (path => content;
# a content of [:link, target] makes a symbolic link). Returns HEAD.
def repo(dir, files)
  FileUtils.mkdir_p(dir)
  run!(dir, "git", "init", "-q")
  run!(dir, "git", "config", "user.email", "test@example.invalid")
  run!(dir, "git", "config", "user.name", "test")
  files.each do |path, content|
    full = File.join(dir, path)
    FileUtils.mkdir_p(File.dirname(full))
    if content.is_a?(Array)
      File.symlink(content[1], full)
    else
      File.write(full, content)
    end
  end
  run!(dir, "git", "add", "-A")
  run!(dir, "git", "commit", "-q", "--allow-empty", "-m", "fixture")
  run!(dir, "git", "rev-parse", "HEAD").chomp
end

# Builds cm2 (files). With historical files, a repository holding them is
# made beside it, at ../historical, and named by CM2_HISTORICAL_DIR (an
# absolute path), by a .research link at cm2's root (name: :link), or by
# neither (name: :none); without, the variable is unset unless env sets
# it. A gitlink path adds a gitlink to cm2's index. Yields the checker's
# output and status, run from subdir of the cm2 checkout.
def with_case(cm2:, historical: nil, name: :env, gitlink: nil, subdir: ".", env: {}, delete: [])
  Dir.mktmpdir("check-separation-") do |tmp|
    root = File.join(tmp, "cm2")
    repo(root, cm2)
    case_env = {"CM2_HISTORICAL_DIR" => nil, "CM2_REQUIRE_HISTORICAL" => nil}
    if historical
      hist = File.join(tmp, "historical")
      repo(hist, historical)
      case_env["CM2_HISTORICAL_DIR"] = hist if name == :env
      File.symlink("../historical", File.join(root, ".research")) if name == :link
    end
    run!(root, "git", "update-index", "--add", "--cacheinfo", "160000,#{'1' * 40},#{gitlink}") if gitlink
    delete.each { |path| File.delete(File.join(root, path)) }
    dir = File.join(root, subdir)
    FileUtils.mkdir_p(dir)
    out, status = Open3.capture2e(GIT_ENV.merge(case_env, env), "ruby", CHECKER, chdir: dir)
    yield out, status
  end
end

$failures = 0

def expect(name, ok, detail)
  puts "#{ok ? 'ok' : 'FAIL'}: #{name}"
  return if ok

  puts detail.gsub(/^/, "    ")
  $failures += 1
end

page = "a page of a manual, long enough to count\n"
own = {"src/a.c" => "int a;\n", "tests/empty.txt" => "", "tests/one.txt" => "one\n"}
third_party = {"manual.txt" => page, "empty.log" => "", "one.txt" => "one\n"}

with_case(cm2: own, historical: third_party) do |out, status|
  expect("clean tree passes; empty and tiny identical files are ignored",
         status.success? && out.include?("check-separation: ok"), out)
end

with_case(cm2: own.merge("docs/copy.txt" => page), historical: third_party, subdir: "src") do |out, status|
  expect("an identical file fails, also when run from a subdirectory",
         !status.success? && out.include?("docs/copy.txt: same content as historical/manual.txt"), out)
end

big = "#{'x' * 4096}\n"
other = "#{'y' * 4096}\n"
pointer = "version https://git-lfs.github.com/spec/v1\n" \
          "oid sha256:#{Digest::SHA256.hexdigest(big)}\nsize #{big.bytesize}\n"
with_case(cm2: own.merge("tests/data/big.bin" => big, "tests/data/other.bin" => other),
          historical: third_party.merge("big.bin" => pointer)) do |out, status|
  expect("a file matching an LFS pointer fails; same size, other content passes",
         !status.success? && out.include?("tests/data/big.bin: same content as historical/big.bin") &&
           !out.include?("other.bin"), out)
end

with_case(cm2: own.merge("link" => [:link, "historical/a-target-name-long-enough-to-compare.txt"]),
          historical: third_party.merge("link" => [:link, "historical/a-target-name-long-enough-to-compare.txt"],
                                        "target.txt" => "historical/a-target-name-long-enough-to-compare.txt")) do |out, status|
  expect("symbolic links are not compared or followed", status.success?, out)
end

code = {
  "src/b.c" => "/* see historical/notes/x.md */\n" \
               " * \"historical/y\" in a block comment\n" \
               "// and .research/z\n" \
               "#include \"../historical/x.h\"\n" \
               "#define P \"historical/y\"\n" \
               "*p = \"historical/z\";\n" \
               "int historical_x; const char *q = \"/historically\";\n",
  "tools/c.rb" => "# cites .research/notes\npath = '.research/x'\nrc = '.researchrc'\n" \
                  "q = 'prehistorical/'\nx = 1 # see historical/notes\n",
  "Makefile" => "# historical/ is a submodule\nCFLAGS += -Ihistorical/inc\n",
  "run-it" => "#!/bin/sh\ncat ../historical/x\n",
  "docs/notes.md" => "see historical/notes\n"
}
with_case(cm2: own.merge(code), historical: third_party) do |out, status|
  # Lines 4 and 5 of tools/c.rb pin the loose match: a longer word and a
  # trailing comment are reported too.
  flagged = ["src/b.c:4:", "src/b.c:5:", "src/b.c:6:", "tools/c.rb:2:", "tools/c.rb:4:",
             "tools/c.rb:5:", "Makefile:2:", "run-it:2:"]
  passed = ["src/b.c:1:", "src/b.c:2:", "src/b.c:3:", "src/b.c:7:", "tools/c.rb:1:", "tools/c.rb:3:",
            "Makefile:1:", "docs/notes.md"]
  expect("paths named in code fail, in comments and prose they pass",
         !status.success? && flagged.all? { |f| out.include?(f) } && passed.none? { |p| out.include?(p) },
         out)
end

with_case(cm2: own.merge("tools/d.rb" => "# check-separation: exempt (test)\np = 'historical/x'\n"),
          historical: third_party) do |out, status|
  expect("a file with the exemption marker passes", status.success?, out)
end

with_case(cm2: own.merge("tools/f.rb" => "puts '# check-separation: exempt'\np = 'historical/x'\n"),
          historical: third_party) do |out, status|
  expect("the marker outside a comment does not exempt",
         !status.success? && out.include?("tools/f.rb:2:"), out)
end

with_case(cm2: own.merge("tools/g.rb" => "p = 'historical/x'\n"), historical: third_party,
          delete: ["src/a.c", "tools/g.rb"]) do |out, status|
  expect("the index is checked, not the working tree",
         !status.success? && out.include?("tools/g.rb:1:"), out)
end

none = "no historical checkout (CM2_HISTORICAL_DIR unset, no .research link)"

with_case(cm2: own) do |out, status|
  expect("with no checkout named the content check is skipped with a message",
         status.success? && out.include?("#{none}; content not compared"), out)
end

with_case(cm2: own.merge("src/e.c" => "#include \"historical/e.h\"\n")) do |out, status|
  expect("the names check runs without a checkout",
         !status.success? && out.include?("src/e.c:1:"), out)
end

with_case(cm2: own, env: {"CM2_REQUIRE_HISTORICAL" => "1"}) do |out, status|
  expect("CM2_REQUIRE_HISTORICAL=1 makes a missing checkout an error",
         !status.success? && out.include?("#{none}, and CM2_REQUIRE_HISTORICAL=1"), out)
end

Dir.mktmpdir("check-separation-plain-") do |plain|
  with_case(cm2: own, env: {"CM2_HISTORICAL_DIR" => plain}) do |out, status|
    expect("a CM2_HISTORICAL_DIR that is not a git checkout is an error naming it",
           !status.success? &&
             out.include?("#{File.expand_path(plain)} (from CM2_HISTORICAL_DIR) is not the top of a git checkout"),
           out)
  end
end

with_case(cm2: own.merge("docs/copy.txt" => page), historical: third_party,
          env: {"CM2_REQUIRE_HISTORICAL" => "1"}) do |out, status|
  expect("with CM2_REQUIRE_HISTORICAL=1 the named checkout is compared",
         !status.success? && out.include?("docs/copy.txt: same content as historical/manual.txt"), out)
end

with_case(cm2: own.merge("docs/copy.txt" => page), historical: third_party, name: :none, subdir: "src",
          env: {"CM2_HISTORICAL_DIR" => "../historical"}) do |out, status|
  expect("a relative CM2_HISTORICAL_DIR is resolved against cm2's root, not the directory run from",
         !status.success? && out.include?("docs/copy.txt: same content as historical/manual.txt"), out)
end

with_case(cm2: own.merge("docs/copy.txt" => page), historical: third_party, name: :link,
          env: {"CM2_REQUIRE_HISTORICAL" => "1"}) do |out, status|
  expect("without CM2_HISTORICAL_DIR the .research link names the checkout",
         !status.success? && out.include?("docs/copy.txt: same content as historical/manual.txt"), out)
end

with_case(cm2: own, historical: third_party, name: :link) do |out, status|
  expect("the message names the checkout compared and what named it",
         status.success? && out.match?(%r{content compared with \S+/historical at \h+ \(from \.research\)}), out)
end

with_case(cm2: own, historical: third_party, gitlink: "vendor/lib") do |out, status|
  expect("a gitlink in cm2's index fails",
         !status.success? && out.include?("vendor/lib: a gitlink; cm2 has no submodules"), out)
end

with_case(cm2: own.merge("historical/notes.md" => "notes\n"), historical: third_party) do |out, status|
  expect("a tracked path under historical/ fails",
         !status.success? && out.include?("historical/notes.md: historical material placed inside cm2"), out)
end

exit($failures.zero? ? 0 : 1)
