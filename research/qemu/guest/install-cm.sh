#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# Build the Thinking Machines CM driver into a SunOS 4.1.4 sun4m kernel.
# Runs inside the guest, as root, from the directory the payload was
# unpacked into (research-methods section 6.2). The payload holds, from the
# driver's ARC612 sys/ tree: suncm/ (cm.c, cm_acct.c and the driver's
# headers), files.cm, cm.config.sun4, MAKEDEV.cm and kern_exit.o.sun4m
# (the sun4-4.1.2 sun4m file), plus conf.c.414cm, 4.1.4's sun/conf.c with
# the driver's two conf.c additions merged in and its character device
# entry at major 110 (4.1.4 uses 105, the driver's 4.1.2 major, for AMD
# 79C30 audio). The steps follow the driver's own installation procedure;
# the stock conf.c and kern_exit.o are kept as *.stock. The kernel is built
# in /sys/sun4m/CMFE, and /dev/MAKEDEV.cm makes the device nodes.
payload=`pwd`
sys=/sys
major=110
set -e
test -d $sys/suncm || mkdir $sys/suncm
(cd $payload/suncm && cp cm.c cmreg.h cmsoft.h cmioctl.h cmacct.h nexus-code.h attach.h cm_acct.c $sys/suncm)
test -h /usr/include/suncm || ln -s $sys/suncm /usr/include/suncm
test -f $sys/sun/conf.c.stock || cp $sys/sun/conf.c $sys/sun/conf.c.stock
cp $payload/conf.c.414cm $sys/sun/conf.c
# files.cm keeps its lines for each architecture under cpp conditionals;
# running it through cpp on the guest keeps the ones for this machine.
if grep "optional cm device-driver" $sys/conf.common/files.cmn >/dev/null; then
	:
else
	cc -E $payload/files.cm | sed -e '/^#/d' -e '/^$/d' >> $sys/conf.common/files.cmn
fi
test -f $sys/sun4m/OBJ/kern_exit.o.stock || cp $sys/sun4m/OBJ/kern_exit.o $sys/sun4m/OBJ/kern_exit.o.stock
cp $payload/kern_exit.o.sun4m $sys/sun4m/OBJ/kern_exit.o
cd $sys/sun4m/conf
sed -e 's/^ident.*GENERIC.*/ident		"CMFE"/' GENERIC > CMFE
cat $payload/cm.config.sun4 >> CMFE
/etc/config CMFE
cd ../CMFE
make
sed -e "s/^cmmajordev=CMMAJOR/cmmajordev=$major/" $payload/MAKEDEV.cm > /dev/MAKEDEV.cm
chmod 755 /dev/MAKEDEV.cm
echo "install-cm: kernel built in $sys/sun4m/CMFE"
