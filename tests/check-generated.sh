#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# The committed generated files are what the generators write today. Run
# by "make check" and "make check-generated" as
#
#     sh tests/check-generated.sh OUT MICROWORD_GEN FIELD_TABLE GENERATED \
#         STATE_GEN STATE_GEN_FLAGS STATE_SCHEMAS
#
# GENERATED, STATE_GEN_FLAGS and STATE_SCHEMAS are each one argument
# holding a blank-separated list, as the Makefile's variables of those
# names do. The check empties OUT and generates into it: the microword
# files from FIELD_TABLE, and each schema's files, the ones its output
# line names. It names every generated file that differs from the tree's
# copy, and every private include whose includers in src, tests and
# tools are not exactly the owning file its schema names (the output
# ending in .inc is the private include). It fails if either is found, or if a
# generator fails.

set -u

if [ $# -ne 7 ]; then
	echo "usage: sh $0 out microword-gen field-table generated" \
	    "state-gen state-gen-flags state-schemas" >&2
	exit 1
fi
out=$1
microword_gen=$2
field_table=$3
generated=$4
state_gen=$5
state_gen_flags=$6
state_schemas=$7

cd "$(dirname "$0")/.." || exit 1

rm -rf "$out"
mkdir -p "$out/include/cm2" "$out/src/seq" || exit 1
"$microword_gen" -o "$out" "$field_table" || exit 1

stale=0
misowned=0
for file in $generated; do
	cmp -s "$file" "$out/$file" || {
		echo "check-generated: $file differs from the field table"
		stale=1
	}
done

for schema in $state_schemas; do
	outputs=$(sed -n 's/#.*//; s/^[[:space:]]*output[[:space:]]//p' \
	    "$schema")
	for file in $outputs; do
		mkdir -p "$out/$(dirname "$file")" || exit 1
	done
	# shellcheck disable=SC2086
	"$state_gen" $state_gen_flags -o "$out" "$schema" || exit 1
	for file in $outputs; do
		cmp -s "$file" "$out/$file" || {
			echo "check-generated: $file differs from its schema"
			stale=1
		}
	done

	owning=$(sed -n 's/#.*//; s/^[[:space:]]*owning[[:space:]]*//p' \
	    "$schema" | tr -d '[:space:]')
	[ -z "$owning" ] && continue
	include=
	for file in $outputs; do
		case $file in
		*.inc) include=$(basename "$file") ;;
		esac
	done
	pattern=$(printf '%s' "$include" | sed 's/\./\\./g')
	includers=$(grep -rlE \
	    "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"([^\"]*/)?$pattern\"" \
	    src tests tools | sort | tr '\n' ' ' | sed 's/ $//')
	if [ "$includers" != "$owning" ]; then
		echo "check-generated: $include is included by" \
		    "${includers:-no file}, not by $owning alone"
		misowned=1
	fi
done

if [ $stale -ne 0 ]; then
	echo "check-generated: FAILED: run make generate" >&2
	exit 1
fi
if [ $misowned -ne 0 ]; then
	echo "check-generated: FAILED: a private include has an" \
	    "includer other than its owning file" >&2
	exit 1
fi
echo "check-generated: ok"
