# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Runs tools/frontend/cm2-launcher for the launcher's tests, with the fake
# cm2-qemu installation's firmware added to the table of known firmware,
# and with the failures a test asks for through the environment:
#
#   CM2_TEST_FIRMWARE_HAS_NODE=1     the fake firmware has the VME node
#   CM2_TEST_SESSION_RENAMES_OK=N    every rename onto a session file after
#                                    the first N fails with ENOSPC
#   CM2_TEST_RAISE_IN=METHOD         Cm2fe::Run#METHOD raises RuntimeError
#   CM2_TEST_IMPORT_RAISE_IN=METHOD  Cm2fe::SessionImport#METHOD raises
#                                    Errno::EIO, as a failing disk's call
#                                    would
#   CM2_TEST_RAISE_AFTER_QEMU=METHOD the same, only once QEMU has been
#                                    spawned, at most CM2_TEST_RAISE_COUNT
#                                    times (default 1)
#   CM2_TEST_KILL_LOG=PATH           every signal the launcher sends is
#                                    appended to PATH as "SIGNAL PID"
#   CM2_TEST_DIRECTORY_FLUSH_FAILS=K the Kth flush of a directory fails
#                                    with EIO, as a failing disk's would
#   CM2_TEST_RESULT_LINK_FAILS=1     linking the result file to its name
#                                    fails with ENOSPC
#   CM2_TEST_FLUSH_LOG=PATH          the path of every file and directory
#                                    given a durable flush is appended to
#                                    PATH, one per line
#   CM2_TEST_PANEL_VIEWER=PATH       -P runs the script PATH, a stand-in
#                                    viewer, in place of cm2-panel
#   CM2_TEST_PANEL_LIMITS=R,E,T      the viewer's report, exit and term
#                                    limits, in seconds
#   CM2_TEST_CREATE_FAILS=NAME       creating a file named NAME through
#                                    the creation funnel fails with
#                                    EACCES
#   CM2_TEST_REAP_LOG=PATH           the process ID of every child the
#                                    launcher reaps is appended to PATH,
#                                    one per line, in the order reaped
#
#     ruby launcher-under-test.rb ARGUMENTS-OF-CM2 ...

require_relative "support"
require_relative "launcher-support"
require "cm2fe/import"
require "cm2fe/panel"
require "cm2fe/run"
require "cm2fe/vector"

if (stand_in_viewer = ENV.fetch("CM2_TEST_PANEL_VIEWER", nil))
  Cm2fe::Panel.singleton_class.prepend(Module.new do
    define_method(:locate) do |*arguments|
      programs = super(*arguments)
      programs.viewer = stand_in_viewer
      programs
    end
  end)
end

if (reap_log = ENV.fetch("CM2_TEST_REAP_LOG", nil))
  Process.singleton_class.prepend(Module.new do
    define_method(:waitpid2) do |*arguments|
      reaped = super(*arguments)
      File.write(reap_log, "#{reaped[0]}\n", mode: "a") if reaped
      reaped
    end
  end)
end

if (failing_create = ENV.fetch("CM2_TEST_CREATE_FAILS", nil))
  Cm2fe::Files.singleton_class.prepend(Module.new do
    define_method(:create_exclusive) do |path, **options, &block|
      raise Errno::EACCES, path if File.basename(path) == failing_create

      super(path, **options, &block)
    end
  end)
end

if (panel_limits = ENV.fetch("CM2_TEST_PANEL_LIMITS", nil))
  report_s, exit_s, term_s = panel_limits.split(",").map { |text| Float(text) }
  Cm2fe::Panel.send(:remove_const, :LIMITS)
  Cm2fe::Panel.const_set(:LIMITS, Cm2fe::Panel::Limits.new(
    report_s: report_s, exit_s: exit_s, term_s: term_s
  ).freeze)
end

known = Cm2fe::Vector::KNOWN_FIRMWARE.merge(
  FAKE_FIRMWARE_SHA256 => Cm2fe::Vector::Firmware.new(
    name: "fake firmware", release: "tests", size: FAKE_FIRMWARE.bytesize,
    lacks_vme_node: ENV["CM2_TEST_FIRMWARE_HAS_NODE"] != "1"
  )
).freeze
Cm2fe::Vector.send(:remove_const, :KNOWN_FIRMWARE)
Cm2fe::Vector.const_set(:KNOWN_FIRMWARE, known)

if (renames_ok = ENV.fetch("CM2_TEST_SESSION_RENAMES_OK", nil))
  # A stand-in for rename(2) that fails once a session file has been
  # replaced N times, as a full file system would make it.
  module FailingSessionRename
    @remaining = nil

    class << self
      attr_accessor :remaining
    end

    def rename(source, target)
      if File.basename(target) == "session"
        FailingSessionRename.remaining -= 1
        raise Errno::ENOSPC, target if FailingSessionRename.remaining.negative?
      end
      super
    end
  end
  FailingSessionRename.remaining = Integer(renames_ok, 10)
  File.singleton_class.prepend(FailingSessionRename)
end

if (always_raising = ENV.fetch("CM2_TEST_RAISE_IN", nil))
  Cm2fe::Run.prepend(Module.new do
    define_method(always_raising) do |*|
      raise "injected failure in #{always_raising}"
    end
  end)
end

if (import_raising = ENV.fetch("CM2_TEST_IMPORT_RAISE_IN", nil))
  Cm2fe::SessionImport.prepend(Module.new do
    define_method(import_raising) do |*|
      raise Errno::EIO, "injected failure in #{import_raising}"
    end
  end)
end

if (raising_after_qemu = ENV.fetch("CM2_TEST_RAISE_AFTER_QEMU", nil))
  raises_left = Integer(ENV.fetch("CM2_TEST_RAISE_COUNT", "1"), 10)
  Cm2fe::Run.prepend(Module.new do
    define_method(raising_after_qemu) do |*arguments, **keywords, &block|
      if @qemu.spawned? && raises_left.positive?
        raises_left -= 1
        raise "injected failure in #{raising_after_qemu}"
      end
      super(*arguments, **keywords, &block)
    end
  end)
end

if (failing_flush = ENV.fetch("CM2_TEST_DIRECTORY_FLUSH_FAILS", nil))
  flushes_left = Integer(failing_flush, 10)
  Cm2fe::Files.singleton_class.prepend(Module.new do
    define_method(:flush_directory) do |path|
      flushes_left -= 1
      raise Errno::EIO, path if flushes_left.zero?

      super(path)
    end
  end)
end

if ENV["CM2_TEST_RESULT_LINK_FAILS"] == "1"
  File.singleton_class.prepend(Module.new do
    define_method(:link) do |source, target|
      raise Errno::ENOSPC, target if File.basename(target) == "result"

      super(source, target)
    end
  end)
end

if (flush_log = ENV.fetch("CM2_TEST_FLUSH_LOG", nil))
  Cm2fe::Host.singleton_class.prepend(Module.new do
    define_method(:flush_durable) do |io, **options|
      File.write(flush_log, "#{io.path}\n", mode: "a")
      super(io, **options)
    end
  end)
end

if (kill_log = ENV.fetch("CM2_TEST_KILL_LOG", nil))
  Process.singleton_class.prepend(Module.new do
    define_method(:kill) do |signal, *pids|
      File.write(kill_log, pids.map { |pid| "#{signal} #{pid}\n" }.join,
                 mode: "a")
      super(signal, *pids)
    end
  end)
end

load File.join(TOOLS_DIR, "cm2-launcher")
