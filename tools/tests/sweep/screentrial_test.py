#!/usr/bin/env python3
"""A screen size tried at a restart: GRUB sets it once, screentrial asks,
and every answer -- or none -- ends where it should.

base/ubootmode.h keeps the size in grubenv for a display SaunaOS cannot set
itself. QEMU's QXL adapter has no driver here, so it runs on GRUB's VESA
framebuffer exactly as an RTX on a BIOS boot does. On a guest that
reboots:

  1. `bootcfg resolution 1024x768` sets a ONE-BOOT trial; the boot after
     is 1024x768 and the "Keep this resolution?" window (titled Display)
     is up; Enter keeps it, and the boot after THAT is still 1024x768
     with no window;
  2. a size the firmware does not offer (1366x768 here) comes up at GRUB's
     own size, says so, is remembered in /etc/display.conf, and the
     countdown restarts onto the kept 1024x768;
  3. a trial nobody answers (800x600) restarts by itself, onto 1024x768;
  4. BEHIND THE LOGIN SCREEN (automatic sign-in off): the greeter asks in
     its column, drawn -- Keep in the accent -- with no Display window and
     the password field gone; a key answers nothing; Keep keeps the size,
     the field comes back; and a second trial left unanswered restarts by
     itself from the login screen;
  5. a boot loader that sets NO mode -- grub.cfg pinned to 800x600, the
     "firmware's own" size, neither the size tried nor GRUB's 1280x720 --
     says so, greys nothing and offers the restart onto the kept size, and
     `bootcfg resolution forget` clears the refusal from 2.

Runs against a COPY of disk.img and reboots it several times.

POSITIVE CONTROL: make wm_login.c's trial_begin() return at once -- "the
login screen asks", "asks there" and the unanswered restart go red.

    python3 tools/tests/sweep/screentrial_test.py [--instance N]
"""

# A screen size tried at a restart on QXL (GRUB's VESA framebuffer):
# kept, refused by the firmware, left unanswered, and not set by a boot
# loader that sets none; and the login screen asking when automatic
# sign-in is off. Reboots its guest repeatedly, against a COPY of disk.img.
RUNNER = {"covers": "a screen size tried once: kept, refused, unanswered, not set, at the login screen"}


import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import copy_disk, poll  # noqa: E402
import install_grub  # noqa: E402
from gui_debug import DebugConsole  # noqa: E402
from pixel_probe import row_centred, row_gaps  # noqa: E402

HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
VM = toolpath.tool("vm.py")
GUI = toolpath.tool("gui_debug.py")


class Result:
    def __init__(self):
        self.fails = 0

    def check(self, what, ok, detail=""):
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}"
              + (f"\n          {detail}" if detail and not ok else ""))
        self.fails += 0 if ok else 1


def vm(inst, *args, timeout=180):
    p = subprocess.run([sys.executable, VM, "--instance", str(inst), *args], cwd=REPO,
                       capture_output=True, text=True, timeout=timeout)
    return p.stdout + p.stderr


def gui(inst, cmd):
    p = subprocess.run([sys.executable, GUI, os.path.join(REPO, f".vm.{inst}.serial"), cmd],
                       cwd=REPO, capture_output=True, text=True, timeout=30)
    return p.stdout + p.stderr


MARK = "/tmp/screentrial_test.old"   # ramfs: gone once the guest has rebooted


def screen(inst):
    """The size vesafb took this boot, or None while the guest is down or
    still the boot reboot() left."""
    try:
        out = vm(inst, "exec", f"ls {MARK}", "dmesg -n 4000", timeout=20)
    except subprocess.TimeoutExpired:
        return None
    if "no such file" not in out.split("--- dmesg")[0]:
        return None
    m = re.search(r'display: using "\w+" -- (\d+x\d+)', out)
    return m.group(1) if m else None


def wait_screen(inst, want, deadline=240):
    """Bounded: poll until a boot reports `want`."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < deadline:
        if screen(inst) == want:
            return True
        time.sleep(3)
    return False


def has_window(inst, title):
    """`gui windows` rows are `z  title  x y w h | ...`, the title unquoted."""
    return re.search(rf"^\s*\d+\s+{re.escape(title)}\s", gui(inst, "gui windows"), re.M) is not None


def wait_window(inst, title, deadline=60):
    t0 = time.monotonic()
    while time.monotonic() - t0 < deadline:
        if has_window(inst, title):
            return True
        time.sleep(1)
    return False


def login(inst):
    """`gui login`'s JSON (its last line that parses), or {}."""
    for ln in reversed(gui(inst, "gui login").splitlines()):
        try:
            return json.loads(ln)
        except ValueError:
            pass
    return {}


def control(state, name):
    return next((c for c in state.get("controls", []) if c.get("name") == name), None)


def question(inst):
    """The login screen up with the trial's Keep laid out, or {}."""
    st = login(inst)
    k = control(st, "trial_keep")
    return st if st.get("greeter") and k and k["w"] > 0 else {}


def wait_question(inst, deadline=60):
    return poll(lambda: question(inst), deadline, 1)


def field_back(inst):
    f = control(login(inst), "field")
    return bool(f and f["w"] > 0)


def pixel(inst, x, y):
    """(r, g, b) at x,y of a screendump, or None."""
    from PIL import Image
    path = os.path.join(tempfile.gettempdir(), f"screentrial_test.{inst}.png")
    vm(inst, "shot", path)
    try:
        return Image.open(path).convert("RGB").getpixel((x, y))
    except (OSError, IndexError):
        return None


def button_gaps(inst):
    """The Display window's room left and right of its buttons, the lowest thing in it."""
    from PIL import Image
    with DebugConsole(os.path.join(REPO, f".vm.{inst}.serial")) as dbg:
        dbg.settle()
        win = dbg.window("Display")
    path = os.path.join(tempfile.gettempdir(), f"screentrial_test.{inst}.png")
    vm(inst, "shot", path)
    c = win and win["content"]
    return row_gaps(Image.open(path).convert("RGB"), c, c["y"] + c["h"] - 24) if c else None


def reboot(inst):
    vm(inst, "exec", f"touch {MARK}")
    try:
        vm(inst, "exec", "reboot", timeout=30)
    except subprocess.TimeoutExpired:
        pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0)
    ap.add_argument("--disk", default=os.path.join(REPO, "disk.img"), help="the image to copy")
    a = ap.parse_args()
    inst = a.instance
    r = Result()
    tmp = tempfile.mkdtemp(prefix="screentrial_test_")
    disk = os.path.join(tmp, "disk.img")
    copy_disk(a.disk, disk)
    try:
        print("screentrial_test: booting a QXL guest that will reboot")
        out = vm(inst, "--disk", disk, "--vga", "qxl", "--reboot", "start", timeout=300)
        if "ready" not in out:
            print(f"screentrial_test: guest did not boot\n{out}")
            return 1
        base = screen(inst)
        r.check("QXL runs on GRUB's framebuffer at its own 1280x720", base == "1280x720", str(base))

        # 1. a trial, kept
        out = vm(inst, "exec", "bootcfg resolution 1024x768", "cat /boot/grub/grubenv")
        r.check("a size is set for the next boot only",
                "next boot only: 1024x768" in out and "toy_mode_try=1024x768" in out, out[-400:])
        reboot(inst)
        r.check("the next boot is 1024x768", wait_screen(inst, "1024x768"))
        r.check("and asks whether to keep it", wait_window(inst, "Display"))
        got = button_gaps(inst)
        r.check("its two buttons in the middle", row_centred(got), f"left and right {got}")
        gui(inst, "gui key 0x0a")   # Enter: Keep, the default
        time.sleep(2)
        out = vm(inst, "exec", "bootcfg resolution")
        r.check("Keep makes it every boot's size", "every boot   1024x768" in out, out[-400:])
        r.check("and the trial is answered", "a trial of" not in out, out[-400:])
        reboot(inst)
        r.check("the boot after is still 1024x768", wait_screen(inst, "1024x768"))
        time.sleep(5)
        r.check("and asks nothing", not has_window(inst, "Display"))

        # 2. a size the firmware does not offer
        vm(inst, "exec", "bootcfg resolution 1366x768")
        reboot(inst)
        r.check("an unoffered size comes up at GRUB's own size", wait_screen(inst, "1280x720"))
        r.check("and says so", wait_window(inst, "Display"))
        conf = vm(inst, "exec", "cat /etc/display.conf")
        r.check("the refusal is remembered", "firmware_refused=1366x768" in conf, conf[-300:])
        r.check("its countdown restarts onto the kept size", wait_screen(inst, "1024x768", 120))

        # 3. a trial nobody answers
        vm(inst, "exec", "bootcfg resolution 800x600")
        reboot(inst)
        r.check("an unanswered trial boots at its size", wait_screen(inst, "800x600"))
        r.check("asks", wait_window(inst, "Display"))
        r.check("and restarts by itself onto the kept size", wait_screen(inst, "1024x768", 120))
        out = vm(inst, "exec", "bootcfg resolution")
        r.check("which is still every boot's size", "every boot   1024x768" in out, out[-400:])

        # 4. behind the login screen
        vm(inst, "exec", "config set login.autologin ''")
        vm(inst, "exec", "bootcfg resolution 800x600")
        reboot(inst)
        r.check("with automatic sign-in off, the trial boots at its size", wait_screen(inst, "800x600"))
        st = wait_question(inst)
        r.check("the login screen asks, in place of the password",
                bool(st) and control(st, "field")["w"] == 0, json.dumps(st)[:300])
        r.check("and no Display window (no session to show one)", not has_window(inst, "Display"))
        keep = control(st, "trial_keep") if st else None
        if keep:
            # Inside the capsule, left of its word: the accent, not the backdrop.
            px = pixel(inst, keep["x"] + keep["h"] // 2 + 2, keep["cy"])
            back = pixel(inst, keep["x"] - 12, keep["cy"])
            r.check("Keep is drawn, in the accent", px is not None and px[2] > 130 and px[2] - px[0] > 40,
                    f"keep {px} beside {back}")
            r.check("...over a darker backdrop beside it (the control that should not change)",
                    back is not None and sum(back) < sum(px or (0, 0, 0)), f"{back}")
            gui(inst, "gui key 0x0a")
            # `gui login` is answered by the compositor's loop AFTER the key it queued.
            r.check("Enter answers nothing", bool(question(inst)))
            out = vm(inst, "exec", "bootcfg resolution")
            r.check("...and keeps nothing", "every boot   1024x768" in out, out[-300:])
            gui(inst, f"gui click {keep['cx']} {keep['cy']}")
            poll(lambda: field_back(inst), 20, 1)
            out = vm(inst, "exec", "bootcfg resolution", "cat /boot/grub/grubenv")
            r.check("Keep keeps it, from the login screen", "every boot   800x600" in out
                    and "toy_mode_tried=8" not in out, out[-400:])
            r.check("...and the password field comes back", field_back(inst))
        vm(inst, "exec", "bootcfg resolution 1024x768")
        reboot(inst)
        r.check("a trial at the login screen boots at its size", wait_screen(inst, "1024x768"))
        r.check("asks there", bool(wait_question(inst)))
        r.check("and, unanswered, restarts by itself onto the kept size", wait_screen(inst, "800x600", 120))
        vm(inst, "exec", "bootcfg resolution 1024x768")
        reboot(inst)
        wait_screen(inst, "1024x768")
        st = wait_question(inst)
        if st:
            gui(inst, f"gui click {control(st, 'trial_keep')['cx']} {control(st, 'trial_keep')['cy']}")
            poll(lambda: field_back(inst), 20, 1)
        vm(inst, "exec", "config set login.autologin user")
        out = vm(inst, "exec", "bootcfg resolution")
        r.check("(put back: 1024x768 kept, automatic sign-in on)", "every boot   1024x768" in out, out[-300:])

        # 5. a boot loader that sets no mode: every boot at one size, the
        # "firmware's own", whatever grubenv asks for
        vm(inst, "exec", "bootcfg resolution 1600x900", "sync")
        vm(inst, "stop")
        ok, why = install_grub.patch_grub_cfg(
            disk, lambda cfg: re.sub(r'set gfxpayload="\$\{toy_mode_now\}[^"]*"',
                                     "set gfxpayload=800x600", cfg), "noset")
        r.check("grub.cfg is pinned to 800x600", ok, why)
        out = vm(inst, "--disk", disk, "--vga", "qxl", "--reboot", "start", timeout=300)
        r.check("the pinned boot comes up at neither size", "ready" in out
                and wait_screen(inst, "800x600"), out[-300:])
        r.check("and says so", wait_window(inst, "Display"))
        log = vm(inst, "exec", "dmesg -n 4000")
        r.check("as a boot loader that set no mode",
                "screentrial: 1600x900 not set, boot loader set no mode" in log, log[-400:])
        out = vm(inst, "exec", "bootcfg resolution")
        r.check("greying nothing", "1600x900(refused)" not in out and "1366x768(refused)" in out,
                out[-400:])
        r.check("and the trial is answered", "a trial of" not in out, out[-400:])
        # Restart now, the default: the kept 1024x768 is not on screen. The
        # pinned loader brings the boot after up at 800x600 again.
        vm(inst, "exec", f"touch {MARK}")
        gui(inst, "gui key 0x0a")
        r.check("Restart now restarts", wait_screen(inst, "800x600"))
        out = vm(inst, "exec", "bootcfg resolution forget", "bootcfg resolution",
                 "cat /etc/display.conf")
        r.check("`forget` offers every size again",
                "every size is offered again" in out and "(refused)" not in out
                and "firmware_refused" not in out, out[-400:])
    finally:
        vm(inst, "stop")
        shutil.rmtree(tmp, ignore_errors=True)

    print(f"screentrial_test: {'PASS' if not r.fails else f'{r.fails} FAILED'}")
    return 1 if r.fails else 0


if __name__ == "__main__":
    sys.exit(main())
