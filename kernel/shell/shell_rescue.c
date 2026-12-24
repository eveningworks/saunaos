// `rescue <cmd> [args...]` -- the kernel's own copies of the file
// commands, for when /bin is damaged.
//
// WHY THIS EXISTS AT ALL. Every ordinary file command at this prompt is
// now a ring-3 program: `rm` runs /bin/rm, `cat` runs /bin/cat. That is
// what a Unix shell does, and it is what stops one command having two
// implementations that drift. But it means a disk whose /bin is empty
// or damaged leaves the shell unable to so much as LIST a directory --
// and a mounted filesystem with no working tools is a bad place to
// stand.
//
// WHY IT IS ONE COMMAND RATHER THAN ELEVEN. The precedent is `sash`
// (the stand-alone shell, which spells its built-in copies `-ls`,
// `-rm`) and busybox (one binary, many applets). Both make the same two
// guarantees this does: a rescue copy can NEVER shadow the real program
// -- you always know which one ran -- and the rescue set is visible AS
// A SET. The second is why one command won over eleven `-` names here:
// the whole point of moving these out of ring 0 is that kernel-side
// file code should be a small bounded thing, and a table in one file is
// something you can look at and ask "is this still small?". Eleven
// entries scattered through dispatch()'s chain is not.
//
// WHAT IT DOES NOT DO. It cannot REPAIR a missing /bin -- there is no
// way to write an ELF back onto the disk from a shell. Recovery is
// booting saunaos-live.iso (which carries a TFS3 image as a GRUB module)
// or re-seeding from the host, the same answer a real system gives. Its
// job is DIAGNOSIS -- see what is on the disk, and make the small
// changes that let a boot get further -- plus `sync`, so anything it
// does change actually reaches the platters.
//
// AND IT IS A TABLE, not a chain, because that is this project's rule
// for dispatch (tools/checks/check_dispatch.py) and because the table IS the
// documentation: adding a row is the only way to grow the rescue set,
// which is exactly the friction wanted here.
#include "shell.h"
#include "shell_internal.h"

// The count rides in fs_list()'s context (fs.h: never a global).
static void rescue_ls_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (*(int *)ctx)++;
    vga_write("  ");
    vga_write(name);
    if (is_dir) {
        vga_write("/\n");
        return;
    }
    // Deliberately plainer than /bin/ls: no columns, no sort, no flags.
    // A rescue listing that reimplemented ls would be the duplicate
    // this whole change exists to delete -- name and size is what
    // answers "is the file there, and is it empty?", which is the
    // question you have in this situation.
    vga_write("  ");
    vga_write_dec(size);
    vga_write(" bytes\n");
}

// Not a copy of /bin/ls. This is the one rescue command with no ring-0
// implementation left to reuse: the kernel shell has not listed a
// directory itself since `ls` became a /bin program, and the builtin
// wrapper that used to invoke that program is gone too. So this is
// written here as the minimum that answers the question -- and it is
// now the ONLY way to see a directory when /bin is damaged, which
// raises its stakes rather than lowering them.
static void rescue_ls(const char *args) {
    static char path[FS_PATH_MAX]; // static: a path is 4096 now and the kernel shell runs one command at a time
    if (!resolve_path((args && k_strlen(args) > 0) ? args : 0, path)) {
        vga_write("rescue ls: path too long\n");
        return;
    }
    if (!fs_is_dir(path)) {
        vga_write("rescue ls: not a directory: ");
        vga_write(path);
        vga_putc('\n');
        return;
    }
    vga_write(path);
    vga_write(":\n");
    int count = 0;
    fs_list(path, rescue_ls_cb, &count);
    // An empty directory and a missing one read identically otherwise,
    // and telling them apart is most of the point of running this.
    if (count == 0) vga_write("  (empty)\n");
}

// cmd_df() takes no arguments; every other entry takes the argument
// string. One adapter rather than two shapes in the table, so the
// dispatch below has no special case in it.
static void rescue_df(const char *args) {
    (void)args;
    cmd_df();
}

struct rescue_cmd {
    const char *name;
    void (*fn)(const char *args);
    const char *usage;
};

// THE RESCUE SET. Everything here is a kernel-side implementation that
// also exists as a /bin program -- except `ls`, whose ring-0 copy lives
// above. Keep it short: a row here is ring-0 code that has to be
// maintained forever, and the /bin version is the one that should be
// getting the features.
// cmd_dmesg() takes no arguments and every rescue entry is called with
// them, so this is the adapter and nothing more. Arguments are IGNORED
// rather than refused: `rescue dmesg -n 40` should show the log, not a
// usage error, because the flags belong to /bin/dmesg and this is the
// copy you reach for when /bin is what is broken.
// `err` and `warn` filter, Linux's `dmesg --level err+` and `warn+`:
// errors and worse (<3>), or warnings too (<4>) -- the cause of a boot
// gone wrong on one screen instead of many pages.
static void rescue_dmesg(const char *args) {
    if (args && k_strcmp(args, "err") == 0) cmd_dmesg_level(3);
    else if (args && k_strcmp(args, "warn") == 0) cmd_dmesg_level(4);
    else cmd_dmesg();
}

// THE WAY OUT, which syncs first: a reset with a `rescue rm` still in the
// write-back cache loses it. A sync that fails -- a root read-only after a
// disk fault -- refuses unless `force`, since what it could not write is
// lost by going; Ctrl+Alt+Del at this prompt is the forced restart.
static int synced_or_forced(const char *args, const char *what) {
    int force = args && k_strcmp(args, "force") == 0;
    if (args && args[0] && !force) {
        vga_printf("usage: rescue %s [force]\n", what);
        return 0;
    }
    uint32_t wrote = 0;
    if (fs_sync(&wrote)) return 1;
    if (force) {
        vga_write("sync FAILED -- going anyway, as `force` asked\n");
        return 1;
    }
    vga_printf("sync FAILED -- some sectors could not be written; `rescue %s force`\n"
               "goes anyway and loses them\n", what);
    return 0;
}

// `previous`: GRUB's rescue entry ONCE, the one whose boot words carry
// `kernel=previous` (whatever it is called), through grubenv's next_entry
// -- what `reboot --entry` does from ring 3, and GRUB empties it before
// booting, so the restart after is the default again.
static int arm_previous(void) {
    if (!fs_exists("/boot/kernel.old")) { vga_write("rescue reboot previous: there is no /boot/kernel.old\n"); return 0; }
    uint64_t size = fs_size("/boot/grub/grub.cfg");
    char *cfg = size && size < (1u << 20) ? kmalloc((size_t)size + 1) : 0;
    char title[128];
    int found = 0;
    if (cfg) {
        uint32_t n = fs_read_into("/boot/grub/grub.cfg", cfg, (uint32_t)size + 1);   // room for its NUL
        cfg[n] = 0;
        found = grubenv_entry_with(cfg, "kernel=previous", title, sizeof title);
        kfree(cfg);
    }
    if (!found) { vga_write("rescue reboot previous: grub.cfg has no entry with `kernel=previous`\n"); return 0; }
    const char *why = "";
    if (!fs_boot_env_set("next_entry", title, &why)) {
        vga_printf("rescue reboot previous: %s\n", why);
        return 0;
    }
    vga_printf("next boot only: %s\n", title);
    return 1;
}

static void rescue_reboot(const char *args) {
    if (args && k_strncmp(args, "previous", 8) == 0 && (args[8] == 0 || args[8] == ' ')) {
        // Synced (or forced) BEFORE arming: a refusal must not leave
        // next_entry set for whatever restart comes next.
        const char *rest = args[8] ? args + 9 : 0;
        if (synced_or_forced(rest, "reboot previous") && arm_previous()) system_reboot();
        return;
    }
    if (synced_or_forced(args, "reboot")) system_reboot();
}

static void rescue_poweroff(const char *args) {
    if (synced_or_forced(args, "poweroff")) system_poweroff();
}

void shell_ctrl_alt_del(void) {
    vga_write("\nCtrl+Alt+Del: syncing, then restarting\n");
    synced_or_forced("force", "reboot");
    system_reboot();
}

// THE PERMISSIONS A BOOT NEEDS. Root passes every check but one -- a
// program with no x bit does not run -- so a /bin without them starts init
// and nothing after it, /bin/chmod included; and with a system folder others
// may not enter, no daemon and no desktop account gets in.
// Bits are only ever ADDED, so a change somebody made on purpose stays.
//
// **A PROGRAM'S OWNER IS LEFT ALONE**: handing root a file its owner had
// made set-user-ID would make it a root shell.
// `files`: the bits the files anywhere IN it need, 0 to leave them alone. A
// library is only read.
#define PERM_DIR 0555   // read and enter a folder
static const struct { const char *dir; uint16_t files; } PERM_DIRS[] = {
    { "/", 0 },    { "/bin", 0555 },    { "/lib", 0444 },  { "/etc", 0 },
    { "/usr", 0 }, { "/usr/share", 0 }, { "/usr/lib", 0 }, { "/var", 0 },
    { "/var/lib", 0 }, { "/home", 0 },
};

// What a folder holds, collected first -- a listing's callback must not call
// fs_* on the mount it is walking -- as strings one after another, a folder's
// name ending in '/'.
struct perm_names { char *buf; size_t len, cap; int lost; };

static void perm_add(struct perm_names *n, const char *a, const char *b, int is_dir) {
    size_t la = k_strlen(a), lb = k_strlen(b), need = la + lb + 1 + (is_dir != 0);
    if (n->lost) return;
    if (n->len + need > n->cap) {
        size_t cap = n->cap ? n->cap * 2 : 4096;
        while (cap < n->len + need) cap *= 2;
        char *more = kmalloc(cap);
        if (!more) { n->lost = 1; return; }
        if (n->buf) { k_memcpy(more, n->buf, n->len); kfree(n->buf); }
        n->buf = more;
        n->cap = cap;
    }
    char *at = n->buf + n->len;
    k_memcpy(at, a, la);
    k_memcpy(at + la, b, lb);
    if (is_dir) at[la + lb] = '/';
    at[need - 1] = 0;
    n->len += need;
}

static void perm_name_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)size;
    perm_add(ctx, "", name, is_dir);
}

struct perm_tally { int wrong, fixed; };

static void perm_one(const char *path, uint16_t need, int repair, struct perm_tally *t) {
    struct fs_stat_info st;
    if (!fs_attrs(path, &st)) {
        vga_printf("  %s: missing\n", path);
        t->wrong++;
        return;
    }
    int bits = (st.mode & need) != need;
    int owner = st.is_dir && (st.uid != 0 || st.gid != 0);
    if (!bits && !owner) return;
    t->wrong++;
    vga_printf("  %s: mode 0%o%s", path, (unsigned)(st.mode & 07777), owner ? ", not root's" : "");
    if (repair) {
        int rc = owner ? fs_chown(path, 0, 0) : 0;
        if (!rc && bits) rc = fs_chmod(path, (uint16_t)((st.mode & 07777) | need));
        if (rc) vga_printf(" -- NOT repaired (error %d)", -rc);
        else { vga_write(" -- repaired"); t->fixed++; }
    }
    vga_putc('\n');
}

static void rescue_perms(const char *args) {
    int repair = args && k_strcmp(args, "repair") == 0;
    if (args && args[0] && !repair) {
        vga_write("usage: rescue perms [repair]\n");
        return;
    }
    static char path[FS_PATH_MAX];
    struct perm_tally t = { 0, 0 };
    int partial = 0;
    for (unsigned i = 0; i < sizeof PERM_DIRS / sizeof PERM_DIRS[0]; i++) {
        perm_one(PERM_DIRS[i].dir, PERM_DIR, repair, &t);
        if (!PERM_DIRS[i].files) continue;
        // Everything below it: the desktop is /bin/wm/system/toywm. `todo`
        // holds the folders found, whole and ending in '/', and grows as it
        // is read.
        struct perm_names todo = { 0, 0, 0, 0 };
        perm_add(&todo, PERM_DIRS[i].dir, "", 1);
        for (size_t d = 0; d < todo.len; d += k_strlen(todo.buf + d) + 1) {
            struct perm_names in = { 0, 0, 0, 0 };
            k_strlcpy(path, todo.buf + d, sizeof path);
            size_t base = k_strlen(path);
            path[base - 1] = 0;
            fs_list(path, perm_name_cb, &in);
            path[base - 1] = '/';
            for (size_t at = 0; at < in.len; at += k_strlen(in.buf + at) + 1) {
                const char *name = in.buf + at;
                size_t nl = k_strlen(name);
                int is_dir = name[nl - 1] == '/';
                if (base + nl >= sizeof path) { partial = 1; continue; }
                k_strlcpy(path + base, name, sizeof path - base);
                if (is_dir) path[base + nl - 1] = 0;
                perm_one(path, is_dir ? PERM_DIR : PERM_DIRS[i].files, repair, &t);
                if (is_dir) perm_add(&todo, path, "", 1);
            }
            if (in.lost) partial = 1;
            if (in.buf) kfree(in.buf);
        }
        if (todo.lost) partial = 1;
        if (todo.buf) kfree(todo.buf);
    }
    if (partial) vga_write("rescue perms: out of memory, or a path too long -- not every file was looked at\n");
    if (!t.wrong) {
        vga_write("rescue perms: the system's folders and programs are as a boot needs them\n");
    } else if (!repair) {
        vga_printf("rescue perms: %d wrong; `rescue perms repair` fixes them\n", t.wrong);
    } else {
        uint32_t wrote = 0;
        vga_printf("rescue perms: %d wrong, %d repaired%s\n", t.wrong, t.fixed,
                   fs_sync(&wrote) ? "" : " -- but the sync FAILED, so not on the disk");
    }
}

static const struct rescue_cmd RESCUE_CMDS[] = {
    { "ls",       rescue_ls,     "rescue ls [dir]" },
    { "cat",      cmd_cat,       "rescue cat <file>" },
    { "stat",     cmd_stat,      "rescue stat <path>" },
    { "df",       rescue_df,     "rescue df" },
    { "rm",       cmd_rm,        "rescue rm <path>" },
    { "touch",    cmd_touch,     "rescue touch <file>" },
    { "mkdir",    cmd_mkdir,     "rescue mkdir <dir>" },
    { "mv",       cmd_mv,        "rescue mv <from> <to>" },
    { "ln",       cmd_ln,        "rescue ln <file> <new>" },
    { "truncate", cmd_truncate,  "rescue truncate <file> <bytes>" },
    // sync is in the set for a reason the others are not: without it a
    // rescue edit sits in the write-back cache and a reset loses it.
    // `rescue rm` that does not survive the reboot is not a rescue.
    { "sync",     cmd_sync,      "rescue sync" },
    // dmesg is here for a different reason from the file commands, and
    // it is worth being explicit about the stretch. The set is nominally
    // "what you need to put /bin BACK" -- which is why `strace` went to
    // /bin and not here -- but this file's own opening says its job is
    // DIAGNOSIS, and the kernel log is the first thing you want when a
    // boot is going wrong. A machine whose /bin will not load is exactly
    // a machine that cannot run /bin/dmesg to find out why.
    //
    // It costs nothing to keep: the implementation is klog_dump() plus a
    // pager that already existed, so this is a table row rather than a
    // second copy of anything.
    { "dmesg",    rescue_dmesg,  "rescue dmesg [err|warn]" },
    // fsck for the same reason as dmesg: a disk that will not load
    // /bin is the disk most worth checking.
    { "fsck",     cmd_fsck,      "rescue fsck [repair]" },
    { "perms",    rescue_perms,  "rescue perms [repair]" },
    // The way out (synced_or_forced()): without them a reset button is,
    // and it skips the sync -- Linux's emergency shell has busybox
    // `reboot -f`, and SysRq S then B.
    { "reboot",   rescue_reboot,   "rescue reboot [previous] [force]" },
    { "poweroff", rescue_poweroff, "rescue poweroff [force]" },
};
#define RESCUE_COUNT (sizeof(RESCUE_CMDS) / sizeof(RESCUE_CMDS[0]))

// dispatch() asks this when a name resolved to nothing, so a missing
// /bin/<name> is reported as a missing PROGRAM rather than as an
// unknown command. `df` is in the table below, so `df` with no /bin/df
// is told about `rescue df`; `meminfo` is not, and gets the ordinary
// unknown-command message -- which is correct, since there is no kernel
// copy of it to point at any more.
int shell_rescue_has(const char *name) {
    if (!name) return 0;
    for (unsigned i = 0; i < RESCUE_COUNT; i++) {
        if (k_strcmp(RESCUE_CMDS[i].name, name) == 0) return 1;
    }
    return 0;
}

static void rescue_list(void) {
    vga_write("rescue -- the kernel's own copies of the file commands,\n");
    vga_write("for when /bin is missing or damaged. These never shadow a\n");
    vga_write("real program: plain `rm` always runs /bin/rm.\n\n");
    for (unsigned i = 0; i < RESCUE_COUNT; i++) {
        vga_write("  ");
        vga_write(RESCUE_CMDS[i].usage);
        vga_putc('\n');
    }
    vga_write("\nThey diagnose; they cannot put /bin back. For that, boot\n");
    vga_write("saunaos-live.iso or re-seed the image from the host.\n");
}

void cmd_rescue(const char *args) {
    if (!args || k_strlen(args) == 0) {
        rescue_list();
        return;
    }

    // Same first-word/rest split dispatch() does, needed again because
    // `rescue`'s arguments arrive as one string.
    char name[LINE_MAX];
    k_strlcpy(name, args, sizeof name);
    char *rest = name;
    while (*rest && *rest != ' ') rest++;
    if (*rest == ' ') {
        *rest = '\0';
        rest++;
        while (*rest == ' ') rest++;
        if (*rest == '\0') rest = 0;
    } else {
        rest = 0;
    }

    for (unsigned i = 0; i < RESCUE_COUNT; i++) {
        if (k_strcmp(RESCUE_CMDS[i].name, name) != 0) continue;
        RESCUE_CMDS[i].fn(rest);
        return;
    }

    vga_write("rescue: no such rescue command: ");
    vga_write(name);
    vga_write("\n(`rescue` alone lists them)\n");
}
