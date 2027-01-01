// The calls the fd layer makes for a file it holds open for writing, and a
// program's unlink(): fs.h's, except that on a removable disk the change is SETTLED at most
// once a second -- at a file's close (fs_settle_path()), by a later write,
// at the writer's exit or by a thread -- rather than before each call
// returns: vfs.c's owe(). Any other call by path has no close to wait for:
// use fs.h's.
#ifndef FS_DEFER_H
#define FS_DEFER_H

#include <stdint.h>

int fs_touch_deferred(const char *path);
int fs_set_mtime_deferred(const char *path, uint64_t epoch, uint32_t nsec);
int fs_create_excl_deferred(const char *path);
int fs_delete_deferred(const char *path);   // no close either: a tree of files is deleted one by one
int fs_write_deferred(const char *path, const char *data, int append);
int fs_write_range_deferred(const char *path, uint64_t offset, const void *buf, uint32_t len);

// fs_read_range() from a lock-free SYS_READ (no kernel lock, interrupts
// off): the bytes read, or -1 to DECLINE having changed nothing -- a
// backend neither fs_ops.mpsafe nor with a read_range_nowait() that could
// answer, a mount table mid-change, a busy mount lock, or the cache
// simulator on. Never sleeps. `kind` is the file's fs_lockless_at(): with
// FS_LOCKLESS_WRITE (an mpsafe backend) the mount's lock is trylocked,
// without it taken shared for a read_range_nowait().
int fs_read_range_lockless(const char *path, uint64_t offset, void *buf, uint32_t len, unsigned kind);

// fs_write_range_deferred() from a lock-free SYS_WRITE: -1 to DECLINE
// having changed nothing (the read's reasons, a read-only mount, a path
// the image cache may hold), 0 when the backend refused or ran out (a
// write may be partial, so never declined after), 1 written, 2 written
// and a watcher is OWED its note -- the caller takes the kernel lock for
// fs_note_watchers(). `offset` may be FS_OFFSET_END; `*size_out` is the
// file's size after the write, read under the same mount lock.
int fs_write_range_lockless(const char *path, uint64_t offset, const void *buf, uint32_t len,
                            uint64_t *size_out);
// What a lock-free call may try on `path`'s mount, for open()'s hint
// (open_file.file.lockless): FS_LOCKLESS_READ for an fs_ops.mpsafe mount
// with no device or a backend with read_range_nowait(), FS_LOCKLESS_WRITE
// too for the first. Under the kernel lock.
// The longest call either path takes lock-free: interrupts are off for all
// of it -- a latency bound, not a size limit.
#define FS_LOCKLESS_MAX   (64u * 1024u)
#define FS_LOCKLESS_READ  1u
#define FS_LOCKLESS_WRITE 2u
unsigned fs_lockless_at(const char *path);
// The fswatch note a lock-free write owed, under the kernel lock.
void fs_note_watchers(const char *path);

// The close: settle the volume holding `path` if a deferred call there
// left anything owed, unless the last settle is under a second old. A
// no-op on a fixed disk, or when nothing is owed.
void fs_settle_path(const char *path);

// A process is gone, its files closed: settle every volume it left owed.
void fs_settle_exit(int tgid);

// Whether a close may leave its settle to the thread; the old answer. For
// a test, which stands in for it.
int fs_settle_thread_for_test(int running);

#endif
