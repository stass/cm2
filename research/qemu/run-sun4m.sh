#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Start a sun4m QEMU guest, in the background or (-i) on the terminal.
#
#   run-sun4m.sh [-i] WORKDIR MACHINE PROM|- CDROM|- [QEMU ARGUMENT...]
#
# MACHINE is a QEMU machine type (SS-5, SS-600MP). PROM is a Sun boot PROM
# image, or "-" for QEMU's OpenBIOS. CDROM is an ISO image attached
# read-only at SCSI target 6, or "-" for none. The disk is WORKDIR/sd3.qcow2
# at SCSI target 3, where SunOS expects its first disk; SunOS calls it sd0.
# The CD-ROM reports 512-byte blocks. Inference: SunOS 4 expects that block
# size, the one Sun's own CD-ROM drives were set to; the installs in
# research-methods section 6 use it.
#
# QEMU writes everything the guest prints to WORKDIR/console.log (the
# previous run's log becomes console.log.prev). In the background, QEMU
# daemonizes; the console is a telnet-mode Unix socket, WORKDIR/con.sock,
# which console.rb drives, and the monitor is WORKDIR/mon.sock, which
# monitor.rb talks to. With -i, QEMU runs in the foreground with the
# console on the terminal, and Ctrl-A c switches between it and the
# monitor; Ctrl-A x quits QEMU. WORKDIR is made private to the
# user (mode 0700), which keeps the sockets, logs and disk private however
# QEMU sets its umask when it daemonizes. The guest's Ethernet has no host
# backend, and the guest clock starts at a fixed date. Further QEMU
# arguments (for example -icount) are passed on. QEMU option strings treat
# a comma as a separator, so the paths must not contain one. QEMU names the
# binary to run; the default is the unpatched Homebrew build, which serves
# the SS-5 but cannot boot SunOS on the SS-600MP (research-methods
# section 6).
set -eu
usage() {
	echo "usage: run-sun4m.sh [-i] WORKDIR MACHINE PROM|- CDROM|- [ARG...]" >&2
	exit 2
}
interactive=false
while getopts i opt; do
	case $opt in
	i) interactive=true ;;
	*) usage ;;
	esac
done
shift $((OPTIND - 1))
[ $# -ge 4 ] || usage
work=$1 machine=$2 prom=$3 cdrom=$4
shift 4
qemu=${QEMU:-qemu-system-sparc}

# The argument list is built in the positional parameters, which already
# hold the caller's extra arguments, so paths with spaces survive. The
# terminal console passes Ctrl-C to the guest (signal=off) and comes after
# the caller's arguments: a socket chardev that waits for its client (the
# FEBI channel) then blocks before QEMU puts the terminal in raw mode, so
# Ctrl-C can still stop QEMU while it waits.
if $interactive; then
	set -- "$@" \
	    -chardev "stdio,id=con,mux=on,signal=off,logfile=$work/console.log,logappend=off" \
	    -serial chardev:con -monitor chardev:con
else
	set -- -chardev "socket,id=con,path=$work/con.sock,server=on,wait=off,telnet=on,logfile=$work/console.log,logappend=off" \
	    -serial chardev:con \
	    -monitor "unix:$work/mon.sock,server=on,wait=off" \
	    -pidfile "$work/qemu.pid" -daemonize "$@"
fi
set -- -machine "$machine" -m 64 -display none -vga none \
    -rtc base=1995-06-01T12:00:00,clock=vm \
    -drive "file=$work/sd3.qcow2,format=qcow2,if=scsi,bus=0,unit=3,media=disk" \
    -nic none -parallel none "$@"
if [ "$prom" != - ]; then
	set -- -bios "$prom" "$@"
fi
if [ "$cdrom" != - ]; then
	set -- -drive "if=none,file=$cdrom,media=cdrom,readonly=on,id=cdrom,format=raw" \
	    -device scsi-cd,channel=0,scsi-id=6,id=cd0,drive=cdrom,physical_block_size=512 \
	    "$@"
fi
umask 077
chmod 700 "$work"
rm -f "$work/con.sock" "$work/mon.sock"
if [ -f "$work/console.log" ]; then
	mv "$work/console.log" "$work/console.log.prev"
fi
exec "$qemu" "$@"
