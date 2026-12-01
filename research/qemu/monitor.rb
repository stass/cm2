#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Talk to a QEMU human monitor listening on a Unix socket.
#
#   monitor.rb SOCK COMMAND...
#       Run each monitor command in turn and print its reply.
#   monitor.rb --type SOCK TEXT
#       Type TEXT on the guest's keyboard with the monitor's sendkey command;
#       "\n" in TEXT (backslash, n) is Return. A Sun PROM that finds a
#       keyboard reads its input there, so this is how the PROM is first
#       pointed at the serial console (prom-ttya.sh).
#
# Every argument is checked before the monitor is contacted. Exit status: 0
# on success, 2 on a usage error, a character with no key, a command that
# is not printable ASCII, or a monitor socket that cannot be used.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "monitor.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "socket"

REPLY_WAIT = 0.5          # seconds to collect a command's reply
KEY_WAIT = 0.08           # seconds per keystroke

# A command is one line of printable ASCII: a line break would start
# another command, and a control character is a line-editor key.
COMMAND = /\A[\x20-\x7e]*\z/

# QEMU key names for the characters that are not letters or digits.
UNSHIFTED = {
  " " => "spc", "\n" => "ret", "-" => "minus", "=" => "equal",
  "," => "comma", "." => "dot", "/" => "slash", ";" => "semicolon",
  "'" => "apostrophe", "[" => "bracket_left", "]" => "bracket_right",
  "\\" => "backslash", "`" => "grave_accent"
}.freeze
SHIFTED = {
  "?" => "slash", ":" => "semicolon", "_" => "minus", "+" => "equal",
  "\"" => "apostrophe", "<" => "comma", ">" => "dot", "!" => "1", "@" => "2",
  "#" => "3", "$" => "4", "%" => "5", "^" => "6", "&" => "7", "*" => "8",
  "(" => "9", ")" => "0", "|" => "backslash", "{" => "bracket_left",
  "}" => "bracket_right", "~" => "grave_accent"
}.freeze

# Arguments that do not match either form in the header comment.
class UsageError < StandardError
end

# A character with no key, a command that is not printable ASCII, or a
# socket that cannot be used.
class MonitorError < StandardError
end

# The sendkey name for one character, or nil.
def key_name(c)
  return c if c.between?("a", "z") || c.between?("0", "9")
  return "shift-#{c.downcase}" if c.between?("A", "Z")
  return UNSHIFTED[c] if UNSHIFTED.key?(c)
  return "shift-#{SHIFTED[c]}" if SHIFTED.key?(c)

  nil
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# A connection to the monitor. A socket error becomes a MonitorError that
# names the socket.
class MonitorConnection
  def initialize(path)
    @path = path
    @sock = UNIXSocket.new(path)
    drain(REPLY_WAIT) # the banner and first prompt
  rescue ArgumentError => e # a path too long for a Unix socket address
    raise MonitorError, "#{path}: #{e.message}"
  rescue SystemCallError => e
    raise MonitorError, "#{path}: #{strerror(e)}"
  end

  # What the monitor sends until it is quiet for WAIT seconds, as text with
  # each byte a Latin-1 character and carriage returns removed.
  def drain(wait)
    out = "".b
    while IO.select([@sock], nil, nil, wait)
      data = @sock.recv(65_536)
      break if data.to_s.empty? # nil or "" once QEMU has closed

      out << data
    end
    out.force_encoding(Encoding::ISO_8859_1).encode(Encoding::UTF_8)
       .delete("\r")
  rescue SystemCallError => e
    raise MonitorError, "#{@path}: #{strerror(e)}"
  end

  # Run one command, which matches COMMAND; return its reply without the
  # line-editor echo.
  def run(command, wait = REPLY_WAIT)
    begin
      @sock.write(command, "\n")
    rescue SystemCallError => e
      raise MonitorError, "#{@path}: #{strerror(e)}"
    end
    # The monitor redraws the input line with escape sequences as each
    # character arrives; the reply is the lines without them.
    drain(wait).split("\n", -1).reject { |line| line.include?("\e") }
               .join("\n")
  end

  def close
    @sock.close
  end
end

# Open a MonitorConnection on PATH, yield it and close it.
def with_monitor(path)
  monitor = MonitorConnection.new(path)
  begin
    yield monitor
  ensure
    monitor.close
  end
end

# The header comment of this file, without its comment marks: the comment
# lines after the shebang, the SPDX line and the bare "#" below them.
def usage
  lines = File.foreach(__FILE__).drop_while do |line|
    line.start_with?("#!", "# SPDX-") || line.chomp == "#"
  end
  lines.take_while { |line| line.start_with?("#") }
       .map { |line| line.sub(/\A# ?/, "") }.join
end

def run(argv)
  if argv.size == 3 && argv[0] == "--type"
    text = argv[2].gsub('\n', "\n")
    keys = text.each_char.map { |c| key_name(c) }
    missing = keys.index(nil)
    raise MonitorError, "no key for #{text[missing].inspect}" unless
      missing.nil?

    with_monitor(argv[1]) do |monitor|
      keys.each { |key| monitor.run("sendkey #{key}", KEY_WAIT) }
    end
  elsif argv.size >= 2 && !argv[0].start_with?("--")
    sock_path, *commands = argv
    bad = commands.find { |command| !command.b.match?(COMMAND) }
    raise MonitorError, "not a printable ASCII command: #{bad.inspect}" if
      bad

    with_monitor(sock_path) do |monitor|
      commands.each { |command| print monitor.run(command), "\n" }
    end
  else
    raise UsageError
  end
  0
end

def main(argv)
  run(argv)
rescue UsageError
  $stderr.puts usage
  2
rescue MonitorError => e
  $stderr.puts "monitor.rb: #{e.message}"
  2
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "monitor.rb: unexpected #{e.class}: #{first_line}"
  2
end

exit main(ARGV)
