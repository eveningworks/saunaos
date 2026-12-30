// cp -- copy files, or trees with -r; as they are with -p and -a.
//
// A FRONT END over base/ufileop.h, which owns the copy loop and the tree
// walk, through base/ufilecmd.h, which mv shares. This file is what only
// `cp` refuses.
//
// The engine moved out when the File Manager stopped spawning this
// program. Sharing it is what keeps "one implementation of copying,
// testable as text at a prompt" true, which is the half of the old
// arrangement worth keeping -- see base/ufileop.h on what Windows and
// Linux each share.
#include "rt/sys.h"
#include "base/cmd.h"
#include "base/uargs.h"
#include "base/ufilecmd.h"
#include <stdlib.h>
#include <string.h>

// ~64 KB of working state, at file scope because a ring-3 frame holds
// 2 KiB (USERLAND_CFLAGS).
static struct ufilecmd g_cmd;
static int g_tree, g_preserve, g_archive;

static const struct uargs_opt OPTS[] = {
    { "recursive", 'r', 0, "copy folders and everything in them", &g_tree, 0, 0 },
    { 0, 'R', 0, "the same as -r", &g_tree, 0, 0 },
    { "preserve", 'p', 0, "keep the date, permissions and owner", &g_preserve, 0, 0 },
    { "archive", 'a', 0, "a whole folder as it is: -r, -p and hard links", &g_archive, 0, 0 },
    { "interactive", 'i', 0, "ask before replacing a file", &g_cmd.ask, 0, 0 },
    { "no-clobber", 'n', 0, "never replace a file", &g_cmd.keep, 0, 0 },
    { "verbose", 'v', 0, "print each file as it is copied", &g_cmd.verbose, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "cp",
    .usage = "[OPTION]... SOURCE DEST\n[OPTION]... SOURCE... FOLDER",
    .summary = "Copy SOURCE to DEST, or every SOURCE into FOLDER.",
    .opts = OPTS,
};

static int refuse(const char *src, const char *dst) {
    struct sys_stat st;
    if (sys_stat(src, &st) != 0) { cmd_fail("cp", src); return 1; }
    if (st.is_dir && !g_tree) {
        // coreutils' refusal: -r is an explicit statement that a tree is
        // meant, because the cost of the wrong guess is a directory
        // copied when a file was meant.
        cmd_fail_msg("cp", src, "is a directory (use -r)");
        return 1;
    }

    // THE TWO REFUSALS CP NAMES ITSELF. The engine refuses both anyway,
    // but it can only say EINVAL -- and "invalid argument" for
    // "you are copying a directory into itself" is a worse message. The
    // check is policy; the backstop is the engine's.
    char *dest = ufileop_resolve_dest(src, dst);
    if (!dest) return 0;
    int same = ufileop_same(src, dest), inside = !same && st.is_dir && ufileop_inside(src, dest);
    if (same) cmd_fail_msg("cp", src, "source and destination are the same file");
    if (inside) cmd_fail_msg("cp", dest, "cannot copy a directory into itself");
    free(dest);
    return same || inside;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 2) return uargs_error(&PROG, "wants a source and a destination");
    if (g_archive) g_tree = 1;
    if (g_preserve || g_archive)
        g_cmd.attrs = UFILEOP_KEEP_TIME | UFILEOP_KEEP_MODE | UFILEOP_KEEP_OWNER | UFILEOP_KEEP_MERGED;
    if (g_archive) g_cmd.attrs |= UFILEOP_KEEP_LINKS;
    g_cmd.name = "cp";
    g_cmd.one = ufileop_copy;
    g_cmd.refuse = refuse;
    return ufilecmd_run(&g_cmd, a.argv, a.argc);
}
