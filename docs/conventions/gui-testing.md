# GUI: testing the desktop

How GUI tools reach a machine, stage state and measure, and what a test must not assume.

`docs/gui-guidelines.md` is the separate, binding spec for how anything drawn should LOOK and BEHAVE; this file is how the machinery works and what breaks if you edit it the obvious way.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **THE LAYOUT LOG IS OFF UNLESS A TEST TURNS IT ON, AND DEDUPED WHEN IT
  IS.** Every Toykit app reports its widget geometry so a test can drive
  it by asking rather than by guessing pixels
  (`uapp_log_layout()`/`uapp_log_layout_line()`/`uapp_logf_layout()`),
  and it used to write that report EVERY FRAME, unconditionally, to the
  kernel log. Nine apps, twenty-odd lines a frame. `dmesg` on a machine
  with a window open was mostly one app repeating itself, and `dmesg -w`
  was a FEEDBACK LOOP -- printing a line moved the Terminal's caret,
  which redrew, which logged the new caret, which printed a line. Four
  things:
  - **`desktop.layout_log` gates it**, off by default, the same call
    `kernel.kbdtap` makes: the cost of recording is trivial, and the
    default is about what the machine SHOWS.
  - **READ ONCE, at first use.** A test sets it before launching what it
    means to watch, which `enter_gui()` does for every tool at once --
    re-reading per frame would put a syscall on the draw path to answer
    a question that does not change during a run.
  - **THE DEDUPE IS PER FRAME, NOT PER LINE.** An app emits several
    lines a frame and each differs from the one before it, so line-wise
    comparison would never match; what repeats is the whole BLOCK, which
    is what an idle window produces over and over. The toolkit collects
    the block during the draw and flushes it before `present()`, because
    only the toolkit knows when a frame has ended.
  - **AN ACTION IS NOT A LAYOUT LINE.** Notepad's `emit()` and uidemo's
    `logline()` serve both; only the layout callers were moved behind
    the gate. An action is an event a test waits for exactly once and
    must never be suppressed.

- **A TEST THAT STAGES A CHANGE IN SYSTEM SETTINGS MUST APPLY OR RESET IT
  BEFORE IT NAVIGATES.** Leaving a page with a change asks Apply /
  Discard / Cancel (`settings: ask leave page changes N`), so a sidebar
  click after an unfinished stage opens a question instead of the page,
  and every check after it reads the wrong page.

- **There is a Crash Test app** (`userland/apps/demos/crashtest/crashtest.c`,
  Start menu only -- no desktop icon on purpose). Ring-3 buttons fault
  in the app's own code and prove the desktop survives; Ring-0 buttons
  ask the KERNEL to panic and are **refused unless booted with
  `faultinject`**. The kernel owns the fault list (`api/crashtest.h`),
  so adding a kind there gives the app a button with no edit -- and
  `tools/tests/gui/crashtest_test.py` is safe in `gui_regress` precisely because
  the dangerous half is disarmed by default. To exercise a real panic:
  `make iso KCMDLINE="faultinject"`. **"crash the desktop" sends toywm a
  `SIGSEGV`**, so the test ends on a restarted desktop -- run it LAST in
  anything that keeps state across checks.

- **A GUI TOOL REACHES A MACHINE THROUGH `QMPSession` AND
  `DebugConsole`, AND NOWHERE ELSE** -- which is what lets
  `SAUNAOS_REMOTE_HOST` point the whole suite at the bare-metal machine
  without touching a tool (`tools/lib/remote_gui.py`,
  `gui_regress.py --host`). A tool that opens its own socket, shells out
  to `vm.py`, or hardcodes `.vm.serial` can only ever drive a VM. What
  hardware cannot do is REFUSED BY NAME (`RemoteUnsupported`: the
  monitor, a held button, relative motion) and reported as N/A rather
  than as a failure.

- **ON HARDWARE, ONE TELNET SESSION PER PROCESS, GIVEN BACK AT EXIT.**
  `inetd` serves four children (`userland/services/inetd/inetd.c`), so a leaked
  session is a quarter of the machine's capacity and the next connection
  is refused as `connection closed` -- in whatever command happened to
  be in flight, which reads as the desktop being gone. Same shape as the
  VM rule that two `DebugConsole`s on one serial socket steal each
  other's replies.

- **AND THE KLOG IS NOT ON THAT WIRE.** A VM's debug console shares the
  serial port the kernel logs to, so `logs()`/`events()` see an app's
  layout report for free; over telnet they are fetched from `dmesg` as a
  delta. A tool that reads app output through the console works on both
  because of that, not by accident.

- **A GUI tool that needs the compositor role must ASK WHO HOLDS IT**
  (`gui compositor --json`). The role is SINGLE, so a tool that spawns
  its own stand-in evicts the desktop and then asks questions of a
  client that does not implement them -- which is how three tools failed
  the moment the desktop became a process. Each picks its scenario from
  that answer now.

- **A client that needs raw input without a desktop cannot be driven by
  keystrokes** -- with no WM the physical shell owns the keyboard, so
  injected keys go there. `screenclient auto` runs its whole sequence
  itself for this reason, announcing each step so a reply can be
  attributed to the command that produced it.

- **A TEST ABOUT MOTION COUNTS COMPOSED PICTURES, NEVER TWO SCREENDUMPS A
  SLEEP APART** -- `DebugConsole.pictures(x, y, w, h, span, want)`, which
  arms `gui watch` on the rect and reads back how many different
  pictures the compositor drew there. Host screendumps sample a moving
  picture at the host's pace, and under load two of them landed on the
  same frame (`network_tray`'s icon, 2 runs in 25). Ask for `want` to
  return as soon as motion is seen; a stillness check runs the whole
  span. The rect is the COMPOSED frame, so a software cursor inside it is
  a change: park the pointer elsewhere.

## A TEST MUST NOT DERIVE GEOMETRY THE APP ALREADY KNOWS.

A row's origin, the row under the pointer, whether a button is up: the
app has each of these exactly, and a test that recomputes one is
measuring its own arithmetic. The File Manager reports `layout rowy`
(where row 0 starts, past the column header), `layout hoverv` (the
hovered row as a VIEW position, since `hover` is a source row a test
cannot map back), `layout dim` and `layout cancel` for this reason.

**The failure is quiet, which is why it earns a rule.** "Pane top plus
n rows" is off by the header and lands on the neighbouring row -- a
perfectly plausible thing to have clicked, so the test reports the
feature as broken rather than the aim as missed. That cost four full
runs in one session.

Two things follow. **Confirm the aim, don't just take it** --
`DebugConsole.warp_confirmed()` re-warps until the app agrees what is
under the pointer, and `warp_cursor()` alone is not that (it confirms
the POSITION, a different claim). And **poll with `layout_now()`, not
`wait_layout()`, when nothing needs to change**: the block is emitted
only when it CHANGES, so waiting on a predicate after a no-op warp sees
no frame at all and times out.

## A PERSISTED VIEW STATE IS INHERITED BY EVERY LATER RUN.

Anything an app writes to its `/etc/<app>.conf` -- the File Manager's
pane count, tree visibility and view mode -- is state the next boot
starts in, so a test that never sets it only ever exercises one value.
The whole GUI suite was green while right-click was dead in single-pane
view, because no check had ever turned the second pane off.

**Visit each value of every persisted toggle**, and restore what you
changed: a test that leaves the app in single-pane mode hands the next
section a layout it did not expect. That is also why `make clean-disk`
can "fix" a bug -- it resets the config, not the code.

## A WIDGET'S OWN LOGIC IS TESTED ON THE HOST, AND THE GUI TOOL ABOVE IT KEEPS ONE END-TO-END CHECK

**The rule.** What a widget decides by itself -- a hit test, a layout, focus, an edit, a scroll position, the colour
of its selected state -- and what an APP decides by itself (its rules, its handlers, what a click on its widgets
draws: `// uitest-app:`, its real main headless) is a case in `tools/hostchecks/uitest/` (`tools/lib/uitest/uitest.h`): the widget tree an
app declares, drawn into memory and driven by NAME through the real router, in seconds, in every preflight. A GUI
tool in `tools/tests/gui/` is for what needs the real stack: the compositor, the protocol, real input, several
windows, the app's own logic and files. When a check moves down, the tool KEEPS one end-to-end check of the same
behaviour (`scroll_test.py` keeps the Retro Launcher's grid), because a stand-in can lie.

**The traps** are the host check's to refuse, not the case's to remember: a glibc call whose struct differs from
tolibc's (`ABI_UNSAFE`), a raw `syscall` instruction, a `sys_*` nobody stubbed (a link error). Two that are the
case's: **one frame after a key that glides is the glide's first** -- read pixels after `uitest_settle()`, never
`uitest_frame()` -- and **a widget's zero field may mean "my default"** (`uui_radio_list.row_h`): measure from its
bounds, not its struct. `docs/tools/hostchecks.md` has the rest.

## A NEW SCROLLING VIEW IS TESTED FOR SCROLLING, AND A TOP-BASED POSITION IS NEVER PASSED TO THE PAINTER RAW

**What happened.** In the Retro Launcher, a folder of hundreds of programs gave the program grid something to
scroll, and its scrollbar thumb sat at the foot with the view at the top, moved up as the view moved on, and a
click below the thumb or a drag of it ran backwards. `uui_scrollbar_draw_overlay()` and its hit tests count a
vertical bar's offset **from the bottom** (a terminal's scrollback: 0 is the newest line); `uui_grid`,
`uui_medialist` and `uui_loglist` passed their own from-the-top position raw. Every view with room for all its
rows has no bar, so nothing had ever looked.

**The rule.** A view whose position counts from the top **embeds `uui_sbar`** (it converts once, inside), or
passes `uui_scrollbar_flip(total, visible, position)` on the way in -- to the painter, the hit test and the thumb
rectangle -- and again on the offset a drag returns (it is its own inverse and clamps). **And a new scrolling view
is tested before it is called done**: `tools/hostchecks/uitest/scroll_uitest.c` builds it, on the host, with more rows
than fit and checks, from the thumb's own pixels with the pointer parked off the bar, that it opens at the top, that the wheel down moves the
thumb down and the wheel up moves it back, that a click in the trough below pages down and above pages up, and that
dragging the thumb down moves the view down. Where the view takes Home and End the test uses them; where it takes no
keys (the Launcher's grid takes none: roadmap) the independent fact is that it opens at the top. Add the new view to
that file -- a fixture and one `check_view()` call. `tools/tests/gui/scroll_test.py` keeps the Launcher's grid END
TO END in the guest; add a view there too only when its APP's wiring is the risk (a view the app feeds or places by
hand).

**Why from pixels.** A wheel check on the content passes when the thumb is wrong, and a thumb check on a view that
fits passes because there is none. The mirrored thumb was visible only as a picture.

## A DRAG IS ONE `on_widget` CALL PER MOTION, SO EVERY DRAG AN APP OFFERS IS TIMED, NOT ONLY CHECKED WHERE IT ENDS

**What happened.** On the ASUS, Retro Launcher's sidebar and program list trailed a dragged scrollbar thumb while
the wheel was smooth: `on_widget` relisted the folder and refilled the panel -- which reads the program's settings
files -- for every `UUI_REASON_MOTION` of the drag (372 times in two seconds, and `uapp: N event(s) dropped -- the
loop is behind` in `dmesg`). Help Viewer's keyword list rebuilt its topics the same way. The wheel does not take
that path, and the scrolling checks above read only where the thumb ENDED, so every check passed (fixed 35841f007).

**The rule.** While a button is held, `on_widget` hears EVERY motion -- a scrollbar thumb, a column border, a
slider, a dragged row. Work there that reads files, rebuilds a list, saves or logs runs only on a CHANGE: return
early on `UUI_REASON_MOTION`/`UUI_REASON_WHEEL` where those choose nothing, or compare the selection with the one
last acted on (Player, Software, Configuration Editor do). **And every new or changed app is DRAGGED before it is
called done**: each scrollbar thumb of each view given more rows than fit, each column border, each slider, with
many steps (`dbg.drag(..., steps=24)`), counting what the app DID during it -- its log line per rebuild, `the loop is
behind` -- not only where it ended; and on the ASUS when it is up, where a Core M shows what TCG hides.
`retro_category_test.py`'s thumb-drag check is the model: 24 motions may act at most at the press and the release,
and with the guard removed it counts 26. `drag_sweep_test.py` (`dragsweep`) is the class-wide floor under it: it
drags every scrollbar thumb of every Start-menu app, found and timed by the toolkit itself (`uapp: thumbs` and
`uapp: drag` lines under the layout log), and fails a motion over its budget or a dropped event.

**The trap in reading the thumb.** `scroll_test.thumb()` takes the column's commonest colour as the track, so a
thumb longer than half the track is read as the track and the drag presses in the trough instead: give the view
several times more rows than fit (that check needed 120 folders; 40 failed this way).
