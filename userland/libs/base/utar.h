#ifndef ULIB_UTAR_H
#define ULIB_UTAR_H

// TAR ARCHIVES, plain or gzipped, and a lone .gz file -- reading members
// out, listing them, and writing a new archive. POSIX ustar, plus what
// GNU tar and every other writer put in it: a GNU long name ('L', 'K')
// and a pax record's path, linkpath, size and mtime. Permissions and
// dates go both ways; a member is made with its mode less the umask.
//
// **A TAR HAS NO INDEX**, unlike a zip's central directory: listing it
// and taking one member out both walk the whole stream from the start,
// and a .tar.gz has to be inflated all the way through to do it. The
// COMPRESSED file is held in memory for that (a .tar.gz of a few hundred
// MB is the limit); the inflated stream never is.
//
// A PARSER HERE REJECTS rather than guesses: a header whose checksum
// does not match ends the walk with an error, and an extracted member
// must come out at the size its header gave -- or nothing is left at
// its path.

#include <stdint.h>
#include "base/uinflate.h"

#ifdef __cplusplus
extern "C" {
#endif

enum utar_kind { UTAR_NONE, UTAR_TAR, UTAR_TGZ, UTAR_GZ };

// By name: .tar, .tar.gz/.tgz, and any other .gz (one compressed file).
enum utar_kind utar_kind_of(const char *path);

typedef int (*utar_progress)(void *ctx, unsigned long done, unsigned long total);

struct utar_entry {
    const char *name;            // full, '/'-separated; a folder's ends in '/'
    unsigned long long size;
    int64_t mtime;               // seconds since 1970
    unsigned mode;               // permission bits, 07777
    int is_dir;
    char type;                   // the header's: '0' a file, '5' a folder, '1' a hard link, '2' a symbolic one...
    const char *link;            // what a link names, else ""
    unsigned uid, gid;
    const char *uname, *gname;   // "" when the archive gives none
};
// Return non-zero to stop.
typedef int (*utar_entry_fn)(void *ctx, const struct utar_entry *e);

// What a caller that is not opening a file by its name says. With one of
// these the input is a tar whatever it is called, gzipped or not by its
// first bytes; with NULL its NAME says what it is.
struct utar_opts {
    int from_fd, fd;             // read `fd`, not the path (which only names it in an error)
    utar_entry_fn other;         // links, devices, FIFOs: never extracted, passed by unsaid when NULL
    void *other_ctx;
    int to_fd, out_fd;           // every routed member's bytes to `out_fd`, no file made
    int no_sync;                 // files left to the filesystem's own commit, as cp leaves them
};

// Every file and folder, in the archive's order. A lone .gz lists one
// member: its name without the .gz, its size from the gzip trailer. 0,
// or a negative errno with `err` a sentence.
int utar_list(const char *path, const struct utar_opts *o, utar_entry_fn fn, void *ctx, char *err, int errcap);

// Writes member `name` of `path` to `out_path`, through `<out_path>.part`
// and a rename. 0, or -ENOENT no such member, -EINVAL a damaged archive,
// -EINTR stopped by `progress`, -ENOMEM, -EIO.
int utar_extract(const char *path, const char *name, const char *out_path,
                 utar_progress progress, void *ctx, char *err, int errcap);

// MANY MEMBERS IN ONE PASS -- a tar has no index, so taking members out
// one utar_extract() at a time walks (and inflates) the whole archive
// for each. `route` sees every member in order and returns the path to
// write it to, allocated (freed here), or NULL to pass it by (a folder's
// record included: the caller makes the folder). Each file written goes through
// `<out>.part` and is checked against its size. Stops at the first
// failure. `progress` sees the bytes written of all the members taken.
typedef char *(*utar_route)(void *ctx, const struct utar_entry *e);
int utar_extract_many(const char *path, const struct utar_opts *o, utar_route route, void *ctx,
                      utar_progress progress, void *pctx, char *err, int errcap);

// --- writing ----------------------------------------------------------
//
// Begin, add files and folders, end -- into `<out_path>.part`, renamed
// into place at the end, or to an open descriptor (a pipe). A file is
// STREAMED in, so a big one costs no more memory than a small one;
// gzipped as it goes when asked (base/uinflate.h's udeflate_gz_piece()),
// at `level` (a udeflate_level, or 0 for UDEFLATE_NORMAL).
struct utar_writer {
    int fd, gz;
    char *part, *out;   // heap, NULL to a descriptor: utar_create_end() or _abort() frees them
    unsigned char *buf, *zbuf;
    unsigned long fill, cap, zcap;
    struct udeflate_gz gzs;
    unsigned uid, gid;           // whose names `uname` and `gname` are
    int named;
    char uname[32], gname[32];   // the header's own field sizes
};
int utar_create_begin(struct utar_writer *w, const char *out_path, int gzip, int level,
                      char *err, int errcap);
// `fd` stays the caller's to close.
int utar_create_fd(struct utar_writer *w, int fd, int gzip, int level, char *err, int errcap);
int utar_add_file(struct utar_writer *w, const char *name, const char *src_path,
                  utar_progress progress, void *ctx, char *err, int errcap);
// `src_path` gives the folder's mode, date and owner; NULL for 0755, no date.
int utar_add_dir(struct utar_writer *w, const char *name, const char *src_path, char *err, int errcap);
int utar_create_end(struct utar_writer *w, char *err, int errcap);
void utar_create_abort(struct utar_writer *w);

#ifdef __cplusplus
}
#endif

#endif
