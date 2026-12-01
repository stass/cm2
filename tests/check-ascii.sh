#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Fail if a C source, header or included C fragment, build file, shell
# script, Ruby script, script without a suffix (a file whose name has no
# dot and whose first line starts with "#!", such as the front-end
# commands and the panel viewer), state schema, Datalog rules file, test
# case file, the import table tests/imports.txt, JavaScript, HTML or CSS
# file (the panel's page, the book's sources) or reStructuredText file
# (the vme-remote specification, whose copy in QEMU must stay
# byte-identical through every tool) in the tree contains a byte above
# 0x7f, and name each offending line. Markdown and other prose are
# exempt, and so is the vendored three.js release, kept as released.
#
# The HTML pattern reaches more than the panel's page, by intent: the
# book's chapters, which its style keeps ASCII with entities, and the
# HTML documentation of the vendored SoftFloat and TestFloat releases,
# which is ASCII as released, like their C sources this check already
# reads. A vendored file with other bytes is skipped by name, as
# three.js is.
#
# The files are those git knows or would add (tracked, or untracked and
# not ignored), so build output and the .research link to the historical
# material, both ignored, are never read. Outside a git checkout,
# every file except build/ is considered.

set -u

cd "$(dirname "$0")/.." || exit 1

list_files() {
	if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
		git ls-files --cached --others --exclude-standard
	else
		find . -path ./build -prune -o -type f -print | sed 's|^\./||'
	fi
}

is_checked() {
	case "$1" in
	third_party/threejs/*)
		return 1 ;;
	*.c | *.h | *.inc | *.mk | *.sh | *.rb | *.schema | *.dl | *.cases | \
	    *.rst | *.js | *.html | *.css | Makefile | */Makefile | \
	    tests/imports.txt)
		return 0 ;;
	esac
	case "${1##*/}" in
	*.*)
		return 1 ;;
	esac
	[ -f "$1" ] || return 1
	first_line=
	IFS= read -r first_line < "$1"
	case "$first_line" in
	'#!'*)
		return 0 ;;
	esac
	return 1
}

high_byte=$(printf '[\200-\377]')

offenders=$(list_files | while IFS= read -r file; do
	is_checked "$file" || continue
	[ -f "$file" ] || continue
	if LC_ALL=C grep -q "$high_byte" "$file"; then
		printf '%s\n' "$file"
	fi
done)

if [ -n "$offenders" ]; then
	printf '%s\n' "$offenders" | while IFS= read -r file; do
		LC_ALL=C grep -n "$high_byte" "$file" |
		    while IFS= read -r line; do
			printf '%s:%s\n' "$file" "$line"
		    done
	done
	echo "check-ascii: FAILED: bytes above 0x7f in the files above" >&2
	exit 1
fi
echo "check-ascii: ok"
