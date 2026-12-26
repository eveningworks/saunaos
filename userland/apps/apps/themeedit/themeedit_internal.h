#ifndef THEMEEDIT_INTERNAL_H
#define THEMEEDIT_INTERNAL_H

// The Theme Editor's two halves: themeedit.c (the window, the theme as a
// document, its colours and frame) and themeedit_parts.c (how the theme
// DRAWS things: a part's states and layers, and the sizes).

#include "ui/uapp.h"
#include "ui/uui_builder.h"
#include "ui/utheme_file.h"

enum { ID_TOOLBAR = 1, ID_THEMES, ID_CAPTION, ID_ALIGN, ID_PAD, ID_CORNERS, ID_TASKBAR, ID_PAGE,
       ID_PICK = 20,
       // themeedit_parts.c's, all from here up.
       ID_PARTS = 40, ID_STATES = ID_PARTS, ID_GIVEN, ID_LAYERS, ID_KIND, ID_INSET, ID_CORNER_SHAPE, ID_CORNER, ID_NAME,
       ID_NUDGE, ID_LINE, ID_AT, ID_COLOUR = ID_AT + 4, ID_OWN = ID_COLOUR + 5, ID_PX = ID_OWN + 5, ID_PARTS_END = ID_PX + 5 };
enum { CMD_SAVE = 1, CMD_SAVEAS, CMD_APPLY, CMD_REVERT,
       CMD_ADD_LAYER = ID_PARTS_END, CMD_REMOVE_LAYER };   // two buttons, in the widgets' numbers

extern struct utheme g_edit;      // the theme being edited; its `style` is themeedit_parts.c's to set

// Something in the theme changed: the preview, the title and the commands follow.
void edited(struct uapp *a);

int  parts_init(struct uui_builder *b);         // finds its widgets; 0 with the builder's error set
void parts_loaded(void);                        // g_edit is another theme, or the same read again
void parts_saved(void);
int  parts_dirty(void);
void parts_flush(void);                         // g_edit.style draws what the text says now

void parts_commit(struct uapp *a);              // takes a number still being typed: before a save, another row
void parts_show(int part);                      // the inspector and the middle on ustyle_parts[part]
void parts_show_size(int metric);
int  parts_drawn(int part);                     // the theme has a line for it, in any state
int  parts_size_given(int metric);
// 1 when the widget or command was one of its own.
int  parts_on_widget(struct uapp *a, int id);
int  parts_on_action(struct uapp *a, int code);

#endif
