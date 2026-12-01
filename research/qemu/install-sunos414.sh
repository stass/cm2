#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Install SunOS 4.1.4 (Solaris 1.1.2) on QEMU's SPARCstation 5 model by
# answering the installer on the serial console.
#
#   install-sunos414.sh WORKDIR CDROM PROM
#
# WORKDIR must not hold a disk yet; this creates WORKDIR/sd3.qcow2 (2 GiB,
# labelled as Sun's SUN2.1G type). CDROM is the SunOS 4.1.4 installation CD
# image, PROM the SPARCstation 5 PROM image. The result is a full install
# ("Full_install" in SunInstall's quick installation), host name cmfe, time
# zone GMT, no network, an empty root password, halted at the PROM prompt
# with QEMU still running. The prompts answered here, in order, are listed
# in docs/research-methods.md section 6.1. If a prompt does not appear, the
# script stops with the guest's output and leaves QEMU running for
# inspection; "monitor.rb WORKDIR/mon.sock quit" ends it.
set -eu
if [ $# -ne 3 ]; then
	echo "usage: install-sunos414.sh WORKDIR CDROM PROM" >&2
	exit 2
fi
work=$1 cdrom=$2 prom=$3
here=$(cd "$(dirname "$0")" && pwd)
qemu_img=${QEMU_IMG:-qemu-img}
sock=$work/con.sock
log=$work/console.log

if [ -e "$work/sd3.qcow2" ]; then
	echo "install-sunos414.sh: $work/sd3.qcow2 exists" >&2
	exit 1
fi

# say TEXT PATTERN TIMEOUT: type TEXT (newline = Return) and wait for PATTERN.
# A prompt that never appears stops the install, so no later answer is typed
# into the wrong question; the guest's output is shown for diagnosis.
say() {
	if out=$("$here/console.rb" send "$sock" "$log" "$1" "$2" "$3")
	then
		printf '%s\n' "$out" | tail -n 3
	else
		printf '%s\n' "$out" | tail -n 40 >&2
		echo "install-sunos414.sh: no match for '$2'" >&2
		exit 1
	fi
}
# key TEXT: type TEXT and give the guest a moment, without waiting for a prompt.
key() {
	"$here/console.rb" send "$sock" "$log" "$1" >/dev/null
}
RET='
'

"$qemu_img" create -q -f qcow2 "$work/sd3.qcow2" 2G
"$here/run-sun4m.sh" "$work" SS-5 "$prom" "$cdrom"
"$here/prom-ttya.sh" "$work"

# The CD's munix kernel and the miniroot installer.
say "boot cdrom$RET" 'Enter a 1 or 2: \Z' 600
say "1$RET" 'Enter a 1, 2, or 3: \Z' 300
say "1$RET" 'format> \Z' 120
say "type$RET" 'enter its number\): \Z' 60
say "13$RET" 'format> \Z' 60
say "label$RET" 'continue\? \Z' 60
say "y$RET" 'format> \Z' 120
say "quit$RET" 'Enter a 1 or 2: \Z' 1800     # copies the miniroot to swap
say "1$RET" '\n# \Z' 600                      # reboots into the miniroot

# SunInstall: quick installation, full install, no partitions preserved.
say "suninstall$RET" '>> \Z' 300
say "1$RET" 'Selection => \Z' 300
say "4$RET" '>> \Z' 60
say "vt100$RET" '\[Y/N\] : \Z' 600
say "n$RET" 'none of the above>' 120
key "$RET$RET"                                 # cursor to Full_install
say "x" '\[Y/N\] : \Z' 120
say "y$RET" 'Reboot now\? \[Y/N\] : \Z' 7200
say "y$RET" '\nok \Z' 600

# First boot: the system configuration questions.
say "boot disk$RET" 'press the RETURN key\. \Z' 1200
say "2$RET" 'previous menu\.' 120
say "$RET" 'Help' 120
say "cmfe$RET" 'type x\.' 120
key "$RET$RET$RET$RET$RET$RET$RET"             # cursor to Greenwich Mean Time
say "x" 'type x\.' 120
say "x" 'Help' 120                             # GMT itself
say "1$RET" 'Help' 120                         # accept the current time
say "2$RET" 'correct \(y/n\)' 120             # not on a network
key "y"                                        # the settings are correct
say "$RET" 'Password =>' 300
say "$RET" 'user account\(y/n\)' 300          # empty root password
key "n"                                        # no user account
say "$RET" 'login: \Z' 1800
say "root$RET" '# \Z' 120
say "sync; sync; halt$RET" '\nok \Z' 300
