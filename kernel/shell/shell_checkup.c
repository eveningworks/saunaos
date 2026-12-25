// What is wrong with a system that does not start, and what to do about it:
// `rescue perms`, `rescue check`, and what the kernel shell says above its
// first prompt. The rescue set's table is shell_rescue.c.
//
// THE START TEXT ONLY READS, AND NEVER THE WHOLE DISK: it stands between a
// person and the prompt, on a machine something is already wrong with. The
// disk's check is `rescue check`'s, which is asked for.
#include "shell.h"
#include "shell_internal.h"
#include "target.h"
#include "caltime.h"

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

struct perm_tally {
    int wrong, fixed, programs;   // `programs`: those in /bin that may not run
    int gone;                     // /bin or /lib is not there: nothing here can bring it back
    int quiet;                    // count, print nothing
};

static void perm_one(const char *path, uint16_t need, int repair, struct perm_tally *t) {
    struct fs_stat_info st;
    if (!fs_attrs(path, &st)) {
        // A folder that only holds what programs put there can be made again.
        t->wrong++;
        if (need != PERM_DIR || !k_strcmp(path, "/bin") || !k_strcmp(path, "/lib")) t->gone++;
        else if (repair && fs_mkdir(path)) t->fixed++;
        else repair = 0;
        if (!t->quiet) vga_printf("  %s: missing%s\n", path, repair && !t->gone ? " -- made again" : "");
        return;
    }
    int bits = (st.mode & need) != need;
    int owner = st.is_dir && (st.uid != 0 || st.gid != 0);
    if (!bits && !owner) return;
    t->wrong++;
    if (!st.is_dir && (need & 0111)) t->programs++;
    if (t->quiet) return;
    vga_printf("  %s: mode 0%o%s", path, (unsigned)(st.mode & 07777), owner ? ", not root's" : "");
    if (repair) {
        int rc = owner ? fs_chown(path, 0, 0) : 0;
        if (!rc && bits) rc = fs_chmod(path, (uint16_t)((st.mode & 07777) | need));
        if (rc) vga_printf(" -- NOT repaired (error %d)", -rc);
        else { vga_write(" -- repaired"); t->fixed++; }
    }
    vga_putc('\n');
}

// Every folder and file the table names. 0 when some could not be looked at.
static int perm_scan(int repair, struct perm_tally *t) {
    static char path[FS_PATH_MAX];
    int partial = 0;
    for (unsigned i = 0; i < sizeof PERM_DIRS / sizeof PERM_DIRS[0]; i++) {
        perm_one(PERM_DIRS[i].dir, PERM_DIR, repair, t);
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
                perm_one(path, is_dir ? PERM_DIR : PERM_DIRS[i].files, repair, t);
                if (is_dir) perm_add(&todo, path, "", 1);
            }
            if (in.lost) partial = 1;
            if (in.buf) kfree(in.buf);
        }
        if (todo.lost) partial = 1;
        if (todo.buf) kfree(todo.buf);
    }
    return !partial;
}

void rescue_perms(const char *args) {
    int repair = args && k_strcmp(args, "repair") == 0;
    if (args && args[0] && !repair) {
        vga_write("usage: rescue perms [repair]\n");
        return;
    }
    struct perm_tally t = { .quiet = 0 };
    if (!perm_scan(repair, &t))
        vga_write("rescue perms: out of memory, or a path too long -- not every file was looked at\n");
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

// ---- the start text and `rescue check` ------------------------------------

static void in(enum vga_color c, const char *s) {
    vga_set_color(c, VGA_BLACK);
    vga_write(s);
    vga_set_color(shell_fg, VGA_BLACK);
}

#define CMD  VGA_LIGHT_CYAN
#define BAD  VGA_LIGHT_RED
#define GOOD VGA_LIGHT_GREEN
#define HEAD VGA_LIGHT_BROWN   // VGA's yellow

// What is wrong with init, or NULL.
static const char *init_trouble(void) {
    const char *p = boot_init_problem();
    return p ? p : boot_init_refused() ? "the kernel could not load it" : 0;
}

// No system disk: the root is an empty one in memory, and everything on it
// is missing.
#define NO_DISK "no system disk could be read; what is here is empty and in memory"
static int no_disk(void) { return !fs_is_persistent() && !fs_is_dir("/bin"); }

// What the quick look found, into `what`, and what to do; 0 for nothing.
int shell_quick_look(char *what, size_t cap, struct shell_advice *adv) {
    if (no_disk()) {
        k_strlcpy(what, NO_DISK, cap);
        *adv = (struct shell_advice){ "rescue dmesg err", 0 };
        return 1;
    }
    const char *init = init_trouble();
    if (init) {
        k_snprintf(what, cap, "/bin/init, which starts everything else: %s", init);
        *adv = (struct shell_advice){ 0, 0 };
        return 1;
    }
    struct perm_tally t = { .quiet = 1 };
    int whole = perm_scan(0, &t);
    if (t.gone) {
        k_strlcpy(what, "/bin or /lib, where the system's programs are, is missing", cap);
        *adv = (struct shell_advice){ 0, 0 };
        return 1;
    }
    if (!t.wrong) {
        if (whole) return 0;
        k_strlcpy(what, "not every program could be looked at", cap);
        *adv = (struct shell_advice){ "rescue check", 0 };
        return 1;
    }
    if (t.programs) k_snprintf(what, cap, "%d program%s in /bin may not run", t.programs, t.programs == 1 ? "" : "s");
    else k_snprintf(what, cap, "%d of the system's folders and libraries missing or closed to programs", t.wrong);
    *adv = (struct shell_advice){ "rescue perms repair", "rescue reboot" };
    return 1;
}

// No command puts a program back: the set diagnoses (shell_rescue.c).
static void say_advice(const struct shell_advice *a) {
    if (!a->first) {
        vga_write("start the computer from the SaunaOS live disc and install over it\n");
        return;
    }
    in(CMD, a->first);
    if (a->then) { vga_write("  then  "); in(CMD, a->then); }
    vga_putc('\n');
}

void shell_rescue_tips(void) {
    static const struct { const char *cmd, *why; } STEPS[] = {
        { "rescue check",           "look at everything, the disk too" },
        { "rescue dmesg err",       "what went wrong" },
        { "rescue fsck repair",     "errors on the disk" },
        { "rescue reboot previous", "the kernel before the last update, once" },
    };
    char what[160];
    struct shell_advice adv;
    int found = shell_quick_look(what, sizeof what, &adv);
    vga_putc('\n');
    if (target_console_given_up())
        in(HEAD, "Neither the desktop nor the login could be started.\n");
    if (found) {
        in(BAD, "Found: ");
        vga_printf("%s\n  try  ", what);
        say_advice(&adv);
    } else {
        vga_write("Quick check: init and the permissions are fine. The disk was not checked.\n");
    }
    // The console's text reaches no log, and this is what a person was told.
    klog_printf("shell: rescue tips shown -- %s\n", found ? what : "the quick check found nothing");
    vga_putc('\n');
    in(HEAD, "If the system does not start, try these in order:\n");
    for (unsigned i = 0; i < sizeof STEPS / sizeof STEPS[0]; i++) {
        vga_printf("  %u  ", i + 1);
        in(CMD, STEPS[i].cmd);
        for (size_t n = k_strlen(STEPS[i].cmd); n < 24; n++) vga_putc(' ');
        vga_printf("%s\n", STEPS[i].why);
    }
    vga_putc('\n');
}

// WHAT THE LAST START SAID, from the log logd left on the disk: a rescue
// boot starts no logd, so the file is still that start's. The FIRST service
// init could not start -- the ones after it often fail for its sake. INIT'S
// OWN LINES ONLY, up to "startup finished": a day's use is not a boot.
#define LAST_LOG  "/var/log/saunaos.log"
#define LAST_LOOK (256u * 1024u)

enum { START_OK, START_FAILED, START_CUT, START_NO_LOG };

// From a log's text, cut up on the way. START_FAILED leaves the line in `out`; START_CUT is a start that never
// finished: a hang, or a reset.
// `all`: past "startup finished" too, where a desktop that was started and
// then crashed until init gave up on it is.
static int scan_start(char *log, char *out, size_t cap, int all) {
    int found = START_CUT;
    for (char *at = log; *at && found == START_CUT;) {
        char *end = at;
        while (*end && *end != '\n') end++;
        char *next = *end ? end + 1 : end;
        *end = 0;
        // "[kernel] [0.66] <3> init: ..." -- the message alone.
        while (*at == '[') {
            char *b = at;
            while (*b && *b != ']') b++;
            if (!*b) break;
            at = b + 1;
            while (*at == ' ') at++;
        }
        if (at[0] == '<' && at[1] && at[2] == '>') at += at[3] == ' ' ? 4 : 3;
        if (!k_strncmp(at, "init: ", 6)) {
            if (k_strstr(at, "failed to start") || k_strstr(at, "is crash-looping")) {
                k_strlcpy(out, at, cap);
                found = START_FAILED;
            } else if (!all && k_strstr(at, "startup finished")) {
                found = START_OK;
            }
        }
        at = next;
    }
    return found;
}

static int last_start(char *out, size_t cap) {
    uint64_t size = fs_size(LAST_LOG);
    if (!size) return START_NO_LOG;
    uint32_t len = size < LAST_LOOK ? (uint32_t)size : LAST_LOOK;
    char *log = kmalloc((size_t)len + 1);
    if (!log) return START_NO_LOG;
    uint32_t n = 0, r;
    while (n < len && (r = fs_read_range(LAST_LOG, n, log + n, len - n)) > 0) n += r;
    log[n] = 0;
    int found = n ? scan_start(log, out, cap, 0) : START_NO_LOG;
    kfree(log);
    return found;
}

int shell_first_error(char *out, size_t cap) {
    uint32_t len = klog_retained_bytes(), n = 0, r;
    uint64_t from = klog_total_bytes() - len, first = 0;
    char *log = kmalloc((size_t)len + 1);
    if (!log) return 0;
    while (n < len && (r = klog_read(from + n, log + n, len - n, &first)) > 0) n += r;
    log[n] = 0;
    int found = scan_start(log, out, cap, 1);
    kfree(log);
    return found == START_FAILED;
}

static void row(const char *name) {
    vga_printf("  %s", name);
    for (size_t n = k_strlen(name); n < 14; n++) vga_putc(' ');
}

// The disk's row; *adv set when a repair would help. 1 when something is wrong.
int shell_check_disk(struct shell_advice *adv) {
    row("disk");
    if (!fs_is_persistent()) { vga_write("in memory, nothing to check\n"); return 0; }
    static struct fs_check_result r;   // static: one command at a time here
    k_memset(&r, 0, sizeof r);
    int rc = fs_check_at("/", 0, &r);
    if (rc) { in(BAD, "not checked"); vga_printf("   %s\n", fs_check_refusal(rc)); return 1; }
    uint32_t bad = fs_check_problems(&r);
    if (!bad) { in(GOOD, "clean"); vga_printf("   (%u files)\n", r.records_used); return 0; }
    // What no repair touches (`rescue fsck` says which it is).
    uint32_t never = r.double_allocated + r.bad_names + r.unread;
    if (r.unread || r.double_allocated) never += r.leaked + r.orphans;   // nothing is taken back then
    vga_set_color(BAD, VGA_BLACK);
    vga_printf("%u problem%s", bad, bad == 1 ? "" : "s");
    vga_set_color(shell_fg, VGA_BLACK);
    if (never) vga_printf("   %u of them cannot be repaired", never);
    vga_putc('\n');
    *adv = bad > never ? (struct shell_advice){ "rescue fsck repair", "rescue reboot" }
                       : (struct shell_advice){ "rescue fsck", 0 };
    return 1;
}

void rescue_check(const char *args) {
    struct shell_advice disk = { 0, 0 };
    if (args && args[0]) vga_write("usage: rescue check\n");
    else shell_check_all(&disk);
}

int shell_check_all(struct shell_advice *disk) {
    if (no_disk()) {
        in(BAD, "  " NO_DISK "\n\n");
        in(HEAD, "Next: ");
        say_advice(&(struct shell_advice){ "rescue dmesg err", 0 });
        return 0;
    }
    struct shell_advice next = { 0, 0 };
    char what[160];
    int wrong = 0, reinstall = 0;

    const char *init = init_trouble();
    row("init");
    if (init) { in(BAD, init); vga_putc('\n'); wrong = reinstall = 1; }
    else in(GOOD, "ok\n");

    struct perm_tally t = { .quiet = 1 };
    int whole = perm_scan(0, &t);
    row("permissions");
    if (t.wrong) {
        vga_set_color(BAD, VGA_BLACK);
        vga_printf("%d wrong\n", t.wrong);
        vga_set_color(shell_fg, VGA_BLACK);
        if (t.gone) reinstall = 1;
        else next = (struct shell_advice){ "rescue perms repair", "rescue reboot" };
        wrong = 1;
    } else {
        in(whole ? GOOD : BAD, whole ? "ok\n" : "not all could be looked at\n");
        if (!whole) wrong = 1;
    }

    int disk_bad = shell_check_disk(disk);
    if (disk_bad) {
        // THE DISK FIRST: a repair of anything else writes to it, and its
        // damage may be why something is missing.
        if (disk->first) { next = *disk; reinstall = 0; }
        wrong = 1;
    }

    row("previous");
    const char *none = shell_previous_kernel(what, sizeof what);
    if (none) vga_printf("no   %s\n", none);
    else { in(GOOD, "ok"); vga_write("   the kernel before the last update can be started\n"); }

    // THIS start, when it is the one that failed: no logd may have run in it.
    int here = target_console_given_up();
    row(here ? "this start" : "last start");
    int last = here ? START_FAILED : last_start(what, sizeof what);
    struct fs_stat_info st;
    if (here) in(BAD, "neither the desktop nor the login could be started");
    else if (last == START_NO_LOG) vga_write("no log of it on the disk");
    else if (last == START_OK) in(GOOD, "ok   every service was started");
    else if (last == START_CUT) in(BAD, "did not finish: it hung, or was cut short");
    else in(BAD, what);
    if (!here && last != START_NO_LOG && fs_stat(LAST_LOG, &st)) {
        // Its own time: a start that got no further than init wrote none.
        struct rtc_time d;
        cal_epoch_to_rtc(st.modified, &d);
        vga_printf("\n                (its log is from %04u-%02u-%02u %02u:%02u UTC)", (unsigned)d.year, (unsigned)d.month,
                   (unsigned)d.day, (unsigned)d.hour, (unsigned)d.minute);
    }
    vga_write("\n\n");

    in(HEAD, "Next: ");
    int failed = last == START_FAILED || last == START_CUT;
    if (reinstall) say_advice(&(struct shell_advice){ 0, 0 });
    else if (next.first) say_advice(&next);
    else if (failed && !none) say_advice(&(struct shell_advice){ "rescue reboot previous", 0 });
    else if (failed || wrong) say_advice(&(struct shell_advice){ "rescue dmesg err", 0 });
    else { vga_write("nothing wrong was found.  "); say_advice(&(struct shell_advice){ "rescue reboot", 0 }); }
    return disk_bad;
}
