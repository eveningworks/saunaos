#!/usr/bin/env python3
"""tools/tests/manual/strip_pictures.py -- the taskbar's pictures in every look, taken on one build and compared with another's.

When the strip's drawing moves (the desktop shell's stage 4 took it from
toywm), what it must not do is LOOK different. This takes the same pictures
of the strip on two builds and says, per picture, how many pixels differ and
by how much, and whether every button, pin and Start is where it was.

    # on each build's guest, up and entered (tools/lib/vm.py start):
    python3 tools/tests/manual/strip_pictures.py --instance 6 --out /tmp/before
    python3 tools/tests/manual/strip_pictures.py --instance 7 --out /tmp/after
    python3 tools/tests/manual/strip_pictures.py --compare /tmp/before /tmp/after

THE LOOKS (SCENES): bottom, top, left and right; a wide side strip of
labelled rows; icons only; centred with Start; light; transparency on;
floating; a group of three (combine always); an overflow (a narrow column,
never combining). In every one the same windows: four /tests/tbclient
windows, one with a progress bar, one with a count badge, one asking for
attention (left long enough to stop flashing), one plain and focused --
three of one app, so `always` groups them -- and the shipped pins.

EACH PICTURE IS THE BAND'S RECT and a margin round it, from a frame taken
once the scene's settings read back, no button glides and the layout holds
still, the pointer parked over the desktop. The margin is compared only for
the floating scene, whose shadow is in it -- elsewhere it holds whatever
window opened beside the strip. The tray is compared too (the desktop
shell's step 5 moved it), but for the clock's box, which is the time each was
taken; where the tray starts and the clock's box are part of the layout.
`--no-tray` leaves the whole tray's end out, as the buttons' move did.
`--compare` writes a
diff picture per scene (differing pixels white) beside the report, and
fails a scene whose layout -- Start's rect, each button's x, w, label and
count, each pin's -- differs, or whose pixels differ past `--tol` steps of
255 in more than `--max-px` pixels. What the design accepts (a shadow's or a
corner's few steps) is what the two limits are for; read the diff pictures
before believing a pass.

A clean compare proves nothing until it has failed once: `--positive-control`
compares a scene with a picture of itself shifted by one pixel, which must fail.
"""

RUNNER = {
    "covers": "the taskbar's pictures in twelve looks, compared between two builds",
    "manual": "it needs two builds' guests up at once (the one before a change and the one after), which no runner boots",
}

import argparse
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import poll                        # noqa: E402

CLIENT = "/tests/tbclient"
NORMAL = 1
SETTINGS = ("taskbar.position", "taskbar.visibility", "taskbar.float", "taskbar.height", "taskbar.width",
            "taskbar.buttons", "taskbar.align", "start.position", "start.button", "taskbar.theme",
            "taskbar.combine", "taskbar.attention", "transparency")
# Each scene: the settings it sets (the rest unset), and how many more
# windows it opens for itself.
SCENES = [
    ("bottom", {}, 0),
    ("top", {"taskbar.position": "top"}, 0),
    ("left", {"taskbar.position": "left"}, 0),
    ("right", {"taskbar.position": "right"}, 0),
    ("wide", {"taskbar.position": "left", "taskbar.width": "220"}, 0),
    ("icons", {"taskbar.buttons": "icons"}, 0),
    ("centred", {"taskbar.align": "center", "start.position": "center"}, 0),
    ("light", {"taskbar.theme": "light"}, 0),
    ("glass", {"transparency": "on"}, 0),
    ("floating", {"taskbar.float": "on"}, 0),
    ("group", {"taskbar.combine": "always"}, 0),
    ("overflow", {"taskbar.position": "left", "taskbar.combine": "never"}, 8),
]


def windows_setup(dbg, extra=0, names=("Alpha", "Beta", "Gamma", "Delta")):
    """The four windows, each with what it shows; `extra` plain ones more."""
    dbg.prompt_policy("allow")
    pids = {}
    for t in list(names) + [f"Extra-{k}" for k in range(extra)]:
        # ONE LEFT BY AN EARLIER RUN IS KEPT, with its pid: a window with no
        # pid here would get none of its state and outlive the run.
        w = dbg.window(t)
        if w:
            pids[t] = w.get("client_pid") or 0
            if not pids[t]:
                raise SystemExit(f"strip_pictures: {t} is open with no pid to drive it")
            continue
        out = dbg.send(f"gui spawn {CLIENT} {t}") or ""
        pid = int(out.split("as pid ")[1].split()[0]) if "as pid " in out else 0
        if not pid or not dbg.wait_window(t, 15, pid=pid):
            raise SystemExit(f"strip_pictures: {t} did not open ({out.strip()!r})")
        pids[t] = pid
    return pids


# What each scene's setting reads back as in the merged report, so a picture
# is taken only once the strip shows THAT scene: the settings reach toywm and
# the shell on their own time, and settle() waits for neither.
ECHO = {
    "taskbar.position": ("position", lambda v: v),
    "taskbar.buttons": ("buttons_kind", lambda v: v),
    "taskbar.align": ("align_center", lambda v: v == "center"),
    "start.position": ("start_center", lambda v: v == "center"),
    "taskbar.theme": ("theme", lambda v: v),
    "taskbar.combine": ("combine", lambda v: v),
    "taskbar.float": ("float", lambda v: v == "on"),
}


def shown(dbg, base, settings, prev):
    """The merged report once it is the scene's and still: every echoed setting
    as set, no glide, and the layout the same two reads running. None until."""
    tb = dbg.taskbar()
    want = dict(base)
    want.update({ECHO[k][0]: ECHO[k][1](v) for k, v in settings.items() if k in ECHO})
    if any(tb.get(k) != v for k, v in want.items()) or tb.get("gliding"):
        prev[0] = None
        return None
    lay = layout_of(tb)
    same = lay == prev[0]
    prev[0] = lay
    return tb if same else None


def state_shown(dbg):
    """Alpha's progress, Beta's badge and Gamma's attention on the strip: the
    client applies them on its own tick."""
    bs = {b["title"]: b for b in dbg.taskbar().get("buttons", [])}
    return (bs.get("Alpha", {}).get("progress") and bs.get("Beta", {}).get("badge")
            and bs.get("Gamma", {}).get("attention"))


def cmd(dbg, pid, serial, line):
    dbg.send(f"sh dash -c 'printf \"{serial} {line}\\n\" >> /tmp/tbclient.{pid}.cmd'")


def layout_of(tb):
    """What must not move: Start, each window's button, each pin."""
    st = tb.get("start") or {}
    return {
        "start": [st.get(k) for k in ("x", "y", "w", "h")],
        "buttons": [[b["title"], b["label"], b["x"], b["w"], b["count"], b["cx"], b["cy"]]
                    for b in tb.get("buttons", [])],
        "pins": [[p["app_id"], p.get("x"), p.get("w")] for p in tb.get("pins", [])],
        "overflow": tb.get("overflow") and [tb["overflow"][k] for k in ("x", "w", "count")],
    }


def capture(args):
    from PIL import Image
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    os.makedirs(args.out, exist_ok=True)
    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        dbg.send("gui pins set files browser terminal")   # the shipped pins
        pids = windows_setup(dbg)
        cmd(dbg, pids.get("Alpha"), 1, f"p {NORMAL} 600")
        cmd(dbg, pids.get("Beta"), 1, "b 3")
        dbg.send("sh config set desktop.taskbar.attention stay")   # lit, not flashing
        cmd(dbg, pids.get("Gamma"), 1, "a")
        dbg.focus_window("Delta")
        if not poll(lambda: state_shown(dbg), 15):
            raise SystemExit("strip_pictures: the progress, badge and attention never reached the strip")
        dbg.settle()
        # What an unset setting reads back as: the first scene sets nothing.
        for k in SETTINGS:
            if k != "taskbar.attention":
                dbg.send(f"sh config unset desktop.{k}")
        base_prev = [None]
        tb0 = poll(lambda: shown(dbg, {}, {}, base_prev), 15)
        if not tb0:
            raise SystemExit("strip_pictures: the strip never settled with every setting unset")
        base = {v[0]: tb0.get(v[0]) for v in ECHO.values()}
        extra_pids = []
        for name, settings, extra in SCENES:
            for k in SETTINGS:
                if k != "taskbar.attention" and k not in settings:
                    dbg.send(f"sh config unset desktop.{k}")
            for k, v in settings.items():
                dbg.send(f"sh config set desktop.{k} {v}")
            if extra:
                extra_pids = list(windows_setup(dbg, extra).values())
                dbg.focus_window("Delta")
            dbg.warp_cursor(qmp, 640, 300)   # the desktop, off every strip
            dbg.settle()
            # SHOWN: the scene's settings read back, no glide, the layout still.
            prev = [None]
            tb = poll(lambda: shown(dbg, base, settings, prev), 15)
            if not tb:
                raise SystemExit(f"strip_pictures: {name}: the strip never showed the scene "
                                 f"({ {k: dbg.taskbar().get(k) for k in base} })")
            path = os.path.join(args.out, f"{name}.full.png")
            qmp.screenshot(path)
            b = tb["band"]
            m = 16
            box = (max(0, b["x"] - m), max(0, b["y"] - m), b["x"] + b["w"] + m, b["y"] + b["h"] + m)
            img = Image.open(path).convert("RGB")
            box = (box[0], box[1], min(box[2], img.width), min(box[3], img.height))
            img.crop(box).save(os.path.join(args.out, f"{name}.png"))
            os.remove(path)
            clock = dbg.json("gui calendar --json").get("clock") or {}
            with open(os.path.join(args.out, f"{name}.json"), "w") as f:
                json.dump({"box": box, "band": [b["x"], b["y"], b["w"], b["h"]],
                           "layout": layout_of(tb), "tray_x": tb.get("tray_x", 0),
                           "clock": [clock.get(k, 0) for k in ("x", "y", "w", "h")],
                           "vertical": bool(tb.get("vertical"))}, f, indent=1)
            print(f"strip_pictures: {name}: {box}, {len(tb.get('buttons', []))} buttons", flush=True)
            for p in extra_pids:
                dbg.send(f"gui kill {p}")
            for k in range(extra):
                dbg.wait_gone(f"Extra-{k}")
            extra_pids = []
        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        for t, p in pids.items():
            dbg.send(f"gui kill {p}")
    return 0


def diff(a, b, tol):
    """(pixels differing at all, pixels past tol, the largest step), and the mask."""
    from PIL import Image, ImageChops
    d = ImageChops.difference(a, b)
    px = d.load()
    w, h = d.size
    mask = Image.new("L", d.size)
    mp = mask.load()
    n_any = n_tol = worst = 0
    for y in range(h):
        for x in range(w):
            m = max(px[x, y])
            if m:
                n_any += 1
                mp[x, y] = 255
                worst = max(worst, m)
                n_tol += m > tol
    return n_any, n_tol, worst, mask


def compare(args):
    from PIL import Image, ImageChops
    a_dir, b_dir = args.compare
    bad = 0
    for name, settings, _ in SCENES:
        pa, pb = os.path.join(a_dir, f"{name}.png"), os.path.join(b_dir, f"{name}.png")
        if not (os.path.exists(pa) and os.path.exists(pb)):
            print(f"  MISSING  {name}")
            bad += 1
            continue
        a, b = Image.open(pa).convert("RGB"), Image.open(pb).convert("RGB")
        if args.positive_control:
            b = ImageChops.offset(a, 1, 0)
        ja = json.load(open(os.path.join(a_dir, f"{name}.json")))
        jb = json.load(open(os.path.join(b_dir, f"{name}.json")))
        la, lb = dict(ja["layout"]), dict(jb["layout"])
        if not args.no_tray:
            # Where the tray starts, and the clock's box: the tray's layout.
            for k in ("tray_x", "clock"):
                la[k], lb[k] = ja.get(k), jb.get(k)
        tray = ja.get("tray_x", 0) - (ja["box"][1] if ja.get("vertical") else ja["box"][0])
        if args.no_tray and tray > 0:
            cut = (0, tray, a.width, a.height) if ja.get("vertical") else (tray, 0, a.width, a.height)
            b = b.copy()
            b.paste(a.crop(cut), cut[:2])
        elif not args.positive_control:
            # THE CLOCK'S BOX IS LEFT OUT: it is the time the picture was
            # taken, which no two runs share.
            b = b.copy()
            for c in (ja.get("clock"), jb.get("clock")):
                if c and c[2] > 0:
                    cut = (c[0] - ja["box"][0], c[1] - ja["box"][1], c[0] - ja["box"][0] + c[2],
                           c[1] - ja["box"][1] + c[3])
                    b.paste(a.crop(cut), cut[:2])
        if a.size != b.size:
            print(f"  FAIL  {name}: sizes {a.size} vs {b.size}")
            bad += 1
            continue
        # THE MARGIN ONLY WHERE THE STRIP DRAWS IN IT: a floating strip's
        # shadow. Elsewhere it holds whatever window opened next to the strip,
        # which no two runs place alike.
        if settings.get("taskbar.float") != "on":
            x, y, w, h = ja["band"]
            band = (x - ja["box"][0], y - ja["box"][1], x - ja["box"][0] + w, y - ja["box"][1] + h)
            a, b = a.crop(band), b.crop(band)
        n_any, n_tol, worst, mask = diff(a, b, args.tol)
        mask.save(os.path.join(b_dir, f"{name}.diff.png"))
        same_layout = la == lb
        ok = same_layout and n_tol <= args.max_px
        bad += not ok
        print(f"  {'PASS' if ok else 'FAIL'}  {name:9s} layout {'same' if same_layout else 'MOVED'}, "
              f"{n_any} px differ, {n_tol} past {args.tol}, largest step {worst}")
        if not same_layout:
            for k in la:
                if la[k] != lb.get(k):
                    print(f"        {k}: {la[k]}\n     -> {lb.get(k)}")
    print(f"strip_pictures: {len(SCENES) - bad} of {len(SCENES)} scenes the same")
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--out", help="take the pictures into this directory")
    ap.add_argument("--compare", nargs=2, metavar=("BEFORE", "AFTER"), help="compare two directories of pictures")
    ap.add_argument("--tol", type=int, default=8, help="steps of 255 a pixel may differ by (default 8)")
    ap.add_argument("--no-tray", action="store_true", help="leave the tray's end out of the compare")
    ap.add_argument("--max-px", type=int, default=200, help="pixels past --tol a scene may have (default 200)")
    ap.add_argument("--positive-control", action="store_true",
                    help="--compare each BEFORE picture with itself moved a pixel: every scene must fail")
    args = ap.parse_args()
    if args.compare:
        return compare(args)
    if not args.out:
        ap.error("--out DIR or --compare BEFORE AFTER")
    port_guard.resolve_instance(args, "strip_pictures")
    return capture(args)


if __name__ == "__main__":
    sys.exit(main())
