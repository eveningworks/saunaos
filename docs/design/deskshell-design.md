# The desktop shell as its own process: Start, the tray's cards and the clock's, the pop-ups

**Status: Partly built**

The Start menu, the tray, the taskbar and the desktop's icons were drawn by
the compositor, in its process and on its frame. This is the plan for moving
them into one program beside it, `/bin/wm/system/deskshell`, a part at a time.
Start and its search went first, alone, and were timed on real hardware; the
tray's cards followed (stage 3a, 2026-12-20), then the clock's card with the
notification history and the pop-ups in the corner (stage 3b, 2026-12-21), then
the taskbar's buttons, pins and Start button (stage 4, step 4, 2026-12-21) and
its tray, clock and show-desktop strip (step 5, 2026-12-21), tested and timed
(step 6, 2026-12-21), and the desktop's icons (stage 5, 2026-12-23), timed on the
ASUS on 2026-12-25.

## What real systems do

- **KDE Plasma**: the panel, the launcher, the tray and the desktop are all
  `plasmashell`, one client of KWin. Its surfaces are placed by a layer-shell
  protocol, and its task manager learns of windows over
  `org_kde_plasma_window_management`.
- **Windows**: the taskbar and the desktop are `explorer.exe`. Start has a
  process of its own, `StartMenuExperienceHost.exe`.
- **wlroots desktops**: each bar or launcher is its own client, a
  `zwlr_layer_shell_v1` surface with an anchor, an exclusive zone and a
  keyboard-interactivity mode; windows are listed over
  `wlr-foreign-toplevel-management`.
- **GNOME**: the shell is inside Mutter's process, as SaunaOS's is today. An
  error in the shell can take the session with it.

**SaunaOS follows plasmashell: ONE process for all the parts, not one each.**
They share the application list, the pins, the launch history, the icons and
the theme, and each process of its own would hold a copy of them and a pair of
buffers. It is also the shape the desklet host already has.

## What it buys, and the case against

**For:**

- A fault in Start's code ends Start, not the frame loop. The desktop crash
  fixed in 3afd11fbd was in the application list's rebuild, which is shell
  code.
- A new Start or taskbar needs no new compositor.
- The compositor stops reading files a person can drop in a folder.

**Against, and it is a real case:**

- **Apps already outlive a desktop crash** (f5f21bffb). Before that, a split
  saved every open window; now it saves a pause and a flicker.
- **Every change costs a trip.** Today a key and the frame it changes are one
  pass of one loop. A client hears the key, draws, presents, and is composited
  on a later pass.
- **Memory**: two buffers for each surface, and the process itself.
- **The taskbar is the hard part, and Start says little about it.**
  `wm_taskbar.c` reads `windows[]` throughout; Start never does. Start going
  well proves the surface, the keyboard and the host, not the window list.

## What was measured first (2026-12-20)

On the ASUS at 1920x1080, scale 100 %, transparency off, with
`tools/bench/start_latency.py`: from the compositor taking the key to the
composed frame that shows the answer, 20 of each. `gui pacing off` draws at
once; as shipped, a frame waits for the display's refresh.

| Gesture | Pacing off, median | worst | As shipped, median | worst |
|---|---|---|---|---|
| Super opens Start | 5.9 ms | 7.0 ms | 18.1 ms | 27.6 ms |
| Right arrow, the next folder | 5.7 ms | 6.5 ms | 11.8 ms | 47.5 ms |
| Super closes it | 1.2 ms | 4.7 ms | 9.1 ms | 16.1 ms |

- **With pacing off it is the work**, steady to a millisecond, and the number to
  compare two builds by. As shipped most of the time is the wait for the
  refresh, anywhere from none to more than one.
- **Four folder changes of the 20 took 43 to 48 ms** as shipped, and none did
  with pacing off. Not explained.
- The compositor's ping to a client averaged 1.0 ms there and back.

Starting a small GUI program (Calculator) from nothing to its first frame took
19 to 24 ms, six runs, timed inside the guest. The shell will take longer: it
also reads every application entry and decodes their icons. Not measured.

**The bar for stage 1**, the same tool on the same machine:

- pacing off: opening and the next folder under 12 ms at the median, twice
  today's work, and no sample over a 60 Hz refresh (16.7 ms);
- as shipped: neither median more than one refresh above today's;
- `settled` equal to `first`: no empty card that fills in later;
- a scrollbar drag composes as many frames a second as today's.

Missing it stops the track and goes back to the maintainer, not on to stage 2.

## What it costs, measured (2026-12-20)

The same tool and machine, 20 of each, medians with the worst in brackets:

| Gesture | Pacing off, before | after | As shipped, before | after |
|---|---|---|---|---|
| Super opens Start | 5.9 (7.0) ms | 10.1 (10.9) ms | 18.1 (27.6) ms | 19.1 (21.4) ms |
| Right arrow, the next folder | 5.7 (6.5) ms | 9.8 (10.3) ms | 11.8 (47.5) ms | 15.8 (32.4) ms |
| Super closes it | 1.2 (4.7) ms | 5.0 (5.9) ms | 9.1 (16.1) ms | 17.8 (23.6) ms |

**The bar is met.** `settled` equals `first` throughout, and a drag of the
scrollbar from end to end in a quarter of a second shows 13 pictures of the
list where it showed 10 (`start_latency.py --drag`).

**With transparency on it is close to the edge**, and the bar did not cover it:
pacing off, opening takes 15.0 ms where it took 7.7, the next folder 13.1 where
it took 8.1. The shell draws the menu twice for its alpha, and toywm blends it.

**Start no longer draws while nothing moves.** Opened on a folder too short for a
scrollbar, the old one redrew for as long as it was open: the bar's tween ended
only by being read, and only drawing the bar read it.

## Who owns what

**toywm stays the one writer of `start-menu.conf`, and the one launcher.**

- `uconf_set()` rewrites the whole file, and its locks are the process's own.
  Two processes writing different keys would each put back the other's old
  value. The taskbar's pins are in that file too, and stay in toywm for now.
- The desktop's icons and the taskbar's pins launch programs as well, and
  Recent counts those launches. `open_app_line()` is the one place that does it.
- A program toywm starts has the desktop's environment, is reaped, and may take
  the focus (`wm_attention_launched()`) with no launch token needed.

So the shell READS the application entries, the settings and the store, and
ASKS for every change. It is told when the entries change or an app is pinned
(`WIN_EV_SHELL_NEWS`), and looks at the store's file again at each opening. When
the taskbar and the desktop move, the store and the launching move with them,
and toywm stops reading them (dropped 2026-12-23: "The desktop's icons", below). The store's one reader is `base/ustartstore.h`,
which the writer gives its way of writing.

**A row's right-click menu and its tooltip are toywm's own**, for now: the shell
says which app and where, and toywm opens the menu the taskbar's buttons use or
shows the tooltip after its delay. Both look and behave as they did, the menu's
four rows are all things toywm does, and it is two messages instead of five.

**The application list is built by both for now**, from one source:
`base/uappreg.h`, since a desktop-entry database names no widget and no window.

**Search** goes with Start whole: `start_search.c` and its settings index.

## The surface

**Start is a POPUP WITH NO PARENT** (`popup` and `shell` in `struct window`).
A client's menu already has what Start needs -- no chrome, on top, the
pointer's grab, a press outside that ends it and is swallowed, round corners, a
shadow, and no place on the taskbar, in Alt+Tab, in the saved geometry or in
what is kept over a desktop restart. The plan was a layer of its own, as
desklets have; that would have meant auditing every list of windows again. Two
things differ from a menu:

- **It is hidden, not destroyed** (`WIN_MINIMIZED`), so an opening waits for a
  frame and not for a window and its buffers.
- **The keyboard is its own from the press on**, before its first frame, so
  what is typed while it opens is typed into it. The window under it keeps the
  focus and its active title bar.

**Hidden, it is at the bottom of `windows[]`**, since the last entry is taken
all over for the window in front; it is not in `gui windows`, and it is not
counted where a new window's place is stepped from the last.

- **Granted to one process**: the one toywm spawned from that path
  (`wm_helper.h`, which the desklet host is on too) -- known by being toywm's
  child running that program, since it can ask before its spawn has reported its
  pid, and was then refused for good.
- **It is Start's from its create**, not by a request after it. Made an ordinary
  window first, it took the focus for a moment.
- **The desktop's helpers number their windows in a range of their own**
  (`wm_open_seq_for()`). A window's number is its place on the taskbar and what
  `struct wm_ref` finds it by, and an app keeps its own over a desktop restart:
  a helper that had connected first had taken some app's.
- **The compositor places it**, as it places every popup: the shell decides how
  big it is and never learns where the taskbar is.
- **Nothing is shown before the frame that answers.** An opening has a serial;
  the shell says READY for it and presents, and that frame shows it. An answer
  to an opening already over shows nothing.
- **toywm says when it ends**: a press outside, Super, another popup. A shell
  that has hung cannot keep its menu up, and one that does not answer an
  opening within 5 s of being told has it given up. Before that, an opening
  waits 20 s for a shell to be there to tell: a dead one's restart is not the
  time the next one has to answer in.
- **toywm's own shortcuts are matched before the key is sent**, where today the
  menu is offered it first and gives it back: a key cannot be given back across
  a process.
- **Glass**: the ground stays toywm's to paint, as Start's own glass with the
  app column's lighter band, and the shell's pixels go over it. Its card arrives
  with READY (`struct win_shell_ground`). With transparency on the shell draws
  the menu twice, on black and on white, for true alpha (`ugfx_unmix()`, the
  desklets' way): marked pixels alone left a light halo round every letter. With
  it off the menu is drawn once and nothing is blended.

### Start as cascading menus (2026-12-26)

With `desktop.start.layout=menu` the same surface holds a column of rows
(`start_cascade.c`) instead of the panel; Programs, Favourites, Documents and
Settings each open a menu beside it. KDE's Application Menu is the same choice
beside its Launcher, and Windows' Start was only this until XP.

- **A submenu is a popup of the shell's**, opened beside its row by the
  toolkit's menus (`uui_menubar_open_beside()`), so it scrolls, turns back at
  the screen's edge and takes the keys as every menu does. Its rows are made by
  `menu_rows.c`, which the desktop's right-click menu uses too.
- **A press on one is no press outside Start** (`wm_shell_over()`): it is
  another surface, and toywm would end the menu before the shell heard it.
- **It stands on the strip's edge** (`flush` in `struct win_shell_ground`),
  where the panel floats a gap above it.
- **Typing turns the column into the panel's search**, another size in the same
  place; toywm puts Start over its button again when a frame of it has a new
  size. Esc goes back.
- **Documents is read off the frame**, on a worker, as the menu opens.

## The protocol

All of it is refused, and logged once, from any process but the shell.

| Message | Direction | Carries |
|---|---|---|
| `WIN_REQ_DIALOG` with `WIN_DIALOG_SHELL` | to toywm | creates Start's surface |
| `WIN_EV_SHELL_START` | to the shell | open or over, and the opening's serial |
| `WIN_REQ_SHELL_START` | to toywm | READY (the next frame is it) or DONE (close it), and the serial |
| `WIN_REQ_SHELL_ROW` | to toywm | OPEN, MENU, TIP or UNTIP, the app and its row's rect |
| `WIN_REQ_SHELL_ACT` | to toywm | lock, exit, restart, shut down: the Leave page opens |
| `WIN_REQ_SHELL_SETTINGS` | to toywm | a setting to show, or a query for System Settings' find box |
| `WIN_EV_SHELL_NEWS` | to the shell | the entries changed, an app was pinned or unpinned, or the pop-ups changed |
| `WIN_REQ_DIALOG` with `WIN_DIALOG_SHELL_TOAST` | to toywm | creates a pop-up's surface (three) |
| `WIN_REQ_SHELL_TOAST` | to toywm | the card a pop-up's next frame shows (0: hidden), its close box and buttons |
| `WIN_REQ_DIALOG` with `WIN_DIALOG_SHELL_BAR` | to toywm | creates the strip's surface |
| `WIN_EV_SHELL_BAR` | to the shell | the band's size and place, its edge, out or slid away, drawn or not, the panel's insets |
| `WIN_REQ_SHELL_WIN` | to toywm | an ask of one window the strip lists (stage 4, below) |

**A launch names an APP, by a hash of its id, never a command line.** toywm
starts its own entry for it, so the shell cannot ask for a program no entry
names. All of it is honoured only while Start shows.

## When it runs

**From sign-in, for as long as the desktop does** (picked 2026-12-20), where
the desklet host runs only while there is a desklet. Every press of Start is
then equally quick, and the shell could not come and go once the taskbar is in
it. The price is its memory with Start closed: the two buffers alone are about
4 MB at 100 %.

## When the shell is not there

- **Start pressed while it is down is owed**, as an added desklet is, and opens
  when it has connected.
- It is restarted after a death. Three within ten seconds of starting stop it
  until the next press; only the log says so.
- **Restart, Shut down and Lock do not need it**: the Leave page, the lock
  screen, Super+L and the Start button's right-click menu stay in toywm.
- No shell in the greeter: the sign-in screen has no Start.
- It is not kept over a desktop restart (`wm_keep_never()`): the next desktop
  starts its own.

## Testing

The rows are the shell's to tell: it answers `diag start menu` in its window's
coordinates (`report.c`, `uapp_serve_diag()`), and `gui shell` says where toywm
has that window. `DebugConsole.menu()` puts the two together, so the tools
calling it did not change. On a real machine it is `guictl -p start menu`.

The move was held to 48 pictures of the menu before and after: three list
styles, transparency on and off, opened, searched, hovered, selected, scrolled.
Every row is where it was. With transparency off what differs is the shadow, by
at most 4 steps of 255, and some forty pixels on the corners.

Each stage also needs: the crash and the owed press driven for real; a check
that a stranger's request is refused; the picture compared with today's, glass
on and off; a hover over Start lighting nothing under it; and a scrollbar drag
timed with the work per motion counted.

## The tray's cards (stage 3a)

**Quick Settings and the network, volume, brightness, battery, keyboard
layout, remote desktop and drives cards are the shell's second surface**
(`cards.c`), created with `WIN_DIALOG_SHELL_CARD`: a popup with no parent,
hidden between openings, as Start's is. toywm keeps the tray's icons and
decides when a card opens, where it goes and when it ends (`wm_cards.c`).

**What real systems do.** Windows 11's tray icons are Explorer's and its
cards another process's, and each reads the audio and network state for
itself; plasmashell draws icons and cards both. SaunaOS splits as Windows
does for now, because the icons are drawn on the strip and the strip stays
toywm's until stage 4: **each process reads the state itself**, the card
only while it is up, so an idle desktop does no more work than before.

- **The card code moved nearly as it was.** Its `wm_flyout_dock()` answers
  (0, 0) in the shell, so every rect a card works out is in its window, and
  toywm docks the window at the tray's end of the strip, again whenever its
  size changes -- a page of Quick Settings is another size at the same corner.
  The rest of what a card asked of the compositor is answered in
  `card_wm.h`.
- **The cards are a small table** (`cards.c`), as they were rows of toywm's
  overlay table: Quick Settings first, so its Back is clicked before the page
  under it and drawn over it; the window is as big as the card on top.
- **Glass is the menus'**: the card is drawn square with its ground marked
  (`UUI_POPUP_GLASS_PX`), and the compositor rounds it, shadows it and shows
  the menus' glass through the marks, as for any client's menu.
- **The shell starts nothing.** What a card's buttons start -- System
  Settings on a page, Files on a drive, Task Manager, Disks, Screenshot --
  and Lock, the Leave page and the on-screen keyboard are asked of toywm
  (`WIN_REQ_SHELL_ACT`, `_SETTINGS`), which closes the card as it acts. The
  network's switch and Renew are asked of netd over its channel, and a
  per-app volume or a remote session's signal of privd, as toywm did.
- **The state is read twice, from one place.** The network through
  `net/unetview.h`, the battery through `base/upower.h`, the rest from
  settings; the traffic graph starts when the card opens, as Plasma's
  applet's does, rather than the shell waking once a second for ever.
- **toywm keeps** the icons and their wheel (volume, brightness), the
  drives' and battery's notices, the drive card's opening on an arrival
  (the shell closes it when it is left alone, since it sees the pointer),
  the Super+Space switcher and the sign-in screen's layout list, and its own
  copy of the flyout look for what it still draws -- the layout switcher,
  the emoji picker, snap layouts.
- **The reports**: `gui NAME --json` is the compositor's half (open, the
  icon, the facts behind it); `diag start cards NAME` the shell's, in screen
  coordinates -- the card's geometry is worked out from the window's place
  while it answers. `DebugConsole.card()` puts them together, so the tools
  calling `gui quick --json` did not change.

### The protocol

| Message | Direction | Carries |
|---|---|---|
| `WIN_REQ_DIALOG` with `WIN_DIALOG_SHELL_CARD` | to toywm | creates the cards' surface |
| `WIN_EV_SHELL_CARD` | to the shell | the card to show (`WIN_CARD_*`) or 0 when it is over, the serial, `WIN_CARD_F_ITSELF` |
| `WIN_REQ_SHELL_CARD` | to toywm | READY (the next frame is it), DONE, or SHOWS (turned to another card), the serial, the card |
| `WIN_EV_SHELL_PLACED` | to the shell | where the window was put, for its reports |
| `WIN_EV_SHELL_NEWS` `OSK` | to the shell | the on-screen keyboard went up or down |
| `WIN_REQ_SHELL_ACT` | to toywm | also Screenshot, Task Manager, Disks, the on-screen keyboard |
| `WIN_REQ_SHELL_SETTINGS` `FILES` | to toywm | Files on a folder |

### What was measured first (2026-12-20)

On the ASUS at 1920x1080, scale 100 %, with `tools/bench/card_latency.py`:
from the compositor taking the input to the composed frame that shows the
answer, 20 of each, medians with the worst in brackets.

| Gesture | Pacing off | Transparency on, pacing off | As shipped |
|---|---|---|---|
| Super+A opens Quick Settings | 3.0 (3.2) ms | 3.0 (3.2) ms | 14.0 (18.2) ms |
| Its Volume arrow, the page | 2.8 (3.9) ms | 3.8 (4.0) ms | 21.5 (34.5) ms |
| The page's Back | 4.4 (4.5) ms | 3.8 (4.5) ms | 21.7 (34.9) ms |
| Super+A closes it | 1.6 (1.6) ms | 1.6 (1.6) ms | 10.7 (17.4) ms |
| Super+N opens the clock's card | 2.8 (3.1) ms | 2.8 (3.0) ms | 11.2 (17.8) ms |
| Super+N closes it | 1.7 (1.8) ms | 1.7 (1.8) ms | 10.5 (16.5) ms |

A drag of the volume slider end to end in a quarter of a second showed 62
pictures with pacing off and 16 as shipped (`--drag`).

**The bar for stage 3a**, the same tool on the same machine, as Start's was:
pacing off, every opening and page under 12 ms at the median and no first
frame later than a 60 Hz refresh; as shipped, no median more than one refresh
above today's; `settled` equal to `first`; a slider drag shows as many
pictures as today's. Missing it goes back to the maintainer.

### What it costs, measured (2026-12-20)

The same tool and machine after the move, medians with the worst in brackets:

| Gesture | Pacing off, before | after | As shipped, before | after |
|---|---|---|---|---|
| Super+A opens Quick Settings | 3.0 (3.2) ms | 9.8 (11.0) ms | 14.0 (18.2) ms | 10.9 (20.3) ms |
| Its Volume arrow, the page | 2.8 (3.9) ms | 7.6 (9.5) ms | 21.5 (34.5) ms | 10.6 (23.8) ms |
| The page's Back | 4.4 (4.5) ms | 7.5 (8.1) ms | 21.7 (34.9) ms | 14.6 (22.6) ms |
| Super+A closes it | 1.6 (1.6) ms | 2.3 (2.5) ms | 10.7 (17.4) ms | 9.4 (17.7) ms |
| Super+N, the clock's card (still toywm's) | 2.8 (3.1) ms | 2.8 (3.0) ms | 11.2 (17.8) ms | 13.1 (17.0) ms |

**The bar is met**: no first frame past a refresh with pacing off, every median
as shipped at or under today's but the calendar's, which did not move, and a
drag of the volume slider shows 16 pictures as shipped, as it did, and 62 with
pacing off, as it did. With transparency on, pacing off, the numbers are
within 0.4 ms of these.

**The page's `settled` is later than its `first`, and it is not the card.**
Quick Settings with the brightness slider is taller than the volume page, so
turning to the page uncovers a strip of the desktop -- on the ASUS, a System
desklet. A desklet wholly covered by a window stops drawing (desklets-design),
and the card is a window now where it was an overlay: uncovered, the desklet
draws itself again with fresh figures 0.1 to 0.6 s later. The card's own answer
is one frame; caught by screenshots inside the guest, 2026-12-20.

## The clock's card (stage 3b, first half)

**The calendar and the notification list are the cards' ninth row**
(`calendar_card.c`, `notify_panel.c`, `WIN_CARD_CALENDAR`): opened by Super+N
or a click on the clock, which toywm hit-tests by `tray_clock_rect()`, ended as
the others are. The code moved nearly as it was; the card is drawn square and
opaque, and the compositor rounds and shadows it. Its durations menu, drawn
inside the card, keeps its hairline and has no shadow.

**What real systems do.** Windows keeps notifications in a service
(wpnservice, the notification platform) and the shell's flyout only shows
them; plasmashell IS the freedesktop notification server, so its history dies
with it unless written down. **SaunaOS follows Windows** (picked 2026-12-21):

- **toywm keeps the store** -- the rows, Do not disturb, each app's setting,
  whether a card may show, and what a row does when clicked (a file opened, a
  report, the sender answered). The pop-ups' callbacks stay C functions on the
  compositor's thread, and the eleven places that post one did not change.
- **It publishes a copy** after every change (`base/unotifyview.h`): a private
  shared object, `wmnotify/<pid>`, granted to the shell alone and opened from
  the compositor's pid, under a seqlock -- the clipboard history's shape
  (`base/uclip_page.h`). Private, not the account's: notifications are what
  other programs said to the person. The shell reads it when the card opens and
  when toywm says it changed (`WIN_SHELL_NEWS_NOTIFY`, sent only while the card
  is up), and the report reads it fresh.
- **Every change is ASKED** (`WIN_REQ_SHELL_NOTIFY`: open a row, its x, Clear
  all, Do not disturb, its durations), honoured from the shell only and only
  while the clock's card is up. A row's x shows it gone when the copy says so,
  one round trip later, never before.
- **The history outlives the shell**: killed with the card up, the card goes
  and the next shell shows the same rows.
- **The clock ticks in the shell**: its time is read at each of the table's
  ticks (every 100 ms while a card is up) and drawn when the second turns. The
  week's first day is read again on every setting changed, as uapp re-reads the
  locale.
- **The reports**: `gui calendar --json` and `gui notify --json` are toywm's
  halves (up, the clock's rect, unread, Do not disturb, the mark); `diag start
  cards calendar` and `diag start cards notify` the shell's, and
  `DebugConsole.json()` puts them together.

### What it costs, measured (2026-12-21)

On the ASUS at 1920x1080, scale 100 %, `tools/bench/card_latency.py`, 20 of
each, medians with the worst in brackets; "before" is the clock's card still
toywm's, measured after stage 3a.

| Gesture | Pacing off, before | after | As shipped, before | after |
|---|---|---|---|---|
| Super+N opens the clock's card | 2.8 (3.0) ms | 10.3 (11.0) ms | 13.1 (17.0) ms | 14.3 (34.5) ms |
| Super+N closes it | 1.7 (1.8) ms | 2.4 (2.5) ms | 10.5 (16.5) ms | 7.9 (17.6) ms |

**The bar is 3a's, and it is met**: with pacing off no first frame is past a
refresh and the opening is under 12 ms at the median; as shipped no median is
more than a refresh above before. The crossing to another process costs about
7.5 ms with pacing off, as Quick Settings' did (3.0 to 9.8 ms); as shipped,
pacing's own wait hides most of it.

Inside the card the picture is the old one but for its 64 corner pixels, with
transparency on and off, compared against the build before (the clock's own
digits masked); the shadow round it is the menus' now, at most 17 of 255 off.

## The pop-ups in the corner (stage 3b, second half)

**What real systems do.** Plasma gives each notification pop-up a window of
its own; mako draws every notification of a wlroots desktop on one
layer-shell surface. **SaunaOS follows Plasma** (picked 2026-12-21): the
compositor rounds, shadows and stacks each card, a gap between two is a real
gap, and a card's surface is the thing its timer is held by.

- **The store stays toywm's**, as the clock's card left it: `crash_notice.c`
  keeps the cards, their time, what each button does and every click.
  It publishes each card as it is to be DRAWN -- its words, its buttons'
  labels and looks, its time left, which button is lit -- in the history's
  object (`struct notify_view_toast`, `base/unotifyview.h`), never what a
  button does. A picture card's picture is measured from the file's header
  there and decoded by the shell, off its loop.
- **Three surfaces, made at the shell's start and hidden between cards**
  (`WIN_DIALOG_SHELL_TOAST`, `toasts.c`). The shell names the card the next
  frame of one shows, with its close box and buttons (`WIN_REQ_SHELL_TOAST`),
  and toywm shows that frame, stacked where the card goes (`wm_toasts.c`). A
  card dropped from the store is hidden at once, before the shell has heard.
- **PASSIVE: input stays the compositor's.** A surface is a popup with no
  parent and no grab, so the pointer and the keys go past it as past a
  tooltip, and it is never focused or raised. toywm hit-tests the cards with
  the rects the shell sent and acts, as it did when it drew them; the shell
  learns of a hover from the view. **Wayland differs** -- a layer-shell
  surface gets its own pointer -- and SaunaOS does not follow it here: that
  would have needed a surface that takes the pointer but never the focus, a
  new rule in every place input is routed, for a card with five buttons. A
  lit button costs a round trip, under a frame.
- **Drawn the same, by one library** (`ui/utoast.h`): the shell draws a card
  with it, and toywm measures with it whether a sentence fits and how wide a
  picture is fitted, so the two cannot disagree.
- **Over the menus** (`layer_of()`), as the compositor's own card was drawn,
  in no `gui windows` and on no taskbar; `gui state`'s `notice` describes them
  as before.
- **The cards outlive the shell**: killed with one up, it goes, and the next
  shell shows it. A shell given up after three quick deaths is not asked back
  by a card -- a crashing shell would post its own crash card and loop -- so
  the cards wait for the next press of Start.

Inside each card the picture is the old one, compared against the build
before for six cards (an info card, a client's with three actions and a
wrapped sentence, a button and a close box lit, one that stays, a
screenshot's): the corners differ, as the clock's card's did (the popups'
radius, at most 59 of 255), and the shadow by at most 4 of 255. The old build
left a close box lit on a card that came up where the last one was closed;
this one does not.

### What it costs, measured (2026-12-21)

On the ASUS at 1920x1080, scale 100 %, `tools/bench/card_latency.py --toasts`,
20 of each, medians with the worst in brackets; "before" is the compositor
drawing them, measured on the commit that added the bench.

| Gesture | Pacing off, before | after | As shipped, before | after |
|---|---|---|---|---|
| `gui toast` shows a pop-up | 0.8 (0.8) ms | 4.1 (5.4) ms | 42.1 (49.1) ms | 28.1 (46.2) ms |
| its close box shuts it | 0.6 (0.8) ms | 1.0 (1.2) ms | 25.8 (32.8) ms | 22.1 (31.9) ms |

**The bar is 3a's, and it is met**: with pacing off no first frame is past a
refresh and a pop-up shows in under 12 ms; as shipped neither median is above
before. The crossing to the shell costs about 3 ms; a close costs almost
nothing more, since the compositor hides the surface itself. As shipped, both
were slower than a card's opening before the move too -- pacing's wait, not the
drawing, which takes under a millisecond -- and are not explained further.

## The taskbar (stage 4)

**Picked 2026-12-21**: an ACTIVE surface, the window list as a SHARED VIEW,
and EMPTY GROUND while the shell is down.

**What real systems do.** Plasma's panel is a layer-shell surface of
plasmashell's; KWin sends it the pointer like any client's, and the task
manager learns of windows over `org_kde_plasma_window_management` and asks
for a change by the window's handle. wlroots bars do the same over
`wlr-foreign-toplevel-management` -- a handle per window, an event per field,
`done` closing a batch, and `set_rectangle` telling the compositor where the
window's button is, for the minimize animation. Explorer draws Windows'
taskbar and learns of windows from shell hooks. **SaunaOS follows Plasma for
the surface and differs for the list**: one object the compositor rewrites,
as the notification history is (`base/unotifyview.h`), because a restarted
shell then reads the whole list at once and nothing has to be replayed to it.

### The surface

**BUILT 2026-12-21 (step 3)**, behind a switch (`gui shell bar on|off`) with
a placeholder strip; **the switch went with step 4**, which made the shell's
strip THE strip from sign-in (`wm_shellbar.c`, the shell's `bar.c`).

- **One surface, the strip's band**, made at the shell's start
  (`WIN_DIALOG_SHELL_BAR`) and toywm's to place and size: the edge, the
  thickness, a side strip's width, the floating panel's inset, all from the
  settings toywm already reads for the work area. The shell hears its size
  and edge (`WIN_EV_SHELL_BAR`) and lays the strip out in it.
- **It takes the pointer, never the focus.** Motion, presses and the wheel
  over it go to the shell, as over any client's window, but a press there
  raises nothing and activates nothing: the window in front keeps its
  active title bar. A popup's grab still comes first. **That is the new
  rule in the input paths** -- the five places `wm_input.c` tests
  `taskbar_band_hit()` -- and the one 3b's pop-ups were kept passive to avoid.
- **Its layer is the strip's**: over windows, under menus and the shell's
  other surfaces, covered by a fullscreen window. In no `gui windows`, on no
  taskbar, not in Alt+Tab or the saved geometry. **As built it is never in
  the stack**: kept at the bottom of `windows[]`, minimized, as Start's
  surface is while hidden, so every walk of the windows passes it; the
  strip's own drawing puts its pixels over the ground, and the strip's
  input paths route the pointer to it. That is the strip's layer exactly,
  with no list of windows to audit again.
- **The whole band** (step 5): the pointer goes to the surface wherever it is
  on the band, the tray, the clock and the show-desktop strip included --
  the five places `wm_input.c` tests `taskbar_band_hit()` route it there, and
  the tray's end has no case of its own. Step 4 stopped at `tray_left()`,
  past which toywm drew and hit the tray over the ground the shell left.
- **Told, not asked** (`WIN_EV_SHELL_BAR`): the band's size and its place on
  the screen, the edge, whether it is out or slid away by auto-hide, whether
  toywm shows it, and the floating panel's insets in it, sent whenever one
  changes. The shell resizes its surface to the band; a frame of another size
  is not shown, so a strip moved to another edge shows its ground until the
  shell's answer comes.
- **Its pixels are ARGB over the ground** (step 4): with glass the shell
  draws the strip twice, on black and on white, and `ugfx_unmix()` gives
  each pixel its alpha, as Start's glass does -- alpha 0 is the ground's.
  Step 3's marked pixels (`WIN_GLASS_PX`) left a halo round every letter on
  glass. **Without glass it is drawn once**, on the bar's colour: what is
  still that colour is alpha 0, the rest opaque -- the same pictures, to 2
  steps of 255 (`strip_pictures.py`), for half the drawing.
- **A click's answer is drawn before it is asked** (step 4): the shell marks
  the window focused, or minimized if it was in front, and sends the click
  as that frame goes, so toywm composes the raise and the button in one
  frame -- asked first, the button changed a refresh after the window.
  Windows' taskbar answers at once the same way. toywm sends the list after
  every click, changed or not, so an ask that did nothing puts the truth
  back.
- **The ground stays toywm's**, as Start's does: the glass or plain bar, the
  floating panel's corners and shadow; the shell's pixels go over it. With no
  shell that is what is there (picked: empty ground, as Windows' and Plasma's
  strip is gone while explorer.exe or plasmashell restarts).
- **Auto-hide and Dodge windows stay toywm's**: it decides when the strip is
  out and slides the surface; the shell draws the same pixels wherever it is.
  The work area and the reserved edge are toywm's from the settings.
- **The inner edge's resize stays toywm's** -- a few pixels at a side strip's
  edge, before the surface gets the pointer, as a window's frame is.

### The window view

`base/uwinview.h`, an object of toywm's granted to the shell alone, a seqlock
with a `serial` that moves on every change, as `unotifyview.h` is:

- **A row per window the strip lists** (`taskbar_lists_window()`'s rule,
  which stays toywm's), in the strip's order (`task_rank`, which a drag
  changes, and which each row carries): its `open_seq` -- the number a request
  names, kept over a desktop restart -- title, app id and app key, state
  (focused, minimized, always on top), progress and its permille, badge,
  attention and when it began, and the owning program's path for the icon.
  Step 4 added its place in the stack among the rows (`z`: a group's button
  acts on its member in front) and its `group`.
- **Grouping, order and the overflow are the shell's**: it groups by `group`
  -- toywm's `taskbar_same_app()` as a value: the kernel's identity of the
  owning program, else its pid; not the app key -- keeps the order a drag
  made, and decides what does not fit.
- **Sized to the windows**: a list longer than the object is published in a
  new, larger one, named with a generation the NEWS carries
  (`WIN_SHELL_NEWS_WINDOWS`: its serial, and the generation in `mods`).
- **Rebuilt every frame, written only when a row differs** (`wm_winview.c`):
  step 2 rebuilt it when a caller marked a change, and a raise or the focus
  moving marked none -- harmless while toywm drew the strip, a stale button
  once the shell did. A new shell gets a new object, and is always told: it
  reads nothing before that NEWS, which names the object.

### The requests

All refused, and logged once, from any process but the shell; a window is
named by its `open_seq`, so a request for a window gone since -- or one the
strip does not list -- is a no-op. All are `WIN_REQ_SHELL_WIN`'s
(`WIN_SHELL_WIN_*`): the first six built in step 2, the rest in step 4.
Every rect is in the band, its corner 0,0, so a slide moves none of them.

| Request | Does |
|---|---|
| CLICK | the click on a window's button (`taskbar_activate()`): activate it, or minimize it if it is in front. With Shift down at the press, a new window of its app instead |
| ACTIVATE, MINIMIZE, CLOSE, CLOSE_APP | as named; CLOSE_APP is Close all windows |
| RECTS | a button's rect per window, in the strip's order, sent when a layout moves one: `WIN_RECT_FIRST` starts a set, `WIN_RECT_START` is the Start button's box (where Start opens from), `WIN_RECT_HIDDEN` a window behind the overflow button, with that button's rect. The minimize's target, a drag-and-drop's hover raise, Start's place and the overflow list's windows |
| LAUNCH | a pin's app by its hash, as Start's OPEN; or (c 1) a new window of window b's app -- a middle click |
| ORDER, PIN_ORDER | the order a drag made, one message a button (`WIN_ORDER_FIRST`, `_LAST`, `_GROUP`): the windows' ranks, and the pins' in `start-menu.conf` |
| MENU | one of toywm's menus at a button's rect or the pointer: a group's window list (its left click), a window's, a group's or a pin's jump list, the overflow button's list, Start's tools, the strip's options (`WIN_BAR_MENU_*`) |
| TIP, UNTIP | a tooltip after toywm's delay over a rect: a window's title, a group's name and count, a pin's app, the overflow's count -- the first two not while the peek shows those windows |
| PEEK | the thumbnails of a button's windows from its rect, toywm drawing them after its delay; `WIN_PEEK_CLOSE` shuts it at once (a press) |
| START | a press on the Start button: Start opens, or closes |
| TRAY | a press on a tray item (step 5), b a `WIN_TRAY_*`: a card's item opens its card or closes it when it is the one up, the keyboard's toggles it, the show-desktop strip shows the desktop or puts it back |
| TRAY_RECTS | each item's rect (step 5), b its `WIN_TRAY_*`, sent in the tray's order when the layout moves one, `WIN_RECT_FIRST` starting a set: the tray's whole box (`WIN_TRAY_ALL`), each item shown -- one folded into Quick Settings' button has the button's -- and the show-desktop strip. What the cards, the on-screen keyboard and the layout switcher anchor to, and what `gui` reports |

**toywm tells the shell, besides the band** (`WIN_EV_SHELL_STRIP`): the bar's
thickness and a side strip's width (a drag's while the edge is dragged), and
`WIN_STRIP_*` -- the float setting, glass, the numbers while Super is held,
the overflow list up (its button lit), a wide side strip (the tray packs by
the same answer). Where the tray starts was told too until step 5 made the
tray the shell's. The pins changed is a
NEWS (`WIN_SHELL_NEWS_TBPINS`), sent once toywm's write of the file has landed
(`wm_conf_writing()`): the shell reads the store again. **Super+number** is
`WIN_EV_SHELL_NTH`: the shell does what a click on its Nth button does.

### The buttons (step 4)

**BUILT 2026-12-21.** The buttons, the pins and the Start button are the
shell's, laid out (`taskbar_layout.c`) and drawn (`taskbar_draw.c`) on the
strip's surface (`bar.c`), moved from toywm's `wm_taskbar.c` and
`wm_render.c` whole -- the one layout for every combination of the settings,
the labels fitted, the floor width and grouping, the overflow button, the
pins leading the strip, a centred Start, every edge and the wide side strip's
rows; the pills, the focus and minimized looks, hover and press, the badges,
the progress bar and its busy sweep, the attention flash, the Always on Top
pin, Super's numbers, Start's three looks and its lit state, a dragged
button's lift and the others' glide. toywm's copies are gone.

**What toywm keeps**: the band and the panel in it, the ground (glass or the
bar, a floating panel's shadow), the work area, auto-hide and the inner
edge's resize, which windows the strip lists and which are one app's, what a
click does to a window, the menus, the tooltip and the peek, the pins' store
and its writes, Super's timer, and (until step 5) the tray's end. `gui taskbar` is its half;
`diag start taskbar` the shell's; `DebugConsole.taskbar()` merges them under
the old keys.

- **A drop is taken at once in the shell's own copy** (`winlist_order()`,
  the store's order in memory), so the row does not glide back to where it
  was while toywm ranks the windows and writes the file.
- **The shell's half of a report must be this frame's**: it names the view's
  serial, the band, the edge, the tray's start, its settings and the pins'
  order, and the merge asks again until they are toywm's.
- **`gui sync` asks the strip's surface too, when the pointer is on it**:
  a click there shows on the strip, which is another process now. Not
  always: a shell a test has stopped held every sync to its timeout.
- **With no shell the strip is its ground** (picked: empty ground) -- and
  since step 5 the tray with it. Super+number then does nothing; the Start button's tools menu is
  out of reach with it (Super+L and the Leave page are not).
- **A dragged button's shadow is the shell's own**, a soft one drawn into
  its surface: toywm's shadow is the compositor's to cast, and the design
  accepts the difference.
- **Held to the pictures**: `tools/tests/manual/strip_pictures.py`, twelve
  looks of the strip on the build before and after.

### The tray (step 5)

**BUILT 2026-12-21.** The tray's icons, the clock and the show-desktop strip
are the shell's (`tray.c`): laid out by toywm's right-to-left walk, moved
whole -- the clock rightmost, the items from the last registered leftwards,
a wide side strip's icons packed into rows, Quick Settings' button with its
members drawn in it -- drawn on the strip's surface after the buttons, in
both of glass's passes, and hit by the shell. The hover and the pressed
grounds, the accent square, the battery's ink, the clock's lines and its
mark: the same pixels (`strip_pictures.py`, which compares the tray now, but
for the clock's box). toywm's `wm_tray.c` drawing, layout and item store and
the icon code of its `*_popup.c` files went in the same change, and the files
it left empty with them: `volume_popup.c`, `brightness_popup.c`,
`remote_popup.c`, `tray_slider_popup.c`, `wm_quick.c`.

**THE SHELL COMPUTES EACH ICON** (picked 2026-12-21), from facts it reads
itself -- the shape of Windows' explorer and Plasma's plasmashell, which work
out their own system icons while the window manager knows nothing of them.
The cards already read most of them, so the tray reads theirs:

- the battery's glyph in tenths and its bolt (`battery_card.c`'s reading of
  `base/upower.h`), amber or red when low, deeper on a light strip;
- the network's state (`net/unetview.h`, `network_card.c`), and while netd
  asks for an address its connecting frames, every 150 ms, still with
  animations off;
- the speaker by the volume's level, the sun where there is a backlight, both
  from the cards' sliders; a wheel notch over either steps that level, the
  card's debounced write -- over Quick Settings' button, the volume, as it did;
- the drives' item while a stick or an image is in, the remote one while
  somebody is connected, lit in the accent while one sees the desktop;
- the active layout's code, upper-cased, hidden with fewer than two;
- the on-screen keyboard's, and Quick Settings' grouping
  (`desktop.tray.quick`), each item's `desktop.tray.*`;
- the clock's time, date and a wide column's weekday in the locale, and its
  mark from the notification history (`base/unotifyview.h`: unread rows, Do
  not disturb). toywm tells the shell of every change to the history now, not
  only with the clock's card up (`WIN_SHELL_NEWS_NOTIFY`, owed until taken).

**What a press does stays toywm's** (`WIN_SHELL_WIN_TRAY`, on the press, as
it acted): a card's item asks `wm_cards.c`, which still owns when a card is up
-- the second press on the open card's item closes it, another item opens its
own; the keyboard's toggles it; the strip calls `wm_show_desktop_toggle()`,
as Super+D does. Two presses toywm routes itself:

- **A press on a card's item with a card up, or a client's menu, goes to the
  strip first** (`wm_cards_click()`, by its copy of the rects below): the
  card's press-outside would close it and the shell's ask open it again, and a
  menu's grab would swallow it.
- **The wheel with a card up**: the card's grab takes it, but over the strip
  it goes to the strip, so the speaker still steps the volume.

**The rects go back** (`WIN_SHELL_WIN_TRAY_RECTS`) after a frame that moved
one, band-relative as the buttons' are, and toywm keeps a copy: the cards dock
by it, the on-screen keyboard and the layout switcher anchor to their items,
and `gui` reports from it (`tray` and `tray_hidden` in each card's report, the
clock's rect, `tray_x` and the show-desktop strip in `gui taskbar`). Before
the first set, and with no shell, there are none: the switcher falls back
(`tray_fallback_rect()`), the cards dock at the strip's end as before.

**What toywm keeps**: the battery low notice, the drives' notices and a
stick's card opening itself -- asked of `desktop.tray.usb` itself, since the
item for that stick may be a frame behind -- the network's state for the
sign-in screen, Super+Space's switcher and the sign-in screen's list, the
on-screen keyboard, Super+D and Super+A, and the notification history.

- **The card goes with its item**: the shell ends a battery, remote or drives
  card as its item goes, and Quick Settings as it is ungrouped -- on the
  change, not while the item is hidden: a stick's card opens itself as the
  stick arrives, and the list its item is drawn from may be a poll behind.
- **Its ticks**: the facts with no generation to wait on -- the network, the
  remote sessions, the drives -- each second, as toywm read them, the clock
  set at the same tick; the network's frames only while it connects. toywm's
  once-a-second clock and its animation wake-ups went with the drawing.
- `WIN_EV_SHELL_STRIP` no longer says where the tray starts (`b` is 0).
- The bell's count badge had had no caller since the clock took the
  notifications (stage 3b), and did not move.
- **Its report** is `diag start taskbar`'s `tray_x`, `tray_pressed`,
  `show_desktop`, `tray` (each rect as sent), `clock` and `items` (what each
  icon shows); `diag start cards battery` adds the glyph and ink, `notify` the
  mark. `DebugConsole.taskbar()` and `.card()` merge them under the keys
  toywm's `gui` reports carried.

### The bar

Today's strip timed on the ASUS first (step 1, below); held to 3a's bar:
with pacing off, a click answers in under 12 ms at the median and no first
frame is past a refresh; as shipped no median above today's; a drag of a
button shows no fewer pictures. Missing it goes back to the maintainer.

### What was measured first (2026-12-21)

On the ASUS at 1920x1080, scale 100 %, with `tools/bench/taskbar_latency.py`,
20 of each, medians with the worst in brackets, toywm drawing the strip:

| Gesture | Pacing off, first | settled | As shipped, first | settled |
|---|---|---|---|---|
| a click activates the window behind | 2.4 (2.7) ms | 7.2 (7.7) ms | 11.7 (19.9) ms | 15.6 (34.8) ms |
| a click minimizes the one in front | 0.6 (0.6) ms | 247.9 (252.2) ms | 14.2 (21.5) ms | 245.0 (266.7) ms |
| a click restores it | 0.6 (0.6) ms | 77.1 (94.2) ms | 11.4 (17.9) ms | 90.3 (115.2) ms |

- **A minimize's and a restore's `settled` is the window's animation**
  crossing its button, not the strip; `first` is the button.
- **A drag of one button over the other and back in a quarter of a second
  showed 58 pictures of the pair**, every one of ten (pacing off).
- An activation's `first` is later than a minimize's because the window's
  raise is composed with it.

### What it costs, measured (2026-12-21)

The same tool and machine, the shell drawing the strip, with the two changes
above (one pass without glass, a click's answer drawn first); "as built" is
before them:

| Pacing off | toywm | as built | optimised |
|---|---|---|---|
| a click activates, settled | 7.2 (7.7) ms | 7.9 (8.9) ms | 6.2 (6.5) ms |
| first frames past a refresh, all three gestures | 0 of 60 | 0 of 60 | 0 of 60 |
| a drag's pictures in a quarter second | 58 | 50 | 52 (49-53) |

- **The work is met and bettered**: a click is under the 12 ms bar and
  faster than toywm's own strip.
- **As shipped, 20 samples cannot tell two builds apart**: two runs of the
  optimised build gave activate, minimize and restore medians of 15.6, 10.9,
  10.8 ms and then 7.7, 18.2, 9.6 ms -- each click lands somewhere in the
  refresh. toywm's 11.7, 14.2, 11.4 ms are inside that spread. The bar's
  as-shipped half needs many more samples to mean anything; pacing off is
  the comparison.
- **A drag shows 52 pictures where toywm's showed 58**, both far past the
  15 a 60 Hz screen shows in that time. Not explained; shipped as it is
  (maintainer, 2026-12-21).

**The row of first frames above says nothing about the shell's strip** (found
in step 6). The bench sent a click as one step, and once the strip was the
shell's its frame for the pressed look came just after the release and was
counted: `first` read 0.1 ms. The bench holds the button 100 ms now and counts
only what the release brought. An activate's `settled` was the answer all
along, and stands.

**With the tray the shell's too** (step 6), the same machine, pacing off, 12
of each button's gesture and 20 of the clock's; "step 4" is `961b0ec38`, the
tray still toywm's:

| Pacing off, first | step 4 | step 5 |
|---|---|---|
| a click activates the window behind | 6.6 (7.2) ms | 6.4 (7.1) ms |
| a click minimizes the one in front | 6.0 (6.6) ms | 5.9 (6.4) ms |
| a click restores it | 5.7 (6.1) ms | 5.7 (6.0) ms |
| a click on the clock opens the calendar | 4.6 (4.8) ms | 4.5 (4.8) ms |
| ...and shuts it | 2.4 (2.7) ms | 2.6 (2.9) ms |

- **The bar is met**: every answer under 12 ms, none past a refresh, and as
  shipped the clock's card is up in 8.8 (14.4) ms and gone in 5.9 (11.1).
- **The press's trip through the shell costs nothing that shows**: a click on
  the clock went to toywm alone in step 4, and goes to the shell and back now.
- **A drag shows 52 (49-53) pictures**, as after step 4.
- **Idle, the clock ticking and three desklets up, the desktop uses half**:
  over two minutes toywm 0.23-0.26 s of processor in step 4, toywm 0.10 and
  the shell 0.02 in step 5.

## The desktop's icons (stage 5)

**Picked 2026-12-23**: toywm KEEPS THE WALLPAPER, the icons are REBUILT ON THE
FILE MANAGER'S VIEW (`ui/uui_fileview.h`), and APPS ARE STARTED BY TOYWM. The
desktop looks and behaves as it does now.

**What real systems do.** Explorer's desktop is the list view its folder
windows use, over the folder's own files. Plasma's is a containment of
plasmashell's that draws the wallpaper and, in Folder View, the icons; KWin
knows it as a window of the desktop type, under every other. **SaunaOS follows
Explorer for the view and differs from Plasma for the wallpaper**: toywm needs
the picture itself, for glass, the lock and sign-in screens (which have no
shell) and live backgrounds, and it stays up while the shell is down.

### The surface

- **One surface, the work area's size**, made at the shell's start, never in
  the stack, as the strip's is: `draw_desktop_visible()` draws it where it
  draws the icons today, over the wallpaper and under every window and desklet.
- **Its pixels are ARGB, and only what has ink is blended.** toywm finds that
  out from the pixels, in tiles, over the rect each frame damaged: a list of
  rects sent beside the frame could be wrong, and blending a screen of nothing
  would cost every frame a dragged window uncovers.
- **It takes the pointer wherever the bare desktop is under it**, and the keys
  while no window has the focus, which is when the desktop has them today.
- **A drop on it is a drop on a client's window**: the desktop's own cases in
  `wm_dnd.c` go.
- Two buffers of the work area: about 16 MB at 1920x1080.

### The view

What `uui_fileview` has to learn, each off unless asked for, the File Manager
drawing the same pixels as before:

- **Icons placed by hand**: a cell for each item, kept by file name through
  the caller; an item with no saved cell takes the first free one, down the
  columns; one saved off the screen is shown inside it and its saved cell kept.
  The rules are pure and go into `base/` first, toywm on them, so that they are
  proved before anything moves.
- **A drag that ends on the view's own ground moves the icons**, drawn under
  the pointer in the formation they were in.
- **Over a picture**: no ground, white shadowed captions, glass for the hover,
  the selection and the band.
- **A launcher's name and icon** in place of its file's.

**As built it is a fourth MODE** (`UUI_FILEVIEW_DESK`), not options on the icon
grid: that one scrolls, wraps and paints its ground, and shares nothing of this
but the listing, the selection and the drag. So the File Manager's grid was not
touched. Three things are the File Manager's now, not toywm's: Ctrl on a
selected icon lets it go, an arrow key goes to the nearest icon that way, and a
press on the bare desktop clears the selection at once and not at the release.

**Every change says what it changed**, a held drag's too, where the toolkit's
other widgets are repainted whole while a button is down: the surface is as big
as the screen and drawn twice for its alpha.

### The surface, as built (step 4, 2026-12-23)

**In the toolkit**, three things only an app's FIRST window could do are any
window's now, each a flag of `uapp_window_desc`:

- **`UAPP_WIN_ALPHA`**, a see-through window: the toolkit paints the frame onto
  black in the window's own buffer and onto white beside it, and unmixes them.
  One white buffer for the process, so the surface costs its two frames and one
  more of the work area: about 24 MB at 1920x1080, not the 16 above.
- **`UAPP_WIN_PARTIAL`**, a repaint of what changed: the main window's partial
  frame, for either kind of window. **A press, a held drag and a drop are bounded
  too, where the widget says so**: a `damage` op answering 2 speaks for any
  pointer input, 1 for a hover alone, as every widget's did. Only the desktop
  mode answers 2. A key still repaints the whole.
- **`UAPP_WIN_FILE_DRAGS`** (`uapp_drag.c`): opt-in, or the Open/Save dialog
  would light a folder under a drag and then do nothing with the drop.

**In toywm**, `wm_shelldesk.c`, beside `wm_shellbar.c` and of its shape: adopted
into `WM_SHELL_DESK`, never in the stack, a frame of another size than the work
area not shown and taking no input. It is asked at the end of the walks, where
the bare desktop is what is left (`wm_shelldesk_at()`), and has the keys while no
window has the focus, told with the `WIN_EV_FOCUS` a window gets. Its own menu
takes them first, which `wm_key_target()` cannot find: it looks from the window
that has the focus.

**The ink** is found where a present's damage is taken: 32-pixel tiles, each
read for an alpha above 0. `draw_desktop_visible()` blends the inked ones ONCE
PER RECT it has just painted the wallpaper in, never over their bounding box as
toywm's own icons are drawn: that box covers ground an earlier frame blended them
on, and a second blend darkens every soft edge.

**The drag image** is toywm's as for any client, but not over the desktop the
icons came from: the view draws them carried, in the formation they stood in.
**The surface lies under every window and its toolkit cannot see one**, so while
an icon carried from it is over anything else, toywm gives it the moves and the
release as from nowhere (`wm_dnd_off_desk()`): the icons go back to their cells,
and a drop on a window is not also one on the folder behind it. Its Esc is its
own whoever has the focus, which a press on it never took.

The shell makes the surface when it is told a size (`WIN_EV_SHELL_DESK`).

**Not timed.** A partial frame still copies the shown frame round its rect
(`surf_seed_back()`), 8 MB at 1920x1080 for each motion of a drag. If step 6
misses its bar that is the first thing to look at: copy only what the last frame
changed, GTK's buffer age.

### The move, as built (step 5, 2026-12-23)

toywm's icons, thumbnails, verbs and desktop menu are gone, and the switch with
them; `desktop.c` there is the version text and the wallpaper's poll. In the
shell, `desk.c` (the surface, what is heard on it, the reports), `desk_items.c`
(the folder, the kept places, the settings), `desk_thumbs.c`, `desk_verbs.c`
(open, the clipboard, drops, delete, new, rename, Undo), `desk_menu.c`,
`desk_bin.c` (`trash expire`) and `desk_work.c`:

- **ONE QUEUE OFF THE LOOP** (`desk_work()`): a listing asked for after a rename
  sees it. The listing reads the folder, every launcher and the kept places, and
  is installed with the view's in one step, never under a drag; one asked before
  an icon was moved by hand is asked again.
- **Only the compositor may watch a folder**, so it says what moved
  (`WIN_SHELL_NEWS_DESK`: the folder, the bin, the thumbnails, a setting), and
  with it whether there is a desklet and whether they are being edited, which the
  menu shows. A new shell is told all of it.
- **Asked of toywm**: an application by its hash (`WIN_SHELL_WIN_LAUNCH`), Add
  widget and Edit widgets (`WIN_SHELL_WIN_WIDGET`, `_WIDGET_EDIT`). Start's "Add to
  desktop" goes the other way (`WIN_SHELL_NEWS_LAUNCHER`): the file is the shell's.
- **A PRESS OR A KEY ON THE DESKTOP IS THE PERSON LAUNCHING**
  (`wm_attention_launched()`): it focuses nothing, so a folder opened from it while
  a window had the focus would have been kept behind that window.
- **Its menu has the keys whichever window has the focus** (`wm_shelldesk_menu()`),
  for the same reason. It is the toolkit's menu, as toywm's was.
- **Delete asks in a message box** of the shell's, with a taskbar button, where
  toywm's question covered the desktop.
- **In the toolkit**: a drop target may say the drag image's whole line, taken or
  refused (`drop_says`: "Open with Paint", "Notepad can't open .png files"), and a
  refused drop puts the icon back; an item with a label is renamed by it; a drag
  is let go where the RELEASE is, not where the last motion heard was; what is
  carried is seen through, and without its caption over a target.

**It found a bug of the C runtime's**: `sys_spawn_argv()` laid its arguments out in
one static buffer, and two threads starting programs at once gave one the other's
(`thread_test.c`).

### Who does what

- **The shell**: the folder's listing, the thumbnails, the menu, rename, the
  clipboard, Undo, and the file work, as `cp`, `mv` and `trash` run from it --
  the File Manager's way.
- **toywm**: the wallpaper and the version text, starting an app (a launcher
  is asked for by its hash, as Start's rows are), Add widget and Edit widgets.
  It stays the one writer of `start-menu.conf`: it still launches for the
  keyboard shortcuts and the jump lists, so moving the store would only have
  turned the asking round. **This replaces the plan above**, under "Who owns
  what", of the store and the launching moving too.
- **With no shell there are no icons**, and the wallpaper stands.

### The bar

Stage 4's: with pacing off an answer in under 12 ms at the median and no first
frame past a refresh, and a drag and a band showing no fewer pictures than
today's. Missing it goes back to the maintainer. `tools/bench/desktop_latency.py`
measures it.

### What it costs, measured (2026-12-25)

On the ASUS at 1920x1080, scale 100 %, pacing off, 20 of each, medians with the
worst in brackets. "toywm" is 4afc45726, whose `toywm` is `733fbe462`'s to the
byte; "as built" is c5ed910c7; "now" is with the menu's change (a794dd04d):

| Pacing off | toywm | as built | now |
|---|---|---|---|
| a press selects an icon | 1.9 (3.3) ms | 3.8 (4.1) ms | 3.8 (4.0) ms |
| a click clears it | 4.4 (5.3) ms | 1.9 (1.9) ms | 1.9 (2.0) ms |
| a right click opens the menu | 0.7 (1.3) ms | 15.3 (15.9) ms | 6.3 (6.3) ms |
| Esc shuts it | 4.8 (5.0) ms | 12.5 (16.0) ms | 10.7 (10.8) ms |
| a drag's pictures in a quarter second | 62 | 60 | 60 (59-61) |
| a band's | 37 | 36 | 37 (36-37) |

- **The menu missed the bar as built.** Each change of it -- opened, a row lit,
  shut -- repainted the whole see-through surface, twice for its alpha. It draws
  its own surfaces alone now, and every answer is inside the bar.
- **A drag shows 60 pictures where toywm's showed 62**, both far past the 15 a
  60 Hz screen shows in that time; the taskbar's shipped at 52 for 58.
- **As shipped** the medians are the wait for the refresh: the menu 13.0 (22.1)
  ms, where toywm's was 7.0 (30.6) and as built 22.5 (31.5).

## Stages

1. **Start and search.** In this order, each building and passing on its own:
   1. **BUILT 2026-12-20.** `gui watch` stamps a change with the time since the
      last injected input (`in_us`), and `start_latency.py` times Start by it.
   2. **BUILT 2026-12-20.** The application list into `libbase`
      (`base/uappreg.h`, toywm's `gui_apps.c` before), toywm on it.
   3. **BUILT 2026-12-20.** The host, the surface and the messages, with a plain
      card only `gui shell open` shows (`wm_shell.c`, `deskshell_test.py`).
   4. **BUILT 2026-12-20.** Start and search moved over, the old ones deleted in
      the same change: two Starts would drift.
   5. **BUILT 2026-12-20.** The tests, then the measurement above on the ASUS.
2. **Decide.** Stage 1 met its bar, and stage 3 is picked (2026-12-20).
3. **The cards over the strip, and the notifications.** Built in two halves:
   3a, the cards (**BUILT 2026-12-20**, above); 3b, the calendar with its
   notification list and the pop-ups in the corner. 3b is two commits
   (picked 2026-12-21), the store staying toywm's: the clock's card
   (**BUILT 2026-12-21**, above), then the pop-ups on a passive surface of
   their own (**BUILT 2026-12-21**, above). Picked 2026-12-20: Quick Settings,
   the volume, brightness, network, battery, drives, keyboard layout and remote
   cards, the calendar with its notification list, and the pop-ups in the
   corner. THE TRAY'S ICONS AND THE CLOCK STAY with the strip until stage 4: they
   are drawn on it, and two programs drawing one strip is worse than either
   alone. A click on one asks the shell to open its card. Known before starting:
   - `wm_quick.c`, `wm_flyout.c`, `tray_slider_popup.c`, the `*_popup.c` cards,
     `wm_notify.c` and `crash_notice.c`. The cards read no window list;
     `wm_notify.c` looks a sender's icon up in it, and `crash_notice.c` looks for
     the Installer and force-quits what Leave could not close.
   - A card is placed by its icon, where Start has one place, and Quick Settings
     opens the others as pages. Sliders are dragged, which Start's bar is too.
   - The corner's pop-ups are PASSIVE: no grab, no keys, and up beside anything.
     Start's surface is neither, so they need a kind of their own.
   - The sign-in screen has no shell, and shows the keyboard layouts' list.
   - Set the bar first, and time today's cards on the ASUS before moving them.
4. **The taskbar**, its tray and clock with it (picked 2026-12-21, above),
   in steps that each build and pass on their own:
   1. The bench, and today's strip timed on the ASUS (`taskbar_latency.py`).
   2. **BUILT 2026-12-21.** The window view and the requests, toywm
      answering them; the strip still toywm's, so nothing on the screen
      changes (`deskshell_test.py`, `uwinview_hostcheck.py`).
   3. **BUILT 2026-12-21.** The strip's surface: the kind, its ground, its
      place, the pointer routed to it; drawn by the shell only when asked
      (`gui shell bar`, `deskshell_test.py`).
   4. **BUILT 2026-12-21.** The buttons, the pins and the Start button moved
      over, toywm's deleted in the same change; the switch gone
      (`deskshell_test.py`, `strip_pictures.py`).
   5. **BUILT 2026-12-21.** The tray's icons, the clock and the show-desktop
      strip moved over, the shell computing each icon; toywm's deleted in the
      same change (`deskshell_test.py`, `strip_pictures.py`).
   6. **BUILT 2026-12-21.** The tests (`taskbar_shell_test.py`: the shell
      killed or stopped under a press and a drag), then the measurement above
      on the ASUS.
5. **The desktop's icons** (picked 2026-12-23, above), in steps that each
   build and pass on their own:
   1. **BUILT 2026-12-23.** The bench (`desktop_latency.py`).
   2. **BUILT 2026-12-23.** The placement rules into `base/icon_place.h`, toywm
      on them (`icon_place_hostcheck.py`).
   3. **BUILT 2026-12-23.** The view: placed icons, over a picture, a launcher's
      name and icon -- a mode of `uui_fileview` in a file of its own
      (`ui/uui_fileview_desk.h`) (`desk_uitest.c`).
   4. **BUILT 2026-12-23.** The surface: its layer, its ink, the pointer, the keys
      and file drags routed to it; drawn by the shell only when asked (`gui shell
      desk`, `deskshell_desk_test.py`, `alphawin_uitest.c`).
   5. **BUILT 2026-12-23.** The icons moved over, toywm's deleted in the same
      change (`desktop_menu_test.py`, `desktop_drop_test.py`,
      `deskshell_desk_test.py`).
   6. **BUILT 2026-12-23.** The tests (`desktop_shell_test.py`: the shell killed
      under a drag, a rename and a band, or stopped under a press). They found
      that a drag outlived a source that died: let go over the next shell's
      desktop, or any window, its files went there. It ends with its source now,
      as a Wayland drag does with its `wl_data_source`.
   7. **DONE 2026-12-25.** The ASUS timed, both builds; the menu's repaint of the
      whole surface found by it, and gone.

## What it does not do

- **It is not a security boundary.** The shell runs as the person, and so does
  everything it can ask for. With every launch going through toywm it needs no
  right to start programs itself, so a sandbox becomes possible; that is not
  part of stage 1.
- No third-party panels, and no protocol for them.
