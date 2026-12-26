// jit16_internal.h -- what jit16.c (the block cache, the dispatcher, invalidation) and
// jit16_x86.c (decoding a guest block and emitting its x86-64) share. Split by concern, as
// userland/apps/system/toywm/ is: the cache knows nothing of x86 encodings, the translator
// nothing of hash tables.
#ifndef W16_JIT16_INTERNAL_H
#define W16_JIT16_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include "cpu16.h"
#include "jit16.h"

#define JIT_MAX_INSNS 64             // a block's guest instructions, at most
#define JIT_CODE_MAX  (32u * 1024)   // its host code, at most (64 instructions' worst case and exits)
#define JIT_NO_REL    0xFFFFFFFFu    // a block whose code is outside the arena (a test's segments)
#define JIT_EXITS     2              // a block's direct exits that may be chained: a Jcc's two arms
#define JIT_EARLY_FULL 2             // c->jit_early: the block did not fit in the run's budget and ran none of it
#define LINE_CODE 1                  // c->jit_lines: a live block's code is here
#define LINE_SMC  2                  // ...a block here was dropped by a store: every store is seen

struct jblock;

// A WAIT LOOP: a block that branches to its own start, every instruction a load, a store, a move or
// arithmetic on registers and memory -- no I/O, no call, no stack -- and no register carried from one
// pass to the next (each it writes, it writes before it reads). One pass then depends only on the
// memory its operands name, so two loop heads in a row with the same values there mean every pass
// after is the same pass, until something outside the program -- an interrupt -- changes that
// memory: PCSX2's wait-loop detection, Dolphin's idle skipping. jit16_x86.c finds one as it
// translates; jit16_spin() compares the values at each loop head. THE IDLE TIME ENDS AT THE NEXT
// EVENT OR THE MILLISECOND'S END (pc16.c), and the host writes a program's memory only in an
// interrupt or between milliseconds (a key, the mouse, a snapshot): nothing changes unseen meanwhile.
#define JIT_SPIN_OPS 6
struct jspin {
    struct jspin_op { int8_t seg, base, index; uint8_t scale, size, a16; int32_t disp; } op[JIT_SPIN_OPS];
    uint32_t val[JIT_SPIN_OPS];      // each operand's value at the last loop head
    uint64_t at;                     // c->steps at that head, 0 none: a pass ago is `n` before this one
    uint32_t n;                      // a pass's instructions
    uint8_t nop;
};
// At a wait loop's head, `done` the run's count not yet in c->steps: 0 to go round again, 1 when the
// pass changed nothing -- c->waiting and c->cut set, for the block to leave and the host to pass the
// time to its next event idle.
uint32_t jit16_spin(struct cpu16 *c, struct jspin *s, uint64_t done);

// The mode a block is made in, its key's: 0 w16's own protected mode (a Win16 or DPMI program's), 1 real
// mode, 2 the program's own protected mode (cpu16.h's gpm) at CPL 0, whose selectors are its tables'; 3
// V86 mode; 4-6 gpm at CPL 1-3. JIT_MODE_PG on top under paging: its accesses probe the soft TLB, a
// user one (CPL 3) as such. A CPL is in the key for the TLB's user bit and because an outer ring's
// CLI and STI are the interpreter's (IOPL); V86 mode's are always (jit16_x86.c's supported16()).
#define JIT_MODE_PG 8
static inline uint8_t jit_mode(const struct cpu16 *c) {
    uint8_t m = c->vm ? 3 : c->real ? 1 : c->gpm ? (c->cpl ? 3 + c->cpl : 2) : 0;
    return (uint8_t)(m | (c->pg ? JIT_MODE_PG : 0));
}

// An operand a block reads from guest memory as it runs instead of compiling it in -- an immediate
// or displacement the program rewrites (jit16.c) -- by its arena offset: a store that lands inside
// fields alone leaves the block alone.
struct jfield {
    uint32_t rel;
    uint8_t n;
};

// A direct exit: a JMP rel32 at code + at that goes to its stub (code + out), which leaves the block,
// until jit16.c CHAINS it -- patches it to go straight into the block for `ip` (QEMU's goto_tb).
// Each linked exit is on its target's `in` list, so dropping the target can point it back.
struct jexit {
    uint32_t at, out;                // the JMP's rel32 and the stub, as offsets in the block's code
    uint32_t ip;                     // the EIP it goes to
    struct jblock *to;               // the block it is linked to, or NULL
    struct jblock *next;             // the next exit linked to `to`: its block...
    uint8_t next_i;                  // ...and which of its exits
};

// THE FAR SITE: a 16-bit block's last far CALL, JMP or RETF of the program's own protected mode -- CS's
// entry as it was read, what loading it made of CS, and the block it went on into with what jc_get()
// checked it by -- so the next one to the same sel:off whose entry still holds those bytes is done from
// here alone (jit16_gpm_far_to()). A block ends at its far transfer, so it has at most one. Valid while
// no block was dropped and no INVLPG came (a CR3 load moves desc_gen); a flush frees it with its block.
// Neither the mode nor CPL is kept: a block runs in the mode it was made in.
struct jfar {
    const uint8_t *code;             // the target's way in (code + reseg), or NULL
    uint64_t raw;                    // CS's entry's eight bytes
    uint32_t ip, gen, drops, invlpgs;
    uint16_t sel;                    // as the instruction named it: its RPL is part of the check
    uint8_t ssbig;
    uint8_t ret;                     // a RETF's rules for CS's load (cpu16_gpm_cs_to()): set at translation
    struct cpu16_jseg g;             // what loading it makes of CS: its reach...
    struct cpu16_desc d;             // ...and its hidden descriptor
};

// A translated block, valid while CS, DS and SS are the selectors -- and the descriptors -- it
// was made for: its memory accesses are compiled against their bases and limits. A 16-bit one
// (b16) is valid while CS is: it reads its segments' bases and limits as it runs (jit16.c).
struct jblock {
    const uint8_t *host;             // the guest code's first byte
    uint32_t ip, len;                // its EIP and how many bytes of guest code it covers
    uint32_t ninsn;                  // instructions; a block that returns fewer left early
    uint32_t rel;                    // arena offset of `host`, or JIT_NO_REL
    uint16_t cs, ds, ss;
    struct cpu16_desc cs_d, ds_d, ss_d;
    uint32_t gen;                    // c->desc_gen when the descriptors were last seen equal
    uint32_t entry;                  // the function's offset in its code (an epilogue comes first)
    uint32_t body;                   // ...and its first instruction's, past the prologue: a chained jump's way in
    uint32_t reseg;                  // ...and the prologue's loads of DS's and SS's bases before it: a lookup's
                                     // way in, from a block compiled for other ones (jit16_lookup())
    uint8_t *code;                   // its host code in the arena
    uint32_t (*fn)(struct cpu16 *c);
    struct jexit exit[JIT_EXITS];
    uint8_t nexit;
    uint8_t in_i;                    // the first exit linked here: in's exit[in_i]
    struct jblock *in;
    struct jblock *unlink_next;      // dropped with exits still linked to it: jit16.c's list to point back
    struct jblock *page_next;        // the other blocks of its arena page
    struct jblock *all_next;         // every block, for the flush
    struct jfield *fields;           // its operands read as it runs (malloc'd), nfields of them
    uint32_t nfields;
    struct jspin *spin;              // a wait loop's operands (malloc'd), or NULL
    int16_t stop;                    // the opcode it ended BEFORE for want of it (0F xx: 256 + xx), or -1
    uint8_t live;
    uint8_t b16;                     // 16-bit code: its accesses read c->jseg, and DS and SS are not its key
    uint8_t ssbig;                   // ...made for a stack whose B bit is set (ESP): its key's, jit16_x86.c's ss_kind()
    uint8_t mode;                    // jit_mode(): real mode's CS is a paragraph, and the program's own
                                     // protected mode keeps FLAGS as real mode does -- each its own key
    struct jfar far;                 // its far transfer's last target (THE FAR SITE)
};

// A translated block's call into the interpreter for one instruction it lacks (at c->ip, flags
// written back): 0 to run on at `next`, 1 to leave (c->ip is right) -- after a fault it raised too,
// counted as run() counts it -- 2 for an x87 instruction with an exception pending (leave, the
// instruction not run and not counted). `op` (0F xx at
// 256 + xx) is counted. `done`: the instructions the block's run has completed and not yet
// returned, added to c->steps FIRST, so the instruction sees the time it runs at (a PIT read); the
// block then counts from -index (jit16_x86.c's callout()).
uint32_t jit16_callout(struct cpu16 *c, uint32_t next, uint32_t op, uint64_t done);

// cpu16_popf() from a block: the popped FLAGS where translated code keeps them too.
void jit16_popf(struct cpu16 *c, uint32_t v, int o32);

// A MOVS (REP'd or not) a block calls out: jit16_callout()'s contract, done by cpu16_movs()'s one
// copy when it can and by the interpreter when not. `how`: the size (0-2), a 32-bit address << 2,
// REP << 3, the source's segment register << 4.
uint32_t jit16_movs(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done);
// A far transfer or INT n in 16-bit protected mode, as jit16_callout() but its 0 means CS:IP is the
// target's, for the block to look up; one the interpreter declines (into Windows) is 2, not done.
uint32_t jit16_far(struct cpu16 *c, uint32_t next, uint32_t op, uint64_t done);
// ...the program's own protected mode's 16-bit far CALL and JMP with an immediate target and RETF (n),
// most of its transfers, with their operands decoded at translation (cpu16_gpm_far16()): `how` the
// opcode | RETF n's count << 8, `target` sel << 16 | off. Returns as jit16_far(), never 2.
uint32_t jit16_gpm_far(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t target);
// ...and the common ones' CS load, their stack work translated: CS:IP = sel:off and (E)SP = sp when sel
// is a present 16-bit code segment reaching off -- 1 -- else 0, nothing changed, for the block to leave
// before the instruction. Reads no x87 and runs no program code.
uint32_t jit16_far_to(struct cpu16 *c, uint32_t sel, uint32_t off, uint32_t sp);
// ...and the program's own protected mode's, through cpu16_gpm_cs_to() (site->ret: a RETF's rules), AND
// the block to go on into, as jit16_lookup() finds it, `done` the run's count with this instruction:
// NULL refused, nothing changed, for the block to do it whole through jit16_gpm_far(); JIT_FAR_LEAVE
// done, to the dispatcher (no block there, or the budget spent); else done, the code to jump into.
#define JIT_FAR_LEAVE ((const uint8_t *)1)
const uint8_t *jit16_gpm_far_to(struct cpu16 *c, uint32_t sel, uint32_t off, uint32_t sp, uint64_t done,
                                struct jfar *site);

// A SEGMENT LOAD in w16's own protected mode -- MOV, POP, LES and its kin -- for translated code, which
// did the rest of the instruction's work: the selector checked as cpu16_load_sreg() checks it, the
// register and its c->jseg entry loaded, and what else the instruction writes -- `val` into SP or ESP
// (POP), or into register `how >> 8` (LES) -- written with it. `how`: the register, the JIT_SREG_
// shape << 4, JIT_SREG_BLOCK32 from a 32-bit block. 0: go on; 1: done, leave (a 32-bit block's DS or SS
// changed, c->ip `next`); 2: nothing changed, the interpreter's (a load that faults); 3: done, on at
// `next` through the jump cache (the program's own protected mode's 32-bit block, DS or SS another
// segment). The program's own protected mode (gpm) loads from its tables (cpu16_gpm_sreg()). Reads no
// x87 and runs no program code.
enum { JIT_SREG_MOV, JIT_SREG_SP16, JIT_SREG_SP32, JIT_SREG_R16, JIT_SREG_R32 };

// IN or OUT from translated code, a call-out without the decoding (jit16_x86.c's callout()): `how` the
// port (an immediate's), the size (0 byte, 1 word, 2 dword) << 16, JIT_PORT_OUT, JIT_PORT_DX (the port
// in DX) and the opcode << 24. At a privilege the TSS's bitmap guards it is jit16_callout()'s. Returns
// as jit16_callout().
#define JIT_PORT_OUT 0x40000u
#define JIT_PORT_DX  0x80000u
uint32_t jit16_port(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done);

// MOV [mem], reg or imm (89h, C7h) of `v` whose access, already checked, touches a device's window at
// arena offset `at`: into the 3D card's it is one call of its wr, without the decoding; any other is
// jit16_callout()'s. `how`: the opcode, and the size (1 word, 2 dword) << 8. Returns as jit16_callout().
uint32_t jit16_card_store(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t at, uint32_t v);
// ...and FST or FSTP m32 (D9h /2, /3), the x87 live: `how` ModRM | the operand's segment register << 8,
// `off` its offset there.
uint32_t jit16_card_fst(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t at, uint32_t off);
#define JIT_SREG_BLOCK32 0x80u
uint32_t jit16_sreg(struct cpu16 *c, uint32_t how, uint32_t sel, uint32_t val, uint32_t next);

// An indirect exit's target (RET, JMP or CALL r/m, a far transfer) at `ip`, `done` the run's count not
// yet in c->steps: the translated block to jump into, or NULL to leave to the dispatcher with c->ip as
// it is. Looks up, never translates -- the caller is a block, whose code a translation could flush --
// but runs the DPMI host stub's BOP it finds there first (jit16.c's host_stub()).
const uint8_t *jit16_lookup(struct cpu16 *c, uint32_t ip, uint64_t done);
// The write map (jit16.c): per arena byte, the live blocks that compiled it in, fields left out --
// what a translated store into a code line tests before it runs on. NULL without an arena.
const uint8_t *jit16_wmap(const struct cpu16 *c);

// The translator: decodes guest code at `host` (`avail` bytes are readable, instructions start in the
// first `starts`) for CPU `c`, whose segment registers it reads, and emits a block function into
// buf[0..cap). Fills b->ninsn, b->len, b->fields and b's segment snapshot, returns the host code's
// length -- 0 when not even the first instruction can be translated, with *stop_op/*stop_0f naming it.
uint32_t jit16_translate(struct cpu16 *c, struct jblock *b, const uint8_t *host, uint32_t avail, uint32_t starts,
                         uint8_t *buf, uint32_t cap, int *stop_op, int *stop_0f);

#endif
