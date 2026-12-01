#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the cm2-assets tool, run by "make check" as
#
#     sh tests/tools/cm2-assets.sh BUILD_DIR
#
# Every check runs twice: with the tool's default fast paths and with -F,
# all fast paths off, so both SHA-256 builds must give the same answers.
# The first part uses files the test writes itself. The second identifies
# the recovered microcode files and runs only when CM2_RUNTIME_DIR names
# the cm-runtime-6104 directory of the cmss611 archive. The third
# identifies the CMSS 6.1 build of microcode 6104 and runs only when
# CM2_CMSS61_F6104_DIR names its macrocode/cm2/paris/f6104 directory (from
# file 2 of tape 2 of cmss61.zip). The fourth identifies QEMU's bundled
# firmware and runs only when CM2_OPENBIOS_SPARC32 names the
# pc-bios/openbios-sparc32 file of QEMU 11.1.2. A variable that names a
# directory without its files fails, as in the C tests. The files are
# read where they are and never copied.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-assets
dis=$1/bin/cm2-dis
config=$(dirname "$0")/../data/cm2-8k.conf

scratch=$(mktemp -d "${TMPDIR:-/tmp}/cm2-assets.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0
fastpath_flag=

fail() {
	echo "FAIL cm2-assets${fastpath_flag:+ $fastpath_flag}: $*"
	failures=$((failures + 1))
}

# The tool under test, with the fast-path flag of the current pass.
assets() {
	"$tool" $fastpath_flag "$@"
}

# expect STATUS TEXT COMMAND...: COMMAND must exit with STATUS and print
# TEXT, a fixed string, on standard output or standard error.
expect() {
	expected_status=$1
	expected_text=$2
	shift 2
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne "$expected_status" ]; then
		fail "$*: exit status $status, expected $expected_status:" \
		    "$output"
		return
	fi
	case $output in
	*"$expected_text"*) ;;
	*) fail "$*: output lacks \"$expected_text\": $output" ;;
	esac
}

# refute TEXT COMMAND...: COMMAND must succeed without printing TEXT on
# either stream.
refute() {
	refuted_text=$1
	shift
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "$*: exit status $status: $output"
		return
	fi
	case $output in
	*"$refuted_text"*) fail "$*: output holds \"$refuted_text\"" ;;
	esac
}

# --- Files of our own ---------------------------------------------------

# SHA-256 of "abc" (FIPS 180-4 example).
abc_digest=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
# SHA-256 of QEMU 11.1.2's bundled openbios-sparc32 (research survey 12).
openbios_digest=bf6e231eeea72b17f97055a20de1195005cf79cbd6c118b7ca89287b4a77fd1f
printf 'abc' > "$scratch/abc"
printf 'model cm-200\n' > "$scratch/bad.conf"
# A file name with a newline in it.
newline_name="$scratch/new
line"
printf 'abc' > "$newline_name"

# Control-store images for -K (the layout of docs/cm2-manual.md 15.2):
# clean.cs maps address 13 of both layouts to its one pool word, words
# 0-3 = 0, 16, 0, 0: a literal of 16 and odd parity, the clean jump the
# loader rewrites; every other address is unused. random.cs holds random
# words at random addresses.
if ! ruby -e '
	addresses = 65_536
	map = Array.new(addresses, 0xffffffff)
	map[13] = 0
	image = [addresses, *map, addresses, *map].pack("V*")
	image << [8, 0, 0, 16, 0, 0, 0, 0, 0].pack("Vv*")
	File.binwrite(ARGV[0], image)' "$scratch/clean.cs" ||
    ! ruby "$(dirname "$0")/synthetic-cs.rb" 20261023 64 "$scratch/random.cs"; then
	echo "FAIL cm2-assets: cannot write the test images"
	exit 1
fi

# split.cs maps address 13 of the primary layout to a clean jump to 16 and
# of the alternate layout to a clean jump to 17, words 0-3 = 0, 17,
# 0x01000000, 0: bit 88, ODD-PARITY, makes the ones odd. split.expect holds
# the two lines -K must mark as written, with digests computed here from
# the 65,536 words each layout writes, each serialized as words 0-3
# little-endian.
if ! ruby -rdigest -e '
	addresses = 65_536
	primary = Array.new(addresses, 0xffffffff)
	alternate = primary.dup
	primary[13] = 0
	alternate[13] = 1
	image = [addresses, *primary, addresses, *alternate].pack("V*")
	image << [16].pack("V")
	image << [0, 0, 16, 0, 0, 0, 0, 0].pack("v*")
	image << [0, 0, 17, 0, 0, 0x0100, 0, 0].pack("v*")
	File.binwrite(ARGV[0], image)
	digest = lambda do |words|
		store = "\0".b * (16 * addresses)
		store[16 * 13, 16] = words.pack("V*")
		Digest::SHA256.hexdigest(store)
	end
	File.write(ARGV[1],
	    "primary 16 #{digest.call([0, 16, 0, 0])}  (as written)\n" \
	    "alternate 17 #{digest.call([0, 17, 0x01000000, 0])}  (as written)\n")
	' "$scratch/split.cs" "$scratch/split.expect"; then
	echo "FAIL cm2-assets: cannot write the test images"
	exit 1
fi

own_file_checks() {
	expect 1 "usage:" assets
	expect 1 "usage:" assets -l "$scratch/abc"
	expect 1 "unknown type 'bogus': use control-store, firmware, other or symbols" \
	    assets -t bogus "$scratch/abc"
	# A file the table does not hold is reported as unknown, under every
	# type, after a warning naming its digest; the strict switch refuses
	# it and prints no line for it.
	expect 0 "cm2-assets: '$scratch/abc': warning: not a known input file (sha256 $abc_digest)" \
	    assets "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': unknown, 3 bytes" \
	    assets "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': unknown, 3 bytes" \
	    assets -t control-store "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': unknown, 3 bytes" \
	    assets -t symbols "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': unknown, 3 bytes" \
	    assets -t firmware "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': unknown, 3 bytes" \
	    assets -c "$config" "$scratch/abc"
	expect 1 "cm2-assets: '$scratch/abc': not a known input file (sha256 $abc_digest); results are not backed by the checked builds; refused under the strict switch" \
	    assets -I "$scratch/abc"
	checks=$((checks + 1))
	refused=$(assets -I "$scratch/abc" 2>/dev/null)
	[ -z "$refused" ] || fail "-I listed a refused file: $refused"
	# A recorded file is not looked up, so it draws neither.
	refute "warning" assets -t other "$scratch/abc"
	refute "cm2-assets:" assets -I -t other "$scratch/abc"
	expect 0 "$abc_digest  '$scratch/abc': recorded, 3 bytes" \
	    assets -t other "$scratch/abc"
	expect 1 "not a regular file" assets -t other "$scratch"
	expect 1 "'$scratch/missing': cannot open" \
	    assets -t other "$scratch/missing"

	# A path is printed quoted, so it cannot split its line.
	expect 0 "$abc_digest  '$scratch/new\\x0aline': recorded, 3 bytes" \
	    assets -t other "$newline_name"

	# A failure does not stop the files after it.
	expect 1 "$abc_digest  '$scratch/abc': recorded" \
	    assets -t other "$scratch/missing" "$scratch/abc"

	# The configuration is parsed before any file, and reported by path.
	expect 1 "'$scratch/bad.conf': line 1: model cm-200 is not supported" \
	    assets -c "$scratch/bad.conf" -t other "$scratch/abc"
	expect 0 "recorded" assets -c "$config" -t other "$scratch/abc"

	# Output that cannot be written is a failure.
	expect 1 "cannot write standard output" sh -c \
	    '"$@" >&-' sh "$tool" $fastpath_flag -t other "$scratch/abc"
	expect 1 "cannot write standard output" sh -c \
	    '"$@" >&-' sh "$tool" $fastpath_flag -l

	# The table lists six microcode files, each with its variant, and
	# QEMU's bundled OpenBIOS, which lacks the vme node.
	expect 0 "CM-200 paris-ucode.mis symbol file, microcode 6104" \
	    assets -l
	expect 0 "CM-2 paris-ucode.cs control-store image, microcode 6104 (CMSS 6.1, Paris 6.1 final; cmss61.zip" \
	    assets -l
	expect 0 "$openbios_digest  382048  openbios-sparc32 firmware image, lacks the vme node (QEMU 11.1.2, OpenBIOS 1.1; QEMU 11.1.2 release tarball, pc-bios/)" \
	    assets -l
	listed=$(assets -l | wc -l | tr -d ' ')
	checks=$((checks + 1))
	[ "$listed" -eq 7 ] || fail "-l printed $listed lines, expected 7"

	known_contents_checks
}

# check_known_contents_lines FILE: FILE holds the ten lines of -K, five
# per layout, the primary first, at addresses 14 to 18, each with a
# 64-digit digest.
check_known_contents_lines() {
	checks=$((checks + 1))
	expected_lines=$(for layout in primary alternate; do
		for address in 14 15 16 17 18; do
			echo "$layout $address"
		done
	done)
	actual_lines=$(sed 's/^\([a-z]* [0-9]*\) [0-9a-f]\{64\}\(  (as written)\)\{0,1\}$/\1/' \
	    "$1")
	[ "$actual_lines" = "$expected_lines" ] ||
	    fail "-K printed lines other than five per layout: $(cat "$1")"
}

# -K: the known-contents digests of an image (design-sequencer.md 6.11).
known_contents_checks() {
	expect 1 "usage:" assets -K
	expect 1 "usage:" assets -K "$scratch/clean.cs" "$scratch/clean.cs"
	expect 1 "usage:" assets -K -c "$config" "$scratch/clean.cs"
	expect 1 "usage:" assets -K -l "$scratch/clean.cs"
	expect 1 "usage:" assets -K -t control-store "$scratch/clean.cs"

	# A file that is not an image: warned about as unknown, then refused
	# by the parser; refused as unknown under the strict switch.
	expect 1 "cm2-assets: '$scratch/abc': warning: not a known input file" \
	    assets -K "$scratch/abc"
	expect 1 "'$scratch/abc': control-store image: 3 bytes, too short" \
	    assets -K "$scratch/abc"
	expect 1 "'$scratch/abc': not a known input file (sha256 $abc_digest); results are not backed by the checked builds; refused under the strict switch" \
	    assets -I -K "$scratch/abc"

	# An image whose address 13 is a clean jump to 16 in both layouts:
	# five lines a layout, the line at 16 marked as written.
	checks=$((checks + 1))
	if assets -K "$scratch/clean.cs" > "$scratch/clean.out" \
	    2> "$scratch/clean.err"; then
		check_known_contents_lines "$scratch/clean.out"
		checks=$((checks + 1))
		marked=$(grep '(as written)$' "$scratch/clean.out" |
		    cut -d ' ' -f 1,2 | tr '\n' ' ')
		[ "$marked" = "primary 16 alternate 16 " ] ||
		    fail "-K marked '$marked' as written, expected 16 in each layout"
		checks=$((checks + 1))
		grep -q 'warning: not a known input file' "$scratch/clean.err" ||
		    fail "-K gave no unknown-file warning: $(cat "$scratch/clean.err")"
	else
		fail "-K refused the clean image: $(cat "$scratch/clean.err")"
	fi
	expect 1 "refused under the strict switch" assets -I -K "$scratch/clean.cs"

	# Layouts that differ at address 13: each marks its own jump as
	# written, with the digest of its own words.
	checks=$((checks + 1))
	if assets -K "$scratch/split.cs" > "$scratch/split.out" 2> /dev/null; then
		check_known_contents_lines "$scratch/split.out"
		checks=$((checks + 1))
		grep '(as written)$' "$scratch/split.out" > "$scratch/split.marked"
		cmp -s "$scratch/split.marked" "$scratch/split.expect" ||
		    fail "-K marked $(cat "$scratch/split.marked") as written," \
		    "expected $(cat "$scratch/split.expect")"
	else
		fail "-K refused the split image"
	fi

	# A random image: address 13 is no clean jump, so each layout is
	# reported after its five lines and the run fails.
	checks=$((checks + 1))
	if assets -K "$scratch/random.cs" > "$scratch/random.out" \
	    2> "$scratch/random.err"; then
		fail "-K accepted a random address 13"
	fi
	check_known_contents_lines "$scratch/random.out"
	for layout in primary alternate; do
		checks=$((checks + 1))
		grep -q "the $layout layout's address 13 jumps to none of the dispatch cycles 14 to 18 (sha256 of the layout as written [0-9a-f]\{64\})" \
		    "$scratch/random.err" ||
		    fail "-K did not report the $layout layout: $(cat "$scratch/random.err")"
	done
	checks=$((checks + 1))
	! grep -q '(as written)' "$scratch/random.out" ||
	    fail "-K marked a rewrite of a random address 13 as written"

	# The fast paths change no digest.
	checks=$((checks + 1))
	"$tool" -F -K "$scratch/clean.cs" 2>/dev/null > "$scratch/clean-ref.out"
	"$tool" -K "$scratch/clean.cs" 2>/dev/null > "$scratch/clean-fast.out"
	cmp -s "$scratch/clean-ref.out" "$scratch/clean-fast.out" ||
	    fail "-K prints other digests with -F"

	# Output that cannot be written is a failure.
	expect 1 "cannot write standard output" sh -c \
	    '"$@" >&-' sh "$tool" $fastpath_flag -K "$scratch/clean.cs"
}

# --- The recovered microcode files --------------------------------------

# known_contents_recovered_checks IMAGE: -K succeeds on IMAGE, marks the
# jump to 16 as written in each layout, and the marked digest equals the
# layout digest cm2-dis -H prints. Only verdicts are printed.
known_contents_recovered_checks() {
	checks=$((checks + 1))
	if ! assets -K "$1" > "$scratch/recovered.out" 2>&1; then
		fail "-K refused '$1'"
		return
	fi
	check_known_contents_lines "$scratch/recovered.out"
	if ! "$dis" -H "$1" > "$scratch/recovered-dis.out" 2>/dev/null; then
		checks=$((checks + 1))
		fail "cm2-dis -H refused '$1'"
		return
	fi
	for layout in primary alternate; do
		checks=$((checks + 1))
		marked=$(sed -n "s/^$layout 16 \([0-9a-f]*\)  (as written)$/\1/p" \
		    "$scratch/recovered.out")
		dis_digest=$(sed -n "s/^$layout \([0-9a-f]*\)$/\1/p" \
		    "$scratch/recovered-dis.out")
		[ -n "$marked" ] && [ "$marked" = "$dis_digest" ] ||
		    fail "-K '$1': the $layout layout as written is not the" \
		        "jump to 16 with cm2-dis -H's digest"
	done
}

runtime=${CM2_RUNTIME_DIR:-}

known_file_checks() {
	cm2=$runtime/microcode-cm2
	cm200=$runtime/microcode-cm200

	expect 0 "d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e  '$cm2/paris-ucode.cs': CM-2 paris-ucode.cs control-store image, microcode 6104" \
	    assets "$cm2/paris-ucode.cs"
	expect 0 "CM-2 paris-ucode.mis symbol file, microcode 6104" \
	    assets "$cm2/paris-ucode.mis"
	expect 0 "CM-200 paris-ucode.cs control-store image, microcode 6104" \
	    assets "$cm200/paris-ucode.cs"
	expect 0 "CM-200 paris-ucode.mis symbol file, microcode 6104" \
	    assets "$cm200/paris-ucode.mis"

	# The role must match, strict switch or not: no loader could parse a
	# file of the wrong kind.
	expect 0 "control-store image" \
	    assets -t control-store "$cm2/paris-ucode.cs"
	expect 1 "is the CM-2 paris-ucode.cs control-store image, not a symbol file" \
	    assets -t symbols "$cm2/paris-ucode.cs"
	expect 1 "is the CM-2 paris-ucode.cs control-store image, not a symbol file" \
	    assets -I -t symbols "$cm2/paris-ucode.cs"

	# A known file built for another model than the configured one is
	# reported after a warning naming the contradiction and its digest;
	# the strict switch refuses it.
	cm200_image_digest=48541701b7ffda65a8a4f29215f401d374cd2d066e8caaf8fa4609e797cb33a3
	not_configured="CM-200 paris-ucode.cs control-store image does not match the configured model CM-2 (sha256 $cm200_image_digest)"
	expect 0 "CM-2 paris-ucode.cs" \
	    assets -c "$config" "$cm2/paris-ucode.cs"
	expect 0 "cm2-assets: '$cm200/paris-ucode.cs': warning: $not_configured" \
	    assets -c "$config" "$cm200/paris-ucode.cs"
	expect 0 "$cm200_image_digest  '$cm200/paris-ucode.cs': CM-200 paris-ucode.cs control-store image, microcode 6104" \
	    assets -c "$config" "$cm200/paris-ucode.cs"
	expect 1 "cm2-assets: '$cm200/paris-ucode.cs': $not_configured; refused under the strict switch" \
	    assets -I -c "$config" "$cm200/paris-ucode.cs"
	checks=$((checks + 1))
	refused=$(assets -I -c "$config" "$cm200/paris-ucode.cs" 2>/dev/null)
	[ -z "$refused" ] || fail "-I listed a refused file: $refused"
	# A refusal does not stop the files after it.
	expect 1 "CM-2 paris-ucode.cs control-store image, microcode 6104" \
	    assets -I -c "$config" "$cm200/paris-ucode.cs" "$cm2/paris-ucode.cs"
	refute "cm2-assets:" assets -c "$config" "$cm2/paris-ucode.cs"
	refute "cm2-assets:" assets -I -c "$config" "$cm2/paris-ucode.cs"

	# -K on the recovered image: address 13 jumps to 16 in each layout,
	# and the line marked as written carries the layout digest cm2-dis -H
	# computes by its own path.
	known_contents_recovered_checks "$cm2/paris-ucode.cs"

	# Other recovered files are not in the table.
	expect 0 "not a known input file" assets "$cm2/trap-table.traps"
	expect 0 "recorded" assets -t other "$cm2/trap-table.traps"
}

# --- The CMSS 6.1 build of microcode 6104 -------------------------------

cmss61=${CM2_CMSS61_F6104_DIR:-}

cmss61_checks() {
	expect 0 "c08be7521c057f4c230775fca6e2580650f98ad6a97f97973d2cbd2df30e1150  '$cmss61/paris-ucode.cs': CM-2 paris-ucode.cs control-store image, microcode 6104 (CMSS 6.1, Paris 6.1 final)" \
	    assets -t control-store "$cmss61/paris-ucode.cs"
	expect 0 "d3808ed97ccacd9ad06b01fc567ad1d73b3ea19e6000df3e2746749ad44d438a  '$cmss61/paris-ucode.mis': CM-2 paris-ucode.mis symbol file, microcode 6104 (CMSS 6.1, Paris 6.1 final)" \
	    assets -t symbols "$cmss61/paris-ucode.mis"
	expect 0 "CM-2 paris-ucode.cs" \
	    assets -c "$config" "$cmss61/paris-ucode.cs"
	known_contents_recovered_checks "$cmss61/paris-ucode.cs"
}

# --- QEMU's bundled firmware --------------------------------------------

openbios=${CM2_OPENBIOS_SPARC32:-}

firmware_checks() {
	expect 0 "$openbios_digest  '$openbios': openbios-sparc32 firmware image, lacks the vme node (QEMU 11.1.2, OpenBIOS 1.1)" \
	    assets "$openbios"
	expect 0 "openbios-sparc32 firmware image" \
	    assets -t firmware "$openbios"
	# Firmware names no CM model, so a configuration contradicts nothing.
	refute "cm2-assets:" assets -I -c "$config" -t firmware "$openbios"
	# A firmware image is no microcode, and microcode no firmware.
	expect 1 "is the openbios-sparc32 firmware image, not a control-store image" \
	    assets -t control-store "$openbios"
	expect 1 "is the openbios-sparc32 firmware image, not a symbol file" \
	    assets -I -t symbols "$openbios"
	if [ "$run_known_file_checks" = true ]; then
		expect 1 "is the CM-2 paris-ucode.cs control-store image, not a firmware image" \
		    assets -t firmware "$runtime/microcode-cm2/paris-ucode.cs"
	fi
}

if [ -z "$openbios" ]; then
	echo "cm2-assets: firmware checks skipped: CM2_OPENBIOS_SPARC32 is not set"
	run_firmware_checks=false
elif [ ! -f "$openbios" ]; then
	checks=$((checks + 1))
	fail "CM2_OPENBIOS_SPARC32 names no file"
	run_firmware_checks=false
else
	run_firmware_checks=true
fi

if [ -z "$cmss61" ]; then
	echo "cm2-assets: CMSS 6.1 checks skipped: CM2_CMSS61_F6104_DIR is not set"
	run_cmss61_checks=false
elif [ ! -f "$cmss61/paris-ucode.cs" ]; then
	checks=$((checks + 1))
	fail "CM2_CMSS61_F6104_DIR holds no paris-ucode.cs"
	run_cmss61_checks=false
else
	run_cmss61_checks=true
fi

if [ -z "$runtime" ]; then
	echo "cm2-assets: known-file checks skipped: CM2_RUNTIME_DIR is not set"
	run_known_file_checks=false
elif [ ! -f "$runtime/microcode-cm2/paris-ucode.cs" ]; then
	checks=$((checks + 1))
	fail "CM2_RUNTIME_DIR holds no microcode-cm2/paris-ucode.cs"
	run_known_file_checks=false
else
	run_known_file_checks=true
fi

for fastpath_flag in "" -F; do
	own_file_checks
	if [ "$run_known_file_checks" = true ]; then
		known_file_checks
	fi
	if [ "$run_cmss61_checks" = true ]; then
		cmss61_checks
	fi
	if [ "$run_firmware_checks" = true ]; then
		firmware_checks
	fi
done

if [ "$failures" -ne 0 ]; then
	echo "cm2-assets: $failures of $checks checks FAILED"
	exit 1
fi
echo "cm2-assets: $checks checks ok, with and without fast paths"
