// guictl -- ask the window manager what it is doing, from ring 3.
//
// The `gui` diagnostics have always existed and have always been
// reachable from ONE place: the serial debug console. A machine with no
// serial console attached -- the bare-metal laptop -- could not be asked
// anything about its desktop at all. This is the same channel, from a
// program, so `guictl state` over telnet answers what `sh gui state`
// answers over COM1.
//
// The MODEL IS swaymsg / hyprctl: a small client that speaks the
// compositor's own diagnostic protocol and prints what comes back. It
// parses nothing -- the vocabulary is the window manager's
// (userland/apps/system/toywm/wm_debug.c) and stays there, so a subcommand added to the
// WM works here the day it lands, with no edit to this file. `guictl
// help` is the list.
//
// NOT NAMED `gui`: the kernel shell's `gui` STARTS a desktop, and a
// /bin program of that name would shadow a builtin that does something
// else entirely (CLAUDE.md).
//
// THE CHANNEL IS ONE SLOT, so this can be refused. The serial console
// and this program are two clients of one reply buffer; the kernel
// hands the second one -EBUSY rather than letting it read the first
// one's bytes (kernel/proc/win_server.c). That is a real answer, not a
// failure to try again around.
#include "base/cmd.h"
#include "base/udiag.h"
#include "rt/sys.h"
#include "diag_abi.h"   // DIAG_CMD_LEN
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define USAGE "guictl [-p PROVIDER] <command> [args...]   (try `guictl help`)"

int main(int argc, char **argv) {
    // Another program that answers questions about itself: the desktop shell
    // is `start` (userland/apps/system/deskshell/report.c).
    const char *who = "gui";
    if (argc > 2 && !strcmp(argv[1], "-p")) { who = argv[2]; argv += 2; argc -= 2; }
    if (argc < 2) {
        cmd_usage(USAGE);
        return 1;
    }

    // argv joined with spaces -- the WM parses its own line, so a
    // subcommand this program has never heard of passes through intact.
    // One past the bound, so udiag_ask() refuses a long line rather than
    // this cutting it.
    char line[DIAG_CMD_LEN + 1];
    size_t n = 0;
    for (int i = 1; i < argc && n < sizeof line - 1; i++) {
        if (i > 1) line[n++] = ' ';
        for (const char *p = argv[i]; *p && n < sizeof line - 1; p++)
            line[n++] = *p;
    }
    line[n] = '\0';

    // The provider this program speaks to. `guictl` is the window
    // manager's front end; `diag` at the serial console reaches any of
    // them by name (abi/diag_abi.h).
    char *reply;
    switch (udiag_ask(who, line, &reply)) {
    case UDIAG_OK:      break;
    case UDIAG_BUSY:    sys_print("guictl: busy -- another diagnostic is in flight\n"); return 1;
    case UDIAG_NONE:    sys_print("guictl: no window manager is running\n"); return 1;
    case UDIAG_TIMEOUT: sys_print("guictl: the window manager did not answer\n"); return 1;
    case UDIAG_GONE:    sys_print("guictl: the window manager stopped answering\n"); return 1;
    case UDIAG_UNKNOWN: sys_print("guictl: unknown command -- try `guictl help`\n"); return 1;
    case UDIAG_TOOLONG:
        sys_print("guictl: the command is longer than the window manager takes\n");
        return 1;
    default:            sys_print("guictl: out of memory\n"); return 1;
    }
    write(1, reply, strlen(reply));
    free(reply);
    return 0;
}
