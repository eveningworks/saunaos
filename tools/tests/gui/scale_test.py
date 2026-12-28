#!/usr/bin/env python3
"""tools/tests/gui/scale_test.py -- the display scale (`display.scale`, fontd's
beacon, ugfx_px()): at 150% the taskbar, the title bar and an open
window grow by half, the window stays above the taskbar, Settings'
sample draws at the step, and 100% puts every one of them back.

WHAT THIS ASSERTS THAT "THE TEXT GOT BIGGER" WOULD NOT
-----------------------------------------------------
* A FIXED PIXEL FOLLOWS: the taskbar is a px setting (48 at 100%), so
  72 at 150% is ugfx_px() working, not the font.
* IT IS DRAWN, not only reported: a pixel 60 rows up from the bottom,
  desktop at 100%, is the strip's colour at 150%.
* AN OPEN WINDOW GROWS BY THE RATIO (WM_DPICHANGED's rule), and is kept
  above the taskbar; back at 100% it is the size it was, within a pixel.
* THE SAMPLE IS AT THE STEP: its title bar is a text line and 14 px at the
  scale, rows of its colour counted in the screendump. Left open while the
  size goes back to `auto`, it follows the size in effect: Settings hears of
  the setting before fontd has changed the size.
* A RESTARTED fontd IS FOLLOWED by what was already running: the taskbar (the
  compositor's), and Notepad's own menu bar (a client's).
* THE MAXIMIZE SQUARE FITS ITS DISC at both sizes (the button grows with
  the scale, as with the font): the disc flood-filled from the button's
  hit area, the glyph -- the pixels far from the disc's own colour, light
  or dark -- centred on it exactly, and every one an eighth of the
  button's size inside its edge: a square's corners reach sqrt(2)
  further than the dash's or the X's ends (wm_render.c's square_h()).
  The minimize dash beside it, which that left alone, keeps the shared
  reach (glyph_h(): 2 x size/4 + 1 wide). desktop.titlebar=classic's discs
  (the other styles' glyphs: uitest/caption_uitest.c);
  the pointer parked off the title bar for each picture.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/scale_test.py
    echo $?

POSITIVE CONTROL, both at once: read_height() without its ugfx_px()
reddens the two 150% taskbar checks, and wm_scale_changed() doing
nothing reddens "the window grows by half" and the round trip after it
(the last title check too, since a taskbar that never moved ends the
100% wait at once). square_h() answering glyph_h() and square_outline()
straddling the edge line (the maximize glyph as 9d0c6d5f3 drew it)
reddens the 150% maximize check; at 100% the button is 18 px, where the
two draw the same pixels. slot_size_follow() (settings/set_page.c) doing
nothing reddens "the sample follows an automatic size", and
ugfx_font_relook() doing nothing the two after "a restarted font
service". Leaves
`display.scale` unset.
"""

RUNNER = {
    "covers": "display scale: taskbar, title bar and windows at 150%, the Settings sample, back to 100%",
}


import argparse
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402

TITLE = (47, 92, 160)   # uui_scalesample's title bar


def sample_title(pct):
    """The sample's title bar at a step: uui_scalesample.c's line + K(14), the text 14 px at 100 %."""
    return (14 * pct + 50) // 100 * 6 // 5 + (14 * pct + 50) // 100


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


def near(a, b, tol):
    return abs(a - b) <= tol


def button_glyph(dbg, im, w, region):
    """A caption button's disc and the glyph on it, from the window's title bar: the disc
    flood-filled from the middle of the button's hit area (its colour against the title bar's, read
    beside the disc on the middle row), the glyph the disc's pixels nearer the glyph's colour than the
    disc's face or the bar -- dark on a light disc, light on a dark one; the disc's anti-aliased rim is
    a blend of face and bar, so it is neither. None when the button is not found."""
    mid = w["y"] + (w["content"]["y"] - w["y"]) // 2
    right = next((x for x in range(w["x"] + w["w"] - 2, w["x"], -1)
                  if dbg.probe(x, mid).get("region") == region), None)
    if right is None:
        return None
    left = next(x for x in range(right, w["x"], -1) if dbg.probe(x, mid).get("region") != region) + 1
    bg = im.getpixel((left, mid))             # the disc is inset a pixel from its button
    seen, stack, disc = set(), [((left + right) // 2, mid)], []
    while stack:
        x, y = stack.pop()
        if (x, y) in seen or not (left <= x <= right and w["y"] <= y < w["content"]["y"]):
            continue
        seen.add((x, y))
        if sum(abs(a - b) for a, b in zip(im.getpixel((x, y)), bg)) <= 60:
            continue
        disc.append((x, y))
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    if not disc:
        return None
    colours = {}
    for p in disc:
        c = im.getpixel(p)
        colours[c] = colours.get(c, 0) + 1
    face = max(colours, key=colours.get)

    def dist(p, q):
        return sum(abs(a - b) for a, b in zip(p, q))
    glyph = max(colours, key=lambda c: min(dist(c, face), dist(c, bg)))
    ink = [p for p in disc
           if dist(im.getpixel(p), glyph) < min(dist(im.getpixel(p), face), dist(im.getpixel(p), bg))]
    if not ink:
        return None
    xs, ys = [p[0] for p in disc], [p[1] for p in disc]
    cx, cy, r = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, (max(xs) - min(xs) + 1) / 2
    gx, gy = [p[0] for p in ink], [p[1] for p in ink]
    off = ((min(gx) + max(gx)) / 2 - cx, (min(gy) + max(gy)) / 2 - cy)
    reach = max(((x - cx) ** 2 + (y - cy) ** 2) ** 0.5 + 0.5 for x, y in ink)
    return {"r": r, "w": max(gx) - min(gx) + 1, "glyph": f"{max(gx) - min(gx) + 1}x{max(gy) - min(gy) + 1}",
            "off": off, "clear": round(r - reach, 2)}


def check_max_glyph(res, dbg, qmp, shot, w, at, name):
    dbg.warp_cursor(qmp, w["x"] + w["w"] // 2, w["content"]["y"] + 40)   # no hover tint, no sprite
    dbg.settle()
    im = shot(name)
    g = button_glyph(dbg, im, w, "maximize-button")
    if not res.check(f"at {at} the maximize button is found and drawn", g is not None,
                     f"{w and w['title']} at {w and (w['x'], w['y'])}"):
        return
    size = int(2 * g["r"]) + 1           # the disc is the button less a pixel each side (draw_btn_disc())
    res.check(f"...its square centred on the disc and its corners an eighth of the button inside it",
              g["off"] == (0, 0) and g["clear"] >= size // 8, f"{g}, button {size}")
    m = button_glyph(dbg, im, w, "minimize-button")
    res.check(f"...and the minimize dash beside it keeps the shared reach, 2 x size/4 + 1 wide",
              m is not None and m["w"] == 2 * (size // 4) + 1, f"{m}, button {size}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "scale_test")

    from PIL import Image
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="scale_")
    res = Results()

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        for k in ("display.scale", "display.text_size", "desktop.taskbar.height", "desktop.taskbar.float"):
            dbg.send(f"sh config unset {k}")
        for _ in range(12):
            left = [w for w in dbg.windows() if not w.get("popup") and not w.get("dialog")]
            if not left:
                break
            dbg.send(f"gui close {left[-1]['z']}")
            if not poll(lambda: len(dbg.windows()) < len(left), 5):
                break
        poll(lambda: dbg.taskbar()["h"] == 48, 5)
        dbg.send("sh config set desktop.titlebar classic")   # the style whose glyph has a disc to fit

        def notepad():
            return next((w for w in dbg.windows() if w.get("app_id") == "notepad"), None)

        def shot(name):
            p = os.path.join(tmp, name)
            qmp.screenshot(p)
            return Image.open(p).convert("RGB")

        def set_scale(pct):
            if pct == 100:
                dbg.send("sh config unset display.scale")
            else:
                dbg.send(f"sh config set display.scale {pct}")
            want = 48 * pct // 100
            # Generous: a scale change re-renders every font (fontd), which the
            # parallel suite took past 10 s; the poll ends when it holds.
            return poll(lambda: dbg.taskbar()["h"] == want and dbg.taskbar(), 60) or dbg.taskbar()

        dbg.open_app("Notepad")
        w0 = poll(notepad, 15)
        if not w0:
            res.check("Notepad opens", False, str(dbg.windows()))
            return res.finish("scale_test")
        dbg.settle()
        w0 = notepad()
        # A NORMAL window: a snapped or maximized one takes its rect from
        # the work area by design. A machine that remembers Notepad so
        # (wm_geometry.c) forgets it, and the window is opened again.
        if w0.get("snap") not in (None, "", "none") or w0.get("state") != "normal":
            dbg.key("0x20", mods="alt")   # the window menu
            row = poll(lambda: dbg.ctxmenu_row("Forget Saved Position"), 3)
            if row:
                dbg.click(*row)
            dbg.send(f"gui close {notepad()['z']}")
            poll(lambda: notepad() is None, 5)
            dbg.open_app("Notepad")
            poll(notepad, 15)
            dbg.settle()
            w0 = notepad()
        title0 = w0["content"]["y"] - w0["y"]
        tb = dbg.taskbar()
        sw, sh = shot("s100.png").size
        probe = (tb["tray_x"] - 20, sh - 60)
        before = shot("s100.png").getpixel(probe)
        check_max_glyph(res, dbg, qmp, shot, w0, "100%", "g100.png")

        # --- 150% ---------------------------------------------------------
        t = set_scale(150)
        res.check("at 150% the taskbar is 72 px (48 at 100%)", t["h"] == 72, f"h {t['h']}")
        im = shot("s150.png")
        res.check("...and drawn: 60 rows up from the bottom is the strip, not the desktop",
                  im.getpixel(probe) == rgb(t["bar"]) and before != rgb(t["bar"]),
                  f"pixel {im.getpixel(probe)} (was {before}), bar {rgb(t['bar'])}")
        w1 = poll(lambda: (lambda w: w if w and near(w["w"], w0["w"] * 3 // 2, 3) else None)(notepad()), 5) \
            or notepad()
        res.check("an open window grows by half", near(w1["w"], w0["w"] * 3 // 2, 3),
                  f"width {w0['w']} -> {w1['w']}")
        res.check("...and is kept above the taskbar", w1["y"] + w1["h"] <= sh - t["h"],
                  f"bottom {w1['y'] + w1['h']}, taskbar top {sh - t['h']}")
        title1 = w1["content"]["y"] - w1["y"]
        res.check("the title bar grows by about half", near(title1, title0 * 3 // 2, 3),
                  f"title {title0} -> {title1}")
        check_max_glyph(res, dbg, qmp, shot, notepad(), "150%", "g150.png")

        # --- the sample in Settings, at the step ---------------------------
        dbg.send("gui spawn /bin/wm/system/settings display.scale")
        poll(lambda: any(w["title"] == "System Settings" for w in dbg.windows()), 15)
        dbg.settle()

        def sample():
            r = dbg.send("gui widgets System Settings") or ""
            for line in r.splitlines():
                f = line.split()
                if f and f[0] == "scale_sample":
                    w, h = (int(v) for v in f[3].split("x"))
                    return int(f[5]), int(f[6]), w, h
            return None

        page = None
        r = dbg.send("gui widgets System Settings") or ""
        for line in r.splitlines():
            f = line.split()
            if f and f[0] == "page":
                page = (int(f[5]), int(f[6]), *(int(v) for v in f[3].split("x")))
        s = sample()
        if page and s:
            dbg.warp_cursor(qmp, page[0] + page[2] // 2, page[1] + page[3] // 2)
            for _ in range(8):   # wheel until the sample's bottom is on screen
                s = sample()
                if s and s[1] + s[3] <= page[1] + page[3]:
                    break
                dbg.wheel(-3)
            dbg.settle()
            s = sample()
            im = shot("sample.png")
            def title_rows(im, s):   # mid-width: past the title, short of the X
                return sum(1 for y in range(s[1], s[1] + s[3]) if im.getpixel((s[0] + s[2] // 2, y)) == TITLE)
            rows, want = title_rows(im, s), sample_title(150)
            res.check(f"Settings' sample draws its window at the step: a title bar of {want} rows at 150%",
                      near(rows, want, 1), f"{rows} title rows in the sample at {s}")
            set_scale(100)   # `auto`, which is 100% on this screen
            want = sample_title(100)
            rows = 0

            def followed():
                nonlocal rows
                dbg.settle()
                rows = title_rows(shot("follow.png"), sample())
                return near(rows, want, 1)
            res.check(f"the sample follows an automatic size: {want} rows once the desktop is back at 100%",
                      poll(followed, 8), f"{rows} title rows")
            set_scale(150)
            w1 = poll(lambda: (lambda w: w if w and near(w["w"], w0["w"] * 3 // 2, 3) else None)(notepad()), 5) \
                or notepad()
        else:
            res.check("Settings shows the scale sample", False, r)
        w = next((w for w in dbg.windows() if w["title"] == "System Settings"), None)
        if w:
            dbg.send(f"gui close {w['z']}")

        # --- text alone -----------------------------------------------------
        # `display.text_size` on top of 100%: fontd draws the text larger, and
        # what is not text -- the taskbar's height -- stays.
        set_scale(100)

        def ui_line():
            m = re.search(r"ui:.*?regular\s+\d+x\d+ cell, line (\d+)", dbg.send("diag font") or "", re.S)
            return int(m.group(1)) if m else 0
        line0 = ui_line()
        dbg.send("sh config set display.text_size 150")
        line1 = poll(lambda: (lambda n: n if n > line0 else None)(ui_line()), 20) or ui_line()
        res.check("Text size 150% draws text half as large again", near(line1, line0 * 3 // 2, 2), f"line {line0} -> {line1}")
        res.check("...and leaves the taskbar its height", dbg.taskbar()["h"] == 48, f"h {dbg.taskbar()['h']}")
        dbg.send("sh config unset display.text_size")
        res.check("...and back", poll(lambda: ui_line() == line0, 20), f"line {ui_line()}")

        # --- a font service started again -----------------------------------
        def client_rows():
            """Notepad's widgets' heights, as Notepad laid them out."""
            np = notepad()
            return {n: v["h"] for n, v in dbg.widgets(np["title"]).items() if v["h"] > 0}
        dbg.settle()
        rows0 = client_rows()
        dbg.send("sh service stop fontd")
        poll(lambda: "fontd" not in (dbg.send("sh ps") or "fontd"), 10)
        dbg.send("sh service start fontd")
        poll(ui_line, 20)
        t = set_scale(150)
        res.check("a restarted font service: the taskbar still follows the size", t["h"] == 72, f"h {t['h']}")

        def grown():
            now = client_rows()
            return [n for n in rows0 if n in now and rows0[n] < 60 and near(now[n], rows0[n] * 3 // 2, 3)]
        res.check("...and so does an app that was open", bool(poll(grown, 10)), f"{rows0} -> {client_rows()}")

        # --- back to 100% ---------------------------------------------------
        t = set_scale(100)
        res.check("back at 100% the taskbar is 48 px", t["h"] == 48, f"h {t['h']}")
        w2 = poll(lambda: (lambda w: w if w and near(w["w"], w0["w"], 2) else None)(notepad()), 5) \
            or notepad()
        # A window the work area cut at 150% comes back two thirds of what
        # it had there, as Windows' would: the cut is not undone.
        want_h = w0["h"] if near(w1["h"], w0["h"] * 3 // 2, 3) else w1["h"] * 2 // 3
        res.check("...and the window is the size it was (or two thirds of its cut height)",
                  near(w2["w"], w0["w"], 2) and near(w2["h"], want_h, 2),
                  f"{w0['w']}x{w0['h']} -> {w1['w']}x{w1['h']} -> {w2['w']}x{w2['h']}")
        res.check("...and its title bar too", w2["content"]["y"] - w2["y"] == title0,
                  f"title {title0} -> {w2['content']['y'] - w2['y']}")
        dbg.send("sh config unset display.scale")
        dbg.send("sh config unset desktop.titlebar")

    return res.finish("scale_test")


if __name__ == "__main__":
    sys.exit(main())
