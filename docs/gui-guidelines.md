# GUI guidelines

How SaunaOS's GUI is supposed to look and behave. The goal in one line:
**minimalist but modern -- flat, quiet, and never ambiguous about
whether it heard you.**

This is a working document for writing apps and widgets, not a style
manifesto. Where a rule exists because something went wrong, that's
said, because the reason is the useful part.

**Make visuals look better** (standing rule, 2026-12-23), when making a
GUI mockup or GUI software. How it looks is part of the work, not a
finish for later: a mockup and a drawn control alike are looked at
enlarged before they are shown or called done -- alignment, spacing,
edges, contrast, how it sits beside its neighbours -- and what looks
poor is improved by the rules below, not left because it works.


## The app design language: what a new or redesigned app looks like

**The Image Viewer (`userland/apps/apps/imgview/imgview.c`) is the reference,
and the File Manager (`files.c`, `userland/apps/apps/files/`) the second example**
-- agreed 2026-10-01 as the look for every new app and every redesign.
It is Windows 11 and KDE Plasma in SHAPE (Photos, Gwenview, Dolphin;
Mica's quiet chrome), drawn with this theme's roles. Mock a redesign
up on a Design canvas first, in this palette and with real data.

**Anatomy, top to bottom:** ONE BAR, the content, an optional strip
(thumbnails, a timeline), status bar. The menu bar is FOLDED behind a
≡ at the command bar's right end, its menus as submenus there, and
Ctrl+M shows it again, remembered per app (`ui/uui_onebar.h`; KDE's
hamburger menu, picked 2026-12-18; every app with a menu bar has it,
and an app with only a toolbar gets the ≡ too, for About and the
shortcut list -- GNOME's primary menu, always in the same place). An app whose content is the whole point goes further and
makes that row a header -- navigation, the path, search -- and may drop
the status bar (the File Manager; see the command-bar bullet below). A side panel
(Properties, details) opens on the RIGHT, toggled from the bar and a
key, and the content gives it room rather than being covered.

- **Chrome is a light NEUTRAL GREY, `UTHEME_CHROME`, never saturated.**
  The menu, command and status bars sit on it, with a hairline a step
  darker and a side pane a step lighter. An app whose content has a
  colour may wash the grey faintly with it (the viewer's ambient colours
  from the picture). The File Manager's first pass blended the accent
  in and read as blue-grey beside the viewer; one grey keeps the apps
  alike. Derive every step from `utheme`, so a theme change follows.
- **The command bar is symbolic icons, coloured by WHAT THEY DO** (the
  action roles under "Colours" below), grouped by separators. **An app
  whose content is the whole point MAY fold its menu bar and command bar
  into ONE HEADER ROW** -- navigation, the path, search, a view switch and
  a ☰ menu holding every command -- **plus a floating selection bar**
  (`uui_selbar`) for what acts on a selection, shown only while there is
  one. The File Manager is the example (GNOME Files' and Finder's shape;
  `docs/decisions/gui-desktop.md`): every command is still reachable by
  the ☰ menu, the right-click menu and a key. A latched
  toggle -- full screen, a panel that is open, the current view mode --
  is FILLED in the accent with an `ACCENT_TEXT` icon, a `tb-*` glyph
  included, on either theme (`uui_toolbar`'s `accent_latch` does it). Every command is
  reachable three ways: menu, bar, key. The keys are a TABLE of command
  ids, the same ones the menu and bar run.
- **The content is the hero.** Media sits on a dark or ambient stage
  (radial, lighter in the middle); documents and lists on the plain
  background. The default window is sized from the font and leaves the
  desktop visible around it.
- **A selected item is a SOFT ACCENT FILL with a 1px edge**, label in
  plain text -- Windows 11 Explorer's shape (chosen from mockups over a
  ring-plus-label-pill, which read as two highlights on one item). The
  fill is `UTHEME_SELECTION`, the edge a mid blend of the accent, and
  the item the keyboard is on wears the full accent edge: that rounded
  edge IS its focus ring. Draw it with `uui_select_fill()`, as
  the grid and the playlist do; a tree asks for `UUI_SEL_ROUNDED`. A theme
  may make the selection dark, so what is written ON it takes
  `utheme_on_selection()`'s ink, and an accent wash that is not a selection
  (a badge, a banner) is `UTHEME_ACCENT_SOFT`. A latched CONTROL is still filled solid in
  the accent, as is the current breadcrumb chip. Hover is a quieter
  rounded grey fill, and selection outranks it.
- **Shapes are rounded**: capsule chips (`UUI_CAPSULE`), rounded cells
  and pills, through the `uui_fill_round_rect()` wrappers. A toolbar
  button's hover, press and latch take the Controls corner -- a capsule
  there was judged way too round (2026-12-25); a slider's thumb is
  `uui_knob()`, a light disc with an accent core; a picture shown as a
  card has its corners cut (`uui_blit_round_rect()`) and KEEPS ITS SHAPE --
  a cover that is not square is fitted, never stretched.
- **Colour carries meaning, not decoration.** Folders and places are
  coloured by KIND with an emblem (`ufiletype_icon()`, `gen_icons.py`).
  A usage bar is coloured by STATE (danger near full). Side-panel
  section headers take the role of what they describe.
- **The status bar is panes of readouts** -- the name, the dimensions,
  the zoom -- not a sentence (see "Status bars" below). The File Manager
  has none: its count rides the path's right end, the selection's size
  the selection bar's pill.
- **Full screen drops the chrome**: the controls float as a pill at the
  bottom, Esc leaves, and the content can still be zoomed and panned.
- **Direct manipulation first**: the wheel zooms about the pointer, a
  drag pans anything bigger than its view -- under the open hand, closed
  while it pans (`uui_image_cursor()`) -- and arrow keys step through
  items.

New pieces of this language become `userland/libs/ui/` widgets once a second
app needs them (`uui_thumbstrip` did, from the File Manager's cache).


## The widgets, and what each is for

`userland/libs/ui/` is the toolkit. Reach for one of these before drawing
something by hand. A control that is GENERIC BY NATURE -- nothing in it
names one app's data -- is written here from the start, even for one
app; one shaped around an app's data stays in that app (CLAUDE.md).

| Widget | For |
|---|---|
| `uui_button`, `uui_button_group` | One button; a GRID of them (a keypad) |
| `uui_checkbox` | An independent on/off OPTION, in a form or a dialog; `accent` gives the design language's rounded, accent-filled box with a tick |
| `uui_switch` | An on/off STATE that takes effect -- a setting (Windows 11's toggle) |
| `uui_radio_list` | A few mutually-exclusive options, all visible |
| `uui_segmented` | Two to four SHORT mutually-exclusive choices side by side; a view switch |
| `uui_chips` | A FILTER over a list, one chip per group with its count ("All 50", "USER 26"), as many as the data has; they wrap |
| `uui_filterbar` | CONDITIONS over a list, as removable pills "Field relation value" ("Process is **notepad**") and "+ Add": a click edits one in a small field / relation / value editor under it, the x removes it, its right-click menu disables it; they wrap. The app declares the fields (text, or a list of choices); `uui_filterbar_match()` applies Process Monitor's rule (one field's positives OR'd, fields AND'd, negatives AND'd); drain `uui_filterbar_take()` in `on_widget` |
| `uui_dropdown` | Many mutually-exclusive options, one visible |
| `uui_slider` | An ORDERED enum, where "more" and "less" is the point |
| `uui_gallery` | A few choices whose difference is SEEN -- a card per choice, its picture painted by the caller (a cursor theme's shapes; a wallpaper) |
| `uui_listbox`, `uui_table` | Rows; rows with columns, a header and sorting |
| `uui_segbar` | A WHOLE in SEGMENTS side by side, each as wide as its share with a floor: a title, a corner note, an optional usage meter, a detail line; empty space dashed; one selected (an accent border) -- Disks' partition map |
| `uui_appcard` | INSTALLABLE THINGS, as cards in reflowing columns, as rows with Licence, Size and Status columns, or as a framed CHECKLIST (`UUI_APPCARD_CHECKS`: a checkbox per row, a click or Space parked for the app to flip, no button -- the installer's Software step) -- one widget, three layouts: an icon tile, a name and its kind, a licence badge, a size, ONE button (Install in the accent, Remove in the danger colour) and a pending state on the item ("Will be removed"). The button's click and a double-click are parked for the app -- the Software app's cards and list |
| `uui_grid` | Equal CELLS in rows that reflow with the width, each painted by the caller; one selected (the soft fill), arrows and Page keys, a double-click (one click with `click_opens`: a page of pictures) or Enter parked for the app; in sections under headings that scroll along, if wanted (`uui_grid_set_sections()`: a count, a title that opens, a menu at the right) -- the Character Map's glyphs and font cards, Retro Launcher's programs |
| `uui_tree` | Rows at a DEPTH, with collapsible parents -- navigation. A `UUI_TREE_HEADER` row is a section caption, or with `header_band` a band across the tree, for sections long enough to scroll through; a node may be `bold` (a group among its members: Retro Launcher's categories), have a picture tile (`tile_w`, `img`) and carry a right-hand `note` and a usage meter; `UUI_SEL_ROUNDED` is the design language's selection (the File Manager's side column). The row its right-click menu is about stays lit until the menu closes. The expander is a near-text chevron that gets a chip of its own under the pointer, and a DOUBLE-CLICK on a parent's row expands or collapses it (Explorer's, Qt's `expandsOnDoubleClick`); an app giving a double-click its own meaning sets `no_dbl_toggle` (the File Manager, which toggles itself). A node's right-click menu is the app's, through `uui_tree_set_node_menu()` -- `uui_table_set_row_menu()` for a table's row: the toolkit opens it on the release, as every context menu here |
| `uui_fileinfo` | A file's preview and facts from `media/ufileinfo.h`, or a mounted volume's from `net/uvolinfo.h` (its first card says how full it is, and of what): a dark band (its picture or icon, its name, one line about it) over cards -- the facts, each said once; for a folder, "What takes the space"; and lines that say how things are and open in place, with SLOTS for an app's own controls -- Properties, and the File Manager's details pane in `compact` form |
| `uui_selbar` | A SELECTION's actions as a floating capsule over the content ("2 selected · 1.2M" in an accent pill, the verbs the app supplies, a close); shown only while something is selected, `UUI_FLOATING` -- the File Manager's, where it may be turned off |
| `uui_sectionpage` | A FOLDER drawn as a PAGE: a title, captioned sections of tiles and rows, then the ordinary listing below; it is a `uui_fileview`'s `head` -- the File Manager's home folder |
| `uui_optlist` | A LIST of on/off options, each with a name, an optional value edited in place (a hint shown while empty) and a one-line description -- the Boot Manager's kernel words. Changes queue on the row; drain `uui_optlist_take_change()` in `on_widget` |
| `uui_thumbstrip` | A filmstrip: one row of thumbnails, one selected (the pictures come from `media/uthumb.h`) |
| `uui_transport` | Previous / play-pause / next, the round play button in the middle -- media (the Audio Player's stage, the Image Viewer's slideshow pill); `dark` for a dark or ambient ground |
| `uui_video` | A playing video's picture (a `media/uvid_play.h` player the app owns): letterboxed or cropped to fill, scaled once per frame, a click and a double-click parked for the app -- the Video Player's stage, the video wallpaper |
| `uui_medialist` | A playlist: a 16:9 picture (none without a `thumb` callback), a title, a detail line and a length per row; a click or Enter plays; `current` drawn selected -- the Video Player's "Up next", the Audio Player's playlist |
| `uui_label` | A line of text the LAYOUT reserves a row for |
| `uui_textbox`, `utext` | One line of editable text (`icon`: a search field's glass); a document |
| `uui_transfers` | Things MOVING BYTES: a row each with a bar, "got of total", the rate and time left when given, and its action -- Cancel, Pause/Resume, Show, Retry; a row may WAIT. The Browser's downloads, the File Manager's Operations panel |
| `uui_compare` | Two files side by side to choose between (a name clash): picture, size, date, "newer"/"larger" badges, an optional "for the rest" box. A dialog's body; it decides nothing |
| `uui_findbar` | Find: a query, "N of M", previous / next, close. It reports what was asked; the app searches and sets the count (the Terminal's floating find). `can_replace` adds match case and a second row, Replace and Replace all, behind a chevron (Notepad) |
| `uui_menubar`, `uui_statusbar` | Menus with submenus; status panes |
| `uui_layout`, `uui_scrollview` | Arrangement; a viewport onto more than fits |
| `uui_setting_row` | One setting as a card: name and description left, its control right (or under) |
| `uui_wizard` | A whole window of STEPS: a rail of them on the left (a reached step can be clicked back to, never one ahead), the page under "STEP n OF N" and a display-size heading -- the page SCROLLS under that header when taller than the window, unless it has a list that stretches and scrolls itself --, Back / Next along a bar at the bottom, an optional Skip under the rail; Next asks the app's `can_leave()` -- First-boot setup |
| `uui_tiles` (not a widget) | A gallery card's PICTURE for a cursor set or a wallpaper, decoded once per card -- System Settings' and First-boot setup's |
| `uui_section` | A heading over ONE card of rows with hairlines between them -- a group of settings (`Section=`), libadwaita's preferences group |
| `uui_changebar` | A floating card -- a dot, "N changes not applied", Reset, Apply -- shown over the content's foot only while something is staged |
| `uui_link` | A line of text that is a link -- muted, underlined with the hand pointer when pointed at, acting on release: a breadcrumb's parent |
| `uui_expander` | A card whose header opens and closes the rows it holds under it, chevron down closed and up open -- "Advanced" at a settings page's foot |
| `uui_canvas` | Drawing, clipped, when no widget fits |
| `uglyph` (not a widget) | ANY character of a font FILE, in a face and size you choose, from its own cache -- the Character Map's grid and previews. Ordinary text needs no widget: `ugfx` draws a character the atlas lacks (an arrow, Greek, box drawing) from its glyph cache |

**The same data can take several shapes.** A radio list, a segmented
control, a dropdown and a slider all take the same `options` array and
yield an index, so a setting's presentation needs no code change. Pick
by what the values ARE: an on/off pair (a switch), a few short names
(segmented), a few long ones (a radio list), many (a dropdown), or
ordered levels (a slider). System Settings picks this way itself and
`/usr/share/settings`'s `Widget=` can still insist on a dropdown or slider.

**A NEW WIDGET MUST FILL ITS OPS TABLE** (`uui_widget.h`), and
`tools/checks/check_widget_ops.py` fails the build if it does not. Fill it
against that header, never against the widget you copied -- a copied
table inherits its gaps, which is how four widgets ended up missing
`natural_size`/`set_geometry` (never positioned by a layout) or
`release` (never reported to the app) on one day.

## A page that can overflow needs a scroll view

`uui_layout` does not shrink children below their natural size. Given
less room than it wants it OVERFLOWS -- the last children are placed
past the container's bottom edge and simply are not there. No scrollbar,
no clipping, nothing on screen to say anything is missing.

So **any page whose content can grow -- a list of settings, a list of
choices, anything driven by data rather than by a fixed design -- goes
in a `uui_scrollview`** (`userland/libs/ui/uui_scrollview.h`). Wrap the
page's layout, put the wrapper in the window's layout with
`UUI_FILL_W | UUI_FILL_H`, and the app writes no scrolling code: the
wheel, the scrollbar, its thumb and trough, clipping and clamping are
the widget's.

Two placement rules that matter more than they look:

- **Keep the chrome OUTSIDE the scroll view.** A sidebar, a status bar,
  a button row, a page heading: these should not scroll away, and if
  they are inside the scrolled page they will. System Settings puts its
  navigation tree beside the page and its status bar below it, with only
  the choices in between.

  **A HEADING IS CHROME, and that is easy to get wrong.** Drawing a
  page title in `on_draw` puts it ON TOP of the widgets, because the
  toolkit paints them first; reserving space for it only moves the
  problem, since the page scrolls and content then slides underneath a
  title that stays put. System Settings' first version did exactly this
  and the title landed on the first radio row. It carries the title in
  the status bar instead -- already chrome, already outside, and no new
  widget. Ask what a piece of text IS before deciding where to draw it.
- **One scroll region per page, not one per widget.** A `uui_listbox`
  inside a scroll view is laid out at its natural height, so every row
  is present and it has nothing of its own left to scroll -- one page,
  one scrollbar, one thing the wheel does. Nesting two scrollable
  widgets gives the user two bars and an ambiguous wheel.

The scrollbar itself follows "Scrollbars: what a real one does" below,
because it IS that scrollbar -- the same `uui_scrollbar` the listbox
draws, so the behaviour `tools/tests/gui/scrollbar_test.py` pins down applies
unchanged.

## Behaviour belongs to the component, not to the app

**A widget owns how it behaves. An app owns whether and how it looks.**
Unless there's a concrete reason otherwise, new interaction logic goes
in the toolkit (`userland/libs/ui/`), and the app configures it and forwards events -- it does
not reimplement it.

Concretely, when you add a control:

- Input handling, hit-testing, geometry and state transitions live in
  the widget. The app's callback should read like
  `if (ui_thing_click(&t, cx, cy)) window_invalidate(win);`
- What the app gets to decide is exposed as **fields or setters**:
  visibility policy, colours, step sizes, and who owns an ambiguous
  event. Never by copying the widget's internals into the app.
- Colours come *from* the caller, so the toolkit stays theme-agnostic
  (see `ui_primitives.c`). "Configurable" does not mean the widget
  reaches into `theme.h`.
- If two apps need slightly different behaviour, that's a **flag on the
  widget**, not a second copy. `ui_textview`'s `UI_TEXTVIEW_BODY_APP`
  exists exactly so Notepad can keep click-to-position while UI Demo
  pans.

The worked example is the text view (`userland/libs/ui/uui_textview.h`). Scrolling
used to be every app's own job: Notepad, Terminal and UI Demo each
carried the same ~20 lines of overflow check, strip reservation, track
paging, thumb-grab bookkeeping and wheel arithmetic. Three copies meant
three chances to get it wrong, and the newest of them shipped a
scrollbar that drew perfectly and did nothing at all, because it had
been given the layout half and not the input half. After the migration
those three apps call zero `widget_scrollbar_*` functions between them.

**The reason this is a rule and not a preference:** duplicated
behaviour doesn't fail loudly. It rots one copy at a time, and the copy
that rots is the one nobody is looking at. A control that owns its own
behaviour cannot be half-implemented by its next caller.

When NOT to follow it -- state the reason in a comment if you don't:
behaviour genuinely specific to one app (Calculator's key-to-operator
mapping isn't a widget), a single caller where the abstraction would be
invented rather than extracted (this codebase's standing rule is that a
mechanism arrives with its second real caller), or a case where hiding
the logic would make the app's own code harder to follow than the
duplication.

## The three interaction states

Every clickable control has them, and `enum ui_state`
(`userland/libs/ui/uui_widget.h`) is this vocabulary in code so the two can't
drift apart.

| State | When | Looks like |
|---|---|---|
| `UI_STATE_REST` | Idle | The control's own colours, no decoration |
| `UI_STATE_HOVER` | Cursor over it, nothing held | Whole control washed one step |
| `UI_STATE_PRESSED` | Held **and** cursor still over it | Washed two steps, content nudged 1px down-right |
| `UI_STATE_DISABLED` | Present but inert | Muted toward the background |

`ui_state_bg(base, state)` produces the wash from the control's *own*
colour. Don't hand-pick tints: the title bar used to carry a
specially-chosen lighter red for its close button purely because a
caller had no way to shift an arbitrary packed colour, and that whole
constant disappeared when this function arrived.

**The wash direction follows the control's brightness, not a fixed
"lighter on hover" rule.** The first version always lightened, which is
the textbook description and wrong here: this theme's grounds are
near-white, so hover moved the pixels by *two* and was invisible.
`gfx_luminance()` decides the direction, so a light control darkens and
a dark one lightens. That bug was found by reading pixel values off a
screenshot, not by looking at one -- see "Verifying" below.

**Flat, not bevelled.** No inset borders, no 3D edges. Pressed is a
darker fill plus a 1px nudge; the nudge is what makes it feel physical,
and the fill alone reads as a colour change rather than a press.

**The CHECKBOX is the exception: no hover wash, by default.**
`uui_checkbox`'s `hover_effect` is 0 unless an app asks for it. The
reason is what the wash actually covers -- the whole clickable area,
box *and* label, because a highlight smaller than its target misleads
about where to click. That is right for a button and wrong for a form of
checkboxes, where it reads as a block of colour sliding around after the
cursor rather than as feedback about one control. A checkbox also
already says what it is: the tick is the state, and hovering adds
nothing a user needs. An app that wants the wash sets `hover_effect = 1`
and gets exactly the old behaviour.

This is listed here rather than left implicit precisely because the
table above says every pressable control shows hover -- one documented
exception is fine, an undocumented one is a widget somebody "fixes"
later.

## Press, then commit on release

**A control must not act until the button is released over it.** Press
it, drag away, release: nothing happens. This is how every real button
behaves, and it's the user's last chance to change their mind.

Concretely:

1. `on_press` arms the control and records which one. It's called
   **every tick while held**, with live coordinates, so it also tracks
   whether the cursor is still over the armed control.
2. `on_release` commits -- but only if the cursor is still on the armed
   control.
3. Dragging off an armed control drops it to **REST, not hover.**
   Something about to be cancelled must not look like it's still being
   interacted with.

**`on_click` is a trap here.** Despite the name, the WM fires it on
button-*down* (`wm_input.c`), so nothing armed by `on_press` exists yet.
A control that commits there fires on press and can never be cancelled.
(**"Control Panel" throughout this file is the app now called System
Settings** -- renamed 2026-08-19, since Control Panel is Windows' name.
The anecdotes below are kept in the tense they happened in; renaming
them would falsify the history they exist to carry.)

This was found by building it wrong: the Control Panel's applets used
`on_click`, and the drag-away-and-release test simply opened the applet
anyway. Use `on_click` only for things that genuinely act on contact --
placing a text cursor, focusing a field.

The reference implementation is the title bar
(`wm_update_title_btn_press()`), which has worked this way all along;
`userland/libs/ui/uui_button.c` is the toolkit's version of the same shape.

For a control in a `ui_button_group`, all of that is already done:
**`ui_button_group_release()` returns the released button's code, or
-1 if the press had been dragged off it**, so committing correctly is
`if (code >= 0) act(code)` in `on_release` and nothing else. Calculator
and Notepad both acted from `on_click` until that return value existed,
and both were uncancellable the whole time -- which is also why there
is deliberately no `ui_button_group_click()` any more (see
`docs/decisions.md`).

## Scrollbars: what a real one does

A scrollbar looks trivial and has more behaviour than any other control
here. This section is the specification, written down because the
implementation has been rebuilt under it twice and each time something
in this list quietly stopped being true. Every point below is how
Windows, KDE, macOS and GTK all behave -- they differ on looks,
not on any of this. If a change makes one of these false, the change is
wrong even if it builds and even if the bar still moves.

**1. The thumb must not jump when you grab it.** Pressing anywhere on
the thumb and moving by N pixels moves the thumb by exactly N pixels,
from wherever it was. This means recording HOW FAR DOWN THE THUMB the
press landed, and subtracting it on every motion event
(`grab_offset_in_thumb`). Passing 0 there is the bug this section exists
for: the thumb then leaps so its TOP sits under the cursor, and the
control is usable only by catching its top edge exactly. It shipped that
way in the ring-3 Notepad, and the symptom reads as "the scrollbar is
broken" rather than as an off-by-a-grab-offset, which is why it survived.

**2. Dragging is absolute, not relative to the content.** The thumb
follows the cursor 1:1 in TRACK space; the content position is derived
from the thumb, never the other way round. A drag past either end
clamps, and dragging back returns along the same path -- no accumulated
drift.

**0. It is the OVERLAY BAR** (`uui_scrollbar_draw_overlay()`, Windows
11's and Plasma's; this look picked 2026-12-27): a pale round groove and a
round thumb EXACTLY its width, both clear of the strip's far edge and of its
two ends (`uui_scrollbar_thumb_inset()`) -- no rim of groove beside the
thumb. Held, the thumb is the accent. **`desktop.scrollbars`
decides when it shows**: Always (the default, Windows 11's "Always show
scrollbars") draws groove and thumb at rest and the pointer only darkens
them; Automatically keeps a 3 px thumb at rest that widens under the
pointer. Its corners are the Scrollbars group's (`utheme_radius()`, fully round
at Small). No arrows. The strip is `uui_scrollbar_overlay_width()`, four fifths of
a line, measured in the interface face, and it is RESERVED: the content
stops short of it, so the thumb never covers text (chosen over a bar
floating on the content, 2026-10-10) -- except the Terminal, whose resting
thumb fits in its margin and whose bar widens over the last column, so
its grid keeps that column -- and stays thin at rest even under Always
(`UUI_SCROLLBAR_FLOATS`), or the groove would hide that column's text; a
sidebar's floats the same way. **A THEME THAT DRAWS THE BAR (Classic 95)
ENDS THE FLOATING**: its trough is opaque, so a view whose bar floats asks
`uui_scrollbar_themed()` and gives it a strip of its own, flush with the
box's edges -- the File Manager's places hid a drive's free space. A scrolling view gets all of this, and
points 1-5 below, by embedding `uui_sbar` (`ui/uui_sbar.h`) -- every
list-shaped widget and the Terminal do, so they cannot drift apart.

**3. The trough pages, the thumb drags, the arrows step.** A press on
the track above the thumb goes back one visible page, below it forward
one page, and a stepper arrow (where the app asks for them) moves one
line. Three zones, three different amounts. **An arrow held down is drawn
pressed, and no widget has to say so**: `uui_scrollbar_hit()` answering an
arrow during a press records it, uapp ends it at the release
(`uui_scrollbar_press_begin()`), and it comes up while the pointer is off
it, as in Windows. A trough click that jumps
straight to the clicked position instead of paging is a different
convention -- macOS offers it as an option, KDE as `scrollbarLeftClick`
-- and this toolkit deliberately pages, so don't "fix" it to jump.

**4. The thumb has a minimum size** (`UUI_SCROLLBAR_MIN_THUMB_H`).
Proportional sizing alone makes the thumb vanish on long content, and a
0px thumb is a control you cannot grab at all.

**5. The hit area and the drawn thumb come from the same rectangle.** The
thumb's slot is the target -- the whole strip across, to its very end --
and the overlay bar draws the thumb an inset inside it on every side. They
must come from one geometry function -- `sb_geometry()` here, which
draw, hit-test and the drag maths all call. Two derivations is the
classic way a scrollbar ends up drawing in one place and responding in
another, and the copy Notepad used to carry did exactly that.

**6. It must be wide enough to hit with a mouse.** The strip is
FONT-DERIVED (`uui_scrollbar_natural_size()` /
`widget_scrollbar_natural_size()`, `char_w + 6`), which is also this
document's size-everything-from-the-font rule -- but the floor is
ergonomic, not aesthetic. An app that hardcodes a pixel width gets a bar
that is right at exactly one font size and, in Notepad's case, an 8px
strip with a 6px thumb that was genuinely hard to click. **Take the
width from the widget.** Passing your own is supported -- it is a
parameter of every scrollbar call -- but the DEFAULT must come from the
widget or the desktop's bars stop matching each other.

**7. The wheel scrolls the CONTENT, and never needs the bar.** A
control with `UI_SCROLLBAR_NEVER` still scrolls. The bar is an
indicator and a handle, not the mechanism.

**8. It is an indicator even when it cannot scroll.** The track is drawn
whether or not there is a thumb, so you can see the control is
scrollable before you go looking. (The near-invisible modern style needs
hover-to-expand to compensate, and these widgets deliberately keep no
hover state.)

**9. Every control that DRAWS a bar must HANDLE one.** This is not a
ninth behaviour so much as the reason the previous eight keep getting
lost: `uui_scrollbar` is a stateless drawing-and-hit-testing primitive,
so a control that draws it and forwards no input gets a perfect-looking
bar that does nothing at all. That has now shipped three times -- UI
Demo kernel-side (drew it, no input), the ring-3 Notepad (dragged from
the wrong grab offset), and `uui_listbox` (drew it, and a click on it
did not even reach the widget; in a dropdown popup it dismissed the
popup instead of scrolling). The last was found by a user dragging it,
after a 28-check suite passed.

If you add a scrollbar to a control, add `press`/`drag`/`drag_end` to
that control in the same change, and a check that asserts the view
MOVED. "It responds" is not "it scrolls", and an absence check ("the
drag changed no selection") passes happily against a dead bar.

**10. A wheel, a trough click or a key GLIDES; a drag does not.** The
view eases to its destination over `UUI_SCROLL_MS` (~150 ms, ease-out,
Qt's figure) and the thumb moves with it, so a notch reads as motion
rather than a cut. The thumb under a held button follows the cursor
1:1 (rule 2) and never eases. `desktop.smooth_scroll` turns the glide
off system-wide. The mechanism is `ui/uui_scrollanim.h`; the rule for
what animates and what does not is `docs/conventions/INDEX.md`'s "A
SCROLL GLIDES AS A DISPLACEMENT".

**Looks, as distinct from the nine behaviours above: the SHAPE is the
app's.** `struct uui_scrollbar_style` carries a radius per part, and the
default is `UUI_SB_CAPSULE` on both -- Plasma's groove and handle, which
is what Konsole shows. An app that wants something squarer passes its
own style to `uui_scrollbar_draw_styled()`; nothing about the nine
points changes with it, and the hit test stays rectangular, so a click
on a rounded-away corner still belongs to the bar.

`tools/tests/gui/scrollbar_test.py` asserts points 1, 2, 3 and 6 against the
ring-3 Notepad; `tools/tests/gui/uidemo_test.py` asserts 1, 2, 3 and 9 against the
listbox and the dropdown popup. Run both after touching either
scrollbar port.

**11. The thumb, the view and the wheel agree -- and a NEW scrolling view is tested for it.** A view opens
with its thumb at the top; the wheel DOWN moves the content on and the thumb DOWN; a click in the trough below
the thumb pages down and above it pages up; dragging the thumb down moves the view down. The painter counts a
vertical bar's offset from the BOTTOM (a terminal's scrollback), so a view that counts from the top and calls it
raw draws the thumb mirrored and runs the trough and the drag backwards -- the Retro Launcher's grid, the Log
Viewer's list and the media list all did, unseen until a folder of hundreds of programs gave the grid something
to scroll. `tools/tests/gui/scroll_test.py` reads the thumb's pixels and checks all of this; **a new scrolling view is
not finished until it has been run there** (userland/CLAUDE.md, rule 10; `docs/conventions/INDEX.md`).

## Rubber-band selection: what a real one does

Drag on empty space -- in a list of rows, off a row's icon and name too --
and a rectangle selects what it touches. Like the
scrollbar above, it looks trivial and has more behaviour than it
appears, so this is the specification. Windows, KDE, macOS and GTK agree
on every point below; they differ only on whether the band is drawn as a
translucent fill or an outline.

The implementation is `userland/libs/base/rubberband.c`, shared by every ring-3
surface -- so there is one of these, not one per surface. A caller
supplies item geometry through `struct rb_ops` and does its own drawing;
everything below belongs to the module, not to the app. Each point is a
case in `userland/tests/rubberband_test.c`.

**1. Selection updates LIVE as the band sweeps.** Items highlight the
moment the band touches them, not on release. Anything else makes the
drag feel like it is not doing anything.

**2. Pulling the band back off an item DESELECTS it.** This is the point
that separates a real implementation from a plausible one, and the only
one a growing band cannot test: recompute the selection from the
selection-as-it-was-at-press on every motion, never accumulate into it.
An accumulating version is pixel-identical while the band grows.

**3. Dragging up-and-left is an ordinary drag.** The band's rectangle is
normalised. A version that forgets selects nothing in that direction and
passes every other check, because tests are naturally written
down-and-right.

**4. A small movement is a CLICK, not a tiny band.** Below a few pixels
of travel the gesture is a click; otherwise every click is a degenerate
zero-size band. A plain click on empty space then clears the selection,
which falls out of the same rule (an empty band selects nothing) rather
than being a special case beside it.

**5. A modifier composes with what was already selected.** Plain drag
replaces; Ctrl/Shift adds. Both must stay correct while the band SHRINKS
as well as grows, which is why the base selection is remembered for the
whole drag rather than just its first frame. A modified click on empty
space must NOT clear the selection -- that is the whole point of holding
the modifier.

**6. The band draws LAST, above the items it crosses.** Drawing is
immediate-mode here, so z-order is call order -- the same rule popups
follow. It is GLASS, on the desktop and over a listing -- a faint translucent fill and a
firmer edge (`uui_glass_round_rect()`), Windows' and KDE's band -- so
the highlights the user is watching appear still show through it. (It
was an outline while the drawing layer had no alpha blend.)

**7. Damage the UNION of where the band was and where it is.** The
compositor repaints declared damage only, so damaging just the new
rectangle leaves the old outline on screen. Track the rect as DRAWN, not
as computed -- the same bookkeeping rule the cursor follows.

## Menus: the one control that opens on press

`uui_menubar` (`userland/libs/ui/uui_menubar.h`) is the exception to the
press-then-commit rule above, and it is an exception every real desktop
makes. **A menu bar title opens its menu on button-DOWN.** Press "File"
and the menu is there immediately; you may then release and click an
item, or keep the button held, slide down and release over the item you
want. Both gestures work, and both are how Windows, KDE, GTK and macOS
behave.

The half of the rule that protects the user is kept: **the item still
commits on RELEASE.** Press "Exit", drag off it, release -- nothing
happens. `tools/tests/gui/menubar_test.py` asserts exactly that, and it is the
only check in that file that can tell the two apart: every other one
presses and releases in the same place, so a menu that acted on press
would pass all of them.

The rest of the behaviour, all of which real toolkits implement
identically:

- **Sliding along the bar with a menu open SWITCHES menus.** That is
  what makes a menu bar browsable in one gesture.
- **A submenu opens on hover**, after a short travel onto its parent
  row, and does not close when the cursor briefly leaves the parent on
  the way to it. Re-opening an already-open submenu on every motion
  event repaints continuously -- same contract as `on_hover`.
- **A click anywhere else DISMISSES, and the menu owns that click.** It
  must not also reach whatever is underneath. This has its own check
  because the obvious one ("the menu closed") stays green when the click
  falls through; what catches it is measuring the caret.
- **Esc closes ONE level**, not the whole chain.
- **Separators, section captions and disabled rows are skipped by the
  arrows** and commit nothing when released on.
- **A menu taller than its room SCROLLS** (Win32's and GTK's): an arrow
  strip at the top and bottom, a click on one moving a row and greyed at
  its end, the wheel three rows a notch, Home/End, and the highlight kept
  in view. Its room is the screen for a popup surface, the bounds for one
  drawn in-window -- so a list of windows or choices is never cut where
  the screen ends (`tools/hostchecks/uitest/menuscroll_uitest.c`).

**A CONTEXT MENU IS THE SAME WIDGET AND OPENS ON THE SECONDARY
RELEASE.** `uui_menubar_open_at()` puts a free-floating popup at a
point, so an app does not draw its own menu (Qt's QMenu and GTK's
GtkPopoverMenu are one class serving both, and two implementations drift
in the ways a user notices). The exception above does NOT carry over to
it: `uui_router_release()` runs for every button while only the PRESS is
filtered to the primary one, so a menu opened during the secondary press
is handed that gesture's own release and commits whichever row was under
the cursor. Arm on the press, open on the release -- Win32's
WM_RBUTTONUP. And **the press should select what it points at first**
(`uui_fileview_select_at()`): a menu that acts on some other row is how
a file manager deletes the wrong file.

**EDITABLE TEXT HAS ITS MENU ALREADY.** Every text field, editor and
read-only text view gets the edit menu (Undo, Redo / Cut, Copy, Paste,
Delete / Select All) from the toolkit, on the secondary release, the
Menu key or Shift+F10 -- `ui/uui_editmenu.h`, opened by uapp for any
widget whose `edit_target` answers. Do not add one to an app. A
password field greys Cut and Copy, and read-only text shows only Copy
and Select All, because rows the text can never use are left out, not
greyed.

**Per-item state is asked for, never stored in the menu.** The tree is
`const`; an app sets `item_flags` and the widget queries it per item on
every draw and hit test. There is deliberately no "refresh the menu"
call to forget.

**A menu is its own surface, placed by the compositor.** Windows
constrains a menu against the monitor work area and KDE lets the
compositor resolve an `xdg_popup` positioner; a TWP client's menu is a
popup surface (`WIN_REQ_POPUP`) the compositor flips/slides/clamps
against the work area, so it may leave the window, and a press outside
the client's surfaces dismisses it and is consumed. Still pass
`uui_menubar_set_bounds()` the content rect: it is the in-window
fallback when no surface is granted. See `docs/decisions.md`.

**Alt+letter mnemonics do not exist here yet.** They became possible
when Alt stopped being an ESC prefix for windows (`api/keyboard.h`,
"Ctrl and Alt"): Alt-F is now 'f' with `KEY_MOD_ALT`, distinct from
Esc. `KEY_F10` focuses the bar -- Windows' own second binding.

**A TRAY FLYOUT IS THE SAME CARD, laid out as an applet** (2026-10-03,
mockups N1/V1/B1; `apps/system/toywm/wm_flyout.h`): a header with a round badge -- the
state in a word, then how (Connected / Wired, net-718ebf, 1 Gb/s) -- a
switch at its right when the thing can be turned off, captioned sections
(TRAFFIC, DETAILS, APPLICATIONS, OUTPUT) between hairlines, and a footer
band: the primary actions outlined on the left, the way to Settings on
the right. Text at rest blends against the card (`wm_flyout_ink()`),
never a guessed colour. A disabled action stays visible, greyed.

**Corners: one radius per GROUP, from the theme** (`desktop.corners`,
Appearance > Advanced). A preset -- Square, Small (the default: Windows
11's numbers), Medium, Round -- or Custom, five pixel values: **Controls**
(buttons, text fields, dropdown boxes AND their open lists, segmented
buttons, check boxes) 4, **Popups and menus** 8, **Windows** 8,
**Selection** (a selected row, card or icon) 4, **Scrollbars** 3. Drawing
code asks `utheme_radius(UTHEME_R_*)`, or `uui_control_frame()` /
`uui_control_radius()` / `uui_select_radius()` -- never a literal. A
switch and a slider's thumb stay fully round
(squared only when Controls is 0); a focus ring
and a spin box are still square.

**A title bar is quiet** (picked from mockups, 2026-12-25): 32 px, thin
glyphs bare on the bar, a face at the Controls corner only under the
pointer, close red only then, and the bars of windows behind PALE so the one
in use stands out. Its buttons are `ui/uui_caption.h`'s in every style;
anything that pictures a window draws them with it.

**How a menu LOOKS: one card, for every menu.** An app's menu bar
dropdown, its right-click menu, the desktop's, the window menu and the
taskbar's are all `uui_menubar`, so they are one design -- Windows 11's
(chosen from mockups on 2026-10-01, Plasma and a dark shell beside it):

- **The card** (`ui/uui_popup.h`): a step lighter than the chrome, a
  1px hairline, corners at the Popups group's radius (8 px at Small; see
  "Corners" below), a shadow below its top edge. A popup SURFACE is painted
  square and the compositor cuts its corners, continuing whatever edge
  the widget drew; a menu drawn in-window rounds itself.
- **Rows twice the line height plus air** (32 px at 14 px) -- a pointer
  aims at them. Hover is a rounded grey PILL inset from the card's edge,
  not a band across it. **`desktop.menu_spacing` tightens every menu
  at once** (Appearance > Windows): comfortable (that), compact (the line
  plus 12, Windows 11's mouse menus) or dense (plus 8, Windows 10's
  classic ones) -- the row, the card's air and the icon, nothing
  horizontal, and never the menu BAR's own strip. Read when a menu
  opens, so a menu and its submenus keep one spacing while up.
- **An icon gutter**: a row may carry an icon, tinted by the ACTION ROLE
  of what it does, exactly as a command bar's buttons are (`icon`,
  `tint` on `uui_menu_item`); a tick takes the gutter in the accent. A
  disabled row's icon greys with its label.
- **The key that does the same, right-aligned and dimmed** -- a label
  only; the app binds the key. A submenu row ends in a stroked chevron.
- **Separators run edge to edge.**
- **A section caption** (`UUI_MIS_HEADER`, a jump list's "Recent Files")
  is grey, bold and shorter than a row, starting at the icon column; it
  is never hovered.
- **A command strip** (`UUI_MIS_STRIP`) across the top for a file's
  verbs -- Cut, Copy, Rename, Delete as icon buttons -- names the hovered
  button in a tip under it, because an icon alone is not a label.
- **A row button** (`btn_icon` on `uui_menu_item`, Windows' jump-list
  pin) sits at the row's right end and is drawn only while the row is
  hovered, its name in a tip under it; the level is widened for it, so a
  label never runs under it. The mouse alone reaches it, so the same
  command is also somewhere a key gets to (the jump list: the row's
  right-click menu, and Delete).

**A BUTTON'S MENU opens under the button, and at a window's right end it
opens LEFTWARDS**, its right edge on the button's right edge (Windows 11's
and GNOME's ☰): a menu run past the window's edge reads as belonging to
something else. `uui_menubar_open_below()` does it whenever the menu would
cross the bounds' right edge (`uui_menubar_set_bounds()`, the window), so a
caller only sets its bounds; the popup still flips at the SCREEN's edges.

**The WM's context menus take the keyboard** while open: arrows, Enter,
Esc one level at a time, and a letter jumping to its row -- the
widget's keymap, through the overlay registry's `key` op.

## Transparency: the shell's surfaces can be glass, and the default is opaque

Settings > Appearance > Transparency turns the taskbar, Start, every
menu and (by choice) windows into glass -- Windows 11's Acrylic and
Mica, KDE's Blur and Translucency (`docs/decisions.md` has the
comparison). Three rules for anything drawn on it:

- **The ground is the compositor's** (`wm_glass_paint()`; a client menu
  marks its ground, `UUI_POPUP_GLASS`). Design every surface OPAQUE
  first -- that is what most people see -- and let glass be a variation.
- **Resting text blends against the glass** (`UGFX_TRANSPARENT` as its
  `bg`), so it carries no halo; a lit row -- hover, selection, a pressed
  button -- stays an opaque pill, which is what keeps it readable over a
  busy backdrop.
- **Contents never go see-through on their own.** A window is translucent
  only by the window setting, whole, never because an app drew a lighter
  ground.

## The desktop: icons are glass over the wallpaper

The desktop shows a photograph, so nothing on it is a solid fill:

- **A selected icon is GLASS** -- white laid over the wallpaper with a
  rounded edge (`uui_glass_round_rect()`), Windows 11's desktop. A solid
  accent block hid the picture and read as a different control from
  the File Manager's soft selection.
- **The icon under the pointer gets a fainter wash** -- the hover state
  every desktop has and this one did not. Only the bare desktop lights
  one: never through a window, an overlay or the taskbar
  (`wm_point_on_desktop()`). Selected-and-hovered is a step brighter.
- **The menus are the card above.** Over an icon: the file's verbs as a
  strip, then Open and Properties. Over the background: Open > by the
  Start menu's categories (so there is no cap to fall off), the
  desktop's own verbs (New > Folder or Text document, which open into
  rename; Paste; Undo: <what>; Refresh; Sort by > name, type, size or
  date; Icon size >; Auto arrange icons; Show desktop icons), then
  System Settings. Sort by, Auto arrange and Show desktop icons are
  settings (Desktop > Icons), so the menu and Settings agree.
- **Undo takes back the desktop's last file operation** (Ctrl+Z, or
  the menu's row): a move, a copy, a rename, a new item, a delete to
  the Recycle Bin. The first such operation shows a card with Undo,
  ONCE EVER -- on every move it was noise; after that the menu and the
  key carry it, as Explorer's do.
- **Rename happens in place** (F2, or the strip): the caption becomes a
  field, Enter or a click elsewhere commits, Esc abandons. A launcher's
  caption is its `Name=`, so that is what changes -- KDE's rule.
- **Properties opens the Properties app** with the path (Alt+Enter).
- **A file is drawn as its type** -- the File Manager's icon for it
  (`ufiletype_icon()`), so the two views of one folder agree -- **and a
  picture or a video as itself**: its thumbnail in a thin white frame,
  a video with a play mark, a folder with its first two pictures laid
  across it. The type icon shows until the thumbnail is ready.
- **An icon a drag rests on says what a release does**, Explorer's
  rule: it lights like a selection and the drag's label reads "Move to
  Box" ("Copy to" with Ctrl), "Open with Image Viewer", "Notepad can't
  open .qoi files" (and the release then does nothing), or "Move to
  Recycle Bin". A plain file under the pointer is no target. The same
  for an icon dragged on the desktop and files dragged from a window.
  What is carried is seen through, and has no caption over a target.
- **The Recycle Bin is an icon** (a `.desktop` with `AppId=trash`):
  drawn full or empty, opened in the File Manager, Empty and "Recycle
  Bin settings..." on its menu. Whether it shows, and how long and how
  much it keeps, are settings (Storage > Recycle Bin); turning it on
  brings back a deleted one, as Windows' Desktop icons checkbox does.
- **The File Manager's Folder Options apply here too**
  (`base/ufolderopts.h`): single click, thumbnails and their size cap,
  hidden files, extensions, asking before a delete. In single-click mode
  a plain click opens on RELEASE (Ctrl and Shift still select), and the
  icon under the pointer underlines its caption and shows the link hand
  -- Explorer's "underline icon titles" mode.

## Closing a window: Esc doesn't, Alt+F4 does

**Esc is app-local and closes nothing.** It cancels a dialog, closes a
menu, clears a selection. It used to quit six apps, which is not what
Esc does on any desktop and which put unsaved work one stray press away
once Esc became the menu-close key too. **A dialog names its Cancel (or
its only button, Close) in `uapp_window_desc.cancel_button`** and the
toolkit does the rest: an open list or a control that uses Esc has it
first. `tools/checks/check_dialog_esc.py` refuses a dialog without one.

**Alt+F4 closes the focused window, and the window manager handles it**
-- it never reaches the app, exactly as on Windows (routed through
`DefWindowProc` to `WM_SYSCOMMAND`/`SC_CLOSE`) and KDE (a KWin global
shortcut). An app that could swallow the shortcut would defeat its
purpose.

**What the app still decides is whether it closes.** All three routes --
the title bar's X, the context menu's Close, and Alt+F4 -- go through
one `wm_request_close()`, which ASKS a ring-3 client with
`WIN_EV_CLOSE`; returning 0 from `uapp_desc.on_close` refuses. Do your
cleanup there and return 1, or refuse and stay open.

Two things this rule is worth stating for. A window operation must not
have one route that asks and another that seizes: the context menu's
Close used to call `close_window()` straight, so right-clicking closed
a client that had explicitly declined. And when you add a fourth route,
route it through the same function rather than repeating the client
check -- that check being repeated is what let the third one drift.

**Alt+Space opens the focused window's menu**, at its corner, and the
window manager handles it as it does Alt+F4 -- Windows' system-menu
shortcut (KDE's is Alt+F3). It is the way back from FULLSCREEN, which
has no title bar and hides the taskbar, and whose content right-click
belongs to the app: before it, a window put in fullscreen from the menu
by an app with no F11 of its own could only be closed. **Unlike Alt+F4
it can be inhibited**: a window holding the shortcut inhibitor (DOOM in
play) receives it as a key, and Alt+F4 stays the one break.

**Always on Top is the window's, from three places that agree**: the
window menu's ticked row, Ctrl+Super+T on the focused window, and a
program's own request (`uapp_set_above()`). A pinned window stacks over
every unpinned one but takes focus like any other -- clicking the window
under it focuses that window and leaves the pin on top -- and its
taskbar button carries an amber pin. A focused fullscreen window goes
over it, as in KWin.

## When an app stops answering

A window that will not close is either **declining** or **wedged**, and
those want opposite responses. Never treat a timeout as evidence of
either: ask the client whether it is alive (`WIN_EV_PING`, answered by
Toykit's loop) and let the answer decide. `docs/decisions.md` has the
full reasoning.

Three rules the WM follows here, worth matching in anything similar:

- **Mark, don't interrupt.** A hung window gets "(Not Responding)" in
  its title bar. The modal only appears once the user has actually asked
  it to close -- a dialog that appears on its own, over whatever they
  were doing, for a window they never touched, is worse than the hang.
- **Offer verbs, not Yes/No.** The buttons are "Force Quit" and "Wait",
  because the user is choosing between two actions rather than answering
  a question. `confirm_dialog_open_labelled()` exists for this.
- **"Wait" must not be permanent.** It re-arms the check rather than
  suppressing it, so an app that was merely slow gets another chance and
  one that is truly stuck can be offered again. Getting this wrong is
  invisible until someone presses Wait twice.

## Status bars: panes, not a string

`uui_statusbar` carries a MESSAGE that stretches and INDICATORS that do
not, which is the shape Win32's `SB_SETPARTS` (a `-1` last part) and
Qt's `addWidget` vs `addPermanentWidget` both arrived at. An indicator
that slides around as the message changes is unreadable at a glance.

Two rules: pane widths are in **characters**, not pixels, so the strip
reflows with the font like everything else here; and the text is the
**app's own buffers**, not copied, so updating the status is assigning a
string and there is no set/get pair to keep in sync.

Real toolkits sink each part behind a bevel. This one does not bevel
anything, so parts are separated by a hairline and the strip by a
hairline along its top.

When testing one, pair the halves: "the indicator changed when the
cursor moved" is satisfied by a bar that repaints everything, and "the
message did not change" is satisfied by a dead indicator. Assert both.

## Keyboard: focus, and what a control owes it

A window's widgets share one focus ring (`userland/libs/ui/uui_route.h`).
Tab and Shift-Tab cycle it, clicking a widget focuses it, and the
focused widget gets every key that isn't Tab. **Route keys by focus, not
by trying each widget in turn** -- the second arrangement works with one
keyboard-taking widget and silently breaks with two, because the first
one tried swallows everything it recognises. That is not hypothetical:
`ui_dropdown` handles arrows even while closed, which left a `ui_listbox`
beside it completely unreachable from the keyboard.

A widget joins the ring by exporting a `ui_focus_ops` table. What it
owes:

- **Draw a focus ring** (`ui_focus_ring_rect()` for the standard one), or
  show focus some other way it can justify -- `ui_textbox` shows a caret
  instead, so its `draw_ring` still draws the ring but its `set_focused`
  is what turns the caret on.
- **Decline focus when it can't use it.** `accepts_focus` returning 0
  makes Tab skip straight over it. A disabled control that can still be
  tabbed to is a dead stop the user has to press Tab twice to escape.
- **Not check focus itself.** By the time `ops->key` is called the
  manager has already decided; a widget re-checking is a second source
  of truth.

Two bindings every focusable control should honour, because every
toolkit has them: **Space and Enter activate**, and arrows navigate
*within* a control (a button group's buttons, a list's rows) rather than
between controls.

**Shift-Tab needs the modifier bits.** Tab is 0x09 with or without
Shift, so `on_key`'s `mods` parameter is the only thing separating them
(see `api/keyboard.h`). Most other bindings should ignore `mods`
entirely: Ctrl and Alt are already folded into the key itself, so
`key == 'a' && (mods & KEY_MOD_CTRL)` is never true -- match 0x01.

**A KEY THE UI NAMES WORKS IN EVERY STATE THE UI CAN BE IN** (2026-12-18,
the maintainer's rule). A menu row's accel, the shortcut list (F1), a
tooltip's "(Ctrl+O)" -- each is a promise, and it holds with the menu bar
folded behind ≡, a pane hidden, a window too narrow for its toolbar. F10
"opens the menu bar" did nothing while the bar was folded until stage 1b
of `docs/design/app-commands-design.md` (KDE opens the hamburger menu
then). A test of an advertised key presses it in each state the window
offers, not only the default one.

## When feedback is required -- and when it isn't

Feedback is required when the user **did something and the result isn't
otherwise visible**:

- Any control that can be pressed shows hover and pressed states.
- An action with no visible outcome must produce one (a message, a
  changed value, a redraw). Silence reads as breakage.
- An action that is refused says so. `ata nodma` returning "refused --
  a transfer is in flight" is the shell equivalent of this rule.

Feedback is **not** wanted when the result is already the feedback:

- Selecting a timezone changes the clock; it doesn't also need a
  confirmation.
- Typing shows the character. Don't flash anything.
- Passive or continuous states (a clock ticking, a progress bar
  advancing) aren't "feedback" and shouldn't be decorated as if they
  were.

The failure mode to avoid is a UI that congratulates itself. If a
reasonable person would say "yes, obviously, I just did that", the
feedback is noise.

## Hover

`on_hover` (the toolkit's router, `userland/libs/ui/uui_route.h`) is delivered every tick
while the cursor is over a window's content with no button held, and
once with `(-1, -1)` when it leaves so the app can clear its highlight.

Two rules that keep it cheap and honest:

- **Return 1 only when the hovered item actually changed.** Returning 1
  every tick repaints the window continuously. Same contract as
  `on_press`, for the same reason.
- **It reaches unfocused windows too** -- the only app callback that
  does. A control that stays inert until you've clicked its window
  first feels dead in exactly the moment hover exists to prevent.

Hover is suppressed entirely while anything is held, armed or being
dragged: the press visual owns the feedback then. **The hovered WINDOW
is frozen too** -- no leave, no enter until the release, Wayland's
implicit grab (`wm_update_content_hover()`). A leave mid-press would
reach a client as a move to `(-1, -1)` with no button held, which an
app tracking a drag in `on_motion` reads as the release.

**A control built on `ui_button_group` gets all of this without
writing any of it.** `ui_button_group_hover()` maintains each button's
`hovered` flag and returns the changed/not-changed answer this contract
wants, so the app's `on_hover` is a forward into it -- exactly as its
`on_press` already forwards into `ui_button_group_press()`. Hand-rolling
a `hover_index` next to a group is a sign of not knowing the function
exists; the Control Panel tracks its own only because its applet grid
isn't a button group.

## What every app owes a person: greyed commands, selectable text, a font put back

Four things a new app is checked for, each learned from a bug (the
reasoning and the worked example are in `docs/conventions/gui-toolkit.md`):

- **A control that cannot act is greyed, not offered.** A magnifier at its
  limit, Back with no history, Save with nothing changed, Copy with nothing
  selected: say it in `item_flags`, which the toolbar and the menu bar
  both ask on every draw. Windows greys these; so does every toolkit. A
  click that does nothing teaches a person the app is broken. Where the
  app knows WHY, it says so: a toolbar's `why(code)` puts the reason under
  a greyed button's tooltip ("Unmount it first", Disks).
  **The exception is a menu made for ONE thing** -- the ⋯ of a program's page in
  Retro Launcher: what can NEVER apply to that thing is left out (a DOS game
  has no Windows calls), as Explorer's right-click menu does. What cannot act
  only NOW is still greyed, and the menu bar still lists everything.
- **Text a person reads can be selected and copied.** Drag to select,
  Ctrl+A for all, Ctrl+C to copy, a right-click menu with Copy and Select
  All, a double click for a word and a triple for the line (`uui_edit`'s,
  so `utext` and every `uui_textbox` have them); the text cursor over the text, the HAND over a link (never the text
  cursor on a link), and a drag that starts on a link selects instead of
  following it. A read-only page is no exception -- a browser's and a
  PDF's are read-only.
- **The selected font is the process's, so put back the one you found.**
  A widget that leaves its zoomed face selected zooms every widget drawn
  after it.
- **A text field shows the text cursor, blinks its caret, and its Enter
  answers the dialog** -- in a window and on a surface the compositor
  draws alike (the login screen, the Authentication Required dialog).
  A dialog names its default button (`uapp_window_desc.default_button`);
  a compositor overlay with a field fills `text_at`, which gives it both
  the pointer and the blink. Every real system does all three; a field
  missing one reads as broken. Pictures on those surfaces are the theme's
  icons, never glyphs drawn from shapes.

`tools/checks/check_control_states.py` and `tools/checks/check_font_state.py` enforce
the parts a script can see; the rest is the person writing the app.

## Layout and text

- **Never draw text into a fixed box with `gfx_draw_string()`.** It
  draws past any boundary you had in mind. Use
  `gfx_draw_string_clipped()`, and `gfx_text_width()` to measure. This
  has caused the same bug twice in different files -- see
  `docs/decisions.md`.
- **`gfx_draw_string_clipped()` bounds WIDTH ONLY. Budget the height
  yourself.** The name reads like it handles both; it takes a `max_w`
  and has no notion of a row limit, so a line drawn below the bottom of
  its box lands wherever the caller put it. A panel that emits rows in a
  loop must stop at the last one that fully fits (`if (ly +
  gfx_char_h() > y + h) break;`) -- otherwise it keeps drawing into
  whatever is underneath. This is the *other* half of the rule above and
  it went unnoticed until the Control Panel was resized small: System
  Info's lower rows carried on down the desktop, outside any window.
  Nothing reaches the screen now (the WM clips app drawing to its
  window, below), but stopping cleanly still beats a final row sliced
  through the middle of its glyphs.
- **An app cannot draw outside its own window, and must not rely on
  that.** `wm_render_frame()` narrows the clip to each window's content
  rect for the duration of its `on_draw()`. That's a containment
  boundary, not a licence to overdraw: clipped-away drawing still costs
  the CPU that produced it, and a control the user can't see is still a
  control that mis-reports its layout to hit-testing.
- **Size boxes from font metrics, not constants.** `gfx_char_w()`/
  `gfx_char_h()` change with the font size setting; a hardcoded cell
  width is correct at exactly one font.
- **Measure text with `gfx_text_width()`, never `strlen * char_w`.**
  That identity STOPPED HOLDING when a proportional face became
  loadable from `/usr/share/fonts`: widths are the sum of per-glyph
  advances (`gfx_char_advance()`, `ugfx_char_advance()`) now. The trap
  is that the wrong version still looks right on the default face,
  which is monospace -- a call site that multiplies is invisible until
  somebody selects a proportional face, and then its labels overlap.
- **A DIALOG'S BUTTON ROW IS CENTRED: equal room left and right of it**
  (2026-12-18, the maintainer's rule) -- a message box, an About box, a
  question, a list's Close. A row of ONLY buttons is one item laid out
  `UUI_CENTER` in the dialog's column, never pushed right by a
  stretching spacer: a spacer row looks right-aligned in code and comes
  out lopsided once the box is wider or narrower than the row expected
  (uui_msgbox's Save / Don't save / Cancel sat 29 px from the left edge
  and 7 px from the right). A SPLIT row -- something at the left (Restore
  defaults, a note) and the answers at the right -- spans the width, its
  two ends at the same margin. **Either way, check it by PIXELS**: the
  gap from the window's left edge to the row's first control and from
  its last control to the right edge, read from a settled frame, agree
  within a pixel or two -- a screenshot that "looks fine" at thumbnail
  size is how the lopsided box shipped. `row_gaps()` and `row_centred()`
  (`tools/lib/pixel_probe.py`) measure it; `dialog_buttons_test.py` opens
  the shared ones, and a new dialog is added there.
- **CONTROLS SIDE BY SIDE ARE ONE HEIGHT, and a text beside one is level
  with it** (2026-12-30, the maintainer's rule). Every one-line widget --
  a button, a text field, a number box, a list's closed box, a segmented
  choice -- asks for `utheme_control_h()`, so a plain `UUI_ROW` is even by
  itself; a control placed by hand takes the same number, never a
  `ugfx_char_h() + N` of its own. A label, a colon or a unit in the row
  gets `UUI_CENTER`, or it stands at the row's top. A window's ONE BAR is
  the thinner exception: its buttons, its path and its search are all
  `utheme_bar_h()`. A new one-line widget
  sets `ops->one_line`. **The toolkit reports a row that is not even**
  (`uapp: uneven row in ...` in the layout log) and `gui_regress.py` fails
  the tool that saw it; one uneven on purpose carries `UUI_UNEVEN_OK` and
  says why.
- **A LOOK IS CHANGED IN ONE PLACE** (2026-12-30, the maintainer's rule):
  a height, a gap, a radius, a duration or a colour more than one widget
  uses is one named thing in `utheme.c`, and what a theme or a person may
  want different is a theme metric or a setting on top of it, as
  `control_height` is. Before typing a number into a widget, look for its
  name; when there is none and a second place needs it, give it one.
- **Budget both axes.** A row sized to exactly `gfx_char_h()` has the
  glyph's own background painting over its border.
- **One hit-test per control, shared by drawing and input.** The
  Control Panel's first version computed cell geometry separately in
  the draw and press paths and tested clicks in the wrong coordinate
  space entirely -- a grid that rendered perfectly and opened nothing.

## Colours

`userland/libs/ui/utheme.c` holds the named colours, and it is the only
palette -- `apps/theme.h` was a second copy for widgets that no longer
exist and has been deleted. Take a colour from a `UTHEME_*` role rather
than typing an RGB triple; add a role only when a second caller needs
the same colour.

Semantic colour is separate from decoration: the close button is red
because closing is destructive, not because it looks nice.

**A command bar may colour its actions by WHAT THEY DO** -- the Image
Viewer and the File Manager do -- and the colours are the theme's ACTION
ROLES (`utheme_action()`: navigate, view, create, edit, danger, arrange,
media), never RGB typed into an app. A `uui_toolbar_item`'s `tint`
names the role, and the icon is drawn symbolic in it. The same command
takes the same colour in every app, so delete is red wherever it is.

**A SEVERITY is a role too, and never only a colour** --
`utheme_severity()`: error (a red) and warning (an amber, lighter than
the red), dark enough for text on white. Kept apart from the action
roles because they mean different things, even where today's error red
equals the danger red. Wherever one is drawn it comes with a SHAPE that
differs as well -- a cross in a disc for an error, a bar in a triangle
for a warning (ui/uui_loglist.c) -- so the two are told apart without
colour vision, and an ordinary line draws neither.

## Motion: a window arrives, leaves and minimizes with a gesture

A new window scales in from 92% while fading in; a closing one scales
out while fading; a minimize shrinks the window into its taskbar button
and a restore grows it back out -- 150 ms, ease-out, the DWM/KWin
figures. The rules: an animation is a GHOST of the window
(`userland/apps/system/toywm/wm_anim.c`), never the live window moving; nothing waits
on it -- input goes to the real window rect from the first frame; a
test settles with `DebugConsole.settle()`, which waits for `anims` to
reach zero; and `desktop.animations` turns them off, at which point
every state change lands in one frame as before.

## Depth: shadows say what is on top

Every window casts a drop shadow onto whatever is beneath it, and the
focused window's is larger and darker than an inactive one's -- the
Mutter/DWM/macOS treatment, at Plasma's default strength. Menus and
flyouts cast a small one, following their rounded corners but never above
their top edge -- a menu hangs from its bar, and a shadow over the bar
reads as the bar changing. Maximized and fullscreen windows cast none;
there is nothing beside them to fall on. `desktop.shadows` turns them
off system-wide.

Three rules that follow from it: a window's damage is its rect PLUS the
shadow (`wm_damage_window_rect()`, `docs/conventions/INDEX.md`); anything
new that draws a floating panel into the compositor's scene draws
`wm_shadow_draw()` under it first and pads its damage the same way; and
a shadow is never hand-tinted -- it is black at a per-kind alpha,
falling off quadratically over a radius measured in line heights
(`userland/apps/system/toywm/wm_shadow.c`).

## Background colour belongs to a cell, not to a region

The text console (`kernel/drivers/vga.c`) has no notion of a coloured
region -- only per-cell foreground and background, set by
`vga_set_color()` and applied as each character is drawn. Two places
invent blank space rather than drawing a character, and both have to
decide a colour for it:

- **A scroll fills the incoming row with the console's DEFAULT
  background**, never the live `cur_bg`. Nobody has written to that row,
  so it is the console's, not the caller's. Filling it with a transient
  colour paints a full-width band no text asked for, and text drawn on
  that row afterwards only repaints its own cells -- which is what put
  ragged red stripes across the lines below the panic banner.
- **A newline while a non-default background is set pads to the end of
  the line**, so a coloured run is a deliberate full-width band rather
  than a highlight whose right edge is wherever the text stopped.

If you add a third way to produce blank space, decide which of those two
it is. And if you add a coloured region of any kind, remember the
console redraws from scrollback on PageUp -- anything painted straight
into the framebuffer without going through `sb_record()` disappears the
first time the user scrolls.

## Size everything from the font, never in fixed pixels

Window sizes come from each app's `default_size()`, called at open time
with whatever font is active. Chrome heights come from `gfx_char_h()`,
the desktop's column pitch from `gfx_char_w()`, the Start menu's row
height and origin from both. Nothing lays itself out in absolute pixels.

That is not style, it is what makes the default font size a one-line
change: it dropped from 18pt to 14pt in 2026-08-14 and the whole UI
reflowed correctly, with all 82 GUI regression checks passing unchanged.
A single hardcoded height would have been a visible break at that
moment and nowhere else.

Three corollaries:

- **The FACE can change too, not just the size**, and a running client
  is told through `WIN_EV_FONT` -- `uapp` re-maps the font, re-runs the
  layout and repaints for any app, whether or not it has heard of
  fonts. So "measured at open time" is not enough on its own: anything
  that caches a pixel measurement outside `natural_size`/`set_geometry`
  has to re-derive it on that event, exactly as it would on a resize.
- **A label in a fixed box must be clipped**, because the box is
  font-sized and the text may not fit at every font. Use
  `gfx_draw_string_clipped()` and mark the cut (the desktop appends
  ".."), so a truncated label reads as truncated rather than as a
  different, shorter name.
- **A test tool's pixel constants are the exception that doesn't
  reflow.** `tools/lib/gui_flow.py`'s calibrated numbers have needed
  re-measuring three times, once per font change, and a stale one fails
  silently by clicking the wrong row. Ask the kernel instead:
  `DebugConsole.menu_row(label)`, `gui menu --json`, `gui windows
  --json`.

## Shapes: use the wrappers, and pick anti-aliasing deliberately

Lines, curves and rotation come from `kernel/lib/geom.c` (see
`api/geom.h`). Don't call it directly if a wrapper fits:

- **In the kernel**, use `gfx_fill_circle()` -- the one shape ring 0
  draws (the held frame's card); add a binding beside it in `gfx.c` for
  another. It installs the plot callback that routes opaque pixels to
  `gfx_put_pixel()` and partial ones to `gfx_blend_pixel()` -- get that
  wrong by hand and anti-aliased edges come out as hard pixels against
  the wrong background.
- **In a ring-3 app**, use `uui_canvas` (`userland/libs/ui/uui_canvas.h`). It
  owns the drawing rect, converts local to surface coordinates, and
  CLIPS. A shape drawn without clipping does not fail visibly at first
  -- it fails the day the shape grows, by painting over the app's own
  controls.

**ugfx's FILLS ARE ANTI-ALIASED, ALWAYS** (`ugfx_fill_circle()`,
`_ellipse()`, `_polygon()`, `userland/libs/ui/ugfx_fill.c`) -- Cairo's and
Direct2D's default, chosen 2026-10-01 when a play button, a speaker
and a cover's note all read as jagged. An icon or a control drawn with
them is smooth with nothing to remember. The one place that must NOT
use them is a MESH: two anti-aliased faces sharing an edge each blend
it half way and the background shows through as a seam, which is why
`uui_canvas` still fills through `geom_fill_*` and its pixel-centre
rule.

**For LINES, and for `uui_canvas`, anti-aliasing is a choice per call.**
`GEOM_AA` costs roughly 2-3x the pixels of `GEOM_ALIASED`
and is what curves and diagonals should use in anything a person looks
at closely. `GEOM_ALIASED` is right for large, fast-changing or
throwaway drawing, and for anything axis-aligned, where AA does nothing
but cost. If a shape ROTATES, use AA: aliased edges crawl visibly as
the angle changes, which is the one artefact a still screenshot will
never show you. ("Shapes" toggles between them live, for exactly this
reason -- `run shapes`, press `A`.)

**Angles are in TURNS**, not radians -- `FX_ONE` is a full rotation.
See `docs/decisions.md`.

## An app cannot draw outside its own window

**This is enforced, not asked for.** The window manager narrows the clip
rect to a window's content area around every `on_draw()`
(`wm_render.c`'s `clip_to_window_content()`), so a kernel-space app that
paints out of bounds has those pixels dropped rather than landing on the
desktop or on the window behind it. It is a containment boundary, and it
exists because the Control Panel's System Info rows once carried on down
the desktop, perfectly legible, well outside the frame.

A ring-3 client cannot do it at all: it draws into its own buffer, which
IS its window, and it has no mapping of the framebuffer or of any other
window. `ugfx` clips every primitive to the surface besides, so even a
bounds mistake cannot reach the pages after its own buffer. Paging
enforces the rest.

**Deliberately drawing outside is possible, and is `gfx_clear_clip_rect()`.**
That is the explicit opt-out: it removes the active clip for the rest of
the current `on_draw()`, and the WM re-establishes the boundary for
every window on every frame, so the escape cannot outlive one paint.
Nothing in the tree needs it today. If you reach for it, say why in a
comment -- the WM's own chrome and overlay drawing happen outside any
app's `on_draw()` and do not need it either.

**The boundary is tested continuously.** UI Demo paints two magenta
squares outside its own content rect on every frame, and
`tools/tests/gui/uidemo_test.py` asserts that colour appears nowhere on screen.
That check exists because the boundary is one call in one function, it
has silently regressed once already (an empty clip rect used to CLEAR
the clip rather than reject every write, handing an app a full-screen
`on_draw()`), and a regression is otherwise invisible until some app
happens to overdraw. Validated by removing the clip and watching that
one check -- and only that one -- go red.

## The damage invariant, and how to check it

The WM only repaints the region declared as damage. That makes it
correct **only if everything that changes on screen is inside that
region** -- and nothing enforces it: damage is declared by hand from
eight sites across three files. A missed declaration is stale pixels:
no crash, no wrong return value, no failing assertion, and often
visible only in one specific interaction. Every rendering bug this
project has had is that shape.

So when you change anything that draws:

- **Whatever you change, damage it.** Moving, resizing, opening,
  closing, focusing, a menu opening, a clock ticking -- if it alters
  pixels, it declares them via `wm_damage_rect()`.
- **Remember the things that change without moving.** A window losing
  focus repaints its title bar. A taskbar button changes tint when the
  frontmost window changes. Those bit us; both were "nothing moved, so
  nothing was damaged".
- **Anything alpha-blended must have the scene under it redrawn.** The
  cursor blends, so compositing it over a region that wasn't repainted
  blends it over its own previous frame and the edges darken. It is a
  damage source for exactly this reason.
- **Remember the overlays.** A menu, a picker or a dialog draws outside
  every window's rect. They declare no damage and rely on the frame
  being a full repaint -- which is now *enforced* (`wm_render_frame()`
  discards the damage box while one is open) rather than assumed. It
  used to be assumed, and the assumption held only while nothing else
  declared damage in the same frame.
- **Then check it, don't reason about it:** `gui damage verify on`
  (see `userland/apps/system/toywm/wm_debug_compositor.c`) renders every frame twice, once
  damage-limited and once unrestricted, and reports any pixel that
  differs. Run it while exercising whatever you changed. It found four
  real bugs in its first minute, four more once a systematic sweep
  (`tools/tests/manual/damage_sweep.py`) drove it -- and then a whole different
  CLASS of bug: its long-standing "20 px" violation turned out to be
  `gfx_set_clip_rect()` treating an empty rectangle as NO clip, which
  handed an app's entire `on_draw()` an unclipped screen on frames
  whose damage grazed only the window's border. The contract since:
  a non-positive w/h is an EMPTY clip (nothing draws);
  `gfx_clear_clip_rect()` is the only way to remove one.

  `python3 tools/tests/manual/damage_sweep.py` is that sweep: it turns the checker on,
  walks the interactions that historically break the invariant, and
  exits non-zero on a violation. Run it after touching anything that
  draws, damages, focuses or changes window chrome. Add `--random 60`
  to cover interaction *orders* the fixed walk doesn't -- three of the
  four bugs it has found needed one specific window arrangement that no
  scripted sequence would have visited.

  **A clean run only means the interactions it ran found nothing.**
  When you change drawing code, add the interaction you changed to its
  sequence rather than trusting the existing walk to cover it -- and if
  you are ever unsure the checker is really running, `--positive-control`
  expects a violation, so you can prove it against a deliberately broken
  build instead of trusting a green result.

## A GUI test asks the app where things are

Every app built to be tested against reports its own geometry -- one
`<app>: layout <what> x y w h` line per widget, content-relative, on
stderr (which reaches `dmesg`; a client's stdout goes to its owning
Terminal's scrollback, where no test can read it). UI Demo, Shapes,
Terminal and Notepad all do it, and their tools parse those
lines.

**Do not re-derive geometry in Python.** Four tools have now learned
this the same way. `calculator_client_test.py` once inverted the app's sizing
formula, including a literal `char_h = (ch - 150) // 7`, and when the
app moved to `uui_layout` it computed 18 against a real 17 and clicked
several pixels off centre -- inside the buttons, so the suite stayed
GREEN while measuring something it no longer understood. The arrow check
in `notepad_client_test.py` computed a stepper's position, hit the track
instead, paged rather than stepped, and could not step back.

A derived copy drifts silently the moment the layout changes. Add the
log line to the app instead; it is a dozen lines and it cannot drift.

## An idle screen must SIT STILL, and only its owner may paint

While a compositor holds the screen, nothing else may write to the
framebuffer -- not another process, and not the kernel's own text
console. The rule sounds obvious and has been broken twice from the
kernel side, both times by code that was correct in isolation and simply
did not know a desktop was up.

The one that reached a user: the physical shell's idle loop calls
`vga_cursor_tick()` and `vga_present()` -- console upkeep -- and once
init started the desktop at boot the shell was sitting at a prompt behind
it, blinking a text cursor on top of a desktop icon. `scheduler_idle()`
already excludes those two calls for exactly this reason; the second
place that had to obey the same rule did not.

**The check is cheap: with nobody touching it, capture the screen several
times and require it to be identical.** `tools/tests/gui/idle_desktop_test.py` does
that and lives in `gui_regress.py`. Two things make it trustworthy rather
than merely green:

  * **Exclude what legitimately animates, and use it as the control.**
    The taskbar clock shows seconds, so it must CHANGE -- asserting that
    is what proves the capture pipeline can see motion at all. Without
    such a control a harness returning one cached frame reports a
    perfectly steady desktop and passes.
  * **Sample across several blink periods.** A 2 Hz blink hides easily
    between two captures a second apart.

**Why no existing tool caught it, which is the reusable part:** every GUI
tool here DRIVES the desktop and then asserts on what changed. None of
them asked the opposite question. When a suite is built entirely out of
"do X, check Y changed", the things that happen when nobody does anything
are structurally invisible to it.

## Four ways a GUI test passes without testing anything

All three of these shipped a real bug past a green suite. They are
listed together because they share a shape: the assertion was true, and
it was not the assertion anyone wanted.

**1. "It responds" is not "it is drawn."** The ring-3 Calculator shipped
with NO VISIBLE BUTTONS. The layout placed them, hit-testing worked, and
every check passed -- because every check asserted that clicking a
button CHANGED THE DISPLAY, which it did. Nothing asserted the buttons
were painted. If a control can be interacted with, assert separately
that it can be SEEN: sample its face, away from its label, against a
control point that is not the control.

**2. Moving identical content is pixel-identical.** A scrolling test
typed forty copies of the same line, scrolled, and compared the text
area -- which is unchanged whether scrolling works or not. It reported a
working feature as broken, and would just as happily have reported a
broken one as working. **Test content must be distinguishable**: number
the rows.

**3. A test must not assume the thing it is testing.** The same test
then tried to reach a known starting position by scrolling to the top --
using the scroll it was there to verify. Pick a fixed point you can
reach unconditionally (the bottom, after typing) or set the state
directly.

**And a fourth: the cursor in the compared box.** The Image Viewer's
"a drag pans the picture" compared the stage before and after a drag
that left the pointer over it. The sprite made the frames differ, and
the check passed for a pan that never moved. Park the pointer outside
the region for both shots.

The general form is the rule this file already states: **ask what a
broken version would still pass.** These are four specific ways to
answer it wrong.

## Verifying a GUI change

A screenshot proves it drew *something*. It does not prove it drew the
right thing:

- **Read pixel values, don't eyeball.** The invisible hover state
  described above looked plausible in a screenshot and was two units
  from the background. `Image.open(p).convert("RGB").getpixel(...)` on
  the control and on a neighbour that shouldn't have changed.
- **Test the cancel paths, not just the happy path.** Press-drag-off-
  release must do nothing; that's a separate test from press-release.
- **Check the neighbour.** A hovered control changing is half the
  assertion; the one next to it *not* changing is the other half.
- **Park the REAL cursor to test hover, and confirm it arrived.** `gui
  move` holds for one WM iteration only -- injected input overrides the
  mouse for that tick and then the real pointer takes over, so the hover
  is recomputed away before a screenshot can see it. Use
  `DebugConsole.warp_cursor()`, which drives the real PS/2 cursor and
  checks `gui state` for where it actually landed; `QMPSession.goto()`
  alone is open-loop and a large jump was measured landing about a third
  of the way.
- **Don't sample the pixel under the cursor.** The sprite draws
  down-and-right from its hotspot with a black outline, so probing the
  hover point measures the cursor, not the control. A hover check
  written that way "passed" by reading pure black.
- **A moving shape needs a different assertion than a static control.**
  A fixed sample point says nothing about a curve, because the curve
  moves off it. Two that do work: compare whole regions between frames
  (and always pair "it changed" with a case that must NOT change --
  `tools/tests/gui/gfxdemo_test.py` pairs "it rotates" with "it stops dead at
  speed 0", since either alone is satisfied by a bug), and COUNT
  DISTINCT COLOURS to tell anti-aliased drawing from aliased -- 468 vs
  5 in the canvas, because partial coverage is exactly what AA emits.
- `tools/tests/gui/dialog_test.py`, `tools/tests/gui/uidemo_test.py` and
  `tools/tests/gui/gfxdemo_test.py` do all of the above for the confirm dialog,
  UI Demo's widgets and the geometry; extend those rather than starting
  a fresh script. `tools/runners/gui_regress.py` runs the whole set in one go.


## The pointer

The cursor's shapes are DATA, not code: `/usr/share/cursors/<theme>/`,
one descriptor per shape (`arrow`, `text`, `wait`, `resize-h`,
`resize-v`, `resize-diag`, `resize-diag2`, `hand`, `move`,
`not-allowed`, `crosshair`, `grab`, `grabbing` -- the last six are
cursor-shape-v1's pointer, move, not-allowed, crosshair, grab and
grabbing, and a theme lacking one shows its arrow). The rules, in
the order they bite:

- **A shape is MASKS or an IMAGE, Xcursor's split.** Masks (`default`,
  `bold`) carry coverage, coloured by the compositor -- one set serves a
  light theme and a dark one, so don't add a colour key to a mask
  theme. An IMAGE theme (`graphite`, `accent`, `amber`, `aurora`)
  carries straight-alpha ARGB in QOI files whose colours are its OWN,
  rendered natively at 1x, 2x and 3x; it is chosen because it looks a
  certain way, so the compositor composites it and paints nothing. Both
  kinds come from `tools/gen/gen_cursors.py`; never hand-draw one.
- **Name a shape; never supply pixels.** This is the layer split every
  real system converged on (Windows' `SetCursor`, Wayland's
  `cursor-shape-v1`). An app that ships its own cursor art has to find,
  load and scale a theme itself, which is the thing that was tried and
  abandoned elsewhere. **The one exception is a cursor that IS the
  program's content**, not SaunaOS's UI: a Win16 program's own cursor
  resources, which w16 hands toywm through `uapp_cursor_image()`
  (`docs/decisions/gui-compositor.md`, "A client's own cursor image"). A SaunaOS app
  wanting a shape the theme lacks asks for a new theme shape instead.
- **The built-in shapes are the floor.** A theme file that is missing or
  malformed costs its own shape and nothing else. The pointer must never
  be the thing that disappears.
- **Testing it: a cursor being on screen proves nothing**, precisely
  because of that floor -- a theme that loads zero shapes still draws a
  perfect pointer. Assert the load count, or a pixel difference between
  two states. See `tools/tests/gui/cursor_theme_test.py`; the three gesture shapes
  are asserted on the RESOLVED shape (`gui state`), in
  `tools/tests/gui/cursor_shapes_test.py`.
- **The double-click time is ONE setting** (`system.double_click`,
  Input > Mouse, with a folder to try it on); every widget asks
  `base/udclick.h`, never a constant of its own.
- **Size is a setting, not a consequence of the font size.** People pick
  a large pointer for reasons that have nothing to do with text size.
  An image theme loads its rendering FOR that size; masks, and an image
  theme without one, scale by integer nearest-neighbour, because a
  pointer wants a hard edge.


## Animation speed is one multiplier, not a duration per effect

`desktop.animation_speed` (instant / fast / normal / slow / very-slow)
scales EVERY animation at once. It is KWin's Animation Speed slider:
one knob that keeps the desktop's motion consistent as effects are
added. macOS exposes the effect but not the speed; Windows exposes
neither. A duration per effect was rejected because the set of effects
is the thing that grows.

- **An app's own motion asks `uui_anim_ms(base)`** (`ui/uui_anim.h`),
  the toolkit's copy of the same scale: 0 means skip the effect, which
  is what "off" and "instant" both answer. Ask once per effect, not
  per frame -- it reads the registry. Minesweeper's reveals and win are
  the first callers.

- **`instant` is not a very short animation.** It skips the ghost
  entirely -- nothing is snapshotted, nothing allocated, and the real
  window is never hidden for a frame. `desktop.animations=off` takes
  the same path, and `anim_wanted()` is the one place that decides it.
- **The base is 250 ms** (`WM_ANIM_MS`), between Windows' minimize and
  macOS's genie, and KWin's default for its own effects. It was 150,
  which at ~13 ms a frame on a 1080p panel is about eleven frames --
  enough to read as steps rather than motion.
- **Travel eases IN and OUT; something appearing in place eases OUT.**
  A minimize crosses the screen, and ease-out starts it at full speed,
  which looks like the window was thrown at the taskbar rather than
  moving there. Open and close scale in place, where ease-out is right
  and is what every toolkit uses. `utween_start_curve()` picks;
  `utween_start()` is still ease-out, so nothing else changed.
- **A test asserts the ORDER, not the milliseconds.** The durations are
  real, but a poll adds overhead and the guest is a TCG machine, so
  `tools/tests/gui/animation_test.py` requires fast < normal < slow and that
  `instant` creates no ghost at all.


## The minimize effect is a choice, and only minimize/restore take it

`desktop.minimize_effect` -- scale / genie / squash / glide -- is the
question macOS asks in System Settings ("Minimize windows using: Genie
/ Scale") and the set KWin ships as pluggable effects. **Open and close
deliberately do not take it**: a window that genies out of nothing
reads as a glitch, and macOS applies its genie to the Dock alone.

- **Three of the four are the same blit.** `ugfx_blit_scaled_alpha()`
  already scales the axes independently, so scale, squash and glide
  differ only in their from/to rects. Only GENIE needs a primitive of
  its own.
- **`ugfx_blit_genie()` is one span per ROW**, not a mesh: each row's
  width and centre are eased between the top span and the bottom span
  with a smoothstep, and the whole source is always inside the tube --
  compressed, never cropped. One sample per destination pixel, the
  same class as the scaled blit and cheaper in practice because the
  tube is narrower than the window.
- **THE EFFECT IS FIXED WHEN THE ANIMATION STARTS**, not read per
  frame: changing the setting mid-flight would otherwise switch a
  ghost's shape and its destination halfway across the screen.
- **A GHOST'S DAMAGE IS WHAT IT PAINTS, WHICH IS NOT ALWAYS ITS RECT.**
  The genie fills the whole tube from the window's current top edge
  down to the button, so damaging the lerped rect alone leaves the neck
  on screen. `damage_ghost()` covers the tube. This is the third time
  this exact fault has been fixed here -- the drop shadow's band and a
  window that resized under its own ghost were the other two -- so a
  new effect that paints outside its rect must extend that function.
- **A restore is its minimize reversed**, the same pair of rects
  swapped. A restore that took a different route reads as two
  unrelated animations rather than one thing going and coming back.
