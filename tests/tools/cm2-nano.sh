#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the cm2-nano tool and the pinned array tests, run by
# "make check" as
#
#     sh tests/tools/cm2-nano.sh BUILD_DIR
#
# Every program in tests/array/ runs with the default fast paths, with
# -F (none) and with -d (differential); then the tool's own behavior is
# checked on programs the test writes itself: diagnostics and their
# "path:N:" form, exit status, the flags and their exclusions, the shard
# check, idle skipping as a fast path, traces that replay, of a passing,
# a stopping and an idle-skipping run, and traces not written whole,
# which never appear under their name and leave no staging behind.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-nano
tool_dir=$(cd "$1/bin" && pwd) || exit 1
programs=$(dirname "$0")/../array

scratch=$(mktemp -d "${TMPDIR:-/tmp}/cm2-nano.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL cm2-nano: $*"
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

# no_staging WHEN: the scratch directory holds no trace staging directory.
no_staging() {
	checks=$((checks + 1))
	for entry in "$scratch"/.cm2-nano-*; do
		[ -e "$entry" ] && fail "$1: staging left behind: $entry"
	done
}

# expect_absent TEXT COMMAND...: COMMAND must exit with status 0 and not
# print TEXT.
expect_absent() {
	absent_text=$1
	shift
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "$*: exit status $status, expected 0: $output"
		return
	fi
	case $output in
	*"$absent_text"*) fail "$*: output has \"$absent_text\": $output" ;;
	esac
}

# --- The pinned tests ---------------------------------------------------

for program in "$programs"/*.cm2t; do
	if ! grep -q '^cite ' "$program"; then
		checks=$((checks + 1))
		fail "$program has no cite line"
	fi
	expect 0 ": ok," "$tool" "$program"
	expect 0 ": ok," "$tool" -F "$program"
	expect 0 ": ok," "$tool" -d "$program"
done

# --- The tool -----------------------------------------------------------

cat > "$scratch/pass.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
init memory chip=1 row=2 data=0x1234
loada addr=2
expect plane a chip=1 value=0x1234
EOF
cat > "$scratch/fail.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
loada addr=2
expect plane a chip=1 value=0x1234
EOF
cat > "$scratch/bad.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
loada flagr=nonsense
EOF
cat > "$scratch/stops.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
loada flagr=flag4
EOF
cat > "$scratch/expected-stop.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
init memory chip=0 row=1 data=0x00ff
loada addr=1
loada flagr=flag4
expect stop reserved-flag
expect plane a chip=0 value=0x00ff
EOF
cat > "$scratch/idle.cm2t" <<'EOF'
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
repeat 100 nop
EOF

expect 1 "usage:" "$tool"
expect 1 "usage:" "$tool" -j 0 "$scratch/pass.cm2t"
expect 1 "usage:" "$tool" -j 65 "$scratch/pass.cm2t"
expect 1 "unknown fast path" "$tool" -n nonsense "$scratch/pass.cm2t"
expect 1 "usage:" "$tool" -v -T "$scratch/t" "$scratch/pass.cm2t"
expect 1 "usage:" "$tool" -T "$scratch/t" "$scratch/pass.cm2t" \
    "$scratch/pass.cm2t"
expect 1 "usage:" "$tool" -F -d "$scratch/pass.cm2t"
expect 0 "/pass.cm2t: ok, 1 expectations, 0 failed, 1 bundles" \
    "$tool" "$scratch/pass.cm2t"
expect 0 "/pass.cm2t: ok," "$tool" -d "$scratch/pass.cm2t"
expect 1 "/fail.cm2t:4: expect plane a chip=1: expected 0x1234, observed 0x0" \
    "$tool" "$scratch/fail.cm2t"
expect 1 "/fail.cm2t: FAILED" "$tool" "$scratch/fail.cm2t"
expect 1 "fast paths default less sha256-hw,array-idle-skip]" \
    "$tool" -n sha256-hw -n array-idle-skip "$scratch/fail.cm2t"
expect 1 "fast paths none]" "$tool" -F "$scratch/fail.cm2t"
expect 1 "/bad.cm2t:3: " "$tool" "$scratch/bad.cm2t"
expect 1 "/stops.cm2t:3: unexpected stop reserved-flag" \
    "$tool" "$scratch/stops.cm2t"
expect 1 "/missing.cm2t: cannot open" "$tool" "$scratch/missing.cm2t"
expect 1 "not a regular file" "$tool" "$scratch"
expect 1 "strict-inference" "$tool" -I "$scratch/pass.cm2t"
# A failure does not stop the programs after it.
expect 1 "/pass.cm2t: ok" "$tool" "$scratch/fail.cm2t" "$scratch/pass.cm2t"
# A path with a byte that could break "path:N:", a colon among them, is
# printed quoted.
cp "$scratch/fail.cm2t" "$scratch/it's.cm2t"
expect 1 "it\\'s.cm2t':4: expect plane a" "$tool" "$scratch/it's.cm2t"
cp "$scratch/fail.cm2t" "$scratch/a:4:b.cm2t"
expect 1 "a:4:b.cm2t':4: expect plane a" "$tool" "$scratch/a:4:b.cm2t"

# The shard count is checked against the machine, when the run starts.
expect 0 "/pass.cm2t: ok," "$tool" -j 1 "$scratch/pass.cm2t"
expect 1 "/pass.cm2t: shards" "$tool" -j 2 "$scratch/pass.cm2t"

# Idle skipping is a fast path: -F and -n turn it off.
expect 0 "repeat " "$tool" -v "$scratch/idle.cm2t"
expect_absent "repeat " "$tool" -v -F "$scratch/idle.cm2t"
expect_absent "repeat " "$tool" -v -n array-idle-skip "$scratch/idle.cm2t"
expect 0 "/idle.cm2t: ok, 0 expectations, 0 failed, 100 bundles" \
    "$tool" "$scratch/idle.cm2t"

# A trace replays, and an existing file is never overwritten.
expect 0 ": ok," "$tool" -T "$scratch/trace.cm2t" "$scratch/pass.cm2t"
no_staging "a written trace"
expect 0 "/trace.cm2t: ok, 0 expectations" "$tool" "$scratch/trace.cm2t"
before=$(cksum < "$scratch/trace.cm2t")
expect 1 "File exists" "$tool" -T "$scratch/trace.cm2t" \
    "$scratch/pass.cm2t"
no_staging "an existing target"
checks=$((checks + 1))
[ "$(cksum < "$scratch/trace.cm2t")" = "$before" ] ||
    fail "an existing trace file was changed"
checks=$((checks + 1))
grep -q '^loada addr=0x2' "$scratch/trace.cm2t" ||
    fail "the trace lacks the LOADA: $(cat "$scratch/trace.cm2t")"
# A program that does not parse creates no trace file.
expect 1 "/bad.cm2t:3: " "$tool" -T "$scratch/bad-trace.cm2t" \
    "$scratch/bad.cm2t"
checks=$((checks + 1))
[ ! -e "$scratch/bad-trace.cm2t" ] ||
    fail "a program that did not parse created its trace file"
# The trace of a stopping run replays, stop included.
expect 0 "/expected-stop.cm2t: ok, 2 expectations" \
    "$tool" -T "$scratch/stop-trace.cm2t" "$scratch/expected-stop.cm2t"
expect 0 "/stop-trace.cm2t: ok, 1 expectations" \
    "$tool" "$scratch/stop-trace.cm2t"
checks=$((checks + 1))
grep -q '^expect stop reserved-flag' "$scratch/stop-trace.cm2t" ||
    fail "the trace lacks the stop: $(cat "$scratch/stop-trace.cm2t")"
# A trace that is not written whole is removed: after a run that cannot
# start, after a cut at the size limit, and after a write error, here the
# file-size limit with SIGXFSZ ignored.
expect 1 "/pass.cm2t: shards" "$tool" -j 2 -T "$scratch/no-run.cm2t" \
    "$scratch/pass.cm2t"
checks=$((checks + 1))
[ ! -e "$scratch/no-run.cm2t" ] ||
    fail "a run that could not start left its trace file"
no_staging "a run that could not start"
{
	echo "cm2-array-test 1"
	echo "machine processors 32 memory-bits 64 chip beta"
	echo "repeat 65536 loada addr=1"
} > "$scratch/long.cm2t"
expect 1 "was cut" "$tool" -T "$scratch/cut.cm2t" "$scratch/long.cm2t"
checks=$((checks + 1))
[ ! -e "$scratch/cut.cm2t" ] || fail "a cut trace was left behind"
no_staging "a cut trace"
expect 1 "/cut.cm2t: the trace was not written whole and was not kept" \
    "$tool" -T "$scratch/cut.cm2t" "$scratch/long.cm2t"
expect 1 "/long.cm2t: trace not written," \
    "$tool" -T "$scratch/cut.cm2t" "$scratch/long.cm2t"
# A trace named relative to the working directory is staged there.
expect 1 "cut.cm2t: the trace was not written whole and was not kept" \
    sh -c 'cd "$1" && exec "$0" -T cut.cm2t long.cm2t' \
    "$tool_dir/cm2-nano" "$scratch"
checks=$((checks + 1))
[ ! -e "$scratch/cut.cm2t" ] || fail "a relative cut trace was left behind"
no_staging "a relative cut trace"
expect 0 "pass.cm2t: ok" sh -c 'cd "$1" && exec "$0" -T relative.cm2t \
    pass.cm2t' "$tool_dir/cm2-nano" "$scratch"
checks=$((checks + 1))
[ -f "$scratch/relative.cm2t" ] || fail "a relative trace was not written"
no_staging "a relative trace"
{
	echo "cm2-array-test 1"
	echo "machine processors 32 memory-bits 64 chip beta"
	echo "repeat 100 loada addr=1"
} > "$scratch/medium.cm2t"
expect 1 "cannot write the trace" sh -c 'trap "" XFSZ; ulimit -f 1;
    exec "$0" -T "$1" "$2"' "$tool" "$scratch/unwritten.cm2t" \
    "$scratch/medium.cm2t"
checks=$((checks + 1))
[ ! -e "$scratch/unwritten.cm2t" ] ||
    fail "a trace with a write error was left behind"
no_staging "a trace with a write error"
# The staging directory must be a private directory: one that a umask
# leaves without write permission for its owner is refused by name, and
# removed.
expect 1 "is not a private directory" sh -c 'umask 0277;
    exec "$0" -T "$1" "$2"' "$tool" "$scratch/umask-trace.cm2t" \
    "$scratch/medium.cm2t"
checks=$((checks + 1))
[ ! -e "$scratch/umask-trace.cm2t" ] ||
    fail "a trace staged in a non-private directory was published"
no_staging "a non-private staging directory"
# The trace takes its name only once it is whole: while a run is held,
# here by a full pipe on standard output that a thousand failed
# expectations fill, the name does not exist; once the run ends it holds
# the whole trace. So nothing can take the name's place before the trace
# is published, and nothing under the name is ever removed. The run
# reports its first failure only after it has staged the trace, and its
# reports fill the pipe long before it ends, so once the first report
# line has been read the staging directory exists and the run is held.
# The staging directory is private, permissions 0700 (with the
# set-group-ID bit a Linux directory may inherit), and its name is 16
# random hex digits, so it cannot be guessed in advance. A watchdog
# ends the run should it hang.
{
	echo "cm2-array-test 1"
	echo "machine processors 32 memory-bits 64 chip beta"
	i=0
	while [ $i -lt 3000 ]; do
		echo "expect counter cycle=5"
		i=$((i + 1))
	done
} > "$scratch/many.cm2t"
mkfifo "$scratch/held"
"$tool" -T "$scratch/held-trace.cm2t" "$scratch/many.cm2t" \
    > "$scratch/held" 2>&1 &
held=$!
(
	sleep 300 &
	sleeper=$!
	trap 'kill "$sleeper"; exit 0' TERM
	wait "$sleeper"
	kill "$held"
) < /dev/null > /dev/null 2>&1 &
watchdog=$!
exec 3< "$scratch/held"
IFS= read -r first <&3
checks=$((checks + 1))
[ -n "$first" ] || fail "the held run reported nothing"
staging=
for entry in "$scratch"/.cm2-nano-*; do
	[ -d "$entry" ] && staging=$entry
done
checks=$((checks + 1))
if [ -z "$staging" ]; then
	fail "a held run has no staging directory"
else
	case $(ls -ld "$staging") in
	drwx------* | drwx--[sS]---*) ;;
	*) fail "the staging directory is not private: $(ls -ld "$staging")" ;;
	esac
	hex='[0-9a-f]'
	hex4=$hex$hex$hex$hex
	case ${staging##*/} in
	.cm2-nano-$hex4$hex4$hex4$hex4) ;;
	*) fail "the staging name is not 16 random hex digits: $staging" ;;
	esac
fi
checks=$((checks + 1))
[ ! -e "$scratch/held-trace.cm2t" ] ||
    fail "the trace took its name before it was whole"
cat <&3 > /dev/null
exec 3<&-
wait "$held"
held_status=$?
kill "$watchdog" 2>/dev/null
wait "$watchdog"
checks=$((checks + 1))
[ "$held_status" -eq 1 ] ||
    fail "the held run exited with $held_status, not 1 for its failures"
checks=$((checks + 1))
grep -q "^machine processors 32 " "$scratch/held-trace.cm2t" 2>/dev/null ||
    fail "the held run did not publish its trace"
no_staging "a held run"
# The trace of an idle-skipping run replays.
expect 0 "/idle.cm2t: ok," "$tool" -T "$scratch/idle-trace.cm2t" \
    "$scratch/idle.cm2t"
expect 0 "/idle-trace.cm2t: ok, 0 expectations, 0 failed, 100 bundles" \
    "$tool" "$scratch/idle-trace.cm2t"
expect 0 ": section=0 global=0x0 read=0x0 error=0x0" \
    "$tool" -v "$scratch/pass.cm2t"

if [ "$failures" -ne 0 ]; then
	echo "cm2-nano: $failures of $checks checks FAILED"
	exit 1
fi
echo "cm2-nano: $checks checks ok"
