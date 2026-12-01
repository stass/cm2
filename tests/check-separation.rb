#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
# check-separation: exempt (this file names the paths it looks for)
#
# Check that cm2's own tree stays separate from the historical material,
# which lives in a repository of its own outside cm2's tree (CLAUDE.md
# "Historical material and evidence"; design section 2.3).
#
#     CM2_HISTORICAL_DIR=../historical ruby tests/check-separation.rb
#
# Run anywhere inside a cm2 checkout. The historical checkout is given at
# run time, like every other path to historical material: by
# CM2_HISTORICAL_DIR, resolved against cm2's root when relative, or else
# by the target of the gitignored .research symbolic link at cm2's root,
# which the maintainer's checkout has. Both checks read cm2's index, not
# its working tree, so they judge what the next commit would hold. The
# check fails when
#
#   - placement: cm2's index has a gitlink (a submodule), or a path under
#     historical/ or .research; the historical material lives beside cm2,
#     never in it;
#
#   - content: a file cm2 tracks has the same content as a file in the
#     historical checkout's HEAD. Files are compared by git blob ID; a file
#     the historical repository keeps in Git LFS is compared by size and
#     SHA-256 against its pointer, so its large files are never read.
#     Symbolic links, and files under MIN_BYTES, which match by chance, are
#     not compared;
#
#   - names: a line of code that is not a comment names the historical
#     directory next to a slash (historical/x, ../historical) or the
#     .research symlink. Code reads historical material only through paths
#     given at run time; comments may cite it. The match is loose on
#     purpose (prehistorical/ and a trailing comment are reported too): a
#     false report is loud and fixed by rewording.
#
# With neither the variable nor the link, the content check is skipped
# with a message, unless CM2_REQUIRE_HISTORICAL=1 makes that an error; a
# path that does not name a git checkout is an error. The placement and
# names checks need no checkout and always run. A code file with a comment
# line "check-separation: exempt" among its first five lines is exempt from
# the names check; only this file and its test are.

require "digest"
require "open3"

MIN_BYTES = 32
LFS_POINTER_MAX = 512
LFS_POINTER = "version https://git-lfs.github.com/spec/v1\n"
EXEMPT_LINE = %r{\A\s*(#|//|/?\*)\s*check-separation: exempt\b}

# Code files: C sources and headers, make files, and scripts, by extension
# or by a #! first line. The directories never scanned hold prose and the
# vendored dependencies.
C_FILE = /\.[ch]\z/
SCRIPT_FILE = /\.(rb|sh|py|mk)\z|(\A|\/)Makefile\z/
SKIPPED_DIRS = %r{\A(docs|third_party)/}

# Git's environment from a hook would point every command at one
# repository; each command here names its repository with -C instead.
GIT_ENV = {"GIT_DIR" => nil, "GIT_WORK_TREE" => nil, "GIT_INDEX_FILE" => nil}.freeze

# Runs git with an argument vector (never a shell) and returns its output
# as bytes. Input, if given, goes to git's standard input; Open3 writes it
# while reading the output, so a large batch cannot deadlock on the pipes.
def git(dir, *args, input: "")
  out, status = Open3.capture2(GIT_ENV, "git", "-C", dir, *args,
                               stdin_data: input, binmode: true)
  abort "check-separation: git #{args.first} failed in #{dir}" unless status.success?
  out
end

# Entries of a NUL-separated git listing: [metadata fields, path].
def entries(listing)
  listing.split("\0").map do |entry|
    meta, path = entry.split("\t", 2)
    [meta.split(" "), path]
  end
end

# The contents of blobs, through one `git cat-file --batch`, whose output
# is, per object, a header line "<id> <type> <size>" and that many bytes
# of content and a newline. A missing object is an error: the repository
# is incomplete, so nothing it lacks can be judged.
def blob_contents(dir, blobs)
  return {} if blobs.empty?

  out = git(dir, "cat-file", "--batch", input: blobs.join("\n") + "\n")
  contents = {}
  pos = 0
  while pos < out.bytesize
    eol = out.index("\n", pos)
    blob, type, size = out.byteslice(pos, eol - pos).split(" ")
    abort "check-separation: object #{blob} is missing in #{dir}" if type == "missing"

    contents[blob] = out.byteslice(eol + 1, size.to_i)
    pos = eol + 1 + size.to_i + 1
  end
  contents
end

# Sizes of blobs, through one `git cat-file --batch-check`.
def blob_sizes(dir, blobs)
  return {} if blobs.empty?

  out = git(dir, "cat-file", "--batch-check", input: blobs.join("\n") + "\n")
  out.lines.to_h do |line|
    blob, type, size = line.split(" ")
    abort "check-separation: object #{blob} is missing in #{dir}" if type == "missing"

    [blob, size.to_i]
  end
end

PLACED_INSIDE = %r{\A(historical|\.research)(/|\z)}

# cm2's index: the regular files as [blob, path] pairs, one per path (an
# unmerged path keeps its first stage), and one report for each entry that
# puts historical material inside cm2: a gitlink, or a path under
# historical/ or .research.
def cm2_index(root)
  files = {}
  problems = []
  entries(git(root, "ls-files", "-s", "-z")).each do |(mode, blob), path|
    if mode == "160000"
      problems << "#{path}: a gitlink; cm2 has no submodules"
    elsif path.match?(PLACED_INSIDE)
      problems << "#{path}: historical material placed inside cm2"
    end
    files[path] ||= blob if %w[100644 100755].include?(mode)
  end
  [files.map { |path, blob| [blob, path] }, problems.uniq]
end

# The historical checkout's HEAD: its regular files by blob ID, and its LFS
# files by [size, SHA-256]. Only blobs small enough to be LFS pointers are
# read.
def historical_tree(hist)
  by_blob = {}
  pointer_candidates = {}
  entries(git(hist, "ls-tree", "-r", "-l", "-z", "HEAD")).each do |(mode, _type, blob, size), path|
    next unless %w[100644 100755].include?(mode)

    by_blob[blob] ||= path
    pointer_candidates[blob] ||= path if size.to_i < LFS_POINTER_MAX
  end
  by_lfs = {}
  blob_contents(hist, pointer_candidates.keys).each do |blob, text|
    next unless text.start_with?(LFS_POINTER)

    oid = text[/^oid sha256:(\h{64})$/, 1]
    size = text[/^size (\d+)$/, 1]
    by_lfs[[size.to_i, oid]] ||= pointer_candidates[blob] if oid && size
  end
  [by_blob, by_lfs]
end

# One report for each cm2 file whose content a file in the historical
# checkout has.
def content_problems(root, hist, files)
  by_blob, by_lfs = historical_tree(hist)
  sizes = blob_sizes(root, files.map(&:first).uniq)
  compared = files.select { |blob, _| sizes[blob] >= MIN_BYTES }

  lfs_sizes = by_lfs.keys.to_h { |size, _| [size, true] }
  hashed = compared.reject { |blob, _| by_blob[blob] }
                   .select { |blob, _| lfs_sizes[sizes[blob]] }.map(&:first).uniq
  sha = blob_contents(root, hashed).transform_values { |c| Digest::SHA256.hexdigest(c) }

  compared.filter_map do |blob, path|
    twin = by_blob[blob] || by_lfs[[sizes[blob], sha[blob]]]
    "#{path}: same content as historical/#{twin}" if twin
  end
end

def code_file?(path, content)
  path.match?(C_FILE) || path.match?(SCRIPT_FILE) || content.start_with?("#!")
end

# Whether a line is a comment in its file's language: in C, a line that
# starts a // or /* comment or continues a block comment with "* "; in
# scripts and make files, a line that starts with #.
def comment_line?(path, line)
  if path.match?(C_FILE)
    line.match?(%r{\A\s*(//|/\*|\*(\s|/|\z))})
  else
    line.match?(/\A\s*#/)
  end
end

NAME_PATTERN = %r{historical/|/historical(?![\w-])|\.research(?![\w-])}n

# One report for each line of code that names the historical directory or
# .research.
def name_problems(root, files)
  scanned = files.reject { |_, path| path.match?(SKIPPED_DIRS) }
  contents = blob_contents(root, scanned.map(&:first).uniq)
  scanned.flat_map do |blob, path|
    lines = contents[blob].lines
    next [] unless code_file?(path, contents[blob])
    next [] if lines.first(5).any? { |l| l.match?(EXEMPT_LINE) }

    lines.each_with_index.filter_map do |line, i|
      "#{path}:#{i + 1}: names historical material outside a comment" \
        if line.match?(NAME_PATTERN) && !comment_line?(path, line)
    end
  end
end

# Whether dir is the top of a git checkout (a .git directory or file there,
# so a subdirectory of a checkout or a bare repository is refused) with a
# HEAD that resolves.
def checked_out?(dir)
  File.exist?(File.join(dir, ".git")) &&
    system(GIT_ENV, "git", "-C", dir, "rev-parse", "--verify", "-q", "HEAD", out: File::NULL)
end

# The historical checkout and what named it: CM2_HISTORICAL_DIR, resolved
# against cm2's root when relative, or else the target of the .research
# link at cm2's root. Nil when neither is there.
def historical_dir(root)
  given = ENV.fetch("CM2_HISTORICAL_DIR", "")
  return [File.expand_path(given, root), "CM2_HISTORICAL_DIR"] unless given.empty?

  link = File.join(root, ".research")
  return [File.expand_path(File.readlink(link), root), ".research"] if File.symlink?(link)

  nil
end

def main
  root = git(Dir.pwd, "rev-parse", "--show-toplevel").chomp
  files, problems = cm2_index(root)
  hist, source = historical_dir(root)
  none = "no historical checkout (CM2_HISTORICAL_DIR unset, no .research link)"

  problems.concat(name_problems(root, files))
  if hist.nil?
    if ENV["CM2_REQUIRE_HISTORICAL"] == "1"
      problems << "#{none}, and CM2_REQUIRE_HISTORICAL=1"
    else
      puts "check-separation: #{none}; content not compared"
    end
  elsif checked_out?(hist)
    problems.concat(content_problems(root, hist, files))
    head = git(hist, "rev-parse", "--short", "HEAD").chomp
    puts "check-separation: content compared with #{hist} at #{head} (from #{source})"
  else
    problems << "#{hist} (from #{source}) is not the top of a git checkout"
  end

  problems.each { |p| warn "  #{p}" }
  abort "check-separation: #{problems.size} problem(s) above" unless problems.empty?
  puts "check-separation: ok"
end

main
