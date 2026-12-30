// A theme's parts, compiled and painted -- see ui/ustyle.h.
//
// READS A FILE A PERSON MAY HAVE GOT FROM ANYONE: every count is bounded
// before it is used, a name that is not a plain file name is no picture,
// and a line that does not parse costs that part and nothing else.
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "media/uimg.h"
#include "base/ufile.h"
#include "base/uconf.h"
#include "base/ugrow.h"
#include "etc_config.h"
#include "knum.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { OP_FILL, OP_LINE, OP_BEVEL, OP_ROUND, OP_GRADIENT, OP_DITHER, OP_DOTS, OP_GLYPH, OP_IMAGE,
       OP_RULE, OP_TAB, OP_BLOCKS, OP_ETCH, OP_POINTER };

#define STEPS_MAX    16     // layers in one face
#define GLYPH_MAX    32     // a glyph's side
#define PICTURE_MAX  256    // a picture's side, px
#define PICTURE_FILE (256u * 1024u)
#define AS_DEPTH     4      // `as` following `as`
#define LAYERS_MAX   64     // layers read for one face, `as` and what it leads to included

// The display scales a glyph or a metric may be given for, `name@125=`.
static const int SCALE_STEP[] = { 100, 125, 150, 175, 200 };
#define STEP_COUNT (int)(sizeof SCALE_STEP / sizeof SCALE_STEP[0])

// A glyph as the runs its rows are made of: what is painted, not what is
// written in the file.
struct run { uint8_t x, y, w; };
struct glyph {
    char name[24];
    int pct;                // the display scale it is drawn for
    int next;               // the same glyph for another scale, or -1
    int w, h, n;
    struct run *runs;
};

struct picture {
    char name[48];
    int state;              // 0 not read yet, 1 ready, -1 no picture
    int used;               // a layer names it: the working copy keeps the ones no longer named
    struct uimg im;
};

struct ustep {
    uint8_t op, inset;
    int16_t r;              // ROUND, GRADIENT: a corner, or UUI_CAPSULE
    uint32_t a, b, c, d, e;
    int ref;                // GLYPH, IMAGE: an index into the style's
    int16_t at[4];          // GLYPH: an offset; IMAGE: the border kept, l t r b
    const struct ustyle *st;
};

struct ustyle {
    struct ustyle_face face[USTYLE_PART_COUNT][USTYLE_STATES];
    uint8_t has[USTYLE_PART_COUNT][USTYLE_STATES];   // the theme gives it, or a state it falls back to
    uint8_t own[USTYLE_PART_COUNT][USTYLE_STATES];   // ...it, itself: the face whose steps these are
    int metric[USTYLE_METRIC_COUNT][STEP_COUNT];     // by SCALE_STEP; -1: not given
    struct glyph *glyphs;
    int nglyph, glyph_cap;
    struct picture *pics;
    int npic, pic_cap;
    int pics_read;
    char dir[UTHEME_PATH_MAX];
    char *src;
    struct ustyle *next;
};

static const char *const PART_NAME[USTYLE_PART_COUNT] = {
    [USTYLE_BUTTON] = "button", [USTYLE_BUTTON_DEFAULT] = "button.default", [USTYLE_FIELD] = "field",
    [USTYLE_CHECKBOX] = "checkbox", [USTYLE_RADIO] = "radio", [USTYLE_DROPDOWN_ARROW] = "dropdown.arrow",
    [USTYLE_SPIN_UP] = "spin.up", [USTYLE_SPIN_DOWN] = "spin.down",
    [USTYLE_SCROLL_TRACK] = "scroll.track", [USTYLE_SCROLL_THUMB] = "scroll.thumb",
    [USTYLE_SCROLL_UP] = "scroll.up", [USTYLE_SCROLL_DOWN] = "scroll.down",
    [USTYLE_SCROLL_LEFT] = "scroll.left", [USTYLE_SCROLL_RIGHT] = "scroll.right",
    [USTYLE_WINDOW] = "window",
    [USTYLE_CAPTION_MIN] = "caption.minimize", [USTYLE_CAPTION_MAX] = "caption.maximize",
    [USTYLE_CAPTION_RESTORE] = "caption.restore", [USTYLE_CAPTION_CLOSE] = "caption.close",
    [USTYLE_FOCUS] = "focus",
    [USTYLE_ROW] = "row", [USTYLE_MENU] = "menu", [USTYLE_MENU_ITEM] = "menu.item",
    [USTYLE_MENU_RULE] = "menu.separator", [USTYLE_MENU_CHECK] = "menu.check",
    [USTYLE_MENU_ARROW] = "menu.arrow", [USTYLE_MENU_TITLE] = "menu.title",
    [USTYLE_TAB] = "tab", [USTYLE_TAB_LINE] = "tab.line", [USTYLE_TOOLTIP] = "tooltip",
    [USTYLE_PROGRESS] = "progress", [USTYLE_PROGRESS_BAR] = "progress.bar",
    [USTYLE_SWITCH] = "switch", [USTYLE_SEGMENT] = "segment", [USTYLE_TOOL] = "toolbar.button",
    [USTYLE_SLIDER_TRACK] = "slider.track", [USTYLE_SLIDER_THUMB] = "slider.thumb",
    [USTYLE_GROUP] = "group", [USTYLE_LIST] = "list", [USTYLE_HEADER] = "header",
    [USTYLE_STATUS] = "status.pane",
    [USTYLE_TASKBAR] = "taskbar", [USTYLE_TASK_BUTTON] = "taskbar.button", [USTYLE_TASK_PIN] = "taskbar.pin",
    [USTYLE_START_BUTTON] = "start.button", [USTYLE_TRAY] = "tray", [USTYLE_START_SIDE] = "start.side",
};
static const char *const STATE_NAME[USTYLE_STATES] = {
    "", ".hover", ".pressed", ".disabled",
    ".checked", ".checked.hover", ".checked.pressed", ".checked.disabled",
};
static const struct { const char *name; uint16_t min, max; } METRIC[USTYLE_METRIC_COUNT] = {
    [USTYLE_M_FRAME] = { "frame", 1, 16 },           [USTYLE_M_FRAME_FIXED] = { "frame_fixed", 1, 16 },
    [USTYLE_M_CHECKBOX] = { "checkbox", 7, 48 },
    [USTYLE_M_RADIO] = { "radio", 7, 48 },           [USTYLE_M_SCROLLBAR] = { "scrollbar", 6, 48 },
    [USTYLE_M_CAPTION_W] = { "caption_width", 8, 64 }, [USTYLE_M_CAPTION_H] = { "caption_height", 8, 48 },
    [USTYLE_M_CAPTION_GAP] = { "caption_gap", 0, 16 }, [USTYLE_M_FIELD_FRAME] = { "field_frame", 1, 8 },
    [USTYLE_M_ARROW] = { "arrow", 8, 48 },
    [USTYLE_M_FOCUS_IN] = { "focus_inset", 0, 16 },  [USTYLE_M_TITLEBAR] = { "titlebar_height", 12, 96 },
    [USTYLE_M_MENU_FRAME] = { "menu_frame", 1, 16 }, [USTYLE_M_TAB_RAISE] = { "tab_raise", 0, 8 },
    [USTYLE_M_PROGRESS_FRAME] = { "progress_frame", 1, 8 },
    [USTYLE_M_SLIDER_W] = { "slider_width", 5, 48 }, [USTYLE_M_SLIDER_H] = { "slider_height", 8, 64 },
    [USTYLE_M_TASKBAR_FRAME] = { "taskbar_frame", 0, 8 }, [USTYLE_M_TASK_BUTTON_W] = { "taskbar_button_width", 60, 400 },
    [USTYLE_M_START_SIDE] = { "start_side", 12, 48 }, [USTYLE_M_CONTROL] = { "control_height", 16, 64 },
};

// --- reading a line ----------------------------------------------------

struct line { const char *p, *end; };

// The next word of a layer; 0 at a `+` or the end, which it leaves.
static int word(struct line *l, char *out, size_t cap) {
    while (l->p < l->end && (*l->p == ' ' || *l->p == '\t')) l->p++;
    size_t n = 0;
    if (l->p >= l->end || *l->p == '+') return 0;
    while (l->p < l->end && *l->p != ' ' && *l->p != '\t' && *l->p != '+') {
        if (n + 1 >= cap) return 0;
        out[n++] = *l->p++;
    }
    out[n] = '\0';
    return 1;
}

static int number(struct line *l, int lo, int hi, int *out) {
    char w[16];
    if (!word(l, w, sizeof w)) return 0;
    int neg = w[0] == '-';
    uint32_t v;
    if (!k_parse_u32(w + neg, &v) || v > 4096) return 0;
    *out = neg ? -(int)v : (int)v;
    return *out >= lo && *out <= hi;
}

// RRGGBB, `face`, or a palette role by its key.
static int colour(struct line *l, uint32_t *out) {
    char w[32];
    if (!word(l, w, sizeof w)) return 0;
    if (utheme_parse_colour(w, out)) return 1;
    if (!strcmp(w, "face")) { *out = UUI_COLOR_UNSET; return 1; }
    for (int i = 0; i < utheme_role_count; i++)
        if (!strcmp(w, utheme_roles[i].key)) { *out = UUI_ROLE_TAG | utheme_roles[i].offset; return 1; }
    return 0;
}

static int glyph_find(const struct ustyle *st, const char *name) {
    for (int i = 0; i < st->nglyph; i++) if (!strcmp(st->glyphs[i].name, name)) return i;
    return -1;
}

// A picture is a FILE NAME in the theme's own folder: no path, no dots but
// the extension's, so a theme cannot name a file anywhere else.
int ustyle_picture_name(const char *name) {
    size_t n = strlen(name);
    if (n == 0 || n >= sizeof ((struct picture *)0)->name || name[0] == '.') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return 0;
    }
    return 1;
}

static int picture_ref(struct ustyle *st, const char *name) {
    if (!ustyle_picture_name(name)) return -1;
    for (int i = 0; i < st->npic; i++) if (!strcmp(st->pics[i].name, name)) { st->pics[i].used = 1; return i; }
    if (!UGROW(st->pics, st->pic_cap, st->npic + 1)) return -1;
    memset(&st->pics[st->npic], 0, sizeof st->pics[0]);
    strlcpy(st->pics[st->npic].name, name, sizeof st->pics[0].name);
    st->pics[st->npic].used = 1;
    return st->npic++;
}

struct building {
    struct ustep steps[STEPS_MAX];
    struct ustyle_face f;
    int read;
};

static const struct ustep NO_STEP;

// A section's lines, found in one walk of the text: every part is asked for in
// every state, and a search of the whole file for each was 7 ms a reading.
struct lines { struct entry { const char *key; uint32_t key_len; struct line v; } *e; int n, cap; };
static int keep_line(const char *key, uint32_t klen, const char *v, uint32_t vlen, void *ctx) {
    struct lines *q = ctx;
    if (!UGROW(q->e, q->cap, q->n + 1)) return 1;
    q->e[q->n++] = (struct entry){ key, klen, { v, v + vlen } };
    return 0;
}
static int find_line(const struct lines *q, const char *key, struct line *out) {   // the first, as etc_config_buf_get_in()'s
    size_t n = strlen(key);
    for (int i = 0; i < q->n; i++)
        if (q->e[i].key_len == n && !memcmp(q->e[i].key, key, n)) { *out = q->e[i].v; return 1; }
    return 0;
}

static int parse_face(struct ustyle *st, const struct lines *parts, struct line l, struct building *b, int depth);

// One layer, `l` at its first word. 1 when it parsed.
static int parse_layer(struct ustyle *st, const struct lines *parts, struct line *l,
                       struct building *b, int depth) {
    char w[48];
    struct ustep s = NO_STEP;
    int v = 0;
    // Without a count, a line of `as` naming lines of `as` is hours of reading.
    if (++b->read > LAYERS_MAX || !word(l, w, sizeof w)) return 0;
    if (!strcmp(w, "inset")) {
        if (!number(l, 0, 32, &v) || !word(l, w, sizeof w)) return 0;
        s.inset = (uint8_t)v;
    }
    // --- what a layer says about the LABEL, or another part ---
    if (!strcmp(w, "text"))   return colour(l, &b->f.text);
    if (!strcmp(w, "emboss")) return colour(l, &b->f.emboss);
    if (!strcmp(w, "nudge"))  { if (!number(l, 0, 4, &v)) return 0; b->f.nudge = (uint8_t)v; return 1; }
    if (!strcmp(w, "bold"))   { b->f.bold = 1; return 1; }
    if (!strcmp(w, "as")) {
        struct line other;
        return depth < AS_DEPTH && word(l, w, sizeof w) && find_line(parts, w, &other) &&
               parse_face(st, parts, other, b, depth + 1);
    }
    // --- something painted ---
    if (!strcmp(w, "round")) {
        if (!number(l, 0, 64, &v)) return 0;
        s.r = (int16_t)v;
    } else if (!strcmp(w, "capsule")) {
        s.r = UUI_CAPSULE;
    }
    if (s.r || !strcmp(w, "round")) {
        // `round 4 RRGGBB`, or `round 4 gradient A B`.
        struct line at = *l;
        if (word(&at, w, sizeof w) && !strcmp(w, "gradient")) *l = at;
        else strlcpy(w, "round", sizeof w);
    }
    int ok = 0;
    if (!strcmp(w, "fill"))          { s.op = OP_FILL;     ok = colour(l, &s.a); }
    else if (!strcmp(w, "line"))     { s.op = OP_LINE;     ok = colour(l, &s.a); }
    else if (!strcmp(w, "round"))    { s.op = OP_ROUND;    ok = colour(l, &s.a); }
    else if (!strcmp(w, "dots"))     { s.op = OP_DOTS;     ok = colour(l, &s.a); }
    else if (!strcmp(w, "bevel"))    { s.op = OP_BEVEL;    ok = colour(l, &s.a) && colour(l, &s.b); }
    else if (!strcmp(w, "gradient")) { s.op = OP_GRADIENT; ok = colour(l, &s.a) && colour(l, &s.b); }
    else if (!strcmp(w, "dither"))   { s.op = OP_DITHER;   ok = colour(l, &s.a) && colour(l, &s.b); }
    else if (!strcmp(w, "rule"))     { s.op = OP_RULE;     ok = colour(l, &s.a) && colour(l, &s.b); }
    else if (!strcmp(w, "etch"))     { s.op = OP_ETCH;     ok = colour(l, &s.a) && colour(l, &s.b); }
    else if (!strcmp(w, "blocks"))   { s.op = OP_BLOCKS;   ok = colour(l, &s.a); }
    else if (!strcmp(w, "pointer"))  {
        s.op = OP_POINTER;
        ok = colour(l, &s.a) && colour(l, &s.b) && colour(l, &s.c) && colour(l, &s.d);
        s.e = UUI_COLOR_UNSET;
        struct line more = *l;
        if (ok && word(&more, w, sizeof w)) ok = colour(l, &s.e);   // a fifth is dithered into the ground
    }
    else if (!strcmp(w, "tab"))      { s.op = OP_TAB;      ok = colour(l, &s.a) && colour(l, &s.b) && colour(l, &s.c) && colour(l, &s.d); }
    else if (!strcmp(w, "glyph")) {
        s.op = OP_GLYPH;
        ok = word(l, w, sizeof w) && (s.ref = glyph_find(st, w)) >= 0 && colour(l, &s.a);
        struct line at = *l;      // an offset from the middle, if there is one
        int dx, dy;
        if (ok && number(&at, -64, 64, &dx) && number(&at, -64, 64, &dy)) {
            s.at[0] = (int16_t)dx;
            s.at[1] = (int16_t)dy;
            *l = at;
        }
    } else if (!strcmp(w, "image")) {
        s.op = OP_IMAGE;
        ok = word(l, w, sizeof w) && (s.ref = picture_ref(st, w)) >= 0;
        for (int i = 0; ok && i < 4; i++) {
            ok = number(l, 0, PICTURE_MAX, &v);
            s.at[i] = (int16_t)v;
        }
    }
    if (!ok || b->f.n >= STEPS_MAX) return 0;
    s.st = st;
    b->steps[b->f.n++] = s;
    return 1;
}

static int parse_face(struct ustyle *st, const struct lines *parts, struct line l, struct building *b, int depth) {
    char extra[2];
    for (;;) {
        if (!parse_layer(st, parts, &l, b, depth) || word(&l, extra, sizeof extra)) return 0;
        while (l.p < l.end && (*l.p == ' ' || *l.p == '\t')) l.p++;
        if (l.p >= l.end) return 1;
        if (*l.p != '+') return 0;   // a word too long for extra[]
        l.p++;
    }
}

// `[glyphs]`: a name, and its rows between slashes -- `x` inked, anything
// else not (a `#` would start a comment).
static int read_glyph(const char *key, uint32_t klen, const char *v, uint32_t vlen, void *ctx) {
    struct { struct ustyle *st; int *bad; } *c = ctx;
    struct ustyle *st = c->st;
    struct glyph g;
    memset(&g, 0, sizeof g);
    struct run runs[GLYPH_MAX * GLYPH_MAX / 2 + GLYPH_MAX];
    int x = 0, y = 0;
    // `name@125`: the drawing for that scale.
    g.pct = 100;
    g.next = -1;
    const char *mark = memchr(key, '@', klen);
    if (mark) {
        char digits[8];
        size_t n = klen - (size_t)(mark + 1 - key);
        uint32_t pct = 0;
        int known = 0;
        if (n > 0 && n < sizeof digits) {
            memcpy(digits, mark + 1, n);
            digits[n] = '\0';
            if (k_parse_u32(digits, &pct))
                for (int i = 0; i < STEP_COUNT; i++) known |= (int)pct == SCALE_STEP[i];
        }
        if (!known) { ++*c->bad; return 0; }
        g.pct = (int)pct;
        klen = (uint32_t)(mark - key);
    }
    if (klen == 0 || klen >= sizeof g.name) { ++*c->bad; return 0; }
    for (uint32_t i = 0; i <= vlen; i++) {
        if (i == vlen || v[i] == '/') {
            if (x > g.w) g.w = x;
            x = 0;
            y++;
            if (y >= GLYPH_MAX && i < vlen) { ++*c->bad; return 0; }
            continue;
        }
        if (x >= GLYPH_MAX) { ++*c->bad; return 0; }
        if (v[i] == 'x') {
            if (x && v[i - 1] == 'x') runs[g.n - 1].w++;
            else runs[g.n++] = (struct run){ (uint8_t)x, (uint8_t)y, 1 };
        }
        x++;
    }
    g.h = y;
    if (!g.n || !UGROW(st->glyphs, st->glyph_cap, st->nglyph + 1) ||
        !(g.runs = malloc((size_t)g.n * sizeof *g.runs))) { ++*c->bad; return 0; }
    memcpy(g.runs, runs, (size_t)g.n * sizeof *g.runs);
    memcpy(g.name, key, klen);
    st->glyphs[st->nglyph++] = g;
    return 0;
}

// Each glyph to the next of its name, so a paint compares no names.
static void link_glyphs(struct ustyle *st) {
    for (int i = 0; i < st->nglyph; i++)
        for (int j = i + 1; j < st->nglyph; j++)
            if (!strcmp(st->glyphs[i].name, st->glyphs[j].name)) { st->glyphs[i].next = j; break; }
}

static void read_metric(struct ustyle *st, const struct lines *metrics, int m, int *bad) {
    for (int i = 0; i < STEP_COUNT; i++) {
        char key[32], v[16];
        uint32_t n;
        st->metric[m][i] = -1;
        if (i) snprintf(key, sizeof key, "%s@%d", METRIC[m].name, SCALE_STEP[i]);
        else strlcpy(key, METRIC[m].name, sizeof key);
        struct line l;
        if (!find_line(metrics, key, &l)) continue;
        snprintf(v, sizeof v, "%.*s", (int)(l.end - l.p), l.p);
        // One for a scale is that scale's own pixels, so it may be larger.
        if (k_parse_u32(v, &n) && n >= METRIC[m].min && (int)n <= METRIC[m].max * SCALE_STEP[i] / 100 &&
            (i == 0 || st->metric[m][0] >= 0)) st->metric[m][i] = (int)n;
        else ++*bad;
    }
}

// The parts whose `.checked` says ON: none of them may show an off drawing for it.
static int says_on(int part) {
    return part == USTYLE_CHECKBOX || part == USTYLE_RADIO || part == USTYLE_SWITCH || part == USTYLE_SEGMENT ||
           part == USTYLE_TOOL || part == USTYLE_TASK_BUTTON || part == USTYLE_START_BUTTON;
}

// Which state stands in for one the theme does not give, nearest first.
static const uint8_t STAND_IN[USTYLE_STATES] = {
    [UUI_STATE_REST] = 0, [UUI_STATE_HOVER] = 0, [UUI_STATE_PRESSED] = 0, [UUI_STATE_DISABLED] = 0,
    [USTYLE_CHECKED] = 0, [USTYLE_CHECKED | UUI_STATE_HOVER] = USTYLE_CHECKED,
    [USTYLE_CHECKED | UUI_STATE_PRESSED] = USTYLE_CHECKED, [USTYLE_CHECKED | UUI_STATE_DISABLED] = USTYLE_CHECKED,
};

static void read_part(struct ustyle *st, const struct lines *parts, int part, int *bad) {
    for (unsigned s = 0; s < USTYLE_STATES; s++) {
        char key[64];
        struct line l;
        snprintf(key, sizeof key, "%s%s", PART_NAME[part], STATE_NAME[s]);
        int there = find_line(parts, key, &l);
        if (!there && s == USTYLE_INACTIVE) {
            snprintf(key, sizeof key, "%s.inactive", PART_NAME[part]);
            there = find_line(parts, key, &l);
        }
        struct building b;
        memset(&b, 0, sizeof b);
        b.f.text = b.f.emboss = UUI_COLOR_UNSET;
        struct ustep *steps = 0;
        if (there && parse_face(st, parts, l, &b, 0) && (steps = malloc(sizeof *steps * (b.f.n ? b.f.n : 1u)))) {
            memcpy(steps, b.steps, sizeof *steps * b.f.n);
            b.f.steps = steps;
            st->face[part][s] = b.f;
            st->has[part][s] = st->own[part][s] = 1;
            continue;
        }
        if (there) ++*bad;
        // ...but never unticked for ticked: without a `.checked` of its own the
        // widget draws the ticked one itself.
        if (s == USTYLE_CHECKED && says_on(part)) continue;
        if (s && st->has[part][STAND_IN[s]]) {
            st->face[part][s] = st->face[part][STAND_IN[s]];
            st->has[part][s] = 1;
        }
    }
}

static const char *const SECTION[] = { "font", "metrics", "glyphs", "parts" };

struct text { char *p; int n, cap, failed; };
static void put(struct text *t, const char *s, uint32_t n) {   // a theme file is under 1 MB
    if (t->failed || !UGROW(t->p, t->cap, t->n + (int)n + 1)) { t->failed = 1; return; }
    memcpy(t->p + t->n, s, n);
    t->n += (int)n;
    t->p[t->n] = '\0';
}
static int put_line(const char *key, uint32_t klen, const char *v, uint32_t vlen, void *ctx) {
    put(ctx, key, klen);
    put(ctx, "=", 1);
    put(ctx, v, vlen);
    put(ctx, "\n", 1);
    return 0;
}

// The sections as one text: what a style is told apart by, and what a theme
// saved from it is given.
static char *source_text(const struct etc_config_buf *buf) {
    struct text t = { 0 };
    for (unsigned i = 0; i < sizeof SECTION / sizeof SECTION[0]; i++) {
        int before = t.n;
        char head[24];
        int n = snprintf(head, sizeof head, "\n[%s]\n", SECTION[i]);
        put(&t, head, (uint32_t)n);
        int empty = t.n;
        etc_config_buf_each_in(buf, SECTION[i], put_line, &t);
        if (!t.failed && t.n == empty) { t.n = before; if (t.p) t.p[t.n] = '\0'; }
    }
    if (t.failed || !t.n) { free(t.p); return 0; }
    return t.p;
}

static void compile(struct ustyle *st, const struct etc_config_buf *buf, int *rejected) {
    int bad = 0;
    struct { struct ustyle *st; int *bad; } gc = { st, &bad };
    etc_config_buf_each_in(buf, "glyphs", read_glyph, &gc);
    link_glyphs(st);
    struct lines metrics = { 0 }, parts = { 0 };
    etc_config_buf_each_in(buf, "metrics", keep_line, &metrics);
    etc_config_buf_each_in(buf, "parts", keep_line, &parts);
    for (int m = 0; m < USTYLE_METRIC_COUNT; m++) read_metric(st, &metrics, m, &bad);
    for (int p = 0; p < USTYLE_PART_COUNT; p++) read_part(st, &parts, p, &bad);
    free(metrics.e);
    free(parts.e);
    if (rejected) *rejected += bad;
}

const struct ustyle *ustyle_from_conf(const struct etc_config_buf *buf, const char *dir, int *rejected) {
    static struct ustyle *g_styles;
    char *src = source_text(buf);
    if (!src) return 0;
    for (struct ustyle *st = g_styles; st; st = st->next)
        if (!strcmp(st->src, src) && (!st->npic || !strcmp(st->dir, dir))) { free(src); return st; }

    struct ustyle *st = calloc(1, sizeof *st);
    if (!st) { free(src); return 0; }
    st->src = src;
    strlcpy(st->dir, dir, sizeof st->dir);
    compile(st, buf, rejected);
    st->next = g_styles;
    g_styles = st;
    return st;
}

// Empties `st` for another reading, its pictures kept: decoding one again
// for every step of a colour's drag is what a drag cannot afford.
static void empty(struct ustyle *st) {
    for (int p = 0; p < USTYLE_PART_COUNT; p++)
        for (unsigned s = 0; s < USTYLE_STATES; s++) if (st->own[p][s]) free((void *)st->face[p][s].steps);
    memset(st->face, 0, sizeof st->face);
    memset(st->has, 0, sizeof st->has);
    memset(st->own, 0, sizeof st->own);
    for (int i = 0; i < st->nglyph; i++) free(st->glyphs[i].runs);
    st->nglyph = 0;
    for (int i = 0; i < st->npic; i++) st->pics[i].used = 0;
    st->pics_read = 0;
    free(st->src);
    st->src = 0;
}

const struct ustyle *ustyle_work(const char *text, const char *dir, int *rejected) {
    static struct ustyle *w;
    struct etc_config_buf buf;
    if (rejected) *rejected = 0;
    if (!etc_config_buf_copy(&buf, text, (uint32_t)strlen(text), &uconf_mem)) return 0;
    char *src = source_text(&buf);
    if (src && (w || (w = calloc(1, sizeof *w)))) {
        empty(w);
        if (strcmp(w->dir, dir)) {
            for (int i = 0; i < w->npic; i++) if (w->pics[i].state > 0) uimg_free(&w->pics[i].im);
            w->npic = 0;
            strlcpy(w->dir, dir, sizeof w->dir);
        }
        w->src = src;
        compile(w, &buf, rejected);
    } else {
        free(src);
        src = 0;
    }
    etc_config_buf_free(&buf);
    return src ? w : 0;
}

const char *ustyle_source(const struct ustyle *st) { return st ? st->src : ""; }

const char *ustyle_pictures(const struct ustyle *st) {
    int used = 0;
    for (int i = 0; st && i < st->npic; i++) used |= st->pics[i].used;
    if (!used) return "";
    const char *slash = strrchr(st->dir, '/');
    return slash ? slash + 1 : st->dir;
}

int ustyle_copy_pictures(const struct ustyle *st, const char *dir) {
    int lost = 0;
    for (int i = 0; st && i < st->npic; i++) {
        char from[UTHEME_PATH_MAX + 64], to[UTHEME_PATH_MAX + 64];
        uint8_t *data = 0;
        size_t n = 0;
        snprintf(from, sizeof from, "%s/%s", st->dir, st->pics[i].name);
        snprintf(to, sizeof to, "%s/%s", dir, st->pics[i].name);
        if (ufile_slurp(from, PICTURE_FILE, &data, &n) != UFILE_OK || 
            ufile_replace(to, data, n, geteuid(), getegid(), 0644) != 0) lost++;
        free(data);
    }
    return lost;
}

// --- names (ui/ustyle_edit.h) --------------------------------------------

const char *ustyle_part_key(enum ustyle_part p) { return PART_NAME[p]; }
const char *ustyle_state_key(unsigned state) { return STATE_NAME[state]; }
const char *ustyle_metric_key(enum ustyle_metric m, int *min, int *max) {
    if (min) *min = METRIC[m].min;
    if (max) *max = METRIC[m].max;
    return METRIC[m].name;
}
int ustyle_scale_step(int i) { return i >= 0 && i < STEP_COUNT ? SCALE_STEP[i] : 0; }
int ustyle_says_on(enum ustyle_part p) { return says_on((int)p); }
int ustyle_stand_in(unsigned state) { return STAND_IN[state]; }
const char *ustyle_dir(const struct ustyle *st) { return st ? st->dir : ""; }

// --- asking ------------------------------------------------------------

static void read_picture(const struct ustyle *st, struct picture *p) {
    char path[UTHEME_PATH_MAX + 64];
    uint8_t *data = 0;
    size_t n = 0;
    struct uimg_info info;
    p->state = -1;
    if (!st->dir[0] || snprintf(path, sizeof path, "%s/%s", st->dir, p->name) >= (int)sizeof path) return;
    if (ufile_slurp(path, PICTURE_FILE, &data, &n) != UFILE_OK) return;
    // ITS SIZE BEFORE ITS PIXELS: a few bytes can claim a gigabyte.
    if (uimg_info(data, n, &info) == 0 && info.w > 0 && info.h > 0 && info.w <= PICTURE_MAX && info.h <= PICTURE_MAX &&
        uimg_decode(data, n, &p->im) == 0) p->state = 1;
    free(data);
}

// THE FIRST TIME A STYLE IS DRAWN WITH, not when it is read: Settings'
// gallery reads every theme there is. A face whose picture is missing is
// taken away again, so the widget draws itself.
static void read_pictures(struct ustyle *st) {
    st->pics_read = 1;
    for (int i = 0; i < st->npic; i++) if (!st->pics[i].state) read_picture(st, &st->pics[i]);
    for (int p = 0; p < USTYLE_PART_COUNT; p++)
        for (unsigned s = 0; s < USTYLE_STATES; s++)
            for (int k = 0; st->has[p][s] && k < st->face[p][s].n; k++) {
                const struct ustep *t = &st->face[p][s].steps[k];
                if (t->op != OP_IMAGE) continue;
                const struct picture *pic = &st->pics[t->ref];
                if (pic->state < 0 || t->at[0] + t->at[2] >= pic->im.w || t->at[1] + t->at[3] >= pic->im.h)
                    st->has[p][s] = 0;
            }
}

const struct ustyle_face *ustyle_face(enum ustyle_part part, unsigned state) {
    const struct ustyle *st = utheme_current()->style;
    if (!st) return 0;
    if (st->npic && !st->pics_read) read_pictures((struct ustyle *)st);
    return st->has[part][state] ? &st->face[part][state] : 0;
}

static int g_scale;   // ustyle_scale()'s, 0: the display's
static int style_pct(void) { return g_scale ? g_scale : ugfx_scale_pct(); }

int ustyle_scale(int pct) {
    int was = g_scale;
    g_scale = pct;
    return was;
}

int ustyle_fit(enum ustyle_metric m, int px) {
    int best = ugfx_scale_pct(), was = g_scale;
    for (int i = 0; i < STEP_COUNT; i++) {
        if (SCALE_STEP[i] <= best) continue;
        ustyle_scale(SCALE_STEP[i]);
        if (ustyle_metric(m, px + 1) <= px) best = SCALE_STEP[i];
    }
    ustyle_scale(was);
    return best;
}

int ustyle_metric(enum ustyle_metric m, int dflt) { return ustyle_metric_of(utheme_current()->style, m, dflt); }

int ustyle_metric_of(const struct ustyle *st, enum ustyle_metric m, int dflt) {
    if (!st || st->metric[m][0] < 0) return dflt;
    const int *v = st->metric[m];
    int pct = style_pct(), lo = 0, hi = 0;
    for (int i = 1; i < STEP_COUNT; i++) {
        if (v[i] < 0) continue;
        if (SCALE_STEP[i] <= pct) lo = i;
        else if (!hi) hi = i;
    }
    int from = SCALE_STEP[lo];
    // Between two given sizes, in proportion; past the last, grown from it.
    if (hi) {
        int span = SCALE_STEP[hi] - from;
        return (v[lo] * (SCALE_STEP[hi] - pct) + v[hi] * (pct - from) + span / 2) / span;
    }
    return (v[lo] * pct + from / 2) / from;
}

// --- painting ----------------------------------------------------------

static inline uint32_t ink(uint32_t c, uint32_t face) { return uui_color_resolve(c, face); }

static void draw_gradient(struct ugfx_surface *s, int x, int y, int w, int h, int r, uint32_t a, uint32_t b) {
    int max = (w < h ? w : h) / 2;
    if (r < 0 || r > max) r = max;
    for (int j = 0; j < h; j++) {
        uint32_t c = h > 1 ? ugfx_blend(a, b, (uint8_t)(j * 255 / (h - 1))) : a;
        int cy = j < r ? j : j >= h - r ? h - 1 - j : -1;
        if (cy < 0) { ugfx_fill_rect(s, x, y + j, w, 1, c); continue; }
        ugfx_fill_rect(s, x + r, y + j, w - 2 * r, 1, c);
        for (int px = 0; px < r; px++) {
            uint8_t cov = uui_arc_coverage(r, px, cy);
            if (!cov) continue;
            ugfx_blend_pixel(s, x + px, y + j, c, cov);
            ugfx_blend_pixel(s, x + w - 1 - px, y + j, c, cov);
        }
    }
}

// BY THE SCREEN'S OWN GRID, not the rect's: two pieces of one trough, drawn
// in two passes, meet without a seam.
static void draw_dither(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t a, uint32_t b) {
    ugfx_fill_rect(s, x, y, w, h, a);
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w, y1 = y + h;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (s->clip_active) {
        if (x0 < s->clip_x0) x0 = s->clip_x0;
        if (y0 < s->clip_y0) y0 = s->clip_y0;
        if (x1 > s->clip_x1) x1 = s->clip_x1;
        if (y1 > s->clip_y1) y1 = s->clip_y1;
    }
    for (int j = y0; j < y1; j++) {
        uint32_t *row = s->pixels + (size_t)j * (size_t)s->w;
        for (int i = x0 + ((x0 ^ j) & 1 ? 0 : 1); i < x1; i += 2) row[i] = b;
    }
}

static void draw_dots(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t c) {
    for (int i = 0; i < w; i += 2) ugfx_put_pixel(s, x + i, y, c);
    for (int i = (h - 1) & 1; i < w; i += 2) ugfx_put_pixel(s, x + i, y + h - 1, c);
    for (int j = 2; j < h - 1; j += 2) ugfx_put_pixel(s, x, y + j, c);
    for (int j = 1 + (w & 1); j < h - 1; j += 2) ugfx_put_pixel(s, x + w - 1, y + j, c);
}

// The drawing made for `pct`, or a whole multiple of one that is (the
// finer of two); else the nearest, which draw_glyph() stretches.
static const struct glyph *glyph_for(const struct ustyle *st, int ref, int pct) {
    const struct glyph *best = 0;
    int off = 0;
    for (int i = ref; i >= 0; i = st->glyphs[i].next) {
        const struct glyph *g = &st->glyphs[i];
        int k = (pct + g->pct / 2) / g->pct, d = abs(pct - g->pct * (k < 1 ? 1 : k));
        if (best && (d > off || (d == off && g->pct <= best->pct))) continue;
        best = g;
        off = d;
    }
    return best;
}

// WHOLE PIXELS AT ANY SCALE, never smoothed: every edge goes to the nearest
// pixel, so a drawing made for the scale is dot for dot. An offset is cut,
// not rounded -- a pressed glyph's one pixel is one until 200 %.
static void draw_glyph(struct ugfx_surface *s, const struct ustyle *st, int ref, int x, int y, int w, int h,
                       const int16_t *at, uint32_t c) {
    int pct = style_pct();
    const struct glyph *g = glyph_for(st, ref, pct);
    int of = g->pct;
#define EDGE(i) (((i) * pct * 2 + of) / (of * 2))
    int gx = x + (w - EDGE(g->w)) / 2 + at[0] * pct / 100, gy = y + (h - EDGE(g->h)) / 2 + at[1] * pct / 100;
    for (int i = 0; i < g->n; i++) {
        const struct run *r = &g->runs[i];
        int x0 = EDGE(r->x), y0 = EDGE(r->y);
        ugfx_fill_rect(s, gx + x0, gy + y0, EDGE(r->x + r->w) - x0, EDGE(r->y + 1) - y0, c);
    }
#undef EDGE
}

// Where destination pixel `i` of `n` comes from in `src` pixels: the two
// borders as they are, what is between them stretched.
static inline int nine(int i, int n, int src, int lo, int hi) {
    if (lo + hi > n) { lo = lo * n / (lo + hi); hi = n - lo; }   // a rect too small for both
    if (i < lo) return i;
    if (i >= n - hi) return src - (n - i);
    int mid = n - lo - hi, from = src - lo - hi;
    return lo + (from > 0 && mid > 0 ? (i - lo) * from / mid : 0);
}

static void draw_picture(struct ugfx_surface *s, const struct uimg *im, int x, int y, int w, int h, const int16_t *b) {
    static uint32_t *row;     // one stretched line, grown to the widest drawn
    static int cap;
    int y0 = 0, y1 = h;
    if (y < 0) y0 = -y;
    if (y + y1 > s->h) y1 = s->h - y;
    if (s->clip_active) {
        if (y + y0 < s->clip_y0) y0 = s->clip_y0 - y;
        if (y + y1 > s->clip_y1) y1 = s->clip_y1 - y;
    }
    if (y0 >= y1 || !UGROW(row, cap, w)) return;
    int have = -1;
    for (int j = y0; j < y1; j++) {
        int sy = nine(j, h, im->h, b[1], b[3]);
        if (sy != have) {
            const uint32_t *src = im->px + (size_t)sy * (size_t)im->w;
            for (int i = 0; i < w; i++) row[i] = src[nine(i, w, im->w, b[0], b[2])];
            have = sy;
        }
        if (im->has_alpha) ugfx_blit_alpha(s, x, y + j, w, 1, row, w);
        else ugfx_blit(s, x, y + j, w, 1, row, w);
    }
}

// Windows' separator: two lines side by side, across the middle of the rect
// the long way.
static void draw_rule(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t a, uint32_t b) {
    if (w >= h) {
        ugfx_fill_rect(s, x, y + h / 2 - 1, w, 1, a);
        ugfx_fill_rect(s, x, y + h / 2, w, 1, b);
    } else {
        ugfx_fill_rect(s, x + w / 2 - 1, y, 1, h, a);
        ugfx_fill_rect(s, x + w / 2, y, 1, h, b);
    }
}

// A property sheet's tab: two light lines at the left and top, its two top
// corners cut, two dark ones at the right, and OPEN AT THE FOOT, where the page is. Its
// ground is the tab's own colour, inside the cut corners.
static void draw_tab(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t face,
                     uint32_t lit, uint32_t light, uint32_t shade, uint32_t dark) {
    if (w < 6 || h < 3) return;
    ugfx_fill_rect(s, x + 1, y + 1, w - 2, h - 1, face);
    ugfx_fill_rect(s, x + 1, y + 2, 1, h - 2, light);
    ugfx_fill_rect(s, x + 2, y + 1, w - 4, 1, light);
    ugfx_fill_rect(s, x, y + 2, 1, h - 2, lit);
    ugfx_put_pixel(s, x + 1, y + 1, lit);
    ugfx_fill_rect(s, x + 2, y, w - 4, 1, lit);
    ugfx_put_pixel(s, x + w - 2, y + 1, dark);
    ugfx_fill_rect(s, x + w - 2, y + 2, 1, h - 2, shade);
    ugfx_fill_rect(s, x + w - 1, y + 2, 1, h - 2, dark);
}

// A group box's line: a rect, and the same one again a pixel down and right.
static void draw_etch(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t a, uint32_t b) {
    ugfx_draw_rect(s, x + 1, y + 1, w - 1, h - 1, b);
    ugfx_draw_rect(s, x, y, w - 1, h - 1, a);
}

// A slider's thumb, its foot a point: two light lines at the left and top,
// two dark ones at the right. An odd width gives the point one pixel.
static void draw_pointer(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t face,
                         uint32_t lit, uint32_t light, uint32_t shade, uint32_t dark, uint32_t dither) {
    int foot = (w - 1) / 2, body = h - foot;
    if (w < 5 || body < 2) return;
    for (int j = 0; j < h; j++) {
        int in = j < body ? 0 : j - body + 1, l = x + in, r = x + w - 1 - in;
        if (r > l + 1) {
            if (j < 2) ugfx_fill_rect(s, l + 1, y + j, r - l - 1, 1, j ? light : lit);
            else       draw_dither(s, l + 1, y + j, r - l - 1, 1, face, dither);
        }
        if (l < r) ugfx_put_pixel(s, l, y + j, lit);
        if (j && r - 2 > l) ugfx_put_pixel(s, l + 1, y + j, light);
        if (j && r - 1 > l) ugfx_put_pixel(s, r - 1, y + j, shade);
        ugfx_put_pixel(s, r, y + j, dark);
    }
}

// A progress bar's blocks: two thirds as wide as high, two pixels apart, the
// last one whole or cut only by the clip.
static void draw_blocks(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t c) {
    int bw = h * 2 / 3 > 2 ? h * 2 / 3 : 2;
    for (int i = 0; i < w; i += bw + 2) ugfx_fill_rect(s, x + i, y, bw, h, c);
}

void ustyle_draw(struct ugfx_surface *s, const struct ustyle_face *f, int x, int y, int w, int h, uint32_t face) {
    for (int k = 0; k < f->n; k++) {
        const struct ustep *t = &f->steps[k];
        int in = t->inset, X = x + in, Y = y + in, W = w - 2 * in, H = h - 2 * in;
        if (W <= 0 || H <= 0) continue;
        uint32_t a = ink(t->a, face), b = ink(t->b, face);
        switch (t->op) {
        case OP_FILL:     ugfx_fill_rect(s, X, Y, W, H, a); break;
        case OP_LINE:     ugfx_draw_rect(s, X, Y, W, H, a); break;
        case OP_ROUND:    uui_fill_round_rect(s, X, Y, W, H, t->r == UUI_CAPSULE ? UUI_CAPSULE : ugfx_px(t->r), a); break;
        case OP_GRADIENT: draw_gradient(s, X, Y, W, H, t->r == UUI_CAPSULE ? UUI_CAPSULE : ugfx_px(t->r), a, b); break;
        case OP_DITHER:   draw_dither(s, X, Y, W, H, a, b); break;
        case OP_DOTS:     draw_dots(s, X, Y, W, H, a); break;
        case OP_BEVEL:
            // The bottom and right own the two corners they share with the
            // top and left, as Windows' DrawEdge() leaves them.
            ugfx_fill_rect(s, X, Y, W - 1, 1, a);
            ugfx_fill_rect(s, X, Y + 1, 1, H - 2, a);
            ugfx_fill_rect(s, X, Y + H - 1, W, 1, b);
            ugfx_fill_rect(s, X + W - 1, Y, 1, H - 1, b);
            break;
        case OP_GLYPH:    draw_glyph(s, t->st, t->ref, X, Y, W, H, t->at, a); break;
        case OP_RULE:     draw_rule(s, X, Y, W, H, a, b); break;
        case OP_TAB:      draw_tab(s, X, Y, W, H, face, a, b, ink(t->c, face), ink(t->d, face)); break;
        case OP_BLOCKS:   draw_blocks(s, X, Y, W, H, a); break;
        case OP_ETCH:     draw_etch(s, X, Y, W, H, a, b); break;
        case OP_POINTER:  draw_pointer(s, X, Y, W, H, face, a, b, ink(t->c, face), ink(t->d, face), ink(t->e, face)); break;
        case OP_IMAGE:    draw_picture(s, &t->st->pics[t->ref].im, X, Y, W, H, t->at); break;
        }
    }
}

void ustyle_draw_text(struct ugfx_surface *s, const struct ustyle_face *f, int x, int y, int w,
                      const char *text, uint32_t fg) {
    if (f->emboss != UUI_COLOR_UNSET)
        ugfx_draw_string_clipped(s, x + 1, y + 1, w, text, ink(f->emboss, fg), UGFX_TRANSPARENT);
    ugfx_draw_string_clipped(s, x, y, w, text, ink(f->text, fg), UGFX_TRANSPARENT);
}

void ustyle_draw_label(struct ugfx_surface *s, const struct ustyle_face *f, int x, int y, int w, int h,
                       const char *label, uint32_t fg) {
    if (!label) return;
    int tx = x + (w - ugfx_text_width(label)) / 2 + f->nudge, ty = y + (h - ugfx_char_h()) / 2 + f->nudge;
    ustyle_draw_text(s, f, tx, ty, x + w - tx, label, fg);
}
