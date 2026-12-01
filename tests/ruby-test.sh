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
# "CHECK: TEST: ok".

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
