"""The words on a kernel failure screen (kernel/core/fail_screen.c), read
back from a screendump: a crash's, or the menu of a system that did not
start (fail_menu.c), whose marked row comes back as "> 1  Repair ...".

    lines = fail_screen.read(Image.open("shot.png"))   # None: no such screen

Exact, not OCR: the screen is drawn with the font baked into the kernel at
a few colours on a plain background, so every character cell is compared with
what the kernel would have drawn. The glyphs come out of font_ttf.c, by
compiling a few lines that print them.
"""
import functools
import os
import subprocess
import tempfile

import toolpath

REPO = os.path.dirname(toolpath.TOOLS)
BACK = (0x17, 0x1C, 0x28)
BANDS = {(0xA3, 0x26, 0x2E): "red", (0x9A, 0x5B, 0x12): "amber"}
INKS = ((255, 255, 255), (0xB4, 0xBC, 0xCC), (0xF0, 0xB4, 0x5A))

DUMP = r"""
#include <stdio.h>
#include "font_ttf.h"
int main(void) {
    static const int sizes[] = { FONT_SIZE_12, FONT_SIZE_16, FONT_SIZE_18, FONT_SIZE_24 };
    for (int i = 0; i < 4; i++) {
        const struct font_ttf_variant *f = &font_ttf_variants[sizes[i]];
        for (int c = 33; c < 127; c++) {
            const unsigned char *g = f->glyphs + font_ttf_slot((unsigned char)c) * f->w * f->h;
            printf("%d %d %d %d ", i, f->w, f->h, c);
            for (int k = 0; k < f->w * f->h; k++) printf("%02x", g[k]);
            putchar('\n');
        }
    }
}
"""


@functools.lru_cache(maxsize=None)
def fonts():
    """{12|16|18|24: (w, h, {char: alpha bytes})}"""
    with tempfile.TemporaryDirectory(prefix="failfont_") as d:
        src, exe = os.path.join(d, "dump.c"), os.path.join(d, "dump")
        with open(src, "w") as f:
            f.write(DUMP)
        inc = [f"-I{REPO}/kernel/include/{x}" for x in ("api", "abi", "kernel")]
        subprocess.run(["gcc", "-w", *inc, src, f"{REPO}/kernel/drivers/font_ttf.c", "-o", exe], check=True)
        out = subprocess.run([exe], check=True, capture_output=True, text=True).stdout
    res = {}
    for line in out.splitlines():
        i, w, h, c, a = line.split()
        size = (12, 16, 18, 24)[int(i)]
        res.setdefault(size, (int(w), int(h), {}))[2][chr(int(c))] = bytes.fromhex(a)
    return res


def _cells(size, back, inks):
    w, h, glyphs = fonts()[size]
    out = {bytes(back) * (w * h): " "}
    for ink in inks:
        lut = [bytes((back[k] * (255 - a) + ink[k] * a) // 255 for k in range(3)) for a in range(256)]
        for ch, alpha in glyphs.items():
            out.setdefault(b"".join(lut[a] for a in alpha), ch)
    return w, h, out


def _line(im, x0, y, cell):
    w, h, table = cell
    s = ""
    for x in range(x0, im.width - x0 - w + 1, w):
        ch = table.get(im.crop((x, y, x + w, y + h)).tobytes())
        if ch is None:
            return None
        s += ch
    return s.rstrip() or None


def read(im):
    """[title, line, line, ...], or None when this is not a failure screen."""
    im = im.convert("RGB")
    band = im.getpixel((im.width - 3, 3))
    if band not in BANDS:
        return None
    scale = 2 if im.height >= 2000 else 1
    if scale == 2:
        im = im.resize((im.width // 2, im.height // 2), 0)   # NEAREST: every pixel was drawn twice
    x0 = im.width * scale // 20 // scale
    tall = fonts()[24][1] * 2
    title = _line(im, x0, fonts()[24][1] // 2, _cells(24, band, INKS[:1]))
    size = 18 if im.height >= 1000 else 16 if im.height >= 700 else 12
    cell, out, y = _cells(size, BACK, INKS), [title or ""], tall
    w, h, marked = _cells(size, band, INKS[:1])
    marked[bytes(BACK) * (w * h)] = " "   # past the bar's end
    while y + cell[1] <= im.height:
        if im.getpixel((x0, y)) == band:
            s = _line(im, x0, y, (w, h, marked))
            s = s and "> " + s
        else:
            s = _line(im, x0, y, cell)
        if s:
            out.append(s)
        y += cell[1] if s else 1
    return out
