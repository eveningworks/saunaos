# Decisions: GUI: the desktop and its applications

The taskbar, Start menu, tray and desktop, System Settings, and the apps that ship.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## The desktop's app list is a directory of files, not a table in the kernel

`apps/gui_apps.c` held a C array of every app on the desktop, so adding
one meant editing the kernel and rebuilding it -- for a ring-3 program
that the kernel otherwise knows nothing about beyond a path to spawn.
With M41 moving the apps out of ring 0 one at a time, that table was
also the thing that would need editing on every single stage.

The list is `/usr/wm/applications/*.desktop` now, one entry per app, scanned
at desktop startup: freedesktop's idea, and near enough its file format
that the entries are readable to anyone who has seen a Linux one
(`Name=`, `Exec=`, `Icon=`, `Categories=`). The parser is
`etc_config`'s, already in the tree for `/etc/saunaos.conf` -- key=value
lines with `#` comments is exactly the format, so no second parser
exists. **Adding an app to the desktop is dropping a file in
`data/wm/applications/`.**

`Exec=builtin:taskmgr` is the deliberate bridge: it names a
kernel-space app's callbacks rather than a binary, so the two apps that
cannot move to ring 3 yet (Task Manager and Control Panel need syscalls
that do not exist until M41 stage 4) live in the same list as everything
else. That form disappears when the last one moves, and nothing else
needs to change when it does.

Windowed binaries went to `/bin/wm/{system,apps,demos}/` at the same
time, the class taken from the SOURCE directory (`userland/apps/<class>/`)
the way `userland/apps` already meant `/bin`. The category a user sees is
therefore a property of where the code lives, not a string repeated in
two places that can disagree.

## A Start-menu entry can be a launcher for a ring-3 program

`struct gui_app` (apps/gui_apps.h) grew one field, `exec_path`. When
it is non-NULL the entry is not an app at all -- it names a binary in
`/bin`, and `open_app()` spawns it instead of creating a window.

The registry was the only way into the Start menu and the desktop, and
it could only describe apps implemented as kernel callbacks. That was
fine until Calculator, Notepad and Terminal moved to ring 3, at which
point the desktop could not launch any of them: they were reachable
only by typing `run calculator` in a Terminal, while the Start menu
went on opening the kernel-space versions. Nothing was broken and the
Task Manager was correctly reporting `[r0]` -- it just looked exactly
like a bug, which is its own kind of defect.

Two things about the design worth keeping:

**A launcher always spawns; it never focuses an existing window.**
Single-instance behaviour (`multi_instance == 0`) works by finding a
window whose `app` pointer matches, and a ring-3 client window has no
`gui_app` at all (wm_client.c sets it to 0) -- so the WM *cannot*
enforce it here without matching on titles, which is guesswork. More
importantly it shouldn't: whether a second copy of a program may run
is the program's own decision on any real system, and a launcher
launches.

**It deliberately does not use `window_start_process()`.** That slot
exists to deliver a process's exit to a specific window's
`on_process_exit` callback, and it is WM-global -- one tracked process
at a time. A launched client has no such callback, and the window
server already tears its window down when it dies, so routing launches
through it would cap the desktop at one ring-3 app for no benefit.

## The desktop icon grid wraps, and clips its labels

Two related decisions, both forced by the registry growing from seven
entries to eleven.

**The default layout wraps into a new column at the bottom edge**
rather than being one unbounded column (`icon_row[i] = i`). An icon
past the bottom of the screen is not just invisible, it is
unclickable -- an app can be in the registry and unreachable from the
desktop, with nothing on screen to indicate why.

**Labels are clipped to the column pitch, with a ".." marker.** The
pitch is fixed (not sized to the longest label present -- one long
name would otherwise widen every column on the desktop, a tradeoff
already rejected once), and it is sized for a 13-character label:
"Control Panel" and "Task Manager", the longest that should never be
cut. Longer ones are truncated rather than allowed to overflow.

Overflow used to be an accepted cosmetic quirk, and honestly was one:
with a single column, a long label ran off to the right over empty
background and stayed perfectly readable. The moment a second column
existed it landed on that column's labels instead and made both
unreadable. Note that clipping ALONE would not have fixed it -- at the
old 76px square-cell pitch only about seven characters fit, so
"Calculator" and "Calculator (ring 3)" both became "Calcu..". The
pitch had to widen too. `gfx_draw_string_clipped()` is what does the
cutting, per `docs/gui-guidelines.md`'s first rule.

**Since 2026-12-10 the CELL stretches; the label does not.** A fixed
pitch put everything whole columns left over past the last one -- 110
px on the right of a 1920 px desktop against 16 on the left. The grid
now shares that out across the columns and rows, as KDE Plasma's folder
view does; the column COUNT is still the natural pitch's, so a saved
col,row is the same cell, and a label still clips at the 13-character
width, centred in the wider cell.

## The Control Panel's applets are a registry table, not gui_apps

**HISTORICAL (2026-08-17): `apps/control_panel.c` is deleted.** Control
Panel is a ring-3 program now (`userland/apps/system/cpanel.c`) and has
no applet table at all -- its rows come from the settings registry, so
the "adding an applet is adding a row" property below was superseded by
"adding a SETTING adds a row, from anywhere in the kernel". Kept because
the reasoning about plug-in conventions is still the reasoning that
shaped what replaced it.

`apps/control_panel.c` held a static `struct applet` table -- name,
`draw(x,y,w,h)`, `click(...)` -- deliberately mirroring
`gui_apps.h`'s `gui_app_registry[]` rather than inventing a second
plug-in convention. Adding an applet is adding a row, the same property
the app registry has, and a reader who knows one knows the other.

An applet is explicitly *not* a `gui_app`: no window of its own, it
draws into a rectangle the Control Panel gives it, and it can't be
opened from the Start menu. That was the alternative considered
(applets as ordinary apps, Control Panel as a launcher) and it was
rejected for making "Control Panel" a menu rather than a panel, and for
putting one Start-menu entry per setting.

Two things shipped with it worth keeping:

**Two applets from the start, not one.** Date & Time is the real one;
System Info is read-only and trivial. A plug-in mechanism with exactly
one plug-in demonstrates nothing about being pluggable -- the second
entry is what makes the icon grid, the drill-in and the Back button
meaningful instead of an elaborate way to show a single page.

**The applet doesn't cache its setting.** The timezone applet read the
current city at draw time and wrote it straight back, persisting to
`/etc/saunaos.conf`. A local copy would be a second source of truth, and
a shell command could change the same setting behind the window's back.
(Both of those accessors are gone: the timezone is a registered setting
now, and the database left ring 0 entirely -- `docs/decisions.md`.)

Two bugs caught by QMP testing rather than review, both of the "draws
perfectly, does nothing" kind: `on_click`'s coordinates are
**content-relative** while everything drawn is absolute, so the first
version hit-tested in the wrong space and clicks silently did nothing;
and the icon labels were laid out in a hardcoded 104px cell that "Date
& Time" overflows, which `gfx_draw_string()` cheerfully drew straight
over the neighbouring label (see the entry below on that function not
clipping -- this is that lesson recurring, in a new file, four days
after it was written down).

See `apps/control_panel.c`'s top comment and the git history.

## Start menu click flash: a deferred close via coarse_ticks(), not a blocking sleep

A Start menu click used to run the row's action and close the menu in
the same frame -- no visible confirmation the click landed, just an
instant jump to whatever opened. Adding a brief "you clicked this" flash
needed the menu to stay open and visibly highlighted for a short time
*after* the action already ran, which a single-threaded `hlt`-loop WM
(see `userland/apps/system/toywm/wm.c`'s top comment) can't do with an actual blocking
sleep -- that would freeze mouse/keyboard handling for every window,
not just the menu, for the duration.

Solved the same way the existing once-a-second clock redraw already
does (`wm_run()`'s `last_second`/`coarse_ticks()` check): record a
`coarse_ticks()` deadline (`start_menu_flash_until`) instead of blocking,
and check it every loop tick (`wm_update_start_menu_flash()`, called
unconditionally from `wm_run()`'s loop). The row's action still runs
immediately on click -- only the menu's `start_menu_open = 0` is
deferred until the deadline passes. This is the first *deliberately
timed* (not just event-triggered) UI state this codebase has beyond
that clock tick; if a future feature wants something similar (a toast
notification, a temporary status message), this is the pattern to
reuse rather than reinventing a delay mechanism -- `coarse_ticks()`
deadline + a per-tick check, never a blocking sleep in the WM loop.
See the commit that added it for the full mechanism.

## Calculator is the first `multi_instance` GUI app

`gui_apps.h`'s `multi_instance` flag (see the git history) is opt-in
per app, and Calculator was the one asked for by name when multi-
window support was requested ("open two or three calculators") -- it's
also the simplest existing app to convert: no filesystem state, no
scrollback buffer, just a handful of small structs (`calc_state` +
button array + button group) that fit cleanly into one `kzalloc()`'d
`struct calculator_instance` per window. Notepad and Terminal weren't
converted in the same change -- they're not asked for as multi-window
yet, and each has more state (Notepad's filename/dirty-flag/scrollback,
Terminal's shell subprocess plumbing) that would make the conversion a
bigger, separate decision about what "two Terminals" even means (two
independent shells? a shared one?) rather than a mechanical port.
Window titles for multiple windows of the same app deliberately stay
identical (no "(2)" suffix) -- an explicit choice when this was built,
not an oversight; distinguishing same-titled windows in the taskbar is
left for a future change if it turns out to matter in practice.

## The desktop's right-click quick-launch menu doesn't distinguish icons from empty space

`userland/apps/system/toywm/desktop.c`'s `desktop_handle_right_click()` always opens the
same full quick-launch menu (one row per `gui_app_registry` entry)
regardless of whether the click landed on a specific icon -- a
per-icon menu (e.g. "Open" / a future "Rename"/"Properties") was
explicitly scoped out this round, not an oversight: desktop icons
don't have any per-icon identity or state beyond "which
`gui_app_registry` index am I" yet (no rename, no repositioning, no
custom icon), so a per-icon menu would have nothing more useful to
offer than the quick-launch menu already does. Revisit once icons gain
real per-icon state worth a dedicated menu for. See `docs/roadmap/roadmap.md`
and the commit that added it (the desktop/context-menu
bullet).

## The settings UI is a tree and a page, and it is called System Settings

Rebuilt 2026-08-19. Two decisions, and the second is the one that keeps
the app honest.

**The shape is KDE System Settings': a navigation tree on the left, one
page on the right.** GNOME Settings, Windows Settings and macOS Ventura
all converged on sidebar-plus-pane; the TREE half is specifically KDE's,
and it is what lets a category collapse once the registry grows past a
screenful. What it replaced was two tab buttons and a flat listbox --
honest, generated from the registry, and with exactly two levels of
structure available no matter how many settings existed.

**The categories come from the KERNEL, not from the app.** `struct
setting` gained a `category` string, so the sidebar is generated exactly
as the rows already were: a setting registered anywhere appears under a
heading with no edit to the app. The alternative -- a name-to-category
table in System Settings -- was rejected for the reason the app holds no
list of settings either: it is a second source of truth that drifts the
moment a subsystem adds a key, which is the specific failure the
registry was built to end. Grouping by NAMESPACE was the free
alternative and would have produced exactly one branch, since every
setting today lives in `system`.

A free string rather than an enum, so a ring-3 program declaring its own
config file can name a section the kernel has never heard of; the UI
groups by exact match and files anything unrecognised under `"General"`.
NULL becomes that default at the ABI boundary, not in each client --
otherwise every UI would carry its own copy of the fallback.

**And the name.** *Control Panel* is Windows', and this app shows
exactly the SETTINGS registry -- not facts, not tunables (see
`docs/reference/settings-and-queries.md`'s vocabulary). KDE and macOS both call it
System Settings, and the qualifier earns its keep because a
per-application settings window is something SaunaOS may grow later,
which is why GNOME's bare *Settings* was not taken.

## A page heading is chrome, and drawing it in the page is wrong

Worth its own entry because the wrong version looked right in the code
and only failed at a particular scroll offset.

System Settings' first version painted the setting's name at the top of
the page rect in `on_draw`. That runs AFTER the toolkit paints the
declared widgets, so the heading landed on top of the first choice.
Reserving space for it only moves the problem: the page SCROLLS, so the
content slides underneath a heading that stays put.

A fixed heading is CHROME and belongs outside the scroll view, which
needs a label widget this toolkit does not have -- and adding one for a
string with no behaviour is a widget for the sake of having one. The
information (which setting, which file) went into the status bar
instead, which is already chrome and already outside. One less widget,
and nothing overlaps at any scroll offset.

The general form: ask what a piece of text IS -- content that scrolls,
or chrome that does not -- before deciding where to draw it.

## Settings carry text in `/etc`, and behaviour in the kernel

`struct setting` gained `category` and `group` -- which page a setting
appears on -- but its DESCRIPTION, its choices' display names and its
presentation hints live in `/etc/settings.d/<namespace>.<name>`, in
`etc_config`'s existing `name=value` format.

**Why the split.** `label` is compiled in because a setting without one
cannot be presented at all. Prose is the part somebody rewords, and
eventually translates, and neither should need a kernel rebuild. It is
also the part that can be ABSENT without breaking anything, which is
what makes a file safe for it: the compiled-in label is the floor, so a
missing file costs one setting its extra text and nothing else, and the
files can be added one at a time.

**Why one file per setting** rather than sections in one file: it would
make identity (file, section, name) when the whole registry says
(namespace, name), and a directory of small descriptors is what lets a
setting's text be added one at a time and a malformed one cost exactly
that setting. It is also the convention `/etc/services.d`,
`/etc/config.d` and `/usr/wm/applications` already teach.

This entry also argued that teaching the parser sections would change
`etc_config_get(file, key)` at every call site. That turned out to be
wrong when sections were built: the section is an ADDED argument
(`etc_config_get_in`), so not one existing call site moved. The rest of
the reasoning stands and these files still carry no section — see
`docs/decisions/storage.md`.

**The display name is not the value.** `Choice.losangeles=Los Angeles`
changes only what is shown; `losangeles` is still what is stored and
what `config set` takes. Keeping them apart is what lets the UI read
well without `/etc` filling with prettified tokens a later parser would
have to accept.

**`Widget=` is a HINT, never an instruction.** A client with no such
control must still show the setting some other way, because the setting
has to remain changeable. It lives in the text file rather than in
`struct setting` because it is presentation, and the kernel's descriptor
says what a setting IS.

**`Applies=reboot` says the thing `result` cannot.** `SETTING_OP_SET`
answers SAVED / UNSAVED / INVALID, which is about persistence.
`system.default_target` persists perfectly and yet visibly does nothing,
because init reads it at boot -- and a UI reporting plain "saved" there
tells the same kind of lie `SETTING_UNSAVED` exists to prevent.

**Grouping changes nothing about storage.** `category` and `group` are
registry metadata; each setting still writes its own `name=value` line
to its own file. Moving a setting between groups migrates no data.

## The taskbar's layout is ONE function, and past a floor it groups by application

`win_btn_w()` used to return a constant, and three separate places
walked the window list with it -- `draw_taskbar()`, and both hit-tests in
`wm_input.c`. That is how buttons came to run off the screen edge and
under the clock with thirteen windows open: nothing could shrink a
button without the other two disagreeing about where it now was. A
fourth walk lived in the debug console and had ALREADY drifted, placing
button 0 at `sw + 4` where the real one sat at `4 + sw + 8` -- so every
button centre a test aimed at was eight pixels left of the button.

`taskbar_layout()` (`userland/apps/system/toywm/wm_taskbar.c`) is the only answer now
and all four callers read it. Recomputed per call rather than cached: it
depends on the window list, the live font metrics and the tray's width,
and a cache would be a fourth thing that can disagree with the other
three.

**The policy is Windows', not an invention.** Buttons take their natural
width while they fit, shrink toward a font-derived floor (three
characters plus padding -- below that a label stops telling you
anything, which is roughly where Windows and KDE both stop shrinking),
and past the floor windows of the same application collapse into one
button carrying a count, which opens a list of its windows on click.
Windows has shrunk-then-grouped since XP; KDE Plasma shrinks then wraps
to extra rows or scrolls; GNOME has no taskbar and Wayland has no
protocol for one, so this is panel-side either way.

**Past that, an overflow button -- Windows 11's shape.** Past the point
where even the floor width (and, when combining, grouping) will not fit,
the extras go behind an OVERFLOW button at the end of the row: an
up-chevron and a count, whose list raises any of them. Until 2026-10-04
they were DROPPED and counted through `taskbar_hidden()` alone, which a
test could see and a user could not -- with `desktop.taskbar.combine`
set to `never` the shortfall arrives at a dozen windows instead of
thirty, and a window with no handle at all is not an answer. KDE scrolls
or wraps; a second row was the tempting fix and is still not taken,
because `taskbar_h` is a constant that the desktop icon area, the Start
menu's anchor, the context-menu clamp and every `wm_damage_rect(0,
screen_h - taskbar_h, ...)` all derive from. Drawing off-screen was the
bug.

**When to combine is the user's: `desktop.taskbar.combine`** -- `always`,
`full` (the default, the policy above) or `never`, Windows 11's "Combine
taskbar buttons" with its three values. `always` groups from the first
window; `never` shrinks to the floor and then overflows. Plasma's
equivalent is a grouping on/off plus "only when the taskbar is full",
the same three outcomes as two controls.

**Grouping needed an identity, and one already existed but was empty.**
`struct window.app_id` is the client's own name for what its window IS,
and on the ring-3 desktop it was `""` for every window: `wm_client.c`
passed a literal empty string to `on_window_created()`, because
`WIN_REQ_WINDOW_INFO` carries exactly one `text` field and that was
already the title. Both are `WIN_TITLE_LEN`, so they do not both fit,
and widening `struct win_request_msg` would cost every `WIN_REQ_PRESENT`
on the hot path. `WIN_REQ_WINDOW_APPID` is a second request instead,
asked once at create -- an app id never changes, unlike a title. Every
`uapp` declares one now, not just the single-instance ones, which is
what makes two Notepad processes group and Notepad plus Calculator not.
A window with no app id falls back to its client pid, so it can never be
merged with an unrelated window that also said nothing.

The naming rule that follows: a GROUPED button is named after the
application and an ungrouped one after its window. That is what Windows
and KDE show, and it is the only naming that stays true when the group's
frontmost window changes underneath it. A grouped button is also allowed
to be wider than a plain one, because there are by definition few of
them and its label carries a count -- at the plain natural width
"notepad (32)" truncates to "not (32)", which names nothing.

## A numeric setting is a TYPE, not four named levels

`mouse_speed` was an ENUM of `slow`/`normal`/`fast`/`veryfast`, and
`mouse_config.c` said exactly why: a choice list "is what lets a UI
present it at all without inventing a slider widget", and it bounded the
value, since a hand-edited 0 would freeze the pointer. Both of those are
workarounds for a missing registry feature rather than descriptions of
the setting, so `SETTING_TYPE_INT` removes them: `min`/`max`/`step` on
the descriptor, reported over the ABI as `imin`/`imax`/`istep`, and a
`unit` string.

**The range lives in code and is enforced by the REGISTRY.** A spinbox
knows the bounds and will not offer a value outside them, but `config
set system.mouse.speed 0` and a hand-edited `/etc/saunaos.conf` reach
`setting_set()` without passing through any UI. `/etc/settings.d` may
already override a setting's *presentation* (which widget to use, and
its word wins) -- a range is not presentation, and letting a file widen
it would restore the exact hazard the enum existed to prevent.

**Refused, not clamped.** A caller that asked for 500 and silently got
300 has been told its request succeeded, and the next read disagrees
with what it sent. Out-of-range is a mistake worth reporting.

**The value is still a string everywhere.** `get` writes a number out,
`apply` parses one in, and the file holds text as it always did -- so
`config`, `etc_config.c` and every existing caller are untouched. Only
the bounds are new.

**Acceleration deliberately stays an ENUM.** Its values are device-count
thresholds where LOWER means MORE acceleration, so the numbers run
backwards from the effect; `high` is a better name than `3` for the same
reason `off` is better than `0`. Naming is doing real work there, not
standing in for a range -- which is the test for whether a setting wants
this type.

**Old values still load.** A disk written before the change says
`mouse_speed=slow`; the BOOT reader accepts the four old names and maps
them to percentages, while the registry does not (they are not numbers,
and a setting taking both would have two spellings of one value). The
next write stores a number, so it is a one-way migration rather than a
second format. That asymmetry is also what makes the KTEST
discriminating: `"slow"` is the only value the two layers disagree
about, so it is the only one that reddens when the registry's gate is
removed -- every numeric case still fails on `speed_apply`'s own check.

## The wallpaper is a registered SETTING named like a font face, not a path in a file

The first version stored a PATH in `/etc/desktop.conf` under a key
Image Viewer wrote and the desktop read, with the key's absence meaning
"take the default" and an empty value meaning "no wallpaper". It worked,
and it was wrong in a way worth recording: it invented a private
protocol between two programs for something this system already has a
mechanism for.

It is two registered settings now -- `desktop.wallpaper` and
`desktop.wallpaper.mode` (declared in `/etc/settings.d`) -- and that
buys four things a private key could not:

- `config set desktop.wallpaper dusk` works from any shell, and
  `config list` shows it beside every other setting.
- System Settings gains a row with no edit to System Settings, because
  its pages are GENERATED from the registry.
- A UI has something to OFFER -- the choice list is a directory
  listing, so dropping a file into `/usr/share/wallpapers` adds a
  dropdown entry with no code change, exactly as a cursor theme does.
  (What the registry does NOT do is validate: `config set
  desktop.wallpaper nosuchimage` is accepted, and the desktop logs why
  nothing appeared and falls back to its plain colour. That is the same
  behaviour a bogus cursor theme has, and it is consistency rather than
  an oversight -- a persist-only setting owned by a ring-3 process has
  nobody in the kernel who could check it.)
- A test can establish the desktop's state. That one is not a nicety:
  `cursor_theme_test.py` and `font_test.py` both measure ink over a
  patch of DESKTOP, so a wallpaper makes every pixel differ from the
  background and both tools saturated the moment a default wallpaper
  shipped. They turn it off now, which is this project's standing rule
  -- establish the precondition, do not weaken the assertion.

**The value is a NAME, not a path** -- `aurora`, resolved to
`/usr/share/wallpapers/aurora.jpg`. That is the same rule a font face
(`fontface`) and a cursor theme already follow here: a user-selectable
resource is a file in a known directory, named by its filename without
the extension, so the choice list is a directory listing rather than a
list somebody maintains. The cost is real and is stated rather than
hidden: a picture elsewhere on the disk cannot be the wallpaper until it
is copied in, and Image Viewer says so instead of failing quietly.

The descriptors are PERSIST-ONLY (`.apply` is 0), exactly as the cursor
theme's are and for the same reason: `setting_register()` takes function
pointers and a ring-3 process cannot supply one, so the kernel owns the
DESCRIPTION -- name, label, legal values, which file -- and the desktop
owns the behaviour, noticing through the generation counter it already
polls. No image parsing, no path resolution and no policy entered the
kernel; what entered is a table of names.

## The wallpaper is drawn through `uui_image`, the same widget the viewer uses

The desktop could have blitted its background directly -- it owns the
screen surface, and a wallpaper is one `ugfx_blit()`. It goes through
the widget instead, which is what gave `uui_image` its second real
caller (this project's standing bar for a widget existing at all).

What that buys is not the fit maths, which is small, but the CACHE. A
scaled copy of a screen-sized picture costs tens of milliseconds to
produce and the desktop repaints on every damage event; an
implementation that resampled inside its draw call would stutter in a
way that reads as the compositor's fault. The widget recomputes the
scale only when the geometry, the fit mode or the image changes, so a
resolution change is handled without the desktop containing a word
about scaling.

## The window-to-launcher match is `AppId=`, because the obvious key is wrong

A taskbar button needs its app's icon, and a taskbar button is a
WINDOW -- which knows only the `app_id` its client declared. The
launcher knows the Exec path. Those two agree for almost every app here
and not for all of them: Shapes runs `/bin/wm/demos/shapes` and calls
itself `gfxdemo`, and Terminal runs `uterm`.

So an entry may state `AppId=`, defaulting to the Exec basename. This
is freedesktop's `StartupWMClass` and it exists for precisely this
mismatch -- GNOME and KDE need it because a window's WM_CLASS is chosen
by the application and the launcher file is named by whoever packaged
it. Deriving the pairing from the binary name alone would work until it
silently did not, which is the failure mode that key was invented for.

## Text over a wallpaper is SHADOWED, because a guessed background stopped being one

Every `ugfx` text call takes a `bg` and alpha-blends each glyph's
partial coverage against it -- cheap, and correct as long as the caller
knows what is behind the text. The desktop's icon labels and its
version watermark both passed the flat desktop blue, which was exactly
right until wallpapers arrived. After that, every anti-aliased edge
carried a halo of a colour no longer anywhere on screen, and the
watermark's deliberately-dim ink had almost no contrast left over a
light photograph. It read as a rendering fault rather than as a quiet
watermark.

**`UGFX_TRANSPARENT` is the fix for the halo**: pass it as `bg` and the
blend reads the surface back. Only that path reads back, so every other
caller keeps the no-read-back contract unchanged. It is a sentinel
rather than a flag because 0xRRGGBB uses the low three bytes, so a
value with the top byte set cannot collide with a colour.

**Transparency alone does not fix legibility**, which is the second
half and the reason for `ugfx_draw_string_shadowed()`. A wallpaper is a
picture the user chose and can be any colour; no single ink works on
all of them. Every desktop solves this the same way -- macOS, GNOME and
KDE shadow their icon labels, Windows outlines them -- and a shadow is
the cheaper of the two here, being one extra pass rather than eight.

**The shadow's shade is DERIVED from the ink's own luminance**, not
hand-picked: light text gets a dark shadow and dark text a light one.
That is the rule `uui_state_bg()` already states, and for the same
reason -- this project has already shipped the equivalent mistake as a
hover nobody could see, because a hand-picked "lighter" tint is
invisible on a near-white theme.

**What was NOT done: sampling the backdrop and picking an ink from it.**
It sounds better and is worse. A gradient gives a different answer at
each end of a string, so the text either changes colour along its own
length or picks one point and is wrong everywhere else -- and the value
would have to be recomputed on every wallpaper change and every window
move behind it. A shadow is a fixed cost that works on any backdrop
without knowing anything about it.

## The volume flyout is the panel's too, and it owns no audio state

Clicking the tray's speaker icon opens a slider, a mute toggle and the
output-device list, drawn by the window manager
(`userland/apps/system/toywm/volume_popup.c`) beside the calendar. The same argument
the calendar entry below makes applies -- adjusting the volume should
not cost a process spawn, a title bar and a taskbar button -- with one
honest difference worth recording, because it is the opposite of what
the real systems do.

**In Windows and KDE the audio applet is a separate process from the
shell.** Plasma's is a plasmoid, Windows' flyout is part of the shell
but the mixer behind it is not, and both can be replaced without
touching the panel. Here it is in the compositor. The reason is that
the tray API carries text and nothing else: an applet process would
need the tray to grow icons, a click callback back to the app, and a
positioning protocol for a panel-anchored window -- a `wm.h` ABI change
and a supervised process, to host one slider. That is the larger change
by a wide margin, and none of the flexibility it buys is wanted yet. If
a second applet ever appears, that is the moment to build the protocol
rather than a second special case.

**What keeps it honest is that it owns no audio state at all.** It
reads and writes two registered settings, `system.volume` and
`system.audio_device`, and its device rows ARE that setting's choice
list -- so a card plugged in after boot turns up as a row without this
file learning what a card is, and System Settings shows the same two
controls with no code shared between them. The popup is a VIEW.

**Two consequences that took a decision each.** The setting write
validates, applies and persists in one call, which is right for a
`config set` and wrong for a dragged slider -- a hundred `/etc` writes.
So the level is applied to the popup's own state immediately and the
write is debounced (~250 ms after the last movement, and immediately on
release). The alternative, an apply-without-persist path in the
registry, would be a second way for a setting to change and a new way
for the live value and the file to disagree; the debounce is entirely
inside the popup. And **mute is a level of zero rather than a second
piece of state**, for the same reason: the registry holds one number,
and a persisted mute flag beside it would be a second thing that can
disagree with the first. The cost is stated rather than hidden -- the
pre-mute level lives only in the popup, so a reboot while muted comes
back at zero.

## The calendar belongs to the panel, not to an application

Clicking the taskbar clock opens a month grid the window manager draws
itself (`userland/apps/system/toywm/calendar_popup.c`), a peer of the Start menu and
the context menu. The obvious alternative -- a `Calendar` app in
`userland/apps/apps/`, opened by the click -- was not taken.

**Nobody does it that way.** Windows 11's clock opens a flyout, GNOME
Shell's opens a panel, Plasma's digital-clock applet and XFCE's clock
plugin both open a popup; all four are drawn by the shell that owns the
panel. The reason is the interaction, not the architecture: looking at
the date is a glance, and a glance should not cost a process spawn, a
title bar, a taskbar button and a window to close afterwards.

**The toolkit could not have been reused anyway.** The WM hosts no
`uui` router -- it draws with `ugfx` directly, as `start_menu.c` and
`context_menu.c` do -- so a `uui_calendar` widget could not be dropped
into this popup without first building a widget host inside the
compositor. That would have been a widget with one hypothetical caller
and no way to use it, which is the opposite of this project's
second-real-caller bar. A standalone Calendar app, if one is ever
wanted for events or a year view, is where that widget earns its place.

**Six week rows, always.** Five fit most months and four fit a
non-leap February that starts in the first column, but a panel that
changed height as you paged would move its own `<` and `>` out from
under the cursor between clicks. Plasma and GNOME both reserve the full
six for the same reason.

**The days are not clickable, on purpose.** There is nothing to select a
day FOR until something stores events, and a cell that highlights and
does nothing reads as a control that is broken rather than as one that
is absent.

**A dismissing click is not uniformly swallowed.** Clicking outside an
open menu normally just dismisses it, and that is what happens over the
desktop or a window -- otherwise dismissing a popup could also raise a
window or launch an icon. The taskbar is the exception: a click there
dismisses AND falls through, so the Start button opens on the same click
that closed the calendar. Windows and Plasma both behave this way, and
the alternative reads as a dropped click. The clock itself is the third
case and is swallowed, which is what makes a second click on it a toggle
instead of a reopen.

## The Start button's appearance is three choices, not two

`desktop.start.button` takes `text`, `icon` or `both`. A boolean was the
obvious shape and is wrong: it cannot express `both`, which is what
Windows 95 through 7 actually shipped and what most people picture when
they hear "Start button". XFCE's Whisker Menu offers exactly these three
(Icon / Title / Icon and title) and KDE's Application Launcher exposes
"Icon and text" against an icon-only default, so three is the mainstream
shape rather than an invention here.

**The default is `both`, and it was `text` first for a testing reason
rather than a taste one.** The Start button's width is derived from what
is inside it, and every window button on the strip starts to the right of
that -- so the default moving shifts the entire taskbar under every
pixel-based GUI check in one commit. Shipping `text` meant the setting
arrived without that churn, and the argument was a migration one: it
expired once the setting existed and the checks had been read. `both`
followed, what Windows shipped and what the maintainer asked for then.
**Since 2026-09-29 it is `icon`** -- the mark alone, KDE's default and
Windows 11's shape -- because the redesigned strip the maintainer chose
from mockups (see "The taskbar has three styles") draws Start as a
square, and in the centred style a word would sit in the middle of a
row of icons. The churn was paid each time, deliberately, rather than
avoided forever.

**One decision, three readers.** `start_mark()` decides whether a mark
is shown at all; `start_btn_w()`, `draw_taskbar()` and
`gui taskbar --json` all ask it rather than each deciding. That is not
tidiness -- the failure it prevents is specific. The artwork can be
missing from the disk (the same case Crash Test exercises for app
icons), and the button then falls back to the word. If the width decided
independently it would still reserve an icon-sized square, giving a
narrow button with a clipped label in it: two of the three agreeing and
one not. The same reasoning as `title_icon()` returning the picture and
the rect together.

**The mark is not a pictogram.** Every other icon in `tools/gen/gen_icons.py`
draws what an app IS. This button has no app behind it -- it opens a
menu of all of them -- so it is an abstract 2x2 grid, GNOME's "show
applications" mark. A picture of something would read as a shortcut to
one particular program in the very menu it opens. It also has no plate,
because the button already draws its own background and a second rounded
rectangle inside the first is just a border.

**And it is a NAME, not a path** (`START_ICON` -> `/usr/share/icons/start.qoi`),
the same rule app icons, font faces and cursor themes already follow, so
it goes through `icon_get()` and is cached decoded-and-scaled like
everything else on the strip.

## The file manager is a commander, and it opens as an Explorer

The obvious build is an Explorer clone: a places sidebar, one content
pane, icons, copy/paste. Measured against this tree that plan is blocked
on two things SaunaOS does not have, and each of them is a milestone of
its own: **there is no clipboard** and **there is no drag-and-drop**
(both live in `docs/roadmap/roadmap.md`'s "GUI clipboard + drag-and-drop",
unstarted). Copy/paste and drag-a-file-onto-a-window ARE Explorer's two
primary verbs, so building that shape first means either shipping a file
manager whose main actions are greyed out, or pulling an unrelated
milestone forward to serve one app.

Norton Commander (1986) answered this differently, and Midnight
Commander, Total Commander, Krusader and Far have kept the answer for
forty years: put TWO directories on screen and copying needs no transfer
mechanism at all. The source is the active pane, the destination is the
other one, F5 is copy. Nothing is carried, so nothing needs a carrier.

So the shape was chosen for what it does NOT require. It also inverts
the dependency in a useful way: instead of the file manager waiting on
the clipboard milestone, the clipboard milestone gets its most natural
first consumer (drag a file from a pane into Notepad) once it exists.

Two consequences worth stating. The keymap is the commanders'
(F5/F6/F7/F8, Tab, Enter, Backspace, Insert), which is free familiarity
for anyone who has used one and, incidentally, makes the app drivable
from a test with no pixel arithmetic at all. And **each pane carries its
own path strip**: one status line cannot say where two panes are, and
"which pane does F5 copy FROM" has to be answerable by looking rather
than by pressing something and finding out.

**The DEFAULT flipped on 2026-09-14, and the shape did not.** Both
premises above are spent: there is a system clipboard (`/bin/clipboardd`)
and there is drag-and-drop, brokered by the compositor. An argument from
what the system cannot do stops applying the moment it can, so the thing
it was holding up -- one pane, a folder tree, icons, the shape every
desktop's file manager has -- is what a first run gets now
(`g_single` 1). The folder tree has since gone OFF by default
(`g_tree_on` 0): the Places column is how most people move around, and
the tree is one View-menu row away, as Explorer's navigation pane keeps
it collapsed. The commander is a toolbar click away
and keeps its whole keymap.

What is NOT reopened is the commander itself. Two panes remain the
cheapest way to copy between two places, the F-keys still work, and both
flags persist per user -- so this decides a FIRST run, not a preference.
The 1986 reasoning is why the mode exists; it was never a reason to open
in it.

**The chrome became Windows 11 Explorer's on 2026-09-29**, chosen from
three mockups (Dolphin's places-and-details, Explorer's command bar,
Total Commander's F-key bar). What changed and why each piece is shaped
the way it is:

- **No menu bar.** A command bar carries the verbs -- New, Cut, Copy,
  Paste, Rename, Delete, then Sort and View drop-downs and a "See more"
  -- with a word beside the icons where the icon alone would be a
  guess. Every drop-down row names its key, which is where the F-keys
  are discoverable now that no menu lists them.
- **Places and Devices replace the tree** as the default left column.
  A device is a MOUNT read from the kernel (`QUERY_FSINFO`, what `df`
  prints) with how full it is, so a new disk appears with nothing
  registered. The tree is still there, under the places, from View.
- **A breadcrumb** (`uui_pathbar`) instead of a path field: every
  ancestor is one click away, and a click past the segments, or Ctrl+L,
  gives the text back. Split view keeps each pane's own strip, because
  one breadcrumb cannot say where two panes are.
- **Search is a filter on the folder you are in**, by name -- Dolphin's
  filter bar, not Explorer's recursive search, which would walk the disk
  on every keystroke. A new folder ends it, as in Explorer.
- **A details pane** (preview, facts, Open and Properties), on by
  default, toggled from the command bar.
- **The details view's columns are Dolphin's order** -- Name, Size,
  Modified, Type -- not Explorer's, because a narrow pane drops columns
  from the END and the name must be the last to lose room. Dropping
  from the end also keeps every column's index, which is the sort key.

The places list and the breadcrumb are widgets rather than parts of the
app because the file chooser (`uui_filedialog`) has both, and two
implementations of "where Documents is" had already begun to differ.

**Rename is in place, and Options can say otherwise** (2026-09-29). F2
and New edit the name where it stands, as Explorer and Dolphin do; a
dialog is the Options alternative for anyone who prefers it. Options is
a window of its own with a sidebar of pages (Dolphin's Configure
dialog), holding the start folder, single- or double-click, the view a
new window uses, thumbnails, hidden names, extensions, how Rename works
and whether Delete asks. **Delete asks by default and says why** -- the
card names the file and what it is. (Written while there was no Recycle
Bin and every delete was permanent; "Delete moves to a Recycle Bin, one
per volume, on the freedesktop layout" below replaced that.)

## File operations are child processes, not loops inside the window

**Superseded twice**: the copy loop moved in process over
`base/ufileop.h` on a worker thread (the entry on it, below), and since
2026-10-23 operations show in an Operations panel with the whole job's
bytes, Pause and a queue ("The File Manager's redesign" entry). Kept for
why it started this way.

F5 spawns `/bin/cp`, F8 spawns `/bin/rm`, and `on_tick()` reaps them
with `sys_waitpid_nohang()`. The alternative -- a copy loop inside the
GUI app -- is what GNOME Files and Explorer actually do, because they
have threads and an async I/O story. This system has neither, so an
in-process copy is a frozen window for its duration.

Four things fall out of spawning instead:

- **One implementation of what copying means.** A `/bin/cp` for the
  shell plus an in-app copy loop is the "make every fix twice" shape
  this repo has already deleted from the WM and from the `ls` wrapper
  builtin.
- **It is testable as text.** `cp -r` can be checked at a prompt with no
  compositor in the loop, and the GUI test asserts through `ls` rather
  than through the app's own view.
- **A failed or huge copy cannot take the window down with it.**
- **The queue is explicit.** Marked files are N operations, run one
  child at a time, so the status line can say "Copy 3/7" and name the
  one that failed.

The cost, stated rather than discovered later: **there is no byte-level
progress bar**, because a child reports an exit code and not a
percentage. A progress protocol is a later stage and needs something to
carry it.

## A mark names a ROW, so every reload clears the marks

`uui_fileview`'s marked set is a bitmap indexed by row. Rows are re-read
from the filesystem on every reload, so a mark that survived one would
point at whatever landed in that slot -- which is how a delete ends up
aimed at the wrong file. Clearing is therefore not a limitation but the
only correct behaviour for an index into data that was just replaced.

The consequence is a rule for callers: **snapshot the paths before
acting on marks.** The File Manager does, and it has to -- it reloads
whenever `SYS_FS_GENERATION` moves, and a copy in progress moves it, so
a queue that read the marks as it went would lose them halfway through
its own work.

The bitmap is sized in ROWS rather than entries: the listing plus the
synthetic `..`, one more than `SYS_LISTDIR_MAX`. That off-by-one is the
kind that only fires on a full directory.

## `Handles=` on a `.desktop` entry, and no MIME database

Double-clicking a file has to launch something, and the question is
where the mapping lives. freedesktop's answer is `mimeapps.list` over a
MIME database; Windows keys extensions off `HKCR`. What both have in
common, and what is worth copying, is that **the mapping is not inside
the file manager**.

So a `.desktop` entry declares `Handles=.txt .md .conf`, and the File
Manager scans the entries the desktop already reads. The app that opens
a file type is the one that says so, in the file that already declares
its name, icon and command.

The MIME database is left out deliberately. It would be a second
registry to seed, keep true and document, and this OS has one image
decoder that already identifies formats by sniffing magic bytes and one
text editor. The cost is honest and stated in the format's README: an
extension is a hint typed by a person, so a JPEG named `.dat` opens
nothing.

Two details that are decisions rather than accidents. Matching is
whole-token and case-insensitive against the extension INCLUDING its dot,
so `.md` cannot claim `.mdx` -- a substring search would. And **a
handler is spawned and never waited for**: it is a launch, not an
operation on files, and waiting for a text editor to exit would freeze
the manager for as long as somebody was editing.

## Terminal tabs are the application's, not the window manager's

Three places could own tabbing and all three exist in the wild. Konsole,
GNOME Terminal and Windows Terminal put the strip in the APPLICATION.
KDE also does window tabbing in the COMPOSITOR — group any windows into
one tabbed frame — which would have given SaunaOS tabs for every app from
one implementation, and Terminal would have needed no changes at all.
And tmux does it inside the terminal PROTOCOL, which is why a tmux
session survives losing its terminal.

SaunaOS took the application's, and the argument is what a tab has to
carry. A tab here is a pty, a shell, a grid, 240 lines of scrollback, an
alternate screen and a title. A compositor-level tab is a whole window,
so eight tabs would be eight Terminal processes — and the strip could
show neither the shell's title nor anything about its state, because the
compositor knows only that a window exists. The protocol answer (tmux)
solves a problem this system does not have: nothing here can lose its
terminal and come back.

**What it costs is that no other app gets tabs for free**, which is why
the strip is a widget (`uui_tabs`) rather than terminal code: the second
app that wants one inherits the arithmetic, the hit-testing and the
press/release discipline. The widget deliberately knows nothing about
what a tab contains.

**A SESSION IS A FEW HUNDRED KiB and the cap is eight.** Grid,
scrollback and saved screen are what dominate; the grid GROWS to fit
the window since 2026-08-28 (a fixed 200x60 left a maximized 1080p
terminal with a dead band below row 60 and right of column 200), so the
bound is now the window itself, which the compositor clamps to
WIN_CLIENT_MAX. Eight sessions at a full 1920x1080 grid stay around two
megabytes. Slots are allocated on demand and REUSED rather
than freed, so opening and closing tabs all day does not churn the heap
— and a slot is only reusable once its reader thread has set `done`,
because handing a live thread's ring to a new tab would be two producers
on one queue.

## Terminal has no tick any more, and that is the point of the threads

The old window polled its one pty every 30 ms because there is no
`poll()` here to wait on the compositor and a child at the same time.
That cost 33 wake-ups a second on an idle window and put up to 30 ms of
lag on every echoed keystroke — and N tabs would have been N polls per
tick.

A reader thread per session blocks in a real `read()` instead, copies
what arrives into a single-producer/single-consumer ring, and calls
`uapp_post()`. The window's loop now blocks in `SYS_WAIT_EVENT` and
wakes only when a key arrives, the compositor says something, or a
reader has bytes. `tick_ms` and `on_tick` are gone from the descriptor
entirely.

**The ring rather than the parser is what the thread may touch**, and
that is not caution — the grid, the scrollback and the parser are read
by the painter on every frame, so a reader writing into them would be
racing the frame it is trying to cause. Bytes cross on the ring and the
main thread does every parse. The same rule every UI toolkit has, stated
in `docs/conventions/INDEX.md`.

**A full ring makes the reader WAIT.** Dropping output would corrupt a
screen in a way nobody could diagnose from the result — a missing escape
sequence looks like a terminal bug for the rest of the session. Waiting
costs that thread a slice and nothing else, because the thing it waits
for is the window draining, which is the window doing its job.

## The desktop's right-click menu is `uui_menubar`; its Start menu is not

Both were hand-drawn in `userland/apps/system/toywm/`, and the obvious tidy was to put
both on the toolkit's menu widget. Only one of them belonged there.

**The context menu did.** Qt's QMenu and GTK's GtkPopoverMenu each serve
a menu bar's dropdown and a right-click menu, and two implementations of
"a menu" drift in the ways a user notices: different padding, a
different tick, arrows that work in one and not the other. That had
already happened here — the panel drew a `>` character where an app drew
a triangle, two blocky strokes where an app drew an anti-aliased tick,
and labels at `y + 3` where an app centred them. `context_menu.c` is the
panel's item model over the widget now: a row is still a
label+callback+ctx, because `desktop.c` packs a `gui_app *` and a window
index into one, and the commit is looked back up from the widget's
`code`.

It works inside the compositor because `uui_popup_open()` is a no-op
without a provider and the panel installs none for its own surface — so
every level takes the in-window path and draws into `wm_surface()`,
clamped against the rectangle `wm_popup_place()` already defined.

**The Start menu did not.** It has per-row icons, an indent kept when
the artwork is missing, a group divider that consumes no row, a click
flash in its own colour on a tick deadline, and rows from a live
registry rather than a const tree. That is four features added to a
widget no other caller wants them in, to delete about eighty lines of
drawing — and it would make every app's menu carry the slots.

Real desktops split it the same way: Win11's Start is a XAML shell
surface and KDE's Kickoff a QML applet, neither built from the menu
control both use for an application's File menu.

## The Terminal is one bar, and its menu bar hides behind a button

Chosen from mockups on 2026-10-02 (the Terminal redesign canvas) over
the app design language's full anatomy -- menu bar, coloured command
bar, status bar -- and over the same bar with a Session panel open by
default.

**Every other app here wears menu bar, command bar and status bar; the
Terminal deliberately does not.** In a terminal a row of chrome is a row
taken from the program running in it, so Windows Terminal, GNOME
Console and Ptyxis all put the tabs, a new-tab split button and a menu
button in ONE row and drop the menu bar. Konsole keeps one, and lets it
be hidden. SaunaOS follows the first group: the bar holds the tabs, "+"
and a ▾ listing `/etc/shells`, Find, the Session-panel toggle and ☰.
The menu bar still exists, hidden by default (`menubar=on` shows it);
F10 reveals it, and the ☰ menu holds the same commands, so hiding the
bar hides no command.

**The tabs could not move into the title bar** as Windows Terminal's
do: the window manager draws it (server-side decoration), and a client
that drew its own would be client-side decoration, a separate project.

**The selected tab keeps the light lift** (the tab-strip entry above).
The merged dark tab was mocked up again for this layout -- no light menu
bar above it, a grey page rather than black -- and the maintainer chose
the lift anyway. The tabs FLOAT in the bar (`uui_tabs.floating`: centred,
rounded all round, no baseline) -- Firefox's and libadwaita's tab bar --
because on the bar's foot the white tab ran straight into the page.

**The Session panel is the SaunaOS addition.** None of the three
terminals shows the tab's process; here a right-hand panel does (the
shell, its pid and group, the processes under it, scrollback use, and
Interrupt / Send EOF / Force quit), because the shell in a tab being a
real process on a real pty is what this terminal is. It is read from
`SYS_PROC_INFO` on each paint and repainted on the tick while open.

**Find is a toolkit widget that asks rather than searches.**
`uui_findbar` draws the query, the "N of M" readout and the buttons and
reports events; the app finds. A terminal's virtual buffer and a
document are searched differently, and a widget that searched one would
not fit the other.

**Options is a window of its own**, File Manager Options' sidebar of
pages, replacing a dialog drawn inside the terminal. The old placement
was argued from a client being unable to open a second window, which
`uapp_window_open()` has since made untrue; the terminal stays visible
beside the window either way.

## Thumbnails decode on the tick -- not in the draw, not in a daemon

The icons view's thumbnails could have been decoded where they are
drawn (simplest), in a worker thread (the `uapp_post()` pattern's
stated use case), or by a thumbnailer service (what freedesktop
desktops actually run). The tick won.

**Why not the draw.** A JPEG decode is unbounded work, and the draw
path runs per frame: entering a folder of photos would freeze the
window for as many full decodes as it has files -- the exact class
CLAUDE.md's "long work belongs in a child process" rule exists for,
except a thumbnail's RESULT must land in the app's own memory, so a
`/bin` child cannot carry it. The widget contract states it: the thumb
callback is a LOOKUP, and `uui_fileview` never decodes.

**Why not a thread or a daemon (yet).** The worker-thread shape is
right in principle and was deliberately deferred: the tick version is
single-threaded, ~40 lines, and bounds the stall to one decode per
pass -- if a directory of huge photos ever makes that stall felt, the
thread is the upgrade and the cache/callback seam does not move.
A thumbnailer SERVICE (freedesktop's daemons, Windows' thumbcache) is
off the table for the same reason the association resolver has no
daemon: no query IPC, and nothing at this scale to amortise.

**The cache key is path + mtime + size.** A rewritten file re-decodes,
a renamed one misses and re-decodes under its new name, and eviction
is an LRU over a fixed table (the icon cache's shape until it grew,
2026-12-08). Pending entries decode
most-recently-WANTED first, so what is on screen populates before
what was scrolled past.

## File associations: declarations plus an override file, and no service

Asked directly ("a manageable database file? and a service that
handles it?"), so the answer is recorded. The declaration side already
existed -- `Handles=` on each app's `.desktop` entry -- and the choice
was what to add: a central database file replacing it, a resolver
daemon, or freedesktop's split. The split won: apps DECLARE where the
app lives (installing one brings its associations), the USER overrides
per extension in `~/.config/mimeapps.conf`, and the override outranks.

**Why no central-file-as-single-source.** Windows' Registry shape
means installing an app no longer brings its associations -- the
central table must be edited in step with every app added or removed,
which is the third-file-someone-must-remember shape this repo keeps
deleting.

**Why no daemon.** Linux and KDE resolve associations IN-PROCESS
(gio/KService over generated caches); macOS's LaunchServices daemon is
the outlier. Here a daemon would need query IPC that does not exist
(no sockets; pipes carry no credentials and only 0/1/2 inherit), to
answer what `userland/libs/base/uopen.c` answers with one directory scan --
and a cache is not needed at a dozen entries. If entry counts ever
make the scan felt, the freedesktop answer is a GENERATED file
(mimeinfo.cache), still not a process.

**The override names a desktop ENTRY, not a binary.** `.txt=imgview`
survives an app's Exec moving; `/path` stays as the escape hatch; a
dangling override FALLS THROUGH to the declarations, because a stale
choice must degrade to the default, not to an unopenable type.
`/bin/open` is the second caller that earned the library, and its
`-s`/`-l` verbs are what make the file manageable without an editor.

## Properties is a process, not a dialog

Every other modal in the File Manager is drawn in its own window --
Rename, New folder, the delete confirmation -- so Properties being a
separate program is the odd one out and needs a reason.

There are three, and the first is the real one. **A folder's size is a
recursive walk**, and an event loop that is walking a directory tree is
an event loop that is not answering. The alternatives were a walk
spread across the File Manager's own tick (which makes every listing
redraw compete with a background job the user cannot see or stop) or a
modal that blocks until it finishes (which is the freeze, with a
different name). A child process has its own tick and its own event
loop, and closing its window ends the walk.

Second, **a Properties window you can leave open beside the listing is
more useful than one that blocks it** -- which is why Explorer's and
Dolphin's are both real windows, and why comparing two files means
opening two of them (so it is deliberately NOT single-instance).

Third, **anything that can name a path can open one**. The File Manager
is the first caller; the desktop's own icons are the obvious second, and
they get it for the cost of a `sys_spawn`.

What it gives up is the toolkit: a separate binary cannot share the
File Manager's selection, so it takes a path and stats it itself, and a
file deleted while its Properties window is open shows what was true
when it opened. That is the same staleness every real properties dialog
has and it is not worth a watch.

**The queue is fixed and a full one is reported.** A walk that cannot
reach everything says "at least 4.2 MB" rather than printing the partial
total as if it were the answer -- the same rule this codebase applies to
a formatter that will not fit and a parser that cannot be sure. A floor
presented as a total is a wrong answer wearing a right answer's clothes.

## A preview that turns itself on, and can be turned off

Notepad opens a `.md` rendered and everything else as text. Neither half
of that is free: a preview that had to be asked for every time is a
feature nobody finds, and one that cannot be turned off is an editor
that cannot edit its own documents. Ctrl-E toggles, which is Obsidian's
binding for the same thing -- VS Code's Ctrl+Shift+V was rejected
because in an editor that combination conventionally means "paste as
plain text", and this Notepad has a clipboard now.

The preview is READ-ONLY. A keystroke that edited the buffer underneath
a rendered document would change what is on screen with no caret to say
where, so typing does nothing until Ctrl-E comes back to the source.
Word wrap is greyed out while it is up for the same reason: a document
reflows to the window whatever the editor's own setting is.

## File operations moved into the process, and what that cost

The File Manager spawned `/bin/cp` and `/bin/rm` and reaped them on its
tick. That bought three things, and it is worth being precise about
which of them survived the change:

- **One implementation of copying.** KEPT, by a different route: the
  copy loop and the tree walk moved to `userland/libs/base/ufileop.h`, and the
  three shell programs became front ends over it. `tools/tests/sweep/fileop_test.py`
  is what makes that claim checkable from a prompt.
- **A failed copy cannot take the window down.** LOST. A bug in the copy
  loop now faults the File Manager instead of one child process. What
  replaces it is that the same code runs as `/bin/cp` under a test, and
  that the loop is small and does one thing.
- **No byte-level progress**, which was the stated cost of spawning.
  GONE, and that is the gain: a child reports an exit code, so a
  progress bar and a cancel were impossible. So was asking anything --
  a spawned `cp` has no way to say "this file exists, what now?".

**How much to share is the interesting part.** Windows shares the
PRIMITIVE and not the policy: `CopyFileEx` in kernel32 is common, and
Explorer's `IFileOperation`, `robocopy` and `cmd`'s `copy` are three
separate engines above it. Linux shares nothing -- coreutils' `copy.c`,
GIO's `g_file_copy` and KIO's file worker are three unrelated
implementations of copying a file, present on one machine at once.

This shares more than Windows does: the primitive AND the tree walk,
with policy as callbacks. The reason is that Windows' split is paid for
by compatibility -- `robocopy` cannot change what `copy` does -- and
there is no such constraint here, so a second walk would be pure cost.
Linux's three are not a design at all; they are what happens when three
projects each need a copy and none can depend on the others.

**The state is the caller's**, which is `ttf.h`'s arrangement and for
`tfs3.c`'s reason: a GUI runs this on a worker thread while its main
thread lists directories, and file-scope scratch shared between them is
the re-entrancy bug this codebase keeps rediscovering. `struct ufileop`
is ~30 KB, so it lives at file scope in each caller, never on a frame.

**A cancelled copy deletes its partial file.** Half a file under the
right name is worse than no file, because nothing downstream can tell
the difference -- and the next thing to read it would get a truncated
document with no indication anything went wrong.

## A conflict is a question the worker asks and the event loop answers

Copying happens on a worker thread (`userland/apps/apps/files/fm_jobs.c`), and the
thread that draws is the one that must answer -- so "this file exists,
what now?" crosses between them twice: the worker posts the question and
BLOCKS, the main loop opens `uui_dialog`, and the button's code goes back
to the worker as a decision.

**Every desktop does the copy off its UI thread and blocks the worker on
the answer.** Explorer's `IFileOperation` raises a modal and its copy
engine waits; Nautilus (GIO) does the same through `g_file_copy`'s
`GFileProgressCallback`; KIO's file worker is a separate PROCESS and
still blocks on a reply from the job's UI. The alternative -- deciding
without asking -- is what `/bin/cp` does, and it is why the GUI could not
use it.

**The handshake is two ints and a sleep, not a condition variable.**
`pthread_cond_wait` in `userland/libs/libc/pthread.c` spun on
`sys_yield()` when this was decided, so a worker parked on one burned a
core for as long as the person took to read the dialog. The worker polls
`sys_sleep_ms(30)` instead. The condition variable parks on a futex since
d9369aa9, so the premise is gone and this is one of the call sites to
revisit.

**Apply-to-all is per DECISION, not global.** Overwrite-all and skip-all
are different answers to the same question, so one sticky flag holding
"the last thing you said" is what every one of the systems above stores,
and `g_apply_all` is that.

**A cancel is a flag the worker reads without the lock**, because it
only ever goes 0 -> 1 and a torn read of that has no wrong value. The
lock covers the progress block, which the worker writes and the draw
reads.

## Why the conflict is a dialog when Properties is a process

`Properties is a process, not a dialog` argues for a separate window
wherever the thing being shown is a view of its own. The conflict
question is the opposite case, and the line between them is worth
stating because both are "a small box with buttons".

**A dialog is right when the answer BLOCKS work that is already
running.** The copy is mid-file with a worker parked on the reply, so
the question has to be in the window whose operation it belongs to, on
top, taking every key, and gone the moment it is answered. A process
would give it a taskbar button, a focus of its own and a lifetime the
copy does not control -- and a person could close it, leaving a thread
waiting for a window that no longer exists.

**A process is right when the thing shown OUTLIVES the action that
opened it.** Properties can stay open beside the file manager, be
compared with another Properties, and survive the app being closed.

Windows draws the same line: `IFileOperation`'s conflict sheet is a
modal owned by the copy, while the properties sheet is a shell window.
KDE differs and pays for it -- KIO's job dialogs are separate windows,
which is why a stalled copy in Dolphin can leave a dialog with no
obvious parent.

**Hence `uui_dialog` is a WIDGET, not a window.** It occupies no space
in a layout (`natural_size` is zero), draws through `draw_overlay` and
declares `overlay_active`, so an app gets a modal by adding one entry to
its widget list and nothing else -- the same shape `uui_menubar`'s popup
already had, generalised because the File Manager was about to grow a
second one-off box.

## The network tray item shows an icon and hides the address behind it

The desktop had no network surface at all -- no app, no Settings page --
so the tray item is the only place network state is visible (2026-09-12).

**Why an icon plus a panel, and not the address in the strip.** Windows
11, GNOME Shell and Plasma all put a state-shaped icon in the tray and
keep the address one click away (Plasma's Details tab, macOS's
Option-click); none of them spend panel width on an IP. The taskbar
wants that width, and the address is not the thing that changes -- the
state is. An always-visible IP is the conky/ops shape, not a desktop's.

**Its actions are `/bin/netctl`'s, run as a child (2026-10-03).** It
wrote nothing until netd gained a control channel: the lease lives in
`/bin/netd`, so a Renew without one would have been a lie. With the
channel (`net/unetctl.h`, "netd answers on a channel" in kernel-network.md) the
card's switch runs `netctl down|up` and Renew `netctl renew`, as child
processes -- netd answers "accepted" and works for seconds, and a
compositor that waited on a reply would freeze. The once-a-second read
shows the outcome, and the switch shows what was asked for a few
seconds so it does not flick back while netd catches up.

**"Connected" is decided by the ADDRESS, never by the link flag.**
`link_known` is three-valued in `abi/query_abi.h`: 0 means the driver
has no way to ask, which is NOT "down". The e1000 in a default QEMU
guest is exactly that case, so reading the link flag would paint a
disconnected icon on the machine this is most often looked at. An
address is evidence; a flag that may not exist is not.

**Whether a card is still ASKING is netd's to say (2026-10-19).** The
address alone cannot tell "connecting" from "nobody will ever answer",
and a lease file records a REMEMBERED address with no expiry. So netd
publishes each card's phase -- unmanaged, off, no cable, asking, bound,
gone -- and "connecting" is asking with no usable address. It is
PUSHED to a watcher's uchan inbox (`NETCTL_WATCH`, NetworkManager's
`StateChanged`), not answered to a status call: netd blocks for seconds
inside a DHCP exchange, so a compositor asking would either freeze or
time out exactly when the answer matters, and a once-a-second question
would wake netd -- which re-reads `/etc/net.conf` every pass -- for
nothing. It says "asking" BEFORE each exchange starts.

**"Connected" needs a link not known to be down AND an address netd
is not still asking about (2026-10-19).** The address alone said
Connected with the cable pulled -- a card keeps its address -- and right
after the switch went on, before netd had asked the server anything.
A link the driver KNOWS is down reads "Cable unplugged", except for 20
seconds after the switch goes on (a 2.5G card took 8 to renegotiate), when it is renegotiating and reads
"Connecting... Waiting for the link". An address held while netd asks
is shown "(not confirmed)". The switch itself now reaches the hardware
where the driver can (`set_admin`, docs/guides/driver-guide.md -- r8169, aq,
e1000): off powers the PHY down, as Linux's `ip link set down` does, so
on is a real renegotiation of a few seconds rather than a flag flipped
back. NOT on the Realtek USB NICs: a BMCR power-down left the ASUS's
RTL8153 passing no frames until a replug, so there the switch is the
flag and the link stays up (a roadmap item). A link that comes up --
seen down then up, or a card registered afresh -- makes netd ask at
once instead of sitting out its backoff, which is what the tray's
"Asking" counting up had been waiting on.

**Connecting moves for 30 seconds, then stops.** The icon's links draw
in (the change it is waiting for, drawn as it happens); after
`NET_CONNECTING_S` it goes still and the card says "No address, Nobody
answered", while netd keeps asking with backoff. A machine left
unplugged must not animate for ever -- Windows likewise gives up the
"Identifying" state for a still "No internet". A moving tray icon is
`wm_tray.c`'s ability, not the network item's (`tray_set_anim()`):
frames named like any icon, only the item's box redrawn, a still frame
for `desktop.animations = off` -- for the next item that needs one.

**Two clocks, deliberately.** The device is read once a second, which
is the one poll in `wm.c` that is not a generation compare: there is no
netdev generation in the ABI, and the read is a `sys_query_record()`
memcpy out of a live kernel table with no I/O behind it -- not what the
poll convention was defending against (a whole-file disk read for the
desktop's entries). The item's VISIBILITY is on the settings
generation, because `tray_want_shown()` does read a file.

**State is shape, not colour.** A tray icon is blitted TINTED to the
panel's own ink (`wm_tray.c`), so "red for disconnected" is not
available at all -- there is one icon file per state, and the glyph is
a three-node graph rather than a globe because a globe is Windows'
"connected but no internet", a claim nothing here can check.

## Every tray flyout is one card, drawn by a shared kit, and the keyboard floats

The network, volume and brightness flyouts each drew their own square
panel; the 2026-10-03 redesign (mockups N1, V1, B1 on the desktop
canvas) put them on ONE card: a rounded card on the menus' ground, a
header with a round badge saying what the flyout is about, captioned
sections between hairlines, and a footer band with buttons --
`userland/apps/system/toywm/wm_flyout.c`.

**Why a drawing kit and not a widget.** The flyouts are WM overlays,
drawn into the compositor's own scene and hit-tested by the overlay
table; Toykit widgets live in clients. What they share is how a card
LOOKS, so that is what is shared: each flyout keeps its own
`*_geometry()` as the one answer drawing, hit-testing and `gui <name>
--json` ask, built from `wm_flyout_metrics()` so the rhythm matches.
Plasma's applet popups and Windows 11's flyouts are the same shape: one
card language, each applet laying out its own content.

**Why the cards are glass when menus are.** A flyout is a menu-shaped
surface over the desktop; giving it the menus' transparency setting
rather than a fifth one keeps the Transparency page to what people
distinguish. A card casts the hollow shadow on glass and joins the
frosted damage list while open.

**Why the keyboard floats by default.** Windows 11's touch keyboard and
GNOME's both float a panel that can be moved off what is being typed
into; docked full width (as before) covers the bottom of every window
on a small screen. Dock is one click on its bar, both ways. Its
position is not remembered across a restart yet.

## Which tray items are shown is a setting, and `auto` asks the hardware

`userland/apps/system/toywm/brightness_popup.c` used to put a sun in the tray on every
machine, including a QEMU guest whose adapter has no backlight at all,
and the flyout explained itself with the registry's `unavailable`
sentence over a disabled slider. Windows 11 shows the brightness slider
only on a machine with one, and Plasma's Brightness and Colour applet
hides itself the same way.

**Why it was shown anyway, and why that stopped being the answer.** Two
reasons held it. The tree already answers "the hardware is missing" one
way -- the setting is registered regardless and reports a sentence, the
volume item stays with no sound card, and `setting_abi.h` asks every
client to show the sentence rather than silently disable the control --
so a brightness item that vanished would be the one control answering
differently. The second reason was the deciding one and is the one that
was actually load-bearing: **a hidden item cannot be tested.** Every GUI
tool here runs under QEMU, where the backlight never exists, so hiding
would leave the flyout's drawing, geometry, dismissal and mutual
exclusion exercised by nobody.

**What replaced it.** `desktop.tray_<item>`, three-valued: `auto` |
`always` | `never`, defaulting to `auto`, which consults the hardware.
That is Windows 11's Taskbar > System tray icons and Plasma's per-item
panel control, and it dissolves both objections rather than trading one
for the other. The consistency objection goes because the answer is now
a POLICY every tray item resolves the same way, not one control
disagreeing with its neighbours -- `tray_want_shown()` is one function
and a third item needs no new code. The testing objection goes because
`always` outranks the hardware probe: `brightness_test.py` pins it,
keeps every check it had, and adds four that assert the absence under
`auto` and `never`. A user who wants a control pinned regardless
outranks a hardware probe, and so does one who never wants to see it;
that is why three values and not a checkbox.

**Hiding KEEPS THE SLOT.** The obvious implementation is
`tray_unregister()`, and it is wrong: a slot index IS the item's
left-to-right position in the strip, so an item that came back landed
in whatever slot was free and silently reordered its neighbours.
`tray_set_hidden()` leaves the slot allocated and `tray_walk()` skips
it -- which also means the visibility may change at runtime, as it must,
since the setting can move and so can the answer to "is there a
backlight".

**Resolved on the SETTINGS GENERATION, never per frame.**
`tray_want_shown()` is a `sys_setting()` GET whose kernel getter reads
`/etc/desktop.conf`, so calling it every frame is a whole-file disk read
at frame rate -- the exact cost the WM's poll convention exists to avoid.
It hangs off `tray_slider_poll()`'s existing generation compare. The
known gap: a backlight appearing without any setting write would not be
noticed until the next generation bump.

## The brightness floor is 5%, not 0

A backlight duty of zero turns the
panel off. Mute is a volume of zero and comes back with a click; a
persisted brightness of zero comes back on the NEXT BOOT as a black
screen the user cannot see to fix, on a machine whose only recovery is
`config set` typed blind or a reboot that does not help. So the
registry refuses anything under 5, the flyout clamps to the registry's
range, and "screen off" is a separate, unpersisted action that the
roadmap lists.

## The desktop shows its folder and nothing else, and the application database is a separate directory

Until 2026-09-10 `/usr/wm/desktop` did two jobs: it was the list of
installed applications (the Start menu) AND every entry in it was an
icon on the desktop, with `ShowIn=` the only way off. When
`/home/Desktop` arrived the desktop became two lists glued into one
index space, and the maintainer's reading was the right one: two
directories both called "desktop", neither doing what its name said.

**What real systems do.** Linux keeps the application database in
`/usr/share/applications` and the desktop in `~/Desktop`; KDE's Folder
View and GNOME's (now retired) desktop icons show that folder, and
putting an app on the desktop is copying its `.desktop` file there.
Windows is the same shape: the Start menu is built from the Programs
folders, the desktop shows the Desktop folder, and "Pin to" or "Create
shortcut" adds a file. Nobody shows every installed application on
the desktop, and nobody has for twenty years.

**SaunaOS follows.** The database is `/usr/wm/applications`, the desktop
is exactly `/home/user/Desktop`, a `.desktop` file there is a launcher read
by the same parser (`gui_app_read_entry()`), and "Add to desktop" on a
Start menu row writes one. A launcher on the desktop opens through the
registry entry with the same `AppId` so single-instance and remembered
geometry still apply, and falls back to its own `Exec=` so a launcher
outlives an uninstalled entry rather than going dead.

**Seeding once, not syncing.** Five launchers are put on a fresh
desktop so it is not blank, but through the seed writer's `once/`
mode, which copies a file only when it is missing. The `sync/` tree
would put a deleted launcher back on every `make iso` -- the exact
trap CLAUDE.md records for `seed/sync/` -- and a desktop the user
cannot clear is not a desktop. The cost is that a CHANGED default
launcher does not reach an existing image either, which is the right
side to err on for a file the user is expected to own.

**The one thing lost**: `ShowIn=desktop` no longer hides or shows an
icon; it now only governs the desktop menu's Open > submenu. Kept
rather than removed because the parser, the test and the entries all
carry it and the submenu is a real second surface.

## A screensaver is a PROCESS the compositor spawns, and the timeout is what turns it on

**The split.** The compositor owns the idle clock; a saver owns the
pixels and nothing else. `wm_idle.c` counts the ticks since the last
input and spawns a program out of `/bin/wm/savers` when the machine has
been quiet for the configured minutes; the program is an ordinary
fullscreen client with no idea what it is being used for, and running
it by hand is a program that draws stars.

**Why not an overlay.** The on-screen keyboard and both tray flyouts are
overlays inside the compositor, and that was the cheaper option -- no
spawn, no descriptor, no process. It was declined because every new
saver would then be a compositor edit and every saver bug a compositor
bug. That is the argument X11 settled decades ago: the server blanks and
XScreenSaver draws in its own process, explicitly so a saver cannot take
the session down with it. Windows reached the same place from the other
direction, with a `.scr` the shell runs. Wayland moved only the CLOCK
into the compositor and exposes it through `ext-idle-notify-v1`, leaving
the drawing to a client -- which is exactly this arrangement.

**A saver is KILLED, not asked.** `wm_request_close()` lets a client
refuse, and every user-facing close goes through it -- correctly, for a
document with unsaved work. A screensaver is the one window where
refusing must not be possible: the user has touched the keyboard and
wants the machine back, and a saver that could decline would be a way to
lose it.

**No lock screen, deliberately.** SaunaOS has no accounts and no
passwords. A screen that demanded one would stop nobody and would cost a
way back in, which is a worse trade than the protection is worth. If
accounts ever exist, the locker is a separate program from the saver --
that separation is the whole lesson of XScreenSaver's history.

**The timeout is the enable.** Zero minutes means never, so there is no
second boolean that can disagree with it. Windows folds the same state
into its dropdown's "(None)"; the invalid combination simply cannot be
expressed here.

**Only this feature's own settings interrupt a running saver.** Every
setting in the system shares one generation counter, and the first
version stopped the saver on any change at all -- which killed it
whenever anything else was written, including the write that had just
selected it, so choosing a saver and starting it in one breath never
worked. The poll compares the two values it cares about instead. For
the same reason the idle clock is NOT reset by a settings write: a
script polling a setting is not a person at the keyboard.

**The Test button is a spawn, and nothing else.** Windows' Preview by
another name, and it needed no protocol: System Settings runs the
configured saver, and the compositor adopts any client whose SPAWN PATH
is in the savers directory. So a previewed saver is dismissed by input
exactly like one the idle clock started -- and a preview that could not
be dismissed would be a way to lose the machine, which is the failure
this arrangement makes impossible rather than merely unlikely. It also
means running a saver from a shell prompt behaves the same way.

**No pointer over a saver**, and on a machine with a hardware cursor
plane that has to be said rather than simply not drawn: the sprite is
not part of the composited image, so skipping the draw leaves it
exactly where it was. Starting a saver also damages where the pointer
is and asks for a frame, because skipping is not erasing and on a quiet
machine nothing else would repaint that region.

**What is NOT built: turning the backlight off.** A saver darkens
pixels; on a laptop the lamp stays on, which is most of the power. Doing
it properly needs a TRANSIENT display-power control, because
`system.brightness` is a persisted setting -- using it would overwrite
what the user chose and leave a dark screen behind any crash that
skipped the restore. That is DPMS, which is a different thing from
brightness in every system that has both, and it is on `docs/roadmap/roadmap.md`.

## A saver's options are declared by a data file, not registered as settings

**The problem.** Every knob in every saver was a `#define` -- starfield's
star count, matrix's trail length, plasma's cell size. Making them
configurable means answering three separate questions: what options
exist, where the chosen values live, and who draws the controls.

**What other systems do.** Windows answers all three inside the saver: a
`.scr` run with `/c` opens its own configuration dialog and stores the
result wherever it likes, so the shell knows nothing and every saver
carries a settings window. XScreenSaver answers them declaratively: each
hack ships an XML descriptor of its options and `xscreensaver-settings`
GENERATES the dialog from it, with the chosen values becoming command
line arguments. GNOME dropped configurable savers entirely; Plasma's
lock-screen plugins are Windows' model in QML.

**Why XScreenSaver's, here.** SaunaOS already had every ingredient: the
saver list is a DIRECTORY (`choice_dir`), a setting's prose comes from a
data file (`/etc/settings.d`), and the Start menu is built from
`.desktop` files. A declarative descriptor is the shape this project
keeps reaching for, and the reason is always the same -- the thing that
knows is a file, so there is exactly one place to change and no C to
edit in a second component. A saver gains an option by growing a line;
System Settings never learns that any saver exists.

**Why NOT registry settings.** The obvious alternative was to scan the
descriptors at boot and register a `struct setting` per option, which
would have needed no change to System Settings at all. It was declined
on two counts. The registry is a BOOT-TIME list and what a saver offers
depends on which saver is SELECTED, which changes while the settings
page is open -- so the rows would all have to exist at once, and every
saver's options would be visible whether or not it was in use. And the
registry is a fixed-size table with a ceiling the ABI shares (`SETTING_MAX`,
45 of 56 used when this was written); six savers' worth of options would
have exhausted it, and raising a shared ABI constant to hold data that
is not settings is the wrong direction.

**So the settings page SYNTHESISES rows** at indices past the registry's
(`g_saver_base` in `settings.c`). That keeps one code path for layout,
staging, the focus ring and the status line; only the choice list and
the WRITE ask whether a row is an option. The alternative -- a second
kind of slot with its own drawing -- is the shape this app was built to
avoid, since it had one hand-written applet per setting before the
registry existed.

**The values are a file per saver, not arguments.** XScreenSaver passes
the options as argv, which SaunaOS could do (`SPAWN_ARGV` exists). A file
was chosen because a saver is spawned by three different things here --
the idle clock, the Test button, and a person at a shell prompt -- and
only the first two could be taught to build an argv. A saver run by hand
would silently draw its defaults, which is the kind of difference nobody
finds until they are debugging something else.

**The cost, stated: the Test button writes.** A child process reads a
file at startup, so there is no channel for a value that has only been
staged; a Test that skipped the write would preview the options you did
NOT pick. So it commits this saver's own options before spawning, and
says so in the status bar. It is the one place this page writes without
being told to, and the settings above the options still wait for Apply.

**A saver may declare nothing**, which is a state rather than an
absence: `blank` ships with no descriptor at all and the page simply
shows the two settings that select it. Making a descriptor mandatory
would mean shipping a file that says "no options", which is a file that
can go stale.

**What this cost elsewhere: the Test button moved up the page.** It was
the last item on the scrolling page, which was fine while the Screensaver
page held two rows and put it past the bottom edge the moment a saver's
three options were added above it -- unreachable, not merely awkward,
since a scroll view refuses a press outside its viewport. It now sits
directly under the saver chooser, which is where Windows puts Preview
and KDE its lock-screen preview: beside the thing it previews rather than
among the dialog's own verbs, and near enough to the top that no
saver's option list can push it off.

**The obvious fix was tried first and does not work, which is worth
recording because the symptom points somewhere else.** Moving it into
the ROOT layout beside OK/Apply/Cancel -- where an action arguably
belongs, and where CLAUDE.md's "keep the chrome outside the scroll view"
rule seems to send it -- produces a button of zero size. `uapp` runs
`uapp_desc.layout` at startup, on a resize and on a font change and at
no other time, so a root item whose `hidden` tracks the open page is
placed ONCE, while hidden, and never again. It was tried twice, as a
fourth column row (height 0) and as a row shared with the button group
(width 0), and both times the button drew its LABEL and nothing else --
which reads as a rendering bug and sent the first diagnosis after the
column's spare height instead. The rule underneath it: per-page
visibility belongs in the per-page item list, because that is the only
one rebuilt when the page changes.

## The Terminal's preferences are the app's, not the settings registry's

Every other knob in this system is a registered setting: a `struct
setting` in a `kernel/lib/*_config.c`, a row generated into System
Settings, a name `config get` and `usetting_get()` both answer. That
mechanism works and it is the one to reach for. The Terminal's palette,
font size, scrollback depth and cursor shape are deliberately not in it.

**Three reasons, in the order they decided it.**

The first is where the code would have to live. `setting_register()` is
the KERNEL's -- a setting is declared in ring 0 and enumerated over
`SYS_SETTING`. Registering `terminal.scheme` therefore means a
`kernel/lib/terminal_config.c`: ring-0 code describing a ring-3
application's appearance, which is the boundary `kapi.h` and
`userland/` exist to hold. Nothing about a colour scheme needs a
privilege level.

The second is what the registry is FOR. `system.font.size` reflows every
window on the desktop; `desktop.wallpaper` is the machine's. Those are
the system's, and putting them somewhere a person can find them without
knowing which app owns them is the whole value of one registry. A
terminal's palette is the opposite: somebody changing it is changing
that window. Konsole, GNOME Terminal and Windows Terminal all keep
theirs in the application, and none of the three puts a terminal's
colours in the desktop's settings -- which is a fact about where people
look, not about implementation.

The third is that the registry has no type for it. There is no colour
type and no colour widget, and a sixteen-entry palette is not a setting
in any case (see below).

**What was given up, stated plainly.** `config get terminal.scheme`
does not work; `~/.config/terminal.conf` is read with `edit` or `cat`
instead. System Settings shows nothing about the Terminal. A second app
wanting preferences will write its own loader rather than inheriting
one -- `userland/apps/apps/terminal/term_conf.c` is about two hundred lines, and the
point at which that becomes a shared `uprefs` is the point at which
there is a second real caller, which is this project's usual bar and
not a plausible one.

**The file is `etc_config`'s format through `base/uconf.h`,** so it is
not a private format either: `edit ~/.config/terminal.conf` works, the
parser is the kernel's own compiled a second time, and there is no
second set of answers to what a `name=value` document means.

## A colour scheme is a data file, and the file is in ANSI order

Sixteen colours is not sixteen settings. Konsole ships `.colorscheme`
files, GNOME Terminal a list of built-in schemes over a custom palette,
Windows Terminal named JSON objects that a profile references by name --
all three make a scheme a NAMED THING and let you pick one, and none of
them offers a grid of sixteen colour pickers as the primary control.
So `/usr/share/terminal/<name>.scheme`, picked from a list, which is
also the arrangement `/usr/wm/savers/<name>.saver` already uses here and
for the same reason: the thing that knows is a data file, so there is
one place to change and the UI carries no list.

**The permutation is the part worth recording.** A cell in the emulator
holds an `enum vga_color`, which is the IBM VGA ordering -- blue at 1,
red at 4 -- because that is what the shared ANSI parser resolves an
escape sequence to (`kernel/lib/ansi.c`, and the kernel console draws
from the same indices). Every palette anyone publishes is written in
ANSI order, red first. Authoring the files in VGA order would mean
hand-permuting a published palette on the way in, which is a step
nobody can check by looking at the result.

So the file is ANSI-ordered and `term_scheme_load()` permutes through
`ansi_color()` -- the parser's own table, so the two halves of the
system cannot drift into disagreeing about where red is.

**`Foreground=` and `Background=` name a `Color<N>`, and therefore
permute too.** They are indices rather than colours because SGR 39/49
return a CELL to the default pair and a cell holds an index; reading one
as a VGA slot instead put Solarized Dark's foreground on light red. It
rendered, it looked like a colour scheme, and it was the wrong one --
which is why `tools/hostchecks/term_scheme_hostcheck.py` exists and reimplements
the table rather than importing it.

**Changing a scheme remaps the cells already on screen.** A cell has no
"this is the default" bit, so moving the default pair from 7-on-0 to
12-on-8 would leave the whole scrollback drawn in two colours the new
scheme reserves for something else. The foreground and background move
independently, because a coloured `ls` leaves an explicit foreground
over a default background. The imprecision -- a cell that explicitly
asked for the old default colour moves with the rest -- is invisible in
practice, and the only alternative is a wider cell.

## The Terminal's caret does not blink by default

Konsole, GNOME Terminal and Windows Terminal all blink theirs; xterm
and VS Code's terminal do not. It is a genuine split, so the tiebreak
here was made on something this project can measure.

**A blinking caret makes a focused terminal ANIMATE**, and almost
everything this repo uses to judge something drawn is a comparison of
two SETTLED frames (`QMPSession.screenshot()` is settled by default).
A settled frame is two identical consecutive reads -- which a window
repainting twice a second supplies constantly, in either phase. The
comparison then cannot tell a real change from a caret that happened to
be off, and `uterm_test.py`'s tab-switch check failed exactly that way:
it had passed on the three runs before blinking was added and failed on
the next, with tab switching working perfectly.

So `cursor_blink` ships off and is one line in `~/.config/terminal.conf` for
anyone who wants it. The cost of the other choice is not "a slightly
noisier screenshot" -- it is that every frame comparison against a
Terminal becomes unreliable, including ones written later by somebody
who does not know this is why.

**The cadence is the caret's and nothing else's.** The 500 ms tick
exists only to toggle the phase, and `on_tick` returns 0 -- repainting
nothing -- while blinking is off, so the default costs two wake-ups a
second and no frames. That is against the 33 a second this window paid
before its reader threads landed, and it is the reason the tick could be
reintroduced at all.

## A settings category with one page collapses, and that needed a third row kind

**Superseded for System Settings on 2026-09-28** by "System Settings is
cards under a searchable sidebar, and leaving a changed page asks": every
category now keeps its heading, and a lone page sits under it like any
other. `UUI_SIDEBAR_TOP` stays in the widget -- the file chooser's
places list uses it.

System Settings generates its sidebar from the categories the settings
themselves declare, so the taxonomy is data and the widget is generic.
Splitting Appearance -- which had accumulated the wallpaper, the taskbar,
the tray, the week's first column and Diagnostics alongside the actual
look of things -- left several categories holding exactly one page, and a
heading with one child under it is a row that says nothing followed by a
row that says the same thing indented.

Collapsing it is obvious. What is not obvious is what the surviving row
IS. `uui_sidebar` had two kinds and neither fits: an ITEM is indented and
selectable, so the collapsed row reads as a child of whatever heading
precedes it; a HEADING is unindented and INERT, so the one page in the
category cannot be opened. The two properties had been one flag because
nothing had ever needed them apart.

So `UUI_SIDEBAR_TOP` is the third kind -- a heading's weight and indent
with an item's selectability -- and `heading` (how it draws) is now a
separate field from `inert` (whether it can be chosen). This is what
Windows' Settings and GNOME's do with a lone entry, and the split is the
honest shape: a row's appearance and a row's behaviour were never the
same question.

The alternative considered and rejected was for the app to emit the
collapsed row as an ITEM and un-indent it by hand. That puts sidebar
layout in every app that has a sidebar, which is the "make every fix
twice" shape this repo keeps deleting.

## The tray says when somebody else is on this machine, and remoteness is derived

A machine reachable over the network gives its owner no way to see that
somebody is acting on it. KDE's krfb raises a tray indicator for as long
as a remote party is connected, every Wayland screen-share portal does
the same, and Windows shows a session notification -- because the one
thing the owner must never have to guess is whether they are alone on
their own machine. `desktop.tray.remote` = `auto` therefore means "while
a session is open", which is this item's version of the tray's
ask-the-hardware rule.

**REMOTENESS IS DERIVED, NOT DECLARED.** A session is remote when the
process that CREATED it was serving a connection --
`scheduler_make_session_leader()` is the one place a session is born, and
it asks whether the parent holds a connected socket. telnetd is handed
its connection by inetd and then spawns a shell with `SPAWN_SETSID`; a
GUI Terminal makes the same spawn holding no socket and is not remote.
Nothing in ring 3 is trusted to say so, and the peer travels with the
session, so every later record carries the address without anybody
passing it down.

The obvious version of that check asked fd 0 and found a PTY: telnetd
dup2s the pty onto 0/1/2 around the spawn so the child inherits them,
and keeps its socket on a descriptor of its own. The question worth
asking is not "what is this process reading" but "is it serving a
connection", which is every descriptor.

**A SEPARATE RING, NOT THE KLOG.** The kernel log is 16 KiB shared with
the kernel's own output, and a flash writes hundreds of transfer lines:
the evidence would destroy the evidence beside it, which is the failure
CLAUDE.md already records as a probe outrunning its log. `QUERY_REMOTELOG`
is its own 128-record ring, numbered like `QUERY_CONNLOG` so a reader
knows both what is new and how many it missed.

**TWO OF THE FOUR SOURCES ARE RING 3's, AND THAT IS WHY THERE IS A
SYSCALL.** The kernel sees sessions opening and closing and every program
a remote session spawns (`spawn_from_fs()` is the one funnel, which is
auditd's execve shape). What it cannot see is the command LINE -- `cd` and
`config set` spawn nothing at all -- and which file a transfer moved,
which only tftpd knows. `SYS_REMOTE_LOG` is that door, and **the kernel
decides whether to keep the record**: it is kept when the caller's
session is remote, with the SESSION's peer stamped on it rather than the
caller's claim, or when the caller names a peer it is serving (a
service, like tftpd). Anything else is dropped -- and still returns 0,
because a shell must not behave differently for being watched.

The alternatives were checked rather than assumed. `applog` is the right
shape (tagged by the kernel, follow-able by `seq`) but a process can only
get a log descriptor through `SPAWN_FD_LOG` on **stdout at spawn time**,
and both of these have their stdout bound elsewhere -- a pty and a
socket. `SYS_DIAG` is a relay to a ring-3 provider with one in-flight
slot, not a sink.

## Image Viewer decodes one image at a time, and a request during a decode is remembered rather than run

Moving the decode off the paint loop is not the decision -- a 280 ms
freeze per image made that one for itself, and no viewer anywhere
decodes on its UI thread. The decision is what happens when a second
request arrives while the first is still going, which it does constantly:
arrowing down a folder fires one per row.

Three answers were available. Refuse the new request until the old one
lands, which makes the list feel stuck for as long as the decode takes.
Run them concurrently, which is N decoders competing for one CPU to
produce N-1 pictures nobody will look at, and needs a rule for which
result wins anyway. Or run one and REMEMBER the latest thing asked for,
which is what this does.

The cost is honest and small: at most one already-started decode
finishes and is thrown away, so arrowing quickly through ten files
decodes two of them. The alternative that looks cheaper -- cancelling
the in-flight decode -- needs a cancellation point inside the codec,
which means the codec learning about threads, and buys back one decode.

What this leaves is the property a test can hold on to: the app reports
how many frames it painted while a decode was in flight. A synchronous
decode paints none, which is why that number is the check
(`tools/tests/gui/imgview_test.py`) rather than a screenshot of the transient.

## Thumbnails have no rate, and their cache file is NAMED after the source

The File Manager decoded a couple of thumbnails per 500 ms tick, which
is four a second whatever the pictures cost. For a folder of
photographs that is the right order of magnitude by accident; for
`/usr/share/icons` -- 53 files, 25 KB, microseconds of real work -- it
meant thirteen seconds of cells filling in two at a time. A batch size
is a rate limit written as a constant, and the thing being limited was
never the bottleneck.

So there is no batch size now: a detached worker decodes one at a time
and posts each result back, and the queue drains as fast as the decoding
does. That is Nautilus's shape and Dolphin's -- neither runs on the UI
thread, and neither has a number to tune. Measured at 24 a second on TCG
for that directory, against a ceiling of 4.

The second half is the disk cache, and its one real decision is the
NAME. The freedesktop standard hashes the URI (MD5) and then has to
store `Thumb::URI` inside the PNG, because a hashed name cannot say what
it stood for and a collision shows the wrong picture. QOI has nowhere to
put that string, so copying the scheme would have meant either a second
file per entry or a format change. Writing the source path with `/` as
`%` gives the property the URI field exists to restore: the name IS the
answer, `ls` is the debugger, and two sources cannot collide. It costs a
bound -- a name longer than `sys_dirent`'s 64 bytes gets no cache file
and is thumbnailed in memory, which is the case a hash would have
handled.

Staleness is then "STRICTLY NEWER than its source", make's rule, rather
than a recorded mtime -- again because there is nowhere to record one.
Strictly, because mtimes are whole seconds: a source rewritten in the
second its entry was written would tie, and "not older" served the old
picture (thumbcache_test caught it, 2026-10-01). Git's index has the
same race ("racy git") and answers it the same way, by distrusting a
same-second entry; the cost is one extra decode. It is
worth more than the metadata version: a rewritten file overwrites its
own entry instead of adding one, so the directory is bounded by how many
distinct pictures have been looked at and not by how often they change.
Eviction is by age, oldest first, and that is an approximation stated
plainly: a cache HIT does not rewrite its file, so age is not use.
Recording a use would mean a disk write on every hit, which is the cost
the cache exists to avoid.

## Notepad asks before throwing a document away, and CLOSING is not what it asks about

The obvious reading of "ask before closing" is an `on_close` handler,
and that is half the feature. The event worth confirming is not the
window going away -- it is the text going away, and File > New, File >
Open and picking a Recent file all do that just as completely as Alt+F4
does. Windows Notepad, gedit and Kate all ask on all of them.

So every one of those goes through one `confirm_discard()`, which either
runs the action at once (the document is clean) or parks it behind the
dialog. Three buttons, Qt's `QMessageBox::Save|Discard|Cancel` and every
editor's: Save, Don't Save, Cancel.

**The parking is the part that is not obvious.** The answer arrives
frames later through the widget router, so the action cannot be a return
value -- and Save on an UNTITLED document opens the file chooser, which
is a second wait stacked on the first. A close then completes only once
the bytes are actually on disk, and a cancelled chooser cancels the
close: quitting there would throw away exactly the text the dialog was
put up to protect.

The one that reads backwards until you hit it: **Don't Save must not
clear the dirty flag.** The actions that replace the document set it
themselves. The one that does not is Open, whose chooser can still be
cancelled -- and clearing the flag there leaves an edited document
marked clean, so nothing ever asks about it again.

## The Start menu is two columns with the search at the foot, and the power actions are not behind a folder

**Partly superseded (2026-10-01)** by "The Start menu is Kickoff's whole
shape", below: the search moved to a header and the power actions to a
labelled footer. What this entry says about two panes still holds; its
"no All folder, nothing scrolls" had already stopped being true.

The menu was one flat column: every app that showed in it, then the
three system actions. That is Windows 95's shape, and it scales exactly
as well -- nineteen entries made it 22 rows tall, alphabetical within
three groups nothing on screen named.

**What real systems do.** KDE's Kickoff is two panes -- a category
sidebar and the selected category's apps -- with a search field, and
XFCE's Whisker is the same with the field placeable at the bottom. KDE's
older Kicker made each category a row that flies out to the right, the
Win95 shape. Windows 7 put search at the FOOT with categories as folders
that expand in place; Windows 11 dropped folders for a pinned grid and
an "All apps" list; GNOME went to a full-screen grid. The two-pane form
is the one that stays legible as the list grows without needing a whole
screen, so SaunaOS follows Kickoff, with Windows 7's bottom-anchored
search because the field then sits directly above the Start button that
opened the menu.

**The power actions stay in the sidebar's foot rather than in a folder.**
Kickoff files them under a "Leave" tab, which makes shutting down two
clicks and a decision about which tab; Windows 7 keeps them in the
footer, one click from open. Mixing "select" rows and "act" rows in one
column is the cost, paid with a divider between them -- and the win is
that `Exit to shell` is exactly as reachable as it was before folders
existed, which also kept every tool that clicks it working.

**There is no "All" folder, and nothing scrolls.** An All folder would
be as tall as the old flat menu, which defeats the point, and a fixed
pane sized for it would leave two thirds of the popup empty for every
other folder. The search field is what answers "show me everything" --
it spans every folder, and it also matches the system actions, so
typing "shut" finds Shutdown the way it does on both KDE and Windows.
The pane is therefore as tall as the BIGGEST folder and a folder that
outgrows the screen is a real limit; a scroll region here would need a
wheel op on the overlay table and an offset in every one of the draw,
hit-test, keyboard and JSON paths, which is not worth buying before
something needs it.

**The keyboard reaches the menu through a new `key` op on the overlay
table** (`userland/apps/system/toywm/wm_overlay.h`), not through a special case in
`wm.c`. Overlays already shared draw/click/hover/press that way, and
typing was the fourth verb an overlay could not have. It is offered in
modality order like a click, and an overlay consumes only what it acts
on -- a key held with Ctrl/Alt/Super falls through -- because the
alternative is a global shortcut that silently stops working whenever a
popup is open. The context menu can take its keyboard the same way now
(`uui_menubar_key()` exists and has never been routed); that is left
undone rather than guessed at.

**Categories became freedesktop's names, single-valued.** `system | apps
| demos` described where the BINARIES live, not what the apps are, and
"apps" held eleven of nineteen. `Categories=` in a real `.desktop` file
is a semicolon-separated list and an app may appear in several menus;
that is deliberately not copied yet, because it buys nothing until
something genuinely belongs in two folders and it costs a variable-length
list in a fixed-size registry. An unknown key becomes its own folder
labelled with the key verbatim: the failure directions are asymmetric,
and an app nobody can find is far worse than an oddly-named folder.

## Favourites and Recent are one file keyed by AppId, and Recent is a sequence number rather than a clock

The Start menu grew folders before it had any notion of what a person
actually uses, so every app was equally far away. Kickoff opens on
Favorites and keeps Recent beside it; Windows 11's whole Start is those
two lists over a search box. SaunaOS follows, with the folders it already
had underneath.

**One file, `~/.config/start-menu.conf`, holding both.** A pin is a
preference and a launch count is variable state, which the FHS would
split between `/etc` and `/var`. They are kept together because they are
read together, once, by one reader at startup -- and because a menu
whose favourites and history disagreed about which apps exist would be
worse than either living in the tidier directory.
`/etc/desktop.conf` is the precedent: the desktop's own state, in its
own file, beside the settings rather than inside them. The settings
registry was considered and rejected for the counter specifically: a
value that changes on every launch is not a preference, and writing it
through the settings path would put it in front of System Settings as
something to edit.

**Keyed by AppId.** A name can be edited and a row moves on every
reload -- the registry re-sorts by `(category, name)` each time -- so
both are the wrong handle for something persisted. `AppId` is the
`.desktop` entry's own stable identifier, already what the window
protocol matches a client on. The desktop's icon positions are keyed by
Name and pay exactly this price: rename an app and its position is lost.

**Recent is ordered by a SEQUENCE NUMBER, not a timestamp.** "Recent"
needs an ORDER and nothing else, and an order is all a counter gives:
each launch takes the next number, so the newest is the largest. That
works on a machine with no RTC, before NTP has run, and across a
timezone change -- none of which a wall clock survives, and this desktop
has all three. The count is kept beside it because a "frequently used"
view would need it and nothing else would have to change.

**The list is a folder, not a grid or a tab.** Kickoff makes Favorites a
TAB and Windows 11 a pinned grid, both of which need a second layout;
here they are two more rows in a sidebar that already existed, showing
their apps in the column that already existed. What that costs is the
distinction between "pinned" and "a category" being only the icon and
the position -- and what it buys is that pinning changed no layout code
at all.

## A pinned app is a toggle with two names, and the Start menu stays up under it

`Pin to Start` becomes `Unpin from Start` on an app that is already
pinned, rather than a row with a tick beside it. A ticked "Pinned" makes
the reader work out what clicking would do; the verb says it. Windows
and KDE both word it this way.

The menu is NOT dismissed by it, which is the opposite of what a launch
does. Pinning changes what the menu SHOWS -- the sidebar gains a
Favourites folder on the next frame -- and closing the menu would hide
the only feedback the action has. That is the same rule the desktop's
own context menu follows for a non-launching verb, and it is why
`ctx_toggle_pin()` damages the menu instead of closing it.

## The description is elided AND tooltipped, because those answer different questions

A `Comment=` longer than the menu is wide was silently cut: the strip
stopped mid-sentence and looked like a shorter, complete one.
`ugfx_draw_string_clipped()` has always RETURNED whether it cut, with a
comment telling callers to "shorten, ellipsise", and two places in the
tree already did -- the desktop's icon captions and `uui_label`'s last
wrapped line. The strip was simply the odd one out, and the fix is
`ugfx_draw_string_elided()` in the toolkit: its third caller is what
earns it a place there rather than a third copy.

**The mark is `..`, not an ellipsis character.** The atlas is ASCII +
Latin-1 (`kernel/drivers/font_ttf.c`), so U+2026 drew as nothing when
this was written -- an elided line would be indistinguishable from a
complete one, which is the exact failure being fixed. Since UTF-8 step 1
the glyph cache can draw it, but a face without one draws a box, and
`..` reads the same in every face, so it stayed. The desktop's captions
worked this out first; it is now written once where every caller can
reach it.

**And eliding does not answer "what does it say".** So the panel grew a
tooltip: hover a row, wait, read the whole thing. Four options were
weighed -- eliding alone, shortening the shipped descriptions to fit,
a permanently two-line strip, and widening the menu to its longest
description. The last two make every user pay, in height or width, for
one wordy entry; the second is worth doing anyway but cannot help an
entry we did not ship.

**Always on hover, not only when truncated.** Explorer shows a tooltip
only for text it had to cut, which is the tidier rule and the wrong one
here: the description is the only place an app says what it IS, and it
is worth reading whether or not it fit.

**It takes no input at all** -- no grab, no hit region, and a click op
that always returns 0. A tooltip that consumed the click the person was
about to make is how this goes wrong everywhere, and the check for it is
in `start_menu_test.py`: clicking a row the tooltip covers must still
launch that row.

**Why the panel needs its own rather than `uui_toolbar`'s.** That one is
right for a ring-3 app: the widget rides the app's tick and opens a
popup SURFACE the compositor places. The panel draws its overlays
straight into the compositor's buffer and has neither a widget tree nor
surfaces, so what carries over is the RULES -- the delay constant, the
no-grab rule, re-arming on a move -- and not the code.

## A tray icon answers a hover and a press, and nothing latches

Every tray item fills with a rounded `uui_state_bg(bar,
UUI_STATE_HOVER)` while the pointer rests on it and
`UUI_STATE_PRESSED` while the left button is held on it -- Windows 11's
and Plasma's rule, and the one the strip's window buttons follow.

**It was press-only until 2026-09-29**, the macOS menu-bar rule, at the
maintainer's request -- argued at the time on the tray being a strip
the pointer passes THROUGH. The maintainer reversed it with the taskbar
redesign: once every other control on the strip lights on hover, a tray
that alone does not reads as dead rather than as quiet.

**Nothing latches, and that cost a decision.** Lighting the item while
its popup is open is the more informative behaviour and is what Windows
11 does. It was dropped because it makes the fill mean two things --
"your press landed" and "this flyout is the open one" -- and the second
is already said by the flyout itself being on screen, anchored to that
item. The check for it is the last pair in `tray_press_test.py`: the
calendar open, the pointer gone, the clock back at rest.

**Where it lives, and why not in each popup.** `wm_tray.c` owns the
hovered and pressed ids and applies them inside the single right-to-left
walk that draws the strip, so the clock, the flyout items, the
on-screen keyboard and anything registered later all get it with no
code of their own. The alternative -- each popup marking its own item --
is six call sites to keep in step and a seventh to forget, which is the
failure `wm_overlay.h`'s registry exists to prevent.

**And the fill is a shape, not a band.** It spans the strip's button
box (`btn_y`/`btn_h` from `taskbar_geom()`) with the buttons' corner
radius, so a tray item lights exactly as a window button does; a
full-height block reads as a section of the bar rather than as a
control. The rasteriser is `uui_fill_round_rect()`.

## The taskbar's layout is four independent settings over one layout function, and a floating panel deflates rather than the band moving

`desktop.taskbar.buttons` is `labelled` | `icons`, `desktop.taskbar.align`
and `desktop.start.position` are `left` | `center`, `desktop.taskbar.float`
is `off` | `on`, and `desktop.taskbar.theme` is `dark` | `light`. The
maintainer chose from three mockups -- labelled buttons (Windows 10 /
Plasma's labelled task manager), centred icons (Windows 11), a floating
panel (Plasma 6) -- with the first as the default.

**Independent settings, not a list of styles.** It shipped as one enum,
`taskbar_style` = classic | centered | floating, and every request after
it was a combination the enum could not name: floating WITH icons, icons
on the LEFT, Start in the corner beside centred icons. The maintainer
asked for the controls to be separate, which is Plasma's own shape --
"icons only" is a task-manager option, floating a panel property, the
launcher a widget placed anywhere. Windows 11 exposes only alignment,
and moves Start with the icons; that is one of the combinations here.
Every combination is valid, including a centred Start over left-aligned
buttons, which sits alone in the middle with the buttons clear of it.

**A layout is measurements, not a second taskbar.** One
`taskbar_layout()` places the buttons for every combination and one
`draw_taskbar()` draws them (branching
once per indicator: an underline, a pill, a tinted frame), and both ask
`taskbar_geom()` for the panel and button rects. The obvious shape --
a draw-and-hit-test pair per look -- is several copies of the thing
`wm_taskbar.h` exists to keep single: the strip once ran off the screen
because three walks of the window list disagreed.

**The band never changes with the panel's shape.** `taskbar_h` is the
bar plus `TASKBAR_FLOAT_GAP` while the panel floats, and a floating
panel DEFLATES to fill that band while any window is maximized -- the
case where a gap would be a strip of wallpaper between a window and
the bar. Plasma 6 does the same. The alternative, reserving only the
panel and growing the work area when it floats, would re-lay every
maximized window each time one was maximized, which is the moment it
matters least.

**Hit-test against the band, draw inside the panel.** The gap under a
floating panel is the strip's, not the desktop's, and the screen's
bottom edge hits the button above it -- a click thrown at the edge
should land, which is why Windows and KDE both do it. The Start button
owns the screen's corner whenever it is leftmost.

**The theme is the strip's own**, not the window theme's: Windows and
KDE both let the panel be dark over light windows, and this desktop's
strip was already dark over light chrome. The accent follows utheme's,
lightened on the dark strip so a three-pixel indicator still reads; the
hover tint is `uui_state_bg()`, as every control's is.

**The strip lists in OPEN order.** `windows[]` is z-order and a click
raises, so listing by index moved a button to the end of the strip every
time it was clicked -- which Windows and KDE never do. `struct
window.open_seq`, stamped where a window is created, is the order.

**Not built: Windows 11's grouped network-and-volume button.** The
centred mockup showed the two as one target; this desktop has one
flyout per tray item and no combined Quick Settings panel to open, so
the tray stays per-item in every layout (`docs/roadmap/roadmap.md`).

## Taskbar peek is content thumbnails, rescaled on present, held by open order

Resting on a taskbar button shows a card of the window (Windows 11's
preview, Plasma's task tooltip): `desktop.taskbar.peek` = `off` |
`preview` (default) | `highlight`, the last dimming the desktop under the
window while the pointer is on its entry (Plasma's "Highlight windows",
Windows' Aero Peek). The maintainer chose Windows' card shape -- title,
close, thumbnail -- from mockups over Plasma's thumbnail-then-title,
because the close button is the action a preview is most often used for.

**Content, not chrome.** The thumbnail is the client's buffer, not the
framed window `wm_anim.c` snapshots for its ghosts: a title bar scaled
to a fifth is a stripe of unreadable text, and the card has its own
title row.

**Box-averaged once, not scaled per frame.** `uimg_scale()` reads every
source pixel, which is what keeps a thumbnail legible; the nearest-
neighbour blit the animations use is per-frame cheap and turns text to
noise. So the scaled copy is CACHED, marked stale by the client's
present, and rescaled at most every 200 ms -- a game presenting at
60 Hz costs five rescales a second while its card is up, and nothing
while it is not.

**Held by `open_seq`, never by index.** The card outlives clicks and
raises, both of which reorder `windows[]`.

**Highlight redraws the window rather than masking around it.** The
scene is drawn with the lifted window skipped, dimmed, and the window
drawn once more on top through the same `draw_one_window()` -- so the
dim and the lift obey the frame's damage clip like everything else,
and a minimized window can be lifted where it would be.

**A client buffer's alpha byte is zero, and the scaler now knows an
opaque image when it sees one.** `uimg_scale()` weighted colour by
alpha, so a `0x00RRGGBB` window scaled to black; `has_alpha == 0` --
already defined as "every pixel is opaque" -- now reads alpha as 255.
Decoded images carry 255 there anyway, so their results are unchanged
(`uimg_hostcheck.py`, `uimg_codec_hostcheck.py`).

## Taskbar buttons drag to reorder, live, and a drop commits a rank

A press on a taskbar button arms it; a release on it activates the
window, as Windows does -- the press no longer acts, because a press
that acts cannot become a drag. Moving 4px first (Windows'
`SM_CXDRAG`) starts one: the button follows the pointer and the others
glide aside to open the slot it would land in, the maintainer's choice
from mockups (Windows 11 and Plasma 6 both do this; the alternative,
an insertion marker with nothing moving, is a tab bar's). A file
dragged across windows (`wm_dnd`) resting half a second on a button
brings that window forward, which is the other half of dragging onto
a taskbar in both desktops.

**The live row is the layout's, not the renderer's.** `apply_drag()`
runs inside `taskbar_layout()`, so what is drawn, what `gui taskbar`
reports and what the drop commits are one answer -- the rule the
layout function exists for.

**Order is `task_rank`, identity is `open_seq`.** Two fields, because
they answer different questions: peek and the glide follow a window
across reorders by `open_seq`, and the strip sorts by `task_rank`. A
drop re-ranks every listed window from the same counter new windows
draw from, so ranks stay unique and a window opened later still lands
at the end.

**The order lasts the session.** Windows keeps a taskbar order only for
pinned apps, and SaunaOS has no pinned taskbar apps; remembering an
unpinned app's slot across restarts would be inventing the half of
pinning that is not visible. When pinning exists, its order is the one
to persist.

**The glide is time, not frames**: `utween_retarget()` per button keyed
by `open_seq`, 150 ms, so a slot that changes again mid-glide continues
from where the button is. `desktop.animations` off makes every move a
jump.

## The mixer's per-application sliders are keyed by application NAME, and the daemon publishes who is playing in its beacon

The tray flyout had one slider because `soundd` mixed every client at
one gain. Making it per-stream needed two things the system did not
have: something stable to key a remembered volume on, and a way for the
panel to know what is playing.

**A stream's identity is its application's name, not its pid.** A
client's ring is called `snd.<pid>`, which means nothing next boot, so
a volume keyed on it could never be remembered -- and a mixer whose
settings evaporate is one nobody uses twice. The client writes its own
process name into the control page before the daemon may look at the
ring (`SND_APP_MAX`, and deliberately `PROC_NAME_MAX` rather than a
size of this ABI's own). PulseAudio keys `application.name` and the
Windows Volume Mixer keys the executable; neither keys a process id,
for this reason. The cost is honest and visible: two copies of one
program share a slider, and an unnamed client gets none -- it is shown
by pid and mixed at full gain, because `""` is every unnamed client's
key and one slider moving several programs is worse than no slider.

**The gains are a CONFIG FILE, not settings.** The registry is a fixed
catalogue of build-time knobs, each of which renders a System Settings
row; these keys appear one per program ever played, and could not be
registered at runtime even if a row each were wanted. `/etc/sound.conf`
is its own file rather than keys in `/etc/saunaos.conf` for the same
reason -- an arbitrary program's name does not belong in the system's
own config. Both sides use the shared parser (`uconf_*` in ring 3),
which is what stops the panel and the daemon disagreeing about what the
file says.

**The panel reads the roster out of the daemon's BEACON.** That object
already existed as the "a daemon is running" rendezvous and carried
nothing; it now carries who is being mixed and at what gain. The
alternative was for the panel to open each client's own ring to read
its name, which would make the shell a reader of every application's
audio buffer for the sake of a label. The daemon is the only writer,
the page is mapped read-only, and a torn read is tolerated rather than
locked out -- a generation counter bumped either side of the rewrite,
and a reader that catches the middle looks again. A slider drawn one
frame late is not worth a lock in a page a dying daemon can leave
behind.

**The taper is the CARDS', not `usnd`'s.** A digital gain could have
been linear in amplitude, which is what `usnd_set_volume()` still does,
but the per-app slider sits in the same panel as the master and two
sliders that differ at the same position is a bug a user reports as
"the volume is wrong". Both are 40 dB, linear in dB, so 25% is 30 dB
down on either. That leaves `usnd`'s own knob as the outlier, which is
the open "one volume taper for every card" roadmap item rather than
something this change fixed.

## System Settings follows changes made elsewhere, except on a page with edits pending

A setting can change while System Settings is open: the tray toggles
one, `config set` writes one, another program applies its own. Settings
used to read the registry at startup and after its own Apply only, so an
open page went on showing a value that had changed underneath it. A test
found it (the Effects page kept offering the old effect's options), and
a person would too.

**What real systems do.** GNOME Settings applies every change at once,
so it simply mirrors dconf's change notifications. KDE's System Settings
stages edits behind Apply, like this one, and reloads a module when
`KConfigWatcher` reports its file changed. The classic Windows control
panels mostly do not follow outside changes at all.

**What SaunaOS does.** KDE's shape, since this window stages. Twice a
second it compares the settings registry's generation -- one cheap call,
the same one the WM uses -- and when it has moved it re-reads the
registry and redraws the open page. **A page with edits pending is left
alone**: rebuilding it would throw the user's staged values away, so it
is marked stale and refreshed as soon as those edits are applied or
cancelled. The same holds while an options dialog is open over it.

## System Settings is cards under a searchable sidebar, and leaving a changed page asks

Rebuilt 2026-09-28, from mockups the maintainer chose between. The page
had been a column of bold captions, grey descriptions and bare controls,
with every choice suffixed "(current)", square radio markers, OK / Apply /
Cancel bottom-left and a status bar repeating the page's name; the
sidebar was a flat list whose categories showed only as rules.

**What real systems do.** Windows 11 Settings, GNOME Settings (libadwaita
boxed lists) and KDE Plasma 6 (FormCard) all draw a setting as a ROW: its
name and a line of description on the left, its control on the right, a
toggle for anything on/off, and search at the top of the navigation.
Windows, GNOME and macOS apply every change at once; KDE's System
Settings STAGES behind Apply, with Defaults and Reset beside it, and asks
Apply / Discard / Cancel when you leave a module with changes.

**What SaunaOS does.** The row look of all four, and KDE's model for
changes, which this app already had (the decision above on following
outside changes depends on it). Concretely:

- each setting is a `uui_setting_row` card, and its control is picked
  from what its values ARE -- a switch for an on/off pair, a segmented
  control for a few short names, a list inside the card for a few long
  ones, a dropdown for many -- rather than from a count alone;
- the footer counts what is staged ("2 changes not applied") and holds
  Reset and Apply, live only while something is staged; OK and Cancel
  went, because closing the window is the cancel and leaving asks;
- leaving a page, or closing the window, with a change asks Apply /
  Discard / Cancel. The old rule discarded silently with a status line,
  which is how a user learns not to trust the app;
- the sidebar is a heading per category with its pages under it, and a
  search box above it filters by page name, category, and each setting's
  label, description and choice names -- the words a person searches by;
- one focus ring covers the window: search, sidebar, the page's controls,
  Reset, Apply; Tab scrolls the page to the card it focused.

**Rejected.** Instant apply, which would reverse the staging this app
and its outside-change handling are built on, and needs a revert timer
for the settings that can lose the screen (resolution) -- KDE's model is
the one that is safe without one. A home page of category tiles (Windows
11, GNOME) was offered and not chosen; search in the sidebar answers the
same question without a second navigation level.

## Image Viewer is a filmstrip over a stage tinted by the picture, and its thumbnails are the File Manager's

The viewer was a filename list beside the picture. It is now Windows
Photos' and Gwenview's shape, chosen from mockups (2026-10-01): a
toolbar over a stage, the folder's thumbnails along a filmstrip below
it, a status bar with the zoom. Three things in it are decisions rather
than layout.

**The thumbnails are the File Manager's cache, moved into
`media/uthumb.h`.** The File Manager already had a lookup that never
decodes on the draw path, one worker thread for the process's life and a
copy on disk under `~/.cache/thumbnails`. A second implementation in
the viewer would have been a second cache for the same files, filling
the disk twice and disagreeing about staleness. So the cache moved
verbatim and both apps adapt it: a `wake` callback stands in for each
app's own post, and a `stored` hook lets the File Manager claim the
filesystem generation its own cache write moved. The viewer is the
second real caller the toolkit's rule asks for. The strip itself is a
widget, `uui_thumbstrip`, that owns no pictures and asks a callback per
cell, so it is not tied to that cache either.

**The stage is tinted from the picture**, YouTube's "ambient mode": a
radial ground from the picture's darkened average to a deep shade of
its darkest quarter, a dark strip of the same, and a faint wash on the
chrome. It is computed from a 16x9 sample when a decode lands and
cached as a bitmap per stage size, so a frame costs a blit. The
alternative, a fixed dark grey, is what every viewer does and what made
this one read as unfinished. The chrome wash is kept faint on purpose:
dark text has to keep its contrast.

**The wheel zooms, about the pointer**, as Windows Photos does by
default. Gwenview steps through the folder on the wheel instead; here
Left/Right and the strip already do that, and zoom had no gesture of its
own. Above 100% only the visible part of the source is magnified,
nearest neighbour, straight from the decoded image (`uui_image`'s zoom),
so a 1600% view is never a copy 256 times the picture's size; below
100% the cached bilinear scale serves. Rotation is on screen only, an
exact quarter-turn copy (`uimg_rotate()`); writing it back to the file
would mean re-encoding a JPEG, which loses quality for a viewer's
convenience.

## The File Manager is colour-coded by what things do and what folders hold

Chosen from mockups (2026-10-01) over a navy places pane and a
wallpaper-tinted chrome: the chrome is the viewer's neutral grey, the
command bar's icons are coloured by what each command does, the places
are coloured tiles, a drive's usage bar is coloured by what the drive
is, the breadcrumb is chips with the current folder in the accent, and
a folder's icon says what it holds.

**The action colours are theme ROLES, not RGB in the app**
(`utheme_action()`). Two apps -- the Image Viewer and the File Manager --
colour the same kinds of command, and docs/gui-guidelines.md's rule is
a role once a second caller needs a colour. Named by what the command
does (navigate, view, create, edit, danger, arrange, media) rather than
by hue, so a dark theme or an accent picker can move them, and delete
is red in every app that has one. A static toolbar table cannot call
the theme, so `tint` holds the role number and the toolbar resolves it
when it draws.

**A folder's kind comes from its NAME** (`ufiletype_icon()`), the way
Plasma's folder-music and Explorer's special folders key on well-known
names: music, pictures and wallpapers, documents, fonts, sounds, icons,
cursors, terminal, services, hwdata, soundfonts, home. Reading a
folder's contents to guess would be I/O on the draw path, which
ufiletype already refuses for files. The table lives in the shared
lookup, so the file chooser shows the same folders the same way.

**The chrome is the Image Viewer's neutral grey (`UTHEME_CHROME`)**, the
places pane a lighter step of it and the pane of files white, where the
colour that matters is the icons'. It began as a light wash of the
accent, and beside the viewer that read as blue-grey against grey: two
apps of one design language with two chrome colours. The colour lives
in the command bar's icons, not in the bars.

## New and redesigned apps share one design language, and the Image Viewer is its reference

The maintainer adopted the redesigned Image Viewer's look (2026-10-01)
as the look for future and redesigned apps. It is written as a section
of docs/gui-guidelines.md rather than left implicit in two apps. The
second example, the File Manager, showed that the look was being
re-derived per app: its colours started as RGB in the app until the
action roles moved into the theme.

**One language, not per-app styling**, because what made the two apps
read as modern was shared structure, not ornament: quiet grey chrome, a
command bar coloured by what commands do, a soft accent selection,
rounded shapes, colour that carries meaning, and full screen with
floating controls. Windows 11 (Photos, Explorer) and KDE (Gwenview,
Dolphin) each get their consistency the same way, from one set of
system-wide rules. **It is a reference app, not a framework**: pieces
become `userland/libs/ui/` widgets when a second app needs them, as
`uui_thumbstrip` did, and a redesign is still mocked up before it is
coded.

## The File Manager's side column is one navigation tree, and every volume is a root of it

Chosen from mockups (2026-10-01) over Dolphin's collapsible sections
and Thunar's Places/Folders switch. The left pane is ONE `uui_tree`
(`userland/apps/apps/files/fm_tree.c`): the places, a "This computer" heading, then
each mounted volume with its free space as a note and a small meter,
whose folders open beneath it. This is Windows 11 Explorer's navigation
pane. The pane before it stacked the places list over a separate folder
tree, which left the tree about a dozen rows and showed `/` as one
more folder under the volumes that already named it.

**A volume's mount point is not a folder of its parent's.** /boot is
the Boot volume's root, so it is left out of System's children (as
Explorer leaves D: out of C:). Without that, the same directory shows
twice, open in one place and closed in the other. Collapsing a branch
closes only paths on the same volume, so folding System leaves Boot
open.

**`uui_places` is not drawn in the File Manager; it is the tree's
source.** It still reads the mounts (QUERY_FSINFO) and still draws the
file chooser's side column. Its colour rule and a one-line note
(`uui_places_bar_colour()`, `uui_places_short_note()`) are what the
tree's volume rows show, so the two cannot disagree about a disk.

**The folder-tree toggle keeps its meaning**: off, the volumes are plain
rows and nothing opens; on, they are lazy parents. The widget gained a
`UUI_TREE_HEADER` kind (a caption that selection, the arrow keys, hover
and drops all step over), a note and meter per node, and
`UUI_SEL_ROUNDED`. Meters are all or none: if one volume's name and
note leave no room for its bar, no volume shows one. Chevrons replaced
the filled triangles in every tree, so Help and Device Manager match.

**The keyboard reaches the tree on Ctrl+Shift+E** (2026-11-04),
Explorer's key for its navigation pane -- not through a Tab focus ring
as `docs/gui-guidelines.md` "Keyboard: focus" describes, because Tab is
the commander's pane swap and F6 its Move, and both are older than the
tree. The tree's own arrow keys move there, Enter opens the row, and
Esc, Tab or a click elsewhere hands the keyboard back to the listing;
its accent edge shows which has it. The command bar and breadcrumb are
not reachable yet (`docs/roadmap/roadmap.md`).

## The Audio Player is a stage with the cover as the hero

Redesigned 2026-10-01 from mockups (P2 of three): the design language's
anatomy -- a command bar coloured by role, the track on a stage tinted
by its cover (the Image Viewer's ambient colours, now
`ui/uambient.h`), the playlist as a panel on the RIGHT that the bar
toggles, full screen dropping the chrome. Amberol's and GNOME Music's
shape rather than Windows Media Player's library sidebar, because this
player plays a folder, not a library.

Four calls a future session would otherwise re-litigate:

- **The play ORDER is separate from the list.** The list stays sorted
  by name; shuffle permutes an index array with the playing track at its
  head, so turning shuffle on never jumps away from what is playing, and
  repeat decides what Next does at either end.
- **Every track has a cover.** An embedded ID3 picture when there is one;
  otherwise a tile coloured from the TITLE's hash, so the same track
  always looks the same -- every file this image ships has no art.
- **The spectrum is sixteen Goertzel filters, not an FFT**: a filter per
  band is all a bar display needs, in integers (ring 3 has no floating
  point), over the frames the sink is PLAYING (`usnd_peek()`, behind the
  newest written by what is queued), so the bars match the sound.
- **Tags are parsed in ring 3 by `base/utags.h`**, untrusted input like
  `ttf.h`: every length checked, an unknown encoding or an
  unsynchronised tag skipped rather than guessed.

## The Start menu is Kickoff's whole shape: search in a header, two-line rows, power in a footer

Chosen from mockups (2026-10-01) over Windows 11's pinned grid with a
Recent section, and a full launcher grid with category chips. The two
panes stay -- they are what keep a growing list legible without a
whole screen -- and the rest follows Plasma 6's Kickoff.

**The search is a HEADER**, beside a settings button. At the foot it
sat above the Start button, which was the old argument; at the top it is
where every current launcher puts it (Kickoff, Windows 11, GNOME), and
typing goes to it with no click either way, so its place is about
reading order, not reach.

**An app row is two lines, the name and its `Comment=`.** The
description strip under the list showed one row's comment at a time and
only while that row was hovered; Kickoff shows every row's. The rows
are taller, so the column shows eight and scrolls past that, and the
tooltip is kept only for a comment the row had to cut.

**The power actions are labelled footer buttons**, Shut down with its
glyph. They were rows in the folder rail under a divider -- "act" rows
mixed with "select" rows; in the footer they are still one click from
open, and the rail is folders only. Each opens the Leave page (its own
entry below), which holds the boot-entry choice the Restart button's
chevron used to.
The row walk keeps its order and kinds (folders, actions, apps, the
description, search, and now the settings button), so the keyboard,
the hit test and every tool reading `gui menu --json` follow the move.

**The column's scrollbar is an OVERLAY bar** (chosen from mockups
2026-10-01, over an always-visible bar in a gutter): a thin thumb at
rest, the shared `uui_scrollbar`'s groove and thumb while the pointer
is on it or a drag holds it, floating over the rows' right end --
Windows 11's Start, Plasma and GNOME. It was a passive indicator so the
panel would not grow a second scrollbar; it has none, since the draw,
the hit test and the drag arithmetic are `uui_scrollbar`'s stateless
helpers, and the drag and a held groove click (which pages, then
repeats, Windows' and KDE's default) run from the overlay registry's
press op. The bar's rect is the hit zone, so it takes a click before
the row under it. **The widening is animated**: a 0..256 tween, out over
150 ms and back only after the pointer has been gone 400 ms (Windows
11's and GNOME's bars wait the same way), both through
`desktop.animation_speed` via `wm_anim_ms()`, so "instant" lands at
once; while it runs the WM waits a frame, not its idle park.

## The Start menu's settings are one page, read per open, and Recent off forgets

Chosen from mockups (2026-10-01): a Desktop > Start page holding the two
Start-button rows that used to sit on Taskbar plus five menu settings --
the list style (Detailed, Compact, Grid), the folder it opens on, Recent
on/off, folders on hover, and which power actions show. Windows 11 keeps
Start's layout and its recent/most-used switches under Personalization >
Start, apart from Taskbar; Plasma's Kickoff configures list or grid,
hover-switching and its footer buttons in one place. One page for
everything Start follows both.

**Read once per OPEN, not polled.** The menu is a transient popup: a
setting changed while it is closed applies the next time it opens, and a
change can never re-lay-out rows under the pointer. A per-frame
generation poll (cursor_theme.c's shape) buys nothing a popup that opens
fresh each time needs.

**The height cap is the Detailed card's in every style; Compact is
narrower.** Detailed and Grid share the card, so Grid shows more apps in
the same space. Compact first kept that width too, and the column was
mostly empty beside one-line names; it now fits its names (2026-10-02,
chosen from mockups), and the footer's version and power buttons set its
floor, about 460 px against 638.

**Recent off forgets.** Off stops recording AND removes the recorded
launches from `~/.config/start-menu.conf`, as Windows clears its list when
"Show recently opened items" goes off. Hiding a list while keeping the
history it was built from would surprise anyone who turned it off for
privacy. Pins are untouched -- they are a choice, not a history.

**The power setting filters search too.** "Shut down only" hides Exit to
shell and Restart from the footer and from what typing finds: the
setting says which actions the menu OFFERS, and a hidden action that
search still ran would make the setting decorative.

**Hover waits 150 ms.** A folder opens under a pointer that rests on
it, not one passing over: the rail is a column, and a diagonal move to
the apps crosses other folders.

## DOOM's screen effect: a scanline per DOOM row, switched by a key, kept in /etc/doom.conf

DOOM runs the Terminal's `ucrt` presets (mockups and choice, 2026-10-03)
with two differences. **The scanline pitch follows DOOM's 200 rows, not
the window's pixels** (`ucrt.src_lines`): the picture is 2.4 window rows
a DOOM row at 640x480 and 5.4 at 1080p, so a fixed pitch either drifts
against the game's pixels or thins to nothing fullscreen -- one dark line
per source line is the 15 kHz look CRT shaders aim for (RetroArch's
crt-* presets; DOSBox Staging's `crt-auto` picks by the video mode). A
real VGA monitor double-scanned DOOM's 200 lines to 400, finer than a
480-row window can draw. **It is switched by Alt+C, not a menu**, because
the port is vendored byte for byte (`userland/third_party/doom/upstream/README.md`) and
DOOM's Options menu is already full to the status bar: a menu page would
be a permanent patch to `m_menu.c`, where Crispy Doom carries its own.
The key follows vanilla's F5 (detail), which says what it did on the
message line -- `dg_message()` in the backend does the same. **The
setting is the app's, in `~/.config/doom.conf`**, not Chocolate Doom's
extended config, which only knows the variables in its own list. And the
picture is scaled into a buffer of the app's and composed from there
(`ucrt_apply_from()`), because DOOM's surface may be the display's
write-combining scanout buffer, which must never be read.

## Restart, Shut down and Exit to shell are a Leave page that asks apps to close

The three Start rows each opened a Yes/No box saying unsaved changes
would be lost, and then dropped them. They open one full-screen page now
(mockup P2, chosen 2026-10-04) -- KDE Plasma's Leave screen: the three
actions as big buttons with the one clicked focused, "Restart into" the
other GRUB entry, Cancel. **Choosing one asks every app window to close
first**, through the same polite close the title bar's X sends, which an
app may refuse; after five seconds the ones still open are listed with
Cancel or "<action> anyway". Windows (WM_QUERYENDSESSION and its "these
apps are preventing shutdown" screen), KDE's session manager and GNOME's
inhibitors all have this shape. The page cannot know WHY an app stayed
-- there is no "unsaved" bit in the protocol, only a window that did not
go -- so it says "still open", and Cancel takes you back to it, because
whatever it is asking is hidden behind the page.

**No countdown** (GNOME's 60 s, KDE's 30 s): those exist for a shutdown
nobody at the screen started, which SaunaOS never does. **The backdrop is
one snapshot**, blurred and dimmed at the first frame: a live full-screen
blur per frame is far beyond the software compositor's budget (the
transparency entry above measured a cached Start menu alone at 3.4 ms).

## DOOM fetches its own game data, pinned by SHA-256 rather than trusted by certificate

With no IWAD, DOOM's window offers Freedoom and id's shareware episode
and downloads the one chosen (mockups W1/H3/H1, chosen 2026-10-04).
Debian's game-data-packager is the shape: it fetches `doom1.wad` from
mirrors and believes the file only when it matches a known checksum.
**The SHA-256 is the authority, not TLS.** The default image has no CA
bundle (it is `EXTRAS=1` material), so a verified https fetch could not
work out of the box; with the hash pinned in `doom_wad.c` a substituted
or truncated file fails anyway, so the fetch runs `insecure` and accepts
weak entropy -- nothing about a public file needs secrecy -- and the
card says the file is checked. apt over plain http with signed hashes
is the same argument. **A `mirror=` in `~/.config/doom.conf` replaces all but
the file name** for the same reason: any server will do when the bytes
are checked, which is also how the test serves them from loopback.

**A licence step comes before the download** (mockup L2): id's
shareware terms must be AGREED to -- asked once per text, remembered by
its CRC in `~/.config/doom.conf`, the rule `tools/fetch/fetch_extras.py` applies to
the same file at build time -- while Freedoom's BSD licence is shown and
needs no agreement. The card also says the shareware comes from a third
party's repository, not id. Each licence is saved in
`/usr/share/licenses`, Freedoom's as the release's own `COPYING.txt`.

**Freedoom is offered first on an empty machine** (it is free to
redistribute; Debian's DOOM engines depend on it), while the play order
when several are present still prefers id's data, as before. Fetching at
the user's request on their own machine is not distributing (the
`EXTRAS=1` entry in `docs/decisions/build.md`): the image itself never
carries a WAD it did not before.

**Redirects are followed only when a caller asks** (`max_redirects`,
curl's `-L`): GitHub serves every release asset through a 302, but
`/bin/update` and wget keep seeing a redirect as a status. A Location is
gathered whole beside the header line -- GitHub's is over a kilobyte,
which is why `UHTTP_PATH_MAX` is 2 KiB -- and https never redirects to
plain http.

**F1 opens the key sheet, F1 on the sheet opens DOOM's own help.**
Vanilla binds F1 to its HELP1/HELP2 pages; taking the key outright would
hide them, a second key would be one nobody finds. **The sheet pauses
the game with the game's own pause** (`sendpause`, music included)
rather than by not ticking: a stopped tick makes DOOM run every missed
tic on resume, with no input, which can kill the player. The front end
and the sheet are drawn into a buffer of the app's and copied over,
because DOOM's surface may be the write-only scanout buffer. The sheet
itself is `uui_keysheet`, GtkShortcutsWindow's shape, so another app
can give F1 the same.

## System Settings hides the kernel and debugging pages until System Information says otherwise

Asked for 2026-10-03, from mockups of three placements. The Kernel
category (heap red-zones, the scheduler's time slice, "panic the kernel
now", USB port resets) and System › Diagnostics (the GUI tests' layout
log) are knobs for someone debugging the machine, and they sat in the
sidebar beside the wallpaper.

**What real systems do.** Android hides Developer options entirely until
Build number is tapped seven times, then lists the page with a master
switch on it. Windows 11 always lists System › For developers and gates
behaviour behind a Developer Mode toggle there. GNOME leaves such keys to
a separate tool (dconf Editor); macOS to `defaults` on the command line.

**What SaunaOS does.** Android's shape, one step easier: a **Kernel and
debugging settings** checkbox on System Information, unticked by default.
Which pages it hides is DATA -- `Debug=1` in a `category.` or `group.`
file in `/etc/settings.d`, read by `usetting_page_debug()` -- because the
app keeps no list of pages and a hard-coded "Kernel" would be the first.
Hidden means hidden from SEARCH too, or typing "heap" would find what the
box was meant to keep out of the way; opening a page BY NAME
(`settings kernel.heap_debug`) still works and lists that page while it
is open, so scripts and links do not depend on the tick. The tick is the
app's furniture (`~/.config/settings.conf`, beside the sidebar width), not a
registry setting -- a setting would itself need a page, and `config`
already reaches every hidden one.

## Properties is one page that grows, with the File Manager's pane drawn by the same widget

**The problem.** Properties was a fixed list of read-only rows; Files'
details pane drew its own, smaller list of the same facts.

**What real systems do.** Windows and Dolphin use a tabbed dialog
(General, Details, Security/Permissions, Checksums) with OK/Cancel/Apply.
macOS Get Info is ONE window of collapsible sections under a preview,
which grows as they open; edits apply as made.

**What SaunaOS does: Get Info's shape** (chosen from mockups over tabs
and over a compact card). Tabs hide most of what the window can show,
and the design language makes the content the hero, so a picture sits
on a stage tinted by it. Edits -- rename, permission bits, Opens with --
apply at once with a status line, as the File Manager's rename in place
already does; a staged OK/Apply would be a second model for one
desktop. The facts are one library (`media/ufileinfo.h`) and one widget
(`uui_fileinfo`) shared with the details pane, so the pane and the
window cannot describe one file two ways. **Past the screen's height
the widget scrolls** rather than the window running under the taskbar,
which it did in the first build -- a click meant for the last section
landed on the taskbar button and minimised the window.

## Notepad has tabs, and New and Open no longer ask

With one document, New and Open threw it away, so they asked first.
With tabs (Windows 11 Notepad, Kate, every browser) they open a tab
beside it -- Open reuses a tab only when it is empty, unnamed and
untouched, and switches to a file already open -- so nothing is
discarded and nothing asks. The asking moved to what DOES discard:
closing a modified tab, and closing the window, which asks for each
unsaved tab in turn and shows it while asking. Closing a tab returns to
the tab that was active before it, as browsers and Kate do, not to its
neighbour. Ctrl-W became Close tab (the convention everywhere); Word
wrap moved to Alt+Z, VS Code's binding.

## The Markdown preview sits beside the source and follows it

It used to replace the editor, read-only, toggled with Ctrl-E. GNOME
Text Editor, Kate and every Markdown editor show the rendering BESIDE
the source, live, which is what makes it useful while writing. The pane
is a `uui_markdown` behind a `uui_splitter`; on every edit it is handed
the buffer again (`uui_markdown_set_text_live()`, which keeps the scroll
and re-measures even when the length did not change), and it scrolls to
the block holding the editor's top line (`uui_markdown_y_of()`). Both
are a walk of the document, so neither runs on a frame where nothing
moved.

## Disk Mark draws the run, and keeps every run

CrystalDiskMark shows four numbers at the end. GNOME Disks draws
throughput OVER the run, which is what shows a write cache filling, a
device throttling, or an emulator stalling -- things a final average
hides. So `diskbench`'s progress lines carry the bytes moved and the
timed microseconds so far (cumulative, so a missed poll costs
resolution, never data), Disk Mark differences them into a chart in
`uui_chart`'s run mode, and each phase is marked.

A benchmark is read against the last one, so finished runs go to
`~/.local/state/diskmark/history` (state the program must keep -- the FHS's
`/var/lib`, not a cache) and the History table compares each with the
run before it on the same volume and size; a comparison across sizes or
disks says nothing. Any mounted, persistent, writable filesystem can be
measured; a RAM-only one is refused because it would measure memcpy,
and `/boot` is absent because it is mounted read-only by policy.

## Screenshot is an overlay over a frozen frame, and its card is the compositor's

The Screenshot app was a form -- mode radios, a delay spinbox, a preview
well, Take / Save As / Copy -- that went fullscreen only to drag a
region. GNOME 42's shell (and Windows' Snipping Tool, behind PrtSc) put
the choosing ON the screen instead: the frame freezes, a pill offers
Region / Screen / Window and a shutter, and after the shutter there is
no window at all, only a notification with the picture. Chosen from
mockups (S3, 2026-10-04) with PrtSc, the toast and a copy-to-clipboard
option.

**The frame is captured twice before anything is shown**, with and
without the pointer, so the pointer toggle works after the fact; both
captures hide the tool (`WIN_SHOT_NO_SELF`), which now also hides its
taskbar button and gives focus back to the window that had it for that
one render -- otherwise the picture showed the app it was taken with.

**The card is the compositor's** (`WIN_REQ_NOTICE`), not a client
window: the tool quits at once, and an Open / Copy / Folder that died
with it would be useless. It reuses the crash notice's stack, timing and
drawing; the thumbnail is decoded and fitted once by the compositor from
the saved file. There is no compositor-drawn toast API beyond this one
kind, deliberately -- a general notification service (D-Bus's
`org.freedesktop.Notifications`) is a bigger design than one caller
justifies.

**A delay is a relaunch**: there is no request to hide a window, and a
client sleeping with one open is drawn as Not Responding. So the shutter
with a delay spawns a fresh copy with `--delay N --mode M` and quits; it
sleeps with no window and freezes the screen as it is then -- in Screen
mode simply taking the shot, otherwise showing the overlay again, which
is how the Snipping Tool's delay works.

## Desktop cube: the saver captures the desktop, and a window appears at its fullscreen size

A saver that folds the desktop into a cube, pyramid or ball (mockup W1,
2026-10-06). XScreenSaver's screen-grabbing hacks (`flipscreen3d`,
`decayscreen`) take the screen once as they start and work from that
image, and so does this one: `ushot_take(WIN_SHOT_NO_SELF)` in
`on_open`, before the window has drawn anything. There is no live
desktop behind a saver to sample -- the saver's window IS the screen --
and a frozen frame is also what makes the start seamless: the first
frame is the capture itself, pixel for pixel.

**Seamless needed two fixes outside the saver.** Every saver went
fullscreen from `on_open`, but uapp presented its first frame at the
desc size first, so each one opened with a 640x480 black rectangle for a
frame -- invisible over a black saver, glaring over this one. xdg-shell
answers it with the initial configure: a client that asks for
fullscreen before its first commit gets the fullscreen size before it
draws. uapp now does the same -- a fullscreen request made before the
window has ever presented holds the first present until the
compositor's size proposal, or 300 ms -- so the window first appears at
the screen's size (`gui windows`' `first_frame` says so, and
`fullscreen_test.py` checks it). And while it is held the window has
not drawn, so the taskbar does not list it: a Wayland toplevel reaches
the taskbar when it maps, and without that a saver's button showed in
the strip for the length of the hold.

**A self-excluding capture renders the whole screen.** It hid the
caller's windows and taskbar button in a frame clipped to that
iteration's damage, so undamaged pixels of them could survive into the
picture. A full repaint once per capture is cheap; captures are rare.
A capture showing the saver's own taskbar button was seen twice before
these changes and not reproduced afterwards, with or without them, so
that particular observation's cause is not established.

**The solid is `ui/usolid.h`, not the saver's**: meshes with texture
coordinates, a fold stage per hinge, painter's-order drawing through
`ugfx_tex`, and the edge bounce -- generic by nature, so shared from
the first caller. Faces are culled by screen winding and sorted far to
near; no depth buffer, which at 1920x1080 would be 8 MB for a solid
that is convex once closed.

## Delete moves to a Recycle Bin, one per volume, on the freedesktop layout

**Decided 2026-10-06, by the maintainer, from a canvas of options.** The
File Manager's and the desktop's Delete move the item to a Recycle Bin;
Shift+Delete, Delete inside the bin, and Empty delete for good, and
always ask. The existing "Ask before deleting" option now governs only
the move to the bin (Windows 11 does not ask at all; the maintainer
kept the question). `rm` stays permanent, as it is on every system that
has a bin, and `/bin/trash` is the bin from a prompt (`gio trash`'s
shape). No size cap or automatic emptying yet.

**One bin per volume, because a delete must be a RENAME.** Windows keeps
`$Recycle.Bin` on each drive and freedesktop keeps `.Trash-$uid` at each
mount's top for the same reason: moving a tree to another disk to
"delete" it is slow, can fail half way, and needs the very space being
freed. The system volume's bin is `/home/user/.Trash` (the spec's "home
trash" -- SaunaOS has one home), any other persistent volume's is
`<mount>/.Trash-0`. **A RAM volume and a read-only one have no bin**, and
a delete there says so on its card and is permanent, as Windows does for
a drive with no Recycle Bin. A selection that mixes the two kinds is one
permanent delete, said once, rather than one request with two outcomes.

**The freedesktop layout, not a format of our own**: `files/` plus
`info/NAME.trashinfo` with a percent-encoded `Path=` and a local
`DeletionDate=`, so a Linux desktop reading the same disk -- a USB stick
above all -- sees the same bin. The info file is created FIRST with
O_EXCL, which claims the name in the bin atomically; the rename follows.
A second item of the same name becomes `NAME.2.EXT`, the extension kept
so the bin's own listing still knows the type.

**Restore never re-creates the folder an item came from** (Windows
does): that folder being gone usually means it was deleted on purpose,
and quietly bringing it back resurrects a path the user removed. A
restore onto a name that is now taken is refused too; both say why.

**The bin is a virtual folder, `trash:/`, and that is KIO's shape**:
uui_fileview asks a resolver for a SOURCE on every reload, so Back,
Forward, the saved pane folder and the breadcrumb (which names a scheme
root) reach the bin with no special case each. The alternative -- the
File Manager listing `/home/user/.Trash/files` itself -- would show bin
names instead of where things came from, one volume at a time, and
would teach every caller what a bin looks like on disk. The same source
hook is what search results, the inside of a .zip, Recent and folder
sizes are planned on.

## Undo is a journal of file operations, and the way back from making something is the Recycle Bin

**Decided 2026-10-06, by the maintainer, from choices**: many levels
with Redo (Explorer's Ctrl+Z/Ctrl+Y over file operations), and the
journal a shared library, `base/ufileundo.h`, with an action slot added
to `uui_toast` for the "Moved 3 items ... [Undo]" note. **Its look is the
CARD** (`UUI_TOAST_CARD`, picked from mockups after the first build): a
menu's light surface and hairline at the pane's bottom-right corner, the
operation's icon, an accent Undo and a dismiss -- a Windows 11
notification. The dark centred pill it started as did not belong on
light chrome, and its round end clipped the button's corners; the pill
stays the default for a game board (Mines). A toast goes away after a
few seconds, checked on the tick the app already runs, so a still
window stays still.

**Undoing something that MADE a file -- a copy, a new folder -- moves it
to the Recycle Bin, never deletes it for good**, as Explorer does: Undo
is pressed in a hurry, and a wrong one must itself be recoverable. Redo
takes it back out of the bin, which is why each step remembers where in
the bin its item went.

**A step whose destination already existed is not recorded.** A copy or
move onto an existing folder merges into it, and undoing that by
recycling the destination would take the user's earlier files with it;
Explorer's own undo is unreliable exactly there. Only a fresh
destination, or one the first conflict answer RENAMED, is journalled.
A step that cannot be reversed when Undo comes -- its source gone,
something now holding its old name -- fails alone and is reported; the
other steps still run, and the cursor moves.

Undo and Redo run as JOBS on the File Manager's worker, like the
operation they reverse: undoing a cross-volume move is a copy, with
progress and Cancel. Permanent deletes are not journalled -- nothing is
left to take back.

**An Undo walks an operation's steps LAST TO FIRST, a Redo first to
last** (`ufileundo_step_at()`), the order any undo stack unwinds in.
Steps that depend on each other only come apart that way: Rename many
is recorded as it was done, every old name to a temporary one and then
every temporary one to its new name, so a set whose new names are each
other's old ones (two files swapped) comes back. Recorded straight,
old to new, each undo step would land on a name that is taken.

**A job stopped partway still counts what it did.** A copy or move
cancelled at item 600 of 1000 records those 600, or Ctrl+Z would reach
past them to an older operation. An Undo or Redo stopped partway SPLITS
its operation at the step it reached (`ufileundo_done_part()`): the
steps that ran move across the cursor and the rest stay where they
were, so the journal matches the disk. Moving the cursor over the whole
operation was the alternative, and then the next Redo replays steps that
never ran and every one of them fails.

**A folder moved onto one of its name merges FILE BY FILE.** Each
source file is deleted once its copy is whole, and a file skipped at
its conflict, or one that failed, stays where it was; the folders the
move emptied are pruned after. Copying the tree and then deleting the
source wholesale, as the copy-then-delete fallback first did, deleted
the skipped files too.

## Search: typing filters the folder, Enter walks the tree below it

**Chosen 2026-10-06 by the maintainer** (artboard C of the File Manager
round). Explorer searches subfolders as you type because Windows Search
keeps an index; SaunaOS has none, and walking a disk per keystroke is the
cost Dolphin's filter bar exists to avoid. So the two stay apart:
TYPING filters the folder you are in, as before, and ENTER walks every
folder below it on a thread of its own (`fm_search.c`, over the shared
`base/uwalk.h`), the results filling in as they are found -- Dolphin's
filter bar beside its "From here (including subfolders)" search. A
**Look in** strip (This folder / Subfolders too / Whole computer, a
live count, Stop) is up whenever there is a query.

The results are the `search:<folder>` virtual folder (the convention
"A virtual folder is a `uui_fileview` source"), so Back, the breadcrumb
("Search results > usr") and every verb on a selection work on the real
paths; a pane's saved folder records the folder searched, never the
search. A hidden folder is not searched unless Options shows hidden
files, and a Recycle Bin never is. **The walk is depth-first over an
explicit stack**: a breadth-first queue grows with the tree's width and
has no bound worth naming; a stack holds one frame per level.

## Folder sizes are an option, counted in the background, with the share drawn in the Size cell

**Picked 2026-10-06 by the maintainer** (artboard I of the File Manager
round). View > Folder sizes, OFF by default, as Dolphin's "size of
contents" and macOS's "Calculate all sizes" are: a folder's size is a
walk of everything under it, which Explorer judged too slow to show by
default. `fm_sizes.c` counts the active folder's folders one at a time
on a worker (`base/uwalk.h`), each posted as it lands; until then its
cell says "...". Counts are not kept across a navigation -- a stale
size is worse than a "..." -- and Refresh counts again.

**The share is a thin meter along the foot of the Size cell** (a new
`uui_table` meter hook), not the artboard's separate "Share of folder"
column with a percentage: the details columns ARE the sort keys by
index, so a fifth column in the middle would have re-mapped Sort, and
one at the end is the first a narrow pane drops.

## Pinned folders are one file both the File Manager and the file dialog read

**Picked 2026-10-06** (artboard D). A folder's context menu pins it to
Places; the File Manager's side column lists the pins under their own
**Pinned** heading, between the named places and This computer, and the
shared file dialog lists them too -- `base/upins.h` over
`~/.config/places.conf`, one path per line, GTK's bookmarks file. A pin to a
folder that is not there today (an unplugged disk) stays in the file and
is skipped when listed, rather than being dropped by the first app that
cannot see it. At most 8.

## A .zip opens as a folder in the File Manager, read-only, with Extract

**Picked 2026-10-06** (artboard F), covering the .zip half of the
archive-viewer roadmap item. Explorer's compressed folders and KDE's
`zip:/` worker, not a separate Ark: an archive is the `archive:<archive>[/
<folder>]` virtual folder (`fm_archive.c` since 2026-10-14, the "virtual
folder is a source" convention), so the breadcrumb, tabs, Back and
sorting work unchanged.
**The folders of a level are DERIVED from the member names below it**,
since an archive need not store folder records at all. It is READ-ONLY:
nothing is renamed, deleted, cut or pasted inside -- what is wanted
comes out with Extract all / Extract selected (beside the archive in a
folder named for it, Explorer's and Ark's default, and the pane goes
there), Copy to the other pane extracts there, and opening a member
extracts it to /tmp/zip-open and opens that copy, as Explorer does. A
source may now say where Up goes (`up`) and that its folders open in
place (`descends`) -- from the archive's top, Up is the folder it is in.
Tar and compressing came 2026-10-14 -- the next entry.

**A member whose name leaves the folder is never extracted or listed**
(2026-11-04): "../../home/.profile" or "/etc/x" -- the zip-slip -- is
refused by `uarchive_name_safe()` inside `uarchive_extract_many()`, as
GNU tar and Info-ZIP's unzip refuse it, and the listing says how many it
hid. **A member landing on an existing file asks** with the same Replace
or skip card a copy shows; only opening a member, whose copy in
/tmp/zip-open is scratch, replaces unasked. **Each pane lists its own
archive**: one shared listing let a row index from one pane land in the
other's rows.

## Tar opens the same way, and Compress is two commands, not an Archive Manager

**Picked 2026-10-14** (canvas C1, C2 and T). An Archive Manager app was
on the list and was NOT built: the File Manager already browsed zips as
folders, and a second window over the same archives would be Ark beside
Dolphin's integration -- Windows 11 has no archive app at all. So:

- **.tar, .tar.gz, .tgz and a lone .gz open as folders like a .zip**,
  through `base/uarchive.h`, one interface over `base/uzip.h` and the new
  `base/utar.h`. A tar has NO INDEX, so taking members out one at a time
  walks -- and for a .tar.gz inflates -- the whole archive per member;
  `uarchive_extract_many()` routes every member in ONE pass instead, and
  the File Manager's Extract uses it for both formats. A tar member's
  Packed cell is EMPTY: gzip packs the stream as a whole, and a number
  there would be invented.
- **Extract here and Extract to... on an archive FILE** (Dolphin's and
  Ark's pair, asked for 2026-10-14): Extract here makes the folder
  Extract all would, beside it, and stays with it selected; Extract
  to... asks with the shared file dialog's folder mode and goes there.
  Inside an archive Extract to... takes the selection, or everything
  with nothing selected.
- **Compress to ZIP** (Windows 11's): no question, a .zip named after
  the item under the pointer, made at once, dropped into an in-place
  rename, Undo on the toast (undone like a copy: the archive goes to the
  bin). **Compress...** (Ark's): a dialog for the name, the format
  (.zip, .tar.gz, .tar) and Store / Fast / Normal / Best. The dialog's
  choice rows are `uui_form`'s new CHOICE row, so any dialog can ask
  one of a few short things.
- **A LEVEL IS A HASH-CHAIN DEPTH**, because the deflate encoder has
  that one dial and nothing else (greedy LZ77, fixed Huffman --
  `base/uinflate.h`): Fast 4, Normal 32, Best 512. On real prose that
  measured 182 KB, 172 KB and 171 KB from 278 KB stored
  (`tools/hostchecks/archive_hostcheck.py`) -- Best buys little, which is honest
  about the encoder, not a bug in the dial. Store is zip's method 0; a
  .tar.gz cannot store, so Store there becomes Fast, and a .tar has no
  level at all (the row greys).
- **A .tar.gz is written a piece at a time** (`udeflate_gz_piece()`):
  each 64 KiB of the tar stream is one block, byte-aligned by a sync
  flush, so a folder's archive never has to be held in memory whole. A
  zip member is read whole and deflated only when that comes out
  smaller (a JPEG is stored, as every archiver does).
- **Checked against a foreign implementation both ways**: Python's
  zipfile, tarfile and gzip read every archive these write, and these
  read what Python writes in GNU and pax form. A member name that does
  not fit is SKIPPED, never truncated -- a cut name is another file's.

Not built: adding to or deleting from an existing archive (Explorer
does not either), zip64 (a member must be under 4 GiB), encryption, 7z,
and a dynamic-Huffman encoder, which is what would make Best worth more
than Normal.

## Rename many is a dialog with a preview, and renames through temporary names

**Picked 2026-10-06** (artboard G). F2 with two or more marked opens a
window of its own -- Dolphin's "Rename items", Thunar's Bulk Rename,
PowerToys' PowerRename -- with three rules (Numbered `<pattern>##`, Find
and replace, Change case), Keep extensions on by default, and a preview
of every old name beside its new one with the clashes shaded BEFORE
anything is touched. The rules are `base/urename.h` (touches nothing but
a `stat` per new name) and the dialog `ui/uui_renamer.h`, which RENAMES
NOTHING ITSELF: it hands the app the pairs, so another app could reuse
it with its own way of renaming. **The File Manager renames in two
passes**, every item first to a `.rename-<i>-<old>` name of its own,
then each to its new name: a set whose new names include another's old
one (renumbering, a swap) would otherwise fail or overwrite on the first
rename, and a failure in the first pass puts everything back. The set
is ONE undo step (one `UFU_RENAME` op in `base/ufileundo.h`). Not built:
regular expressions (lib/uregex exists, but a bulk rename by regex is a
rare need and a confusing field), dates or metadata in the pattern.

## Recent is one list every app shares, written where files are opened

**Picked 2026-10-06** (artboard H). freedesktop's recently-used.xbel
and Windows' Recent Items both keep ONE per-user list of what was
opened, with the app it opened in; KDE shows it as `recentlyused:/`.
SaunaOS keeps it in `~/.local/state/recent` (`base/urecent.h`), plain text
rather than XBEL. **It is written where files are opened for a person,
not by each app**: `uopen_spawn()` (a double click, `open`, the
desktop), the File Manager's own open, and the shared file dialog on
Open and Save -- Windows' shell and common dialog are its recording
points for the same reason -- plus Notepad, whose own Recent menu
already marked every open (and whose "remember nothing" setting is
honoured system-wide). An app that reads a file it was handed on its
command line does not record it again. The app's name is its desktop
entry's Name=, found from the program (`uopen`) or the window's app_id
(the dialog, `uapp_display_name()`). **Every read and rewrite holds a
lock file**: a double click records the file and Notepad records it
again as it opens, and a rename does not replace a file on SaunaOS, so
between the old list's unlink and the new one's rename an unlocked
reader saw no list and wrote back only its own line (seen in testing).
In the File Manager it is the `recent:/` source, banded Today /
Yesterday / Earlier this week / Earlier, newest first; Delete there
takes a row off the list and never touches the file, as Explorer's
does. Files that no longer exist are hidden, not dropped -- an unplugged
disk comes back.

## Screenshot's Print Screen keys are a view onto shortcuts.conf, not options of its own

**Picked 2026-10-07** (canvas O1 + P1). GNOME binds three separate
actions -- take a screenshot, of the screen, of a window -- and
Spectacle does the same through KDE's global shortcuts; Windows has one
switch, "Print Screen opens screen capture". SaunaOS follows GNOME:
`screenshot`, `screenshot_screen` (Shift+PrtSc, `--now screen`),
`screenshot_window` (Alt+PrtSc, `--now window`) and `screenshot_region`
(unbound) are ordinary rows in `base/ushortcut_actions.c` with an
argument line, rebindable in System Settings like any other. **The
Options window shows them KEY-FIRST** ("Print Screen: Opens the capture
bar") because that is the question a person asks, and choosing moves the
key between those four actions' binding lists in `/etc/shortcuts.conf`
(`shot_keys_set()`), leaving any other key on them alone. The obvious
alternative -- an app option "what PrtSc does" that the one bound action
reads at launch -- was rejected: it is a second copy of the binding, and
a person who rebinds in System Settings would find the app's answer
disagreeing with it. **The card's path rule widened with it**: the
folder is the person's, so `fit_path()` takes any absolute `.qoi`/`.png`
in plain characters, still no space, because Folder hands the path to
Files on its argument line. **And a notice's last piece is answered**:
a client's ring is shm it created and dies with it, so a tool that sent
a notice and exited lost it whenever the compositor had not drained the
ring yet -- the Screenshot card had worked only because a config write
came after the send.

## A program or a script is RUN, asked about first, by its content and its execute bit

**Picked 2026-10-07** (canvas D1, "apps run, the rest ask", all four
extras, shared). Before this a double-click on `backup.sh` or a program
said "no app for backup.sh". Windows runs an `.exe` at once and gives a
console program a console window that closes when it ends (and opens a
`.ps1` in Notepad on purpose); Dolphin asks about an executable script
("Execute / Open", with "Do not ask again") and runs an executable
binary; GNOME Files long had "Executable text files: Display / Run /
Ask", whose Ask offered Run in Terminal. SaunaOS follows KDE's shape
with GNOME's Terminal choice: **an APP opens at once, a text-mode
program or a script asks** with a card naming its interpreter and
showing its first lines, Run in Terminal the default because it is the
one that shows what the thing printed.

- **What a file IS comes from its first bytes and its mode**
  (`base/ulaunch.c`), never its name: an ELF `ET_EXEC` (or `ET_DYN`
  with an entry point -- a library has none) is a program, `#!` a
  script. An APP is a program a desktop entry runs or one under
  `/bin/wm` -- the PE header's GUI/console subsystem field is Windows'
  answer, freedesktop's is `Terminal=` in the entry; this OS has neither
  in the ELF, and every windowed program it ships has an entry or that
  path. `ufiletype.h` stays extension-only because a listing asks it
  per row per frame; ulaunch is asked on a double-click or a menu's
  opening, where reading 512 bytes is free.
- **The execute bit is the desktop's to enforce.** The kernel's loader
  does not check it, but dash does, so a desktop that ran a file the
  shell refuses would make the bit meaningless -- every Linux desktop
  refuses the same way. A file without it gets the card's other face,
  "Allow running, and run" (`chmod a+x` by read bit). FAT32 keeps no
  mode, and the card says the change did not take.
- **The policy lives in `~/.config/mimeapps.conf` under freedesktop's MIME
  names** (`application/x-shellscript`, `application/x-executable`),
  beside the per-extension choices, rather than in the File Manager's
  own file: the desktop's double-click and `open` read the same answer,
  so "Always do this" in one place holds in all three. Ask is the key's
  ABSENCE.
- **A caller with no window asks through a program**,
  `/bin/wm/system/runask` -- Windows' OpenWith.exe arrangement -- and
  the File Manager shows the same card in-process (`ui/uui_runask.h`
  builds both). `uopen_spawn()` classifies before it resolves, so the
  desktop needed no change of its own.
- **Run in Terminal is `uterm -e PATH`** (xterm's and Konsole's flag):
  the tab runs the file in its own folder, is named after it, and is
  ALWAYS held when it ends, whatever the shell setting says, with the
  exit status -- Windows Terminal's "[process exited with code 0]".
  Enter runs it again, Ctrl+D or Esc closes it. **Enter in the File
  Manager stays the double-click** (it asks); Shift+Enter is Run in
  Terminal without asking -- Enter meaning two things depending on the
  file was the alternative, and Explorer's rule is that Enter IS the
  double-click.

## A terminal is an engine the Terminal hosts per tab

**2026-10-07.** The GUI Terminal held everything in one file: its tabs and
chrome, and also the pty, reader thread, ANSI parser, grid, scrollback,
alternate screen, selection and row drawing -- with the geometry, the
scrollback depth and the selection as globals every tab shared. GNOME's
VteTerminal draws that line: it is one terminal, and GNOME Terminal,
xfce4-terminal and Tilix are hosts that put one per tab and add the
chrome. `ui/uvterm.h` is that line here: **each terminal owns its grid,
scrollback, cursor, parser, pty, reader and selection**, draws itself
into a box (rows, then a separate caret call so a host can paint between
-- the find highlights), encodes keys the way a terminal sends them, and
does the menu's verbs (clear, clear scrollback, reset, select all).
`terminal.c` keeps the tabs, menus, find bar, Session panel, screen
effect, scrollbar and window sizing. Two things followed. A tab keeps
its OWN selection across a switch, as Konsole's do -- the old global one
had to be cleared because it named lines in whichever tab made it. And a
kept tab whose program has exited is resized with the rest, since its
grid is its own. **No widget ops table yet**: nothing but Terminal hosts
a terminal, and an ops table no host drives would be untested; a second
host wraps the engine in one.

## A live wallpaper is a background client, and not a window

**2026-10-08.** Live wallpapers (`ui/ulivewall.h`, `/bin/wm/wallpapers`)
are drawn by a process of their own, as Wayland does it: wlr-layer-shell's
`background` layer, which swaybg and mpvpaper are clients of, and KDE's
plasmashell drawing its wallpaper plugins as a client of KWin. Drawing
the effect inside the compositor would have been less code, but a bug in
an effect would then take the desktop down, and the screensavers had
already put this kind of program in a process of its own.

**The client is not a row in `windows[]`.** That list is the stack people
work with, and forty-odd places walk it for the taskbar, focus, Alt+Tab,
hit testing, covering and animation. A background row would have to opt
out of every one, and the first place that forgot would put the wallpaper
on the taskbar. It also cannot be the bottom window, because the desktop
icons are drawn above the wallpaper and below every window.
`wm_background.c` therefore keeps the client's surface in a slot of its
own, takes the client's create, present, timer and destroy requests
before `wm_client.c` looks them up, and reuses that file's buffer mapping.
`desktop.c` draws the frame where it would draw the picture.

**Only the pid the compositor spawned gets the role.** It checks that pid,
not the program's path, so the same program run from a shell opens an
ordinary window: a preview, never a takeover.

**Pausing is withholding the timer.** The client draws on
`WIN_EV_TIMER`, and the compositor does not deliver it while a window
fills the screen, a screensaver runs or the Leave page is up. This is the
shape of Wayland's frame callbacks, which a compositor does not send to
a hidden surface. Wallpaper Engine pauses on a maximized window for the
same reason. A hidden background costs nothing, and the client needs no
protocol to learn that it is hidden.

**Glass samples a still frame.** The "Wallpaper" glass kind blurs the
background once per change (`wm_glass.c`). A live background counts as
changed when its first frame arrives, never on every frame, as Windows'
Mica samples the wallpaper. Re-blurring a moving background each frame
is the cost that glass kind exists to avoid.

**An effect paints a grid of cell corners, and one bilinear pass fills
the screen.** At 8 px cells a 1920x1080 frame costs about 33,000 effect
samples, plus a few adds per pixel. That is what lets a full-screen
background move at about 15 frames a second under emulation.

## The cube's debris is a height per column, not a physics engine

**2026-10-08.** The Desktop cube chips where it hits and sheds debris
that piles up at the bottom (`ui/upile.h`). Real debris would be a
rigid-body solver, Box2D's shape, with every fragment colliding with
every other. A screensaver needs the look of a pile, not the
simulation. So a piece in the air is a particle with gravity and
bounce, and the pile is one height per screen column. A grain rolls to
a lower neighbour until the step down is one grain at most, which is
the sandpile rule falling-sand games are built on, cut down to a single
row of cells. It is then painted into the saver's backdrop. A settled
pile therefore costs nothing per frame, and the saver's "repaint only
what moved" rule (cube.c) carries on unchanged. Only pieces still in
the air are drawn. **A hit cuts the solid itself**
(`usolid_slice()`): a plane across the part that struck, with every face
clipped and the hole capped with the inside's texture. The first version
painted dark chips onto the faces instead. Those changed nothing about
the outline, and the maintainer asked for corners that are really
damaged. A plane cut works on any convex solid, so the pyramid loses its
tips and the ball gets flat facets with the same code. Each cut is kept
as a direction and a depth, and the solid is rebuilt from its uncut
form when one deepens. A hit in about the same direction as an earlier
one deepens that cut, so slivers do not pile up beside each other.

## The Character Map ships its own names, and copies UTF-8

**Characters and fonts are one app with a rail, not two.** GNOME
splits them (Characters, Fonts); Windows' `charmap` has a font list
inside the character window. The maintainer chose one window with a
Characters | Fonts rail from mockups (2026-10-09, C3): finding a
character is mostly asking which font has it, and that question goes
both ways.

**The names are a generated subset, shipped as two text files.** GNOME
Characters reads libunistring's compiled tables; Windows asks
`GetCharacterName`'s resource DLL. Both carry every assigned character,
about 150,000 names, roughly 2 MB. SaunaOS ships only the code points
its fonts map (`tools/gen/gen_unicode_names.py`), a few thousand names in a
file small enough to slurp. A name for a character no font here can
draw would be a row the app hides. A font added later needs the
generator re-run, which is the cost. The data is Unicode's own, from
the host's `unicodedata` and `Blocks.txt`, so nothing is fetched and
the licence travels as `/usr/share/licenses/unicode.txt`.

**Glyphs come from the font files, in the app.** The session font is
the 191-slot ASCII + Latin-1 atlas, and widening it is a protocol
change (the "atlas is the BAKED glyph set" entry in
`docs/decisions/drivers.md`). `ui/uglyph.h` instead rasterizes any code
point from the `.ttf` itself, with `lib/ttf.h`, into a small cache in
the client: a Wayland client's own text rendering, at a client's own
memory cost.

**Copy puts UTF-8 on the clipboard, always** (since UTF-8 step 1,
`docs/design/utf8-design.md`, "Decided here", 8). Until then text on this
system was Latin-1, so the copy picked Latin-1 bytes when every
character fitted and UTF-8 only when one did not -- one entry standing
in for X11's `STRING` beside `UTF8_STRING` and Windows' `CF_TEXT` beside
`CF_UNICODETEXT`. Step 1 made every `ugfx` string UTF-8 and the
clipboard UTF-8 (`uclip_set_text()` re-encodes a stray Latin-1 byte as
its letter), so the Latin-1 branch would now paste "é" as a stray byte
rather than as itself; it retired, and with it the status bar's "as
UTF-8". The edges that need another encoding convert at their own
border: w16 to Windows-1252, VNC and the Terminal (until step 2) to
Latin-1. Search still accepts a pasted character in either form.

## A desktop icon is a drop target, and the Recycle Bin is a desktop entry

The desktop took a drop only on its background: an icon dropped on a
folder snapped to a free cell beside it (2026-10-10). Every desktop
since Windows 95 makes the icon under a drag a TARGET -- Explorer
highlights it and labels the drag "Move to X" / "+ Copy to X" / "Open
with X"; GNOME's desktop icons do the same through Nautilus -- so this
one does: a folder takes the files (Ctrl copies), an app launcher opens
them, the Recycle Bin deletes them. A plain file is no target.

**ONE FUNCTION ASKS, for every drag that crosses the desktop**
(`desktop_drop_hover()`): its own icons' and a window's files, so a file
dragged from the File Manager onto a desktop folder lands in the folder
exactly as one dragged across the desktop does. It READS NOTHING from
the disk while a drag moves: an app's `Handles=` is carried in the
registry the compositor already holds, and the payload's first path is
read once per icon entered. An app that does not declare the type says
so and the release does NOTHING -- Explorer instead offers to run the
app with the file anyway, which here would be an app reporting an error
the user could have been told before letting go.

**The Recycle Bin is a `.desktop` file with `AppId=trash`**, seeded
once like the launchers (`data/wm/desktop/trash.desktop`), not a
virtual item the desktop invents. Being a file is what gives it a saved
position, a place in the grid's order, and a way to remove it (delete
it, as Windows lets you hide the bin) with no code. The desktop knows it
by its AppId: it draws it full or empty from a watch on
`/home/user/.Trash/files` (which the compositor creates at start, since a
watch on a missing folder falls back to every write in the machine),
opens the File Manager on `trash:/` rather than its Exec, and offers
Empty on its menu. Linux desktops do the same with a `trash:///` link.

## The desktop's Undo runs programs, and its card shows once

The desktop keeps its last file operation -- a move, copy, rename, new
item or delete to the bin -- and Ctrl+Z, or the menu's "Undo: Moved 3
items to Box" row, takes it back (2026-10-10). ONE operation, not the
File Manager's journal (`base/ufileundo.h`): the desktop's Undo is
Explorer's single step, and what a toast or a menu row can name.

**Taking it back RUNS PROGRAMS, as doing it did** -- `mv` back for a
move or rename; the Recycle Bin for a copy or a new item, never a
delete (Explorer's rule: undoing a copy recycles the copy); `trash
restore /old/path` for a delete, which names the LATEST delete of that
path. The compositor touches no file itself (`docs/conventions/INDEX.md`,
long work belongs in a child process), and a rename it does do in
place is undone the same way.

**The card that offers Undo is shown ONCE, EVER** (the maintainer:
"it gets irritating fast"). It teaches that Undo exists; after the
first, nothing interrupts a move. Its button undoes only the operation
it named -- a newer operation, or a Ctrl+Z, makes it do nothing --
since a card left up for twelve seconds could otherwise undo something
it never mentioned.

## Folder Options, the double-click time and the bin's limits are each ONE value the desktop shares

The desktop round (2026-10-10) hard-coded what the File Manager already
let a person choose: it always drew thumbnails, always wanted a double
click, always asked before a delete and always showed extensions, so
someone who picked single click in Files still double-clicked on the
desktop. And the double-click time itself was eight constants at two
values (2026-10-11).

**The desktop reads the File Manager's `~/.config/files.conf`**
(`base/ufolderopts.h`) rather than gaining `desktop.*` settings of its
own. Explorer's Folder Options set Explorer and the desktop together,
and KDE's single-click is one global switch; two copies of "show
extensions" would be a second source of truth the moment either was
changed. The other way -- declared `files.*` settings in System Settings
that both read -- was offered and declined: a settings layer for five
booleans that already had a window. The cost is that the desktop polls a
file another app writes, which the compositor's `/etc` watch already
does for every other config.

**The double-click time is a setting with named steps** (Very slow to
Very fast, 700 to 250 ms; Normal is GNOME's 400), Windows' slider rather
than a millisecond box, with a folder to try it on that uses the STAGED
step. The File Manager's tree keeps its measured slack ON TOP of the
setting, since its first click navigates before the second is looked at.

**The Recycle Bin's limits -- an age and a share of the volume, both off
by default -- are enforced in one place, `trash expire`**, which the
desktop runs at startup, hourly, a few seconds after the bin changes
while a limit is set, and when a limit changes. Not in `utrash_put()`:
four callers put things in the bin (the File Manager's job, `trash put`,
the file Undo, the desktop through `trash put`), and a sweep inside each
would walk every bin on every delete. Windows trims at the delete, GNOME
sweeps on a housekeeping timer; this is GNOME's shape with a prompt
after a delete. **A bin's newest item is never cut for size**, so the
delete that pushed it over cannot be undone by its own bookkeeping --
where Windows instead refuses to bin a file larger than the limit.

## Places is one ordered list, Explorer's Quick access, not named places plus pins

**What it was (earlier on 2026-10-11):** Recent, Home, the personal
folders and the Recycle Bin were a fixed table the File Manager drew
first, which could be hidden by a switch (`hidden_places=` in
files.conf); folders pinned by the person followed under a "Pinned"
heading, reorderable among themselves.

**What it is:** ONE list in `~/.config/places.conf`, in the person's order --
the old places are default entries (`recent:/`, `/home`, `udir:<key>`,
`trash:/`) and a pinned folder is an entry like them. Any entry can be
renamed, moved up or down, dragged anywhere in the list, or unpinned;
"Restore default places" appends the defaults that are missing. A folder
dropped from a pane into a gap of the list is pinned there.

**Why:** the maintainer chose it from mockups over keeping the two
groups. Explorer's Quick access and Dolphin's Places panel both work
this way -- Desktop and Downloads there are pins with defaults, not a
separate class -- and it makes one gesture (drag to reorder) mean the
same thing on every row. GNOME Files keeps its built-in places fixed and
reorders only bookmarks, which is the shape this replaced.

**`udir:<key>`, not a path, for a personal folder**, so the entry follows
the folder if `~/.config/user-dirs.conf` moves it (`base/udirs.h`). No file is
the defaults; a file is the whole list. (The older pins-only file, with
no `#places 2` line, and files.conf's `hidden_places` were read once to
carry a machine across, until the hidden_places removal (64e8b829) and
the whole-list read (a184c0c8).)

**The mounts reorder within their groups, not into Places** (chosen the
same day): a volume among the volumes under This computer, a share among
the shares under Network -- Dolphin's Devices. Explorer lets a drive be
pinned into Quick access instead; not taken, so a drag keeps one meaning
per group. The order is `dev:<mount point>` lines in `~/.config/places.conf`,
so a mount that is not there today keeps its place for when it is.

## First-boot setup is a one-shot service's full-screen window, not a compositor mode -- and never "OOBE"

A new machine shows a full-screen wizard once, before the desktop is
used: region and formats, keyboard, time zone, appearance, a computer
name, the network and the update server (`docs/commands/fbs.md`). The
maintainer asked for it on 2026-10-11, picked the step-rail layout from
mockups, and asked that it not be called OOBE: "First-boot setup" in
the interface, `fbs` for short.

**What real systems do.** Windows 11's OOBE is its own full-screen host
before any desktop exists, and automation skips it with an answer file
(`unattend.xml`). macOS's Setup Assistant runs until
`/var/db/.AppleSetupDone` exists. GNOME Initial Setup runs in its own
gnome-shell session mode and writes `gnome-initial-setup-done`;
`systemd-firstboot` is a unit gated on `ConditionFirstBoot=`, and
`systemd.firstboot=off` on the command line skips it. So: a marker file,
a boot word, and something started early -- SaunaOS takes all three.

**A one-shot init service after `toywm`, not a compositor mode.** The
service runs `firstboot --boot`, which exits at once unless the marker
is missing or `fbs=on` is on the command line. The wizard asks for
FULLSCREEN and inhibits the compositor's shortcuts -- both existed --
so the taskbar and Start are neither drawn nor reachable and Super goes
to the window. A GNOME-style session mode would have meant a second
startup path through the compositor for a screen seen once; this way a
crash in the wizard leaves an ordinary desktop rather than a locked one.
The one compositor change it needed was a bug fix: a closed tray
flyout took the click on its own hidden icon, opening over ANY
fullscreen window (`wm_overlay_click()`).

**But the compositor does hold the desktop back while it starts**
(`userland/apps/system/toywm/wm_setup_hold.h`, 2026-10-12). Started after `toywm` is
ready, the wizard took a second or two to put up its first full-screen
frame, and that whole time the ordinary desktop showed -- the very
thing Windows, macOS and GNOME never let a new machine show before
setup. So toywm asks the same question the service does
(`ufbs_needed()`) at its start, and while the answer is yes it draws
only the boot splash with "Loading setup..." (plain grey until the
splash, below) -- no icons, taskbar or notices, no clicks or
shortcuts -- until setup's window has presented a full-screen frame,
or twenty seconds have passed, so a wizard that crashes before drawing
leaves an ordinary desktop rather than a grey screen. It is a hold, not
a mode: nothing else in the compositor changes, and a toywm restarted
under a running setup lets go on its first frame.

**Every choice is saved as it is made**, GNOME's behaviour rather than
Windows' apply-at-the-end: the pointer, the keyboard layout (the Try it
field types with it) and the clock's spelling change under the person
choosing them, and Skip keeps what was already chosen -- its question
says so. The computer name and the update server save on Next, once
valid, and a refused Next returns the keys to the field.

**Development and test images are seeded WITH the marker**
(`tools/build/seed_disk.py --fbs-done`), so `make run` and every GUI test boot
straight to the desktop; the live ISO is not, and `install` drops the
marker from the disk it writes, because a new machine is set up by
whoever boots it. Rejected: showing it on dev images and having every
test tool skip it (a hundred tools to change, and a missed one fails
every check after its first), and a boot word baked into the dev media
(it would ride along onto a USB stick made from them).

**An UPDATED machine is a set-up machine.** System Update ships the
marker as an `if-missing` file, so the machines already running SaunaOS
get it with the update that brings the wizard -- Windows does not re-run
its setup after an update either -- and a machine's own "finished" or
"skipped" line is never touched. A fresh install and the live ISO get no
update before their first boot, so they show it.

**The computer name is a ring-3 setting**, `system.hostname`, not
Linux's `/etc/hostname` + `sethostname()`: nothing in the kernel reads
it. About shows it; the VNC desktop name and the remote-desktop
certificate carry it.

## Paint is a rail, a command bar and a panel, and its history keeps rectangles

Chosen from three mockups (2026-10-14): Windows 11 Paint's command bar
and its ribbon of tools was one, KolourPaint's rail with a colour box
under the picture another, and the one built (P3) puts KolourPaint's
slim tool RAIL on the left, Windows 11's COMMAND BAR on top and a RIGHT
PANEL that hides -- the two colours, the colour picker, Recent and the
palette, the brush. A ribbon gives a small window to its own chrome; a
colour box under the picture loses the picker.

The decisions inside it, each one a thing a later session would ask:

- **Two colours, MS Paint's.** The left button paints the first and the
  right the second; the ERASER paints the second, which is what "rub
  out to the background" means in every MS Paint since 1985. The
  toolkit routes the primary button alone, so Paint drives the right
  button from `on_press`/`on_motion`/`on_release` itself.
- **Paint does not claim the picture extensions.** The default opener
  is the first desktop entry whose `Handles=` matches, in directory
  order, and two claimants would make Image Viewer's double-click
  depend on it. Explorer has the same pair -- Photos opens, "Edit"
  opens Paint -- so the File Manager gains **Edit in Paint** beside
  Edit in Notepad, for any file the image codecs recognise by its bytes.
- **Undo keeps the rectangle a change touched, before and after**
  (`media/upixundo.h`), Paint.NET's history rather than a copy of the
  picture per step: a dab on a 4000x3000 photo costs the dab. Bounded by
  BYTES, oldest dropped, because a count is wrong both ways.
- **Paint replaces pixels; it does not blend** (`media/upixel.h`): the
  pencil, the fill's edge and the eraser are exact, as MS Paint's are. A
  soft brush is a later, separate tool.
- **Nearest neighbour at every zoom** (`ui/uui_paintcanvas.h`): at 800%
  each pixel is a square to aim at, and smoothing would hide the pixel
  being edited.
- **Ctrl+wheel zooms**, so a wheel event now carries the modifiers held
  (`WIN_EV_WHEEL`'s `mods`) and the toolkit answers "what is held" for
  a handler with no `mods` of its own -- `uapp_keyboard_mods()`, Qt's
  `QGuiApplication::keyboardModifiers()`.
- **Layers share ONE history, and a layer change is the stack before
  and after** (`apps/apps/paint/paint_layers.c`). The obvious shape -- an undo
  stack per layer -- cannot say what Ctrl+Z means after "paint on A,
  delete B, paint on A": the user means the delete, which neither
  layer's stack holds. Paint.NET, Krita and GIMP each keep one History
  for the document; so does this. A stroke stays a rectangle step on the
  layer's own pixels (a `upixundo` step now names its picture), and a
  stack change -- add, delete, move, merge, opacity, a rotate of every
  layer -- is a custom step holding two small arrays. Pixels are
  COUNTED, never copied for a step: a deleted layer lives on in the step
  that deleted it, and a merge or a rotate makes new buffers rather than
  writing ones a step still names.
- **The eraser makes holes on an upper layer** and keeps painting
  Colour 2 on the bottom one: on a layer, "rub out" means "show what is
  below" (Paint.NET, Krita, Windows 11 Paint's layers); on the bottom it
  stays MS Paint's.
- **The picker picks what SHOWS**, all layers together, as Windows 11
  Paint's does -- a picker on the current layer alone answers "which
  colour is this?" with transparency over most of a new layer.
- **A flat save of a layered picture counts as SAVED** (Paint.NET's
  rule), with a status note that only `.ora` keeps the layers
  (OpenRaster, `media/uora.h`, which Krita, GIMP and MyPaint read). GIMP's
  "export, still unsaved" was built first and dropped: every typed word
  is a text layer, so a PNG of a picture with a caption would ask "save
  changes?" at every close.
- **Text is a layer that keeps its words** (Krita's, GIMP's): the Text
  tool clicked on one re-opens it with its face and colours; a brush,
  the eraser or the fill on it asks to make it pixels first; a rotate, a
  resize or a merge into it makes it pixels without asking, as GIMP's
  transforms do. `.ora` carries the words as `saunaos:` attributes, which
  every other reader ignores and shows the pixels of.
- **Shapes stay editable until let go, and are smooth by choice**
  (Windows 11 Paint's, Paint.NET's): eight handles and the frame resize
  and move a drawn shape and the bar restyles it, all drawn again from
  the step's undo copy; a click away commits it, and the same press
  starts the next. Edges are anti-aliased through coverage masks
  (`media/upixel.h`, `upix_mask_*`) with a Smooth toggle; off, a pixel is
  in or out at its centre, as the pencil is -- the brush, the pencil and
  the fill stay exact either way, so "Paint replaces pixels" still holds
  for everything but a smoothed shape's edge.

## A file's facts and verbs come from the app that opens it

Chosen 2026-10-20, from the "Win16 from File Manager" canvas, so the File
Manager could say what an `.exe` is (a Windows 3.x program that runs
partly, or a DOS program that cannot run here) and offer Show its calls.

The obvious way -- the File Manager reads an NE header and asks w16's
tables -- puts a parser of hostile files in the File Manager, and makes
it know one app's formats. Instead the app that opens the file says what
it offers, in the desktop entry that already declares `Handles=`:

- **`Actions=` and `[Desktop Action <id>]`**, freedesktop's own: each a
  Name= and an Exec= with `%f`, listed under Open in the right-click menu,
  as Dolphin and Nautilus list them.
- **`X-Details=`**, SaunaOS's (freedesktop keeps `X-` keys for that): a
  command whose `Label<TAB>value` lines the details pane and Properties
  show. The app reads the file in its own sandbox -- Retro Launcher asks
  `w16 --check`, which pledges before the first byte -- and the File
  Manager parses nothing. It runs once per file shown, remembered by path
  and change time, and the command is looked up once per extension.

What opening the program DOES stays the app's too: Retro Launcher's
`from_files` setting (run, ask only when calls are missing, always ask,
show it) and the run card -- the scripts' card in a FOREIGN face its app
fills in -- rather than a new File Manager policy, since a Windows
program's question has four answers and ulaunch's has two.

## Tables and Options windows are the user's to size

Chosen 2026-10-20 as one round: resizable table columns everywhere, a
sideways scroll when they outgrow the table, and resizable Options
windows -- KDE's way after a first try that only grew lists.

**Columns** are dragged by their header divider and fitted by a double
click on it, Explorer's and Dolphin's header; widths are pixels, saved
with the layout an app already keeps (`id:width`, Task Manager), and
Reset columns forgets them. **Past the table's width the columns scroll
sideways** under a bar and with Shift+wheel, rather than squeeze: a
stretching column keeps ten digits. A column held at an edge scrolls the
columns under it.

**An Options window resizes, its page scrolling** when the window is
shorter, so its floor is the widest page's width by a few lines -- not
the 96-by-30 size it opens at, which was the first floor and too big.
Text fields, dropdowns and lists stretch; choice buttons and checkboxes
keep their size. A captionless control takes the page's width only when
it asks (`UUI_FILL_W`): the first rule gave it to every captionless row
and moved Notepad's and Screenshot's stacked checkboxes to the left edge.

## The File Manager's redesign: a command bar that follows the selection, and operations that queue

**Picked 2026-10-23** from a design canvas: redesign B (a contextual
command bar) over a GNOME-style header bar and a column browser, and
seven of eight improvements -- Quick Look was not wanted. Built in
stages, each its own commit.

- **The command bar is Windows 11's: it follows the selection.** With
  nothing chosen it offers what acts on the FOLDER (New, Paste, Open in
  Terminal, Pin); with something chosen, what acts on IT (Open, Cut,
  Copy, Paste, Rename, Delete, Compress) behind an "N selected" readout
  and a clear button. Sort, View, Details and More are an END group, so
  they stay put while the left of the bar changes -- a click aimed at
  View once landed on Delete when the bar re-laid under the pointer.
  Cut/Copy/Paste/Rename/Delete are icon-only so the selection's bar fits
  the default width; the rest overflows into "See more"
  (`uui_toolbar.overflow`). Tests find a button by its ICON NAME, never
  its index.
- **Quick access is a virtual folder (`quick:/`), not a page.** Pins,
  then recently opened files, then the drives, as three bands of one
  listing -- so Back, tabs, the breadcrumb and the details view work on
  it unchanged, as Explorer's Home is a folder. Its rows are places, so
  rename and delete are greyed there.
- **Group by draws bands in Details only.** The icon grid walks view
  rows, and a caption there would be a blank tile; `..` is left out
  while grouped (it belongs to no band). The bands are shared data:
  kinds in `lib/ufiletype`, sizes in `lib/ufind`, so a group and a
  search filter of one name hold the same files.
- **Columns are `uui_table`'s choosable layout, per pane**, Name locked
  first; a virtual folder keeps its own declared columns and is never
  written over a folder's saved layout.
- **A name clash shows both files** (`ui/uui_compare.h` as the dialog's
  body): picture, size, date, "newer"/"larger" badges, and Replace,
  Keep newer, Skip, Keep both -- Windows' Replace or Skip dialog with
  Dolphin's comparison. The widget decides nothing; Keep newer compares
  modification times in the app.
- **Search narrows with chips, not a query language.** Explorer's
  `kind:` and `datemodified:` syntax is the power and almost nobody
  types it; its Search tab's drop-downs are what people use. Contents
  search READS each text file -- there is no index to ask (Windows
  Search and Tracker keep one; that is a roadmap item) -- skips a file
  with a NUL in its first block as grep does, and puts the Match column
  second so a narrow pane drops Size and Modified before it.
- **Operations run ONE AT A TIME, the rest waiting, in a panel.**
  Windows 8+ runs copies side by side in one dialog, each with Pause;
  here one worker runs them in turn, which is what "5 of 12" can say
  honestly and what a single disk does fastest. Only copy, move and
  delete wait -- an archive, an Undo or Empty the bin carries state
  beyond a list of paths and still says "busy". A copy is COUNTED before
  the first byte moves (Explorer's "Calculating"), so the bar is the
  whole operation's bytes with a measured rate and time left; Pause
  holds at the next 64 KiB chunk. The panel is `uui_transfers`, the
  Browser's downloads list, grown a rate, a note, Pause/Resume and a
  waiting state -- one widget for "things moving bytes", not two.

## The Hex Viewer: decoders in lib, read-only first, a sandbox that still saves

**Decided 2026-10-31** (layout H3 from a mockup: structure map left, grid,
inspector right; read-only this round).

THE DECODERS ARE PURE CODE IN `userland/lib/`, NOT THE APP'S. What an
ELF's program headers or a GPT's entries ARE names no window: a crash
report, Disks' sector view, w16's module loader and `/bin/file`-like
commands all want the same answers, so `base/ubinmap.h` returns a flat
outline of nodes (label, value, byte range, depth, tint) and every
caller draws it as it likes -- 010 Editor's templates and ImHex's
patterns are the shape, written in C rather than a template language
because a decoder here is a few dozen lines and a language would be a
second parser of hostile input. A format is a ROW in a registry plus a
`ubinmap_<kind>.c`, sniffed from its own bytes, never the extension (an
IWAD named `.dat` is still a WAD). Every field is hostile: a decoder
reads only through a callback that refuses ranges outside the file, a
node's range is clipped, a table is listed as far as the file goes, and
the node count is capped (65536) because a crafted count must not cost
the machine its memory -- the cap is counted and logged, the one place
"size it to the data" gives way. `tools/hostchecks/ubinmap_hostcheck.py` holds them
to known files and hostile ones under ASan.

THE GRID AND THE INSPECTOR ARE WIDGETS (`uui_hexview`, `uui_byteinspect`)
for the same reason: bytes are shown by more than one app. The grid HOLDS
NO BYTES -- it asks a reader callback a row at a time, and the viewer's
reader is `base/urange.h`'s page cache over open/lseek/read -- so a file
of any size scrolls in a fixed footprint; Find scans on a worker thread
with its own descriptor. The structure map is the stock `uui_tree`,
which gained a swatch and a monospace note face, and lost a quadratic
visibility walk a WAD's thousands of rows made visible.

READ-ONLY FIRST. Editing is a data problem, not a widget one: a piece
table over the unchanged file, an undo log of byte ranges, and a choice
between rewriting a large file through a temporary copy or writing in
place for overwrite-only edits (HxD and Okteta both draw that line).
None of it is needed to look at a WAD, so it is the roadmap's step 2.

THE SANDBOX STILL SAVES. Opening a file means running every decoder over
untrusted bytes, so the viewer pledges before the first byte, as
`hlpview` does: no spawning, network or devices; reading everywhere
(any file it is asked to open). Save selection as... was kept by
unveiling `/home` for writing and creating -- w16's arrangement for its
drive -- rather than dropping it: an exploited decoder can then write
under `/home` but cannot run what it writes, reach the network or touch
the system's own files. Two things the sandbox costs: the file dialog's
Recent list is not written (`~/.local/state/recent` is not unveiled), and a
share address typed into its file dialog opens only a share already
mounted -- the dialog's `no_mount` option, since mounting one spawns
`smbfsd` and a spawn under this pledge is a SIGSYS kill, not an error.

## ScummVM links FreeType and libpng for its own theme, though the system font engine has neither

Decided 2026-11-22 (`tools/build/build_scummvm.sh`, `docs/design/sdl-design.md`
stage 4). ScummVM's Remastered theme is PNG images and the TrueType
fonts in `fonts.dat`, which ScummVM installs only when built with
FreeType; built without both it could not load the theme and drew its
plain built-in one, which is not what ScummVM looks like anywhere else.
Both are fetched (SHA-256 pinned) and linked in statically, as zlib,
libogg and libvorbis are.

This does not reopen the 2026-11-19 refusal to vendor FreeType for the
system's fonts (the CFF entry): fontd parses fonts from anywhere and
stays one parser of our own. ScummVM's FreeType reads only ScummVM's
own `fonts.dat`, inside an optional GPL port.

## A wallpaper comes in sizes, a folder beside its one file, and the desktop decodes the size for its screen

Decided 2026-11-24 (`userland/libs/base/uwallpaper.h`,
`tools/gen/gen_imgdata.py`). Every stock wallpaper was one 1280x720
JPEG, scaled to the screen, so a 1080p panel showed it visibly soft.
Since the pictures are drawn by the generator, each is drawn at every
size in `WALLPAPER_SIZES` (16:9, 16:10, 5:4 and 4:3, up to 3840x2160)
into `<name>/<W>x<H>.jpg`, beside the `<name>.jpg` that stays.

The shape is KDE Plasma's wallpaper package (`contents/images/<W>x<H>`
beside a `screenshot`), flattened; Windows ships `img0_<W>x<H>.jpg`
files side by side, and GNOME one large picture scaled down. One large
picture was the smallest change and was declined: the ASUS would decode
a 4K JPEG at every wallpaper change and keep 33 MB of it, and a 16:10
or 4:3 screen would still be cropped. Side-by-side files would need
every gallery to hide the variants; a folder is skipped already, since
a `ChoiceDir` in stem mode lists files only -- so the galleries, First-
boot setup and Image Viewer keep showing and setting the one file, and
only the desktop reads the folder.

The pick is the closest shape first (within 1%, so 1366x768 is 16:9),
then the smallest size that covers the screen, else the largest. A
resolution change picks again on the desktop's worker, and decodes only
when the pick is a different file. The generator lays each drawing out
in 1280x720 pixels times `min(w/1280, h/720)`, so 1280x720 stays the
picture it was and a narrower screen keeps the boat in frame rather
than cropping it.

## Single-instance is the app's decision, and the launcher always launches

Opening Task Manager twice raises the window that already exists instead
of opening a second one. The mechanism is `WIN_REQ_ACTIVATE` plus
Toykit's `UAPP_SINGLE_INSTANCE`, and the decision it encodes is **which
side gets to say whether a second copy may run**.

The obvious implementation is the wrong one here: have the Start menu
notice that it already launched this entry and focus that window instead
of spawning. It needs no protocol change and it was rejected, because
the desktop does not know enough to make the call. Two Notepads editing
two files are useful; two Task Managers are not. That is a fact about
the program, so `apps/gui_apps.h` has always said a launcher **spawns**
and never focuses -- and a launcher-side rule would also only cover the
desktop, leaving `run taskmgr` in a Terminal and `gui spawn` to open
duplicates that the menu refused.

So the program asks. A client that declares an `app_id` and the
single-instance flag sends `WIN_REQ_ACTIVATE` **before it creates
anything**: TWS raises the matching window and answers 1, and the second
copy exits 0 without ever appearing on screen. A client that declares
nothing behaves exactly as every client did before. This is the pattern
real desktops converge on -- Windows' named mutex plus
`SetForegroundWindow`, GApplication's uniqueness, `QtSingleApplication`
-- and the **raise** is the half that makes it feel correct rather than
broken; an app that merely declines to start looks like a failed launch.

Three smaller calls inside it:

**The id rides `WIN_REQ_CREATE`'s `text` field**, which was unused by
that request, rather than becoming a message of its own. A separate
"register my id" message would leave a window briefly existing without
one -- and that gap is exactly long enough for a second copy to ask "is
anyone there?" and be told no.

**The id is an opaque token, not a path or a title.** `"taskmgr"`, not
`/bin/wm/system/taskmgr` (which breaks the moment a binary moves --
which has already happened once to every windowed binary in this repo)
and not `"Task Manager"` (which collides with the title the user sees
and that Notepad rewrites per file).

**It is not a lock, and the header says so.** Nothing serialises the ask
against the create, so two copies launched in the same instant can both
be told "nobody there" and both open. Claiming the id in the ask would
fix it and needs state to release on a crash; every launch path here is
a human clicking a menu, so the gap is recorded rather than closed. Do
not build mutual exclusion on this.

`tools/tests/gui/single_instance_test.py` covers it, and its own positive control
is worth knowing about: with the raise disabled, the check "the relaunch
brought Task Manager to the front" **stayed green**, because a brand-new
window is frontmost too. It compares the window's `client_pid` against
the original's now. "It is on top" and "it is the same window" are
different claims, and only the second one tests anything.

**The match is the program AND its app id (2026-11-13).** After stage 6a
the ask carried nothing and matched the spawn path alone -- which made
every window of one binary a twin. Retro Launcher is several apps from
one binary (its calls window, its Run card), and with either open,
opening Retro Launcher raised that window instead and no launcher ever
appeared. The ask now carries the `app_id`, and a twin is a window with
the same `wm_app_key()` -- the path, plus `:<app_id>` when the id is not
the file name -- which is what GApplication's application id, Wayland's
`xdg_toplevel.app_id` and a Win32 window class all key on: something
finer than the executable. Matching the id ALONE stays rejected for the
reason above; the path half is still the kernel's, so an id can only
choose among its own program's apps. A side-window flag was the other
option, declined because every future side window would have to
remember it. `single_instance_test.py`'s last checks cover it, red on a
path-only build.

## A string setting is editable in System Settings, and the widget grew two things to allow it

`SETTING_TYPE_STRING` rendered as an EMPTY `uui_radio_list` -- a row that
looks broken, with `config set` as the only way to change it. The app's
own comment said so and treated it as the design. It was not; it was the
absence of a control kind.

**The alternative considered was making the setting that prompted it an
ENUM** of a few known hosts, which needs no toolkit change at all. It was
rejected because it solves one setting and leaves the gap: the registry
has a free-text type, System Settings claims to show the whole registry,
and any future string setting would hit the same wall.

**The interesting part is `struct slot`'s `staged`/`baseline`, which are
ints** and carry an index for a choice control and the number itself for
a spinbox -- a deliberate overload, because everything the page does with
them is an equality test. A text field has no index, so it keeps
`baseline` at 0 and sets `staged` to 1 when the field differs from the
value the page opened with. Every existing `staged != baseline` test
reads unchanged, and only `staged_value()` knows there is a third case.
Two more fields would have meant a branch in each of those tests.

Two supporting changes were forced. `UUI_TEXTBOX_MAX` went from 48 to 64
so a field can hold a whole `SETTING_ABI_VALUE_MAX` value, with a
`_Static_assert` tying them -- a shorter field truncates silently, which
is a wrong answer rather than a full one. And `uui_textbox` gained a
`disabled` flag, which every other control here already had: a setting
the registry has made unavailable must read as unavailable, and the
sentence beside it is the whole value of disabling a control.

## One desktop-entry directory with a `ShowIn` key, not a second directory per surface

`/usr/wm/applications/` feeds BOTH the desktop icons and the Start menu. Asked
for a separate `/usr/wm/startmenu/` so an app could appear in one place
and not the other, the answer is a KEY on the existing entry instead:
`ShowIn=desktop startmenu`, defaulting to both.

The reason is duplication. Two directories means any app wanted in both
places has its file copied into both, and the copies drift -- rename the
app or change its `Exec=` and only one surface updates, silently. That is
the same failure this repo has already paid for with the `kpath` copies
that disagreed about `../x` and the three hand-copied scrolling
implementations whose third copy shipped a dead scrollbar.
freedesktop.org hit the identical question and answered it with
`OnlyShowIn`/`NotShowIn` rather than a second directory.

`NoDisplay=1` is kept and still means NEITHER -- a different statement
("this is not a launchable thing") from `ShowIn` ("it is, but only over
there").

**The parser deliberately breaks this project's usual rule.** Everywhere
else here a parser REJECTS rather than guesses; a `ShowIn` naming nothing
recognisable falls back to showing on both surfaces, with a log line. The
usual rule assumes the outcomes are "a value" or "an error", and here
they are not symmetric: hiding an app because its key was misspelled
makes it vanish with no visible cause, and an unreachable app reads as a
broken system (the desktop has already shipped that bug once, when icons
wrapped off the bottom of the screen). Showing it in one place too many,
loudly, is recoverable.

**The implementation trap, which is where the real bug would have been.**
The Start menu's rows are POSITIONAL: it draws row i from a list and
hit-tests by dividing the click's y by the row height. Filtering the draw
while leaving the hit-test on the unfiltered registry lands every click
on the wrong app and looks perfectly correct in a screenshot. So both go
through one accessor pair -- `gui_app_visible_count()` /
`gui_app_visible_at()` -- which makes the disagreement unrepresentable
rather than merely avoided. The desktop keeps registry indexing instead
(its icon positions are persisted by NAME in `/etc/desktop.conf`, so a
reload must not renumber them) and skips hidden entries in place.

## Desktop entries reload live off a filesystem generation counter, not a directory poll

Dropping a `.desktop` file in now updates the desktop and Start menu
without a restart, the way KDE and Explorer watch their desktop folders.
There is no inotify here, so the question was what "watch" means.

The obvious answer -- re-list the directory every few seconds -- was
rejected on cost: it means a real disk read every few seconds forever on
a completely idle machine. That is exactly the class of always-on
background cost this project keeps out.

Instead `fs_generation()` (`api/fs.h`): one counter the VFS bumps on
every successful mutation. The WM compares it each frame, which is an
integer compare and no I/O, and re-reads the directory only when it has
moved. Idle cost is nothing; latency when something does change is one
frame plus a ~500ms debounce.

Three things about it worth keeping:

- **It is global, not per-path, on purpose.** A watcher wakes for changes
  it does not care about and pays one small directory read for the false
  positive. Per-path watches would need a registry, a lifetime and an
  eviction policy to save a read that only happens when something already
  changed.
- **The streamed write path bumps once, at `FS_STEP_DONE`.** A save is
  one change however many slices it took, and this is the path Notepad
  saves through -- without it, editing a file in the editor would be
  invisible to anything watching.
- **The reload DEFERS while anything holds a reference into the entry
  list** -- an open Start menu (positional rows), an icon mid-drag (an
  index), or an open KERNEL-SPACE app window. The last is the one worth
  knowing about: `struct window::app` is a pointer straight into
  `gui_app_registry[]`, and `gui_apps_load()` rewrites and re-sorts that
  array in place, so reloading underneath an open window would silently
  rebind it to whatever entry landed in its slot -- its callbacks would
  belong to a different app. A ring-3 client's window holds no such
  pointer (`wm_client.c` sets it to 0), so it does not defer, and the
  case disappears with the last builtin in stage 4. Deferring costs
  nothing: the generation stays changed, so it fires the moment the
  condition clears, and the test asserts both halves -- deferred while
  open, delivered on close -- because "it did not appear" alone is
  equally satisfied by a reload that stopped working.

## Calculator's engine is shared source compiled twice, not copied

`userland/apps/apps/calculator/calculator.c` is a port of `apps/calculator.c`, but
`apps/calc_engine.c` is NOT ported. The same file is compiled a second
time with `USERLAND_CFLAGS` (Makefile, `build/userland/shared/`) and
linked into the ring-3 binary. `kernel/lib/string.c` and `knum.c` ride
the same path.

Why a second compile rather than reusing the object: the kernel builds
with `-mcmodel=kernel` and a ring-3 ELF with a user code model
(`-mcmodel=large` then, `-fpie -mcmodel=small` since dynlink Stage 1),
linking at `VMM_USER_BASE`. The objects are not interchangeable, so rebuilding
is the only way to share the SOURCE — and sharing the source is the
whole point. A bug fixed in the engine fixes both copies of the app,
because there is only one engine. Two hand-synced copies of arithmetic
would have been the worst possible outcome of this migration.

The rule for putting a file on that path: it must be freestanding.
`calc_engine.c` needs only `string.h` and `knum.h`, which need only
`<stddef.h>`/`<stdint.h>`. A file that reaches for kernel state does
not qualify, and the `-Iapps` that lets `calculator.c` see
`calc_engine.h` is scoped to that one object with a target-specific
variable so no other userland program gains the ability to include
`apps/` headers.

**SINCE 2026-10-07 THE ENGINE IS RING 3'S ALONE** (`userland/apps/apps/calculator/`,
linked through `EXTRA_OBJS_calculator`). The kernel Calculator it was
shared with went on 2026-08-18, and the kernel had gone on compiling an
engine nothing in it called; `-Iapps` went with it. The rule above
still governs what stays on the shared path -- `geom.c`, `string.c`,
`knum.c`.

What was deliberately NOT shared: the presentation layer.
`ui_button_group` became `uui_button_group` (`userland/libs/ui/uui.c`), because
the kernel version draws through `gfx_*` straight to the framebuffer
and takes its events as WM callbacks — neither of which exists in ring
3. That is a genuine port, and its behaviour (commit-on-release,
luminance-derived hover direction) was carried over deliberately rather
than reinvented; see `uui.h`.

The kernel-space Calculator is still there on purpose. Keeping both is
what made the migration verifiable — the two were compared side by
side, and the shared engine means they cannot disagree about
arithmetic. Retiring the old one is a separate decision
(`docs/roadmap/roadmap.md`, Milestone 41).

## Ring-3 GUI apps live in /bin, not /tests

Calculator, Notepad, Terminal (`uterm`) and Shapes are seeded to
`/bin`. They were in `/tests` for most of the ring-3 migration, purely
because that is where the first client landed and nobody moved them
once they stopped being experiments.

`docs/reference/filesystem-layout.md` draws the line clearly -- `/tests` holds
"test/demo binaries, one kernel mechanism each... not things a user of
the OS wants offered to them" -- and a program offered in the Start
menu is user-facing by definition. The mechanism tests that remain in
`/tests` (`winclient`, `uiclient`, `pipe_test`, `spin_test`, ...) are
still exactly what that directory describes.

Moving them needed the cleanup that doc mandates: `sync` is additive
and never deletes, so the old `/tests` copies had to be removed from
the existing image explicitly (`tools/build/tfs3_writer.py delete`). Skipping
that leaves stale binaries frozen at their last-synced content forever.
