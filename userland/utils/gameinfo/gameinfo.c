// gameinfo -- what is known of the MS-DOS and Windows 3.x games: the LaunchBox Games Database's part for them, downloaded
// when asked and kept on this machine. Retro Launcher runs it and shows what it keeps; anyone else may ask it by name.
//
// THIS PROCESS TALKS TO THE NETWORK AND READS NOTHING IT GETS. A 107 MB .zip of XML and a picture from a server are
// hostile input: a forked child reads each in a sandbox (pledge), the .zip's with that one file in view and a picture's
// with none, and hands back bytes this only writes down. The launcher in turn reads the kept file and QOI, never XML,
// JPEG or PNG.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "base/uargs.h"
#include "base/udatadir.h"
#include "base/ufileop.h"
#include "base/ugrow.h"
#include "base/upartfile.h"
#include "base/uprogress.h"
#include "common/gameinfo.h"
#include "media/uimg.h"
#include "uhttp.h"
#include "utils/gameinfo/build.h"

#define DATABASE_URL "https://gamesdb.launchbox-app.com"
#define PICTURES_URL "https://images.launchbox-app.com"
#define PICTURE_BYTES_MAX (24 << 20)         // as it comes; the largest seen are a few MB
#define PICTURE_PIXELS_MAX (40l * 1000 * 1000)
#define XML_BYTES 531000000ull               // about how much there is to read: for a percentage, no more
#define CONNECT_MS 20000
#define SILENT_MS 30000                      // a server that says nothing for this long has gone

static const char *g_from;
static int g_insecure, g_lines;

static const struct uargs_opt OPTS[] = {
    { "from", 0, "URL", "fetch from this server instead, both the database and the pictures", 0, &g_from, 0 },
    { "insecure", 'k', 0, "do not check the server's certificate", &g_insecure, 0, 0 },
    { "lines", 0, 0, "say how far it is a line at a time, for a program to read", &g_lines, 0, 0 },
    { 0 }
};
static const struct uargs_cmd CMDS[] = {
    { "update", 0, "download the database (107 MB) and keep its MS-DOS and Windows 3.x games" },
    { "find", "NAME", "the games called something like NAME, the likest first" },
    { "show", "NAME|ID", "what is known of one game" },
    { "picture", "ID:box|ID:shot...", "fetch a game's box cover or title screen" },
    { "remove", 0, "delete everything kept, pictures too" },
    { 0 }
};
static const struct uargs_prog PROG = {
    .name = "gameinfo",
    .usage = "[OPTION]... COMMAND [ARG]...",
    .summary = "Years, makers, descriptions and pictures of MS-DOS and Windows 3.x games,\n"
               "from the LaunchBox Games Database, for Retro Launcher and for you.",
    .opts = OPTS,
    .cmds = CMDS,
    .notes = "Names are looked up on this machine. Fetching a picture asks the picture\n"
             "server for that game's file.\n\n"
             "Exit status: 0 done, 1 not found or it failed, 2 a usage error.",
};

// --- stopping --------------------------------------------------------------------------------------------------

// AT ONCE, from the signal: a read waiting on a silent server would not hear of a flag for half a minute. What is half
// done is a child and files by name, and both can be ended here.
static volatile sig_atomic_t g_child;
static char *volatile g_half[3];             // files to delete, NULL none: the download, as it comes and whole; one written
static void on_stop(int sig) {
    if (g_child > 0) kill((pid_t)g_child, SIGKILL);
    for (int i = 0; i < 3; i++) if (g_half[i]) unlink(g_half[i]);
    _exit(128 + sig);
}

static int fail(const char *what) {
    if (g_lines) { printf("failed %s\n", what); fflush(stdout); }
    else fprintf(stderr, "gameinfo: %s\n", what);
    return 1;
}

// --- how far it is ---------------------------------------------------------------------------------------------

static struct uprogress g_bar;
static int g_phase = -1, g_percent = -1;     // the second: megabytes, where there is no total
enum { DOWNLOADING, READING };

static void say(int phase, unsigned long long done, unsigned long long total) {
    static const char *const WORD[] = { "Downloading", "Reading" };
    int pc = total ? done >= total ? 100 : (int)(done * 100 / total) : 0, step = total ? pc : (int)(done >> 20);
    if (g_lines) {
        if (phase == g_phase && step == g_percent) return;
        printf("%s %d %llu %llu\n", phase == READING ? "reading" : "downloading", pc, done, total);
        fflush(stdout);
    } else {
        if (phase != g_phase) {
            if (g_phase >= 0) uprogress_end(&g_bar);
            uprogress_begin(&g_bar, 2, total);
            g_bar.label = WORD[phase];
        }
        g_bar.total = total;
        uprogress_set(&g_bar, done);
    }
    g_phase = phase;
    g_percent = step;
}
static void downloaded(void *ctx, unsigned long got, unsigned long total) { (void)ctx; say(DOWNLOADING, got, total); }
static void read_so_far(unsigned long long done) { say(READING, done < XML_BYTES ? done : XML_BYTES, XML_BYTES); }

// --- update ----------------------------------------------------------------------------------------------------

// The child: the .zip read and the kept file written to `fd`, with nothing but the .zip in view. Its exit status is 0
// or 1; what went wrong goes down `tell`.
static void read_sandboxed(const char *zip, int fd, int tell) {
    char err[256] = "";
    int n = -1;
    tzset();                                     // a .zip's dates are local: the zone is a setting, read while it may be
    if (unveil(zip, "r") != 0 || unveil(NULL, NULL) != 0 || pledge("stdio rpath", NULL) != 0)
        snprintf(err, sizeof err, "could not enter the sandbox to read it in");
    else
        n = build_games(zip, fd, read_so_far, err, sizeof err);
    if (n >= 0) snprintf(err, sizeof err, "%d", n);
    if (write(tell, err, strlen(err)) < 0) n = -1;
    fflush(stdout);
    _exit(n < 0);
}

// In a child: stopping is its own end, not the parent's files'.
static void default_signals(void) {
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
}

// A child's whole answer from `fd`, which this closes; its length, or -1. `max`: more than that is no answer.
static long hear(int fd, unsigned char **out, size_t max) {
    size_t n = 0;
    int cap = 0;
    unsigned char *p = 0;
    for (;;) {
        if (n > max || !UGROW(p, cap, (int)n + 65536)) { free(p); close(fd); return -1; }
        ssize_t got = read(fd, p + n, 65535);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        n += (size_t)got;
    }
    close(fd);
    p[n] = 0;
    *out = p;
    return (long)n;
}

// Waits for `pid`: 1 when it ended well.
static int ended_well(pid_t pid) {
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return 0;
    g_child = 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static int update(void) {
    char *zip = udatadir_prepare("gameinfo/Metadata.zip"), *file = ginfo_file(), *url = 0;
    if (!zip || !file || asprintf(&url, "%s/Metadata.zip", g_from ? g_from : DATABASE_URL) < 0) return fail("out of memory");
    struct uhttp_download d = { .url = url, .path = zip, .insecure = g_insecure, .max_redirects = 5,
                                .connect_timeout_ms = CONNECT_MS, .read_timeout_ms = SILENT_MS,
                                .progress = downloaded };
    char why[320] = "", *part = 0;
    if (asprintf(&part, "%s.part", zip) < 0) part = 0;       // uhttp_download()'s
    g_half[0] = part;
    g_half[1] = zip;
    int games = -1;
    if (uhttp_download(&d) != 0) {
        snprintf(why, sizeof why, "%s", d.err);
    } else {
        struct upartfile f = { .fd = -1 };
        int tell[2];
        say(READING, 0, XML_BYTES);
        if (upartfile_open(&f, file, 0, 0, 1) != 0) snprintf(why, sizeof why, "cannot write %s", file);
        else if (pipe(tell) != 0) { snprintf(why, sizeof why, "no pipe could be made"); upartfile_drop(&f); }
        else {
            g_half[2] = f.path;
            fflush(stdout);
            pid_t pid = fork();
            if (pid == 0) { default_signals(); close(tell[0]); read_sandboxed(zip, f.fd, tell[1]); }
            g_child = pid > 0 ? pid : 0;
            close(tell[1]);
            unsigned char *said = 0;
            long n = hear(tell[0], &said, 4096);
            int ok = pid > 0 && ended_well(pid) && n > 0;
            if (ok) games = atoi((char *)said);
            else snprintf(why, sizeof why, "%s", n > 0 ? (char *)said : "reading the database did not finish");
            free(said);
            g_half[2] = 0;
            if (!ok) upartfile_drop(&f);
            else if (upartfile_done(&f, 1) != 0) { games = -1; snprintf(why, sizeof why, "cannot write %s", file); }
        }
    }
    unlink(zip);
    g_half[0] = g_half[1] = 0;
    if (!g_lines && g_phase >= 0) uprogress_end(&g_bar);
    free(zip); free(part); free(file); free(url);
    if (games < 0) return fail(why);
    printf(g_lines ? "ready %d\n" : "%d games kept.\n", games);
    return 0;
}

// --- pictures --------------------------------------------------------------------------------------------------

struct bytes { unsigned char *p; int n, cap; };
static int gather(void *ctx, const void *data, size_t len) {
    struct bytes *b = ctx;
    if (len > (size_t)(PICTURE_BYTES_MAX - b->n) || !UGROW(b->p, b->cap, b->n + (int)len)) return 1;
    memcpy(b->p + b->n, data, len);
    b->n += (int)len;
    return 0;
}

// The child: the picture decoded and made as large as it is shown, no larger, as QOI down `tell`. No file to open, no
// socket: only what it holds.
static void decode_sandboxed(const struct bytes *b, int which, int tell) {
    static const int MOST[GINFO_PICTURES][2] = { [GINFO_BOX] = { 300, 380 }, [GINFO_SHOT] = { 640, 480 } };
    struct uimg_info in;
    struct uimg im = { 0 }, fit = { 0 };
    uint8_t *out = 0;
    size_t len = 0;
    if (pledge("stdio", NULL) != 0 || uimg_info(b->p, (size_t)b->n, &in) != 0 || (long)in.w * in.h > PICTURE_PIXELS_MAX ||
        uimg_decode(b->p, (size_t)b->n, &im) != 0)
        _exit(1);
    int w, h;
    uimg_fit_size(im.w, im.h, MOST[which][0], MOST[which][1], UIMG_FIT_CONTAIN, &w, &h);
    if (w < im.w || h < im.h) { if (uimg_scale(&im, w, h, &fit) != 0) _exit(1); }
    else fit = im;
    // On white, a box's paper; on black, a screen's.
    uint32_t ground = which == GINFO_BOX ? 0xFF : 0;
    for (long i = 0; fit.has_alpha && i < (long)fit.w * fit.h; i++) {
        uint32_t c = fit.px[i], a = c >> 24, o = 0xFF;
        for (int s = 16; s >= 0; s -= 8) o = o << 8 | (((c >> s & 0xFF) * a + ground * (255 - a)) / 255);
        fit.px[i] = o;
    }
    fit.has_alpha = 0;
    if (uimg_encode(&fit, "qoi", &out, &len) != 0) _exit(1);
    for (size_t put = 0; put < len;) {
        ssize_t n = write(tell, out + put, len - put);
        if (n <= 0) _exit(1);
        put += (size_t)n;
    }
    _exit(0);
}

// The fetched picture as QOI, read by a child; its length, or -1.
static long decoded(const struct bytes *b, int which, unsigned char **out) {
    int tell[2];
    if (pipe(tell) != 0) return -1;
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) { default_signals(); close(tell[0]); decode_sandboxed(b, which, tell[1]); }
    g_child = pid > 0 ? pid : 0;
    close(tell[1]);
    long n = hear(tell[0], out, 8 << 20);
    if (pid > 0 && ended_well(pid) && n > 0) return n;
    if (n >= 0) free(*out);
    return -1;
}

static struct uhttp_pool *g_pool;            // one connection for all the pictures asked for
static int picture(const struct ginfo *g, const char *spec) {
    int id = atoi(spec), which = strstr(spec, ":box") ? GINFO_BOX : GINFO_SHOT, i = ginfo_by_id(g, id);
    const char *name = i < 0 ? "" : which == GINFO_BOX ? g->game[i].box : g->game[i].shot;
    if (!name[0]) return -1;
    char rel[64];
    snprintf(rel, sizeof rel, "gameinfo/pictures/%d", id);
    char *url = 0, *made = udatadir_prepare(rel), *path = ginfo_picture(id, which);
    free(made);                                  // only for the folders above it
    struct bytes b = { 0 };
    unsigned char *qoi = 0;
    long n = -1;
    int rc = -1;
    if (path && asprintf(&url, "%s/%s", g_from ? g_from : PICTURES_URL, name) >= 0) {
        struct uhttp_request r = { .url = url, .sink = gather, .sink_ctx = &b, .pool = g_pool, .insecure = g_insecure,
                                   .max_redirects = 5, .connect_timeout_ms = CONNECT_MS, .read_timeout_ms = SILENT_MS };
        if (uhttp_fetch(&r) == 0 && r.status == 200 && b.n) n = decoded(&b, which, &qoi);
        else if (!g_lines) fprintf(stderr, "gameinfo: %s: %s\n", name, r.err[0] ? r.err : "the server does not have it");
    }
    struct upartfile f;
    if (n > 0 && upartfile_open(&f, path, 0, 0, 1) == 0) {
        long put = 0;
        g_half[2] = f.path;
        while (put < n) {
            ssize_t w = write(f.fd, qoi + put, (size_t)(n - put));
            if (w <= 0) break;
            put += w;
        }
        g_half[2] = 0;
        if (put < n) upartfile_drop(&f);
        else rc = upartfile_done(&f, 0);
    }
    if (rc == 0 && !g_lines) printf("%s\n", path);
    free(qoi); free(b.p); free(url); free(path);
    return rc;
}

static int pictures(const struct ginfo *g, char **spec, int n) {
    int bad = 0;
    g_pool = uhttp_pool_new(0);
    for (int i = 0; i < n; i++) {
        int rc = picture(g, spec[i]);
        bad |= rc != 0;
        if (g_lines) { printf("%s %s\n", rc == 0 ? "got" : "none", spec[i]); fflush(stdout); }
    }
    uhttp_pool_free(g_pool);
    return bad;
}

// --- asking ----------------------------------------------------------------------------------------------------

static char *joined(char **a, int n) {
    char *s = strdup(n ? a[0] : "");
    for (int i = 1; s && i < n; i++) {
        char *t = 0;
        if (asprintf(&t, "%s %s", s, a[i]) < 0) t = 0;
        free(s);
        s = t;
    }
    return s;
}

static int find(const struct ginfo *g, const char *q) {
    int *at = malloc(sizeof *at * (size_t)(g->ngame + 1)), n = at ? ginfo_search(g, q, 1, at) : 0;
    for (int i = 0; i < n; i++) {
        const struct ginfo_game *e = &g->game[at[i]];
        printf("%-7d %-4.4s  %s%s%s\n", e->id, e->date, e->name, e->developer[0] ? ", " : "", e->developer);
    }
    free(at);
    return n ? 0 : fail("no game is called that");
}

static int show(const struct ginfo *g, const char *file, const char *q) {
    int i = q[0] && !q[strspn(q, "0123456789")] ? ginfo_by_id(g, atoi(q)) : -1;
    if (i < 0) i = ginfo_match(g, q, "", 1);
    if (i < 0) return fail("no game is called that");
    const struct ginfo_game *e = &g->game[i];
    const struct { const char *cap, *v; } ROW[] = {
        { "System", e->dos ? "MS-DOS" : "Windows 3.x" }, { "Released", e->date }, { "Developer", e->developer },
        { "Publisher", e->publisher }, { "Genre", e->genres }, { "Players", e->players },
    };
    printf("%s (%d)\n\n", e->name, e->id);
    for (unsigned k = 0; k < sizeof ROW / sizeof ROW[0]; k++) if (ROW[k].v[0]) printf("%-10s %s\n", ROW[k].cap, ROW[k].v);
    if (e->votes) printf("%-10s %d.%d of 5, %d rated it\n", "Rating", (e->rating + 5) / 100, (e->rating + 5) / 10 % 10, e->votes);
    char *t = ginfo_text(g, file, e);
    if (t) printf("\n%s\n", t);
    free(t);
    return 0;
}

static int remove_all(void) {
    char *dir = udatadir_home("gameinfo");
    struct stat st;
    static struct ufileop op;
    int rc = dir && stat(dir, &st) == 0 ? ufileop_remove(dir, 1, &op, 0) : 0;
    free(dir);
    return rc ? fail("not all of it could be deleted") : 0;
}

static int wrong_spec(const char *s) {
    size_t n = strspn(s, "0123456789");
    return !n || n > 9 || (strcmp(s + n, ":box") && strcmp(s + n, ":shot"));
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "what is it to do?");
    const char *cmd = a.argv[0];
    char **arg = a.argv + 1;
    int n = a.argc - 1, bare = !strcmp(cmd, "update") || !strcmp(cmd, "remove");
    if (bare && n) return uargs_error(&PROG, "'%s' takes no argument", cmd);
    if (!bare && !n) return uargs_error(&PROG, "'%s' needs an argument", cmd);
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    signal(SIGPIPE, on_stop);                    // the launcher has gone: nothing is left behind
    if (!strcmp(cmd, "update")) return update();
    if (!strcmp(cmd, "remove")) return remove_all();
    int pics = !strcmp(cmd, "picture");
    for (int i = 0; pics && i < n; i++)
        if (wrong_spec(arg[i])) return uargs_error(&PROG, "'%s' is not ID:box or ID:shot", arg[i]);
    static struct ginfo g;
    char *file = ginfo_file(), *q = pics ? 0 : joined(arg, n);
    int rc;
    if (ginfo_load(&g, file) != 0) rc = fail("there is no game information here yet: 'gameinfo update' downloads it");
    else rc = pics ? pictures(&g, arg, n) : !q ? fail("out of memory") : !strcmp(cmd, "find") ? find(&g, q) : show(&g, file, q);
    ginfo_free(&g);
    free(file);
    free(q);
    return rc;
}
