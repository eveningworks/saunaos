#ifndef DESKTOP_INTERNAL_H
#define DESKTOP_INTERNAL_H

// Private to the desktop's files (desktop.c: the icons; desktop_wallpaper.c:
// the background; desktop_thumbs.c: the pictures on the icons), the way wm_internal.h is to the WM's. Not for anything
// else in toywm, which uses desktop.h.

// The background settings, read again: a changed picture, mode or colour
// starts a decode on the worker (the first call is the initial load).
void desktop_wall_reload(void);
// A finished decode installed, once a frame.
void desktop_wall_poll(void);

// --- shared with desktop_thumbs.c -----------------------------------------
//
// desktop.c's item list: EVERY PER-ITEM ARRAY is indexed by the item and
// `g_item_cap` long, grown together by items_reserve() -- the thumbnails'
// through desktop_thumbs_grow() -- so NOTHING KEEPS A POINTER into one
// across a reload; an index is what is kept.
#include <stdint.h>
struct ulist_entry;
struct ufolderopts;
extern struct ulist_entry *g_files;
extern int g_file_count, g_item_cap;
extern struct ufolderopts g_fo;          // the File Manager's Folder Options
#define DESKTOP_PEEKS 2                  // pictures shown on a folder's front
int desktop_item_is_launcher(int i);
int desktop_item_is_dir(int i);
char *desktop_item_path(int i);          // heap; NULL when out of memory
void desktop_damage_icon(int i);
void desktop_spawn_argv(char *const *argv);
void desktop_spawn_batch(char *const *argv, void *ctx);   // uargbatch()'s callback
void desktop_paths_free(char **p, int n);   // a list of heap paths, and the list

// desktop_thumbs.c: the item list changed, wholesale or one item.
int desktop_thumbs_grow(int old_cap, int cap);
void desktop_thumbs_reset(void);
void desktop_thumb_forget(int i);
void desktop_thumbs_poll(void);          // once a frame
// Item i's own thumbnail exists (and how many folder peeks); draws it, 0
// when there is none; draws a folder's peeks over its icon.
int desktop_thumb_shown(int i, int *peeks);
int desktop_thumb_draw(int i, int x, int y, int px, int video, uint8_t op);
void desktop_peeks_draw(int i, int x, int y, int px, uint8_t op);

#endif
