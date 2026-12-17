// Clipboard history (Super+V), clipboardd's half: every copy is kept,
// newest first, named by the program that made it; the same copy again
// moves up rather than twice; a restore puts an entry back as the
// clipboard -- a large one from the object the history held after the page
// moved on -- without listing it again; only CLIP_HIST_KEEP unpinned stay;
// a pin is a file in the account's home that outlives clipboardd; Clear
// keeps the pins; and a sandboxed process -- pledged, or only unveiled -- is refused. Runs as root, like
// clipacct_test: it stops and starts clipboardd. Spawned: it spawns itself
// as the sandboxed asker.
#include <dirent.h>
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "rt/sys.h"
#include "syscall_abi.h"
#include "media/uclip.h"
#include "base/utest.h"

#define SELF "/tests/cliphist_test"
#define BIG (300 * 1024)

static struct clip_hist g_h;
static struct uclip g_c;

#define WAIT_FOR(cond) ({ int _ok = 0; \
    for (int _i = 0; _i < 50 && !(_ok = (cond)); _i++) { sys_sleep_ms(100); } \
    _ok; })

static int top_is(const char *text) {
    return uclip_history_read(&g_h) && g_h.count && g_h.e[0].kind == CLIP_KIND_TEXT &&
           !strcmp(g_h.e[0].preview, text);
}

static int find(const char *text) {
    for (uint32_t i = 0; i < g_h.count; i++)
        if (g_h.e[i].kind == CLIP_KIND_TEXT && !strcmp(g_h.e[i].preview, text)) return (int)i;
    return -1;
}

static int listed(const char *text) {
    int n = 0;
    for (uint32_t i = 0; i < g_h.count; i++)
        n += g_h.e[i].kind == CLIP_KIND_TEXT && !strcmp(g_h.e[i].preview, text);
    return n;
}

static int clipboard_is(const char *text, int len) {
    uclip_load(&g_c);
    int n = 0;
    const char *s = uclip_text(&g_c, &n);
    int ok = s && n == len && !memcmp(s, text, (size_t)len);
    uclip_free(&g_c);
    return ok;
}

static int copy(const char *s) { return uclip_set_text(s, (int)strlen(s)) && WAIT_FOR(top_is(s)); }

static int pins_in(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        n += l > 4 && !strcmp(e->d_name + l - 4, ".pin");
    }
    closedir(d);
    return n;
}

static int wait_code(int pid) {
    int code = -1;
    sys_waitpid(pid, &code);
    return code;
}

static int service(const char *args) {
    int pid = sys_spawn("/bin/service", args, -1);
    return pid > 0 ? wait_code(pid) : -3000;
}

// Pledged with shm, or only UNVEILED to the clipboard (no pledge, so its
// promises are all of them): the channel is reachable, the history is not.
// 1 when clipboardd said EPERM; 3 when the channel would not open at all.
static int sandboxed(unsigned id, int unveiled) {
    if (unveiled ? unveil("shm:" CLIP_SHM_NAME, "rw") != 0 || unveil(NULL, NULL) != 0
                 : pledge("stdio shm", NULL) != 0)
        return 2;
    int r = uclip_history_ask(CLIP_REQ_HIST_RESTORE, id, 0);
    return r == -EPERM ? 1 : r == -1 ? 3 : 4;
}

int main(int argc, char **argv) {
    if (argc >= 3 && !strcmp(argv[1], "sandboxed")) return sandboxed((unsigned)atoi(argv[2]), 0);
    if (argc >= 3 && !strcmp(argv[1], "unveiled")) return sandboxed((unsigned)atoi(argv[2]), 1);

    utest_begin("cliphist_test", "clipboard history: kept, restored, pinned, trimmed",
                UTEST_VERDICT_FILE);
    if (geteuid() != 0) return utest_skip("needs root");
    if (!uclip_history_read(&g_h)) return utest_skip("clipboardd keeps no history");

    // --- kept, newest first, named -------------------------------------
    utest_check(copy("cliphist alpha") && copy("cliphist beta") && copy("cliphist gamma"),
                "three copies are each kept, the newest on top");
    int a = find("cliphist alpha"), b = find("cliphist beta"), g = find("cliphist gamma");
    utest_checkf(g == 0 && b == 1 && a == 2, "...in the order they were made (%d %d %d)", g, b, a);
    utest_checkf(!strcmp(g_h.e[0].source, "cliphist_test"), "...named by their program (\"%s\")", g_h.e[0].source);
    uint32_t count = g_h.count;
    utest_check(copy("cliphist beta"), "the same copy again goes to the top");
    utest_checkf(g_h.count == count && listed("cliphist beta") == 1, "...listed once (%u entries)",
                 (unsigned)g_h.count);

    // --- a restore -------------------------------------------------------
    a = find("cliphist alpha");
    uint32_t alpha = g_h.e[a].id;
    utest_check(uclip_history_ask(CLIP_REQ_HIST_RESTORE, alpha, 0) == 0, "an entry is restored");
    utest_check(clipboard_is("cliphist alpha", 14), "...and is the clipboard");
    utest_check(top_is("cliphist alpha") && g_h.count == count && listed("cliphist alpha") == 1,
                "...at the top, not listed twice");

    // --- a large copy, held after the page moved on ----------------------
    char *big = malloc(BIG + 1);
    for (int i = 0; big && i < BIG; i++) big[i] = (char)('a' + i % 23);
    if (big) big[BIG] = '\0';
    utest_check(big && uclip_set_text(big, BIG) &&
                WAIT_FOR(uclip_history_read(&g_h) && g_h.count && g_h.e[0].len == BIG + 1),
                "a copy past the page is kept");
    uint32_t bigid = g_h.e[0].id;
    utest_check(!strncmp(g_h.e[0].preview, big, 40), "...its preview is its start");
    // A SWEEP MUST SEE THE PAGE NAME IT first: until then the object is a
    // copy in flight, which clipboardd keeps for its copier anyway.
    sys_sleep_ms(1500);   // sleep-ok: two of clipboardd's sweeps
    utest_check(copy("cliphist after big"), "another copy replaces it on the page");
    sys_sleep_ms(1500);   // sleep-ok: two of clipboardd's sweeps, which must spare the held object
    utest_check(uclip_history_ask(CLIP_REQ_HIST_RESTORE, bigid, 0) == 0 && clipboard_is(big, BIG),
                "...and it is restored whole from the object the history held");

    // --- files -----------------------------------------------------------
    uclip_begin(&g_c, UCLIP_COPY);
    uclip_add(&g_c, "/tmp/one.txt");
    uclip_add(&g_c, "/tmp/two.txt");
    utest_check(uclip_commit(&g_c) &&
                WAIT_FOR(uclip_history_read(&g_h) && g_h.e[0].kind == CLIP_KIND_FILES && g_h.e[0].count == 2 &&
                         !strcmp(g_h.e[0].preview, "/tmp/one.txt") &&
                         !strcmp(g_h.e[0].preview + 13, "/tmp/two.txt")),
                "a copy of files is kept with its paths");

    // --- pins ------------------------------------------------------------
    int fd = sys_shm_open(CLIP_SHM_NAME, 0, 0);
    volatile struct clip_page *pg = fd >= 0 ? sys_mmap(0, sizeof(struct clip_page), SYS_PROT_READ,
                                                        SYS_MAP_SHARED, fd, 0) : 0;
    if (fd >= 0) sys_close(fd);
    struct passwd *owner = pg && pg != (void *)-1 ? getpwuid(pg->uid) : 0;
    char dir[256] = "";
    if (owner) snprintf(dir, sizeof dir, "%s/.local/share/clipboard", owner->pw_dir);
    int pins0 = pins_in(dir);
    uclip_history_read(&g_h);
    g = find("cliphist gamma");
    uint32_t gamma = g >= 0 ? g_h.e[g].id : 0;
    utest_check(gamma && uclip_history_ask(CLIP_REQ_HIST_PIN, gamma, 1) == 0, "an entry is pinned");
    utest_checkf(dir[0] && pins_in(dir) == pins0 + 1, "...as a file in the account's home (%s)", dir);

    // --- the sandbox -----------------------------------------------------
    char arg[32];
    snprintf(arg, sizeof arg, "sandboxed %u", (unsigned)alpha);
    int pid = sys_spawn(SELF, arg, -1);
    int code = pid > 0 ? wait_code(pid) : -1;
    utest_checkf(code == 1, "a pledged process is refused the history (EPERM, got %d)", code);
    // THE ACCOUNT'S OWN PROCESS, only unveiled: its promises are all of
    // them, so only its program's path tells it from the compositor.
    snprintf(arg, sizeof arg, "unveiled %u", (unsigned)alpha);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = arg;
    o.flags = SPAWN_CREDS;
    o.uid = o.gid = pg && pg != (void *)-1 ? pg->uid : 0;
    pid = o.uid ? sys_spawn_opts(SELF, &o) : -1;
    code = pid > 0 ? wait_code(pid) : -1;
    utest_checkf(code == 1, "...and so is the account's own process that only unveiled the clipboard (EPERM, got %d)",
                 code);

    // --- trimmed, cleared ------------------------------------------------
    char line[48];
    for (int i = 0; i < CLIP_HIST_KEEP + 5; i++) {
        snprintf(line, sizeof line, "cliphist filler %02d", i);
        // EACH ONE SEEN before the next: two copies before clipboardd runs
        // keep the second (history.c), which a person never makes.
        int seen = uclip_set_text(line, (int)strlen(line)) && WAIT_FOR(top_is(line));
        if (!seen) { utest_checkf(0, "copy %d is kept", i); break; }
    }
    utest_check(top_is(line), "a run of copies is kept up to the last");
    int unpinned = 0;
    for (uint32_t i = 0; i < g_h.count; i++) unpinned += !(g_h.e[i].flags & CLIP_HIST_PINNED);
    utest_checkf(unpinned == CLIP_HIST_KEEP, "...%d unpinned stay (%d)", CLIP_HIST_KEEP, unpinned);
    utest_check(find("cliphist gamma") >= 0, "...and the pin is kept past them");
    utest_check(uclip_history_ask(CLIP_REQ_HIST_CLEAR, 0, 0) == 0 && uclip_history_read(&g_h),
                "Clear all");
    int only_pins = g_h.count > 0;
    for (uint32_t i = 0; i < g_h.count; i++) only_pins &= (g_h.e[i].flags & CLIP_HIST_PINNED) != 0;
    utest_checkf(only_pins && find("cliphist gamma") >= 0, "...leaves the pins (%u)", (unsigned)g_h.count);

    // --- a pin outlives clipboardd ----------------------------------------
    utest_check(service("stop clipboardd") == 0 && service("start clipboardd") == 0,
                "clipboardd stops and starts");
    utest_check(WAIT_FOR(uclip_history_read(&g_h) && find("cliphist gamma") >= 0),
                "...and the pinned entry is listed again");
    g = find("cliphist gamma");
    utest_check(g >= 0 && (g_h.e[g].flags & CLIP_HIST_PINNED) &&
                uclip_history_ask(CLIP_REQ_HIST_RESTORE, g_h.e[g].id, 0) == 0 &&
                clipboard_is("cliphist gamma", 14), "...and restores");
    utest_check(g >= 0 && uclip_history_ask(CLIP_REQ_HIST_PIN, g_h.e[g].id, 0) == 0 && pins_in(dir) == pins0,
                "unpinned, its file goes");
    uclip_history_read(&g_h);
    g = find("cliphist gamma");
    utest_check(g >= 0 && uclip_history_ask(CLIP_REQ_HIST_REMOVE, g_h.e[g].id, 0) == 0 &&
                uclip_history_read(&g_h) && find("cliphist gamma") < 0, "an entry is removed");
    free(big);
    return utest_end();
}
