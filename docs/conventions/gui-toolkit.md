# GUI: the toolkit and its widgets

Toykit (`userland/libs/ui/`): `uapp`, widgets, layout, focus, menus, popups, dialogs, text editing and `.ui` files.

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

- **`utext` IS A FIXED GRID, AND ITS CALLERS OWE IT A MONOSPACE FACE.**
  It places every glyph at `col * ugfx_char_w()` and hit-tests by
  dividing, which is a measurement only in a monospace face. Notepad's
  `doc_font()` and `uui_textview.c`'s `grid_font()` are the two brackets
  that pay that debt; `uui_textview` had no bracket at all until
  2026-09-14, so it drew the proportional session face at cell pitch --
  ragged text with a caret nowhere near the click. **And every early
  return inside such a bracket leaks the face**, leaving the whole
  process measuring in it.

  Two related facts. `gfx_draw_char()` still paints the WHOLE cell,
  background included, because the console depends on it (a character
  replacing a wider one must leave nothing behind); string drawing
  paints only the advance. And the CONSOLE stays fixed-cell on purpose
  -- a terminal is monospace by definition -- so a proportional face
  gets a cell as wide as its widest advance there.

- **AN ICON COLUMN IN A SIDEBAR IS PER SIDEBAR, NOT PER ROW.**
  `uui_sidebar` reserves one gutter for every row when ANY heading has
  an icon. Indenting only the rows that have one pushed the headings
  right while their children stayed put, so the headings ended up
  further right than the rows beneath them and the hierarchy read
  backwards. An icon that only some rows carry cannot also be what sets
  their indent. **And the gutter counts towards natural_size** -- it is
  added to every row's text origin, so leaving it out asks for exactly
  that much too little and clips the longest label.

- **THE ICON CACHE IS THE TOOLKIT'S NOW, NOT THE WM'S, AND A SIDEBAR
  HEADING CAN CARRY AN ICON.** `icon_get()` moved from `userland/apps/system/toywm/` to
  `userland/libs/media/icon_cache.h` when `uui_sidebar` needed it -- a library
  that logs through one app's helper is a library only that app can
  link, so its `wm_logf()` became `ulogf()` and it dropped out of
  toywm's own list of parts into the toolkit libraries. Three things:
  - **AN ICON IS A NAME, NOT A PATH**, as everywhere else here:
    `uui_sidebar_row.icon` is `"cat-input"` and resolves under
    `/usr/share/icons`. A missing file means no icon and a plain row,
    never an error -- which is what keeps it optional in fact.
  - **HEADINGS ONLY.** A category is stable and there are a handful;
    the rows under it come and go with what is registered, and an icon
    per setting is twenty pieces of art whose generic answers read worse
    than none. An icon on an ITEM is ignored rather than refused.
  - **THE SIZE IS FONT-DERIVED** (`ugfx_char_h()`), and both the drawing
    and the measuring ask the same helper for the indent -- a label
    measured at one indent and drawn at another is the bug that shape
    invites.

- **A WIDGET THAT DRAWS A TEXT CARET SAYS WHERE WITH `uui_caret_at()`,
  EVERY FRAME, WHATEVER THE BLINK.** uapp brackets each window's paint
  (`uui_caret_frame_begin()`/`_end()`) and sends the compositor the rect
  when a frame moves it (`WIN_REQ_CARET_RECT`, text-input-v3's
  `set_cursor_rectangle`); the emoji picker opens under it. `uui_textbox`
  and `utext` do it. A caret drawn only in the blink's ON phase, or a new
  editor that skips the call, reports "no caret" on alternate frames or
  always, and the picker opens in the middle of the window -- nothing
  fails. The rect is in the coordinates of the surface drawn on, so a
  caret drawn into a separate popup surface is not the window's.

- **`:name:` COMPLETION IS EVERY ROUTED `uui_textbox`'s; A FIELD WHOSE
  TEXT IS A PATH, A COMMAND OR CODE SETS `no_complete`.** It lives in
  `ui/uui_emojicomplete.h` and is off in a masked field. It opens only
  for a field the router's overlay pass has drawn (`draw_overlay`), so a
  field an app paints by hand, or a composite's inner field, never
  completes -- and never has Enter or Tab taken by a list nobody can see.

- **`apps/ui/` IS GONE, and the GUI toolkit is `userland/libs/ui/`.** The
  last thing in it was `ui_scrollback.{c,h}`, which survived only
  because the kernel's own `edit` drew with it; `edit` is `/bin/edit`
  now, over the same `utext` model Notepad uses, so **the kernel image
  contains no widget code at all.** A new widget goes in
  `userland/libs/ui/`. There is no longer any such thing as a kernel-side
  one. `apps/theme.h` is gone too: it named
  colours for those widgets and outlived every one of them, and the
  file it was said to still serve used no `THEME_*` name at all. **The
  palette is `userland/libs/ui/utheme.c`, and it is the only one.**
  Three rules the deleted widgets taught still apply to their ring-3
  twins: draw a popup LAST (drawing is immediate-mode, so z-order is
  call order); **route keys through the focus ring, never by trying each
  widget in turn** -- the first one tried swallows every key it
  recognises, which left a listbox next to a dropdown unreachable from
  the keyboard; and **a widget's BEHAVIOUR belongs to it, not to the
  app**. See `docs/gui-guidelines.md`'s "Behaviour belongs to the
  component" for the escape hatch.

- **Ring-3 GUI apps are written against Toykit's `uapp`, and a new one
  is a directory in `userland/apps/<class>/` with a `component.mk` and
  NO Makefile edit.** Describe
  the app in a `struct uapp_desc` -- title, a `uui_layout`, callbacks --
  and `uapp_run()` owns the TWP handshake and the event loop
  (`userland/libs/ui/uapp.h`). Every callback is optional with a library
  default, which is what lets TWS gain a feature without apps being
  edited. Do not hand-roll a window handshake or an event loop in a new
  client. Layout (`uui_layout.h`) means an app writes no coordinates:
  declare a column/row/grid, and the window sizes itself from the
  content. Resize, focus and wheel all arrive for free.
  `docs/design/uapp-design.md` is the full design.

- **`on_tick` BLOCKS between ticks; polling is `UAPP_POLL`, asked for by name.**
  Every `on_tick` gets a TWS timer (`WIN_REQ_TIMER` -> `WIN_EV_TIMER`),
  so it arrives as an event instead of the loop spinning: at
  `uapp_desc.tick_ms`, or `UAPP_TICK_DEFAULT_MS` (33 ms) when that is 0.
  Name the rate the app needs -- a clock or a list 500-1000, an
  animation 16-33. The loop that runs `on_tick` on every pass and
  yields is `UAPP_POLL`'s alone: a program keeping its own clock inside
  `on_tick` (DOOM, and `fsclient` standing in for a game). Three rules:
  the interval is in MILLISECONDS, kept by the compositor in
  nanoseconds (a 16 ms timer is 16 ms, not the next kernel tick); the
  next firing is computed from NOW so a slow client never accumulates a
  backlog of overdue firings; and there is ONE timer per window. A
  server that declines the timer gets the same rate kept by `uapp`
  itself, in the same blocking wait. See `docs/decisions.md`.

- **An app that SHOWS a setting follows it through `on_setting`, never
  by reading it in `on_tick`.** `uapp_desc.on_setting` runs on
  `WIN_EV_SETTING`, after the toolkit has re-read what it owns; like
  Windows' `WM_SETTINGCHANGE` it does not say which setting, so the app
  re-reads its own and compares. The Software app once read
  `software.show_gpl` four times a second to follow the GPL switch.

- **An app refuses its OWN second copy -- the launcher never does.** A
  `uapp_desc` with `UAPP_SINGLE_INSTANCE` sends `WIN_REQ_ACTIVATE`
  before creating anything: the compositor raises the twin and the
  second copy exits 0 without ever appearing. Four things to know.
  **The PROGRAM is never the asker's to name** -- the compositor asks
  the kernel what program the ASKING pid is, so no string an app
  declares can reach another program's windows (two apps declaring one
  `app_id` used to raise each other's windows, and a "yes" means "exit
  now", so the second app simply never appeared). The request carries
  the asker's `app_id` only to pick WHICH APP OF THAT PROGRAM: a twin
  has the same path-and-id key (`wm_app_key()`), so Retro Launcher's
  calls window and Run card, the same binary, are not the launcher
  (2026-11-13). **It is the one
  channel message with a REPLY**, `uchan_call()`, and it is the only
  round trip in the protocol; no channel and no answer both mean "no
  twin", because a false yes hides an app and a false no shows a window
  the user can close. `app_id` rides `WIN_REQ_CREATE`, labels a
  taskbar group, picks an icon, and is matched only UNDER the program's
  path, never alone. And **it is not a lock**: two
  launches in the same instant can both be told "nobody there", which is
  recorded rather than fixed because every launch path here is a human
  clicking a menu. See `docs/decisions.md`.

- **`uui_table` sorts on a header click, and an app supplies only a
  COMPARATOR.** `uui_table_set_compare()` + `uui_table_set_sort()`; the
  widget owns the ordering (an `int order[]` permutation), the clickable
  header, the arrow and the toggle-to-reverse rule, exactly as Win32's
  `ListView_SortItems` and Qt's `lessThan` split it. **It cannot sort
  the text it draws** -- cells are formatted strings, so "10" would come
  before "9"; comparison has to be on the app's real values. Every
  public row index on the widget is an APP row, not a screen position,
  so a selection survives a re-sort. Two traps it exposed: a widget's
  `ops->hit` must cover the WHOLE widget (routing on the row-only hit
  meant header and scrollbar presses reached nothing), and anything
  comparing `selected` against `top` is mixing an app row with a view
  offset. See `docs/decisions.md`.

- **A SCROLLBAR CAN LIE DOWN (`UUI_SCROLLBAR_HORIZ`), AND ITS OFFSET
  THEN RUNS THE OTHER WAY.** One implementation serves both axes -- the
  functions read `x`/`w` as the scrolled axis when the flag is set, and
  `total_lines`/`visible_rows` as columns -- so a thumb cannot be drawn
  in one place and hit-tested in another. **The direction is the trap.**
  A vertical bar here is a SCROLLBACK: offset 0 is pinned to the NEWEST
  text at the bottom, because that is what a terminal and an editor's
  view want. Horizontally there is no "newest", so 0 is the LEFT MARGIN
  as it is in every toolkit -- which means passing a vertical offset to
  a horizontal bar puts the thumb at the wrong END, not merely
  sideways. The zone names stay vertical (`UUI_SB_UP` is the LEFT
  arrow); two enums for one set of answers would have been worse.

- **A SCROLLBAR'S SHAPE IS A RADIUS THE APP CHOOSES, AND THE DEFAULT IS
  A CAPSULE.** `struct uui_scrollbar_style` carries a `track_radius` and
  a `thumb_radius` in pixels; `UUI_SB_CAPSULE` means half the short axis,
  and any radius is clamped to that. `uui_scrollbar_draw()` is
  `uui_scrollbar_draw_styled()` with `uui_scrollbar_style_default` --
  capsule on both parts, which is Plasma's groove and handle
  (`drawRoundedRect(rect, 0.5 * w, 0.5 * w)`) and what Konsole therefore
  shows. A radius per part rather than a round/square flag because that
  is what the systems this copies actually express: `border-radius` on
  `::-webkit-scrollbar-thumb`, GTK's CSS, the radius a Qt style passes
  its painter. **The arc is BLENDED against what is already on the
  surface**, so a caller must paint under the bar in the same pass --
  every one does (`uapp_window.c`'s `top_paint()` clears the window, and each container fills
  its own rect first), and blending against a stale back buffer would
  darken the corner a little every frame. Only the drawing knows about
  the radius: `uui_scrollbar_hit()` and the drag maths still work on the
  rectangle, as they do in every toolkit, so a click on a rounded-away
  corner pixel still belongs to the bar.

- **`utext` HAS A WRAP MODE, AND THE CALLER OWNS ITS STORAGE.**
  `UTEXT_WRAP_WORD` breaks at a space, never mid-word, and falls back to
  a hard break for a word wider than the view because such a word has
  nowhere else to go; `UTEXT_WRAP_OFF` does not break at all and the
  view scrolls SIDEWAYS instead, which is Windows Notepad's View > Word
  wrap and why `utext` carries an `hscroll` at all. Four things to know.
  **The buffer is the CALLER's** (`utext_init_buf`) -- utext allocates
  nothing, so a small editor hands it a static `UTEXT_CAP` array and
  Notepad sizes one to the file it is opening. **Wrapping is DERIVED,
  never stored**, and what is cached is a sparse checkpoint index
  rebuilt whenever the text, the width or the mode changes -- which is
  what makes a 1.6 MB document cost a screenful of work per frame rather
  than a documentful. **`line_span()` is the one place a break is
  decided**, and draw, measure and hit-testing all walk it, because two
  copies of that arithmetic is how a click lands one character off.
  And **the horizontal bar is hidden while wrapping**, since a wrapped
  document has nothing to the right of the view and the bar would be a
  permanently full thumb taking a row off the page.

- **A WIDGET WITH A SCROLLBAR ANSWERS `hit` WITH ITS WHOLE RECT, AND
  `_hit()` KEEPS THE ROW QUESTION.** `uui_route.c` gates press AND wheel
  on `ops->hit`, so a widget that routes on its row hit -- which
  deliberately excludes the bar column, and in `uui_sidebar` every
  heading too -- refuses input exactly where the scrollbar is. It does
  not look like a routing bug: the rows scroll by wheel and select by
  click, and only the bar is dead, so it reads as the scrollbar itself
  being unimplemented. Answer `uui_hit(x, y, w, h, ...)` in the ops slot
  and keep `_hit()` for "which row"; `>= 0` there is still right for a
  widget with no bar. Five widgets shipped the conflation --
  `uui_listbox`, `uui_table` and `uui_fileview` each fixed it, and
  `uui_sidebar` and `uui_tree` carried it until 2026-09-03, which is why
  `tools/checks/check_widget_ops.py` now fails the build on it (rule 5).

- **A PRESS FORGETS THE LAST PRESS'S ROW BEFORE ITS SCROLLBAR CAN TAKE
  IT.** The bar's press returns early, so anything a press records --
  the row a drag would carry (`press_node`, `press_row`), an armed row
  button -- is reset at the TOP of the press handler, before
  `uui_sbar_press()`. Otherwise a thumb drag past the router's slop asks
  the widget's `drag_start` for a row and gets the one clicked last:
  dragging Retro Launcher's sidebar thumb carried the folder clicked
  before it (`uui_tree`, 2026-12-11), as the file view's once carried a
  file. `tools/hostchecks/uitest/tree_reorder_uitest.c` checks the tree.

- **A `uui_scrollview` NOTICES when its content's item list changes**
  (`sv_children()` compares the `items` pointer and `count` against what
  it last laid out). It used to re-lay-out only on its own rect or
  offset moving, so an app that swapped a page's items left every NEW
  widget at a ZERO RECT, invisible and unclickable, while widgets
  carried over kept the PREVIOUS page's geometry -- which reads as a
  broken layout, one layer away from the cause.
  `uui_scrollview_content_changed()` is still the honest thing to call
  at the point of change and is no longer load-bearing.

- **`uui_spinbox` IS FOR A NUMBER; `uui_slider` IS FOR AN ORDERED ENUM.**
  A slider shows a magnitude and cannot show or accept an exact value;
  a spinbox does both. A setting gets one by declaring
  `SETTING_TYPE_INT` with `min`/`max`/`step` -- System Settings reads
  the range from the REGISTRY, so bounds that change in the kernel need
  no edit in the app. **The registry enforces the range, not the
  widget**: `config set` and a hand-edited /etc file never pass through
  a control, and `/etc/settings.d` may override presentation but not
  bounds. **Typing does not change the value until Enter or focus
  loss** -- a half-typed "15" on the way to "150" must not be clamped
  under the user's fingers -- while a stepper applies immediately.
  A spinbox EMBEDS a `uui_textbox`, because there is one implementation
  of what editing means.

- **`uui_slider` is for an ORDERED enum** (`userland/libs/ui/uui_slider.h`)
  -- discrete stops, one per choice, with the value an INDEX into the
  same `options` array `uui_radio_list` and `uui_dropdown` take. So a
  setting can switch between all three by changing `Widget=` in
  `/etc/settings.d`, with no code change. It is deliberately NOT
  continuous: the registry's only list-carrying type is an enum, so a
  continuous slider would need a numeric setting type that does not
  exist. A drag tracks x ONLY (leaving the track vertically must not
  cancel it) and `press` returns non-zero on any hit, because the router
  takes its pointer grab only when press does.

- **A DRAG NEEDS THE BUTTON STILL DOWN, AND THE POINTER GRAB IS NOT
  THAT FACT.** A widget holds the grab from its `press` to its
  `release`, so a `dragging` flag only says the press was yours -- a
  motion can arrive inside that window with nothing held, and a handler
  that treats it as a drag moves the value to wherever the pointer is.
  Test the `buttons` mask (`0x1` is primary, `abi/win_proto.h`), which
  is what `uui_button` has always done. It cost a real check: a click on
  the right of a volume scale set it to 100 on the press and a
  button-up motion dragged it back to 0 before the release arrived, so
  every click after the first reported 0 and the GEOMETRY looked wrong.
  `uui_slider` had the identical shape and nothing drove it that way.

- **`uui_scale` IS FOR A CONTINUOUS NUMBER; `uui_slider` IS FOR AN
  ORDERED ENUM.** GTK's split -- `GtkScale` is a value on a range, and a
  widget for named levels is a different control. `uui_slider`'s value is
  an INDEX and it draws a tick per stop, which is exactly wrong for a
  three-minute song; `uui_meter` is a READING and has no `hit`. So a
  position bar, a volume control or a percentage takes
  `userland/libs/ui/uui_scale.h`. **It carries NO LABEL** -- the readout is
  text the app already formats, and reserving a row for it would make the
  widget's height depend on which strings are set, which is the trap
  `uui_meter` documents. **A drag reports EVERY motion and the app
  decides what that means**: volume acts on `UUI_REASON_MOTION` and
  follows the thumb live, a seek acts on `UUI_REASON_RELEASE` because
  re-seeking a decoder per pixel is work nobody asked for. Clicking the
  track JUMPS there, as on every scale outside a Win32 trackbar. Sizes
  are font-derived, so the thumb is a text row tall rather than ten
  pixels forever.

- **ONE MENU WIDGET SERVES A BAR AND A CONTEXT MENU:
  `uui_menubar_open_at()`.** A free-floating popup at (x, y), placed by
  the same flip/slide/clamp arithmetic a dropdown uses and driven by the
  same hit-testing, hover, submenus, `item_flags` and keyboard. Qt's
  QMenu and GTK's GtkPopoverMenu are one class serving both, and the
  reason is what a user notices when they are two: different padding, a
  different tick gutter, arrows that work in one and not the other.

  Two rules. **USE A SEPARATE INSTANCE, initialised with `count == 0`**
  -- a context menu has no bar strip, and sharing one instance with a
  real menu bar would let Left/Right walk out of the popup into the
  bar's titles; with no titles there is nothing to walk to. And **OPEN
  IT ON THE SECONDARY RELEASE, NOT THE PRESS**, which is Win32's
  WM_RBUTTONUP and here is not a preference: `uui_router_release()` runs
  for EVERY button (only the PRESS is filtered to the primary one), so a
  menu opened during the press is handed that same gesture's release and
  commits whichever row landed under the cursor. The menu bar's
  open-on-press exception in `docs/gui-guidelines.md` is about the
  primary button and does not carry over.

- **A POPUP IS THE TOOLKIT'S CARD: PAINTED SQUARE INTO A SURFACE, CUT
  ROUND BY THE COMPOSITOR.** `ui/uui_popup.h` owns the card's radius
  (`uui_popup_radius()`, the Popups corner group's), ground and hairline, so a menu,
  a dropdown list and a tooltip are one shape. A widget drawing into a
  popup SURFACE paints a square card; `wm_render.c` saves what is under
  the corners, composites the surface, and cuts the arc as it does a
  window's -- reading the ring's colour off the middle of the surface's
  TOP EDGE, so the arc continues whatever hairline that widget drew. A
  widget drawing IN-WINDOW (no provider: the WM's own menus) rounds with
  `uui_fill_round_rect()` itself. **Do not round inside a surface**: its
  corner pixels would blend against the surface's stale buffer, not the
  scene, and the compositor's cut would carry that blend. A popup's
  shadow follows the radius but stays below its top edge (`wm_shadow.c`).

- **A DIALOG IS A SECOND TOPLEVEL OF ITS CLIENT, OWNED BY ONE OF ITS
  WINDOWS, AND `uapp_window_open()` IS HOW AN APP GETS ONE.**
  `WIN_REQ_DIALOG` (`abi/win_proto.h`) opens a window WITH chrome --
  title, close button, dragged and stacked like any other -- centred on
  its owner, always above it, and with no taskbar button of its own.
  `UAPP_WIN_PLACED` (`WIN_REQ_DIALOG_PLACE`) puts it at an offset from
  its owner's content instead and KEEPS it there as the owner moves --
  a `wl_subsurface`'s offset, Mutter's attached dialogs; a drag of the
  dialog itself is a new offset, told back through `on_placed`. w16 uses
  it for a program's popups and dialog templates, whose screen is its
  main window.
  Win32's owned dialog, `xdg_toplevel.set_parent`, X11's
  `WM_TRANSIENT_FOR`. With `WIN_DIALOG_MODAL` the owner takes no input:
  a press on it raises the dialog instead, which is what KDE and Windows
  both do. Seven things to know.
  - **IT IS NOT A POPUP AND NOT `ui/uui_dialog.h`.** A popup has no
    chrome, cannot be moved and is dismissed by the first press outside
    it -- right for a menu, wrong for anything typed into. `uui_dialog`
    is a modal drawn INSIDE the app's own window, which is right for a
    question that fits there ("Save changes?") and wrong for one that
    wants more room than its owner has. Qt ships both for the same
    reason (`QMessageBox` against `QFileDialog`).
  - **IT HAS ITS OWN WIDGET ARRAY, ROUTER AND FOCUS RING** -- a second
    content area, not a second view of the first. `uapp_window_desc`
    carries them; everything else (reaping, the ping, the font change,
    the clipboard) is the PROCESS's and is already running.
  - **`bring_to_front()` STILL LEAVES THE PROMOTED WINDOW LAST.** Four
    call sites in `wm_input.c` index `window_count - 1` right after it
    to start a drag or a resize, so raising a window's dialogs INSIDE it
    silently broke those: the owner's title bar armed a drag and the
    thing dragged was the dialog. `raise_with_dialogs()` is the version
    that carries them, and the taskbar uses it -- the button is the only
    handle a blocked window has left out there.
  - **THE LAYOUT LOG IS PER SURFACE.** Set `uapp_window_desc.log_prefix`
    and the toolkit emits the report itself (a dialog has no `on_draw`
    for an app to call `uapp_log_layout()` from). The per-frame dedupe
    keeps one previous block PER SURFACE, because a toplevel and a
    dialog reporting alternately never match and the dedupe would be off
    exactly when two windows are open.
  - **MODAL BLOCKS THREE DOORS, NOT ONE**: the primary click, the
    SECONDARY click, and MOTION. Blocking only the first leaves the
    owner's context menu live and its menu bar lighting up under the
    cursor -- controls advertising themselves on a window that refuses
    every one of them. Win32 gets all three free by disabling the owner
    HWND; here each is a `wm_dialog_blocker()` call, and the first
    version had only one.
  - **`gui windows --json` SAYS SO**: `dialog`, `owner`, `modal` beside
    `popup`/`parent`. A dialog is a toplevel with chrome, so `popup`
    cannot tell a test one from an ordinary window.
  - **ONE LEVEL.** An OWNED dialog never owns a dialog -- the compositor
    refuses it, because the owner chain is what `modal` is resolved
    against. An UNOWNED one may (toywm's `wm_can_own()`): the window of
    a `UAPP_NO_TOPLEVEL` app is a toplevel in all but name, and
    `uapp_window_desc.owner` names it -- an SDL program's message box,
    modal over the game it stops.
  - **A DIALOG'S `on_draw` PAINTS AFTER THE PANEL GROUND AND BEFORE ITS
    WIDGETS**, as the main window's does -- before 2026-11-17 the ground
    was filled over it whenever the dialog had widgets.
  - **BEFORE THE TOPLEVEL, A DIALOG HAS NO OWNER.** An app started with
    `UAPP_NO_TOPLEVEL` runs its loop with no window (`on_start`, then
    `uapp_open_toplevel()` when it has one -- GApplication's shape); a
    `uapp_window_open()` until then is UNOWNED (`WIN_DIALOG_NO_OWNER`):
    centred on the work area, a taskbar button of its own, never modal.
    w16 runs this way, so a 16-bit program's start-up box comes before
    its main window. Start the work that posts to the app in `on_start`,
    not before `uapp_run()`: a post made before the loop goes to no one.

- **THE FILE CHOOSER IS ONE WIDGET IN ONE WINDOW: `ui/uui_filedialog.h`,
  AND THREE APPS OPEN IT.** Open, Save and Choose-a-folder, over
  `uui_fileview` with a Places strip (Windows' Quick access, KDE's
  Places) and a Details/Icons toggle. `uui_filedialog_open()` takes the
  mode, a starting directory, a name and a FILTER -- the app's own, so
  the chooser lists exactly what that app can open, by probe and never
  by extension. The callback runs once, with the path or with NULL, and
  the window is closed BEFORE it runs so it may open another.

  It has a **"Files of type" combo** (`uui_filedialog_filter` rows,
  Win32's `lpstrFilter`, KDE's Filter): each app declares its own rows
  and ends with `UUI_FILEDIALOG_ALL_FILES`, written once here rather
  than three times. **A DIRECTORY ALWAYS PASSES, WHATEVER THE ROW SAYS**
  -- every app's filter answers "is this a file I can open" and so says
  no to a folder, which is right for a sidebar pinned to one directory
  and leaves a CHOOSER with an empty root and no way out; the gate is in
  `uui_filedialog.c`, not asked of each caller. And **a form label needs
  `UUI_FILL_H`**: its natural height is one text row, so without it the
  box sits at the TOP of a taller row and the caption reads as belonging
  to whatever is above. `uui_label` already centres its text in a taller
  box -- the flag is what gives it one.

  Three more things. **THE OUT-OF-PROCESS CHOOSER IS DELIBERATELY NOT
  COPIED** (`xdg-desktop-portal`, macOS's panel service): it exists so a
  sandboxed app that cannot read the filesystem can be handed one file,
  and there is no such boundary here. **A NESTED LAYOUT NOW TAKES NO
  MARGIN AT ALL** -- it used to read anything <= 0 as the font-derived
  default, so three rows asking for no padding took a third of the
  window's height (the `margin = 1` idiom was the workaround, and is no
  longer needed). A layout laid out as a CHILD contributes nothing
  unless it names a margin, which is Qt's rule for a sub-layout. And **the FILTER is what let
  Image Viewer and Audio Player keep their pinned sidebars**: each is
  still the filmstrip for one directory, and Open is how you reach a
  different one -- which neither could do at all before.

- **EVERY EDITABLE TEXT GETS THE CLIPBOARD KEYS AND A RIGHT-CLICK EDIT
  MENU FROM THE TOOLKIT; A WIDGET FILLS `edit_target` AND NOTHING
  ELSE.** `uui_edit_key()` takes `Ctrl+X/C/V` and the CUA trio
  (`Shift+Delete`, `Ctrl+Insert`, `Shift+Insert`), so `uui_textbox`,
  `utext` and everything built on them have them. The menu (Undo, Redo /
  Cut, Copy, Paste, Delete / Select All -- `ui/uui_editmenu.h`) is ONE
  per process and uapp's: a secondary press over a widget whose
  `uui_widget_ops.edit_target` answers arms it, the release opens it,
  the Menu key and `Shift+F10` open it at the focused field's caret,
  and the router offers it every event first through its `extra` item
  while it is up. The Win32 EDIT control and `QLineEdit` carry this menu
  built in; before it, only Notepad had one.

  Five things follow. **A COMPOSITE DELEGATES**: a find bar, spinbox,
  path bar, option list, name template or file view's rename box
  answers with `uui_textbox_edit_target()` on its inner field, and only
  while the field is showing. **A FIELD THE APP DRAWS ITSELF IS FOUND
  THROUGH THE FOCUS RING** (`uui_textbox_focus_ops` fills the slot too).
  **THE SECONDARY CLICK IS THEN THE TOOLKIT'S** -- the app's
  `on_press`/`on_release` do not hear it, as Qt's accepted
  `contextMenuEvent` stops propagating, so a window's own right-click
  menu cannot open on top. **A CHANGE THE MENU MADE REACHES THE APP AS
  `UUI_REASON_KEY`** on the widget's id, exactly as typing does; an app
  that hand-routes keys into a widget (Boot Manager's text) handles that
  reason too. And **`UUI_EDIT_MASKED` refuses Cut and Copy, while
  `UUI_EDIT_READONLY` leaves only Copy and Select All** -- a routed
  `uui_textview` is read-only unless its app sets `editable`. A paste
  into a field with no line ops takes the clipboard's FIRST LINE, as a
  single-line Win32 EDIT does.

  Not covered: the WM's own fields (the Start menu's search, a desktop
  rename) have the keys but not the menu, because the compositor is not
  a uapp client.

- **A WIDGET'S OWN RIGHT-CLICK MENU IS `uui_widget_ops.context_menu`,
  HOSTED BY uapp LIKE THE EDIT MENU.** The widget fills a
  `struct uui_ctxmenu_src` (`ui/uui_ctxmenu.h`) -- its rows, a `flags`
  callback for ticks and greying, a `run` callback -- for the point it
  owns, and returns 0 elsewhere so the app's own `on_press` still hears
  that click. One menu per process on the router's `extra` slot, asked
  only when no editable text answered first. A row that changed the
  widget reaches the app as `UUI_REASON_RELEASE` with `changed` set on
  the widget's id, which is where it saves. A table header's column
  chooser is the first (Qt's `contextMenuEvent`, `QHeaderView`'s menu).

- **TABLE COLUMNS ARE CHOSEN AND MOVED IN `uui_table`, AND EVERY PUBLIC
  COLUMN INDEX STAYS THE APP'S.** `uui_table_set_columns_mode()` turns on
  the header's checklist and the drag -- `UUI_TABLE_COLS_COLUMN` lifts
  the whole column (Task Manager), `_HEADER` floats only the title --
  and the table keeps its own display order and hidden set, so `cell`,
  `heat`, `compare` and `sort_col` never learn a column moved, as rows
  work through `order`. Column 0 is locked first and shown. **AN ID IS A
  SAVED FORMAT**: the layout saves as ids (`uui_table_columns_save()`),
  so a column is never renamed in its id, and a new column takes a new
  one; a string from an older version loads with the new columns after
  it. Only a drag glides (`uui_anim_ms()`, the user's animation speed);
  a resize or a menu choice moves columns at once. **THE USER SIZES
  COLUMNS IN EVERY TABLE** -- a header divider dragged, or double-clicked
  to fit -- and a width saves with the layout as `id:width`. **PAST THE
  TABLE'S WIDTH THE COLUMNS SCROLL SIDEWAYS** (a bar along the bottom,
  Shift+wheel; a held column scrolls them at an edge) and a stretching
  column keeps ten digits rather than squeezing to nothing; size a
  window's minimum from `uui_table_natural_size()` all the same, so the
  bar is the exception.

- **`uui_splitter` IS THE DRAGGABLE DIVIDER, AND IT OWNS A FRACTION
  RATHER THAN A PIXEL COLUMN.** Qt's `QSplitter`, GTK's `GtkPaned`,
  Explorer's navigation-pane divider. The value is per mille of the
  travel (`UUI_SPLIT_SCALE`), which is what makes a window that got
  wider keep the proportion the user chose instead of stranding one side
  at the width it had when the window was small -- and what makes the
  saved value survive a font change and a different screen. The APP
  supplies the track (`uui_splitter_set_track`) on every layout pass,
  because only the app knows what the two children are and what is left
  after the chrome; the widget answers `pos`/`before`/`after` from one
  piece of arithmetic, so a caller using two of them cannot disagree
  with itself.

  Four things to know. **A DRAG IS A DELTA FROM THE PRESS, never the
  pointer's absolute position** -- the handle then follows the pointer
  exactly whatever margins and gaps sit between the track's origin and
  the band, which is what lets one widget serve File Manager's
  hand-computed rects and System Settings' `uui_layout` row (where the
  layout inserts a gap on each side of the band, and an absolute mapping
  would offset every drag by one gap). **THE MINIMA ARE THE WIDGET'S,
  not the app's to re-check**: a pane dragged to nothing leaves no
  handle to drag back. **A DOUBLE CLICK RESETS IT** to `def_frac`, KDE's
  escape hatch from a bad drag. And **the band is the HIT ZONE and is
  wider than the line drawn in it** -- a one-pixel target is not a
  target, which is why every real splitter's handle is a few pixels of
  otherwise empty strip.

- **A LAYOUT CHILD'S SIZE CAN BE PINNED FROM OUTSIDE: `uui_item.main_size`.**
  Non-zero overrides what that child's `natural_size` asked for, along
  the container's stacking axis only -- CSS's `flex-basis`, QSplitter's
  `setSizes()`. It exists because a divider's whole job is to own a
  size the widget beside it would otherwise choose, and the alternative
  -- a `set_width()` on `uui_sidebar`, then on `uui_tree`, then on
  `uui_listbox` -- is that one answer written once per widget type.
  **It is the LAST field in `struct uui_item` on purpose**: six apps
  initialise that struct positionally, so a field inserted in the middle
  silently renumbers every one of them (and the compiler only says
  `-Wmissing-field-initializers`, which is not the error it deserves).
  Those arrays are designated-initialiser now, which is the real fix.

- **A CONTROL BELOW THE FOLD IS UNREACHABLE, not merely hard to hit.**
  A scroll view with a `hit` clips its children from ROUTING, so a press
  never reaches a child outside the viewport -- correct, and the reason
  a tool must scroll before clicking rather than aiming at unscrolled
  coordinates, where it gets silence rather than an error. An app driven
  by tools should report a control's rect whenever it MOVES (a page
  change and a scroll alike), not only when a page changes. **And the
  clip is at the VIEWPORT EDGE, so a control STRADDLING it is half
  routable**: System Settings' mouse-speed spinbox stepped up and never
  down for as long as a tool scrolled it until it was merely visible,
  because its lower half -- the down stepper -- hung past the scroll
  view. Scroll until the whole rect is inside, not until the top of it
  is.

- **`on_draw` RUNS BEFORE THE WIDGETS; `on_draw_over` RUNS AFTER -- AND SO
  DOES A REPORT OF WHERE A WIDGET IS.**
  `uapp_window.c`'s `top_paint()` order is "clear, then the APP's own painting, then the
  widgets, then overlays", and it is that way deliberately: an app whose
  first line clears the surface -- the natural thing to write -- can
  then only ever wipe its own backdrop, which is a bug that shipped
  twice before the order was fixed. **So anything that must appear ON
  TOP of a widget goes in `on_draw_over`.** System Settings' System
  Information page painted from `on_draw`, the scroll view filled its
  rect straight over it, and the page came up EMPTY with the title,
  sidebar selection and status bar all still correct -- which reads as
  a data problem, not a paint-order one. Its own comment had asserted
  the opposite order, which is what made it invisible.
  **A layout report goes in `on_draw_over` for the same reason**: a
  `uui_scrollview` places its children AS IT DRAWS THEM (a glide's
  displacement, `sv_children_begin()`), so rects logged from `on_draw` are
  the frame before's -- and a glide's last step is reported only if
  another frame follows. System Settings' gallery cards lagged so, and
  `settings_gallery_test` sampled a settled screenshot one card row off
  its rects. `uapp_log_layout()` called from `on_draw` has the same lag
  for anything inside a scroll view.

- **`uui_progress` IS A JOB'S PROGRESS; A NEGATIVE VALUE IS BUSY, NOT
  ZERO.** `userland/libs/ui/uui_progress.h`: a track and a fill in per mille,
  control-height, stretched by its row (`UUI_FILL_W`). Not `uui_meter`'s
  bar, which is one row of a READING. A negative value is QProgressBar's
  busy / Windows' marquee -- a sliding block for work whose total is not
  known yet -- and it is distinct from 0, which says "none done"; call
  `uui_progress_tick()` from `on_tick` to move it. No `hit`, and its
  `describe` reports the value so a test can check the pixels against
  it (System Update and `tools/tests/gui/sysupdate_test.py`).

- **`uui_meter` IS THE READING WIDGET, AND IT RESERVES EVERY ROW IT
  COULD USE.** A caption, a big number in its own font, a unit, an
  optional detail line and an optional bar -- `userland/libs/ui/uui_meter.h`.
  It takes no input (no `hit`), because a reading is not a control, and
  the strings are POINTED AT rather than copied, like `uui_label`'s. The
  rule to know: **its height does NOT depend on which strings are set**,
  because a meter's content is a value that CHANGES -- counting the
  non-NULL ones gave Disk Mark's tiles a two-row box at layout time and
  four rows of content the moment a result arrived, drawn straight
  through the border. The big number's font is a field on the widget for
  the same reason `uui_label`'s is: `natural_size()` is asked long before
  any painting, so a value measured in one font and drawn in another
  lands in a box sized for something else.

- **LONG WORK BELONGS IN A CHILD PROCESS, NOT IN A GUI CLIENT'S EVENT
  LOOP.** The compositor pings every client
  (`WM_PING_INTERVAL_DEFAULT` / `WM_PING_TIMEOUT_DEFAULT`), so a client
  that blocks through a long job reads `(Not Responding)` for the
  duration. **Slicing it across `on_tick` is NOT enough** -- a slice can
  only be bounded between UNITS, and one unit here was a 1 MiB transfer,
  which was 1024 syscalls against the 1 KiB `SYS_WRITE_MAX` of the time.
  Disk Mark
  shipped with a 120 ms slice budget that never got to run. Spawn a
  `/bin` program and poll it (the File Manager's `/bin/cp` pattern);
  the work is then also reachable from a shell, which is a different and
  more honest measurement. Three consequences: **a polled report is a
  SNAPSHOT, not a log** (`sys_read` carries 1 KiB, so appended results
  land past where a poller ever reads -- that showed as "Done." with
  empty tiles); **the poll is itself I/O**, so use ~500 ms rather than an
  animation cadence, which halved the numbers; and `uapp_busy_begin()`
  stays for work that is slow and SHORT.

- **A WIDGET ARRAY IS DECLARED TWICE, AND BOTH ARE LOAD-BEARING:
  `uapp_desc.layout` SIZES AND DRAWS, `uapp_desc.widgets` GETS INPUT.**
  Declaring only the first is a window that renders perfectly and cannot
  be clicked, with nothing anywhere to say so. Pass the SAME
  `struct uui_item` array to both (the router recurses into nested
  layouts through `uui_widget_ops.children`). And **a lone routed button
  reports its CLICK through `on_action` with the button's CODE**, exactly
  as a `uui_button_group` does -- never through `on_widget` (the next
  section's rule).

- **`uui_label` WRAPS ONLY IF ASKED, AND THE CALLER RESERVES THE ROWS.**
  `uui_label_set_wrap(l, rows)` is Qt's `QLabel::setWordWrap` and
  GtkLabel's `wrap` -- opt-in, because most labels are a word or two in
  a control and wrapping one would look broken. The height still comes
  from `rows`, NOT from the text: a real toolkit asks "how tall are you
  at this width?" (Qt's `heightForWidth`) and needs a second measure
  pass through the layout, which this does not have.

  **RESERVING A ROW FOR EVERYONE IS NOT THE ANSWER.** Turning wrapping
  on for every description with a flat two rows made nine descriptions
  in ten a row taller than they need, and that was enough to push the
  last control of a page BELOW THE SCROLL FOLD -- where it is
  unreachable, not merely awkward. Compute the rows from the text and
  the width instead.

  **And that computation belongs to the APP, once per page.** It does
  not break the `natural_size` rule, which forbids a widget measuring
  itself from where it currently IS during layout; this is the app
  deciding what to ask for before layout runs. Two wrong cadences were
  tried first: every frame relayouts under the user and resets the
  scroll position, so a long page cannot be scrolled at all; once per
  APP fits only whichever page opened first, because every later page's
  labels are laid out for the first time when it opens and so report a
  width of 0. Once per PAGE is the one that works.

- **`uui_label` is the caption widget** (`userland/libs/ui/uui_label.h`) --
  one line of text the LAYOUT reserves a row for, with no behaviour and
  **no `hit`**, so a click passes through to whatever is behind. Reach
  for it instead of painting a caption in `on_draw`: that runs AFTER
  the toolkit paints widgets, so hand-drawn text lands ON TOP of a
  control, and reserving space by hand leaves content sliding under it
  the moment the page scrolls. Its natural HEIGHT does not depend on
  its text (`rows`), or a caption changing would reflow the page.

- **`uui_sidebar` IS THE NAVIGATION WIDGET; `uui_tree` MODELS CONTAINMENT.**
  They look alike and behave nothing alike. A sidebar's HEADING is a
  caption: bold, no indent, and unreachable by mouse, hover, selection,
  arrow keys or the focus ring -- five places that all route through one
  `is_item()` predicate so they cannot drift apart. A tree's parent is a
  destination that can be collapsed. Every desktop that ships a settings
  sidebar (KDE, GNOME, macOS) ships a flat list with inert headers, not
  an outline view; System Settings uses `uui_sidebar` for that reason.
  A sidebar deliberately has no collapsing and no second level of
  nesting; a HEADING may carry an icon (see the icon-cache entry).

- **`uui_tree` models containment** (`userland/libs/ui/uui_tree.h`) --
  rows at a DEPTH with collapsible parents. **The nodes are the app's
  flat `const` array**, each carrying its depth; the widget derives
  parent/child from the depth run, so there is no allocation, no
  ownership and no teardown -- the same call `uui_menubar`'s const menu
  trees make, and still right now that ring 3 has `malloc`. Five things
  to know. **The easy path is three lines** (declare nodes, read
  `uui_tree_selected_id()`): everything starts expanded with row 0
  selected. **An app stores an ID, never a row** -- rows move as things
  collapse -- and `uui_tree_select_id()` EXPANDS whatever was hiding the
  node, because selecting something invisible looks exactly like doing
  nothing. **Collapsed state is a BITMAP on the widget**, not a flag on
  the node, since the nodes are the caller's `const` array -- and it
  covers only the first `UUI_TREE_MAX_NODES`, so a longer outline
  declares its parents (the lazy kinds below) and owns its expansion, as
  the Hex Viewer's structure map does. **The
  expander toggles without navigating**, because exploring a section is
  not choosing it. And **`natural_size` counts every node, collapsed or
  not** -- a tree that shrank when collapsed would make the layout
  twitch under the user's own click.

  **A LAZY tree declares its parents instead of deriving them.**
  `UUI_TREE_CLOSED`/`UUI_TREE_OPEN` on `uui_tree_node.kind` mark a node
  whose children are simply ABSENT from the array until the app puts
  them there -- so parenthood cannot come from the depth run and has to
  be said. An expander click on one reports through
  `uui_tree_set_on_toggle()`'s callback and flips NOTHING: the app
  relists, rebuilds the array and calls `uui_tree_set_nodes_keep()`
  (set_nodes, but keeping the scroll position), and the new array's
  `kind` is the new truth -- GtkTreeView's
  test-expand-row/row-expanded split with the model left out. The
  collapse bitmap and its 64-node cap apply only to derived
  (`UUI_TREE_AUTO`) nodes, so a lazy tree may exceed
  `UUI_TREE_MAX_NODES`. Re-selection after a rebuild is the APP's, by
  its own key -- the File Manager keys on the PATH, because node ids
  are slots and a rebuild renumbers every slot. See
  `docs/decisions.md`.

- **A GALLERY'S PICTURE IS THE CALLER'S PAINTER, AND `Preview=` NAMES IT.**
  `uui_gallery` draws the cards -- the soft accent selection (a FILL, no
  edge), hover, the label, and the focus ring only after Tab or an arrow
  key, never after a click (Windows' focus-visible rule) -- and calls `draw_tile(surface, i, x, y, w, h, ctx)` for each
  tile, clipped to it; it knows nothing of what it shows. In System
  Settings a `Widget=gallery` setting's `Preview=<word>` picks the
  painter from `set_preview.c`'s table (`cursor`, `picture`, `live`,
  `colour`, `saver`, `font`, `fontmono`, `winmove`, `winresize`,
  `shadow`, `seethrough`, `theme`, `placement`, `iconsize`,
  `menuspacing`, `corners` -- a new picker adds a row), read
  by the app itself with
  `uschema_text_word()` -- no ABI field carries it. A painter that
  decodes anything CACHES it per page (`preview_reset()` from
  `open_group()`): the page repaints on every hover. A gallery stages
  like any choice control, so Apply/Reset are unchanged, and the app
  logs `settings: gallery <slot> <name> card <i> x y w h tile <0|1>
  shown <label>` (content-relative) for a test.

- **A FOCUSED `uui_button` PRESSES ON SPACE OR ENTER, AND A DISABLED ONE
  REFUSES FOCUS.** A NULL `accepts_focus` means "yes", so a button with no
  focus slots sat in rings it could neither show nor act on. Its ring is
  drawn OUTSIDE the face, or an accent (primary) button hides it.

- **`uui_table` is the multi-column widget** (`userland/libs/ui/uui_table.h`)
  -- columns with per-column width (in CHARACTERS, or 0 to stretch) and
  alignment, a header, selection, scrolling. **It PULLS its rows through
  a callback and stores none of them**: Task Manager re-reads the
  process table several times a second, so there is nothing cached to go
  stale (ring 3 having `malloc` now changes nothing here). Sizing is
  derived, so a resizable window reflows with no arithmetic in the app.
  See `docs/decisions.md`.

- **Editable text has ONE implementation of what editing means**
  (`userland/libs/ui/uui_edit.h`): the caret, the selection and the keymap --
  Ctrl+A, Shift+arrows, typing replaces the selection, Backspace and
  Delete remove it -- with STORAGE delegated through four accessors, so
  the single-line `uui_textbox` and the multi-line `utext` share
  behaviour without sharing a buffer. Same split as
  `kernel/lib/klineedit.c` kernel-side. Don't add a keymap to a widget:
  add the accessors and call `uui_edit_key()`. It deliberately declines
  Enter (a field commits, a document inserts a newline) and declines
  Up/Down unless the caller supplies line accessors.

- **A ring-3 app does NOT route mouse input to its widgets -- the
  toolkit does** (`userland/libs/ui/uui_route.h`). Declare
  `uapp_desc.widgets` (a `struct uui_item[]`, each with an app-chosen
  `id`) and the library hit-tests them, delivers
  press/motion/release/wheel, and holds a **pointer GRAB** so a drag
  keeps reaching the widget that started it. The app gets
  `on_widget(a, id, reason)` and reads the new value from the widget
  (`uui_dropdown_selected()`, `cb.checked`, `list.selected`). **Do not
  hand-dispatch input in a new app** -- a widget an app forgets to
  forward is not an error: it draws perfectly and does nothing, which
  is how `uui_listbox` shipped an undraggable scrollbar. Two things to
  know: a widget with a popup declares `overlay_active` so it is
  offered presses before anything is hit-tested (input order is the
  reverse of draw order), and **the wheel goes to the widget under the
  cursor**, so a test has to park the REAL cursor first
  (`DebugConsole.warp_cursor()`; `gui move` lasts one WM iteration).

- **The toolkit DRAWS the declared widgets too, popups last.** A widget
  owns its colours (defaulted from the theme at init), exports a `draw`
  slot, and `uapp` paints every item in `uapp_desc.widgets` before
  calling `on_draw` -- which an app needs only for painting the toolkit
  has no widget for. `uui_item.hidden` removes a widget from BOTH the
  picture and hit-testing, which is how an app shows and hides a
  control. Note `struct uui_item` is initialised with DESIGNATED
  initialisers (`.ops`, `.widget`, `.id`): positional ones silently
  re-bind when a field is added, and adding `hidden` did exactly that
  -- every widget's id landed in `hidden`, and the compiler's
  missing-initializer warning was the only thing that noticed.

- **`uui_radio_list` arms on press and COMMITS ON RELEASE**, restoring
  the previous row if the pointer left the list -- the rule
  `docs/gui-guidelines.md` states for every control. Two traps came out
  of adding it. The router only names a widget to the app when that
  widget HAS a `release` op; and `press` must return non-zero on ANY
  hit, because the router takes its pointer grab only when press does --
  with 0 for the already-selected row, that one row silently loses its
  release. **An app must honour `reason`**: discarding it applies a
  setting on every pointer-motion event, which froze the desktop for
  seconds and exposed the `fs_read()` bug above.

- **AN APP'S OPTIONS WINDOW IS `ui/uui_prefs.h`, AND ITS OPTIONS FILE
  IS ONE `base/uprefs.h` TABLE.** A sidebar of pages, "Caption: control"
  rows, Defaults / OK / Cancel, modal, nothing applied until OK. The file
  is a table -- key, struct field, type, range or words, default -- that
  load, save and Defaults all walk, so they cannot disagree; an option
  that is only a key is then one table row and one BOUND window row
  (`uui_prefs_check`/`_choice`/`_number`, by `offsetof`), which the
  window fills, resets and reads back itself, with a value map where a
  segment is not the value ("On | Off" over `wrap=1`). Only what a table
  cannot say stays the app's: a gallery, a chooser, a key bound in
  another file, a size whose 0 means "the desktop's". KDE's KConfigXT
  and GNOME's `g_settings_bind()` are the shape. Checkboxes STACK, one
  row each with an empty caption -- two side by side ran off the window
  -- except a bound one `uui_prefs_also_check()` puts beside its
  partner. A control with no caption that asks for `UUI_FILL_W` (a
  list, a card) takes the page's whole width instead; add `UUI_FILL_H`
  and it takes the spare height too, for the window is RESIZABLE: its
  page scrolls below its natural height, so the floor is the widest
  page's width by a few lines, and text fields and dropdowns stretch. Notepad, Screenshot, Terminal, the File
  Manager and Retro Launcher all use it. A size for a monospace face
  comes from `ui/umonofont.h`.
  `tools/tests/gui/notepad_options_test.py`, `screenshot_options_test.py`.

- **A POPUP CHOOSES ON THE RELEASE, AND ONE CLOSED UNDER A PRESS OWES
  THAT PRESS A RELEASE.** `uui_dropdown` arms a row on the press and
  picks it on the release (Windows', Qt's and GTK's combo boxes), which
  also gives press-on-the-box, drag, release. It picked on the press and
  closed its popup, and the compositor sends no release to a surface
  that is gone (nor does `wl_pointer`) -- so the app heard the change
  only at the next release anywhere, and System Settings' Apply stayed
  dead until the background was clicked. uapp now remembers a primary
  press on a popup (`g_press_slot`) and, if that popup closes before the
  release, delivers the release itself AFTER the event that closed it
  (`owed_release()`), never re-entering a widget mid-call.
  `settings_test.py`'s "clicking a dropdown row stages it".

- **`SYS_FS_GENERATION` is how ring 3 asks "has the filesystem
  changed?" -- and `SYS_FS_GENERATION_OF(path)` asks it of ONE
  directory, which is what a watcher of one directory should use.** No
  arguments for the first, the counter in RAX; a free poll is the
  entire reason it exists instead of a directory scan. But it moves for
  EVERY change on the disk -- every line `logd` writes -- so a reader
  that rescans on it rescans constantly: `init` re-read all twelve
  service descriptors per wake until 2026-09-28. The scoped one moves
  only when that path or a direct child changes (a hash collision can
  move it spuriously; nothing can make it miss). The compositor itself
  uses `SYS_FS_WATCH` events now. Either says something changed, never
  what.

## A WORKER THREAD MAY TOUCH NOTHING IN TOYKIT EXCEPT `uapp_post()`.

Every real toolkit has this rule and none of them enforce it: AppKit is
main-thread-only, Qt widgets are main-thread-only, GTK the same. Toykit
is no different and cannot be -- the widget tree, the canvas and the
window buffer are all plain process memory that the main thread may be
reading at the instant a worker writes.

So the division is: **a worker computes into memory it owns and posts
two numbers; the main thread runs the callback and touches the widgets.**
`uapp_post(a, a0, a1)` wakes this program's own event loop and
`uapp_desc.on_user` receives the pair on the main thread. Two numbers
rather than a pointer because an event is a MESSAGE -- fixed-layout and
readable in a log, the same reason the protocol spells every other event
out field by field. A worker with a bigger result puts it somewhere both
threads agreed on and posts an index.

**The wake is why this exists at all.** A Toykit app blocks in
`SYS_WAIT_EVENT`, so without a post a worker's completion is only
noticed on the next `tick_ms` -- which trades one polling cadence for
another, and the cadence is the thing worth deleting. Qt's `postEvent`,
GTK's `g_idle_add`, Win32's `PostMessage` and the eventfd a Wayland
client puts in its poll set are all the same mechanism.

**POSTS AND THE COMPOSITOR'S EVENTS TAKE TURNS** when both are waiting
(`next_event()` in `uapp.c`). Posts used to go first every time, and a
worker posting faster than the main thread handled them held the user's
input back -- w16 playing a program's recorded pointer moves kept a
click waiting until the playback paused. A worker that posts a stream
should still post the LATEST state and not a queue of them (w16's
`w16_post_pointer()`): turns keep input moving, they do not make a
backlog cheap.

**A CLIENT MAY POST ONLY TO ITSELF, AND ONLY `WIN_EV_USER`.**
`WIN_REQ_EVENT_PUSH` is otherwise compositor-only, because it is the one
request that reaches across processes and a client synthesising a
keystroke into another program would be the end of the protocol's access
control. Restricting the TYPE as well as the target is what keeps that
true of a client's own queue too: a stray self-post can never be
mistaken for input.

**AND LONG WORK STILL USUALLY BELONGS IN A CHILD PROCESS.** This does
not replace the `/bin` pattern -- Disk Mark spawning `/bin/diskbench`
and the File Manager spawning `/bin/cp` are still right, because a
`/bin` program is independently useful and independently testable where
a thread is neither. The case for a thread is work whose RESULT must
live in the app's own memory: a decoded image is the example, since
handing one back through a pipe that carries 1 KiB a read is absurd.

## A MENU BAR IN AN APP WITH ROUTED WIDGETS MUST BE `uui_menubar_ops`.

`uui_menubar` has two interfaces now and picking the wrong one is a
silent bug rather than a style choice.

The HAND-ROUTED one is what Minesweeper uses: the app owns its
`on_press`/`on_motion`/`on_release` and calls `uui_menubar_press()` and
friends from them. That is correct for an app whose other controls are
hand-drawn -- Minesweeper's board is a grid it paints itself -- and it
declares no routed widgets at all. Notepad was the other one and is not
any more; its bars and its file dialog are routed now.

**AN APP THAT DECLARES `uapp_desc.widgets` MUST USE THE OPS TABLE
INSTEAD** -- `tools/checks/check_key_routing.py` fails the build on the other
pair now, after Image Viewer and Player shipped it (a click on a popup
row re-selected the list row beneath and decoded the file again) --
because a popup drops down OVER whatever is below the bar and
`uui_router_press()` runs before the app's own `on_press` (`uapp.c`).
Hand-routing there means a click on the File menu's first row ALSO lands
on the widget underneath it -- in Terminal, on a tab. That is the exact
problem `uui_widget_ops.overlay_active` exists to solve: a widget
claiming an overlay is offered every press first, with no hit test. The
popup is painted from `draw_overlay`, which `uui_router_draw()` runs
after every widget's `draw`, so the z-order comes out right with nothing
for the app to sequence by hand.

The one wrinkle is how a commit gets out. The ops `release` slot returns
only "did anything change", so there is nowhere for a code to come back
through: the widget PARKS it, and the app takes it with
`uui_menubar_take_code()` when the router names the widget through
`uapp_desc.on_widget`. Taken once and cleared, because a redraw must not
replay a command.

**KEYS ARE STILL THE APP'S.** There is no `key` slot on the table, so
F10 and the arrows are handled in the app's own `on_key` through
`uui_menubar_key()` -- which also means an app is free to decide that an
open menu outranks whatever else wants the keyboard. Terminal needs that
ordering explicitly: every key it does not claim is a byte for the shell.

**A HIDEABLE MENU BAR NEEDS A WAY BACK, AND F10 IS IT.** Terminal's
menu bar is HIDDEN by default and View > Menu Bar hides it again once
shown (in a terminal a row of chrome is a row of the product), and F10
REVEALS a hidden bar as well as opening it, so the toggle is never a
one-way door. The bar's ☰ button holds every menu command, so a hidden
menu bar hides none of them. Konsole's own
Ctrl+Shift+M is unavailable here: Ctrl folds `M` to 0x0D, so the binding
would be indistinguishable from Shift+Enter (`api/keyboard.h`).

## A TOOLBAR PRESENTS THE MENU'S COMMANDS, AND ONE `item_flags` ANSWERS FOR BOTH.

`userland/libs/ui/uui_toolbar.h`. An item is an icon name, a tooltip and a
CODE -- the same code its menu item commits -- and enabled/latched
state is asked through the SAME `item_flags(int code)` callback the
menu bar uses, so a latched button and a ticked menu item cannot
disagree (Qt hosts one QAction in both places; this is that shape
without the object -- see `docs/decisions.md`). A checked item draws
PRESSED-IN via `uui_state_bg()`, the latched look every desktop gives
a view toggle; a disabled one takes no hover and no click, but KEEPS
its tooltip -- Windows' and Qt's do -- with the app's `why(code)`, when
it sets one, as a second line saying what stands in the way (Disks:
`refusal()`, "Unmount it first").

**Tooltips ride the app's tick.** Hover records when it started,
`uui_toolbar_tick()` called from `on_tick` says when to repaint, and
the tip draws from `draw_overlay`, slid inward at the surface's edges.
An app that never ticks gets working buttons and no tooltips. Commits
are PARKED (`uui_toolbar_take_code()`), the menu bar's arrangement and
for the same reason -- the ops `release` slot can only say "changed".
First caller: the File Manager (Up/Refresh and the four View toggles,
with Up greyed at the root through the same flags callback).

## A CONTROL THAT CANNOT ACT IS GREYED, NOT OFFERED -- AND `item_flags` ANSWERS FOR EVERY COMMAND THAT CAN FAIL TO APPLY.

A button, a toolbar icon or a menu row that is clickable and then does
nothing is a small lie, and the commonest one a new app tells. Help
Viewer's magnifier kept offering "larger text" after the text could grow
no more (2026-10-21): the click did nothing, and nothing said why. The
answer is the one Windows' menus and Qt's `QAction::setEnabled` give --
the control reads disabled, takes no hover and no click -- and here it is
the `item_flags(int code)` callback the toolbar and the menu bar share
(the section above), asked on every draw.

**For each command in a new app, ask "when can this not act?" and say it
in `item_flags`.** The usual answers: Back and Forward with no history;
Up at the root; Save and Revert with nothing changed; Copy and Cut with
nothing selected; a command about the selected thing with nothing
selected; Zoom in and out at their limits, and Reset zoom at 100%;
Delete on an empty list; Undo and Redo with nothing to undo or redo. A
bound that clamps silently (`set_zoom()` clamping) is the same bug one
layer down: grey the control that reaches it.

`tools/checks/check_control_states.py` enforces the half it can see: every
`uui_toolbar_init()` / `uui_menubar_init()` given its items needs an
`item_flags` assignment in the same file, one per bar (a context menu
built later, `uui_menubar_init(&ctx, 0, 0)`, is not counted). It fails on
a bar with none. The waiver is `flags-ok: <why every command always
applies>` -- a REASON, not a comment. What it cannot see is whether the
callback answers for every command that can fail to apply; that is for
the person writing the app and the reviewer reading it. Audited when it
was written: Theme Editor (Save and Revert, when not dirty), Device
Manager (the device commands without a device, Load and Unload by what
the driver allows) and Crash Reports (Open, Copy and Delete with no
report) had it wrong.

## TEXT A PERSON READS IS SELECTABLE AND COPYABLE -- THE TEXT CURSOR OVER IT, THE HAND OVER A LINK, A RIGHT-CLICK MENU.

If an app puts a body of text on screen -- a document, a topic, a log, a
manual page, a details pane -- the person looking at it can drag over
part of it, press Ctrl+A for all of it, press Ctrl+C, and right-click for
a menu. Read-only is not a reason: a browser's page, a PDF and Help are
all read-only and all selectable. Help Viewer (`ui/uui_helpview.c`) is
the worked example; the parts that were not obvious:

- **SELECT IN READING ORDER, BY LINE -- NOT BY `y`.** Items on one line
  differ in `y` with their font (a smaller `F1` in a sentence sits lower),
  so sorting by `y` put it after the full stop and the copy lost it. Give
  every laid-out item its LINE's top (`ly`) and sort by (region, line, x).
- **A press on a link follows it on release; a DRAG from the same press
  selects.** Arm the link on press, cancel it once the pointer has moved
  past a few pixels, and let the release follow only an armed link
  (`docs/gui-guidelines.md`, "Press, then commit on release").
- **THE POINTER**: the text cursor (`WIN_CURSOR_TEXT`) over text, the hand
  over a link and NOT the text cursor there, the arrow elsewhere. Verified
  by `DebugConsole.cursor_shape()` after `warp_cursor()`, which gives the
  compositor's RESOLVED shape (text 4, hand 7) -- a screenshot of the
  sprite is not a test.
- **THE MENU is the widget's own, through its `context_menu` slot**
  (`ui/uui_ctxmenu.h`): Copy (greyed with no selection), Select All, and
  over a link Open first. Rows that are about the app -- Back, Forward --
  are handed to it with a `take_command()` after the widget reports a
  change, so the widget does not know what history is.
- **Copy with no selection copies the whole document** from the toolbar
  button and Ctrl+C; paragraphs go on separate lines and a wrapped line
  joins with a space. A drag past the top or bottom scrolls.

The read-only widgets that still have no selection are on the roadmap
(`uui_markdown` and the labels among them): a new app uses one that has,
or adds it to the widget, rather than shipping unselectable text.

## A TEXT FIELD OWES THE TEXT CURSOR, A BLINKING CARET AND ENTER -- WHEREVER IT IS DRAWN, THE COMPOSITOR'S TOO.

Three things a person expects of every field and every dialog, in a
window or drawn by the compositor itself (the login and lock screen, the
Authentication Required dialog, the Start menu's search). Each shipped
missing once from a field the toolkit did not draw (users D2, 2026-11-25):

- **THE TEXT CURSOR OVER THE FIELD**, the arrow off it. A window's widget
  names `WIN_CURSOR_TEXT` itself; **a compositor overlay with a field
  fills its `text_at` slot** (`toywm/wm_overlay.h`), which
  `client_cursor_at()` asks before any other overlay rule.
- **THE CARET BLINKS** (`ui/uui_caret.h`'s one phase, solid after ten
  idle seconds). uapp wakes a window for the flip by itself; the
  compositor wakes for an overlay's only because the same `text_at` slot
  puts it in `wm_overlay_caret_wait_ms()` -- an overlay drawn with a
  caret and no `text_at` shows it SOLID, forever.
- **ENTER IN A FIELD ANSWERS THE DIALOG** with its default button (OK,
  Set, Rename), as Windows' `DM_GETDEFID` and Qt's `setDefault()` do;
  greyed, it does nothing; a focused button keeps its own Enter. A uapp
  dialog window names it in **`uapp_window_desc.default_button`** -- not
  an `on_key` that tests for `'\n'`; `uui_dialog` has its own
  `default_button`. A dialog whose Enter means something more particular
  (a file dialog opening a folder, a renamer committing in place) keeps
  its own handler and says why.

And a picture on a compositor surface is the THEME's icon (`icon_get()`,
tinted), not a glyph built from circles and bars: the login screen's
hand-drawn Restart arrow was the odd one out beside the Leave page's.

Tested: `tools/hostchecks/uitest/default_button_uitest.c` (the rule),
`tools/tests/gui/login_test.py` (all three on the lock screen, Enter in
Settings > Users; the blink check red with the wait hook removed).

## A TAB IS A SESSION, AND `uui_tabs` IS THE STRIP.

`userland/libs/ui/uui_tabs.c` draws a row of tabs and reports clicks; it
knows nothing about what a tab CONTAINS. **The caller owns the array**,
exactly as `uui_fileview` owns its entries, and a label is a pointer the
caller must keep alive -- which is what lets Terminal point one at its
session's own title buffer and have a shell's OSC title appear with
nothing copied.

Three things the widget decides, because getting them wrong is what
makes a tab strip annoying rather than broken:

- **Natural width, capped, packed LEFT; equal shares only once they no
  longer fit.** Konsole's, Windows Terminal's and Chrome's strip -- one
  tab does not stretch across the window. The cost of a width that
  tracks its title is a close box that moves while the pointer travels
  to it, and Chrome's answer is the one taken: **widths are FROZEN while
  the pointer is inside the strip** and recomputed when it leaves or the
  count changes. `UUI_TABS_FREEZE_MAX` caps the table because the widget
  owns no memory; past it the strip simply does not freeze.
- **`hit` is a BOOLEAN.** Returning the index would make tab 0 -- the
  one whose index is falsey -- report as not hit, which is CLAUDE.md's
  standing widget trap and would silently make the first tab unclickable.
- **Close commits on RELEASE**, like every other control here, and it
  matters more than usual because the action destroys something: a press
  dragged off the close box does nothing.

**IN TERMINAL, A TAB IS ITS OWN pty, SHELL, GRID, SCROLLBACK, ALTERNATE
SCREEN AND TITLE** -- Konsole's model, and GNOME Terminal's and Windows
Terminal's. The strip belongs to the application because only the
application can give a tab a terminal's state; WM-level window tabbing
(KDE has it) would make each tab a whole process and could show neither
a shell's title nor its scrollback. Per-tab job control is free: each
shell is spawned `PGID_NEW`, so `Ctrl-C` reaches the job in the tab you
are looking at.

**THE SELECTED TAB IS A LIGHT LIFT WITH AN ACCENT BAR ON TOP.** It
takes the theme's FIELD colour, rounds its top corners and carries a 2px
accent along its TOP edge, the way VS Code marks one
(`tab.activeBorderTop`). **Resting tabs are filled with the theme's
`tab_rest` colour** (`UTHEME_TAB_REST`), darker than the strip's own
ground and than the control face, so the strip reads as wells with one
tab raised out of them.

Both of those are corrections and the reasons are worth keeping. The
accent sat on the BOTTOM edge, where it is a thin line directly above a
terminal's black page and has the least contrast of anywhere it could
be; and resting tabs were left the strip's own colour, so the selected
one was lifted by TWENTY units out of 255 -- which shipped, and was
reported as hard to tell apart with three tabs open. Fifty is the
current lift (resting tabs took a theme colour of their own on
2026-09-02, at the maintainer's request for darker resting tabs) and
`uterm_test`'s c17 has its floor at twenty-five, above what was
reported, because a check that accepts twenty accepts the bug.

**A NEW TAB IS APPENDED, AND THE STRIP'S ORDER IS NOT SLOT ORDER.**
Terminal keeps sessions in a fixed array and RECYCLES slots, so a strip
built by walking that array appends only by accident -- it does so while
slots fill 0,1,2, and stops the moment a middle tab is closed, because
the next new tab takes the freed slot and reappears in the hole halfway
along. `g_tab_slot` is the order of record and `open_tab()` appends to
it, which is what every terminal and every browser does.

**The selection follows the SLOT, not the index**, for the same reason:
closing a tab to the left of the selected one shifts every index right
of it, so clamping an index silently moves the selection onto a
different shell. Only when the selected tab is the one that WENT does
its index become the right answer -- it then lands on whatever took its
place, which is Konsole's behaviour and every browser's.

**And a session's default title carries no number**: it is `Shell`, not
`Shell 3`. The strip numbers by POSITION and the slot is recycled, so
the two disagreed as soon as a middle tab was closed -- the third tab
would read `3: Shell 1`.

**THE TABS ARE NUMBERED WHEN THERE IS MORE THAN ONE**
(`uui_tabs.numbered`): `1: label`, Konsole's `%n: %d` and iTerm2's. It
answers two questions at once -- the highest number is how many there
are, the lit one is where you are -- and it earns its place because
terminal labels COLLIDE by default: every tab in the same directory
reports the same title, and three tabs reading `/` are indistinguishable
however they are shaded. The widget draws it rather than the caller
baking it into a label, because a label is not owned and a shell
rewrites its own asynchronously. The number goes FIRST and the label
takes what is left, so a long title clips and the number never does.

Filling the selected tab with the PAGE's own colour instead -- Windows
Terminal's and Konsole's merged tab -- was built and rejected: against
near-white chrome a terminal's black page makes the selected tab a black
block. See `docs/decisions.md`. Every colour here is the theme's,
which is what that version could not be, since the page colour had to
come from the caller.

**THE `+` IS PINNED AT THE RIGHT END, AND IT TAKES ITS WIDTH BEFORE THE
TABS SHARE WHAT IS LEFT.** `uui_tabs.show_new` plus `on_new`, off by
default -- GtkNotebook's action widget and QTabBar's corner widget, and
the placement GNOME Terminal and macOS Terminal use. Pinned rather than
riding after the last tab (Chrome's, Windows Terminal's) because on an
equal-share strip a button that walks rightward as tabs open is a target
you have to look for. Subtracting its width FIRST is what keeps it off
the last tab's close box.

**ONE TAB STILL SHOWS THE STRIP**, which is a deliberate reversal of
Konsole's default: the strip carries the `+`, and a control that only
appears once you already have what it creates is not a control. The cost
is a row of chrome on a single-shell window; what is bought is a
geometry that does not jump when a second tab opens.

**EACH SESSION HAS A READER THREAD, AND IT TOUCHES ONLY ITS RING.**
Before tabs, Terminal polled one master every 30 ms; N tabs would have
been N polls. A thread per session blocks in a real read, copies into a
single-producer/single-consumer ring and calls `uapp_post()`; the MAIN
thread drains every ring and feeds the parsers. **There is no `tick_ms`
and no `on_tick` left at all** -- the window blocks and wakes only when
something has actually happened. A full ring makes the reader WAIT
rather than drop: dropping would corrupt a screen in a way nobody could
diagnose from the result.

## `uui_dialog` IS THE MODAL QUESTION, AND IT SWALLOWS EVERY KEY WHILE IT IS UP.

A title, up to six rows of text and up to six buttons, centred in the
bounds the app hands it. It draws through `draw_overlay` and declares
`overlay_active`, so it lands on top of the app's widgets without the
app ordering anything, and `uui_dialog_take_code()` hands back the
button's code once.

Four things to know:

- **Its `key` op returns 1 for EVERY key**, not just the ones it uses.
  Behind a File Manager dialog is a listing where a letter seeks and
  Enter descends, so a keystroke let through is a modal that is not one.
- **It commits on RELEASE, and only on the button the press armed** --
  this GUI's rule for every control, `docs/gui-guidelines.md`.
- **A press ANYWHERE is consumed, including outside the box**, and a
  click outside does NOT dismiss. These ask questions whose default
  answer is not obvious, and a stray click is not an answer.
- **`rows` are caller-owned pointers** and must outlive the dialog being
  up; point them at the app's own buffers.
- **`.margin = 0` MEANS "UNSET", NOT "NONE"** -- `uui_layout_margin()`
  tests `> 0`, so a container asking for zero gets the font-derived
  default anyway. A nested layout gets none because `nested` is set,
  not because anyone wrote 0. **AND A SCROLL VIEW'S CONTENT IS NESTED**:
  it is run directly rather than through the ops table, so it used to
  keep the outermost default and the page inside one paid the margin
  TWICE -- once for the window, once again inside it. Task Manager's
  Overview sat 29 px in where its own tab strip sat 14.
- **A ROW IS NOT A GRID. `UUI_GRID` is** -- uniform cells, `cols`
  across, a partial last row simply leaving cells empty. A column of
  rows sizes each row's height independently and shares each row's
  leftover width among whatever declares `UUI_FILL_W`, so a last row
  holding one tile and a spacer gives that tile its natural width PLUS
  half the leftover -- wider than the cards above it, never the same
  twice, and no spacer needed once it is a real grid.
- **AN ACTIVE OVERLAY DOES NOT YET OWN THE CURSOR, and an app that
  names its own must test for a modal itself.** `uui_router_cursor()`
  falls THROUGH an overlay to the widgets behind it, so the I-beam of a
  text area nobody can click shows over a modal. **So an app that names
  its own cursor must gate it on `uui_dialog_is_open()` itself**, in
  `on_motion` AND where it opens the dialog -- Alt+F4 and the X move no
  pointer, so a motion-only gate leaves the caret until the mouse
  happens to move. Notepad is the worked example. The toolkit fix --
  stop the walk at an overlay, and resolve the app's request per frame
  -- was written, verified in QEMU, and WITHDRAWN when it crash-looped
  `toywm` on bare metal with no mechanism established (`docs/roadmap/bugs.md`,
  `docs/decisions.md`, and the roadmap item). Read those before
  attempting it again, and delete the per-app gates when it lands.
- **`uui_dialog_take_code()` RETURNS -1 ON EVERY PRESS**, because
  `on_widget` runs for the press as well as the release and the dialog
  parks its code only on the release. A `switch` whose `default` acts --
  clearing state, cancelling, closing -- therefore acts on the press,
  half an event before the answer arrives. Take the code, `break` on a
  negative, and only then switch; the menu bar's `if (code > 0)` is the
  same guard. This cost a real bug in Notepad: the press wiped the
  parked action and Don't Save closed nothing, while Cancel looked
  perfectly fine because "do nothing" is what Cancel means anyway.

Its buttons are equal-width, sized to the widest label and then CLAMPED
so the row fits the box -- the row is right-aligned, so an unclamped
sixth button pushes the FIRST one off the left edge and it draws as a
fragment of its own label.

## A LONG FILE OPERATION RUNS ON A WORKER THREAD, AND ITS QUESTIONS COME BACK AS POSTS.

`userland/apps/apps/files/fm_jobs.c` drives `base/ufileop.h` on a `pthread`, because
the alternatives both fail: a loop on the event loop freezes the window
(this file's long-work rule), and a spawned `/bin/cp` cannot report
progress, be cancelled, or be asked anything.

**The worker touches NOTHING in Toykit.** It writes progress into a
block under `g_lock` and calls `uapp_post()`; every widget, every draw
and every decision happens on the main thread. A conflict is posted the
same way and the worker then BLOCKS until the main thread answers.

**The wait is `sys_sleep_ms(30)`, a poll of two ints, not a condition
variable.** It was chosen while `pthread_cond_wait` spun on `sys_yield()`
(until d9369aa9), when a worker parked on one burned a core for as long
as a person took to read a dialog; the condition variable parks on a
futex now, so this call site may move onto one when `fm_jobs.c` is next
touched.

**A no-answer sentinel of `-1` is TRUTHY**, so `while (!answer)` falls
through instantly and the copy proceeds while the question is still on
screen. Write `< 0`.

**A test must not count keystrokes to reach a button.** The app reports
`layout dialog <open> <hot>` for exactly that: stepping one arrow at a
time and confirming `hot` each time is the difference between testing
the dialog and testing keystroke delivery -- one dropped arrow otherwise
commits the button beside the intended one, which passes as the wrong
behaviour rather than failing.

## A WIDGET IS NAMED BY ITS ID, NEVER BY ITS POSITION IN THE ARRAY.

`g_widgets[]` is an app's widget list and `uui_item.id` is what names an
entry. An index derived from the array's LENGTH -- `(g_widget_count -
3)` -- is a number a different file has to keep true, which is the shape
CLAUDE.md's "prefer facts that cannot go stale" rule exists to stop.

It shipped in the File Manager: appending `uui_dialog` shifted three
macros at once, so hiding the tree hid the tree SPLITTER, and hiding the
pane splitter hid the CONTEXT MENU. The visible results were a tree
drawn over the menu bar and a right-click that did nothing in
single-pane view -- neither of them anywhere near the array.

**`tools/checks/check_widget_ops.py` fails the build on it now**, chained forms
included, waivable with `widget-ops-ok: <reason>`. The replacement is a
linear `widget_by_id()` over a dozen entries.

## A DRAG IS A ROUTER SESSION BETWEEN A SOURCE AND THE WIDGET UNDER THE POINTER, AND IT STAYS INSIDE ONE WINDOW

`uui_route.c`'s third rule (2026-09-10). A press is a click until the
pointer moves `UUI_DRAG_THRESHOLD` with the button held; then the grab
holder is asked `drag_start` ONCE, and if it fills a `struct uui_drag`
the grab becomes a drag: every motion goes to the widget under the
pointer as `drag_over` (with a leave, `UUI_NOWHERE`, to the one being
left), the release becomes `drop` on a target whose last `drag_over`
accepted, the source hears `drag_end`, and the app is told with
`on_widget(id, UUI_REASON_DROP)` naming the TARGET -- it reads the
payload with `uapp_drag()` and where from the widget
(`uui_fileview_drop_target()`, `uui_tree_drop_id()`). Esc cancels.
Qt's QDrag/QDropEvent and GTK's drag-motion/drag-drop have this shape.

**THREE THINGS THAT ARE NOT THE APP'S.** The copy/move bit: `d->copy`
is Ctrl held, set by the router, so every source and target agree
(Explorer's rule; Dolphin asks with a menu on drop, which a target is
free to do instead). The ghost: the source's `drag_draw`, painted after
every overlay, because there is no drag cursor shape -- EXCEPT a FILES
drag uapp has exported, whose image is the compositor's everywhere
(`ghost_elsewhere`; below). And the threshold, so a sloppy click never
moves a file.

**A DROP TARGET NAMES WHERE A DROP LANDS, OR THE DRAG IMAGE SAYS
NOTHING THERE.** The compositor's chip reads "Move to Pictures" from the
window under the pointer (`WIN_REQ_DRAG_FEEDBACK`, uapp sends it), and
the name comes from the accepting widget's optional `drop_name` op --
the file view's target folder, the tree's folder row. A new target that
takes files fills it, or a drop there is accepted with no words under
the icon (`docs/decisions/gui-compositor.md`, "The drag image is the compositor's").

**THE TRAP IS THE PRESS.** A plain press used to clear the marked set
on the way DOWN, so a drag could never carry more than one file. The
fileview defers that clear to a release that turned out to be a click
(`deferred_clear`); `drag_start` cancels it. A widget copied from the
fileview inherits the deferral only if it copies that too.

Between WINDOWS is the compositor's, not the toolkit's -- the pointer
leaves the source client's surface -- as `wl_data_device` is Wayland's;
`docs/roadmap/roadmap.md` has it. `tools/checks/check_widget_ops.py` refuses a `drop`
without a `drag_over` and a `drag_start` without a `drag_end`.

## THE TEXT CARET BLINKS FROM ONE PHASE PER PROCESS (`ui/uui_caret.h`), AND STOPS SOLID TEN SECONDS AFTER THE LAST INPUT

A widget that draws a caret asks `uui_caret_visible()` at the moment it
draws it -- `uui_textbox` and `utext` (so `uui_textview`, Notepad) do --
and never keeps a blink timer of its own. The call also RECORDS that a
caret was drawn in this phase, and `uapp`'s wait loop wakes for the next
flip only then; a key or a press anywhere in the process restarts the
cycle on. Windows, Qt and GTK all blink one caret per app, and GTK's
`gtk-cursor-blink-timeout` is copied: after ten seconds of no input the
caret stays SOLID, so an idle window sits still
(`docs/gui-guidelines.md`, "An idle screen must SIT STILL").
`desktop.caret_blink` turns it off. The Terminal's grid cursor keeps its
own `cursor_blink`, since a terminal's cursor is the program's, not a
field's.

**THE TRAP: a flip is due, the repaint draws NO caret (its field lost
focus), and the loop asks for the repaint again forever** -- 100% CPU
in every window that had once had a caret. `uui_caret_wait_ms()` returns
0 ONCE per phase for that reason; a caller must act on the 0 it gets
rather than asking twice.

## `uui_table` GROUPS AND ITS TREE ARE ORDERINGS, AND THE FOLDED STATE IS THE APP'S

`uui_table_set_groups()` and `uui_table_set_tree()` add to the sort, in
one `order`: groups outermost (ascending, never re-sorted), then the
parent tree, then the comparator among SIBLINGS -- so a sorted tree keeps
each child under its parent, as GtkTreeView and KDE System Monitor do. A
group's caption is a VIEW row with no app row: `uui_table_source_row()`
answers -1 for it, keys step over it and nothing selects it. A parent in
another group does not nest, and a cycle is cut rather than followed.

**The table never stores whether a parent is folded.** It asks
`collapsed(row)` and leaves an expander click, or Left/Right, in
`toggled` for `uui_table_take_toggled()`; the app flips its own state,
keyed by what the row IS (Task Manager: the pid), and calls set_rows(). A
row index moves on every refresh, so a table that remembered "row 7 is
folded" would fold whichever process slid into row 7. Cell HEAT
(`uui_table_set_heat()`, 0..255) is shaded in the theme's accent, and
selection outranks it. `tools/hostchecks/uitest/table_tree_uitest.c` covers all of
it with a fixture stored out of screen order.

## A BUTTON'S CLICK IS `on_action`; `on_widget` NEVER CARRIES A COMMAND, AND A HOVER REACHES IT ONLY IF ASKED

`uapp` tells an app about its widgets through two callbacks, and keeps
them apart (`ui/uapp_window.c`'s `tell_app()`). **A lone `uui_button`'s
COMMIT** -- released over itself while armed, or Space/Enter on it --
arrives as `on_action(a, code)` with the button's code; its press, hover
and drag-off reach the app not at all. **Every other widget's change**
arrives as `on_widget(a, id, reason)`. Three rules follow.

- **MOTION reaches `on_widget` only while a button is HELD** (a drag, a
  scrollbar thumb), or for an item flagged `UUI_TRACK_HOVER` -- Qt's
  `setMouseTracking()`, for the one view that needs hover changes (Task
  Manager's table, whose highlight follows its pid across a refresh).
  **So a drag is one call PER MOTION**: work that reads files or
  rebuilds a list waits for a change, never runs on every call
  (`gui-testing.md`, "A DRAG IS ONE `on_widget` CALL PER MOTION").
- **Widget ids are UNIQUE.** `uapp` finds the item behind an id to decide
  which callback it is, so an app declaring one twice is refused at
  startup (`uapp: BUG ... declares widget id N twice`).
- **A lone button needs an `on_action`**, or it is refused the same way
  -- a button nobody hears is a button that silently does nothing.

Before this, buttons reported press, motion and release through
`on_widget` and every app had to filter the reason: Task Manager's
first build sent SIGSTOP four times per click, Settings' options dialog
closed on the hover that opened it, and Crash Reports' table (id 1)
equalled its Open command (1), so every row the pointer crossed opened
a Notepad. `tools/tests/gui/hover_sweep_test.py` hovers every widget of every app
and fails on anything appearing.

## A CLIENT HOLDS ITS OWN MINIMUM: `uapp` CLAMPS A PROPOSED SIZE TO `min_w`/`min_h`

TWS clamps a resize proposal to the minimum a client declared in its
hints -- but a size remembered in `~/.config/windows.conf` is proposed at
CREATE, before those hints arrive, so it can be anything. `uapp`'s
`WIN_EV_RESIZE` handler therefore raises a proposal to `desc.min_w` and
`min_h` before resizing; the client commits its own size (Wayland's
configure rule), and the frame follows the buffer it presents. Task
Manager sets its minimum from the font in `on_size()` (so the minimum is
font-derived), which is why its `uapp_desc` is a static rather than
main()'s local.

## EDITABLE TEXT HAS ONE HISTORY: `uui_undo`, RECORDED BY `uui_edit`

- **Every change to editable text goes through `uui_edit_insert()` /
  `_insert_text()` / `_erase()`**, which record into `uui_edit.undo`
  when it is set. A widget's own entry points call these, never its raw
  ops -- a raw insert is an edit the history never saw, and its undo
  then lands every later step in the wrong place. utext and uui_textbox
  both do; a new editable widget must.
- **The storage is the caller's** (utext's rule). A `uui_textbox` embeds
  512 bytes; Notepad gives each tab 256 KiB. A full history forgets its
  OLDEST steps whole; one edit bigger than it empties it.
- **A load is not an edit**: `utext_clear()`, `_putc()` and `_set()`
  forget the history, and an app that writes the buffer behind utext's
  back calls `uui_undo_reset()` itself (Notepad's load).
- **Dirty is a POSITION**: `uui_undo_mark_clean()` at a save,
  `uui_undo_is_clean()` for the title's star -- never a flag set by
  edits, which cannot be cleared by undoing them.

## `utext` DRAWS A GUTTER, THE CARET'S LINE AND MARKS -- AND EVERY CALL WITH A BOX KNOWS

- **`gutter`, `line_highlight` and `marks` are fields, off by default.**
  Every utext call taking `(x, y, w, h)` subtracts the gutter itself
  (`text_box()`), so draw, hit-test, metrics and reveal cannot disagree;
  a caller passes the same box whether or not it is on.
- **Marks are the caller's sorted, non-overlapping array** (find hits);
  the selection outranks a mark, a mark outranks the caret's line.

## ONE SCROLLBAR LOOK: `uui_scrollbar_draw_overlay()`

- **A scrolling view draws the OVERLAY bar** (docs/gui-guidelines.md's
  scrollbar section, rule 0), through `uui_sbar` (next) or, for the few
  that predate it (the Start menu, Notepad, `uui_markdown`, the grid, the
  log and media lists), directly. Hover is `wide` 0..255;
  `UUI_SCROLLBAR_HELD` while a drag holds the thumb.
- **The column under an overlay bar is the PAGE's colour**, painted by
  the app: the bar draws only its thumb and groove.
- **The bar is FLUSH with its strip's far edge at every width.** An inset
  there left a one-pixel column of field that a whole-widget focus ring
  painted only while the selection was scrolled away -- a gap that came
  and went with the scroll position. `tools/tests/gui/corners_test.py` checks it.
- **`utheme_scrollbars_always()` changes the SHAPE, never the hover**:
  under Always the geometry is the wide one at rest and `wide` only
  darkens the thumb, so a test of hover still sees it.

## A SCROLLING VIEW EMBEDS `uui_sbar`, AND ROUTES ITS POINTER THROUGH IT FIRST

- **The widget owns the position; `uui_sbar` owns the bar** -- its strip
  (`uui_sbar_width()`, reserved while `uui_sbar_shown()`), hover and its
  eased widening, the thumb grab, trough paging. A widget fills it
  (`uui_sbar_place()` + `uui_sbar_set()`, positions from the START) before
  every draw and every event, offers press/motion/release to it first,
  and reads `top` back when an answer carries `UUI_SBAR_MOVED`. All nine
  list-shaped widgets and the Terminal do; `sbar_uitest.c` holds it to the
  guidelines.
- **Draw from a COPY in a const draw**: fill a local `struct uui_sbar`
  from the widget's and draw that -- the easing is a function of time
  since the last hover change, so the copy reads it right. A widget with
  a scroll glide passes PIXELS to the draw (the displacement folded into
  `top`) and rows to the input, which is safe because the grab is a
  screen offset.
- **Place it in the interface face** -- the width is captured at
  `uui_sbar_place()`, from the face selected then.

## `uui_chart` HAS A RUN MODE: `uui_chart_set_fit()`

- **A run, not a monitor**: the whole history across the width, a line
  per series (`uui_chart_set_series()`), labelled phase marks
  (`uui_chart_add_mark()`). Full, it halves its resolution and averages
  `stride` pushes per sample, so the time axis stays uniform. Disk Mark
  is the first caller; Task Manager's monitors stay in the default mode.

## `uui_chart` OVERLAID LINES: `uui_chart_set_lines()`, one ring per line

- **Several live series at once, each its own line, colour and ring**
  -- KDE System Monitor's per-core graph; Task Manager's CPU page is the
  first caller. ALLOCATED, as many as the caller's data has (a
  sixteen-thread machine is sixteen lines), never `UUI_CHART_SERIES`'
  four, which is fit mode's run tags and a different thing.
- **The time axis is FIXED**: a full ring spans the plot, so a resize
  stretches the trace and a line with fewer samples starts further
  right. The main series is not drawn but still filled -- the device
  list's sparkline reads it.
- **Colours are the theme's action palette, resolved at DRAW time**
  (`uui_chart_line_color()`), never a hex chosen per caller; the legend
  under the plot shows each line's name and the caller's reading, with
  `legend_widest` reserving room so it does not reflow. Its describe op
  reports `lines`, `legend` rects and `legend_value` for a test.
  `tools/hostchecks/uitest/chart_lines_uitest.c` is the host test.
- **The legend is MEASURED ONCE** (`legend_memo`) and kept until the
  size, the font, `legend_widest` or a line's words change -- so a
  reading changed IN PLACE must go through `uui_chart_set_line_label()`,
  or the legend keeps the width it had. Every legend rect, the plot and
  the draw ask for it; measuring per ask was n squared a frame.
- **In lines mode no main-series column is hovered**: `uui_chart_drawn()`
  is 0 and `uui_chart_hover_index()` -1. The sample under the pointer is
  `uui_chart_hover_back()` (pushes ago, counting the glide), read with
  `uui_chart_line_recent()`.

## A LIVE CHART GLIDES BY WHOLE PIXELS, ONE SAMPLE BEHIND, ON ITS OWNER'S CLOCK

- **`uui_chart_set_smooth()`**: between samples the trace moves left a
  WHOLE PIXEL at a time, by the share of the interval that has passed;
  the right edge is the PREVIOUS sample's time, so the newest slides in
  and nothing is extrapolated. The value text still shows the newest
  reading. Off is stepped exactly as before.
- **The chart keeps no clock and asks for no frames.** Its owner calls
  `uui_chart_glide(c, now)` when `uui_chart_glide_next_ms()` says the
  offset moves, and repaints when it returned 1 -- never on a frame
  timer, never `uui_anim_request()`. A chart nobody can see costs
  nothing because nobody calls it.
- **Only a column of two pixels or more glides**
  (`UUI_CHART_GLIDE_MIN_Q16`): a narrower one would move its pixel just
  before the sample that moves it anyway. So the main series (a pixel a
  sample), a narrow chart and fit mode step; overlaid lines glide, and a
  caller's own trace through `uui_chart_glide_px()` /
  `uui_chart_glide_wait_ms()` with its own column.
- **It follows `desktop.animations`** (`uui_anim_ms()`, re-read in
  `on_setting`), and stops while the window is SUSPENDED (below) or the
  view is not shown. Task Manager is the first caller: one timer re-armed
  for the next sample or glide step, whichever is sooner. The describe
  op's `glides` is the moves between the last two samples -- once a
  sample, so a test sees the motion without a log line a frame.

## A PARTIAL REPAINT IS `uapp_redraw_rect()`: THE FRAME ON SCREEN, THEN THE RECT

- **For a widget that changes on its own, often** (a gliding plot): the
  back buffer is the front one copied AROUND the rect, the paint is
  clipped to it, `uui_router_paint_rect()` skips every widget wholly
  outside it (four pixels' grace for a focus ring), and the present
  DECLARES the rect as its damage -- exact by construction, so it is not
  measured. GTK's buffer-age repaint.
- **A whole frame always wins**: any `uapp_redraw()`, an event that
  repaints, a lease, a size change or no frame to copy makes it whole.
  Input-driven changes keep calling `uapp_redraw()`.

## A TREE IS FILTERED BY `uui_tree_set_filter()`, AND A FILTERED TREE IS FULLY OPEN

A search field over a tree (Device Manager's "Find a device"; Windows
11 Settings and KDE System Settings put one over their sidebars) hands
its text to `uui_tree_set_filter(tree, text, match, ctx)`. A node shows
when it matches, when something under it does (the path to the match),
or when it sits under a match ("Sound" finds the sound devices). While
a filter is set the tree is FULLY OPEN, whatever was collapsed -- a match
in a closed branch would be no match at all -- and the matching run of
each label is marked in Notepad's find-hit colour. `match` is how an app
searches more than the label (Device Manager's ids, drivers, vendors);
NULL matches the label, case-insensitively. **The filter survives
`uui_tree_set_nodes()`** and is re-run, so an app that relists keeps it;
a selection the filter hides moves to the first match, so the page
beside the tree never shows something the tree does not.

## A PROPERTIES PAGE IS `uui_props`, FILLED FROM A LIST THE COMMAND LINE PRINTS TOO

`userland/libs/ui/uui_props.h`: titled sections of key/value rows in one
scrolling column, a NOTICE box for a problem the page leads with, an
action link per section ("Copy details"), and SLOTS for an app's own
controls -- shown only while the whole slot is in view, never drawn over
the page's edge. **What it shows comes from a library list, not from the
app's draw code**: Device Manager fills it from `udevice_props()`, which
is also what Copy details copies, what `devctl show` prints and what the
hardware report writes -- four readers of one list cannot disagree,
where a pane that formats its own rows drifts from the command line the
first time either is touched. Values wrap at spaces (four lines, then
elide); the layout is measured once per width. Properties' and the File
Manager's `uui_fileinfo` predates it and draws its own sections -- moving
it onto `uui_props` is on the roadmap.

## A DOUBLE CLICK IS JUDGED BY `base/udclick.h`, NEVER BY A WIDGET'S OWN CONSTANT

How soon a second click must follow the first is ONE value,
`system.double_click` (Input > Mouse), read through `udclick_ms()` /
`udclick_ticks()` / `udclick_ns()` -- Windows' `GetDoubleClickTime()`.
Eight widgets and windows once carried their own number, at 300 ms and
400 ms, so the same pair of clicks opened a desktop icon and not a
File Manager row. The value is cached per process and dropped on every
`WIN_EV_SETTING` (uapp) and every settings change the compositor hears
(`wm_watch_setting()`), so nothing re-reads `/etc` on a click. A widget
whose first click does slow work before the second is looked at adds
SLACK to the time, never a time of its own (the File Manager's folder
tree). DOOM's double-click "use" is the game's own and stays so.

## A RUN OF CLICKS IS `udclick_count()`, AND A DOUBLE CLICK'S WORD STARTS AT THE CHARACTER UNDER THE POINTER

Text counts its clicks with `udclick_count()` (base/udclick.h): within
the double-click time and 4 px of the last (Windows' SM_CXDOUBLECLK),
1, 2, 3, then 1 again. Two selects a word, three the line with its
break (`uui_edit_select_word()`/`_line()`, KDE's and Windows' gestures;
a single-line field takes itself whole, and a PASSWORD field always
does -- a word of it would show where its punctuation is). **The word
starts at the character UNDER the pointer, not at the caret boundary a
single click rounds to**: `utext_char_at_point()`,
`ugfx_text_char_at_x()`. The rounding one hands the right half of a
letter, a tab or an emoji to the character AFTER it, so a double click
on the last letter of a word selected the space beyond it, and past a
wrapped row's end it took the next row's first word. A drag after a
double or triple click leaves the selection alone; extending it word by
word is not built.

## A DIALOG THAT ASKS FOR MORE THAN ONE THING HAS ONE `uui_form` BODY

`uui_dialog` routes keys to ONE focused body item and spends Tab on its
own buttons, so a body made of separate field items could never move
between them from the keyboard. `ui/uui_form.h` is one widget that owns
its fields (text, password, checkbox, note), moves between them on Tab
and declines Return, so the dialog's default button still commits.
Labels sit ABOVE fields (Windows 11's and GNOME's dialogs), so a narrow
dialog needs no label column. A password row is masked, is never the
edit menu's target (nothing copies it), and `uui_form_wipe_passwords()`
clears it once it has been sent. Sign in and Add network share
(`ui/uui_netshare.h`) are the first two.

## A VERB'S ICON AND COLOUR COME FROM `ui/uui_verbs.h`, IN EVERY MENU

Copy is `UUI_VI_COPY` in `UUI_VT_COPY` wherever a menu offers it -- the
File Manager's pane, left-pane and command-bar menus and the desktop's
-- through `UUI_MENU_VERB(label, code, accel, COPY)` (and
`UUI_STRIP_VERB()` for Windows 11's leading strip), or `.icon =
UUI_VI_COPY, .tint = UUI_VT_COPY` in the compositor's own menus. Names,
not a lookup, because a menu is a static array. A new verb gets its pair
there first; an icon spelled out at a menu is one that drifts from the
next menu's. Tests pick a context-menu row BY LABEL (the File Manager
logs `files: ctxmenu rows` and `files: placemenu`), never by index: the
strip moves every row below it.

## A `.ui` FILE'S MENUS ARE A TOP-LEVEL `menu #name`, AND THE BUILDER OUTLIVES THE BAR.

`uui_builder_menu(b, "bar", &count)` returns rows the builder allocated --
the same `struct uui_menu_item` tree `UUI_MENU` arrays were -- so a
program keeps its builder for as long as the bar or context menu can
show. Freeing it after `uui_menubar_init()` leaves the bar drawing freed
labels, and nothing fails until a menu opens. Log Viewer keeps its window
in C and only its menus in `logview.ui`; ticks and greying stay
`item_flags`, asked on every draw (`docs/design/ui-files-design.md`).

## A WINDOW DECLARED IN A `.ui` FILE IS LOOKED UP BY NAME, CHECKED ONCE, AND HIDDEN BEFORE `uui_builder_window()`.

A program whose windows are a `.ui` file (`userland/libs/ui/uui_builder.h`,
`docs/design/ui-files-design.md`; the language is the shipped guide page
`data/usr/share/doc/guide/ui-files.md`) keeps its behaviour in C and finds
its widgets with `uui_builder_widget(b, window, name, "table")` -- the
type's WORD, because a composite's object is not its item's widget.
What bites:

- **Check `uui_builder_error()` ONCE, after every lookup and before using
  any of them.** A missing name or a wrong type returns NULL and records
  the error; `uui_builder_run_error()` then shows the file and line. A
  dereference before the check crashes on exactly the edit a person was
  testing.
- **Hide what should not show BEFORE `uui_builder_window()`**: the
  focus ring from `focus=` is built there, and skips a hidden widget.
  Crash Reports hides Reopen for a service this way.
- **A part that shows or hides and gives its room to the rest is `hidden`,
  and the program re-runs `uui_layout_run()` at the top of `on_draw`**
  (Log Viewer's details panel): uapp lays out at open and on a resize
  only, and paints after `on_draw`. Its popups' room
  (`uui_menubar_set_bounds()`, `uui_toolbar_set_bounds()`) is set there
  too.
- **Pages switched while the window is open are a `stack`**
  (`ui/uui_stack.h`), never `hidden` on siblings: layout runs at open and
  on a resize only, so a sibling shown later keeps stale places. Theme
  Editor's frame page drew its three rows on one line that way. Look a
  page up with `uui_builder_page()`, which checks it is the stack's.
- **A dropdown's or listbox's item is read by its `id=`, never its index**
  (`uui_builder_choice()`), and every id the app means is asked for at
  start: the file is for people to reorder and relabel.
- **Every `command=` is in the names table, and a declared bar still owes
  its `item_flags`** -- set it on the looked-up widget.
  `check_control_states.py` counts a `.ui` file's `toolbar`/`menubar`
  lines against the directory's assignments.
- **A spacing the C derived from the font is written in `lh`/`ch`, never
  as today's pixels** -- `gap=0.5lh` for `ugfx_char_h() / 2`, `gap=1ch`
  for `ugfx_char_advance('n')`. The pixel value is identical at the
  default font and wrong at every other size, which no screenshot at the
  default size shows. A size the app draws to (a `custom`'s) stays in C.
- **A wizard is looked up with `uui_builder_wizard(b, window, name,
  S_COUNT)`**, which refuses a file whose step count is not the
  program's, and **a question dialog is a `dialog #name` line beside the
  root**, never an item spliced into the builder's arrays: the builder's
  named entries point into them.

The file lives BESIDE the program's source, named after the program, and
is seeded flat to `/usr/share/ui/`. A `#name` is also the layout log's
name, so renaming one in the file renames it for the tests that drive it.

## A `.ui` WINDOW IS MEASURED BEFORE `on_open`, AND A CONVERSION IS MEASURED WITH `ui_snapshot.py`.

Moving a window from C to a `.ui` file (`docs/design/ui-files-design.md`) is
meant to change nothing a person sees; what bites while doing it:

- **A widget the builder has no type for is an `app #name` place**, its
  ops and widget given through `uui_builder_item()` BEFORE
  `uui_builder_window()`, which refuses one left empty (Help's page, the
  Installer's disk cards) -- never a `custom` the program paints a widget
  into.
- **A builder window is MEASURED BEFORE `on_open`**: uapp lays it out at
  open, before the session font reaches the program, so every widget in
  it -- an `app` place's too -- must survive a measurement at load. A
  program that built its tree in `on_open` gives its own widgets a safe
  init at load and their font-derived sizes in `on_open`; the Installer's
  zeroed `uui_grid` divided by its 0 cell width there.
- **An Options window's row names its setting by `key=`**, and the
  program hands its uprefs tables to `uui_builder_options()` at start,
  beside the lookups -- so a misspelt key is the error window then, not a
  row that saves nothing.
- **A conversion is MEASURED, not looked at**: `tools/dev/ui_snapshot.py
  boot` on the build before and after, then `compare` -- every rect and
  pixel, with the noise of two snapshots of one build printed first.
