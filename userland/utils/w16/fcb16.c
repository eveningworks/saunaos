// fcb16.c -- DOS's file control blocks: INT 21h 0Fh-17h, 21h-24h and 27h-29h, CP/M's way to name,
// find and read a file, which DOS 1 programs and some later tools still use (TREE's finds, DEBUG's
// reads, QBasic's 29h).
//
// AN OPEN FCB NAMES ONE OF THE MACHINE'S SYSTEM-FILE-TABLE ENTRIES IN ITS RESERVED BYTE 18h, as DOS
// 3+ did. The entry belongs to the program that opened it and closes at its end, since a program may
// drop an FCB without closing it. The FCB is the program's own memory, so the byte is believed only
// when the entry was opened under the FCB's drive and name; otherwise the file is opened again.
//
// A SEARCH (11h/12h) LIVES IN THE SEARCH FCB's reserved bytes, as a handle find's lives in its DTA:
// a tag, the folder's index (dosfs16.c's list), the next entry's index, the attributes, and whether
// the folder is a root (which has no "." and "..").
#include "dos16.h"
#include "dosfs16.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { F_DRIVE = 0x00, F_NAME = 0x01, F_BLOCK = 0x0C, F_RECSIZE = 0x0E, F_SIZE = 0x10, F_DATE = 0x14,
       F_TIME = 0x16, F_SFT = 0x18, F_REC = 0x20, F_RANDOM = 0x21, F_LEN = 0x25, F_NEWNAME = 0x11 };
enum { S_TAG = 0x18, S_DIR = 0x19, S_NEXT = 0x1B, S_ATTR = 0x1D, S_ROOT = 0x1E };
#define SEARCH_TAG 0xF6
#define SEARCH_DONE 0xFFFF
#define A_LABEL 0x08
#define A_DIR 0x10

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint8_t up(uint8_t ch) { return ch >= 'a' && ch <= 'z' ? (uint8_t)(ch - 32) : ch; }

static void set_al(struct dos16 *d, uint8_t v) { d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | v); }

// The FCB DS:DX points at: an extended one (FFh, five reserved bytes, the attributes) is passed over,
// its attributes kept. NULL with the CPU's fault set when it is not all in its segment.
struct fcb { uint8_t *f, *x; uint8_t attr; };
static int fcb_at(struct dos16 *d, struct fcb *b) {
    struct cpu16 *c = &d->cpu;
    const uint8_t *first = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 1, 0);
    if (!first) return -1;
    int ext = *first == 0xFF;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, ext ? 7 + F_LEN : F_LEN, 1);
    if (!p) return -1;
    b->x = ext ? p : 0;
    b->attr = ext ? p[6] : 0;
    b->f = ext ? p + 7 : p;
    return 0;
}

// The FCB's drive as a letter: its own (1 is A:) or the current one; 0 for a letter that is no drive.
static char fcb_drive(const uint8_t *f) {
    char drv = f[F_DRIVE] ? (char)('A' + f[F_DRIVE] - 1) : w16_dos_cwd()[0];
    return f[F_DRIVE] <= 26 && w16_dos_drive_cwd(drv) ? drv : 0;
}

// An 11-byte FCB name as a DOS one, "NAME.EXT" (blanks dropped); `drv` before it when not 0.
static void fcb_to_dos(const uint8_t *n, char drv, char *out, size_t cap) {
    char name[9], ext[4];
    unsigned i, k;
    for (i = 0, k = 0; i < 8 && n[i] != ' '; i++) name[k++] = (char)up(n[i]);
    name[k] = 0;
    for (i = 8, k = 0; i < 11 && n[i] != ' '; i++) ext[k++] = (char)up(n[i]);
    ext[k] = 0;
    if (drv) snprintf(out, cap, "%c:%s%s%s", drv, name, ext[0] ? "." : "", ext);
    else snprintf(out, cap, "%s%s%s", name, ext[0] ? "." : "", ext);
}

// A host name as an FCB's 11 bytes, in capitals; -1 for one that does not fit 8.3, which no FCB can
// name. "." and ".." are themselves.
static int name_to_fcb(const char *s, uint8_t out[11]) {
    memset(out, ' ', 11);
    if (!strcmp(s, ".") || !strcmp(s, "..")) { memcpy(out, s, strlen(s)); return 0; }
    const char *dot = strrchr(s, '.');
    size_t n = dot ? (size_t)(dot - s) : strlen(s), e = dot ? strlen(dot + 1) : 0;
    if (!n || n > 8 || e > 3) return -1;
    for (size_t i = 0; i < n + (dot ? 1 + e : 0); i++)
        if (strchr(" .\"/\\[]:|<>+=;,*?", s[i]) && s + i != dot) return -1;
    for (size_t i = 0; i < n; i++) out[i] = up((uint8_t)s[i]);
    for (size_t i = 0; i < e; i++) out[8 + i] = up((uint8_t)dot[1 + i]);
    return 0;
}

static int fcb_match(const uint8_t *pat, const uint8_t *name) {
    for (int i = 0; i < 11; i++)
        if (pat[i] != '?' && up(pat[i]) != name[i]) return 0;
    return 1;
}

// --- a folder's entries, the FCB way ----------------------------------------------------

struct ent { uint8_t name[11]; uint8_t attr; uint16_t time, date; uint32_t size; char host[1100]; };

static void dos_stamp(time_t t, uint16_t *tm16, uint16_t *dt16) {
    struct tm *tm = localtime(&t);
    *tm16 = tm ? (uint16_t)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2) : 0;
    *dt16 = tm ? (uint16_t)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday) : 0;
}

// The next entry of host folder `dir` from index *next that matches `pat` -- a folder only when `attr`
// asks for folders, "." and ".." never in a root -- with *next moved past it; 0, or -1 at the end.
static int next_entry(const char *dir, int root, const uint8_t *pat, uint8_t attr, unsigned *next, struct ent *e) {
    DIR *dp = opendir(dir);
    if (!dp) return -1;
    struct dirent *de;
    unsigned i = 0;
    while ((de = readdir(dp))) {
        if (i++ < *next) continue;
        int dots = !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..");
        if ((dots && root) || name_to_fcb(de->d_name, e->name) < 0 || !fcb_match(pat, e->name)) continue;
        snprintf(e->host, sizeof e->host, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
        struct stat st;
        if (stat(e->host, &st) != 0) continue;
        int is_dir = S_ISDIR(st.st_mode);
        if (is_dir && !(attr & A_DIR)) continue;
        e->attr = is_dir ? A_DIR : 0x20;
        dos_stamp(st.st_mtime, &e->time, &e->date);
        e->size = is_dir ? 0 : st.st_size > 0xFFFFFFFF ? 0xFFFFFFFFu : (uint32_t)st.st_size;
        *next = i;
        closedir(dp);
        return 0;
    }
    closedir(dp);
    return -1;
}

// The FCB's drive's current folder on the host, and whether it is the drive's root. 0, or -1.
static int fcb_folder(const uint8_t *f, char *host, size_t cap, int *root) {
    char drv = fcb_drive(f);
    const char *cwd = drv ? w16_dos_drive_cwd(drv) : 0;
    if (!cwd || w16_dos_path(cwd, host, cap, 0, 0, 0) != 0) return -1;
    *root = strlen(cwd) <= 3;
    return 0;
}

// --- opening and the records ------------------------------------------------------------

// The file the FCB names opened -- created (emptied) when `create` -- into an entry the running
// program owns, its number in byte 18h; `fill` sets the fields 0Fh sets (the drive, block 0, records
// of 128 bytes, the size, date and time). The dosfs16.c handle, or -1.
static int fcb_open(struct dos16 *d, uint8_t *f, int create, int fill) {
    char drv = fcb_drive(f), dos[DOS_PATH], host[1024];
    if (!drv) return -1;
    fcb_to_dos(f + F_NAME, drv, dos, sizeof dos);
    if (strchr(dos, '?') || w16_dos_path(dos, host, sizeof host, create, 0, 0) != 0) return -1;
    int fh = w16_open_dos(dos, 2, create, 0, 0);
    if (fh < 0 && !create) fh = w16_open_dos(dos, 0, 0, 0, 0);    // a file this program may only read
    int sft = fh < 0 ? -1 : dos16_sft_adopt(d, fh);
    if (sft < 0) return -1;
    f[F_DRIVE] = (uint8_t)(drv - 'A' + 1);
    f[F_SFT] = (uint8_t)sft;
    d->fcb_owner[sft] = d->psp;
    memcpy(d->fcb_name[sft], f, 12);
    if (fill) {
        struct stat st;
        uint16_t t = 0, dt = 0;
        if (stat(host, &st) == 0) dos_stamp(st.st_mtime, &t, &dt);
        long size = w16_file_seek((unsigned)fh, 0, 2);
        w16_file_seek((unsigned)fh, 0, 0);
        put16(f + F_BLOCK, 0);
        put16(f + F_RECSIZE, 128);
        put16(f + F_SIZE, size > 0 ? (uint32_t)size : 0);
        put16(f + F_SIZE + 2, size > 0 ? (uint32_t)size >> 16 : 0);
        put16(f + F_DATE, dt);
        put16(f + F_TIME, t);
    }
    return fh;
}

// The dosfs16.c handle an open FCB's file has, opened again when byte 18h names no entry of this
// FCB's (a copied, stale or never-opened FCB); -1 when the file is not there.
static int fcb_file(struct dos16 *d, uint8_t *f) {
    int s = f[F_SFT], fh = dos16_sft_handle(d, s);
    if (fh >= 0 && d->fcb_owner[s] && !memcmp(d->fcb_name[s], f, 12)) return fh;
    return fcb_open(d, f, 0, 0);
}

static void fcb_close(struct dos16 *d, int sft) {
    d->fcb_owner[sft] = 0;
    dos16_sft_drop(d, sft);
}

void fcb16_ended(struct dos16 *d, uint16_t psp) {
    for (int s = 0; s < 256; s++)
        if (d->fcb_owner[s] == psp) fcb_close(d, s);
}

// A record size of 0 is DOS's 128, written back as DOS did.
static unsigned rec_size(uint8_t *f) {
    if (!get16(f + F_RECSIZE)) put16(f + F_RECSIZE, 128);
    return get16(f + F_RECSIZE);
}

static uint32_t cur_rec(const uint8_t *f) { return get16(f + F_BLOCK) * 128u + (f[F_REC] & 0x7F); }
static void set_cur(uint8_t *f, uint32_t r) { put16(f + F_BLOCK, r / 128); f[F_REC] = (uint8_t)(r % 128); }
// The random record: a byte shorter for records of 64 bytes or more, as DOS kept it.
static uint32_t random_rec(uint8_t *f) {
    uint32_t r = get16(f + F_RANDOM) | (uint32_t)f[F_RANDOM + 2] << 16;
    return rec_size(f) < 64 ? r | (uint32_t)f[F_RANDOM + 3] << 24 : r;
}
static void set_random(uint8_t *f, uint32_t r) {
    put16(f + F_RANDOM, r);
    f[F_RANDOM + 2] = (uint8_t)(r >> 16);
    if (rec_size(f) < 64) f[F_RANDOM + 3] = (uint8_t)(r >> 24);
}

// `n` records from record `r`, between the file and the DTA: AL's answer -- 0 all, 1 the end (reading:
// none left; writing: the disk refused), 2 the DTA's segment too short, 3 a last record read in part,
// its rest zeros -- and *done the records moved, a part one counted.
static uint8_t records(struct dos16 *d, uint8_t *f, int fh, uint32_t r, unsigned n, int writing, unsigned *done) {
    struct cpu16 *c = &d->cpu;
    unsigned rs = rec_size(f);
    uint32_t dta = w16_dos_get_dta(), bytes = rs * n;
    *done = 0;
    if (!n) return 0;
    uint8_t *p;
    if (w16_dos_dta_real() == c->real) {
        if (cpu16_room(c, (uint16_t)(dta >> 16), (uint16_t)dta, !writing) < bytes) return 2;
        p = cpu16_ptr(c, (uint16_t)(dta >> 16), (uint16_t)dta, bytes, !writing);
    } else {
        p = w16_dos_dta_ptr(c, bytes, !writing);         // a DPMI program's FCB call: the DTA DOS set it
    }
    if (!p) return 2;
    if (w16_file_seek((unsigned)fh, (long)((uint64_t)r * rs), 0) < 0) return 1;
    long got = writing ? w16_file_write((unsigned)fh, p, bytes) : w16_file_read((unsigned)fh, p, bytes);
    if (got < 0) got = 0;
    *done = (unsigned)((got + rs - 1) / rs);
    if (writing) {
        uint64_t end = (uint64_t)r * rs + (uint64_t)got;
        uint32_t size = get16(f + F_SIZE) | (uint32_t)get16(f + F_SIZE + 2) << 16;
        if (end > size) { put16(f + F_SIZE, (uint32_t)end); put16(f + F_SIZE + 2, (uint32_t)(end >> 16)); }
        return (uint32_t)got == bytes ? 0 : 1;
    }
    if ((uint32_t)got == bytes) return 0;
    memset(p + got, 0, *done * rs - (uint32_t)got);
    return got % rs ? 3 : 1;
}

// --- the calls ----------------------------------------------------------------------------

// 11h/12h: the next match of the search FCB into the DTA -- the drive and the directory entry, after an
// extended FCB's header when the search had one. AL 0, or FFh with no more.
static uint8_t find_step(struct dos16 *d, struct fcb *b) {
    uint8_t *f = b->f;
    unsigned next = get16(f + S_NEXT);
    const char *dir = w16_dos_dir_host(get16(f + S_DIR));
    struct ent e;
    if (f[S_TAG] != SEARCH_TAG || next == SEARCH_DONE || !dir ||
        next_entry(dir, f[S_ROOT], f + F_NAME, f[S_ATTR], &next, &e) < 0) {
        put16(f + S_NEXT, SEARCH_DONE);
        return 0xFF;
    }
    put16(f + S_NEXT, next);
    unsigned hdr = b->x ? 7 : 0;
    uint8_t *p = w16_dos_dta_ptr(&d->cpu, hdr + 33, 1);
    if (!p) return 0xFF;
    memset(p, 0, hdr + 33);
    if (hdr) { p[0] = 0xFF; p[6] = b->attr; }
    p += hdr;
    p[0] = f[F_DRIVE] ? f[F_DRIVE] : (uint8_t)(w16_dos_cwd()[0] - 'A' + 1);
    memcpy(p + 1, e.name, 11);
    p[1 + 11] = e.attr;
    put16(p + 1 + 0x16, e.time);
    put16(p + 1 + 0x18, e.date);
    put16(p + 1 + 0x1C, e.size);
    put16(p + 1 + 0x1E, e.size >> 16);
    return 0;
}

// 11h with the volume-label attribute alone: the drive's label as an entry, then no more.
static uint8_t find_label(struct dos16 *d, struct fcb *b) {
    char drv = fcb_drive(b->f), label[64];
    put16(b->f + S_NEXT, SEARCH_DONE);
    b->f[S_TAG] = SEARCH_TAG;
    if (!drv || !w16_dos_label(drv, label, sizeof label)) return 0xFF;
    uint8_t *p = w16_dos_dta_ptr(&d->cpu, 40, 1);
    if (!p) return 0xFF;
    memset(p, 0, 40);
    p[0] = 0xFF;
    p[6] = A_LABEL;
    p[7] = (uint8_t)(drv - 'A' + 1);
    memset(p + 8, ' ', 11);
    for (unsigned i = 0; i < 11 && label[i]; i++) p[8 + i] = up((uint8_t)label[i]);
    p[8 + 11] = A_LABEL;
    return 0;
}

static uint8_t find_first(struct dos16 *d, struct fcb *b) {
    if (b->x && b->attr == A_LABEL) return find_label(d, b);
    char host[1024];
    int root, id;
    if (fcb_folder(b->f, host, sizeof host, &root) < 0 || (id = w16_dos_dir_id(host)) < 0) return 0xFF;
    uint8_t *f = b->f;
    f[S_TAG] = SEARCH_TAG;
    put16(f + S_DIR, (uint32_t)id);
    put16(f + S_NEXT, 0);
    f[S_ATTR] = b->x ? b->attr : 0;
    f[S_ROOT] = (uint8_t)root;
    return find_step(d, b);
}

// Every match of the FCB's name in its drive's folder, gathered before any is changed: an entry walk
// by index would skip the one after each file deleted or renamed. *n of them (folders when `attr` asks,
// never "." or ".."), or NULL with *n 0; the caller frees it.
static struct ent *matches(const uint8_t *f, uint8_t attr, unsigned *n) {
    char host[1024];
    int root;
    struct ent *all = 0;
    *n = 0;
    if (fcb_folder(f, host, sizeof host, &root) < 0) return 0;
    for (unsigned next = 0;; ) {
        struct ent *g = realloc(all, sizeof *g * (*n + 1));
        if (!g) break;
        all = g;
        if (next_entry(host, root, f + F_NAME, attr, &next, &all[*n]) < 0) break;
        if (all[*n].name[0] != '.') (*n)++;
    }
    return all;
}

// 13h: every file matching the FCB deleted. AL 0, or FFh when none was.
static uint8_t delete_files(struct fcb *b) {
    unsigned n;
    int any = 0;
    char drv = fcb_drive(b->f);
    struct ent *all = matches(b->f, 0, &n);
    for (unsigned i = 0; i < n && !(drv && w16_drive_is_cd(drv)); i++)
        if (unlink(all[i].host) == 0) any = 1;
    free(all);
    return any ? 0 : 0xFF;
}

// 17h: every match of the name at 01h renamed to the one at 11h, whose '?'s keep the old name's
// letters. AL 0, or FFh when none matched or a new name was taken.
static uint8_t rename_files(struct fcb *b) {
    char drv = fcb_drive(b->f);
    int any = 0, bad = 0;
    unsigned n;
    struct ent *all = drv && !w16_drive_is_cd(drv) ? matches(b->f, b->attr & A_DIR, &n) : 0;
    for (unsigned k = 0; all && k < n; k++) {
        const struct ent *e = &all[k];
        uint8_t to[11];
        for (int i = 0; i < 11; i++) to[i] = b->f[F_NEWNAME + i] == '?' ? e->name[i] : up(b->f[F_NEWNAME + i]);
        char dos[DOS_PATH], new_host[1024];
        fcb_to_dos(to, drv, dos, sizeof dos);
        if (w16_dos_path(dos, new_host, sizeof new_host, 0, 0, 0) == 0 && strcasecmp(new_host, e->host)) {
            bad = 1;                             // taken by another file
            continue;
        }
        if (w16_dos_path(dos, new_host, sizeof new_host, 1, 0, 0) != 0 || rename(e->host, new_host) != 0) bad = 1;
        else any = 1;
    }
    free(all);
    return any && !bad ? 0 : 0xFF;
}

// 23h: the file's size in records, rounded up, into the random record field.
static uint8_t file_size(uint8_t *f) {
    char drv = fcb_drive(f), dos[DOS_PATH], host[1024];
    struct stat st;
    if (!drv) return 0xFF;
    fcb_to_dos(f + F_NAME, drv, dos, sizeof dos);
    if (strchr(dos, '?') || w16_dos_path(dos, host, sizeof host, 0, 0, 0) != 0 || stat(host, &st) != 0 ||
        S_ISDIR(st.st_mode))
        return 0xFF;
    unsigned rs = get16(f + F_RECSIZE) ? get16(f + F_RECSIZE) : 128;
    uint64_t n = ((uint64_t)st.st_size + rs - 1) / rs;
    set_random(f, (uint32_t)n);
    return 0;
}

// The characters that end a name field (65h 05h's table), and the separators 29h may skip first.
static int terminator(uint8_t ch) { return ch <= ' ' || strchr(".\"/\\[]:|<>+=;,", ch); }
static int separator(uint8_t ch) { return ch && strchr(":;,=+ \t", ch); }

// One name field of 29h's: up to `width` characters into `out` in capitals ('*' fills the rest with
// '?'), characters past it passed over. How many characters the string had (0: none, the field left
// alone); *wild set for a '?' or '*'.
static unsigned parse_field(const uint8_t *upper_hi, const uint8_t *s, unsigned *i, unsigned len, uint8_t *out,
                            unsigned width, int *wild) {
    uint8_t buf[8];
    unsigned k = 0, seen = 0;
    memset(buf, ' ', sizeof buf);
    while (*i < len && !terminator(s[*i])) {
        uint8_t ch = s[(*i)++];
        seen++;
        if (ch == '*') {
            *wild = 1;
            while (k < width) buf[k++] = '?';
        }
        if (k >= width) continue;
        if (ch == '?') *wild = 1;
        buf[k++] = ch >= 0x80 ? upper_hi[ch - 0x80] : up(ch);
    }
    if (seen) memcpy(out, buf, width);
    return seen;
}

// 29h: the file name at DS:SI parsed into the FCB at ES:DI, DS:SI moved past it. AL's bits: 0 skip a
// leading separator, 1 keep the FCB's drive, 2 its name and 3 its extension when the string has none.
// AL 0, 1 with a wildcard, FFh for a letter that is no drive.
static int parse_name(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t mode = (uint8_t)c->r[R_AX].w, s[128];
    unsigned len = 0, i = 0;
    while (len < sizeof s) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_SI].w + len), 1, 0);
        if (!p) return -1;
        s[len] = *p;
        if (!*p || *p == '\r') break;
        len++;
    }
    uint8_t *f = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DI].w, 12, 1);
    if (!f) return -1;
    const uint8_t *upper_hi = d->mem + DOS16_DATA_SEG * 16u + DOS16_UPPER_OFF + 2;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if ((mode & 1) && i < len && separator(s[i])) {
        i++;
        while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    }
    uint8_t al = 0;
    if (i + 1 < len && s[i + 1] == ':') {
        char drv = (char)up(s[i]);
        if (drv >= 'A' && drv <= 'Z' && w16_dos_drive_cwd(drv)) f[F_DRIVE] = (uint8_t)(drv - 'A' + 1);
        else al = 0xFF;
        i += 2;
    } else if (!(mode & 2)) {
        f[F_DRIVE] = 0;
    }
    int wild = 0;
    unsigned dots = i < len && s[i] == '.' ? i + 1 < len && s[i + 1] == '.' ? 2 : 1 : 0;
    if (dots && (i + dots >= len || terminator(s[i + dots]))) {   // "." and "..", the folders
        memset(f + F_NAME, ' ', 11);
        memset(f + F_NAME, '.', dots);
        i += dots;
    } else {
        if (!parse_field(upper_hi, s, &i, len, f + F_NAME, 8, &wild) && !(mode & 4)) memset(f + F_NAME, ' ', 8);
        if (i < len && s[i] == '.') {
            i++;
            if (!parse_field(upper_hi, s, &i, len, f + F_NAME + 8, 3, &wild)) memset(f + F_NAME + 8, ' ', 3);
        } else if (!(mode & 8)) {
            memset(f + F_NAME + 8, ' ', 3);
        }
    }
    c->r[R_SI].w = (uint16_t)(c->r[R_SI].w + i);
    set_al(d, al ? al : wild ? 1 : 0);
    return 0;
}

int fcb16_int21(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8), al = 0xFF;
    if (ah == 0x29) return parse_name(d);
    struct fcb b;
    if (fcb_at(d, &b) < 0) return -1;
    uint8_t *f = b.f;
    unsigned done;
    int fh;
    switch (ah) { // dispatch-ok: bounded by DOS's FCB functions, the ABI
    case 0x0F: al = fcb_open(d, f, 0, 1) < 0 ? 0xFF : 0; break;
    case 0x16: al = fcb_open(d, f, 1, 1) < 0 ? 0xFF : 0; break;
    case 0x10:
        if (dos16_sft_handle(d, f[F_SFT]) >= 0 && d->fcb_owner[f[F_SFT]] && !memcmp(d->fcb_name[f[F_SFT]], f, 12)) {
            fcb_close(d, f[F_SFT]);
            al = 0;
        }
        break;
    case 0x11: al = find_first(d, &b); break;
    case 0x12: al = find_step(d, &b); break;
    case 0x13: al = delete_files(&b); break;
    case 0x17: al = rename_files(&b); break;
    case 0x23: al = file_size(f); break;
    case 0x24: set_random(f, cur_rec(f)); return 0;
    case 0x14: case 0x15:                        // the current record, then the next
        if ((fh = fcb_file(d, f)) < 0) { al = 1; break; }
        al = records(d, f, fh, cur_rec(f), 1, ah == 0x15, &done);
        if (done) set_cur(f, cur_rec(f) + 1);
        break;
    case 0x21: case 0x22:                        // the random record, which becomes the current one
        if ((fh = fcb_file(d, f)) < 0) { al = 1; break; }
        set_cur(f, random_rec(f));
        al = records(d, f, fh, random_rec(f), 1, ah == 0x22, &done);
        break;
    case 0x27: case 0x28: {                      // CX records from the random one, which moves past them
        if ((fh = fcb_file(d, f)) < 0) { al = 1; break; }
        uint32_t r = random_rec(f);
        if (ah == 0x28 && !c->r[R_CX].w) {       // no records: the file ends at the random record
            uint64_t end = (uint64_t)r * rec_size(f);
            al = w16_file_seek((unsigned)fh, (long)end, 0) < 0 || w16_file_rw(c, (unsigned)fh, 0, 0, 1) < 0 ? 1 : 0;
            if (!al) { put16(f + F_SIZE, (uint32_t)end); put16(f + F_SIZE + 2, (uint32_t)(end >> 16)); }
            break;
        }
        al = records(d, f, fh, r, c->r[R_CX].w, ah == 0x28, &done);
        c->r[R_CX].w = (uint16_t)done;
        set_random(f, r + done);
        set_cur(f, r + done);
        break;
    }
    }
    if (al == 0xFF)                              // for 59h: a find run out, or a name not there
        w16_dos_set_error(ah == 0x11 || ah == 0x12 ? 18 : E_FILE);
    set_al(d, al);
    return 0;
}
