# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The viewer's end of the panel channel: the byte stream of messages that
# cm2-emu writes and nothing else reads. Every integer is little-endian
# and unsigned. A message is a 16-byte header and a payload:
#
#   header     magic "CM2P", version (2 bytes) 2, type (2) 1 HELLO,
#              2 FRAME, 3 STATE, 4 CATALOGUE, 5 STATS or 6 MICROCODE,
#              length (4) of the payload, sequence (4): 0 for HELLO, then
#              one more per message, modulo 2^32
#   HELLO      1,184 bytes, first and only once: the machine's identity,
#              its title, the symbol file's hash and the configuration's
#              canonical text
#   FRAME      32 + lights bytes: the cycle sampled, the cycles covered, the
#              modeled time, flags (bit 0: held; bit 1 + x: sequencer x
#              runs), frames dropped, and one duty per light, 0 to 255
#   STATE      72 bytes: running, stopped or ended, and a reason's name
#   CATALOGUE  8 + 72 x entries bytes, once, after HELLO: the statistics
#              the samples carry, each entry's name, title, unit, kind,
#              origin, group, scope and full scale
#   STATS      32 + 8 x values bytes: a statistics sample, its host and
#              modeled times, its cycle, the samples dropped and the
#              values in catalogue order
#   MICROCODE  3,480 bytes: a sequencer's glimpse, its modeled time, run
#              state, micro-address, flags, its store's identity, the
#              routine's name, the word there described, and its
#              macroinstructions
#
# The reader validates every field before it hands a message on. A
# violation in the header, HELLO, a FRAME or a STATE is a bug in cm2-emu:
# Reader#read raises Invalid, naming the message's number in the stream,
# the field and its value. The statistics never end the viewer: a
# CATALOGUE anywhere but directly after HELLO (so a second one among
# them), a STATS before the CATALOGUE, and a CATALOGUE, STATS or
# MICROCODE that breaks its rules are returned as Ignored, which the
# caller logs; a MICROCODE needs no STATS or CATALOGUE before it. The
# header's length is checked against PAYLOAD_MAX, and against its type
# where the type fixes it, before the payload is read, so no message
# makes the reader buffer more than MESSAGE_MAX bytes. End of file
# between messages after HELLO is the run's normal end (read returns
# nil); end of file before HELLO or inside a message, and a failed read,
# raise Ended.

require_relative "failure"

module Cm2panel
  module Channel
    MAGIC = "CM2P".b.freeze
    VERSION = 2
    TYPE_HELLO = 1
    TYPE_FRAME = 2
    TYPE_STATE = 3
    TYPE_CATALOGUE = 4
    TYPE_STATS = 5
    TYPE_MICROCODE = 6

    HEADER_BYTES = 16
    HELLO_BYTES = 1184
    FRAME_FIXED_BYTES = 32
    STATE_BYTES = 72
    CATALOGUE_FIXED_BYTES = 8
    CATALOGUE_ENTRY_BYTES = 72
    STATS_FIXED_BYTES = 32
    MICROCODE_BYTES = 3480
    LIGHTS_MAX = 4096
    PAYLOAD_MAX = FRAME_FIXED_BYTES + LIGHTS_MAX
    MESSAGE_MAX = HEADER_BYTES + PAYLOAD_MAX

    SEQUENCE_MODULUS = 1 << 32
    CYCLE_LIMIT = 1 << 63
    FRAME_CYCLES_LIMIT = 1 << 56
    FRAME_PERIOD_NS = 16_666_667
    FLAG_PACED = 1
    FLAG_SYMBOLS = 4
    FLAG_SYMBOLS_KNOWN = 8
    FLAG_HELD = 1
    RUNNING_SHIFT = 1

    # The machines cm2's configuration accepts, as processors and
    # sequencers (the partition rule of src/core/config.c). One light
    # stands for one chip of 16 processors.
    MACHINES = [[8192, 1], [16384, 1], [16384, 2], [32768, 2], [32768, 4],
                [65536, 4]].freeze
    PROCESSORS_PER_CHIP = 16

    # The clock and the memory sizes the configuration accepts (the clock
    # and memory-size rules of src/core/config.c): 7 MHz, and 64 Kbit,
    # 256 Kbit or 1 Mbit per processor.
    CLOCK_HZ = 7_000_000
    MEMORY_BITS = [65_536, 262_144, 1_048_576].freeze

    STATES = { 1 => "running", 2 => "stopped", 3 => "ended" }.freeze

    # A catalogue entry's coded fields as the words model.json gives them.
    UNITS = { 1 => "count", 2 => "cycles", 3 => "words", 4 => "bytes",
              5 => "state" }.freeze
    KINDS = { 1 => "total", 2 => "level" }.freeze
    ORIGINS = { 1 => "machine", 2 => "counted", 3 => "emulator" }.freeze
    GROUPS = { 1 => "sequencer", 2 => "activity", 3 => "emulator",
               4 => "evidence" }.freeze
    SCOPES = { 0 => "machine", 1 => "sequencer" }.freeze
    ENTRIES_MAX = 48

    # A run state, in MICROCODE, as cm2_seq_run_state_t numbers it.
    RUN_STATES = { 0 => "reset", 1 => "halted", 2 => "running",
                   3 => "held" }.freeze
    GLIMPSE_IDENTIFIED = 1
    GLIMPSE_KNOWN = 2
    GLIMPSE_OTHER_LAYOUT = 4
    GLIMPSE_NAMED = 8
    GLIMPSE_OTHER_BUILD = 16
    GLIMPSE_FLAGS = 31
    FEED_ENTRIES = 8
    FEED_ENTRY_BYTES = 136
    MICROCODE_FIXED_BYTES = 2392
    DISPATCH_CYCLES = (14..18).freeze
    # A symbol file's name: printable ASCII other than space and the
    # parentheses, 1 to 128 bytes.
    SYMBOL_NAME = /\A[\x21-\x27\x2a-\x7e]{1,128}\z/n

    # A message that breaks the format.
    class Invalid < Failure
    end

    # End of file before HELLO or inside a message, or a failed read.
    class Ended < Failure
    end

    # A statistics message the reader cannot use, and why, as one line.
    class Unusable < StandardError
    end

    # configuration is the canonical text's lines as [key, value] pairs;
    # symbols_sha256 is empty when no symbol file was given.
    Hello = Struct.new(:model, :chip, :processors, :sequencers,
                       :first_chip, :lights, :lights_per_section,
                       :clock_hz, :memory_bits, :frame_period_ns, :paced,
                       :configuration_sha256, :title, :configuration,
                       :symbols_given, :symbols_known, :symbols_sha256,
                       keyword_init: true)

    # duty is a binary string of one byte per light, in chip order;
    # running has bit x set while sequencer x runs.
    Frame = Struct.new(:sequence, :cycle, :cycles, :time_ns, :held,
                       :running, :dropped, :duty, keyword_init: true)

    # state is one of the names of STATES.
    State = Struct.new(:sequence, :state, :reason, keyword_init: true)

    # entries are hashes of model.json's statistics fields; values is the
    # count a STATS carries.
    Catalogue = Struct.new(:sequence, :entries, :values, keyword_init: true)

    # values are the sample's, in catalogue order.
    Stats = Struct.new(:sequence, :host_ns, :time_ns, :cycle, :dropped,
                       :values, keyword_init: true)

    # A glimpse: the event's fields, as microcode_event names them, and
    # its sequencer, kept apart for the server's table of the latest.
    Microcode = Struct.new(:sequence, :sequencer, :fields, keyword_init: true)

    # A message read whole and set aside: rule is why, and reason the
    # line for the log, which also names the message.
    Ignored = Struct.new(:sequence, :rule, :reason, keyword_init: true)

    def self.next_sequence(sequence)
      (sequence + 1) % SEQUENCE_MODULUS
    end

    # Reads messages from one channel, in order. Not shared between
    # threads.
    class Reader
      # The catalogue taken, nil before it.
      attr_reader :catalogue

      # expected_sequence is the sequence number the first message must
      # carry: 0 on a channel, where HELLO comes first. A test of the wrap
      # from 2^32 - 1 to 0 starts it near the end instead of writing 2^32
      # messages.
      def initialize(io, expected_sequence: 0)
        @io = io
        @hello = nil
        @catalogue = nil
        @catalogue_due = false
        @expected_sequence = expected_sequence
      end

      # The next message, validated: a Hello first, then Frames, States,
      # a Catalogue, Stats, Microcode and Ignored; nil at end of file
      # between messages after HELLO.
      def read
        header = read_bytes(HEADER_BYTES)
        if header.nil?
          raise Ended, "channel ended before HELLO" if @hello.nil?

          return nil
        end
        raise Ended, "channel ended inside a message" if
          header.bytesize < HEADER_BYTES

        type, length, sequence = check_header(header)
        payload = read_bytes(length)
        raise Ended, "channel ended inside a message" if
          payload.nil? || payload.bytesize < length

        message = decode(type, sequence, payload)
        # The CATALOGUE comes directly after HELLO or not at all.
        @catalogue_due = type == TYPE_HELLO
        @expected_sequence = Channel.next_sequence(sequence)
        message
      end

      private

      # Read count bytes, fewer at end of file, nil at end of file before
      # the first. A failed read, such as a reset by cm2-emu's end, ends
      # the channel like end of file inside a message.
      def read_bytes(count)
        @io.read(count)
      rescue IOError, SystemCallError => e
        raise Ended, "cannot read the channel: #{e.message}"
      end

      # Check every header field and the place of the message's type;
      # return the type, the payload's length and the sequence number.
      def check_header(header)
        magic, version, type, length, sequence = header.unpack("a4 v v V V")
        refuse("magic", magic.dump, "not \"CM2P\"") unless magic == MAGIC
        refuse("version", version, "not #{VERSION}") unless version == VERSION
        unless (TYPE_HELLO..TYPE_MICROCODE).cover?(type)
          refuse("type", type, "not 1 to 6")
        end
        if @hello.nil? && type != TYPE_HELLO
          refuse("type", type, "the first message must be HELLO")
        end
        refuse("type", type, "a second HELLO") if @hello && type == TYPE_HELLO

        refuse("length", length, "above #{PAYLOAD_MAX}") if length > PAYLOAD_MAX
        expected_length = fixed_length(type)
        unless expected_length.nil? || length == expected_length
          refuse("length", length, "not #{expected_length} for type #{type}")
        end
        unless sequence == @expected_sequence
          refuse("sequence", sequence, "not #{@expected_sequence}")
        end
        [type, length, sequence]
      end

      # The length a fatal type requires; nil for the statistics, whose
      # lengths their decoders check.
      def fixed_length(type)
        case type
        when TYPE_HELLO then HELLO_BYTES
        when TYPE_FRAME then FRAME_FIXED_BYTES + @hello.lights
        when TYPE_STATE then STATE_BYTES
        end
      end

      def decode(type, sequence, payload)
        case type
        when TYPE_HELLO then @hello = decode_hello(payload)
        when TYPE_FRAME then decode_frame(sequence, payload)
        when TYPE_STATE then decode_state(sequence, payload)
        else decode_statistics(type, sequence, payload)
        end
      end

      # A CATALOGUE, a STATS or a MICROCODE, or Ignored with the reason.
      def decode_statistics(type, sequence, payload)
        case type
        when TYPE_CATALOGUE
          raise Unusable, "a CATALOGUE not directly after HELLO" unless
            @catalogue_due

          @catalogue = decode_catalogue(sequence, payload)
        when TYPE_STATS
          raise Unusable, "a STATS before the CATALOGUE" if @catalogue.nil?

          decode_stats(sequence, payload)
        else
          decode_microcode(sequence, payload)
        end
      rescue Unusable => e
        Ignored.new(sequence: sequence, rule: e.message,
                    reason: "channel message #{sequence}: #{e.message}; " \
                            "ignored")
      end

      def decode_hello(payload)
        model = name_field(payload.byteslice(0, 16), "model", 1)
        chip = name_field(payload.byteslice(16, 16), "chip", 1)
        processors, sequencers, first_chip, lights, lights_per_section,
          clock_hz, memory_bits, frame_period_ns, flags =
          payload.unpack("@32 V9")
        configuration_sha256 = payload.byteslice(68, 32).unpack1("H*")
        title = title_field(payload.byteslice(104, 16))
        symbols_sha256 = payload.byteslice(120, 32)
        configuration = configuration_field(payload.byteslice(152, 1024))

        unless MACHINES.any? { |count, _| count == processors }
          refuse("processors", processors,
                 "not a processor count the configuration accepts")
        end
        unless MACHINES.include?([processors, sequencers])
          refuse("sequencers", sequencers,
                 "not a partition of #{processors} processors the " \
                 "configuration accepts")
        end
        refuse("first_chip", first_chip, "not 0") unless first_chip.zero?
        unless clock_hz == CLOCK_HZ
          refuse("clock_hz", clock_hz, "not the configuration's #{CLOCK_HZ}")
        end
        unless MEMORY_BITS.include?(memory_bits)
          refuse("memory_bits", memory_bits,
                 "not a memory size the configuration accepts")
        end
        expected_lights = processors / PROCESSORS_PER_CHIP
        unless lights == expected_lights
          refuse("lights", lights, "not processors / 16, #{expected_lights}")
        end
        unless lights_per_section == lights / sequencers
          refuse("lights_per_section", lights_per_section,
                 "not lights / sequencers, #{lights / sequencers}")
        end
        unless frame_period_ns == FRAME_PERIOD_NS
          refuse("frame_period_ns", frame_period_ns, "not #{FRAME_PERIOD_NS}")
        end
        unless (flags & ~(FLAG_PACED | FLAG_SYMBOLS | FLAG_SYMBOLS_KNOWN)).zero?
          refuse("flags", flags, "bits other than 0, 2 and 3 set")
        end

        # Bit 3, the symbol file known, and the file's hash mean nothing
        # without bit 2, a symbol file given.
        symbols_given = (flags & FLAG_SYMBOLS) != 0
        Hello.new(model: model, chip: chip, processors: processors,
                  sequencers: sequencers, first_chip: first_chip,
                  lights: lights, lights_per_section: lights_per_section,
                  clock_hz: clock_hz, memory_bits: memory_bits,
                  frame_period_ns: frame_period_ns,
                  paced: (flags & FLAG_PACED) != 0,
                  configuration_sha256: configuration_sha256,
                  title: title, configuration: configuration,
                  symbols_given: symbols_given,
                  symbols_known: symbols_given &&
                                 (flags & FLAG_SYMBOLS_KNOWN) != 0,
                  symbols_sha256: symbols_given ? symbols_sha256.unpack1("H*") :
                                                  "")
      end

      # The NUL-padded title: letters of either case, digits and hyphens,
      # 1 to 15 of them.
      def title_field(bytes)
        match = bytes.match(/\A([A-Za-z0-9-]+)\0+\z/n)
        if match.nil?
          refuse("title", bytes.sub(/\0+\z/n, "").dump,
                 "not a NUL-padded name of A-Z, a-z, 0-9 and -")
        end
        match[1]
      end

      # The configuration's text, 1 to 1,023 bytes of printable ASCII and
      # line feeds and then NUL bytes, as [key, value] pairs, one per line:
      # the text up to its line's first space, and the rest.
      def configuration_field(bytes)
        match = bytes.match(/\A([\n\x20-\x7e]+)\0+\z/n)
        if match.nil?
          refuse("configuration", bytes.sub(/\0+\z/n, "").dump[0, 80],
                 "not 1 to 1023 bytes of printable ASCII and line feeds, " \
                 "NUL-padded")
        end
        match[1].split("\n").reject(&:empty?).map do |line|
          key, value = line.split(" ", 2)
          [key, value.to_s]
        end
      end

      def decode_frame(sequence, payload)
        cycle, cycles, time_ns, flags, dropped = payload.unpack("Q< Q< Q< V V")
        duty = payload.byteslice(FRAME_FIXED_BYTES, @hello.lights)

        refuse("cycle", cycle, "not below 2^63") unless cycle < CYCLE_LIMIT
        # Only the machine's own sequencers can run.
        running_bits = ((1 << @hello.sequencers) - 1) << RUNNING_SHIFT
        unless (flags & ~(FLAG_HELD | running_bits)).zero?
          refuse("flags", flags, "bits set other than held and the " \
                                 "machine's sequencers' running bits")
        end
        held = (flags & FLAG_HELD) != 0
        running = flags >> RUNNING_SHIFT
        if held
          refuse("cycles", cycles, "not 0 in a held frame") unless cycles.zero?
          # A held frame gives each light its latch: 255 lit, 0 dark.
          index = duty.index(/[^\x00\xff]/n)
          unless index.nil?
            refuse("duty[#{index}]", duty.getbyte(index),
                   "not 0 or 255 in a held frame")
          end
        elsif cycles.zero? || cycles >= FRAME_CYCLES_LIMIT
          refuse("cycles", cycles, "not from 1 to 2^56 - 1")
        end

        Frame.new(sequence: sequence, cycle: cycle, cycles: cycles,
                  time_ns: time_ns, held: held, running: running,
                  dropped: dropped, duty: duty)
      end

      def decode_state(sequence, payload)
        state, reserved = payload.unpack("V V")
        reason = name_field(payload.byteslice(8, 64), "reason", 0)

        refuse("state", state, "not 1, 2 or 3") unless STATES.key?(state)
        refuse("reserved", reserved, "not zero") unless reserved.zero?
        if state == 1 && !reason.empty?
          refuse("reason", reason.dump, "not empty while running")
        end

        State.new(sequence: sequence, state: STATES.fetch(state),
                  reason: reason)
      end

      # A CATALOGUE's entries, with the value count a STATS must carry:
      # each entry scoped per sequencer counts once per sequencer. The
      # page indexes a sample's values by that count, so it must match.
      def decode_catalogue(sequence, payload)
        entries, values = payload.unpack("V V")
        unusable("entries", entries, "not 1 to #{ENTRIES_MAX}") unless
          (1..ENTRIES_MAX).cover?(entries)
        expected = CATALOGUE_FIXED_BYTES + (CATALOGUE_ENTRY_BYTES * entries)
        unusable("length", payload.bytesize, "not #{expected}") unless
          payload.bytesize == expected

        list = Array.new(entries) do |i|
          decode_entry(i, payload.byteslice(CATALOGUE_FIXED_BYTES +
                                            (CATALOGUE_ENTRY_BYTES * i),
                                            CATALOGUE_ENTRY_BYTES))
        end
        expected = list.sum do |entry|
          entry[:scope] == "sequencer" ? @hello.sequencers : 1
        end
        unusable("values", values, "not #{expected}") unless values == expected

        Catalogue.new(sequence: sequence, entries: list, values: values)
      end

      # One entry, its coded fields as model.json's words.
      def decode_entry(index, bytes)
        name = bytes.byteslice(0, 24).match(/\A([a-z0-9-]+)\0+\z/n)
        unusable("entry #{index} name", bytes.byteslice(0, 24).dump,
                 "not a NUL-padded name of a-z, 0-9 and -") if name.nil?
        title = bytes.byteslice(24, 32).match(/\A([\x20-\x7e]+)\0+\z/n)
        unusable("entry #{index} title", bytes.byteslice(24, 32).dump,
                 "not NUL-padded printable ASCII") if title.nil?
        unit, kind, origin, group, scope, full_scale =
          bytes.unpack("@56 C5 @64 Q<")
        entry = { name: name[1], title: title[1], unit: UNITS[unit],
                  kind: KINDS[kind], origin: ORIGINS[origin],
                  group: GROUPS[group], scope: SCOPES[scope],
                  full_scale: full_scale }
        { unit: unit, kind: kind, origin: origin, group: group,
          scope: scope }.each do |field, code|
          unusable("entry #{index} #{field}", code, "not a code it has") if
            entry[field].nil?
        end
        entry
      end

      # A STATS of as many values as the CATALOGUE gives.
      def decode_stats(sequence, payload)
        unusable("length", payload.bytesize, "below #{STATS_FIXED_BYTES}") if
          payload.bytesize < STATS_FIXED_BYTES
        host_ns, time_ns, cycle, count, dropped = payload.unpack("Q< Q< Q< V V")
        values = @catalogue.values
        unusable("values", count, "not the CATALOGUE's #{values}") unless
          count == values
        expected = STATS_FIXED_BYTES + (8 * values)
        unusable("length", payload.bytesize, "not #{expected}") unless
          payload.bytesize == expected

        Stats.new(sequence: sequence, host_ns: host_ns, time_ns: time_ns,
                  cycle: cycle, dropped: dropped,
                  values: payload.byteslice(STATS_FIXED_BYTES,
                                            8 * values).unpack("Q<*"))
      end

      # A MICROCODE, every field checked against its table's rule; the
      # fields a flag governs are zero or empty without it.
      def decode_microcode(sequence, payload)
        unusable("length", payload.bytesize, "not #{MICROCODE_BYTES}") unless
          payload.bytesize == MICROCODE_BYTES
        time_ns, sequencer, state, address, flags = payload.unpack("Q< V4")
        version, dispatch_cycle = payload.unpack("@88 V2")
        macros, feed, reserved = payload.unpack("@2376 Q< V2")

        unusable("sequencer", sequencer, "not below #{@hello.sequencers}") \
          unless sequencer < @hello.sequencers
        unusable("state", state, "not a run state") unless
          RUN_STATES.key?(state)
        unusable("address", address, "not below 65536") unless
          address < 65_536
        check_glimpse_flags(flags)
        identified = (flags & GLIMPSE_IDENTIFIED) != 0
        known = (flags & GLIMPSE_KNOWN) != 0
        named = (flags & GLIMPSE_NAMED) != 0

        digest = digest_field(payload.byteslice(24, 32), "digest", identified)
        image = digest_field(payload.byteslice(56, 32), "image", known)
        unusable("version", version, "not 0 without known") if
          !known && !version.zero?
        unless known ? DISPATCH_CYCLES.cover?(dispatch_cycle) :
                       dispatch_cycle.zero?
          unusable("dispatch_cycle", dispatch_cycle,
                   known ? "not 14 to 18" : "not 0 without known")
        end
        model = glimpse_text(payload.byteslice(96, 16), "model",
                             /\A[a-z0-9-]{1,15}\z/n, known)
        layout = glimpse_text(payload.byteslice(112, 16), "layout",
                              /\A(?:primary|alternate)\z/n, true)
        release = glimpse_text(payload.byteslice(128, 64), "release",
                               /\A[\x20-\x7e]{1,63}\z/n, known)
        routine = glimpse_text(payload.byteslice(192, 136), "routine",
                               SYMBOL_NAME, named)
        word = glimpse_text(payload.byteslice(328, 2048), "word",
                            /\A[\x20-\x7e]{1,2047}\z/n, true)
        unusable("feed", feed, "above macros or 8") if
          feed > [macros, FEED_ENTRIES].min
        unusable("reserved", reserved, "not zero") unless reserved.zero?
        entries = feed_entries(payload, feed)

        Microcode.new(
          sequence: sequence, sequencer: sequencer,
          fields: { time_ns: time_ns, state: RUN_STATES.fetch(state),
                    address: address, identified: identified, known: known,
                    other_layout: (flags & GLIMPSE_OTHER_LAYOUT) != 0,
                    named: named,
                    other_build: (flags & GLIMPSE_OTHER_BUILD) != 0,
                    digest: digest, image: image, version: version,
                    dispatch_cycle: dispatch_cycle, model: model,
                    layout: layout, release: release, routine: routine,
                    word: word, macros: macros, feed: entries }
        )
      end

      # Each flag only with the flags it rests on: known with identified,
      # other layout with known, other build with known and a known symbol
      # file.
      def check_glimpse_flags(flags)
        unusable("flags", flags, "bits above 4 set") unless
          (flags & ~GLIMPSE_FLAGS).zero?
        identified = (flags & GLIMPSE_IDENTIFIED) != 0
        known = (flags & GLIMPSE_KNOWN) != 0
        unusable("flags", flags, "known without identified") if
          known && !identified
        unusable("flags", flags, "other layout without known") if
          (flags & GLIMPSE_OTHER_LAYOUT) != 0 && !known
        unusable("flags", flags, "other build without known") if
          (flags & GLIMPSE_OTHER_BUILD) != 0 && !known
        unusable("flags", flags, "other build without a known symbol file") if
          (flags & GLIMPSE_OTHER_BUILD) != 0 && !@hello.symbols_known
      end

      # A SHA-256 field: 64 hexadecimal digits with its flag, all zero
      # and "" without.
      def digest_field(bytes, field, present)
        return bytes.unpack1("H*") if present
        return "" if bytes.count("\0") == bytes.bytesize

        unusable(field, bytes.unpack1("H*"), "not zero without its flag")
      end

      # A NUL-padded text field that matches pattern with its flag, and is
      # empty without.
      def glimpse_text(bytes, field, pattern, present)
        match = bytes.match(/\A([^\0]*)\0+\z/n)
        text = match && match[1]
        valid = text && (present ? text.match?(pattern) : text.empty?)
        unusable(field, bytes.sub(/\0+\z/n, "").dump[0, 80],
                 present ? "not its NUL-padded form" : "not empty without " \
                                                       "its flag") unless valid
        # Printable ASCII, so the event's JSON takes it as text.
        text.force_encoding(Encoding::US_ASCII)
      end

      # The feed's first count entries, each a name or else a code; the
      # entries after them all zero.
      def feed_entries(payload, count)
        Array.new(FEED_ENTRIES) do |i|
          bytes = payload.byteslice(MICROCODE_FIXED_BYTES +
                                    (FEED_ENTRY_BYTES * i), FEED_ENTRY_BYTES)
          if i >= count
            unusable("entry #{i}", "", "not zero after the feed") unless
              bytes.count("\0") == bytes.bytesize
            next nil
          end
          feed_entry(i, bytes)
        end.compact
      end

      def feed_entry(index, bytes)
        code = bytes.unpack1("V")
        name = glimpse_text(bytes.byteslice(4, 132), "entry #{index} name",
                            SYMBOL_NAME, !bytes.getbyte(4).zero?)
        return { name: name } if !name.empty? && code.zero?
        return { code: code } if name.empty? && code < 65_536

        unusable("entry #{index} code", code, "not a code alone or 0 " \
                                              "beside a name")
      end

      # A NUL-padded name of lowercase letters, digits and hyphens, at
      # least minimum characters long. The field's last byte is always a
      # NUL, which bounds the name to one byte less than the field.
      def name_field(bytes, field, minimum)
        match = bytes.match(/\A([a-z0-9-]*)\0+\z/n)
        if match.nil? || match[1].bytesize < minimum
          refuse(field, bytes.sub(/\0+\z/n, "").dump,
                 "not #{minimum.zero? ? 'empty or ' : ''}a NUL-padded " \
                 "name of a-z, 0-9 and -")
        end
        match[1]
      end

      def refuse(field, value, rule)
        raise Invalid, "channel message #{@expected_sequence}: " \
                       "#{field} #{value}: #{rule}"
      end

      def unusable(field, value, rule)
        raise Unusable, "#{field} #{value}: #{rule}"
      end
    end
  end
end
