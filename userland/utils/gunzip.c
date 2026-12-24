// gunzip -- FILE.gz back into FILE: gzip -d (base/ugzcmd.h).
#include "base/uargs.h"
#include "base/ugzcmd.h"

static struct ugzcmd g = { .name = "gunzip", .unpack = 1 };

static const struct uargs_opt OPTS[] = {
    { "stdout", 'c', 0, "write to stdout, and keep FILE", &g.to_stdout, 0, 0 },
    { "force", 'f', 0, "replace a file that exists", &g.force, 0, 0 },
    { "keep", 'k', 0, "keep FILE beside the new one", &g.keep, 0, 0 },
    { "list", 'l', 0, "both sizes of each FILE", &g.list, 0, 0 },
    { "test", 't', 0, "check each FILE, and write nothing", &g.test, 0, 0 },
    { "verbose", 'v', 0, "say what became of each FILE", &g.verbose, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "gunzip",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Unpack each FILE.gz into FILE, which takes its place; FILE.tgz into\n"
               "FILE.tar. With no FILE, or with -, unpack stdin to stdout.",
    .opts = OPTS,
    .notes = "  gunzip notes.txt.gz      gunzip -c list.gz | less",
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    return ugzcmd_run(&g, a.argv, a.argc);
}
