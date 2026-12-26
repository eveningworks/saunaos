// dossnap16.h -- A DOS MACHINE SAVED AND PUT BACK (dossnap16.c): a snapshot of
// a running program -- the CPU, memory, every device, DOS's files and the shell
// -- taken between two emulated milliseconds and restored into a fresh machine,
// in this run or a later one (docs/design/dos-design.md, "Snapshots").
//
// THE STATE IS SECTIONS, each its subsystem's own (the private structs stay in
// their files): a tag, then the subsystem's bytes, its struct sizes checked on
// the way back in, so a snapshot from a w16 whose layout differs is refused,
// never misread. HOST POINTERS NEVER REACH THE FILE: one into the arena is its
// offset (snap16_arena()), a heap object is written out field by field, and a
// function pointer is the fresh machine's.
//
// THE FILE (dos16_snap_write()) is a header, a thumbnail of the picture, and
// the state deflated. Each program's snapshots are one folder; the newest
// DOS16_SNAP_KEEP stay (dos16_snap_prune()).
#ifndef W16_DOSSNAP16_H
#define W16_DOSSNAP16_H

#include <stddef.h>
#include <stdint.h>
#include "dos16.h"
#include "snap16.h"

#define DOS16_SNAP_KEEP 5
#define DOS16_SNAP_EXT ".dsnap"

// --- the subsystems' sections (each in its own file; lin16.h and dosfs16.h declare theirs) -----

void vbe16_snap_save(struct dos16 *d, struct snap16_w *w);
int vbe16_snap_load(struct dos16 *d, struct snap16_r *r);
uint32_t vbe16_snap_skip(uint32_t *len);                     // video memory's arena offset and size; 0 none
void command16_snap_save(struct dos16 *d, struct snap16_w *w);
int command16_snap_load(struct dos16 *d, struct snap16_r *r);
void dosdpmi16_snap_save(struct dos16 *d, struct snap16_w *w);
int dosdpmi16_snap_load(struct dos16 *d, struct snap16_r *r);
void dosdpmi16_snap_bda(struct dos16 *d);                    // the CPU's selector 0040h is the client's again
// A descriptor table of CPU16_MAX_DESC entries, the entries in use: the CPU's, and a nested DPMI
// client's copy of it from its mode switch.
void dossnap16_table_save(struct dos16 *d, struct snap16_w *w, const struct cpu16_desc *table);
int dossnap16_table_load(struct dos16 *d, struct snap16_r *r, struct cpu16_desc *table);
void xms16_snap_save(struct dos16 *d, struct snap16_w *w);
int xms16_snap_load(struct dos16 *d, struct snap16_r *r);
void ems16_snap_save(struct dos16 *d, struct snap16_w *w);
int ems16_snap_load(struct dos16 *d, struct snap16_r *r);
// The OPL3's own state (uopl_save()), and the MIDI synth made again from what the program last told it
// (sb16.c's shadows): the synth cannot save its own.
void sb16_snap_save(struct dos16 *d, struct snap16_w *w);
void cdrom16_snap_save(struct snap16_w *w);            // the CD drives' music: "CDRM"
int cdrom16_snap_load(struct snap16_r *r);
int sb16_snap_load(struct dos16 *d, struct snap16_r *r);
// The Ultrasound (gus16.c): "GUS1", its registers and its megabyte; no section without one.
void gus16_snap_save(struct dos16 *d, struct snap16_w *w);
int gus16_snap_load(struct dos16 *d, struct snap16_r *r);
// The 3D card (voodoo16.c): "VOOD", after the arena's list, which holds its window.
void voodoo16_snap_save(struct dos16 *d, struct snap16_w *w);
int voodoo16_snap_load(struct dos16 *d, struct snap16_r *r);
void sb16_snap_rebuild(struct dos16 *d);

// --- the machine ------------------------------------------------------------------------------

// The machine's state into `w`, between milliseconds (never inside dos16_run_ms()). 0, or -1 with
// w->why saying why: a pointer the snapshot cannot express, or no memory.
int dos16_save(struct dos16 *d, struct snap16_w *w);
// `d` made again from a state dos16_save() wrote: a fresh machine (dos16_init()), then every section.
// 0, or -1 with `why` -- and then `d` is a stopped machine saying so, never half of one.
int dos16_restore(struct dos16 *d, const uint8_t *state, size_t n, char *why, size_t cap);

// --- the files --------------------------------------------------------------------------------

struct dos16_snap_info {
    char file[1024];            // its path
    int64_t when;               // taken, seconds since 1970 (UTC)
    char prog[9];               // the program running then, as the title names it ("" a prompt)
    int stale;                  // made by a w16 whose machine is laid out otherwise: it cannot be restored
    uint16_t tw, th;            // the thumbnail; its pixels 0xRRGGBB, allocated (dos16_snap_list_free())
    uint32_t *thumb;
};

// The state, deflated, after a thumbnail of `px` (w x h, 0xRRGGBB) shrunk to tw x th. 0, or -1 with
// `why`. Written to a temporary name and renamed, so a half-written file is never listed.
int dos16_snap_write(const char *file, const uint8_t *state, size_t n, const uint32_t *px, int w, int h,
                     int tw, int th, const char *prog, int64_t when, char *why, size_t cap);
// A file's header and thumbnail. 0, or -1 for one that is not a snapshot this w16 can read.
int dos16_snap_info(const char *file, struct dos16_snap_info *out);
// Its state, inflated: allocated, *n its length. NULL with `why`.
uint8_t *dos16_snap_state(const char *file, size_t *n, char *why, size_t cap);
// The snapshots in folder `dir`, newest first, into *out (allocated): their count, 0 for none.
int dos16_snap_list(const char *dir, struct dos16_snap_info **out);
void dos16_snap_list_free(struct dos16_snap_info *v, int n);
// All but the newest `keep` deleted.
void dos16_snap_prune(const char *dir, int keep);
// A new snapshot's file name in `dir` for time `when` (ms), never one already there.
void dos16_snap_name(const char *dir, int64_t when_ms, char *out, size_t cap);

#endif
