// about -- what this system is.
//
// IT REPORTS THREE BUILDS, AND SAYS SO WHEN THEY DISAGREE: the system's
// (/etc/os-release, which every update replaces), the running
// kernel's (QUERY_VERSION -- a hash of its own code, which a commit that
// leaves the kernel alone does not change) and this program's own
// (version.h at ITS compile time). Reporting only the last is what this
// once did, and it misread a laptop by three commits.
//
// The filesystem line reads QUERY_FSINFO. It could not, until that
// provider existed -- fs_backend_name() and fs_is_persistent() are
// kernel calls with no syscall behind them, which is why `about` was a
// builtin at all. The GUI About window still omits this line and is a
// roadmap item; this one has it.
#include "rt/sys.h"
#include <stdio.h>
#include <string.h>
#include "version.h"     // SAUNAOS_VERSION*, generated -- tools/build/gen_version.sh
#include "base/ubuild.h"  // ubuild_id: this program's own build, against the system's
#include "base/uosrelease.h"  // the system's build: /etc/os-release

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    char line[160];
    snprintf(line, sizeof line,
             "SaunaOS v%s -- an x86-64 hobby kernel\n", SAUNAOS_VERSION);
    sys_print(line);

    // THE SYSTEM'S BUILD IS /etc/os-release; the kernel names its own
    // code (a hash, the same across commits that leave it alone).
    struct uos_release osr;
    int have_osr = uos_release_read(&osr);
    if (osr.build_date[0])
        snprintf(line, sizeof line, "  system:   %s  built %s\n", osr.version, osr.build_date);
    else
        snprintf(line, sizeof line, "  system:   %s\n", osr.version);
    sys_print(line);

    struct query_version kv;
    int have_kernel = sys_query_record(QUERY_VERSION, 0, &kv, sizeof kv)
                          >= (int)sizeof kv;
    if (have_kernel) {
        snprintf(line, sizeof line, "  kernel:   %s (%s)\n", kv.version, kv.build_id);
        sys_print(line);
    } else {
        // A kernel too old to carry the provider. Say which fact is
        // missing rather than printing nothing -- the absence IS the
        // answer, and it dates the kernel more precisely than silence.
        sys_print("  kernel:   (this kernel does not report its version)\n");
    }

    int exact = have_osr ? !strstr(osr.build_id, "-dirty") && strcmp(osr.build_id, "unknown") != 0
                         : SAUNAOS_SOURCE_EXACT;
    snprintf(line, sizeof line, "  source:   %s%s\n", have_osr ? osr.source_url : ubuild_source_url,
             exact ? "" : " (plus uncommitted changes)");
    sys_print(line);

    // ON THE IDS, not the versions: two builds of 0.7.0-dev share a
    // version string. The kernel against the one the system shipped with
    // (a restart still owed after an update); this program against the
    // system, a "-dirty" suffix a real difference.
    if (have_kernel && osr.kernel_id[0] && k_strcmp(kv.build_id, osr.kernel_id) != 0)
        sys_print("  ** the kernel is not this system's -- restart the computer **\n");
    if (have_osr && k_strcmp(osr.build_id, ubuild_id) != 0)
        sys_print("  ** /bin/about and the system are from different builds **\n");

    // WHAT IT IS RUNNING ON, from SMBIOS -- a line only when the firmware
    // named the machine; a nameless one is simply not mentioned.
    struct query_smbios sm;
    if (sys_query_record(QUERY_SMBIOS, 0, &sm, sizeof sm) >= (int)sizeof sm &&
        sm.found && (sm.sys_vendor[0] || sm.product[0])) {
        snprintf(line, sizeof line, "Machine: %s%s%s\n", sm.sys_vendor,
                 sm.sys_vendor[0] && sm.product[0] ? " " : "", sm.product);
        sys_print(line);
    }

    sys_print("Boot: GRUB/Multiboot2 | C + ASM | Tested on QEMU\n");

    struct query_fsinfo fs;
    int n = sys_query_record(QUERY_FSINFO, 0, &fs, sizeof fs);
    if (n < (int)sizeof fs || !(fs.flags & QUERY_FS_MOUNTED)) {
        // A real state, not a failure: a boot that found no disk has no
        // filesystem, and saying so is the answer.
        sys_print("Storage: none mounted\n");
        return 0;
    }
    snprintf(line, sizeof line, "Storage: %s, %s\n", fs.name,
             (fs.flags & QUERY_FS_PERSISTENT)
                 ? "disk-backed (files persist across reboots)"
                 : "RAM only (no disk found -- files won't survive a reboot)");
    sys_print(line);
    return 0;
}
