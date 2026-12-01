#ifndef PM_INTERNAL_H
#define PM_INTERNAL_H
// Process Monitor's shared state, by concern (docs/design/procmon-design.md):
//   pm_store.c  -- every event captured, kept up to the history size
//   pm_view.c   -- which of them the window shows, and what each says
//   pm_conf.c   -- the options file and its window
//   procmon.c   -- the window: layout, commands, input, the drain
#include <stddef.h>
#include <stdint.h>
#include "pmon_abi.h"
#include "base/upmon.h"

struct uui_filterbar;
struct uui_props;
struct uapp;

// --- the store (pm_store.c) ----------------------------------------------------
//
// EVENTS ARE NUMBERED from the capture's start (or the last Clear), and a
// number never names another event: the oldest are dropped, a whole chunk
// at a time, when the store passes its size -- Procmon's history depth.
void pm_store_set_cap(size_t bytes);
size_t pm_store_cap(void);
size_t pm_store_bytes(void);
void pm_store_clear(void);
// Copies the record in, with `slot`, its process's upmon_procs slot when it
// arrived. 0 when it could not be kept (out of memory).
int pm_store_add(const struct pmon_rec *r, int slot);
// The slot a stored record was kept with. THE STORE'S COPY CARRIES IT IN
// `pad`, which the kernel always writes 0: the process an event belongs to
// is decided when it arrives, never re-asked by pid (an exec or a cycled
// pid would rename it).
static inline int pm_rec_slot(const struct pmon_rec *r) { return (int)r->pad; }
uint64_t pm_store_first(void);            // the oldest event still kept
uint64_t pm_store_end(void);              // one past the newest
const struct pmon_rec *pm_store_get(uint64_t ev);   // NULL when not kept
uint64_t pm_store_evicted(void);          // dropped for room since the last Clear
int pm_store_class_count(int cls);        // kept, per PMON_CLASS_*

// --- the view (pm_view.c) ---------------------------------------------------

// The filter fields, in the bar's order.
enum { PM_F_PROCESS, PM_F_PID, PM_F_OPERATION, PM_F_PATH, PM_F_RESULT, PM_F_DETAIL, PM_F_CLASS,
       PM_F_COUNT };

// The table's columns, in procmon.c's COLS order. Every public index is this.
enum { PM_COL_TIME, PM_COL_PROCESS, PM_COL_PID, PM_COL_OP, PM_COL_PATH, PM_COL_RESULT, PM_COL_TOOK,
       PM_COL_TID, PM_COL_CLASS, PM_COL_DETAIL, PM_COLS };

extern struct upmon_procs g_pm_procs;    // who each pid was
extern struct uui_filterbar g_pm_filters;
extern int g_pm_class;                    // the chosen chip's class, 0 = All
extern int64_t g_pm_wall_off;             // clocksource ns -> wall-clock ns

void pm_view_init(void);
void pm_view_clear(void);
int  pm_view_rows(void);
uint64_t pm_view_event(int row);          // the row's event number
int  pm_view_row_of(uint64_t ev);         // the event's row, or -1 when not shown
// Every kept event tested again: the filters or the chip changed.
void pm_view_rebuild(void);
// A new event, shown when it passes. 1 when it was.
int  pm_view_append(uint64_t ev);
// The rows of events older than pm_store_first() go; how many did.
int  pm_view_trim(void);

// A field's text for a filter, or a column's for the table, into `buf`.
const char *pm_field(const struct pmon_rec *r, int field, char *buf, size_t cap);
const char *pm_column(const struct pmon_rec *r, int col, char *buf, size_t cap);
// The field a column filters by, or -1 (Time, Took, Thread).
int pm_column_field(int col);
uint32_t pm_class_colour(int cls);
// A row as a line of tab-separated columns, every column, for Copy.
// The length written; NUL-terminated when cap > 0.
size_t pm_row_text(const struct pmon_rec *r, char *buf, size_t cap);
// Does any column the person reads hold `q` (ASCII case aside)?
int pm_row_has(const struct pmon_rec *r, const char *q);
// The Properties pane for event `ev`.
void pm_props_fill(struct uui_props *p, uint64_t ev);

extern const char *const PM_CLASS_CHOICES[];   // the Class field's values
#define PM_CLASS_CHOICE_COUNT 5

// --- the options (pm_conf.c) ---------------------------------------------------

struct pm_conf {
    int history_mib;          // the store's size
    char columns[256];        // the table's saved layout, uui_table_columns_save()'s
};
void pm_conf_load(struct pm_conf *c);
void pm_conf_save(const struct pm_conf *c);
// Opens the Options window; `on_commit` hears the new options on OK.
void pm_conf_open(struct uapp *a, const struct pm_conf *c, void (*on_commit)(const struct pm_conf *next));
// At start, beside the window's own lookups: binds procmon.ui's options.
int pm_conf_bind(void *builder);

#endif
