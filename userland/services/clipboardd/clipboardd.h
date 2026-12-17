#ifndef CLIPBOARDD_H
#define CLIPBOARDD_H

// clipboardd's two files' shared state: clipboardd.c (the page, the
// objects, the requests) and history.c (Super+V's history).
//
// TWO THREADS: the main one serves requests and sweeps; the history's
// parks on the page's serial and keeps each copy as it lands. g_lock is
// held by either while it touches the objects or the history, and taken
// FIRST -- before the page's own lock, never inside it.
#include <stdint.h>
#include <pthread.h>
#include "base/uclip_page.h"

extern volatile struct clip_page *g_page;
extern uint32_t g_uid;
extern char g_imgdir[48];
extern volatile int g_stop;
extern pthread_mutex_t g_lock;

// --- clipboardd.c ------------------------------------------------------------

// Object `n` is held by the history (`hold` 1) or let go (0): a held one
// outlives the page naming it. Under g_lock.
void object_hold(uint32_t n, int hold);
// A new object of `len` bytes filled with `data`, for a restore too large
// for the page: its number, or 0. Under g_lock.
uint32_t object_filled(const void *data, uint64_t len);
// Object `n` mapped read-only, `len` bytes; NULL when it is gone.
void *object_map(uint32_t n, uint64_t len);
void object_unmap(void *p, uint64_t len);

// Commits a clipboard to the page as clipboardd's own copy (src_pid 0):
// `data` inline, or object `object` when it is nonzero. The new serial,
// or 0 when the page's lock would not come free.
uint32_t page_commit(uint32_t kind, uint32_t count, uint32_t len, const char *data, uint32_t object);

// --- history.c -------------------------------------------------------------

// Creates the history object and loads the account's pins; 0 when the
// history is up. Its thread is started by hist_start().
int  hist_init(void);
void hist_start(void);
void hist_stop(void);   // joins the thread, unlinks the object; pins stay on disk
// A history request (CLIP_REQ_HIST_*): 0 or -errno. Takes g_lock itself.
int  hist_request(const struct clip_req *req);
// Writes the pins hist_request() promised, after its answer is sent.
void hist_flush(void);
// Does the history name this picture file? Under g_lock.
int  hist_names_image(const char *path);

#endif
