// cdrom16.c -- the CD-ROM drives a DOS program finds (dos16.h): MSCDEX 2.21
// on INT 2Fh 15xxh, its device driver's requests (1510h) -- the disc's table
// of contents, its sectors read raw or cooked, and CD AUDIO played, paused and
// reported as the drive would -- with the music mixed into the machine's sound
// (audio16.c) by EMULATED time, as the Sound Blaster's is. NTVDM had no CD
// audio; DOSBox's MSCDEX plays it by the host's clock.
//
// A DRIVE'S DISC is what the program's settings or the window's Drives menu put
// in it (cdrom16_insert()): a .cue (base/ucue.h) -- a data track and the music,
// in one .bin/.img or a file a track (WAVE, MP3, FLAC, OGG) -- an .iso or a
// raw image alone (one data track), or a folder (a data track nothing can read
// raw). Its FILES are the mounted folder's, through dosfs16.c like any drive's;
// what is here reads the image itself, for the program that asks the drive.
//
// THE DISC IS LAID OUT AS SEGMENTS: runs of disc sectors (LBA, sector 0 at
// 00:02:00) each a stretch of one file from a frame on, or silence -- a .cue's
// PREGAP, which no file holds. A track is where its INDEX 01 lands. Its bytes
// in a BINARY file follow cdrdao's rule: the frames before a track's INDEX 00
// are the track before's sector size, the rest its own.
//
// The drives outlive a machine's reset (dos16_init()), as a window's drives
// do; what is playing stops with it (cdrom16_reset()).
#include "dos16.h"
#include "dosfs16.h"   // g_w16_trace

#include "dossnap16.h"

#include "base/ucue.h"
#include "media/usnd.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define FPS UCUE_FPS
#define SPF 588u                    // stereo samples a frame at 44.1 kHz: 2352 bytes of 16-bit audio
#define LEAD_IN 150u                // MSF 00:02:00 is sector 0
#define BUF_FRAMES 8u               // frames of music read at a time: ~107 ms
#define FOLDER_FRAMES (74u * 60u * FPS)   // a folder's disc: 74 minutes, for the program that asks
#define CD_RATE 44100u
#define OUT_RATE (DOS16_AUDIO_MS_FRAMES * 1000u)

enum { ST_DONE = 0x0100, ST_BUSY = 0x0200, ST_ERROR = 0x8000 };
enum { CDE_NOT_READY = 0x02, CDE_UNKNOWN = 0x03, CDE_SEEK = 0x06, CDE_NOT_FOUND = 0x08, CDE_READ = 0x0B, CDE_FAIL = 0x0C,
       CDE_DISK_CHANGE = 0x0F };

struct src {
    char *path;
    int type;                       // UCUE_*
    int fd;                         // BINARY and MOTOROLA's; -1 for a decoded one until it plays
    uint64_t frames;                // its length in frames
    struct usnd_stream st;          // a decoded one's, open while it plays
    int open;                       // 1 open, -1 it would not open: silence, not asked again
    uint64_t at;                    // where `st` reads next, in 44.1 kHz samples
};

struct seg { uint32_t lba, len; int src; uint32_t frame; };   // src -1: silence

struct trk {
    uint8_t number, audio;
    uint32_t lba;                   // INDEX 01's sector on the disc
    int src;                        // -1: a folder's track, read from nowhere
    uint32_t index0, index1;        // frames into its file
    uint64_t byte1;                 // INDEX 01's byte in a BINARY file
    uint32_t sector;                // bytes a sector in its file
    uint32_t skip;                  // a data sector's user data from there: 0 (2048), 16, 24 or 8
};

struct cd {
    int disc;                       // a disc is in
    int changed;                    // since IOCTL input 9 last said so
    char *image;
    struct src *s;
    int ns;
    struct seg *g;
    int ng;
    struct trk *t;
    int nt;
    uint32_t leadout;
    // The music: [start, end) as played, `at` the next sample (44.1 kHz) on the disc.
    int playing, paused;
    uint32_t start, end;
    uint64_t at;
    uint32_t phase;                 // 0..OUT_RATE: how far between samples `prev` and `cur`
    int32_t prev[2], cur[2];
    int16_t buf[BUF_FRAMES * SPF * 2];
    uint64_t buf_at;                // the first sample `buf` holds; UINT64_MAX none
    uint32_t buf_n;                 // samples it holds
    uint8_t chan[4], vol[4];        // IOCTL output 3's: each output's input channel and volume
    uint8_t sector[2352];           // a sector being read: the machine's thread's alone
    int32_t dec[256 * 2];           // a decoded file's samples on their way to `buf`
};

static struct cd *g_cd[26];

static struct cd *drive(unsigned n) { return n < 26 ? g_cd[n] : 0; }

// --- discs ---------------------------------------------------------------------------------

// `n` bytes at `at` of `fd` (there is no pread()): how many came, -1 when the seek failed.
static ssize_t read_at(int fd, void *buf, size_t n, off_t at) {
    if (lseek(fd, at, SEEK_SET) != at) return -1;
    size_t got = 0;
    while (got < n) {
        ssize_t k = read(fd, (uint8_t *)buf + got, n - got);
        if (k <= 0) break;
        got += (size_t)k;
    }
    return (ssize_t)got;
}

static void src_close(struct src *s) {
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
    if (s->open > 0) usnd_close(&s->st);
    s->open = 0;
}

static void disc_free(struct cd *c) {
    for (int i = 0; i < c->ns; i++) {
        src_close(&c->s[i]);
        free(c->s[i].path);
    }
    free(c->s);
    free(c->g);
    free(c->t);
    free(c->image);
    c->s = 0; c->g = 0; c->t = 0; c->image = 0;
    c->ns = c->ng = c->nt = 0;
    c->leadout = 0;
    c->disc = c->playing = c->paused = 0;
    c->start = c->end = 0;
    c->buf_at = UINT64_MAX;
}

static int add_seg(struct cd *c, uint32_t lba, int src, uint32_t frame) {
    struct seg *g = realloc(c->g, sizeof *g * (size_t)(c->ng + 1));
    if (!g) return -1;
    c->g = g;
    g[c->ng++] = (struct seg){ lba, 0, src, frame };
    return 0;
}

// A raw image's user-data offset (16 MODE1, 24 MODE2 form 1), told as the kernel tells one
// (kernel/fs/iso9660.c): sector 0's sync and mode, and no descriptor where a cooked image's is. 0 cooked.
static uint32_t raw_skip(int fd) {
    static const uint8_t SYNC[12] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    uint8_t h[16], v[6];
    if (read_at(fd, h, sizeof h, 0) != (ssize_t)sizeof h || memcmp(h, SYNC, sizeof SYNC) || (h[15] != 1 && h[15] != 2))
        return 0;
    if (read_at(fd, v, sizeof v, 16 * 2048) == (ssize_t)sizeof v && !memcmp(v + 1, "CD001", 5)) return 0;
    return h[15] == 1 ? 16 : 24;
}

static uint32_t skip_of(uint32_t sector, int mode2) {
    return sector == 2352 ? (mode2 ? 24 : 16) : sector == 2336 ? 8 : 0;
}

// An image or a folder alone: one data track.
static int load_plain(struct cd *c, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    c->s = calloc(1, sizeof *c->s);
    c->t = calloc(1, sizeof *c->t);
    if (!c->s || !c->t) return -1;
    c->ns = c->nt = 1;
    c->s[0].fd = -1;
    c->t[0] = (struct trk){ .number = 1, .src = -1, .sector = 2048 };
    if (S_ISDIR(st.st_mode)) {
        c->leadout = FOLDER_FRAMES;
        return add_seg(c, 0, -1, 0) < 0 ? -1 : (c->g[0].len = FOLDER_FRAMES, 0);
    }
    struct src *s = &c->s[0];
    if (!(s->path = strdup(path)) || (s->fd = open(path, O_RDONLY)) < 0) return -1;
    s->type = UCUE_BINARY;
    uint32_t skip = raw_skip(s->fd);
    c->t[0].src = 0;
    c->t[0].sector = skip ? 2352 : 2048;
    c->t[0].skip = skip;
    s->frames = (uint64_t)st.st_size / c->t[0].sector;
    if (s->frames > UINT32_MAX - LEAD_IN) s->frames = UINT32_MAX - LEAD_IN;
    c->leadout = (uint32_t)s->frames;
    if (add_seg(c, 0, 0, 0) < 0) return -1;
    c->g[0].len = c->leadout;
    return 0;
}

// A file's length in frames: a BINARY one's from its last track's bytes, a decoded one's from its
// samples (rounded up: a track's last frame may be short).
static uint64_t file_frames(struct cd *c, int f, const struct trk *last) {
    struct src *s = &c->s[f];
    if (s->type != UCUE_DECODED) {
        struct stat st;
        if (s->fd < 0 || fstat(s->fd, &st) != 0 || (uint64_t)st.st_size < last->byte1) return last->index1;
        return last->index1 + ((uint64_t)st.st_size - last->byte1) / last->sector;
    }
    struct usnd_info info;
    if (usnd_load_info(s->path, &info) != 0 || !info.fmt.rate) return last->index1;
    uint64_t samples = info.frames * CD_RATE / info.fmt.rate;
    return (samples + SPF - 1) / SPF;
}

static int load_cue(struct cd *c, const char *path) {
    struct ucue q;
    if (ucue_read(path, &q) < 0) return -1;
    int rc = -1;
    c->s = calloc((size_t)q.nfiles, sizeof *c->s);
    c->t = calloc((size_t)q.ntracks, sizeof *c->t);
    if (!c->s || !c->t) goto out;
    for (int i = 0; i < q.nfiles; i++) {
        struct src *s = &c->s[i];
        s->fd = -1;
        s->type = q.files[i].type;
        s->path = q.files[i].path;
        q.files[i].path = 0;                           // now the drive's
        c->ns = i + 1;
        if (s->type != UCUE_DECODED) s->fd = open(s->path, O_RDONLY);   // a missing file plays silence
    }
    uint32_t lba = 0;
    int cur = -1;                                      // the segment the current file runs in
    for (int i = 0; i < q.ntracks; i++) {
        const struct ucue_track *u = &q.tracks[i];
        struct trk *t = &c->t[i];
        int fresh = !i || u->file != q.tracks[i - 1].file;
        *t = (struct trk){ .number = (uint8_t)u->number, .audio = (uint8_t)u->audio, .src = u->file,
                           .index0 = u->index0, .index1 = u->index1, .sector = u->sector };
        t->skip = u->audio ? 0 : skip_of(u->sector, 0);
        if (!u->audio && u->sector == 2352 && c->s[u->file].fd >= 0) {
            uint8_t h[16];
            if (read_at(c->s[u->file].fd, h, sizeof h, (off_t)u->index1 * 2352) == (ssize_t)sizeof h && h[15] == 2)
                t->skip = 24;                          // MODE2/2352 written as MODE1: the sector says which
        }
        if (fresh) {
            t->byte1 = (uint64_t)u->index1 * u->sector;
            if (cur >= 0) {
                uint64_t n = file_frames(c, c->g[cur].src, t - 1);
                c->g[cur].len = n > c->g[cur].frame ? (uint32_t)(n - c->g[cur].frame) : 0;
                lba = c->g[cur].lba + c->g[cur].len;
            }
            if (u->pregap) {
                if (add_seg(c, lba, -1, 0) < 0) goto out;
                c->g[c->ng - 1].len = u->pregap;
                lba += u->pregap;
            }
            if (add_seg(c, lba, u->file, 0) < 0) goto out;
            cur = c->ng - 1;
        } else {
            const struct trk *p = t - 1;
            t->byte1 = p->byte1 + (uint64_t)(u->index0 - p->index1) * p->sector +
                       (uint64_t)(u->index1 - u->index0) * u->sector;
            if (u->pregap) {                           // silence between two tracks of one file
                c->g[cur].len = u->index0 > c->g[cur].frame ? u->index0 - c->g[cur].frame : 0;
                lba = c->g[cur].lba + c->g[cur].len;
                if (add_seg(c, lba, -1, 0) < 0) goto out;
                c->g[c->ng - 1].len = u->pregap;
                lba += u->pregap;
                if (add_seg(c, lba, u->file, u->index0) < 0) goto out;
                cur = c->ng - 1;
            }
        }
        t->lba = c->g[cur].lba + (u->index1 - c->g[cur].frame);
        c->nt = i + 1;
    }
    uint64_t n = file_frames(c, c->g[cur].src, &c->t[c->nt - 1]);
    c->g[cur].len = n > c->g[cur].frame ? (uint32_t)(n - c->g[cur].frame) : 0;
    c->leadout = c->g[cur].lba + c->g[cur].len;
    rc = 0;
out:
    ucue_free(&q);
    return rc;
}

void cdrom16_insert(struct dos16 *d, char letter, const char *image) {
    (void)d;
    unsigned n = (unsigned)((letter & ~0x20) - 'A');
    if (n >= 26) return;
    struct cd *c = g_cd[n];
    if (!c) {
        if (!(c = g_cd[n] = calloc(1, sizeof *c))) return;
        for (int i = 0; i < 4; i++) { c->chan[i] = (uint8_t)i; c->vol[i] = i < 2 ? 255 : 0; }
    }
    disc_free(c);
    c->changed = 1;
    if (!image || !image[0]) return;                   // empty: a drive with no disc
    int rc = ucue_is_cue(image) ? load_cue(c, image) : load_plain(c, image);
    int err = rc < 0 ? errno : ENOEXEC;
    if (rc < 0 || !c->nt) {
        fprintf(stderr, "w16: drive %c: -- the disc %s cannot be read as a CD (%s): its files only\n", 'A' + n,
                image, strerror(err));
        disc_free(c);
        load_plain(c, "/");                            // its files are still there: one data track, read from nowhere
    }
    c->image = strdup(image);
    c->disc = 1;
}

void cdrom16_reset(void) {
    for (int n = 0; n < 26; n++)
        if (g_cd[n]) {
            g_cd[n]->playing = g_cd[n]->paused = 0;
            g_cd[n]->start = g_cd[n]->end = 0;
        }
}

int cdrom16_drive(char letter) {
    unsigned n = (unsigned)((letter & ~0x20) - 'A');
    return n < 26 && g_cd[n];
}

void cdrom16_free(void) {
    for (int n = 0; n < 26; n++)
        if (g_cd[n]) {
            disc_free(g_cd[n]);
            free(g_cd[n]);
            g_cd[n] = 0;
        }
}

// --- reading the disc ------------------------------------------------------------------------

static const struct seg *seg_at(const struct cd *c, uint32_t lba) {
    for (int i = 0; i < c->ng; i++)
        if (lba >= c->g[i].lba && lba - c->g[i].lba < c->g[i].len) return &c->g[i];
    return 0;
}

// The track of file `src` that file frame `f` lies in: the last whose INDEX 00 is at or before it.
static const struct trk *trk_in_file(const struct cd *c, int src, uint32_t f) {
    const struct trk *best = 0;
    for (int i = 0; i < c->nt; i++)
        if (c->t[i].src == src && c->t[i].index0 <= f) best = &c->t[i];
        else if (c->t[i].src == src && !best) best = &c->t[i];
    return best;
}

// Where sector `lba` lies: its file's track and the sector's first byte there. 0 when no file holds it.
static const struct trk *locate(const struct cd *c, uint32_t lba, uint64_t *byte) {
    const struct seg *g = seg_at(c, lba);
    if (!g || g->src < 0) return 0;
    uint32_t f = g->frame + (lba - g->lba);
    const struct trk *t = trk_in_file(c, g->src, f);
    if (!t) return 0;
    *byte = (uint64_t)((int64_t)t->byte1 + ((int64_t)f - (int64_t)t->index1) * (int64_t)t->sector);
    return t;
}

// A data sector into `out`: its 2048 bytes (raw 0), or the whole 2352 (raw 1). 0, or an error code.
static int read_sector(struct cd *c, uint32_t lba, int raw, uint8_t *out) {
    uint64_t byte;
    const struct trk *t = locate(c, lba, &byte);
    if (!t || t->audio || c->s[t->src].fd < 0) return CDE_NOT_FOUND;
    if (raw && t->sector != 2352) return CDE_READ;
    uint32_t n = raw ? 2352 : 2048, at = raw ? 0 : t->skip;
    return read_at(c->s[t->src].fd, out, n, (off_t)(byte + at)) == (ssize_t)n ? 0 : CDE_READ;
}

// --- the music -------------------------------------------------------------------------------

// A decoded file's samples from `at` (44.1 kHz, its own start) into dst: how many.
static uint32_t decoded(struct cd *c, struct src *s, uint64_t at, int16_t *dst, uint32_t want) {
    if (s->open < 0) return 0;
    if (!s->open) {
        if (usnd_open(s->path, &s->st) != 0) {
            s->open = -1;
            return 0;
        }
        usnd_stream_set_rate(&s->st, CD_RATE);
        s->open = 1;
        s->at = 0;
    }
    if (s->at != at) {
        if (usnd_seek(&s->st, at * USND_RATE / CD_RATE) != 0) return 0;
        s->at = at;
    }
    int32_t *tmp = c->dec;
    uint32_t got = 0;
    while (got < want) {
        long n = usnd_read(&s->st, tmp, (long)(want - got < 256 ? want - got : 256));
        if (n <= 0) break;
        for (long i = 0; i < n * 2; i++) dst[got * 2 + (uint32_t)i] = (int16_t)(tmp[i] >> 16);
        got += (uint32_t)n;
    }
    s->at += got;
    return got;
}

// c->buf refilled with the frames from the one holding sample `at`: silence where no file plays.
static void fill(struct cd *c, uint64_t at) {
    uint32_t lba = (uint32_t)(at / SPF);
    c->buf_at = (uint64_t)lba * SPF;
    c->buf_n = BUF_FRAMES * SPF;
    memset(c->buf, 0, sizeof c->buf);
    for (uint32_t k = 0; k < BUF_FRAMES; k++) {
        int16_t *o = c->buf + k * SPF * 2;
        const struct seg *g = seg_at(c, lba + k);
        if (!g || g->src < 0) continue;
        struct src *s = &c->s[g->src];
        uint32_t f = g->frame + (lba + k - g->lba);
        if (s->type == UCUE_DECODED) {
            decoded(c, s, (uint64_t)f * SPF, o, SPF);
            continue;
        }
        uint64_t byte;
        const struct trk *t = locate(c, lba + k, &byte);
        if (!t || !t->audio || s->fd < 0) continue;    // a data sector plays as silence, as a drive's DAC
        uint8_t *raw = c->sector;
        ssize_t got = read_at(s->fd, raw, SPF * 4, (off_t)byte);
        for (ssize_t i = 0; i + 1 < (got > 0 ? got : 0); i += 2)
            o[i / 2] = s->type == UCUE_MOTOROLA ? (int16_t)(raw[i] << 8 | raw[i + 1]) : (int16_t)(raw[i] | raw[i + 1] << 8);
    }
}

static void next_sample(struct cd *c) {
    c->prev[0] = c->cur[0];
    c->prev[1] = c->cur[1];
    if (!c->playing || c->paused || c->at >= (uint64_t)c->end * SPF) {
        if (c->playing && !c->paused) c->playing = 0;  // played to its end: the drive is idle
        c->cur[0] = c->cur[1] = 0;
        return;
    }
    if (c->buf_at == UINT64_MAX || c->at < c->buf_at || c->at - c->buf_at >= c->buf_n) fill(c, c->at);
    const int16_t *p = c->buf + (c->at - c->buf_at) * 2;
    int32_t in[4] = { p[0], p[1], 0, 0 };
    for (int o = 0; o < 2; o++) c->cur[o] = in[c->chan[o] & 3] * c->vol[o] / 255;
    c->at++;
}

void cdrom16_sample(struct dos16 *d, int32_t *l, int32_t *r) {
    (void)d;
    *l = *r = 0;
    for (int n = 0; n < 26; n++) {
        struct cd *c = g_cd[n];
        if (!c || (!c->playing && !c->cur[0] && !c->cur[1] && !c->prev[0] && !c->prev[1])) continue;
        // 44.1 kHz into 48: each output frame steps 44100/48000 of a sample, between `prev` and `cur`.
        c->phase += CD_RATE;
        while (c->phase >= OUT_RATE) {
            c->phase -= OUT_RATE;
            next_sample(c);
        }
        *l += c->prev[0] + (int32_t)((int64_t)(c->cur[0] - c->prev[0]) * c->phase / OUT_RATE);
        *r += c->prev[1] + (int32_t)((int64_t)(c->cur[1] - c->prev[1]) * c->phase / OUT_RATE);
    }
}

// --- MSCDEX -----------------------------------------------------------------------------------

static uint32_t rb_of(uint32_t lba) {
    uint32_t f = lba + LEAD_IN;
    return (f / (60 * FPS)) << 16 | (f / FPS % 60) << 8 | f % FPS;
}

static uint32_t lba_of(uint32_t rb) {
    uint32_t f = ((rb >> 16) & 0xFF) * 60 * FPS + ((rb >> 8) & 0xFF) * FPS + (rb & 0xFF);
    return f < LEAD_IN ? 0 : f - LEAD_IN;
}

static uint32_t addr(uint8_t mode, uint32_t v) { return mode ? lba_of(v) : v; }

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t bcd(unsigned v) { return (uint8_t)((v / 10) << 4 | v % 10); }

static const struct trk *track_of(const struct cd *c, uint32_t lba) {
    const struct trk *t = c->nt ? &c->t[0] : 0;
    for (int i = 0; i < c->nt; i++)
        if (c->t[i].lba <= lba) t = &c->t[i];
    return t;
}

static uint32_t now_lba(const struct cd *c) { return (uint32_t)(c->at / SPF); }

// The device header MSCDEX hands out (1501h, IOCTL input 0): MSCD001, its entry points a RETF.
static void header(struct dos16 *d) {
    uint8_t *h = d->mem + DOS16_DATA_SEG * 16u + DOS16_MSCD_OFF;
    memset(h, 0, 22);
    put32(h, 0xFFFFFFFFu);
    h[4] = 0x00; h[5] = 0xC8;                          // a character device with IOCTL and open/close
    h[6] = (uint8_t)DOS16_CASEMAP_OFF; h[7] = (uint8_t)(DOS16_CASEMAP_OFF >> 8);
    h[8] = h[6]; h[9] = h[7];
    memcpy(h + 10, "MSCD001 ", 8);
    unsigned units = 0, first = 0;
    for (int n = 25; n >= 0; n--)
        if (g_cd[n]) { units++; first = (unsigned)n + 1; }
    h[20] = (uint8_t)first;
    h[21] = (uint8_t)units;
}

// The bytes each IOCTL input (0-15) and output (0-5) code's control block holds, its code included.
static const uint8_t NEED_IN[16] = { 5, 6, 0, 0, 9, 0, 5, 4, 5, 2, 7, 7, 11, 0, 0, 11 };
static const uint8_t NEED_OUT[6] = { 1, 2, 1, 9, 0, 1 };

// IOCTL input: the control block at `b`. A status's error bits, or 0. MSCDEX goes by the code, not the
// transfer's length: a program that gives too few bytes for its code gets them all the same.
static unsigned ioctl_in(struct dos16 *d, struct cd *c, uint8_t *b) {
    switch (b[0]) {
    case 0x00:                                         // the device header's address
        b[1] = (uint8_t)DOS16_MSCD_OFF; b[2] = (uint8_t)(DOS16_MSCD_OFF >> 8);
        b[3] = (uint8_t)DOS16_DATA_SEG; b[4] = (uint8_t)(DOS16_DATA_SEG >> 8);
        header(d);
        return 0;
    case 0x01: {                                       // where the head is
        uint32_t at = c->playing ? now_lba(c) : c->start;
        put32(b + 2, b[1] ? rb_of(at) : at);
        return 0;
    }
    case 0x04:                                         // the audio channels
        for (int i = 0; i < 4; i++) { b[1 + 2 * i] = c->chan[i]; b[2 + 2 * i] = c->vol[i]; }
        return 0;
    case 0x06:                                         // the drive's status
        put32(b + 1, 0x0316u | (c->disc ? 0 : 0x0800u));   // raw reads, audio, channel control, RB, no disc
        return 0;
    case 0x07:                                         // the sector size
        b[2] = b[1] ? 0x30 : 0x00; b[3] = b[1] ? 0x09 : 0x08;   // 2352 raw, 2048 cooked
        return 0;
    case 0x08:                                         // the volume's size
        if (!c->disc) return ST_ERROR | CDE_NOT_READY;
        put32(b + 1, c->leadout);
        return 0;
    case 0x09:                                         // the media changed?
        b[1] = c->changed ? 0xFF : 1;
        c->changed = 0;
        return 0;
    case 0x0A:                                         // the disc: first and last track, lead-out
        if (!c->disc) return ST_ERROR | CDE_NOT_READY;
        b[1] = c->t[0].number;
        b[2] = c->t[c->nt - 1].number;
        put32(b + 3, rb_of(c->leadout));
        return 0;
    case 0x0B: {                                       // a track: its start and control
        if (!c->disc) return ST_ERROR | CDE_NOT_READY;
        for (int i = 0; i < c->nt; i++)
            if (c->t[i].number == b[1]) {
                put32(b + 2, rb_of(c->t[i].lba));
                b[6] = c->t[i].audio ? 0x00 : 0x40;
                return 0;
            }
        return ST_ERROR | CDE_NOT_FOUND;
    }
    case 0x0C: {                                       // the Q channel: where the music is
        if (!c->disc) return ST_ERROR | CDE_NOT_READY;
        uint32_t at = c->playing ? now_lba(c) : c->start;
        const struct trk *t = track_of(c, at);
        uint32_t rel = at >= t->lba ? at - t->lba : t->lba - at;
        uint32_t abs = at + LEAD_IN;
        b[1] = (uint8_t)((t->audio ? 0x00 : 0x40) | 1);
        b[2] = bcd(t->number);
        b[3] = 1;
        b[4] = (uint8_t)(rel / (60 * FPS)); b[5] = (uint8_t)(rel / FPS % 60); b[6] = (uint8_t)(rel % FPS);
        b[7] = 0;
        b[8] = (uint8_t)(abs / (60 * FPS)); b[9] = (uint8_t)(abs / FPS % 60); b[10] = (uint8_t)(abs % FPS);
        return 0;
    }
    case 0x0F:                                         // the music's state: paused, where from, where to
        b[1] = (uint8_t)(c->paused != 0); b[2] = 0;
        put32(b + 3, rb_of(c->start));
        put32(b + 7, rb_of(c->end));
        return 0;
    default:
        return ST_ERROR | CDE_UNKNOWN;
    }
}

static unsigned ioctl_out(struct cd *c, const uint8_t *b) {
    switch (b[0]) {
    case 0x00: c->playing = c->paused = 0; return 0;   // eject: the disc stays (the window's Drives menu)
    case 0x01: case 0x02: case 0x05: return 0;         // lock, reset, close the tray
    case 0x03:                                         // the audio channels
        for (int i = 0; i < 4; i++) { c->chan[i] = b[1 + 2 * i]; c->vol[i] = b[2 + 2 * i]; }
        return 0;
    default: return ST_ERROR | CDE_UNKNOWN;
    }
}

static void play(struct dos16 *d, struct cd *c, uint32_t start, uint32_t count) {
    c->playing = c->paused = 0;
    if (!count || start >= c->leadout) return;
    c->start = start;
    c->end = count > c->leadout - start ? c->leadout : start + count;
    c->at = (uint64_t)start * SPF;
    c->playing = 1;
    if (!d->audio.used) d->audio.used = 1;
    dos16_used(d, DOS16_USE_CDAUDIO, 0);
}

// An IOCTL request's code, for the trace.
static unsigned ioctl_code(struct cpu16 *cpu, const uint8_t *r) {
    const uint8_t *b = cpu16_ptr(cpu, (uint16_t)(r[0x10] | r[0x11] << 8), (uint16_t)(r[0x0E] | r[0x0F] << 8), 1, 0);
    return b ? b[0] : 0xFF;
}

// 1510h: the request at ES:BX for drive CX.
static int request(struct dos16 *d, unsigned n) {
    struct cpu16 *cpu = &d->cpu;
    uint16_t seg = cpu->sreg[S_ES], off = cpu->r[R_BX].w;
    uint8_t *r = cpu16_ptr(cpu, seg, off, 0x1B, 1);
    if (!r) return 0;
    struct cd *c = drive(n);
    unsigned st = 0;
    uint8_t cmd = r[2];
    if (!c) st = ST_ERROR | CDE_UNKNOWN;
    else if (!c->disc && cmd != 3 && cmd != 12 && cmd != 13 && cmd != 14) st = ST_ERROR | CDE_NOT_READY;
    else switch (cmd) {
    case 3: case 12: {                                 // IOCTL input, output: the block as its code needs it
        uint16_t bs = (uint16_t)(r[0x10] | r[0x11] << 8), bo = (uint16_t)(r[0x0E] | r[0x0F] << 8);
        const uint8_t *code = cpu16_ptr(cpu, bs, bo, 1, 0);
        unsigned need = !code ? 1 : cmd == 3 ? (*code < 16 && NEED_IN[*code] ? NEED_IN[*code] : 1)
                      : (*code < 6 && NEED_OUT[*code] ? NEED_OUT[*code] : 1);
        uint8_t *b = cpu16_ptr(cpu, bs, bo, need, cmd == 3);
        st = !b ? ST_ERROR | CDE_FAIL : cmd == 3 ? ioctl_in(d, c, b) : ioctl_out(c, b);
        break;
    }
    case 13: case 14: case 130: break;                 // open, close, prefetch
    case 128: {                                        // READ LONG
        unsigned count = (unsigned)(r[0x12] | r[0x13] << 8), raw = r[0x18], size = raw ? 2352 : 2048;
        uint32_t lba = addr(r[0x0D], get32(r + 0x14));
        uint16_t bseg = (uint16_t)(r[0x10] | r[0x11] << 8), boff = (uint16_t)(r[0x0E] | r[0x0F] << 8);
        c->playing = c->paused = 0;
        for (unsigned k = 0; k < count && !st; k++) {
            int e = read_sector(c, lba + k, raw, c->sector);
            uint8_t *dst = e ? 0 : cpu16_ptr(cpu, (uint16_t)(bseg + (boff + k * size) / 16), (uint16_t)((boff + k * size) % 16), size, 1);
            if (e) st = ST_ERROR | (unsigned)e;
            else if (!dst) st = ST_ERROR | CDE_FAIL;
            else memcpy(dst, c->sector, size);
        }
        break;
    }
    case 131: c->playing = c->paused = 0; c->start = addr(r[0x0D], get32(r + 0x14)); break;   // SEEK
    case 132:                                          // PLAY AUDIO
        play(d, c, addr(r[0x0D], get32(r + 0x0E)), get32(r + 0x12));
        break;
    case 133:                                          // STOP AUDIO: a pause, and a stop if paused
        if (c->playing && !c->paused) c->paused = 1;
        else { c->playing = c->paused = 0; c->start = c->end = 0; }
        break;
    case 136:                                          // RESUME AUDIO
        if (c->playing && c->paused) c->paused = 0;
        else st = ST_ERROR | CDE_FAIL;
        break;
    default: st = ST_ERROR | CDE_UNKNOWN; break;
    }
    if (c && c->playing && !c->paused) st |= ST_BUSY;
    st |= ST_DONE;
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  MSCDEX request %u (IOCTL %02x) status %04x", cmd,
                cmd == 3 || cmd == 12 ? ioctl_code(cpu, r) : 0xFF, st);
        if (c && c->playing && !c->paused)
            fprintf(g_w16_trace, " playing %u-%u of track %u", c->start, c->end, track_of(c, c->start)->number);
        fputc('\n', g_w16_trace);
        fflush(g_w16_trace);
    }
    r[3] = (uint8_t)st;
    r[4] = (uint8_t)(st >> 8);
    return 0;
}

// The primary volume descriptor's field at `at` (37 bytes, a file name) to ES:BX, NUL-ended.
static int pvd_name(struct dos16 *d, struct cd *c, unsigned at) {
    struct cpu16 *cpu = &d->cpu;
    uint8_t *dst = cpu16_ptr(cpu, cpu->sreg[S_ES], cpu->r[R_BX].w, 38, 1);
    if (!c || !c->disc || !dst || read_sector(c, 16, 0, c->sector)) {
        cpu->r[R_AX].w = c ? 21 : 15;                 // not ready, or no such drive
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    }
    memcpy(dst, c->sector + at, 37);
    dst[37] = 0;
    bios16_ret_flag(d, F_CF, 0);
    return 0;
}

int cdrom16_int2f(struct dos16 *d) {
    struct cpu16 *cpu = &d->cpu;
    uint8_t al = (uint8_t)cpu->r[R_AX].w;
    unsigned cx = cpu->r[R_CX].w;
    switch (al) {
    case 0x00: {                                       // how many drives, and the first
        unsigned k = 0, first = 0;
        for (unsigned n = 0; n < 26; n++)
            if (g_cd[n] && k++ == 0) first = n;
        cpu->r[R_BX].w = (uint16_t)k;
        if (k) cpu->r[R_CX].w = (uint16_t)first;
        return 0;
    }
    case 0x01: {                                       // the drives' subunits and device header
        header(d);
        unsigned k = 0;
        for (unsigned n = 0; n < 26; n++) {
            if (!g_cd[n]) continue;
            uint8_t *p = cpu16_ptr(cpu, cpu->sreg[S_ES], (uint16_t)(cpu->r[R_BX].w + k * 5), 5, 1);
            if (!p) break;
            p[0] = (uint8_t)k++;
            p[1] = (uint8_t)DOS16_MSCD_OFF; p[2] = (uint8_t)(DOS16_MSCD_OFF >> 8);
            p[3] = (uint8_t)DOS16_DATA_SEG; p[4] = (uint8_t)(DOS16_DATA_SEG >> 8);
        }
        return 0;
    }
    case 0x02: return pvd_name(d, drive(cx), 702);      // the copyright file's name
    case 0x03: return pvd_name(d, drive(cx), 739);      // the abstract's
    case 0x04: return pvd_name(d, drive(cx), 776);      // the bibliography's
    case 0x05: {                                       // a volume descriptor
        struct cd *c = drive(cx);
        uint8_t *dst = cpu16_ptr(cpu, cpu->sreg[S_ES], cpu->r[R_BX].w, 2048, 1);
        if (!c || !c->disc || !dst || read_sector(c, 16u + cpu->r[R_DX].w, 0, c->sector)) {
            cpu->r[R_AX].w = !c ? 15 : 21;
            bios16_ret_flag(d, F_CF, 1);
            return 0;
        }
        memcpy(dst, c->sector, 2048);
        cpu->r[R_AX].w = c->sector[0] == 1 ? 1 : c->sector[0] == 0xFF ? 0xFF : 0;
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    }
    case 0x06: case 0x07: return 0;                    // debugging on, off
    case 0x08: {                                       // read sectors
        struct cd *c = drive(cx);
        uint32_t lba = (uint32_t)cpu->r[R_SI].w << 16 | cpu->r[R_DI].w;
        unsigned count = cpu->r[R_DX].w, bad = !c ? 15 : !c->disc ? 21 : 0;
        for (unsigned k = 0; k < count && !bad; k++) {
            uint32_t o = cpu->r[R_BX].w + k * 2048u;
            uint8_t *dst = cpu16_ptr(cpu, (uint16_t)(cpu->sreg[S_ES] + o / 16), (uint16_t)(o % 16), 2048, 1);
            if (!dst || read_sector(c, lba + k, 0, c->sector)) bad = 21;
            else memcpy(dst, c->sector, 2048);
        }
        if (bad) cpu->r[R_AX].w = (uint16_t)bad;
        bios16_ret_flag(d, F_CF, bad != 0);
        return 0;
    }
    case 0x09:                                         // write sectors: a CD-ROM's are not
        cpu->r[R_AX].w = drive(cx) ? 5 : 15;
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    case 0x0B:                                         // is drive CX a CD-ROM?
        cpu->r[R_AX].w = drive(cx) ? 0x5AD8 : 0;
        cpu->r[R_BX].w = 0xADAD;
        return 0;
    case 0x0C:                                         // the version: 2.21
        cpu->r[R_BX].w = 0x0215;
        return 0;
    case 0x0D: {                                       // the drives' letters
        unsigned k = 0;
        for (unsigned n = 0; n < 26; n++) {
            if (!g_cd[n]) continue;
            uint8_t *p = cpu16_ptr(cpu, cpu->sreg[S_ES], (uint16_t)(cpu->r[R_BX].w + k++), 1, 1);
            if (!p) break;
            *p = (uint8_t)n;
        }
        return 0;
    }
    case 0x10: return request(d, cx);                  // the device driver's request
    default: return 0;                                 // 0Eh, 0Fh and the rest: untouched
    }
}

// --- snapshots (dossnap16.c) ------------------------------------------------------------------

// The music's state on each drive: the disc is the window's, kept as it is, and a drive the restoring
// window lacks takes nothing.
void cdrom16_snap_save(struct snap16_w *w) {
    snap16_tag(w, "CDRM");
    uint32_t k = 0;
    for (int n = 0; n < 26; n++) k += g_cd[n] != 0;
    snap16_u32(w, k);
    for (int n = 0; n < 26; n++) {
        const struct cd *c = g_cd[n];
        if (!c) continue;
        uint32_t v[] = { (uint32_t)n, (uint32_t)c->playing, (uint32_t)c->paused, c->start, c->end,
                         (uint32_t)c->at, (uint32_t)(c->at >> 32), c->phase, (uint32_t)c->prev[0], (uint32_t)c->prev[1],
                         (uint32_t)c->cur[0], (uint32_t)c->cur[1] };
        for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) snap16_u32(w, v[i]);
        snap16_put(w, c->chan, sizeof c->chan);
        snap16_put(w, c->vol, sizeof c->vol);
    }
}

int cdrom16_snap_load(struct snap16_r *r) {
    if (snap16_rtag(r, "CDRM") < 0) return -1;
    uint32_t k = snap16_ru32(r);
    if (k > 26) { snap16_bad(r, "the snapshot's CD drives are damaged"); return -1; }
    for (uint32_t i = 0; i < k && !r->err; i++) {
        uint32_t v[12];
        for (unsigned j = 0; j < 12; j++) v[j] = snap16_ru32(r);
        uint8_t chan[4], vol[4];
        snap16_get(r, chan, sizeof chan);
        snap16_get(r, vol, sizeof vol);
        struct cd *c = v[0] < 26 ? g_cd[v[0]] : 0;
        if (r->err || !c) continue;
        c->playing = c->disc && v[1];
        c->paused = c->disc && v[2];
        c->start = v[3];
        c->end = v[4] > c->leadout ? c->leadout : v[4];
        c->at = (uint64_t)v[6] << 32 | v[5];
        c->phase = v[7] < OUT_RATE ? v[7] : 0;
        for (int o = 0; o < 2; o++) c->prev[o] = (int32_t)v[8 + o], c->cur[o] = (int32_t)v[10 + o];
        c->buf_at = UINT64_MAX;
        memcpy(c->chan, chan, sizeof chan);
        memcpy(c->vol, vol, sizeof vol);
    }
    return r->err ? -1 : 0;
}
