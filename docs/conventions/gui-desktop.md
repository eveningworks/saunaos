# GUI: the desktop and its applications

The taskbar, Start menu, tray and desktop, System Settings, the Terminal, the File Manager and the other apps.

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

- **A NEW OR REDESIGNED APP FOLLOWS THE APP DESIGN LANGUAGE** at the top
  of `docs/gui-guidelines.md`: neutral grey chrome, a command bar coloured by
  action role, the content as the hero, soft accent selection, rounded
  shapes, colour by meaning, a full screen with floating controls. The
  Image Viewer is the reference; mock a redesign up before coding it.

- **THE TERMINAL SCROLLS BY WHEEL AS WELL AS BY KEY, AND BOTH MOVE THE
  SAME STATE.** `on_wheel` adjusts the one `g_sb_view` Page Up/Down
  already moved, three lines per notch, clamped at both ends -- a
  terminal that scrolled differently by wheel than by key would be two
  notions of where the reader is. `uapp_desc.on_wheel` and
  `WIN_EV_WHEEL` already existed; the app simply never implemented the
  slot, which is CLAUDE.md's "a slot that is PRESENT and read by nobody"
  from the other direction -- here the toolkit offered it and the app
  declined.

- **TERMINAL IS A TERMINAL EMULATOR, NOT A SHELL WITH A WINDOW.**

  It opens a pty (`SYS_OPENPTY`), spawns `/bin/tosh` on the slave, writes
  keystrokes into the master and paints what comes out. The shell in a
  Terminal window is a REAL PROCESS -- a pid, visible in `ps`, killable,
  reaped when the window closes.

  It used to link `tosh` as a LIBRARY and call `tosh_run_line()` from its
  key handler. That is why `Ctrl-C` did nothing here for so long: a
  window had no console, no foreground group and no terminal to have
  them on. It works now for the SAME REASON it works on the physical
  keyboard -- the key becomes the byte `0x03`, goes to a pty master, and
  `kernel/tty/ldisc.c` recognises it as INTR. Disabling that one function
  reddens the checks in `uterm_test.py` AND in `ctrlc_test.py`, which is
  how "one implementation" is known rather than claimed.

  Three things follow. **The window sends KEYS AS BYTES and decides
  nothing** -- the shell has the line editor, so a Terminal that
  interpreted Ctrl-A would be the second implementation `klineedit.c`
  exists to prevent. **Its screen is a GRID of cells, not a character
  stream**, which is what lets a full-screen program address it --
  `/bin/edit` runs in a window because of this, and scrollback is made
  of rows that scrolled off rather than of a stream. And **it drains its
  child on a 30ms tick, because there is no `poll()`** --
  `SYS_SET_NONBLOCK` is what makes that possible without freezing the
  window, and the real answer is on the roadmap.

- **AN APP'S OWN PREFERENCES ARE THE APP'S, NOT THE SETTINGS REGISTRY'S
  -- `~/.config/terminal.conf` IS THE FIRST.**

  Everything with a knob in this system registers a setting and gets a
  row in System Settings for free (`api/setting.h`), and that stays
  right for what the SYSTEM owns: the font, the wallpaper, the shell.
  A terminal's palette is not one of those. Konsole, GNOME Terminal and
  Windows Terminal all keep theirs in the application, because somebody
  changing a scheme is changing that window and not the desktop --
  and `setting_register()` is the KERNEL's, so following the registry
  here would put a ring-3 app's appearance in ring 0.

  The file is `etc_config`'s format through `base/uconf.h`, so `edit
  ~/.config/terminal.conf` and `config` read it like any other and there is
  no second parser. `userland/apps/apps/terminal/` holds it: the emulator is one
  translation unit, the configuration and the dialog are two more, linked
  in because every `.c` in a program's directory is (`component.mk`).

  Four things to know.

  **A COLOUR SCHEME IS A DATA FILE, NOT SIXTEEN CONTROLS.**
  `/usr/share/terminal/<name>.scheme`, picked by name -- Konsole's
  `.colorscheme`, GNOME Terminal's built-in schemes and Windows
  Terminal's named JSON schemes are all this shape, and none of them
  offers a grid of sixteen colour pickers as the primary UI. There is no
  colour widget here anyway.

  **THE FILE IS IN ANSI ORDER AND A CELL HOLDS A VGA INDEX.** `Color0`
  is black, `Color1` is RED; `enum vga_color` has blue at 1 and red at
  4. `term_scheme_load()` permutes through the kernel parser's own
  `ansi_color()` so a published palette can be copied in verbatim --
  **and `Foreground=`/`Background=` name a `Color<N>`, so they permute
  too** (reading one as a VGA slot put Solarized Dark's foreground on
  light red, which rendered perfectly and was the wrong colour).
  `tools/hostchecks/term_scheme_hostcheck.py` is the host oracle for that, with a
  positive control.

  **CHANGING THE SCHEME REMAPS THE CELLS THAT ARE ALREADY THERE.** A
  cell stores an index and has no "this is the default" bit, so moving
  the default pair from 7-on-0 to 12-on-8 would otherwise leave the
  whole scrollback drawn in two colours the new scheme reserves for
  something else. The two halves move independently, because a coloured
  `ls` leaves an explicit foreground over a default background.

  **CLOSING A WINDOW WITH MORE THAN ONE TAB ASKS, WHICH MAKES Alt+F4
  TWO-PHASE.** `wm_request_close()` takes 0 for "not yet" and a modal
  answers frames later, so the refusal goes out first and the real
  close is a `uapp_quit()` from the dialog's commit. **A TOOL THAT
  CLOSES A TERMINAL CAN NO LONGER ASSUME Alt+F4 CLOSES IT** -- on a
  multi-tab window the key puts a dialog up and nothing shuts;
  `uterm_test.py` closes by PID for exactly that reason, having first
  written a loop that closed nothing and reported it as a spawn
  failure.

  **THE GRID'S FONT IS THE TERMINAL'S AND THE CHROME'S IS THE
  DESKTOP'S.** `font_size = 0` -- the default -- follows the desktop and
  rasterizes nothing; any other value loads a private atlas
  (`ugfx_font_load`, `ui/ugfx.h`'s tier 2). ugfx's font selection is per
  PROCESS, so the grid measures with `cell_w()`/`cell_h()` and `draw()`
  is the one place the selection moves -- the menu bar and tab strip are
  the toolkit's and are drawn after `on_draw` in the session font.

- **THE ANSI PARSER IS THE KERNEL'S, COMPILED TWICE.**
  `kernel/lib/ansi.c` is a pure state machine that knows nothing about a
  screen, so the physical console and the GUI Terminal resolve
  `ESC[4;12H` through the same code -- the shared-source rule, as with
  `geom.c` and `klineedit.c`. A second parser in ring 3 would be a second
  set of answers to "what does `ESC[0m` clear", and the two would drift
  the first time either was extended.

  **Reverse video is resolved IN the parser**, which swaps `fg`/`bg`
  before the caller sees them, so neither terminal has to know the
  attribute exists. **And a background is a RECTANGLE, not a colour
  argument**: `ugfx_draw_string()` blends the glyph's own pixels against
  the background it is given and does not fill the cell, so a status bar
  drawn without an explicit `ugfx_fill_rect()` comes out as dark letters
  on black -- legible, plausible in a screenshot, and wrong. Found by
  reading pixel values.

- **A STRING SETTING GETS A TEXT FIELD IN SYSTEM SETTINGS, AND ITS
  `staged` IS A CHANGED FLAG RATHER THAN AN INDEX.**
  `SETTING_TYPE_STRING` used to draw an EMPTY `uui_radio_list` -- a row
  that looks broken and could only be changed with `config set`, which
  the app's own comment admitted. `CTRL_TEXT` wires `uui_textbox` in as
  a fifth control kind, so every registry client with free text becomes
  editable, not just the setting that prompted it.

  **The trap is `struct slot`'s `staged`/`baseline` pair, which are
  INTS.** A field has no choice list to index into, so it keeps
  `baseline` at 0 and sets `staged` to 1 when the text differs from the
  value the page opened with -- which leaves every `staged != baseline`
  test on the page reading exactly as it did. Only `staged_value()`
  knows the difference, which is what that pair was designed for.

  Two things that had to move with it. **`UUI_TEXTBOX_MAX` is at least
  `SETTING_ABI_VALUE_MAX`** (128 bytes now), with a `_Static_assert`
  tying them together -- a shorter field would silently truncate what it
  was handed, which is a wrong answer rather than a full field. A field
  that needs more -- the Web Browser's address -- asks for it with
  `uui_textbox_set_max()`, which moves its text to the heap; read any
  field through `uui_textbox_text()`, never `.buf`. And **`uui_textbox`
  grew a `disabled` flag**, because it was the only control here without
  one: a setting the registry has made unavailable must READ as
  unavailable, and every interactive slot checks it (pointer AND focus
  ring, since refusing in one leaves the other way in).

  **AND THE SIDEBAR'S PAGE CAP IS REAL.** `MAX_GROUPS` was 16 and one
  new page made 17, which dropped the Kernel category's last page with
  no word said -- caught only because `settings_test.py` asserts that
  page by name. It is 24 now and an overflow is LOGGED, since a missing
  page looks exactly like a setting nobody registered.

- **A SCREENSAVER IS A PROGRAM IN `/bin/wm/savers`, AND THE COMPOSITOR
  OWNS THE CLOCK.** `wm_idle.c` counts ticks since the last input and
  spawns the configured saver as an ordinary FULLSCREEN CLIENT; a saver
  is a directory in `userland/apps/savers/` (its `.c` and a
  `component.mk`) with no Makefile edit, and
  the setting's choice list IS that directory (`choice_dir`), so
  dropping one in gives it a row in System Settings. Three things bite.
  **A saver must declare a non-zero `w`/`h`**: `uapp_open()` refuses a
  window with no size at all, and the symptom is a saver that quietly
  stays a small box in the corner. (`UAPP_RESIZABLE` is no longer what
  gets it fullscreen: a client's own request is honoured either way.)
  **It is KILLED, never asked**, because `wm_request_close()` may be
  refused and this is the one window where that must not be possible.
  And **the timeout of zero is the enable**, so there is no second
  switch to disagree with it. See `docs/decisions.md`.

  **A saver that caches the screen size must re-read it**, because it
  opens at its descriptor's size and is resized to the screen a frame
  later -- two of them built their grid once and covered a 640x480
  corner of a 1280x720 screen, which looks like a saver that half
  works. And **a saver is spawned by anything, not only the idle
  clock**: the compositor recognises a client by its SPAWN PATH and
  adopts it, so System Settings' Test button and a shell prompt both
  get dismiss-on-input for free, and neither can strand the screen.

- **A SAVER'S OPTIONS ARE A DATA FILE BESIDE IT, AND SYSTEM SETTINGS
  GENERATES THE CONTROLS FROM IT.** `/usr/wm/savers/<name>.saver`
  declares what a saver lets you change and `~/.config/savers/<name>.conf`
  holds what it is set to; `userland/libs/base/usaver.h` is the one parser,
  compiled into the saver and into System Settings alike. Adding an
  option is a line of text in the descriptor plus the code that reads
  it -- there is nothing to register and nothing to edit in the settings
  app. That is XScreenSaver's arrangement, where each hack ships an XML
  descriptor of its options and `xscreensaver-settings` builds the
  dialog from it; Windows' is the other one, where a `.scr` run with
  `/c` draws its own dialog, and it puts a whole settings window in
  every saver.

  Five things to know.

  **THE DESCRIPTORS ARE NOT IN `/bin/wm/savers`.** The screensaver
  setting's choice list IS that directory (`choice_dir`), so a
  `starfield.saver` sitting beside `starfield` would become a saver you
  could select and which could not start.

  **THE DESCRIPTOR NAMES ITS OPTIONS IN AN `Options=` LINE**, because
  `etc_config` cannot enumerate a document's keys and hand-walking the
  buffer would be a second parser beside the shared one. That line is
  also the ORDER the controls appear in.

  **AN OPTION IS A BOUNDED INT OR A NAMED CHOICE, AND DELIBERATELY NOT A
  BOOL** -- the settings registry has neither a bool type nor a checkbox
  control, so a toggle is `enum:off,on` and gets the two radio buttons
  every other two-way choice here gets.

  **A VALUE THE DESCRIPTOR DOES NOT ALLOW READS AS THE DEFAULT.** These
  are ordinary text files `edit` can change, and the descriptor is the
  only thing between a typo and a saver asked to draw nine million
  stars. The refusal is in `usaver_load()`, so both callers get it.

  **THE OPTIONS ARE NOT REGISTRY SETTINGS, and System Settings
  SYNTHESISES rows for them** past the registry's own (settings.c's
  `g_saver_base`). They cannot be registered: what a saver offers
  depends on which saver is selected, and that changes while the page is
  open. Only the choice list and the WRITE know an option from a
  setting; everything else -- layout, staging, the focus ring -- is one
  path. Two consequences a change here must keep: the rows are REBUILT
  when the dropdown moves rather than the page being re-opened, or a
  staged timeout above them is silently discarded; and the Test button
  WRITES the staged options before it spawns, because a child process
  reads a file and there is no channel for an unwritten value.

  **And the Test button moved UP when this landed, to sit under the
  chooser.** It was the LAST item on the page, which fitted while the
  Screensaver page was two rows and put it below the fold -- unreachable
  rather than merely awkward -- as soon as a saver's options appeared
  above it. Under the dropdown is where Windows puts Preview anyway, and
  being near the top is what keeps it clear of the fold whatever the
  saver declares.

  **The trap that cost two attempts: A ROOT-LAYOUT ITEM CANNOT CHANGE
  VISIBILITY PER PAGE.** `uapp` runs `uapp_desc.layout` at startup, on a
  resize and on a font change, and at no other time -- so an item there
  whose `hidden` follows the open page is placed ONCE, while hidden, at
  ZERO SIZE, and never placed again. A zero-sized button still draws its
  label, so the symptom is a stray caption where a control should be,
  which points at drawing rather than at layout. A widget whose
  visibility changes with the page belongs in the page's own item list,
  which IS rebuilt and re-run on every page change.

- **A SETTING DECLARES ITS CATEGORY, and the sidebar is generated from
  it.** `struct setting.category` (`api/setting.h`) is a free string --
  `"Appearance"`, `"Input"`, `"Startup"` -- carried to ring 3 on
  `SETTING_OP_INFO`, with NULL becoming `SETTING_CATEGORY_DEFAULT` at
  the ABI boundary rather than in each client. So a setting registered
  anywhere in the kernel gets a sidebar home the same way it already
  gets a System Settings row, and **System Settings holds no list of
  categories any more than it holds a list of settings** -- a table in
  the app is the second source of truth the whole app exists to avoid.

- **Control Panel is now SYSTEM SETTINGS** --
  `userland/apps/system/settings/settings.c`, `/bin/wm/system/settings`, driven by
  `tools/tests/gui/settings_test.py`. Renamed because Control Panel is Windows'
  name and this shows exactly the SETTINGS registry (not facts, not
  tunables). The shape: a searchable `uui_sidebar` of category
  headings and their pages on the left, the page as `uui_setting_row`
  cards, and a footer with Reset and Apply. **The rename left a stale
  `/bin/wm/system/cpanel` on any existing `disk.img`**, because `make
  iso` re-seeds by SYNC -- `make clean-disk && make iso` for a fresh
  image, or delete it by hand.

- **SYSTEM SETTINGS PICKS A SETTING'S CONTROL FROM ITS VALUES**
  (`pick_kind()` in `userland/apps/system/settings/set_page.c`): a `uui_switch` for
  an on/off pair (on/off, yes/no, true/false, enabled/disabled, 1/0), a
  `uui_segmented` for two to four names that fit side by side, a
  `uui_radio_list` inside the card for a few long ones, a dropdown from
  `CHOICES_DROPDOWN_MIN` up. `Widget=dropdown`, `Widget=slider` and
  `Widget=gallery` in `/etc/settings.d` still win; `Widget=radio` now
  means the same as `auto`. A number is a spinbox, a string a field, a key combination a
  capture control, as before.

- **The TASKBAR'S LAYOUT IS ONE FUNCTION, and past a floor it groups by
  app.** `taskbar_layout()` (`userland/apps/system/toywm/wm_taskbar.c`) decides which
  buttons exist, how wide they are and what each stands for; the
  renderer, both hit-tests in `wm_input.c` and the debug console all
  read it. **Do not reintroduce a width constant** -- `win_btn_w()` was
  one, three places walked the list with it, and buttons ran off the
  screen edge and under the clock because no single place could shrink
  them. The fourth walk, in the debug console, had already drifted eight
  pixels, so tests were clicking beside the buttons they aimed at.
  Buttons shrink to a font-derived floor, then windows of one
  APPLICATION collapse into one counted button whose click opens a list
  of them -- `desktop.taskbar.combine` (`always` | `full`, the default |
  `never`) moves that point, Windows 11's "Combine taskbar buttons".
  Anything that still will not fit goes behind an OVERFLOW button at the
  end of the row (`taskbar_overflow()`, counted by `taskbar_hidden()`),
  whose list raises any of them; never drawn off-screen. Grouping is by
  `struct window.app_identity` (see above), which reaches the compositor
  through `WIN_REQ_WINDOW_APPID`, asked once at create because
  `WIN_REQ_WINDOW_INFO`'s single `text` is the title. A window with no
  identity groups by client pid instead. See
  `docs/decisions.md`, and `tools/tests/sweep/taskbar_test.py` for the thresholds.

- **THE TASKBAR'S LAYOUT IS FOUR INDEPENDENT SETTINGS, AND EVERY RECT
  COMES FROM `taskbar_geom()`.** `desktop.taskbar.buttons` = `labelled` |
  `icons`, `desktop.taskbar.align` and `desktop.start.position` (shown
  on the Desktop > Start page) = `left` | `center`, `desktop.taskbar.float` = `off` | `on` -- Plasma's shape,
  where each is its own control -- and `desktop.taskbar.theme` = `dark` |
  `light` picks `taskbar_palette()`. ONE `taskbar_layout()` places every
  combination: Start first, taking its room out of the strip, then the
  buttons sized for what is left and placed by alignment; a centred
  Start over left-aligned buttons sits alone in the middle.
  `draw_taskbar()` branches once per indicator. **Hit-test against the BAND,
  draw inside the PANEL**: the screen's bottom edge hits the button
  above it (Fitts), the Start button owns the corner when it is
  leftmost (`taskbar_start_hit_rect()`), and the gap under a floating
  panel is the strip's, not the desktop's. **A floating panel DEFLATES
  while any window is maximized** -- `taskbar_h` never moves with the
  panel's shape. **The strip lists and groups by `struct
  window.task_rank`**, never `windows[]` order, which is z-order and
  changes on every click; `open_seq` is a window's IDENTITY (peek, a
  button's `key`), `task_rank` its PLACE. **A press on a button only
  ARMS it**: the click acts on release, and 4px of movement first makes
  it a drag, which `taskbar_layout()` itself turns into the live row
  (`apply_drag()`) and the release commits into ranks. Buttons are
  DRAWN at `taskbar_draw_x()` (a glide) and HIT at their layout x.
  **A GROUP SAYS HOW MANY**: a labelled one in its label, under the
  app's registry name ("Notepad (3)", never the app id); an icons-only
  one in a count badge on the icon's top-right corner
  (`taskbar_badge_rect()`, drawn in the strip's ink with the caption
  font), because the running pill under the icon is taken by the focus.
  `gui taskbar --json` reports all of it;
  `tools/tests/gui/taskbar_style_test.py` checks each where it is drawn.

- **EVERY PART OF THE TASKBAR ANSWERS A RIGHT-CLICK, EXCEPT THE TRAY**
  (`taskbar_handle_right_click()`). A window button opens that window's
  menu (a group, its list); the Start button its tools menu -- the
  system programs by AppId, then Leave > through the Leave page, which
  is Windows' Win+X shape; the empty strip Task Manager, the taskbar's
  own settings as ticked choices, and Taskbar settings, which opens
  System Settings on their page (`taskbar_menu.c`). **A choice row
  WRITES THE SETTING and nothing else**: the taskbar adopts it on its
  config poll exactly as it does a change made in System Settings, so
  the two can never disagree, and the menu is rebuilt on every open so
  its ticks say what is set NOW. A row for an app this system does not
  have is left out, not greyed. The tray takes no right-click: its items
  act on a left click, and one may want a menu of its own.

- **A TERMINAL IS `ui/uvterm.h` -- the GUI Terminal hosts one per tab
  and never touches a grid itself.** Each terminal owns its grid,
  scrollback, alternate screen, parser, pty, reader thread and
  selection, draws its rows (and, separately, its caret), and encodes
  keys; `terminal.c` is tabs, menus, find, the Session panel, the screen
  effect and sizing. A new terminal behaviour goes in the engine, so a
  second host gets it (VteTerminal's line; `docs/decisions.md`).

- **TASKBAR PEEK IS AN OVERLAY THAT HOLDS WINDOWS BY `open_seq`.**
  `userland/apps/system/toywm/wm_peek.c`, `desktop.taskbar.peek` = `off` | `preview` |
  `highlight`: a card of box-averaged CONTENT thumbnails (no chrome),
  rescaled on the client's present and at most every 200 ms, never per
  frame. It opens after the tooltip's delay, switches between buttons at
  once, survives a short grace crossing the gap to the card, and stays
  shut after a click until the pointer leaves the button. **An x is not
  that click**: it asks the window to close and leaves the card up; the
  window drops out of the card once it has actually gone (a client that
  asks "save first?" stays in it), and the card goes with its last
  entry -- Windows 11's shape, so a group closes one x after another. Highlight is
  drawn by `render_scene()`: every other window, a dim, then the lifted
  one again through `draw_one_window()`. **A client buffer is
  `0x00RRGGBB`** -- scale one through `uimg_scale()` with `has_alpha`
  0, which reads alpha as opaque; the first build scaled every
  thumbnail to black. `gui peek --json`; `tools/tests/gui/taskbar_peek_test.py`.

- **A FLYOUT ABSORBED INTO QUICK SETTINGS ANCHORS ON THE GROUP, AND
  QUICK SETTINGS TAKES THE GROUP'S CLICK FIRST.** `tray_register_group()`
  (`userland/apps/system/toywm/wm_tray.h`) makes network, volume and brightness one
  button; an absorbed item is not drawn and its `tray_item_rect()` is
  the GROUP's, so each flyout's own geometry already opens it over the
  group as Quick Settings' page. That same rect means every member's
  click-to-open would fire on the group: the `quick` row sits AHEAD of
  them in `wm_overlay.c`'s table and consumes it. A new member exports an
  open-as-page and whatever its tile does (`network_toggle()`,
  `volume_slider()`), never a second copy of its card. A page that
  closes itself ends Quick Settings (`wm_quick_is_open()` follows it).
  `desktop.tray.quick off` ungroups them (`tray_group_set()`); **a tool
  testing one of those flyouts calls `gui_debug.separate_tray_icons()`**,
  or its click on "the tray icon" opens Quick Settings instead -- and a
  hit test on the group uses `tray_item_rect()`'s answer, never a
  fallback rect, which would sit over the icons it gave back.
  `tools/tests/gui/quick_test.py`.

- **A QUICK SETTINGS PAGE OPENS WITH A HEADER, AND BACK COVERS ITS
  BADGE.** `wm_quick.c`'s `back_rect()` puts Back at the page's
  `wm_flyout_hero()` badge -- `hero_h` down from the card's top, `pad` in
  -- and knows nothing else about the page, so a flyout with no header
  gets Back drawn over its first row (the keyboard-layout and
  remote-desktop flyouts had none until 2026-11-02 and Back covered
  "English (US)"). A new page draws `wm_flyout_hero()` + `wm_flyout_rule()`
  at its top in BOTH places it opens, tray and page -- Windows 11's
  Quick Settings sub-pages all start with a back arrow and a title.
  `quick_test.py` checks Back ends above the first row.

- **THE PINS LEAD THE STRIP, A RUNNING PIN'S WINDOWS STAND IN ITS
  PLACE, AND A DRAG STAYS ON ITS OWN SIDE.** `taskbar_layout()` resolves
  `start_store.h`'s `taskbar` list against the registry each layout
  (`resolve_pins()`): a pin with no window is an icon-wide button with
  `first == -1` and `pin_app` set -- so every reader of a button's
  `first` (hit rects, hover, the renderer, `gui taskbar`) checks it --
  and a running one's windows are emitted in its slot, flagged `pinned`.
  Unpinned windows follow in `task_rank` order. `apply_drag()` keeps a
  pinned button among the pins and the rest after them (KDE's "Keep
  launchers separate"), because the next layout would move it back; a
  drop writes the pins' order (`start_store_tb_reorder()`). A pin's
  hover token is `TASKBAR_HOVER_PIN(registry index)`. `gui taskbar
  --json` lists window buttons in `buttons` and every pin in `pins`;
  `gui pins set` sets them for a test. `tools/tests/gui/pins_test.py`.

- **`Exec=builtin:` is GONE, and ring 0 contains no applications.**
  An entry still naming that form is refused loudly rather than shown as
  a row that does nothing -- an entry file can outlive the mechanism it
  names. One live consequence: the WM's live-`.desktop`-reload deferral
  (`userland/apps/system/toywm/wm.c`) is now UNREACHABLE, because it triggers on a
  window holding a `gui_app_registry[]` pointer and only a kernel-space
  app ever held one. The guard is kept and correct;
  `desktop_entries_test.py` asserts the property that makes it
  unreachable, so a kernel-space app coming back turns that check red
  instead of producing a mystery rebinding bug.

- **The Start menu is built from FILES**, one `.desktop`-style entry
  per app in `/usr/wm/applications/` (source of truth:
  `data/wm/applications/`, format documented in its README). `gui_apps.c`
  scans that directory at desktop startup, so **adding an app is
  dropping a file there**, not editing a table -- and it is picked up
  LIVE, no restart: the WM watches `fs_generation()` and re-reads the
  directory when it moves. **One directory feeds the Start menu and the
  desktop menu's Open > submenu**, with `ShowIn=desktop startmenu`
  choosing which; the desktop's own icons come from `/home/user/Desktop`
  (the entry above), never from here. **Anything positional
  must go through `gui_app_visible_count()`/`_at()`** -- the Start
  menu's rows are indexed by position, so filtering the draw while
  hit-testing the unfiltered registry lands every click on the wrong app
  and looks correct in a screenshot. Windowed binaries live under
  `/bin/wm/{system,apps,demos}/` -- the class is the SOURCE directory
  (`userland/apps/<class>/`) and the Makefile derives the destination,
  same rule that makes `userland/services` and `userland/utils` mean `/bin`.

- **THE START MENU SHOWS ONE FOLDER AT A TIME**, from the entries'
  `Category=` key: a rail of the categories actually present, the
  selected one's apps beside it as two-line rows (name and `Comment=`),
  a header with the search field and a settings button, and the system
  actions as labelled buttons in a footer (Plasma's Kickoff in shape).
  Three things follow. **A folder
  exists exactly when something is in it** -- the sidebar is derived
  from the registry, so an empty folder is unrepresentable and an
  unknown key becomes its own folder rather than losing the app.
  **The app column scrolls past `SM_MAX_ROWS`** (the wheel, the keyboard,
  or a drag of its overlay scrollbar -- thin at rest, the shared uui_scrollbar
  while the pointer is on it), so a folder that outgrows
  the screen still fits. And **a row that is not drawn has no geometry** -- a test
  reaching an app in another folder opens that folder first
  (`DebugConsole.menu_app_row()` does it), which is why `gui menu
  --json` reports every app's folder beside the drawn rows.

- **THE SIDEBAR'S FIRST FOLDERS ARE NOT CATEGORIES.** Favourites,
  Recent and All Apps come before the `Category=` ones, and the first
  two exist only when they hold something -- the same "a folder exists
  when something is in it" rule the categories follow. By default the
  menu opens on the first of them, so it opens on what you use
  (Kickoff's default) and on All Apps on a machine where nothing has
  been pinned or launched yet; `desktop.start.opens` can name Recent,
  All Apps or the last folder used instead.

- **WHAT IS PINNED AND WHAT HAS BEEN LAUNCHED IS KEYED BY APP ID**, in
  `~/.config/start-menu.conf` (`userland/apps/system/toywm/start_store.h`). Not by name and
  not by row: both move -- a rename, and every reload's re-sort -- and
  the desktop's Name-keyed icon positions already pay that price. A
  launch is recorded in `open_app()`, the ONE place a launcher starts
  anything, so the desktop's icons and the context menu's Open count too.

- **THE APP COLUMN SCROLLS, AND A ROW INDEX IS NOT A SCREEN POSITION.**
  The pane is capped (`SM_MAX_ROWS` detailed rows of height) and shows a
  window onto the list: `pane_count()` is the list in ITEMS,
  `pane_lines()` in LINES (a grid's row of cells), `L.pane_rows` is the
  window in lines, `scroll` is the first line shown, and `item_at()`
  turns a screen item into a list index. Anything PERSISTED -- the keyboard selection, what a
  click launches -- is in LIST coordinates, and every place that
  conflates the two is a bug. The keyboard scrolls its selection into
  view, or the highlight walks off the bottom while Enter goes on
  launching something invisible.

- **AND ITS SCROLLBAR IS AN OVERLAY** -- a thin thumb over the rows'
  right end that widens, animated, into `uui_scrollbar`'s groove and
  thumb while the pointer is on it or a drag holds it; the thumb drags
  and a click on the groove pages. Drawn and hit-tested with the shared
  `uui_scrollbar_*` helpers rather than a second implementation, and it
  counts LINES, so a grid scrolls by its rows.

- **THE START MENU'S SETTINGS ARE READ ONCE PER OPEN**
  (`read_settings()`, the Desktop > Start page): `desktop.start.list`
  (detailed | compact | grid), `start_opens`, `start_recent`,
  `start_hover`, `start_power`. A change applies at the next open, so
  nothing re-lays-out under the pointer. Every list style keeps the
  DETAILED height cap, and Detailed and Grid its width; COMPACT fits its
  names, so its card narrows to what the footer's buttons need. `start_power` offers a TAIL of
  `wm_system_actions[]` -- `foot_count()`/`foot_action()` -- to the
  footer AND to search. `start_recent=off` FORGETS: launches are
  unrecorded and the stored ones removed (`start_menu_recent_on()`,
  asked by `open_app()` before it records). Hover opens a folder after a
  150 ms DWELL, so a hand crossing the rail does not switch folders.

- **A GRID'S KEYS ARE TWO-LEVEL**: with no cell selected Left/Right move
  the folder (as in a list); Down selects the first cell, then the
  arrows move between cells, and Up from the top line goes back to no
  selection.

- **TEXT THAT DOES NOT FIT IS MARKED, NOT JUST CUT** --
  `ugfx_draw_string_elided()`, which draws what fits and then `..`. The
  mark is two ASCII dots and NOT U+2026, because the atlas is ASCII +
  Latin-1: the glyph cache can draw U+2026 now, but a face without one
  draws a box, where `..` reads the same in every face. The desktop's
  icon captions have always done this; the Start menu's strip and rows
  do now, and anything new that clips should.

- **THE PANEL HAS A TOOLTIP, AND IT TAKES NO INPUT** --
  `userland/apps/system/toywm/wm_tooltip.h`, a row in the overlay table placed FIRST so
  it paints last and lands on top. Its click op always returns 0: a
  tooltip that consumed the click the person was about to make is the
  classic way to get this wrong. It appears on a DELAY
  (`UUI_TOOLTIP_DELAY_TICKS`, the toolkit's own, so the desktop does not
  feel like two systems), a move to another row re-arms it from zero
  rather than swapping the text under a box already up, and it is
  cancelled by whatever it describes going away. `uui_toolbar`'s is the
  widget version for a ring-3 app and cannot be reused: the panel has no
  widget tree and no surfaces of its own.

- **AND EVERY PATH THAT CLOSES THE START MENU GOES THROUGH
  `start_menu_close()`.** Three did it by clearing the flag inline, so
  the one thing a close has to tidy was done in one of them and
  forgotten in the others -- measured: a launch left the tooltip on
  screen over a menu that had gone.

- **SEARCH RANKS: exact, then prefix, then substring**, ties keeping the
  list's own order. "te" offers Terminal before Crash Test, which is
  what a person typing three letters means and what a plain substring
  match gets wrong.

- **TYPING GOES TO THE SEARCH FIELD WHENEVER THE MENU IS OPEN**, with no
  click into it, because it is the only thing in the popup that takes
  text -- Windows' and KDE's behaviour, and there is deliberately no
  focus to move. Search spans every folder AND the system actions
  (typing "shut" finds Shutdown), matching is case-insensitive
  SUBSTRING and deliberately not fuzzy, and Esc clears the query before
  it closes anything -- one level at a time, as a menu's Esc always is.
  The field is a real `uui_textbox` (`bare`: the menu draws its frame):
  a blinking caret, Shift+arrow and drag selection, the clipboard keys,
  a click that places the caret, and the I-beam over it. Left/Right/
  Home/End edit the query while there is one, and move the selection
  only while it is empty.

- **A Start-menu entry launches a RING-3 program**, named by `exec_path`
  on the registry entry (`apps/gui_apps.h`): `open_app()` spawns it and
  the process makes its own window through the windowing protocol. Two
  consequences before adding one: a launcher always SPAWNS (it never
  focuses an existing window -- the WM can't enforce single-instance on
  a ring-3 program, and shouldn't; the APP refuses a second copy of
  itself instead), and **a real ring-3 app is seeded to `/bin`, not
  `/tests`** -- see `docs/reference/filesystem-layout.md`, and note that moving a
  seeded file needs an explicit delete since `sync` is additive.

## AN APP HANDED A FILE MUST SELECT IT, NOT JUST ITS FOLDER.

Image Viewer and Music Player both browse a DIRECTORY and show the
selected row (imgview.c's header says why), so a path argument is used
twice: `k_path_dirname()` picks the folder and the basename picks the
row. Both apps did only the first, and `uui_fileview_set_dir()` selects
row 0 -- so opening a picture from the File Manager opened the
alphabetically first picture in its folder instead. It shipped in two
apps because the second was written from the first.

**The selection goes AFTER `set_dir()`**, which clears whatever was
selected before, and the name survives the `reload()` in `on_open()`
because reload preserves a selection BY NAME. A file that the app's own
filter rejects simply misses and row 0 stands, which is the right
answer for "open this .txt with the Image Viewer".

**And the regression test must LAUNCH WITH AN ARGUMENT.** Every check in
`tools/tests/gui/imgview_test.py` started the app bare and then clicked, so all of
them passed with the bug present -- the argument path had no coverage at
all. Name a file that is NOT first in its directory, or the broken
version passes.

## A TITLE COMES FROM THE SHELL, AS AN OSC.

`ESC]0;<text>BEL` is what every terminal has taken as "set your title"
since xterm defined it. `kernel/lib/ansi.c` resolves it to `ANSI_OSC`
with the text in `p->osc` (api/ansi.h), and `/bin/tosh` emits one **per
directory change** -- not per prompt, because `prompt()` is called
several times per repaint and a title emitted there would put an escape
sequence between every keystroke and its echo.

**A CONSUMER MAY IGNORE IT, AND THE PHYSICAL CONSOLE DOES.** The
sequence is swallowed either way (`vga.c`'s `default:` case), so a shell
that sets a title is correct on a terminal with nowhere to put one --
the same contract the alternate screen already has.

Two parser rules worth knowing before extending it: **an OSC with no
`;` is DROPPED rather than guessed at**, because "which string is this"
has no safe default; and a code the terminal does not implement (a
hyperlink, a clipboard write) is **swallowed, not reported**, or every
one of them would rename the tab. The title itself is TRUNCATED at
`ANSI_OSC_MAX` rather than refused -- the one place this parser guesses,
and deliberately, since a title is decoration and losing its tail beats
losing the whole thing.

## AN EMPTY-SPACE CLICK DESELECTS, AND THE RUBBER BAND WORKS IN EVERY VIEW

A plain press on a fileview's empty space clears the marks AND the
cursor row (`selected = -1`, an already-legal state) -- Explorer's and
Dolphin's rule -- and arms a band; Ctrl or Shift keeps the set and
makes the band ADD. Decided at the PRESS (`fv_empty_press()`), not at
`rb_end()`, which is what makes it identical in Details and List: those
views had no band and so no band-clear to fall out of. The band's rects
there are the table's rows (`tb_rb_rect()`), the same rubberband.h
engine as the icons grid.

## THE FOLDER TREE FOLLOWS A NAVIGATION, NEVER A TOGGLE

`tree_reveal_path()` (userland/apps/apps/files/fm_tree.c) opens every ANCESTOR of
the active pane's new directory, rebuilds, selects the node and
`uui_tree_select_id()` scrolls it into view. It runs from
`on_pane_dir()` and nowhere else. The first version was reverted for
fighting a branch the user collapsed while standing in it; the fix is
the trigger, not the mechanism: a collapse changes no directory, so the
collapse stays until the next navigation re-reveals -- which is what
Dolphin's folder panel does, and what Explorer's "expand to current
folder" option does when it is on. The node itself is NOT opened, only
its ancestors.

## MARKS SURVIVE A RELOAD BY PATH, BECAUSE THE VOLUME'S GENERATION NEVER STOPS MOVING

`uui_fileview_reload()` remembers every marked row's PATH (no cap: an
operation on 300 marked files must not run on the 64 a reload kept),
the selected row's path and an empty selection, re-reads the rows, and
marks the same paths again. PATHS, not names: a search's results and
Recent hold rows of one name from several folders, and a name snapped
the selection to the first of them. It used to clear the set, on the sound reasoning that a mark
names a row and the rows are being replaced; what that missed is WHEN
a reload happens. The File Manager reloads on a tick whenever
`SYS_FS_GENERATION` moved, and on a running desktop it moves every
second or so (service logs are files), so marks vanished about half a
second after they were made unless the user happened to be mid-band.
That was the whole of the "marking files does nothing" cluster in
`docs/roadmap/bugs.md`: Insert marked the row, the next tick unmarked it, and
the tool read the second state. Found with a return-address log in
`clear_marks()`, resolved through `pmap` and `addr2line`.

**THE TRAP THAT REMAINS**: a caller acting on marks still snapshots the
paths before a long operation (`queue_from()` does) -- a name can be
re-marked on a row that no longer means the same file only if the
file was replaced under the same name, which is the case a snapshot
cannot help with either.

## A QUESTION ACTS ON WHAT IT WAS ASKED ABOUT, NOT ON WHAT IS SELECTED WHEN IT IS ANSWERED

A dialog about files -- Delete, Rename, New folder, Compress, Extract
to... -- keeps what it was opened on (the paths, or the folder, pane and
item count) and checks it when answered; it never reads the selection
again at that moment. The panes stay live behind a question: the
listing reloads every second or so (the entry above), a selected file
that went away hands the selection to the first row, the title-bar tabs
are the compositor's and outside the dialog's scrim, and a folder
chooser is a window of its own. Read late, a Rename typed for one file
renamed whichever row had taken its place. The File Manager's Delete
card keeps the paths (`g_del_ops`); its prompts keep the folder and name
and refuse with "the folder changed -- nothing was done"; a tab click
is ignored while a question is up.

## A VIRTUAL FOLDER IS A `uui_fileview` SOURCE, RESOLVED FROM ITS NAME ON EVERY RELOAD

A listing that is not a directory -- the Recycle Bin (`trash:/`),
search results (`search:<dir>`), an archive's inside (`zip:<file>`) and
Recent (`recent:/`) -- is a
`struct uui_fileview_source` (KDE's KIO worker, a Windows shell
folder): the caller's rows, its own details columns (the name first),
and each entry's REAL path. The view's `dir` is the folder's name, and
`uui_fileview_set_resolver()` maps a name to its source on every reload,
so Back, Forward, a saved pane folder and the breadcrumb
(`uui_pathbar_set_scheme()`) reach it with no special case of their own.

**Every path accessor answers the REAL path** (`fv_entry_path()`):
open, copy, Properties, thumbnails and the details pane must never join
`trash:/` with a name. **A source's rows are its own** -- the widget's
filter is skipped, so an entry's index is the position the source wrote
it at, valid for its `path`/`cell`/`compare` until the next reload; no
"..", no drag out, no drop in, and activating a folder reports
`on_open` instead of descending unless the source `descends` (an
archive's folders are themselves names it resolves; `up` says where
Backspace goes). **A source may band its rows** (`group`/`group_title`,
details view only -- the icon grid has no caption tile) **and name the
sort it opens with** (`sort_col`/`sort_dir`; leaving goes back to Name),
which is how Recent is newest first under Today and Yesterday. **A watcher polls what the source is
built from** (`fm_watch_path()`), since `SYS_FS_GENERATION_OF("trash:/")`
is an error, and an error compared with itself never reports a change.

## THE DESKTOP'S ICON SIZE IS A NAMED SETTING, THE ICONS ARE CENTRED, AND A CAPTION IS TWO LINES

`desktop.icon_size` = `small` | `medium` | `large` (32/48/64 px),
declared by `/etc/settings.d/desktop.icon_size`, read by
the desktop on the same generation poll as the wallpaper and applied
at once by the context menu. Named sizes rather than a pixel count
because a menu can list three names with a tick and System Settings
draws an ordered enum unaided (Windows' View > Large/Medium/Small
icons; KDE names its steps too). The pixel value of a name is the
DESKTOP's, not the registry's. **A SIZE CHANGE REFLOWS ONLY WHAT NO
LONGER FITS**: a saved cell is a (column, row), and rows that fit at 48
px do not at 64, so a full column's tail went under the taskbar on the
laptop. `reflow_overflow()` moves those icons to the nearest free cell
above the taskbar (`nearest_free_cell()` is bounded by
`rows_that_fit()` now) and saves them; everything that still fits stays.

The icon sits centred in its column and the caption is up to two
word-wrapped lines under it, centred, the second cut with `..` when
the name runs on -- KDE's and Windows' default -- through the toolkit's
`uui_label_wrap_next()`. The File Manager's icon view does the same
with the same helper. `icon_box()` is the ONE function that says where
an icon is: drawing, the hit test, the rubber band and `gui icons
--json` all read it, which is what lets a test click what the desktop
reports instead of hardcoding a 48 px tile at (16, 16). The cell's own
x stays the column's left edge, which is what the grid, the drag and
the saved positions speak; only the drawing and the hit box are offset.

## A DEFAULT ICON CELL IS CHOSEN AFTER THE SAVED ONES, NOT BEFORE

`desktop_load_positions()` runs in two passes. Pass 1 places only the
cells the user actually chose and parks everything else OFF-GRID; pass 2
gives each remaining icon the first FREE cell in the default
column-major order. It used to default every icon to its index's cell
and then overwrite that from `desktop.conf`, so a NEW icon's default
could be a cell a saved position already owned -- with nothing checking.
A launcher added from the Start menu landed ON TOP of another icon.

The off-grid park is what makes pass 2 work: without it "not placed yet"
and "placed at 0,0" are the same value. `gui icons --json` reports every
icon's rect, so two sharing one is assertable.

## THE WM CONTEXT MENU IS `uui_menubar`, WITH THE PANEL'S ITEM MODEL OVER IT, AND THE DESKTOP'S MENU IS WINDOWS' SHAPE

`context_menu.c` opens a `struct uui_menubar` through
`uui_menubar_open_at()` with `count == 0`, so the widget draws and
hit-tests and this file only supplies rows. `struct context_menu_item`
keeps `label`/`on_select`/`ctx` -- a caller packs a `gui_app *` or a
window index into `ctx`, which the widget's `int code` cannot carry;
the code maps back to the row here -- plus the optional `sub`,
`sub_count`, `checked`, `separator`, and the widget's row extras:
`icon`/`tint` (an action role), `accel`, `strip`, `disabled`. `checked`
and `disabled` are answered through the widget's `item_flags`, so they
follow the caller's live struct with nothing to keep in sync.

**It has NO COLOURS OF ITS OWN**: the WM's menus are the toolkit's card
(`ui/uui_popup.h`), so a desktop menu and an app's are one design.
Submenus nest TWO deep (Open > Category > app) out of one pool of rows.
**It takes the keyboard** through the overlay registry's `key` op
(`context_menu_key()`): the widget's keymap, a commit running the row
exactly as a click does. A separator is a `NULL` label. `gui ctxmenu
--json` reports each row's own rect (`x`, `w`, `cx` -- a strip button's
are its own), `disabled`, the open submenu under `sub` and the one below
it under `sub2`, all from `uui_menubar_item_rect()`.

It works inside the compositor because `uui_popup_open()` is a no-op
with no provider and the panel installs none for its own surface, so
every level draws into `wm_surface()` -- clamped against the rectangle
`wm_popup_place()` defines, handed to the widget as its bounds.

The desktop's background menu is Open > (by the Start menu's
categories), New folder, Paste (greyed with nothing to paste), Refresh,
Sort by name, Icon size > (ticked), System Settings; an icon's is a
strip of Cut, Copy, Rename, Delete, then Open and Properties -- Windows
11's. Each row's icon is coloured by what it does.

**THE TRAP FOR A TEST**: a real-mouse click after a `warp_cursor()`
onto a submenu row did not land (`icons_test.py` measured it); the
injected `dbg.click(x, y)` at the reported row centre does.

**THE RESIZE CURSOR IS RASTERISED ANALYTICALLY, NOT STEPPED ALONG ITS
AXIS.** For each pixel, how far ALONG the arrow (u) and how far ACROSS
it (v) decides whether it is filled -- which is solid in any direction
and makes the three one arrow rotated. Stepping along the axis sets only
the pixels whose `x + y` is even on a DIAGONAL, so the corner cursor came
out a checkerboard and read as bigger and different from the edge ones;
`RZ_DIAG` (256/sqrt(2)) is what keeps a diagonal arrow 19 px long rather
than 27. `wm_render.c`'s `draw_resize_cursor()` is the BUILT-IN
fallback only: since Classic was redrawn (2026-10-01) every shipped
theme is an image theme over `tools/gen/gen_cursors.py`'s one supersampled
geometry, and the generator no longer ports this arithmetic (it was
`resize_shape()`). The shape is CENTRED on its hotspot, so
`cursor_rect()` gives it a centred box: the other built-ins draw down
and right from theirs.

## THE DESKTOP'S SELECTION IS GLASS, ITS HOVER ASKS `wm_point_on_desktop()`, AND A CAPTION RENAMES IN PLACE

The selection and the hover are `uui_glass_round_rect()` over the
wallpaper (white at a per-state alpha, a rounded edge when selected),
drawn in `icon_hl_rect()` so what is painted and what is damaged stay
one rect. **The hover is fed from `wm.c` with the WM's own answer to
"is the bare desktop under the pointer"** (`wm_point_on_desktop()`: no
overlay, no taskbar, no window), because the desktop cannot see what
is on top of it -- asking only `icon_hit_test()` lights an icon through
a window. It is a REGISTRY index like the selection, so a reload resets
it.

**Rename is in place**: `begin_rename()` puts a `uui_textbox` over the
caption with the name -- not the extension -- selected (the File
Manager's rule), `desktop_handle_key()` takes every key while it is up,
and `desktop_rename_click()` runs FIRST for every left click, consuming
one on the field and committing on any other. A file goes through
`sys_rename()`, which refuses an existing name; a LAUNCHER's caption is
its `Name=`, rewritten line by line with the rest of the file kept, so
the file name, its saved position and its AppId do not move. `gui icons
--json` reports `hovered` and `renaming` per icon.

## THE DESKTOP IS `/home/user/Desktop` AND NOTHING ELSE: A `.desktop` FILE THERE IS A LAUNCHER, THE APPLICATION DATABASE IS `/usr/wm/applications`, AND EVERY VERB IS A CHILD PROCESS

Every icon in `userland/apps/system/toywm/desktop.c` is an entry of `/home/user/Desktop`, in
name order, directories first -- KDE's Folder View and the Windows
desktop are folders with the shortcuts in them. A `.desktop` file there
is drawn as the launcher it describes (`gui_app_read_entry()`, the same
parser the application database uses) and opens through the registry
entry with its `AppId`, or runs its `Exec=` directly when the database
no longer has one. It is cut, copied, dragged and deleted like any
file. **The application database (`/usr/wm/applications`, formerly
`/usr/wm/desktop`) puts NOTHING on the desktop**: it feeds the Start
menu and the desktop menu's Open > submenu, and a Start menu row's
right-click offers "Add to desktop", which writes `<app_id>.desktop`
into the folder. Five launchers are seeded ONCE (`seed/once/`, copied
only when missing), so deleting one sticks across `make iso`. The
folder is re-listed on the same generation poll as the wallpaper, and
a change re-derives the grid (positions are saved under
`file:<filename>`, so a launcher keeps its cell whatever its `Name=`).
A plain file opens through `/bin/open` (its association), a directory
in the File Manager.

**THE COMPOSITOR DOES NO FILE WORK.** Copy and Cut put the selected
files' paths on the system clipboard (`media/uclip.h`, the File
Manager's own carrier, so the two exchange freely: Ctrl+C on a desktop
icon then Ctrl+V in a pane, or Ctrl+C in a pane then Paste on the
desktop). Paste spawns `/bin/cp -r` or `/bin/mv` per item with an argv;
Delete asks through the WM's confirm dialog and spawns `/bin/rm -r`;
only "New folder" is a syscall, because `mkdir` is one. A long
operation in the compositor's loop would freeze every window
(docs/conventions/gui.md, "LONG WORK BELONGS IN A CHILD PROCESS").

**The desktop is the keyboard focus when no window is** (`wm.c`'s
dispatch): Ctrl+C/X/V and Delete reach `desktop_handle_key()` there and
nowhere else. And a right-click over an icon SELECTS it first and opens
that icon's menu -- Open for a launcher; Open, Cut, Copy, Delete for a
file -- the rule every file manager has. The per-icon identity
`desktop.h` once said was missing is a file's path.

## "SHOW ADVANCED SETTINGS" APPEARS ONLY ON A PAGE THAT HAS ONE

System Settings' disclosure is shown when the open page declares an
`Advanced=1` setting, not whenever `g_show_advanced` is set: that flag
is global, and testing it put the checkbox on every page once it had
been ticked on one. No stock setting is `Advanced=1` now --
`system.cursor.style`, the only one, is a plain setting on the Console
page -- so the checkbox appears only for a setting a user adds.

## A TRAY FLYOUT IS A `wm_flyout` CARD, AND ITS ACTIONS RUN AS CHILD PROCESSES

- **Draw a flyout with `userland/apps/system/toywm/wm_flyout.h`**: `wm_flyout_card()`,
  `_hero()`, `_rule()`, `_caption()`, `_kv()`, the footer `_button()`s,
  `_switch()`, `_radio_row()`. Lay it out from `wm_flyout_metrics()` in
  the flyout's OWN `*_geometry()`, which stays the one answer drawing,
  hit-testing and `gui <name> --json` ask. Text at rest passes
  `wm_flyout_ink()` (`UGFX_TRANSPARENT`) as its `bg` -- a flat colour
  there is wrong on the footer band and on glass, and a placeholder 0
  blends every glyph edge toward black (it shipped that way for one
  build and read as smeared text).
- **An open flyout is on glass**: its rect goes in
  `wm_glass_frosted_rects()`, and `wm_flyout_card()` already casts the
  hollow shadow.
- **An action that waits on a daemon runs as a CHILD** (`sys_spawn`),
  never a blocking call from the compositor: the network card runs
  `/bin/netctl`, and its once-a-second read shows the outcome. A control
  whose effect lags shows what was asked for a few seconds rather than
  flicking back. A request to a SERVICE's channel that is only queued
  (`base/udrive.h`'s `udrive_ask_eject()`) is the same rule: send, never
  wait, and read the reply on the next poll.

## A FLYOUT THAT OPENS ITSELF CLOSES ITSELF, AND NEVER TAKES THE CLICK THAT CLOSES IT

- **A flyout the person did not open** -- the USB item's, on a stick
  plugged in (`drives_popup.c`, KDE's Device Notifier) -- opens only
  when no menu or dialog is up (`wm_overlay_any_open()`), closes itself
  after a few seconds untouched, and the pointer over it holds it.
- **IT ANSWERS AN EVENT THE PERSON CAUSED, NOT A STATE IT NOTICED.** A
  stick in the port at boot is mounted after the desktop starts, so "a
  volume newly mounted" opened the flyout on every boot; it opens only
  for a disk whose `QUERY_DEVEV_ADDED` came after the desktop started,
  once per plug-in (`g_plugged`).
- **A click outside it closes it AND GOES THROUGH** to what is under
  the pointer. Every flyout the person opened eats its dismissing click
  (`*_handle_click()` returns 1); a self-opened one returning 1 swallowed
  the first click on the window the person was working in, and the test
  found it as an Eject in the File Manager that did nothing.
- **A flyout closes with its tray icon**: an item that hides (the last
  stick ejected) takes its open card with it.

## THE DESKTOP FOLLOWS THE FILE MANAGER'S FOLDER OPTIONS (`base/ufolderopts.h`)

Single click, thumbnails and their size cap, hidden files, extensions
and asking before a delete are ONE table in `~/.config/files.conf`, which the
File Manager's Options window edits and the desktop only reads --
Explorer's Folder Options, which set both. Add an option the desktop
should obey to that table, not to the File Manager's own `struct
fm_options` or a `desktop.*` setting, and say so on its Options page
(`uui_prefs_desc.notes`). A name as SHOWN is `ufiletype_display_name()`
for both views, so "hide extensions" cannot mean two things. A
shortcut to one option (the File Manager's Ctrl+H for hidden files)
writes the same key, so the desktop follows it with no wiring of its
own; and a shown hidden file is drawn FADED in both -- the file view's
`dim_dotfiles`, the desktop's `ugfx_blit_alpha_faded()` over the
wallpaper.

## THE FILE MANAGER'S LEFT-PANE MENU ACTS ON THE ROW CLICKED, NEVER THE SELECTION

A right-click anywhere in the tree opens `userland/apps/apps/files/fm_places.c`'s menu
for that KIND of row (a named place, Recent, the Recycle Bin, a pin, a
volume, a share, a folder, a heading or the empty pane), and the row is
NOT selected -- Explorer's and Dolphin's rule: the pane stays where it
is. So its commands are their own, `CMD_PL_*`, run by
`places_command()` on the path `places_ctx_items()` copied when the menu
opened; the file commands (`CMD_OPEN`, `CMD_PROPERTIES`) act on the
active pane's selection and would act on the wrong thing. A tree rebuild
renumbers rows, which is why the path is copied rather than the row kept.
A new kind of row gets a case in `kind_of()` and its own menu there.
**Places is ONE list** (`base/upins.h`): Recent, Home, the personal
folders and the Recycle Bin are default ENTRIES, unpinned like any pin
and brought back by "Restore default places". The list reorders by drag
(`uui_tree_set_reorder()`, a line in the accent where it will land); a
folder dropped in a GAP is pinned there, one dropped ONTO a row moves
into that folder -- the tree tells them apart by how near the row's edge
the pointer is. A drag of a row is `UUI_DRAG_ROW` and never leaves its
window: uapp announces only a FILES drag to the compositor. **The volumes
and the shares reorder too, each within its own group** (`group_of()`),
saved as `dev:` lines in the same file and applied by
`uui_places_refresh()`, so the file dialog shows the same order.

## A DOS MACHINE'S NEW STATE GOES IN ITS SNAPSHOT

A snapshot (`userland/utils/w16/dossnap16.c`) writes struct dos16 whole with
its pointers cleared, and everything else of the machine as a section of the
file that owns it. So a new PLAIN field in struct dos16 (or a struct inside
it) is carried by itself -- and a new HOST POINTER there, a new heap object,
or a new file-scope static holding machine state (as `dosfs16.c`'s open
files and current folders are) is NOT: give it a line in `clear_pointers()`
and a section of its own (its file's `*_snap_save()`/`*_snap_load()`), or a
restore silently keeps the newer machine's, or points into a freed one. A
section writes its private structs' sizes, so a layout change is refused at
restore rather than misread. `dos16_hostcheck.py`'s snapshot section, with
`--digest`'s hash of the whole arena, shows most misses; its controls show
how each kind goes red.

## THE DOS LAYER'S C SIDE REACHES GUEST MEMORY THROUGH `dos16_lin()`, AND A HOST CALL MAY RUN TWICE

Under paging -- EMM386, WIN386 -- conventional memory, the BDA and the
vector table are where the program's page tables say, not at `seg << 4` in
the arena: WIN386 maps a VM's first megabyte to frames of its choosing and
pages it in on demand. So DOS's and the BIOS's own reads and writes go
through `dos16_lin()` / `dos16_rd8()` / `dos16_wr16()` (dos16.h), never
`d->mem + seg * 16`; only the window's thread (a snapshot of the screen)
and ROM-at-init code may touch `d->mem` directly, since the page tables
are the CPU thread's. A page absent there is the running BOP's #PF: the
call ends, the program's handler maps the page, and the call RUNS AGAIN
from the registers it began with -- so a call that changes more than
memory (allocates, reads a file, opens one) asks `cpu16_touch()` for every
page it will write before doing it, and gives back what it took if told
no; and a page-crossing span is a bounce buffer, so build a PSP or a table
in a host buffer and store it once rather than mixing its pointer with
`wr16()`s. `pgmon.asm`'s read into an absent page shows a call run twice
(`docs/design/dos-design.md`, "Stage 3 as built").

## A WIN16 CALL'S HANDLER CARRIES ITS DOCUMENTATION BLOCK -- THE BUILD FAILS WITHOUT IT

Every handler in one of w16's API tables (`{ ordinal, api_Name }`) has,
directly above it, the call's signature line and two fields:

```c
// IsIconic(hWnd) -> BOOL
// Windows: Says whether a window is minimized ...
// w16: Always says no, even while the window is minimized.
```

**An API table stays in ORDINAL ORDER.** `w16_has()` and `w16_api_call()` find a
call by BISECTION, so one entry out of place is a call reported "not
implemented" while its handler sits in the file: thirty-six calls added at
the head of a table made BitBlt, SelectObject and SetMessageQueue vanish
(2026-10-21). `gen_w16_calls.py --check` fails on a table that is not
ascending, in the build and in `check_docs.py`.

A STAND-IN (`task16.c`'s `PARTLY`) adds `Why:`, `Notice:` and `Whole:` --
why only that, what a program may notice, what would make it whole, with
the roadmap line that would. One handler serving several calls gives each
its own signature line; signatures in a row share the fields after them.
`tools/gen/gen_w16_calls.py` generates `/usr/share/doc/windows/calls.md` and
`stand-ins.md` from these at seed time -- what Help, Retro Launcher's
About and Why? and `w16 --why` show -- and fails the build, as
`check_docs.py` does, on a call without its block or a stand-in without
its three. **Write `Windows:` in your own words** -- never Microsoft's
documentation's -- and `w16:` as what the CODE does, read from it: a
promise the handler does not keep is worse than none. A trap the code
needs still goes above the signature, as a comment of its own; the
generator shows only the block. **A call w16 does not answer** may have
a block in `userland/utils/w16/missing16.c` -- `// MODULE.ORD Name(args) -> T`,
`Windows:`, `Why:` (why it is not there), `By:` (which of Windows 3.11's
own programs import it) -- generated into `missing.md`, Retro Launcher's
What?; **implementing a call moves its block onto the handler**, as
`Windows:` and `w16:`, and the generator refuses one left behind. When a handler changes what it does, its
`w16:` line changes in the same commit, and a stand-in made whole leaves
`PARTLY` and loses its three fields together (`--check`'s Partly and the
page then agree).
