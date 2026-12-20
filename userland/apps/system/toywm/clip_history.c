// Clipboard history's rows for the emoji panel's Clipboard tab -- see
// clip_history.h.
#include "wm_internal.h"
#include "wm_debug.h"
#include "wm_debug_internal.h"
#include "clip_history.h"
#include "base/uappreg.h"
#include "base/udate.h"
#include "base/ulog.h"
#include "media/uclip.h"
#include "media/uimg.h"
#include "base/ufile.h"
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <time.h>

static struct clip_hist g_hist;             // the last read, all of it
static struct uui_cliplist_row g_rows[CLIP_HIST_SLOTS];
static int g_map[CLIP_HIST_SLOTS];          // row -> entry in g_hist
static int g_nrows;
static char g_text[CLIP_HIST_SLOTS][160];
static char g_meta[CLIP_HIST_SLOTS][80];

// THUMBNAILS BY ENTRY ID, decoded once when an entry is first listed --
// never in a draw (uui_grid's cell rule) -- and dropped with it.
static struct { uint32_t id; struct uimg im; } g_thumb[CLIP_HIST_SLOTS];

// THE QOI DECODER ALONE (docs/decisions/gui-compositor.md, "The compositor
// never decodes a picture"): a copied picture is a QOI file its copier
// wrote, and anything else in that folder must not reach another decoder
// by being probed. Refused past THUMB_SRC_MAX pixels, decoded in this
// process -- a 4K screenshot is 33 MB of them.
#define THUMB_SRC_MAX (3840 * 2160)
#define THUMB_FILE_MAX (64u << 20)

static int thumb_decode(const char *path, struct uimg *out) {
    uint8_t *d = 0;
    size_t n = 0;
    if (ufile_slurp(path, THUMB_FILE_MAX, &d, &n) != UFILE_OK) return -1;
    struct uimg_info info;
    struct uimg full;
    memset(&full, 0, sizeof full);
    int rc = uimg_codec_qoi.probe(d, n) && uimg_codec_qoi.info(d, n, &info) == 0 && info.w > 0 && info.h > 0 &&
             (long)info.w * info.h <= THUMB_SRC_MAX && uimg_codec_qoi.decode(d, n, &full) == 0 ? 0 : -1;
    free(d);
    if (rc) return -1;
    int h = uui_cliplist_thumb_h(), w = full.w * h / full.h;
    if (w > 2 * h) { w = 2 * h; h = full.h * w / full.w; }
    rc = uimg_scale(&full, w > 0 ? w : 1, h > 0 ? h : 1, out);
    uimg_free(&full);
    return rc;
}

static const struct uimg *thumb_for(const struct clip_hist_entry *e) {
    for (int i = 0; i < CLIP_HIST_SLOTS; i++)
        if (g_thumb[i].id == e->id) return g_thumb[i].im.px ? &g_thumb[i].im : 0;
    for (int i = 0; i < CLIP_HIST_SLOTS; i++) {
        if (g_thumb[i].id) continue;
        g_thumb[i].id = e->id;   // a failed decode is remembered too: not tried every load
        if (thumb_decode(e->preview, &g_thumb[i].im) != 0) {
            memset(&g_thumb[i].im, 0, sizeof g_thumb[i].im);
            ulogf("cliphist: no thumbnail for %s\n", e->preview);
            return 0;
        }
        return &g_thumb[i].im;
    }
    return 0;
}

static void thumbs_prune(void) {
    for (int i = 0; i < CLIP_HIST_SLOTS; i++) {
        if (!g_thumb[i].id) continue;
        int live = 0;
        for (uint32_t k = 0; k < g_hist.count && !live; k++) live = g_hist.e[k].id == g_thumb[i].id;
        if (live) continue;
        uimg_free(&g_thumb[i].im);
        memset(&g_thumb[i], 0, sizeof g_thumb[i]);
    }
}

// The copier's program, as the Start menu names it: "notepad" -> "Notepad".
static const char *source_label(const char *prog) {
    const struct gui_app *a = gui_app_by_id(GUI_SHOW_ALL, prog);
    return a && a->name ? a->name : prog;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *c = p; *c; c++)
        if (c[0] == '/' && c[1]) b = c + 1;
    return b;
}

// The one line a row shows: text with its runs of white space as one
// space; files as their names.
static void one_line(const struct clip_hist_entry *e, char *out, int cap) {
    int o = 0;
    if (e->kind == CLIP_KIND_FILES) {
        const char *p = e->preview, *end = e->preview + sizeof e->preview;
        for (uint32_t i = 0; i < e->count && p < end && *p && o < cap - 1; i++) {
            o += k_snprintf(out + o, (size_t)(cap - o), "%s%s", i ? ", " : "", base_name(p));
            p += k_strlen(p) + 1;
        }
        if (o >= cap) o = cap - 1;
        out[o] = '\0';
        return;
    }
    if (e->kind == CLIP_KIND_IMAGE) {
        k_strlcpy(out, "Picture", (size_t)cap);
        return;
    }
    int space = 0;
    for (const char *p = e->preview; *p && o < cap - 1; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = o > 0; continue; }
        if (space && o < cap - 2) out[o++] = ' ';
        space = 0;
        out[o++] = (char)c;
    }
    // CUT BY THE ROOM, maybe mid-character: the last one goes whole.
    if (o == cap - 1) {
        while (o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80) o--;
        if (o > 0 && (unsigned char)out[o - 1] >= 0xC0) o--;
    }
    out[o] = '\0';
}

// ASCII case folded; the rest compared as bytes.
static int contains(const char *hay, const char *needle) {
    if (!needle[0]) return 1;
    for (; *hay; hay++) {
        int i = 0;
        for (; needle[i] && hay[i]; i++) {
            char a = hay[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
        }
        if (!needle[i]) return 1;
    }
    return 0;
}

static int matches(const struct clip_hist_entry *e, const char *line, const char *src, const char *q) {
    if (!q[0] || contains(line, q) || contains(src, q)) return 1;
    if (e->kind == CLIP_KIND_FILES) {
        const char *p = e->preview, *end = e->preview + sizeof e->preview;
        for (uint32_t i = 0; i < e->count && p < end && *p; i++, p += k_strlen(p) + 1)
            if (contains(p, q)) return 1;
    }
    return 0;
}

int clip_history_load(const char *query) {
    uclip_history_read(&g_hist);
    thumbs_prune();
    time_t now = time(0);
    g_nrows = 0;
    for (uint32_t i = 0; i < g_hist.count; i++) {
        const struct clip_hist_entry *e = &g_hist.e[i];
        int r = g_nrows;
        one_line(e, g_text[r], sizeof g_text[r]);
        const char *src = e->source[0] ? source_label(e->source) : "";
        if (!matches(e, g_text[r], src, query ? query : "")) continue;
        char ago[40];
        udate_ago(ago, sizeof ago, (time_t)e->when, now);
        if (src[0]) k_snprintf(g_meta[r], sizeof g_meta[r], "%s \xC2\xB7 %s", src, ago);
        else k_strlcpy(g_meta[r], ago, sizeof g_meta[r]);
        g_rows[r].kind = e->kind == CLIP_KIND_FILES ? UUI_CLIPLIST_FILES
                       : e->kind == CLIP_KIND_IMAGE ? UUI_CLIPLIST_IMAGE : UUI_CLIPLIST_TEXT;
        g_rows[r].text = g_text[r];
        g_rows[r].meta = g_meta[r];
        g_rows[r].thumb = e->kind == CLIP_KIND_IMAGE ? thumb_for(e) : 0;
        g_rows[r].pinned = (e->flags & CLIP_HIST_PINNED) != 0;
        g_map[r] = (int)i;
        g_nrows++;
    }
    return g_nrows;
}

const struct uui_cliplist_row *clip_history_rows(int *count) {
    *count = g_nrows;
    return g_rows;
}

int clip_history_total(void) { return (int)g_hist.count; }

int clip_history_stale(void) {
    static struct clip_hist peek;
    // The serial alone decides, but the whole summary is small enough to
    // read: the object holds nothing else.
    if (!uclip_history_read(&peek)) return g_hist.count != 0;
    return peek.serial != g_hist.serial;
}

static const struct clip_hist_entry *entry(int i) {
    return i >= 0 && i < g_nrows ? &g_hist.e[g_map[i]] : 0;
}

void clip_history_summary(int i, char *out, int cap) {
    const struct clip_hist_entry *e = entry(i);
    out[0] = '\0';
    if (!e) return;
    if (e->kind == CLIP_KIND_FILES)
        k_snprintf(out, (size_t)cap, "%u file%s", (unsigned)e->count, e->count == 1 ? "" : "s");
    else if (e->kind == CLIP_KIND_IMAGE)
        k_strlcpy(out, "Picture", (size_t)cap);
    else
        k_snprintf(out, (size_t)cap, "Text \xC2\xB7 %llu character%s", (unsigned long long)(e->len - 1),
                   e->len == 2 ? "" : "s");
}

int clip_history_paste(int i, int kt) {
    const struct clip_hist_entry *e = entry(i);
    if (!e) return 0;
    int r = uclip_history_ask(CLIP_REQ_HIST_RESTORE, e->id, 0);
    if (r != 0) {
        ulogf("cliphist: entry %u not restored (%d)\n", (unsigned)e->id, r);
        return 0;
    }
    if (kt >= 0 && wm_client_is_client_window(windows[kt])) wm_client_send_paste(windows[kt]);
    ulogf("cliphist: pasted entry %u into window %d\n", (unsigned)e->id, kt);
    return 1;
}

int clip_history_toggle_pin(int i) {
    const struct clip_hist_entry *e = entry(i);
    if (!e) return -ENOENT;
    int pin = !(e->flags & CLIP_HIST_PINNED);
    int r = uclip_history_ask(CLIP_REQ_HIST_PIN, e->id, pin);
    ulogf("cliphist: %s entry %u (%d)\n", pin ? "pin" : "unpin", (unsigned)e->id, r);
    return r;
}

int clip_history_remove(int i) {
    const struct clip_hist_entry *e = entry(i);
    if (!e) return -ENOENT;
    int r = uclip_history_ask(CLIP_REQ_HIST_REMOVE, e->id, 0);
    ulogf("cliphist: remove entry %u (%d)\n", (unsigned)e->id, r);
    return r;
}

int clip_history_clear(void) {
    int r = uclip_history_ask(CLIP_REQ_HIST_CLEAR, 0, 0);
    ulogf("cliphist: clear (%d)\n", r);
    return r;
}

void clip_history_report(struct dbg_out *o) {
    dbg_out_printf(o, "\"history\":{\"total\":%d,\"rows\":[", (int)g_hist.count);
    for (int i = 0; i < g_nrows; i++) {
        const struct clip_hist_entry *e = entry(i);
        dbg_out_printf(o, "%s{\"id\":%u,\"kind\":%u,\"pinned\":%d,\"thumb\":%d,\"text\":\"", i ? "," : "",
                       (unsigned)e->id, (unsigned)e->kind, g_rows[i].pinned, g_rows[i].thumb != 0);
        dbg_out_jstr(o, g_rows[i].text);
        dbg_out_printf(o, "\",\"meta\":\"");
        dbg_out_jstr(o, g_rows[i].meta);
        dbg_out_printf(o, "\"}");
    }
    dbg_out_printf(o, "]},");
}
