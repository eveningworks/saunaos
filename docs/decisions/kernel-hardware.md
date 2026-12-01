# Decisions: Kernel: hardware, time and power

Interrupts, clocks and ticks, the console, input devices, ACPI, power and thermal.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## Console scrollback is a character ring in vga.c, and the boot log is echoed to it

Two changes that only make sense together: the kernel now mirrors its
log to the physical console while booting, and the console keeps a
scrollback ring so what scrolled past is still readable.

Neither works alone. `klog_write()` went to the serial port and the
`dmesg` ring only, so the screen showed "SaunaOS booting..." and then the
shell -- scrollback would have had nothing of the boot to scroll back
to. And echoing the log without scrollback just moves text past too fast
to read. `kernel_main()` turns the echo on early and off again just
before `apps_start()`, so it covers boot and nothing else: leaving it on
would put every ATA retry and filesystem warning on top of whatever the
shell or the GUI is drawing.

Design points worth keeping:

- **The ring stores a colour per CELL, not per line.** Output here is
  routinely multi-coloured within a line (a green prompt then grey
  input, `ls`'s per-type colouring), and replaying it in one colour
  would be a visibly worse copy of what you saw. 256 lines x 256 cols x
  2 bytes = 128KB of `.bss`, sized like `g_bitmap` for the same reason:
  it must work before `heap_init()`.
- **Wrapping is recorded as a line break**, so the ring reproduces the
  *screen* rather than the logical text. The alternative reproduces text
  better but can't redraw what you actually saw after a `fontsize`
  change.
- **PageUp/PageDown are swallowed by `keyboard_getchar()`, the blocking
  reader -- deliberately not by `keyboard_try_getchar()`**, which is
  what the window manager polls. The GUI Terminal and Notepad have their
  own PageUp/PageDown scrolling of their own widgets; swallowing the
  keys at the driver level would break both.
- **New output snaps the view back to live** before writing, so the
  history and the live console can't interleave into nonsense on screen.
- **`vga_clear()` does not discard history**, which is what a terminal
  does -- and it's load-bearing here: boot itself clears the screen (via
  `vga_reflow()` when the persisted font size loads), so a scroll-back
  limit computed as "only if there's more history than fits a screen"
  concluded there was nothing to scroll to. The limit has an explicit
  one-step case for exactly that.

See the commit that added it.

## The entropy source stops short of a CSPRNG, on purpose

`kernel/lib/krandom.c` is RDSEED/RDRAND when the CPU has them, TSC
jitter when it doesn't, and a mixing function over whichever it got. It
is explicitly NOT a CSPRNG -- no entropy accounting, no reseed
schedule, no backtracking resistance -- and `krandom_quality()` exists
so a caller can find that out rather than assume otherwise.

The alternative considered was the Linux shape: an entropy pool fed by
interrupt/keyboard/mouse timing, seeding a ChaCha20 DRBG. Rejected for
this kernel because it would mean shipping and maintaining a stream
cipher, plus event hooks across several drivers, to dress up an input
whose actual quality is set by the machine underneath -- and under TCG
that input is timing measured against a software timestamp counter.
Entropy accounting on top of that would be a number that looks like a
guarantee and isn't, which is the failure mode this repo's testing
notes complain about most. Two honest labels beat one dishonest pool.

What was measured rather than assumed: three separate boots on the
jitter path produced three different values, so the fallback is not
deterministic under emulation. That is the claim it needed to survive;
it is not a claim about cryptographic strength. See the commit that added it.

## IRQ registration: one handler per line, framework-automatic EOI

`kernel/arch/x86_64/irq.c`'s table (`irq_register_handler()`/`irq_dispatch()`)
deliberately doesn't support multiple handlers chained on one IRQ line
-- every IRQ source this kernel has, or is about to add (a NIC), lives
on its own dedicated line in QEMU's default topology (confirmed by
build 390's `lspci`), so real IRQ-line sharing (which does happen on
busier real hardware) isn't a case that comes up here; registering a
second handler for an IRQ that already has one just replaces it.
`irq_dispatch()` also sends the PIC end-of-interrupt itself,
automatically, after calling whatever handler is registered -- not
left to each handler to remember. A forgotten EOI on a real IRQ line
silently stops all further interrupts on that line, a classic and
nasty-to-debug bug; removing the chance of it was judged worth the
small loss of flexibility (a handler can't EOI early, before doing
slower work). This replaced `isr_dispatch()`'s old hardcoded if/else
chain (timer/keyboard/mouse special-cased, everything else silently
EOI'd and ignored) -- including the timer, which now hands off to
`scheduler_tick()` from inside its own registered handler
(`idt.c`'s `timer_irq_handler()`) rather than a dispatch-level special
case, so every hardware IRQ (32-47) goes through one uniform path. See
`irq.h`'s top comment and the commit for build 400 for the full
writeup, including what got regression-tested (timer/scheduler,
keyboard, mouse) since this touched all three.

## The wall clock is a software clock, and NTP steps it rather than slewing

Three decisions taken together when network time landed, all about the
same thing: which component gets to know what about the time.

**The wall clock is an epoch plus a monotonic delta, not a CMOS read.**
`rtc_read_local()` used to poll the RTC on every call -- spinning on
register 0x0A's update-in-progress flag -- so the taskbar's once-a-second
redraw paid for a hardware transaction, the clock could only ever move in
whole seconds, and there was nothing for a time client to correct. It is
now `api/ktime.h`: read the RTC once at boot, record the clocksource
reading taken at that instant, and answer every query as the difference
added to the epoch. That is Linux's timekeeping in miniature.

The obvious alternative was to keep polling the CMOS and have
`SYS_SETTIME` write it. That is smaller, and it was rejected because it
leaves the two real costs in place -- second granularity and a port
transaction per read -- to save state that is two `uint64_t`s.

**It is deliberately not a `struct clocksource`.** `clocksource.h`
already refuses a wall clock in as many words, and the reason survives
contact with this: a clocksource must be monotonic, and this one jumps
whenever it is set. Wall time is built ON a clocksource. Putting it
behind the same interface would make "how much time has passed" and
"what time is it" answerable by the same call, which is the confusion
that interface exists to prevent.

**`SYS_SETTIME` takes UTC while `SYS_GETTIME` answers in local civil
time, and they are not inverses.** That looks like an oversight and is
not. The kernel holds UTC (the RTC is read as UTC and `tz.h` applies the
configured city's offset only when handing out broken-down time), NTP
hands out UTC, and the filesystem's stored epochs are local-derived for
reasons this file's own entry on file timestamps sets out. Three
reckonings already existed; what was new was a caller needing the UTC
one, so `QUERY_CLOCK` exposes it as a fact rather than bending
`SYS_GETTIME`'s long-standing contract. The hazard is stated in the ABI
comment, in the ring-3 wrapper, and here: a client that reads
`SYS_GETTIME`, adds a second and passes it back moves the clock by the
timezone offset.

**`/bin/ntpd` steps, and it is SNTP rather than NTP.** Full NTP
disciplines the clock's RATE against several servers and never lets time
run backwards. `ktime` has no rate to adjust -- it is an epoch and a
delta -- so slewing would mean a second kernel feature (a scaled
clocksource conversion, a servo, and a way to reason about a clock that
is deliberately running wrong) before a single packet could be useful.
Stepping is what SNTP specifies and what `systemd-timesyncd` does on a
first sync, and the blast radius here is small by construction: anything
measuring an interval uses `SYS_MONOTONIC_NS`, which a step cannot move.
The honest cost is that a wall-clock deadline can be jumped over, and
nothing in this tree holds one.

**And the client is a ring-3 program, as DHCP is.** Which server to
trust, how long to wait, how often to ask and what to do when nobody
answers are policy. The kernel exposes one verb, `SYS_SETTIME`, and
holds three settings it never acts on. The service is started always and
gated by `system.ntp`, which ships off -- one switch rather than two, so
turning network time on in System Settings needs no service enabled as
well. `telnetd` and `tftpd` ship disabled instead because they have no
setting to gate them and listen the moment they run.

## Clocksources: timekeeping is an interface, and CPU time is measured not counted

`kernel/include/kernel/clocksource.h` registers sources of monotonic time the way
`display_driver` registers cards: several may exist, the best-rated one
wins, and no caller names the hardware. Two exist -- the 100Hz PIT
(rating 110) and the TSC (300) -- and the scheduler bills CPU time by
asking whichever is live how much time actually passed.

**Why an interface at all, given the repo's second-real-caller bar.**
It clears the bar on arrival: the TSC was already there, calibrated in
`cpuid.c` and used by `gfxbench`, the relocation path and `krandom`,
with three call conventions and no abstraction between them. And the
CPU-accounting bug is the argument in miniature -- billing incremented
a TICK COUNTER rather than asking a clock how much time had passed, so
a yield (microseconds) was charged a full 10ms tick, every polling app
read a fake 100%, and the fix for that produced the opposite error
(anything finishing inside a tick read 0%). Both errors are the same
mistake: a tick count is not a duration. An interface that answers "how
long was that" makes the mistake harder to write.

**The split it encodes** is Linux's: TIMEKEEPING (a counter you read)
is a different job from TIMER EVENTS (deciding when to interrupt, still
a fixed 100Hz here -- Linux's `clock_event_device`). Conflating them is
how one number ends up meaning both "how often we interrupt" and "how
precisely we can measure".

**Wall clock is deliberately NOT a clocksource.** `rtc_read_local()`
answers "what time is it", which jumps when the user sets it and has
one-second resolution. Linux keeps clocksource and RTC apart for the
same reason, and an early draft of this survey had merged them.

**Raw counter plus mult/shift, not a `read_ns()` per source.** Each
source exposes its counter and a fixed-point ratio, and one audited
function does the conversion -- so the overflow reasoning lives in one
place instead of being re-derived per source. `ns = (delta * mult) >>
shift`, with the shift picked as large as the worst-case product allows,
because more shift is more precision and the limit is overflow. The
conversion runs on a DELTA rather than the absolute counter, which is
what makes wraparound a subtraction that works by construction and
makes switching sources mid-boot a matter of not touching the
accumulated total.

**An invariant TSC is required, not merely preferred.** Without
CPUID 8000_0007H EDX bit 8 the counter's RATE changes as the CPU
throttles, so a boot-time calibration silently stops being true and
every duration is wrong by whatever the CPU felt like doing -- a failure
whose only symptom is numbers that do not add up. A machine without it
keeps the PIT, which is coarse and correct, and correct beats precise.

**Reachability, which cost the most time here.** Plain QEMU cannot run
the TSC path at all: TCG does not implement `invtsc` and says so
(`warning: TCG doesn't support requested feature`), and KVM withholds it
even under `-cpu host` because a guest that has seen it cannot be live
migrated. The only way to exercise it is
`python3 tools/lib/vm.py --kvm --cpu host,+invtsc`, which `vm.py` now
supports and documents. The mirror problem is handled the way this repo
always handles it -- `notsc` on the GRUB command line keeps the PIT, so
the coarse path stays reachable on hardware where the TSC would win,
exactly as `nopat` and `ata nodma` do.

**What the accounting is worth now.** Measured under the TSC: a process
doing nothing but yielding for 300ms is billed 54 MICROSECONDS, which is
both plausible and invisible to the previous scheme in either of its
forms. Under the PIT the same run bills 0, which is honest for a clock
with 10ms resolution.

**The trap, found by the test.** Every path that stops running the
current process must bill BEFORE changing `current_index`, and the
first version missed one: when the KERNEL context was running there is
nobody to charge, but the start timestamp still has to move. Leaving it
stale handed the next process everything the kernel had just spent --
measured at 9.51 SECONDS billed across a 300ms window. `bill_current()`
is called unconditionally at the top of the rotation now.

## The framebuffer is write-combined via PAT, and `nopat` exists to make the MTRR fallback reachable

Reported as "drawing is really slow" on a real machine (an ASUS Zenbook
UX305FA) while being perfectly fast under QEMU. The cause was that
nothing in this kernel had ever set a memory type: `pat` and `mtrr`
existed only as CPUID feature-name strings in `cpu_features.h`. GRUB's
linear framebuffer is therefore whatever the firmware left it as, which
on real hardware is **uncached MMIO** — every store is a bus transaction
the CPU stalls on. `gfx_present()` compounded that by writing pixels a
BYTE at a time (three stores per pixel), so a full 1920x1080 frame was
6.2 million individually-stalled writes.

**QEMU cannot show any of this**, because its framebuffer is ordinary
cached host RAM. That is the important part for a future session: no
test in this repo can observe the bug, a clean `gui_regress` says
nothing about it, and the only instrument is `gfxbench` run on real
hardware.

**PAT is preferred over MTRRs** because it is per-page: it needs no
power-of-two size, no natural alignment and no free range register,
all three of which a variable-range MTRR demands and a framebuffer does
not reliably offer. Slot 4 of `IA32_PAT` is repointed at WC and slots
0–3 are left at their architectural defaults, so every mapping that does
not opt in keeps exactly the meaning it had; a page opts in by setting
the PAT bit and clearing PCD/PWT, which selects slot 4.

An MTRR marking a region UC does not defeat this — SDM Table 11-7 gives
UC(MTRR) + WC(PAT) = WC, which is why Linux write-combines framebuffers
through PAT without touching MTRRs either.

**The trap, and it fails silently in the dangerous direction:** bit 12
is PAT on a 2 MiB page, but on a 4 KiB page bit 12 is part of the
PHYSICAL ADDRESS and PAT is bit 7. Writing the huge-page bit into a 4 KiB
PTE does not fault; it silently repoints the mapping somewhere else. The
framebuffer is far above the kernel image so it is never in a range
`paging_enforce_wx()` split, but the code checks `PAGE_HUGE` rather than
relying on that.

**`nopat` exists because the fallback would otherwise be unreachable.**
PAT has been present since the Pentium III, so every machine this OS can
run on — QEMU's default model included — takes the PAT path, and an MTRR
path nobody can execute is a guess, not a fallback. This is the same
reasoning as `ata nodma` keeping the PIO disk path reachable. With the
flag, both were verified to boot and to report the mechanism they
actually used.

What is NOT proven by anything committed: that write-combining is
*faster*. It cannot be, in this environment. The speed claim can only be
settled by `gfxbench` on the real machine.

## The console is double-buffered because write-combining made its scroll 357x slower

Write-combining the framebuffer (see the PAT entry above) made every
drawing path in the system faster except one, and made that one
dramatically worse. WC is a **write** optimisation: stores are gathered
into burst transfers instead of going out one at a time. It does nothing
for loads, and it removes the caching that used to hide them -- a read
from a WC page is an uncached bus round trip with no cache fill and no
prefetch.

The framebuffer console was the one surface that read the framebuffer
back. It scrolled by shifting the visible pixels up in place, which is a
whole screen of reads, and its cursor saved the cell underneath itself
before painting over it, which is another read per blink. So the GUI got
faster (double-buffered, writes only) while the CLI got slower, and the
symptom was a scanline you could watch travel down a real display.

Measured with `gfxbench 20` under `make run KVM=1`, same build, the only
difference being whether the console had a back buffer:

| | ms per scrolled text line |
|---|---|
| direct (reads the framebuffer) | 178.5 |
| double-buffered | 0.5 |

Full-screen *fill* throughput was identical either way (17.3 GB/s), which
is what confirms the change touches only the read path.

The fix is the invariant, not the number: **the console never reads the
framebuffer.** It draws into gfx.c's back buffer -- which already
existed, is already a static array, and already had dirty-rect tracking
for the WM -- and publishes with `gfx_present()`. Scrolling becomes a RAM
memmove and the cursor's save becomes a RAM read.

Two things worth knowing before editing it. **Drawing and showing are
now separate steps**, so a path that prints and then halts without
reaching a flush point leaves its text in RAM only; the flush points are
`vga_present()` from `keyboard_getchar_mods()`'s idle loop, a throttled
present at the end of each `vga_putc()`, and an explicit call on the
panic path in `idt.c` (which is the one that would otherwise lose the
panic banner itself). And **there is deliberately no "dirty" flag in
vga.c** -- gfx.c already tracks the dirty box and `gfx_present()` no-ops
when it is empty, so a second copy of that fact could only ever disagree
with it, in the silent direction.

Why this was invisible for so long: plain QEMU's TCG ignores guest
memory types entirely, so both paths are equally fast under `make run`
and every test in this repo. `make run KVM=1` honours them, which is what
made it reproducible at all -- and is the reason `gfxbench` reports
which mode is live rather than just a number. See `kernel/drivers/vga.c`'s
double-buffering comment and `kernel/drivers/gfx_test.c`'s scroll KTESTs,
which pin the shift but explicitly cannot pin the cost.

## The legacy text console cannot be selected from GRUB, and `gfxpayload=text` does not do it

`kernel/drivers/vga.c` has a complete legacy 80x25 `0xB8000` backend, and
it is dead code on every normal boot: `vga_init()` only reaches it when
`gfx_init()` finds no usable linear framebuffer. The obvious way to make
it reachable -- a second GRUB menu entry with `set gfxpayload=text` --
was tried and **does not work**, and the measurements are worth recording
so nobody spends the time again.

`boot.asm`'s multiboot2 header carries a framebuffer request tag (type 5)
asking for 1280x720x32. GRUB acts on that *before* the kernel runs, so by
the time any kernel command-line word could be read the adapter is
already in a graphics mode and writes to `0xB8000` land nowhere visible.
That rules out a cmdline flag outright.

`gfxpayload` does not rescue it either. Two experiments, both booted and
read back from `dmesg`:

- With the header requesting 1280x720x32, `set gfxpayload=800x600x32` in
  the menu entry changed nothing -- still 1280x720. **That was the
  position, not the variable** (corrected 2026-10-27): the `multiboot2`
  command OVERWRITES `gfxpayload` from the header's request (GRUB's
  `multiboot.c`, `set_console`), so a value set before that line never
  reaches the mode switch. Set AFTER it, a size is honoured -- measured on
  QXL and on an RTX 2070's VESA BIOS, and what `toy_mode` in grub.cfg now
  relies on (`docs/decisions/drivers.md`, "A display SaunaOS cannot set
  gets its size from GRUB"). `gfxpayload=text` after the line was not
  tried.
- With the header's width/height/depth set to 0/0/0 ("no preference"),
  the resolution *did* change (GRUB chose 1280x800), proving the header
  edit took effect -- and `set gfxpayload=text` **still** produced a
  linear framebuffer. GRUB's multiboot2 loader always sets a graphics
  mode when the kernel carries a framebuffer request tag.

So making text mode selectable needs one of: a second kernel image built
without the framebuffer tag (a `make text-iso` variant, the way
`live-iso` is already a separate artifact), or a runtime
VGA mode-3 switch by banging registers directly, since there is no BIOS
`int 10h` in long mode. Neither is built. This is recorded rather than
attempted because the first is a whole second build of the kernel for a
fallback nobody has needed yet, and the second is a few hundred lines of
fragile register tables.

Note the fallback is not *entirely* unreachable in the meantime: it is
what runs on a machine where GRUB provides no framebuffer at all, which
is the case it exists for.

## A blank console cell gets the console's colour, and a coloured line pads to its own edge

Two rules in `kernel/drivers/vga.c`, from one visible bug: the panic
banner painted ragged red stripes across lines that had nothing to do
with it.

**A scroll fills the incoming row with the console's DEFAULT background,
not the live `cur_bg`.** The row scrolling in is blank -- nobody has
written to it -- so it belongs to the console rather than to whatever
colour a caller happens to have set. Filling it with `cur_bg` painted a
full-width band no text had asked for, and text drawn on that row later
only repainted its own cells, leaving the rest of the band behind. This
is the same reasoning `cursor_hide()` already spells out for the cursor
cell, applied to the other place that invents blank space.

**A newline with a non-default background pads to the end of the line.**
Otherwise a coloured run's right edge is wherever its text happened to
stop, which reads as a highlight rather than as a banner -- and made the
banner's appearance depend on whether a scroll had happened to fill the
row first. Padding makes it deliberate.

Two things about where that padding lives:

- It is in `vga_putc()`, the single funnel, **so the spaces go through
  `sb_record()` as well.** Done inside `fb_putc()` alone it would look
  right until PageUp redrew the line from scrollback without it.
- The padding **replaces** the newline on screen (writing the last column
  wraps, which is the same move) but **must still record one** --
  `sb_record('\n')` is what calls `sb_start_line()`. Skipping it
  accumulated all five banner lines into a single scrollback line, and a
  PageUp/PageDown round trip redrew the banner as one stripe with four
  lines missing. Found by testing the round trip, not by reading it.

And the loop bound is computed BEFORE the first space: looping on
`col < width` does not terminate, because writing the last column wraps
`col` back to 0. That fills the screen solid red, which is at least an
obvious failure.

## The keyboard's blocking readers are suspended while a compositor holds the role

Once init started the desktop at boot, the physical shell was left
sitting at a prompt BEHIND it -- and both were draining the same
keyboard ring. Whichever polled first won, so a key typed at the
desktop could be executed by an invisible shell. This was measured, not
predicted: `ps` typed over QMP into a running desktop ran the program.

It could not happen before, and the reason is worth keeping: `gui`
blocked the shell inside its own spawn-and-wait loop for as long as the
desktop lived, so the shell was never a competing reader. Making the
desktop init's child removed that accidental interlock.

The fix is one flag (`keyboard_suspend_blocking()`), set from the single
place the compositor role changes -- so registering, deregistering, a
kill and a fault are the same path, the argument `win_surface_revoke()`
already makes there. While it is set, ring 0's BLOCKING readers idle
instead of returning a key; the NON-blocking `keyboard_try_getchar*` are
untouched, which is what keeps `win_input.c` feeding the compositor.

**Why not the obvious alternative** -- don't start the shell at all on a
graphical boot. Because the desktop can die, and something has to be
there when it does. Suspending a live shell means the console comes back
usable the instant the compositor role is dropped, with no second
decision about when to start one.

This is NOT real console ownership and is labelled as such in
`keyboard.h`. A per-TTY input queue with a foreground process is the TTY
milestone's job. What it buys today is that exactly one thing reads the
keyboard at a time, which is the property that was actually broken.

The trap it introduces, recorded because nothing warns you: a compositor
that registers and then never draws leaves a console that is both blank
and deaf, which looks exactly like a hung machine. `target=text` on the
GRUB line is the way back, and the role being dropped on death is what
makes that rare.

**AND SUSPENDING THE READ WAS NOT ENOUGH, which is the half worth
remembering.** The first version put the check in the wait loop's `while`
condition only. That correctly stopped the reader consuming keys -- and
left the loop BODY running every iteration, where it calls
`vga_cursor_tick()` and `vga_present()`. Those are console upkeep, and
they publish into the framebuffer the compositor owns, so the shell went
on blinking a text cursor on top of the desktop at whatever cell its
prompt had left it. It was reported by the user from a screenshot: a
blinking block sitting on the Control Panel icon, with all 23 GUI tools
green.

`scheduler_idle()` had the right rule written down the whole time -- it
deliberately excludes the cursor tick and the present, because "console
upkeep belongs to whoever owns the screen, and the desktop owns it while
it is up". The bug was a second place that had to obey the same rule and
did not. `scheduler_idle()` itself stays unguarded in that loop, because
it is the one thing there that is not the console's: a suspended shell
must still drain the debug console and feed raw input to the compositor.

Two general lessons, and the second cost more than the first. **When you
suspend a loop, ask what its BODY does, not only what its exit condition
is.** And **a suite that only ever drives the system cannot see something
that happens when nobody touches it** -- every GUI tool here interacts and
then asserts on what changed, so a screen that paints itself while idle
was structurally invisible to all of them. `tools/tests/gui/idle_desktop_test.py`
asks that question now, with the taskbar clock as its own control.

## The keyboard layout is keyed on evdev keycodes, so only the PS/2 driver sees a scancode

**The bug that forced the question.** `|` could not be typed at all on an
`INPUT=virtio` boot, and worked perfectly on PS/2. The key is `KEY_102ND`
-- the extra key an ISO keyboard has between Left Shift and Z, which on
every Nordic layout carries `<`, `>` and, with AltGr, `|`. So a pipeline
was untypeable on one keyboard and fine on the other, which is not a
"some keys are unsupported" situation: it is the same keyboard behaving
differently for a reason the user cannot see.

**The mechanism was a table pointing the wrong way.** `input.h` declared
evdev the canonical event -- correctly, since that is what virtio-input
and a USB keyboard report natively -- but `/usr/share/kbs/*` was keyed on AT
set-1 SCANCODES. So the input core had to translate evdev DOWN into a
legacy encoding for every non-PS/2 device, through a hand-kept list. The
direct range stopped at 83 and the extended table only held 0xE0-prefixed
keys, so keycode 86 fell between them and was dropped.

**Filling the hole was not the fix.** A hand-kept table in the wrong
direction grows another hole the next time a device reports a key nobody
tried; the parity check that would catch it is a guard on a design that
did not need guarding. So the layout was re-keyed on evdev and the table
DELETED.

**What Linux does, which is what this now is.** `atkbd` translates AT set
1 into evdev keycodes and `hid-input` translates HID usages into them;
above that, everything -- the console keymap, XKB -- is keyed on
keycodes. There is exactly one translation, at the very bottom, inside
the LEGACY driver. SaunaOS had it inverted. Now `keyboard_feed_byte()` is
the only place in the kernel an AT scancode exists, and
`keyboard_key_event(keycode, down)` is what every driver reaches --
`input_report_key()` calls it with nothing in between.

**Why the data did not change.** evdev's numbering was taken from AT set
1, so the two agree for the whole primary block (KEY_1 = 2 = 0x02, up to
KEY_F12 = 88 = 0x58). Every value in `/usr/share/kbs` stayed the same; only the
key names did (`sc_2a=` became `kc_42=`, hex to decimal). That
coincidence is exactly why the old naming looked right for years, and
why the hole was invisible until a device reported a key from the part of
the range where the coincidence stops mattering.

**Two consequences worth stating.** `tools/gen/gen_kbs.py` got SIMPLER -- XKB
keycodes are evdev + 8, so it now emits what it already had instead of
converting down. And a layout file that parses to NOTHING is refused
rather than loaded, because a disk carrying the old `sc_` form would
otherwise produce an empty table and a keyboard that types nothing: a
dead machine, from a file that read perfectly.

**What is still hand-kept, and why that is the right place for it.** The
PS/2 driver's set-1 -> keycode table. A hole there breaks the LEGACY
path rather than every modern one, and `input_test.c` asserts that every
keycode the active layout maps is producible from some wire byte -- with
a second, named check for `KEY_102ND`, because the general one passes
vacuously on a `us` boot where no layout maps that key.

## The keyboard tap is off by default, and `kbd` never reads a key

`/bin/kbd` prints every stage of a keypress at once -- scancode,
keycode, character, modifiers. Two things about how it gets them were
real forks.

**Why it is OFF by default, and why that REVERSES what this entry first
said.** The original design recorded unconditionally, and the argument
was good: the question people actually have is *"what did the key I just
pressed do?"*, asked after it did the wrong thing, and an arm-and-drain
tap can only ever watch keys pressed from now on -- so every use of it
begins by reproducing the bug with the tool already open, and an
intermittent one may not oblige. `dmesg` makes exactly that trade.

What the argument left out is that **a ring holding the last ~128
keystrokes is a keylogger by any honest description, and this kernel has
no privilege model**: `SYS_QUERY` performs no check of any kind, so while
the tap is on any ring-3 process can read what was typed, including at a
prompt. For a single-user hobby OS the practical risk is small. The
posture is not small: "kernel keystroke buffer, enabled out of the box"
is not a property to ship in a system anybody else might run or read the
source of, and what it buys is a debugging shortcut on a machine you are
already sitting at. `dmesg` can make the opposite trade because a kernel
log line is not a record of what somebody typed.

So `kernel.kbdtap` is an ordinary tunable beside `kernel.kstack_track`,
off out of the box, persisted to `/etc`. Two details carry the weight.
**Disabling WIPES the ring** -- a switch that stops new records while
leaving the last hundred keystrokes readable is decorative, so off means
there are none in kernel memory; enabling wipes too, so a session starts
clean. The sequence numbers deliberately survive, being a counter rather
than data: restarting them would let a reader see a number it had
already seen, which is the one thing `seq` exists to prevent. And
**`/bin/kbd`'s live mode arms the tap for its own duration**, disarming
on every way out, so the common case is still one command -- while a tap
somebody deliberately left ON is left alone, since disarming it would
silently undo their choice and discard the history they were keeping.

The cost, stated rather than glossed: with the tap off, `kbd --last`
cannot explain a key that already misbehaved. That was the whole
argument for the original default, and it is the price of this one.

**The gate is proved by a KTEST, not by the GUI tool, and finding that
out cost a positive control.** `/bin/kbd --last` originally checked the
switch and returned before reading the ring, which reads as obviously
correct -- and made the tool structurally unable to notice the single
failure that matters: a tap recording while reporting itself off.
Deleting the gate from the kernel changed nothing it printed, so every
check written against the tool stayed green while the in-kernel KTEST
went red on exactly the right assertion. `--last` reads the ring FIRST
now and reports a non-empty ring under an "off" switch as a loud
anomaly, which is both better behaviour and what makes a test of it
discriminating. **Generalises: a tool that consults a flag before
looking at the thing the flag describes cannot check the flag.**

**Linux is not a precedent for keeping a history, and an earlier version
of this entry wrongly said it was.** Linux keeps none: evdev allocates
its ring buffer per OPEN CLIENT in `evdev_open()`, so with nobody
holding `/dev/input/eventN` the client list is empty and nothing is
retained -- which is exactly why `evtest` and `showkey` can only ever
watch keys pressed after they start. The nearest thing the input core
keeps is a current-state bitmap (`EVIOCGKEY`: which keys are down right
now), and the tty keeps queued input for a reader; both are state, not
history. Its reason is scale rather than privacy -- a ring per device
per client -- but the posture that falls out is the same one SaunaOS has
now landed on. Copy the shape, not the size -- and **check the claim**,
which is the rule this entry briefly broke, and which is most tempting
to skip exactly when the claim supports the conclusion already reached.

**Why it is `evtest`'s shape and not `showkey`'s.** Linux ships both,
because there are two questions. `showkey` puts the console keyboard
into `K_RAW`/`K_MEDIUMRAW` and prints what arrives -- it takes the
keyboard, works only on the console, and needs a keyboard MODE to
switch. `evtest` reads the input core's own events from a device node:
non-exclusive, sees everything regardless of focus, and changes nothing.
SaunaOS has no keyboard modes to add and no device nodes to read, but it
does have one confluence point every driver passes through
(`keyboard_key_event()`) and a registry for facts, so the log is a
`SYS_QUERY` class. That choice is what makes `kbd` usable inside a
Terminal window while the compositor owns the keyboard -- it is reading
a record, not competing for a queue.

**A version of it did read fd 0, to tidy up.** Keys pressed during a
live session stay queued for whoever reads fd 0 next, so the shell gets
them when its prompt comes back; draining them at exit seemed polite.
It was wrong twice. fd 0's non-blocking flag lives on the DESCRIPTION,
which is shared with that shell, so a tool killed mid-drain would hand
the shell a broken descriptor. And a console read PARKS while a
compositor owns the keyboard whether or not the descriptor says
non-blocking -- so the tidy-up hung the tool on precisely the ordinary
graphical boot it is most useful on. Not draining is also what `evtest`
does, and what any command that ignores stdin does.

**And live mode refuses the legacy `run` loader by name.** There is no
scheduler slot there, so `SYS_SLEEP` is refused (`-EPERM`) and -- the
part that is not written down anywhere else -- the monotonic clock never
advances either, because that context does not reach a timer tick. A
poll loop with a deadline then spins at full speed against a deadline
that can never arrive and takes the machine with it. `/bin/less` carries
the same hazard as prose in a comment; prose is not enough when the
failure mode is a dead machine rather than a slow pager, so this one is
a guard: `sys_sleep_ms(0) < 0` means "no slot", and it says so and
exits. It also moved the idle timeout from counting polls to reading the
clock, since a poll count silently assumes the sleep between polls works
and takes the length it asked for.

Since 2026-11-09 `run` has a slot, so live mode works under it; the guard now only meets a caller with no slot (a KTEST).

## Every key on the keyboard reports something now, and the keypad reports characters

The `KEY_*` vocabulary grew one code per caller, which is a reasonable
way to start and leaves a bad end state: pressing **Insert, the Menu
key, Caps/Num/Scroll Lock, Pause, Print Screen or anything on the
numeric keypad produced nothing at all.** Not an unknown code -- nothing.
The layout had no entry, `keyboard_layout_translate()` returned 0, and
the key was indistinguishable from one nobody pressed.

That is a bad property for an input layer specifically: **an app cannot
bind what it never sees**, and "does this keyboard work?" had no answer
for about a third of the keys on it. Found by porting Doom, which binds
F1 through F11 -- of which this kernel emitted F2, F3, F4 and F10.

Four decisions inside it:

- **The function row is complete, F1-F12.** Half a row is worse than
  none: F6 and F9 are quicksave and quickload, the two anybody actually
  reaches for.
- **The keypad emits CHARACTERS, not codes.** Its whole purpose is
  typing numbers, and an app that had to learn twelve new `KEY_*` values
  to receive a `7` would be the wrong shape. Keypad Enter sends the same
  `\n` the main Enter does, as on every OS.
- **NumLock's off-state is deliberately not modelled.** On real hardware
  NumLock off turns the keypad into a second set of arrows, and the
  failure mode of getting it wrong is a keypad that types nothing while
  the light says otherwise. Always-numeric is what a keypad is for; the
  arrows are a few inches to the left.
- **Caps Lock is the one lock STATE kept** (since 2026-09-29; it
  reported its press and changed nothing before). It inverts Shift on an
  "alphabetic" key -- xkb's rule: unshifted a lowercase letter, shifted
  its capital -- decided from the layout, so digits and punctuation are
  untouched and Caps+Shift types lowercase. Toggled on the press and not
  on a typematic repeat. The PS/2 keyboard's light follows through
  `input_source.set_leds` (0xED and the LED byte, advanced by the ACKs in
  the interrupt, as Linux's atkbd does); a USB keyboard's does not yet.
  Scroll Lock still reports its press and changes nothing.

Two scancode wrinkles worth knowing, both in `keyboard_feed_byte()`:

- **Pause is six bytes and has no break code, so the parser reports its
  release.** `E1 1D 45 E1 9D C5`, and nothing else uses the `E1` prefix
  -- so the press is reported when the prefix arrives, the release at
  once after it (e08a7073; a press with no release had cost a reserved
  slot in the key streams and a stuck key in the positional one), and
  the five bytes behind it are counted out.
- **The fake shifts around Print Screen are dropped.** A PS/2 keyboard
  brackets PrtSc with `E0 2A` / `E0 AA` so a DOS-era reader saw a
  shifted key. Taking those at face value would report a Shift nobody
  pressed -- and leave `shift_pressed` stuck on if the release half were
  ever missed.

### And the waiver that had never worked

Growing that switch past twenty branches made `tools/checks/check_dispatch.py`
fail -- on a construct whose author had already waived it, inline:
`switch (keycode) { // dispatch-ok: ...`. The checker looked only at the
lines ABOVE the construct, so a trailing comment on the switch's own line
could never be seen. Nothing had failed before because both constructs
written that way were under the branch limit; the first one to grow past
it reported a chain that had been "waived" for months.

The checker accepts the trailing form now. **A waiver mechanism that
silently does not waive is worse than none**: it reads as protection at
the call site and provides none, and the moment it matters is exactly
the moment somebody is busy with something else.

## S5 is not one write: the wake sources have to be turned off first

**Measured on hardware, 2026-08-31.** An ASUS notebook running the live
image rebooted instead of powering off, every time, and Linux Mint shut
the same machine down. Two things were missing, both of which Linux does
before every sleep and neither of which any test here can reach -- a
QEMU guest has no pending wake event to come back up on:

- `PM1_STS` was never cleared. `PM1a_EVT_BLK` was not even parsed, only
  `PM1a_CNT_BLK`; the wake-status bits live in the former.
- The GPE blocks were never parsed either, so nothing disabled them.

**Which one bit is known, because it was measured rather than reasoned
about.** The `nogpe` boot flag skips the GPE disable and keeps the
`PM1_STS` clear; with it the machine reboots, without it the machine
stops. **The GPE disable is the fix.** That laptop's `GPE0_BLK` is 32
bytes -- 128 general purpose events, among them its lid, its embedded
controller and USB -- and one of them was armed and pending. Clearing
`PM1_STS` alone was NOT sufficient. Whether it is needed at all was not
tested and is kept regardless: the spec requires it, Linux does it, and
the cost is two `outw`s.

**AND THE ENABLES ARE A DILEMMA, WHICH TOOK THREE TRIES.**
Masking every GPE and leaving it masked shut the machine down and then
took **two presses of the power button** to start it again -- the second
symptom of one mistake, reported by the same person on the same machine.
Linux disables every GPE, clears the statuses, and then re-enables the
WAKE-CAPABLE ones, which it knows from each device's `_PRW` object.
There is no AML interpreter here to evaluate one, so what goes back is
what the firmware had enabled: a superset of the wake set, and the
alternative is leaving the power button's own GPE masked. **And restoring them all brought the reboot straight back**, which is
the finding that matters: clearing a status does nothing if the source
is still ASSERTING it. A level-triggered GPE -- an embedded
controller's is -- re-latches within a few port cycles, and a set status
with a set enable is a wake. So the two obvious fixes each break what
the other fixes, and there is no correct middle by guesswork. That is
exactly the problem `_PRW` exists to solve.

**The middle by MEASUREMENT was tried and it failed, which is the most
useful result of the three.** Mask, clear, read the status back, rearm
only the bits that stayed quiet: the machine rebooted, and NOTHING had
re-latched to be masked. So the source that wakes it is not asserting
when the sleep is prepared -- it fires during or after the transition,
and no measurement taken at one instant can find it.

**What shipped is therefore the first version: disable everything and
leave it masked.** That laptop then takes two presses to start
(`docs/roadmap/bugs.md`), and this entry used to blame the masked GPEs for it,
calling `_PRW` load-bearing. **Measured on 2026-10-09, that was wrong.**
The machine's power button is the fixed PM1 button (FADT `PWR_BUTTON=0`,
no `PNP0C0C` device in the DSDT), so no GPE mask can reach it. All 17 of
its `_PRW`s are Methods, and none wakes from S5 (`tools/dev/aml_walk.py
--prw`). Linux re-arms a device's GPE for S5 only when `_PRW` says it
wakes from S5, so Linux's wake set there is empty: masking everything
IS the correct S5 answer on this machine. And a shutdown done by the
firmware itself needs one press. So the two presses come from something
saunaos's path does or skips -- entering ACPI mode at the last moment,
or not running `_PTS` -- and the boot words `acpimode=` and `gpewake=`
isolate it one boot at a time.

**The answer, measured the same day: the ACPI-mode switch.** Same build,
same machine, one boot word apart: entering ACPI mode and then writing
S5 needed two presses to start again; writing S5 in legacy mode needed
one. So when the firmware leaves ACPI mode off at boot, `acpi_poweroff()`
now writes S5 in legacy mode first -- the path the firmware's own
power-button shutdown takes, which on many chipsets is an SMI trap of
the sleep write, where the firmware does its own preparation -- and
enters ACPI mode only if the machine is still running half a second
later. In ACPI mode the firmware expects the OS to have run `_PTS`
first; on that DSDT `_PTS` tells the embedded controller the sleep
state and sets two chipset bits, and SaunaOS, with no interpreter, cannot
run it. Linux and Windows do the opposite -- ACPI mode from boot, `_PTS`
run -- and SaunaOS deliberately differs because the half of that it can
do is the half that broke the machine. `acpimode=poweroff` keeps the old
order for an A/B on the next machine.

**Confirmed on a second machine the same day:** the Kaby Lake desktop,
whose firmware also leaves ACPI mode off, powers off through the legacy
path and starts on one press (maintainer). The ACPI-mode fallback has
not run on any machine yet: every one so far stopped on the legacy write.

**One thing that was missing throughout and is now fixed regardless:
the sleep write is TWO writes**, the sleep type first and the enable
second, as `acpi_hw_legacy_sleep()` does. One write carrying both is
what this used to do and what some chipsets are documented not to
accept. It did not fix this machine; it is correct anyway.

**Why a flag rather than a bisect.** Both fixes landed together, so a
machine that stops is consistent with either, and the machine in
question is not one any harness here can drive. `nogpe` turns the
attribution into one boot -- the argument `nopat`, `notsc` and
`novirtio` already make, and the reason those exist.

**And why `acpidebug` exists at all: the failure destroys its own
evidence.** A machine that reboots takes the log with it, a live image
has no disk to keep one on, and the console is gone after the reset. So
the flag prints the plan on screen and pauses ten seconds. Its limit is
worth knowing: shutting down from the DESKTOP leaves the compositor
owning the screen, so the text is invisible and only the pause is
observable -- reading it needs a shutdown from the text target.

**The theory this disproved.** `acpi` reported `ACPI mode: no` on that
machine, which made the firmware handing over in legacy mode look like
the cause: writing `SLP_EN` to `PM1a_CNT` outside ACPI mode is trapped
to an SMI on many chipsets, and what the handler does is its own
business. `acpidebug` printed `ACPI mode ON` -- the SMI handover at port
0xb2 works, and `acpi` says `no` at boot only because
`enable_acpi_mode()` does not run until the poweroff attempt. A cheap
check retired a plausible mechanism that would have cost a day.

## ACPI mode is entered at boot for the power button, and handed back before S5

**The fixed power button raises an SCI, and the SCI exists only in ACPI
mode.** QEMU's SeaBIOS and the ASUS both hand over in LEGACY mode, so the
kernel now enters ACPI mode at boot, as Linux and Windows do, and arms
PM1's `PWRBTN_EN` (`kernel/acpi/acpi_sci.c`). A press sends `SIGPWR` to
init, which runs the shutdown it already had -- logind's
`HandlePowerKey=poweroff`, with no input layer between; a Leave page or
a setting is a later round.

**Every GPE stays MASKED.** The SCI is level-triggered, so a status
behind an enable nobody services is an interrupt storm, and every GPE
needs AML to service (`_Lxx`, the embedded controller's `_Qxx`). Linux
masks them all at init too, then enables the ones it has handlers for;
there are none here. The cost: an embedded controller's events go
unanswered in ACPI mode, where in legacy mode the firmware's SMM took
them. A machine where that matters boots with `acpimode=legacy` and has
no power button.

**And power-off LEAVES ACPI mode first, which neither Linux nor Windows
does.** The S5 entry above measured why: on the ASUS, S5 written in ACPI
mode needs two presses to start again, because the firmware expects the
`_PTS` it cannot get from here; S5 in legacy mode takes the firmware's
own path and needs one. So when the firmware handed over in legacy mode
(`ACPI_F_FW_LEGACY`, decided at FADT parse, before the boot changes it),
`acpi_poweroff()` writes `ACPI_DISABLE` to `SMI_CMD`, waits for
`SCI_EN` to drop, and writes S5 -- with ACPI-mode S5 still the fallback.
Firmware that booted in ACPI mode (OVMF, UEFI laptops) keeps it.
`acpimode=poweroff` writes S5 in ACPI mode, for an A/B.

**MEASURED THE SAME DAY, ON THE ASUS: THE HAND-BACK IS NOT ENOUGH.**
`acpidebug` showed S5 written once, in legacy mode, after a working
`ACPI_DISABLE` -- and the machine still needed two presses to start.
Shut down from the Start menu, no button press involved: ACPI mode for
the session, two presses; `acpimode=legacy` throughout, one. So it is
RUNNING in ACPI mode that the firmware holds against the next start, and
the likeliest reason is its embedded controller, whose events arrive on a
GPE with `_Qxx` methods nothing here can run. **So a machine whose
firmware booted in legacy mode AND has an embedded controller (an ECDT,
or a PNP0C09 device) stays in legacy mode and has no power button**;
`acpimode=boot` overrides it. QEMU has no EC and keeps the button. The
real fix is running the EC's methods and `_PTS`, which is an AML
interpreter: `docs/design/aml-design.md`.

**A press before init has its handler is dropped**: init cannot die of
an unhandled signal (`do_default_action()`), so the kernel's SIGPWR is
discarded with a log line. `boot_smoke_test.py` waits for init's
`startup finished` before pressing, and fails if the guest does not
power itself off.

## AML is run by a vendored uACPI, not ACPICA and not our own

**Scheduled 2026-11-10, reversing "ACPI stops at the tables" below and
`docs/design/aml-design.md`'s "stage 4 NOT SCHEDULED".** The power button needs
ACPI mode, and the ASUS measured that a session in ACPI mode costs a
second press at the next start unless the firmware's Methods run -- its
embedded controller's `_Qxx` and `_PTS`. Battery, lid and thermal are
Methods too, so every laptop feature past the power button hits the same
wall.

**Why not write it.** Firmware is tested against Windows' interpreter,
not the spec; an interpreter here would spend years meeting quirks one
machine at a time, each found the way the two-press bug was. **Why not
ACPICA**, which Linux, FreeBSD and Haiku carry: several times uACPI's
size, with a portability layer larger than `kernel/acpi/` was. **uACPI**
is MIT, ~26k lines of C, no floating point, written to be embedded
through a callback table, and already runs in some twenty hobby and
research kernels -- the same shape as Linux's choice (vendor the
interpreter, own the glue and the EC driver) at a size this tree can
carry.

**What it costs.** The first third-party code in the kernel, parsing
AND RUNNING firmware in ring 0 (as Linux does), under userland's
never-edited-upstream rule. Staged behind `acpi=uacpi` until the ASUS
starts on one press with its button armed: `docs/design/aml-design.md`, stage 4.

## uACPI comes up in a kernel thread after the scheduler, not in `acpi_init()`

**Decided 2026-11-28 (stage 4a, `docs/design/aml-design.md`).** The obvious
place for an AML interpreter is beside the tables, in `acpi_init()`.
That runs before the frame allocator and the heap, in the kernel
context, which can park on nothing -- while uACPI allocates on every
step, waits on semaphores, and runs firmware that may `Sleep()` or spin.
So the tables stay early and the interpreter starts in `kacpid`, a
kernel thread started beside `fs_threads_start()`, which then serves
uACPI's deferred work. **Linux has the same split**: ACPICA's table
manager in `acpi_table_init()` early, the interpreter at
`acpi_bus_init()` from a `subsys_initcall`, and GPE and Notify work on
the `kacpid` workqueue.

**Boot does not wait for it** (the maintainer's pick over "boot waits",
which would make every later step free to assume the namespace but
lets a firmware `_INI` that sleeps or loops stall the whole boot). A
consumer waits on `ACPI_UACPI_READY`. Not waiting is not free: a kernel
thread runs on core 0 with interrupts off, so each step holds that core
(`kacpid` yields between them), and with one core boot waits anyway. **The cost lands in 4d**: PCI
drivers probe at `INIT_BUS`, before the scheduler exists, so a `_PRT`
evaluated by uACPI cannot route their interrupts at probe time.
**Answered 2026-11-29** without moving this placement: a pin requested
before the namespace is up is queued and attached by `kacpid`
(`docs/decisions/drivers.md`, "A PCI pin is attached once the namespace
is up").

## The embedded controller is polled -- a 1 ms spin, then parks -- and `acpi=uacpi` enters ACPI mode for it

**Decided 2026-11-28 (aml-design.md stage 4b, the maintainer's picks).**
The embedded controller is SaunaOS's own code on uACPI
(`kernel/acpi/uacpi_ec.c`, the byte protocol in `ec_proto.c`), as
Linux's `drivers/acpi/ec.c` is on ACPICA. Two choices a later session
would otherwise reopen:

**Each wait for IBF/OBF spins up to 1 ms, then parks 1 ms between polls,
and fails at 500 ms.** Linux has two modes: GPE-driven, where each byte
sleeps until the EC's GPE reports the buffer changed (its default), and
polling, a ~550 us spin and then sleeps, 500 ms in all. SaunaOS polls:
every transaction then depends on nothing but the two ports, where a
GPE-driven byte also depends on GPE delivery that is unproven on most of
the machines it runs on. The first build spun for 1 ms and gave up -- and
the ASUS measured a 934 us byte, then a 2027 us one, which would have
failed a firmware access; the nap path took it. So the lock is a
`kmutex`, held across a nap; `kacpid` is the only thing running AML.

**`acpi=uacpi` lifts the "legacy-mode firmware with an EC stays in legacy
mode" exception (`acpi_sci.c`).** The exception was there because nothing
could run the EC's `_Qxx`; with the interpreter serving them, ACPI mode
is Linux's answer too. Without ACPI mode no SCI arrives and the EC's GPE
belongs to the firmware's SMI handler, so events are off in legacy mode.
When that promise fails -- the interpreter fails or cannot start, or the
EC's events cannot be turned on -- ACPI mode is handed back
(`acpi_sci_ec_unserved()`), so a broken interpreter leaves the machine as
it was without the word. The cost until stage 4c runs `_PTS`: under
`acpi=uacpi` the ASUS may
again need two presses to start after a session -- acceptable behind a
word that is off by default, and 4c's acceptance test is exactly that.

**MEASURED 2026-11-28 ON THE ASUS, AT 36792c5a (stage 4c built): ONE PRESS
EVERY WAY, SO THE CONTROL DID NOT DISCRIMINATE.** Shut down and started
again, one shutdown each after a session of minutes: `acpi=uacpi` (`_PTS`
run, uACPI's S5 in ACPI mode) from the Start menu and from the power
button -- one press; `acpi=uacpi acpimode=poweroff` (no `_PTS`, the
ladder's S5 in ACPI mode, the EC served) -- one press; `acpimode=boot`
WITHOUT the interpreter (a session in ACPI mode, the EC unserved, handed
back for a legacy S5 -- what measured two presses on 2026-10-09) -- one
press; and that last one again with the TCO watchdog driver skipped
(a temporary `noitco`, reverted -- the driver landed 2026-11-15, after
the two-press measurement, and clears the chipset's latched TCO status
at every boot) -- one press, so it is not the watchdog. So the
two-press start did not reproduce on this build at all, and what
changed since is NOT established; a long session with EC events (lid,
battery, the charger) left pending at shutdown is the untested
candidate. `_PTS` stays
because Linux and Windows run it, not because it was shown necessary
here.

**Rejected:** a 20 ms busy bound (the smallest change, but a slow EC then
holds core 0 with interrupts off for 20 ms a byte); burst mode (Linux
uses it only around multi-byte accesses, and nothing here has needed it).

## The battery's critical shutdown is the kernel's, the lid's action the compositor's

*2026-11-28, uACPI stage 4e (`docs/design/aml-design.md`).*

On Linux neither is the kernel's: `battery.c` and `button.c` publish
facts (a `power_supply`, an `SW_LID` input switch), and UPower's
`CriticalPowerAction` and logind's `HandleLidSwitch` act on them in user
space. Windows' power manager, in the kernel, does both. SaunaOS splits
them, each where its consequence lives:

- **The critical charge is the kernel's** (3% on battery for 20 s, or
  the firmware's own critical bit: SIGPWR to init, the power button's
  clean shutdown). A text-mode boot has no desktop and no UPower, and
  running out of charge mid-write is the one outcome that costs data
  whatever is running -- so the rule must hold with nothing in ring 3
  watching. Two readings 20 s apart, so one bad sample cannot do it;
  `battery=noshutdown` turns it off, so a firmware that reads 0% for ever
  cannot make the machine unbootable.
- **The lid's action is the compositor's** (`desktop.lid`: lock and
  screen off by default, screen off, shut down, nothing). Each choice is
  something only the desktop can do -- lock the session, ask apps to
  close -- and it is a person's setting, as Windows' "When I close the
  lid" is per plan. With no S3 there is no sleep among them, and the
  kernel only publishes the lid as a fact with a change count.

**What was not done.** An input event for the lid (Linux's `SW_LID`):
the compositor reads `QUERY_POWER` once a second, as it does the drives
and the network, and a second is within what Windows takes to react; a
switch event is worth it only once something other than the desktop
wants the lid. A "Battery low" notice from the kernel: the desktop owns
notices, and a shell has nowhere to show one.

**An info package with every number unknown is not information.** The
ASUS answers its default `NBIX` until its EC has read the pack, and a
parser that took it would have cached "unknown" for the boot; it is asked
again at each reading instead (every 10 s for the first minute), as a
`_BST` that does not parse leaves the last good reading standing.

## A thermal zone is read on a timer, its passive cooling caps at base with turbo off, and the runtime GPEs run

*2026-11-28, uACPI's thermal zones and `_PRW` (`docs/design/aml-design.md`, 4e).*

**Read on a timer, not on demand.** Linux evaluates `_TMP` on every read
of `/sys/class/thermal/thermal_zoneN/temp`. Here a reader copies a
published record under a spinlock and never touches the namespace -- the
supplies' rule, so a syscall never waits on an embedded controller -- so
kacpid reads each zone on its `Notify(0x80)`, every `_TZP` when the
firmware asks, and otherwise every 5 s (`thermal.tzp=` moves it) so Task
Manager's chart moves. A zone with no `_TZP` that notifies only at its
trips would otherwise show one number for minutes.

**Passive cooling is the ACPI formula on a frequency ceiling.** `_PSV`,
`_TC1`, `_TC2` and `_TSP` drive the spec's integral controller (Linux's
old `acpi_thermal_passive()`; `thermal_policy.c`), and its percentage is
a ceiling on every core: `IA32_HWP_REQUEST`'s maximum on an HWP CPU,
else `IA32_PERF_CTL` between the lowest ratio and BASE with turbo
disengaged (bit 32). **Not up to the turbo ratio**: any ratio over base
is a turbo request, which the CPU answers with its highest turbo ratio --
measured on the ASUS, 16 asked, 20 run, until the ceiling went to base
with turbo off (63% gave ratio 8, a busy clock of 798 MHz). The first
limit saves each core's register and 100% writes it back, because
nothing else in SaunaOS writes either. Linux uses cpufreq's policy max
or T-states (`_PTC`); SaunaOS has no governor, so the thermal ceiling is
the only writer -- the power-saving governor on the roadmap ("CPU
frequency scaling without HWP") will have to take the lower of the two.

**The critical trip is the kernel's**, as the critical battery is (the
entry above): SIGPWR to init on two readings a second apart;
`thermal.crt=-1` turns it off, Linux's word. The desktop only tells
(`wm_thermal.c`: "Running hot" once a spell, "too hot" within 5 C), and
`desktop.hot_notices` turns both off for a sensor that reads wrongly
high -- the cooling and the shutdown stay, as `thermal.crt=` is the
kernel's word for those.

**The runtime GPEs run, on every machine with `acpi=uacpi`.** Every
`_PRW`'s GPE is marked for wake, then `uacpi_finalize_gpe_initialization()`
enables every other GPE with an `_Lxx`/`_Exx` method -- what Linux does at
the end of its namespace scan. The alternative, leaving them off, keeps
eight ASUS firmware methods from ever running and keeps the machine's
behaviour unlike every other OS's on it; the price is firmware code on
every event, which `acpi_mask_gpe=` (Linux's word) and `nogpe` answer.
Wake at power-off: only a power button, sleep button or lid that wakes
from S5 is armed, Linux's default -- a network card's `_PRW` armed by
default would turn the machine on with traffic.

**coretemp sits beside the zones in one list** (`QUERY_THERMAL`), not as
another class: a person asks "how hot is it" once, and a desktop without
`_TZ` (the X99) has only the CPU's own sensors.

## ACPI stops at the tables, and `_S5_` is the one deliberate exception

`kernel/acpi/` finds the RSDP, walks the RSDT or XSDT, and decodes the
FADT and the MADT. It also byte-scans the DSDT for one AML object. That
combination looks inconsistent, and the inconsistency is the decision.

**What real systems do.** Linux and Windows both carry a full AML
interpreter -- ACPICA and the NT AML engine -- and *evaluate* `\_S5` to
get the sleep type before writing PM1a_CNT. Neither hardcodes a port or
a value; both derive everything from the FADT. ACPICA is around 100,000
lines and implements a bytecode virtual machine with its own object
model, namespace, mutexes and operation regions, because AML methods can
touch PCI config space and the embedded controller and call each other.
That is the price of the general answer, and it buys battery status,
thermal zones, S3, hotplug and GPE dispatch.

**SaunaOS wants exactly one thing out of AML.** The FADT gives the port
to write and every bit of the sleep register's layout; the only fact it
does not carry is the three-bit sleep type for S5, and that lives in a
`Name (\_S5, Package (...) {...})` object in the DSDT. That object's
grammar is fixed -- a NameOp, a PackageOp, a PkgLength, an element
count, then constants -- and decoding it is sixty lines with no
namespace, no evaluation and no side effects, because a Name is data.

So the boundary is: **anything that is a fixed-layout structure gets
parsed; anything that requires EVALUATING AML does not exist here.**
Battery, thermal and S3 all fall on the far side, which is why they are
still roadmap items rather than "nearly done now that ACPI is in".

**THIS BOUNDARY WAS MOVED ON 2026-08-31, and the old line was drawn in
the wrong place.** A laptop needed its GPE wake set to stay powered off,
and that set is written down as a `_PRW` object per device. `_PRW` is a
`Name` holding a constant `Package` -- data with a fixed grammar,
exactly like `_S5_` -- so it falls on the NEAR side of the boundary as
stated, while this entry's own list of far-side things named "GPEs". The
list was imprecise: what GPE *dispatch* needs is evaluation; what a wake
SET needs is a walk.

The decision now is that SaunaOS gets a NAMESPACE WALK -- declarations
parsed, every Method body skipped by its PkgLength, nothing executed --
and still no interpreter. `docs/design/aml-design.md` stages it and carries the
honest case against, including the part that has not changed: the
things a person actually wants from ACPI on a laptop are all Methods,
so a walk lands one wake set and stops at the same wall one level
further in.

**Why a walk rather than a second byte scan.** `acpi_scan_s5()` is a
signature hunt with no notion of scope, which works because `_S5_` is
unique and at the root. `_PRW` is neither: it appears once per
wake-capable device. A second scan would be the third copy of a pattern
that wants to be a parser, and each copy works by luck.

**Why not skip AML entirely and assume a sleep type.** This was the
cheaper option and it is what makes the difference between working and
not working on the hardware that motivated the change. QEMU's `_S5_`
says 0, so `outw(0x604, 0x2000)` -- the old hardcode -- is accidentally
correct there; VirtualBox and most real firmware say something else, and
writing the wrong sleep type to a real PM1 control register is a request
to enter a state that is not S5. "Assume 5, it is the common value" has
the same shape as the hardcode it would replace: right until the machine
where it is not, which is the machine that is hardest to debug.

**The scan REFUSES rather than guesses**, which is this repo's parser
rule and matters more here than usual. It accepts a `_S5_` introduced by
NameOp (directly or behind a root or parent prefix) whose package
elements are ZeroOp, OneOp or a byte constant, and nothing else -- not a
DWordPrefix, not the four letters appearing inside a string. A refusal
leaves ACPI_F_S5 clear, `/bin/acpi` prints `poweroff: no`, and
`system_poweroff()` falls through to the legacy write and then to a halt.
An acceptance that guessed would write a real sleep request built out of
whatever bytes happened to follow.

**Why the fallbacks stayed.** `system_poweroff()` tries ACPI, then the
0x604 shortcut, then halts; `system_reboot()` tries the FADT's reset
register, then the 8042 pulse, then halts. Each rung covers a machine
the one above it does not, and the ordering is "what the firmware asked
for" before "what usually works". The cost is that the observable
outcome is the same at every rung -- the machine stops -- so which rung
ran is only visible in the log, which is why each one prints a line and
why `tools/tests/sweep/poweroff_test.py` asserts on those lines rather than on the
machine stopping.

**The MADT is here for a different reason** -- it is
`docs/design/smp-design.md`'s Stage 1, which wanted the table walk anyway.
Parsing it alongside the FADT costs one file and makes `lscpu` able to
count cores at all, which CPUID cannot do. Nothing is started on them,
and the list says `online: no` for every entry so that it reads as a
fact rather than a claim.

**One thing the tables are NOT used for yet: HPET.** Its table is found
and listed now, and registering it as a third clocksource is the item
that was waiting on exactly this. It was deliberately not done in the
same change: it is a clocksource question, not a power question, and
bundling it would have made the poweroff fix untestable on its own.

## The kernel still never mixes: a sound DAEMON owns the one stream

`/bin/soundd` opens the machine's single exclusive PCM stream and mixes
every client into it. Nothing about the kernel's contract changed --
`SYS_SND_OPEN` is still exclusive, still refuses a second opener with
`-EBUSY`, and still knows nothing about mixing.

**Why a daemon and not kernel mixing.** The original sound decision
already said it: *"If two audible apps ever matter here, the answer is a
userspace sound daemon owning the one stream."* Mixing drags resampling,
format policy and per-client state in with it, which is why ALSA's
`dmix` is a library, PulseAudio and PipeWire are daemons, Windows' audio
engine is a service, and Android's AudioFlinger is one too. A malformed
stream can at worst take down the daemon, which init restarts.

**The problem it fixes was not theoretical.** An app asks for sound once,
at startup, and treats failure as "no sound is not an error" -- so
starting Minesweeper while the Audio Player held the card left the game
**silent for its entire life**, with the only notice in a log. It was
reported as "audio does not work on this machine", and the machine's
driver was fine.

**A client ring is the KERNEL's ring, shape for shape.** The daemon
plays the part the hardware plays: it advances `hw_pos` as it consumes
and zeroes each chunk before moving past it. That one inherited rule is
why a client that dies needs no cleanup path in the daemon at all -- its
ring goes quiet instead of looping -- and why `usnd_sink.h`'s two rows
share their cursor arithmetic.

**It blocks on TIME, never on its clients.** There is no `poll()` here,
so a server that waited on N clients would need N threads. The hardware
ring's position is the clock instead: the daemon wakes on a timer, mixes
whatever each client has left it, and a client that stopped writing
contributes silence. That is what lets one single-threaded loop serve
every client on a system with no readiness primitive.

**It still holds the card while it runs**, so a program opening
`SYS_SND_OPEN` directly gets `-EBUSY` -- `/tests/tone` and the `sound`
KTESTs both do, deliberately, and both need `service stop soundd` first.
Releasing the device when no client is playing is PipeWire's
`suspend-on-idle` and is on the roadmap; it was not built here because a
reopen that loses the race introduces a failure mode the exclusive hold
does not have.

## The tick is a registry, not an `if`, and the PIT is masked rather than stopped

The tick moved from the 8259-routed PIT to the LAPIC timer behind
`kernel/include/kernel/clockevent.h` -- a device with a `start`/`stop`/`rating`, the
same shape as `clocksource`, `display_driver` and `block_device`.

**Why a registry for two devices**, when this project's usual bar is a
second real caller rather than a plausible one. There are two real
implementations today, so the bar is met -- but the argument that
decided it is stage 3 of `docs/design/smp-design.md`. A per-core timer means
one clockevent instance per core, and the thing an application processor
needs at bringup is exactly "give me the tick device and let me start
it". An `if (lapic_present())` in `idt_init()` would have had to become
this anyway, with the per-core work layered on top; building the seam
now costs one file and a header.

**Why the PIT is masked rather than stopped.** Channel 0 keeps counting
when the LAPIC takes over. Anything calibrating against it still can --
including the LAPIC timer's own calibration, which is what makes
re-taking the tick a single write rather than a reprogram. Linux does
the same thing for the same reason.

**Why calibration is in `kernel_main()` and not in `lapic_init()`.** The
LAPIC timer counts at a bus frequency nothing reports, so it has to be
measured, and the only reference this early is the PIT. `coarse_ticks()`
advances only from the timer interrupt, so calibrating with interrupts
off waits forever -- the deadlock `cpuinfo.h` already describes for the
TSC, which is why `cpu_info_init()` is a separate call too. The
calibration reads RFLAGS and refuses rather than hanging, so getting the
ordering wrong is a boot that keeps the PIT rather than a boot that
stops.

**What was NOT done, deliberately.** TSC-deadline mode, which is what
modern Linux prefers: it needs no calibration, but it is one-shot, so
the tick has to re-arm on every interrupt and the periodic path would
still exist for machines without it. Two mechanisms for one tick is
worth it when tickless idle arrives and not before. And `coarse_ticks()`
kept its name through this change even though the PIT no longer feeds
it -- 163 call sites in 43 files, renamed separately so the interesting
diff stayed readable.

## The timezone left the kernel, and what stayed behind is the SELECTION

**What moved.** The city database, the two DST rules and every
conversion from UTC to a local time are ring 3's, in the C library
(`userland/libs/libc/tz.c`). `kernel/lib/tz.c` went from 663 lines to 58.
The kernel's clock was already UTC; what it did with that was convert
at the syscall boundary, so `SYS_GETTIME` answered in local civil time
and every filesystem timestamp was a local-derived epoch.

**Why.** Three reckonings that looked alike. `ktime` was UTC,
`SYS_GETTIME` was local, `SYS_SETTIME` took UTC and libc's `time()` was
local-derived -- so a client that read the clock, added a second and
passed it back moved the machine by the timezone offset, and
`QUERY_CLOCK` existed only because nothing else could report UTC at
all. One reckoning removes the whole class. And a 92-city table with
two legislatures' daylight-saving rules is policy, which is the same
argument that moved the font rasteriser, the image decoders and the
audio mixer out: the kernel is where mechanism goes.

**What a C library does.** This is glibc's shape, not an invention.
Linux's kernel knows UTC and an offset it is told; the zoneinfo
database is read by libc, and `tzset()` is the call that re-reads it.
SaunaOS was the outlier, and the roadmap had said so for months.

**What stayed, and why it is not a half-move.** One registered setting,
`system.timezone`, whose value is a city name. The kernel does no time
arithmetic with it and never reads an offset or a rule -- but System
Settings still needs a dropdown of 92 cities, and the registry is
kernel-side.

**So a setting's choices can be a FILE** (`setting.h`'s `choice_file`).
The registry reads the lines of a named file, takes the first
comma-separated field as the value and the last as the label, and
knows nothing else about them. `/etc/timezones` is a city database with
offsets and DST rules to the library that reads it, and an opaque list
of names to the kernel. The alternative -- keeping a name table in ring
0 purely to enumerate it -- is the database again, smaller.

It is cached on the filesystem generation, because enumerating is
O(choices) by construction: System Settings asks for all 92 rows to
fill one dropdown, and a whole-file read per row is the shape that made
a nine-entry desktop reload cost 54 of them. The mechanism generalises
to the next setting whose options are data rather than an enum -- the
cursor themes wanted exactly this, and got it when they became a
declaration with a `ChoiceDir=` instead (see "A setting the kernel does
not apply is DECLARED BY A FILE" above).

**And the registry became the gate for an enum's value.** An enum with
a choice list now refuses a value that is not one of them, in
`setting_set()`, for the same reason the integer range is checked
there: `config set` and a hand-edited `/etc` file reach it without
passing through any control. It used to be each setting's own `apply`
that refused an unknown value, which worked only for the ones that
remembered to.

**The two costs, stated.** A FAT32 timestamp is now written in UTC,
where the format specifies local time -- that is Linux's `tz=UTC` vfat
option made the only behaviour, because a filesystem write cannot ask a
ring-3 library for an offset. And a disk written before this change has
local-derived timestamps mixed with UTC ones; nothing converts them,
and on a hobby OS with a seeded image that is a `make clean-disk` away.

## A delay uses the clocksource, because a tick needs an interrupt

Five drivers had each hand-rolled the same busy-wait -- read
`coarse_ticks()`, spin until it has advanced far enough. Two of them
(`usb_hub.c` and `rtl_usb.c`) were byte-identical copies of the same
function, and `xhci.c` had a sixth version that was the only one doing
it properly.

**A tick counter only advances on a timer interrupt.** Anywhere that
interrupt cannot land, every one of those loops is infinite. That is
not hypothetical: it hung the machine when an xHCI recovery path called
`xhci_power_ports()` -- whose spin was the naive kind -- from a syscall
(docs/roadmap/bugs.md). The failure has no symptom other than the machine
stopping, which is the worst shape a wait can have.

`clocksource_delay_ms()` is the one implementation now, and it is
`xhci_delay_ms()`'s policy promoted to where the time actually lives:
spin on `clocksource_now_ns()` when the current source can be read with
interrupts off, and fall back to ticks only when it cannot -- which is
the one case where the caller had nothing better anyway. Callers get
REAL milliseconds on a TSC instead of everything quantised up to the
next 10 ms tick, which the speaker's tone lengths were paying for.

**What deliberately did NOT move**, because each is a tick spin for a
reason rather than by accident:

- `cpuid.c` and `lapic.c` calibrate the TSC and the LAPIC timer
  AGAINST the PIT. Using the clocksource there would be circular.
- `krandom.c` counts how many spins fit in a tick; the quantisation is
  the measurement.
- `ata.c` spins on `hlt`, which is a wait-for-INTERRUPT idiom and not a
  delay at all -- moving it would break the DMA wait it exists for.
- The timeout POLLS (`ac97.c`, `diag.c`) are a different shape: a
  deadline around a condition, not a fixed delay. They want a deadline
  helper, which is a separate change.

## A pointer button is an edge, not a level

Every stage between a mouse and a client kept the button mask as a
LEVEL and sampled it, and three of them could sample after the click
had finished. `hid_service_one()` drains every queued USB report in one
pass and keeps the last mask; `win_input_poll()` pushed an event only
when the mask differed from the one it last saw, and it runs from
`scheduler_idle()`; `wm_rawin_pump()` assigned the newest mask over
whatever was there, while the comment at the top of that file promised
the opposite. A press and its release landing between two looks cancel,
and the click never happened.

It was reported as "the File Manager's Back thumb button works maybe
one time in twenty, and holding it makes it work" -- which is the shape
of a lost EDGE rather than a lost button: holding one widens the window
until some look catches it.

Linux does not have this class of bug because evdev has no level to
sample: a HID driver emits `EV_KEY`/`BTN_SIDE` 1 and 0 into a per-device
buffer and the consumer drains it. NT's mouse class driver queues
`MOUSE_INPUT_DATA` with per-button transition FLAGS rather than a state.
This kernel's own keyboard already worked that way
(`keyboard_try_get_transition()`, added when key releases arrived); the
mouse was the outlier, so the fix is the shape already here, not a new
idea: `mouse_try_get_button_transition()` queues every change,
`win_input_poll()` drains it before sampling the position, and
`wm_rawin_pump()` hands the frame one edge per frame.

The position stays a sampled level on purpose, and that asymmetry is
the point -- Windows holds one `WM_MOUSEMOVE` per queue and X compresses
`MotionNotify` for the same reason. Ten queued moves are one position
and replaying them makes the pointer crawl; ten queued button changes
are ten things the user did.

**The loss is not reproducible under QEMU, which is why it shipped.**
The PS/2 path interrupts per packet and the idle loop that polls wakes
on those interrupts, so it always gets a look between a press packet
and a release packet; a USB guest is paced by the endpoint's polling
interval, with the same result. Both were MEASURED with the fix
reverted, and both passed every check. The deterministic control is the
KTEST ("a press and its release both survive one polling pass"), which
feeds the two reports through `input_report_buttons()` with preemption
off; the hardware is where the end-to-end claim was confirmed.

## The HID report descriptor is parsed now, and the boot protocol is the fallback

`input_usbhid.c` asked every device for the BOOT protocol: the fixed
format a BIOS can drive without understanding anything, 8 bytes for a
keyboard and 3 or 4 for a mouse. Its own header called the report
descriptor "scope this driver deliberately does not have", and for
"keyboard and mouse work" that was true for months.

It stops being true at the first device with something the boot format
has no room for. **A boot mouse report carries THREE buttons**, so on a
five-button mouse the fourth and fifth are not mis-decoded, they are
never transmitted: measured on a Logitech G305 receiver, `back` arrives
as a courtesy bit in the spare bit 3 and `forward` does not exist on
the wire at all. No amount of work downstream can recover a button the
device was never asked to send.

Linux has never had this problem because `usbhid` uses the REPORT
protocol and parses the descriptor; boot protocol is its fallback, for
quirky hardware. Windows does the same through HIDCLASS. So the shape
here is the ordinary one, arrived at late.

`kernel/lib/hid_parse.c` walks the item stream and derives ONE layout
per device -- where the buttons are, how many, how wide the axes are,
where the wheel and horizontal scroll sit. The driver asks for report
protocol **only when a layout was derived**, and otherwise sets boot
protocol exactly as before. That ordering is the whole safety argument:
a device switched to its own format before anyone knows what that
format is reports bytes nobody can decode, and a mouse whose axes are
read from the wrong bits is a pointer flying across the screen -- worse
than the missing button this was written to fix.

**What it deliberately is not**: a general HID parser. No Feature or
Output reports, no Push/Pop, no delimiters, no usages it has no use
for. Unrecognised fields still ADVANCE the bit offset, which is the one
thing it must get right -- a field skipped without advancing moves
everything after it.

What the G305 gains, beyond the missing button: sixteen buttons instead
of three (five of which this kernel has names for), SIGNED 16-BIT axes
instead of 8-bit -- so a fast flick stops clipping at +/-127 -- and the
horizontal scroll the boot format cannot express.

**AND THE BUTTON THAT STARTED THIS STILL DOES NOT WORK, FOR A REASON
OUTSIDE THIS KERNEL.** The G305's forward button is a **G-Shift** in
its onboard profile -- a modifier the mouse applies to its OWN buttons
and never reports. Measured after the parser landed, with every report
on that endpoint logged before the report-ID filter: 341 reports while
it was pressed repeatedly, and the button byte was only ever `00` or
`08` (back). No mouse report, no Consumer report on ID 3, no vendor
report on ID 8. A host cannot decode a button the device does not
send, in any protocol. Remapping it to "Forward" in the mouse's own
onboard memory is the fix, and then it arrives as button 5 -- this
kernel names the low five bits (kernel/input.h), so remapping it to
button 6 or higher would not help either.

**Verified against descriptors captured off real devices**, not
invented ones: `tools/hostchecks/hid_parse_hostcheck.py` runs the same parser on
the host over the G305's two interfaces and QEMU's pair, and KTESTs
cover the same bytes in the gate. A descriptor written by whoever wrote
the parser proves only that the two agree.

## The tick is a deadline among several, and a faster tick was not the answer

The question was "raise the 100 Hz tick, or get rid of it". What 100 Hz
actually limited was every timed wait: a sleep, a timed futex wait and a
client's `WIN_EV_TIMER` all expired only when a tick happened to check
them, so a 16 ms frame timer landed on 20 ms and a 1 ms sleep on ~10.

**What real systems do.** Linux keeps a periodic tick at `CONFIG_HZ`
(100-1000) for accounting, and since 2.6.21 puts precise timers on
one-shot clock events (hrtimers), stopping the tick on an idle CPU
(`NO_HZ_IDLE`, the default). Windows keeps a coarse 15.6 ms clock
interrupt, lets a process ask for 1 ms (`timeBeginPeriod`), gives
precise wakeups without raising it (high-resolution waitable timers),
and skips ticks while idle. Both keep a coarse periodic tick and put
precision on one-shot deadlines. Raising the rate alone is the answer
Linux gave up: 2.6.0 shipped 1000 Hz and 2.6.13 went to 250 for the
cost, before NO_HZ existed.

**So SaunaOS follows that shape** (`kernel/include/kernel/clockevent.h`):

- **One-shot.** With a LAPIC timer and a clocksource that runs without
  the tick, the timer is armed for the earliest of a blocked process's
  deadline, the running slice's end and the next periodic tick. Every
  context switch re-arms it. Without either (`nomsi`, the PIT as the
  clock), the tick stays periodic and everything still works at its
  granularity -- `highres=off` reaches that path on any machine.
- **Tickless idle.** In `scheduler_idle_halt()`, with nothing runnable,
  the tick drops out of that minimum. Idle work due at a time asks for
  its own wake; ONLY that helper stops the tick, so a wait loop nobody
  converted keeps it and stays correct. `nohz=off` is the A/B.
- **The slice is a deadline too** (`kernel.timeslice_ms`, 4 ms), not a
  tick count, so the tick rate stops deciding how long a process runs.
  At the old 100 Hz on the periodic path it is exactly the old
  rotate-every-tick.
- **The ACPI PM timer is a clocksource.** Plain QEMU TCG cannot expose
  an invariant TSC, so without it the default test guest -- every tool
  in `gui_regress.py` -- could never have run one-shot. It needs no
  calibration, and its 24 bits wrap in 4.7 s, which bounds how long a
  stopped tick may sleep (`clocksource_max_idle_ns()`).

**A DEADLINE WAKE PREEMPTS AN EQUAL -- an amendment to "A wake preempts
only from a better level".** The first measurement of the one-shot timer
found a 1 ms sleep ending 7 ms late under two busy processes: kept to
the microsecond, then left waiting for the busy one's slice. An expired
deadline now preempts a process at the same level once it has run 1 ms
(CFS's wakeup granularity). That entry's reason for "strictly better
only" still holds for INTERRUPT wakes, which keep the rule: a deadline
is one wake the process armed for itself, never "every interrupt".

**`coarse_ticks()` stays at 100 a second, and so does `SYS_TICKS`.** The
tick rate is a build option (`option hz`), and Linux's `USER_HZ` is why
ring 3 must not see it: `times()` still counts at 100 whatever the
kernel runs at. Inside the kernel the same split saved rewriting ~70
coarse timeouts in `coarse_ticks()` units. Everything precise already read
`clocksource_now_ns()`. And `coarse_ticks()` is now DERIVED from a
free-running clocksource, so a wait on it ends inside a syscall -- the
trap "A SYSCALL HANDLER RUNS WITH INTERRUPTS OFF" describes survives
only on the PIT clock.

**Choosing the rate.** With deadlines one-shot and the slice its own
deadline, HZ decides only how often a BUSY CPU is interrupted, and how
precisely the periodic fallback checks anything. `tools/bench/timer_bench.py`,
2026-09-24, TCG, medians of two runs (KVM agreed on every conclusion):

| build | idle irq/s | 1 ms sleep late by | ...under 2 busy | work, 1 busy process |
|---|---|---|---|---|
| before (100 Hz periodic) | 100 | 9000 us | 29000 us | 17140 |
| 100 Hz one-shot | 26 | 62 us | 56 us | 33390 |
| 250 Hz one-shot | 34 | 64 us | 55 us | 33207 |
| 1000 Hz one-shot | 74 | 49 us | 46 us | 33082 |
| 1000 Hz periodic | 999 | 1000 us | 1000 us | 28236 |

Between 100 and 1000 Hz one-shot nothing moved beyond noise, so the
default is **1000** -- it costs nothing here and makes the periodic
fallback ten times finer. Two findings came with it:

- **A lone busy process used to get about HALF the CPU.** The kernel
  context is a round-robin participant, and the idle one spent its turn
  halted until the next tick. An idle kernel with a process ready now
  hands over at once (`clockevent_idle_halt()`). The periodic path still
  cannot -- nothing interrupts the halt early -- which is in
  `docs/roadmap/bugs.md`.
- **Under KVM without `+invtsc` idle host CPU rose (2.5% to ~4.5%)**,
  and the periodic 100 Hz build shows the same, so it is the CLOCK: the
  PM timer is an I/O port, and every read of it is a VM exit where the
  PIT source was a memory counter. Real hardware reads the TSC. A
  paravirtual clock (kvmclock) is the fix, on the roadmap.

## A lower mode is REAL when the monitor lists it, and scaled from native otherwise

Stage 4 of the Kaby Lake work gave the driver two ways to show a size
below the monitor's native one: re-light the pipe at that size's own
timing (the monitor scales), or keep the native timing and scale in
the GPU's pipe scaler (stage 3).

**What real systems do.** Windows lists a monitor's EDID modes and
sets them for real, offering "GPU scaling" as a separate control;
Linux's i915 sets an EDID mode for real and uses the panel fitter only
when a mode is not supported (eDP panels, which have one timing).
Wayland compositors (KWin, Mutter) list the connector's modes from
the EDID and set them as-is.

**SaunaOS does the same, and fills the gaps with scaling.** A size the
EDID lists (established, standard or CEA) with a known DMT timing at
or below the native pixel clock is set for real; every other ladder
size is scaled from the native timing, so the resolution list is the
same on a monitor that lists little. The cap at the native clock is
not cosmetic: the re-modeset keeps the firmware's DDI translations,
watermarks, DDB and CDCLK, each of which a FASTER mode could outrun.
An eDP panel (gen8) has one timing, so all its smaller sizes are
scaled -- the same answer i915 gives.

## The kernel switches virtual terminals, ahead of the compositor

Picked 2026-11-11, built 2026-11-13 (`docs/design/tty-design.md`, "The virtual
terminals"). On Linux under Wayland the COMPOSITOR recognises
Ctrl+Alt+Fn -- it holds the keyboard through logind -- and asks for the
switch (`VT_ACTIVATE`); logind then revokes its DRM master and input
devices and tells it with PauseDevice. So a desktop that has stopped
answering cannot be left at all, which is the moment a text console is
most wanted. X11 had the same shape. Windows' Ctrl+Alt+Del is the other
model: a secure attention sequence the kernel catches before any
program sees it.

SaunaOS takes Windows' shape for the KEY and Linux's for everything
after it. `keyboard.c` catches Ctrl+Alt+F1..F4 ahead of both of the
compositor's key streams (both edges swallowed), and the `vt` kernel
thread does what logind does, without asking: the compositor's scanout
mappings go to a scratch page, its presents become no-ops, its pointer
and key presses stop, its cursor plane goes off -- and it is TOLD
(`WIN_EV_VT`), not asked, so a hung one changes nothing. Coming back
flips the display to its last frame and asks for a full one.

**Why not `WIN_EV_SCREEN` for the return**, the event a mode change
already sends: it means the size changed, and toywm answers it by
re-laying every window out and closing the menus. Nothing about the
screen changed; only who is looking at it.

**Why releases still reach a hidden desktop**: the Ctrl and Alt of the
Ctrl+Alt+F2 that hid it went down while it had the keyboard. Refusing
their releases left them held when it came back; refusing PRESSES only
is what the key streams' own "a release of nothing is dropped" rule
makes safe.
