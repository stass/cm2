#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Public headers stand alone, are strict C11, and compile as C++. Run by
# "make check" and "make check-headers" as
#
#     sh tests/check-headers.sh CC
#
# Each header of include/cm2/ is included, alone, by a one-line
# translation unit that CC compiles for syntax only, as C11 and as
# C++17, with every warning an error. The first header that fails stops
# the check.
#
# CC is the Makefile's $(CC), which may hold words after the compiler
# ("clang -arch x86_64", "ccache cc"), and is split into words as make's
# own rules split it: $cc stays unquoted below. A compiler whose path
# holds a blank must therefore be found through PATH.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 cc" >&2
	exit 1
fi
cc=$1

cd "$(dirname "$0")/.." || exit 1

for header in include/cm2/*.h; do
	unit=$(printf '#include <cm2/%s>\nint cm2_header_check;\n' \
	    "${header#include/cm2/}")
	printf '%s\n' "$unit" | $cc -x c -std=c11 -Wall -Wextra -Wpedantic \
	    -Werror -Iinclude -fsyntax-only - || exit 1
	printf '%s\n' "$unit" | $cc -x c++ -std=c++17 -Wall -Wextra \
	    -Wpedantic -Werror -Iinclude -fsyntax-only - || exit 1
done
echo "check-headers: ok"
