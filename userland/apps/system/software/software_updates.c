// software_updates.c -- Software's Updates page: pull a new build from an
// update server, with the progress on screen (software_internal.h).
//
// A PAGE over userland/common/upd.c, the engine /bin/update also runs; the
// design, and why a library update waits for a restart, is
// docs/design/update-design.md. KDE Discover's and GNOME Software's shape
// (the C mockup, 2026-12-18): a card at the top saying what the server has
// and the one thing to do about it, What's new as rows under it, and the
// server, channel and Verify all files as links at the bottom. The files
// and the engine's log are behind Files..., a dialog with two tabs.
//
// THE CHANNEL is the server's own list (upd_resolve()): the links name the
// one in use, and its Change opens the list. A channel BEHIND this machine
// is never installed silently: choosing one asks to go back or to wait,
// and a check of one that is behind says it is waiting (V_WAITING).
//
// THE SERVER's Change is a dialog with the address, the recent ones, and
// Test, which asks the address for its channel list WITHOUT changing a
// setting -- Ubuntu's "Select Best Server" shape -- so a typo is found
// before Use.
//
// A NEWER BOOT LOADER is an info bar above the card, with its own Update
// boot loader...: an update never rewrites GRUB's core, and doing so
// silently would make the one write that decides whether the machine
// boots a side effect (base/ubootrefresh.h). It asks first.
//
// PROGRAMS STILL ON THE OLD VERSION after an update installed live are a
// section under the card, each with its own Restart (software_stale.c).
// An update that waits for a restart restarts the PROGRAMS, not the
// machine, unless it installed a kernel or replaces a loaded module:
// Restart now runs the Leave page, which asks every app to close, then a
// soft restart.
//
// THREADS: a check or an install runs on a worker, which owns the plan
// while it runs and talks to this thread ONLY through uapp_post() and the
// log queue below. Everything drawn is touched here.
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "software_internal.h"
#include "software_stale.h"
#include "keyboard.h"
#include "rt/sys.h"
#include "base/human.h"
#include "base/uinitctl.h"
#include "base/ubootrefresh.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "common/upd.h"
#include "ui/uapp.h"
#include "ui/uleave.h"
#include "ui/utheme.h"
#include "ui/uui.h"
#include "ui/uui_choicelist.h"
#include "ui/uui_dialog.h"
#include "ui/uui_herocard.h"
#include "ui/uui_infobar.h"
#include "ui/uui_label.h"
#include "ui/uui_link.h"
#include "ui/uui_notelist.h"
#include "ui/uui_scrollview.h"
#include "ui/uui_table.h"
#include "ui/uui_tabs.h"
#include "ui/uui_textbox.h"
#include "ui/uui_textview.h"

enum { EV_LOG = UPD_PAGE_BASE, EV_PROGRESS, EV_DONE };
enum { JOB_NONE, JOB_CHECK, JOB_APPLY, JOB_TEST, JOB_BOOT };
enum {
    ID_FILES = UPD_ID_FILES, ID_MAIN = UPD_ID_MAIN, ID_NOTES = UPD_ID_NOTES, ID_STALE = UPD_ID_STALE,
    ID_BOOTBAR = UPD_ID_BOOTBAR, ID_SERVER_LINK = UPD_ID_SERVER_LINK, ID_CHANNEL_LINK = UPD_ID_CHANNEL_LINK,
    ID_VERIFY_LINK = UPD_ID_VERIFY_LINK, ID_DIALOG = UPD_ID_DIALOG, ID_CHOICES = UPD_ID_CHOICES,
    ID_SERVERS = UPD_ID_SERVERS, ID_SERVER_EDIT = UPD_ID_SERVER_EDIT, ID_TEST = UPD_ID_TEST,
    ID_TABLE = UPD_ID_TABLE, ID_LOGVIEW = UPD_ID_LOGVIEW, ID_TABS = UPD_ID_TABS,
};
// What the dialogs answer.
enum { DLG_CANCEL = 1, DLG_USE, DLG_WAIT, DLG_BACK, DLG_BOOT, DLG_CLOSE };

// What the page is showing, which decides the card and its buttons.
enum view {
    V_CHECKING, V_AVAILABLE, V_UPTODATE, V_INSTALLING, V_INSTALLED, V_RESTART, V_BLOCKED,
    V_FAILED, V_CANCELLED,
    V_WAITING,   // the channel's build is older than this machine's; nothing is offered
};

// ---- state shared with the worker -------------------------------------------

static struct upd_plan g_plan;
static char g_server[UPD_URL_MAX];
static struct upd_channels g_chs;   // the server's list; chosen -1 for a server without one
static char g_url[UPD_URL_MAX + 32]; // the channel's own address, what was checked
static char g_want[24];             // a channel to check before the setting is changed, or ""
static int g_go_back;               // installing a build older than this machine's was agreed
static int g_job;                   // JOB_*, set here, cleared here on EV_DONE
static int g_verify_next;           // the next JOB_CHECK reads every file (Verify all files)
static int g_verify_job;            // ...and the one running does: the worker reads it
static volatile int g_cancel;
static int g_job_rc;
// Test's question and answer (JOB_TEST): the address as typed, and what it said.
static char g_test_url[UPD_URL_MAX];
static struct upd_channels g_test_chs;
static char g_test_err[200];
static int g_test_rc;
static unsigned long long g_test_ns;
static int g_check_after_test;      // Use was pressed while Test was out

// Log lines cross threads through this queue; EV_LOG says "drain it".
#define LOGQ 64
static char g_logq[LOGQ][200];
static int g_logq_n;
static pthread_mutex_t g_logq_lock = PTHREAD_MUTEX_INITIALIZER;

static struct uapp *g_app;
static unsigned long long g_last_post_ns;
static unsigned long long g_apply_start_ns;
static char g_checked_at[8];        // "11:30": when the last check ended

// ---- the page ----------------------------------------------------------------

static enum view g_view = V_CHECKING;
static int g_shown;
static char g_title_text[96], g_detail_text[240];
static struct uui_herocard g_hero;
static char g_main_label[48];
// The boot loader's bar: what is offered, and what the last write did.
static struct uui_infobar g_boot_bar;
static char g_boot_text[200];
static struct ubootrefresh_plan g_boot_plan;   // the worker reads it during JOB_BOOT
static int g_boot_rc;                          // JOB_BOOT's answer
static int g_boot_done;                        // 1 written, -1 failed or refused, 0 neither yet
// Still running the old version.
static struct uui_label g_stale_head;
static char g_stale_head_text[64];
// What's new.
static struct uui_label g_notes_head, g_notes_since, g_notes_empty;
static char g_since_text[96];
static const char *g_empty_text = "";
static struct uui_notelist g_notes;
static struct uui_note *g_note_rows;
static int g_note_rows_cap;
// The links: Server <url> . Change   Channel <name> . Change   Verify all files
static struct uui_label g_server_key, g_server_val, g_chan_key, g_chan_val;
static char g_server_val_text[UPD_URL_MAX + 4], g_chan_text[48];
static struct uui_link g_server_link, g_chan_link, g_verify_link;

static struct uui_item g_since_items[] = {
    { .ops = &uui_label_ops, .widget = &g_notes_head, .name = "noteshead" },
    { .ops = &uui_label_ops, .widget = &g_notes_since, .name = "notessince", .flags = UUI_FILL_W },
};
static struct uui_layout g_since_row = {
    .dir = UUI_ROW, .items = g_since_items, .count = 2,
};
static struct uui_item g_link_items[] = {
    { .ops = &uui_label_ops, .widget = &g_server_key, .name = "serverkey" },
    { .ops = &uui_label_ops, .widget = &g_server_val, .name = "server" },
    { .ops = &uui_link_ops,  .widget = &g_server_link, .id = ID_SERVER_LINK, .name = "changeserver" },
    { .ops = &uui_label_ops, .widget = &g_chan_key, .name = "channelkey" },
    { .ops = &uui_label_ops, .widget = &g_chan_val, .name = "channel" },
    { .ops = &uui_link_ops,  .widget = &g_chan_link, .id = ID_CHANNEL_LINK, .name = "changechannel" },
    { .ops = &uui_link_ops,  .widget = &g_verify_link, .id = ID_VERIFY_LINK, .name = "verify" },
};
static struct uui_layout g_link_row = {
    .dir = UUI_ROW, .items = g_link_items, .count = sizeof g_link_items / sizeof g_link_items[0],
};
enum { P_BOOT, P_HERO, P_STALE_HEAD, P_STALE, P_NOTES_HEAD, P_NOTES_EMPTY, P_NOTES, P_LINKS };
static struct uui_item g_page_items[] = {
    [P_BOOT]        = { .ops = &uui_infobar_ops, .widget = &g_boot_bar, .id = ID_BOOTBAR, .name = "bootbar",
                        .flags = UUI_FILL_W, .hidden = 1 },
    [P_HERO]        = { .ops = &uui_herocard_ops, .widget = &g_hero, .name = "hero", .flags = UUI_FILL_W },
    [P_STALE_HEAD]  = { .ops = &uui_label_ops, .widget = &g_stale_head, .name = "stalehead", .hidden = 1 },
    [P_STALE]       = { .ops = &uui_actionlist_ops, .widget = &g_stale_list, .id = ID_STALE, .name = "stale",
                        .flags = UUI_FILL_W, .hidden = 1 },
    [P_NOTES_HEAD]  = { .ops = &uui_layout_ops, .widget = &g_since_row, .flags = UUI_FILL_W },
    [P_NOTES_EMPTY] = { .ops = &uui_label_ops, .widget = &g_notes_empty, .name = "notesempty" },
    [P_NOTES]       = { .ops = &uui_notelist_ops, .widget = &g_notes, .id = ID_NOTES, .name = "notes",
                        .flags = UUI_FILL_W, .hidden = 1 },
    [P_LINKS]       = { .ops = &uui_layout_ops, .widget = &g_link_row },
};
static struct uui_layout g_page = {
    .dir = UUI_COLUMN, .items = g_page_items, .count = sizeof g_page_items / sizeof g_page_items[0],
};
struct uui_scrollview upd_page_view;

// ---- the dialogs: Files..., the server, the channels, the boot loader ---------

struct uui_dialog upd_dialog;
static char g_dlg_line[3][160];
static const char *g_dlg_rows[3] = { g_dlg_line[0], g_dlg_line[1], g_dlg_line[2] };
static int g_back_to = -1;          // the channel the going-back question is about
static int g_log_dialog;            // report the open dialog's rects after the next frame

// Files...: the files this update changes, and the engine's log, as tabs.
static struct uui_table g_table;
static struct uui_textview g_log;
static char g_log_buf[32768];
static int *g_rows;                 // plan index per table row, grown to the plan
static int g_row_count, g_row_cap;
static char g_files_label[24] = "Files";
static struct uui_tab g_tab_list[2] = { { .label = g_files_label }, { .label = "Log" } };
static struct uui_tabs g_tabs;
static struct uui_item g_files_items[] = {
    { .ops = &uui_tabs_ops,     .widget = &g_tabs, .id = ID_TABS, .name = "filetabs", .flags = UUI_FILL_W },
    { .ops = &uui_table_ops,    .widget = &g_table, .id = ID_TABLE, .name = "files",
      .flags = UUI_FILL_W | UUI_FILL_H },
    { .ops = &uui_textview_ops, .widget = &g_log, .id = ID_LOGVIEW, .name = "log",
      .flags = UUI_FILL_W | UUI_FILL_H, .hidden = 1 },
};
static struct uui_layout g_files_col = {
    .dir = UUI_COLUMN, .gap = 1, .items = g_files_items, .count = 3,
};
static struct uui_item g_files_item = { .ops = &uui_layout_ops, .widget = &g_files_col, .name = "filesbody" };
static const struct uui_table_column COLS[] = {
    { "File", 0, UUI_TALIGN_LEFT },
    { "Size", 8, UUI_TALIGN_RIGHT },
    { "Status", 12, UUI_TALIGN_LEFT },
};

// The channel list: one row per channel the server lists, grown with g_chs.
struct choice_row { int ch; char tags[24], val[64]; const char *badge; };
static struct uui_choicelist g_choices;
static struct uui_choice *g_choice;
static struct choice_row *g_choice_row;
static int g_choice_cap, g_choice_row_cap;
static struct uui_item g_choices_item = { .ops = &uui_choicelist_ops, .widget = &g_choices,
                                          .id = ID_CHOICES, .name = "channels" };

// The server dialog's body: the address and Test, the recent ones, and what Test found.
static struct uui_textbox g_edit;
static struct uui_button g_test;
static struct uui_label g_addr_key, g_recent_key, g_test_line, g_test_line2;
static char g_test_text[200], g_test_text2[160];
static struct uui_choicelist g_servers;
static struct uui_choice g_server_rows[UPD_RECENT_MAX + 1];
static char g_recent_urls[UPD_RECENT_MAX + 1][UPD_URL_MAX];
static struct uui_item g_addr_items[] = {
    // FILL_H: the field takes the row's height, the Test button's.
    { .ops = &uui_textbox_ops, .widget = &g_edit, .id = ID_SERVER_EDIT, .name = "serveredit",
      .flags = UUI_FILL_W | UUI_FILL_H },
    { .ops = &uui_button_ops,  .widget = &g_test, .id = ID_TEST, .name = "test" },
};
static struct uui_layout g_addr_row = {
    .dir = UUI_ROW, .items = g_addr_items, .count = sizeof g_addr_items / sizeof g_addr_items[0],
};
static struct uui_item g_srv_items[] = {
    { .ops = &uui_label_ops,      .widget = &g_addr_key },
    { .ops = &uui_layout_ops,     .widget = &g_addr_row, .flags = UUI_FILL_W },
    { .ops = &uui_label_ops,      .widget = &g_recent_key },
    { .ops = &uui_choicelist_ops, .widget = &g_servers, .id = ID_SERVERS, .name = "servers",
      .flags = UUI_FILL_W },
    { .ops = &uui_label_ops,      .widget = &g_test_line, .name = "testresult", .flags = UUI_FILL_W },
    { .ops = &uui_label_ops,      .widget = &g_test_line2, .name = "testdetail", .flags = UUI_FILL_W },
};
static struct uui_layout g_srv_col = {
    .dir = UUI_COLUMN, .gap = 4, .items = g_srv_items, .count = sizeof g_srv_items / sizeof g_srv_items[0],
};
static struct uui_item g_srv_item = { .ops = &uui_layout_ops, .widget = &g_srv_col, .name = "serverbody" };

static void refresh(struct uapp *a);
static void show_notes(void);

// ---- the worker ------------------------------------------------------------

static void w_log(void *ctx, const char *line) {
    (void)ctx;
    pthread_mutex_lock(&g_logq_lock);
    if (g_logq_n < LOGQ) snprintf(g_logq[g_logq_n++], sizeof g_logq[0], "%s", line);
    pthread_mutex_unlock(&g_logq_lock);
    uapp_post(g_app, EV_LOG, 0);
}

// Throttled: a download calls this every 32 KiB, and ten repaints a
// second is all a person can see.
static void w_progress(void *ctx, const struct upd_plan *p, int idx) {
    (void)ctx;
    unsigned long long now = sys_monotonic_ns();
    int milestone = idx >= 0 && p->files[idx].status != UPD_FETCHING;
    if (!milestone && now - g_last_post_ns < 100000000ULL) return;
    g_last_post_ns = now;
    uapp_post(g_app, EV_PROGRESS, idx);
}

static int w_cancelled(void *ctx) { (void)ctx; return g_cancel; }

static const struct upd_hooks HOOKS = {
    .log = w_log, .progress = w_progress, .cancelled = w_cancelled,
};

static void *worker(void *arg) {
    int job = (int)(long)arg;
    if (job == JOB_TEST) {
        unsigned long long t0 = sys_monotonic_ns();
        g_test_err[0] = 0;
        g_test_rc = upd_channels_fetch(g_test_url, &g_test_chs, g_test_err, sizeof g_test_err);
        g_test_ns = sys_monotonic_ns() - t0;
    } else if (job == JOB_BOOT) {
        w_log(0, "Updating the boot loader");
        g_boot_rc = ubootrefresh_run(&g_boot_plan, w_log, 0);
    } else if (job == JOB_CHECK) {
        upd_plan_free(&g_plan);
        char err[200] = "";
        if (upd_resolve(g_server, g_want[0] ? g_want : NULL, g_url, sizeof g_url, &g_chs,
                        err, sizeof err) != 0) {
            memset(&g_plan, 0, sizeof g_plan);
            snprintf(g_plan.error, sizeof g_plan.error, "%s", err);
            w_log(0, err);
            g_job_rc = -1;
        } else {
            g_job_rc = upd_check_flags(g_url, &g_plan, &HOOKS, g_verify_job ? UPD_CHECK_VERIFY : 0);
        }
    } else {
        g_job_rc = upd_apply(&g_plan, &HOOKS);
    }
    uapp_post(g_app, EV_DONE, job);
    return 0;
}

static void start_job(struct uapp *a, int job) {
    if (g_job != JOB_NONE) return;
    g_job = job;
    g_cancel = 0;
    if (job != JOB_BOOT) g_view = job == JOB_CHECK ? V_CHECKING : V_INSTALLING;
    if (job == JOB_APPLY) g_apply_start_ns = sys_monotonic_ns();
    if (job == JOB_CHECK) {
        g_verify_job = g_verify_next;
        g_verify_next = 0;
        g_row_count = 0;
        uui_table_set_rows(&g_table, 0);
        show_notes();   // the worker frees the plan the rows were copied from
    }
    if (uapp_thread_start(a, NULL, worker, (void *)(long)job) != 0)
        worker((void *)(long)job);   // no thread: the window freezes for it, but it still works
    ulogf("updates: %s started\n", job == JOB_CHECK ? (g_verify_job ? "verify" : "check")
                                   : job == JOB_BOOT ? "boot loader" : job == JOB_TEST ? "test" : "install");
    refresh(a);
}

// ---- the boot loader ----------------------------------------------------------

// The bar from the records (base/ubootrefresh.h), after anything that may
// have changed them. A write's result stays up until the window closes.
static void boot_offer(void) {
    if (g_boot_done == 1) return;
    struct ubootrefresh_offer o;
    ubootrefresh_offer(&o);
    char what[sizeof g_boot_text - 64];
    ubootrefresh_offer_detail(&o, what, sizeof what);
    // A failure stays up, saying so, whatever the records say now.
    g_page_items[P_BOOT].hidden = !(g_boot_done < 0 || o.kind != UBOOTREFRESH_SAME);
    g_boot_bar.error = g_boot_done < 0;
    // Pending: the update waiting for the restart brings it, and nothing
    // can be written before then -- said, with no button.
    g_boot_bar.action.label = o.pending && g_boot_done >= 0 ? 0 : "Update boot loader...";
    const char *kind = o.kind == UBOOTREFRESH_NEWER ? "newer" : "different";
    if (g_boot_done < 0) {
        // g_boot_text already says why (job_done(), open_boot_dialog())
    } else if (o.kind == UBOOTREFRESH_UNKNOWN) {
        snprintf(g_boot_text, sizeof g_boot_text,
                 "This disk's boot loader may be out of date: nothing records what it carries");
    } else if (o.pending) {
        snprintf(g_boot_text, sizeof g_boot_text, "A %s boot loader comes with this update%s%s%s: "
                 "restart, then update it here", kind, what[0] ? " (" : "", what, what[0] ? ")" : "");
    } else if (o.kind != UBOOTREFRESH_SAME) {
        snprintf(g_boot_text, sizeof g_boot_text, "A %s boot loader is available%s%s", kind,
                 what[0] ? ": " : "", what);
    }
    ulogf("updates: boot loader offer %s%s '%s' (%s -> %s)\n",
          o.kind == UBOOTREFRESH_NEWER ? "newer" : o.kind == UBOOTREFRESH_DIFFERENT ? "different"
          : o.kind == UBOOTREFRESH_UNKNOWN ? "unknown" : "same", o.pending ? " pending" : "",
          what, o.installed ? o.installed : "-", o.version ? o.version : "-");
    ubootrefresh_offer_free(&o);
}

static void open_dialog(struct uapp *a, const char *title, const char *const *rows, int nrows,
                        const struct uui_dialog_button *b, int n, int dflt) {
    uui_dialog_set_bounds(&upd_dialog, 0, 0, uapp_width(a), uapp_height(a));
    uui_dialog_open(&upd_dialog, title, rows, nrows, b, n, dflt, b[0].code == DLG_CLOSE ? DLG_CLOSE : DLG_CANCEL);
    // Placed by the next frame; a test reads its rows and buttons after it.
    g_log_dialog = 1;
    uapp_redraw(a);
}

// What a refresh writes, asked once: `install --bootloader`'s dry run.
static char g_boot_line[UUI_DIALOG_ROWS][200];
static const char *g_boot_rows[UUI_DIALOG_ROWS];

static void open_boot_dialog(struct uapp *a) {
    if (g_job != JOB_NONE) return;
    const char *no = ubootrefresh_plan(&g_boot_plan);
    if (no) {
        ulogf("updates: boot loader refused: %s\n", no);
        g_boot_done = -1;
        snprintf(g_boot_text, sizeof g_boot_text, "The boot loader cannot be updated: %s", no);
        boot_offer();
        refresh(a);
        return;
    }
    const struct ubootrefresh_plan *p = &g_boot_plan;
    int n = 0;
    snprintf(g_boot_line[n++], sizeof g_boot_line[0], "GRUB is rewritten in place (%s layout):",
             p->mbr ? "MBR" : "GPT");
    snprintf(g_boot_line[n++], sizeof g_boot_line[0],
             "Boot sector: LBA 0, keeping this disk's partition table");
    snprintf(g_boot_line[n++], sizeof g_boot_line[0], "Core image: %s", p->core);
    if (p->has_efi)
        snprintf(g_boot_line[n++], sizeof g_boot_line[0], "UEFI loader: /boot/EFI/BOOT/BOOTX64.EFI");
    else if (p->efi_kept_off)
        snprintf(g_boot_line[n++], sizeof g_boot_line[0], "UEFI loader: none added, this disk boots BIOS/CSM");
    if (p->cfg_missing > 0)
        snprintf(g_boot_line[n++], sizeof g_boot_line[0], "grub.cfg: bootpart= added to %d entr%s",
                 p->cfg_missing, p->cfg_missing == 1 ? "y" : "ies");
    else if (p->cfg_missing < 0)
        snprintf(g_boot_line[n++], sizeof g_boot_line[0], "grub.cfg: cannot be read, left as it is");
    struct ubootrefresh_offer o;
    ubootrefresh_offer(&o);
    char what[sizeof g_boot_line[0] - 16];
    ubootrefresh_offer_detail(&o, what, sizeof what);
    if (what[0]) snprintf(g_boot_line[n++], sizeof g_boot_line[0], "This one %s", what);
    else if (o.kind == UBOOTREFRESH_UNKNOWN)
        snprintf(g_boot_line[n++], sizeof g_boot_line[0], "Nothing records what this disk's GRUB carries");
    ubootrefresh_offer_free(&o);
    for (int i = 0; i < n; i++) g_boot_rows[i] = g_boot_line[i];
    static const struct uui_dialog_button b[] = {
        { "Cancel", DLG_CANCEL, 0 }, { "Update boot loader", DLG_BOOT, UUI_DLG_PRIMARY },
    };
    static char title[64];
    snprintf(title, sizeof title, "Update the boot loader on %s?", p->disk);
    open_dialog(a, title, g_boot_rows, n, b, 2, 1);
    uui_dialog_set_note(&upd_dialog, "Partitions and files are untouched. The core image is read back "
                        "before the boot sector is written, so a failed write leaves the boot "
                        "loader this disk has now.");
    ulogf("updates: boot loader dialog, %d rows\n", n);
}

// ---- Files... ------------------------------------------------------------------

static const char *status_word(const struct upd_file *f) {
    static char pct[16];
    switch (f->status) {
    case UPD_FETCHING:
        snprintf(pct, sizeof pct, "%d%%", f->size ? (int)(f->got * 100 / f->size) : 100);
        return pct;
    case UPD_STAGED:    return "Downloaded";
    case UPD_INSTALLED: return "Installed";
    case UPD_AT_BOOT:   return "At restart";
    case UPD_REMOVED:   return "Removed";
    case UPD_FAILED:    return g_view == V_CANCELLED ? "Stopped" : "Failed";
    default:            return f->change == UPD_NEW ? "New"
                             : f->change == UPD_REMOVE ? "To remove" : "Queued";
    }
}

static void cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    out[0] = '\0';
    if (row < 0 || row >= g_row_count) return;
    const struct upd_file *f = &g_plan.files[g_rows[row]];
    if (col == 0) snprintf(out, (size_t)cap, "%s", f->path);
    else if (col == 1 && f->change != UPD_REMOVE) human_size(out, (unsigned long)cap, f->size);
    else snprintf(out, (size_t)cap, "%s", status_word(f));
}

// The row being fetched is tinted, so the eye finds it in a long list.
static uint32_t tint(void *ctx, int row) {
    (void)ctx;
    if (row < 0 || row >= g_row_count) return 0;
    return g_plan.files[g_rows[row]].status == UPD_FETCHING ? UTHEME_ACCENT_SOFT : 0;
}

static void collect_rows(void) {
    g_row_count = 0;
    if (g_plan.count > g_row_cap) {
        int *g = realloc(g_rows, sizeof *g_rows * (size_t)g_plan.count);
        if (g) { g_rows = g; g_row_cap = g_plan.count; }
    }
    for (int i = 0; i < g_plan.count && g_row_count < g_row_cap; i++) {
        int c = g_plan.files[i].change;
        if (c == UPD_CHANGED || c == UPD_NEW || c == UPD_REMOVE) g_rows[g_row_count++] = i;
    }
    uui_table_set_rows(&g_table, g_row_count);
    if (g_row_count) snprintf(g_files_label, sizeof g_files_label, "Files (%d)", g_row_count);
    else snprintf(g_files_label, sizeof g_files_label, "Files");
}

static void files_tab(int log) {
    g_files_items[1].hidden = log;
    g_files_items[2].hidden = !log;
    uui_tabs_select(&g_tabs, log);
}

static void tab_selected(void *ctx, int index) {
    files_tab(index == 1);
    if (ctx) uapp_redraw(ctx);
}

static void open_files(struct uapp *a) {
    static const struct uui_dialog_button b[] = { { "Close", DLG_CLOSE, UUI_DLG_PRIMARY } };
    static char title[64];
    snprintf(title, sizeof title, "%s", g_row_count ? "Files in this update" : "Files and log");
    files_tab(g_row_count == 0 && g_job == JOB_NONE ? 1 : 0);
    open_dialog(a, title, 0, 0, b, 1, 0);
    int bw = ugfx_char_w() * 84, bh = ugfx_char_h() * 18;
    uui_dialog_set_body(&upd_dialog, &g_files_item, bw, bh);
    upd_dialog.body_full = 1;
    struct uui_item *tabs[] = { &g_files_items[1] };
    uui_dialog_set_tabs(&upd_dialog, tabs, 1);
    ulogf("updates: files dialog, %d rows\n", g_row_count);
}

// ---- presenting --------------------------------------------------------------

// What's new as rows, copied from the plan: the worker frees the plan at
// the next check.
static void show_notes(void) {
    int n = g_job == JOB_CHECK ? 0 : g_plan.note_count;
    if (n && !UGROW(g_note_rows, g_note_rows_cap, n)) n = 0;
    for (int i = 0; i < n; i++) {
        const struct upd_note *u = &g_plan.note[i];
        static const int KIND[] = { UUI_NOTE_NEW, UUI_NOTE_IMPROVED, UUI_NOTE_FIXED, UUI_NOTE_HIDDEN };
        g_note_rows[i] = (struct uui_note){ KIND[u->kind & 3], u->area, u->text };
    }
    uui_notelist_set(&g_notes, g_note_rows, n);
    if (g_job == JOB_CHECK) g_empty_text = "Checking for release notes...";
    else if (!n && g_plan.notes_since) g_empty_text = "Nothing new since this machine's build.";
    else if (!n && g_view == V_FAILED) g_empty_text = "";
    else if (!n) g_empty_text = "This server publishes no release notes.";
    else g_empty_text = "";
    uui_label_set_text(&g_notes_empty, g_empty_text);
    g_page_items[P_NOTES].hidden = n == 0;
    g_page_items[P_NOTES_EMPTY].hidden = !g_empty_text[0];
    char mv[48], mb[48];
    upd_machine_build(mv, sizeof mv, mb, sizeof mb);
    if (!n) g_since_text[0] = '\0';
    else if (!g_plan.notes_since)
        snprintf(g_since_text, sizeof g_since_text, "recent changes; this build is not in the server's list");
    else if (mb[0]) snprintf(g_since_text, sizeof g_since_text, "since this machine's build of %s", mb);
    else snprintf(g_since_text, sizeof g_since_text, "since this machine's build");
    uui_label_set_text(&g_notes_since, g_since_text);
}

static void set_main(const char *label, int enabled, int primary) {
    struct uui_button *b = &g_hero.button[1];
    b->label = label;
    b->disabled = !enabled;
    b->bg = primary ? UUI_ROLE(accent) : UUI_COLOR_UNSET;
    b->fg = primary ? UUI_ROLE(accent_text) : UUI_ROLE(text);
    b->outlined = !primary;
}

// "SaunaOS 0.7.0-dev (077aae32c)": the build the server has.
static void build_name(char *out, size_t cap) {
    if (g_plan.version[0] && g_plan.commit[0])
        snprintf(out, cap, "SaunaOS %s (%s)", g_plan.version, g_plan.commit);
    else if (g_plan.version[0]) snprintf(out, cap, "SaunaOS %s", g_plan.version);
    else snprintf(out, cap, "SaunaOS");
}

static void refresh(struct uapp *a) {
    char total[16], done[16], name[80], chan[40] = "", mine[24], removals[48] = "";
    human_size(total, sizeof total, g_plan.bytes);
    human_size(done, sizeof done, g_plan.done_bytes);
    build_name(name, sizeof name);
    upd_machine_commit(mine, sizeof mine);
    if (g_chs.chosen >= 0) snprintf(chan, sizeof chan, " \xc2\xb7 %s channel", g_chs.ch[g_chs.chosen].title);
    if (g_plan.removals)
        snprintf(removals, sizeof removals, ", %d stale file%s %s", g_plan.removals,
                 g_plan.removals == 1 ? "" : "s", g_view == V_INSTALLED ? "removed" : "to remove");
    const char *icon = "sysupdate";
    int bar = 0;
    g_detail_text[0] = '\0';
    switch (g_view) {
    case V_CHECKING:
        bar = 1;
        if (g_verify_job && g_plan.count) {
            snprintf(g_title_text, sizeof g_title_text, "Verifying all files");
            snprintf(g_detail_text, sizeof g_detail_text, "Reading every file: %d of %d", g_plan.compared,
                     g_plan.count);
            uui_progress_set(&g_hero.bar, (int)((long long)g_plan.compared * 1000 / g_plan.count));
        } else {
            snprintf(g_title_text, sizeof g_title_text, g_verify_job ? "Verifying all files"
                                                                     : "Checking for updates");
            if (g_plan.count) snprintf(g_detail_text, sizeof g_detail_text, "Comparing %d files", g_plan.count);
            else snprintf(g_detail_text, sizeof g_detail_text, "Comparing this machine with %s", g_server);
            uui_progress_set_busy(&g_hero.bar);
        }
        set_main("Cancel", 1, 0);
        break;
    case V_AVAILABLE:
        snprintf(g_title_text, sizeof g_title_text, "%s", name);
        snprintf(g_detail_text, sizeof g_detail_text, "%d file%s, %s%s%s \xc2\xb7 this machine runs %s "
                 "\xc2\xb7 checked %s", g_plan.changed, g_plan.changed == 1 ? "" : "s", total, removals, chan,
                 mine, g_checked_at);
        if (g_plan.behind) {
            snprintf(g_main_label, sizeof g_main_label, "Go back to %s", g_plan.version);
            set_main(g_main_label, 1, 1);
        } else {
            set_main("Install now", 1, 1);
        }
        icon = "sysupdate";
        break;
    case V_UPTODATE:
        snprintf(g_title_text, sizeof g_title_text, "Up to date");
        snprintf(g_detail_text, sizeof g_detail_text, "%s %d files match the server \xc2\xb7 %s%s \xc2\xb7 "
                 "checked %s", g_plan.verified ? "Verified: all" : "All", g_plan.count - g_plan.removals,
                 name, chan, g_checked_at);
        if (stale_count()) set_main("Restart all", 1, 1);
        else set_main("Check again", 1, 0);
        icon = "tb-check";
        break;
    case V_INSTALLING: {
        bar = 1;
        snprintf(g_title_text, sizeof g_title_text, "Installing %s", name);
        int at = snprintf(g_detail_text, sizeof g_detail_text, "%s of %s", done, total);
        unsigned long long ms = (sys_monotonic_ns() - g_apply_start_ns) / 1000000ULL;
        if (ms > 500 && g_plan.done_bytes) {
            unsigned long long rate = g_plan.done_bytes * 1000ULL / ms;
            unsigned long long left = g_plan.bytes > g_plan.done_bytes
                                      ? (g_plan.bytes - g_plan.done_bytes) / (rate ? rate : 1) : 0;
            char r[16];
            human_size(r, sizeof r, rate);
            snprintf(g_detail_text + at, sizeof g_detail_text - (size_t)at,
                     " \xc2\xb7 %s/s, about %llu s left", r, left + 1);
        }
        uui_progress_set(&g_hero.bar, g_plan.bytes ? (int)(g_plan.done_bytes * 1000 / g_plan.bytes) : 0);
        set_main("Cancel", 1, 0);
        break;
    }
    case V_INSTALLED:
        snprintf(g_title_text, sizeof g_title_text, "Updates installed");
        snprintf(g_detail_text, sizeof g_detail_text, "%d file%s updated%s \xc2\xb7 %s", g_plan.changed,
                 g_plan.changed == 1 ? "" : "s", removals, name);
        if (stale_count()) set_main("Restart all", 1, 1);
        else set_main("Check again", 1, 0);
        icon = "tb-check";
        break;
    case V_RESTART:
        snprintf(g_title_text, sizeof g_title_text, "Restart to finish");
        if (g_plan.staged_for_boot && !g_plan.at_boot)
            snprintf(g_detail_text, sizeof g_detail_text, g_plan.reboot_required
                     ? "An update is waiting; it goes in while the computer restarts."
                     : "An update is waiting; it goes in while the programs restart, and the computer "
                       "keeps running.");
        else if (g_plan.reboot_required || g_plan.kernel_installed)
            snprintf(g_detail_text, sizeof g_detail_text,
                     "%d files downloaded and verified. %s, so the computer restarts. Open apps are asked "
                     "to close first.", g_plan.changed,
                     g_plan.kernel_installed ? "The kernel changed" : "A loaded driver changed");
        else
            snprintf(g_detail_text, sizeof g_detail_text,
                     "%d files downloaded and verified. A library changed: it goes in while the programs "
                     "restart, and the computer keeps running. Open apps are asked to close first.",
                     g_plan.changed);
        set_main("Restart now", 1, 1);
        break;
    case V_BLOCKED:
        snprintf(g_title_text, sizeof g_title_text, "The kernel cannot be updated");
        // upd.c's sentence, capitalised: "GRUB has no entry for ..."
        snprintf(g_detail_text, sizeof g_detail_text, "%s. Nothing will be installed.",
                 g_plan.blocked_why[0] ? g_plan.blocked_why : "The previous kernel could not be "
                 "chosen if a new one failed");
        set_main("Check again", 1, 0);
        icon = "badge-warning";
        break;
    case V_CANCELLED:
        snprintf(g_title_text, sizeof g_title_text, "Update cancelled");
        snprintf(g_detail_text, sizeof g_detail_text, "Nothing was changed.");
        set_main("Check again", 1, 0);
        break;
    case V_WAITING: {
        const struct upd_channel *c = g_chs.chosen >= 0 ? &g_chs.ch[g_chs.chosen] : 0;
        char mv[48], mb[48];
        upd_machine_build(mv, sizeof mv, mb, sizeof mb);
        snprintf(g_title_text, sizeof g_title_text, "Waiting for %s to reach %s", c ? c->title : "the server",
                 mv);
        snprintf(g_detail_text, sizeof g_detail_text,
                 "Its newest build, %s%s%s, is older than this machine's. Nothing is installed until it "
                 "passes this build.", g_plan.version[0] ? g_plan.version : "?", g_plan.built[0] ? " of " : "",
                 g_plan.built);
        snprintf(g_main_label, sizeof g_main_label, "Go back to %s", g_plan.version);
        set_main(g_main_label, g_plan.changed || g_plan.removals, 0);
        break;
    }
    case V_FAILED:
        snprintf(g_title_text, sizeof g_title_text, "Update failed");
        snprintf(g_detail_text, sizeof g_detail_text, "%s", g_plan.error[0] ? g_plan.error
                                                            : "See the log under Files....");
        set_main("Check again", 1, 0);
        icon = "badge-warning";
        break;
    }
    // Nothing else may run while GRUB is written -- least of all a restart.
    if (g_job == JOB_BOOT || g_job == JOB_TEST) g_hero.button[1].disabled = 1;
    g_hero.show_bar = bar;
    uui_herocard_set(&g_hero, icon, g_title_text, g_detail_text);
    // THE TASKBAR BUTTON says the same: a sweep while checking, the bar
    // while installing, red when it failed.
    if (a) {
        if (g_view == V_CHECKING) uapp_taskbar_progress(a, WIN_PROGRESS_BUSY, 0);
        else if (g_view == V_INSTALLING)
            uapp_taskbar_progress(a, WIN_PROGRESS_NORMAL,
                                  g_plan.bytes ? (int)(g_plan.done_bytes * 1000 / g_plan.bytes) : 0);
        else if (g_view == V_FAILED) uapp_taskbar_progress(a, WIN_PROGRESS_ERROR, 1000);
        else uapp_taskbar_progress(a, WIN_PROGRESS_NONE, 0);
    }
    // The links: greyed while a job runs, as the dialogs they open would be.
    int busy = g_job != JOB_NONE;
    snprintf(g_server_val_text, sizeof g_server_val_text, "%s \xc2\xb7", g_server);
    uui_label_set_text(&g_server_val, g_server_val_text);
    g_link_items[2].hidden = busy;
    snprintf(g_chan_text, sizeof g_chan_text, "%s \xc2\xb7", g_chs.chosen >= 0 ? g_chs.ch[g_chs.chosen].title : "-");
    uui_label_set_text(&g_chan_val, g_chan_text);
    g_link_items[3].hidden = g_link_items[4].hidden = g_chs.count == 0;
    g_link_items[5].hidden = busy || g_chs.count == 0;
    g_link_items[6].hidden = busy;
    if (g_boot_bar.action.label) g_boot_bar.action.disabled = busy;
    uui_scrollview_content_changed(&upd_page_view);
    if (a) uapp_redraw(a);
}

static void stale_update(struct uapp *a) {
    int n = stale_refresh(a);
    snprintf(g_stale_head_text, sizeof g_stale_head_text, "Still running the old version (%d)", n);
    uui_label_set_text(&g_stale_head, g_stale_head_text);
    g_page_items[P_STALE_HEAD].hidden = g_page_items[P_STALE].hidden = n == 0;
}

static void drain_log(void) {
    pthread_mutex_lock(&g_logq_lock);
    for (int i = 0; i < g_logq_n; i++) {
        for (const char *c = g_logq[i]; *c; c++) utext_putc(&g_log.tb, *c);
        utext_putc(&g_log.tb, '\n');
    }
    g_logq_n = 0;
    pthread_mutex_unlock(&g_logq_lock);
}

static void test_done(struct uapp *a);

static void job_done(struct uapp *a, int job) {
    g_job = JOB_NONE;
    if (job == JOB_TEST) {
        test_done(a);
        return;
    }
    if (job == JOB_BOOT) {
        g_boot_done = g_boot_rc == 0 ? 1 : -1;
        if (g_boot_done > 0) {
            snprintf(g_boot_text, sizeof g_boot_text,
                     "Boot loader updated: %s starts the new GRUB from the next restart", g_boot_plan.disk);
            g_boot_bar.action.label = 0;
            g_boot_bar.error = 0;
        } else {
            snprintf(g_boot_text, sizeof g_boot_text,
                     "The boot loader was not updated, and this disk still starts the one it had (see the log)");
            boot_offer();
        }
        ulogf("updates: boot loader %s\n", g_boot_done > 0 ? "written" : "NOT written");
        refresh(a);
        return;
    }
    stale_update(a);
    if (job == JOB_CHECK) {
        upd_server_get(g_server, sizeof g_server);   // an old .../stable may have been split
        g_want[0] = '\0';
        collect_rows();
        time_t now = time(0);
        struct tm tm;
        if (now > 0 && localtime_r(&now, &tm)) strftime(g_checked_at, sizeof g_checked_at, "%H:%M", &tm);
        int changes = g_plan.changed || g_plan.removals;
        if (g_job_rc != 0) g_view = g_cancel ? V_CANCELLED : V_FAILED;
        else if (g_plan.staged_for_boot) g_view = V_RESTART;
        else if (g_plan.kernel_blocked) g_view = V_BLOCKED;
        else if (g_plan.behind && changes && !g_go_back) g_view = V_WAITING;
        else g_view = changes ? V_AVAILABLE : V_UPTODATE;
        ulogf("updates: channel %s of %d, behind %d\n",
              g_chs.chosen >= 0 ? g_chs.ch[g_chs.chosen].id : "-", g_chs.count, g_plan.behind);
        // "Go back to X" was the answer already: install what the check found.
        if (g_view == V_AVAILABLE && g_plan.behind && g_go_back) {
            refresh(a);
            start_job(a, JOB_APPLY);
            return;
        }
    } else {
        g_go_back = 0;
        if (g_job_rc != 0) g_view = g_cancel ? V_CANCELLED : V_FAILED;
        else if (g_plan.at_boot || g_plan.kernel_installed) g_view = V_RESTART;
        else g_view = V_INSTALLED;
    }
    // What a test reads: the view, and the counts it was drawn from.
    ulogf("updates: view %d changed %d removals %d staged %d installed %s\n", (int)g_view,
          g_plan.changed, g_plan.removals, g_plan.at_boot, g_job_rc == 0 ? "ok" : "failed");
    ulogf("updates: notes %d hood %d quiet %d since %d\n", g_plan.notes_count,
          g_plan.notes_hood, g_plan.notes_quiet, g_plan.notes_since);
    // Only a check changes them; rebuilt after an install, the rows would
    // be reallocated under a drag selecting one of them.
    if (job == JOB_CHECK) show_notes();
    boot_offer();
    refresh(a);
    uapp_log_layout(a, "software");   // the card's buttons and the rows moved
}

// ---- the server dialog ----------------------------------------------------------

static void test_say(const char *line1, const char *line2) {
    snprintf(g_test_text, sizeof g_test_text, "%s", line1);
    snprintf(g_test_text2, sizeof g_test_text2, "%s", line2);
    uui_label_set_text(&g_test_line, g_test_text);
    uui_label_set_text(&g_test_line2, g_test_text2);
}

// The recent addresses as rows, the one in use badged; the field's
// address selected when it is one of them.
static void server_rows(void) {
    int n = upd_recent(g_recent_urls, UPD_RECENT_MAX), have = 0;
    for (int i = 0; i < n; i++) have |= !strcmp(g_recent_urls[i], g_server);
    if (!have && g_server[0]) {   // in use but never Used here: an image's default
        memmove(g_recent_urls[1], g_recent_urls[0], (size_t)n * sizeof g_recent_urls[0]);
        snprintf(g_recent_urls[0], sizeof g_recent_urls[0], "%s", g_server);
        n++;
    }
    int sel = -1;
    for (int i = 0; i < n; i++) {
        int cur = !strcmp(g_recent_urls[i], g_server);
        g_server_rows[i] = (struct uui_choice){ .title = g_recent_urls[i], .badge = cur ? "in use" : 0 };
        if (!strcmp(g_recent_urls[i], uui_textbox_text(&g_edit))) sel = i;
    }
    uui_choicelist_init(&g_servers, g_server_rows, n, sel);
}

// Up, with the field, rows and result as they are: a commit closes the
// dialog, so a refused Use puts it back this way.
static void show_server(struct uapp *a) {
    snprintf(g_dlg_line[0], sizeof g_dlg_line[0],
             "The address this machine checks for updates, starting http:// or https://.");
    static const struct uui_dialog_button b[] = {
        { "Cancel", DLG_CANCEL, 0 }, { "Use", DLG_USE, UUI_DLG_PRIMARY },
    };
    open_dialog(a, "Update server", g_dlg_rows, 1, b, 2, 1);
    int bw, bh;
    uui_layout_ops.natural_size(&g_srv_col, &bw, &bh);
    if (bw < ugfx_char_w() * 60) bw = ugfx_char_w() * 60;
    uui_dialog_set_body(&upd_dialog, &g_srv_item, bw, bh);
    struct uui_item *tabs[] = { &g_addr_items[0], &g_addr_items[1], &g_srv_items[3] };
    uui_dialog_set_tabs(&upd_dialog, tabs, 3);
    uui_dialog_focus(&upd_dialog, &g_addr_items[0]);
}

static void open_server(struct uapp *a) {
    if (g_job != JOB_NONE) return;
    uui_textbox_set_text(&g_edit, g_server);
    server_rows();
    test_say("Test asks the address what it offers, without changing anything.", "");
    show_server(a);
    ulogf("updates: server dialog, %d rows\n", g_servers.count);
}

static void start_test(struct uapp *a) {
    if (g_job != JOB_NONE) return;
    snprintf(g_test_url, sizeof g_test_url, "%s", uui_textbox_text(&g_edit));
    size_t n = strlen(g_test_url);
    while (n && g_test_url[n - 1] == '/') g_test_url[--n] = '\0';
    if (strncmp(g_test_url, "http://", 7) && strncmp(g_test_url, "https://", 8)) {
        test_say("Not tested: the address must start with http:// or https://", "");
        uapp_redraw(a);
        return;
    }
    char line[200];
    snprintf(line, sizeof line, "Testing %s ...", g_test_url);
    test_say(line, "");
    start_job(a, JOB_TEST);
}

// "Release, Main and Dev" -- the channels this machine would list.
static void channel_names(const struct upd_channels *c, char *out, size_t cap) {
    int n = 0, internal = upd_show_internal();
    int *shown = malloc(sizeof *shown * (size_t)(c->count > 0 ? c->count : 1));
    if (!shown) { out[0] = 0; return; }
    for (int i = 0; i < c->count; i++)
        if (!c->ch[i].internal || internal) shown[n++] = i;
    out[0] = 0;
    for (int k = 0; k < n; k++) {
        size_t l = strlen(out);
        snprintf(out + l, cap - l, "%s%s", k == 0 ? "" : k == n - 1 ? " and " : ", ", c->ch[shown[k]].title);
    }
    free(shown);
}

static void test_done(struct uapp *a) {
    unsigned ms = (unsigned)(g_test_ns / 1000000ULL);
    char l1[200], l2[160] = "";
    if (g_test_rc < 0) {
        snprintf(l1, sizeof l1, "No answer from %s: %s", g_test_url, g_test_err);
    } else if (g_test_rc == 0) {
        snprintf(l1, sizeof l1, "Reached in %u ms. It lists no channels, so the address itself is checked.", ms);
    } else {
        char names[120];
        channel_names(&g_test_chs, names, sizeof names);
        snprintf(l1, sizeof l1, "Reached in %u ms. Offers %s.", ms, names);
        // The channel this machine would check there: its setting, else
        // the server's default.
        char want[24] = "";
        upd_channel_get(want, sizeof want);
        int i = -1;
        for (int k = 0; k < g_test_chs.count && want[0]; k++)
            if (!strcmp(g_test_chs.ch[k].id, want)) i = k;
        if (i < 0) i = g_test_chs.dflt >= 0 ? g_test_chs.dflt : 0;
        const struct upd_channel *c = &g_test_chs.ch[i];
        if (c->version[0])
            snprintf(l2, sizeof l2, "%s's newest: %s%s%s", c->title, c->version, c->built[0] ? ", built " : "",
                     c->built);
        else
            snprintf(l2, sizeof l2, "%s has nothing published yet.", c->title);
    }
    test_say(l1, l2);
    ulogf("updates: test %s rc %d channels %d\n", g_test_url, g_test_rc, g_test_rc > 0 ? g_test_chs.count : 0);
    if (g_check_after_test) {
        g_check_after_test = 0;
        start_job(a, JOB_CHECK);
        return;
    }
    refresh(a);
}

// 1 when the field's address was saved; 0 with the dialog saying why.
static int use_server(struct uapp *a) {
    const char *url = uui_textbox_text(&g_edit);
    if (upd_server_set(url) != 0) {
        test_say("Not saved: the address must start with http:// or https:// and fit in 63 characters", "");
        ulogf("updates: server refused\n");
        uapp_redraw(a);
        return 0;
    }
    snprintf(g_server, sizeof g_server, "%s", url);
    ulogf("updates: server %s\n", g_server);
    return 1;
}

// ---- the channel dialog, and going back ---------------------------------------

// The server's channels as rows: an internal one only where this machine
// lists them, or when it is the one in use.
static void open_channels(struct uapp *a) {
    if (g_job != JOB_NONE || !g_chs.count) return;
    int n = 0, sel = 0, internal = upd_show_internal();
    char mv[48], mb[48];
    upd_machine_build(mv, sizeof mv, mb, sizeof mb);
    if (!UGROW(g_choice, g_choice_cap, g_chs.count) || !UGROW(g_choice_row, g_choice_row_cap, g_chs.count)) {
        ulogf("updates: out of memory for %d channel rows\n", g_chs.count);
        return;
    }
    for (int i = 0; i < g_chs.count; i++) {
        const struct upd_channel *c = &g_chs.ch[i];
        struct choice_row *r = &g_choice_row[n];
        if (c->internal && !internal && i != g_chs.chosen) continue;
        snprintf(r->tags, sizeof r->tags, "%s%s%s", i == g_chs.dflt ? "default" : "",
                 i == g_chs.dflt && c->internal ? " " : "", c->internal ? "internal" : "");
        // The date AND time: two builds a day on one channel are normal.
        int tone = UUI_BADGE_PLAIN;
        r->badge = 0;
        if (c->version[0]) {
            snprintf(r->val, sizeof r->val, "%s%s%s", c->version, c->built[0] ? " - " : "", c->built);
            if (mv[0]) {
                int cmp = upd_build_cmp(c->version, c->built, mv, mb);
                r->badge = cmp > 0 ? "newer" : cmp < 0 ? "older" : "this build";
                tone = cmp > 0 ? UUI_BADGE_ACCENT : cmp < 0 ? UUI_BADGE_WARN : UUI_BADGE_PLAIN;
            }
        } else {
            snprintf(r->val, sizeof r->val, "nothing yet");
        }
        g_choice[n] = (struct uui_choice){ c->title, r->tags, c->desc, r->val, r->badge, tone };
        ulogf("updates: channel row %d %s '%s' %s\n", n, c->id, r->val, r->badge ? r->badge : "-");
        r->ch = i;
        if (i == g_chs.chosen) sel = n;
        n++;
    }
    uui_choicelist_init(&g_choices, g_choice, n, sel);
    if (mv[0])
        snprintf(g_dlg_line[0], sizeof g_dlg_line[0], "%s offers %d channel%s. This machine runs %s%s%s.",
                 g_server, n, n == 1 ? "" : "s", mv, mb[0] ? ", built " : "", mb);
    else
        snprintf(g_dlg_line[0], sizeof g_dlg_line[0], "%s offers %d channel%s.", g_server, n, n == 1 ? "" : "s");
    static const struct uui_dialog_button b[] = {
        { "Cancel", DLG_CANCEL, 0 }, { "Use", DLG_USE, UUI_DLG_PRIMARY },
    };
    open_dialog(a, "Update channel", g_dlg_rows, 1, b, 2, 1);
    int bw, bh;
    uui_choicelist_natural_size(&g_choices, &bw, &bh);
    if (bw < ugfx_char_w() * 52) bw = ugfx_char_w() * 52;
    uui_dialog_set_body(&upd_dialog, &g_choices_item, bw, bh);
    struct uui_item *tabs[] = { &g_choices_item };
    uui_dialog_set_tabs(&upd_dialog, tabs, 1);
    uui_dialog_focus(&upd_dialog, &g_choices_item);
    ulogf("updates: channel dialog, %d rows\n", n);
}

static void check_channel(struct uapp *a, int i, int go_back) {
    snprintf(g_want, sizeof g_want, "%s", g_chs.ch[i].id);
    upd_channel_set(g_chs.ch[i].id);
    g_go_back = go_back;
    ulogf("updates: channel -> %s%s\n", g_chs.ch[i].id, go_back ? " (going back)" : "");
    start_job(a, JOB_CHECK);
}

// A channel was chosen. One whose build is OLDER than this machine's
// asks first: ChromeOS waits for the channel to catch up, Windows wants
// a reinstall; here only the differing files go back, so both are offered.
static void channel_chosen(struct uapp *a, int i) {
    const struct upd_channel *c = &g_chs.ch[i];
    char mv[48], mb[48];
    upd_machine_build(mv, sizeof mv, mb, sizeof mb);
    if (i == g_chs.chosen) return;
    if (!c->version[0] || upd_build_cmp(c->version, c->built, mv, mb) >= 0) {
        check_channel(a, i, 0);
        return;
    }
    g_back_to = i;
    snprintf(g_dlg_line[0], sizeof g_dlg_line[0], "This machine runs %s%s%s. %s's newest is %s%s%s.",
             mv, mb[0] ? ", built " : "", mb, c->title, c->version, c->built[0] ? " of " : "", c->built);
    snprintf(g_dlg_line[1], sizeof g_dlg_line[1],
             "Going back replaces only the files that differ. Your files in /etc and /home are kept.");
    static char wait[48], back[48];
    snprintf(wait, sizeof wait, "Wait for %s", mv);
    snprintf(back, sizeof back, "Go back to %s", c->version);
    static struct uui_dialog_button b[3];
    b[0] = (struct uui_dialog_button){ "Cancel", DLG_CANCEL, 0 };
    b[1] = (struct uui_dialog_button){ wait, DLG_WAIT, 0 };
    b[2] = (struct uui_dialog_button){ back, DLG_BACK, UUI_DLG_PRIMARY };
    static char title[64];
    snprintf(title, sizeof title, "%s is behind this machine", c->title);
    open_dialog(a, title, g_dlg_rows, 2, b, 3, 1);
    ulogf("updates: %s is behind this machine\n", c->id);
}

static void dialog_answer(struct uapp *a, int code) {
    if (upd_dialog.body == &g_srv_item) {
        // A refused address keeps the dialog up, saying why.
        if (code == DLG_USE && !use_server(a)) { show_server(a); return; }
        uui_dialog_close(&upd_dialog);
        uui_dialog_set_body(&upd_dialog, 0, 0, 0);
        if (code == DLG_USE) {
            if (g_job == JOB_TEST) g_check_after_test = 1;
            else start_job(a, JOB_CHECK);
        }
        refresh(a);
        return;
    }
    int chooser = upd_dialog.body == &g_choices_item;
    uui_dialog_close(&upd_dialog);
    uui_dialog_set_body(&upd_dialog, 0, 0, 0);
    if (chooser) {
        int r = g_choices.selected;
        if (code == DLG_USE && r >= 0 && r < g_choices.count) channel_chosen(a, g_choice_row[r].ch);
    } else if (code == DLG_BOOT) {
        start_job(a, JOB_BOOT);
    } else if (g_back_to >= 0 && (code == DLG_WAIT || code == DLG_BACK)) {
        check_channel(a, g_back_to, code == DLG_BACK);
        g_back_to = -1;
    }
    refresh(a);
}

// THROUGH THE LEAVE PAGE, so every app is asked to close (and may say
// no); straight to init only when no desktop answers.
static void restart_now(void) {
    sys_sync();
    int full = g_plan.reboot_required || g_plan.kernel_installed;
    int rc = full ? uleave_restart() : uleave_soft_restart();
    ulogf("updates: %s restart through the desktop: %d\n", full ? "full" : "soft", rc);
    if (rc < 0 && errno == ENXIO) {
        if (full) uinitctl_shutdown(1);
        else uinitctl_soft_restart();
    }
}

// ---- what the store hands on --------------------------------------------------

void upd_page_check(struct uapp *a) { start_job(a, JOB_CHECK); }
int upd_page_busy(void) { return g_job != JOB_NONE; }

int upd_page_badge(void) {
    return g_view == V_AVAILABLE ? g_plan.changed + g_plan.removals : 0;
}

int upd_page_widget(struct uapp *a, int id, int reason) {
    if (id < UPD_PAGE_BASE) return 0;
    switch (id) {
    case ID_DIALOG: {
        int code = uui_dialog_take_code(&upd_dialog);
        if (code > 0) ulogf("updates: dialog answered %d\n", code);
        if (code == DLG_CLOSE) { uui_dialog_close(&upd_dialog); uui_dialog_set_body(&upd_dialog, 0, 0, 0); }
        else if (code > 0) dialog_answer(a, code);
        break;
    }
    case ID_BOOTBAR:
        if (reason == UUI_REASON_RELEASE && uui_infobar_take(&g_boot_bar) == 1) open_boot_dialog(a);
        break;
    case ID_STALE:
        if (reason == UUI_REASON_RELEASE && g_stale_list.fired_row >= 0) {
            stale_fired(a);
            uapp_set_tick(a, 50);   // stale_tick() watches the app it asked to close
        }
        refresh(a);
        break;
    case ID_NOTES:
        if (g_notes.toggled) {
            g_notes.toggled = 0;
            ulogf("updates: under the hood %s\n", g_notes.open ? "open" : "shut");
            uui_scrollview_content_changed(&upd_page_view);
            uapp_log_layout(a, "software");
        }
        break;
    case ID_SERVER_LINK:  if (g_server_link.activated) { g_server_link.activated = 0; open_server(a); } break;
    case ID_CHANNEL_LINK: if (g_chan_link.activated) { g_chan_link.activated = 0; open_channels(a); } break;
    case ID_VERIFY_LINK:
        if (g_verify_link.activated && g_job == JOB_NONE) { g_verify_next = 1; start_job(a, JOB_CHECK); }
        g_verify_link.activated = 0;
        break;
    case ID_CHOICES:
        if (reason == UUI_REASON_PRESS) uui_dialog_focus(&upd_dialog, &g_choices_item);
        break;
    case ID_SERVERS: {
        if (reason == UUI_REASON_PRESS) uui_dialog_focus(&upd_dialog, &g_srv_items[3]);
        int r = g_servers.selected;
        if (r >= 0 && r < g_servers.count) uui_textbox_set_text(&g_edit, g_recent_urls[r]);
        break;
    }
    case ID_SERVER_EDIT:
        if (reason == UUI_REASON_PRESS) uui_dialog_focus(&upd_dialog, &g_addr_items[0]);
        break;
    default: break;
    }
    uapp_redraw(a);
    return 1;
}

int upd_page_action(struct uapp *a, int code) {
    switch (code) {
    case ID_TEST:  start_test(a); return 1;
    case ID_FILES: open_files(a); return 1;
    case ID_MAIN:
        if (g_job == JOB_BOOT || g_job == JOB_TEST) return 1;   // greyed; a click already queued lands here
        if (g_view == V_CHECKING || g_view == V_INSTALLING) g_cancel = 1;
        else if (g_view == V_AVAILABLE) start_job(a, JOB_APPLY);
        else if (g_view == V_WAITING) { g_go_back = 1; start_job(a, JOB_APPLY); }
        else if (g_view == V_RESTART) restart_now();
        else if ((g_view == V_INSTALLED || g_view == V_UPTODATE) && stale_count()) {
            stale_restart_all(a);
            uapp_set_tick(a, 50);
            refresh(a);
        } else start_job(a, JOB_CHECK);
        return 1;
    default: return 0;
    }
}

int upd_page_user(struct uapp *a, int kind, int arg) {
    if (kind == EV_LOG) { drain_log(); return 1; }
    if (kind == EV_DONE) { drain_log(); job_done(a, arg); return 1; }
    if (kind == EV_PROGRESS) {
        if (g_job == JOB_CHECK || g_job == JOB_APPLY) refresh(a);
        return 1;
    }
    return 0;
}

int upd_page_key(struct uapp *a, int key, unsigned mods) {
    (void)a;
    if (uui_dialog_is_open(&upd_dialog)) {
        // Ctrl+PgUp/PgDn step Files...'s tabs, as in the Terminal.
        if (upd_dialog.body == &g_files_item && (mods & KEY_MOD_CTRL) && (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN)) {
            tab_selected(a, g_files_items[1].hidden ? 0 : 1);
            return 1;
        }
        return 0;
    }
    if (!g_shown) return 0;
    return uui_herocard_key(&g_hero, key, mods) || uui_notelist_key(&g_notes, key, mods);
}

int upd_page_tick(struct uapp *a) {
    int waiting = stale_tick(a);
    if (waiting < 0) { stale_update(a); refresh(a); waiting = 0; }
    return (g_hero.show_bar && uui_progress_tick(&g_hero.bar)) | waiting;
}

// The open dialog's rects, from the FRAME that placed it. Not on_tick:
// ticks stop while nothing animates.
void upd_page_draw_over(struct uapp *a) {
    if (g_log_dialog) { g_log_dialog = 0; uapp_log_layout(a, "software"); }
}

// Closing mid-install, or while GRUB is written, would leave the worker
// writing the system in a process that is going away: ask it to stop
// first, and let the next close go. A check or a Test only reads: the
// window goes at once, the engine's lock (fcntl) going with the process
// and its stat cache written by rename, so never half-written.
int upd_page_close(struct uapp *a) {
    (void)a;
    if (g_job == JOB_NONE || g_job == JOB_CHECK || g_job == JOB_TEST) return 1;
    g_cancel = 1;
    return 0;
}

void upd_page_show(int shown) { g_shown = shown; }

void upd_page_layout(int x, int y, int w, int h) {
    int inner = w - g_page.margin * 2 - uui_sbar_width();
    uui_herocard_set_width(&g_hero, inner);
    uui_notelist_set_width(&g_notes, inner);
    uui_scrollview_ops.set_geometry(&upd_page_view, x, y, w, h);
}

void upd_page_open(struct uapp *a) {
    g_app = a;
    ulogf("updates: page opened\n");   // the first line a new window logs: a test's marker
    g_tabs.ctx = a;
    boot_offer();   // from the records alone: no server needed
    stale_update(a);
    start_job(a, JOB_CHECK);
}

void upd_page_init(void) {
    upd_server_get(g_server, sizeof g_server);
    g_chs.chosen = g_chs.dflt = -1;
    int pad = ugfx_char_w() * 2;
    g_page.margin = pad;
    g_page.gap = ugfx_char_h() / 2;
    uui_herocard_init(&g_hero);
    uui_button_init(&g_hero.button[0], 0, 0, 0, 0, "Files...", UUI_COLOR_UNSET, UUI_ROLE(text), ID_FILES);
    g_hero.button[0].outlined = 1;
    uui_button_init(&g_hero.button[1], 0, 0, 0, 0, "Cancel", UUI_COLOR_UNSET, UUI_ROLE(text), ID_MAIN);
    uui_infobar_init(&g_boot_bar, "tb-info", g_boot_text, "Update boot loader...");
    uui_label_init(&g_stale_head, g_stale_head_text);
    g_stale_head.font = ugfx_font_session(UGFX_FONT_BOLD);
    uui_actionlist_init(&g_stale_list, 0, 0, "Every program runs the newest version.");
    uui_label_init(&g_notes_head, "What's new");
    g_notes_head.font = ugfx_font_session(UGFX_FONT_BOLD);
    uui_label_init(&g_notes_since, g_since_text);
    g_notes_since.dim = 1;
    uui_label_init(&g_notes_empty, "");
    g_notes_empty.dim = 1;
    uui_notelist_init(&g_notes);
    uui_label_init(&g_server_key, "Server");
    g_server_key.dim = 1;
    uui_label_init(&g_server_val, g_server_val_text);
    g_server_val.dim = 1;
    uui_link_init(&g_server_link, "Change");
    uui_label_init(&g_chan_key, "   Channel");
    g_chan_key.dim = 1;
    uui_label_init(&g_chan_val, g_chan_text);
    g_chan_val.dim = 1;
    uui_link_init(&g_chan_link, "Change");
    uui_link_init(&g_verify_link, "Verify all files");
    g_link_row.gap = ugfx_char_w() / 2;
    uui_scrollview_init(&upd_page_view, &g_page);
    upd_page_view.bg = UUI_ROLE(field_bg);   // the page white, as the mockup's
    // Files...
    uui_table_init(&g_table, 0, 0, 0, 0, COLS, (int)(sizeof COLS / sizeof COLS[0]), cell, 0);
    uui_table_set_tint(&g_table, tint);
    uui_textview_init(&g_log, 0, 0, 0, 0, UUI_ROLE(text), UUI_ROLE(field_bg), UUI_ROLE(selection_bg),
                      g_log_buf, (int)sizeof g_log_buf);
    uui_tabs_init(&g_tabs, g_tab_list, 2, 0);
    g_tabs.on_select = tab_selected;
    // The dialogs.
    uui_dialog_init(&upd_dialog);
    uui_textbox_init(&g_edit, g_server);
    uui_button_init(&g_test, 0, 0, 0, 0, "Test", UUI_ROLE(control_bg), UUI_ROLE(text), ID_TEST);
    g_test.outlined = 1;
    uui_label_init(&g_addr_key, "Address");
    uui_label_init(&g_recent_key, "Recent");
    uui_label_init(&g_test_line, g_test_text);
    uui_label_init(&g_test_line2, g_test_text2);
    refresh(0);
}
