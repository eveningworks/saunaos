// du -- how much each folder holds, its subfolders included.
//
// SIZES ARE FILE LENGTHS (what GNU du calls --apparent-size): this
// system's filesystems report no blocks in use (st_blocks is derived
// from st_size, <sys/stat.h>), so a disk-usage figure would be the same
// number rounded and dressed up. Shown in KiB rounded up, as du's
// default 1K blocks are, or with -b in bytes and -h in K, M and G.
//
// The walk is base/uwalk.h's with its post-order visit, so a folder's
// line follows its contents', as in every du.
#include "base/human.h"
#include "base/uargs.h"
#include "base/uwalk.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int o_summarize, o_human, o_all, o_total, o_bytes, o_kib;
static const char *o_depth;

static const struct uargs_opt OPTS[] = {
    { "summarize", 's', 0, "one line for each FILE, its total", &o_summarize, 0, 0 },
    { "human-readable", 'h', 0, "sizes in K, M and G", &o_human, 0, 0 },
    { "all", 'a', 0, "a line for files too, not only folders", &o_all, 0, 0 },
    { "total", 'c', 0, "end with the total of every FILE", &o_total, 0, 0 },
    { "max-depth", 'd', "N", "lines only for folders N or fewer levels below a FILE", 0, &o_depth, 0 },
    { "bytes", 'b', 0, "sizes in bytes", &o_bytes, 0, 0 },
    { 0, 'k', 0, "sizes in KiB, rounded up (the default)", &o_kib, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "du",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Print how much each FILE (default: the current folder) and every folder in it\n"
               "holds, a folder's contents included.",
    .opts = OPTS,
    .notes = "Sizes are the files' lengths; this system's filesystems report no blocks in use.\n"
             "  du -sh /home/user/*    du -d 1 /usr | sort -n",
};

static long g_maxdepth = -1;
static int g_status;
static struct uwalk g_walk;
static unsigned long long g_sum[UWALK_DEPTH + 1];   // a total per open folder, by walk depth
static const char *g_root;
static unsigned g_unreadable;

static void line(unsigned long long n, const char *path) {
    char buf[32];
    if (o_human) human_size(buf, sizeof buf, n);
    else if (o_bytes) snprintf(buf, sizeof buf, "%llu", n);
    else snprintf(buf, sizeof buf, "%llu", (n + 1023) / 1024);
    printf("%s\t%s\n", buf, path);
}

static int shown(int depth) {
    if (o_summarize) return depth == 0;
    return g_maxdepth < 0 || depth <= g_maxdepth;
}

static int walk_fn(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)ctx;
    int top = g_walk.depth - 1;   // the folder being listed (0: the FILE given)
    if (!e) {
        if (g_walk.unreadable != g_unreadable) {
            fprintf(stderr, "du: %s: %s\n", top ? path : g_root, strerror(errno));
            g_unreadable = g_walk.unreadable;
            g_status = 1;
        }
        if (shown(top)) line(g_sum[top], top ? path : g_root);
        if (top) g_sum[top - 1] += g_sum[top];
        return 0;
    }
    if (e->is_dir) {
        if (g_walk.depth < UWALK_DEPTH) {
            g_sum[g_walk.depth] = 0;   // the frame the walk is about to open
            return 1;
        }
        return 0;   // counted in too_deep, reported after the walk
    }
    if (e->is_dev) return 0;
    g_sum[top] += e->size;
    if (o_all && shown(top + 1)) line(e->size, path);
    return 0;
}

static unsigned long long du_one(const char *root) {
    struct stat st;
    if (stat(root, &st) < 0) {
        fprintf(stderr, "du: %s: %s\n", root, strerror(errno));
        g_status = 1;
        return 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        line((unsigned long long)st.st_size, root);
        return (unsigned long long)st.st_size;
    }
    if (!uwalk_begin(&g_walk, root)) {
        fprintf(stderr, "du: %s: %s\n", root, strerror(errno));
        g_status = 1;
        return 0;
    }
    g_walk.post = 1;
    g_walk.snapshot = 1;
    g_root = root;
    g_unreadable = 0;
    g_sum[0] = 0;
    while (uwalk_step(&g_walk, walk_fn, 0)) {}
    if (g_walk.too_deep) {
        fprintf(stderr, "du: %s: %u folders more than %d levels down were not counted\n",
                root, g_walk.too_deep, UWALK_DEPTH);
        g_status = 1;
    }
    if (g_walk.nomem) {
        fprintf(stderr, "du: %s: out of memory; the walk stopped partway\n", root);
        g_status = 1;
    }
    uwalk_end(&g_walk);
    return g_sum[0];
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (o_depth) {
        char *e;
        g_maxdepth = strtol(o_depth, &e, 10);
        if (!*o_depth || *e || g_maxdepth < 0) return uargs_error(&PROG, "invalid depth '%s'", o_depth);
    }
    if (o_summarize && o_depth) return uargs_error(&PROG, "-s and -d cannot be used together");
    // The last of -h, -b and -k wins (a flag holds its position).
    int last = o_human > o_bytes ? o_human : o_bytes;
    if (o_kib > last) last = o_kib;
    o_human = last && last == o_human;
    o_bytes = last && last == o_bytes;
    unsigned long long total = 0;
    if (!a.argc) total += du_one(".");
    for (int i = 0; i < a.argc; i++) total += du_one(a.argv[i]);
    if (o_total) line(total, "total");
    if (fflush(stdout)) g_status = 1;
    return g_status;
}
