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
- **Glass**: the pixel mark client menus use (`WIN_GLASS_PX`), read with
  Start's own opacity and style rather than the menus'. The mark carries a
  tint, so the app column's lighter band is a second tint.
- **The row's right-click menu** is the toolkit's, a popup anchored in Start's
  window.

## The protocol

All of it is refused, and logged once, from any process but the shell.

| Message | Direction | Carries |
|---|---|---|
| `WIN_REQ_DIALOG` with `WIN_DIALOG_SHELL` | to toywm | creates Start's surface |
| `WIN_EV_SHELL_START` | to the shell | open or over, and the opening's serial |
| `WIN_REQ_SHELL_START` | to toywm | READY (the next frame is it) or DONE (close it), and the serial |
| launch | to toywm | an app id; toywm's own entry is what runs (step 4) |
| pin, unpin | to toywm | an app id, and Start or the taskbar (step 4) |
| add to desktop | to toywm | an app id (step 4) |
| action | to toywm | lock, exit, restart, shut down: the Leave page opens (step 4) |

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
   3. **BUILT 2026-12-20.** The host, the surface and the messages, with a plain
      card only `gui shell open` shows (`wm_shell.c`, `deskshell_test.py`).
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
