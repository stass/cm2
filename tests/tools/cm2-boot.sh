#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of "cm2-emu boot", the native loader, run by "make check" as
#
#     sh tests/tools/cm2-boot.sh BUILD_DIR
#
# Every check runs twice: with the tool's default fast paths and with -F,
# all fast paths off. The first part uses an image the test writes
# itself, whose store the known-contents table does not hold; its
# digests are checked against cm2-assets -K, which computes them by
# another path. The second boots the recovered images and runs only when
# CM2_RUNTIME_DIR names the cm-runtime-6104 directory of the cmss611
# archive; the third boots the CMSS 6.1 build and runs only when
# CM2_CMSS61_F6104_DIR names its macrocode/cm2/paris/f6104 directory. A
# variable that names a directory without its files fails. The files are
# read where they are and never copied.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-emu
assets_tool=$1/bin/cm2-assets
config=$(dirname "$0")/../data/cm2-8k.conf
# The same configuration as -s flags: each line that is not a comment,
# its two words joined by "=".
settings=$(sed -n 's/^\([a-z][a-z0-9-]*\)[[:space:]][[:space:]]*\([^[:space:]#]*\).*$/-s \1=\2/p' \
    "$config")

scratch=$(mktemp -d "${TMPDIR:-/tmp}/cm2-boot.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0
fastpath_flag=

fail() {
	echo "FAIL cm2-emu boot${fastpath_flag:+ $fastpath_flag}: $*"
	failures=$((failures + 1))
}

# The tool under test, with the fast-path flag of the current pass.
boot() {
	"$tool" boot $fastpath_flag "$@"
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

# The configuration with WTL3164 FPUs, whose layout is the alternate.
sed 's/^fpu[[:space:]].*/fpu			wtl3164/' "$config" \
    > "$scratch/wtl3164.conf"
printf 'model cm-200\n' > "$scratch/bad.conf"
printf 'abc' > "$scratch/abc"

# clean.cs maps address 13 of both layouts to its one pool word, words
# 0-3 = 0, 16, 0, 0: a literal of 16 and odd parity, the clean jump the
# loader rewrites; every other address is unused and loads as zeros (the
# layout of docs/cm2-manual.md 15.2).
if ! ruby -e '
	addresses = 65_536
	map = Array.new(addresses, 0xffffffff)
	map[13] = 0
	image = [addresses, *map, addresses, *map].pack("V*")
	image << [8, 0, 0, 16, 0, 0, 0, 0, 0].pack("Vv*")
	File.binwrite(ARGV[0], image)' "$scratch/clean.cs"; then
	echo "FAIL cm2-emu boot: cannot write the test image"
	exit 1
fi
clean_digest=$(shasum -a 256 "$scratch/clean.cs" | cut -d ' ' -f 1)

# known_digest LAYOUT ADDRESS IMAGE: the digest cm2-assets -K gives the
# store of IMAGE's LAYOUT with address 13 jumping to ADDRESS. When
# cm2-assets gives none it prints a word no output of cm2-emu boot holds, so
# the check that uses it fails rather than matching any digest.
known_digest() {
	digest=$("$assets_tool" -K "$3" 2>/dev/null |
	    sed -n "s/^$1 $2 \([0-9a-f]\{64\}\)\( .*\)\{0,1\}\$/\1/p")
	if [ -n "$digest" ]; then
		printf '%s\n' "$digest"
	else
		printf 'no-digest-from-cm2-assets\n'
	fi
}

own_image_checks() {
	expect 1 "usage: cm2-emu boot" "$tool"
	expect 1 "unknown command 'bogus'" "$tool" bogus
	expect 1 "usage: cm2-emu boot" boot "$scratch/clean.cs"
	expect 1 "usage: cm2-emu boot" boot -c "$config"
	expect 1 "usage: cm2-emu boot" boot -c "$config" "$scratch/clean.cs" \
	    "$scratch/clean.cs"
	expect 1 "-c and -s cannot be given together" \
	    boot -c "$config" $settings "$scratch/clean.cs"
	expect 1 "setting 1 (model): no '=' between key and value" \
	    boot -s model "$scratch/clean.cs"
	for bad in 13 19 x 16x -16; do
		expect 1 "-D address: '$bad' is not a number from 14 to 18" \
		    boot -D "$bad" -c "$config" "$scratch/clean.cs"
	done
	for bad in -1 x 1e3 18446744073709551616; do
		expect 1 "-u ns: '$bad' is not a number" \
		    boot -u "$bad" -c "$config" "$scratch/clean.cs"
	done
	# Only digits: no leading blank, behind which strtoull() would
	# accept a sign and negate, -18446744073709551600 becoming 16.
	expect 1 "-D address: ' -18446744073709551600' is not a number" \
	    boot -D " -18446744073709551600" -c "$config" "$scratch/clean.cs"
	expect 1 "-D address: ' 16' is not a number" \
	    boot -D " 16" -c "$config" "$scratch/clean.cs"
	expect 1 "-u ns: ' -1' is not a number" \
	    boot -u " -1" -c "$config" "$scratch/clean.cs"
	expect 1 "-u ns: '' is not a number" \
	    boot -u "" -c "$config" "$scratch/clean.cs"

	# The configuration is read first and reported by path.
	expect 1 "cm2-emu: '$scratch/missing.conf': cannot open" \
	    boot -c "$scratch/missing.conf" "$scratch/clean.cs"
	expect 1 "'$scratch/bad.conf': line 1: model cm-200 is not supported" \
	    boot -c "$scratch/bad.conf" "$scratch/clean.cs"
	# The image is reported by path, without the library naming it.
	expect 1 "cm2-emu: '$scratch/missing.cs': cannot open" \
	    boot -c "$config" "$scratch/missing.cs"
	expect 1 "'$scratch/abc': control-store image: 3 bytes, too short" \
	    boot -c "$config" "$scratch/abc"

	# An image the asset table does not hold loads after a warning
	# naming its digest; its store is reported unknown, and the strict
	# switch refuses the image.
	expect 0 "cm2-emu: warning: not a known input file (sha256 $clean_digest)" \
	    boot -c "$config" "$scratch/clean.cs"
	expect 0 "image unknown: not in the known-contents table" \
	    boot -c "$config" "$scratch/clean.cs"
	expect 1 "not a known input file (sha256 $clean_digest); results are not backed by the checked builds; refused under the strict switch" \
	    boot -I -c "$config" "$scratch/clean.cs"

	# The store is the layout the FPUs take, address 13 as written or
	# rewritten by -D, with the digest cm2-assets -K computes.
	expect 0 "store $(known_digest primary 16 "$scratch/clean.cs")" \
	    boot -c "$config" "$scratch/clean.cs"
	expect 0 "store $(known_digest primary 17 "$scratch/clean.cs")" \
	    boot -D 17 -c "$config" "$scratch/clean.cs"
	# The configuration as -s flags is the same machine.
	expect 0 "store $(known_digest primary 16 "$scratch/clean.cs")" \
	    boot $settings "$scratch/clean.cs"
	expect 0 "store $(known_digest alternate 14 "$scratch/clean.cs")" \
	    boot -D 14 -c "$scratch/wtl3164.conf" "$scratch/clean.cs"

	# -u runs the started core, whose first slot identifies the store
	# and warns about it, and reports where the core is.
	expect 0 "sequencer 0 micro-address 0x" \
	    boot -u 10000 -c "$config" "$scratch/clean.cs"
	expect 0 "cm2-emu: warning: sequencer 0 store $(known_digest primary 16 "$scratch/clean.cs"): not in the known-contents table" \
	    boot -u 10000 -c "$config" "$scratch/clean.cs"
	refute "cm2-emu: warning: sequencer" \
	    boot -c "$config" "$scratch/clean.cs"
	expect 1 "a run of 18446744073709551615 ns" \
	    boot -u 18446744073709551615 -c "$config" "$scratch/clean.cs"

	# Output that cannot be written is a failure.
	expect 1 "cannot write standard output" sh -c \
	    '"$@" >&-' sh "$tool" boot $fastpath_flag -c "$config" \
	    "$scratch/clean.cs"
}

# --- The recovered images -----------------------------------------------

# recovered_checks IMAGE SHA256 RELEASE: IMAGE, a known CM-2 image, loads
# in each layout and its store is the one the table names, as written and
# rewritten; started, its core runs; under the strict switch the boot
# stops at the halt's reset pulse, prints the stop record and fails.
recovered_checks() {
	refute "warning" boot -c "$config" "$1"
	expect 0 "image paris-ucode.cs, CM-2 $3 (sha256 $2)" \
	    boot -c "$config" "$1"
	expect 0 "store $(known_digest primary 16 "$1")" boot -c "$config" "$1"
	expect 0 "layout primary" boot -c "$config" "$1"
	expect 0 "dispatch 16" boot -c "$config" "$1"
	expect 0 "store $(known_digest alternate 18 "$1")" \
	    boot -D 18 -c "$scratch/wtl3164.conf" "$1"
	expect 0 "layout alternate" boot -c "$scratch/wtl3164.conf" "$1"
	expect 0 "dispatch 18" boot -D 18 -c "$config" "$1"
	expect 0 "running" boot -u 1000000 -c "$config" "$1"
	expect 1 "strict mode refuses seq-reset-effects" \
	    boot -I -c "$config" "$1"
	checks=$((checks + 1))
	strict_output=$(boot -I -c "$config" "$1" 2>/dev/null)
	case $strict_output in
	"stop 0x03000000 "*) ;;
	*) fail "-I '$1' printed something other than the stop record:" \
	    "$strict_output" ;;
	esac
}

runtime=${CM2_RUNTIME_DIR:-}

runtime_checks() {
	recovered_checks "$runtime/microcode-cm2/paris-ucode.cs" \
	    d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e \
	    "CMOST 6.1.1, runtime 6104"

	# The CM-200 image on a CM-2 loads after a warning naming the
	# contradiction and its digest, as a real CM-2 would load it; the
	# strict switch refuses it.
	cm200=$runtime/microcode-cm200/paris-ucode.cs
	cm200_digest=48541701b7ffda65a8a4f29215f401d374cd2d066e8caaf8fa4609e797cb33a3
	not_configured="sha256 $cm200_digest: CM-200 paris-ucode.cs control-store image does not match the configured model CM-2"
	expect 0 "cm2-emu: warning: $not_configured" boot -c "$config" "$cm200"
	expect 0 "image paris-ucode.cs, CM-200 CMOST 6.1.1, runtime 6104" \
	    boot -c "$config" "$cm200"
	expect 1 "cm2-emu: '$cm200': $not_configured; refused under the strict switch" \
	    boot -I -c "$config" "$cm200"
}

cmss61=${CM2_CMSS61_F6104_DIR:-}

cmss61_checks() {
	recovered_checks "$cmss61/paris-ucode.cs" \
	    c08be7521c057f4c230775fca6e2580650f98ad6a97f97973d2cbd2df30e1150 \
	    "CMSS 6.1, Paris 6.1 final"
}

if [ -z "$runtime" ]; then
	echo "cm2-emu boot: CMOST 6.1.1 checks skipped: CM2_RUNTIME_DIR is not set"
	run_runtime_checks=false
elif [ ! -f "$runtime/microcode-cm2/paris-ucode.cs" ]; then
	checks=$((checks + 1))
	fail "CM2_RUNTIME_DIR holds no microcode-cm2/paris-ucode.cs"
	run_runtime_checks=false
else
	run_runtime_checks=true
fi

if [ -z "$cmss61" ]; then
	echo "cm2-emu boot: CMSS 6.1 checks skipped: CM2_CMSS61_F6104_DIR is not set"
	run_cmss61_checks=false
elif [ ! -f "$cmss61/paris-ucode.cs" ]; then
	checks=$((checks + 1))
	fail "CM2_CMSS61_F6104_DIR holds no paris-ucode.cs"
	run_cmss61_checks=false
else
	run_cmss61_checks=true
fi

for fastpath_flag in "" -F; do
	own_image_checks
	if [ "$run_runtime_checks" = true ]; then
		runtime_checks
	fi
	if [ "$run_cmss61_checks" = true ]; then
		cmss61_checks
	fi
done

if [ "$failures" -ne 0 ]; then
	echo "cm2-emu boot: $failures of $checks checks FAILED"
	exit 1
fi
echo "cm2-emu boot: $checks checks ok, with and without fast paths"
