// mount -- attach a filesystem at a path, or list what is attached.
//
// With no arguments it LISTS, which is what `mount` does on every Unix
// and is the form people actually type. The list is read from
// QUERY_FSINFO, the same record `df` formats differently -- one fact,
// two views, and no syscall of its own for listing.
//
// THE SOURCE IS A PARTITION NUMBER, NOT A PATH. SaunaOS has no /dev, so
// there is nothing to name a volume with; `mount 2 /boot` means "the
// second partition of the boot disk". `parttable` prints the numbers.
// A backend that needs no volume is named directly instead
// (`mount -t ramfs none /mnt`), which is how a scratch filesystem is
// made. See abi/mount_abi.h.
//
// A DISC IMAGE is a FILE as the source -- `mount DKMMSCIE.iso /mnt`, or
// with `-t iso9660` -- mounted read-only straight from the file (Linux's
// `mount -o loop`, with no loop device: kernel/fs/iso9660.c); a FAT
// floppy's image through a loop device (kernel/fs/loop.c), writable
// unless -r.
//
// A NETWORK SHARE is `-t smb //server/share`: there is no kernel SMB
// client, so this starts the process that is one (`smbfsd --url`), which
// mounts the point itself. Saved shares are each person's ~/.config/mounts.d's, not this.
//
// WHAT IT DELIBERATELY DOES NOT DO: no /etc/fstab, no `-a`, no
// remount-in-place, no per-filesystem option string. The first three
// want a config file this OS does not have; the fourth wants options no
// backend here has. To change a mount's flags: `umount` it and mount it
// again, which is two commands and no new mechanism.
#include "rt/sys.h"
#include "base/cmd.h"
#include "base/human.h"
#include "knum.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>   // strtoul

static const char *USAGE =
    "mount [-r] [-t <fstype>] [-o size=<n>[K|M|G],mode=<octal>,uid=<n>,gid=<n>] <device|partition|none> <mountpoint>\n"
    "       mount -t smb [-o user=<name>] //<server>/<share> <mountpoint>\n"
    "       mount [-r] [-t iso9660] <image.iso|image.img> <mountpoint>\n"
    "       mount                  list what is mounted";

// `-o size=` and nothing else. Linux's -o is a comma-separated string a
// filesystem parses for itself; this takes ONE option because there is
// one, and a parser for a list of one would be the second
// implementation of nothing (abi/mount_abi.h makes the same argument
// about the ABI). Returns MiB, or -1 if it is not a size.
//
// Rounds UP to a whole MiB, which is the ABI's unit: `-o size=1K` is a
// mount somebody asked to be small, and answering 0 would silently mean
// "the backend decides" -- the opposite.
static long parse_size_mib(const char *opt) {
    if (strncmp(opt, "size=", 5) != 0) return -1;
    uint64_t total;
    if (!k_parse_size(opt + 5, 1024 * 1024, &total)) return -1;   // a bare number is MiB
    unsigned long long mib = (total + (1024 * 1024 - 1)) / (1024 * 1024);
    if (mib > 0xFFFFFFFFULL) return -1;
    return (long)mib;
}

// mode=, uid=, gid=: the mount ROOT's owner and mode, and on a volume
// without owners every file's (Linux's tmpfs and vfat options), set by a
// chmod/chown of the point once it is mounted. -1 = not given.
struct root_opts { long mode, uid, gid; };

static int parse_num(const char *s, int base, long max, long *out) {
    char *end;
    unsigned long v = strtoul(s, &end, base);
    if (!*s || *end || v > (unsigned long)max) return -1;
    *out = (long)v;
    return 0;
}

// One -o word. 1 = taken, 0 = not one of these, -1 = malformed.
static int root_opt(const char *w, struct root_opts *ro) {
    if (!strncmp(w, "mode=", 5)) return parse_num(w + 5, 8, 07777, &ro->mode) ? -1 : 1;
    if (!strncmp(w, "uid=", 4)) return parse_num(w + 4, 10, 0x7FFFFFFF, &ro->uid) ? -1 : 1;
    if (!strncmp(w, "gid=", 4)) return parse_num(w + 4, 10, 0x7FFFFFFF, &ro->gid) ? -1 : 1;
    return 0;
}

static int apply_root(const char *point, const struct root_opts *ro) {
    if (ro->uid >= 0 || ro->gid >= 0) {
        if (sys_chown(point, ro->uid >= 0 ? (unsigned)ro->uid : SYS_OWNER_KEEP,
                      ro->gid >= 0 ? (unsigned)ro->gid : SYS_OWNER_KEEP) < 0) {
            cmd_fail("mount: setting the owner of", point);
            return 1;
        }
    }
    if (ro->mode >= 0 && sys_chmod(point, (unsigned)ro->mode) < 0) {
        cmd_fail("mount: setting the mode of", point);
        return 1;
    }
    return 0;
}

static int list(void) {
    struct query_fsinfo fs;
    char line[160];
    snprintf(line, sizeof line, "%-8s %-14s %-8s %s\n",
             "device", "on", "type", "options");
    sys_print(line);

    for (int i = 0; ; i++) {
        int n = sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs);
        if (n <= 0) break;
        if (!(fs.flags & QUERY_FS_MOUNTED)) continue;
        if (fs.flags & QUERY_FS_IMAGE) {
            snprintf(line, sizeof line, "%-8s %-14s %-8s %s,image\n", fs.source, fs.point, fs.name,
                     (fs.flags & QUERY_FS_RDONLY) ? "ro" : "rw");
        } else if (fs.flags & QUERY_FS_REMOTE) {
            // A share: its source instead of a device, and what its
            // server last said rather than a durability that means nothing.
            static const char *const st[] = { "", "idle", "connecting", "connected",
                                              "sign-in needed", "unreachable", "failed", "no server" };
            uint64_t s = fs.remote_state < 8 ? fs.remote_state : 0;
            snprintf(line, sizeof line, "%-8s %-14s %-8s ro,%s\n",
                     fs.source, fs.point, fs.name, st[s]);
        } else {
            snprintf(line, sizeof line, "%-8s %-14s %-8s %s%s%s%s\n",
                     fs.device[0] ? fs.device : "-", fs.point, fs.name,
                     (fs.flags & QUERY_FS_RDONLY) ? "ro" : "rw",
                     (fs.flags & QUERY_FS_PERSISTENT) ? "" : ",volatile",
                     (fs.flags & QUERY_FS_REMOVABLE) ? ",removable" : "",
                     (fs.flags & QUERY_FS_GONE) ? ",removed" : "");
        }
        sys_print(line);
    }
    return 0;
}

// `-t smb`: start a worker for the share and wait (briefly) for its
// mount to appear -- it mounts at once and connects on first use.
static int mount_smb(const char *url, const char *point, const char *user) {
    char args[512];
    int n = snprintf(args, sizeof args, "--url %s %s%s%s", url, point,
                     user ? " --user " : "", user ? user : "");
    if (n >= (int)sizeof args || strchr(url, ' ') || strchr(point, ' ')) {
        cmd_usage(USAGE);
        return 1;
    }
    int pid = sys_spawn("/bin/smbfsd", args, -1);
    if (pid < 0) { cmd_fail("mount", "/bin/smbfsd"); return 1; }
    for (int tries = 0; tries < 30; tries++) {
        struct query_fsinfo fs;
        for (int i = 0; sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs) > 0; i++)
            if ((fs.flags & QUERY_FS_REMOTE) && !strcmp(fs.point, point)) return 0;
        int code;
        if (sys_waitpid_nohang(pid, &code) == pid) break;   // it gave up, and said why
        sys_sleep_ms(100);
    }
    sys_eprint("mount: the share was not mounted (see above)\n");
    return 1;
}

int main(int argc, char **argv) {
    struct mount_request req;
    memset(&req, 0, sizeof req);
    const char *user = NULL;
    struct root_opts ro = { -1, -1, -1 };

    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (strcmp(argv[i], "-r") == 0) {
            req.flags |= SYS_MNT_RDONLY;
        } else if (strcmp(argv[i], "-t") == 0) {
            if (++i >= argc) { cmd_usage(USAGE); return 1; }
            snprintf(req.fstype, sizeof req.fstype, "%s", argv[i]);
        } else if (strcmp(argv[i], "-o") == 0) {
            if (++i >= argc) { cmd_usage(USAGE); return 1; }
            // A comma-separated list, as mount(8)'s -o is.
            char *opts = strdup(argv[i]);
            if (!opts) { sys_eprint("mount: out of memory\n"); return 1; }
            for (char *w = strtok(opts, ","); w; w = strtok(NULL, ",")) {
                if (strncmp(w, "user=", 5) == 0) { user = w + 5; continue; }   // opts lives to exit
                int r = root_opt(w, &ro);
                if (r < 0) { cmd_usage(USAGE); return 1; }
                if (r) continue;
                long mib = parse_size_mib(w);
                if (mib < 0) { cmd_usage(USAGE); return 1; }
                req.size_mib = (unsigned)mib;
            }
        } else {
            cmd_usage(USAGE);
            return 1;
        }
    }

    if (i == argc) return list();
    if (argc - i != 2) { cmd_usage(USAGE); return 1; }
    if (strcmp(req.fstype, "smb") == 0) return mount_smb(argv[i], argv[i + 1], user);
    if (user) { cmd_usage(USAGE); return 1; }    // user= is a share's option only

    // A FILE as the source is a disc image; a device name or partition
    // number never names one (there is no /dev).
    struct sys_stat st;
    if (!strcmp(req.fstype, "iso9660") ||
        (strcmp(argv[i], "none") && sys_stat(argv[i], &st) == 0 && !st.is_dir)) {
        req.point = argv[i + 1];
        if (strcmp(req.fstype, "iso9660")) req.fstype[0] = 0;   // -t iso9660: a CD or nothing, no loop
        if (sys_mount_image(&req, argv[i]) < 0) {
            cmd_fail("mount", argv[i]);
            return 1;
        }
        return 0;
    }

    // `none` is the conventional Unix spelling for "this filesystem has
    // no volume", and it reads better in a command line than an empty
    // argument would.
    if (strcmp(argv[i], "none") != 0) {
        snprintf(req.source, sizeof req.source, "%s", argv[i]);
    }
    req.point = argv[i + 1];

    if (sys_mount(&req) < 0) {
        cmd_fail("mount", argv[i + 1]);
        return 1;
    }
    return apply_root(argv[i + 1], &ro);
}
