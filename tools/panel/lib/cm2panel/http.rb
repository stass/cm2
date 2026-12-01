# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The viewer's HTTP side: its fixed content, the request reader and the
# responses.
#
# The content is read once, at the viewer's start, into a frozen table
# keyed by the fixed names of NAMES; no part of a request is ever used as
# a path, and no file is opened after the start. A name with a "/", such
# as an example module's release path, is matched as a whole string,
# never split or resolved. The vendored three.js files are served only if
# their SHA-256 matches the tree's SHA256SUMS.
#
# The request reader is the one funnel through which bytes come from a
# client. It reads one request head and never reads again: GET has no
# body, every response but the event stream closes the connection, and
# the event stream only writes. A head must be printable ASCII in lines
# ended by CR LF, at most a limit of bytes and lines; its request line
# exactly "GET /TOKEN/NAME HTTP/1.x" with NAME one of NAMES; its Host
# exactly the viewer's own address, which refuses a page that reaches the
# port through a name it controls (DNS rebinding); and it may carry no
# body header. Anything else gets one of the fixed error responses, whose
# bodies hold nothing from the request.

require "digest/sha2"
require_relative "failure"

module Cm2panel
  module Http
    # The page's files, under tools/panel/web/, by the names a request
    # asks for them by: the page, its style and its five modules.
    WEB_FILES = { "" => "index.html", "panel.css" => "panel.css",
                  "panel.js" => "panel.js", "stats.js" => "stats.js",
                  "scene.js" => "scene.js", "orbit.js" => "orbit.js",
                  "shapes.js" => "shapes.js" }.freeze
    # three.js's files, under the directory --threejs-dir names, each
    # served by its name there: the library, and its bloom pass and what
    # that imports, at their release paths, so their relative imports of
    # each other resolve.
    THREEJS_FILES = ["three.module.js", "three.core.js",
                     "examples/jsm/postprocessing/UnrealBloomPass.js",
                     "examples/jsm/postprocessing/Pass.js",
                     "examples/jsm/shaders/CopyShader.js",
                     "examples/jsm/shaders/LuminosityHighPassShader.js"].freeze
    MODEL = "model.json"
    EVENTS = "events"

    # The names a request can ask for, after "/TOKEN/", derived from the
    # two file tables: a name is served only if a table holds it.
    NAMES = (WEB_FILES.keys + THREEJS_FILES + [MODEL, EVENTS]).freeze

    # Every name's content type comes from its extension; the page's empty
    # name is HTML. A name whose extension has no entry fails the start,
    # so no file is served with a guessed type.
    PAGE_TYPE = "text/html; charset=utf-8"
    EXTENSION_TYPES = { ".js" => "text/javascript; charset=utf-8",
                        ".css" => "text/css; charset=utf-8",
                        ".json" => "application/json" }.freeze

    # A name in SHA256SUMS: segments separated by "/", each of letters,
    # digits, ".", "_" and "-", not starting with a dot, so no segment is
    # "." or "..".
    SUM_SEGMENT = "[A-Za-z0-9_-][A-Za-z0-9._-]*"
    SUM_LINE = %r{\A([0-9a-f]{64})  (#{SUM_SEGMENT}(?:/#{SUM_SEGMENT})*)\n\z}n

    TOKEN_LENGTH = 32

    STATUS_TEXT = { 200 => "OK", 400 => "Bad Request", 404 => "Not Found",
                    405 => "Method Not Allowed",
                    503 => "Service Unavailable" }.freeze

    # Every response carries these. The policy lets the page load scripts
    # and styles and connect only to the viewer, and nothing else. The one
    # inline script it allows is index.html's import map, by the base64
    # SHA-256 of the map's text, {"imports":{"three":"./three.module.js"}},
    # which resolves the bare name the vendored bloom pass imports three.js
    # by; the map is the same for every run, since it is relative to the
    # page's URL, so its hash is a constant.
    IMPORT_MAP_SHA256 = "Fcxq/EgiXIjb6eYLjJxFCcWt2wBnkAFKKiE3Dvqa/uY="
    SECURITY_HEADERS =
      "Content-Security-Policy: default-src 'none'; " \
      "script-src 'self' 'sha256-#{IMPORT_MAP_SHA256}'; " \
      "style-src 'self'; connect-src 'self'; img-src 'none'; " \
      "base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n" \
      "X-Content-Type-Options: nosniff\r\n" \
      "Referrer-Policy: no-referrer\r\n" \
      "Cross-Origin-Resource-Policy: same-origin\r\n" \
      "Cross-Origin-Opener-Policy: same-origin\r\n" \
      "Cache-Control: no-store\r\n"

    # Printable ASCII and tab, in lines each ended by CR LF: a bare CR or
    # a bare LF is refused.
    HEAD_PATTERN = /\A(?:[\t\x20-\x7e]|\r\n)*\z/n
    # An RFC 9110 token.
    TOKEN_CHARACTERS = %q([!#$%&'*+.^_`|~0-9A-Za-z-])
    REQUEST_LINE = %r{\A(#{TOKEN_CHARACTERS}+) ([\x21-\x7e]+) HTTP/1\.[01]\z}n
    # A header name directly followed by its colon, then the value with
    # the optional white space around it left out. A line that starts
    # with a space or a tab, an obsolete folded header, has no name and is
    # refused.
    HEADER_LINE = /\A(#{TOKEN_CHARACTERS}+):[\t ]*(.*?)[\t ]*\z/n

    # The static content could not be loaded.
    class ContentError < Failure
    end

    # Read the page's files and three.js's into a table keyed by name.
    # Raises ContentError when a name has no content type, when a file
    # cannot be read, or when a three.js file's SHA-256 is not the one
    # SHA256SUMS lists for it.
    def self.load_static(web_dir, threejs_dir)
      (NAMES - [EVENTS]).each { |name| content_type(name) }
      sums = read_sha256sums(File.join(threejs_dir, "SHA256SUMS"))
      content = {}
      WEB_FILES.each do |name, file|
        content[name] = read_file(File.join(web_dir, file))
      end
      THREEJS_FILES.each do |file|
        bytes = read_file(File.join(threejs_dir, file))
        expected = sums.fetch(file) do
          raise ContentError, "#{file} is not listed in SHA256SUMS"
        end
        actual = Digest::SHA256.hexdigest(bytes)
        unless actual == expected
          raise ContentError,
                "#{file} has SHA-256 #{actual}, not #{expected} as " \
                "SHA256SUMS lists"
        end
        content[file] = bytes
      end
      content
    end

    # The content type of a name a request may ask for, from its
    # extension. Raises ContentError for an extension with no entry.
    def self.content_type(name)
      return PAGE_TYPE if name.empty?

      EXTENSION_TYPES.fetch(File.extname(name)) do
        raise ContentError, "#{name} has no content type for its extension"
      end
    end

    # The lines of a sha256sum file, as a table from name to hash: 64
    # lowercase hex digits, two spaces and a name of SUM_LINE's form, each
    # name once. Only the hashes are used: the names read come from
    # THREEJS_FILES.
    def self.read_sha256sums(path)
      sums = {}
      read_file(path).each_line do |line|
        match = line.match(SUM_LINE)
        raise ContentError, "#{path}: a line not of the form HASH  NAME" if
          match.nil?
        raise ContentError, "#{path}: #{match[2]} is listed twice" if
          sums.key?(match[2])

        sums[match[2]] = match[1]
      end
      sums
    end

    def self.read_file(path)
      File.binread(path)
    rescue SystemCallError => e
      raise ContentError, "cannot read #{path}: #{e.message}"
    end

    # The 200 response for every name but the events, complete, frozen.
    def self.responses(static, model_json)
      content = static.merge(MODEL => model_json)
      content.to_h do |name, body|
        [name, response(200, content_type(name), body).freeze]
      end.freeze
    end

    def self.response(status, content_type, body)
      head = "HTTP/1.1 #{status} #{STATUS_TEXT.fetch(status)}\r\n" \
             "Content-Type: #{content_type}\r\n" \
             "Content-Length: #{body.bytesize}\r\n" \
             "Connection: close\r\n" \
             "#{SECURITY_HEADERS}\r\n"
      head.b + body.b
    end

    ERROR_RESPONSES = [400, 404, 405, 503].to_h do |status|
      body = "#{status} #{STATUS_TEXT.fetch(status)}\n"
      [status, response(status, "text/plain; charset=utf-8", body).freeze]
    end.freeze

    # The start of an event stream: its head, which leaves the connection
    # open, and the browser's reconnection delay.
    EVENT_STREAM_HEAD = ("HTTP/1.1 200 OK\r\n" \
                         "Content-Type: text/event-stream\r\n" \
                         "#{SECURITY_HEADERS}\r\n" \
                         "retry: 1000\n\n").b.freeze

    # Read a request head from socket: the bytes up to and including the
    # first CR LF CR LF. Returns the head; :too_large when byte_limit bytes
    # hold no blank line; :timeout when the monotonic clock passes
    # deadline first; :closed at end of file. Reads at most byte_limit
    # bytes in all. Bytes after the blank line that arrive in the same
    # read are dropped with the rest of the connection: a GET has no
    # body, and the connection answers one request.
    #
    # The deadline is checked on every turn, before the head is returned,
    # not only when a read would block: a client that trickles bytes in
    # without a pause, or a thread resumed late, gets no answer after it.
    def self.read_head(socket, byte_limit, deadline)
      head = +"".b
      loop do
        remaining = deadline - Process.clock_gettime(Process::CLOCK_MONOTONIC)
        return :timeout if remaining <= 0

        blank_line = head.index("\r\n\r\n")
        return head.byteslice(0, blank_line + 4) unless blank_line.nil?
        return :too_large if head.bytesize >= byte_limit

        chunk = socket.read_nonblock(byte_limit - head.bytesize,
                                     exception: false)
        case chunk
        when nil
          return :closed
        when :wait_readable
          return :timeout if IO.select([socket], nil, nil, remaining).nil?
        else
          head << chunk
        end
      end
    end

    # Check a request head read by read_head. Returns the name asked for,
    # one of NAMES, or the status of the error response: 400 for a
    # malformed head, a Host other than the viewer's own or a body; 405
    # for a method other than GET; 404 for any other target, a wrong
    # token included.
    def self.check_request(head, port, token, line_limit)
      return 400 unless head.match?(HEAD_PATTERN)

      request_line, *header_lines = head.split("\r\n")
      request = REQUEST_LINE.match(request_line.to_s)
      return 400 if request.nil? || header_lines.length > line_limit

      hosts = []
      header_lines.each do |line|
        header = HEADER_LINE.match(line)
        return 400 if header.nil?

        name = header[1].downcase
        return 400 if ["content-length", "transfer-encoding"].include?(name)

        hosts << header[2] if name == "host"
      end
      return 400 unless hosts.length == 1 && own_host?(hosts.first, port)
      return 405 unless request[1] == "GET"

      name_in_target(request[2], token) || 404
    end

    # The Host values a browser sends for 127.0.0.1:port, the name
    # localhost compared without case, and the forms without a port that
    # browsers send for port 80.
    def self.own_host?(host, port)
      return true if host == "127.0.0.1:#{port}"
      return true if host.downcase == "localhost:#{port}"
      return false unless port == 80

      host == "127.0.0.1" || host.downcase == "localhost"
    end

    # The name in "/TOKEN/NAME", or nil when the token is not the
    # viewer's or the name is not one of NAMES. The token is compared in
    # constant time; its length is fixed by the slice.
    def self.name_in_target(target, token)
      prefix_length = 1 + TOKEN_LENGTH + 1
      return nil if target.bytesize < prefix_length
      return nil unless target.start_with?("/") &&
                        target.getbyte(prefix_length - 1) == 0x2f
      return nil unless same_token?(target.byteslice(1, TOKEN_LENGTH), token)

      name = target.byteslice(prefix_length..)
      NAMES.include?(name) ? name : nil
    end

    def self.same_token?(candidate, token)
      return false unless candidate.bytesize == token.bytesize

      difference = 0
      candidate.bytesize.times do |i|
        difference |= candidate.getbyte(i) ^ token.getbyte(i)
      end
      difference.zero?
    end
  end
end
