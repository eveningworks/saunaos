#!/usr/bin/env python3
"""tools/tests/gui/theme_test.py -- themes (userland/libs/ui/utheme_file.h), the
compositor's frame drawn from them, and the Theme Editor
(userland/apps/apps/themeedit/themeedit.c).

What this asks, against PIXELS where the claim is "it is drawn":

  1. A LIVE SWITCH reaches the frame: `config set desktop.theme dark`
     turns a focused title bar from Light's blue to Dark's, and High
     contrast's to yellow, with no restart -- while a desktop pixel far
     from any window stays what it was (the control: a whole-screen
     change would pass the first half too).
  2. ...and reaches an open app: the Calculator's page goes dark. Classic 95
     gives it a frame of its own four dots, drawn as the theme's [parts] say,
     and the desktop the theme's font; the page keeps its size, and Light
     takes both away again.
  3. The THEME EDITOR's preview is drawn in the theme being edited:
     a colour typed into the picker changes the preview's title text.
  4. Save as writes the person's ~/.local/share/themes/<stem>.theme
     (never root's /etc/themes, users D3b2a), and Apply makes it the
     desktop's: `desktop.theme` names it, the theme's bundled settings
     are written (Paper: round corners, the light taskbar), and the real
     title bars draw the new colour.
  5. The editor's PARTS page: a button the theme had left alone is given
     lines, saved, applied, and the editor's own buttons wear them.

Everything changed is put back: the theme, the bundle's settings, the
file in ~/.local/share/themes, the layout log.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/theme_test.py
"""

RUNNER = {
    "covers": "themes: a live switch reaches the frame and apps; the Theme Editor saves and applies",
}


import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS

from PIL import Image                                  # noqa: E402
from gui_debug import DebugConsole, enter_gui, DESKTOP_ACCOUNT   # noqa: E402
from harness import Results                            # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard                                      # noqa: E402

LIGHT_BAR = (50, 90, 160)
DARK_BAR = (31, 63, 112)
HC_BAR = (255, 212, 0)
STEM = "testred"
USER_THEMES = f"/home/{DESKTOP_ACCOUNT}/.local/share/themes"   # the person's (ui/utheme_file.h)


def sh(dbg, cmd):
    lines = (dbg.send(f"sh {cmd}") or "").strip().splitlines()
    return lines[-1].strip() if lines else ""


def value(dbg, name):
    """A setting's value: `config get`'s FIRST plain line. A name that is
    also a branch (desktop.corners) prints the names under it after it."""
    for ln in (dbg.send(f"sh config get {name}") or "").splitlines():
        ln = ln.strip()
        if ln and " " not in ln and "=" not in ln and not ln.startswith("("):
            return ln
    return ""


def shot(qmp, tmp, name):
    p = os.path.join(tmp, name)
    qmp.screenshot(p)
    return Image.open(p).convert("RGB")


def bar_pixel(dbg, qmp, tmp, title, name):
    """A pixel of `title`'s title bar, inside its top edge and clear of
    the text, the icon and the buttons."""
    w = dbg.window(title)
    if not w:
        return None, None
    x, y = w["x"] + w["w"] * 3 // 5, w["y"] + 3
    return shot(qmp, tmp, name).getpixel((x, y)), (x, y)


def wait_bar(dbg, qmp, tmp, title, want, name, timeout=8.0):
    got = None
    deadline = time.time() + timeout
    while time.time() < deadline:
        got, _ = bar_pixel(dbg, qmp, tmp, title, name)
        if got == want:
            return got
        time.sleep(0.4)
    return got


def layout(dbg, app):
    """`<app>: layout <name> x y w h` lines, newest last -> {name: rect}."""
    out = {}
    for ln in dbg.logs(app + ":", clear=True):
        m = re.search(app + r": layout (\S+) (-?\d+) (-?\d+) (\d+) (\d+)", ln)
        if m:
            out[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
    return out


def run(dbg, qmp, tmp, res):
    keep = {k: value(dbg, k) for k in
            ("desktop.theme", "desktop.corners", "desktop.taskbar.theme", "desktop.layout_log",
             "desktop.wallpaper", "desktop.wallpaper.type", "desktop.transparency")}
    try:
        phase_switch(dbg, qmp, tmp, res)
        phase_editor(dbg, qmp, tmp, res)
    finally:
        for k, v in keep.items():
            if v:
                sh(dbg, f"config set {k} {v}")
        sh(dbg, f"rm {USER_THEMES}/{STEM}.theme")
        for title in ("Calculator", "Theme Editor"):
            for w in reversed(dbg.windows() or []):
                if title in w.get("title", ""):
                    dbg.send(f"gui close {w['z']}")


def phase_switch(dbg, qmp, tmp, res):
    sh(dbg, "config set desktop.theme light")
    dbg.send("gui spawn /bin/wm/apps/calculator")
    w = None
    for _ in range(40):
        w = dbg.window("Calculator")
        if w:
            break
        time.sleep(0.3)
    if not res.check("the Calculator opens", w is not None):
        return
    dbg.warp_cursor(qmp, 1260, 20)
    got = wait_bar(dbg, qmp, tmp, "Calculator", LIGHT_BAR, "light.png")
    res.check("Light: the focused title bar is Light's blue", got == LIGHT_BAR, f"{got}")
    desk = (w["x"] + w["w"] + 40, w["y"] + w["h"] + 40)
    before = shot(qmp, tmp, "before.png").getpixel(desk)

    sh(dbg, "config set desktop.theme dark")
    got = wait_bar(dbg, qmp, tmp, "Calculator", DARK_BAR, "dark.png")
    res.check("Dark: the same title bar turns Dark's, live", got == DARK_BAR, f"{got}")
    img = shot(qmp, tmp, "dark2.png")
    res.check("control: the desktop beside it is unchanged", img.getpixel(desk) == before,
              f"{img.getpixel(desk)} vs {before}")
    c = dbg.window("Calculator")["content"]
    page = img.getpixel((c["x"] + 4, c["y"] + c["h"] - 4))
    res.check("Dark: the open app's page went dark", sum(page) < 3 * 90, f"{page}")

    sh(dbg, "config set desktop.theme high-contrast")
    got = wait_bar(dbg, qmp, tmp, "Calculator", HC_BAR, "hc.png")
    res.check("High contrast: the title bar is yellow", got == HC_BAR, f"{got}")
    phase_parts(dbg, qmp, tmp, res)
    dbg.close_window("Calculator")


def ui_face(dbg):
    """The interface's face, as the font service publishes it."""
    m = re.search(r"^ui: *(.+)$", dbg.send("diag font") or "", re.M)
    return m.group(1).strip() if m else ""


def wait_face(dbg, was, timeout=10):
    """The face once it is another than `was` AND the compositor drew with it."""
    deadline, face, heard = time.time() + timeout, was, False
    while time.time() < deadline and (face in ("", was) or not heard):
        face = ui_face(dbg)
        heard = heard or bool(dbg.logs("wm: font changed", clear=True))
    return face if heard else ""


def phase_parts(dbg, qmp, tmp, res):
    """The frame first, in the desktop's own font: a new font makes the
    Calculator ask for another size, and the page would not be comparable."""
    sh(dbg, "config set desktop.theme light")
    sh(dbg, "config set desktop.theme_font off")
    wait_bar(dbg, qmp, tmp, "Calculator", LIGHT_BAR, "light2.png")
    light = dbg.window("Calculator")

    sh(dbg, "config set desktop.theme classic-95")
    deadline, edge = time.time() + 8, []
    want = [(0xDF,) * 3, (0xFF,) * 3, (0,) * 3, (0x80,) * 3]
    while time.time() < deadline and edge != want:
        w = dbg.window("Calculator")
        img = shot(qmp, tmp, "w95.png")
        x0, y0, x1, y1 = w["x"], w["y"], w["x"] + w["w"] - 1, w["y"] + w["h"] - 1
        edge = [img.getpixel(p) for p in ((x0, y0), (x0 + 1, y0 + 1), (x1, y1), (x1 - 1, y1 - 1))]
    res.check("Classic 95: the frame is the theme's own two bevels", edge == want, f"{edge}")
    bar = img.getpixel((x0 + w["w"] * 3 // 5, y0 + 5))
    res.check("...round a navy title bar", bar == (0, 0, 0x80), f"{bar}")
    res.check("...and the page inside keeps its size",
              (w["content"]["w"], w["content"]["h"]) == (light["content"]["w"], light["content"]["h"]),
              f"{w['content']} from {light['content']}")

    # Over glass the bar is painted before the frame, which must leave it be.
    sh(dbg, "config set desktop.transparency on")
    deadline, glass = time.time() + 5, bar
    while time.time() < deadline and glass == bar:
        glass = shot(qmp, tmp, "w95glass.png").getpixel((x0 + w["w"] * 3 // 5, y0 + 5))
    res.check("...still blue once title bars are glass", glass != bar and glass[2] > glass[0] + 40, f"{glass}")
    sh(dbg, "config set desktop.transparency off")

    dbg.logs("wm: font changed", clear=True)
    before = ui_face(dbg)
    sh(dbg, "config set desktop.theme_font on")
    face = wait_face(dbg, before)
    res.check("...and the theme's font, when it is let", face not in ("", before), f"{before!r} -> {face!r}")

    sh(dbg, "config set desktop.theme light")
    got = wait_bar(dbg, qmp, tmp, "Calculator", LIGHT_BAR, "light3.png")
    back = wait_face(dbg, face)
    w = dbg.window("Calculator")
    res.check("Light again: its frame, and the font from before",
              got == LIGHT_BAR and w["content"]["x"] - w["x"] == light["content"]["x"] - light["x"] and
              back == before, f"bar {got}, frame {w['content']['x'] - w['x']}, font {face!r} -> {back!r}")


def phase_editor(dbg, qmp, tmp, res):
    sh(dbg, "config set desktop.layout_log on")
    dbg.logs("themeedit:", clear=True)
    dbg.send("gui spawn /bin/wm/apps/themeedit paper")
    w, lay = None, {}
    deadline = time.time() + 15
    while time.time() < deadline and not ("colour_hex" in lay and "roles" in lay and "toolbar.button 3" in lay):
        time.sleep(0.5)
        lay.update(layout(dbg, "themeedit"))
        w = dbg.window("Paper - Theme Editor")
    if not res.check("the Theme Editor opens on Paper, laid out", w is not None and "colour_hex" in lay,
                     f"window {bool(w)}, layout {sorted(lay)[:8]}"):
        return
    cx, cy = w["content"]["x"], w["content"]["y"]

    def green_buttons():
        """The toolbar's green (Create-coloured) icons, left to right:
        Save as, then Apply. Its buttons are not in the layout log."""
        x0, y0, tw, th = lay["toolbar"]
        img = shot(qmp, tmp, "toolbar.png")
        xs, run_start, prev = [], None, False
        for x in range(cx + x0, cx + x0 + tw):
            hit = any(abs(img.getpixel((x, y))[0] - 44) < 30 and abs(img.getpixel((x, y))[1] - 122) < 30
                      and abs(img.getpixel((x, y))[2] - 61) < 30 for y in range(cy + y0 + 4, cy + y0 + th - 4))
            if hit and not prev:
                run_start = x
            if prev and not hit:
                xs.append(((run_start + x) // 2, cy + y0 + th // 2))
            prev = hit
        return xs

    def click(name, dx=None, dy=None):
        x, y, ww, hh = lay[name]
        dbg.warp_cursor(qmp, cx + x + (ww // 2 if dx is None else dx), cy + y + (hh // 2 if dy is None else dy))
        qmp.click()
        time.sleep(0.5)

    # Row 2 of the role list is Title text (row 0 the group's heading).
    rx, ry, rw, rh = lay["roles"]
    row = (rh // max(1, rh // 22)) if rh else 22
    dbg.warp_cursor(qmp, cx + rx + rw // 2, cy + ry + row * 2 + row // 2)
    qmp.click()
    time.sleep(0.6)
    click("colour_hex")
    qmp.combo(["ctrl", "a"])
    for ch in "ff0000":          # lower case: the harness types no Shift
        qmp.send_key(ch)
        time.sleep(0.12)
    time.sleep(1.0)
    dbg.warp_cursor(qmp, 1260, 700)
    px, py, pw, ph = lay["preview"]
    img = shot(qmp, tmp, "editor.png").crop((cx + px, cy + py, cx + px + pw, cy + py + ph // 3))
    reds = sum(1 for p in img.getdata() if p[0] > 200 and p[1] < 60 and p[2] < 60)
    res.check("the preview draws the edited title text", reds > 30, f"{reds} red pixels")

    # Save as (toolbar button 1), a name, Enter; then Apply (button 3).
    greens = green_buttons()
    if not res.check("the toolbar shows Save as and Apply", len(greens) >= 2, f"{greens}"):
        return
    dbg.warp_cursor(qmp, *greens[0])
    qmp.click()
    time.sleep(0.8)
    qmp.combo(["ctrl", "a"])
    for ch in STEM:
        qmp.send_key(ch)
        time.sleep(0.12)
    qmp.send_key("ret")
    time.sleep(1.5)
    listing = dbg.send(f"sh ls {USER_THEMES}") or ""
    res.check(f"Save as wrote {USER_THEMES}/{STEM}.theme", f"{STEM}.theme" in listing, listing.strip()[-120:])
    dbg.warp_cursor(qmp, *greens[1])
    qmp.click()
    time.sleep(2.5)
    res.check("Apply made it the desktop's theme", sh(dbg, "config get desktop.theme") == STEM)
    res.check("...with Paper's bundled settings", value(dbg, "desktop.corners") == "round" and
              value(dbg, "desktop.taskbar.theme") == "light")
    title = next((x["title"] for x in dbg.windows() or [] if "Theme Editor" in x.get("title", "")), None)
    ww = dbg.window(title) if title else None
    if res.check("the editor is still up", ww is not None):
        img = shot(qmp, tmp, "applied.png").crop((ww["x"], ww["y"], ww["x"] + ww["w"], ww["y"] + 34))
        reds = sum(1 for p in img.getdata() if p[0] > 200 and p[1] < 60 and p[2] < 60)
        res.check("the REAL title bar draws the new title colour", reds > 20, f"{reds} red pixels")
    if ww:
        frame_page(dbg, qmp, ww, lay, res)
        parts_page(dbg, qmp, tmp, ww, lay, greens[1], res)


def open_page(dbg, qmp, w, lay, index, text):
    """Page `index` of the list, and its first row, called `text`: the layout then."""
    cx, cy = w["content"]["x"], w["content"]["y"]
    x, y, ww, hh = lay["page"]
    dbg.warp_cursor(qmp, cx + x + ww * (2 * index + 1) // 6, cy + y + hh // 2)
    qmp.click()
    dbg.settle()
    now = {}
    rx, ry, rw, _ = lay["roles"]
    for dy in range(20, 80, 8):          # down past the group's heading
        now.update(layout(dbg, "themeedit"))     # said once, when it changes
        dbg.warp_cursor(qmp, cx + rx + rw // 3, cy + ry + dy)
        qmp.click()
        dbg.settle()
        if any(f"selected {text}" in ln for ln in dbg.logs("themeedit: selected", clear=False)):
            dbg.warp_cursor(qmp, 1260, 700)
            dbg.settle()
            now.update(layout(dbg, "themeedit"))
            return now
    return None


def parts_page(dbg, qmp, tmp, w, lay, apply_at, res):
    cx, cy = w["content"]["x"], w["content"]["y"]
    now = open_page(dbg, qmp, w, lay, 2, "Button")
    if not res.check("the Parts page lists the button", now is not None and "given" in now, f"{sorted(now or {})[:12]}"):
        return
    bottom = max(now[n][1] + now[n][3] for n in ("enlarged", "line", "layers", "states"))
    res.check("...and everything on it is inside the window", bottom <= w["content"]["h"],
              f"ends at {bottom} of {w['content']['h']}")
    ax, ay, aw, ah = now["removelayer"]

    def edge(name):
        """The Remove layer button's edge, half way along its top."""
        dbg.warp_cursor(qmp, 1260, 700)
        dbg.settle()
        return shot(qmp, tmp, name).getpixel((cx + ax + aw // 2, cy + ay))

    x, y, ww, hh = now["given"]
    dbg.warp_cursor(qmp, cx + x + hh // 2, cy + y + hh // 2)
    qmp.click()
    dbg.settle()
    before = edge("parts-given.png")
    qmp.combo(["ctrl", "s"])
    dbg.settle()
    text = dbg.send(f"sh cat {USER_THEMES}/{STEM}.theme") or ""
    res.check("a part given is a line in the theme's file", "button=fill face + line outline" in text, text.strip()[-160:])
    dbg.warp_cursor(qmp, *apply_at)
    qmp.click()
    dbg.settle()
    deadline = time.time() + 8
    after = edge("parts-applied.png")
    while after == before and time.time() < deadline:
        after = edge("parts-applied.png")
    res.check("...and applied, the desktop's buttons have its outline", after != before, f"{before} -> {after}")


def frame_page(dbg, qmp, w, lay, res):
    """The inspector's Window frame style page: its three rows stacked under
    the description, the inspector no narrower than on a colour. The page
    switch used to lay nothing out, and drew all three rows on one line."""
    now = open_page(dbg, qmp, w, lay, 1, "Window frame style")
    if not res.check("the Window frame style row can be selected", now is not None):
        return
    rows = [now.get(n) for n in ("caption_buttons", "title_align", "titlebar_pad")]
    if not res.check("the frame page reports its three dropdowns", all(rows), f"{sorted(now)[:12]}"):
        return
    ys = [r[1] for r in rows]
    desc = now.get("inspector_desc") or lay.get("inspector_desc") or (0, 0, 0, 0)
    res.check("...one under another, below the description, inside the window",
              all(r[3] > 0 and r[2] > 0 for r in rows) and ys[0] >= desc[1] + desc[3] and
              ys[0] + rows[0][3] <= ys[1] and ys[1] + rows[1][3] <= ys[2] and ys[2] + rows[2][3] <= w["content"]["h"],
              f"rows {rows}, description ends {desc[1] + desc[3]}, window {w['content']['h']} tall")
    res.check("...and the inspector keeps its width", now.get("pages", (0, 0, 0))[2] == lay.get("pages", (0, 0, -1))[2],
              f"pages {now.get('pages')} vs {lay.get('pages')} on a colour")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    ap.add_argument("--shot", metavar="DIR", help="keep the screenshots here")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "theme_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    tmp = args.shot or tempfile.mkdtemp(prefix="theme-")
    os.makedirs(tmp, exist_ok=True)
    print("theme_test: checks")
    try:
        run(dbg, qmp, tmp, res)
    finally:
        dbg.close()
    print(f"\ntheme_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
