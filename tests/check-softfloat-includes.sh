#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Fail if a file outside the two FPU wrappers, tests/ and research/
# includes src/fpu/softfloat_cm2.h, or SoftFloat's softfloat.h other than
# through it (docs/design-fpu.md, invariant I8).
# SoftFloat keeps its rounding mode and flags in globals, which the
# wrappers set and clear on every call; any other caller could leave
# them changed, or read them changed, under a model. The wrappers'
# own header holds no SoftFloat type, so the rest of the tree has no
# reason to name SoftFloat at all.
#
# softfloat_cm2.h itself includes softfloat.h. Finding no includer at all
# fails the check, which would otherwise pass on a tree it no longer
# looks at.

set -u

cd "$(dirname "$0")/.." || exit 1

failed=0
includers=0
for file in $(git ls-files --cached --others --exclude-standard 'src/*' \
    'tools/*' 'include/*' 'tests/*' 'research/*'); do
	[ -f "$file" ] || continue
	grep -q -E '#[[:space:]]*include[[:space:]]*["<][^">]*softfloat(_cm2)?\.h[">]' \
	    "$file" || continue
	includers=$((includers + 1))
	case $file in
	src/fpu/softfloat_cm2.h|src/fpu/wtl3132_arith.c| \
	    src/fpu/wtl3164_arith.c|tests/*|research/*)
		;;
	*)
		echo "check-softfloat-includes: $file includes SoftFloat"
		failed=1
		;;
	esac
done
if [ "$includers" -eq 0 ]; then
	echo "check-softfloat-includes: no file includes fpu/softfloat_cm2.h"
	failed=1
fi
if [ "$failed" -ne 0 ]; then
	exit 1
fi
echo "check-softfloat-includes: ok"
