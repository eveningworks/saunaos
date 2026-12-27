// Properties -- what this file or folder is, and the few things about it
// worth changing here: its name, its permission bits, what opens its type.
//
// A WINDOW OF ITS OWN, spawned with the path as its argument, which is
// how Explorer and Dolphin do it and not how a toolkit modal would: a
// folder's total size is a RECURSIVE WALK no event loop should block on,
// a Properties window left open beside the listing is more useful than
// one that blocks it, and anything that can name a path can open one.
// NOT SINGLE-INSTANCE: comparing two files is why you open the second.
//
// THE LOOK is a band with the picture and the name, then cards
// (ui/uui_fileinfo.h, shared with the File Manager's details pane; close to
// GNOME Files' Properties): Permissions and Checksum are a line each that
// says how things are and opens in place, and the WINDOW grows and shrinks
// with them. Edits apply AT ONCE with a status line, as the File Manager's
// own rename does; there is no OK/Apply to forget.
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "rt/sys.h"
#include "kpath.h"
#include "ksha256.h"
#include "media/ufileinfo.h"
#include "base/uopen.h"
#include "media/uthumb.h"
#include "media/uclip.h"
#include "ui/ugfx.h"
#include "ui/uapp.h"
#include "base/ulog.h"
#include "ui/utheme.h"
#include "ui/uui_fileinfo.h"
#include "net/uvolinfo.h"
#include "ui/uui_textbox.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_button.h"
#include "ui/uui_focus.h"
#include "ui/uui_route.h"   // UUI_REASON_*
#include "ui/uui_widget.h"  // uui_custom
#include "query_abi.h"
#include "userfs_abi.h"
#include "base/udate.h"
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <unistd.h>

enum {
    ID_INFO = 1, ID_NAME, ID_OPENS, ID_SUM, ID_CMP, ID_OPEN, ID_SHOW, ID_COPY,
    ID_PERM = 20,             // + 0..8: owner, group, others x read, write, run
};
enum { SLOT_OPENS = 1, SLOT_PERM, SLOT_SUM };
enum { POST_THUMB = 1 };

static struct ufileinfo g_fi;
static struct uui_fileinfo g_info;
static struct uui_textbox g_name, g_cmp;
static struct uui_dropdown g_opens;
static struct uui_checkbox g_perm[9];
static struct uui_button g_sum, g_open, g_show, g_copy;
static struct uapp *g_app;
static struct uui_custom g_labels;
static char g_title[UFI_PATH + 16];
static char g_status[120];

static struct uopen_app *g_apps;       // uopen_apps_for()'s, replaced per file
static const char **g_app_names;
static int g_napps, g_app_cur;

// The checksum, read a slice per tick so the window keeps answering.
static int g_sum_fd = -1;
static struct ksha256 g_sha;
static char g_sum_hex[2 * KSHA256_LEN + 1];
static unsigned long long g_sum_done;

static const struct uimg *g_preview;

static int is_file(void) { return g_fi.ok && !g_fi.st.is_dir; }

static void status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_status, sizeof g_status, fmt, ap);
    va_end(ap);
    ulogf("properties: status %s\n", g_status);
}

// --- the widgets, as routed items --------------------------------------------

static struct uui_item g_items[] = {
    { .ops = &uui_fileinfo_ops, .widget = &g_info, .id = ID_INFO, .name = "info" },
    // The slots' labels, drawn over the widget's ground (custom: no hit).
    { .ops = &uui_custom_ops,   .widget = &g_labels },
    { .ops = &uui_textbox_ops,  .widget = &g_name, .id = ID_NAME, .name = "name" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[0], .id = ID_PERM + 0, .name = "perm0" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[1], .id = ID_PERM + 1, .name = "perm1" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[2], .id = ID_PERM + 2, .name = "perm2" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[3], .id = ID_PERM + 3, .name = "perm3" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[4], .id = ID_PERM + 4, .name = "perm4" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[5], .id = ID_PERM + 5, .name = "perm5" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[6], .id = ID_PERM + 6, .name = "perm6" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[7], .id = ID_PERM + 7, .name = "perm7" },
    { .ops = &uui_checkbox_ops, .widget = &g_perm[8], .id = ID_PERM + 8, .name = "perm8" },
    { .ops = &uui_button_ops,   .widget = &g_sum,  .id = ID_SUM,  .name = "sum" },
    { .ops = &uui_textbox_ops,  .widget = &g_cmp,  .id = ID_CMP,  .name = "compare" },
    { .ops = &uui_button_ops,   .widget = &g_open, .id = ID_OPEN, .name = "open" },
    { .ops = &uui_button_ops,   .widget = &g_show, .id = ID_SHOW, .name = "show" },
    { .ops = &uui_button_ops,   .widget = &g_copy, .id = ID_COPY, .name = "copy" },
    // The dropdown LAST: its open list is drawn over what lies below it.
    { .ops = &uui_dropdown_ops, .widget = &g_opens, .id = ID_OPENS, .name = "opens" },
};
#define N_ITEMS ((int)(sizeof g_items / sizeof g_items[0]))

static struct uui_focusable g_ring[N_ITEMS];
static struct uui_focus g_focus;

static struct uui_item *item(int id) {
    for (int i = 0; i < N_ITEMS; i++) if (g_items[i].id == id) return &g_items[i];
    return 0;
}

// --- sizes -------------------------------------------------------------------

static int per(void)    { int p = ugfx_char_advance('n'); return p > 0 ? p : 8; }
static int win_w(void)  { return per() * 60; }
static int bar_h(void)  { return utheme_control_h() + 2 * utheme_pad(); }
static int ctl_h(void)  { return utheme_control_h(); }
static int line_h(void) { return ugfx_char_h() + utheme_gap(); }

static int row_h(void)  { return uui_fileinfo_row_h(&g_info); }

// ONE height, computed or not: the field and its button (there from the
// start, so a sum can be typed or pasted first), the digest's two lines and
// the verdict. A slot that grew on Compute pushed its own contents past the
// window's foot.
static int sum_slot_h(void) { return row_h() + 3 * line_h() + ugfx_px(10); }

// WHO, AND WHAT THEY MAY: the owner, the group, everyone else, a row each
// with its boxes; then the mode and the inode, and -- on a file this account
// may not chmod -- why the boxes are greyed.
// Read here, not in media/ufileinfo: SYS_STATX is a runtime symbol a
// library may not need (check_lib_layers.py). Not known: "?", and the
// boxes stay live for the kernel to decide. The names are resolved once:
// getpwuid() reads /etc/passwd, and the slot is drawn every frame.
static uint32_t g_uid;
static int g_owner_known;
static char g_owner[160], g_group[64];

// The owner as a person reads it -- the account's full name, else its
// login, else its number -- and "(you)" on this account's own file.
static void load_owner(void) {
    struct sys_statx sx;
    g_owner_known = sys_statx(g_fi.path, &sx) == 0;
    g_uid = g_owner_known ? sx.uid : 0;
    snprintf(g_owner, sizeof g_owner, "?");
    snprintf(g_group, sizeof g_group, "?");
    if (!g_owner_known) return;
    struct passwd *pw = getpwuid(sx.uid);
    const char *n = pw ? (pw->pw_gecos && pw->pw_gecos[0] ? pw->pw_gecos : pw->pw_name) : 0;
    if (n) snprintf(g_owner, sizeof g_owner, "%s%s", n, sx.uid == geteuid() ? " (you)" : "");
    else snprintf(g_owner, sizeof g_owner, "%u", (unsigned)sx.uid);
    struct group *gr = getgrgid(sx.gid);
    if (gr) snprintf(g_group, sizeof g_group, "%s", gr->gr_name);
    else snprintf(g_group, sizeof g_group, "%u", (unsigned)sx.gid);
}

static int may_chmod(void) {
    uid_t e = geteuid();
    return !g_owner_known || e == 0 || e == g_uid;
}

static int perm_slot_h(void) {
    return 3 * row_h() + line_h() + ugfx_px(14) + (may_chmod() ? 0 : line_h());
}

// What this account may do with it, by the kernel's answer, and what everyone else may, in words that fit the line.
static void perm_note(char *out, size_t cap) {
    static const char *const CAN[2][3] = { { "cannot open it", "can read it", "can change it" },
                                           { "cannot open it", "can look in it", "can change it" } };
    int dir = g_fi.st.is_dir != 0, need = dir ? 05 : 04, may = (access(g_fi.path, R_OK) == 0) << 2 | (access(g_fi.path, W_OK) == 0) << 1 |
              (access(g_fi.path, X_OK) == 0);
    int o = (int)(g_fi.st.mode & 07), you = may & 02 ? 2 : (may & need) == need, all = o & 02 ? 2 : (o & need) == need;
    if (you == all) snprintf(out, cap, "%s%s", you ? "Everyone " : "Only its owner can open it", you ? CAN[dir][you] : "");
    else snprintf(out, cap, "You %s, others %s", CAN[dir][you], CAN[dir][all]);
}

static char g_sum_note[64] = "SHA-256, not computed yet";

static void slots(void) {
    char note[UUI_FI_VALUE];
    if (is_file() && g_napps > 0) uui_fileinfo_slot_row(&g_info, "Opens with", SLOT_OPENS);
    if (g_fi.ok) {
        uui_fileinfo_slot(&g_info, "Permissions", "tb-lock", SLOT_PERM, perm_slot_h());
        perm_note(note, sizeof note);
        uui_fileinfo_note(&g_info, "Permissions", note);
    }
    if (is_file()) {
        uui_fileinfo_slot(&g_info, "Checksum", "tb-shield", SLOT_SUM, sum_slot_h());
        uui_fileinfo_note(&g_info, "Checksum", g_sum_note);
    }
}

static void rebuild(void) {
    uui_fileinfo_set(&g_info, &g_fi);
    slots();
}

// No taller than the screen leaves room for: its height less the taskbar,
// a title bar and the window's offset, about twelve lines. Past that the
// widget scrolls. A window that grows is kept inside the work area by the
// compositor (wm_client.c's keep_in_work_area()).
static int content_h(void) {
    int h = uui_fileinfo_height(&g_info, win_w()) + bar_h();
    struct query_display q;
    int cap = ugfx_char_h() * 46;
    if (sys_query_record(QUERY_DISPLAY, 0, &q, sizeof q) >= (int)sizeof q && q.height)
        cap = (int)q.height - 6 * ugfx_char_h();
    return h > cap ? cap : h;
}

// --- layout: the slots' controls go where the widget says ---------------------

static void place(int slot, int on, void (*fn)(int x, int y, int w, int h)) {
    int x, y, w, h;
    int shown = on && uui_fileinfo_slot_rect(&g_info, slot, &x, &y, &w, &h);
    if (shown) fn(x, y, w, h);
    (void)shown;
}

static int g_name_on, g_opens_on, g_perm_on, g_sum_on;
static int g_naming;                         // the name is being changed

static void lay_opens(int x, int y, int w, int h) {
    g_opens_on = 1;
    int most = per() * 26;
    uui_dropdown_set_geometry(&g_opens, x, y + (h - ctl_h()) / 2, w < most ? w : most, ctl_h());
}
static int perm_col(void) { return per() * 10; }
static int perm_x(int x, int w) { return x + w - 3 * perm_col(); }
static void lay_perm(int x, int y, int w, int h) {
    (void)h;
    g_perm_on = 1;
    int off = !may_chmod();
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            uui_checkbox_set_geometry(&g_perm[r * 3 + c], perm_x(x, w) + c * perm_col(), y + r * row_h() + (row_h() - ugfx_char_h()) / 2);
            g_perm[r * 3 + c].disabled = off;   // greyed, not offered: chmod would refuse
        }
}
static void lay_sum(int x, int y, int w, int h) {
    (void)h;
    g_sum_on = 1;
    int bw, bh, top = y + (row_h() - ctl_h()) / 2;
    uui_button_natural_size(&g_sum, &bw, &bh);
    uui_button_set_geometry(&g_sum, x + w - bw, top, bw, ctl_h());
    uui_textbox_set_geometry(&g_cmp, x, top, w - bw - utheme_pad(), ctl_h());
}
// The field over the name in the band, while it is being changed.
static void lay_name(void) {
    int x, y, w, h;
    g_info.naming = g_naming;
    if (!g_naming) return;
    g_name_on = uui_fileinfo_name_rect(&g_info, &x, &y, &w, &h);
    uui_textbox_set_geometry(&g_name, x - ugfx_px(8), y + (h - ctl_h()) / 2, w + ugfx_px(8), ctl_h());
}

// A control is shown only when wholly inside the facts widget: a slot
// partly scrolled away keeps the part that is in view.
static int inside(int y, int h) { return y >= g_info.y && y + h <= g_info.y + g_info.h; }

static void layout(int cw, int ch) {
    g_name_on = g_opens_on = g_perm_on = g_sum_on = 0;
    uui_fileinfo_set_geometry(&g_info, 0, 0, cw, ch - bar_h());
    g_labels.x = 0; g_labels.y = 0; g_labels.w = cw; g_labels.h = ch - bar_h();
    lay_name();
    place(SLOT_OPENS, is_file(), lay_opens);
    place(SLOT_PERM, g_fi.ok, lay_perm);
    place(SLOT_SUM, is_file(), lay_sum);
    item(ID_NAME)->hidden = !g_name_on || !inside(g_name.y, g_name.h);
    item(ID_OPENS)->hidden = !g_opens_on || !inside(g_opens.y, g_opens.h);
    for (int i = 0; i < 9; i++) item(ID_PERM + i)->hidden = !g_perm_on || !inside(g_perm[i].y, g_perm[i].h);
    item(ID_SUM)->hidden = !g_sum_on || !inside(g_sum.y, g_sum.h);
    item(ID_CMP)->hidden = !g_sum_on || !inside(g_cmp.y, g_cmp.h);

    int p = utheme_pad(), by = ch - bar_h() + p, bw, bh, x = p;
    uui_button_natural_size(&g_open, &bw, &bh);
    uui_button_set_geometry(&g_open, x, by, bw, ctl_h());
    x += bw + p / 2;
    uui_button_natural_size(&g_show, &bw, &bh);
    uui_button_set_geometry(&g_show, x, by, bw, ctl_h());
    uui_button_natural_size(&g_copy, &bw, &bh);
    uui_button_set_geometry(&g_copy, cw - p - bw, by, bw, ctl_h());
    item(ID_OPEN)->hidden = !g_fi.ok;

    // The keys reach only what is shown -- and stay with the control they were on, whatever came or went before it.
    const void *held = g_focus.current >= 0 && g_focus.current < g_focus.count ? g_ring[g_focus.current].widget : 0;
    int n = 0, at = -1;
    for (int i = 0; i < N_ITEMS; i++) {
        const struct uui_item *it = &g_items[i];
        if (it->hidden || it->id == ID_INFO || it->widget == &g_labels) continue;
        if (it->widget == held) at = n;
        g_ring[n].widget = it->widget;
        g_ring[n].ops = it->ops == &uui_textbox_ops ? &uui_textbox_focus_ops : it->ops;
        n++;
    }
    g_focus.items = g_ring;
    g_focus.count = n;
    g_focus.current = at;
}

// A section opened or closed, or a slot grew: the window follows.
static void resize(void) {
    if (!g_app) return;
    uapp_resize(g_app, win_w(), content_h());
}

// --- the facts shown and logged ----------------------------------------------

static void sync_controls(void) {
    uui_textbox_set_text(&g_name, g_fi.name);
    unsigned m = g_fi.st.mode;
    static const unsigned bit[9] = { 0400, 0200, 0100, 040, 020, 010, 04, 02, 01 };
    for (int i = 0; i < 9; i++) g_perm[i].checked = (m & bit[i]) != 0;
    uopen_apps_free(g_apps, g_napps);
    free(g_app_names);
    g_app_cur = -1;
    g_napps = is_file() ? uopen_apps_for(g_fi.path, &g_apps, &g_app_cur) : 0;
    g_app_names = g_napps ? malloc(sizeof *g_app_names * (size_t)g_napps) : 0;
    if (!g_app_names) { uopen_apps_free(g_apps, g_napps); g_apps = 0; g_napps = 0; g_app_cur = -1; }
    for (int i = 0; i < g_napps; i++) g_app_names[i] = g_apps[i].name;
    uui_dropdown_set_items(&g_opens, g_app_names, g_napps);
    if (g_app_cur >= 0) uui_dropdown_set_selected(&g_opens, g_app_cur);
}

// What the window says, for the tools that read it (the name, type,
// location, size, contents, both times and the inode).
static void log_rows(void) {
    char size[48], t[48];
    ufileinfo_size_text(&g_fi, size, sizeof size);
    ulogf("properties: row Name=%s\n", g_fi.name);
    ulogf("properties: row Type=%s\n", g_fi.type);
    ulogf("properties: row Location=%s\n", g_fi.dir);
    if (!g_fi.ok) return;
    ulogf("properties: row Size=%s\n", size);
    if (g_fi.st.is_dir)
        ulogf("properties: row Contains=%d file%s, %d folder%s%s\n", g_fi.files, g_fi.files == 1 ? "" : "s",
              g_fi.dirs, g_fi.dirs == 1 ? "" : "s", g_fi.walking ? " (counting...)" : "");
    else if (g_fi.opens[0])
        ulogf("properties: row Opens with=%s\n", g_fi.opens);
    udate_format(t, sizeof t, &g_fi.st.created, UDATE_DATE | UDATE_TIME | UDATE_SECONDS);
    ulogf("properties: row Created=%s\n", t);
    udate_format(t, sizeof t, &g_fi.st.modified, UDATE_DATE | UDATE_TIME | UDATE_SECONDS);
    ulogf("properties: row Modified=%s\n", t);
    ulogf("properties: row Mode=%04o\n", g_fi.st.mode & 07777);
    ulogf("properties: row Owner=%s\n", g_owner);
    ulogf("properties: row Group=%s\n", g_group);
    ulogf("properties: row Inode=%llu\n", (unsigned long long)g_fi.st.ino);
}

static void set_title(void) {
    snprintf(g_title, sizeof g_title, "%s Properties", g_fi.name);
    if (g_app) uapp_set_title(g_app, g_title);
}

// --- the edits -----------------------------------------------------------------

static void name_start(void) {
    if (g_naming || !g_fi.ok) return;
    uui_fileinfo_scroll(&g_info, -g_info.scroll);   // the name is at the top
    g_naming = 1;
    uui_textbox_set_text(&g_name, g_fi.name);
    layout(uapp_width(g_app), uapp_height(g_app));   // the field is there, and in the keys' ring
    for (int i = 0; i < g_focus.count; i++)
        if (g_ring[i].widget == &g_name) uui_focus_set(&g_focus, i);
    const char *dot = is_file() ? strrchr(g_fi.name, '.') : 0;   // a file's name without its ending, as in the File Manager
    uui_textbox_select(&g_name, 0, dot && dot > g_fi.name ? (int)(dot - g_fi.name) : (int)strlen(g_fi.name));
}

static void commit_name(void) {
    if (!g_naming) return;
    g_naming = 0;
    const char *want = uui_textbox_text(&g_name), *why = 0;
    if (!strcmp(want, g_fi.name)) return;
    char was[UFI_PATH];
    strlcpy(was, g_fi.name, sizeof was);
    if (ufileinfo_rename(&g_fi, want, &why) < 0) {
        status("Not renamed: %s", why);
        uui_textbox_set_text(&g_name, g_fi.name);
        return;
    }
    status("Renamed %s to %s", was, g_fi.name);
    set_title();
    rebuild();
    log_rows();
}

static void commit_perm(void) {
    static const unsigned bit[9] = { 0400, 0200, 0100, 040, 020, 010, 04, 02, 01 };
    unsigned m = g_fi.st.mode & ~0777u;
    for (int i = 0; i < 9; i++) if (g_perm[i].checked) m |= bit[i];
    const char *why = 0;
    if (ufileinfo_chmod(&g_fi, m, &why) < 0) { status("Permissions not changed: %s", why); sync_controls(); return; }
    status("Permissions set to %04o", g_fi.st.mode & 07777);
    slots();                                 // the line says it in words
    ulogf("properties: row Mode=%04o\n", g_fi.st.mode & 07777);
}

static void commit_opens(void) {
    int k = uui_dropdown_selected(&g_opens);
    if (k < 0 || k >= g_napps || k == g_app_cur) return;
    const char *dot = strrchr(g_fi.name, '.');
    if (uopen_set_default(g_fi.path, g_apps[k].entry) < 0) {
        status("Could not save the choice");
        uui_dropdown_set_selected(&g_opens, g_app_cur);
        return;
    }
    g_app_cur = k;
    strlcpy(g_fi.opens, g_apps[k].name, sizeof g_fi.opens);
    status("%s files open with %s now", dot ? dot : "These", g_apps[k].name);
    ulogf("properties: row Opens with=%s\n", g_fi.opens);
}

static void log_verdict(void);

static void sum_note(const char *note) {
    snprintf(g_sum_note, sizeof g_sum_note, "%s", note);
    uui_fileinfo_note(&g_info, "Checksum", g_sum_note);
}

static void start_sum(void) {
    g_sum_fd = open(g_fi.path, O_RDONLY);
    if (g_sum_fd < 0) { status("Cannot read the file to sum it"); return; }
    ksha256_init(&g_sha);
    g_sum_done = 0;
    g_sum.disabled = 1;
    sum_note("SHA-256, computing...");
}

static int sum_step(void) {
    static uint8_t buf[64 * 1024];
    if (g_sum_fd < 0) return 0;
    for (int i = 0; i < 4; i++) {
        long n = read(g_sum_fd, buf, sizeof buf);
        if (n > 0) { ksha256_update(&g_sha, buf, (size_t)n); g_sum_done += (unsigned long long)n; continue; }
        close(g_sum_fd);
        g_sum_fd = -1;
        if (n < 0) {
            status("Reading the file failed");
            sum_note("SHA-256, the file could not be read");
            g_sum.disabled = 0;
            return 1;
        }
        unsigned char d[KSHA256_LEN];
        ksha256_final(&g_sha, d);
        for (int k = 0; k < KSHA256_LEN; k++) snprintf(g_sum_hex + 2 * k, 3, "%02x", d[k]);
        g_sum.disabled = 0;
        sum_note("SHA-256 computed");
        ulogf("properties: row SHA-256=%s\n", g_sum_hex);
        log_verdict();
        return 1;
    }
    char pct[64];
    snprintf(pct, sizeof pct, "SHA-256, computing... %d %%", g_fi.st.size ? (int)(g_sum_done * 100 / g_fi.st.size) : 100);
    sum_note(pct);
    return 1;
}

// The pasted sum against ours: case and spaces ignored, as sha256sum -c
// lines carry the name after two spaces.
static int sum_verdict(void) {
    const char *s = uui_textbox_text(&g_cmp);
    char a[2 * KSHA256_LEN + 1];
    int n = 0;
    for (; *s && n < 2 * KSHA256_LEN; s++) {
        char c = *s;
        if (c == ' ' && n == 0) continue;
        if (c == ' ') break;
        a[n++] = (char)(c >= 'A' && c <= 'F' ? c + 32 : c);
    }
    a[n] = 0;
    if (!n) return 0;
    return !strcmp(a, g_sum_hex) ? 1 : -1;
}

// --- drawing -----------------------------------------------------------------

static void draw_perm(struct ugfx_surface *s, int x, int y, int w) {
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED), bg = UTHEME_CARD;
    int mid = (row_h() - ugfx_char_h()) / 2, room = perm_x(x, w) - x - utheme_pad();
    static const char *const WHO[3] = { "Owner", "Group", "Everyone else" };
    const char *name[3] = { g_owner, g_group, 0 };
    for (int r = 0; r < 3; r++) {
        int ry = y + r * row_h(), kw = ugfx_text_width(WHO[r]) + ugfx_px(8);
        if (r) ugfx_fill_rect(s, g_info.x + ugfx_px(15), ry, g_info.w - ugfx_px(30), 1, uui_fileinfo_line());
        ugfx_draw_string_clipped(s, x, ry + mid, room, WHO[r], UTHEME_TEXT, bg);
        if (name[r]) ugfx_draw_string_elided(s, x + kw, ry + mid, room - kw, name[r], dim, bg);
    }
    int fy = y + 3 * row_h();
    ugfx_fill_rect(s, g_info.x + ugfx_px(15), fy, g_info.w - ugfx_px(30), 1, uui_fileinfo_line());
    fy += ugfx_px(8);
    char m[200];
    snprintf(m, sizeof m, "Mode %04o \xc2\xb7 inode %llu \xc2\xb7 %u link%s", g_fi.st.mode & 07777, (unsigned long long)g_fi.st.ino,
             g_fi.st.nlink, g_fi.st.nlink == 1 ? "" : "s");
    ugfx_draw_string_elided(s, x, fy, w, m, dim, bg);
    if (may_chmod()) return;
    snprintf(m, sizeof m, "Only %s can change these.", g_owner);
    ugfx_draw_string_elided(s, x, fy + line_h(), w, m, dim, bg);
}

static void draw_sum(struct ugfx_surface *s, int x, int y, int w) {
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED), bg = UTHEME_CARD;
    int dy = y + row_h() + ugfx_px(4);           // under the field and its button
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_mono(UGFX_FONT_REGULAR));
    char half[KSHA256_LEN + 1] = "";
    if (g_sum_hex[0]) memcpy(half, g_sum_hex, KSHA256_LEN);
    half[KSHA256_LEN] = 0;
    ugfx_draw_string_clipped(s, x, dy, w, half, UTHEME_TEXT, bg);
    ugfx_draw_string_clipped(s, x, dy + line_h(), w, g_sum_hex[0] ? g_sum_hex + KSHA256_LEN : "", UTHEME_TEXT, bg);
    ugfx_set_font(was);
    int v = g_sum_hex[0] ? sum_verdict() : 0, typed = uui_textbox_text(&g_cmp)[0] != 0;
    const char *msg = v > 0 ? "Matches the sum given" : v < 0 ? "Does NOT match the sum given"
                    : typed ? "Compute the sum to compare it" : "Paste a sum above to compare it with this file's";
    uint32_t c = v > 0 ? utheme_action(UTHEME_ACT_CREATE) : v < 0 ? utheme_action(UTHEME_ACT_DANGER) : dim;
    ugfx_draw_string_elided(s, x, g_sum_hex[0] ? dy + 2 * line_h() : dy, w, msg, c, bg);
}

static void draw_slots(struct ugfx_surface *s) {
    int x, y, w, h;
    if (uui_fileinfo_slot_rect(&g_info, SLOT_PERM, &x, &y, &w, &h)) draw_perm(s, x, y, w);
    if (is_file() && uui_fileinfo_slot_rect(&g_info, SLOT_SUM, &x, &y, &w, &h)) draw_sum(s, x, y, w);
}

static void log_space_layout(void) {
    int x, y, w, h;
    for (int i = 0; i < g_info.nshare; i++)
        if (uui_fileinfo_share_rect(&g_info, i, &x, &y, &w, &h))
            uapp_logf_layout("properties: share %s %d %d %d %d\n", g_info.share[i].name, x, y, w, h);
    if (uui_fileinfo_bar_rect(&g_info, &x, &y, &w, &h)) uapp_logf_layout("properties: bar %d %d %d %d\n", x, y, w, h);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = d->surface;
    const struct utheme *t = utheme_current();
    layout(s->w, s->h);
    int by = s->h - bar_h();
    ugfx_fill_rect(s, 0, by, s->w, bar_h(), t->chrome);
    ugfx_fill_rect(s, 0, by, s->w, 1, t->separator);
    // The status between the bar's buttons, elided.
    int x0 = g_show.x + g_show.w + utheme_pad(), x1 = g_copy.x - utheme_pad();
    if (x1 > x0)
        ugfx_draw_string_elided(s, x0, by + (bar_h() - ugfx_char_h()) / 2, x1 - x0, g_status,
                                uui_state_bg(t->text, UUI_STATE_DISABLED), t->chrome);
    uapp_log_layout(a, "properties");
    int x, y, w, h;
    for (int i = 0; i < g_info.ncard; i++)
        if (uui_fileinfo_header_rect(&g_info, g_info.card[i].title, &x, &y, &w, &h))
            uapp_logf_layout("properties: section %s %d %d %d %d %d\n", g_info.card[i].title, x, y, w, h, g_info.card[i].open);
    log_space_layout();
    if (uui_fileinfo_name_rect(&g_info, &x, &y, &w, &h)) uapp_logf_layout("properties: heading %d %d %d %d\n", x, y, w, h);
}

static void labels_draw(struct ugfx_surface *s, const struct uui_custom *c) {
    (void)c;
    // Clipped to the facts widget, or a slot partly scrolled away would
    // draw its labels over the button bar.
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, g_info.x, g_info.y, g_info.w, g_info.h);
    draw_slots(s);
    ugfx_clip_restore(s, &was);
}

// --- input -------------------------------------------------------------------

// One of its largest folders was clicked: its own Properties.
static void open_share(struct uapp *a, int k) {
    char sub[UFI_PATH];
    if (!k_path_join(g_fi.path, g_info.share[k].name, sub, sizeof sub) || uapp_spawn(a, "/bin/wm/apps/properties", sub) < 0)
        status("Could not open its Properties");
}

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    if (id == ID_INFO) {
        int k = uui_fileinfo_take_share(&g_info);
        if (uui_fileinfo_take_toggle(&g_info)) resize();
        if (uui_fileinfo_take_rename(&g_info)) name_start();
        if (k >= 0) open_share(a, k);
        uapp_redraw(a);
        return;
    }
    if (id >= ID_PERM && id < ID_PERM + 9) commit_perm();
    else if (id == ID_OPENS) commit_opens();
    uapp_redraw(a);
}

static void on_action(struct uapp *a, int code) {
    switch (code) {
    case ID_SUM: start_sum(); break;
    case ID_OPEN:
        if (uopen_spawn(g_fi.path) < 0) status("Nothing opens %s", g_fi.name);
        break;
    case ID_SHOW: {
        char *const argv[] = { "files", g_fi.dir[0] ? g_fi.dir : "/", 0 };
        if (sys_spawn_argv("/bin/wm/apps/files", argv) < 0) status("Could not start Files");
        break;
    }
    case ID_COPY:
        status(uclip_set_text(g_fi.path, (int)strlen(g_fi.path)) ? "Copied the path" : "The clipboard refused it");
        break;
    }
    uapp_redraw(a);
}

// The verdict, logged when it changes -- what a test reads.
static void log_verdict(void) {
    static int was = -9;
    int v = g_sum_hex[0] ? sum_verdict() : 0;
    if (v == was) return;
    was = v;
    ulogf("properties: row Compare=%s\n", v > 0 ? "match" : v < 0 ? "mismatch" : "none");
}

// How far a key moves the page; 0 for one that does not.
static int scroll_key(int key) {
    int page = g_info.h - line_h();
    return key == KEY_PAGE_DOWN ? page : key == KEY_PAGE_UP ? -page : key == KEY_ARROW_DOWN ? 3 * line_h()
         : key == KEY_ARROW_UP ? -3 * line_h() : key == KEY_END ? 1 << 20 : key == KEY_HOME ? -(1 << 20) : 0;
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    log_verdict();
    // The page scrolls by keys no control of it had a use for.
    int by = scroll_key(key);
    const void *on = g_focus.current >= 0 ? g_ring[g_focus.current].widget : 0;
    if (by && on != &g_opens && on != &g_name && on != &g_cmp) uui_fileinfo_scroll(&g_info, by);
    if (key == KEY_F2) name_start();             // as in the File Manager
    if (key == 27 && g_naming) g_naming = 0;     // Esc: the name as it was
    if ((key == '\n' || key == '\r') && g_focus.current >= 0 && g_ring[g_focus.current].widget == &g_name)
        commit_name();
    uapp_redraw(a);
}

// Focus leaving the name field commits it, as a rename in place does.
static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)buttons;
    if (g_naming && !uui_textbox_hit(&g_name, x, y))
        commit_name();
    uapp_redraw(a);
}

static int on_user(struct uapp *a, int a0, int a1) {
    (void)a; (void)a1;
    if (a0 != POST_THUMB) return 0;
    uthumb_posted();
    return 1;
}

static int wake(void *ctx) { (void)ctx; return uapp_post(g_app, POST_THUMB, 0); }

// A few milliseconds of the count a tick, so the window answers and a big folder is not minutes.
static void walk_slice(void) {
    unsigned long long until = sys_monotonic_ns() + 12000000ull;
    while (ufileinfo_walk(&g_fi, 1) && sys_monotonic_ns() < until) {}
}

static void log_walk(void) {
    ulogf("properties: walk done %s %d files %d dirs %llu bytes%s\n", g_fi.path, g_fi.files,
          g_fi.dirs, g_fi.bytes, g_fi.overflow ? " (INCOMPLETE)" : "");
    for (int i = 0; i < g_info.nshare; i++)
        ulogf("properties: space %s %llu\n", g_info.share[i].name, g_info.share[i].bytes);
    ulogf("properties: space - %llu\n", g_info.rest);
}

static int on_tick(struct uapp *a) {
    (void)a;
    int changed = 0;
    if (g_fi.walking) {
        walk_slice();
        rebuild();
        if (!g_fi.walking) {
            log_rows();
            log_walk();
        }
        changed = 1;
    }
    if (sum_step()) changed = 1;
    if (uthumb_tick()) changed = 1;
    // The picture arrives from the thumbnail worker: ask until it does.
    if (is_file() && g_fi.img_w && !g_preview) {
        int px = uui_fileinfo_preview_px(&g_info, win_w());
        g_preview = uthumb_get(g_fi.path, &g_fi.st.modified, (uint32_t)g_fi.st.size, px);
        if (g_preview) {
            g_info.preview = g_preview;   // its stage was reserved: no resize
            changed = 1;
        }
    }
    return changed;
}

static void on_open(struct uapp *a) {
    g_app = a;
    set_title();
    static const struct uthumb_config cfg = { .wake = wake, .log_prefix = "properties" };
    if (is_file() && g_fi.img_w) uthumb_init(&cfg);
    resize();
}

static void on_size(int *w, int *h) {
    rebuild();
    *w = win_w();
    *h = content_h();
}

// --- a volume or share: its own page -------------------------------------------
//
// A MOUNT POINT IS NOT A FOLDER HERE: given "/" or "/net/media" the
// window describes the volume -- what it is, where it comes from, how
// full and of what -- as Explorer's drive sheet does, rather than a folder's
// name and permissions. ONLY A DISK'S FOLDERS ARE COUNTED (g_fi, loaded for
// the walk alone): a share's would be read over the network.

enum { VID_INFO = 1, VID_OPEN, VID_ACT, VID_COPY };
static struct uvolinfo g_vol;
static struct uui_button g_vopen, g_vact, g_vcopy;
static struct uui_item g_vitems[] = {
    { .ops = &uui_fileinfo_ops, .widget = &g_info, .id = VID_INFO, .name = "info" },
    { .ops = &uui_button_ops,  .widget = &g_vopen, .id = VID_OPEN, .name = "open" },
    { .ops = &uui_button_ops,  .widget = &g_vact,  .id = VID_ACT,  .name = "action" },
    { .ops = &uui_button_ops,  .widget = &g_vcopy, .id = VID_COPY, .name = "copy" },
};
#define N_VITEMS ((int)(sizeof g_vitems / sizeof g_vitems[0]))
static struct uui_focusable g_vring[3];

static void vol_log(void) {
    struct uvolinfo_row r[UVOL_ROWS];
    int n = uvolinfo_rows(&g_vol, r, UVOL_ROWS);
    ulogf("properties: volume %s %s\n", g_vol.point, g_vol.remote ? "share" : "local");
    for (int i = 0; i < n; i++) ulogf("properties: row %s=%s\n", r[i].key, r[i].value);
    char b[96];
    uvolinfo_kind_text(&g_vol, 0, b, sizeof b);
    ulogf("properties: row Kind=%s\n", b);
    uvolinfo_space_text(&g_vol, b, sizeof b);
    if (b[0]) ulogf("properties: row Used=%s\n", b);
}

// The second button: Disconnect for a connected share, Open in Disks for
// a disk's volume; none for one in memory or a share not connected.
static void vol_action(void) {
    const char *label = g_vol.remote ? (g_vol.state == USERFS_ST_CONNECTED ? "Disconnect" : 0)
                      : g_vol.persistent ? "Open in Disks" : 0;
    g_vact.label = label ? label : "";
    g_vitems[2].hidden = !label;
    // The keys reach only what is shown.
    int n = 0;
    g_vring[n++] = (struct uui_focusable){ &g_vopen, &uui_button_ops };
    if (label) g_vring[n++] = (struct uui_focusable){ &g_vact, &uui_button_ops };
    g_vring[n++] = (struct uui_focusable){ &g_vcopy, &uui_button_ops };
    if (n != g_focus.count) uui_focus_init(&g_focus, g_vring, n);
}

static void vol_rebuild(void) { uui_fileinfo_set_volume(&g_info, &g_vol, g_fi.ok ? &g_fi : 0); }

static void vol_layout(int cw, int ch) {
    uui_fileinfo_set_geometry(&g_info, 0, 0, cw, ch - bar_h());
    int p = utheme_pad(), by = ch - bar_h() + p, bw, bh, x = p;
    uui_button_natural_size(&g_vopen, &bw, &bh);
    uui_button_set_geometry(&g_vopen, x, by, bw, ctl_h());
    x += bw + p / 2;
    uui_button_natural_size(&g_vact, &bw, &bh);
    uui_button_set_geometry(&g_vact, x, by, bw, ctl_h());
    uui_button_natural_size(&g_vcopy, &bw, &bh);
    uui_button_set_geometry(&g_vcopy, cw - p - bw, by, bw, ctl_h());
}

static void vol_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = d->surface;
    const struct utheme *t = utheme_current();
    vol_layout(s->w, s->h);
    int by = s->h - bar_h();
    ugfx_fill_rect(s, 0, by, s->w, bar_h(), t->chrome);
    ugfx_fill_rect(s, 0, by, s->w, 1, t->separator);
    const struct uui_button *last = g_vitems[2].hidden ? &g_vopen : &g_vact;
    int x0 = last->x + last->w + utheme_pad(), x1 = g_vcopy.x - utheme_pad();
    if (x1 > x0)
        ugfx_draw_string_elided(s, x0, by + (bar_h() - ugfx_char_h()) / 2, x1 - x0, g_status,
                                uui_state_bg(t->text, UUI_STATE_DISABLED), t->chrome);
    uapp_log_layout(a, "properties");
    log_space_layout();
}

static void vol_on_widget(struct uapp *a, int id, int reason) {
    (void)id; (void)reason;
    int k = uui_fileinfo_take_share(&g_info);
    if (k >= 0) open_share(a, k);
    uapp_redraw(a);
}

static void vol_on_action(struct uapp *a, int code) {
    char addr[96];
    if (code == VID_OPEN) {
        char *const argv[] = { "files", g_vol.point, 0 };
        if (sys_spawn_argv("/bin/wm/apps/files", argv) < 0) status("Could not start Files");
    } else if (code == VID_ACT && g_vol.remote) {
        int rc = uvolinfo_disconnect(g_vol.point);
        if (rc < 0) status("Could not disconnect: %s", strerror(-rc));
        else status("Disconnected from %s", g_vol.server);
        ulogf("properties: disconnect %s rc %d\n", g_vol.point, rc);
    } else if (code == VID_ACT) {
        char *const argv[] = { "disks", g_vol.point, 0 };
        if (sys_spawn_argv("/bin/wm/apps/disks", argv) < 0) status("Could not start Disks");
    } else if (code == VID_COPY) {
        uvolinfo_address(&g_vol, addr, sizeof addr);
        status(uclip_set_text(addr, (int)strlen(addr)) ? "Copied %s" : "The clipboard refused %s", addr);
    }
    uapp_redraw(a);
}

static void vol_on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    int by = scroll_key(key);
    if (!by) return;
    uui_fileinfo_scroll(&g_info, by);
    uapp_redraw(a);
}

// A share's state and every volume's free space move on their own:
// re-read once a second, and redraw (and log) only when a fact changed.
static int vol_on_tick(struct uapp *a) {
    (void)a;
    static int n;
    int was_h = content_h(), counted = g_fi.walking, changed = 0;
    if (counted) walk_slice();
    struct uvolinfo now;
    if (++n % 10 == 0 && uvolinfo_load(g_vol.point, &now) && memcmp(&now, &g_vol, sizeof now)) {
        g_vol = now;
        vol_action();
        changed = 1;
    }
    if (!changed && !counted) return 0;
    vol_rebuild();
    if (changed) vol_log();
    if (counted && !g_fi.walking) log_walk();
    if (content_h() != was_h) resize();
    return 1;
}

static void vol_on_open(struct uapp *a) {
    g_app = a;
    resize();
}

static void vol_on_size(int *w, int *h) {
    *w = win_w();
    vol_rebuild();
    *h = content_h();
}

static int vol_main(void) {
    snprintf(g_title, sizeof g_title, "%s%s%s Properties", g_vol.label,
             g_vol.remote && g_vol.server[0] ? " on " : "", g_vol.remote ? g_vol.server : "");
    uui_fileinfo_init(&g_info);
    if (g_vol.persistent && !g_vol.remote && !g_vol.image && ufileinfo_load(&g_fi, g_vol.point, UFI_WALK))
        ufileinfo_walk(&g_fi, 1);                // its own folders known: the window opens at its height
    vol_rebuild();
    uui_button_init(&g_vopen, 0, 0, 0, 0, "Open", UUI_ROLE(accent), UUI_ROLE(accent_text), VID_OPEN);
    uui_button_init(&g_vact, 0, 0, 0, 0, "", UUI_ROLE(control_bg), UUI_ROLE(text), VID_ACT);
    uui_button_init(&g_vcopy, 0, 0, 0, 0, g_vol.remote ? "Copy address" : "Copy path",
                    UUI_ROLE(control_bg), UUI_ROLE(text), VID_COPY);
    g_vact.outlined = g_vcopy.outlined = 1;
    vol_action();
    vol_log();
    struct uapp_desc desc = {
        .title        = g_title,
        .app_id       = "properties",
        .widgets      = g_vitems,
        .widget_count = N_VITEMS,
        .focus        = &g_focus,
        .tick_ms      = 100,
        .on_size      = vol_on_size,
        .on_open      = vol_on_open,
        .on_draw      = vol_draw,
        .on_widget    = vol_on_widget,
        .on_key       = vol_on_key,
        .on_action    = vol_on_action,
        .on_tick      = vol_on_tick,
    };
    return uapp_run(&desc);
}

int main(int argc, char **argv) {
    if (argc < 2 || !argv[1][0]) {
        ulog("properties: no path given\n");
        return 1;
    }
    if (uvolinfo_load(argv[1], &g_vol)) return vol_main();
    ufileinfo_load(&g_fi, argv[1], UFI_HEADERS | UFI_WALK | UFI_OPENS | UFI_DETAILS);
    if (g_fi.walking) ufileinfo_walk(&g_fi, 1);  // its own folders known: the window opens at its height
    load_owner();
    snprintf(g_title, sizeof g_title, "%s Properties", g_fi.name);

    uui_fileinfo_init(&g_info);
    g_info.renames = g_fi.ok;
    g_labels.draw = labels_draw;
    uui_textbox_init(&g_name, g_fi.name);
    uui_textbox_init(&g_cmp, "");
    g_cmp.placeholder = "Paste a SHA-256 to compare";
    uui_dropdown_init(&g_opens, 0, 0, 0, 0, g_app_names, 0);
    static const char *const labels[3] = { "Read", "Write", "Run" };
    for (int i = 0; i < 9; i++)
        uui_checkbox_init(&g_perm[i], 0, 0, 0, i % 3 == 2 && g_fi.st.is_dir ? "Enter" : labels[i % 3], UUI_ROLE(card_bg), UUI_COLOR_UNSET);
    for (int i = 0; i < 9; i++) g_perm[i].accent = 1;
    uui_button_init(&g_sum, 0, 0, 0, 0, "Compute", UUI_ROLE(control_bg), UUI_ROLE(text), ID_SUM);
    uui_button_init(&g_open, 0, 0, 0, 0, "Open", UUI_ROLE(accent), UUI_ROLE(accent_text), ID_OPEN);
    uui_button_init(&g_show, 0, 0, 0, 0, "Show in Files", UUI_ROLE(control_bg), UUI_ROLE(text), ID_SHOW);
    uui_button_init(&g_copy, 0, 0, 0, 0, "Copy path", UUI_ROLE(control_bg), UUI_ROLE(text), ID_COPY);
    g_sum.outlined = g_show.outlined = g_copy.outlined = 1;
    sync_controls();
    rebuild();
    uui_focus_init(&g_focus, g_ring, 0);
    log_rows();

    struct uapp_desc desc = {
        .title        = g_title,
        // NOT single-instance: see the header. Named all the same, so the
        // taskbar groups them and the title bar finds the icon.
        .app_id       = "properties",
        .widgets      = g_items,
        .widget_count = N_ITEMS,
        .focus        = &g_focus,
        .tick_ms      = 100,
        .on_size      = on_size,
        .on_open      = on_open,
        .on_draw      = on_draw,
        .on_widget    = on_widget,
        .on_action    = on_action,
        .on_key       = on_key,
        .on_press     = on_press,
        .on_user      = on_user,
        .on_tick      = on_tick,
    };
    return uapp_run(&desc);
}
