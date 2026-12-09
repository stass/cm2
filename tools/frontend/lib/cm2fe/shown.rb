# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The one escape the front-end tools apply to bytes they did not write
# (console output, names from an exchange disk, host paths, the machine's
# texts, exception messages) before a diagnostic prints them: the
# backslash and every byte outside printable ASCII become \xNN, so no
# such byte reaches a terminal. escaped is that escape; shown and
# shown_path wrap it in quotes, error_text applies it to an error's
# message.

module Cm2fe
  # text with the backslash and every byte outside printable ASCII
  # written as \xNN, with lowercase hex digits, and nothing else changed:
  # the escape of the control channel's free text and of the result
  # file's, and of a text printed bare, such as "cm2-launcher: warning: TEXT".
  def self.escaped(text)
    text.b.each_byte.map do |byte|
      if byte >= 0x20 && byte <= 0x7e && byte != 0x5c
        byte.chr
      else
        Kernel.format("\\x%02x", byte)
      end
    end.join
  end

  # text escaped, with the double quote written as \x22 too, between
  # double quotes, so the closing quote is the only one and the text's
  # end is never in doubt.
  def self.shown(text)
    "\"#{escaped(text).gsub('"', '\x22')}\""
  end

  # A host path for a diagnostic: as it is when it is printable ASCII, so
  # ordinary messages stay plain, and otherwise shown, so a newline or an
  # escape sequence in a file name cannot forge or hide part of a
  # message.
  def self.shown_path(path)
    path.b.match?(/\A[ -~]*\z/) ? path : shown(path)
  end

  # An exception no step expected, a launcher bug, for a diagnostic:
  # "launcher error:", its class, its message and the file and line that
  # raised it, escaped.
  def self.launcher_error(error)
    text = "launcher error: #{error.class}: #{escaped(error.message)}"
    where = error.backtrace&.first
    where ? "#{text} at #{escaped(where)}" : text
  end

  # An error for a diagnostic: for a system call's error, the system's
  # text for its number ("No such file or directory"), without the path
  # Ruby appends, since the caller names the path itself; for any other,
  # its message, escaped.
  def self.error_text(error)
    return escaped(error.message) unless error.is_a?(SystemCallError)

    SystemCallError.new(nil, error.errno).message
  end
end
