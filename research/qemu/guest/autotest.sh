#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# The guest side of a hands-off run (run-febi-test.sh). Installed in the guest
# as /etc/cmfe-autotest, with /etc/cmopen built from cmopen.c, and started
# at the end of the guest's /etc/rc.local by these lines:
#
#   if [ -f /etc/cmfe-autotest ]; then
#           sh /etc/cmfe-autotest > /dev/console 2>&1
#   fi
#
# It runs the FEBI round-trip test once and powers the machine off, which
# makes QEMU exit and so ends the run.
echo cmfe-autotest: start
/etc/cmopen 1000
echo cmfe-autotest: done
sync; sync
/etc/halt
