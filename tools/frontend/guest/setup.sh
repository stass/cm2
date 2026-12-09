#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
#
# setup.sh: install the CM software on a fresh SunOS 4.1.4 installation.
# cm2-mkimage's customize step runs it in the guest, as root, from
# multi-user mode, in the payload directory it extracted from the
# exchange disk (design-frontend.md section 6.9; the payload's layout is
# in tools/frontend/lib/cm2fe/payload.rb). It reimplements the driver
# kit's installation (research-methods section 6.2; research survey
# sections 10 and 11) and the layout of TMC's runtime installer, in our
# own words; Thinking Machines' installer scripts are not run.
#
# SunOS 4.1.4's /bin/sh is a Bourne shell: no $(...), no local, functions
# as name() only, and grep without \| (egrep has |).
#
# usage: sh setup.sh runtime bands log
#
#   runtime  where the runtime tree goes: the path the generated base
#            system configuration names (cm2fe/guest_config.rb)
#   bands    where the Lisp bands go: the directory its BANDS-DIR names
#   log      the setup log, which cm2-mkimage copies out afterwards
#
# Everything the steps print goes to the log; each step's name and a
# failure also go to the console. Each step checks its result, and a
# failed check stops the script with status 1. sync runs after each step.

if [ $# -ne 3 ]; then
	echo "usage: sh setup.sh runtime bands log" >&2
	exit 1
fi
payload=`pwd`
runtime=$1
bands=$2
log=$3
# Where TMC's /cm tree and its examples go, on /home, the file system
# with room for them; /cm and /usr/cm/examples, where TMC's installer
# puts them [IG61 p. 42], link to them.
cmtree=/home/cm
examples=/home/cm-examples
sys=/sys
# The driver's major number: its entry is the character-device table's
# index 110 (research survey section 10).
major=110
# The programs the steps run are in these directories; chown is in
# /usr/etc.
PATH=/bin:/usr/bin:/usr/ucb:/usr/etc:/etc
export PATH

exec 3>&1
exec >$log 2>&1

# Where the optional packages go when the payload holds them, on /home
# too: C*, CM Graphics' runtime under the name its tape gives it, and
# Prism; Prism's X library directory; and the third-party programs. The
# builder writes them into package-dirs from the values it fills the C*
# and Prism drivers with (cm2fe/payload.rb's package_dirs), so the two
# cannot differ.
read cstar graphics prism prism_x_dir third_party <package-dirs
test -n "$third_party" || { echo "setup.sh: no package-dirs" >&3; exit 1; }

say() {
	echo "setup.sh: $*"
	echo "setup.sh: $*" >&3
}

fail() {
	say "failed: $*"
	sync
	exit 1
}

step() {
	sync
	say "step $*"
}

# The sum(1) of file, its checksum and 512-byte block count, must be
# expected.
check_sum() {
	actual=`sum $1 | awk '{ print $1, $2 }'`
	test "$actual" = "$2" || fail "$1: sum $actual, not $2"
}

# Replace the line stock of file, which must be its only line equal to
# stock, with the line edited; the file keeps its owner and mode.
# fgrep -x and awk's == compare whole lines as strings, so no character
# of stock is a pattern; awk takes the two lines as assignments after
# its program, as the old awk has no -v.
replace_line() {
	count=`fgrep -x -c "$2" $1`
	test "$count" = 1 || fail "$1: $count lines are \"$2\", not 1"
	awk '$0 == stock { print edited; next } { print }' \
	    stock="$2" edited="$3" $1 >replaced || fail "cannot edit $1"
	cp replaced $1 || fail "cannot write $1"
	count=`fgrep -x -c "$3" $1`
	test "$count" = 1 || fail "$1: the edit left $count lines \"$3\""
}

# Link every file of directory from into directory to, under its own name.
link_each() {
	for file in $1/*; do
		ln -s $file $2/`basename $file` || fail "cannot link $file into $2"
	done
}

# 1. The files the procedure changes or reads must be SunOS 4.1.4's, as
# measured on an installation from the pinned CD; this catches a wrong
# disk. sum prints the checksum and the size in 1,024-byte blocks.
step "1: check the SunOS 4.1.4 kernel kit"
check_sum $sys/sun/conf.c "42253 30"
check_sum $sys/conf.common/files.cmn "29825 9"
check_sum $sys/sun4m/OBJ/kern_exit.o "21983 8"
check_sum $sys/sun4m/conf/GENERIC "03797 15"
test -f /vmunix.generic &&
    fail "/vmunix.generic exists: not a fresh installation"
for dir in $runtime $bands $cmtree $examples /cm /usr/cm $cstar $graphics \
    $prism $prism_x_dir /usr/include/X11 /usr/include/tiff; do
	test -d $dir && fail "$dir exists: not a fresh installation"
done

# 2. The driver: its source and headers in $sys/suncm, which the kernel
# build and /usr/include/suncm reach; its files.cm entries, run through
# the C preprocessor, which keeps the sun lines, appended to files.cmn;
# its two additions to conf.c; and its kern_exit.o for sun4m. conf.c and
# kern_exit.o are kept as *.stock.
step "2: install the driver into the kernel tree"
mkdir $sys/suncm || fail "cannot make $sys/suncm"
(cd kit && cp cm.c cmreg.h cmsoft.h cmioctl.h cmacct.h nexus-code.h \
    attach.h cm_acct.c $sys/suncm) || fail "cannot copy the driver"
ln -s $sys/suncm /usr/include/suncm || fail "cannot link /usr/include/suncm"
cc -E kit/files.cm >files.cm.out || fail "cc -E files.cm failed"
sed -e '/^#/d' -e '/^$/d' files.cm.out >>$sys/conf.common/files.cmn ||
    fail "cannot add the driver to files.cmn"
check_sum $sys/conf.common/files.cmn "03524 9"

# The declarations go before the "extern int seltrue();" that comes
# just before the character-device table, followed by two empty lines;
# the entry goes before the "};" that closes the table. The result is
# the merged conf.c the research kernel was built from (research survey
# section 10), whose sum is checked. Each entry of the table is five
# lines with its index in a comment on the second, so the driver's
# entry, index 110, must come five lines after 4.1.4's last, index 109.
cp $sys/sun/conf.c $sys/sun/conf.c.stock || fail "cannot keep conf.c"
cp conf-declarations declarations || fail "cannot copy the declarations"
echo "" >>declarations
echo "" >>declarations
ed - $sys/sun/conf.c <<EOF
/^struct cdevsw/
/^};/-1r conf-cdevsw-entry
/^extern int seltrue();/-1r declarations
w
q
EOF
check_sum $sys/sun/conf.c "58969 30"
index109=`grep -n '/\*109\*/' $sys/sun/conf.c | sed -e 's/:.*//'`
index110=`grep -n '/\*110\*/' $sys/sun/conf.c | sed -e 's/:.*//'`
test "`expr $index110 - $index109`" = 5 ||
    fail "the driver's entry does not follow entry 109 of conf.c"

cp $sys/sun4m/OBJ/kern_exit.o $sys/sun4m/OBJ/kern_exit.o.stock ||
    fail "cannot keep kern_exit.o"
cp kit/kern_exit.o.sun4m $sys/sun4m/OBJ/kern_exit.o ||
    fail "cannot install kern_exit.o"

# 3. Kernel configuration CMFE: GENERIC under its own name, with the
# System V IPC options the driver kit's installer adds when they are
# missing [ARC611 install/install-sun4-driver], which GENERIC has, and
# the generated device cm lines; then config and make.
step "3: configure and build kernel CMFE"
cd $sys/sun4m/conf || fail "no $sys/sun4m/conf"
sed -e 's/^ident.*GENERIC.*/ident		"CMFE"/' GENERIC >CMFE ||
    fail "cannot write CMFE"
for option in IPCSHMEM IPCSEMAPHORE IPCMESSAGE; do
	grep "^option.*$option" CMFE >/dev/null || echo "options $option" >>CMFE
done
cat $payload/config/kernel-config >>CMFE ||
    fail "cannot add the device cm lines"
grep '^ident.*"CMFE"' CMFE >/dev/null || fail "CMFE has no ident CMFE"
/etc/config CMFE || fail "config CMFE failed"
cd $sys/sun4m/CMFE || fail "config made no $sys/sun4m/CMFE"
make || fail "the kernel did not build"
test -f vmunix || fail "make left no vmunix"
cd $payload

# 4. The built kernel boots from now on; the stock one stays.
step "4: install the kernel"
mv /vmunix /vmunix.generic || fail "cannot keep /vmunix"
cp $sys/sun4m/CMFE/vmunix /vmunix || fail "cannot install /vmunix"

# 5. The device nodes, major 110, for each configured unit. The kit's
# MAKEDEV.cm leaves the major as a placeholder on its cmmajordev line for
# the installer to fill in [ARC612 sys/MAKEDEV.cm; ARC611
# install/install-sun4-driver].
step "5: make the device nodes"
sed -e "s/^cmmajordev=CMMAJOR/cmmajordev=$major/" kit/MAKEDEV.cm \
    >/dev/MAKEDEV.cm || fail "cannot write /dev/MAKEDEV.cm"
chmod 755 /dev/MAKEDEV.cm
for unit in `cat config/units`; do
	(cd /dev && sh MAKEDEV.cm $unit) || fail "MAKEDEV.cm $unit failed"
done
test -c /dev/cm || fail "MAKEDEV.cm made no /dev/cm"

# 6. The runtime tree, with the base members already in it, moved into
# place on /home, the file system with room for it, without a copy; its
# links; TMC's /cm tree, its examples and the Lisp bands, likewise; and
# the configuration. The Bourne shell runs a loop whose input is
# redirected in a subshell, where fail ends only the loop; "|| exit 1"
# after such a loop ends the script.
step "6: install the runtime, the /cm tree, the examples and the bands"
mv $payload/cm-runtime-6104 $runtime || fail "cannot move the runtime"

# The archives' tables of contents are older than the files, which tar
# dated at extraction; with such a table ld warns that it is out of
# date and leaves the Paris library's symbols undefined. TMC's installer
# touches each table with ranlib -t after it copies the library [ARC611
# install/install-cm-bss]; so does this.
for lib in $runtime/lib.sun4/*.a; do
	ranlib -t $lib || fail "ranlib -t $lib failed"
done

# The layout TMC's runtime installer gives a CM-2 front end, made of
# symbolic links into the tree as its "link" choice makes them [ARC611
# install/install-cm-bss]: the user programs in /usr/local/bin, the
# system programs in /usr/local/etc, the libraries in /usr/local/lib
# under the installer's versioned names with the unversioned names
# linked to them, the headers as /usr/include/cm, and the manual pages
# under /usr/local/man. The 6.1.1 tree already names some libraries with
# their version and others without it, so each library keeps its own
# name and the other name links to it. NQS, which the image does not
# run, is left out.
for dir in /usr/local/bin /usr/local/etc /usr/local/lib /usr/local/man \
    /usr/local/man/man1 /usr/local/man/man8; do
	test -d $dir || mkdir -p $dir || fail "cannot make $dir"
done
link_each $runtime/bin.sun4 /usr/local/bin
link_each $runtime/etc.sun4 /usr/local/etc
link_each $runtime/lib.sun4 /usr/local/lib
while read name target; do
	ln -s $target /usr/local/lib/$name || fail "cannot link $name"
done <<EOF || exit 1
libparis.a libparis2-6104.a
libparis2.a libparis2-6104.a
libparis-pg.a libparis2-6104-pg.a
libparis2-pg.a libparis2-6104-pg.a
libckpt-6104.a libckpt.a
libckpt-6104-pg.a libckpt-pg.a
libcmfe-6104.a libcmfe.a
libcmfe-6104-pg.a libcmfe-pg.a
libtoolkit-6104.a libtoolkit.a
libtoolkit-6104-pg.a libtoolkit-pg.a
libparisfort.a libparisfort-6104.a
libparisfort-pg.a libparisfort-6104-pg.a
libcmfs.a libcmfs-6104.a
libcmfs-pg.a libcmfs-6104-pg.a
EOF
ln -s $runtime/include /usr/include/cm || fail "cannot link /usr/include/cm"
for product in CMFS CMOST PARIS; do
	ln -s $runtime/man/$product /usr/local/man/$product ||
	    fail "cannot link the $product manual pages"
done
link_each $runtime/man/CMOST/man1 /usr/local/man/man1
link_each $runtime/man/CMOST/man8 /usr/local/man/man8

# TMC's /cm tree, its examples and the Lisp bands, each moved into place
# on /home like the runtime tree. /cm and /usr/cm/examples, the paths
# TMC's installer gives the first two [IG61 p. 42], link to them: the
# bands read their machine description from /cm/configuration [IG61
# p. 8]. Each band is linked into /usr/local/bin under its own name, so
# that a user starts *Lisp as starlisp-ts.
mv $payload/cm $cmtree || fail "cannot move the /cm tree"
ln -s $cmtree /cm || fail "cannot link /cm"
mv $payload/cm-examples $examples || fail "cannot move the examples"
mkdir /usr/cm || fail "cannot make /usr/cm"
ln -s $examples /usr/cm/examples || fail "cannot link /usr/cm/examples"
mv $payload/cm-bands $bands || fail "cannot move the Lisp bands"
link_each $bands /usr/local/bin

# The generated base system configuration under its versioned name, with
# the unversioned name linked to it; the machine description; and its
# compiled form, which the runtime's own cm-update-config writes to
# /usr/spool/cm (research survey section 11).
cp config/cm-base-system-config-6104 /etc/cm-base-system-config-6104 ||
    fail "cannot install the base system configuration"
chmod 755 /etc/cm-base-system-config-6104
ln -s /etc/cm-base-system-config-6104 /etc/cm-base-system-config ||
    fail "cannot link /etc/cm-base-system-config"
mkdir -p /cm/configuration /usr/spool/cm ||
    fail "cannot make /cm/configuration"
cp config/configuration.lisp /cm/configuration/configuration.lisp ||
    fail "cannot install the machine description"
chmod 644 /cm/configuration/configuration.lisp
$runtime/etc.sun4/cm-update-config || fail "cm-update-config failed"
test -f /usr/spool/cm/configuration.bin || fail "no compiled configuration"

# 7. The optional packages the payload holds, each moved into place on
# /home and given the links its own installer makes, or the image's
# equivalent of them (design-frontend.md section 6.9). TMC's installers
# are not run.
step "7: install the optional packages"
trees="$runtime $cmtree $examples $bands"
if [ -d $payload/cs ] || [ -d $payload/prism ]; then
	mkdir /usr/cm/doc || fail "cannot make /usr/cm/doc"
fi
test -d /usr/local/man/manl || mkdir /usr/local/man/manl ||
    fail "cannot make /usr/local/man/manl"

# C*: its installer links the run-time libraries' unversioned names to
# the versioned ones and runs ranlib on them [cstar603 database 6.0.3];
# the contributed libraries get the same. The header file's links are
# made as its tape holds them, but that stdlib.h.orig is an empty file
# when /usr/include/stdlib.h does not exist, as the installer makes it.
# The driver cs is linked into /usr/local/bin, the simulator's Paris
# library, which cs -sim links from the Paris libraries' directory, into
# /usr/local/lib, the manual pages into /usr/local/man/manl and the notes
# into /usr/cm/doc, where the installer puts them.
if [ -d $payload/cs ]; then
	mv $payload/cs $cstar || fail "cannot move C*"
	trees="$trees $cstar"
	for lib in `find $cstar -name '*.a' -print`; do
		ranlib $lib || fail "ranlib $lib failed"
	done
	for lib in libcsrt libcsrt-pg libcsrt-cmpg; do
		ln -s $lib-6_0_3.a $cstar/lib/$lib.a || fail "cannot link $lib.a"
	done
	while read path target; do
		ln -s $target $cstar/include/$path || fail "cannot link $path"
	done <cs-header-links || exit 1
	if [ ! -f /usr/include/stdlib.h ]; then
		orig=$cstar/include/cs/6.0.3/stdlib.h.orig
		rm $orig || fail "cannot remove the link $orig"
		touch $orig || fail "cannot make $orig"
	fi
	ln -s $cstar/bin/cs /usr/local/bin/cs || fail "cannot link cs"
	ln -s $cstar/contrib/cs-contrib/simulator/libparis2sim.a \
	    /usr/local/lib/libparis2sim.a || fail "cannot link libparis2sim.a"
	link_each $cstar/man /usr/local/man/manl
	link_each $cstar/doc /usr/cm/doc
fi

# CM Graphics: its installer, given the tape's directory, runs ranlib -t
# on the libraries and links them into the library directory under
# versioned names, with the unversioned names linked to those, and the
# programs into the programs' directory; it puts the X and TIFF headers
# in X11/ and tiff/ beside cm/ [graphics20 install-cmsr-rts]. Here those
# directories are /usr/local/lib, /usr/local/bin and /usr/include, and
# the tree is linked from the installer's default, /usr/cm.
if [ -d $payload/cm-viz-rts-2005 ]; then
	mv $payload/cm-viz-rts-2005 $graphics || fail "cannot move CM Graphics"
	trees="$trees $graphics"
	ln -s $graphics /usr/cm/cm-viz-rts-2005 ||
	    fail "cannot link /usr/cm/cm-viz-rts-2005"
	for lib in $graphics/lib.sun4/*.a; do
		ranlib -t $lib || fail "ranlib -t $lib failed"
	done
	while read name target; do
		ln -s $target /usr/local/lib/$name || fail "cannot link $name"
	done <<EOF || exit 1
libcmsr-2005.a $graphics/lib.sun4/libcmsr.a
libcmsr-cs-2005.a $graphics/lib.sun4/libcmsr-cs.a
libcmsr.a libcmsr-2005.a
libcmsr-cs.a libcmsr-cs-2005.a
libX11.a $graphics/lib.sun4/libX11.a
libtiff-2.4.a $graphics/lib.sun4/libtiff.a
libtiff.a libtiff-2.4.a
EOF
	link_each $graphics/bin.sun4 /usr/local/bin
	link_each $graphics/man /usr/local/man/manl
	for dir in X11 tiff; do
		ln -s $graphics/include/$dir /usr/include/$dir ||
		    fail "cannot link /usr/include/$dir"
	done
fi

# Prism: its installer links the libraries' unversioned names to the
# versioned ones and runs ranlib -t on them, and adds its XKeysymDB to
# that of the X library directory, the driver's X_DIR, $prism_x_dir
# [prism12 database 1.2]. Its "soft links" choice links
# the driver, the libraries and the manual page into /usr/local; the
# notes go to /usr/cm/doc. The installer also builds util/verify from the
# shipped verify.o and the Paris library, which cannot be done here
# (design-frontend.md section 6.9).
if [ -d $payload/prism ]; then
	mv $payload/prism $prism || fail "cannot move Prism"
	trees="$trees $prism"
	for lib in libprism2 libprism_sim; do
		ln -s $lib-1_2.a $prism/lib/$lib.a || fail "cannot link $lib.a"
		ranlib -t $prism/lib/$lib-1_2.a || fail "ranlib -t $lib failed"
		ln -s $prism/lib/$lib.a /usr/local/lib/$lib.a ||
		    fail "cannot link $lib.a into /usr/local/lib"
	done
	mkdir -p $prism_x_dir || fail "cannot make $prism_x_dir"
	ln -s $prism/prism_dir1.2/XKeysymDB $prism_x_dir/XKeysymDB ||
	    fail "cannot link XKeysymDB"
	ln -s $prism/bin/prism /usr/local/bin/prism || fail "cannot link prism"
	ln -s $prism/man/prism.1 /usr/local/man/man1/prism.1 ||
	    fail "cannot link prism.1"
	link_each $prism/doc /usr/cm/doc
fi

# The third-party programs, as their authors published them; nothing is
# built or linked.
if [ -d $payload/examples ]; then
	mv $payload/examples $third_party || fail "cannot move the examples"
	trees="$trees $third_party"
fi

# 8. Owner and modes. SunOS's tar gives every directory it extracts mode
# 2777 (research survey section 12), so each directory of the trees gets
# 0755; the files kept the exchange disk's 0755 or 0644, and the base
# members get the recipe's modes.
step "8: set owner and modes"
for tree in $trees; do
	chown -R root $tree || fail "cannot give $tree to root"
	find $tree -type d -exec chmod 755 {} \; ||
	    fail "cannot set the directory modes of $tree"
done
while read mode path; do
	chmod $mode $runtime/$path || fail "cannot set the mode of $path"
done <base-modes || exit 1

# 9. The guest network's files (design-frontend.md section 6.14): le0
# alone, under the configured host name, with its hosts and netmask.
step "9: configure the network"
rm -f /etc/hostname.*
cp config/hostname /etc/hostname.le0 || fail "cannot write /etc/hostname.le0"
cp config/hosts /etc/hosts || fail "cannot write /etc/hosts"
cp config/netmasks /etc/netmasks || fail "cannot write /etc/netmasks"
chown root /etc/hostname.le0 /etc/hosts /etc/netmasks
chmod 644 /etc/hostname.le0 /etc/hosts /etc/netmasks
test "`ls /etc/hostname.*`" = /etc/hostname.le0 ||
    fail "an interface other than le0 is configured"

# 10. The search path: /usr/local/bin, where the CM programs are linked,
# joins the path that root's login files set, csh's /.cshrc and sh's
# /.profile, before the current directory ".", and the path of
# /usr/lib/Cshrc, SunOS's sample .cshrc for new accounts, after its
# /usr/local (design-frontend.md section 6.9). Each edit replaces the
# stock line, which must be the only such line of its file.
step "10: put /usr/local/bin on the search paths"
replace_line /.cshrc 'set path=(/bin /usr/bin /usr/ucb /etc /usr/etc .)' \
    'set path=(/bin /usr/bin /usr/ucb /etc /usr/etc /usr/local/bin .)'
replace_line /.profile 'PATH=/bin:/usr/bin:/usr/ucb:/etc:/usr/etc:/usr/etc/install:.' \
    'PATH=/bin:/usr/bin:/usr/ucb:/etc:/usr/etc:/usr/etc/install:/usr/local/bin:.'
replace_line /usr/lib/Cshrc \
    'set path = (. ~ $lpath ~/bin /usr/local /usr/ucb /usr/bin /usr/etc)' \
    'set path = (. ~ $lpath ~/bin /usr/local /usr/local/bin /usr/ucb /usr/bin /usr/etc)'

# 11. The payload goes; the log stays for cm2-mkimage to copy out.
step "11: remove the payload"
cd /
rm -rf $payload || fail "cannot remove the payload"
sync
say "done"
exit 0
