// dos16.h -- a DOS machine on w16's CPU (docs/design/dos-design.md): the
// first megabyte at linear 0 of the arena, a vector table the program can
// hook, the BIOS (bios16.c) and DOS (dos16.c) serviced in C through BOP stubs
// in the BIOS segment, and a VGA (vgacard16.c) drawn once a frame (vga16.c).
//
// None of it knows a window: w16's DOS window (dosapp16.c) runs the CPU on a
// thread and draws snapshots, and the host check runs the same machine
// headless (tools/hostchecks/dos16_hostcheck.py).
#ifndef W16_DOS16_H
#define W16_DOS16_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "cpu16.h"
#include "mz.h"
#include "media/uadpcm.h"

// The first megabyte, as a PC's.
#define DOS16_IVT        0x0000u     // 256 far pointers
#define DOS16_BDA_SEG    0x0040u     // the BIOS data area
#define DOS16_FIRST_MCB  0x01C0u     // DOS's memory starts here: everything below is the IVT, BDA and DOS's data
#define DOS16_MEM_TOP    0xA000u     // 640 KiB: the first paragraph past conventional memory
#define DOS16_GFX_SEG    0xA000u     // the EGA/VGA graphics modes' window
#define DOS16_TEXT_SEG   0xB800u     // colour text mode's page 0, and the CGA graphics modes' memory
#define DOS16_BIOS_SEG   0xF000u     // the stubs every default vector points at
#define DOS16_MEM_SIZE   0x110000u   // the first megabyte and the HMA: what real mode can address with A20 on
#define DOS16_VRAM       (8u << 20)  // the SVGA's video memory (vbe16.c): A000's window and the linear frame buffer
#define VOODOO16_WINDOW  (16u << 20) // a 3D card's memory window (voodoo16.c): registers, frame buffer, textures

// The text screen: 80x25 cells of character and attribute, mode 3's -- and up to DOS16_ROWS_MAX rows
// when a program loads a shorter font (80x50 with the 8x8, 80x28 with the 8x14) into the VGA's 400 lines.
#define DOS16_COLS 80
#define DOS16_ROWS 25
#define DOS16_ROWS_MAX 60

// DOS's own data below the first MCB (0080:0000 up): what INT 21h hands out pointers to. MEM sizes
// IO.SYS as 0070h up to this segment (52h's ES) and MSDOS as this segment up to the first MCB, so it
// must lie between the two: at 0050h, the BDA's DOS area, IO came out negative, about 1,024K.
#define DOS16_DATA_SEG   0x0080u
// IO.SYS's 0070h: the IRET that INT 1, 3 and 4 point at, as MS-DOS's MSINIT sets them (dos_data_init()).
#define DOS16_IO_SEG     0x0070u
#define DOS16_INTRET_OFF 0x0080u
enum {
    DOS16_DBCS_OFF = 0x0000,    // the DBCS lead-byte table: empty (a 0000h end mark)
    DOS16_UPPER_OFF = 0x0010,   // 65h 02h/04h: the uppercase table, a count word then 128 bytes for 80h-FFh
    DOS16_TERM_OFF = 0x00A0,    // 65h 05h: the filename terminators
    DOS16_COLLATE_OFF = 0x00C0, // 65h 06h: the collating sequence, a count word then 256 bytes
    DOS16_CASEMAP_OFF = 0x01C6, // the country information's case map: a far routine
    DOS16_SDA_OFF = 0x01D0,     // 5D06h: the swappable data area, 20h bytes: the critical-error flag, then
    DOS16_INDOS_OFF = 0x01D1,   // 34h's InDOS flag, ..., the DTA, the PSP, the drive, BREAK (dos16.c's SDA_*)
    // 52h: the list of lists (its first MCB's segment at -2), at 26h of the segment 52h answers, as
    // MS-DOS's lies at 26h of its data segment -- WIN386 finds it there and ignores BX.
    DOS16_LOL_OFF = 0x0206,
    DOS16_CON_OFF = 0x0290,     // the CON and CLOCK$ device headers the NUL header chains to
    DOS16_CLOCK_OFF = 0x02A2,
    DOS16_MSCD_OFF = 0x02B4,    // MSCDEX's CD-ROM device header, MSCD001 (cdrom16.c)
    DOS16_MEDIA_OFF = 0x02CA,   // the media descriptor byte 1Bh and 1Ch point at: F8h, a fixed disk
    // The system file table as MS-DOS lays it out: a block of 5 in DOS's data, then FILES= less 5, each
    // a header (the next block's far address, the count) and 3Bh-byte entries (dos16.c's sft_mirror()).
    DOS16_SFT_OFF = 0x0300,
    DOS16_SFT2_OFF = 0x0430,
    // 1Ah of the list of lists: the FCBs' own SFT block, a header with no entries (fcb16.c keeps FCBs in
    // C). SHARE's VxD walks it at Windows' exit; a pointer at anything else ran it off the HMA, a ring-0
    // page fault that halted WIN386 on its way back to DOS.
    DOS16_FCBS_OFF = 0x09FA,
    DOS16_CDS_OFF = 0x0A00,     // the current directory structure: LASTDRIVE (Z:) entries of 58h bytes
    // The mouse driver's state of the running virtual machine while Windows' enhanced mode runs (mouse16.c):
    // data WIN386 was asked to keep a copy of per machine, so nothing else may lie in it.
    DOS16_MOUSE_OFF = 0x12F0,
    DOS16_DATA_END = 0x1400,
};
enum { DOS16_FILES = 30, DOS16_SFT_ENTRY = 0x3B, DOS16_CDS_ENTRY = 0x58 };
// SHELL: COMSPEC's Z:\COMMAND.COM, which no folder holds, opened to be read -- command16_image()'s bytes,
// `fh` the position. Windows' WINOLDAP opens it before it starts a DOS prompt in a virtual machine.
enum { DOS16_SFT_FREE, DOS16_SFT_AUX, DOS16_SFT_CON, DOS16_SFT_PRN, DOS16_SFT_FILE, DOS16_SFT_SHELL };

// The BOP numbers (cpu16.h's cpu16_bop_fn) the BIOS segment's stubs use.
enum {
    DOS16_BOP_INT = 0x01,    // C4 C4 01 nn CF: interrupt nn's default handler, then IRET
    DOS16_BOP_CPM = 0x02,    // the CP/M entry a PSP's CALL 5 reaches
    DOS16_BOP_SHELL = 0x03,  // C4 C4 03 nn: COMMAND.COM's stub asking the shell in the host (command16.c)
    DOS16_BOP_MOUSE = 0x04,  // C4 C4 04 nn: the mouse's IRQ 12 stub asking which handler to call (mouse16.c)
    DOS16_BOP_DPMI = 0x05,   // C4 C4 05 nn: the DPMI host's entry points, in either mode (dosdpmi16.c)
    DOS16_BOP_PMVEC = 0x06,  // C4 C4 06 nn: protected mode's default handler for vector nn
    DOS16_BOP_RMCB = 0x07,   // C4 C4 07 nn: real-mode callback nn
    DOS16_BOP_PMEXC = 0x08,  // C4 C4 08 nn: exception nn's default handler, which ends the program
    DOS16_BOP_XMS = 0x09,    // C4 C4 09 00: the XMS driver's entry (xms16.c)
    DOS16_BOP_CTRLC = 0x0A,  // C4 C4 0A: where a program's INT 23h returns to (dos16.c's ctrlc_ret())
    DOS16_BOP_CRIT = 0x0B,   // C4 C4 0B: where INT 24h returns to (dos16.c's crit_ret())
    DOS16_BOP_EMM = 0x0C,    // C4 C4 0C CB: our EMM386's way in and out of V86 mode for Windows (dosmach16.c)
    DOS16_BOP_VIDEO = 0x0D,  // C4 C4 0D nn: INT 10h's guest half asking what a mode set clears and loads (bios16.c)
};

// THE MACHINE A PROGRAM'S SETTINGS CHOOSE (dos16_set_machine(), after dos16_init()): the sound card --
// DOSBox's set, each answering as that card did -- how much memory above the first megabyte XMS, DPMI
// and EMS may draw from the arena together, the memory manager (EMM386 with or without EMS, or HIMEM),
// the processor and the 3D card.
enum dos16_card { DOS16_CARD_SB16, DOS16_CARD_SBPRO2, DOS16_CARD_SB2, DOS16_CARD_ADLIB, DOS16_CARD_SPEAKER };
// The memory manager, as CONFIG.SYS loaded one: EMM386 gives EMS (ems16.c) and, with NOEMS too, runs DOS
// in V86 mode (cpu16's `v86`), where DOS/32A and PMODE/W ask the DPMI host; HIMEM alone leaves real mode.
// NODPMI is HIMEM with no DPMI host either, as real DOS had none: INT 2Fh 1687h unanswered, so a DOS
// extender switches to protected mode by itself, at ring 0 -- 3dfx's glide2x.ovl loads only so.
enum dos16_manager { DOS16_EMM386, DOS16_NOEMS, DOS16_HIMEM, DOS16_NODPMI };
// The processor: a 486 unless the program is set to a 386 (cpu16.h's cpu386).
enum dos16_cpu { DOS16_CPU_486, DOS16_CPU_386 };
// The 3D card on the PCI bus beside the VGA: none, or a 3dfx Voodoo Graphics (voodoo16.c).
enum dos16_3d { DOS16_3D_NONE, DOS16_3D_VOODOO };
// The second sound card, beside the first: none, or a Gravis Ultrasound (gus16.c).
enum dos16_sound2 { DOS16_SOUND2_NONE, DOS16_SOUND2_GUS };
// The video card: IBM's VGA with our VESA BIOS, or a Tseng ET4000 -- the same VGA and VESA BIOS, plus
// the ET4000's own registers and 256-colour modes, which Windows 3.11's SVGA256.DRV drives (et4k16.c).
enum dos16_video { DOS16_VIDEO_VGA, DOS16_VIDEO_ET4000 };
struct dos16_machine {
    uint8_t card;               // enum dos16_card
    uint8_t manager;            // enum dos16_manager
    uint32_t mem_mb;            // extended memory, XMS + DPMI + EMS together
    uint8_t cpu;                // enum dos16_cpu
    uint8_t card3d;             // enum dos16_3d
    uint8_t video;              // enum dos16_video
    uint8_t sound2;             // enum dos16_sound2
};
#define DOS16_MEM_MB_DEFAULT 16u

// What a program used, for its last-run record (w16prefs.h's `used` lines): each kind once, in the
// order first seen -- a video mode once per mode -- and the memory kinds' peaks (dos16_used()).
enum dos16_use { DOS16_USE_MODE, DOS16_USE_SPEAKER, DOS16_USE_SB, DOS16_USE_FM, DOS16_USE_MIDI, DOS16_USE_MOUSE,
                 DOS16_USE_CDAUDIO, DOS16_USE_DPMI, DOS16_USE_XMS, DOS16_USE_EMS,   // these three the memory kinds
                 DOS16_USE_GUS };   // a new kind goes at the END: a snapshot holds the numbers
enum { DOS16_EXT_DPMI, DOS16_EXT_XMS, DOS16_EXT_EMS, DOS16_EXT_KINDS };   // the memory kinds, in that order
#define DOS16_USES (0x80 + 0x50 + DOS16_USE_EMS)   // more than one machine has; a snapshot's layout, so it stays

// The mouse's IRQ 12 handler, guest code in the BIOS segment (bios16_init()), and the routine WIN386's mouse
// device calls with a windowed DOS box's mouse; the startup structure that asks for a copy of
// DOS16_MOUSE_OFF per virtual machine. THE HANDLERS THEY CALL ARE PUT ON THE CALLER'S STACK, never in a
// variable of theirs: WIN386 may switch virtual machines between the host call and the far call.
#define DOS16_MOUSE_STUB 0x0720u
#define DOS16_MOUSE_CALLOUT 0x08A0u         // past dosmach16.c's EMM_SWITCH
#define DOS16_MOUSE_SIS  0x08E0u
// Where a program's INT 23h handler returns: its BOP judges IRET, RETF with CF clear and RETF with CF set.
// The two bytes before it are the guest's own INT 23h, which DOS runs rather than the host raising it: a V86
// monitor must see the instruction to reflect it (cpu16.h's vm).
#define DOS16_CTRLC_STUB 0x077Au
#define DOS16_CRIT_STUB  0x077Fu    // ...and INT 24h's, its reply in AL, INT 24h before it the same way
#define DOS16_INT09_STUB 0x070Eu    // INT 09h's handler: its BOP, then INT 1Bh when the BOP set CF (Ctrl+Break)

// A DOS run's end, for the window and the host check.
enum dos16_state { DOS16_RUNNING, DOS16_ENDED, DOS16_STOPPED };

// The speed: instructions per emulated millisecond (DOSBox's "cycles"; 3000 is its real-mode
// default, about a 386SX at 16 MHz). AUTO is DOSBox's `cycles=auto`: that for real mode, and as fast as
// the host goes while a DPMI program runs -- a protected-mode game was written for a 386 or better. Ours
// besides: a real-mode program that spends its time in 32-bit instructions gets a 486's (auto_look()).
// "As fast as the host goes" is the window's to measure (dosapp16.c sets d->cycles a millisecond at
// a time); a machine with no wall clock, the host check, runs MAX at DOS16_CYCLES_MAX_FIXED.
#define DOS16_CYCLES_DEFAULT 3000u
#define DOS16_CYCLES_386CODE 26800u         // a 486DX2 at 66 MHz, w16prefs.c's
#define DOS16_CYCLES_MIN 100u
#define DOS16_CYCLES_MAX 2000000u
#define DOS16_CYCLES_MAX_FIXED 100000u
enum dos16_speed { DOS16_SPEED_AUTO, DOS16_SPEED_FIXED, DOS16_SPEED_MAX };

// One 8259 interrupt controller (pc16.c). The AT's two: the master's IRQ 0-7, the slave's 8-15
// cascaded into the master's IRQ 2.
struct pc16_8259 {
    uint8_t irr, isr, imr, base;
    uint8_t icw_step, icw4, read_isr;
};
struct pc16_pic {
    struct pc16_8259 m, s;
};

// One of the 8254's counters (pc16.c), counting at 1.193182 MHz from when its count was written.
struct pc16_pit {
    uint32_t reload;            // 1-65536 (a written 0 is 65536)
    uint8_t mode, access;       // the control word's mode (0-5) and access (1 low, 2 high, 3 both)
    uint8_t lo_next, wlo_next;  // reading, writing: the low byte of a word comes next
    uint8_t latched;
    uint8_t wlo;                // a word's low byte, written
    uint16_t latch;
    uint64_t start_ns;          // when counting began, in emulated time
    uint64_t gate_low_ns;       // counter 2: when port 61h's gate last went low (mode 0 pauses there)
    uint64_t fired;             // counter 0: the periods whose IRQ 0 has been raised
    uint8_t unloaded;           // a control word written, its count not yet: counter 0 raises no IRQ 0
};

// The 8042 keyboard controller (pc16.c): the bytes the keyboard and the PS/2 mouse on its auxiliary
// port sent, port 60h's one output buffer.
#define PC16_KBQ 64
#define PC16_AUXQ 96
struct pc16_kbc {
    uint8_t q[PC16_KBQ];
    unsigned head, n;
    uint8_t aq[PC16_AUXQ];      // the mouse's bytes (mouse16.c's packets and replies)
    unsigned ahead, an;
    uint8_t out, obf;           // port 60h's byte, and whether it is unread (64h bit 0)
    uint8_t out_aux;            // ...and whether it came from the mouse (64h bit 5, IRQ 12)
    uint64_t ready_ns;          // the next byte reaches the output buffer no sooner (emulated ns)
    uint8_t cmd;                // a controller command (64h) waiting for its byte at 60h
    uint8_t kbd_cmd;            // a keyboard command (60h) waiting for its argument
    uint8_t cmd_byte;           // the controller's command byte (20h reads it, 60h writes it)
    uint8_t reply, has_reply;   // a controller command's answer, ahead of the keyboard's bytes
    uint8_t port61;
};

// The VGA's frame (port 3DAh's retrace, the display start's latch): 70 a second, its last 1.1 ms the
// vertical retrace.
#define DOS16_FRAME_NS 14285714u
#define DOS16_VRETRACE_NS 1100000u

// A register the CRTC takes once a frame, at a boundary: what a program wrote last before the boundary
// the picture passed most recently is shown, whatever it wrote since (vgacard16.c's latched()).
struct vga16_latch {
    uint64_t epoch, prev_epoch;              // the boundaries `before` and `prev` were taken at; UINT64_MAX: none
    uint32_t before, prev;                   // the value as each found it (a picture in the retrace asks one back)
};

// The VGA (vgacard16.c): its registers as a program programs them, and its 256 KiB as four planes.
// CHAINED MODES ARE PLAIN MEMORY: text and CGA modes at B800 and mode 13h at A000 live in the arena
// and are drawn from it; only while a mode is PLANAR (EGA's 16 colours, mode X) is A000's window the
// CPU's mmio window, its bytes these planes behind the latches. Switching between the two copies the
// picture across (mode 13h's byte a is plane a & 3, offset a >> 2).
struct vga16 {
    uint8_t misc;
    uint8_t seq_i, seq[5];
    uint8_t gc_i, gc[9];
    uint8_t crtc_i, crtc[0x19];
    uint8_t attr_i, attr_data, attr[0x15];   // attr_data: 3C0h's flip-flop expects a value next
    uint8_t dac[256][3];                     // 6 bits a component
    uint8_t pel_mask, dac_w, dac_r, dac_c, dac_reading;
    uint8_t dac_part[3];
    uint8_t latch[4];
    uint8_t planar;                          // A000 the mmio window: 1 a graphics mode's planes, 2 text mode's plane 2, 3 odd/even's text (vgacard16.c)
    uint8_t chained;                         // the picture is a chained one's (13h), its bytes in A000's own memory, not the planes
    struct vga16_latch start_l, pan_l;       // the display start (retrace's start) and panning (its end)
    // The ET4000's own registers (et4k16.c), there only on that card: 3BFh and 3D8h (the key), 3CDh's
    // banks (write in bits 0-3, read in 4-7), CRTC 30h-3Fh, the sequencer's 06h-07h, the attribute
    // controller's 16h -- and how A000 reaches video memory now (enum in et4k16.c).
    struct { uint8_t herc, mode_ctl, bank, crtc[16], seq6, seq7, attr16, window; } et;
    uint8_t planes[4][65536];
};

// The SVGA past the VGA (vbe16.c): a VESA mode, and the S3 Trio's extended CRTC registers that VBE's
// protected-mode interface writes -- CR6Ah the 64 KiB bank A000's window shows, CR69h the display
// start's bits 16-20 (the VGA's 0Ch and 0Dh the rest, in dwords). A packed mode's pixels are video
// memory itself, plain memory at A000 and at the linear frame buffer; the planar 6Ah (VESA's 102h)
// is the VGA's.
struct vbe16 {
    uint16_t mode;              // the VESA mode set (100h...), 0 while a BIOS mode is
    uint16_t w, h;
    uint8_t bpp;                // 4 (6Ah), 8, 15, 16, 24 or 32
    uint8_t lfb;                // 4F02h asked for the linear frame buffer (BX bit 14)
    uint8_t dac8;               // 4F08h: the DAC takes 8 bits a component, not 6
    uint8_t bank;               // CR6Ah
    uint8_t start_hi;           // CR69h
    uint32_t pitch;             // bytes a scan line (4F06h)
};

// The two 8237 DMA controllers (dma16.c): channels 0-3 move bytes, 4-7 words (4 is the cascade).
// A word channel's address and count are in words, its page register's bit 0 ignored.
struct pc16_dma_ch {
    uint16_t base_addr, base_count;   // what the program wrote: auto-init reloads them
    uint16_t addr, count;             // the current address, and the transfers left less one
    uint8_t page;
    uint8_t mode;                     // the mode register: bit 4 auto-init, bit 5 down, bits 2-3 the direction
    uint8_t masked;
};
struct pc16_dma {
    struct pc16_dma_ch ch[8];
    uint8_t ff[2];                    // each controller's byte flip-flop: the high byte comes next
    uint8_t status[2];                // its channels' terminal counts (bits 0-3), cleared by a read
};

// The Sound Blaster 16 (sb16.c): the DSP at 22xh, the CT1745 mixer at 224h/225h, the OPL3 at
// 388h-38Bh and 220h-223h, and the MPU-401 at 330h, as BLASTER=A220 I7 D1 H5 P330 T6 says. A
// transfer's samples are taken from DMA as emulated time passes and kept, decoded, for audio16.c to
// play; MIDI, from the MPU-401 or the DSP, goes to a SoundFont synth (media/umidi.h).
#define SB16_BLASTER "A220 I7 D1 H5 P330 T6"   // the environment's word for the five below (an SB16's)
#define SB16_IRQ   7
#define SB16_DMA8  1
#define SB16_DMA16 5
#define SB16_MPU   0x330
#define SB16_RING  512                // decoded frames kept: more than any one millisecond takes
struct uopl;
struct umidi;
struct sb16 {
    // The DSP's command interface.
    uint8_t reset;                    // 226h's bit 0 as last written
    uint8_t out[64];                  // bytes for 22Ah to give
    unsigned out_head, out_n;
    uint8_t cmd, need, nargs, args[4];   // a command waiting for `need` argument bytes
    uint8_t test;                     // E4h's register
    uint8_t speaker;                  // D1h/D3h, as D8h reports
    uint8_t busy;                     // 22Ch's read count: busy for 8 reads of each 16
    uint8_t time_const;
    uint32_t rate;                    // frames a second, from 40h or 41h/42h
    uint16_t block;                   // 48h's size less one: the high-speed and auto-init commands' block
    uint8_t irq8, irq16;              // an interrupt raised and not yet acknowledged (mixer 82h)
    int16_t dac;                      // 10h's direct sample, held

    // A transfer: the DSP takes `units` (bytes, or words for 16 bits) a frame from its DMA channel.
    // It plays from emulated `start_ns` (frame `pos0`) until `stop_ns`; a pause, a stall or a new
    // transfer starts a new stretch, so frames rendered late still play what was playing then.
    uint8_t on;                       // a transfer started and not ended
    uint8_t paused, stalled;          // D0h/D5h; the DMA channel could not deliver
    uint8_t bits16, stereo, sign, autoinit, record, exit_auto;
    uint8_t silent;                   // 80h's silence: nothing to hear
    uint8_t nodma;                    // 80h: no data at all, only the time and the interrupt
    uint8_t dma;                      // its channel
    uint32_t xrate;                   // frames a second taken from DMA (ADPCM packs several to a byte)
    uint32_t left;                    // transfers (bytes or words) left in this block
    uint32_t block_len;               // transfers a block, for auto-init's next
    uint64_t start_ns, stop_ns;
    uint64_t pos0;
    uint64_t made;                    // frames taken so far (the ring's write index)
    // The stretch before this one, for frames of its time rendered after it ended.
    uint64_t prev_start, prev_stop, prev_pos0;
    uint32_t prev_xrate;
    uint8_t prev_audible;
    uint8_t pend[4], npend;           // a frame's units taken before the channel ran dry
    // ADPCM: a byte taken a time, decoded into `per` frames; a transfer "with reference" takes its
    // first byte as the decoder's start. The decoder runs on across transfers until a DSP reset.
    uint8_t adpcm;                    // the codes' width, 4, 3 (2.6) or 2; 0 for PCM
    uint8_t adpcm_ref;                // the next byte taken is the reference
    uint8_t aq[4], aq_n, aq_i;        // a byte's samples, and how many of them have played
    struct uadpcm_ct ct;
    int16_t ring[SB16_RING][2];

    // The mixer.
    uint8_t mix_i, mix[256];

    // The OPL3's address latch and its two timers (80 and 320 microseconds a count), on emulated time.
    uint16_t opl_reg;
    uint8_t opl_used;                 // a program wrote to it: the chip is rendered
    uint8_t t_count[2], t_ctl, t_flags;
    uint64_t t_start[2];
    struct uopl *opl;

    // MIDI out. The MPU-401 answers its commands in "intelligent" mode -- each acknowledged, ACh's
    // version and ADh's revision -- but plays only in UART mode (3Fh), where its data port is MIDI;
    // the DSP's 34h-37h make 22Ch MIDI until a DSP reset, and 38h sends one byte.
    uint8_t mpu_uart;
    uint8_t mpu_q[16], mpu_head, mpu_n;   // bytes for 330h to give
    uint8_t dsp_uart;                 // the DSP's MIDI UART mode
    uint8_t midi_used;                // a byte reached the synth: it is rendered
    uint8_t midi_failed;              // no SoundFont would load: said once, then MIDI is dropped
    const char *midi_sf2;             // the bank (NULL: the system's), for the host check: set after dos16_init()
    struct umidi *midi;

    // WHAT THE MIDI SYNTH WAS LAST TOLD, for a snapshot to tell a new one (dossnap16.h): the synth
    // cannot save its own state (the OPL3 can: uopl_save()). Per channel its program, each controller
    // written (and which), and its pitch bend, read off the byte stream with its running status. A note
    // sounding when the snapshot was taken is not among them: it starts again silent.
    uint8_t midi_prog[16], midi_cc[16][128], midi_ccset[16][16], midi_bend[16][2];
    uint16_t midi_progset, midi_bendset;
    // ...and its registered parameters 0-4 (bend range, fine and coarse tuning, ...) as Data Entry set
    // them: the controllers alone say only the last one's value. `midi_nrpn` a channel last chose an NRPN.
    uint8_t midi_rpn[16][5][2], midi_rpnset[16][5];
    uint16_t midi_nrpn;
    uint8_t midi_st, midi_d[2], midi_nd;
};

// What the machine sounds like (audio16.c): each emulated millisecond rendered as 48 stereo frames at
// 48 kHz -- the PC speaker, the Sound Blaster's samples and the OPL3 mixed -- caught up to the
// present before any write that changes one of them, so a change lands within a frame.
#define DOS16_AUDIO_RATE 48000u
#define DOS16_AUDIO_MS_FRAMES (DOS16_AUDIO_RATE / 1000u)
struct dos16_audio {
    uint8_t used;                     // a program has driven a sound device: the window opens a stream
    unsigned done;                    // frames of this millisecond rendered
    uint64_t at_ns;                   // the speaker integrated up to here
    int64_t spk_acc;                  // its level times nanoseconds, this frame so far
    int32_t spk_in, spk_out;          // the DC blocker's last input and output
    int16_t frame[DOS16_AUDIO_MS_FRAMES * 2];   // the millisecond just run, left then right
};

struct dos16_shell;

// The mouse driver (mouse16.c), MS MOUSE.COM's INT 33h and the PS/2 BIOS's INT 15h C2h, in the host;
// and the PS/2 mouse itself, at the 8042's auxiliary port. Positions are the driver's VIRTUAL
// screen's (640 wide; a 320-pixel mode's x is doubled, a text cell is 8x8). A program's handlers run
// from the IRQ 12 stub in the BIOS segment.
struct dos16_vscreen {          // a mode's virtual screen, and the shifts from a position to a pixel or a cell
    uint8_t text;
    uint8_t xshift, yshift;
    int16_t w, h;
};
struct dos16_mouse {
    uint8_t used;               // a program reset the driver: the window hides the desktop's pointer
    uint8_t disabled;           // 1Fh
    uint16_t owner;             // the PSP that installed a handler: its end removes them
    int16_t show;               // 0 shown, below 0 hidden (01h/02h)
    int16_t x, y, minx, maxx, miny, maxy;
    int16_t fx, fy;             // what mickeys moved short of a whole position, in 1/8 mickeys
    uint8_t buttons;            // bit 0 left, 1 right, 2 middle
    uint16_t presses[3], releases[3];
    int16_t press_x[3], press_y[3], rel_x[3], rel_y[3];
    int16_t mick_x, mick_y;     // since the last 0Bh
    int16_t raw_x, raw_y;       // running counts, for a handler's SI and DI
    uint16_t ratio_x, ratio_y;  // mickeys per 8 positions (0Fh)
    uint16_t sens_x, sens_y, dspeed;   // 1Ah's numbers, 1-100 (50 is 1:1), as 1Bh reports them
    uint16_t dthresh;           // 13h's threshold, mickeys a second: faster doubles the cursor's motion
    uint64_t move_ms;           // emulated time of the last relative motion, for its speed
    uint16_t mask, h_off, h_seg;       // 0Ch's handler
    struct { uint16_t mask, off, seg; } alt[3];   // 18h's, each for a Shift/Ctrl/Alt combination
    uint16_t events;            // conditions since a handler last ran (0Ch's bits)
    uint8_t text_hw;            // 0Ah's type: 1 the hardware cursor
    uint8_t hw_start, hw_end;   // its scan lines, as INT 10h 01h takes them
    uint16_t scr_mask, cur_mask;       // 0Ah's software text cursor
    int16_t hot_x, hot_y;
    uint16_t gmask[32];         // 09h's graphics cursor: the screen mask, then the cursor mask
    int16_t excl[4];            // 10h's area, x1 y1 x2 y2; excl_on while it is in force
    uint8_t excl_on;
    uint16_t page, language;    // 1Dh, 22h
    // CuteMouse's WheelAPI: on once a program asks 11h, off at 00h's reset.
    uint8_t wheel_api;
    int16_t wheel;              // notches since a program last read them, + toward the user
    // INT 15h C2h's handler, and the packet the BIOS's IRQ 12 is gathering from port 60h for it.
    uint16_t ps2_off, ps2_seg;
    uint8_t pkt[3], pkt_n;
    uint16_t ps2_owner;         // the PSP that set the handler
    uint8_t ps2_deaf;           // C200h turned reporting off: under WIN386 the mouse itself stays on
    uint8_t win_arrow;          // Windows shows its arrow over this DOS box's window: no cursor of ours
    uint8_t centre;             // a mode set before the screen was this machine's: ps2_px, ps2_py wait for it

    // EVERYTHING ABOVE IS THE RUNNING PROGRAM'S, one per virtual machine under WIN386 (mouse16.c's vm_in());
    // from here down it is the machine's one mouse, and the window's.

    // The PS/2 mouse: reporting on, its rate, resolution and scaling -- set by INT 15h C2h or by a
    // program's own commands through the 8042 (D4h) -- and a command waiting for its argument.
    uint8_t ps2_on, ps2_rate, ps2_res, ps2_scale, ps2_cmd;
    uint8_t held;               // the buttons held, as `buttons` numbers them
    uint16_t warps;             // 04h's moves, counted for the window
    // Where the window's pointer last was, in the virtual screen's pixels: an unlocked pointer's PS/2
    // counts are its motion there. The screen's middle after a mode set, where Windows puts its arrow.
    int16_t ps2_px, ps2_py;
    // Motion the mouse has not reported yet, and when its sample rate lets it report next.
    int32_t ps2_ax, ps2_ay;
    uint8_t ps2_dirty;
    uint64_t ps2_next_ns;
    // While WIN386 runs (`win`), what the window sent since a virtual machine last took IRQ 12: which one
    // it is for is WIN386's to say. `shown` is the state above of the one that has the screen, `shown_v` its mode's.
    uint8_t win, npend;
    uint8_t ps2_before;         // ps2_on as WIN386 started, put back at its end
    uint8_t pend_btn[16];       // the buttons after each change, pend_bx and pend_by the motion before it
    int32_t pend_bx[16], pend_by[16];
    uint16_t win_psp;           // the program that said Windows starts
    int32_t pend_x, pend_y, pend_wheel;
    struct dos16_vscreen shown_v;
    uint8_t shown[DOS16_DATA_END - DOS16_MOUSE_OFF];
};

// A keyboard layout as the BIOS's INT 9 types it -- KEYB's job on DOS. kbd16.c reads it; keyb16.c
// fills it from SaunaOS's layout. Per set-1 scan code and level (plain, Shift, AltGr, Shift+AltGr), a
// CP437 character, 0 where the layout types nothing 437 has; which keys are dead, and what a dead
// key makes of the character after it. A key the layout leaves alone types the BIOS's US character.
#define DOS16_KEYB_KEYS 0x59
struct dos16_keyb_compose { uint8_t sc, level, base, out; };   // dead key (sc, level), then `base`
struct dos16_keyb {
    char code[8];                       // KEYB's name for it ("FI"); "" the BIOS's own US keys
    uint8_t ch[DOS16_KEYB_KEYS][4];
    uint8_t mapped[DOS16_KEYB_KEYS];    // the layout has this key
    uint8_t dead[DOS16_KEYB_KEYS];      // bit `level`: a dead key there, ch its accent typed alone
    uint8_t caps[DOS16_KEYB_KEYS];      // Caps Lock acts as Shift on it: a letter
    struct dos16_keyb_compose *comp;
    unsigned ncomp;
    int chosen;                         // KEYB set it: SaunaOS's layout switches no longer follow
    uint8_t pending, pending_sc, pending_level;   // a dead key typed, waiting for its character
};

// A line being typed at the console (conline16.c): its template and the editor's place in it.
struct dos16_line {
    uint8_t tmpl[256];
    unsigned tlen, tpos;        // the template (the line typed last), and where F1 copies from next
    unsigned cur;               // the cursor in the line (DOSKEY's moves; DOS's stays at the end)
    unsigned start, shown;      // where the line starts on the screen (row * 80 + col), and the cells it took
    int doskey, insert, pending;
    int hist_at;                // Up/Down's place in the history (nhist: past the newest)
    char num[6];                // F9's number, as typed
    unsigned numlen;
    uint8_t saved_start, saved_end;   // the cursor's shape before Ins made it taller
    char *prompt;               // the prompt, shown again after F7's list or F9's question
};

struct dos16_dpmi;
struct dos16_xms;
struct dos16_ems;

struct dos16 {
    struct cpu16 cpu;
    uint8_t *mem;               // linear 0: the arena's first byte (lin16.c)
    uint16_t psp;               // the running program's PSP segment
    // The device driver whose INIT is running (dos16_device_load()): its block, and its request header.
    struct { uint16_t block, req_seg, req_off; } dev_init;
    uint8_t break_check;        // INT 21h 33h's Ctrl-Break flag
    uint8_t verify;             // INT 21h 2Eh's verify flag, read back by 54h: writes are never checked
    uint8_t alloc_strategy;     // INT 21h 5801h's BL: 0 first fit, 1 best, 2 and up last (dos16.c's mem_alloc())
    uint16_t gp_cs;             // real mode's last fault given to its vector, and how many times in a row (pc16.c)
    uint32_t gp_ip;
    uint8_t gp_repeats;
    uint8_t break_pending;      // Ctrl+Break reached DOS's INT 1Bh: a Ctrl-C at DOS's next check
    uint16_t conc_sp;           // INT 23h's caller: SP before it (MS-DOS's ConC_spsave), and the INT 21h
    uint16_t conc_cs, conc_ip;  // stub's BOP that runs the call again
    // INT 24h (dos16.c's critical()): one at a time, as MS-DOS's ERRORMODE; the INT 21h it interrupted --
    // its function, its frame's SS:SP and the stub's IRET -- and the default handler's prompt shown.
    uint8_t crit_active, crit_fn, crit_asked;
    uint16_t crit_ss, crit_sp, crit_cs, crit_ip;
    enum dos16_state state;
    int exit_code;              // the first program's 4Ch AL (the machine's end); 0 for INT 20h and 21h/00h
    char stop[160];             // DOS16_STOPPED: why, with CS:IP
    uint16_t ret_code;          // 4Dh: AH how the last child ended (DOS16_END_*), AL its code; read once

    // command16.c: one shell per COMMAND.COM running (a program can start another), and the first
    // one's command -- a program's DOS path and its tail, run as /C would -- or none for a prompt.
    struct dos16_shell *shells;
    char *boot_path, *boot_tail;
    char *boot_line;            // ...or a prompt's first line, shown as typed (dos16_boot_shell())

    // Emulated time (pc16.c): `cycles` instructions are one millisecond. `pos` counts this
    // millisecond's instructions so far.
    uint32_t cycles;
    uint64_t bus_steps;         // the steps port accesses cost (pc16_io()): the CPU stalled on the bus
    uint64_t stall_steps, stall_ns;   // waits for a device (pc16_stall()): steps passed halted, the wall time
    uint8_t speed;              // enum dos16_speed, set by the caller after dos16_init()
    uint8_t auto_386;           // AUTO found this program to be 386 code: DOS16_CYCLES_386CODE; EXEC clears it
    uint8_t auto_hits;          // ...the 32-bit instructions met since the last whole 1024 ms
    uint32_t speed_cycles;      // DOS16_SPEED_FIXED's
    uint64_t ms;
    uint32_t pos;
    uint8_t halted;             // HLT, or a service waiting: idle until an interrupt
    struct pc16_pic pic;
    struct pc16_pit pit[3];
    struct pc16_kbc kbc;
    uint64_t beep_end_ns;       // the BIOS's beep (pc16_beep) turns the speaker off then; 0 none
    struct dos16_screen *pic_to;   // dos16_want_picture()'s: taken into it at pic_due; NULL none asked
    uint64_t pic_due;
    uint8_t pic_ready;          // taken, and not yet collected (dos16_picture_taken())
    uint8_t cmos_index;
    uint8_t mouse_moved;        // the mouse has moved since dos16_steady() last looked
    struct vga16 vga;
    uint8_t vga_away;           // INT 10h runs for a virtual machine without the screen: `vga` is put back after it
    struct vbe16 vbe;
    struct dos16_mouse mouse;
    struct pc16_dma dma;
    struct sb16 sb;
    struct dos16_audio audio;
    uint64_t slice_steps;       // the CPU's step count where the running slice began (pc16_now_ns)
    uint8_t in_slice;

    // The keyboard as the BIOS keeps it (kbd16.c), beyond the BDA: the key held down for typematic.
    uint8_t rep_code[3], rep_len;       // its make bytes (an E0 prefix included)
    struct dos16_keyb keyb;             // the layout INT 9 types with
    uint8_t ctrl_held;                  // the keyboard's own: a Ctrl key down (bit 0 left, 1 right), for Pause
    uint64_t rep_next_ms;
    uint16_t rep_delay_ms, rep_period_ms;   // INT 16h 0305h's; the AT's power-on 500 ms and 10.9 a second

    // DOS's console (dos16.c): an extended key's scan code still to hand out (01h/07h/08h give 00h
    // first), the line being typed for 0Ah or a read of handle 0, and that read's leftover bytes.
    int con_scan;
    uint8_t line[256];
    unsigned line_len, line_active;
    struct dos16_line ln;
    char **hist;                // DOSKEY's history at the prompt, the newest last: the machine's, as DOSKEY's was
    int nhist;
    uint8_t conin[258];
    unsigned conin_pos, conin_len;
    // DOS'S SYSTEM FILE TABLE (dos16.c): what a JFT byte names -- 0 AUX, 1 CON and 2 PRN for good, then
    // an entry per open, a file of dosfs16.c's or a device opened by name, as each open of MS-DOS's
    // took one; `refs` the JFT entries naming it, `no_inherit` opened with 80h: a child program gets no
    // handle to it. The first DOS16_FILES are mirrored in DOS's memory as MS-DOS's two blocks
    // (DOS16_SFT_OFF): WIN386's DOSMGR finds the entry size there.
    struct dos16_sft { uint8_t kind, refs; uint16_t fh, owner; char name[11]; uint8_t no_inherit; } sft[255];
    unsigned cds_gen;           // dosfs16.c's folders as the CDS in DOS's memory last showed them
    uint8_t sda_last[0x18];     // the SDA's swapped part as dos16.c's sda_out() last wrote it
    char cds_last[26][0x43];    // ...and each CDS entry's folder as cds_sync() last wrote it
    uint16_t fcb_owner[256];    // fcb16.c: the PSP whose FCB opened each file (0: a handle's)
    uint8_t fcb_name[256][12];  // and the FCB's drive and name it was opened under

    struct dos16_dpmi *dpmi;    // dosdpmi16.c: the DPMI client running, or NULL
    struct dos16_xms *xms;      // xms16.c: extended memory's blocks, or NULL before the first
    // Set by the caller after dos16_init(): no JIT for a DPMI client's code, and its threshold (0 default).
    uint8_t no_jit;
    unsigned jit_threshold;

    // The machine (dos16_set_machine()): the card, EMS's driver (ems16.c; NULL when it is off), and the
    // bytes of the arena XMS, DPMI and EMS hold now, at most, and may hold together (dos16_ext_room()).
    uint8_t card;
    uint8_t video;              // enum dos16_video
    uint8_t no_dpmi;            // DOS16_NODPMI: INT 2Fh 1687h unanswered
    uint8_t has_gus;            // gus16.c: an Ultrasound is fitted (padding in an older snapshot: 0)
    struct dos16_ems *ems;
    struct voodoo16 *voodoo;    // voodoo16.c: the 3D card, or NULL when none is fitted
    uint32_t pci_addr;          // pci16.c: CF8h's address latch
    uint32_t ext_cap;
    uint32_t ext_held[DOS16_EXT_KINDS], ext_peak[DOS16_EXT_KINDS];
    // What the program used (dos16_used()), in the order first seen: a kind, and a mode's number.
    struct { uint8_t kind; uint16_t mode; } used[DOS16_USES];
    unsigned nused;
    // A LOOK FOR EMM386 AND A QUICK END (dos16_emm_look()): the process that looked (its PSP, 0 none),
    // when, and why (DOS16_REFUSED_*); its own INT 67h clears it. That PSP ending normally within
    // DOS16_REFUSE_MS sets `refused_emm` to the why, counted in `refusals` with the prompt's newest line
    // (`refused_line`, what a prompt's offer types again). Judged by the PROCESS, never the run's exit
    // code: Ultima VII's wrapper ends 0 after its MAINMENU.EXE quits 1, WIN.COM after WIN386.EXE.
    uint16_t emm_probe_psp;
    uint16_t emm_switch_psp;    // the process that took the machine out of our V86 mode (dos16_emm_switch()), 0 none
    uint64_t emm_probe_ms;
    uint8_t emm_probe_why;
    uint8_t refused_emm;
    uint32_t refusals;
    char refused_line[128];
    uint32_t typed;             // lines typed at a prompt (conline16.c): the next one puts a prompt's offer away
};

// GUEST MEMORY AT LINEAR `a` AS THE RUNNING PROGRAM SEES IT -- what every host-side read and write
// of conventional memory, the BDA and the vector table goes through: the arena itself, or under
// paging the page tables', since WIN386 maps a virtual machine's first megabyte to frames of its
// choosing and pages it in on demand. NULL past the arena; under paging a page not present raises
// #PF on the host call running, which runs again once the page is there (cpu16_linear_ptr()), and
// a span over frames that are not adjacent is a bounce buffer written back when the call ends.
static inline uint8_t *dos16_lin(struct dos16 *d, uint32_t a, uint32_t len) {
    // Walked as a store: most callers write, and a page the host only read is marked dirty for nothing
    // rather than one it wrote left clean for a pager to drop.
    if (__builtin_expect(d->cpu.pg, 0)) return cpu16_linear_ptr_rw(&d->cpu, a, len, 1);
    return a < DOS16_MEM_SIZE && len <= DOS16_MEM_SIZE - a ? d->mem + a : 0;
}
static inline uint8_t dos16_rd8(struct dos16 *d, uint32_t a) { const uint8_t *p = dos16_lin(d, a, 1); return p ? *p : 0xFF; }
static inline uint16_t dos16_rd16(struct dos16 *d, uint32_t a) {
    const uint8_t *p = dos16_lin(d, a, 2);
    return p ? (uint16_t)(p[0] | p[1] << 8) : 0xFFFF;
}
static inline void dos16_wr8(struct dos16 *d, uint32_t a, uint8_t v) { uint8_t *p = dos16_lin(d, a, 1); if (p) *p = v; }
static inline void dos16_wr16(struct dos16 *d, uint32_t a, uint16_t v) {
    uint8_t *p = dos16_lin(d, a, 2);
    if (p) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
}
#define DOS16_REFUSE_MS 5000

// How a program ended, as 4Dh's AH says it.
enum { DOS16_END_NORMAL = 0, DOS16_END_CTRL_C = 1, DOS16_END_CRITICAL = 2, DOS16_END_RESIDENT = 3 };

// A snapshot of the screen as the program left it after a slice: what the
// window draws, copied out so the CPU thread never shares a buffer with it.
// Graphics are copied as the card would scan them out -- a colour index a
// pixel and the palette -- so the window needs nothing of the card's.
#define DOS16_GFX_MAX (1280 * 1024)
struct dos16_screen {
    uint8_t gfx;                // 0 text (cells), 1 graphics (idx), 2 graphics in direct colour (rgb)
    uint8_t cols;               // text: 40 or 80 columns
    uint8_t blink;              // text: attribute bit 7 blinks; 0, a bright background
    uint16_t w, h;              // graphics: the picture
    uint32_t colours;           // and how many colours its mode has
    char card[8];               // graphics: "CGA", "EGA", "VGA", "VESA" or "ET4000", as the status bar names the mode
    uint8_t rows;               // text: rows shown, the CRTC's lines over the cell height
    uint8_t char_h;             // text: the cell's scan lines (the CRTC's maximum scan line + 1)
    uint8_t dot8;               // text: 8-dot cells (the sequencer's clocking mode bit 0): every 9th dot repeats the 8th
    uint8_t line_gfx;           // text: 9-dot cells' C0h-DFh repeat their 8th dot (the attribute mode's bit 2)
    uint8_t cells[DOS16_COLS * DOS16_ROWS_MAX * 2];
    // The two character maps the sequencer's register 3 selects in plane 2, 32 bytes a glyph: [0] map B
    // (attribute bit 3 clear), [1] map A (set) -- the same map for both unless a 512-character font.
    uint8_t font[2][256 * 32];
    uint8_t row, col;           // the cursor (BDA 40:50)
    uint8_t cur_start, cur_end; // its scan lines (BDA 40:60), in a 16-line cell
    char prog[9];               // the running program's name, its MCB's ("" for a shell): the title's
    uint8_t mouse_used;         // a program uses the mouse: the window hides the desktop's pointer
    uint8_t mouse_rel;          // a program drives the PS/2 mouse itself: the window locks the pointer
    uint16_t mouse_warps;       // the program moved the mouse (04h) this many times: the window follows
    uint16_t mouse_at[2], mouse_span[2];   // where the mouse is within its ranges (x, y), and their sizes
    uint32_t pal[256];          // 0xRRGGBB: text's 16 attributes, or graphics' indices
    // ONLY THE PICTURE'S w * h PIXELS ARE COPIED OR COMPARED (dos16_screen_copy()): the arrays are
    // sized for 1280x1024 in direct colour, 5 MiB a text screen would otherwise drag about.
    union {
        uint8_t idx[DOS16_GFX_MAX];   // gfx 1: a palette index a pixel
        uint32_t rgb[DOS16_GFX_MAX];  // gfx 2: 0xRRGGBB a pixel
    };
};
// The snapshot's bytes that mean anything: its fields, and the pixels its picture has.
size_t dos16_screen_bytes(const struct dos16_screen *s);
void dos16_screen_copy(struct dos16_screen *dst, const struct dos16_screen *src);
int dos16_screen_same(const struct dos16_screen *a, const struct dos16_screen *b);
// REDUCE FLICKER (the window's `dos_steady`): `s`, the picture of one retrace, made the one to show -- a
// pixel keeps the value it showed until that has been gone DOS16_STEADY_HOLD retraces running, so what a
// program erases and draws again sooner never leaves. Graphics alone; a new mode or size starts over, and
// without memory `s` is left as it is. Every retrace's picture goes through it, in order.
//
// AUTO LEAVES THE PICTURE ALONE UNTIL THE PROGRAM IS SEEN DOING THAT: over DOS16_STEADY_PICS pictures,
// 7/8 of the pixels that went came back as they were (Sopwith 0.9 and up; DOOM, Keen 4 and the rest at
// their own speed 0.3 at most -- docs/decisions/gui-w16.md). Then it is on until dos16_steady_free().
// A second the mouse moves in does not count: a pointer the program draws covers what is under it for a
// retrace or two, the same signature, and the filter would hide the pointer's leading part.
#define DOS16_STEADY_HOLD 3
#define DOS16_STEADY_PICS 70                    // a second
#define DOS16_STEADY_AUTO_MAX (640u * 350u)     // no program of a larger mode draws in the open so
enum dos16_steady_mode { DOS16_STEADY_AUTO, DOS16_STEADY_ON, DOS16_STEADY_OFF };
struct dos16_steady {
    void *shown;                // the picture as last shown, w * h of idx or rgb; NULL none yet
    uint8_t *gone;              // retraces running each pixel's shown value has been missing
    uint8_t gfx;
    uint8_t found;              // Auto's: the program does it
    uint16_t w, h;
    uint16_t pics, back_pics;   // this second's pictures, and those a visible share of the screen came back in
    uint32_t went, back;        // ...and its pixels: gone from what was shown, and come back in time
};
// 1 when Auto has just found the program doing it, else 0.
int dos16_steady(struct dos16_steady *k, struct dos16 *d, struct dos16_screen *s, enum dos16_steady_mode mode);
void dos16_steady_free(struct dos16_steady *k);

// Reserve the arena (once) and build a powered-on machine: the IVT with a stub
// per vector, the BDA, mode 3's empty screen, and one free memory block -- an SB16,
// DOS16_MEM_MB_DEFAULT of extended memory and EMS, until dos16_set_machine(). 0, or -1.
int dos16_init(struct dos16 *d);
// The machine a program's settings choose, before it is loaded (dos16_load(), dos16_boot_shell()).
void dos16_set_machine(struct dos16 *d, const struct dos16_machine *m);
// A thing the program used, noted once (a mode once per mode): what dos16_last_lines() lists.
void dos16_used(struct dos16 *d, enum dos16_use kind, uint16_t mode);
// The arena's bytes extended memory may still take -- the cap less what XMS, DPMI and EMS hold, and no
// more than the arena has free -- and the largest one block may take. A kind's holding changed by
// `delta` bytes (its peak kept, and noted as used).
uint32_t dos16_ext_room(const struct dos16 *d);
uint32_t dos16_ext_largest(const struct dos16 *d);
void dos16_ext_held(struct dos16 *d, int kind, int64_t delta);
// The last-run record's lines for a DOS run (w16prefs.h): `exit N` when it ended, then a `used` line for
// each thing it used, in the order first seen. Into `out` (cap bytes, cut at a line); its length.
size_t dos16_last_lines(const struct dos16 *d, char *out, size_t cap);
// The program wants HIMEM only, and why: DOS16_REFUSED_EMM a process looked for EMM386 and ended soon
// after without using EMS; DOS16_REFUSED_PE the program tried to switch the CPU itself under V86 mode
// (cpu16's pe_refused); DOS16_REFUSED_WIN Windows' 386 enhanced mode found V86 mode and quit. 0 none --
// always under HIMEM only, which has neither EMMXXXX0 nor V86 mode.
enum { DOS16_REFUSED_EMM = 1, DOS16_REFUSED_PE = 2, DOS16_REFUSED_WIN = 3 };
int dos16_refused_emm(const struct dos16 *d);
// A process's look for EMM386 (a DOS16_REFUSED_* why), the time from its first: emm_probe_psp's comment.
void dos16_emm_look(struct dos16 *d, int why);
// Windows' start-up broadcast (INT 2Fh 1605h) in our EMM386's V86 mode: 0 when answered with the switch.
int dos16_emm_win_start(struct dos16 *d);
int dos16_emm_switch(struct dos16 *d);                 // the switch's BOP: AX 0 out of V86 mode, 1 back
// The BLASTER variable's value for the machine's card, "" for a card with none (AdLib, the speaker).
const char *dos16_blaster(const struct dos16 *d);
// Load a program as COMMAND.COM's EXEC would: its environment and PSP, the image
// (an MZ file's relocations applied), and the registers DOS starts one with.
// `dos_path` is its full DOS name (C:\HELLO.COM), `tail` the command line after
// it. 0, or -1 with d->stop saying why.
int dos16_load(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m,
               const char *dos_path, const char *tail);
// The machine started with our COMMAND.COM (command16.c) as its first program: with `dos_path`, that
// program run as COMMAND /C would, its tail `tail`, the shell ending with its exit code; with NULL, a
// prompt, and `tail` (when not empty) its first line, run as COMMAND /K would but shown after the
// prompt as if typed, and kept in DOSKEY's history. Also a .BAT file. 0, or -1 with d->stop saying why.
int dos16_boot_shell(struct dos16 *d, const char *dos_path, const char *tail);
// The speed this millisecond wants: 1 as fast as the host goes (MAX, or AUTO with a DPMI program
// running), else 0 and d->cycles is what dos16_run_ms() sets.
int dos16_max_speed(const struct dos16 *d);
// Full speed's next instruction count (dosapp16.c's max_pace(), whose comment is the rule), from the
// count, a pacing window's busy time against target_ns, the steps it ran and their bus steps, and
// whether it ran late. Pure, for the host check.
uint32_t dos16_pace_count(uint32_t cyc, uint64_t busy_ns, uint64_t target_ns, uint64_t steps, uint64_t bus, int late);
// Parse `auto`, `max` or a count (DOS16_CYCLES_MIN-DOS16_CYCLES_MAX) into a speed: 0, or -1.
int dos16_parse_speed(const char *s, uint8_t *speed, uint32_t *cycles);
// pc16.c: one emulated millisecond -- d->cycles instructions, the PIT's and the keyboard's interrupts
// delivered between them. *idle (may be NULL) is how many of them the machine spent halted.
enum dos16_state dos16_run_ms(struct dos16 *d, uint32_t *idle);
// THE PICTURE A MONITOR SHOWED: dos16_snapshot() into `s` at the next vertical retrace's start, inside
// dos16_run_ms(), not between milliseconds. A VGA scans each line as the beam passes, so a program that
// erases a sprite and draws it again mid-frame is never seen without it; a copy of the whole screen at
// an arbitrary instant is, a frame in every few (Dangerous Dave's walk). At the retrace the frame is
// whole. A second ask before the first is taken keeps the first's `s`.
void dos16_want_picture(struct dos16 *d, struct dos16_screen *s);
// 1 once, when the asked picture was taken since the last call.
int dos16_picture_taken(struct dos16 *d);
// A translated wait loop's time passes idle (cpu16.h's wait_skip), unless this is set before
// dos16_init(): dos16_check's --no-wait-skip, the comparison and the control.
extern int dos16_no_wait_skip;
// A key by position (abi/input_keys.h's evdev number), down or up: its set-1 scan codes into the
// keyboard controller, as the keyboard would send them. Called between milliseconds.
void dos16_key(struct dos16 *d, int code, int down);
// A key still held: the typematic repeat for this millisecond, if one is due (kbd16.c).
void kbd16_tick(struct dos16 *d);
// The emulated millisecond of the next timer interrupt: how long a halted machine may sleep.
uint64_t dos16_next_event_ms(const struct dos16 *d);
// Emulated time now, in nanoseconds.
uint64_t pc16_now_ns(const struct dos16 *d);
int pc16_before(const struct dos16 *d, uint64_t ns);   // pc16_now_ns(d) < ns, without its division
uint64_t pc16_ms_left_ns(const struct dos16 *d);     // emulated time to this millisecond's end; 0 outside a slice
void pc16_stall(struct dos16 *d, uint64_t ns);       // the CPU waited `ns` on a device: emulated time passes
void pc16_init(struct dos16 *d);
// The BIOS's beep, BEL's: counter 2 at 533h (896 Hz) through the speaker for 31/64 of a second, or
// that much longer when one is already sounding. The program runs on meanwhile.
void pc16_beep(struct dos16 *d);
// The PICs' line `irq` (0-15) raised (edge-triggered); a non-specific EOI to the master, and to the
// slave with the master's cascade (an IRQ 8-15 handler's pair) when a slave line is in service.
void pc16_irq(struct dos16 *d, int irq);
void pc16_irq_drop(struct dos16 *d, int irq);    // the line let go before the interrupt was taken
void pc16_eoi(struct dos16 *d);
void pc16_eoi_slave(struct dos16 *d);
int pc16_io(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val);
// Port 60h read as a program reads it: the byte, the output buffer then empty.
uint8_t pc16_kbc_read(struct dos16 *d);
// Bytes from the keyboard, queued for port 60h one at a time.
void pc16_key_bytes(struct dos16 *d, const uint8_t *b, unsigned n);
// Bytes from the PS/2 mouse, for port 60h with 64h's bit 5 and IRQ 12: all n, or none when they do
// not fit (a packet is never cut); the mouse's queue emptied (a command, a reset).
int pc16_aux_bytes(struct dos16 *d, const uint8_t *b, unsigned n);
void pc16_aux_flush(struct dos16 *d);
// The CMOS clock's register `reg`, an AT's, from the host's time (also io16.c's).
uint8_t pc16_cmos(uint8_t reg);
void dos16_snapshot(const struct dos16 *d, struct dos16_screen *s);
// The cell text of row `r` as CP437 bytes, trailing blanks dropped -- the host check's view.
void dos16_row_text(const struct dos16_screen *s, int r, char *out, unsigned cap);

// The PC speaker's level averaged over emulated [t0, t1): 0 silent to 65536 pushed out, from port
// 61h and the PIT's counter 2 (pc16.c).
int32_t pc16_speaker(const struct dos16 *d, uint64_t t0, uint64_t t1);

// dma16.c: the 8237s' ports, and a device's transfers. A read or write moves up to `n` transfers
// (bytes on channels 0-3, words on 4-7) and stops early where the channel is masked, set the other
// way, or finished without auto-init; it answers how many moved.
int dma16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v);
unsigned dma16_read(struct dos16 *d, unsigned ch, uint8_t *buf, unsigned n);
unsigned dma16_write(struct dos16 *d, unsigned ch, const uint8_t *buf, unsigned n);
// The transfers left to `ch`'s terminal count; 0 when it is masked, not a channel, or not set to `write`
// memory (or, with 0, to read it).
uint32_t dma16_left(const struct dos16 *d, unsigned ch, int write);
void dma16_init(struct dos16 *d);

// sb16.c: the card's ports (0 when `port` is not one of them), its transfer taken up to emulated
// `now_ns`, the emulated time its next interrupt is due (UINT64_MAX: none), and its samples.
int sb16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v);
void sb16_advance(struct dos16 *d, uint64_t now_ns);
uint64_t sb16_due(const struct dos16 *d);
void sb16_sample(const struct dos16 *d, uint64_t t_ns, int32_t *l, int32_t *r);
void sb16_init(struct dos16 *d);
void sb16_free(struct dos16 *d);
// The mixer's gains, 0-4096, for the DSP's samples (voice) and the OPL3 (fm), each times the master.
void sb16_gains(const struct dos16 *d, int32_t voice[2], int32_t fm[2], int32_t master[2]);
// The CD-ROM drive's music, through the mixer's CD level where the card has one.
void sb16_cd_gain(const struct dos16 *d, int32_t cd[2]);

// gus16.c: a Gravis Ultrasound, fitted by dos16_set_machine() and taken out with the machine; the rest as
// the Sound Blaster's. ULTRASND is where a program finds it: port, the two DMA channels, the two IRQs.
#define GUS16_PORT 0x240u
#define GUS16_ULTRASND "240,3,3,5,5"
int gus16_install(struct dos16 *d);              // 0, or -1: no memory, no card
void gus16_free(struct dos16 *d);
int gus16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v);
void gus16_advance(struct dos16 *d, uint64_t now_ns);
uint64_t gus16_due(const struct dos16 *d);
void gus16_sample(const struct dos16 *d, uint64_t t_ns, int32_t *l, int32_t *r);

// Where the card's software is to a program (ULTRADIR), "" for nowhere: chosen before the first program
// starts. gus16_drive() finds it -- the user's own C:\ULTRASND, else folder `host`, where guspat16.c's
// instrument files are made from SoundFont `sf2` (NULL: the installed one), on a free letter (U: when it is)
// that is none of `cds`, the CD drives'.
extern char gus16_dir[16];
void gus16_drive(const char *host, const char *sf2, const char *cds);
// guspat16.c: `root`/ULTRASND/MIDI filled with General MIDI's instruments from SoundFont `sf2` (NULL: the
// installed one), unless they are there already. 0, or -1: no SoundFont, or no room.
int gus16_patches(const char *root, const char *sf2);

// cdrom16.c: the CD-ROM drives MSCDEX serves, and their music. A drive is made by putting a disc in it
// -- a .cue, an image, a folder, or "" for none -- and outlives the machine's reset, which stops the
// music; cdrom16_sample() is one 48 kHz frame of it, before the mixer's CD level.
void cdrom16_insert(struct dos16 *d, char letter, const char *image);
int cdrom16_drive(char letter);
void cdrom16_reset(void);
void cdrom16_free(void);
int cdrom16_int2f(struct dos16 *d);
void cdrom16_sample(struct dos16 *d, int32_t *l, int32_t *r);

// audio16.c: the sound rendered up to now (before a write that changes it), and to the end of the
// millisecond (dos16_run_ms's last act; d->audio.frame then holds it).
void audio16_update(struct dos16 *d);
void audio16_end_ms(struct dos16 *d);

// bios16.c: the vector table, the BDA, and the BIOS services DOS's console uses.
void bios16_init(struct dos16 *d);
int bios16_int(struct dos16 *d, uint8_t n);      // a default vector's service; 0, or -1 with a fault set
int bios16_video(struct dos16 *d, uint8_t step);     // DOS16_BOP_VIDEO's
void bios16_trace_dos(struct dos16 *d, uint8_t ah);    // --trace: what a DOS call AH answered
int bios16_vector_default(struct dos16 *d, uint8_t n);   // vector n still the BIOS's own stub: nothing hooked it
void bios16_tty(struct dos16 *d, uint8_t ch);    // INT 10h 0Eh: the character at the cursor, then advance
void bios16_cls(struct dos16 *d);                // the page blanked in grey on black, the cursor home
void bios16_cursor_get(struct dos16 *d, unsigned *row, unsigned *col);   // page 0's cursor (BDA 40:50)
void bios16_cursor_set(struct dos16 *d, unsigned row, unsigned col);
// A cursor shape as INT 10h 01h takes it, made the CRTC's scan lines: an 8-line (CGA) one is
// stretched to the 16-line cell, as the VGA BIOS's emulation does.
void bios16_cursor_lines(uint8_t *start, uint8_t *end);
// The service's result in the FLAGS the stub's IRET restores, as well as in the live ones.
void bios16_ret_flag(struct dos16 *d, uint16_t flag, int on);
// A service that must wait (a key, for INT 16h 00h): the BOP is run again once an interrupt has come,
// with IF set meanwhile as the BIOS's STI; HLT would. Answers 0, for the BOP to return.
int bios16_wait(struct dos16 *d);
int bios16_not_implemented(struct dos16 *d, uint8_t n);

// kbd16.c: the BIOS's keyboard -- INT 9 turning scan codes into the BDA's buffer, and INT 16h.
void kbd16_init(struct dos16 *d);
int kbd16_int09(struct dos16 *d);
int kbd16_int16(struct dos16 *d);
// keyb16.c (w16's; the host check has its own): the layout KEYB names -- DOS's code (SU, GR) or
// SaunaOS's (fi, de) -- into d->keyb, a pending dead key dropped. 0, or -1 for a code no layout has.
int keyb16_load(struct dos16 *d, const char *code);
// keyb16.c: the session's layout, SaunaOS's name for it ("us" when none is set).
int keyb16_session(char *out, size_t cap);
// The next key in the BDA's buffer (scan code << 8 | character), or -1 when it is empty;
// `take` removes it.
int kbd16_peek(struct dos16 *d, int take);
// The next key as INT 16h 00h hands it out (the enhanced-only ones dropped, a grey key's E0h as 00h),
// taken; -1 when none is left.
int kbd16_take_plain(struct dos16 *d);
// The program's files closed, as DOS closed them when it ended: every JFT entry dropped.
void dos16_release(struct dos16 *d);

// dos16.c: INT 20h and INT 21h, and DOS's INT 1Bh (Ctrl+Break, kept for DOS's next Ctrl-C check).
int dos16_int21(struct dos16 *d);
int dos16_int1b(struct dos16 *d);
// dos16.c: WIN386's DOSMGR asking DOS about itself (INT 2Fh 1607h BX=0015h); -1 for a question not answered.
int dos16_dosmgr_callout(struct dos16 *d);
// DOS's time of day, 2Ch (read) or 2Dh (set), on the CPU's registers as INT 21h takes them: the BIOS's
// tick count, so emulated time. The shell's TIME uses it too, so it and a program agree.
void dos16_clock(struct dos16 *d, uint8_t ah);
// The running program's end, DOS's way (4Ch, INT 20h, 31h, Ctrl-C): its files closed and memory freed
// (`how` DOS16_END_RESIDENT keeps both), and its parent resumed after its EXEC -- or, for the first
// program, the machine's end with `code`.
void dos16_terminate(struct dos16 *d, uint8_t code, uint8_t how);
// A command tail's first two words into PSP `psp`'s FCBs at 5Ch and 6Ch, as COMMAND.COM parses them.
void dos16_tail_fcbs(struct dos16 *d, uint16_t psp, const char *tail);
void dos16_exit(struct dos16 *d, int code);
// A fault turned into the run's end: d->stop names it at the program's own INT.
void dos16_stopped(struct dos16 *d);

// What dos16.c lends the shell (command16.c), which runs in the host on the running PSP's behalf.
void dos16_con_out(struct dos16 *d, uint8_t ch);
// A line typed at the console into d->line (d->line_len), echoed and edited as 0Ah's -- with DOSKEY's
// keys and history when `prompt` is the prompt the shell showed (NULL for a line a command asks for):
// 1 when Enter ended it, 0 waiting for a key (the BOP runs again), -1 Ctrl-C (shown as ^C; dropped).
int dos16_read_line(struct dos16 *d, unsigned max, const char *prompt);

// conline16.c: the console's line editor. A line begun (with a template of the caller's, or NULL for
// the last line typed; `doskey` for the prompt's keys), each key fed to it (a character, or 0 with the
// scan code in d->con_scan) until it answers 1 for Enter, or ended early (Ctrl-C).
void conline16_begin(struct dos16 *d, int doskey, const uint8_t *tmpl, unsigned tlen, const char *prompt);
int conline16_key(struct dos16 *d, int ch, unsigned max);
void conline16_end(struct dos16 *d);
void conline16_free(struct dos16 *d);
// A line into DOSKEY's history as if typed at the prompt (n bytes of `line`), counted in d->typed.
void dos16_hist_add(struct dos16 *d, const char *line, size_t n);
// A key from the console, no echo: its character (0 for an extended key, whose scan code is dropped),
// -1 waiting (the BOP runs again), -2 Ctrl-C.
int dos16_read_key(struct dos16 *d);
// Handle `h` of the running program: bytes written, or read (a file's only), as 40h and 3Fh would.
long dos16_write(struct dos16 *d, unsigned h, const void *buf, unsigned n);
// Handle `h` of the running program is the console (CON), not a file, a pipe or AUX/PRN.
int dos16_handle_is_con(struct dos16 *d, unsigned h);
long dos16_read(struct dos16 *d, unsigned h, void *buf, unsigned n);
// Handle `h` pointed at `dos_name` -- a device (CON, NUL, AUX, PRN) or a file opened for reading
// (`how` 0), created (1) or appended to (2) -- what was there kept in *saved for dos16_unredirect().
// 0, or a DOS error.
int dos16_redirect(struct dos16 *d, unsigned h, const char *dos_name, int how, uint8_t *saved);
void dos16_unredirect(struct dos16 *d, unsigned h, uint8_t saved);
// AN INSTALLABLE DEVICE DRIVER (CONFIG.SYS's DEVICE=, DEVLOAD; docs/design/dos-design.md, "Device
// drivers"): `dos_name` loaded into a block of DOS's own at offset 0, its header there, an EXE relocated
// to it, and INIT's request header written at req_seg:req_off, the command line at args_seg:args_off.
// 0 with *strat and *intr its entry points' offsets in the block (*seg) for the caller to call far, in
// that order; -1 with *why. dos16_device_done() after INIT: the block cut to its break address and its
// headers linked in after NUL -- 0, or -1 with *why when it refused (its memory given back).
int dos16_device_load(struct dos16 *d, const char *dos_name, uint16_t req_seg, uint16_t req_off, uint16_t args_seg,
                      uint16_t args_off, uint16_t *seg, uint16_t *strat, uint16_t *intr, const char **why);
int dos16_device_done(struct dos16 *d, const char **why);
// The running program's own block resized (4Ah's), or a block for it (48h's): 0 / the segment, or 0 / -1.
int dos16_mem_resize(struct dos16 *d, uint16_t block, uint16_t paras);
uint16_t dos16_mem_alloc(struct dos16 *d, uint16_t paras);
void dos16_mem_free(struct dos16 *d, uint16_t block);

// The system file table's entries, which handles and FCBs share: a file dosfs16.c opened (`fh`, its
// handle) made an entry with one reference, or -1 with the file closed; an entry's dosfs16.c handle,
// -1 when it is no open file; a reference dropped, the file closed with the last.
int dos16_sft_adopt(struct dos16 *d, int fh);
int dos16_sft_handle(const struct dos16 *d, int sft);
void dos16_sft_drop(struct dos16 *d, int sft);

// fcb16.c: DOS's file control blocks -- 0Fh-17h, 21h-24h, 27h-29h -- and the files a program's FCBs
// still hold, closed at its end.
int fcb16_int21(struct dos16 *d);
void fcb16_ended(struct dos16 *d, uint16_t psp);

// dosdpmi16.c: the DPMI host. INT 2Fh in real mode (1687h, 1680h; XMS's are xms16_int2f()'s), the
// stubs' BOPs, protected mode's INT n (cpu16's intr) and INT 31h, a hardware interrupt in either mode,
// a fault offered to the program's exception handler (0: it took it), the client's end, its memory freed.
int dosdpmi16_int2f(struct dos16 *d);
int dosdpmi16_bop(struct dos16 *d, uint8_t bop, uint8_t n);
int dosdpmi16_int(struct cpu16 *c, uint8_t n);
int dosdpmi16_int31(struct dos16 *d);
void dosdpmi16_irq(struct dos16 *d, uint8_t n);
int dosdpmi16_exception(struct dos16 *d);
void dosdpmi16_ended(struct dos16 *d, uint16_t psp);
void dosdpmi16_resident(struct dos16 *d, uint16_t psp);   // ...its 31h: it stays, real mode
void dosdpmi16_freed(struct dos16 *d, uint16_t seg);      // 49h of a block: a resident client's PSP ends it
void dosdpmi16_free(struct dos16 *d);
int dosdpmi16_nested(const struct dos16 *d);               // a client started by another is running
void dosdpmi16_stubs(uint8_t *bios);
// What the DPMI host borrows of DOS's memory: a block, or its resize, with the largest free on failure.
uint16_t dos16_mem_alloc_largest(struct dos16 *d, uint16_t paras, uint16_t *largest);
int dos16_mem_resize_largest(struct dos16 *d, uint16_t block, uint16_t paras, uint16_t *largest);

// ems16.c: LIM EMS 4.0, EMM386's (INT 67h, its device header in the BIOS segment, the page frame at
// E000h); installed or taken out with the machine's setting, its pages freed with the machine.
#define DOS16_EMS_FRAME 0xE000u
void ems16_install(struct dos16 *d, int on);
int ems16_int67(struct dos16 *d);
void ems16_free(struct dos16 *d);
void ems16_park(struct dos16 *d, int parked);   // Windows has the machine: the frame written back, INT 67h off
int ems16_ioctl_read(struct dos16 *d, uint8_t *buf, uint16_t len);   // EMMXXXX0's 4402h: bytes, or -1
// Is `dos_name` EMMXXXX0, the device INT 21h 3Dh opens to find the driver (any folder, any extension)?
int ems16_is_device(const struct dos16 *d, const char *dos_name);

// xms16.c: the XMS 3.0 driver -- INT 2Fh 43h, its entry's BOP, and its blocks freed with the machine.
int xms16_int2f(struct dos16 *d);
int xms16_bop(struct dos16 *d);
void xms16_free(struct dos16 *d);
void xms16_stub(uint8_t *bios);

// command16.c: COMMAND.COM -- a stub in the guest (its PSP, its stack, the INT 21h 4Bh it makes) and
// the shell itself here: the prompt, the built-in commands, .BAT files, redirection and pipes.
const uint8_t *command16_image(uint32_t *size);
int command16_bop(struct dos16 *d, uint8_t n);
int command16_is_shell(const struct dos16 *d, uint16_t psp);
void command16_ended(struct dos16 *d, uint16_t psp);    // that shell's PSP is gone: its state too
void command16_free(struct dos16 *d);
#define DOS16_COMSPEC "Z:\\COMMAND.COM"

// mouse16.c: the mouse driver. Input from the window, between milliseconds: the pointer at (x, y) of a
// w x h picture (the window's seamless mode), moved by (dx, dy) screen pixels (its pointer lock), and
// the buttons held (bit 0 left, 1 right, 2 middle).
void mouse16_init(struct dos16 *d);
void mouse16_at(struct dos16 *d, int x, int y, int w, int h);
void mouse16_move(struct dos16 *d, int dx, int dy);
void mouse16_buttons(struct dos16 *d, unsigned held);
void mouse16_wheel(struct dos16 *d, int notches);   // + toward the user, as the WheelAPI counts
int mouse16_int33(struct dos16 *d);
int mouse16_int15(struct dos16 *d);              // AH = C2h
int mouse16_bop(struct dos16 *d, uint8_t n);     // the IRQ 12 stub's questions, and WIN386's callout
void mouse16_tick(struct dos16 *d);              // INT 08h: whose cursor is on the screen, under WIN386
void mouse16_int2f(struct dos16 *d);             // Windows' start and end, and its mouse device's questions
void mouse16_win_died(struct dos16 *d, uint16_t psp);   // `psp` ends: Windows with it, if it never said so
void mouse16_aux_write(struct dos16 *d, uint8_t v);   // a byte to the mouse (8042 command D4h)
// The mouse's next report into the 8042, when its sample time has come and the port's queue is empty;
// and when that is (UINT64_MAX: nothing to report, or it cannot go yet).
void mouse16_ps2_sample(struct dos16 *d, uint64_t now);
uint64_t mouse16_ps2_due(const struct dos16 *d);
void mouse16_mode(struct dos16 *d);              // a mode set: the ranges are the new screen's
void mouse16_ended(struct dos16 *d, uint16_t psp, uint16_t parent);   // a program gone, its memory freed
// The cursor drawn into a snapshot, as the driver would have drawn it into video memory, and where
// the mouse is for the window.
void mouse16_snapshot(const struct dos16 *d, struct dos16_screen *s);

// vga16.c: the screen as pixels. Text as 720x400 -- 9x16 cells (a 40-column
// mode's twice as wide), CP437 from the VGA's font (vgafont16.c), the
// palette's 16 colours, blinking text as it is on `frame` (a count at the
// VGA's 70 Hz: every 32 frames), and the cursor lit or not -- the window
// blinks it at the desktop caret's pace, not the VGA's 16 frames. Graphics
// as s->w x s->h, each index through the palette (or, in direct colour, as
// it is); the window shows a VGA mode at 4:3 (DOS16_GFX_W x DOS16_GFX_H), as
// a VGA monitor did, and one larger than that -- an SVGA mode -- at its own size.
#define DOS16_PIX_W (DOS16_COLS * 9)
#define DOS16_PIX_H (DOS16_ROWS * 16)
#define DOS16_GFX_W 640
#define DOS16_GFX_H 480
void vga16_render_text(const struct dos16_screen *s, unsigned frame, int cursor_on, uint32_t *px);
void vga16_render_gfx(const struct dos16_screen *s, uint32_t *px);
extern const uint8_t vga16_font[256 * 16], vga16_font14[256 * 14], vga16_font8[256 * 8];

// vgacard16.c: the card. A powered-on VGA in mode 3; its ports (3B4h-3DAh, pc16.c sends them); a
// BIOS mode set -- the registers, the DAC and the memory as IBM's VGA BIOS leaves them, -1 for a
// mode it has no table for; the screen copied out as the CRTC would scan it (dos16_snapshot()).
void vga16_init(struct dos16 *d);
int vga16_port_in(struct dos16 *d, uint16_t port, uint8_t *v);    // 1 when the port is the card's
int vga16_port_out(struct dos16 *d, uint16_t port, uint8_t v);
void vga16_set_start(struct dos16 *d, uint16_t start);   // the CRTC's display start, taken at the next retrace
void vga16_settle(struct dos16 *d);   // the start and panning as written, shown at once (a run's end)
void vga16_shown(const struct dos16 *d, unsigned *start, unsigned *pan);   // the display start and panning the picture shows
void vga16_start_hi(struct dos16 *d, uint8_t hi);   // the ET4000's start bits 16-17 (CRTC 33h), latched as 0Ch-0Dh
int vga16_set_mode(struct dos16 *d, uint8_t mode, int clear);
// What a mode set of `mode` clears: the segment, the word it stores and the count, 0 for a mode not the VGA's.
unsigned vga16_mode_clears(uint8_t mode, uint16_t *seg, uint16_t *fill);
// The video memory the running program's mode shows, as a linear address; and whether it is the card's own --
// 0 under WIN386 for a virtual machine without the screen, whose video memory is RAM of its own. Asked first
// thing in a host call: a page Windows has not mapped yet is a #PF, which runs the call again.
uint32_t bios16_video_at(struct dos16 *d);
int bios16_has_screen(struct dos16 *d);
// The `i`th of the port accesses a VGA BIOS makes to set `mode`: 1, and the port -- bit 15 set, a read -- and
// the value; 0 past the last. INT 10h's guest half makes them (bios16.c).
int vga16_mode_write(const struct dos16 *d, uint8_t mode, unsigned i, uint16_t *port, uint8_t *val);
// Glyphs into character map `map` (0-7) of plane 2: n of them, h bytes each, from character `first`.
void vga16_font_load(struct dos16 *d, unsigned map, const uint8_t *src, unsigned h, unsigned first, unsigned n);
// Text mode with nothing in map 0 -- a snapshot from before plane 2 held the fonts: the ROM's font there.
void vga16_font_fill(struct dos16 *d);
// Text cells h lines high, as INT 10h 1110h-1114h set them: the CRTC, the cursor and the BDA's rows.
void vga16_text_cell_h(struct dos16 *d, unsigned h);
void vga16_snapshot(const struct dos16 *d, struct dos16_screen *s);
// A graphics snapshot's pixel (x, y) as `colour` before the attribute controller maps it -- what the
// mode's memory holds, given back by vga16_raw_get() -- through the palette as the scan-out would.
unsigned vga16_raw_get(const struct dos16 *d, unsigned x, unsigned y);
uint8_t vga16_raw_index(const struct dos16 *d, unsigned colour);
// The BIOS's graphics: a pixel set (AL's bit 7 XORs it) and read in the current mode, and a
// character drawn in the BIOS's font for the mode's lines (8x8, 8x14 or 8x16) at a cell, BIOS-style:
// `fg` its colour, bit 7 XOR; 256-colour modes paint the background in `bg`.
int vga16_graphics(const struct dos16 *d);   // the current mode draws pixels
void vga16_pixel_put(struct dos16 *d, unsigned page, unsigned x, unsigned y, uint8_t colour);
uint8_t vga16_pixel_get(struct dos16 *d, unsigned page, unsigned x, unsigned y);
void vga16_glyph(struct dos16 *d, unsigned page, unsigned row, unsigned col, uint8_t ch, uint8_t fg, uint8_t bg);
// The current mode's character cell height: 8, 14 or 16 lines.
unsigned vga16_char_h(const struct dos16 *d);
// A graphics mode's window on `page` scrolled (INT 10h 06h/07h), cells as text has them, the gap in `colour`.
void vga16_scroll(struct dos16 *d, unsigned page, unsigned top, unsigned left, unsigned bottom, unsigned right,
                  unsigned n, int dir, uint8_t colour);

// vbe16.c: the SVGA. Its video memory -- one shared-memory object, mapped once at the top of the arena
// as the linear frame buffer and again at A0000 for the bank CR6Ah names -- made at the first INT 10h
// AH=4Fh (none: AL stays, as a VGA without VESA leaves it); a machine's VESA state reset; the BIOS's half at F000:E000;
// INT 10h AH=4Fh; a BIOS mode set's reset; the banks; a VESA mode's picture and pixels.
int vbe16_init(struct dos16 *d);
void vbe16_bios(struct dos16 *d);
int vbe16_int10(struct dos16 *d);
void vbe16_reset(struct dos16 *d);
void vbe16_bank(struct dos16 *d, uint8_t bank);
uint32_t vbe16_lfb(void);                        // the frame buffer's linear (and physical) address; 0 none
int vbe16_packed(const struct dos16 *d);         // a VESA mode whose pixels are bytes in video memory
void vbe16_snapshot(const struct dos16 *d, struct dos16_screen *s);
uint32_t vbe16_raw_get(const struct dos16 *d, unsigned x, unsigned y);
void vbe16_pixel_put(struct dos16 *d, unsigned x, unsigned y, uint8_t colour);
uint8_t vbe16_pixel_get(const struct dos16 *d, unsigned x, unsigned y);
uint8_t *vbe16_vram(struct dos16 *d);            // video memory, made now if it is not yet; NULL: none to be had

// et4k16.c: the Tseng ET4000 over the VGA (DOS16_VIDEO_ET4000). Its ports, 1 when the port is its own
// (vgacard16.c asks first); whether its 256-colour picture is showing, video memory as the CRTC scans
// it; A000's window put where the banks and chain-4 say; its BIOS modes 2Eh, 30h and 38h (-1 for
// another); and the picture, pixels and mode-set writes for those modes.
// vgacard16.c's latches over the ET4000's memory: plane p's byte at cell[p * stride].
uint8_t vga16_cell_read(struct vga16 *v, const uint8_t *cell, size_t stride);
void vga16_cell_write(struct vga16 *v, uint8_t *cell, size_t stride, uint8_t val);
int et4k16_port_in(struct dos16 *d, uint16_t port, uint8_t *v);
int et4k16_port_out(struct dos16 *d, uint16_t port, uint8_t v);
int et4k16_owns(const struct dos16 *d);
void et4k16_window(struct dos16 *d);
uint8_t *et4k16_plane_cell(const struct dos16 *d, unsigned bank, uint32_t off);   // planes 0-3's bytes there, a 16-colour mode's; NULL: bank 0, in vga16's planes
int et4k16_set_mode(struct dos16 *d, uint8_t mode, int clear);
int et4k16_mode_size(uint8_t mode, unsigned *w, unsigned *h);   // one of its BIOS modes' size; 0 for another
uint32_t et4k16_mmio_rd(struct dos16 *d, uint32_t off, unsigned size);
void et4k16_mmio_wr(struct dos16 *d, uint32_t off, uint32_t v, unsigned size);
void et4k16_snapshot(const struct dos16 *d, struct dos16_screen *s);
unsigned et4k16_raw_get(const struct dos16 *d, unsigned x, unsigned y);
void et4k16_pixel_put(struct dos16 *d, unsigned x, unsigned y, uint8_t colour);
uint8_t et4k16_pixel_get(const struct dos16 *d, unsigned x, unsigned y);
void et4k16_mode_regs(struct vga16 *v, uint8_t mode);   // one of its BIOS modes over 13h's registers
unsigned et4k16_mode_writes(const struct vga16 *v, uint8_t *out, unsigned cap);

// pci16.c: the PCI bus -- configuration mechanism 1 at ports CF8h-CFFh (1 when the port is the bus's)
// and the PCI BIOS, INT 1Ah AH=B1h -- over a host bridge and the 3D card when one is fitted.
int pci16_io(struct dos16 *d, uint16_t port, unsigned size, int out, uint32_t *val);
int pci16_int1a(struct dos16 *d);

// voodoo16.c: a 3dfx Voodoo Graphics (docs/design/voodoo-design.md). Fitted by dos16_set_machine() --
// its memory window the arena's top 16 MB, taken once a process -- and taken out with the machine; its
// PCI configuration space; the emulated millisecond's housekeeping (a swap due at a retrace); and its
// picture, which replaces the VGA's while its pass-through bit says so.
int voodoo16_install(struct dos16 *d);           // 0, or -1: no memory or no room in the arena, no card
void voodoo16_free(struct dos16 *d);
uint32_t voodoo16_cfg_read(struct dos16 *d, unsigned reg);           // the dword at `reg` (a multiple of 4)
void voodoo16_cfg_write(struct dos16 *d, unsigned reg, uint32_t v, uint32_t mask);   // the bytes `mask` names
void voodoo16_tick(struct dos16 *d);
uint32_t voodoo16_hold(struct dos16 *d);         // the instructions of this millisecond that pass waiting for it
int voodoo16_showing(const struct dos16 *d);
// What the card has done since it was fitted (`w16 --stats`), and its picture's generation: the same
// generation, the same picture -- the window skips taking it.
// The frame histograms' buckets (`--stats`' 3d lines): swap to swap in the card's retraces, the
// nearest (1 or fewer, 2, 3, 4, more), and the drawing within it in ms (up to 20, 25, 30, 33, 40, 50,
// more).
#define VOODOO16_FRAME_BUCKETS 5
#define VOODOO16_BUSY_BUCKETS 7
struct voodoo16_counts {
    uint64_t swaps, triangles, pixels, draw_tsc, picture_gen;
    uint64_t cpu_wait_ns, cpu_waits, park_ns, idle_ns;   // voodoo16_internal.h's fields of those names
    uint64_t frame_hist[VOODOO16_FRAME_BUCKETS], busy_hist[VOODOO16_BUSY_BUCKETS];
    uint64_t table_pixels, generic_pixels;       // triangles' pixels by a span compiled for their mode, or not
    uint64_t early;                                 // swaps done before their retrace, the next frame drawn meanwhile
};
void voodoo16_counts(const struct dos16 *d, struct voodoo16_counts *c);
// keyscript16.c: a script typed into the machine (`w16 --keys`, `dos16_check run --keys`) -- its syntax
// is keyscript16.c's top comment's; NULL from new: not a script. ms each emulated millisecond, before
// it runs; stuck: 1 and the {until} the script waits on, when it stopped there.
struct dos16_keys;
struct dos16_keys *dos16_keys_new(const char *text, unsigned at_ms);
void dos16_keys_ms(struct dos16_keys *k, struct dos16 *d, unsigned ms);
int dos16_keys_stuck(const struct dos16_keys *k, char *out, size_t cap);
void dos16_keys_free(struct dos16_keys *k);
void voodoo16_settle(struct dos16 *d);           // all handed to the card drawn: a run's end, its last picture
// The modes program `exe` drew in that no span is compiled for, as lines for voodoo16_modes.h, into the
// file at `path`; no triangle drawn, no file written. The CPU thread has stopped.
void voodoo16_report_missed(struct dos16 *d, const char *exe, const char *path);
void voodoo16_snapshot(const struct dos16 *d, struct dos16_screen *s);
uint32_t voodoo16_window(void);                  // BAR0: the window's linear (and physical) address; 0 none
extern unsigned voodoo16_trace;                  // the register and config accesses still to print to stderr
extern FILE *voodoo16_record;                    // every window write and initEnable, for dos16_check's replay
extern int voodoo16_threads;                     // a card fitted from now on draws on a thread of its own (the window)

#endif
