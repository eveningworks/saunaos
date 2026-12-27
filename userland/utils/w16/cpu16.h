// cpu16.h -- w16's CPU: an interpreter for the 16-bit x86 code a Windows
// 3.x program is made of (8086 to 386 integer instructions, 286
// protected-mode segment loads). The 386's part is what a compiler's /G3
// put in 16-bit segments: 32-bit registers, operand and address sizes
// (the 66 and 67 prefixes, SIB), FS and GS, and its 0F instructions --
// and 32-bit SEGMENTS (the D and B bits), for the Watcom Win386 programs
// whose 32-bit flat code runs in selectors DPMI made (dpmi16.c).
// docs/design/w16-design.md says why it is emulated rather than run natively.
//
// THE PROGRAM IS UNTRUSTED. A segment register holds a SELECTOR into
// w16's own table (struct cpu16_desc), never a host address, and every
// memory access is checked against that segment's limit: a bad access is
// a FAULT that stops the program with CS:IP and a reason, never a read
// outside the segment's host buffer.
//
// Imports are THUNK selectors: when control reaches one (a far call,
// jump or return), the interpreter runs the C function behind it with
// SS:SP at its far return address and its arguments above, then does
// the Pascal `retf n` itself. Calls back into the program (a window
// procedure) go through cpu16_call_far(), which runs the interpreter
// until the callee returns to a sentinel.
#ifndef W16_CPU16_H
#define W16_CPU16_H

#include <stdint.h>

#define CPU16_MAX_DESC 8192          // an LDT's worth
#define CPU16_OWNER_TILE 0xFFFE      // a descriptor's owner: the 2nd or later 64 KiB of a huge block
#define CPU16_OWNER_ALLOC 0xFFFB     // ...a selector the program made itself (AllocSelector, DPMI 0000h),
                                     // the only kind it may free or re-point

enum cpu16_reg { R_AX, R_CX, R_DX, R_BX, R_SP, R_BP, R_SI, R_DI };
enum cpu16_sreg { S_ES, S_CS, S_SS, S_DS, S_FS, S_GS };
#define CPU16_SREGS 6
enum { CPU16_MMIO_VGA, CPU16_MMIO_3D, CPU16_MMIO_BUS, CPU16_MMIO_SLOTS };   // the device windows' slots (mmio[])
#define CPU16_TLB 256    // paging's soft TLB (`tlb`): entries, a power of two

// Flags.
#define F_CF 0x0001
#define F_PF 0x0004
#define F_AF 0x0010
#define F_ZF 0x0040
#define F_SF 0x0080
#define F_TF 0x0100
#define F_IF 0x0200
#define F_DF 0x0400
#define F_OF 0x0800

enum cpu16_kind {
    D_FREE = 0,
    D_CODE,          // execute and read
    D_DATA,          // read and write
    D_THUNK,         // an import: the offset names the function
    D_SENTINEL,      // the return address of cpu16_call_far()
    D_ABSENT,        // code or data marked NOT PRESENT (DPMI's P bit clear): loading it into CS or a segment
                     // register is #NP, which a loader that brings segments in on demand handles -- Borland's
                     // RTM, as Windows' KRNL286 did; its base and limit are the program's own bookkeeping
};

#define CPU16_DF_BIG 0x01    // the D bit (code: 32-bit operands, addresses, EIP) and B bit (stack: ESP)
#define CPU16_DF_LIN 0x02    // the base was SET as a linear address (`lin`): accesses go through the
                             // arena modulo 2^32 (lin16.c), `base` is not used
#define CPU16_DF_CODE 0x04   // D_ABSENT: it is code when present
#define CPU16_DF_DOWN 0x08   // an EXPAND-DOWN data segment (type bit 2): its valid offsets are those ABOVE
                             // `limit`, up to FFFFh, or FFFFFFFFh with the B bit -- a stack that grows
                             // down by lowering its limit. Only with CPU16_DF_LIN: a host buffer holds
                             // limit+1 bytes, so without it nothing fits (cpu16_fits())
#define CPU16_DF_CONF 0x10   // CONFORMING code (type bit 2 of a code descriptor): it runs at its caller's CPL

struct cpu16_desc {
    uint8_t *base;   // host memory, at least limit+1 bytes (unless CPU16_DF_LIN)
    uint32_t limit;  // the highest valid offset; an expand-down segment's highest INVALID one
    uint32_t lin;    // the linear base, when CPU16_DF_LIN
    uint8_t kind;    // enum cpu16_kind
    uint8_t flags;   // CPU16_DF_*
    uint16_t owner;  // the NE segment number, for fault reports; 0 none
    uint8_t dpl;     // the program's own tables' DPL (gpm); 0 for w16's own descriptors, which never check it
};

// The same segment, as a register's hidden descriptor holds it (the owner aside).
static inline int cpu16_same_hidden(const struct cpu16_desc *a, const struct cpu16_desc *b) {
    return a->lin == b->lin && a->limit == b->limit && a->kind == b->kind && a->flags == b->flags &&
           a->base == b->base && a->dpl == b->dpl;
}

// The highest valid offset of a segment: its limit, or an expand-down one's top.
static inline uint32_t cpu16_top(const struct cpu16_desc *d) {
    if (!(d->flags & CPU16_DF_DOWN)) return d->limit;
    return d->flags & CPU16_DF_BIG ? 0xFFFFFFFFu : 0xFFFFu;
}

// Whether [off, off+size) lies inside the segment's limit, as a 386 checks it: below the limit
// for an ordinary segment, above it and below the top for an expand-down one.
static inline int cpu16_fits(const struct cpu16_desc *d, uint32_t off, uint64_t size) {
    if (__builtin_expect(!(d->flags & CPU16_DF_DOWN), 1)) return (uint64_t)off + size - 1 <= d->limit;
    return (d->flags & CPU16_DF_LIN) && off > d->limit && (uint64_t)off + size - 1 <= cpu16_top(d);
}

enum cpu16_fault {
    FAULT_NONE = 0,
    FAULT_GP,        // a bad selector, or an access past a segment's limit
    FAULT_SS,        // the same on the stack
    FAULT_UD,        // an instruction w16 does not implement
    FAULT_DE,        // divide error
    FAULT_INT,       // a software interrupt nobody handles
    FAULT_HLT,       // a privileged instruction
    FAULT_API,       // an import failed or is not implemented
    FAULT_LIMIT,     // the step budget ran out
    FAULT_HALT,      // REAL MODE's HLT, or a BIOS service waiting (bios16.c): not an error -- the slice
                     // ends idle, CS:IP past it, and cpu16_run_for() answers 1
    FAULT_NP,        // a D_ABSENT selector loaded into CS, DS, ES, FS or GS (into SS it is FAULT_SS)
    FAULT_W16,       // something a 386 does that w16 does not (a task switch, paging): a stop, never an exception
    FAULT_DF,        // a fault while changing stacks or delivering one, or a TSS without the stack asked for:
                     // where a 386 raises #TS or #DF, the program ends, the first fault in the reason
    FAULT_PF,        // paging's #PF: CR2 the linear address, fault_err the 386's P, W/R and U/S bits
};

// The x87 (cpu16_x87.c), a 387 as Windows 3.1 on a 386 had one. THE HOST'S
// OWN FPU runs each instruction -- interpreted on a host buffer, or as
// itself in translated code -- so the arithmetic, rounding,
// transcendentals and exception responses are a real x87's.
//
// THE STATE IS LIVE ON THE HOST'S FPU while the CPU runs (`live`): loaded
// at the first x87 instruction, saved into `img` only when something else
// needs the FPU or the image -- cpu16_x87_park(). The CPU parks it before
// every call into host code (an INT, port I/O, a BOP, a thunk, the tick,
// a device window but the 3D card's) and when cpu16_run() or cpu16_step() returns: libc's
// long double functions run on the x87 too.
struct cpu16_x87 {
    uint8_t img[108];        // FNSAVE's image while parked; its pointer fields are the host's, unused
    uint32_t fip;            // the last non-control instruction, as a 387 keeps it
    uint16_t fcs, fop;
    uint32_t fdp;            // ... and its memory operand
    uint16_t fds;
    uint8_t ready;           // 0: FNINIT's state, made on first use
    uint8_t live;            // the state is on the host's FPU, `img` stale
};

struct cpu16;

#define CPU16_TICK_STEPS (1u << 16)   // ~2 ms of a program at w16's speed: what runs "at interrupt time"

// An import was reached: SS:SP holds the far return address, the
// arguments above it. Return the bytes of arguments to pop (the Pascal
// `retf n`), or a negative value after setting a fault.
typedef int (*cpu16_thunk_fn)(struct cpu16 *c, uint16_t sel, uint16_t off);
// INT n. Return 0 when handled, negative after setting a fault.
typedef int (*cpu16_int_fn)(struct cpu16 *c, uint8_t n);
// IN or OUT of `size` bytes (1, 2 or 4) at `port`: an IN sets *val. Return 0, or negative after
// setting a fault. Without one, port I/O is a fault.
typedef int (*cpu16_io_fn)(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val);
// REAL MODE's host call: the BOP (NTVDM's name), C4 C4 nn -- an LES with a register operand, which
// no real 386 runs -- planted in the guest's own memory where the BIOS and DOS would be, so a
// program that hooks a vector and chains on still reaches the host (dos16.c). Return 0, or
// negative after setting a fault. Protected mode asks only from bop_cs: elsewhere C4 C4 is the #UD it
// always was.
typedef int (*cpu16_bop_fn)(struct cpu16 *c, uint8_t n);

// A general register: `e` the 386's 32 bits (EAX), `w` its low word (AX), which a 16-bit write --
// the API side's included -- replaces alone, keeping the high word, as a 386 does. One 32-bit slot
// per register, so translated code (docs/design/w16-jit-design.md) reads EAX as one load. Little-endian:
// `w` IS the low half.
union cpu16_gpr {
    uint32_t e;
    uint16_t w;
};

struct cpu16 {
    union cpu16_gpr r[8];
    uint32_t ip;                 // EIP: 16 bits unless CS is a 32-bit segment
    uint8_t cs32;                // CS's D bit, as the instruction being run found it (cpu16.c keeps it)
    // The x87's control word may leave an exception unmasked. While clear, none can be pending, and
    // translated code asks before no x87 instruction; setting it drops every block (cpu16_x87.c's note_cw()).
    uint8_t x87_traps;
    uint16_t flags;
    uint16_t sreg[CPU16_SREGS];
    // CF PF AF ZF SF OF WHILE TRANSLATED CODE RUNS, those bits of `flags` stale: FLAGS' low byte in the high
    // byte, OF in bit 0 -- what LAHF and SETO AL leave in AX. jit16.c moves them (flags_in(), flags_out()).
    uint16_t jit_fl;
    struct cpu16_desc *desc;     // CPU16_MAX_DESC entries; selector = index << 3 | 7
    // GDT selector 0040h (any RPL), when not 0: the BIOS data area a DPMI host gives its clients, as
    // Windows', NTVDM's and dosemu2's do -- DOS/4GW 1.97 loads it outright. Only the DOS host sets it.
    const struct cpu16_desc *gdt40;
    // A freed LDT selector loaded into DS, ES, FS or GS loads the null selector instead of faulting,
    // when set: what a DOS DPMI host's clients meet. dosemu2 zeroes the segment registers holding a
    // selector it frees; DOS/4GW 1.97's INT 31h wrapper pops the ES it pushed before the client's
    // 0101h freed that very selector (Heretic). Only the DOS host sets it.
    uint8_t freed_null;
    // A write through a readable CODE selector of `desc` goes through instead of #GP, as in DOSBox
    // (Descent 1.5's HMIMDRV.386 writes through CS), when set. Only the DOS host sets it; never in real
    // mode or gpm, and Win16 keeps 3.1's GP fault. Why: docs/decisions/gui-w16.md.
    uint8_t code_writes;
    // Real mode looks like EMM386's V86 mode when set (the DOS machine's memory manager): SMSW and
    // MOV r32,CR0 read PE, and IOPL is 3 whatever POPF or IRET pops. DOS/32A (by IOPL) and PMODE/W
    // (by CR0) then take the DPMI host rather than switching the CPU themselves, which cpu16 cannot.
    // Values from MS-DOS 6.22 with EMM386 RAM on the reference VM. Set through cpu16_real_flags().
    uint8_t v86;
    // The CPU is a 386 when set (a DOS program's Processor setting; Win16 never sets it): the 486's
    // own instructions (BSWAP, CMPXCHG, XADD, INVLPG) are undefined and EFLAGS' AC stays clear.
    // Clear, a 486: AC is what PUSHFD/POPFD and IRETD keep -- how a program tells the two apart. No
    // CPUID either way: the 486s a DOS game knew mostly had none. INVD and WBINVD run on neither.
    uint8_t cpu386;
    uint8_t ac;                  // EFLAGS bit 18, a 486's alignment check: kept, never checked (CR0.AM is clear)
    // The program tried to switch the CPU itself (LGDT, MOV CR0) under `v86` and was stopped for it: it
    // wants HIMEM only (dos16_refused_emm()). Kept with the stop; a new machine clears it.
    uint8_t pe_refused;
    uint8_t trap_skip;          // the instruction just run was INT n, INT3, INTO or loaded SS: no single-step trap
    // `intr` only DELIVERS -- pushes a frame and points CS:IP at a handler, running no program code
    // itself (the DPMI host's dosdpmi16_int()) -- so translated code may take INT n (jit16_far()).
    uint8_t intr_delivers;
    cpu16_thunk_fn thunk;
    cpu16_int_fn intr;
    cpu16_io_fn io;
    cpu16_bop_fn bop;
    void *user;
    int fault;
    uint16_t fault_cs;
    uint32_t fault_ip;
    uint32_t fault_sp;           // ESP as the instruction found it, for a fault it is restarted after
    uint16_t fault_err;          // FAULT_NP's, and FAULT_SS's from a load: the selector, as the 386's error code
    uint8_t fault_limit;         // FAULT_GP/SS was an access past a segment's limit, as a 386 raises it -- not
                                 // one of w16's own (outside the arena): real mode's INT 0Dh takes only these
    // The registers AS THE FAULT FOUND THEM: the calls it unwinds through restore r and sreg, and the
    // rest of its instruction writes what a refused read answered into them (cpu16_fault_undo()).
    union cpu16_gpr fault_r[8];
    uint16_t fault_sreg[CPU16_SREGS], fault_flags;
    char fault_why[96];
    int exited;                  // the program ended (INT 21h 4Ch); exit_code says how
    int exit_code;
    unsigned depth;              // nested cpu16_call_far()s
    uint64_t steps;
    void (*tick)(struct cpu16 *c);   // every CPU16_TICK_STEPS instructions, when set
    struct cpu16_x87 x87;
    // The linear arena (lin16.c), or NULL: the CPU runs without one (the host check).
    uint8_t *lin;
    uint32_t lin_size, lin_origin;
    // DEVICES' MEMORY WINDOWS: while a slot's len is non-zero, the interpreter's loads and stores at
    // arena offsets [lo, lo + len) go to its rd/wr instead of the arena -- DOS's planar VGA
    // (vgacard16.c), whose bytes live in four planes behind latches, a 3D card's registers and
    // memory (voodoo16.c), and upper memory as an empty bus while a device driver's INIT looks at it
    // (dos16.c's dos16_device_load()). An access wholly inside one window is ONE call of its width (1, 2 or 4),
    // so a dword store to a register is one register write; one straddling an edge goes a byte at a
    // time. THE C SIDE'S POINTERS (cpu16_ptr*) STILL REACH THE ARENA -- the x87 bounces its operand
    // (cpu16_x87.c); translated code leaves its block for an access a window covers. mmio_on: any
    // slot open, the hot paths' one test. Set through cpu16_set_mmio().
    // OPENING OR CLOSING A WINDOW FLUSHES EVERY TRANSLATED BLOCK, which compiled its answer in -- unless
    // the slot is `live` (cpu16_mmio_live()): its check is then compiled in even while it is closed,
    // reading jlen (len + size - 1 for an access of 1, 2 and 4 bytes, and of up to 16 in the last; 0 closed) as the block runs,
    // so a window a program opens and closes many times a second (the ET4000's banks) costs no flush.
    // THE 3D CARD'S wr MUST NOT USE THE x87: jit16_card_store() calls it with the program's registers live.
    struct cpu16_mmio {
        uint32_t lo, len;
        uint32_t jlen[4];
        uint8_t live;
        uint32_t (*rd)(struct cpu16 *c, uint32_t off, unsigned size);
        void (*wr)(struct cpu16 *c, uint32_t off, uint32_t v, unsigned size);
    } mmio[CPU16_MMIO_SLOTS];
    uint8_t mmio_on;

    // THE 386'S DESCRIPTOR CACHE, in w16's shape (cpu16.c). Each segment register's descriptor
    // is found once, when the register's value changes, not on every access -- the entry is
    // still read live, so a limit or base w16 changes takes effect at once. CS's bytes are a
    // FETCH WINDOW: [fetch_lo, fetch_lo + fetch_n) of the segment at fetch_host, rebuilt when CS
    // or desc_gen changes; whoever changes a descriptor in place calls cpu16_desc_changed().
    const struct cpu16_desc *segc[CPU16_SREGS];
    uint16_t segc_sel[CPU16_SREGS];
    const uint8_t *fetch_host;
    uint32_t fetch_lo, fetch_n, fetch_gen, desc_gen;
    uint16_t fetch_sel;
    uint16_t sentinel;           // cpu16_call_far()'s return selector, 0 until the first call

    // REAL MODE (cpu16_set_real()): a segment register holds a paragraph, not a selector. Loading
    // one writes only the BASE of its HIDDEN descriptor, rm[s], as a 386 does -- linear base sel << 4
    // from lin_origin, any access -- and KEEPS ITS LIMIT, FFFFh unless the program's own protected mode
    // (gpm) left a bigger one: UNREAL MODE, which Ultima VII's and Comanche's memory managers run in.
    // mem(), the fetch window and the stack run unchanged through segc[]. `rm_tmp` answers the C side's
    // sel:off pointers. INT n goes through the vector table at linear 0. A20 is on: FFFF:0010 is the
    // HMA, not a wrap to 0. cpu16_set_real() puts every limit back to FFFFh.
    uint8_t real;
    struct cpu16_desc rm[CPU16_SREGS], rm_tmp;

    // THE PROGRAM'S OWN PROTECTED MODE (gpm; `real` is 0): a program that set CR0.PE itself, with
    // nothing beneath it to say no -- the DOS machine's `HIMEM only: real mode` memory manager. Its
    // selectors index ITS tables, in its memory (gdtr, its LDT through ldtr), read into rm[s] AT THE
    // LOAD as a 386's descriptor cache is, so clearing PE keeps them (unreal mode). INT n, exceptions
    // and interrupts go through its IDT, at CPL 0 to 3 with a 386's privilege checks: segment loads,
    // call gates, a TSS's stack for an interrupt or call inward, RETF and IRET outward, IOPL and the
    // TSS's I/O bitmap. A task switch (a task gate, a TSS as a far target, IRET with NT) and paging stop
    // the program, named. Not w16's own protected mode, whose selectors are `desc` (a Win16 or DPMI
    // program's).
    uint8_t gpm;
    uint8_t cpl;                 // gpm's privilege level, CS's RPL; 3 in V86 mode; 0 elsewhere
    // V86 MODE (EFLAGS.VM), entered by the program's own IRETD at CPL 0 -- a V86 monitor's, as EMM386's
    // and Windows' enhanced mode's. Segments are paragraphs as in real mode, so `real` is SET and `gpm`
    // clear while it lasts (real mode's addressing and its BOP hold), but every interrupt, exception and
    // IRQ goes through the program's IDT to ring 0 on the TSS's stack, and CLI, STI, PUSHF, POPF, INT n
    // and IRET are IOPL-sensitive, port I/O the I/O bitmap's. Not `v86`, which is real mode's face.
    // Translated as real mode, those left to the interpreter (jit16_x86.c's supported16()).
    // docs/design/dos-design.md, "Windows 3.11's own enhanced mode".
    uint8_t vm;
    struct cpu16_desc tss;       // LTR's TSS as the 386 caches it: linear base, limit, CPU16_DF_BIG a 386 one
    uint8_t pe_ever;             // this program switched the CPU itself, or ran code at an outer ring (speed's auto); EXEC clears it
    uint32_t cr0, cr2, cr3, dr[8];
    // PAGING (CR0.PG, which needs PE: the program's own protected mode and V86 mode; cpu16.c's
    // "paging"). Every linear address the program and the C side use goes through its page tables
    // to a PHYSICAL one, an arena offset from lin_origin; `tlb` keeps the last translations, a
    // direct-mapped soft TLB holding no host pointer (QEMU's softmmu shape), emptied by a CR3 load,
    // INVLPG and a change of PG or WP -- each also a cpu16_desc_changed(), so whatever trusted a
    // translation while desc_gen stood (the JIT's jump cache, the fetch window) looks again. An access
    // whose pages are not physically contiguous goes through a bounce buffer written back when the
    // instruction ends. Translated code probes `tlb` inline (jit16_x86.c's pg_probe()).
    uint8_t pg;
    uint8_t in_bop;              // a host call (the BOP) is running: a page it reaches that is absent is its #PF
    // An entry: `page` the linear page + 1 (0 empty), `frame` its physical frame, `perm` CPU16_TLB_*
    // -- what the walk allowed, and whether D is set already. Translated code reads it as laid out.
    struct cpu16_tlb { uint32_t page, frame; uint8_t perm; } tlb[CPU16_TLB];
    struct cpu16_table { uint32_t base; uint16_t limit; } gdtr, idtr;
    uint16_t ldtr, tr;
    struct cpu16_desc ldt;       // LLDT's descriptor (its base and limit), as the 386 caches it
    // PROTECTED MODE's host calls: a BOP run from this code selector is one (a DPMI host's stubs,
    // dosdpmi16.c); from any other it is the #UD it always was. 0: none.
    uint16_t bop_cs;

    // THE JIT (jit16.c), or NULL: code translated to x86-64 -- 32-bit flat code, 16-bit code (a Win16
    // program's, an RTM program's) and DOS's real-mode code. The interpreter stays the
    // reference -- a translated block that meets anything it does not handle hands the instruction
    // back here. `jit_lines` marks each 64-byte line of the arena that translated code was made
    // from: a store into a marked line (cpu16.c's mem(), cpu16_ptr32(), lin16's free) drops the
    // blocks there first. `jit_probe` says control just moved (a jump, call or return), which is
    // the only moment the run loop asks whether a translated block starts here. `jit_smc` is a bit
    // per arena byte: a store landed there while translated code was made from its line --
    // self-modifying code, whose operands a block then reads as it runs (jit16.c).
    struct jit16 *jit;
    uint8_t *jit_lines;
    uint8_t *jit_smc;
    uint8_t jit_probe, jit_resume;
    // A far transfer taken for translated code (jit16_far()): one whose target is not a present code
    // segment -- a thunk, a sentinel, an absent or bad selector, past the limit -- or an INT n whose
    // `intr` does more than deliver, sets jit_declined and changes nothing of CS:IP, for the caller
    // to put the rest back and leave the instruction to the interpreter.
    uint8_t jit_far, jit_declined;
    // THE SEGMENT REGISTERS AS TRANSLATED 16-BIT CODE SEES THEM (jit16.c's jseg_sync()): each one's base
    // as an arena offset and how far a read and a write may reach (its limit + 1, cut at the arena's end;
    // 0 for a register translated code may not use -- a null selector, a write to code, a segment
    // outside the arena). READ AT EVERY ACCESS, not compiled in, so a segment load the interpreter does
    // from inside a block (LES, POP ES) holds for the next instruction: jit16.c refreshes it before a
    // block runs and after each call-out. Valid while jseg_sel is sreg, jseg_gen is desc_gen and
    // jseg_mode the mode it was made in: one value is a V86 paragraph and a selector in turn.
    struct cpu16_jseg { uint32_t k, rend, wend; } jseg[CPU16_SREGS];
    uint16_t jseg_sel[CPU16_SREGS];
    uint32_t jseg_gen;
    uint8_t jseg_valid, jseg_ss_big;   // ...and SS's B bit: a 16-bit block made for it pushes on ESP, else SP
    uint8_t jseg_mode;                 // jit16_internal.h's jit_mode()
    // Translated code -- a block looping to its own start, blocks chained to each other -- runs a block
    // only if all of it fits before jit_stop (jit16.c sets it), so a run ends where the interpreter's
    // would; jit_early says it left before an instruction it could not do, which the interpreter takes
    // next, or (JIT_EARLY_FULL) that the next block did not fit.
    uint64_t jit_stop;
    // The host's device made an interrupt deliverable mid-slice (an unmask, an EOI, a port write that
    // raised one): a budgeted run stops after this instruction so the host takes it, as the chip would.
    uint8_t cut;
    uint8_t jit_early;
    // The block that left translated code at its end -- an exit taken, a lookup missed, the budget
    // reached -- and which of its direct exits (0xFF: none to chain): jit16.c links that exit to the
    // block it runs next. Set by translated code only; the dispatcher clears it before each run.
    void *jit_from;
    uint8_t jit_exit;
    // A WAIT LOOP passes its time idle (jit16.c's jit16_spin()): wait_skip, the host's say-so -- a DOS
    // machine's, whose run loop (pc16.c) moves its clock to the next event when the translated loop
    // sets `waiting` and cuts the slice. A Windows program's runner has no such clock: never set there.
    uint8_t wait_skip, waiting;
};

// Slot `slot`'s device window (mmio[]) opened at [lo, lo + len), or closed with len 0. Translated
// code checks for a window only while it is open, so a change drops it all (jit16_flush()) -- but for
// a live slot's len, which its blocks read as they run.
void cpu16_set_mmio(struct cpu16 *c, int slot, uint32_t lo, uint32_t len);
void cpu16_mmio_live(struct cpu16 *c, int slot, int live);   // translated code reads the slot's size as it runs
// The slot whose window [off, off + len) overlaps, or -1; `p` a host pointer the CPU resolved.
int cpu16_mmio_hit(const struct cpu16 *c, const uint8_t *p, uint32_t len);
// A load or store of `size` bytes at `p` (cpu16_mmio_hit()'s slot `slot`) through its window, an
// access straddling an edge a byte at a time.
uint32_t cpu16_mmio_load(struct cpu16 *c, int slot, const uint8_t *p, unsigned size);
void cpu16_mmio_store(struct cpu16 *c, int slot, uint8_t *p, uint32_t v, unsigned size);

// A descriptor was changed in place (its base, limit or kind): CS's fetch window is rebuilt.
static inline void cpu16_desc_changed(struct cpu16 *c) { c->desc_gen++; }

// Selectors.
static inline uint16_t cpu16_sel(unsigned index) { return (uint16_t)(index << 3 | 7); }
static inline unsigned cpu16_index(uint16_t sel) { return sel >> 3; }

// A free descriptor slot (from 1; index 0 is the null selector), or 0.
uint16_t cpu16_alloc(struct cpu16 *c, uint8_t kind, uint8_t *base, uint32_t limit, uint16_t owner);
// `n` selectors in a row, one step (8) apart, tiling `size` bytes at `base` 64 KiB each: a huge block.
// EACH ONE'S LIMIT RUNS TO THE BLOCK'S END, as Windows 3.1's enhanced mode set them: 16-bit code steps
// a selector at a time, and 386 code takes the first with a 32-bit offset (DK's WinG pixels).
// The first has owner `owner`, the others `tail_owner`. 0 when no run of n is free.
uint16_t cpu16_alloc_run(struct cpu16 *c, unsigned n, uint8_t kind, uint8_t *base, uint32_t size, uint16_t owner,
                         uint16_t tail_owner);

// A selector's LINEAR base (lin16.c): 0, or -1 for one that has no memory in the arena.
int cpu16_linear_base(struct cpu16 *c, uint16_t sel, uint32_t *out);
// Set it, as DPMI 0007h does: from then on the selector reaches the arena at that linear address.
void cpu16_set_linear_base(struct cpu16 *c, uint16_t sel, uint32_t lin);
// The host bytes [lin, lin+len) of the arena, or NULL when they are not all inside it. Under paging
// (`pg`), through the page tables at ring 0's privilege: a bounce buffer when the pages are not
// physically contiguous -- written back, whether or not anything was stored, when the instruction
// running ends (cpu16_pg_commit()) -- and NULL for a page not present or refused, which RAISES #PF
// WHILE A BOP RUNS (`in_bop`): the host call is the instruction that touched it, run again once the
// program's handler has mapped the page (WIN386 maps a VM's first megabyte as it pleases). Outside
// a BOP it raises nothing.
uint8_t *cpu16_linear_ptr(struct cpu16 *c, uint32_t lin, uint32_t len);
// The same for bytes the host will STORE to: the walk sets D, as the store would have, or a pager
// (WIN386's) takes the page for clean and drops what the host wrote.
uint8_t *cpu16_linear_ptr_rw(struct cpu16 *c, uint32_t lin, uint32_t len, int write);
// Every page of [lin, lin+len) present (for a write, writable) under paging, or -1 with #PF raised
// as cpu16_linear_ptr() raises it: a host call that changes more than memory -- allocates, reads a
// file -- asks first, so running it again after the fault does nothing twice. 0 without paging.
int cpu16_touch(struct cpu16 *c, uint32_t lin, uint32_t len, int write);
// The host bytes [phys, phys+len) of the arena, paging or not: what a device's DMA and DOS's own
// tables in conventional memory reach (docs/design/dos-design.md, "Paging").
uint8_t *cpu16_phys_ptr(struct cpu16 *c, uint32_t phys, uint32_t len);
// Paging's bounce buffers written back now: what the C side wrote through cpu16_linear_ptr() outside
// an instruction lands before the next one runs. step() and an interrupt's delivery call it; a
// snapshot calls it before reading memory.
void cpu16_pg_commit(struct cpu16 *c);
extern unsigned cpu16_bounce_live;       // how many wait to be: the arena's bytes may be older than theirs
// The soft TLB emptied (cpu16.h's `tlb`): after the page tables changed under a translation, as a
// CR3 load does it -- and after a snapshot is restored.
void cpu16_tlb_flush(struct cpu16 *c);
// A TLB entry's perm: user reads, user writes, ring 0's writes (all unless CR0.WP), D set already.
enum { CPU16_TLB_UR = 1, CPU16_TLB_UW = 2, CPU16_TLB_SW = 4, CPU16_TLB_D = 8 };
// Translated code's TLB miss: the walk for `lin` (`how` bit 0 a write, bit 1 a user access) filling
// its entry, A and D set as the interpreter sets them. 0: filled; else the access faults, and the
// block leaves for the interpreter to raise #PF. Raises nothing itself.
uint32_t cpu16_tlb_fill(struct cpu16 *c, uint32_t lin, uint32_t how);

// --- for the JIT (jit16.c) ----------------------------------------------------

#define CPU16_JIT_LINE 6             // a code line is 64 bytes: jit_lines[arena offset >> 6]

// The host bytes of CS:ip and how many follow it in CS's fetch window (0: none -- ip is outside
// the segment, the arena, or CS is no code segment). The window is rebuilt as an instruction
// fetch would rebuild it.
const uint8_t *cpu16_code_at(struct cpu16 *c, uint32_t ip, uint32_t *avail);
// One instruction at CS:EIP, interpreted, for a translated block that lacks it (jit16.c's call-out):
// cpu16_step() without the count, which the block keeps.
void cpu16_jit_step(struct cpu16 *c);
// A segment register's descriptor through the descriptor cache, or NULL.
const struct cpu16_desc *cpu16_seg(struct cpu16 *c, int s);
// A selector's descriptor, as a load of it would read it, or NULL: not loaded, no checks made.
const struct cpu16_desc *cpu16_desc_of(struct cpu16 *c, uint16_t sel);
// MOVS, REP'd when `rep` (CX the count, ESI/EDI/ECX when `a32`), of `w` (0 bytes, 1 words, 2 dwords)
// from segment register `src`: done in one copy and 1, its repetitions counted as string_op()'s are --
// else 0 with nothing changed, for the instruction's own loop (a device window open, an index that
// wraps, ranges that overlap or that would fault).
int cpu16_movs(struct cpu16 *c, int w, int a32, int rep, int src);
// A store into [p, p+len) of host memory is about to happen: the translated code made from any
// of it is dropped first. Cheap when nothing there was translated (one byte read per 64).
void cpu16_jit_store(struct cpu16 *c, const uint8_t *p, uint32_t len);

// Load a segment register as a mov would: checked against the table.
int cpu16_load_sreg(struct cpu16 *c, int s, uint16_t sel);
// ...in w16's own protected mode (not real mode, not the program's own tables), without loading it:
// the selector the register would take (`sel`, or 0 for a client's stale copy of one it freed), or -1
// for a load that faults. Never CS.
int cpu16_pm_sreg_to(struct cpu16 *c, int s, uint16_t sel);
// ...in the program's own protected mode (gpm): loaded from its tables as cpu16_load_sreg() loads it, or
// -1 for a load that would fault, with nothing changed and no fault raised. Never CS.
int cpu16_gpm_sreg(struct cpu16 *c, int s, uint16_t sel);
// ...and its 16-bit far CALL (9A) or JMP (EA) to sel:off, or RETF pop (CA, CB), at c->ip with `next` the
// instruction after: the interpreter's own transfer without decoding the instruction (jit16_gpm_far()).
// A fault is raised as the interpreter raises it, at c->ip.
void cpu16_gpm_far16(struct cpu16 *c, int op, uint16_t sel, uint16_t off, uint16_t pop, uint32_t next);
// ...CS:IP = sel:off for one whose stack work translated code did, when it is the common case -- a
// present 16-bit code segment, no gate, the same ring, a RETF's (`ret`) rules or a CALL's and JMP's -- 1;
// else 0 with nothing changed and nothing raised, for cpu16_gpm_far16() to do it whole.
int cpu16_gpm_cs_to(struct cpu16 *c, int ret, uint16_t sel, uint32_t off);

// IN or OUT of AL, AX or EAX (`w` 0, 1, 2) for translated code, as the interpreter does it: 1 done (a
// fault the device raised in c->fault), 0 not done -- no ports, or a privilege that reads the TSS's
// I/O bitmap, the interpreter's.
int cpu16_port(struct cpu16 *c, uint16_t port, int w, int out);
// POPF's popped value `v` into FLAGS (and a POPFD's AC), masked as the mode masks it.
void cpu16_popf(struct cpu16 *c, uint32_t v, int o32);

// FLAGS as real mode keeps a popped or restored word: a 386's bits, IOPL and NT included, and IOPL 3
// whatever `f` says while real mode looks like V86 (`v86`); in real V86 mode (`vm`) the monitor's
// IOPL, which V86 code cannot change. Every write of real mode's FLAGS goes
// through it -- POPF, IRET, the DOS host's own returns, a DPMI raw switch down -- or IOPL comes back
// clear and DOS/32A switches the CPU itself.
static inline uint16_t cpu16_real_flags(const struct cpu16 *c, uint16_t f) {
    if (c->vm) return (uint16_t)((f & 0x4FD5) | 0x0002 | (c->flags & 0x3000));   // a monitor's IOPL stays
    return (uint16_t)((f & 0x7FD5) | 0x0002 | (c->v86 ? 0x3000 : 0));
}

// Run until the program exits, faults, or a cpu16_call_far() at this
// depth returns. max_steps 0: no budget.
int cpu16_run(struct cpu16 *c, uint64_t max_steps);
// Run at most n instructions as a host's time slice: 0 when they ran or the program exited, 1 when
// real mode HALTED (FAULT_HALT, cleared: the machine is idle until an interrupt), -1 on a fault.
// Unlike cpu16_run()'s budget, the slice ending is not a fault.
int cpu16_run_for(struct cpu16 *c, uint64_t n);
// REAL MODE's hardware interrupt, as the CPU takes one between instructions: FLAGS, CS and IP pushed,
// IF and TF cleared, CS:IP from vector n -- in V86 mode through the program's IDT instead, to its V86
// monitor (cpu16_irq_gpm()). The caller checked IF.
void cpu16_irq_real(struct cpu16 *c, uint8_t n);
// Enter or leave real mode; the segment registers' hidden descriptors are rebuilt on next use, a real
// mode's limits FFFFh again.
void cpu16_set_real(struct cpu16 *c, int on);
// THE PROGRAM'S OWN PROTECTED MODE (gpm): hardware interrupt n through its IDT, as the CPU takes one
// between instructions (the caller checked IF); and the fault just raised delivered through it as the
// exception it is -- 0 when delivered, -1 when it is not one (a w16 stop) or the IDT has no gate for it,
// which ends the program as the fault always did (a 386 would shut down).
void cpu16_irq_gpm(struct cpu16 *c, uint8_t n);
int cpu16_gpm_exception(struct cpu16 *c);

// One instruction (its prefixes included). Negative after a fault.
int cpu16_step(struct cpu16 *c);

// Call SEL:OFF with `nargs` words already pushed by the caller (Pascal
// order), DS and AX as the callee expects; returns when it returns.
// The result is in DX:AX. Negative after a fault.
int cpu16_call_far(struct cpu16 *c, uint16_t sel, uint16_t off);

// Stack and memory helpers for the API side (all checked; a failed one
// sets a fault and returns 0).
void cpu16_push(struct cpu16 *c, uint16_t v);
uint16_t cpu16_pop(struct cpu16 *c);
void cpu16_push32(struct cpu16 *c, uint32_t v);
uint32_t cpu16_pop32(struct cpu16 *c);
uint16_t cpu16_arg(struct cpu16 *c, unsigned byte_off);   // SS:SP+4+byte_off
uint8_t *cpu16_ptr(struct cpu16 *c, uint16_t sel, uint16_t off, uint32_t len, int write);
uint8_t *cpu16_ptr32(struct cpu16 *c, uint16_t sel, uint32_t off, uint32_t len, int write);   // a 32-bit offset
// The bytes at segment register `s`'s offset `off`, through the descriptor the register holds -- an
// unreal-mode limit, a GDT entry as it was loaded -- not one made again from its selector's value, as
// cpu16_ptr32() makes it (the x87's memory operands). NULL and a fault outside it.
uint8_t *cpu16_ptr_sreg(struct cpu16 *c, int s, uint32_t off, uint32_t len, int write);
uint32_t cpu16_room(struct cpu16 *c, uint16_t sel, uint32_t off, int write);   // bytes from sel:off to its end, 0 none; no fault
// cpu16_ptr_sreg()'s bytes to read, NULL past the segment -- and no fault: a look, not an access.
const uint8_t *cpu16_peek_sreg(struct cpu16 *c, int s, uint32_t off, uint32_t len);
// `len` bytes at linear `lin` through the page tables as they stand, within one page: NULL when a page
// is not present or the bytes cross into the next. A look: no fault, no TLB entry, no A or D bit set.
const uint8_t *cpu16_peek_lin(struct cpu16 *c, uint32_t lin, uint32_t len);
// A WATCH ON THE PROGRAM'S OWN PROTECTED MODE AND V86 MODE (dos16_check --vxd-trace), when set: every
// INT n (`soft` 1, IP past it) and exception (0, IP at the faulting instruction, `err` its error code or
// -1), just before it goes through the program's IDT. A global, not a field: a snapshot holds struct cpu16.
extern void (*cpu16_gpm_trace)(struct cpu16 *c, uint8_t n, int soft, int err);
// A NUL-terminated string at sel:off, at most cap-1 bytes copied; -1 bad.
int cpu16_str(struct cpu16 *c, uint16_t sel, uint16_t off, char *out, unsigned cap);

void cpu16_set_fault(struct cpu16 *c, int kind, const char *why);
// The general registers but SP, and the flags, as the faulted instruction found them: before its handler runs.
void cpu16_fault_undo(struct cpu16 *c);
const char *cpu16_fault_name(int kind);

// --- the x87 ------------------------------------------------------------------
//
// An UNMASKED exception does what a PC's did: nothing until the next
// waiting FPU instruction or FWAIT, which then raises INT 75h (IRQ 13,
// the coprocessor's) with IP back at itself, so returning re-runs it.
// The INT 75h handler must clear the exception or that loops.

#define X87_IE 0x01
#define X87_DE 0x02
#define X87_ZE 0x04
#define X87_OE 0x08
#define X87_UE 0x10
#define X87_PE 0x20
#define X87_SF 0x40

// One ESC instruction (opcode D8-DF and its ModRM byte), for cpu16.c:
// `seg` is the memory operand's segment register (-1 for a register
// form), `off` its offset, `cs:ip` where the instruction began; `o32` the
// operand size, which picks FLDENV/FNSTENV/FRSTOR/FNSAVE's 16-bit (14/94
// bytes) or 32-bit (28/108) protected-mode layout.
void cpu16_x87_op(struct cpu16 *c, uint8_t op, uint8_t modrm, int seg, uint32_t off, uint16_t cs, uint32_t ip,
                  int o32);
// Does this ESC instruction wait (check for a pending exception first)?
int cpu16_x87_waits(uint8_t op, uint8_t modrm);
// The unmasked exceptions pending (X87_*), 0 when none.
unsigned cpu16_x87_pending(struct cpu16 *c);
// One instruction on a HOST buffer as its memory operand (`mem` is that
// many bytes, read and written as the instruction does), for an API that
// works on the program's FPU (WIN87EM). Returns the unmasked exceptions it
// raised, -1 for an instruction that is not a 387's.
int cpu16_x87_exec(struct cpu16 *c, uint8_t op, uint8_t modrm, uint8_t *mem);
// The state as FNSAVE's 32-bit image, as the program sees it (its control
// word, ES and B), and back.
void cpu16_x87_save(struct cpu16 *c, uint8_t out[108]);
void cpu16_x87_load(struct cpu16 *c, const uint8_t in[108]);
uint16_t cpu16_x87_status(struct cpu16 *c);
void cpu16_x87_set_cw(struct cpu16 *c, uint16_t cw);
int cpu16_x87_masked(struct cpu16 *c);   // every exception masked now
void cpu16_x87_restored(struct cpu16 *c);   // the image came from a snapshot: x87_traps from its control word
void cpu16_x87_clear(struct cpu16 *c);      // FNCLEX
void cpu16_x87_init(struct cpu16 *c);       // FNINIT
// The state from the host's FPU into `img` (FNSAVE, which leaves the host's FPU initialised), when
// it is live; and onto it (FRSTOR), parking any other CPU's first -- translated code calls this.
void cpu16_x87_park_live(struct cpu16 *c);
void cpu16_x87_enter(struct cpu16 *c);
// FST (or FSTP: `pop`) of ST(0) as a float into *v, the state live and staying so: 1, or 0 with nothing
// done -- parked, or an exception unmasked, which may keep the store from happening.
int cpu16_x87_fst32(struct cpu16 *c, int pop, uint32_t *v);
static inline void cpu16_x87_park(struct cpu16 *c) { if (c->x87.live) cpu16_x87_park_live(c); }
// May translated code run this ESC instruction AS ITSELF on the host's FPU (jit16_x86.c)? -1 when
// not (the environment forms, FNINIT and the other control register forms, FNSTSW AX, what a 387
// lacks); else its memory operand's bytes, 0 for a register form. *write: it stores to memory;
// *control: it leaves the instruction and operand pointers alone.
int cpu16_x87_native(uint8_t op, uint8_t modrm, int *write, int *control);

#endif
