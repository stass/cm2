#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# One Ruby test file of a make check target, run by the target itself
# (check-research, check-frontend-tools, check-panel, check-separation,
# check-frontend-fw) and, but for check-frontend-fw's, by "make check" as
#
#     sh tests/ruby-test.sh CHECK TEST
#
# The test's own output is shown only when it fails, followed by
# "CHECK: TEST failed" and exit status 1; a test that passes prints
# "CHECK: TEST: ok", then each line of its output that starts with
# "skip:", indented, so that a test that skipped itself is not mistaken
# for one that ran.

if [ $# -ne 2 ]; then
	echo "usage: sh $0 check test" >&2
	exit 1
fi
check=$1
test=$2

if ! output=$(ruby "$test" 2>&1); then
	printf '%s\n' "$output"
	echo "$check: $test failed"
	exit 1
fi
echo "$check: $test: ok"
printf '%s\n' "$output" | sed -n 's/^\(skip:.*\)$/    \1/p'
