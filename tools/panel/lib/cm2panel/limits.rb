# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Every limit of the viewer's server, in one table. A limit bounds what a
# client can make the server hold or wait for; none bounds what cm2-emu
# writes, whose messages the channel's own rules bound.
#
# The viewer's --limit NAME=VALUE lowers one limit for a run, so the tests
# can reach each bound quickly. A value may only lower its limit, never
# raise it or turn it off: no command line can make the server accept more
# than this table allows.

module Cm2panel
  module Limits
    DEFAULTS = {
      # A request head, up to and including its blank line, in bytes.
      "head-bytes" => 8192,
      # Header lines in a request head, not counting the request line.
      "head-lines" => 32,
      # The time a client has to send its whole request head.
      "head-ms" => 5000,
      # Connections open at once; one beyond this is closed unanswered.
      "connections" => 32,
      # Event streams open at once; one beyond this gets 503.
      "event-streams" => 8,
      # The time one write to an event stream may take before the stream
      # is dropped.
      "write-ms" => 10_000,
      # The quiet time after which an event stream gets a comment line,
      # so idle proxies and browsers keep the connection.
      "keepalive-ms" => 15_000,
      # How long the server keeps accepting event streams once the
      # channel has ended, before it exits.
      "linger-ms" => 1000
    }.freeze

    # Return DEFAULTS with each "NAME=VALUE" of settings applied. Raises
    # ArgumentError naming the setting when the name is unknown or the
    # value is not a decimal from 1 to the limit's default.
    def self.parse(settings)
      limits = DEFAULTS.dup
      settings.each do |setting|
        name, value = setting.split("=", 2)
        default = DEFAULTS[name]
        raise ArgumentError, "unknown limit #{setting.dump}" if default.nil?
        unless value&.match?(/\A[1-9][0-9]{0,9}\z/) &&
               Integer(value, 10) <= default
          raise ArgumentError,
                "limit #{name} must be a decimal from 1 to #{default}"
        end

        limits[name] = Integer(value, 10)
      end
      limits.freeze
    end
  end
end
