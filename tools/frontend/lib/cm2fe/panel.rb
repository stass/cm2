# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The front-panel viewer, tools/panel/cm2-panel, as the launcher runs it
# for -P: its spawn, the one line it reports, and its end.
#
# Start. The launcher makes the panel channel, a socket pair, and the
# report pipe, and spawns the viewer before cm2-emu with exactly these
# descriptors: 0 on /dev/null, 1 and 2 on the viewer's log, 3 its end of
# the channel and 4 the pipe's write end. The launcher's copies of the
# viewer's ends are closed at once, so the viewer holds the pipe's only
# write end, and the pipe reads end of file once the viewer has closed
# descriptor 4 or exited. The channel's other end goes to cm2-emu as its
# descriptor 5.
#
# Report. The viewer writes one line, "http://127.0.0.1:PORT/TOKEN/" and
# a line feed, once it can serve, and closes descriptor 4. The viewer's
# output is untrusted: the launcher keeps at most REPORT_MAX_BYTES of the
# pipe and accepts the report only when, within the report limit of the
# spawn, the pipe has given exactly one line of that form and then end of
# file. The line, not the close, proves that the viewer is ready: a close
# alone means that it exited or failed before it could serve. Nothing the
# viewer writes is passed on but that line, which the launcher prints and
# writes to panel.url, and nothing at all reaches cm2-emu.
#
# End. Once the report has been accepted and cm2-emu reaped, whichever
# comes last, the viewer has the exit limit to exit by itself, at the end
# of file cm2-emu's exit gives its channel; then it gets SIGTERM, and
# after the term limit SIGKILL. Every wait is a deadline the launcher's
# loop checks between its other steps, so none holds the emulator.
#
# Outcome. The result's "panel" word comes from how the viewer ended,
# never from the order in which the children exit: "ok" for an exit of
# its own with status 0, which the viewer makes only at the channel's end
# of file after HELLO; "killed" when a signal from the launcher ended it;
# "lost" for any other end.
#
# The viewer is a child like the others: it is signalled only while it
# has not been reaped, by the launcher's one thread, so no signal can
# reach a process that reused its ID.

require "rbconfig"
require "socket"
require_relative "child"
require_relative "shown"

module Cm2fe
  module Panel
    # The viewer, its interpreter or three.js cannot be found.
    class Refused < StandardError
    end

    # The most of the pipe the launcher keeps: more than twice the
    # longest report, 57 bytes.
    REPORT_MAX_BYTES = 128

    # The report's one fixed form. The port is checked against
    # PORT_MAX and the requested port apart from the pattern.
    REPORT_FORM = %r{\Ahttp://127\.0\.0\.1:([1-9][0-9]{0,4})/[0-9a-f]{32}/\n\z}
    PORT_MAX = 65_535

    # The viewer's time limits, in seconds: report_s from the spawn to an
    # accepted report; exit_s from the end wait's start to SIGTERM; term_s
    # from SIGTERM to SIGKILL. Tests shorten them.
    Limits = Struct.new(:report_s, :exit_s, :term_s, keyword_init: true)
    LIMITS = Limits.new(report_s: 10, exit_s: 2, term_s: 2).freeze

    # What runs the viewer: the interpreter, the viewer's script, and the
    # directory of the vendored three.js the viewer checks and serves.
    Programs = Struct.new(:ruby, :viewer, :threejs_dir, keyword_init: true)

    # The tree this library is part of, found through the library's real
    # path, as cm2-launcher finds its lib/.
    TREE_DIR = File.expand_path("../../../..", __dir__)

    # The Programs that run the viewer: the interpreter running the
    # launcher, and the viewer and three.js from the launcher's own place
    # in the tree, each resolved to a real path and checked. No
    # environment variable and no recorded path chooses any of them.
    # Raises Refused.
    def self.locate(tree_dir = TREE_DIR)
      ruby = File.realpath(RbConfig.ruby)
      viewer_dir = File.realpath(File.join(tree_dir, "tools", "panel"))
      threejs_dir = File.realpath(File.join(tree_dir, "third_party", "threejs"))
      [viewer_dir, threejs_dir].each do |dir|
        next if File.directory?(dir)

        raise Refused, "#{Cm2fe.shown_path(dir)} is not a directory"
      end
      unless File.file?(ruby) && File.executable?(ruby)
        raise Refused, "#{Cm2fe.shown_path(ruby)} is not an executable file"
      end

      Programs.new(ruby: ruby, viewer: File.join(viewer_dir, "cm2-panel"),
                   threejs_dir: threejs_dir)
    rescue SystemCallError => e
      raise Refused, "cannot find the front-panel viewer: " \
                     "#{Cm2fe.error_text(e)}"
    end

    # The name of the symbol file an image directory may hold, the copy
    # cm2-mkimage makes of the one beside the runtime's control-store image.
    IMAGE_SYMBOLS_NAME = "paris-ucode.mis"

    # The symbol file cm2-emu's -y names, made absolute, or nil for none:
    # given, the path -y gave, which cm2-emu reads and checks; otherwise
    # IMAGE_SYMBOLS_NAME in image_dir, the run's image directory, the one
    # -g named or the session recorded, when it holds one.
    def self.symbols_path(given, image_dir)
      return File.expand_path(given) if given
      return nil if image_dir.nil?

      path = File.join(image_dir, IMAGE_SYMBOLS_NAME)
      File.file?(path) ? File.expand_path(path) : nil
    end

    # report, the bytes the pipe gave up to its end of file, when it is
    # exactly one line of the fixed form naming port_requested, or any
    # port when that is 0; nil otherwise.
    def self.accepted_report(report, port_requested)
      match = report.b.match(REPORT_FORM)
      return nil if match.nil?

      port = Integer(match[1], 10)
      return nil if port > PORT_MAX
      return nil unless port_requested.zero? || port == port_requested

      report
    end

    # Text for how a reaped status ended: "exited with status N" or
    # "killed by signal N".
    def self.ending_text(status)
      if status.exited?
        "exited with status #{status.exitstatus}"
      else
        "killed by signal #{status.termsig}"
      end
    end

    # One step of the end wait: the signal it sends and the monotonic time
    # it falls due; a signal of nil when no step is left.
    EndWaitStep = Struct.new(:signal, :due)

    # One viewer process, from its spawn to its reaping.
    #
    # The report's state is :pending until the pipe decides it, then
    # :accepted or :failed. A failure's cause is :no_url (the pipe ended,
    # or broke the form, without a valid line) or :not_ready (the report
    # limit passed first). The launcher acts on a failed report with
    # stop_failed_start, once it knows whether the machine failed first.
    class Viewer
      attr_reader :pid, :status, :report, :machine_end

      # Spawn the viewer through the launcher's one spawn function, with
      # log as its standard output and error, and listening at port. The
      # caller keeps log and closes it. Returns the viewer, whose
      # machine_end the caller maps into cm2-emu and then closes with
      # close_machine_end. Raises SystemCallError when the viewer cannot
      # be started, having closed everything it made.
      def self.start(programs, port:, log:, limits: LIMITS)
        arguments = ["--disable-gems", programs.viewer, "--channel-fd", "3",
                     "--report-fd", "4", "--port", port.to_s,
                     "--threejs-dir", programs.threejs_dir]
        begin
          viewer_end, machine_end = UNIXSocket.pair
          report_reader, report_writer = IO.pipe
          redirects = { 0 => [File::NULL, File::RDONLY], 1 => log, 2 => log,
                        3 => viewer_end, 4 => report_writer }
          pid = Child.spawn(programs.ruby, arguments,
                            redirects: redirects, pgroup: true,
                            env: { "LC_ALL" => "C" }, unsetenv_others: true)
        rescue StandardError
          [machine_end, report_reader].compact.each(&:close)
          raise
        ensure
          [viewer_end, report_writer].compact.each(&:close)
        end
        new(pid, machine_end, report_reader, port, limits)
      end

      def initialize(pid, machine_end, report_reader, port, limits)
        @pid = pid
        @machine_end = machine_end
        @report_reader = report_reader
        @port_requested = port
        @limits = limits
        @status = nil
        @report_state = :pending
        @report_bytes = +"".b
        @report_deadline = now + limits.report_s
        @report = nil
        @failure = nil
        @failure_stopped = false
        # Each signal number the launcher sent that went out, with the
        # reason it first went out for: :startup, :end_wait or
        # :escalation.
        @signals_sent = {}
        # The end wait's next step, once the wait has begun; nil before.
        @end_wait_step = nil
      end

      def close_machine_end
        @machine_end.close unless @machine_end.closed?
      end

      # The pipe, for the loop's IO.select, while the report is pending.
      def report_io
        @report_state == :pending ? @report_reader : nil
      end

      def accepted?
        @report_state == :accepted
      end

      def report_failed?
        @report_state == :failed
      end

      def running?
        @status.nil?
      end

      # Read what the pipe holds without blocking, and decide the report
      # once the pipe has given end of file or bytes that break the form,
      # or the report limit has passed. Returns :accepted from the call
      # that accepts it, and nil otherwise: a call that finds the report
      # decided returns at once, so only the deciding call can see it
      # accepted.
      #
      # The limit is checked before the pipe is read: a report that a
      # descheduled launcher finds in the pipe only after the limit is
      # not accepted, whenever the viewer wrote it, so QEMU never starts
      # on a report the launcher took late.
      def read_report
        return nil unless @report_state == :pending

        if now >= @report_deadline
          fail_report(:not_ready)
        else
          take_report_bytes
        end
        accepted? ? :accepted : nil
      end

      # Reap the viewer if it has exited, without waiting.
      def reap
        return unless running?

        _, @status = Process.waitpid2(@pid, Process::WNOHANG)
      end

      # Send signal unless the viewer has been reaped, recording its
      # number with reason, unless it went out before. Returns whether it
      # went out.
      def signal(name, reason)
        return false unless running?

        Process.kill(name, @pid)
        @signals_sent[Signal.list.fetch(name)] ||= reason
        true
      rescue Errno::ESRCH
        false
      end

      # SIGKILL unless reaped, then reap, waiting: SIGKILL cannot be
      # caught, so the wait is short.
      def kill_and_reap(reason)
        signal("KILL", reason)
        _, @status = Process.waitpid2(@pid) if running?
      end

      # End a viewer whose report failed: SIGKILL unless reaped, then
      # reap, then close the pipe. Returns the run's message for the
      # failure the first time, nil after. The reaped status tells an end
      # of the viewer's own from the launcher's SIGKILL, so a viewer that
      # exited by itself is named by its status even when the launcher
      # signalled it a moment after its exit.
      def stop_failed_start
        return nil if @failure_stopped

        @failure_stopped = true
        kill_and_reap(:startup)
        @report_reader.close
        if launcher_signal_reason.nil?
          "panel: viewer #{startup_ending_text}; see panel.log"
        elsif @failure == :not_ready
          "panel: viewer not ready within #{seconds_text(@limits.report_s)} s"
        else
          "panel: viewer did not report its URL; see panel.log"
        end
      end

      # The end wait, once the report has been accepted and machine_ended
      # holds. It is a chain of steps, each a signal and the time it falls
      # due: SIGTERM the exit limit after the wait's start, which is the
      # first call where both hold, and so follows the later of the two
      # within one pass of the loop; then SIGKILL the term limit after
      # SIGTERM actually went out. Each step's time is set when the step
      # before it is taken, so a pass that comes late delays the next
      # step and never shortens the viewer's time between the two.
      def follow_end_wait(machine_ended:)
        return unless accepted? && running? && machine_ended

        @end_wait_step ||= EndWaitStep.new("TERM", now + @limits.exit_s)
        step = @end_wait_step
        return if step.signal.nil? || now < step.due

        signal(step.signal, :end_wait)
        @end_wait_step = if step.signal == "TERM"
                           EndWaitStep.new("KILL", now + @limits.term_s)
                         else
                           EndWaitStep.new(nil, nil)
                         end
      end

      # Seconds until the viewer's next deadline, at least 0, or nil when
      # it has none: the report limit while the report is pending, and
      # the end wait's next signal once that wait has begun.
      def seconds_to_deadline
        deadline = next_deadline
        deadline && [deadline - now, 0].max
      end

      # The result's panel word; the viewer has been reaped.
      def outcome
        return "killed" if launcher_signal_reason
        return "ok" if @status&.success?

        "lost"
      end

      # The line printed once every child has been reaped, or nil: for a
      # viewer that served and then was lost, how it ended; for one the
      # end wait had to signal, that it did not exit. A viewer whose start
      # failed has had its message from stop_failed_start, or the machine
      # failed first and the machine's message explains it.
      def closing_line
        return nil unless accepted?
        return nil if @status.nil?

        reason = launcher_signal_reason
        if reason
          return nil unless reason == :end_wait

          "panel: viewer did not exit after the run; see panel.log"
        elsif !@status.success?
          "panel: viewer #{Panel.ending_text(@status)}; see panel.log"
        end
      end

      private

      def now
        Process.clock_gettime(Process::CLOCK_MONOTONIC)
      end

      # One read of the pipe, at most one byte past the limit, so a report
      # that is too long is seen without keeping more; a read error is the
      # pipe's end.
      def read_report_piece
        room = REPORT_MAX_BYTES + 1 - @report_bytes.bytesize
        @report_reader.read_nonblock(room, exception: false)
      rescue SystemCallError, IOError
        nil
      end

      # Read the pipe until a read would block or the report is decided:
      # at end of file, or at bytes that no end of file could make valid.
      def take_report_bytes
        while @report_state == :pending
          chunk = read_report_piece
          return if chunk == :wait_readable

          if chunk.nil?
            decide_at_end_of_file
          else
            @report_bytes << chunk
            fail_report(:no_url) if form_broken?
          end
        end
      end

      # Whether no end of file can make the bytes so far a valid report:
      # they pass the limit, or hold a line feed and are not exactly one
      # line of the form, as when a byte follows the line.
      def form_broken?
        return true if @report_bytes.bytesize > REPORT_MAX_BYTES
        return false unless @report_bytes.include?("\n")

        Panel.accepted_report(@report_bytes, @port_requested).nil?
      end

      def decide_at_end_of_file
        @report = Panel.accepted_report(@report_bytes, @port_requested)
        if @report
          @report_state = :accepted
          @report_reader.close
        else
          fail_report(:no_url)
        end
      end

      # The pipe stays open until stop_failed_start has reaped the viewer:
      # closed earlier, it would end a slow viewer's report with EPIPE, and
      # the viewer's exit would hide the failure's real cause.
      def fail_report(cause)
        @report_state = :failed
        @failure = cause
      end

      # The reason of the launcher's signal that ended the viewer, or nil
      # when the viewer ended by itself or by another's signal, as its
      # reaped status shows. kill() succeeds on a process that has exited
      # but not been reaped, so a signal that went out proves nothing by
      # itself: the status must name it.
      def launcher_signal_reason
        return nil unless @status&.signaled?

        @signals_sent[@status.termsig]
      end

      def startup_ending_text
        if @status.exited?
          "exited during startup with status #{@status.exitstatus}"
        else
          "was killed by signal #{@status.termsig} during startup"
        end
      end

      def next_deadline
        return @report_deadline if @report_state == :pending
        return nil unless running? && @end_wait_step&.signal

        @end_wait_step.due
      end

      # A limit for a message: "10" for 10 s, "0.2" for 0.2 s.
      def seconds_text(seconds)
        seconds == seconds.to_i ? seconds.to_i.to_s : seconds.to_s
      end
    end
  end
end
