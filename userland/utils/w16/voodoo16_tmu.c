// voodoo16_tmu.c -- the Voodoo Graphics' texture unit (docs/design/voodoo-design.md, stage 3): its
// 2 MB of texture memory as Glide downloads into it, the texel formats and their tables (NCC and the
// palette included), and the texel fetch -- LOD from the gradients and W, perspective, point or
// bilinear, clamp or wrap -- and the texture combine. Behaviour follows MAME's voodoo_render.cpp
// (BSD-3-Clause, read, not copied); voodoo16_raster.c calls it a pixel at a time.
//
// ONE TMU, so the combine's "other" input is always zero, and the 0x300 registers' chip bits name it
// alone (a write for TMU 1 or 2 is dropped by voodoo16.c).
#include "voodoo16_internal.h"

#include <stdlib.h>
#include <string.h>

// The fixed formats' tables: each texel value as ARGB. Built once a process.
static uint32_t t_rgb332[256], t_alpha8[256], t_int8[256], t_ai44[256], t_zero[256];
static uint32_t *t_rgb565, *t_argb1555, *t_argb4444;

static uint32_t argb(unsigned a, unsigned r, unsigned g, unsigned b) { return a << 24 | r << 16 | g << 8 | b; }
static unsigned x3(unsigned v) { return v << 5 | v << 2 | v >> 1; }
static unsigned x4(unsigned v) { return v << 4 | v; }
static unsigned x5(unsigned v) { return v << 3 | v >> 2; }
static unsigned x6(unsigned v) { return v << 2 | v >> 4; }

static int tables(void) {
    if (t_rgb565) return 0;
    uint32_t *m = malloc(3 * 65536 * sizeof *m);
    if (!m) return -1;
    for (unsigned v = 0; v < 256; v++) {
        t_rgb332[v] = argb(0xFF, x3(v >> 5), x3(v >> 2 & 7), (v & 3) * 0x55);
        t_alpha8[v] = argb(v, v, v, v);
        t_int8[v] = argb(0xFF, v, v, v);
        t_ai44[v] = argb(x4(v >> 4), x4(v & 15), x4(v & 15), x4(v & 15));
    }
    for (unsigned v = 0; v < 65536; v++) {
        m[v] = argb(0xFF, x5(v >> 11), x6(v >> 5 & 63), x5(v & 31));
        m[65536 + v] = argb(v >> 15 ? 0xFF : 0, x5(v >> 10 & 31), x5(v >> 5 & 31), x5(v & 31));
        m[131072 + v] = argb(x4(v >> 12), x4(v >> 8 & 15), x4(v >> 4 & 15), x4(v & 15));
    }
    t_argb1555 = m + 65536;
    t_argb4444 = m + 131072;
    t_rgb565 = m;                                       // last: it is the "built" mark
    return 0;
}

int voodoo16_tmu_init(struct voodoo16_tmu *t) {
    if (tables() < 0) return -1;
    t->ram = calloc(1, TMU_BYTES);
    if (!t->ram) return -1;
    t->ncc_dirty[0] = t->ncc_dirty[1] = t->tex_dirty = 1;
    return 0;
}

// --- the NCC tables and the palette ----------------------------------------------------------------

static int32_t sext9(uint32_t v) { return (int32_t)(v << 23) >> 23; }

// An NCC table's 256 texels: 4 bits of Y through its 16 bytes, 2 of I and 2 of Q through 4 entries each.
static void compute_ncc(struct voodoo16_tmu *t, int which) {
    const uint32_t *regs = t->reg + R_NCC + 12 * which;
    for (unsigned i = 0; i < 256; i++) {
        int32_t y = (int32_t)(regs[(i >> 4) / 4] >> 8 * ((i >> 4) & 3) & 0xFF);
        uint32_t ii = regs[4 + (i >> 2 & 3)], q = regs[8 + (i & 3)];
        int32_t r = y + sext9(ii >> 18) + sext9(q >> 18);
        int32_t g = y + sext9(ii >> 9) + sext9(q >> 9);
        int32_t b = y + sext9(ii) + sext9(q);
        t->ncc[which][i] = argb(0xFF, r < 0 ? 0 : r > 255 ? 255 : (unsigned)r, g < 0 ? 0 : g > 255 ? 255 : (unsigned)g,
                                b < 0 ? 0 : b > 255 ? 255 : (unsigned)b);
    }
    t->ncc_dirty[which] = 0;
}

// NCC table 0's I and Q entries with bit 31 set write a palette entry instead: its index in bits 24-30
// and the register's parity, the colour in the low 24 bits (MAME's ncc_w()).
static void ncc_write(struct voodoo16_tmu *t, unsigned r, uint32_t data) {
    unsigned i = r - R_NCC;
    if (data >> 31 && i >= 4 && i < 12) {
        unsigned at = vbits(data, 24, 7) << 1 | (i & 1);
        t->palette[0][at] = 0xFF000000u | (data & 0xFFFFFF);
        t->palette[1][at] = argb(x6(vbits(data, 18, 6)), x6(vbits(data, 12, 6)), x6(vbits(data, 6, 6)),
                                 x6(vbits(data, 0, 6)));
        return;
    }
    t->reg[r] = data;
    t->ncc_dirty[i / 12] = 1;
}

void voodoo16_tmu_write(struct voodoo16_tmu *t, unsigned r, uint32_t data) {
    if (r >= R_NCC && r < R_NCC_END) {
        ncc_write(t, r, data);
        t->tex_dirty = 1;                               // the lookup may be the table just changed
        return;
    }
    t->reg[r] = data;
    if (r >= R_TEXMODE && r <= R_TEXBASE38) t->tex_dirty = 1;
}

// --- the texture's layout ---------------------------------------------------------------------------

static const uint32_t *lookup_of(struct voodoo16_tmu *t, unsigned format) {
    switch (format) {
    case 0: case 8: return t_rgb332;
    case 2: return t_alpha8;
    case 3: case 13: return t_int8;
    case 4: return t_ai44;
    case 10: return t_rgb565;
    case 11: return t_argb1555;
    case 12: return t_argb4444;
    case 1: case 9: {                                   // YIQ 4-2-2, through the NCC table textureMode picks
        int which = vbits(t->reg[R_TEXMODE], 5, 1);
        if (t->ncc_dirty[which]) compute_ncc(t, which);
        return t->ncc[which];
    }
    case 5: case 14: return t->palette[0];
    case 6: return t->palette[1];
    default: return t_zero;
    }
}

const struct voodoo16_tex *voodoo16_tmu_texture(struct voodoo16_tmu *t) {
    struct voodoo16_tex *x = &t->tex;
    if (!t->tex_dirty) return x;
    uint32_t mode = t->reg[R_TEXMODE], lod = t->reg[R_TLOD];
    x->lookup = lookup_of(t, vbits(mode, 8, 4));
    x->lodmin = (int32_t)vbits(lod, 0, 6) << 6;
    x->lodmax = (int32_t)(vbits(lod, 6, 6) < 32 ? vbits(lod, 6, 6) : 32) << 6;
    x->lodbias = (int32_t)(int8_t)(vbits(lod, 12, 6) << 2) * 16;   // signed 4.2, to 24.8
    x->lodmask = vbits(lod, 19, 1) ? (vbits(lod, 18, 1) ? 0x0AA : 0x155) : 0x1FF;
    x->wmask = x->hmask = 0xFF;
    if (vbits(lod, 20, 1)) x->hmask >>= vbits(lod, 21, 2);   // S is the wider
    else x->wmask >>= vbits(lod, 21, 2);
    unsigned bppscale = vbits(mode, 8, 4) >> 3;
    // Each LOD's offset from the chain's start: the LODs present before it (the small ones at least 4
    // texels). With tmultibaseaddr LODs 1, 2 and 3-8 have their own bases, still plus that offset.
    uint32_t start[9], off = 0, base[9];
    for (int l = 0; l <= 8; l++) {
        start[l] = off;
        if (x->lodmask >> l & 1) {
            uint32_t size = ((uint32_t)(x->wmask >> l) + 1) * ((uint32_t)(x->hmask >> l) + 1);
            if (l >= 3 && size < 4) size = 4;
            off += size << bppscale;
        }
    }
    for (int l = 0; l <= 8; l++) base[l] = t->reg[R_TEXBASE];
    if (vbits(lod, 24, 1) && !vbits(lod, 28, 4)) {
        base[1] = t->reg[R_TEXBASE1];
        base[2] = t->reg[R_TEXBASE2];
        for (int l = 3; l <= 8; l++) base[l] = t->reg[R_TEXBASE38];
    }
    for (int l = 0; l <= 8; l++) x->lodoffset[l] = (((base[l] & 0x7FFFF) << 3) + start[l]) & (TMU_BYTES - 1);
    uint32_t det = t->reg[R_TDETAIL];
    x->detailmax = (int32_t)vbits(det, 0, 8);
    x->detailbias = (int32_t)(int8_t)(vbits(det, 8, 6) << 2) * 64;
    x->detailscale = (int32_t)vbits(det, 14, 3);
    t->tex_dirty = 0;
    return x;
}

// A download into texture memory (MAME's internal_texture_w()): the address names the TMU, the LOD,
// T and S of the texture the registers describe now, and the dword is two 16-bit texels or four
// 8-bit ones.
void voodoo16_texture_write(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask) {
    uint32_t o = off >> 2;
    if (vbits(o, 19, 2) != 0) return;                   // TMU 1 and 2: not fitted
    struct voodoo16_tmu *t = &v->tmu0;
    uint32_t lod = t->reg[R_TLOD], mode = t->reg[R_TEXMODE];
    const struct voodoo16_tex *x = voodoo16_tmu_texture(t);
    if (vbits(lod, 25, 1)) data = __builtin_bswap32(data), mask = __builtin_bswap32(mask);
    if (vbits(lod, 26, 1)) data = data >> 16 | data << 16, mask = mask >> 16 | mask << 16;
    unsigned bpt = vbits(mode, 8, 4) < 8 ? 1 : 2, l = vbits(o, 15, 4), tt = vbits(o, 7, 8);
    unsigned ts = (o << (vbits(mode, 31, 1) && bpt == 1 ? 2 : 1)) & 0xFF;
    if (l > 8) return;
    uint32_t texel = tt * ((uint32_t)(x->wmask >> l) + 1) + ts;
    uint8_t *p = t->ram + ((x->lodoffset[l] + ((bpt * texel) & ~3u)) & (TMU_BYTES - 1));
    for (int i = 0; i < 4; i++)                         // a byte or word store: its own bytes only
        if (mask >> 8 * i & 0xFF) p[i] = (uint8_t)(data >> 8 * i);
}

// --- the fetch ---------------------------------------------------------------------------------------

// log2 of a double as 24.8, the double a fixed-point value with `fracbits` fraction bits: the exponent
// and a table on the mantissa's top 7 bits (MAME's fast_log2()).
static int32_t fast_log2(double value, int fracbits) {
    static const uint8_t tab[128] = {
        0, 2, 5, 8, 11, 14, 16, 19, 22, 25, 27, 30, 33, 35, 38, 40, 43, 46, 48, 51, 53, 56, 58, 61, 63, 65, 68,
        70, 73, 75, 77, 80, 82, 84, 87, 89, 91, 93, 96, 98, 100, 102, 104, 106, 109, 111, 113, 115, 117, 119,
        121, 123, 125, 127, 129, 132, 134, 136, 138, 140, 141, 143, 145, 147, 149, 151, 153, 155, 157, 159,
        161, 162, 164, 166, 168, 170, 172, 173, 175, 177, 179, 181, 182, 184, 186, 188, 189, 191, 193, 194,
        196, 198, 200, 201, 203, 205, 206, 208, 209, 211, 213, 214, 216, 218, 219, 221, 222, 224, 225, 227,
        229, 230, 232, 233, 235, 236, 238, 239, 241, 242, 244, 245, 247, 248, 250, 251, 253, 254};
    if (value < 0) return 0;
    uint64_t raw;
    memcpy(&raw, &value, sizeof raw);
    uint32_t i = (uint32_t)(raw >> 45);
    int32_t e = (int32_t)(i >> 7) - 1023 - fracbits;
    return e * 256 + tab[i & 127];
}

// The LOD a triangle starts from: half the log2 of the larger of (dS/dX^2 + dT/dX^2) and the same in Y.
int32_t voodoo16_lodbase(int64_t dsdx, int64_t dsdy, int64_t dtdx, int64_t dtdy) {
    double sx = (double)dsdx, sy = (double)dsdy, tx = (double)dtdx, ty = (double)dtdy;
    double dx = sx * sx + tx * tx, dy = sy * sy + ty * ty;
    return fast_log2(dx > dy ? dx : dy, 64) / 2;
}

static uint32_t texel(const struct voodoo16_tex *x, const uint8_t *ram, unsigned format, uint32_t base, int32_t s,
                      int32_t t) {
    if (format < 8) return x->lookup[ram[(base + (uint32_t)(t + s)) & (TMU_BYTES - 1)]];
    uint32_t at = (base + 2 * (uint32_t)(t + s)) & (TMU_BYTES - 2);
    uint32_t w = ram[at] | (uint32_t)ram[at + 1] << 8;
    if (format >= 10 && format <= 12) return x->lookup[w];
    return (x->lookup[w & 0xFF] & 0xFFFFFF) | (w & 0xFF00) << 16;   // 8-bit alpha above an 8-bit texel
}

static unsigned lerp8(unsigned a, unsigned b, unsigned f) { return (unsigned)((int)a + (((int)b - (int)a) * (int)f >> 8)) & 0xFF; }

static uint32_t bilinear(uint32_t c00, uint32_t c01, uint32_t c10, uint32_t c11, unsigned u, unsigned v) {
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        unsigned top = lerp8(c00 >> sh & 0xFF, c01 >> sh & 0xFF, u), bot = lerp8(c10 >> sh & 0xFF, c11 >> sh & 0xFF, u);
        out |= (uint32_t)lerp8(top, bot, v) << sh;
    }
    return out;
}

// A product to S or T's integer, kept inside int32 with room for the half-texel step after it:
// W at or near zero makes the perspective divide infinite.
static int32_t to_st(double v) {
    if (!(v > -1073741824.0)) return v != v ? 0 : -1073741824;   // NaN to 0
    return v < 1073741824.0 ? (int32_t)v : 1073741824;
}

uint32_t voodoo16_fetch_texel(const struct voodoo16_tex *x, const uint8_t *ram, uint32_t texmode, unsigned dith,
                              double iters, double itert, double iterw, int32_t *lodp) {
    int32_t s, t, lod = *lodp;
    if (vbits(texmode, 0, 1)) {                         // perspective: S/W and T/W, divided back here
        double recip = 256.0 / iterw;
        s = to_st(iters * recip);
        t = to_st(itert * recip);
        lod -= fast_log2(iterw, 32);
    } else {
        s = to_st(iters * (1.0 / (1 << 24)));
        t = to_st(itert * (1.0 / (1 << 24)));
    }
    if (vbits(texmode, 3, 1) && iterw < 0) s = t = 0;   // clamp at negative W
    lod += x->lodbias;
    if (vbits(texmode, 4, 1)) lod += (int32_t)dith << 4;
    if (lod < x->lodmin) lod = x->lodmin;
    if (lod > x->lodmax) lod = x->lodmax;
    *lodp = lod;
    int32_t il = lod >> 8;
    il += (~x->lodmask >> il) & 1;                      // a split texture: this LOD on the other TMU, the next one here
    if (il > ((x->lodmask & 0x100) ? 8 : 7)) il = (x->lodmask & 0x100) ? 8 : 7;
    uint32_t base = x->lodoffset[il];
    int32_t smax = x->wmask >> il, tmax = x->hmask >> il;
    unsigned format = vbits(texmode, 8, 4);
    int mag = vbits(texmode, 2, 1), min = vbits(texmode, 1, 1);
    if ((lod == x->lodmin && !mag) || (lod != x->lodmin && !min)) {   // point sampled
        s >>= il + 8;
        t >>= il + 8;
        if (vbits(texmode, 6, 1)) s = s < 0 ? 0 : s > smax ? smax : s;
        if (vbits(texmode, 7, 1)) t = t < 0 ? 0 : t > tmax ? tmax : t;
        s &= smax;
        t &= tmax;
        return texel(x, ram, format, base, s, t * (smax + 1));
    }
    s = (s >> il) - 0x80;                               // half a texel back, so (0.5, 0.5) is texel (0, 0) whole
    t = (t >> il) - 0x80;
    unsigned sf = (unsigned)s & 0xF0, tf = (unsigned)t & 0xF0;   // the Voodoo 1 filters on 4 bits of fraction
    s >>= 8;
    t >>= 8;
    int32_t s1 = s + 1, t1 = t + 1;
    if (vbits(texmode, 6, 1)) {
        if (s < 0) s = s1 = 0;
        else if (s >= smax) s = s1 = smax;
    }
    if (vbits(texmode, 7, 1)) {
        if (t < 0) t = t1 = 0;
        else if (t >= tmax) t = t1 = tmax;
    }
    s &= smax;
    s1 &= smax;
    t = (t & tmax) * (smax + 1);
    t1 = (t1 & tmax) * (smax + 1);
    return bilinear(texel(x, ram, format, base, s, t), texel(x, ram, format, base, s1, t),
                    texel(x, ram, format, base, s, t1), texel(x, ram, format, base, s1, t1), sf, tf);
}

// --- the texture combine ------------------------------------------------------------------------------

static int32_t chan(uint32_t c, int i) { return (int32_t)(c >> (24 - 8 * i) & 0xFF); }   // 0 A, 1 R, 2 G, 3 B

static int32_t detail(const struct voodoo16_tex *x, int32_t lod) {
    if (x->detailbias <= lod) return 0;
    int32_t f = ((x->detailbias - lod) << x->detailscale) >> 8;
    return f > x->detailmax ? x->detailmax : f;
}

// The combine bits that make it the identity: other zeroed, nothing subtracted, the local colour and
// alpha added, nothing inverted -- what is multiplied then multiplies zero (MAME's is_identity()).
#define TC_IDENTITY_MASK (1u << 12 | 1u << 13 | 3u << 18 | 1u << 20 | 1u << 21 | 1u << 22 | 3u << 27 | 1u << 29)
#define TC_IDENTITY (1u << 12 | 1u << 18 | 1u << 21 | 1u << 27)

uint32_t voodoo16_combine_texture(const struct voodoo16_tex *x, uint32_t m, uint32_t local, uint32_t other, int32_t lod) {
    if ((m & TC_IDENTITY_MASK) == TC_IDENTITY) return local;
    int32_t c[4], f[4], add[4];
    unsigned msel[2] = {vbits(m, 14, 3), vbits(m, 23, 3)}, addsel = vbits(m, 18, 2);
    for (int i = 0; i < 4; i++) {
        int alpha = i == 0, k = alpha;                  // k: the RGB fields (0) or the alpha ones (1)
        c[i] = vbits(m, alpha ? 21 : 12, 1) ? 0 : chan(other, i);
        if (vbits(m, alpha ? 22 : 13, 1)) c[i] -= chan(local, i);
        switch (msel[k]) {
        case 1: f[i] = chan(local, alpha ? 0 : i); break;
        case 2: f[i] = chan(other, 0); break;
        case 3: f[i] = chan(local, 0); break;
        case 4: f[i] = detail(x, lod); break;
        case 5: f[i] = lod & 0xFF; break;
        default: f[i] = 0; break;
        }
        if (!vbits(m, alpha ? 26 : 17, 1)) f[i] ^= 0xFF;   // not reversed: 1 - factor
        if (alpha) add[i] = vbits(m, 27, 2) ? chan(local, 0) : 0;
        else add[i] = addsel == 1 ? chan(local, i) : addsel == 2 ? chan(local, 0) : 0;
    }
    uint32_t out = 0;
    for (int i = 0; i < 4; i++) {
        int32_t v = (c[i] * (f[i] + 1) >> 8) + add[i];
        v = v < 0 ? 0 : v > 255 ? 255 : v;
        if (vbits(m, i == 0 ? 29 : 20, 1)) v ^= 0xFF;
        out |= (uint32_t)v << (24 - 8 * i);
    }
    return out;
}
