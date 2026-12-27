// dosfs16.h -- DOS's files on SaunaOS files (dosfs16.c): the drives, the
// current folder, the handle table and INT 21h's file calls, for both
// a Windows program (file16.c, kernel16.c) and a DOS one (dos16.c).
#ifndef W16_DOSFS16_H
#define W16_DOSFS16_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include "cpu16.h"

#define DOS_PATH 128                  // OFSTRUCT's szPathName, and DOS's own bound on a path

// DOS's error codes, what nErrCode and INT 21h's AX say.
#define E_FILE   2
#define E_PATH   3
#define E_ACCESS 5
#define E_HANDLE 6
#define E_DRIVE  15
#define E_NOT_READY 0x15

// A CD-ROM drive with NO DISC in it (the DOS window's Drives > Eject, dosapp16.c): w16_drive_root()
// answers this, so the letter stays a drive, and every path on it is E_NOT_READY -- never a host path.
#define W16_NO_DISC "(no disc)"
// The drive letter whose missing disc a path last met (E_NOT_READY), for DOS's INT 24h (dos16.c's
// critical()); dos16_int21() clears it before each call.
extern char g_w16_not_ready;

// What the program it serves provides: the drives' folders on the host ("" for Z:, the root; NULL
// for a letter that is no drive), a drive's volume label (0 when it has none), and the trace.
const char *w16_drive_root(char d);
int w16_drive_label_of(char d, char *out, size_t cap);
// A count that has moved once anything on this machine changed the host folder's entries; negative
// when it cannot be told, and the folder is read again for every name looked up in it.
long long w16_dir_changes(const char *host);
extern unsigned g_w16_listings;                   // folders read to look a name up, counted for the host check
// A CD-ROM drive: every write on it -- create, open to write, delete, rename, a folder made or
// removed, attributes set -- is access denied (5), as MSCDEX and DOSBox's CD drive answer, whatever
// backs it: an image mounts read-only, but a folder would not (Tomb Raider takes a drive that lets it
// create a file for a hard disk). w16_dos_writable() asks it for a DOS path: 0 or E_ACCESS.
int w16_drive_is_cd(char d);
int w16_dos_writable(const char *dos);
extern FILE *g_w16_trace;
// Drive A:'s floppy for INT 13h (bios16.c): the IMAGE FILE whose sectors it reads ("" with no disk in
// it), and the change line -- set when a disk goes in or out, cleared by 16h's asking.
extern char g_w16_floppy_image[128];
extern int g_w16_floppy_changed;

// The full DOS path `dos` (relative to the current folder, or rooted) as a host path, matched without
// case; the last component may be missing when `creating`. 0, or a DOS error; `full` (optional) gets
// the full DOS path.
int w16_dos_path(const char *dos, char *host, size_t cap, int creating, char *full, size_t full_cap);
int w16_host_to_dos(const char *host, char *out, size_t cap);
void w16_dos_start(const char *exe);              // the current folder: the program's own; MOUNT's drives forgotten
void w16_dos_restart(void);                       // a new machine on the drives and current folders as they are
// A drive's root as DOS sees it (MOUNT's, else w16_drive_root()'s; NULL no drive), and its label (0: none).
const char *w16_dos_root(char d);
// IOCTL 4408h's answer for drive `drive` (0 the current, 1 A:): 0 removable -- the floppy -- 1 fixed,
// -1 no such drive.
int w16_dos_fixed(uint8_t drive);
int w16_dos_label(char d, char *out, size_t cap);
// MOUNT: drive d (C-Y) is the host folder `host` until the machine's next start, or with NULL is no
// drive (not the current one). 0, or a DOS error (E_DRIVE, E_PATH, E_ACCESS). w16_dos_mounted(): MOUNT's.
int w16_dos_mount(char d, const char *host);
int w16_dos_mounted(char d);
// Drive d's disc was changed under the machine (the DOS window's Drives menu): its folder is its root.
void w16_dos_disc_changed(char d);
// Drive d is a CD-ROM drive with no disc in it.
int w16_dos_no_disc(char d);
const char *w16_dos_cwd(void);                    // the current drive's folder, a full DOS path
unsigned w16_dos_folders_gen(void);               // changes whenever a drive, its folder or the current drive does
const char *w16_dos_drive_cwd(char d);            // drive d's folder; NULL for a letter that is no drive
int w16_dos_set_drive(char d);                    // d current, with the folder it had: 0, or E_DRIVE
int w16_dos_cd(const char *dos);                  // 3Bh: that drive's folder, the current drive kept; 0, or a DOS error
int w16_dos_chdir(const char *dos);               // that drive's folder AND that drive current; 0, or a DOS error
const char *w16_dos_split(const char *spec, char *dir, size_t cap);   // a spec's folder; its last part
int w16_dir_list(const char *dos, const char *pattern, unsigned attr, void (*add)(void *, const char *),
                 void *ctx);                      // DlgDirList's entries of a folder
// TRUENAME (INT 21h 60h): `dos` as a full path in capitals, "." and ".." taken out and a '*' spelt as
// '?'s; nothing need exist. 0, or a DOS error.
int w16_dos_truename(const char *dos, char *out, size_t cap);
// The character device a name opens (CON, NUL, PRN...), whatever its folder or extension; NULL for a file.
const char *w16_dos_device(const char *dos_name);
// The folders finds have walked, each kept once, so a find's state can name one in two bytes: its
// index (-1 out of memory), and the host folder an index names (NULL for none).
int w16_dos_dir_id(const char *host);
const char *w16_dos_dir_host(unsigned id);

// Handles. Open the DOS way -- mode 0 read, 1 write, 2 both; create truncates: a handle, or -(DOS error).
int w16_open_dos(const char *dos, int mode, int create, char *full, size_t full_cap);
// n bytes between handle h and the program's sel:off (real mode: seg:off), the DOS way: the count,
// -1 for a bad handle or an I/O error, -2 with the CPU's fault set.
long w16_file_rw(struct cpu16 *c, unsigned h, uint32_t far, unsigned n, int writing);
int w16_file_open_at(const char *host, uint32_t pos); // a DOS handle reading host from pos, or -1
long w16_file_read(unsigned h, void *buf, size_t n);
long w16_file_write(unsigned h, const void *buf, size_t n);
long w16_file_seek(unsigned h, long off, int origin);
int w16_file_close(unsigned h);

// INT 21h's file, folder, find and clock calls, with CF in the live FLAGS: 0, or -1 for a function
// that is not one of them (or a fault set).
int w16_dos_file(struct cpu16 *c);
void w16_dos_set_dta(uint32_t far);               // seg:off (sel:off): where a find writes, until 1Ah moves it
uint32_t w16_dos_get_dta(void);                   // the DTA, segment:offset
int w16_dos_dta_real(void);                       // ...set in real mode: a segment, whatever mode asks
uint8_t *w16_dos_dta_ptr(struct cpu16 *c, uint32_t len, int write);   // its bytes, set in either mode
uint32_t w16_dos_dta_seg_off(struct cpu16 *c);    // ...as a real-mode segment:offset (EXEC keeps it so)
void w16_dos_set_error(int e);                    // the error 59h reports, for a call outside this file
// A DOS snapshot's section (dossnap16.h): the drives, the current folders, the open files (by host path
// and position), the DTA and the clock's offset.
struct snap16_w;
struct snap16_r;
void dosfs16_snap_save(struct snap16_w *w);
int dosfs16_snap_load(struct snap16_r *r);

// INT 1Ah 00h/02h/04h from the host's clock (a Windows program's: its BIOS area is not a PC's); -1
// for another function.
int w16_bios_time(struct cpu16 *c);
// The BIOS's ticks since midnight now, at the PIT's 1193180/65536 Hz, and the time they came from.
uint32_t w16_bios_ticks_tm(struct tm *tm);

#endif
