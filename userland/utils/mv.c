// mv -- rename, or move between directories.
//
// A FRONT END over base/ufileop.h, through base/ufilecmd.h, which cp
// shares. It was one SYS_RENAME; the engine adds the fallback that
// matters -- a rename across parents needs five journal credits and a v1
// TFS3 image has four slots (fs.h), so that one case failed with EIO and
// now copies and deletes instead.
#include "base/uargs.h"
#include "base/ufilecmd.h"

static struct ufilecmd g_cmd;   // tens of KB

static const struct uargs_opt OPTS[] = {
    { "interactive", 'i', 0, "ask before replacing a file", &g_cmd.ask, 0, 0 },
    { "no-clobber", 'n', 0, "never replace a file", &g_cmd.keep, 0, 0 },
    { "verbose", 'v', 0, "print each file as it is moved", &g_cmd.verbose, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "mv",
    .usage = "[OPTION]... SOURCE DEST\n[OPTION]... SOURCE... FOLDER",
    .summary = "Rename SOURCE to DEST, or move every SOURCE into FOLDER.",
    .opts = OPTS,
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 2) return uargs_error(&PROG, "wants a source and a destination");
    g_cmd.name = "mv";
    g_cmd.one = ufileop_move;
    g_cmd.attrs = UFILEOP_KEEP_ALL;   // to another disk it is a copy, and still a move
    return ufilecmd_run(&g_cmd, a.argv, a.argc);
}
