// base/ucharset.h: Latin-1 and Windows-1252 <-> UTF-8, and code page 437.
#include "base/ucharset.h"

// Windows-1252's 0x80-0x9F, where Latin-1 has C1 controls; 0 for the five
// bytes it leaves undefined.
static const unsigned short CP1252[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178,
};

static unsigned from_byte(unsigned char c, int cp1252) {
    if (cp1252 && c >= 0x80 && c < 0xA0) return CP1252[c - 0x80];
    return c;
}

// A code point's byte, or -1 when the charset has none.
static int to_byte(unsigned cp, int cp1252) {
    if (cp1252 && cp >= 0x80 && cp < 0xA0) return -1;
    if (cp <= 0xFF) return (int)cp;
    for (int i = 0; cp1252 && i < 32; i++)
        if (CP1252[i] == cp) return 0x80 + i;
    return -1;
}

int ucharset_cp1252_byte(unsigned cp) { return to_byte(cp, 1); }

// Code page 437's 0x80-0xFF: accented letters, box drawing, Greek and mathematics.
static const unsigned short CP437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

unsigned ucharset_cp437_cp(unsigned char b) { return b < 0x80 ? b : CP437[b - 0x80]; }

int ucharset_cp437_byte(unsigned cp) {
    if (cp < 0x80) return (int)cp;
    for (int i = 0; i < 128; i++)
        if (CP437[i] == cp) return 0x80 + i;
    return -1;
}

static long to_utf8(char *dst, size_t cap, const char *src, size_t n, int cp1252, char repl) {
    if (!cap) return -1;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned c = from_byte((unsigned char)src[i], cp1252);
        if (!src[i]) continue;
        if (!c) c = (unsigned char)repl;         // a byte the charset leaves undefined
        size_t need = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
        if (o + need >= cap) { dst[0] = 0; return -1; }
        if (c < 0x80) {
            dst[o++] = (char)c;
        } else if (c < 0x800) {
            dst[o++] = (char)(0xC0 | c >> 6);
            dst[o++] = (char)(0x80 | (c & 0x3F));
        } else {
            dst[o++] = (char)(0xE0 | c >> 12);
            dst[o++] = (char)(0x80 | (c >> 6 & 0x3F));
            dst[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    dst[o] = 0;
    return (long)o;
}

static long from_utf8(char *dst, size_t cap, const char *src, size_t n, char repl, int cp1252) {
    if (!cap) return -1;
    const unsigned char *s = (const unsigned char *)src;
    size_t o = 0, i = 0;
    while (i < n) {
        unsigned c = s[i], cp, more, min;
        if (c < 0x80)                { cp = c;        more = 0; min = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; more = 1; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; more = 2; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; more = 3; min = 0x10000; }
        else                         { cp = 0x110000; more = 0; min = 0; }   // stray byte
        size_t k = 1;
        for (; k <= more; k++) {
            if (i + k >= n || (s[i + k] & 0xC0) != 0x80) break;
            cp = cp << 6 | (s[i + k] & 0x3F);
        }
        if (k <= more || cp < min) {   // truncated, or overlong: one byte replaced
            cp = 0x110000;
            k = 1;
        }
        i += k;
        if (!cp) continue;
        if (o + 1 >= cap) { dst[0] = 0; return -1; }
        int b = to_byte(cp, cp1252);
        dst[o++] = b >= 0 ? (char)b : repl;
    }
    dst[o] = 0;
    return (long)o;
}

long ucharset_latin1_to_utf8(char *dst, size_t cap, const char *src, size_t n) {
    return to_utf8(dst, cap, src, n, 0, '?');
}

long ucharset_utf8_to_latin1(char *dst, size_t cap, const char *src, size_t n, char repl) {
    return from_utf8(dst, cap, src, n, repl, 0);
}

long ucharset_cp1252_to_utf8(char *dst, size_t cap, const char *src, size_t n, char repl) {
    return to_utf8(dst, cap, src, n, 1, repl);
}

long ucharset_utf8_to_cp1252(char *dst, size_t cap, const char *src, size_t n, char repl) {
    return from_utf8(dst, cap, src, n, repl, 1);
}
