#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the launcher library's parts, each run directly:
#
# - vector.rb: the identity form differs from the launch form only by
#   substituting hashes for input files; run options never enter it; a
#   path's commas are doubled; no node says backing=null; the NVRAM
#   script is in the machine list exactly when the firmware lacks the VME
#   node, and its text is research/qemu/nvramrc-600mp.sh's; the CPU and
#   the -icount shift from the machine entry, and the shift's refusals;
#   the table of machines, whose every entry renders a vector QEMU
#   accepts; the identity hash, computed independently; the guest
#   network's one -nic part, in the run list with -N alone, which leaves
#   the identity unchanged;
# - clock.rb: the guest clock's rules with design-frontend.md section
#   6.7's worked example, the 2038 limit and the -rtc text;
# - result.rb: each row of the end table, the escape of free text, the
#   exit status, the network line;
# - session.rb: the session file's valid and invalid forms, a property
#   test over mutated files, the atomic rewrite, the lock and the private
#   directory check;
# - image.rb: qemu-img's header passes and each rule refuses its case;
# - files.rb: the input funnel refuses a FIFO without blocking, a
#   directory, a device, an oversized file and, with nofollow, a link;
#   its readers refuse a file that grows past its limit after the stat;
#   and no other file of the library opens a path to read it;
# - control.rb: every report's grammar, the free-text escape, each place
#   rule, the drop after "end", and the channel's end;
# - child.rb: a short-lived child's output, and a signal that ends it;
# - tree.rb: an installed copy told from a source tree by its place, the
#   cm2-emu and the configurations each one finds, and a bare
#   configuration name told from a path by its characters alone;
# - emu.rb: cm2-emu found through CM2_EMU, then PATH, then beside the
#   tools, and the refusal that names where it looked.
#
#     ruby tests/frontend-tools/test-launcher-parts.rb

require_relative "support"
require_relative "qcow2-layers"
require "cm2fe/chain"
require "cm2fe/child"
require "cm2fe/clock"
require "cm2fe/control"
require "cm2fe/emu"
require "cm2fe/files"
require "cm2fe/image"
require "cm2fe/result"
require "cm2fe/session"
require "cm2fe/tree"
require "cm2fe/vector"
require "digest"
require "fileutils"
require "open3"
require "socket"
require "timeout"
require "tmpdir"

Vector = Cm2fe::Vector
Clock = Cm2fe::Clock
Result = Cm2fe::Result
Session = Cm2fe::Session
Image = Cm2fe::Image
Chain = Cm2fe::Chain
Files = Cm2fe::Files

# With $grow_after_stat set to a count, the input funnel's file grows by
# that many bytes just after the funnel has checked its size.
module GrowAfterStat
  def checked_input(file, path, max_bytes)
    stat = super
    File.write(path, "y" * $grow_after_stat, mode: "ab") if $grow_after_stat
    stat
  end
end
Files.singleton_class.prepend(GrowAfterStat)
$grow_after_stat = nil
Control = Cm2fe::Control
REPO_DIR = File.expand_path("../..", __dir__)

# ---- Vector -------------------------------------------------------------

QEMU_FILE = Vector::InputFile.new("/opt/cm2-qemu/bin/qemu-system-sparc",
                                  "11" * 32)
FIRMWARE_FILE = Vector::InputFile.new(
  "/opt/cm2-qemu/share/cm2-qemu/openbios-sparc32", "22" * 32
)
IMAGE_FILE = Vector::InputFile.new("/images/one,two/image.qcow2", "33" * 32)

def front_end(image: nil, lacks_node: true)
  Vector::FrontEnd.new(binary: QEMU_FILE, firmware: FIRMWARE_FILE,
                       image: image,
                       machine: Vector::MACHINES.fetch("ss-600mp"),
                       memory_mib: 64, firmware_lacks_vme_node: lacks_node,
                       window_base: 8_388_608, window_size: 65_536,
                       am_mask: 1 << 61, quantum_ns: 1_000_000)
end

def run_options(**changes)
  Vector::RunOptions.new(run_dir: "/tmp/run,dir",
                         disk: "/sessions/s,1/disk.qcow2", exchange: nil,
                         cdrom: nil, clock_base: Clock::EPOCH_S,
                         interactive: false, qemu_log: false,
                         firmware_prompt: false, single_user: false,
                         guest_network: false, **changes)
end

lists = Vector.build(front_end, run_options)
launch = Vector.launch_form(lists)
identity = Vector.identity_form(lists)
machine_launch = launch.first(identity.size)
substituted = machine_launch.map do |element|
  [QEMU_FILE, FIRMWARE_FILE].reduce(element) do |text, file|
    text.sub(file.path, "@sha256:#{file.sha256}")
  end
end
check("the identity form is the launch form's machine list with hashes " \
      "for files",
      identity == substituted,
      identity.zip(substituted).reject { |a, b| a == b })
check("the identity form names no path",
      identity.none? { |element| element.include?("/opt/") })

varied = Vector.build(front_end,
                      run_options(run_dir: "/elsewhere",
                                  disk: "/other/disk.qcow2",
                                  clock_base: 900_000_000, interactive: true,
                                  qemu_log: true, firmware_prompt: true,
                                  single_user: true, exchange: "/x.raw",
                                  cdrom: "/cd.iso", guest_network: true))
check("run options never enter the identity",
      Vector.identity(varied) == Vector.identity(lists))

expected_hash =
  Digest::SHA256.hexdigest(identity.map { |element| "#{element}\0" }.join)
check("the identity hash is the SHA-256 of the identity form's elements, " \
      "each with a NUL",
      Vector.identity(lists) == expected_hash)

def after(form, flag, value_prefix)
  form.each_cons(2).find do |a, b|
    a == flag && b.start_with?(value_prefix)
  end&.last
end

check("the machine list's -machine, -cpu and -m come from the table and " \
      "the configuration, -cpu just after -machine",
      after(launch, "-machine", "") == "SS-600MP" &&
      after(launch, "-cpu", "") == "TI-SuperSparc-II" &&
      launch.index("-cpu") == launch.index("-machine") + 2 &&
      after(launch, "-m", "") == "64", launch)
check("the -icount line holds the ss-600mp entry's shift for 64 ns, 6, " \
      "with sleep=off and align=off",
      after(launch, "-icount", "") == "shift=6,sleep=off,align=off")
check("vme-remote gets felink's character device, the window, the mask " \
      "and the quantum",
      after(launch, "-device", "vme-remote") ==
      "vme-remote,bus=vme.0,slot=2,chardev=felink,base=8388608," \
      "size=65536,am-mask=#{1 << 61},quantum-ns=1000000")
felink_chardev = ["-chardev", "socket,id=felink,fd=3"]
chardev_at = launch.each_cons(2).find_index { |pair| pair == felink_chardev }
device_at = launch.index { |element| element.start_with?("vme-remote,") }
check("felink's character device is a socket on descriptor 3, opened " \
      "just before vme-remote, in the identity form too",
      chardev_at && device_at == chardev_at + 3 &&
      identity.each_cons(2).include?(felink_chardev) &&
      identity.any? { |element| element.include?("chardev=felink") },
      launch)
check("a run directory's commas are doubled in option lists",
      after(launch, "-chardev", "socket,id=con0") ==
      "socket,id=con0,path=/tmp/run,,dir/console.sock,server=on,wait=on")
check("the session disk's commas are doubled, and a disk without a base " \
      "names no backing",
      launch.include?("driver=file,node-name=sys-file," \
                      "filename=/sessions/s,,1/disk.qcow2") &&
      launch.include?("driver=qcow2,node-name=sys,file=sys-file"))
check("-pidfile takes its path verbatim",
      after(launch, "-pidfile", "") == "/tmp/run,dir/qemu.pid")
check("no node says backing=null",
      launch.none? { |element| element.include?("backing=null") })
check("the vector names no console log and no QEMU log without -l",
      !launch.include?("-D") &&
      launch.none? { |element| element.include?("logfile") })
check("the boot variables boot target 3 automatically",
      launch.include?("auto-boot?=true") &&
      launch.include?("boot-device=sd(0,3,0)") &&
      launch.none? { |element| element.start_with?("boot-command") })
check("the clock base is the -rtc base, in UTC",
      after(launch, "-rtc", "") == "base=1995-06-01T12:00:00,clock=vm")

imaged_lists = Vector.build(front_end(image: IMAGE_FILE), run_options)
imaged = Vector.launch_form(imaged_lists)
check("an image enters read-only through the base node, with its commas " \
      "doubled",
      imaged.include?("driver=file,node-name=base-file," \
                      "filename=/images/one,,two/image.qcow2,read-only=on") &&
      imaged.include?("driver=qcow2,node-name=base,file=base-file," \
                      "read-only=on") &&
      imaged.include?("driver=qcow2,node-name=sys,file=sys-file,backing=base"))
image_identity = Vector.identity_form(imaged_lists)
check("the image enters the identity by its hash alone",
      image_identity.any? do |element|
        element.include?("filename=@sha256:#{'33' * 32},read-only=on")
      end &&
      image_identity.none? { |element| element.include?("/images/") })
moved_image = Vector::InputFile.new("/elsewhere/image.qcow2", IMAGE_FILE.sha256)
check("moving the image leaves the identity unchanged",
      Vector.identity(Vector.build(front_end(image: moved_image),
                                   run_options)) ==
      Vector.identity(imaged_lists))

every_option = run_options(qemu_log: true, firmware_prompt: true,
                           single_user: true, exchange: "/x,y.raw",
                           cdrom: "/cd.iso", interactive: true)
options = Vector.launch_form(Vector.build(front_end, every_option))
check("-l names QEMU's log and its guest errors",
      after(options, "-D", "") == "/tmp/run,dir/qemu.log" &&
      after(options, "-d", "") == "guest_errors")
check("-f stops at the firmware and -1 boots single-user",
      options.include?("auto-boot?=false") &&
      options.include?("boot-command=boot sd(0,3,0) -s"))
check("-x attaches a raw read-write disk at target 1, its commas doubled",
      options.include?("driver=file,node-name=xchg-file,filename=/x,,y.raw") &&
      options.include?("driver=raw,node-name=xchg,file=xchg-file") &&
      options.include?("scsi-hd,bus=scsi.0,scsi-id=1,drive=xchg"))
check("-C attaches a raw read-only CD at target 6, with the 512-byte " \
      "blocks SunOS reads",
      options.include?("driver=file,node-name=cd-file,filename=/cd.iso," \
                       "read-only=on") &&
      options.include?("scsi-cd,bus=scsi.0,scsi-id=6,drive=cd," \
                       "physical_block_size=512"))
check("-i puts the console and the monitor on the terminal",
      options.include?("stdio,id=con0,mux=on,signal=off") &&
      !options.include?("chardev:mon0") &&
      after(options, "-monitor", "") == "chardev:con0")

# The guest network: one -nic part, in the run list, with -N alone. The
# machine always has its Ethernet controller, so the part changes no
# device the guest sees and the identity stays the same (invariant I16).
GUEST_NETWORK_PART = ["-nic",
                      "user,model=lance,net=10.0.2.0/24,host=10.0.2.2," \
                      "ipv6=off"].freeze
networked_lists = Vector.build(front_end, run_options(guest_network: true))
networked = Vector.launch_form(networked_lists)
nic_parts = ->(args) { args.each_index.select { |at| args[at] == "-nic" } }
check("with -N the vector holds the one -nic part of the guest network",
      nic_parts.call(networked).size == 1 &&
      networked.each_cons(2).include?(GUEST_NETWORK_PART), networked)
check("without -N the vector holds no -nic part", nic_parts.call(launch).empty?,
      launch)
check("the machine list holds no -nic part, with -N or without",
      [lists, networked_lists].all? do |each_lists|
        each_lists.machine.none? do |arg|
          arg.parts.any? { |part| part.value == "-nic" }
        end
      end)
check("the identity forms with and without -N are equal",
      Vector.identity_form(networked_lists) == identity)
check("the launch forms differ only in the guest network's part",
      networked - GUEST_NETWORK_PART == launch &&
      networked.size == launch.size + 2)

nvramrc_path = File.join(REPO_DIR, "research/qemu/nvramrc-600mp.sh")
script, status = Open3.capture2("sh", "-c",
                                ". \"$1\"; printf %s \"$nvramrc_600mp\"",
                                "sh", nvramrc_path)
check("the NVRAM script is research/qemu/nvramrc-600mp.sh's text",
      status.success? && script == Vector::NVRAM_SCRIPT, script)
check("the NVRAM script is in the machine list when the firmware lacks " \
      "the VME node",
      identity.include?("use-nvramrc?=true") &&
      identity.include?("nvramrc=#{Vector::NVRAM_SCRIPT}"))
with_node = Vector.identity_form(Vector.build(front_end(lacks_node: false),
                                              run_options))
check("the NVRAM script is absent when the firmware has the node",
      with_node.none? do |element|
        element.start_with?("nvramrc=", "use-nvramrc")
      end)

check("a relative path in the vector is a launcher bug",
      raised(ArgumentError) do
        relative_disk = run_options(disk: "disk.qcow2")
        Vector.launch_form(Vector.build(front_end, relative_disk))
      end)
check("a \"%\" in the log's path is a launcher bug",
      raised(ArgumentError) do
        percent_log = run_options(run_dir: "/tmp/a%d", qemu_log: true)
        Vector.launch_form(Vector.build(front_end, percent_log))
      end)

{ 1 => 0, 16 => 4, 64 => 6, 1024 => 10 }.each do |ns, shift|
  check("an instruction time of #{ns} ns runs as -icount shift=#{shift}",
        Vector.icount_shift(ns) == shift)
end
[0, 3, 2048].each do |ns|
  message = raised(Vector::Refused) { Vector.icount_shift(ns) }&.message
  check("an instruction time of #{ns} ns is refused, naming the machine " \
        "entry's instruction time",
        message&.include?("the machine entry's instruction time of " \
                          "#{ns} ns"), message)
end

# The table of machines: every entry's instruction time is 2^N ns with N
# from 0 to 10, so the vector's -icount shift exists, and its CPU name
# holds only letters, digits and hyphens, so QEMU takes it as a model's
# name and no text after a comma as a feature.
Vector::MACHINES.each do |key, machine|
  check("machine #{key}: its entry is named #{key}", machine.name == key)
  check("machine #{key}: an instruction time of 2^N ns, N from 0 to 10",
        (0..10).any? { |n| machine.instruction_ns == 1 << n },
        machine.instruction_ns.inspect)
  check("machine #{key}: a CPU name of letters, digits and hyphens",
        machine.cpu.is_a?(String) &&
        machine.cpu.match?(/\A[A-Za-z0-9-]+\z/), machine.cpu.inspect)
end

# ---- Clock --------------------------------------------------------------

worked_base = 802_010_000
check("rule 3: run 1's starting mark is B + A",
      Clock.starting_mark(worked_base) == 802_096_400)
check("rule 4: a clean end at 1,200.0004 s marks B + 1,201 + 1",
      Clock.clean_mark(worked_base, 1_200_000_400_000) == 802_011_202)
check("rule 3: run 3's report at 108,000 s marks 802,205,602",
      Clock.running_mark(802_011_202, 108_000_000_000_000) == 802_205_602)
check("rule 3: a report rounds up to the next second",
      Clock.running_mark(worked_base, 1) ==
      worked_base + 1 + Clock::ALLOWANCE_S)
check("rule 3: the mark is capped at 2^31 - 1",
      Clock.running_mark(Clock::LIMIT_S - 10, 10**12) == Clock::LIMIT_S)
check("rule 4: a clean mark reaching 2^31 - 1 is no clean end",
      Clock.clean_mark(Clock::LIMIT_S - 2, 1).nil? &&
      !Clock.clean_mark(Clock::LIMIT_S - 3, 1).nil?)
refused_base = Clock::LIMIT_S - Clock::ALLOWANCE_S
check("rule 6: a base one allowance before the limit is refused",
      raised(Clock::Refused) { Clock.check_base(refused_base) })
check("rule 6: a base just below that is accepted",
      raised(Clock::Refused) { Clock.check_base(refused_base - 1) }.nil?)
check("the epoch renders as 1995-06-01T12:00:00",
      Clock.rtc_text(Clock::EPOCH_S) == "1995-06-01T12:00:00")
check("2^31 - 1 renders as 2038-01-19T03:14:07",
      Clock.rtc_text(Clock::LIMIT_S) == "2038-01-19T03:14:07")

# ---- Result -------------------------------------------------------------

def end_of(no_guest_ran: false, ended_reason: nil, machine_kill: nil)
  Result.end_reason(no_guest_ran: no_guest_ran, ended_reason: ended_reason,
                    machine_kill: machine_kill)
end

check("a run that ran no guest is launch-failed, whatever else came",
      end_of(no_guest_ran: true) == "launch-failed" &&
      end_of(no_guest_ran: true, ended_reason: "interrupted") ==
      "launch-failed" &&
      end_of(no_guest_ran: true, machine_kill: :escalation) ==
      "launch-failed")
%w[exit stop protocol-error detached interrupted lost].each do |reason|
  check("ended #{reason} gives #{reason}",
        end_of(ended_reason: reason) == reason)
end
check("ended wins over a kill",
      end_of(ended_reason: "exit", machine_kill: :report) == "exit")
check("no ended, killed for a report: machine-lost",
      end_of(machine_kill: :report) == "machine-lost")
check("no ended, killed at a second signal: interrupted",
      end_of(machine_kill: :escalation) == "interrupted")
check("no ended otherwise: machine-lost", end_of == "machine-lost")

check("free text escapes the backslash and bytes outside printable ASCII",
      Result.escape_text("a\\b\nc\xff ok") == "a\\x5cb\\x0ac\\xff ok")
check("free text that is the word none is written \\x6eone",
      Result.escape_text("none") == "\\x6eone")

# Process::Status values for the status lines, from real children.
def child_status(script)
  pid = Process.spawn(RbConfig.ruby, "-e", script)
  Process.waitpid2(pid)[1]
end
exited0 = child_status("exit 0")
exited3 = child_status("exit 3")
killed = child_status("Process.kill('KILL', Process.pid)")
values = Result::Values.new(end_reason: "stop", stop_code: 7,
                            message: "x" * 250, final_ns: 5,
                            clock_end: "clean", qemu_status: exited0,
                            machine_status: killed,
                            control_store: ["ab" * 32],
                            recording: "/tmp/none", panel: "none",
                            network: "user",
                            identity: "cd" * 32, guest_config: nil,
                            clock_base: Clock::EPOCH_S)
text = Result.text(values)
expected_lines = ["cm2-result 3", "end stop", "stop-code 7",
                  "message #{'x' * 200}", "final-ns 5", "clock-end clean",
                  "qemu-status exit 0", "machine-status signal 9",
                  "control-store #{'ab' * 32}", "recording /tmp/none",
                  "panel none", "network user", "identity #{'cd' * 32}",
                  "guest-config none", "clock-base 802008000"]
check("the result file has every key in order, the message cut at 200 " \
      "characters",
      text == "#{expected_lines.join("\n")}\n", text)
check("a run without the guest network reads network none",
      Result.text(values.dup.tap { |v| v.network = "none" })
      .include?("\npanel none\nnetwork none\nidentity "))
values.end_reason = "exit"
values.machine_status = exited0
def exit_status_of(values, channel_broken: false)
  Result.exit_status(values, channel_broken: channel_broken)
end
check("exit status 0 needs end exit and both programs' exit 0",
      exit_status_of(values).zero?)
check("a report that broke the channel's rules makes the exit status 1, " \
      "whatever the machine said before",
      exit_status_of(values, channel_broken: true) == 1)
values.machine_status = exited3
check("a machine that exited 3 makes the exit status 1",
      exit_status_of(values) == 1)
values.machine_status = exited0
values.end_reason = "interrupted"
check("an end other than exit makes the exit status 1",
      exit_status_of(values) == 1)

# ---- Session ------------------------------------------------------------

VALID_SESSION = "cm2-session 1\nimage-dir none\nimage-sha256 none\n" \
                "clock 802008000\nstate clean\n"

record = Session.parse(VALID_SESSION)
check("a blank session's file parses",
      record.image_dir.nil? && record.clock_s == 802_008_000 &&
      record.state == "clean")
imaged_record = Session::Record.new(image_dir: "/home/u/images/caf\u00e9 one",
                                    image_sha256: "ef" * 32, clock_s: 5,
                                    state: "running")
check("a session on an image round-trips, its path's bytes as given",
      Session.parse(Session.text(imaged_record)) ==
      Session::Record.new(image_dir: "/home/u/images/caf\u00e9 one".b,
                          image_sha256: "ef" * 32, clock_s: 5,
                          state: "running"))
{
  "a wrong version line" => VALID_SESSION.sub("cm2-session 1", "cm2-session 2"),
  "keys out of order" =>
    VALID_SESSION.sub("image-dir none\nimage-sha256 none",
                      "image-sha256 none\nimage-dir none"),
  "a missing key" => VALID_SESSION.sub("state clean\n", ""),
  "an extra line" => "#{VALID_SESSION}state clean\n",
  "a relative image directory" =>
    VALID_SESSION.sub("image-dir none", "image-dir images"),
  "a hash without a directory" =>
    VALID_SESSION.sub("image-sha256 none", "image-sha256 #{'ab' * 32}"),
  "an uppercase hash" =>
    VALID_SESSION.sub("image-dir none", "image-dir /i")
                 .sub("image-sha256 none", "image-sha256 #{'AB' * 32}"),
  "a leading zero" => VALID_SESSION.sub("clock 802008000", "clock 0802008000"),
  "a clock at 2^63" => VALID_SESSION.sub("clock 802008000", "clock #{1 << 63}"),
  "an unknown state" => VALID_SESSION.sub("state clean", "state dirty"),
  "two spaces" => VALID_SESSION.sub("clock 802008000", "clock  802008000"),
  "a CR" => VALID_SESSION.sub("state clean", "state clean\r"),
  "a NUL in the path" => VALID_SESSION.sub("image-dir none", "image-dir /a\0b"),
  "no final line feed" => VALID_SESSION.chomp,
  "more than 4 KiB" =>
    VALID_SESSION.sub("image-dir none", "image-dir /#{'a' * 4100}")
}.each do |name, bad|
  check("a session file with #{name} is refused",
        raised(Session::Refused) { Session.parse(bad) })
end

# Property: mutating any byte of a valid file, or cutting it anywhere,
# gives a Record or a Refused, never another exception.
random = Random.new(Integer(ENV.fetch("CM2_LAUNCHER_SEED", "20261026"), 10))
unexpected = []
500.times do
  text = VALID_SESSION.b.dup
  case random.rand(3)
  when 0 then text.setbyte(random.rand(text.bytesize), random.rand(256))
  when 1 then text = text.byteslice(0, random.rand(text.bytesize))
  else text.insert(random.rand(text.bytesize), random.bytes(random.rand(1..4)))
  end
  begin
    Session.parse(text)
  rescue Session::Refused
    nil
  rescue StandardError => e
    unexpected << "#{text.inspect}: #{e.class}: #{e.message}"
  end
end
check("mutated session files give a Record or a Refused, never another " \
      "exception",
      unexpected.empty?, unexpected.first(3).join("\n"))

Dir.mktmpdir("launcher-parts-test") do |scratch|
  dir, lock = Session.create_temporary(scratch)
  check("a session is made as .cm2-session. and six random characters, " \
        "mode 0700",
        File.basename(dir).match?(/\A\.cm2-session\.[A-Za-z0-9]{6}\z/) &&
        (File.stat(dir).mode & 0o777) == 0o700, dir)
  File.open(File.join(dir, "lock")) do |other|
    check("its lock is held from the start",
          other.flock(File::LOCK_EX | File::LOCK_NB) == false)
  end
  Session.write(dir, Session.record_without_image(Clock::EPOCH_S))
  session_file = File.join(dir, "session")
  check("the session file is written mode 0600 and parses back",
        Session.parse(File.read(session_file)).clock_s == Clock::EPOCH_S &&
        (File.stat(session_file).mode & 0o777) == 0o600)
  check("the rewrite leaves no temporary file",
        Dir.children(dir).sort == %w[lock session])

  message = raised(Session::Busy) { Session.open(dir) }&.message
  check("opening a locked session is refused as busy",
        message&.include?("in use"), message)
  lock.close
  handle = Session.open(dir)
  check("an unlocked private session opens with its record",
        handle.record.clock_s == Clock::EPOCH_S)
  handle.release

  File.chmod(0o755, dir)
  message = raised(Session::Refused) { Session.open(dir) }&.message
  check("a session directory of mode 0755 is refused",
        message&.include?("mode 0755"), message)
  File.chmod(0o700, dir)
  link = File.join(scratch, "link")
  File.symlink(dir, link)
  message = raised(Session::Refused) { Session.open(link) }&.message
  check("a session directory that is a symbolic link is refused",
        message&.include?("symbolic link"), message)
  File.unlink(File.join(dir, "lock"))
  message = raised(Session::Refused) { Session.open(dir) }&.message
  check("a session without its lock file is refused",
        message&.include?("lock"), message)
end

# Opening a session leaves no descriptor behind on a refusal, and holds
# exactly its lock's on success.
Dir.mktmpdir("launcher-lock-test") do |scratch|
  dir, held = Session.create_temporary(scratch)
  Session.write(dir, Session.record_without_image(Clock::EPOCH_S))
  open_descriptors = -> { Dir.children("/dev/fd").size }
  before_busy = open_descriptors.call
  busy = raised(Session::Busy) { Session.open(dir) }
  after_busy = open_descriptors.call
  held.close
  before_open = open_descriptors.call
  handle = Session.open(dir)
  while_open = open_descriptors.call
  handle.release
  check("opening a busy session leaves no descriptor open, and an open " \
        "session holds one, its lock's",
        busy && after_busy == before_busy && while_open == before_open + 1 &&
        open_descriptors.call == before_open,
        [before_busy, after_busy, before_open, while_open])
end

# Undoing a created session that has taken its name removes it under a
# fresh temporary name with its lock still held, so no run can open it
# by its name, or take its lock, while it goes; release then closes the
# lock.
Dir.mktmpdir("launcher-undo-test") do |scratch|
  final = File.join(scratch, "sess")
  handle = Session.create(File.join(scratch, "sess"),
                          Session.record_without_image(Clock::EPOCH_S))
  handle.rewrite(handle.record)
  handle.take_name
  seen_at_removal = nil
  observer = Module.new do
    define_method(:rm_r) do |path, **options|
      if seen_at_removal.nil? && File.exist?(File.join(path, "lock"))
        lock_free = File.open(File.join(path, "lock")) do |lock|
          lock.flock(File::LOCK_EX | File::LOCK_NB)
        end
        seen_at_removal = { name_left: File.exist?(final),
                            temporary: File.basename(path),
                            lock_free: lock_free }
      end
      super(path, **options)
    end
  end
  FileUtils.singleton_class.prepend(observer)
  handle.undo
  lock_open_after_undo = !handle.lock_for_child.closed?
  handle.release
  check("undo removes a named session under a fresh temporary name, its " \
        "lock held, and release closes the lock last",
        seen_at_removal && !seen_at_removal[:name_left] &&
        seen_at_removal[:temporary].start_with?(Session::TEMPORARY_PREFIX) &&
        seen_at_removal[:lock_free] == false && lock_open_after_undo &&
        handle.lock_for_child.closed? && Dir.children(scratch).empty?,
        [seen_at_removal, Dir.children(scratch)])
end

# Undo never removes a named session by its name: when the rename to a
# temporary name fails, it raises, naming the step, and the session
# stays whole under its name. A removal that fails raises too.
renames_fail = false
File.singleton_class.prepend(Module.new do
  define_method(:rename) do |source, target|
    raise Errno::EXDEV, source if renames_fail

    super(source, target)
  end
end)
Dir.mktmpdir("launcher-undo-test") do |scratch|
  final = File.join(scratch, "sess")
  handle = Session.create(File.join(scratch, "sess"),
                          Session.record_without_image(Clock::EPOCH_S))
  handle.rewrite(handle.record)
  handle.take_name
  renames_fail = true
  error = raised(StandardError) { handle.undo }
  renames_fail = false
  check("undo raises when a named session cannot be renamed away, and " \
        "leaves it whole under its name",
        error&.message&.include?("rename") &&
        Dir.children(final).sort == %w[lock session] &&
        Dir.children(scratch) == ["sess"],
        [error, Dir.children(scratch)])
  handle.release

  handle = Session.create(File.join(scratch, "sess"),
                          Session.record_without_image(Clock::EPOCH_S))
  sealed = File.join(handle.dir, "sealed")
  Dir.mkdir(sealed)
  File.write(File.join(sealed, "inside"), "")
  File.chmod(0o500, sealed)
  error = raised(StandardError) { handle.undo }
  File.chmod(0o700, sealed)
  check("undo raises when a created session cannot be removed",
        error&.message&.include?("remove"), error)
  handle.release
end

# ---- Image header ---------------------------------------------------------

def header_with(offset, bytes)
  header = CREATED_HEADER.dup
  header[offset, bytes.bytesize] = bytes.b
  header
end

def header_refusal(head, file_size = FIXTURE_FILE_SIZE)
  Image.check_header(head, file_size)
  nil
rescue Image::Refused => e
  e.message
end

check("qemu-img's header passes with its virtual size",
      Image.check_header(CREATED_HEADER, FIXTURE_FILE_SIZE) == 64 << 20)
{
  "a wrong magic" => [header_with(0, "QFI\xfa"), "magic"],
  "version 2" =>
    [header_with(4, [2].pack("N")), "version (bytes 4-7) is 2"],
  "a backing-file offset" =>
    [header_with(8, [0x210].pack("Q>")), "backing file: its offset"],
  "a backing-file size" =>
    [header_with(16, [0x42].pack("N")), "backing file: its size"],
  "an external data file" =>
    [header_with(72, [4].pack("Q>")), "bit 2, an external data file"],
  "incompatible bit 0" => [header_with(72, [1].pack("Q>")), "feature bit 0"],
  "incompatible bit 63" =>
    [header_with(72, [1 << 63].pack("Q>")), "feature bit 63"],
  "a header length of 103" =>
    [header_with(100, [103].pack("N")), "less than 104"],
  "a virtual size of 2^63" =>
    [header_with(24, [1 << 63].pack("Q>")), "more than 2^63 - 1"],
  "a short header" =>
    [CREATED_HEADER.byteslice(0, 103), "shorter than the 104-byte"]
}.each do |name, (head, words)|
  message = header_refusal(head)
  check("an image header with #{name} is refused, naming it",
        message&.include?(words), message)
end
message = header_refusal(CREATED_HEADER, 111)
check("a header longer than its file is refused",
      message&.include?("longer than the 111-byte file"), message)

# ---- Backing chains -------------------------------------------------------

def layer_with(layer, offset, bytes)
  layer = layer.dup
  layer[offset, bytes.bytesize] = bytes.b
  layer
end

def layer_refusal(head, file_size = head.bytesize)
  Image.check_layer(head, file_size)
  nil
rescue Image::Refused => e
  e.message
end

layer = Image.check_layer(qcow2_layer, LAYER_BYTES)
check("a layer without a backing name passes with its virtual size",
      layer.virtual_size == 64 << 20 && layer.backing_name.nil? &&
      layer.backing_format.nil?, layer.inspect)
layer = Image.check_layer(qcow2_layer(backing: "../b/base.qcow2"),
                          LAYER_BYTES)
check("a layer's backing name and backing format are read",
      layer.backing_name == "../b/base.qcow2" &&
      layer.backing_format == "qcow2", layer.inspect)
check("a layer may set the incompatible bits QEMU knows but bit 2",
      [0, 1, 3, 4].all? do |bit|
        layer_refusal(qcow2_layer(incompatible: 1 << bit)).nil?
      end)
backed = qcow2_layer(backing: "base.qcow2")
{
  "an external data file" =>
    [qcow2_layer(incompatible: 4), "bit 2 (bytes 72-79), an external data"],
  "incompatible bit 5" =>
    [qcow2_layer(incompatible: 1 << 5), "bit 5 (bytes 72-79 are " \
                                         "0x0000000000000020), which QEMU"],
  "cluster bits 8" =>
    [layer_with(qcow2_layer, 20, [8].pack("N")), "are 8, outside 9 to 21"],
  "cluster bits 22" =>
    [layer_with(qcow2_layer, 20, [22].pack("N")), "are 22, outside 9 to 21"],
  "a backing name past a 512-byte cluster" =>
    [layer_with(backed, 20, [9].pack("N")), "is 528, past the 512-byte"],
  "a backing name of 0 bytes" =>
    [layer_with(backed, 16, [0].pack("N")), "size (bytes 16-19) is 0"],
  "a backing name of 1,024 bytes" =>
    [layer_with(backed, 16, [1024].pack("N")), "is 1024, not 1 to 1023"],
  "a backing name past the file's end" =>
    [backed.byteslice(0, LAYER_BACKING_OFFSET + 5), "past the file's end"],
  "a NUL in the backing name" =>
    [layer_with(backed, LAYER_BACKING_OFFSET + 2, "\0"), "a NUL byte"],
  "a backing format of 16 bytes" =>
    [qcow2_layer(backing: "base.qcow2", backing_format: "q" * 16),
     "extension is 16 bytes, more than 15"],
  "an extension longer than the extensions" =>
    [layer_with(qcow2_layer, 112, [1, 1 << 20].pack("NN")),
     "at byte 112 is 1048576 bytes"],
  "an extension header cut by the backing name" =>
    [layer_with(layer_with(layer_with(backed, 8, [116].pack("Q>")),
                           16, [4].pack("N")), 116, "abcd"),
     "at byte 112 runs past"],
  "a wrong magic" => [layer_with(qcow2_layer, 0, "\0\0\0\0"), "magic"],
  "version 1" =>
    [layer_with(qcow2_layer, 4, [1].pack("N")), "is 1, not 2 or 3"],
  "version 4" =>
    [layer_with(qcow2_layer, 4, [4].pack("N")), "is 4, not 2 or 3"],
  # QEMU refuses a header longer than its cluster (block/qcow2.c:1481).
  "a header length past a 512-byte cluster" =>
    [layer_with(layer_with(qcow2_layer, 20, [9].pack("N")), 100,
                [520].pack("N")), "is 520, more than the 512-byte cluster"]
}.each do |name, (head, words)|
  message = layer_refusal(head)
  check("a layer with #{name} is refused, naming it",
        message&.include?(words), message)
end

# A version 2 layer has no feature fields and no header length: QEMU
# reads its features as 0 and its header as the 72 bytes before version
# 3's fields, so its extensions begin at byte 72 (block/qcow2.c:1460-1466).
# The backing-format extension's type and length then fill bytes 72-79,
# which as version 3's incompatible features would set bit 2.
def layer_or_refusal(head)
  Image.check_layer(head, head.bytesize)
rescue Image::Refused => e
  e.message
end

layer = layer_or_refusal(qcow2_layer(version: 2))
check("a version 2 layer without a backing name passes with its virtual " \
      "size",
      layer.is_a?(Image::Layer) && layer.virtual_size == 1 << 20 &&
      layer.backing_name.nil? && layer.backing_format.nil?, layer.inspect)
layer = layer_or_refusal(qcow2_layer(version: 2, backing: "../b/base.qcow2"))
check("a version 2 layer's backing name and its backing format, in an " \
      "extension at byte 72, are read, the extension not taken for " \
      "feature bits",
      layer.is_a?(Image::Layer) && layer.backing_name == "../b/base.qcow2" &&
      layer.backing_format == "qcow2", layer.inspect)
message = layer_refusal(qcow2_layer(version: 2, backing: "base.qcow2",
                                    backing_format: "q" * 16))
check("a version 2 layer's extensions get the bounds of version 3's",
      message&.include?("extension is 16 bytes, more than 15"), message)
message = header_refusal(qcow2_layer(version: 2), LAYER_BYTES)
check("the header check of a disk QEMU is given still refuses version 2",
      message&.include?("version (bytes 4-7) is 2, not 3"), message)

Dir.mktmpdir("launcher-chain-test") do |scratch|
  scratch = File.realpath(scratch)
  layer_file = lambda do |path, **options|
    FileUtils.mkdir_p(File.dirname(path))
    File.binwrite(path, qcow2_layer(**options))
    path
  end
  # The real paths of the chain from source, or the refusal's message.
  walked = lambda do |source|
    Chain.walk(source) { |links| links.map(&:path) }
  rescue Chain::Refused => e
    e.message
  end
  refusal = lambda do |source|
    Chain.walk(source) { nil }
  rescue Chain::Refused => e
    e.message
  end

  base = layer_file.call("#{scratch}/b/base.qcow2")
  mid = layer_file.call("#{scratch}/a/mid.qcow2", backing: "../b/base.qcow2",
                                                  version: 2)
  top = layer_file.call("#{scratch}/top.qcow2", backing: mid)
  kept_files = nil
  walked_chain = Chain.walk(top) do |links|
    kept_files = links.map(&:file)
    name = Chain.qemu_name(links)
    descriptors = Chain.descriptors(links)
    held = links.map { |link| [link.file.stat.ino, link.file.pos] }
    [links.map(&:path), links.last.reached_name, name, descriptors, held]
  end
  paths, last_reached_name, name, descriptors, held = walked_chain
  check("a chain is walked through an absolute and a relative backing name, " \
        "the relative one in a version 2 layer",
        paths == [top, mid, base] &&
        last_reached_name == "#{scratch}/a/../b/base.qcow2", walked_chain)
  check("the walk keeps each file it checked open, at offset 0, and closes " \
        "them all when its block ends",
        held == [top, mid, base].map { |path| [File.stat(path).ino, 0] } &&
        kept_files.all?(&:closed?), held)
  node = JSON.parse(name.delete_prefix("json:"))
  files = []
  while node
    files << node.dig("file", "filename") if node["driver"] == "qcow2" &&
                                              node.dig("file", "driver") ==
                                              "file"
    node = node["backing"]
  end
  check("qemu-img's name for a chain nests a qcow2 node per file, each " \
        "named by its descriptor, ending in backing null",
        files == %w[/dev/fd/3 /dev/fd/4 /dev/fd/5] &&
        name.match?(/"backing":null\}\}\}\z/) &&
        descriptors.keys == [3, 4, 5], name)
  refused_files = []
  Chain.singleton_class.prepend(Module.new do
    define_method(:open_level) do |*arguments|
      super(*arguments).tap { |file, _| refused_files << file }
    end
  end)
  refusal.call(layer_file.call("#{scratch}/z/top.qcow2", backing: "gone"))
  check("a refused walk closes every file it opened",
        refused_files.size == 1 && refused_files.all?(&:closed?))

  Dir.chdir(File.join(scratch, "a")) do
    check("a relative source is resolved against the working directory",
          walked.call("mid.qcow2") == [mid, base])
  end

  # QEMU resolves a relative name against the name it reached the image
  # by, not against the file a link points at.
  layer_file.call("#{scratch}/real/top.qcow2", backing: "base.qcow2")
  FileUtils.mkdir_p("#{scratch}/links")
  File.symlink("../real/top.qcow2", "#{scratch}/links/top.qcow2")
  links_base = layer_file.call("#{scratch}/links/base.qcow2")
  check("a relative backing name is resolved against the link's directory",
        walked.call("#{scratch}/links/top.qcow2") ==
        ["#{scratch}/real/top.qcow2", links_base],
        walked.call("#{scratch}/links/top.qcow2"))

  colon = layer_file.call("#{scratch}/c/x:y.qcow2")
  layer_file.call("#{scratch}/c/top.qcow2", backing: "./x:y.qcow2")
  check("a colon after a slash is part of a plain path",
        walked.call("#{scratch}/c/top.qcow2") ==
        ["#{scratch}/c/top.qcow2", colon])

  {
    "a json: backing name" =>
      [{ backing: 'json:{"driver":"file","filename":"/etc/passwd"}' },
       "level 0 of the chain, #{scratch}/hostile.qcow2: its backing name " \
       "\"json:"],
    "a protocol backing name" =>
      [{ backing: "nbd:localhost:10809" },
       "is a name with the protocol prefix \"nbd:\""],
    "a raw backing format" =>
      [{ backing: "base.qcow2", backing_format: "raw" },
       "names its backing file's format \"raw\", not qcow2"]
  }.each do |name, (options, words)|
    hostile = layer_file.call("#{scratch}/hostile.qcow2", **options)
    message = refusal.call(hostile)
    check("a chain with #{name} is refused, naming the level",
          message&.include?(words), message)
    File.unlink(hostile)
  end

  layer_file.call("#{scratch}/d/data.qcow2", incompatible: 4)
  layer_file.call("#{scratch}/d/mid.qcow2", backing: "data.qcow2")
  layer_file.call("#{scratch}/d/top.qcow2", backing: "mid.qcow2")
  message = refusal.call("#{scratch}/d/top.qcow2")
  check("an external data file two levels down is refused, naming level 2",
        message&.include?("level 2 of the chain, #{scratch}/d/data.qcow2") &&
        message.include?("an external data file"), message)

  FileUtils.mkdir_p("#{scratch}/r")
  File.write("#{scratch}/r/raw.img", "raw bytes " * 20)
  layer_file.call("#{scratch}/r/top.qcow2", backing: "raw.img")
  message = refusal.call("#{scratch}/r/top.qcow2")
  check("a raw backing file is refused at its level by its magic",
        message&.include?("level 1 of the chain, #{scratch}/r/raw.img") &&
        message.include?("magic"), message)

  layer_file.call("#{scratch}/l/a.qcow2", backing: "b.qcow2")
  layer_file.call("#{scratch}/l/b.qcow2", backing: "a.qcow2")
  message = refusal.call("#{scratch}/l/a.qcow2")
  check("a chain that loops is refused, naming both levels",
        message&.include?("level 2 of the chain") &&
        message.include?("the file of level 0 again"), message)
  layer_file.call("#{scratch}/l/self.qcow2", backing: "self.qcow2")
  message = refusal.call("#{scratch}/l/self.qcow2")
  check("an image that backs itself is refused",
        message&.include?("the file of level 0 again"), message)
  layer_file.call("#{scratch}/l/c.qcow2", backing: "hard.qcow2")
  File.link("#{scratch}/l/c.qcow2", "#{scratch}/l/hard.qcow2")
  message = refusal.call("#{scratch}/l/c.qcow2")
  check("a loop through a hard link is found by the file's identity",
        message&.include?("the file of level 0 again"), message)

  deep = "#{scratch}/deep"
  layer_file.call("#{deep}/16.qcow2")
  15.downto(1) do |level|
    layer_file.call("#{deep}/#{level}.qcow2", backing: "#{level + 1}.qcow2")
  end
  check("a chain of 16 images is walked",
        walked.call("#{deep}/1.qcow2") ==
        (1..16).map { |level| "#{deep}/#{level}.qcow2" })
  layer_file.call("#{deep}/16.qcow2", backing: "17.qcow2")
  layer_file.call("#{deep}/17.qcow2")
  message = refusal.call("#{deep}/1.qcow2")
  check("a chain of 17 images is refused at level 15",
        message&.include?("level 15 of the chain") &&
        message.include?("at most 16 images"), message)

  layer_file.call("#{scratch}/m/top.qcow2", backing: "absent.qcow2")
  message = refusal.call("#{scratch}/m/top.qcow2")
  check("a backing file that does not exist is refused, naming its level",
        message&.include?("level 1 of the chain, #{scratch}/m/absent.qcow2") &&
        message.include?("No such file"), message)
  FileUtils.mkdir_p("#{scratch}/f")
  File.mkfifo("#{scratch}/f/fifo")
  layer_file.call("#{scratch}/f/top.qcow2", backing: "fifo")
  message = refusal.call("#{scratch}/f/top.qcow2")
  check("a FIFO in a chain is refused, naming its level",
        message&.include?("level 1 of the chain, #{scratch}/f/fifo") &&
        message.include?("not a regular file"), message)

  # A hostile backing name may name a device node; the walk refuses it
  # before open(2), whose side effects a device chooses.
  opened = []
  Files.singleton_class.prepend(Module.new do
    define_method(:open_input) do |path, **options, &block|
      opened << path
      super(path, **options, &block)
    end
  end)
  layer_file.call("#{scratch}/dev/top.qcow2", backing: "/dev/null")
  message = refusal.call("#{scratch}/dev/top.qcow2")
  check("a device node in a chain is refused before it is opened",
        message&.include?("level 1 of the chain, /dev/null") &&
        message.include?("not a regular file") &&
        opened == ["#{scratch}/dev/top.qcow2"], [message, opened])
end

# ---- Files ----------------------------------------------------------------

Dir.mktmpdir("launcher-parts-test") do |scratch|
  fifo = File.join(scratch, "fifo")
  File.mkfifo(fifo)
  message = Timeout.timeout(time_bound(5)) do
    raised(Files::Refused) { Files.open_input(fifo, max_bytes: 10) { nil } }
  end&.message
  check("a FIFO without a writer is refused at once, naming the rule",
        message&.include?("not a regular file"), message)
  message = raised(Files::Refused) do
    Files.open_input(scratch, max_bytes: 10) { nil }
  end&.message
  check("a directory is refused",
        message&.include?("not a regular file"), message)
  message = raised(Files::Refused) do
    Files.open_input("/dev/null", max_bytes: 10) { nil }
  end&.message
  check("/dev/null is refused",
        message&.include?("not a regular file"), message)
  file = File.join(scratch, "eleven")
  File.write(file, "x" * 11)
  message = raised(Files::Refused) do
    Files.open_input(file, max_bytes: 10) { nil }
  end&.message
  check("a file one byte over its limit is refused, naming both",
        message&.include?("11 bytes, more than the 10-byte"), message)
  link = File.join(scratch, "link")
  File.symlink(file, link)
  check("with nofollow a symbolic link is refused",
        raised(Files::Refused) do
          Files.open_input(link, max_bytes: 100, nofollow: true) { nil }
        end)
  check("flush_file flushes a regular file and refuses a symbolic link",
        raised(StandardError) { Files.flush_file(file, max_bytes: 100) }.nil? &&
        raised(Files::Refused) { Files.flush_file(link, max_bytes: 100) })
  opened = nil
  size = Files.open_input(file, max_bytes: 11) do |io, stat|
    opened = io
    stat.size
  end
  check("a regular file within its limit is yielded with its stat, and " \
        "closed after",
        size == 11 && opened.closed?)
  raised(RuntimeError) do
    Files.open_input(file, max_bytes: 11) do |io, _|
      opened = io
      raise "block"
    end
  end
  check("the file is closed when the block raises", opened.closed?)
  hash, head, stat = Files.sha256_input(file, max_bytes: 11)
  check("sha256_input gives the hash, the head and the stat",
        hash == Digest::SHA256.hexdigest("x" * 11) && head == "x" * 11 &&
        stat.size == 11)
  # A file that grows past its limit after the funnel's stat: the reads
  # stop one byte past the limit and refuse it.
  File.write(file, "x" * 10)
  $grow_after_stat = 1 << 20
  grown_read = raised(Files::Refused) do
    Files.read_input(file, max_bytes: 10)
  end
  File.write(file, "x" * 10)
  grown_hash = raised(Files::Refused) do
    Files.sha256_input(file, max_bytes: 10)
  end
  File.write(file, "x" * 10)
  grown_tail = Files.tail_lines(file, count: 5, tail_bytes: 4096)
  $grow_after_stat = nil
  check("tail_lines reads at most tail_bytes of a file that grows after " \
        "the stat",
        grown_tail.size == 1 && grown_tail.first.count("xy") <= 4096,
        grown_tail.map(&:bytesize))
  check("read_input refuses a file that grows past its limit after the " \
        "stat",
        grown_read&.message&.include?("grew past the 10-byte limit"),
        grown_read&.message)
  check("sha256_input refuses a file that grows past its limit after the " \
        "stat",
        grown_hash&.message&.include?("grew past the 10-byte limit"),
        grown_hash&.message)
  File.write(file, "x" * 10)
  check("a file of exactly its limit is read whole",
        Files.read_input(file, max_bytes: 10) == "x" * 10)
  File.write(file, "x" * 11)
  missing = File.join(scratch, "missing")
  refused = raised(Files::Refused) do
    Files.open_input(missing, max_bytes: 1) { nil }
  end
  check("a missing file's refusal names the path and the error, and " \
        "carries the open's error",
        refused&.message == "#{missing}: cannot open: No such file or " \
                            "directory" &&
        refused.open_error.is_a?(Errno::ENOENT), refused.inspect)
  refused = raised(Files::Refused) do
    Files.open_input(file, max_bytes: 10) { nil }
  end
  check("a refusal by a check on the open file carries no open error",
        refused && refused.open_error.nil?, refused.inspect)
end

Dir.mktmpdir("launcher-parts-test") do |scratch|
  created = File.join(scratch, "created")
  Files.create_exclusive(created) { |file| file.write("one") }
  check("create_exclusive makes a file of mode 0600",
        File.read(created) == "one" &&
        (File.stat(created).mode & 0o777) == 0o600)
  check("create_exclusive refuses a file that exists",
        raised(Errno::EEXIST) { Files.create_exclusive(created) { nil } })
  dangling = File.join(scratch, "dangling")
  File.symlink(File.join(scratch, "nowhere"), dangling)
  check("create_exclusive never creates through a symbolic link",
        raised(SystemCallError) { Files.create_exclusive(dangling) { nil } } &&
        !File.exist?(File.join(scratch, "nowhere")))

  appended = File.join(scratch, "appended")
  Files.open_append(appended) { |file| file.write("one\n") }
  Files.open_append(appended) { |file| file.write("two\n") }
  check("open_append creates a file of mode 0600, then appends to it",
        File.read(appended) == "one\ntwo\n" &&
        (File.stat(appended).mode & 0o777) == 0o600)
  refused = raised(Files::Refused) { Files.open_append(dangling) { nil } }
  check("open_append never opens through a symbolic link",
        refused&.open_error.is_a?(SystemCallError) &&
        !File.exist?(File.join(scratch, "nowhere")), refused.inspect)
  fifo = File.join(scratch, "log-fifo")
  File.mkfifo(fifo)
  refused = Timeout.timeout(time_bound(5)) do
    raised(Files::Refused) { Files.open_append(fifo) { nil } }
  end
  check("open_append refuses a FIFO without a reader at once",
        !refused.nil?, refused.inspect)
  refused = raised(Files::Refused) { Files.open_append(scratch) { nil } }
  check("open_append refuses a directory", !refused.nil?, refused.inspect)
  refused = raised(Files::Refused) { Files.open_append("/dev/null") { nil } }
  check("open_append refuses a device, naming the rule",
        refused&.message&.include?("not a regular file"), refused.inspect)

  Files.publish(scratch, "published", "first\n", replace: false)
  Files.publish(scratch, "published", "second\n", replace: true)
  check("publish writes a file and, with replace, replaces it",
        File.read(File.join(scratch, "published")) == "second\n" &&
        (File.stat(File.join(scratch, "published")).mode & 0o777) == 0o600)
  failure = raised(Files::WriteFailed) do
    Files.publish(scratch, "published", "third\n", replace: false)
  end
  check("publish without replace refuses a name that exists, at link, " \
        "and leaves the file as it was",
        failure&.step == "link" &&
        File.read(File.join(scratch, "published")) == "second\n", failure)
  Dir.mkdir(File.join(scratch, "occupied"))
  File.write(File.join(scratch, "occupied", "inside"), "x")
  failure = raised(Files::WriteFailed) do
    Files.publish(scratch, "occupied", "text\n", replace: true)
  end
  check("a rename that fails names its step and leaves the target",
        failure&.step == "rename" &&
        File.directory?(File.join(scratch, "occupied")), failure)
  interrupted = raised(RuntimeError) do
    Files.publish(scratch, "published", "fourth\n", replace: true,
                  interrupt: -> { raise "cancel" })
  end
  check("publish whose interrupt raises, after the flush and before the " \
        "name, leaves the file as it was",
        interrupted&.message == "cancel" &&
        File.read(File.join(scratch, "published")) == "second\n",
        interrupted)
  check("publish leaves no temporary file, whether it succeeded or failed",
        Dir.children(scratch).none? { |name| name.start_with?(".") },
        Dir.children(scratch))
end

# The source rules (design-frontend.md section 10.4). files.rb is the one
# file of the library that opens a path, and child.rb the one that starts
# a process. Every other file is parsed with Ripper:
#
# - a call on a constant is allowed only on the library's own constants
#   (Cm2fe and everything defined in it) and on the receivers of
#   FOREIGN_RECEIVERS, each with its short list of methods that open no
#   file outside the funnels; a call on any other constant (PTY, JSON's
#   load_file, Tempfile, Logger, Zlib, Dir.glob, ...) fails the test, and
#   so does open, bare or on self;
# - system, exec, spawn, fork and popen, bare or on Kernel, Process, IO
#   or File, any call on Open3, and backticks fail it outside child.rb.
#
# The rules are a tripwire for direct calls, not a proof: a deliberate
# evasion (method(:open), const_get, a local alias of a class, a call on
# a variable that holds a class) is outside them, and the funnels' own
# checks stay what makes the rules hold. xchg.rb's two readers predate the
# funnel and are exempt by name until they move onto Files.open_input
# (TODO.md).
require "ripper"

DIGEST_METHODS = %w[new hexdigest digest base64digest].freeze
FOREIGN_RECEIVERS = {
  "Data" => %w[define],
  "Digest" => DIGEST_METHODS,
  # A directory's names are listed one way, with Dir.children, which
  # returns them and holds no handle open; Dir.foreach, Dir.each_child,
  # Dir.entries, Dir.open and Dir.glob stay off the list.
  "Dir" => %w[children empty? mkdir mktmpdir pwd rmdir],
  "File" => %w[basename chmod directory? dirname executable? exist?
               expand_path file? join link lstat realpath rename symlink?
               unlink],
  "FileUtils" => %w[mkdir_p rm_f rm_r rm_rf],
  # Only the key module may compute a tag; test-launcher-key.rb checks
  # that no other file names HMAC.
  "HMAC" => %w[digest],
  "IO" => %w[pipe select],
  "JSON" => %w[generate],
  "Kernel" => %w[format],
  "OpenSSL" => %w[fixed_length_secure_compare],
  "Process" => %w[clock_gettime euid kill spawn waitpid waitpid2],
  "RUBY_PLATFORM" => %w[include?],
  # The panel module runs the viewer with the launcher's own interpreter.
  "RbConfig" => %w[ruby],
  "Regexp" => %w[escape new],
  "SHA256" => DIGEST_METHODS,
  "SecureRandom" => %w[alphanumeric hex random_bytes],
  "Set" => %w[new],
  "Signal" => %w[list trap],
  "String" => %w[new],
  "Struct" => %w[new],
  "SystemCallError" => %w[new],
  "Time" => %w[at now],
  # The console driver's client connects to QEMU's console socket.
  "UNIXSocket" => %w[new pair]
}.freeze
SUBPROCESS_METHODS = %w[system exec spawn fork popen].freeze
SUBPROCESS_RECEIVERS = %w[Kernel Process IO File].freeze
FUNNEL_EXEMPT_METHODS = { "xchg.rb" => %w[copy_host_file open_disk] }.freeze

# Cm2fe and every module and class defined in it, walked once every file
# of the library has been loaded.
def library_modules(scope = Cm2fe, found = [Cm2fe])
  scope.constants(false).each do |name|
    value = scope.const_get(name, false)
    next unless value.is_a?(Module) && value.name == "#{scope.name}::#{name}"

    found << value
    library_modules(value, found)
  end
  found
end

Dir.glob(File.join(LIBRARY_DIR, "cm2fe", "*.rb")).each { |path| require path }
LIBRARY_MODULES = library_modules.freeze

# Whether name is Cm2fe or a constant one of its modules defines, a
# private one included. A call on one runs the library's own code, which
# the rules check where it is defined.
def library_constant?(name)
  name == "Cm2fe" ||
    LIBRARY_MODULES.any? { |scope| scope.const_defined?(name, false) }
end

# The constant or keyword a call is made on: File, ::File and Foo::File
# all give "File", self gives "self".
def receiver_name(node)
  case node&.first
  when :var_ref, :top_const_ref
    %i[@const @kw].include?(node[1][0]) ? node[1][1] : nil
  when :const_path_ref
    node[2][1]
  end
end

# Walk sexp, yielding each call as [receiver or nil, method, enclosing
# method], and each backtick string as [nil, "`", enclosing method].
def each_call(sexp, enclosing = nil, &block)
  return unless sexp.is_a?(Array)

  enclosing = sexp[1][1] if sexp[0] == :def
  enclosing = sexp[3][1] if sexp[0] == :defs
  case sexp[0]
  when :call, :command_call
    method = sexp[3].is_a?(Array) ? sexp[3][1] : nil
    yield receiver_name(sexp[1]), method, enclosing if method
  when :fcall, :command, :vcall
    yield nil, sexp[1][1], enclosing if sexp[1].is_a?(Array)
  when :xstring_literal
    yield nil, "`", enclosing
  end
  sexp.each { |child| each_call(child, enclosing, &block) }
end

# Whether a call of method on receiver, a constant's name, a keyword or
# nil for any other value, may open a path.
def opening_call?(receiver, method)
  return method == "open" unless receiver&.match?(/\A[A-Z]/)
  return !FOREIGN_RECEIVERS[receiver].include?(method) \
    if FOREIGN_RECEIVERS.key?(receiver)

  !library_constant?(receiver)
end

# Every call in sexp that may open a path, as ["Receiver.method",
# enclosing method].
def opening_calls(sexp)
  found = []
  each_call(sexp) do |receiver, method, enclosing|
    next unless opening_call?(receiver, method)

    found << ["#{receiver || '(bare)'}.#{method}", enclosing]
  end
  found
end

# Every call in sexp that may start a process.
def subprocess_calls(sexp)
  found = []
  each_call(sexp) do |receiver, method, enclosing|
    starts = method == "`" || receiver == "Open3" ||
             (SUBPROCESS_METHODS.include?(method) &&
              (receiver.nil? || SUBPROCESS_RECEIVERS.include?(receiver)))
    found << ["#{receiver || '(bare)'}.#{method}", enclosing] if starts
  end
  found
end

{
  "File.open with a block and no parentheses" =>
    "File.open name do |f| f.read end",
  "File.open with a brace block" => "File.open(name) { |f| f.read }",
  "File.open with creation flags" =>
    "File.open(name, File::CREAT | File::EXCL | File::WRONLY, 0o600)",
  "::File.read" => "::File.read(name)",
  "File::open" => "File::open(name)",
  "a bare open" => "open(name)",
  "a bare open without parentheses" => "open name",
  "self.open" => "self.open(name)",
  "IO.sysopen" => "IO.sysopen(name)",
  "IO.copy_stream" => "IO.copy_stream(name, other)",
  "File.write" => "File.write(name, text)",
  "File.copy_stream" => "File.copy_stream(name, other)",
  "Kernel.open" => "Kernel.open(name)",
  "File.send(:open)" => "File.send(:open, name)",
  "File.send(:basename)" => "File.send(:basename, name)",
  "Digest::SHA256.file" => "Digest::SHA256.file(name)",
  "FileUtils.cp" => "FileUtils.cp(a, b)",
  "FileUtils.copy_file" => "FileUtils.copy_file(a, b)",
  "FileUtils.touch" => "FileUtils.touch(name)",
  "FileUtils.install" => "FileUtils.install(a, b)",
  "Pathname.new" => "Pathname.new(name).read",
  "PTY.spawn" => "PTY.spawn('ls')",
  "JSON.load_file" => "JSON.load_file(name)",
  "YAML.load_file" => "YAML.load_file(name)",
  "Tempfile.new" => "Tempfile.new(name)",
  "Logger.new" => "Logger.new(name)",
  "Zlib::GzipReader.open" => "Zlib::GzipReader.open(name)",
  "Dir.glob" => "Dir.glob(pattern)",
  "Dir.open" => "Dir.open(name)",
  "Dir.foreach" => "Dir.foreach(name) { nil }",
  "Dir.each_child" => "Dir.each_child(name) { nil }",
  "Dir.entries" => "Dir.entries(name)",
  "Marshal.load" => "Marshal.load(io)"
}.each do |name, source|
  check("the opening rule finds #{name}",
        opening_calls(Ripper.sexp(source)).size == 1,
        opening_calls(Ripper.sexp(source)))
end
flagged = opening_calls(Ripper.sexp("Files.create_exclusive(a); " \
                                     "Session.open(a); " \
                                     "Cm2fe::Image.check_layer(a, b); " \
                                     "File.rename(a, b); FileUtils.rm_r(a); " \
                                     "Digest::SHA256.new"))
check("the opening rule passes the library's own Files.create_exclusive, " \
      "Session.open and Cm2fe::Image.check_layer, and File.rename, " \
      "FileUtils.rm_r and Digest::SHA256.new", flagged.empty?, flagged)
{
  "a bare system" => "system('ls')",
  "Kernel.system" => "Kernel.system('ls')",
  "a bare spawn" => "spawn('ls')",
  "Process.spawn" => "Process.spawn('ls')",
  "a bare exec" => "exec('ls')",
  "Process.fork" => "Process.fork { nil }",
  "IO.popen" => "IO.popen(['ls'])",
  "File.popen" => "File.popen('ls')",
  "Open3.capture2" => "Open3.capture2('ls')",
  "backticks" => "`ls`",
  "%x()" => "%x(ls)"
}.each do |name, source|
  check("the subprocess rule finds #{name}",
        subprocess_calls(Ripper.sexp(source)).size == 1,
        subprocess_calls(Ripper.sexp(source)))
end
check("the subprocess rule passes Child.spawn and Child.run_short",
      subprocess_calls(Ripper.sexp("Child.spawn(a, b); " \
                                   "Child.run_short(a, b)")).empty?)

offenders = {}
Dir.glob(File.join(LIBRARY_DIR, "cm2fe", "*.rb")).sort.each do |path|
  name = File.basename(path)
  sexp = Ripper.sexp(File.read(path))
  unless sexp
    offenders[name] = ["does not parse"]
    next
  end
  exempt = FUNNEL_EXEMPT_METHODS.fetch(name, [])
  calls = []
  unless name == "files.rb"
    calls += opening_calls(sexp).reject { |_, method| exempt.include?(method) }
  end
  calls += subprocess_calls(sexp) unless name == "child.rb"
  offenders[name] = calls unless calls.empty?
end
check("no library file but files.rb opens a path, and none but child.rb " \
      "starts a process", offenders.empty?, offenders.inspect)

# The durable flush reaches the bytes still in Ruby's buffer: they are in
# the file by the time it returns.
Dir.mktmpdir("launcher-flush-test") do |scratch|
  path = File.join(scratch, "flushed")
  size_at_return = Files.create_exclusive(path) do |file|
    file.write("abc")
    Cm2fe::Host.flush_durable(file)
    File.size(path)
  end
  check("the durable flush writes Ruby's buffer before it flushes the drive",
        size_at_return == 3, size_at_return)
end

# A stand-in for the flushed file: it records the calls the flush makes,
# in order, and its fcntl fails with fcntl_error when one is given.
class FlushStandIn
  attr_reader :calls

  def initialize(fcntl_error = nil)
    @fcntl_error = fcntl_error
    @calls = []
  end

  def flush
    @calls << :flush
  end

  def fcntl(command)
    @calls << [:fcntl, command]
    raise @fcntl_error if @fcntl_error

    0
  end

  def fsync
    @calls << :fsync
    0
  end
end

# One durable flush of a stand-in: how it ended, :returned or the class
# of the error it raised, and the calls it made.
FlushResult = Struct.new(:outcome, :calls)

def flush_result(fcntl_error, macos:)
  io = FlushStandIn.new(fcntl_error)
  outcome = begin
    Cm2fe::Host.flush_durable(io, macos: macos)
    :returned
  rescue SystemCallError => e
    e.class
  end
  FlushResult.new(outcome, io.calls)
end

fullfsync = [:fcntl, Cm2fe::Host::F_FULLFSYNC]
[
  ["on macOS the durable flush uses F_FULLFSYNC alone",
   flush_result(nil, macos: true),
   FlushResult.new(:returned, [:flush, fullfsync])],
  ["elsewhere the durable flush uses fsync alone",
   flush_result(nil, macos: false),
   FlushResult.new(:returned, %i[flush fsync])],
  *Cm2fe::Host::FULLFSYNC_UNSUPPORTED.map do |error|
    ["a file system without F_FULLFSYNC (#{error.name}) gets fsync",
     flush_result(error.new, macos: true),
     FlushResult.new(:returned, [:flush, fullfsync, :fsync])]
  end,
  ["an I/O error from F_FULLFSYNC is raised, with no fsync after it",
   flush_result(Errno::EIO.new, macos: true),
   FlushResult.new(Errno::EIO, [:flush, fullfsync])]
].each do |name, result, expected|
  check(name, result == expected, result.to_a.inspect)
end

# ---- Control channel ------------------------------------------------------

STORE = "ab" * 32
CONFIG = "cd" * 32

# A channel fed lines, with requests sent at given points: each element of
# script is a line from the machine or [:request, word]. Returns the
# reports passed on, and the exception raised, if any.
def drive(script)
  launcher_end, machine_end = UNIXSocket.pair
  channel = Control::Channel.new(launcher_end)
  passed = []
  error = nil
  script.each do |step|
    if step.is_a?(Array)
      channel.request(step[1])
      machine_end.read_nonblock(100)
    else
      machine_end.write("#{step}\n")
    end
    channel.each_report do |report|
      passed << (report == :channel_end ? :channel_end : report.word)
    end
  end
  [passed, nil, channel]
rescue Control::Malformed => e
  error = e
  [passed, error, channel]
ensure
  machine_end&.close
end

OPENING = ["cm2-control 1", "ready #{CONFIG} none"].freeze

# Call each_report as the launcher's loop does, once a pass, each call
# one read, until the channel has been read to its end, at most limit
# times.
def read_through(channel, limit: 100, &block)
  limit.times do
    channel.each_report(&block)
    break unless channel.open?
  end
end

passed, error, channel = drive([*OPENING, "time 1000", "time 2000",
                                "ended exit none #{STORE} none",
                                "warning a\\x20b", "end 5 clean"])
check("a whole run's reports pass in order",
      error.nil? &&
      passed == %w[cm2-control ready time time ended warning end],
      [passed, error])
check("the reader keeps ready, ended, the warnings and end",
      channel.ready == { config: CONFIG, time_ns: nil } &&
      channel.ended[:reason] == "exit" && channel.warnings == ["a b"] &&
      channel.final == { final_ns: 5, clock: "clean" })

{
  "a version line of another version" => ["cm2-control 2"],
  "a version line with an extra word" => ["cm2-control 1 x"],
  "an empty first line" => [""]
}.each do |name, script|
  _, error, = drive(script)
  check("#{name} raises WrongVersion",
        error.is_a?(Control::WrongVersion), error)
end

malformed = {
  "an unknown word" => "hello",
  "begun, which is no report" => "begun",
  "a missing word" => "time",
  "an extra word" => "time 5 6",
  "two spaces" => "time  5",
  "a tab" => "time\t5",
  "a byte 0x7f" => "time 5\x7f",
  "a leading zero" => "time 05",
  "a time above 2^63 - 1" => "time #{1 << 63}",
  "an uppercase hash" => "ended exit none #{STORE.upcase} none",
  "an uppercase second hash" =>
    "ended exit none #{STORE},#{STORE.upcase} none",
  "a hash of 63 digits in a list" =>
    "ended exit none #{STORE},#{STORE[1..]} none",
  "a leading comma" => "ended exit none ,#{STORE} none",
  "a trailing comma" => "ended exit none #{STORE}, none",
  "two commas" => "ended exit none #{STORE},,#{STORE} none",
  "a lone comma" => "ended exit none , none",
  "none in a list" => "ended exit none #{STORE},none none",
  "an unknown reason" => "ended crashed none #{STORE} none",
  "a bad escape" => "ended stop 7 #{STORE} a\\x2",
  "an uppercase escape" => "ended stop 7 #{STORE} a\\x2A",
  "a text over 200 bytes" => "ended stop 7 #{STORE} #{'a' * 201}",
  "an unknown clock" => "end 5 dirty",
  "a clean clock without BYE's time" => "end none clean"
}
# Each line comes where its word is in its place, an "end" after an
# "ended", so the refusal is the grammar's.
malformed.each do |name, line|
  before = line.start_with?("end ") ? ["ended exit none #{STORE} none"] : []
  _, error, = drive([*OPENING, *before, line])
  check("a report with #{name} is malformed by its grammar",
        error.is_a?(Control::Malformed) &&
        !error.is_a?(Control::WrongVersion) &&
        error.message.match?(/\A(?:malformed|unknown) report /), error)
end
_, error, = drive([*OPENING, "ended stop 7 #{STORE} #{'\\x0a' * 200}"])
check("200 escaped bytes of text fit a report", error.nil?, error)
_, error, channel = drive([*OPENING, "ended stop 7 #{STORE} \\x6eone"])
check("\\x6eone reads as the text none, and none as no text",
      error.nil? && channel.ended[:text] == "none" &&
      drive([*OPENING, "ended stop 7 #{STORE} none"])[2].ended[:text].nil?)

# STORE is each sequencer's digest, in sequencer order, joined by commas:
# one for a one-sequencer machine, at most four; the reader keeps the
# list, and the result file writes it back as the word it read.
FOUR_STORES = %w[ab ac ad ae].map { |byte| byte * 32 }.freeze
{
  "one digest" => [STORE],
  "four digests" => FOUR_STORES
}.each do |name, digests|
  word = digests.join(",")
  _, error, channel = drive([*OPENING, "ended exit none #{word} none"])
  store = channel.ended&.fetch(:store)
  check("STORE of #{name} reads as the list, in order",
        error.nil? && store == digests, [error, store])
  result_line = Result.text(values.dup.tap { |v| v.control_store = store })
                      .lines.find { |line| line.start_with?("control-store ") }
  check("STORE of #{name} goes into control-store as the word read",
        result_line == "control-store #{word}\n", result_line)
end
_, error, channel = drive([*OPENING, "ended exit none none none"])
check("STORE none reads as no list, and control-store says none",
      error.nil? && channel.ended[:store].nil? &&
      Result.text(values.dup.tap { |v| v.control_store = nil })
            .include?("\ncontrol-store none\n"), error)
five = [*FOUR_STORES, STORE].join(",")
_, error, = drive([*OPENING, "ended exit none #{five} none"])
check("STORE of five digests is malformed, naming the bound",
      error.is_a?(Control::Malformed) &&
      error.message.include?("more than 4 digests"), error)
empty_refusal = begin
  Control::Words.sha256_list_or_none("")
  nil
rescue ArgumentError => e
  e.message
end
check("an empty STORE word is refused as no digests",
      empty_refusal == "no digests", empty_refusal)
many = ([STORE] * 30).join(",")
_, error, = drive([*OPENING, "ended exit none #{many} none"])
check("STORE of 30 digests in one line is malformed, naming the bound",
      error.is_a?(Control::Malformed) &&
      error.message.include?("more than 4 digests"), error)

# No valid report reaches 2,048 bytes, so the length rule shows in which
# rule refuses: a line of 2,048 bytes with its line feed is read and fails
# its text's rule, one of 2,049 fails the length rule first.
long_line = "warning #{'a' * 2039}"
_, error, = drive([*OPENING, "ended exit none #{STORE} none", long_line])
check("a report of 2,048 bytes with its line feed is read whole",
      error&.message&.include?("longer than 200 bytes"), error)
_, error, = drive([*OPENING, "ended exit none #{STORE} none", "#{long_line}a"])
check("a report of 2,049 bytes with its line feed is too long",
      error&.message&.include?("longer than 2048 bytes"), error)

{
  "time before ready" => ["cm2-control 1", "time 5"],
  "a second ready" => [*OPENING, "ready #{CONFIG} none"],
  "a time not above the last" => [*OPENING, "time 5", "time 5"],
  "paused without a pause" => [*OPENING, "paused saved #{STORE} 5"],
  "checked without a check" => [*OPENING, "checked still"],
  "ended before ready" => ["cm2-control 1", "ended exit none #{STORE} none"],
  "a time after ended" => [*OPENING, "ended exit none #{STORE} none", "time 5"],
  "warning before ended" => [*OPENING, "warning x"],
  "end before ended" => [*OPENING, "end 5 clean"],
  "a second end" =>
    [*OPENING, "ended exit none #{STORE} none", "end 5 unclean", "end 9 clean"],
  "a warning after end" =>
    [*OPENING, "ended exit none #{STORE} none", "end 5 clean", "warning w"],
  "a second version line" => [*OPENING, "cm2-control 1"],
  "a 65th warning" =>
    [*OPENING, "ended exit none #{STORE} none",
     *Array.new(65) { |n| "warning w#{n}" }]
}.each do |name, script|
  _, error, = drive(script)
  check("#{name} is out of its place",
        error&.message&.include?("out of its place"), error)
end

passed, error, = drive([*OPENING, [:request, "pause"], [:request, "end"],
                        "paused saved #{STORE} 5"])
check("after end, a paused in its place is dropped",
      error.nil? && !passed.include?("paused"), [passed, error])
_, error, = drive([*OPENING, [:request, "end"], "checked moved"])
check("after end, a checked out of its place is still refused",
      error&.message&.include?("out of its place"), error)
passed, error, = drive([*OPENING, [:request, "pause"],
                        "paused unsaved disk\\x20full"])
check("before end, a paused in its place is passed on",
      error.nil? && passed.include?("paused"), [passed, error])

launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
error = raised(ArgumentError) { channel.request("begin") }
check("begin is no request", error&.message == "unknown control request begin",
      error)
launcher_end.close
machine_end.close

launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\n")
machine_end.close
events = []
channel.each_report { |report| events << report }
channel.each_report { |report| events << report }
check("end of file ends the channel once, after the reports before it",
      events.size == 2 && events.last == :channel_end && !channel.open?)

launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\nready #{CONFIG}")
machine_end.close
_, error = begin
  read_through(channel) { nil }
  [nil, nil]
rescue Control::Malformed => e
  [nil, e]
end
check("end of file inside a report is malformed",
      error&.message&.include?("end of file inside a report"), error)

_, error, = drive([*OPENING, "ended exit none #{STORE} none",
                   "end none unclean"])
check("an unclean clock without BYE's time is in its place", error.nil?, error)

# After a malformed line, nothing the machine wrote is acted on, even
# reports that came in the same write, and the channel stays closed.
launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\nready #{CONFIG} none\nbogus report\n" \
                  "ended exit none #{STORE} none\nend 5 clean\n")
passed = []
error = raised(Control::Malformed) do
  channel.each_report { |report| passed << report }
end
machine_end.write("end 6 clean\n") rescue nil
channel.each_report { |report| passed << report }
check("reports after a malformed line in the same write are not acted on",
      error&.message&.include?("bogus report") && channel.ended.nil? &&
      channel.final.nil? && passed.map(&:word) == %w[cm2-control ready] &&
      !channel.open?,
      [error, passed, channel.ended, channel.final])
machine_end.close

launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 2\nready #{CONFIG} none\n" \
                  "ended exit none #{STORE} none\nend 5 clean\n")
error = raised(Control::WrongVersion) { channel.each_report { nil } }
channel.each_report { nil }
check("nothing after a version line from another build is acted on",
      error && channel.ready.nil? && channel.ended.nil? &&
      channel.final.nil? && !channel.open?, error)
machine_end.close

launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\nready #{CONFIG} none\ntime 5\n")
channel.close
passed = []
channel.each_report { |report| passed << report }
check("close drops what the buffer and the socket hold",
      passed.empty? && channel.last_time_ns.nil? && !channel.open?, passed)
machine_end.close

# The buffer holds at most LINE_MAX bytes: a burst of many short reports
# is read in pieces, every report still taken whole and in order. The
# burst, about 6 KB, fits the 8,192 bytes a socket pair takes before a
# write blocks.
launcher_end, machine_end = UNIXSocket.pair
channel = Control::Channel.new(launcher_end)
times = (1..300).map { |n| "time #{n * 1_000_000_000_000}" }
machine_end.write("cm2-control 1\nready #{CONFIG} none\n#{times.join("\n")}\n")
reads = []
launcher_end.singleton_class.prepend(Module.new do
  define_method(:read_nonblock) do |length, *rest, **options|
    reads << length
    super(length, *rest, **options)
  end
end)
passed = []
channel.each_report { |report| passed << report }
reads_in_first_call = reads.size
read_through(channel) { |report| passed << report }
check("a burst of reports is read through one 2,048-byte buffer, one " \
      "read per call",
      passed.size == 302 && reads.max <= Control::LINE_MAX &&
      reads_in_first_call == 1 && reads.size > 3 &&
      channel.last_time_ns == 300 * 1_000_000_000_000,
      [passed.size, reads.max, reads_in_first_call])
machine_end.close

# Stand-ins for the socket: a write that fails with EPIPE and a read that
# fails with ECONNRESET each end the channel as end of file does.
launcher_end, machine_end = UNIXSocket.pair
launcher_end.singleton_class.prepend(Module.new do
  def write(*)
    raise Errno::EPIPE
  end
end)
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\nready #{CONFIG} none\n" \
                  "ended interrupted none #{STORE} none\n")
channel.request("end")
events = []
read_through(channel) { |report| events << report }
check("a write that fails with EPIPE ends the channel after the reports " \
      "already readable",
      channel.end_sent? && channel.ended&.fetch(:reason) == "interrupted" &&
      events.last == :channel_end && !channel.open?,
      events)
machine_end.close

launcher_end, machine_end = UNIXSocket.pair
first_read = true
launcher_end.singleton_class.prepend(Module.new do
  define_method(:read_nonblock) do |*arguments, **options|
    raise Errno::ECONNRESET unless first_read

    first_read = false
    super(*arguments, **options)
  end
end)
channel = Control::Channel.new(launcher_end)
machine_end.write("cm2-control 1\nready #{CONFIG} none\n")
events = []
read_through(channel) { |report| events << report }
check("a read that fails with ECONNRESET ends the channel as end of file " \
      "does, after the reports before it",
      events.map { |e| e == :channel_end ? e : e.word } ==
      ["cm2-control", "ready", :channel_end] && !channel.open?,
      events)
machine_end.close

# ---- Child ----------------------------------------------------------------

signals = Cm2fe::Signals.new
result = Cm2fe::Child.run_short(RbConfig.ruby,
                                ["-e", "print 'out'; warn 'err'; exit 3"],
                                signals: signals)
check("a short-lived child's output, error output and status are kept",
      result.stdout == "out" && result.stderr == "err\n" &&
      result.status.exitstatus == 3)
result = Cm2fe::Child.run_short(RbConfig.ruby, ["-e", "print 'y' * 100_000"],
                                signals: signals, output_max: 10)
check("a short-lived child's output is cut at the limit",
      result.stdout == "y" * 10)

# The child would sleep three times the bound on its end, so a SIGINT
# that did not end it shows as a run past the bound.
started = Process.clock_gettime(Process::CLOCK_MONOTONIC)
killer = Thread.new do
  sleep 0.3
  Process.kill("INT", Process.pid)
end
error = raised(Cm2fe::Interrupted) do
  Cm2fe::Child.run_short(RbConfig.ruby, ["-e", "sleep #{3 * time_bound(10)}"],
                         signals: signals)
end
killer.join
elapsed = Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
check("a SIGINT ends a short-lived child at once and names the signal",
      error&.signal_name == "INT" && elapsed < time_bound(10),
      [error, elapsed])

error = raised(ArgumentError) do
  Cm2fe::Child.spawn(RbConfig.ruby, ["-e", "exit"],
                     redirects: { 1 => ["/tmp/elsewhere", File::WRONLY] },
                     pgroup: true)
end
check("a child's descriptor redirected to a path other than /dev/null is " \
      "refused before anything is spawned",
      error&.message&.include?("neither an IO nor File::NULL"), error)

[0, 1, 2].each do |descriptor|
  error = raised(ArgumentError) do
    Cm2fe::Child.run_short(RbConfig.ruby, ["-e", "exit"],
                           signals: signals,
                           descriptors: { descriptor => $stderr })
  end
  check("run_short refuses the caller's descriptor #{descriptor}, which " \
        "its own map holds",
        error&.message&.include?("descriptor #{descriptor}"), error)
end

# run_short makes two pipes; when the second cannot be made, the first is
# closed. The count of open descriptors is taken with the collector
# stopped, after a collection: an IO that earlier checks dropped would
# otherwise be closed by its finalizer between the two counts, and an IO
# that run_short leaked would be closed before the second.
pipes_made = 0
counting_pipes = false
IO.singleton_class.prepend(Module.new do
  define_method(:pipe) do |*arguments, **keywords|
    if counting_pipes
      pipes_made += 1
      raise Errno::EMFILE if pipes_made == 2
    end
    super(*arguments, **keywords)
  end
end)
open_descriptors = -> { Dir.children("/dev/fd").size }
GC.start
GC.disable
before = open_descriptors.call
counting_pipes = true
error = raised(Errno::EMFILE) do
  Cm2fe::Child.run_short(RbConfig.ruby, ["-e", "exit"], signals: signals)
end
counting_pipes = false
after = open_descriptors.call
GC.enable
check("a short-lived child whose second pipe cannot be made leaves no " \
      "descriptor open", error && after == before, [error, before, after])

# run_short owns its child: an exception on the way out terminates and
# reaps it.
spawned = []
drain_raises = false
Cm2fe::Child.singleton_class.prepend(Module.new do
  define_method(:spawn) do |*arguments, **keywords|
    spawned << super(*arguments, **keywords)
    spawned.last
  end
  define_method(:drain) do |*arguments, **keywords|
    if drain_raises
      drain_raises = false
      raise IOError, "injected read failure"
    end
    super(*arguments, **keywords)
  end
end)
drain_raises = true
error = raised(IOError) do
  Cm2fe::Child.run_short(RbConfig.ruby, ["-e", "sleep 30"], signals: signals)
end
lingering = spawned.last
gone = begin
  Process.kill(0, lingering)
  false
rescue Errno::ESRCH
  true
end
check("an exception while reading a short-lived child's output ends and " \
      "reaps the child", error && gone, [error, lingering])
unless gone
  Process.kill("KILL", lingering)
  Process.waitpid(lingering)
end

# A signal handler runs between two Ruby operations of the main thread.
# One that runs while take is taking the queue must leave its signal for
# the next take. The hook stands for such a handler: it queues INT just
# after the first operation on the queue that take is taking.
racing = Class.new(Array) do
  attr_accessor :hook

  %i[dup select reject partition each map - find any? include? empty?
     size length to_a filter].each do |name|
    define_method(name) do |*arguments, &block|
      value = super(*arguments, &block)
      pending = hook
      self.hook = nil
      pending&.call
      value
    end
  end
end
[false, true].each do |ending_only|
  queue = racing.new(["INT"])
  queue.hook = -> { signals.instance_variable_get(:@queue) << "INT" }
  signals.instance_variable_set(:@queue, queue)
  first = signals.take(ending_only: ending_only)
  # A take that called no method on the queue gave the handler no point
  # to run inside it; it runs just after.
  pending = queue.hook
  queue.hook = nil
  pending&.call
  second = signals.take(ending_only: ending_only)
  taken = Array.new(first) + Array.new(second)
  check("a signal queued while take#{ending_only ? '(ending_only)' : ''} " \
        "takes the queue is taken next time, not lost",
        taken == %w[INT INT], taken)
end
signals.instance_variable_set(:@queue, %w[USR1 INT])
taken = signals.take(ending_only: true)
check("take(ending_only) leaves SIGUSR1 queued for the loop",
      taken == ["INT"] && signals.take == ["USR1"])

# ---- tree.rb and Emu.locate ------------------------------------------

repo_dir = File.realpath(File.expand_path("../..", __dir__))
check("Tree::DIR is the real path of the tree the library is in",
      Cm2fe::Tree::DIR == repo_dir, Cm2fe::Tree::DIR)
check("the source tree is no installed copy",
      Cm2fe::Tree.prefix.nil?, Cm2fe::Tree.prefix)
check("a source tree's cm2-emu is its default build's",
      Cm2fe::Tree.emu_path ==
        File.join(repo_dir, "build", "default", "bin", "cm2-emu"))
Dir.mktmpdir("launcher-tree-test") do |scratch|
  installed = File.join(scratch, "opt", "libexec", "cm2")
  renamed = File.join(scratch, "elsewhere", "tools-copy")
  unmarked = File.join(scratch, "src", "libexec", "cm2")
  [installed, renamed, unmarked].each { |dir| FileUtils.mkdir_p(dir) }
  [installed, renamed].each do |dir|
    File.write(File.join(dir, "revision"), "unknown\n")
  end
  prefix = File.join(scratch, "opt")
  check("a copy with make install's revision file is installed in the " \
        "directory two above it, whatever the directories are called",
        Cm2fe::Tree.prefix(installed) == prefix &&
          Cm2fe::Tree.prefix(renamed) == scratch)
  check("a directory without the revision file is a source tree, even " \
        "one called libexec/cm2",
        Cm2fe::Tree.prefix(unmarked).nil?, Cm2fe::Tree.prefix(unmarked))
  check("an installed copy's cm2-emu is PREFIX/bin/cm2-emu",
        Cm2fe::Tree.emu_path(installed) == File.join(prefix, "bin/cm2-emu"))
  check("an installed copy's configurations are in PREFIX/share/cm2/conf",
        Cm2fe::Tree.config_path("cm2-8k", installed) ==
          File.join(prefix, "share/cm2/conf/cm2-8k.conf"))
  check("an installed copy's revision is its revision file",
        Cm2fe::Tree.revision_file(installed) ==
          File.join(installed, "revision") &&
          Cm2fe::Tree.revision_file.nil?)
end
shipped = Dir.children(File.join(repo_dir, "tools", "frontend", "conf"))
             .select { |name| name.end_with?(".conf") }
             .map { |name| name.delete_suffix(".conf") }
named_files = shipped.all? do |name|
  Cm2fe::Tree.config_path(name) ==
    File.join(repo_dir, "tools", "frontend", "conf", "#{name}.conf")
end
check("each shipped configuration's bare name names its file in the tree",
      !shipped.empty? && named_files, shipped)
paths = ["cm2-8k.conf", "./cm2-8k", "conf/cm2-8k", "/tmp/cm2-8k", "",
         "Cm2-8k", "-cm2", "cm2 8k", "a" * 65,
         "cm2-\xff".dup.force_encoding(Encoding::UTF_8)]
check("anything but a bare name is a path, as given",
      paths.all? { |path| Cm2fe::Tree.config_path(path) == path },
      paths.map { |path| Cm2fe::Tree.config_path(path) })
Dir.mktmpdir("launcher-config-name-test") do |scratch|
  Dir.chdir(scratch) do
    File.write("cm2-8k", "")
    resolved = Cm2fe::Tree.config_path("cm2-8k")
    check("a bare name is the shipped configuration even where the " \
          "current directory holds a file of that name",
          resolved == File.join(repo_dir, "tools/frontend/conf/cm2-8k.conf"),
          resolved)
  end
end

Dir.mktmpdir("launcher-emu-test") do |scratch|
  on_path = File.join(scratch, "path")
  beside = File.join(scratch, "beside")
  named = File.join(scratch, "named")
  [on_path, beside, named].each do |dir|
    Dir.mkdir(dir)
    File.write(File.join(dir, "cm2-emu"), "#!/bin/sh\n")
    File.chmod(0o755, File.join(dir, "cm2-emu"))
  end
  beside_emu = File.join(beside, "cm2-emu")
  real = ->(dir) { File.realpath(File.join(dir, "cm2-emu")) }
  found = Cm2fe::Emu.locate({ "CM2_EMU" => File.join(named, "cm2-emu"),
                              "PATH" => on_path }, beside: beside_emu)
  check("Emu.locate takes CM2_EMU first", found == real.call(named), found)
  found = Cm2fe::Emu.locate({ "PATH" => "relative:#{on_path}" },
                            beside: beside_emu)
  check("Emu.locate takes PATH next", found == real.call(on_path), found)
  found = Cm2fe::Emu.locate({ "PATH" => "relative:/nonexistent" },
                            beside: beside_emu)
  check("Emu.locate takes the cm2-emu beside the tools last",
        found == real.call(beside), found)
  File.chmod(0o644, beside_emu)
  refused = raised(Cm2fe::Emu::Refused) do
    Cm2fe::Emu.locate({ "PATH" => "/nonexistent" }, beside: beside_emu)
  end
  check("Emu.locate refuses a cm2-emu beside the tools that is not " \
        "executable, naming where it looked",
        refused&.message == "no cm2-emu on PATH or at #{beside_emu}, " \
                            "and CM2_EMU is not set", refused&.message)
end

finish("test-launcher-parts")
