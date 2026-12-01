#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Drive a QEMU guest's serial console.
#
# run-sun4m.sh exposes the guest's console as a telnet-mode Unix socket and
# has QEMU append everything the guest prints to a log file. This tool sends
# input through the socket and waits for output in the log, so no connection
# stays open while the guest runs and nothing the guest prints is lost.
#
#   console.rb send SOCK LOG TEXT [PATTERN [TIMEOUT]]
#       Send TEXT, then wait until PATTERN appears in what the guest prints
#       afterwards, and print that output.
#   console.rb break SOCK LOG [PATTERN [TIMEOUT]]
#       Send a serial BREAK, which a Sun PROM or kernel takes as Stop-A.
#   console.rb wait LOG PATTERN [TIMEOUT [FROM]]
#       Wait for PATTERN in the log after byte offset FROM (default: the
#       current end of the log).
#   console.rb tail LOG [BYTES]
#       Print the end of the log.
#
# Each newline in TEXT is sent as a carriage return, as a terminal sends
# Return. With CONSOLE_LF=1 in the environment newlines are sent unchanged; a
# SunOS tty that a curses program left without CR-to-NL mapping needs that.
# PATTERN is a Ruby regular expression in which "." also matches a newline,
# matched against the output with terminal escape sequences, NULs and
# backspaced spinner characters removed. In a Ruby pattern "^" and "$" match
# at every line break; "\A" is the start of the output and "\Z" its end
# (before a final newline), so a prompt the guest is waiting at is
# "PROMPT\Z". TIMEOUT is in seconds (default 60). Every output ends with the
# log offset reached, for a later "wait ... FROM". Exit status: 0 when
# PATTERN matched or none was given, 1 on timeout, 2 on a usage error, an
# invalid argument, or a socket or log that cannot be used.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "console.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "socket"

TELNET_IAC = 255
TELNET_BREAK = 243
BREAK_BYTES = [TELNET_IAC, TELNET_BREAK].pack("C2")
TYPING_DELAY = 0.01       # seconds between characters
NEGOTIATION_WAIT = 0.3    # quiet time that ends QEMU's telnet negotiation
SEND_SETTLE = 0.2         # seconds before disconnecting after typing
SETTLE_TIME = 3.0         # how long "send" without PATTERN waits for output
POLL_INTERVAL = 0.5
SHOWN_ON_TIMEOUT = 6000   # bytes of output shown when PATTERN never appeared
DEFAULT_TIMEOUT = 60.0
DEFAULT_TAIL = 3000

ESCAPE_SEQUENCE = /\e\[[0-9;?]*[A-Za-z]/n
BACKSPACED = /[^\x08]\x08/n
UNPRINTABLE = /[^\t\n -~]/n

# Arguments that do not match any form in the header comment.
class UsageError < StandardError
end

# An argument that is not a number or a pattern, TEXT that cannot be sent,
# or a socket or log that cannot be used.
class ConsoleError < StandardError
end

# The log bytes as printable text, for matching and for display.
def clean_text(raw)
  text = raw.b.gsub(ESCAPE_SEQUENCE, "")
  # Spinners and countdowns print a character and back over it; two passes
  # remove the common "<char><BS>" and "<char><char><BS><BS>".
  text = text.gsub(BACKSPACED, "").gsub(BACKSPACED, "")
  text = text.delete("\0\r").gsub(UNPRINTABLE) { |c| format("<%02x>", c.ord) }
  text.force_encoding(Encoding::UTF_8) # ASCII only by now
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# Connect, let QEMU finish its telnet negotiation, type, disconnect.
def send_input(sock_path, payload)
  begin
    sock = UNIXSocket.new(sock_path)
  rescue SystemCallError => e
    raise ConsoleError, "#{sock_path}: #{strerror(e)}"
  rescue ArgumentError => e # a path too long for a Unix socket address
    raise ConsoleError, "#{sock_path}: #{e.message}"
  end
  begin
    # Discard the negotiation and any echoed output.
    while IO.select([sock], nil, nil, NEGOTIATION_WAIT)
      break if sock.recv(4096).to_s.empty? # nil or "" once QEMU has closed
    end
    # The guest's serial chip has a small receive FIFO; type slowly.
    payload.each_byte do |byte|
      sock.write(byte.chr)
      sleep TYPING_DELAY
    end
    sleep SEND_SETTLE
  rescue SystemCallError => e
    raise ConsoleError, "#{sock_path}: #{strerror(e)}"
  ensure
    sock.close
  end
end

def log_size(log)
  File.size(log)
rescue SystemCallError => e
  raise ConsoleError, "#{log}: #{strerror(e)}"
end

def read_from(log, start)
  File.open(log, "rb") do |f|
    f.seek(start)
    f.read
  end
rescue SystemCallError => e
  raise ConsoleError, "#{log}: #{strerror(e)}"
end

def now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# Print the output after START once PATTERN (a Regexp, or nil to wait
# SETTLE_TIME and print whatever arrived) appears in it.
def wait_for(log, pattern, timeout, start)
  deadline = now + (pattern ? timeout : SETTLE_TIME)
  loop do
    data = read_from(log, start)
    log_end = start + data.bytesize
    text = clean_text(data)
    if pattern&.match?(text)
      print text, "\n"
      puts "[matched #{pattern.source.inspect}; log offset #{log_end}]"
      return 0
    end
    if now >= deadline
      if pattern.nil?
        print text, "\n"
        puts "[log offset #{log_end}]"
        return 0
      end
      shown = data.byteslice([0, data.bytesize - SHOWN_ON_TIMEOUT].max..)
      print clean_text(shown), "\n"
      puts "[timeout waiting for #{pattern.source.inspect}; " \
           "log offset #{log_end}]"
      return 1
    end
    sleep POLL_INTERVAL
  end
end

# PATTERN as a Regexp, or nil when it is absent or empty.
def regexp(pattern)
  return nil if pattern.nil? || pattern.empty?

  Regexp.new(pattern, Regexp::MULTILINE)
rescue RegexpError => e
  raise ConsoleError, "bad PATTERN #{pattern.inspect}: #{e.message}"
end

def seconds(text)
  return DEFAULT_TIMEOUT if text.nil?

  Float(text)
rescue ArgumentError
  raise ConsoleError, "TIMEOUT is not a number: #{text.inspect}"
end

# A byte offset or count: a non-negative decimal integer.
def byte_count(text, what)
  count = begin
    Integer(text, 10)
  rescue ArgumentError
    raise ConsoleError, "#{what} is not an integer: #{text.inspect}"
  end
  raise ConsoleError, "#{what} is negative: #{text}" if count.negative?

  count
end

# TEXT, read as UTF-8 whatever the locale, as the bytes to type: Return as
# a carriage return unless CONSOLE_LF is set, each character as one
# Latin-1 byte, and a 0xff byte doubled, as telnet sends a data byte that
# equals its command escape.
def typed_bytes(text)
  text = text.b.force_encoding(Encoding::UTF_8)
  raise ConsoleError, "TEXT is not valid UTF-8" unless text.valid_encoding?

  text = text.tr("\n", "\r") if ENV.fetch("CONSOLE_LF", "").empty?
  bytes = text.encode(Encoding::ISO_8859_1).b
  bytes.gsub(TELNET_IAC.chr, TELNET_IAC.chr * 2)
rescue EncodingError
  raise ConsoleError, "TEXT has a character outside Latin-1"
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

# Type PAYLOAD and wait for PATTERN_TEXT in what the guest prints next.
def send_and_wait(sock_path, log, payload, pattern_text, timeout_text)
  pattern = regexp(pattern_text)
  timeout = seconds(timeout_text)
  start = log_size(log)
  send_input(sock_path, payload)
  wait_for(log, pattern, timeout, start)
end

def run(argv)
  command, *args = argv
  case command
  when "send"
    raise UsageError if args.size < 3

    sock_path, log, text, pattern_text, timeout_text = args
    send_and_wait(sock_path, log, typed_bytes(text), pattern_text,
                  timeout_text)
  when "break"
    raise UsageError if args.size < 2

    sock_path, log, pattern_text, timeout_text = args
    send_and_wait(sock_path, log, BREAK_BYTES, pattern_text, timeout_text)
  when "wait"
    raise UsageError if args.size < 2

    log, pattern_text, timeout_text, from_text = args
    pattern = regexp(pattern_text)
    timeout = seconds(timeout_text)
    start = from_text.nil? ? log_size(log) : byte_count(from_text, "FROM")
    wait_for(log, pattern, timeout, start)
  when "tail"
    raise UsageError if args.empty?

    log, count_text = args
    count = count_text.nil? ? DEFAULT_TAIL : byte_count(count_text, "BYTES")
    size = log_size(log)
    print clean_text(read_from(log, [0, size - count].max)), "\n"
    puts "[log offset #{size}]"
    0
  else
    raise UsageError
  end
end

def main(argv)
  run(argv)
rescue UsageError
  $stderr.puts usage
  2
rescue ConsoleError => e
  $stderr.puts "console.rb: #{e.message}"
  2
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "console.rb: unexpected #{e.class}: #{first_line}"
  2
end

exit main(ARGV)
