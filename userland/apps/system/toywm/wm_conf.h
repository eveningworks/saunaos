#ifndef WM_CONF_H
#define WM_CONF_H

#include <stdint.h>
#include "etc_config.h"    // the SHARED parser -- see below
#include "setting_abi.h"   // struct setting_msg, SETTING_OP_*

// The ring-3 WM's /etc access: reading and writing `name=value`
// documents, and asking whether any setting has changed.
//
// **The PARSER here is the kernel's own**, compiled a second time into
// libbase (the Makefile's shared-source rule, as with geom.c and
// string.c). Only the I/O is ring-3: `etc_config.c` was split so that
// the half which merely looks at a buffer is freestanding, and the half
// that reaches for `fs.h` lives in `etc_config_file.c`.
//
// That split is the whole point. CLAUDE.md's standing rule is not to
// hand-roll a parser for a config file, and the reason is specific:
// two `name=value` implementations drift, and the drift surfaces as the
// system and `config` disagreeing about what a file says -- which is
// the shape of bug nobody looks for. The WM reads .desktop entries and
// writes its own icon positions, so it needed the parser more than
// anything else in ring 3 does.
//
// uconf_load()'s contract, unchanged: the document is allocated at the
// file's size, FREED with etc_config_buf_free() on every path, and a
// file over ETC_CONFIG_FILE_MAX is refused rather than truncated.
//
// **THE FRAME'S THREAD ALONE**, with wm_conf_get(): both walk the queued
// writes, which the frame frees. A job on the worker calls uconf_load().
int wm_conf_load(const char *path, struct etc_config_buf *buf);

// One key from a file. Prefer wm_conf_load() + etc_config_buf_get()
// when asking a file more than one question: this re-reads the whole
// document per call, which is what made a nine-entry desktop reload
// cost 54 whole-file reads before anyone measured it.
int wm_conf_get(const char *path, const char *key, char *out, uint32_t out_size);

// Sets a key, creating the file if needed. Every other line is preserved
// verbatim, comments included.
//
// **WRITTEN BEHIND, ON THE WORKER** (base/uworker.h; dconf's writer shape):
// a write is a read, a rewrite and a commit under the volume's lock, so the
// frame only QUEUES it, and wm_conf_get() answers a queued value at once.
// Returns 1 once queued (0 out of memory); a write that then fails is
// logged. wm_conf_load()'s whole document has the queued writes applied.
int wm_conf_set(const char *path, const char *key, const char *value);

// Removes a key, written behind the same way; 1 once queued.
int wm_conf_unset(const char *path, const char *key);
// A write to `path` is queued or on the worker: another process reading the
// file now reads it without that write (the desktop shell's pins).
int wm_conf_writing(const char *path);

// A SETTING written on the worker, the same way (usetting_set(): a file
// rewritten, or the kernel asked to write one). `done(rc, ctx)` runs on the
// frame with usetting_set()'s answer once it has taken, and may be NULL;
// `name` and `value` are copied. A refusal with no `done` is logged.
// Returns 0 when it could not be queued -- and then `done` never runs.
int wm_setting_set(const char *name, const char *value, void (*done)(int rc, void *ctx), void *ctx);

// Each frame: hands queued writes to the worker. wm_conf_drain() waits, at
// an exit (not a frame), until the worker has done everything asked of it,
// calling `polls` to take the other modules' finished jobs; at most 5 s.
void wm_conf_poll(void);
void wm_conf_drain(void (*polls)(void));

// The settings registry's generation counter. Moves whenever any
// setting changes, from anywhere -- Control Panel, `config`, or a hand
// edit followed by `config reload`. The compositor compares it once per
// frame to decide whether to re-read its own settings, which is free
// unless something actually changed.
//
// A REAL GENERATION IS NEVER 0 (setting_abi.h), which is what makes the
// usual `static uint32_t g_seen_generation;` poller adopt on its FIRST
// poll rather than sitting on its compiled-in defaults until something
// else moves the counter. 0 is also what this returns when the syscall
// fails, so a failure re-reads rather than silently keeping stale
// values.
uint32_t wm_setting_generation(void);
// Re-reads the timezone and the region when the settings registry has moved:
// once a second, from wm.c (a compare while nothing moved).
void wm_locale_sync(void);

#endif
