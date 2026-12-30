// See ustyle_edit.h.
#include "ui/ustyle_edit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uconf.h"
#include "etc_config.h"
#include "kappend.h"
#include "knum.h"
#include "ui/utheme_file.h"

// --- the text ------------------------------------------------------------

int ustyle_doc_set(struct ustyle_doc *d, const char *text) {
    char *copy = strdup(text);
    if (!copy) return 0;
    free(d->text);
    d->text = copy;
    return 1;
}

void ustyle_doc_free(struct ustyle_doc *d) {
    free(d->text);
    d->text = 0;
}

// The document as the reader's buffer, borrowed: nothing is copied or freed.
static struct etc_config_buf borrowed(const struct ustyle_doc *d) {
    return (struct etc_config_buf){ .data = d->text, .size = d->text ? (uint32_t)strlen(d->text) : 0, .valid = d->text != 0 };
}

struct found { const char *key; size_t len; char *value; };
static int find(const char *key, uint32_t klen, const char *v, uint32_t vlen, void *ctx) {
    struct found *f = ctx;
    if (klen != f->len || memcmp(key, f->key, klen)) return 0;
    if ((f->value = malloc(vlen + 1u))) {
        memcpy(f->value, v, vlen);
        f->value[vlen] = '\0';
    }
    return 1;
}

char *ustyle_doc_get(const struct ustyle_doc *d, const char *section, const char *key) {
    struct etc_config_buf buf = borrowed(d);
    struct found f = { key, strlen(key), 0 };
    if (buf.valid) etc_config_buf_each_in(&buf, section, find, &f);
    return f.value;
}

int ustyle_doc_put(struct ustyle_doc *d, const char *section, const char *key, const char *value) {
    char *was = ustyle_doc_get(d, section, key);
    int same = was && value ? !strcmp(was, value) : !was && !value;
    free(was);
    if (same) return 0;
    uint32_t len = 0;
    char *text = etc_config_buf_set_alloc(d->text, (uint32_t)strlen(d->text), section, key, value, &uconf_mem, &len);
    if (!text) return 0;
    free(d->text);
    d->text = text;
    return 1;
}

struct naming { void (*each)(void *, const char *); void *ctx; };
static int name_one(const char *key, uint32_t klen, const char *v, uint32_t vlen, void *ctx) {
    (void)v; (void)vlen;
    struct naming *n = ctx;
    char name[64];
    if (klen >= sizeof name || memchr(key, '@', klen)) return 0;
    memcpy(name, key, klen);
    name[klen] = '\0';
    n->each(n->ctx, name);
    return 0;
}

void ustyle_doc_names(const struct ustyle_doc *d, const char *section, void (*each)(void *ctx, const char *name), void *ctx) {
    struct etc_config_buf buf = borrowed(d);
    struct naming n = { each, ctx };
    if (buf.valid) etc_config_buf_each_in(&buf, section, name_one, &n);
}

void ustyle_line_key(enum ustyle_part p, unsigned state, char *out, size_t cap) {
    snprintf(out, cap, "%s%s", ustyle_part_key(p),
             p == USTYLE_WINDOW && state == USTYLE_INACTIVE ? ".inactive" : ustyle_state_key(state));
}

// --- a line's layers -------------------------------------------------------

enum { K_FILL, K_LINE, K_ROUND, K_GRADIENT, K_BEVEL, K_DITHER, K_DOTS, K_RULE, K_TAB, K_BLOCKS, K_ETCH, K_POINTER,
       K_GLYPH, K_IMAGE, K_AS, K_TEXT, K_EMBOSS, K_NUDGE, K_BOLD, K_COUNT };
#define IN ULAYER_HAS_INSET

const struct ulayer_kind ulayer_kinds[] = {
    [K_FILL]     = { "fill", "Fill", IN, 1, 0, { "Colour" } },
    [K_LINE]     = { "line", "Outline", IN, 1, 0, { "Colour" } },
    [K_ROUND]    = { "round", "Rounded fill", IN | ULAYER_HAS_CORNER, 1, 0, { "Colour" } },
    [K_GRADIENT] = { "gradient", "Gradient", IN | ULAYER_HAS_CORNER, 2, 0, { "Top", "Bottom" } },
    [K_BEVEL]    = { "bevel", "Bevel", IN, 2, 0, { "Top and left", "Bottom, right" } },
    [K_DITHER]   = { "dither", "Checkerboard", IN, 2, 0, { "One dot", "The next" } },
    [K_DOTS]     = { "dots", "Dotted outline", IN, 1, 0, { "Colour" } },
    [K_RULE]     = { "rule", "Double line", IN, 2, 0, { "Upper", "Lower" } },
    [K_TAB]      = { "tab", "Tab edge", IN, 4, 0, { "Light edge", "Inner light", "Shade", "Dark edge" } },
    [K_BLOCKS]   = { "blocks", "Progress blocks", IN, 1, 0, { "Colour" } },
    [K_ETCH]     = { "etch", "Etched frame", IN, 2, 0, { "Dark line", "Light line" } },
    [K_POINTER]  = { "pointer", "Slider pointer", IN, 5, 1, { "Lit edge", "Inner light", "Shade", "Dark edge", "Dots over it" } },
    [K_GLYPH]    = { "glyph", "Glyph", IN | ULAYER_HAS_GLYPH, 1, 0, { "Colour" } },
    [K_IMAGE]    = { "image", "Picture", IN | ULAYER_HAS_IMAGE, 0, 0, { 0 } },
    [K_AS]       = { "as", "Same as", ULAYER_HAS_PART, 0, 0, { 0 } },
    [K_TEXT]     = { "text", "Label colour", 0, 1, 0, { "Colour" } },
    [K_EMBOSS]   = { "emboss", "Label's light edge", 0, 1, 0, { "Colour" } },
    [K_NUDGE]    = { "nudge", "Label moves", ULAYER_HAS_NUDGE, 0, 0, { 0 } },
    [K_BOLD]     = { "bold", "Bold label", 0, 0, 0, { 0 } },
};
const int ulayer_kind_count = K_COUNT;

int ulayer_kind_find(const char *word) {
    for (int k = 0; k < K_COUNT; k++) if (!strcmp(ulayer_kinds[k].word, word)) return k;
    return -1;
}

static int colour_word(const char *w) {
    uint32_t c;
    if (utheme_parse_colour(w, &c) || !strcmp(w, "face")) return 1;
    for (int r = 0; r < utheme_role_count; r++) if (!strcmp(w, utheme_roles[r].key)) return 1;
    return 0;
}

static int number(const char *w, int lo, int hi, int *out) {
    uint32_t v;
    int neg = w[0] == '-';
    if (!k_parse_u32(w + neg, &v) || v > 4096) return 0;
    *out = neg ? -(int)v : (int)v;
    return *out >= lo && *out <= hi;
}

// The words of one layer, up to a `+` or the end.
#define WORDS 12
struct words { char w[WORDS][64]; int n, at; };
static const char *next(struct words *w) { return w->at < w->n ? w->w[w->at++] : ""; }

// 1 a layer's words read, 0 the line is over, -1 a word or a layer too long.
static int split(const char **p, struct words *w) {
    w->n = w->at = 0;
    for (;;) {
        while (**p == ' ' || **p == '\t') ++*p;
        if (!**p || **p == '+') return 1;
        size_t n = strcspn(*p, " \t+");
        if (w->n == WORDS || n >= sizeof w->w[0]) return -1;
        memcpy(w->w[w->n], *p, n);
        w->w[w->n++][n] = '\0';
        *p += n;
    }
}

static int one_layer(struct words *w, struct ulayer *l) {
    memset(l, 0, sizeof *l);
    const char *word = next(w);
    if (!strcmp(word, "inset")) {
        if (!number(next(w), 0, 32, &l->inset)) return 0;
        word = next(w);
    }
    int rounded = !strcmp(word, "round"), capsule = !strcmp(word, "capsule");
    if (rounded && !number(next(w), 0, 64, &l->corner)) return 0;
    if (capsule) l->corner = ULAYER_CAPSULE;
    if (rounded || capsule) {
        word = "round";
        if (w->at < w->n && !strcmp(w->w[w->at], "gradient")) word = next(w);
    }
    if ((l->kind = ulayer_kind_find(word)) < 0) return 0;
    const struct ulayer_kind *k = &ulayer_kinds[l->kind];
    int v;
    if (k->has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) {
        if (w->at == w->n) return 0;
        strlcpy(l->name, next(w), sizeof l->name);
    }
    if ((k->has & ULAYER_HAS_NUDGE) && !number(next(w), 0, 4, &l->nudge)) return 0;
    for (int i = 0; i < k->colours; i++) {
        if (w->at == w->n && i >= k->colours - k->optional) break;
        const char *c = next(w);
        if (!colour_word(c)) return 0;
        strlcpy(l->colour[i], c, sizeof l->colour[i]);
    }
    if (!(k->has & ULAYER_HAS_INSET)) l->inset = 0;   // taken by the engine, and means nothing
    int offsets = k->has & ULAYER_HAS_IMAGE ? 4 : (k->has & ULAYER_HAS_GLYPH) && w->at < w->n ? 2 : 0;
    for (int i = 0; i < offsets; i++) {
        if (!number(next(w), offsets == 4 ? 0 : -64, offsets == 4 ? 256 : 64, &v)) return 0;
        l->at[i] = (int16_t)v;
    }
    return w->at == w->n;
}

int ulayer_parse(const char *line, struct ulayer *out, int cap) {
    struct words w;
    for (int n = 0;;) {
        if (n == cap || split(&line, &w) < 0 || !w.n || !one_layer(&w, &out[n])) return -1;
        n++;
        if (!*line) return n;
        line++;   // the `+`
    }
}

int ulayer_format(const struct ulayer *l, int n, char *out, size_t cap) {
    struct k_text t;
    k_text_init(&t, out, cap);
    for (int i = 0; i < n; i++, l++) {
        const struct ulayer_kind *k = &ulayer_kinds[l->kind];
        if (i) k_append(&t, " + ");
        if (l->inset && (k->has & ULAYER_HAS_INSET)) k_append(&t, "inset %d ", l->inset);
        // A gradient without a corner is `gradient A B`; a rounded fill always says its own.
        int corner = (k->has & ULAYER_HAS_CORNER) && (l->corner || l->kind == K_ROUND);
        if (corner && l->corner == ULAYER_CAPSULE) k_append(&t, "capsule");
        else if (corner) k_append(&t, "round %d", l->corner);
        if (!corner || l->kind != K_ROUND) k_append(&t, "%s%s", corner ? " " : "", k->word);
        if (k->has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) k_append(&t, " %s", l->name);
        if (k->has & ULAYER_HAS_NUDGE) k_append(&t, " %d", l->nudge);
        for (int c = 0; c < k->colours; c++) if (l->colour[c][0]) k_append(&t, " %s", l->colour[c]);
        if ((k->has & ULAYER_HAS_GLYPH) && (l->at[0] || l->at[1])) k_append(&t, " %d %d", l->at[0], l->at[1]);
        if (k->has & ULAYER_HAS_IMAGE) k_append(&t, " %d %d %d %d", l->at[0], l->at[1], l->at[2], l->at[3]);
    }
    return n > 0 && !t.cut;
}

void ulayer_init(struct ulayer *l, int kind) {
    static const char *const START[] = { "FFFFFF", "808080", "808080", "000000", "" };
    memset(l, 0, sizeof *l);
    l->kind = kind;
    const struct ulayer_kind *k = &ulayer_kinds[kind];
    for (int i = 0; i < k->colours - k->optional; i++) strlcpy(l->colour[i], START[i], sizeof l->colour[i]);
    if (kind == K_FILL || kind == K_ROUND) strlcpy(l->colour[0], "face", sizeof l->colour[0]);
    else if (k->colours == 1) strlcpy(l->colour[0], kind == K_TEXT || kind == K_GLYPH ? "text" : "outline", sizeof l->colour[0]);
    if (k->has & ULAYER_HAS_CORNER) l->corner = 4;
    if (k->has & ULAYER_HAS_NUDGE) l->nudge = 1;
}

void ulayer_change(struct ulayer *l, int kind) {
    struct ulayer was = *l;
    const struct ulayer_kind *a = &ulayer_kinds[was.kind], *b = &ulayer_kinds[kind];
    ulayer_init(l, kind);
    if (a->has & b->has & ULAYER_HAS_INSET) l->inset = was.inset;
    if (a->has & b->has & ULAYER_HAS_CORNER) l->corner = was.corner;
    for (int i = 0; i < a->colours && i < b->colours; i++)
        if (was.colour[i][0]) strlcpy(l->colour[i], was.colour[i], sizeof l->colour[i]);
}

void ulayer_describe(const struct ulayer *l, char *out, size_t cap) {
    const struct ulayer_kind *k = &ulayer_kinds[l->kind];
    struct k_text t;
    k_text_init(&t, out, cap);
    k_append(&t, "%s", k->label);
    if (k->has & ULAYER_HAS_NUDGE) k_append(&t, " %d px", l->nudge);
    if (k->has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) k_append(&t, " %s", l->name);
    if (l->inset) k_append(&t, ", %d px in", l->inset);
}

uint32_t ulayer_colour(const struct utheme *t, const char *word, uint32_t face) {
    uint32_t c;
    if (utheme_parse_colour(word, &c)) return c;
    for (int r = 0; r < utheme_role_count; r++)
        if (!strcmp(word, utheme_roles[r].key)) return *utheme_role_ptr((struct utheme *)t, r);
    return face;
}

// --- what a person is shown ------------------------------------------------

#define ST(s)   (1u << (s))
#define REST    ST(UUI_STATE_REST)
#define HOVER   ST(UUI_STATE_HOVER)
#define PRESSED ST(UUI_STATE_PRESSED)
#define OFF     ST(UUI_STATE_DISABLED)
#define ON      ST(USTYLE_CHECKED)
#define PUSH    (REST | HOVER | PRESSED | OFF)
#define TICK    (PUSH | PUSH << USTYLE_CHECKED)

const struct ustyle_part_info ustyle_parts[USTYLE_PART_COUNT] = {
    { USTYLE_BUTTON, "Buttons and boxes", "Button", PUSH },
    { USTYLE_BUTTON_DEFAULT, "Buttons and boxes", "Default button", PUSH },
    { USTYLE_CHECKBOX, "Buttons and boxes", "Check box", TICK },
    { USTYLE_RADIO, "Buttons and boxes", "Radio button", TICK },
    { USTYLE_SWITCH, "Buttons and boxes", "Switch", TICK },
    { USTYLE_SEGMENT, "Buttons and boxes", "Segmented button", TICK },
    { USTYLE_TOOL, "Buttons and boxes", "Toolbar button", TICK },
    { USTYLE_FOCUS, "Buttons and boxes", "Focus mark", REST | ON },
    { USTYLE_FIELD, "Fields", "Field", REST | OFF },
    { USTYLE_DROPDOWN_ARROW, "Fields", "Drop-down arrow", PUSH },
    { USTYLE_SPIN_UP, "Fields", "Number up", PUSH },
    { USTYLE_SPIN_DOWN, "Fields", "Number down", PUSH },
    { USTYLE_SLIDER_TRACK, "Sliders and progress", "Slider groove", REST | OFF },
    { USTYLE_SLIDER_THUMB, "Sliders and progress", "Slider thumb", PUSH },
    { USTYLE_PROGRESS, "Sliders and progress", "Progress trough", REST },
    { USTYLE_PROGRESS_BAR, "Sliders and progress", "Progress bar", REST },
    { USTYLE_SCROLL_TRACK, "Scroll bars", "Trough", REST },
    { USTYLE_SCROLL_THUMB, "Scroll bars", "Thumb", REST | PRESSED },
    { USTYLE_SCROLL_UP, "Scroll bars", "Arrow up", PUSH },
    { USTYLE_SCROLL_DOWN, "Scroll bars", "Arrow down", PUSH },
    { USTYLE_SCROLL_LEFT, "Scroll bars", "Arrow left", PUSH },
    { USTYLE_SCROLL_RIGHT, "Scroll bars", "Arrow right", PUSH },
    { USTYLE_ROW, "Lists and pages", "List row", REST | HOVER | ON },
    { USTYLE_LIST, "Lists and pages", "List frame", REST },
    { USTYLE_HEADER, "Lists and pages", "Column title", REST },
    { USTYLE_TAB, "Lists and pages", "Tab", REST | HOVER | PRESSED | ON },
    { USTYLE_TAB_LINE, "Lists and pages", "Line under the tabs", REST },
    { USTYLE_GROUP, "Lists and pages", "Group box", REST },
    { USTYLE_STATUS, "Lists and pages", "Status bar pane", REST },
    { USTYLE_TOOLTIP, "Lists and pages", "Tooltip", REST },
    { USTYLE_MENU, "Menus", "Menu", REST },
    { USTYLE_MENU_TITLE, "Menus", "Menu bar title", REST | HOVER | PRESSED },
    { USTYLE_MENU_ITEM, "Menus", "Menu row", REST | HOVER | OFF },
    { USTYLE_MENU_RULE, "Menus", "Separator", REST },
    { USTYLE_MENU_CHECK, "Menus", "Tick", REST | HOVER | OFF },
    { USTYLE_MENU_ARROW, "Menus", "Submenu arrow", REST | HOVER | OFF },
    { USTYLE_WINDOW, "Windows", "Window frame", REST | OFF },
    { USTYLE_CAPTION_MIN, "Windows", "Minimize button", PUSH },
    { USTYLE_CAPTION_MAX, "Windows", "Maximize button", PUSH },
    { USTYLE_CAPTION_RESTORE, "Windows", "Restore button", PUSH },
    { USTYLE_CAPTION_CLOSE, "Windows", "Close button", PUSH },
    { USTYLE_TASKBAR, "Taskbar and Start", "Taskbar", REST },
    { USTYLE_TASK_BUTTON, "Taskbar and Start", "Window's button", TICK & ~(OFF | OFF << USTYLE_CHECKED) },
    { USTYLE_TASK_PIN, "Taskbar and Start", "Pinned app", REST | HOVER | PRESSED },
    { USTYLE_START_BUTTON, "Taskbar and Start", "Start button", TICK & ~(OFF | OFF << USTYLE_CHECKED) },
    { USTYLE_TRAY, "Taskbar and Start", "Tray box", REST },
    { USTYLE_START_SIDE, "Taskbar and Start", "Start menu band", REST },
};

const char *ustyle_state_label(enum ustyle_part p, unsigned state) {
    static const char *const PLAIN[USTYLE_STATES] = { "Normal", "Pointed at", "Pressed", "Disabled",
                                                      "On", "On, pointed at", "On, pressed", "On, disabled" };
    if (state == USTYLE_INACTIVE && p == USTYLE_WINDOW) return "Behind others";
    if (state == USTYLE_CHECKED && (p == USTYLE_ROW || p == USTYLE_FOCUS)) return "Chosen row";
    if (state == USTYLE_CHECKED && (p == USTYLE_TAB || p == USTYLE_TASK_BUTTON)) return "In front";
    if (state == USTYLE_CHECKED && p == USTYLE_START_BUTTON) return "Menu open";
    return PLAIN[state];
}

const struct ustyle_metric_info ustyle_metrics[USTYLE_METRIC_COUNT] = {
    [USTYLE_M_FRAME] = { "Window border", USTYLE_WINDOW, 1 },
    [USTYLE_M_FRAME_FIXED] = { "Dialog border", USTYLE_WINDOW, 1 },
    [USTYLE_M_TITLEBAR] = { "Title bar height", USTYLE_CAPTION_CLOSE, 32 },
    [USTYLE_M_CAPTION_W] = { "Title button width", USTYLE_CAPTION_CLOSE, 36 },
    [USTYLE_M_CAPTION_H] = { "Title button height", USTYLE_CAPTION_CLOSE, 30 },
    [USTYLE_M_CAPTION_GAP] = { "Gap before Close", USTYLE_CAPTION_CLOSE, 0 },
    [USTYLE_M_CHECKBOX] = { "Check box", USTYLE_CHECKBOX, 16 },
    [USTYLE_M_RADIO] = { "Radio button", USTYLE_RADIO, 16 },
    [USTYLE_M_CONTROL] = { "Control height", USTYLE_BUTTON, 32 },
    [USTYLE_M_FIELD_FRAME] = { "Field border", USTYLE_FIELD, 1 },
    [USTYLE_M_ARROW] = { "Field's button width", USTYLE_DROPDOWN_ARROW, 16 },
    [USTYLE_M_FOCUS_IN] = { "Focus mark inset", USTYLE_FOCUS, 2 },
    [USTYLE_M_SCROLLBAR] = { "Scroll bar width", USTYLE_SCROLL_THUMB, 12 },
    [USTYLE_M_SLIDER_W] = { "Slider thumb width", USTYLE_SLIDER_THUMB, 16 },
    [USTYLE_M_SLIDER_H] = { "Slider thumb height", USTYLE_SLIDER_THUMB, 16 },
    [USTYLE_M_PROGRESS_FRAME] = { "Progress border", USTYLE_PROGRESS, 1 },
    [USTYLE_M_TAB_RAISE] = { "Front tab's rise", USTYLE_TAB, 0 },
    [USTYLE_M_MENU_FRAME] = { "Menu border", USTYLE_MENU, 4 },
    [USTYLE_M_TASKBAR_FRAME] = { "Taskbar border", USTYLE_TASKBAR, 1 },
    [USTYLE_M_TASK_BUTTON_W] = { "Window button width", USTYLE_TASK_BUTTON, 168 },
    [USTYLE_M_START_SIDE] = { "Start menu band", USTYLE_START_SIDE, 24 },
};

// `left` bounds the lines read: `as` naming lines of `as` is a tree.
static int leads(const struct ustyle_doc *d, const char *from, const char *key, int *left) {
    if (!strcmp(from, key)) return 1;
    if (--*left < 0) return 1;      // a loop of others', or too many to draw
    char *line = ustyle_doc_get(d, "parts", from);
    const char *p = line;
    struct words w;
    struct ulayer l;
    int found = 0;
    while (p && !found && split(&p, &w) > 0 && w.n && one_layer(&w, &l)) {
        if (ulayer_kinds[l.kind].has & ULAYER_HAS_PART) found = leads(d, l.name, key, left);
        if (!*p) break;
        p++;    // the `+`
    }
    free(line);
    return found;
}

int ustyle_doc_leads(const struct ustyle_doc *d, const char *from, const char *key) {
    int left = 64;
    return leads(d, from, key, &left);
}
