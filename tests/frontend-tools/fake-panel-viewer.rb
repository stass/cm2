# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A stand-in for the front-panel viewer, tools/panel/cm2-panel, for the
# launcher's tests. The launcher starts it as it starts the viewer:
#
#     RUBY --disable-gems SCRIPT --channel-fd 3 --report-fd 4 --port PORT
#         --threejs-dir DIR
#
# with the panel channel's end on descriptor 3, the report pipe's write
# end on descriptor 4 and an environment of LC_ALL=C alone. SCRIPT is a
# small wrapper, written by write_fake_viewer, that sets $fake_viewer_steps
# and loads this file; the environment cannot carry a test's choices.
#
# The stand-in runs its steps in order, then exits 0:
#
#   record PATH   write to PATH, as JSON, its arguments, its environment,
#                 its open descriptors (each with its kind) and whether it
#                 leads its process group
#   hello         read HELLO's 1,200 bytes from the channel, exiting 1 with
#                 the viewer's line at end of file before them
#   url           write the report's line, naming --port, or 54321 for 0
#   url PORT      write the report's line naming PORT
#   write TEXT    write TEXT, a JSON string, to the report pipe
#   close         close the report pipe
#   sleep S       sleep S seconds
#   ignore-term   ignore SIGTERM from then on
#   eof           read the channel up to its end of file
#   exit N        exit with status N
#   hang          sleep until a signal ends it
#   wait-for PATH wait until the file PATH exists, exiting 1 after 30 s

require "json"

TOKEN = "0123456789abcdef" * 2

def argument(name)
  index = ARGV.index(name)
  index && ARGV[index + 1]
end

# The report pipe, unbuffered, so each write reaches the launcher at once.
def report_pipe
  return $report_pipe if $report_pipe

  $report_pipe = IO.for_fd(Integer(argument("--report-fd"), 10))
  $report_pipe.sync = true
  $report_pipe
end

def channel
  $channel ||= IO.for_fd(Integer(argument("--channel-fd"), 10))
end

def open_descriptors
  (0..63).filter_map do |fd|
    io = IO.for_fd(fd, autoclose: false)
    stat = io.stat
    kind = if stat.socket? then "socket"
           elsif stat.pipe? then "pipe"
           else stat.ftype
           end
    [fd, kind]
  rescue Errno::EBADF, ArgumentError
    nil
  end
end

def record(path)
  facts = { "argv" => ARGV, "env" => ENV.to_h,
            "descriptors" => open_descriptors,
            "group_leader" => Process.getpgrp == Process.pid }
  File.write(path, JSON.generate(facts))
end

def read_hello
  hello = channel.read(1200)
  return if hello && hello.bytesize == 1200

  warn "cm2-panel: channel ended before HELLO"
  exit 1
end

def write_url(port)
  port ||= argument("--port") == "0" ? "54321" : argument("--port")
  report_pipe.write("http://127.0.0.1:#{port}/#{TOKEN}/\n")
end

def wait_for(path)
  600.times do
    return if File.exist?(path)

    sleep 0.05
  end
  warn "fake viewer: #{path} did not appear"
  exit 1
end

def run_step(step)
  verb, rest = step.split(" ", 2)
  case verb
  when "record" then record(rest)
  when "hello" then read_hello
  when "url" then write_url(rest)
  when "write" then report_pipe.write(JSON.parse(rest))
  when "close" then report_pipe.close
  when "sleep" then sleep(Float(rest))
  when "ignore-term" then Signal.trap("TERM", "IGNORE")
  when "eof" then channel.read
  when "exit" then exit(Integer(rest, 10))
  when "hang" then sleep
  when "wait-for" then wait_for(rest)
  else raise "fake viewer: unknown step #{step.inspect}"
  end
end

$fake_viewer_steps.each { |step| run_step(step) }
exit 0
