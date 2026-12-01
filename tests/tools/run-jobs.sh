#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of tests/run-jobs.rb, make check's job runner, run by "make check"
# as
#
#     sh tests/tools/run-jobs.sh BUILD_DIR
#
# BUILD_DIR is not used: the runner is a script. The checks:
# - outputs print whole and in list order, whatever order the jobs end
#   in, and a failed job is named;
# - misuse exits 2 and runs nothing: a list its producer did not finish
#   (no "end of jobs" line, as when the producer fails part way), an
#   empty list, a line after the end, a line without a command, a job
#   count or timeout of 0, a missing output directory;
# - a job line that is not UTF-8 runs like any other;
# - a job past its timeout is stopped and fails as timed out, even one
#   that ignores SIGTERM;
# - SIGTERM to the runner names the jobs still running and ends each
#   one's process group, so a job's own children end too;
# - a job that cannot start stops the jobs already running.
# Every run of the runner has a watchdog of its own, so a runner that
# hangs fails the test instead of hanging it.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
runner=$(cd "$(dirname "$0")/.." && pwd)/run-jobs.rb

scratch=$(mktemp -d "${TMPDIR:-/tmp}/run-jobs.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0
# The watchdog only stops a runner that hangs; it is long enough that a
# loaded host (sanitizer suites running beside it) never trips it.
watchdog_s=300

fail() {
	echo "FAIL run-jobs: $*"
	failures=$((failures + 1))
}

# quote TEXT: TEXT as one shell word.
quote() {
	printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

# watch PID: start a watchdog that kills PID if it runs longer than
# watchdog_s seconds, leaving the watchdog's process ID in $watchdog.
watch() {
	(
		sleep "$watchdog_s" &
		sleeper=$!
		trap 'kill "$sleeper"; exit 0' TERM
		wait "$sleeper"
		kill -KILL "$1" 2> /dev/null && touch "$scratch/fired"
	) < /dev/null > /dev/null 2>&1 &
	watchdog=$!
}

# unwatch PID: wait for PID, stop its watchdog, and fail the check if
# the watchdog had to kill it; PID's exit status.
unwatch() {
	wait "$1"
	unwatch_status=$?
	kill "$watchdog" 2> /dev/null
	wait "$watchdog" 2> /dev/null
	if [ -e "$scratch/fired" ]; then
		rm -f "$scratch/fired"
		fail "the runner was still running after $watchdog_s s"
	fi
	return "$unwatch_status"
}

# run_runner OUTPUT ARGUMENT...: run the runner with ARGUMENTs on the job
# list in $scratch/list, under a watchdog, its output to OUTPUT; its exit
# status. The redirections are the background command's own, since an
# asynchronous command's standard input is otherwise /dev/null.
run_runner() {
	run_output=$1
	shift
	ruby "$runner" "$@" < "$scratch/list" > "$run_output" 2>&1 &
	run_pid=$!
	watch "$run_pid"
	unwatch "$run_pid"
}

# run JOBS TIMEOUT: run the job list in $scratch/list with a fresh output
# directory; the output in $output, the exit status in $status.
run() {
	rm -rf "$scratch/out"
	mkdir "$scratch/out"
	run_runner "$scratch/run.out" "$1" "$2" "$scratch/out"
	status=$?
	output=$(cat "$scratch/run.out")
}

# list LINE...: write the job list, each LINE a job line ("NAME\tCOMMAND",
# the tab given as \t) and then the end line.
list() {
	for line in "$@"; do
		printf '%b\n' "$line"
	done > "$scratch/list"
	echo "end of jobs" >> "$scratch/list"
}

# expect_run STATUS TEXT JOBS TIMEOUT: the run exits with STATUS and its
# output is exactly TEXT.
expect_run() {
	checks=$((checks + 1))
	run "$3" "$4"
	if [ "$status" -ne "$1" ] || [ "$output" != "$2" ]; then
		fail "$(cat "$scratch/list"): exit status $status, expected $1;" \
		    "output: $output"
	fi
}

# expect_misuse TEXT [JOBS [TIMEOUT]]: the run exits 2, says TEXT and
# runs no job (no job of these tests may touch $scratch/ran).
expect_misuse() {
	checks=$((checks + 1))
	run "${2:-4}" "${3:-60}"
	if [ "$status" -ne 2 ]; then
		fail "misuse: exit status $status, expected 2: $output"
	fi
	case $output in
	*"$1"*) ;;
	*) fail "misuse: no \"$1\" in: $output" ;;
	esac
	if [ -e "$scratch/ran" ]; then
		fail "misuse: a job ran: $output"
		rm -f "$scratch/ran"
	fi
}

# wait_for FILE: wait up to 30 s for FILE to hold something.
wait_for() {
	waited=0
	while [ ! -s "$1" ] && [ $waited -lt 30 ]; do
		sleep 1
		waited=$((waited + 1))
	done
	[ -s "$1" ]
}

# expect_gone PID WHAT: PID ends within 10 s.
expect_gone() {
	checks=$((checks + 1))
	waited=0
	while kill -0 "$1" 2> /dev/null && [ $waited -lt 10 ]; do
		sleep 1
		waited=$((waited + 1))
	done
	if kill -0 "$1" 2> /dev/null; then
		fail "$2 ($1) outlived the runner"
		kill -KILL "$1"
	fi
}

ran=$(quote "$scratch/ran")

list 'slow\tsleep 1; echo first' 'fast\techo second'
expect_run 0 "first
second" 4 60
list 'bad\techo out; exit 3'
expect_run 1 "out
run-jobs: bad FAILED (exit status 3)
run-jobs: 1 of 1 jobs FAILED: bad" 1 60

# A producer that fails after a valid prefix: the runner sees no end.
(
	printf 'first\ttouch %s\n' "$ran"
	exit 3
) > "$scratch/list"
expect_misuse "does not end with end of jobs"
list
expect_misuse "no jobs"
list "first\\ttouch $ran"
printf 'late\ttouch %s\n' "$ran" >> "$scratch/list"
expect_misuse "a line after end of jobs"
list 'name only'
expect_misuse "no command"
list "first\\ttouch $ran"
expect_misuse "usage:" 0
expect_misuse "usage:" 1 0
checks=$((checks + 1))
run_runner "$scratch/run.out" 1 60 "$scratch/missing"
status=$?
[ "$status" -eq 2 ] && grep -q "no directory" "$scratch/run.out" ||
    fail "a missing output directory: exit status $status:" \
    "$(cat "$scratch/run.out")"

list 'caf\0351\techo caf'
expect_run 0 "caf" 1 60

list 'sleeper\tsleep 300'
expect_run 1 "run-jobs: sleeper FAILED (timed out after 1 s)
run-jobs: 1 of 1 jobs FAILED: sleeper" 1 1
# The job's shell may report its sleep killed by the group's SIGKILL
# before the signal reaches the shell itself; that report is not the
# runner's output, so the job discards it.
list "deaf\\texec 2> /dev/null; trap '' TERM; while :; do sleep 1; done"
expect_run 1 "run-jobs: deaf FAILED (timed out after 1 s)
run-jobs: 1 of 1 jobs FAILED: deaf" 1 1

# A job whose child would outlive the job's own shell: the runner, sent
# SIGTERM, must end the child too. The job records the child's process
# ID; the test waits for it, then signals the runner.
child=$(quote "$scratch/child")
list "held\\tsleep 300 & echo \$! > $child; wait"
rm -rf "$scratch/out"
mkdir "$scratch/out"
ruby "$runner" 1 60 "$scratch/out" < "$scratch/list" > "$scratch/held.out" \
    2>&1 &
held_runner=$!
watch "$held_runner"
checks=$((checks + 1))
if wait_for "$scratch/child"; then
	kill -TERM "$held_runner"
	unwatch "$held_runner"
	expect_gone "$(cat "$scratch/child")" "the held job's child"
	checks=$((checks + 1))
	grep -q "interrupted; stopped: held" "$scratch/held.out" ||
	    fail "the interrupted runner did not name the held job:" \
	    "$(cat "$scratch/held.out")"
else
	fail "the held job never started"
	unwatch "$held_runner"
fi

# A job that cannot start (its output file is a directory) stops the one
# already running and ends the runner.
first=$(quote "$scratch/first")
rm -f "$scratch/first"
list "first\\tsleep 300 & echo \$! > $first; wait" 'second\techo second'
rm -rf "$scratch/out"
mkdir "$scratch/out" "$scratch/out/0001.out"
run_runner "$scratch/run.out" 2 60 "$scratch/out"
status=$?
checks=$((checks + 1))
[ "$status" -ne 0 ] && grep -q "stopped: first" "$scratch/run.out" ||
    fail "a job that cannot start: exit status $status:" \
    "$(cat "$scratch/run.out")"
if [ -s "$scratch/first" ]; then
	expect_gone "$(cat "$scratch/first")" "the first job's child"
fi

if [ "$failures" -ne 0 ]; then
	echo "run-jobs: $failures of $checks checks failed"
	exit 1
fi
echo "run-jobs: $checks checks ok"
