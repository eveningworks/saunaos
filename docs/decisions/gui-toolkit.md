# Decisions: GUI: the toolkit and its widgets

libui: widgets, layout, focus, menus, text editing, uapp, window files and the C++ layer.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## A meter reserves every row it could use, because its content is a value that changes

`uui_meter` (`userland/libs/ui/uui_meter.h`) shows a caption, a big number,
a unit, an optional detail line and an optional bar -- and its
`natural_size()` reserves ALL of them whether or not the caller has set
them.

The first version counted the strings that were non-NULL, which reads
as the obvious economy and is a height that DEPENDS ON THE CONTENT.
Disk Mark lays its four tiles out while every value is still `--` and
the unit and detail are NULL, so each tile got a two-row box; the moment
a result arrived the meter drew four rows out through the bottom of its
own border and over the widget below it. Nothing errored, and the
layout had been correct ten seconds earlier.

That is CLAUDE.md's `natural_size` rule (a widget's size must not depend
on where it currently is) arriving from a direction the rule does not
literally name: not on its POSITION, but on its own current text. The
general form is that a widget whose whole purpose is to display a
CHANGING value must not measure itself from that value. `uui_label`
already solved it with `rows`, which the caller reserves and the content
fills; this is the same answer with the number fixed by the widget,
because unlike a label there is no meter worth having with fewer rows.

## Long work does not belong in a GUI client at all -- it belongs in a child process

Disk Mark's passes take minutes. The compositor pings every client on a
cadence (`WM_PING_INTERVAL_DEFAULT`, `WM_PING_TIMEOUT_DEFAULT` to
answer), so a client that blocks through its whole job earns the busy
pointer and then `(Not Responding)` -- correct behaviour by the WM and
useless behaviour by the app.

**THE FIRST ANSWER WAS WRONG AND IS WORTH KEEPING FOR WHY.** It sliced
the work across `on_tick` and bounded each slice at 120 ms of wall
clock, which sounds exactly right. It shipped, and the window still read
`(Not Responding)` through every pass. The reason is that a slice can
only be bounded between UNITS, and the unit was a 1 MiB transfer -- which
was then 1024 syscalls, because `SYS_WRITE_MAX` was 1 KiB and libsys
loops to complete a bigger buffer. One unit ran for seconds. (The cap
has been raised twice since; the shape of the mistake is the point.) **Bounding
a loop does nothing when one turn of it is unbounded**, and the budget
check never got to run.

The fix is not a smaller unit. It is that the work does not belong in
the event loop: `/bin/diskbench` does the I/O and the GUI polls what it
writes. That is CrystalDiskMark's own shape (a worker while the window
stays live) and the pattern already here -- the File Manager spawns
`/bin/cp` rather than reimplementing copying. Three things fell out of
it that the sliced version could not have:

* The window cannot stall however slow a device is, including one
  retrying a failing sector.
* The measurement stops being distorted by the tick cadence.
* The benchmark is runnable from a shell, where it can be measured with
  no desktop competing at all -- which is a materially different number:
  16 MiB is ~7 s standalone against ~25 s with the desktop up.

**A polled report is a SNAPSHOT, not a log.** The child first APPENDED
its progress and results to a file the GUI re-read. `sys_read` carries
at most 1 KiB per call, so the results -- which come last, after
hundreds of progress lines -- were never in what the poller saw: the
window sat at "Done." with four empty tiles. Writing the whole current
state each time, at most six lines, is always complete in one read.

**And the poll is itself I/O.** At the 30 ms tick an animation wants,
re-reading that file competed with the benchmark and roughly halved the
numbers. 500 ms is what `ui/uapp.h` names for a process list, and it is
what a poller wants.

`uapp_busy_begin()` remains the right tool for work that is slow and
SHORT, where a frozen window for a moment is the honest answer. Anything
long enough that a user would want progress is long enough to need a
child.

## Widgets are added once a second real caller needs them -- except the checkbox

`apps/widgets.h`'s standing rule (stated in its own top comment) is:
add a new widget primitive only once a second independent hand-rolled
implementation of the same idea turns up, not preemptively. Every
widget through build 480 followed that -- `widget_button` consolidated
three existing button implementations (wm.c's title-bar buttons,
Calculator's grid, Notepad's toolbar), `text_scrollback` and the
scrollbar widgets grew out of apps/terminal.c and were then reused
by apps/notepad.c and apps/editor.c. Build 490's `widget_textfield_*`
kept that pattern (Notepad's fixed filename was the identified real
need). Its `widget_checkbox_*`, though, was added explicitly ahead of
any real caller, by direct user request when asked to choose the
scope -- a deliberate, acknowledged exception to the rule above, not a
change to it: the rule still applies to whatever gets added *next*.
the commit for build 490 for the full writeup.

`ui_radio_list`, and later `ui_listbox`/`ui_dropdown`, were added the
same way -- ahead of a second caller, by explicit user request. Worth
being honest that this is now the majority of the recent additions
rather than a one-off exception, so the rule is doing less work than
its wording suggests. What it still buys is the *shape*: each of these
arrived as a real widget with its behaviour inside it rather than as
a helper an app calls, which is the part that actually prevents the
half-implemented second copy (see `docs/gui-guidelines.md`'s
"Behaviour belongs to the component"). `ui_dropdown` is a data point
for that: it needed a scrolling, keyboard-navigable, hover-tracking
list, and composing `ui_listbox` meant writing none of it twice.

## A table PULLS its rows, and stores none of them

`uui_table` (`userland/libs/ui/uui_table.h`) holds no data. It asks the app
for one cell at a time through a `cell(ctx, row, col, out, cap)`
callback, and the app supplies `row_count`.

The obvious alternative -- hand the widget an array of rows -- needs
somewhere to put a copy, and Toykit has no allocator (which is also why
a menu is a const tree). Task Manager re-reads the whole process table
several times a second; copying it into the widget each time would mean
either a fixed maximum baked into the widget or an allocator built to
serve one caller.

Pulling has a second property that matters more than the memory: there
is no cached state to invalidate. Processes appear and exit under a live
view, and the table simply asks again on the next paint. A widget that
owned rows would need the app to remember to push updates into it, and
the failure mode of forgetting is a table showing plausible, stale
numbers -- which is worse than an empty one, because nothing looks
wrong.

What the app still owes: `uui_table_set_rows()` on a refresh, which
clamps the scroll position and the selection. That is a function rather
than an assignment precisely because both need clamping when the row
count shrinks.

## A lone button routes its own clicks; the group is for grids

`uui_button_ops` used to have `draw` and `hit` and nothing else, so a
single declared button was painted, hit-tested, and ignored every click
-- routing lived only in `uui_button_group`. Even one button therefore
needed a group wrapped around it.

That is not how the toolkits this is modelled on behave. A `QPushButton`
and a Win32 `BUTTON` both handle their own click; Qt's `QButtonGroup`
exists for EXCLUSIVITY (radio behaviour), not for delivering the press.
It is also a silent trap of exactly the kind this repo keeps paying for:
the button draws correctly, hit-tests correctly, and does nothing, with
no error anywhere to point at the cause.

So `uui_button_ops` gained `press`/`motion`/`release`, implementing the
same arm-on-press, commit-on-release, don't-commit-if-dragged-off rule
the group implements. The change is ADDITIVE -- the group still routes
its own buttons, so Calculator's keypad is untouched.

What the group is still good for is a GRID of many buttons handled as
one widget, which is genuinely less code than twenty layout items. It is
on `docs/roadmap/roadmap.md`'s list to retire once that is no longer worth a
separate widget.

## A natural size must not depend on where the widget currently sits

`uui_button_group_natural_size()` computed its buttons' far edge FROM
THE ORIGIN -- `x1`/`y1` started at 0 and took the max of `b->x + b->w`.
That is the union's extent only while the group sits at (0,0), which
held for exactly as long as nothing ever moved a group.

The moment one took part in a layout it broke: placed at y=284, the
group reported a natural HEIGHT of 312 -- its offset plus its size. In a
column that inflated the space the layout believed its children needed,
so the growth allowance for the widget above it was eaten by a number
that was really a coordinate. The visible symptom was Task Manager's
table growing 16 px against a 300 px window resize, which reads as a
broken resize path rather than as a broken measurement.

The rule: a natural size is the size a widget WANTS, asked before anyone
has decided where it goes. One that varies with the widget's current
position is a feedback loop between layout and measurement, and it
converges on a wrong answer rather than failing outright.

It reports `max - min` per axis now. Callers whose widgets start at the
origin are unaffected, which is why nothing caught it earlier.

## A widget's ops->hit is a boolean, and a row index is not one

`uui_route.c` tests the slot as `!it->ops->hit(...)`. A widget whose own
`_hit()` returns a ROW INDEX therefore has to convert -- because row 0
is the one row whose index is falsey, so it reports "not hit" and cannot
be clicked, while every other row works.

`uui_listbox` shipped that way. The failure is close to invisible: the
widget draws, scrolls, highlights on hover and selects rows 1..n
perfectly, and only the first row is dead. It survived a 42-check test
tool. It was found by building `uui_table`, which copied the line and
reproduced the bug, and only then failed loudly enough to trace --
Task Manager's first row is the one a test naturally clicks.

`uui_radio_list` had `>= 0` all along; every other widget's `_hit()`
returns `uui_hit()`, which is already a boolean. So the trap only
applies to widgets that report WHICH item was hit, and there are exactly
two of those.

## Sorting: the widget owns the order, the app owns the comparison

`uui_table` sorts on a header click. The split is the decision, and it
is the one Win32, Qt and GTK all make:

- Win32's ListView sends `LVN_COLUMNCLICK` and the app calls
  `ListView_SortItems()` with a comparator; the CONTROL permutes its
  own items.
- Qt's `QSortFilterProxyModel` keeps a row mapping and compares through
  `lessThan()`, which the app overrides.
- GTK's `GtkTreeSortable` takes a sort function per column.

So an app supplies one `uui_table_cmp_fn` and gets the clickable
header, the arrow, click-again-to-reverse, and keyboard motion in the
sorted order without writing any of it. Task Manager's whole cost is a
13-line `compare_rows()`.

**Why the widget cannot just sort what it draws**, which is the obvious
alternative and the one that needs no app code at all: this table's
cells are FORMATTED STRINGS pulled through a callback. Sorting them
puts "10" before "9" and orders "4 KB" against "1 MB" meaninglessly --
three of Task Manager's five columns would be silently wrong. Qt's
default comparison only works because its models hand back typed
values; ours hands back display text. Comparing has to happen on the
app's real data, which only the app can reach.

**Why the widget owns the permutation rather than asking the app to
reorder its own rows.** The table stores no rows at all (see the entry
on pulling rows), so it has nothing to sort -- but it does own
`selected`, `hovered` and `top`, all of which mean different things
before and after a reorder. Keeping the mapping inside is what lets
every public row index on the widget stay an APP row: a selection
survives a re-sort instead of jumping to whatever landed in that slot,
and an app that sorts is otherwise unchanged.

The mapping was a fixed `int order[256]` while Toykit had no
allocator, the tail past it shown unsorted. Since 2026-10-19 it grows
with the rows (`docs/conventions/kernel-interfaces.md`, "Size it to the data"):
a Win16 program's 262 imports was the table that crossed it. Out of
memory, the rows show in the app's own order -- a visible oddity
rather than a dropped row.

**The insertion sort is deliberate**, not a placeholder: it is STABLE,
which is what makes a second sort on another column keep the previous
column's order within ties -- the behaviour every desktop table has --
and n is bounded at 256. There is no `qsort` in this toolkit.

**Two bugs this turned up, both silent.** `tb_ops_hit` routed on
`uui_table_hit()`, which deliberately excludes the header and the
scrollbar column because it answers "which ROW" -- so the router never
delivered a press to either, and a header click reached nothing at all.
And `table_reveal()` compared `selected` (an app row) against `top` (a
view offset), which are only interchangeable while unsorted.

## The ring-3 UI Demo selects on contact where the kernel one committed on release

Milestone 41's stage 0 moved UI Demo to ring 3, and with it the 28
checks that are most of what proves the widget set works. Three of those
checks changed meaning, and the reason is worth stating once so a future
session does not "fix" the app back:

**A listbox row and a dropdown item act on CONTACT** in `userland/libs/ui/`,
where the kernel widgets armed on press and committed on release. That
is not a regression in the port -- it is the ring-3 widgets' existing
contract, already shared by four shipping apps, and it is what Windows
and GTK do with a list. `docs/gui-guidelines.md`'s commit-on-release
rule is about controls whose action is NOT already visible: a button
fires something invisible, so a press dragged away from it must do
nothing, and UI Demo still asserts exactly that for its buttons. A
selection is visible as it happens, and a user who presses the wrong row
sees the wrong row highlighted rather than triggering something.

**A closed dropdown takes only the keys that OPEN it** (Down, Enter,
Space), where the kernel one cycled its value with the popup shut. The
ring-3 behaviour is the better one and was kept deliberately: an arrow
key cannot change a setting the user cannot see.

**The button group is not a focus stop.** Ring 3's group has no
keyboard activation, so a tab stop there would be a stop that does
nothing. The tab ring is textbox, dropdown, listbox.

What the port did NOT change is the layout, the widget list, or the log
grammar -- so the other 25 checks are the same assertions against
different code, which is the point of having moved the target.

## The third inert scrollbar: drawing one and handling it are separate jobs

`uui_listbox` drew a scrollbar and handled none of its input. Not
"handled it badly" -- a press on the strip did not reach the widget at
all, because `uui_listbox_hit()` deliberately excludes the bar column so
that clicking it cannot select a row. Dragging the thumb did nothing,
clicking the track did nothing, and inside a dropdown popup a click on
the bar fell through to the dismiss branch and CLOSED the popup, which
is the most annoying possible answer to "I tried to scroll".

Found by the maintainer dragging it on the desktop, after a 28-check
suite passed clean. That is the third time this project has shipped a
bar that draws and does nothing (`apps/ui/ui_textview.h` records the
first two), and the recurrence is the interesting part, so:

**Why it keeps happening.** `uui_scrollbar` is deliberately a stateless
drawing-and-hit-testing primitive -- correct design, and the reason
`ui_textview` and `uui_textview` can compose it. But it means DRAWING a
bar is one call and MAKING IT WORK is a separate set of them, and a
control that does the first and not the second looks finished. Every
screenshot is right. Every "does it respond" check passes, because the
rest of the control responds.

**What actually stops it.** `docs/gui-guidelines.md`'s scrollbar section
gained a point 9: a control that draws a bar must handle one, and the
check has to assert the view MOVED. An absence check cannot catch this
-- "the drag changed no selection" passes perfectly against a dead bar,
and it stayed green under the positive control while the four real
checks went red. That is the general lesson worth keeping: when a
control does nothing, every assertion of the form "X did not happen"
still passes.

The fix put the behaviour in the widget (`uui_listbox_press()` /
`_drag()` / `_drag_end()`), not in UI Demo -- behaviour belongs to the
component, so the four shipping apps that use a listbox and every
dropdown popup get it too, rather than each app growing its own copy
and one of them getting the grab offset wrong again.

## The toolkit routes pointer input; an app configures and is told what changed

Every ring-3 app used to dispatch mouse input by hand: try the dropdown,
then the listbox, then each button; remember whether a button is down so
motion means "drag"; remember to call drag_end on release. The rule this
violated is this project's own -- behaviour belongs to the component
(`docs/gui-guidelines.md`) -- and input handling is behaviour.

The measurement that settled it, taken before any code changed:

| app | widget-input forwarding calls |
|---|---|
| Calculator | 0 |
| Terminal, winclient, uiclient | 0 |
| Shapes | 1 |
| Notepad | 3 |
| UI Demo | **21** |

Calculator wrote NONE because `uapp_desc.buttons` already routed one
widget type for it. So the model was proven and simply stopped at button
groups; UI Demo paid twenty-one calls for using anything else.

**The cost was never verbosity, it was silence.** A widget whose input
an app forgot to forward is not a compile error and not a visible
defect: it draws correctly and does nothing. That is exactly how
`uui_listbox` shipped a scrollbar that could not be dragged.

**What replaced it.** `uui_widget_ops` gained `press`/`motion`/
`release`/`wheel`, `uui_route.h` walks the same `struct uui_item` array
a layout already holds, and `uapp` calls it before the app's own
callbacks. An app declares widgets with ids and gets
`on_widget(app, id, reason)`; it reads the new value from the widget
(`uui_dropdown_selected()`, `cb.checked`, `list.selected`). UI Demo went
from 21 forwarding calls to none -- what is left there is hover
REPORTING for the tests, which is the app's own business.

Three decisions inside it worth keeping:

- **The pointer GRAB.** Whoever consumes a press gets every motion and
  the release, wherever the cursor goes. One rule, and it removes all
  the per-app drag bookkeeping: a thumb drag that leaves the scrollbar
  keeps scrolling, and a button dragged off still receives its release
  and so can decline to commit.
- **`overlay_active`.** An open dropdown popup is drawn outside its own
  rect, so `hit` cannot route it. A widget declaring an overlay is
  offered every press first -- input order being the reverse of draw
  order, stated once in the router instead of re-derived by each app.
- **An id plus a REASON, not a per-widget callback.** The id is the
  app's (no allocator here, and one switch reads better than a callback
  pointer on every widget struct). The reason names the input that
  arrived -- press, motion, release, wheel -- which is the difference
  between "scrolled with the wheel" and "dragged the thumb", and cannot
  be recovered from widget state afterwards.

One deliberate behaviour change fell out: **the wheel goes to the widget
under the cursor**, not to whichever widget the app tried first. That is
what a user expects, and it is why `uapp` tracks the last pointer
position -- `WIN_EV_WHEEL` carries notches and no coordinates, exactly
as Wayland's axis event does, because the client already knows where its
pointer is.

## What editing text MEANS lives in one place, and the storage does not

Editable text existed three times over and behaved differently in each:
`uui_textbox` (single-line) had a caret and NO selection at all, `utext`
(multi-line) had selection primitives but no keymap, and Notepad
hand-wrote the keymap on top of them -- about sixty lines deciding what
Ctrl+A means, what Shift+Left does, and what typing with a selection
active should do. A second app wanting a text field would have written
that a fourth time.

`uui_edit` (`userland/libs/ui/uui_edit.h`) owns the CURSOR, the SELECTION and
the KEYMAP, and delegates every read or write of characters through four
accessors. That split is the whole design: a 48-byte line and an 8 KB
ring cannot share storage, but they absolutely should share what
Backspace with a selection active does. It is the same shape
`kernel/lib/klineedit.c` already has kernel-side, where the physical
shell and the GUI Terminal share one line editor and each only paints
the result.

What a text field does now, which it could not before: click to place
the caret, drag to select, Ctrl+A, Shift+arrows, typing replaces the
selection, Backspace and Delete remove it. All of that arrived in
`uui_textbox` by deleting its keymap rather than by writing one.

**Two things the core deliberately does not decide.** Enter is never
consumed -- a field commits, a document inserts a newline, and that is
the widget's call, so Notepad still handles it and the field still
leaves it to the app. And Up/Down are offered only when the caller
supplies line accessors: a single-line field has no line above, so the
core declines the key rather than swallowing it, and the app can use it
for something else.

The multi-line side kept its public API (`utext_sel_*`, `utext_cursor_*`)
because Notepad calls those directly; they delegate now instead of
reimplementing. The one visible change is `struct utext`'s three fields
becoming one `struct uui_edit ed`, so there is a single owner of the
caret rather than two structures that could disagree.

## A client's menus are clamped to its own window, and that is one rectangle away from not being

`userland/libs/ui/uui_menubar.c`; landed with the menu bar, see
the git history.

On Windows, a popped-up menu is a real `HWND` of the built-in `#32768`
class, positioned in SCREEN coordinates and constrained against the
monitor work area -- it can sit anywhere on the desktop, far outside the
window that owns it, and a menu taller than the screen grows scroll
arrows. On KDE it is a `Qt::Popup` toplevel, which under Wayland is
literally an `xdg_popup`: a child surface with a positioner (anchor
rect, gravity, and `constraint_adjustment` flags -- flip_x, flip_y,
slide_x, slide_y, resize) that the COMPOSITOR resolves, plus an implicit
grab. Every submenu is another such surface.

A TWP client can do none of that. It draws into its own window buffer
and has no mapping of the framebuffer or of any other window, which is
enforced rather than asked for (`docs/gui-guidelines.md`). So the menu
resolves the same vocabulary -- flip to the other side, slide along the
other axis, clamp last -- against a BOUNDS RECTANGLE the caller passes
in (`uui_menubar_set_bounds`), and Notepad passes its content rect.

The point of writing it that way rather than hardcoding the window: that
rectangle is the entire difference. The divergence was visible only on a
window small enough that a menu would have overflowed it, which is why
shipping the widget first and the protocol second was the phasing chosen
rather than building both at once.

**The protocol landed on 2026-09-09** -- see "A popup is a surface of
its client" below. The bounds rectangle is now the FALLBACK: the level
is drawn in-window against it only when no popup surface is granted.
What changed in the widget was not the placement (the compositor does
that now) but the drawing, which was the half this entry did not
foresee: a level's rect stays in the window's coordinates and the draw
call subtracts it.

## A menu bar opens on press, which is the one place the commit-on-release rule bends

`docs/gui-guidelines.md` says a control must not act until the button is
released over it, and `uui_menubar` opens a menu on button-DOWN anyway.
That is deliberate and it is what Windows, KDE, GTK and macOS all do:
pressing a title shows its menu at once, and you may then either release
and click an item or keep the button held, slide down, and release over
the item you want. Requiring a full click to open would break the second
gesture entirely.

The half of the rule that matters is kept -- the ITEM still commits on
release, so pressing "Exit" and dragging off it does nothing. Opening a
menu is not an action; it is showing the actions.

Worth knowing when testing it: that cancel path is the ONLY check in
`tools/tests/gui/menubar_test.py` that can tell a correct menu from one that
commits on press. Every other check presses and releases in the same
place, so a commit-on-press build passes all of them. Confirmed by
building exactly that and watching one check go red.

## The canvas widget clips in the plot callback, not by trimming geometry

`uui_canvas_line()`/`_ellipse()`/`_polyline()` do not compute the
intersection of the shape with the canvas rect. They install a plot
callback that drops any pixel outside it.

Trimming the geometry is the textbook approach and is faster: a line
clipped by Cohen-Sutherland rasterises only the pixels it will keep,
where this rasterises every pixel and discards some. It was rejected
because it needs a DIFFERENT correct implementation per shape -- line,
polyline, ellipse, filled ellipse -- and the curved cases are exactly
where clipping maths goes subtly wrong. Four implementations that must
agree with each other is the shape of bug this project has paid for
before (see the `kpath` entry: three path resolvers that disagreed).

One bounds test, at the bottom, cannot disagree with itself across
shapes. The wasted work is bounded by how far outside the box the caller
drew, which for a widget whose whole job is to hold a drawing is small.

## `widgets.h`/`theme.h` stay minimal on purpose

Both only gained their current primitives once a *second* real caller
needed them (the commit \""Splitting wm.c into userland/apps/system/toywm/, and a
shared widgets.h/widgets.c module"\" for widgets.h's origin, and the
scrollbar-phase builds for how `text_scrollback` grew from
Terminal-only to shared with Notepad). Deliberately not
speculatively built out ahead of a real second caller -- see each
header's own top comment before adding to it.

## Don't put a `text_scrollback` on the stack

`struct text_scrollback` (`apps/ui/ui_scrollback.h` today; `widgets.h`
when this was written) embeds an 8192-cell buffer
(`SCROLLBACK_CAP`) -- around 16KB, the ENTIRE size of the kernel's boot
stack (see `boot.asm`), which is what `shell_main()`'s whole call chain
already runs on (there's no separate kernel stack per "process" the way
ring-3 processes get one). `apps/notepad.c`'s `g_notepad` was already a
static instance for exactly this reason, but **Build 377**'s first pass
at the CLI text editor put a fresh one on the stack inside `editor_run()`
anyway and it silently corrupted nearby memory several calls deep into
`shell_main()` -- no crash, just the font size randomly shrinking and
later keystrokes quietly not registering. Any new caller of
`text_scrollback` (or anything else sized against `SCROLLBACK_CAP`) on a
kernel-context call path needs a static instance, not a local variable.
The fix was a static instance in `apps/editor.c` (deleted 2026-08-22
with the kernel-side editor); `/bin/edit` and `/bin/tosh` carry the same
comment on their own statics, for the same reason and against a ring-3
stack that also has one guard page.

## Button press/release feedback: a general `on_press`/`on_release` WM mechanism, not a Calculator-only hack

Calculator's buttons already used the shared `widget_button()`
(`apps/widgets.c`) -- the actual gap was that nothing in the window
manager ever told an app "the mouse is down and still on this button,"
so no app could draw a pressed state even if it wanted to. Two ways to
close that: give Calculator its own private mouse-tracking (poll
button state directly in `calculator_draw()` somehow), or add a real
event to the window manager's app-callback contract. Went with the
latter -- `gui_apps.h` gained `on_press(win, cx, cy)`/`on_release(win)`,
driven from `userland/apps/system/toywm/wm_input.c`'s `wm_update_drag_resize()` the same
way `content_dragging`/`on_drag` already work, with a matching
`content_pressed` index in `wm_internal.h`. Reasoning: this codebase
already has one precedent for "click vs. hold-and-drag needs its own
event pair distinct from `on_click`" (`on_drag_start`/`on_drag`), and
press/release is exactly that same shape -- a private per-app
workaround would have solved Calculator alone and left the next app
that wants pressed-button feedback (or a held-scrollbar-thumb, or a
press-and-repeat spinner) to reinvent it from scratch. See
the commit that added it for the mechanism's actual shape
(why it fires on the initial button-down tick, why it returns 1 only
when the "hot" button changes, how drag-off-before-release un-presses
without triggering the button).

## ui_button/ui_button_group: Brutal-OS-inspired, but not a full retained view system

Asked directly to look at Brutal OS's `libs/brutal-ui/button.c`/`.h` and
consider whether SaunaOS should have "own libs for GUI apps" the same
way. Worth separating two things that question conflates: the
*insulation boundary* (apps not reaching into WM internals) already
existed -- every `apps/*.c` file only ever includes `apps/system/toywm/wm.h` (the
public `window_*` API) and `apps/ui/ui.h` (was `widgets.h`), never `wm_internal.h` (that's
`userland/apps/system/toywm/*.c`'s own private `extern` state). What Brutal's button.c
actually demonstrates is different: a widget as a self-contained
*object* that owns its state (`press`/`over` flags) and reacts to
events, versus SaunaOS's old style of `widgets.h` being pure draw
functions (`widget_button(x, y, w, h, ...)`) with every app hand-rolling
its own state next to them (`calculator.c`'s `g_pressed_index`).

Went with a scaled-down version of that idea (`ui_button`/
`ui_button_group`), not Brutal's full model. Brutal's `UiView` is a
generic base struct every widget inherits via a cast macro
(`ui_button$(VIEW)`), composed into a tree (`ui_view_mount()`), laid out
with a string DSL (`"dock p-8"`), and dispatched a general `UiEvent`
enum including `UI_EVENT_ENTER`/`UI_EVENT_LEAVE` for hover. SaunaOS's WM
doesn't have (or need) most of that: there's no view tree, no
mouse-enter/leave dispatch, no generic layout engine, and building one
just to host a button object would be solving a problem this GUI
doesn't have yet. `ui_button` is a plain struct with geometry, label,
colors, and a `pressed` flag; `ui_button_group` is the part that owns
hit-testing and "which one is down" over a caller-owned array. Both
drop straight into the existing `gui_apps.h` `on_press`/`on_click`/
`on_release` contract (see the entry above this one) rather than
inventing a second event model beside it.

**Why `apps/calculator.c` only, not also `apps/notepad.c`'s Save/Load
buttons in the same change:** they're the obvious second caller, but
migrating them isn't quite a pure rename -- `notepad_click()`'s
hit-test for Save/Load currently uses the *full* `TOOLBAR_H` height
(`widget_hit(save_x0, 0, BTN_W, TOOLBAR_H, cx, cy)`), taller than the
button `notepad_draw()` actually paints (`by`/`bh`, inset by
`BTN_MARGIN`) -- a small pre-existing looseness where clicking just
above/below the visible button still works. Routing that through
`ui_button_group`, which hit-tests against the button's own drawn
geometry, would tighten that hitbox and change what currently works --
a real (if minor) behavior change bundled into what should be a
no-behavior-change refactor. Left for its own change if wanted; it's
not blocked on anything (the "second real caller" bar is already met
by `calculator.c`), see `docs/roadmap/roadmap.md`.

**Two things above have since changed and are worth reading in the
past tense.** Notepad's toolbar did get migrated to `ui_button_group`
(so the tightened hitbox happened, deliberately). And "no
mouse-enter/leave dispatch" stopped being true when `gui_apps.h`'s
`on_hover` landed with the GUI guidelines: `ui_button` carries a
`hovered` flag beside `pressed` now, driven by
`ui_button_group_hover()`. See the entry below.

## Button groups commit on RELEASE, and there is no ui_button_group_click()

Both apps built on `ui_button_group` used to act from `gui_apps.h`'s
`on_click`, via a `ui_button_group_click()` that hit-tested a point and
returned that button's code. `on_click` fires on button-**DOWN** (see
`userland/apps/system/toywm/wm_input.c`'s dispatch, and `gui_apps.h`'s own warning), so
both Calculator's keys and Notepad's `Open...`/`Save As...` committed
the instant the mouse went down: press, drag away, release, and the
digit was still entered and the file picker still opened. Confirmed by
running that exact gesture under QMP, not by reading the code -- see
the git history.

`ui_button_group_release()` returns the released button's code now
(`-1` if none). That works because `ui_button_group_press()`
re-hit-tests every tick, so a button the cursor has left is already
unpressed and releasing there returns `-1` -- the cancel falls out of
state the group was maintaining anyway, with no "armed control" field
in either app. `ui_button_group_click()` was deleted rather than kept
alongside: it has no notion of a press to cancel, so any control
acting on it is uncancellable by construction, and it had no callers
left. The narrow act-on-contact cases `on_click` is genuinely for
(placing a text cursor, focusing a field) can bring one back if one
ever actually needs it.

Worth noting how this was found, because it generalises: it surfaced
while testing an unrelated change (hover wiring) *because the cancel
path was tested at all*. `docs/gui-guidelines.md` asks for that
explicitly -- press-drag-off-release is a separate test from
press-release, and only the second one had ever been run on these two.

## apps/ui/: a directory for retained-widget objects, once there were three

`ui_button.c`/`.h` and `ui_button_group.c`/`.h` lived directly in
`apps/` at first (there was only one pair, no directory felt warranted
yet -- same "don't split preemptively" judgment call `CLAUDE.md`
describes for files in general). Adding `ui_textbox.c`/`.h` as a third
pair made a flat `apps/` start to mix two different kinds of file
(whole *apps* like `calculator.c`/`notepad.c`, and small *widget*
building blocks they both depend on) -- the same signal that split
`userland/apps/system/toywm/` out earlier, applied one level up. `apps/ui/` follows that
exact precedent: its own `Makefile` wildcard/rule (`UI_C`/`UI_OBJ`,
mirroring `WM_C`/`WM_OBJ`), files included via a relative path
(`"ui/ui.h"`) from `apps/`'s own files.

The umbrella `ui.h` is a separate, smaller decision: every GUI app that
uses more than one widget had to remember one `#include` per widget
(`calculator.c` needed both `ui_button.h` and `ui_button_group.h`
already, before textbox existed at all) -- purely a convenience
aggregate, adds no declarations of its own, just `#include`s every
`ui_*.h` in the directory so a future widget is picked up by every app
that already has `#include "ui/ui.h"`, no per-app change needed. Chose
this over folding `ui_button_group` into `ui_button.h` (the other
option on the table): a bare `ui_button` used alone (no group) would
otherwise still pull in group's array/hit-testing logic it doesn't
need, and umbrella + separate files keeps that single-responsibility
split while still solving the actual pain (remembering multiple
`#include` lines).

## `apps/widgets.c`/`.h` no longer exist -- and `ui_scrollback`/`ui_scrollbar` didn't get an owned-geometry wrapper

When every widget still in `apps/widgets.c`/`.h` (the base `widget_hit`/
`widget_button` primitives, `text_scrollback`, the scrollbar, the
checkbox) moved into `apps/ui/` by explicit request, it was a pure file
move -- same function names/signatures, no rename, no redesign -- the
same precedent `ui_button_group.c` had already set when IT moved from
`apps/` into `apps/ui/` ("same content, no behavior change"). The one
design question worth recording: `ui_button`/`ui_textbox` own their own
geometry (`x/y/w/h` fields, a `set_geometry()` call), so why didn't
`ui_scrollback`/`ui_scrollbar` get the same treatment? Because owning
geometry only pays for itself when a caller would otherwise have to
carry that state itself across frames -- and every real
`text_scrollback`/scrollbar caller (Notepad, Terminal, the editor)
already recomputes its content rect from the window's live size on
every single frame (that's what makes resize support work at all), so
there's no per-frame bookkeeping an owned-geometry wrapper would
actually remove. `ui_textbox`'s geometry, by contrast, genuinely is
mostly-static (a fixed-position field that only moves on a font-size
change), which is exactly the case an owned `set_geometry()` call
saves real work for. See the commit that added it.

## `context_menu.h`'s items carry a `void *ctx`, but `start_menu.h`'s don't

`struct start_action` (`start_menu.h`) is a fixed, compile-time-known
array (`wm_system_actions[]`) -- every action's callback is a distinct
named function with nothing to parameterize, so a bare `void
(*on_select)(void)` was always enough. `struct context_menu_item`
(`context_menu.h`), by contrast, is built fresh at open time from
runtime data (which window, which app) -- "Close window" needs to know
*which* window, "Open" needs to know *which* app -- so its callback
signature carries a `void *ctx` the caller stashes that data in (a
`gui_app` pointer, or a small `static int` holding a window index) and
gets back unchanged when a row is selected. Not applied retroactively
to `start_menu.h` since nothing there needs it and the two aren't a
shared abstraction to begin with (see `userland/apps/system/toywm/start_menu.h`'s own top
comment on why it isn't a general "menu" type). See the commit that added it.

## Click-to-position/selection lives in the shared `text_scrollback` widget, not a Notepad-only one

When asked to add click-to-position and text selection, user chose
extending the shared `apps/ui/ui_scrollback.c` widget (used by
Notepad, Terminal, and `apps/editor.c`) over building a new
Notepad-only widget. Terminal and `editor.c` never call the new
selection API, so it's inert there -- but any future caller of
`text_scrollback` gets click-to-position/selection for free, and there
was no plausible reason for the underlying pixel<->buffer-index math
(and its correctness) to exist twice. See the commit that added it for the full implementation.

## The file picker was a WM-level modal overlay, not an `apps/ui/` widget -- SUPERSEDED

**This is history.** The WM's own `file_picker.c` was deleted on
2026-09-14: it had been unreachable since the apps moved to ring 3 (a
ring-3 client cannot call into the compositor's C functions), and the
chooser is `ui/uui_filedialog.h` in a window of its own now -- see "A
file chooser is a window of its own" below. What the entry argued was
right for the world it was written in, where a GUI app ran in ring 0
beside the window manager. Kept because the reasoning is the same
reasoning the confirm dialog and the context menu still run on.


`apps/ui/` widgets are content-relative: they draw and hit-test
against coordinates local to the window that owns them, and a widget
never needs to know about other windows or the desktop. A file picker
doesn't fit that shape -- it has to draw on top of *every* window
(including ones that didn't open it), catch clicks before the window
underneath ever sees them, and stay open across the same kind of
screen-absolute modal lifecycle `confirm_dialog.c`/`context_menu.c`/
`start_menu.c` already use (shared open/close state in
`wm_internal.h`, drawn last in `wm_render_frame()`, given first
refusal on input in `wm_input.c`/`wm.c`). So it was built the same
way those three are built, as a fourth WM-level overlay, not shoehorned
into the widget library just because it looks like "a dialog with
some UI in it." Any future app-opened dialog that needs to sit above
arbitrary other windows (a color picker, an "are you sure" variant,
etc.) should follow this same WM-overlay pattern rather than trying to
make it work as an `apps/ui/` widget instantiated by the calling app.
See the commit that added it for the full feature writeup
(navigation model, Notepad's Open.../Save As... integration, the
`redraw_pending` bug found via QMP testing on `../` double-click
navigation).

## A dropdown's popup is a second draw call the app makes last, not a WM overlay

`ui_dropdown`'s popup list is drawn by `ui_dropdown_draw_popup()`, which
the app calls **after every other widget** -- not by `ui_dropdown_draw()`
itself, and not through the WM's overlay machinery that the file picker,
context menu and confirm dialog use.

Drawing here is immediate-mode: z-order is call order, and there is no
retained view tree to sort. A popup drawn from `ui_dropdown_draw()`
would sit at whatever position the dropdown occupies in the app's draw
sequence, and anything drawn after it would paint over the list. Hiding
that inside one call would need a deferred-draw list this GUI doesn't
have and doesn't otherwise want.

Making it a WM overlay was the other candidate, and is what a real combo
box does -- Windows' popup escapes its window entirely. It was rejected
because those overlays are `userland/apps/system/toywm/` internals with WM-level modality,
and a widget in `apps/ui/` reaching into them would invert the layering
this directory is built on (see `apps/ui/ui_button.h`). The cost is
real and is stated in the header: `wm_render_frame()` clips each app's
`on_draw()` to its content rect, so the popup **cannot leave the
window**. It flips above the box when there is no room below and shrinks
to what is available otherwise; the scrollbar it inherits from
`ui_listbox` is what keeps that acceptable rather than a truncation.

Input is the mirror rule -- the popup is on top, so it gets first
refusal, and an app forwards to the dropdown *before* the widgets
underneath it. See the commit that added it for the
worked example in UI Demo.

## ui_listbox counts scroll from the top; ui_scrollbar counts from the bottom

`ui_scrollbar.h`'s `scroll_offset` is 0 at the **bottom** (pinned to the
newest line), increasing toward the oldest. That convention is right for
the terminal scrollback it grew up alongside, and three callers depend
on it. A list is the other way round: 0 is the first item.

`ui_listbox` therefore works entirely in list coordinates and converts
at the boundary, in two one-line helpers (`listbox_bar_offset()` /
`listbox_top_from_bar()`) that are the only place the two conventions
meet. Changing `ui_scrollbar` to a neutral orientation was the
alternative; it was rejected because it would have touched Terminal,
Notepad and `ui_textview` for the benefit of one new caller, and a
silently-inverted scrollbar is a bug that looks like a rendering
glitch rather than a logic error.

## Keyboard focus is an app-level ring with a per-widget ops table, not a WM concept

`apps/ui/ui_focus.h` owns "which widget gets keys", Tab/Shift-Tab
cycling, and the focus ring. It exists because routing keys by trying
each widget in turn breaks as soon as two of them take the keyboard:
whichever is tried first swallows everything it recognises. UI Demo hit
this the day `ui_dropdown` landed -- a dropdown handles arrows even
while CLOSED, so the listbox below it could never be arrowed at all.

**Per-widget ops table, not a switch.** A widget joins by exporting one
`const struct ui_focus_ops` (key/hit/draw_ring/accepts_focus/
set_focused). The alternative -- a `ui_widget_kind` enum and a switch
inside `ui_focus.c` -- would put every widget's name in that file, and a
widget that forgot its case would fail silently at runtime rather than
at the call site. Exporting a table is the same "adding one is adding a
row" property `gui_app_registry[]` and the Control Panel's applet table
already have.

**App-level, not WM-level.** The WM already decides which WINDOW has the
keyboard; a second global focus would have to be kept in agreement with
it. Tab order is array order -- the caller writing the array already
controls it, and every alternative (positional sorting, explicit
indices) is more machinery for a list nobody has found too long to
reorder by hand.

Two smaller calls inside it: a `ui_button_group` is ONE focus stop with
arrows moving between its buttons, because a row of related controls is
one stop in every real toolkit; and the ring WRAPS while `ui_listbox`
CLAMPS, which is not an inconsistency -- a tab ring is a cycle with no
ends, a list has a first and last item whose boundaries mean something.

## A scroll view is a CONTAINER widget, and scrolling re-runs the layout at a shifted origin

`uui_layout` deliberately OVERFLOWS when given less room than its
children want: each child gets its natural size and the rest are placed
past the container's bottom edge. That is the right call for a layout --
squashing a control into a size it said it could not use is worse -- but
it means a window shrunk below its content silently HIDES part of it,
with no scrollbar and nothing on screen to say so.

Control Panel showed it plainly: shrink the window and six of seven
timezones became unreachable and the status bar vanished entirely.
Nothing in Toykit scrolled a PAGE; `uui_listbox` and `uui_table` scroll
their own rows and that is all.

**Scrolling re-runs the content layout at a shifted origin.** Everything
else follows from that one decision. A child's rect is always its real
on-screen rect, so hit-testing, focus and drawing need no coordinate
translation anywhere -- which is the part that usually makes scroll
views fiddly. The cost is that a child scrolled out of view is genuinely
somewhere else rather than hidden, so input has to be CLIPPED to the
viewport or a row above the top would still take clicks. Re-laying out
per wheel notch is not the extravagance it sounds: `uui_layout` is not
retained mode, a re-run is arithmetic over a handful of items, and a
window resize already does exactly this.

**The router gained a generic `children` slot, replacing a type check.**
`uui_route.c` used to recognise containers by comparing `ops` against
`uui_layout_ops`. That worked for exactly one container and silently
swallowed every other container's child ids -- a press inside a scroll
view reported the SCROLL VIEW's id, so Control Panel's radio buttons
stopped applying: the app switches on `ID_CHOICES` and was being told
`ID_PAGE`. Any widget can now declare the items it holds, and a child
reports its own id however deeply it is nested.

Two rules ride with that slot. **A container with a `hit` clips its
children to itself** -- that is how the scroll view stops children
outside the viewport being clickable, and why `uui_layout` deliberately
declares no `hit` at all. And **when no child consumes an event, it
falls through to the container**, which is how the scroll view's own
scrollbar gets its clicks and how the wheel reaches it only after the
children have declined: child first, then ancestor, as every real
toolkit does it.

**Drawing needed two more slots, and the reason is a trap worth
stating.** The ROUTER paints the children, so a container cannot clip
what it does not paint -- `children_begin`/`children_end` wrap that
pass, and the scroll view sets its clip in one and clears it (and paints
its scrollbar) in the other. The container's own `draw` is deliberately
NOT called when it has children: `uui_layout_ops` has one that paints
its items, for callers driving a layout directly, and calling it here
painted every child twice. A container's background therefore goes in
`children_begin`.

**And `uui_layout` now lets a UUI_FILL child ABSORB A SHORTFALL, not
just leftover space.** A child flagged to stretch is elastic by
declaration, so `spare` is allowed to go negative and the same share-out
that grows it shrinks it, down to a floor. Without that the scroll view
was placed at its full natural height and pushed the status bar off the
window regardless -- the scroll view fixed what was inside it and could
do nothing about what came after it. A container with nothing
stretchable still overflows, which remains better than squashing a child
below the size it stated.

Tested by `tools/cpanel_test.py`'s last four checks. Their positive
control is worth reading before trusting them: reverting the layout
change alone left "the status bar survives" GREEN at its first
threshold, because the scrolled page's own content lands in those rows
and "is there any ink" is satisfied either way. Measured 4675 px
present against 777 px with the bug, so the check asserts 2000.

## `uui_tree`: the nodes are the app's, the structure is the widget's

The app supplies one flat `const` array in display order, each node
carrying its DEPTH; the widget derives parent/child from the depth run,
exactly as an indented outline reads. No allocation, no ownership, no
teardown -- the same call `uui_menubar` made for its const menu trees,
and still the right one now that ring 3 has `malloc`: a declared tree
needs no teardown and cannot leak.

What the widget owns is what a tree DOES: which rows are collapsed,
which is selected, where the view is scrolled, and the mapping from a
screen row to a node once collapsing has hidden some. Collapsed state is
a BITMAP on the widget rather than a flag on the node, because the nodes
are the caller's `const` array and writing into it would make that
`const` a lie.

Three consequences worth stating:

- **Every public index is a NODE, and every stored handle is an ID.**
  Rows move as things collapse; ids do not. `uui_tree_select_id()`
  expands whatever was hiding the node, because selecting something and
  leaving it invisible looks exactly like the call doing nothing.
- **The expander toggles without navigating.** Clicking a triangle to
  see what is inside a section is not the same gesture as choosing that
  section, and conflating them would change the page every time somebody
  explored.
- **`natural_size` counts every node, collapsed or not.** A tree that
  shrank when collapsed would make the layout twitch under the user's
  own click -- the same rule `uui_button_group_natural_size()` broke by
  measuring from the origin, and for the same reason: natural size is
  what a widget WANTS, asked before anyone knows its state.

## A widget's ops table is the contract, and a missing slot fails silently

THREE widgets had short tables, all found in one afternoon and all with
every function they needed already written:

- `uui_dropdown_ops` -- no `natural_size`, no `set_geometry`.
- `uui_checkbox_ops` -- no `natural_size`, no `set_geometry`, and no
  `release`, so the router never even NAMED it to its app (it reports a
  widget only when that widget has a release op). The checkbox toggled
  on screen and the app was never told.
- And the same shape one level up: `uui_scrollview` re-laid its content
  out when its own rect or its offset moved, but not when the content's
  ITEM LIST changed -- see the entry below.

`uui_dropdown_ops` is the worked example. Both functions existed -- `uui_dropdown_natural_size()`
and `uui_dropdown_set_geometry()` are right there in the same file --
and only the table was short.

The consequence: **a dropdown declared in a `uui_layout` was never
positioned or measured.** It stayed 0x0 at the origin, and the layout,
unable to size a child, placed nothing sensible after it. A whole page
below the dropdown simply did not appear.

It went unnoticed for as long as it did because no app had put one in a
layout: UI Demo positions its widgets by hand, and System Settings was
the first to declare one. That is the general shape worth remembering --
**an ops slot nobody fills is a capability nobody has tested**, and it
fails at a distance from its cause, in a container, as a missing
sibling rather than as a broken widget.

Two habits follow. When adding a widget, fill the table against
`uui_widget.h` rather than against the widget you copied -- a table
copied from a neighbour inherits its gaps. And **when a layout
misbehaves, check the ops tables of everything in it before suspecting
the layout**: the whole of this failure looked like `uui_layout`
stopping after four children, and `uui_layout_run()` turned out to have
no early exit at all. Reading it settled in two minutes what three
experiments from the outside had not.

## `uui_label` exists because a caption is a layout child

Every app that wanted a caption drew it in `on_draw` and worked out its
own coordinates. That is fine until the thing it captions moves, and
until the page scrolls -- System Settings hit both in one day. A page
heading painted in `on_draw` landed on top of the first control, because
the toolkit paints declared widgets first and calls `on_draw` after;
reserving space for it by hand would then have left content sliding
underneath it as the page scrolled.

So: a widget with no behaviour whose entire job is to occupy a row the
layout has accounted for. It has **no `hit`**, deliberately, so the
router never offers it a press and a click passes through to whatever is
behind -- a caption that swallowed clicks would be a control that does
nothing, which is a bug shape this toolkit keeps a rule about.

Its text is POINTED AT rather than copied, so a buffer must outlive it.
And its natural HEIGHT does not depend on its text (`rows`, default 1),
because a caption whose height varied with its content would reflow the
page every time it changed.

## A scroll view lays out its content when the ITEM LIST changes, too

`place_content()` was called from two places -- the viewport's rect
moving, and the scroll offset moving -- and its own comment said so:
"called whenever anything it depends on moves: the viewport's rect, or
the offset". The content's ITEM LIST is a third dependency, and nothing
called it because no app had ever changed a scroll view's contents at
runtime.

System Settings does: picking a different page rebuilds the item list.
Without a re-layout the NEW widgets were never positioned at all --
zero rect, invisible, unclickable -- while the widgets carried over from
the previous page kept the PREVIOUS page's rects. On screen that reads
as a layout that stops after four children, which is the wrong place to
look by a whole layer.

**It is automatic, not a call an app must remember.** `sv_children()` --
the one accessor the router uses before routing input into the children
and before painting them -- compares the content's `items` pointer and
`count` against what was last laid out, and re-positions if they differ.
`uui_scrollview_content_changed()` still exists and is still the honest
thing to call at the point of change, but an app that forgets it now
gets a correct page rather than an invisible one.

That choice is this project's standing rule applied: an init step
reachable by only one entry point is a bug waiting for a second entry
point. Verified by removing the app's explicit call and confirming the
geometry was identical.

## `uui_slider` has DISCRETE stops, and that is not a limitation to fix

Written for pointer acceleration, where the values are ordered levels --
off, low, medium, high -- and what a user means is "more" or "less". A
radio list says the same thing while saying nothing about the ORDER; a
dropdown hides every value but one behind a click. That ordering is the
whole argument for the control.

**Continuous was never an option, and building it would have been the
mistake.** The settings registry has exactly one value type that carries
a choice list -- an enum -- so every setting this can serve has a finite,
ordered, named set. A continuous slider needs a numeric setting type
with a range and a unit, which does not exist; building the widget for
it first would be a control with nothing to control, which is the
framework-with-no-users shape this project keeps refusing.

**The value is an INDEX into the same `options` array** the radio list
and the dropdown take, so an app reads it identically and a setting can
change its `Widget=` in `/etc` with no code change anywhere. Ticks are
drawn per stop, deliberately: a slider that looked continuous and then
snapped would read as a bug rather than as a design.

Two input details worth keeping. A drag tracks **x only** -- leaving the
track vertically must not cancel it, which is how every real slider
behaves -- and `press` returns non-zero on any hit even when the value
does not move, because the router takes its pointer grab only when press
does, and without the grab a drag stops the moment the cursor leaves the
thumb.

## A control below the fold is UNREACHABLE, not merely hard to reach

A scroll view with a `hit` clips its children from routing, so a press
never reaches a child outside the viewport. That is correct and
deliberate -- it is what stops off-screen rows being clickable -- and it
has a consequence for anything driving the UI: a control that has not
been scrolled into view is not a control that is awkward to click, it is
one that cannot be clicked at all, and a tool aiming at its unscrolled
coordinates gets silence rather than an error.

System Settings therefore reports each control's rect whenever it
MOVES, which covers a page change and a scroll with one rule. The
earlier version reported only on a page change and said nothing when the
page scrolled, so a tool driving a control below the fold had no idea
where it had gone -- and the control looked dead.

## Word wrapping is opt-in, and the row count is the APP's decision

`uui_label` gained `uui_label_set_wrap(l, rows)`: off by default, which
is `QLabel::setWordWrap` and `GtkLabel:wrap`. Most labels are a word or
two inside a control and wrapping one would look broken; the ones that
need it are PROSE -- a page description, a setting's explanation --
written by whoever registered the setting, with no length they are
promised to fit. Those were being clipped mid-word, and the only way to
read one was to widen the window.

**The height comes from `rows`, not from the text.** A real toolkit asks
a widget "how tall are you at this width?" -- Qt's `heightForWidth` --
which needs a second measure pass through the layout. `uui_layout` has
one pass and a rule (CLAUDE.md) that a widget's `natural_size` must not
depend on where it currently is. So the caller reserves rows and
wrapping fills them; text that still does not fit ellipsises on the last
line, so a shortfall is visible rather than being a sentence that
appears to end early.

**Reserving a row for everyone is not the answer, and this is the part
worth remembering.** The first version simply gave every description two
rows. It works, it is one line, and it made nine descriptions in ten a
row taller than they needed -- which was enough to push the last control
of the Mouse page below the scroll fold, where a control is UNREACHABLE
rather than merely awkward. Four settings-test checks caught it, all of
them about clicking a control that was no longer on screen. Wrapping is
meant to save the reader a resize, not to spend the space it saved.

So the row count is computed from the text and the label's width. That
does not break the `natural_size` rule: the rule forbids a widget
MEASURING ITSELF from its own placement during layout, and this is the
app deciding what to ask for before layout runs -- the same thing it
already did by writing `rows` by hand, computed instead of guessed. The
loop is safe in the direction it runs: width decides rows, rows changes
only height, and height does not feed back into width.

**The cadence took three attempts and each failure is instructive.**
Every frame: `relayout_page()` runs under the user and resets the scroll
position, so a long page cannot be scrolled at all. Once per APP: fits
only whichever page happened to open first, because every later page's
labels are laid out for the first time when that page opens and so
report a width of 0 -- the description that needed two rows silently
ellipsised. Once per PAGE is correct, and it is one extra layout per
navigation.

`settings_test.py` asserts BOTH halves -- that a description wider than
its label takes two rows, and that one which fits does not spend a
second -- from the widths the app itself reports, so there is no
threshold to re-check when the font changes. The second half is what
keeps the first honest: reserving two rows for everything passes the
first check and fails the second.

## `on_draw` runs BEFORE the widgets, and a wrong comment cost a whole page

`uapp.c`'s order is "clear, then the APP's own painting, then the
widgets, then overlays". The app paints UNDER its widgets deliberately:
an app whose `on_draw` begins by clearing the surface -- the natural
first line, and what every client wrote before the toolkit cleared for
them -- can then only wipe its own backdrop instead of everything the
toolkit just drew. That bug shipped twice before the order was settled.

System Settings' System Information page drew its text from `on_draw`.
The scroll view filled its rect immediately afterwards, and the page came
up EMPTY -- while the page title, the sidebar selection and the status
bar were all correct, because those are widgets. It read as a data
problem: the app was clearly navigating, clearly logging that it had
drawn, and the only thing missing was the content.

`settings.c`'s own comment asserted the opposite order ("on_draw runs
AFTER the widgets"), which is why nobody looked there. The fix is
`on_draw_over`, the hook that exists for exactly this and is documented
as "deliberately separate and deliberately last".

**Two things generalise.** A page that draws over widgets must also
avoid the widgets it is drawing over -- the first fix printed the
version string through the words "System Information", because both
started at the top of the page area; the overlay now starts below the
title, asked of the layout rather than computed a second time. And the
page had NO TEST: `settings_test` drove the Mouse page and the timezone
page and never opened this one, so the suite was built entirely from
"do X, check Y changed" and could not see a page nobody drove. It now
asserts on PIXELS -- ink in the page body, compared against the same
region on a settings page -- because "it responds" is not "it is drawn".

## A spinbox shows a value; a slider only shows a magnitude

A slider cannot show that the pointer is at 150%, only that it is
fastish, and it cannot accept an exact number by dragging. Every desktop
exposing a numeric setting pairs the two for that reason (KDE puts a
spinbox beside every slider); GNOME drops it and is regularly criticised
for it.

`uui_spinbox` **embeds a `uui_textbox`** rather than parsing keys
itself, because this project has one implementation of what editing
means (`uui_edit`) and a second living inside a spinbox would drift from
it the first time either gained a key. What the spinbox adds is the
steppers, the bounds, and the rule that the field holds a number.

**Typing does not change the value until it is committed.** The field
holds free text while being edited -- a half-typed "15" on the way to
"150" is out of range and must not be clamped to 25 under the user's
fingers -- and the value is adopted on Enter or when focus leaves. A
stepper has no intermediate state and applies immediately. So `value`
and the field's text can legitimately disagree for a moment, which is
the one surprising thing about the widget.

**A stepper at the end of its range draws disabled**, because a control
that looks live and does nothing is worse than one that says it cannot.

The arrows are drawn as triangles rather than spelled with characters,
since the atlas is 101 glyphs and has none. The direction is carried by
the WIDTH sequence with rows always running downward -- an up arrow
starts narrow at its apex and widens. The first version varied the y
direction instead and kept the widths, which drew both triangles upside
down *symmetrically*, so they looked like a matched pair and read as
deliberate until someone said so.

## A move event has to reach every widget, and for a long time it stopped one level down

`uui_router_press()` and `uui_router_wheel()` walk nested containers to
any depth. `uui_router_motion()` walked exactly ONE level: it looked at
each top-level item, expanded it if it declared children, and delivered
to those children — and no further. Nothing failed loudly, because a
widget that never hears the pointer simply never lights up.

System Settings nests four deep (window column → body row → scroll view
→ page column), so **every hover state in that app was dead**, including
the rows inside a dropdown's open popup — which is where it was finally
noticed, reported as "the dropdown does not highlight". `uui_listbox`
had drawn a hover row all along and `uui_dropdown` had forwarded motion
to it all along; the event never arrived.

Three things the fix had to get right, none of them obvious:

- **A widget the cursor has LEFT still has to hear the move**, or its
  highlight stays lit after the pointer has gone. So motion is delivered
  to every widget, unlike a press, which stops at the first taker.
- **A container that clips its children must not let them light up
  outside itself.** A scroll view lays its rows out past its own edges;
  a row scrolled out of sight is at coordinates the pointer can really
  be over. Skipping the subtree would strand a lit row, and passing the
  real point would light an invisible one — so a clipped subtree the
  cursor is outside of is told a point NO widget can contain
  (`UUI_NOWHERE`), which every widget hit-tests as "not me" and clears
  from. No widget knows about the convention.
- **An open popup gets the real point first**, before any clipping,
  because it is drawn outside its own rect and usually outside its
  container's. That is the same precedence `overlay_active` already gave
  presses and wheels; it is skipped in the walk afterwards, since
  hearing the move twice would light a row and immediately clear it.

## An open popup takes the KEY, and a focused widget's key change is reported like a click

Two gaps found while giving the timezone list type-ahead, both of the
same shape: the keyboard had no equivalent of something the pointer
already had.

**`uui_router_overlay_key()`.** An open dropdown popup covers the window
and is what the user is looking at, so Esc, Enter, the arrows and a
typed letter belong to it — not to whatever held focus before it opened.
Every real toolkit does this. It is the keyboard's half of the
`overlay_active` rule, and it is also what makes typing in a dropdown
work in an app that has no focus ring at all.

**And the app is told.** `uui_focus_key()` changed a focused widget's
value and nobody heard: `on_widget` fired for presses, motions, releases
and wheels, so a control whose value the KEYBOARD changed was silently
dropped by Apply. It now reports `UUI_REASON_KEY` with the same id a
click on that widget reports — looked up by pointer through
`uui_router_id_of()`, because ids belong to the router and a second copy
of them in the focus ring would be a second thing to keep in step. Tab
is excluded: it moved focus and changed no value.

System Settings acts on `UUI_REASON_KEY` as it does on a release, and
deliberately not on `UUI_REASON_MOTION` — the rule it already had is
about not acting on a pointer merely crossing a control, and typing is
not that.

## Type-ahead lives in the listbox, and a repeated letter cycles forever while a prefix expires

A 92-item timezone list is unusable by arrow key. Typing jumps to a
match, as it does in a Windows combobox and a KDE item view, and it
lives in `uui_listbox_key()` so the popup, a standalone listbox and
anything else composing one all gain it from one place.

**The two behaviours are separate, and only one of them expires.** Keys
typed within a second build a PREFIX (`h`, `e` → Helsinki, past Halifax
and Hanoi); the same single letter pressed again CYCLES to the next
match. A pause abandons the prefix — `h`, a long pause, then `e` must
mean "an e", not "he" — but it must not abandon cycling, because `h`
pressed twice a minute apart should still reach the second h. Making the
timeout reset both was the first version, and it is wrong in a way a
test with a slow harness would not have caught: it depends on how fast
the keys arrive.

**It matches what is SHOWN, not what is stored** — "Los Angeles", not
`losangeles` — because the label is the only string the user can see.
The match is a prefix test, which is also what makes it immune to
System Settings appending "   (current)" to the row in effect.

A CLOSED dropdown accepts letters too, changing its value in place. That
is deliberately not the rule the wheel follows: a wheel notch over a
closed dropdown is ignored because the pointer is merely passing over it
and the value would change unseen, whereas a typed letter can only
arrive at the control that has keyboard focus.

## `uui_menubar` kept its hand-routed interface when it gained an ops table

Terminal needed a menu bar and already declared a routed widget (the tab
strip). That combination is a bug the toolkit could not express: the
router runs before an app's own `on_press` (`uapp.c`), so a popup drawn
over the strip commits a menu item AND clicks the tab underneath it.

`uui_widget_ops` already had the mechanism — `overlay_active`, built for
the dropdown, which offers a widget every press before anything is
hit-tested — and `uui_menubar` was the one control in the toolkit that
never declared it. So it got an ops table, and the ordering is now a
property of the design rather than of a guard someone has to remember.

**The obvious next step was to delete the hand-routed calls and convert
Notepad, Files, Imgview and Mines. Three of the four are converted; the
two interfaces are still not redundant.** An app with no routed widgets
— Minesweeper has none, and paints its board itself — gains nothing from
the table.

The argument that kept Notepad out was app-level modality: its file
dialog has to outrank the menu, and it expressed that by simply not
calling into it, where converting looked like it would need the router
to learn a notion of modality nothing else wanted. That turned out to be
wrong, and the reason is worth keeping. The dialog became a routed
`uui_dialog` declared LAST in `desc.widgets`, and modality is then a
property the widget already had: a widget claiming the overlay is
offered every press first, with no hit test, and is drawn after the
others. The app sequences nothing. What looked like a missing router
feature was a widget that had not been written yet.

So the rule is a rule about the APP, not about the widget:
`uapp_desc.widgets` non-empty means use the table. That is stated in
`docs/conventions/INDEX.md`, and it is the kind of thing a future session
would otherwise re-derive by shipping the click-through bug once.

**The commit code is parked rather than returned** because the ops
`release` slot returns "did anything change" and there is nowhere for a
code to travel. `uui_menubar_take_code()` clears on read, so a redraw
cannot replay a command — the alternative, a callback on the struct,
would have been a second reporting mechanism beside `on_widget` for a
widget that already has one.

## A tab strip's selected tab is a light lift, not the page's own colour

The first strip drew every tab as a four-sided box with an accent bar on
top. It read as a row of buttons, because that is what it was.

The replacement tried what Windows Terminal and Konsole do: fill the
selected tab with whatever the PAGE below it is, round its top corners
and drop its bottom edge, so the tab and the page are one shape. It was
built, and it is worth recording why it came back out. **A terminal's
page is black, and this theme's chrome is near-white**, so the selected
tab became a solid black block sitting in a light strip directly under a
light menu bar. The merge is a good effect when the chrome is already
dark — which is the case in every system that does it — and a heavy one
when it is not.

What replaced it is the other standard answer: the selected tab takes
the theme's FIELD colour, rounds its top corners, and carries a 2px
accent bar. VS Code marks a tab this way (`tab.activeBorderTop`).

**Where the accent goes and how dark the resting tabs are were both got
wrong first, and the corrections are the useful part.** The accent
started on the BOTTOM edge, on the reasoning that it is the edge
touching the page — but in a terminal the page is black, so a thin blue
line there has the least contrast of anywhere it could be. It is on the
TOP edge now, against the light chrome. And resting tabs were left the
strip's own colour, which made the selected tab a twenty-unit lift; that
shipped and was reported as hard to tell apart with three tabs open.
Resting tabs took the CONTROL colour next — darker than the ground, so
the strip reads as wells with one tab raised — and the lift was thirty.
It is fifty now: the maintainer asked for darker resting tabs, and they
got a theme token of their own (`tab_rest`) rather than a darkened
control colour, because every colour here is the theme's and a dark
mode needs to set this one independently.

**The tabs pack left at their natural width, and equal shares are the
fallback rather than the rule** (2026-09-02). The first strip shared
the whole width equally, GtkNotebook-style, so one tab stretched across
the window — the maintainer asked for Konsole's shape. The convention's
reason for equal shares was real: a title arrives from the shell
asynchronously, and a tab that resized under a pointer heading for its
close box moves the target. Chrome has the same problem and freezes tab
widths while the pointer is in the strip, relaying out when it leaves;
that is what was built. A count change relays out at once, which is
where this differs from Chrome (whose next close box slides under the
pointer after a close) — a natural-width strip cannot promise that
anyway, and the honest behaviour is the immediate one.

**The lesson generalises past this widget.** Twenty units out of 255
survived a pixel check, a screenshot review and a written claim that it
was enough. What settled it was three tabs open at once, which is the
state the strip exists for and not the state it was looked at in. A
contrast judgement made on two elements does not transfer to six.

**And the fills were not the whole problem.** A terminal's tabs report
their shell's directory, so every tab in the same place carries the
SAME label — three tabs reading `/` are indistinguishable however they
are shaded. `uui_tabs.numbered` prefixes `1: `, `2: ` past one tab
(Konsole's `%n: %d`, iTerm2's), which fixes identity and count together.
The widget draws it rather than the caller baking it into a label,
because a label is not owned and a shell rewrites its own
asynchronously.

**The Terminal no longer numbers its tabs** (2026-10-02, the
maintainer's call in the one-bar redesign). The cost is the one above:
two tabs in the same directory read alike again. `numbered` stays in the
widget for a strip that wants it.

**Every colour is the theme's, which is what the page-colour version
could not be.** `page_bg` had to be supplied by the caller, because the
widget cannot know what an app paints below it — so a dark mode would
have moved the strip and left that one fill behind. With the fill coming
from `utheme_current()`, swapping the palette moves the whole strip.

**The baseline is drawn under every tab and broken by the selected tab's
accent.** Computing where to break it would be a second piece of
arithmetic that has to agree with the fill to the pixel, which is the
shape of the close-box bug this widget's own comments warn about.

## A focus indicator is one helper in the theme's accent, drawn by the widget

Every widget that accepts keyboard focus draws a 1px ring through
`uui_focus_ring()` (`userland/libs/ui/uui_primitives.c`) in `UTHEME_ACCENT`.
Three alternatives were real and two were rejected.

**Why the accent rather than a wash of the control's own colour.** The
four widgets that had an indicator before this all derived it as
`uui_state_bg(fg, UUI_STATE_HOVER)` -- the same 22/255 shift the hover
state uses. That is defensible in isolation and wrong as a system:
focus and hover answer different questions ("where will my typing go"
against "what is under the pointer"), and a shared visual vocabulary
makes neither legible. `utheme.h` has named `accent` as the
`selection / highlight / focus / checkmark` role since it was written
and nothing had ever used it for focus. GTK, Qt and Win32 all draw
focus in the accent, and the File Manager had independently arrived at
`UTHEME_ACCENT` for its active-pane outline -- a second caller for the
same visual meaning, reached without coordination.

The cost is explicit: an accent ring does not follow a control's own
colour the way a derived wash does, so a widget on a background close
to the accent gets a weak indicator. Accepted, because there is one
palette and the accent is chosen to contrast with the surfaces in it.

**Why the widget passes the rect rather than the focus manager drawing
it.** `uui_focus` knows which item is current and every ops table
carries `bounds`, so one rectangle drawn there would have covered every
widget including any added later, with no per-widget code at all. It
was rejected because a rectangle round the whole widget is wrong for
exactly the widgets that needed this most: a table or a sidebar is a
list of rows and the keyboard's cursor is ON A ROW, so a box round a
300px table says "somewhere in here". The helper takes a rect for that
reason, and each widget passes the shape it knows -- the row for a
list, the thumb for a slider, the whole control for a spinbox (whose
Up/Down keys belong to the steppers, not to the field it embeds).

**Why a row widget falls back to ringing the box.** A list can hold
focus with nothing selected, or with the selection scrolled out of
view. Drawing nothing in that case would reintroduce the original
defect -- an indicator that disappears is not one -- so the ring goes
round the widget instead, which is still true and still findable.

**And why `uui_listbox` got one despite having declined.** Its ops
table carried a comment saying a listbox has no focused state of its
own because "selection is already visible". That is the argument this
change exists to reject: a selected row looks identical whether or not
the list is the control answering the arrow keys, so two lists side by
side say nothing about which one is listening. Windows greys an
unfocused ListView's selection and GTK dims it for the same reason.

See `docs/conventions/INDEX.md` for the rule, and
`tools/hostchecks/uitest/focusring_uitest.c` for the assertion -- each widget checked both
ways, because a one-sided check passes on a control that rings itself
unconditionally.

## The icons view is a MODE of uui_fileview, not a new widget

`UUI_FILEVIEW_ICONS` joins `LIST` and `DETAILS` on the same widget,
even though it is the first mode that cannot forward to `uui_table` --
the grid draws, hit-tests, scrolls and moves the keyboard itself. A
separate `uui_iconview` widget was the obvious alternative and was
rejected.

**Why one widget.** The hard-won state is not the drawing: it is the
row model (the synthetic `..`, the caller-owned entries), the mark
bitmap and its clear-on-reload rule, the sort order, and a dozen path
accessors that apps and four test tools already speak. A second widget
would either duplicate all of it or grow a shared "directory model"
layer that only these two widgets would ever use. Win32 made the same
call: LVS_ICON is a STYLE of one ListView, not a sibling control, and
switching styles there keeps the selection for the same reason it does
here. The seam was already in place -- `uui_fileview_set_mode()`
existed, and every input path dispatches on the mode in one place.

**What stays the table's even in icons mode.** The selection
(`table.selected`), the marks, the sort permutation (the grid displays
`uui_table_source_row()` order, so directories still lead), and even
type-ahead -- a letter goes through `uui_table_key()` and only the
reveal is the grid's. Switching modes therefore never loses state, and
switching back finds the header sort untouched.

**The rubber band's selection IS the marks.** The sweep could have had
its own selection set beside the marks (the desktop's band has one),
but a file manager already has exactly one "set of files the next
operation acts on" and two would need a precedence rule no user could
predict. So every band motion applies toggle-to-match onto the marks,
and `rb_end()`'s plain-click-clears rule becomes "click empty space to
unmark everything" for free. The cost: a timed reload clears marks
mid-sweep, so the app skips its generation poll while
`uui_fileview_band_active()` -- the same interlock the desktop's
`desktop_drag_active()` encodes.

## uui_tree stays static -- a lazy tree is the app's rebuild

The File Manager's folder column needed a tree whose directories load
on expand. The obvious extension -- give `uui_tree` a
populate-children callback and let it splice nodes into its own model
-- was rejected; instead a node can DECLARE its parenthood
(`UUI_TREE_CLOSED`/`UUI_TREE_OPEN` in `uui_tree_node.kind`), and an
expander click on a declared node reports through
`uui_tree_set_on_toggle()` and changes nothing. The app relists,
rebuilds its flat array, and hands it back with
`uui_tree_set_nodes_keep()`.

**Why the widget cannot own the loading.** Toykit widgets own no
memory and do no I/O -- the nodes are a caller-owned flat array
precisely so there is no allocator and no teardown, and a widget that
lists directories has crossed into being an app. GtkTreeView splits at
the same joint (test-expand-row asks, the MODEL loads, row-expanded
reports); this is that split with the model layer left out, because
one caller does not buy a model abstraction.

**Why kind is per-node rather than a widget-level "lazy" flag.** A
declared parent is the only honest way to draw an expander on a node
whose children are absent from the array -- derivation from the depth
run cannot see them. With the app owning the open set, the widget's
collapse bitmap goes unused in a lazy tree, which is also what frees a
lazy tree from `UUI_TREE_MAX_NODES` (the cap bounds the bitmap, and
only `UUI_TREE_AUTO` nodes use it).

**The open set is keyed by PATH, ids are slots.** A rebuild renumbers
every node, so the app remembers what is open (and what was selected)
by path and re-selects after `set_nodes_keep()`. The widget keeps only
the scroll position across the swap -- dropping it flung the view back
to the root on every expand, which is why `set_nodes_keep()` exists
rather than apps poking `t->top`.

## The toolbar asks the menu bar's own item_flags, and tooltips ride the tick

`uui_toolbar` has no checked/enabled state of its own: an item carries
the CODE its menu item commits, and the widget asks the same
`item_flags(int code)` callback `uui_menubar` does. The alternative --
per-item state setters, Win32's TB_CHECKBUTTON -- was rejected because
it is exactly the two-sources drift the menu bar's own "state is asked
for, not stored" rule exists to prevent: a View toggle would have a
menu tick and a toolbar latch that some code path forgets to move
together. Qt solved this by making both controls host one QAction;
with no action object here, one callback keyed by code is the same
guarantee. The File Manager passes literally the same function to
both.

**Tooltips ride the app's tick.** A tooltip appears a moment after the
pointer STOPS, and no input event announces "time passed" -- something
must re-evaluate on a cadence, and a Toykit widget cannot repaint its
window. Rather than give the toolkit a timer service for one feature,
`uui_toolbar_tick()` is called from the app's existing `on_tick` and
returns "repaint needed". The stated cost: tooltip latency is the
app's tick granularity (the File Manager's 500ms tick puts a tip at
0.5-1s), and an app with no tick gets no tooltips -- its buttons still
work, so the degradation is the feature, not the control.

## uui_scale is continuous; uui_slider is a discrete enum

Two value controls, and the split is GTK's: `GtkScale` is a number on a
range, and a widget for an ordered enum is a different control. It was
forced by the Audio Player needing a position bar and a volume control
and finding nothing in Toykit that fitted -- `uui_slider`'s value is an
INDEX into a caller's option array and it draws a tick per stop, which
is exactly wrong for a three-minute song, and `uui_meter` is a reading
with no `hit` at all.

**Two real callers in the change that added it**, which is this
project's bar for an abstraction rather than a plausible third one
later; the future volume-mixer UI and a copy-progress bar are the ones
after that.

**It carries no label**, unlike `uui_slider`, which draws the selected
option's name. A scale's readout is text the app already knows how to
format ("1:23 / 3:45", "60%") and where it belongs differs per app, so
it goes in a `uui_label` beside. That also sidesteps the trap
`uui_meter` documents: a widget whose height depends on which strings
happen to be set changes size as its value changes.

**Dragging reports every motion, and the app chooses what that means.**
Volume acts on `UUI_REASON_MOTION` and follows the thumb live; a seek
acts on `UUI_REASON_RELEASE`, because re-seeking a decoder per pixel is
work nobody asked for. A control that only reported the release could
not do the first, and one that only reported motion would make the seek
bar thrash -- so the widget reports both and stays out of it.

A click anywhere on the track JUMPS there rather than paging towards it.
That is what every scale outside a Win32 trackbar does, and paging needs
a second concept (the page size) to mean anything.

**A DRAG NEEDS THE BUTTON STILL DOWN, AND THE POINTER GRAB IS NOT THAT
FACT.** A widget holds the grab from its press to its release, so
"`dragging` is set" only means the press was ours -- a motion can arrive
inside that window with nothing held, and a handler that treats it as a
drag moves the value to wherever the pointer is. It cost a real check:
a click on the right of a volume scale set it to 100 on the press and a
button-up motion dragged it back to 0 before the release arrived, so
every click after the first read as 0 and the geometry looked wrong.
The fix is one mask test -- `uui_button` had consulted `buttons` all
along, for exactly this. `uui_slider` had the identical shape and was
fixed in the same change, unprompted by any failure: nothing drives a
settings slider that way, which is why it survived.

## A splitter owns a FRACTION, and the size it decides is pinned on the layout ITEM

`uui_splitter` could have owned a pixel column. It owns per mille of the
travel instead, and the app supplies the track on every layout pass.

The pixel version is simpler and wrong in a way that only shows up
later: a divider dragged in a 700-pixel window and then reopened
maximised leaves one side at the width it had when the window was small,
and the same value means something different after a font-size change or
on a different screen. Qt's `QSplitter` stores absolute sizes and then
spends `setStretchFactor` and a resize handler putting the proportion
back; a fraction is that behaviour with nothing to remember. It also
makes persistence trivial -- the number written to `~/.config/files.conf` is
the number the widget holds.

**The drag is a DELTA from the press, never the pointer's absolute
position.** That is what lets one widget serve File Manager's
hand-computed rects and System Settings' `uui_layout` row: the layout
inserts a gap on each side of the band, so an absolute mapping from
pointer to fraction would be off by one gap in one of the two callers
and correct in the other -- the shape of bug that gets blamed on the
app. A delta is immune to every offset between the track's origin and
where the band actually ended up.

**The size goes on `uui_item.main_size`, not on the widget beside it.**
A divider's whole job is to own a size the widget next to it would
otherwise choose, and there were two ways to say that: a `set_width()`
on `uui_sidebar` -- then on `uui_tree`, then on `uui_listbox`, once per
widget type that ever sits beside a divider -- or one field on the thing
a container already consults. CSS calls it `flex-basis` and QSplitter
calls it `setSizes()`, and both put it on the CONTAINER's view of the
child for the same reason.

The cost, paid immediately: `struct uui_item` is initialised
POSITIONALLY by six apps, so the field had to go last, and adding it
mid-struct silently renumbered every one of them into setting the wrong
member. The compiler's only complaint was
`-Wmissing-field-initializers`, which is not the error that deserves.
Those arrays are designated-initialiser now, which is the actual fix --
the next field added to `uui_item` will not have to be careful.

## One Markdown parser, two renderers

`/bin/doc` renders this repository's own `docs/commands/*.md` to a
terminal, and Notepad now renders them to a window. Those are two very
different jobs -- one wraps at a column count and emits SGR, the other
wraps at a pixel width and picks font faces -- and the obvious way to
get the second was to write a small Markdown parser inside the widget.

That would have been two answers to "what does `**` mean here", in
documents nobody would think to open both ways. So `base/umd.h` gained
two entry points instead: `umd_classify()` says what KIND a line is with
its marker already removed, and `umd_inline_walk()` walks `code`,
**bold**, `[text](link)`, the one backslash escape and the
transliteration, reporting styled CHARACTERS. The text renderer became
its first caller and the widget its second; `tools/hostchecks/umd_hostcheck.py`
renders all 110 pages at three widths and came out byte-identical across
the refactor, which is what made it safe to do at all.

**What deliberately did NOT move is the line breaking.** Where a line
breaks is a property of the renderer's medium -- umd's is columns and
the widget's is pixels -- so each keeps its own, and what they share is
only the parsing. Putting the wrap in umd would have meant a medium
parameter threaded through a function that has no business knowing about
fonts.

**The widget scrolls in pixels, and `utext` scrolls in lines.** That is
not an inconsistency: `utext` is a grid where every row is one character
cell, and a document is not -- a heading, a rule and a code block are
three different heights, so there is no line unit to count. It also
means one walk has to both measure and draw, since two walks would be
two ideas of how tall a heading is and the scrollbar would disagree with
the page.

## Marked rows wear the selection colour, and the cursor row is the focus ring

The File Manager's marks (Insert/Space, a rubber band, Ctrl-click) were
drawn in a warm yellow, chosen so a mark and the selection could never
be confused: the selection is where the KEYS are, a mark is what an
operation will act on, and one colour for both seemed to hide the
first. Explorer, Dolphin, Nautilus and the Finder all disagree, and
they are right: a multi-selection is ONE selection with several rows,
and a second highlight colour makes the user learn a distinction the
operations do not make -- F5 copies the marked set OR the cursor row,
never both. So `uui_fileview.mark_bg` is the table's `sel_bg` now.

What the yellow was doing -- saying which row the keys are on -- is the
FOCUS RING's job, and the manager sets `table.focused` on its active
pane so the cursor row carries one. The inactive pane's selection has no
ring, which is also what every desktop does. The one thing a second
colour could still do, and this deliberately does not, is show marks in
a pane that is not active more loudly than its stale cursor; the
outline on the active pane already answers "which pane".

## Drag-and-drop is a toolkit session, not File Manager code, and the move-or-copy bit is the router's

The File Manager needed a file dragged between its panes and onto its
folder tree (2026-09-10). The router's pointer GRAB was the obstacle:
whichever widget consumes a press gets every motion and the release,
so the other pane and the tree were never offered anything. Two ways to
get past it.

**Track the drag in files.c** from the raw `on_motion`/`on_release`
the app still receives, with its own `pane_at()`. Smaller, and a
one-off: the tree widget could not be a target without the app
hit-testing rows on its behalf, and the next app wanting a drop
(Notepad, a file onto its window) would write the same thing again.

**A session in `uui_route.c`** -- the grab holder is asked once, past a
threshold, whether this press is a drag; if so the router hands motion
to the widget under the pointer as `drag_over` and the release as
`drop`, and names the target to the app. Qt (QDrag, dragEnterEvent/
dropEvent) and GTK (drag-motion, drag-drop) both put this in the
toolkit, and Wayland's `wl_data_device` is the same seam one level up.
Chosen: it costs one walk the router already had (`cursor_item()`'s),
and the fileview and tree each implement a target in a dozen lines.

**Move by default, copy with Ctrl, decided by the router.** Explorer
moves within a volume and copies across with Ctrl forcing a copy;
Dolphin asks Copy/Move/Link with a menu on every drop. SaunaOS has one
volume, so Explorer's within-volume case is the only case, and a
question on every drop would be the menu for a choice with one answer.
The bit lives on the payload (`d->copy`) and is set by the ROUTER from
the modifiers, not by the source or the target, so the ghost's "+" and
the drop's verb cannot disagree. A target that wants Dolphin's menu can
still open one from its `drop`.

**No drag cursor.** The cursor theme has five shapes and none of them
is a grabbing hand; adding one is a theme change on every machine for
a hint the ghost already gives. The ghost (icon, label, "+") is drawn
by the source after every overlay. Revisit if a second drag kind
arrives that has no natural ghost.

**Between windows is deliberately not here.** The pointer leaves the
source client's surface, so the compositor must carry a payload the
target learns of before the release -- the clipboard's typed formats
are the vocabulary for that, and it is a roadmap item, not a toolkit
extension.

## A file chooser is a window of its own, and the toolkit grew a second toplevel to give it one

Notepad's Open/Save was a `uui_dialog` with a `uui_fileview` body --
a modal drawn inside Notepad's own window. That is the right shape for a
question ("Save changes?") and the wrong one for browsing a filesystem:
in a small window there is nowhere to put a listing. Image Viewer and
Audio Player each said so in their own top-of-file comments, and each
answered it by NOT having a chooser at all -- a sidebar pinned to one
directory (`set_navigable(0)`), which meant neither app could ever leave
the folder it was launched in. Three apps, three different amounts of
"cannot open a file".

What real systems do: Win32's `GetOpenFileName`/`IFileOpenDialog`, Qt's
`QFileDialog` and `GtkFileChooserDialog` are all IN-PROCESS -- a real
top-level window created by shared toolkit code in the calling app, and
modal to its owner. The out-of-process chooser (`xdg-desktop-portal` on
KDE and GNOME, macOS's `openAndSavePanelService`) exists for
SANDBOXING: the app cannot read the filesystem, so the portal reads it
and hands back one file. SaunaOS has no such boundary, so copying the
portal would be copying the size rather than the shape -- and it would
need an IPC to return the path plus a modality the compositor could not
express anyway.

So the chooser is in-process and the missing piece was a second
toplevel. `uapp` said "one process, one TOPLEVEL -- plus its popups",
and the popups already had everything expensive: a surface per slot,
buffers, presents, input routed by slot. What a dialog adds over a popup
is chrome, a place in the stack under its owner, and modality -- none of
which a popup may have, since a popup is dismissed by the first press
outside it and a filename half typed must not vanish on a stray click.
Hence a third surface kind (`WIN_REQ_DIALOG`) rather than a flag on the
second, and `uapp_window_open()` beside `uapp_run()`.

Three consequences worth stating, because each one is a trap:

**`bring_to_front()` keeps its contract.** Raising a window's dialogs
inside it is the obvious implementation and it is wrong: four call sites
in `wm_input.c` read `window_count - 1` immediately afterwards to start
a drag or a resize, so the owner's title bar armed a drag and the thing
dragged was the DIALOG. `raise_with_dialogs()` is the carrying version,
and only the taskbar needs it -- everywhere else the modal block gets
there first.

**Modality is a press redirect, not a disabled window.** Win32 disables
the owner HWND; here `wm_dialog_blocker()` is asked at the top of the
window walk in `wm_handle_left_click()` and the dialog is raised
instead. One place, so the title bar, the resize grip and the content
are all covered by the same answer -- and a window that could be dragged
away from its own modal is how the two end up on opposite sides of the
screen with nothing to say they are related.

**The layout log's dedupe is per surface.** It held one previous block,
compared per frame; a toplevel and a dialog reporting alternately never
match, so the dedupe would have been off exactly when two windows were
open. Two slots, indexed by "toplevel" and "a dialog".

**Modality is three doors, and the first version blocked one.** A press
on the owner was redirected, and that looked complete -- until the
question "can I still click Notepad's menus?" was actually asked. The
SECONDARY click had its own window walk with no check in it, so the
app's context menu was still live; and MOTION still reached the owner,
so its menu bar highlighted under the cursor while refusing every click,
which is a control advertising itself as usable. Win32 gets all three
from disabling the owner HWND. Here each is a `wm_dialog_blocker()`
call, and the lesson is that "modal" is a property of every input path,
not of the one you happened to test.

**And a directory has to pass the filter whatever the app says.** Each
of the three apps' filters answers "is this a file I can open", so each
says no to a folder -- correct for the sidebars they were written for,
and fatal in a chooser, where it lists an empty root with no way out.
The chooser gates the app's filter rather than asking every caller to
remember; the bug shipped and twenty-two green checks missed it, because
every one of them reached its directory by a Places row or a typed path
instead of by walking one.

The WM's own picker was deleted in the same change. It had been
unreachable since the apps moved to ring 3 -- 531 lines that nothing
called, plus fifteen live `!file_picker_open` guards threaded through
`wm.c`, `wm_render.c` and `wm_overlay.c` for a flag that was always 0.

**It manages files too, Windows' way (2026-10-14).** Windows' common
dialog has New folder on its bar and Rename and Delete on right-click
plus F2/Del; GTK4 and KDE's QFileDialog have the same three. Without
them, Save As could only write into a folder that already existed, and
a misnamed download meant leaving the app for the File Manager. The
alternative was New folder alone, on the argument that nothing should
be deleted by accident inside a Save dialog. It was declined, because a
delete here goes to the Recycle Bin with Undo on a strip under the
listing. Only Shift+Del, or a place with no bin, deletes for good, and
both ask first, with Cancel as the default. A delete takes the marked
set when there is one, and one Undo brings it all back. Back and Forward
(the bar, Alt+Left/Right, the mouse's thumb buttons) step through
`base/unavhist.h`, the File Manager's per-pane history moved into the
toolkit so both keep one shape. There is no Properties row:
Windows' opens Explorer's sheet, and SaunaOS has no shared Properties
window to open. Two toolkit pieces made it possible.
`uapp_window_desc.on_secondary` gives a toolkit window the right-click
an app's `on_press` already had. And while the menu is open the focus
ring is PARKED, because a window hands the key to its focused widget
before `on_key` sees it: Enter would otherwise open the file under the
menu.

## A widget resolves its colours when it draws, not when it is built

Every widget's `_init()` filled its colour fields with `ugfx_rgb()`
literals, and those literals were -- almost always -- exactly the
default palette. That looks harmless and is the reason a theme change
could not work: an app builds its widgets once, at open, so a palette
swapped afterwards would reach nothing that already existed. The
`utheme` object had shipped, `UTHEME_*` were already live reads of it,
and the widgets were still holding a private copy of its defaults taken
at construction time.

The fix is a sentinel rather than a constructor argument.
`UUI_COLOR_UNSET` (0xFF000000, outside the 24-bit range `ugfx_rgb()`
produces, so no real colour collides) means "no opinion"; `UUI_COLOR(v,
UTHEME_ROLE)` at the draw resolves it. An app that sets a colour still
wins, because any other value is not the sentinel -- which is what kept
this from being an audit of every app as well as every widget.

GTK and Qt both resolve a style at paint, for exactly this reason: a
`QPalette` is consulted by `QStyle::drawControl`, not copied into the
widget at construction. The alternative shape -- broadcast a theme
change and have every widget rebuild -- is what `WIN_EV_FONT` does for
metrics, and it is the wrong tool here: metrics change the LAYOUT, so a
client has to re-run it anyway, while a colour changes only what the
next frame paints.

**Converting a literal is only safe when it equals a role exactly.**
Nine of the table's colours, four of the textbox's and three of the menu
bar's did, and those are converted with the rendering provably
unchanged under the default theme. Five did not -- a table header's ink
at (40,40,40) against `text` at (20,20,20), the menu bar's bar and popup
grounds, its accel and disabled greys -- and mapping them to the nearest
role would have silently restyled every menu and every table header in
the same commit that claimed to change nothing. They stay literals, and
`docs/roadmap/roadmap.md` says so.

**The palette gained three roles rather than reusing one.** `outline`
(150,155,165) appeared by hand in eight widgets and `selection_bg`
(205,220,240) in six, and neither is what it would otherwise have been
folded into: `border` (60,60,60) frames a window and is nearly black,
while `accent` is the saturated selection colour a focus ring uses. A
`separator` followed for a table's grid lines. Qt keeps the same
distinctions (WindowText against Mid/Dark, Highlight against Window),
and a dark mode is where collapsing them would show -- the three greys
move by different amounts, and a wash under dark text has to become a
wash under light text without becoming the accent.

## A nested layout takes no margin, because margins compound

`uui_layout_margin()` read anything `<= 0` as "the font-derived
default", which is right for the layout that fills a window and wrong
for every layout inside one: System Settings nests three deep and paid
three character cells, 28 px before the sidebar and another 14 inside
the page, on a window whose page area was then too short for its own
content.

**Qt and GTK both put the padding at the window and none at each nesting
level** -- a Qt sub-layout's contents margins are zero, a GtkBox has no
padding of its own -- and that is the rule now: a layout laid out as a
CHILD contributes no margin unless it names one. An explicit `margin`
still wins, so a container that genuinely wants inner padding asks.

The flag is latched by the OPS TABLE, in `natural_size` as well as
`set_geometry`, because being asked either question through the ops
table is exactly what "somebody else is placing me" means -- and the
measurement happens first, so latching only in `set_geometry` would
measure one frame against a margin the layout then did not use. That
also covers a layout nested in a scroll view or a file dialog, not just
one nested in another layout.

The `margin = 1` idiom this replaces -- one pixel, meaning "not the
default" -- was a workaround for the same problem and is no longer
needed.

## The scroll view drives its scrollbar in pixels, not rows

`uui_scrollbar`'s maths is a pure ratio: the thumb is `h * visible /
total` tall and sits at `track_range * off / max_scroll`. Any consistent
unit works -- and rows were not consistent. The scroll view rounded
`total` UP (to keep the last partial row reachable), `visible` DOWN, and
the offset DOWN again, so a view scrolled fully to the top reported an
offset SHORT of the bar's own maximum and the thumb was drawn several
pixels below the track. The bottom was exact, which is why it read as
"the scrollbar will not go all the way up" rather than as a rounding
bug.

All three call sites -- draw, hit and drag -- agreed with each other,
which is why nothing misbehaved on a click: the thumb was in the place
the hit test also believed. Only the eye disagreed.

Pixels fix both ends exactly and make a thumb drag smooth instead of
snapping to a row. The three numbers come from one function (`sb_units`)
for the reason the bar's own geometry is shared: three callers deriving
the same three values separately is how they come to disagree.

## A modal owns the pointer's SHAPE too, and the toolkit resolves that rather than each app

**WITHDRAWN 2026-09-16, AND KEPT BECAUSE THE REASONING IS STILL RIGHT.**
The change this describes crash-looped `toywm` on the bare-metal laptop
with a general protection fault, cleanly A/B/A: good on the build
before it, crash-looping with it, good again with the three files backed
out. It never misbehaved in QEMU, where seven suites ran over it. The
MECHANISM IS NOT ESTABLISHED -- see `docs/roadmap/bugs.md` -- so what follows is
the design to attempt again, not what the tree does today.

Making a dialog modal happened in three separate pieces, and the gap
between them is the interesting part. The click came first (the scrim
answers `hit`, so nothing behind it can be reached). The keyboard came
with it (`uui_dialog`'s `key` op returns 1 for every key). The CURSOR
was never wired, so an I-beam belonging to a text field nobody could
click sat over a modal whose entire purpose is that the app underneath
is untouchable.

The obvious fix is a predicate each app consults before naming its
cursor. It does not work, and the Terminal is why: it names the I-beam
ONCE in `on_open` -- the whole grid is text, as xterm does -- and has no
`on_motion` at all, so a predicate it is supposed to consult would never
be consulted. Any rule an app has to remember is a rule the app without
a motion handler cannot obey.

So it is resolved in the toolkit, in two halves. `uui_router_cursor()`
STOPS at an active overlay rather than falling through to the widgets
behind it -- the same precedence the press and the key already follow,
which is the rule this was missing rather than a new one. And `uapp`
keeps what the app ASKED FOR separate from what the compositor was
TOLD, resolving the two every frame that repaints. Per frame rather than
per motion, because a modal opening changes the right answer without
moving the pointer.

`WIN_CURSOR_WAIT` is exempt, and that exemption is not a special case so
much as a different kind of thing: a busy cursor is an OVERRIDE, not a
property of what the pointer happens to be over. Qt draws the same line
between `QApplication::setOverrideCursor()` and a widget's own cursor.
An app that starts a long operation behind its own dialog still has to
be able to say so.

What this buys is that Notepad was fixed without notepad.c changing, and
that the next app to draw its own region gets it right for free.

The Terminal is NOT evidence for that, and the measurement is worth
recording because the reasoning above invites the opposite claim: its
I-beam is already gone before any modal appears. `uapp` sets the cursor
from `uui_router_cursor()` on every motion, nothing claims a cursor over
the grid, so the first pointer movement inside the window replaces the
shape `on_open` asked for with the arrow. Measured with
`tools/dev/predates.py` at HEAD and after this change: the I-beam is absent
in both, so it is a pre-existing bug (`docs/roadmap/bugs.md`) rather than
anything this touched -- and it is why the Terminal could not be used to
demonstrate the fix.

## Smooth scrolling is a displacement that eases to zero, not an animated position

Every scrolling widget glides ~150 ms after a wheel notch, a trough
click or a key that moves the view, through one helper
(`ui/uui_scrollanim.h`) over one tween (`base/utween.h`). The widget's
own position -- `uui_table.top`, `uui_scrollview.offset`,
`utext.scroll_offset`, the icon grid's pixel offset -- still JUMPS to
its destination exactly as it did before; what changes is that the draw
adds a displacement to every content y, starting at "where the content
was" and easing to zero, and folds the same displacement into a
pixel-unit scrollbar so the thumb moves with the rows.

**Why not animate the position.** The obvious design tweens `top`
itself, which means every row widget switching to a pixel position with
a sub-row remainder, and every reader of the position -- `fm_view`'s
layout report, System Settings' sidebar log, UI Demo's status line,
every test that asserts a `top` or an `offset` -- learning about the
motion. A displacement touches the draw and nothing else: hit-tests
subtract it, the bar folds it in, and everything that asked "where is
the view" keeps getting the answer it always got. Qt's item views
animate a per-item scroll the same way (the scroll position is items,
the motion is pixels), and Explorer's list view scrolls by item with a
pixel glide over it.

**Why the widget arms it rather than the helper detecting a change.** A
position changes for reasons that are not the user scrolling: a
directory reload that shortens the list, a resize that re-clamps, a
selection restored by name. Gliding those reads as the content lurching
of its own accord. So the wheel, the trough and the keys say "the next
change is a scroll" and anything else draws where the position says,
at once. A thumb drag cancels outright: gui-guidelines rule 2 is that
the thumb follows the cursor 1:1, and an eased thumb under a held
button feels like a loose control.

**Why the tween takes its clock as an argument.** `utween.c` compiles
with a host gcc for `tools/hostchecks/utween_hostcheck.py`, which is what caught a
rounding overshoot (100 -> 0 visited -1 for a frame) before any guest
ran it. The same property lets the window manager use it later without
a second copy -- the roadmap had held the helper back until a second
real caller existed, and this is it.

**Why the frames come from a request flag, not a timer.** Toykit draws
on events and blocks; an animation has none. A widget still moving asks
for one more frame from its draw (`uui_anim_request()`), and uapp's
pump waits one frame instead of its long park while one is pending. So
a process wakes at ~60 Hz only while something moves and sleeps as
before otherwise, with nothing to register or unregister -- a widget
destroyed mid-glide leaves no dangling entry. A TWS timer would have
been a round trip per frame to say "yes, again".

**Why a registry setting.** `desktop.smooth_scroll` is read at each
`arm()`. Smooth scrolling is toolkit-wide, so it is the SYSTEM's knob
and not an app's (`docs/conventions/gui-desktop.md`, "AN APP'S OWN PREFERENCES
ARE THE APP'S"); Windows and GNOME expose the same switch as "animation
effects", macOS as "reduce motion". It lives on a new Appearance >
Effects page, where the window effects' toggles will join it.

**Why `utext` gates it behind `animate`.** `/bin/edit` draws once per
keystroke through the same text buffer; with the glide on there, a
displaced frame would sit until the next key. `uui_textview` and
Notepad turn it on because Toykit redraws them per frame.

## A gallery's pictures are the caller's painter, and Preview= is read by the client

Chosen from mockups (2026-10-01) over a preview strip under the dropdown
and previews inside it: the cursor theme is a GALLERY of cards, each
showing five of the theme's shapes on a half-light, half-dark tile --
KDE's Cursors page, Windows 11's Themes grid. Built as `uui_gallery`, a
reusable widget, with the wallpaper picker on the roadmap as its second
caller.

**The picture is a callback (`draw_tile`), not a list of images.** What
a choice looks like is the caller's knowledge, and an image list would
make every caller render and own bitmaps at a size only the widget
knows; a painter is handed the tile's rect and draws into it, clipped.
The widget stays a radio group with cards -- selection, hover, keys,
commit on release -- and nothing else.

**`Preview=` is a word in the setting's text file that the CLIENT reads
(`uschema_text_word()`), not a field in `struct setting_msg`.** `Widget=`
crosses the ABI because every client must at least fall back on it; a
painter's name means something only to a client that has that painter,
and widening an ABI struct for one presentation word is the cost
without the reason. An unknown word draws cards with no picture -- the
setting still works.

**The shape format moved into `userland/libs/media/ucursor.c`.** Settings must
draw a theme without being the compositor, and a second copy of the
parser would drift from the one that decides what the pointer looks like.
The WM keeps the live theme, the settings, and its own file reads (whose
comment explains why it reads into its own buffer).

## Commands and widget changes are two callbacks, and a hover is not an event

`uapp` used to tell an app about everything through one callback,
`on_widget(id, reason)`: a list's selection moving, a slider dragged,
and a button pressed, dragged off and released -- three or four calls
per click, each carrying the item's id. Every app had to filter the
reason, and the ones that did not acted several times a click or on a
hover (Task Manager's four SIGSTOPs, a Settings dialog closing on the
hover that opened it). And because a dialog button's id WAS its command,
ids and command codes shared one number space: Crash Reports' table had
id 1, its Open command was 1, and every row the pointer crossed opened a
Notepad -- thirty-six on the bare-metal laptop, until the process table
was full.

**What real toolkits do.** Win32 has exactly the old shape --
`WM_COMMAND` carries a control id and a notification code -- and its
known failure is the same collision, fended off by convention (separate
`IDC_` and `IDM_` ranges) and by resource compilers warning on duplicate
ids. Qt and GTK avoid it by design: `clicked()` and `currentRowChanged()`
are different signals, and an item view emits nothing for a hover unless
`setMouseTracking(true)` asked it to (`entered()`).

**SaunaOS takes Qt's shape inside the one-callback-per-kind design it
already had.** A lone button's commit is `on_action(code)` -- the
callback a `uui_button_group` already used -- and nothing else about a
button reaches the app; `on_widget` carries value changes only. MOTION
reaches it only with a button held, or for an item flagged
`UUI_TRACK_HOVER`. And Win32's lesson is kept as a hard rule: `uapp`
looks up the item behind an id to route it, so a duplicate id -- or a
button with no `on_action` -- is refused at startup with a `uapp: BUG`
line rather than misrouted later.

**Why not a callback pointer per widget**, which is GTK's literal shape:
`uapp.h` deliberately keeps one switch per app rather than a function
pointer stapled to every widget struct, and the collision is fixed by
separating the KINDS of event, not by giving each widget its own door.
`tools/tests/gui/hover_sweep_test.py` is the standing check: it hovers every
widget of every Start-menu app and fails if anything appears.

## Undo is a log of operations in the shared edit core, and dirty is a position in it

Notepad had no undo, and neither did any text field. The obvious place
for one is the app -- Notepad keeping snapshots of its buffer -- and
that is wrong twice. A snapshot per step is the kernel line editor's
shape (`klineedit.c`, a 256-byte line) and costs a copy of a 4 MB
document per keystroke; and an app-level undo leaves every other field
on the desktop without one. GtkTextBuffer, QTextDocument and Scintilla
all keep the history WITH THE TEXT.

So `ui/uui_undo` is a log of operations -- "inserted these bytes at P",
"erased these bytes from P" -- in caller-owned storage, recorded by
`uui_edit`, the core every editable widget already shares. Undo applies
the inverse; redo applies the record. Typing coalesces into words,
Backspace runs into one step, and anything bracketed (a paste over a
selection, typing over one) is one step. A full history drops its
OLDEST steps whole rather than refusing new ones, which is what every
editor does.

**Dirty is the history's position, not a flag.** A flag set by every
edit cannot be cleared by undoing them all, which is the first thing a
person tries after an accidental keystroke; Kate, VS Code and Windows 11
Notepad all go clean again when you undo back to the save.
`uui_undo_mark_clean()` records the position at a save and
`uui_undo_is_clean()` compares it; an edit made after undoing past it
makes clean unreachable until the next save.

## An app's Options window is a dialog of pages, applied on OK

Notepad's options were mocked up both ways (2026-10-04): a dialog of
pages over Defaults / OK / Cancel, the shape Terminal and File Manager
Options already had (Dolphin's and Kate's Configure dialogs), and a
page inside the window applying each change at once (Windows 11
Notepad, GNOME Text Editor's preferences). The dialog won on
consistency: three apps whose Options behave alike read as one system,
and OK/Cancel lets a person try a combination and back out of all of it.
It is `ui/uui_prefs.h` now -- the window, the pages, the rows, the focus
ring and the buttons -- with the controls and the config left to the
app, so the next Options window is a table of rows rather than a fourth
copy of the dialog. Two rules came with it: **an option changed from a
menu is the same option** (Notepad's View toggles write the same keys
the window does, as Windows Notepad's Word wrap is remembered), and
**what a program KEEPS is not an option** -- the recent list and the
tabs to reopen live in `~/.local/state/notepad/`, the options in `/etc`, the
FHS's split between state and configuration.

**Declared, not copied (2026-10-07).** Moving onto the shared window left
each app writing the same cycle by hand -- a defaults function, a loader,
a saver, `to_controls`/`from_controls` -- and Notepad's and Screenshot's
loaders were already the same table copied. Options are now DECLARED:
`base/uprefs.h` is the table (KDE's KConfigXT generates the settings class
from a `.kcfg`), and `uui_prefs`' bound rows edit the struct by offset
(KConfigDialog binds widgets named `kcfg_<key>`; GTK has
`g_settings_bind()`). **They stay in each app's own file, not the
settings registry**: the registry is the SYSTEM's (`(namespace, name)`,
a value seen by every process, `config`, System Settings), and an app's
options are its own -- dconf holds both, but here that would put
Notepad's tab width in a registry every process loads. The one reading
that changed: a boolean reads `on`/`1`/`yes` and their opposites, since
the File Manager wrote `1`/`0`, and every app now writes `on`/`off`.

## A main window and a dialog window are one toplevel in uapp

**2026-10-07.** `uapp_window_open()` added dialog windows beside the
main window, and each kind got its own router, focus, dirty flag and
cursor, and its own copy of the frame (`flush()` / `dlg_flush()`) and
of input routing (`dispatch()` / `dlg_dispatch()`). The copies drifted:
only the main window's frame presented popups, so a dropdown in
Screenshot's Options over an idle overlay never showed (0572ecce),
while Terminal's looked fine only because its caret kept redrawing the
main window. Qt makes a QDialog a top-level QWidget like any other, and
GTK keeps a list of equal GtkWindows -- one kind of thing, not two.
So `struct uapp_top` is what both are, and one `top_paint()` and one set
of `top_*` input helpers serve both; the main window's extras (its draw
hooks, button group, drag and drop, raw pointer callbacks) WRAP them.
**No API changed** -- `uapp_window_*` and `uapp_*` are as they were --
which is why it could land under every app at once. The file then split
along the seams this exposed (`docs/design/uapp-design.md`).

## A text field's edit menu is the toolkit's, reached through one widget slot

**2026-10-09.** Text fields had no clipboard keys and no right-click
menu. Only Notepad had either, because it wrote its own. The Win32 EDIT
control carries Undo / Cut / Copy / Paste / Delete / Select All built in
(`WM_CONTEXTMENU`), and so do Qt's `QLineEdit` and GTK's `GtkEntry`.
Apps write nothing for it. SaunaOS follows that shape and differs only
in where the one menu lives.

**The keys went into the edit core** (`uui_edit_key()`), beside Ctrl+A
and Ctrl+Z, so `uui_textbox`, `utext` and every widget built on them
behave the same. The clipboard calls sit in their own file
(`uui_edit_clip.c`) so that a host build of the core needs no
clipboard.

**The menu is one per process and uapp's, not one per widget.** A
`uui_menubar` embedded in every text box would cost a menu's state per
field across about twenty apps, and only one menu can be open at a
time anyway. A helper that each app calls from its own right-click
handler was the other option the maintainer was shown. It was turned
down because about twenty apps would need the call and a new app could
forget it, which is how every field ended up without a menu in the
first place. So a widget answers one question,
`uui_widget_ops.edit_target`: "is there editable text here, and how is
it reached?" uapp opens the menu, and the router offers it every event
first through an `extra` item, exactly as it offers an open dropdown.
That made the GTK/Qt behaviour cheap: a composite (find bar, spinbox)
delegates to its inner field, and a field an app draws itself is found
through its focus ring.

**The secondary click is then consumed**, as an accepted Qt
`contextMenuEvent` is. If the app also heard it, a window with its own
right-click menu, such as the File Manager's, could open that menu on
top of the edit menu.

## Every scrollbar is one shared state in a reserved strip

Nine toolkit widgets -- Places, the file list, the sidebar, the list
box, the scroll view, the tree, the option list, the table, the text
view -- drew the old 20 px track-and-thumb bar (two of them an 8 px
one), while the Start menu, Notepad and the Markdown viewer had moved
to the overlay bar approved on 2026-10-04 and the Terminal drew its own
copy of it. The maintainer saw three widths in one session. And each
widget carried its own press, motion and release for the bar: Places
drew a bar that would not drag, the fourth such bar this project has
shipped.

**What real systems do.** Windows 11 and GTK float a thin overlay bar on
the content and widen it under the pointer; macOS hides it until a
scroll; KDE's Breeze keeps a narrow strip reserved beside the content.
In every toolkit the bar is ONE implementation -- Qt's `QScrollBar`, GTK's
`GtkScrollbar` inside `GtkScrolledWindow` -- that every scrolling view
composes, never a per-view copy.

**What SaunaOS does.** `uui_sbar` is a small state struct a widget embeds:
the strip, hover and its eased widening (the Start menu's 150 ms out,
400 ms linger), the thumb grab and trough paging, drawn through the
existing overlay painter. The widget keeps its position and routes its
pointer through the bar first; positions count from the START there,
and the painter's from-the-bottom scrollback offset is converted in one
place. Not a widget of its own (`uui_widget_ops`), because the router
offers events to one widget at a rect, and a bar that is part of a list
has to share the list's rect and its press.

**The strip is reserved, not floating.** Chosen from a Design canvas of
Notepad's Open dialog: floating gains the strip's width but puts the
hovered thumb over the ends of rows and needs a translucent groove. The
strip is page-coloured, so at rest it looks like the floating bar.
**The Terminal floats, and is the one exception.** It reserved the
strip for an afternoon, which cost it a column; the maintainer asked for
the column back with the bar widening over the text only while hovered
(Windows 11's and GTK's overlay). Its resting thumb fits inside the
margin it always had, so floating there costs no text at rest -- the
condition that makes the exception safe, and the reason it is not the
toolkit's default: a list's rows run to its edge with no margin to hide
a thumb in.

`sbar_uitest.c` holds the state to the guidelines' rules through the
painter's own geometry, so a from-the-top/from-the-bottom slip -- the
classic upside-down thumb -- fails there.

## A client may run with no window yet: uapp's UAPP_NO_TOPLEVEL and unowned dialogs

Chosen 2026-11-01, when DK's CD-ROM encyclopaedia showed its start-up
checks ("free memory", "no CD", "no sound driver") in message boxes
before it had a main window. w16 started uapp only once the program's
main window existed, and uapp opened that window from its desc before
its loop ran; a dialog had to be owned by it. Program and box waited
for each other for ever.

THE TOOLKIT CHANGED, NOT ONLY W16. The w16-only way was to make
whichever window a program opens first uapp's main window and swap the
real one in later -- its title, size and decorations changing on the
fly, and closing the box not ending the app. Win16 itself has no "main
window", GTK's GApplication runs with no windows at all
(`g_application_hold`), and Wayland lets a client map an xdg_toplevel
with no parent; so uapp got the same shape: `UAPP_NO_TOPLEVEL` runs the
loop with no window (`on_start`), `uapp_open_toplevel()` opens it later,
and a dialog opened before then is UNOWNED (`WIN_DIALOG_NO_OWNER`) --
centred on the work area, a taskbar button of its own, never modal, as
Win32 treats an unowned window. The protocol keeps one toplevel per
process; an unowned dialog is the one extra kind it needed.

ANYTHING THAT POSTS TO THE APP STARTS IN `on_start`. w16 first started
the program's thread before `uapp_run()`, and a quick program made its
main window before `g_w16.app` was set: the post that opens it went to
no one (w16_gui_test's scaled windows, 2026-11-01).

## A window's widgets can live in a .ui file, read when the program starts

**The problem.** Every GUI program described its window in C -- a
static struct per widget, an init per widget, a `uui_item` array and a
`uui_layout` per container, an `on_size` callback -- so moving a panel
or renaming a button meant editing C, rebuilding and reseeding.
`uui_layout` already placed everything from natural sizes and events
already came back as ids, so what was left in C was a description.

**What other systems do.** Win32 compiles `.rc` dialog templates into
the binary; Qt's `uic` turns Designer XML into C++ at build time;
GtkBuilder and Android read XML when the program runs; QML and XAML are
languages of their own, with expressions and script. All of them put
structure in the file, behaviour in code, and join the two by name.

**Why read at run time (GtkBuilder's and Android's shape).** The point
was changing a window FASTER: edit `/usr/share/ui/<program>.ui`, reopen
the program, see it -- no rebuild, no reseed. A build-time compiler
gives build-time errors instead, which is worth having, so it is a
later OPTION over the same language (`docs/design/ui-files-design.md`, stage
3), not the default. Reading costs one file and a parse per start,
measured at 0.8-8 ms under TCG for Crash Reports' three windows
(2026-11-05); the widgets built are the same structs the C made, so an open
window costs nothing more.

**Why a brace syntax and not XML.** XML is what GTK, Qt and Android
use, but it is heavy to edit by hand and there is no XML parser in
`libbase` -- expat is a port linked by the programs that need it, and
pulling it under every GUI program for a window description was the
wrong trade. GTK itself grew Blueprint, a short syntax compiling to its
XML, for the same reason. One node per line with `{`/`}` blocks is the
shape of Blueprint and of Win32's `.rc`; `base/udecl.c` parses it in a
few hundred lines, generic enough for another declarative file later.

**Why no expressions or script (QML's way, declined).** A second
language means a second debugger and a second place behaviour lives.
Anything that depends on state -- Crash Reports' Reopen shown only for
a desktop app, a title naming the crashed program -- stays in C, which
hides or retitles after the lookup.

**Why a names table and not string comparisons.** The programs here
dispatch on `switch (id)` over enums. A table of `{ "open", CMD_OPEN }`
keeps that, and makes the table the CONTRACT: a `command=` word the
program does not know is a load error at its line, never a button
carrying code 0 that does nothing. GtkBuilder's signal names are the
same idea; Android's generated `R.id` is the build-time version of it.

**Why errors refuse rather than guess.** A builder that skipped an
attribute it did not recognise would build a window that is nearly
right -- a panel not stretched, a button not the default -- which is
the failure a person editing a file cannot see. Every getter marks what
it read, and an unread attribute names its line. The same rule as
everywhere here: a parser rejects rather than guesses.

**Why the whole file is built at load.** Crash Reports' file holds three
windows and a run opens one. Building them all costs microseconds and
means a mistake in the dialog is reported when the list opens -- the
face a person tries first is rarely the one they edited.

## A .ui file's menus are a resource beside its windows, not a widget in one

**The problem.** Menus were the next thing to declare, and the obvious
shape was a `menubar` widget inside a `window`, as Qt Designer puts a
QMenuBar inside the QMainWindow it designs. But every one of the twenty
programs with a menu bar lays its window out by hand and uses widgets
the builder does not have (Log Viewer's segmented control, log list and
status bar), so a `menubar` inside a window would have had no user
until a whole window was converted first.

**What other systems do.** Win32's `.rc` keeps `MENU` as a resource of
its own beside `DIALOG`, loaded with `LoadMenu()` and attached to any
window; GtkBuilder has a top-level `<menu>` (a GMenuModel) beside its
widgets, used by a bar or a popover alike. Qt's Designer is the one that
nests it.

**Why a top-level `menu #name` (the `.rc` and GtkBuilder shape).** A
program can take its menus from the file while its window stays in C,
which is every program with a menu today; the same node serves a
context menu, since `uui_menubar_open_at()` takes the same rows; and the
builder produces exactly the `struct uui_menu_item` tree the C declared,
so nothing downstream changed -- Log Viewer's four menus measured
identical, every rect and pixel (2026-11-06). A `menubar menu=NAME`
widget for a declared window stays possible on top of it.

**Why ticks and greying are not in the file.** They are state, and the
menu already asks for it (`item_flags`, GTK's action-state model): a
file attribute for "checked" would be a second answer that the first
time the document changed was wrong.

## An Options row in a .ui file names its setting by key; the settings table says the rest

**The problem.** Five programs' Options windows were a list of
`uui_prefs_check(page, caption, text, offsetof(...), name)` calls, each
row repeating what the program's base/uprefs.h table already said --
which field, and for a number its range -- and each choice repeating
its values as a C array beside the labels. Declaring them in the
program's `.ui` file needed a way for a row to say which setting it
edits.

**What other systems do.** KDE's KConfigXT generates the settings class
from a `.kcfg`, and a Designer widget named `kcfg_<key>` is bound to that
key by KConfigDialogManager: load, save, Defaults and "changed" with no
code. GTK declares the rows in a `.ui` (libadwaita's AdwPreferencesPage)
and binds each widget in code with `g_settings_bind(settings, "key",
widget, "active")`. Win32 keeps the layout in `.rc` and MFC binds per
control (`DDX_Check(pDX, IDC_X, m_member)`). xscreensaver generates the
whole dialog from one descriptor per saver.

**Why by key (KConfigXT's shape).** The table already holds the key,
the field, the type, the range and a word's spellings, so a row that
names the key needs nothing else: the program hands its tables to
`uui_builder_options()` at start and the builder resolves every row
then, so a misspelt key or a value the setting cannot store is the
error window at start, not a row that silently saves nothing. Binding
by field name through the names table (the C's offsets) would have put
each field in C a second time, and its type and range a third. A
choice's `value=` is the settings file's own spelling (`on`, `markdown`,
`2`), so the file reads like the settings it edits and cannot invent a
value; `range=` may narrow a number and never widen it, for the same
reason.

**Why the window is still uui_prefs, and rows a table cannot say are
the program's.** The file says what each page holds, never how the
window looks: every Options window stays one shape, and the five
converted measured identical to their C (2026-11-07). Settings stored
elsewhere (the File Manager's double-click policy, in
~/.config/mimeapps.conf; Screenshot's Print Screen keys) or not shaped like
one field (a colour-scheme gallery, a drive list) are ordinary widgets,
`app` places the program fills -- Qt Designer's promoted widget -- or
`rows` where a composite adds its own. A font size whose 0 means the
desktop's was hand-written twice, so it became a bound kind of its own
(`fontsize`) rather than staying the program's.

## Switched pages are a uui_stack, sized to the largest page

**The problem.** The Theme Editor's inspector showed one of three pages
by setting `hidden` on items of one column. Layout runs at open and on
a resize only, so the page shown at open was placed and the others
never were: the "Window frame style" page drew its three rows on one
line at the bottom of the window (measured on 6b663e57). The obvious
fix -- lay the window out again on every switch -- placed the rows, but
the column then narrowed to each page's own width, and the preview
beside it jumped wider whenever a dropdown page showed.

**What other systems do.** Qt's QStackedWidget and GTK's GtkStack (its
`hhomogeneous`/`vhomogeneous` default) are both a container holding
every page, placing them all in one rect, and sized to the LARGEST page,
so a switch changes what is drawn and nothing else. Win32 property
sheets do the same with child dialogs of one size.

**Why that shape here.** `uui_stack` asks every page its natural size,
hidden or not, and places every page whenever it is placed -- so a
switch is a flag and a redraw, with no relayout API to remember and
nothing beside it moving. It is a toolkit widget rather than a Theme
Editor fix because settings panes, wizard steps and any selection-driven
inspector are the same problem; the `.ui` builder gives it a `stack`
type, and a relayout call was written, found unneeded once the stack
existed, and dropped rather than shipped with no caller.

## A window file is seen by restarting its program, not by live reload; its font-derived spacing is `lh` and `ch`

**The problem.** A `.ui` file is read once, at start, so an edit is
seen by restarting the program. Live reload -- the window rebuilding
when its file is saved -- was the stage planned next.

**What other systems do.** GtkBuilder, Win32 `.rc` and Qt's `uic` have
no reload: the program is restarted. Only toolchains built around it
have hot reload (Qt Quick, Flutter, Android Studio's Apply Changes), and
each needs a debug tool attached.

**Decided (2026-11-05): a host tool, and live reload deferred.**
`tools/dev/ui_push.py` copies the file to the guest, closes the
program's windows, waits until they are gone and starts it again, in
about a second, with no OS change. Live reload would have needed a
compositor event telling a client its file changed (only the compositor
may hold `SYS_FS_WATCH`; a per-app poll wakes every sleeping app), and
a builder that keeps each widget by `#name` across a rebuild so the
program's pointers stay valid -- a reconciler, kept forever, for a step
the tool already removes. The edits are made on the host almost always;
if editing on the OS itself becomes common, the shape is in
`docs/design/ui-files-design.md`'s stage 2.

**Spacing.** Converting the Windows installer met gaps the C derived
from the font (`ugfx_char_h() / 2`, `ugfx_char_advance('n')`), which a
pixel `gap=` could only freeze at today's size. A file now writes them
in CSS's `lh` and `ch` (`0.5lh`, `1ch`), kept as hundredths and resolved
at each layout like the defaults, so a conversion stays exact at every
font size. Named steps (`gap=small`, Material's spacing tokens, Breeze's
layout spacing) were picked as well, for later: they suit new windows,
but today's values would round to a step and stop being identical.

## The C++ toolkit is header-only classes over libui, widgets as members, one slot per event

**2026-11-18.** `userland/libs/uixx/` is a C++ layer in gtkmm's shape --
a `ui::Window` subclass holds its widgets as members, a `ui::Button`'s
click is a lambda, a `ui::Widget` subclass overrides `draw()` -- and it
is HEADERS ONLY, staged in the SDK's `/usr/include/uixx/` for
`x86_64-saunaos-g++`. libui stays the implementation, in C, and no C
caller changes (`docs/design/uixx-design.md`).

**Why not rewrite libui in C++.** Two hundred C files embed its structs
and fill its ops tables, the kernel compiles some of its code, and
libstdc++ is static only, so a C++ libui could not be a shared library.
A layer gives C++ programs the API without moving anything.

**Why header-only and SDK-only.** A compiled C++ library would need
libstdc++ built `-fpic` to be shared, which it is not; header-only has no
second library to build or version, and a program pays for the classes
it uses. The in-tree build compiles C with the system gcc and tolibc, and
libstdc++ for SaunaOS exists only in the optional cross toolchain, so the
layer is for SDK programs and ports. A WTL-style subset with no
libstdc++ (no exceptions, its own callback type) would also build in the
tree, but it is not the C++ a port is written in.

**Why members, not parent-owned heap widgets** (`Gtk::make_managed`,
Qt's parent pointer). The C toolkit's widgets are static structs; members
are the same rule in C++, nothing allocates per widget, and an Item can
be neither copied nor moved because the C side keeps its address.
Heap ownership is a second rule for UI built at run time, which nothing
here does yet.

**Why one slot per event, not signals** (sigc++, Qt's `connect`).
`on_click(fn)` replaces the previous handler, as the C toolkit has one
`on_action`; many listeners and connection objects are machinery for a
need no caller has. A signal can be added beside a slot when one does.

**Why `on_change` reports user input only** (stage 2, the same day).
A value widget's slot runs when a click, drag, key or paste left its
value different, never on a `set_*()` -- Qt's `textEdited`, not
`valueChanged`, and the C toolkit's rule for `on_widget`. Reporting
every change gives one place that sees all of them, but two handlers
that set each other's widgets then loop, which is why GTK has signal
blocking. An option list's value is its index, as the C widget's is,
not a typed `Dropdown<T>`.

**Why menus are a tree with lambdas, and their shortcut text binds**
(stage 3, the same day). A `ui::MenuBar` is written in place, each
entry carrying its run, enabled and checked lambdas, so a command is
greyed by the same object that runs it; `ui::Action` objects shared with
a toolbar (QAction) wait for a toolbar. The shortcut a menu SHOWS is
parsed with `keycombo_parse()` and BOUND -- the C toolkit's display-only
text let the shown and the handled shortcut disagree. A timer is a member
built with its Window and stopped when destroyed (QTimer with a parent),
not an id to cancel, so a lambda capturing `this` cannot outlive it; and
`ui::message_box` answers through a lambda (GTK4) rather than pumping the
loop inside the call.

**The trap it carries:** the toolkit is built
`-fno-asynchronous-unwind-tables`, so an exception that unwinds into its
frames terminates the program. Every trampoline back into C++ catches,
and `ui::Window::run()` rethrows the first exception after the loop.

## A chart glides a whole pixel at a time on its owner's clock, and a hidden window is told

Task Manager's graphs moved one jump per sample (half a second). The
maintainer's picks (2026-11-20): every live graph glides, a whole pixel
at a time, one sample behind, only while it can be seen, and only with
`desktop.animations` on. `uui_chart_set_smooth()`, `uui_chart_glide()`,
`uapp_redraw_rect()` and `WIN_EV_SUSPENDED` are the four pieces.

**Why whole pixels, not frames:** a trace drawn at 60 Hz with sub-pixel
offsets would wake the process sixty times a second to move a line by a
fraction of a pixel it cannot draw (the lines are drawn aliased). A
pixel step is the smallest change a person can see, so the owner wakes
exactly when the offset changes -- about a dozen times a second for
Task Manager's CPU chart at High, four times a sample, and never for a
column under two pixels, which would move just before the sample that
moves it anyway. (Windows' Task Manager moves its graphs a column per
update, which is what Off keeps.)

**Why one sample behind:** the right edge is the time of the PREVIOUS
sample, so the trace scrolls into data that exists. The alternative --
the newest sample at the edge and the line extended to "now" -- draws a
value nobody measured, which a monitor must not.

**Why the chart keeps no clock:** a widget that asked for its own frames
(`uui_anim_request()`) would keep a hidden window busy; the owner knows
whether the view is shown, the window minimized or the desktop behind a
text VT, and stops calling. The compositor TELLS a client its window is
out of sight -- `WIN_EV_SUSPENDED`, xdg-shell's `suspended` state --
because nothing else could: a client sees no minimize and no VT switch.

**Why a partial repaint:** measured under KVM, a glide step repainting
the whole Task Manager window cost the app 2.8% of a CPU against 0.8%
stepped; copying the frame on screen and repainting only the plot
(`uapp_redraw_rect()`, GTK's buffer-age shape) brought it to 2.1%. The
damage is DECLARED for such a frame -- the rest is a copy, so it cannot
be wrong -- where a whole frame's is still measured.

**Not chosen:** gliding the main series' one-column-per-sample charts
(Memory, Disk, Ethernet) by widening their columns: the column per
sample keeps a resized window's history the same shape (uui_chart.h),
and a one-pixel column has nowhere to glide.

## Rubber-band selection is shared source compiled twice, and it owns the behaviour

Drag a rectangle on the desktop and it selects the icons it touches,
highlighting them live as it sweeps and un-highlighting them when pulled
back -- Windows' and KDE's behaviour. Two decisions made it worth its
own entry.

**Where it lives: `userland/libs/base/rubberband.c`, compiled TWICE.** The
desktop is kernel-side today and a file manager will be ring-3, so the
obvious options were "build it in `apps/ui/` and port it later" or
"build it in `userland/libs/ui/` and the desktop waits". Both produce two
implementations that drift, which this project has already paid for
three times (the `kpath` copies that disagreed about `../x`, the three
hand-copied scrolling implementations whose third shipped a dead
scrollbar, the ring-3 Notepad's scrollbar grab). So it takes the path
`kernel/lib/geom.c` and `apps/calc_engine.c` already take: one source
file, built once into the kernel and once into `libuapp.a`. The Makefile
rule already existed; the only cost is that the file must stay
freestanding (`<stdint.h>` only, no allocator, no drawing). **Both
callers ended up in ring 3** (the desktop moved there), so it lives in
`userland/lib/` now, with `icon_grid.c`: shared source is for code BOTH
rings call, and ring 0 kept no caller.

**What it owns: the behaviour, not the items.** The caller answers "how
many?" and "where is item i?" through a `struct rb_ops` and does its own
drawing; the module owns the band, the selection set, the modifier
semantics and the click-versus-drag threshold. That is
`docs/gui-guidelines.md`'s "behaviour belongs to the component" rule,
and the payoff is concrete: every rule is a KTEST against a grid of
made-up rectangles, with no compositor, no cursor and no pixels.

Three rules in there that a from-scratch implementation tends to get
wrong, each with its own test:

- **A shrinking band deselects.** The selection is recomputed from the
  selection-at-drag-start on every motion, never accumulated. An
  accumulating version is indistinguishable while the band grows and
  wrong the moment it shrinks.
- **A band dragged up-and-left is an ordinary band.** The rect is
  normalised; a version that forgets selects nothing in that direction
  and passes every other test.
- **A click is not a zero-size band.** Below a small threshold a press is
  a click, which in replace mode clears the selection ("click empty
  space to deselect") and falls out of the same rule rather than being a
  special case. Without the threshold every click is a degenerate drag.

Two integration notes. Modifiers come from `keyboard_mods_now()`, added
for this: a click carries no modifier state of its own, and it is
deliberately a LIVE sample rather than a latched one -- which is exactly
why keyboard input must NOT use it (a key event carries the modifiers
held when the key was pressed, so a modifier released a moment later
cannot retroactively change an already-typed character). And the band
counts as a drag for the entry-reload guard, because its selection is a
set of registry indices that a reload would renumber.

Group DRAGGING -- moving every selected item together -- is deliberately
not built yet. This is the layer it would sit on.
