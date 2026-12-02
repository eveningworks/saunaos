// dos16.h -- a DOS machine on w16's CPU (docs/design/dos-design.md): the
// first megabyte at linear 0 of the arena, a vector table the program can
// hook, the BIOS (bios16.c) and DOS (dos16.c) serviced in C through BOP stubs
// in the BIOS segment, and the text screen drawn from B800 (vga16.c).
//
// None of it knows a window: w16's DOS window (dosapp16.c) runs the CPU on a
// thread and draws snapshots, and the host check runs the same machine
// headless (tools/hostchecks/dos16_hostcheck.py).
#ifndef W16_DOS16_H
#define W16_DOS16_H

#include <stdint.h>
#include "cpu16.h"
#include "mz.h"

// The first megabyte, as a PC's.
#define DOS16_IVT        0x0000u     // 256 far pointers
#define DOS16_BDA_SEG    0x0040u     // the BIOS data area
#define DOS16_FIRST_MCB  0x0100u     // DOS's memory starts here: everything below is the IVT, BDA and DOS's data
#define DOS16_MEM_TOP    0xA000u     // 640 KiB: the first paragraph past conventional memory
#define DOS16_TEXT_SEG   0xB800u     // colour text mode's page 0
#define DOS16_BIOS_SEG   0xF000u     // the stubs every default vector points at
#define DOS16_MEM_SIZE   0x110000u   // the first megabyte and the HMA: what real mode can address with A20 on

// The text screen: 80x25 cells of character and attribute.
#define DOS16_COLS 80
#define DOS16_ROWS 25

// The BOP numbers (cpu16.h's cpu16_bop_fn) the BIOS segment's stubs use.
enum {
    DOS16_BOP_INT = 0x01,    // C4 C4 01 nn CF: interrupt nn's default handler, then IRET
    DOS16_BOP_CPM = 0x02,    // the CP/M entry a PSP's CALL 5 reaches
};

// A DOS run's end, for the window and the host check.
enum dos16_state { DOS16_RUNNING, DOS16_ENDED, DOS16_STOPPED };

struct dos16 {
    struct cpu16 cpu;
    uint8_t *mem;               // linear 0: the arena's first byte (lin16.c)
    uint16_t psp;               // the running program's PSP segment
    uint8_t break_check;        // INT 21h 33h's Ctrl-Break flag (kept; nothing raises Ctrl-Break yet)
    enum dos16_state state;
    int exit_code;              // INT 21h 4Ch's AL; 0 for INT 20h and 21h/00h
    char stop[160];             // DOS16_STOPPED: why, with CS:IP
};

// A snapshot of the screen as the program left it after a slice: what the
// window draws, copied out so the CPU thread never shares a buffer with it.
struct dos16_screen {
    uint8_t cells[DOS16_COLS * DOS16_ROWS * 2];
    uint8_t row, col;           // the cursor (BDA 40:50)
    uint8_t cur_start, cur_end; // its scan lines (BDA 40:60), in a 16-line cell
};

// Reserve the arena (once) and build a powered-on machine: the IVT with a stub
// per vector, the BDA, mode 3's empty screen, and one free memory block. 0, or -1.
int dos16_init(struct dos16 *d);
// Load a program as COMMAND.COM's EXEC would: its environment and PSP, the image
// (an MZ file's relocations applied), and the registers DOS starts one with.
// `dos_path` is its full DOS name (C:\HELLO.COM), `tail` the command line after
// it. 0, or -1 with d->stop saying why.
int dos16_load(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m,
               const char *dos_path, const char *tail);
// Run at most `n` instructions; the state says whether the program is still running.
enum dos16_state dos16_run(struct dos16 *d, uint64_t n);
void dos16_snapshot(const struct dos16 *d, struct dos16_screen *s);
// The cell text of row `r` as CP437 bytes, trailing blanks dropped -- the host check's view.
void dos16_row_text(const struct dos16_screen *s, int r, char *out, unsigned cap);

// bios16.c: the vector table, the BDA, and the BIOS services DOS's console uses.
void bios16_init(struct dos16 *d);
int bios16_int(struct dos16 *d, uint8_t n);      // a default vector's service; 0, or -1 with a fault set
void bios16_tty(struct dos16 *d, uint8_t ch);    // INT 10h 0Eh: the character at the cursor, then advance
// The service's result in the FLAGS the stub's IRET restores, as well as in the live ones.
void bios16_ret_flag(struct dos16 *d, uint16_t flag, int on);

// dos16.c: INT 20h and INT 21h.
int dos16_int21(struct dos16 *d);
void dos16_exit(struct dos16 *d, int code);

// vga16.c: the screen as 720x400 pixels -- 9x16 cells, CP437 from the VGA's
// font (vgafont16.c), the 16 colours, and the blinking attributes and cursor
// as they are on `frame` (a count at the VGA's 70 Hz: the cursor blinks every
// 16 frames, blinking text every 32).
#define DOS16_PIX_W (DOS16_COLS * 9)
#define DOS16_PIX_H (DOS16_ROWS * 16)
void vga16_render_text(const struct dos16_screen *s, unsigned frame, uint32_t *px);
extern const uint8_t vga16_font[256 * 16];

#endif
