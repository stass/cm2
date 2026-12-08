#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# An interactive SunOS session on QEMU's SPARCserver 600MP model with the
# cm2-qemu fork, the guest's console on the terminal.
#
#   QEMU=PATCHED-QEMU run-600mp.sh [-f | -r] [-s] WORKDIR SESSIONDIR [-- QEMU ARGUMENT...]
#
# WORKDIR holds the base disk, sd3.qcow2: SunOS installed as in
# research-methods section 6.1, with the CM driver's kernel from section
# 6.2 for the driver to attach. A session never writes it. The guest writes
# to SESSIONDIR/sd3.qcow2, an overlay on that disk, made on the first run
# and reused after, so changes carry over from one session to the next;
# delete SESSIONDIR to start over. SESSIONDIR is made private to the user.
# The console is logged to SESSIONDIR/console.log; the previous session's
# log becomes console.log.prev. QEMU_IMG names qemu-img (default: the
# Homebrew one). Paths must not contain a comma, which QEMU options treat
# as a separator.
#
# The machine boots by itself, through the firmware's NVRAM script
# (nvramrc-600mp.sh). -s boots single-user, to a root shell before
# rc.local runs. -f connects febi-responder.rb as the FEBI peer (reads
# return 0, writes are accepted, every access is logged to
# SESSIONDIR/febi.log, rotated like the console log), so the CM driver
# attaches its four units. Without -f every FEBI access times out, the
# driver attaches none, and mapping a CM device panics the kernel
# (research survey section 10). -r is -f with febi-responder.rb's register
# model, which lets the CM software's cold boot run until it waits for the
# sequencer (research survey section 11); given with -f, -r wins.
#
# Without -f or -r any build of the cm2-qemu fork serves. -f and -r
# need the socket-channel build, QEMU built from commit a69cf87 of the
# archived cm2-qemu-patches repository, the only build whose VME
# interface has the "febi" property that febi-responder.rb needs; given another QEMU, they stop before starting
# anything (research-methods section 6).
#
# Arguments after "--" go to QEMU; for example
# "-- -prom-env auto-boot?=false" stops at the firmware's "0 >" prompt
# instead of booting.
#
# Ctrl-A x quits QEMU, and Ctrl-A c switches between the console and
# QEMU's monitor. Stop the guest with "halt" first, which powers the
# machine off and ends QEMU; quitting a running guest leaves its file
# systems unclean, and the next boot repairs them and reboots. The
# monitor's "commit" command would write the overlay into the base disk;
# do not use it, or make the base disk read-only.
#
# On the FEBI round-trip test disk (research-methods section 6.2) rc.local
# runs the test and powers the machine off at the end of every multi-user
# boot. Turn that off once per session:
#
#   run-600mp.sh -s WORKDIR SESSIONDIR
#   # mv /etc/cmfe-autotest /etc/cmfe-autotest.off; sync; halt
#   run-600mp.sh -f WORKDIR SESSIONDIR
#   cmfe login: root                  (no password)
set -eu
usage() {
	echo "usage: QEMU=PATCHED-QEMU run-600mp.sh [-f | -r] [-s] WORKDIR SESSIONDIR [-- ARG...]" >&2
	exit 2
}
febi=false
peer_model=
boot_command=boot
while getopts frs opt; do
	case $opt in
	f) febi=true ;;
	r) febi=true; peer_model=-r ;;
	s) boot_command='boot disk vmunix -s' ;;
	*) usage ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 2 ] || usage
# Anything after the two directories must follow "--", so a misplaced
# option (QEMU's own -s starts a debugger stub) cannot reach QEMU.
if [ $# -gt 2 ] && [ "$3" != -- ]; then
	usage
fi
: "${QEMU:?set QEMU to the qemu-system-sparc built from the cm2-qemu fork}"
here=$(cd "$(dirname "$0")" && pwd)
work=$(cd "$1" && pwd)
session=$2
shift 2
[ $# -eq 0 ] || shift                   # the "--"
qemu_img=${QEMU_IMG:-qemu-img}
. "$here/nvramrc-600mp.sh"

fail() {
	echo "run-600mp.sh: $*" >&2
	exit 1
}

# Only the socket-channel build's VME interface has the "febi" property.
# "-device NAME,help" exits 0 even for an unknown device, with its
# complaint on standard error, so the script reads the property list;
# the exit status only tells whether QEMU ran at all.
if $febi; then
	vme_properties=$("$QEMU" -device sun4m-vme,help </dev/null) ||
	    fail "cannot run $QEMU"
	printf '%s\n' "$vme_properties" | grep -q '^ *febi=' ||
	    fail "-f and -r need the socket-channel build, cm2-qemu-patches a69cf87;" \
	        "$QEMU has no sun4m-vme.febi property (research-methods section 6)"
fi

# Make SESSIONDIR private before anything is written into it.
umask 077
[ -d "$session" ] || mkdir "$session"
chmod 700 "$session"

# A new session gets a new overlay; an old one must sit on this base disk.
if [ -f "$session/sd3.qcow2" ]; then
	info=$("$qemu_img" info "$session/sd3.qcow2")
	backing=$(printf '%s\n' "$info" | sed -n 's/^backing file: //p')
	[ "$backing" = "$work/sd3.qcow2" ] ||
	    fail "$session/sd3.qcow2 is an overlay on ${backing:-nothing}, not $work/sd3.qcow2"
else
	"$qemu_img" create -q -f qcow2 -b "$work/sd3.qcow2" -F qcow2 "$session/sd3.qcow2"
fi

# With wait=on QEMU starts the guest only once the peer has connected. The
# peer retries for 5 s while QEMU starts listening and exits when QEMU
# closes the socket; if it never connects, QEMU waits, and Ctrl-C stops it.
if $febi; then
	rm -f "$session/febi.sock"
	if [ -f "$session/febi.log" ]; then
		mv "$session/febi.log" "$session/febi.log.prev"
	fi
	# $peer_model is unquoted on purpose: when empty it adds no argument.
	"$here/febi-responder.rb" $peer_model \
	    "$session/febi.sock" "$session/febi.log" &
	peer_pid=$!
	trap 'kill "$peer_pid" 2>/dev/null || true' EXIT
	set -- -chardev "socket,id=febi0,path=$session/febi.sock,server=on,wait=on" \
	    -global sun4m-vme.febi=febi0 "$@"
fi

"$here/run-sun4m.sh" -i "$session" SS-600MP - - \
    -prom-env 'use-nvramrc?=true' -prom-env "nvramrc=$nvramrc_600mp" \
    -prom-env 'auto-boot?=true' -prom-env "boot-command=$boot_command" "$@"
