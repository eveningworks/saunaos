// info.c -- game information in the launcher (info.h).
//
// THIS READS NOTHING FROM THE NETWORK, NOR ANY XML, JPEG OR PNG: /bin/gameinfo fetches, and reads in a sandbox; here are
// its lines, its kept file and QOI pictures. One gameinfo at a time, on a worker thread: the download, else the pictures
// asked for, a few to a run so that they show as they come.
#include "apps/apps/retrolauncher/info.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "apps/apps/retrolauncher/retrolauncher.h"
#include "base/uappend.h"
#include "base/ucapture.h"
#include "base/uconf.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "ui/uapp.h"
#include "ui/uui_button.h"
#include "ui/uui_herocard.h"
#include "ui/utheme.h"

#define GAMEINFO_BIN "/bin/gameinfo"
#define PIXELS_MAX (640 * 480)               // gameinfo's largest
#define QOI_MAX (4u << 20)
#define BATCH 6

static struct uapp *g_app;
static int g_post;
static struct ginfo g_db;
static char *g_file;
static int g_gen;

// --- which game a program is -----------------------------------------------------------------------------------

struct said { char *exe; int id; };          // the person's word: 0 none of them
static struct said *g_said;
static int g_nsaid, g_said_cap;

// `games=ID:PATH|...` in the launcher's state; a path is written as a URL writes '|', '#' and '%' (rconf_path()).
static void said_load(void) {
    struct etc_config_buf buf;
    char *v = uconf_load(LAUNCHER_CONF, &buf) ? uconf_buf_dup(&buf, 0, "games") : 0;
    for (char *e = v ? strtok(v, "|") : 0; e; e = strtok(0, "|")) {
        char *c = strchr(e, ':'), *exe = c && UGROW(g_said, g_said_cap, g_nsaid + 1) ? strdup(c + 1) : 0;
        if (!exe) continue;
        rconf_plain(exe);
        g_said[g_nsaid++] = (struct said){ exe, atoi(e) };
    }
    free(v);
    etc_config_buf_free(&buf);
}

static int said_at(const char *exe) {
    for (int i = 0; i < g_nsaid; i++) if (!strcmp(g_said[i].exe, exe)) return i;
    return -1;
}

void rinfo_choose(const char *exe, int id) {
    int i = said_at(exe);
    if (i < 0) {
        char *e = UGROW(g_said, g_said_cap, g_nsaid + 1) ? strdup(exe) : 0;
        if (!e) return;
        g_said[i = g_nsaid++].exe = e;
    }
    g_said[i].id = id;
    g_gen++;
    struct k_text t;
    uappend_grow(&t);
    for (int k = 0; k < g_nsaid; k++) {
        char *p = rconf_path(g_said[k].exe);
        if (p) k_append(&t, "%s%d:%s", k ? "|" : "", g_said[k].id, p);
        free(p);
    }
    char *v = uappend_take(&t);
    if (v) uconf_set(LAUNCHER_CONF, "games", v);
    free(v);
    ulogf("retrolauncher: game %d chosen for %s\n", id, exe);
}

int rinfo_gen(void) { return g_db.ngame ? g_gen : 0; }
const struct ginfo *rinfo_db(void) { return &g_db; }
const struct ginfo_game *rinfo_at(int i) { return i >= 0 && i < g_db.ngame ? &g_db.game[i] : 0; }

int rinfo_game(const char *exe, const char *name, int dos, int automatic) {
    int s = said_at(exe);
    if (s >= 0) return g_said[s].id ? ginfo_by_id(&g_db, g_said[s].id) : -1;
    return automatic ? ginfo_match(&g_db, name, dos) : -1;
}

char *rinfo_about(int i) { return rinfo_at(i) ? ginfo_text(&g_db, g_file, rinfo_at(i)) : 0; }

static void db_load(void) {
    ginfo_free(&g_db);
    ginfo_load(&g_db, g_file);
    g_gen++;
    ulogf("retrolauncher: game information %d games\n", g_db.ngame);
}

// --- the worker ------------------------------------------------------------------------------------------------

enum { JOB_NONE, JOB_UPDATE, JOB_PICTURES, JOB_REMOVE };
static struct {
    int kind;                                // this thread's: what is out
    char spec[BATCH][32];
    int nspec;
    // The worker's, and read here only once `done` says so.
    char why[240];
    int ok, got;
    // Both threads', by __atomic.
    int percent, reading, mb, mb_all, moved, done, pid;
    volatile int stop;
} g_job;
static int *g_want, g_nwant, g_want_cap;     // pictures: id * GINFO_PICTURES + which, in the order they were asked for
static int g_asked;                          // ...how many of them were: the rest wait

static char *from_url(void) {
    static char url[256];
    return uconf_get(LAUNCHER_CONF, "gameinfo_from", url, sizeof url) && url[0] ? url : 0;
}

static void heard(void *ctx, char *l) {
    (void)ctx;
    int pc;
    unsigned long long done, all;
    if (!strncmp(l, "failed ", 7)) { snprintf(g_job.why, sizeof g_job.why, "%s", l + 7); return; }
    if (!strncmp(l, "got ", 4)) { g_job.got++; return; }
    int reading = !strncmp(l, "reading ", 8);
    if (sscanf(l, "%*s %d %llu %llu", &pc, &done, &all) != 3) return;
    __atomic_store_n(&g_job.reading, reading, __ATOMIC_RELAXED);
    __atomic_store_n(&g_job.percent, pc, __ATOMIC_RELAXED);
    __atomic_store_n(&g_job.mb, (int)(done >> 20), __ATOMIC_RELAXED);
    __atomic_store_n(&g_job.mb_all, (int)(all >> 20), __ATOMIC_RELAXED);
    __atomic_store_n(&g_job.moved, 1, __ATOMIC_RELEASE);
    if (g_job.stop) { int pid = __atomic_load_n(&g_job.pid, __ATOMIC_ACQUIRE); if (pid) kill(pid, SIGTERM); }
    uapp_post(g_app, g_post, 0);
}

static void *work(void *arg) {
    (void)arg;
    char *argv[BATCH + 8], *from = from_url();
    int n = 0;
    argv[n++] = "gameinfo";
    argv[n++] = "--lines";
    if (from) { argv[n++] = "--from"; argv[n++] = from; }
    argv[n++] = g_job.kind == JOB_UPDATE ? "update" : g_job.kind == JOB_REMOVE ? "remove" : "picture";
    for (int i = 0; i < g_job.nspec; i++) argv[n++] = g_job.spec[i];
    argv[n] = 0;
    g_job.ok = ucapture_lines(GAMEINFO_BIN, argv, &g_job.pid, heard, 0) == 0;
    __atomic_store_n(&g_job.done, 1, __ATOMIC_RELEASE);
    uapp_post(g_app, g_post, 0);
    return 0;
}

static void start(int kind) {
    if (!g_app || g_job.kind) return;
    g_job.kind = kind;
    g_job.ok = g_job.got = g_job.percent = g_job.reading = g_job.mb = g_job.mb_all = g_job.moved = g_job.done = g_job.stop = 0;
    g_job.why[0] = 0;
    if (kind != JOB_PICTURES) g_job.nspec = 0;
    if (uapp_thread_start(g_app, 0, work, 0) != 0) {         // never on the window's thread: it may take minutes
        snprintf(g_job.why, sizeof g_job.why, "there is not enough memory");
        g_job.done = 1;
    }
}

static void next_pictures(void) {
    if (g_job.kind || !g_app || g_asked == g_nwant) return;
    for (g_job.nspec = 0; g_job.nspec < BATCH && g_asked < g_nwant; g_asked++)
        snprintf(g_job.spec[g_job.nspec++], sizeof g_job.spec[0], "%d:%s", g_want[g_asked] / GINFO_PICTURES,
                 g_want[g_asked] % GINFO_PICTURES == GINFO_BOX ? "box" : "shot");
    start(JOB_PICTURES);
}

int rinfo_picture(int i, int which, long long *stamp) {
    const struct ginfo_game *e = rinfo_at(i);
    if (!e) return 0;
    struct stat st;
    char *path = ginfo_picture(e->id, which);
    int there = path && stat(path, &st) == 0;
    free(path);
    if (there) { *stamp = (long long)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec + e->id; return 1; }
    if (!(which == GINFO_BOX ? e->box : e->shot)[0]) return 0;
    int want = e->id * GINFO_PICTURES + which;
    for (int k = 0; k < g_nwant; k++) if (g_want[k] == want) return 0;
    if (!UGROW(g_want, g_want_cap, g_nwant + 1)) return 0;
    // A page's box goes before the lists' pictures still waiting: it is being looked at.
    int at = which == GINFO_BOX ? g_asked : g_nwant;
    memmove(g_want + at + 1, g_want + at, sizeof *g_want * (size_t)(g_nwant - at));
    g_want[at] = want;
    g_nwant++;
    return 0;
}

int rinfo_picture_load(int i, int which, struct uimg *out) {
    memset(out, 0, sizeof *out);
    const struct ginfo_game *e = rinfo_at(i);
    char *path = e ? ginfo_picture(e->id, which) : 0;
    int rc = path ? uimg_load_qoi(path, QOI_MAX, PIXELS_MAX, out) : -1;
    free(path);
    return rc == 0 ? 0 : -1;
}

// --- the card --------------------------------------------------------------------------------------------------

static int g_remove;                         // a removal asked for: once the worker is free, before a download

enum { CARD_OFF, CARD_ASK, CARD_BUSY, CARD_FAILED };
static struct uui_herocard g_card;
static int g_card_is, g_not_removed;       // the second: CARD_FAILED is a removal's

static void card_says(void) {
    static const char *const GO[] = { 0, "Download", "Cancel", "Try again" };
    char t[320];
    const char *title = "Find out about your games?";
    if (g_card_is == CARD_BUSY && g_job.kind == JOB_UPDATE && !g_job.reading) {
        title = "Downloading game information";
        if (g_job.mb_all) snprintf(t, sizeof t, "%d of %d MB", g_job.mb, g_job.mb_all);
        else if (g_job.mb) snprintf(t, sizeof t, "%d MB", g_job.mb);   // a server that does not say how much there is
        else snprintf(t, sizeof t, "Connecting...");
    } else if (g_card_is == CARD_BUSY && g_job.kind != JOB_UPDATE) {   // its turn comes: rinfo_tick()
        title = "Downloading game information";
        snprintf(t, sizeof t, "Waiting...");
    } else if (g_card_is == CARD_BUSY) {
        title = "Reading the list of games";
        snprintf(t, sizeof t, "Only the MS-DOS and Windows 3.x games are kept.");
    } else if (g_card_is == CARD_FAILED) {
        title = g_not_removed ? "The game information was not removed" : "The game information was not downloaded";
        snprintf(t, sizeof t, "%c%s.", g_job.why[0] >= 'a' && g_job.why[0] <= 'z' ? g_job.why[0] - 32 : g_job.why[0], g_job.why + 1);
    } else {
        snprintf(t, sizeof t, "Descriptions, years, ratings and box covers from the LaunchBox Games Database. One download "
                 "of 107 MB; about 8 MB is kept. Games are looked up on this computer; a picture is fetched from "
                 "LaunchBox, one game at a time.");
    }
    uui_herocard_set(&g_card, "tb-find", title, t);
    g_card.show_bar = g_card_is == CARD_BUSY;
    uui_progress_set(&g_card.bar, g_job.kind == JOB_UPDATE ? g_job.percent * 10 : 0);
    g_card.button[0].label = GO[g_card_is];
    g_card.button[0].bg = g_card_is == CARD_BUSY ? UUI_ROLE(control_bg) : UUI_ROLE(accent);
    g_card.button[0].fg = g_card_is == CARD_BUSY ? UUI_ROLE(text) : UUI_ROLE(accent_text);
    g_card.button[1].label = g_card_is == CARD_BUSY ? 0 : "Not now";
}

static void card_set(int is) {
    g_card_is = is;
    card_says();
    static const char *const WORD[] = { "off", "ask", "busy", "failed" };
    ulogf("retrolauncher: information card %s%s%s\n", WORD[is], is == CARD_FAILED ? ": " : "", is == CARD_FAILED ? g_job.why : "");
}

struct uui_herocard *rinfo_card(void) { return &g_card; }
int rinfo_card_shown(void) { return g_card_is != CARD_OFF; }

void rinfo_offer(void) {
    if (g_card_is != CARD_BUSY) card_set(CARD_ASK);
}

void rinfo_go(void) {
    if (g_card_is == CARD_BUSY) {                // Cancel
        if (g_job.kind != JOB_UPDATE) { card_set(CARD_ASK); return; }   // it had not begun
        g_job.stop = 1;                          // the worker's end says the rest
        int pid = __atomic_load_n(&g_job.pid, __ATOMIC_ACQUIRE);
        if (pid) kill(pid, SIGTERM);
        return;
    }
    if (g_card_is == CARD_FAILED && g_not_removed) { g_remove = 1; card_set(CARD_OFF); return; }
    if (!g_remove) start(JOB_UPDATE);            // or once what is out is done: rinfo_tick()
    card_set(CARD_BUSY);
}

void rinfo_not_now(void) {
    uconf_set(LAUNCHER_CONF, "gameinfo", "not-now");
    card_set(CARD_OFF);
}

void rinfo_remove(void) {
    if (!g_db.ngame || g_card_is == CARD_BUSY) return;
    ginfo_free(&g_db);
    g_gen++;
    g_nwant = g_asked = 0;
    g_remove = 1;
}

// --- what came of it -------------------------------------------------------------------------------------------

int rinfo_tick(void) {
    int what = 0;
    if (g_job.kind == JOB_UPDATE && __atomic_exchange_n(&g_job.moved, 0, __ATOMIC_ACQUIRE)) { card_says(); what |= RINFO_CARD; }
    if (g_job.kind && __atomic_load_n(&g_job.done, __ATOMIC_ACQUIRE)) {
        int kind = g_job.kind;
        g_job.kind = JOB_NONE;
        if (kind == JOB_PICTURES) {
            ulogf("retrolauncher: %d of %d pictures fetched\n", g_job.got, g_job.nspec);
            what |= g_job.got ? RINFO_PICTURES : 0;
            if (!g_job.got && g_job.nspec == BATCH) g_asked = g_nwant;   // no network: not each of them in vain
        } else if (kind == JOB_REMOVE) {
            g_not_removed = !g_job.ok;
            if (!g_job.ok) db_load();            // what is left of it
            if (g_card_is != CARD_BUSY) card_set(g_job.ok ? CARD_ASK : CARD_FAILED);   // else a download was asked for since
            what |= RINFO_GAMES;
        } else if (g_job.ok) {
            g_nwant = g_asked = 0;               // a newer list may name others
            db_load();
            card_set(CARD_OFF);
            what |= RINFO_GAMES;
        } else {
            if (!g_job.why[0]) snprintf(g_job.why, sizeof g_job.why, "gameinfo could not be run");
            g_not_removed = 0;
            card_set(g_job.stop ? CARD_ASK : CARD_FAILED);
            what |= RINFO_CARD;
        }
    }
    if (g_remove && !g_job.kind) { g_remove = 0; start(JOB_REMOVE); }
    if (g_card_is == CARD_BUSY && !g_job.kind) { start(JOB_UPDATE); card_says(); what |= RINFO_CARD; }
    next_pictures();
    return what;
}

void rinfo_init(int go_code, int no_code, int post) {
    g_post = post;
    g_file = ginfo_file();
    uui_herocard_init(&g_card);
    uui_button_init(&g_card.button[0], 0, 0, 0, 0, 0, UUI_ROLE(accent), UUI_ROLE(accent_text), go_code);
    uui_button_init(&g_card.button[1], 0, 0, 0, 0, 0, UUI_ROLE(control_bg), UUI_ROLE(text), no_code);
    said_load();
    db_load();
    char v[16];
    int no = uconf_get(LAUNCHER_CONF, "gameinfo", v, sizeof v) && !strcmp(v, "not-now");
    card_set(g_db.ngame || no ? CARD_OFF : CARD_ASK);
}

void rinfo_open(struct uapp *a) { g_app = a; }

void rinfo_end(void) {
    int pid = __atomic_load_n(&g_job.pid, __ATOMIC_ACQUIRE);
    if (pid && g_job.kind != JOB_REMOVE) kill(pid, SIGTERM);   // a removal finishes by itself
    if (g_remove) free(ucapture(GAMEINFO_BIN, (char *[]){ "gameinfo", "remove", 0 }));
}
