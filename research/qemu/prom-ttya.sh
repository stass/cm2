#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Hand a freshly started Sun PROM over to the serial console.
#
#   prom-ttya.sh WORKDIR
#
# QEMU starts every run with NVRAM contents the Sun PROM rejects (it prints
# "Incorrect configuration checksum" and sets its defaults), so the PROM
# takes input from the keyboard, which a guest without a display can reach
# only through the monitor's sendkey, and tries to boot over the network.
# This waits for the PROM's "ok" prompt, types on the keyboard to set the
# input device to ttya and turn off auto-boot, resets, and waits for the
# prompt that follows the reset. The settings last until QEMU exits. Exits
# non-zero if either prompt does not appear.
set -eu
if [ $# -ne 1 ]; then
	echo "usage: prom-ttya.sh WORKDIR" >&2
	exit 2
fi
work=$1
here=$(cd "$(dirname "$0")" && pwd)
log=$work/console.log

# wait_for PATTERN FROM: wait for PATTERN in the console log after byte
# offset FROM; show the end of the output, or fail with all of it.
wait_for() {
	if out=$("$here/console.rb" wait "$log" "$1" 300 "$2"); then
		printf '%s\n' "$out" | tail -n 2
	else
		printf '%s\n' "$out" >&2
		echo "prom-ttya.sh: the PROM did not print '$1'" >&2
		exit 1
	fi
}

wait_for '\nok \Z' 0
start=$(wc -c < "$log")
"$here/monitor.rb" --type "$work/mon.sock" \
    'setenv input-device ttya\nsetenv auto-boot? false\nreset\n'
# Each setenv also ends at an "ok" prompt; only the one after the reset
# banner means the PROM has restarted with the new settings.
wait_for 'Resetting[\s\S]*\nok \Z' "$start"
