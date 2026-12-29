// sha1.c -- DOOM's SHA-1, written for SaunaOS from FIPS 180-4 under the MIT License.
//
// upstream/sha1.c is GnuPG's, GPL-3.0-or-later, and is NOT compiled (DOOM_PORT_SRCS in the
// Makefile): with it /bin/wm/apps/doom would be GPL-3, not the GPL-2.0-or-later everything else in it is.
// The interface is upstream/sha1.h's, whose one user is w_checksum.c. The bytes hashed must be
// GnuPG's too -- a netgame compares the digest with other machines' -- so an int goes in high
// byte first, and a string with its NUL.
#include "sha1.h"

#include <string.h>

static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }

static void block(sha1_context_t *c, const byte *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++, p += 4)
        w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = c->h0, b = c->h1, d = c->h3, e = c->h4, cc = c->h2;
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & cc) | (~b & d);            k = 0x5A827999; }
        else if (i < 40) { f = b ^ cc ^ d;                     k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d);  k = 0x8F1BBCDC; }
        else             { f = b ^ cc ^ d;                     k = 0xCA62C1D6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = cc;
        cc = rol(b, 30);
        b = a;
        a = t;
    }
    c->h0 += a;
    c->h1 += b;
    c->h2 += cc;
    c->h3 += d;
    c->h4 += e;
}

void SHA1_Init(sha1_context_t *c) {
    memset(c, 0, sizeof *c);
    c->h0 = 0x67452301;
    c->h1 = 0xEFCDAB89;
    c->h2 = 0x98BADCFE;
    c->h3 = 0x10325476;
    c->h4 = 0xC3D2E1F0;
}

void SHA1_Update(sha1_context_t *c, byte *buf, size_t len) {
    while (len--) {
        c->buf[c->count++] = *buf++;
        if (c->count == 64) {
            block(c, c->buf);
            c->nblocks++;
            c->count = 0;
        }
    }
}

void SHA1_Final(sha1_digest_t digest, sha1_context_t *c) {
    uint64_t bits = ((uint64_t)c->nblocks * 64 + (uint64_t)c->count) * 8;
    byte pad = 0x80;
    SHA1_Update(c, &pad, 1);
    for (pad = 0; c->count != 56;) SHA1_Update(c, &pad, 1);
    SHA1_UpdateInt32(c, (unsigned int)(bits >> 32));
    SHA1_UpdateInt32(c, (unsigned int)bits);
    const uint32_t h[5] = {c->h0, c->h1, c->h2, c->h3, c->h4};
    for (int i = 0; i < 20; i++) digest[i] = (byte)(h[i / 4] >> (24 - 8 * (i % 4)));
}

void SHA1_UpdateInt32(sha1_context_t *c, unsigned int val) {
    byte b[4] = {(byte)(val >> 24), (byte)(val >> 16), (byte)(val >> 8), (byte)val};
    SHA1_Update(c, b, sizeof b);
}

void SHA1_UpdateString(sha1_context_t *c, char *str) { SHA1_Update(c, (byte *)str, strlen(str) + 1); }
