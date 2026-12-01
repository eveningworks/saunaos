# Decisions: GUI: testing the desktop

How GUI tests ask, wait and compare, and what they must not assume.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## A stale test fixture stops crossing the boundary it tests, silently

`guard_test` proves `SYS_SBRK` stops at the stack guard. It asked for
2 MiB, with a comment justifying the number: "the gap between the heap
base and the guard is about 1 MiB, so this is comfortably past it" --
and warning that an earlier 1 GiB version had passed against a kernel
with the bound REMOVED, because physical memory ran out before the stack
did.

Widening the heap to ~14 MiB made the 2 MiB request succeed. The branch
under test was no longer reached, and the failure surfaced as a
different check going red for a reason that pointed nowhere near the
cause. A number chosen against an address map is stale the moment that
map moves.

It walks to the boundary now: grow in 1 MiB steps until one is refused,
writing through every chunk handed back, capped at 64 steps. That
measures the property -- sbrk stops before the stack -- at any heap
size, and needs no edit the next time the map changes. Both halves of
the old comment's reasoning survive as parameters rather than as a
constant: the STEP is small enough that a refusal means the bound
refused it rather than the allocator giving up, and the CAP bounds a
kernel with no bound at all, which would otherwise loop until it had
mapped the address space. Verified by running it against exactly that
kernel: it dies with `RIP=0x0`, the return address having been
overwritten by the heap.

Generalising the repo's existing fixture rule: it is not enough to ask
whether a test's input crosses the branch today. Ask what the input is
sized AGAINST, and whether that thing can move independently of the
test.

## A GUI test spawns its client directly, instead of typing at a Terminal

Eight of the thirteen GUI test tools used to open the kernel-space
Terminal and type `run <name>` at it to get a ring-3 client on screen.
Stage 0 deleted that Terminal, and the failure was not subtle: `gui open
Terminal` now spawns the RING-3 terminal, whose window does not exist
when the injected keys arrive, so ten tools failed at their first check
at once.

They use `gui spawn` now, via `DebugConsole.spawn(path, title)`, which
waits for the window and gives the client a moment to present its first
frame. That was already the documented advice -- `wm_debug.c` added `gui
spawn` precisely so a test would stop dragging a Terminal's allowlist,
its single pending-process slot and its shell into a test about
something else -- and stage 0 is simply what forced it.

Two traps the conversion exposed, both of which read as widget bugs:

- **A window in the WM's list is not a window with pixels.** The
  Terminal-typing path had enough incidental latency to hide this;
  spawning directly does not. A capture taken too early reads DESKTOP
  through the window's rect, which scored as ~230k "ink" and made every
  later comparison meaningless. Wait for the app's own layout line where
  it has one.
- **A klog line can land in the MIDDLE of a `--json` reply.** The
  console has no per-writer buffering, so a process exiting while `gui
  windows --json` is printing splices its message through the object.
  `DebugConsole.json()` re-asks rather than trying to unpick the
  fragment: the splice is a collision, not a property of the answer, and
  a repair heuristic would silently accept genuinely malformed output.

## Damage verification: the invariant nothing enforced

The WM repaints only the declared damage region, which is correct only
if everything that changes is declared -- from eight sites across three
files, by hand. A miss is stale pixels with no crash and no failing
assertion, and every rendering bug here has been that shape.

`gui damage verify on` renders each frame twice, damage-limited then
unrestricted, and reports any differing pixel. It found four real bugs
in its first minute: a window losing focus repainting its title bar
undeclared, the taskbar clock relying on a full-repaint fallback that
other damage cancels, the alpha-blended cursor compositing over its own
previous frame, and the first frame of a session being narrowed by an
event that arrived before it.

The general lesson, which is why this is written down rather than just
built: when a subsystem's correctness rests on a convention every caller
must remember, the fix is not more care -- it's making the convention
checkable. See the git history.

## A damage-verify failure renders the frame a THIRD time before believing itself

The two-render comparison above can only tell you the renders DISAGREED,
and there are exactly two ways that happens: a genuinely missed damage
declaration, or a `render_scene()` that isn't a pure function of the
frame's state -- in which case the comparison measured nothing. The
second isn't hypothetical, because the two passes don't do the same
work: the unrestricted one calls every window's `on_draw()`, while the
damage-limited one skips windows outside the damage box entirely.

So a report re-renders the same unrestricted frame once more, in the
same frame and under the same load, and states which case it is
("scene stable (real missed damage)" / "SCENE UNSTABLE -- verdict
void") alongside the diff's bounding box. This was built to settle a
recorded known issue whose two hypotheses needed opposite fixes and
which then failed to reproduce at all -- the probe stayed because the
next such report should not have to re-open the same question. See
the commit that added it, and note the harness half of it:
`damage_hunt.py` was scoring a crashed sweep as a PASS.

## GUI testing asks the kernel, rather than measuring a screenshot

The serial debug console gained a `gui` command family
(`userland/apps/system/toywm/wm_debug.c`) that reports window rects, Start-menu geometry,
hit-test results and the WM's own state, and can open windows and inject
clicks/drags/keys. It works while the desktop is up because
`debug_console_poll()` is already called from `wm_run()`'s idle loop.

The reason it exists: every GUI test before it derived its coordinates
from a screenshot by hand and then hardcoded them. `tools/lib/gui_flow.py`
still carries `MENU_TOP_Y = 475` and `ITEM_H = 27` with a comment
recording that they had drifted once and been re-measured off a live
screenshot. The kernel computes those numbers; asking it removes the
whole category. (They were right, as it happens -- `gui menu` reports
475 and 27 -- but now that's checkable instead of assumed.)

Three properties worth knowing before using or extending it.

**Injected input enters below the PS/2 driver.** It goes into
`wm_run()`'s loop as a synthetic (x, y, buttons) triple, so it exercises
WM and app logic and proves nothing about the mouse driver or keyboard
layout. QMP remains the tool for "does input arrive at all", and for
anything whose answer is genuinely a picture.

**It has to be asynchronous.** The commands are dispatched from inside
`wm_run()` (that's where `debug_console_poll()` runs), so a `gui click`
that waited for its own events to drain would be blocking the very loop
that drains them. Enqueue-and-return is the only safe shape -- the same
trap that made a lazy CPU-clock calibration hang inside a syscall.

**A click is four events, not one.** Move, press, a held tick, release,
consumed one per frame. Every control in this GUI arms on press and
commits on release (`docs/gui-guidelines.md`), which only behaves
normally if press and release land on different frames.

It lives in `userland/apps/system/toywm/` because it reads the window table;
`kernel/core/debug_console.c` only recognises the word `gui` and routes
it, the same direction that file already reaches `apps/` for `sh`.

## GUI tests wait on the WM's queue depth, not on a sleep derived from frame rate

`tools/lib/gui_debug.py`'s `settle()` used to sleep a fixed 250ms after
injecting synthetic input, reasoning that events drain one per WM frame
at 100Hz, so a click's four need ~40ms and a drag's eleven ~110ms.

The premise is false: the WM loop is not a metronome. A drag measured
at ~800ms with `gui damage verify on`, which renders every frame twice
and diffs the whole screen -- roughly 70ms per event, seven times the
assumed rate -- and it moves again with the font size, the window count
or the display driver. The fixed sleep therefore raced. Windows moved
between a test's `gui windows` and the command using those coordinates,
so a drag grabbed the wrong thing, and `tools/tests/manual/damage_sweep.py`'s
ancestor reported a *different* bug on each run of the same script.

`gui state` reports `pending` (undelivered injected events,
`wm_debug_input_pending()`) and `settle()` polls it to zero. Anything
derived from frame rate is a guess; the queue depth is a fact. The
commands themselves stay asynchronous and non-blocking -- they are
dispatched from inside the very loop that drains them, so waiting has
to happen on the host side (see `userland/apps/system/toywm/wm_debug.h`).

## The damage verifier cannot judge client content, and says so

`gui damage verify on` renders each frame twice -- once clipped to the
declared damage, once unrestricted -- and reports a difference as a
missed damage declaration. It renders a third time to check the scene is
stable, which separates a real miss from a `render_scene()` that is not a
pure function of the frame.

That probe has a hole, and it is structural rather than an oversight: a
client window's content is **another process's memory**. TWP has no
`wl_buffer.release`-style handshake, so `WIN_REQ_PRESENT` is a
notification and not a promise to hold still, and a client may rewrite
its buffer between any two of those renders. The third render does not
catch it, because both renders it compares are unrestricted. The result
was 22 confident "real missed damage" reports on a desktop with no damage
bug in it -- every one of them on Terminal or Notepad, which blink a text
caret, and none on Calculator, which does not.

So `ugfx_verify_diff_masked()` excludes client CONTENT rectangles from
the comparison. What stays fully verified is everything the compositor
draws itself -- chrome, the desktop, the taskbar, menus, the cursor --
which is also where a missed damage declaration can actually originate,
since the WM is what declares damage.

**Masking is PER PIXEL, and that is the whole design.** The first attempt
voided any report whose diff landed in client content, and the positive
control caught it immediately: a deliberately removed taskbar damage
declaration produced one diff spanning a client window AND the taskbar
strip underneath it, so voiding the report threw away the half that was
genuinely verifiable and the control passed against a broken kernel. With
per-pixel masking the same control reddens three checks, every one at
y=700 -- the taskbar strip, exactly where it was broken.

Verifying client content properly needs a buffer-release protocol, which
is a real feature and not a fix for this. Until then the honest thing is
a narrower guarantee that holds, rather than a broad one that does not.

**And the narrowing immediately earned itself.** With the noise gone, a
random-walk sweep found a real missed declaration on the first run:
`on_window_title()` damaged the title bar and nothing else, while the
TASKBAR BUTTON carries the same title -- so every ring-3 window's button
showed the placeholder `Client` until something unrelated repainted the
strip. That is the common path rather than an edge, since a client sets
its real title immediately after opening, and it had been sitting under
22 confident false reports.

## A glyph probe reads BOTH the kernel's atlas and a client's mapping, and compares them

A glyph that rasterised to nothing is pixel-identical on screen to a
space, to a character the font does not carry, and to a font that failed
to load. Nothing in this system could tell those four apart, and the
ambiguity cost a hunt that was never resolved: a client read a
session-font cell as entirely blank while the kernel had logged 101 of
101 glyphs built, and the VM was gone before anyone could ask which had
happened (`docs/roadmap/bugs.md`).

**Why it inspects the RUNNING font rather than the file.** FreeType's
`ftdump`/`ftview`, `otfinfo` and `fc-match` all inspect a font file or a
fontconfig setup. That is the right tool when the rasteriser is a
library you can rerun offline — but here the rasteriser is in ring 0,
the atlas is built once at a chosen size and weight, and the interesting
bug is about what got *into* it. A file inspector would agree with the
screen only by coincidence. X11's `xfd` is the closer ancestor: it
showed a live server-side font's glyph grid. Most systems do not ship
one because most systems do not have a font living somewhere you cannot
re-derive.

**Why it reads two views.** A GUI client draws from its own read-only
mapping of the atlas (`WIN_REQ_FONT`); ring 0 draws from the atlas
itself. Those are different pieces of memory and the reported bug is
exactly the case where they disagree — so either view alone can be
perfectly healthy while the machine is not. The comparison is an FNV-1a
hash over the coverage bytes rather than two pictures side by side,
because "are these two bitmaps identical" is not a question a person
should be asked to answer by eye, and because shipping a bitmap through
a query record is not possible anyway (below).

**Why the two pictures have different bit depths**, which looks like an
inconsistency and is a split of two questions. The client view prints
8-bit coverage as a grayscale ramp: how dark the ink is belongs to
whoever draws it, and a glyph whose anti-aliasing collapsed is present,
non-blank and unreadable — a threshold would hide precisely that. The
kernel view prints a 1-bit ink map: *where* the ink is belongs to ring
0, which is where a glyph either got rasterised or did not. The
practical constraint agrees with the conceptual one — `QUERY_RECORD_MAX`
is 256 bytes and no cell's coverage bytes fit in that at any size worth
looking at, while `api/query.h`'s own advice for a class that needs more
is to be a list of smaller records, and a list of rows would need a
second selector `struct query_msg` has nowhere to put.

**`peak` rather than a has-ink flag.** A boolean answers "is this glyph
empty", and the failure that is genuinely hard to see is the one where
it is not empty and still cannot be read. The darkest byte in the cell
costs nothing to compute and distinguishes them; the ink bounding box is
reported beside it but is explicitly NOT the blankness test, because an
empty box and a single lit pixel at the cell origin are the same four
numbers.

**A codepoint is accepted as well as a character**, and that is load
bearing rather than convenient: a space cannot be passed as an argument
through any shell here, and a space is exactly what you compare a
suspected-blank glyph against. The six Latin-1 extras cannot be typed on
the layouts this machine ships either. A single character always wins,
so `font glyph 0` is the digit.

## The `gui` diagnostics reach ring 3 by POLLING, because a syscall may not wait in place

`/bin/guictl` exists so a machine with no serial console attached -- the
bare-metal laptop -- can be asked what its desktop is doing. The
channel it uses was already there: `SYS_WIN_DEBUG` is ring-3 reachable
(it was added so a ring-3 compositor could ANSWER these), and
`win_server_debug()` gates only `WIN_REQ_DEBUG_TAKE` and
`WIN_REQ_DEBUG_REPLY` by pid. Asking was never gated, because there was
only ever one asker.

**What did NOT work is the obvious thing: letting a process take the
path the console takes.** `debug_via_compositor()` posts the command and
then waits with `sti; hlt` until the compositor answers. From the serial
debug console that is correct and remains so -- the console is not a
scheduled process, so there is no trapframe to corrupt and nothing to
switch away from. From a syscall it is a **#GP inside `isr_common`**,
which is what the first run of `guictl state` produced;
`api/scheduler.h` had already written the rule down ("a blocking syscall
MUST go through this rather than waiting in place with interrupts on --
that was tried, and hangs after one event because `g_next_kernel_rsp`
isn't reentrant").

Three ways out, and why this one:

- **Block on a wait channel.** Correct, and what `SYS_SLEEP` and the
  socket receive already do. It needs the syscall handler to own the
  wait -- `scheduler_block_current_until()` takes the handler's own
  trapframe -- so `debug_via_compositor()` would have to be split and
  `sys_win_debug()` restructured around a retry. That is the right
  shape for something on a hot path. This is a diagnostic issued by
  hand.
- **Poll from ring 3.** The kernel posts and returns
  `WIN_DEBUG_F_PENDING`; the program sleeps 2 ms and asks again. No
  kernel wait at all, so nothing can be got wrong about reentrancy, and
  the cost is a syscall every 2 ms for the few milliseconds a `gui
  state` takes. Chosen.
- **Refuse ring-3 callers.** Which is where things already were.

**The one-slot channel is refused rather than shared.** `g_dbg_reply`
and its chunk cursor are single, and the comment above them said so:
"one slot: `gui` commands are issued one at a time by a console that
blocks on each, so a queue would be state with no second user." There
is a second user now, so a command arriving mid-drain gets `-EBUSY` --
the same reject-rather-than-guess call `fs_read()` makes for a nested
whole-file read. The claim is per-pid and expires after three seconds,
because a client killed mid-drain would otherwise hold the channel until
reboot, and a diagnostic nobody can run is worse than one that can be
raced.

**And the bug this surfaced, which predates all of it.**
`win_server_debug()` clears `msg->flags` at entry -- right for every
request but `WIN_REQ_DEBUG_REPLY`, where `flags` is an INPUT: the
compositor saying what its answer is. The clear ran first, so the reply
handler read zero. `WIN_DEBUG_F_UNKNOWN` was discarded, which is why
`gui nosuchthing` printed nothing on the serial console from the day the
desktop became a ring-3 process -- an unrecognised command was
indistinguishable from one that ran and had nothing to say, which is the
exact distinction that flag exists to make. `WIN_DEBUG_F_MORE` went with
it, so `g_dbg_reply_ready` was set on the first chunk of a multi-chunk
reply; that has never produced a wrong answer only because the
compositor sends its chunks back to back without yielding, which is a
race not yet lost rather than a race that is not there.

## The winshare KTESTs skip while a compositor holds the role, and the harness frees it

These tests need the compositor role, and the role is ONE GLOBAL that
the ring-3 desktop really holds on a `graphical` boot -- which is the
default target, so it is held during every ordinary `make test`. Taking
it is not a read: `win_server_set_compositor()` revokes the outgoing
compositor's framebuffer grant, drops every mapping it holds and
disarms the hardware cursor, and giving it up asks that compositor's
clients to close. The suite was killing the desktop it was running
under, and the failure surfaced as a DIFFERENT assertion each run --
whichever test the dying desktop happened to be racing.

**Restoring the role afterwards does not work**, which is the first
thing anyone proposes. The damage is done on the way IN: by the time a
test holds the role, the grant is already revoked and the mappings are
already gone. There is nothing left to put back.

**A safe pid does not exist either.** Every number below `SCHED_PID_MAX`
is one a real process can hold -- and pid 3, which the fixture used to hardcode, is exactly what
`toywm` gets on an ordinary boot. So the fixture was also creating and
destroying windows on the live desktop's own list. The pids are chosen
at run time from what the scheduler says is free.

**What was NOT done, and why.** The structural fix is to give
`win_server.c`'s globals a second instance so the tests never touch the
live role at all. That is the right shape and it restructures a
subsystem the desktop depends on, to fix a defect that only affects the
test suite -- a large blast radius for a small problem. Skipping alone
was also rejected: the default target is graphical, so the coverage
would be gone on essentially every run, including the gate.

So it is both halves. The tests refuse to run while anyone holds the
role, which makes a hand-run `make test` safe instead of destructive;
and `tools/tests/gate/ktest_run.py` frees the role first with `service stop
toywm`, so the gate still exercises them. `service stop` rather than
deleting the descriptor because init keeps `admin_stopped` in memory
and the request file is in `/run`, which init empties at startup --
nothing survives to the next boot,
so the next tool inherits no fixture.

**The harness asserts that the precondition actually held.** A suite
that skipped the tests the harness went out of its way to enable is not
a pass, and `ktest_run.py` fails the run when the skip reason appears
in the transcript. That check earned itself immediately: the first
version sent the stop as soon as the debug console was up, which is
BEFORE init has read `/etc/services.d`, so init answered `supervises no
service called toywm` and the desktop started anyway. It won the race
about half the time. The wait is on init's own readiness line now.

## The layout log is written by the widgets, in one vocabulary, not by each app

**Decision.** A widget reports its own test-facing geometry: `bounds`
for its rect and a `describe` op for the sub-rects a driver needs (a
menu's titles and popup rows, a tab strip's slots, the picture inside an
image box), emitted through `ui/uui_describe.h` as
`<prefix>: layout <name>[.<part>] [i [j]] x y w h`. The app names each
widget (`uui_item.name`) and calls `uapp_log_layout()` once; a widget it
owns outside its arrays goes through `uapp_log_widget()`; only what the
app draws by hand is logged by the app.

**Why not the obvious way.** The obvious way had already been built:
`uapp_log_layout()` walked the router and printed `layout <id-number>
x y w h`, and seven apps still carried a logger of their own -- about
sixty lines -- because a numeric id is not what a test greps for, and a
bounds rect cannot say where a popup row is. Each app then spelled the
same menu geometry in its own words (`menutitle` in Minesweeper, `title`
in Image Viewer, `layout item` in Terminal), so a test helper written
for one app read nothing from the next, and a widget that gained a
sub-rect had to be re-logged in every app that used it.

This is the shape every desktop toolkit reached for the same audience:
Qt's `QAccessible` and GTK's AT-SPI expose a widget's geometry and
role BY NAME to a driver outside the process, and the widget answers
for itself. Copied for the shape only -- there is no role taxonomy and
no event stream here, just the rects a tool clicks.

**Two constraints that fixed the details.** The widgets are linked into
the compositor too, which has no `uapp`, so `describe` emits through a
callback in `struct uui_describe` rather than logging directly -- the
same call is what puts every line through uapp's `desktop.layout_log`
gate and per-frame dedupe. And `uui_item.main_size` was documented as
LAST because apps initialise the struct positionally, so `.name` sits
after it; a positional initialiser leaves it NULL, and an unnamed item
is simply absent from the log.

**What the second round found.** Files, Task Manager, Settings and UI
Demo followed the same day, with `describe` ops on the table, tree,
splitter and listbox -- and the walk reported nothing for half their
widgets, because eight ops tables had `set_geometry` and no `bounds`:
a widget a layout could PLACE but not REPORT. `check_widget_ops.py`
refuses that pairing now. The walk also reports a widget once even when
it is reachable through both `.layout` and `.widgets`. What stays the
app's is what no widget owns: a button inside a group, the File
Manager's selection and marks, a board. Disk Mark's tiles stay the app's -- one bounds line has no
slot for a profile index -- and go through the gate now, which is what
exposed its tool writing the gate setting through a second console on
the same socket. Minesweeper keeps hand-routing its menu bar -- its board
clicks live in `on_press`, and the router's press does not tell an app
whether a click dismissed a popup -- so it reports the bar through
`uapp_log_widget()` instead of joining the walk.

## The client exports its widget map; the compositor cannot work it out

`gui probe X Y` could name a window, its title bar, a resize edge and
which overlay was in the way -- and then had nothing at all to say about
the control actually under the pointer, which is the thing a GUI test
wants. So every tool that needed one measured screenshots or scraped the
layout log, and 26 of them hand-parse those `: layout ` lines today.

**This is not an oversight in the compositor, it is the shape of the
system.** A client hands over pixels; its buttons and lists are its own
business, and nothing in the protocol ever told the window manager
otherwise. X11 gets widget geometry free because a widget IS a window
and `XQueryTree` walks them. Wayland cannot and does not: a compositor
there knows nothing about widget structure, which is why GNOME and KDE
expose it over AT-SPI, where the CLIENT exports its own accessibility
tree and something else reads it. Windows UI Automation inverts that --
the automation client calls into the provider and waits.

**The client pushes, because there is nothing to pull with.** Events
flow compositor -> client one way and carry no reply channel; the only
round trip in this protocol is client -> compositor (`uchan_call`).
Even the close "veto" is not transmitted -- the WM infers a refusal from
the ABSENCE of a destroy, disambiguated from a hung client by a
concurrent ping. Adding a WM-initiated question would have meant either
a new `WIN_EV_*`/`WIN_REQ_*` pair correlated by a serial (the
PING/PONG pattern, the only precedent) or a second reply slot in
`uchan_page.h`. Both are real machinery for debug data. The client
already knows its rects, so it sends them: `WIN_REQ_WIDGET_RESET`, then
N × `WIN_REQ_WIDGET`, then `WIN_REQ_WIDGET_COMMIT` carrying N, and the
compositor keeps the set per window.

**Double-buffered, as Wayland applies surface state at
`wl_surface.commit`.** The batch fills a PENDING map that the commit swaps
in whole, and only when it holds exactly N. Before the commit existed the
compositor emptied the map at the reset and appended each rect, so a `gui
widgets` landing mid-batch answered a partial map that claimed to be whole:
w16_gui_test read `menu`, `toolbar` as the launcher's entire map and failed
on a missing Run button (3 runs in 19). A count in the reset, with no new
message, was the smaller alternative; it was passed over because a short
batch would then never publish and need handling of its own, where a
commit that does not match simply keeps the old map. A client built
before the commit sends RESET with `a` 0 and never commits; its rects
still go straight into the map as they come, torn reads and all, since a
map that never shows is worse for a debug facility than one that can tear.

**Sent only when the map CHANGES.** The toolkit walks its named items
every frame -- a few dozen pointer dereferences and no formatting -- and
compares the result against what it last sent, so the messages go out on
a resize or a layout swap and not otherwise. That is what keeps it off
the per-frame cost of an app that redraws constantly.

**And deliberately NOT through the log.** The string-building layout log
(`uapp_log_layout()`, `desktop.layout_log`) stays exactly as it was:
opt-in, and called by the four apps that call it. Routing the map
through the log instead would have made `gui widgets` depend on a
diagnostic setting -- and that setting had been left ON on the
bare-metal laptop by a test tool, which turned one boot's persistent log
into 183 KiB of layout lines, eleven times its neighbours. A debugging
facility that floods the evidence is the wrong trade twice over.

**A dropped message costs an out-of-date map and nothing else** -- never
a torn one. It does not round-trip and nothing decides anything on it; the next layout
change replaces the set. `WIN_WIDGET_MAX` bounds one window's map at 48,
and its two buffers (the published map and the pending one) are allocated
on first report rather than living in every
`struct window`, because most windows never report one -- a
kernel-space app has no toolkit behind it.

## A hover test parks the REAL cursor, and must un-park it afterwards

`menubar_test.py` failed one check intermittently for three sessions --
roughly one full-suite run in three, always
`Recent files is greyed until a save, then opens a real submenu`, and
always passing on re-run. Diagnosed 2026-08-16. Two halves, and the
second is the part that was not previously written down.

**The cause was the documented `gui move` trap, in the last tool that
had not adopted the fix.** An injected move overrides the mouse for ONE
WM iteration; the submenu opened on that iteration and closed again when
the real pointer took over, so reading the layout afterwards was a race.
`dialog_test.py` and `uidemo_test.py` already used
`DebugConsole.warp_cursor()` for exactly this and said so in their
docstrings; `menubar_test.py` was the holdout.

Two steps made it a diagnosis rather than a guess, and they generalise:

- **Get a rate under both conditions.** Five runs of the tool ALONE
  passed; two of four full parallel runs failed. That alone ruled out a
  widget bug and pointed at timing.
- **Design a probe whose outcomes differ under each hypothesis.** The
  first two theories -- the disk write is slow, the recent-list update
  lags -- were both wrong, and a probe settled it: the saved file was on
  disk in 0.00s, and a SECOND identical hover opened the submenu. Item
  enabled, hover lost. That is the direct evidence the whole diagnosis
  rests on, and it came from instrumenting a real failure rather than
  from reasoning about the code.

**The evidence for the fix, stated as numbers.** Before: two of four
full-suite runs failed. After: **eight of eight passed**, plus three of
three with the tool alone. At the observed pre-fix rate those eight
consecutive passes are about a 0.4% coincidence, which is the point at
which this stops being "it seems better".

**What does NOT work, recorded because it would otherwise be
rediscovered.** Shortening the check's post-save wait to 0.05s looked
like an on-demand reproducer (it failed 1 of 2, then 1 of 4) and is not:
with the fix reverted AND that amplifier in place, four more runs
passed. Those early failures were luck, not a trigger. So the amplifier
is worthless as a control, and the mechanism evidence above -- an
instrumented real failure -- is what the diagnosis actually rests on.

**The new lesson is the un-park.** A parked real cursor is the point of
`warp_cursor()` and a hazard everywhere after it: it STAYS there, so a
menu opened later finds the pointer already inside it and can close or
expand on its own. Applying the fix to both submenu hovers turned a
different check red 5/5 -- and its partner, "a click outside dismisses
the menu", stayed GREEN, because the menu really was closed; it had
never opened. That is the vacuous-pass shape this repo keeps meeting: an
absence check satisfied for the wrong reason. So a tool that parks the
cursor moves it back to neutral ground when the measurement is done
(`unpark()`), and the pair reads as one idiom rather than two unrelated
calls.
