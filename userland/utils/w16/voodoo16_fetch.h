// voodoo16_fetch.h -- the TMU's texel fetch and texture combine, inline in the pixel loop that calls them
// (voodoo16_raster.c's span()) -- called across files a pixel at a time, nothing about the texture could
// be kept out of the loop. Behaviour as voodoo16_tmu.c's top comment says; the tables they read are its.
#ifndef VOODOO16_FETCH_H
#define VOODOO16_FETCH_H

#include <emmintrin.h>
#include <string.h>
#include "voodoo16_internal.h"

// --- the fetch ---------------------------------------------------------------------------------------

// log2 of a double as 24.8, the double a fixed-point value with `fracbits` fraction bits: the exponent
// and a table on the mantissa's top 7 bits (MAME's fast_log2()).
static inline int32_t fast_log2(double value, int fracbits) {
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

static inline __attribute__((always_inline)) uint32_t texel(const struct voodoo16_tex *x, const uint8_t *ram, unsigned format, uint32_t base, int32_t s,
                      int32_t t) {
    if (format < 8) return x->lookup[ram[(base + (uint32_t)(t + s)) & (TMU_BYTES - 1)]];
    uint32_t at = (base + 2 * (uint32_t)(t + s)) & (TMU_BYTES - 2);
    uint32_t w = ram[at] | (uint32_t)ram[at + 1] << 8;
    if (format >= 10 && format <= 12) return x->lookup[w];
    return (x->lookup[w & 0xFF] & 0xFFFFFF) | (w & 0xFF00) << 16;   // 8-bit alpha above an 8-bit texel
}

// What a span keeps from one pixel's fetch for the next, each worked out again only when what it came
// from changes: the level's size and place, and the four texels last filtered -- the same four for half
// the pixels or more where a texture is drawn larger than it is. Nothing without `quick` (span_impl()'s).
struct voodoo16_near {
    int32_t lod, il, smax, tmax;                        // lod INT32_MIN: no level yet
    uint32_t base;
    int32_t s, t;                                       // the four's first, s INT32_MIN: none yet
    __m128i left, step;                                 // 256 times the left pair; the right pair less it
};

// The four texels, columns (c00, c10) and (c01, c11), ready for bilinear().
static inline __attribute__((always_inline)) void near_texels(struct voodoo16_near *n, uint32_t c00, uint32_t c01, uint32_t c10, uint32_t c11) {
    __m128i z = _mm_setzero_si128();
    __m128i a = _mm_unpacklo_epi32(_mm_cvtsi32_si128((int)c00), _mm_cvtsi32_si128((int)c10));   // the left pair
    __m128i b = _mm_unpacklo_epi32(_mm_cvtsi32_si128((int)c01), _mm_cvtsi32_si128((int)c11));   // the right one
    n->left = _mm_unpacklo_epi8(z, a);
    n->step = _mm_sub_epi16(_mm_unpacklo_epi8(b, z), _mm_unpacklo_epi8(a, z));
}

// Those mixed by u/256 across and v/256 down, a channel at a time: (a(256 - f) + bf) >> 8
// per step, truncated after each as the chip's two stages are. SSE2, a channel a 16-bit lane, as
// (256a + (b - a)f) >> 8: the same number, and it is under 65536, so the lanes wrapping on the way to
// it changes nothing.
static inline __attribute__((always_inline)) uint32_t bilinear(const struct voodoo16_near *n, unsigned u, unsigned v) {
    __m128i wu = _mm_shuffle_epi32(_mm_cvtsi32_si128((int)(u * 0x10001u)), 0);
    __m128i wv = _mm_shuffle_epi32(_mm_cvtsi32_si128((int)(v * 0x10001u)), 0);
    __m128i rows = _mm_srli_epi16(_mm_add_epi16(n->left, _mm_mullo_epi16(n->step, wu)), 8);
    __m128i d = _mm_sub_epi16(_mm_unpackhi_epi64(rows, rows), rows);
    __m128i out = _mm_srli_epi16(_mm_add_epi16(_mm_slli_epi16(rows, 8), _mm_mullo_epi16(d, wv)), 8);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(out, out));
}

// A product to S or T's integer, kept inside int32 with room for the half-texel step after it:
// W at or near zero makes the perspective divide infinite.
static inline int32_t to_st(double v) {
    if (!(v > -1073741824.0)) return v != v ? 0 : -1073741824;   // NaN to 0
    return v < 1073741824.0 ? (int32_t)v : 1073741824;
}

static inline __attribute__((always_inline)) uint32_t voodoo16_fetch_texel(const struct voodoo16_tex *x, const uint8_t *ram, uint32_t texmode, unsigned dith,
                              double iters, double itert, double iterw, int32_t *lodp, struct voodoo16_near *n, int quick) {
    int32_t s, t, lod = *lodp;
    if (vbits(texmode, 0, 1)) {                         // perspective: S/W and T/W, divided back here
        double recip = 256.0 / iterw;
        s = to_st(iters * recip);
        t = to_st(itert * recip);
        if (!quick || x->lodmin != x->lodmax) lod -= fast_log2(iterw, 32);   // one level: clamped to it below, whatever this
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
    if (!quick || lod != n->lod) {
        int32_t l = lod >> 8;
        l += (~x->lodmask >> l) & 1;                    // a split texture: this LOD on the other TMU, the next one here
        if (l > ((x->lodmask & 0x100) ? 8 : 7)) l = (x->lodmask & 0x100) ? 8 : 7;
        if (l != n->il) n->s = INT32_MIN;               // another level: its own texels
        n->lod = lod, n->il = l, n->base = x->lodoffset[l], n->smax = x->wmask >> l, n->tmax = x->hmask >> l;
    }
    int32_t il = n->il, smax = n->smax, tmax = n->tmax;
    uint32_t base = n->base;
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
    if (quick && s == n->s && t == n->t) return bilinear(n, sf, tf);
    n->s = s, n->t = t;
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
    near_texels(n, texel(x, ram, format, base, s, t), texel(x, ram, format, base, s1, t),
                texel(x, ram, format, base, s, t1), texel(x, ram, format, base, s1, t1));
    return bilinear(n, sf, tf);
}

// --- the texture combine ------------------------------------------------------------------------------

static inline int32_t chan(uint32_t c, int i) { return (int32_t)(c >> (24 - 8 * i) & 0xFF); }   // 0 A, 1 R, 2 G, 3 B

static inline int32_t detail(const struct voodoo16_tex *x, int32_t lod) {
    if (x->detailbias <= lod) return 0;
    int32_t f = ((x->detailbias - lod) << x->detailscale) >> 8;
    return f > x->detailmax ? x->detailmax : f;
}

// The combine bits that make it the identity: other zeroed, nothing subtracted, the local colour and
// alpha added, nothing inverted -- what is multiplied then multiplies zero (MAME's is_identity()).
#define TC_IDENTITY_MASK (1u << 12 | 1u << 13 | 3u << 18 | 1u << 20 | 1u << 21 | 1u << 22 | 3u << 27 | 1u << 29)
#define TC_IDENTITY (1u << 12 | 1u << 18 | 1u << 21 | 1u << 27)

static inline uint32_t voodoo16_combine_texture(const struct voodoo16_tex *x, uint32_t m, uint32_t local, uint32_t other, int32_t lod) {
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

#endif
