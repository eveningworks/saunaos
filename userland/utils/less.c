// less -- a pager. Shows one screenful at a time and lets you move
// through it.
//
// THE PAGING IS NOT HERE. It moved to userland/libs/base/upager.c when
// /bin/doc wanted the same thing, and that file carries the design --
// where the keys come from, why width is measured in display columns,
// the alternate screen. What is left here is the part that is `less`
// rather than "a pager": deciding whether the text is a file or stdin,
// and holding it.
//
// THE BUFFER STAYS ON THIS SIDE OF THE SEAM. The whole input is held in
// memory so it can be scrolled BACKWARD -- a pipe cannot be rewound, so
// a pager that supports going back has no choice but to keep what it
// has seen. (That is the difference between `less` and `more`: more is
// forward-only and needs no buffer at all.) It grows with the input, up
// to a size no text a person pages through reaches: `yes | less` must end
// in TRUNCATED on the status line, not in the OOM killer.
#include "rt/sys.h"
#include "base/upager.h"
#include "base/uargs.h"
#include "kpath.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

#define LESS_MAX_BYTES (64 * 1024 * 1024)

static char *g_buf;
static int   g_len, g_cap;
static int   g_truncated;

static void read_all(int fd) {
    for (;;) {
        if (g_len == g_cap) {
            int want = g_cap ? g_cap * 2 : 64 * 1024;
            char *b = g_cap < LESS_MAX_BYTES ? realloc(g_buf, (size_t)want) : 0;
            if (!b) { g_truncated = 1; return; }
            g_buf = b;
            g_cap = want;
        }
        int64_t n = read(fd, g_buf + g_len, (size_t)(g_cap - g_len));
        if (n == SYS_RETRY) continue;   // pipe not ready; ask again
        if (n <= 0) return;             // 0 is EOF on a file or a pipe
        g_len += (int)n;
    }
}

static const struct uargs_prog PROG = {
    .name = "less",
    .usage = "[FILE]",
    .summary = "Page through FILE, or through standard input -- `dmesg | less`.",
    .more = upager_keys,   // the pager owns its keymap; one list, not two
};

int main(int argc, char **argv) {
    int fd = 0;   // stdin by default, so `cmd | less` works
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 1) return uargs_error(&PROG, "one file at a time");
    if (a.argc == 1) {
        argv[1] = a.argv[0];
        fd = open(argv[1], O_RDONLY);
        if (fd < 0) {
            char msg[160];
            snprintf(msg, sizeof msg, "less: cannot open %s: %s\n",
                     argv[1], sys_strerror(sys_errno()));
            sys_eprint(msg);
            return 1;
        }
    }

    read_all(fd);
    if (fd > 0) close(fd);

    const char *label = a.argc ? k_path_basename(a.argv[0]) : "less";
    return upager_run(g_buf, g_len, label, g_truncated) < 0 ? 1 : 0;
}
