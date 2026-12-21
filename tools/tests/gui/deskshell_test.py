#!/usr/bin/env python3
"""tools/tests/gui/deskshell_test.py -- the desktop shell's process and Start's surface.

The Start menu is /bin/wm/system/deskshell's (docs/design/deskshell-design.md):
the compositor runs it from sign-in, says when Start opens and ends, and places
its window; the shell draws it. start_menu_test.py has the menu itself; this
opens it with `gui shell open` and asserts what lies between the two:

  * the shell RUNS from sign-in, its surface made and hidden;
  * an opening shows the card over the Start button, where `gui shell` said it
    would, drawn, over the window there, and not on the taskbar;
  * the window under it KEEPS THE FOCUS and hears none of the keys, which
    reach the shell;
  * a press outside ends it and is SWALLOWED: the client under the press hears
    nothing. The control is the same press again, which it does hear;
  * opened on a folder with no scrollbar and left alone, it uses next to no
    processor;
  * a right press on a row opens that row's menu with Start left up, nothing of
    Start lighting up behind it, and Esc then closes the menu alone; one outside
    ends Start and opens no menu; a press on the speaker opens no volume card;
  * a name and Enter typed before its first frame run what they name;
  * Esc ends it, and Super, and another popup opening;
  * KILLED with Start showing, the card goes and the shell comes back; an
    opening it died on is OWED and shown by the next one; the third quick death
    leaves it alone until Start is asked for again, and what is typed before it
    is there is typed into it;
  * STOPPED, it cannot hold the desktop: the opening is given up after a while,
    at once by a press or Esc, and the keys are the focused window's again;
  * a STRANGER asking for the surface is refused and logged, and gets an
    ordinary window.

The tray's cards are its second surface (stage 3a), and the same is asserted
of them: Super+A shows Quick Settings, drawn where `gui shell` says, over the
window there; the keys are the card's; a press outside ends it, swallowed;
killed with a card up, the card goes and the shell comes back; an opening it
died on is owed to the next shell; a stranger asking for the cards' surface
is refused.

And the clock's card, the calendar with the notifications: Super+N shows it,
drawn where `gui calendar` says, its rows the history the compositor keeps --
which outlives a shell killed with the card up; a stranger's ask to clear it,
made with the card up, is refused, where the shell's own Clear all clears it.

And the pop-ups in the corner, each on a passive surface of the shell's
(stage 3b's second half): one posted is drawn where `gui state`'s notice says,
the focused window KEEPS THE FOCUS -- and keeps it through a press on the
card; it is in no `gui windows`; a button under the pointer lights up; its
close box takes it off the screen at once; the shell KILLED with one up, it
goes, and comes back with the next shell, the card being the compositor's.

Positive controls, each run once when this was written (2026-12-20):
  * wm_shell_key_target() answering -1 reddens what is typed reaching the shell
    and not the window under it, Esc, and what follows from Start staying up;
  * wm_shell_client_gone() dropping an opening reddens the one the shell died
    on, and nothing else;
  * from_shell() answering 1 for anyone reddens the stranger's refusal --
    of the cards' surface, and (2026-12-21) of the history's clearing.
  * (2026-12-21) the next shell never told of the cards up -- its
    toasts_start() not reading the view, wm_toasts_adopt() not publishing it
    -- reddens the pop-up coming back with it, and nothing else. Either alone
    stays green: the view is published again whenever the shell's pid moves.

    python3 tools/tests/gui/deskshell_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the desktop shell: run from sign-in, Start's and the tray cards' surfaces, their keys and grab, crash, hang, a stranger refused; the clock's card and the history it does not own; the pop-ups' passive surfaces"}

import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui, separate_tray_icons  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

UNDER, UNDER_TITLE = "/tests/winclient", "Ring 3 Client"
ESC = 0x1B


def shell(dbg):
    return dbg.json("gui shell")


def is_(dbg, state, timeout=10.0):
    return bool(poll(lambda: shell(dbg)["start"] == state, timeout))


def open_start(dbg):
    dbg.send("gui shell open")
    return is_(dbg, "up")


def ready(dbg, not_pid=0, timeout=20.0):
    """The shell is there, its surface made; a pid other than `not_pid`."""
    def there():
        s = shell(dbg)
        return s if s["host"] and s["host"] != not_pid and s["surface"] >= 0 else None
    return poll(there, timeout)


def crop(qmp, tmp, name, rect):
    from PIL import Image
    path = os.path.join(tmp, name + ".png")
    qmp.screenshot(path)
    x, y, w, h = rect
    return Image.open(path).convert("RGB").crop((x, y, x + w, y + h))


def share_changed(a, b):
    pa, pb = a.load(), b.load()
    w, h = a.size
    return sum(pa[x, y] != pb[x, y] for y in range(h) for x in range(w)) / float(w * h)


def focused(dbg):
    return next((w["title"] for w in dbg.windows() if w.get("focused")), None)


def typed(dbg, want):
    """The search field holds `want`."""
    return bool(poll(lambda: dbg.menu()["query"] == want, 5.0))


def cpu_s(dbg):
    """The shell's processor time so far, in seconds."""
    line = next(l for l in dbg.send("sh ps").splitlines() if l.split()[-1:] == ["deskshell"])
    return float(re.search(r"\s(\d+\.\d+)\s", line).group(1))


def close(dbg):
    """Closed whatever is typed in it: the first Esc only empties the field."""
    dbg.send("gui shell close")
    return is_(dbg, "down")


def run(dbg, qmp, res, tmp):
    s = ready(dbg)
    res.check("the shell runs from sign-in, its surface made", bool(s), str(shell(dbg)))
    if not s:
        return
    res.check("...and nothing of it shows", s["start"] == "down" and s["failures"] == 0, str(s))
    res.check("one shell is running", len(dbg.processes_named("deskshell")) == 1,
              str(dbg.processes_named("deskshell")))

    win = dbg.spawn(UNDER, UNDER_TITLE)
    res.check("a window to open it over", win is not None, "no winclient")
    if not win:
        return
    # HALF UNDER THE CARD, whose place only an opening tells: what it covers
    # shows it is on top, and the rest is where a press outside it lands.
    open_start(dbg)
    x, y, w, h = shell(dbg)["rect"]
    close(dbg)
    dbg.drag(win["x"] + win["w"] // 2, win["y"] + 8, x + w, y + 60)
    win = dbg.window(UNDER_TITLE)
    c = win["content"]
    res.check("...half under where the card goes", c["x"] < x + w - 20 and c["x"] + c["w"] > x + w + 40,
              f"window {c}, card {[x, y, w, h]}")

    # --- shown, and where
    dbg.send("gui warp 2 2")
    dbg.settle()
    button = dbg.json("gui taskbar --json")["start"]
    closed = shell(dbg)["rect"]
    sc = dbg.state()["screen"]
    before = crop(qmp, tmp, "before", (0, 0, sc["w"], sc["h"]))
    res.check("an opening shows", open_start(dbg), str(shell(dbg)))
    dbg.settle()
    x, y, w, h = rect = shell(dbg)["rect"]
    gap = button["y"] - (y + h)
    res.check("...over the Start button, a gap off the strip", abs(x - button["x"]) <= 12 and 4 <= gap <= 24,
              f"card {rect}, button {button}")
    res.check("...where `gui shell` said it would be", rect == closed, f"{closed} -> {rect}")
    after = crop(qmp, tmp, "after", (0, 0, sc["w"], sc["h"]))
    box = (x, y, x + w, y + h)
    share = share_changed(before.crop(box), after.crop(box))
    res.check("...and is drawn", share > 0.9, f"{share:.0%} of the card's box changed")
    on_win, bare = (x + w - 3, c["y"] + c["h"] // 2), (x + w - 3, y + h - 100)   # the app column's ground, both
    res.check("...over the window", after.getpixel(on_win) == after.getpixel(bare) != before.getpixel(on_win),
              f"{before.getpixel(on_win)} -> {after.getpixel(on_win)}, the card {after.getpixel(bare)}")
    tb = dbg.json("gui taskbar --json")
    res.check("it has no taskbar button", "Start" not in [b.get("title") for b in tb.get("windows", [])],
              str(tb.get("windows")))

    # --- the keys
    res.check("the window under it keeps the focus", focused(dbg) == UNDER_TITLE, str(focused(dbg)))
    dbg.logs("winclient: key")
    dbg.key("a")
    dbg.key("b")
    res.check("what is typed reaches the shell", typed(dbg, "ab"), dbg.menu()["query"])
    heard = dbg.logs("winclient: keydown")
    res.check("...and not the window under it", heard == [], str(heard))

    # --- how it ends
    cx, cy = (x + w + c["x"] + c["w"]) // 2, c["y"] + c["h"] // 2   # the window, clear of the card
    pixel = after.getpixel((cx, cy))
    dbg.click(cx, cy)
    res.check("a press outside ends it", is_(dbg, "down"), str(shell(dbg)))
    dbg.settle()
    still = crop(qmp, tmp, "dismissed", (cx, cy, 1, 1)).getpixel((0, 0))
    gone = crop(qmp, tmp, "gone", rect)
    share = share_changed(before.crop(box), gone)
    res.check("...and the card is gone from the screen", share == 0, f"{share:.1%} of its box differs")
    res.check("...the press swallowed", still == pixel, f"{pixel} -> {still}")
    dbg.click(cx, cy)   # winclient takes a press as it takes a key: its next colour
    dbg.settle()
    now = crop(qmp, tmp, "control", (cx, cy, 1, 1)).getpixel((0, 0))
    res.check("...where the same press again is heard (the control)", now != still, f"{still} -> {now}")

    # OPEN AND IDLE COSTS NOTHING, opened ON a folder too short for a scrollbar:
    # the bar's tween was read only where the bar is drawn, so it never ended
    # and Start redrew as fast as it could. Recent, with one app in it; opened
    # on a folder that scrolls, the tween ends and there is nothing to see.
    dbg.open_app("Calculator")
    dbg.wait_window("Calculator", 15.0)
    dbg.close_window("Calculator")
    dbg.set_setting("desktop.start.opens", "recent")
    open_start(dbg)
    m = dbg.menu()
    res.check("Start opens on a folder that fits", m["category"] == "Recent" and
              not any(r["kind"] == "scrollbar" for r in m["rows"]), f"{m['category']} {m['listed']} rows")
    dbg.settle()
    was = cpu_s(dbg)
    time.sleep(3)   # sleep-ok: the time IS what is measured; load only makes the shell's share smaller
    used = cpu_s(dbg) - was
    res.check("...and left alone it uses next to no processor", used < 0.2, f"{used:.2f} s of 3 s")   # 0.57 and up before
    close(dbg)
    dbg.set_setting("desktop.start.opens", "favourites")
    dbg.focus_window(UNDER_TITLE)

    # A right press: on a row, the row's own menu, Start left up under it; on
    # the window beside it, the end of Start and nothing else.
    open_start(dbg)
    r = next(r for r in dbg.menu()["rows"] if r["kind"] == "app")
    dbg.rclick(r["cx"], r["cy"])
    rows = [q["label"] for q in dbg.ctxmenu().get("rows", [])]
    res.check("a right press on a row opens the row's menu, and Start stays up under it",
              shell(dbg)["start"] == "up" and rows[:2] == ["Open", "Pin to Start"], f"{shell(dbg)} rows={rows}")
    dbg.key(ESC)
    res.check("...and Esc closes the menu alone", shell(dbg)["start"] == "up" and not dbg.ctxmenu().get("open"),
              f"{shell(dbg)} menu={dbg.ctxmenu().get('open')}")
    dbg.rclick(cx, cy)
    menu = dbg.ctxmenu().get("open")
    res.check("a right press outside ends it, swallowed", is_(dbg, "down") and not menu, f"{shell(dbg)} menu={menu}")

    # NOTHING OF START LIGHTS UP BEHIND THE ROW'S MENU: the folder under the
    # pointer, seen away from the pointer's own picture.
    open_start(dbg)
    rows = dbg.menu()["rows"]
    r = next(r for r in rows if r["kind"] == "app")
    f = next(r for r in rows if r["label"] == "Development")
    spot = (f["x"] + f["w"] - 40, f["y"] + 8, 24, f["h"] - 16)
    dbg.rclick(r["cx"] + 60, r["cy"])
    dbg.send("gui warp 2 2")
    plain = crop(qmp, tmp, "behind", spot)
    dbg.warp_cursor(qmp, f["x"] + 40, f["cy"])
    over = crop(qmp, tmp, "behind_over", spot)
    res.check("a row behind the row's menu does not light up", share_changed(plain, over) == 0 and
              dbg.ctxmenu().get("open"), f"{share_changed(plain, over):.0%} of it changed")
    dbg.key(ESC)
    lit = bool(poll(lambda: share_changed(plain, crop(qmp, tmp, "behind_lit", spot)) > 0.5, 5.0))
    res.check("...and does once the menu is gone (the control)", lit, "it never lit")
    dbg.send("gui warp 2 2")
    close(dbg)

    # A PRESS ON A TRAY ICON is a press outside: it ends Start and opens nothing.
    separate_tray_icons(dbg)   # else the speaker is inside the Quick Settings pill
    icon = dbg.json("gui volume --json")["tray"]
    open_start(dbg)
    dbg.click(icon["cx"], icon["cy"])
    v = dbg.json("gui volume --json")
    res.check("a press on the speaker ends Start and opens no volume card", is_(dbg, "down") and not v["open"],
              f"{shell(dbg)} volume open={v['open']}")
    dbg.click(icon["cx"], icon["cy"])
    v = dbg.json("gui volume --json")
    res.check("...where the same press again opens it (the control)", v["open"], f"icon {icon}")
    dbg.key(ESC)
    if dbg.json("gui volume --json")["open"]:
        dbg.click(icon["cx"], icon["cy"])

    open_start(dbg)
    dbg.key(ESC)
    res.check("Esc ends it", is_(dbg, "down"), str(shell(dbg)))
    open_start(dbg)
    dbg.input("key 0xF795; wait 30; keyup 0xF795")
    res.check("Super ends it", is_(dbg, "down"), str(shell(dbg)))
    dbg.input("key 0xF795; wait 30; keyup 0xF795")
    res.check("...and opens it", is_(dbg, "up"), str(shell(dbg)))
    close(dbg)
    open_start(dbg)
    dbg.send("gui key n super")   # Super+N: the notifications card
    res.check("another popup opening ends it", is_(dbg, "down") and dbg.state().get("overlay") != "none",
              str(shell(dbg)))
    dbg.key(ESC)

    # --- the shell dies
    pid = shell(dbg)["host"]
    open_start(dbg)
    dbg.send(f"gui kill {pid}")
    res.check("killed with Start showing, the card goes", is_(dbg, "down"), str(shell(dbg)))
    s = ready(dbg, not_pid=pid)
    res.check("...and the shell comes back", bool(s), str(shell(dbg)))
    # Asked for, and the shell dies before it answered: stopped, so that it
    # has the question and no frame.
    pid = s["host"]
    dbg.send(f"sh kill -STOP {pid}")
    dbg.send("gui shell open")
    poll(lambda: shell(dbg)["start"] == "opening", 5.0)
    dbg.send(f"gui kill {pid}")
    res.check("an opening the shell died on is owed to the next one", is_(dbg, "up", 20.0), str(shell(dbg)))
    close(dbg)
    # THE THIRD QUICK DEATH is the last it is started after by itself. Killed as
    # soon as each is there, however many that takes: the first one's death, long
    # after sign-in, may not have counted.
    for _ in range(4):
        s = poll(lambda: (lambda v: v if v["host"] or v["failures"] >= 3 else None)(shell(dbg)), 10.0)
        if not s or not s["host"]:
            break
        dbg.send(f"gui kill {s['host']}")
        poll(lambda: shell(dbg)["host"] != s["host"], 5.0)
    s = shell(dbg)
    res.check("dying three times at once, it is left alone", s["failures"] >= 3 and not s["host"], str(s))
    dbg.logs("winclient: key")
    dbg.send("gui shell open")
    dbg.key("c", settle=False)   # nothing is there to type into yet
    res.check("...until Start is asked for, which is owed and shows", is_(dbg, "up", 20.0), str(shell(dbg)))
    res.check("what was typed meanwhile is typed into it", typed(dbg, "c"), dbg.menu()["query"])
    heard = dbg.logs("winclient: keydown")
    res.check("...and not into the window under it", heard == [], str(heard))
    close(dbg)

    # --- the shell hangs
    pid = ready(dbg)["host"]
    dbg.send(f"sh kill -STOP {pid}")
    dbg.send("gui shell open")
    res.check("a stopped shell shows nothing", shell(dbg)["start"] == "opening", str(shell(dbg)))
    res.check("...and the opening is given up", is_(dbg, "down", 15.0), str(shell(dbg)))
    pixel = crop(qmp, tmp, "stopped", (cx, cy, 1, 1)).getpixel((0, 0))
    dbg.send("gui shell open")
    dbg.click(cx, cy)
    s = shell(dbg)
    now = crop(qmp, tmp, "cancelled", (cx, cy, 1, 1)).getpixel((0, 0))
    res.check("...at once by a press, which goes no further", s["start"] == "down" and now == pixel,
              f"{s} {pixel} -> {now}")
    dbg.send("gui shell open")
    dbg.key(ESC)
    res.check("...or by Esc", shell(dbg)["start"] == "down", str(shell(dbg)))
    dbg.logs("winclient: key")
    dbg.key("d")
    heard = poll(lambda: dbg.logs("winclient: keydown 100"), 5.0)
    res.check("...the keys the window's again", bool(heard), str(heard))
    dbg.send(f"sh kill -CONT {pid}")
    res.check("let go on, it shows the next one", open_start(dbg), str(shell(dbg)))
    close(dbg)

    # ENTER BEFORE THE FIRST FRAME: the shell held still while it is all typed,
    # so that it hears the opening, the name and Enter in one go.
    close(dbg)
    pid = shell(dbg)["host"]
    dbg.send(f"sh kill -STOP {pid}")
    dbg.input("key 0xF795; keyup 0xF795; tap c; tap a; tap l; tap c; tap 0xA")
    res.check("a name and Enter typed at an opening not shown yet", shell(dbg)["start"] == "opening", str(shell(dbg)))
    dbg.send(f"sh kill -CONT {pid}")
    res.check("...run what they name", dbg.wait_window("Calculator", 10.0) is not None,
              str([w["title"] for w in dbg.windows()]))
    res.check("...and Start closes", is_(dbg, "down"), str(shell(dbg)))
    dbg.close_window("Calculator")
    dbg.focus_window(UNDER_TITLE)

    # --- a stranger
    dbg.key("$")
    line = poll(lambda: dbg.logs("is not the shell -- ignored"), 10.0)
    res.check("a stranger asking for Start's surface is refused, and logged", bool(line), "no such line")
    res.check("...and its window is an ordinary one", dbg.wait_window("Not the shell", 10.0) is not None,
              str([w["title"] for w in dbg.windows()]))


def cards(dbg):
    return shell(dbg)["cards"]


def cards_are(dbg, state, timeout=10.0):
    return bool(poll(lambda: cards(dbg) == state, timeout))


def super_a(dbg):
    dbg.key("a", mods="super")


def run_cards(dbg, qmp, res, tmp):
    """The tray's cards: the shell's second surface."""
    s = ready(dbg)
    if not res.check("the shell is there for the cards", bool(s), str(shell(dbg))):
        return
    # Quick Settings' group again (the speaker's check above took it apart):
    # Super+A opens it only as a group, as before.
    dbg.send("sh config set desktop.tray.quick on")
    poll(lambda: (dbg.json("gui quick --json").get("button") or [0, 0, 0])[2] > 0, 10.0)
    win = dbg.window(UNDER_TITLE)
    if not res.check("a window to open a card over", win is not None, "no winclient"):
        return
    dbg.send("gui warp 2 2")
    dbg.settle()
    super_a(dbg)
    cards_are(dbg, "up")
    x, y, w, h = shell(dbg)["card_rect"]
    super_a(dbg)
    cards_are(dbg, "down")
    # HALF UNDER THE CARD: what it covers shows it is on top, and the rest is
    # where a press outside lands.
    dbg.drag(win["x"] + win["w"] // 2, win["y"] + 8, x - win["w"] // 2 + 60, y + 40)
    c = dbg.window(UNDER_TITLE)["content"]
    res.check("...half under where the card goes", c["x"] < x and c["x"] + c["w"] > x + 40,
              f"window {c}, card {[x, y, w, h]}")
    dbg.settle()
    sc = dbg.state()["screen"]
    before = crop(qmp, tmp, "cbefore", (0, 0, sc["w"], sc["h"]))
    super_a(dbg)
    res.check("Super+A shows Quick Settings", cards_are(dbg, "up") and shell(dbg)["shows"] == "quick",
              str(shell(dbg)))
    dbg.settle()
    rect = shell(dbg)["card_rect"]
    res.check("...where it said it would be", rect == [x, y, w, h], f"{[x, y, w, h]} -> {rect}")
    after = crop(qmp, tmp, "cafter", (0, 0, sc["w"], sc["h"]))
    box = (x, y, x + w, y + h)
    share = share_changed(before.crop(box), after.crop(box))
    res.check("...and is drawn", share > 0.9, f"{share:.0%} of the card's box changed")
    on_win = (x + 6, c["y"] + c["h"] // 2)
    res.check("...over the window", after.getpixel(on_win) != before.getpixel(on_win),
              f"{before.getpixel(on_win)} -> {after.getpixel(on_win)}")
    res.check("the window under it keeps the focus", focused(dbg) == UNDER_TITLE, str(focused(dbg)))
    dbg.logs("winclient: key")
    dbg.key("b")
    heard = dbg.logs("winclient: keydown")
    res.check("...and hears none of the keys, which are the card's", heard == [], str(heard))

    cx, cy = (c["x"] + x) // 2, c["y"] + c["h"] // 2   # the window, clear of the card
    pixel = after.getpixel((cx, cy))
    dbg.click(cx, cy)
    res.check("a press outside ends it", cards_are(dbg, "down"), str(shell(dbg)))
    dbg.settle()
    still = crop(qmp, tmp, "cdismissed", (cx, cy, 1, 1)).getpixel((0, 0))
    gone = crop(qmp, tmp, "cgone", (x, y, w, h))
    share = share_changed(before.crop(box), gone)
    res.check("...and the card is gone from the screen", share == 0, f"{share:.1%} of its box differs")
    res.check("...the press swallowed", still == pixel, f"{pixel} -> {still}")
    dbg.click(cx, cy)
    dbg.settle()
    now = crop(qmp, tmp, "ccontrol", (cx, cy, 1, 1)).getpixel((0, 0))
    res.check("...where the same press again is heard (the control)", now != still, f"{still} -> {now}")

    # --- the shell dies with a card up
    pid = shell(dbg)["host"]
    super_a(dbg)
    cards_are(dbg, "up")
    dbg.send(f"gui kill {pid}")
    res.check("killed with a card showing, the card goes", cards_are(dbg, "down"), str(shell(dbg)))
    s = ready(dbg, not_pid=pid)
    res.check("...and the shell comes back", bool(s), str(shell(dbg)))
    if not s:
        return
    pid = s["host"]
    dbg.send(f"sh kill -STOP {pid}")
    super_a(dbg)
    poll(lambda: cards(dbg) == "opening", 5.0)
    dbg.send(f"gui kill {pid}")
    res.check("a card the shell died on is owed to the next one",
              cards_are(dbg, "up", 20.0) and shell(dbg)["shows"] == "quick", str(shell(dbg)))
    dbg.key(ESC)
    cards_are(dbg, "down")

    # --- a stranger
    dbg.focus_window(UNDER_TITLE)
    dbg.logs("is not the shell -- ignored")
    dbg.key("%")
    res.check("...and its window is an ordinary one, refused the cards' surface",
              dbg.wait_window("Not the shell's cards", 10.0) is not None and cards(dbg) == "down",
              str([w["title"] for w in dbg.windows()]))


def titles(dbg):
    return [row["title"] for row in dbg.json("gui notify --json").get("rows", [])]


def run_calendar(dbg, qmp, res, tmp):
    """The clock's card: the calendar and the notifications, whose history the
    compositor keeps -- it outlives the shell, and only the shell may change it."""
    s = ready(dbg)
    if not res.check("the shell is there for the clock's card", bool(s), str(shell(dbg))):
        return
    dbg.send("sh config set desktop.notifications.dnd off")
    dbg.send("sh spawn /bin/tosh -c notify -a Probe Kept Across")
    res.check("a notification is kept in the history", bool(poll(lambda: "Kept" in titles(dbg), 30.0)),
              str(titles(dbg)))
    dbg.settle()
    sc = dbg.state()["screen"]
    before = crop(qmp, tmp, "kbefore", (0, 0, sc["w"], sc["h"]))
    dbg.key("n", mods="super")
    up = cards_are(dbg, "up") and shell(dbg)["shows"] == "calendar"
    res.check("Super+N shows the clock's card", up, str(shell(dbg)))
    dbg.settle()
    cal = dbg.json("gui calendar --json")
    x, y, w, h = shell(dbg)["card_rect"]
    res.check("...where the calendar says it is", [cal.get(k) for k in ("x", "y", "w", "h")] == [x, y, w, h],
              f"calendar {cal}, card {[x, y, w, h]}")
    after = crop(qmp, tmp, "kafter", (0, 0, sc["w"], sc["h"]))
    share = share_changed(before.crop((x, y, x + w, y + h)), after.crop((x, y, x + w, y + h)))
    res.check("...and is drawn", share > 0.9, f"{share:.0%} of the card's box changed")
    nf = dbg.json("gui notify --json")
    row = next((r for r in nf.get("rows", []) if r["title"] == "Kept"), None)
    res.check("...its row drawn in the card", bool(row) and row["w"] > 0 and x <= row["x"] < x + w,
              f"row {row}, card {[x, y, w, h]}")
    res.check("...and seen: nothing unread with the card up", nf.get("unread") == 0, str(nf))

    # --- the shell dies with it up: the card goes, the history does not
    pid = shell(dbg)["host"]
    dbg.send(f"gui kill {pid}")
    res.check("killed with the clock's card up, the card goes", cards_are(dbg, "down"), str(shell(dbg)))

    # --- a stranger asks for it cleared, with the card up: refused. The card
    # is asked for again at once, which brings a shell back however often it
    # died (the earlier kills may have used up its quick restarts).
    dbg.logs("winclient: asked for the notifications")
    dbg.send("sh rm /tmp/winclient.clear")
    dbg.send(f"gui spawn {UNDER} --clear-notify")   # it asks once the file is there
    dbg.wait_window("Clear asker", 10.0)
    dbg.key("n", mods="super")
    s = ready(dbg, not_pid=pid)
    res.check("...the next Super+N brings a shell back", bool(s) and cards_are(dbg, "up"), str(shell(dbg)))
    res.check("...and the history is still there, the compositor's", "Kept" in titles(dbg), str(titles(dbg)))
    dbg.send("sh touch /tmp/winclient.clear")   # the card is up: now
    asked = poll(lambda: dbg.logs("winclient: asked for the notifications"), 10.0)
    dbg.settle()
    res.check("a stranger's ask to clear the history, with the card up, is refused",
              bool(asked) and cards(dbg) == "up" and "Kept" in titles(dbg),
              f"asked={bool(asked)} cards={cards(dbg)} rows={titles(dbg)}")
    # The control: the shell's own Clear all does clear it.
    nf = dbg.json("gui notify --json")
    cx, cy, cw, ch = nf["clear"]
    dbg.click(cx + cw // 2, cy + ch // 2)
    res.check("...where the shell's own Clear all clears it (the control)",
              bool(poll(lambda: titles(dbg) == [], 10.0)), str(titles(dbg)))
    dbg.key(ESC)
    res.check("Esc ends the clock's card", cards_are(dbg, "down"), str(shell(dbg)))


def notice(dbg):
    return dbg.state().get("notice") or {}


def notice_up(dbg, title, timeout=10.0):
    return poll(lambda: (lambda n: n if n.get("title") == title and n["rect"][2] else None)(notice(dbg)), timeout)


def dismiss_all(dbg):
    """Every pop-up closed, so the one posted next is alone in the corner."""
    for _ in range(8):
        n = notice(dbg)
        if not n or not n["rect"][2]:
            return
        c = n["close"] if n["close"][2] else [n["buttons"][0][k] for k in ("x", "y", "w", "h")]
        dbg.click(c[0] + c[2] // 2, c[1] + c[3] // 2)
        dbg.settle()


def run_toasts(dbg, qmp, res, tmp):
    """The pop-ups in the corner: the compositor's cards, drawn by the shell on
    surfaces that take no input of their own."""
    s = ready(dbg)
    if not res.check("the shell is there for the pop-ups", bool(s), str(shell(dbg))):
        return
    dbg.send("sh config set desktop.notifications.dnd off")
    dismiss_all(dbg)
    dbg.send("gui warp 2 2")
    dbg.settle()
    was = focused(dbg)
    sc = dbg.state()["screen"]
    before = crop(qmp, tmp, "tbefore", (0, 0, sc["w"], sc["h"]))
    dbg.send("sh spawn /bin/tosh -c notify -a Probe -A Yes,No Corner Drawn-by-the-shell")
    n = notice_up(dbg, "Corner")
    if not res.check("a pop-up posted shows", bool(n), str(notice(dbg))):
        return
    dbg.settle()
    x, y, w, h = n["rect"]
    after = crop(qmp, tmp, "tafter", (0, 0, sc["w"], sc["h"]))
    share = share_changed(before.crop((x, y, x + w, y + h)), after.crop((x, y, x + w, y + h)))
    res.check("...and is drawn where `gui state` says", share > 0.5, f"{share:.0%} of its box changed")
    res.check("...is no window in `gui windows`", "Pop-up" not in [v["title"] for v in dbg.windows()],
              str([v["title"] for v in dbg.windows()]))
    res.check("...and the focused window keeps the focus", bool(was) and focused(dbg) == was,
              f"{was} -> {focused(dbg)}")
    cx, cy, cw, ch = n["close"]
    b = n["buttons"][1]
    box = (b["x"], b["y"], b["w"], b["h"])
    plain = crop(qmp, tmp, "tplain", box)
    dbg.send(f"gui warp {b['x'] + 3} {b['y'] + 3}")
    lit = poll(lambda: share_changed(plain, crop(qmp, tmp, "tlit", box)) > 0.2, 5.0)
    res.check("a button under the pointer lights up", bool(lit), "it never lit")
    dbg.send("gui warp 2 2")
    dbg.click(cx + cw // 2, cy + ch // 2)
    gone = poll(lambda: not notice(dbg), 5.0)
    dbg.settle()
    back = crop(qmp, tmp, "tgone", (x, y, w, h))
    res.check("its close box takes it off the screen", bool(gone) and
              share_changed(before.crop((x, y, x + w, y + h)), back) < 0.02, str(notice(dbg)))
    # A press on a card's body -- one with no default action, which a
    # client's card has: a passive surface is never focused or raised.
    dbg.send("gui toast Pressed")
    n = notice_up(dbg, "Pressed")
    if n:
        c = n["close"]
        dbg.click(n["rect"][0] + n["rect"][2] // 2, c[1] + c[3] // 2)
        dbg.settle()
    res.check("...and through a press on a card", bool(n) and focused(dbg) == was and
              notice(dbg).get("title") == "Pressed", f"{was} -> {focused(dbg)}, {notice(dbg).get('title')}")
    dismiss_all(dbg)

    # --- the shell dies with one up: it goes, and comes back with the next
    dbg.send("gui toast Outlives the shell")
    n = notice_up(dbg, "Outlives the shell")
    pid = shell(dbg)["host"]
    dbg.send(f"gui kill {pid}")
    down = poll(lambda: not notice(dbg).get("rect", [0, 0, 0, 0])[2], 5.0)
    res.check("killed with a pop-up up, the pop-up goes", bool(n) and bool(down), str(notice(dbg)))
    # Its quick restarts may be used up by the kills before: Start asks again.
    s = ready(dbg, not_pid=pid, timeout=5.0)
    if not s:
        dbg.send("gui shell open")
        s = ready(dbg, not_pid=pid)
        close(dbg)
    up = notice_up(dbg, "Outlives the shell", 15.0)
    res.check("...and comes back with the next shell, the compositor's card", bool(s) and bool(up),
              f"{shell(dbg)} {notice(dbg)}")
    if up:
        c = up["close"]
        dbg.click(c[0] + c[2] // 2, c[1] + c[3] // 2)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "deskshell_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("deskshell_test: checks")
    try:
        with tempfile.TemporaryDirectory() as tmp:
            run(dbg, qmp, res, tmp)
            run_cards(dbg, qmp, res, tmp)
            run_calendar(dbg, qmp, res, tmp)
            run_toasts(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ndeskshell_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
