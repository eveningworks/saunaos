#ifndef WM_CLIP_HISTORY_H
#define WM_CLIP_HISTORY_H

// CLIPBOARD HISTORY's data for the emoji panel's Clipboard tab (Super+V):
// clipboardd's summaries (base/uclip_page.h, CLIP_HIST_NAME) turned into
// uui_cliplist rows -- a line of the copy, "Notepad · 2 minutes ago", a
// picture's thumbnail -- and the four things a row can be asked to do.
// The panel itself (layout, keys, drawing) is emoji_picker.c's.
//
// THE PAYLOADS STAY IN clipboardd: a pick asks it to put the entry back on
// the clipboard (CLIP_REQ_HIST_RESTORE), then asks the focused window to
// paste (WIN_EV_PASTE), which the app answers with its own paste key.
#include "ui/uui_cliplist.h"

// Reads the history again and lists the entries matching `query` (case
// ignored, in the text, the file names and the program; "" lists all).
// The number listed.
int clip_history_load(const char *query);
const struct uui_cliplist_row *clip_history_rows(int *count);
// Has clipboardd's history changed since the last load?
int clip_history_stale(void);
// How many entries there are in all, the query aside.
int clip_history_total(void);

// Row `i`'s footer: "Text · 46 characters", "3 files", "Picture".
void clip_history_summary(int i, char *out, int cap);

// Row `i` back on the clipboard, then pasted into window `kt` (an index
// into windows[], -1 for none). 1 when the clipboard holds it.
int clip_history_paste(int i, int kt);
// 0 when done, -errno when clipboardd refused.
int clip_history_toggle_pin(int i);
int clip_history_remove(int i);
int clip_history_clear(void);

// `gui emoji --json`'s part for the tab: the rows listed.
struct dbg_out;
void clip_history_report(struct dbg_out *o);

#endif
