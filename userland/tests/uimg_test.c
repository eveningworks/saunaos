// The JPEG decoder, in the ring where it actually runs.
//
// WHAT THIS ADDS OVER tools/hostchecks/uimg_hostcheck.py, which checks the same .c
// file against libjpeg over a couple of hundred images: NOTHING about
// the algorithm, and everything about SaunaOS. The host harness compiles
// uimg_jpeg.c with the host gcc, the host malloc and the host's idea of
// a `long`; this one runs it in ring 3, on this heap, in a real process
// -- the same gap /tests/klineedit_test and /tests/ttf_test exist for.
// A decoder that is perfect on the host and allocates past what
// SYS_SBRK gives it here fails only in this test.
//
// THE REFERENCE PIXELS ARE LIBJPEG'S, not this decoder's. They come
// from tools/gen/gen_imgdata.py, which encodes each image with Pillow and
// records what Pillow decodes it back to. That is the whole point:
// comparing a decoder against its own output proves it is
// self-consistent, which a decoder with a wrong IDCT constant also is.
//
// EACH VECTOR CARRIES ITS OWN TOLERANCE, and the two values are not a
// judgement call. JPEG's is 3, because two conforming IDCTs are allowed
// to differ (the spec fixes the transform, not an arithmetic) and
// libjpeg's islow disagrees with the Loeffler factorisation here by a
// rounding step. QOI's is 0: it is lossless, so "close enough" is not a
// thing that exists, and a single wrong pixel is a bug.
//
// BMP and GIF are lossless too, so 0. The GIF ANIMATION is stepped
// through uimg_anim_next() and every frame compared whole -- disposal is
// the part of that format a single still cannot reach -- and each delay
// AFTER the call's clamp, so a 0 in the file must come back as 100.
//
// A one-unit error in a single IDCT constant is caught only barely at 3
// -- which is why the REFUSAL checks below matter too, and why
// hostcheck's breadth is the primary evidence for the JPEG path. The
// QOI path needs no such hedging.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "rt/sys.h"
#include "media/uimg.h"
#include <unistd.h>
#include "media/uimg_reduce.h"
#include <kerrno.h>
#include <kcrc.h>
#include "uimg_vectors.h"

#include "base/utest.h"

// The call sites here read `ok(name, cond, detail)`; the harness takes
// the boolean first. One adapter rather than transposing every call
// site: a transposed argument pair compiles and INVERTS the check,
// which is the failure a green suite hides.
static void ok(const char *name, int cond, const char *detail) {
    utest_check_detail(cond, name, detail);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    utest_begin("uimg_test", "the image decoders, against Pillow's own output", 0);

    for (int i = 0; i < UIMG_VECTOR_COUNT; i++) {
        const struct uimg_vector *v = &uimg_vectors[i];
        char detail[160];

        if (v->err) {
            // A REFUSAL IS A RESULT. -ENOTSUP for a progressive JPEG and
            // -EINVAL for a broken one are different answers, and a
            // decoder that returned either for both would pass a test
            // that only asked "did it fail".
            struct uimg im;
            int rc = uimg_decode(v->data, v->len, &im);
            snprintf(detail, sizeof detail, "wanted %d, got %d (%s)",
                     -v->err, rc, uimg_last_error());
            ok(v->name, rc == -v->err, detail);
            if (rc == 0) uimg_free(&im);
            continue;
        }

        struct uimg_info info;
        int rc = uimg_info(v->data, v->len, &info);
        if (rc < 0) {
            snprintf(detail, sizeof detail, "info failed: %d (%s)", rc,
                     uimg_last_error());
            ok(v->name, 0, detail);
            continue;
        }
        if (info.w != v->w || info.h != v->h) {
            snprintf(detail, sizeof detail, "header says %dx%d, want %dx%d",
                     info.w, info.h, v->w, v->h);
            ok(v->name, 0, detail);
            continue;
        }

        struct uimg im;
        rc = uimg_decode(v->data, v->len, &im);
        if (rc < 0) {
            snprintf(detail, sizeof detail, "decode failed: %d (%s)", rc,
                     uimg_last_error());
            ok(v->name, 0, detail);
            continue;
        }

        // ALL FOUR CHANNELS, and alpha EXACTLY whatever the tolerance
        // is: a lossy codec may disagree about colour, never about
        // whether a pixel is opaque. The JPEG vectors carry alpha 255
        // throughout, so this is also what proves the JPEG path fills
        // the byte rather than leaving it zero.
        int worst = 0, worst_at = -1, alpha_bad = 0;
        long total = 0;
        for (int p = 0; p < im.w * im.h; p++) {
            uint32_t got = im.px[p];
            const unsigned char *want = v->rgba + (size_t)p * 4;
            int ch[4] = { (int)((got >> 16) & 0xFF), (int)((got >> 8) & 0xFF),
                          (int)(got & 0xFF), (int)((got >> 24) & 0xFF) };
            const int wa[4] = { want[0], want[1], want[2], want[3] };
            for (int k = 0; k < 3; k++) {
                int d = ch[k] - wa[k];
                if (d < 0) d = -d;
                total += d;
                if (d > worst) { worst = d; worst_at = p; }
            }
            if (ch[3] != wa[3]) alpha_bad++;
        }
        snprintf(detail, sizeof detail,
                 "worst channel off by %d (tol %d) at pixel %d,%d; mean %ld/1000; "
                 "%d wrong alpha",
                 worst, v->tol, worst_at % im.w, worst_at / im.w,
                 (total * 1000) / (im.w * im.h * 3), alpha_bad);
        ok(v->name, worst <= v->tol && alpha_bad == 0, detail);
        uimg_free(&im);
    }

    // --- animations ------------------------------------------------
    for (int i = 0; i < UIMG_ANIM_VECTOR_COUNT; i++) {
        const struct uimg_anim_vector *v = &uimg_anim_vectors[i];
        char detail[160];
        struct uimg_info info;
        int rc = uimg_info(v->data, v->len, &info);
        snprintf(detail, sizeof detail, "info rc %d, %d frames (want %d)", rc,
                 info.frames, v->frames);
        ok("anim: info counts the frames", rc == 0 && info.frames == v->frames, detail);

        struct uimg_anim a;
        rc = uimg_anim_open(v->data, v->len, &a);
        snprintf(detail, sizeof detail, "rc %d (%s), %dx%d, %d frames, loops %d",
                 rc, uimg_last_error(), a.frame.w, a.frame.h, a.frames, a.loops);
        ok(v->name, rc == 0 && a.frame.w == v->w && a.frame.h == v->h &&
                    a.frames == v->frames && a.loops == v->loops, detail);
        if (rc < 0) continue;

        // One round and then frame 0 again: the wrap is a fresh canvas,
        // not whatever the last frame's disposal left.
        size_t fpx = (size_t)v->w * v->h;
        for (int k = 0; k <= v->frames; k++) {
            int f = k % v->frames, delay = -1;
            rc = uimg_anim_next(&a, &delay);
            int bad = -1;
            for (size_t p = 0; rc == 0 && p < fpx && bad < 0; p++) {
                const unsigned char *w = v->rgba + ((size_t)f * fpx + p) * 4;
                uint32_t want = ((uint32_t)w[3] << 24) | ((uint32_t)w[0] << 16) |
                                ((uint32_t)w[1] << 8) | w[2];
                if (a.frame.px[p] != want) bad = (int)p;
            }
            snprintf(detail, sizeof detail, "step %d: rc %d, frame index %d, delay %d (want %d), "
                     "first wrong pixel %d", k, rc, a.index, delay, v->delays[f], bad);
            ok("anim: each frame composited as Pillow does", rc == 0 && bad < 0 &&
               a.index == f && delay == v->delays[f], detail);
        }
        uimg_anim_close(&a);
    }

    // A STILL through the same call: one frame, no delay, the pixels
    // uimg_decode() gives -- so a caller never asks which kind it has.
    for (int i = 0; i < UIMG_VECTOR_COUNT; i++) {
        const struct uimg_vector *v = &uimg_vectors[i];
        if (v->err || v->tol) continue;            // a lossless still
        struct uimg_anim a;
        struct uimg im;
        int delay = -1;
        int orc = uimg_anim_open(v->data, v->len, &a);
        int nrc = orc == 0 ? uimg_anim_next(&a, &delay) : orc;
        int drc = uimg_decode(v->data, v->len, &im);
        int same = orc == 0 && nrc == 0 && drc == 0 && a.frame.w == im.w && a.frame.h == im.h &&
                   !memcmp(a.frame.px, im.px, (size_t)im.w * im.h * sizeof *im.px);
        char detail[160];
        snprintf(detail, sizeof detail, "%s: open %d, next %d, decode %d, frames %d, delay %d",
                 v->name, orc, nrc, drc, a.frames, delay);
        ok("anim: a still is one frame, the decoded picture", same && a.frames == 1 && delay == 0,
           detail);
        if (orc == 0) uimg_anim_close(&a);
        if (drc == 0) uimg_free(&im);
        break;                                      // one is the point; the codecs are above
    }

    // --- the resampler ---------------------------------------------
    //
    // Scaling is checked on a SYNTHETIC image rather than a decoded one,
    // because a decoded one cannot say what the answer should be. A
    // 4x4 image of one colour must scale to that colour at any size --
    // which catches an off-by-one in the weights that a photograph
    // would merely blur.
    // OPAQUE, and the alpha byte is the point: since the resampler
    // weights colour BY alpha (uimg.c says why), a fixture left at
    // alpha 0 scales to transparent black and every check below fails
    // for a reason that has nothing to do with the weights. This
    // fixture said 0x336699 until the alpha channel landed, and that is
    // exactly how it failed.
    struct uimg flat;
    flat.w = flat.h = 4;
    flat.has_alpha = 0;
    static uint32_t flatpx[16];
    for (int i = 0; i < 16; i++) flatpx[i] = 0xFF336699;
    flat.px = flatpx;

    struct uimg up, down;
    int rc = uimg_scale(&flat, 37, 11, &up);
    int flat_ok = (rc == 0);
    if (flat_ok) {
        for (int i = 0; i < up.w * up.h; i++)
            if (up.px[i] != 0xFF336699) { flat_ok = 0; break; }
    }
    ok("a flat image scales up to the same flat colour", flat_ok, "a weight is wrong");
    if (rc == 0) uimg_free(&up);

    rc = uimg_scale(&flat, 2, 2, &down);
    int down_ok = (rc == 0 && down.w == 2 && down.h == 2);
    if (down_ok)
        for (int i = 0; i < 4; i++)
            if (down.px[i] != 0xFF336699) { down_ok = 0; break; }
    ok("and down to the same flat colour", down_ok, "a weight is wrong");
    if (rc == 0) uimg_free(&down);

    // The mean: of all of it, of a part, of a part hanging off its edges, and of nothing.
    static uint32_t quad[4] = { 0xFF000000, 0xFF640000, 0xFF0000C8, 0xFFFFFFFF };
    struct uimg q = { .w = 2, .h = 2, .px = quad };
    ok("uimg_mean() averages each channel of the part asked for, clipped to the picture",
       uimg_mean(&flat, 0, 0, 4, 4) == 0x336699 && uimg_mean(&q, 0, 0, 2, 1) == 0x320000 &&
           uimg_mean(&q, -3, 1, 4, 9) == 0x0000C8 && uimg_mean(&q, 2, 0, 5, 5) == 0, "a channel or an edge is wrong");

    // The QOI-only load: what uimg_save() wrote comes back; a PNG under the name, a file past the bytes
    // allowed and a picture past the pixels allowed do not.
    struct uimg back;
    const char *qp = "/tmp/uimg_only.qoi";
    int wrote = uimg_save(qp, &flat, "qoi") == 0;
    int same = wrote && uimg_load_qoi(qp, 4096, 16, &back) == 0 && back.w == 4 && back.h == 4 && back.px[5] == 0xFF336699;
    if (same) uimg_free(&back);
    ok("uimg_load_qoi() reads back what was saved", same, "not the picture");
    ok("...and refuses one past its pixels or its bytes", wrote && uimg_load_qoi(qp, 4096, 15, &back) < 0 &&
       uimg_load_qoi(qp, 8, 16, &back) < 0, "it was read");
    ok("...and a PNG under a QOI's name", uimg_save(qp, &flat, "png") == 0 && uimg_load_qoi(qp, 4096, 16, &back) < 0, "it was decoded");
    unlink(qp);

    // A two-tone image AVERAGED down must land between its two colours,
    // which nearest-neighbour cannot do -- this is the check that tells
    // a box filter from a pixel-picker.
    static uint32_t two[4];
    two[0] = two[1] = 0xFF000000;
    two[2] = two[3] = 0xFFFFFFFF;
    struct uimg tt = { .w = 2, .h = 2, .px = two, .has_alpha = 0 }, half;
    rc = uimg_scale(&tt, 1, 1, &half);
    int mid = (rc == 0) ? (int)(half.px[0] & 0xFF) : -1;
    char d2[64];
    snprintf(d2, sizeof d2, "got %d, wanted about 127", mid);
    ok("averaging two black and two white pixels gives grey",
       mid >= 120 && mid <= 135, d2);
    if (rc == 0) uimg_free(&half);

    // --- and the check the alpha channel exists for -------------------
    //
    // Two OPAQUE RED pixels and two FULLY TRANSPARENT ones, averaged
    // into one. The alpha must land near half -- and the colour must
    // stay PURE RED.
    //
    // That second half is the whole point. Averaging straight RGBA
    // channel by channel gives (128, 0, 0) at alpha 128, because the
    // transparent pixels contribute their colour (which a generator
    // writes as black) as if it were visible. That is the dark halo
    // every naively downscaled icon has, and it is invisible in any
    // test that only checks alpha.
    static uint32_t halo[4];
    halo[0] = halo[1] = 0xFFFF0000;   // opaque red
    halo[2] = halo[3] = 0x00000000;   // transparent black
    struct uimg ha = { .w = 2, .h = 2, .px = halo, .has_alpha = 1 }, hb;
    rc = uimg_scale(&ha, 1, 1, &hb);
    uint32_t hp = (rc == 0) ? hb.px[0] : 0;
    int ha_a = (int)((hp >> 24) & 0xFF), ha_r = (int)((hp >> 16) & 0xFF);
    int ha_g = (int)((hp >> 8) & 0xFF), ha_b = (int)(hp & 0xFF);
    char d3[96];
    snprintf(d3, sizeof d3, "got a=%d r=%d g=%d b=%d, wanted a~128 r=255 g=0 b=0",
             ha_a, ha_r, ha_g, ha_b);
    ok("a transparent pixel does not bleed its colour into an opaque one",
       ha_a >= 120 && ha_a <= 136 && ha_r >= 250 && ha_g == 0 && ha_b == 0, d3);
    if (rc == 0) uimg_free(&hb);

    // --- rotation: every corner lands where a clockwise turn puts it ----
    //
    // A 3x2 image with six DIFFERENT pixels, so a transposition, a mirror
    // and a true turn all give different answers -- a square or symmetric
    // fixture would pass a mirror as a rotation.
    static uint32_t six[6] = { 1, 2, 3, 4, 5, 6 };   // rows: 1 2 3 / 4 5 6
    struct uimg r6 = { .w = 3, .h = 2, .px = six, .has_alpha = 0 }, rq;
    static const uint32_t want1[6] = { 4, 1, 5, 2, 6, 3 };   // 2x3
    static const uint32_t want2[6] = { 6, 5, 4, 3, 2, 1 };   // 3x2
    static const uint32_t want3[6] = { 3, 6, 2, 5, 1, 4 };   // 2x3
    const uint32_t *wants[3] = { want1, want2, want3 };
    int rot_ok = 1;
    for (int q = 1; q <= 3 && rot_ok; q++) {
        if (uimg_rotate(&r6, q, &rq) != 0) { rot_ok = 0; break; }
        int ew = (q & 1) ? 2 : 3, eh = (q & 1) ? 3 : 2;
        if (rq.w != ew || rq.h != eh) rot_ok = 0;
        for (int i = 0; i < 6 && rot_ok; i++)
            if (rq.px[i] != wants[q - 1][i]) rot_ok = 0;
        uimg_free(&rq);
    }
    ok("a quarter, half and three-quarter turn put every pixel where clockwise says",
       rot_ok, "a corner landed on the wrong side");
    int back_ok = uimg_rotate(&r6, -1, &rq) == 0 && rq.w == 2 && rq.px[0] == 3;
    if (back_ok) uimg_free(&rq);
    ok("and a negative turn is anticlockwise", back_ok, "-1 is not 3");

    // --- the ENCODERS, round-tripped -----------------------------------
    //
    // **THE ROUND TRIP IS THE WEAK HALF AND IT IS HERE ANYWAY.** An
    // encoder checked by this repo's own decoder passes whenever the two
    // share a mistake, which is why the real oracle is Pillow and zlib
    // on the host (tools/uimg_encode_hostcheck.py). What this adds is
    // the half that harness cannot see: the encoders running in RING 3,
    // against this heap and these syscalls, on the machine that ships.
    //
    // The image is deliberately awkward for QOI: a run, an index hit, a
    // small delta and a jump too big for one, so every chunk type is
    // exercised rather than a flat block that only emits runs.
    static uint32_t src[16];
    for (int i = 0; i < 16; i++) src[i] = 0xFF000000u | (uint32_t)(i * 0x0F0704);
    src[4] = src[5] = src[6] = src[3];        // a run
    src[9] = src[0];                          // an index hit
    src[12] = 0xFF010203u;                    // a jump nothing can encode small
    struct uimg enc = { .w = 4, .h = 4, .px = src, .has_alpha = 0 };

    uint8_t *bytes = 0;
    size_t len = 0;
    rc = uimg_encode(&enc, "qoi", &bytes, &len);
    ok("QOI encodes", rc == 0 && bytes && len > 14, uimg_last_error());
    if (rc == 0) {
        struct uimg back;
        int drc = uimg_decode(bytes, len, &back);
        int same = drc == 0 && back.w == 4 && back.h == 4;
        for (int i = 0; same && i < 16; i++)
            if ((back.px[i] & 0xFFFFFF) != (src[i] & 0xFFFFFF)) same = 0;
        ok("QOI decodes back to the same pixels, exactly", same,
           drc == 0 ? "a pixel differs" : uimg_last_error());
        if (drc == 0) uimg_free(&back);
        free(bytes);
    }

    bytes = 0;
    len = 0;
    rc = uimg_encode(&enc, "png", &bytes, &len);
    ok("PNG encodes", rc == 0 && bytes && len > 8, uimg_last_error());
    if (rc == 0) {
        struct uimg_info info;
        int irc = uimg_info(bytes, len, &info);
        char d4[96];
        snprintf(d4, sizeof d4, "info rc=%d %dx%d %s", irc, info.w, info.h,
                 info.format ? info.format : "?");
        ok("a written PNG reads back its own header",
           irc == 0 && info.w == 4 && info.h == 4, d4);

        // THE ROUND TRIP IS THE WEAK CHECK AND IT IS HERE ANYWAY. An
        // encoder and decoder that share a mistake pass it, which is why
        // the real oracle is Pillow and zlib on the host
        // (tools/hostchecks/uimg_codec_hostcheck.py). What this adds is the half
        // that harness cannot see: both halves running in RING 3, on
        // this heap, on the machine that ships.
        struct uimg back;
        int drc = uimg_decode(bytes, len, &back);
        int same = drc == 0 && back.w == 4 && back.h == 4;
        for (int i = 0; same && i < 16; i++)
            if ((back.px[i] & 0xFFFFFF) != (src[i] & 0xFFFFFF)) same = 0;
        ok("PNG decodes back to the same pixels, exactly", same,
           drc == 0 ? "a pixel differs" : uimg_last_error());
        if (drc == 0) uimg_free(&back);

        // A CORRUPTED CHUNK MUST NOT DECODE. Flipping a byte inside IDAT
        // leaves every length and the signature intact, so a decoder
        // that skipped the CRC produces a picture rather than an error.
        bytes[len - 8] ^= 0xFF;
        struct uimg wrecked;
        int brc = uimg_decode(bytes, len, &wrecked);
        ok("a corrupted PNG is refused, not decoded", brc < 0,
           "a damaged file decoded anyway");
        if (brc == 0) uimg_free(&wrecked);
        free(bytes);
    }

    // EVERY DEPTH THE SPEC ALLOWS IS READ NOW (tools/hostchecks/uimg_codec_hostcheck.py
    // checks each against Pillow); one it FORBIDS for the colour type is a
    // broken file, -EINVAL. Truecolour at 4 bits is the example: legal for
    // grey and palette, never for RGB. The header is hand-built.
    {
        static uint8_t hdr[] = {
            137, 'P', 'N', 'G', '\r', '\n', 26, '\n',
            0, 0, 0, 13, 'I', 'H', 'D', 'R',
            0, 0, 0, 4, 0, 0, 0, 4,   // 4x4
            4,                         // bit depth 4 -- the point
            2, 0, 0, 0,                // truecolour, deflate, adaptive, none
            0, 0, 0, 0,                // CRC, filled in below
        };
        uint32_t crc = kcrc32(hdr + 12, 4 + 13);
        hdr[29] = (uint8_t)(crc >> 24); hdr[30] = (uint8_t)(crc >> 16);
        hdr[31] = (uint8_t)(crc >> 8);  hdr[32] = (uint8_t)crc;
        struct uimg deep;
        int nrc = uimg_decode(hdr, sizeof hdr, &deep);
        char d5[96];
        snprintf(d5, sizeof d5, "rc=%d (%s)", nrc, uimg_last_error());
        ok("a depth impossible for its colour type is -EINVAL", nrc == -EINVAL, d5);
    }

    // JPEG ROUND TRIPS IN THE GUEST. The host harness
    // (tools/hostchecks/uimg_hostcheck.py) is what compares our encoder against
    // libjpeg's; what this adds is that both halves work HERE, on this
    // heap, in ring 3 -- and reading back what we wrote is the shape
    // that catches an encoder and a decoder disagreeing about the file
    // they both produced.
    rc = uimg_encode(&enc, "jpeg", &bytes, &len);
    char djpg[96];
    snprintf(djpg, sizeof djpg, "rc=%d (%s)", rc, uimg_last_error());
    ok("a JPEG can be written", rc == 0 && len > 0, djpg);
    if (rc == 0) {
        struct uimg back;
        int brc = uimg_decode(bytes, len, &back);
        snprintf(djpg, sizeof djpg, "rc=%d, %dx%d want %dx%d", brc,
                 brc == 0 ? back.w : 0, brc == 0 ? back.h : 0, enc.w, enc.h);
        ok("...and read back at the same size",
           brc == 0 && back.w == enc.w && back.h == enc.h, djpg);
        if (brc == 0) uimg_free(&back);
        free(bytes);
    }

    // An unknown FORMAT NAME is still -ENOTSUP, which is the branch the
    // JPEG encoder's arrival took the last caller away from.
    rc = uimg_encode(&enc, "webp", &bytes, &len);
    ok("a format this build cannot write is -ENOTSUP", rc == -ENOTSUP,
       uimg_last_error());

    // THE BOX REDUCER (media/uimg_reduce.h), against arithmetic done by hand.
    {
        uint32_t px4[8] = { 0xFF000000, 0xFF0A1428, 0xFF141E32, 0xFF1E283C,
                            0xFF28323C, 0xFF323C46, 0xFF3C4650, 0xFF46505A };
        struct uimg_reduce r;
        struct uimg o;
        uimg_reduce_init(&r, 4, 2, 2, 2, 0);
        uimg_reduce_row(&r, px4);
        uimg_reduce_row(&r, px4 + 4);
        int rc2 = uimg_reduce_finish(&r, &o);
        // Block 0, each channel the ROUNDED average of its four pixels.
        uint32_t want0 = 0xFF000000u | (((0x00 + 0x0A + 0x28 + 0x32 + 2) / 4) << 16) |
                         (((0x00 + 0x14 + 0x32 + 0x3C + 2) / 4) << 8) | ((0x00 + 0x28 + 0x3C + 0x46 + 2) / 4);
        char dr[96];
        snprintf(dr, sizeof dr, "rc=%d %dx%d px0=%08x want %08x", rc2, o.w, o.h,
                 rc2 == 0 ? o.px[0] : 0, want0);
        ok("a 2x2 block is the average of its four pixels", rc2 == 0 && o.w == 2 && o.h == 1 &&
           o.px[0] == want0, dr);
        if (rc2 == 0) uimg_free(&o);

        // ALPHA-WEIGHTED: one opaque red pixel and three transparent black
        // ones average to red at a quarter alpha, not to dark red.
        uint32_t pa[4] = { 0xFFFF0000, 0x00000000, 0x00000000, 0x00000000 };
        uimg_reduce_init(&r, 2, 2, 2, 2, 1);
        uimg_reduce_row(&r, pa);
        uimg_reduce_row(&r, pa + 2);
        rc2 = uimg_reduce_finish(&r, &o);
        snprintf(dr, sizeof dr, "rc=%d px0=%08x", rc2, rc2 == 0 ? o.px[0] : 0);
        ok("a transparent pixel's colour does not bleed into the average",
           rc2 == 0 && o.px[0] == 0x3FFF0000u, dr);
        if (rc2 == 0) uimg_free(&o);
    }

    // DECODED REDUCED = DECODED, THEN REDUCED -- the same picture, by the
    // same reducer, with or without the full-size copy -- on a picture
    // with alpha and a partial block at each edge.
    {
        struct uimg pic = { .w = 37, .h = 23, .has_alpha = 1 };
        pic.px = malloc(37 * 23 * 4);
        for (int i = 0; i < 37 * 23; i++)
            pic.px[i] = ((uint32_t)(i * 7 % 256) << 24) | ((uint32_t)(i * 13 % 256) << 16) |
                        ((uint32_t)(i * 29 % 256) << 8) | (uint32_t)(i % 256);
        uint8_t *q;
        size_t qn;
        int rc2 = uimg_encode(&pic, "qoi", &q, &qn);
        struct uimg full, viaR, red;
        const struct uimg_codec *c = rc2 == 0 ? uimg_probe(q, qn) : 0;
        int ok1 = c && c->decode_reduced && uimg_decode(q, qn, &full) == 0;
        struct uimg_reduce r;
        if (ok1) {
            uimg_reduce_init(&r, full.w, full.h, 4, 3, 1);
            for (int y = 0; y < full.h; y++) uimg_reduce_row(&r, full.px + y * full.w);
            ok1 = uimg_reduce_finish(&r, &viaR) == 0 && c->decode_reduced(q, qn, 4, 3, &red) == 0;
        }
        int same = ok1 && red.w == viaR.w && red.h == viaR.h && red.w == 10 && red.h == 8 &&
                   !memcmp(red.px, viaR.px, (size_t)red.w * red.h * 4);
        ok("a QOI decoded reduced equals the same decode reduced afterwards", same,
           ok1 ? "the pixels differ" : "a decode failed");
        if (ok1) { uimg_free(&full); uimg_free(&viaR); uimg_free(&red); }

        // HEADER-ONLY INFO on a file larger than the prefix read, and the
        // whole thumbnail path from it.
        struct uimg big = { .w = 400, .h = 400, .has_alpha = 0 };
        big.px = malloc(400 * 400 * 4);
        uint32_t seed = 1;
        for (int i = 0; i < 400 * 400; i++) {
            seed = seed * 1103515245u + 12345u;
            big.px[i] = 0xFF000000u | (seed >> 8);
        }
        uint8_t *bq;
        size_t bqn;
        char dr[96];
        if (uimg_encode(&big, "qoi", &bq, &bqn) == 0) {
            FILE *f = fopen("/tmp/uimg_test_big.qoi", "wb");
            if (f) { fwrite(bq, 1, bqn, f); fclose(f); }
            struct uimg_info a1, a2;
            int r1 = uimg_load_info("/tmp/uimg_test_big.qoi", &a1);
            int r2 = uimg_info(bq, bqn, &a2);
            snprintf(dr, sizeof dr, "%lu bytes; %d %dx%d vs %d %dx%d", (unsigned long)bqn, r1, a1.w, a1.h,
                     r2, a2.w, a2.h);
            ok("info from the file's front matches info from all of it",
               bqn > 256 * 1024 && r1 == 0 && r2 == 0 && a1.w == a2.w && a1.h == a2.h &&
               !strcmp(a1.detail, a2.detail), dr);
            struct uimg th;
            int r3 = uimg_load_fit("/tmp/uimg_test_big.qoi", 64, 48, &th);
            snprintf(dr, sizeof dr, "rc=%d %dx%d", r3, r3 == 0 ? th.w : 0, r3 == 0 ? th.h : 0);
            ok("a thumbnail from the file fits its box", r3 == 0 && th.w == 48 && th.h == 48, dr);
            if (r3 == 0) uimg_free(&th);
            remove("/tmp/uimg_test_big.qoi");
            free(bq);
        }
        free(big.px);
        free(pic.px);
        if (rc2 == 0) free(q);
    }

    // A FLAT COLOUR STAYS EXACTLY THAT COLOUR through both shrink paths --
    // the reducer's and the resampler's reciprocals round, and a rounding
    // that lost a step would turn 255 into 254 across a whole picture.
    {
        struct uimg flat2 = { .w = 1001, .h = 333, .has_alpha = 0 };
        flat2.px = malloc((size_t)1001 * 333 * 4);
        for (int i = 0; i < 1001 * 333; i++) flat2.px[i] = 0xFFFF7F01u;
        int exact = 1;
        int sizes[3][2] = { { 37, 11 }, { 250, 83 }, { 600, 200 } };
        for (int k = 0; k < 3; k++) {
            struct uimg sm;
            if (uimg_scale(&flat2, sizes[k][0], sizes[k][1], &sm) != 0) { exact = 0; continue; }
            for (int i = 0; i < sm.w * sm.h; i++) if (sm.px[i] != 0xFFFF7F01u) { exact = 0; break; }
            uimg_free(&sm);
        }
        ok("a flat colour is exact after a big and a small shrink", exact, "a channel moved");
        free(flat2.px);
    }

    // fit maths, which the widget and the wallpaper both depend on
    int fw, fh;
    uimg_fit_size(200, 100, 50, 50, UIMG_FIT_CONTAIN, &fw, &fh);
    ok("contain fits the wide axis", fw == 50 && fh == 25, "wrong contain size");
    uimg_fit_size(200, 100, 50, 50, UIMG_FIT_COVER, &fw, &fh);
    ok("cover fills the short axis", fw == 100 && fh == 50, "wrong cover size");

    return utest_end();
}
