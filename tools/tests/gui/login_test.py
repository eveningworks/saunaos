#!/usr/bin/env python3
"""tools/tests/gui/login_test.py -- passwords, sign-out and the login screen.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/login_test.py

WHAT IT CHECKS (users D2b, docs/design/users-design.md)
------------------------------------------------
  * System Settings > Users, opened as the desktop's account, shows the
    account, "Set password..." and "Sign in automatically" switched on;
  * its Set password dialog greys Set until the two fields agree, and Set
    stores the password: `passwd -S` says P, and automatic sign-in is
    turned off (`login.autologin` empty);
  * the page then offers Change and Remove, the switch off;
  * the Leave page's Sign out ends the session: the desktop exits and the
    LOGIN SCREEN comes up, run by the greeter, drawn (the field white, the
    arrow in the accent);
  * a wrong password there is refused ("Wrong password"), the field
    emptied, and the greeter stays;
  * the right one starts the session again: a desktop that is not the
    greeter, its compositor running as `user`;
  * (users D2c) behind the login screen the console runs /bin/login, not
    a shell; Super+L locks the session, a wrong password keeps it locked
    and the right one unlocks it; Start's Lock button locks it the same way.
  * (2026-11-26) with two keyboard layouts the login screen's bottom-left
    Keyboard button opens the layout list over it, drawn (the card's light
    pixels above the button), and a row switches the layout; and a
    sign-out and a sign-in HAND OVER the screen -- the kernel holds the
    last frame ("handed over") and never gives it to the console between;
    the password field's eye is drawn once something is typed, and a click
    shows the letters and a second the stars again.
  * (2026-11-28, mockup N2) the login screen's network button, left of
    Restart, shows the network's icon and opens a read-only card above it
    (dark glass, the address in it); a click on the card keeps it open, a
    click outside only closes it -- the Keyboard button beneath that click
    opens nothing.
  * (users D3c) the person's own font size and pointer speed (in
    ~/.config/saunaos.conf) and scale (~/.config/desktop.conf): the login
    screen has the MACHINE's -- the kernel's values, fontd running as
    `greeter` at the machine's scale -- and signing in applies the
    person's -- fontd restarted as `user`, at 125%; signing out with them
    live puts the machine's back.

  * (2027-01-02, mockup C) CAPS LOCK, by the real key: on the login screen
    and on the lock screen `gui login` says it, the amber line is drawn
    under the field and the mark in it; beside "Wrong password" both lines
    show, and turning it off takes only its own away.
  * the Change password dialog's three fields start at one place, as far
    apart as each other, the first's label level with it.

What a broken version would still pass, and what stops it: a greeter
that let any password in passes the sign-in, so a wrong one must be
refused first; a sign-out that only restarted the desktop passes "a
desktop is back", so the login screen must be seen in between, with
`greeter` true; a Set that saved nothing passes the dialog's closing, so
`passwd -S` is asked.

It puts the machine back: no password, automatic sign-in on.

POSITIVE CONTROL: drop toywm.c's usetting_session_apply() -- "signing in
applies the person's" goes red; drop init's settings_revert() from
session_end() -- "signing out puts the machine's back" goes red.
make privd's pass_check() always 1 -- "a wrong password
is refused" goes red. Drop leave_page.c's wm_compositor_handover(1) --
"a sign-out hands the screen over" goes red; drop the "loginlayout" row
from wm_overlay.c -- "the list draws over the login screen" goes red;
make wm_login.c's press-outside branch fall through -- "a click outside
only closes the card" goes red; give network_icon() a name with no icon --
"...showing the network's icon" goes red.
"""

RUNNER = {
    "covers": "users D2b: Settings > Users sets a password, Sign out to the login screen, a wrong and a right sign-in",
}

import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from PIL import Image                           # noqa: E402

PW = "sauna-lo1"
SETTINGS = "System Settings"
ACCENT = (70, 110, 160)
WM_CURSOR_NORMAL, WM_CURSOR_TEXT = 0, 4   # enum wm_cursor_kind

_res = Results()
check = _res.check


def login_state(dbg):
    """`gui login`, or {} while no compositor answers (one is starting)."""
    try:
        return dbg.json("gui login") or {}
    except (ValueError, OSError):
        return {}


def compositor_log(dbg):
    """(handed over, console restored) counts in the kernel log."""
    out = dbg.send("sh dash -c \"dmesg | grep 'win: compositor'\"") or ""
    return out.count("handed over"), out.count("console restored")


def keyboard_round(dbg, qmp, tmp):
    """The login screen's Keyboard button and its list (mockup K1)."""
    st = poll(lambda: (lambda c: c if c.get("keyboard", {}).get("w") else None)(
        {c["name"]: c for c in login_state(dbg).get("controls", [])}), 10, 0.3)
    check("with two layouts the login screen has a Keyboard button", bool(st), str(login_state(dbg))[:200])
    if not st:
        return
    kb = st["keyboard"]
    scr = dbg.json("gui state --json")["screen"]
    dbg.warp_cursor(qmp, scr["w"] - 5, 5, settle=False)
    dbg.settle()
    before_p = os.path.join(tmp, "login-layout-closed.png")
    qmp.screenshot(before_p)
    before = Image.open(before_p).convert("RGB")
    # THE BUTTON'S TEXT ON THE HOSTNAME'S LINE: the topmost row of light
    # text pixels in each, the button's (white) and the hostname's beside it.
    def text_top(x0, x1, y0, y1, floor):
        for y in range(y0, y1):
            if any(min(before.getpixel((x, y))) > floor for x in range(x0, x1)):
                return y
        return None
    bt = text_top(kb["x"] + 6, kb["x"] + kb["w"] // 2, kb["y"] + 2, kb["y"] + kb["h"] - 2, 240)
    ht = text_top(kb["x"] + kb["w"] + 8, min(kb["x"] + kb["w"] + 160, scr["w"]), kb["y"] - 4, kb["y"] + kb["h"] + 4, 200)
    check("the Keyboard button's text and the computer's name sit on one line",
          bt is not None and ht is not None and abs(bt - ht) <= 1, f"button text top {bt}, name top {ht}")
    # FLAT AT REST, as Restart and Shut down are: inside the capsule's left
    # end (no text there) is the background just left of it, not glass.
    # A 3x3 mean each side, so a textured background's one pixel cannot decide.
    def mean(x0, y0):
        px = [before.getpixel((x, y)) for x in range(x0, x0 + 3) for y in range(y0 - 1, y0 + 2)]
        return tuple(sum(p[i] for p in px) // len(px) for i in range(3))
    cy = kb["y"] + kb["h"] // 2
    inside, outside = mean(kb["x"] + 2, cy), mean(max(kb["x"] - 6, 0), cy)
    check("...and the button has no background until it is pointed at",
          max(abs(a - b) for a, b in zip(inside, outside)) <= 12, f"inside {inside}, outside {outside}")
    dbg.click(kb["cx"], kb["cy"])
    lay = poll(lambda: (lambda j: j if j.get("open") else None)(dbg.json("gui layout --json") or {}), 5, 0.2)
    check("a click on it opens the layout list", bool(lay), str(dbg.json("gui layout --json"))[:200])
    if not lay:
        return
    scr = dbg.json("gui state --json")["screen"]
    dbg.warp_cursor(qmp, scr["w"] - 5, 5, settle=False)
    shot = os.path.join(tmp, "login-layout.png")
    qmp.screenshot(shot)
    img = Image.open(shot).convert("RGB")
    # The login screen's own dark glass (mockup D1): the corner above the
    # button changes when it opens, and the active row is tinted the accent.
    row = lay["rows"][0]
    changed = sum(1 for x in range(kb["x"], kb["x"] + kb["w"]) for y in range(row["cy"] - 8, row["cy"] + 8)
                  if img.getpixel((x, y)) != before.getpixel((x, y)))
    check("...and the list draws over the login screen, above the button", changed > 200 and row["cy"] < kb["y"],
          f"{changed} pixels changed at the first row, row y {row['cy']} vs button y {kb['y']}")
    act = lay.get("active", 0)
    ar = lay["rows"][act]
    px = img.getpixel((kb["x"] + kb["w"] - 12, ar["cy"]))
    check("...its active layout's row tinted the accent", px[2] > px[0] + 30, f"pixel {px} on row {act}")
    us = lay.get("codes", []).index("us") if "us" in lay.get("codes", []) else -1
    if us >= 0:
        r = lay["rows"][us]
        dbg.click(r["cx"], r["cy"])
        v = _res.check_eventually("a row switches the layout", lambda: (dbg.send("sh config get system.keyboard.layout") or "").strip(),
                                  ok=lambda v: v == "us", timeout=5)
        j = dbg.json("gui layout --json") or {}
        check("...and closes the list", not j.get("open"), str(j)[:120])


def network_round(dbg, qmp, tmp):
    """The login screen's network button and its card (mockup N2)."""
    def ctls():
        return {c["name"]: c for c in login_state(dbg).get("controls", [])}
    c = ctls()
    nb, kb = c.get("network"), c.get("keyboard")
    check("the login screen has a network button", bool(nb and nb.get("w")), str(c)[:200])
    if not (nb and nb.get("w")):
        return
    rs = c.get("restart", {})
    check("...left of Restart, on its row", nb["x"] + nb["w"] <= rs.get("x", 0) and nb["y"] == rs.get("y"),
          f"network {nb}, restart {rs}")
    check("...its card closed at first", not c.get("netcard", {}).get("w"), str(c.get("netcard")))
    scr = dbg.json("gui state --json")["screen"]
    dbg.warp_cursor(qmp, 5, scr["h"] // 2, settle=False)
    dbg.settle()
    p = os.path.join(tmp, "login-net-closed.png")
    qmp.screenshot(p)
    before = Image.open(p).convert("RGB")
    # THE ICON IS DRAWN: white ink in the button's top half, where a
    # missing icon leaves the dimmed wallpaper -- the label below it is
    # white too, so the band stops above the label.
    ink = sum(1 for x in range(nb["x"], nb["x"] + nb["w"]) for y in range(nb["y"], nb["y"] + nb["h"] * 45 // 100)
              if min(before.getpixel((x, y))) > 235)
    check("...showing the network's icon", ink > 20, f"{ink} white pixels above the label")

    dbg.click(nb["cx"], nb["cy"])
    card = poll(lambda: (lambda k: k if k.get("w") else None)(ctls().get("netcard", {})), 5, 0.2)
    check("a click on it opens the network card", bool(card), str(ctls().get("netcard")))
    if not card:
        return
    check("...above the button", card["y"] + card["h"] <= nb["y"], f"card {card}, button {nb}")
    dbg.warp_cursor(qmp, 5, scr["h"] // 2, settle=False)
    dbg.settle()
    p = os.path.join(tmp, "login-net-open.png")
    qmp.screenshot(p)
    img = Image.open(p).convert("RGB")
    box = [(x, y) for x in range(card["x"] + 4, card["x"] + card["w"] - 4, 3)
           for y in range(card["y"] + 4, card["y"] + card["h"] - 4, 3)]
    changed = sum(1 for xy in box if img.getpixel(xy) != before.getpixel(xy))
    dark = sum(1 for xy in box if max(img.getpixel(xy)) < 70)
    white = sum(1 for xy in box if min(img.getpixel(xy)) > 235)
    check("...drawn: dark glass where it was not, with white text on it",
          changed > len(box) // 2 and dark > len(box) // 2 and white > 3,
          f"{changed} changed, {dark} dark, {white} white of {len(box)} sampled")

    dbg.click(card["x"] + card["w"] // 2, card["y"] + card["h"] // 2)
    dbg.settle()
    check("a click on the card keeps it open", bool(ctls().get("netcard", {}).get("w")), str(ctls().get("netcard")))
    if kb and kb.get("w"):
        dbg.click(kb["cx"], kb["cy"])
        dbg.settle()
        lay = dbg.json("gui layout --json") or {}
        check("a click outside only closes the card: the Keyboard button beneath opens nothing",
              not ctls().get("netcard", {}).get("w") and not lay.get("open"),
              f"card {ctls().get('netcard')}, layout open {lay.get('open')}")
    else:
        dbg.click(nb["cx"], nb["cy"])
        dbg.settle()
        check("a second click on the button closes the card", not ctls().get("netcard", {}).get("w"),
              str(ctls().get("netcard")))


LOGIN_AMBER = (250, 214, 165)   # wm_login.c's AMBER
MARK = (160, 92, 0)             # the theme's warning ink, the mark in the field


def caps_round(dbg, qmp, tmp, where):
    """Caps Lock on and off again, by the real key, over a field with text in it."""
    f = {c["name"]: c for c in login_state(dbg).get("controls", [])}.get("field")
    if not f:
        check(f"{where}: the field is there for Caps Lock", False, str(login_state(dbg))[:160])
        return
    scr = dbg.json("gui state --json")["screen"]

    def near(p, want, tol):
        return all(abs(a - b) <= tol for a, b in zip(p, want))

    def ink(tag):
        """(amber pixels in the two lines under the field, the mark's in it)"""
        dbg.warp_cursor(qmp, scr["w"] - 5, 5, settle=False)
        dbg.settle()
        p = os.path.join(tmp, f"login-caps-{tag}.png")
        qmp.screenshot(p)
        img = Image.open(p).convert("RGB")
        under = sum(1 for x in range(f["x"], f["x"] + f["w"]) for y in range(f["y"] + f["h"] + 4, f["y"] + 3 * f["h"])
                    if near(img.getpixel((x, y)), LOGIN_AMBER, 30))
        mark = sum(1 for x in range(f["x"] + f["w"] - 2 * f["h"], f["x"] + f["w"] - 2)
                   for y in range(f["y"] + 3, f["y"] + f["h"] - 3) if near(img.getpixel((x, y)), MARK, 40))
        return under, mark

    u0, m0 = ink("off")
    check(f"{where}: with Caps Lock off nothing is said", login_state(dbg).get("caps") is False and m0 == 0,
          f"{u0} amber under, {m0} in the field")
    qmp.send_key("caps_lock")
    on = poll(lambda: login_state(dbg).get("caps") or None, 10, 0.2)
    check(f"{where}: Caps Lock is said", bool(on), str(login_state(dbg))[:200])
    u1, m1 = ink("on")
    check(f"{where}: ...in words under the field", u1 > u0 + 60, f"{u0} -> {u1} amber pixels")
    check(f"{where}: ...and by the mark in it", m1 > 12, f"{m0} -> {m1} pixels of the mark")
    msg = login_state(dbg).get("message")
    qmp.send_key("caps_lock")
    off = poll(lambda: login_state(dbg).get("caps") is False or None, 10, 0.2)
    u2, m2 = ink("again")
    check(f"{where}: turned off, both go and what was there stays", bool(off) and m2 == 0 and abs(u2 - u0) <= 8
          and login_state(dbg).get("message") == msg, f"{u2} amber (was {u0}), {m2} of the mark, {msg!r}")


def change_dialog_round(dbg, qmp, tmp):
    """Change password's fields in one column (2027-01-02)."""
    dbg.logs("settings.users: layout", clear=True)
    click_widget(dbg, "users_change", SETTINGS)
    if not check("Change... opens its dialog", dbg.wait_window("Change password") is not None):
        return
    dbg.window_settled("Change password")
    d = dialog_widgets(dbg, "Change password", "users_ok")
    rows = [d.get(n) for n in ("users_current", "newpw_field", "newpw_confirm")]
    if not check("...laid out with its three fields and the label", all(rows) and "users_current_label" in d, str(sorted(d))):
        return
    check("the three fields are one column", len({(r[2], r[4]) for r in rows}) == 1, str(rows))
    check("...evenly spaced", rows[1][3] - rows[0][3] == rows[2][3] - rows[1][3], str(rows))
    check("...and the first's label is level with it", abs(d["users_current_label"][1] - rows[0][1]) <= 1,
          f"label {d['users_current_label']}, field {rows[0]}")

    # CAPS LOCK PRESSED IN ANOTHER WINDOW: the dialog, coming back, draws the
    # mark at once, with no key of its own to tell it.
    def mark():
        p = os.path.join(tmp, "change-caps.png")
        dbg.settle()
        qmp.screenshot(p)
        img = Image.open(p).convert("RGB")
        x1, cy = rows[0][2] + rows[0][4], rows[0][1]
        return sum(1 for x in range(x1 - 40, x1 - 2) for y in range(cy - 12, cy + 12)
                   if all(abs(a - b) <= 40 for a, b in zip(img.getpixel((x, y)), MARK)))

    def locks():
        return ((dbg.send("sh config get input.locks") or "").split() or ["?"])[0]
    def back():
        """To the dialog by Settings' taskbar button: no key and no click of its own."""
        b = next((b for b in dbg.taskbar()["buttons"] if b.get("title") == SETTINGS), None)
        if b:
            dbg.click(b["cx"], b["cy"])
        return bool(poll(lambda: (dbg.window("Change password") or {}).get("focused") or None, 5, 0.2))
    dbg.send("gui spawn /bin/wm/apps/notepad")
    other = poll(lambda: next((w["title"] for w in dbg.windows() if "Notepad" in w["title"]), None), 15, 0.3)
    if check("another window opens beside the dialog", bool(other) and dbg.focus_window(other)):
        qmp.send_key("caps_lock")
        poll(lambda: locks() == "4" or None, 5, 0.2)
        here = back()
        m = mark()
        check("Caps Lock pressed there shows in the dialog when it is back", here and m > 12,
              f"dialog focused {here}, {m} pixels of the mark")
        dbg.focus_window(other)
        qmp.send_key("caps_lock")
        poll(lambda: locks() == "0" or None, 5, 0.2)
        here = back()
        m = mark()
        check("...and is gone when it was turned off there", here and m == 0,
              f"dialog focused {here}, {m} pixels of the mark")
        dbg.close_window(other)
    dbg.key("0x1b")
    dbg.wait_gone("Change password")


def reveal_round(dbg, qmp, tmp):
    """The field's eye (uui_textbox `revealed`): drawn once something is
    typed, and a click shows the letters, a second the stars again."""
    f = {c["name"]: c for c in login_state(dbg).get("controls", [])}.get("field")
    if not f:
        check("the login field is there for its eye", False, str(login_state(dbg))[:160])
        return
    scr = dbg.json("gui state --json")["screen"]
    eye_x, eye_y = f["x"] + f["w"] - f["h"] // 2, f["y"] + f["h"] // 2
    text_box = (f["x"] + 4, f["y"] + 4, f["x"] + f["w"] - f["h"] - 2, f["y"] + f["h"] - 4)

    def shot(tag):
        dbg.warp_cursor(qmp, scr["w"] - 5, 5, settle=False)
        dbg.settle()
        p = os.path.join(tmp, f"login-eye-{tag}.png")
        qmp.screenshot(p)
        return Image.open(p).convert("RGB")

    # THE POINTER: the arrow over the eye, which is a button, the text
    # cursor over the letters.
    dbg.warp_cursor(qmp, eye_x, eye_y, settle=False)
    on_eye = poll(lambda: dbg.cursor_shape() == WM_CURSOR_NORMAL or None, 5, 0.2)
    check("the pointer is the arrow over the eye", bool(on_eye), f"shape {dbg.cursor_shape()}")
    dbg.warp_cursor(qmp, f["x"] + 12, eye_y, settle=False)
    on_text = poll(lambda: dbg.cursor_shape() == WM_CURSOR_TEXT or None, 5, 0.2)
    check("...and the text cursor over the letters", bool(on_text), f"shape {dbg.cursor_shape()}")
    img = shot("hidden")
    eye_box = (f["x"] + f["w"] - f["h"] + 4, f["y"] + 4, f["x"] + f["w"] - 4, f["y"] + f["h"] - 4)
    ink = sum(1 for x in range(eye_box[0], eye_box[2]) for y in range(eye_box[1], eye_box[3])
              if sum(img.getpixel((x, y))) < 3 * 200)
    check("with a password typed, the field draws its eye", ink > 8, f"{ink} dark pixels in the eye's square")
    # Pixels that differ between two crops of the text. THE CARET BLINKS in
    # it (2 px wide, a row tall): a few dozen pixels it may explain, the
    # letters against the stars it cannot.
    def differ(a, b):
        return sum(1 for pa, pb in zip(a.getdata(), b.getdata()) if pa != pb)
    caret_px = 3 * f["h"]
    hidden = img.crop(text_box)
    dbg.click(eye_x, eye_y)
    shown = shot("shown").crop(text_box)
    d = differ(hidden, shown)
    check("a click on the eye shows the password: the field's text changes", d > caret_px,
          f"{d} pixels differ (the caret alone could be {caret_px})")
    dbg.click(eye_x, eye_y)
    again = shot("again").crop(text_box)
    d = differ(hidden, again)
    check("...and a second hides it again, as it was", d <= caret_px, f"{d} pixels differ from the first")


def type_text(dbg, text):
    dbg.input([f"key 0x{ord(c):02x}" for c in text])


def click_widget(dbg, name, title):
    x, y = dbg.widget_center(name, title)
    dbg.click(x, y)


def dialog_widgets(dbg, title, want, timeout=8.0):
    """A uapp DIALOG publishes no widget map, only its layout log
    (`settings.users: layout <name> x y w h`, content-relative, behind
    desktop.layout_log, which enter_gui() turns on): on the screen, each one's centre x and y, then its left, top and width."""
    deadline = time.time() + timeout
    found = {}
    while time.time() < deadline and want not in found:
        for ln in dbg.logs("settings.users: layout", clear=True):
            m = re.search(r"layout (\w+) (-?\d+) (-?\d+) (\d+) (\d+)", ln)
            if m:
                found[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
        time.sleep(0.2)  # sleep-ok: polls the dialog's layout log, which has no wait of its own
    win = next((w for w in dbg.windows() if w["title"] == title), None)
    if not win:
        return {}
    ox, oy = win["content"]["x"], win["content"]["y"]
    return {n: (ox + r[0] + r[2] // 2, oy + r[1] + r[3] // 2, ox + r[0], oy + r[1], r[2]) for n, r in found.items()}


def click_in_dialog(dbg, d, name):
    if name in d:
        dbg.input([f"click {d[name][0]} {d[name][1]}"])
    return name in d


def set_password(dbg, qmp, tmp):
    # Through the desktop, so it holds the seat: privd asks about a first
    # password only from the machine. The question is exit_sudo_test.py's.
    dbg.prompt_policy("allow")
    dbg.send("gui spawn /bin/wm/system/settings login.autologin")
    win = dbg.wait_window(SETTINGS)
    check("System Settings opens, as the desktop's account", win is not None)
    if not win:
        return False
    w = dbg.wait_widget(SETTINGS, "users_set")
    have = dbg.widgets(SETTINGS)
    check("System > Users shows the account, its password and automatic sign-in",
          all(n in have for n in ("users_account", "users_password", "users_auto")) and w is not None,
          ", ".join(sorted(k for k in have if k.startswith("users"))))
    click_widget(dbg, "users_set", SETTINGS)
    dlg = dbg.wait_window("Set password")
    check("Set password... opens its dialog", dlg is not None)
    if not dlg:
        return False
    dbg.window_settled("Set password")
    d = dialog_widgets(dbg, "Set password", "users_ok")
    check("the dialog lays out the new password twice and Set",
          all(n in d for n in ("users_new", "users_ok", "users_cancel")), str(sorted(d)))
    click_in_dialog(dbg, d, "newpw_field")
    type_text(dbg, PW)
    click_in_dialog(dbg, d, "newpw_confirm")
    type_text(dbg, PW[:-1])
    click_in_dialog(dbg, d, "users_ok")
    st = dbg.send("sh passwd -S user") or ""
    check("Set does nothing while the two differ: the dialog stays, no password",
          dbg.window("Set password") is not None and "user NP" in st, st.strip()[-60:])
    click_in_dialog(dbg, d, "newpw_confirm")
    type_text(dbg, PW[-1])
    dbg.key("0x0a")   # Enter in the field is Set, as in any such dialog
    gone = dbg.wait_gone("Set password", timeout=40)
    check("Enter (Set) closes the dialog once privd has the password", gone)
    st = dbg.send("sh passwd -S user") or ""
    check("passwd -S says user has a password", "user P" in st, st.strip()[-60:])
    al = dbg.send("sh config get login.autologin") or ""
    # `config get` prints the value alone: an empty line, no account.
    check("...and automatic sign-in was turned off", al.strip() == "", repr(al.strip()[-80:]))
    dbg.wait_widget(SETTINGS, "users_change")
    have = dbg.widgets(SETTINGS)
    check("the page now offers Change and Remove", "users_change" in have and "users_remove" in have,
          ", ".join(sorted(k for k in have if k.startswith("users"))))
    change_dialog_round(dbg, qmp, tmp)
    dbg.close_window(SETTINGS)
    return True


# --- users D3c: the person's settings at sign-in --------------------------

D3C_KEYS = ("system.font.size", "system.mouse.speed")


def kernel_values(dbg):
    return {k: (dbg.send(f"sh config get {k}") or "").strip() for k in D3C_KEYS}


def fontd_user(dbg):
    """The account fontd runs as, from `ps --user`, or None."""
    for ln in (dbg.send("sh ps --user") or "").splitlines():
        if re.search(r"\bfontd\b", ln):
            m = re.search(r"\b(user|greeter|root)\b", ln)
            return m.group(1) if m else None
    return None


def fontd_scale(dbg):
    m = re.search(r"at (\d+)%", dbg.send("diag font") or "")
    return int(m.group(1)) if m else None


def person_settings(dbg, machine):
    """The person's own values, written into their files as the account."""
    want = {"system.font.size": str(int(machine["system.font.size"] or 16) + 2),
            "system.mouse.speed": "40" if machine["system.mouse.speed"] != "40" else "60"}
    dbg.send("as user mkdir -p $HOME/.config")
    dbg.send("as user printf 'font.size=%s\\nmouse.speed=%s\\n' > $HOME/.config/saunaos.conf"
             % (want["system.font.size"], want["system.mouse.speed"]))
    got = dbg.send("as user cat $HOME/.config/saunaos.conf") or ""
    check("the person's own values are in ~/.config/saunaos.conf",
          f"font.size={want['system.font.size']}" in got, got[-120:])
    return want


def person_scale(dbg):
    """The person's display scale -- live the moment it is written in a
    session (Scope=user), so written while the login screen is up."""
    dbg.send("as user printf 'scale=125\\n' >> $HOME/.config/desktop.conf")   # a key is its bare name


def person_cleanup(dbg):
    dbg.send("as user rm -f $HOME/.config/saunaos.conf")
    dbg.send("sh config unset display.scale")   # the person's, as `as user config`


def sign_out(dbg):
    dbg.send("gui leave show signout")
    j = dbg.json("gui leave --json") or {}
    ctl = {c.get("name"): c for c in j.get("controls", [])}
    so = ctl.get("signout")
    check("the Leave page offers Sign out", so is not None, str(sorted(ctl)))
    if not so:
        return False
    dbg.click(so["x"] + so["w"] // 2, so["y"] + so["h"] // 2, settle=False)
    st = poll(lambda: (lambda s: s if s.get("open") and s.get("greeter") else None)(login_state(dbg)), 60, 0.5)
    check("Sign out ends the session: the login screen comes up, run by the greeter", bool(st), str(st)[:160])
    ps = dbg.send("sh ps --user") or ""
    shells = [ln for ln in ps.splitlines() if re.search(r"\btosh\b", ln) and re.search(r"\buser\b", ln)]
    check("...and no shell runs as user behind it (no Ctrl+Alt+F2 past the password)", not shells,
          " | ".join(shells)[:160])
    logins = [ln for ln in ps.splitlines() if re.search(r"\blogin\b", ln) and re.search(r"\broot\b", ln)]
    check("...the console asks instead: /bin/login runs, as root (users D2c)", bool(logins), ps[-200:])
    return bool(st)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "login_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    dbg.settle()
    layouts = (dbg.send("sh config get system.keyboard.layouts") or "").strip()
    active = (dbg.send("sh config get system.keyboard.layout") or "").strip()
    machine = kernel_values(dbg)
    try:
        want = person_settings(dbg, machine)
        if set_password(dbg, qmp, args.tmp) and sign_out(dbg):
            got = kernel_values(dbg)
            check("the login screen has the machine's font size and pointer speed (users D3c)",
                  got == machine, f"{got} vs the machine's {machine}")
            fu = poll(lambda: fontd_user(dbg) == "greeter" or None, 20, 0.5)
            check("...fontd runs as greeter for it", bool(fu), str(fontd_user(dbg)))
            check("...at the machine's scale", fontd_scale(dbg) == 100, str(fontd_scale(dbg)))
            person_scale(dbg)
            ho, cr = compositor_log(dbg)
            check("a sign-out hands the screen over: the frame held, no console between", ho >= 1 and cr == 0,
                  f"handed over {ho}, console restored {cr}")
            st = login_state(dbg)
            ctl = {c["name"]: c for c in st.get("controls", [])}
            scr = dbg.json("gui state --json")["screen"]
            dbg.warp_cursor(qmp, 5, scr["h"] // 2, settle=False)
            shot = os.path.join(args.tmp, "login-screen.png")
            qmp.screenshot(shot)
            img = Image.open(shot).convert("RGB")
            f, go = ctl.get("field"), ctl.get("go")
            if f and go:
                fp = img.getpixel((f["x"] + f["w"] - 6, f["cy"]))
                gp = img.getpixel((go["x"] + 3, go["y"] + 3))
                check("the login screen is drawn: the field white", min(fp) > 230, str(fp))
                check("...and its arrow button in the accent", all(abs(a - b) <= 24 for a, b in zip(gp, ACCENT)),
                      str(gp))
            check("it is for the account `user`", st.get("account") == "user", str(st)[:120])

            lf = {c["name"]: c for c in (st or {}).get("controls", [])}.get("field")
            if lf:
                # THE TEXT CURSOR over the field, the arrow beside it (the
                # Authentication Required dialog shares the overlay path).
                dbg.warp_cursor(qmp, lf["x"] + lf["w"] // 2, lf["y"] + lf["h"] // 2, settle=False)
                on = poll(lambda: dbg.cursor_shape() == WM_CURSOR_TEXT or None, 5, 0.2)
                check("the pointer is the text cursor over the password field", bool(on),
                      f"shape {dbg.cursor_shape()}")
                dbg.warp_cursor(qmp, 5, scr["h"] // 2, settle=False)
                off = poll(lambda: dbg.cursor_shape() == WM_CURSOR_NORMAL or None, 5, 0.2)
                check("...and the arrow off it", bool(off), f"shape {dbg.cursor_shape()}")
                # THE CARET BLINKS: the field differs between frames half a
                # blink apart. A caret drawn solid (nothing woke the WM)
                # gives identical crops in every pair.
                box = (lf["x"], lf["y"], lf["x"] + lf["w"], lf["y"] + lf["h"])
                crops = []
                for i in range(4):
                    pth = os.path.join(args.tmp, f"lock-caret-{i}.png")
                    qmp.screenshot(pth)
                    crops.append(Image.open(pth).convert("RGB").crop(box).tobytes())
                    time.sleep(0.3)  # sleep-ok: sampling a 500 ms blink, the thing asserted
                check("the caret blinks in the field", len(set(crops)) > 1, f"{len(set(crops))} distinct of 4")
            dbg.send("sh config --machine set system.keyboard.layouts fi,us")
            dbg.send("sh config --machine set system.keyboard.layout fi")
            keyboard_round(dbg, qmp, args.tmp)
            network_round(dbg, qmp, args.tmp)
            type_text(dbg, "not-it")
            reveal_round(dbg, qmp, args.tmp)
            caps_round(dbg, qmp, args.tmp, "login screen")
            dbg.key("0x0a")
            st = poll(lambda: (lambda s: s if "Wrong password" in s.get("message", "") and not s.get("busy")
                               else None)(login_state(dbg)), 20, 0.5)
            check("a wrong password is refused, and the login screen stays", bool(st) and st.get("greeter"),
                  str(login_state(dbg))[:160])
            check("...its field emptied", bool(st) and st.get("typed") == 0, str(st)[:160])
            caps_round(dbg, qmp, args.tmp, "beside Wrong password")

            type_text(dbg, PW)
            dbg.key("0x0a")
            back = poll(lambda: (lambda s: s if s and not s.get("open") and not s.get("greeter") else None)(
                login_state(dbg)), 60, 0.5)
            check("the right password starts the session: a desktop, not the greeter", bool(back),
                  str(login_state(dbg))[:160])
            ho, cr = compositor_log(dbg)
            check("...handed over too: the login screen held until the desktop drew", ho >= 2 and cr == 0,
                  f"handed over {ho}, console restored {cr}")
            gr = poll(lambda: (lambda t: t if " held " in t else None)(
                dbg.send("sh service status greeter") or ""), 10, 0.5)
            check("...and `service` has the login screen held until a sign-out",
                  bool(gr) and "starts when you sign out" in gr, str(gr)[:160])
            ps = dbg.send("sh ps --user") or ""
            row = [ln for ln in ps.splitlines() if re.search(r"\btoywm\b", ln)]
            check("...its compositor running as user", bool(row) and all(re.search(r"\buser\b", r) for r in row),
                  " | ".join(row)[:160])
            sh = poll(lambda: [ln for ln in (dbg.send("sh ps --user") or "").splitlines()
                               if re.search(r"\btosh\b", ln) and re.search(r"\buser\b", ln)], 20, 0.5)
            check("...and the console shell is back, as user", bool(sh), str(sh)[:120])
            got = poll(lambda: (lambda v: v if v == want else None)(kernel_values(dbg)), 20, 0.5)
            check("signing in applies the person's font size and pointer speed (users D3c)", bool(got),
                  f"{kernel_values(dbg)} vs theirs {want}")
            fu = poll(lambda: fontd_user(dbg) == "user" or None, 20, 0.5)
            check("...fontd restarted as user", bool(fu), str(fontd_user(dbg)))
            sc = poll(lambda: fontd_scale(dbg) == 125 or None, 20, 0.5)
            check("...at the person's own scale, 125%", bool(sc), str(fontd_scale(dbg)))

            # --- the lock screen (users D2c): Super+L, then the password ---
            dbg.key("0x6c", mods="super")
            st = poll(lambda: (lambda s: s if s.get("open") and s.get("mode") == "lock" else None)(
                login_state(dbg)), 10, 0.3)
            check("Super+L locks: the lock screen, in the session (not the greeter)",
                  bool(st) and not st.get("greeter"), str(login_state(dbg))[:160])
            # LOCKED, NO SHELL A VT SWITCH AWAY: the console's and the VTs'
            # shells take their login form while the lock screen is up.
            def locked_ps():
                p = dbg.send("sh ps --user") or ""
                sh = [ln for ln in p.splitlines() if re.search(r"\btosh\b", ln) and re.search(r"\buser\b", ln)]
                lg = [ln for ln in p.splitlines() if re.search(r"\blogin\b", ln) and re.search(r"\broot\b", ln)]
                return (sh, lg) if not sh and lg else None
            got = poll(locked_ps, 15, 0.5)
            check("...and while locked no shell runs as user: the console asks (/bin/login)", bool(got),
                  (dbg.send("sh ps --user") or "")[-240:])
            type_text(dbg, "not-it")
            dbg.key("0x0a")
            st = poll(lambda: (lambda s: s if "Wrong password" in s.get("message", "") and not s.get("busy")
                               else None)(login_state(dbg)), 20, 0.5)
            check("a wrong password keeps it locked", bool(st) and st.get("open"), str(login_state(dbg))[:160])
            type_text(dbg, PW)
            dbg.key("0x0a")
            st = poll(lambda: (lambda s: s if not s.get("open") else None)(login_state(dbg)), 20, 0.5)
            check("the right one unlocks", bool(st), str(login_state(dbg))[:160])
            sh = poll(lambda: [ln for ln in (dbg.send("sh ps --user") or "").splitlines()
                               if re.search(r"\btosh\b", ln) and re.search(r"\buser\b", ln)] or None, 20, 0.5)
            check("...and the console shell is user's again once unlocked", bool(sh), str(sh)[:120])
            # Start's Lock: the power row's button is the same lock screen.
            tb = dbg.taskbar()
            dbg.click(tb["start"]["cx"], tb["start"]["cy"])
            row = next((r for r in dbg.menu().get("rows", [])
                        if r["kind"] == "action" and r["label"] == "Lock"), None)
            if row:
                dbg.click(row["cx"], row["cy"])
            st = poll(lambda: (lambda s: s if s.get("open") and s.get("mode") == "lock" else None)(
                login_state(dbg)), 10, 0.3)
            check("Start's Lock locks: the same lock screen", bool(row) and bool(st),
                  f"row {row}, {str(login_state(dbg))[:160]}")
            if st:
                type_text(dbg, PW)
                dbg.key("0x0a")
                st = poll(lambda: (lambda s: s if not s.get("open") else None)(login_state(dbg)), 20, 0.5)
                check("...and the password unlocks it", bool(st), str(login_state(dbg))[:160])

            # --- users D3c: a sign-out with the person's values LIVE --------
            # The first sign-out above came before anything applied them, so
            # it showed the machine's whatever init did; this one needs REVERT.
            if got and sign_out(dbg):
                back = kernel_values(dbg)
                check("signing out puts the machine's back for the login screen", back == machine,
                      f"{back} vs the machine's {machine}")
                fu = poll(lambda: fontd_user(dbg) == "greeter" or None, 20, 0.5)
                sc = poll(lambda: fontd_scale(dbg) == 100 or None, 20, 0.5)
                check("...fontd as greeter again, at the machine's scale", bool(fu) and bool(sc),
                      f"{fontd_user(dbg)} at {fontd_scale(dbg)}")
                # Gone BEFORE the sign-in that ends the test, so its session
                # applies nothing of the person's and leaves the machine's live.
                person_cleanup(dbg)
                type_text(dbg, PW)
                dbg.key("0x0a")
                poll(lambda: (lambda s: s if s and not s.get("open") and not s.get("greeter") else None)(
                    login_state(dbg)), 60, 0.5)
                end = kernel_values(dbg)
                check("...and a sign-in with no values of the person's keeps the machine's", end == machine,
                      f"{end} vs the machine's {machine}")
    finally:
        person_cleanup(dbg)
        dbg.send("sh passwd -d user")
        dbg.send("sh config set --machine login.autologin user")
        if layouts:
            dbg.send(f"sh config --machine set system.keyboard.layouts {layouts}")
        if active:
            dbg.send(f"sh config --machine set system.keyboard.layout {active}")
    st = dbg.send("sh passwd -S user") or ""
    check("the machine is put back: no password", "user NP" in st, st.strip()[-60:])
    return _res.finish("login_test")


if __name__ == "__main__":
    sys.exit(main())
