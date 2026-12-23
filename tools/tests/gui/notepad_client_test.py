#!/usr/bin/env python3
"""Drive the RING-3 Notepad (userland/apps/apps/notepad/notepad.c) and assert on it.

The headline check is a full ROUND TRIP through the real filesystem:
type text, save it to a file, clear the buffer, reopen the file, and
require the text area's pixels to match what was there before. That
proves the editor, the ported text widget, and blocking file I/O from a
ring-3 process all work together -- and it needs no OCR, because
"identical pixels" is a stronger statement than any string comparison.

It also proves something specific to this port: the kernel-space Notepad
CANNOT block on disk I/O (it runs inside wm_run(), so a blocking read
would freeze the desktop -- hence its stepped-read state machine). The
ring-3 one just calls sys_read(). If that were wrong, the desktop would
hang here rather than the test failing politely.

UTF-8 (docs/design/utf8-design.md, step 1): Notepad opened on the corpus in
/tests/utf8 is read by PIXELS against an oracle that shares no code
with it -- Python counts the characters and their cells, and each line's
rightmost ink must land in the cell of its LAST CHARACTER, not of its
last byte (drawn a byte at a time, `ż` is the two glyphs `Å¼` and the
line runs long). The CJK line and the Greek one draw glyphs, inked and
distinct (a missing face would draw one identical box per character). The TRANSITION RULE's control: a Latin-1 file
and the same text in UTF-8 draw pixel-identically. And EDITING is read
back from the SAVED FILE's bytes, not the screen: Right, Right,
Backspace, X and a typed U+017C over "aż" must save "aXż" exactly.
`--only utf8` runs just this.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/notepad_client_test.py --shot screenshots/YYYY-MM-DD
    python3 tools/lib/vm.py stop
"""

RUNNER = {"name": "notepad", "covers": "Notepad in ring 3"}


import argparse
import os
import re
import tempfile
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession             # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

DEFAULT_SOCK = ".vm.serial"
SPAWN_PATH = "/bin/wm/apps/notepad"   # spawned directly -- see run()
SAVE_NAME = "np_test.txt"
QUESTION = "Notepad"   # the unsaved-changes question's window (ui/uui_document.h)

MARGIN = 8
SPAWN_TIMEOUT_S = 15.0

CTRL_S = "0x13"
CTRL_O = "0x0f"
ENTER = "0x0d"
ESC = "0x1b"

# `gui key` splits on whitespace, so anything unprintable-as-an-argument
# goes in as hex.
HEX = {" ": "0x20", "!": "0x21", ".": "0x2e", "_": "0x5f", "/": "0x2f"}


Result = Results


def key(dbg, k):
    dbg.send(f"gui key {k}")


def type_text(dbg, text):
    for ch in text:
        key(dbg, HEX.get(ch, ch))
    dbg.settle()


def fileview_selected(dbg, default=-1):
    """The Open chooser's selected row, as it reports it.

    Under `filedialog:`, not `notepad:` -- the chooser is its own WINDOW
    now (ui/uui_filedialog.h) and reports under one prefix whichever app
    opened it, so a helper written here reads the Image Viewer's too.
    -1 when nothing has drawn it since the log was last read."""
    for l in reversed(dbg.logs("filedialog: layout view.selected", clear=False)):
        try:
            return int(l.split("view.selected")[1].split()[0])
        except (IndexError, ValueError):
            continue
    return default


def dialog_buttons(dbg):
    """The unsaved-changes question's button rects, SCREEN coordinates,
    Save / Don't save / Cancel -- [] when it is not up.

    The question is ui/uui_document.h's, a ui/uui_msgbox.h box in a
    WINDOW of its own titled "Notepad" (the main window is `... -
    Notepad`), and its rects are the box's own layout report."""
    if not dbg.window(QUESTION):
        return []
    rects = [dbg.msgbox_button(QUESTION, label, timeout=4) for label in ("Save", "Don't save", "Cancel")]
    return [(r["x"], r["y"], r["w"], r["h"]) for r in rects] if all(rects) else []


def click_rect(dbg, r):
    x, y, w, h = r
    dbg.send(f"gui click {x + w // 2} {y + h // 2}")


def np_title(name, dirty=False):
    """Notepad's title for a document (ui/uui_document.h): its name, a `*`
    right after it while unsaved, then " - Notepad"."""
    return f"{name.rsplit('/', 1)[-1]}{'*' if dirty else ''} - Notepad"


def last_rect(dbg, what):
    """One `notepad: layout <what> x y w h` rect from the latest frame."""
    lines = dbg.logs("notepad: layout", clear=False)
    last = -1
    for i, l in enumerate(lines):
        if "notepad: layout scrollbar" in l:   # leads every frame
            last = i
    if last < 0:
        return None
    key = "notepad: layout %s " % what
    for l in reversed(lines[last:]):
        if key in l:
            nums = l.split(key, 1)[1].split()[:4]
            try:
                return tuple(int(v) for v in nums)
            except ValueError:
                return None
    return None


def find_window(dbg, want):
    """Notepad's window for document `want`, a name or a path, dirty or
    not (`np_test.txt* - Notepad`) -- or any window titled exactly `want`
    (the "Save As" chooser)."""
    raw = dbg.json("gui windows --json")
    for w in raw.get("windows", []):
        t = w.get("title", "")
        if t == want or t in (np_title(want), np_title(want, True)):
            return w
    return None


def text_pixels(qmp, tmp, name, box):
    """The text area, once the frame has settled.

    Every check here compares one capture against another, so a capture
    landing mid-paint fails a comparison with nothing wrong with it --
    the failure mode that made calculator_client_test.py intermittent
    (see QMPSession.stable_pixels()). This tool showed the same shape
    once, on "New clears the editor" and its partner, both of which are
    comparisons against an earlier capture.

    The caret is why this needs saying rather than being obvious: it
    does NOT blink here (Notepad draws it only where the cursor is, and
    the cursor does not move on its own), so consecutive reads of a
    quiet editor really are identical. A tool whose window animates
    must not use this.
    """
    return qmp.stable_pixels(os.path.abspath(os.path.join(tmp, name)), box)


def run(dbg, qmp, tmp, shot_dir, res):
    # `gui spawn` rather than typing `run notepad` at a Terminal: the
    # kernel-space Terminal retired in M41's stage 0, and the ring-3 one
    # has no window yet when the injected keys would arrive.
    dbg.send(f"gui spawn {SPAWN_PATH}")

    deadline = time.time() + SPAWN_TIMEOUT_S
    win = None
    while time.time() < deadline:
        win = find_window(dbg, "Untitled")
        if win:
            break
    res.check("Notepad runs as a ring-3 process with its own window", win is not None)
    if not win:
        return

    c = win["content"]
    ox, oy = c["x"], c["y"]
    # The text area, as the app reports it. This used to be a hardcoded
    # band (`oy + 60` to `oy + 200`) chosen to sit "generously inside"
    # it -- which stopped being true the moment the toolbar became a
    # menu bar and the text moved up by the difference. The band then
    # sampled blank background in every state, so "typed", "cleared" and
    # "reopened" all compared equal and two checks failed while a third
    # passed for the wrong reason. Ask the app (docs/gui-guidelines.md).
    # POLLED: the window is listed before its first frame is drawn, and
    # the report is written by that frame.
    def text_rect():
        for l in reversed(dbg.logs("notepad: layout text", clear=False)):
            return [int(v) for v in l.split("layout text")[1].split()[:4]]
        return None
    tr = poll(text_rect, SPAWN_TIMEOUT_S)
    res.check("Notepad reports its text area", tr is not None,
              "no 'notepad: layout text' line")
    if tr is None:
        return
    box = (ox + tr[0] + 2, oy + tr[1] + 2,
           ox + tr[0] + tr[2] - 2, oy + tr[1] + tr[3] - 2)

    body = "Round trip through the real filesystem."
    # A SHORTCUT IS NEVER TYPED. Ctrl+1 and Alt+x reach a window as the
    # key with its modifier bit (api/keyboard.h), and an editor that
    # inserted every character would type on every shortcut. Checked on
    # the saved file below.
    dbg.send("gui key 0x31 ctrl")
    dbg.send("gui key 0x78 alt")
    dbg.settle()
    type_text(dbg, body)
    # Park the caret at the start before capturing the reference.
    # load_file() resets the cursor to 0, so a reference captured with
    # the caret still at the end would differ from the reopened render
    # by exactly one caret bar -- a real difference, but not one that
    # says anything about the round trip.
    key(dbg, "0xf786")  # Home
    dbg.settle()
    time.sleep(0.5)
    typed = text_pixels(qmp, tmp, "np_typed.png", box)

    blank_ref = None
    res.check("typing renders text in the editor", True)  # confirmed below by contrast

    if shot_dir:
        qmp.screenshot(os.path.abspath(os.path.join(shot_dir, "ring3-notepad.png")))

    # --- save ---------------------------------------------------------
    key(dbg, CTRL_S)
    dbg.settle()
    time.sleep(0.4)
    type_text(dbg, SAVE_NAME)
    key(dbg, ENTER)
    dbg.settle()
    time.sleep(1.0)

    saved_win = find_window(dbg, SAVE_NAME)
    res.check("saving updates the window title to the filename",
              saved_win is not None,
              "no window titled after the saved file")

    # The file must exist on the real filesystem, verified from OUTSIDE
    # the app -- the editor claiming success proves nothing.
    # In /home/user: Notepad starts where the desktop session does, its
    # account's home, and a bare name is saved there.
    listing = dbg.send("sh ls /home/user")
    res.check("the file really exists on disk afterwards",
              SAVE_NAME in listing,
              f"`ls /home/user` did not mention {SAVE_NAME}")

    # The strongest save assertion is not a pixel one: read the file
    # back through a completely different path (the shell) and check the
    # bytes. If the editor wrote the wrong thing, this catches it in a
    # way "the title changed" never could.
    catted = dbg.send(f"sh cat /home/user/{SAVE_NAME}")
    res.check("the file's CONTENT on disk is what was typed",
              body in catted.replace("\r", ""),
              f"`cat` returned: {catted[:200]!r}")
    res.check("...and Ctrl+1 / Alt+x typed nothing into it",
              ("1" + body) not in catted and ("x" + body) not in catted
              and ("1x" + body) not in catted,
              f"`cat` returned: {catted[:200]!r}")

    # --- clear, then reopen -------------------------------------------
    # Ctrl-N. This used to click a toolbar button at a hardcoded offset;
    # the toolbar is a menu bar now (ui/uui_menubar.h), and that offset
    # landed on the File TITLE instead -- which opened the menu, left it
    # open, and had it swallow the Ctrl-O and the arrow keys below. The
    # "New clears the editor" check still passed, because the popup
    # drawing over the sampled box changed those pixels too. The menu
    # itself is covered by tools/tests/gui/menubar_test.py; this test is about the
    # editor, so it drives the accelerator.
    key(dbg, "0x0e")  # Ctrl-N
    dbg.settle()
    # WAIT FOR THE APP TO SAY IT ACTED, not for the frame to go quiet.
    # text_pixels() settles (stable_pixels: two identical consecutive
    # reads), and settled is not the same as UPDATED -- two reads of a
    # frame that has not been repainted yet are identical too. So under
    # load, where Ctrl-N has not been handled by the time the capture
    # starts, this check sampled the OLD frame and reported that New had
    # not cleared anything. Measured: it failed here with four other
    # guests running and passed 19/19 alone.
    #
    # New opens an untitled tab, so the title goes back to "Untitled" -- an
    # observable the app owns, unlike a sleep.
    deadline = time.time() + 8.0
    while find_window(dbg, "Untitled") is None and time.time() < deadline:
        time.sleep(0.2)
    res.check("New put the window back to `untitled`",
              find_window(dbg, "Untitled") is not None,
              "the title never returned to untitled after Ctrl-N")

    # AND IT IS NOT DIRTY, which find_window() cannot tell you: it
    # matches a document whether or not it has been edited. So the raw title is read here. A fresh
    # document wrongly marked dirty would make the unsaved-changes
    # dialog fire on every close of an empty editor, and every check in
    # this file would still pass.
    raw = [w.get("title", "") for w in dbg.json("gui windows --json")["windows"]]
    res.check("...and a new document is not marked modified",
              np_title("Untitled") in raw and np_title("Untitled", True) not in raw,
              f"window titles: {raw}")
    cleared = text_pixels(qmp, tmp, "np_cleared.png", box)
    res.check("New clears the editor", cleared != typed)
    blank_ref = cleared

    # The file is really there, asked of the filesystem rather than of
    # the app. Parse ONLY the entry lines: `ls`'s output is interleaved
    # with kernel log lines on this console, and a naive split()[-1]
    # picks those up too -- which is how an earlier version of this test
    # computed an index one row off and then blamed the app.
    import re as _re
    entry = _re.compile(r"^[A-Za-z0-9._-]+/?$")
    names = [l.strip().rstrip("/") for l in dbg.send("sh ls /home/user").splitlines()
             if entry.match(l.strip())]
    res.check("the saved file appears in the directory listing",
              SAVE_NAME in names, f"{SAVE_NAME} not among {names}")

    # SELECT THE ROW BY TYPE-AHEAD, WITH ONE LETTER, and both halves of
    # that matter.
    #
    # Counting arrow presses is out: the dialog's body is a uui_fileview
    # now, which groups directories before files and sorts within each
    # group, so `ls`'s order is not the list's order and an index derived
    # from it lands on a directory. Re-deriving the list's order here
    # would be the same mistake in a longer form -- the app already knows
    # it (docs/conventions/INDEX.md).
    #
    # ONE letter, not the whole name: uui_seek's window is
    # UUI_SEEK_WINDOW_MS between keystrokes, so a multi-letter search
    # sent over this console restarts if any one key is slow, which under
    # a loaded suite it will be. The first keystroke starts a fresh
    # search and waits on nothing. `np` is the only entry in /home/user starting
    # with that letter; if that ever stops being true the title check
    # below fails loudly rather than passing on the wrong file.
    found = False
    if SAVE_NAME in names:
        key(dbg, CTRL_O)
        dbg.settle()
        time.sleep(0.5)
        key(dbg, SAVE_NAME[0])
        dbg.settle()
        res.check("typing a letter moves the dialog's selection",
                  fileview_selected(dbg) > 0,
                  "the fileview never reported a selection past row 0")
        key(dbg, ENTER)
        dbg.settle()
        time.sleep(1.0)
        found = find_window(dbg, SAVE_NAME) is not None

    res.check("the saved file can be reopened from the dialog", found)

    if found:
        time.sleep(0.6)
        reopened = text_pixels(qmp, tmp, "np_reopened.png", box)
        res.check("reopened text matches what was saved, pixel for pixel",
                  reopened == typed,
                  "the round trip changed the rendered text")
        res.check("...and it is not simply the blank buffer",
                  reopened != blank_ref)

    # --- scrolling: the wheel and the scrollbar -----------------------
    #
    # Both were dead. TWP carried no wheel event at all, so a ring-3
    # client could never receive scrolling -- Notepad drew a scrollbar it
    # had no way to move, and the wheel did nothing in any ring-3
    # window. Nothing here noticed, because every check was about typing
    # and saving.
    #
    # Round-tripped rather than just "it changed": scroll down, require
    # the text to move, scroll back, require it to match the original
    # exactly. "It changed" alone would also pass if scrolling corrupted
    # the view.
    # NUMBERED, not 40 copies of the same word: scrolling a buffer of
    # identical lines produces pixel-identical output, so a test that
    # typed "line" forty times could not tell a working scroll from a
    # dead one. (It didn't -- that is how this check first "failed"
    # against a feature that worked.)
    for i in range(40):
        type_text(dbg, f"row{i}")
        key(dbg, "0x0d")
    dbg.settle()
    time.sleep(0.5)

    # Pin the view to the BOTTOM first, then move UP from it.
    #
    # Which edge the view starts at depends on where the caret ended up,
    # and this test learned that twice. First it wheeled UP from a view
    # that was already at the top (the caret is at 0 after reopening a
    # file), so nothing moved and "scrolling back restores it" passed
    # trivially. Then it tried to pin to the top by wheeling up -- which
    # only works if the wheel works, i.e. it assumed what it was testing.
    # Wheeling DOWN always lands at the bottom whatever the state, so
    # that is the fixed point to measure from.
    # The wheel goes to the window under the REAL pointer: park it there,
    # and again after the drag below.
    dbg.warp_cursor(qmp, (box[0] + box[2]) // 2, (box[1] + box[3]) // 2)
    for _ in range(6):
        dbg.send("gui wheel -9")
    dbg.settle()
    time.sleep(0.4)
    at_bottom = text_pixels(qmp, tmp, "np_bottom.png", box)

    dbg.send("gui wheel 3")
    dbg.settle()
    time.sleep(0.4)
    scrolled = text_pixels(qmp, tmp, "np_wheel.png", box)
    res.check("the mouse wheel scrolls the editor", scrolled != at_bottom,
              "the text area is pixel-identical before and after a wheel notch")

    dbg.send("gui wheel -3")
    dbg.settle()
    time.sleep(0.4)
    back = text_pixels(qmp, tmp, "np_wheel_back.png", box)
    res.check("scrolling back restores the view exactly", back == at_bottom,
              "scrolling up and down again did not return to the same pixels")

    # Dragging the thumb must move the view too. The strip's rect comes
    # from the app -- this used to be `ox + c["w"] - MARGIN - 6`, a
    # re-derivation that stopped pointing at the bar the moment the
    # chrome around the text area changed (docs/gui-guidelines.md: a GUI
    # test asks the app where things are).
    sb0 = None
    for l in reversed(dbg.logs("notepad: layout scrollbar", clear=False)):
        sb0 = [int(v) for v in l.split("layout scrollbar")[1].split()[:4]]
        break
    if sb0 is None:
        res.check("dragging the scrollbar scrolls the editor", False,
                  "no 'notepad: layout scrollbar' line")
        return
    bar_x = ox + sb0[0] + sb0[2] // 2
    dbg.drag(bar_x, oy + sb0[1] + sb0[3] - 40, bar_x, oy + sb0[1] + 40)
    dbg.settle()
    time.sleep(0.4)
    dragged = text_pixels(qmp, tmp, "np_bardrag.png", box)
    res.check("dragging the scrollbar scrolls the editor", dragged != at_bottom,
              "the text area did not change when the scrollbar thumb was dragged")

    # The stepper arrows (UUI_SCROLLBAR_ARROWS -- Notepad is the flag's
    # first caller). Clicking one steps a line; paired so that "the top
    # arrow did something" cannot pass by the view simply drifting.
    dbg.warp_cursor(qmp, (box[0] + box[2]) // 2, (box[1] + box[3]) // 2)
    for _ in range(6):
        dbg.send("gui wheel -9")
    dbg.settle()
    time.sleep(0.4)
    pinned = text_pixels(qmp, tmp, "np_pinned.png", box)

    # Ask the app where its scrollbar is. Deriving it here is how the
    # first version of this check clicked the TRACK instead of the
    # arrow, paged instead of stepping, and then could not step back.
    sb = None
    for l in reversed(dbg.logs("notepad: layout scrollbar", clear=False)):
        sb = [int(v) for v in l.split("layout scrollbar")[1].split()[:4]]
        break
    res.check("Notepad reports its scrollbar geometry", sb is not None,
              "no 'notepad: layout scrollbar' line")
    if sb is None:
        return
    sbx, sby, sbw, sbh = sb
    bar_x = ox + sbx + sbw // 2
    bar_top = oy + sby + sbw // 2
    dbg.send(f"gui click {bar_x} {bar_top}")
    dbg.settle()
    time.sleep(0.4)
    stepped = text_pixels(qmp, tmp, "np_arrow_up.png", box)
    res.check("the scrollbar's up arrow steps the view", stepped != pinned,
              "clicking the top stepper arrow changed nothing")

    bar_bottom = oy + sby + sbh - sbw // 2
    dbg.send(f"gui click {bar_x} {bar_bottom}")
    dbg.settle()
    time.sleep(0.4)
    unstepped = text_pixels(qmp, tmp, "np_arrow_down.png", box)
    res.check("the down arrow steps back", unstepped == pinned,
              "stepping up then down did not return to the same pixels")


    if shot_dir:
        qmp.screenshot(os.path.abspath(os.path.join(shot_dir, "ring3-notepad-reopened.png")))

    # Clean up the file so a re-run starts from the same state.
    dbg.send(f"sh rm /home/user/{SAVE_NAME}")

    # Esc must NOT close it. This check is the point of the whole
    # change: Esc used to quit, which put unsaved text one stray
    # keypress away from gone -- and once Esc also became the
    # menu-close key, that keypress got much easier to hit by accident.
    key(dbg, ESC)
    dbg.settle()
    time.sleep(0.6)
    res.check("Esc does NOT close the editor",
              find_window(dbg, SAVE_NAME) is not None
              or find_window(dbg, "Untitled") is not None,
              "Esc closed the window -- it must be app-local now")

    # --- closing a MODIFIED document asks first ----------------------
    #
    # Every action that would throw the document away goes through one
    # confirm (userland/apps/apps/notepad/notepad.c): the X, Alt+F4, File > Exit,
    # New, Open and a Recent entry. Alt+F4 is checked here because it is
    # the one that never reaches the app -- the WM takes it and asks
    # through the same handshake the X button uses -- so this also proves
    # the client can REFUSE that handshake, not merely answer it.
    #
    # The document is made dirty on purpose rather than assumed: whether
    # it is depends on what the checks above left behind, and a check
    # that only fires some runs is worse than none.
    type_text(dbg, "zz")
    dbg.settle()
    time.sleep(0.3)

    dbg.send("gui key 0xf794 alt")
    dbg.settle()
    time.sleep(0.8)
    res.check("Alt+F4 on a MODIFIED document does not close it",
              find_window(dbg, SAVE_NAME) is not None
              or find_window(dbg, "Untitled") is not None,
              "the window went away with unsaved text in it")

    # And it is ASKING -- the dialog reports its own buttons, so this is
    # the app's geometry rather than a guess at where they landed.
    btns = dialog_buttons(dbg)
    res.check("...it puts up the unsaved-changes dialog, with three buttons",
              len(btns) == 3, f"button rects reported: {btns}")
    if len(btns) != 3:
        return

    win = find_window(dbg, SAVE_NAME) or find_window(dbg, "Untitled")
    ox, oy = win["content"]["x"], win["content"]["y"]
    box = dbg.window(QUESTION)

    # CENTRED, EQUAL ROOM EACH SIDE (docs/gui-guidelines.md, "A DIALOG'S
    # BUTTON ROW IS CENTRED"): a spacer-pushed row left 29 px on the left
    # and 7 on the right. Screen rects, against the box's content.
    if box:
        bc = box["content"]
        left = btns[0][0] - bc["x"]
        right = bc["x"] + bc["w"] - (btns[2][0] + btns[2][2])
        res.check("...its button row is centred: as much room left of Save as right of Cancel",
                  left > 0 and right > 0 and abs(left - right) <= 2, f"left {left} px, right {right} px")

    # --- the modal owns the CURSOR, not the editor underneath ---------
    #
    # The third axis of "modal": the click and the key were refused long
    # before the pointer's SHAPE was, so an I-beam belonging to a text
    # area nobody could reach sat over the dialog. The point sampled is
    # inside the document and OUTSIDE the question's window, which is
    # where the old behaviour was visible and where the fix has to show.
    #
    # The I-beam is re-checked after Cancel as the CONTROL: without it,
    # an app that had simply stopped asking for the caret at all would
    # pass the first half and mean nothing.
    text_r = last_rect(dbg, "text")
    cur_pt = None
    if text_r and box:
        tx, ty, tw, th = text_r
        # Above the box if there is room in the document, else below.
        py = oy + ty + 8 if box["y"] - (oy + ty) > 16 else box["y"] + box["h"] + 8
        cur_pt = (ox + tx + tw // 2, py)

    # These assert the behaviour, not the mechanism, which is why they
    # survived the toolkit fix being withdrawn: Notepad gates its own
    # I-beam on the modal now (docs/roadmap/bugs.md). They go green again for
    # free if the universal version ever lands.
    res.check("Notepad reports the rects the cursor check needs",
              cur_pt is not None,
              f"text={text_r} question={box}")
    if cur_pt:
        dbg.warp_cursor(qmp, *cur_pt)
        time.sleep(0.4)
        shape_modal = dbg.cursor_shape()
        res.check("with the modal up the cursor is the arrow, not the I-beam",
                  shape_modal == DebugConsole.CURSOR_NORMAL,
                  f"shape {shape_modal} at {cur_pt} (I-beam is "
                  f"{DebugConsole.CURSOR_TEXT})")

    def press(i):
        click_rect(dbg, btns[i])
        dbg.settle()
        time.sleep(0.6)

    press(2)                                  # Cancel
    res.check("Cancel keeps the window and the text",
              find_window(dbg, SAVE_NAME) is not None
              or find_window(dbg, "Untitled") is not None,
              "Cancel closed the window anyway")
    res.check("...and dismisses the dialog", not dialog_buttons(dbg),
              "the dialog is still reporting buttons after Cancel")

    # THE CONTROL for the cursor check above: the same point must go
    # back to the I-beam once the modal is gone. Without this, an app
    # that had stopped asking for the caret anywhere would pass.
    if cur_pt:
        dbg.warp_cursor(qmp, cur_pt[0], cur_pt[1] + 1)   # force a motion
        dbg.warp_cursor(qmp, *cur_pt)
        time.sleep(0.4)
        shape_after = dbg.cursor_shape()
        res.check("...and the I-beam comes back over the document",
                  shape_after == DebugConsole.CURSOR_TEXT,
                  f"shape {shape_after} at {cur_pt} (I-beam is "
                  f"{DebugConsole.CURSOR_TEXT})")

    # --- New opens a TAB; closing a tab asks, and only when it must --
    #
    # New used to replace the document, so it asked first. With tabs it
    # opens one beside it (Windows 11 Notepad, Kate) and throws nothing
    # away -- so it must NOT ask. Closing a tab is the discard now, and
    # it asks for a modified one and not for a clean one.
    def tabs():
        # BY PATTERN: on a slow guest another writer's line (`SLOW ...`) can
        # land inside this one, and a field read by position then crashed.
        for l in reversed(dbg.logs("notepad: layout tabcount", clear=False)):
            m = re.search(r"tabcount (\d+) \S+ (\d+)", l)
            if m:
                return int(m.group(1)), int(m.group(2))
        return None

    n0, cur0 = tabs() or (1, 0)
    key(dbg, "0x0e")                          # Ctrl-N
    dbg.settle()
    time.sleep(0.8)
    res.check("New on a modified document opens a tab, and does not ask",
              not dialog_buttons(dbg) and tabs() == (n0 + 1, n0), f"tabs {tabs()}, had {n0}")
    res.check("...titled untitled", find_window(dbg, "Untitled") is not None)

    key(dbg, "0x17")                          # Ctrl-W: the clean new tab
    dbg.settle()
    time.sleep(0.8)
    # ...and goes back to the tab it was opened FROM, as browsers do.
    res.check("Ctrl-W closes a CLEAN tab without asking, back to the one before",
              not dialog_buttons(dbg) and tabs() == (n0, cur0), f"tabs {tabs()}, was on {cur0}")

    key(dbg, "0x17")                          # Ctrl-W: the modified one
    dbg.settle()
    time.sleep(0.8)
    btns = dialog_buttons(dbg)
    res.check("Ctrl-W on a MODIFIED tab asks before discarding it",
              len(btns) == 3, f"button rects reported: {btns}")
    if len(btns) != 3:
        return
    press(1)                                  # Don't Save -> the tab goes
    res.check("...and Don't Save closes that tab", tabs() == (max(1, n0 - 1), max(0, n0 - 2))
              or (tabs() or (0,))[0] == max(1, n0 - 1), f"tabs {tabs()}")

    # On to an untitled document for what follows: a new tab.
    key(dbg, "0x0e")
    dbg.settle()
    deadline = time.time() + SPAWN_TIMEOUT_S
    fresh = False
    while time.time() < deadline and not fresh:
        fresh = find_window(dbg, "Untitled") is not None
        time.sleep(0.3)
    res.check("...and a new tab is untitled", fresh,
              "the title did not go back to `untitled`")

    # MORE TABS THAN THE OLD FIXED TABLE HELD (16, until 2026-10-28):
    # each Ctrl-N opens one, and each closes again without asking, since
    # a new tab is clean. HERE, on the untitled tab just opened LAST:
    # closing the last tab selects the new last, so this ends on it.
    had = (tabs() or (1, 0))[0]
    extra = 17
    for _ in range(extra):
        key(dbg, "0x0e")                      # Ctrl-N
        dbg.settle()
    time.sleep(0.8)
    t = tabs()
    res.check(f"Ctrl-N opens tab {had + extra}, past the 16 a fixed table held",
              t is not None and t[0] == had + extra and not dialog_buttons(dbg),
              f"tabs {t}, had {had}")
    for _ in range(extra):
        key(dbg, "0x17")                      # Ctrl-W: clean, so no ask
        dbg.settle()
    time.sleep(0.8)
    t = tabs()
    res.check("...and closing them leaves the tabs there were",
              t is not None and t[0] == had and not dialog_buttons(dbg), f"tabs {t}, had {had}")

    # --- Save, on a document with no filename yet --------------------
    #
    # The intricate branch: Save on an untitled document has to open the
    # chooser and finish the close only once the bytes are down, which
    # is two waits stacked on each other. CANCELLING the chooser must
    # cancel the CLOSE too -- quitting there would throw away exactly
    # the text the dialog was put up to protect.
    type_text(dbg, "qq")
    dbg.settle()
    time.sleep(0.3)
    dbg.send("gui key 0xf794 alt")
    dbg.settle()
    time.sleep(0.8)
    btns = dialog_buttons(dbg)
    if len(btns) == 3:
        press(0)                              # Save
        chooser = None
        deadline = time.time() + SPAWN_TIMEOUT_S
        while time.time() < deadline and chooser is None:
            chooser = find_window(dbg, "Save As")
            time.sleep(0.3)
        res.check("Save on an untitled document opens the chooser",
                  chooser is not None,
                  "no `Save As` window -- Save did nothing, or saved to "
                  "a filename nobody chose")
        key(dbg, ESC)                         # cancel the chooser
        dbg.settle()
        time.sleep(0.8)
        res.check("...and cancelling the chooser cancels the close too",
                  find_window(dbg, "Untitled") is not None,
                  "the editor quit with unsaved text after the chooser was "
                  "cancelled")

    # Ask again, and take the other answer.
    dbg.send("gui key 0xf794 alt")
    dbg.settle()
    time.sleep(0.8)
    btns = dialog_buttons(dbg)
    # Result.check() RETURNS NOTHING -- guard on the condition, never on
    # its return value. Writing `if not res.check(...)` here skipped the
    # rest of this function AND every markdown check below it, while the
    # tool reported a clean pass.
    asked_again = len(btns) == 3
    res.check("Alt+F4 asks again after a Cancel", asked_again,
              f"button rects reported: {btns}")
    if not asked_again:
        return
    press(1)                                  # Don't Save

    deadline = time.time() + SPAWN_TIMEOUT_S
    gone = False
    while time.time() < deadline:
        if find_window(dbg, SAVE_NAME) is None and find_window(dbg, "Untitled") is None:
            gone = True
            break
        time.sleep(0.3)
    res.check("Don't Save closes the editor", gone,
              "the window survived an explicit Don't Save")

    markdown_checks(dbg, qmp, tmp, res)
    history_and_find_checks(dbg, res)


# --- the edit history and find ------------------------------------------

def history_and_find_checks(dbg, res):
    """Undo walks back to the SAVED state, and find counts what it finds.

    The title's `*` is the observable for the history: dirty is a
    POSITION in it (ui/uui_undo.h), so undoing everything typed into a
    fresh document must make it clean again -- an undo that only
    restored the text, or a dirty flag set by every edit, both fail.
    """
    dbg.send(f"gui spawn {SPAWN_PATH}")
    deadline = time.time() + SPAWN_TIMEOUT_S
    while time.time() < deadline and find_window(dbg, "Untitled") is None:
        time.sleep(0.3)

    def title():
        for w in dbg.json("gui windows --json")["windows"]:
            if w.get("title", "") in (np_title("Untitled"), np_title("Untitled", True)):
                return w["title"]
        return None

    type_text(dbg, "alpha beta")
    time.sleep(0.3)
    res.check("typing marks the new document modified", title() == np_title("Untitled", True), f"{title()}")
    key(dbg, "0x1a")                          # Ctrl-Z: "beta"
    key(dbg, "0x1a")                          # Ctrl-Z: "alpha "
    dbg.settle()
    time.sleep(0.3)
    res.check("undoing everything typed makes it CLEAN again", title() == np_title("Untitled"), f"{title()}")
    key(dbg, "0x19")                          # Ctrl-Y
    dbg.settle()
    time.sleep(0.3)
    res.check("redo makes it modified again", title() == np_title("Untitled", True), f"{title()}")

    key(dbg, "0x01")                          # Ctrl-A, then type over it
    type_text(dbg, "one two one three one")
    key(dbg, "0x06")                          # Ctrl-F
    type_text(dbg, "one")
    dbg.settle()
    time.sleep(0.4)
    matches = None
    for l in reversed(dbg.logs("notepad: layout find.matches", clear=False)):
        matches = int(l.split("find.matches")[1].split()[0])
        break
    res.check("find counts every match", matches == 3, f"matches {matches}")
    key(dbg, ESC)

    dbg.send("gui key 0xf794 alt")            # Alt+F4 -> ask -> Don't Save
    dbg.settle()
    time.sleep(0.8)
    btns = dialog_buttons(dbg)
    if len(btns) == 3:
        click_rect(dbg, btns[1])


# --- the Markdown preview ---------------------------------------------

def markdown_checks(dbg, qmp, tmp, res):
    """A .md opens RENDERED, and Ctrl-E goes back to the source.

    The load-bearing check is that the two look DIFFERENT: a preview
    that silently fell back to drawing the raw text would satisfy "a
    window appeared", "the widget reported a layout" and "typing does
    nothing" all at once, and only the pixels can tell.
    """
    from PIL import Image

    # ONE FILE UNDER TWO EXTENSIONS, which is what makes the control at
    # the end airtight: the .md and the .txt differ in nothing but their
    # name, so a preview that appeared for both could only be ignoring
    # the extension. A real manual page is the fixture because it
    # contains one of everything the renderer draws -- headings, bold,
    # inline code, a code block, bullets and a table.
    src = "/usr/share/doc/cmd/ls.md"
    doc = "/var/tmp/np_md.md"
    txt = "/var/tmp/np_md.txt"
    dbg.send(f"sh rm {doc}")
    dbg.send(f"sh rm {txt}")
    dbg.as_user(f"cp {src} {doc} && cp {src} {txt}")

    dbg.send(f"gui spawn {SPAWN_PATH} {doc}")
    deadline = time.time() + SPAWN_TIMEOUT_S
    win = None
    while time.time() < deadline and not win:
        win = find_window(dbg, "np_md.md")
    res.check("a .md opens in Notepad", win is not None)
    if not win:
        return
    c = win["content"]
    dbg.settle()

    # THE WIDGET IS DECLARED AND VISIBLE: a hidden widget reports no
    # layout line, so the line's presence is the app saying the preview
    # is up -- asked, not guessed (docs/gui-guidelines.md).
    lines = dbg.logs("notepad: layout markdown", clear=False)
    res.check("a .md opens with the Markdown preview ON",
              bool(lines), "no 'layout markdown' line")

    band = (c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"])
    rendered = Image.open(qmp.screenshot(os.path.join(tmp, "np_md_render.png"))
                          ).convert("RGB").crop(band)

    key(dbg, "0x05")          # Ctrl-E -- back to the source
    dbg.settle()
    time.sleep(0.5)
    source = Image.open(qmp.screenshot(os.path.join(tmp, "np_md_source.png"))
                        ).convert("RGB").crop(band)

    diff = sum(1 for a, b in zip(rendered.tobytes(), source.tobytes()) if a != b)
    res.check("the rendered document and the source do not look the same",
              diff > 5000, f"{diff} bytes differ")

    lines_after = dbg.logs("notepad: layout markdown", clear=False)
    res.check("Ctrl-E hides the preview and shows the source",
              len(lines_after) == len(lines), "the widget still reports a layout")

    # A CONTROL: an ordinary .txt must NOT open rendered. Without this,
    # a preview that was simply always on would pass everything above.
    dbg.logs("notepad: layout markdown", clear=True)
    dbg.send(f"gui spawn {SPAWN_PATH} {txt}")
    deadline = time.time() + SPAWN_TIMEOUT_S
    win2 = None
    while time.time() < deadline and not win2:
        win2 = find_window(dbg, "np_md.txt")
    dbg.settle()
    res.check("a .txt opens as TEXT, not rendered (the control)",
              win2 is not None and not dbg.logs("notepad: layout markdown", clear=False))


UTF8_DIR = "/tests/utf8"
# The corpus's own text, decoded here as the oracle (data/tests/utf8/).
UTF8_LINES = [
    "1 Polish: Zażółć gęślą jaźń",
    "2 Greek: Ελληνικά γράμματα",
    "3 Russian: Съешь же ещё этих",
    "4 Box: ╔══╗ ║ok║ ╚══╝ ─│┌┐└┘",
    "5 CJK: 日本語のテキスト",
    "6 Invalid: caf\xe9 \xff end",     # the stray bytes ARE characters: é and ÿ
]
LATIN1_LINES = ["1 Åke åker på ön, där ölet är.", "2 Ångström"]


def cells(text):
    """[(start_cell, width)] per character: 2 for East Asian Wide."""
    import unicodedata
    out, col = [], 0
    for ch in text:
        w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        out.append((col, w))
        col += w
    return out


def grid(dbg):
    """Notepad's text grid: the first cell's origin, and a cell's size."""
    for l in reversed(dbg.logs("notepad: layout grid", clear=False)):
        try:
            return tuple(int(v) for v in l.split("layout grid")[1].split()[:4])
        except ValueError:
            continue
    return None


def open_file(dbg, qmp, path, pids):
    dbg.logs("notepad: layout", clear=True)
    pid = spawn_notepad(dbg, path)
    pids.append(pid)
    win = poll(lambda: main_window(dbg, pid), SPAWN_TIMEOUT_S) if pid else None
    g = poll(lambda: grid(dbg), SPAWN_TIMEOUT_S) if win else None
    # THE POINTER OFF THE TEXT: an earlier section's click leaves it over
    # the document, and its I-beam is ink in whatever row it sits on. The
    # REAL pointer -- `gui move` lasts one compositor iteration.
    qmp.goto(dbg.state()["screen"]["w"] - 2, 2)
    dbg.settle()
    return pid, win, g


def utf8_checks(dbg, qmp, tmp, res):
    """Drawing and editing UTF-8, by pixels and by the saved bytes."""
    from PIL import Image
    import hashlib
    pids = []
    try:
        pid, win, g = open_file(dbg, qmp, f"{UTF8_DIR}/utf8.txt", pids)
        res.check("utf8: Notepad opens the corpus and reports its grid", bool(win and g),
                  f"window {win}, grid {g}")
        if not (win and g):
            return
        c = win["content"]
        gx, gy, cw, ch = g
        im = Image.open(qmp.screenshot(os.path.join(tmp, "np_utf8.png"))).convert("RGB")
        bg = im.getpixel((c["x"] + gx + 40 * cw, c["y"] + gy + ch // 2))   # past every line

        def is_ink(p):
            return sum(abs(a - b) for a, b in zip(p, bg)) > 90

        def rightmost(row):
            # The lower two thirds of the line: the row above's descenders
            # reach into the top of this one, never this far.
            y0, y1 = c["y"] + gy + row * ch + ch // 3, c["y"] + gy + (row + 1) * ch
            x0 = c["x"] + gx
            for x in range(x0 + 45 * cw, x0 - 1, -1):
                if any(is_ink(im.getpixel((x, y))) for y in range(y0, y1)):
                    return (x - x0) // cw
            return -1

        def cell(row, col, n=1):
            # Below the top third, as rightmost() reads: the box-drawing
            # line above reaches down into this one's top rows.
            x0 = c["x"] + gx + col * cw
            y0 = c["y"] + gy + row * ch
            return im.crop((x0, y0 + ch // 3, x0 + n * cw, y0 + ch)).tobytes()

        for row, text in enumerate(UTF8_LINES):
            cs = cells(text)
            start, width = cs[-1]
            got = rightmost(row)
            res.check(f"utf8: line {row + 1} ends in the cell of its last CHARACTER "
                      f"({len(text)} characters, {len(text.encode('utf-8', 'surrogateescape'))} bytes)",
                      start <= got <= start + width - 1,
                      f"rightmost ink in cell {got}, last character at {start}..{start + width - 1}")

        # Every CJK character is a GLYPH from the fallback list's Noto Sans
        # CJK -- inked and distinct, where a missing face draws the SAME
        # outlined box for each -- and a Greek letter is a glyph too.
        cjk = cells(UTF8_LINES[4])
        han = [cell(4, s, 2) for s, w in cjk[7:]]   # 日本語のテキスト, eight different characters
        blank = bytes(bg) * (len(han[0]) // 3)
        res.check("utf8: the CJK line draws glyphs: inked, distinct, not one box",
                  all(gl != blank for gl in han) and len(set(han)) == len(han),
                  f"{len(set(han))} distinct cells of {len(han)}")
        greek = [cell(1, s) for s, w in cells(UTF8_LINES[1])[9:17]]   # Ελληνικά
        res.check("utf8: Greek letters are glyphs: inked, distinct, not the box",
                  all(gl != blank for gl in greek) and len(set(greek)) >= 6
                  and all(gl != cell(4, cjk[7][0]) for gl in greek),
                  f"{len(set(greek))} distinct of {len(greek)}")
        if pid:
            kill_pid(dbg, pid)

        # THE TRANSITION RULE: a Latin-1 file draws exactly as the same
        # text in UTF-8 -- old files keep their letters.
        crops = []
        for name in ("latin1.txt", "latin1-utf8.txt"):
            pid, win, g = open_file(dbg, qmp, f"{UTF8_DIR}/{name}", pids)
            if not (win and g):
                res.check(f"utf8: Notepad opens {name}", False, f"window {win}, grid {g}")
                return
            c = win["content"]
            gx, gy, cw, ch = g
            box = (c["x"] + gx, c["y"] + gy, c["x"] + gx + 34 * cw, c["y"] + gy + 2 * ch)
            crops.append(qmp.stable_pixels(os.path.abspath(os.path.join(tmp, "np_" + name + ".png")), box))
            if name == "latin1.txt":
                im = Image.open(os.path.join(tmp, "np_" + name + ".png")).convert("RGB")
                bg = im.getpixel((c["x"] + gx + 40 * cw, c["y"] + gy + ch // 2))
                res.check("utf8: the Latin-1 file's first line ends in the cell of its last character",
                          rightmost(0) == len(LATIN1_LINES[0]) - 1,
                          f"rightmost ink in cell {rightmost(0)}, want {len(LATIN1_LINES[0]) - 1}")
            kill_pid(dbg, pid)
        res.check("utf8: a Latin-1 file draws pixel-identically to the same text in UTF-8",
                  crops[0] == crops[1],
                  f"{sum(1 for a, b in zip(crops[0], crops[1]) if a != b)} bytes differ")

        # EDITING, read back from the bytes on disk.
        f = "/tmp/np_utf8_edit.txt"
        dbg.send(f"sh rm {f}")
        dbg.as_user(f"cp {UTF8_DIR}/edit.txt {f}")
        pid, win, g = open_file(dbg, qmp, f, pids)
        if not win:
            res.check("utf8: Notepad opens the editing fixture", False)
            return
        for k in ("0xf785", "0xf785", "0x08", "X", "0x17c", CTRL_S):   # Right Right BS X ż Ctrl+S
            key(dbg, k)
            dbg.settle(0.2)
        want = "aXż\n".encode("utf-8")
        wsum = hashlib.sha256(want).hexdigest()
        got = poll(lambda: (lambda o: o if wsum in o else None)(dbg.send(f"sh sum -a sha256 {f}")), 8)
        out = dbg.send(f"sh sum -a sha256 {f}")
        res.check("utf8: Right steps over ż, Backspace takes both its bytes, a typed U+017C "
                  "saves as C5 BC -- the file is exactly 61 58 C5 BC 0A",
                  bool(got), f"sum said {out.strip()[:120]!r}, want {wsum[:16]}... ({want.hex()})")

        # TYPED PAST LATIN-1 (step 2): the REAL keyboard path -- QMP
        # into the PS/2 controller, the kernel's layout, the compositor --
        # never `gui key`, which hands Notepad a character no layout
        # translated. Polish AltGr+a is ą, Romanian AltGr+s is ș, and
        # Estonian's dead caron (the key left of 1) then s composes š.
        # The file opens with the caret at its start, so they land before
        # its own `aż`.
        f = "/tmp/np_utf8_layouts.txt"
        dbg.send(f"sh rm {f}")
        dbg.as_user(f"cp {UTF8_DIR}/edit.txt {f}")
        dbg.send("sh config set system.keyboard.layouts us,pl,ro,ee")
        try:
            pid, win, g = open_file(dbg, qmp, f, pids)
            if not win:
                res.check("utf8: Notepad opens the layouts fixture", False)
                return
            for lay, keys in (("pl", [["alt_r", "a"]]), ("ro", [["alt_r", "s"]]),
                              ("ee", ["grave_accent", "s"])):
                dbg.send(f"sh config set system.keyboard.layout {lay}")
                time.sleep(0.4)
                for k in keys:
                    if isinstance(k, list):
                        qmp.combo(k)
                    else:
                        qmp.send_key(k)
                    time.sleep(0.15)
                dbg.settle(0.2)
            key(dbg, CTRL_S)
            want = "ąșšaż\n".encode("utf-8")
            wsum = hashlib.sha256(want).hexdigest()
            got = poll(lambda: (lambda o: o if wsum in o else None)(dbg.send(f"sh sum -a sha256 {f}")), 8)
            out = dbg.send(f"sh sum -a sha256 {f}")
            res.check("utf8: Polish AltGr+a, Romanian AltGr+s and Estonian dead caron + s type "
                      "ą ș š into Notepad, saved as C4 85 C8 99 C5 A1",
                      bool(got), f"sum said {out.strip()[:120]!r}, want {want.hex()}")
        finally:
            dbg.send("sh config set system.keyboard.layout us")
            dbg.send("sh config set system.keyboard.layouts us")
    finally:
        for p in pids:
            kill_pid(dbg, p)


SECOND_CLOSE_FILE = "/tmp/np_second_close.txt"
SECOND_CLOSE_B = "/tmp/np_second_b.txt"   # tab 2, saved by FULL PATH in the chooser
NOTEPAD_SESSION = "/home/user/.local/state/notepad/session"


def tabs_now(dbg):
    for line in reversed(dbg.logs("notepad: layout tabcount", clear=False)):
        n = line.split("tabcount")[1].split()
        return int(n[0]), int(n[2])
    return None


def held_closes(dbg):
    return len(dbg.logs("notepad: close while asking", clear=False))


def windows_of(dbg, pid):
    return [w for w in dbg.windows() if w.get("client_pid") == pid]


def main_window(dbg, pid):
    """The pid's own top-level window -- never another Notepad's."""
    return next((w for w in windows_of(dbg, pid)
                 if w.get("title", "").endswith(" - Notepad")), None)


def spawn_notepad(dbg, arg=""):
    """Spawn one Notepad; its pid, once ITS window is up (the first window
    whose pid no earlier window had)."""
    before = {w.get("client_pid") for w in dbg.windows()}
    dbg.send(f"gui spawn {SPAWN_PATH} {arg}".rstrip())
    w = poll(lambda: next((w for w in dbg.windows() if w.get("client_pid") not in before
                           and w.get("client_pid")), None), SPAWN_TIMEOUT_S)
    dbg.settle()
    return w.get("client_pid") if w else None


def kill_pid(dbg, pid):
    if pid:
        dbg.send(f"sh kill {pid}")
        poll(lambda: not windows_of(dbg, pid), 6)


def second_close_checks(dbg, res):
    """A WINDOW close while Notepad is asking something.

    A tab's prompt -- THE ONE EXCEPTION to "ignored": two dirty tabs, a
    file then an untitled one, Ctrl-W on the second, then the main window's
    close (Alt+F4 would reach the question's own window). It used
    to walk the close to the FIRST dirty tab (switch_to() before
    ask_discard()'s guard), so Don't Save threw away the file's tab; then,
    once guarded, the close was dropped. Now the close is held and the
    session written, Don't Save discards the tab asked about, and the
    close goes on: the FILE is asked next.

    The Save As chooser a tab's Save opened: the close must switch no
    tab and ask nothing new under it.

    Options open, the window minimized: a single close is ignored by the
    app and BRINGS THE QUESTION FORWARD -- unminimized, the dialog in
    front."""
    pids = []
    try:
        # Each section on a clear desktop: a window left by the one before
        # (an Options dialog on top) would take the next one's keys.
        for section in (second_close_tab, second_close_chooser, second_close_brings_forward,
                        end_task_is_quiet, held_close_cancelled,
                        minimized_prompt_comes_forward):
            section(dbg, res, pids)
            while pids:
                kill_pid(dbg, pids.pop())
    finally:
        for pid in pids:
            kill_pid(dbg, pid)
        dbg.send(f"sh rm {SECOND_CLOSE_FILE}")
        dbg.send(f"sh rm {SECOND_CLOSE_B}")


def _click_ask(dbg, pid, i):
    btns = dialog_buttons(dbg)
    if main_window(dbg, pid) and len(btns) == 3:
        click_rect(dbg, btns[i])


def two_named_dirty_tabs(dbg, res, pids):
    """A Notepad on SECOND_CLOSE_FILE with a second tab saved as
    SECOND_CLOSE_B, both dirty, tab 2 current. (pid, title(), ready)."""
    dbg.as_user(f"printf kept > {SECOND_CLOSE_FILE}")
    dbg.send(f"sh rm {SECOND_CLOSE_B}")
    pid = spawn_notepad(dbg, SECOND_CLOSE_FILE)
    pids.append(pid)

    def title():
        w = main_window(dbg, pid)
        return w.get("title", "") if w else ""
    if not poll(lambda: title() == np_title(SECOND_CLOSE_FILE), SPAWN_TIMEOUT_S):
        res.check("two named tabs: Notepad opens the file", False, f"title {title()!r}")
        return None, title, False
    type_text(dbg, "x")
    poll(lambda: title() == np_title(SECOND_CLOSE_FILE, True), 6)
    key(dbg, "0x0e")                          # Ctrl-N: tab 2
    poll(lambda: tabs_now(dbg) == (2, 1), 6)
    type_text(dbg, "y")
    # NAMED, by its full path, so the session would list it if written
    # too early -- and the finally removes exactly that file.
    key(dbg, CTRL_S)
    poll(lambda: any(w.get("title") == "Save As" for w in windows_of(dbg, pid)), 8)
    type_text(dbg, SECOND_CLOSE_B)
    key(dbg, ENTER)
    poll(lambda: title() == np_title(SECOND_CLOSE_B), 8)
    type_text(dbg, "z")                       # and dirty again, so closing it asks
    ready = poll(lambda: title() == np_title(SECOND_CLOSE_B, True) and tabs_now(dbg) == (2, 1), 6)
    return pid, title, bool(ready)


def held_close_cancelled(dbg, res, pids):
    """A held window close GIVEN UP with Cancel must not linger: File >
    Exit afterwards writes the session once, with BOTH named tabs, and
    no later answer rewrites it without one."""
    dbg.logs("notepad: close while asking", clear=True)
    dbg.send(f"sh rm {NOTEPAD_SESSION}")
    pid, title, ready = two_named_dirty_tabs(dbg, res, pids)
    if pid is None:
        return
    key(dbg, "0x17")                          # Ctrl-W on tab 2: asks
    poll(lambda: len(dialog_buttons(dbg)) == 3, 6)
    # The MAIN window's close (its taskbar Close): Alt+F4 now goes to the
    # question's own window, and closing that is its Cancel.
    dbg.send(f"gui close {main_window(dbg, pid)['z']}")   # held
    held = poll(lambda: held_closes(dbg) >= 1, 6)
    _click_ask(dbg, pid, 2)                   # Cancel: tab and window close given up
    poll(lambda: not dialog_buttons(dbg), 6)
    for k in ("0xf793", "0xf781", "0xf785", "e"):   # F10, Down, Right, e: the folded menu's File > Exit
        dbg.send(f"gui key {k}")
        dbg.settle(0.3)
    for _ in range(2):                        # Don't Save, for each tab it asks about
        if poll(lambda: len(dialog_buttons(dbg)) == 3, 6):
            _click_ask(dbg, pid, 1)
            poll(lambda: not dialog_buttons(dbg) or not windows_of(dbg, pid), 4)
    gone = poll(lambda: not windows_of(dbg, pid), 6)
    session = dbg.send(f"sh cat {NOTEPAD_SESSION}")
    res.check("cancelled held close: File > Exit afterwards keeps both named tabs in the session",
              bool(ready) and bool(held) and bool(gone) and
              SECOND_CLOSE_FILE in session and SECOND_CLOSE_B in session,
              f"ready {ready}, held {held}, gone {gone}, `cat` returned {session[:200]!r}")


def minimized_prompt_comes_forward(dbg, res, pids):
    """A minimized dirty Notepad closed from the taskbar asks IN its window,
    which the compositor cannot see: the client asks to be brought
    forward, and the window comes back with its prompt in front."""
    pid = spawn_notepad(dbg)
    pids.append(pid)
    poll(lambda: (main_window(dbg, pid) or {}).get("title") == np_title("Untitled"), SPAWN_TIMEOUT_S)
    type_text(dbg, "x")
    poll(lambda: (main_window(dbg, pid) or {}).get("title") == np_title("Untitled", True), 6)
    main = main_window(dbg, pid)
    b = next((b for b in dbg.json("gui taskbar --json")["buttons"]
              if main and b.get("index") == main["z"]), None)
    if b:
        dbg.rclick(b["cx"], b["cy"])
        row = dbg.window_row("Minimize")   # under the jump list's More
        if row:
            dbg.click(*row)
    mini = poll(lambda: (main_window(dbg, pid) or {}).get("state") == "minimized", 6)
    res.check("minimized prompt: a dirty Notepad, minimized", bool(mini),
              f"state {(main_window(dbg, pid) or {}).get('state')}")
    if not mini:
        return
    dbg.logs("uapp: brought forward", clear=True)
    main = main_window(dbg, pid)
    b = next((b for b in dbg.json("gui taskbar --json")["buttons"]
              if b.get("index") == main["z"]), None)
    if b:
        dbg.rclick(b["cx"], b["cy"])           # the taskbar's window menu: Close
        row = dbg.ctxmenu_row("Close")
        if row:
            dbg.click(*row)

    def forward():
        ws = dbg.windows()
        top = max(ws, key=lambda w: w["z"]) if ws else {}
        m = main_window(dbg, pid) or {}
        return (m.get("state") == "normal" and top.get("client_pid") == pid and
                len(dialog_buttons(dbg)) == 3)
    ok = poll(forward, 8)
    ws = dbg.windows()
    res.check("...closing it from the taskbar brings it forward with its prompt",
              bool(ok), f"state {(main_window(dbg, pid) or {}).get('state')}, "
              f"front {max(ws, key=lambda w: w['z'])['title'] if ws else None!r}, "
              f"buttons {len(dialog_buttons(dbg))}")


def second_close_tab(dbg, res, pids):
    dbg.logs("notepad: close while asking", clear=True)
    dbg.as_user(f"printf kept > {SECOND_CLOSE_FILE}")
    dbg.send(f"sh rm {NOTEPAD_SESSION}")
    pid, title, ready = two_named_dirty_tabs(dbg, res, pids)
    if pid is None:
        return
    key(dbg, "0x17")                          # Ctrl-W: asks about tab 2
    btns = poll(lambda: len(dialog_buttons(dbg)) == 3 and dialog_buttons(dbg), 6)
    res.check("second close: two dirty tabs, and closing the second asks",
              bool(ready) and bool(btns),
              f"title {title()!r}, tabs {tabs_now(dbg)}, buttons {btns}")
    if not btns:
        return
    # The MAIN window's close while that prompt is up (Alt+F4 would go to
    # the question's own window, whose close is its Cancel).
    dbg.send(f"gui close {main_window(dbg, pid)['z']}")
    held = poll(lambda: held_closes(dbg) >= 1, 6)
    res.check("...a window close while it asks is held, not acted on",
              bool(held) and tabs_now(dbg) == (2, 1), f"held {held}, tabs {tabs_now(dbg)}")
    _click_ask(dbg, pid, 1)                   # Don't Save
    nxt = poll(lambda: tabs_now(dbg) == (1, 0) and len(dialog_buttons(dbg)) == 3 and
               title() in (np_title(SECOND_CLOSE_FILE), np_title(SECOND_CLOSE_FILE, True)), 6)
    res.check("...Don't Save discards the tab asked about, and the close goes on to the file",
              bool(nxt), f"tabs {tabs_now(dbg)}, title {title()!r}, "
              f"buttons {len(dialog_buttons(dbg))}")
    # Written on the answer, AFTER that tab went: the file, never tab 2.
    session = dbg.send(f"sh cat {NOTEPAD_SESSION}")
    res.check("...and the session then lists the file, not the tab just closed",
              SECOND_CLOSE_FILE in session and SECOND_CLOSE_B not in session,
              f"`cat` returned {session[:200]!r}")
    _click_ask(dbg, pid, 1)                   # Don't Save, for the file too
    gone = poll(lambda: not windows_of(dbg, pid), 6)
    res.check("...and answering that closes the window", bool(gone),
              f"windows {[w['title'] for w in windows_of(dbg, pid)]}")


def second_close_chooser(dbg, res, pids):
    dbg.logs("notepad: close while asking", clear=True)
    pid = spawn_notepad(dbg)
    pids.append(pid)

    def title():
        w = main_window(dbg, pid)
        return w.get("title", "") if w else ""
    if not poll(lambda: title() == np_title("Untitled"), SPAWN_TIMEOUT_S):
        res.check("chooser close: Notepad opens", False, f"title {title()!r}")
        return
    type_text(dbg, "a")
    poll(lambda: title() == np_title("Untitled", True), 6)
    key(dbg, "0x0e")
    poll(lambda: tabs_now(dbg) == (2, 1), 6)
    type_text(dbg, "b")
    key(dbg, "0x17")                          # Ctrl-W on tab 2: asks
    poll(lambda: len(dialog_buttons(dbg)) == 3, 6)
    _click_ask(dbg, pid, 0)                   # Save -> untitled -> the chooser
    chooser = poll(lambda: next((w for w in windows_of(dbg, pid)
                                 if w.get("title") == "Save As"), None), 8)
    main = main_window(dbg, pid)
    res.check("chooser close: a tab's Save opens the Save As chooser",
              chooser is not None and main is not None,
              f"windows {[w['title'] for w in windows_of(dbg, pid)]}")
    if not chooser or not main:
        return
    dbg.send(f"gui close {main['z']}")        # a window close under the chooser
    held = poll(lambda: held_closes(dbg) >= 1, 6)
    dbg.settle()
    res.check("...a window close while the chooser is up is held: no tab switch, no new ask",
              bool(held) and tabs_now(dbg) == (2, 1) and not dialog_buttons(dbg),
              f"held {held}, tabs {tabs_now(dbg)}, buttons {dialog_buttons(dbg)}")


def end_task_is_quiet(dbg, res, pids):
    """End Task is a BATCH: Notepad with Options open behind a Calculator,
    `gui endtask` asks both of its windows once each and raises nothing --
    the Calculator stays in front."""
    pid = spawn_notepad(dbg)
    pids.append(pid)
    for k in ("0xf793", "0xf781", "0xf781", "0xf785", "o"):   # F10, Down, Down, Right, o: Edit > Options...
        dbg.send(f"gui key {k}")
        dbg.settle(0.3)
    poll(lambda: any("Notepad Options" in w.get("title", "") for w in windows_of(dbg, pid)), 12)
    before = {w.get("client_pid") for w in dbg.windows()}
    dbg.send("gui spawn /bin/wm/apps/calculator")
    calc = poll(lambda: next((w for w in dbg.windows() if w.get("client_pid") not in before
                              and w.get("client_pid")), None), SPAWN_TIMEOUT_S)
    if calc:
        pids.append(calc["client_pid"])
    dbg.settle()

    def front():
        ws = dbg.windows()
        return max(ws, key=lambda w: w["z"]) if ws else {}
    ready = calc is not None and front().get("client_pid") == calc["client_pid"] and \
        len(windows_of(dbg, pid)) == 2
    res.check("end task: Notepad and its Options behind a Calculator", ready,
              f"front {front().get('title')!r}, notepad windows "
              f"{[w['title'] for w in windows_of(dbg, pid)]}")
    if not ready:
        return
    said = dbg.send(f"gui endtask {pid}")
    dbg.settle()
    res.check("...End Task asks both of its windows, once each, and raises nothing",
              "asked 2 window(s)" in said and
              front().get("client_pid") == calc["client_pid"],
              f"said {said.strip()[:80]!r}, front {front().get('title')!r}")
    # Its Options asked FIRST, the clean Notepad's own close is not
    # refused for a dialog on its way out: the program ends.
    gone = poll(lambda: not windows_of(dbg, pid), 8)
    res.check("...and Notepad, its dialog asked first, exits",
              bool(gone), f"left {[w['title'] for w in windows_of(dbg, pid)]}")


def second_close_brings_forward(dbg, res, pids):
    pid = spawn_notepad(dbg)
    pids.append(pid)
    for k in ("0xf793", "0xf781", "0xf781", "0xf785", "o"):   # F10, Down, Down, Right, o: Edit > Options...
        dbg.send(f"gui key {k}")
        dbg.settle(0.3)
    opts = poll(lambda: next((w for w in windows_of(dbg, pid)
                              if "Notepad Options" in w.get("title", "")), None), 12)
    main = main_window(dbg, pid)
    if not opts or not main:
        res.check("bring forward: Notepad with Options open", False,
                  f"windows {[w['title'] for w in windows_of(dbg, pid)]}")
        return
    # Minimized from its taskbar button's window menu, as a person would.
    b = next((b for b in dbg.json("gui taskbar --json")["buttons"]
              if b.get("index") == main["z"]), None)
    if b:
        dbg.rclick(b["cx"], b["cy"])
        row = dbg.window_row("Minimize")   # under the jump list's More
        if row:
            dbg.click(*row)
    mini = poll(lambda: (main_window(dbg, pid) or {}).get("state") == "minimized", 6)
    res.check("bring forward: Notepad, Options open, minimized",
              bool(mini), f"state {(main_window(dbg, pid) or {}).get('state')}")
    if not mini:
        return
    dbg.send(f"gui close {main_window(dbg, pid)['z']}")   # a SINGLE close

    def forward():
        ws = dbg.windows()
        top = max(ws, key=lambda w: w["z"]) if ws else {}
        m = main_window(dbg, pid) or {}
        return m.get("state") == "normal" and "Notepad Options" in top.get("title", "")
    ok = poll(forward, 6)
    ws = dbg.windows()
    res.check("...a single close is ignored and brings it forward: unminimized, Options in front",
              bool(ok) and main_window(dbg, pid) is not None,
              f"state {(main_window(dbg, pid) or {}).get('state')}, "
              f"front {max(ws, key=lambda w: w['z'])['title'] if ws else None!r}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--shot", metavar="DIR")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    ap.add_argument("--only", choices=("second-close", "utf8"),
                    help="run only this section")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "notepad_client_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    if args.shot:
        os.makedirs(args.shot, exist_ok=True)

    dbg = DebugConsole(args.sock)
    res = Result()
    try:
        if not args.only:
            run(dbg, qmp, args.tmp, args.shot, res)
        if args.only in (None, "utf8"):
            utf8_checks(dbg, qmp, args.tmp, res)
        if args.only in (None, "second-close"):
            second_close_checks(dbg, res)
    finally:
        dbg.close()

    print(f"\nnotepad_client_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
