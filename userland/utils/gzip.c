// gzip -- pack a file into FILE.gz, and back with -d. The work is
// base/ugzcmd.h's, which gunzip shares.
#include "base/uargs.h"
#include "base/ugzcmd.h"

static struct ugzcmd g = { .name = "gzip" };
static int o_fast, o_best;

static const struct uargs_opt OPTS[] = {
    { "stdout", 'c', 0, "write to stdout, and keep FILE", &g.to_stdout, 0, 0 },
    { "decompress", 'd', 0, "unpack, as gunzip does", &g.unpack, 0, 0 },
    { "force", 'f', 0, "replace a file that exists, and write to a terminal", &g.force, 0, 0 },
    { "keep", 'k', 0, "keep FILE beside the new one", &g.keep, 0, 0 },
    { "list", 'l', 0, "both sizes of each packed FILE", &g.list, 0, 0 },
    { "test", 't', 0, "check each packed FILE, and write nothing", &g.test, 0, 0 },
    { "verbose", 'v', 0, "say what became of each FILE", &g.verbose, 0, 0 },
    { "fast", '1', 0, "pack fast; -2 to -8 lie between, -6 the default", &o_fast, 0, 0 },
    { "best", '9', 0, "pack small", &o_best, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "gzip",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Pack each FILE into FILE.gz, which takes its place. With no FILE, or\n"
               "with -, pack stdin to stdout.",
    .opts = OPTS,
    .notes = "  gzip -k notes.txt      ls -l | gzip > list.gz\n"
             "A folder is tar's: tar czf folder.tar.gz folder",
};

int main(int argc, char **argv) {
    struct uargs a;
    int digit = ugzcmd_level(&argc, argv);
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    g.depth = ugzcmd_depth(digit > 0 ? digit : o_best > o_fast ? 9 : o_fast ? 1 : 6);
    if (g.list || g.test) g.unpack = 1;
    return ugzcmd_run(&g, a.argv, a.argc);
}
