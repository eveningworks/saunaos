// addgame.c -- ADD A GAME (the maintainer's mockup 4, 2026-12-27): a folder, a .zip or a CD image, dropped on the
// window or chosen, becomes an entry. What it is called, its category and the program it starts are filled in; the
// person checks them and presses Add. A .zip is unpacked first, into a folder of its own under ~/DOS, on a thread.
//
// NOTHING IS RUN AND NO PROGRAM IS READ HERE: names and sizes say which program is the game (mains.c), and w16 reads
// it in its sandbox once it is in the list. A .zip's names are not trusted: base/uarchive.h passes by one that would
// leave the folder.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "apps/apps/retrolauncher/retrolauncher.h"
#include "base/uarchive.h"
#include "base/ucue.h"
#include "base/udirs.h"
#include "base/ufileop.h"
#include "base/uiso.h"
#include "base/ulistdir.h"
#include "base/ulog.h"
#include "base/uunpack.h"
#include "media/icon_cache.h"
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_focus.h"
#include "ui/uui_label.h"
#include "ui/uui_primitives.h"
#include "ui/uui_textbox.h"

// --- what is in it ------------------------------------------------------------------------------------------

struct found { char *path; long long size; };   // a file, from the folder or archive down: "GAME/DOOM.EXE"
static struct found *g_files;
static int g_nfiles, g_cap;
static long long g_bytes;
static char *g_src;                              // what is being added
static enum radd_kind g_kind;
static char *g_root;                             // the folder in it that holds the programs, "" the top
static struct rmain_file *g_progs;               // the programs in that folder...
static const char **g_prog_names;                // ...and their names, for the list
static int g_nprogs;

static void forget(void) {
    for (int i = 0; i < g_nfiles; i++) free(g_files[i].path);
    free(g_files); free(g_src); free(g_root); free(g_progs); free(g_prog_names);
    g_files = 0; g_src = g_root = 0; g_progs = 0; g_prog_names = 0;
    g_nfiles = g_cap = g_nprogs = 0;
    g_bytes = 0;
}

static int add_file(const char *path, long long size) {
    if (g_nfiles == g_cap) {
        int cap = g_cap ? g_cap * 2 : 256;
        struct found *g = realloc(g_files, sizeof *g * (size_t)cap);
        if (!g) return 0;
        g_files = g;
        g_cap = cap;
    }
    if (!(g_files[g_nfiles].path = strdup(path))) return 0;
    g_files[g_nfiles++].size = size;
    g_bytes += size;
    return 1;
}

static int zip_entry(void *ctx, const struct uarchive_entry *e) {
    (void)ctx;
    if (!e->is_dir && uarchive_name_safe(e->name)) return !add_file(e->name, (long long)e->size);
    return 0;
}

// A folder's files, three levels down: enough to find the programs; a game's data below that is only counted out.
static void walk(const char *dir, const char *under, int depth) {
    struct ulist_entry *e;
    int n = ulistdir(dir, &e);
    for (int i = 0; i < n; i++) {
        char *full = 0, *rel = 0;
        if (e[i].is_dev || asprintf(&full, "%s/%s", dir, e[i].name) < 0) continue;
        if (asprintf(&rel, "%s%s%s", under, under[0] ? "/" : "", e[i].name) < 0) rel = 0;
        if (rel && e[i].is_dir) { if (depth < 3) walk(full, rel, depth + 1); }
        else if (rel) add_file(rel, (long long)e[i].size);
        free(full);
        free(rel);
    }
    free(n >= 0 ? e : 0);
}

static const char *leaf(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static size_t dir_len(const char *p) { const char *s = strrchr(p, '/'); return s ? (size_t)(s - p) : 0; }
static int depth_of(const char *p) { int n = 0; for (; *p; p++) n += *p == '/'; return n; }

// The folder that holds the programs: the shallowest with one that is more than a setup, else the shallowest with any.
static int find_root(void) {
    int best = -1, rank = 0;
    for (int i = 0; i < g_nfiles; i++) {
        const char *f = leaf(g_files[i].path);
        if (!retro_is_program(f)) continue;
        int r = depth_of(g_files[i].path) + (rmain_helper(f) ? 10000 : 0);
        if (best < 0 || r < rank) { best = i; rank = r; }
    }
    if (best < 0) return 0;
    g_root = strndup(g_files[best].path, dir_len(g_files[best].path));
    g_progs = malloc(sizeof *g_progs * (size_t)g_nfiles);
    g_prog_names = malloc(sizeof *g_prog_names * (size_t)g_nfiles);
    if (!g_root || !g_progs || !g_prog_names) return 0;
    size_t n = strlen(g_root);
    for (int i = 0; i < g_nfiles; i++) {
        const char *p = g_files[i].path;
        if (dir_len(p) != n || strncmp(p, g_root, n) || !retro_is_program(leaf(p))) continue;
        g_progs[g_nprogs] = (struct rmain_file){ leaf(p), g_files[i].size, 0 };
        g_prog_names[g_nprogs++] = leaf(p);
    }
    return g_nprogs;
}

// "DARKSUN" and "dark_sun" as a person writes a name: "Darksun", "Dark sun". One with both cases is left alone.
static void name_from(const char *file, char *out, size_t cap) {
    if (!uarchive_stem(file, out, (int)cap)) snprintf(out, cap, "%s", file);
    char *dot = strrchr(out, '.');
    if (dot && dot > out && g_kind == RADD_IMAGE) *dot = 0;
    int up = 0, low = 0;
    for (char *c = out; *c; c++) {
        if (*c == '_' || *c == '#') *c = ' ';
        up |= isupper((unsigned char)*c);
        low |= islower((unsigned char)*c);
    }
    if (up && low) return;
    for (char *c = out; *c; c++) *c = (char)(c == out ? toupper((unsigned char)*c) : tolower((unsigned char)*c));
}

// --- the window -----------------------------------------------------------------------------------------------

enum { W_ADD = 1, W_ADD_RUN, W_CANCEL, W_NAME, W_CAT, W_MAIN };
static struct uapp *g_app;
static struct uapp_window *g_win;
static struct uui_textbox g_name;
static struct uui_dropdown g_cat, g_main;
static struct uui_button g_add, g_addrun, g_cancel;
static struct uui_focusable g_ring[6];
static struct uui_focus g_focus;
static struct uui_item g_items[] = {
    { .ops = &uui_textbox_ops,  .widget = &g_name,   .id = W_NAME,    .name = "add_name" },
    { .ops = &uui_dropdown_ops, .widget = &g_cat,    .id = W_CAT,     .name = "add_category" },
    { .ops = &uui_dropdown_ops, .widget = &g_main,   .id = W_MAIN,    .name = "add_main" },
    { .ops = &uui_button_ops,   .widget = &g_add,    .id = W_ADD,     .name = "add_ok" },
    { .ops = &uui_button_ops,   .widget = &g_addrun, .id = W_ADD_RUN, .name = "add_run" },
    { .ops = &uui_button_ops,   .widget = &g_cancel, .id = W_CANCEL,  .name = "add_cancel" },
};
static char g_facts[200], g_note[400], g_wrong[200];
static radd_done_fn g_done;
static const char *(*g_check)(void *ctx, const char *name);
static int g_run;

static int pad(void) { return ugfx_px(24); }
static int form_x(void) { return pad() + ugfx_px(104); }
static int row_step(void) { return utheme_control_h() + ugfx_px(12); }
static int head_h(void) { return ugfx_px(48) + ugfx_px(20); }

// Where everything is, for a window `w` wide; the height it needs.
static int place(int w) {
    int y = ugfx_px(20) + head_h(), ch = utheme_control_h(), fx = form_x(), fw = w - pad() - fx;
    if (g_kind != RADD_IMAGE) {                  // a disc keeps its own name, and has no category
        uui_textbox_ops.set_geometry(&g_name, fx, y, fw, ch);
        uui_dropdown_ops.set_geometry(&g_cat, fx, y + row_step(), fw, ch);
        uui_dropdown_ops.set_geometry(&g_main, fx, y + 2 * row_step(), fw, ch);
        y += 3 * row_step();
    }
    y += 2 * ugfx_char_h() + ugfx_px(22);        // the note's two lines
    struct uui_button *b[] = { &g_add, &g_addrun, &g_cancel };
    int bw[3], bh = ch + ugfx_px(4), gap = ugfx_px(10), all = 0, n = 0;
    for (int i = 0; i < 3; i++) {
        if (i == 1 && g_kind == RADD_IMAGE) { bw[i] = 0; continue; }
        int nh;
        uui_button_ops.natural_size(b[i], &bw[i], &nh);
        if (bw[i] < ugfx_px(86)) bw[i] = ugfx_px(86);
        all += bw[i] + (n++ ? gap : 0);
    }
    for (int i = 0, x = (w - all) / 2; i < 3; i++) {
        if (!bw[i]) continue;
        uui_button_ops.set_geometry(b[i], x, y, bw[i], bh);
        x += bw[i] + gap;
    }
    return y + bh + ugfx_px(20);
}

// The unpacking's thread, one at a time.
static struct {
    char *zip, *dest;
    int strip, percent, stop, done, ok;          // percent to ok: both threads', by __atomic
    char err[160];
} g_job;
static int g_busy, g_said;

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_surface *s = d->surface;
    int lh = ugfx_char_h(), ch = utheme_control_h(), y = ugfx_px(20), is = ugfx_px(48), x = pad() + is + ugfx_px(16);
    uint32_t bg = d->bg, dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    const struct uimg *ico = icon_get(g_kind == RADD_IMAGE ? "tb-disc" : "dosprompt", is);
    if (ico) ugfx_blit_alpha(s, pad(), y, ico->w, ico->h, ico->px, ico->w);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    const char *nm = uui_textbox_text(&g_name);
    ugfx_draw_string_elided(s, x, y, s->w - pad() - x, nm[0] ? nm : leaf(g_src), UTHEME_TEXT, bg);
    int th = ugfx_char_h();
    ugfx_set_font(was);
    ugfx_draw_string_elided(s, x, y + th + ugfx_px(3), s->w - pad() - x, g_facts, dim, bg);
    y += head_h();
    static const char *const CAPS[] = { "Name", "Category", "Starts with" };
    for (int i = 0; i < 3 && g_kind != RADD_IMAGE; i++, y += row_step())
        ugfx_draw_string_elided(s, pad(), y + (ch - lh) / 2, form_x() - pad() - ugfx_px(8), CAPS[i], dim, bg);
    char busy[40];
    snprintf(busy, sizeof busy, "Unpacking... %d%%", g_said);
    const char *t = g_wrong[0] ? g_wrong : g_busy ? busy : g_note;
    char ln[240];
    for (int i = 0; i < 2 && *t; i++, y += lh + ugfx_px(2)) {
        t = uui_label_wrap_next(t, s->w - pad() - form_x(), ln, sizeof ln);
        ugfx_draw_string_clipped(s, form_x(), y, s->w - pad() - form_x(), ln,
                                 g_wrong[0] ? utheme_severity(UTHEME_SEV_ERROR) : dim, bg);
    }
}

static void close_window(struct uapp_window *w) {
    if (g_busy) { __atomic_store_n(&g_job.stop, 1, __ATOMIC_RELEASE); return; }   // the thread ends it (radd_tick())
    uapp_window_close(w);
    g_win = 0;
}

// An unpacked folder that is not wanted after all, gone on a thread of its own.
static void *remove_main(void *arg) {
    static struct ufileop op;
    memset(&op, 0, sizeof op);
    ufileop_remove(arg, 1, &op, 0);
    free(arg);
    return 0;
}
static void remove_folder(const char *dir) {
    char *d = strdup(dir);
    if (d && uapp_thread_start(g_app, 0, remove_main, d) != 0) remove_main(d);
}

// Told to the launcher; what is wrong stays in the window, to try again. 1 when it is in the list.
static int finish(const char *folder) {
    int m = uui_dropdown_selected(&g_main);
    struct radd_result r = { .kind = g_kind, .path = folder, .name = uui_textbox_text(&g_name),
                             .cat = g_kind == RADD_IMAGE ? 0 : uui_dropdown_selected(&g_cat),
                             .main = g_kind != RADD_IMAGE && m >= 0 && m < g_nprogs ? g_prog_names[m] : 0, .run = g_run };
    const char *why = g_done ? g_done(&r) : 0;
    if (why) {
        snprintf(g_wrong, sizeof g_wrong, "%s", why);
        if (g_win) uapp_window_redraw(g_win);
        return 0;
    }
    ulogf("retrolauncher: added %s \"%s\" starts %s\n", folder, r.name, r.main ? r.main : "-");
    if (g_win) uapp_window_close(g_win);
    g_win = 0;
    return 1;
}

// How many leading folders every file is in: a .zip of one folder is unpacked without it.
static int common_top(void) {
    const char *f = g_files[0].path;
    const char *s = strchr(f, '/');
    if (!s) return 0;
    for (int i = 0; i < g_nfiles; i++) if (strncmp(g_files[i].path, f, (size_t)(s - f) + 1)) return 0;
    return 1;
}

// Bytes out so far: the members before this one, by the sizes listed, and what is out of it. A .zip's progress is
// told a member at a time, with no total.
static long long g_before, g_this;
static char *route(void *ctx, const struct uarchive_entry *e) {
    g_before += g_this;
    g_this = e->is_dir ? 0 : (long long)e->size;
    return uunpack_to(ctx, e->name, e->is_dir, 0, e->mtime);
}
static int unpacked(void *ctx, unsigned long long done, unsigned long long total) {
    (void)ctx; (void)total;
    long long out = g_before + (long long)done;
    __atomic_store_n(&g_job.percent, g_bytes > 0 ? out >= g_bytes ? 100 : (int)(out * 100 / g_bytes) : 0, __ATOMIC_RELEASE);
    return __atomic_load_n(&g_job.stop, __ATOMIC_ACQUIRE);
}

static void *unpack_main(void *arg) {
    (void)arg;
    struct uunpack u = { .prog = "retrolauncher", .dir = g_job.dest, .strip = g_job.strip, .there = UUNPACK_REPLACE };
    g_job.err[0] = 0;
    g_before = g_this = 0;
    int ok = uarchive_extract_many(g_job.zip, route, &u, unpacked, 0, g_job.err, sizeof g_job.err) == 0 && !u.failed;
    uunpack_end(&u);
    if (__atomic_load_n(&g_job.stop, __ATOMIC_ACQUIRE)) ok = 0;
    if (!ok) {                                   // the folder is this job's own, made empty for it: gone again
        static struct ufileop op;
        memset(&op, 0, sizeof op);
        ufileop_remove(g_job.dest, 1, &op, 0);
    }
    g_job.ok = ok;
    __atomic_store_n(&g_job.done, 1, __ATOMIC_RELEASE);
    uapp_kick(g_app);
    return 0;
}

// A new folder for the .zip under ~/DOS, named as DOS could name it; allocated, NULL if none could be made.
static char *new_folder(void) {
    char stem[120], dos[9], *dir = 0;
    if (!uarchive_stem(leaf(g_src), stem, sizeof stem)) snprintf(stem, sizeof stem, "GAME");
    size_t n = 0;
    for (char *c = stem; *c && n < 8; c++) if (isalnum((unsigned char)*c)) dos[n++] = (char)toupper((unsigned char)*c);
    dos[n] = 0;
    if (!n) snprintf(dos, sizeof dos, "GAME");
    if (asprintf(&dir, "%s/DOS", udir_home()) < 0) return 0;
    mkdir(dir, 0755);
    free(dir);
    for (int i = 0; i < 100; i++) {              // DARKSUN, DARKSUN2...; mkdir() alone says which is free
        if (asprintf(&dir, i ? "%s/DOS/%.*s%d" : "%s/DOS/%.*s", udir_home(), i > 9 ? 6 : i ? 7 : 8, dos, i + 1) < 0) return 0;
        if (mkdir(dir, 0755) == 0) return dir;
        free(dir);
    }
    return 0;
}

static void enable(int on) {
    g_add.disabled = g_addrun.disabled = g_cat.disabled = g_main.disabled = g_name.disabled = !on;
}

static void on_action(struct uapp_window *w, int code) {
    if (code == W_CANCEL) { close_window(w); return; }
    const char *nm = uui_textbox_text(&g_name), *why = g_kind == RADD_IMAGE ? 0 : !nm[0] ? "It needs a name." : g_check ? g_check(0, nm) : 0;
    snprintf(g_wrong, sizeof g_wrong, "%s", why ? why : "");
    uapp_window_redraw(w);
    if (why || g_busy) return;
    g_run = code == W_ADD_RUN;
    if (g_kind != RADD_ZIP) {
        char *dir = 0;
        if (g_kind == RADD_IMAGE || !g_root[0]) dir = strdup(g_src);
        else if (asprintf(&dir, "%s/%s", g_src, g_root) < 0) dir = 0;
        if (dir) finish(dir);
        free(dir);
        return;
    }
    free(g_job.zip);
    free(g_job.dest);
    g_job.zip = strdup(g_src);
    g_job.dest = new_folder();
    if (!g_job.zip || !g_job.dest) { snprintf(g_wrong, sizeof g_wrong, "No folder could be made in ~/DOS."); return; }
    g_job.strip = common_top();
    g_job.percent = g_job.stop = g_job.done = g_said = 0;
    g_busy = 1;
    enable(0);
    if (uapp_thread_start(g_app, 0, unpack_main, 0) != 0) unpack_main(0);
}

int radd_tick(void) {
    if (!g_busy) return 0;
    int pc = __atomic_load_n(&g_job.percent, __ATOMIC_ACQUIRE);
    if (!__atomic_load_n(&g_job.done, __ATOMIC_ACQUIRE)) {
        if (pc != g_said && g_win) { g_said = pc; uapp_window_redraw(g_win); }
        return 0;
    }
    g_busy = 0;
    enable(1);
    if (g_job.stop) {                            // Cancel, though it came as the last file did
        if (g_job.ok) remove_folder(g_job.dest);
        if (g_win) close_window(g_win);
        return 0;
    }
    if (!g_job.ok) {
        snprintf(g_wrong, sizeof g_wrong, "It could not be unpacked: %s", g_job.err[0] ? g_job.err : "the disk may be full");
        if (g_win) uapp_window_redraw(g_win);
        return 0;
    }
    const char *root = g_root;                   // where the programs landed, its first folder taken off as they were
    if (g_job.strip) { const char *s = strchr(root, '/'); root = s ? s + 1 : ""; }
    char *dir = 0;
    if (asprintf(&dir, "%s%s%s", g_job.dest, root[0] ? "/" : "", root) < 0) return 0;
    if (!finish(dir)) remove_folder(g_job.dest);
    free(dir);
    return 1;
}

int radd_is_open(void) { return g_win && uapp_window_is_open(g_win); }

enum radd_kind radd_kind_of(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return RADD_NONE;
    if (S_ISDIR(st.st_mode)) return RADD_FOLDER;
    if (uarchive_kind_of(path) == UARC_ZIP) return RADD_ZIP;
    return uiso_is_image(path) == 1 ? RADD_IMAGE : RADD_NONE;   // a .cue too: one with data on it
}

static void size_words(long long b, char *out, size_t cap) {
    if (b >= 10 * 1024 * 1024) snprintf(out, cap, "%lld MB", b / (1024 * 1024));
    else if (b >= 1024 * 1024) snprintf(out, cap, "%lld.%lld MB", b / (1024 * 1024), b % (1024 * 1024) * 10 / (1024 * 1024));
    else snprintf(out, cap, "%lld KB", (b + 1023) / 1024);
}

const char *radd_open(struct uapp *a, const char *path, const char *const *cats, int ncat, int cat,
                      const char *(*check)(void *ctx, const char *name), radd_done_fn done) {
    if (radd_is_open() || g_busy) return 0;
    forget();
    g_kind = radd_kind_of(path);
    if (g_kind == RADD_NONE) return "That is not a folder, a .zip or a CD image.";
    if (!(g_src = strdup(path))) return "There is no memory for it.";
    char err[160] = "", size[32];
    if (g_kind == RADD_FOLDER) walk(path, "", 0);
    else if (g_kind == RADD_ZIP && uarchive_list(path, zip_entry, 0, err, sizeof err) != 0)
        return "The .zip could not be read.";
    if (g_kind != RADD_IMAGE && !find_root()) return "There is no DOS or Windows program in it.";
    g_app = a;
    g_done = done;
    g_check = check;
    g_wrong[0] = 0;
    char name[120];
    name_from(leaf(path), name, sizeof name);
    if (g_kind == RADD_IMAGE) {
        char label[64] = "";
        if (uiso_label(path, label, sizeof label) >= 0 && label[0]) snprintf(name, sizeof name, "%s", label);
        snprintf(g_facts, sizeof g_facts, "CD image \xc2\xb7 %s", leaf(path));
        snprintf(g_note, sizeof g_note, "It becomes a CD drive every program has. Its programs are listed under it, in System tools.");
    } else {
        size_words(g_bytes, size, sizeof size);
        snprintf(g_facts, sizeof g_facts, "%d file%s, %s%s%s", g_nfiles, g_nfiles == 1 ? "" : "s", size,
                 g_kind == RADD_ZIP ? " \xc2\xb7 from " : "", g_kind == RADD_ZIP ? leaf(path) : "");
        if (g_kind == RADD_ZIP) snprintf(g_note, sizeof g_note, "Unpacked to a folder of its own in ~/DOS. The .zip is left where it is.");
        else snprintf(g_note, sizeof g_note, "It stays where it is: %s", path);
    }
    uui_textbox_init(&g_name, name);
    uui_textbox_select(&g_name, 0, (int)strlen(name));
    uui_dropdown_init(&g_cat, 0, 0, 0, 0, cats, ncat);
    uui_dropdown_set_selected(&g_cat, cat);
    int m = g_kind == RADD_IMAGE ? 0 : rmain_pick(g_root[0] ? g_root : path, name, g_progs, g_nprogs);
    for (int i = 0; m < 0 && i < g_nprogs; i++)  // none is called like it: the largest that is no setup
        if (!rmain_helper(g_progs[i].file)) {
            m = i;
            for (int k = i + 1; k < g_nprogs; k++) if (!rmain_helper(g_progs[k].file) && g_progs[k].size > g_progs[m].size) m = k;
        }
    uui_dropdown_init(&g_main, 0, 0, 0, 0, g_prog_names, g_nprogs);
    uui_dropdown_set_selected(&g_main, m < 0 ? 0 : m);
    uui_button_init(&g_add, 0, 0, 0, 0, "Add", UUI_ROLE(accent), UUI_ROLE(accent_text), W_ADD);
    uui_button_init(&g_addrun, 0, 0, 0, 0, "Add and run", UUI_ROLE(control_bg), UUI_ROLE(text), W_ADD_RUN);
    uui_button_init(&g_cancel, 0, 0, 0, 0, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), W_CANCEL);
    enable(1);
    int image = g_kind == RADD_IMAGE, n = 0;
    g_items[0].hidden = g_items[1].hidden = g_items[2].hidden = g_items[4].hidden = image;
    if (!image) {
        g_ring[n++] = (struct uui_focusable){ &g_name, &uui_textbox_focus_ops };
        g_ring[n++] = (struct uui_focusable){ &g_cat, &uui_dropdown_ops };
        g_ring[n++] = (struct uui_focusable){ &g_main, &uui_dropdown_ops };
    }
    g_ring[n++] = (struct uui_focusable){ &g_add, &uui_button_ops };
    if (!image) g_ring[n++] = (struct uui_focusable){ &g_addrun, &uui_button_ops };
    g_ring[n++] = (struct uui_focusable){ &g_cancel, &uui_button_ops };
    uui_focus_init(&g_focus, g_ring, n);
    uui_focus_set(&g_focus, 0);
    int w = ugfx_char_advance('0') * 66, h = place(w);
    ulogf("retrolauncher: add %s: %d files, %d programs, starts %s\n", leaf(path), g_nfiles, g_nprogs,
          image ? "-" : g_prog_names[m < 0 ? 0 : m]);
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = image ? "Add a CD" : "Add a game", .w = w, .h = h, .flags = UAPP_WIN_MODAL, .widgets = g_items,
        .widget_count = (int)(sizeof g_items / sizeof g_items[0]), .focus = &g_focus, .on_action = on_action,
        .on_draw = on_draw, .on_close = close_window, .log_prefix = "retrolauncher add", .default_button = &g_add,
    });
    return g_win ? 0 : "The window could not be opened.";
}
