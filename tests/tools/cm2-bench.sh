#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the cm2-bench tool, run by "make check" as
#
#     sh tests/tools/cm2-bench.sh BUILD_DIR
#
# The workloads that need no filled memory run briefly, at 1,024
# processors, under the default fast paths, with none (-F) and with one
# removed (-n); every report line names its workload and fast-path set.
# The cost model's two workloads and the SHA-256 workload run once each.
# Then the flags' errors:
# an unknown workload or fast path, -F with -a, and a count out of range,
# each failing with exit status 1.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-bench

failures=0
checks=0

fail() {
	echo "FAIL cm2-bench: $*"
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
	*) fail "$*: no \"$expected_text\" in: $output" ;;
	esac
}

# expect_report WORKLOAD SET COMMAND...: COMMAND must succeed and print a
# report line of WORKLOAD at 1,024 processors in one section under SET.
expect_report() {
	workload=$1
	set=$2
	shift 2
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "$*: exit status $status: $output"
		return
	fi
	if ! printf '%s\n' "$output" |
	    grep -Eq "^$workload +1024 +1 +$set +1 +1024 +[0-9.]+ +[0-9.]+\$"; then
		fail "$*: no report of $workload under $set in: $output"
	fi
}

short="-r 1 -b 1024 -p 1024"
for workload in array-random array-flip array-parity; do
	# shellcheck disable=SC2086
	expect_report "$workload" default "$tool" $short "$workload"
done
# array-context fills its 4,096 rows first, as lights-strobe does, then
# loads its context, which the bench refuses if it is all zeros or all
# ones; the reference engine (-F) runs it too.
# shellcheck disable=SC2086
expect_report array-context default "$tool" $short array-context
# shellcheck disable=SC2086
expect_report array-context none "$tool" $short -F array-context
# shellcheck disable=SC2086
expect_report array-flip none "$tool" $short -F array-flip
# shellcheck disable=SC2086
expect_report array-random "without array-packed" "$tool" $short \
    -n array-packed array-random
# shellcheck disable=SC2086
expect 0 "# host " "$tool" $short array-random

# lights-strobe reports each mix, the baseline and the strobing one.
checks=$((checks + 1))
# shellcheck disable=SC2086
output=$("$tool" $short lights-strobe 2>&1)
for every in 2 10 100 1000 24000; do
	for mix in base strobe; do
		if ! printf '%s\n' "$output" | grep -Eq \
		    "^lights-$mix/$every +1024 +1 +default +1 +1024 +[0-9.]+ +[0-9.]+\$"; then
			fail "lights-strobe: no lights-$mix/$every line in:" \
			    "$output"
		fi
	done
done

# The cost model's workloads: one modeled second of the blinking wait
# serves 124,999 refresh requests by either path (the request at the
# second's last tick is not served within it), and the slot workload
# reports one and four sections.
checks=$((checks + 1))
output=$("$tool" -r 1 timing-period 2>&1)
for path in advance stepping; do
	if ! printf '%s\n' "$output" |
	    grep -Eq "^timing-period +$path +124999 +[0-9.]+ +[0-9.]+\$"; then
		fail "timing-period: no $path line in: $output"
	fi
done
checks=$((checks + 1))
output=$("$tool" -r 1 timing-slot 2>&1)
for sections in 1 4; do
	if ! printf '%s\n' "$output" |
	    grep -Eq "^timing-slot +$sections +[0-9]+ +[0-9.]+\$"; then
		fail "timing-slot: no line for $sections sections in: $output"
	fi
done

# The SHA-256 workload: each form over each message size under both sets.
checks=$((checks + 1))
output=$("$tool" -r 1 sha256 2>&1)
for form in one-shot incremental; do
	for set in default none; do
		for bytes in 64 1048576; do
			if ! printf '%s\n' "$output" | grep -Eq \
			    "^sha256 +$form +$set +$bytes +[0-9]+ +[0-9.]+ +[0-9.]+\$"; then
				fail "sha256: no $form line under $set for" \
				    "$bytes bytes in: $output"
			fi
		done
	done
done

# The sequencer's workloads. Without the user's files seq-step replays
# only the random stream, under the default fetch and decoding at each
# fetch, and the workloads that need the image say they are skipped.
checks=$((checks + 1))
output=$("$tool" -r 1 seq-step 2>&1)
status=$?
if [ "$status" -ne 0 ]; then
	fail "seq-step: exit status $status, expected 0: $output"
fi
for fetch in "default" "without microword-predecode"; do
	if ! printf '%s\n' "$output" |
	    grep -Eq "^seq-step +random +$fetch +[0-9]+ +[0-9.]+\$"; then
		fail "seq-step: no random line under $fetch in: $output"
	fi
done
for workload in seq-slot seq-runahead-depth fe-idle-blink fe-idle-scan; do
	expect 0 "skipped without the user's files" "$tool" -r 1 "$workload"
done
expect 1 "-s: " "$tool" -s /nonexistent/paris-ucode.mis seq-step
# -g names the booted machine in the header, which the random stream,
# run on a core of its own, says it does not use.
expect 0 "# seq-step: booted machine of 65536 processors on 4 sequencers" \
    "$tool" -r 1 -g 4 seq-step
expect 0 "# seq-step random: one core of its own, not the booted machine" \
    "$tool" -r 1 -g 4 seq-step

# seq-host and seq-host-group need none of the user's files: a short run
# reports each kind of operation and all four, and -b below one turn is
# refused.
for workload in seq-host seq-host-group; do
	checks=$((checks + 1))
	output=$("$tool" -r 1 -b 400 "$workload" 2>&1)
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "$workload: exit status $status, expected 0: $output"
	fi
	for kind in push pop read write; do
		if ! printf '%s\n' "$output" |
		    grep -Eq "^$workload +$kind +100 +[0-9.]+\$"; then
			fail "$workload: no $kind line in: $output"
		fi
	done
	if ! printf '%s\n' "$output" |
	    grep -Eq "^$workload +all +400 +[0-9.]+\$"; then
		fail "$workload: no line for all four in: $output"
	fi
	expect 1 "fewer operations than one turn" "$tool" -r 1 -b 3 \
	    "$workload"
done

# With CM2_RUNTIME_DIR, seq-step records and replays every stream of the
# booted image, and on gangs seq-step and seq-slot run every stream.
runtime=${CM2_RUNTIME_DIR:-}
if [ -n "$runtime" ]; then
	image=$runtime/microcode-cm2/paris-ucode.cs
	symbols=$runtime/microcode-cm2/paris-ucode.mis
	checks=$((checks + 1))
	output=$("$tool" -r 1 -i "$image" -s "$symbols" seq-step 2>&1)
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "seq-step: exit status $status, expected 0: $output"
	fi
	for stream in dispatch-wait copy-loop memory-clear random; do
		for fetch in "default" "without microword-predecode"; do
			if ! printf '%s\n' "$output" | grep -Eq \
			    "^seq-step +$stream +$fetch +[0-9]+ +[0-9.]+\$"; then
				fail "seq-step: no $stream line under $fetch" \
				    "in: $output"
			fi
		done
	done
	for workload in "4 seq-step" "2 seq-slot"; do
		# shellcheck disable=SC2086
		set -- $workload
		checks=$((checks + 1))
		output=$("$tool" -r 1 -g "$1" -i "$image" -s "$symbols" \
		    "$2" 2>&1)
		status=$?
		if [ "$status" -ne 0 ]; then
			fail "-g $1 $2: exit status $status, expected 0:" \
			    "$output"
		fi
		for stream in dispatch-wait copy-loop memory-clear; do
			if ! printf '%s\n' "$output" |
			    grep -Eq "^$2 +$stream +"; then
				fail "-g $1 $2: no $stream line in: $output"
			fi
		done
	done
else
	echo "cm2-bench: the image's streams skipped: CM2_RUNTIME_DIR is not set"
fi

# shellcheck disable=SC2086
expect 1 "array-nothing: no such workload" "$tool" $short array-nothing
expect 1 "no such fast path" "$tool" -n array-nothing array-random
expect 1 "usage:" "$tool" -F -a array-random
expect 1 "runs" "$tool" -r 0 array-random
# A booted machine has one, two or four sequencers.
expect 1 "sequencers: 3 is not 1, 2 or 4" "$tool" -g 3 fe-idle-blink
expect 1 "sequencers" "$tool" -g 8 fe-idle-blink
# Only digits: behind a blank strtoull() would accept a sign and negate.
expect 1 "runs" "$tool" -r " -18446744073709551615" array-random

if [ "$failures" -ne 0 ]; then
	echo "cm2-bench: $failures of $checks checks failed"
	exit 1
fi
echo "cm2-bench: $checks checks ok"
