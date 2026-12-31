// System Settings -- a RING-3 process.
//
// Named for what it shows, and deliberately NOT "Control Panel": that is
// Windows' name, and this shows exactly the SETTINGS registry -- not
// facts, not tunables (docs/reference/settings-and-queries.md's "The vocabulary").
//
// THE THING WORTH KNOWING ABOUT THIS APP: it contains no list of
// settings, no list of categories, no list of pages, and no captions.
// All of it comes from the registry and /usr/share/settings, so a setting
// registered anywhere appears here, on the right page, with a
// description and readable choice names, with no edit to this code.
//
// THE SHAPE: a searchable sidebar of categories, the open one's pages
// under it, and the page under a fixed header as a column of cards -- one
// per setting or one per Section=, its control on the right (Windows 11,
// GNOME, Plasma 6). CHANGES ARE STAGED, KDE's model: a floating bar counts
// what is not applied yet and holds Reset and Apply while there is any,
// and leaving a page with changes asks first. docs/decisions.md has why.
//
// This file is the app -- callbacks, navigation, the root layout; the
// rest is userland/apps/system/settings/ (settings_internal.h names the parts).
#include "apps/system/settings/settings_internal.h"
#include "ui/uui_toast.h"
#include "ui/uui_anim.h"   // uui_anim_ms(): the toast's rise, at the desktop's speed

struct uui_sidebar g_tree;   // set_registry.c rebuilds its rows

// --- following changes made elsewhere ---------------------------------
//
// A SETTING CHANGED WHILE THIS WINDOW IS OPEN -- by the tray, by `config`,
// by another program -- is re-read and the open page redrawn from it
// (KDE's KConfigWatcher shape). A page with edits pending is left alone
// and marked stale, as is one under an open dialog; it is refreshed once
// those are applied, reset or closed.
static int g_stale;
static int g_report_sidebar;   // the next frame reports the sidebar (on_draw)

static struct uui_dialog g_ask;
// What Apply, Reset and the page's own buttons said: a toast over the
// page's foot, gone after a few seconds or on another page.
static struct uui_toast g_toast;
static unsigned long long g_toast_until;
#define TOAST_NS (4000ull * 1000000ull)

static int search_open_due(void);

static int on_tick(struct uapp *a) {
    if (search_open_due()) return 1;
    if (g_toast.shown && sys_monotonic_ns() >= g_toast_until) {
        uui_toast_hide(&g_toast);
        uapp_redraw(a);
    }
    if (g_show_sysinfo && sysinfo_tick()) return 1;
    int clock = clock_tick();   // the live clock's second moved
    clock |= kbd_tick();        // Try it took or left focus
    clock |= snd_tick(a);       // the card's rate moved, or a test's meters
    clock |= adapters_tick();   // a network card's link moved under Connection
    clock |= remote_tick();     // somebody connected or left
    if (registry_generation() == g_generation && !g_stale) return clock;
    if (page_dirty() || uui_dialog_is_open(&g_ask) ||
        (g_opts_win && uapp_window_is_open(g_opts_win))) {
        g_stale = 1;
        return clock;
    }
    g_stale = 0;
    g_report_sidebar = 1;
    int keep_node = uui_sidebar_selected_id(&g_tree);
    reload_settings();
    uui_sidebar_select_id(&g_tree, keep_node);
    if (!g_show_sysinfo && g_page_group >= 0 && g_page_group < g_group_count)
        open_group(g_page_group);
    return 1;
}

// --- layout -----------------------------------------------------------
//
//   +-----------------+------------------------------------------+
//   | [Find a set..]  |  Input > Mouse                           |
//   | [] Display      |  How the pointer looks and how it moves  |
//   | [] Input      v |  +------------------------------------+  |
//   |  | Mouse        |  | Acceleration          [==o] On     |  |
//   |    Keyboard     |  +------------------------------------+  |
//   | [] Power        |    ( * 1 change not applied [Reset][Apply] )
//   +-----------------+------------------------------------------+
//
// THE PAGE SCROLLS; THE SIDEBAR AND THE HEADER DO NOT. uui_layout
// overflows rather than shrinking, so anything that must stay reachable
// stays outside the scrolled page (CLAUDE.md). The sidebar scrolls
// itself: one scroll region per page. The Apply bar floats over the
// page's foot, an item of its own after the layout, shown only while
// something is staged; the page ends in room for it.

static struct uui_textbox g_search;
static struct uui_item ITEMS_LEFT[2];
static struct uui_layout LEFT_LAYOUT;
static struct uui_item ITEMS_BODY[3];
static struct uui_layout BODY_LAYOUT;

// THE HEADER, chrome over the page's scroll view: "Category >" in grey,
// the page's name large, its description under them.
static struct uui_custom g_crumb_chev;
static struct uui_item ITEMS_HEADLINE[4];
// The Shortcuts page's "Restore defaults", beside its title; hidden elsewhere.
static struct uui_button g_keys_restore;
static struct uui_layout HEADLINE;
static struct uui_item ITEMS_RIGHT[3];
static struct uui_layout RIGHT_LAYOUT;

// The floating Apply bar and what it says.
static struct uui_changebar g_bar;
static char g_bar_text[sizeof g_status];
static struct uui_button g_reset, g_apply;


// The sidebar's width is the user's, dragged. Persisted in this app's
// own /etc/<app_id>.conf -- this window's furniture, not a setting.
#define SETTINGS_CONF "settings.conf"
#define SIDE_SPLIT_DEFAULT 200

static struct uui_splitter g_side_split;
static struct uui_item ITEMS[1];
static struct uui_layout LAYOUT;
// What the router sees: the laid-out window, the Apply bar over it, and
// the question on top of both -- LAST, because the router asks the last
// item first.
static struct uui_item ROOT[3];
#define ROOT_BAR 1

// The ring's two ends: search and sidebar before the page's controls,
// the Apply bar's buttons after them (set_page.c fills the middle).
//
// FOCUS SURVIVES THE REBUILD when its widget is still in the ring: the
// ring is rebuilt on every relayout, and typing into the search box
// relayouts on every key -- a reset ring dropped the second letter. The
// focused WIDGET is taken before FOCUS is rewritten, since the ring's
// index would afterwards name whatever took its place.
static void *g_ring_was;

void focus_ring_open(void) {
    g_ring_was = PAGE_FOCUS.items && PAGE_FOCUS.current >= 0 &&
                 PAGE_FOCUS.current < PAGE_FOCUS.count
                 ? PAGE_FOCUS.items[PAGE_FOCUS.current].widget : 0;
}

void focus_ring_close(void) {
    FOCUS[0] = (struct uui_focusable){ &g_search, &uui_textbox_ops };
    FOCUS[1] = (struct uui_focusable){ &g_tree, &uui_sidebar_ops };
    FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_reset, &uui_button_ops };
    FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_apply, &uui_button_ops };
    uui_focus_init(&PAGE_FOCUS, FOCUS, FOCUS_COUNT);
    for (int i = 0; g_ring_was && i < FOCUS_COUNT; i++)
        if (FOCUS[i].widget == g_ring_was) { uui_focus_set(&PAGE_FOCUS, i); break; }
    g_ring_was = 0;
}

// --- navigation and events -------------------------------------------

static void report_rows(void);

// THE OPEN CATEGORY FOLLOWS THE OPEN PAGE: its pages are listed, every
// other category's are not. The sidebar is rebuilt only when that moves.
static void open_category_of(int node_id) {
    const char *cat = node_category(node_id);
    if (!strcmp(cat, g_open_cat)) return;
    strlcpy(g_open_cat, cat, sizeof g_open_cat);
    rebuild_sidebar();
    report_rows();
}

static void navigate(int node_id) {
    int was = g_page_group;
    users_forget();
    g_page_node = node_id;
    open_category_of(node_id);
    uui_sidebar_select_id(&g_tree, node_id);
    uui_toast_hide(&g_toast);
    // New cards: the previous fit says nothing about them.
    g_prose_fitted = 0;
    g_prose_fit_w = 0;
    if (node_id == NODE_ADAPTERS) {
        g_show_sysinfo = 0;
        g_show_startup = 0;
        g_show_adapters = 1;
        g_show_remote = 0;
        g_page_group = -1;
        g_slot_count = 0;
        page_heading("Network", "Adapters");
        strlcpy(g_page_desc_text, "Each network card's link settings. A change applies at once and is "
                "kept for that card.", sizeof g_page_desc_text);
        adapters_load();
        relayout_page();
        ulogf("settings: page Adapters slots 0 advanced 0 captions 0 disabled 0\n");
    } else if (node_id == NODE_REMOTE) {
        g_show_sysinfo = 0;
        g_show_startup = 0;
        g_show_adapters = 0;
        g_show_remote = 1;
        g_page_group = -1;
        g_slot_count = 0;
        page_heading("Network", "Remote Desktop");
        strlcpy(g_page_desc_text, "Let another computer see this screen and use its keyboard and "
                "mouse -- for everyone on this computer.", sizeof g_page_desc_text);
        remote_load();
        relayout_page();
        ulogf("settings: page Remote Desktop slots 0 advanced 0 captions 0 disabled 0\n");
    } else if (node_id == NODE_STARTUP) {
        g_show_adapters = 0;
        g_show_remote = 0;
        g_show_sysinfo = 0;
        g_show_startup = 1;
        g_page_group = -1;
        g_slot_count = 0;
        page_heading("System", "Boot menu");
        strlcpy(g_page_desc_text, "GRUB's boot menu on this machine. Changes are saved at once.",
                sizeof g_page_desc_text);
        startup_load();
        relayout_page();
        ulogf("settings: page Boot menu slots 0 advanced 0 captions 0 disabled 0\n");
    } else if (node_id == NODE_SYSINFO) {
        g_show_adapters = 0;
        g_show_remote = 0;
        g_show_startup = 0;
        g_show_sysinfo = 1;
        g_page_group = -1;
        g_slot_count = 0;
        page_heading("About", "System Information");
        strlcpy(g_page_desc_text, "This computer, its hardware and the system it runs",
                sizeof g_page_desc_text);
        sysinfo_load();
        relayout_page();
        // Reported like any other page, or a test that opened it has
        // nothing to confirm it by.
        ulogf("settings: page System Information slots 0 advanced 0 captions 0 disabled 0\n");
    } else if (node_id >= NODE_GROUP_BASE) {
        open_group(node_id - NODE_GROUP_BASE);
    }
    // A PAGE OPENS AT ITS TOP, as Windows 11's and KDE's do; the scroll
    // view only clamps the last page's offset, and a long page left
    // scrolled hid the next one's first cards above the view.
    uui_scrollview_set_offset(&PAGE_SCROLL, 0);
    // A hidden page opened by name stayed listed only while it was open.
    if (was >= 0 && was < g_group_count && !group_shown(was)) {
        rebuild_sidebar();
        report_rows();
    }
}

// LEAVING A PAGE WITH CHANGES ASKS -- Apply, Discard or stay -- which is
// KDE's System Settings prompt. Silently discarding was the old rule, and
// a change vanishing with only a status line to say so is how a user
// learns not to trust the app. `node` is where to go, or -1 to quit.
enum { ASK_APPLY = 1, ASK_DISCARD, ASK_STAY };
static int g_pending_node = -1, g_pending_quit;
static char g_ask_line[2][SETTING_ABI_LABEL_MAX + 48];
static const char *g_ask_rows[2];

static void ask_leave(struct uapp *a, int node) {
    g_pending_node = node;
    g_pending_quit = node < 0;
    int n = page_changes();
    snprintf(g_ask_line[0], sizeof g_ask_line[0], "%d change%s on %s %s not applied.",
             n, n == 1 ? "" : "s", g_page_title_text, n == 1 ? "is" : "are");
    snprintf(g_ask_line[1], sizeof g_ask_line[1], "Apply %s before leaving?",
             n == 1 ? "it" : "them");
    g_ask_rows[0] = g_ask_line[0];
    g_ask_rows[1] = g_ask_line[1];
    static const struct uui_dialog_button btns[] = {
        { "Apply", ASK_APPLY, 0 }, { "Discard", ASK_DISCARD, 0 }, { "Cancel", ASK_STAY, 0 },
    };
    uui_dialog_set_bounds(&g_ask, 0, 0, uapp_width(a), uapp_height(a));
    uui_dialog_open(&g_ask, "Unapplied changes", g_ask_rows, 2, btns, 3, 0, ASK_STAY);
    ulogf("settings: ask leave %s changes %d\n", g_pending_quit ? "quit" : "page", n);
}

static void leave(struct uapp *a) {
    if (g_pending_quit) { uapp_quit(a, 0); return; }
    navigate(g_pending_node);
}

static int on_close(struct uapp *a) {
    if (uapp_question_open(a)) return 0;   // its answer decides (uapp_desc.on_close)
    if (!page_dirty()) { kbd_shutdown(); snd_shutdown(); return 1; }
    ask_leave(a, -1);
    uapp_redraw(a);
    return 0;
}

// The search box changed: filter the sidebar AT ONCE (in memory -- see
// set_registry.c's g_choices). If the open page no longer matches and
// nothing is staged on it, the first match opens -- but only once typing
// PAUSES: opening a page reads every setting on it, and doing that per
// letter is what stalled the box. The tick runs short until it has.
#define SEARCH_OPEN_MS 300
static unsigned long long g_search_open_at;   // sys_monotonic_ns(), 0 = none due
static int g_search_target = -1;              // the match to open then

static void search_changed(void) {
    const char *q = uui_textbox_text(&g_search);
    if (!strcmp(q, g_filter)) return;
    strlcpy(g_filter, q, sizeof g_filter);
    rebuild_sidebar();
    // The open page while it is still listed; else the first row, and a
    // category's row means its first page.
    int sel = uui_sidebar_selected_id(&g_tree);
    if (sel >= NODE_CATEGORY_BASE && sel < NODE_GROUP_BASE)
        sel = category_first_page(node_category(sel));
    g_search_target = -1;
    if (sel >= 0 && sel != g_page_node && !page_dirty()) {
        g_search_target = sel;
        g_search_open_at = sys_monotonic_ns() + SEARCH_OPEN_MS * 1000000ull;
        if (g_app) uapp_set_tick(g_app, SEARCH_OPEN_MS / 3);
    }
    if (g_page_node >= 0) uui_sidebar_select_id(&g_tree, g_page_node);
    ulogf("settings: filter \"%s\" rows %d\n", g_filter, g_node_count);
    report_rows();
}

// The paused search's first match, opened from the tick. 1 if it did.
static int search_open_due(void) {
    if (!g_search_open_at || sys_monotonic_ns() < g_search_open_at) return 0;
    g_search_open_at = 0;
    if (g_app) uapp_set_tick(g_app, SETTINGS_TICK_MS);
    int to = g_search_target;
    g_search_target = -1;
    if (to < 0 || to == g_page_node || page_dirty()) return 0;
    navigate(to);
    return 1;
}

// The sidebar's width, re-derived from the divider whenever the body
// could have moved. The track leaves out the layout's own margins and
// the two gaps around the band, which belong to neither child.
static void apply_split(struct uapp *a) {
    int m = uui_layout_margin(&BODY_LAYOUT), g = uui_layout_gap(&BODY_LAYOUT);
    int lo = BODY_LAYOUT.x + m;
    int hi = lo + BODY_LAYOUT.w - 2 * m - 2 * g;
    uui_splitter_set_track(&g_side_split, lo, hi,
                            ugfx_char_w() * 10, ugfx_char_w() * 24);
    ITEMS_BODY[0].main_size = uui_splitter_before(&g_side_split);
    uui_layout_run(&LAYOUT, 0, 0, uapp_width(a), uapp_height(a));
    uui_dialog_set_bounds(&g_ask, 0, 0, uapp_width(a), uapp_height(a));
}

static void save_split(void) {
    char v[12];
    snprintf(v, sizeof v, "%d", uui_splitter_frac(&g_side_split));
    uconf_set(SETTINGS_CONF, "sidebar", v);
}

static void on_widget(struct uapp *a, int id, int reason) {
    // COMMIT ON RELEASE (docs/gui-guidelines.md), and a KEY is a deliberate
    // act too; a motion never stages -- hovering across a list once wrote
    // /etc on every pixel. The divider is the exception: it follows the
    // drag live, and only its /etc write waits for the release.
    // A SLIDER'S READOUT FOLLOWS THE DRAG; its value stages on release.
    if (id >= ID_CONTROL_BASE && id < ID_CONTROL_BASE + PAGE_MAX && reason == UUI_REASON_MOTION &&
        g_slot[id - ID_CONTROL_BASE].kind == CTRL_SCALE) {
        scale_text(&g_slot[id - ID_CONTROL_BASE]);
        uapp_redraw(a);
        return;
    }
    if (id != ID_SIDE_SPLIT &&
        reason != UUI_REASON_RELEASE && reason != UUI_REASON_KEY) return;

    if (id >= ID_CONTROL_BASE && id < ID_CONTROL_BASE + PAGE_MAX) {
        if (control_changed(id - ID_CONTROL_BASE)) relayout_page();
        uapp_redraw(a);
        return;
    }
    if (kbd_on_widget(a, id)) { uapp_redraw(a); return; }
    if (notify_on_widget(id)) { relayout_page(); uapp_redraw(a); return; }
    if (bootmode_on_widget(id)) { relayout_page(); uapp_redraw(a); return; }
    if (snd_on_widget(a, id)) { uapp_redraw(a); return; }
    if (adapters_on_widget(id)) { relayout_page(); uapp_redraw(a); return; }
    if (remote_on_widget(id)) { relayout_page(); uapp_redraw(a); return; }
    if (users_on_widget(id)) { relayout_page(); uapp_redraw(a); return; }

    switch (id) {
    case ID_SIDE_SPLIT:
        apply_split(a);
        if (reason == UUI_REASON_RELEASE) save_split();
        break;
    case ID_SEARCH:
        search_changed();
        break;
    case ID_CRUMB: {
        // THE PARENT IN THE BREADCRUMB opens its category's first page,
        // as its sidebar row does -- asking first when a change is staged.
        if (!g_page_crumb.activated) break;   // a press dragged off
        g_page_crumb.activated = 0;
        int to = category_first_page(g_page_crumb_text);
        if (to < 0 || to == g_page_node) break;
        if (page_dirty()) { ask_leave(a, to); break; }
        navigate(to);
        break;
    }
    case ID_TREE: {
        // The sidebar hands back the APP's id, not a row.
        int to = uui_sidebar_selected_id(&g_tree);
        int act = g_tree.activated;
        g_tree.activated = 0;
        // A CATEGORY'S ROW OPENS ITS FIRST PAGE -- except one the arrow
        // keys merely arrive at while it is open, so Up can walk past it
        // to the category above (Enter still opens it).
        if (to >= NODE_CATEGORY_BASE && to < NODE_GROUP_BASE) {
            const char *cat = node_category(to);
            if (reason == UUI_REASON_KEY && !act && !strcmp(cat, g_open_cat)) break;
            to = category_first_page(cat);
        }
        if (to < 0 || to == g_page_node) {
            uui_sidebar_select_id(&g_tree, g_page_node);
            break;
        }
        if (page_dirty()) {
            // The selection stays on the page being left until answered.
            uui_sidebar_select_id(&g_tree, g_page_node);
            ask_leave(a, to);
            break;
        }
        navigate(to);
        break;
    }
    case ID_ASK: {
        int code = uui_dialog_take_code(&g_ask);   // -1 on every press
        if (code == ASK_APPLY) {
            if (apply_page()) leave(a);
        } else if (code == ASK_DISCARD) {
            leave(a);
        }
        break;
    }
    case ID_SU_DEFAULT:
    case ID_SU_TIMEOUT:
    case ID_SU_NEXT:
        startup_changed(id);
        break;
    case ID_SI_DEBUG:
        g_show_debug = g_si_debug_cb.checked;
        uconf_set(SETTINGS_CONF, "show_debug", g_show_debug ? "1" : "0");
        rebuild_sidebar();
        ulogf("settings: show_debug %d rows %d\n", g_show_debug, g_node_count);
        report_rows();
        break;
    case ID_ADVANCED:
        if (g_show_advanced == g_advanced_exp.open) break;
        g_show_advanced = g_advanced_exp.open;
        if (g_page_group >= 0) open_group(g_page_group);
        break;
    default:
        break;
    }
    uapp_redraw(a);
}

// The buttons: the Apply bar's Reset and Apply, and the page's own (Test,
// Settings..., Change..., System Information's two). Their codes are their
// ids.
static void on_action(struct uapp *a, int code) {
    if (kbd_on_action(a, code)) { uapp_redraw(a); return; }
    if (bootmode_on_action(code)) { relayout_page(); uapp_redraw(a); return; }
    if (snd_on_action(a, code)) { uapp_redraw(a); return; }
    if (theme_on_action(a, code)) { uapp_redraw(a); return; }
    if (adapters_on_action(code)) { relayout_page(); uapp_redraw(a); return; }
    if (remote_on_action(code)) { relayout_page(); uapp_redraw(a); return; }
    if (users_on_action(code)) { relayout_page(); uapp_redraw(a); return; }
    switch (code) {
    case ID_RESET:
        if (page_dirty() && g_show_remote) {
            remote_load();
            relayout_page();
            strlcpy(g_status, "Changes discarded", sizeof g_status);
            ulogf("settings: reset\n");
        } else if (page_dirty() && g_page_group >= 0) {
            open_group(g_page_group);
            strlcpy(g_status, "Changes discarded", sizeof g_status);
            ulogf("settings: reset\n");
        }
        break;
    case ID_APPLY:
        apply_page();
        break;
    case ID_SI_COPY:
        strlcpy(g_status, sysinfo_copy() ? "Copied to the clipboard"
                                         : "Could not copy -- the clipboard refused it",
                sizeof g_status);
        break;
    case ID_SI_DEVMGR:
        sys_spawn("/bin/wm/system/devmgr", 0, -1);
        break;
    case ID_SI_RENAME:
        sysinfo_rename_open(a);
        return;
    case ID_SU_OPEN:
        sys_spawn("/bin/wm/system/bootmgr", 0, -1);
        break;
    case ID_SU_FBS_NOW:
    case ID_SU_FBS_AGAIN:
        startup_fbs(code);
        break;
    case ID_OPTS:
        open_options_dialog(a);
        return;
    case ID_CLOCK_CHANGE:
        clock_open_dialog(a);
        return;
    case ID_TEST: {
        // The saver AS STAGED -- previewing what is on disk would answer a
        // question nobody asked.
        const char *name = 0;
        for (int i = 0; i < g_slot_count && !name; i++) {
            struct slot *sl = &g_slot[i];
            if (sl->setting >= 0 && strcmp(g_name[sl->setting], OWNER_SAVER) == 0)
                name = staged_value(sl);
        }
        if (!name || !name[0]) break;
        // THE STAGED OPTIONS ARE WRITTEN FIRST -- the one place this page
        // commits unasked. A saver reads its file at startup, so a Test
        // that skipped this would preview the options you did NOT pick.
        int wrote = 0;
        for (int i = 0; i < g_slot_count; i++)
            if (commit_option(&g_slot[i]) > 0) wrote++;
        char path[128];
        snprintf(path, sizeof path, "%s/%s", SCREENSAVER_DIR, name);
        int pid = sys_spawn(path, 0, -1);
        if (pid > 0 && wrote)
            snprintf(g_status, sizeof g_status, "Testing %s -- %d option(s) saved", name, wrote);
        else if (pid > 0) snprintf(g_status, sizeof g_status, "Testing %s", name);
        else snprintf(g_status, sizeof g_status, "Could not start %s", name);
        ulogf("settings: screensaver test %s pid %d options %d\n", name, pid, wrote);
        break;
    }
    case ID_KEYS_RESTORE:
        keys_restore_all();
        relayout_page();
        ulogf("settings: shortcuts restored\n");
        break;
    default:
        break;
    }
    uapp_redraw(a);
}

// WHERE EACH CONTROL ENDED UP, whenever one MOVES -- a page change and a scroll alike. A control
// below the fold is unreachable to a test that does not know where it went. Reported from
// on_draw_over, AFTER the widgets: a gliding page places its children as it draws them, so a
// report from on_draw gave the frame before's rects -- and none at all for a glide's last step.
// Gated by the layout log (off by default): each scroll step writes a
// line per control.
static void report_controls(void) {
    if (!uapp_layout_log_on()) return;
    int moved = g_slot_count != g_last_reported_count;
    for (int i = 0; i < g_slot_count && !moved; i++) {
        int x, y, w, hh;
        slot_rect(&g_slot[i], &x, &y, &w, &hh);
        if (y != g_last_y[i]) moved = 1;
    }
    if (!moved) return;
    g_last_reported_count = g_slot_count;
    for (int i = 0; i < g_slot_count; i++) {
        struct slot *sl = &g_slot[i];
        const char *nm = sl->setting >= 0 ? g_name[sl->setting] : "-";
        int x, y, w, hh;
        slot_rect(sl, &x, &y, &w, &hh);
        g_last_y[i] = y;
        // The description's ROW COUNT: the only observable difference
        // between wrapped and truncated prose.
        ulogf("settings: prose %d %s rows %d width %d text %d\n", i, nm,
              sl->row.desc_rows, uui_setting_row_text_w(&sl->row),
              sl->setting >= 0 ? ugfx_text_width(g_desc[sl->setting]) : 0);
        ulogf("settings: card %d %s %d %d %d %d stacked %d\n", i, nm,
              sl->row.x, sl->row.y, sl->row.w, sl->row.h,
              sl->row.stacked || sl->row.stacked_auto);
        ulogf("settings: control %d %s %d %d %d %d rows %d kind %s\n", i, nm,
              x, y, w, hh, sl->choice_count, slot_kind_name(sl));
        ulogf("settings: enabled %d %s %d\n", i, nm, slot_disabled(sl) ? 0 : 1);
        // A gallery's CARDS, each with its label: what a test clicks.
        for (int c = 0; sl->kind == CTRL_GALLERY && c < sl->gallery.count; c++) {
            int cx, cy, cw, ch;
            uui_gallery_card_rect(&sl->gallery, c, &cx, &cy, &cw, &ch);
            ulogf("settings: gallery %d %s card %d %d %d %d %d tile %d shown %s\n", i, nm, c,
                  cx, cy, cw, ch, sl->gallery.draw_tile != 0, sl->choice[c]);
        }
        // A shortcut's keycaps and buttons, each by name: what a test clicks.
        if (sl->kind == CTRL_KEYCAP) uapp_log_widget(g_app, "settings", nm, &uui_keylist_ops, &sl->keys);
        // What is stored and what is shown, side by side; `shown` LAST,
        // since it may contain spaces.
        if (sl->kind != CTRL_SPIN && sl->kind != CTRL_TEXT && sl->kind != CTRL_KEYCAP &&
            sl->staged >= 0 && sl->staged < sl->choice_count)
            ulogf("settings: choice %d %s raw %s shown %s\n", i, nm,
                  sl->choice_raw[sl->staged], sl->choice[sl->staged]);
    }
    ulogf("settings: test_button %d %d %d %d shown %d\n",
          g_test_btn.x, g_test_btn.y, g_test_btn.w, g_test_btn.h, g_test_has);
    ulogf("settings: opts_button %d %d %d %d opts %d\n",
          g_opts_btn.x, g_opts_btn.y, g_opts_btn.w, g_opts_btn.h, g_saver.opt_count);
    ulogf("settings: advanced_toggle %d %d %d %d shown %d open %d head %d rows %d\n",
          g_advanced_exp.x, g_advanced_exp.y, g_advanced_exp.w, g_advanced_exp.h,
          g_advanced_has, g_advanced_exp.open, g_advanced_exp.head_h, g_advanced_exp.body.count);
}

// Painted OVER the widgets -- the scroll view fills its rect, so the two
// things this app draws itself (System Information, the empty-registry
// notice) would otherwise be covered. Positioned under the title the
// LAYOUT placed, never from the page's own top.
static void on_draw_over(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = uapp_surface(d);
    int pad = ugfx_char_w();
    if (g_setting_count == 0 && !g_show_sysinfo)
        ugfx_draw_string_clipped(s, PAGE_SCROLL.x + pad, PAGE_SCROLL.y + pad, PAGE_SCROLL.w - 2 * pad,
                                  "No settings are registered.", UTHEME_TEXT, UTHEME_PANEL_BG);
    // Over the page's foot, above the Apply bar when that is showing.
    if (g_toast.shown) {
        int foot = ROOT[ROOT_BAR].hidden ? PAGE_SCROLL.y + PAGE_SCROLL.h : g_bar.y;
        if (uui_toast_draw(s, &g_toast, PAGE_SCROLL.x, PAGE_SCROLL.y, PAGE_SCROLL.w,
                           foot - PAGE_SCROLL.y - pad / 2, sys_monotonic_ns()))
            uapp_redraw(a);
    }
    report_controls();
}

// THE APPLY BAR is there while something is staged or a machine-wide
// Apply waits on its prompt, centred over the page's foot at its natural
// width (narrowed to the page when that is less). What last happened goes
// up as a toast and is consumed.
static void update_bar(struct uapp *a) {
    int n = page_changes(), adm = page_admin_changes(), wait = page_admin_pending();
    if (wait) strlcpy(g_bar_text, "Asking for administrator rights...", sizeof g_bar_text);
    else snprintf(g_bar_text, sizeof g_bar_text, "%d change%s not applied%s",
                  n, n == 1 ? "" : "s", adm ? " -- for everyone on this computer" : "");
    g_reset.disabled = g_apply.disabled = !n || wait;
    // "Apply..." when it asks for administrator rights first (Windows' shield
    // buttons say so with the shield; the ellipsis is a further step).
    g_apply.label = adm ? "Apply..." : "Apply";
    int show = n > 0 || wait;
    if (ROOT[ROOT_BAR].hidden == show) {
        ROOT[ROOT_BAR].hidden = !show;
        ulogf("settings: apply bar %s\n", show ? "shown" : "hidden");
    }
    page_bar_room(show);
    if (show) {
        int bw, bh;
        uui_changebar_ops.natural_size(&g_bar, &bw, &bh);
        if (bw > PAGE_SCROLL.w) bw = PAGE_SCROLL.w;
        uui_changebar_ops.set_geometry(&g_bar, PAGE_SCROLL.x + (PAGE_SCROLL.w - bw) / 2,
                                       PAGE_SCROLL.y + PAGE_SCROLL.h - bh, bw, bh);
    }
    if (wait && !strcmp(g_status, g_bar_text)) g_status[0] = '\0';   // the bar says it already
    if (g_status[0]) {
        uui_toast_show(&g_toast, g_status, uui_anim_ms(150), sys_monotonic_ns());
        ulogf("settings: toast %s\n", g_status);
        g_status[0] = '\0';
        g_toast_until = sys_monotonic_ns() + TOAST_NS;
        uapp_redraw(a);
    }
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    (void)d;
    update_bar(a);
    uapp_log_layout(a, "settings");   // search, tree, split, page, reset, apply
    // Fit the cards at the width they were laid out at, again whenever
    // that width CHANGES (a resize) -- and not on a steady frame, which
    // would relayout under the user and lose the scroll position.
    // The cards' width and the header description's: either can move.
    int fit_w = (g_slot_count > 0 ? g_slot[0].row.w : PAGE_SCROLL.w) + g_page_desc.w;
    //
    // ONE MORE FRAME AFTER ANY FIT, changed or not: this frame's layout
    // runs AFTER on_draw and can move the width again (the page gaining a
    // scrollbar), and a fit that asked for no frame would never see it.
    if (fit_w > 0 && (!g_prose_fitted || fit_w != g_prose_fit_w)) {
        g_prose_fitted = 1;
        g_prose_fit_w = fit_w;
        refit_prose();
        uapp_redraw(a);
    }
    // THE HEADER'S PARTS TAKE NO ROOM WHEN THEY HAVE NOTHING TO SAY, and
    // the description as many rows as it wraps to -- the window's layout
    // run again when either moves, since the page's relayout leaves the
    // header where it was.
    static int last_desc_rows = -1;
    int no_crumb = !g_page_crumb_text[0], no_desc = !g_page_desc_text[0];
    int no_keys = !keys_on_page();
    // GREYED, not hidden, while every shortcut is already its default.
    int keys_default = !no_keys && keys_all_default();
    if (g_keys_restore.disabled != keys_default) {
        g_keys_restore.disabled = keys_default;
        uapp_redraw(a);
    }
    if (ITEMS_HEADLINE[0].hidden != no_crumb || ITEMS_RIGHT[1].hidden != no_desc ||
        ITEMS_HEADLINE[3].hidden != no_keys || g_page_desc.rows != last_desc_rows) {
        ITEMS_HEADLINE[3].hidden = no_keys;
        ITEMS_HEADLINE[0].hidden = ITEMS_HEADLINE[1].hidden = no_crumb;
        ITEMS_RIGHT[1].hidden = no_desc;
        last_desc_rows = g_page_desc.rows;
        apply_split(a);
        uapp_redraw(a);
    }
    // NOTHING IS PAINTED HERE: on_draw runs BEFORE the widgets, which
    // would cover it. What must appear on top is on_draw_over's.

    // TAB SCROLLS THE PAGE TO WHAT IT FOCUSED -- the whole card, not just
    // its control -- once per focus change, so the wheel is still free
    // to scroll away from it afterwards.
    static int last_focus = -1;
    if (PAGE_FOCUS.current != last_focus) {
        last_focus = PAGE_FOCUS.current;
        const struct uui_focusable *f = last_focus >= FOCUS_LEAD &&
            last_focus < PAGE_FOCUS.count ? &PAGE_FOCUS.items[last_focus] : 0;
        int x = 0, y = 0, w = 0, h = 0;
        if (f && f->ops->bounds) f->ops->bounds(f->widget, &x, &y, &w, &h);
        for (int i = 0; f && i < g_slot_count; i++)
            if (g_slot[i].row.control.widget == f->widget ||
                (g_slot[i].kind == CTRL_SCALE && &g_slot[i].scale == f->widget)) {   // a slider's row holds its layout
                y = g_slot[i].row.y;
                h = g_slot[i].row.h;
            }
        // CLEAR OF THE APPLY BAR, which floats over the page's foot.
        if (h > 0 && !ROOT[ROOT_BAR].hidden) h += g_bar.h;
        if (f && f->widget != &g_reset && f->widget != &g_apply && h > 0 &&
            uui_scrollview_reveal(&PAGE_SCROLL, y, h))
            uapp_redraw(a);
    }

    // Where the sidebar is scrolled to, on a CHANGE -- nothing else says.
    // The row count too: the debugging pages change it without a scroll.
    // And once after every reload, changed or not: a test that changed a
    // setting waits for this line, and the line from before the reload
    // reads the same until the frame after it has been drawn.
    static int last_top = -1, last_rows = -1;
    if (g_tree.top != last_top || g_node_count != last_rows || g_report_sidebar) {
        g_report_sidebar = 0;
        last_top = g_tree.top;
        last_rows = g_node_count;
        ulogf("settings: sidebar top %d visible %d rows %d\n", g_tree.top,
              uui_sidebar_visible_rows(&g_tree), g_node_count);
    }

    static int last_debug_y = -1;
    if (g_show_sysinfo && g_si_debug_cb.y != last_debug_y) {
        last_debug_y = g_si_debug_cb.y;
        ulogf("settings: debug_toggle %d %d %d %d checked %d\n", g_si_debug_cb.x,
              g_si_debug_cb.y, g_si_debug_cb.w, g_si_debug_cb.h, g_si_debug_cb.checked);
    }

    // The bar's buttons move when it appears and when the WINDOW changes
    // size -- the WM fits a new window into the work area after it opens --
    // so they are re-reported then, not only from on_open().
    static int last_apply_x = -1, last_apply_y = -1;
    if (!ROOT[ROOT_BAR].hidden && (g_apply.x != last_apply_x || g_apply.y != last_apply_y)) {
        last_apply_x = g_apply.x;
        last_apply_y = g_apply.y;
        uapp_logf_layout("settings: layout button apply %d %d %d %d\n",
                         g_apply.x, g_apply.y, g_apply.w, g_apply.h);
        uapp_logf_layout("settings: layout button reset %d %d %d %d\n",
                         g_reset.x, g_reset.y, g_reset.w, g_reset.h);
    }
}

// The divider is a FRACTION, so re-derive the pin whenever the room
// changes -- a font change too, since every natural size is the cell's.
static void on_resize(struct uapp *a, int w, int h) {
    (void)w; (void)h;
    apply_split(a);
}

static void on_font(struct uapp *a) {
    ugfx_font_title();   // the header's labels hold this font: made again in place, at the new size
    slot_size_follow();
    apply_split(a);
}

// Every visible sidebar row, with the y a click should land on --
// reported by the app, not re-derived in Python. `depth` is 0 for a
// category's row and 1 for a page under one; the label is LAST, since it
// may hold spaces. Then each category row's chevron -- `open` 1 listing
// its pages, 0 not, -1 none -- and every page of every category, listed
// or not, so a test can find which category to open for a page.
static void report_rows(void) {
    int rh = uui_sidebar_row_h(&g_tree);
    for (int r = 0; r < g_node_count; r++)
        ulogf("settings: row %d id %d y %d depth %d %s\n",
              r, g_nodes[r].id, g_tree.y + r * rh + rh / 2,
              g_nodes[r].kind == UUI_SIDEBAR_ITEM ? 1 : 0,
              g_nodes[r].label ? g_nodes[r].label : "-");
    for (int r = 0; r < g_node_count; r++)
        if (g_nodes[r].kind == UUI_SIDEBAR_TOP)
            ulogf("settings: rowstate %d open %d\n", r,
                  g_nodes[r].expander ? g_nodes[r].expander == UUI_SIDEBAR_EXPANDED : -1);
    int ids[64];
    const char *labels[64];
    for (int c = 0; c < g_navcat_count; c++) {
        int n = category_pages(g_navcat[c], ids, labels, 64);
        for (int k = 0; k < n && k < 64; k++)
            ulogf("settings: navpage id %d in %s | %s\n", ids[k], g_navcat[c], labels[k]);
    }
}

static void on_open(struct uapp *a) {
    g_app = a;
    apply_split(a);
    // Facts for tools/: a layout is a number a test can read.
    ulogf("settings: settings %d\n", g_setting_count);
    ulogf("settings: categories %d\n", g_cat_count);
    ulogf("settings: groups %d\n", g_group_count);
    ulogf("settings: nodes %d\n", g_node_count);
    uapp_logf_layout("settings: layout button apply %d %d %d %d\n",
                     g_apply.x, g_apply.y, g_apply.w, g_apply.h);
    uapp_logf_layout("settings: layout button reset %d %d %d %d\n",
                     g_reset.x, g_reset.y, g_reset.w, g_reset.h);
    report_rows();
}

// `settings <qualified name>` opens on the page that setting is on --
// the tray calendar's "Date & time settings..." passes system.timezone.
// A NAME, not a page title, so renaming a page cannot break the link.
static const char *g_open_setting;
// `--find TEXT`: opened with TEXT in the find box, as Start's
// "open them in System Settings" row asks.
static const char *g_open_find;

static int group_of_setting(const char *name) {
    for (int i = 0; i < g_setting_count; i++) {
        if (strcmp(g_name[i], name) != 0) continue;
        for (int g = 0; g < g_group_count; g++)
            if (!strcmp(g_group_cat[g], g_cat_of[i]) && !strcmp(g_group_key[g], group_key_of(i)))
                return g;
    }
    return -1;
}

// The page `name` opens: a setting's, or one of the pages that hold none. -1: there is none.
static int node_of_setting(const char *name) {
    static const struct { const char *name; int node; } PAGES[] = {
        { "bootmenu", NODE_STARTUP }, { "adapters", NODE_ADAPTERS }, { "remotedesktop", NODE_REMOTE },
    };
    for (unsigned i = 0; i < sizeof PAGES / sizeof PAGES[0]; i++)
        if (!strcmp(name, PAGES[i].name)) return PAGES[i].node;
    int g = group_of_setting(name);
    return g >= 0 ? NODE_GROUP_BASE + g : -1;
}

// `settings NAME` or `settings --find TEXT` again, with this window open: as if chosen in the sidebar or typed.
#define ASK_FIND "--find "                       // before the text, in uapp_desc.ask
static void on_asked(struct uapp *a, const char *what) {
    if (uapp_question_open(a)) return;
    int find = !strncmp(what, ASK_FIND, sizeof ASK_FIND - 1);
    uui_textbox_set_text(&g_search, find ? what + sizeof ASK_FIND - 1 : "");
    search_changed();
    if (find) return;
    g_search_open_at = 0;                        // no match to open: the page asked for is
    g_search_target = -1;
    uapp_set_tick(a, SETTINGS_TICK_MS);
    int to = node_of_setting(what);
    if (to < 0 || to == g_page_node) return;
    if (page_dirty()) { ask_leave(a, to); return; }
    if (to >= NODE_GROUP_BASE && !group_shown(to - NODE_GROUP_BASE)) {   // a hidden page is listed while it is open
        g_page_group = to - NODE_GROUP_BASE;
        rebuild_sidebar();
    }
    navigate(to);
}

static void on_size(int *w, int *h) {
    // One cell's margin, half at the window edge and half inside the page.
    LAYOUT.margin      = ugfx_char_w() / 2;
    PAGE_LAYOUT.margin = ugfx_char_w() - ugfx_char_w() / 2;

    // THE REGISTRY IS READ HERE: on_size is the first hook with a font and
    // it runs BEFORE the layout, which sizes each widget from its natural
    // size. Guarded, because it runs again on every resize.
    if (!g_loaded) {
        g_loaded = 1;
        reload_settings();
        // The sidebar has already chosen its first ITEM (row 0 is a
        // heading, which names no page).
        int to = g_open_setting ? node_of_setting(g_open_setting) : -1;
        if (to >= 0) {
            // Listed while open even when it is a hidden debugging page.
            if (to >= NODE_GROUP_BASE) g_page_group = to - NODE_GROUP_BASE;
            strlcpy(g_open_cat, node_category(to), sizeof g_open_cat);
            rebuild_sidebar();
            uui_sidebar_select_id(&g_tree, to);
        }
        // FOUND BEFORE THE FIRST PAGE OPENS, so the page shown is the
        // first match rather than the default one, waiting on a pause in
        // typing that is not coming.
        if (g_open_find) {
            uui_textbox_set_text(&g_search, g_open_find);
            search_changed();
            g_search_open_at = 0;
            g_search_target = -1;
            if (g_app) uapp_set_tick(g_app, SETTINGS_TICK_MS);
        }
        // The first row is a category's; its first page is the one opened.
        int first = uui_sidebar_selected_id(&g_tree);
        if (first >= NODE_CATEGORY_BASE && first < NODE_GROUP_BASE)
            first = category_first_page(node_category(first));
        if (g_node_count > 0 && first >= 0) navigate(first);
    }
    // Font-derived, so HERE rather than in main(): ugfx_char_h() is 0
    // until uapp_run() has fetched the font.
    g_si_debug_cb.size = ugfx_char_h();
    // THE WHOLE BREADCRUMB AT TITLE SIZE (Windows 11's): the parent a
    // muted link, the chevron in the same face's height.
    g_page_title.font = ugfx_font_title();
    g_page_crumb.font = ugfx_font_title();
    {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
        g_crumb_chev.w = ugfx_char_h();
        g_crumb_chev.h = ugfx_char_h();
        ugfx_set_font(was);
    }

    // Wide enough for a card's text beside its control, tall enough that
    // the densest page opens without scrolling past its first cards.
    *w = ugfx_char_w() * 64;
    *h = ugfx_char_h() * 44;
}

// The breadcrumb's ">" between the category and the page's name.
static void draw_crumb_chevron(struct ugfx_surface *s, const struct uui_custom *c) {
    if (g_page_crumb_text[0])
        uui_draw_chevron(s, c->x + c->w / 2, c->y + c->h / 2, c->h / 3, 0,
                         utheme_current()->text_muted);
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--find")) g_open_find = argv[2];
    else if (argc > 1) g_open_setting = argv[1];
    char *ask = 0;
    if (g_open_find && asprintf(&ask, ASK_FIND "%s", g_open_find) < 0) ask = 0;
    uui_sidebar_init(&g_tree, 0, 0, 0, 0, g_nodes, 0);
    g_tree.bg = UUI_ROLE(panel_bg);
    g_tree.fg = UUI_ROLE(text);
    // Windows 11 Settings' navigation: the page you are on a soft fill
    // with the accent pill at its edge.
    g_tree.navview = 1;
    g_tree.enter_activates = 1;   // Enter opens a category or page

    uui_textbox_init(&g_search, "");
    g_search.placeholder = "Find a setting";

    uui_label_init(&g_page_title, g_page_title_text);
    uui_link_init(&g_page_crumb, g_page_crumb_text);
    g_crumb_chev = (struct uui_custom){ .draw = draw_crumb_chevron };
    uui_label_init(&g_page_desc, g_page_desc_text);
    g_page_desc.dim = 1;
    uui_label_set_wrap(&g_page_desc, 1); // grown per text by fit_rows()
    for (int i = 0; i < PAGE_MAX; i++) {
        g_slot[i].setting = -1;
        g_slot[i].radio.cols = 1;
        g_slot[i].radio.selected = -1;
        g_slot[i].radio.hovered = -1;
        g_slot[i].radio.bg = UUI_COLOR_UNSET;
        g_slot[i].radio.fg = UUI_ROLE(text);
        uui_dropdown_init(&g_slot[i].combo, 0, 0, 0, 0, 0, 0);
        uui_slider_init(&g_slot[i].slider, 0, 0);
        g_slot[i].slider.bg = UUI_COLOR_UNSET;
        g_slot[i].slider.fg = UUI_ROLE(text);
    }
    uui_button_set(&g_test_btn, "Test", ID_TEST);
    uui_button_set(&g_opts_btn, "Settings...", ID_OPTS);
    uui_button_set(&g_opts_ok, "OK", ID_OPTS_OK);
    uui_button_set(&g_opts_cancel, "Cancel", ID_OPTS_CANCEL);
    uui_expander_init(&g_advanced_exp, "Advanced", 0, 0);
    uui_dialog_init(&g_ask);
    sysinfo_init();
    clock_init();
    kbd_init();
    notify_init();
    bootmode_init();
    adapters_init();
    remote_init();
    users_init();
    snd_init();
    startup_init();

    // Apply is the PRIMARY action, so it wears the accent.
    uui_button_set(&g_reset, "Reset", ID_RESET);
    uui_button_set(&g_apply, "Apply", ID_APPLY);
    uui_button_set_default(&g_apply, 1);
    uui_changebar_init(&g_bar, g_bar_text,
                       (struct uui_item)UUI_ITEM(button, g_reset, "reset",
                                          .id = ID_RESET),
                       (struct uui_item)UUI_ITEM(button, g_apply, "apply",
                                          .id = ID_APPLY));
    g_toast.style = UUI_TOAST_PILL;

    PAGE_LAYOUT = (struct uui_layout){ .dir = UUI_COLUMN, .items = PAGE, .count = 0 };
    relayout_page();
    uui_scrollview_init(&PAGE_SCROLL, &PAGE_LAYOUT);
    // The page on the window's own ground, its cards white (mockup A).
    PAGE_SCROLL.bg = UUI_ROLE(panel_bg);
    uui_scrollview_set_preferred_rows(&PAGE_SCROLL, 14);

    ITEMS_LEFT[0] = (struct uui_item)UUI_ITEM(textbox, g_search, "search",
                                       .id = ID_SEARCH, .flags = UUI_FILL_W);
    ITEMS_LEFT[1] = (struct uui_item)UUI_ITEM(sidebar, g_tree, "tree",
                                       .id = ID_TREE, .flags = UUI_FILL_W | UUI_FILL_H);
    LEFT_LAYOUT = (struct uui_layout){ .dir = UUI_COLUMN, .items = ITEMS_LEFT, .count = 2 };

    ITEMS_BODY[0] = (struct uui_item)UUI_ITEM(layout, LEFT_LAYOUT, 0,
                                       .flags = UUI_FILL_H);
    ITEMS_BODY[1] = (struct uui_item)UUI_ITEM(splitter, g_side_split, "split",
                                       .id = ID_SIDE_SPLIT, .flags = UUI_FILL_H);
    // The header over the page: crumb, chevron and title in a row, the
    // description under them. Hidden pieces take no room (a category of
    // one page has no crumb).
    ITEMS_HEADLINE[0] = (struct uui_item)UUI_ITEM(link, g_page_crumb, "crumb",
                                           .id = ID_CRUMB, .flags = UUI_FILL_H);
    ITEMS_HEADLINE[1] = (struct uui_item)UUI_ITEM(custom, g_crumb_chev, 0,
                                           .flags = UUI_FILL_H);
    ITEMS_HEADLINE[2] = (struct uui_item)UUI_ITEM(label, g_page_title, "title",
                                           .flags = UUI_FILL_W | UUI_FILL_H);
    uui_button_set(&g_keys_restore, "Restore defaults", ID_KEYS_RESTORE);
    ITEMS_HEADLINE[3] = (struct uui_item)UUI_ITEM(button, g_keys_restore, "keys_restore",
                                           .id = ID_KEYS_RESTORE, .hidden = 1);
    HEADLINE = (struct uui_layout){ .dir = UUI_ROW, .items = ITEMS_HEADLINE, .count = 4 };
    ITEMS_RIGHT[0] = (struct uui_item)UUI_ITEM(layout, HEADLINE, 0,
                                        .flags = UUI_FILL_W);
    ITEMS_RIGHT[1] = (struct uui_item)UUI_ITEM(label, g_page_desc, "desc",
                                        .flags = UUI_FILL_W);
    ITEMS_RIGHT[2] = (struct uui_item)UUI_ITEM(scrollview, PAGE_SCROLL, "page",
                                        .id = ID_PAGE,
                                        .flags = UUI_FILL_W | UUI_FILL_H);
    RIGHT_LAYOUT = (struct uui_layout){ .dir = UUI_COLUMN, .items = ITEMS_RIGHT, .count = 3,
                                        .gap = 50, .gap_unit = UUI_LH };
    ITEMS_BODY[2] = (struct uui_item)UUI_ITEM(layout, RIGHT_LAYOUT, 0,
                                       .flags = UUI_FILL_W | UUI_FILL_H);
    BODY_LAYOUT = (struct uui_layout){ .dir = UUI_ROW, .items = ITEMS_BODY, .count = 3 };

    ITEMS[0] = (struct uui_item)UUI_ITEM(layout, BODY_LAYOUT, 0,
                                  .id = ID_BODY, .flags = UUI_FILL_W | UUI_FILL_H);
    uui_splitter_init(&g_side_split, 1, SIDE_SPLIT_DEFAULT);
    // NO DIVIDING LINE (mockup A): the sidebar and the page share the
    // window's ground; the band still drags, and tints under the pointer.
    g_side_split.line = UUI_ROLE(panel_bg);
    {
        char v[12];
        if (uconf_get(SETTINGS_CONF, "sidebar", v, sizeof v))
            uui_splitter_set_frac(&g_side_split, atoi(v));
        // Hidden unless ticked: the pages are knobs for whoever is
        // debugging the machine, not for using it.
        g_show_debug = uconf_get(SETTINGS_CONF, "show_debug", v, sizeof v) && !strcmp(v, "1");
    }
    LAYOUT = (struct uui_layout){ .dir = UUI_COLUMN, .items = ITEMS,
                                  .count = (int)(sizeof ITEMS / sizeof ITEMS[0]) };
    ROOT[0] = (struct uui_item)UUI_ITEM(layout, LAYOUT, 0);
    ROOT[ROOT_BAR] = (struct uui_item)UUI_ITEM(changebar, g_bar, "applybar",
                                        .hidden = 1);
    ROOT[2] = (struct uui_item)UUI_ITEM(dialog, g_ask, "ask",
                                 .id = ID_ASK);

    struct uapp_desc desc = {
        .title = "System Settings",
        // One window: two would each believe their own cached registry.
        .app_id = "settings",
        .layout = &LAYOUT,
        .flags = UAPP_RESIZABLE | UAPP_SINGLE_INSTANCE,
        .widgets = ROOT,
        .widget_count = (int)(sizeof ROOT / sizeof ROOT[0]),
        .on_widget = on_widget,
        .on_action = on_action,
        // The whole window is one ring (focus_ring_close()).
        .focus = &PAGE_FOCUS,
        .on_draw = on_draw,
        .on_draw_over = on_draw_over,
        .on_open = on_open,
        .ask = ask ? ask : g_open_setting,
        .on_asked = on_asked,
        .on_size = on_size,
        .on_resize = on_resize,
        .on_font = on_font,
        .on_close = on_close,
        .on_tick = on_tick,
        .tick_ms = SETTINGS_TICK_MS,
    };
    return uapp_run(&desc);
}
