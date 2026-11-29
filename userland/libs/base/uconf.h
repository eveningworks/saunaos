#ifndef ULIB_UCONF_H
#define ULIB_UCONF_H

#include <stdint.h>
#include "etc_config.h" // the SHARED parser -- see below

#ifdef __cplusplus
extern "C" {
#endif

// /etc access for a ring-3 program: reading and writing `name=value`
// documents.
//
// **The PARSER here is the kernel's own**, compiled a second time into
// libbase (the Makefile's shared-source rule, as with geom.c and
// string.c). Only the I/O is ring-3: `etc_config.c` was split so that
// the half which merely looks at a buffer is freestanding, and the half
// that reaches for `fs.h` lives in `etc_config_file.c`.
//
// That split is the whole point. CLAUDE.md's standing rule is not to
// hand-roll a parser for a config file, and the reason is specific: two
// `name=value` implementations drift, and the drift surfaces as the
// system and `config` disagreeing about what a file says -- the shape
// of bug nobody looks for.
//
// **THIS WAS `wm_conf_*` AND MOVED HERE WHEN IT GOT A SECOND CALLER.**
// It lived in `userland/apps/system/toywm/` while the window manager was the only
// ring-3 thing with an /etc file of its own; the File Manager, which
// remembers each pane's directory in ~/.config/files.conf, is the second.
// `wm_conf_*` still exists and now delegates -- the WM's own wrapper
// also answers `wm_setting_generation()`, which is about the SETTINGS
// REGISTRY rather than about a file and stays there.
//
// The document is allocated AT THE FILE'S SIZE (etc_config.h), from
// uconf_mem below; ETC_CONFIG_FILE_MAX is the sanity bound in both
// rings, so a file too large for the kernel is too large here.

// Ring 3's allocator for the shared parser's documents: malloc/free.
extern const struct etc_config_mem uconf_mem;

// Reads a whole config file into `buf`, allocated at its size: FREE IT
// with etc_config_buf_free(), on every path, success or not (a failed
// load leaves nothing to free, and freeing it is still safe). 0 if the
// file is missing, unreadable, empty, or over ETC_CONFIG_FILE_MAX -- the
// last REFUSED rather than truncated, since a truncated config file
// parses as a valid one with entries missing. A load never frees what
// `buf` held before: a buffer reused for a second load is freed first.
//
// ANSWERED FROM A PER-PROCESS CACHE while the path's fs_generation_of()
// has not moved, so asking again costs a syscall and a copy, not a read.
// A write through a hard link to the file is NOT seen (uconf.c).
int uconf_load(const char *path, struct etc_config_buf *buf);

// The cache's total-bytes cap (UCONF_CACHE_BYTES), for the tests: set
// it (returns the old one), and see how often a document could not be
// kept because of it and whether that has been said.
uint32_t uconf_cache_set_cap(uint32_t bytes);
unsigned long long uconf_cache_cap_hits(void);
int uconf_cache_cap_said(void);

// Re-reads every cached file whose generation moved, so the next
// uconf_load() of it is answered from memory -- for a worker thread to
// run when a change notification arrives, before the thread that owes a
// frame asks (toywm's config refresh). Returns how many it read.
int uconf_cache_refresh(void);

// Files read from disk through the cache (each miss and each refresh) by
// the thread that last called uconf_count_thread() -- a compositor names
// its frame thread -- and how many paths are cached: what a test asks to
// prove a frame read nothing.
void uconf_count_thread(void);
unsigned long long uconf_thread_reads(void);
int uconf_cache_slots(void);

// Every file in `dir` (whose name ends in `suffix`, if one is given) read
// into the cache: what a thread that will trust the cache asks on another
// thread before it starts, so its first look at a setting is not a read.
// The cache's byte cap still holds. Returns how many were there to read.
// uconf_warm_home() does it in the person's config folder.
int uconf_warm(const char *dir, const char *suffix);
int uconf_warm_home(const char *suffix);

// TRUST THE CACHE ON THE COUNTED THREAD: its uconf_load() of a cached path
// answers what is cached without asking the kernel whether the file moved
// (that ask is a path walk under the volume's lock), and uconf_generation()
// answers the cached generation. A cached MISS still reads. Sound only
// while another thread runs uconf_cache_refresh() whenever files may have
// changed and the trusted thread learns of a change only after it --
// dconf's shape, toywm's frame thread (wm_watch.c).
void uconf_trust_cache(int on);
// 1 on the thread uconf_trust_cache() trusts: what another cache (the
// settings library's kernel values) asks before answering from memory.
int uconf_trusted_here(void);

// One key from a file -- a uconf_load() and a parse per call. Prefer
// uconf_load() + etc_config_buf_get() when asking several questions.
int uconf_get(const char *path, const char *key, char *out, uint32_t out_size);

// The same, scoped to `[section]` -- NULL or "" is top level, which is
// what the two unsuffixed calls pass. See etc_config.h for the format.
int uconf_get_in(const char *path, const char *section, const char *key,
                 char *out, uint32_t out_size);

// One key's value ALLOCATED at its length (the caller frees it), or NULL
// when the key is absent or memory is out -- what a value with no bound
// of its own (an Exec=, an Args=) is read with: etc_config_buf_get()
// cuts a value to the buffer it is handed. `_in_or_top` asks `[section]`
// first, then the top level, as etc_config_buf_get_in_or_top() does.
char *uconf_buf_dup(const struct etc_config_buf *buf, const char *section, const char *key);
char *uconf_buf_dup_in_or_top(const struct etc_config_buf *buf, const char *section,
                              const char *key);

// Writes one key, rewriting the document around it. Creates the file if
// it is missing. 0 if the write failed -- including a SHORT write,
// which is a failure and not a partial success: a config file half
// rewritten parses, with the tail of the document gone.
int uconf_set(const char *path, const char *key, const char *value);

int uconf_set_in(const char *path, const char *section,
                 const char *key, const char *value);

// Removes `key` from the file, rewriting the document around it. The
// rewriter treats a NULL value as a removal, so this is uconf_set()
// with one argument -- named rather than spelled at the call sites,
// because "set it to nothing" and "take it out" are different requests
// and only one of them is what a NULL means here.
int uconf_unset(const char *path, const char *key);

// ---- the person's layer over /etc (users stage D1b) --------------------
//
// A settings file has two layers: `/etc/<file>`, the machine's, and
// `$XDG_CONFIG_HOME/<file>`, the person's -- the same basename, XDG's
// ~/.config over /etc/xdg and HKCU over HKLM. A read asks the person's
// file first, KEY BY KEY, and falls back to the machine's; it never
// consults a schema (base/usetting_schema.h routes the WRITES by
// `Scope=`, so a machine key does not land in the person's file).
//
// NO PERSON'S LAYER FOR ROOT, OR WITHOUT XDG_CONFIG_HOME: a root
// service has no such variable (init sets it only for a `User=` one), and
// a root process that inherited one -- `sudo`, a tool privd elevated --
// is refused it by euid, so nothing a person writes can steer a root
// process and no root write lands in a home. Only a file directly in
// /etc has a person's half.

// The person's half of `etc_path` ("/etc/desktop.conf" ->
// "/home/user/.config/desktop.conf"). 1 with `out` filled; 0 when there
// is no person's layer (above) or `etc_path` is not a file in /etc; -1
// when the path does not fit `out` -- never a truncated path. At
// UCONF_USER_PATH_MAX (PATH_MAX, past which no path opens) -1 means the
// person's layer CANNOT be reached: a read uses the machine's alone and
// says so once, a write is refused.
#define UCONF_USER_PATH_MAX 4096
int uconf_user_path(const char *etc_path, char *out, uint32_t cap);

// uconf_get() through both layers: the person's value if their file has
// the key, else the machine's.
int uconf_get_layered(const char *etc_path, const char *key, char *out, uint32_t out_size);

// Both documents, for a reader asking several keys (one load each). The
// person's is invalid when there is no such layer or file. Free with
// uconf_layers_free() on every path.
struct uconf_layers {
    struct etc_config_buf user, machine;
};
// 1 when either document was read.
int uconf_load_layered(const char *etc_path, struct uconf_layers *l);
int uconf_layers_get(const struct uconf_layers *l, const char *key, char *out,
                     uint32_t out_size);
void uconf_layers_free(struct uconf_layers *l);

// ---- an app's own file, named by its BARE NAME (users stage D1c) --------
//
// A path that does not start with `/` names an APP'S OWN FILE --
// "taskmgr.conf", "savers/starfield.conf" -- KConfig's
// openConfig("taskmgrrc") shape: uconf_load(), uconf_get*() and
// uconf_set*()/uconf_unset() take it where they take a path. A READ is
// the person's keys over the machine's (`$XDG_CONFIG_HOME/<name>` over
// `/etc/<name>`, key by key, sections kept; an empty value is none); a
// WRITE goes to the person's file alone, making its folders, or to
// `/etc/<name>` where there is no person's layer (root). A name with an
// empty, `.` or `..` component is refused.
//
// AN UNSET MUST NOT LET THE MACHINE'S VALUE SHOW AGAIN -- a "forget" that
// forgets nothing -- so an unset of a key /etc also has leaves a
// TOMBSTONE in the person's file, `<key>[$d]=1` (KConfig's deletion
// mark), which a read takes the machine's key out under; a set removes
// it. An unset succeeds once the key reads as absent, either file having
// it or not. A whole-file reader sees the tombstone lines as they are.

// Whole-file readers of an app's own file (a line list, not key=value):
// the person's file if it exists, else /etc's. 1 with `out` filled.
int uconf_own_read_path(const char *name, char *out, uint32_t cap);
// Where a whole-file WRITER of it writes -- the person's, its folders
// made, or /etc's with no person's layer. 0 refuses the write.
int uconf_own_write_path(const char *name, char *out, uint32_t cap);

// sys_fs_generation_of() for a path or a bare name -- for a name, a
// number that moves when EITHER layer is written. Compare for equality.
long long uconf_generation(const char *path);

// Makes the person's config directory ($XDG_CONFIG_HOME) when it is
// missing, 0700 as the XDG spec asks of a writer -- a fresh home has
// none until the first setting is changed. 1 when it exists afterwards.
int uconf_user_dir_ensure(void);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UCONF_H
