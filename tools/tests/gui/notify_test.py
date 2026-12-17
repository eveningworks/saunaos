#!/usr/bin/env python3
"""tools/tests/gui/notify_test.py -- notifications (userland/apps/system/toywm/wm_notify.h,
ui/unotify.h, /bin/notify): the card, the answer going back to the
sender, the history in the clock's card, Do Not Disturb, and each app's own setting.

WHAT THIS ASSERTS THAT "A CARD APPEARED" WOULD NOT
-------------------------------------------------
* THE ANSWER REACHES THE SENDER: `notify --wait` prints the label of the
  action clicked on the card -- a card that only looked clickable passes
  every drawing check and fails this.
* DO NOT DISTURB HOLDS, BUT KEEPS: under it a normal notification puts
  up no card yet is in the history; a critical one shows anyway.
* EACH APP'S SETTING: `off` keeps nothing, `quiet` keeps without a card.
* THE CLOCK'S CARD: the clock carries a dot while something arrived
  unseen and opening its card clears it; a row's x removes it; Do not
  disturb's capsule turns it on (the clock's mark becomes the bell-slash)
  and its chevron's menu sets how long -- a click that dismisses it
  only dismisses -- Esc closing the menu before the card; Clear all empties it; a transient notification is never kept.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/notify_test.py
    echo $?

POSITIVE CONTROLS: wm_notify_note() returning "show" under Do Not
Disturb reddens the two DND checks; dropping the WIN_EV_NOTIFY push in
wm_notify_answer() reddens "the sender hears which action"; the open
menu letting a click outside its column through reddens "a click on the
calendar while the menu is open only closes the menu" (the month pages).
"""

RUNNER = {
    "covers": "notifications: card, the answer to the sender, history in the clock's card, Do Not Disturb's capsule and menu, per-app, the clock's mark",
}


import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402

CONF = "/home/user/.config/notify.conf"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "notify_test")
    if os.environ.get("SAUNAOS_REMOTE_HOST"):
        # IT DRIVES THE GUEST'S KERNEL SHELL -- `spawn /bin/tosh -c` for a
        # sender in the background, `write` and `append` for the per-app
        # file -- which a telnet session on bare metal does not have, and
        # a tosh spawned there ends the session when it exits.
        from remote_gui import RemoteUnsupported
        raise RemoteUnsupported("notify_test drives the kernel shell's spawn/write/append; "
                                "`remote.py exec notify ...` checks the CLI on hardware")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    res = Results()

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        dbg.send("sh config unset desktop.notifications.dnd")
        dbg.send(f"sh rm {CONF}")

        def nf():
            return dbg.json("gui notify --json")

        def card():
            return dbg.state().get("notice") or {}

        def titles():
            return [r["title"] for r in nf().get("rows", [])]

        def notify(words):
            # tosh -c, unquoted: the kernel shell's spawn keeps quotes.
            dbg.send(f"sh spawn /bin/tosh -c notify {words}")

        # --- a card, its history row, the badge ------------------------
        notify("-a Backup -i drive Copied Three_files")
        c = poll(lambda: (lambda k: k if k.get("title") == "Copied" else None)(card()), 30) or card()
        res.check("a notification puts up its card", c.get("title") == "Copied", f"notice: {c}")
        st = nf()
        res.check("...is kept in the history, unread", "Copied" in titles() and st.get("unread", 0) >= 1,
                  f"notify: {st}")

        # --- the answer reaches the sender -----------------------------
        dbg.send("sh rm /tmp/answer")
        dbg.send("sh spawn /bin/tosh -c notify -a Backup -A Open,Later -w Pick One > /tmp/answer")
        # Generous: a spawned shell and `notify` under the parallel suite
        # took past 5 s; each poll ends the moment it holds.
        c = poll(lambda: (lambda k: k if k.get("title") == "Pick" else None)(card()), 30) or card()
        btn = next((b for b in c.get("buttons", []) if b["label"] == "Later"), None)
        if btn:
            dbg.click(btn["x"] + btn["w"] // 2, btn["y"] + btn["h"] // 2)
            dbg.settle()
        ans = poll(lambda: "Later" in (dbg.send("sh cat /tmp/answer") or ""), 30)
        res.check("the sender hears which action was clicked (notify --wait prints Later)",
                  bool(btn) and bool(ans), f"button {btn}, answer {dbg.send('sh cat /tmp/answer')!r}")
        res.check("...and an answered notification leaves the history", "Pick" not in titles(), str(titles()))

        # --- Do Not Disturb ----------------------------------------------
        dbg.send("sh config set desktop.notifications.dnd on")
        poll(lambda: nf().get("dnd"), 5)
        dbg.key("0x1b")
        notify("-a Backup Quiet_one")
        poll(lambda: "Quiet_one" in titles(), 5)
        res.check("under Do Not Disturb a normal one shows no card but is kept",
                  card().get("title") != "Quiet_one" and "Quiet_one" in titles(),
                  f"card {card().get('title')!r}, history {titles()}")
        notify("-a Backup -u critical Urgent_one")
        c = poll(lambda: (lambda k: k if k.get("title") == "Urgent_one" else None)(card()), 5) or card()
        res.check("...a critical one shows anyway", c.get("title") == "Urgent_one", f"notice: {c}")
        dbg.send("sh config set desktop.notifications.dnd off")
        poll(lambda: not nf().get("dnd"), 5)

        # THE DESKTOP SEES AN EDIT ONCE ITS WORKER HAS RE-READ THE FILE (it
        # trusts its config cache, as dconf's readers do), and its own
        # writes land behind it: so a test's edit waits for the desktop's
        # writes to finish, then for the refresh that publishes the edit.
        def write_conf(line):
            dbg.settle()   # the desktop's own write of app.<name>=on, done
            before = dbg.json("gui frameio")["refreshes"]
            dbg.send(f"sh write {CONF} {line}")
            poll(lambda: dbg.json("gui frameio")["refreshes"] > before, 10)
            dbg.settle()

        # --- each app's own setting --------------------------------------
        dbg.send("sh config set desktop.notifications.dnd off")
        notify("-a Mailer First")       # writes app.Mailer=on
        poll(lambda: "First" in titles(), 5)
        write_conf("app.Mailer=off")
        notify("-a Mailer Hidden_one")
        notify("-a Logger Marker")      # a later notification to wait on
        poll(lambda: "Marker" in titles(), 5)
        res.check("an app turned off keeps nothing and shows nothing", "Hidden_one" not in titles(), str(titles()))
        write_conf("app.Mailer=quiet")
        notify("-a Mailer Kept_quietly")
        poll(lambda: "Kept_quietly" in titles(), 5)
        res.check("an app set to quiet is kept without a card",
                  "Kept_quietly" in titles() and card().get("title") != "Kept_quietly",
                  f"card {card().get('title')!r}, history {titles()}")
        notify("-a Mailer -t Passing")
        notify("-a Logger Marker2")
        poll(lambda: "Marker2" in titles(), 5)
        res.check("a transient one is never kept", "Passing" not in titles(), str(titles()))

        # --- the clock's card ---------------------------------------------
        st = nf()
        b = st["button"]
        unread = st.get("unread", 0)
        res.check("the clock carries the unread dot", unread > 0 and st.get("mark") == 1,
                  f"unread {unread}, mark {st.get('mark')}")
        dbg.click(b[0] + b[2] // 2, b[1] + b[3] // 2)
        st = poll(lambda: (lambda s: s if s.get("open") else None)(nf()), 3) or nf()
        res.check("the clock opens the history and clears the dot",
                  st.get("open") and st.get("unread") == 0 and st.get("mark") == 0 and st.get("rows"),
                  f"unread before {unread}, notify: {st.get('open')} {st.get('unread')} mark {st.get('mark')}")
        rows = [r for r in st.get("rows", []) if r["w"]]
        if rows:
            r0 = rows[0]
            n0 = len(st["rows"])
            # Hover first: the x is drawn and hit on the hovered row.
            cx, cy, cs = r0["close"]
            dbg.warp_cursor(qmp, r0["x"] + r0["w"] // 2, r0["y"] + r0["h"] // 2)
            dbg.settle()
            dbg.click(cx + cs // 2, cy + cs // 2)
            after = poll(lambda: (lambda s: s if len(s.get("rows", [])) == n0 - 1 else None)(nf()), 3) or nf()
            res.check("a row's x removes it", len(after.get("rows", [])) == n0 - 1
                      and r0["title"] not in [x["title"] for x in after.get("rows", [])],
                      f"{n0} rows -> {len(after.get('rows', []))}")
        sw = nf()["switch"]
        dbg.click(sw[0] + sw[2] // 2, sw[1] + sw[3] // 2)
        on = poll(lambda: nf().get("dnd") and "on" in (dbg.send("sh config get desktop.notifications.dnd") or ""), 3)
        res.check("the capsule turns Do Not Disturb on, as the setting", bool(on),
                  dbg.send("sh config get desktop.notifications.dnd"))
        res.check("...and the clock's mark is the bell-slash", nf().get("mark") == 2, str(nf().get("mark")))
        dbg.click(sw[0] + sw[2] // 2, sw[1] + sw[3] // 2)
        poll(lambda: not nf().get("dnd"), 3)

        # The chevron: the durations menu; a pick turns it on for that long.
        ch = nf()["chevron"]
        dbg.click(ch[0] + ch[2] // 2, ch[1] + ch[3] // 2)
        m = poll(lambda: (lambda s: s["menu"] if s["menu"][2] else None)(nf()), 3)
        res.check("the chevron opens the durations menu", bool(m), str(nf().get("menu")))
        if m:
            dbg.click(m[0] + m[2] // 2, m[1] + m[3] + m[3] // 2)   # its second row: For 4 hours
            ok = poll(lambda: nf().get("dnd") and "4h" in (dbg.send("sh config get desktop.notifications.dnd_for") or ""), 5)
            res.check("...For 4 hours turns it on for four hours", bool(ok),
                      dbg.send("sh config get desktop.notifications.dnd_for"))
            res.check("...and the menu closes", not nf()["menu"][2] and nf().get("open"), str(nf().get("menu")))
        # A click that dismisses the menu only dismisses: on the calendar's
        # `>` it must not also page the month.
        dbg.click(ch[0] + ch[2] // 2, ch[1] + ch[3] // 2)
        poll(lambda: nf()["menu"][2], 3)
        cal = dbg.json("gui calendar --json")
        month = cal["view"]["month"]
        nx = cal["next"]
        dbg.click(nx["cx"], nx["cy"])
        dbg.settle()
        after = dbg.json("gui calendar --json")["view"]["month"]
        res.check("a click on the calendar while the menu is open only closes the menu",
                  not nf()["menu"][2] and after == month and nf().get("open"),
                  f"menu {nf()['menu']}, month {month} -> {after}")
        dbg.click(ch[0] + ch[2] // 2, ch[1] + ch[3] // 2)
        reopened = poll(lambda: nf()["menu"][2], 3)
        dbg.key("0x1b")
        st = poll(lambda: (lambda s: s if not s["menu"][2] and s.get("open") else None)(nf()), 3) or nf()
        res.check("Esc closes the menu first, and the card stays",
                  bool(reopened) and not st["menu"][2] and st.get("open"),
                  f"reopened {bool(reopened)}, menu {st['menu']}, open {st.get('open')}")
        clr = nf()["clear"]
        dbg.click(clr[0] + clr[2] // 2, clr[1] + clr[3] // 2)
        res.check("Clear all empties the history", poll(lambda: not nf().get("rows"), 3), str(titles()))
        dbg.key("0x1b")
        res.check("...and a second Esc closes the card", poll(lambda: not nf().get("open"), 3), str(nf().get("open")))
        dbg.send("sh config unset desktop.notifications.dnd")
        dbg.send("sh config unset desktop.notifications.dnd_for")

        # --- Settings > Desktop > Notifications: each app's choice ---------
        # DND going off makes the desktop rewrite notify.conf (dnd_until=0)
        # on its worker, reading the file first: written over before that
        # lands, the rewrite drops the lines below.
        poll(lambda: "dnd_until=0" in (dbg.send(f"sh cat {CONF}") or ""), 5)
        # A known list: Backup first, then Mailer.
        dbg.send(f"sh write {CONF} app.Backup=on")
        dbg.send(f"sh append {CONF} app.Mailer=quiet")
        win = dbg.spawn("/bin/wm/system/settings desktop.notifications.dnd", "System Settings")
        w = poll(lambda: (lambda d: d if d.get("nf_mode") else None)(dbg.widgets("System Settings")), 10) or {}
        lst, mode = w.get("nf_apps"), w.get("nf_mode")
        res.check("Settings lists the apps that have notified, with a choice for the one picked",
                  bool(win) and bool(lst) and bool(mode), f"widgets {sorted(w)[:12]}")
        if lst and mode:
            r = lst["screen"]   # its first row: Backup
            dbg.click(r["x"] + 20, r["y"] + 10)
            dbg.settle()
            m = mode["screen"]
            dbg.click(m["x"] + mode["w"] - 10, m["y"] + mode["h"] // 2)   # the last segment, Off
            dbg.settle()
            line = poll(lambda: "app.Backup=off" in (dbg.send(f"sh cat {CONF}") or ""), 5)
            res.check("...and choosing Off writes it for that app at once", bool(line),
                      dbg.send(f"sh cat {CONF}"))
        dbg.send(f"sh rm {CONF}")

    return res.finish("notify_test")


if __name__ == "__main__":
    sys.exit(main())
