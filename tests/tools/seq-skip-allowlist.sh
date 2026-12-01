#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Idle skipping's counting word refuses what a changed field table makes
# unsafe (docs/design-sequencer.md sections 5.7 and 11.2). Run by
# "make check" as
#
#     sh tests/tools/seq-skip-allowlist.sh BUILD_DIR
#
# For each edit file of tests/data/seq-skip/, it applies the edit to the
# tracked field table with table-edit.rb, generates the decoder from the
# crafted table into a scratch directory with BUILD_DIR's microword-gen,
# and builds src/seq/seq_skip_counting.c and src/seq/microword.c against
# it, with the driver tests/tools/seq-skip-allowlist.c, using the
# project's compiler, warnings and platform flags (CC, CM2_WARNINGS and
# CM2_CPPFLAGS from the Makefile, as tests/tools/microword-gen.sh takes
# them). The driver checks that a counting word is accepted with the
# field the edit file's "# field:" line names zero, and refused with it
# nonzero: a field the table gains, which the allowlist does not name,
# and allowed fields that gain a read of the Y bus or of bound_error,
# which the read sets catch.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
gen=$1/gen/microword-gen
here=$(dirname "$0")
root=$here/../..
table=$root/research/microword-fields.txt
cc=${CC:-cc}
warnings=${CM2_WARNINGS:--Wall -Wextra -Wpedantic -Werror}
cppflags=${CM2_CPPFLAGS:-}

scratch=$(mktemp -d "${TMPDIR:-/tmp}/seq-skip-allowlist.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL seq-skip-allowlist: $*"
	failures=$((failures + 1))
}

for edit in "$here"/../data/seq-skip/*.edit; do
	name=$(basename "$edit" .edit)
	out=$scratch/$name
	crafted=$out/table.txt
	checks=$((checks + 1))
	mkdir -p "$out/include/cm2" "$out/src/seq"
	if ! ruby "$here/table-edit.rb" "$table" "$edit" "$crafted"; then
		fail "$name: the edit does not apply"
		continue
	fi
	field=$(sed -n 's/^# field: //p' "$crafted.expect")
	if [ -z "$field" ]; then
		fail "$name: no '# field:' line"
		continue
	fi
	if ! output=$("$gen" -o "$out" "$crafted" 2>&1); then
		fail "$name: the crafted table is refused: $output"
		continue
	fi
	# The generated headers come first, so that every include of
	# seq/microword_gen.h and cm2/bundle_gen.h finds the crafted
	# table's.
	# shellcheck disable=SC2086 # the flags are separate words
	if ! "$cc" -std=c17 $warnings $cppflags -I"$out/include" \
	    -I"$out/src" -I"$root/include" -I"$root/src" -o "$out/driver" \
	    "$here/seq-skip-allowlist.c" "$root/src/seq/seq_skip_counting.c" \
	    "$root/src/seq/microword.c" "$out/src/seq/microword_gen.c"; then
		fail "$name: the driver does not build against the table"
		continue
	fi
	"$out/driver" "$field" || fail "$name: $field is not refused"
done

if [ "$failures" -ne 0 ]; then
	echo "seq-skip-allowlist: $failures of $checks checks failed"
	exit 1
fi
echo "seq-skip-allowlist: $checks checks ok"
