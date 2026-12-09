# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The payload of cm2-mkimage: what its customize step moves into the
# guest on an exchange disk, taken from the three CMSS archives
# (design-frontend.md section 6.9). Every archive is pinned by size and
# SHA-256 before anything here runs, so the host's own unzip, tar and
# gzip read them; this module only names what to take, reads the one
# format no host tool reads (the SIMH tape image), and checks what it
# took against the recipe: each tape file it reads, the base members and
# the Lisp bands by size and SHA-256, the two conf.c blocks by SHA-256.
#
# The payload directory, which cm2-xchg packs whole and the guest
# extracts as /home/cm2-payload:
#
#   setup.sh              the guest-side script (tools/frontend/guest/)
#   kit/                  the driver kit: KIT_MEMBERS, cm_acct.c, and
#                         kern_exit.o.sun4m
#   conf-declarations     the driver's declarations for SunOS's conf.c
#   conf-cdevsw-entry     its character-device entry, renumbered 110
#   base-modes            "MODE PATH" for each base member, PATH under
#                         the runtime tree
#   config/               the guest configuration generator's files
#   cm-runtime-6104/      ARC611's runtime tree with the base programs
#                         added to its bin.sun4/ and etc.sun4/ and the
#                         base headers to its include/
#   cm/                   TMC's /cm tree: tape 1's cm-required and tape
#                         2's cm-optional, each with ARC611's copy over it
#   cm-examples/          tape 1's examples
#   cm-bands/             the four Lisp bands of tape 2, expanded
#
# Host files go into the exchange disk with mode 0755 when executable and
# 0644 otherwise (cm2-xchg), so the layout sets those bits: programs and
# scripts executable, everything else not. setup.sh sets the final modes.
#
# Like every file of the library but files.rb and child.rb, this one
# opens paths only through the file funnels and starts host tools only
# through Child.spawn (design-frontend.md section 10.4).

require "digest"
require_relative "child"
require_relative "files"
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

    # ARC611's copies of TMC's /cm trees, which go over the base
    # release's (cm2-mkimage's lay_out_cm_tree).
    CM_REQUIRED_DIR = "cmss611/extracted/cm-required"
    CM_OPTIONAL_DIR = "cmss611/extracted/cm-optional"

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

    # ---- the base members ---------------------------------------------------

    # One file the recipe takes from an archive member: its path there,
    # the mode it is installed with, its size and its SHA-256.
    BaseMember = Data.define(:path, :mode, :bytes, :sha256)

    # The 41 base programs of design-frontend.md section 6.9's table, which
    # research survey section 41 selects, by their paths in tape 1's
    # runtime file, which are their paths in the runtime tree too.
    BASE_PROGRAMS = [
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

    # The 31 headers of tape 1's runtime file that ARC611's tree lacks,
    # design-frontend.md section 6.9's second table. TMC's tape keeps its
    # headers in include/cm/; ARC611's tree keeps them in include/, which
    # the image links as /usr/include/cm (tree_path), so that
    # <cm/cmfb.h> finds the base release's header as TMC's installer
    # placed it. Their mode is that of the tree's other headers.
    BASE_HEADERS = [
      ["include/cm/attach.h", 0o644, 6_928, "f8d4435b101e79b18cd58b5d294dac04abaefc191fa49c8bf6f706f239673869"],
      ["include/cm/cm_attrfile.h", 0o644, 2_864, "ec5a96817d096ce07b2f2a3a1904b4378a71c1b66309398bfe9ef4fbc2de1cfe"],
      ["include/cm/cm_compat.h", 0o644, 4_664, "0eb31c52c0526ca275d8a33ce117359df2e8b68289c7caf96032686ebf2e7f61"],
      ["include/cm/cm_conf.h", 0o644, 2_061, "57b5a456d8dc2d2145af449801ee80dda6e6e5e2e01b372d6d6f0b9423b3def8"],
      ["include/cm/cm_config.h", 0o644, 10_109, "0396baad17285a36a58687927610f47c8c0381692dfd4e8d8a77cb8480f78dd7"],
      ["include/cm/cm_dir.h", 0o644, 1_915, "c2da322ee5a2b8f35c83412fd160893a108d3c08dbf2be25ac5dea038df2c2d3"],
      ["include/cm/cm_errno.h", 0o644, 13_502, "ab7df8052dd080ba46b1b1f9150bd03f97591f1d5e2a7108e16c436ed9acb489"],
      ["include/cm/cm_file.h", 0o644, 4_163, "ed21b87242087775a867d43f2eeee750036743a762aea3de588e15f8fabeb2c4"],
      ["include/cm/cm_fs.h", 0o644, 1_369, "b5e37c9c7cc4370bd5b42f2d2e17bf6a3b3ba99786313c3520fd5828e17ca0a1"],
      ["include/cm/cm_ioctl.h", 0o644, 2_055, "2c6410d258a2bf5b4a12ed7adaf675c3f3e08a8cdeb94b632d40480d0af303f1"],
      ["include/cm/cm_log.h", 0o644, 9_037, "bcb48d924ee51072066efb1267212adb9ab4d56935dd622aa81900ec6e4666bf"],
      ["include/cm/cm_memory.h", 0o644, 645, "3ed3c46ae57e7a1cbfefe7351faa83e36433bc8e9ca46426930cac969d9ca7d9"],
      ["include/cm/cm_mount.h", 0o644, 1_551, "75902fb0a8a41bb6da159090577658c1e3ca2c76ca46b7dee833751b140616e5"],
      ["include/cm/cm_mtio.h", 0o644, 1_365, "63b09db63ef754dabbbea6b7acd2f76b8801f9ea8813ff1ed1dac590268c5930"],
      ["include/cm/cm_param.h", 0o644, 6_164, "f7bd35ec9865d0f3152a7e3380d7afddc5c5b65de1150af34611d43b08616f6c"],
      ["include/cm/cm_stat.h", 0o644, 3_682, "8c9db6cf264be75557f95556d35d408c592e30fdf3a94bf2215f0e3cc710cb46"],
      ["include/cm/cm-interface.h", 0o644, 5_781, "263b08d3b3476eb75c8b4441177213fb04e23fd3de967d6eb297c5da49ea5bb7"],
      ["include/cm/cmfb.h", 0o644, 13_053, "ad9e67f421524da922644cef94f321043e01f0cc4ecc25099ab26b467d799fd4"],
      ["include/cm/cmfs_in.h", 0o644, 2_329, "8550533fde03c4340773fbce521b3b8cb330994c67e760c73b81db77a3d28218"],
      ["include/cm/cmfs_socket.h", 0o644, 2_164, "e7cc0006a76cb946d882a06790a2db469855cf383a67d7b7fa21968958dd8a0d"],
      ["include/cm/cmfs.h", 0o644, 3_955, "9d8f47747c4bde91faa49eb5772ebb2dac6c5d6c6631eb07d2bc39bd4f3f1cc9"],
      ["include/cm/cmreg.h", 0o644, 11_703, "9bd0107abcf4c6ed01df2249dc22a8ec6e765191dd57f61c913421c2e3612af5"],
      ["include/cm/cmssl-fort-paris.h", 0o644, 3_381, "af24def7c4e4e8a8fd060f15fe841a237aefb8edbb4200d8e5425f58c4751f7f"],
      ["include/cm/cmssltypes.h", 0o644, 2_741, "0f25cc17b9be5d18138cbc5a6cc16cfc967f81600d474742af446b6ee5dd638d"],
      ["include/cm/febi-code.h", 0o644, 2_092, "38a22fbcfee8680377a04809fd3c19621deeda4c7dbf9c1eb6b9945bb12a52f9"],
      ["include/cm/field-decoding.h", 0o644, 3_339, "682cf5de504173168744f166b76329dc5b78211d517d0a06b31ea9b05d6b7a88"],
      ["include/cm/hippi_ioctl.h", 0o644, 4_756, "6c372beed42a7c9945d35d97eaaf899ebeab7180e3ce1a430632014eab9ef41b"],
      ["include/cm/impmacros.h", 0o644, 27_731, "a9a7c3119fe257125644987847327b552de1d8dd57999876701cd33405230bb3"],
      ["include/cm/nexus-code.h", 0o644, 5_060, "75941604b46d88b28da4e85e5eb429f3ec933d717e75239c2fcbc3674fd0b364"],
      ["include/cm/paris-configuration-fort.h", 0o644, 16_325, "7911c690d1515197dac9894f90ee24de10484056078ef7755a0621e0de75e289"],
      ["include/cm/ufb_ioctl.h", 0o644, 1_096, "cce5864bc20bff0ed8e0324c668d7e0512f3ddcbfcd6babb2fe3d01d0fc3cc75"]
    ].map { |path, mode, bytes, sha256| BaseMember.new(path:, mode:, bytes:, sha256:) }.freeze

    BASE_MEMBERS = (BASE_PROGRAMS + BASE_HEADERS).freeze

    # A base member's path in the runtime tree: its path in the runtime
    # file, with the tape's include/cm/ as the tree's include/.
    def self.tree_path(path)
      path.sub(%r{\Ainclude/cm/}, "include/")
    end

    # The four Lisp bands of tape 2's first file, each a compress(1) file
    # PATH.Z in the file's tar archive, by their expanded size and SHA-256
    # (research survey section 17.1). Each is a program.
    BANDS = [
      ["starlisp", 0o755, 43_835_392, "2a3a807b1d3a8545f40c06812ad06639f67b7b574b11d31e2be09ab44f9e30a0"],
      ["starlisp-ts", 0o755, 27_844_608, "c7644da1f3b9ef376d8b78263805949c2b4e0929e097ed720d98529744411f6b"],
      ["starlisp-simulator", 0o755, 9_297_920, "8dbcd2e7f0582efd26b97fbce1ea2d497fea7cc6670efd113574c6e526ba9a2d"],
      ["lisp-paris", 0o755, 32_825_344, "8415911825fe22ca70bfd655f7042249975edd7fdfa19939c403a9881c731941"]
    ].map { |path, mode, bytes, sha256| BaseMember.new(path:, mode:, bytes:, sha256:) }.freeze

    # ---- the tape files -----------------------------------------------------

    # The CMSS 6.1 base release exists only as two SIMH tape images, each
    # a member of ARC61 (research survey sections 11 and 17.1): the
    # image's number, its member and its size.
    TapeImage = Data.define(:number, :member, :bytes)
    TAPE_IMAGES = [
      TapeImage.new(number: 1, member: "cmss61/tape1/cmss61tape1.tap", bytes: 94_537_812),
      TapeImage.new(number: 2, member: "cmss61/tape2/cmss61tape2.tap", bytes: 99_394_992)
    ].freeze

    # A tar archive the recipe reads off a tape image: the name it is
    # written under, its tape and its index there, counted from 0, and
    # its size and SHA-256 once its failed reads are filled with zero
    # bytes (copy_tape_file). Tape 1's file 2 is the runtime file, which
    # holds the base members (research survey section 41); file 3 is TMC's
    # cm-required tree and file 4 its examples, whose destinations TMC's
    # installation guide gives as /cm and /usr/cm/examples. Tape 2's file
    # 1 holds the Lisp bands and file 2 TMC's cm-optional tree, for /cm
    # too. The runtime file lost 17 reads (research survey section 41)
    # and the cm-optional file one, inside CM_OPTIONAL_DAMAGED; the others
    # lost none (measured with copy_tape_file).
    TapeFile = Data.define(:name, :tape, :index, :bytes, :sha256)
    TAPE_FILES = [
      TapeFile.new(name: "runtime-file", tape: 1, index: 2, bytes: 91_090_944,
                   sha256: "7d5ccd2a6531a0c51a483f630914f77598b5a4512cd92aef00e1551d6f1e11ba"),
      TapeFile.new(name: "cm-required", tape: 1, index: 3, bytes: 1_612_800,
                   sha256: "f3074677331f8e26820da632399e1f8a4cf6ee4f3dcdb7e6327aa5a738ac34c7"),
      TapeFile.new(name: "examples", tape: 1, index: 4, bytes: 193_536,
                   sha256: "3d113510a6ccc72bf9278bc6389fdc95d8eca7a4184c8ecb41c25b486cc95870"),
      TapeFile.new(name: "bands", tape: 2, index: 1, bytes: 45_932_544,
                   sha256: "27b9706ba8b6668fd4da0fb060ba4c630e10665d54555b44a2180d4894a0b601"),
      TapeFile.new(name: "cm-optional", tape: 2, index: 2, bytes: 47_351_808,
                   sha256: "4e4dfc370c64c93456f0ab7e75f0c82b60593e189ac32b2ad6d58dc7f563eaf4")
    ].freeze

    # The member of the cm-optional file whose last 72 bytes the failed
    # read replaced with zeros, which research survey section 17.6 found
    # damaged from its byte 1,024; the layout leaves it out, so no zero
    # block reaches the image.
    CM_OPTIONAL_DAMAGED = "utilities/f6102/cm-types.sbin4"

    # ---- the optional packages ------------------------------------------------

    # A file of an archive the recipe reads: its path there, its size and
    # its SHA-256. check_member checks one.
    Member = Data.define(:path, :bytes, :sha256)

    # Bitsavers' zips of TMC's optional tapes hold each tape file as a
    # plain tar archive, a member of the zip's burst directory, named by
    # the file's number on the tape (research survey section 66; each
    # tape's file table is the burst's member 00000). The recipe reads
    # these, each pinned by its size and SHA-256.
    def self.burst(dir, number, bytes, sha256)
      Member.new(path: format("%s/%05d", dir, number), bytes: bytes, sha256: sha256)
    end
    private_class_method :burst

    # C* 6.0.3's tape, in cstar603.zip, by its file table's names.
    CSTAR_FILES = {
      install: burst("cstar603/burst", 1, 129_024, "e881a26ea1ca2b33b6683136e3dc0574bfb51ba978525da412a08b9722703c9c"),
      compiler: burst("cstar603/burst", 2, 1_290_240, "f014726cdfea65fb7d5d01b28515d58c7128359cb64437fffde3717961ce0614"),
      headers: burst("cstar603/burst", 3, 129_024, "21bf7e44d40c7c0a2a751e8b808357c66cd02a368abfc3c2eb300d81bd4999c2"),
      libraries: burst("cstar603/burst", 4, 1_096_704, "d74661b21a4bc06bb81513c40f68c90d9ca1cf159d1f55211fae330bbdbe90b3"),
      manuals: burst("cstar603/burst", 5, 64_512, "f9b58e01f037d9c99fa4937747def8d17fde94aaf00a20318e759bc38e41deda"),
      examples: burst("cstar603/burst", 6, 64_512, "9c4e6e89950a47e9676988f326daa40e7b5b54db941e51b36249fa8583b31e03"),
      contrib: burst("cstar603/burst", 7, 2_128_896, "d66d966659b203db60c533e85980384621b5ff280753fb0a1b8dc000eb51d0d6")
    }.freeze

    # The C* release, its library names' form of it, and where its tree
    # goes in the guest.
    CSTAR_RELEASE = "6.0.3"
    CSTAR_HOME = "/home/cs"

    # The driver template of the installation file, cs-template, and the
    # values TMC's installation database gives its symbols, each a
    # literal $NAME the installer replaces everywhere in the file:
    # the compiler and the C* library and headers in the tree, the Paris
    # library and the Prism library in /usr/local/lib, where the runtime's
    # and Prism's links are, and the CM headers under /usr/include, whose
    # cm/ is the runtime's include/.
    CSTAR_TEMPLATE = Member.new(
      path: "cs-template", bytes: 16_190,
      sha256: "a0f2cecc97330ad02347a4ed988030d4a400452be66b049aa72cc25cb569b198"
    )
    CSTAR_SYMBOLS = {
      "$COMPILER_SYM" => "#{CSTAR_HOME}/bin/cstar",
      "$CSRTDIR_SYM" => "#{CSTAR_HOME}/lib",
      "$PARISDIR_SYM" => "/usr/local/lib",
      "$CSRT_SYM" => "csrt",
      "$PARIS_SYM" => "paris",
      "$CSTARH_SYM" => "#{CSTAR_HOME}/include/cs",
      "$PARISH_SYM" => "/usr/include",
      "$ARCH_SYM" => "sun4",
      "$PRISMDIR_SYM" => "/usr/local/lib",
      "$CSVERSION_SYM" => CSTAR_RELEASE
    }.freeze

    # The release's notes, in the installation file.
    CSTAR_NOTES = %W[cstar-#{CSTAR_RELEASE}.bugupdate
                     cstar-#{CSTAR_RELEASE}.releasenotes].freeze

    # The header file's symbolic links, by their paths in it and their
    # targets: the extraction leaves them out, since the payload holds
    # files and directories only, and setup.sh makes them.
    CSTAR_HEADER_LINKS = [
      ["math.h.orig", "/usr/include/math.h"],
      ["memory.h.orig", "/usr/include/memory.h"],
      ["string.h.orig", "/usr/include/string.h"],
      ["strings.h", "string.h"],
      ["stdlib.h.orig", "/usr/include/stdlib.h"]
    ].map { |name, target| ["cs/#{CSTAR_RELEASE}/#{name}", target] }.freeze

    # Graphics 2.0's tape, in graphics20.zip, read twice by Bitsavers;
    # burst2 is the second read's. Its file 2 is the runtime,
    # cm-viz-rts-2005. Its tar archive is whole up to byte 6,964,224,
    # where the header of bin.sun4/cmdisplay2tiff starts; that program is
    # cut short and what follows it is not a tar archive (research
    # survey section 66; measured with tar). The recipe takes the whole
    # part, ended by the two zero records that end a tar archive, and
    # from it the members of GRAPHICS_MEMBERS.
    GRAPHICS_RUNTIME = Member.new(
      path: "graphics20/burst2/00002", bytes: 10_632_704,
      sha256: "3b0a79c22303182ba585650931f0b6c9a2048e042a5bcc8b1a5ff2de9a32be9d"
    )
    GRAPHICS_RUNTIME_WHOLE_BYTES = 6_964_224
    GRAPHICS_NAME = "cm-viz-rts-2005"
    GRAPHICS_HOME = "/home/#{GRAPHICS_NAME}"

    # Every member of the whole part but two manual pages: that of
    # cmdisplay2tiff, which the image lacks, and that of tiff2cmdisplay,
    # which the tape does not hold. The include/cm/ headers go into the
    # runtime tree's include/ (cm2-mkimage's lay_out_graphics).
    GRAPHICS_HEADERS = %w[cmsr-cs.h cmsr-draw-cmf.h cmsr-draw-cs.h cmsr-draw-fort.h
                          cmsr-draw.h cmsr-errno.h cmsr-math-cmf.h cmsr-math-cs.h
                          cmsr-math-fort.h cmsr-math.h cmsr-shared.h cmsr.h
                          cmtiff-cmf.h cmtiff-cs.h cmtiff-fort.h cmtiff.h
                          display-cmf.h display-cs.h display-fort.h
                          display.h].map { |name| "include/cm/#{name}" }.freeze
    GRAPHICS_MEMBERS = [
      *%w[libcmsr-cs.a libcmsr.a libX11.a libtiff.a].map { |name| "lib.sun4/#{name}" },
      *GRAPHICS_HEADERS,
      *%w[machdep.h prototypes.h t4.h tif_fax3.h tiff.h tiffcompat.h tiffio.h
          tiffioP.h].map { |name| "include/tiff/#{name}" },
      *%w[X.h Xlib.h Xutil.h].map { |name| "include/X11/#{name}" },
      *%w[cmdisplay-cbars.l cmdisplay-grid.l mouse-pan-and-zoom.l].map { |name| "man/#{name}" },
      *%w[cmdisplay-grid cmdisplay-cbars mouse-pan-and-zoom].map { |name| "bin.sun4/#{name}" }
    ].freeze

    # Prism 1.2's tape, in prism12.zip, by its file table's names.
    PRISM_FILES = {
      install: burst("prism12/burst", 1, 129_024, "11062ffbc75178d98b7deb49d77765f8bf8d3a6e0b6a85faa6694e50f07f434b"),
      driver: burst("prism12/burst", 2, 64_512, "8907cd28b7f742a6e42b02b3241de51b5fc7931e2cf2dc428384b53a280bc608"),
      support: burst("prism12/burst", 3, 8_128_512, "f2f25c51b9d01210a1034cccc752e80ac12445af150323c03947e37cecaf2a4d"),
      library: burst("prism12/burst", 4, 193_536, "78a4f0622009fa8f257536ac7da9d9439ca4182dd2ca78bfbdc27c2212da978c"),
      man_pages: burst("prism12/burst", 5, 64_512, "115c564b43b9040b10ff0b977f165c1b85754a439a8d9688a252be773fbd42e9"),
      examples: burst("prism12/burst", 6, 64_512, "e79a7b58c536a42c54d24157323604dfe43a7f6bdd36cc47a82d893d088ddfd9")
    }.freeze

    PRISM_RELEASE = "1.2"
    PRISM_HOME = "/home/prism"

    # The driver file's template, prism, and the values TMC's
    # installation database gives its symbols: the default release, the
    # support directory's path less the release, and the X library
    # directory. For the last the image takes /usr/local/lib/X11R4, the
    # directory whose XKeysymDB and error databases the X library built
    # into prism.exe names (*inference*, from the program's strings), so
    # that the keysym database the installer adds there is the one Prism
    # reads.
    PRISM_TEMPLATE = Member.new(
      path: "prism", bytes: 722,
      sha256: "698a9edd4e757c21dcb3cb2e8d368ad30fa9f9845d06ac7d3ee94291cecf4e28"
    )
    PRISM_X_DIR = "/usr/local/lib/X11R4"
    PRISM_SYMBOLS = {
      "$PRISM_DEFAULT_SYM" => PRISM_RELEASE,
      "$PRISM_DIR_SYM" => "#{PRISM_HOME}/prism_dir",
      "$X_DIR_SYM" => PRISM_X_DIR
    }.freeze
    PRISM_NOTES = %W[prism-#{PRISM_RELEASE}.bugupdate
                     prism-#{PRISM_RELEASE}.releasenotes].freeze

    # The support directory's name, the tape's, which the driver forms
    # from $PRISM_DIR_SYM and $PRISM_DEFAULT_SYM above.
    PRISM_SUPPORT_DIR = "prism_dir#{PRISM_RELEASE}"

    # Prism's resource file in its support directory, as its tape holds
    # it, and the one resource the image changes there: the help
    # directory, where prism.exe reads its help database, helpfile.sde
    # (measured: with the resource as shipped, Prism's message at start
    # names that file in TMC's own /proj/sde/doc/help). TMC's installer
    # sets it to help/ of the installed support directory [prism12
    # database 1.2, "customize the Prism app-defaults file"], as this
    # does. The installer's other edits of the file are not made
    # (design-frontend.md section 6.9).
    PRISM_RESOURCES = Member.new(
      path: "#{PRISM_SUPPORT_DIR}/app-defaults/Prism", bytes: 5_894,
      sha256: "6e12a5745a1915057209df551bb4c75241ce01dd817cdcf3248440ced25744bd"
    )
    PRISM_HELP_RESOURCE = "Prism.helpDir"
    PRISM_HELP_DIR = "#{PRISM_HOME}/#{PRISM_SUPPORT_DIR}/help"

    # The third-party programs (design-frontend.md section 6.9): the
    # directory under EXAMPLES_HOME of each, by the name of its optional
    # medium in the media table (media.rb). A program's files go, as their
    # author published them, into its directory: a file under its
    # published name, an archive (EXAMPLE_ARCHIVES) extracted. Nothing is
    # built.
    EXAMPLES_HOME = "/home/examples"
    EXAMPLES = {
      "anu-ex1" => "anu-cstar", "anu-ex2" => "anu-cstar",
      "anu-ex3" => "anu-cstar", "anu-ex8" => "anu-cstar",
      "uic-primes" => "uic-primes", "uic-primes-out" => "uic-primes",
      "paragenesis" => "paragenesis",
      "starsim" => "starsim", "starlisp-ts-guide" => "starsim",
      "starlisp-tutorial" => "starlisp-tutorial",
      "nesl" => "nesl"
    }.freeze
    # The published names of a tar archive compressed with gzip end so.
    EXAMPLE_ARCHIVES = %w[.tgz .tar.gz].freeze

    # The largest read copy_tar_head makes at once.
    COPY_CHUNK = 1 << 20

    # Copy the first bytes bytes of the tar archive at input, a regular
    # file of at most max_bytes that must hold that many, to output, a new
    # file, and end the copy with the two zero records that end a tar
    # archive.
    def self.copy_tar_head(input, output, bytes, max_bytes:)
      Files.open_input(input, max_bytes: max_bytes, nofollow: true) do |from, _|
        Files.create_exclusive(output) do |to|
          copied = 0
          while copied < bytes
            chunk = from.read([bytes - copied, COPY_CHUNK].min) or break
            to.write(chunk)
            copied += chunk.bytesize
          end
          if copied != bytes
            raise Failed, "#{Cm2fe.shown_path(File.basename(input))} holds fewer " \
                          "than #{bytes} bytes"
          end

          to.write("\0".b * (2 * RECORD_BYTES))
        end
      end
    rescue Files::Refused => e
      raise Failed, e.message
    end

    # The payload file package-dirs: one line naming, for setup.sh, where
    # C*, CM Graphics and Prism go and Prism's X library directory, the
    # paths the drivers' templates are filled with, so that the two never
    # differ, and where the third-party programs go.
    def self.package_dirs
      "#{CSTAR_HOME} #{GRAPHICS_HOME} #{PRISM_HOME} #{PRISM_X_DIR} #{EXAMPLES_HOME}\n"
    end

    # text with each symbol of symbols, a literal string, replaced by its
    # value wherever it occurs, as TMC's installers edit a template. A
    # symbol the text lacks raises Failed, so a template that is not the
    # recipe's is never half filled.
    def self.fill_template(text, symbols)
      symbols.reduce(text) do |filled, (symbol, value)|
        raise Failed, "the template lacks #{symbol}" unless filled.include?(symbol)

        filled.gsub(symbol) { value }
      end
    end

    # text, an X resource file, with the line that sets the resource name
    # replaced by "name: value", the line TMC's installers write. The
    # file must have exactly one line that starts with "name:", or
    # Failed is raised. (*Labelled choice:* the installers' sed replaces
    # every line that starts with the name, colon or not; requiring the
    # colon and one line is stricter, and on the pinned file the two
    # replace the same line.)
    def self.set_resource(text, name, value)
      lines = text.lines
      setting = lines.each_index.select { |index| lines[index].start_with?("#{name}:") }
      unless setting.size == 1
        raise Failed, "the resource file sets #{name} on #{setting.size} lines, not 1"
      end

      lines[setting.first] = "#{name}: #{value}\n"
      lines.join
    end

    # ---- the SIMH tape image ----------------------------------------------

    # A SIMH tape image is a sequence of 32-bit little-endian words. Both
    # tapes hold exactly three kinds of item (research survey sections 11
    # and 41; tape 2 measured with copy_tape_file): a data record, the
    # word 512, 512 bytes and the word 512 again; a tape mark, the word 0,
    # which ends a tape file; and a failed read, the word 0x0000FFFF twice
    # with no data between, which stands for 512 bytes the reading lost.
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

    # Check that path is a regular file, not a symbolic link, of member's
    # size and SHA-256, hashing the descriptor whose size was checked;
    # source names where it came from, for a diagnostic.
    def self.check_member(path, member, source)
      sha256 = Files.open_input(path, max_bytes: member.bytes,
                                      nofollow: true) do |file, stat|
        unless stat.size == member.bytes
          raise Failed, wrong_member(member, source)
        end

        Files.sha256_open(file, path, max_bytes: member.bytes,
                                      interrupt: -> {}).first
      end
      return if sha256 == member.sha256

      raise Failed, "#{member.path} of #{source}: its SHA-256 is not the " \
                    "recipe's #{member.sha256}"
    rescue Files::Refused => e
      raise Failed, refused_member(member, source, e.open_error)
    end

    # Why check_member refused member when the funnel did: a missing
    # file, a symbolic link (ELOOP under O_NOFOLLOW), a file that is not
    # regular or is too long, or another error of the open.
    def self.refused_member(member, source, open_error)
      case open_error
      when Errno::ENOENT
        "#{member.path} of #{source}: missing"
      when nil, Errno::ELOOP
        wrong_member(member, source)
      else
        "#{member.path} of #{source}: cannot open: " \
          "#{Cm2fe.error_text(open_error)}"
      end
    end
    private_class_method :refused_member

    def self.wrong_member(member, source)
      "#{member.path} of #{source}: not a regular file of #{member.bytes} bytes"
    end
    private_class_method :wrong_member

    # ---- the layout --------------------------------------------------------

    # Add the base members, extracted from the runtime file into base_dir
    # and each checked, to the runtime tree at runtime_dir, each at its
    # tree_path. The base list shares no path with ARC611's tree (research
    # survey section 41); a path both hold is refused, so neither replaces
    # the other.
    def self.add_base_members(base_dir, runtime_dir, members = BASE_MEMBERS)
      members.each do |member|
        check_member(File.join(base_dir, member.path), member,
                     "tape 1's runtime file")
        target = File.join(runtime_dir, tree_path(member.path))
        if File.exist?(target) || File.symlink?(target)
          raise Failed, "base member #{member.path} is in the runtime " \
                        "tree too"
        end
      end
      members.each do |member|
        File.rename(File.join(base_dir, member.path),
                    File.join(runtime_dir, tree_path(member.path)))
      end
    end

    # A file or directory to move into the payload: its path, the path it
    # moves to, and that path as a diagnostic names it.
    Move = Data.define(:from, :to, :shown_name)

    # Move each Move of moves to its target, a path that must not exist.
    # Every target is checked before anything moves, so a clash moves
    # nothing and nothing replaces anything.
    def self.move_new_files(moves)
      moves.each do |move|
        if File.exist?(move.to) || File.symlink?(move.to)
          raise Failed, "#{Cm2fe.shown(move.shown_name)} is in the payload already"
        end
      end
      moves.each { |move| File.rename(move.from, move.to) }
    end

    # The base-modes file: one line "MODE PATH" for each base member, the
    # mode in octal and the path in the runtime tree, which setup.sh
    # applies.
    def self.base_modes(members = BASE_MEMBERS)
      members.map do |member|
        format("%04o %s\n", member.mode, tree_path(member.path))
      end.join
    end

    # Give every directory of the tree at dir, dir included, mode 0755,
    # and every file mode 0755 if it lies in one of program_dirs, named
    # by the first component of its path in the tree, or, with
    # keep_executable, if its owner may execute it, and 0644 otherwise.
    # ARC611's modes say nothing the image keeps, since it stores every
    # member with mode 0777; the tapes store their sources read-only, and
    # the exchange disk carries only the executable bit, which the
    # optional tapes set on their programs alone (keep_executable).
    # Writable directories also let merge_tree move what they hold. The
    # tree is walked with a list of the directories still to visit, not
    # by recursion, so the archive's depth cannot exhaust the stack; a
    # directory gets its mode before it is listed. Anything but a file or
    # a directory is refused.
    def self.set_tree_modes(dir, program_dirs = [], keep_executable: false)
      File.chmod(0o755, dir)
      each_entry(dir) do |components, stat|
        if stat.directory?
          File.chmod(0o755, File.join(dir, *components))
          next :descend
        end
        program = program_dirs.include?(components.first) ||
                  (keep_executable && stat.mode.anybits?(0o100))
        File.chmod(program ? 0o755 : 0o644, File.join(dir, *components))
        :skip
      end
    end

    # Move everything in the tree at from into the tree at into, in
    # place of a file of the same path: a directory into holds already is
    # merged, any other entry renamed into place, a whole directory at a
    # time, so nothing is copied. Both must be on one file system.
    # Anything but a file or a directory is refused, and so is a file in
    # a directory's place or the other way round.
    def self.merge_tree(from, into)
      each_entry(from) do |components, stat|
        target = File.join(into, *components)
        target_stat = begin
          File.lstat(target)
        rescue Errno::ENOENT
          nil
        end
        next :descend if stat.directory? && target_stat&.directory?

        if target_stat && !(stat.file? && target_stat.file?)
          raise Failed, "#{Cm2fe.shown(components.join('/'))}: a file and a " \
                        "directory of the same path"
        end
        File.rename(File.join(from, *components), target)
        :skip
      end
    end

    # Yield the path's components and the File::Stat (lstat) of each
    # entry of the tree at dir, dotfiles included, parents first; the
    # block returns :descend to visit a directory's entries and :skip
    # not to. Anything but a file or a directory raises Failed. A
    # directory is listed only once the block has returned for it.
    def self.each_entry(dir)
      pending = [[]] # each directory to visit, as its path's components
      until pending.empty?
        directory = pending.pop
        Dir.children(File.join(dir, *directory)).each do |name|
          components = directory + [name]
          stat = File.lstat(File.join(dir, *components))
          unless stat.directory? || stat.file?
            raise Failed, "the tree holds #{Cm2fe.shown(components.join('/'))}, " \
                          "neither a file nor a directory"
          end
          pending << components if yield(components, stat) == :descend && stat.directory?
        end
      end
    end
    private_class_method :each_entry

    # Write each guest file of files (GuestConfig::GuestFile) into dir,
    # a new directory, each a new file of mode 0644, set after the write
    # since the umask may narrow it at the create.
    def self.write_guest_files(dir, files)
      Dir.mkdir(dir, 0o755)
      files.each do |file|
        path = File.join(dir, file.name)
        Files.create_exclusive(path, mode: 0o644) do |written|
          written.write(file.contents)
        end
        File.chmod(0o644, path)
      end
    end

    # ---- host tools ---------------------------------------------------------

    # Run program, found on PATH, with args and no shell, by Child.spawn,
    # in this tool's process group, so a signal from the terminal reaches
    # it too. Its standard input is /dev/null; its standard output goes to
    # out, File::NULL or a new file created by Files.create_exclusive;
    # its standard error is appended to log, File::NULL or a file opened
    # by Files.open_append. A program that cannot start or exits non-zero,
    # and an output or log the funnels refuse, raise Failed. The child is
    # killed and reaped if the wait is cut short, by a signal or
    # otherwise.
    def self.run_tool(program, args, log:, out: File::NULL)
      with_appended_log(log) do |log_target|
        with_new_output(out) do |out_target|
          status = spawn_and_wait(program, args,
                                  { 0 => [File::NULL, File::RDONLY],
                                    1 => out_target, 2 => log_target })
          return if status.success?

          raise Failed, "#{Cm2fe.shown_path(program)} " \
                        "#{Cm2fe.shown_path(args.first.to_s)} failed " \
                        "(#{status}); its diagnostics are in " \
                        "#{Cm2fe.shown_path(File.basename(log))}"
        end
      end
    end

    # Yield the target of a host tool's standard error: File::NULL as
    # Child.spawn takes it, or log opened by Files.open_append, closed
    # once the block ends.
    def self.with_appended_log(log, &block)
      return yield [File::NULL, File::WRONLY] if log == File::NULL

      file =
        begin
          Files.open_append(log)
        rescue Files::Refused => e
          raise Failed, e.message
        end
      yield_and_close(file, &block)
    end
    private_class_method :with_appended_log

    # Yield the target of a host tool's standard output: File::NULL as
    # Child.spawn takes it, or out, a new file Files.create_exclusive
    # makes, closed once the block ends.
    def self.with_new_output(out, &block)
      return yield [File::NULL, File::WRONLY] if out == File::NULL

      file =
        begin
          Files.create_exclusive(out)
        rescue SystemCallError => e
          raise Failed, "cannot create #{Cm2fe.shown_path(out)}: " \
                        "#{Cm2fe.error_text(e)}"
        end
      yield_and_close(file, &block)
    end
    private_class_method :with_new_output

    def self.yield_and_close(file)
      yield file
    ensure
      file.close
    end
    private_class_method :yield_and_close

    # Spawn program with redirects and wait for it; returns its status.
    # A wait cut short, by a signal or otherwise, kills and reaps the
    # child (Child.end_child).
    def self.spawn_and_wait(program, args, redirects)
      pid = Child.spawn(program, args, redirects: redirects, pgroup: false)
      _, status = Process.waitpid2(pid)
      pid = nil
      status
    rescue SystemCallError => e
      raise Failed, "cannot run #{Cm2fe.shown_path(program)}: " \
                    "#{Cm2fe.error_text(e)}"
    ensure
      Child.end_child(pid) if pid
    end
    private_class_method :spawn_and_wait
  end
end
