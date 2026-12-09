# cm2 user guide

The Connection Machine CM-2 was a parallel computer built by Thinking
Machines Corporation (TMC): up to 65,536 tiny processors, each with its
own memory, all doing the same thing at the same moment under a
controller called the sequencer, of which a full machine has four
([manual](cm2-manual.md) §1.1, §2.2). You did not log in to the CM-2
itself. You worked on an ordinary workstation, the front end, and your
programs sent the machine its work from there (manual §2). cm2 gives you
both: the CM-2, emulated, and a Sun workstation running SunOS 4.1.4,
Sun's Unix, as its front end, with TMC's own software on it. If you
want to know how the machine works, read [the book](book/), written for
a first-time reader, and then [the reference manual](cm2-manual.md).

This guide takes you from nothing to running programs on the machine.
Type the commands as they are shown; after each one you see what it
should print. The prompt in front of a command tells you where to type
it:

- a command with no prompt goes to your Mac's own Terminal;
- a command after `cmfe#` goes to the emulated workstation, the *guest*
  (your Mac is the *host*);
- a command after `>` goes to *Lisp, running on the guest (section 4.2).

The times given were measured on an Apple M4 Max; a slower computer
takes longer.

## 1. What you need

- **A computer.** An Apple Silicon Mac is the main host, and the paths
  below are those of Homebrew on one. Linux on x86-64 or AArch64 should
  work too, but has not been tested.
- **Tools.** Xcode's command line tools (`xcode-select --install`) and
  a few Homebrew packages:

  ```sh
  brew install ruby meson ninja pkgconf glib pixman libslirp
  ```

  Homebrew does not put its Ruby on your `PATH`; macOS's own Ruby is too
  old. Add it, for example in `~/.zshrc`:

  ```sh
  export PATH="/opt/homebrew/opt/ruby/bin:$PATH"
  ```

  Open a new Terminal window (or run `source ~/.zshrc`); `ruby
  --version` should then print 3.2 or later.
- **Disk space.** About 1 GB for the downloads, 600 MB for each machine
  image you build, and 1.5 GB of room while one is being built.
- **Time.** About five minutes to build each image, plus the downloads
  and the build of cm2-qemu.

## 2. Install

All of section 2 runs in your home directory. Two addresses below are
placeholders: replace `CM2_REPOSITORY_URL` and `CM2_QEMU_REPOSITORY_URL`
with the addresses where cm2 and cm2-qemu are published.

### 2.1 cm2

Get the cm2 source tree, build it and install it in your home
directory:

```sh
cd ~
git clone CM2_REPOSITORY_URL cm2-src
cd cm2-src
make
make install PREFIX=$HOME/cm2
export PATH="$HOME/cm2/bin:$PATH"
cd ~
```

The build takes under a minute, and `make install` ends with
`installed cm2 in /Users/you/cm2`. Put the `export` line in your
`~/.zshrc` too. (Without `PREFIX`, `make install` installs into
`/usr/local`; `make uninstall` with the same `PREFIX` removes it
again.)

### 2.2 cm2-qemu

The workstation runs on cm2-qemu, a patched copy of QEMU, a program
that emulates other computers. It lives in a repository of its own. Get
its `cm2` branch and build it with its own script, which installs it in
a new directory:

```sh
git clone -b cm2 CM2_QEMU_REPOSITORY_URL cm2-qemu
cd cm2-qemu
cm2/build.sh ../cm2-qemu-build ~/cm2-qemu-install
cd ~
```

The script refuses a build or install directory that already exists, so
remove both before you run it again after a failure. Then tell cm2
where cm2-qemu is, here and in your `~/.zshrc`:

```sh
export CM2_QEMU=~/cm2-qemu-install
```

`cm2-launcher` and `cm2-mkimage` also take `-q DIR` instead.

### 2.3 The installation media

cm2 does not ship TMC's software or SunOS. `cm2-fetch` downloads them,
about 840 MB, from the archives that keep them, and checks every file.
Run from your home directory, it puts them in `~/media`, where the
image builds below look for them:

```sh
cd ~
cm2-fetch media
```

It prints a line for each file as it goes, and says so if a file the
build needs is still missing. Run it again after any failure or Ctrl-C:
it checks what is there and fetches only what is missing. When
everything is in place it ends with:

```
nesl.tar.gz: present
nothing to fetch
```

### 2.4 Build a machine image

An image is a disk with SunOS, TMC's software and the examples
installed, set up for one machine size. Build one for the small machine
of 8,192 processors, used in section 3, and one for the full machine of
65,536, used in section 4:

```sh
mkdir -p ~/cm2-images
cm2-mkimage -c cm2-8k -m media -o ~/cm2-images/cm2-8k
cm2-mkimage -c cm2-64k -m media -o ~/cm2-images/cm2-64k
```

Each takes about five minutes. The builder installs SunOS from its CD
image just as a person once did, answering the installer's questions
itself. You see its steps, and at the end what it installed (the CD
image is published under the name of Solaris 1.1.2, Sun's name for the
release that holds SunOS 4.1.4):

```
...
cm2-mkimage: install: done in 187 s
cm2-mkimage: customize: started
cm2-mkimage: customize: done in 59 s
...
cm2-mkimage: installed from solaris112sparc.iso: SunOS 4.1.4
...
```

The other machines are `cm2-16k`, `cm2-32k` and `cm2-8k-wtl3132` (the
8K machine with floating-point chips).

## 3. First boot

```sh
cm2-launcher run -i -c cm2-8k -g ~/cm2-images/cm2-8k
```

`-c cm2-8k` names the machine, which must be the one the image was
built for; `-g` names the image; `-i` puts the workstation's console in
your terminal. The firmware starts, SunOS boots, and after a few
seconds you are asked to log in. `cmfe` is the workstation's name; log
in as `root`, with no password, and you get root's C shell. When you
are done, shut the workstation down with `halt`:

```
qemu-system-sparc: warning: nic lance.0 has no peer
...
SunOS Release 4.1.4 (CMFE) #1: Thu Jun 1 12:59:34 GMT 1995
...
cmfe login: root
...
cmfe# halt
...
syncing file systems... done
Halted
```

The warning only says that the network is off; section 4 turns it on.
The workstation believes it is 1995. After `halt` the machine powers off
and `cm2-launcher` returns you to your own shell. If the guest ever
stops answering, type Ctrl-A and then `x`: that pulls the plug at once.
(In a run with a session, below, try `halt` first: a pulled plug can
lose the guest's latest changes.)

Each run starts from the image as it was built, and whatever you change
in the guest is gone when the run ends. To keep your files from one run
to the next, give the run a session directory with `-S`. The first run
makes the session from the image; later runs need only `-S`:

```sh
cm2-launcher run -i -c cm2-8k -g ~/cm2-images/cm2-8k -S ~/cm2-session
cm2-launcher run -i -c cm2-8k -S ~/cm2-session
```

## 4. Things to try

The rest of this guide uses the full machine. Halt the 8K run first if
it is still going. Start the full machine with two extras: `-P 0` shows
the front panel in your browser, on a free port that the launcher
picks, and `-N` connects the guest's network, for X programs. Then log
in as `root`:

```sh
cm2-launcher run -i -P 0 -N -c cm2-64k -g ~/cm2-images/cm2-64k
```

```
cm2-launcher: panel at http://127.0.0.1:52367/.../
cm2-launcher: guest network attached: the guest reaches this host's loopback interface at 10.0.2.2
```

The demos below run in this order in one run, and take about 15
minutes in all. Keep the four-sequencer demo (section 4.8) for last;
section 4.8 says why.

### 4.1 The front panel

The real machine was a black cube about 1.5 m on a side, made of eight
smaller cubes, with one red light for each processor chip: 4,096 on the
full machine, on its front and back (manual §11.4 and appendix A). Open
the address that `cm2-launcher` printed after "panel at" in your
browser, and keep it open while you try the demos. You see the cabinet,
its lights showing what the processors are doing. Drag to walk around
it, and use the wheel to come closer.

- Each small cube has one face of lights: four at the front and four at
  the back. Which lights sat in which cube is partly cm2's best guess
  (manual §22). At first they are all dark; they come on as programs
  take hold of the machine (section 4.2).
- The large number at the top is the effective clock: how fast the
  emulated machine is running, given in the units of the real machine's
  7 MHz clock (manual §9.1). 7.00 MHz would be the speed of a real CM-2.
  While the machine computes hard the number is lower: about 0.6 MHz at
  the heaviest moments. While it waits for the workstation, cm2 skips
  the waiting, so the number is far higher than real time: about 140 MHz
  at the `cmfe#` prompt after boot, and about 100 MHz later on. To hold
  the machine to real time, add `-R` to the launcher.

### 4.2 *Lisp on one sequencer

*Lisp is Common Lisp with parallel variables (manual §20). Start TMC's
time-sharing *Lisp:

```
cmfe# starlisp-ts
```

Within a few seconds it prints its banners and waits at a `>` prompt.
Type each form below; under it is what it prints.

A program must *attach* processors before it can use them: take hold of
them for itself. The full machine has four sequencers of 16,384
processors each, and you can attach one of them alone (manual §3.2).
`(cm:attach)` does that and prints how many processors you now hold:

```lisp
> (*lisp)
Default package is now *LISP.
> (cm:attach)
16384
:SINGLE-USER
```

Now *cold boot* them: load the sequencer's microcode, the program
that tells it how to carry out each instruction, and clear the
processors' memory (manual §16.4); it takes about
half a minute:

```lisp
> (*cold-boot)

;;; Loading microcode entrypoints hash table for CM2 ...
;;; Microcode entrypoints set for CM2.
16384
(128 128)
```

The processors are now laid out as a grid of 128 by 128. On the front
panel, two faces at the back light up: the quarter of the machine that
this sequencer drives. Ask every processor for its address and add them
all up (0 + 1 + ... + 16,383):

```lisp
> (*sum (self-address!!))
134209536
```

Then load TMC's cellular automaton example, set up its `9life` rule with
each cell's eight neighbours (`:moore`), and run 50 steps. `setup` and
`run` each print a corner of the grid, one digit for each cell's state:

```lisp
> (load "/cm/starlisp/interpreter/f6101/cellular-automata-example.lisp")
;;; Loading source file "cm/starlisp/interpreter/f6101/cellular-automata-example.lisp"
...
> (setup 9life :moore)
...
> (run 50)

     DIMENSION 0 (X)  ----->

0 0 0 1 1 1 1 1
0 6 2 2 1 2 1 1
0 0 0 0 0 0 0 5
0 0 0 0 0 0 0 0
0 0 0 0 0 0 3 8
> (lcl:quit)
cmfe#
```

`(lcl:quit)` leaves *Lisp.

### 4.3 Paris from C

Paris is the machine's instruction set, offered to C programs as a
library (manual §19.1). TMC's C examples for it are in
`/usr/cm/examples/cparis`. Build the first example of TMC's Paris
programming guide, which adds 2 and 3 in every processor:

```
cmfe# cd /usr/tmp
cmfe# cp /usr/cm/examples/cparis/programming-guide/text-examples/add-parallel-constants.c .
cmfe# cc -o add add-parallel-constants.c -lparis -lm
ld: /usr/local/lib/libparis.sa.6104.0: warning: table of contents for archive is out of date; rerun ranlib(1)
```

The warning is harmless. `cmattach` attaches a sequencer, cold boots it,
runs the program and lets go again (manual §16.3). It takes about 20
seconds, most of it the cold boot:

```
cmfe# cmattach ./add
Attached to CM2EMU, a CM2 on interface 0
cold booting...
Attached to 16384 CM2 processors on sequencer 3, microcode version 6104
64K of memory with no floating point. Paris safety is off.

The sum in processor 0 is 5

The sum of all the sums is 81920.
Detaching... done.
```

Each of the 16,384 processors holds 5, so the total is 81,920.

### 4.4 C*

C* is C with parallel data (manual §20); its compiler is `cs`. TMC's
examples are in `/home/cs/examples`. A C* program needs no `cmattach`:
run directly, it attaches the machine, cold boots it, runs and lets go
by itself (manual §16.3). The maze example finds the shortest path
through a maze of 128 by 128 squares, in about half a minute:

```
cmfe# cs -o maze /home/cs/examples/maze.cs
cmfe# ./maze < /home/cs/examples/themaze

******************************************************************************
* Attached to "CM2EMU" Sequencer 3
******************************************************************************
*..................................
**.................................
.**................................
..*******..........................
.... ...***************............
.... .................*............
....    ..............*............
....... ...********...*............
...
```

The stars mark the path, the blanks are walls, and every line goes on
to the right edge, 128 squares across.

### 4.5 Debugging with Prism

Prism is TMC's debugger. Compile with `-g`, and start Prism in its
command mode, `-C`, which needs no X display. Its `run` command runs the
program, here TMC's prime sieve, which prints the 1,900 primes below
16,384 in about a minute and a half:

```
cmfe# cs -g -o primes /home/cs/examples/primes.cs
cmfe# prism -C ./primes
Welcome to Prism, Version 1.2.
Type 'help' for help.
reading symbolic information from /var/tmp/./primes...
(prism) run
Running: /var/tmp/./primes
...
Finding primes...
The next prime number is 2
The next prime number is 3
...
The next prime number is 16381
program exited with 1
(prism) quit
cmfe#
```

The program never sets an exit status, so the 1 means nothing. (On
SunOS, `/usr/tmp` is another name for `/var/tmp`.)

### 4.6 Pictures on your screen

TMC's graphical programs draw on an X display, and through `-N` the
guest reaches one on your Mac, XQuartz. Set it up once, on the Mac:

1. `brew install --cask xquartz`, and start XQuartz.
2. In XQuartz's Settings, Security, turn on "Allow connections from
   network clients", and restart XQuartz.
3. In XQuartz's xterm, run `xhost +127.0.0.1`. XQuartz forgets this
   when it quits, so run it again after each start.

[README.md](../README.md#the-guest-network-and-x) gives the details,
and tells you what else can reach your X display, and what the guest
can reach on your Mac, while this is on. In short, any program on your
Mac can then draw on XQuartz, so turn "Allow connections from network
clients" off again when you are done.

Then build TMC's Julia set example, point it at your display (`host` is
your Mac, seen from the guest), and run it. At its menu, type `D` and
Return. The line about framebuffers is expected: the machine has no
display of its own.

```
cmfe# cs -o julia /home/cs/examples/julia.cs -lcmsr-cs -lX11
cmfe# setenv DISPLAY host:0
cmfe# ./julia
...
    Available Display Menu
(No framebuffers are accessible from this sequencer.)
 D   The X display `host:0'
 X   Any X window display

Choose a display (`D' or `X'): D
Type return to quit
```

After about five minutes a window of 512 by 512 pixels shows the
fractal. Press Return in the terminal to end the program.

### 4.7 More programs

`/home/examples` holds programs written for the CM-2 and for TMC's
CM-5, as their authors published them:

- `anu-cstar`: exercises from a C* course at the Australian National
  University;
- `uic-primes`: a C* prime sieve from the University of Illinois at
  Chicago, written for the CM-5;
- `paragenesis`: PARAGENESIS, a genetic algorithm in C*;
- `starsim`: TMC's *Lisp simulator, and TMC's guide to time-sharing
  *Lisp, the `starlisp-ts` of section 4.2;
- `starlisp-tutorial`: a *Lisp tutorial from the Australian National
  University;
- `nesl`: the NESL language, which does not run as published on the
  image ([TODO.md](../TODO.md) says how far it gets).

C* source files must end in `.cs`, so copy one before you compile it.
ANU's first exercise prints a total and then a histogram of 1,023 lines,
in about two and a half minutes:

```
cmfe# cp /home/examples/anu-cstar/EX1.CSTAR ex1.cs
cmfe# cs -o ex1 ex1.cs
cmfe# ./ex1
...
Total = 133955584, maximum = 1022, minimum = 0
The coordinates of the min value are 0 0
The coordinates of the max value are 511 511
0    1
1    2
2    3
...
```

[README.md](../README.md#building-an-image) says how to build and run
the others.

### 4.8 The whole machine: four sequencers

Now attach all four sequencers, *ganged*: working as one sequencer, so
that you hold one machine of 65,536 processors (manual §3.2), from a
fresh *Lisp:

```lisp
cmfe# starlisp-ts
...
> (*lisp)
Default package is now *LISP.
> (cm:attach :64kp)
65536
:SINGLE-USER
> (*cold-boot)

;;; Loading microcode entrypoints hash table for CM2 ...
;;; Microcode entrypoints set for CM2.
65536
(256 256)
> (*sum (self-address!!))
2147450880
```

The cold boot takes about 45 seconds. When it ends, the lights on all
eight faces of the panel come on.

Keep this demo for last. Once *Lisp lets go of the four sequencers, by
`(cm:detach)` or `(lcl:quit)`, the emulated machine keeps cm2 busy, and
the workstation, which waits for it, becomes about a hundred times
slower: even `halt` can take several minutes ("after *Lisp lets go of
the 64K gang" in [TODO.md](../TODO.md)). Since this run's changes are
thrown away anyway, leave *Lisp and then, at the `cmfe#` prompt, end the
run at once with Ctrl-A and then `x`:

```
> (lcl:quit)
cmfe# QEMU: Terminated
```

You are back at your Mac's prompt.

## 5. When something goes wrong

**`cm2-mkimage: -m .../media lacks the inputs the build needs`**, with a
list of files. Run `cm2-fetch media` (the message names `cm2-fetch -b`,
which fetches only the files the build needs), then build again.

**`no cm2-qemu installation: give -q or set CM2_QEMU`**. Set `CM2_QEMU`
to your cm2-qemu installation (section 2.2).

**`cm2-mkimage: its files are in
/Users/you/cm2-images/cm2-8k.failed.Y1shYx`**. A build that fails, or
that you stop with Ctrl-C, keeps its work there so you can read its
logs. Remove the directory when you are done with it, and build again.

**An image build prints nothing for more than half an hour.** Each step
took less than four minutes in our runs. A build has been seen to hang
in its kernel build ("a `cm2-mkimage` build hung once in its kernel
build" in [TODO.md](../TODO.md)): stop it with Ctrl-C and build again.

**`cm2-launcher: needs Ruby 3.2 or later (this is 2.6.10)`**. Your
shell found macOS's Ruby; put Homebrew's first on your `PATH` (section
1).

**`cm2-launcher: QEMU waits for a console client on .../console.sock`**,
and nothing else happens. You left out `-i`, so the console went to a
socket instead of your terminal. Press Ctrl-C and start again with `-i`.

**The workstation is suddenly very slow**, after the four-sequencer
demo. See section 4.8: end the run with Ctrl-A and then `x`, and start
a new one.

**`julia` stops at its menu, or says it cannot open the display.** The
run lacks `-N`, or XQuartz does not accept the guest's connection; go
through the X setup in [README.md](../README.md#the-guest-network-and-x)
again, including `xhost +127.0.0.1` after every start of XQuartz.

**`image ... was built for guest files with hash ..., but the launcher
configuration generates ...; rebuild the image with cm2-mkimage for this
configuration`**. Each image is made for one machine: boot it with the
`-c` it was built with, or build another image for the other machine
(section 2.4).

**`... is too long a name: the runs' socket paths would pass the
103-byte limit`**. Choose a shorter image directory.

## 6. Where next

- [README.md](../README.md): every tool, the media, the X setup in
  detail, and how time works in cm2.
- [The book](book/): the machine explained for a first-time reader. To
  read it as web pages, run `tools/book/build-book.rb --no-render` in
  `~/cm2-src` and open `build/book/index.html` there.
- [The reference manual](cm2-manual.md): how the CM-2 works, with a
  source for every statement.
- [TODO.md](../TODO.md): known problems and planned work.
