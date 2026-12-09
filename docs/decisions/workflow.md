# Decisions: Workflow and tooling

How this project is built, tested and delivered -- the dev tooling, the
test harnesses, and the conventions around them.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

## The GUI suite's wall clock is its slowest tool, so the fix was a timeout knob rather than parallelism

`gui_regress.py` ran 24 tools totalling ~425 tool-seconds at the time
(see the follow-up at the end for the current figures). The obvious
levers were tried and measured, and two of the three did almost nothing:

| change | wall |
|---|---|
| `-j4` (as it was) | 76s |
| `-j8` on a 16-core host | 72s |
| `-j8` + KVM (`--kvm`) | 64s |
| shortening the slowest tool's timeout | **61s** |

Raising the job count bought four seconds and KVM another eight, because
the suite was never CPU-bound. Its slow tools sit WAITING on real
timeouts, and neither more cores nor a faster guest shortens a
wall-clock wait. `forcequit_test.py` alone waits out the WM's 3-second
not-responding timeout about ten times -- once per dialog it raises, six
of them in the repeat loop -- which pinned the whole suite at ~72s under
every configuration.

So the fix was `gui pingtimeout` (`userland/apps/system/toywm/wm_debug.c`), turning that
timeout down to 0.4s for that tool's run: 72s to 34s, and the suite to
61s. The new floor is `notepad` at 42s.

**Why a WM constant may be moved by a test at all.** The timeout's VALUE
is not what `forcequit_test.py` asserts -- the detection, the dialog and
force quit are, and the tool's own docstring already treated raising the
timeout as a positive control. Shortening it therefore loses no
coverage. It is a variable rather than a registered setting for two
reasons: it has no user-facing meaning worth a Control Panel row, and a
persisted value would silently change how the desktop treats a slow app
on every later boot. `gui watchdog <ms>` is the same shape and the
precedent.

Two rules ride with it, both of which would otherwise turn a speedup
into a silently weaker test. The tool must ASSERT the knob took --
without that, a missing or refused command leaves every wait shorter
than the timeout it is waiting for, and the whole tool fails in a way
that reads exactly like the feature being broken. And every NEGATIVE
check ("a hung app nobody is closing does not raise a dialog") must wait
a MULTIPLE of the timeout rather than a fixed number of seconds, so
shrinking it keeps the relationship those proofs depend on.

**The transferable half is the measurement, not the knob:** on a fan-out,
look at the maximum and never the sum. Parallelism and faster guests
both act on the sum, which is why both barely moved. The same session
also opened by asserting from memory that the suite took "about seven
minutes" when it took 76 seconds -- the difference was the session's own
polling, not the suite. Measure the baseline before optimising it.

**Follow-up (2026-08-21): once the max was cut, the SUM started to
bind.** A later pass made every tool wait on an observable rather than a
fixed sleep -- `enter_gui()` polls the desktop ready instead of sleeping
~3s per tool, and `menubar`/`taskmgr` (the last fixed-sleep tools) poll
their app's own layout/log reports. That took the sum to ~408
tool-seconds over ~25 tools with `notepad` (~41s) the floor, and made a
higher job count worth having, so `DEFAULT_JOBS` rose to `min(12,
cores//2)` -- a ceiling against oversubscription (still ~one guest per
physical core), which only bites a host with more than 24 threads. So the
"look at the max, never the sum" rule is really "cut the max FIRST, then
the sum begins to matter": the two passes complemented each other rather
than one superseding the other.

**Follow-up (2026-10-24): one guest per physical core, again.** On
2026-10-09 the default moved to one guest per hardware thread (fe39489f),
measured green and fastest at 16 jobs on that 8-core/16-thread host. Its
replacement, an i7-11700 with the same thread count, turned 15 tools red
at 16 jobs (653s, every failure a window or the desktop not up within
its wait) and passed those 15 at 8; a full run at 8 took 979s with 3
red -- so whether an SMT sibling is worth a guest is a property of the
host's all-core clock, not of the suite. `-j 16` stays the faster run on
a host where it is green.

## No per-file licence headers, and the MIT notice lives in one place

Source files here carry no licence header -- not the MIT boilerplate,
not an SPDX tag. `LICENSE` at the root is the whole statement, and
`tools/checks/check_licenses.py` makes the third-party inventory in it a build
property. Asked and decided 2026-08-30; written down because it is a
question that gets asked again.

**The legal part is not the interesting part.** MIT requires the notice
to accompany "copies or substantial portions of the Software", and a
`LICENSE` file shipped with the source does that. Per-file headers are
not required by the licence and never have been.

**What real projects do.** Linux carried full boilerplate for 25 years,
accumulated around 700 inconsistent variants of it, and in 2017-18
REPLACED all of it with SPDX one-liners across ~60,000 files -- the
argument being that machine-readable beats human-readable and that
boilerplate had stopped being maintainable. FreeBSD ran the same
migration; LLVM cut its header to two lines and a tag; wlroots and KWin
are SPDX-only. musl went the other way and has no per-file notice at
all, one `COPYRIGHT` file and nothing else. Nobody who has revisited
this recently chose full boilerplate.

**Why this repo lands on musl's answer rather than Linux's.** The case
for SPDX tags is real and was weighed: this is a mixed-licence tree
(MIT here, GPL-2.0-or-later in `userland/third_party/doom/upstream/`, OFL and Bitstream
Vera fonts), and a tag is the only thing that makes that boundary
visible at the FILE rather than only from `LICENSE`. What decided it
against is scale and audience. Linux's problem was tens of thousands of
files, hundreds of contributors and downstream vendors running
compliance scanners; this is one maintainer and a repository nobody
ships a derivative product from. 800 tag lines would be bought with no
present buyer, and the one scenario they solve -- somebody lifting a
single file out of the tree -- is better served by the file's own
top-of-file comment naming the project, which every non-trivial file
here already has.

**Two things that were ruled out separately, and would stay ruled out
if this is revisited.** A per-file COPYRIGHT LINE is a year and a holder
written into 800 places that somebody must keep true, which is the exact
shape this project deletes everywhere else -- and it is where the
maintainer's real name would eventually leak, against the standing
privacy convention (see this file on the history rewrite). And
**`userland/third_party/<port>/upstream/` must not be tagged at all**: `doomgeneric.c` carries
no header upstream, and adding a licence identifier to third-party code
without verifying it per file is worse than leaving the directory's own
`LICENSE` to do the job it already does correctly.

**What would change the answer**: a second contributor whose
contributions are under different terms, a downstream that runs a
compliance scanner, or files being copied out of here often enough for
it to be a real event rather than a hypothetical. Any of those makes
SPDX tags worth the eight hundred lines -- and it is SPDX tags, not
boilerplate, that they would be worth.

## The test harness shuts the guest down, because a power cut leaks blocks BY DESIGN

`vm.py stop` used to be `os.kill(pid, 15)` and `boot_smoke_test.py`
called `proc.terminate()`. Both are a power cut from the guest's side:
QEMU goes away without the guest being told, so anything mid-write is
simply lost.

That is not a filesystem bug, and the distinction is the whole point of
this entry. `tfs3_alloc.c`'s `t3_flush_alloc_state()` writes the allocation
bitmap **unjournaled and set-before-use**, so a crash between marking a
block allocated and committing the transaction that references it leaks
that block -- deliberately, because the alternative ordering risks
DOUBLE-ALLOCATING it, and a leak is the safe direction. `fsck` exists to
reclaim exactly this.

The consequence nobody had connected: `preflight.sh` runs
`boot_smoke_test.py` and then `ktest_run.py`, and three `fs` KTESTs
assert `r.leaked == 0`. So the gate booted the image, cut its power
mid-write, and then failed a suite on the debris it had just created --
reliably, on the FIRST run, on a freshly seeded disk. It was recorded in
`docs/roadmap/bugs.md` for three days as a filesystem defect, twice with the
wrong reproduction ("the SECOND consecutive preflight", then "one
ordinary boot"), because every attempt to characterise it changed the
timing and so changed the answer.

Isolated by a three-way comparison on one build: fresh disk then
`ktest_run.py` passes 654/0 and passes again on a second bare run; the
same fresh disk with one `boot_smoke_test.py` in between fails three
checks; the same fresh disk with an **8 second wait** before the kill
passes. Time, not booting, was the variable. `fsck` instrumented to name
what it found reported a DATA block (`group 0 idx 13152`), not an
orphaned inode -- both are counted through `r->leaked`, which is why
"2 blocks" had been an assumption rather than a reading.

So both tools ask the guest to shut down first and fall back to the
signal: `vm.py stop` sends QMP `system_powerdown` and waits, with
`--hard` to skip it for a wedged guest, and `boot_smoke_test.py` does
the same over a **unix** QMP socket -- a unix socket rather than a TCP
port because that needs no slot from `port_guard` and cannot clash with
another guest. Stopping a VM must never itself be able to hang, so the
fallback is unconditional after a timeout.

What this does NOT do is remove the underlying gap, and it is worth
naming: an unclean shutdown still leaves debris that only `fsck`
reclaims. ext3/4 do better -- an orphan inode list replayed at mount, so
a crash mid-unlink or mid-truncate recovers itself without a full check.
That is the honest upgrade path if this ever costs anything real; it
touches the journal, which is the one part of TFS3 with a
credit-counting design, so it was not worth doing to fix a harness bug.

## The GUI tools reach real hardware by being POINTED, not by being ported

A GUI tool here drives two objects: `QMPSession` for pixels and
synthetic input, and `DebugConsole` for the compositor's own geometry.
Both are emulator-shaped -- a QMP socket and the guest's serial port --
and neither exists in front of a laptop. But almost nothing a tool ASKS
is emulator-shaped: `gui menu --json` is the same answer from either
machine, because `guictl` is the same `gui` vocabulary reached from a
program rather than from a serial console.

So `tools/lib/remote_gui.py` serves those two interfaces over telnet and
TFTP, and `SAUNAOS_REMOTE_HOST` makes the two constructors hand back the
remote objects. A tool reaches the laptop with no edit of its own.

**Why the environment and not a `--host` flag per tool.** The flag is
the explicit version, and it is fifty-odd edits with fifty chances to
forget one -- and a tool that forgot would silently drive the VM while
its output said hardware. The two constructors are already the
chokepoint every tool passes through, the same argument
`launch_qemu_cmd()` makes for being the only way a guest is started.
Each object prints one line naming the machine, because the failure this
trades against is a reader believing the wrong machine was measured.

**Why refusals are by name.** `hmp()`, `mouse_down()`, `key_down()` and
`move_rel()` raise `RemoteUnsupported` with the reason instead of
degrading. The runner reports such a tool as N/A, not FAIL: a suite that
conflates "this check needs an emulator" with "the desktop is broken"
teaches its reader to ignore red, which is the one thing a test tier
cannot afford.

**Why a spot-check tier rather than a gate.** There is one machine, so
runs are serial and a frame costs a second. That buys the questions a VM
cannot answer -- a real backlight, a panel's own modes, real USB, real
timing -- and it cannot buy per-change feedback. Same reasoning as
`qemu_matrix.py`: run it when a change is hardware-shaped, or before a
release.

## A pointer warp belongs in the mouse driver, not in the compositor's event loop

`gui move` injects a position at the compositor's event loop, where it
overrides the pointer for exactly ONE `wm_run()` iteration -- the next
pass reads the driver again and the pointer snaps back. That is right
for a click, whose press and release are edges, and useless for a hover,
which has to still be true while a screen capture is taken. The VM
harness worked around it by moving the REAL pointer through QEMU's input
layer with relative deltas, aiming and correcting in a loop because the
aim is open-loop; hardware has no such layer at all, so hover states,
drag highlights and parked-pointer pixel probes were untestable there.

The capability went where the pointer's position actually lives:
`mouse_set_position()` in `kernel/drivers/input/mouse.c`, clamped
through the same helper every motion path uses. The next relative report
from a device carries on from the new place, which is what makes it a
warp rather than an override -- X11's `XWarpPointer` is server-side for
exactly this reason, and Wayland puts the equivalent in the compositor.

**Reached by `WIN_REQ_WARP_POINTER`, not by a new syscall.** The
compositor already speaks that channel for things only it may do
(`WIN_REQ_FB_CURSOR`, the framebuffer lease), and it is the process that
owns pointer policy; a syscall of its own would have been a second door
into the same room, gated by the same role check.

**The request answers with where the pointer LANDED**, read back from
the driver. It clamps to the pointer's bounds, and the compositor's own
copy does not move until the next raw event reaches it -- so a caller
that echoed its own request would report a position the pointer may
never have had. One round trip replaces the old eight-step loop.

The honest limit: a device that reports ABSOLUTE positions (a tablet,
virtio-input) overwrites a warp with its next report. That is fine for
what a warp is for -- parking a pointer while nothing is touching it --
and it is why the reply is the driver's answer rather than an assumption.

## Audio is judged by RECORDING it, because every counter we had pointed the wrong way

A ring-3 USB audio driver crackled for weeks while every number we could
read said it was healthy. The counters were not lying; they were
answering a different question.

`packets/s` measures whether the DRIVER is busy. Raising `snddrv`'s
priority took it from 7217 to 7959 of the 8000 the endpoint wants -- and
made the audio *worse*, because prioritising the last stage starved the
two that fill the ring, so the driver posted a full-rate stream of an
empty one. (The HOW was found later: each wake of a better-level driver
restarted the round-robin just past its slot. The picker now gives the
CPU back to the process it preempted -- docs/decisions/kernel-scheduling.md, "A wake
preempts only from a better level, and the preempted process resumes
first".) That was already recorded as a warning. What was not noticed
is that the same metric had also chosen the buffer depth: judged by
packets/s, a deeper cushion looked catastrophic ("192 outstanding
collapsed to 393 packets/s"), so the driver shipped with three groups.

Judged by the audio, that is exactly backwards. Recording the DAC's own
analogue output back into the machine's line in and counting waveform
discontinuities:

      96 packets (12 ms)   33.1 clicks/s   20 s played in 23.6 s
     160 packets (20 ms)    0.3 clicks/s   20 s played in 20.0 s

The metric had not merely failed to see the fault. It had CAUSED it.

So the rule here: **an output device is judged by what came out of it.**
`tools/tests/sweep/audio_loopback_test.py` is the instrument -- a cable from the
DAC's headphone out into the motherboard's line in, a steady tone as the
stimulus, and the sine recurrence `x[n] = 2cos(w)x[n-1] - x[n-2]` as the
detector, so any break in the stream shows up as a residual spike. Its
`--crackle` mode plays one file through the in-kernel driver and the
ring-3 one so the difference is attributable to the driver rather than
to the day.

Two things this bought beyond the fix, both of which a counter would
have hidden. The wall clock is a second, independent witness: an
isochronous endpoint consumes a packet every 125 us whether or not one
arrived, so a 16% shortfall in posting is a 16% longer stream, and the
two numbers agreeing is what ruled out a mere measurement artefact. And
the analyser's own negative control -- the host playing into its own
cable -- caught a bug in the detector on its first run, which is the
only reason a later clean result could be trusted.

The honest limits. The click detector needs a STEADY TONE: real music
has transients that break the recurrence, so a click count on music is
meaningless and only the dropout count survives. The floor is not zero:
both USB drivers score ~0.3/s, so "level with the in-kernel driver" is
the goal rather than "zero". **That floor was first explained as the
detector hearing the decoder's ringing, and that was WRONG** -- the
decoder matches ffmpeg to 1/32768. It is a real residue, and finding
where took a second instrument rather than a better argument: the same
file captured DIGITALLY off the emulated AC97 is spotless, which puts
the residue in the isochronous path both USB drivers share and AC97
does not. And the cable is not normally connected, which is why the
tool SKIPS rather than fails without it: an absent cable and a silent
guest are the same flat hiss, and calling that red would convict the
wrong half.

Which is the wider lesson. The loopback rig measures the WHOLE path,
analogue end included, so it cannot say which stage owns a fault. QEMU's
`--audio-wav` on an emulated card is the opposite -- a perfect digital
capture of one stage, with no analogue path at all. Neither is the
better instrument; the pair is, because a fault present in one and
absent in the other is LOCATED rather than merely measured.

## Shared code goes in the toolkit when it is generic, not when a second caller appears

The toolkit's bar was "a second REAL caller, not a plausible one" -- the
rule of three, loosened by one: an abstraction drawn from one example
copies that example's quirks, and every later caller pays for them.

**It produced the drift it was there to prevent.** Three programs read
`/usr/wm/applications` three ways: the WM, Task Manager through `uconf`,
and Crash Reports with a hand-rolled scan that matched `.desktop`
anywhere in a name, ignored sections and read only the first kilobyte.
Each was written by a session that did not know the others existed --
an app's private helper is invisible to the next session, and here
every session starts cold, which weighs more than YAGNI. The
scrollbar copied into three apps until the third shipped one that drew
and did nothing (`ui/uapp.h`) was the same failure. And moving code out
later costs more than placing it right: the copies have diverged, and
every app that held one has to be retested.

**So the test is the code's NATURE, not its caller count.** A helper or
widget whose job names no app's data -- a desktop-entry lookup, a find
bar, a path join -- goes into `userland/lib/` or `userland/libs/ui/` from its
first caller. Logic shaped around one app's data (Terminal's tab model,
Task Manager's grouping) stays in that app until a real second use
shows what is actually common; that is where the old rule's warning
still holds. A second caller is a signal to look, not a gate.

**Existing helpers move as their app is touched**, not in a sweep: the
maintainer chose that over a one-off pass, so a change to an app carries
its own cleanup and nothing moves untested. The toolkit's quality bar is
unchanged -- KTESTs or a host check, a parser that rejects rather than
guesses, a formatter that writes nothing when it does not fit.

## A running test LOCKS the tree, rather than running from a snapshot of it

A test that boots this build reads the live checkout for minutes --
`update_server.py` serves `seed/sync` per request and `iso_guard.py`
re-checks source mtimes before every boot -- so a rebuild or a source
edit in that window fails the run with an error the code never had. It
was a written rule, and it was broken twice in one session (2026-10-02).
Three shapes were offered: a lock that `make` honours; the same lock
plus a Claude Code hook that refuses edits; or running long tests from
a reflinked SNAPSHOT of `build/` and `seed/sync`. The snapshot is the
most robust and the largest change -- every tool that names a `REPO`
path would have to learn the snapshot root, and a test against a copy
no longer tests the tree a session is about to commit. The lock plus the
hook was chosen: Cargo's build-directory lock and Bazel's "another
command is running" are the shape, and the hook closes the half a
Makefile cannot see (an edit). It is SHARED so a dozen parallel GUI
tools coexist, released by the kernel so a killed test leaves nothing
stale, and lets the holder's own `make` through by an inherited
variable. Docs and `tools/` stay editable because neither reaches the
image.

## A GUI test waits for the frame by ASKING the client, and new fixed sleeps are refused

Chosen 2026-10-29, when the maintainer asked how to make the GUI tools
predictable ("they fail 3 of 20 times").

**Most of the record's flakes are the test looking too early, not the
system misbehaving.** `settle()` waited for the window manager to DELIVER
injected input -- a fact, `gui state`'s `pending` -- and then slept a
fixed 0.25 s, betting the app had handled it and drawn by then. Under
load, or with a slow first frame, the bet lost, and a tool went red on a
build that was fine. 1606 more `time.sleep(` calls in the test tools make
the same bet in other places.

**A round trip, the shape every display system has for this.** X11's
`XSync` and Wayland's `wl_display.sync` answer once the server has
processed everything sent before them; a test here needs one step more,
the CLIENT's frame. So `gui sync` queues `WIN_EV_SYNC` behind the input to
the clients holding the keyboard and the pointer, uapp answers
`WIN_REQ_SYNC_DONE` after the loop iteration that handled it has
presented (a frame held for a buffer keeps it owed), and the window
manager calls it done once no frame is still owed. It is a separate
message, not the liveness ping: that one allows a single ping in flight
and is answered before drawing, which is right for "is the loop turning"
and wrong for "is the frame out". A client that does not answer -- not
uapp -- is waited out for 3 s. On the counter demo the old wait without
its grace showed a stale label 4-5 times in 20; with the sync, none
(`tools/tests/gui/sync_test.py`).

**What it cannot see is work after the frame** -- a window another
process opens, a decode on a worker, a file written. The 0.25 s grace
kept after the sync for that (2026-10-29) cost 29% of the suite's tool
time, measured by `gui_regress.py --sleep-profile` (2026-11-18), so it
went, and the app now says what it is still doing -- Espresso's
IdlingResource: uapp answers a sync only once IDLE, meaning no worker's
`uapp_post()` still queued, no `uworker` job in flight, no animation
that asked for another frame (`uui_anim.h`), and nothing marked with
`uapp_work_begin()` or the wait cursor (`uapp_busy_begin()`) -- which a
`uui_webview` holds from a navigation until its page is at rest -- and an
app's own answer where the toolkit cannot see (`uapp_set_idle_check()`:
w16 is idle when the emulated program waits for a message with none
queued and no paint owed), a one-shot job started with
`uapp_thread_start()`, and a `uui_webview` frame owed after a resize. The compositor's own sync waits for its
workers and a taskbar button still gliding. Work in
ANOTHER process is still the test's to wait for -- a program with no
window, fontd re-rendering for a new scale (`gui state`'s `scale`,
`wait_scale()`) -- and a test polls what it asserts (`harness.poll()`).
A sync no client could answer still falls back to the 0.25 s. The suite
went from 863 s to about 680 s.

**New fixed sleeps are refused, the old ones are not rewritten.**
`check_test_sleeps.py` is a ratchet like `check_chains.py`: the existing
counts are frozen and only go down, a new one fails the build unless it
IS the test (`# sleep-ok:`). Rewriting 1606 waits at once would be a
noisy diff with its own regressions; they go as their tools are touched.

**Declined for now:** QEMU's `-icount` (guest time from instructions, not
the host's load -- slower, and measured nowhere yet), and quarantining
tools by a measured flake rate.


## Widgets are tested on the HOST against the real toolkit, with only the platform stubbed

Chosen 2026-11-17 (`docs/design/gui-unittest-design.md`, stage 1), when the GUI
suite's 151 tools had grown to ~16.5 minutes and the time was measured
to be inside them -- serial round trips, frame waits and pixel reads
under TCG -- not in booting.

**The real toolkit, not a stub of it.** `ugfx_text_hostcheck.py`'s shape
-- compile the one widget under test and stub everything it draws
through -- is cheap for geometry and useless for pixels, and every stub
is a copy of a contract kept in step by hand. Building ALL of
`userland/libs/{base,net,media,ui}/` with the host gcc costs ~6 s cold
and nothing after, and `--gc-sections` keeps only what a case reaches.
Qt's QTest, GTK's test suite and Chromium's `views_unittests` all draw
the same line: the real widget library over a stand-in PLATFORM (Qt's
offscreen QPA plugin, a headless GDK backend, a test Ozone/aura). Here
the platform is `sys_*` (`tools/lib/uitest/uitest_sys.c`).

**glibc underneath, tolibc's headers above, and the meeting point
guarded.** Building tolibc itself for the host would make every libc
call a SaunaOS one, but would need its start code, TLS, allocator and
stdio running on Linux -- a second port of the C library to keep alive.
glibc does the work instead, and the one way that goes wrong -- a call
whose struct the two libcs lay out differently -- is REFUSED at link
(`ABI_UNSAFE`), with tolibc's own source for those calls compiled over
the stubs. A raw `syscall` instruction, which would run a Linux syscall
by a SaunaOS number, is refused the same way.

**A fixed font and a fixed clock.** Liberation Sans 14 px, the default
desktop's face and size, rasterized by the toolkit's own `ttf.c`; never a
host font, which would make a measurement depend on the machine. The
clock moves only when the harness moves it (a second before each press,
so clicks never become double clicks by accident), and the wall clock
is a fixed date.

**What moves down keeps one check above it.** A stand-in can lie, so a
GUI tool whose checks moved keeps one end-to-end view of the same
behaviour (`scroll_test.py` keeps the Retro Launcher's grid). An app's
own logic -- staging, the registry, files -- stays in its GUI tool until
stage 2's offscreen uapp can run the app's real code.

## A whole app is tested headless by standing in for the COMPOSITOR at the syscall seam, not by a second uapp backend

Chosen 2026-11-17 (`docs/design/gui-unittest-design.md`, stage 2), with the
maintainer away and the Recommended route taken.

**The obvious shape was a backend inside `uapp`** -- Qt's QPA plugin: an
ops table for the window, the present and the events, a second
implementation that draws into memory. It would have touched every path
uapp has to the compositor, and the test of an app would then run a uapp
the real desktop never runs.

**The window protocol is already made of things the host stubs answer**:
`base/uchan.h` rings in shared memory, futex words to wait on, buffers
that are shm objects. So the stubs give real named shared memory, and
`tools/lib/uitest/uitest_app.c` serves the app's REAL channel the way
toywm does, for one client and one window. uapp is unchanged; the code
under test is the code that ships, down to its channel.

**One thread, two stacks.** The app's `main` runs on its own stack
(`ucontext`), and a futex wait -- the only place uapp's loop parks -- is
where it hands back to the test. Nothing races, and a frame read after a
settle is settled by construction, which is what `gui sync` buys a GUI
tool with a round trip. Threads were ruled out for exactly the races and
the waits they would bring back.

**What it does not stand in for** -- popup surfaces, dialog windows,
drag and drop, a proposed resize -- it REFUSES, and uapp takes the path it
already has for a refusal (a popup draws inside the window). The GUI tool
of an app keeps those, and everything that needs the real stack.

## The GUI suite skips a tool whose OBSERVED inputs are unchanged, rather than selecting by a map or dropping tests

By 2026-12-08 a full `gui_regress.py` run was 173 tools, ~7,100
tool-seconds over 8 guests, ~920 s -- bounded by the total, not by its
slowest tool (w16, 282 s). A guest boots to the desktop in ~4 s and idles
at 5-8 % of a core, and snapshot-booted guests saved 2-4 s a tool
(2026-11-18): the time is in the tools. So the only lever left in the
RUNNER was to run fewer of them.

**What real systems do.** Bazel reuses a test's result when the hashes of
its DECLARED inputs match its last pass; Google's TAP and Chromium select
tests by the build graph; BuildXL and tup OBSERVE what a process reads
(a sandbox, a file monitor) instead of trusting a declaration. A
hand-kept map from source directory to GUI tool would be the declared
shape -- and here it would be stale the day an app starts reading a new
file, which is exactly the fact that cannot be kept true by hand. So the
inputs are observed, in both places a tool reads from:

- **the guest**: the kernel's `fsdeps=1` keeps a set of every path the
  boot named -- `resolve_user_path()` for every syscall, the VFS's
  `resolve()` for the kernel's own reads, the `#!` and interpreter loads
  -- each once, from the first file system call, read back from
  `/dev/fsdeps` before the guest stops. A path that was MISSING is an
  input (a file appearing changes behaviour), and a folder's input is its
  list of names. Paths are hashed from `seed/`'s trees, which is what the
  fresh image is built from, so nothing is read back out of an image.
- **the host**: a PEP 578 audit hook in a `sitecustomize.py` gui_regress
  puts on the tool's `PYTHONPATH`, so the tool and every Python it starts
  list the repository files they imported or opened for reading.

A run's key holds what every tool shares -- `kernel.bin`, the image
recipe, the boot line, QEMU's version -- and a tool's key adds its VM
flags. Only a PASS with both lists whole is stored; a FAIL deletes the
tool's entries.

**Why the Process Monitor ring was not the recorder.** It exists and
names every path, but while armed every syscall declines the lock-free
path and takes the kernel lock at about twice the cost: the suite would
stop testing the path real use takes, and timings would shift. It also
starts only when a monitor arms it, so boot -- init, the WM, fontd -- is
missed, and a full ring drops. The path set is a hash probe under its own
spinlock, on only when the flag is.

**The build stamps are masked before hashing.** The commit id, the full
SHA and the build time are compiled into the kernel, toywm, tosh,
Settings and others (`gen_version.sh`), so unmasked every build reran
every tool. **The stamps are read from the built `kernel.bin`, never from
`version.h`**: any `make`, a dry run included, rewrites `version.h` for the
commit checked out while the binaries stay the last build's, and masking
with that id hashed every binary as changed (measured: a tools-only
commit, then a full run that skipped nothing). Masking makes an unchanged rebuild hash the same -- measured:
the build is otherwise byte-reproducible. A `-dirty` id is longer than a
clean one, and until the stamps had a fixed size (below) that moved
everything after it, so an uncommitted build and a commit never matched;
four entries are kept per tool. Moving the stamps out of the binaries (an
`/etc/os-release`) was not needed to make the cache work.

**Masking was not enough: a stamp must also be an ARRAY** (2026-12-09).
The first commit-to-commit run after the cache landed skipped nothing:
GNU ld tail-merges string literals, so a ktest's `"ff"` was stored inside
the commit id `"0cc6fd4ff"` (and under the commit before, inside
`"net-ddeeff"`) -- a pointer in `kfmt_cases` moved with the id, the
masked `kernel.bin` differed, the run key changed and every tool reran.
Masking cannot unmove a string. A `const char x[] = SAUNAOS_BUILD_ID;` is
plain `.rodata`, which is never merged -- Linux's `linux_banner[]` is an
array in `init/version.c` -- so the kernel's stamps live in `kversion.c`
as arrays (`kversion_full()` for a panic) and ring 3's in
`base/ubuild.h`; `tools/checks/check_stamps.py` refuses an object that
holds a stamp in a merged string section. Measured: kernels built at ids
ending `ff` and `00` differed by those 2 bytes before and are identical,
masked, after. sdl2-compat's `__DATE__`/`__TIME__` was the other
non-reproducible input: its compile takes `SOURCE_DATE_EPOCH`
(reproducible-builds.org's variable) set to the time of the LAST COMMIT
TO sdl2-compat ITSELF -- not HEAD's, which moves with every commit, so a
clean build (preflight's) would change libSDL2 just as often. The guard
is an object check rather than a standing two-id relink: the kernel links
in two passes around generated tables, and the check covers ring 3 in a
second as well.

**And a FIXED size** (2026-12-09, evening). The first code change's run
after that skipped 1 of 172 tools: preflight's build was `-dirty` (a docs
edit landed during its `make`), and each stamp array, sized by its string,
grew 6 bytes and moved everything after it. Every stamp is now
`SAUNAOS_STAMP_ARRAY` -- `SAUNAOS_STAMP_BYTES` long, the value asserted to
fit -- and the cache hashes a stamp as a marker with no NUL in it and the
NUL run ending a string that holds one as one NUL, since a longer id
leaves less padding. Linux's `linux_banner[]` is sized by its string,
which is enough where nothing caches on a binary's bytes. Measured: the same source built as
`11dc5de34` and as `11dc5de34-dirty` gives the same masked `kernel.bin`,
`tosh`, `toywm`, Settings and `w16`. The About programs still differ, as
they should: they say "plus local changes".

Measured after the array change: a docs-only commit's run skipped 163 of 173 tools in
3 minutes (16 before). A clean rebuild of one commit then showed the rest:
`/install/kernel.bin` is the kernel GZIPPED, whose stream hides the
stamps from masking and whose header carries the build's time, so a gzip
file that holds a stamp is hashed by what it holds (any other keeps its
raw bytes: a fixture re-encoded is a change); and a tool's LISTING of
`build/`'s top (which outputs exist) and of the scratch homes under
`build/hostui/root/` (`private.<pid>/`) changed with nothing read, so
those two are not host inputs -- every other listing, `seed/`'s and
deeper `build/`'s included, still is.
`tools/hostchecks/fsdeps_cache_hostcheck.py` keeps both and the masking.

**What it trades.** A change to the kernel, toywm or `libs/ui` -- read by
every tool -- still reruns everything, so this buys most on app-only
changes. A flaky tool's pass is reused like any other, so a flake rate is
measured with `--repeat` (which bypasses the cache), and `--full` runs
everything for a release. Dropping tests that overlap was not taken
without a measurement of what each one covers (the overlap report is its
own item).
