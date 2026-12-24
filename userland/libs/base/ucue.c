// CUE sheets -- see base/ucue.h.
#include "base/ucue.h"
#include "base/ufile.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define SHEET_MAX (1u << 20)    // a sheet is a few hundred bytes; past this it is no sheet

int ucue_is_cue(const char *path) {
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".cue");
}

void ucue_free(struct ucue *c) {
    for (int i = 0; i < c->nfiles; i++) free(c->files[i].path);
    free(c->files);
    free(c->tracks);
    memset(c, 0, sizeof *c);
}

// The next token of *p: a quoted string (quotes dropped) or a run of non-blanks. 0 at the line's end,
// -1 when it does not fit `cap` (the line is refused, never read as a shorter name).
static int token(char **p, char *out, size_t cap) {
    char *s = *p;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) { *p = s; return 0; }
    size_t k = 0;
    int cut = 0;
    if (*s == '"') {
        for (s++; *s && *s != '"'; s++)
            if (k + 1 < cap) out[k++] = *s;
            else cut = 1;
        if (*s == '"') s++;
    } else {
        for (; *s && *s != ' ' && *s != '\t'; s++)
            if (k + 1 < cap) out[k++] = *s;
            else cut = 1;
    }
    out[k] = 0;
    *p = s;
    return cut ? -1 : 1;
}

// "mm:ss:ff" as frames; -1 when it is not one.
static long msf(const char *t) {
    unsigned m, s, f;
    char end;
    if (sscanf(t, "%u:%u:%u%c", &m, &s, &f, &end) != 3 || s > 59 || f >= UCUE_FPS || m > 99) return -1;
    return (long)((m * 60 + s) * UCUE_FPS + f);
}

// `name` beside the sheet in `dir`: as written, else the one entry of the folder that matches it with
// case ignored (sheets made on DOS and Windows name their files in any case). malloc'd; 0 when none.
static char *beside(const char *dir, const char *name) {
    const char *base = strrchr(name, '/');
    const char *bs = strrchr(name, '\\');
    if (bs && (!base || bs > base)) base = bs;
    if (base) name = base + 1;               // a sheet's folders are its author's, not ours
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    size_t n = strlen(dir) + 1 + strlen(name) + 1;
    char *path = malloc(n);
    if (!path) return 0;
    snprintf(path, n, "%s/%s", dir, name);
    struct stat st;
    if (stat(path, &st) == 0) return path;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)))
            if (!strcasecmp(e->d_name, name)) {
                snprintf(path, n, "%s/%s", dir, e->d_name);
                closedir(d);
                return path;
            }
        closedir(d);
    }
    return path;                             // as written: whoever opens it says why it is not there
}

// The sheet's whole text, NUL-ended; 0 with errno.
static char *slurp(const char *path) {
    uint8_t *buf = 0;
    size_t len = 0;
    enum ufile_result r = ufile_slurp(path, SHEET_MAX, &buf, &len);
    if (r != UFILE_OK) {
        errno = r == UFILE_NOENT ? ENOENT : r == UFILE_NOMEM ? ENOMEM : r == UFILE_EMPTY ? ENOEXEC
              : r == UFILE_TOO_BIG ? EFBIG : EIO;
        return 0;
    }
    char *text = realloc(buf, len + 1);
    if (!text) { free(buf); errno = ENOMEM; return 0; }
    text[len] = 0;
    return text;
}

static int file_type(const char *t) {
    if (!strcasecmp(t, "BINARY")) return UCUE_BINARY;
    if (!strcasecmp(t, "MOTOROLA")) return UCUE_MOTOROLA;
    return UCUE_DECODED;                     // WAVE, MP3, FLAC, OGG, AIFF: the decoder reads the file
}

// "MODE1/2352" and the like: the bytes a sector; AUDIO 2352. 0 when it is no mode a sheet writes.
static uint32_t mode_bytes(const char *t, int *audio) {
    *audio = !strcasecmp(t, "AUDIO");
    if (*audio) return UCUE_FRAME_BYTES;
    const char *slash = strchr(t, '/');
    if (!slash || (strncasecmp(t, "MODE1", 5) && strncasecmp(t, "MODE2", 5) && strncasecmp(t, "CDI", 3))) return 0;
    long b = strtol(slash + 1, 0, 10);
    return b == 2048 || b == 2324 || b == 2336 || b == 2352 ? (uint32_t)b : 0;
}

int ucue_read(const char *path, struct ucue *out) {
    memset(out, 0, sizeof *out);
    char *text = slurp(path);
    if (!text) return -1;
    char *dir = strdup(path);
    if (!dir) { free(text); return -1; }
    char *slash = strrchr(dir, '/');
    if (slash) *(slash == dir ? slash + 1 : slash) = 0;
    else strlcpy(dir, ".", strlen(path) + 1);
    int capf = 0, capt = 0, err = 0, nofile = 0;      // nofile: the last FILE was refused, so are its tracks
    struct ucue_track *cur = 0;
    for (char *line = text, *next; line && !err; line = next) {
        next = strpbrk(line, "\r\n");
        if (next) { *next++ = 0; while (*next == '\r' || *next == '\n') next++; }
        char word[16], a[1024], b[64];
        char *p = line;
        if (token(&p, word, sizeof word) <= 0) continue;
        if (!strcasecmp(word, "FILE")) {
            cur = 0;
            nofile = 1;
            if (token(&p, a, sizeof a) <= 0 || token(&p, b, sizeof b) <= 0) continue;
            if (out->nfiles == capf) {
                int nc = capf ? capf * 2 : 4;
                struct ucue_file *g = realloc(out->files, sizeof *g * (size_t)nc);
                if (!g) { err = errno; break; }
                out->files = g;
                capf = nc;
            }
            char *fp = beside(dir, a);
            if (!fp) continue;
            out->files[out->nfiles++] = (struct ucue_file){ fp, file_type(b) };
            nofile = 0;
        } else if (!strcasecmp(word, "TRACK")) {
            cur = 0;
            if (!out->nfiles || nofile || token(&p, a, sizeof a) <= 0 || token(&p, b, sizeof b) <= 0) continue;
            char *end;
            long num = strtol(a, &end, 10);
            int audio;
            uint32_t bytes = mode_bytes(b, &audio);
            if (*end || num < 1 || num > 99 || !bytes) continue;
            if (out->ntracks && num <= out->tracks[out->ntracks - 1].number) continue;   // in order, or not at all
            if (out->ntracks == capt) {
                int nc = capt ? capt * 2 : 16;
                struct ucue_track *g = realloc(out->tracks, sizeof *g * (size_t)nc);
                if (!g) { err = errno; break; }
                out->tracks = g;
                capt = nc;
            }
            cur = &out->tracks[out->ntracks++];
            *cur = (struct ucue_track){ .number = (int)num, .audio = audio, .sector = bytes,
                                        .file = out->nfiles - 1, .index0 = UINT32_MAX, .index1 = UINT32_MAX };
        } else if (cur && !strcasecmp(word, "INDEX")) {
            if (token(&p, a, sizeof a) <= 0 || token(&p, b, sizeof b) <= 0) continue;
            long at = msf(b), idx = strtol(a, 0, 10);
            if (at < 0) continue;
            if (idx == 0) cur->index0 = (uint32_t)at;
            else if (idx == 1) cur->index1 = (uint32_t)at;
        } else if (cur && (!strcasecmp(word, "PREGAP") || !strcasecmp(word, "POSTGAP"))) {
            long at = token(&p, a, sizeof a) > 0 ? msf(a) : -1;
            if (at < 0) continue;
            if (word[1] == 'R' || word[1] == 'r') cur->pregap = (uint32_t)at;
            else cur->postgap = (uint32_t)at;
        }
    }
    free(text);
    free(dir);
    // A track without INDEX 01 has no start: dropped. One without INDEX 00 starts its gap there too.
    // One that starts before the last kept track of its file has started is out of order: dropped.
    int k = 0;
    for (int i = 0; i < out->ntracks; i++) {
        struct ucue_track t = out->tracks[i];
        if (t.index1 == UINT32_MAX) continue;
        if (t.index0 == UINT32_MAX || t.index0 > t.index1) t.index0 = t.index1;
        if (k && out->tracks[k - 1].file == t.file && t.index0 < out->tracks[k - 1].index1) continue;
        out->tracks[k++] = t;
    }
    out->ntracks = k;
    if (err || !out->ntracks) {
        ucue_free(out);
        errno = err ? err : ENOEXEC;
        return -1;
    }
    return 0;
}

int ucue_audio_tracks(const struct ucue *c) {
    int n = 0;
    for (int i = 0; i < c->ntracks; i++) n += c->tracks[i].audio;
    return n;
}

char *ucue_data_file(const char *path, int *sheet) {
    *sheet = ucue_is_cue(path);
    if (!*sheet) return strdup(path);
    struct ucue c;
    if (ucue_read(path, &c) < 0) return 0;
    char *out = 0;
    errno = ENOEXEC;
    for (int i = 0; i < c.ntracks; i++) {
        const struct ucue_track *t = &c.tracks[i];
        if (t->audio) continue;
        // The kernel reads a data track that starts its file, cooked (2048) or raw (2352).
        const struct ucue_file *f = &c.files[t->file];
        if (f->type == UCUE_BINARY && t->index1 == 0 && (t->sector == 2048 || t->sector == 2352)) {
            out = f->path;
            c.files[t->file].path = 0;                 // now the caller's
        }
        break;
    }
    ucue_free(&c);
    return out;
}
