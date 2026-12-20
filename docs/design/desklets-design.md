# Desklets: widgets on the desktop

**Status: Built**

A clock, a note and a system monitor on the wallpaper, each placed,
resized and configured by the person, each a plugin that Software can
add and remove. The person-facing word is **Widgets** (KDE's, Windows');
the code says **desklet** (Cinnamon's word for the same thing), because
"widget" already means a toolkit control everywhere in this tree
(`uui_*`, `WIN_REQ_WIDGET`, `gui widgets`).

The picks this follows are the maintainer's (2026-12-19, from PNG
mockups): one host process; `.so` plugins with a `.desklet` file, each
a Software component; a settings dialog per desklet built from its
declared rows (S1); three looks -- Glass cards, On the wallpaper, Light
cards -- as a global default each desklet may override; added from the
desktop's right-click menu; the clock, the note and the monitor, with
placement saved, in the first build.

## What real systems do

- **KDE Plasma**: a plasmoid is a QML package (`metadata.json` beside
  its code, in `/usr/share/plasma/plasmoids/<id>/`), or a C++ KPlugin
  `.so`, loaded INTO `plasmashell` -- one process for the panel, the
  desktop and every widget. Placement and each applet's options are one
  file, `plasma-org.kde.plasma.desktop-appletsrc`. Configure... opens a
  dialog the shell builds from the applet's `main.xml` schema; Plasma 6
  gives each applet a Background choice (standard, translucent, none).
  On Wayland the desktop is a layer-shell surface on the background
  layer.
- **Windows 7 gadgets**: HTML gadgets hosted together in `sidebar.exe`,
  free on the desktop. **Windows 11** moved them to a separate Widgets
  board (Win+W) of Adaptive Cards served by provider apps -- not on the
  desktop at all.
- **wlroots desktops**: conky and eww are each their own client, a
  `zwlr_layer_shell_v1` surface on the bottom layer; the compositor
  knows nothing of widgets.
- **KDE's blur protocol** (`org_kde_kwin_blur`, now
  `ext-background-effect`): the client draws translucent ARGB and names
  the region the compositor blurs beneath it.

**SaunaOS follows plasmashell's process shape and layer-shell's surface
shape**: one host, `/bin/wm/system/desklets`, loads every plugin, and each
desklet is a surface of that host in a layer of its own beneath every
window. It differs from KDE in two places. A plugin is C against the
toolkit, not a script, because a `.so` is what this system already
loads (`/lib/snd/`, `docs/design/dynlink-design.md` stage 4). And the
look is a global default with a per-desklet override, which neither KDE
nor Windows has.

## Desklets ARE windows (unlike the background client)

`wm_background.h` keeps the live wallpaper OUT of `windows[]`, because
it takes no input and every walker of the list would have to skip it.
A desklet takes input -- the note is typed into, every desklet is
dragged and right-clicked, its menu is a popup anchored in it -- and
focus, hit testing, popups, the cursor shape, tooltips and damage all
come with a row in `windows[]`. So a desklet is a window with
`desklet = 1`, the shape KWin gives a layer-shell surface (a window
with a layer), and the cost is paid once: every place that lists
windows for the PERSON skips it. That list, audited in stage 1:

- the taskbar strip, Alt+Tab, the window menu, keyboard move and size
- Show desktop and minimize-all, Peek, Snap and the snap layouts
- Close all and the Leave page's "still running" list
- attention, focus stealing prevention, the placement cascade, saved
  geometry, the open and close animations
- "a window covers the screen" (a desklet never pauses the wallpaper)
- the focus after a window closes: it falls to the DESKTOP, never to a
  desklet -- a desklet has the keyboard only after a press in it.

Stacking: `wm_stacking()`'s layers become desklets, normal, Always on
Top, fullscreen, popups. A desklet is above the desktop's icons and
below every window, and raising one only reorders desklets.

## The protocol

- **`WIN_REQ_DESKLET`**: `window`, one of the caller's toplevels; `card`:
  where its card is in the window; a, b: where that card goes on the
  screen; c: `WIN_DESKLET_*`. Makes the window a
  desklet (before its first frame, or the taskbar button flashes) and,
  sent again, moves it or changes the blur. **Granted only to the
  process this compositor spawned from `/bin/wm/system/desklets`**
  (`wm_pid_exec_is()`, as `/bin/remoted` is checked); from anyone else
  it is ignored and logged. No reply; the compositor keeps the
  CARD on the screen.
- **A desklet's pixels are ARGB, straight alpha, 255 opaque.** A pixel
  with alpha 0 shows the scene as it is; any other pixel is laid over
  the scene -- over the scene BLURRED, when the desklet asked for blur.
  So a Glass card's rounded corners (alpha 0) show the wallpaper sharp,
  and its body the frosted glass.
- **`WIN_EV_DESKLET_ADD`**, compositor to the host (window 0): a, b:
  where the desktop was right-clicked; `mods`: the FNV-1a hash of the
  desklet type's id. The desktop's menu lists `/usr/share/desklets/`;
  the host finds the type with that hash, so a list read at different
  moments cannot pick the wrong one.

- **`WIN_REQ_DESKLET_IDLE`** and **`WIN_EV_DESKLET_QUIT`**: the host has no
  desklet left, after that many adds; and leave to exit.

The compositor runs a desklet's move (`WIN_REQ_MOVE_START`) and tells the
host where it landed (`WIN_EV_DIALOG_PLACED`), which saves it; the host
runs its resize.

## The host and its plugins

```
/bin/wm/system/desklets              the host: run by toywm while there is a desklet (wm_desklets.c)
/lib/desklets/<id>.so         one plugin per type, dlopen'd on first use
/usr/share/desklets/<id>.desklet   its name, icon, size and settings rows
~/.config/desklets.conf       what is on the desktop, where, and each one's options
```

A `.desklet` file is the plugin's manifest -- read without loading the
code, by the host's Add menu, by the desktop and by Software:

```
[Desklet]
Name=Clock
Comment=The time and date
Icon=clock
Library=/lib/desklets/clock.so
Size=320x128
MinSize=200x96

[Setting seconds]
Label=Show seconds
Type=switch
Default=on
```

`Requires=face=digital` in a setting's section greys its row unless that
other setting has that value (the clock's 24-hour time under a dial).

**The plugin ABI** (`ui/udesklet.h`): the plugin exports one table,
`desklet_plugin`, with an ABI version; `create(ctx)`, `destroy`,
`draw(ctx, surface, w, h, look)`, `tick` (the host's timer, at the rate
the plugin asked), the pointer and keys, and `setting_changed`. The host
gives it its size, its settings by name, a file of its own under
`~/.local/share/desklets/<instance>/` (the note's text), and a redraw
request. The plugin draws with ugfx and uui as any app does -- it is
linked against the toolkit's `.so`s, already loaded in the host -- and
knows nothing of windows, placement, looks' grounds or settings windows.

**The looks are the host's.** It paints the ground -- the glass tint,
the light card, or nothing -- and hands the plugin the look, so its ink
reads on it (white on glass and wallpaper, the theme's text on light;
On the wallpaper adds a shadow). The ARGB comes from the TWO-GROUND
TRICK: the desklet is drawn twice, onto black and onto white, and
`alpha = 255 - (white - black)` per pixel. Every ugfx call that blends
works unchanged, with no alpha-aware drawing anywhere in the toolkit.

**The hover strip** (move, resize, settings, remove) and the right-click
menu (Settings..., Remove, and the Add submenu again) are the host's,
the same for every plugin. Settings... opens a dialog in the shared
Options look (`ui/uui_prefs.h`), built from the `[Setting ...]` rows,
with the Look row first (Default, Glass, Wallpaper, Light).

**The global look** is `desktop.desklets.look` (glass | wallpaper |
light), a declared setting with a row on Settings > Desktop.

**Software**: each type is a component
(`data/components/desklet-<id>.component`) owning its `.so` and its
`.desklet`; Remove deletes both. A placed desklet whose type has gone (or
whose plugin fails) is not shown but KEPT in the saved file, its number
never reused, so it comes back when its type does.

## Stages

1. **The layer**: `WIN_REQ_DESKLET`, the stacking layer, the audit
   above, ARGB and blur compositing, the host spawned and restarted
   (three failures, then wait for a settings change -- the background
   client's rule).
2. **The host and the clock**: `udesklet.h`, the `.desklet` reader,
   `desklets.conf`, the looks, the hover strip with move, resize and
   remove.
3. **Settings**: the dialog from the declared rows, the global look on
   Settings > Desktop.
4. **Adding**: the desktop's Add widget submenu and `WIN_EV_DESKLET_ADD`.
5. **The note and the monitor**, the components, the tests.

## What was built (2026-12-19)

All five stages, in one change. Where it departed from the plan above:
the global look's row is a Widgets group on Settings > Desktop
(`desktop.desklets.look`); the settings dialog is `uui_prefs` with no
sidebar, which a one-page Options window now never has; and two toolkit
fixes came with it -- an app with no main window (`UAPP_NO_TOPLEVEL`) now
hears `WIN_EV_SETTING` and `WIN_EV_FONT`, which reach it only through its
other windows, and `uapp_desc.on_event` hands a program an event the
toolkit does not answer. The decisions entry is "Desklets are windows in
a layer of their own" in `docs/decisions/gui-compositor.md`.

**Added in testing on the ASUS (2026-12-19):**

- **Edit mode**, KDE Plasma 6's: desklets show their strips and move only
  while it is on -- the compositor's state (`WIN_EV_DESKLET_EDIT`, the
  desktop's Edit widgets row, Esc, Add widget turning it on), ended by the
  strip's Done (`WIN_REQ_DESKLET_EDIT`). Off at start, so nothing on the
  desktop moves by accident.
- **Undo for a removal**: a notice ("Note removed", Undo) instead of the
  folder deleted at once -- a typed "r" picks Remove from the open menu by
  its first letter; Remove is also last in the menu, set apart. The host
  keeps the desklet's number, options and folder until the notice goes, and
  deletes at start a folder no saved desklet owns.
- **A desklet draws in `on_draw_over`**, after anything the toolkit draws
  into its window: a toolkit pixel carries alpha 0 in an ARGB buffer, and
  one left behind by a closed menu showed as a hole in the card on every
  other frame.
- **The wheel over a desklet is its own**, focused or not
  (`wm_desklets_wheel()`); every other window still hears it only when
  focused.
- The Note is a `uui_textview` (scrollbar, wheel, the I-beam through the
  plugin's `cursor_at`), its bar drawn slim over the toolkit's.

**The clock's analog faces (2026-12-20):** a Face setting on the one Clock,
where KDE has a second plasmoid -- switching keeps the card's place, size and
options. `ui/uclockface.h` paints Minimal, Numerals and Station at any size,
on `ugfx_fill_polygon_fx()` and `ugfx_fill_annulus_fx()`, whose points lie
between pixels so that a hand keeps its width as it turns. The date goes where
the card has room (beside, under, or nowhere on a square). The second hand
ticks: a sweep would redraw twice over, many times a second, for as long as
the desktop is in sight.

**Idle when nobody can see a change (2026-12-20):** the host's, the
toolkit's and the compositor's work, so a plugin gets it without code.

- **Wholly covered, a desklet is not drawn.** The compositor asks after
  each frame whether any of it was left on screen (`wm_desklet_covered()`,
  the walk that culls a covered window) and says so with
  `WIN_EV_SUSPENDED`; the host keeps the redraw owed until some of it
  shows. A NEW SIZE is drawn all the same: the compositor takes a window's
  size from its frame, so an owed one could never come into view. Ordinary
  windows are not told -- every `on_suspend` user would have to be looked
  at. `tick()` goes on, so System's graph has no gap.
- **The host's timer is set for the next tick** (`arm_tick()`), where it
  looked four times a second; the toolkit still wakes every app twice a
  second to see that the compositor lives (`UAPP_WAIT_MS`). A tick falls on the wall clock's whole
  multiple of its interval, so the clock without seconds asks for 60000
  and is drawn once a minute, on the minute. It still looks every five
  seconds whether the clock was set, and a settings change (the time zone)
  ticks the slow ones at once.
- **What a tick draws is painted before the next park**: `uapp_pump()` waits
  first and paints after, so for a program keeping its own tick (no
  toplevel) `uapp_run()` pumps once without waiting. Before, a second came
  out only at the next tick unless something else woke the host, and the
  clock was seen to hold one and then jump two.
- **A frame equal to the one on screen is not presented**
  (`surf_unchanged()`, desklets only).

Measured on the ASUS at 125 %, a Clock with seconds, a Note and a System,
60 s each: wholly covered the host went from 1.70 s of processor time to
0.00 and toywm from 0.13 to 0.05; in sight nothing changed (1.68 and
1.73 s), the clock's seconds and System's graph being real changes.
Redrawing only the part that changed, below, is what lowered that.

**Only the part that changed is worked out again (2026-12-20)**, in
`dk_draw.c`, for every plugin and with none of them declaring a rect: a
forgotten one would leave the ghost of a clock's hand.

- The plugin draws all of its content each frame, onto both grounds; the
  ground and its shadow are painted once and kept.
- The content is compared with the last frame's on BOTH grounds -- black
  ink changes nothing on the black one -- and the alpha is redone in the
  rect that differs. On the wallpaper look that rect is wider by the ink
  shadow's reach.
- The host keeps the finished frame and copies it whole into the back
  buffer, so a present that was dropped leaves nothing stale: the toolkit
  still measures the damage against what is on screen.
- A frame with the edit strip, or over another ground (a look, a size, a
  scale, the theme's outline), is drawn whole.

Measured on the ASUS, a digital Clock with seconds, an empty Note and a
System in sight, 60 s each: the host 0.91 s of processor time before and
0.09 after, toywm 0.37 and 0.28. `desklet_draw_hostcheck.py` holds a
partial frame to a whole one, byte for byte.

A desklet reaching under the taskbar counts as in sight, as it does when a
frame is culled.

**The host runs only while there is a desklet (2026-12-20)**, or held
1.3 MB (QEMU) and two wakeups a second with nothing to show. toywm starts
it when `desklets.conf` holds a `[desklet N]` (`udesklet_any_saved()`, on
the worker) or at the first Add widget, and lets it go after the last
removal's Undo notice:

- **An add is owed until it can be sent** (`g_owed`): the host may not have
  connected yet, or may be on its way out.
- **The host asks to go, and toywm decides.** `WIN_REQ_DESKLET_IDLE`
  carries how many adds the host has handled; toywm answers
  `WIN_EV_DESKLET_QUIT` only when that is every add it sent. A host that
  simply exited would lose an add that crossed its last look at the inbox.
- **So an exit is either granted or a crash.** After a crash the file is
  read again: a host that died with nothing saved is not restarted.
- **A host with only desklets whose type is missing** goes too, and leaves
  the file alone.
- **A notice that times out answers its sender** when it has no history
  row (`crash_notice.c`'s `unanswered()`); before, a transient one never
  did, and the host would have waited for its Undo for ever.
- Removing the last desklet ends edit mode, and Edit widgets is greyed
  while there is none.

Task Manager lists it under Background processes as "Desktop widgets": its
desktop entry says `Background=1` (`data/wm/applications/README.md`). A live
wallpaper and a screensaver are background by their directories.

**Every screen edge, and snapping (2026-12-20):**

- **Positions are the CARD's, on both sides of the protocol.** The window is
  bigger -- the shadow's margin, edit mode's strip -- and toywm used to keep
  all of it on the screen, so a card stopped some 48 px short. It is told
  where the card is in the window (xdg-shell's `set_window_geometry`) and
  keeps that on the screen; the rest hangs off.
- **The strip hides for a drag by not being drawn.** The window keeps its
  shape, so nothing changes size or place under a held pointer. Let go, the
  host lays it out again: right of the card, left where the right has no
  room, raised where the taskbar is in the way. The card's place IN the
  window changes then, so the new place waits for the frame it belongs to
  (`WIN_DESKLET_WITH_FRAME`, `wl_surface.commit`'s rule), or the card would
  be seen beside itself for one.
- **A move always ends with `WIN_EV_DIALOG_PLACED`**, also when the request
  came after the button was up: the host waits for it to show the strip. So
  it is a STATE, owed and sent again when the inbox was full
  (`WM_PEND_PLACED`). In edit mode it also comes when the taskbar moves or the
  screen changes size, the card moved or not: the strip's side may have gone.
- **A desklet is one from its first frame** (`uapp_window_desc.desklet`).
  Opening a window shows its first frame, so a request sent after the open
  came too late: the desklet was seen opening as an ordinary window in the
  middle of the screen, animation and all, then jumping to its place. In edit
  mode it opens with its strip. `gui desklets` says `late` of one that was not.
- **Out of sight is asked of the part ON the screen**
  (`wm_desklet_covered()`): no window can cover a shadow that hangs off it, and
  a card flush with an edge would have gone on drawing under a maximized one.
- **The Move button is beside the card**, so a pointer at the screen's edge
  would leave the card short of it: over the last stretch the card catches
  up (`usnap_reach()`).
- **One rule snaps both** (`base/usnap.h`, pure arithmetic): toywm runs the
  move with it and the host the resize. Within 8 px: the other cards' edges
  and centres, like to like; 16 px inside the work area; a gap as wide as one
  already between two others, or the same on both sides. A resize has no
  centres, and another card's width or height too. Nearest first. Alt held, or
  a press that has moved under 4 px, is free.
- **toywm draws the guide lines**, for its own move and, asked with
  `WIN_DESKLET_GUIDES`, for the host's resize: thin accent lines along what the
  cards share, from the first to the last in line (the maintainer's pick of three
  mockups, over lines across the whole desktop and marks in the gaps). A gap
  and a margin share no edge, so they have none; a matched width or height
  has a line along both cards.

## What it does not do

- No widget board, and no third-party repository: a plugin is a
  component of the one build, as everything Software offers is.
- A plugin is trusted: it runs in the host's address space, as a
  plasmoid runs in plasmashell's. A crash takes the host and every
  desklet with it, and the compositor restarts the host.
