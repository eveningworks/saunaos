#!/usr/bin/env python3
"""tools/tests/gui/settings_gallery_test.py -- System Settings' galleries and previews.

WHAT THIS IS
------------
`system.cursor.theme` is a `Widget=gallery` setting with `Preview=cursor`
(data/usr/share/settings/system.conf's [cursor.theme]): a uui_gallery of cards, one
per theme directory, each tile painted by set_preview.c from the
theme's own shape files through lib/ucursor. This drives it from the
app's own report (`settings: gallery ... card i x y w h tile 1 shown
<label>`), never derived pixels:

  1. the Mouse page shows the setting as a gallery with a card per
     theme, every one with a painter and the theme's Choice. label;
  2. the PICTURE is the theme's: the Amber card's tile carries amber
     ink and the Classic card's carries none -- the control, so a tile
     painted the wrong theme (or the same one everywhere) is red;
  3. a click on a card STAGES it (the page's rule -- nothing is written
     yet, /etc unchanged), and the arrow keys move it like a radio group;
  4. Apply writes it, read back off the disk with `cat`, and the
     compositor loads the theme (its own `cursor: theme "amber"` line).

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/settings_gallery_test.py --instance 0

THE FONT GALLERIES (Appearance > Fonts, `Preview=font` / `fontmono`,
drawn by ui/uui_fontsample in each face from its own .ttf):
  5. both settings are galleries, a card per face, named by the FAMILY
     the file gives ("DejaVu Sans Mono"), never the stem;
  6. the pictures are the faces: Liberation Sans's and DejaVu Sans
     Mono's Interface tiles both carry ink and differ -- one painter
     drawing the same face everywhere is red;
  7. the proportional face's Monospace card says "Not fixed-width" in
     the warning colour, and DejaVu's (the control) does not.

THE WINDOW GALLERIES (`Preview=winmove`, `winresize`, `minimize`,
`seethrough`: the desktop in miniature, set_preview.c) and the SCREEN
MONITOR (Display > Screen):
  8. move_mode and resize_mode are galleries; each Outline card carries
     the dashed white outline and each Window card does not (the
     control); a click on Outline stages `outline`;
  9. the minimize effect is five picture cards, and no two of the four
     not selected draw the same picture -- one painter drawing every
     effect alike is red (Window shadows was this gallery until it
     became a switch, 2026-12-15);
 10. See-through windows: None's bodies are solid, All's are not, and
     Inactive is between (transparency is turned on for it, then off);
 11. the Screen page shows its monitor, captioned with the mode on
     screen, with the desktop in miniature inside it.

ROUND 3 (`placement`, `iconsize`, `menuspacing`, `corners`, Transparency's
sample, the format labels):
 12. Placement draws the wallpaper in both cards -- not the desktop's
     plain colour -- and, the built-in pictures being the screen's shape,
     the same in both, with the line under them saying so;
 13. Icon size's folder grows Small < Medium < Large; Menu spacing shows
     more rows of text the denser it is; Corners' title colour fills a
     Square card's corners and fewer of Small's and Round's;
 14. Transparency's sample taskbar is the solid taskbar colour with
     effects off (the control) and the wallpaper through it with them on;
 15. the Date dropdown's "Region default" names today's date as the
     region writes it, matching the preview line.

THE PANEL (Desktop > Taskbar and Start, `Preview=tbbuttons`, `tbalign`,
`tbcombine`, `startbutton`, `startpos`, `startlist`, `startlayout`):
 16. all six are galleries, every card with a taskbar strip; Labelled's
     strip carries the names and Icons' does not; Centre's buttons sit
     right of Left's; a centred Start is centred; Start's Both draws more
     than Text or Icon; no two Combine or App list cards draw alike.

POSITIVE CONTROL, run when this was written: the cursor painter drawing
the backdrop and no shapes (`if (!c->loaded) continue;` made
unconditional) -> check 2's "amber ink" goes red and nothing else does.
"""

RUNNER = {
    "name": "galleryset",
    "covers": "System Settings' galleries: cursor themes (stage, apply), the font faces, the window miniatures, the Screen monitor, the taskbar and Start miniatures",
}


import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui, USER_CONFIG  # noqa: E402
from qmp_test import QMPSession                      # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

KEY = "system.cursor.theme"
CONF = f"{USER_CONFIG}/saunaos.conf"   # system.cursor.theme is Scope=user
WANT = {"Classic", "Classic bold", "Graphite", "Accent", "Amber", "Aurora"}
CARD_RE = re.compile(r"settings: gallery \d+ " + re.escape(KEY) +
                     r" card (\d+) (-?\d+) (-?\d+) (\d+) (\d+) tile (\d) shown (.+)")


def cards(dbg, logs):
    out = {}
    for line in logs:
        m = CARD_RE.search(line)
        if m:
            out[m.group(7).strip()] = {"i": int(m.group(1)), "x": int(m.group(2)),
                                       "y": int(m.group(3)), "w": int(m.group(4)),
                                       "h": int(m.group(5)), "tile": m.group(6) == "1"}
    return out


def stored(dbg):
    for line in (dbg.send(f"sh cat {CONF}") or "").splitlines():
        if line.strip().startswith("cursor.theme="):
            return line.split("=", 1)[1].strip()
    return None


def staged(logs):
    hits = [l for l in logs if f"settings: staged {KEY} " in l]
    return hits[-1].split()[-1] if hits else None


def amber_ink(img, c):
    """Pixels in the card's TILE (its upper part) that read as amber."""
    n = 0
    for y in range(c["y"] + 4, c["y"] + c["h"] * 2 // 3):
        for x in range(c["x"] + 4, c["x"] + c["w"] - 4):
            r, g, b = img.getpixel((x, y))
            if r > 200 and 110 < g < 215 and b < 90:
                n += 1
    return n


def run(dbg, qmp, tmp, res):
    from PIL import Image
    dbg.logs()   # sweep: what came before is not this run's
    # OPENED ON THE MOUSE PAGE BY ITS SETTING: a search for "mouse" opens
    # its first match, which the category order decides -- Fonts since the
    # 2026-12-15 order put Appearance first.
    dbg.send("gui spawn /bin/wm/system/settings system.cursor.theme")
    win = None
    for _ in range(30):
        win = dbg.window("System Settings")
        if win:
            break
        time.sleep(0.3)
    if not win:
        res.check("System Settings opened", False)
        return
    got = {}
    logs = []
    for _ in range(30):
        logs = dbg.logs(clear=False)
        got = cards(dbg, logs)
        if WANT <= set(got):
            break
        time.sleep(0.3)
    res.check("the Mouse page shows the theme as a gallery, a card per theme",
              WANT <= set(got) and all(c["tile"] for c in got.values()),
              f"cards={sorted(got)}")
    if "Amber" not in got or "Classic" not in got:
        return
    # THE GALLERY IS THE PAGE'S LAST CARD (pointer first, its look last),
    # so it may open below the window's foot: wheel it in before reading
    # its pixels or clicking it.
    ch = win["content"]["h"]
    if any(got[k]["y"] < 0 or got[k]["y"] + got[k]["h"] > ch for k in ("Amber", "Classic")):
        scroll_to(dbg, qmp, win, KEY, "Classic")
        got = cards(dbg, dbg.logs(clear=False))
    # The app reports CONTENT-relative rects; the screen is offset by the
    # window's content origin.
    ox, oy = win["content"]["x"], win["content"]["y"]
    for c in got.values():
        c["x"] += ox
        c["y"] += oy

    dbg.warp_cursor(qmp, win["x"] + 20, win["y"] + win["h"] - 20)
    dbg.settle()
    path = os.path.join(tmp, "gallery.png")
    qmp.stable_pixels(path)
    img = Image.open(path).convert("RGB")
    a, c = amber_ink(img, got["Amber"]), amber_ink(img, got["Classic"])
    res.check("the Amber card's tile carries amber ink, Classic's none (the control)",
              a > 40 and c == 0, f"amber={a} classic={c}")

    before = stored(dbg)
    am = got["Amber"]
    dbg.click(am["x"] + am["w"] // 2, am["y"] + am["h"] // 2)
    time.sleep(0.8)
    res.check("a click on a card STAGES it, and nothing is written yet",
              staged(dbg.logs(clear=False)) == "amber" and stored(dbg) == before,
              f"staged={staged(dbg.logs(clear=False))} stored={stored(dbg)} before={before}")
    dbg.key("0xf785")                       # Right: the next card
    time.sleep(0.5)
    right = staged(dbg.logs(clear=False))
    dbg.key("0xf784")                       # Left: back
    time.sleep(0.5)
    res.check("the arrow keys move it like a radio group",
              right == "aurora" and staged(dbg.logs(clear=False)) == "amber", f"right={right}")

    apply = (dbg.widgets("System Settings").get("apply") or {}).get("screen")
    if apply:
        dbg.click(apply["x"] + 10, apply["y"] + 8)
    loaded = False
    for _ in range(20):
        time.sleep(0.4)
        if any('cursor: theme "amber"' in l for l in dbg.logs(clear=False)):
            loaded = True
            break
    res.check("Apply writes it, and the compositor loads the theme",
              stored(dbg) == "amber" and loaded, f"stored={stored(dbg)} loaded={loaded}")


FONT_WANT = {"Built-in", "Liberation Sans", "DejaVu Sans Mono"}


def font_cards(logs, key):
    rx = re.compile(r"settings: gallery \d+ " + re.escape(key) +
                    r" card (\d+) (-?\d+) (-?\d+) (\d+) (\d+) tile (\d) shown (.+)")
    out = {}
    for line in logs:
        m = rx.search(line)
        if m:
            out[m.group(7).strip()] = {"x": int(m.group(2)), "y": int(m.group(3)),
                                       "w": int(m.group(4)), "h": int(m.group(5)),
                                       "tile": m.group(6) == "1"}
    return out


def on_image(img, c):
    """Is the whole card inside the screenshot? A card below the fold is
    reported with coordinates past the screen's edge."""
    return c["x"] >= 0 and c["y"] >= 0 and c["x"] + c["w"] <= img.width and c["y"] + c["h"] <= img.height


def ink_map(img, c):
    """The dark pixels of a card's TILE (above its label), as a set."""
    ink = set()
    for y in range(c["y"] + 4, c["y"] + c["h"] * 2 // 3):
        for x in range(c["x"] + 4, c["x"] + c["w"] - 4):
            r, g, b = img.getpixel((x, y))
            if r + g + b < 300:
                ink.add((x - c["x"], y - c["y"]))
    return ink


def warning_ink(img, c):
    n = 0
    for y in range(c["y"] + 4, c["y"] + c["h"] - 4):
        for x in range(c["x"] + 4, c["x"] + c["w"] - 4):
            r, g, b = img.getpixel((x, y))
            if r > 130 and 60 < g < 130 and b < 40:   # the theme's warning, (160, 92, 0)
                n += 1
    return n


def run_fonts(dbg, qmp, tmp, res):
    from PIL import Image
    dbg.logs()
    dbg.send("gui spawn /bin/wm/system/settings system.font.face")
    win = None
    for _ in range(30):
        win = dbg.window("System Settings")
        if win:
            break
        time.sleep(0.3)
    if not win:
        res.check("System Settings opened on the Fonts page", False)
        return
    ui, mono, logs = {}, {}, []
    for _ in range(30):
        logs = dbg.logs(clear=False)
        ui, mono = font_cards(logs, "system.font.face"), font_cards(logs, "system.font.mono")
        if FONT_WANT <= set(ui) and FONT_WANT <= set(mono):
            break
        time.sleep(0.3)
    stems = [n for n in list(ui) + list(mono) if "-" in n and n == n.lower()]
    res.check("both font settings are galleries, a card per face, named by family",
              FONT_WANT <= set(ui) and FONT_WANT <= set(mono) and not stems and
              all(c["tile"] for c in list(ui.values()) + list(mono.values())),
              f"interface={sorted(ui)} monospace={sorted(mono)}")
    if not (FONT_WANT <= set(ui)):
        return
    ox, oy = win["content"]["x"], win["content"]["y"]
    dbg.warp_cursor(qmp, win["x"] + 20, win["y"] + win["h"] - 20)
    dbg.settle()
    path = os.path.join(tmp, "fonts.png")
    qmp.stable_pixels(path)
    img = Image.open(path).convert("RGB")
    def on_screen(c):
        return dict(c, x=c["x"] + ox, y=c["y"] + oy)
    lib, dvu = ink_map(img, on_screen(ui["Liberation Sans"])), ink_map(img, on_screen(ui["DejaVu Sans Mono"]))
    differ = len(lib ^ dvu)
    res.check("each Interface card is drawn in its own face: both inked, and different",
              len(lib) > 60 and len(dvu) > 60 and differ > 60,
              f"liberation={len(lib)} dejavu={len(dvu)} differing={differ}")

    # The Monospace row with the proportional face sits below the fold:
    # scroll, then read the cards from the lines the page logs AFTER it --
    # the earlier ones still carry the old positions.
    # The REAL pointer, over the page: an injected `gui move` lasts one
    # compositor iteration, and the wheel goes where the pointer is.
    dbg.warp_cursor(qmp, win["x"] + win["w"] * 2 // 3, win["y"] + win["h"] // 2)
    dbg.settle()
    dbg.logs()
    dbg.wheel(-6)
    mono = {}
    for _ in range(20):
        time.sleep(0.3)
        mono = font_cards(dbg.logs(clear=False), "system.font.mono")
        if "Liberation Sans" in mono and "DejaVu Sans Mono" in mono:
            break
    dbg.warp_cursor(qmp, win["x"] + 20, win["y"] + win["h"] - 20)
    dbg.settle()
    qmp.stable_pixels(path)
    img = Image.open(path).convert("RGB")
    if ("Liberation Sans" not in mono or "DejaVu Sans Mono" not in mono or
            not on_image(img, on_screen(mono["Liberation Sans"])) or
            not on_image(img, on_screen(mono["DejaVu Sans Mono"]))):
        res.check("the proportional face's Monospace card says it is not fixed-width", False,
                  f"cards={sorted(mono)}")
        return
    w_lib = warning_ink(img, on_screen(mono["Liberation Sans"]))
    w_dvu = warning_ink(img, on_screen(mono["DejaVu Sans Mono"]))
    res.check("the proportional face's Monospace card says it is not fixed-width; DejaVu's does not",
              w_lib > 20 and w_dvu == 0, f"liberation={w_lib} dejavu={w_dvu}")


# --- the window galleries (Appearance > Windows, Effects, Transparency) ---

def gallery_cards(logs, key):
    """A gallery's cards by label, from the LAST report of each."""
    return font_cards(logs, key)


DESKTOP = (24, 60, 90)   # the miniature's desktop: set_preview.c's PREVIEW_DARK


def tile_box(img, c):
    """The miniature inside a card: the bounding box of its desktop
    colour, so the card's own white margin is never counted."""
    xs, ys = [], []
    for y in range(c["y"], c["y"] + c["h"]):
        for x in range(c["x"], c["x"] + c["w"]):
            if img.getpixel((x, y)) == DESKTOP:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return {"x": min(xs) + 1, "y": min(ys) + 1, "w": max(xs) - min(xs) - 1, "h": max(ys) - min(ys) - 1}


def tile_count(img, c, pred, box=True):
    """Pixels of a card's miniature (or of the rect `c` itself) that `pred` accepts."""
    b = tile_box(img, c) if box else c
    if not b:
        return -1
    n = 0
    for y in range(b["y"], b["y"] + b["h"]):
        for x in range(b["x"], b["x"] + b["w"]):
            if pred(img.getpixel((x, y))):
                n += 1
    return n


def open_page(dbg, key, want, keys):
    """Settings opened on `key`'s page; the cards of each of `keys` once
    every label in `want` has been reported."""
    for w in dbg.windows():
        if w["title"] == "System Settings":
            dbg.send(f"gui close {w['z']}")
            dbg.wait_gone("System Settings")
            dbg.settle()
    dbg.logs()
    win = dbg.spawn(f"/bin/wm/system/settings {key}", "System Settings")
    got = {}
    for _ in range(30):
        logs = dbg.logs(clear=False)
        got = {k: gallery_cards(logs, k) for k in keys}
        if all(want[k] <= set(got[k]) for k in keys):
            break
        time.sleep(0.3)
    return win, got


def scroll_to(dbg, qmp, win, key, label):
    """Wheels the page until `key`'s `label` card is on screen; its rect.

    ONCE THE REPORT STOPS MOVING, not when the card first appears: the
    page GLIDES (smooth scrolling), and rects read mid-glide sample cards
    where they no longer are in the settled frame shot() takes."""
    dbg.warp_cursor(qmp, win["x"] + win["w"] * 2 // 3, win["y"] + win["h"] // 2)
    dbg.settle()
    dbg.logs()
    dbg.wheel(-12)
    cards, prev, more = {}, None, 8
    for _ in range(30):
        # A glide is an animation, which keeps the app from answering a
        # sync idle (uui_anim_pending()), so settle() waits it out; the
        # report is logged before the sync is answered.
        dbg.settle()
        cards = gallery_cards(dbg.logs(clear=False), key)
        if label in cards and cards == prev:
            # Still past the page's foot: a card reported is not one on screen.
            if cards[label]["y"] + cards[label]["h"] <= win["content"]["h"] or more == 0:
                break
            more -= 1
            dbg.wheel(-4)
        prev = cards
    return cards


def settled_shot(dbg, qmp, win, tmp, name, key, cards):
    """shot(), and `key`'s cards as reported AFTER it: retaken while the
    report still moves, so every rect sampled is where the frame drew it."""
    for _ in range(4):
        img = shot(dbg, qmp, win, tmp, name)
        # Nothing reported since: a page that never moved re-reports nothing.
        after = gallery_cards(dbg.logs(clear=False), key) or cards
        if after == cards:
            break
        cards = after
    return img, cards


def shot(dbg, qmp, win, tmp, name):
    from PIL import Image
    # The pointer parked on the window's own footer: off every card, and
    # off the taskbar, whose hover opens a preview over the page.
    dbg.warp_cursor(qmp, win["x"] + 20, win["y"] + win["h"] - 12)
    dbg.settle()
    path = os.path.join(tmp, name)
    qmp.stable_pixels(path)
    return Image.open(path).convert("RGB")


def is_white(p):
    return p == (255, 255, 255)


def is_solid_body(p):
    # An opaque window body; a see-through one is blended toward the desktop.
    return min(p) > 200 and max(p) - min(p) < 12


def run_windows(dbg, qmp, tmp, res):
    """move_mode and resize_mode are galleries of the desktop in miniature:
    an Outline card carries the dashed white rubber band, a Window card
    does not (the control)."""
    want = {"desktop.move_mode": {"Window", "Outline"},
            "desktop.resize_mode": {"Automatic", "Window", "Outline"}}
    win, got = open_page(dbg, "desktop.move_mode", want, list(want))
    ok = win is not None and all(want[k] <= set(got[k]) for k in want) and \
        all(c["tile"] for k in want for c in got[k].values())
    res.check("Windows: both drag settings are galleries with a painted card per choice", ok,
              f"{ {k: sorted(v) for k, v in got.items()} }")
    if not ok:
        return
    # Both are below the title bars' gallery: on screen, then the rects again.
    scroll_to(dbg, qmp, win, "desktop.move_mode", "Outline")
    logs = dbg.logs(clear=False)
    got = {k: gallery_cards(logs, k) or got[k] for k in want}
    ox, oy = win["content"]["x"], win["content"]["y"]
    img = shot(dbg, qmp, win, tmp, "windows.png")
    for key in want:
        cs = {n: dict(c, x=c["x"] + ox, y=c["y"] + oy) for n, c in got[key].items()}
        band, live = tile_count(img, cs["Outline"], is_white), tile_count(img, cs["Window"], is_white)
        res.check(f"{key}: the Outline card draws the dashed outline, the Window card none",
                  band > 150 and live < 60, f"outline={band} window={live}")
    mv = dict(got["desktop.move_mode"]["Outline"])
    dbg.click(ox + mv["x"] + mv["w"] // 2, oy + mv["y"] + mv["h"] // 2)
    time.sleep(0.8)
    st = [l for l in dbg.logs(clear=False) if "settings: staged desktop.move_mode " in l]
    res.check("a click on the Outline card stages `outline`",
              bool(st) and st[-1].split()[-1] == "outline", st[-1] if st else "nothing staged")
    # Reset, or closing the window asks whether to discard it.
    reset = (dbg.widgets("System Settings").get("reset") or {}).get("screen")
    if reset:
        dbg.click(reset["x"] + 10, reset["y"] + 8)
        dbg.settle(0.6)


def card_pixels(img, c):
    """A card's picture as a list of pixels, inset from its edge."""
    m = 6
    return list(img.crop((c["x"] + m, c["y"] + m, c["x"] + c["w"] - m,
                          c["y"] + c["h"] * 2 // 3)).getdata())


def run_effects(dbg, qmp, tmp, res):
    """desktop.minimize_effect: a card per effect, each a different still
    of it -- compared among the cards NOT selected, since the selected one's
    fill would make it differ from any other. See-through windows: None
    keeps both window bodies opaque, All lets the desktop through."""
    key = "desktop.minimize_effect"
    names = {"Scale", "Genie", "Squash", "Glide", "Shatter"}
    win, got = open_page(dbg, key, {key: names}, [key])
    # A page that fits does not scroll and re-reports nothing: the opening
    # report then stands.
    cards = (scroll_to(dbg, qmp, win, key, "Shatter") or got.get(key, {})) if win else {}
    if not res.check("Effects: Minimize effect is a gallery of its five effects",
                     names <= set(cards), f"{sorted(cards)}"):
        return
    ox, oy = win["content"]["x"], win["content"]["y"]
    img, cards = settled_shot(dbg, qmp, win, tmp, "effects.png", key, cards)
    chosen = [l for l in dbg.logs(clear=False) if "settings: choice " in l and f" {key} " in l]
    picked = chosen[-1].split(" shown ")[-1].strip() if chosen else "Scale"
    pics = {n: card_pixels(img, dict(c, x=c["x"] + ox, y=c["y"] + oy))
            for n, c in cards.items() if n in names and n != picked}
    same = [(a, b) for a in pics for b in pics if a < b and
            sum(1 for p, q in zip(pics[a], pics[b]) if p != q) < 40]
    res.check("...and each draws its own picture", len(pics) == 4 and not same,
              f"alike: {same}, compared {sorted(pics)} (selected {picked})")

    dbg.send("sh config set desktop.transparency on")   # the gallery Requires= it
    try:
        key = "desktop.transparency.windows"
        names = {"None", "Title bars", "Inactive", "All"}
        win, got = open_page(dbg, key, {key: names}, [key])
        cards = scroll_to(dbg, qmp, win, key, "All") if win else {}
        if not res.check("Transparency: See-through windows is a gallery of four",
                         names <= set(cards), f"{sorted(cards)}"):
            return
        ox, oy = win["content"]["x"], win["content"]["y"]
        img, cards = settled_shot(dbg, qmp, win, tmp, "seethrough.png", key, cards)
        n = {k: tile_count(img, dict(c, x=c["x"] + ox, y=c["y"] + oy), is_solid_body)
             for k, c in cards.items() if k in names}
        res.check("None keeps both window bodies solid, Inactive one, All neither",
                  n["None"] > 400 and n["All"] < n["None"] // 10 and
                  n["All"] < n["Inactive"] < n["None"], f"{n}")
    finally:
        dbg.send("sh config set desktop.transparency off")


def run_screen(dbg, qmp, tmp, res):
    """Display > Screen's monitor: the mode on screen, drawn as a desktop on
    a monitor at the top of the page, and the caption names the mode."""
    dbg.send("sh config set desktop.layout_log on")
    try:
        for w in dbg.windows():
            if w["title"] == "System Settings":
                dbg.send(f"gui close {w['z']}")
                dbg.settle(1.0)
        dbg.logs()
        win = dbg.spawn("/bin/wm/system/settings system.resolution", "System Settings")
        rect, caption = None, None
        for _ in range(30):
            for line in dbg.logs(clear=False):
                m = re.search(r"settings: layout screen_monitor (-?\d+) (-?\d+) (\d+) (\d+)$", line)
                if m:
                    rect = tuple(int(v) for v in m.groups())
                m = re.search(r"settings: screen (.+)$", line)
                if m:
                    caption = m.group(1).strip()
            if rect and caption:
                break
            time.sleep(0.3)
        if not res.check("Screen: the monitor is on the page", win is not None and rect is not None,
                         f"rect={rect}"):
            return
        img = shot(dbg, qmp, win, tmp, "screen.png")
        mode = f"{img.width}x{img.height}"
        res.check("the caption names the mode on screen", bool(caption) and caption.startswith(mode),
                  f"caption={caption!r} mode={mode}")
        x, y, w, h = rect
        box = {"x": win["content"]["x"] + x, "y": win["content"]["y"] + y, "w": w, "h": h * 3 // 2}
        box["h"] = min(box["h"], win["content"]["y"] + win["content"]["h"] - box["y"])   # what the page shows of it
        desk = tile_count(img, box, lambda p: p == DESKTOP, box=False)
        res.check("the monitor shows the desktop in miniature", desk > 2000, f"{desk} desktop px")
    finally:
        dbg.send("sh config set desktop.layout_log off")


def card_box(c, ox, oy):
    """A card's picture, roughly: inset from its edge and above its label."""
    return {"x": c["x"] + ox + 8, "y": c["y"] + oy + 8, "w": c["w"] - 16, "h": c["h"] * 3 // 5}


def crop_pixels(img, b):
    return [img.getpixel((x, y)) for y in range(b["y"], b["y"] + b["h"]) for x in range(b["x"], b["x"] + b["w"])]


TASKBAR = (31, 37, 46)   # the miniature's taskbar: set_preview.c's MINI_TASKBAR


def strip_box(img, b):
    """The bounding box of a card's taskbar colour: the strip, or for
    Combine both strips and the desktop between them."""
    xs, ys = [], []
    for y in range(b["y"], b["y"] + b["h"] + b["h"] // 2):
        for x in range(b["x"], b["x"] + b["w"]):
            if img.getpixel((x, y)) == TASKBAR:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return {"x": min(xs), "y": min(ys), "w": max(xs) - min(xs) + 1, "h": max(ys) - min(ys) + 1}


def strip_ink(img, sb):
    """What the strip draws on itself: (count, centroid x as a fraction of
    its width, count of near-white pixels -- labels and the Start mark)."""
    n = white = 0
    sx = 0
    for y in range(sb["y"], sb["y"] + sb["h"]):
        for x in range(sb["x"], sb["x"] + sb["w"]):
            p = img.getpixel((x, y))
            # Bright only: the focused button's grey fill is not ink, and
            # would pull the centroid to wherever that one button sits.
            if max(p) > 120:
                n += 1
                sx += x - sb["x"]
                white += min(p) > 200
    return n, (sx / n / sb["w"]) if n else -1.0, white


def differ(img, a, b):
    """Pixels that differ between two equal-sized boxes."""
    w, h = min(a["w"], b["w"]), min(a["h"], b["h"])
    pa = crop_pixels(img, {"x": a["x"], "y": a["y"], "w": w, "h": h})
    pb = crop_pixels(img, {"x": b["x"], "y": b["y"], "w": w, "h": h})
    return sum(1 for u, v in zip(pa, pb) if u != v)


def run_panel(dbg, qmp, tmp, res):
    """Desktop > Taskbar and Start (Preview=tbbuttons, tbalign, tbcombine,
    startbutton, startpos, startlist, startlayout): the panel in miniature, each card
    asserted on what its strip draws against its sibling drawn the other
    way -- a painter that ignores its choice draws siblings alike."""
    pages = [
        ("desktop.taskbar.buttons", {
            "desktop.taskbar.buttons": {"Labelled", "Icons"},
            "desktop.taskbar.align": {"Left", "Centre"},
            "desktop.taskbar.combine": {"Always", "When full", "Never"}}),
        ("desktop.start.button", {
            "desktop.start.button": {"Text", "Icon", "Both"},
            "desktop.start.position": {"Left", "Centre"},
            "desktop.start.layout": {"Panel", "Menu"},
            "desktop.start.list": {"Detailed", "Compact", "Grid"}}),
    ]
    found = {}
    dbg.send("sh config set desktop.layout_log on")   # the card reports
    try:
        panel_cards(dbg, qmp, tmp, res, pages, found)
    finally:
        dbg.send("sh config set desktop.layout_log off")
    panel_checks(res, found)


def panel_cards(dbg, qmp, tmp, res, pages, found):
    for first, want in pages:
        win, got = open_page(dbg, first, want, list(want))
        if not win:
            res.check(f"Settings opens on {first}'s page", False)
            continue
        ox, oy = win["content"]["x"], win["content"]["y"]
        for key, names in want.items():
            # The LATEST report: an earlier key's wheel has moved the page.
            cards = gallery_cards(dbg.logs(clear=False), key) or got.get(key) or {}
            last = sorted(names)[-1]
            # The page opens at its top; a gallery further down is wheeled to.
            if not names <= set(cards) or any(c["y"] < 0 or c["y"] + c["h"] > win["content"]["h"]
                                               for c in cards.values()):
                cards = scroll_to(dbg, qmp, win, key, last)
            if not res.check(f"{key} is a gallery of {len(names)}", names <= set(cards),
                             f"{sorted(cards)}"):
                continue
            img, cards = settled_shot(dbg, qmp, win, tmp, key + ".png", key, cards)
            boxes = {n: card_box(cards[n], ox, oy) for n in names}
            strips = {n: strip_box(img, boxes[n]) for n in names}
            if not res.check(f"...every {key} card draws a taskbar strip", all(strips.values()),
                             f"{strips}"):
                continue
            found[key] = (img, boxes, strips)


def panel_checks(res, found):
    def ink(key, name):
        img, _, strips = found[key]
        return strip_ink(img, strips[name])

    if "desktop.taskbar.buttons" in found:
        lab, ico = ink("desktop.taskbar.buttons", "Labelled"), ink("desktop.taskbar.buttons", "Icons")
        res.check("Labelled's strip carries the window names and Icons' does not",
                  lab[2] > ico[2] * 2 and ico[0] > 0, f"white px labelled {lab[2]} icons {ico[2]}")
    if "desktop.taskbar.align" in found:
        left, centre = ink("desktop.taskbar.align", "Left"), ink("desktop.taskbar.align", "Centre")
        res.check("Centre's buttons sit well right of Left's",
                  centre[1] - left[1] > 0.12, f"centroid left {left[1]:.2f} centre {centre[1]:.2f}")
    if "desktop.start.position" in found:
        left, centre = ink("desktop.start.position", "Left"), ink("desktop.start.position", "Centre")
        res.check("Start position: Centre's strip is centred and Left's is not",
                  0.4 < centre[1] < 0.6 and centre[1] - left[1] > 0.08,
                  f"centroid left {left[1]:.2f} centre {centre[1]:.2f}")
    if "desktop.start.button" in found:
        t, i, b = (ink("desktop.start.button", n) for n in ("Text", "Icon", "Both"))
        res.check("Start button: Both draws more than Text and more than Icon",
                  b[0] > t[0] and b[0] > i[0] and t[0] != i[0], f"text {t[0]} icon {i[0]} both {b[0]}")
    if "desktop.taskbar.combine" in found:
        img, _, strips = found["desktop.taskbar.combine"]
        pairs = [("Always", "When full"), ("When full", "Never"), ("Always", "Never")]
        d = {f"{a}/{b}": differ(img, strips[a], strips[b]) for a, b in pairs}
        res.check("Combine: no two cards draw the same strips", all(v > 50 for v in d.values()), f"{d}")
    if "desktop.start.list" in found:
        img, boxes, strips = found["desktop.start.list"]

        def menu(n):   # the open menu, well inside the tile above the strip
            b, sb = boxes[n], strips[n]
            return {"x": sb["x"], "y": b["y"] + (sb["y"] - b["y"]) // 3,
                    "w": sb["w"], "h": (sb["y"] - b["y"]) // 2}
        pairs = [("Detailed", "Compact"), ("Compact", "Grid"), ("Detailed", "Grid")]
        d = {f"{a}/{b}": differ(img, menu(a), menu(b)) for a, b in pairs}
        res.check("App list: no two cards draw the same menu", all(v > 200 for v in d.values()), f"{d}")


def run_round3(dbg, qmp, tmp, res):
    """Round 3's galleries (set_preview.c: placement, iconsize, menuspacing,
    corners), Transparency's sample and the format labels -- each asserted
    on what its picture shows, against a control drawn the other way."""
    dbg.send("sh config set desktop.layout_log on")
    try:
        # PLACEMENT: the wallpaper itself in both cards. The built-in
        # pictures come in the screen's shape, so Fill and Fit draw the
        # same and the page says so; a card showing only the desktop's
        # colour is the bug where the wallpaper's name never reached the
        # painter. AGAIN AT 4:3, where the one 16:9 file would letterbox
        # but the desktop decodes the picture's 4:3 size -- the preview
        # must show THAT (base/uwallpaper.h).
        key = "desktop.wallpaper.mode"
        names = {"Fill the screen (crop)", "Fit the whole picture"}

        def placement(at):
            win, got = open_page(dbg, key, {key: names}, [key])
            cards = scroll_to(dbg, qmp, win, key, "Fit the whole picture") if win else {}
            if not res.check(f"Placement is a gallery of Fill and Fit{at}", names <= set(cards),
                             f"{sorted(cards)}"):
                return
            ox, oy = win["content"]["x"], win["content"]["y"]
            img, cards = settled_shot(dbg, qmp, win, tmp, "placement.png", key, cards)
            fill, fit = (card_box(cards[n], ox, oy) for n in ("Fill the screen (crop)", "Fit the whole picture"))
            plain = tile_count(img, fill, lambda p: p == DESKTOP, box=False)
            res.check(f"the Fill card shows the wallpaper, not the desktop's plain colour{at}", plain < 200,
                      f"{plain} plain px")
            # The SCREEN only: the cards' grounds differ (one is selected).
            def screen(b):
                return {"x": b["x"] + b["w"] * 3 // 8, "y": b["y"] + b["h"] // 5,
                        "w": b["w"] // 4, "h": b["h"] // 4}
            fill_px, fit_px = crop_pixels(img, screen(fill)), crop_pixels(img, screen(fit))
            same = sum(1 for a, b in zip(fill_px, fit_px) if a != b)
            res.check(f"a picture of the screen's shape draws Fill and Fit the same{at}",
                      same < len(fill_px) // 20, f"{same} of {len(fill_px)} differ")
            note = any("settings: layout placement_note " in l for l in dbg.logs(clear=False))
            res.check(f"...and the page says so under them{at}", note)

        placement("")
        boot = (dbg.state()["screen"]["w"], dbg.state()["screen"]["h"])
        dbg.send("sh config set resolution 1024x768")
        try:
            if res.check("the screen goes to 1024x768", poll(
                    lambda: (dbg.state()["screen"]["w"], dbg.state()["screen"]["h"]) == (1024, 768), 10)):
                dbg.settle()
                placement(" (at 1024x768)")
        finally:
            dbg.send(f"sh config set resolution {boot[0]}x{boot[1]}")
            poll(lambda: (dbg.state()["screen"]["w"], dbg.state()["screen"]["h"]) == boot, 10)
            dbg.settle()

        # ICON SIZE: the folder's yellow grows Small < Medium < Large.
        key = "desktop.icon_size"
        names = {"Small", "Medium", "Large"}
        win, got = open_page(dbg, key, {key: names}, [key])
        cards = (scroll_to(dbg, qmp, win, key, "Large") or got[key]) if win else {}
        if res.check("Icon size is a gallery of three", names <= set(cards), f"{sorted(cards)}"):
            ox, oy = win["content"]["x"], win["content"]["y"]
            img, cards = settled_shot(dbg, qmp, win, tmp, "iconsize.png", key, cards)
            gold = {n: tile_count(img, card_box(cards[n], ox, oy),
                                  lambda p: p[0] > 200 and p[1] > 140 and p[2] < 110, box=False)
                    for n in names}
            res.check("the icons are drawn at their size: Small < Medium < Large",
                      0 < gold["Small"] < gold["Medium"] < gold["Large"], f"{gold}")

        # MENU SPACING: the same menu at each row height, so Dense shows
        # the most rows of text and Comfortable the fewest.
        key = "desktop.menu_spacing"
        names = {"Comfortable", "Compact", "Dense"}
        win, got = open_page(dbg, key, {key: names}, [key])
        cards = scroll_to(dbg, qmp, win, key, "Dense") if win else {}
        if res.check("Menu spacing is a gallery of three", names <= set(cards), f"{sorted(cards)}"):
            ox, oy = win["content"]["x"], win["content"]["y"]
            img, cards = settled_shot(dbg, qmp, win, tmp, "menuspacing.png", key, cards)

            def text_rows(c):
                # Rows INSIDE the menu (its light ground at the right of the
                # sampled span): the dark wallpaper around it is not text.
                x0, x1 = c["x"] + ox + 30, c["x"] + ox + c["w"] // 2
                rows, inside = 0, False
                for y in range(c["y"] + oy + 6, c["y"] + oy + c["h"] - 30):
                    ink = sum(img.getpixel((x1 + 4, y))) > 600 and \
                        any(sum(img.getpixel((x, y))) < 200 for x in range(x0, x1))
                    rows += ink and not inside
                    inside = ink
                return rows
            n = {k: text_rows(cards[k]) for k in names}
            res.check("each spacing draws its real rows: Comfortable < Compact < Dense",
                      0 < n["Comfortable"] < n["Compact"] < n["Dense"], f"{n}")

        # CORNERS (an ordinary section at the end of Windows): the window's
        # title colour fills a Square card's corners and not a Round one's.
        key = "desktop.corners"
        win, _ = open_page(dbg, "desktop.menu_spacing", {}, [])
        names = {"Square", "Small", "Round"}
        # The section ENDS the page, past one scroll_to's wheel: wheel on
        # until Round is wholly in the window -- a page already at its end
        # reports nothing new, so keep the last answer.
        cards = {}
        for _ in range(5 if win else 0):
            got = scroll_to(dbg, qmp, win, key, "Round")
            if not got:
                break
            cards = got
            rnd = cards.get("Round")
            if rnd and rnd["y"] + rnd["h"] <= win["content"]["h"] - 8:
                break
        if res.check("Corners is a gallery with Square, Small and Round", names <= set(cards),
                     f"{sorted(cards)}"):
            ox, oy = win["content"]["x"], win["content"]["y"]
            img, cards = settled_shot(dbg, qmp, win, tmp, "corners.png", key, cards)
            title = {n: tile_count(img, card_box(cards[n], ox, oy), lambda p: p == (50, 90, 160), box=False)
                     for n in names}
            res.check("rounder presets cut more of the title's corners: Square > Small > Round",
                      title["Square"] > title["Small"] > title["Round"] > 0, f"{title}")

        # TRANSPARENCY'S SAMPLE: its taskbar is the plain taskbar colour
        # with transparency off (the control) and lets the wallpaper
        # through with it on.
        def taskbar_strip(on):
            dbg.send(f"sh config set desktop.transparency {'on' if on else 'off'}")
            dbg.close_window("System Settings")
            dbg.logs()
            w = dbg.spawn("/bin/wm/system/settings desktop.transparency", "System Settings")
            rect = None
            for _ in range(30):
                for line in dbg.logs(clear=False):
                    m = re.search(r"settings: layout glass_sample (-?\d+) (-?\d+) (\d+) (\d+)$", line)
                    if m:
                        rect = tuple(int(v) for v in m.groups())
                if rect:
                    break
                time.sleep(0.3)
            if not w or not rect:
                return None
            img = shot(dbg, qmp, w, tmp, f"glass_{int(on)}.png")
            x, y, rw, rh = rect
            y0 = w["content"]["y"] + y + rh - 4
            px = [img.getpixel((w["content"]["x"] + x + rw // 2 + k, y0)) for k in range(rw // 3)]
            dbg.close_window("System Settings")
            return sum(1 for p in px if p == (31, 37, 46)), len(px)
        try:
            off, on = taskbar_strip(False), taskbar_strip(True)
        finally:
            dbg.send("sh config set desktop.transparency off")
        res.check("Transparency's sample: the taskbar is solid with effects off and lets the "
                  "wallpaper through with them on",
                  off is not None and on is not None and off[0] == off[1] and on[0] < on[1] // 4,
                  f"off={off} on={on}")

        # THE FORMAT LABELS: "Region default" names today's date as the
        # region writes it -- the preview line's first field.
        dbg.close_window("System Settings")
        dbg.logs()
        win = dbg.spawn("/bin/wm/system/settings locale.region", "System Settings")
        dflt, prev = None, None
        for _ in range(30):
            for line in dbg.logs(clear=False):
                m = re.search(r"settings: date region default (\S+)", line)
                if m:
                    dflt = m.group(1)
                m = re.search(r"settings: preview \S+ -> (\S+)", line)
                if m:
                    prev = m.group(1)
            if dflt and prev:
                break
            time.sleep(0.3)
        res.check("the Date dropdown's Region default shows today's date in the region's format",
                  dflt is not None and dflt == prev, f"default={dflt} preview={prev}")
    finally:
        dbg.send("sh config set desktop.layout_log off")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--shot", metavar="DIR")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "settings_gallery_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    tmp = args.shot or tempfile.mkdtemp(prefix="gallery-")
    os.makedirs(tmp, exist_ok=True)
    print("settings_gallery_test: checks")
    try:
        run(dbg, qmp, tmp, res)
        dbg.close_window("System Settings")
        run_fonts(dbg, qmp, tmp, res)
        run_windows(dbg, qmp, tmp, res)
        run_effects(dbg, qmp, tmp, res)
        run_screen(dbg, qmp, tmp, res)
        dbg.close_window("System Settings")
        run_round3(dbg, qmp, tmp, res)
        dbg.close_window("System Settings")
        run_panel(dbg, qmp, tmp, res)
    finally:
        dbg.close()
    print(f"\nsettings_gallery_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
