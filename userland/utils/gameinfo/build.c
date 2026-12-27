// build.c -- LaunchBox's Metadata.xml, half a gigabyte for every system there was, read as it inflates for its MS-DOS and
// Windows 3.x games (build.h).
//
// THE XML IS A FLAT LIST, and this reads no more than that: <LaunchBox>, records in it (<Game>, <GameAlternateName>,
// <GameImage>), fields with text in those. No attributes, no nesting, no DTD; what is anything else is passed by. A game's
// other names and pictures come after the games, by its DatabaseID.
#include "utils/gameinfo/build.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "base/uappend.h"
#include "base/ugrow.h"
#include "base/uutf8.h"
#include "base/uzip.h"
#include "common/gameinfo.h"

#define FIELD_MAX (64 << 10)                 // of one field's text; a description's longest is a few KB
#define ID_MAX 100000000

struct text { char *p; int n, cap; };

struct game {
    int id, dos, votes, rating;
    char *name, *date, *developer, *publisher, *genres, *players, *about;
    char *alts;                              // '|' between
    char *file[GINFO_PICTURES];
    int rank[GINFO_PICTURES];                // how good `file` is; 0 none
};

enum record { R_NONE, R_GAME, R_ALT, R_IMAGE };
// The fields read; a record's kind says which of them it has.
enum { F_ID, F_NAME, F_PLATFORM, F_DATE, F_YEAR, F_ABOUT, F_DEVELOPER, F_PUBLISHER, F_GENRES, F_PLAYERS, F_RATING, F_VOTES,
       F_ALT, F_FILE, F_TYPE, F_REGION, FIELDS };
static const struct { const char *tag; enum record of; } FIELD[FIELDS] = {
    [F_ID] = { "DatabaseID", R_NONE },       // every record's
    [F_NAME] = { "Name", R_GAME },           [F_PLATFORM] = { "Platform", R_GAME },
    [F_DATE] = { "ReleaseDate", R_GAME },    [F_YEAR] = { "ReleaseYear", R_GAME },
    [F_ABOUT] = { "Overview", R_GAME },      [F_DEVELOPER] = { "Developer", R_GAME },
    [F_PUBLISHER] = { "Publisher", R_GAME }, [F_GENRES] = { "Genres", R_GAME },
    [F_PLAYERS] = { "MaxPlayers", R_GAME },  [F_RATING] = { "CommunityRating", R_GAME },
    [F_VOTES] = { "CommunityRatingCount", R_GAME },
    [F_ALT] = { "AlternateName", R_ALT },
    [F_FILE] = { "FileName", R_IMAGE },      [F_TYPE] = { "Type", R_IMAGE }, [F_REGION] = { "Region", R_IMAGE },
};

static struct {
    struct game *g;
    int n, cap;
    int *slot, slots;                        // id -> game, open addressing; a slot holds the index + 1
    char tag[32];                            // the tag being read, cut at its size: no name wanted is as long
    int ntag, in_tag, depth, want;           // want: the field being read, or -1
    int tag_end;                             // the last character of the tag before its '>'
    enum record rec;
    struct text f[FIELDS];
    int nomem;
    unsigned long long done, said;
    void (*progress)(unsigned long long done);
} b;

// --- text ------------------------------------------------------------------------------------------------------

static void add(struct text *t, const char *s, size_t n) {
    if (t->n >= FIELD_MAX) return;
    if (n > (size_t)(FIELD_MAX - t->n)) n = (size_t)(FIELD_MAX - t->n);
    if (!UGROW(t->p, t->cap, t->n + (int)n + 1)) { b.nomem = 1; return; }
    memcpy(t->p + t->n, s, n);
    t->n += (int)n;
    t->p[t->n] = 0;
}

static const char *field(int f) { return b.f[f].n ? b.f[f].p : ""; }

// The XML's five named characters and the numbered ones, in place.
static void plain(char *s) {
    static const struct { const char *name; char c; } NAMED[] = {
        { "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' }, { "apos;", '\'' },
    };
    char *o = s;
    while (*s) {
        if (*s != '&') { *o++ = *s++; continue; }
        size_t k = 0, names = sizeof NAMED / sizeof NAMED[0];
        while (k < names && strncmp(s + 1, NAMED[k].name, strlen(NAMED[k].name))) k++;
        if (k < names) { *o++ = NAMED[k].c; s += 1 + strlen(NAMED[k].name); continue; }
        char *end = s;
        int hex = s[1] == '#' && s[2] == 'x';
        unsigned long c = s[1] == '#' ? strtoul(s + 2 + hex, &end, hex ? 16 : 10) : 0;
        // Its number is never shorter than its character: "&#9;" for one byte, "&#x10FFFF;" for four.
        if (c && c < 0x110000 && !(c >= 0xD800 && c < 0xE000) && *end == ';') { o += uutf8_encode((uint32_t)c, o); s = end + 1; }
        else *o++ = *s++;
    }
    *o = 0;
}

// As it is kept, allocated: `lines` leaves a description its own; anything else is one line without a tab.
static char *kept(const char *s, int lines) {
    char *t = strdup(s), *o = t;
    if (!t) { b.nomem = 1; return 0; }
    plain(t);
    for (const char *c = t; *c; c++) {
        if (*c == '\r') continue;
        *o++ = (unsigned char)*c >= ' ' && *c != 0x7F ? *c : *c == '\n' && lines ? '\n' : ' ';
    }
    while (o > t && (o[-1] == ' ' || o[-1] == '\n')) o--;
    *o = 0;
    return t;
}

// --- the records -----------------------------------------------------------------------------------------------

static unsigned slot_of(int id) { return (unsigned)id * 2654435761u % (unsigned)b.slots; }

static struct game *by_id(int id) {
    if (!b.slots) return 0;
    for (unsigned s = slot_of(id); b.slot[s]; s = (s + 1) % (unsigned)b.slots)
        if (b.g[b.slot[s] - 1].id == id) return &b.g[b.slot[s] - 1];
    return 0;
}

static void put(int i) {
    unsigned s = slot_of(b.g[i].id);
    while (b.slot[s]) s = (s + 1) % (unsigned)b.slots;
    b.slot[s] = i + 1;
}

static struct game *new_game(int id) {
    if (!UGROW(b.g, b.cap, b.n + 1)) { b.nomem = 1; return 0; }
    if (b.slots < 2 * (b.n + 1)) {
        int want = b.slots ? b.slots * 2 : 16384;
        int *slot = calloc((size_t)want, sizeof *slot);
        if (!slot) { b.nomem = 1; return 0; }
        free(b.slot);
        b.slot = slot;
        b.slots = want;
        for (int i = 0; i < b.n; i++) put(i);
    }
    struct game *g = &b.g[b.n++];
    memset(g, 0, sizeof *g);
    g->id = id;
    put(b.n - 1);
    return g;
}

// "4.4181" as 442; 0 for anything not 0 to 5. Not strtod(): that reads the person's decimal mark, from their settings.
static int hundredths(const char *s) {
    if (s[0] < '0' || s[0] > '5' || (s[1] && s[1] != '.')) return 0;
    int v = (s[0] - '0') * 1000, unit = 100;
    for (const char *c = s[1] ? s + 2 : ""; *c >= '0' && *c <= '9' && unit; c++, unit /= 10) v += (*c - '0') * unit;
    v = (v + 5) / 10;
    return v <= 500 ? v : 0;
}

static void take_game(int id) {
    int dos = !strcmp(field(F_PLATFORM), "MS-DOS");
    if ((!dos && strcmp(field(F_PLATFORM), "Windows 3.X")) || !field(F_NAME)[0] || by_id(id)) return;
    struct game *g = new_game(id);
    if (!g) return;
    g->dos = dos;
    g->name = kept(field(F_NAME), 0);
    g->date = kept(field(F_DATE)[0] ? field(F_DATE) : field(F_YEAR), 0);
    g->developer = kept(field(F_DEVELOPER), 0);
    g->publisher = kept(field(F_PUBLISHER), 0);
    g->genres = kept(field(F_GENRES), 0);
    g->players = kept(field(F_PLAYERS), 0);
    g->about = kept(field(F_ABOUT), 1);
    g->rating = hundredths(field(F_RATING));
    long v = strtol(field(F_VOTES), 0, 10);
    g->votes = v > 0 && v < 1000000000 ? (int)v : 0;
}

static void take_alt(int id) {
    struct game *g = field(F_ALT)[0] ? by_id(id) : 0;
    char *a = g ? kept(field(F_ALT), 0) : 0, *all = 0;
    if (!a) return;
    for (char *c = a; *c; c++) if (*c == '|') *c = ' ';
    if (g->alts && asprintf(&all, "%s|%s", g->alts, a) < 0) { b.nomem = 1; all = 0; }
    if (g->alts && !all) { free(a); return; }
    if (all) { free(a); free(g->alts); }
    g->alts = all ? all : a;
}

// A file on the picture server is named by letters, digits, '-', '_' and '.' alone: it goes into an address.
static int file_ok(const char *s) {
    size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.");
    return n && n < 120 && !s[n] && s[0] != '.';
}

// The box's front, and the title screen or, without one, the game being played; of several the American or the world's.
static void take_image(int id) {
    static const struct { const char *type; int which, rank; } TYPES[] = {
        { "Box - Front", GINFO_BOX, 10 }, { "Screenshot - Game Title", GINFO_SHOT, 20 }, { "Screenshot - Gameplay", GINFO_SHOT, 10 },
    };
    const char *type = field(F_TYPE), *region = field(F_REGION);
    for (unsigned i = 0; i < sizeof TYPES / sizeof TYPES[0]; i++) {
        if (strcmp(type, TYPES[i].type)) continue;
        struct game *g = by_id(id);
        int which = TYPES[i].which;
        int rank = TYPES[i].rank + (!strcmp(region, "North America") || !strcmp(region, "United States") ? 4
                                    : !strcmp(region, "World") ? 3 : !region[0] ? 2 : 1);
        if (!g || rank <= g->rank[which] || !file_ok(field(F_FILE))) return;
        char *name = strdup(field(F_FILE));
        if (!name) { b.nomem = 1; return; }
        free(g->file[which]);
        g->file[which] = name;
        g->rank[which] = rank;
        return;
    }
}

static void record_done(void) {
    long id = strtol(field(F_ID), 0, 10);
    if (id > 0 && id <= ID_MAX) {
        if (b.rec == R_GAME) take_game((int)id);
        else if (b.rec == R_ALT) take_alt((int)id);
        else if (b.rec == R_IMAGE) take_image((int)id);
    }
    b.rec = R_NONE;
}

// --- the XML ---------------------------------------------------------------------------------------------------

static void opened(const char *name) {
    b.depth++;
    if (b.depth == 2) {
        b.rec = !strcmp(name, "Game") ? R_GAME : !strcmp(name, "GameAlternateName") ? R_ALT
              : !strcmp(name, "GameImage") ? R_IMAGE : R_NONE;
        if (b.rec) for (int f = 0; f < FIELDS; f++) b.f[f].n = 0;
    } else if (b.depth == 3 && b.rec) {
        for (int f = 0; f < FIELDS && b.want < 0; f++)
            if ((f == F_ID || FIELD[f].of == b.rec) && !strcmp(name, FIELD[f].tag)) b.want = f;
        if (b.want >= 0) b.f[b.want].n = 0;
    }
}

static void closed(void) {
    if (b.depth == 3) b.want = -1;
    if (b.depth == 2 && b.rec) record_done();
    if (b.depth > 0) b.depth--;
}

static void tag_done(void) {
    b.tag[b.ntag] = 0;
    if (b.tag[0] == '?' || b.tag[0] == '!') return;      // the XML's own line, a comment
    if (b.tag[0] == '/') { closed(); return; }
    b.tag[strcspn(b.tag, " \t\r\n/")] = 0;
    opened(b.tag);
    if (b.tag_end == '/') closed();                      // "<Genres />"
}

static int feed(void *ctx, const unsigned char *data, size_t n) {
    (void)ctx;
    const char *p = (const char *)data, *end = p + n;
    while (p < end) {
        const char *to = memchr(p, b.in_tag ? '>' : '<', (size_t)(end - p)), *stop = to ? to : end;
        if (b.in_tag) {
            for (const char *c = p; c < stop && b.ntag < (int)sizeof b.tag - 1; c++) b.tag[b.ntag++] = *c;
            if (stop > p) b.tag_end = stop[-1];
            if (to) tag_done();
        } else if (b.want >= 0 && stop > p) {
            add(&b.f[b.want], p, (size_t)(stop - p));
        }
        if (to) { b.in_tag ^= 1; b.ntag = 0; stop++; }
        p = stop;
    }
    b.done += n;
    if (b.progress && b.done - b.said >= (4u << 20)) { b.said = b.done; b.progress(b.done); }
    return b.nomem;
}

// --- what is kept ----------------------------------------------------------------------------------------------

static const char *str(const char *s) { return s ? s : ""; }

static int write_out(int fd) {
    struct k_text t;
    uappend_grow(&t);
    long at = 0;
    for (int i = 0; i < b.n; i++) {
        const struct game *g = &b.g[i];
        long len = (long)strlen(str(g->about));
        k_append(&t, "%d\t%c\t%s\t%s\t%s\t", g->id, g->dos ? 'D' : 'W', str(g->name), str(g->alts), str(g->date));
        k_append(&t, "%s\t%s\t%s\t%s\t%d\t%d\t", str(g->developer), str(g->publisher), str(g->genres), str(g->players),
                 g->rating, g->votes);
        k_append(&t, "%s\t%s\t%ld\t%ld\n", str(g->file[GINFO_BOX]), str(g->file[GINFO_SHOT]), at, len);
        at += len;
    }
    char *index = uappend_take(&t);
    FILE *f = index ? fdopen(dup(fd), "w") : 0;
    int ok = f != 0;
    if (f) {
        fprintf(f, GINFO_HEAD " %d %zu\n", b.n, strlen(index));
        fputs(index, f);
        for (int i = 0; i < b.n; i++) fputs(str(b.g[i].about), f);
        ok = !ferror(f);
        ok = fclose(f) == 0 && ok;
    }
    free(index);
    return ok;
}

static void forget(void) {
    for (int i = 0; i < b.n; i++) {
        struct game *g = &b.g[i];
        free(g->name); free(g->date); free(g->developer); free(g->publisher); free(g->genres); free(g->players);
        free(g->about); free(g->alts);
        for (int k = 0; k < GINFO_PICTURES; k++) free(g->file[k]);
    }
    for (int f = 0; f < FIELDS; f++) free(b.f[f].p);
    free(b.g);
    free(b.slot);
    memset(&b, 0, sizeof b);
}

int build_games(const char *zip, int fd, void (*progress)(unsigned long long done), char *err, int errcap) {
    memset(&b, 0, sizeof b);
    b.want = -1;
    b.progress = progress;
    int rc = uzip_stream(zip, "Metadata.xml", feed, 0, err, errcap), n = -1;
    if (b.nomem) snprintf(err, (size_t)errcap, "there is not enough memory");
    else if (rc == 0 && !b.n) snprintf(err, (size_t)errcap, "it holds no MS-DOS or Windows 3.x games");
    else if (rc == 0 && !write_out(fd)) snprintf(err, (size_t)errcap, "it could not be written -- is the disk full?");
    else if (rc == 0) n = b.n;
    forget();
    return n;
}
