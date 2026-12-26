// command16.c -- COMMAND.COM for w16's DOS machine (docs/design/dos-design.md, stage 1b): the
// prompt, the built-in commands, .BAT files, redirection and pipes. DOSBox's shape -- the shell is
// the host's, not a DOS program -- but reached the NTVDM way, through a stub in the guest:
//
//   0100  BOP 00          start: this shell's state, its block shrunk, the banner
//   0104  BOP 01          a step: one line read or run (a key to wait for rewinds to it)
//         TEST AX,AX / JZ 0104
//         MOV AX,4B00h / INT 21h     an external program: the stub's own EXEC, with DS:DX and
//         BOP 02          ES:BX the step left; then its end read, and back to the step
//         JMP 0104
//   0117  BOP 03          INT 2Eh, the first shell's: DS:SI's line taken, then stepped as above
//         ...             (BOP 04, BOP 05 after a program) until it is done, then IRET -- the
//                         caller's registers kept, which DOS's did not promise
//   0144  CALL FAR [01C0] a device driver's INIT (CONFIG.SYS's DEVICE=, DEVLOAD), where the step
//         CALL FAR [01C4] sends IP: its strategy and interrupt entries with ES:BX the request, as
//         BOP 06          SYSINIT called them; then the driver kept or dropped, and back to the step
//         JMP 0104
//
// so a program the shell runs is the stub's child as it was COMMAND.COM's -- its PSP's parent, its
// handles inherited, its end resuming the stub after the INT 21h -- and the CPU thread never nests.
// Every shell's state is kept by its PSP: a program may start another COMMAND.COM.
//
// THE STATE IS THE HOST'S, THE MEMORY THE GUEST'S: the environment (SET, PATH, PROMPT) is the
// shell's block in guest memory, which its children copy, and handles are its JFT, which
// redirection points at a file for the length of one command.
#include "dos16.h"
#include "dossnap16.h"
#include "dosfs16.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "kappend.h"

// The stub, run at PSP:0100.
static const uint8_t g_stub[] = {
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x00,   // 0100 BOP start
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x01,   // 0104 BOP step
    0x85, 0xC0,                          // 0108 TEST AX,AX
    0x74, 0xF8,                          // 010A JZ 0104
    0xB8, 0x00, 0x4B,                    // 010C MOV AX,4B00h
    0xCD, 0x21,                          // 010F INT 21h
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x02,   // 0111 BOP after the program
    0xEB, 0xED,                          // 0115 JMP 0104
    0x1E, 0x06,                          // 0117 PUSH DS, ES: the caller's registers kept
    0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55,   // 0119 PUSH AX BX CX DX SI DI BP
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x03,   // 0120 BOP INT 2Eh's line
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x04,   // 0124 BOP its step
    0x3D, 0x01, 0x00,                    // 0128 CMP AX,1
    0x72, 0xF7,                          // 012B JB 0124
    0x77, 0x0B,                          // 012D JA 013A
    0xB8, 0x00, 0x4B,                    // 012F MOV AX,4B00h
    0xCD, 0x21,                          // 0132 INT 21h
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x05,   // 0134 BOP after its program
    0xEB, 0xEA,                          // 0138 JMP 0124
    0x5D, 0x5F, 0x5E, 0x5A, 0x59, 0x5B, 0x58,   // 013A POP BP DI SI DX CX BX AX
    0x07, 0x1F,                          // 0141 POP ES, DS
    0xCF,                                // 0143 IRET
    0x2E, 0xFF, 0x1E, 0xC0, 0x01,        // 0144 CALL FAR [CS:01C0]: the driver's strategy
    0x2E, 0xFF, 0x1E, 0xC4, 0x01,        // 0149 CALL FAR [CS:01C4]: its interrupt entry
    0xC4, 0xC4, DOS16_BOP_SHELL, 0x06,   // 014E BOP after its INIT
    0xEB, 0xB0,                          // 0152 JMP 0104
};
#define INT2E_ENTRY 0x0117
#define DEVINIT_ENTRY 0x0144

const uint8_t *command16_image(uint32_t *size) {
    *size = sizeof g_stub;
    return g_stub;
}

// The shell's block: its PSP, the stub, EXEC's parameter block, the tail and name it hands a child,
// and a stack. What is left of memory is the programs'.
enum { SH_PARAS = 0x50, SH_PB = 0x180, SH_REQ = 0x1A0, SH_STRAT = 0x1C0, SH_INTR = 0x1C4, SH_TAIL = 0x200,
       SH_PATH = 0x280, SH_SP = 0x4FE };
#define LINE_MAX 128                    // a typed line, as COMMAND.COM's buffer held it
#define ENV_ROOM 1024                   // a started shell's environment, at least: what SET grows into

// The step's answer to the stub (AX): step again, run the program it prepared, or (INT 2Eh's) done.
enum { NEXT = 0, EXEC = 1, DONE = 2 };
// A command's outcome.
enum run { R_DONE, R_EXEC, R_WAIT, R_ENDED, R_DEVINIT };
// What a command is waiting for: a key or a line, typed at the console.
enum wait { W_NONE, W_PAUSE, W_STOP_BATCH, W_DEL_ALL, W_COPY_CON, W_DATE, W_TIME, W_MORE };

struct batch {
    struct batch *up;                   // the batch that CALLed this one
    char *text;                         // the whole file, read when it started
    size_t len, pos;
    char **argv;                        // %0 (as it was typed) and its arguments
    int argc, shift;
};

struct dos16_shell {
    struct dos16_shell *next;
    uint16_t psp;                       // its block: the environment, and EXEC's parameter block
    int root;                           // the first shell, whose INT 2Eh runs a line
    int in2e;                           // one of INT 2Eh's: its end is the IRET, not a terminate
    struct dos16_shell *line2e;         // the root's: INT 2Eh's lines running, the latest first (each a
                                        // shell of its own, its psp the root's; `next` links them)
    int echo, once, permanent;
    char *cmd;                          // /C's or /K's command, still to run
    char *boot_path, *boot_tail;        // the first shell's program, run as /C would (dos16_boot_shell)
    int cmd_typed;                      // `cmd` is a prompt's first line: shown after the prompt as typed
    char **devices;                     // the first shell's CONFIG.SYS DEVICE= lines still to load
    int ndevices, idevice;
    int dev_stage;                      // DEVLOAD's INIT is running: its end finishes the stage
    int errorlevel;
    struct batch *bat;
    int echo_before_batch;

    // FOR's loop: one at a time (MS-DOS refused a nested FOR).
    struct { int on; char var; char **items; int n, i; char *cmd; } fo;

    // The line running: its pipeline's commands, and the one now -- its redirections and the pipe
    // files between it and its neighbours.
    char **stages;
    int nstages, stage;
    int redirected[2];
    uint8_t saved[2];
    char pipe_in[DOS_PATH], pipe_out[DOS_PATH];

    int prompted, gap;                  // the prompt shown; a blank line owed before the next one
    char prompt[256];                   // the prompt shown (PROMPT_MAX), for the line editor to show again
    int booting;                        // the window's program is starting: a failure stops the run
    enum wait wait;
    char wait_arg[DOS_PATH];
    int copy_fh;
    long copy_bytes;
    char *more;                         // DIR /P's or HELP's text still to page, and DIR's folder ("" for HELP)
    size_t more_len, more_pos;
    char more_dir[DOS_PATH * 2];
};

// --- small things -------------------------------------------------------------------

static struct dos16_shell *shell_of(struct dos16 *d, uint16_t psp) {
    for (struct dos16_shell *s = d->shells; s; s = s->next)
        if (s->psp == psp) return s;
    return 0;
}

static uint32_t at(uint16_t seg, uint16_t off) { return (uint32_t)seg * 16 + off; }
static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }
// [a, a+len) of guest memory as the shell's program sees it (dos16_lin()), or zeros nothing keeps:
// a page the call's #PF brings in before it runs again.
static uint8_t *gm(struct dos16 *d, uint32_t a, uint32_t len) {
    static uint8_t *scratch;
    static uint32_t cap;
    uint8_t *p = dos16_lin(d, a, len ? len : 1);
    if (p) return p;
    if (cap < len + 1) { free(scratch); scratch = calloc(1, len + 1); cap = scratch ? len + 1 : 0; }
    if (scratch) memset(scratch, 0, cap);
    return scratch ? scratch : (uint8_t *)"\0\0";
}

static void out(struct dos16 *d, const char *s) { dos16_write(d, 1, s, (unsigned)strlen(s)); }

static void outf(struct dos16 *d, const char *fmt, ...) {
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    int n = vsnprintf(0, 0, fmt, ap);
    va_end(ap);
    char *buf = n >= 0 ? malloc((size_t)n + 1) : 0;
    if (buf) {
        vsnprintf(buf, (size_t)n + 1, fmt, again);
        out(d, buf);
        free(buf);
    }
    va_end(again);
}

// The console itself, whatever handle 1 is: the prompt and the questions a command asks.
static void con(struct dos16 *d, const char *s) {
    while (*s) dos16_con_out(d, (uint8_t)*s++);
}

static void upcase(char *s) {
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

static char *skip_blanks(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static void trim_end(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

static void free_list(char **v, int n) {
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}

static int push(char ***v, int *n, const char *s) {
    char **g = realloc(*v, sizeof **v * (size_t)(*n + 1));
    if (!g) return -1;
    *v = g;
    if (!(g[*n] = strdup(s))) return -1;
    (*n)++;
    return 0;
}

// A number with DOS 6's thousands separators.
static void commas(unsigned long long v, char *outp, size_t cap) {
    char raw[32], buf[48];
    snprintf(raw, sizeof raw, "%llu", v);
    size_t n = strlen(raw), j = 0;
    for (size_t i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0) buf[j++] = ',';
        buf[j++] = raw[i];
    }
    buf[j] = 0;
    snprintf(outp, cap, "%s", buf);
}

// --- the environment: the shell's block in guest memory --------------------------------

// The shell whose step runs: its block holds the environment the commands read and write -- under INT
// 2Eh, the first shell's, as DOS's permanent COMMAND.COM kept the master environment.
static struct dos16_shell *g_sh;

static uint16_t env_seg(struct dos16 *d) { return rd16(d, at(g_sh ? g_sh->psp : d->psp, 0x2C)); }

// The block's room in bytes, from its MCB.
static unsigned env_room(struct dos16 *d, uint16_t seg) {
    if (seg <= DOS16_FIRST_MCB || seg >= DOS16_MEM_TOP) return 0;
    return rd16(d, at((uint16_t)(seg - 1), 3)) * 16u;
}

// The strings' length up to and including the empty one that ends them, bounded by the block.
static unsigned env_len(struct dos16 *d, uint16_t seg) {
    unsigned room = env_room(d, seg), i = 0;
    if (!room) return 0;
    const uint8_t *p = gm(d, at(seg, 0), room);
    if (!p[0]) return 2;                               // none: two zeros, then the count
    while (i + 1 < room && (p[i] || p[i + 1])) i++;
    return i + 2;
}

// NAME's value (NAME upper case), or NULL: a copy, which the next call replaces -- the block itself may
// be a bounce buffer the next access to guest memory retires (dos16_lin()).
static const char *env_get(struct dos16 *d, const char *name) {
    static char *val;
    uint16_t seg = env_seg(d);
    unsigned n = env_len(d, seg), i = 0;
    const char *p = (const char *)gm(d, at(seg, 0), n);
    size_t k = strlen(name);
    while (i + 1 < n && p[i]) {
        if (!strncasecmp(p + i, name, k) && p[i + k] == '=') {
            free(val);
            val = strndup(p + i + k + 1, n - (i + k + 1));
            return val;
        }
        i += (unsigned)strnlen(p + i, n - i) + 1;
    }
    return 0;
}

// NAME set to VALUE ("" removes it), the program name behind the strings kept. 0, or -1 when the
// block has no room: "Out of environment space".
static int env_set(struct dos16 *d, const char *name, const char *value) {
    uint16_t seg = env_seg(d);
    unsigned room = env_room(d, seg), n = env_len(d, seg);
    if (!room) return -1;
    // Edited in a copy and stored with one pointer at the end: the block may be a bounce buffer, which
    // any other access to guest memory retires.
    char *p = malloc(room + 1), *buf = malloc(room + 1);
    if (!p || !buf) { free(p); free(buf); return -1; }
    memcpy(p, gm(d, at(seg, 0), room), room);
    p[room] = 0;
    size_t j = 0, k = strlen(name);
    unsigned i = 0;
    while (i + 1 < n && p[i]) {                        // the others, as they were
        size_t len = strlen(p + i);
        if (!(strncasecmp(p + i, name, k) == 0 && p[i + k] == '=')) {
            memcpy(buf + j, p + i, len + 1);
            j += len + 1;
        }
        i += (unsigned)len + 1;
    }
    size_t add = value[0] ? k + 1 + strlen(value) + 1 : 0;
    unsigned trailer_at = n;                           // the count word and the program's name
    unsigned trailer = 0;
    if (trailer_at + 2 <= room && (p[trailer_at] | p[trailer_at + 1] << 8) == 1)
        trailer = 2 + (unsigned)strnlen(p + trailer_at + 2, room - trailer_at - 2) + 1;
    if (j + add + 1 + trailer > room) { free(buf); free(p); return -1; }
    if (add) {                                         // it fits: the test above counted it
        snprintf(buf + j, room + 1 - j, "%s=%s", name, value);
        j += add;
    }
    if (!j) buf[j++] = 0;                              // none: two zeros before the count
    buf[j++] = 0;
    char *tr = trailer ? malloc(trailer) : 0;
    if (trailer && !tr) { free(buf); free(p); return -1; }
    if (trailer) memcpy(tr, p + trailer_at, trailer);
    memset(p, 0, room);
    memcpy(p, buf, j);
    if (trailer) memcpy(p + j, tr, trailer);
    memcpy(gm(d, at(seg, 0), room), p, room);
    free(tr);
    free(buf);
    free(p);
    return 0;
}

// --- the prompt ---------------------------------------------------------------------

static void date_now(struct dos16 *d, int *y, int *m, int *dd, int *wd) {
    struct cpu16 *c = &d->cpu;
    uint16_t ax = c->r[R_AX].w, cx = c->r[R_CX].w, dx = c->r[R_DX].w;
    c->r[R_AX].w = 0x2A00;                             // DOS's own clock: what DATE set
    w16_dos_file(c);
    *y = c->r[R_CX].w; *m = c->r[R_DX].w >> 8; *dd = c->r[R_DX].w & 0xFF; *wd = c->r[R_AX].w & 0xFF;
    c->r[R_AX].w = ax; c->r[R_CX].w = cx; c->r[R_DX].w = dx;
}

static void time_now(struct dos16 *d, int *h, int *mi, int *s) {
    struct cpu16 *c = &d->cpu;
    uint16_t ax = c->r[R_AX].w, cx = c->r[R_CX].w, dx = c->r[R_DX].w;
    dos16_clock(d, 0x2C);
    *h = c->r[R_CX].w >> 8; *mi = c->r[R_CX].w & 0xFF; *s = c->r[R_DX].w >> 8;
    c->r[R_AX].w = ax; c->r[R_CX].w = cx; c->r[R_DX].w = dx;
}

// DOS's clock set: 2Bh (`date`) or 2Dh; AL FFh refused it.
static int clock_set(struct dos16 *d, int date, uint16_t cx, uint16_t dx) {
    struct cpu16 *c = &d->cpu;
    uint16_t ax = c->r[R_AX].w, ocx = c->r[R_CX].w, odx = c->r[R_DX].w;
    c->r[R_AX].w = date ? 0x2B00 : 0x2D00;
    c->r[R_CX].w = cx;
    c->r[R_DX].w = dx;
    if (date) w16_dos_file(c);
    else dos16_clock(d, 0x2D);
    int ok = (c->r[R_AX].w & 0xFF) == 0;
    c->r[R_AX].w = ax; c->r[R_CX].w = ocx; c->r[R_DX].w = odx;
    return ok;
}

static const char *const g_days[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

// The prompt PROMPT asks for, into buf (256 bytes).
#define PROMPT_MAX 256
static void prompt_text(struct dos16 *d, char *buf) {
    const char *p = env_get(d, "PROMPT");
    if (!p || !*p) p = "$P$G";
    struct k_text t;
    k_text_init(&t, buf, PROMPT_MAX);
    for (; *p && t.len < PROMPT_MAX - 64; p++) {
        if (*p != '$' || !p[1]) { k_append(&t, "%c", *p); continue; }
        char k = (char)toupper((unsigned char)*++p);
        int y, m, dd, wd, h, mi, s;
        switch (k) {
        case 'P':                                      // in DOS's upper case, whatever the disk's
            for (const char *q = w16_dos_cwd(); *q && t.len < PROMPT_MAX - 64; q++)
                k_append(&t, "%c", toupper((unsigned char)*q));
            break;
        case 'N': k_append(&t, "%c", w16_dos_cwd()[0]); break;
        case 'G': k_append(&t, ">"); break;
        case 'L': k_append(&t, "<"); break;
        case 'B': k_append(&t, "|"); break;
        case 'Q': k_append(&t, "="); break;
        case '$': k_append(&t, "$"); break;
        case 'H': k_append(&t, "%c", 8); break;
        case 'E': k_append(&t, "%c", 27); break;
        case '_': k_append(&t, "\r\n"); break;
        case 'V': k_append(&t, "SaunaOS DOS, version 6.22"); break;
        case 'D':
            date_now(d, &y, &m, &dd, &wd);
            k_append(&t, "%s %02d-%02d-%04d", g_days[wd % 7], m, dd, y);
            break;
        case 'T':
            time_now(d, &h, &mi, &s);
            k_append(&t, "%2d:%02d:%02d.00", h, mi, s);
            break;
        default: break;
        }
    }
}

static void show_prompt(struct dos16 *d) {
    char buf[PROMPT_MAX];
    prompt_text(d, buf);
    con(d, buf);
}

// --- files: names, wildcards ---------------------------------------------------------

static int has_wild(const char *s) { return strchr(s, '*') || strchr(s, '?'); }

// One part of an 8.3 match: * the rest of the part, ? one character (or none at its end).
static int part_match(const char *pat, size_t pn, const char *name, size_t nn) {
    size_t i = 0, j = 0;
    for (; i < pn; i++, j++) {
        if (pat[i] == '*') return 1;
        if (pat[i] == '?') { if (j > nn) return 0; continue; }
        if (j >= nn || toupper((unsigned char)pat[i]) != toupper((unsigned char)name[j])) return 0;
    }
    return j >= nn;
}

// DOS's match, the FCB way: the pattern's name part against the name before its last dot, its
// extension against the rest -- "A*" is A-names with no extension, "*.*" every name.
static int match(const char *pat, const char *name) {
    if (!strcmp(pat, "*.*")) return 1;
    const char *pd = strrchr(pat, '.'), *nd = strrchr(name, '.');
    if (nd == name) nd = 0;                            // ".x" is a name, not an extension
    size_t pn = pd ? (size_t)(pd - pat) : strlen(pat), nn = nd ? (size_t)(nd - name) : strlen(name);
    const char *pe = pd ? pd + 1 : "", *ne = nd ? nd + 1 : "";
    return part_match(pat, pn, name, nn) && part_match(pe, strlen(pe), ne, strlen(ne));
}

static int cmp_names(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

// The folder a DOS spec names (its part before the last), its host path, and the pattern; the
// spec a folder itself (no wildcard) lists that folder's every name.
struct spec { char dir[DOS_PATH * 2], host[1024], pat[DOS_PATH]; };

// A CD-ROM drive with no disc in it (Drives > Eject): DOS's own words for it, MSCDEX's drive a CD-ROM.
// 1 when `spec`'s drive -- its own letter, else the current one -- is such a drive, and it was said.
static int not_ready(struct dos16 *d, const char *spec) {
    char k = spec[0] && spec[1] == ':' ? spec[0] : w16_dos_cwd()[0];
    if (!w16_dos_no_disc(k)) return 0;
    outf(d, "Not ready reading drive %c\r\n", (char)toupper((unsigned char)k));
    return 1;
}

static int spec_of(const char *spec, struct spec *s) {
    char host[1024], full[DOS_PATH * 2];
    struct stat st;
    if (!has_wild(spec) && w16_dos_path(spec, host, sizeof host, 0, full, sizeof full) == 0
        && stat(host, &st) == 0 && S_ISDIR(st.st_mode)) {
        snprintf(s->dir, sizeof s->dir, "%s", full);
        snprintf(s->host, sizeof s->host, "%s", host);
        snprintf(s->pat, sizeof s->pat, "*.*");
        return 0;
    }
    const char *last = w16_dos_split(spec, s->dir, sizeof s->dir);
    snprintf(s->pat, sizeof s->pat, "%s", *last ? last : "*.*");
    if (w16_dos_path(s->dir, host, sizeof host, 0, full, sizeof full)) return E_PATH;
    snprintf(s->dir, sizeof s->dir, "%s", full);
    snprintf(s->host, sizeof s->host, "%s", host);
    return 0;
}

// The names in s's folder that match, sorted; folders only with `dirs` (1 both, 0 files only).
static int list_names(const struct spec *s, int dirs, char ***names, int *n) {
    DIR *dir = opendir(s->host);
    if (!dir) return E_PATH;
    struct dirent *de;
    while ((de = readdir(dir))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (!match(s->pat, de->d_name)) continue;
        char path[1400];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", strcmp(s->host, "/") ? s->host : "", de->d_name);
        if (stat(path, &st) != 0 || (!dirs && S_ISDIR(st.st_mode))) continue;
        if (push(names, n, de->d_name) < 0) break;
    }
    closedir(dir);
    if (*n) qsort(*names, (size_t)*n, sizeof **names, cmp_names);
    return 0;
}

static void join(const char *dir, const char *name, char *outp, size_t cap) {
    size_t n = strlen(dir);
    snprintf(outp, cap, "%s%s%s", dir, n && dir[n - 1] == '\\' ? "" : "\\", name);
}

static int host_path(const char *dos, char *host, size_t cap, int creating) {
    return w16_dos_path(dos, host, cap, creating, 0, 0);
}

// --- running programs ----------------------------------------------------------------

// A command's program: NAME as given (with its extension) or NAME.COM, .EXE, .BAT, here and then in
// each folder of PATH. 1 .COM, 2 .EXE, 3 .BAT with *full its DOS name; 0 none.
static int find_program(struct dos16 *d, const char *word, char *full, size_t cap) {
    const char *base = strrchr(word, '\\');
    base = base ? base + 1 : word[0] && word[1] == ':' ? word + 2 : word;
    int pathed = base != word, ext = strchr(base, '.') != 0;
    static const char *const exts[] = { ".COM", ".EXE", ".BAT" };
    if (ext) {                                         // README.TXT is no command, as COMMAND.COM said
        const char *dot = strrchr(base, '.');
        if (strcasecmp(dot, ".COM") && strcasecmp(dot, ".EXE") && strcasecmp(dot, ".BAT")) return 0;
    }
    const char *path = pathed ? "" : env_get(d, "PATH");
    char dir[DOS_PATH * 2] = "";
    for (int first = 1;; first = 0) {
        if (!first) {                                  // the next folder of PATH
            if (!path || !*path) break;
            const char *semi = strchr(path, ';');
            size_t n = semi ? (size_t)(semi - path) : strlen(path);
            snprintf(dir, sizeof dir, "%.*s", (int)n, path);
            path = semi ? semi + 1 : path + n;
            if (!dir[0]) continue;
        }
        for (int e = 0; e < (ext ? 1 : 3); e++) {
            char cand[DOS_PATH * 2], host[1024], f[DOS_PATH * 2];
            if (first) snprintf(cand, sizeof cand, "%s%s", word, ext ? "" : exts[e]);
            else {
                join(dir, word, cand, sizeof cand);
                if (!ext) strncat(cand, exts[e], sizeof cand - strlen(cand) - 1);
            }
            struct stat st;
            if (w16_dos_path(cand, host, sizeof host, 0, f, sizeof f) || stat(host, &st) || S_ISDIR(st.st_mode)) continue;
            snprintf(full, cap, "%s", f);
            upcase(full);
            size_t len = strlen(full);
            if (len > 4 && !strcmp(full + len - 4, ".BAT")) return 3;
            if (len > 4 && !strcmp(full + len - 4, ".EXE")) return 2;
            return 1;
        }
    }
    if (!strcasecmp(base, "COMMAND") || !strcasecmp(base, "COMMAND.COM")) {   // ours, as COMSPEC names it
        snprintf(full, cap, "%s", DOS16_COMSPEC);
        return 1;
    }
    return 0;
}

// The stub's EXEC prepared: DS:DX the program, ES:BX the parameter block, AX EXEC.
static enum run prepare_exec(struct dos16 *d, const char *full, const char *tail) {
    struct cpu16 *c = &d->cpu;
    uint16_t psp = g_sh ? g_sh->psp : d->psp;
    char name[DOS_PATH];
    if (strlen(full) >= sizeof name) {                 // DOS's bound on a path, which EXEC reads to
        outf(d, "Path too long for DOS: %s\r\n", full);
        return R_DONE;
    }
    snprintf(name, sizeof name, "%s", full);
    memcpy(gm(d, at(psp, SH_PATH), (uint32_t)strlen(name) + 1), name, strlen(name) + 1);
    size_t n = strlen(tail);
    if (n > 126) n = 126;
    uint8_t *t = gm(d, at(psp, SH_TAIL), (uint32_t)n + 2);
    t[0] = (uint8_t)n;
    memcpy(t + 1, tail, n);
    t[1 + n] = 0x0D;
    dos16_tail_fcbs(d, psp, tail);                     // the first two words of the tail into the FCBs
    uint32_t pb = at(psp, SH_PB);
    wr16(d, pb, rd16(d, at(psp, 0x2C)));               // the shell's environment, copied (INT 2Eh's caller's is not)
    wr16(d, pb + 2, SH_TAIL); wr16(d, pb + 4, psp);
    wr16(d, pb + 6, 0x5C); wr16(d, pb + 8, psp);
    wr16(d, pb + 10, 0x6C); wr16(d, pb + 12, psp);
    c->sreg[S_DS] = psp;
    c->r[R_DX].w = SH_PATH;
    c->sreg[S_ES] = psp;
    c->r[R_BX].w = SH_PB;
    return R_EXEC;
}

// --- batch files ------------------------------------------------------------------

static void free_batch(struct batch *b) {
    free(b->text);
    free_list(b->argv, b->argc);
    free(b);
}

static void end_batch(struct dos16_shell *sh) {
    struct batch *b = sh->bat;
    if (!b) return;
    sh->bat = b->up;
    free_batch(b);
    if (!sh->bat) sh->echo = sh->echo_before_batch;
}

static void end_all_batches(struct dos16_shell *sh) {
    while (sh->bat) end_batch(sh);
    if (sh->fo.on) {
        free_list(sh->fo.items, sh->fo.n);
        free(sh->fo.cmd);
        memset(&sh->fo, 0, sizeof sh->fo);
    }
}

// A .BAT file started: `call` keeps the one running, to go back to; otherwise it is replaced, as
// DOS chained one batch file to the next.
static void start_batch(struct dos16 *d, struct dos16_shell *sh, const char *full, const char *typed,
                        const char *args, int call) {
    char host[1024];
    if (host_path(full, host, sizeof host, 0)) { out(d, "Batch file missing\r\n"); return; }
    FILE *f = fopen(host, "rb");
    if (!f) { out(d, "Batch file missing\r\n"); return; }
    struct batch *b = calloc(1, sizeof *b);
    size_t cap = 0;
    for (;;) {                                         // the file, whole
        if (!b) break;
        if (b->len + 4096 > cap) {
            char *g = realloc(b->text, cap = cap * 2 + 8192);
            if (!g) break;
            b->text = g;
        }
        size_t got = fread(b->text + b->len, 1, cap - b->len - 1, f);
        if (!got) break;
        b->len += got;
    }
    fclose(f);
    if (!b || !b->text) { free(b ? b->text : 0); free(b); return; }
    b->text[b->len] = 0;
    push(&b->argv, &b->argc, typed);
    for (const char *p = args; *p;) {                  // %1.. split as COMMAND.COM split them
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';' || *p == '=') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';' && *p != '=') p++;
        char word[DOS_PATH];
        snprintf(word, sizeof word, "%.*s", (int)(p - s), s);
        push(&b->argv, &b->argc, word);
    }
    if (!sh->bat) sh->echo_before_batch = sh->echo;
    if (call || !sh->bat) b->up = sh->bat;
    else {
        b->up = sh->bat->up;
        free_batch(sh->bat);
    }
    sh->bat = b;
}

// The batch's next line, or NULL at its end. A Ctrl-Z ends the file, as DOS read it.
static char *batch_line(struct batch *b) {
    if (b->pos >= b->len) return 0;
    const char *p = b->text + b->pos, *end = b->text + b->len;
    const char *e = p;
    while (e < end && *e != '\n' && *e != 0x1A) e++;
    if (e < end && *e == 0x1A) b->len = (size_t)(e - b->text);
    b->pos = (size_t)(e - b->text) + (e < end && *e == '\n');
    size_t n = (size_t)(e - p);
    char *line = malloc(n + 1);
    if (!line) return 0;
    memcpy(line, p, n);
    line[n] = 0;
    trim_end(line);
    return line;
}

// %0-%9, %NAME% and %% in a batch line.
static char *expand(struct dos16 *d, struct batch *b, const char *in) {
    size_t cap = strlen(in) * 2 + 256, n = 0;
    char *o = malloc(cap);
    if (!o) return 0;
    for (const char *p = in; *p;) {
        const char *rep = 0;
        char name[64];
        size_t skip = 1;
        if (*p == '%' && p[1] == '%') { rep = "%"; skip = 2; }
        else if (*p == '%' && isdigit((unsigned char)p[1])) {
            int i = p[1] - '0' + b->shift;
            rep = i < b->argc ? b->argv[i] : "";
            skip = 2;
        } else if (*p == '%') {
            const char *e = strchr(p + 1, '%');
            if (e && e - p - 1 > 0 && (size_t)(e - p - 1) < sizeof name) {
                snprintf(name, sizeof name, "%.*s", (int)(e - p - 1), p + 1);
                rep = env_get(d, name);
                if (!rep) rep = "";
                skip = (size_t)(e - p) + 1;
            }
        }
        size_t add = rep ? strlen(rep) : 1;
        if (n + add + 1 > cap) {
            char *g = realloc(o, cap = (n + add + 1) * 2);
            if (!g) { free(o); return 0; }
            o = g;
        }
        if (rep) { memcpy(o + n, rep, add); n += add; }
        else o[n++] = *p;
        p += skip;
    }
    o[n] = 0;
    return o;
}

// COMMAND.COM's delimiters between words (TENV2.ASM's DELIM).
static int cmd_delim(char ch) { return ch == ' ' || ch == '\t' || ch == ',' || ch == ';' || ch == '='; }

static char *skip_delims(char *s) {
    while (cmd_delim(*s)) s++;
    return s;
}

// GOTO, as TBATCH2.ASM's: the label as the FCB parse leaves it -- leading separators (':' among them)
// skipped, its name part, 8 characters at most -- searched for from the file's start: a line's
// delimiters, ':', delimiters again, the label without case, then (under 8 characters) nothing past
// a blank, so ":END" is no ":ENDING". The first that matches; the line after it runs next.
static int go_to(struct batch *b, const char *label) {
    char want[8];
    size_t wn = 0;
    while (*label && strchr(" \t:.;,=+", *label)) label++;
    while (*label && wn < sizeof want && !strchr(" \t.\"/\\[]:|<>+=;,", *label)) want[wn++] = *label++;
    if (!wn) return -1;
    size_t pos = 0;
    while (pos < b->len) {
        const char *p = b->text + pos, *e = memchr(p, '\n', b->len - pos), *end = e ? e : b->text + b->len;
        while (p < end && cmd_delim(*p)) p++;
        if (p < end && *p == ':') {
            for (p++; p < end && cmd_delim(*p); p++) {}
            size_t k = 0;
            while (k < wn && p + k < end && toupper((unsigned char)p[k]) == toupper((unsigned char)want[k])) k++;
            if (k == wn && (wn == 8 || p + k == end || (unsigned char)p[k] <= ' ')) {
                b->pos = e ? (size_t)(e - b->text) + 1 : b->len;
                return 0;
            }
        }
        pos = e ? (size_t)(e - b->text) + 1 : b->len;
    }
    return -1;
}

// --- redirection and pipes ------------------------------------------------------------

// < FILE, > FILE and >> FILE taken out of a command; the names into in/outp (empty when none).
static void take_redirections(char *cmd, char *in, char *outp, int *append) {
    in[0] = outp[0] = 0;
    *append = 0;
    for (char *p = cmd; *p;) {
        if (*p != '<' && *p != '>') { p++; continue; }
        char *start = p, kind = *p++;
        int app = 0;
        if (kind == '>' && *p == '>') { app = 1; p++; }
        while (*p == ' ' || *p == '\t') p++;
        char *name = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '<' && *p != '>') p++;
        char *dst = kind == '<' ? in : outp;
        snprintf(dst, DOS_PATH, "%.*s", (int)(p - name), name);
        if (kind == '>') *append = app;
        memmove(start, p, strlen(p) + 1);
        p = start;
    }
    trim_end(cmd);
}

static void pipe_name(struct dos16 *d, char *outp) {
    const char *tmp = env_get(d, "TEMP");
    char host[1024];
    struct stat st;
    if (!tmp || host_path(tmp, host, sizeof host, 0) || stat(host, &st) || !S_ISDIR(st.st_mode)) tmp = "C:\\";
    // Unique to the pipe, not just the stage: a nested shell or an INT 2Eh line may run a pipeline of
    // its own while this one's files are open, in the same TEMP.
    static unsigned serial;
    char name[16];
    snprintf(name, sizeof name, "%%PIPE%03u.$$$", serial++ % 1000);
    join(tmp, name, outp, DOS_PATH);
}

static void remove_file(const char *dos) {
    char host[1024];
    if (dos[0] && !host_path(dos, host, sizeof host, 0)) unlink(host);
}

static void undo_redirections(struct dos16 *d, struct dos16_shell *sh) {
    for (int h = 1; h >= 0; h--)
        if (sh->redirected[h]) {
            dos16_unredirect(d, (unsigned)h, sh->saved[h]);
            sh->redirected[h] = 0;
        }
}

// The command now done: its redirections undone, the pipe file it read deleted, the next stage set.
static void finish_stage(struct dos16 *d, struct dos16_shell *sh) {
    undo_redirections(d, sh);
    if (sh->pipe_in[0]) remove_file(sh->pipe_in);
    snprintf(sh->pipe_in, sizeof sh->pipe_in, "%s", sh->pipe_out);
    sh->pipe_out[0] = 0;
    if (++sh->stage >= sh->nstages) {
        if (sh->pipe_in[0]) remove_file(sh->pipe_in);
        sh->pipe_in[0] = 0;
        free_list(sh->stages, sh->nstages);
        sh->stages = 0;
        sh->nstages = sh->stage = 0;
    }
}

// --- the built-in commands -------------------------------------------------------------

static enum run run_command(struct dos16 *d, struct dos16_shell *sh, char *line);

typedef enum run (*builtin_fn)(struct dos16 *, struct dos16_shell *, char *);

// KEYB [code[,...]]: the layout INT 9 types with -- DOS's code (SU) or SaunaOS's (FI) -- for this
// window's machine; without one, the layout in use. KEYB is a program on DOS; here, as in DOSBox, it
// is the shell's.
static enum run c_keyb(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char code[16];
    size_t n = 0;
    while (a[n] && a[n] != ',' && a[n] != ' ' && a[n] != '\t' && a[n] != '/' && n < sizeof code - 1) { code[n] = a[n]; n++; }
    code[n] = 0;
    if (!code[0]) {
        outf(d, "Current keyboard code: %s  code page: 437\r\n", d->keyb.code[0] ? d->keyb.code : "US");
        return R_DONE;
    }
    if (keyb16_load(d, code)) { out(d, "Invalid keyboard code specified\r\n"); return R_DONE; }
    d->keyb.chosen = 1;
    return R_DONE;
}

// MOUNT X FOLDER: drive X (C-Y) a SaunaOS folder, for this window's machine until it starts again;
// MOUNT -U X takes one away; MOUNT alone lists the drives and where each is. DOSBox's command, and its
// words.
static enum run c_mount(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (!*a) {
        out(d, "Current mounted drives are:\r\n");
        for (char k = 'A'; k <= 'Z'; k++) {           // A: the floppy, once one has been in
            const char *root = w16_dos_root(k);
            if (root) outf(d, "Drive %c is %s%s\r\n", k, root[0] ? root : "/", w16_dos_mounted(k) ? " (MOUNT)" : "");
        }
        return R_DONE;
    }
    int un = 0;
    if (a[0] == '-' && toupper((unsigned char)a[1]) == 'U' && (a[2] == ' ' || a[2] == '\t')) {
        un = 1;
        a = skip_blanks(a + 2);
    }
    char k = (char)toupper((unsigned char)a[0]);
    if (!(k >= 'C' && k <= 'Y') || (a[1] && a[1] != ':' && a[1] != ' ' && a[1] != '\t')) {
        out(d, "Usage: MOUNT X FOLDER, MOUNT -U X, or MOUNT to list the drives (X is C to Y)\r\n");
        return R_DONE;
    }
    a = skip_blanks(a + (a[1] == ':' ? 2 : 1));
    if (un) {
        if (!w16_dos_root(k)) outf(d, "Drive %c isn't mounted.\r\n", k);
        else if (w16_dos_mount(k, 0)) outf(d, "Drive %c is the current drive and can't be removed.\r\n", k);
        else outf(d, "Drive %c has successfully been removed.\r\n", k);
        return R_DONE;
    }
    size_t n = strlen(a);
    while (n && (a[n - 1] == ' ' || a[n - 1] == '\t')) a[--n] = 0;
    if (n >= 2 && a[0] == '"' && a[n - 1] == '"') { a[n - 1] = 0; a++; }
    if (!*a) {
        out(d, "Usage: MOUNT X FOLDER, MOUNT -U X, or MOUNT to list the drives (X is C to Y)\r\n");
        return R_DONE;
    }
    if (w16_dos_root(k)) {
        const char *root = w16_dos_root(k);
        outf(d, "Drive %c already mounted with %s\r\n", k, root[0] ? root : "/");
        return R_DONE;
    }
    char *real = realpath(a, 0);
    if (!real || w16_dos_mount(k, real)) {
        outf(d, "Directory %s doesn't exist.\r\n", a);
        free(real);
        return R_DONE;
    }
    outf(d, "Drive %c is mounted as local directory %s\r\n", k, real);
    free(real);
    return R_DONE;
}

static enum run c_ver(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh; (void)a;
    out(d, "\r\nSaunaOS DOS, version 6.22\r\n");
    return R_DONE;
}

static enum run c_rem(struct dos16 *d, struct dos16_shell *sh, char *a) { (void)d; (void)sh; (void)a; return R_DONE; }

static enum run c_cls(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh; (void)a;
    bios16_cls(d);
    return R_DONE;
}

static enum run c_echo(struct dos16 *d, struct dos16_shell *sh, char *a) {
    if (*a == '.' || *a == '/' || *a == ':') { a++; outf(d, "%s\r\n", a); return R_DONE; }
    a = skip_blanks(a);
    if (!*a) { outf(d, "ECHO is %s\r\n", sh->echo ? "on" : "off"); return R_DONE; }
    if (!strcasecmp(a, "ON")) sh->echo = 1;
    else if (!strcasecmp(a, "OFF")) sh->echo = 0;
    else outf(d, "%s\r\n", a);
    return R_DONE;
}

static enum run c_pause(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)a;
    out(d, "Press any key to continue . . .");
    sh->wait = W_PAUSE;
    return R_WAIT;
}

static enum run c_cd(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char cwd[DOS_PATH * 2];
    snprintf(cwd, sizeof cwd, "%s", w16_dos_cwd());
    upcase(cwd);
    if (!*a) { outf(d, "%s\r\n", cwd); return R_DONE; }
    if (a[1] == ':' && !a[2]) {                        // that drive's folder
        const char *f = w16_dos_drive_cwd(a[0]);
        if (!f) { out(d, "Invalid drive specification\r\n"); return R_DONE; }
        snprintf(cwd, sizeof cwd, "%s", f);
        upcase(cwd);
        outf(d, "%s\r\n", cwd);
        return R_DONE;
    }
    // Another drive's folder is kept for when that drive is current, as DOS's CD did.
    if (w16_dos_cd(a)) out(d, "Invalid directory\r\n");
    return R_DONE;
}

static void change_drive(struct dos16 *d, char letter) {
    char spec[3] = { letter, ':', 0 };
    if (not_ready(d, spec)) return;
    if (w16_dos_set_drive(letter)) out(d, "Invalid drive specification\r\n");
}

static enum run c_md(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char host[1024];
    if (!*a) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    if (host_path(a, host, sizeof host, 1) || mkdir(host, 0755)) out(d, "Unable to create directory\r\n");
    return R_DONE;
}

static enum run c_rd(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char host[1024];
    if (!*a) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    if (host_path(a, host, sizeof host, 0) || w16_dos_writable(a) || rmdir(host))
        out(d, "Invalid path, not directory,\r\nor directory not empty\r\n");
    return R_DONE;
}

// --- DIR ------------------------------------------------------------------------------

// DIR's switches: DIRCMD's first, then the command's; /-X undoes one. /A's attributes are DOS's
// (10h a folder, 20h a file: every file is one to back up, none hidden, system or read-only, as
// 43h answers).
struct dir_opts {
    int wide, bare, page, sub, lower;
    uint8_t want, refuse;               // /A: attributes an entry must have, and must not
    char order[12];                     // /O's keys in turn, each with its '-' ("" unsorted: the disk's order)
};

struct dir_ent { char *name; int dir; unsigned long long size; time_t mtime; };

// One switch, its letter at p[0] (after '/' and a '-'): the opts changed.
static void dir_switch(struct dir_opts *o, const char *p, int off) {
    if (!*p) return;                                   // a bare "/" ends the line
    char k = (char)toupper((unsigned char)*p++);
    if (*p == ':') p++;
    switch (k) {
    case 'W': o->wide = !off; break;
    case 'B': o->bare = !off; break;
    case 'P': o->page = !off; break;
    case 'S': o->sub = !off; break;
    case 'L': o->lower = !off; break;
    case 'A':
        o->want = o->refuse = 0;
        for (int neg = 0; !off && *p && *p != ' ' && *p != '/'; p++) {
            if (*p == '-') { neg = 1; continue; }
            char a = (char)toupper((unsigned char)*p);
            uint8_t bit = a == 'D' ? 0x10 : a == 'A' ? 0x20 : a == 'H' ? 0x02 : a == 'S' ? 0x04 : a == 'R' ? 0x01 : 0;
            if (neg) o->refuse |= bit;
            else o->want |= bit;
            neg = 0;
        }
        break;
    case 'O': {
        size_t n = 0;
        o->order[0] = 0;
        if (off) break;
        for (; *p && *p != ' ' && *p != '/' && n + 2 < sizeof o->order; p++)
            if (strchr("NESDG-", (char)toupper((unsigned char)*p))) o->order[n++] = (char)toupper((unsigned char)*p);
        o->order[n] = 0;
        if (!n) snprintf(o->order, sizeof o->order, "GN");   // /O alone: folders first, then by name
        break;
    }
    default: break;
    }
}

// The switches in `a` into *o; the first word that is no switch into spec (empty when none).
static void dir_parse(const char *a, struct dir_opts *o, char *spec, size_t cap) {
    for (const char *p = a; *p;) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '/') {
            int off = p[1] == '-';
            dir_switch(o, p + 1 + off, off);
            p++;
            while (*p && *p != ' ' && *p != '\t' && *p != '/') p++;
            continue;
        }
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '/') p++;
        if (spec && p > s && !spec[0]) snprintf(spec, cap, "%.*s", (int)(p - s), s);
    }
}

static const char *g_order;             // dir_cmp's keys: qsort passes no context

static int dir_cmp(const void *pa, const void *pb) {
    const struct dir_ent *a = pa, *b = pb;
    for (const char *k = g_order; *k; k++) {
        int rev = *k == '-';
        if (rev && !*++k) break;
        int r = 0;
        switch (*k) {
        case 'N': r = strcasecmp(a->name, b->name); break;
        case 'E': {
            const char *ea = strrchr(a->name, '.'), *eb = strrchr(b->name, '.');
            r = strcasecmp(ea && ea != a->name ? ea : "", eb && eb != b->name ? eb : "");
            break;
        }
        case 'S': r = a->size < b->size ? -1 : a->size > b->size; break;
        case 'D': r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime; break;
        case 'G': r = b->dir - a->dir; break;
        default: break;
        }
        if (r) return rev ? -r : r;
    }
    return 0;
}

// What DIR writes: straight out, or kept for /P's pages.
struct dir_out { struct dos16 *d; char *buf; size_t len, cap; int keep; };

static void dir_put(struct dir_out *o, const char *fmt, ...) {
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    int n = vsnprintf(0, 0, fmt, ap);
    va_end(ap);
    if (n > 0 && o->len + (size_t)n + 1 > o->cap) {
        size_t cap = (o->len + (size_t)n + 1) * 2;
        char *g = realloc(o->buf, cap);
        if (g) { o->buf = g; o->cap = cap; }
    }
    if (n > 0 && o->len + (size_t)n + 1 <= o->cap) {
        vsnprintf(o->buf + o->len, (size_t)n + 1, fmt, again);
        o->len += (size_t)n;
        if (!o->keep) { out(o->d, o->buf); o->len = 0; }
    }
    va_end(again);
}

static void dir_time(struct dir_out *o, time_t t) {
    struct tm *tm = localtime(&t);
    if (!tm) { dir_put(o, "\r\n"); return; }
    dir_put(o, "%02d-%02d-%02d  %2d:%02d%c\r\n", tm->tm_mon + 1, tm->tm_mday, tm->tm_year % 100,
            (tm->tm_hour + 11) % 12 + 1, tm->tm_min, tm->tm_hour < 12 ? 'a' : 'p');
}

static void dir_case(char *s, int lower) {
    for (; *s; s++) *s = (char)(lower ? tolower((unsigned char)*s) : toupper((unsigned char)*s));
}

// An entry's name as DIR's first columns show it: NAME     EXT where it fits 8.3, a longer one whole.
static void dir_name(char *b, size_t cap, const char *up) {
    char nm[DOS_PATH], ext[DOS_PATH] = "";
    snprintf(nm, sizeof nm, "%s", up);
    char *dot = strrchr(nm, '.');
    if (dot && dot != nm) { snprintf(ext, sizeof ext, "%s", dot + 1); *dot = 0; }
    if (strlen(nm) <= 8 && strlen(ext) <= 3 && !strchr(nm, '.')) snprintf(b, cap, "%-8s %-3s", nm, ext);
    else snprintf(b, cap, "%s", up);
}

static void dir_size(char *b, size_t cap, const struct dir_ent *e) {
    if (e->dir) snprintf(b, cap, "<DIR>");
    else commas(e->size, b, cap);
}

#define DIR_EDGE 25                    // the column DOS's sizes end at: the name's 12, a space, the size's 12
#define DIR_EDGE_MAX (DOS16_COLS - 19) // ...at most: the date and time after it, and no wrap

// Where the sizes of a listing end: further right only for a name that leaves its size no room.
static int dir_edge(const struct dir_ent *ents, int n) {
    size_t edge = DIR_EDGE;
    for (int i = 0; i < n; i++) {
        char name[DOS_PATH + 8], size[32];
        dir_name(name, sizeof name, ents[i].name);
        dir_size(size, sizeof size, &ents[i]);
        size_t w = strlen(name) + 1 + strlen(size);
        if (w > edge && w <= DIR_EDGE_MAX) edge = w;
    }
    return (int)edge;
}

struct dir_total { int files; unsigned long long bytes; int folders; };

// One folder's listing: its matching entries; with /S, then each folder below it. *t sums them.
static void dir_folder(struct dir_out *o, const struct dir_opts *op, const struct spec *s, int first,
                       struct dir_total *t) {
    DIR *dir = opendir(s->host);
    if (!dir) return;
    struct dir_ent *ents = 0;
    int n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(dir))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !match(s->pat, de->d_name)) continue;
        char path[1400];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", strcmp(s->host, "/") ? s->host : "", de->d_name);
        if (stat(path, &st) != 0) continue;
        uint8_t attr = S_ISDIR(st.st_mode) ? 0x10 : 0x20;
        if ((attr & op->want) != op->want || (attr & op->refuse)) continue;
        if (n == cap) {
            struct dir_ent *g = realloc(ents, sizeof *ents * (size_t)(cap = cap * 2 + 16));
            if (!g) break;
            ents = g;
        }
        char *name = strdup(de->d_name);
        if (!name) break;
        ents[n++] = (struct dir_ent){ name, S_ISDIR(st.st_mode), S_ISDIR(st.st_mode) ? 0 : (unsigned long long)st.st_size,
                                      st.st_mtime };
    }
    closedir(dir);
    if (op->order[0] && n > 1) {
        g_order = op->order;
        qsort(ents, (size_t)n, sizeof *ents, dir_cmp);
    }
    // . and .. as DOS listed them below a root, ahead of the rest whatever the order
    int dots = strlen(s->dir) > 3 && !op->bare && match(s->pat, ".") && !(op->refuse & 0x10) && !(op->want & ~0x10);
    int count = 0, col = 0, edge = dir_edge(ents, n);
    unsigned long long bytes = 0;
    if (n || dots || !op->sub) {                       // under /S, only a folder with something to list
        char shown[DOS_PATH * 2];
        snprintf(shown, sizeof shown, "%s", s->dir);
        upcase(shown);
        if (!op->bare) dir_put(o, "%s Directory of %s\r\n\r\n", first ? "" : "\r\n", shown);
        if (dots) {
            struct stat st;
            time_t mt = stat(s->host, &st) == 0 ? st.st_mtime : 0;
            for (int i = 0; i < 2; i++) {
                if (op->wide) {
                    dir_put(o, "%-16s", i ? "[..]" : "[.]");
                    col++;
                } else {
                    dir_put(o, "%-12s %-*s ", i ? ".." : ".", edge - 13, "<DIR>");
                    dir_time(o, mt);
                }
            }
            count += 2;
        }
    }
    for (int i = 0; i < n; i++) {
        const struct dir_ent *e = &ents[i];
        char up[DOS_PATH];
        snprintf(up, sizeof up, "%s", e->name);
        dir_case(up, op->lower);
        count++;
        if (!e->dir) bytes += e->size;
        if (op->bare) {
            if (op->sub) {
                char full[DOS_PATH * 2 + 2];
                join(s->dir, up, full, sizeof full);
                dir_case(full, op->lower);
                dir_put(o, "%s\r\n", full);
            } else {
                dir_put(o, "%s\r\n", up);
            }
            continue;
        }
        if (op->wide) {
            char cellb[DOS_PATH + 2];
            snprintf(cellb, sizeof cellb, e->dir ? "[%s]" : "%s", up);
            int cells = (int)strlen(cellb) / 16 + 1;   // a long name takes the next columns too
            if (col && col + cells > 5) { dir_put(o, "\r\n"); col = 0; }
            dir_put(o, "%-*s", col + cells < 5 ? cells * 16 : 0, cellb);   // no 80th character: it would wrap
            if ((col += cells) >= 5) { dir_put(o, "\r\n"); col = 0; }
            continue;
        }
        char name[DOS_PATH + 8], size[32];
        dir_name(name, sizeof name, up);
        dir_size(size, sizeof size, e);
        int at = (int)strlen(name) < 12 ? 12 : (int)strlen(name), room = edge - at - 1;
        dir_put(o, e->dir ? "%-12s %-*s " : "%-12s %*s ", name, room > 0 ? room : 0, size);
        dir_time(o, e->mtime);
    }
    if (op->wide && col) dir_put(o, "\r\n");
    if (count && !op->bare && op->sub) {               // each folder's own total under /S
        char b[32];
        commas(bytes, b, sizeof b);
        dir_put(o, "%9d file(s) %14s bytes\r\n", count, b);
    }
    t->files += count;
    t->bytes += bytes;
    t->folders += count > 0;
    for (int i = 0; i < n; i++) free(ents[i].name);
    free(ents);
    if (!op->sub) return;
    // The folders below, whatever the pattern: in name order, each listed with the same pattern.
    struct spec below = { .pat = "*.*" };
    snprintf(below.dir, sizeof below.dir, "%s", s->dir);
    snprintf(below.host, sizeof below.host, "%s", s->host);
    char **subs = 0;
    int ns = 0;
    list_names(&below, 1, &subs, &ns);
    for (int i = 0; i < ns; i++) {
        struct spec c;
        char path[1400];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", strcmp(s->host, "/") ? s->host : "", subs[i]);
        if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (strlen(s->dir) + strlen(subs[i]) + 2 > DOS_PATH) continue;   // past DOS's longest path
        join(s->dir, subs[i], c.dir, sizeof c.dir);
        snprintf(c.host, sizeof c.host, "%s", path);
        snprintf(c.pat, sizeof c.pat, "%s", s->pat);
        dir_folder(o, op, &c, first && !t->folders, t);
    }
    free_list(subs, ns);
}

// The next page of what DIR /P or HELP kept: a screen less two lines, then a key asked for. R_WAIT
// while there is more, R_DONE (the text freed) at its end.
static enum run more_page(struct dos16 *d, struct dos16_shell *sh) {
    unsigned rows = dos16_rd8(d, DOS16_BDA_SEG * 16u + 0x84) + 1u, lines = 0;
    size_t start = sh->more_pos;
    while (sh->more_pos < sh->more_len && lines + 2 < rows) {
        const char *p = sh->more + sh->more_pos, *nl = memchr(p, '\n', sh->more_len - sh->more_pos);
        size_t n = nl ? (size_t)(nl - p) + 1 : sh->more_len - sh->more_pos;
        unsigned rows_of = n > 2 ? (unsigned)((n - 2 + DOS16_COLS - 1) / DOS16_COLS) : 1;   // a long name wraps
        if (lines && lines + rows_of + 1 >= rows) break;
        static const char head[] = " Directory of ";   // the folder "(continuing ...)" names
        if (n > sizeof head && !memcmp(p, head, sizeof head - 1))
            snprintf(sh->more_dir, sizeof sh->more_dir, "%.*s", (int)(n - (sizeof head - 1) - 2), p + sizeof head - 1);
        sh->more_pos += n;
        lines += rows_of;
    }
    dos16_write(d, 1, sh->more + start, (unsigned)(sh->more_pos - start));
    if (sh->more_pos < sh->more_len) {
        out(d, "Press any key to continue . . .");
        sh->wait = W_MORE;
        return R_WAIT;
    }
    free(sh->more);
    sh->more = 0;
    return R_DONE;
}

// DIR [spec] [/W /B /P /S /L /A[:attrs] /O[:order]]; DIRCMD's switches come first.
static enum run c_dir(struct dos16 *d, struct dos16_shell *sh, char *a) {
    struct dir_opts op = { 0 };
    char spec_s[DOS_PATH] = "";
    const char *env = env_get(d, "DIRCMD");
    if (env) dir_parse(env, &op, 0, 0);
    dir_parse(a, &op, spec_s, sizeof spec_s);
    struct spec s;
    if (not_ready(d, spec_s)) return R_DONE;
    if (spec_of(spec_s[0] ? spec_s : "*.*", &s)) { out(d, "Path not found\r\n"); return R_DONE; }
    struct dir_out o = { .d = d, .keep = op.page };
    char label[64];
    if (!op.bare) {
        if (w16_dos_label(s.dir[0], label, sizeof label)) dir_put(&o, "\r\n Volume in drive %c is %s\r\n", s.dir[0], label);
        else dir_put(&o, "\r\n Volume in drive %c has no label\r\n", s.dir[0]);
    }
    struct dir_total t = { 0 };
    dir_folder(&o, &op, &s, 1, &t);
    if (!op.bare) {
        char b[32], f[32];
        commas(t.bytes, b, sizeof b);
        commas(64ull * 512 * 0x7FFF, f, sizeof f);     // what 36h answers: the same disk
        if (!t.files) dir_put(&o, "File not found\r\n");
        else if (op.sub) dir_put(&o, "\r\nTotal files listed:\r\n%9d file(s) %14s bytes\r\n%25s bytes free\r\n", t.files, b, f);
        else dir_put(&o, "%9d file(s) %14s bytes\r\n%25s bytes free\r\n", t.files, b, f);
    } else if (!t.files) {
        dir_put(&o, "File not found\r\n");
    }
    if (!op.page) { free(o.buf); return R_DONE; }
    sh->more = o.buf;
    sh->more_len = o.len;
    sh->more_pos = 0;
    snprintf(sh->more_dir, sizeof sh->more_dir, "%s", s.dir);
    upcase(sh->more_dir);
    return more_page(d, sh);
}

static enum run c_type(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (!*a) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    if (has_wild(a)) { out(d, "Invalid filename or file not found\r\n"); return R_DONE; }
    if (not_ready(d, a)) return R_DONE;
    int fh = w16_open_dos(a, 0, 0, 0, 0);
    if (fh < 0) { out(d, "File not found\r\n"); return R_DONE; }
    char buf[4096];
    long n;
    while ((n = w16_file_read((unsigned)fh, buf, sizeof buf)) > 0) {
        char *z = memchr(buf, 0x1A, (size_t)n);        // a text file ends at Ctrl-Z
        dos16_write(d, 1, buf, (unsigned)(z ? z - buf : n));
        if (z) break;
    }
    w16_file_close((unsigned)fh);
    return R_DONE;
}

// The words of `a`, switches (/X) left out -- a switch glued to a word (A.TXT/V) ends it. Copied into
// *store, which the caller frees.
static int words(const char *a, char **w, int cap, char **store) {
    char *buf = malloc(strlen(a) * 2 + 1), *o = buf;
    *store = buf;
    if (!buf) return 0;
    for (const char *p = a; *p; p++) {                 // a blank before every switch
        if (*p == '/' && o > buf && o[-1] != ' ') *o++ = ' ';
        *o++ = *p;
    }
    *o = 0;
    int n = 0;
    for (char *p = buf; *p && n < cap;) {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        char *s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';') p++;
        if (*p) *p++ = 0;
        if (*s != '/') w[n++] = s;
    }
    return n;
}

static int copy_file(struct dos16 *d, const char *from, const char *to, int append) {
    int in = w16_open_dos(from, 0, 0, 0, 0);
    if (in < 0) return -1;
    int o = append ? w16_open_dos(to, 1, 0, 0, 0) : w16_open_dos(to, 1, 1, 0, 0);
    if (o < 0 && append) o = w16_open_dos(to, 1, 1, 0, 0);
    if (o < 0) { w16_file_close((unsigned)in); out(d, "File creation error\r\n"); return -2; }
    if (append) w16_file_seek((unsigned)o, 0, 2);
    char buf[8192];
    long n;
    while ((n = w16_file_read((unsigned)in, buf, sizeof buf)) > 0) w16_file_write((unsigned)o, buf, (size_t)n);
    w16_file_close((unsigned)in);
    w16_file_close((unsigned)o);
    return 0;
}

static int same_file(const char *a, const char *b) {
    char ha[1024], hb[1024];
    struct stat sa, sb;
    if (host_path(a, ha, sizeof ha, 0) || host_path(b, hb, sizeof hb, 0)) return 0;
    return !stat(ha, &sa) && !stat(hb, &sb) && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

static int is_dir(const char *dos) {
    char host[1024];
    struct stat st;
    return !host_path(dos, host, sizeof host, 0) && !stat(host, &st) && S_ISDIR(st.st_mode);
}

static enum run copy_words(struct dos16 *d, struct dos16_shell *sh, char **w, int n);

// COPY a b, COPY a+b c, COPY *.TXT folder, COPY CON file.
static enum run c_copy(struct dos16 *d, struct dos16_shell *sh, char *a) {
    char *w[8], *store;
    int n = words(a, w, 8, &store);
    enum run r = copy_words(d, sh, w, n);
    free(store);
    return r;
}

static enum run copy_words(struct dos16 *d, struct dos16_shell *sh, char **w, int n) {
    if (!n) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    char *src = w[0], *dst = n > 1 ? w[1] : 0;
    if (!strcasecmp(src, "CON")) {                     // typed lines until Ctrl-Z
        if (!dst) { out(d, "Required parameter missing\r\n"); return R_DONE; }
        int fh = w16_open_dos(dst, 1, 1, 0, 0);
        if (fh < 0) { out(d, "File creation error\r\n"); return R_DONE; }
        sh->copy_fh = fh;
        sh->copy_bytes = 0;
        sh->wait = W_COPY_CON;
        return R_WAIT;
    }
    int copied = 0;
    if (strchr(src, '+')) {                            // concatenation, into dst or the first file
        char target[DOS_PATH];
        snprintf(target, sizeof target, "%s", dst ? dst : src);
        char *plus = strchr(target, '+');
        if (!dst && plus) *plus = 0;
        int first = 1;
        for (char *part = strtok(src, "+"); part; part = strtok(0, "+")) {
            if (!dst && first) { first = 0; copied++; continue; }   // COPY a+b: b appended to a
            int r = copy_file(d, part, target, !first);
            if (r == -1) outf(d, "%s\r\nFile not found - %s\r\n", part, part);
            if (r == 0) copied = 1;
            first = 0;
        }
        outf(d, "%9d file(s) copied\r\n", copied ? 1 : 0);
        return R_DONE;
    }
    struct spec s;
    char **names = 0;
    int k = 0;
    if (spec_of(src, &s) == 0) list_names(&s, 0, &names, &k);
    if (!k) { out(d, "File not found\r\n"); outf(d, "%9d file(s) copied\r\n", 0); return R_DONE; }
    int many = has_wild(src) || is_dir(src), into_dir = !dst || is_dir(dst) || dst[strlen(dst) - 1] == '\\';
    for (int i = 0; i < k; i++) {
        char from[DOS_PATH * 2], to[DOS_PATH * 2];
        join(s.dir, names[i], from, sizeof from);
        if (into_dir) join(dst ? dst : ".", names[i], to, sizeof to);
        else snprintf(to, sizeof to, "%s", dst);
        if (many) { char up[DOS_PATH]; snprintf(up, sizeof up, "%s", names[i]); upcase(up); outf(d, "%s\r\n", up); }
        if (same_file(from, to)) { out(d, "File cannot be copied onto itself\r\n"); continue; }
        if (copy_file(d, from, to, !into_dir && i > 0) == 0) copied++;
    }
    free_list(names, k);
    outf(d, "%9d file(s) copied\r\n", into_dir ? copied : copied ? 1 : 0);
    return R_DONE;
}

static int delete_matching(struct dos16 *d, const char *spec_s) {
    struct spec s;
    char **names = 0;
    int n = 0;
    if (spec_of(spec_s, &s) == 0) list_names(&s, 0, &names, &n);
    for (int i = 0; i < n; i++) {
        char dos[DOS_PATH * 2];
        join(s.dir, names[i], dos, sizeof dos);
        char host[1024];
        if (host_path(dos, host, sizeof host, 0) || w16_dos_writable(dos) || unlink(host))
            outf(d, "Access denied - %s\r\n", names[i]);
    }
    free_list(names, n);
    return n;
}

static enum run c_del(struct dos16 *d, struct dos16_shell *sh, char *a) {
    char *w[4], *store;
    int n = words(a, w, 4, &store);
    char spec_s[DOS_PATH];
    snprintf(spec_s, sizeof spec_s, "%s", n ? w[0] : "");
    free(store);
    if (!n) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    struct spec s;
    if (spec_of(spec_s, &s)) { out(d, "Path not found\r\n"); return R_DONE; }
    if (match(s.pat, "ANY.THING") && match(s.pat, "NOEXT")) {   // every file: asked first, as DOS asked
        out(d, "All files in directory will be deleted!\r\nAre you sure (Y/N)?");
        join(s.dir, s.pat, sh->wait_arg, sizeof sh->wait_arg);
        sh->wait = W_DEL_ALL;
        return R_WAIT;
    }
    if (!delete_matching(d, spec_s)) out(d, "File not found\r\n");
    return R_DONE;
}

// REN: the new name from the old through DOS's template -- ? keeps a character, * the rest.
static void rename_template(const char *old, const char *tmpl, char *outp, size_t cap) {
    char on[DOS_PATH], oe[DOS_PATH] = "", tn[DOS_PATH], te[DOS_PATH] = "";
    snprintf(on, sizeof on, "%s", old);
    snprintf(tn, sizeof tn, "%s", tmpl);
    char *dot = strrchr(on, '.');
    if (dot) { snprintf(oe, sizeof oe, "%s", dot + 1); *dot = 0; }
    dot = strrchr(tn, '.');
    int tdot = dot != 0;
    if (dot) { snprintf(te, sizeof te, "%s", dot + 1); *dot = 0; }
    char rn[DOS_PATH], re[DOS_PATH];
    const char *parts[2][3] = { { on, tn, rn }, { oe, te, re } };
    for (int k = 0; k < 2; k++) {
        const char *o = parts[k][0], *t = parts[k][1];
        char *r = (char *)parts[k][2];
        size_t i = 0, j = 0, on_len = strlen(o);
        for (; t[i] && j < DOS_PATH - 1; i++) {
            if (t[i] == '*') { while (j < on_len && j < DOS_PATH - 1) { r[j] = o[j]; j++; } break; }
            r[j] = t[i] == '?' ? (j < on_len ? o[j] : 0) : t[i];
            if (r[j]) j++;
        }
        r[j] = 0;
    }
    snprintf(outp, cap, "%s%s%s", rn, tdot && re[0] ? "." : "", re);
}

static enum run c_ren(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    char *w[4], *store;
    int nw = words(a, w, 4, &store);
    char from_s[DOS_PATH], tmpl[DOS_PATH];
    snprintf(from_s, sizeof from_s, "%s", nw > 0 ? w[0] : "");
    snprintf(tmpl, sizeof tmpl, "%s", nw > 1 ? w[1] : "");
    free(store);
    if (nw < 2) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    struct spec s;
    char **names = 0;
    int n = 0, done = 0;
    if (spec_of(from_s, &s) == 0) list_names(&s, 0, &names, &n);
    for (int i = 0; i < n; i++) {
        char newname[DOS_PATH], from[DOS_PATH * 2], to[DOS_PATH * 2], hf[1024], ht[1024];
        rename_template(names[i], tmpl, newname, sizeof newname);
        join(s.dir, names[i], from, sizeof from);
        join(s.dir, newname, to, sizeof to);
        struct stat st;
        if (host_path(from, hf, sizeof hf, 0) || host_path(to, ht, sizeof ht, 1) || !stat(ht, &st) || rename(hf, ht))
            continue;
        done++;
    }
    free_list(names, n);
    if (!done) out(d, "Duplicate file name or file not found\r\n");
    return R_DONE;
}

static enum run c_set(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (!*a) {
        uint16_t seg = env_seg(d);
        unsigned n = env_len(d, seg), i = 0;
        char *copy = malloc(n + 1);                    // outf() reaches memory too: its own pointers
        if (!copy) return R_DONE;
        memcpy(copy, gm(d, at(seg, 0), n), n);
        copy[n] = 0;
        const char *p = copy;
        while (i + 1 < n && p[i]) {
            outf(d, "%s\r\n", p + i);
            i += (unsigned)strlen(p + i) + 1;
        }
        free(copy);
        return R_DONE;
    }
    char *eq = strchr(a, '=');
    if (!eq) { out(d, "Syntax error\r\n"); return R_DONE; }
    *eq = 0;
    trim_end(a);
    upcase(a);
    if (env_set(d, a, eq + 1)) out(d, "Out of environment space\r\n");
    return R_DONE;
}

static enum run c_path(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (*a == '=') a = skip_blanks(a + 1);
    if (!*a) {
        const char *p = env_get(d, "PATH");
        if (p && *p) outf(d, "PATH=%s\r\n", p);
        else out(d, "No Path\r\n");
        return R_DONE;
    }
    upcase(a);
    if (env_set(d, "PATH", !strcmp(a, ";") ? "" : a)) out(d, "Out of environment space\r\n");
    return R_DONE;
}

static enum run c_prompt(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (*a == '=') a = skip_blanks(a + 1);
    if (env_set(d, "PROMPT", a)) out(d, "Out of environment space\r\n");
    return R_DONE;
}

static enum run c_vol(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char k = a[0] && a[1] == ':' ? (char)toupper((unsigned char)a[0]) : w16_dos_cwd()[0];
    char label[64];
    if (!w16_dos_root(k)) { out(d, "Invalid drive specification\r\n"); return R_DONE; }
    char spec[3] = { k, ':', 0 };
    if (not_ready(d, spec)) return R_DONE;
    if (w16_dos_label(k, label, sizeof label)) outf(d, "\r\n Volume in drive %c is %s\r\n", k, label);
    else outf(d, "\r\n Volume in drive %c has no label\r\n", k);
    return R_DONE;
}

static enum run c_exit(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)d; (void)a;
    return sh->permanent ? R_DONE : R_ENDED;
}

static enum run c_break(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (!strcasecmp(a, "ON")) d->break_check = 1;
    else if (!strcasecmp(a, "OFF")) d->break_check = 0;
    else if (*a) out(d, "Must specify ON or OFF\r\n");
    else outf(d, "BREAK is %s\r\n", d->break_check ? "on" : "off");
    return R_DONE;
}

static enum run c_verify(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (*a && strcasecmp(a, "ON") && strcasecmp(a, "OFF")) out(d, "Must specify ON or OFF\r\n");
    else if (!*a) out(d, "VERIFY is off\r\n");
    return R_DONE;
}

static enum run c_chcp(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (*a && atoi(a) != 437) out(d, "Invalid code page\r\n");
    else if (!*a) out(d, "Active code page: 437\r\n");
    return R_DONE;
}

static enum run c_ctty(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    if (strcasecmp(a, "CON")) out(d, "Invalid device\r\n");
    return R_DONE;
}

static enum run c_truename(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)sh;
    a = skip_blanks(a);
    char full[DOS_PATH];
    if (w16_dos_truename(*a ? a : ".", full, sizeof full)) { out(d, "Path not found\r\n"); return R_DONE; }
    outf(d, "%s\r\n", full);
    return R_DONE;
}

static enum run c_date(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    if (*a) {
        int m, dd, y;
        if (sscanf(a, "%d%*[-/.]%d%*[-/.]%d", &m, &dd, &y) != 3 || !clock_set(d, 1, (uint16_t)(y < 80 ? 2000 + y : y < 100 ? 1900 + y : y),
                                                                       (uint16_t)(m << 8 | dd)))
            out(d, "Invalid date\r\n");
        return R_DONE;
    }
    int y, m, dd, wd;
    date_now(d, &y, &m, &dd, &wd);
    outf(d, "Current date is %s %02d-%02d-%04d\r\n", g_days[wd % 7], m, dd, y);
    out(d, "Enter new date (mm-dd-yy): ");
    sh->wait = W_DATE;
    return R_WAIT;
}

static enum run c_time(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    if (*a) {
        int h, mi = 0, s = 0;
        char ap = 0;
        int got = sscanf(a, "%d:%d:%d%c", &h, &mi, &s, &ap);
        if (got < 1) got = 0;
        else if (got < 4) sscanf(a, "%*[0-9:.]%c", &ap);
        ap = (char)toupper((unsigned char)ap);
        if (ap == 'P' && h < 12) h += 12;
        if (ap == 'A' && h == 12) h = 0;
        if (!got || !clock_set(d, 0, (uint16_t)(h << 8 | mi), (uint16_t)(s << 8))) out(d, "Invalid time\r\n");
        return R_DONE;
    }
    int h, mi, s;
    time_now(d, &h, &mi, &s);
    outf(d, "Current time is %2d:%02d:%02d.00%c\r\n", (h + 11) % 12 + 1, mi, s, h < 12 ? 'a' : 'p');
    out(d, "Enter new time: ");
    sh->wait = W_TIME;
    return R_WAIT;
}

static enum run c_shift(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)d; (void)a;
    if (sh->bat) sh->bat->shift++;
    return R_DONE;
}

static enum run c_goto(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    if (!sh->bat) return R_DONE;
    if (go_to(sh->bat, a)) {
        out(d, "Label not found\r\n");
        end_batch(sh);
    }
    return R_DONE;
}

static enum run c_call(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    char word[DOS_PATH], full[DOS_PATH * 2];
    size_t n = 0;
    while (a[n] && a[n] != ' ' && a[n] != '\t' && a[n] != '/' && n < sizeof word - 1) { word[n] = a[n]; n++; }
    word[n] = 0;
    if (!n) return R_DONE;
    if (find_program(d, word, full, sizeof full) == 3) {
        start_batch(d, sh, full, word, a + n, 1);
        return R_DONE;
    }
    return run_command(d, sh, a);
}

// IF EXIST's test: a find-first with hidden and system, as TBATCH2.ASM's -- so a folder is not found,
// but a device is in every folder there is (IF EXIST C:\\DOS\\NUL, the folder test of DOS's day).
static int exists(const char *name) {
    struct spec s;
    struct stat st;
    const char *last = w16_dos_split(name, s.dir, sizeof s.dir);
    if (!*last || host_path(s.dir, s.host, sizeof s.host, 0) || stat(s.host, &st) || !S_ISDIR(st.st_mode)) return 0;
    if (!strpbrk(last, "?*") && w16_dos_device(last)) return 1;
    snprintf(s.pat, sizeof s.pat, "%s", last);
    char **names = 0;
    int k = 0;
    list_names(&s, 0, &names, &k);
    free_list(names, k);
    return k > 0;
}

// IF [NOT] ERRORLEVEL n | EXIST file | a==b, then the command.
// IF's words, TBATCH2.ASM's IFTAB: without case, then a delimiter.
static int if_word(const char *a, const char *w) {
    size_t n = strlen(w);
    return !strncasecmp(a, w, n) && cmd_delim(a[n]);
}

static enum run c_if(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_delims(a);
    int not = 0, cond;
    while (if_word(a, "NOT")) { not = !not; a = skip_delims(a + 3); }   // NOT NOT is no NOT
    if (if_word(a, "ERRORLEVEL")) {
        // IFERLEV: the number a byte, each character's value less '0' added to ten times it -- so 256 is
        // 0 and true always -- and true when the last code is that or more. The line may not end there.
        a = skip_delims(a + 10);
        uint8_t n = 0;
        while (*a && !cmd_delim(*a)) n = (uint8_t)(n * 10 + (uint8_t)(*a++ - '0'));
        if (!*a) { out(d, "Syntax error\r\n"); return R_DONE; }
        cond = (sh->errorlevel & 0xFF) >= n;
    } else if (if_word(a, "EXIST")) {
        a = skip_delims(a + 5);
        char name[DOS_PATH];
        size_t n = 0;
        while (a[n] && !cmd_delim(a[n]) && n < sizeof name - 1) { name[n] = a[n]; n++; }
        name[n] = 0;
        a += n;
        cond = exists(name);
    } else {
        // a==b: the first string to a delimiter, then anything up to "==", then the second, its case kept.
        size_t ln = 0, rn = 0;
        while (a[ln] && !cmd_delim(a[ln])) ln++;
        char *e = a + ln;
        while (*e && *e != '=') e++;
        char *r = *e && e[1] == '=' ? skip_delims(e + 2) : 0;
        if (!r || !*r) { out(d, "Syntax error\r\n"); return R_DONE; }
        while (r[rn] && !cmd_delim(r[rn])) rn++;
        cond = ln == rn && !strncmp(a, r, ln);
        a = r + rn;
    }
    if (cond == not) return R_DONE;
    a = skip_delims(a);
    return *a ? run_command(d, sh, a) : R_DONE;
}

// FOR %V IN (set) DO command: the set's words, each wildcard one the files it matches.
static enum run c_for(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    if (sh->fo.on) { out(d, "FOR cannot be nested\r\n"); return R_DONE; }
    if (a[0] != '%' || !a[1] || a[1] == '%') { out(d, "Syntax error\r\n"); return R_DONE; }
    char var = a[1];
    a = skip_blanks(a + 2);
    char *open = strchr(a, '('), *close = open ? strchr(open, ')') : 0;
    if (strncasecmp(a, "IN", 2) || !open || !close) { out(d, "Syntax error\r\n"); return R_DONE; }
    char *rest = skip_blanks(close + 1);
    if (strncasecmp(rest, "DO", 2) || (rest[2] != ' ' && rest[2] != '\t')) { out(d, "Syntax error\r\n"); return R_DONE; }
    rest = skip_blanks(rest + 2);
    *close = 0;
    for (char *p = open + 1; *p;) {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        char *s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';') p++;
        char item[DOS_PATH];
        snprintf(item, sizeof item, "%.*s", (int)(p - s), s);
        if (!has_wild(item)) { push(&sh->fo.items, &sh->fo.n, item); continue; }
        struct spec sp;
        char **names = 0;
        int k = 0;
        if (spec_of(item, &sp) == 0) list_names(&sp, 0, &names, &k);
        const char *cut = strrchr(item, '\\');
        int prefix = cut ? (int)(cut - item) + 1 : item[0] && item[1] == ':' ? 2 : 0;
        for (int i = 0; i < k; i++) {
            char full[DOS_PATH * 2];
            snprintf(full, sizeof full, "%.*s%s", prefix, item, names[i]);
            upcase(full);
            push(&sh->fo.items, &sh->fo.n, full);
        }
        free_list(names, k);
    }
    if (!sh->fo.n) { free(sh->fo.items); sh->fo.items = 0; return R_DONE; }
    sh->fo.cmd = strdup(rest);
    sh->fo.var = var;
    sh->fo.i = 0;
    sh->fo.on = sh->fo.cmd != 0;
    return R_DONE;
}

static enum run c_loadhigh(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    while (*a == '/') {                                // LH's /L:... and /S: nothing to place
        while (*a && *a != ' ' && *a != '\t') a++;
        a = skip_blanks(a);
    }
    return *a ? run_command(d, sh, a) : R_DONE;
}

// A device driver's INIT prepared for the stub (DEVINIT_ENTRY): `line` is what follows DEVICE=, the
// driver's name and its arguments, handed to INIT as DOS did (a CR LF after it). R_DONE when it could
// not load, said as MS-DOS's SYSINIT said it.
static enum run start_device(struct dos16 *d, struct dos16_shell *sh, const char *line) {
    struct cpu16 *c = &d->cpu;
    line = skip_blanks((char *)line);
    char name[DOS_PATH];
    size_t n = 0;
    while (line[n] && line[n] != ' ' && line[n] != '\t' && line[n] != '/' && n < sizeof name - 1) {
        name[n] = line[n];
        n++;
    }
    name[n] = 0;
    if (!n) return R_DONE;
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\r' || line[len - 1] == '\n')) len--;
    if (len > 124) len = 124;                          // SH_TAIL's room, with CR LF and a NUL
    uint8_t *t = gm(d, at(sh->psp, SH_TAIL), (uint32_t)len + 3);
    memcpy(t, line, len);
    memcpy(t + len, "\r\n", 3);
    uint16_t seg, strat, intr;
    const char *why;
    if (dos16_device_load(d, name, sh->psp, SH_REQ, sh->psp, SH_TAIL, &seg, &strat, &intr, &why) < 0) {
        outf(d, "Bad or missing %s\r\n", name);
        return R_DONE;
    }
    wr16(d, at(sh->psp, SH_STRAT), strat);
    wr16(d, at(sh->psp, SH_STRAT + 2), seg);
    wr16(d, at(sh->psp, SH_INTR), intr);
    wr16(d, at(sh->psp, SH_INTR + 2), seg);
    c->sreg[S_ES] = sh->psp;
    c->r[R_BX].w = SH_REQ;
    return R_DEVINIT;
}

// DEVLOAD driver [args]: a device driver loaded at the prompt, as CONFIG.SYS's DEVICE= would at the
// start (FreeDOS's DEVLOAD); it stays until the window's machine starts again.
static enum run c_devload(struct dos16 *d, struct dos16_shell *sh, char *a) {
    a = skip_blanks(a);
    if (!*a) { out(d, "Required parameter missing\r\n"); return R_DONE; }
    if (sh->in2e) { out(d, "DEVLOAD cannot run from INT 2Eh\r\n"); return R_DONE; }
    enum run r = start_device(d, sh, a);
    sh->dev_stage = r == R_DEVINIT;
    return r;
}

// The driver's INIT came back (BOP 06): kept, or its memory given back.
static int after_device(struct dos16 *d, struct dos16_shell *sh) {
    const char *why;
    (void)dos16_device_done(d, &why);                  // a driver that refused said why itself
    if (sh->dev_stage) {
        sh->dev_stage = 0;
        if (sh->nstages) finish_stage(d, sh);
    }
    return 0;
}

// A CONFIG.SYS line's driver, its folder aside, is `name` (case ignored).
static int driver_is(const char *line, const char *name) {
    size_t n = 0;
    while (line[n] && line[n] != ' ' && line[n] != '\t' && line[n] != '/') n++;
    const char *b = line;
    for (size_t i = 0; i < n; i++) if (line[i] == '\\' || line[i] == ':') b = line + i + 1;
    size_t k = strlen(name);
    return (size_t)(line + n - b) == k && !strncasecmp(b, name, k);
}

// The first shell's CONFIG.SYS, on C:'s root: its DEVICE= (and DEVICEHIGH=, loaded low: there are no
// upper memory blocks to place it in) lines, kept to load before anything else runs. MS-DOS 6's
// menus: the lines outside any block, [common]'s, and the default choice's block (MENUDEFAULT=, else
// the first MENUITEM=). The rest of it -- FILES=, BUFFERS=, DOS= -- is the machine's own, and so are
// HIMEM.SYS, and EMM386.EXE while the program's memory manager is our EMM386 (a CONFIG.SYS copied
// from a real DOS names both).
static void read_config(struct dos16 *d, struct dos16_shell *sh) {
    char host[1024], full[DOS_PATH * 2];
    if (w16_dos_path("C:\\CONFIG.SYS", host, sizeof host, 0, full, sizeof full)) return;
    FILE *f = fopen(host, "rb");
    if (!f) return;
    char **lines = 0, line[256], pick[64] = "";
    int n = 0, in_menu = 0;
    while (fgets(line, sizeof line, f)) {
        size_t k = strlen(line);
        while (k && (line[k - 1] == '\r' || line[k - 1] == '\n' || line[k - 1] == ' ')) line[--k] = 0;
        char *p = skip_blanks(line);
        if (*p == '[') in_menu = !strncasecmp(p, "[MENU]", 6);
        int dflt = !strncasecmp(p, "MENUDEFAULT", 11), item = !strncasecmp(p, "MENUITEM", 8);
        if (in_menu && (dflt || (item && !pick[0]))) {
            char *v = strchr(p, '=');
            if (v) {
                v = skip_blanks(v + 1);
                size_t m = strcspn(v, ", \t");
                snprintf(pick, sizeof pick, "%.*s", (int)(m < sizeof pick ? m : sizeof pick - 1), v);
            }
        }
        push(&lines, &n, p);
    }
    fclose(f);
    int take = 1;                                      // before any block: every configuration's
    for (int i = 0; i < n; i++) {
        char *p = lines[i];
        if (*p == '[') {
            char *e = strchr(p, ']');
            size_t m = e ? (size_t)(e - p - 1) : 0;
            take = (m == 6 && !strncasecmp(p + 1, "COMMON", 6)) ||
                   (pick[0] && m == strlen(pick) && !strncasecmp(p + 1, pick, m));
            continue;
        }
        size_t k = !strncasecmp(p, "DEVICEHIGH", 10) ? 10 : !strncasecmp(p, "DEVICE", 6) ? 6 : 0;
        if (!take || !k) continue;
        p = skip_blanks(p + k);
        if (k == 10)                                   // DEVICEHIGH's /L:..., /S and DOS 5's SIZE=, before the =
            while (*p == '/' || !strncasecmp(p, "SIZE=", 5)) {
                if (*p != '/') p += 5;
                while (*p && *p != ' ' && *p != '\t' && *p != '=') p++;
                p = skip_blanks(p);
            }
        if (*p != '=') continue;
        p = skip_blanks(p + 1);
        if (!*p || driver_is(p, "HIMEM.SYS")) continue;   // the machine's XMS is built in
        if (driver_is(p, "EMM386.EXE") && (d->ems || d->cpu.v86)) {
            outf(d, "EMM386.EXE skipped: choose the HIMEM memory manager for it\r\n");
            continue;
        }
        push(&sh->devices, &sh->ndevices, p);
    }
    free_list(lines, n);
}

static enum run c_help(struct dos16 *d, struct dos16_shell *sh, char *a);

static const struct { const char *name; builtin_fn fn; const char *what; } g_builtins[] = {
    { "BREAK", c_break, "Shows or sets the Ctrl+C check" },
    { "CALL", c_call, "Runs a batch file from another, then goes on" },
    { "CD", c_cd, "Shows or changes the current folder (also CHDIR)" },
    { "CHCP", c_chcp, "Shows the code page: 437" },
    { "CHDIR", c_cd, 0 },
    { "CLS", c_cls, "Clears the screen" },
    { "COPY", c_copy, "Copies files: COPY A B, COPY A+B C, COPY CON FILE" },
    { "CTTY", c_ctty, 0 },
    { "DATE", c_date, "Shows or sets the date" },
    { "DEL", c_del, "Deletes files (also ERASE)" },
    { "DEVLOAD", c_devload, "Loads a device driver, as CONFIG.SYS's DEVICE= does" },
    { "DIR", c_dir, "Lists files: /W wide, /B bare, /P pages, /S below, /O order, /A attrs" },
    { "ECHO", c_echo, "Shows a message, or turns command echo ON or OFF" },
    { "ERASE", c_del, 0 },
    { "EXIT", c_exit, "Ends this command interpreter" },
    { "FOR", c_for, "Runs a command for each of a set: FOR %V IN (*.TXT) DO TYPE %V" },
    { "GOTO", c_goto, "Jumps to a :label in a batch file" },
    { "HELP", c_help, "Lists these commands" },
    { "IF", c_if, "IF [NOT] ERRORLEVEL n, EXIST file or a==b, then a command" },
    { "KEYB", c_keyb, "Shows or sets the keyboard layout: KEYB FI, KEYB SU, KEYB US" },
    { "LH", c_loadhigh, 0 },
    { "LOADFIX", c_loadhigh, 0 },
    { "LOADHIGH", c_loadhigh, 0 },
    { "MD", c_md, "Makes a folder (also MKDIR)" },
    { "MKDIR", c_md, 0 },
    { "MOUNT", c_mount, "Makes a SaunaOS folder a drive: MOUNT X FOLDER, MOUNT -U X, MOUNT" },
    { "PATH", c_path, "Shows or sets where programs are looked for" },
    { "PAUSE", c_pause, "Waits for a key" },
    { "PROMPT", c_prompt, "Sets the prompt: $P folder, $G >, $D date, $T time" },
    { "RD", c_rd, "Removes an empty folder (also RMDIR)" },
    { "REM", c_rem, "A remark in a batch file" },
    { "REN", c_ren, "Renames files (also RENAME)" },
    { "RENAME", c_ren, 0 },
    { "RMDIR", c_rd, 0 },
    { "SET", c_set, "Shows or sets environment variables" },
    { "SHIFT", c_shift, "Moves a batch file's %1..%9 down by one" },
    { "TIME", c_time, "Shows or sets the time" },
    { "TRUENAME", c_truename, "Shows a name's full path" },
    { "TYPE", c_type, "Shows a text file" },
    { "VER", c_ver, "Shows the DOS version" },
    { "VERIFY", c_verify, 0 },
    { "VOL", c_vol, "Shows a drive's label" },
};

// HELP: a line for each command, paged as DIR /P pages when it goes to the screen (it is longer than
// one); straight out into a file or a pipe.
static enum run c_help(struct dos16 *d, struct dos16_shell *sh, char *a) {
    (void)a;
    struct dir_out o = { d, 0, 0, 0, dos16_handle_is_con(d, 1) };
    for (size_t i = 0; i < sizeof g_builtins / sizeof g_builtins[0]; i++)
        if (g_builtins[i].what) dir_put(&o, "%-9s%s\r\n", g_builtins[i].name, g_builtins[i].what);
    dir_put(&o, "Any other name runs a program (.COM, .EXE or .BAT), here or on the PATH.\r\n");
    if (!o.keep) { free(o.buf); return R_DONE; }
    sh->more = o.buf;
    sh->more_len = o.len;
    sh->more_pos = 0;
    sh->more_dir[0] = 0;
    return more_page(d, sh);
}

// One command, redirections already applied: a built-in, X: (a drive), or a program.
static enum run run_command(struct dos16 *d, struct dos16_shell *sh, char *line) {
    char *p = skip_blanks(line);
    while (*p == '@') p = skip_blanks(p + 1);
    if (!*p || *p == ':') return R_DONE;               // a label is no command
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && (!p[2] || p[2] == ' ' || p[2] == '\t')) {
        change_drive(d, p[0]);
        return R_DONE;
    }
    size_t n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '\t' && p[n] != '/' && p[n] != '=' && p[n] != ',' && p[n] != ';' && p[n] != '+')
        n++;
    char word[DOS_PATH];
    snprintf(word, sizeof word, "%.*s", (int)n, p);
    // A built-in by its whole word, or with "." or "\" glued on (ECHO., CD.., CD\).
    for (size_t i = 0; i < sizeof g_builtins / sizeof g_builtins[0]; i++) {
        size_t k = strlen(g_builtins[i].name);
        if (strncasecmp(word, g_builtins[i].name, k)) continue;
        if (word[k] && !((word[k] == '.' || word[k] == '\\') &&
                         (g_builtins[i].fn == c_echo || g_builtins[i].fn == c_cd || g_builtins[i].fn == c_md ||
                          g_builtins[i].fn == c_rd || g_builtins[i].fn == c_dir)))
            continue;
        char *args = p + k;
        if (*args == ' ' || *args == '\t') args++;     // the one separator COMMAND.COM swallowed
        return g_builtins[i].fn(d, sh, args);
    }
    char full[DOS_PATH * 2];
    int kind = find_program(d, word, full, sizeof full);
    if (!kind) { out(d, "Bad command or file name\r\n"); return R_DONE; }
    if (kind == 3) {
        start_batch(d, sh, full, word, p + n, 0);
        return R_DONE;
    }
    return prepare_exec(d, full, p + n);
}

// --- the line: echo, pipes, redirection ---------------------------------------------

// The pipeline's stage now: its redirections -- the pipe files first, then the command's own -- and
// the command run.
static enum run run_stage(struct dos16 *d, struct dos16_shell *sh) {
    char *cmd = strdup(sh->stages[sh->stage]);
    if (!cmd) return R_DONE;
    char in[DOS_PATH], to[DOS_PATH];
    int append;
    take_redirections(cmd, in, to, &append);
    if (sh->stage + 1 < sh->nstages) pipe_name(d, sh->pipe_out);
    const char *rin = in[0] ? in : sh->pipe_in[0] ? sh->pipe_in : 0;
    const char *rout = to[0] ? to : sh->pipe_out[0] ? sh->pipe_out : 0;
    int e = 0;
    if (rin && (e = dos16_redirect(d, 0, rin, 0, &sh->saved[0])) == 0) sh->redirected[0] = 1;
    if (!e && rout && (e = dos16_redirect(d, 1, rout, to[0] && append ? 2 : 1, &sh->saved[1])) == 0)
        sh->redirected[1] = 1;
    enum run r = R_DONE;
    if (e) out(d, e == 2 || e == 3 ? "File not found\r\n" : "File creation error\r\n");
    else r = run_command(d, sh, cmd);
    free(cmd);
    if (r == R_DONE) finish_stage(d, sh);
    return r;
}

// A line to run: its pipeline split at |, echoed first when a batch runs with ECHO ON.
static void start_line(struct dos16 *d, struct dos16_shell *sh, char *line, int from_batch) {
    char *p = skip_blanks(line);
    if (from_batch && sh->echo && *p != '@' && *p != ':' && *p) {
        con(d, "\r\n");
        show_prompt(d);
        con(d, p);
        con(d, "\r\n");
    }
    if (!*p || *p == ':') return;
    for (char *s = p;;) {
        char *bar = strchr(s, '|');
        if (bar) *bar = 0;
        push(&sh->stages, &sh->nstages, s);
        if (!bar) break;
        s = bar + 1;
    }
    sh->stage = 0;
    sh->pipe_in[0] = sh->pipe_out[0] = 0;
    sh->gap = 1;
}

// The shell's end, with its last program's errorlevel: the parent resumes, or the machine stops.
static int end_shell(struct dos16 *d, struct dos16_shell *sh) {
    undo_redirections(d, sh);
    dos16_terminate(d, (uint8_t)sh->errorlevel, DOS16_END_NORMAL);   // frees sh (command16_ended)
    return 0;
}

static int answer_yes(int ch) { return ch == 'y' || ch == 'Y'; }

// A command waiting at the console: a key (PAUSE, a question) or a line (COPY CON, DATE, TIME).
static int waiting(struct dos16 *d, struct dos16_shell *sh) {
    if (sh->wait == W_MORE) {                          // DIR /P or HELP between pages
        int ch = dos16_read_key(d);
        if (ch == -1) return 0;
        sh->wait = W_NONE;
        if (ch == -2) {
            con(d, "^C\r\n");
            free(sh->more);
            sh->more = 0;
        } else {
            if (sh->more_dir[0]) outf(d, "\r\n(continuing %s)\r\n", sh->more_dir);
            else out(d, "\r\n");
            if (more_page(d, sh) == R_WAIT) return 0;
        }
        if (sh->nstages) finish_stage(d, sh);
        return 0;
    }
    if (sh->wait == W_PAUSE || sh->wait == W_STOP_BATCH || sh->wait == W_DEL_ALL) {
        int ch = dos16_read_key(d);
        if (ch == -1) return 0;
        enum wait w = sh->wait;
        if (w == W_PAUSE) {
            con(d, "\r\n");
            sh->wait = W_NONE;
            if (ch == -2 && sh->bat) {
                con(d, "^C\r\nTerminate batch job (Y/N)? ");
                sh->wait = W_STOP_BATCH;
                return 0;
            }
        } else {
            if (ch != 'y' && ch != 'Y' && ch != 'n' && ch != 'N') return 0;   // asked until Y or N
            char echo[4] = { (char)toupper(ch), '\r', '\n', 0 };
            con(d, echo);
            sh->wait = W_NONE;
            if (w == W_STOP_BATCH && answer_yes(ch)) end_all_batches(sh);
            if (w == W_DEL_ALL && answer_yes(ch) && !delete_matching(d, sh->wait_arg)) out(d, "File not found\r\n");
        }
        if (sh->nstages) finish_stage(d, sh);
        return 0;
    }
    int r = dos16_read_line(d, LINE_MAX, 0);
    if (r == 0) return 0;
    char line[LINE_MAX + 1];
    memcpy(line, d->line, r > 0 ? d->line_len : 0);
    line[r > 0 ? d->line_len : 0] = 0;
    if (sh->wait == W_COPY_CON) {
        char *z = memchr(line, 0x1A, strlen(line));
        if (z) *z = 0;
        if (r > 0) {
            size_t n = strlen(line);
            w16_file_write((unsigned)sh->copy_fh, line, n);
            sh->copy_bytes += (long)n;
            if (!z) { w16_file_write((unsigned)sh->copy_fh, "\r\n", 2); sh->copy_bytes += 2; }
        }
        if (r > 0 && !z) return 0;                     // the next line
        w16_file_close((unsigned)sh->copy_fh);
        outf(d, "%9d file(s) copied\r\n", r > 0 ? 1 : 0);
    } else if (r > 0 && line[0]) {
        enum run again = sh->wait == W_DATE ? c_date(d, sh, line) : c_time(d, sh, line);
        (void)again;
    }
    sh->wait = W_NONE;
    if (sh->nstages) finish_stage(d, sh);
    return 0;
}

// --- the shell's steps -----------------------------------------------------------------

static int start(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t psp = d->psp;
    struct dos16_shell *sh = calloc(1, sizeof *sh);
    if (!sh) { cpu16_set_fault(c, FAULT_API, "no memory for the shell"); return -1; }
    sh->psp = psp;
    sh->echo = 1;
    sh->next = d->shells;
    d->shells = sh;
    dos16_mem_resize(d, psp, SH_PARAS);                // the rest of memory is the programs'
    c->r[R_SP].w = SH_SP;
    // The tail: /C or /K and a command, /P (permanent), /E:n (the environment's size).
    uint8_t len = dos16_rd8(d, at(psp, 0x80));
    char tail[128];
    memcpy(tail, gm(d, at(psp, 0x81), 126), len > 126 ? 126 : len);
    tail[len > 126 ? 126 : len] = 0;
    unsigned room = 0;
    for (char *p = tail; *p;) {
        p = skip_blanks(p);
        if (*p != '/') { while (*p && *p != ' ' && *p != '\t') p++; continue; }
        char k = (char)toupper((unsigned char)p[1]);
        if (k == 'C' || k == 'K') {
            sh->once = k == 'C';
            sh->cmd = strdup(skip_blanks(p + 2));
            break;
        }
        if (k == 'P') sh->permanent = 1;
        if (k == 'E' && p[2] == ':') room = (unsigned)atoi(p + 3);
        p += 2;
        while (*p && *p != ' ' && *p != '\t' && *p != '/') p++;
    }
    uint16_t parent = rd16(d, at(psp, 0x16));
    if (parent == psp) {                               // the first shell: INT 2Eh is its, CONFIG.SYS too
        sh->root = 1;
        read_config(d, sh);
        wr16(d, 0x2E * 4, INT2E_ENTRY);
        wr16(d, 0x2E * 4 + 2, psp);
    }
    if (parent == psp && d->boot_path) {               // the first shell, started for a program
        sh->boot_path = d->boot_path;
        sh->boot_tail = d->boot_tail;
        d->boot_path = d->boot_tail = 0;
        sh->once = 1;
    } else if (parent == psp && d->boot_line && !sh->cmd) {   // a prompt's first line
        sh->cmd = d->boot_line;
        d->boot_line = 0;
        sh->cmd_typed = 1;
    }
    // Room for SET: an environment smaller than asked for is copied into a bigger block.
    if (room < 160) room = ENV_ROOM;
    if (room > 32768) room = 32768;
    uint16_t env = rd16(d, at(psp, 0x2C));
    unsigned have = env_room(d, env);
    if (have && have < room) {
        uint16_t seg = dos16_mem_alloc(d, (uint16_t)((room + 15) / 16));
        if (seg) {
            uint8_t *old = malloc(have);
            if (old) {
                memcpy(old, gm(d, at(env, 0), have), have);
                uint8_t *to = gm(d, at(seg, 0), (room + 15) / 16 * 16);
                memset(to, 0, (room + 15) / 16 * 16);
                memcpy(to, old, have);
                free(old);
            }
            wr16(d, at(psp, 0x2C), seg);
            dos16_mem_free(d, env);
        }
    }
    if (!sh->once && (!sh->cmd || sh->cmd_typed)) {
        con(d, "SaunaOS DOS, MS-DOS 6.22 compatible\r\n");
        con(d, parent == psp ? "Type HELP for the commands, EXIT to close this window.\r\n\r\n"
                             : "Type HELP for the commands, EXIT to return to the program.\r\n\r\n");
    }
    return 0;
}

// The next line to run: FOR's next, the batch's next, /C's, or one typed at the prompt. NULL when
// there is none yet -- waiting, or the shell ended (*ended).
static char *next_line(struct dos16 *d, struct dos16_shell *sh, int *from_batch, int *ended) {
    *from_batch = 0;
    *ended = 0;
    if (sh->fo.on) {
        if (sh->fo.i >= sh->fo.n) {
            free_list(sh->fo.items, sh->fo.n);
            free(sh->fo.cmd);
            memset(&sh->fo, 0, sizeof sh->fo);
        } else {
            const char *item = sh->fo.items[sh->fo.i++], *t = sh->fo.cmd;
            size_t cap = strlen(t) * (strlen(item) + 1) + 1, n = 0;
            char *line = malloc(cap);
            if (!line) return 0;
            for (; *t; t++) {
                if (t[0] == '%' && t[1] == sh->fo.var) {
                    memcpy(line + n, item, strlen(item));
                    n += strlen(item);
                    t++;
                } else {
                    line[n++] = *t;
                }
            }
            line[n] = 0;
            *from_batch = sh->bat != 0;
            return line;
        }
    }
    while (sh->bat) {
        char *raw = batch_line(sh->bat);
        if (!raw) { end_batch(sh); continue; }
        char *line = expand(d, sh->bat, raw);
        free(raw);
        *from_batch = 1;
        return line;
    }
    if (sh->cmd && !sh->cmd_typed) {
        char *line = sh->cmd;
        sh->cmd = 0;
        return line;
    }
    if (sh->once) { *ended = 1; return 0; }
    if (!sh->prompted) {
        if (sh->gap) con(d, "\r\n");
        sh->gap = 0;
        prompt_text(d, sh->prompt);
        con(d, sh->prompt);
        sh->prompted = 1;
    }
    if (sh->cmd) {                                     // the prompt's first line, as if typed
        char *line = sh->cmd;
        sh->cmd = 0;
        sh->cmd_typed = 0;
        sh->prompted = 0;
        con(d, line);
        con(d, "\r\n");
        dos16_hist_add(d, line, strlen(line));
        return line;
    }
    int r = dos16_read_line(d, LINE_MAX, sh->prompt);
    if (r == 0) return 0;
    sh->prompted = 0;
    if (r < 0) return 0;                               // Ctrl-C: a new prompt
    char *line = malloc(d->line_len + 1);
    if (!line) return 0;
    memcpy(line, d->line, d->line_len);
    line[d->line_len] = 0;
    return line;
}

static struct dos16_shell *root_shell(struct dos16 *d) {
    for (struct dos16_shell *s = d->shells; s; s = s->next)
        if (s->root) return s;
    return 0;
}

static void free_shell(struct dos16_shell *sh);

// INT 2Eh: DS:SI's line (a count, then the text to its CR) run by a shell of its own whose block is
// the first shell's -- its environment the master one, as DOS's permanent COMMAND.COM ran it.
static int begin_2e(struct dos16 *d, struct dos16_shell *root) {
    struct cpu16 *c = &d->cpu;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_SI].w, 1, 0);
    if (!p) return -1;
    unsigned n = p[0];
    uint8_t *t = n ? cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_SI].w + 1), n, 0) : 0;
    if (n && !t) return -1;
    struct dos16_shell *x = calloc(1, sizeof *x);
    char *line = malloc(n + 1);
    if (!x || !line) {
        free(x);
        free(line);
        cpu16_set_fault(c, FAULT_API, "no memory for INT 2Eh's line");
        return -1;
    }
    unsigned k = 0;
    while (k < n && t[k] != 0x0D) { line[k] = (char)t[k]; k++; }
    line[k] = 0;
    x->psp = root->psp;
    x->echo = 1;
    x->once = 1;
    x->in2e = 1;
    x->cmd = line;
    x->next = root->line2e;
    root->line2e = x;
    return 0;
}

// INT 2Eh's line done: its redirections undone, its shell gone, the stub's IRET next.
static int end_2e(struct dos16 *d, struct dos16_shell *sh) {
    undo_redirections(d, sh);
    struct dos16_shell *root = root_shell(d);
    if (root && root->line2e == sh) root->line2e = sh->next;
    free_shell(sh);
    d->cpu.r[R_AX].w = DONE;
    return 0;
}

static int step(struct dos16 *d, struct dos16_shell *sh) {
    struct cpu16 *c = &d->cpu;
    c->r[R_AX].w = NEXT;
    if (sh->wait) return waiting(d, sh);
    enum run r = R_DONE;
    if (sh->idevice < sh->ndevices) {                  // CONFIG.SYS's drivers, before anything runs
        if (start_device(d, sh, sh->devices[sh->idevice++]) == R_DEVINIT) c->ip = DEVINIT_ENTRY;
        return 0;
    }
    if (sh->boot_path) {                               // the first shell's program, run as /C would
        char *path = sh->boot_path, *tail = sh->boot_tail;
        sh->boot_path = sh->boot_tail = 0;
        size_t n = strlen(path);
        push(&sh->stages, &sh->nstages, "");           // one stage, so its end is finish_stage()'s
        sh->stage = 0;
        if (n > 4 && !strcasecmp(path + n - 4, ".BAT")) {
            start_batch(d, sh, path, path, tail, 0);
            finish_stage(d, sh);
        } else {
            char t[130];
            snprintf(t, sizeof t, "%s%s", tail[0] ? " " : "", tail);
            r = prepare_exec(d, path, t);
            if (r == R_DONE) {                         // its name too long for DOS
                snprintf(d->stop, sizeof d->stop, "the program's DOS path is longer than DOS's 127 characters");
                d->state = DOS16_STOPPED;
                c->exited = 1;
            }
            sh->booting = r == R_EXEC;
        }
        free(path);
        free(tail);
    } else if (sh->stage < sh->nstages) {
        r = run_stage(d, sh);
    } else {
        int from_batch, ended;
        char *line = next_line(d, sh, &from_batch, &ended);
        if (ended) return sh->in2e ? end_2e(d, sh) : end_shell(d, sh);
        if (!line) return 0;
        start_line(d, sh, line, from_batch);
        free(line);
        if (sh->nstages) r = run_stage(d, sh);
    }
    if (r == R_EXEC) c->r[R_AX].w = EXEC;
    if (r == R_DEVINIT) c->ip = DEVINIT_ENTRY;
    if (r == R_ENDED) return sh->in2e ? end_2e(d, sh) : end_shell(d, sh);
    return 0;
}

// The program the stub ran has ended, or could not start (CF, AX the error).
static int after_exec(struct dos16 *d, struct dos16_shell *sh) {
    struct cpu16 *c = &d->cpu;
    int booting = sh->booting;
    sh->booting = 0;
    if ((c->flags & F_CF) && booting) {                // the window's own program: the run stops, saying why
        uint16_t e = c->r[R_AX].w;
        snprintf(d->stop, sizeof d->stop, "%s", e == 8 ? "not enough memory for the program"
                                                : e == 2 || e == 3 ? "the program is not there"
                                                : "the program is no DOS program w16 can load");
        d->state = DOS16_STOPPED;
        c->exited = 1;
        return 0;
    }
    if (c->flags & F_CF) {
        uint16_t e = c->r[R_AX].w;
        out(d, e == 8 ? "Program too big to fit in memory\r\n"
               : e == 2 || e == 3 ? "Bad command or file name\r\n"
               : "Cannot execute the program: it is not a DOS program\r\n");
        sh->errorlevel = 0;
    } else {
        uint16_t rc = d->ret_code;
        d->ret_code = 0;
        sh->errorlevel = rc & 0xFF;
        if ((rc >> 8) == DOS16_END_CTRL_C && (sh->bat || sh->fo.on)) {
            undo_redirections(d, sh);
            con(d, "Terminate batch job (Y/N)? ");
            sh->wait = W_STOP_BATCH;
            return 0;
        }
    }
    if (sh->nstages) finish_stage(d, sh);
    return 0;
}

int command16_bop(struct dos16 *d, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    g_sh = 0;
    if (n == 0) return start(d);
    struct dos16_shell *sh;
    if (n >= 3 && n <= 5) {                            // INT 2Eh's: the latest line the first shell runs
        struct dos16_shell *root = root_shell(d);
        if (!root) { cpu16_set_fault(c, FAULT_API, "INT 2Eh with no first shell"); return -1; }
        if (n == 3) return begin_2e(d, root);
        sh = root->line2e;
    } else {
        sh = shell_of(d, d->psp);
    }
    if (!sh) {
        cpu16_set_fault(c, FAULT_API, "COMMAND.COM's stub ran under a PSP that is not a shell's");
        return -1;
    }
    g_sh = sh;
    int r;
    if (n == 1 || n == 4) r = step(d, sh);
    else if (n == 2 || n == 5) r = after_exec(d, sh);
    else if (n == 6) r = after_device(d, sh);
    else {
        cpu16_set_fault(c, FAULT_API, "an unknown shell call");
        r = -1;
    }
    g_sh = 0;                                          // the step may have freed it
    return r;
}

static void free_shell(struct dos16_shell *sh) {
    while (sh->line2e) {
        struct dos16_shell *x = sh->line2e;
        sh->line2e = x->next;
        free_shell(x);
    }
    if (sh->wait == W_COPY_CON) w16_file_close((unsigned)sh->copy_fh);
    free(sh->more);
    remove_file(sh->pipe_in);
    remove_file(sh->pipe_out);
    while (sh->bat) {
        struct batch *b = sh->bat;
        sh->bat = b->up;
        free_batch(b);
    }
    free_list(sh->fo.items, sh->fo.n);
    free(sh->fo.cmd);
    free_list(sh->stages, sh->nstages);
    free_list(sh->devices, sh->ndevices);
    free(sh->cmd);
    free(sh->boot_path);
    free(sh->boot_tail);
    free(sh);
}

int command16_is_shell(const struct dos16 *d, uint16_t psp) {
    for (const struct dos16_shell *s = d->shells; s; s = s->next)
        if (s->psp == psp) return 1;
    return 0;
}

void command16_ended(struct dos16 *d, uint16_t psp) {
    for (struct dos16_shell **p = &d->shells; *p; p = &(*p)->next)
        if ((*p)->psp == psp) {
            struct dos16_shell *sh = *p;
            *p = sh->next;
            free_shell(sh);
            return;
        }
}

void command16_free(struct dos16 *d) {
    while (d->shells) {
        struct dos16_shell *sh = d->shells;
        d->shells = sh->next;
        free_shell(sh);
    }
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------
// Each shell whole: its fields, then what it points at -- its strings, its batch files (the innermost
// first, each with its text and arguments), FOR's list, the pipeline, and INT 2Eh's shells under it.

static void save_list(struct snap16_w *w, char **v, int n) {
    snap16_u32(w, (uint32_t)n);
    for (int i = 0; i < n; i++) snap16_str(w, v[i]);
}

static char **load_list(struct snap16_r *r, int *n) {
    uint32_t k = snap16_ru32(r);
    *n = 0;
    if (r->err || !k) return 0;
    if (k > r->n - r->at) { snap16_bad(r, "the snapshot's shell is damaged"); return 0; }
    char **v = calloc(k, sizeof *v);
    if (!v) { snap16_bad(r, "no memory to restore the snapshot"); return 0; }
    for (uint32_t i = 0; i < k && !r->err; i++, (*n)++) v[i] = snap16_rstr(r);
    return v;
}

static void save_shell(struct snap16_w *w, const struct dos16_shell *sh) {
    struct dos16_shell t = *sh;
    t.next = t.line2e = 0;
    t.cmd = t.boot_path = t.boot_tail = t.more = 0;
    t.bat = 0;
    t.fo.items = 0;
    t.fo.cmd = 0;
    t.stages = 0;
    t.devices = 0;
    snap16_put(w, &t, sizeof t);
    snap16_str(w, sh->cmd);
    snap16_str(w, sh->boot_path);
    snap16_str(w, sh->boot_tail);
    snap16_u32(w, sh->more ? (uint32_t)sh->more_len + 1 : 0);
    if (sh->more) snap16_put(w, sh->more, sh->more_len);
    uint32_t nb = 0;
    for (const struct batch *b = sh->bat; b; b = b->up) nb++;
    snap16_u32(w, nb);
    for (const struct batch *b = sh->bat; b; b = b->up) {
        snap16_u32(w, (uint32_t)b->len);
        snap16_put(w, b->text, b->len);
        uint64_t pos = b->pos;
        snap16_put(w, &pos, sizeof pos);
        save_list(w, b->argv, b->argc);
        snap16_u32(w, (uint32_t)b->shift);
    }
    save_list(w, sh->fo.items, sh->fo.n);
    snap16_str(w, sh->fo.cmd);
    save_list(w, sh->stages, sh->nstages);
    save_list(w, sh->devices, sh->ndevices);
    uint32_t n2e = 0;
    for (const struct dos16_shell *x = sh->line2e; x; x = x->next) n2e++;
    snap16_u32(w, n2e);
    for (const struct dos16_shell *x = sh->line2e; x; x = x->next) save_shell(w, x);
}

// A shell read back, or NULL with err set (what was read of it freed).
static struct dos16_shell *load_shell(struct snap16_r *r, int depth) {
    struct dos16_shell *sh = calloc(1, sizeof *sh);
    if (!sh) { snap16_bad(r, "no memory to restore the snapshot"); return 0; }
    snap16_get(r, sh, sizeof *sh);
    sh->next = sh->line2e = 0;
    sh->cmd = sh->boot_path = sh->boot_tail = sh->more = 0;
    sh->bat = 0;
    sh->fo.items = 0;
    sh->fo.n = 0;
    sh->fo.cmd = 0;
    sh->stages = 0;
    sh->nstages = 0;
    sh->devices = 0;
    sh->ndevices = 0;
    sh->cmd = snap16_rstr(r);
    sh->boot_path = snap16_rstr(r);
    sh->boot_tail = snap16_rstr(r);
    uint32_t more = snap16_ru32(r);
    sh->more_len = 0;
    if (more && !r->err) {
        if (more - 1 > r->n - r->at || !(sh->more = malloc(more))) snap16_bad(r, "the snapshot's shell is damaged");
        else {
            snap16_get(r, sh->more, more - 1);
            sh->more[more - 1] = 0;
            sh->more_len = more - 1;
        }
    }
    if (sh->more_pos > sh->more_len) sh->more_pos = sh->more_len;
    uint32_t nb = snap16_ru32(r);
    struct batch **tail = &sh->bat;
    for (uint32_t i = 0; i < nb && !r->err; i++) {
        struct batch *b = calloc(1, sizeof *b);
        uint32_t len = snap16_ru32(r);
        if (!b || r->err || len > r->n - r->at || !(b->text = malloc((size_t)len + 1))) {
            free(b);
            snap16_bad(r, "the snapshot's batch file is damaged");
            break;
        }
        snap16_get(r, b->text, len);
        b->text[len] = 0;
        b->len = len;
        uint64_t pos = 0;
        snap16_get(r, &pos, sizeof pos);
        b->pos = pos <= len ? (size_t)pos : len;
        b->argv = load_list(r, &b->argc);
        b->shift = (int)snap16_ru32(r);
        *tail = b;                                    // the innermost first, as `up` chains them
        tail = &b->up;
    }
    sh->fo.items = load_list(r, &sh->fo.n);
    if (sh->fo.i > sh->fo.n) sh->fo.i = sh->fo.n;
    sh->fo.cmd = snap16_rstr(r);
    sh->stages = load_list(r, &sh->nstages);
    if (sh->stage > sh->nstages) sh->stage = sh->nstages;
    sh->devices = load_list(r, &sh->ndevices);
    if (sh->idevice > sh->ndevices) sh->idevice = sh->ndevices;
    uint32_t n2e = snap16_ru32(r);
    if (!r->err && (depth > 64 || n2e > r->n - r->at)) snap16_bad(r, "the snapshot's shell is damaged");
    struct dos16_shell **x = &sh->line2e;
    for (uint32_t i = 0; i < n2e && !r->err; i++) {
        *x = load_shell(r, depth + 1);
        if (*x) x = &(*x)->next;
    }
    if (r->err) {
        free_shell(sh);
        return 0;
    }
    return sh;
}

void command16_snap_save(struct dos16 *d, struct snap16_w *w) {
    snap16_tag(w, "SHEL");
    snap16_u32(w, sizeof(struct dos16_shell));
    snap16_u32(w, sizeof(struct batch));
    uint32_t n = 0;
    for (const struct dos16_shell *s = d->shells; s; s = s->next) n++;
    snap16_u32(w, n);
    for (const struct dos16_shell *s = d->shells; s; s = s->next) save_shell(w, s);
}

int command16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "SHEL") < 0 || snap16_rsize(r, sizeof(struct dos16_shell), "the shell") < 0 ||
        snap16_rsize(r, sizeof(struct batch), "the shell's batch files") < 0)
        return -1;
    uint32_t n = snap16_ru32(r);
    if (!r->err && n > r->n - r->at) snap16_bad(r, "the snapshot's shells are damaged");
    struct dos16_shell **x = &d->shells;
    for (uint32_t i = 0; i < n && !r->err; i++) {
        *x = load_shell(r, 0);
        if (*x) x = &(*x)->next;
    }
    return r->err ? -1 : 0;
}
