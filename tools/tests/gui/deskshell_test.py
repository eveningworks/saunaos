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

And the window list the taskbar is to be drawn from (stage 4): two apps
open, the shell's list holds both with the titles the strip lists, in open
order and not the stack's; a title changed, the focus and a minimize show up;
the shell's asks, each from a state the strip set up --
activate, minimize, click either way, close, close every window of an app --
act, and a stranger's minimize is refused; the buttons' rects it sends --
where its layout put them -- are kept; a shell killed, the next is given
the list.

And the pop-ups in the corner, each on a passive surface of the shell's
(stage 3b's second half): one posted is drawn where `gui state`'s notice says,
the focused window KEEPS THE FOCUS -- and keeps it through a press on the
card; it is in no `gui windows`; a button under the pointer lights up; its
close box takes it off the screen at once; the shell KILLED with one up, it
goes, and comes back with the next shell, the card being the compositor's.

And the strip (stage 4, step 4), the shell's from sign-in: its surface's rect
is the band's and the shell is told the same; toywm's ground and hairline
show where the shell drew nothing, and the shell's focused button over it;
motion, the wheel and the leave reach the shell, which lights the button; a
press off its buttons is the shell's even over a window reaching under the
strip, which is neither raised nor focused, and the window in front keeps its
title bar; a click on a button activates its window, which the button then
marks; Start's grab comes first; a fullscreen window covers it; on the left
edge it is the band there; a slide away is told a few times, not per frame;
the shell kept down leaves the ground alone across the whole strip, the tray
with it, and the next one brings the strip back.

And the tray (step 5), the shell's too: the rects it sent are the ones toywm
keeps, item for item; a click on the clock is the shell's press, hit by it,
and opens the calendar card, a second one shuts it; a click on the
show-desktop strip minimizes every window the strip lists, and a second puts
them back.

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
  * (2026-12-21) the window list never written past the first shell's and
    every WIN_REQ_SHELL_WIN doing nothing reddens each window-list check but
    the order; rows in the stack's order, with from_shell() answering 1 for
    anyone, reddens the order and the stranger's minimize.
  * (2026-12-21) WIN_SHELL_WIN_TRAY's show-desktop ask ignored reddens the
    strip's two checks, and nothing else.

    python3 tools/tests/gui/deskshell_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the desktop shell: run from sign-in, Start's and the tray cards' surfaces, their keys and grab, crash, hang, a stranger refused; the clock's card and the history it does not own; the pop-ups' passive surfaces; the window list and its requests; the strip's surface, its ground and its pointer; the tray's rects, the clock's and the show-desktop strip's presses"}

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


NOTEPAD, CALC = "Untitled - Notepad", "Calculator"


def view(dbg):
    return dbg.json("diag start windows")


def view_row(dbg, title):
    return next((r for r in view(dbg)["windows"] if r["title"] == title), None)


def listed_titles(dbg):
    """What the strip lists, from `gui windows`: no menu, no owned dialog."""
    return sorted(w["title"] for w in dbg.windows() if not w["popup"] and (not w["dialog"] or w["owner"] == 0xFFFF))


def win(dbg, op, title):
    """The shell's WIN_REQ_SHELL_WIN `op` on the window titled `title`."""
    r = view_row(dbg, title)
    if r:
        dbg.send(f"diag start win {op} {r['seq']}")
    return r


def state_of(dbg, title):
    return (dbg.window(title) or {}).get("state")


def strip_put(dbg, title, minimized):
    """The window in front, or minimized, by today's strip: a click on its
    button brings it back, and a click on the one in front minimizes it."""
    dbg.focus_window(title)
    if minimized:
        b = next((b for b in dbg.taskbar()["buttons"] if b["title"] == title), None)
        if b:
            dbg.click(b["cx"], b["cy"])
        poll(lambda: state_of(dbg, title) == "minimized", 10.0)


def run_windows(dbg, qmp, res, tmp):
    """The window list toywm publishes for the taskbar the shell is to draw
    (stage 4), and what the shell may ask of a window. Nothing on the screen
    is the shell's yet."""
    s = ready(dbg, timeout=5.0)
    if not s:   # its quick restarts may be used up by the kills before
        dbg.send("gui shell open")
        s = ready(dbg)
        close(dbg)
    if not res.check("the shell is there for the window list", bool(s), str(shell(dbg))):
        return
    calc = dbg.spawn("/bin/wm/apps/calculator", CALC)
    note = dbg.spawn("/bin/wm/apps/notepad", NOTEPAD)
    if not res.check("two apps open", bool(calc) and bool(note), str(listed_titles(dbg))):
        return

    def same(*want):
        v = sorted(r["title"] for r in view(dbg)["windows"])
        return v if v == listed_titles(dbg) and all(t in v for t in want) else None
    res.check("the shell's list holds both, its titles those the strip lists",
              bool(poll(lambda: same(CALC, NOTEPAD), 10.0)), f"view {sorted(r['title'] for r in view(dbg)['windows'])}, "
              f"windows {listed_titles(dbg)}")
    r = view_row(dbg, CALC)
    res.check("...each with its app id and its program", bool(r) and r["app_id"] == dbg.window(CALC)["app_id"] and
              r["path"].endswith("/calculator") and r["app_key"].startswith(r["path"]), str(r))

    # --- a title, the focus and a minimize show up
    dbg.focus_window(NOTEPAD)
    dbg.key("x")
    dirty = "Untitled* - Notepad"
    res.check("a title changed shows up", bool(poll(lambda: view_row(dbg, dirty), 10.0)),
              str([r["title"] for r in view(dbg)["windows"]]))
    res.check("...and the focused window is the one marked",
              [r["title"] for r in view(dbg)["windows"] if r["focused"]] == [dirty], str(view(dbg)["windows"]))
    strip_put(dbg, CALC, minimized=True)
    res.check("a minimize on the strip shows up",
              bool(poll(lambda: (view_row(dbg, CALC) or {}).get("minimized"), 10.0)), str(view_row(dbg, CALC)))

    # --- the shell's asks, each from a state the strip set up
    win(dbg, "activate", CALC)
    res.check("ACTIVATE brings it back, focused", bool(poll(lambda: focused(dbg) == CALC, 10.0)) and
              state_of(dbg, CALC) != "minimized", f"{focused(dbg)}, {state_of(dbg, CALC)}")
    # In the STRIP's order, which a drag changes -- not the stack's, nor the
    # order they opened: the left of the two is dragged past the other.
    poll(lambda: (view_row(dbg, CALC) or {}).get("focused"), 10.0)
    pair = sorted((b for b in dbg.taskbar()["buttons"] if b["title"] in (CALC, dirty)), key=lambda b: b["x"])
    if len(pair) == 2:
        a, b = pair
        dbg.send(f"gui drag {a['cx']} {a['cy']} {b['cx'] + b['w'] // 4} {a['cy']} 30 120")
        dbg.settle()
        dbg.send("gui warp 2 2")
    opened = sorted((r for r in view(dbg)["windows"] if r["title"] in (CALC, dirty)), key=lambda r: r["seq"])
    poll(lambda: [r["title"] for r in view(dbg)["windows"] if r["title"] in (CALC, dirty)]
         != [r["title"] for r in opened], 10.0)
    rows = view(dbg)["windows"]
    ranks = [r["rank"] for r in rows]
    strip = [b["title"] for b in dbg.taskbar()["buttons"] if b["title"] in (CALC, dirty)]
    mine = [r["title"] for r in rows if r["title"] in (CALC, dirty)]
    res.check("...the list in the strip's order, not the stack's",
              ranks == sorted(ranks) and len(set(ranks)) == len(ranks) and mine == strip
              and mine != [r["title"] for r in opened],
              f"ranks {ranks}, the view {mine}, the strip {strip}")
    strip_put(dbg, CALC, minimized=False)
    win(dbg, "minimize", CALC)
    res.check("MINIMIZE minimizes it", bool(poll(lambda: state_of(dbg, CALC) == "minimized", 10.0)),
              str(state_of(dbg, CALC)))
    strip_put(dbg, CALC, minimized=True)
    win(dbg, "click", CALC)
    res.check("CLICK on a minimized one brings it forward", bool(poll(lambda: focused(dbg) == CALC, 10.0)),
              f"{focused(dbg)}, {state_of(dbg, CALC)}")
    strip_put(dbg, CALC, minimized=False)
    win(dbg, "click", CALC)
    res.check("...and on the one in front minimizes it",
              bool(poll(lambda: state_of(dbg, CALC) == "minimized", 10.0)), str(state_of(dbg, CALC)))
    strip_put(dbg, CALC, minimized=False)

    # --- a stranger asks for it minimized: refused
    # The calendar's winclient, which has no dialogs to take the keys (the first
    # has two), brought forward by the shell: the strip groups the winclients,
    # and a click on a group opens its list.
    if not dbg.window("Clear asker"):
        dbg.spawn(f"{UNDER} --clear-notify", "Clear asker")
    win(dbg, "activate", "Clear asker")
    poll(lambda: focused(dbg) == "Clear asker", 10.0)
    seq = (view_row(dbg, CALC) or {}).get("seq", 0)
    dbg.send(f"sh tosh -c echo {seq} > /tmp/winclient.win")   # `sh` alone does not redirect
    dbg.logs("winclient: asked for window")
    dbg.key("&")
    asked = poll(lambda: dbg.logs("winclient: asked for window"), 10.0)
    dbg.settle()
    res.check("a stranger's ask to minimize a window is refused", bool(asked) and state_of(dbg, CALC) == "normal",
              f"asked={bool(asked)} state={state_of(dbg, CALC)} focused={focused(dbg)}")

    # --- RECTS: the shell says where each button is, and toywm keeps it (the
    # minimize's target); Start's box first, as seq 0
    def rects_kept():
        tb = dbg.taskbar()
        band = tb["band"]
        got = {r[0]: r[1:] for r in shell(dbg)["win"]["rects"]}
        want = {b["seq"]: [b["x"] - band["x"], tb["btn_y"] - band["y"], b["w"], tb["btn_h"]]
                for b in tb["buttons"] if b["count"] == 1}
        return bool(want) and 0 in got and all(got.get(k) == v for k, v in want.items())
    res.check("the shell sends each button's rect, and toywm keeps them", bool(poll(rects_kept, 10.0)),
              f"{shell(dbg)['win']['rects']} vs {[(b['seq'], b['x'], b['w']) for b in dbg.taskbar()['buttons']]}")

    # --- the shell dies: the next one is given the list
    pid = shell(dbg)["host"]
    dbg.send(f"gui kill {pid}")
    s = ready(dbg, not_pid=pid, timeout=5.0)
    if not s:
        dbg.send("gui shell open")
        s = ready(dbg, not_pid=pid)
        close(dbg)
    res.check("...the next shell is given the list", bool(s) and bool(poll(lambda: same(CALC, dirty), 10.0)),
              str([r["title"] for r in view(dbg)["windows"]]))

    # --- CLOSE, and CLOSE_APP with two of an app
    win(dbg, "close", CALC)
    res.check("CLOSE closes it", dbg.wait_gone(CALC), str(listed_titles(dbg)))
    dbg.spawn("/bin/wm/apps/calculator", CALC)
    dbg.spawn("/bin/wm/apps/calculator", None)
    poll(lambda: listed_titles(dbg).count(CALC) == 2, 10.0)
    poll(lambda: [r["title"] for r in view(dbg)["windows"]].count(CALC) == 2, 10.0)
    win(dbg, "close_app", CALC)
    res.check("CLOSE_APP closes every window of its app", dbg.wait_gone(CALC) and listed_titles(dbg).count(CALC) == 0,
              str(listed_titles(dbg)))
    n = dbg.window(dirty)
    if n:
        dbg.send(f"gui kill {n['client_pid']}")   # unsaved: a close would ask
        dbg.wait_gone(dirty)


FS_TITLE = "Fullscreen Client"   # /tests/fsclient's


def bar(dbg):
    """toywm's half: the surface, its rect, whether it shows, the tray's start."""
    return shell(dbg)["bar"]


BAR_NONE = {"told": False, "drawn": False, "x": 0, "y": 0, "w": 0, "h": 0, "edge": "", "hover": -1,
            "presses": -1, "clicks": -1, "last": {"ev": "none", "x": -1, "y": -1}, "heard": 0, "redraws": 0,
            "out": False}


def bar_report(dbg):
    """The shell's surface: what it was told and heard (`diag start bar`);
    BAR_NONE while there is no shell to ask."""
    try:
        return dbg.json("diag start bar")
    except ValueError:
        return BAR_NONE


def bar_button(dbg, title):
    """A window's button on the strip, on the screen (DebugConsole.taskbar())."""
    return next((b for b in dbg.taskbar()["buttons"] if b["title"] == title), None)


def btn_box(tb, b):
    """Button `b`'s box on the screen, on a row."""
    return b["x"], tb["btn_y"], b["w"], tb["btn_h"]


def rgb(v):
    return ((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF)


def pixel(qmp, tmp, x, y):
    from PIL import Image
    path = os.path.join(tmp, "px.png")
    qmp.screenshot(path)
    return Image.open(path).convert("RGB").getpixel((x, y))


def band_of(dbg):
    b = dbg.taskbar()["band"]
    return [b["x"], b["y"], b["w"], b["h"]]


def presses(dbg):
    return bar_report(dbg)["presses"]


def bar_focus(dbg, title):
    """The window forward and focused by the shell's ask."""
    win(dbg, "activate", title)
    return bool(poll(lambda: focused(dbg) == title, 10.0))


def kill_until_down(dbg):
    """The shell killed until it stays down: the third quick death leaves it
    until Start is asked for again. 1 when it is down."""
    for _ in range(4):
        pid = shell(dbg)["host"]
        if not pid:
            return True
        dbg.send(f"gui kill {pid}")
        poll(lambda: shell(dbg)["host"] != pid, 5.0)
        if not ready(dbg, not_pid=pid, timeout=4.0):
            return not shell(dbg)["host"]
    return False


# win_proto.h's WIN_TRAY_* keys: a card's item is keyed by its card.
WIN_TRAY_ALL, WIN_CARD_CALENDAR, WIN_TRAY_SHOWDESK = 0, 9, 11


def tray_rects_kept(dbg):
    """toywm's copy of the tray's rects, on the screen: {key: [x, y, w, h]}."""
    b = bar(dbg)
    bx, by = b["band"][0], b["band"][1]
    return {k: [bx + x, by + y, w, h] for k, x, y, w, h in b.get("tray_rects", [])}


def tray_rects_sent(dbg):
    """The shell's tray, as it laid it out and sent it: {key: [x, y, w, h]}."""
    return {e["key"]: [e["x"], e["y"], e["w"], e["h"]] for e in dbg.taskbar().get("tray", [])}


def listed_states(dbg):
    return {t: state_of(dbg, t) for t in listed_titles(dbg)}


def tray_checks(dbg, qmp, res, tmp):
    """The tray (step 5): the shell's rects kept by toywm; the clock and the
    show-desktop strip hit by the shell, what they do done by toywm."""
    dbg.send("gui warp 2 2")
    dbg.settle()
    kept = poll(lambda: tray_rects_sent(dbg) and tray_rects_sent(dbg) == tray_rects_kept(dbg), 5.0)
    sent, held = tray_rects_sent(dbg), tray_rects_kept(dbg)
    res.check("the tray's rects toywm keeps are the ones the shell laid out, the clock and the strip among them",
              bool(kept) and WIN_CARD_CALENDAR in sent and WIN_TRAY_SHOWDESK in sent and WIN_TRAY_ALL in sent,
              f"shell {sent}, toywm {held}")
    # --- the clock: the shell's press, its hit, toywm's card
    clock = dbg.json("gui calendar --json").get("clock") or {}
    p0 = presses(dbg)
    if clock.get("w"):
        dbg.click(clock["cx"], clock["cy"])
    up = cards_are(dbg, "up") and shell(dbg)["shows"] == "calendar"
    res.check("a click on the clock is the shell's press, and opens the calendar card",
              up and presses(dbg) == p0 + 1 and dbg.taskbar()["tray_pressed"] == -1,
              f"clock {clock}, cards {shell(dbg)}, presses {p0} -> {presses(dbg)}")
    if clock.get("w"):
        dbg.click(clock["cx"], clock["cy"])
    res.check("...and a second click on it shuts the card", cards_are(dbg, "down"), str(shell(dbg)))
    # --- the show-desktop strip: every listed window down, then back
    before = listed_states(dbg)
    sd = dbg.taskbar().get("show_desktop") or {}
    if sd.get("w"):
        dbg.click(sd["cx"], sd["cy"])
    downed = poll(lambda: before and all(v == "minimized" for v in listed_states(dbg).values()) and
                  dbg.taskbar()["show_desktop"].get("active"), 10.0)
    res.check("a click on the show-desktop strip minimizes every window the strip lists",
              bool(downed), f"strip {sd}, before {before}, after {listed_states(dbg)}")
    if sd.get("w"):
        dbg.click(sd["cx"], sd["cy"])
    back = poll(lambda: listed_states(dbg) == before and not dbg.taskbar()["show_desktop"].get("active"), 10.0)
    res.check("...and a second click puts them back as they were", bool(downed) and bool(back),
              f"before {before}, after {listed_states(dbg)}")
    dbg.send("gui warp 2 2")
    dbg.settle()


def run_bar(dbg, qmp, res, tmp):
    """The strip (stage 4, step 4): the shell's buttons over toywm's ground,
    taking the pointer, never the focus. PUT BACK HOWEVER IT ENDS: a check
    that returns early must not leave the next tool a strip on the left, or
    windows it did not open."""
    try:
        bar_checks(dbg, qmp, res, tmp)
    finally:
        dbg.send("sh config unset desktop.taskbar.position")
        dbg.send("sh config unset desktop.taskbar.visibility")
        if not shell(dbg)["host"]:
            dbg.send("gui shell open")
            if ready(dbg):
                close(dbg)
        for t in (CALC, NOTEPAD, FS_TITLE):
            w = dbg.window(t)
            if w:
                dbg.send(f"gui kill {w['client_pid']}")
                dbg.wait_gone(t)


def bar_checks(dbg, qmp, res, tmp):
    s = ready(dbg, timeout=5.0)
    if not s:
        dbg.send("gui shell open")
        s = ready(dbg)
        close(dbg)
    if not res.check("the shell is there for the strip", bool(s), str(shell(dbg))):
        return
    dbg.spawn("/bin/wm/apps/calculator", CALC)
    dbg.spawn("/bin/wm/apps/notepad", NOTEPAD)
    dbg.send("gui warp 2 2")
    dbg.settle()
    titles = lambda: sorted(b["title"] for b in dbg.taskbar()["buttons"])  # noqa: E731
    shown = poll(lambda: bar(dbg)["shown"] and bar_report(dbg)["drawn"] and titles() == listed_titles(dbg) and
                 CALC in titles() and NOTEPAD in titles(), 10.0)
    if not res.check("the shell's strip shows, a button for each window the strip lists", bool(shown),
                     f"{bar(dbg)} {titles()} vs {listed_titles(dbg)}"):
        return
    dbg.settle()
    band = band_of(dbg)
    rep = bar_report(dbg)
    res.check("...its rect is the strip's band, and the shell is told the same",
              bar(dbg)["rect"] == band and [rep["x"], rep["y"], rep["w"], rep["h"]] == band and
              rep["edge"] == "bottom", f"bar {bar(dbg)['rect']}, shell {[rep['x'], rep['y'], rep['w'], rep['h']]}, "
              f"band {band}")

    # --- toywm's ground under it, the shell's pixels over it
    bar_focus(dbg, NOTEPAD)
    dbg.settle()
    tb = dbg.taskbar()
    last = max(b["x"] + b["w"] for b in tb["buttons"])
    gx, gy = (last + tb["tray_x"]) // 2, band[1] + band[3] // 2
    nb = bar_button(dbg, NOTEPAD)
    from PIL import Image
    path = os.path.join(tmp, "bar.png")
    qmp.screenshot(path)
    img = Image.open(path).convert("RGB")
    res.check("...toywm's ground where the shell drew none: the bar, and its hairline",
              img.getpixel((gx, gy)) == rgb(tb["bar"]) and img.getpixel((gx, band[1])) == rgb(tb["edge"]),
              f"{img.getpixel((gx, gy))} vs {rgb(tb['bar'])}, {img.getpixel((gx, band[1]))} vs {rgb(tb['edge'])}")
    nx, ny, _, _ = btn_box(tb, nb)
    res.check("...and the shell's focused button over it",
              bool(nb) and img.getpixel((nx + 4, ny + 4)) != rgb(tb["bar"]),
              f"{img.getpixel((nx + 4, ny + 4))} vs the bar {rgb(tb['bar'])}")

    # --- hover and motion are the shell's
    calc_b = bar_button(dbg, CALC)
    dbg.send(f"gui warp {calc_b['cx']} {calc_b['cy']}")
    lit = poll(lambda: dbg.taskbar()["hover"] == calc_b["index"], 5.0)
    last_ev = bar_report(dbg)["last"]
    res.check("motion over it reaches the shell, in its own coordinates, and lights the button",
              bool(lit) and last_ev["ev"] == "motion" and last_ev["x"] == calc_b["cx"] - band[0] and
              last_ev["y"] == calc_b["cy"] - band[1], f"{last_ev}, hover {dbg.taskbar()['hover']}")
    dbg.send("gui wheel -1")
    res.check("...and the wheel", bool(poll(lambda: bar_report(dbg)["last"]["ev"] == "wheel", 5.0)),
              str(bar_report(dbg)["last"]))
    dbg.send("gui warp 2 2")
    res.check("...and the leave", bool(poll(lambda: bar_report(dbg)["last"]["ev"] == "leave" and
                                             dbg.taskbar()["hover"] == -1, 5.0)), str(bar_report(dbg)["last"]))

    # --- a press off the buttons: the shell's, and no window's. Notepad is
    # put under the strip there, so a press that went past the shell would land
    # in it and raise it over the focused Calculator.
    n = dbg.window(NOTEPAD)
    px_ = gx
    tx, ty = n["x"] + n["w"] // 2, n["y"] + 10
    dbg.send(f"gui drag {tx} {ty} {px_} {band[1] - 80} 8")
    dbg.settle()
    n = dbg.window(NOTEPAD)
    under = n["x"] < px_ < n["x"] + n["w"] and n["y"] < gy < n["y"] + n["h"]
    bar_focus(dbg, CALC)
    dbg.settle()
    if not res.check("Calculator in front, Notepad reaching under the strip", focused(dbg) == CALC and under,
                     f"focused {focused(dbg)}, notepad {n}"):
        return
    c = dbg.window(CALC)
    title_box = (c["x"] + 2, c["y"] + 2, c["w"] - 4, 20)
    t_before = crop(qmp, tmp, "tb_before", title_box)
    p0 = presses(dbg)
    dbg.click(px_, gy)
    dbg.settle()
    t_after = crop(qmp, tmp, "tb_after", title_box)
    res.check("a press on the strip off its buttons is the shell's, over a window under the strip",
              under and presses(dbg) == p0 + 1, f"under={under} presses {p0} -> {presses(dbg)}, notepad {n}")
    res.check("...and focuses nothing: the window in front keeps the focus and its title bar",
              focused(dbg) == CALC and share_changed(t_before, t_after) == 0,
              f"focused {focused(dbg)}, title bar {share_changed(t_before, t_after):.0%} changed")

    # --- a click on a button is its window's CLICK
    nb = bar_button(dbg, NOTEPAD)
    c0 = bar_report(dbg)["clicks"]
    dbg.click(nb["cx"], nb["cy"])
    res.check("a click on a button activates its window", bool(poll(lambda: focused(dbg) == NOTEPAD, 10.0)) and
              bar_report(dbg)["clicks"] == c0 + 1, f"focused {focused(dbg)}")
    # THE POINTER OFF THE STRIP FIRST: a hovered button is lit too, so with it
    # still on the button a broken focus mark would pass. Calculator's button,
    # neither focused nor hovered, is the control: it must be the bar's colour.
    dbg.warp_cursor(qmp, 2, 2)
    def marked():
        tb = dbg.taskbar()
        x, y, _, _ = btn_box(tb, bar_button(dbg, NOTEPAD))
        cx, cy, _, _ = btn_box(tb, bar_button(dbg, CALC))
        return (pixel(qmp, tmp, x + 4, y + 4) != rgb(tb["bar"]) and
                pixel(qmp, tmp, cx + 4, cy + 4) == rgb(tb["bar"]))
    res.check("...and the button marks it, the other button not", bool(poll(marked, 5.0)),
              str(bar_button(dbg, NOTEPAD)))

    # --- a popup's grab comes first: Start up, a press on a button ends it
    if open_start(dbg):
        p0 = presses(dbg)
        cb = bar_button(dbg, CALC)
        dbg.click(cb["cx"], cb["cy"])
        res.check("a popup's grab comes first: a press on the strip ends Start and reaches no button",
                  is_(dbg, "down") and presses(dbg) == p0 and focused(dbg) == NOTEPAD,
                  f"start {shell(dbg)['start']}, presses {p0} -> {presses(dbg)}, focused {focused(dbg)}")
    else:
        res.check("Start opens over the shell's strip", False, str(shell(dbg)))
    # ...and a client's: Notepad's File menu, from its menu bar
    n = dbg.window(NOTEPAD)
    dbg.click(n["content"]["x"] + 15, n["content"]["y"] + 10)
    menu = poll(lambda: any(w["popup"] and w["client_pid"] == n["client_pid"] for w in dbg.windows()), 5.0)
    p0 = presses(dbg)
    cb = bar_button(dbg, CALC)
    dbg.click(cb["cx"], cb["cy"])
    dbg.settle()
    res.check("...and a client's: a press on the strip ends Notepad's menu and reaches no button",
              bool(menu) and not any(w["popup"] and w["client_pid"] == n["client_pid"] for w in dbg.windows()) and
              presses(dbg) == p0 and focused(dbg) == NOTEPAD,
              f"menu={bool(menu)}, presses {p0} -> {presses(dbg)}, focused {focused(dbg)}")

    # --- a fullscreen window covers it (/tests/fsclient asks for it at once)
    tb = dbg.taskbar()
    cb = bar_button(dbg, CALC)
    fsw = dbg.spawn("/tests/fsclient", FS_TITLE)
    fs = poll(lambda: (dbg.window(FS_TITLE) or {}).get("state") == "fullscreen", 10.0)
    if fs:
        dbg.settle()
        p0 = presses(dbg)
        dbg.click(cb["cx"], cb["cy"])
        dbg.settle()
        res.check("a fullscreen window covers it: not shown, no press",
                  not bar(dbg)["shown"] and presses(dbg) == p0, f"{bar(dbg)}, presses {p0} -> {presses(dbg)}")
    else:
        res.check("a fullscreen client opens", False, str(dbg.window(FS_TITLE)))
    if fsw or dbg.window(FS_TITLE):
        dbg.send(f"gui kill {(dbg.window(FS_TITLE) or fsw)['client_pid']}")
        dbg.wait_gone(FS_TITLE)

    # --- a side edge: the band again
    dbg.send("sh config set desktop.taskbar.position left")
    side = poll(lambda: dbg.taskbar().get("position") == "left" and bar(dbg)["rect"] == band_of(dbg) and
                bar_report(dbg)["edge"] == "left" and
                [bar_report(dbg)[k] for k in ("x", "y", "w", "h")] == band_of(dbg), 10.0)
    res.check("on the left edge its rect is the band there, and the shell is told so", bool(side),
              f"bar {bar(dbg)['rect']} band {band_of(dbg)} shell {bar_report(dbg)['edge']}")
    dbg.send("sh config unset desktop.taskbar.position")
    poll(lambda: dbg.taskbar().get("position") == "bottom" and bar(dbg)["rect"] == band_of(dbg), 10.0)
    dbg.send("gui warp 2 2")
    dbg.settle()

    # --- auto-hide: a slide moves the band every frame, and the shell hears
    # of it once it is over, not once a frame, and draws nothing for a move
    r0 = bar_report(dbg)
    dbg.send("sh config set desktop.taskbar.visibility autohide")
    # Over when the shell's place for it is the band's: told at the slide's end.
    hid = poll(lambda: dbg.taskbar().get("visibility") == "autohide" and not bar_report(dbg)["out"] and
               [bar_report(dbg)[k] for k in ("x", "y", "w", "h")] == band_of(dbg), 10.0)
    dbg.settle()
    r1 = bar_report(dbg)
    # The tray's own frames are not the slide's: its clock turns each second.
    heard = r1["heard"] - r0["heard"]
    redraws = (r1["redraws"] - r0["redraws"]) - (r1.get("tray_redraws", 0) - r0.get("tray_redraws", 0))
    res.check("a slide away is told to the shell a few times, not once a frame, and redrawn at most as often",
              bool(hid) and heard <= 3 and redraws <= heard,
              f"hidden {bool(hid)}, heard {heard}, redrawn {redraws} besides the tray's")
    dbg.send("sh config unset desktop.taskbar.visibility")
    poll(lambda: dbg.taskbar().get("visibility") == "show" and bar_report(dbg)["out"], 10.0)
    dbg.settle()

    tray_checks(dbg, qmp, res, tmp)

    # --- the shell down: the ground alone, the tray with it; back: the strip back
    tb = dbg.taskbar()
    cb = bar_button(dbg, CALC)
    clock = dbg.json("gui calendar --json").get("clock") or {}
    down = kill_until_down(dbg)
    if down:
        dbg.settle()
        path = os.path.join(tmp, "down.png")
        qmp.screenshot(path)
        img = Image.open(path).convert("RGB")
        row = [img.getpixel((x, gy)) for x in range(band[0], band[0] + band[2])]
        other = sorted({p for p in row if p != rgb(tb["bar"])})
        was = focused(dbg)
        dbg.click(cb["cx"], cb["cy"])
        dbg.settle()
        res.check("the shell down, the strip is the ground alone, the tray too -- and takes the press",
                  not bar(dbg)["shown"] and not other and focused(dbg) == was,
                  f"{bar(dbg)} {len(other)} colours not the ground's {other[:4]}, focused {was} -> {focused(dbg)}")
        if clock.get("w"):
            dbg.click(clock["cx"], clock["cy"])
            dbg.settle()
        res.check("...and toywm keeps no tray: no clock rect, and a press where it was opens nothing",
                  not dbg.json("gui calendar --json").get("clock", {}) and bool(clock.get("w")) and
                  cards(dbg) == "down", f"clock was {clock}, now {dbg.json('gui calendar --json').get('clock')}, "
                  f"cards {cards(dbg)}")
    else:
        res.check("the shell can be kept down", False, str(shell(dbg)))
    dbg.send("gui shell open")
    s = ready(dbg)
    close(dbg)
    back = poll(lambda: bar(dbg)["shown"] and bar_button(dbg, CALC), 15.0)
    dbg.settle()
    res.check("...and the next shell brings the strip back", bool(s) and bool(back), str(bar(dbg)))
    for t in (CALC, NOTEPAD):
        w = dbg.window(t)
        if w:
            dbg.send(f"gui kill {w['client_pid']}")
            dbg.wait_gone(t)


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
            run_windows(dbg, qmp, res, tmp)
            run_bar(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ndeskshell_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
