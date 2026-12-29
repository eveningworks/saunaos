// See uinflate.h. DEFLATE both ways, with the zlib and gzip wrappers.
#include "base/uinflate.h"
#include <kcrc.h>
#include <kerrno.h>
#include <stdlib.h>
#include <string.h>

static const char *g_err = "";
const char *uinflate_error(void) { return g_err; }
#define ZFAIL(code, msg) do { g_err = (msg); return (code); } while (0)

// --- the tables both directions share ---------------------------------
//
// RFC 1951 3.2.5. Length code 285 is the odd one: 258 with no extra
// bits, which is why the table stops rather than continuing the run.
const uint16_t uinflate_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51,
    59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
const uint8_t uinflate_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4,
    4, 5, 5, 5, 5, 0
};
const uint16_t uinflate_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385,
    513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
const uint8_t uinflate_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10,
    10, 11, 11, 12, 12, 13, 13
};

#define WSIZE UINFLATE_WSIZE

// --- decoding ---------------------------------------------------------

struct bitr {
    const uint8_t *d;
    size_t n, pos;
    uint32_t acc;
    int nacc;
    int over;      // ran off the end; every later read reads 0
};

static int br_bit(struct bitr *b) {
    if (b->nacc == 0) {
        if (b->pos >= b->n) { b->over = 1; return 0; }
        b->acc = b->d[b->pos++];
        b->nacc = 8;
    }
    int v = (int)(b->acc & 1);
    b->acc >>= 1;
    b->nacc--;
    return v;
}

static uint32_t br_bits(struct bitr *b, int count) {
    uint32_t v = 0;
    for (int i = 0; i < count; i++) v |= (uint32_t)br_bit(b) << i;
    return v;
}

// Altered from zlib's puff.c, (C) 2002-2013 Mark Adler (LICENSE, "Adapted
// code"). A canonical Huffman code: how many codes of
// each length, and the symbols in canonical order. Decoding walks one
// bit at a time down the length classes.
//
// A TABLE-DRIVEN DECODER IS FASTER AND THIS IS NOT IT, deliberately. The
// fast version builds a lookup indexed by the next 9 bits and needs a
// second level for longer codes; its bugs are in the second level, which
// only rare inputs reach. This one is a dozen lines and is wrong or
// right for every input alike.
#define MAXBITS 15
struct huff {
    short count[MAXBITS + 1];
    short symbol[288];
};

static int huff_build(struct huff *h, const uint8_t *lengths, int n) {
    for (int i = 0; i <= MAXBITS; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    if (h->count[0] == n) return 0;   // no codes at all: legal for distances

    // INCOMPLETE CODES ARE REFUSED, except the one-symbol case the
    // format genuinely produces. A code with slack decodes some bit
    // patterns to nothing, and a decoder that does not check it walks
    // off the end of its own table on a corrupt file.
    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;      // over-subscribed
    }

    short offs[MAXBITS + 1];
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) offs[len + 1] = offs[len] + h->count[len];
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (short)i;
    return left;                      // 0 = complete, >0 = incomplete
}

static int huff_decode(struct bitr *b, const struct huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        code |= br_bit(b);
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

// Where decompressed bytes go: a 32 KiB history window (back-references
// need it) plus a chunk handed to the caller's callback.
struct sink {
    uint8_t *win;          // the caller's scratch, circular
    size_t wpos;
    uint8_t *buf;          // the caller's scratch too; see uinflate.h
    size_t nbuf;
    uinflate_out out;
    void *ctx;
    size_t total;
    int stopped;
    uint32_t adler_a, adler_b;
    uint32_t crc;
    int want_adler, want_crc;   // only the wrapper's own: zlib's, gzip's
};

// Both checksums run over the DECOMPRESSED bytes, a chunk at a time as it
// leaves -- per byte they were a third of a PNG's decode. Adler-32 defers
// its modulo as zlib does: 5552 is the most bytes before b can pass 2^32.
static void sink_sums(struct sink *s, const uint8_t *p, size_t n) {
    if (s->want_crc) s->crc = kcrc32_update(s->crc, p, n);
    if (!s->want_adler) return;
    uint32_t a = s->adler_a, b = s->adler_b;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521;
        b %= 65521;
    }
    s->adler_a = a;
    s->adler_b = b;
}

static int sink_flush(struct sink *s) {
    if (!s->nbuf) return 0;
    // Summed before the caller sees the chunk: a caller-supplied sink may
    // refuse the data, and the stream is still what it is.
    sink_sums(s, s->buf, s->nbuf);
    if (s->out && !s->stopped && s->out(s->ctx, s->buf, s->nbuf) != 0)
        s->stopped = 1;
    s->nbuf = 0;
    return s->stopped ? -1 : 0;
}

static int sink_byte(struct sink *s, uint8_t v) {
    s->win[s->wpos] = v;
    s->wpos = (s->wpos + 1) & (WSIZE - 1);
    s->buf[s->nbuf++] = v;
    s->total++;
    if (s->nbuf == UINFLATE_CHUNK) return sink_flush(s);
    return 0;
}

_Static_assert(2 * sizeof(struct huff) <= UINFLATE_TABLES,
               "the scratch's table area must hold both Huffman tables");

// `open`: the input may end, byte-aligned, where a block header would
// start -- the end of a stream that stopped at a sync flush.
static int inflate_blocks(struct bitr *b, struct sink *s,
                          struct uinflate_scratch *scratch, int open) {
    // INTO THE CALLER'S SCRATCH, not the frame: two of these plus the
    // code-length table put this function three times over the ring-3
    // frame budget (uinflate.h).
    struct huff *lp = (struct huff *)scratch->tables;
    struct huff *dp = lp + 1;
#define lit  (*lp)
#define dist (*dp)
    static const uint8_t FIXED_ORDER[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int last = 0;

    while (!last) {
        if (open && b->nacc == 0 && b->pos >= b->n) break;
        last = br_bit(b);
        int type = (int)br_bits(b, 2);
        if (b->over) ZFAIL(-EINVAL, "the compressed stream ends mid-block");

        if (type == 0) {
            // Stored: discard the partial byte, then LEN and its
            // one's-complement, which is the only integrity check a
            // stored block has.
            b->acc = 0;
            b->nacc = 0;
            if (b->pos + 4 > b->n) ZFAIL(-EINVAL, "a stored block is truncated");
            unsigned len = (unsigned)b->d[b->pos] | ((unsigned)b->d[b->pos + 1] << 8);
            unsigned nlen = (unsigned)b->d[b->pos + 2] | ((unsigned)b->d[b->pos + 3] << 8);
            b->pos += 4;
            if ((len ^ 0xFFFFu) != nlen)
                ZFAIL(-EINVAL, "a stored block's length does not match its complement");
            if (b->pos + len > b->n) ZFAIL(-EINVAL, "a stored block runs past the input");
            for (unsigned i = 0; i < len; i++)
                if (sink_byte(s, b->d[b->pos++]) < 0) ZFAIL(-EIO, "the reader stopped");
            continue;
        }

        if (type == 1) {
            uint8_t l[288], d[30];
            for (int i = 0; i < 144; i++) l[i] = 8;
            for (int i = 144; i < 256; i++) l[i] = 9;
            for (int i = 256; i < 280; i++) l[i] = 7;
            for (int i = 280; i < 288; i++) l[i] = 8;
            for (int i = 0; i < 30; i++) d[i] = 5;
            huff_build(&lit, l, 288);
            huff_build(&dist, d, 30);
        } else if (type == 2) {
            int hlit = (int)br_bits(b, 5) + 257;
            int hdist = (int)br_bits(b, 5) + 1;
            int hclen = (int)br_bits(b, 4) + 4;
            if (hlit > 286 || hdist > 30)
                ZFAIL(-EINVAL, "a dynamic block declares too many codes");

            uint8_t clen[19];
            memset(clen, 0, sizeof clen);
            for (int i = 0; i < hclen; i++) clen[FIXED_ORDER[i]] = (uint8_t)br_bits(b, 3);
            struct huff cl;
            if (huff_build(&cl, clen, 19) != 0)
                ZFAIL(-EINVAL, "a dynamic block's code-length code is not a complete prefix code");

            // The lengths for the literal and distance alphabets are
            // themselves compressed, with three repeat codes. 16 copies
            // the PREVIOUS length, which is why the very first symbol
            // cannot be a 16 -- a file that starts with one is corrupt
            // and would otherwise read uninitialised memory.
            uint8_t lens[288 + 30];
            int i = 0;
            while (i < hlit + hdist) {
                int sym = huff_decode(b, &cl);
                if (sym < 0 || b->over) ZFAIL(-EINVAL, "a code length is unreadable");
                if (sym < 16) {
                    lens[i++] = (uint8_t)sym;
                } else if (sym == 16) {
                    if (i == 0) ZFAIL(-EINVAL, "a code-length repeat with nothing to repeat");
                    uint8_t prev = lens[i - 1];
                    int rep = 3 + (int)br_bits(b, 2);
                    while (rep-- && i < hlit + hdist) lens[i++] = prev;
                } else if (sym == 17) {
                    int rep = 3 + (int)br_bits(b, 3);
                    while (rep-- && i < hlit + hdist) lens[i++] = 0;
                } else {
                    int rep = 11 + (int)br_bits(b, 7);
                    while (rep-- && i < hlit + hdist) lens[i++] = 0;
                }
            }
            if (lens[256] == 0)
                ZFAIL(-EINVAL, "a dynamic block has no end-of-block code");
            if (huff_build(&lit, lens, hlit) != 0)
                ZFAIL(-EINVAL, "a dynamic block's literal code is not a complete prefix code");
            // An INCOMPLETE distance code is legal when there is at most
            // one distance -- a block of pure literals declares one --
            // so only an over-subscribed one is refused here.
            if (huff_build(&dist, lens + hlit, hdist) < 0)
                ZFAIL(-EINVAL, "a dynamic block's distance code is over-subscribed");
        } else {
            ZFAIL(-EINVAL, "a block claims the reserved type 3");
        }

        for (;;) {
            int sym = huff_decode(b, &lit);
            if (sym < 0 || b->over) ZFAIL(-EINVAL, "the compressed stream ends mid-symbol");
            if (sym < 256) {
                if (sink_byte(s, (uint8_t)sym) < 0) ZFAIL(-EIO, "the reader stopped");
                continue;
            }
            if (sym == 256) break;

            sym -= 257;
            if (sym >= 29) ZFAIL(-EINVAL, "an invalid length code");
            int length = uinflate_len_base[sym] + (int)br_bits(b, uinflate_len_extra[sym]);

            int dsym = huff_decode(b, &dist);
            if (dsym < 0 || dsym >= 30) ZFAIL(-EINVAL, "an invalid distance code");
            size_t distance = uinflate_dist_base[dsym] + (size_t)br_bits(b, uinflate_dist_extra[dsym]);
            if (b->over) ZFAIL(-EINVAL, "the compressed stream ends mid-match");
            // BEFORE THE START OF THE STREAM. The window is circular, so
            // without this a distance larger than what has been produced
            // reads whatever the previous stream left there -- which
            // decodes to a plausible picture made of someone else's data.
            if (distance > s->total)
                ZFAIL(-EINVAL, "a match points before the start of the stream");

            // Byte at a time, because an overlapping copy is how a run
            // is encoded: distance 1 with length 100 means "repeat the
            // last byte 100 times", and a memcpy would read ahead of
            // what it is writing.
            for (int k = 0; k < length; k++) {
                uint8_t v = s->win[(s->wpos - distance) & (WSIZE - 1)];
                if (sink_byte(s, v) < 0) ZFAIL(-EIO, "the reader stopped");
            }
        }
    }
    return 0;
}
#undef lit
#undef dist

static uint32_t be32(const uint8_t *d) {
    return ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) |
           ((uint32_t)d[2] << 8) | (uint32_t)d[3];
}
static uint32_t le32(const uint8_t *d) {
    return (uint32_t)d[0] | ((uint32_t)d[1] << 8) |
           ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
}

static void sink_init(struct sink *s, struct uinflate_scratch *scratch, enum uinflate_wrap wrap,
                      uinflate_out out, void *ctx) {
    memset(s, 0, sizeof *s);
    s->win = scratch->window;
    s->buf = scratch->chunk;
    s->out = out;
    s->ctx = ctx;
    s->adler_a = 1;
    s->crc = KCRC32_INIT;
    s->want_adler = wrap == UINFLATE_ZLIB;
    s->want_crc = wrap == UINFLATE_GZIP;
}

// Where the deflate stream starts in the gzip member at `d`, or an errno.
static long gzip_header(const uint8_t *d, size_t n) {
    if (n < 18) ZFAIL(-EINVAL, "too short to be a gzip member");
    if (d[0] != 0x1F || d[1] != 0x8B) ZFAIL(-EINVAL, "no gzip magic");
    if (d[2] != 8) ZFAIL(-ENOTSUP, "a gzip member compressed with something other than deflate");
    unsigned flg = d[3];
    if (flg & 0xE0) ZFAIL(-EINVAL, "a gzip member sets reserved flags");
    size_t p = 10;
    if (flg & 0x04) {                     // FEXTRA
        if (p + 2 > n) ZFAIL(-EINVAL, "a truncated gzip extra field");
        size_t xlen = (size_t)d[p] | ((size_t)d[p + 1] << 8);
        p += 2 + xlen;
    }
    if (flg & 0x08) { while (p < n && d[p]) p++; p++; }   // FNAME
    if (flg & 0x10) { while (p < n && d[p]) p++; p++; }   // FCOMMENT
    if (flg & 0x02) p += 2;                                // FHCRC
    if (p + 8 > n) ZFAIL(-EINVAL, "a truncated gzip member");
    return (long)p;
}

// A GZIP FILE IS A SERIES OF MEMBERS (RFC 1952 2.2), read as one: `cat
// a.gz b.gz`, and pigz and bgzip, which write many. Zeroes after the last
// are a tape's padding; anything else there is refused.
static int inflate_gzip(const uint8_t *d, size_t n, struct uinflate_scratch *scratch,
                        uinflate_out out, void *ctx, size_t *out_len) {
    size_t at = 0, total = 0;
    int rc;
    do {
        long start = gzip_header(d + at, n - at);
        if (start < 0) { rc = (int)start; break; }
        struct sink s;
        sink_init(&s, scratch, UINFLATE_GZIP, out, ctx);
        struct bitr b = { d + at + start, n - at - (size_t)start, 0, 0, 0, 0 };
        rc = inflate_blocks(&b, &s, scratch, 0);
        if (rc == 0 && sink_flush(&s) < 0) { g_err = "the reader stopped"; rc = -EIO; }
        total += s.total;
        if (rc) break;
        // br_bit() takes a byte at a time, so `pos` is where the trailer starts.
        at += (size_t)start + b.pos;
        if (n - at < 8) { g_err = "a truncated gzip member"; rc = -EINVAL; break; }
        // ISIZE is the length modulo 2^32, so this compares the low word:
        // a >4 GiB member is not wrong, it is bigger than the field.
        if (le32(d + at) != KCRC32_FINAL(s.crc)) {
            g_err = "the gzip member's crc32 does not match";
            rc = -EINVAL;
        } else if (le32(d + at + 4) != (uint32_t)s.total) {
            g_err = "the gzip member's length does not match";
            rc = -EINVAL;
        }
        at += 8;
        if (rc == 0 && at < n && d[at] == 0) {
            while (at < n && d[at] == 0) at++;
            if (at < n) { g_err = "bytes after the end of the gzip stream"; rc = -EINVAL; }
        }
    } while (rc == 0 && at < n);
    if (out_len) *out_len = total;
    return rc;
}

int uinflate(const void *src, size_t n, enum uinflate_wrap wrap,
             struct uinflate_scratch *scratch,
             uinflate_out out, void *ctx, size_t *out_len) {
    if (!scratch) ZFAIL(-EINVAL, "no scratch buffer");
    const uint8_t *d = src;
    if (wrap == UINFLATE_GZIP) return inflate_gzip(d, n, scratch, out, ctx, out_len);
    size_t start = 0, trailer = 0;

    if (wrap == UINFLATE_ZLIB || wrap == UINFLATE_ZLIB_OPEN) {
        if (n < (wrap == UINFLATE_ZLIB ? 6u : 2u)) ZFAIL(-EINVAL, "too short to be a zlib stream");
        // CM must be 8 and the two header bytes are a multiple of 31.
        if ((d[0] & 0x0F) != 8) ZFAIL(-EINVAL, "not deflate-compressed");
        if (((unsigned)d[0] << 8 | d[1]) % 31)
            ZFAIL(-EINVAL, "the zlib header's check bits are wrong");
        if (d[1] & 0x20) ZFAIL(-ENOTSUP, "a preset dictionary, which this build has no way to supply");
        start = 2;
        trailer = wrap == UINFLATE_ZLIB ? 4 : 0;
    }
    if (start + trailer > n) ZFAIL(-EINVAL, "a truncated stream");

    struct sink s;
    sink_init(&s, scratch, wrap, out, ctx);
    struct bitr b = { d + start, n - start - trailer, 0, 0, 0, 0 };
    int rc = inflate_blocks(&b, &s, scratch, wrap == UINFLATE_ZLIB_OPEN);
    if (rc == 0 && sink_flush(&s) < 0) { g_err = "the reader stopped"; rc = -EIO; }

    if (rc == 0 && wrap == UINFLATE_ZLIB && be32(d + n - 4) != ((s.adler_b << 16) | s.adler_a)) {
        g_err = "the zlib stream's adler32 does not match";
        rc = -EINVAL;
    }

    if (out_len) *out_len = s.total;
    return rc;
}

// --- the two convenience shapes ---------------------------------------

struct into_ctx { uint8_t *dst; size_t cap, len; };

static int into_out(void *vctx, const uint8_t *data, size_t n) {
    struct into_ctx *c = vctx;
    if (c->len + n > c->cap) return -1;   // refuse, never truncate
    memcpy(c->dst + c->len, data, n);
    c->len += n;
    return 0;
}

int uinflate_into(const void *src, size_t n, enum uinflate_wrap wrap,
                  struct uinflate_scratch *scratch,
                  void *dst, size_t cap, size_t *out_len) {
    struct into_ctx c = { dst, cap, 0 };
    int rc = uinflate(src, n, wrap, scratch, into_out, &c, out_len);
    if (rc == -EIO) ZFAIL(-EINVAL, "the stream decompresses to more than it should");
    return rc;
}

// --- compressing ------------------------------------------------------
//
// One module, both directions, one place to test.

struct bitw {
    uint8_t *buf;
    size_t cap, len;
    uint32_t acc;
    int nacc;
    int full;
};

static void bw_bits(struct bitw *b, uint32_t v, int n) {
    b->acc |= v << b->nacc;
    b->nacc += n;
    while (b->nacc >= 8) {
        if (b->len >= b->cap) { b->full = 1; b->nacc = 0; b->acc = 0; return; }
        b->buf[b->len++] = (uint8_t)b->acc;
        b->acc >>= 8;
        b->nacc -= 8;
    }
}

static void bw_flush(struct bitw *b) {
    if (b->nacc > 0) bw_bits(b, 0, 8 - b->nacc);
}

// A Huffman code is packed MOST significant bit first while everything
// else in deflate is least significant bit first, so a code goes out
// reversed. Getting this backwards writes a file that is structurally
// perfect and decodes to noise.
static uint32_t bit_reverse(uint32_t v, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) { r = (r << 1) | (v & 1); v >>= 1; }
    return r;
}

// uinflate_len_base[] and uinflate_dist_base[] turned round: which code
// a length (3..258) or a distance (1..32768) falls in.
static int len_code(int len) {
    int l = len - 3;
    if (len == 258) return 28;
    if (l < 8) return l;
    int n = 31 - __builtin_clz((unsigned)l);
    return (n - 1) * 4 + ((l >> (n - 2)) & 3);
}

static int dist_code(int dist) {
    int d = dist - 1;
    if (d < 4) return d;
    int n = 31 - __builtin_clz((unsigned)d);
    return 2 * n + ((d >> (n - 1)) & 1);
}

#define DEF_HBITS  15
#define DEF_HSIZE  (1 << DEF_HBITS)
#define DEF_MINLEN 3
#define DEF_MAXLEN 258
#define DEF_FAR    4096   // a 3-byte match from further away costs more than 3 literals
// A LIVE stream's chain depth (udeflate_sync()): a frame is sent once,
// and late is worse than large. On a 1080p desktop's ZRLE tiles, 8 cost
// 1% in size.
#define DEF_PROBES_LIVE 8
#define DEF_LAZY_MIN    16   // a depth from here on also looks one byte ahead
#define DEF_TOKENS 16384     // literals and matches in one block

#define LIT_SYMS  286
#define DIST_SYMS 30
#define CL_SYMS   19

struct hcode {
    uint32_t freq[LIT_SYMS + 2];
    uint16_t code[LIT_SYMS + 2];   // reversed already
    uint8_t  len[LIT_SYMS + 2];
};

struct deflater {
    int32_t head[DEF_HSIZE], prev[WSIZE];
    // A literal, or a match: the top bit, distance - 1, length - 3.
    uint32_t tok[DEF_TOKENS];
    int ntok;
    struct hcode lit, dist, cl;
    uint32_t sorted[LIT_SYMS + 2];
    uint16_t order[LIT_SYMS + 2];
    uint8_t  lens[LIT_SYMS + DIST_SYMS], rle[LIT_SYMS + DIST_SYMS], rle_extra[LIT_SYMS + DIST_SYMS];
    int nrle;
};

static uint32_t def_hash(const uint8_t *p) {
    return (((uint32_t)p[0] << 10) ^ ((uint32_t)p[1] << 5) ^ (uint32_t)p[2])
           & (DEF_HSIZE - 1);
}

size_t udeflate_bound(size_t n) { return n + n / 8 + 128; }

// Canonical codes from the lengths (RFC 1951 3.2.2).
static void codes_from_lengths(struct hcode *h, int n) {
    uint32_t count[MAXBITS + 1] = { 0 }, next[MAXBITS + 2] = { 0 };
    for (int i = 0; i < n; i++) count[h->len[i]]++;
    count[0] = 0;
    for (int b = 1; b <= MAXBITS; b++) next[b + 1] = (next[b] + count[b]) << 1;
    for (int i = 0; i < n; i++)
        h->code[i] = h->len[i] ? (uint16_t)bit_reverse(next[h->len[i]]++, h->len[i]) : 0;
}

// The code lengths of a minimum-redundancy code, in place, from
// frequencies in ascending order (Moffat and Katajainen, 1995).
static void min_redundancy(uint32_t *a, int n) {
    a[0] += a[1];
    int root = 0, leaf = 2;
    for (int next = 1; next < n - 1; next++) {
        if (leaf >= n || a[root] < a[leaf]) { a[next] = a[root]; a[root++] = (uint32_t)next; }
        else a[next] = a[leaf++];
        if (leaf >= n || (root < next && a[root] < a[leaf])) { a[next] += a[root]; a[root++] = (uint32_t)next; }
        else a[next] += a[leaf++];
    }
    a[n - 2] = 0;
    for (int next = n - 3; next >= 0; next--) a[next] = a[a[next]] + 1;
    int avail = 1, depth = 0, next = n - 1;
    root = n - 2;
    while (avail > 0) {
        int used = 0;
        while (root >= 0 && a[root] == (uint32_t)depth) { used++; root--; }
        while (avail > used) { a[next--] = (uint32_t)depth; avail--; }
        avail = 2 * used;
        depth++;
    }
}

// Lengths and codes for `h`'s frequencies, none longer than `max` bits.
// AT LEAST TWO SYMBOLS GET A CODE, used or not: a one-symbol code is
// incomplete, which some decoders refuse (zlib forces two as well).
static void huff_make(struct deflater *d, struct hcode *h, int n, int max) {
    int used = 0;
    for (int i = 0; i < n; i++) used += h->freq[i] != 0;
    for (int i = 0; used < 2; i++) if (!h->freq[i]) { h->freq[i] = 1; used++; }

    int m = 0;
    for (int i = 0; i < n; i++) if (h->freq[i]) d->order[m++] = (uint16_t)i;
    for (int gap = m / 2; gap > 0; gap /= 2)          // a shell sort: ~300 at most
        for (int i = gap; i < m; i++) {
            uint16_t v = d->order[i];
            int j = i;
            for (; j >= gap && h->freq[d->order[j - gap]] > h->freq[v]; j -= gap) d->order[j] = d->order[j - gap];
            d->order[j] = v;
        }
    for (int i = 0; i < m; i++) d->sorted[i] = h->freq[d->order[i]];
    min_redundancy(d->sorted, m);

    // Too long a code is cut to `max`, and the space that oversubscribes
    // is taken back from the shorter ones, a leaf at a time.
    uint32_t count[MAXBITS + 2] = { 0 }, total = 0;
    for (int i = 0; i < m; i++) count[d->sorted[i] > (uint32_t)max ? (uint32_t)max : d->sorted[i]]++;
    for (int b = 1; b <= max; b++) total += count[b] << (max - b);
    for (; total > (1u << max); total--) {
        count[max]--;
        for (int b = max - 1; b > 0; b--)
            if (count[b]) { count[b]--; count[b + 1] += 2; break; }
    }
    memset(h->len, 0, sizeof h->len);
    for (int i = 0, b = max; b > 0; b--)              // the rarest get the longest
        for (uint32_t k = 0; k < count[b]; k++) h->len[d->order[i++]] = (uint8_t)b;
    codes_from_lengths(h, n);
}

static void rle_put(struct deflater *d, int sym, int extra) {
    d->rle[d->nrle] = (uint8_t)sym;
    d->rle_extra[d->nrle++] = (uint8_t)extra;
    d->cl.freq[sym]++;
}

// The two codes' lengths as RFC 1951's repeat symbols, and their own code.
static void rle_lengths(struct deflater *d, int hlit, int hdist) {
    int n = hlit + hdist;
    memcpy(d->lens, d->lit.len, (size_t)hlit);
    memcpy(d->lens + hlit, d->dist.len, (size_t)hdist);
    d->nrle = 0;
    memset(d->cl.freq, 0, sizeof d->cl.freq);
    for (int i = 0; i < n; ) {
        int v = d->lens[i], run = 1;
        while (i + run < n && d->lens[i + run] == v) run++;
        i += run;
        if (v) { rle_put(d, v, 0); run--; }
        while (run >= 3) {
            int most = v ? 6 : 138, k = run < most ? run : most;
            if (v) rle_put(d, 16, k - 3);
            else if (k <= 10) rle_put(d, 17, k - 3);
            else rle_put(d, 18, k - 11);
            run -= k;
        }
        while (run-- > 0) rle_put(d, v, 0);
    }
    huff_make(d, &d->cl, CL_SYMS, 7);
}

static const uint8_t CL_ORDER[CL_SYMS] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

static int cl_extra(int sym) { return sym == 16 ? 2 : sym == 17 ? 3 : sym == 18 ? 7 : 0; }

static void fixed_codes(struct deflater *d) {
    for (int i = 0; i < LIT_SYMS + 2; i++) d->lit.len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    memset(d->dist.len, 5, DIST_SYMS);
    codes_from_lengths(&d->lit, LIT_SYMS + 2);
    codes_from_lengths(&d->dist, DIST_SYMS);
}

static uint64_t coded_bits(const struct hcode *h, int n) {
    uint64_t bits = 0;
    for (int i = 0; i < n; i++) bits += (uint64_t)h->freq[i] * h->len[i];
    return bits;
}

static void put_stored(struct bitw *b, const uint8_t *src, size_t n, int final) {
    do {
        size_t k = n < 65535 ? n : 65535;
        bw_bits(b, final && k == n ? 1 : 0, 1);
        bw_bits(b, 0, 2);
        bw_flush(b);
        bw_bits(b, (uint32_t)k, 16);
        bw_bits(b, (uint32_t)k ^ 0xFFFFu, 16);
        if (b->full || b->cap - b->len < k) { b->full = 1; return; }
        memcpy(b->buf + b->len, src, k);
        b->len += k;
        src += k;
        n -= k;
    } while (n);
}

// The collected tokens, which spell `src`'s `n` bytes, as one block of
// whichever kind is smallest -- `fixed`: always the fixed code.
static void put_block(struct deflater *d, struct bitw *b, const uint8_t *src, size_t n, int final, int fixed) {
    int hlit = LIT_SYMS, hdist = DIST_SYMS, hclen = CL_SYMS;
    d->lit.freq[256]++;                               // end of block
    if (!fixed) {
        uint64_t extra = 0;
        for (int i = 0; i < 29; i++) extra += (uint64_t)d->lit.freq[257 + i] * uinflate_len_extra[i];
        for (int i = 0; i < DIST_SYMS; i++) extra += (uint64_t)d->dist.freq[i] * uinflate_dist_extra[i];
        fixed_codes(d);
        uint64_t as_fixed = coded_bits(&d->lit, LIT_SYMS) + coded_bits(&d->dist, DIST_SYMS) + extra;
        huff_make(d, &d->lit, LIT_SYMS, MAXBITS);
        huff_make(d, &d->dist, DIST_SYMS, MAXBITS);
        while (hlit > 257 && !d->lit.len[hlit - 1]) hlit--;
        while (hdist > 1 && !d->dist.len[hdist - 1]) hdist--;
        rle_lengths(d, hlit, hdist);
        while (hclen > 4 && !d->cl.len[CL_ORDER[hclen - 1]]) hclen--;
        uint64_t as_dynamic = coded_bits(&d->lit, LIT_SYMS) + coded_bits(&d->dist, DIST_SYMS) + extra +
                              14 + 3 * (uint64_t)hclen;
        for (int i = 0; i < d->nrle; i++) as_dynamic += (uint64_t)(d->cl.len[d->rle[i]] + cl_extra(d->rle[i]));
        uint64_t as_stored = 8 * (uint64_t)n + 40 * (uint64_t)(n / 65535 + 1);
        if (as_stored < as_fixed && as_stored < as_dynamic) {
            put_stored(b, src, n, final);
            goto done;
        }
        fixed = as_fixed <= as_dynamic;
    }
    bw_bits(b, final ? 1 : 0, 1);
    bw_bits(b, fixed ? 1 : 2, 2);
    if (fixed) {
        fixed_codes(d);
    } else {
        bw_bits(b, (uint32_t)(hlit - 257), 5);
        bw_bits(b, (uint32_t)(hdist - 1), 5);
        bw_bits(b, (uint32_t)(hclen - 4), 4);
        for (int i = 0; i < hclen; i++) bw_bits(b, d->cl.len[CL_ORDER[i]], 3);
        for (int i = 0; i < d->nrle; i++) {
            int s = d->rle[i];
            bw_bits(b, d->cl.code[s], d->cl.len[s]);
            if (cl_extra(s)) bw_bits(b, d->rle_extra[i], cl_extra(s));
        }
    }
    for (int i = 0; i < d->ntok && !b->full; i++) {
        uint32_t t = d->tok[i];
        if (!(t & 0x80000000u)) { bw_bits(b, d->lit.code[t], d->lit.len[t]); continue; }
        int len = (int)(t & 0xFF) + 3, dist = (int)((t >> 8) & 0x7FFF) + 1;
        int lc = len_code(len), dc = dist_code(dist);
        bw_bits(b, d->lit.code[257 + lc], d->lit.len[257 + lc]);
        if (uinflate_len_extra[lc]) bw_bits(b, (uint32_t)(len - uinflate_len_base[lc]), uinflate_len_extra[lc]);
        bw_bits(b, d->dist.code[dc], d->dist.len[dc]);
        if (uinflate_dist_extra[dc])
            bw_bits(b, (uint32_t)(dist - uinflate_dist_base[dc]), uinflate_dist_extra[dc]);
    }
    bw_bits(b, d->lit.code[256], d->lit.len[256]);
done:
    d->ntok = 0;
    memset(d->lit.freq, 0, sizeof d->lit.freq);
    memset(d->dist.freq, 0, sizeof d->dist.freq);
}

static void tok_literal(struct deflater *d, uint8_t c) {
    d->tok[d->ntok++] = c;
    d->lit.freq[c]++;
}

static void tok_match(struct deflater *d, int len, int dist) {
    d->tok[d->ntok++] = 0x80000000u | ((uint32_t)(dist - 1) << 8) | (uint32_t)(len - 3);
    d->lit.freq[257 + len_code(len)]++;
    d->dist.freq[dist_code(dist)]++;
}

static void enter(struct deflater *d, const uint8_t *src, size_t n, size_t pos) {
    if (pos + DEF_MINLEN > n) return;
    uint32_t h = def_hash(src + pos);
    d->prev[pos & (WSIZE - 1)] = d->head[h];
    d->head[h] = (int32_t)pos;
}

// The longest match for `pos` among the last `probes` with its hash,
// longer than `best`; its length, or `best` when there is none.
static int find_match(const struct deflater *d, const uint8_t *src, size_t n, size_t pos, int probes,
                      int best, int *dist) {
    if (pos + DEF_MINLEN > n) return best;
    size_t maxl = n - pos;
    if (maxl > DEF_MAXLEN) maxl = DEF_MAXLEN;
    if ((size_t)best >= maxl) return best;
    int32_t cand = d->head[def_hash(src + pos)];
    while (cand >= 0 && probes-- > 0) {
        size_t distance = pos - (size_t)cand;
        if (distance == 0 || distance > WSIZE) break;
        // A longer match must agree at `best` too, which most do not.
        if (src[(size_t)cand + (size_t)best] == src[pos + (size_t)best]) {
            size_t l = 0;
            while (l < maxl && src[(size_t)cand + l] == src[pos + l]) l++;
            if ((int)l > best) {
                best = (int)l;
                *dist = (int)distance;
                if (l >= maxl) break;
            }
        }
        cand = d->prev[(size_t)cand & (WSIZE - 1)];
    }
    return best;
}

// `src` as blocks into `b`, matching over this input alone, so they
// never reach back into an earlier call's -- which is what lets a stream
// be cut into independently made pieces. `live`: udeflate_sync()'s, the
// fixed code and no look ahead, for speed.
static int deflate_blocks(const uint8_t *src, size_t n, struct bitw *b, int final, int probes, int live) {
    struct deflater *d = malloc(sizeof *d);
    if (!d) ZFAIL(-ENOMEM, "no memory for the match tables");
    memset(d->head, 0xFF, sizeof d->head);            // -1, "none"
    memset(d->prev, 0xFF, sizeof d->prev);
    memset(d->lit.freq, 0, sizeof d->lit.freq);
    memset(d->dist.freq, 0, sizeof d->dist.freq);
    d->ntok = 0;

    int lazy = !live && probes >= DEF_LAZY_MIN;
    size_t pos = 0, start = 0;
    // LAZY MATCHING, as zlib's: a match waits one byte, and gives way to
    // a longer one starting there. `held` is that match, for pos - 1.
    int held = 0, held_len = 0, held_dist = 0;
    while (pos < n && !b->full) {
        int len = DEF_MINLEN - 1, dist = 0;
        // A match that is long already is worth no second look.
        if (held_len < DEF_MAXLEN / 2) {
            int from = held_len > len ? held_len : len;
            len = find_match(d, src, n, pos, held_len >= 32 ? probes / 4 + 1 : probes, from, &dist);
            if (!dist || (len == DEF_MINLEN && dist > DEF_FAR && !live)) len = 0;
        } else {
            len = 0;
        }
        enter(d, src, n, pos);
        if (held && held_len) {
            if (len <= held_len) {
                tok_match(d, held_len, held_dist);
                for (int i = 2; i < held_len; i++) enter(d, src, n, ++pos);
                pos++;
                held = held_len = 0;
                goto maybe_flush;
            }
        }
        if (held) tok_literal(d, src[pos - 1]);
        if (lazy) {
            held = 1;
            held_len = len;
            held_dist = dist;
            pos++;
        } else if (len) {
            tok_match(d, len, dist);
            for (int i = 1; i < len; i++) enter(d, src, n, ++pos);
            pos++;
        } else {
            tok_literal(d, src[pos++]);
        }
    maybe_flush:
        if (d->ntok >= DEF_TOKENS - 1) {
            // The held byte belongs to the next block.
            size_t end = pos - (size_t)held;
            put_block(d, b, src + start, end - start, 0, live);
            start = end;
        }
    }
    if (held) {
        if (held_len) tok_match(d, held_len, held_dist);   // cannot be: it ends past n
        else tok_literal(d, src[pos - 1]);
    }
    put_block(d, b, src + start, n - start, final, live);
    free(d);
    return 0;
}

int udeflate_into(const void *src_v, size_t n, enum uinflate_wrap wrap,
                  void *dst_v, size_t cap, size_t *out_len) {
    return udeflate_level_into(src_v, n, wrap, UDEFLATE_NORMAL, dst_v, cap, out_len);
}

int udeflate_level_into(const void *src_v, size_t n, enum uinflate_wrap wrap,
                        enum udeflate_level level, void *dst_v, size_t cap, size_t *out_len) {
    const uint8_t *src = src_v;
    uint8_t *dst = dst_v;
    size_t head = 0;

    if (wrap == UINFLATE_ZLIB_OPEN) ZFAIL(-EINVAL, "an open zlib stream is udeflate_sync()'s");
    if (wrap == UINFLATE_ZLIB) {
        if (cap < 6) ZFAIL(-ENOMEM, "no room for a zlib stream");
        dst[0] = 0x78;   // deflate, 32 KiB window
        dst[1] = 0x01;   // and the two bytes are a multiple of 31
        head = 2;
    } else if (wrap == UINFLATE_GZIP) {
        if (cap < 18) ZFAIL(-ENOMEM, "no room for a gzip member");
        static const uint8_t hdr[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 255 };
        memcpy(dst, hdr, sizeof hdr);
        head = 10;
    }

    size_t tail = (wrap == UINFLATE_RAW) ? 0 : (wrap == UINFLATE_ZLIB ? 4 : 8);
    struct bitw b = { dst + head, cap > head + tail ? cap - head - tail : 0, 0, 0, 0, 0 };
    int rc = deflate_blocks(src, n, &b, 1, (int)level, 0);
    if (rc) return rc;
    bw_flush(&b);
    if (b.full) ZFAIL(-ENOMEM, "the compressed result did not fit");

    size_t len = head + b.len;
    if (wrap == UINFLATE_ZLIB) {
        uint32_t a = 1, s2 = 0;
        for (size_t i = 0; i < n; i++) { a = (a + src[i]) % 65521; s2 = (s2 + a) % 65521; }
        uint32_t sum = (s2 << 16) | a;
        dst[len++] = (uint8_t)(sum >> 24); dst[len++] = (uint8_t)(sum >> 16);
        dst[len++] = (uint8_t)(sum >> 8);  dst[len++] = (uint8_t)sum;
    } else if (wrap == UINFLATE_GZIP) {
        uint32_t crc = kcrc32(src, n);
        dst[len++] = (uint8_t)crc; dst[len++] = (uint8_t)(crc >> 8);
        dst[len++] = (uint8_t)(crc >> 16); dst[len++] = (uint8_t)(crc >> 24);
        uint32_t isz = (uint32_t)n;
        dst[len++] = (uint8_t)isz; dst[len++] = (uint8_t)(isz >> 8);
        dst[len++] = (uint8_t)(isz >> 16); dst[len++] = (uint8_t)(isz >> 24);
    }
    if (out_len) *out_len = len;
    return 0;
}

int udeflate_gz_piece(struct udeflate_gz *st, const void *src, size_t n, int last,
                      void *dst_v, size_t cap, size_t *out_len) {
    uint8_t *dst = dst_v;
    size_t head = 0;
    if (!st->started) {
        if (cap < 10) ZFAIL(-ENOMEM, "no room for a gzip header");
        static const uint8_t hdr[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 255 };
        memcpy(dst, hdr, sizeof hdr);
        head = 10;
        st->crc = KCRC32_INIT;
        st->size = 0;
        if (!st->level) st->level = UDEFLATE_NORMAL;
    }
    size_t tail = last ? 8 : 0;
    struct bitw b = { dst + head, cap > head + tail ? cap - head - tail : 0, 0, 0, 0, 0 };
    int rc = deflate_blocks(src, n, &b, last, (int)st->level, 0);
    if (rc) return rc;
    if (!last) {
        // Byte-aligned so the piece can be written out on its own: the
        // same empty stored block udeflate_sync() ends with.
        bw_bits(&b, 0, 1);
        bw_bits(&b, 0, 2);
        bw_flush(&b);
        bw_bits(&b, 0x0000, 16);
        bw_bits(&b, 0xFFFF, 16);
    } else {
        bw_flush(&b);
    }
    if (b.full) ZFAIL(-ENOMEM, "the compressed result did not fit");
    st->crc = kcrc32_update(st->crc, src, n);
    st->size += (uint32_t)n;
    st->started = 1;
    size_t len = head + b.len;
    if (last) {
        uint32_t crc = KCRC32_FINAL(st->crc);
        dst[len++] = (uint8_t)crc; dst[len++] = (uint8_t)(crc >> 8);
        dst[len++] = (uint8_t)(crc >> 16); dst[len++] = (uint8_t)(crc >> 24);
        dst[len++] = (uint8_t)st->size; dst[len++] = (uint8_t)(st->size >> 8);
        dst[len++] = (uint8_t)(st->size >> 16); dst[len++] = (uint8_t)(st->size >> 24);
    }
    if (out_len) *out_len = len;
    return 0;
}

int udeflate_sync(struct udeflate_stream *st, const void *src, size_t n,
                  void *dst_v, size_t cap, size_t *out_len) {
    uint8_t *dst = dst_v;
    size_t head = 0;
    if (!st->started) {
        if (cap < 2) ZFAIL(-ENOMEM, "no room for a zlib header");
        dst[0] = 0x78;
        dst[1] = 0x01;
        head = 2;
    }
    struct bitw b = { dst + head, cap > head ? cap - head : 0, 0, 0, 0, 0 };
    int rc = deflate_blocks(src, n, &b, 0, DEF_PROBES_LIVE, 1);
    if (rc) return rc;
    // THE SYNC FLUSH: an empty stored block, which byte-aligns the stream
    // (zlib's Z_SYNC_FLUSH). The reader can then decode everything sent
    // so far without the stream ever ending.
    bw_bits(&b, 0, 1);
    bw_bits(&b, 0, 2);
    bw_flush(&b);
    bw_bits(&b, 0x0000, 16);
    bw_bits(&b, 0xFFFF, 16);
    if (b.full) ZFAIL(-ENOMEM, "the compressed result did not fit");
    st->started = 1;
    if (out_len) *out_len = head + b.len;
    return 0;
}
