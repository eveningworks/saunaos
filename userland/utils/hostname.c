// hostname -- this computer's name, printed or changed.
//
// THE NAME IS A SETTING, system.hostname (base/uhostname.h), so changing it
// is `config set`'s work and is done by it: one place asks for the
// administrator and says what happened. It lasts, unlike Linux's.
#include "base/uargs.h"
#include "base/uhostname.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const struct uargs_prog PROG = {
    .name = "hostname",
    .usage = "[NAME]",
    .summary = "Print this computer's name, or change it to NAME.",
    .notes = "NAME is letters, digits and hyphens, up to 63. Changing it needs an administrator\n"
             "and lasts: it is the setting system.hostname.",
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 1) return uargs_error(&PROG, "extra operand '%s'", a.argv[1]);
    if (!a.argc) {
        char name[UHOSTNAME_MAX + 1];
        uhostname_get(name, sizeof name);
        puts(name);
        return 0;
    }
    if (!uhostname_valid(a.argv[0])) {
        fprintf(stderr, "hostname: '%s' is not a name: letters, digits and hyphens, up to %d,\n"
                        "          not starting or ending with a hyphen\n", a.argv[0], UHOSTNAME_MAX);
        return 1;
    }
    char *const set[] = { "config", "set", UHOSTNAME_SETTING, a.argv[0], 0 };
    execv("/bin/config", set);
    fprintf(stderr, "hostname: /bin/config: %s\n", strerror(errno));
    return 1;
}
