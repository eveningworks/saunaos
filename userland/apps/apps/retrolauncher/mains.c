// mains.c -- ONE ENTRY PER GAME (the maintainer's pick, 2026-12-27): which of a folder's programs is
// the game, so the list shows the folder as one entry and the rest wait under "Other programs in this
// folder". Text only -- file names, the folder's and the name given it; no program is read here.
//
// A FOLDER OF SEPARATE PROGRAMS IS NEVER MERGED ON A GUESS: a wrong merge hides programs, a wrong split
// only lists more. So a folder is one game when a program is named like it, or when the person named it
// and it holds a handful. Of a game's programs, the only one somebody gave settings is what they play,
// whatever it is called: D2_3DFX.EXE with a Voodoo, not DESCENT2.EXE. A setup, a sound configuration or a
// DOS extender is never the game while there is anything else.
#include <ctype.h>
#include <fnmatch.h>
#include <string.h>
#include <strings.h>
#include "apps/apps/retrolauncher/retrolauncher.h"

#define ONE_MAX 20        // more programs than this are a collection, whatever they are called
#define NAMED_MAX 4       // a folder given a name, none of its programs named like it
#define HELPERS_MAX 8     // more helpers than this, and more than the rest: samples called TEST01, TEST02...

// File names without their extension, in lower case.
static const char *const HELPERS[] = {
    "*setup*", "*instal*", "inst", "uninst*", "deisl*", "*config*", "cfg*", "setsnd", "sndset*", "setsound",
    "sound", "soundset", "setblast", "*readme*", "read", "help*", "catalog", "order", "vendor", "dealer*",
    "register", "dos4gw", "dos32a", "pmodew", "cwsdpmi", "rtm", "32rtm", "go32*", "emm386", "univbe", "uvconfig",
    "vbe*", "*vesa*", "smackply", "modem*", "patch*", "update", "convert", "dm", "dwango", "loadpats",
    "ultramid", "joystick", "calib*", "test*", "pkunzip", "lha", "arj", "unzip",
};

// What a folder of many programs is called: a program that begins like one of these says nothing.
static const char *const MANY[] = {
    "apps", "bin", "demos", "dos", "files", "games", "misc", "programs", "progs", "samples", "stuff", "tools", "utils",
};

static const char *base_of(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// `s`'s letters and digits in lower case, `n` bytes of it.
static void plain(const char *s, size_t n, char *out, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < n && s[i] && k + 1 < cap; i++)
        if (isalnum((unsigned char)s[i])) out[k++] = (char)tolower((unsigned char)s[i]);
    out[k] = 0;
}

static size_t stem_len(const char *file) {
    const char *dot = strrchr(file, '.');
    return dot ? (size_t)(dot - file) : strlen(file);
}

int rmain_helper(const char *file) {
    char stem[64];
    size_t n = stem_len(file);
    if (n >= sizeof stem) return 0;
    for (size_t i = 0; i < n; i++) stem[i] = (char)tolower((unsigned char)file[i]);
    stem[n] = 0;
    for (size_t i = 0; i < sizeof HELPERS / sizeof HELPERS[0]; i++)
        if (!fnmatch(HELPERS[i], stem, 0)) return 1;
    return 0;
}

// `s` against one word of the folder's: 5 the same, 4 one begins with the other, 0 no likeness.
static int like(const char *s, const char *w) {
    size_t a = strlen(s), b = strlen(w);
    if (!a || !b) return 0;
    if (!strcmp(s, w)) return 5;
    return a > 1 && b > 1 && !strncmp(s, w, a < b ? a : b) ? 4 : 0;
}

// CM for CHMIND: every letter of `s` in `w`, in order, the first the first.
static int initials(const char *s, const char *w) {
    if (!s[0] || !s[1] || s[0] != w[0]) return 0;
    for (; *w && *s; w++) s += *s == *w;
    return *s ? 0 : 3;
}

int rmain_like(const char *file, const char *dir, const char *name) {
    char s[64], w[128];
    plain(file, stem_len(file), s, sizeof s);
    const char *d = base_of(dir);
    plain(d, strlen(d), w, sizeof w);
    int best = like(s, w), k = initials(s, w);
    if (k > best) best = k;
    plain(name, strlen(name), w, sizeof w);          // the whole name, then each of its words
    if ((k = like(s, w)) > best || (k = initials(s, w)) > best) best = k;
    for (const char *p = name; *p;) {
        size_t n = strcspn(p, " -_()&:,./");
        plain(p, n, w, sizeof w);
        if ((k = like(s, w)) > best) best = k;
        p += n;
        while (*p && strchr(" -_()&:,./", *p)) p++;
    }
    return best;
}

static int kind_rank(const char *file) {
    const char *e = strrchr(file, '.');
    return !e ? 0 : !strcasecmp(e, ".exe") ? 3 : !strcasecmp(e, ".com") ? 2 : !strcasecmp(e, ".bat") ? 1 : 0;
}

static int called_many(const char *dir) {
    const char *d = base_of(dir);
    for (size_t i = 0; i < sizeof MANY / sizeof MANY[0]; i++)
        if (!strcasecmp(d, MANY[i])) return 1;
    return 0;
}

int rmain_pick(const char *dir, const char *name, const struct rmain_file *f, int n) {
    int games = 0, helpers = 0, one = -1, best = -1, bs = -1, big = -1, ran = -1, nran = 0, own = -1, nown = 0;
    for (int i = 0; i < n; i++) {
        if (rmain_helper(f[i].file)) { helpers++; continue; }
        games++;
        one = i;
        int s = rmain_like(f[i].file, dir, name), r = kind_rank(f[i].file);
        int br = best >= 0 ? kind_rank(f[best].file) : 0;
        if (s > bs || (s == bs && (r > br || (r == br && f[i].size > f[best].size)))) { best = i; bs = s; }
        if (big < 0 || f[i].size > f[big].size) big = i;
        if (f[i].ran) { ran = i; nran++; }
        if (f[i].own) { own = i; nown++; }
    }
    if (n == 1) return 0;
    if (!games || (helpers > HELPERS_MAX && helpers > games) || games > ONE_MAX) return -1;
    if (games == 1) return one;
    if (bs <= 0 && !(name[0] && games <= NAMED_MAX)) return -1;
    if (bs == 5) return nown == 1 ? own : best;
    // Begins like it, or its initials: not enough by itself. A name given the folder, few programs or a setup
    // beside them make it a game's.
    if (!name[0] && (called_many(dir) || (games > NAMED_MAX && !helpers))) return -1;
    if (nown == 1) return own;
    if (nran == 1) return ran;                       // the only one ever run says more than a likeness
    return bs > 0 ? best : big;
}
