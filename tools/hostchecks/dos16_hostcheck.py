#!/usr/bin/env python3
"""Check w16's DOS machine headless: real mode, the MZ loader, DOS's calls and the text screen.

WHAT IS UNDER TEST. The DOS half of userland/utils/w16/ (docs/design/dos-design.md,
stage 0): cpu16.c in REAL MODE (segments as paragraphs, the vector table, the
BOP host call), mz.c (the MZ header and .COM images), dos16.c (the MCB chain,
the PSP, the loader, INT 21h), bios16.c (the vectors' stubs, the teletype) and
vga16.c (the text screen as pixels), compiled with the host gcc beside
tools/w16/dos16_check.c, under AddressSanitizer and UBSan.

What it asserts:

  - REAL MODE's unit cases (dos16_check real): a segment is a paragraph, a word
    at offset FFFFh faults rather than wrapping, far transfers, INT through the
    vector table with IF cleared and IRET restoring it, a hooked vector chaining
    on, the BOP, LDS, SP wrapping in its segment, A20 reaching the HMA, a
    divide error through the program's own INT 0, SMSW with PE clear, a time
    slice that ends without a fault -- and protected mode's C4 C4 still
    undefined, never a BOP
  - the PARSER: `mz` prints each sample's header as an independent Python
    reading of the same bytes says it should
  - the PROGRAMS, run to their end with the screen read back as text:
    userland/utils/w16/samples/dos/hello.asm (.COM: INT 21h 09h, 30h, 40h, 02h,
    INT 10h's teletype), helloexe.asm (MZ: two relocations -- a data segment
    and a far call -- a stack only minalloc provides, the command tail from the
    PSP, errorlevel 7), tools/w16/dos/memtest.asm (shrink, an oversized ask
    failing with CF and BX, allocate, free, set, get and call a vector), a
    program calling a function w16 lacks, which must STOP naming it, and one
    dividing by zero with INT 0 unhooked, which must stop at its DIV
  - the SCREEN's pixels against the font itself (vgafont16.c, read here): a
    glyph in its colours, the ninth dot repeated for C4h and blank for B3h, a
    blinking character gone in the off phase, the cursor's scan lines
  - HOSTILE FILES: mutated and truncated copies of both samples through the
    parser, the loader and 20000 instructions -- a run either ends, stops or
    keeps running, and never touches memory outside what it was given

POSITIVE CONTROL (--positive-control): in copies of the sources, a real-mode
segment becomes sel << 3 (the unit cases must go red), the loader stops applying
relocations (helloexe's run must go red), a service's result stops reaching the
FLAGS the IRET restores (memtest must go red), the ninth dot is always blank (the
pixels must go red), and the parser stops bounding the relocation table by the
file (the fuzz must go red under ASan).

Needs gcc with ASan/UBSan and nasm.
"""

# w16's DOS machine headless: real mode, MZ/.COM, INT 21h, the screen; ASan/UBSan fuzz.
RUNNER = {
    "name": "dos16_host",
    "covers": "w16's DOS machine: real mode, the MZ loader, INT 21h, the text screen, fuzzed",
    "parallel": True,
}

import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = hostcheck.ROOT
W16 = "userland/utils/w16"
SOURCES = ["cpu16.c", "cpu16_x87.c", "jit16.c", "jit16_x86.c", "lin16.c", "mz.c", "dos16.c", "bios16.c",
           "pc16.c", "kbd16.c", "dosfs16.c", "vga16.c", "vgafont16.c"]
HEADERS = ["cpu16.h", "jit16.h", "jit16_internal.h", "lin16.h", "mz.h", "dos16.h", "dosfs16.h"]
SAMPLES = [f"{W16}/samples/dos/hello.asm", f"{W16}/samples/dos/helloexe.asm", f"{W16}/samples/dos/keys.asm",
           "tools/w16/dos/memtest.asm",
           "tools/w16/dos/keytest.asm", "tools/w16/dos/timertest.asm", "tools/w16/dos/filetest.asm"]

# (name, file, before, after, which check must go red)
CONTROLS = [
    ("a segment is sel << 3", "cpu16.c", "((uint32_t)seg << 4)", "((uint32_t)seg << 3)", "real"),
    ("relocations not applied", "dos16.c", "        wr16(d, a, (uint16_t)(rd16(d, a) + load));\n", "\n",
     "helloexe"),
    ("results miss the IRET's FLAGS", "bios16.c", "    uint8_t *f = cpu16_ptr(c, c->sreg[S_SS], (uint16_t)(c->r[R_SP].w + 4), 2, 1);",
     "    uint8_t *f = 0;", "memtest"),
    ("the ninth dot always blank", "vga16.c", "o[8] = in_cur || (ninth && (bits & 1)) ? ink : bg;",
     "o[8] = in_cur || (ninth && 0) ? ink : bg;", "pixels"),
    ("the relocation table unbounded", "mz.c", " || 4u * m->nrelocs > size - m->reloc_off", "", "fuzz"),
    ("INT 9 sends no EOI", "kbd16.c", "        if (w) buf_put(d, w);\n        break;\n    }\n    pc16_eoi(d);",
     "        if (w) buf_put(d, w);\n        break;\n    }", "keytest"),
    ("the PIT runs at twice its rate", "pc16.c", "#define PIT_HZ 1193182ull", "#define PIT_HZ 2386364ull", "timertest"),
    ("dup'd handles do not share a position", "dos16.c",
     "    int h = new_handle(d, (uint8_t)sft);\n    if (h < 0) return fail(d, E_TOO_MANY);",
     "    int fh = sft >= SFT_FILE ? w16_open_dos(\"TEST.TXT\", 1, 0, 0, 0) : -1;\n"
     "    int h = fh >= 5 ? adopt(d, (unsigned)fh) : new_handle(d, (uint8_t)sft);\n"
     "    if (h < 0) return fail(d, E_TOO_MANY);", "filetest"),
]

# name: (end, the screen's rows, the cursor, extra arguments)
EXPECT = {
    "hello": ("ended 0", ["Hello from DOS on SaunaOS!", "This is DOS 6.22!"], (2, 0)),
    "helloexe": ("ended 7", ["Hello from an MZ program!", "A far call through a relocation.", "Tail: one two"], (3, 0)),
    "memtest": ("ended 0", ["MEM OK"], (0, 6)),
    "keytest": ("ended 0", ["Type: hi!", "Got [hi!]", "Key 3B00", "Codes 000C ticks 0012"], (4, 0)),
    "timertest": ("ended 0", ["TIMER OK"], (1, 0)),
    "keys": ("ended 0", ["What is your name? ada", "Hello, ada!", "Press keys; Esc ends.", "Key 2D78 x", "Key 3B00",
                         "Bye."], (6, 0)),
    "filetest": ("ended 0", ["FILES OK"], (1, 0)),
}
ARGS = {
    "helloexe": ["one two"],
    # "hi!" (Shift and 1: four codes), Enter, F1: 12 scan codes; the wait after is 18 ticks, idle
    "keytest": ["--keys", "hi!\\r{f1}"],
    "keys": ["--keys", "ada\\rx{f1}\\e"],
}
# name: (emulated ms at least, at most, idle % at least) -- the clock is instructions, so these are exact
# up to the program's own few thousand instructions
TIMING = {
    "keytest": (1100, 1300, 95),
    "timertest": (500, 505, 95),
}


def build(tmp, control=None):
    srcs = [hostcheck.write(tmp, "dos16_check.c", open(os.path.join(ROOT, "tools/w16/dos16_check.c")).read())]
    for f in SOURCES:
        edits = [(control[2], control[3])] if control and control[1] == f else []
        srcs.append(hostcheck.stage(tmp, f"{W16}/{f}", edits=edits, apply=bool(edits), tool="dos16_hostcheck"))
    for h in HEADERS:
        hostcheck.stage(tmp, f"{W16}/{h}")
    hostcheck.stage(tmp, "kernel/include/abi/input_keys.h")
    # DOS's names and folders are cut to DOS's sizes on purpose (dosfs16.c), which -O1 warns of.
    flags = ["-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-format-truncation", "-fsanitize=address,undefined",
             "-fno-sanitize-recover=all"]
    return hostcheck.compile(tmp, "dos16_check", srcs, flags=flags, includes=[tmp], tool="dos16_hostcheck")


def assemble(tmp):
    out = {}
    for s in SAMPLES:
        name = os.path.splitext(os.path.basename(s))[0]
        exe = name in ("helloexe",)
        folder = os.path.join(tmp, name)               # each its own C:, so filetest's file is its own
        os.makedirs(folder, exist_ok=True)
        path = os.path.join(folder, name + (".exe" if exe else ".com"))
        subprocess.run(["nasm", "-f", "bin", os.path.join(ROOT, s), "-o", path], check=True)
        out[name] = path
    stop = os.path.join(tmp, "stop.com")
    with open(stop, "wb") as fh:
        fh.write(bytes([0xB4, 0x26, 0xCD, 0x21]))      # mov ah,26h; int 21h: create a PSP, not here
    out["stop"] = stop
    div = os.path.join(tmp, "div.com")
    with open(div, "wb") as fh:
        fh.write(bytes([0xB8, 0x01, 0x00, 0x30, 0xDB, 0xF6, 0xF3]))   # mov ax,1; xor bl,bl; div bl
    out["div"] = div
    return out


def expected_info(path):
    """What `mz` should print, read from the bytes here rather than by mz.c."""
    data = open(path, "rb").read()
    if data[:2] != b"MZ":
        return f"dos com\nload {len(data)} bytes at PSP:0100\nentry PSP:0100 stack PSP:fffe\n"
    (last, pages, nrel, hdr, mina, maxa, ss, sp, _, ip, cs, rel) = struct.unpack_from("<12H", data, 2)
    image = min(pages * 512 - ((512 - (last & 0x1FF)) if last & 0x1FF else 0), len(data)) - hdr * 16
    lines = [f"dos exe", f"load {image} bytes from file offset {hdr * 16:#x}",
             f"entry {cs:04x}:{ip:04x} stack {ss:04x}:{sp:04x}", f"alloc min {mina} max {maxa} paragraphs",
             f"relocs {nrel}"]
    for i in range(nrel):
        off, seg = struct.unpack_from("<HH", data, rel + 4 * i)
        lines.append(f"  reloc {seg:04x}:{off:04x}")
    return "\n".join(lines) + "\n"


def font():
    text = open(os.path.join(ROOT, W16, "vgafont16.c")).read()
    body = text[text.index("{") + 1:text.index("};")]
    vals = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})", body)]
    assert len(vals) == 4096
    return [vals[i * 16:i * 16 + 16] for i in range(256)]


def read_ppms(path):
    data = open(path, "rb").read()
    frames, at = [], 0
    while at < len(data):
        m = re.match(rb"P6\n(\d+) (\d+)\n255\n", data[at:])
        w, h = int(m.group(1)), int(m.group(2))
        at += m.end()
        frames.append((w, data[at:at + w * h * 3]))
        at += w * h * 3
    return frames


def pixel_checks(exe, tmp):
    """The made screen of dos16_check render: row 0 is A (1Fh), C4h (07h), B3h (07h), B (8Eh: blinking
    yellow), DBh (4Eh); the cursor is at row 1, column 0, scan lines 13-14."""
    out = os.path.join(tmp, "screen.ppm")
    if subprocess.run([exe, "render", out]).returncode:
        return ["render: the driver failed"]
    (w, lit), (_, off) = read_ppms(out)
    g = font()

    def px(frame, x, y):
        i = (y * w + x) * 3
        return tuple(frame[i:i + 3])

    fails = []
    white, blue, grey, black, yellow = (255, 255, 255), (0, 0, 170), (170, 170, 170), (0, 0, 0), (255, 255, 85)
    for y in range(16):                    # 'A' in white on blue, dot for dot
        for x in range(8):
            want = white if g[ord("A")][y] >> (7 - x) & 1 else blue
            if px(lit, x, y) != want:
                fails.append(f"pixels: 'A' row {y} dot {x} is {px(lit, x, y)}, not {want}")
                break
    row = next(y for y in range(16) if g[0xC4][y] & 1)       # the line of C4h reaches its 8th dot
    if px(lit, 9 + 8, row) != grey:
        fails.append("pixels: C4h's ninth dot is not repeated from its eighth (box lines would break)")
    rowb = next(y for y in range(16) if g[0xB3][y] & 0x18)
    if px(lit, 18 + 8, rowb) != black:
        fails.append("pixels: B3h's ninth dot is not blank (only C0h-DFh repeat it)")
    by = next(y for y in range(16) if g[ord("B")][y] & 0x40)
    if px(lit, 27 + 1, by) != yellow or px(off, 27 + 1, by) != black:
        fails.append("pixels: the blinking B is not lit then gone")
    if px(lit, 4, 16 + 13) != grey or px(lit, 8, 16 + 14) != grey or px(off, 4, 16 + 13) != black:
        fails.append("pixels: the cursor is not on scan lines 13-14 of its cell, blinking")
    return fails


def check(exe, files, tmp):
    fails = {}

    def fail(key, msg):
        fails.setdefault(key, []).append(msg)

    r = subprocess.run([exe, "real"], capture_output=True, text=True, errors="replace")
    if r.returncode:
        for ln in (r.stdout + r.stderr).splitlines()[:20]:
            fail("real", ln)
    else:
        print(f"  ok  real mode: {r.stdout.strip()} cases")

    for name in ("hello", "helloexe"):
        got = subprocess.run([exe, "mz", files[name]], capture_output=True, text=True, errors="replace").stdout
        if got != expected_info(files[name]):
            fail("mz", f"{name}: mz printed\n{got}not\n{expected_info(files[name])}")
        else:
            print(f"  ok  {name}: the header reads as Python reads it")

    for name, (end, rows, cursor) in EXPECT.items():
        args = [exe, "run", files[name]] + ARGS.get(name, [])
        out = subprocess.run(args, capture_output=True, text=True, errors="replace")
        want = [end, f"cursor {cursor[0]} {cursor[1]}"] + [f"row {i} {t}" for i, t in enumerate(rows)]
        got = [ln for ln in out.stdout.splitlines() if not ln.startswith("ms ")]
        timing = re.search(r"^ms (\d+) idle (\d+)%$", out.stdout, re.M)
        if out.returncode or got != want:
            fail(name, f"{name}: ran as\n  " + "\n  ".join(got + out.stderr.splitlines()[-5:]) +
                 "\nnot\n  " + "\n  ".join(want))
        elif name in TIMING and not (timing and TIMING[name][0] <= int(timing.group(1)) <= TIMING[name][1]
                                     and int(timing.group(2)) >= TIMING[name][2]):
            fail(name, f"{name}: took {timing.group(0) if timing else '?'}, not {TIMING[name][0]}-"
                       f"{TIMING[name][1]} ms with {TIMING[name][2]}% idle")
        else:
            print(f"  ok  {name}: {end}, the screen reads {rows[-1]!r}" +
                  (f", {timing.group(1)} ms {timing.group(2)}% idle" if name in TIMING else ""))

    out = subprocess.run([exe, "run", files["stop"]], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped unhandled interrupt at [0-9A-F]{4}:0102: INT 21h function 26h is not implemented$",
                     out, re.M):
        fail("stop", f"stop: a missing function did not stop the program by name:\n{out}")
    else:
        print("  ok  stop: INT 21h 26h stops the program, named, at its CS:IP")
    out = subprocess.run([exe, "run", files["div"]], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped unhandled interrupt at [0-9A-F]{4}:0105: divide error, and the program did not hook INT 0$",
                     out, re.M):
        fail("stop", f"div: an unhooked divide error did not stop the program at its DIV:\n{out}")
    else:
        print("  ok  div: an unhooked divide error goes through INT 0 and stops the program at its DIV")

    pf = pixel_checks(exe, tmp)
    for f in pf:
        fail("pixels", f)
    if not pf:
        print("  ok  pixels: a glyph dot for dot, the ninth dot, blinking text, the cursor")

    for name in ("hello", "helloexe"):
        fz = subprocess.run([exe, "fuzz", files[name], "3000", "11"], capture_output=True, text=True, errors="replace")
        if fz.returncode:
            why = [ln.strip() for ln in fz.stderr.splitlines() if "ERROR:" in ln or "runtime error" in ln]
            fail("fuzz", f"{name}: a mutated file faulted the host: " + (why[0] if why else f"exit {fz.returncode}"))
        else:
            print(f"  ok  {name}: {fz.stdout.strip()}, no fault")
    return fails


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="break each check's subject in a copy of the source; each check must go RED")
    args = ap.parse_args()
    if args.positive_control:
        red = []
        for ctl in CONTROLS:
            with tempfile.TemporaryDirectory() as tmp:
                files = assemble(tmp)
                exe = build(tmp, ctl)
                fails = check(exe, files, tmp)
                hit = ctl[4] in fails
                print(f"  {'RED  ' if hit else 'green'} {ctl[0]} -> {ctl[4]}")
                red.append(hit)
        print(f"dos16_hostcheck: positive control: {sum(red)} of {len(red)} RED")
        return 0 if all(red) else 1
    with tempfile.TemporaryDirectory() as tmp:
        files = assemble(tmp)
        exe = build(tmp)
        fails = check(exe, files, tmp)
    for key in fails:
        for f in fails[key]:
            print("  FAIL " + f)
    print(f"dos16_hostcheck: {'FAILED' if fails else 'PASS'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
