#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the state schema's generator, run by "make check" as
#
#     sh tests/tools/state-gen.sh BUILD_DIR
#
# from the tree's root, since state-gen finds its engine and rules there:
#
# - each schema of tests/gen/ generates its golden outputs beside it byte
#   for byte, under every awk present of BWK awk, mawk and gawk (named by
#   AWK), and again on a second run; and the goldens compile with the
#   project's warnings and platform flags (CC, CM2_WARNINGS and
#   CM2_CPPFLAGS from the Makefile, or cc, a default set and none);
# - the crafted refusals of tests/data/state-gen/refusals.cases and the
#   reader's limits fail as they must (state-gen-cases.rb);
# - a copy of the rules with a misspelled head or body predicate, given
#   with -r, fails as a warning made an error;
# - stand-in engines, given with -e, that exit 0 with bytes on standard
#   error, write rows out of order or write four blocks, fail; so do a
#   missing awk and an output directory that cannot be written, which
#   keeps no temporary file; an output root whose name holds '=' runs as
#   any other.
# Every failure must leave the output root without a file.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
gen=$(cd "$1" && pwd)/gen/state-gen
cc=${CC:-cc}
warnings=${CM2_WARNINGS:--Wall -Wextra -Wpedantic -Werror}
cppflags=${CM2_CPPFLAGS:-}
cd "$root" || exit 1

scratch=$(mktemp -d "${TMPDIR:-/tmp}/state-gen.XXXXXX") || exit 1
trap 'chmod -R u+w "$scratch"; rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL state-gen: $*"
	failures=$((failures + 1))
}

# outputs SCHEMA: the files its output line names.
outputs() {
	sed -n 's/#.*//; s/^[[:space:]]*output[[:space:]]//p' "$1"
}

# make_root DIR: an output root with the goldens' directory.
make_root() {
	mkdir -p "$1/tests/gen"
}

# check_empty DIR WHAT: DIR holds no file and no temporary directory.
check_empty() {
	checks=$((checks + 1))
	left=$(find "$1" -type f -o -type d -name '.state-gen.*')
	[ -z "$left" ] || fail "$2: left behind: $left"
}

# expect_failure WHAT TEXT OUTPUT-ROOT COMMAND...: the command exits 1,
# and its output holds TEXT.
expect_failure() {
	what=$1
	text=$2
	out=$3
	shift 3
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne 1 ]; then
		fail "$what: exit status $status, expected 1: $output"
		return
	fi
	case $output in
	*"$text"*) ;;
	*) fail "$what: the output does not hold \"$text\": $output" ;;
	esac
	check_empty "$out" "$what"
}

# --- The goldens ----------------------------------------------------------

awks=awk
for candidate in mawk gawk; do
	if command -v "$candidate" > /dev/null 2>&1; then
		awks="$awks $candidate"
	fi
done

for schema in tests/gen/*.schema; do
	name=$(basename "$schema" .schema)
	for awk in $awks; do
		out=$scratch/golden-$name-$awk
		make_root "$out"
		for run in first second; do
			checks=$((checks + 1))
			if ! output=$(AWK=$awk "$gen" -I tests -o "$out" \
			    "$schema" 2>&1); then
				fail "$schema under $awk refused: $output"
				continue 2
			fi
			for file in $(outputs "$schema"); do
				checks=$((checks + 1))
				cmp -s "$file" "$out/$file" ||
				    fail "$file: the $run run under $awk" \
				    "differs from the golden"
			done
		done
	done
done

# The goldens compile with the project's warnings, against the tree's
# headers; the private include needs its owning file, so only the test
# schema's, which tests/support/schema_box.c owns, is compiled by the
# build.
for file in tests/gen/*_gen.c; do
	checks=$((checks + 1))
	# shellcheck disable=SC2086 # the flags are separate words
	"$cc" -std=c17 $warnings $cppflags -Iinclude -Isrc -Itests \
	    -fsyntax-only "$file" || fail "$file does not compile"
done
for header in tests/gen/*_gen.h; do
	checks=$((checks + 1))
	# shellcheck disable=SC2086
	printf '#include "%s"\n' "${header#tests/}" | "$cc" -std=c17 \
	    $warnings $cppflags -Iinclude -Isrc -Itests -fsyntax-only -x c - ||
	    fail "$header does not compile alone"
done

# --- Static assertions --------------------------------------------------

# What the reader cannot decide is checked by a static assertion in the
# output. A negative constant converts to a huge unsigned bound in the
# generated checks, so the assertions compare it as unsigned and the
# output must not compile; nor may a reset or restore= number beyond a
# max= or mask= given as a constant, or a ctype= the generator does not
# know that is signed or cannot hold the field's maximum, or a declared
# struct whose member has the size of its field's kind but another type
# (a uint8_t for a bool).
negative=$scratch/negative
mkdir -p "$negative/include"
printf '%s\n' '#include <stdint.h>' '#define NEGATIVE (-1)' '#define LIMIT 3' \
    'typedef struct neg_flags { uint8_t lit; } neg_flags_t;' \
    > "$negative/include/negative.h"
for case in max length reset restore signed bool reset-max restore-max \
    reset-mask declared-type; do
	schema=$negative/$case.schema
	out=$negative/out-$case
	make_root "$out"
	{
		echo "output tests/gen/neg_types_gen.h tests/gen/neg_gen.h" \
		    "tests/gen/neg_gen.c"
		echo "include negative.h"
		echo "uses support/schema_context.h"
		echo "context schema_context_t"
		if [ "$case" = declared-type ]; then
			echo "owner neg_flags struct=declared"
			echo "reset power_up"
			echo "field lit bool role=canonical reset.power_up=0"
		fi
		echo "owner neg"
		echo "reset power_up"
		case $case in
		max)
			echo "field x u8 max=NEGATIVE role=canonical" \
			    "reset.power_up=0" ;;
		length)
			echo "field used u8 max=NEGATIVE role=canonical" \
			    "reset.power_up=0"
			echo "field words u32 count=4 length=used" \
			    "role=canonical reset.power_up=0" ;;
		reset)
			echo "field x u8 role=canonical" \
			    "reset.power_up=NEGATIVE" ;;
		restore)
			echo "field x u8 role=transient restore=NEGATIVE" \
			    "reset.power_up=0" ;;
		signed)
			echo "field x u7 ctype=int8_t role=canonical" \
			    "reset.power_up=0" ;;
		bool)
			echo "field x u8 ctype=bool role=canonical" \
			    "reset.power_up=0" ;;
		reset-max)
			echo "field x u4 max=LIMIT role=canonical" \
			    "reset.power_up=4" ;;
		restore-max)
			echo "field x u4 max=LIMIT role=transient" \
			    "restore=4 reset.power_up=0" ;;
		reset-mask)
			echo "field x u4 mask=LIMIT role=canonical" \
			    "reset.power_up=4" ;;
		declared-type)
			echo "field flags owner:neg_flags role=canonical" \
			    "reset.power_up=nested" ;;
		esac
	} > "$schema"
	checks=$((checks + 1))
	if ! output=$("$gen" -I tests -I "$negative/include" -o "$out" \
	    "$schema" 2>&1); then
		fail "the static assertion case $case: refused: $output"
		continue
	fi
	checks=$((checks + 1))
	# shellcheck disable=SC2086
	if output=$("$cc" -std=c17 $warnings $cppflags -Iinclude -Isrc \
	    -Itests -I"$negative/include" -I"$out/tests" -fsyntax-only \
	    "$out/tests/gen/neg_gen.c" 2>&1); then
		fail "the static assertion case $case: the output compiles"
		continue
	fi
	# The assertion, not some other diagnostic, must refuse it.
	printf '%s\n' "$output" | grep -qi 'static assert' ||
	    fail "the static assertion case $case: no static assertion" \
	    "fails: $output"
	# The declared member's type, not its size, is what differs.
	if [ "$case" = declared-type ]; then
		printf '%s\n' "$output" |
		    grep -q 'neg_flags: lit of type bool' ||
		    fail "the static assertion case $case: the type" \
		    "assertion does not fail: $output"
	fi
done

# --- A large schema -------------------------------------------------------

# An owner of 400 fields declares more names than the declared-name
# registry first holds, so the registry grows while the emitter still
# uses names it handed out before; the run must succeed, and under the
# sanitizers read no freed memory, and the output must compile.
large=$scratch/large
mkdir -p "$large/tests/gen"
{
	echo "output tests/gen/large_types_gen.h tests/gen/large_gen.h" \
	    "tests/gen/large_gen.c"
	echo "uses support/schema_context.h"
	echo "context schema_context_t"
	echo "owner large"
	i=0
	while [ $i -lt 400 ]; do
		echo "field f$i u8 role=canonical"
		i=$((i + 1))
	done
} > "$large/large.schema"
checks=$((checks + 1))
if output=$("$gen" -I tests -o "$large" "$large/large.schema" 2>&1); then
	checks=$((checks + 1))
	# shellcheck disable=SC2086
	"$cc" -std=c17 $warnings $cppflags -Iinclude -Isrc -Itests \
	    -I"$large/tests" -fsyntax-only "$large/tests/gen/large_gen.c" ||
	    fail "the large schema's output does not compile"
else
	fail "the large schema refused: $output"
fi

# --- A long saved length ---------------------------------------------------

# A length past INT_MAX: 2^29 four-byte words. The saved length is a
# size_t sum, so it does not overflow int; the output compiles with the
# project's warnings, and the constant is the length.
long=$scratch/long
mkdir -p "$long/include" "$long/tests/gen"
printf '%s\n' '#define BIG_COUNT 536870912' > "$long/include/long.h"
{
	echo "output tests/gen/long_types_gen.h tests/gen/long_gen.h" \
	    "tests/gen/long_gen.c"
	echo "include long.h"
	echo "uses support/schema_context.h"
	echo "context schema_context_t"
	echo "owner long_words"
	echo "field words u32 count=BIG_COUNT role=canonical"
} > "$long/long.schema"
printf '%s\n' '#include <stddef.h>' '#include "gen/long_types_gen.h"' \
    '_Static_assert(LONG_WORDS_SAVED_BYTES == (size_t)2147483648u,' \
    '    "the saved length is 2^31");' > "$long/length.c"
checks=$((checks + 1))
if output=$("$gen" -I tests -I "$long/include" -o "$long" \
    "$long/long.schema" 2>&1); then
	checks=$((checks + 1))
	# shellcheck disable=SC2086
	"$cc" -std=c17 $warnings $cppflags -Iinclude -Isrc -Itests \
	    -I"$long/include" -I"$long/tests" -fsyntax-only \
	    "$long/tests/gen/long_gen.c" ||
	    fail "the long length's output does not compile"
	checks=$((checks + 1))
	# shellcheck disable=SC2086
	"$cc" -std=c17 $warnings $cppflags -Iinclude -Isrc -Itests \
	    -I"$long/include" -I"$long/tests" -fsyntax-only "$long/length.c" ||
	    fail "the long length's constant is not 2^31"
else
	fail "the long length refused: $output"
fi

# --- A deep nesting ---------------------------------------------------------

# Forty owners, each holding two fields of the one above, nest 2^40 paths
# deep: the run must ask each owner's traits once, not once per path, so
# it ends at once. It gets a minute, then fails; its PID is the one it
# was started with.
deep=$scratch/deep
mkdir -p "$deep/tests/gen"
{
	echo "output tests/gen/deep_types_gen.h tests/gen/deep_gen.h" \
	    "tests/gen/deep_gen.c"
	echo "uses support/schema_context.h"
	echo "context schema_context_t"
	echo "owner deep0"
	echo "field x u8 role=canonical"
	i=1
	while [ $i -le 40 ]; do
		echo "owner deep$i"
		echo "field a owner:deep$((i - 1)) role=canonical"
		echo "field b owner:deep$((i - 1)) role=canonical"
		i=$((i + 1))
	done
} > "$deep/deep.schema"
checks=$((checks + 1))
"$gen" -I tests -o "$deep" "$deep/deep.schema" > "$deep/output" 2>&1 &
deep_pid=$!
waited=0
while kill -0 "$deep_pid" 2>/dev/null && [ $waited -lt 60 ]; do
	sleep 1
	waited=$((waited + 1))
done
if kill -0 "$deep_pid" 2>/dev/null; then
	kill "$deep_pid"
	wait "$deep_pid" 2>/dev/null || :
	fail "the deep nesting ran for a minute"
elif ! wait "$deep_pid"; then
	fail "the deep nesting refused: $(cat "$deep/output")"
else
	checks=$((checks + 1))
	grep -q '^#define DEEP40_SAVED_BYTES	((size_t)1099511627776)$' \
	    "$deep/tests/gen/deep_types_gen.h" ||
	    fail "the deep nesting's saved length is not 2^40"
fi

# --- The refusals ---------------------------------------------------------

checks=$((checks + 1))
mkdir "$scratch/cases"
ruby "$here/state-gen-cases.rb" "$gen" tests/data/state-gen/refusals.cases \
    "$scratch/cases" || fail "the refusals"

# --- The rules, misspelled ------------------------------------------------

sed 's/^covers(S, Line) :-/coverz(S, Line) :-/' tools/gen/state.dl \
    > "$scratch/head.dl"
sed 's/not has_restore(O, F)\./not has_restor(O, F)./' tools/gen/state.dl \
    > "$scratch/body.dl"
for copy in head body; do
	checks=$((checks + 1))
	cmp -s tools/gen/state.dl "$scratch/$copy.dl" &&
	    fail "the $copy misspelling did not apply"
	out=$scratch/rules-$copy
	make_root "$out"
	expect_failure "a misspelled $copy predicate" \
	    "error: undefined predicate" "$out" \
	    "$gen" -I tests -r "$scratch/$copy.dl" -o "$out" \
	    tests/gen/small.schema
done

# --- Stand-in engines -----------------------------------------------------

# tests/gen/small.schema's fields are on lines 20, 22, 24, 26 and 28.
printf '%s\n' 'BEGIN { print "noise" > "/dev/stderr"; printf "\n\n"; exit 0 }' \
    > "$scratch/stderr.awk"
printf '%s\n' 'BEGIN { printf "22\n20\n\n\n"; exit 0 }' > "$scratch/order.awk"
printf '%s\n' 'BEGIN { printf "\n\n\n"; exit 0 }' > "$scratch/four.awk"

out=$scratch/engine-stderr
make_root "$out"
expect_failure "an engine writing to standard error" "noise" "$out" \
    "$gen" -I tests -e "$scratch/stderr.awk" -o "$out" tests/gen/small.schema
out=$scratch/engine-order
make_root "$out"
expect_failure "an engine writing rows out of order" \
    "internal error: the rules' output for tests/gen/small.schema: rows out of order at row 2" \
    "$out" "$gen" -I tests -e "$scratch/order.awk" -o "$out" \
    tests/gen/small.schema
out=$scratch/engine-four
make_root "$out"
expect_failure "an engine writing four blocks" \
    "internal error: the rules' output for tests/gen/small.schema: more than three blocks at row 3" \
    "$out" "$gen" -I tests -e "$scratch/four.awk" -o "$out" \
    tests/gen/small.schema

# --- The environment ------------------------------------------------------

out=$scratch/missing-awk
make_root "$out"
expect_failure "a missing awk" "cannot start $scratch/no-awk" "$out" \
    env AWK="$scratch/no-awk" "$gen" -I tests -o "$out" tests/gen/small.schema

# An output directory that cannot be written: the run fails, and no
# temporary file stays beside the outputs.
out=$scratch/read-only
make_root "$out"
chmod a-w "$out/tests/gen"
if [ -w "$out/tests/gen" ]; then
	echo "state-gen: skipping the read-only directory: it stays writable"
else
	expect_failure "a read-only output directory" "state-gen:" "$out" \
	    "$gen" -I tests -o "$out" tests/gen/small.schema
fi
chmod u+w "$out/tests/gen"

# An output root whose name holds '=' is no awk assignment.
out=$scratch/a=b
make_root "$out"
checks=$((checks + 1))
if output=$("$gen" -I tests -o "$out" tests/gen/small.schema 2>&1); then
	for file in $(outputs tests/gen/small.schema); do
		checks=$((checks + 1))
		cmp -s "$file" "$out/$file" ||
		    fail "$file under a root holding '=' differs from the golden"
	done
else
	fail "a root holding '=' refused: $output"
fi

# Usage.
checks=$((checks + 1))
"$gen" > /dev/null 2>&1 && fail "no arguments accepted"
checks=$((checks + 1))
"$gen" -o "$scratch/missing" tests/gen/small.schema > /dev/null 2>&1 &&
    fail "a missing output root accepted"

if [ "$failures" -ne 0 ]; then
	echo "state-gen: $failures of $checks checks failed"
	exit 1
fi
echo "state-gen: $checks checks ok"
