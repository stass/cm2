# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# QEMU's argument vector and the front end's identity, with the tables
# they draw on: the machines the front end supports, the firmware it
# knows, and the cm2-qemu installation's layout.
#
# The vector is two lists of arguments:
#
# - the machine list describes the front end (the QEMU binary, the
#   machine, its CPU, its instruction time, its memory, the firmware and
#   its NVRAM script, the base image, the forwarding device and the
#   FEBI's window) and is its identity;
# - the run list holds what varies from run to run (the clock base, the
#   boot variables, the disk QEMU writes, the exchange disk and the CD,
#   the guest network, the console and the monitor, the PID file, the
#   log).
#
# The guest network is an attachment, not part of the machine: the
# machine always has its on-board Ethernet controller, which without the
# network has no peer, and the network's one part gives it QEMU's
# user-mode network. That part belongs to the run list, so a run with
# the network and one without have the same identity.
#
# Each argument is a list of typed parts: literal text, a number, an input
# file (which QEMU opens and the identity names by hash), or a run path
# (a path of this run or session, which the identity never holds). One
# function, render_arg, turns parts into characters, in one of two forms:
# the launch form, which QEMU gets, and the identity form of the machine
# list, in which each input file is "@sha256:" and its hash. Because both
# forms are rendered from the same parts, they differ exactly where an
# input file stands, and a part added to the machine list enters the
# identity without anyone having to remember it.
#
# Escaping. How QEMU reads an option's value decides how a path in it is
# written, and OPTION_SYNTAX gives that for every option the vector uses;
# a value is opened only by naming its option, so no call site chooses an
# escaping:
#
# - :option_list (-blockdev, -chardev, -device and the like): key=value
#   pairs separated by commas, where a doubled comma stands for one. A
#   path's commas are doubled, so a path cannot end its value early.
# - :verbatim (-bios, -pidfile, -prom-env and the binary's own path):
#   taken as it is.
# - :template (-D): QEMU replaces one "%d" with its process ID and refuses
#   any other "%". The launcher refuses a run directory holding a "%"
#   before it builds the vector, so one here is a launcher bug.
#
# Every path must be absolute, so QEMU never searches for a file by name
# as it would for a relative -bios name; a relative one here is a launcher
# bug too. Both bugs raise ArgumentError.

require "digest"
require_relative "clock"

module Cm2fe
  module Vector
    # One machine the front end supports:
    #
    # - name, the key frontend.machine names it by;
    # - qemu_name, QEMU's name for it;
    # - cpu, the CPU model QEMU runs it with;
    # - memory_mib, the memory sizes in MiB that SunOS 4.1.4 was measured
    #   on;
    # - bus_timeout_ns, the period of the bus timer QEMU's model of it
    #   builds in, which cm2-emu serve -E names so that a QEMU whose
    #   model differs is refused at HELLO;
    # - instruction_ns, the time one guest instruction takes, at which
    #   QEMU's instruction counting runs it.
    #
    # The entry is the instruction time's one home: cm2-emu holds no copy,
    # and takes the rate HELLO reports into each recording's header. The
    # table test holds every entry's instruction time to 2^N ns with N in
    # ICOUNT_SHIFTS, and its CPU name to letters, digits and hyphens, so
    # every entry renders a vector QEMU accepts.
    Machine = Struct.new(:name, :qemu_name, :cpu, :memory_mib,
                         :bus_timeout_ns, :instruction_ns,
                         keyword_init: true)

    # The SPARCserver 600MP: SunOS 4.1.4 installs, boots and attaches the
    # FEBI on QEMU's model with 64 MiB (research survey sections 10 to
    # 12); its VME master port's bus timer is 204.8 us [VMEIG p. 8].
    #
    # Its CPU, a labelled choice, is TI-SuperSparc-II, the default QEMU
    # 11.1.2 gives the model (research survey sections 63 and 64): every
    # measurement of SunOS 4.1.4 on the model ran on it. Naming it makes
    # the vector state the whole machine. Instruction counting gives
    # every CPU model the same rate, so the CPU decides only what the
    # guest sees of its module.
    #
    # Its instruction time, a labelled choice, is 64 ns. TMC's Paris
    # timings name the Sun-4/330 and 4/370 as front ends (research survey
    # section 63, finding 7), both rated at 16 MIPS, 62.5 ns an
    # instruction (section 64, finding 1), which rounds to 64 ns, the
    # nearest power of two, the only rates instruction counting runs at.
    # It is the rate of those front ends,
    # not of a SuperSPARC 600MP. It decides whether TMC's Lisp cold boot
    # works: at 16 ns its sequencer reset cuts ROUTER-INIT-CODE short and
    # the first router send never returns, while at 64 ns the routine
    # ends with thousands of ticks to spare (research survey section 63,
    # findings 4 and 6).
    MACHINES = {
      "ss-600mp" => Machine.new(name: "ss-600mp", qemu_name: "SS-600MP",
                                cpu: "TI-SuperSparc-II",
                                memory_mib: [64].freeze,
                                bus_timeout_ns: 204_800,
                                instruction_ns: 64).freeze
    }.freeze

    # A firmware image the launcher boots, by its SHA-256. lacks_vme_node
    # says whether the firmware has no node for the 600MP's VME interface,
    # so that the machine list must carry the NVRAM script that makes one.
    Firmware = Struct.new(:name, :release, :size, :lacks_vme_node,
                          keyword_init: true)

    KNOWN_FIRMWARE = {
      "bf6e231eeea72b17f97055a20de1195005cf79cbd6c118b7ca89287b4a77fd1f" =>
        Firmware.new(name: "openbios-sparc32",
                     release: "QEMU 11.1.2, OpenBIOS 1.1",
                     size: 382_048, lacks_vme_node: true).freeze
    }.freeze

    # The disk at SCSI target 3 under OpenBIOS on the SS-600MP.
    NVRAM_DISK_PATH = "/iommu@f,e0000000/sbus@f,e0001000/espdma@f,81000/" \
                      "esp@f,80000/sd@3,0"

    # The NVRAM script for a firmware that lacks the VME node: one line of
    # Forth, the text of research/qemu/nvramrc-600mp.sh, under which
    # SunOS 4.1.4 was measured to install, boot and attach the FEBI on
    # QEMU's bundled OpenBIOS. It makes a node named "vme" under /iommu
    # whose "reg" property holds two (space, address, size) register sets,
    # the control registers at 0xF_DF01_0000 and the interrupt-vector
    # registers at 0xF_D000_0000 (the sizes, 0x10 each, are an inference
    # SunOS was measured with), and a "disk" alias for target 3, since
    # OpenBIOS's probe counts absent targets as disks and names no "disk".
    # The script cannot boot the machine itself, because a boot begun from
    # nvramrc runs before the firmware is ready; boot-device and
    # boot-command boot it instead.
    NVRAM_SCRIPT = [
      "dev /iommu@f,e0000000",
      "new-device",
      "\" vme\" device-name",
      "f encode-int df010000 encode-int encode+ 10 encode-int encode+",
      "f encode-int encode+ d0000000 encode-int encode+",
      "10 encode-int encode+",
      "\" reg\" property",
      "finish-device",
      "device-end",
      "dev /aliases",
      "\" #{NVRAM_DISK_PATH}\" encode-string",
      "\" disk\" property",
      "device-end"
    ].join(" ").freeze

    # OpenBIOS's name for target 3, which does not depend on how many
    # disks its probe counted.
    BOOT_DEVICE = "sd(0,3,0)"

    # QEMU's -icount shift range: an instruction time of 2^0 to 2^10 ns.
    ICOUNT_SHIFTS = (0..10)

    # The files of a cm2-qemu installation, relative to its directory.
    INSTALLATION_FILES = {
      qemu: "bin/qemu-system-sparc",
      qemu_img: "bin/qemu-img",
      firmware: "share/cm2-qemu/openbios-sparc32",
      revision: "share/cm2-qemu/REVISION"
    }.freeze

    # The sizes an installation's binary and firmware are hashed within:
    # far above any cm2-qemu binary and the 382,048-byte firmware.
    QEMU_BINARY_MAX_BYTES = 1 << 30
    FIRMWARE_MAX_BYTES = 16 << 20

    # An installation file the launcher cannot use, or an instruction
    # time QEMU cannot run.
    class Refused < StandardError
    end

    # A cm2-qemu installation, each file's path absolute and link-free.
    Installation = Struct.new(:dir, :qemu, :qemu_img, :firmware, :revision,
                              keyword_init: true)

    # An input file QEMU opens: its absolute, link-free path and the
    # SHA-256 of its contents in lowercase hex.
    InputFile = Struct.new(:path, :sha256)

    # A path of this run that the identity never holds, since it says
    # nothing about the front end: the run directory's files, the
    # session's disk, and the exchange disk and CD image the user names.
    LocalPath = Struct.new(:path)

    # What the machine list describes. image is the InputFile the system
    # disk is an overlay on, or nil for a disk without a base (a session
    # created blank or imported), which then names no backing.
    FrontEnd = Struct.new(:binary, :firmware, :image, :machine, :memory_mib,
                          :firmware_lacks_vme_node, :window_base, :window_size,
                          :am_mask, :quantum_ns, keyword_init: true)

    # What the run list describes. disk is the absolute path of the disk
    # QEMU writes at SCSI target 3; exchange and cdrom are absolute paths
    # or nil; guest_network says whether the run has the guest network.
    RunOptions = Struct.new(:run_dir, :disk, :exchange, :cdrom, :clock_base,
                            :interactive, :qemu_log, :firmware_prompt,
                            :single_user, :guest_network, keyword_init: true)

    # The guest network's part: QEMU's user-mode network (libslirp) as
    # the on-board NIC entry that the machine's LANCE takes. The network
    # and the host address are QEMU's defaults, written out because the
    # guest's generated /etc/hosts assumes them; a launcher test checks
    # that the two agree. IPv6 is off: SunOS 4.1.4 has none, and with it
    # on, slirp sends router advertisements unasked, at random times,
    # frames the guest can only drop. No host port is forwarded into the
    # guest, so no TCP connection from the host reaches it; and
    # restrict=on is left out, since it would cut the guest off from the
    # host itself, where the X server listens.
    GUEST_NETWORK = "user,model=lance,net=10.0.2.0/24,host=10.0.2.2,ipv6=off"

    Part = Struct.new(:kind, :value)
    Arg = Struct.new(:syntax, :parts)

    # The vector as built: two lists of Args.
    Lists = Struct.new(:machine, :run)

    # How QEMU reads each option's value: option lists through its
    # QemuOpts and keyval parsers (util/qemu-option.c, util/keyval.c), -D
    # as a file name template (util/log.c), the rest as they are
    # (system/vl.c).
    OPTION_SYNTAX = {
      "-accel" => :option_list,
      "-bios" => :verbatim,
      "-blockdev" => :option_list,
      "-chardev" => :option_list,
      "-cpu" => :verbatim,
      "-D" => :template,
      "-d" => :verbatim,
      "-device" => :option_list,
      "-display" => :option_list,
      "-icount" => :option_list,
      "-m" => :option_list,
      "-machine" => :option_list,
      "-monitor" => :verbatim,
      "-nic" => :option_list,
      "-pidfile" => :verbatim,
      "-prom-env" => :verbatim,
      "-rtc" => :option_list,
      "-serial" => :verbatim,
      "-smp" => :option_list
    }.freeze

    # The installation in dir, each file resolved to an absolute path
    # without symbolic links. Raises Refused naming the file.
    def self.locate_installation(dir)
      paths = INSTALLATION_FILES.to_h do |role, relative|
        path = File.join(dir, relative)
        begin
          [role, File.realpath(path)]
        rescue SystemCallError => e
          raise Refused, "cm2-qemu installation #{Cm2fe.shown_path(dir)}: " \
                         "#{relative}: #{Cm2fe.error_text(e)}"
        end
      end
      Installation.new(dir: File.realpath(dir), **paths)
    end

    # The -icount shift for a machine entry's instruction time in ns: N
    # where the time is 2^N, N from 0 to 10. Raises Refused for any other
    # time, which the table test keeps out of MACHINES.
    def self.icount_shift(instruction_ns)
      shift = ICOUNT_SHIFTS.find { |n| (1 << n) == instruction_ns }
      return shift if shift

      raise Refused, "the machine entry's instruction time of " \
                     "#{instruction_ns} ns is not 2^N ns with N from 0 to " \
                     "10, which QEMU's -icount cannot run"
    end

    # Both lists, from the front end and the run.
    def self.build(front_end, run)
      Lists.new(machine_list(front_end), run_list(front_end, run))
    end

    # What QEMU gets: the machine list, then the run list. The first
    # element is the binary's path, which Process.spawn takes apart.
    def self.launch_form(lists)
      (lists.machine + lists.run).map { |arg| render_arg(arg, :launch) }
    end

    # The machine list with every input file as its hash.
    def self.identity_form(lists)
      lists.machine.map { |arg| render_arg(arg, :identity) }
    end

    # The front end's identity hash: the SHA-256 of the identity form's
    # elements, each followed by a NUL byte, so that no two vectors hash
    # alike by moving a boundary.
    def self.identity(lists)
      digest = Digest::SHA256.new
      identity_form(lists).each { |element| digest.update("#{element}\0") }
      digest.hexdigest
    end

    # Collects Args for one list. option opens a value through
    # OPTION_SYNTAX, so the option's name decides the escaping; each part
    # is a String (text), an Integer (a number), an InputFile or a
    # LocalPath.
    class ListBuilder
      attr_reader :args

      def initialize
        @args = []
      end

      def binary(file)
        @args << Arg.new(:verbatim, [Part.new(:file, file)])
      end

      def flag(name)
        @args << Arg.new(:verbatim, [Part.new(:text, name)])
      end

      def option(name, *values)
        syntax = OPTION_SYNTAX.fetch(name)
        flag(name)
        @args << Arg.new(syntax, values.map { |value| part(value) })
      end

      private

      def part(value)
        case value
        when String then Part.new(:text, value)
        when Integer then Part.new(:number, value)
        when InputFile then Part.new(:file, value)
        when LocalPath then Part.new(:local_path, value)
        else raise ArgumentError, "a vector part cannot be a #{value.class}"
        end
      end
    end

    # The machine list. The NVRAM script goes in exactly when the
    # firmware's entry says the firmware lacks the VME node, so the node
    # exists under either firmware, and the script, being literal text in
    # this list, is part of the identity; so are the character device that
    # carries felink and the vme-remote device that uses it, so a change of
    # transport changes the identity. The machine entry gives the CPU and
    # the -icount shift, so the identity names the rate the front end
    # runs at. -icount's sleep=off is required: vme-remote refuses a
    # machine without it.
    def self.machine_list(front_end)
      machine = front_end.machine
      list = ListBuilder.new
      list.binary(front_end.binary)
      list.option("-machine", machine.qemu_name)
      list.option("-cpu", machine.cpu)
      list.option("-accel", "tcg,thread=single")
      list.flag("-nodefaults")
      list.flag("-no-user-config")
      list.option("-m", front_end.memory_mib)
      list.option("-smp", "1")
      list.option("-bios", front_end.firmware)
      list.option("-display", "none")
      list.option("-icount", "shift=", icount_shift(machine.instruction_ns),
                  ",sleep=off,align=off")
      if front_end.firmware_lacks_vme_node
        list.option("-prom-env", "use-nvramrc?=true")
        list.option("-prom-env", "nvramrc=", NVRAM_SCRIPT)
      end
      add_base_image(list, front_end.image) if front_end.image
      # felink: a socket character device on descriptor 3, QEMU's end of
      # the pair, which vme-remote takes by its id.
      list.option("-chardev", "socket,id=felink,fd=3")
      list.option("-device", "vme-remote,bus=vme.0,slot=2,chardev=felink,",
                  "base=", front_end.window_base,
                  ",size=", front_end.window_size,
                  ",am-mask=", front_end.am_mask,
                  ",quantum-ns=", front_end.quantum_ns)
      list.args
    end
    private_class_method :machine_list

    # The base image, read-only, through an explicit node that names no
    # backing: in this syntax "backing=null" would name a node called
    # "null", and the image-header check keeps a backing file out of the
    # image's own header.
    def self.add_base_image(list, image)
      list.option("-blockdev", "driver=file,node-name=base-file,filename=",
                  image, ",read-only=on")
      list.option("-blockdev",
                  "driver=qcow2,node-name=base,file=base-file,read-only=on")
    end
    private_class_method :add_base_image

    # The run list. It names no console log: the console is a socket, or
    # the terminal, and QEMU's own log exists only with -l. Without the
    # guest network it has no -nic part, and -nodefaults leaves the
    # Ethernet controller without a peer.
    def self.run_list(front_end, run)
      list = ListBuilder.new
      list.option("-rtc", "base=", Clock.rtc_text(run.clock_base), ",clock=vm")
      list.option("-prom-env", "auto-boot?=#{!run.firmware_prompt}")
      list.option("-prom-env", "boot-device=#{BOOT_DEVICE}")
      if run.single_user
        list.option("-prom-env", "boot-command=boot #{BOOT_DEVICE} -s")
      end
      add_system_disk(list, run.disk, has_base: !front_end.image.nil?)
      if run.exchange
        add_raw_disk(list, "xchg", run.exchange, "scsi-hd", 1, read_only: false)
      end
      # The CD has 512-byte blocks, which SunOS 4.1.4 reads it in: at
      # QEMU's default of 2,048 its first read of the CD overruns and the
      # installer cannot load the miniroot (measured with cm2-mkimage on
      # the SunOS 4.1.4 CD), and research/qemu/run-sun4m.sh, under which
      # it installed, sets 512.
      if run.cdrom
        add_raw_disk(list, "cd", run.cdrom, "scsi-cd", 6, read_only: true,
                     properties: ",physical_block_size=512")
      end
      list.option("-nic", GUEST_NETWORK) if run.guest_network
      add_console(list, run)
      list.option("-pidfile", LocalPath.new(File.join(run.run_dir, "qemu.pid")))
      if run.qemu_log
        list.option("-D", LocalPath.new(File.join(run.run_dir, "qemu.log")))
        list.option("-d", "guest_errors")
      end
      list.args
    end
    private_class_method :run_list

    # The disk QEMU writes, at SCSI target 3. An overlay reaches its image
    # only through the base node; a disk without a base names no backing,
    # and the image-header check keeps one out of its header.
    def self.add_system_disk(list, disk, has_base:)
      list.option("-blockdev", "driver=file,node-name=sys-file,filename=",
                  LocalPath.new(disk))
      if has_base
        list.option("-blockdev",
                    "driver=qcow2,node-name=sys,file=sys-file,backing=base")
      else
        list.option("-blockdev", "driver=qcow2,node-name=sys,file=sys-file")
      end
      list.option("-device", "scsi-hd,bus=scsi.0,scsi-id=3,drive=sys")
    end
    private_class_method :add_system_disk

    # A raw disk at a SCSI target: a file node NODE-file under a raw node
    # NODE, and the device on the on-board bus, followed by its
    # properties, if any (",name=value...").
    def self.add_raw_disk(list, node, path, device, scsi_id, read_only:,
                          properties: "")
      access = read_only ? ",read-only=on" : ""
      list.option("-blockdev", "driver=file,node-name=#{node}-file,filename=",
                  LocalPath.new(path), access)
      list.option("-blockdev",
                  "driver=raw,node-name=#{node},file=#{node}-file#{access}")
      list.option("-device", "#{device},bus=scsi.0,scsi-id=", scsi_id,
                  ",drive=#{node}#{properties}")
    end
    private_class_method :add_raw_disk

    # The console and the monitor: sockets in the run directory, the
    # console's with wait=on, so QEMU starts the machine only once a
    # client has connected and no output is lost; or, interactive, both
    # on the terminal.
    def self.add_console(list, run)
      if run.interactive
        list.option("-chardev", "stdio,id=con0,mux=on,signal=off")
        list.option("-serial", "chardev:con0")
        list.option("-monitor", "chardev:con0")
        return
      end
      console = LocalPath.new(File.join(run.run_dir, "console.sock"))
      monitor = LocalPath.new(File.join(run.run_dir, "monitor.sock"))
      list.option("-chardev", "socket,id=con0,path=", console,
                  ",server=on,wait=on")
      list.option("-serial", "chardev:con0")
      list.option("-chardev", "socket,id=mon0,path=", monitor,
                  ",server=on,wait=off")
      list.option("-monitor", "chardev:mon0")
    end
    private_class_method :add_console

    def self.render_arg(arg, form)
      arg.parts.map { |part| render_part(part, arg.syntax, form) }.join
    end
    private_class_method :render_arg

    def self.render_part(part, syntax, form)
      case part.kind
      when :text then part.value
      when :number then part.value.to_s
      when :file
        if form == :identity
          "@sha256:#{part.value.sha256}"
        else
          path_text(part.value.path, syntax)
        end
      when :local_path
        if form == :identity
          raise ArgumentError, "a local path in the identity form"
        end

        path_text(part.value.path, syntax)
      end
    end
    private_class_method :render_part

    def self.path_text(path, syntax)
      unless path.start_with?("/")
        raise ArgumentError, "a relative path in QEMU's vector: #{path}"
      end

      case syntax
      when :option_list then path.gsub(",", ",,")
      when :template
        if path.include?("%")
          raise ArgumentError, "a \"%\" in a file name template: #{path}"
        end

        path
      else path
      end
    end
    private_class_method :path_text
  end
end
