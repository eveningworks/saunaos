// A theme's drawing as something to change (ui/ustyle_edit.h): every line of every shipped theme is taken
// apart into layers and put together again as it was; each kind of layer the editor can add is one the
// ENGINE takes, so the two parsers cannot drift; a line written or taken out changes that line alone; and
// the working copy is the same memory however often it is read, draws what its text says, and is never the
// style a theme that was only loaded holds.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uitest.h"
#include "ui/ustyle.h"
#include "ui/ustyle_edit.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"

static int g_lines, g_bad;
static char g_first[200];
static const struct ustyle_doc *g_of;
static void round_trip(void *ctx, const char *key) {
    (void)ctx;
    char *line = ustyle_doc_get(g_of, "parts", key), back[512] = "";
    struct ulayer l[ULAYER_MAX];
    int n = line ? ulayer_parse(line, l, ULAYER_MAX) : -1;
    g_lines++;
    if (n < 1 || !ulayer_format(l, n, back, sizeof back) || strcmp(back, line))
        if (!g_bad++) snprintf(g_first, sizeof g_first, "%s: `%s` came back `%s` (%d layers)", key, line ? line : "", back, n);
    free(line);
}

static void shipped(void) {
    static const char *const STEM[] = { "light", "dark", "paper", "high-contrast", "classic-95" };
    for (unsigned i = 0; i < sizeof STEM / sizeof STEM[0]; i++) {
        struct utheme t;
        utest_checkf(utheme_load(STEM[i], &t, 0), "%s loads", STEM[i]);
        struct ustyle_doc d = { 0 };
        ustyle_doc_set(&d, ustyle_source(t.style));
        g_of = &d;
        g_lines = g_bad = 0;
        ustyle_doc_names(&d, "parts", round_trip, 0);
        char what[80];
        snprintf(what, sizeof what, "%s: its %d lines come back as written", STEM[i], g_lines);
        utest_check_detail(!g_bad && (g_lines > 60) == !strcmp(STEM[i], "classic-95"), what, g_first);
        ustyle_doc_free(&d);
    }
}

// Forms no shipped theme uses.
static void forms(void) {
    static const char *const OK[] = { "round 4 accent", "round 0 face", "capsule FFFFFF", "round 6 gradient FFFFFF 000000",
        "capsule gradient accent face", "gradient FFFFFF 000000", "inset 3 capsule gradient 010203 040506",
        "image frame.qoi 6 28 6 6 + text 000000", "glyph tick 000000 -1 2", "pointer 1A1A1A 222222 333333 444444 555555",
        "as button.pressed + bold + nudge 4" };
    static const char *const NO[] = { "", " ", "fill", "fill 12345", "fill face +", "+ fill face", "bevel FFFFFF",
        "fill face face", "inset 99 fill face", "nudge 9", "wobble FFFFFF", "image frame.qoi 1 2 3", "glyph tick", "round accent" };
    for (unsigned i = 0; i < sizeof OK / sizeof OK[0]; i++) {
        struct ulayer l[ULAYER_MAX];
        char back[256] = "";
        int n = ulayer_parse(OK[i], l, ULAYER_MAX);
        utest_checkf(n > 0 && ulayer_format(l, n, back, sizeof back) && !strcmp(back, OK[i]), "`%s` round trips (`%s`)", OK[i], back);
    }
    int taken = 0;
    struct ulayer l[ULAYER_MAX];
    for (unsigned i = 0; i < sizeof NO / sizeof NO[0]; i++)
        if (ulayer_parse(NO[i], l, ULAYER_MAX) >= 0) { taken++; utest_checkf(0, "`%s` is refused", NO[i]); }
    utest_check(!taken, "thirteen lines that are none are refused");
}

// What the editor writes for a new layer of each kind, and after changing one kind into every other.
static void every_kind(void) {
    int refused = 0;
    char first[200] = "";
    for (int from = -1; from < ulayer_kind_count; from++)
        for (int k = 0; k < ulayer_kind_count; k++) {
            struct ulayer l;
            ulayer_init(&l, from < 0 ? k : from);
            ulayer_change(&l, k);
            if (ulayer_kinds[k].has & ULAYER_HAS_GLYPH) strlcpy(l.name, "tick", sizeof l.name);
            if (ulayer_kinds[k].has & ULAYER_HAS_IMAGE) strlcpy(l.name, "a.qoi", sizeof l.name);
            if (ulayer_kinds[k].has & ULAYER_HAS_PART) strlcpy(l.name, "field", sizeof l.name);
            char line[200], text[400];
            int bad = 0;
            ulayer_format(&l, 1, line, sizeof line);
            snprintf(text, sizeof text, "\n[glyphs]\ntick=x.x\n\n[parts]\nfield=fill face\nbutton=%s\n", line);
            const struct ustyle *st = ustyle_work(text, "", &bad);
            if ((!st || bad) && !refused++) strlcpy(first, line, sizeof first);
        }
    utest_check_detail(!refused, "every kind of layer, new or changed from another, is one the engine takes", first);
}

static uint32_t g_px[40 * 20];
static struct ugfx_surface g_s = { .pixels = g_px, .w = 40, .h = 20 };
static uint32_t drawn(const struct ustyle *st, enum ustyle_part p, unsigned state) {
    struct utheme t;
    utheme_default(&t);
    t.style = st;
    memset(g_px, 0, sizeof g_px);
    utheme_push(&t);
    const struct ustyle_face *f = ustyle_face(p, state);
    if (f) ustyle_draw(&g_s, f, 0, 0, 40, 20, 0x123456);
    utheme_pop();
    return f ? g_px[10 * 40 + 20] & 0xFFFFFF : 0xDEAD;
}

static void working(void) {
    struct utheme t;
    utheme_load("classic-95", &t, 0);
    struct ustyle_doc d = { 0 };
    ustyle_doc_set(&d, ustyle_source(t.style));
    const struct ustyle *a = ustyle_work(d.text, "", 0);
    utest_check(a && a != t.style && !strcmp(ustyle_source(a), ustyle_source(t.style)), "the working copy says what the theme says, apart from it");
    utest_check(ustyle_doc_put(&d, "parts", "button", "fill FF0000"), "a line is changed");
    utest_check(!ustyle_doc_put(&d, "parts", "button", "fill FF0000"), "...and changing it to itself is no change");
    const struct ustyle *b = ustyle_work(d.text, "", 0);
    utest_check(a == b, "read again, it is the same memory");
    utest_checkf(drawn(b, USTYLE_BUTTON, 0) == 0xFF0000 && drawn(t.style, USTYLE_BUTTON, 0) == 0x123456,
                 "...drawing the new line (%06x), the theme's own as before", drawn(b, USTYLE_BUTTON, 0));
    utest_checkf(drawn(b, USTYLE_BUTTON, UUI_STATE_HOVER) == 0xFF0000, "...a state left out takes it too");
    char *other = ustyle_doc_get(&d, "parts", "button.pressed");
    utest_check(other && strstr(other, "nudge 1"), "...and the line beside it is untouched");
    free(other);
    utest_check(ustyle_doc_put(&d, "parts", "button", 0) && !ustyle_doc_put(&d, "parts", "button", 0), "a line is taken out, once");
    utest_checkf(drawn(ustyle_work(d.text, "", 0), USTYLE_BUTTON, 0) == 0xDEAD, "...and the control draws itself");
    utest_check(ustyle_doc_put(&d, "metrics", "scrollbar", "24") &&
                ustyle_metric_of(ustyle_work(d.text, "", 0), USTYLE_M_SCROLLBAR, 0) == 24, "a size is changed");
    // A thousand readings, as a colour's drag is: nothing grows (this case is also run under ASan by hand).
    for (int i = 0; i < 1000; i++) {
        char v[32];
        snprintf(v, sizeof v, "fill %06X", i);
        ustyle_doc_put(&d, "parts", "field", v);
        ustyle_work(d.text, "", 0);
    }
    utest_checkf(drawn(ustyle_work(d.text, "", 0), USTYLE_FIELD, 0) == 999, "a thousand readings later it draws the last");
    ustyle_doc_set(&d, "");
    utest_check(!ustyle_work(d.text, "", 0), "a theme with no line has no style");
    utest_check(ustyle_doc_put(&d, "parts", "button", "fill 00FF00") && drawn(ustyle_work(d.text, "", 0), USTYLE_BUTTON, 0) == 0x00FF00,
                "...until it is given one");
    ustyle_doc_free(&d);
}

// The lists a person is shown name every part and size once, and every state a shipped theme draws.
static int g_unlisted;
static void listed(void *ctx, const char *key) {
    (void)ctx;
    for (int i = 0; i < USTYLE_PART_COUNT; i++)
        for (unsigned s = 0; s < USTYLE_STATES; s++) {
            char k[64];
            ustyle_line_key(ustyle_parts[i].part, s, k, sizeof k);
            if (!strcmp(k, key)) { if (!(ustyle_parts[i].states >> s & 1)) { g_unlisted++; printf("  not listed: %s\n", key); } return; }
        }
    g_unlisted++;
    printf("  no such part: %s\n", key);
}
static void tables(void) {
    int seen[USTYLE_PART_COUNT] = { 0 }, once = 1, named = 1;
    for (int i = 0; i < USTYLE_PART_COUNT; i++) { seen[ustyle_parts[i].part]++; named &= ustyle_parts[i].label && ustyle_parts[i].states & 1; }
    for (int i = 0; i < USTYLE_PART_COUNT; i++) once &= seen[i] == 1;
    for (int i = 0; i < USTYLE_METRIC_COUNT; i++) named &= ustyle_metrics[i].label != 0;
    utest_check(once && named, "every part is listed once, every part and size has a name");
    struct utheme t;
    utheme_load("classic-95", &t, 0);
    struct ustyle_doc d = { 0 };
    ustyle_doc_set(&d, ustyle_source(t.style));
    ustyle_doc_names(&d, "parts", listed, 0);
    utest_checkf(!g_unlisted, "every state Classic 95 draws is one its part lists (%d are not)", g_unlisted);
    ustyle_doc_free(&d);
}

// A name offered for `as` must not come back to the line that would hold it.
static void loops(void) {
    struct ustyle_doc d = { 0 };
    ustyle_doc_set(&d, "[parts]\nbutton=fill face\nbutton.disabled=fill face + inset 1 as button\ntab=as button.disabled + bold\n"
                       "row=as list\nlist=as row\nmenu=glyph as 000000\n");
    utest_check(ustyle_doc_leads(&d, "button", "button"), "a line leads to itself");
    utest_check(ustyle_doc_leads(&d, "tab", "button"), "...and one that is `as` a line that is `as` it does");
    utest_check(!ustyle_doc_leads(&d, "button", "tab") && !ustyle_doc_leads(&d, "menu", "as"), "...the other way round, and a glyph, do not");
    utest_check(ustyle_doc_leads(&d, "row", "button"), "a loop of others' ends, and is not offered");
    ustyle_doc_free(&d);
    utest_check(ustyle_picture_name("frame-2.qoi") && !ustyle_picture_name("my frame.png") && !ustyle_picture_name(".x") &&
                !ustyle_picture_name("a/b.png"), "a picture whose name a line cannot hold is none");
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("ustyle_edit", "a theme's drawing, taken apart and put together");
    shipped();
    forms();
    every_kind();
    working();
    tables();
    loops();
    return utest_end();
}
