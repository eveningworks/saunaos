#ifndef SETTINGS_INTERNAL_H
#define SETTINGS_INTERNAL_H

// SYSTEM SETTINGS' SHARED STATE, split by concern the way userland/apps/system/toywm/ is:
// the registry and sidebar (set_registry.c), one page (set_page.c), an
// owner's options and their dialog (set_owner.c), System Information
// (set_sysinfo.c); the app itself -- callbacks and the root layout -- is
// userland/apps/system/settings/settings.c. One process, so these are plain globals.

#include <stdint.h>
#include "base/ulog.h"
#include "base/ugrow.h"
#include <stdarg.h>
#include "rt/sys.h"
#include <string.h>
#include <strings.h>      // strncasecmp
#include <stdio.h>
#include "ui/uapp.h"
#include "ui/uui.h"
#include "ui/uui_layout.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_splitter.h"
#include "ui/uui_label.h"
#include "ui/uui_radio_list.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_focus.h"
#include "ui/uui_slider.h"
#include "ui/uui_spinbox.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_textbox.h"
#include "ui/uui_keylist.h"
#include "ui/uui_button.h"
#include "ui/uui_switch.h"
#include "ui/uui_segmented.h"
#include "ui/uui_gallery.h"
#include "ui/uui_colourdots.h"
#include "ui/uui_setting_row.h"
#include "ui/uui_link.h"
#include "ui/uui_section.h"
#include "ui/uui_changebar.h"
#include "ui/uui_expander.h"
#include "ui/uui_scale.h"
#include "ui/uui_dialog.h"
#include "base/usaver.h"
#include "base/ueffect.h" // an EFFECT declares options the same way
#include "ui/uui_scrollview.h"
#include "ui/utheme.h"
#include "ui/uui_scalesample.h"
#include "base/uconf.h"   // the sidebar width, remembered
#include <stdlib.h>       // atoi
#include "setting_abi.h"
#include "cpuinfo.h"
#include "version.h"
#include "base/usetting.h" // the MERGED registry -- see the header


_Static_assert(UUI_TEXTBOX_MAX >= SETTING_ABI_VALUE_MAX,
               "a text field must hold a whole setting value, or editing one "
               "silently truncates it");

// THE TABLES ARE SIZED FROM THE REGISTRY'S OWN COUNT, at every reload
// (reload_settings()), so there is no cap here for the registry to
// outgrow -- one fixed size ran out three times, each time dropping the
// LAST settings without a word. `g_cap` rows: the registry's settings,
// then room for the selected screensaver's options, which are not
// registered anywhere (see g_saver_base) and are synthesised at indices
// past the registry's so that one code path draws both. A category and a
// page are both keyed off settings, so neither can outnumber them.
extern int g_cap;
#define MAX_SETTINGS   g_cap
#define MAX_CATEGORIES g_cap
#define MAX_GROUPS     g_cap
// Controls on one page. A group larger than this would be a page nobody
// can take in anyway; the overflow is REPORTED rather than silently cut.
//
// **IT COUNTS THE OPTIONS TOO, and that is why it is not 2 +
// USAVER_OPT_MAX any more.** It was sized by the Screensaver page --
// two registry settings plus what the saver declares -- and then
// Appearance -> Effects gained an owner of its own with FIVE settings
// above it, so the second of shatter's two options did not fit and
// vanished with nothing on screen saying so. The ceiling has to cover
// the biggest PAGE plus the most options an owner can declare.
#define PAGE_MAX       (12 + USAVER_OPT_MAX)

// From this many choices a page uses a DROPDOWN rather than a list, unless
// /usr/share/settings says otherwise. Few mutually-exclusive options are
// better all visible; ninety-two timezones are not.
#define CHOICES_DROPDOWN_MIN 7

// struct slot's `kind`.
enum { CTRL_RADIO = 0, CTRL_COMBO, CTRL_SLIDER, CTRL_SPIN, CTRL_TEXT,
       CTRL_KEYCAP, CTRL_SWITCH, CTRL_SEGMENTED, CTRL_GALLERY, CTRL_SCALE, CTRL_COLOURS };

// A NUMBER gets a slider with its value beside it (CTRL_SCALE) when its
// range is at most this many steps -- a drag can still land on each one;
// a wider range keeps the spinbox, where a value is typed.
#define SCALE_STEPS_MAX 200

enum { ID_TREE = 1, ID_SIDE_SPLIT, ID_BODY, ID_PAGE, ID_ADVANCED, ID_TEST,
       ID_OPTS, ID_OPTS_OK, ID_OPTS_CANCEL, ID_SEARCH, ID_RESET, ID_APPLY,
       ID_ASK, ID_FOOTER, ID_SI_COPY, ID_SI_DEVMGR, ID_SI_DEBUG, ID_SI_RENAME, ID_CLOCK_CHANGE,
       ID_SU_DEFAULT, ID_SU_TIMEOUT, ID_SU_NEXT, ID_SU_OPEN, ID_SU_FBS_NOW, ID_SU_FBS_AGAIN,
       ID_KB_LIST, ID_KB_ADD, ID_KB_REMOVE, ID_KB_UP, ID_KB_DOWN, ID_KB_TRY,
       ID_NA_CARD, ID_NA_DEVMGR,
       ID_RD_VNC, ID_RD_RDP, ID_RD_PORT, ID_RD_PW, ID_RD_WHEN, ID_RD_FROM,
       ID_RD_TRUSTED, ID_RD_ADD_ADDR, ID_RD_ADD_LABEL, ID_RD_ADD, ID_RD_CONN, ID_RD_ENC, ID_RD_PW_RM,
       ID_TH_CUSTOMIZE, ID_TH_SAVEAS, ID_TH_IMPORT, ID_TH_DELETE,
       ID_BM_SIZE, ID_BM_RESTART, ID_NF_LIST, ID_NF_MODE, ID_CRUMB, ID_KEYS_RESTORE,
       ID_SNDFMT = 60,          // .. + UUI_SNDFORMAT_IDS, Sound > Output's Format
       ID_SNDTEST = 76,         // .. + UUI_SNDTEST_IDS, Sound > Output's Test
       ID_NETADP = 80,          // .. + UUI_NETADAPTER_IDS, Network > Adapters' panel
       ID_CONTROL_BASE = 100 }; // + slot, so a control names its own row

// The focus ring: FOCUS_LEAD entries before the page's controls (search,
// sidebar), and room after them for Test, Settings..., Change..., the
// Advanced row and the Apply bar's two buttons.
#define FOCUS_LEAD 2
#define FOCUS_MAX  (FOCUS_LEAD + PAGE_MAX + 6 + 16)   // 16: the Format or Adapters panel's

#define NODE_SYSINFO       1
#define NODE_STARTUP       2
#define NODE_ADAPTERS      3
#define NODE_REMOTE        4
#define NODE_CATEGORY_BASE 1000
#define NODE_GROUP_BASE    2000


// A card per slot, Test and Settings..., the advanced toggle,
// set_clock.c's clock, Change... card and preview, and the room kept
// clear under the floating Apply bar (the title and the description are
// the header's, outside the page).
#define PAGE_ITEMS (PAGE_MAX + 2 + 1 + 3 + 1)

#define GROUP_DISPLAY_MAX (SETTING_ABI_CATEGORY_MAX + SETTING_ABI_LABEL_MAX + 3)

// THE TWO SETTINGS THAT OWN OPTIONS BELOW THEM -- see set_owner.c.
// OBJECTS, NOT LITERALS: an owner kind is compared by POINTER, and two
// translation units' copies of one string literal need not be the same
// address.
extern const char OWNER_SAVER[], OWNER_EFFECT[], OWNER_LIVE[];
int slot_hidden(int i);   // set_page.c: a WhenUnmet=hide row whose controller says no
void find_requirements(void);   // set_page.c: who each such row follows, at page open

// --- the page's controls ---------------------------------------------
//
// One SLOT per control, each holding both presentations; `hidden` picks
// one. Declaring both and hiding one beats rewriting an item's ops at
// runtime -- `hidden` already removes a widget from drawing AND
// hit-testing, and swapping an ops pointer underneath a router that may
// hold a pointer grab is a different kind of problem.
struct slot {
    int setting;               // index into the arrays above, or -1
    // The card the page shows it in; its `control` is whichever of the
    // presentations below `kind` names.
    struct uui_setting_row row;
    struct uui_radio_list radio;
    struct uui_dropdown   combo;
    struct uui_slider     slider;
    struct uui_spinbox    spin;
    // FREE TEXT. Until this existed a STRING setting drew an EMPTY radio
    // list -- a row that looks broken and can only be changed with
    // `config set`. Every registry client can now edit one, not just the
    // setting that prompted it.
    struct uui_textbox    text;
    // A SHORTCUT'S COMBINATIONS, each recorded by pressing it. Staged the
    // way CTRL_TEXT is -- baseline_buf holds what the page opened with and
    // `staged` is a changed FLAG; keys_value is the list as it would store.
    struct uui_keylist keys;
    char keys_value[SETTING_ABI_VALUE_MAX];
    struct uui_switch     sw;       // a two-valued state (onoff pairs)
    struct uui_segmented  seg;      // a few short names, side by side
    struct uui_gallery    gallery;  // Widget=gallery: a card per choice, Preview= paints it
    struct uui_colourdots dots;     // Widget=colours: a dot per choice, Colour.<value>= its colour
    uint32_t *dot_rgb;              // ... grown with the choices
    int dot_cap;
    // CTRL_SCALE: an INT on a small range, a slider and the value
    // beside it -- the row's control is `scale_row`, the two in a row.
    struct uui_scale      scale;
    struct uui_label      scale_lbl;
    char                  scale_txt[32];
    struct uui_item       scale_items[2];
    struct uui_layout     scale_row;
    // `Section=` from its text file: consecutive slots that share one are
    // ONE card of flat rows under that heading (uui_section). Empty: a card
    // of its own.
    char section[SETTING_ABI_LABEL_MAX];
    int on_idx;                     // CTRL_SWITCH: the "on" value's index
    // Which presentation is showing. A KIND rather than a set of flags:
    // booleans can express "both" and "neither", and neither is a state
    // this page has.
    int kind;
    // The staged selection, and the value the page opened with.
    //
    // **FOR A CHOICE CONTROL THESE ARE INDICES; FOR CTRL_SPIN THEY ARE
    // THE NUMBER ITSELF.** That is deliberate rather than a second pair
    // of fields: everything the page does with them -- "is it different
    // from the baseline", "is anything staged" -- is an equality test
    // that reads the same either way, and only staged_value() below has
    // to know which. Two more fields would mean every one of those
    // tests growing a branch.
    int staged;
    int baseline;
    char staged_buf[SETTING_ABI_VALUE_MAX]; // CTRL_SPIN's staged, as text
    // CTRL_TEXT's opening value. A text slot cannot express "changed" as
    // an index, so it keeps `baseline` at 0 and sets `staged` to 1 when
    // the field differs from this -- which leaves every `staged !=
    // baseline` test on this page reading exactly as it did.
    char baseline_buf[SETTING_ABI_VALUE_MAX];
    // The choices, GROWN to the setting's (load_slot(), base/ugrow.h);
    // choice_ptr is re-aimed after every fill, as a grow moves `choice`.
    int choice_count, choice_cap, raw_cap, ptr_cap;
    char (*choice)[SETTING_ABI_VALUE_MAX];      // display names
    char (*choice_raw)[SETTING_ABI_VALUE_MAX];  // what gets stored
    const char **choice_ptr;
};


// settings.c
extern struct uui_sidebar g_tree;
// Around a rebuild of FOCUS: open() notes the focused widget, close()
// appends the Apply bar's buttons, re-inits the ring and restores it.
void focus_ring_open(void);
void focus_ring_close(void);

// set_registry.c
extern char     (*g_label)[SETTING_ABI_LABEL_MAX];
extern char     (*g_desc)[SETTING_ABI_DESC_MAX];
extern char     (*g_name)[SETTING_ABI_QUALIFIED_MAX];
extern char     (*g_ns)[SETTING_ABI_NS_MAX];
extern char     (*g_file)[SETTING_ABI_FILE_MAX];
extern char     (*g_value)[SETTING_ABI_VALUE_MAX];
extern char     (*g_cat_of)[SETTING_ABI_CATEGORY_MAX];
extern char     (*g_group_of)[SETTING_ABI_CATEGORY_MAX];
extern uint32_t *g_type;
extern uint32_t *g_widget;
extern int32_t  *g_imin, *g_imax, *g_istep;
extern char     (*g_unit)[SETTING_ABI_UNIT_MAX];
extern uint32_t *g_sflags;
extern int      *g_order;
extern char     (*g_unavail)[SETTING_ABI_DESC_MAX];
extern int      g_setting_count;
extern uint32_t g_generation;
extern char (*g_cat)[SETTING_ABI_CATEGORY_MAX];
extern int  g_cat_count;
extern char (*g_group_cat)[SETTING_ABI_CATEGORY_MAX];
extern char (*g_group_key)[SETTING_ABI_CATEGORY_MAX];
extern char (*g_group_label)[SETTING_ABI_LABEL_MAX];
extern int *g_cat_order;
extern int *g_group_order;
extern char (*g_group_display)[GROUP_DISPLAY_MAX];
extern int  g_group_count;
extern struct uui_sidebar_row *g_nodes;   // 2 * g_cap + 1 rows
extern int g_node_count;
const char *group_key_of(int i);
const char *category_icon(const char *cat);
extern char g_filter[UUI_TEXTBOX_MAX];
int group_matches(int g);
extern int g_show_debug;
int group_shown(int g);
// The accordion (set_registry.c): the categories in order, and the open one.
extern const char **g_navcat;
extern int g_navcat_count;
extern char g_open_cat[SETTING_ABI_CATEGORY_MAX];
const char *node_category(int node);   // a node's category, or ""
int category_single(const char *cat);  // 1: its one page is its row
int category_first_page(const char *cat);   // the node a click on it opens, or -1
// Every page of `cat` that is shown, as node ids and labels, search or no
// search; the count, which may exceed `max`.
int category_pages(const char *cat, int *ids, const char **labels, int max);
void rebuild_sidebar(void);
int reload_settings(void);
uint32_t registry_generation(void);

// set_owner.c
extern struct usaver g_saver;
extern int g_saver_base;   // first synthesised index, or -1 for none
extern int g_saver_slot;   // first option's slot, or -1
extern struct uui_button g_opts_btn;
extern struct uui_layout DLG_ROW;
const struct usaver_opt *opt_of(int idx);
const char *owner_section(void);   // the section a saver's own options share
void rebuild_owner_options(const char *kind, const char *saver);
const char *owner_kind(int idx);
const char *page_owner(const char **kind_out);
int owner_uses_dialog(const char *kind);
extern struct uui_button    g_opts_ok, g_opts_cancel;
extern struct uapp_window  *g_opts_win;
extern const char          *g_page_owner_kind;
extern struct uui_item      DLG[PAGE_MAX + 4];
extern int                  DLG_COUNT;
extern struct uui_focusable DFOCUS[PAGE_MAX + 2];
extern int                  DFOCUS_COUNT;
extern struct uui_focus     g_dlg_focus;
extern struct uui_layout    DLG_LAYOUT;
extern struct uui_item      DLG_ROW_ITEMS[2];
void relayout_dialog(int content_w);
void opts_window_size(int *w, int *h);
void dlg_on_widget(struct uapp_window *win, int id, int reason);
void dlg_on_action(struct uapp_window *win, int code);
void dlg_on_close(struct uapp_window *win);
void open_options_dialog(struct uapp *a);
int commit_option(struct slot *sl);   // 1 written, 0 nothing to do, -1 refused

// set_page.c
extern char g_status[160];
extern int  g_loaded;
extern int  g_show_sysinfo;
extern int  g_prose_fitted;
extern int  g_prose_fit_w;
extern int  g_show_advanced;
extern int  g_page_group;
extern int  g_page_node;
extern int  g_advanced_has;
extern int g_last_y[PAGE_MAX];
extern int g_last_reported_count;
extern struct slot g_slot[PAGE_MAX];
extern int g_slot_count;
extern struct uui_label     g_page_title;
extern struct uui_label     g_page_desc;
extern struct uui_link      g_page_crumb;   // the breadcrumb's parent: a link
extern char g_page_crumb_text[SETTING_ABI_CATEGORY_MAX];
extern struct uui_expander  g_advanced_exp;
// The page header's title and crumb from the page's category and name:
// a category of one page is titled by the category alone.
void page_heading(const char *cat, const char *page);
void scale_text(struct slot *sl);   // CTRL_SCALE's readout, from its value
extern struct uui_button    g_test_btn;
extern int g_test_has;
extern char g_page_title_text[SETTING_ABI_LABEL_MAX];
extern char g_page_desc_text[SETTING_ABI_DESC_MAX];
void fit_rows(struct uui_label *l, const char *text);
const char *slot_prose(int idx);
extern struct uapp *g_app;
void keycap_armed(void *ctx, int armed);
// The Shortcuts page's "Restore defaults": is there a shortcut on the page,
// is every one at its default, and put them all back.
int  keys_on_page(void);
int  keys_all_default(void);
void keys_restore_all(void);
void set_slot_enabled(struct slot *sl, int idx);
void load_slot(struct slot *sl, int idx);
void slot_add(int idx);                     // the page's next card, for setting `idx`
int page_dirty(void);
int page_changes(void);
extern int g_page_captions;
void open_group(int g);
const char *staged_value(struct slot *sl);
// The slot showing setting `name` on this page, or NULL.
struct slot *slot_find(const char *name);
void slot_size_follow(void);   // the Size slider's thumb, at a size that has just changed
int apply_page(void);
// A machine-wide Apply is waiting on privd's prompt (users D3b).
int page_admin_pending(void);
int page_admin_changes(void);   // staged changes that are the machine's
extern struct uui_item PAGE[PAGE_ITEMS];
extern int PAGE_COUNT;
extern struct uui_layout PAGE_LAYOUT;
extern struct uui_scrollview PAGE_SCROLL;
extern struct uui_focusable FOCUS[FOCUS_MAX];
extern int FOCUS_COUNT;
extern struct uui_focus PAGE_FOCUS;
int emit_slot(struct uui_item *out, int n, int i,
                     struct uui_focusable *focus, int *nfocus);
void relayout_page(void);
// PAGE[from..to) join the section `title` (NULL or "": none); see set_page.c.
void page_join(int from, int to, const char *title);
void page_bar_room(int show);   // room under the last card for the Apply bar
int control_changed(int slot_index);
int refit_prose(void);
void slot_rect(const struct slot *sl, int *x, int *y, int *w, int *h);
const char *slot_kind_name(const struct slot *sl);

// set_preview.c: a gallery's card pictures, by the setting's Preview= word.
// preview_attach() picks the painter (none for an unknown word);
// preview_reset() frees what the last page decoded.
void preview_attach(struct slot *sl, int idx);
void preview_reset(void);
// The chosen saver's picture on a monitor, filling (x, y, w, h).
void preview_monitor(struct ugfx_surface *s, int x, int y, int w, int h, const char *saver);
// Appearance > Transparency's sample (mockup T1): the taskbar, Start, a
// menu and a window at the page's staged opacities and glass.
void preview_glass(struct ugfx_surface *s, int x, int y, int w, int h);
// 1 when the wallpaper on this page is the screen's shape, so Fill and
// Fit draw the same; Desktop says so under the two cards.
int preview_placement_same(void);
// Display > Screen's monitor: the panel, and the mode placed on it as
// `scaling` ("aspect", "full", "center") places it. panel_w 0 = no EDID.
struct preview_screen {
    int panel_w, panel_h, mode_w, mode_h, can_scale;
    const char *scaling;
    int hz;             // the mode's refresh, 0 when not known
    char caption[96];   // OUT: the line under the monitor
};
void preview_screen(struct ugfx_surface *s, int x, int y, int w, int h, struct preview_screen *ps);
int slot_disabled(const struct slot *sl);

// set_keyboard.c -- Input > Keyboard's layout list, preview and Try it.
// kbd_emit_slot() returns -1 for a slot it leaves to emit_slot().
extern int g_kbd_page;
void kbd_init(void);
void kbd_page_opened(void);
int  kbd_emit_slot(struct uui_item *out, int n, int i,
                   struct uui_focusable *focus, int *nfocus);
int  kbd_emit_after(struct uui_item *out, int n, int i,
                    struct uui_focusable *focus, int *nfocus);
int  kbd_on_widget(struct uapp *a, int id);
int  kbd_on_action(struct uapp *a, int code);
int  kbd_tick(void);
void kbd_shutdown(void);

// set_sound.c -- Sound > Output's Test and Format cards
#define SETTINGS_TICK_MS 500   // the window's idle tick (settings.c)
extern int g_snd_page;
void snd_init(void);
void snd_page_opened(void);
int  snd_emit_after(struct uui_item *out, int n, int i,
                    struct uui_focusable *focus, int *nfocus);
int  snd_on_widget(struct uapp *a, int id);
int  snd_on_action(struct uapp *a, int code);

// set_theme.c -- Appearance > Theme's cards and buttons
void theme_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx);
void theme_tiles_reset(void);
int  theme_emit_after(struct uui_item *out, int n, int i, struct uui_focusable *focus, int *fc);
int  theme_on_action(struct uapp *a, int code);
int  theme_apply_slot(const struct slot *sl, int *changed);
int  snd_fit(void);
int  snd_tick(struct uapp *a);
void snd_shutdown(void);

// set_mouse.c -- Input > Mouse's double-click Test card
void mouse_page_opened(void);
int  mouse_emit_after(struct uui_item *out, int n, int i);
int  mouse_fit(void);

// set_page.c: the current page's slot for setting `name`, or -1.
int  slot_named(const char *name);

// set_notify.c -- Desktop > Notifications' per-app "Apps" card
void notify_init(void);
void notify_page_opened(void);
int  notify_emit_after(struct uui_item *out, int n, int i, struct uui_focusable *focus, int *nfocus);
int  notify_on_widget(int id);

// set_trash.c -- Storage > Recycle Bin's "What the bins hold now" card
void trash_page_opened(void);
int  trash_emit_after(struct uui_item *out, int n, int i);

// set_clock.c -- Time & Locale's live clock, Change... and preview
extern int g_clock_page, g_region_page;
void clock_init(void);
void clock_page_opened(void);
int  clock_emit_top(struct uui_item *out, int n);
int  clock_emit_after(struct uui_item *out, int n, int i,
                      struct uui_focusable *focus, int *nfocus);
int  clock_tick(void);
void clock_open_dialog(struct uapp *a);
void region_preview_refresh(void);

// set_sysinfo.c
extern struct uui_custom g_si_sw, g_si_hw, g_si_head;
extern struct uui_button g_si_copy, g_si_devmgr, g_si_rename;
extern struct uui_setting_row g_si_name;
int  sysinfo_head_height(void);
void sysinfo_name_refresh(void);
void sysinfo_rename_open(struct uapp *a);
extern struct uui_checkbox g_si_debug_cb;
extern struct uui_setting_row g_si_debug;
void sysinfo_init(void);
void sysinfo_load(void);
int  sysinfo_tick(void);
int  sysinfo_rows_height(int hardware);   // the Software (0) or Hardware (1) rows'
int  sysinfo_copy(void);

// set_bootmode.c -- Display > Screen's Resolution when GRUB sets the mode
// (base/ubootmode.h). bootmode_emit_slot() returns -1 for a slot it leaves
// to emit_slot(), as kbd_emit_slot() does.
void bootmode_init(void);
void bootmode_page_opened(void);
int  bootmode_emit_slot(struct uui_item *out, int n, int i,
                        struct uui_focusable *focus, int *nfocus);
int  bootmode_on_widget(int id);
int  bootmode_on_action(int code);
int  bootmode_fit(void);

// set_startup.c -- System > Boot menu, GRUB's menu (not registry settings)
extern int g_show_startup;
void startup_init(void);
void startup_load(void);
int  startup_emit(struct uui_item *out, int n, struct uui_focusable *focus, int *nfocus);
void startup_changed(int id);
void startup_fbs(int id);
int  startup_fit(void);

// set_network.c -- Network > Adapters, each card's adapter settings
extern int g_show_adapters;
void adapters_init(void);
void adapters_load(void);
int  adapters_emit(struct uui_item *out, int n, struct uui_focusable *focus, int *nfocus);
int  adapters_fit(void);
int  adapters_on_widget(int id);
int  adapters_on_action(int code);
int  adapters_tick(void);

// Network > Remote Desktop (set_remote.c): root's /etc/remote.conf, the trusted
// addresses, the sessions open now.
// System > Users (set_users.c): login.autologin's slot drawn as the
// account, password and automatic sign-in cards; changes saved at once.
void users_init(void);
void users_forget(void);
void users_load(void);
int  users_emit_slot(struct uui_item *out, int n, int i, struct uui_focusable *focus, int *nfocus);
int  users_emit_after(struct uui_item *out, int n, int i, struct uui_focusable *focus, int *nfocus);
int  users_fit(void);
int  users_on_widget(int id);
int  users_on_action(int code);

extern int g_show_remote;
void remote_init(void);
void remote_load(void);
int  remote_emit(struct uui_item *out, int n, struct uui_focusable *focus, int *nfocus);
int  remote_fit(void);
int  remote_on_widget(int id);
int  remote_on_action(int code);
int  remote_tick(void);
// The page's staged changes (all the machine's), Apply's one request for
// them (0 while privd answers, as apply_page()), and whether it is out.
int  remote_changes(void);
int  remote_apply(void);
int  remote_busy(void);

#endif
