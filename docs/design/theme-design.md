# Themes

**Status: Built**

A THEME is one file that sets every colour the desktop draws with, the
look of the window frame, a handful of the settings that make up a
desktop's appearance and -- when it wants to -- the PIXELS of the
controls themselves ("Parts", below). Picked in System Settings > Appearance, made or
changed in the Theme Editor. Chosen 2026-10-12 as "B, a global theme"
from three scopes (the canvas is linked from `docs/decisions.md`'s
entry on it).

## What real systems do

- **KDE Plasma**: a Global Theme is a BUNDLE -- a colour scheme (an INI
  file of roles per colour set, plus `[WM]` for the title bar), a
  window decoration (Breeze in code, or Aurorae SVG artwork), a widget
  style (a compiled QStyle), icons, cursors, a splash. Each piece is
  also picked on its own.
- **Windows**: a `.theme` file is an INI bundle -- wallpaper, accent,
  light/dark, cursors, sounds -- that writes those settings when
  applied. The artwork half (`.msstyles` visual styles) loads only when
  Microsoft-signed.
- **GNOME (libadwaita), macOS**: light/dark, high contrast and an accent
  colour; no third-party themes.

SaunaOS copies KDE's and Windows' SHAPE: colour roles plus a few frame
styles drawn in code, plus settings applied as a bundle. Since 2026-12-25
a theme may also draw the controls, with uxtheme's model of PARTS and
STATES -- in a text file a person can read and write, where Windows has a
compiled, signed `.msstyles` and KDE an SVG.

## The file

`/usr/share/themes/<stem>.theme` ships (tracked at `data/usr/share/themes/`);
`/etc/themes/<stem>.theme` is the machine's, put there by an
administrator, and WINS over a shipped one of the same stem -- `/etc` over
`/usr`, as everywhere; and a theme a PERSON makes is their own
`~/.local/share/themes/<stem>.theme` (users D3b2a: `/etc` is root's),
which wins over both, XDG's data-dir order. The `desktop.theme` setting
names a stem; its `ChoiceDir=` lists all three folders, the person's as
`$XDG_DATA_HOME/themes`.

    # SaunaOS theme
    Name=Dark
    Description=Dark grey pages and a blue accent

    window_bg=2B2B30          # every struct utheme role, RRGGBB
    accent=3F73BF
    action_danger=EC7B70      # action[] and severity[] by name
    titlebar=1F3F70           # the frame's own roles

    [frame]
    caption_buttons=quiet     # quiet | disc | rect | round
    title_align=left          # left | center
    titlebar_pad=16           # px added to the font height, 4..20

    [apply]                   # settings applied with the theme
    desktop.taskbar.theme=dark
    system.cursor.theme=graphite

The settings a theme may carry are `utheme_bundle_names[]`
(`userland/libs/ui/utheme_file.c`): looks, and the ones a look is drawn for --
the taskbar's height, the Start button's, the menus' spacing and the Start
menu's layout.

- **A role the file leaves out is Light's.** A partial theme draws;
  a broken one degrades role by role, the cursor themes' rule.
- **A colour is `RRGGBB`, bare**: `#` starts a comment anywhere on an
  `/etc` line. A value that does not parse is REJECTED, never guessed
  (`12345`, `rgb(...)`): that role is Light's.
- **`[apply]`'s lines are applied only when a person
  applies the theme** (the gallery, the editor's Apply). Each goes
  through the registry, so an undeclared name or a refused value is
  skipped, not written. `config set desktop.theme dark` changes the
  palette and the frame and leaves those settings alone -- Windows'
  split between a `.theme` file and the registry values it writes.

## Parts: a theme that draws the controls

    [parts]
    button=fill face + bevel FFFFFF 000000 + inset 1 bevel DFDFDF 808080
    button.pressed=fill face + bevel 000000 FFFFFF + inset 1 bevel 808080 DFDFDF + nudge 1
    checkbox.checked=as checkbox + glyph tick 000000
    window=image frame.qoi 6 28 6 6

A line is a PART, its STATE after a dot, and LAYERS painted in order.
`userland/libs/ui/ustyle.h` is the reader and the painter; its part list is
the list of what can be themed.

- **Painted**: `fill C`, `line C` (a 1 px frame), `bevel C C` (top and
  left, bottom and right), `round N C`, `capsule C`, `gradient C C` (alone,
  or after `round N` or `capsule`), `dither C C` (a trough's checkerboard),
  `dots C` (a focus ring), `rule C C` (a separator's double line), `tab A B C D`
  (a tab's light edge, its inner light, shade and dark), `blocks C` (a
  progress bar's), `etch C C` (a group box's double frame), `pointer LIT LIGHT SHADE DARK [DITHER]` (a slider's
  thumb), `glyph NAME C [dx dy]`, and `image FILE L T R B`
  -- a QOI, PNG or other picture whose four borders are kept and whose
  middle is stretched. `inset N` before one draws it N px further in.
- **Said about the label**: `text C`, `emboss C` (Windows' greyed text),
  `nudge N` (a pressed label's move), and `bold` -- which only the taskbar and
  its Start button read, since a caller has to measure with it too.
- **`as PART[.STATE]`** takes another line's layers first.
- **A colour** is `RRGGBB`, a role's own key (`accent`), so one set of parts
  serves many palettes, or `face`: the colour the widget was going to use.
- **States**: `.hover`, `.pressed`, `.disabled`, `.checked` and
  `.checked.` with each of them; a window has `.inactive`. A state the file
  leaves out is drawn as the nearest one it gives -- but `.checked` never
  falls back to the drawing of the part that is OFF: a check box, switch,
  segment, toolbar button, window button or Start button with none draws its
  lit state itself.
- **`focus.checked`** is the keyboard's ring on a CHOSEN row, whose colour the
  page's own ring may not show on. A drawn row has no edge to brighten, so
  this is the only sign of where the keyboard is (`uui_row_ring()`).
- **`[glyphs]`**: a name and its rows between slashes, `x` inked. (`#`
  would start a comment.) `name@125=` is the drawing for that display scale
  (100, 125, 150, 175, 200). A scale with a drawing of its own, or a whole
  multiple of one, gets it dot for dot; any other gets the nearest,
  stretched with its edges smoothed.
- **`[metrics]`**: `frame`, `frame_fixed` (a dialog's), `checkbox`,
  `radio`, `scrollbar`, `arrow`, `caption_width`, `caption_height`,
  `caption_gap`, `field_frame`, `focus_inset`, `titlebar_height`,
  `menu_frame`, `tab_raise`, `progress_frame`, `slider_width`,
  `slider_height`, `taskbar_frame` (its lines along the desktop),
  `taskbar_button_width`, `start_side` and `control_height` (every
  one-line control's: `utheme_control_h()`, 32 at a 16 px line without
  it), in pixels
  at 100 %. `name@125=` is the size at that scale: between two given it is
  in proportion, past the last it grows from it. A border whose lines are to
  stay a pixel says so with `@200=` the same number; a size with no line at
  100 % is refused. `titlebar_height` holds for `caption_buttons=parts` alone,
and a title bar is never shorter than its text. One its text made taller has
the buttons of the largest scale whose `titlebar_height` fits it
(`ustyle_fit()`), so they fill it as they do at that scale.
- **`[frame] caption_buttons=parts`** draws the title bar's buttons from
  `caption.*`; `title_weight=bold` its text.
- **Pictures** are read from the folder beside the theme with its stem's
  name, by FILE NAME only; `[style] pictures=STEM` names another theme's
  folder, which is what a saved copy carries. Importing a theme copies them
  into the person's own.

**A part the file leaves out is drawn as it always was.** A theme with no
`[parts]`, `[metrics]`, `[glyphs]` or `[font]` has no style at all
(`utheme.style` is NULL) and every widget runs the code it ran before;
Light and Dark are such themes. A line that does not parse costs that part
and nothing else, and so does a picture that is missing, too large (256 px a
side, 256 KB) or used up by its own borders.

**It is compiled once.** A line becomes a short array of steps when the
theme is read, and a paint walks it: no text is parsed and nothing is
allocated while drawing. On the ASUS a labelled button is 10 us in Light and 11 in Classic
95, most of it the text (`/tests/widget_bench`, 2026-12-25; 11 before parts).
Pictures are decoded the first time the style is DRAWN with -- the gallery
reads every theme there is.

### Roles that follow another

`selection_text` (a chosen row's ink) follows `text`, `accent_soft` (the quiet
accent wash: a badge, the caret's line, a flyout's chosen row) follows
`selection_bg`, and `card_bg` (a card on a page) follows `field_bg`, until a
theme gives them; `FOLLOWS[]` in `utheme_file.c` is the list. So a theme with
a dark selection says so in two lines and its washes stay pale. A saved file
leaves out a role that still follows. **Change a role with
`utheme_role_set()`**, which moves its followers; which roles follow is
remembered (`own_roles`), never read off two colours being equal.

### A list's frame is a well

`list` is drawn AROUND a list, and only a theme gives it. The widget's
`set_geometry` shrinks its rect by `field_frame` and keeps the width in `well`;
`bounds` answers with the outer rect. The rows, the scroll bar and the hit
tests know nothing of it. Inside a well the ground is the field's, whatever
column colour the app gave. The thumbnails, the log list and the grid have
none.

### The theme's font

`[font] face=<stem>` and `size=<8..32>` name the interface face. **It is
never written into `system.font.*`**: that is the machine's setting, and an
administrator's. fontd, one per session, reads the chosen theme's line
(`base/uthemepath.h`), so leaving the theme needs nothing put back.
`desktop.theme_font` (Appearance > Fonts, on by default) is the way to keep
one's own font with any theme. The monospace face stays the person's.

**A pixel font is a `.ttf` that says so**: a `gasp` table with one range and
no flags, and the size it was drawn for in `lowestRecPPEM`. Such a face is
drawn unhinted, unsmoothed and only at whole multiples of its size
(`media/ttf.h`'s `strike`); `/usr/share/fonts/strikes/<face>-<px>.ttf` are its
other sizes, of which fontd takes the nearest, so 125 % is a real drawing and
not a stretched one. Where only a multiple is near, the text is Liberation
Sans instead (`base/ufontface.h`). `tools/gen/gen_pixfont.py` makes them.

### Classic 95

`classic-95.theme` is the engine's proof: windows, buttons, check boxes,
radio buttons, fields, drop-downs, spin boxes, scroll bars and focus rings
dot for dot, in Wine's MS Sans Serif (`data/fonts/LICENSE-Wine.txt`; no
Microsoft artwork or font is in the tree). The frame, the title bar's
buttons, a button's edges, the boxes and the scroll arrows were compared with
Windows 95 OSR2 in true colour, 0 pixels apart; in 256 colours it shows its
DFDFDF line as C0C0C0. At 125 % and 150 % the title bar, its buttons and the
up and down arrows are the ones it draws at 120 and 144 dpi; its check boxes
stay 13 px there and ours grow. Since stage 2 its lists, headers, menus, tabs,
tooltips, progress bars, sliders, group boxes and status panes are drawn too,
the slider, group box, header, pane, list frame and latched button read off
the same system dot by dot. Since stage 3 the taskbar is too -- 28 px, raised
buttons, the front window's held in over a dither, the tray in a sunken box --
and Start is a column of cascading menus with a band down its side. **Two things differ on purpose**: a toolbar's
buttons are flat until the pointer is on them (Windows 95's were always
raised, and stand in rows as loud as the page), and a SWITCH, which it did not
have, is a check box with On or Off beside it. **The text is larger than Windows' 13 px**: 16
at 100 %, to stand beside Light's (`docs/decisions/gui-drawing.md`). The roadmap's "Theme engine" has what is
left.

### The taskbar and Start

Two programs draw one strip (`docs/design/deskshell-design.md`), so its colours
and where a button sits across it are one module's, `ui/ustrip.h`.

- **`taskbar` takes the strip's colours over**: a theme that draws it has no
  dark and light version, and `desktop.taskbar.theme` waits for one that does
  not. Docked, its face is drawn past the screen's three edges, so only the
  line along the desktop shows; floating, all of it does.
- **`taskbar.button`** is a window's, `.checked` the one in front;
  **`taskbar.pin`** a pinned app with no window, flat where it has no plain
  state; **`start.button`** is `.checked` while the menu is up; **`tray`** is
  the box round the tray and the clock.
- **`start.side`** is the band beside the cascading Start menu, `start_side`
  wide; its name is written in `text`, the "OS" in `emboss`.
- **The cascading menu is a setting, not a part**: `desktop.start.layout`
  (`panel` or `menu`) works under every theme, and Classic 95's `[apply]` picks
  it. A layout tied to a theme's file could not be had without its colours.

### What a theme changed is given back

`utheme_apply()` notes, in the person's `theme-before.conf`, what each
`[apply]` setting held before a theme wrote it. The next theme that does not
name the setting puts the old value back -- unless the person has changed it
since, which is theirs. Put back in REVERSE order, before anything is
written: `desktop.background_colour` refuses a value once the wallpaper's
type is a picture again.

## The title bar, apart from the theme

`desktop.titlebar` (Settings > Appearance > Windows, a card per look) puts
another title bar on whatever theme is in force: Blue, Light and wide, Soft
grey, Dark or Classic -- colours, buttons, alignment and height together
(`utheme_titlebar()`). `theme`, the default, is the theme's own `[frame]`
and `titlebar*` roles. **Picking a theme sets it back to `theme`**, or the
new theme's frame would never be seen; a theme FILE is never rewritten by
it, and the gallery's and the Theme Editor's previews show the file's.

The buttons have four styles -- `quiet`, `disc`, `rect` and `round`
(Breeze's arrows) -- and ONE drawing, `ui/uui_caption.h`: the compositor's
windows, the cards and the theme previews all call it.

## Live switching

Every ring-3 process already re-reads its appearance settings on
`WIN_EV_SETTING` (`utheme_settings_reload()`); the palette joins them,
so a switch needs no restart and no new event. Widgets resolve colours
at DRAW time (`UUI_COLOR_UNSET`), which is what makes that enough.

## Previews draw with a palette that is not live

`utheme_push()`/`utheme_pop()` swap the palette for the length of one
draw: `uui_themepreview` draws a mini desktop with real widgets under
the theme being previewed, for the Settings gallery and the editor.
Single-threaded drawing makes that safe; a push that is never popped
is the trap, so the preview pushes and pops in one function.

## Picking one, and making one

- **System Settings > Appearance > Theme** is a gallery: a card per
  theme, each a `uui_themepreview` drawn in that theme's colours.
  Apply goes through `utheme_apply()`, so the theme's `[apply]` settings
  come with it. Under the cards: Customize... (the Theme Editor on the
  theme picked), Save as new theme..., Import a theme file... (parsed,
  then written fresh into the person's `~/.local/share/themes`) and
  Delete (the person's own themes only;
  the theme in use falls back to Light).
- **The Theme Editor** (`/bin/wm/apps/themeedit [stem]`): every role in
  its group with a swatch, a large preview of the theme being edited, and
  an inspector -- the colour picker (`uui_colourpick`) with each role's
  WCAG contrast against what it is read on. Two more pages: **Frame**,
  the window frame's style, the desktop's settings and the sizes
  (`[metrics]`); and **Parts**, every part in its group, a card per state
  that says whether the theme draws it, one state drawn very large, and
  its layers in a list to add, remove, reorder and edit. Under them is the
  line as the file has it, which can be typed too: the two are one text.
  Glyphs and pictures are picked from those the theme already has. Save on
  a shipped theme is Save as; Apply saves first.
- **The editor draws a style that is not a file yet**: `ustyle_work()`
  (`ui/ustyle.h`) reads a WORKING COPY from the text being edited, pushed
  like any preview's theme, and `ui/ustyle_edit.h` takes a part's line
  apart into layers and writes it again: every line the reader takes comes
  back unchanged when nothing was edited.
- **Applying the theme already in use announces it all the same**
  (`usetting_touch()`): the setting's value has not changed, so nothing
  would be broadcast, and an edited theme would be "applied" with every
  program still drawing the old one.
