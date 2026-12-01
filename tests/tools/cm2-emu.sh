#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the cm2-emu commands other than boot (tests/tools/cm2-boot.sh):
# config, the -s settings every command shares, serve's descriptors and
# exit status, and replay with its snapshot operand, run by "make check"
# as
#
#     sh tests/tools/cm2-emu.sh BUILD_DIR
#
# The sessions themselves, a front end and a program driving serve over
# its two sockets, and the replays of their recordings, are
# tests/tools/cm2-emu-session.rb, which this script runs.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-emu
binary_trace=$1/tests/binary-trace
data=$(dirname "$0")/../data
config=$data/cm2-8k.conf

scratch=$(mktemp -d "${TMPDIR:-/tmp}/cm2-emu.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL cm2-emu: $*"
	failures=$((failures + 1))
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

# same_output FILE COMMAND...: COMMAND must succeed, print nothing on
# standard error, and print exactly FILE's bytes on standard output.
same_output() {
	expected_file=$1
	shift
	checks=$((checks + 1))
	if ! "$@" > "$scratch/out" 2> "$scratch/err"; then
		fail "$*: failed: $(cat "$scratch/err")"
		return
	fi
	if [ -s "$scratch/err" ]; then
		fail "$*: printed on standard error: $(cat "$scratch/err")"
	elif ! cmp -s "$expected_file" "$scratch/out"; then
		fail "$*: output differs from $expected_file:" \
		    "$(diff "$expected_file" "$scratch/out")"
	fi
}

# The settings of cm2-8k.conf as -s flags, in the file's order: each
# line that is not a comment, its two words joined by "=".
setting_line='^\([a-z][a-z0-9-]*\)[[:space:]][[:space:]]*\([^[:space:]#]*\).*$'
settings=$(sed -n "s/$setting_line/-s \1=\2/p" "$config")
# The same flags in another order: the file's lines reversed.
shuffled=$(printf '%s\n' "$settings" | sed -n '1!G;h;$p')

# --- config -----------------------------------------------------------

config_checks() {
	for conf in "$data"/*.conf; do
		same_output "${conf%.conf}.config-out" "$tool" config -c "$conf"
	done
	same_output "$data/cm2-8k.config-out" "$tool" config $settings
	same_output "$data/cm2-8k.config-out" "$tool" config $shuffled

	expect 1 "usage: cm2-emu config" "$tool" config
	expect 1 "usage: cm2-emu config" "$tool" config -c "$config" extra
	expect 1 "-c and -s cannot be given together" \
	    "$tool" config -c "$config" $settings

	# A malformed setting names its position and key; nothing is
	# printed on standard output.
	expect 1 "setting 1 (model): no '=' between key and value" \
	    "$tool" config -s model
	expect 1 "setting 1 (''): empty key" "$tool" config -s =cm-2
	expect 1 "setting 1 (model): empty value" "$tool" config -s model=
	expect 1 "setting 1 (model), column 7: a blank" \
	    "$tool" config -s 'model= cm-2'
	expect 1 "setting 1 (model), column 11: a '#'" \
	    "$tool" config -s 'model=cm-2#x'
	long=$(printf '%0257d' 0)
	expect 1 "setting 1 (model): longer than 256 bytes" \
	    "$tool" config -s "model=$long"
	expect 1 "setting 16 (model): duplicate key model, first set on setting 1 (model)" \
	    "$tool" config $settings -s model=cm-2
	checks=$((checks + 1))
	if "$tool" config -s model > "$scratch/out" 2>/dev/null ||
	    [ -s "$scratch/out" ]; then
		fail "a refused configuration printed on standard output"
	fi

	expect 1 "cm2-emu: '$scratch/missing.conf': cannot open" \
	    "$tool" config -c "$scratch/missing.conf"
	expect 1 "cannot write standard output" sh -c \
	    '"$@" >&-' sh "$tool" config -c "$config"
}

# --- serve ------------------------------------------------------------

serve_checks() {
	expect 1 "usage: cm2-emu serve" "$tool" serve -c "$config"
	expect 1 "usage: cm2-emu serve" "$tool" serve -E 204800
	expect 1 "-E bus-timeout: '0' is not a number" \
	    "$tool" serve -E 0 -c "$config"
	expect 1 "-U interval: '86401' is not a number" \
	    "$tool" serve -E 204800 -U 86401 -c "$config"
	expect 1 "-M: 'bogus=1' is not resource=limit" \
	    "$tool" serve -E 204800 -M bogus=1 -c "$config"
	expect 1 "unknown fast path 'bogus'" \
	    "$tool" serve -E 204800 -n bogus -c "$config"
	expect 1 "-c and -s cannot be given together" \
	    "$tool" serve -E 204800 -c "$config" $settings
	expect 1 "-o: the recording's path is empty" \
	    "$tool" serve -E 204800 -o '' -c "$config"

	# Descriptors 3 and 4 must be open stream sockets.
	expect 1 "felink: descriptor 3 is not open" sh -c \
	    '"$@" 3<&- 4<&-' sh "$tool" serve -E 204800 -c "$config"
	expect 1 "felink: descriptor 3 is not a stream socket" sh -c \
	    '"$@" 3<"$0" 4<"$0"' "$config" "$tool" serve -E 204800 \
	    -c "$config"
}

# --- replay -----------------------------------------------------------

replay_checks() {
	expect 1 "usage: cm2-emu replay" "$tool" replay
	expect 1 "usage: cm2-emu replay" "$tool" replay a b c
	expect 1 "unknown fast path 'bogus'" "$tool" replay -n bogus a
	expect 1 "cm2-emu: '$scratch/missing.rec': " \
	    "$tool" replay "$scratch/missing.rec"
	expect 1 "not a regular file" "$tool" replay "$scratch"
	printf 'CM2FREC' > "$scratch/short.rec"
	expect 1 "the recording ends inside its header" \
	    "$tool" replay "$scratch/short.rec"
	# A short recording of format version 1 is refused by its version,
	# not called truncated: the magic, version 1, size 256, zero bytes.
	ruby -e 'File.binwrite(ARGV[0],
	    ["CM2FREC\0", 1, 256, ""].pack("a8VVa272"))' "$scratch/version-1.rec"
	expect 1 "recording format version 1 is not the version 3" \
	    "$tool" replay "$scratch/version-1.rec"
	printf '%02000d' 0 > "$scratch/zeros.rec"
	expect 1 "not a cm2 recording: wrong magic" \
	    "$tool" replay "$scratch/zeros.rec"
}

# --- replay's snapshot operand ----------------------------------------

# patch_byte FILE OFFSET OCTAL: overwrite FILE's byte at OFFSET with the
# byte whose octal value is OCTAL.
patch_byte() {
	printf "\\$3" | dd of="$1" bs=1 seek="$2" conv=notrunc 2> /dev/null
}

# binary-trace writes two binary traces, snapshot and restored.rec on
# the native route and full-system.snapshot and full-system.rec on the
# full-system route; a recording from power-up and a snapshot of the
# same configuration with another digest, power-up.rec and
# power-up.snapshot; and a snapshot of another configuration,
# other.snapshot (tests/binary-trace.c). Each snapshot holds about
# 35 MB, so they are removed once checked. binary-trace makes
# its temporary files inside the traces directory, which the EXIT trap
# removes with the rest of the scratch directory.
snapshot_checks() {
	traces=$scratch/traces
	trace=$traces/restored.rec
	snapshot=$traces/snapshot
	checks=$((checks + 1))
	if ! mkdir "$traces" || ! output=$("$binary_trace" "$traces" 2>&1)
	then
		fail "binary-trace: $output"
		return
	fi

	# The binary traces replay from their snapshots: the native one
	# with no configuration given, with the one it carries, and
	# without the fast paths, the full-system one with no
	# configuration given; the recording from power-up replays
	# without a snapshot.
	same_output /dev/null "$tool" replay "$trace" "$snapshot"
	same_output /dev/null "$tool" replay -c "$config" "$trace" "$snapshot"
	same_output /dev/null "$tool" replay -F "$trace" "$snapshot"
	same_output /dev/null "$tool" replay "$traces/full-system.rec" \
	    "$traces/full-system.snapshot"
	same_output /dev/null "$tool" replay "$traces/power-up.rec"

	# A starting point other than the recording's is refused: no
	# operand, an operand for a recording from power-up, a snapshot of
	# another route, refused by the restore's header; another snapshot
	# of the same configuration, refused by the replay for its digest;
	# and a snapshot of another configuration, refused naming both
	# hashes before anything is built. A given configuration other
	# than the recording's is refused before the snapshot is opened.
	expect 1 "which must be given as the second operand" \
	    "$tool" replay "$trace"
	expect 1 "the recording starts at power-up and takes no snapshot" \
	    "$tool" replay "$traces/power-up.rec" "$snapshot"
	expect 1 "the snapshot's route byte is 3, not 1" \
	    "$tool" replay "$traces/full-system.rec" "$snapshot"
	expect 1 "but a restore of snapshot " \
	    "$tool" replay "$trace" "$traces/power-up.snapshot"
	expect 1 "not a snapshot of the recording's machine: the snapshot carries configuration hash " \
	    "$tool" replay "$trace" "$traces/other.snapshot"
	sed 's/^febi-vme-base.*/febi-vme-base 8454144/' "$config" \
	    > "$scratch/other.conf"
	expect 1 "the recording was made with configuration hash" \
	    "$tool" replay -c "$scratch/other.conf" "$trace" "$snapshot"

	# A recording of the user-mode route takes no snapshot, even when
	# its header names one: power-up.rec with route 2 at byte 52 and a
	# starting snapshot at byte 168.
	cp "$traces/power-up.rec" "$scratch/user-mode.rec"
	patch_byte "$scratch/user-mode.rec" 52 002
	patch_byte "$scratch/user-mode.rec" 168 132
	expect 1 "the user-mode route has no snapshots, so its recordings take no snapshot" \
	    "$tool" replay "$scratch/user-mode.rec" "$snapshot"
	expect 1 "the user-mode route has no snapshots, so its recordings take no snapshot" \
	    "$tool" replay "$scratch/user-mode.rec"

	# The operand must be a regular file holding a machine snapshot.
	expect 1 "not a cm2 machine snapshot" \
	    "$tool" replay "$trace" "$traces/power-up.rec"
	expect 1 "not a regular file" "$tool" replay "$trace" "$traces"
	expect 1 "cm2-emu: '$traces/missing': " \
	    "$tool" replay "$trace" "$traces/missing"
	rm -f "$snapshot" "$traces"/*.snapshot
}

config_checks
serve_checks
replay_checks
snapshot_checks

checks=$((checks + 1))
if ! session_output=$(ruby "$(dirname "$0")/cm2-emu-session.rb" "$tool" \
    "$config" "$scratch" 2>&1); then
	fail "sessions: $session_output"
fi

if [ "$failures" -ne 0 ]; then
	echo "cm2-emu: $failures of $checks checks FAILED"
	exit 1
fi
echo "cm2-emu: $checks checks ok"
