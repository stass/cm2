# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The result file: how a run ended, written as "result" in the run
# directory for the caller (cm2-guest, the image builder, a person).
#
# It is ASCII text with LF line endings: the line "cm2-result 3", then
# one line per key of KEYS, in that order, each a key, one space and a
# value. A value the run lacks is "none". The free-text values, message
# and recording, write the backslash and every byte outside printable
# ASCII as \xNN, and a text that is the word "none" as "\x6eone", so it
# never reads as an absent value; a message is cut at MESSAGE_MAX
# characters before escaping. The file is written once, whole, under a
# temporary name and then linked to its own (Files.publish), so a reader
# never sees part of it.

require_relative "files"
require_relative "shown"

module Cm2fe
  module Result
    FILE_NAME = "result"
    VERSION_LINE = "cm2-result 3"
    MESSAGE_MAX = 200

    KEYS = %w[end stop-code message final-ns clock-end qemu-status
              machine-status control-store recording panel network identity
              guest-config clock-base].freeze

    # One run's result. Every field may be nil for "none" but end_reason.
    # qemu_status and machine_status are Process::Status values;
    # clock_end is "clean", "unclean" or nil for a run that keeps no
    # clock; control_store is the list of "ended"'s STORE digests, one
    # per sequencer in sequencer order, which the file joins by commas;
    # network is "user" for a run with the guest network and "none"
    # otherwise.
    Values = Struct.new(:end_reason, :stop_code, :message, :final_ns,
                        :clock_end, :qemu_status, :machine_status,
                        :control_store, :recording, :panel, :network,
                        :identity, :guest_config, :clock_base,
                        keyword_init: true)

    # The value of "end" from the launcher's facts: whether the run ran
    # no guest (QEMU never spawned, or the machine's "ended not-begun"),
    # the reason the machine's "ended" gave (nil without one), and why a
    # SIGKILL from the launcher reached the machine (nil, :report or
    # :escalation). The first rule that applies:
    #
    # - no guest ran: launch-failed;
    # - the machine reported "ended": its reason;
    # - the launcher killed it at a second signal or a second unexpected
    #   exception: interrupted;
    # - otherwise it ended without "ended", on its own or killed for a
    #   malformed report or one out of its place: machine-lost.
    def self.end_reason(no_guest_ran:, ended_reason:, machine_kill:)
      return "launch-failed" if no_guest_ran
      return ended_reason if ended_reason
      return "interrupted" if machine_kill == :escalation

      "machine-lost"
    end

    # The launcher's exit status: 0 only for a run that ended "exit" with
    # both programs exiting 0, and in which no report broke the control
    # channel's rules, since a machine that broke them ended no run
    # cleanly, whatever it said before.
    def self.exit_status(values, channel_broken:)
      clean = values.end_reason == "exit" &&
              status_text(values.qemu_status) == "exit 0" &&
              status_text(values.machine_status) == "exit 0" &&
              !channel_broken
      clean ? 0 : 1
    end

    # values as the file's text.
    def self.text(values)
      fields = {
        "end" => values.end_reason,
        "stop-code" => values.stop_code&.to_s,
        "message" => values.message &&
                     escape_text(cut_message(values.message)),
        "final-ns" => values.final_ns&.to_s,
        "clock-end" => values.clock_end,
        "qemu-status" => status_text(values.qemu_status),
        "machine-status" => status_text(values.machine_status),
        "control-store" => values.control_store&.join(","),
        "recording" => values.recording && escape_text(values.recording),
        "panel" => values.panel,
        "network" => values.network,
        "identity" => values.identity,
        "guest-config" => values.guest_config,
        "clock-base" => values.clock_base&.to_s
      }
      lines = KEYS.map { |key| "#{key} #{fields.fetch(key) || 'none'}\n" }
      "#{VERSION_LINE}\n#{lines.join}"
    end

    # Write values as run_dir's result file, which must not exist.
    # Raises Files::WriteFailed.
    def self.write(run_dir, values)
      Files.publish(run_dir, FILE_NAME, text(values), replace: false)
    end

    # "exit N", "signal N", or "none" for a program that never ran.
    def self.status_text(status)
      return "none" if status.nil?
      return "exit #{status.exitstatus}" if status.exited?

      "signal #{status.termsig}"
    end

    def self.cut_message(text)
      text.b.byteslice(0, MESSAGE_MAX)
    end
    private_class_method :cut_message

    # The reversible escape of free text, which the control channel's
    # reader undoes.
    def self.escape_text(text)
      text.b == "none" ? "\\x6eone" : Cm2fe.escaped(text)
    end
  end
end
