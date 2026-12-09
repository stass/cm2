# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-fetch's two operations on one medium (media.rb) in a media
# directory: check the file stored under the medium's name, and download
# the medium into that name (design-frontend.md section 6.9).
#
# A download is untrusted data until its bytes are checked. curl writes
# it to a new temporary file in the directory, created through the file
# funnel; the file's size and SHA-256 are then checked on the same open
# descriptor, and only a match is flushed and given the medium's name,
# by link(2), which never replaces a file already there. The temporary
# name is removed however the download ends, so an interrupted or
# refused download leaves nothing under the medium's name.
#
# Like every file of the library but files.rb and child.rb, this one
# opens paths only through the file funnels and starts curl only through
# Child.spawn (design-frontend.md section 10.4).

require "securerandom"
require_relative "child"
require_relative "files"
require_relative "host"
require_relative "shown"

module Cm2fe
  module Fetch
    # What a directory holds under a medium's file name: nothing
    # (:absent), the medium (:present), or a file that is not the medium
    # (:wrong), with problem saying why.
    Found = Data.define(:state, :problem)

    # The downloader, found on PATH, and its arguments. -q, first, keeps
    # it from reading the user's .curlrc. --fail makes an HTTP error a
    # failure rather than a page of output; redirects are followed, over
    # https only, as is the first request. A connection slower than
    # 1 KiB/s for a minute fails rather than hanging the run.
    # --max-filesize stops a server that announces more than the
    # medium's size, and from curl 8.4 on one that sends more; with an
    # older curl, the size check after the download catches it.
    CURL = "curl"
    CURL_OPTIONS = %w[
      --fail --location --proto =https --proto-redir =https
      --connect-timeout 30 --speed-limit 1024 --speed-time 60 --show-error
    ].freeze

    # How many times a download is tried, and the pause between tries.
    # Each try starts the file afresh: curl's own --retry cannot, since
    # its output is a descriptor it cannot truncate, and would append the
    # second try to the first.
    ATTEMPTS = 3
    RETRY_PAUSE_S = 2

    # The size limit of the funnel's open: any size, since the caller
    # compares the size with the medium's before a byte is read.
    ANY_SIZE = 1 << 62

    # What dir holds under medium's file name. A file of the wrong size
    # is not read; one of the right size is hashed. Symbolic links are
    # followed, as cm2-mkimage follows them.
    def self.examine(dir, medium)
      path = File.join(dir, medium.file)
      return Found.new(state: :absent, problem: nil) unless File.exist?(path) || File.symlink?(path)

      problem = Files.open_input(path, max_bytes: ANY_SIZE) do |file, stat|
        mismatch(file, path, stat, medium)
      end
      Found.new(state: problem ? :wrong : :present, problem: problem)
    rescue Files::Refused => e
      Found.new(state: :wrong, problem: Cm2fe.error_text(e.open_error || e))
    rescue SystemCallError => e
      Found.new(state: :wrong, problem: "cannot read it: #{Cm2fe.error_text(e)}")
    end

    # Download medium into dir under its file name, which must be free.
    # Returns nil when the file now holds the medium, or why it was not
    # stored. curl's progress and its own diagnostics go to standard
    # error. A signal that ends the run (Ctrl-C) reaches curl too,
    # through the process group, and raises SignalException here once
    # curl has been reaped and the temporary file removed.
    def self.download(dir, medium)
      temporary = File.join(dir, ".#{medium.file}.#{SecureRandom.alphanumeric(8)}.part")
      # Set once the temporary file is this run's: a create that failed,
      # because another file had the name, must not remove that file.
      created = false
      stage = "create a file in the directory"
      Files.create_exclusive(temporary, access: File::RDWR) do |file|
        created = true
        stage = "run #{CURL}"
        status = run_curl_attempts(medium, file)
        return "curl failed (#{ended(status)})" unless status.success?

        stage = "read the download"
        problem = mismatch(file, temporary, file.stat, medium)
        return "removed: #{problem}" if problem

        stage = "flush the download"
        Host.flush_durable(file)
        stage = "give the download its name"
        give_name(temporary, File.join(dir, medium.file))
      end
    rescue Files::Refused, SystemCallError => e
      "cannot #{stage}: #{Cm2fe.error_text(e)}"
    ensure
      remove_quietly(temporary) if created
    end

    # The arguments curl gets for medium.
    def self.curl_arguments(medium, progress:)
      ["-q", *CURL_OPTIONS, progress ? "--progress-bar" : "--silent",
       "--max-filesize", medium.bytes.to_s, medium.url]
    end

    # Run curl for medium into file, emptied first, up to ATTEMPTS times
    # until it succeeds; returns its last status. A curl ended by a
    # signal is not run again, since the signal was most likely the
    # user's. Leaves file positioned at its start.
    def self.run_curl_attempts(medium, file)
      status = nil
      ATTEMPTS.times do |attempt|
        sleep(RETRY_PAUSE_S) if attempt.positive?
        file.truncate(0)
        file.rewind
        status = run_curl(medium, file)
        break if status.success? || status.signaled?
      end
      file.rewind
      status
    end
    private_class_method :run_curl_attempts

    # Run curl for medium with its standard output on file and its
    # standard error on this process's, and wait for it; returns its
    # status. A wait cut short kills and reaps it. Raises
    # SystemCallError when curl cannot be started.
    def self.run_curl(medium, file)
      redirects = { 0 => [File::NULL, File::RDONLY], 1 => file, 2 => $stderr }
      pid = Child.spawn(CURL, curl_arguments(medium, progress: $stderr.tty?),
                        redirects: redirects, pgroup: false)
      _, status = Process.waitpid2(pid)
      pid = nil
      status
    ensure
      Child.end_child(pid) if pid
    end
    private_class_method :run_curl

    # Give the checked temporary file the medium's name, final, without
    # replacing a file there; returns nil, or why it was not named. The
    # name is given by link(2). A file system without hard links (FAT and
    # exFAT, some network mounts) refuses that, and there the file is
    # renamed once the name is checked free; a file that took the name
    # between that check and the rename would be replaced.
    def self.give_name(temporary, final)
      File.link(temporary, final)
      nil
    rescue Errno::EEXIST
      "removed: a file took its name while it was fetched"
    rescue Errno::EPERM, Errno::ENOTSUP, Errno::EOPNOTSUPP
      if File.exist?(final) || File.symlink?(final)
        return "removed: a file took its name while it was fetched"
      end

      File.rename(temporary, final)
      nil
    end
    private_class_method :give_name

    # Remove download's temporary file. A failure leaves a stray dot-file
    # that no later run reads, so it is no error.
    def self.remove_quietly(path)
      File.unlink(path)
    rescue SystemCallError
      nil
    end
    private_class_method :remove_quietly

    # How a child ended, for a diagnostic.
    def self.ended(status)
      status.exited? ? "exit #{status.exitstatus}" : "killed by signal #{status.termsig}"
    end
    private_class_method :ended

    # Why file, open at its start, is not medium: its size, from stat, or
    # its SHA-256, read through the funnel's hash; nil when it is medium.
    def self.mismatch(file, path, stat, medium)
      unless stat.size == medium.bytes
        return "#{stat.size} bytes, not the #{medium.bytes} it must have"
      end

      sha256, = Files.sha256_open(file, path, max_bytes: medium.bytes,
                                              interrupt: -> {})
      medium.unmatched_text(sha256) unless sha256 == medium.sha256
    end
    private_class_method :mismatch
  end
end
