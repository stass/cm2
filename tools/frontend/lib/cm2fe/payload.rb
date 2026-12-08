# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The payload of cm2-mkimage: what its customize step moves into the
# guest on an exchange disk, taken from the three CMSS archives
# (design-frontend.md section 6.9). Every archive is pinned by size and
# SHA-256 before anything here runs, so the host's own unzip and tar read
# them; this module only names what to take, reads the one format no
# host tool reads (the SIMH tape image), and checks what it took against
# the recipe: the base programs by size and SHA-256, the two conf.c
# blocks by SHA-256.
#
# The payload directory, which cm2-xchg packs whole and the guest
# extracts as /home/cm2-payload:
#
#   setup.sh              the guest-side script (tools/frontend/guest/)
#   kit/                  the driver kit: KIT_MEMBERS, cm_acct.c, and
#                         kern_exit.o.sun4m
#   conf-declarations     the driver's declarations for SunOS's conf.c
#   conf-cdevsw-entry     its character-device entry, renumbered 110
#   base-modes            "MODE PATH" for each base program, PATH under
#                         the runtime tree
#   config/               the guest configuration generator's files
#   cm-runtime-6104/      ARC611's runtime tree with the base programs
#                         added to its bin.sun4/ and etc.sun4/
#
# Host files go into the exchange disk with mode 0755 when executable and
# 0644 otherwise (cm2-xchg), so the layout sets those bits: programs and
# scripts executable, everything else not. setup.sh sets the final modes.

require "digest"
require "fileutils"
require_relative "shown"

module Cm2fe
  module Payload
    # A payload input that is not what the recipe says, or a host tool
    # that failed; the message says which.
    class Failed < StandardError
    end

    # ---- the archives' members ------------------------------------------

    # The driver kit in ARC612 (research-methods section 6.2): the source,
    # headers and build-file entries of the driver, and the sun4m
    # kern_exit.o of its SunOS 4.1.2 directory. ARC612 lacks cm_acct.c,
    # which files.cm lists; it comes from ARC611's copy of the same kit
    # (RUNTIME_DRIVER_SOURCE), as research survey section 10's kernel took
    # it.
    KIT_DIR = "cmss612/extract/cm-runtime-6104/sys"
    KIT_MEMBERS = %w[cm.c cmreg.h cmsoft.h cmioctl.h cmacct.h nexus-code.h
                     attach.h files.cm MAKEDEV.cm].freeze
    KIT_KERN_EXIT = "sun4-4.1.2/kern_exit.o.sun4m"
    KIT_CONF_C = "sun4-4.1.2/conf.c"

    # ARC611's runtime tree, which the guest installs whole.
    RUNTIME_DIR = "cmss611/extracted/cm-runtime-6104"
    RUNTIME_NAME = "cm-runtime-6104"
    RUNTIME_DRIVER_SOURCE = "sys/cm_acct.c"
    # The runtime's symbol file, which the image directory carries
    # (design-frontend.md section 5.4).
    SYMBOL_FILE = "microcode-cm2/paris-ucode.mis"

    # The runtime tree's directories whose files are programs and
    # scripts, which the layout marks executable.
    PROGRAM_DIRS = %w[bin.sun4 etc.sun4 nqsbin.sun4 nqslib.sun4
                      install].freeze

    # ---- the conf.c blocks -----------------------------------------------

    # A block of lines of the driver kit's conf.c, first to last counted
    # from 1, with the SHA-256 of its lines, line feeds included.
    ConfBlock = Data.define(:name, :first, :last, :sha256)

    # The driver's two additions to SunOS's sun/conf.c, from the kit's
    # SunOS 4.1.2 conf.c: the declarations of its entry points, from its
    # #include "cm.h" through the #endif that closes them, and its entry
    # in the character-device table, commented as index 105. cm2 carries
    # the line numbers and hashes, never the lines.
    CONF_DECLARATIONS = ConfBlock.new(
      name: "the driver's declarations", first: 799, last: 811,
      sha256: "b1a6b64fc66faef21faca62917413d40c82e46e714aaff7f377ba0f0b845912f"
    )
    CONF_CDEVSW_ENTRY = ConfBlock.new(
      name: "the driver's character-device entry", first: 1345, last: 1349,
      sha256: "28467ce29ed0407945f1ff9c88b3e98d5558cc04ee037dc3e877f260a1640ad0"
    )
    # SunOS 4.1.4 gives major 105 to the audio device, so the driver's
    # entry goes at the end of the table, at 110 (research survey section
    # 10), and its comment says so.
    CDEVSW_KIT_INDEX = "/*105*/"
    CDEVSW_INDEX = "/*110*/"

    # The block's lines of conf_text, checked against its hash.
    def self.conf_block(conf_text, block)
      lines = conf_text.b.lines
      text = (lines[(block.first - 1)...block.last] || []).join
      return text if Digest::SHA256.hexdigest(text) == block.sha256

      raise Failed, "the driver kit's conf.c: lines #{block.first} to " \
                    "#{block.last} are not #{block.name}"
    end

    # The character-device entry as the guest's conf.c takes it.
    def self.renumbered_entry(entry)
      unless entry.scan(CDEVSW_KIT_INDEX).size == 1
        raise Failed, "#{CONF_CDEVSW_ENTRY.name} is not commented " \
                      "#{CDEVSW_KIT_INDEX}"
      end

      entry.sub(CDEVSW_KIT_INDEX, CDEVSW_INDEX)
    end

    # ---- the base programs ------------------------------------------------

    # One program of the CMSS 6.1 base release: its path in the tape's
    # runtime file (and in the runtime tree), its mode, size and SHA-256.
    BaseMember = Data.define(:path, :mode, :bytes, :sha256)

    # The 41 base programs of design-frontend.md section 6.9's table, which
    # research survey section 41 selects.
    BASE_MEMBERS = [
      ["etc.sun4/cmidletime", 0o555, 327_680, "5053502681ef4717ebb0b41e7aa40ab0703f9f04ae38e3a9f790e3d3652136c9"],
      ["etc.sun4/cmdiag", 0o555, 5_389, "2ebfde674da26d2ebf3ba96d32b1412bce688d4a670a1926e3babfcdcabeb393"],
      ["etc.sun4/using-cm", 0o555, 360_448, "0bcd2e2e4abbaa4da9a15dcbc1bd22006ae5cf2e747b0ddbddefcf01d4588031"],
      ["etc.sun4/cmacct", 0o555, 2_095, "5129a027fc95c1fdda2041d2f1ee9d35b828ebc47b40bb11737a7e2c0b8c151c"],
      ["etc.sun4/thermal", 0o555, 114_688, "0fa4ed0b5b6880a327885b26106e2fdde2f7d6532bda72d0561603dbb1997e4d"],
      ["etc.sun4/run-ts-daemon", 0o555, 3_078, "27db45cee33c620e5a4ed7aaaa77413d8d8b1cb23ec20cc53f73b95187bd3f7e"],
      ["etc.sun4/fstest", 0o555, 1_032_192, "622be361fabff798b716e9d040e6092d6dffb1ec89cb1d30a9264424232c2ac4"],
      ["etc.sun4/cmfsdebug", 0o555, 548_864, "a87e3de51f2c9315672869deb56ecb62d75922645ae5662f51496b0b2eb62f32"],
      ["etc.sun4/cmfs_geometry", 0o555, 925_696, "422337b9b7f870c561f165c602ceb76f0bc4377fd410912de087c3dcdd825393"],
      ["etc.sun4/cmmknod", 0o555, 598_016, "06980a2b04b35ec1066da7503db87a2e2f3d51be8b9cef26e8576605f0166752"],
      ["etc.sun4/CMMAKEDEV", 0o555, 1_533, "2a6725cceb53545a75f84c14f416c94d439711609246281f1f6e3111a7727b66"],
      ["bin.sun4/restart", 0o555, 565_248, "b7d1dd8ebeac61b35bd31940437f1a85feebe20c09b9ca8ecd27bb4dcd12a955"],
      ["bin.sun4/cm", 0o755, 311_296, "6115d0c4a54145a8cde694a7746cae2036817345e3a6e95265f1b379258c0630"],
      ["bin.sun4/cmcoldboot", 0o755, 335_872, "c2d91dcb7312f2e373744a6d10a481a19733ee9e9fd3480ac74661a8bcc9b79b"],
      ["bin.sun4/cmdetach", 0o755, 327_680, "547b938bfd37035f8524879e03ce92b42b8ecd6ce2879e1f6d907b311942df2a"],
      ["bin.sun4/cmfinger", 0o755, 335_872, "7d5659ddeb4b91a26d498aebfa9f83794135ac5c675a988253a2e5d7ad938968"],
      ["bin.sun4/cmps", 0o755, 565_248, "90253bd43681b0476e5639878d988671051c14cf2934253080bc35392c131766"],
      ["bin.sun4/cmprintshmem", 0o755, 286_720, "64dfb7efc3c41f1eb9f60c0ab0bd429a694d25f6757f60efd54e2e96f92c93bb"],
      ["bin.sun4/cmsetsafety", 0o755, 286_720, "4d92793de3569a41851eb91280e7636453f66ac559d7365ec0680e9cdd876c6d"],
      ["bin.sun4/cm-config-lookup", 0o755, 294_912, "60e14b81e6d7fa61d4d61cd30c06670f7a55338c187f6fb83050d1b038f5ab3a"],
      ["bin.sun4/cmusers", 0o755, 335_872, "7d5659ddeb4b91a26d498aebfa9f83794135ac5c675a988253a2e5d7ad938968"],
      ["bin.sun4/cmtime", 0o755, 122_880, "01b48943be72dc5ae52c60ee7ffb9056fa15dce90c2b91b3bdfdfee9cafa6c61"],
      ["bin.sun4/cmnice", 0o755, 357, "efdbcc35ef1d3b1dba396fe101f4258cdbadfe62cd16faf18c15d642ce738c3f"],
      ["bin.sun4/impass", 0o555, 229_376, "2db99ce20f5ab5d5430bf37924bb52c56e645d95ccead89ee9535e0a6be2d43b"],
      ["bin.sun4/implib", 0o555, 32_768, "3a839be2abb5e81fc8f501586ad760a5870e3d101c0204dc2ed5c8f4f35b5f2b"],
      ["bin.sun4/cmdf", 0o555, 581_632, "0d3e26983b3368f7a48d121605378440f0acbcaca81600861b9e2f6e875440f8"],
      ["bin.sun4/cmdump", 0o555, 1_204_224, "2c7e9f78b723b4e2706d7ea4dfc5c527a11cbc7e1503c2ff63a441c7c3891e20"],
      ["bin.sun4/cmrestore", 0o555, 819_200, "42cd462454bf7aa1b8349dd12ef65802becb467631c2355bcda71466cae75d29"],
      ["bin.sun4/cmdu", 0o555, 933_888, "8e98621afa3291b149286fda912044e67f9765874f5ca59bf50bfb2d4224e1df"],
      ["bin.sun4/cmglob", 0o555, 909_312, "b2e0aba2c04195c03cefed6715ffd179822c299b171269bd91811039d889073a"],
      ["bin.sun4/cmln", 0o555, 638_976, "b26b054fb83a84d78752fdd617a1c2636fa36050aac8d35aa32a21585b6915be"],
      ["bin.sun4/cmls", 0o555, 933_888, "1a43fe5ef72220c5fff6578f5a053ede8450d9ac6e7fab62a571e5ef8ce59a15"],
      ["bin.sun4/cmmkdir", 0o555, 614_400, "9b294ef55a3e54fe2a842e0600ac2118d08b7746d04301c236a8cce2a5c1913a"],
      ["bin.sun4/cmmv", 0o555, 1_040_384, "8d9c9f692ffb637a3c42af65d00a861db83e000fa44be94592768cc1cb53fde4"],
      ["bin.sun4/cmrm", 0o555, 974_848, "08ffd85f81bb36f162ecf3ab44258a4ac980d68feefedaa72082bb98434e25c0"],
      ["bin.sun4/cmrmdir", 0o555, 614_400, "dfeba926f68d6d61dd1e7b19e072c1f5fa9b2677f509b916e17bf490e50b20bf"],
      ["bin.sun4/cmtruncate", 0o555, 606_208, "e5926111e8442dbc604ab7b1e369d89b78fe3d308b6bfd22815a4d37aafca1e6"],
      ["bin.sun4/cmchgrp", 0o555, 974_848, "03b5e1cc26ecc49ecc9377a9a4ae63849dc9a4197ce45236b59a5cc6292f1bc2"],
      ["bin.sun4/cmchown", 0o555, 974_848, "d685d54d9243b8067c6797ebdaf6d5e9436db7b6f51508d40297c7604aaec21d"],
      ["bin.sun4/cmstat", 0o555, 622_592, "a1e53e050c0fa080140c47d46015d6d3d90c17a69b11bb25054111090c3091e4"],
      ["bin.sun4/impload", 0o555, 450_560, "de24cbe639a9f50c7093dd8d127d7ad5254010c851d9c9a7a60a1655acdb2817"]
    ].map { |path, mode, bytes, sha256| BaseMember.new(path:, mode:, bytes:, sha256:) }.freeze

    # The base programs exist only in tape 1's runtime file, the third
    # file of the tape, which ARC61 holds as a SIMH image inside a zip
    # member (research survey sections 11 and 41). The member, the image's
    # size, and the runtime file's size and SHA-256 once its failed reads
    # are filled with zero bytes.
    TAPE_MEMBER = "cmss61/tape1/cmss61tape1.tap"
    TAPE_BYTES = 94_537_812
    RUNTIME_FILE_INDEX = 2
    RUNTIME_FILE_BYTES = 91_090_944
    RUNTIME_FILE_SHA256 =
      "7d5ccd2a6531a0c51a483f630914f77598b5a4512cd92aef00e1551d6f1e11ba"

    # ---- the SIMH tape image ----------------------------------------------

    # A SIMH tape image is a sequence of 32-bit little-endian words. Tape 1
    # holds exactly three kinds of item (research survey sections 11 and
    # 41): a data record, the word 512, 512 bytes and the word 512 again;
    # a tape mark, the word 0, which ends a tape file; and a failed read,
    # the word 0x0000FFFF twice with no data between, which stands for 512
    # bytes the reading lost.
    RECORD_BYTES = 512
    TAPE_MARK = 0
    FAILED_READ = 0xFFFF

    # Copy tape file index (counted from 0) of the image read from input
    # into output, a failed read as RECORD_BYTES zero bytes, and stop at
    # the tape mark that ends it. Anything else in the image before that
    # mark, its end included, and a file that would pass max_bytes, raise
    # Failed naming the image offset. Returns the bytes copied.
    def self.copy_tape_file(input, output, index:, max_bytes:)
      file = 0
      copied = 0
      loop do
        offset = input.pos
        record = nil
        case tape_word(input)
        when TAPE_MARK
          return copied if file == index

          file += 1
        when FAILED_READ
          unless tape_word(input) == FAILED_READ
            raise Failed, "the tape image's failed read at offset " \
                          "#{offset} lacks its second word"
          end
          record = "\0".b * RECORD_BYTES
        when RECORD_BYTES
          record = input.read(RECORD_BYTES)
          unless record&.bytesize == RECORD_BYTES && tape_word(input) == RECORD_BYTES
            raise Failed, "the tape image's record at offset #{offset} is " \
                          "cut short or lacks its closing length"
          end
        else
          raise Failed, "the tape image holds a word other than a " \
                        "#{RECORD_BYTES}-byte record, a tape mark or a " \
                        "failed read at offset #{offset}"
        end
        next unless record && file == index

        if copied + record.bytesize > max_bytes
          raise Failed, "the tape file passes #{max_bytes} bytes"
        end

        output.write(record)
        copied += record.bytesize
      end
    end

    # The next 32-bit little-endian word of input.
    def self.tape_word(input)
      offset = input.pos
      word = input.read(4)
      return word.unpack1("V") if word&.bytesize == 4

      raise Failed, "the tape image ends at offset #{offset}, before the " \
                    "tape file it is read for ends"
    end
    private_class_method :tape_word

    # ---- checks of extracted files ---------------------------------------

    # Check that path is a regular file of member's size and SHA-256.
    def self.check_member(path, member)
      stat = File.lstat(path)
      unless stat.file? && stat.size == member.bytes
        raise Failed, "base program #{member.path}: not a regular file of " \
                      "#{member.bytes} bytes"
      end
      return if Digest::SHA256.file(path).hexdigest == member.sha256

      raise Failed, "base program #{member.path}: its SHA-256 is not the " \
                    "recipe's #{member.sha256}"
    rescue Errno::ENOENT
      raise Failed, "base program #{member.path}: not in the runtime file"
    end

    # ---- the layout --------------------------------------------------------

    # Add the base programs, extracted into base_dir and each checked, to
    # the runtime tree at runtime_dir. The base list shares no path with
    # ARC611's tree (research survey section 41); a path both hold is
    # refused, so neither replaces the other.
    def self.add_base_members(base_dir, runtime_dir, members = BASE_MEMBERS)
      members.each do |member|
        check_member(File.join(base_dir, member.path), member)
        target = File.join(runtime_dir, member.path)
        if File.exist?(target) || File.symlink?(target)
          raise Failed, "base program #{member.path} is in the runtime " \
                        "tree too"
        end
      end
      members.each do |member|
        File.rename(File.join(base_dir, member.path),
                    File.join(runtime_dir, member.path))
      end
    end

    # The base-modes file: one line "MODE PATH" for each base program,
    # the mode in octal, which setup.sh applies.
    def self.base_modes(members = BASE_MEMBERS)
      members.map { |member| format("%04o %s\n", member.mode, member.path) }.join
    end

    # Give every file under runtime_dir mode 0755 if it lies in one of
    # PROGRAM_DIRS and 0644 otherwise, and every directory 0755. ARC611
    # stores every member with mode 0777, so the archive's modes say
    # nothing; the exchange disk carries only the executable bit.
    def self.set_runtime_modes(runtime_dir)
      Dir.glob("**/*", File::FNM_DOTMATCH, base: runtime_dir).each do |relative|
        next if File.basename(relative) == "."

        path = File.join(runtime_dir, relative)
        stat = File.lstat(path)
        if stat.directory?
          File.chmod(0o755, path)
        elsif stat.file?
          top = relative.split("/").first
          File.chmod(PROGRAM_DIRS.include?(top) ? 0o755 : 0o644, path)
        else
          raise Failed, "the runtime tree holds #{Cm2fe.shown(relative)}, " \
                        "neither a file nor a directory"
        end
      end
    end

    # Write each guest file of files (GuestConfig::GuestFile) into dir.
    def self.write_guest_files(dir, files)
      Dir.mkdir(dir, 0o755)
      files.each do |file|
        File.binwrite(File.join(dir, file.name), file.contents)
        File.chmod(0o644, File.join(dir, file.name))
      end
    end

    # ---- host tools ---------------------------------------------------------

    # Run program, found on PATH, with args and no shell; its standard
    # output goes to out (a path or File::NULL), its standard error is
    # appended to log. A program that cannot start or exits non-zero
    # raises Failed. The child is killed and reaped if the wait is cut
    # short, by a signal or otherwise.
    def self.run_tool(program, args, log:, out: File::NULL)
      pid = Process.spawn([program, program], *args, in: File::NULL,
                          out: [out, File::WRONLY | File::CREAT | File::TRUNC, 0o600],
                          err: [log, File::WRONLY | File::CREAT | File::APPEND, 0o600])
      _, status = Process.wait2(pid)
      pid = nil
      return if status.success?

      raise Failed, "#{program} #{args.first} failed (#{status}); its " \
                    "diagnostics are in #{File.basename(log)}"
    rescue SystemCallError => e
      raise Failed, "cannot run #{program}: #{Cm2fe.error_text(e)}"
    ensure
      if pid
        Process.kill("KILL", pid)
        Process.wait(pid)
      end
    end
  end
end
