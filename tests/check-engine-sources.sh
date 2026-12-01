#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Fail if an array engine source names a bundle type. The engines and the
# step functions take decoded cycles only, so the INSTR and bundle layout
# is written down in one table and nowhere else; an engine that read raw
# bundle fields would keep a second copy of it.
#
# The engine sources are the files the array's file layout names
# ref_engine.c, packed_*.c, shard.c and fused.c. The reference engine
# always exists, so its absence fails the check, which would otherwise
# pass on a tree it no longer looks at; the others are skipped while
# absent.
#
# The part sources are every other src/array/*.c, and every src/net/*.c,
# that names cm2_array_part_ops_t, however its declarations are laid out, apart from
# array.c and decode.c, which only call the hooks. The matrix board's
# board.c is one, so finding none fails the check, which would otherwise
# pass on a tree it no longer looks at. A part's decode hook takes
# const cm2_cycle_fields_t * by its signature (design-array.md 7.2), so
# a part's source may name that type. It names neither the bundle nor a
# section record, which carry chip select and the inference masks.

set -u

cd "$(dirname "$0")/.." || exit 1

ENGINE_TYPES='cm2_bundle_t|cm2_section_record_t|cm2_cycle_fields_t'
PART_TYPES='cm2_bundle_t|cm2_section_record_t'

failed=0
if [ ! -f src/array/ref_engine.c ]; then
	echo "check-engine-sources: src/array/ref_engine.c is missing"
	failed=1
fi

# check FILE TYPES: fail if FILE exists and names one of TYPES.
check() {
	[ -f "$1" ] || return 0
	if grep -n -E "$2" "$1"; then
		echo "check-engine-sources: $1 names a bundle type"
		failed=1
	fi
}

for file in src/array/ref_engine.c src/array/packed_*.c src/array/shard.c \
    src/array/fused.c; do
	check "$file" "$ENGINE_TYPES"
done
parts=0
for file in src/array/*.c src/net/*.c; do
	case $file in
	src/array/array.c|src/array/decode.c) continue ;;
	esac
	if grep -q -w cm2_array_part_ops_t "$file"; then
		parts=$((parts + 1))
		check "$file" "$PART_TYPES"
	fi
done
if [ "$parts" -eq 0 ]; then
	echo "check-engine-sources: no part source names cm2_array_part_ops_t"
	failed=1
fi
if [ "$failed" -ne 0 ]; then
	exit 1
fi
echo "check-engine-sources: ok"
