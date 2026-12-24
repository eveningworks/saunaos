// df -- how much of the filesystem is used, and WHICH filesystem.
//
// It reads QUERY_FSINFO, one record, and that is the whole design.
//
// This used to read SYS_SYSINFO, which carried the byte counts and
// nothing about the filesystem they described -- so the kernel shell
// kept a `df` builtin in front of this program purely to print the
// backend name, and two implementations of one command existed because
// of one string. The provider (kernel/fs/fs_query.c) closed that, and
// the builtin is gone.
//
// ONE RECORD PER MOUNT, NOT TWO READS. The name and the numbers arrive
// together on purpose: a `used` sampled at one moment beside a `total`
// sampled at another describes no filesystem that ever existed, and on
// a live disk they genuinely differ.
//
// EVERY MOUNT, since Real mount points. It printed one line while the
// provider was a scalar; a machine with a TFS3 root and a FAT32 /boot
// has two filesystems with different sizes, different fullness and
// different persistence, and one line for them is not a summary, it is
// the wrong answer for one of them.
//
// `total` is usable DATA space -- superblock, journal, bitmaps and
// record table excluded -- so it answers "how much can I actually
// store" rather than "how big is the disk", the framing df gives on a
// real system. See fs.h's fs_disk_usage().
//
// QUERY_FS_MOUNTED is checked rather than assumed: with nothing
// mounted the two counts are not small, they are MEANINGLESS, and
// "0B used of 0B" reads as an empty disk rather than as no disk.
#include "rt/sys.h"
#include "base/cmd.h"
#include "base/human.h"
#include "base/uargs.h"
#include "net/uvolinfo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>

static const struct uargs_prog PROG = {
    .name = "df",
    .usage = "[PATH]...",
    .summary = "How full each mounted filesystem is, or only those holding each PATH.",
};

// The mount point `path` lies on, into `point`; 0 after saying why not.
static int point_of(const char *path, char *point, size_t cap) {
    char *full = realpath(path, 0);
    struct uvolinfo v;
    int ok = full && uvolinfo_of(full, &v);
    if (!full) cmd_fail("df", path);
    else if (!ok) cmd_fail_msg("df", path, "is on no mounted filesystem");
    if (ok) snprintf(point, cap, "%s", v.point);
    free(full);
    return ok;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    setlocale(LC_ALL, "");

    // Resolved before the table is printed, so a bad path is not said in
    // the middle of it.
    int only = a.argc, failed = 0, npoint = 0;
    char (*point)[UVOL_POINT] = only ? calloc((size_t)only, sizeof *point) : 0;
    if (only && !point) { cmd_fail_msg("df", 0, "out of memory"); return 1; }
    for (int i = 0; i < only; i++) {
        if (point_of(a.argv[i], point[npoint], sizeof *point)) npoint++;
        else failed = 1;
    }
    if (only && !npoint) { free(point); return 1; }

    struct query_fsinfo fs;
    char u[16], t[16], f[16], line[200];
    int shown = 0;

    snprintf(line, sizeof line, "%-10s %-12s %-8s %-8s %-8s %-5s %s\n",
             "filesystem", "on", "size", "used", "free", "use%", "persists");
    sys_print(line);

    for (int i = 0; ; i++) {
        int n = sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs);
        if (n <= 0) break;
        // The ABI promises min(len, record), so a kernel whose struct is
        // SHORTER than this build expects would leave the tail reading
        // as zeroes -- which for `name` is an empty string and for
        // `flags` is "not mounted". Checked rather than assumed; this is
        // the version tolerance being used rather than merely
        // documented.
        if ((unsigned)n < sizeof fs) {
            cmd_fail_msg("df", 0, "this kernel reports fewer fields than expected");
            return 1;
        }
        if (!(fs.flags & QUERY_FS_MOUNTED)) continue;
        int wanted = !only;
        for (int k = 0; k < npoint; k++) if (!strcmp(point[k], fs.point)) wanted = 1;
        if (!wanted) continue;

        unsigned long long used = fs.used_bytes, total = fs.total_bytes;
        unsigned long long free_b = total > used ? total - used : 0;
        human_size(u, sizeof u, used);
        human_size(t, sizeof t, total);
        human_size(f, sizeof f, free_b);
        // Percent computed on the SMALLER side first so a multi-gigabyte
        // volume does not overflow the multiply before the divide.
        unsigned long long pct = total ? (used * 100) / total : 0;

        snprintf(line, sizeof line, "%-10s %-12s %-8s %-8s %-8s %llu%%%s %s\n",
                 fs.name, fs.point, t, u, f, pct,
                 pct < 10 ? "  " : (pct < 100 ? " " : ""),
                 (fs.flags & QUERY_FS_PERSISTENT) ? "yes" : "no -- RAM only");
        sys_print(line);
        shown++;
    }

    if (!shown) {
        cmd_fail_msg("df", 0, "no filesystem is mounted");
        return 1;
    }
    free(point);
    return failed;
}
