#ifndef UUI_FILEVIEW_INTERNAL_H
#define UUI_FILEVIEW_INTERNAL_H

// Between uui_fileview.c and uui_fileview_desk.c alone.
#include "ui/uui_fileview.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// --- uui_fileview.c's, shared with the desktop mode ---
const struct ulist_entry *fv_entry(const struct uui_fileview *fv, int row);
const char *fv_dir(const struct uui_fileview *fv);
char *fv_entry_path(const struct uui_fileview *fv, const struct ulist_entry *e);
void fv_display_name(const struct uui_fileview *fv, const struct ulist_entry *e, char *out, int cap);
const char *fv_icon_name(const struct uui_fileview *fv, const struct ulist_entry *e);
int  fv_faded(const struct uui_fileview *fv, int row);
void fv_report_select(struct uui_fileview *fv);
void fv_empty_press(struct uui_fileview *fv, int cx, int cy, unsigned mods);
int  fv_press_mods(struct uui_fileview *fv, int prev, int row, unsigned mods);
// A press on `row` with no modifier: opened when it is the second of a double click.
int  fv_press_double(struct uui_fileview *fv, int row);
// The rect this motion changed, added to (the damage op answers it).
void fv_damage(struct uui_fileview *fv, int x, int y, int w, int h);

// --- uui_fileview_desk.c's, called for the mode ---
void dk_listed(struct uui_fileview *fv);
void dk_draw(struct ugfx_surface *s, const struct uui_fileview *fv);
int  dk_hit(const struct uui_fileview *fv, int cx, int cy);
int  dk_hover(struct uui_fileview *fv, int cx, int cy);
int  dk_press(struct uui_fileview *fv, int cx, int cy, unsigned mods);
int  dk_drag(struct uui_fileview *fv, int cx, int cy);
void dk_release(struct uui_fileview *fv);
int  dk_key(struct uui_fileview *fv, int key);
int  dk_rename_rect(const struct uui_fileview *fv, int row, int *x, int *y, int *w, int *h);
// The label row `row` is renamed by, or NULL: by its file's name.
const char *dk_rename_label(const struct uui_fileview *fv, int row);
const char *dk_drop_says(const struct uui_fileview *fv);
void dk_carry(struct uui_fileview *fv, int on);
int  dk_drag_over(struct uui_fileview *fv, int cx, int cy, const struct uui_drag *d);
int  dk_drop(struct uui_fileview *fv, int cx, int cy, const struct uui_drag *d);

#ifdef __cplusplus
}
#endif

#endif
