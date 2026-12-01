#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Check that the two builds of FreeBSD's sha256c.c contain the transforms
# they claim, run by "make check" as
#
#     sh tests/check-sha256-builds.sh BUILD_DIR yes|no
#
# where the second operand says whether the build has the hardware copy
# (the Makefile's SHA2_HARDWARE).
#
# The unit tests compare digests and entry points, which cannot tell
# whether the hardware copy's block transform really is the instruction
# one: if the glue that neutralizes FreeBSD's ifunc broke (see
# third_party/freebsd-sha2-cm2/sha256_variants.h), the hardware copy would
# quietly fall back to the portable C transform and give the same
# digests. The compiler drops whichever transform the resolver cannot
# return, so the symbols of the object say which one it uses:
#
# - the hardware copy calls cm2_freebsd_sha256_transform_arm64 (an
#   undefined symbol there) and has no SHA256_Transform_c;
# - the portable copy does not call the instruction transform.
#
# Builds for targets without the hardware copy check the portable copy
# only. Symbol names are matched whole (with Mach-O's leading underscore
# optional), so the resolver SHA256_Transform_cm2_resolve, which survives
# at -O0, is not mistaken for SHA256_Transform_c. A missing object fails
# the check.

set -u

if [ $# -ne 2 ] || { [ "$2" != yes ] && [ "$2" != no ]; }; then
	echo "usage: sh $0 build-dir yes|no" >&2
	exit 1
fi
objects=$1/freebsd-sha2
has_hardware=$2
NM=${NM:-nm}
failures=0

fail() {
	echo "FAIL check-sha256-builds: $*"
	failures=$((failures + 1))
}

# symbols OBJECT: the object's symbol table, one "TYPE NAME" per line.
# Fails if the object is missing or nm fails on it.
symbols() {
	if [ ! -f "$1" ]; then
		echo "check-sha256-builds: $1: no such object" >&2
		return 1
	fi
	table=$("$NM" "$1") || return 1
	printf '%s\n' "$table" | awk '{ print $(NF - 1), $NF }'
}

# has_symbol TABLE NAME: whether TABLE lists NAME, whole, of any type.
has_symbol() {
	printf '%s\n' "$1" | grep -Eq " _?$2\$"
}

portable=$(symbols "$objects/sha256c_portable.o") || exit 1
if has_symbol "$portable" cm2_freebsd_sha256_transform_arm64; then
	fail "the portable copy calls the instruction transform"
fi

if [ "$has_hardware" = yes ]; then
	hardware=$(symbols "$objects/sha256c_arm64_build.o") || exit 1
	if ! printf '%s\n' "$hardware" |
	    grep -Eq '^U _?cm2_freebsd_sha256_transform_arm64$'; then
		fail "the hardware copy does not call the instruction transform"
	fi
	if has_symbol "$hardware" SHA256_Transform_c; then
		fail "the hardware copy contains the portable transform"
	fi
fi

if [ "$failures" -ne 0 ]; then
	exit 1
fi
echo "check-sha256-builds: ok"
