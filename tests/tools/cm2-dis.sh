#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the cm2-dis tool, run by "make check" as
#
#     sh tests/tools/cm2-dis.sh BUILD_DIR
#
# The first part lists a synthetic image from synthetic-cs.rb with a
# symbol file written here: the routine comments, the fault comments, the
# digests, the usage errors and the refusals that files of our own can
# reach (docs/design-microword.md sections 7.7 and 11.2). The second part
# checks the identity rules on the recovered files: a known CM-2 image
# listed without a warning, and the CM-200 image and a symbol file of
# another build listed after one and refused under the strict switch. It
# runs when CM2_RUNTIME_DIR names the cm-runtime-6104
# directory of the cmss611 archive; the check with the CMSS 6.1 symbol
# file also needs CM2_CMSS61_F6104_DIR, the macrocode/cm2/paris/f6104
# directory of CMSS 6.1 tape 2. It prints verdicts only, never a listing
# line.

set -u

if [ $# -ne 1 ]; then
	echo "usage: sh $0 build-dir" >&2
	exit 1
fi
tool=$1/bin/cm2-dis
assets_tool=$1/bin/cm2-assets
here=$(dirname "$0")
config=$here/../data/cm2-8k.conf

scratch=$(mktemp -d "${TMPDIR:-/tmp}/cm2-dis.XXXXXX") || exit 1
trap 'rm -rf "$scratch"' EXIT
trap 'exit 1' INT TERM

failures=0
checks=0
nl='
'

fail() {
	echo "FAIL cm2-dis: $*"
	failures=$((failures + 1))
}

# Under the recovered-file checks a failure message names the command and
# its verdict but never quotes the output, which would be historical
# material.
verdicts_only=false
output=$scratch/output

# excerpt: the first lines of the last command's output, for a failure
# message; nothing under verdicts_only.
excerpt() {
	if [ "$verdicts_only" = false ]; then
		head -3 "$output"
	fi
}

# holds TEXT: the last command's output holds TEXT, a fixed string of one
# line, or of two lines where the first ends one line of the output and
# the second starts the next. A listing has 65,536 lines, so the output is
# searched in its file rather than in a shell variable.
holds() {
	case $1 in
	*"$nl"*)
		awk -v a="${1%%"$nl"*}" -v b="${1#*"$nl"}" '
			ended && index($0, b) == 1 { found = 1; exit }
			{
				n = length($0) - length(a) + 1
				ended = n >= 1 && substr($0, n) == a
			}
			END { exit !found }' "$output" ;;
	*)
		grep -qF -- "$1" "$output" ;;
	esac
}

# expect STATUS TEXT COMMAND...: COMMAND must exit with STATUS and print
# TEXT on standard output or standard error.
expect() {
	expected_status=$1
	expected_text=$2
	shift 2
	checks=$((checks + 1))
	"$@" > "$output" 2>&1
	status=$?
	if [ "$status" -ne "$expected_status" ]; then
		fail "$*: exit status $status, expected $expected_status:" \
		    "$(excerpt)"
		return
	fi
	holds "$expected_text" ||
	    fail "$*: output lacks \"$expected_text\": $(excerpt)"
}

# refute TEXT COMMAND...: COMMAND must succeed without printing TEXT.
refute() {
	refuted_text=$1
	shift
	checks=$((checks + 1))
	"$@" > "$output" 2>&1
	status=$?
	if [ "$status" -ne 0 ]; then
		fail "$*: exit status $status"
		return
	fi
	if holds "$refuted_text"; then
		fail "$*: output holds \"$refuted_text\""
	fi
}

# --- Files of our own ---------------------------------------------------

image=$scratch/synthetic.cs
ruby "$here/synthetic-cs.rb" 3 1000 "$image" || {
	echo "FAIL cm2-dis: synthetic-cs.rb failed"
	exit 1
}

# ALPHA starts at 10 (primary) and 20 (alternate), its entries at its
# first address; BETA has an IMP entry and an entry after the pops inside
# its range; MARK marks 30 without occupying it; GHOST has zero entries
# and starts at 40, so it names nothing at address 0; ATZERO starts at 0.
cat > "$scratch/good.mis" <<'EOF'
(ALPHA 0 51 10 10 10 12 20 20 20 22)
(BETA 0 52 14 15 13 16 0 0 0 0)
(MARK 0 0 0 0 30 29 0 0 0 0)
(GHOST 0 53 0 0 40 41 0 0 0 0)
(ATZERO 0 0 0 0 0 3 0 0 0 0)
EOF
printf '(BROKEN 0 0 0 0 0 0 0 0 0)\n' > "$scratch/bad.mis"
printf 'not an image' > "$scratch/bad.cs"

# A configuration with WTL3164 FPUs, which selects the alternate layout.
sed 's/^fpu[[:space:]]*none$/fpu			wtl3164/' "$config" \
    > "$scratch/wtl3164.conf"

dis() {
	"$tool" "$@"
}

# The routine comments, each on the line before its address.
expect 0 "; ATZERO$nl    0 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 0-1
expect 0 "; ALPHA$nl   10 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 9-11
expect 0 "; BETA$nl   13 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 13
expect 0 "; BETA, IMP entry$nl   14 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 14
expect 0 "; BETA, after the FIFO pops$nl   15 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 15
expect 0 "; MARK$nl   30 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 30
expect 0 "; ALPHA$nl   20 [" \
    dis -s "$scratch/good.mis" -L alternate "$image" 20
expect 0 "; ALPHA$nl   20 [" \
    dis -s "$scratch/good.mis" -c "$scratch/wtl3164.conf" "$image" 20
# An entry at the routine's first address, or of 0, adds no comment.
refute "ALPHA," dis -s "$scratch/good.mis" -L primary "$image" 0-65535
refute "GHOST" dis -s "$scratch/good.mis" -L primary "$image" 0-39
expect 0 "; GHOST$nl   40 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 40
refute "BETA" dis -s "$scratch/good.mis" -L alternate "$image"

# The listing's lines, fault comments and ranges.
expect 0 ";   " dis -L primary "$image" 0-99
checks=$((checks + 1))
lines=$(dis -L primary "$image" 7 0x10-0x12 3 2> /dev/null | grep -vc '^;')
[ "$lines" -eq 5 ] || fail "ranges 7 0x10-0x12 3 list $lines addresses"
checks=$((checks + 1))
first=$(dis -L primary "$image" 7 0x10-0x12 3 2> /dev/null | grep -v '^;' | \
    sed -n '1p;5p' | cut -c1-5 | tr -d ' ' | tr '\n' ' ')
[ "$first" = "7 3 " ] || fail "ranges are not listed in the order given:" \
    "$first"
checks=$((checks + 1))
all=$(dis -L alternate "$image" 2> /dev/null | grep -vc '^;')
[ "$all" -eq 65536 ] || fail "no range lists $all addresses"
expect 0 "unmapped" dis -L primary "$image"
expect 0 "    0 [" dis -c "$config" "$image" 0

# The digests.
expect 0 "primary " dis -H "$image"
checks=$((checks + 1))
digests=$(dis -H "$image" 2> /dev/null)
printf '%s\n' "$digests" | grep -Eq '^primary [0-9a-f]{64}$' &&
    printf '%s\n' "$digests" | grep -Eq '^alternate [0-9a-f]{64}$' &&
    [ "$(printf '%s\n' "$digests" | wc -l | tr -d ' ')" -eq 2 ] ||
    fail "-H prints \"$digests\""
checks=$((checks + 1))
[ "$(dis -F -H "$image" 2> /dev/null)" = "$digests" ] ||
    fail "-F changes the digests"

# Usage errors.
expect 1 "usage:" dis "$image"
expect 1 "usage:" dis -L primary
expect 1 "usage:" dis -L primary -c "$config" "$image"
expect 1 "usage:" dis -H -L primary "$image"
expect 1 "usage:" dis -H -s "$scratch/good.mis" "$image"
expect 1 "usage:" dis -H "$image" 0
expect 1 "unknown layout 'sideways'" dis -L sideways "$image"
expect 1 "bad address range '65536'" dis -L primary "$image" 65536
expect 1 "bad address range '5-4'" dis -L primary "$image" 5-4
expect 1 "bad address range '0x10000'" dis -L primary "$image" 0x10000
expect 1 "bad address range '1-'" dis -L primary "$image" 1-
expect 1 "bad address range '-1'" dis -L primary -- "$image" -1
expect 1 "usage:" dis -x

# An image or symbol file the table does not hold is listed, after a
# warning naming its path and digest; the strict switch refuses it and
# lists nothing.
image_digest=$("$assets_tool" -t other "$image" | cut -c 1-64)
symbols_digest=$("$assets_tool" -t other "$scratch/good.mis" |
    cut -c 1-64)
unknown="not a known input file"
backed="results are not backed by the checked builds"
strict="refused under the strict switch"
expect 0 "cm2-dis: '$image': warning: $unknown (sha256 $image_digest)" \
    dis -L primary "$image" 0
expect 1 "cm2-dis: '$image': $unknown (sha256 $image_digest); $backed; $strict" \
    dis -I -L primary "$image" 0
expect 1 "cm2-dis: '$image': $unknown (sha256 $image_digest); $backed; $strict" \
    dis -I -H "$image"
checks=$((checks + 1))
[ -z "$(dis -I -L primary "$image" 0 2> /dev/null)" ] ||
    fail "-I listed an unknown image"
expect 0 "cm2-dis: '$scratch/good.mis': warning: $unknown (sha256 $symbols_digest)" \
    dis -s "$scratch/good.mis" -L primary "$image" 10
expect 0 "; ALPHA$nl   10 [" \
    dis -s "$scratch/good.mis" -L primary "$image" 10

# Refusals of files of our own, each reported with its path.
expect 1 "cm2-dis: '$scratch/bad.cs': control-store image:" \
    dis -L primary "$scratch/bad.cs"
expect 1 "cm2-dis: '$scratch/bad.mis': symbol file line 1:" \
    dis -s "$scratch/bad.mis" -L primary "$image"
expect 1 "cm2-dis: '$scratch/missing.cs':" \
    dis -L primary "$scratch/missing.cs"
expect 1 "cm2-dis: '$scratch/missing.conf':" \
    dis -c "$scratch/missing.conf" "$image"

# Output that cannot be written is a failure.
expect 1 "cannot write standard output" sh -c \
    '"$@" >&-' sh "$tool" -L primary "$image" 0-99

# --- The recovered files ------------------------------------------------

runtime=${CM2_RUNTIME_DIR:-}
cmss61=${CM2_CMSS61_F6104_DIR:-}
cm2=$runtime/microcode-cm2
cm200=$runtime/microcode-cm200

runtime_checks() {
	cm200_image_digest=48541701b7ffda65a8a4f29215f401d374cd2d066e8caaf8fa4609e797cb33a3
	cm200_symbols_digest=737f22e534051fef581162158b67b1ee2e0f7668e7907b48863038db2fbfc234
	other_build="the symbol file belongs to another build than the image (sha256 $cm200_symbols_digest)"
	not_cm2="CM-200 paris-ucode.cs control-store image is not built for the CM-2 (sha256 $cm200_image_digest)"
	not_configured="CM-200 paris-ucode.cs control-store image does not match the configured model CM-2 (sha256 $cm200_image_digest)"

	# A known CM-2 image draws no warning, strict switch or not; its own
	# symbol file annotates it.
	refute "cm2-dis:" dis -L primary "$cm2/paris-ucode.cs" 0
	refute "cm2-dis:" dis -I -c "$config" "$cm2/paris-ucode.cs" 0
	refute "cm2-dis:" dis -I -s "$cm2/paris-ucode.mis" -L alternate \
	    "$cm2/paris-ucode.cs" 0
	# An unknown symbol file with a known image: a warning, or a refusal
	# under the strict switch.
	expect 0 "cm2-dis: '$scratch/good.mis': warning: $unknown (sha256 $symbols_digest)" \
	    dis -s "$scratch/good.mis" -L primary "$cm2/paris-ucode.cs" 0
	expect 1 "cm2-dis: '$scratch/good.mis': $unknown (sha256 $symbols_digest); $backed; $strict" \
	    dis -I -s "$scratch/good.mis" -L primary "$cm2/paris-ucode.cs" 0
	# A known file that contradicts its partner, the CM-2 or the
	# configuration is listed after a warning naming the contradiction
	# and its digest; the strict switch refuses it.
	expect 0 "cm2-dis: '$cm200/paris-ucode.mis': warning: $other_build" \
	    dis -s "$cm200/paris-ucode.mis" -L primary "$cm2/paris-ucode.cs" 0
	expect 1 "cm2-dis: '$cm200/paris-ucode.mis': $other_build; $strict" \
	    dis -I -s "$cm200/paris-ucode.mis" -L primary \
	    "$cm2/paris-ucode.cs" 0
	expect 0 "cm2-dis: '$cm200/paris-ucode.cs': warning: $not_cm2" \
	    dis -L primary "$cm200/paris-ucode.cs" 0
	expect 0 "    0 [" dis -L primary "$cm200/paris-ucode.cs" 0
	expect 1 "cm2-dis: '$cm200/paris-ucode.cs': $not_cm2; $strict" \
	    dis -I -L primary "$cm200/paris-ucode.cs" 0
	checks=$((checks + 1))
	[ -z "$(dis -I -L primary "$cm200/paris-ucode.cs" 0 2> /dev/null)" ] ||
	    fail "-I listed the CM-200 image"
	expect 0 "warning: $not_cm2" dis -H "$cm200/paris-ucode.cs"
	expect 0 "primary " dis -H "$cm200/paris-ucode.cs"
	expect 1 "$not_cm2; $strict" dis -I -H "$cm200/paris-ucode.cs"
	expect 0 "warning: $not_configured" \
	    dis -c "$config" "$cm200/paris-ucode.cs" 0
	expect 1 "$not_configured; $strict" \
	    dis -I -c "$config" "$cm200/paris-ucode.cs" 0
	# A symbol file given as the image is refused by role, strict switch
	# or not: no loader could parse it.
	expect 1 "is the CM-2 paris-ucode.mis symbol file, not a control-store image" \
	    dis -L primary "$cm2/paris-ucode.mis"
	expect 1 "is the CM-2 paris-ucode.mis symbol file, not a control-store image" \
	    dis -I -L primary "$cm2/paris-ucode.mis"
}

# The CMSS 6.1 symbol file is of another build than the CMOST 6.1.1
# image.
cmss61_checks() {
	cmss61_symbols_digest=d3808ed97ccacd9ad06b01fc567ad1d73b3ea19e6000df3e2746749ad44d438a
	cmss61_build="the symbol file belongs to another build than the image (sha256 $cmss61_symbols_digest)"
	expect 0 "warning: $cmss61_build" \
	    dis -s "$cmss61/paris-ucode.mis" -L primary "$cm2/paris-ucode.cs" 0
	expect 1 "$cmss61_build; $strict" \
	    dis -I -s "$cmss61/paris-ucode.mis" -L primary \
	    "$cm2/paris-ucode.cs" 0
}

# Each set of checks is skipped, with a message, when its variable is
# unset; a variable that names a directory without the files fails, as in
# the C tests, rather than skip unnoticed.
verdicts_only=true
if [ -z "$runtime" ]; then
	echo "cm2-dis: CMOST 6.1.1 checks skipped: CM2_RUNTIME_DIR is not set"
elif [ ! -f "$cm2/paris-ucode.cs" ] || [ ! -f "$cm200/paris-ucode.cs" ]
then
	fail "CM2_RUNTIME_DIR holds no microcode-cm2 and microcode-cm200"
else
	runtime_checks
	if [ -z "$cmss61" ]; then
		echo "cm2-dis: CMSS 6.1 checks skipped:" \
		    "CM2_CMSS61_F6104_DIR is not set"
	elif [ ! -f "$cmss61/paris-ucode.mis" ]; then
		fail "CM2_CMSS61_F6104_DIR holds no paris-ucode.mis"
	else
		cmss61_checks
	fi
fi

if [ "$failures" -ne 0 ]; then
	echo "cm2-dis: $failures of $checks checks failed"
	exit 1
fi
echo "cm2-dis: $checks checks ok"
