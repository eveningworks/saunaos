# Testing SaunaOS

How to run this OS and prove a change works. CLAUDE.md keeps the rules a
session needs before it knows to look anything up -- the build targets,
the stale-ISO trap, the diagnosis rules -- and points here for the rest.

**The order of cheapness.** Reach for the cheapest thing that can answer
the question:

1. `boot_smoke_test.py` -- does it still boot cleanly? Seconds. Most of
   what a kernel/driver/syscall change needs verified.
2. `make test` / `vm.py exec` -- does it work? Text you can assert on.
3. QMP (`qmp_test.py`, `gui_flow.py`) -- does it LOOK right? Only when
   the answer genuinely depends on pixels.

**A widget's own logic skips the queue**: a hit test, a scroll position,
focus, the pixels of a selected state are a case in
`tools/hostchecks/uitest/` -- the real toolkit on the host, driven by
widget name, seconds and no guest (`docs/tools/hostchecks.md`,
`uitest_hostcheck.py`). The GUI tools are for the compositor, the
protocol, real input and the app's own logic.

A text transcript says nothing about whether a button is drawn in the
right place; a clean boot log says nothing about rendering. But a
screenshot is the most expensive evidence there is, and the worst to
assert on -- so do not reach for step 3 when step 2 would do.

## The in-kernel suite, and driving a VM in text

**`make test` / `tools/tests/gate/ktest_run.py`** -- the in-kernel test suite.
Tests are `KTEST("suite", "name") { ... }` blocks living next to the
code they exercise (`kernel/mm/mm_test.c`, `kernel/fs/fs_test.c`, ...);
they register themselves through a `.ktests` linker section, so a new
test file needs no registry entry and no Makefile edit. `make test`
boots headless, drives `ktest` over the serial debug console and exits
non-zero on failure; `ktest` / `ktest <suite>` runs them interactively.
Two things worth knowing before writing one: tests run inside the LIVE
booted kernel (so don't assume a pristine heap or an empty filesystem --
that assumption is exactly what broke `heap_selftest()` when it moved
off the boot path), and `kernel/include/kernel/fault_inject.h` can fail
the next N ATA writes/reads or kmalloc calls, which is how the error
paths get tested at all. Nothing runs tests at boot any more.

**Its ring-3 counterpart is `/tests`, and those report through
`userland/libs/base/utest.h`.** A KTEST runs inside the kernel; a `/tests`
program is an ordinary ring-3 binary that checks something the kernel
cannot see from the inside -- that the C library links, that the shared
line editor was compiled twice, that a widget rings itself when focused.
Write one as `utest_begin(name, title, flags)`, a `utest_check(ok, what)`
per assertion, and `return utest_end();`. The epilogue is one line in one
shape, `<name>: all checks passed (N checks)` or `<name>: FAILED -- N of
M checks`, which is what `tools/tests/gate/usertest_run.py` matches on by default --
so a new test needs a row naming only itself, not a string to keep in
sync. Zero checks is a failure, not a pass. `docs/conventions/build.md`
has the flags and the traps.

**`tools/lib/vm.py` -- start a VM once, then talk to it in TEXT.** This is
the fastest path for anything that isn't about pixels:

```
python3 tools/lib/vm.py start
python3 tools/lib/vm.py exec "fsck" "df"     # real shell output, as text
python3 tools/lib/vm.py shot look.png        # pixels when you want them
python3 tools/lib/vm.py stop
python3 tools/lib/vm.py run "ktest"          # start+exec+stop in one
python3 tools/lib/vm.py --kvm run "stress 150"   # same, KVM-accelerated (see `make run KVM=1`)
python3 tools/lib/vm.py --cpu Skylake-Client run "lscpu"  # a specific QEMU CPU model
python3 tools/lib/vm.py --vga vmware start   # vmsvga: the one with a HARDWARE cursor
#   (std, vmware and virtio can all set modes -- std through the bochs driver)
python3 tools/lib/vm.py --instance 2 --disk /tmp/b.img start  # a second VM, alongside
```

**`vm.py exec` OUTPUT NEVER REACHES THE SCREEN, so do not look for it in
a screendump.** A command sent this way runs over the serial debug
console, whose replies go back down the wire -- the console output is
redirected into a SINK for the duration (`vga_set_sink()`, api/vga.h)
rather than being drawn. So `vm.py exec "ls /"` and `vm.py shot` show
two different things, and a screenshot taken to check what a command
printed shows whatever was on screen BEFORE it. Two consequences worth
knowing:

- To see a command's output on the physical console, TYPE it --
  `tools/lib/shell_flow.py`'s `ShellFlow.run_command()`, which handles the
  spaces and punctuation `send_text()` drops (a hand-typed
  `ls -1 /etc` arrived as `ls1etc`). That also means the guest needs the
  US keyboard layout pinned, since a qcode names a physical key by its
  US label -- `kbd=us` on the GRUB line, or `sh keyboard us`.
- Anything about COLOUR is invisible over `exec` by construction, since
  the console parses `ESC[...m` into a colour before the sink ever sees
  a byte (kernel/lib/ansi.c). What `exec` CAN prove is the negative: if
  the parser were not wired in, the escapes would arrive as literal
  `[1;36m` text. The colour itself has to be read as PIXELS from a
  typed-at console -- which is how `/bin/ls`'s was verified.

**And the physical console may not be visible at all.** On a
`graphical` boot the desktop owns the screen and the kernel shell stands
down (CLAUDE.md); a text console to type at means booting with
`target=text`.

`--instance N` is how you run more than one VM at once: pidfile, serial
socket, QMP port and VNC display are all derived from N, so slot 2 can
never stop slot 0's VM or connect to its console. Slot 0 is the default
and is exactly what it always was.

**Some CPU features are unreachable in BOTH default modes, and the
invariant TSC is one.** `--cpu` applies under `--kvm` too now, and that
combination is the ONLY way to run the kernel's TSC clocksource:

```
python3 tools/lib/vm.py --kvm --cpu host,+invtsc start   # the TSC path
```

TCG does not implement `invtsc` at all (`-cpu max,+invtsc` prints
`warning: TCG doesn't support requested feature` and clears the bit),
and KVM withholds it even under `-cpu host`, because a guest that has
seen it cannot be live-migrated. So the default test environment
exercises only the ACPI PM timer's clocksource (the PIT's where there
is none), and a green suite says nothing about the TSC one -- nor about ring 3 reading the clock page,
which needs the TSC (`usertest_run.py --kvm --cpu host,+invtsc -k
lockless` is the run that does). `notsc` on the GRUB line reaches the same
split from the other side. **Generalise it: before concluding a feature
"just isn't available in QEMU", check whether it needs an explicit `+`
flag AND which accelerator supports it** -- the two are independent, and
this cost real time.

**`--cpu MODEL` matters more than it sounds** for anything reading
CPUID: the default `qemu64` reports as **AuthenticAMD** with no CPUID
leaf 4, so cache-topology code takes the AMD `80000005H`/`80000006H`
fallback there and the leaf-4 path never runs at all. `--cpu
Skylake-Client` is GenuineIntel with leaf 4 populated; `--cpu max`
gives the widest feature set. Test CPU-dependent code against more than
one, or half of it is unexercised.

It drives the serial debug console's `sh <command>` rather than
emulating keystrokes, so there's no keyboard-layout dependence (a `se`
layout turns `write_test` into `write?test`), no dropped keys, and the
result is assertable instead of a screenshot to read. It only ever kills
a QEMU it started itself (its own `.vm.pid`), so an interactive `make
run` window is never at risk. GUI/rendering work still needs
`qmp_test.py`/`gui_flow.py` -- a text transcript says nothing about
whether a button is drawn in the right place.

**The console is a terminal, one session per command.** A program run
with `sh <name>` reads COM2 as its stdin, so a test can feed it lines
(`sh cat`, then `hello`, then Ctrl-D, `\x04`), and Ctrl-C (`\x03`)
stops it. `sh spawn` DETACHES its job onto the machine console (VGA
and keyboard) from the start, so none of its output reaches the port;
a job a command leaves behind any other way (a shell's `&`) is moved
there when the command returns and the session is hung up -- what it
printed before that is in the reply, as on any terminal.
**`sh` is ONE command through the kernel shell, which splits on spaces
and knows no `;`, quotes or `$?`. `tsh <line>` is a whole `/bin/sh` (dash)
command line, VERBATIM** -- `tsh grep -c "a b" /x; echo $?`, as `ssh host 'cmd'`
hands its string to the remote `sh -c` -- with a non-zero exit said as
`[exit N]` (`DebugConsole.tsh()`). **`as <account> <line>` is `tsh`'s line
run AS THAT ACCOUNT** (`/bin/runuser -u`, `DebugConsole.as_user()`, the
desktop's account by default): `sh` and `tsh` run as ROOT, so a fixture
they make in `/tmp` is root's, and under `fileperm=enforce` an app -- which
runs as `user` -- cannot rewrite or delete it. **A file an app changes is
made with `as`**; a place that account cannot write then fails the test as
it would the app. **`sh config ...` is sent as `as user config ...`**
(`DebugConsole.send()`): a `Scope=user` setting is the person's, in
`~/.config` over `/etc`, and root has no `~/.config`; `sh config
--machine ...` stays root's, the machine's value. It is sent with `config
-n`, and a MACHINE setting that account is refused (users D3b) is sent
again as `sh config --machine` -- a password prompt on the console would
wait for nobody. `sh tosh -c <words>` runs SaunaOS's
interactive shell, which has no `;` or `||`, on words already split.
**And the reply carries terminal control sequences** (`ls` colours its
names on a tty): `vm.py` and `DebugConsole` strip them, `readfile`'s
exact frame excepted.


### Ways a harness built on `vm.py` reports the wrong thing

Each of these has cost a session real time here, and none of them fails
in a way that points at itself.

**`"ready" in output` is the wrong readiness test, because "al-ready"
contains "ready".** `vm.py start` answers a slot that is already taken
with `vm: already running`, so the obvious check passes on the one
output that means the opposite -- and the tool then talks to a serial
socket that does not exist, several steps later. Use
**`vm.started_ok(output)`**, which exists so there is one place to be
right; eight tools here carried the substring test before it was found.

**The debug console answers before the machine has booted.** It is the
kernel's, up before init has started a service, and the `tmpfs` service
then mounts a ramfs OVER `/tmp` -- hiding whatever a tool had already
written there, so its files are "no such file" a moment later and the
same `mkdir` works when sent again by hand. So `vm.py start` (and
`reboot`) wait for init's one `init: startup finished at N ms` line
before printing ready, and say `-- init still starting` with a warning
when it never came (an image older than the line). A tool that boots a
guest some other way and writes under `/tmp` at once waits for that
line too.

**A stopped guest keeps its QMP port for about a minute, so two boots
cannot share a slot.** A tool's own `QMPSession` leaves the connection
in TIME_WAIT on the server side, and `port_guard` correctly refuses the
next boot on a held port. Take a **fresh slot per boot**
(`port_guard.find_free_instance()`) rather than waiting it out; until
that is understood it reads as "the second configuration does not boot".

**THE COMPOSITOR CANNOT SEE INSIDE A WINDOW, so a client exports its own
widget map** (`docs/decisions.md`, and `abi/win_proto.h`'s
`WIN_REQ_WIDGET`). `gui widgets` lists it and `gui probe` names the
widget under a point, which is what stops a test deriving control
positions from a screenshot:

```python
dbg.widgets()                  # {name: {x, y, w, h, screen:{x, y}}}, frontmost window
dbg.widgets("Log Viewer")      # ...or a named one
dbg.widget_center("search")    # the SCREEN point to click -- no window-origin arithmetic
dbg.widget_at(x, y)            # the name of the control there, or None
```

Two things to know. The map is pushed **only when it changes**, so it is
current after a `settle()` and not necessarily in the same instant a
resize was asked for. And a client that reports **nothing** is the
ordinary case, not a failure -- a kernel-space app has no toolkit behind
it, and an app whose `uui_item`s have no `.name` has nothing to report.
A name is what says "a test may want this".

**A `gui` command the compositor did not take in 2 s was NOT RUN**, and the
console says so (`the command was not run`; `kernel/core/diag.c`). A slow
flush on the host stalls the guest's disk, and the compositor with it, for
seconds. `DebugConsole.send()` asks again for up to `COMPOSITOR_STALL_S`; a
tool that talks to the console any other way reads the reply itself, or it
loses a key and fails a different check every time. `gui_regress.py`'s
guests no longer meet it: their images are copies, so it boots them with
`vm.py --throwaway-disk` and a flush is answered at once.

**`DebugConsole.send()` returns on a quiet period, not on completion.**
So timing a command with it measures nothing, and output left in the
socket by a previous command comes back attached to the next one. Assert
on the guest's own state -- a file, a `ps` row -- not on how long a
`send()` took.

**An ASYNCHRONOUSLY spawned program's stdout never reaches the serial
socket.** Output is relayed only while the `sh` command that produced
it is still running. A bare `sh <prog>` WAITS now -- the kernel
shell's bare name is spawn-and-wait since the userland went dynamic
(2026-08-28) -- so it returns text you can assert on, for dynamic and
static programs alike; `sh run <prog>` does the same and adds the exit
banner; but `sh spawn /bin/<prog>` returns immediately, and the
child's later output falls between commands and is dropped. That
decides a test's shape: anything printing a table is run by bare name
(or `run`, when the exit banner is wanted), and
anything that must OUTLIVE the command -- a sleeper, a service -- is
`spawn`ed and then checked through the process table or a file it
writes. **And fd 2 is the KERNEL
LOG**, so `sys_eprint()` from a ring-3 program reaches `dmesg` even when
its stdout is a framebuffer nobody can see -- which is the way to
instrument a spawned program.

**"Is it still running?" must read `ps`'s STATE column, not the name.**
The kernel shell's `spawn` does not reap, so earlier runs leave zombies
and `"name" in ps_output` answers yes forever. That check passed with
the feature under test wholly broken.

## What the emulator does and does not model

**MORE THAN ONE vCPU IS A MULTI-CORE MACHINE.** `make run CPUS=4` and
`vm.py --cpus 4` give the guest four cores, and `smp=run` (the default)
runs processes on all of them; `ktest_run.py` boots four, `vm.py`,
`usertest_run.py` and `make run` one unless told. QEMU's TCG runs each
vCPU on its own host thread, so a missing lock CAN go red without KVM,
though a race with a tight window is rarer there and timing under host
load is nothing like hardware's (a 1 s spinlock wait is tens of
milliseconds of emulated work). `-accel tcg,thread=single` is the
control; `tools/tests/manual/kvm_soak.py --cpus N` is the soak
(`docs/design/smp-design.md`, "Testing").

**FREE PAGE REPORTING IS MEASURED IN QEMU'S RSS.** `make run` attaches
`virtio-balloon-pci,free-page-reporting=on`; the KTEST machine does NOT,
so the `virtio-balloon` KTESTs skip in the gate, and
`tools/tests/sweep/balloon_test.py` is what runs them (with the host's
`guest-stats` and `mem.host.held`, QMP `balloon` and deflate-on-oom).
`vm.py --balloon` opts a guest in, as `balloon0` for QOM paths;
`--balloon-oom` adds `deflate-on-oom=on`. The oracle is the host: `VmRSS` in
`/proc/<qemu pid>/status` while `memtest 400` runs and after it exits
(back down within ~3 s; a guest without the balloon stays up), and HMP
`info virtio-queue-status <path> 3` -- the reporting queue's `used_idx`
counts acknowledged batches.

**`info virtio-status` SEGFAULTS QEMU 11.1.2, FOR ANY VIRTIO DEVICE.**
`hmp_virtio_status()` crashes, and so does its QMP twin
`x-query-virtio-status`, even with no guest running (`-S -device
virtio-rng-pci`). To a tool it looks like a `ConnectionResetError` --
a dead guest, not a SaunaOS hang. `QMPSession` refuses both by name;
`info virtio-queue-status <path> <queue>` is safe and has the ring
indices.

**TCG'S x87 IS NOT A REAL ONE, AND w16 INHERITS IT.** w16 runs a Win16
program's FPU instructions on the (here emulated) host x87
(`cpu16_x87.c`). QEMU's TCG raises no stack fault -- nine loads leave
TOP at 7 with no invalid operation -- and stores the result of an
operation whose unmasked exception should have stopped it (1/0 pops).
On a real CPU, or under `--kvm`, both are exact: `cpu16_hostcheck.py`
checks w16's x87 against the host CPU, and `w16_gui_test.py`'s
fpu.exe asks QEMU (`info kvm`) which to expect -- Codes=8381 under
TCG, 83818A (the stack overflow too) under KVM or on hardware.

**UNDER TCG, A BUSY LOOP ON A MEMORY COUNTER CAN RUN ~100x SLOWER,
DEPENDING ON WHICH FRAME IT GOT.** When a frame that held executed code
(a reaped process's text) comes back as a stack page, QEMU keeps its
translations for that frame and sends every write to it down the
self-modifying-code slow path. `info jit` shows no invalidations
during the slowdown, and the TB count stays flat. `spin_test`'s
`volatile` stack counter took 57-61 s of CPU instead of 0.5 s
(measured with a probe in `sched_test.c`), so the `[sched]` KTESTs'
30 s guards expired: 1 preflight in 5 on 2026-10-10, 5 runs of 12 on
2026-10-15, and 4 boots of 5 on 2026-10-24 after a userland-only change
moved the memory layout (be5c6d03, bisected). After the register
counter (e579fe88), 9 runs of 9 passed. Real hardware
and KVM have no such path. A spin meant to burn CPU keeps its counter
in a REGISTER (`spin_test.c`); a test that times a ring-3 loop under
TCG is timing the frame allocator as well.

**A GUEST'S TIMER IS ONLY AS PROMPT AS THE HOST CPU QEMU WAKES ON.**
While the guest idles, QEMU sleeps on the host, and the host's cpuidle
governor picks a deeper C-state the longer it expects to sleep -- so a
guest's one-shot deadline comes back late in proportion to how deep that
state is, not to anything the guest did. On the HP Z1 G8 (C3 declares
1048 us) `sleep_test`'s 16ms sleeps came back ~550 us late and failed
8 runs in 11; with C2/C3 held off, ~250 us and 0 in 7 (2026-10-27).
The clockevent KTEST's idle deadline, limit 250 us: 127-222 us late
unheld, 69-108 us held, 8 runs each. A tool that times a guest's
deadlines runs under `host_latency.py`'s `shallow_idle()`, as
`ktest_run.py` and `usertest_run.py` do.

**USB PASSTHROUGH BREAKS ISOCHRONOUS OUT PACKETS WHOSE LENGTH VARIES --
UNDER KVM AS WELL AS TCG.** 44.1 kHz at high speed is 5 or 6 frames a
microframe; through a guest owning the G6 (`vm.py --usb-host 041e:3256`)
the tone came back with a phase jump in 364 of 398 5 ms windows under
TCG and in 398 of 398 under `--kvm`, while the SAME build on the ASUS
and Linux on the host gave 0 (2026-10-06). 48 kHz -- 6 frames every
time -- is clean through the guest either way (0 of 398), so it is not
the guest's speed. A USB audio rate that does not divide the interval
is judged on bare metal: `audio_loopback_test.py --rate --host <ip>`.

**`make run KVM=1` is not a straight speedup, and throughput numbers from
the two modes are not comparable.** Measured on the same disk image,
same host, `stress 150`: TCG 22.8 MB/s write / 29.2 MB/s read, KVM
12.1 / 18.7 -- KVM about 1.9x *slower* for disk I/O. Guest code that's
actually computing gets much faster, but every port-I/O instruction
becomes a hardware VM exit (~1us) where TCG services one in-process
(~tens of ns), and this kernel's disk path is dense with `inb`/`outb`.
So: useful as a second mode to test in, and useful for anything
CPU-bound, but always say which mode a benchmark came from --
`tools/lib/vm.py --kvm` runs the same configuration headlessly.

**TESTING ON VIRTIO-BLK, and why CI does.** `ktest_run.py
--virtio-disk PATH` and `vm.py --virtio-disk PATH` attach a second disk
on virtio-blk; it then carries the filesystem, while the IDE drive
stays attached so the `[ata]`/`[atac]` suites keep a real drive instead
of skipping. `make run DISK=virtio` is the interactive form, and boots
with NO IDE controller at all -- so the filesystem mounts only if the
whole virtio path works. (`VIRTIO=1` also does it, along with the GPU
and input -- it is the switch over every device class, not a disk
flag.)

**Networking: `NET=e1000|virtio|both|none|quiet`, and the default is what was
already happening.** QEMU's default `pc` machine attaches an e1000 with
user-mode networking whenever no `-net`/`-netdev` option is given, so
every guest booted here has had an unclaimed NIC on the bus since long
before there was a driver -- `NET=e1000` names that rather than changing
it. `NET=virtio` is the only way to reach
`kernel/drivers/virtio/virtio_net.c`; `NET=both` is the two-card shape
nothing else boots; `NET=none` is a machine with no card, which is what
makes "no network device" a tested state rather than an assumption.
`NET=quiet` is the one SLIRP cannot be -- a socket netdev listening for
a peer that never connects, so nothing answers DHCP and `/bin/netd`
falls through to its RFC 3927 link-local claim; it is the only way to
watch that happen on a real boot. The
guest is leased 10.0.2.15 at boot (init starts `netd`; nothing
assigns an address, so it arrives about a second AFTER the console
prompt does and a test that pings sooner is driving an unconfigured
machine), the gateway is 10.0.2.2, and **SLIRP answers ICMP to the
gateway itself**, which is what `ping 10.0.2.2` proves.
`tools/tests/sweep/net_test.py` drives all four, and takes its verdict from the host
-- SLIRP's replies, plus a pcap decoded there with the checksums
recomputed.

**TESTING ON AHCI.** `make run DISK=ahci` hangs `disk.img` off an ICH9
host bus adapter instead of the legacy IDE controller, and
`vm.py --disk-kind ahci` / `launch_qemu_cmd(disk_kind="ahci")` are the
headless forms. Nothing in the gate boots that way, so every `ahci`
KTEST skips on an ordinary run -- `tools/tests/sweep/ahci_test.py` is what makes
them execute, and it asserts the SKIP COUNT for exactly that reason.

**TESTING ON NVMe** is the same shape: `make run DISK=nvme`,
`vm.py --disk-kind nvme`, `launch_qemu_cmd(disk_kind="nvme")`, and
`tools/tests/sweep/nvme_test.py` as the tool that makes the `nvme` KTESTs run. That
tool attaches TWO namespaces to one controller, the second with
4096-byte blocks, because a 4K namespace is the ordinary case on real
NVMe drives and QEMU's `nvme-ns` can present one.

**The reason this is a CI job and not just an option:** it found a real
driver bug that reproduced NOWHERE locally. The runner has QEMU 8.2.2
against 11.1 here and its CPU makes the kernel pick a different
clocksource, and under that combination `virtqueue_poll()` timed out on
a budget that was ~12 ms rather than the 5 s it appeared to offer, then
let late completions permanently desync the used ring. Three
diagnoses were wrong before the instrumentation was good enough to
answer it. Which is the general point: **a second configuration is
worth more than a second run of the first one.**

**THAT PENALTY IS ATA'S, NOT KVM'S -- and virtio-blk removes it.**
Measured on the same host with `make run KVM=1 DISK=virtio`:

| | write | read |
|---|---|---|
| ATA, TCG (`stress 150`) | 22.8 MB/s | 29.2 MB/s |
| ATA, KVM (`stress 150`) | 12.1 MB/s | 18.7 MB/s |
| **virtio-blk, KVM** (`stress 100`) | **120.4 MB/s** | **74.6 MB/s** |
| **virtio-blk, KVM** (`stress 2000`) | **115.3 MB/s** | **72.5 MB/s** |

About **10x ATA's write throughput under KVM**, and it barely degrades
with size -- 2000 MB written, read back and verified byte for byte in
44 s, where the same work over ATA would have taken minutes.

The mechanism is the point, and it is why the numbers invert rather
than merely improve. ATA is slower under KVM because its path is dense
with `inb`/`outb` and every one of those is a hardware VM exit costing
~1us. A virtqueue has almost no port I/O at all: the driver writes
descriptors into shared memory the device reads directly, and the only
register access per request is a single doorbell store. So the exits
that made ATA slow under KVM simply are not there, and KVM's compute
advantage is left with nothing working against it.

Practical consequence: **quote the transport as well as the mode.**
"22.8 MB/s write" now means nothing without saying whether it was ATA
or virtio, and a throughput figure recorded before virtio-blk existed
is an ATA figure whether or not it says so.

**The other reason to reach for KVM has nothing to do with speed: it
HONOURS GUEST MEMORY TYPES and TCG does not.** Under `make run` a
write-combined or uncached framebuffer behaves exactly like cached RAM,
so an entire class of graphics performance bug cannot happen there --
which is what made the console's write-combined scroll regression
reproduce on the maintainer's laptop and under `make run KVM=1`, and
nowhere else. If a report is "slow only on real hardware", try
`python3 tools/lib/vm.py --kvm run "gfxbench 20"` BEFORE concluding it is
untestable here; a previous session recorded exactly that conclusion and
it was wrong. See `docs/decisions.md`.

**`gfxbench` measures the framebuffer, and its number is MEANINGLESS
under QEMU.** QEMU's framebuffer is cached host RAM; real hardware's is
uncached MMIO, where every store is a bus transaction the CPU stalls on.
That makes a whole class of performance bug structurally invisible to
every test here -- a clean `gui_regress` says nothing about it. The
framebuffer is write-combined at display probe now (PAT, or an MTRR
under `nopat`), and `gfxbench` prints which mechanism is live beside its
timings. Expect ~2500 MB/s in emulation and treat that as evidence the
figure is not real. **If a user reports something that reproduces only
on hardware, ask what the emulator models differently BEFORE doubting
the report.** See `docs/decisions.md`.

**AND KVM HIDES A DIFFERENT CLASS AGAIN -- TIMING.** The memory-type
note above is about what TCG does not model; this is about what it makes
too slow to notice. Under KVM a transfer completes in microseconds, so a
driver race whose window is "between issuing a command and arming its
completion flag" goes from unreachable to constant. That is a real bug
this project shipped: `dma_issue()` cleared `g_dma_irq_fired` AFTER the
command byte, an interrupt landing in that window was wiped, and the
waiter then burned the whole 5s `DMA_WAIT_TICKS` budget before a retry
that succeeded instantly. The desktop froze for 2-5 seconds per disk
read under `make run KVM=1` and was perfect under `make run`.

Generalise it: **every automated test in this repo runs TCG**, so a
green suite says nothing about anything whose behaviour depends on how
FAST the emulated hardware is. When a user reports something this
environment cannot reproduce, try `--kvm` before doubting the report --
and note the report may be of a symptom (a freeze) whose cause is a race,
not slowness. `tools/tests/manual/kvm_soak.py` is the standing check for this.

**But `make run KVM=1` DOES honour guest memory types, and that is the one
way to reproduce this class of bug locally.** TCG ignores PAT entirely,
so a write-combined framebuffer behaves exactly like a cached one under
plain `make run`; KVM does not. That distinction is what turned "slow
only on the maintainer's laptop" into a measurement:
`python3 tools/lib/vm.py --kvm run "gfxbench 20"` reported **178.5 ms** per
scrolled text line against **0.5 ms** once the console stopped reading
the framebuffer. Reach for `--kvm` before concluding a hardware-only
report is untestable.

**The framebuffer console draws into a back buffer and PUBLISHES
separately, and the invariant is that it never READS the framebuffer.**
Write-combining is a write optimisation that makes reads strictly worse
(uncached, no prefetch), so the console's old scroll -- shifting visible
pixels up in place -- became its slowest operation the moment WC landed.
It draws through `gfx.c`'s back buffer now and publishes with
`gfx_present()`. **The trap: a path that prints and then HALTS without
reaching a flush point leaves its text in RAM only.** The flush points
are `vga_present()` in `keyboard_getchar_mods()`'s idle loop, a
tick-throttled present at the end of `vga_putc()`, and an explicit call
on `idt.c`'s panic path -- add one to any new print-then-halt path.
Note there is deliberately no dirty flag in `vga.c`: `gfx.c` already
tracks the dirty box and `gfx_present()` no-ops when empty, so a second
copy could only disagree with it silently. See `docs/decisions.md`.


## Driving the BARE-METAL machine with the same tools

**`gui_regress.py --host <ip>` runs the GUI tools against a real
machine.** No QEMU, no disk copies, no slots: one machine, one tool at a
time. `local_info.txt` has the addresses (the ASUS is normally up; the
Lenovo is not always).

```
python3 tools/runners/gui_regress.py --host <machine-ip> --logs /tmp/hw
python3 tools/runners/gui_regress.py --host <machine-ip> --only startmenu
SAUNAOS_REMOTE_HOST=<machine-ip> python3 tools/tests/gui/start_menu_test.py   # one tool
```

**The tools are not ported, they are POINTED.** `tools/lib/remote_gui.py`
serves the two interfaces a GUI tool already drives -- `QMPSession` and
`DebugConsole` -- over telnet and TFTP instead of QMP and a unix socket,
and `SAUNAOS_REMOTE_HOST` makes those two constructors hand back the
remote objects. Nothing a tool asks for is emulator-specific: `gui menu
--json` is the same answer from either machine, because `guictl` is the
same `gui` vocabulary reached from a program.

**What hardware cannot do is REFUSED BY NAME, not faked.** A tool that
needs the QEMU monitor (`hmp()`), a held key (`key_down()`) or relative
motion with no target (`move_rel()`) raises
`RemoteUnsupported`, and the runner reports that tool as **N/A with the
reason** rather than as a failure -- "this check needs an emulator" and
"the desktop is broken" are different answers.

Three things that are genuinely different, and that a tool feels:

- **A frame costs about a second**, not tens of milliseconds: the
  machine writes a PNG and this one fetches it over TFTP. And **a whole
  frame is never byte-identical twice**, because the taskbar clock
  ticks -- so a settle compares the box the caller named, or everything
  above the taskbar.
- **The kernel log is not on this wire.** On a VM the klog and the
  command replies share the serial port, which is how `logs()` and
  `events()` see an app's layout report for free; over telnet the log is
  fetched from `dmesg` instead, as the delta since the last look.
- **`inetd` serves FOUR sessions** (`userland/services/inetd/inetd.c`), so a
  process uses exactly one and gives it back. A leaked session is a
  quarter of the machine's capacity, and the next connection is refused
  with `connection closed` and no hint of why.

**A hardware run is a spot-check tier, never a gate** -- one machine,
serial, minutes per tool. It is what answers the questions a VM cannot:
a real backlight, a real panel's modes, real USB and audio, real timing.

**The pointer can be PARKED on hardware** because the warp lives in the
mouse driver (`mouse_set_position()`, reached by `WIN_REQ_WARP_POINTER`
and spelled `gui warp X Y`), not in the emulator. `DebugConsole.
warp_cursor()` uses it on both machines now; the old aim-measure-correct
loop through QMP remains only for a guest whose WM predates it.

**A WARP OUTLIVES THE CHECK THAT MADE IT.** The real pointer stays where
it was parked, and a LATER check's injected `DebugConsole.click()` on a
button can then miss: `w16_gui_test.py`'s Retro Launcher calls button went
red after a new check parked the pointer first -- 3 runs of 4 under TCG
(green once, on a guest that had already run the launcher), 0 of 1 under
KVM, and green with the warp taken out. Which half of the
click it costs is not established. Park only when the check needs the
real pointer (a hover, the wheel, a tooltip), and put it back where it
started if anything follows.

### How long does one operation hold a volume, on the hardware?

**A probe in the FOREGROUND, the load in the BACKGROUND, in ONE
`remote.py exec` session** -- a hang-up ends a background job, so the
two must share a session:

```
python3 tools/dev/remote.py --host <ip> exec "mkdir /k" \
    "mkfiles /k 4000 0 &" \
    "/tests/fslat_bench --path /etc --secs 6 --gap-ms 1 --out /var/tmp/lat.txt" \
    "fg" "cat /var/tmp/lat.txt"
```

**End the session in `fg`**: a job started with `&` is NOT killed when
the session hangs up -- init adopts it and it keeps running, so the next
run overlaps it (2026-11-11, six overlapping `diskbench` runs). **To
probe inside ONE diskbench phase**, write the load's report to a file
and let the probe wait for it -- a `sleep` cannot, since a SEQ-write's
speed varies by tens of seconds run to run on the ASUS's SSD:

```
python3 tools/dev/remote.py --host <ip> exec \
    "diskbench --size 1024 --path /var/tmp/db.bin > /var/tmp/db.txt &" \
    "/tests/fslat_bench --path /etc --secs 6 --gap-ms 1 --during RND4K-write --log /var/tmp/db.txt" \
    "fg" "rm /var/tmp/db.txt"
```

`fslat: during RND4K-write held no` (exit 1) means the probe outlived
the phase: raise `--size` (diskbench's random profiles move 1/8 of it). An NVMe disk needs far more: under `batched` the X99's SM961 finished a 1 GiB RND4K-write in 4.8 s, so its runs use `--size 20G`.
`fslat: calls N avg-us A p99-us P max-us M` is the stat() wait beside
the load; run the same line with no load for the quiet figure, and
compare arms, never absolutes. `stalls reset` before and `stalls` after
gives each syscall's on-CPU time in the same run (sleeps subtracted).
For device work per operation, read `'block_stat.c'::g_stat` over the
kernel debugger before and after (Lenovo) -- that is how a create was
found to be 29.6 reads (`docs/roadmap/bugs.md`). Three traps, all hit once:
- **`storage.sync` is a persistent setting.** A script that changes it
  must restore it, and a run that loses the network cannot -- check
  `config get storage.sync` on both machines afterwards.
- **Give every run its own directory** (`/k<run><arm>`): a scratch
  directory left over makes the next "create" run a rewrite.
- **`rm -r` cannot empty a directory of more than 256 entries in one
  pass** (`docs/roadmap/bugs.md`): loop it until `stat` says the path is gone.


## Interactive runs, and the two extra ISOs

**WHICH MEDIUM A RUN BOOTS, because it is no longer always the ISO.**
`disk.img` carries GRUB and the kernel (`tools/build/install_grub.py`), so an
ordinary `make run` -- and every headless launch through `vm.py`,
`launch_qemu_cmd()`, `boot_smoke_test.py` or `serial_console.py` -- is
`-boot order=c` with **no `-cdrom` at all**. The ISO is still what the
live image IS, and what a release ships.

The choice is DERIVED from the image, by `install_grub.boot_medium()`:
an image with no GRUB on it (one built before this layout) boots the ISO
instead, so an old checkout keeps working. Override with `BOOT=disk` /
`BOOT=cd` on `make run`, or `--boot` on `vm.py`. Two consequences for
testing:

- **`make iso` is still the target to run before a headless test**, even
  though the ISO is not what boots. It is what re-seeds `disk.img` and
  reinstalls the kernel on it; `make all` reaches no medium at all.
  `tools/lib/iso_guard.py` compares against `build/.bootdisk` on a disk boot
  and against `saunaos.iso` on a CD boot, so a stale one is refused
  either way.
- **A tool that builds its own argv still asks for its boot words:
  `qmp_test.guarded_boot_args(img, iso, ports=...)`** -- `partition_test.py`,
  `virtio_boot_test.py`, `ahci_test.py`, `poweroff_test.py`,
  `multidisk_test.py`, `net_test.py` (`run_release.sh` is shell and
  still hardcodes `order=d`). It answers the order from
  `boot_medium()` -- `order=d` plus the ISO for a blank image, `order=c`
  with no ISO for a copy of `disk.img`, which carries GRUB -- and runs
  the guards a hand-built launch used to skip: the stale-ISO refusal,
  the stale-copy warning, and a check on the serial port the tool is
  about to listen on. Omitting the order entirely is the worst option:
  SeaBIOS boots any disk with `0x55AA` at LBA 0 and then hangs inside
  the partition table with no serial output at all.

**`make run` uses `-display sdl,grab-mod=rctrl`, no explicit pointer
device.** Two things worth knowing if you ever touch this line:
`grab-mod` (the key that captures/releases the mouse once grabbed,
here right Ctrl) is an SDL-only display option -- QEMU rejects it
outright on `gtk` ("Parameter 'grab-mod' is unexpected"), which is why
this isn't `-display gtk,...` even though gtk was tried first. And
deliberately NO `-device usb-tablet`/`-device usb-mouse` on this line --
adding an explicit USB pointer device makes QEMU route host mouse motion
to THAT instead of the emulated PS/2 mouse, so a run set up for PS/2
receives nothing and the cursor just never moves. There IS a USB HID
driver now (`kernel/drivers/usb/`), but it is reached through the axis
-- `make run USB=xhci+mouse`, which attaches the controller too -- not
by adding a device to this recipe by hand. Bit an actual user session once (see the commit for build 293's Makefile fix) -- looked exactly like a driver bug, wasn't one.


**The live ISO is a SEPARATE artifact, on purpose.** The
ordinary `saunaos.iso` carries no GRUB module: a 129 MiB one took the
boot smoke test from 1.6s to 7.0s locally and blew CI's 12s timeout
outright, because GRUB reads the whole module off the emulated CD-ROM
before the kernel starts. The live image is 24 MiB now (partial block
groups), so folding it back into the default ISO is possible -- but
measure the boot first. `tools/tests/sweep/live_boot_test.py` drives the live one
(launch with `launch_qemu_cmd(disk=None)`, which omits `-drive`
entirely).


## Driving the desktop: the apps built to be tested against

**Every development and test image boots past First-boot setup**: it is
seeded with `/var/lib/fbs/done` (`tools/build/seed_disk.py --fbs-done`). To see
the wizard on one, `fbs now` at a `#` prompt (it opens on this desktop),
or `fbs again` and restart; `fbs=on` on the GRUB line shows it whatever
the marker says. `tools/tests/gui/fbs_test.py` drives it (`docs/commands/fbs.md`).

**There is a GUI app built to be tested against: "UI Demo"**
(`userland/apps/demos/uidemo/uidemo.c` -- a RING-3 process since Milestone 41's
stage 0; it was `apps/uidemo.c`). One of every Toykit widget at documented,
font-derived, content-relative offsets, and every interaction logged as
one parseable line (`uidemo: button 2`, `uidemo: check alpha on`,
`uidemo: cancel btn`). Combined with the `gui` commands below, a GUI
test becomes drive-and-assert over a single serial wire with no
screenshot in the loop -- and when a click lands on the wrong thing, the
log says which widget it actually hit. Read its top comment for the
layout table and the log grammar before writing coordinates by hand.

**Its ring-3 counterpart is "Shapes"** (`userland/apps/demos/gfxdemo/gfxdemo.c`,
`run shapes` from a Terminal) -- **three scenes, from the toolbar, `1`
`2` `3` or `S`**: a rotating triangle and ellipse, a perspective CUBE
(depth-shaded wireframe, lit, or textured), and the Utah TEAPOT
(`userland/apps/demos/gfxdemo/teapot.c`, drawn through `ugfx_tri3d()` and a depth
buffer). The window resizes, and its toolbar folds the view toggles
into a View menu when narrow. The log grammar is one line per state
(`gfxdemo: aa off`, `gfxdemo: scene teapot`), and the layout log
carries `gfxdemo: layout canvas <x> <y> <w> <h>` plus the toolbar's
`toolbar.button <i> ...`, `toolbar.more` and open-menu
`toolbar.item 0 <i> ...` rects -- click those rather than deriving
positions from the canvas rect. Use it as the known target when testing
`kernel/lib/geom.c`, `uui_canvas`, `ugfx_tex.c` or ring-3 drawing generally;
`tools/tests/gui/gfxdemo_test.py` drives it. **A ring-3 app's diagnostics go to
`sys_eprint()` (stderr), not `sys_print()`** -- stderr reaches the
kernel log and `dmesg`, where a test can read it, while a GUI client's
stdout goes nowhere useful (it has no terminal attached) and a spawned
process's stdout goes into its parent's pipe.

**`tools/lib/gui_debug.py` -- ask the WM what it's doing, instead of
measuring a screenshot.** The serial debug console has a `gui` command
family now (`userland/apps/system/toywm/wm_debug.c`'s `DEBUG_CMDS` table, which
`gui help` prints; each handler lives in the `wm_debug_*.c` file for its concern),
live while the desktop is up:

```
gui windows [--json]     rects, content rects, z-order, focus
gui probe X Y [--json]   which window/region is at a point, and what overlay would take the click
                         -- plus the CLIENT'S OWN NAME for the widget there, when it reports one
gui widgets [title]      that client's named controls, content-relative and in screen coords
gui click X Y [BUTTON]   BUTTON is 1-5: left, right, middle, side, extra (NOT X11's numbering)
gui taskbar              the strip, toywm's half (`gui taskbar --json` below)
diag start menu          the Start menu's rows, from the desktop shell, as JSON in its
                         window's coordinates; `DebugConsole.menu()` has them on the screen
gui ctxmenu [--json]     the OPEN right-click menu's rows, same shape as Start's
gui state [--json]       overlays, cursor, armed drag/resize/press, damage rect
gui damage [verify on|off]  the damage rect; verify catches missed damage
gui open <App>           open a window directly -- no Start-menu clicking
gui dialog [--json]      the open confirm dialog's message and button CENTRES
gui prompt [allow|deny|ask]  privd's questions answered unseen, or shown (toywm's wm_priv.h); enter_gui() sets allow
gui leave [--json]       the Leave page: phase, focus, every control's centre,
                         and the apps it asked to close
gui leave run desktop    Restart desktop, as Software asks for it
gui leave dry on|off     make its final action a `leave: would ...` log line
gui compositor [--json]  the registered compositor pid, queue depth, drops,
                         the client ping round trip, and WHAT A FRAME COST --
                         full-screen and damage-limited kept apart, since they
                         differ by an order of magnitude -- and where it went:
                         desktop, icons, shadow, glass, chrome, client, taskbar,
                         overlay, cursor, present (userland/apps/system/toywm/wm_prof.h); the
                         desktop's wallpaper pixels and the client and present
                         copies' pixels, to set against `/tests/membw`'s GB/s;
                         p50/p90/p99 of each bucket's last 1024 frames, and the
                         frames past one 60 Hz refresh (16.7 ms), and those
                         composed within a refresh of the frame before
gui compositor reset     zero the frame-cost stats, to scope a measurement to an
                         interval instead of averaging since boot
gui simd [off|sse2|auto] which pixel loops the compositor runs (ui/ugfx_pix.h);
                         every tier draws the same bytes, so time `gui
                         compositor` with each in one boot. Programs started
                         after it inherit the choice
gui fb [--json]          the framebuffer grant: scanouts, back index, flips;
                         --json adds age_ms, since the last present (-1: none)
gui layout [--json]      the keyboard layouts: the list, the active one, the
                         Super+Space pick, where to click (each row's `top`,
                         which Back must end above), the tray item as the shell sent it
gui remote [--json]      the remote-desktop tray item: where the shell drew it;
                         the sessions, the page's rect and `list_y` (its first row)
                         are the shell's half
gui battery [--json]     the battery: the charge, state, time left, the low notice,
                         the lid -- open, closes acted on, the last action; the
                         icon and ink and the bar's rect are the shell's half
gui thermal [--json]     the hot notices: the zone nearest its critical trip (its
                         reading and trips, mC), slowing, and which notice is up
gui switcher [--json]    Alt+Tab and Snap Assist: the pick, whether the card has
                         drawn, each window's cell and thumbnail, the assist zone,
                         and the last switch's Alt hold (last_ms, last_drawn)
gui snaplayout [--json]  Snap layouts: the card, the lit zone, each zone's rect
gui dnd [--json]         the held drag's image: active, count, its icon, the chip
                         (what a release would do) and its box, whose answer it is
gui pins set [id...]     the taskbar's pins, exactly these, in order (`gui taskbar
                         --json` reports them in `pins`, beside the window `buttons`)
gui quick [--json]       Quick Settings: the card or the page in its place, the
                         tray group button, Back, the header's screenshot,
                         settings, lock and power buttons and battery, each
                         tile (on, disabled, hidden, its status line, its
                         chevron) and slider (level, track, chevron); the
                         person's `order` ("-" hidden), `editing`, and the
                         edit page as `editor` (Back, Reset, each row and
                         its switch)
gui notify [--json]      notifications, the compositor's half: unread, Do Not
                         Disturb, the clock's mark (0 none, 1 unread, 2 DND),
                         rows kept, the clock's rect. DebugConsole.json() adds
                         the desktop shell's `diag start cards notify`: the
                         history newest first (each row's rect and x while the
                         clock's card is up), the capsule's body and chevron,
                         Clear all and the durations menu (its first row)
gui spawn PATH [args]    run a ring-3 binary directly -- no Terminal in the loop
gui watchdog [<ms>|off]  slow-frame threshold, plus how often it fired and
                         what frame work waited on (disk, lock, the CPU)
gui frameio [trace on|off]
                         what the WM's own thread read -- config files, icon
                         decodes, and fs_calls: EVERY filesystem call (the
                         kernel's io watch, PR_SET_IOWATCH) -- refreshes, the
                         worker's queue, the wallpaper, and the sized bold
                         faces a draw rasterized itself (fonts_inline) or the
                         worker built (fonts_installed). `trace on` logs each
                         frame phase's calls and has dmesg's `iowatch:` lines
                         name every one
gui pingtimeout [<ticks>] not-responding timeout -- a TEST LEVER, see below
gui evline [<events>]    the input backlog's cap per client -- a TEST LEVER
gui kill PID             end a process -- `gui spawn`'s counterpart
gui endtask PID          Task Manager's End Task: PID's windows asked to close,
                         as a batch (no raise, no focus change)
gui resize W H           the FOCUSED window's CONTENT size, by the configure/ack
                         path -- the one way a test can SET a size: an injected
                         grip drag is not tracked across frames and lands short
gui click X Y | gui rclick X Y | gui drag X1 Y1 X2 Y2 [STEPS [HZ]]
gui key <c|0xNN> [up] [shift|ctrl|alt|altgr|super]   one character or a code: a NAME
                         (esc, f4) is refused in silence, so DebugConsole.key() raises on one;
                         a control code only Ctrl makes (0x13) gets Ctrl added, as a keyboard
                         sends it -- an accel= matches modifiers exactly. Ctrl+H, I, J, M are the
                         LETTER (`gui key h ctrl`); `gui key 0x08 ctrl` is Ctrl+Backspace
gui move X Y             a hover point for ONE frame; `gui warp X Y` PARKS the real pointer
gui hold 1|0             the left button down at the real pointer, so a drag can be looked at
                         half way (`gui warp` moves it); let go by itself after 30 s
gui wheel N              wheel notches, + up / - down
gui toast TITLE          a pop-up in the corner, not kept; it counts as the input `gui watch`
                         times from (`card_latency.py --toasts`)
gui input STEP; STEP...  a sequence the WM times in guest time, answered as a ticket
gui sync [TITLE]         the clients the input reached answer once it is presented
gui wait ... | gui waited TICKET   a condition the compositor decides, as a ticket
gui close N | gui apps   close window N politely; the app registry
gui tooltip | peek | login | osk [key CAP] | emoji | icons   the desktop's other surfaces
gui calendar | volume | brightness | network | drives        the tray's other cards: the
                         compositor's half (up, the item's rect as the shell sent it,
                         `tray_hidden` when it drew none); DebugConsole.json() adds the
                         shell's `diag start cards NAME`, the card in screen
                         coordinates and what the icon shows
gui latency [reset] | frames [reset] | pacing [on|vblank|refresh|off] | present [full|hold on|off]
gui idle [start|stop|screenoff] | background   the idle clock and saver; the live-wallpaper client
gui shell [open|close|desk on|off]   the desktop shell's pid and its Start: down, opening or up, its rect, as JSON;
                         `win`, the window list published to it (generation, serial, rows) and
                         the buttons' rects it sent (Start's box as seq 0); `bar`, the strip's
                         surface: its rect, whether it shows, where the tray starts, and
                         `tray_rects`, the tray's rects as it sent them ([key, x, y, w, h], in the band);
                         `desk`, the desktop's icons' surface: whether it is on and shows, its rect
                         and the work area, whether it has the keys, `tiles`, how many of its
                         32-pixel tiles have ink. `desk on|off`: the icons drawn by the shell and
                         not by toywm -- a TEST LEVER, off from the start
gui taskbar [--json]     the strip, toywm's half: the band, the panel, the settings, where the
                         tray starts and the show-desktop strip as the shell sent them, each
                         listed window's open_seq and `gui windows` number (`nth`);
                         DebugConsole.taskbar() adds the shell's half under the keys this
                         report carried when toywm drew the whole strip
diag start taskbar       the strip as the shell laid it out: Start, the buttons, the pins, the
                         overflow button, the hover, a drag, Super's numbers, the tray (`tray_x`,
                         `tray_pressed`, `show_desktop`, each item's rect, the clock, what each
                         icon shows), in screen coordinates, as JSON
diag start bar           the strip's surface as the shell has it: what it was told (size, place,
                         edge, insets, the bar's thickness, glass), where its tray starts, the last
                         pointer event it heard and its press, click and redraw counts, as JSON
diag start desk          the desktop as the shell has it: what it was told, the last pointer event
                         and its press, key and drop counts, frames and how many were partial,
                         `painted`, the last one's area, the selection, the hover, its open menu's
                         levels (`menu`) and the question it is asking (`ask`), as JSON
diag start icons N       the desktop's icons from the Nth on: name, kind, art, box on the screen,
                         selected, hovered, renaming, target, thumb; the icon size and what a drag
                         resting there would do (`drop`); `next`, where to go on from, -1 at the end
                         (a reply is 16 KB: `DebugConsole.desktop()` asks for them all)
diag start windows       that window list as the shell last read it (base/uwinview.h), as JSON
diag start win OP SEQ    the shell asks OP (click, activate, minimize, close, close_app) of
                         window SEQ (its open_seq) -- a TEST LEVER
gui desklets             the desklet host's pid and each desklet's rect, its card's, blur, focus, whether it is out of sight and its last frame's number, and the guide lines shown, as JSON
gui watch X Y W H | ID | off ID|all   a rect of the COMPOSED frame, hashed after every
                         frame that drew into it, a change recorded with its frame,
                         its time and `in_us`, the microseconds since the loop took the
                         last injected event -- `DebugConsole.pictures()`, for a test
                         about motion; `start_latency.py`, for one about speed
gui pinginterval [<ticks>] how often every client is asked -- a TEST LEVER
gui help                 every subcommand, grouped -- the same table that dispatches them
```

**`gui pingtimeout` exists to make a test faster, and that is a
legitimate reason.** The WM marks a client not-responding after 3
seconds (`wm_internal.h`), and `tools/tests/gui/forcequit_test.py` waits that out
about ten times -- which made it a 72-second tool and therefore the whole
GUI suite's wall-clock floor, since a fan-out's wall clock is its slowest
item and not its total. The timeout's VALUE is not what that tool
asserts (its own docstring already treats raising it as a positive
control), so it turns it down to 0.4s and finishes in 34s, taking the
suite from 76s to 61s. Two rules if you use it: the tool must ASSERT the
knob took, or every wait silently becomes shorter than the thing it is
waiting for and the tool fails looking like the feature is broken; and
any negative check ("no dialog appears") must wait a MULTIPLE of the
timeout, so shrinking it cannot quietly weaken the proof. It is
deliberately not a registered setting -- it has no user-facing meaning,
and a persisted value would change how the desktop treats a slow app on
every later boot.

`gui spawn` is the ONLY way a test starts a client now -- since M41's
stage 0 there is no kernel-space Terminal to type `run <name>` at, and
`gui open Terminal` spawns the ring-3 one, whose window does not exist
yet when injected keys arrive. `DebugConsole.spawn(path, title)` wraps
it, waits for the window's first frame, then `gui sync`s that window,
so the app is idle when it returns (only a client that cannot answer
gets a short grace); a capture taken before the first frame reads
DESKTOP through the window's rect. It also takes ARGS now (`gui spawn /tests/spin_test 40`).
It is the one to reach for when a test needs a ring-3 client:
`gui open` can only launch what is in the app registry, so tests used to
open a Terminal and type at it, dragging that Terminal's allowlist, its
pending-process slot and its shell into a test about something else --
and a client that never exits could not be tested at all, because the
Terminal that spawned it then could not be closed. `gui dialog` reports
the confirm dialog's buttons; do not scan for them by colour, which
assumed "Yes"/"No" sizing and breaks on "Force Quit"/"Wait".

`rclick`/`ctxmenu` are newer than the rest and exist for a specific
reason: no test could open a context menu at all, which is how its
Close row went on destroying ring-3 windows without their close
handshake while the X button beside it asked politely. Use
`DebugConsole.ctxmenu_row("Close")` rather than deriving a row from
`item_h` -- and `window_row("Minimize")` for a window control, which a
taskbar button's jump list keeps under More. And note `gui key` takes modifier words -- `gui key 0xf794 alt`
is Alt+F4, which is the only way to close a window from a test now that
Esc doesn't.

**A FLIP-CAPABLE DISPLAY HAS A BUG CLASS A SCREENSHOT CANNOT SEE, AND
`gui present full on` IS THE LEVER FOR IT.** When the display flips
between several buffers, the buffer being painted is two or three frames
stale, so a damage-limited paint must ALSO repaint everything that
changed since that buffer was last touched -- the buffer-age union in
`ugfx_screen_present()`, over a 4-entry damage ring. Two things make it
invisible here:

- **It runs only where the display flips** (`buffers > 1`; `lsdisplay`):
  virtio-gpu, the bare-metal ASUS, and `-vga std` in a mode three buffers
  of which fit its video memory -- the suite's boot mode does. A QMP
  screendump there is of the buffer being shown, so a stale one IS in it --
  if it is still shown when the dump is taken. What is wrong only between
  two commands of one present is not: a zero count of odd screendumps said
  virtio-gpu was clean while QEMU's window flashed the old frame at nearly
  every large change. Ask the device for the ORDER (`trace-event
  virtio_gpu_cmd_* on` over QMP, `virtio_gpu_test.py`).
- **An ordinary screenshot cannot show it, and TAKING one repairs it.**
  `wm_screenshot.c` copies the compositor's BACK buffer -- which is
  always complete -- having first called `wm_render_frame()`, and it
  sets `redraw_pending` afterwards. So the capture is of a surface the
  bug does not affect, produced by an action that heals the screen.
  **`screenshot --scanout` (`remote.py screenshot --scanout`) is the
  one that can**: it renders nothing and copies the buffer last
  presented. `gui present hold on` is its lever and positive control --
  presents stop, so a window opened then is in the back buffer and not
  on the screen; `screenshot_test.py` asserts the scanout capture shows
  the screen and the ordinary one does not.

The symptom, reported from the ASUS 2026-09-19, is a window that opens
with most of it missing, or a drop shadow on one side only, righting
itself within a second -- the taskbar clock sets `redraw_pending` once
a second, and that full repaint is the heal. `gui present full on`
bypasses the union and presents the whole screen every frame; if the
symptom stops, the defect is in the catch-up, and if it continues it is
further down (the kernel's `WIN_REQ_FB_PRESENT` or `intel_flip`). It
reports `buffers=` too, because the lever does nothing with one buffer
and that is the first thing to check when it seems inert.

**`gui damage verify on` catches the WM's worst bug class.** The
compositor only repaints declared damage, so anything that changes on
screen without being declared leaves stale pixels -- no crash, no
assertion, often visible in one interaction only. Verify mode renders
every frame twice (damage-limited, then unrestricted) and reports any
differing pixel with coordinates. It found four real bugs in its first
minute. **Read the whole report line before believing it**: it also
carries the diff's BOUNDING BOX (63 px are a caret, a border or a
scrollbar depending on their extent) and a verdict from a THIRD render
of the same frame -- `scene stable (real missed damage)` means the
comparison is trustworthy, `SCENE UNSTABLE -- verdict void` means
`render_scene()` disagreed with itself and the report proves nothing.
**`scene stable` is not proof for anything ANIMATED**: the third render
can land after a tween has ended and agree with the second, so a draw
reading the clock reported as real missed damage, and only under a
loaded host (the taskbar's glide, 2026-11-18). `gui damage verify skew
<ms>` (`damage_verify(skew_ms=)`, 0..100, cleared by `verify off`) takes
the reference render that much later, which makes such a draw differ on
every animated frame.
See `docs/decisions.md`. Turn it on whenever you touch drawing, damage, focus or
chrome; `docs/gui-guidelines.md` has the invariant it enforces.

Reach for this BEFORE QMP for anything that isn't literally about
pixels: it returns facts you can assert on rather than an image to read,
and `DebugConsole.menu_row("Terminal")` gives the real row centre
instead of `gui_flow.py`'s hardcoded menu arithmetic. Two things to
know: injected input enters at the WM loop **below the PS/2 driver**, so
it exercises WM/app logic and proves nothing about the mouse driver; and
it is **asynchronous** -- call `DebugConsole.settle()` before asserting,
because a command dispatched from inside `wm_run()` cannot block waiting
on `wm_run()`.

**`DebugConsole.capture_panic()` is how you read a dying guest.** A
panicking kernel never returns a prompt, so the normal command/response
cycle cannot complete and every read looks like a timeout; sending an
empty line and taking what arrives before the read gives up is the
panic block. **Do NOT open a second connection to the serial socket** --
the console already holds it and the new one receives nothing, which
cost three attempts before the helper existed.

**`settle()` POLLS, and don't replace it with a sleep.** It waits on
`gui state`'s `pending` (the WM's own undelivered-event count) rather
than sleeping a fixed interval, because the loop is not a metronome: a
drag takes ~110ms normally and ~800ms under `gui damage verify on`, and
the number moves again with font size, window count and display driver.
The fixed sleep this replaced didn't fail loudly -- it let windows move
between a `gui windows` read and the command using those coordinates, so
drags grabbed the wrong thing and a damage test reported a different bug
on each run of the same script. **Also: `click()`/`drag()` return
`events()`, which filters to the `uidemo:` prefix and will silently drop
a `wm:` line** -- use `logs()`/`damage_bugs()` for anything the kernel
logs. Both traps cost a session real time; see `docs/decisions.md`.

**DELIVERED IS NOT DRAWN, so `settle()` then ASKS (`gui sync`).** The
queue reaching zero says the WM handed the input on, not that the app has
handled it and its frame is on the screen -- the old fixed 0.25 s grace
after it was a guess, short under load. `gui sync` queues `WIN_EV_SYNC`
behind the input to the clients holding the keyboard and the pointer;
uapp answers once that loop's frame has been presented, and the WM marks
it done once the frame is composited (`gui state`'s `sync`). Measured on
the counter demo: 0 stale labels in 20 clicks with it, 4-5 in 20 with the
old wait and no grace (`tools/tests/gui/sync_test.py --positive-control`).
**The app answers only once it is IDLE** -- nothing a worker still has
to post, no `uworker` job, no animation asking for another frame, nothing
marked `uapp_work_begin()` or under the wait cursor, no `uui_webview`
page still loading or frame owed, no `uapp_thread_start()` job still
running, and the app's own idle check if it set one
(`uapp_set_idle_check()`: w16's emulated program) -- so **no grace
follows an answered sync** (it cost 29% of the suite, 2026-11-18).
`settle(x)` still waits `x` on top for a caller that asks. Work in ANOTHER
process is the test's to wait for: a program with no window (wait for it
to exit), fontd re-rendering for a new scale (`wait_scale()`); poll what
you then assert (`harness.poll()`). Every uapp program answers, one with
no toplevel of its own (`UAPP_NO_TOPLEVEL`: SDL's driver, w16) included;
a client that does not answer (not uapp) is waited out for 3 s and then
the old 0.25 s; `settle(sync=False)` is the old wait. **`logs()` and `events()` wait for the log port by a
`mark`** (a debug-console command that writes a line to the kernel log),
not a pause.

**THE RACE AMPLIFIER finds the waits that are still missing**:
`gui_regress.py --race-delay 300` sets `desktop.test_race_delay` for each
tool, and every app then holds a background result back 300 ms -- a
worker's `uapp_post()`, a `uworker` job, w16's program taking input -- at
most once a second (`base/urace.h`), so a test racing such work fails
EVERY run instead of one in six. Shown on the Image Viewer's decode race:
1 failure in several runs without it, 3 in 3 with it. A failure under it
is either work the app does not count (count it: `uapp_thread_start()`,
`uapp_work_begin()`) or a test reading once (`check_eventually()`).

**A WINDOW, A WIDGET, A CLOSE OR A SETTING IS WAITED FOR BY THE WM, NOT
POLLED WITH THE HOST'S CLOCK** (`docs/design/gui-test-sync-design.md`): `wait_window(title,
pid=)`, `wait_widget(title, name)`, `wait_gone(title)`, `wait_settings()` -- `gui wait`
answers a ticket, the WM decides the condition every frame, and a `--pid`
that exits fails it at once. `spawn()` uses it, with a 60 s default that
only a hang pays. **Never write a tool-local `SPAWN_TIMEOUT_S = 15` and a
`window()` loop**: that host deadline was the first kind of flake in the
2026-11-05 measurement (12 of 77, every one in a parallel run). A loop on
a LOG LINE only the app can say is the exception -- wait for the window
first, then give the log poll a generous timeout (several older tools
still pair the two under one 15 s; stage 4 of the design doc).
`sync(title=...)` also asks a window that is neither focused nor under
the pointer. A condition only the app's own log can say (a layout PART,
a page loaded) is polled on what is asserted, with a generous timeout --
the poll ends the moment it holds.

**A `sh PROGRAM` REPLY GETS 60 s, AND ONE CUT SHORT IS PRINTED**
(`gui_debug: no prompt N s after 'sh devctl' -- the reply is cut short`):
a guest program under the parallel suite runs past the console's 6 s, and
a check parsing the empty reply used to fail with nothing in its log to
say so. Read that line first when a check that parses `sh` output fails.

**A TAP, A HOLD OR A HELD DRAG IS ONE `gui input` SEQUENCE**
(`dbg.input("key 0x09 alt; keyup 0xf798")`, `dbg.tap(k, hold_ms=)`): the
WM times the gaps by the guest's clock and keeps a pressed button down
through a `wait`. Two `gui key`s, or QMP's press and release around a
host sleep, are timed by the host -- under load a tap is a hold and a
0.3 s hold is nothing. Keys and clicks in one sequence arrive in the order
written, with no `wait` between.


## The fast boot check, and CI

**`tools/tests/gate/boot_smoke_test.py`** -- a fast, non-GUI boot check: boots the
machine headlessly (the disk, or the ISO for an image that cannot boot
itself), watches `serial.log` for the expected kernel
init sequence (or a `PANIC:`), then presses the ACPI power button over
QMP once init is up and requires the guest to power ITSELF off; exits
0/1 in a few seconds. No mouse/keyboard, no screenshots. Use this as the first check for a
kernel/driver-level change (a new driver, a filesystem backend, a
syscall) -- it answers "does it still boot cleanly," which is most of
what those changes need verified, much faster than the full QMP
GUI-testing dance below. It does NOT replace QMP testing for anything
that touches rendering, input, or window behavior -- a clean boot log
says nothing about whether a button is drawn in the right place; see
its own module docstring for the same division stated in code.

**GitHub Actions (`.github/workflows/build.yml`)** runs `make clean &&
make all && make iso` plus `check_deps.py`, `check_layout.py`,
`boot_smoke_test.py`, `ktest_run.py` and `usertest_run.py` on a
release tag and on demand (`gh workflow run build.yml`) -- not on every
push, since 2026-08-19. What it answers is whether a CLEAN CHECKOUT
builds on someone else's machine; it does not replace `preflight.sh`
before delivering a change. A Claude Code cloud session is the other
clean Ubuntu build, and `docs/guides/development-setup.md` says how it differs
from the bare-metal box.


## Debugging with GDB

**Two stubs, and they answer different questions.** `make debug` boots
frozen at CPU reset (`-s -S`) under QEMU's own GDB stub -- the EMULATOR
stopping the CPU, so it reaches the first instruction and a machine too
wedged to run anything, but only in QEMU:

```
gdb build/kernel.bin -ex "target remote localhost:1234"
```

The KERNEL's own stub (`kernel/debug/`, `docs/design/kdebug-design.md`) is the
one that works on bare metal, because the kernel itself speaks the
protocol -- Linux's KGDB. It is armed by `kdebug=ttySN` on the boot line
and nothing else:

```
make run KDEBUG=1                                   # COM2 as localhost:1235
gdb build/kernel.bin -ex "target remote localhost:1235"
```

Or over the NETWORK, the transport a laptop without a serial port needs
-- a second e1000 the debugger owns, keyed UDP, and a bridge that carries
GDB's TCP to it:

```
make run KDEBUG=net                                 # terminal 1
python3 tools/dev/kdebug_bridge.py                      # terminal 2; key from build/kdebug.key
gdb build/kernel.bin -ex "target remote localhost:1235"
```

**Load the helpers**: `gdb -x tools/gdb/saunaos.py build/kernel.bin ...`
gives `toy-dmesg [N]`, `toy-ps`, `toy-symbols`, and a `bt` that
continues past `isr_common` into whatever the interrupt landed on.
`toy-symbols` loads every kernel module (so `break e1000_transmit`
works) and the selected thread's program and libraries -- `thread N`,
`toy-symbols`, `bt` goes from the scheduler through the syscall into
that program's `main`, with source lines. `info threads` lists
every process by name and state, and `thread <Id>` then `bt` shows where
that one is parked -- through its syscall, down to its user-space PC.

`remote put build/kernel.bin /boot/kernel.bin`, then `continue`,
replaces the kernel over the debugger's own link: the stub stages the
file and `/bin/kdfiled` writes it once the machine runs, keeping the old
one as `kernel.old` (`docs/design/kdebug-design.md`, "Files through the
debugger"). `toy-dmesg` then shows its `kdfiled wrote` line with the
SHA-256.

Attaching stops a RUNNING kernel (the first packet is a break-in), `^C`
breaks in again after `continue`, and a kernel fault or panic stops in
the debugger at the faulting frame before the panic runs. It answers
`qOffsets`, so GDB relocates `kernel.bin`'s symbols to the KASLR base
by itself. `break`, `hbreak`, `watch`/`awatch` (four hardware slots;
x86 has no `rwatch`), `stepi`, `x`, `set var` and `bt` work -- `bt`
stops at `isr_common`, the interrupt frame, unless the helpers are loaded. Headless: `tools/lib/vm.py --kdebug`
adds a COM3 socket (`.vm[.N].kdb`) for an image carrying
`kdebug=ttyS2`, and `--kdebug-net` the debugger's own e1000 (host udp
51000+N); `tools/tests/sweep/kdebug_test.py [--net]` drives either.

`CFLAGS`/`USERLAND_CFLAGS` both carry `-g`, so `kernel.bin` and every
userland ELF have real DWARF. Kept at `-O2` deliberately -- same binary
as every other build, so some locals show as "optimized out".

**A STALL, NOT A CRASH: ASK WHO IS RUNNING.** A guest that stops
answering for seconds has a state worth reading while it is stuck. Boot
it with the kernel's stub (`make iso KCMDLINE="kdebug=ttyS2"`, then
`vm.py --kdebug`), attach when the stall starts, and `toy-ps` plus
`thread apply all bt` say which process runs and where everything else
sleeps. Without the stub, QMP's `info registers` sampled a few dozen
times gives RIPs: resolve a kernel one against `build/kernel.bin`
minus the boot log's `kernel relocated +0x...`, a user one against the
library bases `pmap <pid>` prints. Samples in `clockevent_idle_halt`
mean the machine is WAITING, not busy. (One such stall was `config`
doing 2,968 syscalls just under the debug console's timeout --
`session-diagnosis.md` in the feature-workflow skill has the story.)

**Record and replay**: `vm.py --record FILE start` records a slot under
QEMU's icount record/replay, and `vm.py --replay FILE --replay-gdb 1236
start` replays it under QEMU's stub, stopped -- so `continue` reaches the
same failure at the same instruction every time. One CPU only, and not
GUI tests yet; the traps are in `docs/tools/lib.md`, "`vm.py --record`".

**A failed check keeps the guest's state**: a test's first failed check
writes a failure bundle -- klog, `dmesg`, `ps`, `cpus`, `lockstat`, the
window list, CPU registers and an unsettled screenshot -- before the guest
goes away, to `$SAUNAOS_BUNDLE_DIR` (`gui_regress.py --logs DIR` puts it at
`DIR/<tool>.bundle`) or the test history's `bundles/`. Read it before
re-running (`docs/tools/lib.md`, "`failure_bundle.py`"); for "which commit
broke it", `tools/dev/bisect_build.py`.

## Testing in QEMU headlessly, via QMP

**First: is this actually a GUI change?** If not, `tools/lib/vm.py` (above)
is faster and gives you text you can assert on instead of a screenshot
you have to read. The order of cheapness is
`boot_smoke_test.py` (does it boot) -> `make test` / `vm.py exec` (does
it work) -> QMP (does it look right). Reach for this section when the
answer genuinely depends on pixels -- widget layout, rendering, mouse
behaviour, window chrome -- because a text transcript says nothing
about any of those.

There's no interactive display in this environment, so GUI testing
goes through QEMU's QMP socket: launch headless, drive keyboard/mouse
via QMP commands, `screendump` to prove it visually.

**Use `tools/lib/qmp_test.py` -- don't rederive this from scratch.** It's a
committed, working helper module (`QMPSession`, with `goto()`/`click()`/
`drag()`/`wheel()`/`mouse_down()`/`mouse_up()`/`recalibrate()`/
`send_key()`/`send_text()`/`screenshot()`) built from exactly this kind
of testing, with the gotchas below already handled. Past sessions each
independently hand-rolled similar scripts, never committed them, and
paid the cost of hitting these gotchas fresh each time -- that's why
this module exists now. Import it
(`sys.path.insert(0, "tools"); from qmp_test import QMPSession`) rather
than writing new inline socket/JSON code, and add to it (rather than
writing a one-off script) if you need a capability it doesn't have yet.

The gotchas it already gets right, for when you need to know why:

- **Launch via `tools/lib/qmp_test.py`'s `launch_qemu_cmd()` -- call it (or
  copy its returned command verbatim), don't hand-roll a
  `qemu-system-x86_64` invocation from scratch. A machine it cannot
  express (no display head, a serial socket, an AHCI HBA, a NIC) builds
  its own argv around `guarded_boot_args()`, never around a literal
  `-boot`.** It returns a command
  backgrounded with `-daemonize -pidfile <path>`, not a plain `&` or a
  `setsid nohup ... & ); disown -a` -- a bare `&` tied to one Bash tool
  call's shell gets killed when that call returns, and `setsid
  nohup`-style detaching (an earlier approach, superseded) turned out
  to be unreliable in at least one sandboxed environment (spurious
  non-zero exit codes on the launching call, the process not actually
  surviving to the next tool call). QEMU's own `-daemonize` avoids all
  of that -- it forks, detaches, and returns control immediately, no
  shell job-control subtlety to get wrong. Hand-rolling the command
  instead of using `launch_qemu_cmd()` is also how a QMP port mismatch
  happens silently: `launch_qemu_cmd()`/`QMPSession()`/`GuiFlow()` all
  default to port 4445, but nothing stops a hand-typed `-qmp
  tcp:127.0.0.1:4444,...` from picking a different one -- the failure
  mode is a flat `Connection refused` when the session tries to
  connect, not an obviously-QEMU-related error.
- **`GuiFlow(qmp_port=4445)` constructs its own internal `QMPSession` --
  don't create a `QMPSession` yourself and pass it in.** `GuiFlow.
  __init__` takes a port number (or other `QMPSession` kwargs), not a
  session instance; passing one positionally fails with a confusing
  `TypeError` inside `QMPSession.__init__` rather than an obvious
  "wrong argument" message. Access the session it already made via
  `flow.session` (e.g. `flow.session.screenshot(...)`,
  `flow.session.recalibrate()`) instead of holding a separate one.
- **Don't chain a `pkill` with further commands in the same shell
  invocation** (e.g. `pkill -f qemu-system-x86_64; rm -f qemu.pid; ...`
  or piping its result into a launch command) -- `pkill` exits 1 when
  nothing matched (nothing to kill is the common case, not an error),
  which trips `errexit` and aborts the rest of the chain with a
  spurious-looking `exit code 144`, even though every individual
  command in it would have worked fine run separately. Run `pkill` (or
  skip it entirely and check `ps aux | grep qemu` first) as its own
  Bash call, then launch fresh in a separate call.
- **Use `-serial file:/path/to/serial.log`, not `-serial stdio`** for
  most testing (kernel boot/test output is easy to `tail`). But note
  some userland tests (`echotest`) block forever reading from the
  serial port when it's a plain file with nothing on the other end --
  that's an environment limitation of headless testing, not a kernel
  bug, if a test hangs with no
  further output.
- **Do NOT pass `-display none`.** It disables the display head
  entirely, which silently breaks `input-send-event` mouse routing --
  clicks and moves return `{"return": {}}` (success) but never reach
  the guest. Use `-vga std -vnc :N` (no `-display none`) instead; VNC
  doesn't need an actual client connected, it just needs to exist as a
  head for input routing to work.
- **That VNC head is also how the user WATCHES a headless run live**, and
  it needs no setup or flag -- the head is always there. The display
  number is derived from the VM slot: `vm.py start` (slot 0) and
  `qmp_test.py`'s `launch_qemu_cmd()` default are `:5` (TCP 5905),
  `vm.py --instance N` is `:5+N`, and `gui_regress.py`'s four parallel
  slots are `:5`-`:8`. Any viewer works (`remmina -c vnc://localhost:5905`
  is what's installed on the maintainer's machine -- but that URI form
  cannot be view-only; use `tools/dev/watch_vm.sh` below, which launches a
  saved profile that is). **View-only matters**: a connected viewer's real mouse motion goes into the same
  emulated PS/2 device the synthetic input uses, and the two fighting
  looks exactly like a flaky test rather than like interference.
  Attaching or detaching mid-run is free.
- **Mouse input:** the default headless launch has a PS/2 mouse and no
  USB at all -- never add `-device usb-tablet` or a bare `-device
  usb-mouse` to a test launch by hand (same reasoning as `make run`'s
  comment above -- it's not a "wrong device" ergonomics thing, it
  actively breaks routing).

  **AMENDED, now that there IS a USB HID driver.** The rule stands for
  every tool written against PS/2, but the reason has changed and it
  matters which. It is no longer "the guest cannot read a USB pointer"
  -- `kernel/drivers/usb/` reads one fine. It is that **QEMU moves
  input routing to the USB device the moment one is attached**: a
  `usb-kbd` takes the keyboard from PS/2 immediately, and a `usb-mouse`
  takes the pointer as soon as the guest driver polls its endpoint. So
  attaching either to a tool written for PS/2 silently deprives it of
  input, which reads exactly like a guest bug.

  The supported way in is the axis -- `USB=xhci` / `USB=xhci+mouse` /
  `USB=xhci+hub` (keyboard and mouse behind a `usb-hub`) on
  `make run`, `--usb` on `tools/lib/vm.py` -- off by default for precisely
  this reason. `tools/tests/sweep/usb_test.py` is the one tool that uses it, and the
  routing switch is what makes it self-controlling: with `usb-kbd`
  attached, a broken driver means no keystrokes reach the guest at all.
  QMP's `input-send-event` also takes an optional **`device`**, so a
  test can aim at `-device usb-kbd,id=usbkbd` by name rather than
  relying on which handler QEMU picked. `usb-tablet` stays unused: it is
  absolute, would need `input_report_abs()` scaling, and virtio-tablet
  already covers that. `QMPSession.goto()`/`click()`/`drag()` use
  `input-send-event` with `rel` axis events against the default
  emulated PS/2 mouse, tracking cursor position client-side since
  there's no absolute cursor query. `wheel()` sends synthetic
  `wheel-up`/`wheel-down` button press/release pairs -- QEMU's
  IntelliMouse PS/2 emulation reports the scroll wheel that way, there
  is no separate scroll event type.
- **Cursor position drifts across separate `QMPSession`s that share an
  already-open GUI session** (a previous script left GUI mode running
  instead of pressing Esc back to the shell). Each new session assumes
  the cursor starts at (640, 360) without querying the guest's real
  position, so if the real cursor moved since, every `goto()` lands
  offset from where it should -- looks exactly like a click "not
  registering." Fix: call `session.recalibrate()`, but ONLY in scripts
  that are reusing an already-open GUI session rather than entering it
  fresh -- and if a script does both (enters GUI mode itself, and
  wants to recalibrate), the recalibrate call must come AFTER "gui" +
  Enter, never before (the guest's mouse device isn't even enabled
  until `mouse_init()` runs as part of entering GUI mode, and that
  same call resets the cursor to screen center deterministically,
  which is why (640, 360) is the default in the first place). See
  `recalibrate()`'s own docstring for the full reasoning -- getting
  this ordering backwards was a real mistake in an earlier session,
  worth not repeating.
- **Keyboard:** `send-key` with `{"type":"qcode","data":"<key>"}`,
  one character/qcode at a time (`QMPSession.send_key()`/`send_text()`).
  `send_text()` only handles lowercase letters/digits -- for space use
  `send_key('spc')`, for punctuation the matching qcode name (e.g.
  `bracket_left`, `semicolon`, `apostrophe`, `slash`, `dot` -- not the
  literal character; `query-qmp-schema`'s `QKeyCode` enum has the full
  list). For Shift/Ctrl/Alt combos (an uppercase letter, a shifted
  punctuation key), use `QMPSession.combo(['shift', 'bracket_left'])`
  -- QMP's `send-key` presses+releases every qcode in `keys` together,
  which is exactly a held-modifier combo; there's no separate "hold
  key down" primitive. **Typing a real physical-shell command** (e.g.
  `run nx_test`) means hitting this gotcha repeatedly in one line --
  `tools/lib/shell_flow.py`'s `ShellFlow.run_command()` does the
  character-by-character `send_text()`/`send_key('spc')`/
  `combo(['shift','minus'])` mapping for you (space, hyphen,
  underscore, and a few other punctuation chars); use it instead of
  hand-rolling the dance inline. Two real mistakes from doing it by
  hand (a dropped space, a hyphen typed where an underscore was
  needed) are what prompted building it.
- **Don't `pkill`/kill-by-pattern across ALL `qemu-system-x86_64`
  processes** if there's any chance the user has their own `make run`
  QEMU open (an interactive SDL window, not a QMP-headless one) --
  matching by process name alone can't tell the two apart, and killing
  the user's real window is a genuinely bad surprise, not just a
  failed test. Track and kill only the PID your own launch wrote to
  its `-pidfile` (`cat qemu.pid; kill <pid>`), and if you ever do need
  to sweep stale instances, `ps aux | grep qemu-system-x86_64` first
  and eyeball which ones are actually yours (a QMP-headless launch has
  `-qmp tcp:...` and `-vnc :N` in its command line; the user's
  interactive one has `-display sdl` instead) rather than a blind
  `pkill -f qemu-system-x86_64`.
- **Rapid `send_key()` calls with little/no delay between them can
  silently drop keystrokes** at the guest keyboard-controller level
  (hit testing Notepad's filename field, build 490 -- 11 back-to-back
  backspaces dropped most of them). `send_text()`'s built-in per-char
  delay covers plain typing, but a manual sequence of `send_key()`
  calls needs its own explicit `time.sleep()` (0.05-0.08s has been
  reliable) between each one.
- **`drag()` takes BOTH points and its timings are keyword-only** --
  `drag(from_x, from_y, to_x, to_y)`. It used to take a destination
  only (`drag(x, y, hold, settle)`), and a call that reasonably read as
  four coordinates silently bound `hold=700`/`settle=300` SECONDS: it
  didn't fail, it slept for sixteen minutes. The `*` in the signature
  makes that a `TypeError` now, but the lesson generalises -- a helper
  whose positional arguments can absorb a mistake as a plausible value
  is worth reshaping rather than documenting.
- **Screenshots:** `screendump` writes a `.ppm`; `QMPSession.screenshot()`
  converts to `.png` via Pillow in one call so it's ready for the Read
  tool. **It is SETTLED by default** -- because a capture landing
  mid-paint fails a comparison with nothing wrong with it, and that was
  the top cause of intermittent GUI failures here. A dump is kept when it
  equals one taken 0.15 s before, or -- with a `DebugConsole` on the guest,
  which is asked `gui fb --json`'s `presents` and `age_ms` -- when a `gui
  sync` answered with nothing presented since, or no frame has presented
  for 0.15 s counted from no earlier than the test's last act, and
  `presents` did not move during the dump. The second usually settles on
  the first dump. A console command counts as an act unless
  `gui_debug._READS` names it a read (`quiet_screenshot_hostcheck.py`);
  after `tries * interval` the last dump is kept as it is. A tool
  photographing motion on purpose (Doom, the shapes demo, the idle
  watcher) passes `stable=False`. It hands QEMU an ABSOLUTE path on purpose --
  QEMU resolves `screendump`'s filename against its own working
  directory, and `-daemonize` leaves that somewhere other than the repo,
  so a relative path reports `{"return": {}}` (success) and writes the
  file somewhere else; the only symptom is Pillow raising
  `FileNotFoundError` on a path that looks obviously correct.

**An app's layout report is ON only after `enter_gui()`** (it sets
`desktop.layout_log`, which an app reads once at start), so a tool run
with `--in-gui` on a fresh boot, or a probe script that skips it, gets
NO `<app>: layout` lines and every poll times out. **ON A REAL MACHINE
IT CAN OUTLIVE THE TEST, AND IT COSTS FRAMES THERE**: `enter_gui()` puts
it back off from `atexit`, which a killed tool (a timeout, Ctrl-C twice)
never runs, and `config set ... off` does not reach an app already
running -- it read the setting when it started. Left on, the ASUS's File
Manager spent 15-19 ms of every hover frame writing its layout block to
the kernel log (2026-11-02; ~3 ms with it off), which looked like a
lagging GUI. After testing on hardware: `config get
desktop.layout_log`, set it back to `off`, and restart the apps. **And an IDLE window
draws no new frame**: once it stops changing, `layout_now()` can hand
back an older frame still queued on the console -- read what you need
from the frames logged WHILE it changed (`filemanager_test._ALL_BUF`),
or wait on a predicate for the field, never on "the next frame".

**Screenshots are a TESTING TOOL, not a deliverable.** Take as many as
a check needs, into a scratch directory. Do NOT save them into
`screenshots/` as evidence -- that convention is retired (2026-08-15, at
the maintainer's request: the artifacts were not being used and
producing them slowed the loop down). `screenshots/` is kept for what
is already in it, not added to.

Show the user a screenshot when SEEING it is the answer -- a layout
that has to be looked at, a rendering question a number can't settle.
Don't attach one to prove a check passed: `docs/gui-guidelines.md`
already asks for pixel values with a control point (`pixel_probe.py`),
and a pass/fail table from `gui_regress.py` is better evidence than an
image, because a reader has to interpret the image and can only read
the table.

