// jit16.h -- w16's JIT: a Win386 program's hot 32-bit FLAT code translated to x86-64, one basic
// block at a time (docs/design/w16-jit-design.md, stage 1). The interpreter (cpu16.c) stays the
// reference and does everything a block does not: a block ends before the first instruction it
// does not handle, and any access it cannot prove in bounds -- or a store into memory it was made
// from -- leaves the block BEFORE that instruction, which the interpreter then runs and faults or
// invalidates exactly as it always did. Translated code therefore never faults.
//
// W^X: blocks are written into an RW buffer and copied into the code arena, whose pages are made
// RX again at once (mprotect), so no page is ever writable and executable. Under SaunaOS's
// sandbox that needs the `prot_exec` promise.
#ifndef W16_JIT16_H
#define W16_JIT16_H

#include <stdint.h>

struct cpu16;
struct cpu16_desc;

// What the JIT has done, for the timing build and `--jit-stats`.
struct jit16_stats {
    uint64_t blocks;            // translated
    uint64_t insns;             // guest instructions in them
    uint64_t runs;              // runs the dispatcher started (the blocks chained after one are not counted)
    uint64_t run_insns;         // guest instructions executed in translated code
    uint64_t exit_slow;         // left before an access it could not prove (the interpreter ran it)
    uint64_t exit_end;          // left at the end of a block (a branch, or an instruction it lacks)
    uint64_t invalidated;       // blocks dropped by a store into their code
    uint64_t fields;            // rewritten operands translated as loads (jit16_x86.c)
    uint64_t fields_kept;       // stores into a code line that dropped nothing: such operands, or data beside code
    uint64_t flushes;           // the whole arena dropped because it was full
    uint64_t refused;           // block starts it could not translate (first instruction unknown)
    uint64_t code_bytes;        // host code written
    uint64_t guard_miss;        // a block found with its segments changed under it
    uint32_t stop_op[256];      // the opcode each block ENDED at, when it ended for want of one
    uint32_t stop_0f[256];      // ...and 0F's second byte
    uint64_t run_stop[512];     // how often a RUN ended there, the interpreter taking over (0F xx at 256+)
    uint64_t movs;              // MOVS a block copied in one piece (jit16_movs()), not counted in callout[]
    uint64_t callout[512];      // instructions a block handed the interpreter one at a time, and ran on
    uint64_t callout_exit;      // ...after which it left (a segment loaded, translated code dropped, a fault)
    uint64_t links;             // direct exits chained to the next block
    uint64_t lookup_hit;        // indirect exits that went straight into a translated block
    uint64_t lookup_miss;       // ...and that went back to the dispatcher
    uint64_t far;               // far transfers and INT n in 16-bit protected mode a block took (jit16_far())
    uint64_t far_declined;      // ...and left to the interpreter: into Windows, to a sentinel, or a fault
    uint64_t far_direct;        // ...of them the program's own protected mode's, not decoded (jit16_gpm_far*())
    uint64_t far_site;          // ...of those, gone on into the block their FAR SITE held (jit16_gpm_far_to())
    uint64_t far_bop;           // DPMI host stubs' BOPs a 16-bit block ran where a transfer took it (host_stub())
    uint64_t sreg;              // segment loads in w16's own protected mode a block did through jit16_sreg() --
                                // a 16-bit block's reload of the selector already held not counted
    uint64_t sreg_declined;     // ...and left to the interpreter, which faults
    uint64_t gpm_memo;          // loads from the program's own tables answered by the memo (jit16_gpm_hit())
    uint64_t gpm_memo_miss;     // ...and parsed, its selector's slot made again (jit16_gpm_put())
    uint64_t waits;             // wait loops found waiting: a pass that changed nothing (jit16_spin())
    uint64_t ports;             // IN and OUT a block did through jit16_port(), not counted in callout[]
    uint64_t card_stores;       // stores to the 3D card a block did through jit16_card_store(), nor these
};

// Turns the JIT on for `c` (whose linear arena, if any, is set already). `threshold`: how many
// arrivals at a block start before it is translated (0 = the default). 0, or -1 when the code
// arena cannot be had -- the interpreter then runs alone.
int jit16_init(struct cpu16 *c, unsigned threshold);
void jit16_free(struct cpu16 *c);

// Runs translated blocks from CS:EIP for as long as there are blocks to run and `until` (0: no
// budget) is not reached, adding what they ran to c->steps. 0 when nothing ran -- the caller's
// interpreter takes the instruction.
int jit16_run(struct cpu16 *c, uint64_t until);

// Drops every translation (the C side has rewritten code the CPU will run, as a test driver does
// between cases).
void jit16_flush(struct cpu16 *c);

// Real mode's segment registers keep their limits across loads (cpu16.h, unreal mode), and translated
// real-mode code compiles them in: after a change -- the program's own protected mode left, real mode
// entered afresh -- the blocks go when they differ.
void jit16_real_limits(struct cpu16 *c);

// A store into [rel, rel+len) of the arena: the blocks made from those bytes are dropped -- unless it
// lands inside operands they read as they run (jit16.c, self-modifying code).
void jit16_store(struct cpu16 *c, uint32_t rel, uint32_t len);

// A segment register `s` of the program's own protected mode just loaded (cpu16.c's gpm_hidden()), from
// `was_sel` and its descriptor `was`: desc_gen bumped only when the selector names another descriptor than
// it did earlier in this generation (jit16.c, "THE SELECTORS SEEN").
void jit16_seg_loaded(struct cpu16 *c, int s, uint16_t was_sel, const struct cpu16_desc *was);

// THE PROGRAM'S OWN TABLES' LOADS, MEMOIZED (jit16.c, "THE GPM MEMO"): `e`, `sel`'s entry, as register `s`'s
// hidden descriptor, its reach (c->jseg) and the selectors seen, when this generation has seen its eight
// bytes under `sel` -- 1, the register's descriptor written; 0 for the load to parse it. The entry is
// still read at every load. `sel` is the value the register takes (CS's RPL made the CPL).
int jit16_gpm_hit(struct cpu16 *c, int s, uint16_t sel, const uint8_t *e);

// After a load jit16_gpm_hit() refused, parsed and seen (jit16_seg_loaded()): c->jseg[s] made, and the
// memo's slot for c->sreg[s] made from `e` while this generation's selectors seen hold it.
void jit16_gpm_put(struct cpu16 *c, int s, const uint8_t *e);

// The program's own protected mode's registers about to hold something else without a load (V86 mode
// entered): recorded in this generation's selectors seen, as a load would have.
void jit16_seen_regs(struct cpu16 *c);

// INVLPG of the linear page holding `lin`: the jump cache's slots for it, and the page before, emptied.
void jit16_invlpg(struct cpu16 *c, uint32_t lin);

const struct jit16_stats *jit16_stats(const struct cpu16 *c);

#endif
