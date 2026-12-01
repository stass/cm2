#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the guest configuration generator
# (tools/frontend/lib/cm2fe/guest_config.rb):
#
# - golden files: each test configuration's cm2-emu config output,
#   tests/data/NAME.config-out, which cm2-emu's own tests check against
#   tests/data/NAME.conf, read by the launcher's parser and generated with
#   the shipped host name, gives exactly the files of
#   tests/data/guest-config/NAME/, byte for byte;
# - the hash: its framing against a vector computed apart with shasum(1),
#   and each golden configuration's hash pinned, since a manifest records
#   it and every launch compares it;
# - invariant I7: the hash changes with every key the files depend on and
#   with the host name, and not with a key they do not depend on; every
#   key cm2-emu config prints for a test configuration has a table entry;
# - refusals: a key the table lacks, a value an entry cannot map, a key
#   the settings lack or repeat, a host name the launcher would not
#   accept, a reserved one among them, each naming the key and its
#   value, escaped; and input of another type or encoding, which must end
#   in Refused and never in another exception;
# - the formats: no comment line but the base configuration's
#   interpreter line, the base configuration's lines as the CM library
#   reads them, the lists for every partition and every unit count,
#   and the guest network's hosts and netmasks files;
# - the guest network's addresses: the generated hosts file and the
#   launcher's -nic part, which state them apart, agree.
#
#     ruby tests/frontend-tools/test-launcher-guest-config.rb

require_relative "support"
require "cm2fe/emu"
require "cm2fe/guest_config"
require "cm2fe/vector"
require "ipaddr"

Emu = Cm2fe::Emu
GuestConfig = Cm2fe::GuestConfig
DATA_DIR = File.expand_path("../data", __dir__)
GOLDEN_DIR = File.join(DATA_DIR, "guest-config")

# The host name of the shipped launcher configurations, with which the
# golden files are generated.
HOSTNAME = "cmfe"

FILE_NAMES = %w[cm-base-system-config-6104 configuration.lisp hostname hosts
                kernel-config netmasks units].freeze

# The guest-configuration hash of each golden configuration, computed
# apart from the launcher over the golden files with
#
#   for name in $(cd DIR && LC_ALL=C ls); do
#     printf '%s\000%s\000' $name $(wc -c < DIR/$name | tr -d ' ')
#     cat DIR/$name
#   done | shasum -a 256
#
# A manifest records this hash and every launch compares it, so a change
# here makes every image built before it unbootable: it must be
# deliberate, with the golden files rewritten to match.
PINNED_SHA256 = {
  "cm2-8k" => "778f4ef6b3fec4d3b23d0bf7ece9ab98c64979997236ac6805dd6aa6bc89a78c",
  "cm2-64k" => "c6dffbbe04b97384a877022b3a4fd24fe3585f4e68fa849ccb2cda6c5f953848",
  "cm2-8k-fb" => "933a3adb25a139bfd782c79b1fd5e67fdc6157d5132a16109588eb15905dde07"
}.freeze

# The hash of the seven file names, each file holding its own name and a
# line feed, computed apart from the launcher with
#
#   for n in NAMES; do l=$(printf '%s\n' $n | wc -c | tr -d ' ');
#     printf '%s\000%s\000%s\n' $n $l $n; done | shasum -a 256
NAMES_AS_TEXT_SHA256 =
  "b90588620dd85bcb6b2dcac373b90f8ebeb610e42286eacf548856722f3ddee2"

# The settings of a cm2-emu config golden file, as the launcher reads it.
def golden_settings(name)
  Emu.parse_config(File.read(File.join(DATA_DIR, "#{name}.config-out"))).keys
end

# settings with each key of changes given its new value, in place.
def with_settings(settings, changes)
  settings.map { |name, value| [name, changes.fetch(name, value)] }
end

# The Refused message generating from settings and hostname gives, or nil
# when the generator accepts them.
def refusal(settings, hostname = HOSTNAME)
  GuestConfig.generate(settings, hostname)
  nil
rescue GuestConfig::Refused => e
  e.message
end

def generated_file(generated, name)
  generated.files.find { |file| file.name == name }.contents
end

def file_lines(generated, name)
  generated_file(generated, name).split("\n")
end

goldens = Dir.glob(File.join(DATA_DIR, "*.config-out")).sort.map do |path|
  File.basename(path, ".config-out")
end
if goldens.empty?
  puts "skip: no tests/data/*.config-out golden files, which cm2-emu's C " \
       "configuration tests check; the generator's tests need them"
  finish("test-launcher-guest-config")
end
unless goldens.include?("cm2-8k") && goldens.include?("cm2-64k")
  check("the cm2-8k and cm2-64k test configurations both exist", false,
        goldens.inspect)
  finish("test-launcher-guest-config")
end
BASE_SETTINGS = golden_settings("cm2-8k")

# ---- Golden files ---------------------------------------------------------

goldens.each do |name|
  golden_path = File.join(GOLDEN_DIR, name)
  unless File.directory?(golden_path)
    check("test configuration #{name} has golden guest files", false,
          "#{golden_path} does not exist")
    next
  end

  generated = raised(GuestConfig::Refused) do
    GuestConfig.generate(golden_settings(name), HOSTNAME)
  end
  check("#{name}: the generator accepts the test configuration",
        generated.nil?, generated&.message)
  next if generated

  generated = GuestConfig.generate(golden_settings(name), HOSTNAME)
  names = generated.files.map(&:name)
  check("#{name}: the generator writes the seven files in name order",
        names == FILE_NAMES, names.inspect)
  golden_names = Dir.children(golden_path).sort
  check("#{name}: the golden directory holds the seven files",
        golden_names == FILE_NAMES, golden_names.inspect)

  generated.files.each do |file|
    golden = File.binread(File.join(golden_path, file.name))
    check("#{name}: #{file.name} matches its golden file",
          file.contents.b == golden,
          "generated:\n#{file.contents}\ngolden:\n#{golden}")
  end

  pinned = PINNED_SHA256[name]
  check("#{name}: the hash is pinned", !pinned.nil?)
  check("#{name}: the hash is #{pinned}", generated.sha256 == pinned,
        generated.sha256)
  again = GuestConfig.generate(golden_settings(name), HOSTNAME)
  check("#{name}: generating again gives the same files and hash",
        again == generated)
end

# ---- The hash -------------------------------------------------------------

names_as_text = FILE_NAMES.map do |name|
  GuestConfig::GuestFile.new(name, "#{name}\n")
end
check("the hash frames each file as name, NUL, length, NUL, contents",
      GuestConfig.files_sha256(names_as_text) == NAMES_AS_TEXT_SHA256,
      GuestConfig.files_sha256(names_as_text))
check("the hash takes the files in name order whatever order it is given",
      GuestConfig.files_sha256(names_as_text.reverse) == NAMES_AS_TEXT_SHA256)

# Moving a byte from one file's contents into the next file's name keeps
# the bytes in order, so only the framing tells the two apart.
moved = [GuestConfig::GuestFile.new("a", "bc"),
         GuestConfig::GuestFile.new("d", "")]
moved_on = [GuestConfig::GuestFile.new("a", "b"),
            GuestConfig::GuestFile.new("cd", "")]
check("the framing keeps a byte moved between files from hashing the same",
      GuestConfig.files_sha256(moved) != GuestConfig.files_sha256(moved_on))

# ---- Invariant I7: what the hash depends on -------------------------------

base_sha256 = GuestConfig.generate(BASE_SETTINGS, HOSTNAME).sha256

# Each a change to a key the files show, to another value the generator
# maps. model, clock-hz, microcontroller, nexus, febi and febi-vme-am have
# one such value, so no change of theirs is accepted (Refusals).
{
  "processors 16384 on one sequencer" => { "processors" => "16384" },
  "processors 16384 on two sequencers" =>
    { "processors" => "16384", "sequencers" => "2" },
  "memory-bits 262144" => { "memory-bits" => "262144" },
  "fpu wtl3132" => { "fpu" => "wtl3132" },
  "fpu wtl3164" => { "fpu" => "wtl3164" },
  "febi-units 2" => { "febi-units" => "2" },
  "febi-vme-base 8454144" => { "febi-vme-base" => "8454144" },
  "io framebuffer:1:2" => { "io" => "framebuffer:1:2" },
  "io framebuffer:8:1" => { "io" => "framebuffer:8:1" }
}.each do |change, changes|
  settings = with_settings(BASE_SETTINGS, changes)
  changed = GuestConfig.generate(settings, HOSTNAME).sha256
  check("#{change} changes the hash", changed != base_sha256)
end

check("another host name changes the hash",
      GuestConfig.generate(BASE_SETTINGS, "cmfe2").sha256 != base_sha256)

# The same processors on another number of sequencers.
one_sequencer = with_settings(BASE_SETTINGS, "processors" => "16384")
two_sequencers = with_settings(one_sequencer, "sequencers" => "2")
check("the sequencers alone change the hash",
      GuestConfig.generate(one_sequencer, HOSTNAME).sha256 !=
      GuestConfig.generate(two_sequencers, HOSTNAME).sha256)

# Every value cm2-emu's io key can print, backplanes 1 to 8 with board
# numbers 1 to 3, gives its own :io-list as the last property, and io none
# gives none. Whether the machine has the backplane is cm2-emu's check,
# made before the launcher reads the settings.
(1..8).each do |backplane|
  (1..3).each do |board|
    value = "framebuffer:#{backplane}:#{board}"
    settings = with_settings(BASE_SETTINGS, "io" => value)
    lisp = generated_file(GuestConfig.generate(settings, HOSTNAME),
                          "configuration.lisp")
    io_list = ":io-list (:framebuffer (:backplane #{backplane} " \
              ":io-board #{board} :location \"cm2emu\" :monitor-id :sony))"
    last_properties = ":rev-3-nexus t\n#{' ' * GuestConfig::PROPERTY_COLUMN}" \
                      "#{io_list})\n"
    check("io #{value} gives its :io-list after :rev-3-nexus",
          lisp.include?(last_properties), lisp)
  end
end
check("io none gives no :io-list",
      !generated_file(GuestConfig.generate(BASE_SETTINGS, HOSTNAME),
                      "configuration.lisp").include?(":io-list"))

# Each value of a key with several translations gives its own line, so a
# value mapped to another's translation fails here even where no golden
# configuration uses it.
{
  "fpu" => { "none" => ":fpu-configuration :sprint",
             "wtl3132" => ":fpu-configuration :wtl3132",
             "wtl3164" => ":fpu-configuration :wtl3164" },
  "memory-bits" => { "65536" => ":cm-memory-size-k 64",
                     "262144" => ":cm-memory-size-k 256",
                     "1048576" => ":cm-memory-size-k 1024" }
}.each do |key, lines_by_value|
  lines_by_value.each do |value, line|
    settings = with_settings(BASE_SETTINGS, key => value)
    lisp_lines = file_lines(GuestConfig.generate(settings, HOSTNAME),
                            "configuration.lisp").map(&:strip)
    check("#{key} #{value} gives #{line}",
          lisp_lines.include?(line) || lisp_lines.include?("'(#{line}"),
          lisp_lines.inspect)
  end
end

{
  "chip boxer" => { "chip" => "boxer" },
  "chip stud" => { "chip" => "stud" },
  "sprint version-2" => { "sprint" => "version-2" }
}.each do |change, changes|
  settings = with_settings(BASE_SETTINGS, changes)
  changed = GuestConfig.generate(settings, HOSTNAME).sha256
  check("#{change} leaves the hash", changed == base_sha256)
end

goldens.each do |name|
  missing = golden_settings(name).map(&:first) - GuestConfig::KEYS.keys
  check("every key cm2-emu config prints for #{name} has a table entry",
        missing.empty?, missing.inspect)
end

GuestConfig::KEYS.each do |key, entry|
  explained = (entry.is_a?(GuestConfig::Translated) &&
               entry.rule.respond_to?(:call)) ||
              (entry.is_a?(GuestConfig::NotShown) && !entry.reason.empty?)
  check("the table entry of #{key} translates it or gives a reason",
        explained)
end

# ---- Refusals -------------------------------------------------------------

message = refusal([*BASE_SETTINGS, %w[felink-credit 4]])
check("a key the table lacks is refused, naming it and its value",
      message&.include?('"felink-credit" "4"') &&
      message.include?("the guest configuration generator has no " \
                       "translation for it"), message)

# Each value the machine's form could give that no entry maps.
{
  "model" => %w[cm-200 cm-2a],
  "clock-hz" => %w[8000000 0],
  "processors" => %w[0 08192 -8192 8192x],
  "sequencers" => %w[3 0 8],
  "memory-bits" => %w[65535 131072 2097152 0],
  "fpu" => %w[amd29326 sprint],
  "microcontroller" => %w[rev-3],
  "nexus" => %w[rev-2 single-channel],
  "febi" => %w[sun-vme-rev-1],
  "febi-units" => %w[0 5],
  "febi-vme-base" => %w[0 8388609 32768],
  "febi-vme-am" => %w[57 0x3d],
  "io" => %w[cmio framebuffer framebuffer:0:2 framebuffer:9:2
             framebuffer:1:0 framebuffer:1:4 framebuffer:01:2
             framebuffer:1:2,framebuffer:3:1 framebuffer:1 framebuffer:1:2:
             Framebuffer:1:2]
}.each do |key, values|
  values.each do |value|
    message = refusal(with_settings(BASE_SETTINGS, key => value))
    check("#{key} #{value} is refused, naming the key and the value",
          message&.start_with?("#{key} \"#{value}\": the guest " \
                               "configuration generator has no " \
                               "translation for it"), message)
  end
end

message = refusal(with_settings(BASE_SETTINGS, "febi-vme-base" => "0"))
check("febi-vme-base 0 is refused with the reason",
      message&.include?("csr 0x0") && message.include?("unverified"),
      message)

message = refusal(with_settings(BASE_SETTINGS, "sequencers" => "4"))
check("8192 processors on four sequencers are refused, naming both",
      message&.start_with?("processors 8192 with sequencers 4: the guest " \
                           "configuration generator has no translation " \
                           "for them"), message)
message = refusal(with_settings(BASE_SETTINGS, "processors" => "8193"))
check("processors that do not divide among the sequencers are refused",
      message&.start_with?("processors 8193 with sequencers 1"), message)

message = refusal(with_settings(BASE_SETTINGS, "febi-units" => "4",
                                               "febi-vme-base" => "16580608"))
check("units whose blocks pass A24 space are refused, naming both keys",
      message&.start_with?("febi-vme-base 16580608 with febi-units 4"),
      message)
check("units whose blocks end at A24 space's end are accepted",
      refusal(with_settings(BASE_SETTINGS, "febi-units" => "4",
                                           "febi-vme-base" => "16515072")).nil?)

message = refusal(with_settings(BASE_SETTINGS, "fpu" => "wtl\e[2J"))
check("a value's control bytes are escaped in the refusal",
      message&.include?('"wtl\x1b[2J"') && !message.include?("\e"), message)

message = refusal(BASE_SETTINGS.reject { |name, _| name == "febi-units" })
check("settings that lack a key are refused, naming it",
      message&.include?("lack febi-units"), message)
message = refusal(BASE_SETTINGS.reject { |name, _| name == "chip" })
check("settings that lack a key no file shows are refused too",
      message&.include?("lack chip"), message)
message = refusal([*BASE_SETTINGS, %w[fpu none]])
check("settings that give a key twice are refused, naming it",
      message&.include?('"fpu" twice'), message)

# Input no cm2-emu prints, which must still end in Refused and never in
# another exception: values and names that are not strings, pairs of
# another shape, and text in another encoding or not valid in its own.
{
  "a value that is nil" => with_settings(BASE_SETTINGS, "fpu" => nil),
  "a value that is a number" =>
    with_settings(BASE_SETTINGS, "processors" => 8192),
  "a name that is a symbol" => [[:fpu, "none"], *BASE_SETTINGS],
  "a pair with one element" => [["fpu"], *BASE_SETTINGS],
  "a setting that is a string" => ["fpu none", *BASE_SETTINGS],
  "a value of invalid UTF-8" =>
    with_settings(BASE_SETTINGS, "processors" => "8192\xff"),
  "a value in UTF-16" =>
    with_settings(BASE_SETTINGS, "fpu" => "none".encode("UTF-16LE")),
  "settings that are nil" => nil,
  "settings that are a hash" => BASE_SETTINGS.to_h,
  "settings that are a string" => "fpu none"
}.each do |case_name, settings|
  outcome = begin
    GuestConfig.generate(settings, HOSTNAME)
    "accepted"
  rescue GuestConfig::Refused
    "refused"
  rescue StandardError => e
    "raised #{e.class}: #{e.message}"
  end
  check("#{case_name} is refused", outcome == "refused", outcome)
end
[nil, 7, "cm\xfffe", "cmfe".encode("UTF-16LE")].each do |name|
  outcome = begin
    GuestConfig.generate(BASE_SETTINGS, name)
    "accepted"
  rescue GuestConfig::Refused
    "refused"
  rescue StandardError => e
    "raised #{e.class}: #{e.message}"
  end
  check("host name #{name.inspect} is refused", outcome == "refused", outcome)
end

["CMFE", "1cm", "cm-", "cm.fe", "", "cm fe", "a" * 64,
 "cm\nfe"].each do |name|
  message = refusal(BASE_SETTINGS, name)
  check("host name #{name.inspect} is refused",
        message&.start_with?("the host name ") && !message.include?("\n"),
        message)
end
# nil and t, Lisp's constants in the host list, and host, localhost and
# loghost, the other names of the generated hosts file, are the names the
# launcher configuration reserves.
%w[nil t host localhost loghost].each do |name|
  message = refusal(BASE_SETTINGS, name)
  check("host name #{name.inspect} is refused as a reserved name",
        message&.start_with?("the host name \"#{name}\" is a reserved name"),
        message)
end
check("a host name of 63 characters is accepted",
      refusal(BASE_SETTINGS, "a" * 63).nil?)
%w[hosts localhost2].each do |name|
  check("host name #{name.inspect}, which only begins like a reserved " \
        "name, is accepted", refusal(BASE_SETTINGS, name).nil?)
end

# ---- The formats ----------------------------------------------------------

goldens.each do |name|
  next unless File.directory?(File.join(GOLDEN_DIR, name))

  generated = GuestConfig.generate(golden_settings(name), HOSTNAME)
  generated.files.each do |file|
    check("#{name}: #{file.name} is ASCII text ending in a line feed",
          file.contents.b.match?(/\A[\t\n -~]*\z/) &&
          file.contents.end_with?("\n"))
  end
  base_lines = file_lines(generated, "cm-base-system-config-6104")
  comments = base_lines.drop(1).grep(/\A\s*#/) +
             file_lines(generated, "kernel-config").grep(/\A\s*#/) +
             file_lines(generated, "configuration.lisp").grep(/;/)
  check("#{name}: no comment line but the interpreter line",
        base_lines.first == "#! /bin/csh -f" && comments.empty?,
        comments.inspect)
end

# The base configuration as the CM library reads it (manual 16.6): a line
# whose first column starts a key, then optional blanks, "=", optional
# blanks, and a value that runs to the first blank or "#". The first
# matching line wins, so no key may appear twice; a value must be whole,
# so it holds no blank or "#"; the directories end in "/"; and cold boot
# keeps 85 characters of CM2-UCODE-DIR.
base = GuestConfig.generate(BASE_SETTINGS, HOSTNAME)
base_lines = file_lines(base, "cm-base-system-config-6104")
check("the base configuration's script hands its argument to " \
      "cm-config-lookup and exits with its status",
      base_lines[0, 3] == ["#! /bin/csh -f",
                           "/home/cm-runtime-6104/bin.sun4/cm-config-lookup $1",
                           "exit $status"], base_lines[0, 3].inspect)
entries = base_lines.drop(3).map do |line|
  line.match(/\A([A-Z0-9-]+)[ \t]*=[ \t]*(.*)\z/)&.captures
end
check("every line after the script is an entry", entries.none?(&:nil?),
      base_lines.inspect)
entries.compact!
keys = entries.map(&:first)
check("the base configuration has 16 entries, each key once",
      keys.size == 16 && keys.uniq == keys, keys.inspect)
check("UCODE=6104 is written without blanks, as TMC's installer writes it",
      base_lines[3] == "UCODE=6104")
entries.each do |key, value|
  check("#{key}'s value is whole", !value.empty? && !value.match?(/[ \t#]/),
        value)
  if key.end_with?("-DIR")
    check("#{key} ends in /", value.end_with?("/"), value)
  end
end
ucode_dir = entries.assoc("CM2-UCODE-DIR")&.last.to_s
check("CM2-UCODE-DIR fits cold boot's 85 characters",
      !ucode_dir.empty? && ucode_dir.size <= 85, ucode_dir)
check("CM-CONFIGURATION-FILE is the installed machine description",
      entries.assoc("CM-CONFIGURATION-FILE")&.last ==
      "/cm/configuration/configuration.lisp")
check("the hostname file holds the host name and a line feed",
      generated_file(base, "hostname") == "cmfe\n")

# The guest network's files. hosts gives each of its names one address:
# Sun's loopback line, the guest's address on slirp's network with the
# host name, and the host's, named host; the names are separated from
# the address by a tab and from each other by a space, as hosts(5)
# reads them. netmasks gives network 10 the mask that puts le0 on
# 10.0.2.0/24.
check("the hosts file gives localhost and loghost, the host name and host " \
      "their addresses",
      generated_file(base, "hosts") ==
      "127.0.0.1\tlocalhost loghost\n10.0.2.15\tcmfe\n10.0.2.2\thost\n",
      generated_file(base, "hosts"))
check("the hosts file follows the host name",
      generated_file(GuestConfig.generate(BASE_SETTINGS, "cm-2"), "hosts")
      .split("\n")[1] == "10.0.2.15\tcm-2")
check("the netmasks file gives network 10 the mask 255.255.255.0",
      generated_file(base, "netmasks") == "10.0.0.0\t255.255.255.0\n")
hosts_names = generated_file(base, "hosts").split("\n").flat_map do |line|
  line.split("\t", 2).last.split(" ")
end
check("no name of the hosts file appears twice",
      hosts_names.uniq == hosts_names, hosts_names.inspect)

# The addresses are literals in two places, slirp's network and host
# address in the launcher's -nic part and the guest's and the host's
# address in the hosts file, so this ties them: the guest's name has an
# address inside the part's net=, other than slirp's host address and
# name server (the network's .2 and .3), and host has the part's host=.
nic_options = Cm2fe::Vector::GUEST_NETWORK.split(",").filter_map do |option|
  option.split("=", 2) if option.include?("=")
end.to_h
check("the -nic part names slirp's network and host address",
      nic_options.key?("net") && nic_options.key?("host"), nic_options)
if nic_options.key?("net") && nic_options.key?("host")
  slirp_network = IPAddr.new(nic_options["net"])
  slirp_host = nic_options["host"]
  # slirp's own addresses, which no guest may take: its host address and
  # its name server, the network's .2 and .3.
  network_base = slirp_network.to_range.first.to_i
  slirp_own_addresses = [network_base + 2, network_base + 3]

  # Each name of the hosts file, with the address its line gives it.
  address_of_name = {}
  generated_file(base, "hosts").each_line(chomp: true) do |line|
    address, names = line.split("\t", 2)
    names.split(" ").each { |name| address_of_name[name] = address }
  end
  guest_address = address_of_name["cmfe"]
  check("the hosts file gives the guest's name an address inside the -nic " \
        "part's net=, other than slirp's .2 and .3",
        guest_address && slirp_network.include?(guest_address) &&
        !slirp_own_addresses.include?(IPAddr.new(guest_address).to_i),
        [nic_options, address_of_name])
  check("the hosts file gives host the -nic part's host= address",
        address_of_name["host"] == slirp_host &&
        slirp_network.include?(slirp_host),
        [nic_options, address_of_name])
end

# :uccs, :sizes and :fpu-uccs for every partition the machine accepts: the
# sequencers on ports 0 to S - 1 with equal shares and nil beyond, every
# sequencer listed (manual 16.6). The whole machine description is
# checked: it is the first machine's golden file with those three lines
# changed and nothing else.
FIRST_MACHINE_LISP = File.read(File.join(GOLDEN_DIR, "cm2-8k",
                                         "configuration.lisp"))
[
  [8192, 1, "(8192 nil nil nil)", "(0)"],
  [16_384, 1, "(16384 nil nil nil)", "(0)"],
  [16_384, 2, "(8192 8192 nil nil)", "(0 1)"],
  [32_768, 2, "(16384 16384 nil nil)", "(0 1)"],
  [32_768, 4, "(8192 8192 8192 8192)", "(0 1 2 3)"],
  [65_536, 4, "(16384 16384 16384 16384)", "(0 1 2 3)"]
].each do |processors, sequencers, sizes, fpu_uccs|
  settings = with_settings(BASE_SETTINGS,
                           "processors" => processors.to_s,
                           "sequencers" => sequencers.to_s)
  lisp = generated_file(GuestConfig.generate(settings, HOSTNAME),
                        "configuration.lisp")
  expected = FIRST_MACHINE_LISP
             .sub("\n          :uccs 1\n", "\n          :uccs #{sequencers}\n")
             .sub(":fpu-uccs (0)\n", ":fpu-uccs #{fpu_uccs}\n")
             .sub(":sizes '(8192 nil nil nil))", ":sizes '#{sizes})")
  check("processors #{processors}, sequencers #{sequencers}: :uccs " \
        "#{sequencers}, :sizes '#{sizes} and :fpu-uccs #{fpu_uccs}, the " \
        "rest as the first machine's",
        lisp == expected, "generated:\n#{lisp}\nexpected:\n#{expected}")
end

# The host list, the kernel's device lines and the unit list for one to
# four units at a base other than the shipped one: unit u at host-list
# position u with FEBI number u, at the base plus 65,536 u with vector
# 0x83 + 2u.
host_lists = ["((cmfe 0) nil nil nil)", "((cmfe 0) (cmfe 1) nil nil)",
              "((cmfe 0) (cmfe 1) (cmfe 2) nil)",
              "((cmfe 0) (cmfe 1) (cmfe 2) (cmfe 3))"]
device_lines = (0..3).map do |unit|
  "device\t\tcm#{unit} at vme24d32 ? csr 0x#{(0x7c + unit).to_s(16)}0000 " \
    "priority 3 vector cmintr 0x#{(0x83 + (2 * unit)).to_s(16)}"
end
(1..4).each do |units|
  settings = with_settings(BASE_SETTINGS,
                           "febi-units" => units.to_s,
                           "febi-vme-base" => 0x7c0000.to_s)
  generated = GuestConfig.generate(settings, HOSTNAME)
  lisp_lines = file_lines(generated, "configuration.lisp").map(&:strip)
  check("#{units} units: :host-list '#{host_lists[units - 1]}",
        lisp_lines.include?(":host-list '#{host_lists[units - 1]}"),
        lisp_lines.inspect)
  kernel_lines = file_lines(generated, "kernel-config")
  check("#{units} units: one device line each, in unit order",
        kernel_lines == device_lines.first(units), kernel_lines.inspect)
  expected_units = (0...units).map { |unit| "cm#{unit}\n" }.join
  check("#{units} units: the units file lists cm0 to cm#{units - 1}",
        generated_file(generated, "units") == expected_units)
end

finish("test-launcher-guest-config")
