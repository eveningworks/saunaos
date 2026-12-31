// gameinfo.c -- the kept game information read, and a name found in it (gameinfo.h).
//
// THE FILE IS NOT TRUSTED: a sandboxed process made it of a stranger's XML. A line without every field is passed by,
// and a description's place is checked before it is read.
#include "common/gameinfo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "base/udatadir.h"
#include "base/ugrow.h"

#define INDEX_MAX (64l << 20)
#define TEXT_MAX (256l << 10)                // a description; the longest is a few KB

char *ginfo_file(void) { return udatadir_home("gameinfo/games"); }

char *ginfo_picture(int id, int which) {
    char rel[64];
    snprintf(rel, sizeof rel, "gameinfo/pictures/%d-%s.qoi", id, which == GINFO_BOX ? "box" : "shot");
    return udatadir_home(rel);
}

// --- names ----------------------------------------------------------------------------------------------------

static int alnum(int c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

// The word just written at `at`..`n`: gone, or a Roman number in digits. The key's length after it.
static int word_done(char *out, int at, int n) {
    static const char *const ROMAN[] = { "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x" };
    int len = n - at;
    if (!len) return n;
    if ((len == 1 && out[at] == 'a') || (len == 2 && !memcmp(out + at, "an", 2)) || (len == 3 && !memcmp(out + at, "the", 3)))
        return at ? at - 1 : 0;              // and the space before it
    for (int i = 0; i < 10; i++)
        if ((int)strlen(ROMAN[i]) == len && !memcmp(out + at, ROMAN[i], (size_t)len)) {
            if (i == 9) { out[at] = '1'; out[at + 1] = '0'; return at + 2; }   // "x" was one letter: there is room
            out[at] = (char)('1' + i);
            return at + 1;
        }
    return n;
}

int ginfo_key(const char *s, size_t len, char *out) {
    int n = 0, at = 0, in = 0;               // `at`: where the word begins; `in`: inside one
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        if (c == '(') {
            const char *end = memchr(s + i, ')', len - i);
            if (end) { i = (size_t)(end - s); c = ' '; }
        }
        if (c == '\'' || c == '.') continue;     // "Dr. Riptide's": inside a word it is no gap
        if (c == 0xE2 && i + 2 < len && (unsigned char)s[i + 1] == 0x80 && (unsigned char)s[i + 2] == 0x99) { i += 2; continue; }
        if (alnum(c)) {
            if (!in) { if (n) out[n++] = ' '; at = n; in = 1; }
            out[n++] = (char)c;
            continue;
        }
        if (in) { n = word_done(out, at, n); in = 0; }
        if (c == '&') {
            if (n) out[n++] = ' ';
            memcpy(out + n, "and", 3);
            n += 3;
        }
    }
    if (in) n = word_done(out, at, n);
    out[n] = 0;
    return n;
}

// The next piece of a name at *p, up to a ':', a dash or " - "; its length, *p past it.
static size_t piece(const char **p, const char *end) {
    const char *s = *p, *c = s;
    for (; c < end; c++) {
        if (*c == ':') { *p = c + 1; return (size_t)(c - s); }
        if (end - c >= 3 && !memcmp(c, "\xe2\x80\x93", 3)) { *p = c + 3; return (size_t)(c - s); }
        if (end - c >= 3 && !memcmp(c, " - ", 3)) { *p = c + 3; return (size_t)(c - s); }
    }
    *p = end;
    return (size_t)(end - s);
}

// --- the file -------------------------------------------------------------------------------------------------

// `name`'s key and its pieces' keys, written at *at. 0 when there is no memory for them.
static int add_keys(struct ginfo *g, int game, const char *name, size_t len, char **at) {
    int whole = ginfo_key(name, len, *at);
    const char *key = *at, *p = name, *end = name + len;
    if (!whole) return 1;
    if (!UGROW(g->key, g->key_cap, g->nkey + 1)) return 0;
    g->key[g->nkey++] = (struct ginfo_key){ key, whole, game, 0 };
    *at += whole + 1;
    while (p < end) {
        const char *from = p;
        size_t n = piece(&p, end);
        if (n == len) break;                 // the whole of it: no pieces
        int k = ginfo_key(from, n, *at);
        if (!k || (k == whole && !memcmp(*at, key, (size_t)k))) continue;
        if (!UGROW(g->key, g->key_cap, g->nkey + 1)) return 0;
        g->key[g->nkey++] = (struct ginfo_key){ *at, k, game, 1 };
        *at += k + 1;
    }
    return 1;
}

// What is before the next `sep` in *rest, ended there; *rest after it, NULL past the last. (strtok() skips an empty one.)
static char *cut(char **rest, char sep) {
    char *s = *rest, *end = s ? strchr(s, sep) : 0;
    if (end) *end++ = 0;
    *rest = end;
    return s;
}

static int take_line(struct ginfo *g, char *line) {
    char *f[GINFO_FIELDS];
    for (int i = 0; i < GINFO_FIELDS; i++) if (!(f[i] = cut(&line, '\t'))) return 1;
    int id = atoi(f[0]);
    if (line || id <= 0 || !f[2][0]) return 1;
    if (!UGROW(g->game, g->cap, g->ngame + 1)) return 0;
    g->game[g->ngame++] = (struct ginfo_game){
        .id = id, .dos = f[1][0] == 'D', .name = f[2], .alts = f[3], .date = f[4], .developer = f[5], .publisher = f[6],
        .genres = f[7], .players = f[8], .rating = atoi(f[9]), .votes = atoi(f[10]), .box = f[11], .shot = f[12],
        .text_at = atol(f[13]), .text_len = atol(f[14]),
    };
    return 1;
}

int ginfo_load(struct ginfo *g, const char *file) {
    memset(g, 0, sizeof *g);
    FILE *f = file ? fopen(file, "r") : 0;
    if (!f) return -1;
    char head[80];
    int games = 0;
    long bytes = 0;
    if (!fgets(head, sizeof head, f) || sscanf(head, GINFO_HEAD " %d %ld", &games, &bytes) != 2 || games <= 0 || bytes <= 0 ||
        bytes > INDEX_MAX || !strchr(head, '\n') || !(g->index = malloc((size_t)bytes + 1)) ||
        fread(g->index, 1, (size_t)bytes, f) != (size_t)bytes) {
        fclose(f);
        ginfo_free(g);
        return -1;
    }
    fclose(f);
    g->index[bytes] = 0;
    g->text0 = (long)strlen(head) + bytes;
    int ok = 1;
    size_t names = 0;
    for (char *rest = g->index, *line; ok && (line = cut(&rest, '\n'));) if (line[0]) ok = take_line(g, line);
    for (int i = 0; i < g->ngame; i++) names += strlen(g->game[i].name) + strlen(g->game[i].alts) + 2;
    // A name's key and its pieces' keys: each no longer than GINFO_KEY_CAP says, twice over.
    char *at = g->keys = ok ? malloc(2 * GINFO_KEY_CAP(names) + 1) : 0;
    ok = at != 0;
    for (int i = 0; ok && i < g->ngame; i++) {
        ok = add_keys(g, i, g->game[i].name, strlen(g->game[i].name), &at);
        for (const char *a = g->game[i].alts; ok && *a;) {
            size_t n = strcspn(a, "|");
            ok = add_keys(g, i, a, n, &at);
            a += n + (a[n] == '|');
        }
    }
    if (ok && g->ngame) return 0;
    ginfo_free(g);
    return -1;
}

void ginfo_free(struct ginfo *g) {
    free(g->game);
    free(g->key);
    free(g->index);
    free(g->keys);
    memset(g, 0, sizeof *g);
}

int ginfo_by_id(const struct ginfo *g, int id) {
    for (int i = 0; i < g->ngame; i++) if (g->game[i].id == id) return i;
    return -1;
}

char *ginfo_text(const struct ginfo *g, const char *file, const struct ginfo_game *e) {
    if (e->text_len <= 0 || e->text_len > TEXT_MAX || e->text_at < 0) return 0;
    FILE *f = file ? fopen(file, "r") : 0;
    char *t = f ? malloc((size_t)e->text_len + 1) : 0;
    if (t && (fseek(f, g->text0 + e->text_at, SEEK_SET) != 0 || fread(t, 1, (size_t)e->text_len, f) != (size_t)e->text_len)) {
        free(t);
        t = 0;
    }
    if (f) fclose(f);
    if (t) t[e->text_len] = 0;
    return t;
}

// --- finding ---------------------------------------------------------------------------------------------------

static int better(const struct ginfo *g, int a, int b, int dos) {
    if (b < 0) return 1;
    const struct ginfo_game *x = &g->game[a], *y = &g->game[b];
    if ((x->dos == dos) != (y->dos == dos)) return x->dos == dos;
    return x->votes > y->votes;
}

static int same_unspaced(const char *a, const char *b) {
    for (;; a++, b++) {
        a += *a == ' ';                      // a key never has two together
        b += *b == ' ';
        if (*a != *b) return 0;
        if (!*a) return 1;
    }
}

#define MS "microsoft "
static int microsoft(const char *who) { return !strncasecmp(who, MS, sizeof MS - 2); }

// The game of Microsoft's own called the key `k`, "Microsoft" before either name aside.
static int match_microsoft(const struct ginfo *g, const char *k, int n, int dos) {
    int best = -1, pre = (int)sizeof MS - 1;
    if (n > pre && !memcmp(k, MS, (size_t)pre)) { k += pre; n -= pre; }
    for (int i = 0; n && i < g->nkey; i++) {
        const struct ginfo_key *e = &g->key[i];
        int skip = e->len > pre && !memcmp(e->key, MS, (size_t)pre) ? pre : 0;
        const struct ginfo_game *x = &g->game[e->game];
        if (!e->part && e->len - skip == n && !memcmp(e->key + skip, k, (size_t)n) &&
            (microsoft(x->developer) || microsoft(x->publisher)) && better(g, e->game, best, dos))
            best = e->game;
    }
    return best;
}

int ginfo_match(const struct ginfo *g, const char *name, const char *maker, int dos) {
    size_t len = strlen(name);
    char *k = malloc(GINFO_KEY_CAP(len));
    int n = k ? ginfo_key(name, len, k) : 0, best[3] = { -1, -1, -1 };
    if (microsoft(maker)) {
        best[0] = k ? match_microsoft(g, k, n, dos) : -1;
        free(k);
        return best[0];
    }
    for (int i = 0; n && i < g->nkey; i++) {
        const struct ginfo_key *e = &g->key[i];
        int tier;
        if (e->len == n) tier = memcmp(e->key, k, (size_t)n) ? -1 : e->part;
        else if (e->part || e->len < n + 2) tier = -1;
        else tier = (e->key[n] == ' ' && !memcmp(e->key, k, (size_t)n)) ||
                    (e->key[e->len - n - 1] == ' ' && !memcmp(e->key + e->len - n, k, (size_t)n)) ? 2 : -1;
        if (tier >= 0 && better(g, e->game, best[tier], dos)) best[tier] = e->game;
    }
    // "Ski Free" and "SkiFree", when nothing else was found.
    for (int i = 0; n && best[0] < 0 && best[1] < 0 && best[2] < 0 && i < g->nkey; i++)
        if (!g->key[i].part && same_unspaced(g->key[i].key, k) && better(g, g->key[i].game, best[2], dos)) best[2] = g->key[i].game;
    free(k);
    return best[0] >= 0 ? best[0] : best[1] >= 0 ? best[1] : best[2];
}

struct found { int game, rank, votes; };
static int found_cmp(const void *pa, const void *pb) {
    const struct found *a = pa, *b = pb;
    if (a->rank != b->rank) return a->rank - b->rank;
    if (a->votes != b->votes) return b->votes - a->votes;
    return a->game - b->game;
}

int ginfo_search(const struct ginfo *g, const char *query, int dos, int *out) {
    size_t len = strlen(query);
    char *k = malloc(GINFO_KEY_CAP(len));
    struct found *f = malloc(sizeof *f * (size_t)(g->ngame + 1));
    int n = k ? ginfo_key(query, len, k) : 0, nf = 0;
    for (int i = 0; f && n && i < g->nkey; i++) {
        const struct ginfo_key *e = &g->key[i];
        if (e->part) continue;               // a piece is in its whole name
        int all = 1;
        for (int at = 0; all && at < n;) {   // each word, anywhere in the name: "duke nuk" while it is typed
            int w = (int)strcspn(k + at, " ");
            char was = k[at + w];
            k[at + w] = 0;
            all = strstr(e->key, k + at) != 0;
            k[at + w] = was;
            at += w + 1;
        }
        if (!all) continue;
        const struct ginfo_game *x = &g->game[e->game];
        int same = !memcmp(e->key, k, (size_t)(n < e->len ? n : e->len)) && e->len >= n;
        int rank = (same ? e->len == n ? 0 : 1 : 2) * 2 + (x->dos != dos);
        if (nf && f[nf - 1].game == e->game) {           // a game's keys stand together: its likest name counts
            if (rank < f[nf - 1].rank) f[nf - 1].rank = rank;
        } else {
            f[nf++] = (struct found){ e->game, rank, x->votes };
        }
    }
    if (nf) qsort(f, (size_t)nf, sizeof *f, found_cmp);
    for (int i = 0; i < nf; i++) out[i] = f[i].game;
    free(f);
    free(k);
    return nf;
}
