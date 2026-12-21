#!/usr/bin/env python3
"""tools/tests/gui/quick_test.py -- Quick Settings (userland/apps/system/deskshell/quick.c, its button tray.c's): the
tray's network-volume-brightness button opens the capsule toggles, each
acts through its owner and says its state in words, a chevron opens that
owner's flyout as a page with Back, the header's Settings and Power open
theirs, and the slider writes the setting.

WHAT THIS ASSERTS THAT "THE CARD OPENED" WOULD NOT
-------------------------------------------------
* EACH TILE CHANGES THE REAL THING: `desktop.transparency`, the
  on-screen keyboard's overlay, the active keyboard layout -- read back
  from `config` and `gui state`, not from the tile's own idea of itself
  -- and its status line follows (Transparency says On).
* AN ON TILE IS DRAWN ON: the network tile's face is the accent.
* A HOVERED BODY LEAVES ITS CHEVRON ALONE: the wash covers the capsule's
  body and stops at the split, sampled against the same pixels at rest.
* EVERY CAPSULE, ONE BY ONE: its body and its chevron each take the hover
  wash alone, and each does its own thing -- network down and up (and a
  second click inside the first's flight queued, not dropped), the
  keyboard greyed with one layout but its list still open, remote
  desktop's Settings page, the screen keyboard's status.
* THE HEADER'S BUTTONS OPEN THEIR THING AND CLOSE THE CARD: Settings
  its window, Power the Leave page (Esc backs out). Lock is not pressed:
  the lock screen wants the session's password to leave.
* BACK SITS IN A HEADER, NEVER ON A ROW: on the keyboard-layout page
  (and the remote-desktop one, which exists only while a session is
  live), Back's bottom is above the page's first row --
  both once had no header, and Back covered "English (US)".
* THE SLIDER WRITES: a click a quarter along sets `system.volume` to a
  quarter of its range.
* A PAGE IS THE OWNER'S CARD: the network chevron puts up the network
  flyout itself (`gui state`'s overlays), Back returns to the tiles, and
  a click outside closes both.

    python3 tools/lib/vm.py --disk <copy> --audio-wav /dev/null start
    python3 tools/tests/gui/quick_test.py
    echo $?

POSITIVE CONTROL: tile_click() not acting on T_GLASS reddens the
transparency checks alone; uui_capsule_draw()'s body wash given the whole
capsule (`p->w` for `p->w - cw`) reddens the chevron check alone; the page's is_open not followed (g_page left
set after the network card closes) reddens "a click outside closes both".
set_page.c not skipping a Hidden=1 setting reddens the Tray page check.
"""

RUNNER = {
    "covers": "Quick Settings: every capsule toggle, the header buttons, the slider, a page with Back, toasts aside under a card",
}


import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402


def near(p, q, tol=24):
    return all(abs(a - b) <= tol for a, b in zip(p, q))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "quick_test")

    from PIL import Image
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="quick_")
    res = Results()

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        dbg.send("sh config unset desktop.transparency")

        def q():
            return dbg.json("gui quick --json")

        def tile(name):
            return next(t for t in q()["tiles"] if t["name"] == name)

        def overlays():
            return dbg.state()["overlays"]

        def cfg(name):
            return (dbg.send(f"sh config get {name}") or "").strip()

        def click_tile(name, chevron=False):
            t = tile(name)
            if chevron:
                dbg.click(t["cx"] + t["cw"] // 2, t["y"] + t["h"] // 2)
            else:
                dbg.click(t["x"] + t["w"] // 2, t["y"] + t["h"] // 2)
            dbg.settle()

        def open_card():
            b = q()["button"]
            dbg.click(b[0] + b[2] // 2, b[1] + b[3] // 2)
            return poll(lambda: (lambda s: s if s["open"] and s["w"] else None)(q()), 3) or q()

        st = open_card()
        res.check("the tray's network-volume button opens Quick Settings, five tiles",
                  st["open"] and st["w"] > 0 and len(st["tiles"]) == 5, f"quick: open {st['open']} w {st['w']}")
        net = tile("network")
        if net["on"]:
            qmp.screenshot(os.path.join(tmp, "card.png"))
            im = Image.open(os.path.join(tmp, "card.png")).convert("RGB")
            px = im.getpixel((net["x"] + 6, net["y"] + net["h"] // 2))
            res.check("the network tile, on, is drawn in the accent", near(px, (0x46, 0x6E, 0xA0)), f"pixel {px}")

        layouts_were = cfg("system.keyboard.layouts")
        layout_was = cfg("system.keyboard.layout")

        # --- tiles act through their owners -------------------------------
        res.check("Do not disturb is not a tile: it lives with the notifications",
                  all(t["name"] != "dnd" for t in q()["tiles"]), str([t["name"] for t in q()["tiles"]]))
        click_tile("transparency")
        # 30 s, not 3: each read is `sh config get`, a guest program, and a
        # step left half done made the next tile's click land mid-change.
        ok = poll(lambda: "on" in cfg("desktop.transparency"), 30)
        res.check("Transparency turns desktop.transparency on", bool(ok), cfg("desktop.transparency"))
        st = poll(lambda: tile("transparency")["status"] == "On", 5)
        res.check("...and its status line says On", bool(st), tile("transparency")["status"])
        click_tile("transparency")
        poll(lambda: "off" in cfg("desktop.transparency"), 3)

        click_tile("osk")
        on = poll(lambda: overlays()["osk"], 3)
        click_tile("osk")
        off = poll(lambda: not overlays()["osk"], 3)
        res.check("On-screen keyboard opens and closes it", bool(on) and bool(off), f"on {on} off {off}")

        # --- a hovered body leaves its chevron alone ------------------------
        t, st = tile("remote"), q()   # off, with a chevron
        mid = t["y"] + t["h"] // 4
        rest_png, hover_png = dbg.hover_frames(qmp, tmp, rest_at=(st["x"] + 4, st["y"] + st["h"] - 4),
                                               hover_at=(t["x"] + t["w"] // 4, t["y"] + t["h"] // 2), prefix="tile")
        a = Image.open(rest_png).convert("RGB")
        b = Image.open(hover_png).convert("RGB")
        inside, chev = (t["x"] + t["w"] - 6, mid), (t["cx"] + t["cw"] // 4, mid)
        res.check("a hovered capsule's body is washed", a.getpixel(inside) != b.getpixel(inside),
                  f"inside {a.getpixel(inside)} -> {b.getpixel(inside)}")
        res.check("...and its chevron part is not", a.getpixel(chev) == b.getpixel(chev),
                  f"chevron {a.getpixel(chev)} -> {b.getpixel(chev)}")

        # --- the header's buttons ---------------------------------------
        def press_button(name):
            x, y, w, h = q()[name]
            dbg.click(x + w // 2, y + h // 2)
            dbg.settle()

        press_button("power")
        ok = poll(lambda: overlays()["leave"] and not q()["open"], 3)
        res.check("Power opens the Leave page and closes the card", bool(ok), f"leave {overlays()['leave']}")
        dbg.key("0x1b")
        poll(lambda: not overlays()["leave"], 3)
        open_card()
        press_button("settings")
        win = dbg.wait_window("System Settings")
        res.check("Settings opens System Settings and closes the card", bool(win) and not q()["open"],
                  f"window {bool(win)}, card {q()['open']}")
        dbg.close_window("System Settings")
        open_card()

        # --- the slider ---------------------------------------------------
        s = q()["sliders"][0]
        if s["shown"] and s["w"]:
            dbg.click(s["x"] + s["w"] // 4, s["y"] + s["h"] // 2)
            want = s["min"] + (s["max"] - s["min"]) // 4
            ok = poll(lambda: abs(int((cfg("system.volume").split("=")[-1] or "-1").split()[0]) - want) <= 2, 3)
            res.check("a click a quarter along the volume slider sets system.volume to a quarter",
                      bool(ok), f"system.volume {cfg('system.volume')!r}, wanted ~{want}")
        else:
            res.skip("the volume slider", "no sound device in this guest")

        # --- the keyboard layout tile ------------------------------------
        dbg.send("sh config set system.keyboard.layouts us,fi")
        poll(lambda: not tile("layout")["disabled"], 5)
        before = cfg("system.keyboard.layout")
        click_tile("layout")
        after = poll(lambda: (lambda v: v if v != before else None)(cfg("system.keyboard.layout")), 3)
        res.check("the Keyboard tile switches to the next layout", bool(after), f"{before!r} -> {after!r}")

        # --- Back is in the page's header, not on its first row -----------
        def page_back(name, first_row_top):
            click_tile(name, chevron=True)
            st = poll(lambda: (lambda s: s if s["page"] == name else None)(q()), 3) or q()
            b = st["back"]
            top = first_row_top() if st["page"] == name else None
            res.check(f"the {name} page's Back sits above its first row",
                      top is not None and b[2] > 0 and b[1] + b[2] <= top,
                      f"page {st['page']!r}, back y {b[1]}..{b[1] + b[2]}, first row at {top}")
            dbg.click(b[0] + b[2] // 2, b[1] + b[2] // 2)
            poll(lambda: (lambda s: s if s["open"] and not s["page"] else None)(q()), 3)

        page_back("layout", lambda: dbg.json("gui layout --json")["rows"][0]["top"])
        # The remote tile's chevron is a page only while a session is live;
        # otherwise it opens Settings' Remote Desktop page and closes the card.
        if dbg.json("gui remote --json")["sessions"] > 0:
            page_back("remote", lambda: dbg.json("gui remote --json")["list_y"])
        else:
            res.skip("the remote page's Back", "no live remote session (its chevron opens Settings)")
        dbg.send("sh config set system.keyboard.layouts us")
        dbg.send("sh config set system.keyboard.layout us")

        # --- a page, Back, and out --------------------------------------
        click_tile("network", chevron=True)
        st = poll(lambda: (lambda s: s if s["page"] == "network" else None)(q()), 3) or q()
        res.check("the network chevron shows the network flyout as a page, with Back",
                  st["page"] == "network" and overlays()["network"] and st["back"][2] > 0, f"quick: {st['page']!r}")
        b = st["back"]
        dbg.click(b[0] + b[2] // 2, b[1] + b[2] // 2)
        st = poll(lambda: (lambda s: s if s["open"] and not s["page"] and s["w"] else None)(q()), 3) or q()
        res.check("Back returns to the tiles", st["open"] and not st["page"] and not overlays()["network"],
                  f"quick: page {st['page']!r}, network {overlays()['network']}")
        s = q()["sliders"][0]
        if s["shown"] and s["w"]:
            c = s["chevron"]
            dbg.click(c[0] + c[2] // 2, c[1] + c[2] // 2)
            poll(lambda: q()["page"] == "volume", 3)
        else:
            click_tile("network", chevron=True)
            poll(lambda: q()["page"], 3)
        dbg.click(200, 200)
        dbg.settle()
        st = q()
        res.check("a click outside closes the page and Quick Settings with it",
                  not st["open"] and not overlays()["volume"] and not overlays()["network"], f"quick: {st['open']}")

        # --- every capsule, one by one ----------------------------------------
        st = open_card()

        def frames(name, at, prefix):
            st = q()
            rest_png, hover_png = dbg.hover_frames(qmp, tmp, rest_at=(st["x"] + 4, st["y"] + st["h"] - 4),
                                                   hover_at=at, prefix=prefix)
            return Image.open(rest_png).convert("RGB"), Image.open(hover_png).convert("RGB")

        # One layout: the keyboard capsule's body is disabled -- settled first, so
        # each tile read below is the one hovered.
        dbg.send("sh config set system.keyboard.layouts us")
        poll(lambda: tile("layout")["disabled"], 30)
        for name in [t["name"] for t in q()["tiles"]]:
            t = tile(name)
            mid = t["y"] + t["h"] // 2
            body = (t["x"] + t["w"] // 2, t["y"] + t["h"] // 4)
            a, b = frames(name, (t["x"] + t["w"] // 3, mid), f"body_{name}")
            # A disabled body is inert, and must not light up as if it would act.
            ok = (a.getpixel(body) != b.getpixel(body)) != bool(t["disabled"])
            if t["cw"]:
                chev = (t["cx"] + t["cw"] // 4, t["y"] + t["h"] // 4)
                ok = ok and a.getpixel(chev) == b.getpixel(chev)
            res.check(f"{name}: pointing at the body " + ("does not wash it (disabled)" if t["disabled"] else "washes it")
                      + (", not its chevron" if t["cw"] else ""),
                      ok, f"body {a.getpixel(body)} -> {b.getpixel(body)}")
            if t["cw"]:
                a, b = frames(name, (t["cx"] + t["cw"] // 2, mid), f"chev_{name}")
                res.check(f"{name}: pointing at the chevron washes it, not the body",
                          a.getpixel(chev) != b.getpixel(chev) and a.getpixel(body) == b.getpixel(body),
                          f"chevron {a.getpixel(chev)} -> {b.getpixel(chev)}, body {a.getpixel(body)} -> {b.getpixel(body)}")

        # Network: the body takes the adapter down and up, and the capsule says so.
        if tile("network")["on"] and not tile("network")["disabled"]:
            click_tile("network")
            off = poll(lambda: (lambda t: t if not t["on"] and t["status"] == "Off" else None)(tile("network")), 30)
            res.check("network: the body takes the adapter down -- off, status Off", bool(off), str(tile("network")))
            qmp.screenshot(os.path.join(tmp, "net_off.png"))
            t = tile("network")
            px = Image.open(os.path.join(tmp, "net_off.png")).convert("RGB").getpixel((t["x"] + t["w"] // 2, t["y"] + 3))
            res.check("...and is no longer drawn in the accent", not near(px, (0x46, 0x6E, 0xA0)), f"pixel {px}")
            click_tile("network")
            on = poll(lambda: (lambda t: t if t["on"] and t["status"].count(".") == 3 else None)(tile("network")), 40)
            res.check("...and up again: on, its address as the status", bool(on), str(tile("network")))
            # Two clicks inside one request's flight: the second is kept and sent
            # when the first settles -- the adapter ends up, not left down.
            t = tile("network")
            dbg.click(t["x"] + t["w"] // 2, t["y"] + t["h"] // 2, settle=False)
            dbg.click(t["x"] + t["w"] // 2, t["y"] + t["h"] // 2, settle=False)
            dbg.settle()
            on = poll(lambda: (lambda n: n if not n["admin_down"] and n["ip"] != "none" else None)(
                dbg.json("gui network --json")), 40)
            res.check("...and two quick clicks leave it up: the second is queued, not dropped",
                      bool(on) and tile("network")["on"], str(dbg.json("gui network --json").get("admin_down")))
        else:
            res.skip("the network capsule's switch", "no connected adapter in this guest")

        # Keyboard: one layout greys the switch but not its list; two switch.
        dbg.send("sh config set system.keyboard.layouts us")
        dbg.send("sh config set system.keyboard.layout us")
        poll(lambda: tile("layout")["disabled"], 5)
        before = cfg("system.keyboard.layout")
        click_tile("layout")
        dbg.settle()
        res.check("keyboard: with one layout the body changes nothing",
                  tile("layout")["disabled"] and cfg("system.keyboard.layout") == before, cfg("system.keyboard.layout"))
        click_tile("layout", chevron=True)
        ok = poll(lambda: q()["page"] == "layout", 3)
        res.check("...but its chevron still opens the list", bool(ok), q()["page"])
        b = q()["back"]
        dbg.click(b[0] + b[2] // 2, b[1] + b[2] // 2)
        poll(lambda: q()["open"] and not q()["page"], 3)
        dbg.send("sh config set system.keyboard.layouts us,fi")
        two = poll(lambda: not tile("layout")["disabled"], 30)
        res.check("keyboard: a second layout enables the body", bool(two), str(tile("layout")))
        first = tile("layout")["status"]
        click_tile("layout")
        changed = poll(lambda: (lambda t: t if t["status"] != first else None)(tile("layout")), 5)
        res.check("keyboard: with two, the body switches and the status names the new one",
                  bool(changed) and "fi" in cfg("system.keyboard.layout"),
                  f"{first!r} -> {tile('layout')['status']!r}, layout {cfg('system.keyboard.layout')!r}")
        dbg.send(f"sh config set system.keyboard.layouts {layouts_were}")
        dbg.send(f"sh config set system.keyboard.layout {layout_was}")
        dbg.settle()

        # Remote desktop with no one connected: body and chevron both open its Settings page.
        if dbg.json("gui remote --json")["sessions"] == 0:
            for part in (False, True):
                res.check("remote desktop: status Not in use", tile("remote")["status"] == "Not in use",
                          tile("remote")["status"])
                click_tile("remote", chevron=part)
                win = dbg.wait_window("System Settings", timeout=30)
                res.check(f"remote desktop: the {'chevron' if part else 'body'} opens Settings and closes the card",
                          bool(win) and not q()["open"], f"window {bool(win)}, card {q()['open']}")
                dbg.close_window("System Settings")
                open_card()
        else:
            res.skip("the remote capsule's Settings page", "a remote session is live")

        # Screen keyboard: the status follows the overlay.
        click_tile("osk")
        ok = poll(lambda: overlays()["osk"] and tile("osk")["status"] == "On" and tile("osk")["on"], 3)
        res.check("screen keyboard: on, status On", bool(ok), str(tile("osk")))
        click_tile("osk")
        ok = poll(lambda: not overlays()["osk"] and tile("osk")["status"] == "Off", 3)
        res.check("screen keyboard: off again, status Off", bool(ok), str(tile("osk")))

        # --- editing the toggles: the pencil's page --------------------------
        def rc(r):
            return r[0] + r[2] // 2, r[1] + r[3] // 2

        def order():
            return q()["order"]

        dbg.send("sh config unset desktop.tray.quick.tiles")
        poll(lambda: order() == ["network", "layout", "remote", "osk", "transparency"], 10)
        if q()["open"]:   # left open by the section above: a click on the button would close it
            dbg.click(300, 300)
            poll(lambda: not q()["open"], 3)
        st = open_card()
        dbg.click(*rc(st["edit"]))
        st = poll(lambda: (lambda s: s if s["editing"] else None)(q()), 3) or q()
        res.check("the pencil opens the edit page, a row per toggle",
                  st["editing"] and all(r["row"][2] for r in st["editor"]["rows"]), str(st.get("editing")))
        # A switch hides a toggle: the setting says so, and the card loses it.
        dbg.click(*rc(st["editor"]["rows"][4]["switch"]))
        ok = poll(lambda: "-transparency" in (dbg.send("sh config get desktop.tray.quick.tiles") or ""), 10)
        res.check("a row's switch hides its toggle, as the setting", bool(ok),
                  dbg.send("sh config get desktop.tray.quick.tiles"))
        # A drag carries a row by slots, through many held motions.
        rows = q()["editor"]["rows"]
        r2, r0 = rows[2]["row"], rows[0]["row"]
        dbg.send(f"gui drag {r2[0] + 30} {r2[1] + r2[3] // 2} {r0[0] + 30} {r0[1] + 4} 40")
        dbg.settle()
        res.check("dragging Remote desktop to the top puts it first",
                  order()[:3] == ["remote", "network", "layout"], str(order()))
        ok = poll(lambda: (dbg.send("sh config get desktop.tray.quick.tiles") or "").strip()
                  .endswith("remote,network,layout,osk,-transparency"), 10)
        res.check("...written on the release", bool(ok), dbg.send("sh config get desktop.tray.quick.tiles"))
        # The keyboard: the selection is the dragged row; Alt+Down moves it, Space hides it.
        dbg.key("0xf781", mods="alt")
        poll(lambda: order()[:2] == ["network", "remote"], 3)
        res.check("Alt+Down moves the selected row one down", order()[:2] == ["network", "remote"], str(order()))
        dbg.key("0x20")
        poll(lambda: "-remote" in order(), 3)
        res.check("Space hides the selected row's toggle", "-remote" in order(), str(order()))
        # Fast: two moves and a toggle before any write has landed -- none lost.
        dbg.key("0xf781", mods="alt", settle=False)
        dbg.key("0xf781", mods="alt", settle=False)
        dbg.key("0x20", settle=False)
        want = ["network", "layout", "osk", "remote", "-transparency"]
        ok = poll(lambda: order() == want and (dbg.send("sh config get desktop.tray.quick.tiles") or "")
                  .strip().endswith(",".join(want)), 10)
        res.check("three quick edits all land, in the card and the setting", bool(ok),
                  f"{order()} {dbg.send('sh config get desktop.tray.quick.tiles')!r}")
        # Smooth: with the REAL pointer, the held row is drawn where the pointer
        # holds it, between slots -- not snapped to one -- and once dropped,
        # every row settles exactly in its slot.
        ed = q()["editor"]
        r4, r1 = ed["rows"][4]["row"], ed["rows"][1]["row"]
        px, py0 = r4[0] + 60, r4[1] + r4[3] // 2
        off = py0 - r4[1]
        dbg.warp_cursor(qmp, px, py0)
        qmp.mouse_down()
        dbg.settle()
        mid_y = r1[1] + r1[3] + r1[3] // 3   # a third of the way into row 2: between slots
        dbg.warp_cursor(qmp, px, mid_y, settle=False)
        dbg.settle()
        ed = q()["editor"]
        held = ed["held"]
        drawn = ed["rows"][held]["drawn"] if held >= 0 else None
        slots = [r["row"][1] for r in ed["rows"]]
        res.check("mid-drag the held row is drawn where the pointer holds it, between slots",
                  held >= 0 and drawn is not None and abs(drawn - (mid_y - off)) <= 2 and drawn not in slots,
                  f"held {held}, drawn {drawn}, pointer-offset {mid_y - off}, slots {slots}")
        qmp.mouse_up()
        dbg.settle()
        ed = q()["editor"]
        res.check("...and dropped, every row settles exactly in its slot, nothing held",
                  ed["held"] == -1 and [r["drawn"] for r in ed["rows"]] == [r["row"][1] for r in ed["rows"]],
                  f"held {ed['held']}, drawn {[r['drawn'] for r in ed['rows']]}")
        # Animations off: a move snaps -- every row in its slot at once.
        res.check("the rows slide while animations are on", q()["editor"]["slide_ms"] > 0,
                  str(q()["editor"]["slide_ms"]))
        dbg.send("sh config set desktop.animations off")
        off = poll(lambda: q()["editor"]["slide_ms"] == 0, 10)   # the WM's own answer, not the file's
        before = order()
        dbg.key("0xf780", mods="alt", settle=False)   # Alt+Up
        moved = poll(lambda: order() != before, 3)    # the key landed: the order moved
        ed = q()["editor"]
        res.check("with animations off a move snaps: every row in its slot at once",
                  bool(off) and bool(moved) and [r["drawn"] for r in ed["rows"]] == [r["row"][1] for r in ed["rows"]],
                  f"drawn {[r['drawn'] for r in ed['rows']]}")
        dbg.send("sh config unset desktop.animations")
        dbg.settle()
        # Put the order back as the next checks expect it.
        want = ["network", "layout", "osk", "remote", "-transparency"]
        dbg.send("sh config set desktop.tray.quick.tiles " + ",".join(want))
        poll(lambda: order() == want, 10)

        # Back: the card shows the shown ones, in that order.
        dbg.click(*rc(q()["editor"]["back"] + [q()["editor"]["back"][2]]))
        st = poll(lambda: (lambda s: s if not s["editing"] and s["open"] else None)(q()), 3) or q()
        shown = sorted((t for t in st["tiles"] if t["w"]), key=lambda t: (t["y"], t["x"]))
        res.check("Back shows the card with only the shown toggles, in the person's order",
                  [t["name"] for t in shown] == ["network", "layout", "osk", "remote"]
                  and all(t["hidden"] for t in st["tiles"] if t["name"] == "transparency"),
                  str([t["name"] for t in shown]))
        # Reset to default: everything back.
        dbg.click(*rc(q()["edit"]))
        poll(lambda: q()["editing"], 3)
        dbg.click(*rc(q()["editor"]["reset"]))
        ok = poll(lambda: order() == ["network", "layout", "remote", "osk", "transparency"]
                  and not (dbg.send("sh config get desktop.tray.quick.tiles") or "").strip().split("=")[-1].strip(), 10)
        res.check("Reset to default restores the order and empties the setting", bool(ok),
                  f"{order()} {dbg.send('sh config get desktop.tray.quick.tiles')!r}")
        dbg.key("0x1b")
        poll(lambda: not q()["editing"], 3)
        dbg.click(300, 300)
        dbg.settle()

        # --- System Settings' Tray page: the switch, not the raw tile list ---
        # The pencil edits desktop.tray.quick.tiles; Hidden=1 keeps its text
        # off the page. Read from the app's own `control` lines.
        import re
        dbg.logs()   # drop what came before
        dbg.send("gui spawn /bin/wm/system/settings desktop.tray.quick")
        dbg.wait_window("System Settings")
        seen = []

        def page_controls():
            seen.extend(dbg.logs())
            names = [m.group(1) for m in (re.search(r"settings: control \d+ (\S+)", l) for l in seen) if m]
            return names if "desktop.tray.quick" in names else None
        names = poll(page_controls, 10) or page_controls() or []
        res.check("Settings' Tray page has the Quick Settings switch but not the hidden tile list",
                  "desktop.tray.quick" in names and "desktop.tray.quick.tiles" not in names, str(names))
        dbg.close_window("System Settings")
        dbg.send("sh config unset desktop.tray.quick.tiles")

        # --- the toasts step aside for an open card ---------------------
        # Three toasts: a stack taller than Quick Settings, so its top card
        # shows ABOVE the docked card -- where "not drawn" is visible.
        dbg.click(300, 300)
        dbg.settle()
        for k in (1, 2, 3):
            dbg.send(f'sh notify -a Shell "Toast {k} under a card" "it waits"')
        n = poll(lambda: (lambda n: n if n.get("title") == "Toast 3 under a card" else None)(dbg.state().get("notice") or {}), 5) or {}
        rx, ry, rw, rh = n.get("rect", [0, 0, 0, 0])
        st = open_card() if rw else None
        spot = (rx + rw // 2, ry + rh // 8)   # the top card, past the shadow
        if st and spot[1] < st["y"]:
            dbg.click(300, 300)   # closed again, for the frame with the toasts shown
            poll(lambda: not q()["open"], 3)
            png = os.path.join(tmp, "toast_shown.png")
            qmp.screenshot(png)
            shown = Image.open(png).convert("RGB").getpixel(spot)
            open_card()
            nt = dbg.state().get("notice") or {}
            png = os.path.join(tmp, "toast_covered.png")
            qmp.screenshot(png)
            hidden = Image.open(png).convert("RGB").getpixel(spot)
            res.check("an open tray card puts the toasts aside -- not drawn above the card either",
                      nt.get("covered") and hidden != shown, f"covered {nt.get('covered')}, {shown} -> {hidden}")
            time.sleep(14)   # sleep-ok: the toasts' own 12 s must pass while the card is open
            dbg.click(300, 300)
            dbg.settle()
            back = (dbg.state().get("notice") or {}).get("title")
            res.check("...and their time is held: still there when the card closes",
                      back == "Toast 3 under a card" and not (dbg.state().get("notice") or {}).get("covered"),
                      f"notice {back!r}")
        else:
            res.skip("the toasts stepping aside", f"the stack ({n.get('rect')}) does not rise above the card ({st and st['y']})")
            if q()["open"]:
                dbg.click(300, 300)
                poll(lambda: not q()["open"], 3)

        st = open_card()
        dbg.key("0x1b")
        dbg.settle()
        res.check("Esc closes the card", not q()["open"], str(q()["open"]))
        dbg.send("sh config unset desktop.transparency")

    return res.finish("quick_test")


if __name__ == "__main__":
    sys.exit(main())
