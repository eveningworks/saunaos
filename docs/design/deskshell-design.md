# The desktop shell as its own process: Start first

**Status: Partly built**

The Start menu, the tray, the taskbar and the desktop's icons are drawn by
the compositor, in its process and on its frame. This is the plan for moving
them into one program beside it, `/bin/wm/system/deskshell`, a part at a time.
Start and its search go first, alone; whether the rest follows is decided on
what Start costs on real hardware (picked 2026-12-20).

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
ASKS for every change: launch this entry, pin it, add it to the desktop. It
reads the files again when they change. When the taskbar and the desktop move,
the store and the launching move with them, and toywm stops reading them.

**The application list is built by both for now**, from one source:
`base/uappreg.h`, since a desktop-entry database names no widget and no window.

**Search** goes with Start whole: `start_search.c` and its settings index.

## The surface

**Start is a window with `shell = WM_SHELL_START`**, as a desklet is a window
with `desklet = 1`: hit testing, damage, popups, tooltips and the cursor shape
come with a row in `windows[]`. Everything that lists windows for the PERSON
skips it; `desklets-design.md` has the audited list, and the test is one helper
for both kinds, so a new lister cannot skip one and show the other. It stacks
where popups do.

- **Granted to one process**: the one toywm spawned from that path
  (`wm_pid_exec_is()`), as the desklet host is checked.
- **toywm says when and where.** Opening is an event carrying the Start
  button's rect, the dock area, the edge and whether Start is centred; the
  shell lays itself out and answers with a place and its first frame together
  (`WIN_DESKLET_WITH_FRAME`'s rule). Nothing is shown before that frame.
- **toywm says when it ends.** A press outside, Super, or another popup opening
  closes it there and then, and the shell is told. A shell that has hung cannot
  keep its menu on the screen.
- **The keyboard is Start's while it is up**, layer-shell's "exclusive". The
  window under it keeps its active title bar, as now. toywm's own shortcuts are
  matched BEFORE the key is sent, where today the menu is offered it first and
  gives it back: a key cannot be given back across a process.
- **Glass**: the pixel mark client menus use (`WIN_GLASS_PX`), read with
  Start's own opacity and style rather than the menus'. The mark carries a
  tint, so the app column's lighter band is a second tint.
- **The row's right-click menu** is the toolkit's, a popup anchored in Start's
  window. Today's is the compositor's, kept up by naming Start its parent.

## The protocol

Numbers are given when it is built. All of it is refused, and logged once, from
any process but the shell.

| Message | Direction | Carries |
|---|---|---|
| start open | to the shell | the button's rect, dock area, edge, centred |
| start closed | to the shell | why: outside, toggled, replaced |
| start card | to toywm | its window, where the card goes; shown with the next frame |
| start done | to toywm | close it: a row was run, or Esc |
| launch | to toywm | an app id; toywm's own entry is what runs |
| pin, unpin | to toywm | an app id, and Start or the taskbar |
| add to desktop | to toywm | an app id |
| action | to toywm | lock, exit, restart, shut down: the Leave page opens |

**A launch names an APP ID, never a command line.** toywm starts its own entry
for that id, so the shell cannot ask for a program no entry names. The two rows
that are not apps -- a setting, and "Show all in System Settings" -- carry an
argument, so they are two actions of their own.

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
  until the next press, and the crash notice says so.
- **Restart, Shut down and Lock do not need it**: the Leave page, the lock
  screen, Super+L and the Start button's right-click menu stay in toywm.
- No shell in the greeter: the sign-in screen has no Start.
- It is not kept over a desktop restart (`wm_keep_never()`): the next desktop
  starts its own.

## Testing

`gui menu --json` is what the Start tests read, from the code that lays the
menu out -- which will be another process. The shell claims a name of its own
in the diagnostic registry, as soundd has `snd`, and answers the same JSON, so
`DebugConsole.menu()` changes and the tools calling it do not. `gui sync`
already waits for the clients that input went to; it has to count the shell.

Each stage also needs: the crash and the owed press driven for real; a check
that a stranger's request is refused; the picture compared with today's, glass
on and off; a hover over Start lighting nothing under it; and a scrollbar drag
timed with the work per motion counted.

## Stages

1. **Start and search.** In this order, each building and passing on its own:
   1. **BUILT 2026-12-20.** `gui watch` stamps a change with the time since the
      last injected input (`in_us`), and `start_latency.py` times Start by it.
   2. **BUILT 2026-12-20.** The application list into `libbase`
      (`base/uappreg.h`, toywm's `gui_apps.c` before), toywm on it.
   3. The host, the surface and the messages, with a plain card.
   4. Start and search moved over, the old ones deleted in the same change:
      two Starts would drift.
   5. The tests, then the measurement above on the ASUS.
2. **Decide.** The tray and the notifications next, if stage 1 met its bar.
3. **The tray, Quick Settings, the flyouts, notifications.** No window list.
4. **The taskbar.** The window list as events (each window's title, app, state,
   progress, badge and attention), requests to activate, minimize, close and
   reorder, a reserved edge, and the peek thumbnails -- which the compositor
   should go on drawing, from a rect the shell names.
5. **The desktop's icons**, and with them the store and the launching.

## What it does not do

- **It is not a security boundary.** The shell runs as the person, and so does
  everything it can ask for. With every launch going through toywm it needs no
  right to start programs itself, so a sandbox becomes possible; that is not
  part of stage 1.
- No third-party panels, and no protocol for them.
