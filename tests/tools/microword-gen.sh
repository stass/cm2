#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the microword generator, run by "make check" as
#
#     sh tests/tools/microword-gen.sh BUILD_DIR
#
# The generator runs on research/microword-fields.txt into a scratch
# directory; the five files it writes must compile with the project's
# warnings and platform preprocessor flags (CC, CM2_WARNINGS and
# CM2_CPPFLAGS from the Makefile, or cc, a default set and none when run
# by hand; on glibc, set CM2_CPPFLAGS=-D_DEFAULT_SOURCE, without which
# strict C17 hides bzero()) and must not depend on the path of the table.
# Then it runs on each crafted table: an edit file of
# tests/data/microword-gen/ applied to the tracked table by table-edit.rb,
# whose OUTPUT.expect file holds the edit file's comment lines with their
# placeholders resolved; the expectations below are read from it.
# Each must be refused with exit status 1 and the diagnostic its
# "# expect:" line gives, and leave no file behind
# (docs/design-microword.md section 11.3); or, when it has a "# accept"
# line, be accepted, generate files that compile, and hold the text of
# each of its "# holds:" lines, so that a name or condition cut short in a
# way the compiler accepts still fails, and none of its "# lacks:" lines;
# or, when it has a "# no-compile:" line, be accepted and generate a
# microword_form_gen.c the compiler refuses, naming that line's text.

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

scratch=$(mktemp -d "${TMPDIR:-/tmp}/microword-gen.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL microword-gen: $*"
	failures=$((failures + 1))
}

# make_root DIR: an output root with the generator's two target
# directories.
make_root() {
	mkdir -p "$1/include/cm2" "$1/src/seq"
}

# check_compiles DIR WHAT: the sources and headers generated into DIR from
# WHAT compile with the project's warnings and platform flags, against
# the hand-written headers of the tree.
check_compiles() {
	for file in src/seq/microword_gen.c src/seq/microword_form_gen.c; do
		checks=$((checks + 1))
		# shellcheck disable=SC2086 # the flags are separate words
		"$cc" -std=c17 $warnings $cppflags -I"$1/include" -I"$1/src" \
		    -I"$root/include" -I"$root/src" -fsyntax-only "$1/$file" ||
		    fail "$2: $file does not compile"
	done
	for header in cm2/bundle_gen.h seq/microword_gen.h \
	    seq/microword_form_gen.h; do
		checks=$((checks + 1))
		# shellcheck disable=SC2086
		printf '#include <%s>\n' "$header" | "$cc" -std=c17 \
		    $warnings $cppflags -I"$1/include" -I"$1/src" -I"$root/include" \
		    -I"$root/src" -fsyntax-only -x c - ||
		    fail "$2: $header does not compile alone"
	done
}

# --- The tracked table ----------------------------------------------------

out=$scratch/out
make_root "$out"
checks=$((checks + 1))
if ! "$gen" -o "$out" "$table" 2> "$scratch/gen.err"; then
	fail "the tracked table is refused: $(cat "$scratch/gen.err")"
fi

# The generated sources compile with the project's warnings, against the
# hand-written headers of the tree.
check_compiles "$out" "the tracked table"

# The output is a function of the table's bytes, not of its path.
other=$scratch/other
make_root "$other"
mkdir -p "$scratch/elsewhere"
cp "$table" "$scratch/elsewhere/table.txt"
checks=$((checks + 1))
if "$gen" -o "$other" "$scratch/elsewhere/table.txt"; then
	for file in include/cm2/bundle_gen.h src/seq/microword_gen.h \
	    src/seq/microword_gen.c src/seq/microword_form_gen.h \
	    src/seq/microword_form_gen.c; do
		cmp -s "$out/$file" "$other/$file" ||
		    fail "$file depends on the path of the table"
	done
else
	fail "the copied table is refused"
fi

# Usage errors and a missing target directory leave nothing behind.
checks=$((checks + 1))
"$gen" > /dev/null 2>&1 && fail "no arguments accepted"
checks=$((checks + 1))
"$gen" -o "$scratch/missing" "$table" > /dev/null 2>&1 &&
    fail "a missing target directory accepted"
[ ! -e "$scratch/missing" ] || fail "a missing target directory was made"
checks=$((checks + 1))
"$gen" -o "$scratch/out" "$scratch/no-table.txt" > /dev/null 2>&1 &&
    fail "a missing table accepted"

# --- The crafted tables ---------------------------------------------------

for edit in "$here"/../data/microword-gen/*.edit; do
	name=$(basename "$edit" .edit)
	crafted=$scratch/$name.txt
	result=$scratch/result-$name
	checks=$((checks + 1))
	if ! ruby "$here/table-edit.rb" "$table" "$edit" "$crafted"; then
		fail "$name: the edit does not apply"
		continue
	fi
	# The edit file's comment lines, placeholders resolved.
	comments=$crafted.expect
	expected=$(sed -n 's/^# expect: //p' "$comments")
	make_root "$result"

	# A table the generator must accept: the files compile and hold
	# each "# holds:" text whole. Long statements are wrapped at
	# spaces, so the files are compared with every run of blanks and
	# line feeds read as one space.
	if grep -qx '# accept' "$comments"; then
		if ! output=$("$gen" -o "$result" "$crafted" 2>&1); then
			fail "$name: refused: $output"
			continue
		fi
		check_compiles "$result" "$name"
		cat "$result/include/cm2/bundle_gen.h" \
		    "$result"/src/seq/*.[ch] | tr -s ' \t\n' '   ' \
		    > "$scratch/flat-$name"
		sed -n 's/^# holds: //p' "$comments" > "$scratch/holds-$name"
		while IFS= read -r text; do
			checks=$((checks + 1))
			grep -qF -- "$text" "$scratch/flat-$name" ||
			    fail "$name: no generated file holds \"$text\""
		done < "$scratch/holds-$name"
		sed -n 's/^# lacks: //p' "$comments" > "$scratch/lacks-$name"
		while IFS= read -r text; do
			checks=$((checks + 1))
			grep -qF -- "$text" "$scratch/flat-$name" &&
			    fail "$name: a generated file holds \"$text\""
		done < "$scratch/lacks-$name"
		continue
	fi

	# A table the generator accepts but whose files the compiler must
	# refuse, naming the text of its "# no-compile:" line: a mistake
	# only the hand-written headers can reveal.
	no_compile=$(sed -n 's/^# no-compile: //p' "$comments")
	if [ -n "$no_compile" ]; then
		if ! output=$("$gen" -o "$result" "$crafted" 2>&1); then
			fail "$name: refused: $output"
			continue
		fi
		checks=$((checks + 1))
		# shellcheck disable=SC2086
		if output=$("$cc" -std=c17 $warnings $cppflags \
		    -I"$result/include" -I"$result/src" -I"$root/include" \
		    -I"$root/src" -fsyntax-only \
		    "$result/src/seq/microword_form_gen.c" 2>&1); then
			fail "$name: microword_form_gen.c compiles"
			continue
		fi
		case $output in
		*"$no_compile"*) ;;
		*) fail "$name: the compiler does not name \"$no_compile\":" \
		    "$output" ;;
		esac
		continue
	fi

	if [ -z "$expected" ]; then
		fail "$name: neither '# expect:' nor '# accept'"
		continue
	fi
	output=$("$gen" -o "$result" "$crafted" 2>&1)
	status=$?
	if [ "$status" -ne 1 ]; then
		fail "$name: exit status $status, expected 1: $output"
		continue
	fi
	# The diagnostic is "microword-gen: TABLE:LINE: MESSAGE", and its
	# message must be the "# expect:" text whole, not merely hold it.
	message=${output#*"$crafted":*: }
	[ "$message" = "$expected" ] ||
	    fail "$name: the diagnostic is not \"$expected\": $output"
	leftover=$(ls -A "$result/include/cm2" "$result/src/seq" |
	    grep -v ':$' | grep -v '^$')
	[ -z "$leftover" ] || fail "$name: files left behind: $leftover"
done

if [ "$failures" -ne 0 ]; then
	echo "microword-gen: $failures of $checks checks failed"
	exit 1
fi
echo "microword-gen: $checks checks ok"
