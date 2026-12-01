#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Fail if the inspection layer or the panel can reach a routine of the
# user's symbol file other than by name. A glimpse names routines and
# macroinstructions from the file the user gives at run time, and
# nothing in cm2's tree pairs a dispatch code or a control-store address
# with a name, so the code that turns a glimpse into the channel's
# messages must never hold a routine's code, address or range: it calls
# the reader's two lookups that return a name and nothing else.
#
# src/core/inspect*.c, every file of src/panel/ and cm2-emu's panel.c,
# which hands the panel the symbol file, name neither cm2_routine_t nor
# any function include/cm2/microcode.h declares returning one. The list
# of those functions is read from the header's prototypes, so a lookup
# added to the reader joins it; a header with none fails the check,
# which would otherwise pass on a tree it no longer reads.

set -u

cd "$(dirname "$0")/.." || exit 1

header=include/cm2/microcode.h
failed=0

# The functions whose prototype returns a cm2_routine_t pointer.
functions=$(grep -E '^(const[[:space:]]+)?cm2_routine_t[[:space:]]*\*' \
    "$header" | sed -E 's/.*\*[[:space:]]*([a-z0-9_]+)\(.*/\1/')
if [ -z "$functions" ]; then
	echo "check-symbol-names: $header declares no function returning" \
	    "cm2_routine_t"
	exit 1
fi
names="cm2_routine_t"
for function in $functions; do
	names="$names|$function"
done

if [ ! -f src/core/inspect.c ]; then
	echo "check-symbol-names: src/core/inspect.c is missing"
	failed=1
fi
for file in src/core/inspect*.c src/panel/*.c src/panel/*.h \
    tools/cm2-emu/panel.c; do
	[ -f "$file" ] || continue
	if grep -n -w -E "$names" "$file"; then
		echo "check-symbol-names: $file reaches a routine other than" \
		    "by name"
		failed=1
	fi
done
if [ "$failed" -ne 0 ]; then
	exit 1
fi
echo "check-symbol-names: ok"
