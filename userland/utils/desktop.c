// desktop -- start the desktop from the console: back to it after Exit to
// shell, or for the first time on a text boot. init does it (base/uinitctl.h);
// this asks, and waits to see it come up.
#include "base/uargs.h"
#include "base/uinitctl.h"
#include "query_abi.h"
#include "rt/sys.h"
#include <stdio.h>

static const struct uargs_prog PROG = {
    .name = "desktop",
    .usage = "",
    .summary = "Start the desktop: back to it after Exit to shell, or on a text boot.",
    .notes = "At the computer itself, or as root. With nobody signed in, the login\n"
             "screen comes up.",
};

#define WAIT_MS 30000   // a cold start on a slow disk; the desktop's own ReadyTimeout is shorter

static int is_up(void) {
    struct query_tty t;
    return sys_query_record(QUERY_TTY, 0, &t, sizeof t) >= (int)sizeof t && (t.flags & QUERY_TTY_COMPOSITOR);
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "extra operand '%s'", a.argv[0]);
    if (is_up()) {
        puts("The desktop is running already. Ctrl+Alt+F1 shows it.");
        return 0;
    }
    int rc = uinitctl_desktop();
    if (rc != INITCTL_OK) {
        fprintf(stderr, "desktop: %s\n", rc < 0 ? "init did not answer"
                : rc == INITCTL_NO_SUCH ? "there is no desktop on this computer"
                : "only at the computer itself, or as root");
        return 1;
    }
    puts("Starting the desktop...");
    fflush(stdout);
    for (int t = 0; t < WAIT_MS && !is_up(); t += 50) sys_sleep_ms(50);
    if (is_up()) return 0;
    fprintf(stderr, "desktop: it did not start -- `service status toywm` and `dmesg` say more\n");
    return 1;
}
