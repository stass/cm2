#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the harness's fast-path set selection (tests/harness.h), run by
# "make check" as
#
#     sh tests/tools/harness.sh BUILD_DIR
#
# With test_sha256 as the suite:
# - CM2_TEST_LIST_FASTPATH_SETS lists distinct labels, as many as the sets
#   a full run reports, so running each listed set alone covers exactly
#   the full run; set to the empty string it is unset, and the full run
#   happens;
# - CM2_TEST_FASTPATH_SET runs each listed set alone, and fails, naming
#   the label, for a label no set has;
# - make keeps both variables out of every recipe's environment, so a
#   stray one in the user's environment cannot empty or shrink the
#   suite. A stand-in compiler given to check-headers records the
#   environment a recipe sees. It is found through PATH, since make
#   splits CC into words; BUILD names a directory that does not exist,
#   so make reads no dependency file and builds nothing.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
suite=$1/tests/test_sha256

scratch=$(mktemp -d "${TMPDIR:-/tmp}/harness.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0

fail() {
	echo "FAIL harness: $*"
	failures=$((failures + 1))
}

# expect STATUS TEXT COMMAND...: COMMAND must exit with STATUS and print
# TEXT, a fixed string, on standard output or standard error.
expect() {
	expected_status=$1
	expected_text=$2
	shift 2
	checks=$((checks + 1))
	output=$("$@" 2>&1)
	status=$?
	if [ "$status" -ne "$expected_status" ]; then
		fail "$*: exit status $status, expected $expected_status:" \
		    "$output"
		return
	fi
	case $output in
	*"$expected_text"*) ;;
	*) fail "$*: no \"$expected_text\" in: $output" ;;
	esac
}

checks=$((checks + 1))
if ! labels=$(CM2_TEST_LIST_FASTPATH_SETS=1 "$suite"); then
	fail "listing the sets failed: $labels"
	labels=
fi
listed=$(printf '%s\n' "$labels" | grep -c .)
distinct=$(printf '%s\n' "$labels" | grep . | sort -u | grep -c .)
checks=$((checks + 1))
[ "$listed" -ge 2 ] && [ "$listed" -eq "$distinct" ] ||
    fail "the $listed listed labels are not distinct: $labels"

expect 0 "x $listed fast-path sets: ok" env CM2_TEST_LIST_FASTPATH_SETS= \
    "$suite"
expect 0 "x $listed fast-path sets: ok" env CM2_TEST_FASTPATH_SET= "$suite"

printf '%s\n' "$labels" > "$scratch/labels"
while IFS= read -r label; do
	[ -n "$label" ] || continue
	expect 0 "cases under $label: ok" env CM2_TEST_FASTPATH_SET="$label" \
	    "$suite"
done < "$scratch/labels"
expect 1 'no fast-path set "all fast path"' \
    env CM2_TEST_FASTPATH_SET="all fast path" "$suite"

mkdir "$scratch/bin"
cat > "$scratch/bin/cm2-stand-in-cc" <<'EOF'
#!/bin/sh
case $1 in
-x) env > "$(dirname "$0")/recipe-environment" ;;
esac
exit 0
EOF
chmod +x "$scratch/bin/cm2-stand-in-cc"
checks=$((checks + 1))
if ! output=$(PATH="$scratch/bin:$PATH" CM2_TEST_LIST_FASTPATH_SETS=1 \
    CM2_TEST_FASTPATH_SET="no fast paths" make --no-print-directory -s \
    check-headers BUILD=/nonexistent/cm2-harness-test \
    CC=cm2-stand-in-cc 2>&1); then
	fail "make check-headers with the stand-in compiler failed: $output"
elif [ ! -f "$scratch/bin/recipe-environment" ]; then
	fail "the stand-in compiler never ran: $output"
elif grep -E -q '^CM2_TEST_(LIST_FASTPATH_SETS|FASTPATH_SET)=' "$scratch/bin/recipe-environment"; then
	fail "a recipe sees" \
	    "$(grep -E '^CM2_TEST_(LIST_FASTPATH_SETS|FASTPATH_SET)=' "$scratch/bin/recipe-environment")"
fi

if [ "$failures" -ne 0 ]; then
	echo "harness: $failures of $checks checks failed"
	exit 1
fi
echo "harness: $checks checks ok"
