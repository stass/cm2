# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-launcher image-seal, in its two forms (design-frontend.md section 7.1):
#
# - seal (-S sessiondir -c config imagedir) writes the manifest of the
#   image a session made: the image's hash, checked with its header in
#   the same read (Image.hash_image); the hash of the guest files the
#   launcher configuration generates, from the machine settings as
#   cm2-emu config prints them, as a launch generates them; and the
#   session's clock as guest-clock-end, read with the session's lock
#   held, so no run can move it meanwhile. The manifest must not exist,
#   and is linked to its name, which fails if one appeared meanwhile.
# - adopt (-a imagedir) takes an image made elsewhere: it checks the
#   manifest's form, the image's hash against it and the image's header,
#   and writes the manifest again with a tag under this user's key. The
#   format has one spelling of each value, so the manifest written from
#   the values read holds the same bytes before its tag line. It then
#   prints that the image's contents have not been checked.
#
# Both create the per-user key if it does not exist, and write the
# manifest whole, mode 0444, or not at all. A signal that ends the
# command is acted on at every step until the manifest is written.

require_relative "child"
require_relative "config"
require_relative "emu"
require_relative "files"
require_relative "guest_config"
require_relative "image"
require_relative "key"
require_relative "session"
require_relative "shown"

module Cm2fe
  # cm2-launcher image-seal's arguments, as the command parsed them. adopt
  # is the -a form, which names no session and no configuration.
  ImageSealRequest = Struct.new(:image_dir, :session_dir, :config_path,
                                :adopt, keyword_init: true)

  class ImageSeal
    # The seal cannot go on; the message says why.
    class Failed < StandardError
    end

    # The refusals and failures the forms raise for input or a host they
    # cannot use. Anything else is a launcher bug.
    REFUSALS = [Failed, Interrupted, Image::Refused, Image::ManifestRefused,
                Files::Refused, Files::WriteFailed, Key::Error,
                Session::Refused, Config::Refused, Emu::Refused,
                GuestConfig::Refused].freeze

    def initialize(request, env:, err: $stderr)
      @request = request
      @env = env
      @err = err
      @stderr_lost = false
    end

    # Seal or adopt, and return the exit status. A refusal names its
    # rule; any other error is reported as a launcher error, escaped.
    def main
      @signals = Signals.new
      if @request.adopt
        adopt
      else
        seal
      end
      0
    rescue *REFUSALS => e
      say "image-seal: #{e.message}"
      1
    rescue StandardError => e
      say Cm2fe.launcher_error(e)
      1
    end

    private

    def seal
      dir = Image.real_directory(@request.image_dir)
      manifest_path = File.join(dir, Image::MANIFEST_NAME)
      if File.exist?(manifest_path) || File.symlink?(manifest_path)
        raise Failed, "#{Cm2fe.shown_path(manifest_path)} already exists"
      end

      guest_config_sha256 = guest_files_sha256
      clock_end_s = session_clock
      key = Key.load(create: true, env: @env, err: @err)
      image_sha256, = Image.hash_image(Image.image_path(dir),
                                       interrupt: interrupt_check)
      manifest = Image::Manifest.new(
        image_sha256: image_sha256, guest_config_sha256: guest_config_sha256,
        guest_clock_end_s: clock_end_s
      )
      publish(dir, Image.manifest_text(manifest, key), replace: false)
    end

    def adopt
      dir = Image.real_directory(@request.image_dir)
      manifest_path = File.join(dir, Image::MANIFEST_NAME)
      text = Image.read_manifest(dir)
      manifest = Image.naming_manifest(manifest_path) do
        Image.parse_unverified_manifest(text)
      end
      key = Key.load(create: true, env: @env, err: @err)
      Image.check_recorded_image(Image.image_path(dir), manifest,
                                 interrupt: interrupt_check)
      publish(dir, Image.manifest_text(manifest, key), replace: true)
      say "image-seal: adopted #{Cm2fe.shown_path(dir)} under your " \
          "per-user key; the image's contents have not been checked"
    end

    # The hash of the guest files the launcher configuration generates,
    # from its host name and the machine settings as cm2-emu config prints
    # them, whose diagnostic follows the configuration's path.
    def guest_files_sha256
      config = Config.read(@request.config_path)
      emu = Emu.locate(@env)
      flags = config.machine_settings.map(&:flag)
      begin
        info = Emu.config(emu, flags, signals: @signals)
      rescue Emu::Refused => e
        raise Failed, "#{Cm2fe.shown_path(@request.config_path)}: #{e.message}"
      end
      GuestConfig.generate(info.keys, config.hostname).sha256
    end

    # The session's clock, the image's guest-clock-end. The session is
    # opened as a run opens it, its lock taken without waiting, and
    # released once its file has been read.
    def session_clock
      session = Session.open(File.expand_path(@request.session_dir))
      begin
        clock_s = session.record.clock_s
      ensure
        session.release
      end
      return clock_s if clock_s < Image::CLOCK_END_LIMIT_S

      raise Failed, "the session's clock, #{clock_s} s, is not below 2^31 s, " \
                    "SunOS's limit"
    end

    # What the image's hash calls after each piece: a signal that ends
    # the command raises Interrupted there.
    def interrupt_check
      -> { @signals.check_ending! }
    end

    # Write the manifest whole, mode 0444: by link(2), which fails if a
    # manifest exists, or by rename(2), which replaces the name, a
    # symbolic link included, and never writes through it. A signal that
    # ends the command, up to the moment before the manifest takes its
    # name, leaves the directory as it was.
    def publish(dir, text, replace:)
      Files.publish(dir, Image::MANIFEST_NAME, text,
                    replace: replace, mode: Image::SEALED_FILE_MODE,
                    interrupt: interrupt_check)
    end

    # One line on standard error. A write that fails stops the printing
    # and nothing else.
    def say(message)
      return if @stderr_lost

      @err.write("cm2-launcher: #{message}\n")
    rescue SystemCallError, IOError
      @stderr_lost = true
    end
  end
end
