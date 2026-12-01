# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2 run: start cm2-emu and QEMU, connect them, keep the run's
# bookkeeping while they serve, and end the run.
#
# A run goes through numbered steps. Steps 1 to 8 check every input and
# make what the children need, so that a refusal comes before anything
# is spawned; step 9 spawns the machine and waits for its "ready"; step
# 10 raises the session's clock; step 11 spawns QEMU; step 12 serves
# until every child has been reaped and then writes the result:
#
#    1. read the launcher configuration and ask cm2-emu config about its
#       machine settings;
#    2. locate the cm2-qemu installation, hash the firmware (which must
#       be a known one) and the QEMU binary;
#    3. check the image, when the run has one, against the guest files
#       the configuration generates, and open the session, or make a new
#       one under a temporary name; the step leaves the disk's owner,
#       which the later steps ask about everything that differs between
#       a session run and a batch run;
#    4. choose the clock base B: the session's mark, or for a batch run
#       the image's guest-clock-end;
#    5. make the run directory, or check the caller's;
#    6. make the disk QEMU writes: a batch run's overlay on the image, or
#       a new session's disk;
#    7. build QEMU's argument vector and the identity;
#    8. make the felink and control socket pairs;
#    9. with -P, spawn the front-panel viewer; spawn cm2-emu serve, and
#       run the loop until "ready" and, with -P, the viewer's accepted
#       report;
#   10. for a session run, write the session's starting mark, and give
#       a new session its name;
#   11. spawn QEMU, and with -N print that the guest network is attached;
#   12. run the loop until every child has been reaped; remove the run's
#       temporary files, print the machine's warnings, write the result
#       file, and record the clock's end in the session, or, for a run
#       that ran no guest, leave the session as step 3 found it.
#
# The loop is single-threaded. Each pass waits in IO.select on the
# control channel, the viewer's report pipe while its report is pending,
# and the signal pipe, for at most LOOP_WAIT_S and no longer than until
# the viewer's next deadline; reaps the children that have exited; acts
# on queued signals; acts on every whole report one read of the control
# channel brings; reads the viewer's report pipe and acts on the viewer's
# deadlines; and then raises the session's mark once, to the last time
# the machine has reported. A pass therefore holds one session rewrite
# at most, however many time reports it read, and the next pass's
# signals wait for no more.
#
# How the run ended is a few facts and the machine's reports. end_run is
# the one method that ends a run the launcher ends itself, and the only
# code that sends "end"; its first call records the cause (EndCause),
# and later calls change nothing. The launcher also records why a
# SIGKILL it sent reached the machine, if one did. Whether the run ran a
# guest is derived once (no_guest_ran?): QEMU was never spawned, or the
# machine reports that the stream never began. result_values derives the
# result from those facts, the children's statuses and the reports, and
# step 12 undoes the session's changes exactly when no guest ran.
#
# Escalation is a second ending signal or a second unexpected exception;
# both call escalate, which sends SIGKILL to every child not yet reaped.
# The launcher signals a child only while it has not reaped it, and one
# thread both reaps and signals, so no signal can reach a process that
# reused a reaped child's ID.
#
# Every way out goes through step 12, finish: after the loop, and after
# a second unexpected exception, which raises Abandoned out of the loop
# once escalate has been sent and every child reaped. Each of finish's
# parts runs whatever the others did, so the result is written, the
# session left consistent and its lock closed, last, on every exit.
#
# A run is a batch run, on a fresh overlay of a sealed image that step 12
# removes, or a session run, on a session's disk: a blank or imported
# disk, or an overlay on a sealed image. Paired snapshots need QMP, which
# this launcher does not have.
#
# With -N, the run has the guest network: QEMU's vector gains the
# network's part, the result file reads "network user", and nothing else
# changes. cm2-emu is never told, the identity and the guest files are
# the same as without it, and nothing in the launcher waits on it.
#
# With -P, the front-panel viewer (panel.rb) runs beside the machine. Its
# waits never hold the emulator: the wait for its report falls before
# QEMU starts, while the machine waits for its first frame, and its end
# wait after the machine has been reaped. A failed report is acted on
# only once the control channel has given "ready" or its end, so a
# machine that failed first, which leaves the viewer without HELLO, gives
# the run its own failure.

require "fileutils"
require "io/console"
require "socket"
require "tmpdir"
require_relative "child"
require_relative "clock"
require_relative "config"
require_relative "control"
require_relative "emu"
require_relative "files"
require_relative "guest_config"
require_relative "host"
require_relative "image"
require_relative "key"
require_relative "panel"
require_relative "result"
require_relative "session"
require_relative "shown"
require_relative "vector"

module Cm2fe
  # cm2 run's arguments, as the command parsed them. Paths are as given;
  # flags are booleans; budget_limits and disabled_fastpaths are lists;
  # panel_port is -P's port, 0 to 65535, or nil without -P; symbols_path
  # is -y's path, only with -P, or nil; guest_network is -N; picture is
  # -G's path, or nil.
  RunRequest = Struct.new(:config_path, :session_dir, :image_dir, :blank_mib,
                          :qemu_dir, :run_dir, :exchange, :cdrom,
                          :recording, :picture, :budget_limits,
                          :disabled_fastpaths, :no_fastpaths, :strict,
                          :pacing, :interactive,
                          :qemu_log, :firmware_prompt, :single_user,
                          :panel_port, :symbols_path, :guest_network,
                          keyword_init: true)

  class Run
    LOOP_WAIT_S = 0.1

    # The sizes the launcher hashes: far above any cm2-qemu binary and
    # the 382,048-byte firmware.
    QEMU_BINARY_MAX_BYTES = 1 << 30
    FIRMWARE_MAX_BYTES = 16 << 20

    # A batch run's disk, in the run directory.
    OVERLAY_NAME = "overlay.qcow2"

    # The run directory's files that must not outlive the run, whatever
    # its result: a batch run's disk and a paired snapshot's parts.
    TEMPORARY_RUN_FILES = [OVERLAY_NAME, "machine.snapshot",
                           "restore.snapshot", "vmstate"].freeze

    # A step before QEMU's spawn that cannot go on. The message is the
    # reason, for the user and the result's message.
    class LaunchFailed < StandardError
    end

    # The refusals the steps raise for input the run cannot use.
    # Anything else that escapes a step is a launcher bug.
    REFUSALS = [LaunchFailed, Interrupted, Config::Refused, Emu::Refused,
                Vector::Refused, Session::Refused, Session::WriteFailed,
                Files::Refused, Image::Refused, Image::ManifestRefused,
                GuestConfig::Refused, Key::Error, Clock::Refused,
                Panel::Refused].freeze

    # Why the launcher ended the run itself: the first call of end_run.
    # kind is :channel_broken when a report broke the control channel's
    # rules, which makes the exit status 1 whatever the machine said
    # before, and :other for every other cause. message is the reason,
    # printed and written as the result's message.
    EndCause = Struct.new(:kind, :message)

    # Raised to leave the loop for good at a second unexpected exception,
    # once escalate has been sent and every child reaped; main then runs
    # step 12. An Exception, not a StandardError, so that no rescue of
    # the steps' errors catches it on the way.
    class Abandoned < Exception
    end

    # The owner of a batch run's disk, with the methods of
    # Session::Handle that cm2 run asks: a fresh overlay of the image in
    # the run directory, which step 12 removes whatever the result, and
    # no clock lineage, since the run starts at the image's
    # guest-clock-end and writes nothing back (rule 2). So it has no
    # name to take, no lock for QEMU, and nothing to undo or release.
    class BatchOverlay
      def initialize(image)
        @image = image
      end

      def clock_base
        @image.manifest.guest_clock_end_s
      end

      def disk_path(run_dir)
        File.join(run_dir, OVERLAY_NAME)
      end

      def new_disk_path(run_dir)
        disk_path(run_dir)
      end

      # Set the overlay qemu-img made to mode 0600, which the umask may
      # have narrowed so far that QEMU could not open it to write. It is
      # not flushed: step 12 removes it.
      def finish_new_disk(path)
        File.chmod(Files::FILE_MODE, path)
      end

      def keeps_clock?
        false
      end

      def rewrite_clock(_clock_s, state: nil); end

      def take_name; end

      def lock_for_child
        nil
      end

      def undo; end

      def release; end
    end

    # One child: its name for messages, its process ID once spawned and
    # its Process::Status once reaped.
    ChildProcess = Struct.new(:name, :pid, :status) do
      def spawned?
        !pid.nil?
      end

      def running?
        spawned? && status.nil?
      end
    end

    def initialize(request, env:, err: $stderr)
      @request = request
      @env = env
      @err = err
      @stderr_lost = false
      @machine = ChildProcess.new("cm2-emu")
      @qemu = ChildProcess.new("QEMU")
      @control = nil
      # With -P, the programs that run the viewer, which step 2 finds,
      # and the viewer, a Panel::Viewer, once step 9 has spawned it.
      @viewer_programs = nil
      @viewer = nil
      # The message of a viewer's failed start that came when the run was
      # already ending, for step 12 to print; nil otherwise.
      @unshown_viewer_failure = nil
      # How the run ends: the cause end_run recorded, if any; why a
      # SIGKILL the launcher sent reached the machine: nil, :report (it
      # broke the channel's rules) or :escalation; whether the run itself
      # succeeded, which step 12 decides; and whether a part of step 12
      # failed.
      @end_cause = nil
      @machine_kill = nil
      @run_succeeded = false
      @finish_failed = false
      @ending_signals = 0
      @unexpected_exceptions = 0
      @machine_lost_noticed = false
      # The image the run's disk is an overlay on, once checked; nil for
      # a disk without an image.
      @image = nil
      # What owns the disk QEMU writes and its clock, which step 3 makes:
      # a session run's Session::Handle, which owns the session's changes
      # and its lock, or a batch run's BatchOverlay, which keeps nothing.
      # Every later step asks it what differs between the two. Then the
      # reported time the mark was last raised for, and whether that
      # rewrite failed.
      @disk_owner = nil
      @marked_time_ns = nil
      @session_rewrite_failed = false
      # "ended"'s STORE once checked against the sequencers, for the
      # result file; nil without "ended", for none, or once refused.
      @control_store = nil
      @run_dir = nil
      @created_run_dir = false
      @identity = nil
      @clock_base = nil
      @console_mode = nil
      @qemu_owns_terminal = false
    end

    # Run, and return the exit status. Every exception is rescued here
    # and in serve, so a launcher bug ends the run as a signal would, and
    # every way out reaches finish.
    def main
      @signals = Signals.new
      begin
        begin
          launch
        rescue *REFUSALS => e
          fail_launch(e.message)
        rescue Abandoned
          raise
        rescue Exception => e
          unexpected(e)
        end
        serve
      rescue Abandoned
        nil
      end
      finish
    end

    private

    # ---- Steps 1 to 11 ------------------------------------------------

    def launch
      read_configuration
      read_installation
      open_session
      choose_clock_base
      make_run_directory
      make_disk
      build_vector
      make_channels
      spawn_viewer
      spawn_machine
      wait_until_ready
      write_starting_mark
      spawn_qemu
    end

    # Step 1. The machine's settings go to cm2-emu config as -s flags;
    # its parser is their one judge, and its diagnostic follows the
    # launcher configuration's path.
    def read_configuration
      @config = Config.read(@request.config_path)
      @emu_path = Emu.locate(@env)
      @settings = @config.machine_settings.map(&:flag)
      begin
        @machine_info = Emu.config(@emu_path, @settings, signals: @signals)
      rescue Emu::Refused => e
        raise LaunchFailed,
              "#{Cm2fe.shown_path(@request.config_path)}: #{e.message}"
      end
    end

    # Step 2. The firmware must be a known one, since its entry says
    # whether QEMU needs the NVRAM script; the QEMU binary is hashed for
    # the identity, with no table, since builds differ between hosts.
    # With -P, the viewer and its interpreter are found here, before
    # anything starts.
    def read_installation
      dir = @request.qemu_dir || @env["CM2_QEMU"]
      if dir.nil? || dir.empty?
        raise LaunchFailed,
              "no cm2-qemu installation: give -q or set CM2_QEMU"
      end

      @installation = Vector.locate_installation(dir)
      interrupt = -> { @signals.check_ending! }
      firmware_sha256, = Files.sha256_input(
        @installation.firmware, max_bytes: FIRMWARE_MAX_BYTES,
                                interrupt: interrupt
      )
      @firmware_entry = Vector::KNOWN_FIRMWARE[firmware_sha256]
      unless @firmware_entry
        raise LaunchFailed,
              "#{Cm2fe.shown_path(@installation.firmware)}: sha256 " \
              "#{firmware_sha256} is no firmware the launcher knows"
      end
      @firmware = Vector::InputFile.new(@installation.firmware,
                                        firmware_sha256)
      qemu_sha256, = Files.sha256_input(
        @installation.qemu, max_bytes: QEMU_BINARY_MAX_BYTES,
                            interrupt: interrupt
      )
      @qemu_binary = Vector::InputFile.new(@installation.qemu, qemu_sha256)
      if @request.exchange
        @exchange = existing_input(@request.exchange, "exchange disk")
      end
      @cdrom = existing_input(@request.cdrom, "CD image") if @request.cdrom
      @recording = new_output(@request.recording, "recording") \
        if @request.recording
      @picture = new_output(@request.picture, "picture") if @request.picture
      @viewer_programs = Panel.locate if @request.panel_port
    end

    # An input file QEMU opens, as an absolute, link-free path, refused
    # unless it is a regular file.
    def existing_input(path, what)
      resolved = File.realpath(path)
      Files.open_input(resolved, max_bytes: Image::DISK_MAX_BYTES) { nil }
      resolved
    rescue SystemCallError => e
      raise LaunchFailed,
            "#{what} #{Cm2fe.shown_path(path)}: #{Cm2fe.error_text(e)}"
    end

    # The absolute path of a file cm2-emu creates, the recording or the
    # picture, named what; cm2-emu refuses one that exists.
    def new_output(given, what)
      path = File.join(File.realpath(File.dirname(given)), File.basename(given))
      if File.exist?(path) || File.symlink?(path)
        raise LaunchFailed, "#{what} #{Cm2fe.shown_path(path)} already exists"
      end

      path
    rescue SystemCallError => e
      raise LaunchFailed, "#{what} #{Cm2fe.shown_path(given)}: " \
                          "#{Cm2fe.error_text(e)}"
    end

    # Step 3. An image is checked before anything of it is used: its
    # manifest's tag under the per-user key, then the image's hash and
    # header in one read, then the hash of the guest files the launcher
    # configuration generates against the manifest's (invariant I7). Only
    # this step knows a run's image, an existing session's included, so
    # only it generates those files; a run on a blank or imported disk
    # generates none. The step's product is @disk_owner: a batch run's
    # BatchOverlay, or a session's handle. An existing session is locked,
    # its image checked, and its disk checked as the image is (a file of
    # its own directory, the user's alone) with its header, before QEMU
    # can open it; a new one is made under a temporary name with its lock
    # taken first, and takes its name in step 10.
    def open_session
      if @request.session_dir.nil?
        open_image(@request.image_dir)
        @disk_owner = BatchOverlay.new(@image)
        return
      end

      @session_dir = File.expand_path(@request.session_dir)
      if File.exist?(@session_dir) || File.symlink?(@session_dir)
        open_existing_session
      else
        create_session
      end
    end

    # Check the image in dir as every launch checks it, against the guest
    # files the launcher configuration's machine settings and host name
    # generate, which the check generates once the image has passed, and
    # keep it as @image.
    def open_image(dir)
      generate = lambda do
        GuestConfig.generate(@machine_info.keys, @config.hostname).sha256
      end
      @image = Image.check_for_launch(
        dir, guest_config_sha256: generate, env: @env,
             interrupt: -> { @signals.check_ending! }
      )
    end

    def open_existing_session
      if @request.blank_mib || @request.image_dir
        raise LaunchFailed, "-#{@request.blank_mib ? 'B' : 'g'} is for a " \
                            "new session, and " \
                            "#{Cm2fe.shown_path(@session_dir)} exists"
      end

      session = Session.open(@session_dir)
      @disk_owner = session
      check_session_image(session.record) if session.record.image_dir
      Image.check_session_disk(File.join(@session_dir, Session::DISK_NAME))
      return unless session.record.state == "running"

      say "the session's last run ended uncleanly; its clock goes on " \
          "from the mark it left"
    end

    # A session's disk is an overlay on the image the session was made
    # on, so the image must still be that one.
    def check_session_image(record)
      open_image(record.image_dir)
      return if @image.sha256 == record.image_sha256

      raise LaunchFailed, "session #{Cm2fe.shown_path(@session_dir)} is an " \
                          "overlay on the image with sha256 " \
                          "#{record.image_sha256}, but " \
                          "#{Cm2fe.shown_path(@image.path)} has sha256 " \
                          "#{@image.sha256}"
    end

    # A new session is an overlay on the image -g names, its clock at the
    # image's guest-clock-end, or with -B a blank disk, its clock at the
    # front-end epoch (rule 1).
    def create_session
      if @request.image_dir
        open_image(@request.image_dir)
        record = Session.record_on_image(@image.dir, @image.sha256,
                                         @image.manifest.guest_clock_end_s)
      elsif @request.blank_mib
        record = Session.record_without_image(Clock::EPOCH_S)
      else
        raise LaunchFailed,
              "session #{Cm2fe.shown_path(@session_dir)} does not exist; " \
              "create it on an image with -g, blank with -B, or import a " \
              "disk with cm2 session-import"
      end

      begin
        @disk_owner = Session.create(@session_dir, record)
      rescue SystemCallError => e
        raise LaunchFailed, "cannot create session " \
                            "#{Cm2fe.shown_path(@session_dir)}: " \
                            "#{Cm2fe.error_text(e)}"
      end
      return unless @image

      say "the session's disk is an overlay on the image, and the overlay " \
          "belongs to you: changes made inside the guest, to the CM " \
          "configuration files for instance, are not checked against the " \
          "launcher configuration"
    end

    # Step 4. A session run starts at the session's mark (rule 3), and a
    # batch run at its image's guest-clock-end (rule 2), so every batch
    # run of an image starts at the same time. Rule 6 refuses a base too
    # close to SunOS's limit.
    def choose_clock_base
      @clock_base = @disk_owner.clock_base
      Clock.check_base(@clock_base)
    end

    # Step 5. @run_dir names the run's directory, which step 12 writes
    # into and cleans, only once the directory is the run's: a directory
    # the caller gave becomes the run's once it has passed every check,
    # private, empty and with paths QEMU can use, so a refused one keeps
    # whatever it held and gets no result; one the run made is the run's
    # from its creation.
    def make_run_directory
      if @request.run_dir
        candidate = File.expand_path(@request.run_dir)
        Session.check_private_directory(candidate, "run directory")
        unless Dir.empty?(candidate)
          raise LaunchFailed,
                "run directory #{Cm2fe.shown_path(candidate)} is not empty"
        end
        check_run_directory_paths(candidate)
        @run_dir = candidate
      else
        begin
          @run_dir = Dir.mktmpdir("cm2-run.")
        rescue SystemCallError => e
          raise LaunchFailed,
                "cannot create a run directory: #{Cm2fe.error_text(e)}"
        end
        @created_run_dir = true
        check_run_directory_paths(@run_dir)
      end
    end

    # Every socket path must fit the platform's limit, and the
    # directory's path may hold no "%", which QEMU's log file name could
    # not hold.
    def check_run_directory_paths(dir)
      if dir.include?("%")
        raise LaunchFailed, "run directory #{Cm2fe.shown_path(dir)} " \
                            "holds a \"%\", which QEMU's log file name " \
                            "cannot hold"
      end

      %w[console.sock monitor.sock].each do |name|
        path = File.join(dir, name)
        next if Host.socket_path_fits?(path)

        raise LaunchFailed, "socket path #{Cm2fe.shown_path(path)} is " \
                            "longer than the " \
                            "#{Host::SOCKET_PATH_BYTES - 1}-byte limit"
      end
    end

    # Step 6. The disk QEMU writes, unless it exists already, as an
    # existing session's does: a batch run's overlay in the run
    # directory, or a new session's disk in its temporary directory, an
    # overlay or a blank disk. An overlay takes the image's virtual size;
    # QEMU attaches the image as its backing node from the command line,
    # so qemu-img gets no backing name and opens no file but the one it
    # creates. The disk's owner then finishes it: a session's is made the
    # user's alone and flushed through the drive's cache before step 10
    # writes the session file that names it; a batch run's overlay is
    # discarded at the run's end.
    def make_disk
      disk = @disk_owner.new_disk_path(@run_dir)
      return if disk.nil?

      size = @image ? @image.virtual_size.to_s : "#{@request.blank_mib}M"
      create_qcow2(disk, size)
      begin
        @disk_owner.finish_new_disk(disk)
      rescue SystemCallError => e
        raise LaunchFailed, "disk #{Cm2fe.shown_path(disk)}: " \
                            "#{Cm2fe.error_text(e)}"
      end
    end

    # Have qemu-img create a qcow2 disk at path, an absolute path, so that
    # no name reads as a protocol prefix, of size bytes, or MiB with an
    # "M".
    def create_qcow2(path, size)
      args = ["create", "-q", "-f", "qcow2", path, size]
      result = begin
        Child.run_short(@installation.qemu_img, args, signals: @signals)
      rescue SystemCallError => e
        raise LaunchFailed, "cannot run " \
                            "#{Cm2fe.shown_path(@installation.qemu_img)}: " \
                            "#{Cm2fe.error_text(e)}"
      end
      return if result.status.success?

      diagnostic = result.stderr.split("\n").last(3).map do |line|
        Cm2fe.shown(line)
      end
      raise LaunchFailed, "qemu-img could not create " \
                          "#{Cm2fe.shown_path(path)}: #{diagnostic.join('; ')}"
    end

    # Step 7. The disk is named as QEMU opens it: a new session's by its
    # final path, which it has by then. An overlay reaches its image
    # through the image's node, which names the image by the path step 3
    # hashed.
    def build_vector
      image = @image && Vector::InputFile.new(@image.path, @image.sha256)
      front_end = Vector::FrontEnd.new(
        binary: @qemu_binary, firmware: @firmware, image: image,
        machine: @config.machine, memory_mib: @config.memory_mib,
        firmware_lacks_vme_node: @firmware_entry.lacks_vme_node,
        window_base: @machine_info.window_base,
        window_size: @machine_info.window_size,
        am_mask: @machine_info.am_mask, quantum_ns: @machine_info.quantum_ns
      )
      run = Vector::RunOptions.new(
        run_dir: @run_dir, disk: @disk_owner.disk_path(@run_dir),
        exchange: @exchange, cdrom: @cdrom, clock_base: @clock_base,
        interactive: @request.interactive, qemu_log: @request.qemu_log,
        firmware_prompt: @request.firmware_prompt,
        single_user: @request.single_user,
        guest_network: @request.guest_network
      )
      @vector = Vector.build(front_end, run)
      @identity = Vector.identity(@vector)
    end

    # Step 8. UNIXSocket.pair sets close-on-exec on both ends, so each
    # end reaches only the child it is mapped into.
    def make_channels
      @felink_machine_end, @felink_qemu_end = UNIXSocket.pair
      control_launcher_end, @control_machine_end = UNIXSocket.pair
      @control = Control::Channel.new(control_launcher_end)
    end

    # Step 9, with -P: the viewer, before the machine, with its output in
    # panel.log, its end of the panel channel and the report pipe's write
    # end, all of which the launcher closes at once. The launcher keeps
    # the channel's other end for the machine.
    def spawn_viewer
      return unless @request.panel_port

      log = create_run_file("panel.log")
      begin
        @viewer = Panel::Viewer.start(@viewer_programs,
                                      port: @request.panel_port, log: log,
                                      limits: Panel::LIMITS)
      rescue SystemCallError => e
        raise LaunchFailed, "cannot start the front-panel viewer " \
                            "#{Cm2fe.shown_path(@viewer_programs.viewer)}: " \
                            "#{Cm2fe.error_text(e)}"
      ensure
        log.close
      end
    end

    # Step 9. The machine gets exactly descriptors 0 and 1 on /dev/null,
    # 2 on machine.err, 3 its end of felink, 4 its end of the control
    # channel and, with -P, 5 its end of the panel channel, a process
    # group of its own and the launcher's environment. The launcher's
    # copies of the machine's ends are closed however the spawn went,
    # machine.err's creation included, so the control channel reads end
    # of file when the machine exits, and the viewer reads it on the
    # panel channel then, or at once when no machine holds the other end.
    # A step that fails before this one leaves them to end_run.
    def spawn_machine
      begin
        machine_err = create_run_file("machine.err")
        redirects = { 0 => [File::NULL, File::RDONLY],
                      1 => [File::NULL, File::WRONLY], 2 => machine_err,
                      3 => @felink_machine_end, 4 => @control_machine_end }
        redirects[5] = @viewer.machine_end if @viewer
        @machine.pid = Child.spawn(@emu_path, serve_arguments,
                                   redirects: redirects, pgroup: true)
      rescue SystemCallError => e
        raise LaunchFailed, "cannot start #{Cm2fe.shown_path(@emu_path)}: " \
                            "#{Cm2fe.error_text(e)}"
      ensure
        machine_err&.close
        close_machine_ends
      end
      create_run_file("machine.pid") { |file| file.write("#{@machine.pid}\n") }
    end

    # cm2-emu serve's arguments: the bus timer that QEMU's model of the
    # configured machine builds in, the time-report interval, the run's
    # choices, with -P the panel's descriptor and symbol file, -y's or by
    # default the run's image's, whether -g named it or the session
    # recorded it, and one -s per machine. line, in the file's order.
    def serve_arguments
      args = ["serve", "-E", @config.machine.bus_timeout_ns.to_s,
              "-U", @config.time_report_s.to_s]
      args << "-F" if @request.no_fastpaths
      args << "-I" if @request.strict
      @request.budget_limits.each { |limit| args.push("-M", limit) }
      @request.disabled_fastpaths.each { |name| args.push("-n", name) }
      args.push("-o", @recording) if @recording
      args.push("-G", @picture) if @picture
      args << "-R" if @request.pacing
      if @viewer
        args.push("-P", "5")
        symbols = Panel.symbols_path(@request.symbols_path, @image&.dir)
        args.push("-y", symbols) if symbols
      end
      args + @settings.flat_map { |flag| ["-s", flag] }
    end

    # The rest of step 9: the loop until the launch is settled
    # (launch_settled?). A machine that ended before "ready" failed to
    # start; a viewer's failed report ends the run in the loop
    # (act_on_failed_report).
    def wait_until_ready
      run_loop { launch_settled? }
      raise LaunchFailed, @end_cause.message if @end_cause
      return if @control.ready

      tail = Files.tail_lines(File.join(@run_dir, "machine.err"))
      message = +"the machine ended before it was ready"
      message << "; machine.err ends: #{tail.join(' / ')}" unless tail.empty?
      raise LaunchFailed, message
    end

    # Whether step 9's loop is done: the run has ended; or the control
    # channel has ended without "ready", which the machine's exit brings
    # once what it wrote has been read; or QEMU may start, since the
    # machine is ready and, under -P, the viewer has reported its URL.
    def launch_settled?
      return true if @end_cause

      machine_failed = !@control.ready && !@control.open?
      viewer_ready = @viewer.nil? || @viewer.accepted?
      qemu_may_start = @control.ready && viewer_ready
      machine_failed || qemu_may_start
    end

    # Step 10. Rule 3's starting mark, and a new session's name: the
    # rename fails, and so refuses the run, if a directory that is not
    # empty has appeared there, and the directory that holds the session
    # is flushed after it. Nothing but QEMU's spawn follows; a
    # launch that fails from here on leaves the session as found, which
    # the handle can undo whichever part of the rewrite failed. The
    # starting mark replaces any mark a time report raised before it, so
    # the next pass raises the mark again for the last time reported. A
    # batch run's disk owner writes nothing back (rule 2) and has no name
    # to take.
    def write_starting_mark
      @disk_owner.rewrite_clock(Clock.starting_mark(@clock_base),
                                state: "running")
      @marked_time_ns = nil
      @disk_owner.take_name
    rescue SystemCallError => e
      raise LaunchFailed, "cannot name the session " \
                          "#{Cm2fe.shown_path(@session_dir)}: " \
                          "#{Cm2fe.error_text(e)}"
    end

    # Step 11. QEMU gets descriptors 0 to 2 (the terminal, or /dev/null
    # and its two logs), 3 its end of felink and, for a session run, 4 the
    # session's lock, so the session stays locked while QEMU lives; an
    # environment of exactly LC_ALL=C and TMPDIR; and, unless
    # interactive, a process group of its own, so the terminal's signals
    # reach the launcher alone. Once QEMU runs, a run with the guest
    # network says so, since its guest reaches this host.
    def spawn_qemu
      launch_form = Vector.launch_form(@vector)
      redirects = { 3 => @felink_qemu_end,
                    4 => @disk_owner.lock_for_child }.compact
      logs = []
      if @request.interactive
        redirects.merge!(0 => $stdin, 1 => $stdout, 2 => $stderr)
        @console_mode = $stdin.console_mode if $stdin.tty?
      else
        logs = [create_run_file("qemu.out"), create_run_file("qemu.err")]
        redirects.merge!(0 => [File::NULL, File::RDONLY], 1 => logs[0],
                         2 => logs[1])
      end
      begin
        @qemu.pid = Child.spawn(
          launch_form.first, launch_form.drop(1),
          redirects: redirects, pgroup: !@request.interactive,
          env: { "LC_ALL" => "C", "TMPDIR" => @run_dir },
          unsetenv_others: true
        )
      rescue SystemCallError => e
        raise LaunchFailed, "cannot start QEMU " \
                            "#{Cm2fe.shown_path(launch_form.first)}: " \
                            "#{Cm2fe.error_text(e)}"
      ensure
        logs.each(&:close)
        @felink_qemu_end.close
      end
      @qemu_owns_terminal = @request.interactive
      if @request.guest_network
        say "guest network attached: the guest reaches this host's " \
            "loopback interface at #{GuestConfig::HOST_ADDRESS}"
      end
      return if @request.interactive

      console = File.join(@run_dir, "console.sock")
      say "QEMU waits for a console client on #{Cm2fe.shown_path(console)}"
    end

    # A file of the run directory, created by the creation funnel. With a
    # block, the file is written and closed; without one, it is returned
    # open.
    def create_run_file(name, &block)
      Files.create_exclusive(File.join(@run_dir, name), &block)
    rescue SystemCallError => e
      raise LaunchFailed, "cannot create " \
                          "#{Cm2fe.shown_path(File.join(@run_dir, name))}: " \
                          "#{Cm2fe.error_text(e)}"
    end

    # ---- Ending the run -------------------------------------------------

    # A step before QEMU's spawn failed. end_run sends "end" to a machine
    # already spawned, and the loop reaps it; step 12 leaves the session
    # as step 3 found it, since no guest ran.
    def fail_launch(message)
      end_run(:other, message)
    end

    # The first call ends the run: it records the cause, prints the
    # reason, sends "end" to the machine if it runs and the channel is
    # open, and sends SIGTERM to QEMU, or, before QEMU's spawn, closes
    # QEMU's end of felink, so that a machine that does not read "end"
    # still finds end of file there. It also closes every end of the
    # machine's that the launcher still holds, so that a launch that
    # failed before the machine's spawn reads end of file on the control
    # channel, and the viewer on the panel channel, whichever step
    # failed. A later call changes nothing.
    def end_run(kind, message)
      return if @end_cause

      @end_cause = EndCause.new(kind, message)
      say message
      @control.request("end") if @machine.running? && @control
      close_machine_ends
      if @qemu.spawned?
        signal_child(@qemu, "TERM")
      elsif @felink_qemu_end && !@felink_qemu_end.closed?
        @felink_qemu_end.close
      end
    end

    # Close the launcher's copies of the machine's ends of felink, the
    # control channel and the panel channel, those that are open. They
    # belong to the machine alone: held by the launcher, they would keep
    # the control channel and the viewer from reading end of file when
    # no machine holds them.
    def close_machine_ends
      [@felink_machine_end, @control_machine_end].each do |io|
        io.close if io && !io.closed?
      end
      @viewer&.close_machine_end
    end

    # A second ending signal or a second unexpected exception: SIGKILL to
    # every child not yet reaped, the viewer included.
    def escalate
      kill_machine(:escalation)
      signal_child(@qemu, "KILL")
      @viewer&.signal("KILL", :escalation)
    end

    # SIGKILL to the machine, recording why only if it reached a machine
    # that had not been reaped: a machine that had already exited still
    # reads as lost.
    def kill_machine(reason)
      @machine_kill ||= reason if signal_child(@machine, "KILL")
    end

    # Send signal to child unless it has been reaped. Returns whether the
    # signal went out.
    def signal_child(child, signal)
      return false unless child.running?

      Process.kill(signal, child.pid)
      true
    rescue Errno::ESRCH
      false
    end

    # An exception no step expected: a launcher bug. Before QEMU's spawn
    # it fails the launch; afterwards it ends the run and the loop goes
    # on, so the machine reports its end and every child is reaped. A
    # second one escalates, reaps every child with a blocking wait, and
    # raises Abandoned, which leaves the loop for step 12.
    def unexpected(error)
      description = Cm2fe.launcher_error(error)
      @unexpected_exceptions += 1
      if @unexpected_exceptions > 1
        abandon(description)
      elsif @qemu.spawned?
        end_run(:other, description)
      else
        fail_launch(description)
      end
    end

    # Raises Abandoned once every child has been reaped.
    def abandon(description)
      say description
      escalate
      [@machine, @qemu].each do |child|
        child.status = Process.waitpid2(child.pid)[1] if child.running?
      end
      @viewer&.kill_and_reap(:escalation)
      restore_terminal
      raise Abandoned
    end

    # ---- The loop ---------------------------------------------------------

    # Serve until every child spawned has been reaped, the viewer
    # included, and the control channel read to its end, so that no
    # report the machine wrote is left unread. An unexpected exception
    # ends the run and the loop goes on; Abandoned leaves it.
    def serve
      run_loop do
        !@machine.running? && !@qemu.running? && !@control&.open? &&
          !@viewer&.running?
      end
    rescue Abandoned
      raise
    rescue Exception => e
      unexpected(e)
      retry
    end

    def run_loop
      until yield
        watched = [@signals.reader]
        watched << @control.io if @control&.open?
        watched << @viewer.report_io if @viewer&.report_io
        IO.select(watched, nil, nil, loop_wait_s)
        reap_children
        act_on_signals
        read_reports
        follow_viewer
        follow_reported_time
        notice_machine_lost
      end
    end

    # A pass waits at most LOOP_WAIT_S, a safety net for a child's exit,
    # which raises no event the loop watches, and no longer than until
    # the viewer's next deadline, so each is acted on when it falls.
    def loop_wait_s
      viewer_wait_s = @viewer&.seconds_to_deadline
      viewer_wait_s ? [LOOP_WAIT_S, viewer_wait_s].min : LOOP_WAIT_S
    end

    def reap_children
      [@machine, @qemu].each do |child|
        next unless child.running?

        _, status = Process.waitpid2(child.pid, Process::WNOHANG)
        next unless status

        child.status = status
        restore_terminal if child.equal?(@qemu)
      end
      @viewer&.reap
    end

    # The viewer's part of a pass: its report, read and decided, an
    # accepted one shown to the user; a failed one acted on; and the end
    # wait, which begins once the machine has been reaped. Nothing is
    # printed about a viewer lost while the run goes on, since QEMU may
    # own the terminal; step 12 reports it.
    def follow_viewer
      return unless @viewer

      publish_panel_url if @viewer.read_report == :accepted
      act_on_failed_report
      @viewer.follow_end_wait(machine_ended: !@machine.running?)
    end

    # The accepted report, the one thing taken from the viewer's output:
    # printed, and written to panel.url for harnesses. A panel.url that
    # cannot be written ends the run.
    def publish_panel_url
      say "panel at #{@viewer.report.chomp}"
      create_run_file("panel.url") { |file| file.write(@viewer.report) }
    rescue LaunchFailed => e
      end_run(:other, e.message)
    end

    # A failed report is acted on once the control channel has given
    # "ready" or its end, which costs no time, since the machine reads no
    # request before "ready": the viewer is killed unless it has been
    # reaped, and reaped, and the run ends with the viewer's message. A
    # channel that ended without "ready" means that the machine failed
    # first, and left the viewer without HELLO; the machine's failure is
    # then the run's (wait_until_ready), and the viewer's message is not
    # shown. A run that was already ending keeps its own cause, and step
    # 12 prints the viewer's message.
    def act_on_failed_report
      return unless @viewer.report_failed?

      machine_undecided = @control.open? && !@control.ready
      return if machine_undecided

      message = @viewer.stop_failed_start
      return if message.nil?

      machine_failed_first = !@control.ready
      return if machine_failed_first

      if @end_cause
        @unshown_viewer_failure = message
      else
        end_run(:other, message)
      end
    end

    # A machine that exits without its "end" report leaves QEMU to find
    # end of file at its next frame; the FEBI then answers from its
    # disconnected image and the guest runs on until it is halted.
    # Whether "end" came is known only once the channel has been read to
    # its end. A machine the launcher killed draws no notice: the
    # launcher is ending QEMU itself.
    def notice_machine_lost
      return if @machine_lost_noticed || @machine.running? || @machine_kill
      return if @control.nil? || @control.open?
      return unless @control.final.nil? && @qemu.running?

      @machine_lost_noticed = true
      say "the machine exited (#{Result.status_text(@machine.status)}) " \
          "without ending the run; the FEBI is disconnected: halt the guest"
    end

    def restore_terminal
      @qemu_owns_terminal = false
      $stdin.console_mode = @console_mode if @console_mode
    end

    # The first ending signal ends the run; a second escalates.
    def act_on_signals
      @signals.take.each do |name|
        unless Signals::ENDING.include?(name)
          say "SIG#{name} ignored: this run takes no paired snapshot"
          next
        end
        @ending_signals += 1
        if @ending_signals == 1
          end_run(:other, "interrupted by SIG#{name}")
        else
          escalate
        end
      end
    end

    # Act on the whole reports one read brings. The channel closes itself
    # before it raises, so nothing the machine wrote after a bad line is
    # read. A version line from another build fails the launch: the
    # closed channel is "end" to every version. A malformed report, or
    # one out of its place, is a cm2-emu bug: the machine, which reads the
    # closed channel as "end" and serves on until QEMU exits, gets SIGKILL
    # before QEMU gets SIGTERM, so QEMU's exit cannot end it first.
    def read_reports
      return unless @control

      @control.each_report { |report| act_on_report(report) }
    rescue Control::WrongVersion => e
      end_run(:other, e.message)
    rescue Control::Malformed => e
      kill_machine(:report)
      end_run(:channel_broken, e.message)
    end

    def act_on_report(report)
      return if report == :channel_end

      case report.word
      when "ready" then check_ready(report.fields)
      when "ended" then report_ended(report.fields)
      end
    end

    # The machine must run the configuration cm2-emu config described,
    # from which the window and the quantum came.
    def check_ready(fields)
      if fields[:config] != @machine_info.config_sha256
        end_run(:other,
                "the machine reports configuration #{fields[:config]}, " \
                "but cm2-emu config printed #{@machine_info.config_sha256}")
      elsif fields[:time_ns]
        end_run(:other, "the machine reports a restored time, but this " \
                        "run restores nothing")
      end
    end

    # Rule 3, once per pass: the session's mark follows the last time the
    # machine has reported, which the control channel keeps as it admits
    # each time report. The channel admits only times above the last, so
    # a pass that read several time reports rewrites the file once, for
    # the last of them, whose mark is not below any earlier one's; the
    # reports of the pass's one read take no other slow step, so none
    # waits longer for its mark than for that one rewrite. The time is
    # recorded as marked before the rewrite: a rewrite that raises an
    # unexpected exception is then not tried again at every pass, where
    # it would raise again and escalate. A rewrite that fails stops all
    # later ones itself (raise_running_mark). Step 12 calls this once
    # more, so a time admitted in a pass that an exception cut short is
    # marked before the clock's end is recorded.
    def follow_reported_time
      time_ns = @control&.last_time_ns
      return if time_ns.nil? || time_ns == @marked_time_ns

      @marked_time_ns = time_ns
      raise_running_mark(time_ns)
    end

    # The session's mark one allowance ahead of time_ns. A rewrite that
    # fails ends the run, and no later report changes the file. A
    # rewrite before step 10 is overwritten by step 10's, which in turn
    # is undone when no guest runs. A batch run's disk owner writes
    # nothing.
    def raise_running_mark(time_ns)
      return if @session_rewrite_failed

      @disk_owner.rewrite_clock(Clock.running_mark(@clock_base, time_ns))
    rescue Session::WriteFailed => e
      @session_rewrite_failed = true
      end_run(:other, e.message)
    end

    # The guest must be halted after any end but exit, where QEMU has
    # gone, interrupted, where QEMU is being ended, and not-begun, where
    # no guest ran and step 12 reports the launch failure.
    def report_ended(fields)
      @control_store = checked_store(fields[:store])
      return if %w[exit interrupted not-begun].include?(fields[:reason])

      text = fields[:text] ? ": #{Cm2fe.shown(fields[:text])}" : ""
      say "the machine has ended the exchange (#{fields[:reason]}#{text}); " \
          "the FEBI is disconnected: halt the guest"
    end

    # STORE gives one digest per sequencer of the configuration the
    # machine runs, which the channel's grammar cannot know. A list of
    # another length is a cm2-emu bug and is refused as a malformed
    # report is (read_reports), so the result file never records it.
    def checked_store(store)
      sequencers = Integer(@machine_info.keys.to_h.fetch("sequencers"), 10)
      if store && store.size != sequencers
        raise Control::Malformed,
              "the machine reports #{store.size} control-store digests " \
              "for #{sequencers} sequencers"
      end

      store
    end

    # ---- Step 12 ----------------------------------------------------------

    # Whether the run ran no guest: QEMU was never spawned, or the machine
    # reports that the stream never began, which QEMU's exit before its
    # HELLO was accepted gives, before its VM ran. The result's end and
    # the session's fate both follow from it.
    def no_guest_ran?
      !@qemu.spawned? || @control&.ended&.fetch(:reason) == "not-begun"
    end

    # The run's end, on every way out. Each part runs whatever the parts
    # before it did, through finish_part, the one place that catches a
    # part's failure: a part that fails is reported and makes the exit
    # status 1. A run that ran no guest leaves the session as step 3
    # found it; any other raises its mark to the last time reported, if
    # a pass cut short left it behind, and records its clock's end. A
    # run directory the launcher created is removed only when the exit
    # status is 0 so far. The disk owner is released last: a session's
    # lock is closed after everything else. Steps 1 and 2 make no disk
    # owner, so a run that failed in them has none to undo or release.
    def finish
      finish_part { remove_temporary_run_files }
      finish_part { print_warnings }
      finish_part { report_viewer_end }
      values = finish_part { result_values }
      if values
        finish_part { report_launch_failure(values) }
        finish_part { write_result(values) }
      end
      if no_guest_ran?
        finish_part { @disk_owner&.undo }
      else
        finish_part { follow_reported_time }
        finish_part { record_clock_end }
      end
      @run_succeeded = finish_part { run_succeeded?(values) }
      finish_part { remove_run_directory } if exit_status_so_far.zero?
      finish_part { @disk_owner&.release }
      exit_status_so_far
    end

    # Run one part of step 12, and return its value, or nil when it
    # raised. A part raises when it fails; this is the only place that
    # catches it, reports it as a launcher error and marks step 12 as
    # failed.
    def finish_part
      yield
    rescue StandardError => e
      @finish_failed = true
      say "launcher error in the run's end: #{e.class}: " \
          "#{Cm2fe.escaped(e.message)}"
      nil
    end

    # Whether the run ended cleanly by section 5.5's rule: its result
    # values say end exit, with QEMU and the machine both exiting 0; no
    # report broke the control channel's rules; and no unexpected
    # exception, a launcher bug, came at all, not even one after the
    # machine reported "ended exit".
    def run_succeeded?(values)
      return false if values.nil? || @unexpected_exceptions.positive?

      Result.exit_status(
        values, channel_broken: @end_cause&.kind == :channel_broken
      ).zero?
    end

    # 0 when the run succeeded and every part of step 12 run so far
    # succeeded; 1 otherwise. A later part that fails turns 0 into 1.
    def exit_status_so_far
      @run_succeeded && !@finish_failed ? 0 : 1
    end

    # The viewer's end, once every child has been reaped: a failed start
    # that came while the run was already ending, a viewer lost during
    # the run, or one the end wait had to signal.
    def report_viewer_end
      line = @unshown_viewer_failure || @viewer&.closing_line
      say line if line
    end

    def print_warnings
      @control&.warnings&.each do |text|
        say "warning: #{text ? Cm2fe.escaped(text) : 'none'}"
      end
    end

    # A launch that failed once QEMU had been spawned (a QEMU that exited
    # before HELLO, or whose HELLO the machine refused) is explained by
    # QEMU's standard error and the machine's account of the refusal.
    def report_launch_failure(values)
      return unless values.end_reason == "launch-failed" && @qemu.spawned?
      return if @request.interactive

      reason = @control&.ended&.fetch(:text)
      say "the launch failed: #{Cm2fe.shown(reason)}" if reason && !@end_cause
      tail = Files.tail_lines(File.join(@run_dir, "qemu.err"))
      say "qemu.err ends: #{tail.join(' / ')}" unless tail.empty?
    end

    def remove_temporary_run_files
      return unless @run_dir

      TEMPORARY_RUN_FILES.each do |name|
        File.unlink(File.join(@run_dir, name))
      rescue Errno::ENOENT
        nil
      end
    end

    def result_values
      ended = @control&.ended
      final = @control&.final
      end_reason = Result.end_reason(
        no_guest_ran: no_guest_ran?, ended_reason: ended&.fetch(:reason),
        machine_kill: @machine_kill
      )
      message = @end_cause&.message || ended&.fetch(:text) ||
                found_end_message(end_reason)
      Result::Values.new(
        end_reason: end_reason, stop_code: ended&.fetch(:code),
        message: message, final_ns: final&.fetch(:final_ns),
        clock_end: clock_end,
        qemu_status: @qemu.status, machine_status: @machine.status,
        control_store: @control_store, recording: @recording,
        panel: @viewer ? @viewer.outcome : "none",
        network: @request.guest_network ? "user" : "none",
        identity: @identity,
        guest_config: @image&.manifest&.guest_config_sha256,
        clock_base: @clock_base
      )
    end

    # How the session's clock ended; a batch run keeps no clock (rule 2).
    # A run that failed before step 3 made a disk owner writes no result.
    def clock_end
      return nil unless @disk_owner&.keeps_clock?

      clean_end? ? "clean" : "unclean"
    end

    # A BYE within its bounds, which rule 4 accepts.
    def clean_end?
      final = @control&.final
      return false unless final && final[:clock] == "clean"

      !Clock.clean_mark(@clock_base, final[:final_ns]).nil?
    end

    # The launcher's diagnostic for an end it found rather than made,
    # from the log of the program that failed: the machine's for a lost
    # machine and before QEMU's spawn, QEMU's for a launch that failed
    # after it.
    def found_end_message(end_reason)
      case end_reason
      when "machine-lost"
        text = "the machine ended without reporting its end"
        log = "machine.err"
      when "launch-failed"
        text = "the launch failed"
        log = @qemu.spawned? ? "qemu.err" : "machine.err"
      else
        return nil
      end
      tail = @run_dir ? Files.tail_lines(File.join(@run_dir, log)) : []
      tail.empty? ? text : "#{text}; #{log} ends: #{tail.last}"
    end

    # Raises Files::WriteFailed.
    def write_result(values)
      return unless @run_dir

      Result.write(@run_dir, values)
    end

    # Rule 4 after a clean end; rule 5 otherwise leaves the mark as last
    # written. Raises Session::WriteFailed when the rewrite fails, which
    # leaves the mark as rule 3 last wrote it, so the next run reads an
    # unclean end. A batch run keeps no clock (rule 2).
    def record_clock_end
      return unless @disk_owner.keeps_clock?

      final = @control&.final
      if final && final[:clock] == "clean" && !clean_end?
        say "the guest clock reached SunOS's limit of 2^31 - 1 s (January " \
            "2038); the clock ended uncleanly"
      end
      return unless clean_end?

      @disk_owner.rewrite_clock(Clock.clean_mark(@clock_base, final[:final_ns]),
                                state: "clean")
    end

    # A run directory the launcher created goes after a run that exits 0,
    # result file included, unless a viewer was lost or killed: the line
    # step 12 printed for it points the user at panel.log. The caller's
    # (-w) stays.
    def remove_run_directory
      return unless @created_run_dir
      return if @viewer && %w[lost killed].include?(@viewer.outcome)

      FileUtils.rm_r(@run_dir)
    end

    # One line on standard error. While QEMU owns the terminal it is in
    # raw mode, so a line ends in a carriage return as well. A write that
    # fails, as to a closed pipe, stops the printing and nothing else:
    # the run goes on, and the result file says how it ended.
    def say(message)
      return if @stderr_lost

      @err.write("cm2: #{message}#{@qemu_owns_terminal ? "\r\n" : "\n"}")
    rescue SystemCallError, IOError
      @stderr_lost = true
    end
  end
end
