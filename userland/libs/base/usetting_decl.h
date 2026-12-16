#ifndef ULIB_USETTING_DECL_H
#define ULIB_USETTING_DECL_H

// WHERE A SETTING'S DECLARATION AND TEXT ARE READ FROM: one file per
// area, a `[section]` per setting, in two layers --
//
//   /usr/share/settings/<ns>.conf   what the OS ships; an update replaces it
//   /etc/settings.d/<ns>.conf       the machine's own: a key here wins over
//                                   the shipped one, key by key, and a
//                                   section here may declare a new setting
//
// so `desktop.icon_size` is `[icon_size]` in desktop.conf, and the pages'
// own text (`category.<C>`, `group.<C>.<G>`) is sections of pages.conf.
// GSettings' shape (a schema file per area under /usr/share, overrides
// beside it) rather than a file per key; the keys themselves are
// base/usetting_text.h's and base/usetting_schema.h's.
//
// EACH FILE IS INDEXED ONCE PER PROCESS, by section, and kept while its
// generation (base/uconf.h) holds: a lookup copies one section's few
// lines, never rescans a file of many settings.
#include <stdint.h>
#include "etc_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USETTING_DECL_SHIPPED_DIR "/usr/share/settings"
#define USETTING_DECL_LOCAL_DIR   "/etc/settings.d"
#define USETTING_DECL_SUFFIX      ".conf"
// The stem whose sections are the pages and categories, not settings --
// so no namespace may be called this.
#define USETTING_DECL_PAGES       "pages"

// One section's keys from each layer, as top-level `key=value` lines.
// Owned: usetting_decl_close() on every path (safe after a failed open).
struct usetting_decl {
    struct etc_config_buf local, shipped;
};

// 1 when either layer has `[section]` in `<stem>.conf`.
int usetting_decl_open(const char *stem, const char *section, struct usetting_decl *d);
// The same for "<ns>.<name>", split at its FIRST dot.
int usetting_decl_open_qualified(const char *qualified, struct usetting_decl *d);
// A key, the machine's layer first. 0 (and "") when neither has it.
int usetting_decl_get(const struct usetting_decl *d, const char *key, char *out,
                      uint32_t cap);
void usetting_decl_close(struct usetting_decl *d);
// open + get + close, for one question.
int usetting_decl_get1(const char *stem, const char *section, const char *key, char *out,
                       uint32_t cap);

// Every section of every `<stem>.conf` in both directories, once each,
// stems in name order (pages.conf's too -- a caller after settings skips
// USETTING_DECL_PAGES). `d` is that section, already opened: the callback
// must not close it. Nonzero from `fn` stops the walk and is returned.
typedef int (*usetting_decl_each_fn)(const char *stem, const char *section,
                                     const struct usetting_decl *d, void *ctx);
int usetting_decl_each(usetting_decl_each_fn fn, void *ctx);

// Every declaration file read and indexed now (a missing local one cached
// as missing), for a thread that will trust uconf's cache later
// (uconf_trust_cache()). Returns how many files exist.
int usetting_decl_warm(void);

#ifdef __cplusplus
}
#endif

#endif
