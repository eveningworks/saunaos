#!/usr/bin/env python3
"""tools/tests/gui/dialog_buttons_test.py -- a dialog's row of only buttons is centred, by pixels, and Esc is its Cancel.

    python3 tools/lib/vm.py start        # or --disk a copy
    python3 tools/tests/gui/dialog_buttons_test.py

The rule is docs/gui-guidelines.md's "A DIALOG'S BUTTON ROW IS CENTRED". Ten dialogs built their row with a
stretching label in front of the buttons, which pushes them to the right edge (2026-12-30). This opens
Settings' Add account, password, Change date and time, Add a layout and Rename this computer, the name
prompt (Hex Viewer's Go to offset) and w16's missing-DLL window. The other three are checked where a test
already brings them up: users_page_test.py (Remove account), dos16_window_test.py (the shortcut sheet) and
screentrial_test.py (the countdown).

MEASURED ON THE SCREEN, not from the layout: along the row's middle, from the window's left edge to the first
pixel that is not its ground, and from the last one to the right edge. The layout log only says how high the
row is. A row that is drawn elsewhere, or not at all, fails.

Then each is opened again and Esc sent to it, which is uapp_window_desc.cancel_button's
(tools/hostchecks/uitest/default_button_uitest.c has the rule, tools/checks/check_dialog_esc.py that every
dialog has an answer).

POSITIVE CONTROL: put `UUI_FILL_W` back for `UUI_CENTER` on set_clock.c's CD_BTN_ROW: its line goes red.
Take `.cancel_button` out of set_users.c's Add account: its "Esc closes it" does.
"""

RUNNER = {"name": "dlgbuttons", "covers": "a dialog's button row is centred and Esc cancels it: Settings', the name prompt, w16's"}

import argparse
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, poll  # noqa: E402
from pixel_probe import row_centred, row_gaps  # noqa: E402
from PIL import Image  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

SETTINGS = "System Settings"


def buttons(dbg, prefix, names, have):
    """The named buttons' (x, y, w, h) in their dialog, from its layout log; None until all are there."""
    for ln in dbg.logs(f"{prefix}: layout", clear=True):
        m = re.search(r"layout ([\w.-]+) (-?\d+) (-?\d+) (\d+) (\d+)", ln)
        if m:
            have[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
    return [have[n] for n in names] if all(n in have for n in names) else None


def dialog(dbg, qmp, res, tmp, title, prefix, names, cancel, opener, popup=None):
    """Open one with `opener`, measure its row, close it with its button `cancel`; again, and close it with Esc --
    after an Esc that is its drop-down `popup`'s, and closes the list alone."""
    dbg.logs(f"{prefix}: layout", clear=True)
    opener()
    have = {}
    win = dbg.wait_window(title, 15)
    row = win and poll(lambda: buttons(dbg, prefix, names, have), 8, 0.2)
    if not res.check(f"'{title}' opens with its buttons", bool(row),
                     f"windows {[w['title'] for w in dbg.windows()]}, controls {sorted(have)}"):
        return
    dbg.window_settled(title)
    c = dbg.window(title)["content"]
    png = os.path.join(tmp, re.sub(r"\W+", "_", title) + ".png")
    qmp.screenshot(png)
    im = Image.open(png).convert("RGB")
    # A THIRD of the way down: clear of the rounded corners.
    got = row_gaps(im, c, c["y"] + row[0][1] + row[0][3] // 3)
    res.check(f"'{title}': as much room left of its buttons as right", row_centred(got),
              f"left and right {got}")
    print(f"        {title}: {got} in {c['w']} px, {png}")
    x, y, w, h = have[cancel]
    dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2)
    if not res.check(f"'{title}': Cancel closes it", dbg.wait_gone(title)):
        return
    dbg.settle()
    opener()
    if res.check(f"'{title}' opens again", bool(dbg.wait_window(title, 15))):
        dbg.window_settled(title)
        if popup:
            c = dbg.window(title)["content"]
            x, y, w, h = have[popup]
            dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2)
            dbg.key("0x1b")
            res.check(f"'{title}': with {popup}'s list open, Esc closes only the list", dbg.window(title) is not None)
        dbg.key("0x1b")
        if not res.check(f"'{title}': Esc closes it", dbg.wait_gone(title)):
            dbg.close_window(title)


def settings(dbg, page, widget):
    """Settings open on `page`, and `widget`'s name once it is laid out there (the first of several)."""
    if dbg.window(SETTINGS):
        dbg.close_window(SETTINGS)
    dbg.send(f"gui spawn /bin/wm/system/settings {page}")
    dbg.wait_window(SETTINGS)
    return poll(lambda: next((n for n in widget if n in dbg.widgets(SETTINGS)), None), 15, 0.3)


def dialogs(dbg, qmp, res, tmp):
    for page, widget, title, prefix, names in (
            ("login.autologin", ("users_add",), "Add account", "settings.users", ("users_add_ok", "users_add_cancel")),
            ("login.autologin", ("users_set", "users_change"), None, "settings.users", ("users_ok", "users_cancel")),
            ("system.timezone", ("clock_change",), "Change date and time", "settings.clock", ("clock_cancel", "clock_set")),
            ("system.keyboard.layouts", ("kb_add",), "Add a layout", "settings.kblayout", ("kp_cancel", "kp_add")),
            ("--find Information", ("si_rename",), "Rename this computer", "settings.rename", ("rename_cancel", "rename_ok"))):
        got = settings(dbg, page, widget)
        if not got:
            res.check(f"Settings' {page} page has {widget[0]}", False, f"{sorted(dbg.widgets(SETTINGS))[:60]}")
            continue
        if title is None:
            title = "Set password" if got == "users_set" else "Change password"
        dialog(dbg, qmp, res, tmp, title, prefix, names, next(n for n in names if "cancel" in n),
               lambda: dbg.click(*dbg.widget_center(got, SETTINGS)), "clock_month" if got == "clock_change" else None)
    dbg.close_window(SETTINGS)

    dbg.spawn("/bin/wm/apps/hexview /bin/ls")
    hexwin = poll(lambda: next((w["title"] for w in dbg.windows() if "Hex" in w["title"]), None), 15, 0.3)
    if res.check("Hex Viewer opens", bool(hexwin), f"{[w['title'] for w in dbg.windows()]}"):
        dbg.settle()
        dialog(dbg, qmp, res, tmp, "Go to offset", "nameask", ("nameask_cancel", "nameask_ok"), "nameask_cancel",
               lambda: dbg.key("0x07", mods="ctrl"))
        dbg.close_window(hexwin)

    dialog(dbg, qmp, res, tmp, "Runtime test needs a file", "needdll", ("needdll_choose", "needdll_cancel"), "needdll_cancel",
           lambda: dbg.send("gui spawn /bin/w16 /usr/share/w16/needsvb.exe"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", help="keep the screenshots here")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "dialog_buttons_test")
    tmp = args.tmp or tempfile.mkdtemp(prefix="dlgbuttons.")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()

    # Change... is greyed while network time is on: off for the run, and back whatever happens.
    ntp = "on" if (dbg.send("sh config get system.ntp") or "").split()[:1] == ["on"] else "off"
    dbg.send("sh config set system.ntp off")
    try:
        dialogs(dbg, qmp, res, tmp)
    finally:
        dbg.send(f"sh config set system.ntp {ntp}")
    return res.finish("dialog_buttons_test")


if __name__ == "__main__":
    sys.exit(main())
