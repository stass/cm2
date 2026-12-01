#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# The differential test of the two readers of the field table, run by
# "make check" as
#
#     sh tests/tools/microword-diff.sh BUILD_DIR
#
# cm2-dis (the generated C decoder) and research/ucdecode.rb show (the
# research reader) list every address of both layouts of an image, and
# the two listings must be identical byte for byte: the field lines and
# the fault comments (docs/design-microword.md section 11.4). The first
# part uses synthetic images of random words from synthetic-cs.rb and
# checks that the research reader's listing holds every kind of fault
# clause, so the comparison of faults is never vacuous. The second part
# compares the recovered images, and runs only when CM2_RUNTIME_DIR names
# the cm-runtime-6104 directory of the cmss611 archive or
# CM2_CMSS61_F6104_DIR the macrocode/cm2/paris/f6104 directory of CMSS 6.1
# tape 2, each image under its own variable; a variable that names a
# directory without its image fails. The listings are written to a private
# scratch directory, removed on exit, and only counts and verdicts are
# printed.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
dis=$1/bin/cm2-dis
here=$(dirname "$0")
table=$here/../../research/microword-fields.txt
ucdecode=$here/../../research/ucdecode.rb
synthetic=$here/synthetic-cs.rb

scratch=$(mktemp -d "${TMPDIR:-/tmp}/microword-diff.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL microword-diff: $*"
	failures=$((failures + 1))
}

# compare LABEL IMAGE LAYOUT: both readers list every address of the
# layout; the listings must match. An unknown image is listed with a
# warning on standard error, which dis.err keeps. Leaves the research
# listing in $scratch/research.txt.
compare() {
	label=$1
	image=$2
	layout=$3
	checks=$((checks + 1))
	if ! "$dis" -L "$layout" "$image" \
	    > "$scratch/dis.txt" 2> "$scratch/dis.err"; then
		fail "$label $layout: cm2-dis failed: $(cat "$scratch/dis.err")"
		return
	fi
	if ! ruby "$ucdecode" show "$table" "$image" "$layout" 0-65535 \
	    > "$scratch/research.txt" 2> "$scratch/research.err"; then
		fail "$label $layout: ucdecode.rb failed:" \
		    "$(cat "$scratch/research.err")"
		return
	fi
	if ! cmp -s "$scratch/dis.txt" "$scratch/research.txt"; then
		first=$(cmp "$scratch/dis.txt" "$scratch/research.txt" | \
		    sed 's/.*line //')
		fail "$label $layout: the listings differ from line $first"
		return
	fi
	faulted=$(grep -c '^;' "$scratch/research.txt")
	echo "microword-diff: $label $layout layout: 65536 addresses," \
	    "$faulted fault comments, identical"
}

# expect_clause TEXT: the research listing holds a fault clause with TEXT.
expect_clause() {
	checks=$((checks + 1))
	grep -q "^;.*$1" "$scratch/research.txt" ||
	    fail "no fault comment with \"$1\" in the synthetic listing"
}

# --- Synthetic images ---------------------------------------------------

for seed in 1 2; do
	image=$scratch/synthetic-$seed.cs
	if ! ruby "$synthetic" "$seed" 70000 "$image"; then
		fail "synthetic-cs.rb $seed failed"
		continue
	fi
	for layout in primary alternate; do
		compare "synthetic image $seed" "$image" "$layout"
	done
	expect_clause "which no code defines"
	expect_clause "bit [0-9]* is set, which .* reserves"
	expect_clause "bits [0-9]*-[0-9]* hold [0-9a-fx]*, which .* reserves"
	expect_clause " requires .*, not "
	expect_clause "even parity"
	checks=$((checks + 1))
	grep -q ' unmapped$' "$scratch/research.txt" ||
	    fail "no unmapped address in synthetic image $seed"
done

# --- The recovered images -----------------------------------------------

recovered() {
	label=$1
	variable=$2
	directory=$3
	file=$4
	if [ -z "$directory" ]; then
		echo "microword-diff: $label checks skipped:" \
		    "$variable is not set"
		return
	fi
	# A variable naming a directory without the image is an error, as
	# in the C tests, not a reason to skip.
	checks=$((checks + 1))
	if [ ! -f "$directory/$file" ]; then
		fail "$variable holds no $file"
		return
	fi
	for layout in primary alternate; do
		compare "$label" "$directory/$file" "$layout"
	done
}

recovered "CMOST 6.1.1" CM2_RUNTIME_DIR "${CM2_RUNTIME_DIR:-}" \
    microcode-cm2/paris-ucode.cs
recovered "CMSS 6.1 tape 2" CM2_CMSS61_F6104_DIR \
    "${CM2_CMSS61_F6104_DIR:-}" paris-ucode.cs

if [ "$failures" -ne 0 ]; then
	echo "microword-diff: $failures of $checks checks failed"
	exit 1
fi
echo "microword-diff: $checks checks ok"
