# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The launcher's children and signals: the one function that spawns a
# child, the signal handlers with their queue and pipe, and the wait for a
# short-lived child.
#
# Every child is started by Child.spawn with Process.spawn, the program
# given as the pair [path, argv0] and each argument a separate string, so
# that nothing reaches a shell, and with close_others, so that it gets
# exactly the descriptors its caller maps.
#
# Signals. A Ruby handler's work does not end an IO.select wait by
# itself, but a byte in a pipe the wait watches does, so each handler only
# appends its signal to a queue and writes one byte to a pipe; the
# launcher's loop watches the pipe and acts on the queue between its other
# steps.

require_relative "shown"

module Cm2fe
  # A signal ended a step before the launcher's loop; name is its name
  # without "SIG".
  class Interrupted < StandardError
    attr_reader :signal_name

    def initialize(signal_name)
      @signal_name = signal_name
      super("interrupted by SIG#{signal_name}")
    end
  end

  class Signals
    # The signals the launcher handles from its start.
    HANDLED = %w[INT TERM HUP QUIT USR1].freeze

    # The ones that end a run: the first ends it, a second escalates.
    ENDING = %w[INT TERM HUP QUIT].freeze

    # The read end of the pipe, for IO.select.
    attr_reader :reader

    # Install the handlers, and reset SIGCHLD to the system default: an
    # ignored SIGCHLD inherited from the launcher's own parent would make
    # Process.waitpid fail with ECHILD and would pass to every child.
    def initialize
      @queue = []
      @reader, @writer = IO.pipe
      Signal.trap("CHLD", "SYSTEM_DEFAULT")
      HANDLED.each do |name|
        Signal.trap(name) do
          @queue << name
          @writer.write_nonblock("!", exception: false)
        end
      end
    end

    # Take the queued signals, oldest first, and empty the pipe. The queue
    # is swapped for an empty one by an assignment that calls no method,
    # and a handler runs only between method calls, so a signal that comes
    # during take lands on the fresh queue, for the next take, and is
    # never lost. With ending_only, a SIGUSR1 goes back to the queue's
    # front for the loop.
    def take(ending_only: false)
      @reader.read_nonblock(4096, exception: false)
      taken, @queue = @queue, []
      return taken unless ending_only

      ending, kept = taken.partition { |name| ENDING.include?(name) }
      @queue.unshift(*kept)
      ending
    end

    # Raise Interrupted for the first ending signal queued, as a long step
    # before the loop checks between its pieces.
    def check_ending!
      name = @queue.find { |queued| ENDING.include?(queued) }
      raise Interrupted, name if name
    end
  end

  module Child
    # Spawn path with args. redirects maps child descriptors to IOs, which
    # the library opened through its funnels, or to [File::NULL, flags],
    # the one path Process.spawn may open; any other target is a launcher
    # bug and raises ArgumentError. Every other descriptor is closed. env
    # is merged into the launcher's environment, or replaces it with
    # unsetenv_others. Returns the process ID; raises SystemCallError when
    # the program cannot be started.
    def self.spawn(path, args, redirects:, pgroup:, env: {},
                   unsetenv_others: false)
      redirects.each do |descriptor, target|
        next if target.is_a?(IO)
        next if target.is_a?(Array) && target.first == File::NULL

        raise ArgumentError, "descriptor #{descriptor} of a child redirected " \
                             "to #{target.inspect}, neither an IO nor " \
                             "File::NULL"
      end
      Process.spawn(env, [path, File.basename(path)], *args, **redirects,
                    pgroup: pgroup, close_others: true,
                    unsetenv_others: unsetenv_others)
    end

    # What a short-lived child left: its status and what it wrote, each
    # output cut at the caller's limit.
    ShortResult = Struct.new(:status, :stdout, :stderr)

    # One output pipe of a short-lived child and the bytes kept from it.
    Output = Struct.new(:reader, :writer, :bytes, :done)
    private_constant :Output

    WAIT_S = 0.1

    # Run a short-lived child (cm2-emu config, qemu-img) in a process
    # group of its own, with standard input on /dev/null and the caller's
    # extra descriptors (child descriptor => IO; 0 to 2 are run_short's
    # own, and a caller's raises ArgumentError), and wait for it with
    # IO.select on its outputs and the signal pipe, at most WAIT_S at a
    # time, so that a child that hangs cannot hold the launcher: a first
    # ending signal sends it SIGTERM and a second SIGKILL. Each pass reads
    # at most one piece of each output, so a child that writes without
    # pause cannot keep a signal waiting.
    # Once it has been reaped, a signal that came raises Interrupted.
    # Raises SystemCallError when the child cannot be started.
    #
    # run_short owns the child: whatever ends the wait, an exception
    # included, the child has been reaped when run_short returns or
    # raises, killed first if it still ran.
    def self.run_short(path, args, signals:, output_max: 1 << 20,
                       descriptors: {})
      standard = descriptors.keys & [0, 1, 2]
      unless standard.empty?
        raise ArgumentError, "descriptor #{standard.first} of a short-lived " \
                             "child is run_short's own"
      end

      # Each pipe joins outputs as soon as it is made, so the ensure below
      # closes it, also when the next one cannot be made.
      outputs = []
      outputs << Output.new(*IO.pipe, +"".b, false)
      outputs << Output.new(*IO.pipe, +"".b, false)
      stdout, stderr = outputs
      begin
        redirects = { 0 => [File::NULL, File::RDONLY], 1 => stdout.writer,
                      2 => stderr.writer }.merge(descriptors)
        pid = spawn(path, args, redirects: redirects, pgroup: true)
      ensure
        outputs.each { |output| output.writer.close }
      end

      status = nil
      ending = []
      until status
        watched = outputs.reject(&:done).map(&:reader) + [signals.reader]
        IO.select(watched, nil, nil, WAIT_S)
        outputs.each { |output| drain(output, output_max, whole: false) }
        status = reap(pid)
        next if status

        new_signals = signals.take(ending_only: true)
        next if new_signals.empty?

        ending.concat(new_signals)
        Process.kill(ending.size == 1 ? "TERM" : "KILL", pid)
      end
      # Everything the child wrote before it exited is in the pipes now,
      # and no more can come.
      outputs.each { |output| drain(output, output_max, whole: true) }
      raise Interrupted, ending.first unless ending.empty?

      ShortResult.new(status, stdout.bytes, stderr.bytes)
    ensure
      end_child(pid) if pid && status.nil?
      outputs&.each do |output|
        output.reader.close unless output.reader.closed?
        output.writer.close unless output.writer.closed?
      end
    end

    # Kill and reap pid, a child whose wait was cut short, as run_short's
    # is by an exception: one that has already exited or been reaped is
    # no error.
    def self.end_child(pid)
      Process.kill("KILL", pid)
    rescue Errno::ESRCH
      nil
    ensure
      begin
        Process.waitpid(pid)
      rescue Errno::ECHILD
        nil
      end
    end

    def self.reap(pid)
      _, status = Process.waitpid2(pid, Process::WNOHANG)
      status
    end
    private_class_method :reap

    # Read what output's pipe holds without blocking, keeping at most
    # output_max bytes; end of file marks it done. Unless whole, at most
    # one piece is read.
    def self.drain(output, output_max, whole:)
      until output.done
        chunk = output.reader.read_nonblock(65_536, exception: false)
        break if chunk == :wait_readable

        if chunk.nil?
          output.done = true
          break
        end
        kept = output.bytes
        if kept.bytesize < output_max
          kept << chunk.byteslice(0, output_max - kept.bytesize)
        end
        break unless whole
      end
    end
    private_class_method :drain
  end
end
