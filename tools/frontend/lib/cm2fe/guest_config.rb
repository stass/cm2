# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The guest configuration generator: the files that tell the SunOS guest
# which machine it drives, its host name, and the addresses of its
# Ethernet interface on the guest network. The image builder installs
# them; cm2-launcher image-seal and every launch regenerate them in memory and
# hash them, and a launch boots an image only when that hash equals the
# one its manifest records, so the guest and the model agree.
#
# The files, in name order, which is the order the hash takes them in:
#
#   cm-base-system-config-6104  the CM base system configuration: a
#                               C-shell script header, then one
#                               "KEY = value" entry per line
#   configuration.lisp          the machine description that
#                               cm-update-config compiles
#   hostname                    the guest's host name and a line feed,
#                               which the builder also installs as
#                               /etc/hostname.le0
#   hosts                       /etc/hosts: the loopback line, the guest's
#                               address on the guest network with its
#                               host name, and the host's, named "host"
#   kernel-config               the kernel configuration's "device cmU"
#                               lines, one per FEBI unit
#   netmasks                    /etc/netmasks: network 10's mask, which
#                               puts le0 on the guest network
#   units                       "cmU", one line per FEBI unit, the units
#                               MAKEDEV.cm makes device nodes for
#
# The network files are the same for every run, with the guest network
# or without it: the generator takes no input from a run's flags, so one
# image serves both kinds of run, and every boot brings le0 up at
# GUEST_ADDRESS without waiting for RARP.
#
# Generation has two stages.
#
# - translate reads the machine's settings, as cm2-emu config prints them,
#   through KEYS, a table with one entry for every configuration key. An
#   entry either translates its key's value into values the guest's
#   software reads (a clock keyword, a memory size in K bits, a VME space
#   name) or states why no guest file shows the key. combine then derives
#   the values that need two keys: the processors per sequencer, and each
#   FEBI unit's address and vector. Refused are a key the table lacks, a
#   value an entry cannot map, a pair of values combine cannot map,
#   settings that lack a key of the table or give one twice, and a host
#   name the files cannot hold. So a key the machine's configuration gains
#   is refused until an entry is written for it; nothing ignores a key by
#   omission. This is the only stage that reads the settings and the only
#   one that refuses.
# - Each formatter writes one file from the GuestMachine alone, so a value
#   that several files show has a single translation. GuestMachine is a
#   Data class, which cannot be built with a field missing, so no
#   formatter can meet a value no entry gave.
#
# The formats are those the CMSS 6.1.04 programs read (manual 16.6;
# research survey 35), that of the driver's own kernel configuration
# entry [ARC611 sys/cm.config.sun4], and SunOS's hosts(5) and netmasks(5)
# [SUNOS414-CD]. A file holds only what its format needs, with no
# comment, so no wording can change the hash.

require "digest"
require_relative "config"
require_relative "shown"

module Cm2fe
  module GuestConfig
    # Settings or a host name the generator cannot translate. The message
    # names the key and its value, escaped.
    class Refused < StandardError
    end

    # One generated file: its name, without "/", and its ASCII text.
    GuestFile = Struct.new(:name, :contents)

    # Every generated file, in byte order of the names, and the
    # guest-configuration hash over them.
    GuestFiles = Struct.new(:files, :sha256, keyword_init: true)

    # One FEBI unit as the guest's kernel sees it: its unit number, the
    # A24 address of its register block and its interrupt vector.
    FebiUnit = Data.define(:number, :csr, :vector)

    # The framebuffer as the machine description's :io-list names it: the
    # backplane it sits in and its I/O board number.
    Framebuffer = Data.define(:backplane, :io_board)

    # The machine in the guest's terms: every value a file shows, in the
    # form that file's reader takes.
    GuestMachine = Data.define(
      :impass_machine_type,      # IMPASS-MACHINE-TYPE
      :model_property,           # the property that names the model
      :control_store_words,      # :ucc-cs-size
      :clock_keyword,            # :clock-speed
      :sequencers,               # on Nexus ports 0 to sequencers - 1
      :processors_per_sequencer, # each present position of :sizes
      :memory_k,                 # :cm-memory-size-k
      :fpu_keyword,              # :fpu-configuration
      :ucc_version,              # :ucc-version
      :rev_3_nexus,              # whether :rev-3-nexus is t
      :vme_space,                # the kernel's bus name
      :febi_units,               # FebiUnit entries, unit u at index u
      :framebuffer,              # a Framebuffer, or nil for io none
      :hostname                  # the host list's name and the guest's
    )

    # The microcode version of the runtime the image installs, ARC611's
    # 6104: the suffix of the base configuration's name and its UCODE
    # entry [ARC611 install/install-cm-bss].
    UCODE_VERSION = "6104"

    # Where the image puts the runtime: one tree under /home, holding
    # ARC611's runtime tree and the base release's programs. A labelled
    # choice: the tree keeps the name it has in ARC611.
    RUNTIME_TREE = "/home/cm-runtime-6104"

    # Where the image puts the Lisp bands, which BANDS-DIR names: a
    # directory of /home, since /usr, where TMC's installer offers
    # /usr/cm/bands [IG61 p. 42], has no room for them (design-frontend.md
    # section 6.9). A labelled choice.
    BANDS_DIR = "/home/cm-bands"

    # The machine description's path: the directory TMC's installer
    # offers, where the Lisp bands look for configuration.lisp [IG61
    # pp. 8, 14; ARC611 install/install-cm-bss].
    CM_CONFIGURATION_FILE = "/cm/configuration/configuration.lisp"

    # The machine's name in the machine description, which cmattach -C
    # matches and cmlist prints. A labelled choice: the name of the
    # research installation's one-machine file, which cmlist and cmattach
    # accepted (research survey 11).
    MACHINE_NAME = "cm2emu"

    # :host-list and :sizes each have four positions, for the Nexus's four
    # host ports and four sequencer ports (manual 16.6).
    NEXUS_PORTS = 4

    # The sequencer counts :uccs takes, and the sizes a position of :sizes
    # takes (manual 16.6).
    SEQUENCER_COUNTS = [1, 2, 4].freeze
    SEQUENCER_SIZES = [512, 4096, 8192, 16_384].freeze

    # The values :cm-memory-size-k takes (manual 16.6).
    MEMORY_SIZES_K = [64, 256, 1024].freeze

    # Unit u's register block lies 65,536 bytes above unit u - 1's, and
    # every block lies inside the 16 MiB of VME A24 space (design 9.4).
    FEBI_UNIT_STRIDE = 65_536
    VME_A24_BYTES = 1 << 24

    # The driver's kernel entry: every unit at interrupt priority 3, with
    # vector 0x83 for unit 0 and each further unit's two above the last's
    # [ARC611 sys/cm.config.sun4].
    FEBI_PRIORITY = 3
    FEBI_VECTOR_UNIT_0 = 0x83
    FEBI_VECTOR_STEP = 2

    # The guest network's addresses as the guest's files give them: the
    # guest's le0, the address slirp's DHCP server hands out first, and
    # the host as the guest sees it, slirp's host address, whose
    # connections go to the host's 127.0.0.1 [QEMU qemu-options.hx,
    # -netdev user]. The launcher's -nic part names slirp's network and
    # host address apart from these, and a launcher test checks that the
    # two agree.
    GUEST_ADDRESS = "10.0.2.15"
    HOST_ADDRESS = "10.0.2.2"

    # The host's name in the guest's /etc/hosts, so that an X display is
    # named host:0 and no client needs a numeric display name. A labelled
    # choice.
    HOST_ALIAS = "host"

    # Network 10's mask: le0 at GUEST_ADDRESS is then on slirp's
    # 10.0.2.0/24, and every other address goes through a route
    # [SUNOS414-CD netmasks(5)].
    NETWORK_NUMBER = "10.0.0.0"
    NETWORK_MASK = "255.255.255.0"

    # A number as cm2-emu config prints one: decimal, without sign or
    # leading zeros, below 10^10.
    DECIMAL = /\A(?:0|[1-9][0-9]{0,9})\z/

    # The io value of one framebuffer, as cm2-emu config prints it:
    # framebuffer:B:I, the backplane B from 1 to 8 and the I/O board
    # number I from 1 to 3, each one digit. The machine accepts no other
    # board number: TMC's libraries take the all-zero select for no
    # board, and the Lisp library refuses a number that is not positive
    # (research survey 58, finding 19; 67, finding 11).
    FRAMEBUFFER_IO = /\Aframebuffer:([1-8]):([1-3])\z/

    # The framebuffer's :location. The Lisp library ignores a board whose
    # location is not a nonempty string of fewer than 128 characters, and
    # the display menu lists each board as "CM Framebuffer: " and its
    # location (graphics/framebuffer/f6102/configuration.lisp,
    # FB-CONFIG-VALID-P; viz/generic-display/f2004/menu.lisp, both in
    # archive/cmss61-zip/x-optional/). The string itself is a labelled
    # choice: no setting fixes it.
    FRAMEBUFFER_LOCATION = "cm2emu"

    # An entry of KEYS for a key the guest's files show. rule takes the
    # value's text and returns the fields it gives, as a Hash, or nil when
    # it cannot map the value; the Hash is empty when the one value that
    # maps changes nothing a file shows. The fields are GuestMachine's,
    # or COMBINE_INPUTS. refusal, when given, says why a value the key's
    # form allows can still be refused.
    Translated = Struct.new(:rule, :refusal)

    # An entry of KEYS for a key no guest file shows, with the reason.
    NotShown = Struct.new(:reason)

    # The fields of the keys that only together give guest values. Their
    # rules return them under these names, and combine turns them into
    # GuestMachine's processors_per_sequencer and febi_units.
    COMBINE_INPUTS = %i[processors febi_unit_count febi_vme_base].freeze

    # A rule that maps each text of choices to the fields given with it,
    # and nothing else.
    def self.one_of(choices)
      frozen_choices = choices.transform_values(&:freeze).freeze
      Translated.new(->(text) { frozen_choices[text] })
    end
    private_class_method :one_of

    # A rule for a number: the fields block gives for text read as
    # DECIMAL, or nil when text is not such a number or block gives nil.
    def self.number_rule(refusal = nil, &block)
      Translated.new(lambda do |text|
        block.call(Integer(text, 10)) if text.match?(DECIMAL)
      end, refusal)
    end
    private_class_method :number_rule

    # The whole of the generator's knowledge of the configuration: one
    # entry per key cm2-emu config prints.
    KEYS = {
      # A CM-2: IMPASS's machine type CM2, as TMC's installer writes it for
      # a CM-2 [ARC611 install/install-cm-bss], the property :cm2 t, as
      # the sample marks a CM-2, and a control store of 65,536 words
      # (manual 16.6).
      "model" => one_of("cm-2" => { impass_machine_type: "CM2",
                                    model_property: ":cm2",
                                    control_store_words: 65_536 }),
      # A CM-2's 7 MHz crystal is :7-mhz [RN611 p. 12; manual 16.6].
      "clock-hz" => one_of("7000000" => { clock_keyword: ":7-mhz" }),
      # The two keys of a partition: combine checks that the processors
      # divide among the sequencers in a size :sizes takes.
      "processors" => number_rule do |processors|
        { processors: processors } if processors.positive?
      end,
      "sequencers" => number_rule do |sequencers|
        { sequencers: sequencers } if SEQUENCER_COUNTS.include?(sequencers)
      end,
      # The machine description gives memory per processor in K bits.
      "memory-bits" => number_rule do |bits|
        memory_k = bits / 1024
        if (bits % 1024).zero? && MEMORY_SIZES_K.include?(memory_k)
          { memory_k: memory_k }
        end
      end,
      # No Weitek FPU is :sprint, every node's SPRINT chip alone; the two
      # Weitek FPUs have keywords of their own (manual 16.6).
      "fpu" => one_of("none" => { fpu_keyword: ":sprint" },
                      "wtl3132" => { fpu_keyword: ":wtl3132" },
                      "wtl3164" => { fpu_keyword: ":wtl3164" }),
      # The rev 4 microcontroller. Inference: 4 is the sample's value, the
      # microcontroller's revision; nothing known reads it (manual 16.6).
      "microcontroller" => one_of("rev-4" => { ucc_version: 4 }),
      # Without :rev-3-nexus the runtime decodes Nexus R0's port fields in
      # another layout (manual 16.6).
      "nexus" => one_of("rev-3" => { rev_3_nexus: true }),
      # The board ARC612's driver kit drives; no file names its revision.
      "febi" => one_of("sun-vme-rev-2" => {}),
      # The units, numbered from 0 without a gap: unit u at position u of
      # the host list, which has four.
      "febi-units" => number_rule do |units|
        { febi_unit_count: units } if units.between?(1, NEXUS_PORTS)
      end,
      # Unit 0's address, at a unit block's boundary. Whether SunOS's
      # kernel configuration takes "csr 0x0" as an address is unverified,
      # so 0 is refused.
      "febi-vme-base" => number_rule(
        "the base must be a positive multiple of 65536; whether SunOS's " \
        "kernel configuration takes csr 0x0 as an address is unverified"
      ) do |base|
        { febi_vme_base: base } if base.positive? &&
                                   (base % FEBI_UNIT_STRIDE).zero?
      end,
      # 61 (0x3D), A24 supervisor data, the space the driver's own entry
      # names vme24d32 [ARC611 sys/cm.config.sun4].
      "febi-vme-am" => one_of("61" => { vme_space: "vme24d32" }),
      # No I/O device, and the machine description has no :io-list; or
      # one framebuffer, which its :io-list names (manual 16.6).
      "io" => Translated.new(lambda do |text|
        next { framebuffer: nil } if text == "none"

        match = FRAMEBUFFER_IO.match(text)
        if match
          { framebuffer: Framebuffer.new(backplane: Integer(match[1], 10),
                                         io_board: Integer(match[2], 10)) }
        end
      end),
      "chip" => NotShown.new("neither CM file has a key for the processor " \
                             "chips' kind (manual 16.6)"),
      "sprint" => NotShown.new("neither CM file has a key for the SPRINT " \
                               "version, which cold boot records from the " \
                               "machine")
    }.freeze

    # The guest files for settings, the machine's [name, value] pairs as
    # cm2-emu config prints them (Emu::MachineInfo#keys), and hostname,
    # the launcher configuration's host name, with their hash. The same
    # arguments give the same bytes. Raises Refused.
    def self.generate(settings, hostname)
      machine = translate(settings, hostname)
      files = FORMATTERS.sort.map do |name, formatter|
        GuestFile.new(name, send(formatter, machine).freeze).freeze
      end
      GuestFiles.new(files: files.freeze, sha256: files_sha256(files))
    end

    # The guest-configuration hash: the SHA-256 over, for each file in
    # byte order of the names, its name, a NUL byte, its length in decimal,
    # a NUL byte and its contents, as 64 lowercase hex digits. The order
    # is taken here, so no caller can hash the files in another.
    def self.files_sha256(files)
      digest = Digest::SHA256.new
      files.sort_by(&:name).each do |file|
        digest << file.name << "\0" << file.contents.bytesize.to_s << "\0"
        digest << file.contents
      end
      digest.hexdigest
    end

    # The first stage: settings and hostname as a GuestMachine, or Refused
    # naming what it cannot map. Every text is read as bytes, so no
    # encoding can make a pattern match raise.
    def self.translate(settings, hostname)
      unless settings.is_a?(Array)
        raise Refused, "the machine's settings are " \
                       "#{Cm2fe.shown(settings.class.to_s)}, not a list " \
                       "of names and values"
      end
      fields = {}
      seen = {}
      settings.each do |setting|
        name, text = setting_texts(setting)
        if seen.key?(name)
          raise Refused, "the machine's settings give #{Cm2fe.shown(name)} " \
                         "twice"
        end
        seen[name] = true
        fields.merge!(translate_setting(name, text))
      end

      missing = KEYS.keys.reject { |name| seen.key?(name) }
      unless missing.empty?
        raise Refused, "the machine's settings lack #{missing.first}, which " \
                       "the guest configuration generator needs"
      end

      combine(fields, guest_hostname(hostname))
    end

    # A setting's name and value as bytes: a pair of strings, or Refused.
    def self.setting_texts(setting)
      valid = setting.is_a?(Array) && setting.size == 2 &&
              setting.all?(String)
      unless valid
        raise Refused, "the machine's settings hold " \
                       "#{Cm2fe.shown(setting.inspect)}, which is not a " \
                       "name and a value"
      end
      setting.map(&:b)
    end
    private_class_method :setting_texts

    # The fields one setting gives, by its entry of KEYS. A key the table
    # lacks is shown quoted, since it may be any text; a key of the table
    # is shown as the table names it.
    def self.translate_setting(name, text)
      entry = KEYS[name]
      unless entry
        raise Refused, "the machine setting #{Cm2fe.shown(name)} " \
                       "#{Cm2fe.shown(text)}: the guest configuration " \
                       "generator has no translation for it"
      end
      return {} if entry.is_a?(NotShown)

      fields = entry.rule.call(text)
      return fields if fields

      message = "#{name} #{Cm2fe.shown(text)}: the guest configuration " \
                "generator has no translation for it"
      message += " (#{entry.refusal})" if entry.refusal
      raise Refused, message
    end
    private_class_method :translate_setting

    # hostname as bytes, if the launcher configuration accepts it;
    # otherwise Refused. Every name it accepts is a symbol in a host list
    # entry: it starts with a letter, so it never reads as a number, and
    # it is neither nil nor t, Lisp's constants (manual 16.6); and it is
    # none of the other names of the generated hosts file.
    def self.guest_hostname(hostname)
      unless hostname.is_a?(String)
        raise Refused, "the host name is #{Cm2fe.shown(hostname.class.to_s)}" \
                       ", not text"
      end
      refusal = Config.hostname_refusal(hostname)
      raise Refused, "the host name #{refusal}" if refusal

      hostname.b
    end
    private_class_method :guest_hostname

    # The guest values that need two keys: the processors each sequencer
    # controls, and each unit's address and vector, whose blocks must all
    # lie in A24 space. fields holds the rules' results, COMBINE_INPUTS
    # among them; what is left of it after those is GuestMachine's.
    def self.combine(fields, hostname)
      processors, unit_count, base = fields.values_at(*COMBINE_INPUTS)
      machine_fields = fields.except(*COMBINE_INPUTS)

      sequencers = machine_fields.fetch(:sequencers)
      share = processors / sequencers
      unless (processors % sequencers).zero? && SEQUENCER_SIZES.include?(share)
        raise Refused, "processors #{processors} with sequencers " \
                       "#{sequencers}: the guest configuration generator " \
                       "has no translation for them (the processors per " \
                       "sequencer must be one of " \
                       "#{SEQUENCER_SIZES.join(', ')})"
      end

      if base + (FEBI_UNIT_STRIDE * unit_count) > VME_A24_BYTES
        raise Refused, "febi-vme-base #{base} with febi-units #{unit_count}: " \
                       "the guest configuration generator has no " \
                       "translation for them (a unit's block would pass VME " \
                       "A24 space)"
      end
      units = (0...unit_count).map do |number|
        FebiUnit.new(number: number,
                     csr: base + (FEBI_UNIT_STRIDE * number),
                     vector: FEBI_VECTOR_UNIT_0 + (FEBI_VECTOR_STEP * number))
      end

      GuestMachine.new(**machine_fields, processors_per_sequencer: share,
                                         febi_units: units.freeze,
                                         hostname: hostname)
    end
    private_class_method :combine

    # The base system configuration, written as TMC's installer writes it:
    # a C-shell script that hands its argument to cm-config-lookup, which
    # prints that key's value, and exits with its status, then one entry
    # per line, UCODE=6104 first and every other as "KEY = value" [ARC611
    # install/install-cm-bss]. The library takes the value up to the first
    # blank, so no value holds one, and the directories end in "/"
    # (manual 16.6).
    #
    # The entries are the installer's for a CM-2 installation whose parts
    # all stay in the runtime tree, with the Lisp bands in BANDS_DIR, less
    # CM200-UCODE-DIR, for which the installer writes a placeholder on a
    # CM-2, which would name nothing the image holds. A labelled choice:
    # COLDBOOT-PROGRAM names the cold-boot program by the name ARC611's
    # tree ships it under, coldboot-paris, where the installer names
    # coldboot-paris-6104, the base release's name, which ARC611's tree
    # lacks.
    def self.format_base_config(machine)
      tree = RUNTIME_TREE
      entries = [
        ["CM2-UCODE-DIR", "#{tree}/microcode-cm2/"],
        ["BIN-DIR", "#{tree}/bin.sun4/"],
        ["ETC-DIR", "#{tree}/etc.sun4/"],
        ["COLDBOOT-PROGRAM", "#{tree}/etc.sun4/coldboot-paris"],
        ["CONFIG-FILE-COMPILER", "#{tree}/etc.sun4/cm-update-config"],
        ["INCLUDE-DIR", "#{tree}/include/"],
        ["LIBRARY-DIR", "#{tree}/lib.sun4/"],
        ["CM-CONFIGURATION-FILE", CM_CONFIGURATION_FILE],
        ["TS-DAEMON-NOTIFY-USER", "#{tree}/etc.sun4/notify-user.sh"],
        ["TS-DAEMON", "#{tree}/etc.sun4/ts-daemon"],
        ["NQS-LIB-DIR", "#{tree}/nqslib.sun4/"],
        ["NQS-QMGR-HELPFILE", "#{tree}/nqslib.sun4/qmgr.hlp"],
        ["NQS-USR-DIR", "#{tree}/nqsbin.sun4/"],
        # Where cmdiag looks for a band to run the diagnostics in.
        ["BANDS-DIR", "#{BANDS_DIR}/"],
        ["IMPASS-MACHINE-TYPE", machine.impass_machine_type],
        # The tree's manual directories, joined by ":", as the installer
        # lists them.
        ["ONLINE-MANPAGE-DIRS",
         %w[CMFS CMOST PARIS].map { |dir| "#{tree}/man/#{dir}" }.join(":")]
      ]

      script = "#! /bin/csh -f\n" \
               "#{tree}/bin.sun4/cm-config-lookup $1\n" \
               "exit $status\n"
      entry_lines = entries.map { |key, value| "#{key} = #{value}\n" }
      "#{script}UCODE=#{UCODE_VERSION}\n#{entry_lines.join}"
    end
    private_class_method :format_base_config

    # The machine description in the shape of TMC's sample: an in-package
    # form, then, inside eval-when, *world-configuration* set to a list of
    # one make-cm-descriptor form with the sample's keys in the sample's
    # order (manual 16.6). The sample's :pretty-name, :physical-size and
    # :location are left out, since no setting fixes them (a labelled
    # choice). :clock-delay is :none, which the sample gives for a Nexus
    # other than rev 2.
    def self.format_configuration_lisp(machine)
      <<~LISP
        (in-package 'cmi)

        (eval-when (load eval compile)
          (setq *world-configuration*
                (list
                 (make-cm-descriptor
                  :name '#{MACHINE_NAME}
                  :uccs #{machine.sequencers}
                  :clock-speed #{machine.clock_keyword}
                  :clock-delay :none
                  :ucc-version #{machine.ucc_version}
                  :host-list '#{host_list(machine)}
                  :property-list '(#{property_list(machine)})
                  :sizes '#{sizes(machine)}))))
      LISP
    end
    private_class_method :format_configuration_lisp

    # Position u of the host list is the front end on Nexus host port u.
    # Unit u's entry gives the host name with u as the FEBI number, which
    # the 6.1 runtime needs to match an attach; the other ports are nil
    # (manual 16.6). The units are numbered from 0 without a gap, so unit
    # u is febi_units[u].
    def self.host_list(machine)
      positions = (0...NEXUS_PORTS).map do |port|
        unit = machine.febi_units[port]
        unit ? "(#{machine.hostname} #{unit.number})" : "nil"
      end
      "(#{positions.join(' ')})"
    end
    private_class_method :host_list

    # The column of the first property in configuration.lisp: the
    # descriptor's keys are indented ten columns, and the properties line
    # up after ":property-list '(".
    PROPERTY_COLUMN = 10 + ":property-list '(".size

    # The properties, one per line, aligned under the first, in the
    # sample's order, :io-list last after :rev-3-nexus
    # (archive/cmss61-zip/x-cmreq/configuration/
    # sample-configuration.lisp). :fpu-uccs lists every
    # sequencer, since every node has the one FPU type; with :sprint, as
    # in the sample, the list gives no sequencer a Weitek FPU.
    def self.property_list(machine)
      sequencer_numbers = (0...machine.sequencers).to_a.join(" ")
      properties = [
        ":ucc-cs-size #{machine.control_store_words}",
        ":fpu-configuration #{machine.fpu_keyword}",
        ":fpu-uccs (#{sequencer_numbers})",
        ":cm-memory-size-k #{machine.memory_k}",
        "#{machine.model_property} t"
      ]
      properties << ":rev-3-nexus t" if machine.rev_3_nexus
      properties << io_list(machine.framebuffer) if machine.framebuffer
      properties.join("\n#{' ' * PROPERTY_COLUMN}")
    end
    private_class_method :property_list

    # The :io-list property of one framebuffer: its backplane, its board
    # number, FRAMEBUFFER_LOCATION, and :monitor-id :sony, the
    # high-resolution monitor. The Lisp library ignores a board whose
    # monitor is neither :sony nor :ntsc, a missing one included, so both
    # keys are required (FB-CONFIG-VALID-P, as for FRAMEBUFFER_LOCATION).
    def self.io_list(framebuffer)
      ":io-list (:framebuffer (:backplane #{framebuffer.backplane} " \
        ":io-board #{framebuffer.io_board} " \
        ":location \"#{FRAMEBUFFER_LOCATION}\" :monitor-id :sony))"
    end
    private_class_method :io_list

    # Sequencers 0 to S - 1, on Nexus ports 0 to S - 1, each with an equal
    # share of the processors; nil marks an absent sequencer (manual 16.6).
    def self.sizes(machine)
      positions = (0...NEXUS_PORTS).map do |port|
        port < machine.sequencers ? machine.processors_per_sequencer : "nil"
      end
      "(#{positions.join(' ')})"
    end
    private_class_method :sizes

    def self.format_hostname(machine)
      "#{machine.hostname}\n"
    end
    private_class_method :format_hostname

    # Three lines, each an address, a tab and its names: Sun's loopback
    # line [SUNOS414-CD etc/hosts], the guest's address with the host
    # name, and the host's address with HOST_ALIAS. The whole file is
    # written, so each name in it has one address whatever the
    # installation put there; the host name is none of the other names
    # (Config::RESERVED_HOSTNAMES).
    def self.format_hosts(machine)
      "127.0.0.1\tlocalhost loghost\n" \
        "#{GUEST_ADDRESS}\t#{machine.hostname}\n" \
        "#{HOST_ADDRESS}\t#{HOST_ALIAS}\n"
    end
    private_class_method :format_hosts

    # One line: network 10 and its mask, which SunOS's boot scripts give
    # le0 through "netmask +" [SUNOS414-CD etc/rc.boot, netmasks(5)], in
    # place of Sun's sample entries.
    def self.format_netmasks(_machine)
      "#{NETWORK_NUMBER}\t#{NETWORK_MASK}\n"
    end
    private_class_method :format_netmasks

    # One line per unit in the form of the driver's own entry: the unit at
    # its A24 address, priority 3, the driver's interrupt routine cmintr
    # and the unit's vector [ARC611 sys/cm.config.sun4].
    def self.format_kernel_config(machine)
      machine.febi_units.map do |unit|
        format("device\t\tcm%<number>d at %<space>s ? csr 0x%<csr>x " \
               "priority %<priority>d vector cmintr 0x%<vector>x\n",
               number: unit.number, space: machine.vme_space, csr: unit.csr,
               priority: FEBI_PRIORITY, vector: unit.vector)
      end.join
    end
    private_class_method :format_kernel_config

    def self.format_units(machine)
      machine.febi_units.map { |unit| "cm#{unit.number}\n" }.join
    end
    private_class_method :format_units

    # Each file's name and the formatter that writes it.
    FORMATTERS = {
      "cm-base-system-config-#{UCODE_VERSION}" => :format_base_config,
      "configuration.lisp" => :format_configuration_lisp,
      "hostname" => :format_hostname,
      "hosts" => :format_hosts,
      "kernel-config" => :format_kernel_config,
      "netmasks" => :format_netmasks,
      "units" => :format_units
    }.freeze
  end
end
