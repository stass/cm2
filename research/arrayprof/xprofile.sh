#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# xprofile.sh: one Instruments Time Profiler recording of cm2-bench, for
# the packed engine's profile (docs/host-measurements.md section 21).
#
# usage: sh research/arrayprof/xprofile.sh [-a pid]... out bench [arg...]
#
# It waits until no other heavy job runs on the host: no process named
# cm2-bench or qemu-system*, and no command line holding run-jobs.rb or
# "cm2-emu replay", except the processes each -a names (a long session
# allowed to run beside the measurement). Then it launches the cm2-bench
# program bench with the arguments under xctrace's Time Profiler
# template, which samples every millisecond, and exports the trace's
# time-profile table. out is a path prefix in a directory that exists;
# it writes
#
#	out.load.txt	the time and load average before, the load after
#	out.bench.txt	cm2-bench's report
#	out.xctrace.txt	xctrace's messages and its exit status
#	out.trace	the recording, a directory, which must not exist
#	out.xml		the time-profile table, for analyze.rb
#
# Exit status: 0 if the recording and the export were made, 1 otherwise.

set -u

usage() {
	echo "usage: sh $0 [-a pid]... out bench [arg...]" >&2
	exit 1
}

allowed=" "
while getopts a: option; do
	case $option in
	a)
		allowed="$allowed$OPTARG "
		;;
	*)
		usage
		;;
	esac
done
shift $((OPTIND - 1))
if [ $# -lt 2 ]; then
	usage
fi
out=$1
bench=$2
shift 2
if [ -e "$out.trace" ]; then
	echo "$0: $out.trace exists" >&2
	exit 1
fi

# busy: whether a heavy job other than the allowed ones runs. macOS's
# pgrep leaves out its own ancestors, but one that leaves out only itself
# (procps) would find this script's shell and the subshells of its
# command substitutions when an argument holds a watched name, so the
# script ($$) and its children are never counted.
busy() {
	for pid in $(pgrep -x cm2-bench) $(pgrep qemu-system) \
	    $(pgrep -f run-jobs.rb) $(pgrep -f 'cm2-emu replay'); do
		case $allowed in
		*" $pid "*)
			continue
			;;
		esac
		if [ "$pid" -eq $$ ]; then
			continue
		fi
		parent=$(ps -o ppid= -p "$pid" | tr -d ' ')
		if [ "$parent" = "$$" ]; then
			continue
		fi
		return 0
	done
	return 1
}

while busy; do
	sleep 5
done
date -u '+%Y-%m-%dT%H:%M:%SZ' > "$out.load.txt"
sysctl -n vm.loadavg >> "$out.load.txt"
xcrun xctrace record --template 'Time Profiler' --output "$out.trace" \
    --no-prompt --target-stdout "$out.bench.txt" --launch -- \
    "$bench" "$@" > "$out.xctrace.txt" 2>&1
status=$?
echo "xctrace exit $status" >> "$out.xctrace.txt"
sysctl -n vm.loadavg >> "$out.load.txt"
if [ "$status" -ne 0 ]; then
	echo "$0: xctrace failed; see $out.xctrace.txt" >&2
	exit 1
fi
if ! xcrun xctrace export --input "$out.trace" --xpath \
    '/trace-toc/run[@number="1"]/data/table[@schema="time-profile"]' \
    > "$out.xml"; then
	echo "$0: the export failed" >&2
	exit 1
fi
exit 0
