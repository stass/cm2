# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The launcher configuration: the one file that says what the machine and
# the front end are.
#
# Its syntax is the cm2 configuration's: ASCII, at most 64 KB, lines of at
# most 256 bytes, "#" starting a comment that runs to the end of its line,
# and every other non-blank line a key and one value separated by spaces
# or tabs. Reading happens in two layers, as in cm2-emu's C parser:
#
# - the syntax layer, read_entries, turns lines into (line, key, value)
#   entries before any key is known. Its five rules have names that both
#   readers share (file-size, line-length, byte, no-value, extra-token),
#   and the shared corpus tests/data/config-syntax/ runs through both, so
#   the two readers cannot drift apart;
# - the key layer, parse, gives each key its meaning. A key is one of:
#   * machine.KEY, one setting of the cm2 configuration. The launcher
#     checks only that KEY is a name and hands the setting to cm2-emu as
#     "-s KEY=VALUE", in the file's order; cm2-emu's own parser is the
#     one judge of the machine's settings.
#   * frontend.KEY, the front end's settings, which the launcher checks
#     itself, each by the rule in FRONTEND_RULES.
#   Every key appears exactly once and there are no defaults.
#
# The file is untrusted input: every failure is a Refused naming the line
# and the rule, never an exception from deeper code.

require_relative "files"
require_relative "vector"

module Cm2fe
  module Config
    FILE_MAX_BYTES = 65_536
    LINE_MAX_BYTES = 256

    # The syntax layer's rules, by the names both readers give them.
    SYNTAX_RULES = %w[file-size line-length byte no-value extra-token].freeze

    # One "key value" line: its 1-based line number and its two tokens.
    Entry = Struct.new(:line, :key, :value)

    # A rule of the syntax layer that the text breaks. line is 0 for a
    # rule of the whole file; rule is a member of SYNTAX_RULES.
    class Malformed < StandardError
      attr_reader :line, :rule

      def initialize(line, rule, detail)
        @line = line
        @rule = rule
        super(line.zero? ? detail : "line #{line}: #{detail}")
      end
    end

    # A launcher configuration the launcher refuses, at the syntax layer
    # or the key layer. The message names the line, when there is one,
    # and the rule.
    class Refused < StandardError
    end

    # One machine. line, which cm2-emu gets as the flag "-s KEY=VALUE".
    MachineSetting = Struct.new(:key, :value) do
      def flag
        "#{key}=#{value}"
      end
    end

    # A launcher configuration that passed the launcher's checks.
    # machine_settings keeps the file's order; machine is the entry of
    # Vector::MACHINES that frontend.machine names.
    Launcher = Struct.new(:machine_settings, :machine, :memory_mib, :hostname,
                          :time_report_s, keyword_init: true)

    DECIMAL = /\A(?:0|[1-9][0-9]{0,9})\z/

    # One label of a host name: RFC 952's characters, RFC 1123's length of
    # up to 63, lowercase only, a letter first and no hyphen last.
    HOSTNAME_LABEL = /\A[a-z](?:[a-z0-9-]{0,61}[a-z0-9])?\z/

    # Labels the host name may not be: nil and t, which cm-update-config's
    # reader takes as Lisp's constants rather than as a host's name
    # (manual 16.6); and host, localhost and loghost, the other names of
    # the guest's generated /etc/hosts, so that each name in that file has
    # one address.
    RESERVED_HOSTNAMES = %w[nil t host localhost loghost].freeze

    TIME_REPORT_RANGE_S = (60..43_200)

    # The rule of each frontend. key: the value it gives the launcher, or
    # a Refused message naming the rule. frontend.memory-mib depends on
    # the machine, so its membership in the machine's sizes is checked
    # once every key has been read.
    FRONTEND_RULES = {
      "frontend.machine" => lambda do |text|
        machine = Vector::MACHINES[text]
        return machine if machine

        raise Refused, "frontend.machine #{Cm2fe.shown(text)} is not one of " \
                       "the launcher's machines " \
                       "(#{Vector::MACHINES.keys.join(', ')})"
      end,
      "frontend.memory-mib" => lambda do |text|
        return Integer(text, 10) if text.match?(DECIMAL)

        raise Refused, "frontend.memory-mib #{Cm2fe.shown(text)} is not a " \
                       "decimal number without sign or leading zeros"
      end,
      "frontend.hostname" => lambda do |text|
        refusal = hostname_refusal(text)
        return text if refusal.nil?

        raise Refused, "frontend.hostname #{refusal}"
      end,
      "frontend.time-report-s" => lambda do |text|
        seconds = Integer(text, 10) if text.match?(DECIMAL)
        return seconds if seconds && TIME_REPORT_RANGE_S.cover?(seconds)

        raise Refused, "frontend.time-report-s #{Cm2fe.shown(text)} is not a " \
                       "number of seconds from #{TIME_REPORT_RANGE_S.min} to " \
                       "#{TIME_REPORT_RANGE_S.max}"
      end
    }.freeze

    # Why name, a String, cannot be the guest's host name, as text that
    # follows the name's key, or nil when it can. Both the launcher
    # configuration and the guest configuration generator ask this one
    # rule. Every byte counts: a name in another encoding is compared as
    # its bytes.
    def self.hostname_refusal(name)
      bytes = name.b
      unless bytes.match?(HOSTNAME_LABEL)
        return "#{Cm2fe.shown(bytes)} is not 1 to 63 lowercase letters, " \
               "digits and hyphens, a letter first and no hyphen last"
      end
      return nil unless RESERVED_HOSTNAMES.include?(bytes)

      "#{Cm2fe.shown(bytes)} is a reserved name (one of " \
        "#{RESERVED_HOSTNAMES.join(', ')})"
    end

    MACHINE_PREFIX = "machine."
    MACHINE_KEY_NAME = /\A[a-z0-9-]+\z/

    # The syntax layer: text's entries in file order, or Malformed for
    # the first rule the text breaks. Each line is checked for its length,
    # then for its bytes (tab and printable ASCII only, comments
    # included), then cut at its first "#" and split into tokens. A final
    # line without a line feed is still a line.
    def self.read_entries(text)
      text = text.b
      if text.bytesize > FILE_MAX_BYTES
        raise Malformed.new(0, "file-size",
                            "#{text.bytesize} bytes, more than the " \
                            "#{FILE_MAX_BYTES}-byte limit")
      end

      lines = text.split("\n", -1)
      lines.pop if lines.last == ""
      entries = []
      lines.each.with_index(1) do |line, number|
        entry = read_line(line, number)
        entries << entry if entry
      end
      entries
    end

    # One line without its line feed: its entry, or nil for a blank or
    # comment-only line.
    def self.read_line(line, number)
      if line.bytesize > LINE_MAX_BYTES
        raise Malformed.new(number, "line-length",
                            "longer than #{LINE_MAX_BYTES} bytes")
      end

      line.each_byte.with_index(1) do |byte, column|
        next if byte == 0x09 || (0x20..0x7e).cover?(byte)

        raise Malformed.new(number, "byte",
                            format("column %d: byte 0x%02x is not printable " \
                                   "ASCII", column, byte))
      end

      tokens = line.split("#", 2).first.to_s.split(/[ \t]+/).reject(&:empty?)
      return nil if tokens.empty?
      if tokens.size == 1
        raise Malformed.new(number, "no-value", "key #{tokens[0]} has no value")
      end
      if tokens.size > 2
        raise Malformed.new(number, "extra-token",
                            "unexpected #{tokens[2]} after the value of " \
                            "#{tokens[0]}")
      end

      Entry.new(number, tokens[0], tokens[1])
    end
    private_class_method :read_line

    # The key layer over the syntax layer: text as a Launcher, or Refused
    # naming the line and the rule. Message texts hold no path; read adds
    # the file's.
    def self.parse(text)
      entries = read_entries(text)
      first_line_of = {}
      machine_settings = []
      frontend_values = {}
      frontend_lines = {}

      entries.each do |entry|
        if first_line_of.key?(entry.key)
          raise Refused, "line #{entry.line}: repeated key #{entry.key}, " \
                         "first given on line #{first_line_of[entry.key]}"
        end
        first_line_of[entry.key] = entry.line

        if entry.key.start_with?(MACHINE_PREFIX)
          machine_settings << machine_setting(entry)
        elsif FRONTEND_RULES.key?(entry.key)
          frontend_values[entry.key] = frontend_value(entry)
          frontend_lines[entry.key] = entry.line
        else
          raise Refused, "line #{entry.line}: unknown key #{entry.key}: " \
                         "neither a machine. key nor one of " \
                         "#{FRONTEND_RULES.keys.join(', ')}"
        end
      end

      missing = FRONTEND_RULES.keys - frontend_values.keys
      raise Refused, "missing key #{missing.first}" unless missing.empty?
      if machine_settings.empty?
        raise Refused, "no machine. key: the file names no machine settings"
      end

      machine = frontend_values["frontend.machine"]
      memory_mib = frontend_values["frontend.memory-mib"]
      unless machine.memory_mib.include?(memory_mib)
        line = frontend_lines["frontend.memory-mib"]
        raise Refused, "line #{line}: frontend.memory-mib #{memory_mib} is " \
                       "not a size measured on #{machine.name} " \
                       "(#{machine.memory_mib.join(', ')})"
      end

      Launcher.new(machine_settings: machine_settings, machine: machine,
                   memory_mib: memory_mib,
                   hostname: frontend_values["frontend.hostname"],
                   time_report_s: frontend_values["frontend.time-report-s"])
    rescue Malformed => e
      raise Refused, "#{e.message} (#{e.rule})"
    end

    def self.machine_setting(entry)
      name = entry.key.delete_prefix(MACHINE_PREFIX)
      unless name.match?(MACHINE_KEY_NAME)
        raise Refused, "line #{entry.line}: #{entry.key}: the machine key " \
                       "#{Cm2fe.shown(name)} is not a name of lowercase " \
                       "letters, digits and hyphens"
      end
      MachineSetting.new(name, entry.value)
    end
    private_class_method :machine_setting

    def self.frontend_value(entry)
      FRONTEND_RULES.fetch(entry.key).call(entry.value)
    rescue Refused => e
      raise Refused, "line #{entry.line}: #{e.message}"
    end
    private_class_method :frontend_value

    # Read and check the launcher configuration at path through the input
    # funnel. Raises Refused, its message led by the path.
    def self.read(path)
      text = Files.read_input(path, max_bytes: FILE_MAX_BYTES)
      parse(text)
    rescue Files::Refused => e
      raise Refused, e.message
    rescue Refused => e
      raise Refused, "#{Cm2fe.shown_path(path)}: #{e.message}"
    end
  end
end
