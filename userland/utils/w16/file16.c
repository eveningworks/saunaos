// file16.c -- a Windows program's files: the drives w16's preferences give
// it, and KERNEL's file calls (OpenFile, _lopen, _lread...) over the DOS
// ones in dosfs16.c, which holds the paths, the handles and INT 21h.
#include "w16_internal.h"
#include "dosfs16.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "common/w16prefs.h"
#include "rt/sys.h"

#define OF_READ      0x0000
#define OF_WRITE     0x0001
#define OF_READWRITE 0x0002
#define OF_PARSE     0x0100
#define OF_DELETE    0x0200
#define OF_VERIFY    0x0400
#define OF_CREATE    0x1000
#define OF_EXIST     0x4000
#define OF_REOPEN    0x8000
#define HFILE_ERROR  0xFFFF
#define DOS_PATH     128              // OFSTRUCT's szPathName: the ABI's bound on a path

static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

long long w16_dir_changes(const char *host) { return sys_fs_generation_of(host); }

// 0 for a letter that is no drive.
const char *w16_drive_root(char d) {
    d = upper(d);
    if (d == 'C') return g_w16_drive_c;
    if (d == 'A') return g_w16_floppy[0] ? g_w16_floppy : 0;
    if (d == 'Z') return "";
    if (d >= 'D' && d < 'D' + W16_DRIVES && g_w16_prefs.drive[d - 'D'][0]) return g_w16_prefs.drive[d - 'D'];
    return 0;
}
#define drive_root w16_drive_root

// A CD-ROM drive: one of D:-Y: the program sees, named in `cd_drives`.
int w16_drive_is_cd(char d) {
    d = upper(d);
    return d >= 'D' && d < 'D' + W16_DRIVES && drive_root(d) && w16_prefs_is_cd(&g_w16_prefs, d);
}

// A drive's volume label: its `label_X`, else its folder's name (w16prefs.h's w16_drive_label()).
int w16_drive_label_of(char d, char *out, size_t cap) {
    const char *root = w16_drive_root(d);
    char label[W16_LABEL_MAX];
    if (!root || !strcmp(root, W16_NO_DISC)) return 0;
    if (upper(d) == 'A') {                              // the floppy's own label, never its mount's name
        if (!g_w16_floppy_label[0]) return 0;
        snprintf(out, cap, "%s", g_w16_floppy_label);
        return 1;
    }
    if (!w16_drive_label(&g_w16_prefs, d, root, label)) return 0;
    snprintf(out, cap, "%s", label);
    return 1;
}

// --- KERNEL's calls ---------------------------------------------------------------

static void set32(struct cpu16 *c, uint32_t v) {
    c->r[R_AX].w = (uint16_t)v;
    c->r[R_DX].w = (uint16_t)(v >> 16);
}

static char *far_path(struct w16 *w, uint32_t far) {
    char *s = malloc(DOS_PATH * 2);
    if (!s) return 0;
    if (!(far >> 16) || cpu16_str(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, s, DOS_PATH * 2) < 0) {
        free(s);
        return 0;
    }
    return s;
}

// OpenFile(lpFileName, lpReOpenBuff, wStyle) -> HFILE
// Windows: Opens, creates, deletes or tests a file by its DOS path, and fills an OFSTRUCT with the
// full path and, on failure, DOS's error code; OF_REOPEN opens the path the OFSTRUCT already holds,
// OF_PARSE only works out the full path, and answers 0.
// w16: The same, over the drives the program sees: a DOS path becomes a SaunaOS one (C: is the Win16
// folder, Z: all of SaunaOS), names match without case as DOS's did, and the OFSTRUCT gets the full
// path in capitals, as DOS gave it. A drive outside the home is read-only. A bare name not in the
// current folder is looked for in C:\WINDOWS, C:\WINDOWS\SYSTEM and the program's own folder,
// Windows' order (PATH and network drives aside).
static int api_OpenFile(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t name = w16_arg32(a), ofs = w16_arg32(a);
    uint16_t style = w16_arg16(a);
    int h = w16_open_file(w, name, ofs, style);
    if (h < 0) return -1;
    w->cpu.r[R_AX].w = (uint16_t)h;
    return 10;
}

// One try of OpenFile's at one DOS path: a handle (1 for a test that passed, 0 for OF_PARSE), or -1
// with *err DOS's code.
static int open_once(const char *dos, uint16_t style, char *full, size_t cap, int *err) {
    *err = 0;
    if (style & (OF_PARSE | OF_DELETE | OF_EXIST)) {
        char host[1024];
        *err = w16_dos_path(dos, host, sizeof host, (style & OF_PARSE) != 0, full, cap);
        if (!*err && (style & OF_DELETE) && unlink(host) != 0) *err = E_ACCESS;
        if (!*err && (style & OF_EXIST) && access(host, F_OK) != 0) *err = E_FILE;
        return *err ? -1 : (style & OF_PARSE) ? 0 : 1;   // OF_PARSE opened nothing: 0, as Windows (Program Manager reads 1 as an error)
    }
    int h = w16_open_dos(dos, style & 3, (style & OF_CREATE) != 0, full, cap);
    if (h < 0) { *err = -h; return -1; }
    return h;
}

int w16_open_file(struct w16 *w, uint32_t name, uint32_t ofs, uint16_t style) {
    // OF_REOPEN reads the path the OFSTRUCT holds; nothing else of it is read
    char *dos = 0;
    if (style & OF_REOPEN) {
        char prev[DOS_PATH];
        if (cpu16_str(&w->cpu, (uint16_t)(ofs >> 16), (uint16_t)(ofs + 8), prev, sizeof prev) < 0) return -1;
        dos = strdup(prev);
    } else {
        dos = far_path(w, name);
    }
    if (!dos) return -1;
    char full[DOS_PATH * 2] = "";
    int err, h = open_once(dos, style, full, sizeof full, &err);
    // A bare name not in the current folder is looked for where Windows looked: its own folder,
    // SYSTEM, then the program's -- Control Panel opens "CONTROL.INF" so.
    int bare = !strpbrk(dos, "\\/:");
    char where[DOS_PATH * 2];
    for (int i = 0; h < 0 && err == E_FILE && bare && !(style & (OF_CREATE | OF_PARSE)) && i < 3; i++) {
        if (i == 2) w16_prog_dir(w, where, sizeof where);
        else snprintf(where, sizeof where, "%s", i ? "C:\\WINDOWS\\SYSTEM" : "C:\\WINDOWS");
        char path[DOS_PATH * 3];
        if (!where[0] || snprintf(path, sizeof path, "%s\\%s", where, dos) >= (int)sizeof path) continue;
        h = open_once(path, style, full, sizeof full, &err);
    }
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  OpenFile \"%s\" style %04x -> %d (%s), DOS error %d\n", dos, style, h, full, err);
        fflush(g_w16_trace);
    }
    free(dos);
    // The header and the path's characters, as KERNEL wrote them -- never the
    // whole 136 bytes: Write's buffer is 132, its saved registers right after it.
    size_t n = 0;
    while (full[n] && n < DOS_PATH - 1) n++;
    uint8_t *put = cpu16_ptr(&w->cpu, (uint16_t)(ofs >> 16), (uint16_t)ofs, (uint32_t)(8 + n + 1), 1);
    if (!put) return -1;
    memset(put, 0, 8);
    put[0] = 136;                                // cBytes
    put[1] = 1;                                  // fFixedDisk
    put[2] = (uint8_t)err;
    for (size_t i = 0; i < n; i++) put[8 + i] = (uint8_t)upper(full[i]);
    put[8 + n] = 0;
    return h < 0 ? HFILE_ERROR : h;
}


// _lopen(lpPathName, iReadWrite) -> HFILE
// Windows: Opens an existing file for reading, writing or both, and returns DOS's file handle;
// HFILE_ERROR if it cannot.
// w16: The same, on a SaunaOS file found through the DOS path.
static int api_lopen(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char *dos = far_path(w, w16_arg32(a));
    uint16_t mode = w16_arg16(a);
    int h = dos ? w16_open_dos(dos, mode & 3, 0, 0, 0) : -E_FILE;
    free(dos);
    w->cpu.r[R_AX].w = h < 0 ? HFILE_ERROR : (uint16_t)h;
    return 6;
}

// _lcreat(lpPathName, iAttribute) -> HFILE
// Windows: Makes a file, or empties one that exists, and opens it for reading and writing.
// w16: The same. The DOS attribute (read-only, hidden, system) is not kept: SaunaOS files have none
// of them.
static int api_lcreat(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char *dos = far_path(w, w16_arg32(a));
    w16_arg16(a);
    int h = dos ? w16_open_dos(dos, 2, 1, 0, 0) : -E_PATH;
    free(dos);
    w->cpu.r[R_AX].w = h < 0 ? HFILE_ERROR : (uint16_t)h;
    return 6;
}

// _lclose(hFile) -> HFILE
// Windows: Closes a file handle.
// w16: The same; 0, or HFILE_ERROR for a handle that is not open.
static int api_lclose(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w->cpu.r[R_AX].w = w16_file_close(w16_arg16(a)) < 0 ? HFILE_ERROR : 0;
    return 2;
}

// _lread(hFile, lpBuffer, wBytes) -> UINT
// _lwrite(hFile, lpBuffer, wBytes) -> UINT
// Windows: Read or write up to 65535 bytes at the file's position, which moves on; the count done,
// or HFILE_ERROR. A write of 0 bytes ends the file at the position, as DOS's did.
// w16: The same, the 0-byte write included, straight into or out of the program's memory; a buffer
// that starts in its segment and runs past the end moves the full count, as 3.1's did (rw()).
static int api_lread(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    uint16_t h = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    uint16_t n = w16_arg16(a);
    long r = w16_file_rw(&w->cpu, h, far, n, ordinal == 86);
    if (r == -2) return -1;
    w->cpu.r[R_AX].w = r < 0 ? HFILE_ERROR : (uint16_t)r;
    return 8;
}

// _hread(hFile, lpBuffer, lBytes) -> LONG
// _hwrite(hFile, lpBuffer, lBytes) -> LONG
// Windows: _lread and _lwrite for more than 64 KB, into or out of a huge block.
// w16: The same, through the block its selector starts, a huge block's selectors after it included;
// past its end as _lread and _lwrite (rw()).
static int api_hread(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    uint16_t h = w16_arg16(a);
    uint32_t far = w16_arg32(a), n = w16_arg32(a);
    long r = w16_file_rw(&w->cpu, h, far, n, ordinal == 350);
    if (r == -2) return -1;
    set32(&w->cpu, r < 0 ? 0xFFFFFFFFu : (uint32_t)r);
    return 10;
}

// hmemcpy(hpvDest, hpvSource, cbCopy) -> void
// Windows: memcpy for huge blocks: more than 64 KB, across their selectors.
// w16: The same, both ranges checked to lie inside the blocks their selectors start.
static int api_hmemcpy(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t dst = w16_arg32(a), src = w16_arg32(a), n = w16_arg32(a);
    if (!n) return 12;
    uint8_t *d = cpu16_ptr(&w->cpu, (uint16_t)(dst >> 16), (uint16_t)dst, n, 1);
    const uint8_t *s = d ? cpu16_ptr(&w->cpu, (uint16_t)(src >> 16), (uint16_t)src, n, 0) : 0;
    if (!d || !s) return -1;
    memmove(d, s, n);
    return 12;
}

// SetHandleCount(wNumber) -> WORD
// Windows: Room for more open files than DOS's 20 a program; the number now there, at most 255.
// w16: The number asked for, to 255: w16's files are not counted against a table.
static int api_SetHandleCount(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t n = w16_arg16(a);
    w->cpu.r[R_AX].w = n > 255 ? 255 : n;
    return 2;
}

// _llseek(hFile, lOffset, iOrigin) -> LONG
// Windows: Moves a file's position -- from its start, from where it is, or from its end -- and
// returns the new position.
// w16: The same; -1 for a handle that is not open or an origin that is not one of the three.
static int api_llseek(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    int32_t off = (int32_t)w16_arg32(a);
    uint16_t origin = w16_arg16(a);
    long r = origin <= 2 ? w16_file_seek(h, off, origin) : -1;
    set32(&w->cpu, r < 0 ? 0xFFFFFFFFu : (uint32_t)r);
    return 8;
}

// GetTempFileName(cDriveLetter, lpPrefixString, uUnique, lpTempFileName) -> UINT
// Windows: A name for a temporary file, "~PRE1A2B.TMP" in the TEMP folder (or the drive's root):
// the prefix's first three letters and a number in hex. With uUnique 0 the number is the time and
// the file is made, a taken name stepping on to the next; else the name is only given. The number.
// w16: The same, in C:\TEMP -- the TEMP the program's environment names, made when it is not
// there -- whatever drive is asked: the program's temporary files stay in the Win16 folder.
static int api_GetTempFileName(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);                                // the drive: always C:'s TEMP
    uint32_t pre = w16_arg32(a);
    uint16_t unique = w16_arg16(a);
    uint32_t out = w16_arg32(a);
    char prefix[4] = "";
    char pbuf[16];
    if ((pre >> 16) && cpu16_str(&w->cpu, (uint16_t)(pre >> 16), (uint16_t)pre, pbuf, sizeof pbuf) >= 0)
        for (int i = 0; i < 3 && pbuf[i]; i++) { prefix[i] = upper(pbuf[i]); prefix[i + 1] = 0; }
    char host[1024], name[DOS_PATH];
    if (w16_dos_path("C:\\TEMP", host, sizeof host, 1, 0, 0) == 0) mkdir(host, 0755);
    uint16_t n = unique ? unique : (uint16_t)time(0);
    for (int tries = 0; tries < 0x10000; tries++, n++) {
        if (!n) continue;
        snprintf(name, sizeof name, "C:\\TEMP\\~%s%04X.TMP", prefix, n);
        if (unique) break;
        if (w16_dos_path(name, host, sizeof host, 1, 0, 0) != 0) { n = 0; break; }
        int fd = open(host, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) { close(fd); break; }
        if (errno != EEXIST) { n = 0; break; }
    }
    w->cpu.r[R_AX].w = n;
    if (!n) return 10;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(out >> 16), (uint16_t)out, (uint32_t)strlen(name) + 1, 1);
    if (!p) return -1;
    memcpy(p, name, strlen(name) + 1);
    return 10;
}

// GetTempDrive(cDriveLetter) -> UINT
// Windows: The drive temporary files go on: its letter in the low byte, a colon in the high one.
// w16: C:, where GetTempFileName puts them.
static int api_GetTempDrive(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);
    w->cpu.r[R_AX].w = 'C' | ':' << 8;
    return 2;
}

// GetDriveType(nDrive) -> UINT
// Windows: What kind of drive a letter (0 is A:) is: 0 none, 2 removable, 3 fixed, 4 remote. 3.1 has no
// CD-ROM kind: an MSCDEX drive is remote, and a program asks INT 2Fh's 15h family to tell them apart.
// w16: 4 for a drive `cd_drives` names, which MSCDEX's calls then report (kernel16.c); 2 for A:, the
// floppy; 3, a fixed disk, for every other drive the program sees (C:, Z: and the folders mapped to
// D:-Y:); 0 for a letter that is no drive.
static int api_GetDriveType(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t n = w16_arg16(a);
    char d = (char)('A' + n);
    w->cpu.r[R_AX].w = n >= 26 || !drive_root(d) ? 0 : w16_drive_is_cd(d) ? 4 : d == 'A' ? 2 : 3;
    return 2;
}

const struct w16_api g_file_api[] = {
    { 74, api_OpenFile },
    { 81, api_lclose },
    { 82, api_lread },
    { 83, api_lcreat },
    { 84, api_llseek },
    { 85, api_lopen },
    { 86, api_lread },
    { 92, api_GetTempDrive },
    { 97, api_GetTempFileName },
    { 136, api_GetDriveType },
    { 199, api_SetHandleCount },
    { 348, api_hmemcpy },
    { 349, api_hread },
    { 350, api_hread },
};
const unsigned g_file_api_n = sizeof g_file_api / sizeof g_file_api[0];
void w16_bios_refresh(struct w16 *w) {
    if (!w->bios_low) return;
    struct tm tm;
    uint32_t t = w16_bios_ticks_tm(&tm);
    memcpy(w->bios_low + 0x46C, &t, 4);          // little-endian, as the program reads it
}
