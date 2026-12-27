#ifndef ULIB_UZIP_H
#define ULIB_UZIP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Reading ONE member out of a .zip archive into a file or memory, and
// writing a new archive -- PKWARE's
// APPNOTE, the subset every archiver writes: stored (method 0) and
// deflated (method 8) members, no encryption, no zip64.
//
// **THE CENTRAL DIRECTORY IS THE INDEX, NEVER A SCAN OF LOCAL HEADERS.**
// It is at the end of the file, it is what unzip(1) and every OS shell
// read, and a member's local header can carry sizes of 0 (bit 3, a
// streamed archive) that only the central record has right.
//
// THE MEMBER'S COMPRESSED BYTES ARE HELD IN MEMORY, its OUTPUT is
// streamed to the file: base/uinflate.h consumes one contiguous input.
// So a 10 MB member costs 10 MB of heap, not the 28 MB it inflates to.
//
// A PARSER HERE REJECTS rather than guesses: every offset is checked
// against the file's size, an entry that does not fit its record is an
// error, and the output must match the CRC-32 and the size recorded for
// it -- or nothing is left at `out_path`.

// Called as the member is written: bytes out so far, and the size it
// will have. Return non-zero to stop, which the extract reports as
// cancelled and cleans up after. May be NULL.
typedef int (*uzip_progress)(void *ctx, unsigned long done, unsigned long total);

// Writes member `name` (its full path in the archive, '/'-separated) of
// `zip_path` to `out_path`, through `<out_path>.part` and a rename, so a
// failed or cancelled extract never leaves a partial file under the
// real name. 0 on success, else a negative errno with `err` a sentence:
// -ENOENT no such member, -ENOTSUP a method/encryption/zip64 this does
// not read, -EINVAL a damaged archive or a CRC/size mismatch,
// -EINTR stopped by `progress`.
int uzip_extract(const char *zip_path, const char *name, const char *out_path,
                 uzip_progress progress, void *ctx, char *err, int errcap);
// The same member into MEMORY: *out (malloc'd, the caller frees it) and
// its length. Refused with -E2BIG when it would be bigger than `max`.
int uzip_read(const char *zip_path, const char *name, size_t max, unsigned char **out, size_t *out_len,
              char *err, int errcap);

// The same member HANDED ON a few KB at a time, never whole in memory or on
// the disk: half a gigabyte of XML read for the part that is wanted. A sink
// answers non-zero to stop (-EINTR). WHETHER THE BYTES WERE RIGHT IS KNOWN AT
// THE END: what a sink made of them counts only once this answers 0.
typedef int (*uzip_sink)(void *ctx, const unsigned char *data, size_t n);
int uzip_stream(const char *zip_path, const char *name, uzip_sink sink, void *ctx, char *err, int errcap);

struct uzip_entry {
    const char *name;        // full, '/'-separated; a folder's ends in '/'
    unsigned long size, packed;
    int64_t mtime;           // seconds since 1970: the Unix time extra, else the DOS date as local time
    unsigned mode;           // permission bits when a Unix system made it, else 0
    unsigned method;         // 0 stored, 8 deflated
    uint32_t crc;
    int is_dir, encrypted;
};
// Every member of the archive, in the central directory's order. Return
// non-zero to stop. 0, or a negative errno as uzip_extract() gives.
typedef int (*uzip_entry_fn)(void *ctx, const struct uzip_entry *e);
int uzip_list(const char *zip_path, uzip_entry_fn fn, void *ctx, char *err, int errcap);

// MANY MEMBERS over one read of the directory. `route` returns the path
// to write a member to, allocated (freed here), or NULL to pass it by; a
// folder's record reaches it too, and the caller makes the folder.
// `progress` sees each member's own bytes. Stops at the first failure --
// or, with `failed` set, tells it and goes on to the next member.
struct uzip_opts {
    void (*failed)(void *ctx, const char *name, const char *why);
    void *failed_ctx;
    int to_fd, out_fd;       // every routed member's bytes to `out_fd`, no file made
    int no_sync;             // files left to the filesystem's own commit, as cp leaves them
};
typedef char *(*uzip_route)(void *ctx, const struct uzip_entry *e);
int uzip_extract_many(const char *zip_path, const struct uzip_opts *o, uzip_route route, void *ctx,
                      uzip_progress progress, void *pctx, char *err, int errcap);

// --- writing ----------------------------------------------------------
//
// A NEW ARCHIVE, a member at a time: begin, add files and folders, end.
// Written to `<out_path>.part` and renamed into place at the end, so a
// failed or cancelled compress never leaves a half archive under the
// real name. Each file is read whole and stored, or deflated when that
// is smaller (`level` 0 always stores); no zip64, so a member must be
// under 4 GiB -- refused, not truncated. The central directory is kept
// in memory until uzip_create_end() writes it.
struct uzip_wentry;
struct uzip_writer {
    int fd;
    char *part, *out;        // heap: uzip_create_end() or _abort() frees them
    struct uzip_wentry *ent;
    int count, cap;
    unsigned long offset;
    char *comment;           // the copied archive's own
    unsigned comment_len;
};
int uzip_create_begin(struct uzip_writer *w, const char *out_path, char *err, int errcap);
// ADDING TO AN ARCHIVE is a new one with the old one's members in it:
// every member of `zip_path` that `drop` does not claim, its packed bytes
// and its records as they are -- one this cannot even read (encrypted,
// another method) included. Right after _begin(), whose out_path may be
// `zip_path` itself.
typedef int (*uzip_drop)(void *ctx, const char *name);
int uzip_copy_from(struct uzip_writer *w, const char *zip_path, uzip_drop drop, void *ctx,
                   char *err, int errcap);
// `name` is the member's path in the archive, '/'-separated, no leading
// '/'. `progress` reports this member's bytes (may be NULL).
int uzip_add_file(struct uzip_writer *w, const char *name, const char *src_path, int level,
                  uzip_progress progress, void *ctx, char *err, int errcap);
// A member from bytes in memory, dated now -- written in the order added,
// so a format whose first member is fixed (OpenRaster's "mimetype",
// stored: level 0) gets it first.
int uzip_add_mem(struct uzip_writer *w, const char *name, const void *data, size_t n, int level,
                 char *err, int errcap);
// A folder record, "name/" -- so an empty folder survives the round trip.
// `src_path` gives its mode and date; NULL for 0755, undated.
int uzip_add_dir(struct uzip_writer *w, const char *name, const char *src_path, char *err, int errcap);
// The member added last: its size, and its size in the archive.
void uzip_added(const struct uzip_writer *w, unsigned long *size, unsigned long *packed);
int uzip_create_end(struct uzip_writer *w, char *err, int errcap);
// Gives up: closes and removes the `.part`, frees the directory.
void uzip_create_abort(struct uzip_writer *w);

#ifdef __cplusplus
}
#endif

#endif
