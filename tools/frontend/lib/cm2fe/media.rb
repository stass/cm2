# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The media of the guest image: the one list of the files cm2-mkimage
# builds the image from and cm2-fetch downloads (design-frontend.md
# section 6.9). Each medium is pinned by its size and SHA-256; its file
# name and address only say where it is published and under which name
# cm2-fetch stores it, and cm2-mkimage identifies a file by its bytes
# alone.

require_relative "payload"

module Cm2fe
  module Media
    # One medium: its name in cm2-mkimage's work directory and build-info;
    # the file name cm2-fetch stores it under; what it is, and what the
    # image gains from it; its size in bytes and SHA-256; whether the
    # build needs it, or leaves out what it installs when it is missing;
    # the address it is downloaded from; and the SHA-256s of known other
    # copies of its size, each with the reason it is refused.
    Medium = Data.define(:name, :file, :what, :installs, :bytes, :sha256,
                         :required, :url, :known_bad) do
      # Why a file of this medium's size is not this medium, given its
      # SHA-256: the reason a known other copy is refused, or the two
      # hashes.
      def unmatched_text(other_sha256)
        known_bad.fetch(other_sha256) do
          "#{bytes} bytes, the size of #{what}, but SHA-256 " \
            "#{other_sha256}, not its #{sha256}"
        end
      end
    end

    # The optional medium of the third-party program file named name
    # (Payload::EXAMPLES): what it is, and the file name, size and
    # SHA-256 its author publishes it with at url.
    def self.example_medium(name:, what:, file:, bytes:, sha256:, url:)
      dir = File.join(Payload::EXAMPLES_HOME, Payload::EXAMPLES.fetch(name))
      Medium.new(name: name, file: file, what: what,
                 installs: "#{what}, in #{dir}", bytes: bytes, sha256: sha256,
                 required: false, url: url, known_bad: {})
    end
    private_class_method :example_medium

    # Where the media are published. The CD is a file of the Internet
    # Archive's item solaris112sparc, whose metadata
    # (https://archive.org/metadata/solaris112sparc) names it. The CMSS
    # archives and the optional tapes come from Bitsavers'
    # bits/ThinkingMachines/CM2/ (research survey sections 1, 12 and 66)
    # through its mirror at trailing-edge.com, which serves the same
    # files; bitsavers.org refuses automated fetches. The third-party
    # programs (research survey section 66 names each file this table
    # pins): ANU's exercises in a GitHub repository, at the pinned
    # commit; UIC's sieve on its author's course pages; the rest in CMU's
    # AI repository and SCANDAL project.
    INTERNET_ARCHIVE_CD = "https://archive.org/download/solaris112sparc/" \
                          "Solaris%201.1.2%20SPARC%20%28704-4662-10%29" \
                          "%28Sun%20Microsystems%2C%20Inc.%29" \
                          "%28November%201994%29.iso"
    BITSAVERS = "https://bitsavers.trailing-edge.com/bits/ThinkingMachines/CM2"
    ANU_EXERCISES = "https://raw.githubusercontent.com/autcrock/ConnectionMachine2Exercises/" \
                    "3894c1a7eaba5bafa2cea624ded3ceeba6608ba6"
    UIC_PAGES = "https://homepages.math.uic.edu/~hanson"
    CMU_AI = "https://www.cs.cmu.edu/afs/cs/project/ai-repository/ai"
    CMU_STARLISP = "#{CMU_AI}/lang/lisp/impl/starlisp"
    CMU_NESL = "https://www.cs.cmu.edu/afs/cs.cmu.edu/project/scandal/public/code/nesl"

    # The media. The CD's hashes are research survey section 10's; the
    # CMSS archives' are those of microcode-provenance.md's archive table
    # (research survey sections 11 and 12); the optional tapes' are
    # historical/archive/tmc-more/SOURCE.txt's (research survey section
    # 66); the third-party files' are those historical/sources records
    # for them. No two media have one size, so a file's size names the
    # one medium it can be.
    MEDIA = [
      Medium.new(
        name: "sunos-cd", file: "solaris112sparc.iso",
        what: "the SunOS 4.1.4 CD image, the Internet Archive dump",
        installs: "SunOS 4.1.4",
        bytes: 329_297_920,
        sha256: "559c8455918029ffdaaf9890caf9f791c3a3604d2f2158793751b770593c0a3c",
        required: true, url: INTERNET_ARCHIVE_CD,
        known_bad: {
          "7b9b092a63bf5dde9f09eea25614c6da58e5c065758a8c24b96be1574bcaa0c8" =>
            "is the WinWorld image of the SunOS 4.1.4 CD, which lost 139 " \
            "sectors: its Versatec category does not extract and no sun4m " \
            "kernel links (research survey section 10); use the Internet " \
            "Archive dump"
        }
      ),
      Medium.new(
        name: "cmss61", file: "cmss61.zip", what: "the CMSS 6.1 base tapes",
        installs: "the base release's programs and headers, the Lisp bands " \
                  "and TMC's /cm tree and examples",
        bytes: 296_751_809,
        sha256: "ddf21d8b1671fbb4735a88f1bc3411e9cf019be00808cd6e8247e8c63ea7739a",
        required: true, url: "#{BITSAVERS}/cmss61.zip", known_bad: {}
      ),
      Medium.new(
        name: "cmss611", file: "cmss611.zip", what: "CMOST 6.1.1",
        installs: "the runtime and its updates to the /cm tree",
        bytes: 60_615_199,
        sha256: "85ca0e104342fcacda988acad8a2625997ddd231223b2534671c715cee9553f1",
        required: true, url: "#{BITSAVERS}/cmss611.zip", known_bad: {}
      ),
      Medium.new(
        name: "cmss612", file: "cmss612.zip", what: "the CMOST 6.1.2 tape",
        installs: "the CM driver",
        bytes: 124_283_886,
        sha256: "bdd2e67f227938a89426c84011eb501a4f78b9e453b062d85f43b3b9af71ab54",
        required: true, url: "#{BITSAVERS}/cmss612.zip", known_bad: {}
      ),
      Medium.new(
        name: "cstar603", file: "cstar603.zip", what: "the C* 6.0.3 tape",
        installs: "C* 6.0.3",
        bytes: 2_615_366,
        sha256: "97de0fa62ecda96ad2d5751ad8a80a19031a9e1b501d5469b108a887c7710044",
        required: false, url: "#{BITSAVERS}/cstar603.zip", known_bad: {}
      ),
      Medium.new(
        name: "graphics20", file: "graphics20.zip", what: "the CM Graphics 2.0 tape",
        installs: "CM Graphics 2.0: the CMSR library and the cmdisplay programs",
        bytes: 18_754_737,
        sha256: "5004d0636ba03ab6e376accb9e79be65a7d36876aeca033959149a8cba1f430b",
        required: false, url: "#{BITSAVERS}/graphics20.zip", known_bad: {}
      ),
      Medium.new(
        name: "prism12", file: "prism12.zip", what: "the Prism 1.2 tape",
        installs: "Prism 1.2",
        bytes: 7_875_701,
        sha256: "13e65cfbace1d3bed20be26f144eca11a5a12d184162125587963b60b7a447e9",
        required: false, url: "#{BITSAVERS}/prism12.zip", known_bad: {}
      ),
      example_medium(name: "anu-ex1", what: "ANU's C* exercise 1",
                     file: "EX1.CSTAR", bytes: 703,
                     sha256: "8a1f9b56380a8380242c66b72dbf83c07ff6b3f49ef676e27f04df2b254da144",
                     url: "#{ANU_EXERCISES}/EX1.CSTAR"),
      example_medium(name: "anu-ex2", what: "ANU's C* exercise 2",
                     file: "EX2.CSTAR", bytes: 488,
                     sha256: "161aa6af86163bd9a4a550e41e981e5506e90eca1372e6fdc1f7e64a62e403f4",
                     url: "#{ANU_EXERCISES}/EX2.CSTAR"),
      example_medium(name: "anu-ex3", what: "ANU's C* exercise 3",
                     file: "EX3.CSTAR", bytes: 899,
                     sha256: "a0a5ef3ecc3e76724d959514c3101bc74aba46d88c00a6d030eab36eaf21dd61",
                     url: "#{ANU_EXERCISES}/EX3.CSTAR"),
      example_medium(name: "anu-ex8", what: "ANU's C* exercise 8",
                     file: "EX8.CSTAR", bytes: 1_603,
                     sha256: "4e5b29c91bae5663f97edd52486466a9709ba4cf42846389779bd3f67b239172",
                     url: "#{ANU_EXERCISES}/EX8.CSTAR"),
      example_medium(name: "uic-primes", what: "UIC's C* prime sieve",
                     file: "primes.cs", bytes: 1_994,
                     sha256: "82710249b8720e53874b994ea429b2959fdaa9675a2c7103c16a9440fe57b636",
                     url: "#{UIC_PAGES}/primes.cs"),
      example_medium(name: "uic-primes-out", what: "UIC's C* prime sieve's output on a CM-5",
                     file: "primes-cs.out", bytes: 1_714,
                     sha256: "01eb18ad27234fb8eec5f2b5fb8dcaa51c1cf8ac424f98b321d5a776444b5959",
                     url: "#{UIC_PAGES}/primes-cs.out"),
      example_medium(name: "paragenesis", what: "PARAGENESIS, a genetic algorithm in C*",
                     file: "paragene.tgz", bytes: 76_732,
                     sha256: "a5671aacd6f5884c38d82d71143ddbfe458a1d0822b480fc98c06150a54b7129",
                     url: "#{CMU_AI}/areas/genetic/ga/systems/paragene/paragene.tgz"),
      example_medium(name: "starsim", what: "TMC's *Lisp simulator F19 with its examples",
                     file: "starsim.tgz", bytes: 343_334,
                     sha256: "0f87d791ab1ca5e9b007692a0ed30d593f87764aeef50d9645a0cf06871c5f61",
                     url: "#{CMU_STARLISP}/starsim.tgz"),
      example_medium(name: "starlisp-ts-guide", what: "TMC's *Lisp Timesharing User's Guide",
                     file: "usrguide.txt", bytes: 9_799,
                     sha256: "77c9cd30481b6f6b93a572faf212b9a42660053994e83d827d55848052bec632",
                     url: "#{CMU_STARLISP}/usrguide.txt"),
      example_medium(name: "starlisp-tutorial", what: "ANU's CM-5 *Lisp tutorial",
                     file: "tutorial.tgz", bytes: 101_626,
                     sha256: "1233069de11d3ae67d9a01dd19125ec16f7f1c66492e61133ae1b897f252d381",
                     url: "#{CMU_STARLISP}/tutorial/tutorial.tgz"),
      example_medium(name: "nesl", what: "NESL 3.1 with CVL, its vector library, in sources",
                     file: "nesl.tar.gz", bytes: 623_511,
                     sha256: "713f50c877151732ac2cfc2f85035657fdd9bd2d91ca3ecba4544f8eb4aa6895",
                     url: "#{CMU_NESL}/nesl.tar.gz")
    ].freeze
  end
end
