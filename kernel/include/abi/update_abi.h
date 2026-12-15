#ifndef ABI_UPDATE_ABI_H
#define ABI_UPDATE_ABI_H

// The contract between /bin/update and the kernel for a replacement
// staged across a reboot (docs/design/update-design.md, "Applying at boot").
//
// /bin/update downloads each file to `<target>` UPDATE_STAGED_SUFFIX,
// verifies it, and appends `<target>\n` to UPDATE_PENDING_PATH. At the
// next boot the kernel renames every staged file over its target BEFORE
// it spawns init, so nothing has a library mapped while it changes --
// Windows' PendingFileRenameOperations, which smss applies for the same
// reason. An OLD userland writes this list and a NEW kernel reads it, so
// the format only ever grows.
//
// A line names the TARGET only: the source is always the target plus
// the suffix, so the list cannot move an arbitrary file anywhere.
//
// A line `-<target>` REMOVES that file: one an update no longer ships,
// whose removal waits for the boot with the rest of the set (a library
// still mapped must not vanish under its process). A directory is never
// removed. A kernel that predates this skips the line as malformed.
//
// A LIST IS APPLIED WHOLE OR SET ASIDE: an empty one is removed; one that
// ends without its newline (a cut mid-write) or holds a NUL never has its
// last line applied; and one with a line that fails goes to
// UPDATE_PENDING_FAILED_PATH -- a kept list blocks every later update.
#define UPDATE_REMOVE_PREFIX '-'
#define UPDATE_PENDING_PATH  "/var/lib/update/pending"
// A list the boot could not apply whole, set aside so it blocks nothing.
#define UPDATE_PENDING_FAILED_PATH "/var/lib/update/pending.failed"
#define UPDATE_STAGED_SUFFIX ".upd"
// THE UPDATE NEEDS THE MACHINE RESTARTED, not only its programs: written by
// the updater when it installs a kernel, or replaces a module that is
// loaded -- Debian's /var/run/reboot-required. A soft restart
// (INITCTL_SOFT_RESTART) that finds it restarts the machine instead.
// Deleted by the kernel at boot, which is what it asked for; not under
// /run, which a boot does not empty.
#define UPDATE_REBOOT_REQUIRED_PATH "/var/lib/update/reboot-required"

// A file a RUNNING process may page in by path: a library, and a font
// (ring 3's glyph cache maps its fallback faces). Replacing or removing
// one waits for the boot -- a page read after the change would come from
// another file, or kill the process if the file is gone.
static inline int update_starts_with(const char *s, const char *prefix) {
    while (*prefix)
        if (*s++ != *prefix++) return 0;
    return 1;
}
static inline int update_paged_by_path(const char *path) {
    return update_starts_with(path, "/lib/") || update_starts_with(path, "/usr/share/fonts/");
}

#endif
