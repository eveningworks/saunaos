#ifndef DESKSHELL_START_SEARCH_H
#define DESKSHELL_START_SEARCH_H
// WHAT A START SEARCH FINDS, grouped as Windows 11's Start search groups
// it: a Best match, then the other Apps (the footer's actions among them),
// then the first few Settings -- settings and their pages, from
// base/usetting_index.h -- and a row opening the rest in System Settings.
// A sum's answer is the best match instead (KRunner's calculator runner;
// base/uexpr.h): Enter copies it, Ctrl+Enter opens Calculator.
//
// **BUILT ONCE PER QUERY AND KEPT**, because every walk of the menu's rows
// (draw, hit test, keyboard, `gui menu`) asks for them. The key is the
// query, the footer's actions, the app registry's generation and the
// settings index's -- so an app pointer held here is never one a reload
// freed.
#include <stdint.h>

struct gui_app;

enum ss_kind {
    SS_HEADER,    // "Best match", "Apps", "Settings": not a control
    SS_APP,
    SS_ACTION,    // one of start_actions[]
    SS_SETTING,   // a setting or a settings page
    SS_SUM,       // the answer
    SS_MORE,      // "Show all N in System Settings"
};

struct ss_item {
    int kind;
    struct gui_app *app;   // SS_APP
    int index;             // SS_ACTION's action, SS_SETTING's entry
    const char *label;     // what the row says first
};

// The results for `query` with the footer offering actions from
// `act_lo` on. Cheap when nothing moved.
void start_search_update(const char *query, int act_lo);
int start_search_count(void);
const struct ss_item *start_search_at(int n);   // NULL past the end

// An SS_SETTING row's second line ("Display › Screen") and its icon name.
const char *start_search_crumb(const struct ss_item *it);
const char *start_search_icon(const struct ss_item *it);
// The sum's answer as shown and copied ("2400"), "" when the query is not one.
const char *start_search_answer(void);

// The index itself, empty until it is read (start_search_warm()), and the icon
// of a category in it, valid until the next call.
struct usetting_index;
const struct usetting_index *start_search_settings(void);
uint32_t start_search_settings_gen(void);   // moves with each index read
const char *start_search_category_icon(const char *category);

// Opens a SETTING or MORE row in System Settings, or copies a SUM's
// answer. 1 when it did something.
int start_search_open(const struct ss_item *it, const char *query);

// THE SETTINGS INDEX, loaded on the worker when the settings moved since
// it was last read -- asked as the menu opens, so it is there by the
// first letter typed. Its arrival redraws an open menu.
void start_search_warm(void);

// HOW WELL AN APP'S NAME MATCHES, smaller is better: 0 the name, 1 it
// starts with the query, 2 it holds it, START_SEARCH_NONE neither.
#define START_SEARCH_NONE 4
int start_search_score(const char *name, const char *query);

#endif
