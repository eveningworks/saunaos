# The desktop shell as its own process: Start, the tray's cards and the clock's, the pop-ups

**Status: Partly built**

The Start menu, the tray, the taskbar and the desktop's icons were drawn by
the compositor, in its process and on its frame. This is the plan for moving
them into one program beside it, `/bin/wm/system/deskshell`, a part at a time.
Start and its search went first, alone, and were timed on real hardware; the
tray's cards followed (stage 3a, 2026-12-20), then the clock's card with the
notification history and the pop-ups in the corner (stage 3b, 2026-12-21).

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
and toywm stops reading them. The store's one reader is `base/ustartstore.h`,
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
  opening in 5 s has it given up.
- **toywm's own shortcuts are matched before the key is sent**, where today the
  menu is offered it first and gives it back: a key cannot be given back across
  a process.
- **Glass**: the ground stays toywm's to paint, as Start's own glass with the
  app column's lighter band, and the shell's pixels go over it. Its card arrives
  with READY (`struct win_shell_ground`). With transparency on the shell draws
  the menu twice, on black and on white, for true alpha (`ugfx_unmix()`, the
  desklets' way): marked pixels alone left a light halo round every letter. With
  it off the menu is drawn once and nothing is blended.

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

**BUILT 2026-12-21 (step 3)**, behind a switch: `gui shell bar on|off`, off
by default, hands the strip to the shell, which draws a PLAIN placeholder --
a flat button per window with its title, lit under the pointer, the focused
one marked, a click asking CLICK -- until step 4 moves the real buttons.
Off, nothing on the screen or in the input changes (`wm_shellbar.c`, the
shell's `bar.c`).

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
- **Told, not asked** (`WIN_EV_SHELL_BAR`): the band's size and its place on
  the screen, the edge, whether it is out or slid away by auto-hide, whether
  toywm shows it, and the floating panel's insets in it, sent whenever one
  changes. The shell resizes its surface to the band; a frame of another size
  is not shown, so a strip moved to another edge shows its ground until the
  shell's answer comes.
- **The ground is marked** as Start's is: a pixel with `WIN_GLASS_PX` set is
  the ground's, every other one drawn opaque over it.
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
- **Grouping, order and the overflow are the shell's**: it groups by the app
  key as `same_app()` does today, keeps the order a drag made, and decides
  what does not fit.
- **Sized to the windows**: a list longer than the object is published in a
  new, larger one, named with a generation the NEWS carries
  (`WIN_SHELL_NEWS_WINDOWS`: its serial, and the generation in `mods`).
- **Written once a frame, and only when a row differs** (`wm_winview.c`):
  whatever changes one marks the view -- the strip's damage does, so every
  change the strip shows does -- and the frame rebuilds the rows and compares
  them with what the shell holds. A new shell gets a new object, and is
  always told: it reads nothing before that NEWS, which names the object.

### The requests

All refused, and logged once, from any process but the shell; a window is
named by its `open_seq`, so a request for a window gone since -- or one the
strip does not list -- is a no-op. The first six are `WIN_REQ_SHELL_WIN`'s
(`WIN_SHELL_WIN_*`, built in step 2); the rest come with the steps that
need them.

| Request | Does |
|---|---|
| CLICK | today's click on a window's button (`taskbar_activate()`, the strip's own): activate it, or minimize it if it is in front. A group's button is the shell's to turn into a window |
| ACTIVATE, MINIMIZE, CLOSE, CLOSE_APP | as named; CLOSE_APP is Close all windows |
| LAUNCH | a pin's app, by its hash, as Start's OPEN |
| PIN_ORDER | the pins' order after a drag; toywm writes `start-menu.conf` |
| MENU | a button's menu or jump list, or the strip's, anchored at a rect (toywm's menus) |
| TIP, UNTIP | a tooltip after toywm's delay, at a rect |
| PEEK | the thumbnails of a button's windows, from its rect (toywm draws them) |
| RECTS | every window's button rect, in the strip's band, one per message, the first of a set dropping the last: the minimize animation's target, a drag-and-drop's hover (kept, and in `gui shell`, until step 3 reads them) |
| START, CARD, SHOWDESK | Start, a tray card or Show desktop, as a press on them does today |

**Super+number and the badges Super shows** are toywm's keys and the shell's
order: toywm sends the press and the hold (`WIN_EV_SHELL_BAR`), the shell
draws the numbers and asks ACTIVATE for the Nth.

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
   4. The buttons, the pins and the Start button moved over, toywm's deleted
      in the same change.
   5. The tray's icons, the clock and the show-desktop strip moved over.
   6. The tests, then the measurement on the ASUS.
5. **The desktop's icons**, and with them the store and the launching.

## What it does not do

- **It is not a security boundary.** The shell runs as the person, and so does
  everything it can ask for. With every launch going through toywm it needs no
  right to start programs itself, so a sandbox becomes possible; that is not
  part of stage 1.
- No third-party panels, and no protocol for them.
