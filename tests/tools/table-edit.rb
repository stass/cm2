#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Make a crafted field table: apply an edit file from
# tests/data/microword-gen/ to the tracked field table.
#
#     ruby tests/tools/table-edit.rb TABLE EDIT OUTPUT
#
# It writes the crafted table to OUTPUT and the edit file's comment lines,
# with their placeholders resolved, to OUTPUT.expect.
#
# An edit file holds comment lines, which start with "#", and one or more
# edits, each written as
#
#     @@ old
#     text of TABLE, which must occur in it exactly once
#     @@ new
#     the text that replaces it (nothing to delete it)
#     @@ end
#
# Each text is the lines between its markers without the last line feed,
# so an edit can replace part of a line as well as whole lines.
#
# Comment lines carry the expectations of the tests that use the crafted
# table: "# expect: TEXT", text that the generator's diagnostic holds, and
# "# research: TEXT", text that the research reader's diagnostic holds
# when its checks cover the defect too; or, for a table the generator must
# accept, "# accept" and any number of "# holds: TEXT", text the generated
# files must hold (tests/tools/microword-gen.sh), and "# research: accept"
# when the research reader must accept it too. A passage that
# no longer occurs in the table exactly once stops the edit, so a change
# to the table fails the test rather than quietly testing nothing.
#
# In "# expect:" and "# research:" text, {old-line} stands for the number
# of the line of TABLE where the first edit's old passage starts, so a
# diagnostic that names a table line does not go stale when lines are
# added above it. Any other {name} stops the edit.
#
# research/test-ucdecode.rb loads this file for crafted_table, so the two
# readers' tests share one reading of the edits and their expectations.

# A malformed edit file, or an edit that does not apply.
class EditError < StandardError; end

# The edits of an edit file, as [old, new] pairs of text, and its comment
# lines, those outside the edits, which may hold table comments.
def read_edits(path, text)
  edits = []
  comments = []
  state = :outside
  old_text = new_text = nil
  text.each_line.with_index(1) do |line, number|
    marker = line.chomp
    if state == :outside && marker == "@@ old"
      state = :old
      old_text = +""
    elsif state == :outside
      raise EditError, "#{path}:#{number}: expected @@ old" unless
        marker.empty? || marker.start_with?("#")

      comments << line if marker.start_with?("#")
    elsif state == :old && marker == "@@ new"
      state = :new
      new_text = +""
    elsif state == :new && marker == "@@ end"
      state = :outside
      edits << [old_text.chomp, new_text.chomp]
    elsif marker.start_with?("@@")
      raise EditError, "#{path}:#{number}: unexpected #{marker}"
    elsif state == :old
      old_text << line
    else
      new_text << line
    end
  end
  raise EditError, "#{path}: an edit is not closed" unless state == :outside
  raise EditError, "#{path}: no edits" if edits.empty?

  [edits, comments]
end

# The table with the edits of the file at path applied in order.
def apply_edits(table, edits, path)
  edits.reduce(table) do |text, (old_text, new_text)|
    count = text.scan(old_text).size
    raise EditError, "#{path}: the table holds #{old_text.inspect} " \
                     "#{count} times, not once" unless count == 1

    text.sub(old_text) { new_text }
  end
end

# The comment lines with each placeholder of their "# expect:" and
# "# research:" lines resolved against table, the tracked table.
def resolved_comments(table, edits, comments, path)
  first_old = edits.first[0]
  comments.map do |line|
    next line unless line.match?(/\A# (?:expect|research): /)

    line.gsub(/\{[^{}]*\}/) do |placeholder|
      raise EditError, "#{path}: unknown placeholder #{placeholder}" unless
        placeholder == "{old-line}"

      old_line(table, first_old, path).to_s
    end
  end.join
end

# The number of the line of table where old_text, which must occur in it
# exactly once, starts.
def old_line(table, old_text, path)
  count = table.scan(old_text).size
  raise EditError, "#{path}: {old-line}, but the table holds " \
                   "#{old_text.inspect} #{count} times, not once" unless
    count == 1

  table[0, table.index(old_text)].count("\n") + 1
end

# The crafted table that the edit file at path, whose text is text, makes
# of table, and the file's comment lines with their placeholders resolved.
def crafted_table(table, path, text)
  edits, comments = read_edits(path, text)
  [apply_edits(table, edits, path),
   resolved_comments(table, edits, comments, path)]
end

if __FILE__ == $PROGRAM_NAME
  unless ARGV.size == 3
    warn "usage: ruby #{$PROGRAM_NAME} TABLE EDIT OUTPUT"
    exit 1
  end
  table_path, edit_path, output_path = ARGV
  begin
    table, comments = crafted_table(File.read(table_path, mode: "rb"),
                                    edit_path,
                                    File.read(edit_path, mode: "rb"))
    File.binwrite(output_path, table)
    File.binwrite("#{output_path}.expect", comments)
  rescue EditError, SystemCallError => e
    warn "table-edit.rb: #{e.message}"
    exit 1
  end
end
