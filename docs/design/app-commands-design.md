# App commands: one callback for every way a command is given

**Status: Built**

**Stage 1 BUILT 2026-12-18** (`userland/libs/ui/uapp_cmd.c`; Log Viewer
converted, 720 lines to 675; `tools/hostchecks/uitest/appcmd_uitest.c`).
As built, beyond the plan: Ctrl+M is offered with F10 BEFORE the focused
widget (it arrives as Enter's 0x0D, which a focused button took), but
after an open popup and never over one; a row in a greyed submenu is
greyed from its key too; the ≡'s own accel opens it; a bar
with no id is given one; a toolbar's tooltip arms a timer for an app with
no `on_tick`; `Del`, `PgUp` and `PgDn` became `api/keycombo.h` names and
the older `Ctrl-O` is retried as `Ctrl+O`; a DISABLED command's key is
swallowed, not passed to `on_key`; and toolbar items' `accel` bind too,
which settles the second open question below.

**Stage 1b BUILT 2026-12-18** (`ui/uui_stdcmd.h`, `userland/libs/ui/uapp_std.c`;
Log Viewer gains Help, Hex Viewer converted -- its hand-made sheet,
About dialog, key table and menu routing gone; `appcmd_uitest.c` and
`logview_test.py`). As built: `std=` refuses `command=` and `accel=`
beside it but takes the row's own text ("Copy line" with `std=copy`);
a toolbar item's `std=` brings its icon and tip, a menu row's no icon;
std=about's row is named "About <window title>" (else the Start-menu
entry's `Name=`); the About window's build comes from `/etc/os-release`,
never a stamp in libui; the list's Keys column is `uui_table`'s
`UUI_TCOL_KEYS`, drawn by `uui_keysheet`'s caps; F10 with the bar folded
opens the ≡ menu (KDE's behaviour with a hidden menu bar), so the key the
list names always works; Esc closes both windows. Hex Viewer's "Moving"
keys (arrows, Page Up, Tab) are not menu commands and are no longer
listed -- KDE's shortcut page lists actions only.

**Stage 2 BUILT 2026-12-18** (`tools/dev/newapp.py`). As built: the
`.ui` file holds the whole window (`uui_builder_window()`), so the C is
`main`, the names table, `on_command`, `item_flags` and an `on_draw` that
logs the layout; `--menu` adds File > Exit and Help as `std=` rows and an
Edit > Start again (Ctrl+R) greyed at nought, so the host test proves a
greyed key does nothing; the generator also writes the GUI tool's entry
in `docs/tools/tests-gui.md`, which `check_docs.py` demands. `--check`
is not a scratch BUILD but the host harness: `uitest_hostcheck.py`
generates the template into `build/hostui/newapp/` and runs it as its
`newapp` case in every preflight, after `check_control_states` and a
compile of the GUI tool -- seconds, where a scratch tree's `make` would
cost a minute. Both variants were generated into the tree once, built,
and their GUI tools run green in a guest.

**Stage 3 BUILT 2026-12-18** (`ui/uui_document.h`, `userland/libs/ui/uui_document.c`;
Notepad, Paint and Theme Editor converted; `tools/hostchecks/uitest/document_uitest.c`).
As built: the app says when a document changed (`uui_document_set_dirty()`)
and the helper keeps its path, the title and the questions; the window's
close is `uui_document_close_all()`, `uapp_desc.on_close`'s own signature.
The question is a `uui_msgbox` box (warning badge) titled by the app, Save
the default and Cancel on Esc; a failed save is an error box naming the
reason the app gave (`uui_document_set_error()`). Beyond the plan: a
`uui_document_settle(doc, then)` for Paint's New and Open (asked first,
`replaces`); a `no_file` document whose save answers `UUI_DOC_PENDING` and
finishes in `uui_document_saved()` (Theme Editor's name prompt); a
`can_save` hook so Save on an opened .gif asks where; a `closing` hook run
as a window close begins (Notepad's session); and a close that arrives
under ONE document's question takes it over, as Notepad's tab close did.
An unnamed document is `Untitled` in every app (`Untitled - Notepad`,
the helper's default; Notepad's lowercase word went, the maintainer's
pick). The host test answers the
boxes through `uui_msgbox_answer_with()`, a test seam: the harness opens
no dialog window. A refused close now asks to be brought forward for a
question in a window of its own too (`uapp_close_asked()`), so a minimized
Notepad closed from the taskbar shows its question. NOT built in stage 3:
the apps' rows stay on their own codes, not `std=open/save/save_as`
(`uui_document_command()` is there for an app that converts).

**Recent files BUILT 2026-12-18** (`ui/uui_recent.h`, `userland/libs/ui/uui_recent.c`;
`tools/hostchecks/uitest/recent_uitest.c`). Picked from mockups over the
real Notepad: look A -- each row the file's icon and name, its folder
dimmed where a key would be (`~/Documents`, a long one losing folders from
the left), a separator, Clear list -- and the SYSTEM list as the store,
`base/urecent.h` filtered by the app's name (`urecent_list_of()`, the
filter before the cap), Windows' per-app jump list: the File menu and the
taskbar's jump list name the same files, and Notepad's own
`~/.local/state/notepad/recent` is gone. Not KDE's per-app file
(`KRecentFilesAction` in the app's rc). As built: `item std=recent` is a
menu row only (a toolbar's is refused); uapp keeps an on_command window's
list (`uapp_recent()`) and carries out Clear list (`urecent_forget_app()`,
the other apps' lines kept); a file's row reaches on_command as
`UUI_CMD_RECENT_0 + i`, which `uui_document_command()` opens as Open's
choice when `desc.recent` is set. THE APP RECORDS what it opens and saves
(`uui_recent_add()`, KDE's `addUrl()`): Notepad's `load` answers 1 even
when the file opens in a window of its own, so only the app knows a load
worked. The list is READ AS A MENU OPENS -- a new `uui_menubar.about_to_show`,
Qt's `QMenu::aboutToShow`, called before a title's or submenu's rows are
read -- re-read only when the list's file changed (one stat; a read takes
urecent's lock FILE), the rows' files checked as the submenu itself
opens so a deleted one goes. A row's folder is a `UUI_MIS_NOTE`, never
bound as a key. Notepad's "Recent files" option still sets how many
(`uui_recent_set_max()`, 0 records nothing), and its Clear now takes
Notepad's files off the system list too, as does setting it to 0. THE
PRICE OF ONE STORE: urecent keeps one line per file under the app that
opened it LAST, so a file Notepad opened and another app opened since
leaves Notepad's Recent files (and its jump list); keying it on (app,
path) would list a file twice in the File Manager's `recent:/`.

**Notepad, Paint and the right-click menus BUILT 2026-12-18**
(`uapp_desc.wants_key`, `uapp_context_menu()`; `appcmd_uitest.c`,
`paint_test.py`). Picked: the two apps' menus moved into `.ui` files
(`notepad.ui` beside its Options, a new `paint.ui`), so they gain `std=`
rows -- "Save as...", "Select all", Help > Keyboard shortcuts and About;
keys a row does not name became rows where they are commands (Notepad's
Edit > Find previous, View > Next and Previous tab) and stayed in
`on_key` where they are a second key (the CUA clipboard trio, Paint's
Ctrl+= and `[` `]`). THE TRAP THAT SHAPED IT: a bound accel on a greyed
row SWALLOWS the key, so Notepad's "Delete selection (Del)" would have
eaten Delete with nothing selected, and Paint's tool letters ("P") would
have been taken from its text box -- hence `wants_key`, Qt's
ShortcutOverride: asked after the focused widget and before the table,
1 sending the key to `on_key`; `uui_edit_overrides()` names the keys a
field claims (QLineEdit's set). As built, beyond the plan: the name
`uapp_popup_menu` was already a button's drop-down over a
`uui_ctxmenu_src`, so the `on_command` shorthand is `uapp_context_menu(a,
items, n, x, y)` on the same per-process host (`ui/uui_ctxmenu.h`), and
an app WITHOUT `on_command` -- Files, Retro Launcher, Task Manager -- opens
its right-click menu with `uapp_popup_menu()` and its own flags and run
callbacks (their button ids and `CMD_*` share numbers, so `on_action`
could not carry the pick); a right-click now records the window it is
in, which that call opens in. Retro Launcher's folder menu moved from
the press to the release. Notepad's Save stays enabled on an unnamed
document (Save is Save as there, Windows' and Kate's), which the
honoured greying made visible. `gui key` now sends a control code only
Ctrl makes (0x13) with Ctrl held, as a keyboard does, since an accel
matches modifiers exactly. The Terminal had no right-click menu to move
(its `g_ctx` is two buttons' drop-downs).

**Every other menu app BUILT 2026-12-18** -- the Terminal (with a
right-click menu, GNOME Terminal's set), Help Viewer, the Browser, the
File Manager, Retro Launcher and the eleven apps whose menus were already
`.ui` files; a Help menu with Keyboard shortcuts and About in each that
has a menu bar, File > Exit as `std=quit`, Software's own About replaced
by `std=about`. What the conversions found: (1) uapp binds the accels
BEFORE `on_open`, so a bar filled there binds nothing -- every bar is
built in `main()`; (2) once `on_command` is set a lone button's commit
arrives there, so button codes were moved clear of `CMD_*` (the
Terminal's panel, Disks' Create, Files' and Retro Launcher's buttons);
(3) a key a FOCUSED widget took skips the table but still reaches
`on_key`, so where a focused widget eats keys the app's keys stay in
`on_key` -- the Browser (a focused page takes every key) and the File
Manager (its menus are popups rebuilt per open, so nothing binds; a
hidden accelerator bar or a `desc.accels` table would be the next step,
not picked); (4) a terminal's Ctrl keys are the program's: the
Terminal's `wants_key` claims all but Ctrl+Shift, F1/F9/F10 and
Ctrl+PgUp/PgDn; (5) an accel matches modifiers exactly, so the old
tables' Shift+letter twins (`r` and `R`) no longer fire, and `"Enter"`
binds 0x0A only. w16's DOS window keeps its menu by hand -- it is the
emulated machine's.

A plan to make a C GUI app shorter without making it weaker: every
button, menu item, toolbar item, ≡ row and keyboard shortcut reaches the
app as ONE call, `on_command(a, code)`, and a menu item's `accel=` becomes
the shortcut itself instead of a label the app has to match by hand. Then
a generator writes a new app's files in one go. Asked 2026-12-18 ("is
there anything we can do to simplify doing GUI apps with C, but it's
still powerful?"); the maintainer picked proposals 1 and 3, then added
standard commands, tests written by `newapp` and a document helper --
all designed first and built in a later session.

## The finding that shapes the plan

**The STATE half of a command model is already here; the DELIVERY half
is not.** `item_flags(code)` answers "greyed? ticked?" per draw for the
menu bar and the toolbar alike (GTK's action-state model,
`ui/uui_menubar.h`), and `.ui` files declare the menus and bars
(`ui-files-design.md`). But a command arrives by four different doors:

- a lone button: `on_action(code)`, from uapp;
- a menu item: `on_widget(id)`, then `uui_menubar_take_code()`; plus
  `uui_menubar_key()` first in `on_key` for F10 and an open menu's
  arrows, and `uui_menubar_set_bounds()` on every layout;
- a toolbar item: `on_widget(id)`, then `uui_toolbar_take_code()`, and
  `uui_toolbar_tick()` for its tooltip;
- a shortcut: `on_key`, matching the CONTROL CODE by hand
  (`case 0x13: /* Ctrl+S */`) -- while the menu row beside it says
  `accel="Ctrl+S"`, which binds nothing (`uui_menu_item.accel`, "Purely a
  label"). Two sources of truth for one key, free to drift.

21 apps under `userland/apps/` repeated the menu half by hand (`grep -l
uui_menubar_take_code`, 2026-12-18, before the conversions), and the one bar (`ui/uui_onebar.h`)
adds three more calls to each app that has it. Log Viewer's `on_widget`
and `on_key` open with this routing before they do anything of their own.

## What real systems do

- **Windows**: a menu item, a button and an accelerator all arrive as
  the same `WM_COMMAND` with the item's numeric id; an ACCELERATOR TABLE
  (`TranslateAccelerator`) turns keys into those ids before the window
  procedure sees them.
- **Qt**: a `QAction` is ONE object put in a menu, a toolbar and a
  shortcut at once, its enabled/checked state shared; a focused widget
  that wants the key first says so (`QEvent::ShortcutOverride` -- a line
  edit keeps Ctrl+C).
- **GTK 4**: a named `GAction`, activated by menus, buttons and
  `gtk_application_set_accels_for_action()`; its state is the action's,
  not the widget's.

**SaunaOS follows Win32's SHAPE -- an int command, which every app here
already has as its `CMD_*` enum -- with GTK's state model (which it
has) and Qt's rule that a focused widget gets first refusal on a key.**
It deliberately has no action OBJECTS: the int is the action, `item_flags`
is its state, and the menu tree stays const data.

## The plan

### Stage 1 -- `on_command` (proposal 1)

`struct uapp_desc` gains

```c
// Every commit, by any route: a button, a menu or toolbar row, ≡, a
// shortcut bound from an accel=. Set it and uapp does the routing.
void (*on_command)(struct uapp *a, int code);
// The state of every command, asked per draw and before a shortcut
// fires -- given to every menu bar and toolbar in `widgets`.
unsigned (*item_flags)(int code);
```

With `on_command` set, uapp does what each app does by hand today:

1. **Menus and toolbars in `widgets`** -- found by their ops
   (`uui_menubar_ops`, `uui_toolbar_ops`): uapp takes their parked code
   and calls `on_command`; runs `uui_menubar_key()` before the app's
   `on_key`; sets each bar's bounds to the window on every layout; ticks
   the toolbar's tooltip; points both at `desc.item_flags`.
2. **Buttons**: a lone button's commit goes to `on_command` (`on_action`
   stays for an app that sets only that).
3. **Shortcuts from `accel=`**: at window creation uapp walks the menu
   tree and the toolbar items, parses each `accel` with the spelling the
   desktop's shortcuts already use (the parser behind
   `shortcut_value_valid()`, `base/ushortcuts.h`; `Ctrl+O` and `Ctrl-O`
   both appear in the tree), and builds the window's accelerator table.
   A key is offered in this order: **the focused widget** (a text field
   keeps Ctrl+C and Home), then **the table** (skipped when `item_flags`
   says DISABLED -- so `do_command()`'s own "if disabled, return" goes
   away), then **`on_key`**. A combination the compositor owns (Alt+F4,
   Super) is never bound -- the row may still SAY it, as File > Exit
   says Alt+F4.
4. **The one bar**: the reserved toolbar command `menu` (`command=menu`
   in a `.ui` file) opens the folded bar under its button, and Ctrl+M,
   the toggle row and the saved choice are handled with the app's
   `app_id` -- the `uui_onebar_*` calls leave the apps.

Without `on_command`, nothing changes: every app keeps working as it
is, and converts when it is next touched (the toolkit's "fix as
touched" rule).

**The proof**: Log Viewer converted -- its input section from routing to
a `switch` of what its commands do, and its `case 0x13:` key table gone
because `logview.ui`'s accels now bind. Its tests (`logview_test.py`,
`onebar_test.py`) unchanged and green; the line count before and after
in the commit.

**Tests**: a host app test (`tools/hostchecks/uitest/`, the headless
`uitest_app.c` harness) of a small app with a menu, a toolbar, a button
and a text field: each route reaches `on_command` with the right code; a
DISABLED command's shortcut does nothing; Ctrl+C in a focused text field
copies and does not fire Edit > Copy; Alt+F4 in an accel is not bound.
Each with a mutation that turns it red.

### Stage 1b -- standard commands

The commands nearly every app has -- File > Exit, Edit > Copy and
Select all, Help > About, Help > Keyboard shortcuts, Options... -- are
declared by hand in each `.ui` with their own label, accel and icon
(KDE's answer is `KStandardAction`, Qt's `QKeySequence::StandardKey`).
A menu or toolbar item says `std=quit` (`about`, `keys`, `copy`,
`select_all`, `find`, `options`, `open`, `save`, `save_as`, `undo`,
`redo`) and the toolkit fills in the label, the accel and the icon --
one spelling of "Save as..." and Ctrl+Shift+S across the desktop. Its
command code is a reserved `UUI_CMD_*`, delivered to `on_command` like
any other, except for three the toolkit CARRIES OUT itself unless the
app answers them first:

- **`quit`**: the window's close, through `on_close` as Alt+F4 is;
- **`about`**: a window built from the app's metadata -- its name and
  icon from its Start-menu entry, the build from the OS, one line the
  app's `.ui` gives (`about="..."`). Hex Viewer drew its own (converted
  in 1b), and Software did -- a `uui_dialog` in its window, its
  Close at the right. Retro Launcher has none: its "About" is a call's
  section on the calls page (corrected 2026-12-18);
- **`keys`**: a sheet of the window's shortcuts, GENERATED from the
  accelerator table stage 1 builds -- the menu label beside each key --
  on `uui_keysheet`, which Hex Viewer and DOOM fill in by hand today.
  A shortcut and its sheet can then never disagree.

Depends on stage 1 (the accelerator table and `on_command`).

**Picked 2026-12-18, from mockups over the real Log Viewer:**

- **About is a WINDOW OF ITS OWN** (`uapp_window`, owned by the app,
  as Windows', KDE's and GNOME's About boxes are): titled "About <Name>",
  the app's icon at 64 px centred, its name in bold, one line -- the
  `.ui` file's `about="..."`, else the Start-menu entry's `Comment=` --
  then "SaunaOS <version>  ·  build <id>" dimmed, and two buttons:
  **Copy version** (outlined; copies "<Name> -- SaunaOS <version>,
  build <id>") and **Close** (default).
- **The shortcut sheet is ONE LIST WITH A FILTER, in a window of its
  own** (KDE's shortcut page, not `uui_keysheet`'s groups): titled
  "<Name> -- Keyboard shortcuts", a "Filter shortcuts" field, then a
  list with Command | Menu | Keys columns -- the row's label, the menu
  title it lives under, its keys as caps -- every accelerator in the
  table plus the menu bar's own F10 and Ctrl+M (Menu "Menus"), then
  Close.
- **An app overrides a standard command with its OWN WORD**: `std=about`
  is always the toolkit's About; an app wanting its own writes
  `command=about` as today (KStandardAction's rule). No "taken" call,
  no second callback.
- **All twelve words ship**; only `quit`, `about` and `keys` are carried
  out by the toolkit.
- **The proof is Log Viewer AND Hex Viewer**: Log Viewer gains Help >
  Keyboard shortcuts (F1) and About, File > Exit becomes `std=quit`;
  Hex Viewer converts to `on_command`, its hand-filled `uui_keysheet`
  and About text deleted. DOOM keeps its sheet (its keys are the game's,
  not menu rows).

### Stage 2 -- `newapp` (proposal 3)

`tools/dev/newapp.py NAME "Title" [--menu] [--in apps|demos]` writes a
building, launchable app: `userland/apps/<in>/<name>/component.mk`,
`<name>.ui` (a window, and with `--menu` a menu bar, a toolbar with ≡ and
File > Exit), `<name>.c` (`main`, the names table, `on_command`,
`item_flags`), and its Start-menu entry in `data/wm/applications/`. The
generated app passes the static checks as written (`item_flags` present,
`check_control_states.py`), and `newapp.py --check` builds one in a
scratch tree so the template cannot rot. **It writes the app's TESTS
too**: a GUI tool in `tools/tests/gui/<name>_test.py` with its
`RUNNER` header (open the app, require a drawn window, read the
toolkit's layout report -- `check_runners.py` satisfied from the first
commit), and with `--menu` a host app test on the `uitest_app.c`
harness (each menu command reaches `on_command`). Both pass as
generated, so a new app starts green and tested. The tutorial
(`docs/guides/gui-app-tutorial.md`) gains a menu section on `on_command`
and points at the generator.

### Stage 3 -- `uui_document`: the document app's chores

Notepad, Paint and Theme Editor each write the same chores around their
real work: a `*` in the title while unsaved, Open, Save and Save As
through the file dialog, "Save changes?" when the window closes, and
(Notepad) recent files. Qt's `windowModified` with `QMainWindow`, KDE's
`KRecentFilesAction` and macOS's `NSDocument` do them once for every
document app. A `ui/uui_document.h` helper takes the app's `load(path)`
and `save(path)` and the window, and owns:

- the title (`notes.txt* - Notepad`) from `uui_document_set_dirty()`;
- `std=open`, `save`, `save_as` and `recent` from stage 1b, through
  `uui_filedialog` and `base/urecent.h`;
- `on_close`: "Save changes to notes.txt?" with Save, Don't save and
  Cancel on `uui_msgbox`, the close refused until it is answered;
- a save that fails: the message, the document still dirty.

**Picked 2026-12-18: ONE `uui_document` PER DOCUMENT**, so Notepad's tabs
are one each: the window's title follows the active one, and closing the
window asks about each unsaved document in turn -- Save, Don't save or
Cancel, Cancel stopping the close -- the chain Notepad writes by hand
today, moved into the toolkit (Kate's `KTextEditor::Document`, Windows
11 Notepad). Not one checklist question for all of them, and not one
document per window with Notepad keeping its own tab chain.

Notepad converts first, as the proof, then Paint. Theme Editor takes
only the title and the close question: its documents are named themes,
saved through a name prompt (`uui_nameask`), not files. The
test is each app's existing GUI tool, plus a host test of the close
question's three answers.

### Later, not picked -- command names without a C table (proposal 2)

`.ui` command words numbered at load, the app asking
`uui_builder_command(b, "save")` once, or a per-name callback table.
Worth it only if stage 1 leaves the names table as the main chore.

## Open questions for the build session

Answered 2026-12-18, after stage 1:

- **Context menus**: a `uapp_popup_menu(a, items, x, y)` whose commit
  also goes to `on_command` -- AFTER stage 1b, not in stage 1. Built as
  `uapp_context_menu()` (above).
- **Accels in a toolbar's overflow menu**: settled by stage 1, which
  binds a toolbar item's `accel` alongside the menu rows'.
- **Two windows of one app** (`uapp_window`): the MAIN WINDOW ONLY for
  now; a table per window (Win32's shape) when an app with a menu in a
  second window converts.
