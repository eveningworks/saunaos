// voodoo_cases.c -- the Voodoo Graphics' drawing, pixel by pixel (`dos16_check voodoo`): the chip of
// userland/utils/w16/voodoo16_raster.c and voodoo16_tmu.c driven by its registers alone, with no DOS
// machine around it, and each pixel compared against a value worked out by hand in the comment beside
// it -- the triangle's coverage (the pixel-centre rule), the iterators (Gouraud and their wrap),
// depth, alpha blending, the 4x4 dither, fog, chroma key, the TMU (point, bilinear, perspective, the
// mipmap a gradient picks, the palette, NCC, the TMU's configuration texel), the float registers, an
// LFB write through the pixel pipeline, big triangles' rows split between two threads, and each span
// compiled for a mode against the generic one. Prints
// "ok N", or a FAIL line per case that went wrong. `voodoo-replay` replays a recording into the chip.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "voodoo16_internal.h"

static int v_fails, v_oks;

static void check(int ok, const char *what) {
    if (ok) v_oks++;
    else {
        v_fails++;
        printf("FAIL voodoo: %s\n", what);
    }
}

static void wr(struct voodoo16 *v, unsigned r, uint32_t d) {
    if (r >= R_TMU_FIRST) {
        voodoo16_tmu_write(&v->tmu0, r, d);
        return;
    }
    if (voodoo16_render_write(v, CHIP_FBI | CHIP_TMU0, r, d)) return;
    v->reg[r] = d;
    if (r == R_FBIINIT1 || r == R_FBIINIT2) voodoo16_recompute_memory(v);
}

static uint32_t flt(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

// A 640x480 card, two colour buffers and a depth buffer; drawing to the front buffer, which these read.
static struct voodoo16 *card(void) {
    struct voodoo16 *v = voodoo16_chip_new();
    if (!v) {
        printf("FAIL voodoo: no memory for the chip\n");
        exit(1);
    }
    wr(v, R_FBIINIT1, 10u << 4);                        // 10 tiles of 64: 640 pixels a row
    wr(v, R_FBIINIT2, 150u << 11);                      // 150 pages of 4 KiB a buffer
    wr(v, R_CLIPLR, 640);
    wr(v, R_CLIPY, 480);
    return v;
}

static uint16_t px(struct voodoo16 *v, int x, int y) { return v->fb[v->rgb[v->front] + y * v->rowpixels + x]; }
static uint16_t zpx(struct voodoo16 *v, int x, int y) { return v->fb[v->aux + y * v->rowpixels + x]; }
static uint16_t rgb565(unsigned r, unsigned g, unsigned b) { return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }
static unsigned x5(unsigned v) { return v << 3 | v >> 2; }

// A triangle by its vertices in whole pixels (12.4 in the registers).
static void tri(struct voodoo16 *v, int ax, int ay, int bx, int by, int cx, int cy) {
    wr(v, R_VERTEX_AX, (uint32_t)(ax * 16) & 0xFFFF), wr(v, R_VERTEX_AY, (uint32_t)(ay * 16) & 0xFFFF);
    wr(v, R_VERTEX_BX, (uint32_t)(bx * 16) & 0xFFFF), wr(v, R_VERTEX_BY, (uint32_t)(by * 16) & 0xFFFF);
    wr(v, R_VERTEX_CX, (uint32_t)(cx * 16) & 0xFFFF), wr(v, R_VERTEX_CY, (uint32_t)(cy * 16) & 0xFFFF);
    wr(v, R_TRIANGLE, 0);
}

static void coverage(void) {
    // (0,0) (4,0) (0,4): a pixel is drawn when its centre is inside, a centre on the right edge not --
    // rows 0, 1, 2 hold 3, 2 and 1 pixels, row 3 none (its centre (0.5, 3.5) is on the edge).
    struct voodoo16 *v = card();
    wr(v, R_FBZCOLORPATH, 2);                           // color1
    wr(v, R_FBZMODE, 1u << 9);                          // RGB writes
    wr(v, R_COLOR1, 0xFF0000);
    tri(v, 0, 0, 4, 0, 0, 4);
    int ok = 1;
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 6; x++) ok &= px(v, x, y) == (x + y < 3 ? 0xF800 : 0);
    check(ok, "a triangle's pixels are those whose centres it covers, the right edge's not");
    check(v->triangles == 1 && v->reg[R_PIXELSOUT] == 6, "six pixels out of one triangle (fbiPixelsOut)");
    // The same vertices in the other order (B, A, C): the same pixels.
    memset(v->fb, 0, FB_BYTES);
    tri(v, 4, 0, 0, 0, 0, 4);
    ok = 1;
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 6; x++) ok &= px(v, x, y) == (x + y < 3 ? 0xF800 : 0);
    check(ok, "the vertices' order changes no pixel");
    // Clipping: the clip rectangle [1,640) x [1,480) takes row 0 and column 0 away.
    memset(v->fb, 0, FB_BYTES);
    wr(v, R_CLIPLR, 1u << 16 | 640), wr(v, R_CLIPY, 1u << 16 | 480);
    wr(v, R_FBZMODE, 1u << 9 | 1);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == 0 && px(v, 1, 0) == 0 && px(v, 0, 1) == 0 && px(v, 1, 1) == 0xF800, "the clip rectangle");
    voodoo16_chip_free(v);
}

static void iterators(void) {
    // Gouraud: red 0 at A, dR/dX 16.0 (12.12): pixel x is red 16x, 5-6-5's red 2x.
    struct voodoo16 *v = card();
    wr(v, R_FBZCOLORPATH, 0);                           // the iterated colour, as it is
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_DRDX, 16u << 12);
    tri(v, 0, 0, 16, 0, 0, 16);
    int ok = 1;
    for (int x = 0; x < 15; x++) ok &= px(v, x, 0) == (uint16_t)(2 * x) << 11;
    check(ok, "red rises 16 a pixel from A: 5-6-5's red 2x");
    check(px(v, 15, 0) == 0, "row 0 ends at pixel 14");
    // 256.0 is 0xFF, -1/4096 is 0 and 300.0 is 44 (the SST-1's wrap); bit 28, the Voodoo 2's clamp,
    // changes nothing.
    wr(v, R_DRDX, 0);
    wr(v, R_STARTR, 256u << 12);
    wr(v, R_STARTG, 0xFFFFFF);
    wr(v, R_STARTB, (uint32_t)(300 << 12) & 0xFFFFFF);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == rgb565(255, 0, 300 & 0xFF), "256.0 is 255, -1/4096 is 0, 300.0 wraps to 44");
    wr(v, R_FBZCOLORPATH, 1u << 28);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == rgb565(255, 0, 300 & 0xFF), "fbzColorPath bit 28 (the Voodoo 2's clamp) changes nothing");
    voodoo16_chip_free(v);

    // The float registers: the same triangle as coverage()'s through fvertex and fstartR.
    v = card();
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_FVERTEX_AX, flt(0)), wr(v, R_FVERTEX_AX + 1, flt(0)), wr(v, R_FVERTEX_AX + 2, flt(4));
    wr(v, R_FVERTEX_AX + 3, flt(0)), wr(v, R_FVERTEX_AX + 4, flt(0)), wr(v, R_FVERTEX_AX + 5, flt(4));
    wr(v, R_STARTR + 0x20, flt(255));
    wr(v, R_FTRIANGLE, 0);
    ok = 1;
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 6; x++) ok &= px(v, x, y) == (x + y < 3 ? 0xF800 : 0);
    check(ok && v->reg[R_STARTR] == 255u << 12, "float vertices and fstartR: 12.4 and 12.12, the same pixels");
    voodoo16_chip_free(v);
}

static void depth(void) {
    // Depth LESS, writing it: cleared to 8000h; red at Z 4000h passes, green at 6000h fails, blue at
    // 2000h passes.
    struct voodoo16 *v = card();
    wr(v, R_ZACOLOR, 0x8000);
    wr(v, R_FBZMODE, 1u << 10);
    wr(v, R_FASTFILL, 0);
    wr(v, R_FBZCOLORPATH, 2);
    wr(v, R_FBZMODE, 1u << 9 | 1u << 10 | 1u << 4 | 1u << 5);
    static const uint32_t col[3] = {0xFF0000, 0x00FF00, 0x0000FF}, z[3] = {0x4000, 0x6000, 0x2000};
    static const uint16_t want[3] = {0xF800, 0xF800, 0x001F}, wantz[3] = {0x4000, 0x4000, 0x2000};
    for (int i = 0; i < 3; i++) {
        wr(v, R_COLOR1, col[i]);
        wr(v, R_STARTZ, z[i] << 12);
        tri(v, 0, 0, 4, 0, 0, 4);
        char what[80];
        snprintf(what, sizeof what, "depth LESS, triangle %d: pixel %04x, depth %04x", i, px(v, 0, 0), zpx(v, 0, 0));
        check(px(v, 0, 0) == want[i] && zpx(v, 0, 0) == wantz[i], what);
    }
    check(v->reg[R_ZFUNCFAIL] == 6, "fbiZfuncFail counts the green triangle's six pixels");
    voodoo16_chip_free(v);
}

static void blend_and_dither(void) {
    // White at alpha 80h over black, src alpha / 1 - src alpha: 255 * 129 >> 8 = 128 each, 8410h.
    struct voodoo16 *v = card();
    wr(v, R_FBZCOLORPATH, 2 | 2u << 2);                 // RGB and alpha from color1
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_COLOR1, 0x80FFFFFF);
    wr(v, R_ALPHAMODE, 1u << 4 | 1u << 8 | 5u << 12);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == 0x8410, "alpha blending: white at 80h over black is 8410h");
    // Again over that: 8410h reads back as (132, 130, 132), so red (255 * 129 + 132 * 128) >> 8 = 194
    // and green (255 * 129 + 130 * 128) >> 8 = 193 -- C618h.
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == 0xC618, "alpha blending over the last result: the destination as 5-6-5 expands it");
    voodoo16_chip_free(v);

    // fastfill 808080h through the 4x4 dither: (0,0) has 0, so red (256 - 8 + 1 + 0) >> 4 = 15 and green
    // (512 - 8 + 2) >> 4 = 31 (7BEFh); (1,0) has 8: 16 and 32 (8410h); (0,1) has 12: 16 and 32.
    v = card();
    wr(v, R_COLOR1, 0x808080);
    wr(v, R_FBZMODE, 1u << 9 | 1u << 8);
    wr(v, R_FASTFILL, 0);
    check(px(v, 0, 0) == 0x7BEF && px(v, 1, 0) == 0x8410 && px(v, 0, 1) == 0x8410 && px(v, 2, 2) == 0x7BEF,
          "fastfill's 4x4 dither of 808080h");
    voodoo16_chip_free(v);
}

static void fog_and_chroma(void) {
    // Black fog by iterated alpha 127: white + (black - white) * 128 >> 8 = 127, 7BEFh. (MAME clamps the
    // product before adding it back, which leaves the white; the chip darkens.)
    struct voodoo16 *v = card();
    wr(v, R_FBZCOLORPATH, 2);
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_COLOR1, 0xFFFFFF);
    wr(v, R_STARTA, 127u << 12);
    wr(v, R_FOGCOLOR, 0);
    wr(v, R_FOGMODE, 1 | 1u << 3);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == 0x7BEF, "black fog by iterated alpha 127 halves white");
    // The fog table: W 1/16's float is 4000h (exponent 3, mantissa 0), entry 16 and no delta; its blend
    // 64, the rest 200: white + (0 - 255) * 65 >> 8 = 190.
    for (unsigned i = 0; i < 32; i++) wr(v, R_FOGTABLE + i, i == 8 ? 64u << 8 | 200u << 24 : 200u << 8 | 200u << 24);
    wr(v, R_STARTW, 1u << 26);                          // 1/16 in 2.30
    wr(v, R_FOGMODE, 1);
    tri(v, 0, 0, 4, 0, 0, 4);
    unsigned c = 255 + ((0 - 255) * 65 >> 8);
    check(px(v, 0, 0) == rgb565(c, c, c), "the fog table's blend at W's float");
    voodoo16_chip_free(v);

    // Chroma key: color1 the key, nothing drawn; one bit off, drawn.
    v = card();
    wr(v, R_FBZCOLORPATH, 2);
    wr(v, R_FBZMODE, 1u << 9 | 1u << 1);
    wr(v, R_CHROMAKEY, 0x123456);
    wr(v, R_COLOR1, 0xFF123456);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == 0 && v->reg[R_CHROMAFAIL] == 6, "chroma key: the key colour is not drawn");
    wr(v, R_COLOR1, 0xFF123457);
    tri(v, 0, 0, 4, 0, 0, 4);
    check(px(v, 0, 0) == rgb565(0x12, 0x34, 0x57), "chroma key: another colour is");
    voodoo16_chip_free(v);
}

// textureMode for the texel as it is: other zeroed, nothing multiplied, the local colour and alpha added.
#define TC_LOCAL (1u << 12 | 1u << 18 | 1u << 21 | 1u << 27)
#define FMT(n) ((uint32_t)(n) << 8)
#define LOD(min, max) ((uint32_t)(min) * 4 | (uint32_t)(max) * 4 << 6)

// A 16-bit texel download: LOD `lod`, texels (s, t) and (s + 1, t).
static void tex16(struct voodoo16 *v, unsigned lod, unsigned s, unsigned t, uint16_t a, uint16_t b) {
    uint32_t o = lod << 15 | t << 7 | s >> 1;
    voodoo16_texture_write(v, o * 4, (uint32_t)a | (uint32_t)b << 16, 0xFFFFFFFFu);
}

static uint16_t texel_st(unsigned s, unsigned t) { return (uint16_t)((s * 4) << 11 | (t * 8) << 5 | 31); }

static void textured(struct voodoo16 *v, uint32_t s0, uint32_t dsdx, uint32_t t0, uint32_t dtdy) {
    wr(v, R_FBZCOLORPATH, 1 | 1u << 2 | 1u << 27);      // RGB and alpha from the texture
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_STARTS, s0), wr(v, R_DSDX, dsdx), wr(v, R_DSDY, 0);
    wr(v, R_STARTT, t0), wr(v, R_DTDX, 0), wr(v, R_DTDY, dtdy);
    tri(v, 0, 0, 16, 0, 0, 16);
}

static void texture(void) {
    // An 8x8 5-6-5 texture as LOD 5 of a 256 chain, texel (s, t) red 4s, green 8t, blue 31. S and T
    // are in LOD 0's texels, 14.18: 32 a pixel is one texel at LOD 5, and 16 starts at its centre.
    struct voodoo16 *v = card();
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL);
    wr(v, R_TLOD, LOD(5, 5));
    for (unsigned t = 0; t < 8; t++)
        for (unsigned s = 0; s < 8; s += 2) tex16(v, 5, s, t, texel_st(s, t), texel_st(s + 1, t));
    textured(v, 16u << 18, 32u << 18, 16u << 18, 32u << 18);
    int ok = 1;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) ok &= px(v, x, y) == texel_st((unsigned)x, (unsigned)y);
    check(ok, "point sampling: pixel (x, y) is texel (x, y) of an 8x8 texture at LOD 5");
    // The texture combine's own arithmetic: the same with its RGB output inverted (bit 20).
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL | 1u << 20);
    textured(v, 16u << 18, 32u << 18, 16u << 18, 32u << 18);
    check(px(v, 3, 2) == (uint16_t)(texel_st(3, 2) ^ 0xFFFF), "the texture combine inverts its output");
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL);
    // A 16-bit store into texture memory writes its own texel, not the dword's other.
    voodoo16_texture_write(v, (5u << 15 | 2u << 7) * 4, 0xF8000000u, 0xFFFF0000u);
    textured(v, 16u << 18, 32u << 18, 16u << 18, 32u << 18);
    check(px(v, 0, 2) == texel_st(0, 2) && px(v, 1, 2) == 0xF800, "a word into texture memory keeps the other word");
    tex16(v, 5, 0, 2, texel_st(0, 2), texel_st(1, 2));
    // W of zero (the divide infinite) and a negative LOD bias: no undefined arithmetic (UBSan aborts).
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL | 1 | 3u << 1);
    wr(v, R_TLOD, LOD(5, 5) | 0x3Cu << 12);
    wr(v, R_STARTW, 0), wr(v, R_DWDX, 0), wr(v, R_DWDY, 0);
    textured(v, 16u << 18, 32u << 18, 16u << 18, 32u << 18);
    check(1, "W zero and a negative LOD bias draw without undefined arithmetic");
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL);
    wr(v, R_TLOD, LOD(5, 5));
    // Wrapped: S starting 8 texels on is the same picture.
    memset(v->fb, 0, FB_BYTES);
    textured(v, (16u + 256) << 18, 32u << 18, 16u << 18, 32u << 18);
    check(px(v, 3, 2) == texel_st(3, 2), "S wraps at the texture's width");
    // Bilinear halfway between texels 0 and 1 of row 0: S 1.0 texel (32), T at row 0's centre (16).
    // Red halfway from 0 to x5(4) = 33 is 16 (5-6-5 red 2), blue 255 either side: 101Fh.
    memset(v->fb, 0, FB_BYTES);
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL | 3u << 1 | 3u << 6);   // bilinear both ways, clamped
    textured(v, 32u << 18, 0, 16u << 18, 0);
    check(px(v, 0, 0) == rgb565(x5(4) >> 1, 0, 255), "bilinear: halfway between two texels");
    check(px(v, 0, 0) == 0x101F, "bilinear: 101Fh");
    // Perspective: W 0.5 at every pixel, S and T written times W -- the same pixels as point sampling.
    memset(v->fb, 0, FB_BYTES);
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL | 1);
    wr(v, R_STARTW, 1u << 29), wr(v, R_DWDX, 0), wr(v, R_DWDY, 0);
    textured(v, 8u << 18, 16u << 18, 8u << 18, 16u << 18);
    int okp = 1;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) okp &= px(v, x, y) == texel_st((unsigned)x, (unsigned)y);
    check(okp, "perspective: S/W and T/W at W 0.5, and the LOD from W");
    voodoo16_chip_free(v);

    // Mipmaps: a chain of LODs 0-8, LOD 5 all red, LOD 6 all green. 32 texels a pixel picks LOD 5,
    // 64 LOD 6 -- each found where the chain puts it after the LODs before it.
    v = card();
    wr(v, R_TEXMODE, FMT(10) | TC_LOCAL);
    wr(v, R_TLOD, LOD(0, 8));
    for (unsigned t = 0; t < 8; t++)
        for (unsigned s = 0; s < 8; s += 2) tex16(v, 5, s, t, 0xF800, 0xF800);
    for (unsigned t = 0; t < 4; t++)
        for (unsigned s = 0; s < 4; s += 2) tex16(v, 6, s, t, 0x07E0, 0x07E0);
    textured(v, 16u << 18, 32u << 18, 16u << 18, 32u << 18);
    check(px(v, 1, 1) == 0xF800, "a gradient of 32 texels a pixel samples LOD 5");
    textured(v, 32u << 18, 64u << 18, 32u << 18, 64u << 18);
    check(px(v, 1, 1) == 0x07E0, "a gradient of 64 samples LOD 6");
    check(v->tmu0.tex.lodoffset[6] == (65536u + 16384 + 4096 + 1024 + 256 + 64) * 2, "LOD 6 starts after LODs 0-5");
    voodoo16_chip_free(v);
}

static void tables(void) {
    // The palette: NCC table 0's I1 (reg 5) with bit 31 writes entry (1 << 1) | 1 = 3; a 4x4 P8 texture
    // (LOD 6) of 3s draws 123456h, 5-6-5 11AAh. An 8-bit dword is four texels, at S/2.
    struct voodoo16 *v = card();
    wr(v, R_NCC + 5, 0x80000000u | 1u << 24 | 0x123456);
    wr(v, R_TEXMODE, FMT(5) | TC_LOCAL);
    wr(v, R_TLOD, LOD(6, 6));
    for (unsigned t = 0; t < 4; t++) voodoo16_texture_write(v, (6u << 15 | t << 7) * 4, 0x03030303, 0xFFFFFFFFu);
    textured(v, 32u << 18, 64u << 18, 32u << 18, 64u << 18);
    check(px(v, 0, 0) == 0x11AA && px(v, 3, 3) == 0x11AA, "a P8 texture through the palette");
    // NCC: Y3 100, I1 (+10, -5, 0), Q2 (0, +20, -30); texel (3 << 4) | (1 << 2) | 2 is (110, 115, 70).
    wr(v, R_NCC + 0, 100u << 24);
    wr(v, R_NCC + 5, 10u << 18 | (0x1FFu & (uint32_t)-5) << 9);
    wr(v, R_NCC + 10, 20u << 9 | (0x1FFu & (uint32_t)-30));
    wr(v, R_TEXMODE, FMT(1) | TC_LOCAL);
    uint32_t i = 3u << 4 | 1u << 2 | 2;
    for (unsigned t = 0; t < 4; t++) voodoo16_texture_write(v, (6u << 15 | t << 7) * 4, i * 0x01010101u, 0xFFFFFFFFu);
    textured(v, 32u << 18, 64u << 18, 32u << 18, 64u << 18);
    check(px(v, 1, 1) == rgb565(110, 115, 70), "an NCC texel: Y plus I plus Q");
    // The TMU's configuration (trexInit1 bit 18): the texel is 11h, blue only -- 5-6-5 0002h.
    wr(v, R_TREXINIT1, 1u << 18);
    textured(v, 32u << 18, 64u << 18, 32u << 18, 64u << 18);
    check(px(v, 1, 1) == 0x0002, "trexInit1 bit 18: the texel is the TMU's configuration");
    voodoo16_chip_free(v);
}

// Big triangles drawn with their rows split between two threads (voodoo16_split_start(), as the window
// draws) leave exactly the frame buffer one thread leaves: Gouraud, depth and a filtered texture, many
// triangles overlapping in depth so each pixel's order matters.
static void split_rows(void) {
    struct voodoo16 *one = card(), *two = card();
    if (voodoo16_split_start(two) < 0) {
        printf("FAIL voodoo: no helper thread\n");
        v_fails++;
        return;
    }
    struct voodoo16 *both[2] = {one, two};
    for (int i = 0; i < 2; i++) {
        struct voodoo16 *v = both[i];
        wr(v, R_ZACOLOR, 0xFFFF);
        wr(v, R_FBZMODE, 1u << 10);
        wr(v, R_FASTFILL, 0);
        wr(v, R_TEXMODE, FMT(10) | TC_LOCAL | 3u << 1);
        wr(v, R_TLOD, LOD(5, 5));
        for (unsigned t = 0; t < 8; t++)
            for (unsigned s2 = 0; s2 < 8; s2 += 2) tex16(v, 5, s2, t, texel_st(s2, t), texel_st(s2 + 1, t));
        wr(v, R_FBZCOLORPATH, 1 | 1u << 4 | 1u << 10 | 1u << 13 | 1u << 27);   // texel x iterated colour
        wr(v, R_FBZMODE, 1u << 9 | 1u << 10 | 1u << 4 | 1u << 5 | 1u << 8);    // depth LESS, dithered
        for (int n = 0; n < 40; n++) {
            wr(v, R_STARTR, (uint32_t)(40 + n * 5) << 12), wr(v, R_DRDX, 1u << 11), wr(v, R_DRDY, 0);
            wr(v, R_STARTG, 200u << 12), wr(v, R_DGDY, (uint32_t)(-(1 << 10)) & 0xFFFFFF);
            wr(v, R_STARTB, 128u << 12);
            wr(v, R_STARTZ, (uint32_t)(0x8000 - n * 300 + (n % 7) * 900) << 12);
            wr(v, R_DZDX, (uint32_t)((n % 3) - 1) << 14);
            wr(v, R_STARTS, (uint32_t)(n * 11) << 18), wr(v, R_DSDX, 9u << 16), wr(v, R_DSDY, 3u << 16);
            wr(v, R_STARTT, 0), wr(v, R_DTDX, 2u << 16), wr(v, R_DTDY, 7u << 16);
            tri(v, 10 + n * 7, 5 + n * 3, 400 - n * 5, 30 + n * 4, 60 + n * 3, 300 + n * 2);
        }
    }
    check(!memcmp(one->fb, two->fb, FB_BYTES) && one->reg[R_PIXELSOUT] == two->reg[R_PIXELSOUT] &&
          one->reg[R_ZFUNCFAIL] == two->reg[R_ZFUNCFAIL] && one->reg[R_PIXELSOUT] > 100000,
          "big triangles' rows on two threads: the same pixels, depth and counters as on one");
    voodoo16_chip_free(one);
    voodoo16_chip_free(two);
}

// The compiled spans (voodoo16_modes.h): each listed mode, random triangles over random buffers, a
// random texture, palette and fog table, drawn once through its compiled span and once through the
// generic one -- the same pixels, depth and counters, and every pixel the compiled span's.
static uint64_t g_rng;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}

static void mode_scene(struct voodoo16 *v, const struct voodoo16_mode *m, uint64_t seed) {
    g_rng = seed;
    for (size_t i = 0; i < FB_PIXELS; i++) v->fb[i] = (uint16_t)rnd();
    for (size_t i = 0; i < TMU_BYTES; i++) v->tmu0.ram[i] = (uint8_t)(rnd() & 0x8F);   // texels repeat, the key hits; 1555's alpha both ways
    for (int i = 0; i < 256; i++) v->tmu0.palette[0][i] = rnd() | 0xFF000000u, v->tmu0.palette[1][i] = rnd();
    for (unsigned i = 0; i < 32; i++) wr(v, R_FOGTABLE + i, rnd());
    wr(v, R_FBIINIT3, 479u << 22);                     // Y's origin at the bottom, for fbzMode bit 17
    wr(v, R_FBZMODE, m->fbzmode), wr(v, R_FBZCOLORPATH, m->fbzcp), wr(v, R_ALPHAMODE, m->alphamode);
    wr(v, R_FOGMODE, m->fogmode), wr(v, R_TEXMODE, m->texmode);
    wr(v, R_TLOD, LOD(rnd() % 9, 8)), wr(v, R_TEXBASE, rnd() & 0x7FFFF);
    wr(v, R_ZACOLOR, rnd()), wr(v, R_COLOR0, rnd()), wr(v, R_COLOR1, rnd()), wr(v, R_FOGCOLOR, rnd());
    wr(v, R_CHROMAKEY, v->tmu0.palette[0][rnd() & 15]), wr(v, R_STIPPLE, rnd());
    for (int n = 0; n < 30; n++) {
        static const unsigned start[] = {R_STARTR, R_STARTG, R_STARTB, R_STARTA, R_STARTZ};
        static const unsigned dx[] = {R_DRDX, R_DGDX, R_DBDX, R_DADX, R_DZDX};
        static const unsigned dy[] = {R_DRDY, R_DGDY, R_DBDY, R_DADY, R_DZDY};
        for (int c = 0; c < 5; c++) {
            wr(v, start[c], c == 4 ? rnd() << 4 : rnd() & 0xFFFFFF);   // Z 20.12, the colours 12.12
            wr(v, dx[c], (uint32_t)((int32_t)(rnd() & 0x3FFF) - 0x2000) << (c == 4 ? 8 : 0) & (c == 4 ? ~0u : 0xFFFFFF));
            wr(v, dy[c], (uint32_t)((int32_t)(rnd() & 0x3FFF) - 0x2000) << (c == 4 ? 8 : 0) & (c == 4 ? ~0u : 0xFFFFFF));
        }
        wr(v, R_STARTS, rnd() & 0x3FFFFFF), wr(v, R_DSDX, rnd() % 0x80000 - 0x40000), wr(v, R_DSDY, rnd() % 0x80000 - 0x40000);
        wr(v, R_STARTT, rnd() & 0x3FFFFFF), wr(v, R_DTDX, rnd() % 0x80000 - 0x40000), wr(v, R_DTDY, rnd() % 0x80000 - 0x40000);
        wr(v, R_STARTW, n % 10 ? (1u << 26) + (rnd() & 0x3FFFFFF) : (uint32_t)-(int32_t)(rnd() & 0xFFFFFF));   // a few W < 0
        wr(v, R_DWDX, rnd() % 0x20000 - 0x10000), wr(v, R_DWDY, rnd() % 0x20000 - 0x10000);
        int x = (int)(rnd() % 600), y = (int)(rnd() % 440);
        // Some whose wide first row stays at the texture's corner while W falls: the same four texels'
        // place in one mipmap level after another.
        if (n % 5 == 1) {
            wr(v, R_STARTS, 0), wr(v, R_STARTT, 0), wr(v, R_DSDX, 0), wr(v, R_DTDX, 0);
            wr(v, R_STARTW, 1u << 26), wr(v, R_DWDX, (uint32_t)-0x5B000);
            tri(v, x, y, x + 160, y, x, y + 40);
            continue;
        }
        tri(v, x, y, x + (int)(rnd() % 200) - 60, y + (int)(rnd() % 60), x + (int)(rnd() % 120) - 60,
            y + (int)(rnd() % 160));
    }
}

static void compiled_modes(void) {
    const struct voodoo16_mode *modes;
    unsigned n = voodoo16_modes(&modes);
    int bad = 0, all = 1;
    for (unsigned i = 0; i < n; i++) {
        struct voodoo16 *fast = card(), *slow = card();
        mode_scene(fast, &modes[i], 0x9E3779B97F4A7C15ull + i);
        voodoo16_generic_only = 1;
        mode_scene(slow, &modes[i], 0x9E3779B97F4A7C15ull + i);
        voodoo16_generic_only = 0;
        static const unsigned regs[] = {R_PIXELSIN, R_CHROMAFAIL, R_ZFUNCFAIL, R_AFUNCFAIL, R_PIXELSOUT};
        int same = !memcmp(fast->fb, slow->fb, FB_BYTES);
        for (unsigned r = 0; r < sizeof regs / sizeof regs[0]; r++) same &= fast->reg[regs[r]] == slow->reg[regs[r]];
        if (!same) {
            printf("FAIL voodoo: mode %u (fbzMode %05x fbzColorPath %08x) compiled draws other pixels than generic\n", i,
                   modes[i].fbzmode, modes[i].fbzcp);
            bad = 1;
        }
        all &= fast->pixels > 1000 && fast->table_pixels == fast->pixels && !fast->generic_pixels &&
               slow->generic_pixels == slow->pixels && !slow->table_pixels;
        voodoo16_chip_free(fast);
        voodoo16_chip_free(slow);
    }
    check(!bad, "each compiled mode draws what the generic span draws");
    check(n && all, "each compiled mode's scene draws over a thousand pixels, all through its compiled span");
}

static void lfb_pipeline(void) {
    // An LFB pixel through the pipeline: white at alpha 80h blended over black, as blend_and_dither().
    struct voodoo16 *v = card();
    wr(v, R_FBZMODE, 1u << 9);
    wr(v, R_ALPHAMODE, 1u << 4 | 1u << 8 | 5u << 12);
    uint16_t *row = v->fb + v->rgb[v->front] + 7 * v->rowpixels;
    voodoo16_lfb_pixel(v, row, 0, 5, 7, 0x80FFFFFF, 0);
    check(px(v, 5, 7) == 0x8410 && px(v, 4, 7) == 0, "an LFB write through the pipeline blends");
    voodoo16_chip_free(v);
}

// The report of the modes no span is compiled for: a game's own names, most pixels first, each line
// one voodoo16_modes.h takes (its five words those the triangle was drawn in).
static void missed_report(void) {
    struct voodoo16_mode few = {0x84321, 0x0400003a, 0x45110, 0x02, 0}, many = {0x84321, 0x0400003a, 0x45110, 0x03, 0};
    char got[2048];
    struct voodoo16 *v = card();
    mode_scene(v, &few, 1);
    mode_scene(v, &many, 1);
    mode_scene(v, &many, 2);
    FILE *f = tmpfile();
    if (!f) { check(0, "a temporary file for the report"); return; }
    voodoo16_write_missed(v, "/home/user/DOS/My Game/START.BAT", f);
    rewind(f);
    got[fread(got, 1, sizeof got - 1, f)] = 0;
    fclose(f);
    const char *pa = strstr(got, "\nVOODOO16_MODE(my_game_1, 0x84321, 0x0400003a, 0x45110, 0x03, 0x00000000)   // "),
               *pb = strstr(got, "\nVOODOO16_MODE(my_game_2, 0x84321, 0x0400003a, 0x45110, 0x02, 0x00000000)   // ");
    check(v->nmissed == 2 && pa && pb && pa < pb && strstr(got, "drew 0.0%"),
          "the report names each missing mode as a line for the table, most pixels first");
    voodoo16_chip_free(v);
}

// The picture on the monitor folded into `hash` (FNV-1a), row by row as the video scans it out.
static uint64_t fold_picture(const struct voodoo16 *v, uint64_t hash) {
    if (!v->rowpixels || v->rgb[v->front] >= FB_PIXELS) return hash;
    const uint16_t *fb = v->fb + v->rgb[v->front];
    unsigned w = (v->reg[R_VIDEODIM] & 0x3FF) + 1, h = v->reg[R_VIDEODIM] >> 16 & 0x3FF;
    for (unsigned y = 0; y < h && (y + 1) * v->rowpixels <= FB_PIXELS - v->rgb[v->front]; y++)
        for (unsigned x = 0; x < w; x++) hash = (hash ^ fb[y * v->rowpixels + x]) * 1099511628211ull;
    return hash;
}

// The share of pixels a compiled span drew, and the modes that missed it, most pixels first -- each a
// line for voodoo16_modes.h (--generic misses every mode, so it lists a game's whole set).
static void print_modes(struct voodoo16 *v) {
    double tri = (double)(v->table_pixels + v->generic_pixels);   // triangles' pixels: not the LFB's
    printf("compiled modes %.1f%% of triangles' pixels\n", tri ? 100.0 * (double)v->table_pixels / tri : 0.0);
    voodoo16_sort_missed(v);
    for (unsigned i = 0; i < v->nmissed && i < 12; i++) {
        char line[128];
        voodoo16_mode_line(&v->missed[i].mode, "name", line, sizeof line);
        printf("missed %5.1f%% %s\n", tri ? 100.0 * (double)v->missed[i].pixels / tri : 0.0, line);
    }
}

// A recording replayed (dos16_check voodoo-replay): each picture the swaps put on the monitor folded
// into one FNV-1a hash, with the work and its cost -- a rasteriser change that keeps the hash keeps
// every pixel of every frame -- and the last picture's own, which a recording begun from a snapshot
// shares with one of the whole run.
int voodoo_replay(const char *path, int split) {
    FILE *f = fopen(path, "rb");
    struct voodoo16 *v = f ? voodoo16_chip_new() : 0;
    if (!v) {
        printf("error cannot replay %s\n", path);
        if (f) fclose(f);
        return 1;
    }
    if (split && voodoo16_split_start(v) < 0) printf("error no helper thread: drawn on one\n");
    uint64_t hash = 1469598103934665603ull, writes = 0;
    uint32_t rec[3];
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (fread(rec, sizeof rec, 1, f) == 1) {
        if (rec[0] == VOODOO16_REC_STATE) {             // a snapshot restored while recording
            if (voodoo16_replay_state(v, f, rec[1]) < 0) {
                printf("error %s: a chip state from another build, or cut short\n", path);
                break;
            }
            continue;
        }
        voodoo16_replay(v, rec[0], rec[1], rec[2]);
        writes++;
        if (rec[0] < 0x400000 && (rec[0] >> 2 & 0xFF) == R_SWAP) hash = fold_picture(v, hash);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    fclose(f);
    double s = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    printf("replay %llu writes %llu frames %llu triangles %llu pixels hash %016llx\n", (unsigned long long)writes,
           (unsigned long long)v->swaps, (unsigned long long)v->triangles, (unsigned long long)v->pixels,
           (unsigned long long)hash);
    printf("last picture %016llx\n", (unsigned long long)fold_picture(v, 1469598103934665603ull));
    printf("drawing %.1f cycles a pixel, %.2f s in all\n", v->pixels ? (double)v->draw_tsc / (double)v->pixels : 0.0, s);
    print_modes(v);
    voodoo16_chip_free(v);
    return 0;
}

int voodoo_cases(void) {
    coverage();
    iterators();
    depth();
    blend_and_dither();
    fog_and_chroma();
    texture();
    tables();
    lfb_pipeline();
    split_rows();
    compiled_modes();
    missed_report();
    printf("ok %d\n", v_oks);
    return v_fails;
}
