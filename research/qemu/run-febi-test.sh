#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# One hands-off run of the FEBI round-trip test on QEMU's SPARCserver 600MP
# model with the cm2-qemu fork.
#
#   QEMU=SOCKET-QEMU run-febi-test.sh WORKDIR RUNDIR [QEMU ARGUMENT...]
#
# WORKDIR holds the test disk, sd3.qcow2: SunOS 4.1.4 with the Thinking
# Machines driver in its kernel and the guest side of the test installed
# (guest/cmopen.c, guest/autotest.sh): at the end of booting it runs the
# test, prints "cmfe-autotest: done" and powers the machine off, which ends
# the run; a run that ends without that line failed. RUNDIR must not
# exist. It receives the run's console.log, febi.log (every forwarded FEBI
# access, as the FEBI peer logs it), qemu.log and wall.txt (host seconds
# from start to power-off). The guest writes to RUNDIR/sd3.qcow2, a new
# overlay on WORKDIR's disk, so every run starts from the same disk
# contents and leaves WORKDIR unchanged.
#
# QEMU must name the qemu-system-sparc of the socket-channel build, built
# from commit a69cf87 of the archived cm2-qemu-patches repository. It is
# the only build whose VME interface has a "febi" property, which names
# the socket chardev over which QEMU forwards every access to the FEBI
# window. Given another QEMU, the script stops before starting anything (research-methods section 6).
#
# FEBI_PEER may name another program that answers the FEBI channel, called
# as "PEER SOCKET LOG" (for example a built febi-echo); the default is
# febi-responder.rb. RUN_TIMEOUT is how many seconds the run may take from
# QEMU's start (default 600). On any failure the script stops QEMU and the
# peer and exits non-zero. Further QEMU arguments (for example -icount)
# are passed on.
#
# The machine boots without anything typed at the console because the
# firmware's NVRAM script (nvramrc-600mp.sh) supplies the VME node and boot
# disk alias QEMU's OpenBIOS lacks on this machine.
set -eu
if [ $# -lt 2 ]; then
	echo "usage: QEMU=SOCKET-QEMU run-febi-test.sh WORKDIR RUNDIR [ARG...]" >&2
	exit 2
fi
: "${QEMU:?set QEMU to the qemu-system-sparc of cm2-qemu-patches a69cf87}"
work=$1 run=$2
shift 2
here=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$work" && pwd)
qemu_img=${QEMU_IMG:-qemu-img}
peer=${FEBI_PEER:-$here/febi-responder.rb}
timeout=${RUN_TIMEOUT:-600}
peer_pid=
. "$here/nvramrc-600mp.sh"

fail() {
	echo "run-febi-test.sh: $*" >&2
	exit 1
}

# Only the socket-channel build's VME interface has the "febi" property.
# "-device NAME,help" exits 0 even for an unknown device, with its
# complaint on standard error, so the script reads the property list;
# the exit status only tells whether QEMU ran at all.
vme_properties=$("$QEMU" -device sun4m-vme,help </dev/null) ||
    fail "cannot run $QEMU"
printf '%s\n' "$vme_properties" | grep -q '^ *febi=' ||
    fail "the FEBI test needs the socket-channel build, cm2-qemu-patches a69cf87;" \
        "$QEMU has no sun4m-vme.febi property (research-methods section 6)"

# On a failed run, stop whatever was started; a finished run left nothing.
cleanup() {
	status=$?
	if [ "$status" -ne 0 ]; then
		if [ -f "$run/qemu.pid" ]; then
			kill "$(cat "$run/qemu.pid")" 2>/dev/null || true
		fi
		if [ -n "$peer_pid" ]; then
			kill "$peer_pid" 2>/dev/null || true
		fi
	fi
}

mkdir -m 700 "$run"
trap cleanup EXIT
"$qemu_img" create -q -f qcow2 -b "$work/sd3.qcow2" -F qcow2 "$run/sd3.qcow2"

# Start QEMU. With wait=on it does not start the guest until the peer has
# connected to the FEBI socket, and its daemonizing parent exits (ending
# the launcher) only then, so "wait $launcher" reports whether QEMU
# started, not when it stops.
start=$(date +%s)
deadline=$((start + timeout))
"$here/run-sun4m.sh" "$run" SS-600MP - - \
    -prom-env 'use-nvramrc?=true' -prom-env "nvramrc=$nvramrc_600mp" \
    -prom-env 'auto-boot?=true' \
    -chardev "socket,id=febi0,path=$run/febi.sock,server=on,wait=on" \
    -global sun4m-vme.febi=febi0 -d guest_errors -D "$run/qemu.log" "$@" &
launcher=$!
while [ ! -S "$run/febi.sock" ]; do
	kill -0 "$launcher" 2>/dev/null || fail "QEMU exited early; see $run/qemu.log"
	[ "$(date +%s)" -lt "$deadline" ] || fail "QEMU made no FEBI socket"
	sleep 0.1
done

# Connect the peer and wait for QEMU to start; a peer that dies first
# (it never connected) would leave QEMU waiting for ever.
"$peer" "$run/febi.sock" "$run/febi.log" &
peer_pid=$!
while kill -0 "$launcher" 2>/dev/null; do
	kill -0 "$peer_pid" 2>/dev/null || fail "the FEBI peer exited early"
	[ "$(date +%s)" -lt "$deadline" ] || fail "QEMU did not finish starting"
	sleep 0.1
done
wait "$launcher" || fail "QEMU did not start; see $run/qemu.log"

# Wait for the end of the run: the peer exits when QEMU closes the socket.
while kill -0 "$peer_pid" 2>/dev/null; do
	[ "$(date +%s)" -lt "$deadline" ] || fail "no power-off within $timeout s"
	sleep 1
done
wait "$peer_pid" || fail "the FEBI peer failed"
peer_pid=
echo $(($(date +%s) - start)) > "$run/wall.txt"
grep -q 'cmfe-autotest: done' "$run/console.log" ||
    fail "the guest did not finish the test; see $run/console.log"
