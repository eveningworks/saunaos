# `tools/bench/` -- Benchmarks and measurements

One entry per tool in `tools/bench/`: what it does, why it exists, and the traps it
encodes. The index of every folder is `docs/tools.md`; `tools/t which NAME` finds a tool.

- **`cpu16_bench.py`** -- how fast w16's CPU (`userland/utils/w16/cpu16.c`)
  runs 32-bit code, ON THE HOST: `tools/w16/bench32.c` -- an LZSS
  decompressor, a transparent blit, a CRC and a sort, what a 1990s
  game's 32-bit code spends its time in -- compiled `-m32 -march=i486`
  into a flat blob and run by `tools/w16/cpu16_bench.c` in a FLAT
  segment (code, data and stack one base, a Win386 program's shape).
  Prints MIPS, best of `--runs`; `--rev REV` times another revision's
  `cpu16.c` for a before/after on one host; `--perf` adds `perf`'s
  hottest functions (`cycles:u`, which a `perf_event_paranoid` of 2
  allows). Each run's checksum must equal the same C compiled for the
  host, so a speed-up that broke an instruction is a FAIL, not a number.
  The host's default `-march` reaches a `-m32` build: without `i486` the
  blob holds SSE the CPU does not have. A measurement, so in no runner.
  The i7-11700, 2026-11-14: 51 -> 89 MIPS with the descriptor cache, the
  fetch window and one-store flags. `--jit` runs it through the JIT
  (`jit16*.c`) instead, `--jit-threshold N` its translation threshold, and
  prints what it translated and where blocks stopped: 829 MIPS, 100% of
  the instructions translated (2026-11-15). `--rev` stages the JIT only
  where that revision has it.
- **`card_latency.py`** -- how long the tray's cards take to answer, as
  `start_latency.py` times Start (and on its functions): Super+A opening
  Quick Settings, its Volume arrow turning to the page, Back, Super+A
  closing it, Super+N opening and closing the clock's card -- from the
  compositor taking the input to the composed frame that shows the answer.
  A press is made where the real pointer already is (warped there before
  the watch is armed), so lighting the arrow is not timed as the answer;
  the clock's card is watched over its month grid only, as the clock ticks.
  `--drag` drags Quick Settings' volume slider end to end in a quarter of a
  second and counts the pictures of it, and puts the volume back. `--toasts`
  times the pop-ups in the corner instead: `gui toast` posting one (the post
  counts as the input) and its close box shutting it, watched over the title
  row, as the timeout line under it moves every frame. The bar is
  in `docs/design/deskshell-design.md`. `--host` for a real machine with
  nobody at it, `--json FILE` for every sample. A measurement, so in no runner.
- **`taskbar_latency.py`** -- how long the taskbar's window buttons take to
  answer, as `start_latency.py` times Start (and on its functions): it opens
  Calculator and Counter, then times a click activating the window behind,
  minimizing the one in front and restoring it, watched over the far half of
  the button the pointer is not on, and closes them. The button is
  held 100 ms and only what its release brought is counted: the pressed look is
  a frame of the shell's own. Hover is not timed: an
  injected move lasts one pass of the loop. A minimize's `settled` is the
  window's animation crossing its button, so `first` is the number. `--drag`
  drags one button over the other and back in a quarter of a second and
  counts the pictures of the pair. `--tray` clicks the clock instead, open
  and shut, watched over the calendar's grid. A bottom strip only. The bar is
  `docs/design/deskshell-design.md`'s.
- **`desktop_latency.py`** -- how long the desktop's icons take to answer, as
  `start_latency.py` times Start (and on its functions): a press selecting the
  Recycle Bin, a click on the bare desktop clearing it, a right click there
  opening the desktop's menu and Esc shutting it. The icon is pressed on its
  picture and watched over its caption, clear of the pointer. `--drag` drags
  the icon to another cell of its row and back in a quarter of a second each
  way, and `--band` sweeps a selection band; both count the pictures composed.
  It leaves the desktop as it was, and refuses when no part of it is bare.
  The bar is `docs/design/deskshell-design.md`'s.
- **`start_latency.py`** -- how long the Start menu takes to answer a key:
  from the compositor taking the key to the composed frame that shows the
  answer, timed in the guest (`gui watch`'s `in_us`), for opening, the next
  folder and closing. Works the same whether the compositor or a client draws
  the menu, which is what it is for (`docs/design/deskshell-design.md` has the
  bar). `first` is the first changed frame and `settled` the last, so a card
  shown empty and filled in later does not pass for a quick one. It refuses
  when anything moves under the card with no key pressed, or when Start is
  already open. `--drag` drags the scrollbar's thumb from end to end
  faster than the display can show instead, and counts the pictures of the list
  that were composed. `--host` for a real machine with nobody at it, `--json
  FILE` for every sample. A measurement, so in no runner.
- **`wfw_bench.py`** -- how long REAL WORK under Windows for Workgroups
  3.11 takes the DOS layer, ON THE HOST: WinTach 1.0 (1992: a word
  processor's, CAD program's, spreadsheet's and paint program's drawing
  through GDI) started by WIN through WIN386 from the reference VM's own
  C:\WINDOWS, as `dos16_check run` (`tools/dev/dos16_build.py`'s -O2
  build, or `--exe` builds to compare, interleaved, best of `--runs`).
  Neither is in the repo: `../saunaos-other/win311-vm/win311.img`
  (mtools) and `../saunaos-other/benchmarks/wintach/files`. THE NUMBER IS
  HOST SECONDS for the work (the run to its end less the boot run alone),
  NOT WinTach's RPM: with no wall clock the machine is a fixed 100 MIPS,
  so the RPM never moves with the host. A run whose Overall box holds no
  score is a FAIL. The host's `time()` is pinned through `LD_PRELOAD` --
  the RTC reads it, and a run that saw another second differs from there
  on -- so every run is deterministic and prints its memory digest;
  builds given in ONE invocation must agree, or it is a FAIL (a speed-up
  that changed what the guest did; a build counting one step more per
  transfer looked 7% faster and failed). The fixture is copied afresh
  each invocation, so digests compare within one, never across. `--perf`
  adds `perf`'s flat split (`cpu-clock`; translated code shows as
  `[translated]`); a call graph wants `perf record --user-callchains -g`
  and a frame-pointer build, as a plain `-g` is refused at
  `perf_event_paranoid` 2. `--png` keeps the final picture. The dev
  host, 2026-12-15: 12.26 s -> 8.52 s with Windows' own far transfers in
  a block, -> 6.87 s with the program's own tables' loads by memo, 6.89 s
  -> 6.53 s with the block after a far transfer by its site; 2026-12-26:
  6.47 s -> 5.51 s with the whole transfer from its site. A measurement,
  so in no runner.
- **`fm_paint_bench.py`** -- what the File Manager's frames cost, against a
  guest booted by hand (`vm.py --instance N start`): a 600-file folder
  opened in Details and Large icons, ten wheel notches, a hover stepped
  across the places column and across the listing, and a 30-step rubber
  band -- frames per step, the client's paint time per frame and the
  pixels it repainted, from uapp's own `uapp: paint pid N` line (printed
  at every release under the layout log) and its drag record, plus the
  pixels the compositor took from the window (`gui compositor`'s
  `client_px`). A hover is bracketed between two clicks, less a control
  pair. TCG: compare two builds back to back on one host; frames and
  pixels per step are the stable figures. The dev host, 2026-12-17, the
  one-bar redesign (`UAPP_HOVER_PARTIAL`): a hover over the places
  repainted 313.6 kpx a step at 11.7 ms a frame (the whole window), and
  91-137 kpx at 2.4-5.7 ms after; a band step is still the whole window.
  A measurement, so in no runner.
- **`vblank_pacing.py`** -- whether toywm's frames land on the vblank,
  on a machine whose display says where the beam is (Intel; it SKIPS
  (77) elsewhere): drags a Notepad window by its title bar with `guictl
  drag ... STEPS HZ`, alternating `gui pacing refresh` and `vblank`, and
  reads `gui compositor`'s frames shown, frames replaced before a vblank
  showed them, and change-to-shown lag. The refresh runs are the
  control: they skip refreshes the vblank runs must not. Against a
  machine you name (`--host`); opens or reuses Notepad there. A
  measurement on hardware, so in no runner (`ondemand_sweep.py` says
  why). The ASUS, 2026-10-31: 116 -> 120 of 120 refreshes shown, p99
  lag 32 -> 19 ms.
- **`vnc_latency.py`** -- how long a VNC viewer waits: each round moves
  the pointer, asks for an incremental update and times it; the full
  frame's size and time first. Pixels are not decoded (only lengths are
  read), so the client costs nothing beside what it measures. With the
  Cursor pseudo-encoding offered -- the default -- a pointer move sends
  NOTHING, and the rounds report as "no update within 1 s": that is the
  result, not a fault; `--no-cursor` measures the pointer drawn into the
  picture; `--tls` connects through VeNCrypt, to price the encryption;
  `--encoding tight` / `tight-jpeg` (quality level 5) to price Tight.
  Against a machine you name; changes nothing there but the
  pointer. A measurement, so in no runner (`ondemand_sweep.py` says why).
  The ASUS, 1920x1080, 2026-10-08: pointer move 62 ms -> 12 ms median
  once remoted followed the compositor's damage, and a full
  ZRLE frame 168 -> 68 ms.
- **`host_latency.py`** -- `with shallow_idle("tool"):` holds the HOST's CPUs out of
  their deep idle states (`/dev/cpu_dma_latency`, cyclictest's PM QoS
  request) while a guest's deadlines are timed; `ktest_run.py` and
  `usertest_run.py` run under it. A guest's timer fires through QEMU,
  which wakes from whatever C-state the host chose: on the HP Z1 G8 that
  made `sleep_test`'s 16ms sleeps ~550 us late against ~250 us held.
  Without permission (root, or the `audio` group) or the device (a
  container) it holds nothing and prints `host idle states NOT held` --
  a timing check that goes red there is measuring the host.
- **`boot_rate.py`** -- reboots a BARE-METAL machine N times and counts
  how often a substring appears in its `dmesg`. An intermittent fault is
  a RATE, and `docs/roadmap/bugs.md` asks for exactly this by name for the USB
  enumeration bug ("reboot that machine 5-10 times counting `dmesg |
  grep -c polls`"). Three things it gets right that doing it by hand
  does not: it waits for the machine to go DOWN and come back rather
  than sleeping, so it cannot read the previous boot's log; it stops
  dead if the machine does not return, because every boot counted after
  a machine you have lost is a lie in the denominator; and it prints a
  line per boot as well as the rate, since an intermittent that CLUSTERS
  is a different animal from one evenly spread and a total hides that.
  It does not flash -- measure one kernel, and change kernels
  deliberately between runs. On demand only: it needs hardware.

### `tools/bench/idle_cpu.py` -- how much CPU does SaunaOS burn doing NOTHING?

Boots a VM, lets the desktop settle, and measures the **host's** CPU
time for the QEMU process over a window in which nothing is sent to the
guest. Also reports what `ps` says `toywm`'s state is, once, before the
window opens.

    python3 tools/bench/idle_cpu.py                # 30 s window
    python3 tools/bench/idle_cpu.py --window 60    # longer, less noise

**WHY THE HOST'S CLOCK AND NOT THE GUEST'S.** The guest cannot answer
this. `ps` bills whichever process was current at each timer tick, and
on a machine where something is always runnable that measures who got
scheduled rather than work done -- parking the compositor changed its
reported CPU by ZERO while moving its state from `ready` to
`block(event)`. The host's view of the emulator sits outside that
accounting entirely.

**QUOTE DIFFERENCES, NEVER THE ABSOLUTE NUMBER.** A large part of the
reading is TCG itself: translating the guest's 100 Hz tick costs host
cycles no guest change can remove. Worse, it tracks the host's own load
at the time -- the compositor's wait measured 42% of a core against
37-38% on 2026-08-27 and 0.76 s against 0.57 s per 30 s on 2026-08-29,
and only the ratios are comparable. Run it twice against the same host
with one thing changed, and take three samples an arm: the pairs above
are tight enough to separate only because they were.

**Do not run it beside anything else.** A second guest or a build
competing for cores lands directly in the number.

### `tools/bench/timer_bench.py` -- what a timer configuration costs and buys

Boots one build on a copy of its disk and reports three things: IDLE
(timer interrupts and periodic ticks a second over a quiet desktop, the
share of time the tick was stopped, and the QEMU process's host CPU),
LATENCY (`/tests/timer_bench`'s sleep overshoot at 1/3/7/16 ms, alone
and against two busy processes) and WORK (units one busy process
completes in 2 s, and two). It is what `option hz`'s default was chosen
on.

    python3 tools/bench/timer_bench.py                         # this checkout's build
    python3 tools/bench/timer_bench.py --kvm --runs 3 --label hz250 --json out.jsonl

To compare rates, build each one and point the tool at its image:
`make iso HZ=250`, copy `disk.img` somewhere, repeat, then run the tool
once per copy with `--disk`. `KCMDLINE="highres=off"` measures the
periodic path of the same build.

**THE IDLE COUNTERS ARE THE KERNEL'S OWN** (`config get clock.tick_*`,
QUERY_CLOCK), so a build from before them reports host CPU only. **SAY
WHICH ACCELERATOR** -- TCG and KVM disagree on everything here, and a
KVM guest without APICv pays VM exits per timer interrupt that TCG does
not model. WORK moves a few percent between runs of ONE build; believe
only a difference bigger than that, with `--runs`. Named by no runner:
it produces a comparison, not a verdict.

`tools/build/gen_kconfig.sh` writes the other half -- `build/gen/kconfig.h`
from build.conf's `option hz/tick/highres`, at Makefile parse time and
only when a value changed, so the `.d` files rebuild exactly what
includes it.

### `tools/bench/sys_bench.py` -- what a syscall, a switch and a read or write cost

Boots one build on a copy of its disk (or uses a running machine with
`--host`, over `remote.py`) and runs `/tests/syscall_bench`: a `getpid`,
the clock by syscall (`monotonic`) and from the clock page (`clock page`,
`abi/clock_abi.h` -- the syscall again where the TSC is not the
clocksource), an `lseek` of a file (an MPSAFE row), a `yield`, a one-byte pipe write+read (MPSAFE rows for a pipe), a two-process round trip over two
pipes and the switch derived from it (lmbench's `lat_ctx` subtraction),
the median spawn-to-waitpid of `/bin/hello` (needs only the C library)
and of `/bin/ls /` (the toolkit libraries too) -- the cost of a program's
`DT_NEEDED` list, its output drained through a pipe -- and read/write of
64 B .. 1 MiB against a `/tmp` file beside two ring-3 `memcpy`s of the
same size. `/tests/syscall_bench starts [RUNS]` times only starts of `ls`,
in a fraction of a second, to be asked again and again: **a start's cost can
differ from boot to boot, so compare builds over many boots, each settled
for a few seconds, not over many runs of one.** `/tests/syscall_bench calls [N]` runs the first four rows
alone -- `getpid`, the clock both ways, and `lseek` -- for several copies
at once: what a lock-free call buys only shows when the cores contend (`docs/design/smp-design.md`, stage 7).
`dir DIR` (`--dir`) puts the read/write file in DIR instead of `/tmp` --
`/var/tmp` is the disk's, a tfs3 file -- and `reads` drops the write
column, a read-only load for several copies at once.

    python3 tools/bench/sys_bench.py --kvm
    python3 tools/bench/sys_bench.py --kvm --runs 3 --label before --json out.jsonl
    python3 tools/bench/sys_bench.py --kvm --sizes 49152,61440,65536   # find a step
    python3 tools/bench/sys_bench.py --host <asus-ip>
    python3 tools/bench/sys_bench.py --kvm --cpus 1 --before 'trace start syscall'
    python3 tools/bench/sys_bench.py --kvm --dir /var/tmp                # a disk file's calls

`--before CMD` runs a guest command before the program (repeatable) --
an instrument armed, to measure what it costs -- and `--cpus N` boots
that many cores (one keeps another core's work out of the numbers).
`--disk` boots another build's image, which is how two builds are
compared from one checkout. **Start several copies from ONE ring-3
shell** (`spawn /bin/dash load.sh`, each copy `&`), not with one `spawn`
each from the debug console while the others load the disk: that spawn
reads its program on the kernel context, which can hang behind the
mount's lock (`docs/roadmap/bugs.md`). Poll each copy's `syscall_bench: done`
rather than `wait` (also there).

**THE `copy` COLUMN IS A REFERENCE, NOT A FLOOR**: below ~256 KiB the
kernel's `rep movsb` path beats two ring-3 copies, so `read-copy` goes
negative there; it is what exposed the bounce buffer's 64 KiB step
(`fd_bounce_alloc()`), where the read was 4x the copy. **The program
SPAWNS a child for the switch row**, so it is spawned itself (it was written when
`run` had no scheduler slot to fork from), and its rows go
to stderr, which reaches `dmesg`. The `machine:` line names the CPU and
the hypervisor -- a TCG cycle count means little. Named by no runner: it
produces a comparison, not a verdict.
