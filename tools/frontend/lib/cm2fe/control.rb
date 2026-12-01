# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The launcher's end of the control channel, the socket pair between the
# launcher and cm2-emu serve (whose end is its descriptor 4).
#
# The channel carries lines of printable ASCII, words separated by one
# space, each ended by one line feed and at most LINE_MAX bytes with it.
# The first word names the line. The launcher sends requests (REQUESTS)
# and the machine sends reports (REPORTS). Every request goes out through
# Channel#request and every read comes in through Channel#each_report, so
# the channel has one writer and one reader. The reader keeps one buffer
# of at most LINE_MAX bytes and reads the socket at most once per call.
#
# The reader validates each report whole, by its word's grammar
# (GRAMMAR), then decides whether it is in its place from the reports
# before it and the requests sent, and from nothing else (PLACES). A
# malformed report, or one out of its place, is a cm2-emu bug and raises
# Malformed; a first line other than "cm2-control 1" raises WrongVersion,
# since a machine of another version may speak another grammar. Either
# way the reader closes the channel before it raises, so nothing the
# machine wrote after that line is ever acted on. Once "end" has been
# sent, a "paused" or "checked" in its place is dropped: the machine may
# have written it before it read "end".
#
# The channel's end: end of file and a failed read, with any error
# (ECONNRESET or another), end the channel at once; a failed write, with
# any error (EPIPE or another), ends it after the bytes that can be read
# without waiting, which is where end of file would come. The channel
# then closes its socket, so the launcher's loop stops watching it, and
# each_report yields :channel_end once.

require_relative "shown"

module Cm2fe
  module Control
    LINE_MAX = 2048
    WARNINGS_MAX = 64
    TEXT_MAX = 200
    # STORE's digests at most: one per sequencer, and a machine has at
    # most four.
    STORE_DIGESTS_MAX = 4

    # The protocol's words.
    REPORTS = %w[cm2-control ready time paused checked ended warning
                 end].freeze
    REQUESTS = %w[pause check end].freeze

    VERSION_LINE = "cm2-control 1"
    END_REASONS = %w[exit stop protocol-error detached interrupted lost
                     not-begun].freeze
    CLOCK_ENDS = %w[clean unclean].freeze
    TIME_MAX = (1 << 63) - 1

    # A report that is malformed or out of its place. The message holds
    # the line, escaped.
    class Malformed < StandardError
    end

    # A first line other than "cm2-control 1".
    class WrongVersion < Malformed
    end

    # A report the reader passes on: word is a member of REPORTS, and
    # fields its words, each read by that word's rule.
    Report = Struct.new(:word, :fields, keyword_init: true)

    # One word's reading: a decimal time, a hash, a list of hashes, free
    # text, or a member of a list. Each returns the value, or raises ArgumentError, which
    # the reader turns into Malformed naming the line.
    module Words
      def self.decimal(word)
        unless word.match?(/\A(?:0|[1-9][0-9]{0,18})\z/)
          raise ArgumentError, "not a decimal number"
        end

        value = Integer(word, 10)
        raise ArgumentError, "above 2^63 - 1" if value > TIME_MAX

        value
      end

      def self.decimal_or_none(word)
        word == "none" ? nil : decimal(word)
      end

      def self.sha256(word)
        unless word.match?(/\A[0-9a-f]{64}\z/)
          raise ArgumentError, "not 64 lowercase hex digits"
        end

        word
      end

      # STORE: each sequencer's SHA-256, in sequencer order, joined by
      # commas, at most STORE_DIGESTS_MAX of them; or "none". The list,
      # one digest for a one-sequencer machine, or nil.
      def self.sha256_list_or_none(word)
        return nil if word == "none"

        digests = word.split(",", -1)
        raise ArgumentError, "no digests" if digests.empty?
        if digests.size > STORE_DIGESTS_MAX
          raise ArgumentError, "more than #{STORE_DIGESTS_MAX} digests"
        end

        digests.map { |digest| sha256(digest) }
      end

      def self.member(word, list)
        unless list.include?(word)
          raise ArgumentError, "not one of #{list.join(', ')}"
        end

        word
      end

      # Free text: bytes 0x21 to 0x7e stand for themselves but the
      # backslash, which must lead "x" and two lowercase hex digits
      # giving one byte. "none" is no text; "\x6eone" is the text "none".
      # At most TEXT_MAX bytes once unescaped.
      def self.text_or_none(word)
        return nil if word == "none"

        text = +"".b
        position = 0
        while position < word.bytesize
          byte = word.getbyte(position)
          if byte == 0x5c
            escape = word.byteslice(position, 4)
            unless escape.match?(/\A\\x[0-9a-f]{2}\z/)
              raise ArgumentError,
                    "a backslash not followed by x and two lowercase " \
                    "hex digits"
            end

            text << escape[2, 2].to_i(16).chr
            position += 4
          else
            text << byte.chr
            position += 1
          end
        end
        if text.bytesize > TEXT_MAX
          raise ArgumentError, "a text longer than #{TEXT_MAX} bytes"
        end

        text
      end
    end

    # Each report's grammar: the number of words after the first, and the
    # fields they give.
    GRAMMAR = {
      "cm2-control" => lambda do |words|
        raise ArgumentError, "wants 1 word" unless words.size == 1

        { version: Words.decimal(words[0]) }
      end,
      "ready" => lambda do |words|
        raise ArgumentError, "wants 2 words" unless words.size == 2

        { config: Words.sha256(words[0]),
          time_ns: Words.decimal_or_none(words[1]) }
      end,
      "time" => lambda do |words|
        raise ArgumentError, "wants 1 word" unless words.size == 1

        { time_ns: Words.decimal(words[0]) }
      end,
      "paused" => lambda do |words|
        case words[0]
        when "saved"
          raise ArgumentError, "wants 3 words" unless words.size == 3

          { saved: true, digest: Words.sha256(words[1]),
            time_ns: Words.decimal(words[2]) }
        when "unsaved"
          raise ArgumentError, "wants 2 words" unless words.size == 2

          { saved: false, text: Words.text_or_none(words[1]) }
        else
          raise ArgumentError, "neither saved nor unsaved"
        end
      end,
      "checked" => lambda do |words|
        raise ArgumentError, "wants 1 word" unless words.size == 1

        { moved: Words.member(words[0], %w[still moved]) == "moved" }
      end,
      "ended" => lambda do |words|
        raise ArgumentError, "wants 4 words" unless words.size == 4

        { reason: Words.member(words[0], END_REASONS),
          code: Words.decimal_or_none(words[1]),
          store: Words.sha256_list_or_none(words[2]),
          text: Words.text_or_none(words[3]) }
      end,
      "warning" => lambda do |words|
        raise ArgumentError, "wants 1 word" unless words.size == 1

        { text: Words.text_or_none(words[0]) }
      end,
      # A clean clock is BYE's, so it comes with BYE's time.
      "end" => lambda do |words|
        raise ArgumentError, "wants 2 words" unless words.size == 2

        clock = Words.member(words[1], CLOCK_ENDS)
        final_ns = if clock == "clean"
                     Words.decimal(words[0])
                   else
                     Words.decimal_or_none(words[0])
                   end
        { final_ns: final_ns, clock: clock }
      end
    }.freeze

    # Each report's place: what must hold of the reports before it and
    # the requests sent. Each rule returns nil when the report is in its
    # place, or the reason it is not. "cm2-control" is in its place only
    # as the first line, which the reader checks before any rule.
    PLACES = {
      "cm2-control" => ->(_channel, _fields) { "a second version line" },
      "ready" => lambda do |channel, _fields|
        "a second ready" if channel.ready
      end,
      "time" => lambda do |channel, fields|
        next "time before ready" unless channel.ready
        next "time after ended" if channel.ended

        last = channel.last_time_ns
        next "time not above the last" if last && fields[:time_ns] <= last
      end,
      "paused" => lambda do |channel, _fields|
        "paused without a pause" unless channel.outstanding?("pause")
      end,
      "checked" => lambda do |channel, _fields|
        "checked without a check" unless channel.outstanding?("check")
      end,
      "ended" => lambda do |channel, _fields|
        next "ended before ready" unless channel.ready
        next "a second ended" if channel.ended
      end,
      "warning" => lambda do |channel, _fields|
        next "warning before ended" unless channel.ended
        next "warning after end" if channel.final

        if channel.warnings.size >= WARNINGS_MAX
          next "more than #{WARNINGS_MAX} warnings"
        end
      end,
      "end" => lambda do |channel, _fields|
        next "end before ended" unless channel.ended
        next "a second end" if channel.final
      end
    }.freeze

    # The reports an abandoned attempt or joining would have taken, which
    # are dropped once the launcher has sent "end".
    DROPPED_AFTER_END = %w[paused checked].freeze

    unless GRAMMAR.keys.sort == REPORTS.sort &&
           PLACES.keys.sort == REPORTS.sort
      raise "control.rb: the grammar and place tables must hold exactly " \
            "the report words"
    end

    class Channel
      attr_reader :ready, :ended, :final, :warnings, :last_time_ns

      # The channel's life, one state at a time:
      #
      #   :open          reads and writes go on
      #   :write_failed  a write failed: reads go on up to the first one
      #                  that would wait, which ends the channel
      #   :ended         end of file, a failed read, or that read: the
      #                  socket is closed and each_report owes :channel_end
      #   :end_yielded   each_report has yielded :channel_end
      #   :closed        close was called: the socket is closed, the
      #                  buffer dropped, and nothing more is read or yielded

      # Keep io, the launcher's end; nothing is read before each_report.
      def initialize(io)
        @io = io
        @state = :open
        @buffer = +"".b
        @lines_read = 0
        @outstanding = []
        @end_sent = false
        @ready = nil
        @ended = nil
        @final = nil
        @warnings = []
        @last_time_ns = nil
      end

      # The socket to watch, while the channel is open.
      def io
        open? ? @io : nil
      end

      # Whether the socket is still read.
      def open?
        @state == :open || @state == :write_failed
      end

      # Whether "end" has gone out: the run is ending.
      def end_sent?
        @end_sent
      end

      def outstanding?(word)
        @outstanding.include?(word)
      end

      # Send word, which must be a member of REQUESTS and not a request
      # still outstanding: pause and check are outstanding until their
      # answer, "ended" or the channel's end. Either mistake is a
      # launcher bug and raises ArgumentError; when to send which request
      # is the caller's to decide. Nothing is sent once the channel has
      # ended or a write has failed. A write that fails ends the channel
      # after the bytes that can be read without waiting (each_report);
      # nothing is raised.
      def request(word)
        unless REQUESTS.include?(word)
          raise ArgumentError, "unknown control request #{word}"
        end
        if @outstanding.include?(word)
          raise ArgumentError, "a second #{word} request"
        end
        return unless @state == :open

        @end_sent = true if word == "end"
        @outstanding << word unless word == "end" || @ended
        begin
          @io.write("#{word}\n")
        rescue SystemCallError, IOError
          # The machine has closed its end, but what it wrote before then
          # may still be unread, an "ended" written just before it exited
          # among it: read that first, as end of file would come after it.
          @state = :write_failed
        end
      end

      # Read nothing more: close the launcher's end and drop the buffer,
      # so that no report still in it or still in the socket is ever
      # acted on. each_report returns at once from then on. The reader
      # closes the channel itself before it raises Malformed or
      # WrongVersion.
      def close
        close_socket
        @buffer = +"".b
        @outstanding.clear
        @state = :closed
      end

      # Read once what io holds, without blocking, and yield, in order,
      # each whole report that is in its place and still has a consumer;
      # then :channel_end once, at the first call after the channel has
      # ended. One read per call, of at most what the buffer has room for,
      # bounds each call's work, so a machine that writes without pause
      # cannot keep the launcher's loop from its other work; what is not
      # read waits in the socket for the next call. Raises Malformed or
      # WrongVersion, having closed the channel.
      def each_report
        return unless open? || @state == :ended

        fill_buffer if open?
        while (line = take_line)
          report = parse_line(line)
          yield report if admit(report)
        end
        return unless @state == :ended

        unless @buffer.empty?
          raise Malformed,
                "end of file inside a report: #{Cm2fe.shown(@buffer)}"
        end

        @state = :end_yielded
        @outstanding.clear
        yield :channel_end
      rescue Malformed
        close
        raise
      end

      private

      # Add to the buffer what io holds, without blocking and without
      # passing LINE_MAX bytes in all. End of file and a failed read end
      # the channel; so does a read that would wait once a write has
      # failed.
      def fill_buffer
        chunk = @io.read_nonblock(LINE_MAX - @buffer.bytesize,
                                  exception: false)
        if chunk == :wait_readable
          end_channel if @state == :write_failed
        elsif chunk.nil?
          end_channel
        else
          @buffer << chunk
        end
      rescue SystemCallError, IOError
        end_channel
      end

      def end_channel
        close_socket
        @state = :ended
      end

      def close_socket
        @io.close unless @io.closed?
      rescue IOError
        nil
      end

      # The next whole line without its line feed, or nil. A buffer that
      # holds LINE_MAX bytes and no line feed holds a line too long; the
      # first line has the version line's rule, so it raises WrongVersion.
      def take_line
        newline = @buffer.index("\n")
        if newline.nil?
          return nil if @buffer.bytesize < LINE_MAX

          start = Cm2fe.shown(@buffer.byteslice(0, 64))
          if @lines_read.zero?
            raise WrongVersion, "version line #{start}... is too long"
          end

          raise Malformed, "report longer than #{LINE_MAX} bytes: #{start}..."
        end
        line = @buffer.byteslice(0, newline)
        @buffer = @buffer.byteslice(newline + 1,
                                    @buffer.bytesize - newline - 1)
        @lines_read += 1
        line
      end

      # The report on line, by its word's grammar. The first line must be
      # exactly the version line, whose form no version changes.
      def parse_line(line)
        if @lines_read == 1
          unless line == VERSION_LINE
            raise WrongVersion, "the machine's first line is " \
                                "#{Cm2fe.shown(line)}, not " \
                                "#{VERSION_LINE.inspect}"
          end

          return Report.new(word: "cm2-control", fields: { version: 1 })
        end

        unless line.match?(/\A[!-~]+(?: [!-~]+)*\z/)
          raise Malformed, "malformed report #{Cm2fe.shown(line)}: not " \
                           "printable words separated by single spaces"
        end
        word, *words = line.split(/ /)
        grammar = GRAMMAR[word]
        raise Malformed, "unknown report #{Cm2fe.shown(line)}" unless grammar

        begin
          Report.new(word: word, fields: grammar.call(words))
        rescue ArgumentError => e
          raise Malformed, "malformed report #{Cm2fe.shown(line)}: " \
                           "#{e.message}"
        end
      end

      # Check report's place, note what it changes, and say whether it
      # goes on to a consumer. The version line, which parse_line has
      # checked, is in its place as the first line only.
      def admit(report)
        if report.word == "cm2-control" && @lines_read == 1
          return note(report)
        end

        problem = PLACES.fetch(report.word).call(self, report.fields)
        if problem
          raise Malformed,
                "report out of its place: #{report.word} (#{problem})"
        end

        note(report)
        !(@end_sent && DROPPED_AFTER_END.include?(report.word))
      end

      def note(report)
        fields = report.fields
        case report.word
        when "ready" then @ready = fields
        when "time" then @last_time_ns = fields[:time_ns]
        when "paused" then @outstanding.delete("pause")
        when "checked" then @outstanding.delete("check")
        when "ended"
          @ended = fields
          @outstanding.clear
        when "warning" then @warnings << fields[:text]
        when "end" then @final = fields
        end
        true
      end
    end
  end
end
