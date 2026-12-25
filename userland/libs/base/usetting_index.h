#ifndef ULIB_USETTING_INDEX_H
#define ULIB_USETTING_INDEX_H

// EVERY SETTING AND EVERY SETTINGS PAGE AS ONE SEARCHABLE LIST, for a
// search outside System Settings -- Start's, as Windows' Start search
// finds settings and KRunner has a System Settings runner. What System
// Settings lists, and nothing it hides: a debugging page (`Debug=1`), a
// `Hidden=1` setting and one with no label or category are left out.
//
// **LOADING READS EVERY DECLARATION** -- a file each, some under the
// volume's lock -- so it belongs on a worker; matching reads nothing.
// A setting opens with `settings <name>`, and a page with the name of
// its first setting (System Settings opens the page a setting is on).
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum usetting_index_kind { USETTING_INDEX_SETTING, USETTING_INDEX_PAGE };

struct usetting_index_entry {
    int kind;
    char *name;         // the qualified name System Settings opens at
    char *label;        // "Turn off the screen after"; a page's "Screen"
    char *category;     // "Display"
    char *page;         // the page's label, "Screen"
    char *description;  // may be ""
    int category_order, page_order;   // a page's: where System Settings lists it, by category first
};

struct usetting_index {
    struct usetting_index_entry *e;
    int count, cap;
};

// Fills `ix` (which must be zeroed or freed): 0, or -1 when the registry
// is down or memory ran out, leaving what was read.
int usetting_index_load(struct usetting_index *ix);
void usetting_index_free(struct usetting_index *ix);

// HOW WELL AN ENTRY MATCHES, smaller is better: 0 the label is the
// query, 1 the label starts with it, 2 a word of the label does, 3 the
// label holds it, 4 only the description does. Case is ignored.
#define USETTING_NO_MATCH 5
int usetting_index_score(const struct usetting_index_entry *e, const char *query);

#ifdef __cplusplus
}
#endif

#endif // ULIB_USETTING_INDEX_H
