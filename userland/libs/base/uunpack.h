#ifndef ULIB_UUNPACK_H
#define ULIB_UUNPACK_H

// WHERE A MEMBER GOES, for tar and unzip: its name under the folder it is
// unpacked in, the folders above it made, a file already there replaced,
// kept or asked about, and a name that would leave the folder refused
// (base/uarchive.h's uarchive_name_safe()). What is refused is said on
// stderr, and `failed` is set.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum uunpack_there { UUNPACK_REPLACE, UUNPACK_KEEP, UUNPACK_ASK };

struct uunpack {
    const char *prog;           // what a message starts with
    const char *dir;            // the folder, NULL for the current one
    int strip;                  // leading parts of each name dropped (tar --strip-components)
    int flat;                   // the last part alone (unzip -j)
    enum uunpack_there there;   // a file that exists already
    int failed;
    int took;                   // the last member named has a place here, folder or file
    // The module's own: folders made here get their mode and date at the
    // end -- a file made inside moves the date, and a mode without `w`
    // would keep it out.
    struct uunpack_folder { char *path; int64_t mtime; unsigned mode, allowed; } *folder;
    int nfolder, folder_cap;
    int slash_said;
};

// The path for a member -- heap, the caller's -- its parents made. NULL
// for a folder (made), a file that is kept, and one refused.
char *uunpack_to(struct uunpack *u, const char *name, int is_dir, unsigned mode, int64_t mtime);

// The same path and nothing made or asked: what a hard link's target is
// called here. NULL when the name is refused or nothing is left of it.
char *uunpack_path(struct uunpack *u, const char *name);

// Folders' modes and dates; frees what `u` holds.
void uunpack_end(struct uunpack *u);

#ifdef __cplusplus
}
#endif

#endif
