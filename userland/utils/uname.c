// uname -- the system's name, version and processor.
//
// The release and the build are the KERNEL's own answer (QUERY_VERSION);
// the commit the OS was built from is /etc/os-release's, which About shows.
#include "base/uargs.h"
#include "base/uhostname.h"
#include "rt/sys.h"
#include <stdio.h>

static int o_all, o_sys, o_node, o_rel, o_ver, o_mach, o_os;

static const struct uargs_opt OPTS[] = {
    { "all", 'a', 0, "everything below, in this order, but -o", &o_all, 0, 0 },
    { "kernel-name", 's', 0, "the system's name (the default)", &o_sys, 0, 0 },
    { "nodename", 'n', 0, "this computer's name, as hostname prints it", &o_node, 0, 0 },
    { "kernel-release", 'r', 0, "the kernel's version", &o_rel, 0, 0 },
    { "kernel-version", 'v', 0, "the kernel's build", &o_ver, 0, 0 },
    { "machine", 'm', 0, "the kind of processor", &o_mach, 0, 0 },
    { "operating-system", 'o', 0, "the operating system: the same name as -s", &o_os, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "uname",
    .usage = "[OPTION]...",
    .summary = "Print the system's name, or the parts asked for.",
    .opts = OPTS,
    .notes = "  uname -a    uname -r",
};

static void part(int want, const char *s) {
    static int printed;
    if (!want) return;
    printf(printed ? " %s" : "%s", s);
    printed = 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "extra operand '%s'", a.argv[0]);
    struct query_version v;
    char node[UHOSTNAME_MAX + 1];
    uhostname_get(node, sizeof node);
    if (sys_query_record(QUERY_VERSION, 0, &v, sizeof v) <= 0) {
        fprintf(stderr, "uname: the kernel did not say its version\n");
        return 1;
    }
    part(o_all || o_sys || !(o_node || o_rel || o_ver || o_mach || o_os), "SaunaOS");
    part(o_all || o_node, node);
    part(o_all || o_rel, v.version);
    part(o_all || o_ver, v.build_id);
    part(o_all || o_mach, "x86_64");
    part(o_os, "SaunaOS");
    putchar('\n');
    return 0;
}
