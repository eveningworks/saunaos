// hlpbroker -- opens Help Viewer for a Windows program that may not spawn.
//
// w16 runs a Windows program in a sandbox with no right to start another
// process, and a program's F1 has to open a window. So w16 starts this
// BEFORE it closes its own sandbox and keeps the write end of the pipe
// that is this process's standard input; WinHelp() then writes a line.
// What this will do for whatever is on the pipe is exactly one thing --
// start /bin/wm/apps/hlpview, with options it checks -- so a w16 that has
// been taken over can open a help file, and nothing else. (The viewer
// pledges itself, so a help file's bytes are read in a sandbox.)
//
// A line is tab-separated fields. `OPEN`, then any of `-c` NUMBER,
// `-k` KEYWORD, `-m` MACRO, then the help file's path; or `QUIT`. A new
// OPEN closes the window this started before, as a second WinHelp() call
// to the same Help window replaces its topic. It exits when the pipe
// closes (the program ended) and leaves the window: closing it is the
// user's, as with Windows Help. A line may instead be `WINHELP`, the path of
// WINHELP.EXE, an optional `-i`ID and the file's path: it starts w16 on that
// program, for a machine that has Windows' own Help and is set to use it.
//
// It also SAVES THE PROGRAM'S OWN SCREEN EFFECT, which the sandbox keeps
// w16 from writing: the FIRST line is `PROGRAM` and the program's path,
// written by w16 before its sandbox closes and never taken again, and
// `EFFECT` with off, a preset's word (ucrt_effect_word) or custom then sets
// that program's eight effect keys and nothing else (w16_prefs_save_effect). A w16 taken
// over can change its own program's look -- not its drive C:, not another's. `SET`, a key and its word
// keeps what a DOS program's window changed -- its menu bar, Alt+Enter, "Run with HIMEM only" -- the same
// way, for the keys in SETTABLE alone: the window's own, never a drive or a path.
//
// `DEFAULT`, a key and its word keeps a DOS window's setting for EVERY program -- `dos_fps` alone (the
// frame-rate readout), w16_prefs_save_default_word()'s list.
//
// IT CHANGES A DOS WINDOW'S DISC: `DISC` and a disc image's path asks automountd to mount it -- which it
// does for an unsandboxed asker only, and w16's sandbox is closed by the time a person picks a disc. Only
// a file that IS a disc image, read only, as the File Manager offers the same person; it stays mounted,
// as one the File Manager mounted does. AND ONLY ONE OLDER THAN THIS BROKER: a w16 taken over could
// otherwise write an image made to attack the kernel's ISO 9660 reader and have it mounted with nobody
// choosing it. Both `created` (which utime() cannot set) and `modified` must predate the broker's start.
// A program that rewrites an OLD file and sets its time back still gets through: the full answer is a
// chooser outside the sandbox (docs/roadmap/roadmap.md). `FLOPPY` and a FAT floppy image's path is the
// same for A:, by the same rules, but mounted WRITABLE inside the window's own folder, /media/w16-<pid>/
// (UDRIVE_MOUNT_IMAGE_AT) -- the one path under /media its sandbox may write -- and unmounted when the
// window ends, so its last writes reach the file. A refusal of either is answered at once on standard
// output, `DISC` and the errno; the window reads where an image went from the mount table.
//
// IT ANSWERS ON ITS STANDARD OUTPUT WHEN A HELP WINDOW CLOSES, so the program's FindWindow can wait
// on it as on Windows (WinBench waits for its licence's window to come and go). Each OPEN and
// WINHELP line is numbered from 1 in the order received, and `CLOSED\tN` says window N is gone --
// at once for a line this refused or a start that failed; a newer N is the one still open.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>
#include "rt/sys.h"
#include "common/w16prefs.h"
#include "base/udrive.h"
#include "base/uiso.h"
#include "base/ucue.h"
#include "base/ufatimg.h"
#include "query_abi.h"
#include <errno.h>
#include <sys/stat.h>
#include <time.h>

#define VIEWER "/bin/wm/apps/hlpview"
#define LINE_MAX_BYTES 4096
#define SETTABLE (1ull << W16K_SCALE | 1ull << W16K_DOS_SPEED | 1ull << W16K_DOS_SOUND | 1ull << W16K_DOS_MEMORY | \
                  1ull << W16K_DOS_MANAGER | 1ull << W16K_DOS_FULLSCREEN | 1ull << W16K_DOS_FIT | 1ull << W16K_DOS_LOCK | \
                  1ull << W16K_DOS_SOUND2 | 1ull << W16K_DOS_3D | 1ull << W16K_DOS_VIDEO | 1ull << W16K_DOS_STEADY | 1ull << W16K_JIT)

static int g_child;
static unsigned g_seq;                  // OPEN and WINHELP lines received

static void report_closed(unsigned seq) {
    char out[24];
    int n = snprintf(out, sizeof out, "CLOSED\t%u\n", seq);
    if (write(1, out, (size_t)n) < 0) { /* the program ended: nobody to tell */ }
}

// One per window started: reaps it, then says it is gone. The only reaper of its child.
struct waiter { int pid; unsigned seq; };
// g_child is the main loop's and the waiters': a reaped child's pid is forgotten under this lock, so
// close_child() never signals a pid the kernel may have handed to another process since.
static pthread_mutex_t g_child_lock = PTHREAD_MUTEX_INITIALIZER;

static void *wait_child(void *arg) {
    struct waiter wt = *(struct waiter *)arg;
    free(arg);
    int code;
    sys_waitpid(wt.pid, &code);
    pthread_mutex_lock(&g_child_lock);
    if (g_child == wt.pid) g_child = 0;
    pthread_mutex_unlock(&g_child_lock);
    report_closed(wt.seq);
    return 0;
}

// A thread to reap the window and say so; if one cannot be started the window is reported closed at
// once -- a program waiting for it to go would otherwise wait forever.
static void watch_child(int pid, unsigned seq) {
    struct waiter *wt = malloc(sizeof *wt);
    pthread_t t;
    if (wt) { wt->pid = pid; wt->seq = seq; }
    if (!wt || pthread_create(&t, 0, wait_child, wt) != 0) { free(wt); report_closed(seq); return; }
    pthread_detach(t);
}

// Closes the window this started last; its waiter reaps it and reports.
static void close_child(void) {
    pthread_mutex_lock(&g_child_lock);
    if (g_child > 0) sys_kill(g_child, 15);
    g_child = 0;
    pthread_mutex_unlock(&g_child_lock);
}

#define W16BIN "/bin/w16"

// `WINHELP`, the program's path, an optional `-i`ID and the help file's: Windows' own WINHELP.EXE under
// w16 -- argv for /bin/w16, or 0. The program must be named winhelp.exe, the ID is letters, the file is
// an absolute path: w16 is itself sandboxed, and this opens that one program on that one kind of file.
static int build_winhelp(char *line, char **argv, int max) {
    int n = 0;
    argv[n++] = (char *)W16BIN;
    char *f = strtok(line, "\t");
    if (!f || strcmp(f, "WINHELP")) return 0;
    char *exe = strtok(NULL, "\t");
    if (!exe || exe[0] != '/') return 0;
    const char *base = strrchr(exe, '/') + 1;
    if (strcasecmp(base, "winhelp.exe")) return 0;
    argv[n++] = exe;
    argv[n++] = (char *)"--";
    while ((f = strtok(NULL, "\t")) != NULL) {
        if (n + 2 >= max) return 0;
        if (f[0] == '-' && f[1] == 'i') {
            size_t k = 2;
            while (f[k] >= 'a' && f[k] <= 'z' && k < 40) k++;
            if (k == 2 || f[k]) return 0;
            argv[n++] = f;
        } else if (f[0] == '/') {
            argv[n++] = f;
        } else {
            return 0;
        }
    }
    argv[n] = NULL;
    return n >= 4 && argv[n - 1][0] == '/';
}

// Fields to argv for the viewer, or 0 if the line is not one this will run.
static int build(char *line, char **argv, int max) {
    int n = 0;
    argv[n++] = (char *)VIEWER;
    char *f = strtok(line, "\t");
    if (!f || strcmp(f, "OPEN")) return 0;
    while ((f = strtok(NULL, "\t")) != NULL) {
        if (n + 3 >= max) return 0;
        if (!strcmp(f, "-c") || !strcmp(f, "-k") || !strcmp(f, "-m")) {
            char *v = strtok(NULL, "\t");
            if (!v) return 0;
            argv[n++] = f;
            argv[n++] = v;
        } else if (f[0] == '/') {
            argv[n++] = f;                          // the help file: an absolute path
        } else {
            return 0;
        }
    }
    argv[n] = NULL;
    return n >= 2 && argv[n - 1][0] == '/';
}

// automountd's answers to the discs asked for: read, so its replies never fill the channel, and a
// refusal said in the log.
static void drain_drives(void) {
    struct udrive_msg m;
    while (udrive_take_reply(&m))
        if (m.result) fprintf(stderr, "hlpbroker: automountd refused a disc: %s\n", strerror(-m.result));
}

// A refusal of a DISC line, to the window waiting for its mount.
static void report_disc(int err) {
    char out[24];
    int n = snprintf(out, sizeof out, "DISC\t%d\n", err);
    if (write(1, out, (size_t)n) < 0) { /* the program ended: nobody to tell */ }
}

// Why `path` may not be mounted for the window, as an errno: 0 when it may. `floppy`: a FAT image's
// test, else a CD's.
static int disc_refused(const char *path, time_t start, int floppy) {
    struct stat st;
    if (stat(path, &st) != 0) return ENOENT;
    if (st.st_ctime >= start || st.st_mtime >= start) return EPERM;    // written since the window started
    return (floppy ? ufatimg_is_image(path) : uiso_is_image(path)) == 1 ? 0 : ENODEV;
}

// The window's floppies' folder, /media/w16-<its pid>/ -- the one its sandbox may write (w16.c).
static char g_floppies[32];
static pid_t g_window;

// The window has ended: each floppy mounted for it unmounted -- its last writes reach the image file --
// and the folder goes with the last (udrive_eject_image()). Answers are waited for, boundedly: a request
// still queued when this exits is lost.
static void eject_floppies(void) {
    size_t n = strlen(g_floppies);
    int asked = 0;
    struct query_fsinfo fs;
    for (unsigned i = 0; sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs) > 0; i++)
        if ((fs.flags & QUERY_FS_IMAGE) && !strncmp(fs.point, g_floppies, n) && udrive_ask_eject_image(fs.point) == 0)
            asked++;
    struct udrive_msg m;
    for (int waited = 0; asked && waited < 10000; waited += 50) {
        while (asked && udrive_take_reply(&m))
            if (m.verb == UDRIVE_EJECT_IMAGE) asked--;
        if (asked) sys_sleep_ms(50);
    }
}

int main(void) {
    time_t start = time(0);   // with the window: a disc written since is not mounted for it (DISC)
    g_window = getppid();   // before the window can end
    snprintf(g_floppies, sizeof g_floppies, "/media/w16-%d/", (int)g_window);
    // NOT SANDBOXED, on purpose: a child inherits its parent's promises and path list
    // (abi/sandbox_abi.h), so a broker that pledged would leave the viewer without a window. What
    // keeps it harmless is how little it does -- one program, checked options, a bounded line.
    static char line[LINE_MAX_BYTES];
    static char program[W16_PATH_MAX];       // set by the first line only
    int first = 1;
    size_t len = 0;
    for (;;) {
        char c;
        long r = read(0, &c, 1);
        if (r <= 0) break;                           // the program ended
        if (c != '\n') {
            if (len + 1 < sizeof line) line[len++] = c;
            continue;
        }
        line[len] = 0;
        len = 0;
        int was_first = first;
        first = 0;
        if (was_first && !strncmp(line, "PROGRAM\t/", 9) && strlen(line + 8) < sizeof program) {
            snprintf(program, sizeof program, "%s", line + 8);
            continue;
        }
        if (!strncmp(line, "EFFECT\t", 7)) {
            if (program[0] && w16_prefs_save_effect(program, line + 7) < 0)
                fprintf(stderr, "hlpbroker: could not save %s's screen effect\n", program);
            continue;
        }
        if (!strncmp(line, "SET\t", 4)) {             // a DOS window's own setting, kept for its next start
            char *key = line + 4, *word = strchr(key, '\t');
            if (word) *word++ = 0;
            if (!program[0] || !word || w16_prefs_save_word(program, key, word, SETTABLE) < 0)
                fprintf(stderr, "hlpbroker: could not save %s's %s\n", program, key);
            continue;
        }
        if (!strncmp(line, "DEFAULT\t", 8)) {         // the DOS window's setting for every program
            char *key = line + 8, *word = strchr(key, '\t');
            if (word) *word++ = 0;
            if (!word || w16_prefs_save_default_word(key, word) < 0)
                fprintf(stderr, "hlpbroker: could not save the default %s\n", key);
            continue;
        }
        if (!strncmp(line, "FLOPPY\t/", 8)) {         // into the window's own folder, which it may write
            drain_drives();
            const char *path = line + 7;
            static unsigned next;
            char rel[16];
            int err = disc_refused(path, start, 1);
            snprintf(rel, sizeof rel, "w16-%d/%u", (int)g_window, next++);
            if (!err && udrive_ask_mount_image_at(path, rel) != 0) err = ENOSYS;
            if (err) {
                fprintf(stderr, "hlpbroker: floppy %s not mounted for the window: %s\n", path, strerror(err));
                report_disc(err);
            }
            continue;
        }
        if (!strncmp(line, "DISC\t/", 6)) {
            drain_drives();
            // A sheet's age says nothing of its data file's, which is what the kernel will read.
            int sheet;
            char *data = ucue_data_file(line + 5, &sheet);
            const char *path = data ? data : line + 5;
            int err = data ? disc_refused(path, start, 0) : ENODEV;
            if (!err && udrive_ask_mount_image(path) != 0) err = ENOSYS;
            if (err) {
                fprintf(stderr, "hlpbroker: %s not mounted for the window: %s\n", path, strerror(err));
                report_disc(err);
            }
            free(data);
            continue;
        }
        if (!strcmp(line, "QUIT")) { close_child(); continue; }
        char *argv[16];
        int winhelp = !strncmp(line, "WINHELP\t", 8);
        if (!winhelp && strncmp(line, "OPEN\t", 5)) continue;
        unsigned seq = ++g_seq;
        if (!(winhelp ? build_winhelp(line, argv, 16) : build(line, argv, 16))) { report_closed(seq); continue; }
        close_child();
        int pid = sys_spawn_argv(winhelp ? W16BIN : VIEWER, argv);
        pthread_mutex_lock(&g_child_lock);
        g_child = pid > 0 ? pid : 0;
        pthread_mutex_unlock(&g_child_lock);
        if (pid > 0) watch_child(pid, seq);
        else report_closed(seq);
    }
    eject_floppies();
    return 0;
}
