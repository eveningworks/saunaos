# userland/ -- widget, layout and drawing rules

Loaded when working under `userland/`, where every widget and app lives.
Moved here from the root CLAUDE.md so they cost nothing elsewhere; the
root file's other rules still apply.

**Before writing a helper or a widget in an app, read `docs/reference/toolkit.md`**
-- every `userland/libs/{base,net,media,ui}/` header in one generated line.
**A new shared module goes in the LOWEST of the four its needs allow**
(base < net < media < ui: a helper that decodes an image is libmedia's,
one that names a widget libui's), included as `"base/x.h"`,
`"media/x.h"` -- the build refuses an edge pointing right
(`tools/build/check_lib_layers.py` at link, `check_components.py` for
includes; `docs/conventions/build.md`).

- **`ttf.h` PARSES UNTRUSTED INPUT, IN RING 3 ONLY** --
  `userland/libs/media/ttf.c`, for `/bin/fontd`; the kernel parses no font
  (f34019fc). Every read is bounds-checked, and it allocates NOTHING (a
  caller's `struct ttf_scratch`).

## Widgets and layout

`docs/conventions/` (its `INDEX.md` names the area files) carries the reasoning; these fire first.

- **A widget's `ops->hit` is a BOOLEAN, and a widget whose own `_hit()`
  returns a ROW INDEX must convert it.** The router tests
  `!it->ops->hit(...)`, so returning the index makes ROW 0 report "not
  hit". Write `>= 0` -- **UNLESS THE WIDGET HAS A SCROLLBAR**, and then
  answer the whole rect (`uui_hit(x, y, w, h, ...)`), or the bar goes
  dead while the rows work. `tools/checks/check_widget_ops.py` fails the build
  on the conflation.
- **A widget's `natural_size` must not depend on where the widget
  currently IS** -- measuring from the ORIGIN instead of as an extent is
  a feedback loop between layout and measurement.
- **A WIDGET'S OPS TABLE IS THE CONTRACT, AND A MISSING SLOT FAILS
  SILENTLY AND AT A DISTANCE.** No `natural_size`/`set_geometry` means
  never measured or positioned; the router names a widget to its app
  only when it has a `release`. **Fill a new widget's table against
  `uui_widget.h`, never against the widget you copied.** When a layout
  misbehaves, check the ops tables of everything in it before suspecting
  the layout. **AND THE INVERSE HAPPENS -- a slot that is PRESENT and
  read by nobody**; when you add a slot, grep for the code meant to
  consult it.
- **A lone `uui_button` routes its own clicks, and the CLICK arrives as
  `on_action(code)`** -- never `on_widget`, which carries value changes
  only and hears a hover only from a `UUI_TRACK_HOVER` item. Ids are
  unique, or uapp refuses the app. `uui_button_group` is worth keeping
  only for a GRID of them.
- **A HELD BUTTON MAKES `on_widget` FIRE ONCE PER MOTION** -- a
  scrollbar thumb, a column border, a slider. Reading files, rebuilding
  a list or logging there waits for a CHANGE (skip `UUI_REASON_MOTION`/
  `WHEEL`, or compare the selection), and every drag an app offers is
  driven with many steps and its work COUNTED before it is done
  (`docs/conventions/gui-testing.md`, "A DRAG IS ONE `on_widget` CALL
  PER MOTION").
- **A DEFAULT MARGIN IS THE WINDOW'S EDGE, NOT EVERY NESTING LEVEL'S.**
  A `uui_layout` inside another container takes NO margin of its own
  unless it names one -- Qt's rule for a sub-layout.
- **A layout CAN grow a child along its stacking axis.** `UUI_FILL_H` in
  a column (and `UUI_FILL_W` in a row) absorbs leftover space.
- **A PAGE THAT CAN OVERFLOW GOES IN A `uui_scrollview`, and the chrome
  stays outside it.** `uui_layout` does not shrink children below their
  natural size -- given too little room it OVERFLOWS, with no scrollbar
  and nothing to say the last children are gone. Keep tabs and status
  bars OUTSIDE; one scroll region per page; a `UUI_FILL` child absorbs a
  SHORTFALL as well as leftover space, and a container with nothing
  stretchable still overflows.

## Anything drawn

**Follows `docs/gui-guidelines.md`**, which is binding. Twelve things bite
most often:

1. **`ugfx_draw_string()` does not clip** -- use
   `ugfx_draw_string_clipped()` and `ugfx_text_width()` for anything in a
   fixed box (the identical overlap bug has shipped twice).
2. **`on_click` fires on button-DOWN despite its name**, so a control
   that commits there can never be cancelled -- arm in `on_press`, act
   in `on_release`. The menu bar is the documented exception.
3. **Esc closes nothing; Alt+F4 closes a window, and the WM handles
   it.** All three user-facing closes go through one
   `wm_request_close()`, which ASKS a ring-3 client and can be refused
   from `uapp_desc.on_close`. Route a fourth through the same function.
4. **`ugfx_set_clip_rect()` with a non-positive w/h sets an EMPTY clip --
   nothing draws -- and only `ugfx_clear_clip_rect()` removes a clip.**
5. **Layout is FONT-DERIVED, never in fixed pixels** -- window sizes
   from `default_size()`, chrome from `ugfx_char_h()`, the desktop's
   column pitch from `ugfx_char_w()`. **What must be a fixed pixel (a
   gap, a radius) goes through `ugfx_px()`** so `display.scale` reaches
   it; a font-derived one must not, or it scales twice. A hardcoded
   pixel constant in a test tool does not reflow; prefer
   `DebugConsole.menu_row(label)`.
6. **An app cannot draw outside its own window, and that is enforced.**
   The explicit opt-out is `ugfx_clear_clip_rect()`, lasting only for
   that paint.

7. **A control that cannot act is GREYED, not offered** -- say it in
   `item_flags`: Back with no history, Save with nothing changed, Copy
   with nothing selected, Zoom at its limits. A bar with no `item_flags`
   fails `check_control_states.py`.
8. **Text a person reads is SELECTABLE AND COPYABLE** -- drag, Ctrl+A,
   Ctrl+C, a right-click menu, the text cursor over it and the HAND (not
   the text cursor) over a link. Read-only is no excuse
   (`docs/conventions/gui-toolkit.md`; `ui/uui_helpview.c` is the worked example).
9. **The selected font is the PROCESS's** -- a function that calls
   `ugfx_set_font()` puts back the one it found, before every return, or
   every widget drawn after it is in the wrong face
   (`check_font_state.py`).

10. **A NEW SCROLLING VIEW IS TESTED FOR SCROLLING, BEFORE IT IS DONE**
    -- the wheel DOWN moves the content on and the thumb down, the thumb is
    at the top when the view opens, a trough click below it pages down, a
    drag of it moves the view the way the pointer went. The painter counts a
    vertical bar from the BOTTOM: **embed `uui_sbar`** (it converts), or
    pass `uui_scrollbar_flip()`'s answer, never your own top-based
    position -- three widgets passed it raw and drew the thumb mirrored,
    unseen until a folder gave the Launcher's grid a few hundred rows.
    Add the view to `tools/hostchecks/uitest/scroll_uitest.c` (host, seconds;
    `scroll_test.py` keeps one view end to end); a view with room for all its
    rows has no bar to look at, so the test needs MORE ROWS THAN FIT.

11. **A TEXT FIELD OWES THE TEXT CURSOR, A BLINKING CARET AND ENTER,
    WHEREVER IT IS DRAWN** -- a dialog names its OK in
    `uapp_window_desc.default_button` (Enter in a field commits it, greyed
    does nothing), never an `on_key` testing `'\n'`, and its Cancel in
    `cancel_button`, Esc's (a check refuses a dialog with no Esc); a COMPOSITOR overlay
    with a field fills its `text_at` slot, which gives it the I-beam AND
    the blink (without it the caret sits solid). Its pictures are the
    theme's icons (`icon_get()`), not glyphs drawn from shapes
    (`docs/conventions/gui-toolkit.md`).

12. **CONTROLS IN ONE ROW ARE ONE HEIGHT, `utheme_control_h()`, their
    labels level with them** (`UUI_CENTER`) -- the widgets ask for it
    themselves, so never a height of your own; an uneven row fails the
    GUI test that sees it (`docs/gui-guidelines.md`, "Layout and text").

**Interaction states come from `enum uui_state` / `uui_state_bg()`**,
which derives hover/pressed from the control's own colour: don't
hand-pick tints, and don't assume hover means "lighter" -- on this
near-white theme it has to darken, and `ugfx_luminance()` decides.
