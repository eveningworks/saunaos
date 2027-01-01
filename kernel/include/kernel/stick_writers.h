// WHO IS WAITING FOR WHICH REMOVABLE DISK (vfs.c's settle()): one entry per
// process and mount, from the change it made through an open file until
// that change has landed there -- or has not, and the process was told.
//
// Per process, not per disk: an error told to another writer is an error
// lost, and a program that never wrote to the stick must neither wait for
// it nor fail because of it.
//
// Its own spinlock, never the mount's: a process exits without waiting for
// a minute-long check of a stick it has nothing on.
#ifndef STICK_WRITERS_H
#define STICK_WRITERS_H

#include <stdint.h>

struct mount;

// `tgid` changed `m`. 0 when there was no memory to remember it: settle now.
int stick_wrote(const struct mount *m, int tgid);

// A settle of `m` starts: every change so far is IN FLIGHT with it, those an
// unfinished settle carries included -- this one cannot end before they do
// (a tfs3 commit drops the mount's lock). Then it ended. Under the mount's
// lock, both.
uint32_t stick_settle_begin(const struct mount *m);
void stick_settle_end(uint32_t flight, int ok);

// A mount `tgid` still has something on -- not landed, or failed and not
// told -- other than `but`; NULL for none. `*gen` is its generation then.
const struct mount *stick_waits(int tgid, const struct mount *but, uint32_t *gen);
int stick_unsettled(int tgid, const struct mount *m);   // owed or in flight there

// Was a change of `tgid`'s lost there? Said ONCE, as Linux's fsync() says a
// write-back error. NULL: on any mount.
int stick_take_failure(int tgid, const struct mount *m);

void stick_forget_process(int tgid);
void stick_forget_mount(const struct mount *m);   // unmounted: its last sync was its settle

#endif
