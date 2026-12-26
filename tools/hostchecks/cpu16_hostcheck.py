#!/usr/bin/env python3
"""Check w16's 16-bit CPU interpreter against the real CPU, and its JIT against the interpreter.

WHAT IS UNDER TEST. userland/utils/w16/cpu16.c, the interpreter w16 runs a
Windows 3.x program's code on (docs/design/w16-design.md, stage 1), and jit16*.c,
the translator of its protected-mode code, 32-bit flat and 16-bit, and of
real-mode code (docs/design/w16-jit-design.md, stages 1, 3 and 6).

THE ORACLE IS THE HOST'S OWN CPU. tools/w16/cpu16_check.c puts a 16-bit
code segment, a data segment and a stack segment in the process's LDT
(modify_ldt -- Wine's route for 16-bit code), and runs each random
instruction twice: in the interpreter, and natively in compatibility
mode, entered from 64-bit code by a far call. Registers, flags (each
instruction's UNDEFINED flags masked, as the manuals list them) and both
segments' bytes must match. Cases the interpreter faults on (a divide
error), and x87 cases whose operand reaches the stack segment's top (the
native run's register blocks and the host's ESP), are not run natively and
are counted as skipped.

Covered: the ALU ops in every form, inc/dec, shifts and rotates by 1,
CL and an immediate, mul/imul/div/idiv, mov/lea/xchg, the flag ops, BCD,
string ops with and without REP/REPE/REPNE in both directions, push/pop (and in 32-bit
segments POP [ESP+d], whose address follows the pop),
pusha/popa (and popa from eight pushed immediates), enter/leave, jcc/loop/jcxz, imul by an immediate, xlat; the
386's part of them -- every family under the 66 prefix (dwords, with the
registers' high words random) and the 67 prefix (32-bit addresses, SIB
with a scale), a GS override, and its 0F instructions: near jcc, setcc,
movzx/movsx, bt/bts/btr/btc, shld/shrd, bsf/bsr, imul r,rm, push gs; all
of it again in a 32-BIT code segment with a 32-bit stack (the D and B
bits a Win386 program's flat code runs with), where 66 and 67 ask for
the 16-bit sizes; and
the x87 (cpu16_x87.c): one random ESC instruction in every register and
memory form on a random FPU state -- numbers at float's and double's
edges, zeros, denormals, infinities, NaNs, empty registers, every
rounding and precision control, unmasked exceptions -- compared as both
FNSAVE images, the 387's instruction and operand pointers included. The fuzz
runs half its cases in 32-bit segments, with a FLAT selector (a linear
base, a 4 GiB limit) over a small arena, so ASan sees any access the
modulo-2^32 wrap lets out. Not covered here: far transfers, segment loads
and interrupts, which the NE samples exercise.

THE JIT'S ORACLE IS THE INTERPRETER, which the cases above hold to the CPU.
Mode `32 jit` runs each 32-bit case twice more over the same memory --
interpreted, and translated from its first instruction -- and `32 jit seq`
does the same with sequences of 2-6 instructions whose flags are all
defined, so the lazy flags carried between them must come out exactly
(sequences use 32-bit addresses and no GS, as a Win386 program's code
does). Each case takes one of three segment shapes: base-pointer segments
with a data limit the operands reach; a FLAT data selector over an arena
that ends where they do; an ordinary segment inside the arena with the code
inside the data's reach, so a store can rewrite the running block. A case
the interpreter faults on must fault the same, at the same instruction.
Modes `16 jit` and `16 jit seq` do the same in a 16-BIT code segment, a
Win16 or RTM program's shape, with the cases those programs are made of
added -- near calls and returns, segment loads (PUSH DS/POP ES, MOV ES,AX,
then an ES operand), MOV from a segment register, ES overrides, loops whose
block branches back to its own start (LOOP, DEC/JNZ, one reading memory) -- and
every segment inside an arena, since translated 16-bit code reads its
segments from it: a data limit the operands reach; a 64 KiB segment by a
linear base with a register moved near 64 KiB, so an address WRAPS; the
code inside the data's reach. SP sometimes starts at 0-5 (a push wraps),
ESP's high word is sometimes set (SP alone may move), and a quarter of
the cases END the code segment's 64 KiB, so IP wraps to 0 after them.
The fuzz runs a second time translated, each segment ending at a PROT_NONE
page, because ASan cannot see into generated code. Every JIT mode compares
the x87 too -- the whole FNSAVE image, the instruction and operand pointers
translated code stores itself included -- and the sequences mix ESC
instructions and FWAIT into the rest on a random FPU state, so the state
kept live on the host's FPU from one to the next, the call-outs between
(FLDENV, FRSTOR, FNSAVE) and an exception pending at a waiting one all
pass through translated code.

REAL MODE (stage 6): `16 jit real` and `16 jit seq real` run the 16-bit
cases again with paragraphs for segments -- data at a random paragraph,
the stack at 3000h, code at 4000h -- in an arena past 1 MiB + 64 KiB, so
translated code loads segments itself; and start with jit_real_test(), a
program of what real-mode code is made of and protected-mode blocks call
out or end at: MOV, POP, LES, LDS and LSS to segment registers, far CALL,
JMP and RETF (direct and through memory), INT n and IRET through the
vector table, POPF of a word without IOPL while real mode looks like V86,
CLI and STI, a BOP stub, a store into CS's own code, and TF set every
16th pass -- the INT 1 handler sums the IPs it traps at, so a trap taken
late is seen. Registers, FLAGS, memory and the instruction count must be
the interpreter's, and most of it must have run translated.

CHAINED BLOCKS: the random cases flush the JIT between cases and run each
block about once, so a chained jump is rarely TAKEN in them. `16 jit` and
`32 jit` each start with jit_chain_test(): a loop run in odd-sized slices
against the interpreter. Its blocks reach each other by a direct
CALL and JMP (chained) and a RET (the jump cache). IN and OUT run inside
blocks, the IN's value made from c->steps, so a port that saw the wrong
count changes every register after it. Some passes store into the
immediate of a block another one is chained to, and some OUTs flush the
JIT from inside the call-out. The port trace, registers and
memory must be the interpreter's, and the JIT must have chained, jumped
through the cache and dropped a block. Then jit_smc_test(): a loop
patches every kind of operand field a block may read as it runs (MOV and
ADD immediates, an 83's imm8, displacements with and without a base -- the
16-bit one wrapping at 64 KiB -- a moffs, a shift's and SHLD's count) into
a routine it calls 300 times; registers and memory must be the
interpreter's, and the routine's block must be dropped once, then run
translated with its fields read as it runs. The translated fuzz then runs the
same loops under ASan, and its random code's port I/O flushes the JIT
from inside call-outs too.

POSITIVE CONTROL (--positive-control): in a COPY of cpu16.c, ADC loses its
carry-in, SAR stops sign-extending, a SIB byte's scale is ignored and a
66-prefixed push pushes a word, POP r/m works out an ESP-based address
before ESP moves (`32`), a far jump's new D bit leaves the fetch
window current (mode 16's cs32 case: a 16-bit handler entered straight
after a jump into 32-bit code), and in one of cpu16_x87.c FLDENV
stops turning the registers for a new TOP and stores stop reaching memory
(the oracle must go red each time), and
mem() loses its limit check (the ASan fuzz of random code must go red);
and in a copy of jit16_x86.c, a limit check and the arena's bound let 64
bytes too many through, a store into translated code goes unnoticed, ADC
loses its carry-in, SAHF's flags are not kept and INC claims to write CF, and in jit16.c a call-out
runs on past the interpreter's fault (each red in `32 jit seq`) and the
dispatcher runs blocks past the tick, which `32 jit`'s first case -- a
translated loop polling a byte only the tick sets -- must catch; and the
device windows' test (DOS's planar VGA and a 3D card) goes unasked, which `32 jit`'s
second case -- a translated loop storing into and loading from an open
window, every access due at the device, then the same loop with the window
closed reaching memory -- must catch; and an expand-down segment's lower
bound goes unchecked, which `32 jit`'s third case -- a translated loop
pushing and storing above a limit of 7Fh, then a load below it -- must
catch; and for 16-bit code, a 16-bit address
stops wrapping at 64 KiB, a push moves ESP's high word, a segment load
called out from inside a block goes unseen by the rest of it, a segment's
limit is checked 64 bytes late, and a block ending at 64 KiB leaves IP at
10000h (each red in `16 jit` or `16 jit seq`); and for 16-bit protected
mode's far transfers (`16 jit`), the new SP not stored, a declined one
keeping what it pushed, a declined far CALL tried again before the
interpreter takes it, an INT n into a 32-bit segment going on into its
block, and a store on the next page missing a block that reaches into it;
and for the x87, translated
code stores a wrong FIP, an FDP past the segment's base, runs on the host's
FPU without entering the state again after a call-out, or runs a waiting
instruction with an exception pending (the host's SIGFPE), and in
cpu16_x87.c a pending exception goes unseen while the state is live; and
for chaining, a dropped block's incoming jumps are never pointed back
(`32 jit`) and a port called out from a block sees the count the block
started at (`16 jit`); for rewritten operands, an immediate (`32 jit`) or
a displacement (`16 jit`) compiled in while stores into it keep the block,
a based displacement losing its base (`16 jit`), an 83's imm8 zero-extended
(`32 jit`), and a dropped block's lines left unmarked, so each field is
learnt by a drop of its own (`32 jit`); and for the call-outs translated, BT's register bit
offset stops moving the address and SHLD/SHRD by CL count modulo 16 (`32
jit`), PUSHF loses OF (`16 jit`), and MOVS copied in one piece
(cpu16_movs()) copies down as up or copies overlapping ranges; for what a block does for Glide (`32
jit`), a constant stored into the 3D card as another, FSTP keeping ST(0), a float store with an
exception unmasked not left to the interpreter, and a MOVSD done in the block (movsd()) backwards, or
into an ES that is not DS or holds an older descriptor; and for real
mode (`16 jit real`), a segment load or a far transfer leaves c->jseg or CS
as it was, RETF n pops no arguments, POPF, PUSHF or INT n loses V86's IOPL,
POPF or IRET setting TF runs on translated, and CLI sets IF; and real
mode's own forms (a segment load as a paragraph, POPF) translated in 32-bit
code too (`32 jit`: a DS loaded from SS, then read through); and for the
code kept small (`32 jit seq` mostly), a device window at the arena's end
not seen or seen a byte late, flags held in the host's shape lost at a
rotate, an INC or a call-out, a block run that does not fit the slice, the
x87's pointers owed and never paid, an exception unmasked unseen by a block
without the test, and a read through CS ending the block or taking DS's base.

A host whose kernel has no modify_ldt cannot run the oracle: the check
says SKIPPED and does not claim a pass. A host whose FNSAVE no longer
stores the x87's FCS/FDS (CPUID 7 EBX bit 13) or keeps FDP/FOP only for
an exception (bit 6) -- a recent Intel -- has those fields left out of the
comparison, and the driver says so. Needs gcc.
"""

# w16's 16-bit CPU against the host's own, in an LDT segment; and
# random code under ASan. gcc and a kernel with modify_ldt.
RUNNER = {
    "name": "cpu16_host",
    "covers": "w16's 16-bit CPU (8086-386) vs the real CPU, its JIT (16- and 32-bit code) vs the interpreter, fuzzed",
    "parallel": True,
}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = hostcheck.ROOT
SEEDS = (1, 2, 3)
CASES = 200000

FUZZ_CONTROL = ("    if (!cpu16_fits(d, off, size)) return 0;\n", "    if (0) return 0;\n")

CPU = "userland/utils/w16/cpu16.c"
X87 = "userland/utils/w16/cpu16_x87.c"
JIT = "userland/utils/w16/jit16_x86.c"
# The JIT's other sources, staged as they are; lin16.c because jit16.c hooks its frees, and snap16.c
# for lin16.c's snapshot sections.
JIT_REST = ("userland/utils/w16/jit16.c", "userland/utils/w16/lin16.c", "userland/utils/w16/snap16.c")
HEADERS = ("cpu16.h", "jit16.h", "jit16_internal.h", "lin16.h", "snap16.h")

CONTROLS = [
    ("adc carry-in", CPU, "        if (op == 0) cf = 0;\n", "        cf = 0;\n"),
    ("sar sign", CPU, "        int64_t sv = w == 2 ? (int32_t)v : w ? (int16_t)v : (int8_t)v;",
     "        int64_t sv = (int64_t)v;"),
    ("386 SIB scale ignored", CPU, "get32(c, (int)index) << scale", "get32(c, (int)index) << (scale & 0)"),
    ("386 a 66 push pushes a word", CPU, "    if (w == 2) push32(c, v);\n    else cpu16_push",
     "    if (w == 3) push32(c, v);\n    else cpu16_push"),
    ("x87 FLDENV keeps the registers' order", X87,
     "10 * ((i + top - top0) & 7)", "10 * ((i + 0 * (top - top0)) & 7)"),
    ("x87 a store never reaches memory", X87,
     "    if (len && !rd) bounce(c, buf, p, len, 1);\n", "\n"),
    ("cs32 changed with the fetch window left current", CPU,
     "    if (c->cs32 != (big != 0)) c->fetch_gen = c->desc_gen - 1;\n", ""),
    # The 32-bit segments, run in mode 32: the D bit ignored, a B-bit stack still moving SP.
    ("32-bit code decoded as 16-bit", CPU, ".o32 = c->cs32, .a32 = c->cs32 }", ".o32 = 0, .a32 = 0 }", "32"),
    ("POP r/m addressed before ESP moves", CPU,
     "        uint32_t v = popw(c, wd);\n        decode_modrm(c, &in, &m);\n",
     "        decode_modrm(c, &in, &m);\n        uint32_t v = popw(c, wd);\n", "32"),
    ("jit: an expand-down segment's lower bound unchecked", JIT,
     "        jcc32(x, 0x6);                                      // jbe: at or below the limit\n", "", "32 jit"),
    ("32-bit stack moves SP only", CPU,
     "    return ss_big(c) ? c->r[R_SP].e : c->r[R_SP].w;",
     "    return c->r[R_SP].w;", "32"),
    # The JIT (jit16_x86.c), against the interpreter in mode `32 jit seq`.
    ("jit: a limit check 64 bytes late", JIT,
     "            b1(e, 0x3D); b4(e, s->limit - (size - 1));     // cmp eax, limit - (size - 1)",
     "            b1(e, 0x3D); b4(e, s->limit - (size - 1) + 64);", "32 jit seq"),
    ("jit: the arena's bound 64 bytes late", JIT,
     "    b1(e, 0x3D); b4(e, last);                               // cmp eax, lin_size - size",
     "    b1(e, 0x3D); b4(e, last + 64);", "32 jit seq"),
    ("jit: a window at the arena's end not seen", JIT,
     "        jcc_win(x, 0x3);                                    // jae: touches",
     "                                                            // jae: touches", "32 jit seq"),
    ("jit: a window at the arena's end seen a byte late", JIT,
     "        b1(e, 0x3D); b4(e, top->lo - (size - 1));", "        b1(e, 0x3D); b4(e, top->lo - (size - 1) + 1);",
     "32 jit seq"),
    ("jit: a store into translated code not caught", JIT, "    if (write && x->lines) {", "    if (write && 0) {",
     "32 jit seq"),
    ("jit: PUSHA's registers in the wrong slots", JIT, "stack_at(x, (int)(n * (7 - (unsigned)r)))",
     "stack_at(x, (int)(n * (unsigned)r))", "32 jit"),
    ("jit: POPA loads SP from its slot", JIT, "            else if (r != R_SP) {", "            else {", "16 jit"),
    ("jit: ADC and SBB lose the carry-in", JIT,
     "static void need_cf(struct jx *x) {\n    if (x->valid & F_CF) return;",
     "static void need_cf(struct jx *x) {\n    return;", "32 jit seq"),
    ("jit: SAHF's flags not the program's", JIT,
     "        op1(e, 0, 0x88, RAX, &hi); ", "        (void)hi; ", "32 jit seq"),
    ("jit: a rotate's CF and OF written over the other flags", JIT,
     "    if (m != ALL6) {\n        uint32_t k", "    if (0) {\n        uint32_t k", "32 jit seq"),
    ("jit: a call-out sees the flags the block began with", "userland/utils/w16/jit16.c",
     "    flags_out(c);\n    cpu16_jit_step(c);\n    flags_in(c);", "    cpu16_jit_step(c);\n    flags_in(c);", "32 jit seq"),
    ("jit: a call-out runs on past the interpreter's fault", "userland/utils/w16/jit16.c",
     "    if (c->fault || c->exited) { j->st.callout_exit++; return 1; }\n    if (c->cut || c->ip != next",
     "    if (c->fault || c->exited) { j->st.callout_exit++; return 0; }\n    if (c->cut || c->ip != next", "32 jit seq"),
    ("jit: translated code keeps the tick out", "userland/utils/w16/jit16.c",
     "    uint64_t stop = (c->steps | (CPU16_TICK_STEPS - 1)) + 1;", "    uint64_t stop = (uint64_t)-1;", "32 jit"),
    ("jit: a device window's accesses not left to the interpreter", JIT,
     "        if ((!m->len && !m->live) || m == done) continue;",
     "        (void)done;\n        continue;", "32 jit"),
    ("jit: only the first device window checked", JIT,
     "    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) {\n        // A device's window", 
     "    for (int i = 0; i < 1; i++) {\n        // A device's window", "32 jit"),
    ("jit card: a constant stored as another", JIT, "b1(e, 0xB9); b4(e, o->imm);              // mov r9d, imm",
     "b1(e, 0xB9); b4(e, o->imm + 1);", "32 jit"),
    ("jit card: FSTP keeps ST(0)", X87, "    if (pop) __asm__", "    if (pop < 0) __asm__", "32 jit"),
    ("jit card: a float store with an exception unmasked done here", X87, " || (c->x87_traps && !cpu16_x87_masked(c))", "", "32 jit"),
    ("jit card: FDP the arena's offset, not the operand's", JIT,
     "        b1(e, 0x45); b1(e, 0x89); b1(e, 0xC1 | (dp & 7) << 3);   // mov r9d, r10d|r11d",
     "        (void)dp; b1(e, 0x41); b1(e, 0x89); b1(e, 0xC1); b1(e, 0x41); b1(e, 0xFF); b1(e, 0xC1);", "32 jit"),
    ("jit card: float stores left to the interpreter", JIT, "o->op == 0xD9 && (o->reg == 2 || o->reg == 3)", "0", "32 jit"),
    ("jit MOVSD: backwards copied forwards", JIT,
     "    op1(e, 0, 0xF6, 0, &fl); b1(e, F_DF >> 8);               // test byte [flags + 1], DF\n    jcc_win(x, 0x5);\n",
     "    (void)fl;\n", "32 jit"),
    ("jit MOVSD: ES taken for DS", JIT,
     "    op1(e, 1, 0x81, 7, &es); immw(e, 1, x->c->sreg[S_DS]);   // cmp word [es], DS's selector\n    jcc_win(x, 0x5);\n",
     "    (void)es;\n", "32 jit"),
    ("jit MOVSD: ES's older hidden descriptor taken for DS's", JIT,
     "        op1(e, 2, 0x81, 7, &lin); b4(e, d->lin);\n        jcc_win(x, 0x5);\n", "        (void)lin;\n", "32 jit"),
    ("jit MOVSD: not made inline, the flags before it lost", JIT,
     "    spill(x);                                                // before the mark: undone, the flags stay written\n"
     "    uint8_t *mark = e->p;\n", "    uint8_t *mark = e->p;\n    spill(x);\n", "32 jit"),
    ("jit MOVSD: always called out", JIT, "!movsd(x, next, how)", "(0 && !movsd(x, next, how)) || 1", "32 jit"),
    ("interpreter: only the first device window checked", "userland/utils/w16/cpu16.c",
     "        if (m->len && off + len > m->lo && off < (uint64_t)m->lo + m->len) return i;",
     "        if (i == 0 && m->len && off + len > m->lo && off < (uint64_t)m->lo + m->len) return i;", "32 jit"),
    # 16-bit code through the JIT, in mode `16 jit` or `16 jit seq`.
    ("jit16: a 16-bit address does not wrap at 64 KiB", JIT,
     "    if (o->a16) { b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }  // movzx", "    if (0) { }  // movzx", "16 jit seq"),
    ("jit16: a push moves ESP's high word too", JIT,
     "op1(&x->e, x->b16 && !x->ssbig ? 1 : 2, 0x89, R8, &sp);", "op1(&x->e, 2, 0x89, R8, &sp);", "16 jit seq"),
    # 16-bit code on a 32-bit stack (cpu16_check.c's jit_bigss_test()).
    ("jit16: a push on a big SS moves from SP, not ESP", JIT,
     "            op1(e, 2, 0x8B, RAX, &sp);                      // mov eax, [esp]\n",
     "            op2(e, 2, 0x0F, 0xB7, RAX, &sp);\n", "16 jit"),
    ("jit16: 16-bit code on a big SS left to the interpreter", JIT,
     "    x->ssbig = !c->real && !(cs->flags & CPU16_DF_BIG)", "    x->ssbig = 0 && !(cs->flags & CPU16_DF_BIG)",
     "16 jit"),
    # 16-bit protected mode's far transfers (jit_pmfar_test()) and a block across a page (jit_cross_test()).
    ("jit16: a far transfer's new SP not stored", "userland/utils/w16/jit16.c",
     "    else c->r[R_SP].w = (uint16_t)sp;\n    c->sreg[S_CS]", "    else (void)sp;\n    c->sreg[S_CS]", "16 jit"),
    ("jit16: a declined far transfer keeps what it pushed", "userland/utils/w16/jit16.c",
     "        c->r[R_SP].e = esp;\n", "        (void)esp;\n", "16 jit"),
    ("jit16: a declined far CALL tried again before the interpreter takes it", "userland/utils/w16/jit16.c",
     "            c->jit_probe = 0;", "            (void)0;", "16 jit"),
    ("jit16: an INT n into a 32-bit segment goes on into its block", "userland/utils/w16/jit16.c",
     "!(to->flags & CPU16_DF_BIG) != !cs32", "c->cs32 != cs32", "16 jit"),
    ("jit16: a store on the next page misses a block reaching into it", "userland/utils/w16/jit16.c",
     "    if (first && (rel & 4095) < CROSS_MAX) first--;", "    (void)first;", "16 jit"),
    ("jit16: a segment load called out is not seen by the rest of the block", "userland/utils/w16/jit16.c",
     "    if (b16) jseg_sync(c);\n    return 0;", "    return 0;", "16 jit"),
    # Protected mode's segment loads, flags, ENTER and POP r/m in a block (jit_pmsreg_test(), jit_pm32_test()).
    ("jit16: a segment load taken in a block leaves c->jseg as it was", "userland/utils/w16/jit16.c",
     "    if (!c->gpm || !(sel & 0xFFFC)) jseg_fill(c, s);", "    (void)0;", "16 jit"),
    ("jit16: the same-selector shortcut keeps a register whose descriptor went", JIT,
     "        b1(e, 0x0F); b1(e, 0x84); b4(e, 0);                  // je: no longer usable",
     "        b1(e, 0x0F); b1(e, 0x80); b4(e, 0);                  // je: no longer usable", "16 jit"),
    ("jit16: a segment load that faults runs on in the block", "userland/utils/w16/jit16.c",
     "    if (to < 0) { j->st.sreg_declined++; return 2; }", "    if (to < 0) { j->st.sreg_declined++; return 0; }",
     "16 jit"),
    ("jit16: ENTER allocates nothing", JIT, "b4(e, (uint32_t)-(int32_t)(o->imm & 0xFFFF));   // lea r8d, [r8 - n]",
     "b4(e, 0);   // lea r8d, [r8 - n]", "16 jit"),
    ("ENTER's frame past SS's limit takes no #SS", CPU,
     "if (!enter_room(c, sw == 2 ? top : top & 0xFFFF, step_bytes)) return;",
     "if (0 && !enter_room(c, sw == 2 ? top : top & 0xFFFF, step_bytes)) return;", "16 jit"),
    ("jit16: ENTER's frame past SS's limit runs on in the block", JIT,
     "        if (!check_at(x, S_SS, n, 1)) return 0;\n        b1(e, 0x44)", "        b1(e, 0x44)", "16 jit"),
    ("jit: a 32-bit block runs on after DS changed under it", "userland/utils/w16/jit16.c",
     "    } else if ((how & JIT_SREG_BLOCK32) && (s == S_DS", "    } else if (0 && (s == S_DS", "32 jit"),
    ("jit16: a segment's limit checked 64 bytes late", JIT,
     "b1(e, 0x48); b1(e, 0x8D); b1(e, 0x48); b1(e, size);    // lea rcx, [rax + size]",
     "b1(e, 0x48); b1(e, 0x8D); b1(e, 0x48); b1(e, (uint8_t)(size - 64));", "16 jit seq"),
    ("jit16: a block looping on itself counts no instruction", JIT,
     "b1(&x->e, 0xC7); b1(&x->e, n);   // add r15, n", "b1(&x->e, 0xC7); b1(&x->e, 0 * n);   // add r15, n", "16 jit"),
    ("jit16: a block that does not fit in the run runs", JIT,
     "e->start[x->fit_at] = (uint8_t)x->insn;", "e->start[x->fit_at] = 0;", "16 jit"),
    ("jit16: a block ending at 64 KiB leaves IP at 10000h", JIT,
     "branch(x, x->b16 ? ip & 0xFFFF : ip, x->insn);", "branch(x, ip, x->insn);", "16 jit"),
    ("jit: INC's CF not the program's", JIT, "        need_cf(x);\n        op1(e, w, 0xFF, op >= 0x48, &l);",
     "        op1(e, w, 0xFF, op >= 0x48, &l);", "32 jit seq"),
    # The call-outs translated (SHLD/SHRD, BT, PUSHF), and MOVS copied in one piece (cpu16_movs()).
    ("jit: BT's register bit offset does not move the address", JIT,
     "            b1(e, 0x01); b1(e, 0xD0);                        // add eax, edx", "", "32 jit"),
    ("jit: SHLD/SHRD by CL counts modulo 16", JIT,
     "b1(e, 0x83); b1(e, 0xE1); b1(e, 0x1F);                   // and ecx, 31",
     "b1(e, 0x83); b1(e, 0xE1); b1(e, 0x0F);                   // and ecx, 31", "32 jit"),
    ("jit16: PUSHF loses OF", JIT, "b4(e, x->real || x->c->gpm ? 0x7FD5 : 0x0FD5);",
     "b4(e, x->real || x->c->gpm ? 0x7FD5 : 0x07D5);", "16 jit"),
    ("MOVS in one piece copies down as up", CPU, "    int back = (c->flags & F_DF) != 0;\n    // AN INDEX",
     "    int back = 0;\n    // AN INDEX"),
    ("MOVS in one piece copies overlapping ranges", CPU,
     "    if (!sp || !dp || (sp < dp + len && dp < sp + len && (back ? dp < sp : dp > sp))) return 0;",
     "    if (!sp || !dp) return 0;"),
    # Real mode (stage 6), in mode `16 jit real`: the random cases in paragraphs, and jit_real_test().
    ("jit real: a segment load leaves c->jseg's base as it was", JIT,
     "    op1(e, 2, 0x89, r, &k);                                  // mov [jseg.k], r32\n",
     "    op1(e, 2, 0xC7, 0, &k); b4(e, 0);\n", "16 jit real"),
    ("jit real: a far transfer leaves CS as it was", JIT, "    real_sreg(x, S_CS, cs_r);\n", "    (void)cs_r;\n",
     "16 jit real"),
    ("jit real: RETF n pops no arguments", JIT, "if (!pop_n(x, 4, op == 0xCA ? (o->imm & 0xFFFF) : 0)) return 0;",
     "if (!pop_n(x, 4, 0)) return 0;", "16 jit real"),
    ("jit real: POPF loses V86's IOPL", JIT, "b4(e, 0x3000);   // or r, 3000h: V86's IOPL 3",
     "b4(e, 0);   // or r, 3000h: V86's IOPL 3", "16 jit real"),
    ("jit real: PUSHF loses IOPL", JIT, "b4(e, x->real || x->c->gpm ? 0x7FD5 : 0x0FD5);", "b4(e, 0x0FD5);",
     "16 jit real"),
    ("jit real: INT n pushes FLAGS without IOPL", JIT, "b1(e, 0x41); b1(e, 0x81); b1(e, 0xE3); b4(e, 0x7FD5);",
     "b1(e, 0x41); b1(e, 0x81); b1(e, 0xE3); b4(e, 0x0FD5);", "16 jit real"),
    ("jit real: POPF setting TF runs on translated", JIT,
     "        real_flags(e, R9);\n        leave_if_tf(x, R9, 0);\n", "        real_flags(e, R9);\n", "16 jit real"),
    ("jit real: IRET setting TF runs on translated", JIT, "        leave_if_tf(x, RDX, 1);\n", "", "16 jit real"),
    ("jit: real mode's own forms translated in 32-bit code", JIT,
     "    if (real_only(o) && !pm_far_op(x, o) && !pm_sreg_op(x, o) && !pm_flags_op(x, o)) return 0;\n",
     "    if (real_only(o) && 0) return 0;\n", "32 jit"),
    ("jit real: CLI sets IF", JIT, "immw(e, 1, op == 0xFA ? (uint16_t)~F_IF : F_IF);",
     "immw(e, 1, op == 0xFA ? F_IF : F_IF);", "16 jit real"),
    # Chained blocks and port I/O inside them (cpu16_check.c's jit_chain_test()).
    ("jit: a dropped block's chained jumps still go into it", "userland/utils/w16/jit16.c",
     "    if (b->in) {\n        b->unlink_next = j->unlink;", "    if (0) {\n        b->unlink_next = j->unlink;",
     "32 jit"),
    ("jit16: a port sees the time the block started at, not its own", JIT,
     "b1(e, 0x49); b1(e, 0x8D); b1(e, 0x8F); b4(e, x->insn);", "b1(e, 0x49); b1(e, 0x8D); b1(e, 0x8F); b4(e, 0);",
     "16 jit"),
    # Operands the program rewrites, read as the block runs (cpu16_check.c's jit_smc_test()), and opcodes
    # it rewrites, guarded (jit_patch_test()); a store into a code line running on in its block.
    ("jit: a rewritten opcode compiled in, each store dropping its block", JIT,
     "        if (x->nfields >= cap - 2) { k += n; continue; }", "        if (1) { k += n; continue; }", "32 jit"),
    ("jit: a guarded byte's compare never leaves the block", JIT,
     "    jcc32(x, 0x5);                                            // jne: rewritten, the interpreter's", "",
     "32 jit"),
    ("jit: a store into a code line runs on over a block's compiled bytes", JIT,
     "    jcc32(x, 0x5);                                          // jne: a block's bytes", "", "32 jit"),
    ("jit: every store into a code line leaves its block", JIT,
     "    if (!wmap || (size != 1 && size != 2 && size != 4 && size != 8)) {",
     "    if (1 || (size != 1 && size != 2 && size != 4 && size != 8)) {", "32 jit"),
    ("jit: a store into a code line runs on where a store dropped a block", JIT,
     "    jcc32(x, 0x5);                                          // jne: a line a store dropped a block in", "",
     "32 jit"),
    # Operands the program rewrites, read as the block runs (cpu16_check.c's jit_smc_test()).
    ("jit: a rewritten immediate compiled in while its stores keep the block", JIT,
     "        o->imm_p = p + o->imm_at;", "        (void)p;", "32 jit"),
    ("jit16: a rewritten displacement compiled in while its stores keep the block", JIT,
     "        o->disp_p = p + o->disp_at;", "        (void)p;", "16 jit"),
    ("jit16: a rewritten displacement with a base loses the base", JIT,
     "        else { b1(e, 0x8D); b1(e, 0x04); b1(e, 0x08); }", "        else { b1(e, 0x89); b1(e, 0xC8); }",
     "16 jit"),
    ("jit: a rewritten 83 imm8 zero-extended", JIT,
     "if (o->imm_p) field_load(e, RDX, o->imm_p, o->imm_n, op == 0x83);",
     "if (o->imm_p) field_load(e, RDX, o->imm_p, o->imm_n, 0);", "32 jit"),
    ("jit: a block dropped by a store leaves its lines unmarked (one field learnt a drop)",
     "userland/utils/w16/jit16.c", "                lines_mark(c, b, LINE_SMC);", "", "32 jit"),
    # The x87 in translated code, and its state kept on the host's FPU.
    ("jit x87: FIP not kept", JIT, "op1(e, 2, 0xC7, 0, &ip); b4(e, w->fip);", "op1(e, 2, 0xC7, 0, &ip); b4(e, w->fip + 1);",
     "32 jit seq"),
    ("jit x87: the pointers a run owes lost at an exit", JIT, "            owe_store(e, &x->owed[n]);\n", "", "32 jit seq"),
    ("jit x87: the pointers a run owes lost at a call-out", JIT, "    spill(x);\n    owe_flush(x);\n    x->fpu_live = 0;",
     "    spill(x);\n    x->owe.ip = x->owe.dp = 0;\n    x->fpu_live = 0;", "32 jit seq"),
    ("jit x87: FDP's register lost to a window's call-out", JIT,
     "                op1(e, 2, 0x8B, cp->owe.reg, &dp);\n", "                (void)dp;\n", "32 jit seq"),
    ("jit x87: two operands' offsets in one register", JIT,
     "return w->dp && w->reg == R10 ? R11 : R10;", "return (void)w, R10;", "32 jit seq"),
    ("jit x87: an FLDCW that unmasks an exception goes unseen", JIT,
     "            jcc32(x, 0x5);                                   // jnz\n", "", "32 jit seq"),
    ("x87: an exception unmasked by FLDENV goes unseen", X87,
     "        note_cw(c, rd16(x->img, IMG_CW));\n        return;", "        return;", "32 jit seq"),
    ("jit: 32-bit code's reads through CS end the block", JIT, "    return op == 0x8A || op == 0x8B ||", "    if (op != 0xD7) return 0;\n    return op == 0x8A || op == 0x8B ||",
     "32 jit seq"),
    ("jit: a read through CS takes DS's base", JIT, "sr == S_SS ? &x->ss : sr == S_CS ? &x->cs : &x->ds, size, write);",
     "sr == S_SS ? &x->ss : &x->ds, size, write);", "32 jit seq"),
    ("PUSH sreg as a dword leaves the slot's high word", CPU, "uint16_t sel) { pushw(c, w, sel); }",
     "uint16_t sel) { cpu16_push(c, sel); if (w == 2) { uint16_t v = cpu16_pop(c); cpu16_push(c, 0x5A5A); cpu16_push(c, v); } }", "32"),
    ("jit: PUSH sreg as a dword leaves the slot's high word", JIT, "        op1(e, o->o16 ? 1 : 2, 0x89, R9, &st);",
     "        op1(e, 1, 0x89, R9, &st);", "32 jit seq"),
    ("jit x87: FDP after the base, not the offset", JIT, "            op1(e, 2, 0x89, dr, &dp);",
     "            op1(e, 2, 0x89, RAX, &dp);", "16 jit seq"),
    ("jit x87: the state not entered again after a call-out", JIT,
     "    x->fpu_live = 0;                                          // the interpreter may have parked it",
     "", "32 jit seq"),
    ("jit x87: a pending exception's instruction run, not left", JIT,
     "        jcc32(x, 0x5);                                       // jnz: INT 75h is the interpreter's",
     "        b1(e, 0x90);", "32 jit seq"),
    ("x87: a pending exception unseen while the state is live", X87,
     "    if (x->live) return live_sw() & ~live_cw() & 0x3F;", "    if (x->live) return 0 & live_cw();",
     "32 jit seq"),
]
# The host taken for one whose 64-bit mode lacks LAHF and SAHF (the first x86-64s): the same results.
NO_SAHF = ("            has = c & 1;\n", "            has = 0;\n")
# The cases in 16-bit segments, then in 32-bit ones (cpu16_check.c); then each again through the
# JIT, one instruction a case and then sequences of them, against the interpreter; then the 16-bit
# ones in real mode.
MODES = ("16", "32", "16 jit", "16 jit seq", "32 jit", "32 jit seq", "16 jit real", "16 jit seq real")


def stage_all(tmp, edits=(), apply=False, where=CPU):
    """Every source the driver links, `where` with the edits; their paths."""
    for h in HEADERS:
        hostcheck.stage(tmp, f"userland/utils/w16/{h}")
    return [hostcheck.stage(tmp, f, edits=edits if where == f else (), apply=apply, tool="cpu16_hostcheck")
            for f in (CPU, X87, JIT) + JIT_REST]


FLAGS = ["-O2", "-g", "-no-pie", "-Wall", "-Wextra", "-Werror"]
DRIVER = os.path.join(ROOT, "tools", "w16", "cpu16_check.c")


def build(tmp, edits=(), apply=False, where=CPU):
    srcs = stage_all(tmp, edits, apply, where)
    return hostcheck.compile(tmp, "cpu16_check", [DRIVER] + srcs, flags=FLAGS, includes=[tmp],
                             tool="cpu16_hostcheck")


def run(exe, cases, seed, mode="16"):
    r = subprocess.run([exe, str(cases), str(seed)] + mode.split(), capture_output=True, text=True)
    return r.returncode, r.stdout


_RUN = {}                              # the forked workers' state: the executable, the objects


def _one_mode(job):                    # a mode and seed of the normal run
    mode, seed, exe = job
    return run(_RUN[exe], _RUN["cases"], seed, mode)


def _one_control(ctl):                 # built from the shared objects, the edited source compiled again
    name, where, before, after, *mode = ctl
    with tempfile.TemporaryDirectory() as tmp:
        src = hostcheck.stage(os.path.join(tmp, "edit"), where, edits=[(before, after)], apply=True,
                              tool="cpu16_hostcheck")
        mine = hostcheck.compile_objects(os.path.join(tmp, "obj"), [src], FLAGS, [_RUN["base"]],
                                         tool="cpu16_hostcheck")
        objs = [o for o in _RUN["objects"] if os.path.basename(o) != os.path.basename(mine[0])] + mine
        exe = hostcheck.link(tmp, "cpu16_check", objs, FLAGS, tool="cpu16_hostcheck")
        m = mode[0] if mode else "16"
        # A store into the running block is rare in random cases: the JIT's get more.
        return run(exe, 200000 if "jit" in m else 50000, 7, m)


def _fuzz_control(_):                  # no limit check, so random code must escape the ASan build
    with tempfile.TemporaryDirectory() as tmp:
        srcs = stage_all(tmp, edits=[FUZZ_CONTROL], apply=True, where=CPU)
        asan = hostcheck.compile(tmp, "cpu16_fuzz", [DRIVER] + srcs,
                                 flags=["-O1", "-g", "-no-pie", "-fsanitize=address,undefined",
                                        "-fno-sanitize-recover=all"],
                                 includes=[tmp], tool="cpu16_hostcheck")
        fz = subprocess.run([asan, "fuzz", "20000", "5"], capture_output=True, text=True)
        return fz.returncode, next((ln.strip() for ln in fz.stderr.splitlines() if "ERROR:" in ln), "")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="break ADC, SAR, SIB and a 32-bit push in a copy of cpu16.c; the check must go RED")
    ap.add_argument("--cases", type=int, default=CASES, help="cases per seed")
    args = ap.parse_args()
    stale = hostcheck.stale_controls([c[:3] for c in CONTROLS + [(FUZZ_CONTROL[0], CPU, FUZZ_CONTROL[0])]])
    if stale:
        print("\n".join(f"cpu16_hostcheck: {s}" for s in stale))
        return 1

    if args.positive_control:
        # Built once into objects; each control compiles the one file it edits again and relinks,
        # the controls (and the fuzz's own) side by side.
        red = []
        with tempfile.TemporaryDirectory() as base:
            _RUN["base"] = base
            _RUN["objects"] = hostcheck.compile_objects(os.path.join(base, "obj"), [DRIVER] + stage_all(base),
                                                        FLAGS, [base], tool="cpu16_hostcheck")
            results = hostcheck.run_parallel(_one_control, CONTROLS)
            fuzz = hostcheck.run_parallel(_fuzz_control, [0])[0]
        for (name, *_), (ok, got, _) in zip(CONTROLS, results):
            if not ok:
                print(f"  ERROR {name}: {got}")
                red.append(False)
                continue
            rc, out = got
            if rc == 3:
                print("cpu16_hostcheck: SKIPPED -- the host kernel has no modify_ldt")
                return 0
            # A broken interpreter may compute an address the CPU then faults on, which ends
            # the driver: that is red too.
            first = next((ln for ln in out.splitlines() if ln.startswith("FAIL")), "")
            if rc not in (0, 1) and not first:
                first = f"the native run died (exit {rc})"
            print(f"  {'RED  ' if rc else 'green'} {name}: {first}")
            red.append(rc != 0)
        ok, got, _ = fuzz
        rc, why = got if ok else (0, f"ERROR {got}")
        print(f"  {'RED  ' if rc else 'green'} no limit check (fuzz): {why[:90]}")
        red.append(bool(rc))
        print(f"cpu16_hostcheck: positive control {'RED as it must be' if all(red) else 'FAILED to go red'}")
        return 0 if all(red) else 1

    fails = 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        _RUN["exe"], _RUN["cases"] = exe, args.cases
        os.mkdir(os.path.join(tmp, "nosahf"))
        _RUN["nosahf"] = build(os.path.join(tmp, "nosahf"), [NO_SAHF], True, JIT)
        jobs = [(mode, seed, "exe") for mode in MODES for seed in SEEDS]
        jobs += [(mode, 1, "nosahf") for mode in ("16 jit seq", "32 jit seq", "16 jit seq real")]
        for (mode, seed, which), (ok, got, _) in zip(jobs, hostcheck.run_parallel(_one_mode, jobs)):
            rc, out = got if ok else (1, str(got))   # every mode and seed side by side, read in order
            if rc == 3:
                print("cpu16_hostcheck: SKIPPED -- the host kernel has no modify_ldt")
                return 0
            last = out.strip().splitlines()[-1] if out.strip() else "(no output)"
            if rc:
                fails += 1
                print(out[-4000:])
            label = mode.replace(" jit seq", "-bit through the JIT, sequences,").replace(
                " jit", "-bit through the JIT,") if "jit" in mode else f"{mode}-bit"
            label += "" if which == "exe" else " a host without LAHF,"
            print(f"  {'ok  ' if rc == 0 else 'FAIL'} {label} seed {seed}: {last}")
        # Random bytes as code under ASan/UBSan: fault or finish, never escape -- interpreted, then
        # translated, where each segment ends at a PROT_NONE page ASan cannot see past.
        asan = hostcheck.compile(tmp, "cpu16_fuzz",
                                 [os.path.join(ROOT, "tools", "w16", "cpu16_check.c")]
                                 + [os.path.join(tmp, os.path.basename(f)) for f in (CPU, X87, JIT) + JIT_REST],
                                 flags=["-O1", "-g", "-no-pie", "-Wall", "-Wextra", "-Werror",
                                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all"],
                                 includes=[tmp], tool="cpu16_hostcheck")
        for extra, what in (([], "interpreted"), (["jit"], "translated")):
            fz = subprocess.run([asan, "fuzz", "20000", "5"] + extra, capture_output=True, text=True)
            if fz.returncode:
                fails += 1
                why = [ln for ln in fz.stderr.splitlines() if "ERROR:" in ln or "runtime error" in ln]
                print(f"  FAIL fuzz, {what}: " + (why[0].strip() if why else f"exit {fz.returncode}"))
                print(fz.stderr[-3000:])
            else:
                first, *rest = fz.stdout.strip().splitlines() or [""]
                print(f"  ok   {first} ({what}), no fault reached the host")
                for line in rest:                # the chained cases, run again under ASan
                    print(f"  {line} (under ASan)")
    print(f"cpu16_hostcheck: {'FAILED' if fails else 'PASS'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
