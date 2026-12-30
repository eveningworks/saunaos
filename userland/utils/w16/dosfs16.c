// dosfs16.c -- DOS's files on SaunaOS files, for both of w16's machines: a
// Windows program's (KERNEL's file calls in file16.c, and its INT 21h) and a
// DOS program's (dos16.c). The drives, the current folder, the handle
// table, and INT 21h's file, folder, find and clock calls.
//
// TWO DRIVES, Wine's shape: C: is the Win16 folder (its WINDOWS holds the
// INI files), Z: is the whole SaunaOS tree -- so /tests/sample.txt is
// Z:\tests\sample.txt. A program starts in the folder it was run from.
// DOS names are matched WITHOUT CASE, one component at a time, so a
// program's "Z:\TESTS\SAMPLE.TXT" finds SaunaOS's lower-case file; a new
// file keeps the case it was given.
//
// A DOS FILE HANDLE is 5 or more (0-4 were DOS's standard ones), an index
// into a table that grows as files are opened. A SAUNAOS DESCRIPTOR EITHER
// READS OR WRITES (fcntl.h's O_RDWR), so a handle opened for both is two
// of them, and the handle keeps the file position they share.
//
// Nothing here knows w16's preferences: the drives come from
// w16_drive_root() and w16_drive_label_of() (file16.c in w16; the host
// check's own in tools/w16/dos16_check.c).
#include "dosfs16.h"
#include "snap16.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "kappend.h"

#define FIRST_HANDLE 5

// MOUNT's drives (the DOS prompt's, DOSBox's shape): a letter given a host folder, or taken away, for
// the machine's session -- w16_dos_start() forgets them -- over what w16_drive_root() says.
static char *g_mount[26];
static uint8_t g_unmounted[26];

static const char *drive_root(char c) {
    int k = (c >= 'a' && c <= 'z' ? c - 32 : c) - 'A';
    if (k < 0 || k >= 26) return 0;
    if (g_mount[k]) return g_mount[k];
    return g_unmounted[k] ? 0 : w16_drive_root(c);
}

// THE CURRENT FOLDERS ARE THE MACHINE'S, ONE A DRIVE (DOS's current directory structure): a
// program's CD or drive change holds for every later one, a nested COMMAND.COM's included, as on DOS.
static char g_cds[26][DOS_PATH];                 // "" until the drive's folder is set: its root
static int g_cur = 'C' - 'A';                    // the current drive
static unsigned g_folders_gen = 1;               // counted up when a drive, its folder or the current drive changes

unsigned w16_dos_folders_gen(void) { return g_folders_gen; }
static struct dosfile { int rfd, wfd; off_t pos; char *host; } *g_files;
static int g_nfiles;

// --- paths --------------------------------------------------------------------------
static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

static int drive_index(char c) { c = upper(c); return c >= 'A' && c <= 'Z' && drive_root(c) ? c - 'A' : -1; }

static const char *folder_of(int k) {
    if (!g_cds[k][0]) snprintf(g_cds[k], DOS_PATH, "%c:\\", 'A' + k);
    return g_cds[k];
}

static const char *cur_folder(void) { return folder_of(g_cur); }

static int same_ci(const char *a, const char *b) {
    while (*a && *b && upper(*a) == upper(*b)) { a++; b++; }
    return !*a && !*b;
}

// The drive's root on the host: "" for Z: (so that "/" + rest is right),
// A host path on the drive whose folder holds it most closely, else Z:.
int w16_host_to_dos(const char *host, char *out, size_t cap) {
    const char *rest = host;
    char drive = 'Z';
    size_t best = 0;
    for (char d = 'C'; d < 'Z'; d++) {
        const char *root = drive_root(d);
        size_t n = root ? strlen(root) : 0;
        if (n > best && !strncmp(host, root, n) && (host[n] == '/' || !host[n])) {
            best = n;
            drive = d;
            rest = host + n;
        }
    }
    if ((size_t)snprintf(out, cap, "%c:%s", drive, rest[0] ? rest : "\\") >= cap) return -1;
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
    return 0;
}

// The full DOS path of `dos` (relative to the current folder, or rooted),
// its "." and ".." taken out; 0, or a DOS error.
static int full_dos(const char *dos, char *out, size_t cap) {
    char buf[2 * DOS_PATH + 4];
    if (dos[0] && dos[1] == ':') {
        int k = drive_index(dos[0]);
        if (k < 0) return E_DRIVE;
        if (dos[2] == '\\' || dos[2] == '/') snprintf(buf, sizeof buf, "%s", dos);
        else snprintf(buf, sizeof buf, "%s\\%s", folder_of(k), dos + 2);   // relative to that drive's folder
    } else if (dos[0] == '\\' || dos[0] == '/') {
        snprintf(buf, sizeof buf, "%c:%s", cur_folder()[0], dos);
    } else {
        snprintf(buf, sizeof buf, "%s\\%s", cur_folder(), dos);
    }
    // Components, one by one, "." and ".." resolved; never above the root.
    char *seg[64];
    int n = 0;
    for (char *p = buf + 2; *p; p++) if (*p == '/') *p = '\\';
    for (char *tok = strtok(buf + 3, "\\"); tok; tok = strtok(0, "\\")) {
        // Trailing spaces are the padding of DOS's 8.3 fields (Comanche opens "LH66.RLE    "), so ".. "
        // is the parent; a part of spaces alone names nothing.
        for (size_t k = strlen(tok); k > 0 && tok[k - 1] == ' '; k--) tok[k - 1] = 0;
        if (!tok[0]) return E_PATH;
        if (!strcmp(tok, ".")) continue;
        if (!strcmp(tok, "..")) { if (n) n--; continue; }
        if (strspn(tok, ".") == strlen(tok)) return E_PATH;   // "...": no name DOS takes
        // "NAME." is NAME with an empty extension, as DOS reads it (Ultima VII opens "LINKDEP1.").
        for (size_t k = strlen(tok); k > 1 && tok[k - 1] == '.'; k--) tok[k - 1] = 0;
        if (n == 64) return E_PATH;
        seg[n++] = tok;
    }
    struct k_text t;
    k_text_init(&t, out, cap);
    k_append(&t, "%c:", upper(buf[0]));
    for (int i = 0; i < n; i++) k_append(&t, "\\%s", seg[i]);
    if (!n) k_append(&t, "\\");
    return t.cut ? E_PATH : 0;
}

// `name` cut to DOS's 8.3 field, as its NameTrans drops what is past eight and three (Redguard opens
// MM_SLIDER.GXA for MM_SLIDE.GXA): 1, or 0 when it fits already or has more than one dot.
static int cut83(const char *name, char out[13]) {
    const char *dot = strchr(name, '.');
    size_t n = dot ? (size_t)(dot - name) : strlen(name);
    if ((dot && strchr(dot + 1, '.')) || (n <= 8 && (!dot || strlen(dot + 1) <= 3))) return 0;
    snprintf(out, 13, "%.*s%.4s", n < 8 ? (int)n : 8, name, dot ? dot : "");
    return 1;
}

// THE NAMES OF THE FOLDERS LAST ASKED ABOUT, by name without case and in a find's order, as DOSBox's
// drive cache: a listing a lookup cost 2 ms in a folder of 755 files, and Redguard asks dozens of times
// in a row for files that are not there; one a find-next made a big folder's walk quadratic. Kept while
// neither w16_dir_changes() nor the folder's own inode and time moves (the first misses what another
// machine does on a share, the second a change within its second). Under a lock: the window's thread
// resolves paths beside the machine's.
#define FOLDERS 8                          // a folder more takes the oldest one's place
static struct listing {
    char *host, *names;                    // the folder; its entries' names, each with its NUL
    uint32_t *slot, nslot;                 // a name's place in `names` + 1, by its hash; a power of two
    uint32_t *order, n;                    // each name's place in `names`, in a find's order (listing_order())
    long long changes;
    ino_t ino;
    time_t mtime;
} g_listing[FOLDERS];
static pthread_mutex_t g_listing_lock = PTHREAD_MUTEX_INITIALIZER;
unsigned g_w16_listings;

// Where `name` is in the table, or the free slot it would take.
static uint32_t *listing_slot(const struct listing *l, const char *name) {
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++) h = (h ^ (uint8_t)upper(*p)) * 16777619u;
    for (;; h++) {
        uint32_t *s = &l->slot[h & (l->nslot - 1)];
        if (!*s || same_ci(l->names + *s - 1, name)) return s;
    }
}

static void listing_drop(struct listing *l) {
    free(l->host), free(l->names), free(l->slot), free(l->order);
    memset(l, 0, sizeof *l);
}

// The folder's names IN ITS OWN ORDER, as a FAT directory's slots gave them to DOS -- an installer
// can tell its disk by the first name (Turbo Pascal 5.5's, from both disks copied into one folder) --
// with "." and ".." first, where every folder but a root holds them.
static void listing_order(struct listing *l, size_t len) {
    for (int dots = 1; dots >= 0; dots--)
        for (size_t at = 0; at < len; at += strlen(l->names + at) + 1)
            if (dots == (!strcmp(l->names + at, ".") || !strcmp(l->names + at, ".."))) l->order[l->n++] = (uint32_t)at;
}

// The folder listed into `l`: 0, or -1 (no such folder, no memory) with it empty.
static int listing_read(struct listing *l, const char *folder) {
    DIR *d = opendir(folder);
    if (!d) return -1;
    g_w16_listings++;
    size_t len = 0, cap = 0, n = 0;
    int bad = 0;
    for (struct dirent *de; !bad && (de = readdir(d)); n++) {
        size_t k = strlen(de->d_name) + 1;
        if (len + k > cap) {
            size_t want = (len + k) * 2;
            char *g = realloc(l->names, want);
            if (!g) { bad = 1; break; }
            l->names = g;
            cap = want;
        }
        memcpy(l->names + len, de->d_name, k);
        len += k;
    }
    closedir(d);
    for (l->nslot = 16; l->nslot < n * 2; l->nslot *= 2) {}
    if (bad || !(l->slot = calloc(l->nslot, sizeof *l->slot)) || !(l->order = malloc((n + 1) * sizeof *l->order)) ||
        !(l->host = strdup(folder))) {
        listing_drop(l);
        return -1;
    }
    for (size_t at = 0; at < len; at += strlen(l->names + at) + 1) {
        uint32_t *s = listing_slot(l, l->names + at);
        if (!*s) *s = (uint32_t)at + 1;        // of two that differ in case alone, the folder's first
    }
    listing_order(l, len);
    return 0;
}

// The folder's listing, read again when anything in it changed; NULL when it cannot be. Under the lock.
static const struct listing *listing_of(const char *folder) {
    static unsigned next;
    struct stat st;
    // Asked BEFORE the folder is read: a change during the reading is a change since.
    long long changes = w16_dir_changes(folder);
    if (stat(folder, &st) != 0) return 0;
    struct listing *l = 0;
    for (int i = 0; !l && i < FOLDERS; i++)
        if (g_listing[i].host && !strcmp(g_listing[i].host, folder)) l = &g_listing[i];
    if (!l || changes < 0 || l->changes != changes || l->ino != st.st_ino || l->mtime != st.st_mtime) {
        if (!l) l = &g_listing[next++ % FOLDERS];
        listing_drop(l);
        if (listing_read(l, folder) == 0) l->changes = changes, l->ino = st.st_ino, l->mtime = st.st_mtime;
    }
    return l->host ? l : 0;
}

// The folder's entry that matches `name` without case, into `out`: 1, or 0.
static int entry_of(const char *folder, const char *name, char *out, size_t cap) {
    pthread_mutex_lock(&g_listing_lock);
    const struct listing *l = listing_of(folder);
    uint32_t at = l ? *listing_slot(l, name) : 0;
    if (at) snprintf(out, cap, "%s", l->names + at - 1);
    pthread_mutex_unlock(&g_listing_lock);
    return at != 0;
}

// A full DOS path's host path, each existing component in the case the
// disk has it; the last may be missing when `creating`. 0 or a DOS error.
// A NAME PAST 8.3 IS ITSELF FIRST (SaunaOS's files have such names), then its cut -- but never the cut
// for a file being created, which would write over another's.
static int host_of(const char *full, char *out, size_t cap, int creating) {
    const char *root = drive_root(full[0]);
    if (!root) return E_DRIVE;
    if (!strcmp(root, W16_NO_DISC)) {
        g_w16_not_ready = upper(full[0]);
        return E_NOT_READY;
    }
    size_t len = (size_t)snprintf(out, cap, "%s", root);
    const char *p = full + 2;
    while (*p == '\\') p++;
    while (*p) {
        const char *end = strchr(p, '\\');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char name[256];
        if (n >= sizeof name) return E_PATH;
        memcpy(name, p, n);
        name[n] = 0;
        int last = !end || !end[1];
        // The entry that matches without case, if any; else the name as given.
        char found[256], cut[13];
        const char *dir = len ? out : "/";
        if (!entry_of(dir, name, found, sizeof found)) {
            if (last && creating) snprintf(found, sizeof found, "%s", name);
            else if (!cut83(name, cut) || !entry_of(dir, cut, found, sizeof found)) return last ? E_FILE : E_PATH;
        }
        if ((size_t)snprintf(out + len, cap - len, "/%s", found) >= cap - len) return E_PATH;
        len += strlen(out + len);
        p += n;
        while (*p == '\\') p++;
    }
    if (!len) snprintf(out, cap, "/");
    return 0;
}

int w16_dos_path(const char *dos, char *host, size_t cap, int creating, char *full, size_t full_cap) {
    char f[DOS_PATH * 2];
    int e = full_dos(dos, f, sizeof f);
    if (e) return e;
    if (full) snprintf(full, full_cap, "%s", f);
    e = host_of(f, host, cap, creating);           // an empty drive's NOT READY before a CD's refusal
    return !e && creating && w16_drive_is_cd(f[0]) ? E_ACCESS : e;
}

int w16_dos_writable(const char *dos) {
    char f[DOS_PATH * 2];
    return !full_dos(dos, f, sizeof f) && w16_drive_is_cd(f[0]) ? E_ACCESS : 0;
}

const char *w16_dos_cwd(void) { return cur_folder(); }

const char *w16_dos_drive_cwd(char d) {
    int k = drive_index(d);
    return k < 0 ? 0 : folder_of(k);
}

int w16_dos_set_drive(char d) {
    int k = drive_index(d);
    if (k < 0) return E_DRIVE;
    g_cur = k;
    g_folders_gen++;
    return 0;
}

int w16_dos_cd(const char *dos) {
    char host[1024], full[DOS_PATH * 2];
    struct stat st;
    int e = w16_dos_path(dos, host, sizeof host, 0, full, sizeof full);
    if (e) return e;
    if (stat(host, &st) != 0 || !S_ISDIR(st.st_mode)) return E_PATH;
    if (strlen(full) >= DOS_PATH) return E_PATH;
    snprintf(g_cds[upper(full[0]) - 'A'], DOS_PATH, "%s", full);
    g_folders_gen++;
    return 0;
}

int w16_dos_chdir(const char *dos) {
    int e = w16_dos_cd(dos);
    if (e) return e;
    char full[DOS_PATH * 2];
    if (full_dos(dos, full, sizeof full) == 0) g_cur = upper(full[0]) - 'A';
    g_folders_gen++;
    return 0;
}

const char *w16_dos_root(char d) { return drive_root(d); }

int w16_dos_mounted(char d) {
    int k = upper(d) - 'A';
    return k >= 0 && k < 26 && g_mount[k];
}

int w16_dos_label(char d, char *out, size_t cap) {
    int k = upper(d) - 'A';
    if (k < 0 || k >= 26 || !drive_root(d) || w16_dos_no_disc(d)) return 0;
    if (!g_mount[k]) return w16_drive_label_of(d, out, cap);
    // A mounted folder is labelled by its name, as DOSBox labels one: a FAT label's characters, 11 at most.
    const char *b = strrchr(g_mount[k], '/');
    b = b && b[1] ? b + 1 : g_mount[k];
    size_t n = 0;
    for (; *b && n < 11 && n + 1 < cap; b++) {
        char ch = upper(*b);
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == ' ') out[n++] = ch;
    }
    if (cap) out[n] = 0;
    return n > 0;
}

int w16_dos_mount(char d, const char *host) {
    int k = upper(d) - 'A';
    if (k < 'C' - 'A' || k > 'Y' - 'A') return E_DRIVE;
    if (host) {
        struct stat st;
        if (stat(host, &st) != 0 || !S_ISDIR(st.st_mode)) return E_PATH;
        char *copy = strdup(host);
        if (!copy) return 8;                            // DOS's "insufficient memory"
        size_t n = strlen(copy);
        while (n > 1 && copy[n - 1] == '/') copy[--n] = 0;
        free(g_mount[k]);
        g_mount[k] = copy;
        g_unmounted[k] = 0;
    } else {
        if (!drive_root(d)) return E_DRIVE;
        if (k == g_cur) return E_ACCESS;                // the current drive stays
        free(g_mount[k]);
        g_mount[k] = 0;
        g_unmounted[k] = 1;
    }
    g_cds[k][0] = 0;                                    // its folder: the root
    g_folders_gen++;
    return 0;
}

int w16_dos_fixed(uint8_t drive) {
    char d = drive ? (char)('A' + drive - 1) : upper(cur_folder()[0]);
    if (drive > 26 || !drive_root(d)) return -1;
    return d == 'A' || d == 'B' ? 0 : 1;
}

int w16_dos_no_disc(char d) {
    const char *root = drive_root(d);
    return root && !strcmp(root, W16_NO_DISC);
}

void w16_dos_disc_changed(char d) {
    int k = upper(d) - 'A';
    if (k < 0 || k >= 26) return;
    g_cds[k][0] = 0;
    g_folders_gen++;
    free(g_mount[k]);                  // a disc put in at the letter wins over the shell's MOUNT there
    g_mount[k] = 0;
    g_unmounted[k] = 0;
}

void w16_dos_restart(void) {
    g_folders_gen++;                                   // a new machine's CDS is written from them again
}

void w16_dos_start(const char *exe) {
    for (int k = 0; k < 26; k++) {
        free(g_mount[k]);
        g_mount[k] = 0;
        g_unmounted[k] = 0;
    }
    char dir[512];
    snprintf(dir, sizeof dir, "%s", exe);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) *slash = 0;
    else snprintf(dir, sizeof dir, "/");
    memset(g_cds, 0, sizeof g_cds);
    char cwd[DOS_PATH];
    if (w16_host_to_dos(dir, cwd, sizeof cwd) < 0) snprintf(cwd, sizeof cwd, "C:\\");
    size_t n = strlen(cwd);
    if (n > 3 && cwd[n - 1] == '\\') cwd[n - 1] = 0;
    g_cur = upper(cwd[0]) - 'A';
    snprintf(g_cds[g_cur], DOS_PATH, "%s", cwd);
    g_folders_gen++;
}

// --- handles --------------------------------------------------------------------

static int add_handle(int rfd, int wfd, const char *host) {
    int i = 0;
    while (i < g_nfiles && (g_files[i].rfd >= 0 || g_files[i].wfd >= 0)) i++;
    if (i == g_nfiles) {
        struct dosfile *g = realloc(g_files, sizeof *g * (size_t)(g_nfiles + 1));
        if (!g) return -1;
        g_files = g;
        g_nfiles++;
    }
    g_files[i] = (struct dosfile){ rfd, wfd, 0, strdup(host) };
    return i + FIRST_HANDLE;
}

// A DOS handle reading `host` from `pos`: AccessResource's, on a module's own file. -1 when it
// cannot be opened.
int w16_file_open_at(const char *host, uint32_t pos) {
    int fd = open(host, O_RDONLY);
    if (fd < 0) return -1;
    int h = add_handle(fd, -1, host);
    if (h < 0) { close(fd); return -1; }
    g_files[h - FIRST_HANDLE].pos = pos;
    return h;
}

static struct dosfile *file_of(unsigned h) {
    if (h < FIRST_HANDLE || h - FIRST_HANDLE >= (unsigned)g_nfiles) return 0;
    struct dosfile *f = &g_files[h - FIRST_HANDLE];
    return f->rfd >= 0 || f->wfd >= 0 ? f : 0;
}

static int close_handle(unsigned h) {
    struct dosfile *f = file_of(h);
    if (!f) return -1;
    if (f->rfd >= 0) close(f->rfd);
    if (f->wfd >= 0) close(f->wfd);
    free(f->host);
    *f = (struct dosfile){ -1, -1, 0, 0 };
    return 0;
}

static off_t file_size(struct dosfile *f) {
    struct stat st;
    return fstat(f->rfd >= 0 ? f->rfd : f->wfd, &st) == 0 ? st.st_size : -1;
}

static off_t seek(struct dosfile *f, off_t off, int origin) {
    off_t base = origin == 0 ? 0 : origin == 1 ? f->pos : file_size(f);
    if (base < 0 || base + off < 0) return -1;
    return f->pos = base + off;
}

// Open a DOS path the DOS way: mode 0 read, 1 write, 2 both; create
// truncates. A handle, or -(DOS error).
int w16_open_dos(const char *dos, int mode, int create, char *full, size_t full_cap) {
    char host[1024];
    int e = w16_dos_path(dos, host, sizeof host, create, full, full_cap);
    if (e) return -e;
    struct stat st;
    if (!create && stat(host, &st) == 0 && S_ISDIR(st.st_mode)) return -E_ACCESS;
    // The writer first: creating makes the file the reader then opens.
    int writes = create || (mode & 3) != 0, reads = create || (mode & 3) != 1;
    if (writes && w16_dos_writable(dos)) return -E_ACCESS;
    int wfd = writes ? open(host, O_WRONLY | (create ? O_CREAT | O_TRUNC : 0), 0644) : -1;
    int rfd = reads && (!writes || wfd >= 0) ? open(host, O_RDONLY) : -1;
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  open \"%s\" -> %s read %d write %d%s%s\n", dos, host, rfd, wfd,
                (writes && wfd < 0) || (reads && rfd < 0) ? ", " : "",
                (writes && wfd < 0) || (reads && rfd < 0) ? strerror(errno) : "");
        fflush(g_w16_trace);
    }
    if ((writes && wfd < 0) || (reads && rfd < 0)) {
        int missing = errno == ENOENT;
        if (wfd >= 0) close(wfd);
        if (rfd >= 0) close(rfd);
        return missing ? -E_FILE : -E_ACCESS;
    }
    int h = add_handle(rfd, wfd, host);
    if (h < 0) { if (wfd >= 0) close(wfd); if (rfd >= 0) close(rfd); return -E_ACCESS; }
    return h;
}

long w16_file_rw(struct cpu16 *c, unsigned h, uint32_t far, unsigned n, int writing) {
    struct dosfile *f = file_of(h);
    int fd = f ? (writing ? f->wfd : f->rfd) : -1;
    if (fd < 0) return -1;
    if (writing && n == 0)                       // DOS: a write of nothing ends the file here
        return truncate(f->host, f->pos) != 0 ? -1 : 0;
    // A PROTECTED-MODE BUFFER THAT STARTS IN ITS BLOCK BUT RUNS PAST ITS END STILL MOVES ALL n BYTES,
    // as 3.1's DOS call did (WinBench's disk test): past the block a write sends zeros and a read's
    // bytes are dropped. One that starts outside its block faults.
    uint16_t sel = (uint16_t)(far >> 16), off = (uint16_t)far;
    // A REAL-MODE ONE RUNS ON PAST ITS SEGMENT'S 64K: DOS moves DS:DX to paragraph + offset 0-15
    // first (4.0's Align_Buffer), so 0C26:FC00 for 7E00h bytes fills straight on -- Zork I's
    // interpreter loads its story so. Only one that crosses, and never past FFFFh: a buffer in the
    // HMA (FFFF:0010) would wrap onto the interrupt table. What still does not fit is not moved, and
    // the count says so (DOS's SETUP).
    if (c->real && off + n > 0x10000u && sel + (off >> 4) <= 0xFFFF) { sel = (uint16_t)(sel + (off >> 4)); off &= 0xF; }
    uint32_t room = n ? cpu16_room(c, sel, off, !writing) : 0, in = n < room ? n : room;
    if (c->real && in) n = in;
    uint8_t *p = n ? cpu16_ptr(c, sel, off, in ? in : n, !writing) : 0;
    if (n && !p) return -2;                      // the fault is set
    if (lseek(fd, f->pos, SEEK_SET) < 0) return -1;
    long r = writing ? (long)write(fd, p, in) : (long)read(fd, p, in);
    if (in < n && r == (long)in) {
        static int said;
        if (!said) {
            said = 1;
            fprintf(stderr, "w16: a file %s of %u bytes runs %u past its block at %04x:%04x -- done in full, "
                    "as 3.1 did\n", writing ? "write" : "read", n, n - in, sel, off);
        }
        static uint8_t tail[4096];               // zeros for a write; a read's discard
        if (writing) memset(tail, 0, sizeof tail);
        for (uint32_t left = n - in; left; ) {
            size_t k = left < sizeof tail ? left : sizeof tail;
            long t = writing ? (long)write(fd, tail, k) : (long)read(fd, tail, k);
            if (t <= 0) break;
            r += t;
            left -= (uint32_t)t;
            if ((size_t)t < k) break;
        }
    }
    if (r > 0) f->pos += r;
    return r < 0 ? -1 : r;
}

// --- for LZEXPAND (lz16.c): a handle read, written, moved and closed in host memory -------------

long w16_file_read(unsigned h, void *buf, size_t n) {
    struct dosfile *f = file_of(h);
    if (!f || f->rfd < 0 || lseek(f->rfd, f->pos, SEEK_SET) < 0) return -1;
    long r = (long)read(f->rfd, buf, n);
    if (r > 0) f->pos += r;
    return r < 0 ? -1 : r;
}

long w16_file_write(unsigned h, const void *buf, size_t n) {
    struct dosfile *f = file_of(h);
    if (!f || f->wfd < 0 || lseek(f->wfd, f->pos, SEEK_SET) < 0) return -1;
    long r = (long)write(f->wfd, buf, n);
    if (r > 0) f->pos += r;
    return r < 0 ? -1 : r;
}

long w16_file_seek(unsigned h, long off, int origin) {
    struct dosfile *f = file_of(h);
    return f && origin >= 0 && origin <= 2 ? (long)seek(f, off, origin) : -1;
}

int w16_file_close(unsigned h) { return close_handle(h); }

// --- INT 21h: DOS's file calls ---------------------------------------------------------

// The last call's error, for 59h: TREE asks it after a find runs out, and stops on anything but "no
// more files".
static int g_last_error;
char g_w16_not_ready;

void w16_dos_set_error(int e) { g_last_error = e; }

static void dos_ok(struct cpu16 *c) { c->flags &= (uint16_t)~F_CF; }
static int dos_err(struct cpu16 *c, int e) { c->flags |= F_CF; c->r[R_AX].w = (uint16_t)e; g_last_error = e; return 0; }

// DS:DX's path, each '/' a backslash: DOS's own parser took either (DJGPP's programs send '/').
static char *ds_dx_path(struct cpu16 *c) {
    char *s = malloc(DOS_PATH * 2);
    if (s && cpu16_str(c, c->sreg[S_DS], c->r[R_DX].w, s, DOS_PATH * 2) < 0) { free(s); return 0; }
    for (char *p = s; p && *p; p++) if (*p == '/') *p = '\\';
    return s;
}

// The DTA a find writes into. A SEARCH LIVES IN ITS DTA, as DOS kept it in the DTA's 21 reserved
// bytes: a program may start a second search (in another DTA, or to check one file) while walking a
// first, and Sierra's Setup does, copying `*.pat`. w16 keeps there a tag, the pattern, the next
// entry's index and the attributes; the folder, which does not fit, is an index into the folders
// searched so far (each kept once, the list grown as programs search new ones).
static uint32_t g_dta;
static uint8_t g_dta_real;                       // DOS's own (a PSP's) and 1Ah's from real mode: a segment

void w16_dos_set_dta(uint32_t far) { g_dta = far; g_dta_real = 1; }
int w16_dos_dta_real(void) { return g_dta_real; }

// The DTA's bytes in either mode: a DPMI program's find runs in protected mode on the DTA DOS gave
// it in real mode, and the other way round after a reflection.
// The linear address of a DTA set in protected mode, or 0.
static uint32_t pm_dta_lin(struct cpu16 *c, uint32_t len) {
    uint16_t s = (uint16_t)(g_dta >> 16), off = (uint16_t)g_dta;
    unsigned i = cpu16_index(s);
    const struct cpu16_desc *x = i && i < CPU16_MAX_DESC ? &c->desc[i] : 0;
    int ok = x && (x->kind == D_DATA || (x->kind == D_CODE && c->code_writes));   // cpu16.h's code_writes
    if (!ok || !(x->flags & CPU16_DF_LIN) || !cpu16_fits(x, off, len)) return 0;
    return x->lin + off;
}

uint8_t *w16_dos_dta_ptr(struct cpu16 *c, uint32_t len, int write) {
    uint16_t s = (uint16_t)(g_dta >> 16), off = (uint16_t)g_dta;
    if (g_dta_real == c->real) return cpu16_ptr(c, s, off, len, write);
    if (g_dta_real) return cpu16_linear_ptr(c, c->lin_origin + ((uint32_t)s << 4) + off, len);
    uint32_t lin = pm_dta_lin(c, len);
    return lin ? cpu16_linear_ptr(c, lin, len) : 0;
}

uint32_t w16_dos_dta_seg_off(struct cpu16 *c) {
    if (g_dta_real) return g_dta;
    uint32_t lin = pm_dta_lin(c, 1) - c->lin_origin;
    return lin && lin < 0x100000u ? (lin >> 4) << 16 | (lin & 15) : g_dta;
}

static uint8_t *dta_ptr(struct cpu16 *c, uint32_t len) { return w16_dos_dta_ptr(c, len, 1); }
uint32_t w16_dos_get_dta(void) { return g_dta; }
static char **g_find_dirs;
static unsigned g_find_ndirs;

#define FIND_TAG 0xF6                            // byte 0 of a DTA w16's find wrote
#define FIND_DONE 0xFF                           // its `next` once the search has ended (find_next())

struct find { const char *host; char pattern[13]; unsigned next; uint8_t attr; };

static int find_dir_id(const char *host) {
    for (unsigned i = 0; i < g_find_ndirs; i++)
        if (!strcmp(g_find_dirs[i], host)) return (int)i;
    char **g = realloc(g_find_dirs, sizeof *g * (g_find_ndirs + 1));
    if (!g) return -1;
    g_find_dirs = g;
    if (!(g[g_find_ndirs] = strdup(host))) return -1;
    return (int)g_find_ndirs++;
}

// The search the DTA holds, into *f; -1 when it holds none (never a find's, or written over).
static int find_load(const uint8_t *dta, struct find *f) {
    unsigned id = (unsigned)(dta[13] | dta[14] << 8);
    if (dta[0] != FIND_TAG || id >= g_find_ndirs) return -1;
    memcpy(f->pattern, dta + 1, 12);
    f->pattern[12] = 0;
    f->host = g_find_dirs[id];
    f->next = dta[15];
    f->attr = dta[17];
    return 0;
}

static void find_store(uint8_t *dta, int dir_id, const char *pattern, unsigned next, uint8_t attr) {
    memset(dta, 0, 21);
    dta[0] = FIND_TAG;
    memcpy(dta + 1, pattern, strnlen(pattern, 12));
    dta[13] = (uint8_t)dir_id;
    dta[14] = (uint8_t)(dir_id >> 8);
    dta[15] = (uint8_t)next;
    dta[17] = attr;
}

// A sum of the name a find wrote at 1Eh, kept at byte 16: whether the program left that name alone.
static uint8_t name_sum(const char *name) {
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < 12 && name[i]; i++) h = (h ^ (uint8_t)name[i]) * 16777619u;
    return (uint8_t)(h ^ h >> 8 ^ h >> 16 ^ h >> 24);
}

// The name the last find returned, from the DTA's 1Eh: as written, or as Borland Pascal's Dos unit
// rewrites it in place (a string: its length first) -- "" when neither is what the sum says was there.
static void last_name(const uint8_t *p, char out[13]) {
    snprintf(out, 13, "%.12s", (const char *)p + 30);
    if (name_sum(out) == p[16]) return;
    unsigned len = p[30];
    if (len >= 1 && len <= 12) {
        memcpy(out, p + 31, len);
        out[len] = 0;
        if (name_sum(out) == p[16]) return;
    }
    out[0] = 0;
}

// One part of a DOS name (the name or the extension) against that part of a pattern, as DOS compares
// FCB fields: ? matches one character or the padding past the end, * the rest of the part, and a
// space only that padding.
static int part83(const char *pat, size_t pn, const char *name, size_t nn, size_t max) {
    if (pn > max && nn <= max) pn = max;         // past 8 or 3 a pattern is cut, as cut83() cuts a name
    for (size_t i = 0; i < pn; i++) {
        if (pat[i] == '*') return 1;
        if (i >= nn) { if (pat[i] != '?' && pat[i] != ' ') return 0; continue; }
        if (pat[i] != '?' && upper(pat[i]) != upper(name[i])) return 0;
    }
    return pn >= nn;
}

static int glob83(const char *pat, const char *name);

// A pattern matches as DOS's do, name and extension apart: "*." is the files with no extension (Ultima
// VII's "U7IFIX*.") and "*.*" every file. One WITHOUT A DOT has a blank extension, as MS-DOS 4.0's
// GETPATH leaves its NAME1, so "*" and "A*" find only names with none ("." and ".." among them).
static int match83(const char *pat, const char *name) {
    const char *pd = strrchr(pat, '.');
    int dots = !strcmp(name, ".") || !strcmp(name, "..");
    if (!pd) {                                   // "README  ": the padding is the blank extension's
        if (!dots && strchr(name, '.')) return 0;
        return part83(pat, strlen(pat), name, strlen(name), 8);
    }
    if (dots) return glob83(pat, name);
    const char *nd = strrchr(name, '.');
    size_t nn = nd ? (size_t)(nd - name) : strlen(name);
    const char *ne = nd ? nd + 1 : name + nn;
    return part83(pat, (size_t)(pd - pat), name, nn, 8) && part83(pd + 1, strlen(pd + 1), ne, strlen(ne), 3);
}

static int glob83(const char *pat, const char *name) {
    for (; *pat; pat++, name++) {
        if (*pat == '*') {
            for (const char *n = name; ; n++) {
                if (glob83(pat + 1, n)) return 1;
                if (!*n) return 0;
            }
        }
        if (!*name || (*pat != '?' && upper(*pat) != upper(*name))) return 0;
    }
    return !*name;
}

// A DOS spec cut into its folder and its last part: "C:\\WINDOWS\\*.WAV" is C:\\WINDOWS and *.WAV,
// "\\*.WAV" the root, "C:*.WAV" drive C:'s current folder, "*.WAV" the current one. The last part.
const char *w16_dos_split(const char *spec, char *dir, size_t cap) {
    const char *cut = strrchr(spec, '\\');
    int drive = spec[0] && spec[1] == ':';
    if (!cut && drive) {                         // that drive's current folder
        const char *f = w16_dos_drive_cwd(spec[0]);
        if (f) snprintf(dir, cap, "%s", f);
        else snprintf(dir, cap, "%c:\\", upper(spec[0]));
        return spec + 2;
    }
    if (!cut) snprintf(dir, cap, "%s", cur_folder());
    else if (cut == spec || (drive && cut == spec + 2)) snprintf(dir, cap, "%.*s\\", (int)(cut - spec), spec);
    else snprintf(dir, cap, "%.*s", (int)(cut - spec), spec);
    return cut ? cut + 1 : spec;
}

// DlgDirList's and LB_DIR's listing of DOS folder `dos`: each file matching `pattern`, with
// DDL_DIRECTORY each folder as "[name]" ("[..]" below a root), with DDL_DRIVES each drive as "[-c-]"
// -- in lower case, as 3.1 listed them. DDL_EXCLUSIVE leaves the files out unless asked for (w16's
// are all read/write, DDL_ARCHIVE). 0, or DOS's error when the folder is not there.
int w16_dir_list(const char *dos, const char *pattern, unsigned attr, void (*add)(void *, const char *),
                 void *ctx) {
    char host[1024], name[300];
    if (w16_dos_path(dos, host, sizeof host, 0, 0, 0) != 0) return E_PATH;
    DIR *d = opendir(host);
    char *path = d ? malloc(1400) : 0;
    if (!path) { if (d) closedir(d); return E_PATH; }
    int files = !(attr & 0x8000) || (attr & 0x21), all = !strcmp(pattern, "*.*");
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        struct stat st;
        snprintf(path, 1400, "%s/%s", strcmp(host, "/") ? host : "", de->d_name);
        if (stat(path, &st) != 0) continue;
        int dir = S_ISDIR(st.st_mode);
        if (dir ? !(attr & 0x10) : !files || (!all && !match83(pattern, de->d_name))) continue;
        size_t n = 0;
        if (dir) name[n++] = '[';
        for (const char *p = de->d_name; *p && n < sizeof name - 3; p++)
            name[n++] = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
        if (dir) name[n++] = ']';
        name[n] = 0;
        add(ctx, name);
    }
    closedir(d);
    free(path);
    size_t len = strlen(dos);
    if ((attr & 0x10) && len > 3) add(ctx, "[..]");
    for (char k = 'A'; (attr & 0x4000) && k <= 'Z'; k++)
        if (drive_root(k)) {
            char drv[6] = { '[', '-', (char)(k + 32), '-', ']', 0 };
            add(ctx, drv);
        }
    return 0;
}


int w16_dos_dir_id(const char *host) { return find_dir_id(host); }
const char *w16_dos_dir_host(unsigned id) { return id < g_find_ndirs ? g_find_dirs[id] : 0; }

// A component's '*' as '?'s to the end of its 8.3 field, as TRUENAME spells a pattern.
static size_t star_field(const char *s, size_t n, size_t width, char *out) {
    size_t k = 0;
    for (size_t i = 0; i < n && k < width; i++) {
        if (s[i] == '*') { while (k < width) out[k++] = '?'; break; }
        out[k++] = upper(s[i]);
    }
    return k;
}

int w16_dos_truename(const char *dos, char *out, size_t cap) {
    char f[DOS_PATH * 2];
    if (!dos[0]) return E_PATH;
    int e = full_dos(dos, f, sizeof f);
    if (e) return e == E_DRIVE ? E_PATH : e;
    size_t len = 0;
    for (const char *p = f; *p; ) {
        const char *end = strchr(p, '\\');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (!memchr(p, '*', n)) {
            if (len + n >= cap) return E_PATH;
            for (size_t i = 0; i < n; i++) out[len++] = upper(p[i]);
        } else {
            char buf[16];
            const char *dot = memchr(p, '.', n);
            size_t nn = dot ? (size_t)(dot - p) : n, k = star_field(p, nn, 8, buf);
            if (dot) { buf[k++] = '.'; k += star_field(dot + 1, n - nn - 1, 3, buf + k); }
            if (len + k >= cap) return E_PATH;
            memcpy(out + len, buf, k);
            len += k;
        }
        if (!end) break;
        if (len + 1 >= cap) return E_PATH;
        out[len++] = '\\';
        p = end + 1;
    }
    out[len] = 0;
    return 0;
}

// The drive's label named as a file -- a dot after its eighth character; 0 when it has none.
static int label_name(char d, char out[13]) {
    char label[64];
    if (!w16_dos_label(d, label, sizeof label)) return 0;
    snprintf(out, 13, "%.8s%s%.3s", label, strlen(label) > 8 ? "." : "", strlen(label) > 8 ? label + 8 : "");
    return 1;
}

// THE CHARACTER DEVICES, found by name before any directory -- whatever the drive, folder or
// extension (C:NUL, \\TMP\\NUL.TXT) -- as MS-DOS 4.0's DEVNAME compares a name's first 8 characters.
const char *w16_dos_device(const char *dos_name) {
    static const char *const DEV[] = { "CON", "NUL", "AUX", "COM1", "COM2", "COM3", "COM4", "CLOCK$",
                                       "PRN", "LPT1", "LPT2", "LPT3" };
    char dev[9];
    size_t n = 0;
    const char *base = strrchr(dos_name, '\\'), *slash = strrchr(dos_name, '/');
    if (slash && (!base || slash > base)) base = slash;
    base = base ? base + 1 : dos_name[0] && dos_name[1] == ':' ? dos_name + 2 : dos_name;
    while (base[n] && base[n] != '.' && base[n] != ':' && n < 8) { dev[n] = upper(base[n]); n++; }
    if (base[n] && base[n] != '.' && base[n] != ':') return 0;        // longer than any device's
    dev[n] = 0;
    for (unsigned i = 0; i < sizeof DEV / sizeof DEV[0]; i++)
        if (!strcmp(dev, DEV[i])) return DEV[i];
    return 0;
}

static struct tm *dos_now(struct tm *out);

// A find of a device's name: DOS's Build_device_ent -- the name without its extension, attribute 40h,
// the time now, and nothing for a find-next. (DOS's size field held the device header's segment; 0.)
static int find_device(struct cpu16 *c, const char *dev) {
    uint8_t *p = dta_ptr(c, 43);
    if (!p) return -1;
    memset(p, 0, 43);
    p[0] = FIND_TAG;                             // a find-next after it: no more
    p[13] = p[14] = 0xFF;
    p[21] = 0x40;
    struct tm now, *tm = dos_now(&now);
    uint16_t t = tm ? (uint16_t)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2) : 0;
    uint16_t dt = tm ? (uint16_t)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday) : 0;
    memcpy(p + 22, &t, 2);
    memcpy(p + 24, &dt, 2);
    memcpy(p + 30, dev, strlen(dev) + 1);
    c->r[R_AX].w = 0;
    dos_ok(c);
    return 0;
}

// Find-first answered with the volume label: its entry alone, as DOS answered.
static int find_label(struct cpu16 *c, char d) {
    char name[13];
    if (!label_name(d, name)) return dos_err(c, 18);
    uint8_t *p = dta_ptr(c, 43);
    if (!p) return -1;
    memset(p, 0, 43);
    p[21] = 0x08;
    memcpy(p + 30, name, strlen(name) + 1);
    p[0] = FIND_TAG;                             // a find-next after it: no more
    p[13] = p[14] = 0xFF;
    dos_ok(c);
    return 0;
}

// A host name against the one the DTA kept: case ignored, as DOS's capitals compare, and only as far
// as the DTA's 12 characters -- a longer host name comes back cut.
static int same_name12(const char *a, const char *after) {
    for (int i = 0; i < 12; i++, a++, after++) {
        int x = upper(*a), y = upper(*after);
        if (x != y) return 0;
        if (!x) break;
    }
    return 1;
}

// A FIND RESUMES AFTER THE NAME IT LAST RETURNED (the DTA's, at 1Eh), not merely at the next place: a
// program that deletes each file it finds -- Ultima VII clearing GAMEDAT for a new game -- skips none,
// as a FAT directory's entries stay where they are when one is deleted. DTA byte 15: 0 the search's
// start, 1 resume after that name; byte 16 the name's sum; bytes 18-20 its place in the order. The
// name at that place resumes after it; else the nearest name like it (an earlier one went); else the
// place itself, which the next name moved into when the program deleted the last one -- and when the
// program changed the name, the place after (DOS's own resume was by position, from these bytes alone).
static int find_next(struct cpu16 *c) {
    uint8_t *p = dta_ptr(c, 43);
    if (!p) return -1;
    struct find f;
    if (find_load(p, &f) < 0 || f.next == FIND_DONE) return dos_err(c, 18);
    int dir_id = p[13] | p[14] << 8;
    char after[13] = "";
    if (f.next) last_name(p, after);
    uint32_t at = (uint32_t)(p[18] | p[19] << 8 | p[20] << 16);
    pthread_mutex_lock(&g_listing_lock);
    const struct listing *l = listing_of(f.host);
    size_t n = l ? l->n : 0;
    size_t from = 0;                             // where this find looks first
    if (f.next) {
        from = at + 1;
        if (after[0] && !(at < n && same_name12(l->names + l->order[at], after))) {
            from = at;                           // the nearest name it could be: a twin further off is another
            for (size_t k = 1; k <= n; k++) {
                if (at >= k && at - k < n && same_name12(l->names + l->order[at - k], after)) { from = at - k + 1; break; }
                if (at + k < n && same_name12(l->names + l->order[at + k], after)) { from = at + k + 1; break; }
            }
        }
    }
    // "*.*" matches every name, with a dot or without, as DOS's did -- a host name past 8.3 too.
    int all = !strcmp(f.pattern, "*.*"), found = 0;
    for (size_t i = from; i < n && !found; i++) {
        const char *name = l->names + l->order[i];
        if (!all && !match83(f.pattern, name)) continue;
        char path[1100];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", strcmp(f.host, "/") ? f.host : "", name);
        if (stat(path, &st) != 0) continue;
        int dir = S_ISDIR(st.st_mode);
        if (dir && !(f.attr & 0x10)) continue;
        find_store(p, dir_id, f.pattern, 1, f.attr);
        p[18] = (uint8_t)i;
        p[19] = (uint8_t)(i >> 8);
        p[20] = (uint8_t)(i >> 16);
        memset(p + 21, 0, 43 - 21);
        p[21] = dir ? 0x10 : 0x20;
        struct tm *tm = localtime(&st.st_mtime);
        uint16_t t = tm ? (uint16_t)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2) : 0;
        uint16_t dt = tm ? (uint16_t)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday) : 0;
        memcpy(p + 22, &t, 2);
        memcpy(p + 24, &dt, 2);
        uint32_t size = dir ? 0 : st.st_size > 0xFFFFFFFF ? 0xFFFFFFFFu : (uint32_t)st.st_size;   // a folder's is 0
        memcpy(p + 26, &size, 4);
        snprintf((char *)p + 30, 13, "%s", name);
        for (char *q = (char *)p + 30; *q; q++) *q = upper(*q);   // in capitals, as a FAT directory holds it
        p[16] = name_sum((const char *)p + 30);
        found = 1;
    }
    pthread_mutex_unlock(&g_listing_lock);
    if (found) {                                 // AX 0, as DOS answered (undocumented; DOSBox does the same)
        c->r[R_AX].w = 0;
        dos_ok(c);
        return 0;
    }
    p[15] = FIND_DONE;                           // a later find-next says the same
    return dos_err(c, 18);                       // no more files
}

// WINDOWS' OWN CLOCK: how far it runs from SaunaOS's, in seconds. Date/Time sets the date and time
// through DOS (2Bh, 2Dh); w16 keeps the change in memory, never touching SaunaOS's clock, as DOSBox
// keeps its own -- so only this program sees it, until it ends (each program is its own w16).
// 2Ah and 2Ch answer from it.
static long g_clock_offset;

// Windows' own clock now, broken down; 0 when the C library cannot.
static struct tm *dos_now(struct tm *out) {
    time_t now = time(0) + g_clock_offset;
    struct tm *tm = localtime(&now);
    if (tm) *out = *tm;
    return tm ? out : 0;
}

static uint8_t bcd(int v) { return (uint8_t)((v / 10) << 4 | v % 10); }

// INT 1Ah, the BIOS clock, from Windows' own clock as DOS's 2Ah/2Ch are. 00h: CX:DX ticks since
// midnight at the PIT's 1193180/65536 Hz (~18.2), AL 0 (no midnight passed) -- a benchmark's timer
// (WinBench 3.1), so it carries the sub-second part DOS's 2Ch drops. 02h: the time in BCD (CH:CL:DH,
// DL 0 no daylight saving); 04h: the date in BCD (CH century, CL year, DH month, DL day). CF clear.
// The BIOS's ticks since midnight now, and the broken-down time they came from.
uint32_t w16_bios_ticks_tm(struct tm *tm) {
    memset(tm, 0, sizeof *tm);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t now = ts.tv_sec + g_clock_offset;
    if (!localtime_r(&now, tm)) return 0;
    uint64_t us = (uint64_t)(tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec) * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
    return (uint32_t)(us * 1193180u / (65536u * 1000000ull));
}


int w16_bios_time(struct cpu16 *c) {
    struct tm tm;
    uint32_t ticks = w16_bios_ticks_tm(&tm);
    switch (c->r[R_AX].w >> 8) {
    case 0x00: {
        c->r[R_CX].w = (uint16_t)(ticks >> 16);
        c->r[R_DX].w = (uint16_t)ticks;
        c->r[R_AX].w &= 0xFF00;
        break;
    }
    case 0x02:
        c->r[R_CX].w = (uint16_t)(bcd(tm.tm_hour) << 8 | bcd(tm.tm_min));
        c->r[R_DX].w = (uint16_t)(bcd(tm.tm_sec) << 8);
        break;
    case 0x04:
        c->r[R_CX].w = (uint16_t)(bcd((tm.tm_year + 1900) / 100) << 8 | bcd(tm.tm_year % 100));
        c->r[R_DX].w = (uint16_t)(bcd(tm.tm_mon + 1) << 8 | bcd(tm.tm_mday));
        break;
    default:
        return -1;
    }
    dos_ok(c);
    return 0;
}

// 2Bh and 2Dh: the date (CX year, DH month, DL day) or the time (CH hour, CL minutes, DH seconds)
// made Windows' own. AL 0, or FF for one DOS refused -- a year before 1980 or after 2099, the 30th
// of February, the 25th hour.
static void dos_set_clock(struct cpu16 *c, int date) {
    struct tm tm, want;
    int ok = dos_now(&tm) != 0;
    if (ok && date) {
        tm.tm_year = c->r[R_CX].w - 1900;
        tm.tm_mon = (c->r[R_DX].w >> 8) - 1;
        tm.tm_mday = c->r[R_DX].w & 0xFF;
        ok = c->r[R_CX].w >= 1980 && c->r[R_CX].w <= 2099;
    } else if (ok) {
        tm.tm_hour = c->r[R_CX].w >> 8;
        tm.tm_min = c->r[R_CX].w & 0xFF;
        tm.tm_sec = c->r[R_DX].w >> 8;
        ok = tm.tm_hour < 24 && tm.tm_min < 60 && tm.tm_sec < 60;
    }
    want = tm;
    tm.tm_isdst = -1;
    time_t t = ok ? mktime(&tm) : (time_t)-1;
    // mktime moves a day past the month's end on; DOS refused it
    ok = t != (time_t)-1 && tm.tm_mday == want.tm_mday && tm.tm_mon == want.tm_mon;
    if (ok) g_clock_offset = (long)(t - time(0));
    c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | (ok ? 0x00 : 0xFF));
}

int w16_dos_file(struct cpu16 *c) {
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    switch (ah) { // dispatch-ok: bounded by DOS's INT 21h functions, the ABI
    case 0x0E:                                   // select drive: its folder is the one it had
        if ((c->r[R_DX].w & 0xFF) < 26) w16_dos_set_drive((char)('A' + (c->r[R_DX].w & 0xFF)));
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | 26);
        return 0;
    case 0x19:                                   // the current drive
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | (upper(cur_folder()[0]) - 'A'));
        return 0;
    case 0x1A:                                   // set the DTA
        g_dta = (uint32_t)c->sreg[S_DS] << 16 | c->r[R_DX].w;
        g_dta_real = c->real;
        return 0;
    case 0x2F:                                   // get the DTA
        c->sreg[S_ES] = (uint16_t)(g_dta >> 16);
        c->r[R_BX].w = (uint16_t)g_dta;
        return 0;
    case 0x2B: case 0x2D:                        // set the date, the time: Windows' own clock
        dos_set_clock(c, ah == 0x2B);
        return 0;
    case 0x2A: case 0x2C: {                      // date, time
        struct tm now, *tm = dos_now(&now);
        if (!tm) return -1;
        if (ah == 0x2A) {
            c->r[R_CX].w = (uint16_t)(tm->tm_year + 1900);
            c->r[R_DX].w = (uint16_t)((tm->tm_mon + 1) << 8 | tm->tm_mday);
            c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | tm->tm_wday);
        } else {
            c->r[R_CX].w = (uint16_t)(tm->tm_hour << 8 | tm->tm_min);
            c->r[R_DX].w = (uint16_t)(tm->tm_sec << 8);
        }
        return 0;
    }
    case 0x36:                                   // free space: 512 MiB of 16 KiB clusters, DOSBox's shape. No
        c->r[R_AX].w = 32;                       // figure past 7FFFh: sectors x bytes as 8000h (32 KiB clusters)
        c->r[R_BX].w = 0x7FFF;                   // is negative to a signed 16-bit multiply, and Ultima VII
        c->r[R_CX].w = 512;                      // then has no room
        c->r[R_DX].w = 0x7FFF;
        return 0;
    case 0x3B: case 0x39: case 0x3A: case 0x41: case 0x43: case 0x4E: {
        static char host[1024], full[DOS_PATH * 2];   // the task thread's alone
        char *dos = ds_dx_path(c);
        if (!dos) return dos_err(c, E_PATH);
        int e;
        if (ah == 0x4E) {                        // find first: the folder, then the pattern
            static char folder[DOS_PATH * 2];
            char *sl = strrchr(dos, '\\');
            int drive = dos[0] && dos[1] == ':';
            char pattern[13];                    // the DTA holds 12: a longer one is cut first
            const char *last = sl ? sl + 1 : drive ? dos + 2 : dos;
            if (strlen(last) < sizeof pattern || !cut83(last, pattern)) snprintf(pattern, sizeof pattern, "%s", last);
            // The volume-label bit: 08h alone is the label alone (DOS 3+); with other bits the label is
            // one more root entry, answered only when the pattern names it -- else a "does it exist"
            // FindFirst with attribute 3Fh finds every file (Jazz Jackrabbit's HELPME).
            if (c->r[R_CX].w & 0x08) {
                char d = drive ? upper(dos[0]) : upper(cur_folder()[0]), name[13];
                int root = sl ? sl == dos + (drive ? 2 : 0)
                              : d >= 'A' && d <= 'Z' && strlen(folder_of(d - 'A')) == 3;
                if ((c->r[R_CX].w & 0xFF) == 0x08 || (root && label_name(d, name) && match83(pattern, name))) {
                    free(dos);
                    return find_label(c, d);
                }
            }
            if (sl) {
                *sl = 0;
                if (!dos[0] || (drive && !dos[2])) snprintf(folder, sizeof folder, "%s\\", dos);
                else snprintf(folder, sizeof folder, "%s", dos);
            } else {
                snprintf(folder, sizeof folder, drive ? "%c:" : ".", dos[0]);
            }
            e = w16_dos_path(folder, host, sizeof host, 0, 0, 0);
            free(dos);
            if (e) return dos_err(c, e == E_NOT_READY ? e : E_PATH);   // $FIND_FIRST maps a bad path into one
            // A device by its name alone -- not by a wildcard, nor in a search that asks for the label.
            const char *dev = strpbrk(pattern, "?*") || (c->r[R_CX].w & 0x08) ? 0 : w16_dos_device(pattern);
            struct stat fst;
            if (dev) return stat(host, &fst) == 0 && S_ISDIR(fst.st_mode) ? find_device(c, dev) : dos_err(c, E_PATH);
            int id = find_dir_id(host);
            uint8_t *p = dta_ptr(c, 43);
            if (!p) return -1;
            if (id < 0) return dos_err(c, 8);    // out of memory
            find_store(p, id, pattern, 0, (uint8_t)c->r[R_CX].w);
            return find_next(c);
        }
        if (ah == 0x3B) {                        // chdir: that drive's folder, the current drive kept
            e = w16_dos_cd(dos);
            free(dos);
            if (e) return dos_err(c, E_PATH);
            dos_ok(c);
            return 0;
        }
        e = w16_dos_path(dos, host, sizeof host, ah == 0x39, full, sizeof full);
        free(dos);
        if (e) return dos_err(c, ah == 0x3B ? E_PATH : e);
        if ((ah == 0x3A || ah == 0x41 || (ah == 0x43 && (c->r[R_AX].w & 0xFF) == 1)) && w16_drive_is_cd(full[0]))
            return dos_err(c, E_ACCESS);
        struct stat st;
        switch (ah) {
        case 0x39: if (mkdir(host, 0755) != 0) return dos_err(c, E_ACCESS); break;
        case 0x3A:                               // a folder that is a drive's current one, or not empty: DOS's 10h, 05h
            for (int k = 0; k < 26; k++)
                if (!strcasecmp(g_cds[k], full)) return dos_err(c, 0x10);
            if (rmdir(host) != 0) return dos_err(c, E_ACCESS);
            break;
        case 0x41: if (unlink(host) != 0) return dos_err(c, E_ACCESS); break;
        case 0x43:                               // attributes: a folder, or an archive
            if (stat(host, &st) != 0) return dos_err(c, E_FILE);
            if ((c->r[R_AX].w & 0xFF) == 0) c->r[R_CX].w = S_ISDIR(st.st_mode) ? 0x10 : 0x20;
            break;
        }
        dos_ok(c);
        return 0;
    }
    case 0x3C: case 0x3D: {                      // create, open
        char *dos = ds_dx_path(c);
        if (!dos) return dos_err(c, E_PATH);
        int h = w16_open_dos(dos, c->r[R_AX].w & 3, ah == 0x3C, 0, 0);
        free(dos);
        if (h < 0) return dos_err(c, -h);
        c->r[R_AX].w = (uint16_t)h;
        dos_ok(c);
        return 0;
    }
    case 0x5B: case 0x6C: {                      // create a new file; extended open (DS:SI, BX mode, DX action)
        int ext = ah == 0x6C;
        char *dos = malloc(DOS_PATH * 2), host[1024];
        if (dos && cpu16_str(c, c->sreg[S_DS], ext ? c->r[R_SI].w : c->r[R_DX].w, dos, DOS_PATH * 2) < 0) {
            free(dos);
            dos = 0;
        }
        if (!dos) return dos_err(c, E_PATH);
        struct stat st;
        int exists = !w16_dos_path(dos, host, sizeof host, 0, 0, 0) && stat(host, &st) == 0;
        // DX's low nibble says what to do when it exists (0 fail, 1 open, 2 replace), its next when it
        // does not (0 fail, 1 create); 5Bh is 6Ch's 10h.
        unsigned act = ext ? c->r[R_DX].w : 0x10, how = exists ? (act & 15) : (act >> 4 & 15);
        int e = exists && S_ISDIR(st.st_mode) ? E_ACCESS
              : how == 0 ? (exists ? 0x50 : E_FILE) : how > (exists ? 2u : 1u) ? 1 : 0;
        int h = e ? 0 : w16_open_dos(dos, ext ? c->r[R_BX].w & 3 : 2, !exists || how == 2, 0, 0);
        free(dos);
        if (e || h < 0) return dos_err(c, e ? e : -h);
        c->r[R_AX].w = (uint16_t)h;
        if (ext) c->r[R_CX].w = !exists ? 2 : how == 2 ? 3 : 1;
        dos_ok(c);
        return 0;
    }
    case 0x3E:                                   // close
        if (close_handle(c->r[R_BX].w) < 0) return dos_err(c, E_HANDLE);
        dos_ok(c);
        return 0;
    case 0x3F: case 0x40: {                      // read, write
        long r = w16_file_rw(c, c->r[R_BX].w, (uint32_t)c->sreg[S_DS] << 16 | c->r[R_DX].w, c->r[R_CX].w, ah == 0x40);
        if (r == -2) return -1;
        if (r < 0) return dos_err(c, E_HANDLE);
        c->r[R_AX].w = (uint16_t)r;
        dos_ok(c);
        return 0;
    }
    case 0x42: {                                 // seek
        struct dosfile *f = file_of(c->r[R_BX].w);
        int whence = c->r[R_AX].w & 0xFF;
        if (!f || whence > 2) return dos_err(c, E_HANDLE);
        off_t off = (int32_t)((uint32_t)c->r[R_CX].w << 16 | c->r[R_DX].w);
        off_t r = seek(f, off, whence);
        if (r < 0) return dos_err(c, 25);
        c->r[R_AX].w = (uint16_t)r;
        c->r[R_DX].w = (uint16_t)(r >> 16);
        dos_ok(c);
        return 0;
    }
    case 0x44:                                   // IOCTL: every handle is a file on a disk
        if ((c->r[R_AX].w & 0xFF) == 0) { c->r[R_DX].w = 0; dos_ok(c); return 0; }
        if ((c->r[R_AX].w & 0xFF) == 8) {
            int fixed = w16_dos_fixed((uint8_t)c->r[R_BX].w);
            if (fixed < 0) return dos_err(c, E_DRIVE);
            c->r[R_AX].w = (uint16_t)fixed;
            dos_ok(c);
            return 0;
        }
        return dos_err(c, 1);
    case 0x47: {                                 // DL's drive's folder (0 the current), no drive or first '\'
        uint8_t dl = (uint8_t)c->r[R_DX].w;
        const char *f = dl ? (dl <= 26 ? w16_dos_drive_cwd((char)('A' + dl - 1)) : 0) : cur_folder();
        if (!f) return dos_err(c, E_DRIVE);
        uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_SI].w, 64, 1);
        if (!p) return -1;
        snprintf((char *)p, 64, "%s", f + 3);
        c->r[R_AX].w = 0x0100;                     // DOS's own (undocumented) answer: Write scans for AL's 0
        dos_ok(c);
        return 0;
    }
    case 0x4F:
        return find_next(c);
    case 0x56: {                                 // rename DS:DX to ES:DI
        static char to[DOS_PATH * 2], hf[1024], ht[1024];
        char *from = ds_dx_path(c);
        if (!from) return dos_err(c, E_PATH);
        int e = cpu16_str(c, c->sreg[S_ES], c->r[R_DI].w, to, sizeof to) < 0 ? E_PATH : 0;
        if (!e) e = w16_dos_path(from, hf, sizeof hf, 0, 0, 0);
        if (!e) e = w16_dos_writable(from);
        if (!e) e = w16_dos_path(to, ht, sizeof ht, 1, 0, 0);
        free(from);
        if (e) return dos_err(c, e);
        // DOS refuses a name that is taken; the host's rename() replaces it.
        struct stat st;
        if (!stat(ht, &st) && strcasecmp(hf, ht)) return dos_err(c, E_ACCESS);
        if (rename(hf, ht) != 0) return dos_err(c, E_ACCESS);
        dos_ok(c);
        return 0;
    }
    case 0x57: {                                 // a file's date and time
        struct dosfile *f = file_of(c->r[R_BX].w);
        struct stat st;
        if (!f || fstat(f->rfd >= 0 ? f->rfd : f->wfd, &st) != 0) return dos_err(c, E_HANDLE);
        if ((c->r[R_AX].w & 0xFF) == 0) {
            struct tm *tm = localtime(&st.st_mtime);
            c->r[R_CX].w = tm ? (uint16_t)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2) : 0;
            c->r[R_DX].w = tm ? (uint16_t)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday) : 0;
        }
        dos_ok(c);
        return 0;
    }
    case 0x59: {                                 // extended error: the last one, its class, action and locus
        int e = g_last_error, missing = e == E_FILE || e == E_PATH || e == 18;
        c->r[R_AX].w = (uint16_t)e;
        c->r[R_BX].w = !e ? 0 : missing ? 0x0803 : e == E_ACCESS ? 0x0303 : 0x0D03;   // BH class, BL action: abort
        c->r[R_CX].w = (uint16_t)((c->r[R_CX].w & 0xFF) | (e ? 0x0200 : 0));           // CH locus: a disk
        return 0;
    }
    default:
        return -1;
    }
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------
// THE OPEN FILES ARE NAMES AND PLACES: each handle is reopened by its host path, for reading, writing
// or both as it was, at the position it had. One whose file has gone since stays closed, said on stderr:
// the program then meets a bad handle, as it would a file another program deleted.

void dosfs16_snap_save(struct snap16_w *w) {
    snap16_tag(w, "FILE");
    for (int k = 0; k < 26; k++) snap16_str(w, g_mount[k]);
    snap16_put(w, g_unmounted, sizeof g_unmounted);
    snap16_u32(w, sizeof g_cds);
    snap16_put(w, g_cds, sizeof g_cds);
    snap16_u32(w, (uint32_t)g_cur);
    snap16_u32(w, (uint32_t)g_nfiles);
    for (int i = 0; i < g_nfiles; i++) {
        const struct dosfile *f = &g_files[i];
        uint8_t how = (uint8_t)((f->rfd >= 0) | (f->wfd >= 0) << 1);
        int64_t pos = f->pos;
        snap16_put(w, &how, 1);
        snap16_put(w, &pos, sizeof pos);
        snap16_str(w, how ? f->host : 0);
    }
    snap16_u32(w, (uint32_t)g_last_error);
    snap16_u32(w, g_dta);
    snap16_put(w, &g_dta_real, 1);
    snap16_u32(w, g_find_ndirs);
    for (unsigned i = 0; i < g_find_ndirs; i++) snap16_str(w, g_find_dirs[i]);
    int64_t off = g_clock_offset;
    snap16_put(w, &off, sizeof off);
}

int dosfs16_snap_load(struct snap16_r *r) {
    if (snap16_rtag(r, "FILE") < 0) return -1;
    for (int i = 0; i < g_nfiles; i++) close_handle((unsigned)i + FIRST_HANDLE);   // the machine before's
    for (int k = 0; k < 26; k++) {
        free(g_mount[k]);
        g_mount[k] = snap16_rstr(r);
    }
    snap16_get(r, g_unmounted, sizeof g_unmounted);
    if (snap16_rsize(r, sizeof g_cds, "the current folders") < 0) return -1;
    snap16_get(r, g_cds, sizeof g_cds);
    for (int k = 0; k < 26; k++) g_cds[k][DOS_PATH - 1] = 0;
    uint32_t cur = snap16_ru32(r);
    g_cur = cur < 26 ? (int)cur : 'C' - 'A';
    g_folders_gen++;
    uint32_t n = snap16_ru32(r);
    if (r->err || n > r->n - r->at) { snap16_bad(r, "the snapshot's files are damaged"); return -1; }
    if (n > (uint32_t)g_nfiles) {
        struct dosfile *g = realloc(g_files, sizeof *g * n);
        if (!g) { snap16_bad(r, "no memory to restore the snapshot"); return -1; }
        g_files = g;
        for (uint32_t i = (uint32_t)g_nfiles; i < n; i++) g_files[i] = (struct dosfile){ -1, -1, 0, 0 };
        g_nfiles = (int)n;
    }
    for (uint32_t i = 0; i < n && !r->err; i++) {
        uint8_t how = 0;
        int64_t pos = 0;
        snap16_get(r, &how, 1);
        snap16_get(r, &pos, sizeof pos);
        char *host = snap16_rstr(r);
        if (!how || !host) { free(host); continue; }
        int wfd = how & 2 ? open(host, O_WRONLY) : -1;
        int rfd = how & 1 ? open(host, O_RDONLY) : -1;
        if (((how & 2) && wfd < 0) || ((how & 1) && rfd < 0)) {
            fprintf(stderr, "w16: %s, open when the snapshot was taken, would not open again: %s\n", host,
                    strerror(errno));
            if (wfd >= 0) close(wfd);
            if (rfd >= 0) close(rfd);
            free(host);
            continue;
        }
        g_files[i] = (struct dosfile){ rfd, wfd, (off_t)pos, host };
    }
    g_last_error = (int)snap16_ru32(r);
    g_dta = snap16_ru32(r);
    snap16_get(r, &g_dta_real, 1);
    for (unsigned i = 0; i < g_find_ndirs; i++) free(g_find_dirs[i]);
    free(g_find_dirs);
    g_find_dirs = 0;
    g_find_ndirs = 0;
    uint32_t nd = snap16_ru32(r);
    if (!r->err && nd > r->n - r->at) { snap16_bad(r, "the snapshot's folders are damaged"); return -1; }
    if (!r->err && nd && !(g_find_dirs = calloc(nd, sizeof *g_find_dirs))) {
        snap16_bad(r, "no memory to restore the snapshot");
        return -1;
    }
    for (uint32_t i = 0; i < nd && !r->err; i++) {
        g_find_dirs[i] = snap16_rstr(r);
        if (!g_find_dirs[i]) g_find_dirs[i] = strdup("");
        g_find_ndirs++;
    }
    int64_t off = 0;
    snap16_get(r, &off, sizeof off);
    g_clock_offset = (long)off;
    return r->err ? -1 : 0;
}
