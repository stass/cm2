# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-emu, the emulator's program, as the launcher finds and asks it.
#
# The launcher reads the machine's settings only as "cm2-emu config"
# prints them, so cm2-emu's parser is their one reader. The output is
# untrusted input, read as strictly as a report: known lines, in order,
# each by its own rule.
#
#   cm2-config 2
#   config-sha256 HASH            64 lowercase hex digits
#   key NAME VALUE                one per key, the canonical text
#   felink-window BASE SIZE AMMASK  decimal, decimal, 0x and 16 hex digits
#   quantum-ns QUANTUM            decimal nanoseconds
#
# No line gives the front end's instruction time: that is the front-end
# machine's, which the launcher's table of machines holds (vector.rb).

require_relative "child"
require_relative "shown"
require_relative "tree"

module Cm2fe
  module Emu
    PROGRAM_NAME = "cm2-emu"
    VERSION_LINE = "cm2-config 2"
    OUTPUT_MAX = 65_536
    U32_MAX = (1 << 32) - 1
    U63_MAX = (1 << 63) - 1

    # The rules of the output's fields.
    SHA256 = /\A[0-9a-f]{64}\z/
    KEY_NAME = /\A[a-z0-9-]+\z/
    KEY_VALUE = /\A[!-"$-~]+\z/
    WINDOW_BASE = /\A(?:0|[1-9][0-9]{0,9})\z/
    WINDOW_SIZE = /\A[1-9][0-9]{0,9}\z/
    AM_MASK = /\A0x[0-9a-f]{16}\z/
    QUANTUM_NS = /\A[1-9][0-9]{0,18}\z/

    # cm2-emu cannot be found, refuses the settings, or prints output the
    # launcher cannot read. The message says which.
    class Refused < StandardError
    end

    # What the machine's configuration tells the front end. keys holds
    # [name, value] pairs in the canonical text's order.
    MachineInfo = Struct.new(:config_sha256, :keys, :window_base,
                             :window_size, :am_mask, :quantum_ns,
                             keyword_init: true)

    # The cm2-emu to run: the program CM2_EMU names; else the first
    # cm2-emu on PATH; else the program beside names, the one beside the
    # tools (design-frontend.md section 7.7). It is resolved to an absolute
    # path without symbolic links. PATH's empty and relative entries are
    # skipped, so the current directory is never searched.
    def self.locate(env, beside: Tree.emu_path)
      named = env["CM2_EMU"]
      candidate = named && !named.empty? ? named : search_path(env, beside)
      path = File.realpath(candidate)
      unless File.file?(path) && File.executable?(path)
        raise Refused, "#{Cm2fe.shown_path(path)} is not an executable file"
      end

      path
    rescue SystemCallError => e
      raise Refused, "#{PROGRAM_NAME} #{Cm2fe.shown_path(candidate)}: " \
                     "#{Cm2fe.error_text(e)}"
    end

    def self.search_path(env, beside)
      directories = env.fetch("PATH", "").split(":").select do |dir|
        dir.start_with?("/")
      end
      candidates = directories.map { |dir| File.join(dir, PROGRAM_NAME) }
      found = (candidates + [beside]).find do |path|
        File.file?(path) && File.executable?(path)
      end
      unless found
        raise Refused, "no #{PROGRAM_NAME} on PATH or at " \
                       "#{Cm2fe.shown_path(beside)}, and CM2_EMU is not set"
      end

      found
    end

    # Run "cm2-emu config" with flags, the machine's "-s KEY=VALUE"
    # settings, and parse what it prints. A refusal carries the machine's
    # diagnostic. Raises Refused, or Interrupted at a signal.
    def self.config(path, flags, signals:)
      args = ["config"] + flags.flat_map { |flag| ["-s", flag] }
      result = begin
        Child.run_short(path, args, signals: signals, output_max: OUTPUT_MAX)
      rescue SystemCallError => e
        raise Refused, "cannot run #{Cm2fe.shown_path(path)}: " \
                       "#{Cm2fe.error_text(e)}"
      end
      unless result.status.success?
        diagnostic = result.stderr.split("\n").last(5).map do |line|
          Cm2fe.shown(line)
        end
        raise Refused, "the machine refused its settings: " \
                       "#{diagnostic.join('; ')}"
      end
      if result.stdout.bytesize >= OUTPUT_MAX
        raise Refused, "cm2-emu config printed #{OUTPUT_MAX} bytes or more"
      end

      parse_config(result.stdout)
    end

    # The output of "cm2-emu config" as a MachineInfo, or Refused naming
    # the line and the rule.
    def self.parse_config(text)
      lines = config_lines(text)
      unless lines.first == VERSION_LINE
        raise Refused, "cm2-emu config is from another build: its first " \
                       "line is #{Cm2fe.shown(lines.first.to_s)}, not " \
                       "#{VERSION_LINE.inspect}"
      end

      reader = LineReader.new(lines.drop(1))
      config_sha256 = reader.take("config-sha256", SHA256).first
      keys = []
      while reader.next_word == "key"
        keys << reader.take("key", KEY_NAME, KEY_VALUE)
      end
      raise Refused, "cm2-emu config printed no key line" if keys.empty?

      base, size, mask = reader.take("felink-window", WINDOW_BASE,
                                     WINDOW_SIZE, AM_MASK)
      quantum = reader.take("quantum-ns", QUANTUM_NS).first
      reader.finish

      info = MachineInfo.new(config_sha256: config_sha256, keys: keys,
                             window_base: Integer(base, 10),
                             window_size: Integer(size, 10),
                             am_mask: Integer(mask.delete_prefix("0x"), 16),
                             quantum_ns: Integer(quantum, 10))
      check_ranges(info)
      info
    end

    def self.config_lines(text)
      text = text.b
      raise Refused, "cm2-emu config printed nothing" if text.empty?
      unless text.end_with?("\n")
        raise Refused, "cm2-emu config's output does not end with a line feed"
      end

      lines = text.split("\n", -1)
      lines.pop
      bad = lines.find_index { |line| !line.match?(/\A[ -~]*\z/) }
      if bad
        raise Refused, "cm2-emu config's line #{bad + 1} holds a byte " \
                       "outside printable ASCII"
      end

      lines
    end
    private_class_method :config_lines

    def self.check_ranges(info)
      if info.window_base + info.window_size - 1 > U32_MAX
        raise Refused, "cm2-emu config's felink window passes the 32-bit " \
                       "address space"
      end
      if info.am_mask.zero?
        raise Refused, "cm2-emu config's address-modifier mask is empty"
      end
      return unless info.quantum_ns > U63_MAX

      raise Refused, "cm2-emu config's quantum is above 2^63 - 1"
    end
    private_class_method :check_ranges

    # Reads the lines after the version line, each "WORD FIELD ..." with
    # one space between words, in the order the caller takes them.
    class LineReader
      def initialize(lines)
        @lines = lines
        @position = 0
      end

      def next_word
        @lines[@position]&.split(/ /, 2)&.first
      end

      # The fields of the next line, which must be word followed by one
      # field matching each pattern.
      def take(word, *patterns)
        line = @lines[@position]
        line_number = @position + 2
        if line.nil?
          raise Refused, "cm2-emu config's output ends before its #{word} line"
        end

        found, *fields = line.split(/ /, -1)
        valid = found == word && fields.size == patterns.size &&
                fields.zip(patterns).all? do |field, pattern|
                  field.match?(pattern)
                end
        unless valid
          raise Refused, "cm2-emu config's line #{line_number} is not a " \
                         "valid #{word} line: #{Cm2fe.shown(line)}"
        end
        @position += 1
        fields
      end

      def finish
        return if @position == @lines.size

        raise Refused, "cm2-emu config's line #{@position + 2} is " \
                       "unexpected: #{Cm2fe.shown(@lines[@position])}"
      end
    end
  end
end
