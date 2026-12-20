// The Start menu's pins and history -- see ustartstore.h.
#include "base/ustartstore.h"
#include "base/uappreg.h"
#include "base/uconf.h"
#include "base/usetting.h"
#include "string.h"
#include "kfmt.h"
#include "rt/sys.h"
#include <stdlib.h>
#include <string.h>

#define START_CONF "start-menu.conf"

static struct start_store_io g_io = { uconf_load, 0, 0 };
void start_store_use(const struct start_store_io *io) { g_io = *io; }

static long long g_gen = -1;   // the file's generation as loaded
int start_store_stale(void) { return uconf_generation(START_CONF) != g_gen; }

static int put(const char *key, const char *value) { return !g_io.set || g_io.set(START_CONF, key, value); }

// One row per app the machine has launched, as many as there are, each
// id its own allocation. An id not in the registry any more stays in the
// FILE (an app may come back) but is not read into memory.
struct run_row {
    char *id;
    uint32_t count;
    uint32_t seq;
};

static struct run_row *g_runs;
static int g_run_count, g_run_cap;

static char **g_pins;
static int g_pin_count, g_pin_cap;

// THE TASKBAR'S PINS, a second ordered list in the same file under
// `taskbar` (wm_taskbar.h). Absent, the shipped defaults stand; present
// -- even empty -- it is what the person made.
static char **g_tb;
static int g_tb_count, g_tb_cap, g_tb_set;
static const char *const TB_DEFAULTS[] = { "files", "browser", "terminal" };

// Room for one more in a growing array; 0 when out of memory.
static int grow(void **arr, int *cap, int count, size_t each) {
    if (count < *cap) return 1;
    int n = *cap ? *cap * 2 : 16;
    void *g = realloc(*arr, each * (size_t)n);
    if (!g) return 0;
    *arr = g;
    *cap = n;
    return 1;
}

static int add_to(char ***list, int *count, int *cap, const char *id, size_t n) {
    if (!grow((void **)list, cap, *count, sizeof **list)) return 0;
    char *c = malloc(n + 1);
    if (!c) return 0;
    k_memcpy(c, id, n);
    c[n] = '\0';
    (*list)[(*count)++] = c;
    return 1;
}

static int add_pin(const char *id, size_t n) { return add_to(&g_pins, &g_pin_count, &g_pin_cap, id, n); }
static int add_tb(const char *id, size_t n) { return add_to(&g_tb, &g_tb_count, &g_tb_cap, id, n); }

static void clear(void) {
    for (int i = 0; i < g_run_count; i++) free(g_runs[i].id);
    for (int i = 0; i < g_pin_count; i++) free(g_pins[i]);
    for (int i = 0; i < g_tb_count; i++) free(g_tb[i]);
    g_run_count = g_pin_count = g_tb_count = 0;
    g_tb_set = 0;
}

// `run.<id>`, allocated: free() it. NULL when out of memory.
static char *run_key(const char *id) {
    size_t n = k_strlen(id) + 5;
    char *k = malloc(n);
    if (k) k_snprintf(k, n, "run.%s", id);
    return k;
}

static uint32_t g_seq;     // the newest sequence number handed out
static int g_loaded;

// --- the file ---------------------------------------------------------

// `pinned` is a WORD LIST rather than one key per pin, because the
// ORDER is the value: a list keeps it in one place, where `pin.3=x`
// would encode it as index numbers that have to be renumbered whenever
// something in the middle is removed.
static void parse_list(const char *raw, int (*add)(const char *, size_t)) {
    const char *p = raw;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        const char *id = p;
        while (*p && *p != ' ' && *p != ',') p++;
        if (!add(id, (size_t)(p - id))) return;
    }
}
static void parse_pins(const char *raw) { parse_list(raw, add_pin); }

static struct run_row *row_for(const char *app_id, int create) {
    if (!app_id || !app_id[0]) return 0;
    for (int i = 0; i < g_run_count; i++)
        if (k_strcmp(g_runs[i].id, app_id) == 0) return &g_runs[i];
    if (!create || !grow((void **)&g_runs, &g_run_cap, g_run_count, sizeof *g_runs)) return 0;
    char *id = malloc(k_strlen(app_id) + 1);
    if (!id) return 0;
    k_strlcpy(id, app_id, k_strlen(app_id) + 1);
    struct run_row *r = &g_runs[g_run_count++];
    r->id = id;
    r->count = 0;
    r->seq = 0;
    return r;
}

// `run.<id> = <count> <seq>`. Two numbers on one line rather than two
// keys: they are written together, always, and a row that had one
// without the other would be a state this code would then have to have
// an opinion about.
static void parse_run(const char *key, const char *value) {
    struct run_row *r = row_for(key, 1);
    if (!r) return;
    uint32_t count = 0, seq = 0;
    const char *p = value;
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9') count = count * 10 + (uint32_t)(*p++ - '0');
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9') seq = seq * 10 + (uint32_t)(*p++ - '0');
    r->count = count;
    r->seq = seq;
    if (seq > g_seq) g_seq = seq;
}

static void tb_defaults(void) {
    if (g_tb_set) return;
    for (unsigned i = 0; i < sizeof TB_DEFAULTS / sizeof TB_DEFAULTS[0]; i++)
        add_tb(TB_DEFAULTS[i], k_strlen(TB_DEFAULTS[i]));
}

void start_store_load(void) {
    clear();
    g_seq = 0;
    g_loaded = 1;

    // ONE read, many questions -- etc_config_get() re-reads the whole
    // document per key, and this file has a row per app.
    struct etc_config_buf cfg;
    g_gen = uconf_generation(START_CONF);   // before the read: a write during it reads as stale
    if (!g_io.load(START_CONF, &cfg)) { tb_defaults(); return; }   // no file yet: a first boot

    char *raw = malloc(cfg.size + 1);   // a value is never longer than its file
    if (raw && etc_config_buf_get(&cfg, "pinned", raw, cfg.size + 1)) parse_pins(raw);
    if (raw && etc_config_buf_get(&cfg, "taskbar", raw, cfg.size + 1)) {
        g_tb_set = 1;
        parse_list(raw, add_tb);
    }
    free(raw);

    // ASKED PER INSTALLED APP, because the config parser answers for a
    // key and does not enumerate them. What that costs is history for
    // an app that is not installed RIGHT NOW: it stays in the file --
    // uconf_set() preserves every line it was not asked about -- and
    // comes back with the app, it is simply not in memory meanwhile.
    // Which is the correct behaviour anyway: the menu can only list
    // apps that exist.
    char value[32];
    for (int i = 0; i < gui_app_registry_count; i++) {
        const char *id = gui_app_registry[i].app_id;
        if (!id || !id[0]) continue;
        char *key = run_key(id);
        if (key && etc_config_buf_get(&cfg, key, value, sizeof value)) parse_run(id, value);
        free(key);
    }
    etc_config_buf_free(&cfg);
    tb_defaults();
}

static void write_list(const char *key, char **ids, int n) {
    size_t cap = 1;
    for (int i = 0; i < n; i++) cap += k_strlen(ids[i]) + 1;
    char *list = malloc(cap);
    if (!list) { sys_eprint("start: no memory to write " START_CONF "\n"); return; }
    size_t used = 0;
    for (int i = 0; i < n; i++) {
        if (used) list[used++] = ' ';
        size_t l = k_strlen(ids[i]);
        k_memcpy(list + used, ids[i], l);
        used += l;
    }
    list[used] = '\0';
    if (!put(key, list)) sys_eprint("start: could not write " START_CONF "\n");
    free(list);
}

static void write_pins(void) { write_list("pinned", g_pins, g_pin_count); }

// --- favourites -------------------------------------------------------

int start_store_pin_index(const char *app_id) {
    if (!g_loaded) start_store_load();
    if (!app_id) return -1;
    for (int i = 0; i < g_pin_count; i++)
        if (k_strcmp(g_pins[i], app_id) == 0) return i;
    return -1;
}

int start_store_is_pinned(const char *app_id) {
    return start_store_pin_index(app_id) >= 0;
}

int start_store_pin_count(void) {
    if (!g_loaded) start_store_load();
    return g_pin_count;
}

const char *start_store_pin_at(int n) {
    if (!g_loaded) start_store_load();
    if (n < 0 || n >= g_pin_count) return 0;
    return g_pins[n];
}

void start_store_pin(const char *app_id) {
    if (!app_id || !app_id[0]) return;
    if (start_store_is_pinned(app_id)) return;
    if (!add_pin(app_id, k_strlen(app_id))) return;
    write_pins();
}

void start_store_unpin(const char *app_id) {
    int i = start_store_pin_index(app_id);
    if (i < 0) return;
    free(g_pins[i]);
    for (int j = i; j < g_pin_count - 1; j++) g_pins[j] = g_pins[j + 1];
    g_pin_count--;
    write_pins();
}

// --- the taskbar's pins -------------------------------------------------

int start_store_tb_index(const char *app_id) {
    if (!g_loaded) start_store_load();
    if (!app_id) return -1;
    for (int i = 0; i < g_tb_count; i++)
        if (k_strcmp(g_tb[i], app_id) == 0) return i;
    return -1;
}

int start_store_tb_count(void) {
    if (!g_loaded) start_store_load();
    return g_tb_count;
}

const char *start_store_tb_at(int n) {
    if (!g_loaded) start_store_load();
    return n >= 0 && n < g_tb_count ? g_tb[n] : 0;
}

static void tb_write(void) {
    g_tb_set = 1;
    write_list("taskbar", g_tb, g_tb_count);
}

void start_store_tb_pin(const char *app_id) {
    if (!app_id || !app_id[0] || start_store_tb_index(app_id) >= 0) return;
    if (!add_tb(app_id, k_strlen(app_id))) return;
    tb_write();
}

void start_store_tb_unpin(const char *app_id) {
    int i = start_store_tb_index(app_id);
    if (i < 0) return;
    free(g_tb[i]);
    for (int j = i; j < g_tb_count - 1; j++) g_tb[j] = g_tb[j + 1];
    g_tb_count--;
    tb_write();
}

void start_store_tb_reorder(const char *const *ids, int n) {
    if (!g_loaded) start_store_load();
    // Only a permutation of what is pinned: a stale id is dropped, a
    // pin the caller did not name keeps its place at the end.
    char **was = g_tb;
    int was_n = g_tb_count;
    g_tb = 0; g_tb_count = 0; g_tb_cap = 0;
    for (int k = 0; k < n; k++)
        for (int i = 0; i < was_n; i++)
            if (was[i] && !k_strcmp(was[i], ids[k])) { add_tb(was[i], k_strlen(was[i])); free(was[i]); was[i] = 0; }
    for (int i = 0; i < was_n; i++) if (was[i]) { add_tb(was[i], k_strlen(was[i])); free(was[i]); }
    free(was);
    tb_write();
}

// --- launches ---------------------------------------------------------

void start_store_record_launch(const char *app_id) {
    if (!g_loaded) start_store_load();
    struct run_row *r = row_for(app_id, 1);
    if (!r) return;
    r->count++;
    r->seq = ++g_seq;

    char *key = run_key(r->id), value[32];
    k_snprintf(value, sizeof value, "%u %u", r->count, r->seq);
    if (!key || !put(key, value)) sys_eprint("start: could not record a launch in " START_CONF "\n");
    free(key);
}

uint32_t start_store_launch_count(const char *app_id) {
    if (!g_loaded) start_store_load();
    struct run_row *r = row_for(app_id, 0);
    return r ? r->count : 0;
}

uint32_t start_store_last_seq(const char *app_id) {
    if (!g_loaded) start_store_load();
    struct run_row *r = row_for(app_id, 0);
    return r ? r->seq : 0;
}

void start_store_forget_launches(void) {
    if (!g_loaded) start_store_load();
    if (!g_run_count) return;
    for (int i = 0; i < g_run_count; i++) {
        char *key = run_key(g_runs[i].id);
        if (key && g_io.unset) g_io.unset(START_CONF, key);
        free(key);
        free(g_runs[i].id);
    }
    g_run_count = 0;
    g_seq = 0;
}

int start_store_recent_on(void) {
    char v[16];
    if (!usetting_get("desktop.start.recent", v, sizeof v) || k_strcmp(v, "off")) return 1;
    start_store_forget_launches();
    return 0;
}
