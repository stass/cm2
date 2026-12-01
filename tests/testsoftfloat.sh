#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# TestFloat's check of one SoftFloat function, run by "make check" as
#
#     sh tests/testsoftfloat.sh TESTSOFTFLOAT [OPTION...] FUNCTION
#
# TESTSOFTFLOAT checks FUNCTION against TestFloat's own slow reference
# implementation at level 1, stopping at the first rounding mode with an
# error, with the OPTIONs added (-rnear_even for the three-operand
# functions). Its progress report is kept out of make check's output: a
# run that finds no error prints nothing, and a failing one prints the
# report without its "no errors found" lines and exits 1.

if [ $# -lt 2 ]; then
	echo "usage: sh $0 testsoftfloat [option...] function" >&2
	exit 1
fi
program=$1
shift

if ! output=$("$program" -level 1 -errorstop "$@" 2>&1); then
	printf '%s\n' "$output" | grep -v 'no errors found'
	exit 1
fi
