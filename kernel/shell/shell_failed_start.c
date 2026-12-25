// The menu for a system that could not finish starting: neither the desktop
// nor the login is there, and whoever is at the machine may not know a
// command. Every row runs what `rescue` has under the same name, and shows
// it running; the prompt is the last row.
#include "shell.h"
#include "shell_internal.h"

enum disk { DISK_FINE, DISK_REPAIR, DISK_BAD, DISK_UNCHECKED };   // FINE: for all that is known

static struct {
    // The quick look's: what is wrong, "" for nothing, and what to do.
    char what[160];
    struct shell_advice next;
    enum disk disk;
    int checked;   // everything was looked at, the disk too
    int refused;   // a restart was: something cannot be written to the disk
} st;

static const char *const DISK_WORDS[] = {
    [DISK_REPAIR] = "errors on the disk", [DISK_BAD] = "errors on the disk that no repair here can put right",
    [DISK_UNCHECKED] = "the disk could not be checked",
};

static void look(void) {
    st.next = (struct shell_advice){ 0, 0 };
    if (!shell_quick_look(st.what, sizeof st.what, &st.next)) st.what[0] = 0;
}

static void disk_is(int bad, const struct shell_advice *a) {
    st.disk = !bad ? DISK_FINE : a->then ? DISK_REPAIR : a->first ? DISK_BAD : DISK_UNCHECKED;
}

// `cmd` as it would be typed, so that the menu also teaches it.
static void run(const char *cmd) {
    vga_printf("> %s\n", cmd);
    cmd_rescue(cmd + sizeof "rescue " - 1);
}

// They come back only when the sync before them failed.
static void do_restart(void) { run("rescue reboot"); st.refused = 1; }
static void do_force(void)   { run("rescue reboot force"); }
static void do_off(void)     { run("rescue poweroff"); st.refused = 1; }

static void do_perms(void) {
    run("rescue perms repair");
    look();
    if (st.what[0]) vga_printf("\nStill wrong: %s\n", st.what);
    else if (st.disk == DISK_REPAIR) vga_printf("\nStill wrong: %s\n", DISK_WORDS[st.disk]);
    else do_restart();
}

static void do_disk(void) {
    struct shell_advice left = { 0, 0 };
    run("rescue fsck repair");
    disk_is(shell_check_disk(&left), &left);
    look();
    if (st.disk != DISK_FINE) vga_printf("\nStill wrong: %s\n", DISK_WORDS[st.disk]);
    else if (st.what[0]) vga_printf("\nStill wrong: %s\n", st.what);
    else do_restart();
}

static void do_check(void) {
    struct shell_advice disk = { 0, 0 };
    vga_write("> rescue check\n");
    disk_is(shell_check_all(&disk), &disk);
    look();
    st.checked = 1;
}

static void do_previous(void) { run("rescue reboot previous"); }

struct action { const char *label; void (*fn)(void); };   // no fn: the prompt

// The rows there are now, the suggested one marked; how many. Nothing is
// offered that cannot work.
static int build(struct fail_menu_row *rows, const struct action **acts, int *suggested) {
    static const struct action PERMS = { "Repair the permissions and restart", do_perms },
        DISK = { "Repair the disk and restart", do_disk },
        CHECK = { "Check everything, the disk too", do_check },
        PREVIOUS = { "Start the kernel from before the last update, once", do_previous },
        RESTART = { "Restart", do_restart },
        FORCE = { "Restart anyway, and lose what could not be saved", do_force }, OFF = { "Turn off", do_off }, PROMPT = { "Command line", 0 };
    char title[128];
    int n = 0;
    // THE DISK FIRST: the other repair writes to it.
    if (st.disk == DISK_REPAIR) acts[n++] = &DISK;
    if (st.next.then) acts[n++] = &PERMS;
    int repairs = n;
    acts[n++] = &CHECK;
    if (!shell_previous_kernel(title, sizeof title)) acts[n++] = &PREVIOUS;
    acts[n++] = &RESTART;
    if (st.refused) acts[n++] = &FORCE;
    acts[n++] = &OFF;
    acts[n++] = &PROMPT;
    // Once everything was looked at, the check has nothing more to say.
    *suggested = st.checked && !repairs ? 1 : 0;
    for (int i = 0; i < n; i++)
        rows[i] = (struct fail_menu_row){ acts[i]->label, i == *suggested ? "suggested" : 0 };
    return n;
}

// Enter, pressed at a black screen that took ten seconds or while a check
// ran, is no answer to what is shown after it.
static void drop_keys(void) { while (keyboard_try_getchar() >= 0) { } }

// The row chosen, or -1 with nothing to draw on.
static int pick(const struct fail_menu *m, int sel) {
    drop_keys();
    for (;;) {
        if (!fail_menu_draw(m, sel)) return -1;
        int k = shell_next_key();
        if (k == KEY_ARROW_UP) sel = (sel + m->count - 1) % m->count;
        else if (k == KEY_ARROW_DOWN) sel = (sel + 1) % m->count;
        else if (k == '\n' || k == '\r') return sel;
        else if (k >= '1' && k < '1' + m->count) return k - '1';
    }
}

void shell_failed_start(void) {
    static char error[160], found[256];
    struct fail_menu_row rows[9];
    const struct action *acts[9];
    int have_error = shell_first_error(error, sizeof error);
    look();
    for (;;) {
        int sel, quick = st.what[0] != 0, disk = st.disk != DISK_FINE;
        k_snprintf(found, sizeof found, "%s%s%s", disk ? DISK_WORDS[st.disk] : "", disk && quick ? "; " : "",
                   st.what);
        struct fail_menu m = {
            .title = "SaunaOS could not finish starting",
            .text = "Neither the desktop nor the login could be started.",
            .found = found[0] ? found : 0,
            .advice = quick && !st.next.first
                ? "Start the computer from the SaunaOS live disc and install over it." : 0,
            .rows = rows,
            .keys = "Up and Down, then Enter, or press the number. Nothing is changed before that.",
            .error = have_error ? error : 0,
        };
        m.count = build(rows, acts, &sel);
        klog_printf("shell: failed-start menu -- %s\n", m.found ? m.found : "the quick check found nothing");
        int got = pick(&m, sel);
        fail_menu_close();
        if (got < 0) return;
        klog_printf("shell: failed-start menu: %s\n", acts[got]->label);
        vga_clear();
        if (!acts[got]->fn) return;
        acts[got]->fn();
        drop_keys();
        vga_write("\nPress a key to go back to the menu. ");
        klog_printf("shell: failed-start menu: done, waiting for a key\n");
        shell_next_key();
    }
}
