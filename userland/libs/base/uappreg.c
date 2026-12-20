// The application registry -- see uappreg.h.
#include "base/uappreg.h"
#include "string.h"
#include "kfmt.h"
#include "kpath.h"   // k_path_basename, for AppId's default
#include "etc_config.h"
#include "rt/sys.h"
#include "base/ulistdir.h"
#include "base/uconf.h"
#include "base/ucomponent.h"   // the GPL switch: which entries are hidden
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>   // strcspn: Exec='s program word

static const char *g_who = "wm";
void gui_apps_log_as(const char *who) { g_who = who; }

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    char line[256];   // cut, never grown: a diagnostic
    int n = snprintf(line, sizeof line, "%s: ", g_who);
    va_list ap;
    va_start(ap, fmt);
    if (n > 0 && n < (int)sizeof line) vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    sys_eprint(line);
}

// The Start menu and the desktop icons are built from DATA ON DISK --
// one file per app in /usr/wm/applications/, scanned at desktop startup.
// Adding an app to the desktop is dropping a file there; it is not
// editing this table and rebuilding the kernel.
//
// The format is `name=value` with `#` comments, read through
// kernel/lib/etc_config.c -- the same parser /etc/saunaos.conf uses,
// because a second config format to maintain would buy nothing. It is a
// deliberate small subset of freedesktop.org's .desktop files: same
// idea, same key names where they overlap, none of the localisation or
// MIME machinery that has nothing to attach to here. See
// data/wm/applications/README.md.
//
// TWO KINDS OF ENTRY, and the reason the file format has to know:
//
//   Exec=/bin/wm/apps/calculator   spawn that binary; the process makes
//                                  its own window over TWP. Flags may
//                                  follow (uopen_exec_argv() splits it).
//
// There is no second form any more. `Exec=builtin:<name>` named a
// kernel-space app whose callbacks were compiled in; it was removed
// when Control Panel -- the last one -- became a ring-3 binary
// (Milestone 41 stage 4's prerequisite), which is exactly what the
// format was shaped to allow without any reader of it changing. An
// entry still carrying `builtin:` now names no binary and is refused
// by the loader below like any other bad path.

#define DESKTOP_DIR "/usr/wm/applications"

// The live registry, rebuilt whole by gui_apps_load() (uappreg.h).
// Each entry's strings are its own gui_app_entry's, kept beside it.
struct gui_app *gui_app_registry;
int gui_app_registry_count;
static struct gui_app_entry *g_entries;

int wm_app_key(const char *path, const char *id, char *out, int cap) {
    if (!path || !path[0]) return k_snprintf(out, (size_t)cap, "%s", id ? id : "");
    // The program alone: an Exec line's arguments are not its identity.
    int n = 0;
    while (path[n] && path[n] != ' ') n++;
    const char *base = path;
    for (int i = 0; i < n; i++)
        if (path[i] == '/') base = path + i + 1;
    int blen = n - (int)(base - path);
    if (id && id[0] && !((int)k_strlen(id) == blen && k_strncmp(id, base, (size_t)blen) == 0))
        return k_snprintf(out, (size_t)cap, "%.*s:%s", n, path, id);
    return k_snprintf(out, (size_t)cap, "%.*s", n, path);
}

// THE FOLDERS THE START MENU SHOWS, in order, and what each key is
// called on screen. freedesktop's registered category names minus the
// ones nothing here uses; `apps` and `demos` are what this file said
// before folders existed and stay as aliases so an entry written
// against the old README still lands somewhere sensible.
static const struct { const char *key, *label; } g_cat_table[] = {
    { "utility",     "Utilities" },
    { "graphics",    "Graphics" },
    { "network",     "Internet" },      // freedesktop's Network, GNOME's word for it
    { "multimedia",  "Multimedia" },
    { "games",       "Games" },
    { "system",      "System" },
    { "development", "Development" },
    { "apps",        "Applications" },
    { "demos",       "Demos" },
};
#define CAT_TABLE_N ((int)(sizeof g_cat_table / sizeof g_cat_table[0]))

// An unknown category sorts last rather than being dropped -- a typo
// should show up as a misplaced row, not as an app that silently
// vanished.
static int cat_rank(const char *c) {
    for (int i = 0; i < CAT_TABLE_N; i++)
        if (k_strcmp(c, g_cat_table[i].key) == 0) return i;
    return CAT_TABLE_N;
}

const char *gui_app_cat_label_for(const char *key) {
    for (int i = 0; i < CAT_TABLE_N; i++)
        if (k_strcmp(key, g_cat_table[i].key) == 0) return g_cat_table[i].label;
    return key;
}

// An entry's ShowIn= key -> GUI_SHOW_* bits. Absent means BOTH, which is
// what every entry meant before this key existed.
//
// Words are separated by spaces or commas: `ShowIn=desktop startmenu`.
//
// A key naming nothing recognisable falls back to BOTH and says so,
// rather than rejecting the way this project's parsers normally do. The
// usual rule ("a parser rejects rather than guesses") assumes the two
// outcomes are a value and an error; here the failure directions are
// asymmetric. Hiding an app because its ShowIn= was misspelled makes it
// vanish from the desktop with no visible cause, which is the single
// worst thing this file can do -- an unreachable app looks like a broken
// system (see wm_reap_launched()'s comment for the last time that
// happened). Showing it in both places with a log line is recoverable.
// A `.desktop` key, from `[Desktop Entry]` or from the top level.
//
// The entries shipped here carry no header; freedesktop REQUIRES one,
// so a file copied off a Linux box opens with `[Desktop Entry]`.
// Reading both is what lets either drop in -- see etc_config.h.
static int entry_get(const struct etc_config_buf *cfg, const char *key,
                     char *out, uint32_t cap) {
    return etc_config_buf_get_in_or_top(cfg, "Desktop Entry", key, out, cap);
}

static unsigned parse_show_in(const struct etc_config_buf *cfg, const char *file) {
    char raw[32];
    if (!entry_get(cfg, "ShowIn", raw, sizeof raw)) return GUI_SHOW_ALL;

    unsigned bits = 0;
    const char *p = raw;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;

        const char *word = p;
        while (*p && *p != ' ' && *p != ',') p++;
        int len = (int)(p - word);

        if (len == 7 && k_strncmp(word, "desktop", 7) == 0) {
            bits |= GUI_SHOW_DESKTOP;
        } else if (len == 9 && k_strncmp(word, "startmenu", 9) == 0) {
            bits |= GUI_SHOW_STARTMENU;
        } else {
            say("%s has an unknown ShowIn word -- ignored\n", file);
        }
    }

    if (!bits) {
        say("%s names no valid ShowIn surface -- showing on both\n", file);
        return GUI_SHOW_ALL;
    }
    return bits;
}

// Every value of one entry, back to back, before they are copied into
// the entry's own allocation. No value can be longer than the file, so
// three files' worth holds them all -- the AppId default and the key
// repeat Exec's path. Grown to the largest entry read, never shrunk.
// ONE PER THREAD THAT READS: the WM's own (gui_app_read_entry()) and each
// build's, which may be the reload worker's.
struct vals { char *p; unsigned cap, used; };
static struct vals g_wm_vals;

static int vals_reserve(struct vals *v, uint32_t file_size) {
    uint64_t want = 3ull * ((uint64_t)file_size + 1) + 64;   // + put()'s short defaults
    if (want <= v->cap) return 1;
    if (want > 0xFFFFFFFFull) return 0;
    char *g = realloc(v->p, (size_t)want);
    if (!g) {
        say("out of memory reading a %u-byte desktop entry\n", (unsigned)file_size);
        return 0;
    }
    v->p = g;
    v->cap = (unsigned)want;
    return 1;
}

// The value of `key` stored in v; its offset, or -1 when absent.
static int val(struct vals *v, const struct etc_config_buf *cfg, const char *key) {
    unsigned at = v->used;
    if (!entry_get(cfg, key, v->p + at, (uint32_t)(v->cap - at))) return -1;
    v->used = at + (unsigned)k_strlen(v->p + at) + 1;
    return (int)at;
}

// The same, from `[section]` alone -- a desktop action's own keys.
static int val_in(struct vals *v, const struct etc_config_buf *cfg, const char *section,
                  const char *key) {
    unsigned at = v->used;
    if (!etc_config_buf_get_in(cfg, section, key, v->p + at, (uint32_t)(v->cap - at))) return -1;
    v->used = at + (unsigned)k_strlen(v->p + at) + 1;
    return (int)at;
}

static int put(struct vals *v, const char *s) {
    unsigned at = v->used, n = (unsigned)k_strlen(s);
    if (at + n + 1 > v->cap) return -1;
    k_memcpy(v->p + at, s, n + 1);
    v->used = at + n + 1;
    return (int)at;
}

void gui_app_entry_free(struct gui_app_entry *e) {
    free(e->tasks);
    free(e->mem);
    k_memset(e, 0, sizeof *e);
}

static int read_entry(struct vals *v, const struct etc_config_buf *cfg, const char *path,
                      struct gui_app_entry *e);

static int read_entry_with(struct vals *v, const char *path, struct gui_app_entry *e) {
    k_memset(e, 0, sizeof *e);
    // ONE read, many questions: etc_config_get() re-reads the whole file
    // per key, and a reload runs on every filesystem change.
    struct etc_config_buf cfg;
    if (!uconf_load(path, &cfg)) return 0;
    int ok = vals_reserve(v, cfg.size) && read_entry(v, &cfg, path, e);
    etc_config_buf_free(&cfg);
    return ok;
}

int gui_app_read_entry(const char *path, struct gui_app_entry *e) {
    return read_entry_with(&g_wm_vals, path, e);
}

static int read_entry(struct vals *v, const struct etc_config_buf *cfg, const char *path,
                      struct gui_app_entry *e) {
    const char *file = k_path_basename(path);

    char nodisplay[8], raw[16];
    if (entry_get(cfg, "NoDisplay", nodisplay, sizeof nodisplay) && nodisplay[0] == '1')
        return 0;
    v->used = 0;
    int name = val(v, cfg, "Name"), exec = val(v, cfg, "Exec");
    if (name < 0 || exec < 0) return 0;
    // Every app is a ring-3 binary now; the retired `builtin:` form is
    // refused LOUDLY rather than shown as a row that does nothing.
    if (k_strncmp(v->p + exec, "builtin:", 8) == 0) {
        say("%s uses the retired builtin: form -- ignored\n", file);
        return 0;
    }
    int cat = val(v, cfg, "Category");
    if (cat < 0) cat = put(v, "utility");
    // OPTIONAL, and empty is a normal answer: an app with nothing to
    // say about itself shows its name alone rather than a placeholder.
    int comment = val(v, cfg, "Comment");
    if (comment < 0) comment = put(v, "");
    int handles = val(v, cfg, "Handles");
    if (handles < 0) handles = put(v, "");
    // A one-character Icon= is a GLYPH, anything longer is a NAME. Both
    // are kept; drawing prefers the file and falls back to the character.
    int icon = val(v, cfg, "Icon");
    if (icon < 0) icon = put(v, "");
    e->glyph = v->p[icon];
    if (v->p[icon] && !v->p[icon + 1]) icon = put(v, "");
    // AppId defaults to the basename of Exec's PROGRAM, which is right
    // everywhere but Shapes -- see uappreg.h on why the entry gets to
    // say. Never the flags: a pin list is space-separated.
    int appid = val(v, cfg, "AppId");
    if (appid < 0 && (appid = put(v, v->p + exec)) >= 0) {
        // A copy of Exec= cut at its first blank; its basename points
        // into that copy, which is the value.
        v->p[appid + (int)strcspn(v->p + appid, " \t")] = '\0';
        appid = (int)(k_path_basename(v->p + appid) - v->p);
    }
    // TASKS: Actions= ids whose section's Exec= takes no file. Offsets
    // into v until `mem` exists; the list's own copy is cut up in place.
    int acts = val(v, cfg, "Actions"), ntask = 0;
    int (*toff)[3] = 0;
    if (acts >= 0) {
        int ids = 1;
        for (const char *c = v->p + acts; *c; c++) ids += *c == ';';
        toff = malloc(sizeof *toff * (size_t)ids);
        char *save = 0;
        for (char *id = toff ? strtok_r(v->p + acts, ";", &save) : 0; id; id = strtok_r(0, ";", &save)) {
            char sec[ETC_CONFIG_SECTION_MAX];
            if (k_snprintf(sec, sizeof sec, "Desktop Action %s", id) >= (int)sizeof sec) continue;
            int tn = val_in(v, cfg, sec, "Name"), tx = val_in(v, cfg, sec, "Exec");
            if (tn < 0 || tx < 0 || strstr(v->p + tx, "%f")) continue;
            int ti = val_in(v, cfg, sec, "Icon");
            if (ti < 0) ti = put(v, "");
            if (ti < 0) continue;
            toff[ntask][0] = tn;
            toff[ntask][1] = tx;
            toff[ntask][2] = ti;
            ntask++;
        }
    }
    unsigned room = v->cap - v->used;
    int key = (int)v->used;
    unsigned klen = (unsigned)wm_app_key(v->p + exec, v->p + appid, v->p + key, (int)room);
    if (cat < 0 || comment < 0 || handles < 0 || icon < 0 || appid < 0 || klen >= room) {
        free(toff);
        return 0;
    }
    v->used += klen + 1;

    e->mem = malloc(v->used);
    e->tasks = ntask && e->mem ? malloc(sizeof *e->tasks * (size_t)ntask) : 0;
    if (!e->mem || (ntask && !e->tasks)) {
        free(toff);
        gui_app_entry_free(e);
        return 0;
    }
    k_memcpy(e->mem, v->p, v->used);
    for (int t = 0; t < ntask; t++)
        e->tasks[t] = (struct gui_app_task){ e->mem + toff[t][0], e->mem + toff[t][1], e->mem + toff[t][2] };
    e->task_count = ntask;
    free(toff);
    e->name = e->mem + name;
    e->exec = e->mem + exec;
    e->category = e->mem + cat;
    e->comment = e->mem + comment;
    e->handles = e->mem + handles;
    e->icon = e->mem + icon;
    e->app_id = e->mem + appid;
    e->key = e->mem + key;
    // DEFAULT ON, so only `RememberGeometry=false` turns it off: a typo
    // is harmless rather than silently disabling a behaviour.
    e->remember_geometry = 1;
    if (entry_get(cfg, "RememberGeometry", raw, sizeof raw) &&
        (k_strcmp(raw, "false") == 0 || k_strcmp(raw, "0") == 0 || k_strcmp(raw, "no") == 0))
        e->remember_geometry = 0;
    e->show_in = parse_show_in(cfg, file);
    return 1;
}

// A cheap answer to "could anything in this directory have changed?",
// costing ONE directory listing and no per-file reads.
//
// The desktop reloads when its directory watch fires (wm_watch.h). That
// was the GLOBAL fs generation -- it bumps for any write anywhere, so
// saving a setting made
// the desktop re-read and re-parse every .desktop file. Under KVM each
// of those reads competes with whatever ring-3 app just did the saving,
// and the reload measured 2.5 SECONDS with the desktop frozen for all
// of it. Almost every one of those reloads had nothing to reload: the
// directory was byte-for-byte what it already was.
//
// WHAT IT CANNOT SEE: an edit that leaves a file's SIZE unchanged, and
// leaves the set of names unchanged -- fs_list() reports names and
// sizes, and reading each file to do better is the cost this exists to
// avoid. The live reload is a convenience (the alternative was no live
// reload at all), so missing a same-size edit until the next real
// change is the right trade against freezing the desktop on every
// unrelated write. fs_stat()'s mtime would close it at the price of a
// stat per entry, which is the same shape of cost again.
static uint64_t fingerprint_step(uint64_t fp, const char *name, uint32_t size, int is_dir) {
    if (is_dir) return fp;
    // FNV-1a over the name, then fold in the size. Order-independent
    // addition would collide on a swap; this is order-DEPENDENT, which
    // is fine because fs_list() walks in stable table order.
    uint64_t h = 1469598103934665603ULL;
    for (const char *p = name; *p; p++) {
        h ^= (unsigned char)*p;
        h *= 1099511628211ULL;
    }
    h ^= (uint64_t)size * 2654435761ULL;
    return (fp * 31) + h;
}

uint64_t gui_apps_dir_fingerprint(void) {
    uint64_t fp = 1;
    struct ulist_entry *ents;
    int n = ulistdir(DESKTOP_DIR, &ents);
    for (int i = 0; i < n; i++) fp = fingerprint_step(fp, ents[i].name, ents[i].size, (int)ents[i].is_dir);
    free(ents);
    return fp;
}

static int is_entry_file(const struct ulist_entry *d) {
    // Only *.desktop, so a README or an editor's leftover is ignored
    // rather than parsed into a blank menu row.
    int n = (int)k_strlen(d->name);
    return !d->is_dir && n >= 9 && k_strcmp(d->name + n - 8, ".desktop") == 0;
}

// (category rank, name): the Start menu's row order is something tests
// and users both read, and "whatever order the filesystem felt like" is
// not an order.
static int entry_before(const struct gui_app_entry *a, const struct gui_app_entry *b) {
    int ra = cat_rank(a->category), rb = cat_rank(b->category);
    return ra != rb ? ra < rb : k_strcmp(a->name, b->name) < 0;
}

// The GPL switch's value the registry was last built with: a flip
// (software.show_gpl, docs/design/software-design.md) is a reload even when the
// directory did not change (gui_apps_view_stale()).
static int g_view_gpl = -1;

int gui_apps_view_stale(void) {
    return g_view_gpl >= 0 && ucomponent_show_gpl() != g_view_gpl;
}

int gui_apps_build(struct gui_apps_set *s) {
    k_memset(s, 0, sizeof *s);
    // HIDDEN, NOT GONE: an entry whose file, or whose program, lies in a
    // GPL-licensed optional component while the switch is off. Asked once
    // per reload; the files stay and the command line still runs them.
    struct ucomponent_view *view = calloc(1, sizeof *view);
    if (!view) {
        say("no memory to reload " DESKTOP_DIR "\n");
        return -1;
    }
    ucomponent_view_load(view);
    s->view_gpl = ucomponent_show_gpl();
    struct ulist_entry *ents;
    int n = ulistdir(DESKTOP_DIR, &ents);
    struct gui_app_entry *entries = n > 0 ? malloc(sizeof *entries * (size_t)n) : 0;
    struct gui_app *apps = n > 0 ? malloc(sizeof *apps * (size_t)n) : 0;
    if (n > 0 && (!entries || !apps)) {
        // Out of memory: the registry that is already there stays.
        say("no memory to reload " DESKTOP_DIR "\n");
        free(entries);
        free(apps);
        free(ents);
        ucomponent_view_free(view);
        free(view);
        return -1;
    }

    struct vals v = { 0 };
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (!is_entry_file(&ents[i])) continue;
        char path[sizeof DESKTOP_DIR + sizeof ents[i].name + 1];
        k_snprintf(path, sizeof path, "%s/%s", DESKTOP_DIR, ents[i].name);
        if (ucomponent_view_hides(view, path)) continue;
        uint64_t t = sys_ticks();
        if (read_entry_with(&v, path, &entries[count])) {
            if (ucomponent_view_hides_exec(view, entries[count].exec)) gui_app_entry_free(&entries[count]);
            else count++;
        }
        uint64_t d = sys_ticks() - t;
        if (d * 10 >= 100)
            say("entry %s took %u ms\n", ents[i].name, (uint32_t)(d * 10));
    }
    free(v.p);
    free(ents);
    s->hid = view->hiding;
    ucomponent_view_free(view);
    free(view);

    for (int i = 1; i < count; i++)
        for (int j = i; j > 0 && entry_before(&entries[j], &entries[j - 1]); j--) {
            struct gui_app_entry t = entries[j];
            entries[j] = entries[j - 1];
            entries[j - 1] = t;
        }

    for (int i = 0; i < count; i++) {
        const struct gui_app_entry *e = &entries[i];
        struct gui_app *a = &apps[i];
        k_memset(a, 0, sizeof *a);
        a->name = e->name;
        a->icon = e->glyph;
        a->icon_name = e->icon;
        a->app_id = e->app_id;
        a->key = e->key;
        a->category = e->category;
        a->comment = e->comment;
        a->handles = e->handles;
        a->remember_geometry = e->remember_geometry;
        a->show_in = e->show_in;
        a->exec_path = e->exec;
        a->tasks = e->tasks;
        a->task_count = e->task_count;
    }
    s->entries = entries;
    s->apps = apps;
    s->count = count;
    return 0;
}

void gui_apps_set_free(struct gui_apps_set *s) {
    for (int i = 0; i < s->count; i++) gui_app_entry_free(&s->entries[i]);
    free(s->entries);
    free(s->apps);
    k_memset(s, 0, sizeof *s);
}

static uint32_t g_generation;
uint32_t gui_apps_generation(void) { return g_generation; }

void gui_apps_install(struct gui_apps_set *s) {
    g_generation++;
    for (int i = 0; i < gui_app_registry_count; i++) gui_app_entry_free(&g_entries[i]);
    free(g_entries);
    free(gui_app_registry);
    g_entries = s->entries;
    gui_app_registry = s->apps;
    gui_app_registry_count = s->count;
    g_view_gpl = s->view_gpl;
    int count = s->count, hid = s->hid;
    k_memset(s, 0, sizeof *s);

    if (hid) say("GPL-licensed apps hidden (software.show_gpl=off)\n");
    if (count == 0) {
        // No entries: a disk without /usr/wm, or a RAM-only boot with
        // nothing seeded. Say so -- an empty Start menu with no
        // explanation looks like the desktop is broken, and this is the
        // one message that distinguishes "no apps installed" from it.
        say("no desktop entries in " DESKTOP_DIR " -- Start menu is empty\n");
    } else {
        say("%d desktop entries from " DESKTOP_DIR "\n", count);
    }
}

void gui_apps_load(void) {
    struct gui_apps_set s;
    if (gui_apps_build(&s) == 0) gui_apps_install(&s);
}

// --- per-surface views of the registry (see uappreg.h) ---------------
//
// A linear scan per call, which is the right trade at this size: the
// registry holds a dozen entries, the callers are a menu draw and a hit
// test, and the alternative -- a cached filtered index array -- is a
// second copy of the registry that can go stale when gui_apps_load()
// re-runs. Correct by construction beats fast at eleven items.

int gui_app_shows_in(const struct gui_app *app, unsigned surface) {
    return app && (app->show_in & surface) != 0;
}

int gui_app_visible_count(unsigned surface) {
    int n = 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        if (gui_app_shows_in(&gui_app_registry[i], surface)) n++;
    }
    return n;
}

struct gui_app *gui_app_visible_at(unsigned surface, int n) {
    if (n < 0) return 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        if (!gui_app_shows_in(&gui_app_registry[i], surface)) continue;
        if (n-- == 0) return &gui_app_registry[i];
    }
    return 0; // out of range: a no-op, never a clamp onto the last entry
}

// --- the category view (see uappreg.h) -------------------------------

// The distinct categories among the entries `surface` shows: how many,
// and the `want`th in *out (want -1: count only). The registry is
// already sorted by (rank, name), so this comes out in display order; a
// category counts at its FIRST entry, deduped against every earlier
// entry rather than the previous one, because two different unknown keys
// share a rank and interleave.
static int cat_list(unsigned surface, const char **out, int want) {
    int n = 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        struct gui_app *a = &gui_app_registry[i];
        if (!gui_app_shows_in(a, surface) || !a->category) continue;
        int dup = 0;
        for (int j = 0; j < i && !dup; j++) {
            struct gui_app *b = &gui_app_registry[j];
            dup = gui_app_shows_in(b, surface) && b->category && k_strcmp(b->category, a->category) == 0;
        }
        if (dup) continue;
        if (n == want) *out = a->category;
        n++;
    }
    return n;
}

struct gui_app *gui_app_by_id(unsigned surface, const char *app_id) {
    if (!app_id || !app_id[0]) return 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        struct gui_app *a = &gui_app_registry[i];
        if (!gui_app_shows_in(a, surface) || !a->app_id) continue;
        if (k_strcmp(a->app_id, app_id) == 0) return a;
    }
    return 0;
}

uint32_t gui_app_hash(const char *app_id) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)app_id; *p; p++) h = (h ^ *p) * 16777619u;
    return h;
}

struct gui_app *gui_app_by_hash(uint32_t hash) {
    for (int i = 0; i < gui_app_registry_count; i++)
        if (gui_app_registry[i].app_id && gui_app_hash(gui_app_registry[i].app_id) == hash) return &gui_app_registry[i];
    return 0;
}

int gui_app_cat_count(unsigned surface) {
    return cat_list(surface, 0, -1);
}

const char *gui_app_cat_key(unsigned surface, int n) {
    if (n < 0) return 0;
    const char *key = 0;
    cat_list(surface, &key, n);
    return key;
}

const char *gui_app_cat_label(unsigned surface, int n) {
    const char *key = gui_app_cat_key(surface, n);
    return key ? gui_app_cat_label_for(key) : 0;
}

int gui_app_cat_size(unsigned surface, const char *key) {
    if (!key) return 0;
    int n = 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        struct gui_app *a = &gui_app_registry[i];
        if (gui_app_shows_in(a, surface) && a->category &&
            k_strcmp(a->category, key) == 0) n++;
    }
    return n;
}

struct gui_app *gui_app_cat_at(unsigned surface, const char *key, int n) {
    if (!key || n < 0) return 0;
    for (int i = 0; i < gui_app_registry_count; i++) {
        struct gui_app *a = &gui_app_registry[i];
        if (!gui_app_shows_in(a, surface) || !a->category) continue;
        if (k_strcmp(a->category, key) != 0) continue;
        if (n-- == 0) return a;
    }
    return 0;
}
