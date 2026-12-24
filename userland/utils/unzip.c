// unzip -- list, check and unpack a .zip (base/uzip.h). Where each member
// goes is base/uunpack.h's, which tar shares.
#include "base/cmd.h"
#include "base/uargs.h"
#include "base/ustop.h"
#include "base/uunpack.h"
#include "base/uzip.h"
#include <fcntl.h>
#include <fnmatch.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int o_list, o_test, o_over, o_never, o_pipe, o_quiet, o_flat;
static const char *o_dir;

static const struct uargs_opt OPTS[] = {
    { "list", 'l', 0, "list the archive", &o_list, 0, 0 },
    { "test", 't', 0, "check every member, and write nothing", &o_test, 0, 0 },
    { "directory", 'd', "DIR", "unpack into DIR, made when missing", 0, &o_dir, 0 },
    { "overwrite", 'o', 0, "replace files without asking", &o_over, 0, 0 },
    { "never-overwrite", 'n', 0, "never replace a file", &o_never, 0, 0 },
    { "junk-paths", 'j', 0, "make no folders: every file straight into DIR", &o_flat, 0, 0 },
    { "stdout", 'p', 0, "write the members to stdout", &o_pipe, 0, 0 },
    { "quiet", 'q', 0, "do not name each file", &o_quiet, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "unzip",
    .usage = "[OPTION]... ARCHIVE [MEMBER]...",
    .summary = "Unpack ARCHIVE, or the MEMBERs named: whole names or patterns. A file\n"
               "that exists already is asked about, unless -o or -n answers.",
    .opts = OPTS,
    .notes = "  unzip -l photos.zip      unzip photos.zip '*.jpg' -d Pictures",
};

static struct uunpack g_to = { .prog = "unzip" };
static char **g_want;
static char *g_hit;       // which of them named a member
static int g_nwant, g_failed, g_count;
static unsigned long long g_size, g_packed;

static int wanted(const char *name) {
    int yes = !g_nwant;
    for (int i = 0; i < g_nwant; i++) {
        size_t n = strlen(g_want[i]);
        while (n > 1 && g_want[i][n - 1] == '/') n--;
        // A folder's name takes what is in it.
        if (fnmatch(g_want[i], name, 0) && (strncmp(name, g_want[i], n) || name[n] != '/')) continue;
        g_hit[i] = 1;
        yes = 1;
    }
    return yes;
}

static void member_failed(void *ctx, const char *name, const char *why) {
    (void)ctx; (void)name;            // `why` names it
    fflush(stdout);
    cmd_fail_msg("unzip", 0, why);
    g_failed = 1;
}

static int list_one(void *ctx, const struct uzip_entry *e) {
    (void)ctx;
    if (!wanted(e->name)) return 0;
    char when[32] = "";
    time_t t = (time_t)e->mtime;
    struct tm tm;
    if (e->mtime && localtime_r(&t, &tm)) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
    int pct = e->size ? (int)(100 - 100 * (unsigned long long)e->packed / e->size) : 0;
    printf("%10lu %10lu %4d%%  %-16s  %s%s\n", e->size, e->packed, pct, when, e->name,
           e->encrypted ? "  (encrypted)" : "");
    g_count++;
    g_size += e->size;
    g_packed += e->packed;
    return 0;
}

static char *route(void *ctx, const struct uzip_entry *e) {
    (void)ctx;
    if (!wanted(e->name)) return 0;
    if (o_pipe || o_test) {
        if (e->is_dir) return 0;
        g_count++;
        if (o_test && !o_quiet) printf(" testing: %s\n", e->name);
        return strdup(e->name);
    }
    char *out = uunpack_to(&g_to, e->name, e->is_dir, e->mode, e->mtime);
    if (out && !o_quiet) printf("%s: %s\n", e->method ? " inflating" : "extracting", out);
    return out;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "which archive?");
    char err[320];
    const char *zip = a.argv[0];
    char *with = 0;                   // `unzip photos` is photos.zip
    if (access(zip, F_OK) != 0 && asprintf(&with, "%s.zip", zip) >= 0 && access(with, F_OK) == 0) zip = with;
    g_want = a.argv + 1;
    g_nwant = a.argc - 1;
    if (!(g_hit = calloc((size_t)g_nwant + 1, 1))) return 1;
    int rc;
    if (o_list) {
        printf("%10s %10s %5s  %-16s  %s\n", "size", "packed", "saved", "date", "name");
        rc = uzip_list(zip, list_one, 0, err, sizeof err);
        if (!rc) printf("%10llu %10llu %4d%%  %-16s  %d %s\n", g_size, g_packed,
                        g_size ? (int)(100 - 100 * g_packed / g_size) : 0, "", g_count, g_count == 1 ? "member" : "members");
    } else {
        ustop_catch();
        g_to.dir = o_dir;
        g_to.flat = o_flat;
        g_to.there = o_over > o_never ? UUNPACK_REPLACE : o_never ? UUNPACK_KEEP : UUNPACK_ASK;
        int null = o_test ? open("/dev/null", O_WRONLY) : -1;
        struct uzip_opts o = { .failed = member_failed, .to_fd = o_pipe || o_test,
                               .out_fd = o_test ? null : 1, .no_sync = 1 };
        rc = uzip_extract_many(zip, &o, route, 0, ustop_progress, 0, err, sizeof err);
        uunpack_end(&g_to);
        if (ustop_now) return USTOP_STATUS;
        if (o_test && !rc && !g_failed) printf("%s: %d %s, no errors\n", zip, g_count, g_count == 1 ? "file" : "files");
    }
    if (rc) { fflush(stdout); cmd_fail_msg("unzip", 0, err); return 1; }
    for (int i = 0; i < g_nwant; i++)
        if (!g_hit[i]) { fflush(stdout); cmd_fail_msg("unzip", g_want[i], "nothing in the archive has that name"); g_failed = 1; }
    return g_failed || g_to.failed;
}
