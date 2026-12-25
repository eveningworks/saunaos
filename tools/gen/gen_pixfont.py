#!/usr/bin/env python3
"""Turn a bitmap font's strikes into TrueType files whose outlines are pixels.

The Windows 95 theme's typeface: Wine's own stand-in for MS Sans Serif
(tools/gen/data/ms_sans_serif.sfd, LGPL 2.1 or later), a font drawn dot by
dot at 13, 16 and 20 pixels. SaunaOS draws only outline fonts, so each
strike becomes a .ttf in which one dot is one square of 64 units and the em
is the strike's height: at that size every edge lands on a pixel's and the
glyph comes out dot for dot, no grey.

  data/fonts/wine-sans.ttf             the 13 px strike, the face people pick
  data/fonts/strikes/wine-sans-16.ttf  what fontd loads instead at 16 px
  data/fonts/strikes/wine-sans-20.ttf  ...and at 20 px

Two tables say what the file is (ttf_open() reads both): `gasp` asks for no
grid-fitting and no grey at any size, and head's lowestRecPPEM is the
strike -- the size a whole multiple of which it is drawn at.

    python3 tools/gen/gen_pixfont.py            # write the files
    python3 tools/gen/gen_pixfont.py --check    # fail if they are stale
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO
SOURCE = os.path.join(REPO, "tools", "gen", "data", "ms_sans_serif.sfd")
FONTS = os.path.join(REPO, "data", "fonts")
UNIT = 64          # font units to a dot
FAMILY = "Wine Sans"
COPYRIGHT = ("Copyright (C) 2004 Huw D M Davies, Dmitry Timoshkov. LGPL 2.1 or later. "
             "Converted from Wine's ms_sans_serif.sfd.")


def ascii85(text):
    out = bytearray()
    i = 0
    while i < len(text):
        if text[i] == "z":
            out += b"\0\0\0\0"
            i += 1
            continue
        v = 0
        for c in text[i:i + 5]:
            v = v * 85 + ord(c) - 33
        out += (v & 0xFFFFFFFF).to_bytes(4, "big")
        i += 5
    return out


def read_strikes(path):
    """{height: (ascent, {codepoint: (advance, [row, ...])})}, a row being
    the set of inked columns and rows counted down from the ascent line."""
    strikes, glyphs, ascent = {}, None, 0
    with open(path, encoding="latin1") as f:
        lines = f.read().split("\n")
    i = 0
    while i < len(lines):
        m = re.match(r"BitmapFont: (\d+) \d+ (\d+)", lines[i])
        if m:
            glyphs, ascent = {}, int(m[2])
            strikes[int(m[1])] = (ascent, glyphs)
        elif lines[i].startswith("EndBitmapFont"):
            glyphs = None
        elif lines[i].startswith("BDFChar:") and glyphs is not None:
            cp, adv, x0, x1, y0, y1 = map(int, lines[i].split()[2:8])
            data = ""
            while i + 1 < len(lines) and not re.match(r"BDFChar:|EndBitmapFont|BDFRef", lines[i + 1]):
                i += 1
                data += lines[i]
            bits, stride, rows = ascii85(data), (x1 - x0) // 8 + 1, {}
            for r in range(y1 - y0 + 1):
                on = {x0 + c for c in range(x1 - x0 + 1)
                      if r * stride + c // 8 < len(bits) and bits[r * stride + c // 8] >> (7 - c % 8) & 1}
                if on:
                    rows[ascent - 1 - y1 + r] = on
            glyphs[cp] = (adv, rows)
        i += 1
    return strikes


def rects(rows):
    """The dots as rectangles: each row's runs, a run repeated by the next
    row joined to it. (x, y, w, h), y counted down."""
    done, open_ = [], {}
    for y in sorted(rows) + [None]:
        runs = {}
        if y is not None:
            xs = sorted(rows[y])
            start = prev = xs[0]
            for x in xs[1:] + [None]:
                if x != prev + 1 if x is not None else True:
                    runs[(start, prev - start + 1)] = y
                    start = x
                prev = x
        kept = {}
        for run, top in open_.items():
            if run in runs and y == top[1] + 1:
                kept[run] = (top[0], y)
            else:
                done.append((run[0], top[0], run[1], top[1] - top[0] + 1))
        for run in runs:
            kept.setdefault(run, (y, y))
        open_ = kept
    return sorted(done)


def glyf(rows, ascent):
    boxes = rects(rows) if rows else []
    if not boxes:
        return b"", 0, 0, 0
    pts, ends = [], []
    for x, y, w, h in boxes:
        l, r, t, b = x * UNIT, (x + w) * UNIT, (ascent - y) * UNIT, (ascent - y - h) * UNIT
        pts += [(l, b), (l, t), (r, t), (r, b)]     # clockwise: filled
        ends.append(len(pts) - 1)
    xs, ys = [p[0] for p in pts], [p[1] for p in pts]
    out = struct.pack(">hhhhh", len(ends), min(xs), min(ys), max(xs), max(ys))
    out += b"".join(struct.pack(">H", e) for e in ends) + struct.pack(">H", 0)
    out += bytes([1]) * len(pts)                     # on the curve, long deltas
    for axis in (xs, ys):
        at = 0
        for v in axis:
            out += struct.pack(">h", v - at)
            at = v
    return out + b"\0" * (-len(out) % 4), len(pts), len(ends), min(xs)


def cmap4(cps):
    """cps: sorted codepoints, glyph i+1 for the i-th."""
    segs = []
    for i, cp in enumerate(cps):
        if segs and cp == segs[-1][1] + 1:
            segs[-1][1] = cp
        else:
            segs.append([cp, cp, i + 1])
    segs.append([0xFFFF, 0xFFFF, 0])
    n = len(segs)
    p = 1 << (n.bit_length() - 1)
    body = struct.pack(">HHHH", n * 2, p * 2, p.bit_length() - 1, (n - p) * 2)
    body += b"".join(struct.pack(">H", s[1]) for s in segs) + b"\0\0"
    body += b"".join(struct.pack(">H", s[0]) for s in segs)
    body += b"".join(struct.pack(">H", (s[2] - s[0]) & 0xFFFF if s[2] else 1) for s in segs)
    body += b"\0\0" * n
    sub = struct.pack(">HHH", 4, len(body) + 6, 0) + body
    return struct.pack(">HHHHI", 0, 1, 3, 1, 12) + sub


def name_table(strike):
    names = {0: COPYRIGHT, 1: FAMILY, 2: "Regular", 3: "SaunaOS Wine Sans %d" % strike, 4: FAMILY,
             5: "Version 1.0", 6: "WineSans", 13: "GNU Lesser General Public License 2.1 or later",
             14: "https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html"}
    recs, data = b"", b""
    for k in sorted(names):
        s = names[k].encode("utf-16-be")
        recs += struct.pack(">HHHHHH", 3, 1, 0x409, k, len(s), len(data))
        data += s
    return struct.pack(">HHH", 0, len(names), 6 + len(recs)) + recs + data


def build(strike, ascent, glyphs):
    em, descent = strike * UNIT, (strike - ascent) * UNIT
    cps = sorted(cp for cp in glyphs if 32 <= cp < 0xFFFF)
    box = {y: ({1, 5} if 3 < y < ascent - 1 else {1, 2, 3, 4, 5}) for y in range(3, ascent)}
    order = [(7, box)] + [glyphs[cp] for cp in cps]          # .notdef first
    loca, body, hmtx, maxp, maxc = [0], b"", b"", 0, 0
    for adv, rows in order:
        g, np_, nc, lsb = glyf(rows, ascent)
        body += g
        loca.append(len(body))
        maxp, maxc = max(maxp, np_), max(maxc, nc)
        hmtx += struct.pack(">Hh", adv * UNIT, lsb)
    adv_max = max(a for a, _ in order) * UNIT
    first, last = cps[0], cps[-1]
    tables = {
        b"OS/2": struct.pack(">HhHHHhhhhhhhhhhh10sIIII4sHHHhhhHH", 3 + 0, adv_max // 2, 400, 5, 0, em // 2, em // 2, 0,
                             em // 8, em // 2, em // 2, 0, em // 3, UNIT, em // 4, 0, bytes([2, 11, 6, 4, 2, 2, 2, 2, 2, 4]),
                             3, 0, 0, 0, b"WINE", 0x40, first, last, ascent * UNIT, -descent, 0,
                             ascent * UNIT, descent) + struct.pack(">II", 1, 0) + struct.pack(">hhHHH", 0, 0, 0, 32, 0),
        b"cmap": cmap4(cps),
        b"gasp": struct.pack(">HHHH", 0, 1, 0xFFFF, 0),      # no grid-fitting, no grey
        b"glyf": body,
        b"head": struct.pack(">IIIIHHQQhhhhHHhhh", 0x10000, 0x10000, 0, 0x5F0F3CF5, 0x000B, em, 0, 0,
                             -em, -descent, 2 * em, ascent * UNIT, 0, strike, 2, 1, 0),
        b"hhea": struct.pack(">IhhhHhhhhhhhhhhhH", 0x10000, ascent * UNIT, -descent, 0, adv_max, 0, 0, adv_max,
                             1, 0, 0, 0, 0, 0, 0, 0, len(order)),
        b"hmtx": hmtx,
        b"loca": b"".join(struct.pack(">I", o) for o in loca),
        b"maxp": struct.pack(">IHHHHHHHHHHHHHH", 0x10000, len(order), maxp, maxc, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
        b"name": name_table(strike),
        b"post": struct.pack(">IIhhIIIII", 0x30000, 0, -UNIT, UNIT, 0, 0, 0, 0, 0),
    }
    n = len(tables)
    p = 1 << (n.bit_length() - 1)
    head = struct.pack(">IHHHH", 0x10000, n, p * 16, p.bit_length() - 1, (n - p) * 16)
    off, dir_, data, head_at = 12 + 16 * n, b"", b"", 0

    def total(b):
        b += b"\0" * (-len(b) % 4)
        return sum(struct.unpack(">%dI" % (len(b) // 4), b)) & 0xFFFFFFFF
    for tag in sorted(tables):
        t = tables[tag]
        if tag == b"head":
            head_at = off + len(data)
        dir_ += tag + struct.pack(">III", total(t), off + len(data), len(t))
        data += t + b"\0" * (-len(t) % 4)
    out = head + dir_ + data
    fix = (0xB1B0AFBA - total(out)) & 0xFFFFFFFF
    return out[:head_at + 8] + struct.pack(">I", fix) + out[head_at + 12:]


def files():
    out = {}
    for strike, (ascent, glyphs) in read_strikes(SOURCE).items():
        name = "wine-sans.ttf" if strike == 13 else "strikes/wine-sans-%d.ttf" % strike
        out[os.path.join(FONTS, name)] = build(strike, ascent, glyphs)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail if a file is stale; write nothing")
    args = ap.parse_args()
    stale = 0
    for path, data in sorted(files().items()):
        rel = os.path.relpath(path, REPO)
        try:
            with open(path, "rb") as f:
                same = f.read() == data
        except OSError:
            same = False
        if args.check:
            if not same:
                print("%s is stale: run tools/gen/gen_pixfont.py" % rel)
                stale = 1
        elif not same:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
            print("wrote %s (%d bytes)" % (rel, len(data)))
    return stale


if __name__ == "__main__":
    sys.exit(main())
