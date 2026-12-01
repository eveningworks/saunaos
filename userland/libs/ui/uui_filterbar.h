#ifndef UUI_FILTERBAR_H
#define UUI_FILTERBAR_H

// uui_filterbar -- A ROW OF FILTER PILLS, "Field relation value" ("Process
// is notepad", "Result is not SUCCESS", "Path begins with /home"), each
// with an x that removes it, then "+ Add". Process Monitor's filter list
// shown in place, as GitHub's and Kibana's filter pills are; the pills
// WRAP onto further rows as uui_chips' do (uui_filterbar_height_for()).
//
// THE APP DECLARES THE FIELDS (a name, TEXT or an ENUM with its choices)
// and owns that array; the widget owns the filters, grown to fit. "+ Add"
// and a click on a pill open a small editor UNDER it -- field, relation,
// value (a text field, or a dropdown for an ENUM), Cancel and Add; Enter
// adds, Esc cancels -- an overlay in the window, offered every press and
// key first while it is open (uui_permask's arrangement). A pill's right-
// click menu disables it (kept, drawn muted, not applied) or removes it.
//
// WHAT THE PERSON CHANGED is parked and TAKEN, uui_infobar_take()'s
// shape: the router names the bar to the app (on_widget) and
// uui_filterbar_take() says whether the filters changed. The calls below
// that change filters are the APP's and park nothing -- it knows.
//
// THE MATCH IS THE WIDGET'S TOO, because the semantics are the hard part
// and generic -- Procmon's: enabled POSITIVE filters (is, contains,
// begins with, ends with) on the SAME field are OR'd, different fields
// AND'd, NEGATIVE ones (is not, excludes) always AND'd; ASCII case is
// ignored; no enabled filter matches everything.

#include <stddef.h>
#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_button.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_textbox.h"

#ifdef __cplusplus
extern "C" {
#endif

enum uui_filter_kind {
    UUI_FILTER_TEXT = 0,   // any string: every relation
    UUI_FILTER_ENUM,       // one of `choices`: is, is not
};

// The ENUM relations come first, so an ENUM field's list is the first two.
enum uui_filter_rel {
    UUI_FILTER_IS = 0,
    UUI_FILTER_IS_NOT,
    UUI_FILTER_CONTAINS,
    UUI_FILTER_EXCLUDES,
    UUI_FILTER_BEGINS,
    UUI_FILTER_ENDS,
    UUI_FILTER_RELS
};

struct uui_filter_field {
    const char *name;               // "Process"
    int kind;                       // UUI_FILTER_TEXT / _ENUM
    const char *const *choices;     // ENUM: the values offered, caller-owned
    int nchoices;
};

struct uui_filter {
    int field;                      // index into the bar's fields
    int rel;                        // UUI_FILTER_IS ...
    char *value;                    // OWNED by the bar, any length
    int enabled;                    // 0: kept and drawn, not applied
};

struct uui_filterbar {
    int x, y, w, h;
    const struct uui_filter_field *fields;   // caller-owned
    int nfields;
    struct uui_filter *filters;     // OWNED, grown; uui_filterbar_get() reads one
    int count, cap;
    uint32_t bg;                    // the ground it sits on; UUI_COLOR_UNSET = the chrome
    int bound_w, bound_h;           // the window's content, for the editor; 0 = the bar's width

    // OWNED from here on.
    int changed;                    // parked for uui_filterbar_take()
    int hovered, hover_part;        // element (a pill, `count` = "+ Add") and part, or -1
    int armed, armed_part;
    int focused, kfocus;            // keyboard: the element Enter opens, Delete removes
    int menu_pill;                  // the pill a right-click menu is about

    // The editor. `ed_index` is the pill being changed, -1 a new one.
    int ed_open, ed_index;
    int ex, ey, ew, eh;
    int ed_focus;                   // UUI_FB_ED_*: what keys reach
    int ed_press;                   // the part a press in it went to, or -1
    const char **field_names;       // the field dropdown's rows
    struct uui_dropdown dd_field, dd_rel, dd_enum;
    struct uui_textbox value;
    struct uui_button ok, cancel;
};

// The editor's parts, in Tab order -- for a test that clicks one.
enum { UUI_FB_ED_FIELD = 0, UUI_FB_ED_REL, UUI_FB_ED_VALUE, UUI_FB_ED_OK, UUI_FB_ED_CANCEL,
       UUI_FB_ED_PARTS };

// A pill's parts, as uui_filterbar_at() answers them.
enum { UUI_FB_BODY = 0, UUI_FB_REMOVE };

// 0, or -1 out of memory (what it took is freed again; the bar is empty
// and inert). Frees nothing it held before: a bar re-initialised in place
// is freed first.
int  uui_filterbar_init(struct uui_filterbar *b, const struct uui_filter_field *fields, int nfields);
void uui_filterbar_free(struct uui_filterbar *b);

// The filter's index, or -1: a field out of range, a relation an ENUM
// field does not take, an ENUM value not among its choices (ASCII case
// aside), a NULL value, out of memory.
int  uui_filterbar_add(struct uui_filterbar *b, int field, int rel, const char *value, int enabled);
// Changes filter `i` in place, keeping whether it is enabled. 1 done, 0 refused.
int  uui_filterbar_set(struct uui_filterbar *b, int i, int field, int rel, const char *value);
int  uui_filterbar_remove(struct uui_filterbar *b, int i);
int  uui_filterbar_set_enabled(struct uui_filterbar *b, int i, int enabled);
void uui_filterbar_clear(struct uui_filterbar *b);
int  uui_filterbar_count(const struct uui_filterbar *b);
const struct uui_filter *uui_filterbar_get(const struct uui_filterbar *b, int i);
// "is not", "begins with" -- "" out of range.
const char *uui_filterbar_rel_name(int rel);

// 1 when the PERSON changed the filters since the last call; taking clears it.
int  uui_filterbar_take(struct uui_filterbar *b);

// Does a row pass? `value_of(field, ctx)` answers the row's text for a
// field (NULL is read as ""). See the top of this file for the rule.
typedef const char *(*uui_filter_value_fn)(int field, void *ctx);
int  uui_filterbar_match(const struct uui_filterbar *b, uui_filter_value_fn value_of, void *ctx);

// The editor, for a menu command ("Filter > Add...") as much as a click:
// on filter `i`, or -1 for a new one, under that pill or "+ Add".
void uui_filterbar_edit(struct uui_filterbar *b, int i);
void uui_filterbar_cancel_edit(struct uui_filterbar *b);
int  uui_filterbar_editing(const struct uui_filterbar *b);
// Where the editor may go: the window's content. Set it on a resize; 0
// keeps it inside the bar's own width and below it.
void uui_filterbar_set_bounds(struct uui_filterbar *b, int w, int h);

// ONE ROW holding everything, as uui_chips; the height is the WRAPPED
// one at the width the bar was last given (one row before it has any),
// so re-run the layout after a change and a new row is made room for --
// or size it with uui_filterbar_height_for() at the width it gets. Rows
// past the height it was given are neither drawn nor hit.
void uui_filterbar_natural_size(const struct uui_filterbar *b, int *out_w, int *out_h);
int  uui_filterbar_height_for(const struct uui_filterbar *b, int width);
void uui_filterbar_set_geometry(struct uui_filterbar *b, int x, int y, int width, int height);
void uui_filterbar_draw(struct ugfx_surface *s, const struct uui_filterbar *b);
// The element under (cx, cy) -- a pill, `count` for "+ Add" -- or -1;
// *part (may be NULL) says UUI_FB_BODY or UUI_FB_REMOVE.
int  uui_filterbar_at(const struct uui_filterbar *b, int cx, int cy, int *part);
// Element `i`'s rect where it is drawn now. 0 out of range.
int  uui_filterbar_rect(const struct uui_filterbar *b, int i, int *x, int *y, int *w, int *h);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_filterbar_ops;

#ifdef __cplusplus
}
#endif

#endif
