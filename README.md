# cm2

cm2 is a software model of the Thinking Machines CM-2 that runs Thinking
Machines' own microcode and front-end software on a modern host. It is
written in C17, with tools and tests in C, POSIX `sh` and Ruby.

What the machine was and how it works, with sources, is in the
[reference manual](docs/cm2-manual.md); the architecture of the emulator is
[docs/design.md](docs/design.md), and the staged roadmap, with what each
stage delivers, is [docs/plan.md](docs/plan.md).

## Building and testing

Apple Silicon macOS is the primary host. You need clang, GNU make 3.81 or
later and Ruby 3.2 or later; the sanitizer and fuzz builds also need LLVM's
clang (`brew install llvm`).

```sh
make                # libcm2, the tools and the tests, in build/default
make check          # the whole suite
make check-asan     # the suite under AddressSanitizer
make check-ubsan    # the suite under UndefinedBehaviorSanitizer
make bench          # the benchmarks
```

The Makefile's header lists every target. The suite runs its tests side
by side, one job per CPU; `CHECK_JOBS=N` sets the number of jobs, and
`CHECK_JOBS=1` runs them one at a time. The Ruby tests' time bounds are
ten times what an idle host needs; `CM2_TEST_TIME_SCALE=N` (at least 1)
sets that factor.

## Tools

| Tool | What it does |
|---|---|
| `cm2-dis` | disassembles a microcode image, optionally with its symbol file |
| `cm2-nano` | runs nanoinstruction test programs on the processor array |
| `cm2-assets` | identifies and checks recovered input files |
| `cm2-bench` | measures the engines on fixed workloads |
| `tools/frontend/cm2-xchg` | writes and reads exchange disks, which move files to and from the SunOS guest of the full-system front end |
| `tools/frontend/cm2-mkimage` | builds the sealed image of the full-system front end that `cm2 run -g` boots: installs SunOS 4.1.4 from its CD on a new disk, answering the installer on the guest console, builds the CM driver into its kernel, and installs and configures the CM system software for the configured machine |

Each prints its usage when given an unknown option.

## Recovered files

cm2 runs Thinking Machines' microcode and software, which are not part of
this repository. Tests that need them read them from paths named at run
time, and are skipped with a message when the variable is unset:

- `CM2_RUNTIME_DIR`: the `cm-runtime-6104` directory of the cmss611
  archive;
- `CM2_CMSS61_F6104_DIR`: the `macrocode/cm2/paris/f6104` directory from
  file 2 of tape 2 of the cmss61 archive;
- `CM2_AUTOTEST_DISK`: a qcow2 disk, or the top of an overlay chain, of
  a SunOS 4.1.4 installation with the CMFE kernel and the FEBI
  round-trip test that `docs/research-methods.md` §6.2 installs, written
  by the research tools, which start the guest's clock at the front
  end's epoch. The front end's end-to-end test, which also needs the
  cm2-qemu installation that `CM2_QEMU` names, copies it into a session
  with `cm2 session-import` and boots the copy; the disk itself is only
  read.
- `CM2_COLDBOOT_DISK`: a qcow2 disk, or the top of an overlay chain, of
  a SunOS 4.1.4 installation with the CMFE kernel and the CMSS 6.1.1
  runtime installed as `docs/research-survey.md` §11 installed it,
  written by the research tools. The front end's cold-boot tests, which
  also need `CM2_QEMU` and `CM2_RUNTIME_DIR`, boot a copy of it
  single-user, cold boot the machine with `cmattach` and compare the
  control store with `cm2-emu boot`'s (plan gate G2a). They run on
  every shipped machine:
  - the machines of 8,192 and 16,384 processors, with a plain
    `cmattach`;
  - the machines of 32,768 and 65,536 processors, once with a plain
    `cmattach`, which attaches the highest-numbered sequencer, 1 or 3,
    alone, and once with `cmattach -p32k` or `cmattach -p64k`, which
    attaches the whole machine;
  - the machine of 8,192 processors with WTL3132 FPUs, where the test
    compiles a Paris program in the guest, runs it under `cmattach` and
    compares its single- and double-precision results bit for bit.

  The disk itself is only read. The guest network's scenarios, which
  need `CM2_QEMU` too, boot a copy of the same disk: one opens a TCP
  connection from the guest to a listener on the host with `cm2 run -N`
  and fails to without it; the other, which also needs an X server on
  the host whose display number `CM2_TEST_X11_DISPLAY` names, set up as
  [The guest network and X](#the-guest-network-and-x) says, runs
  OpenWindows's `xdpyinfo` against it.
- `CM2_SUNOS_CD`, `CM2_CMSS61_ZIP`, `CM2_CMSS611_ZIP` and
  `CM2_CMSS612_ZIP`: the SunOS 4.1.4 installation CD image, the Internet
  Archive dump that `docs/research-survey.md` §10 names, and Bitsavers'
  `cmss61.zip`, `cmss611.zip` and `cmss612.zip`, the CM system
  software. The image builder's end-to-end test, which also needs
  `CM2_QEMU`, builds an image from them with `cm2-mkimage` in a
  temporary directory, boots it, compiles a Paris program in the guest
  and runs it under `cmattach` on the machine of 8,192 processors, and
  removes the image; the inputs themselves are only read. The build
  takes several minutes.
- `CM2_STARLISP_BAND`: TMC's *Lisp band `starlisp` for the sun4. The
  Lisp cold-boot scenario, which also needs `CM2_QEMU` and
  `CM2_COLDBOOT_DISK`, packs a copy of it onto an exchange disk, boots a
  copy of the cold-boot disk single-user, starts the band, lets it cold
  boot the machine of 8,192 processors itself, and checks a router send
  after the cold boot. The band must be the copy the checks were
  measured with, whose SHA-256 the test names.

The front end's firmware is not Thinking Machines material, but the test
that checks its known-file entry against the real file reads it the same
way, from `CM2_OPENBIOS_SPARC32`: the `pc-bios/openbios-sparc32` file of
QEMU 11.1.2.

An input file cm2 does not recognize loads with a warning that names its
hash, as on a real CM-2; the `-I` switch of the tools refuses it instead.

## The guest network and X

Thinking Machines' graphical programs, such as C*'s programs built with
the CMSR library and *Lisp's graphics demos, draw on an X display.
`cm2 run -N` connects the SunOS guest's Ethernet interface, `le0`, to
QEMU's user-mode network, so that they can draw on an X server on your
computer; the cm2-qemu installation must be built with libslirp, as
cm2-qemu's build script requires. Without `-N`, `le0` is up but nothing
is connected to it, so the programs cannot open a display: they stop at
their prompt for one, or report that they cannot open it.

In the guest, the host is `host` (10.0.2.2), and X display D on your
computer is `host:D`. Set it in the shell that starts a program:

```sh
DISPLAY=host:0; export DISPLAY
```

or type `host:0` at the prompt that *Lisp's graphics code and the CMSR
programs print when `DISPLAY` is unset. The launcher prints "guest
network attached" when it starts QEMU with the network, and the run's
result file reads `network user`.

**The X server.** It must listen on TCP port 6000 + D and admit
connections from 127.0.0.1, where QEMU opens them. Admit them by
address, since an `xauth` cookie would have to be copied into the guest
after every start of the server:

- XQuartz on macOS (`brew install --cask xquartz`): in XQuartz's
  Settings, Security, turn on "Allow connections from network clients"
  (or run `defaults write org.xquartz.X11 nolisten_tcp -bool false`),
  and restart XQuartz. Then, in its xterm, or in a terminal with
  `DISPLAY=:0`, run `xhost +127.0.0.1`. XQuartz forgets the grant when
  it exits, so run `xhost +127.0.0.1` again after each start.
- X.Org on Linux: start the server with `-listen tcp` (it does not
  listen on TCP by default), and run `xhost +127.0.0.1`.

cm2's runs on its primary host used XQuartz 2.8.6 set up this way
(research survey §66 and §69); the `x11` scenario
(`tests/frontend-tools/test-launcher-x11.rb`) checks the steps against
a running server.

**An 8-bit screen for \*Graphics.** \*Lisp's graphics code, \*Graphics,
fails for most images on a 24-bit screen, such as XQuartz's, and needs
an 8-bit PseudoColor one (see the limitations below). XQuartz comes with
Xephyr, an X server that shows its own screen in a window of another.
Run it at depth 8 as display 1, with the window manager twm inside it,
from a terminal on the Mac (tested with XQuartz 2.8.6, research survey
§69):

```sh
DISPLAY=:0 /opt/X11/bin/Xephyr :1 -screen 1024x768x8 -listen tcp &
cp /opt/X11/share/X11/twm/system.twmrc ~/.twmrc-cm2
echo RandomPlacement >> ~/.twmrc-cm2
DISPLAY=:1 /opt/X11/bin/twm -f ~/.twmrc-cm2 &
```

In the guest the display is then `host:1`, or `10.0.2.2:1`, the name
cm2's runs used, in `DISPLAY` and in \*Graphics' window, for example
`(*g:create-display-window :display-window-type :xwindow
:physical-device-pointer "10.0.2.2:1")`.

- Started without `-auth`, Xephyr admits connections from this
  computer's own addresses, 127.0.0.1 among them, so it needs no
  `xhost`. Like XQuartz, it listens on every interface, and any program
  on this computer can use it (see "What the guest reaches" below).
- \*Graphics keeps its colours in its window's own colormap, and Xephyr
  shows one colormap at a time. Move the pointer into the window, and
  twm installs the window's colours; with no window manager nothing
  installs them, and the window shows wrong colours.
- With `RandomPlacement` twm places each new window itself. Without
  it, twm waits for a click to place the window, and the program waits
  with it.
- Start twm before the program opens its window: a picture drawn
  before twm takes the window over is lost until the program draws
  again.
- XQuartz's own 256-colour mode (Settings, Output, Colors, "256
  colors", which takes effect when XQuartz restarts) would give an
  8-bit screen without Xephyr. It is untested with cm2.

**Images and other disks.** Images that `cm2-mkimage` builds carry the
network's files, `/etc/hostname.le0`, `/etc/hosts` and `/etc/netmasks`,
so their guest brings `le0` up at 10.0.2.15 on every boot, with or
without `-N`. Every other disk needs the same configuration once: a
session imported with `cm2 session-import`, or one that becomes an
image through `cm2 image-seal`, where it is best done before sealing.
Run these commands as root in the Bourne shell. A single-user boot's
shell is `sh`; after a multi-user login as root, whose shell is `csh`,
type `exec /bin/sh` first. They keep the disk's host name, which must
not be `host`, `localhost` or `loghost` (the `hosts` file's lines
separate the address from the names with a tab):

```sh
h=`hostname`
rm -f /etc/hostname.*
echo $h > /etc/hostname.le0
cat > /etc/hosts <<EOF
127.0.0.1	localhost loghost
10.0.2.15	$h
10.0.2.2	host
EOF
echo '10.0.0.0	255.255.255.0' > /etc/netmasks
```

They take effect at the next boot; `ifconfig le0 10.0.2.15 netmask
255.255.255.0 up` brings the interface up in the running guest.

**What the guest reaches.** With `-N`, programs in the guest reach every
TCP and UDP service on your computer's loopback interface, as any local
program does, the front panel's viewer among them, which its token
guards. QEMU's name server at 10.0.2.3, on the guest's own network,
answers name lookups through your computer's resolvers, with no route.
A guest in which someone adds a default route through 10.0.2.2 reaches
everything your computer reaches, your local network and the Internet.
Nothing on your computer can open a TCP connection into the
guest. Once a guest program has sent a UDP datagram from a port, anyone
who can reach the port QEMU sent it from can send datagrams back to that
program until four minutes pass without traffic. An X server that
accepts TCP listens on every interface: `xhost +127.0.0.1` adds one
address and removes no wider grant, so a server whose access control is
off, or that already admits other hosts, is open to your network, and
while the rule holds any program on your computer can use the server.
The network is off unless you give `-N`.

**Limitations.**

- The guest's TCP timers run on its own clock, which jumps ahead while
  the guest idles. If the X server is slow to answer, a connection can
  fail although the server is up; start the program again.
- \*Lisp's graphics code, \*Graphics, needs an X display with an 8-bit
  PseudoColor visual, such as Xephyr's above. On a 24-bit TrueColor
  screen, such as XQuartz's, it rescales an image to the window's 24
  bits, and for most ranges of image values the largest value, in
  single precision, comes to 2^24, which a 24-bit result cannot hold:
  instead of drawing, \*Lisp reports a delayed error from
  ERROR-IF-LOCATION, a float `floor!!` result too big for its
  destination. `:a` and `(*warm-boot)` let the session go on. Of the
  ranges 1 to 255, 216 fail this way on 24 bits and none on 8; a 3-bit
  image and `display-biomorphs` fail, the grey ramp of 0 to 255 draws
  (research survey §68, finding 8, and §69). This is a limit of TMC's
  \*Graphics, which, by inference, a CM-2 with a 24-bit display shared.
  On Xephyr's 8-bit screen these programs draw what TMC's code says
  they draw (research survey §69).
- A run with `-N` takes no paired snapshot: `-O` with `-N` is refused.
- The network acts only on the guest: a run's recording replays as any
  other, and the machine never learns that the network exists.

## How time works

cm2 keeps time on one modeled clock, never on the host's. Every step costs
what the cost model says it costs: a microinstruction lasts the ticks its
microword selects (at least 4; a tick is a quarter of the CM clock period,
so 4 ticks last one period, about 143 ns at 7 MHz), and a memory refresh
adds 8 ticks. Each instruction of the emulated Sun front end takes 64 ns.
That time is the front-end machine's, not the cost model's. The Sun-4/330
and Sun 4/370 that TMC's Paris timings name as front ends were rated at
16 MIPS, 62.5 ns an instruction, which cm2 rounds to 64 ns, since QEMU's
instruction counting runs only at powers of two; each recording's header
holds the rate its run went at
([docs/research-survey.md](docs/research-survey.md) §§63, 64). At 64 ns a
stretch of guest work spans four times the modeled time it would at
16 ns, so where the CM idles meanwhile, as after a cold boot, cm2 spends
up to four times the host time stepping it. How long your computer takes
to compute a step changes only how
long the run takes in wall-clock time, never what the emulated machine
sees. A step that touches a lot of memory takes the host longer to
compute, but it still lasts exactly its modeled ticks, so a slow host and
a fast one, one thread or many, give identical results, tick
counts included. On a host slower than the real machine you wait longer for
the same answer.

The emulated Sun and the CM-2 share that clock. The Sun's clock moves only
when it executes instructions or waits out a modeled delay, and it stands
still while cm2 works out an answer. When the Sun reads a CM-2 register,
cm2 runs the machine up to the moment the read starts, works out from the
machine's state when the read completes (at once if a word is waiting,
later if the microcode is still computing it, or at the bus timeout if
nothing comes), and the Sun's clock advances to that moment. The parts of
the CM-2 stay in step the same way: every sequencer advances one cycle at
a time together, however long each takes the host to compute.

Where cm2 can differ from a real machine is in its timings: a few that no
source gives are labelled choices, the Sun's instruction time among them,
and every Sun instruction costs the same, where a real one did not.
Those differences are the same on every run. Only links to the outside
world, such as host disk and network I/O and your keystrokes, arrive at
times that vary from run to run. [docs/design.md](docs/design.md) §11
has the details.

## Documents

| Document | Contents |
|---|---|
| [docs/design.md](docs/design.md) | the architecture, and the decisions that bind more than one subsystem |
| `docs/design-*.md` | one design per subsystem: array, microword, sequencer, timing, FEBI, front end, partitions, front panel |
| [docs/plan.md](docs/plan.md) | the staged roadmap, with exit criteria |
| [docs/cm2-manual.md](docs/cm2-manual.md) | the reference manual for the CM-2, with sources |
| [docs/cm2-manual-microcode.md](docs/cm2-manual-microcode.md) | the manual's companion on the sequencer and its microcode |
| [docs/book/](docs/book/) | the same machine explained for a first-time reader |
| [docs/evidence-map.md](docs/evidence-map.md) | each fact cm2 rests on, its sources and how sure we are |
| [docs/style.md](docs/style.md) | the code style guide |
| [TODO.md](TODO.md) | open work outside the roadmap |

## License

BSD 2-Clause; see [LICENSE](LICENSE). Third-party code under
`third_party/` keeps its own license (design §2.2). One file is the
exception: [docs/vme-remote.rst](docs/vme-remote.rst), the
specification of the protocol between QEMU and the emulator, is
GPL-2.0-or-later, so that QEMU can carry it as its documentation; cm2's
code implements the protocol and does not derive from the text (design
§2.1).
