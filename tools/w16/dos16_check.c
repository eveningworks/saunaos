// dos16_check.c -- the driver tools/hostchecks/dos16_hostcheck.py builds
// beside w16's DOS machine (cpu16.c in real mode, mz.c, dos16.c, bios16.c,
// pc16.c, kbd16.c, dosfs16.c, vga16.c, sb16.c...), with the host's gcc under ASan and
// UBSan.
//
//   dos16_check real               real mode's unit cases; prints "ok N" or FAIL lines
//   dos16_check voodoo             the 3D card's drawing, pixel by pixel (voodoo_cases.c); prints
//                                  "ok N" or FAIL lines
//   dos16_check voodoo-replay FILE [--split]
//                                  a --record-3d file into a bare chip, swaps at once: a hash of every
//                                  picture shown, and the drawing's cost a pixel -- the same hash, the
//                                  same pictures, so a faster rasteriser is checked against the last;
//                                  --split draws big triangles' rows on two threads, as the window does
//   dos16_check mz FILE            mz_parse()/mz_com() as `w16 --info` prints it
//   dos16_check run FILE [TAIL] [--shell] [--keys TEXT] [--at MS] [--ms MAX] [--c DIR]
//                                  load and run headless for at most MAX emulated ms (5000): the end,
//                                  the exit code, the ms it took and how many idle, the 3D card's
//                                  frames, triangles, pixels and TSC cycles a pixel drawn, the screen's rows.
//                                  --shell runs it under our COMMAND.COM, as the window does (a .BAT
//                                  file too); FILE a folder is a DOS prompt there.
//                                  TEXT is typed from MS (100) on, a key each 30 ms: ^C is Ctrl-C,
//                                  \r Enter, \b Backspace, \e Esc, {up} {down} {left} {right} {f1};
//                                  {wN} types nothing for N ms; {until X,Y=RRGGBB} (or !=) waits until
//                                  the picture's pixel X,Y is (is no longer) that colour, {at X,Y} puts
//                                  the pointer there and {bN} sets its buttons, so a script waits on the
//                                  screen it needs instead of a guessed time. --ppm F the last picture
//                                  (a text screen's too), and with --every N one each N ms before it
//                                  (graphics only), frame after frame in F.
//                                  C: is DIR (the program's folder), its current folder the program's.
//                                  --mouse "MS at X Y W H;MS move DX DY;MS btn B;MS wheel N" gives the
//                                  mouse its input at emulated millisecond MS (mouse16_at/_move/
//                                  _buttons/_wheel);
//                                  --cell R,C prints a text cell's character and attribute as shown;
//                                  --shape the cursor's scan lines as shown.
//                                  --wav FILE writes what it sounded like (audio16.c's frames, 48 kHz
//                                  stereo, every millisecond run) and prints whether it used sound;
//                                  --sf2 FILE is the SoundFont MIDI plays with.
//                                  --save-at MS FILE saves a snapshot (dossnap16.h) as millisecond MS
//                                  begins, and runs on; --restore FILE starts from one instead of FILE's
//                                  start, at the millisecond it was taken; --restore-at MS FILE restores
//                                  one over the running machine at MS, as the window does, and runs on.
//                                  --digest prints a hash of the machine's memory at the end, and as a
//                                  snapshot is restored.
//                                  --card sb16|sbpro2|sb2|adlib|speaker, --mem MB, --manager
//                                  emm386|noems|himem|nodpmi, --cpu 386|486 and --3d none|voodoo are the
//                                  machine (dos16_set_machine()); --3d-thread draws the card's work on a
//                                  thread of its own, as the window does; --record-3d FILE saves every
//                                  write to the card for `voodoo-replay`; --trace-3d N prints the 3D card's
//                                  first N register and PCI configuration accesses to stderr;
//                                  --last prints the last-run record's
//                                  lines (dos16_last_lines()), each after "last ".
//                                  MOUNT's relative folder is this process's working folder's.
//                                  --cd FILE makes D: a CD-ROM drive with that disc in it (a .cue, an
//                                  image) for MSCDEX (cdrom16.c), --d DIR D:'s files,
//                                  labelled by DIR's name (the app's disc is at /media/<label>).
//   dos16_check render OUT.ppm     a made screen through vga16_render_text(), for the pixel checks
//   dos16_check fuzz FILE N SEED   N mutated copies through the parser, the loader and 8 ms each,
//                                  with no drive to touch
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "cpu16.h"
#include "jit16.h"
#include "dos16.h"
#include "dossnap16.h"
#include "dosfs16.h"
#include "input_keys.h"
#include "lin16.h"
#include "mz.h"

static struct dos16 g_d;

// dosfs16.c's seams: C: is one folder (none at all while fuzzing), Z: none -- a test never reaches
// the host's tree.
static char g_drive_c[1024];
FILE *g_w16_trace;
// Drive A:, with --floppy: the image INT 13h reads (bios16.c), the drive's folder C:'s -- a test of the
// disk BIOS, not of the files on it.
char g_w16_floppy_image[128];
int g_w16_floppy_changed;
// D: is C:'s DDRIVE folder, where a test made one: a second drive for each drive's own folder -- or the
// folder --d names, a CD's files (--cd its image, for MSCDEX).
static char g_drive_d[1024];
const char *w16_drive_root(char d) {
    static char drive_d[1100];
    struct stat st;
    if ((d == 'A' || d == 'a') && g_w16_floppy_image[0]) return g_drive_c[0] ? g_drive_c : "/";
    if ((d == 'D' || d == 'd') && g_drive_d[0]) return g_drive_d;
    if ((d == 'D' || d == 'd') && g_drive_c[0]) {
        snprintf(drive_d, sizeof drive_d, "%s/DDRIVE", g_drive_c);
        return stat(drive_d, &st) == 0 && S_ISDIR(st.st_mode) ? drive_d : 0;
    }
    return (d == 'C' || d == 'c') && g_drive_c[0] ? g_drive_c : 0;
}
int w16_drive_is_cd(char d) { return cdrom16_drive(d); }   // --cd's drive, as the app's cd_drives
int w16_drive_label_of(char d, char *out, size_t cap) {
    if (!w16_drive_root(d) || !strcmp(w16_drive_root(d), W16_NO_DISC)) return 0;
    if ((d == 'D' || d == 'd') && g_drive_d[0]) {     // the app's rule: a disc mounted at /media/<label>
        const char *slash = strrchr(g_drive_d, '/');
        size_t n = 0;
        for (const char *c = slash && slash[1] ? slash + 1 : g_drive_d; *c && n < 11 && n + 1 < cap; c++)
            out[n++] = (char)toupper((unsigned char)*c);
        out[n] = 0;
        return n > 0;
    }
    snprintf(out, cap, "TESTDISK");
    return 1;
}

// KEYB's seam: a made "FI" -- the Finnish keys' 437 letters, AltGr+2 '@', a dead diaeresis (Shift: a
// dead circumflex) composing a-umlaut and o-umlaut, Caps Lock on the letters -- and US, the BIOS's.
int keyb16_load(struct dos16 *d, const char *code) {
    struct dos16_keyb *k = &d->keyb;
    int fi = !strcasecmp(code, "FI") || !strcasecmp(code, "SU");
    if (!fi && strcasecmp(code, "US")) return -1;
    free(k->comp);
    memset(k, 0, sizeof *k);
    snprintf(k->code, sizeof k->code, "%s", fi ? "FI" : "US");
    if (!fi) return 0;
    static const struct { uint8_t sc, ch[4], dead, caps; } keys[] = {
        { 0x03, { '2', '"', '@', 0 }, 0, 0 },
        { 0x1A, { 0x86, 0x8F, 0, 0 }, 0, 1 },          // a-ring
        { 0x1B, { '"', '^', '~', 0 }, 7, 0 },          // dead diaeresis, circumflex, tilde
        { 0x27, { 0x94, 0x99, 0, 0 }, 0, 1 },          // o-umlaut
        { 0x28, { 0x84, 0x8E, 0, 0 }, 0, 1 },          // a-umlaut
    };
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        memcpy(k->ch[keys[i].sc], keys[i].ch, 4);
        k->mapped[keys[i].sc] = 1;
        k->dead[keys[i].sc] = keys[i].dead;
        k->caps[keys[i].sc] = keys[i].caps;
    }
    static const struct dos16_keyb_compose comp[] = {
        { 0x1B, 0, 'a', 0x84 }, { 0x1B, 0, 'o', 0x94 }, { 0x1B, 0, 'u', 0x81 }, { 0x1B, 1, 'a', 0x83 },
    };
    k->comp = malloc(sizeof comp);
    if (!k->comp) return -1;
    memcpy(k->comp, comp, sizeof comp);
    k->ncomp = sizeof comp / sizeof comp[0];
    return 0;
}

static uint8_t *slurp(const char *path, uint32_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *buf = 0;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap && !(buf = realloc(buf, cap = cap ? cap * 2 : 4096))) exit(2);
        size_t got = fread(buf + n, 1, cap - n, f);
        if (!got) break;
        n += got;
    }
    fclose(f);
    *size = (uint32_t)n;
    return buf;
}

static int parse(const uint8_t *img, uint32_t size, const char *path, struct mz_image *m) {
    if (!mz_is_dos(img, size, path)) return MZ_E_NOT_MZ;
    return mz_open(img, size, m);
}

// --- real mode ------------------------------------------------------------------

static int g_fails, g_oks, g_bop_n = -1;

static void expect(int ok, const char *what) {
    if (ok) g_oks++;
    else { g_fails++; printf("FAIL real: %s\n", what); }
}

static int bop_seen(struct cpu16 *c, uint8_t n) { (void)c; g_bop_n = n; return 0; }

// A machine with `code` at 1000:0100 and SS:SP at 2000:0000; runs until HLT (a fault here) or `steps`.
static struct cpu16 *machine(const uint8_t *code, size_t n) {
    struct cpu16 *c = &g_d.cpu;
    static struct cpu16_desc *desc;
    if (!desc) desc = calloc(CPU16_MAX_DESC, sizeof *desc);
    memset(c, 0, sizeof *c);
    c->desc = desc;
    memset(desc, 0, CPU16_MAX_DESC * sizeof *desc);
    if (lin16_init_at(c, 0, DOS16_MEM_SIZE) < 0) exit(2);
    memset(c->lin, 0, DOS16_MEM_SIZE);
    cpu16_set_real(c, 1);
    c->bop = bop_seen;
    memcpy(c->lin + 0x10100, code, n);
    c->sreg[S_CS] = 0x1000;
    c->ip = 0x100;
    c->sreg[S_SS] = 0x2000;
    c->r[R_SP].w = 0;
    c->flags = 0x0202;
    return c;
}

// Run to the HLT that ends each case: the fault it raises is the case's end, not a failure.
static int run_to_hlt(struct cpu16 *c) {
    cpu16_run(c, 10000);
    int ended = c->fault == FAULT_HALT;
    if (!ended) printf("  (stopped by %s: %s at %04x:%04x)\n", cpu16_fault_name(c->fault), c->fault_why,
                       c->fault_cs, (unsigned)c->fault_ip);
    return ended;
}

static void real_cases(void) {
    struct cpu16 *c;
    // A segment is a paragraph: DS=1234h, [0010h] is linear 12350h.
    {
        static const uint8_t code[] = { 0xB8, 0x34, 0x12, 0x8E, 0xD8, 0xA1, 0x10, 0x00, 0xF4 };   // mov ax,1234h; mov ds,ax; mov ax,[10h]; hlt
        c = machine(code, sizeof code);
        c->lin[0x12350] = 0xCD; c->lin[0x12351] = 0xAB;
        expect(run_to_hlt(c) && c->r[R_AX].w == 0xABCD, "DS:0010 with DS=1234h reads linear 12350h");
    }
    // A word at offset FFFFh crosses the 64 KiB limit: the 386 faults (#GP), it does not wrap.
    {
        static const uint8_t code[] = { 0xA1, 0xFF, 0xFF, 0xF4 };    // mov ax,[FFFFh]
        c = machine(code, sizeof code);
        cpu16_run(c, 100);
        expect(c->fault == FAULT_GP, "a word at DS:FFFF faults rather than wrapping");
        // ...while a byte there is fine.
        static const uint8_t code2[] = { 0xA0, 0xFF, 0xFF, 0xF4 };   // mov al,[FFFFh]
        c = machine(code2, sizeof code2);
        c->sreg[S_DS] = 0x3000;
        c->lin[0x3FFFF] = 0x5A;
        expect(run_to_hlt(c) && (c->r[R_AX].w & 0xFF) == 0x5A, "a byte at DS:FFFF is linear seg*16+FFFFh");
    }
    // Far jump and far call/return between paragraphs.
    {
        static const uint8_t code[] = { 0x9A, 0x00, 0x00, 0x00, 0x30, 0xF4 };    // call far 3000:0000; hlt
        c = machine(code, sizeof code);
        static const uint8_t far[] = { 0xB8, 0x11, 0x22, 0xCB };                  // mov ax,2211h; retf
        memcpy(c->lin + 0x30000, far, sizeof far);
        expect(run_to_hlt(c) && c->r[R_AX].w == 0x2211 && c->sreg[S_CS] == 0x1000 && c->r[R_SP].w == 0,
               "a far call into 3000:0000 and its RETF come back to 1000:0105");
        static const uint8_t jmp[] = { 0xEA, 0x00, 0x00, 0x00, 0x40 };            // jmp far 4000:0000
        c = machine(jmp, sizeof jmp);
        static const uint8_t there[] = { 0x8C, 0xC8, 0xF4 };                      // mov ax,cs; hlt
        memcpy(c->lin + 0x40000, there, sizeof there);
        expect(run_to_hlt(c) && c->r[R_AX].w == 0x4000, "a far jump loads CS with the paragraph");
    }
    // INT n through the vector table: FLAGS, CS, IP pushed, IF cleared, IRET back with the old flags.
    {
        static const uint8_t code[] = { 0xFB, 0xCD, 0x60, 0x9C, 0x5A, 0xF4 };     // sti; int 60h; pushf; pop dx; hlt
        c = machine(code, sizeof code);
        c->lin[0x60 * 4] = 0x00; c->lin[0x60 * 4 + 1] = 0x00;
        c->lin[0x60 * 4 + 2] = 0x00; c->lin[0x60 * 4 + 3] = 0x50;                 // vector 60h -> 5000:0000
        static const uint8_t isr[] = { 0x9C, 0x5B, 0xB8, 0x34, 0x12, 0xCF };      // pushf; pop bx; mov ax,1234h; iret
        memcpy(c->lin + 0x50000, isr, sizeof isr);
        expect(run_to_hlt(c) && c->r[R_AX].w == 0x1234, "INT 60h runs the handler its vector names");
        expect(!(c->r[R_BX].w & F_IF), "the handler runs with IF clear");
        expect((c->r[R_DX].w & F_IF) && c->r[R_SP].w == 0, "IRET restores IF and the stack");
    }
    // A program can hook a vector and chain to the old one with a far jump.
    {
        static const uint8_t code[] = { 0xCD, 0x61, 0xF4 };                       // int 61h; hlt
        c = machine(code, sizeof code);
        c->lin[0x61 * 4 + 3] = 0x50;                                              // 61h -> 5000:0000, the hook
        static const uint8_t hook[] = { 0xBB, 0x01, 0x00, 0xEA, 0x00, 0x00, 0x00, 0x60 };   // mov bx,1; jmp far 6000:0000
        memcpy(c->lin + 0x50000, hook, sizeof hook);
        static const uint8_t old[] = { 0xB9, 0x02, 0x00, 0xCF };                  // mov cx,2; iret
        memcpy(c->lin + 0x60000, old, sizeof old);
        expect(run_to_hlt(c) && c->r[R_BX].w == 1 && c->r[R_CX].w == 2 && c->sreg[S_CS] == 0x1000,
               "a hooked vector chains on to the old handler and returns");
    }
    // The BOP: C4 C4 nn calls the host with nn, in real mode.
    {
        static const uint8_t code[] = { 0xC4, 0xC4, 0x5A, 0xF4 };
        c = machine(code, sizeof code);
        g_bop_n = -1;
        expect(run_to_hlt(c) && g_bop_n == 0x5A && c->ip == 0x104, "C4 C4 5A is BOP 5Ah and resumes after it");
    }
    // LDS and the stack in real mode: segments from memory; SP wraps within its 64 KiB.
    {
        static const uint8_t code[] = { 0xC5, 0x36, 0x00, 0x02, 0x50, 0xF4 };     // lds si,[0200h]; push ax; hlt
        c = machine(code, sizeof code);
        c->sreg[S_DS] = 0x1000;
        c->r[R_AX].w = 0xBEEF;
        uint8_t *p = c->lin + 0x10200;
        p[0] = 0x78; p[1] = 0x56; p[2] = 0x34; p[3] = 0x12;
        expect(run_to_hlt(c) && c->sreg[S_DS] == 0x1234 && c->r[R_SI].w == 0x5678, "LDS loads a paragraph");
        expect(c->r[R_SP].w == 0xFFFE && c->lin[0x2FFFE] == 0xEF && c->lin[0x2FFFF] == 0xBE,
               "a push at SP=0 lands at SS:FFFE");
    }
    // A20 is on: FFFF:0010 is linear 100000h, the HMA, not 00000h.
    {
        static const uint8_t code[] = { 0xB8, 0xFF, 0xFF, 0x8E, 0xC0, 0x26, 0xA0, 0x10, 0x00, 0xF4 };   // mov es,FFFFh; mov al,es:[10h]
        c = machine(code, sizeof code);
        c->lin[0x100000] = 0x77;
        c->lin[0] = 0x11;
        expect(run_to_hlt(c) && (c->r[R_AX].w & 0xFF) == 0x77, "FFFF:0010 reaches the HMA");
    }
    // Protected mode is untouched: C4 C4 is an LES with a register operand there, undefined.
    {
        static const uint8_t code[] = { 0xC4, 0xC4, 0x5A, 0xF4 };
        c = machine(code, sizeof code);
        cpu16_set_real(c, 0);
        static uint8_t seg[0x200];
        memcpy(seg, code, sizeof code);
        uint16_t cs = cpu16_alloc(c, D_CODE, seg, sizeof seg - 1, 1);
        uint16_t ss = cpu16_alloc(c, D_DATA, seg, sizeof seg - 1, 2);
        c->sreg[S_CS] = cs;
        c->sreg[S_SS] = ss;
        c->ip = 0;
        c->r[R_SP].w = 0x100;
        g_bop_n = -1;
        cpu16_run(c, 100);
        expect(c->fault == FAULT_UD && g_bop_n == -1, "protected mode's C4 C4 stays undefined, never a BOP");
    }
    // A divide error is INT 0, IP at the DIV: a handler that hooked it runs (and here steps past it).
    {
        static const uint8_t code[] = { 0xB8, 0x0A, 0x00, 0xB3, 0x00, 0xF6, 0xF3, 0xF4 };   // mov ax,10; mov bl,0; div bl; hlt
        c = machine(code, sizeof code);
        c->lin[3] = 0x50;                                                         // vector 0 -> 5000:0000
        static const uint8_t isr[] = { 0x8B, 0xEC, 0x83, 0x46, 0x00, 0x02, 0xB9, 0x77, 0x00, 0xCF };   // add word [bp],2; mov cx,77h; iret
        memcpy(c->lin + 0x50000, isr, sizeof isr);
        expect(cpu16_run_for(c, 100) == 1 && c->r[R_CX].w == 0x77 && c->r[R_SP].w == 0,
               "a divide error in real mode runs the program's own INT 0 handler");
    }
    // Real mode's machine status word: no PE bit, or a DOS extender thinks it is under V86.
    {
        static const uint8_t code[] = { 0x0F, 0x01, 0xE0, 0xF4 };                 // smsw ax; hlt
        c = machine(code, sizeof code);
        expect(run_to_hlt(c) && c->r[R_AX].w == 0x0010, "SMSW in real mode has PE clear");
    }
    // A slice ends without a fault: cpu16_run_for() is a host's time slice.
    {
        static const uint8_t code[] = { 0xEB, 0xFE };                             // jmp $
        c = machine(code, sizeof code);
        expect(cpu16_run_for(c, 1000) == 0 && !c->fault && c->steps == 1000, "a 1000-step slice ends cleanly");
    }
    // HLT ends a slice as idle, not as a fault, with IP past it; a hardware interrupt then runs the
    // vector's handler with IF cleared and returns past the HLT.
    {
        static const uint8_t code[] = { 0xFB, 0xF4, 0xB0, 0x55, 0xF4 };            // sti; hlt; mov al,55h; hlt
        c = machine(code, sizeof code);
        int r = cpu16_run_for(c, 100);
        expect(r == 1 && !c->fault && c->ip == 0x102, "HLT in real mode ends the slice as halted");
        c->lin[0x08 * 4 + 2] = 0x00; c->lin[0x08 * 4 + 3] = 0x50;                 // vector 8 -> 5000:0000
        static const uint8_t isr[] = { 0xB3, 0x77, 0xCF };                         // mov bl,77h; iret
        memcpy(c->lin + 0x50000, isr, sizeof isr);
        cpu16_irq_real(c, 0x08);
        expect(!(c->flags & F_IF), "a hardware interrupt clears IF");
        r = cpu16_run_for(c, 100);
        expect(r == 1 && (c->r[R_BX].w & 0xFF) == 0x77 && (c->r[R_AX].w & 0xFF) == 0x55 && (c->flags & F_IF),
               "the handler runs, and its IRET returns past the HLT with IF back");
    }
    printf("ok %d\n", g_oks);
}

// --- the machine --------------------------------------------------------------------

// A character typed: its key and whether Shift is held, the US layout's. 0 for one not on it.
static int key_of(char ch, int *shift) {
    static const char row1[] = "1234567890-=", row1s[] = "!@#$%^&*()_+";
    static const char *letters = "qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./", *shifted = "QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    *shift = 0;
    for (int i = 0; i < 12; i++) {
        if (ch == row1[i]) return INPUT_KEY_1 + i;
        if (ch == row1s[i]) { *shift = 1; return INPUT_KEY_1 + i; }
    }
    for (int i = 0; i < 38; i++) {
        if (letters[i] && ch == letters[i]) return INPUT_KEY_Q + i;
        if (shifted[i] && ch == shifted[i]) { *shift = 1; return INPUT_KEY_Q + i; }
    }
    if (ch == ' ') return INPUT_KEY_SPACE;
    return 0;
}

// The keys of TEXT, each a code with Shift, Ctrl, Alt or AltGr (the right Alt) held: -1 entries end it.
// {sh} {ctl} {alt} {ra} hold theirs for the key after; {kNN} is evdev key NN; {dNN} and {uNN} only
// press it and only let it go, so a key stays down across the keys between (Alt with keypad digits);
// {brk} Ctrl+Pause; \r Enter, \b Backspace, \e Esc, \t Tab, \\ a backslash.
// WHAT A SCRIPT WAITS ON, NOT HOW LONG: {until X,Y=RRGGBB} (or !=) holds the script until the picture's
// pixel X,Y -- as the window shows it, text or graphics -- is (or stops being) that colour, so a key
// waits for the screen that takes it; {at X,Y} puts the pointer on picture pixel X,Y and {bN} sets the
// buttons (1 left, 2 right), so a click waits with the keys: {at 52,184}{b1}{w150}{b0}.
enum { T_KEY, T_DOWN, T_UP, T_WAIT, T_UNTIL, T_AT, T_BTN };
struct typed { int code, shift, ctrl, alt, altgr, only, x, y, neg; uint32_t rgb; };   // only: T_*
static int parse_keys(const char *t, struct typed *out, int cap) {
    static const struct { const char *name; int code; } named[] = {
        { "{up}", INPUT_KEY_UP }, { "{down}", INPUT_KEY_DOWN }, { "{left}", INPUT_KEY_LEFT },
        { "{right}", INPUT_KEY_RIGHT }, { "{f1}", INPUT_KEY_F1 }, { "{home}", INPUT_KEY_HOME },
        { "{end}", INPUT_KEY_END }, { "{pgdn}", INPUT_KEY_PAGEDOWN }, { "{f12}", INPUT_KEY_F12 },
        { "{f2}", INPUT_KEY_F2 }, { "{f3}", INPUT_KEY_F3 }, { "{f4}", INPUT_KEY_F4 }, { "{f5}", INPUT_KEY_F5 },
        { "{f6}", INPUT_KEY_F6 }, { "{f7}", INPUT_KEY_F7 }, { "{f8}", INPUT_KEY_F8 }, { "{f9}", INPUT_KEY_F9 },
        { "{ins}", INPUT_KEY_INSERT }, { "{del}", INPUT_KEY_DELETE }, { "{pgup}", INPUT_KEY_PAGEUP },
    };
    int n = 0;
    struct typed held = { 0 };
    while (*t && n < cap) {
        struct typed k = held;
        if (!strncmp(t, "{sh}", 4) || !strncmp(t, "{ctl}", 5) || !strncmp(t, "{alt}", 5) || !strncmp(t, "{ra}", 4)) {
            if (t[1] == 's') held.shift = 1;
            else if (t[1] == 'c') held.ctrl = 1;
            else if (t[1] == 'a') held.alt = 1;
            else held.altgr = 1;
            t = strchr(t, '}') + 1;
            continue;
        }
        held = (struct typed){ 0 };
        if (t[0] == '{' && t[1] == 'w' && t[2] >= '0' && t[2] <= '9') {   // {wMS}: nothing typed for MS
            for (int slots = (atoi(t + 2) + 29) / 30; slots-- > 0;) {
                if (n == cap) return -1;
                out[n++] = (struct typed){ .only = T_WAIT };
            }
            t = strchr(t, '}');
            if (!t) return -1;
            t++;
            continue;
        }
        int a, b, len = 0;
        char op[3];
        unsigned rgb;
        if (sscanf(t, "{until %d,%d%2[!=]%6x}%n", &a, &b, op, &rgb, &len) == 4 && len && (op[0] == '=' || !strcmp(op, "!="))) {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_UNTIL, .x = a, .y = b, .neg = op[0] == '!', .rgb = rgb };
            t += len;
            continue;
        }
        if (sscanf(t, "{at %d,%d}%n", &a, &b, &len) == 2 && len) {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_AT, .x = a, .y = b };
            t += len;
            continue;
        }
        if (t[0] == '{' && t[1] == 'b' && t[2] >= '0' && t[2] <= '9' && t[3] == '}') {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_BTN, .x = t[2] - '0' };
            t += 4;
            continue;
        }
        if (t[0] == '{' && (t[1] == 'k' || t[1] == 'd' || t[1] == 'u') && t[2] >= '0' && t[2] <= '9') {
            k.code = atoi(t + 2);
            k.only = t[1] == 'd' ? T_DOWN : t[1] == 'u' ? T_UP : T_KEY;
            if (k.only && (k.shift || k.ctrl || k.alt || k.altgr)) return -1;   // its one edge alone, nothing held
            t = strchr(t, '}');
            if (!t) return -1;
            t++;
        } else if (!strncmp(t, "{brk}", 5)) {
            k.ctrl = 1;
            k.code = INPUT_KEY_PAUSE;
            t += 5;
        } else if (t[0] == '^' && t[1]) { k.ctrl = 1; k.code = key_of((char)(t[1] | 0x20), &k.shift); k.shift = 0; t += 2; }
        else if (t[0] == '\\' && t[1]) {
            k.code = t[1] == 'r' ? INPUT_KEY_ENTER : t[1] == 'b' ? INPUT_KEY_BACKSPACE : t[1] == 'e' ? INPUT_KEY_ESC
                   : t[1] == 't' ? INPUT_KEY_TAB : t[1] == '\\' ? key_of('\\', &k.shift) : 0;
            t += 2;
        } else if (t[0] == '{') {
            for (unsigned i = 0; i < sizeof named / sizeof named[0]; i++)
                if (!strncmp(t, named[i].name, strlen(named[i].name))) { k.code = named[i].code; t += strlen(named[i].name); break; }
            if (!k.code) return -1;
        } else {
            int sh;
            k.code = key_of(*t++, &sh);
            k.shift |= sh;
        }
        if (!k.code) return -1;
        out[n++] = k;
    }
    if (*t) return -1;                                // more than fits: refused, not cut short
    return n;
}

// The machine's picture as the window would draw it, one PPM replacing the file (first) or after what it
// holds; a text mode writes none (the run's last text screen is written by run() itself).
static void append_frame(const char *ppm, int first) {
    static struct dos16_screen s;
    static uint32_t px[DOS16_GFX_MAX];
    dos16_snapshot(&g_d, &s);
    if (!s.gfx) return;
    vga16_render_gfx(&s, px);
    FILE *f = fopen(ppm, first ? "wb" : "ab");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", s.w, s.h);
    for (unsigned i = 0; i < (unsigned)s.w * s.h; i++) {
        uint8_t rgb[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

// The picture's size and pixel (x, y) as the window shows it, text or graphics; 0 when outside it.
static int picture_px(int x, int y, uint32_t *rgb, unsigned *w, unsigned *h) {
    static struct dos16_screen s;
    static uint32_t px[DOS16_GFX_MAX > DOS16_PIX_W * DOS16_PIX_H ? DOS16_GFX_MAX : DOS16_PIX_W * DOS16_PIX_H];
    dos16_snapshot(&g_d, &s);
    if (s.gfx) { vga16_render_gfx(&s, px); *w = s.w; *h = s.h; }
    else { vga16_render_text(&s, 0, 1, px); *w = DOS16_PIX_W; *h = DOS16_PIX_H; }
    if (x < 0 || y < 0 || (unsigned)x >= *w || (unsigned)y >= *h) return 0;
    *rgb = px[(unsigned)y * *w + (unsigned)x] & 0xFFFFFF;
    return 1;
}

// The machine as it is now into FILE, its thumbnail the picture as the window shows it.
static int save_snapshot(const char *file) {
    static uint32_t px[DOS16_GFX_MAX > DOS16_PIX_W * DOS16_PIX_H ? DOS16_GFX_MAX : DOS16_PIX_W * DOS16_PIX_H];
    static struct dos16_screen s;
    struct snap16_w w = { 0 };
    char why[200];
    dos16_snapshot(&g_d, &s);
    unsigned pw = s.gfx ? s.w : DOS16_PIX_W, ph = s.gfx ? s.h : DOS16_PIX_H;
    if (s.gfx) vga16_render_gfx(&s, px);
    else vga16_render_text(&s, 0, 1, px);
    if (dos16_save(&g_d, &w) < 0) {
        printf("error cannot save: %s\n", w.why);
        free(w.p);
        return -1;
    }
    int rc = dos16_snap_write(file, w.p, w.n, px, (int)pw, (int)ph, 320, 240, s.prog, (int64_t)time(0), why, sizeof why);
    if (rc < 0) printf("error cannot write %s: %s\n", file, why);
    else printf("saved %zu bytes at %llu ms\n", w.n, (unsigned long long)g_d.ms);
    free(w.p);
    return rc;
}

// FNV-1a over the whole arena -- DOS's megabyte, every block above it, video memory -- a word at a time,
// after `what`. Pages never touched read as zeros and stay uncommitted.
static void print_digest(const char *what) {
    uint64_t h = 1469598103934665603ull, w;
    for (uint32_t i = 0; i + 8 <= g_d.cpu.lin_size; i += 8) {
        memcpy(&w, g_d.cpu.lin + i, 8);
        h = (h ^ w) * 1099511628211ull;
    }
    printf("%s %016llx\n", what, (unsigned long long)h);
}

// FILE's machine in place of this one: the window's restore. The caller's own settings put back.
static int restore_snapshot(const char *file, const char *sf2, int no_jit, int digest) {
    char why[200];
    size_t n = 0;
    uint8_t *state = dos16_snap_state(file, &n, why, sizeof why);
    g_d.sb.midi_sf2 = sf2;
    if (!state || dos16_restore(&g_d, state, n, why, sizeof why) < 0) {
        printf("error cannot restore %s: %s\n", file, why);
        free(state);
        return -1;
    }
    free(state);
    g_d.no_jit = (uint8_t)no_jit;
    if (digest) print_digest("restored digest");     // the snapshot's memory, whatever was there before
    return 0;
}

static int run_file(int argc, char **argv) {
    const char *path = argv[2], *tail = "", *keys = "", *probe = "", *ppm = 0, *mouse = "", *cells = "", *wav = 0;
    const char *sf2 = 0, *cycles = 0, *cd = 0;
    int shape = 0, no_jit = 0, trace = 0, jit_stats = 0, last = 0, digest = 0;
    struct dos16_machine mach = { DOS16_CARD_SB16, DOS16_EMM386, DOS16_MEM_MB_DEFAULT, DOS16_CPU_486, DOS16_3D_NONE };
    unsigned at_ms = 100, max_ms = 5000, every = 0, save_ms = 0;
    const char *save_file = 0, *restore_file = 0, *over_file = 0;
    unsigned over_ms = 0;
    int shell = 0;
    // dispatch-ok: a host test driver's own flags, each a line naming its variable; the values differ
    // in type (text, a count, a switch, a card's name), which a table would only wrap.
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--shell")) shell = 1;
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
        else if (!strcmp(argv[i], "--at") && i + 1 < argc) at_ms = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ms") && i + 1 < argc) max_ms = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--c") && i + 1 < argc) snprintf(g_drive_c, sizeof g_drive_c, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--probe") && i + 1 < argc) probe = argv[++i];
        else if (!strcmp(argv[i], "--cd") && i + 1 < argc) cd = argv[++i];   // D:'s disc, for MSCDEX
        else if (!strcmp(argv[i], "--d") && i + 1 < argc) snprintf(g_drive_d, sizeof g_drive_d, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--floppy") && i + 1 < argc)   // a floppy image in A:, for INT 13h
            snprintf(g_w16_floppy_image, sizeof g_w16_floppy_image, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];   // the picture, to look at
        else if (!strcmp(argv[i], "--every") && i + 1 < argc) every = (unsigned)atoi(argv[++i]);   // a picture each MS too
        else if (!strcmp(argv[i], "--mouse") && i + 1 < argc) mouse = argv[++i];
        else if (!strcmp(argv[i], "--cell") && i + 1 < argc) cells = argv[++i];
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];   // what it sounded like
        else if (!strcmp(argv[i], "--sf2") && i + 1 < argc) sf2 = argv[++i];
        else if (!strcmp(argv[i], "--shape")) shape = 1;   // the cursor's scan lines as shown
        else if (!strcmp(argv[i], "--cycles") && i + 1 < argc) cycles = argv[++i];   // auto, max or a count
        else if (!strcmp(argv[i], "--no-jit")) no_jit = 1;
        else if (!strcmp(argv[i], "--trace")) trace = 1;   // DOS's and DPMI's calls to stderr
        else if (!strcmp(argv[i], "--jit-stats")) jit_stats = 1;
        else if (!strcmp(argv[i], "--last")) last = 1;
        else if (!strcmp(argv[i], "--digest")) digest = 1;   // a hash of the first megabyte at the end
        else if (!strcmp(argv[i], "--save-at") && i + 2 < argc) {   // a snapshot as millisecond MS begins
            save_ms = (unsigned)atoi(argv[++i]);
            save_file = argv[++i];
        }
        else if (!strcmp(argv[i], "--restore") && i + 1 < argc) restore_file = argv[++i];   // run on from one
        else if (!strcmp(argv[i], "--restore-at") && i + 2 < argc) {   // over the running machine, as the window does
            over_ms = (unsigned)atoi(argv[++i]);
            over_file = argv[++i];
        }
        else if (!strcmp(argv[i], "--no-ems")) { printf("error --no-ems is --manager noems now\n"); return 1; }
        else if (!strcmp(argv[i], "--manager") && i + 1 < argc) {
            const char *w = argv[++i];
            if (!strcmp(w, "emm386")) mach.manager = DOS16_EMM386;
            else if (!strcmp(w, "noems")) mach.manager = DOS16_NOEMS;
            else if (!strcmp(w, "himem")) mach.manager = DOS16_HIMEM;
            else if (!strcmp(w, "nodpmi")) mach.manager = DOS16_NODPMI;
            else { printf("error --manager takes emm386, noems, himem or nodpmi\n"); return 1; }
        }
        else if (!strcmp(argv[i], "--trace-3d") && i + 1 < argc) voodoo16_trace = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--3d-thread")) voodoo16_threads = 1;
        else if (!strcmp(argv[i], "--record-3d") && i + 1 < argc) {
            if (!(voodoo16_record = fopen(argv[++i], "wb"))) { printf("error cannot write %s\n", argv[i]); return 1; }
        }
        else if (!strcmp(argv[i], "--3d") && i + 1 < argc) {
            const char *w = argv[++i];
            if (!strcmp(w, "none")) mach.card3d = DOS16_3D_NONE;
            else if (!strcmp(w, "voodoo")) mach.card3d = DOS16_3D_VOODOO;
            else { printf("error --3d takes none or voodoo\n"); return 1; }
        }
        else if (!strcmp(argv[i], "--mem") && i + 1 < argc) mach.mem_mb = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cpu") && i + 1 < argc) {
            const char *w = argv[++i];
            if (!strcmp(w, "386")) mach.cpu = DOS16_CPU_386;
            else if (!strcmp(w, "486")) mach.cpu = DOS16_CPU_486;
            else { printf("error --cpu takes 386 or 486\n"); return 1; }
        }
        else if (!strcmp(argv[i], "--card") && i + 1 < argc) {
            static const char *const cards[] = { "sb16", "sbpro2", "sb2", "adlib", "speaker" };
            const char *w = argv[++i];
            unsigned k = 0;
            while (k < 5 && strcmp(w, cards[k])) k++;
            if (k == 5) { printf("error --card takes sb16, sbpro2, sb2, adlib or speaker\n"); return 1; }
            mach.card = (uint8_t)k;
        }
        else tail = argv[i];
    }
    char host[1024];
    if (!realpath(path, host)) { printf("error cannot find %s\n", path); return 1; }
    struct stat sb;
    int prompt = stat(host, &sb) == 0 && S_ISDIR(sb.st_mode);
    if (prompt) strncat(host, "/COMMAND.COM", sizeof host - strlen(host) - 1);   // a prompt in the folder
    if (!g_drive_c[0]) {
        snprintf(g_drive_c, sizeof g_drive_c, "%s", host);
        char *sl = strrchr(g_drive_c, '/');
        if (sl) *sl = 0;
    }
    static struct typed typed[16384];                 // a slot each 30 ms: over 8 minutes of {w} waits
    int ntyped = parse_keys(keys, typed, (int)(sizeof typed / sizeof typed[0]));
    if (ntyped < 0) { printf("error cannot type %s\n", keys); return 1; }
    uint32_t size = 0;
    uint8_t *img = prompt ? 0 : slurp(path, &size);
    if (!prompt && !img) { printf("error cannot read %s\n", path); return 1; }
    size_t plen = strlen(path);
    int bat = plen > 4 && !strcasecmp(path + plen - 4, ".bat");
    struct mz_image m;
    int err = prompt || bat ? 0 : parse(img, size, path, &m);
    if (err < 0) { printf("error %s\n", mz_strerror(err)); free(img); return 1; }
    if (dos16_init(&g_d) < 0) { printf("error no memory\n"); return 1; }
    if (trace) g_w16_trace = stderr;
    dos16_set_machine(&g_d, &mach);
    g_d.sb.midi_sf2 = sf2;
    g_d.no_jit = (uint8_t)no_jit;
    if (cycles && dos16_parse_speed(cycles, &g_d.speed, &g_d.speed_cycles) < 0) {
        printf("error --cycles takes auto, max or a count\n");
        return 1;
    }
    w16_dos_start(host);
    if (cd) cdrom16_insert(&g_d, 'D', cd);
    char dos_path[1100];
    if (w16_host_to_dos(host, dos_path, sizeof dos_path) < 0) snprintf(dos_path, sizeof dos_path, "C:\\PROGRAM.EXE");
    for (char *p = dos_path; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    unsigned first_ms = 0;
    if (restore_file) {                               // the snapshot's machine, not the program's start
        if (restore_snapshot(restore_file, sf2, no_jit, digest) < 0) return 1;
        first_ms = (unsigned)g_d.ms;
        printf("restored at %u ms\n", first_ms);
    } else if (shell || prompt || bat ? dos16_boot_shell(&g_d, prompt ? 0 : dos_path, tail) < 0
                                      : dos16_load(&g_d, img, size, &m, dos_path, tail) < 0) {
        printf("stopped %s\n", g_d.stop);
        return 0;
    }
    enum dos16_state st = DOS16_RUNNING;
    uint64_t idle = 0;
    if (every && ppm) {                               // emptied now: the first pictures may be text
        FILE *f = fopen(ppm, "wb");
        if (f) fclose(f);
    }
    FILE *wf = wav ? fopen(wav, "wb") : 0;
    if (wav && !wf) { printf("error cannot write %s\n", wav); return 1; }
    if (wf) fseek(wf, 44, SEEK_SET);                   // the header once the length is known
    // Each key: Shift or Ctrl down, the key down, then up 10 ms later; the next 30 ms after the last.
    // A {dNN} or {uNN} is its one event alone; an {until} holds the script, checked each millisecond,
    // and the step after it comes the millisecond it held.
    int ki = 0, until_open = 0;
    unsigned next_ms = at_ms, up_ms = 0;
    struct typed *up = 0;
    for (unsigned ms = first_ms; ms < max_ms && st == DOS16_RUNNING; ms++) {
        if (save_file && ms == save_ms && save_snapshot(save_file) < 0) return 1;
        if (over_file && ms == over_ms) {
            if (restore_snapshot(over_file, sf2, no_jit, digest) < 0) return 1;
            printf("restored over at %u ms, to %llu ms\n", ms, (unsigned long long)g_d.ms);
            over_file = 0;
            ms = (unsigned)g_d.ms;
        }
        if (up && ms == up_ms) {
            dos16_key(&g_d, up->code, 0);
            if (up->altgr) dos16_key(&g_d, INPUT_KEY_RIGHTALT, 0);
            if (up->alt) dos16_key(&g_d, INPUT_KEY_LEFTALT, 0);
            if (up->ctrl) dos16_key(&g_d, INPUT_KEY_LEFTCTRL, 0);
            if (up->shift) dos16_key(&g_d, INPUT_KEY_LEFTSHIFT, 0);
            up = 0;
        }
        while (ki < ntyped && ms >= next_ms) {
            struct typed *k = &typed[ki];
            uint32_t rgb = 0;
            unsigned w, h;
            if (k->only == T_UNTIL) {
                int have = picture_px(k->x, k->y, &rgb, &w, &h);
                if (!have || (rgb == k->rgb) == k->neg) { until_open = 1; break; }   // not yet: again next ms
                until_open = 0;
                ki++;
                continue;                             // the next step this millisecond
            }
            if (k->only == T_AT) {
                if (picture_px(0, 0, &rgb, &w, &h)) mouse16_at(&g_d, k->x, k->y, (int)w, (int)h);
            } else if (k->only == T_BTN) {
                mouse16_buttons(&g_d, (unsigned)k->x);
            } else if (k->only == T_DOWN || k->only == T_UP) {
                dos16_key(&g_d, k->code, k->only == T_DOWN);
            } else if (k->only == T_KEY) {
                if (k->shift) dos16_key(&g_d, INPUT_KEY_LEFTSHIFT, 1);
                if (k->ctrl) dos16_key(&g_d, INPUT_KEY_LEFTCTRL, 1);
                if (k->alt) dos16_key(&g_d, INPUT_KEY_LEFTALT, 1);
                if (k->altgr) dos16_key(&g_d, INPUT_KEY_RIGHTALT, 1);
                dos16_key(&g_d, k->code, 1);
                up = k;
                up_ms = ms + 10;
            }
            ki++;
            next_ms = ms + 30;
            break;
        }
        for (const char *p = mouse; *p;) {             // this millisecond's mouse input
            unsigned when;
            int a, b, w, h, n = 0;
            char what[8];
            if (sscanf(p, "%u %7s %n", &when, what, &n) == 2 && when == ms) {
                p += n;
                if (!strcmp(what, "at") && sscanf(p, "%d %d %d %d", &a, &b, &w, &h) == 4) mouse16_at(&g_d, a, b, w, h);
                else if (!strcmp(what, "move") && sscanf(p, "%d %d", &a, &b) == 2) mouse16_move(&g_d, a, b);
                else if (!strcmp(what, "btn") && sscanf(p, "%d", &a) == 1) mouse16_buttons(&g_d, (unsigned)a);
                else if (!strcmp(what, "wheel") && sscanf(p, "%d", &a) == 1) mouse16_wheel(&g_d, a);
            }
            p = strchr(p, ';');
            if (!p) break;
            p++;
        }
        uint32_t still;
        st = dos16_run_ms(&g_d, &still);
        idle += still;
        if (dos16_max_speed(&g_d)) g_d.cycles = DOS16_CYCLES_MAX_FIXED;   // no wall clock to pace to
        if (wf && st == DOS16_RUNNING) fwrite(g_d.audio.frame, sizeof g_d.audio.frame, 1, wf);
        if (every && ppm && (ms + 1) % every == 0) append_frame(ppm, 0);
    }
    if (until_open)                                   // the script stopped there: say so, not a silent short run
        printf("until %d,%d%s%06x never held\n", typed[ki].x, typed[ki].y, typed[ki].neg ? "!=" : "=", typed[ki].rgb);
    if (wf) {                                         // a canonical 16-bit stereo WAV
        uint32_t data = (uint32_t)ftell(wf) - 44, rate = DOS16_AUDIO_RATE;
        uint8_t h[45] = "RIFF....WAVEfmt \x10\0\0\0\x01\0\x02\0........\x04\0\x10\0data....";
        uint32_t riff = data + 36, bps = rate * 4;
        memcpy(h + 4, &riff, 4);
        memcpy(h + 24, &rate, 4);
        memcpy(h + 28, &bps, 4);
        memcpy(h + 40, &data, 4);
        fseek(wf, 0, SEEK_SET);
        fwrite(h, 44, 1, wf);
        fclose(wf);
        printf("sound %s\n", g_d.audio.used ? "used" : "unused");
    }
    if (digest) print_digest("digest");
    if (st == DOS16_RUNNING) printf("running after %u ms\n", max_ms);
    else if (st == DOS16_ENDED) printf("ended %d\n", g_d.exit_code);
    else printf("stopped %s\n", g_d.stop);
    if (last) {
        char lines[1024];
        dos16_last_lines(&g_d, lines, sizeof lines);
        for (char *p = lines, *nl; *p; p = nl + 1) {
            nl = strchr(p, '\n');
            if (!nl) break;
            printf("last %.*s\n", (int)(nl - p), p);
        }
    }
    const struct jit16_stats *js = jit16_stats(&g_d.cpu);
    if (js && jit_stats)
        printf("jit %llu blocks, %llu of %llu instructions translated\n", (unsigned long long)js->blocks,
               (unsigned long long)js->run_insns, (unsigned long long)g_d.cpu.steps);
    if (js && jit_stats)
        printf("jit %llu dispatcher runs, %llu exits chained, indirect %llu in / %llu out\n",
               (unsigned long long)js->runs, (unsigned long long)js->links, (unsigned long long)js->lookup_hit,
               (unsigned long long)js->lookup_miss);
    if (js && jit_stats) printf("jit %llu MOVS copied in one piece\n", (unsigned long long)js->movs);
    if (js && jit_stats)
        printf("jit %llu far transfers in 16-bit protected mode taken in a block, %llu left to the interpreter, "
               "%llu host stubs run in a block\n",
               (unsigned long long)js->far, (unsigned long long)js->far_declined, (unsigned long long)js->far_bop);
    if (js && jit_stats)
        printf("jit %llu segment loads in protected mode loaded by a block (a selector held already not counted), %llu left to the interpreter\n",
               (unsigned long long)js->sreg, (unsigned long long)js->sreg_declined);
    if (js && jit_stats)
        printf("jit %llu dropped by a store, %llu rewritten operands read as they run, %llu stores into code lines kept every block\n",
               (unsigned long long)js->invalidated, (unsigned long long)js->fields, (unsigned long long)js->fields_kept);
    if (js && jit_stats) {                            // what the translator lacks, most often first
        const uint64_t *tabs[2] = { js->callout, js->run_stop };
        for (int t = 0; t < 2; t++) {
            int shown[16], n = 0;
            while (n < 16) {
                int best = -1;
                uint64_t bv = 0;
                for (int k = 0; k < 512; k++) {
                    int dup = 0;
                    for (int m = 0; m < n; m++) dup |= shown[m] == k;
                    if (!dup && tabs[t][k] > bv) { bv = tabs[t][k]; best = k; }
                }
                if (best < 0) break;
                shown[n++] = best;
                printf("jit %s %s%02x %llu\n", t ? "stop" : "callout", best < 256 ? "" : "0f ", best & 0xFF,
                       (unsigned long long)bv);
            }
        }
    }
    printf("ms %llu idle %llu%%\n", (unsigned long long)g_d.ms,
           (unsigned long long)(g_d.ms ? idle * 100 / ((uint64_t)g_d.ms * g_d.cycles) : 0));
    if (g_d.voodoo) voodoo16_settle(&g_d);             // drawn to the end, whichever thread drew it
    if (g_d.voodoo) {                                   // the 3D card's work, and its drawing's cost a pixel
        struct voodoo16_counts vc;
        voodoo16_counts(&g_d, &vc);
        printf("3d %llu frames %llu triangles %llu pixels %.1f cycles a pixel\n", (unsigned long long)vc.swaps,
               (unsigned long long)vc.triangles, (unsigned long long)vc.pixels,
               vc.pixels ? (double)vc.draw_tsc / (double)vc.pixels : 0.0);
    }
    static struct dos16_screen s;
    dos16_snapshot(&g_d, &s);
    if (s.gfx) {
        // A graphics mode: its size, and each --probe "x,y;x,y" pixel as the window would draw it.
        static uint32_t px[DOS16_GFX_MAX];
        vga16_render_gfx(&s, px);
        printf("gfx %s %ux%u %u\n", s.card, s.w, s.h, s.colours);
        if (ppm) append_frame(ppm, !every);
        for (const char *p = probe; *p;) {
            unsigned x, y;
            if (sscanf(p, "%u,%u", &x, &y) != 2) break;
            if (x < s.w && y < s.h) printf("pixel %u %u %06x\n", x, y, (unsigned)px[y * s.w + x]);
            p = strchr(p, ';');
            if (!p) break;
            p++;
        }
        free(img);
        return 0;
    }
    static uint32_t tpx[DOS16_PIX_W * DOS16_PIX_H];
    if ((ppm && !every) || *probe) vga16_render_text(&s, 0, 1, tpx);
    if (*probe) {                                     // a text screen's geometry, and its pixels as the window has them
        printf("text %ux%u cell %u%s\n", s.cols, s.rows, s.char_h, s.dot8 ? " dot8" : "");
        for (const char *p = probe; *p;) {
            unsigned x, y;
            if (sscanf(p, "%u,%u", &x, &y) != 2) break;
            if (x < DOS16_PIX_W && y < DOS16_PIX_H) printf("pixel %u %u %06x\n", x, y, (unsigned)tpx[y * DOS16_PIX_W + x]);
            p = strchr(p, ';');
            if (!p) break;
            p++;
        }
    }
    if (ppm && !every) {                              // a text screen's last picture too, as the window draws it
        FILE *f = fopen(ppm, "wb");
        if (f) {
            fprintf(f, "P6\n%u %u\n255\n", DOS16_PIX_W, DOS16_PIX_H);
            for (unsigned i = 0; i < DOS16_PIX_W * DOS16_PIX_H; i++) {
                uint8_t rgb[3] = { (uint8_t)(tpx[i] >> 16), (uint8_t)(tpx[i] >> 8), (uint8_t)tpx[i] };
                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
        }
    }
    printf("cursor %d %d\n", s.row, s.col);
    if (shape) printf("shape %d %d\n", s.cur_start, s.cur_end);
    for (const char *p = cells; *p;) {
        unsigned r, c;
        if (sscanf(p, "%u,%u", &r, &c) != 2) break;
        if (!s.gfx && r < s.rows && c < s.cols)
            printf("cell %u %u %02x %02x\n", r, c, s.cells[(r * s.cols + c) * 2], s.cells[(r * s.cols + c) * 2 + 1]);
        p = strchr(p, ';');
        if (!p) break;
        p++;
    }
    for (int r = 0; r < (s.gfx ? DOS16_ROWS : s.rows); r++) {
        char line[DOS16_COLS + 1];
        dos16_row_text(&s, r, line, sizeof line);
        if (!line[0]) continue;
        printf("row %d ", r);                          // a character past ASCII as <hh>: 437 is no UTF-8
        for (const char *p = line; *p; p++)
            if ((unsigned char)*p >= 0x80) printf("<%02x>", (unsigned char)*p);
            else putchar(*p);
        putchar('\n');
    }
    free(img);
    return 0;
}

static int info(const char *path) {
    uint32_t size;
    uint8_t *img = slurp(path, &size);
    if (!img) return 1;
    struct mz_image m;
    int err = parse(img, size, path, &m);
    if (err < 0) { printf("error %s\n", mz_strerror(err)); return 1; }
    mz_print_info(&m, img);
    free(img);
    return 0;
}

// A made screen: what the pixel checks look at (dos16_hostcheck.py says which cell is which).
// A powered-on machine's mode 3 with a row of cells written to B800 and the cursor set the BIOS's
// way, snapshotted as the window does: the card's own palette, blink bit and CRTC cursor.
static int render(const char *out) {
    static struct dos16 d;
    static struct dos16_screen s;
    if (dos16_init(&d) < 0) return 1;
    static const uint8_t row0[][2] = { { 'A', 0x1F }, { 0xC4, 0x07 }, { 0xB3, 0x07 }, { 'B', 0x8E }, { 0xDB, 0x4E } };
    for (int i = 0; i < 5; i++) { d.mem[0xB8000 + i * 2] = row0[i][0]; d.mem[0xB8000 + i * 2 + 1] = row0[i][1]; }
    bios16_cursor_set(&d, 1, 0);
    dos16_snapshot(&d, &s);
    static uint32_t px[DOS16_PIX_W * DOS16_PIX_H];
    FILE *f = fopen(out, "wb");
    if (!f) return 1;
    for (unsigned frame = 0; frame < 2; frame++) {          // frame 0: all lit; frame 24: cursor and blink off
        vga16_render_text(&s, frame ? 24 : 0, !frame, px);
        fprintf(f, "P6\n%d %d\n255\n", DOS16_PIX_W, DOS16_PIX_H);
        for (int i = 0; i < DOS16_PIX_W * DOS16_PIX_H; i++) {
            uint8_t rgb[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    return 0;
}

static uint32_t g_seed;
static uint32_t rnd(void) { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 8; }

static int fuzz(const char *path, int n, unsigned seed) {
    uint32_t size;
    uint8_t *img = slurp(path, &size);
    if (!img) return 1;
    g_seed = seed;
    int loaded = 0, ran = 0;
    for (int i = 0; i < n; i++) {
        uint32_t len = rnd() % 4 ? size : rnd() % (size + 1);
        uint8_t *m8 = malloc(len ? len : 1);
        memcpy(m8, img, len);
        for (unsigned k = rnd() % 8 + 1; k && len; k--) m8[rnd() % len] = (uint8_t)rnd();
        // Half the time the header's numbers themselves: sizes, counts and offsets the loader trusts least.
        if (len >= 0x1C && rnd() % 2) { unsigned at = 2 + rnd() % 13 * 2; m8[at] = (uint8_t)rnd(); m8[at + 1] = (uint8_t)rnd(); }
        struct mz_image m;
        if (parse(m8, len, path, &m) == 0) {
            if (dos16_init(&g_d) < 0) return 2;
            if (dos16_load(&g_d, m8, len, &m, "C:\\FUZZ.EXE", "a b") == 0) {
                loaded++;
                enum dos16_state st = DOS16_RUNNING;
                for (int ms = 0; ms < 8 && st == DOS16_RUNNING; ms++) st = dos16_run_ms(&g_d, 0);
                if (st != DOS16_RUNNING) ran++;
                static struct dos16_screen s;
                dos16_snapshot(&g_d, &s);
            }
        }
        free(m8);
    }
    printf("fuzz %d loaded %d ended %d\n", n, loaded, ran);
    free(img);
    return 0;
}

int voodoo_cases(void);                                 // voodoo_cases.c: the number of cases that failed
int voodoo_replay(const char *path, int split);         // voodoo_cases.c: 0, or 1 the file unreadable

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "real")) { real_cases(); return g_fails ? 1 : 0; }
    if (argc >= 2 && !strcmp(argv[1], "voodoo")) return voodoo_cases() ? 1 : 0;
    if ((argc == 3 || argc == 4) && !strcmp(argv[1], "voodoo-replay"))
        return voodoo_replay(argv[2], argc == 4 && !strcmp(argv[3], "--split"));
    if (argc == 3 && !strcmp(argv[1], "mz")) return info(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "run")) return run_file(argc, argv);
    if (argc == 3 && !strcmp(argv[1], "render")) return render(argv[2]);
    if (argc == 5 && !strcmp(argv[1], "fuzz")) return fuzz(argv[2], atoi(argv[3]), (unsigned)atoi(argv[4]));
    fprintf(stderr, "usage: dos16_check real | voodoo | mz FILE | run FILE [TAIL] [--keys T] [--at MS] [--ms MAX] [--c DIR] [--ppm F [--every MS]] | "
                    "render OUT | fuzz FILE N SEED\n");
    return 2;
}
