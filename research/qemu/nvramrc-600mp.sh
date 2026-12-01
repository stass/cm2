# SPDX-License-Identifier: BSD-2-Clause
#
# The firmware NVRAM script for SunOS on QEMU's SPARCserver 600MP model,
# sourced by run-febi-test.sh and run-600mp.sh, which pass it to QEMU as
#
#   -prom-env 'use-nvramrc?=true' -prom-env "nvramrc=$nvramrc_600mp"
#
# It supplies what QEMU's OpenBIOS lacks on this machine, in one line of
# Forth that the firmware runs at power-on:
#
# - A "vme" node under /iommu. SunOS records the first PROM node of that
#   name during autoconfiguration and panics configuring the first VME
#   device without one. Its "reg" property is the two register sets a real
#   4/600 PROM gives the node (NetBSD's sparc vme_machdep.c reads them):
#   VME control registers at PA 0xF_DF01_0000 and interrupt-vector
#   registers at PA 0xF_D000_0000, as (space, address, size) triples
#   <0xf 0xdf010000 0x10  0xf 0xd0000000 0x10>. Inference: the sizes; the
#   control registers occupy 12 bytes and the vector registers 16.
# - A "disk" alias for the disk at SCSI target 3, the boot device OpenBIOS
#   tries. OpenBIOS's devalias command is an empty stub, so the alias is set
#   as a property of /aliases.
#
# The script cannot boot the machine itself: a boot started from it runs
# before the firmware is ready and crashes the boot block. Auto-boot runs
# the "boot-command" variable instead (default "boot"), which run-600mp.sh
# sets with -prom-env for a single-user boot; a later -prom-env for the
# same variable overrides an earlier one.
nvramrc_vme='dev /iommu@f,e0000000 new-device " vme" device-name'
nvramrc_vme="$nvramrc_vme f encode-int df010000 encode-int encode+ 10 encode-int encode+"
nvramrc_vme="$nvramrc_vme f encode-int encode+ d0000000 encode-int encode+"
nvramrc_vme="$nvramrc_vme 10 encode-int encode+ \" reg\" property finish-device device-end"
nvramrc_disk=/iommu@f,e0000000/sbus@f,e0001000/espdma@f,81000/esp@f,80000/sd@3,0
nvramrc_alias="dev /aliases \" $nvramrc_disk\" encode-string \" disk\" property device-end"
nvramrc_600mp="$nvramrc_vme $nvramrc_alias"
