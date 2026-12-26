// jit16.c -- the JIT's block cache: the code arena, the table from a block start to its
// translation, the dispatcher that runs blocks, and invalidation when a store hits translated
// code (jit16.h). The x86 is jit16_x86.c's.
//
// THE ARENA IS FLUSHED WHOLE WHEN FULL, QEMU's tb_flush: a block's host code is never freed on
// its own, so an invalidated block's bytes stay until the next flush (docs/design/w16-jit-design.md,
// "Stage 1"). The flush and invalidation counters say whether a program churns enough for
// per-page reclaim to be worth having.
//
// 16-BIT BLOCKS DO NOT COMPILE THEIR SEGMENTS IN. 32-bit flat code keeps DS and SS for long
// stretches, so its blocks are made for them (keyed on them, their bases constants). 16-bit code
// loads ES -- and DS -- every few instructions (a far pointer is LES), so its blocks read each
// access's base and limit from c->jseg at run time (cpu16.h), are keyed on CS alone, and run on
// through a segment load: jit16_sreg() makes the register's entry true, jseg_sync() after a call-out.
//
// A LINE OF THE ARENA IS 64 BYTES (CPU16_JIT_LINE), and c->jit_lines has one byte per line: bit 0
// set where some live block's guest code lies. A store into a set line, from the interpreter, from
// translated code (which leaves the block first and lets the interpreter do the store) or from
// the C side, drops the blocks of that PAGE that overlap it. A block start whose block keeps being
// dropped is given up and left to the interpreter, DOSBox's answer to the same thrash.
//
// SELF-MODIFYING CODE THAT REWRITES OPERANDS -- Build's texture loops patch immediates and
// displacements before every call -- is translated once, as DOSBox's dynamic core does it. A store
// into a marked line sets the bytes' bits in c->jit_smc, and a block dropped by one leaves its lines
// marked (bit 1, until a block is made there again, a flush or the memory's release) so the
// routine's other patches are seen too.
// A block made again loads a rewritten operand from the guest's bytes as it runs (jit16_x86.c),
// and a store that lands inside such fields alone drops nothing. A rewritten opcode, ModRM or
// branch displacement is GUARDED -- compared as the block runs, the instruction the interpreter's
// when it changed -- and named in the fields too: Heretic moves a RET through an unrolled loop.
// j->wmap counts, per arena byte, the live blocks that compiled it in -- fields left out, DOSBox's
// write map -- so a store where it is 0 is done without walking the page's blocks, and a translated
// store there runs on in its block, recording nothing (jit16_x86.c's check_tail()).
//
// A RUN ENDS ON THE INTERPRETER'S INSTRUCTION: a block runs only if all of it fits before
// c->jit_stop (its entry check), and leaves after a REP that leaves the rest no room (past_fit()), so
// a translated program takes its interrupts where the interpreted one does, and the two can be
// compared over a whole run (docs/design/w16-jit-design.md, "Stage 6").
//
// REAL MODE IS 16-BIT CODE WHOSE SEGMENTS ARE PARAGRAPHS: its blocks are keyed and guarded on c->real,
// and its segment loads and far transfers are translated (jit16_x86.c).
//
// THE PROGRAM'S OWN PROTECTED MODE (gpm) IS PROTECTED MODE OVER ITS OWN TABLES: its blocks are keyed and
// guarded like w16's, on selectors and desc_gen, which cpu16.c bumps when a load changes a hidden
// descriptor -- the program rewrites its GDT with plain stores. Its segment loads, far transfers, INT n
// and IRET are the interpreter's, which reads those tables.
//
// BLOCKS ARE CHAINED (QEMU's goto_tb and its jump cache): a direct exit's JMP is patched to go
// straight into the block the dispatcher ran after it, and an indirect one (RET, JMP r/m) jumps
// into the block the jump cache holds for its target. Both stay in translated code only while
// c->steps with the run's count is under c->jit_stop, so the tick and the slice's end come as they
// did. A link joins blocks made for the same CS (and DS and SS: a 32-bit one's) with the same
// descriptors, so the guard that let the first block run holds for the second. A DROPPED BLOCK'S
// INCOMING JUMPS ARE POINTED BACK BEFORE ANY TRANSLATED CODE RUNS AGAIN, by the dispatcher, never
// from inside a call-out: patching makes a code page writable and not executable for a moment, and
// the block that called out runs on that code when it returns.
#include "jit16_internal.h"
#include "lin16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define JIT_ARENA      (32u << 20)   // host code; full means flush
#define JIT_THRESHOLD  50            // arrivals before a block start is translated (LuaJIT's 56)
#define JIT_GIVE_UP    32            // drops by a store before a block start is left to the interpreter, until a flush
#define JIT_JC_BITS    14            // the jump cache: 2^bits blocks, direct-mapped (QEMU's tb_jmp_cache)
#define JIT_JC_PAGE_BITS 8           // ...under paging a linear page's block starts in a run of 2^bits slots:
                                     // fewer, and WIN386's hot ring-0 pages evicted their own starts
#define JIT_SEEN       (1u << 14)    // the selectors seen: one entry per table index and TI bit
#define JSEEN_MANY     0xFF          // a seen entry's kind: registers held two descriptors under it at once
#define JIT_MEMO_BITS  6             // jseg_fill()'s memo: 64 selectors, direct-mapped
#define JIT_GPM_BITS   8             // the program's own tables' memo: 256 selectors (index and TI), direct-mapped

// One block START -- with the DS and SS it is reached under, since a block's accesses are compiled
// for them: code called with two data segments is two entries, not one translated over and over.
struct jkey {
    const uint8_t *host;             // NULL: an empty slot
    uint32_t ip;
    uint16_t cs, ds, ss;
    uint8_t mode;                    // jit_mode(): never the same block as one made in another mode
    uint8_t ssbig;                   // 16-bit protected-mode code: SS's B bit (its pushes use ESP)
};

struct jent {
    struct jkey k;
    uint8_t refused;                 // its first instruction cannot be translated
    uint8_t drops;                   // its block dropped by a store into its code, this many times
    uint32_t count;
    struct jblock *b;
};

struct jit16 {
    struct jit16_stats st;
    unsigned threshold;
    uint8_t *code;                   // the arena, JIT_ARENA bytes
    uint32_t top;
    struct jent *tab;
    uint32_t tab_mask, tab_used;
    struct jblock *all;              // every block since the last flush
    struct jblock **page_blocks;     // per arena page (lin_size >> 12), the live blocks there
    uint32_t npages;
    uint8_t *wmap;                   // per arena byte, the live blocks that compiled it in (255: many)
    uint8_t *buf;                    // the translator's output, before it is copied in
    int off;                         // turned off: a page of code could not be made executable again
    struct jblock *jc[1u << JIT_JC_BITS];   // a recently run block per (EIP, CS) slot: a hint, checked
    struct jmemo {                   // w16's protected mode's selectors as jseg_fill() made them, by
        uint16_t sel;                // (selector, desc_gen) -- which name one descriptor (cpu16.c, "A HIDDEN
        uint8_t used, big;           // DESCRIPTOR THAT CHANGED"): Borland's far calls load CS millions of
        uint32_t gen;                // times a second
        const struct cpu16_desc *d;
        struct cpu16_jseg g;
    } memo[1u << JIT_MEMO_BITS], memo_tmp;
    struct jgpm {                    // THE GPM MEMO: a selector of the program's own tables as a load made it
        uint64_t raw;                // its entry's eight bytes
        uint32_t gen;                // desc_gen when it was made
        uint16_t sel;                // index and TI (RPL cleared)
        uint8_t used, big;
        struct cpu16_desc d;
        struct cpu16_jseg g;
    } gpm[1u << JIT_GPM_BITS];
    struct jblock *unlink;           // dropped blocks whose incoming jumps still go to them
    uint32_t drops, invlpgs;         // blocks dropped (or a memo slot emptied) and INVLPGs, ever: a FAR SITE's check
    struct jseen {                   // the program's own protected mode's selectors as loaded in this
        uint32_t epoch;              // generation (jit16_seg_loaded()); live while it is seen_epoch
        struct cpu16_desc d;
    } *seen;
    uint32_t seen_epoch, seen_gen;   // the epoch begun when desc_gen was seen_gen
    uint8_t seen_live;
    uint32_t rlim[CPU16_SREGS];      // real mode's kept limits, as every real-mode block compiled them in
};

static struct cpu16 *g_lin_cpu;      // lin16's free tells the JIT through this (one CPU per process)

static uint32_t hash_ptr(const uint8_t *p) {
    uint64_t x = (uint64_t)(uintptr_t)p * 0x9E3779B97F4A7C15ULL;
    return (uint32_t)(x >> 32);
}

static int tab_alloc(struct jit16 *j, uint32_t size) {
    j->tab = calloc(size, sizeof *j->tab);
    if (!j->tab) return -1;
    j->tab_mask = size - 1;
    j->tab_used = 0;
    return 0;
}

// Selector `sel` as translated 16-bit code reaches it, from descriptor `d`, into `g`: a data or code
// segment inside the arena, its reach cut where the arena ends (the interpreter takes an access past it
// and decides). INTO A POINTER, NOT RETURNED: the 12-byte struct came back assembled through the stack,
// and its reload stalled on store forwarding at every segment load.
static void jseg_of(const struct cpu16 *c, const struct cpu16_desc *d, struct cpu16_jseg *g) {
    g->k = g->rend = g->wend = 0;
    // An expand-down segment keeps no reach: its accesses leave the block for the interpreter's check.
    if (!d || !c->lin || (d->kind != D_DATA && d->kind != D_CODE) || (d->flags & CPU16_DF_DOWN)) return;
    if (c->pg && (d->flags & CPU16_DF_LIN)) {
        // Under paging the base is LINEAR and reaches anywhere: the block's TLB probe makes it an arena offset.
        uint64_t end = (uint64_t)d->limit + 1;
        g->k = d->lin;
        g->rend = end > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)end;
        g->wend = d->kind == D_DATA ? g->rend : 0;
        return;
    }
    uint64_t k;
    if (d->flags & CPU16_DF_LIN) k = (uint32_t)(d->lin - c->lin_origin);
    else if (d->base && d->base >= c->lin && d->base < c->lin + c->lin_size) k = (uint64_t)(d->base - c->lin);
    else return;
    if (k >= c->lin_size) return;
    uint64_t end = (uint64_t)d->limit + 1;
    if (end > c->lin_size - k) end = c->lin_size - k;
    g->k = (uint32_t)k;
    g->rend = (uint32_t)end;
    g->wend = d->kind == D_DATA ? (uint32_t)end : 0;
}

// `sel` in w16's own protected mode (not real mode's paragraphs, not the program's own tables): its
// descriptor and reach, made once per descriptor generation.
static const struct jmemo *memo_of(struct cpu16 *c, uint16_t sel) {
    struct jit16 *j = c->jit;
    // Never the others': gpm_desc() answers in a temporary, and a paragraph is no selector.
    struct jmemo *m = c->real || c->gpm ? &j->memo_tmp : &j->memo[(sel >> 3) & ((1u << JIT_MEMO_BITS) - 1)];
    if (m == &j->memo_tmp || !m->used || m->sel != sel || m->gen != c->desc_gen) {
        const struct cpu16_desc *d = cpu16_desc_of(c, sel);
        *m = (struct jmemo){ sel, 1, d && (d->flags & CPU16_DF_BIG), c->desc_gen, d, { 0, 0, 0 } };
        jseg_of(c, d, &m->g);
    }
    return m;
}

// The segment register `s` as translated 16-bit code reaches it (jseg_of()).
static void jseg_fill(struct cpu16 *c, int s) {
    c->jseg_sel[s] = c->sreg[s];
    if (!c->real && !c->gpm) {
        const struct jmemo *m = memo_of(c, c->sreg[s]);
        c->jseg[s] = m->g;
        if (s == S_SS) c->jseg_ss_big = m->big;
        return;
    }
    const struct cpu16_desc *d = cpu16_seg(c, s);
    jseg_of(c, d, &c->jseg[s]);
    if (s == S_SS) c->jseg_ss_big = d && (d->flags & CPU16_DF_BIG);
}

// c->jseg made true again: every register after a descriptor changed or the mode did, else those loaded since.
static void jseg_sync(struct cpu16 *c) {
    uint8_t mode = jit_mode(c);
    if (!c->jseg_valid || c->jseg_gen != c->desc_gen || c->jseg_mode != mode) {
        for (int s = 0; s < CPU16_SREGS; s++) jseg_fill(c, s);
        c->jseg_gen = c->desc_gen;
        c->jseg_mode = mode;
        c->jseg_valid = 1;
        return;
    }
    for (int s = 0; s < CPU16_SREGS; s++)
        if (c->jseg_sel[s] != c->sreg[s]) jseg_fill(c, s);
}

static int same_key(const struct jkey *a, const struct jkey *b) {
    return a->host == b->host && a->ip == b->ip && a->cs == b->cs && a->ds == b->ds && a->ss == b->ss &&
           a->mode == b->mode && a->ssbig == b->ssbig;
}

// The entry for `k`, made when `make`. NULL when the table cannot grow.
static struct jent *tab_find(struct jit16 *j, const struct jkey *k, int make) {
    for (uint32_t i = hash_ptr(k->host) & j->tab_mask;; i = (i + 1) & j->tab_mask) {
        struct jent *e = &j->tab[i];
        if (!e->k.host) {
            if (!make) return 0;
            if ((j->tab_used + 1) * 2 > j->tab_mask + 1) {
                // Half full: twice the size, the entries rehashed. Sized to the program, not capped.
                struct jent *old = j->tab;
                uint32_t n = j->tab_mask + 1;
                if (tab_alloc(j, n * 2) < 0) { j->tab = old; return 0; }
                for (uint32_t m = 0; m < n; m++)
                    if (old[m].k.host) *tab_find(j, &old[m].k, 1) = old[m];
                free(old);
                return tab_find(j, k, 1);
            }
            e->k = *k;
            j->tab_used++;
            return e;
        }
        if (same_key(&e->k, k)) return e;
    }
}

static struct jkey key_of(const struct jblock *b) {
    return (struct jkey){ b->host, b->ip, b->cs, b->b16 ? 0 : b->ds, b->b16 ? 0 : b->ss, b->mode, b->ssbig };
}

// b's bytes counted in, or out, of j->wmap -- its fields (ascending) left out. A count that reaches
// 255 stays there: the byte is then always looked at block by block.
static void wmap_add(struct jit16 *j, const struct jblock *b, int add) {
    if (b->rel == JIT_NO_REL || !j->wmap) return;
    uint32_t f = 0;
    for (uint32_t a = b->rel; a < b->rel + b->len; a++) {
        while (f < b->nfields && a >= b->fields[f].rel + b->fields[f].n) f++;
        if (f < b->nfields && a >= b->fields[f].rel) continue;
        uint8_t *w = &j->wmap[a];
        if (*w == 255) continue;
        if (add) (*w)++;
        else if (*w) (*w)--;
    }
}


// How far a block's last instruction may reach into the page after its own: an x86 instruction's
// longest, less its first byte.
#define CROSS_MAX 14

static void lines_mark(struct cpu16 *c, const struct jblock *b, uint8_t bit) {
    if (b->rel == JIT_NO_REL) return;
    for (uint32_t l = b->rel >> CPU16_JIT_LINE; l <= (b->rel + b->len - 1) >> CPU16_JIT_LINE; l++)
        c->jit_lines[l] |= bit;
}

// A block made over lines a store had marked: its code mark sees their stores from now on, and the
// rewrite mark goes -- left behind, it sent every store there through the interpreter for good.
static void lines_take(struct cpu16 *c, const struct jblock *b) {
    if (b->rel == JIT_NO_REL) return;
    for (uint32_t l = b->rel >> CPU16_JIT_LINE; l <= (b->rel + b->len - 1) >> CPU16_JIT_LINE; l++)
        c->jit_lines[l] = LINE_CODE;
}

void jit16_flush(struct cpu16 *c) {
    struct jit16 *j = c->jit;
    if (!j) return;
    if (c->x87_traps) c->x87_traps = !cpu16_x87_masked(c);   // the blocks made from here on know no other
    for (struct jblock *b = j->all, *n; b; b = n) {
        n = b->all_next;
        if (b->rel != JIT_NO_REL) {
            for (uint32_t l = b->rel >> CPU16_JIT_LINE; l <= (b->rel + b->len - 1) >> CPU16_JIT_LINE; l++)
                c->jit_lines[l] = 0;         // a rewrite mark too: blocks made again learn from c->jit_smc
            j->page_blocks[b->rel >> 12] = 0;
        }
        if (b->live) wmap_add(j, b, 0);      // a dropped one was counted out then
        free(b->fields), free(b->spin);
        free(b);
    }
    if (j->all || j->tab_used) {         // else both tables are as the last flush left them
        memset(j->jc, 0, sizeof j->jc);
        memset(j->tab, 0, (size_t)(j->tab_mask + 1) * sizeof *j->tab);
    }
    j->all = 0;
    j->unlink = 0;
    j->tab_used = 0;
    j->top = 0;
    memset(j->memo, 0, sizeof j->memo);  // a flush starts over: a test driver resets desc_gen with it
    memset(j->gpm, 0, sizeof j->gpm);
    j->seen_live = 0;                    // ...so the selectors seen begin again too: the memo trusts them
    j->st.flushes++;
}

// A page's code lines again, from the live blocks it still has; its rewritten lines stay.
static void lines_rebuild(struct cpu16 *c, struct jit16 *j, uint32_t pg) {
    uint8_t *l = c->jit_lines + ((size_t)pg << (12 - CPU16_JIT_LINE));
    for (unsigned i = 0; i < 1u << (12 - CPU16_JIT_LINE); i++) l[i] &= LINE_SMC;
    for (struct jblock *b = j->page_blocks[pg]; b; b = b->page_next) lines_mark(c, b, LINE_CODE);
    if (pg)
        for (struct jblock *b = j->page_blocks[pg - 1]; b; b = b->page_next)
            if ((b->rel + b->len - 1) >> 12 == pg) lines_mark(c, b, LINE_CODE);
}

// Its descriptors as the block was made for them? A descriptor changed in place bumps desc_gen
// for every one, so the snapshot is compared then, not trusted.
static int same_desc(const struct cpu16_desc *a, const struct cpu16_desc *b) {
    return a->base == b->base && a->limit == b->limit && a->lin == b->lin && a->kind == b->kind &&
           a->flags == b->flags;
}

// What a 16-bit block's key says of SS: its B bit, as jseg_fill() reads it for the block's own check
// (jit16_x86.c's ss_kind()). Real mode's stack is SP there.
static uint8_t ss_big(struct cpu16 *c) {
    if (c->real) return 0;
    const struct cpu16_desc *d = cpu16_seg(c, S_SS);
    return d && (d->flags & CPU16_DF_BIG);
}

// THE JUMP CACHE'S SLOT for a block start: EIP and CS hashed. What it holds is checked on use.
// UNDER PAGING BY ITS LINEAR ADDRESS, a page's starts in one run of slots (QEMU's tb_jmp_cache hash),
// so INVLPG empties that run alone (jit16_invlpg()) instead of the whole cache. CS's hidden descriptor
// is c->rm[S_CS] there: paging is the program's own protected mode's and V86 mode's.
static uint32_t jc_page(uint32_t page) {
    return ((page * 0x9E3779B1u) >> (32 - (JIT_JC_BITS - JIT_JC_PAGE_BITS))) << JIT_JC_PAGE_BITS;
}

static uint32_t jc_slot_lin(uint32_t lin) {
    return jc_page(lin >> 12) | ((lin ^ lin >> JIT_JC_PAGE_BITS) & ((1u << JIT_JC_PAGE_BITS) - 1));
}

static uint32_t jc_slot(const struct cpu16 *c, uint32_t ip, uint16_t cs) {
    if (c->pg) return jc_slot_lin(c->rm[S_CS].lin + ip);
    return ((ip ^ (uint32_t)cs << 7) * 0x9E3779B1u) >> (32 - JIT_JC_BITS);
}

// A block's own slot, as jc_slot() finds it while the block's CS is loaded.
static uint32_t jc_slot_of(const struct cpu16 *c, const struct jblock *b) {
    if (b->mode & JIT_MODE_PG) return jc_slot_lin(b->cs_d.lin + b->ip);
    return jc_slot(c, b->ip, b->cs);
}

void jit16_invlpg(struct cpu16 *c, uint32_t lin) {
    struct jit16 *j = c->jit;
    if (!j) return;
    j->invlpgs++;
    // The page before too, for a block whose last instruction runs onto this one (QEMU clears both).
    memset(&j->jc[jc_page(lin >> 12)], 0, sizeof *j->jc << JIT_JC_PAGE_BITS);
    memset(&j->jc[jc_page((lin >> 12) - 1)], 0, sizeof *j->jc << JIT_JC_PAGE_BITS);
}

// THE SELECTORS SEEN. desc_gen tells everything that trusts a selector it saw (jc_get(), guard_ok(),
// jseg_sync(), the fetch window) that one may name another descriptor now; the program's own protected
// mode rewrites its tables with plain stores, so a load is where that shows. Bumping it at every load that
// changed a register's hidden descriptor bumped it at every switch of DS between two selectors, and emptied
// the jump cache each time. So a load bumps only when its selector names another descriptor than
// registers held under it in this generation.
// INVARIANT: within a generation every register that held a selector held the descriptor its entry here
// keeps. A new epoch begins at the first load after desc_gen moved, seeded from the six registers as they
// were (the one loading as before the load), so a selector held since an earlier generation is known too;
// two registers holding different descriptors under one selector mark it JSEEN_MANY, its next load bumps.
// THE TRAP: registers that stop holding selectors without a load -- V86 mode entered -- are recorded as
// they go (jit16_seen_regs()), or a generation begun later would be seeded with paragraphs instead.
// THE NULL SELECTOR IS LEFT OUT: its register keeps the base and limit it had (gpm_null()), which differ
// at every load, and nothing trusts them -- unusable (D_FREE), its accesses are the interpreter's.
static int seen_same(struct jit16 *j, uint16_t sel, const struct cpu16_desc *d) {
    if (!(sel & 0xFFFC)) return 1;
    struct jseen *e = &j->seen[sel >> 2];
    if (e->epoch != j->seen_epoch) {
        e->epoch = j->seen_epoch;
        e->d = *d;
        return 1;
    }
    if (e->d.kind != JSEEN_MANY && cpu16_same_hidden(&e->d, d)) return 1;
    e->d.kind = JSEEN_MANY;
    struct jgpm *m = &j->gpm[(sel >> 2) & ((1u << JIT_GPM_BITS) - 1)];
    if (m->sel == (sel & 0xFFFC)) m->used = 0;   // the memo's slot goes with it (THE GPM MEMO)...
    j->drops++;                                  // ...and every far site made from it
    return 0;
}

// This generation's epoch, begun if desc_gen moved since; 1 when it was begun now.
static int seen_epoch(struct cpu16 *c, struct jit16 *j) {
    if (j->seen_live && j->seen_gen == c->desc_gen) return 0;
    if (++j->seen_epoch == 0) {
        memset(j->seen, 0, JIT_SEEN * sizeof *j->seen);
        j->seen_epoch = 1;
    }
    j->seen_gen = c->desc_gen;
    j->seen_live = 1;
    return 1;
}

void jit16_seg_loaded(struct cpu16 *c, int s, uint16_t was_sel, const struct cpu16_desc *was) {
    struct jit16 *j = c->jit;
    if (!j->seen && !(j->seen = calloc(JIT_SEEN, sizeof *j->seen))) {
        if (!cpu16_same_hidden(was, &c->rm[s])) cpu16_desc_changed(c);   // the register's own change, as before
        return;
    }
    if (seen_epoch(c, j))
        for (int r = 0; r < CPU16_SREGS; r++)
            (void)seen_same(j, r == s ? was_sel : c->sreg[r], r == s ? was : &c->rm[r]);
    if (!seen_same(j, c->sreg[s], &c->rm[s])) cpu16_desc_changed(c);
}

// THE GPM MEMO. A load from the program's own tables still reads its entry, as a 386 does; a slot answers
// for those eight bytes in its generation with what follows from them -- the parse, the reach (jseg_of()
// reads paging and the arena besides, fixed within a generation) and the selectors seen.
// INVARIANT: a slot is made only while this generation's epoch is live and its selector's seen entry
// holds the slot's descriptor, so a hit is a load jit16_seg_loaded() would have passed unchanged.
// THE TRAP: a load that BUMPED makes no slot. The next load begins the epoch and seeds it with the
// register's previous selector; a hit there would skip that, and a block compiled under that selector
// would be trusted after its entry moved (gpmjit.asm's s_bump step). seen_same() empties the slot of a
// selector it marks MANY, so a slot never outlives its seen entry.
int jit16_gpm_hit(struct cpu16 *c, int s, uint16_t sel, const uint8_t *e) {
    struct jit16 *j = c->jit;
    const struct jgpm *m = &j->gpm[(sel >> 2) & ((1u << JIT_GPM_BITS) - 1)];
    uint64_t raw;
    memcpy(&raw, e, 8);
    if (!m->used || m->raw != raw || m->sel != (sel & 0xFFFC) || m->gen != c->desc_gen) return 0;
    c->rm[s] = m->d;
    c->jseg[s] = m->g;
    c->jseg_sel[s] = sel;
    if (s == S_SS) c->jseg_ss_big = m->big;
    j->st.gpm_memo++;
    return 1;
}

void jit16_gpm_put(struct cpu16 *c, int s, const uint8_t *e) {
    struct jit16 *j = c->jit;
    jseg_fill(c, s);
    j->st.gpm_memo_miss++;
    if (!j->seen || !j->seen_live || j->seen_gen != c->desc_gen) return;   // the load bumped: not seen yet
    struct jgpm *m = &j->gpm[(c->sreg[s] >> 2) & ((1u << JIT_GPM_BITS) - 1)];
    memcpy(&m->raw, e, 8);
    m->gen = c->desc_gen;
    m->sel = c->sreg[s] & 0xFFFC;
    m->used = 1;
    m->big = (c->rm[s].flags & CPU16_DF_BIG) != 0;
    m->d = c->rm[s];
    m->g = c->jseg[s];
}

void jit16_seen_regs(struct cpu16 *c) {
    struct jit16 *j = c->jit;
    if (!j) return;
    if (!j->seen && !(j->seen = calloc(JIT_SEEN, sizeof *j->seen))) {
        cpu16_desc_changed(c);                         // no table: what trusted them looks again
        return;
    }
    (void)seen_epoch(c, j);
    for (int r = 0; r < CPU16_SREGS; r++) (void)seen_same(j, c->sreg[r], &c->rm[r]);
}

// The block to run at CS:ip without the table: the cache's, when it is live and was made for
// these selectors and checked against these descriptors -- guard_ok()'s fast answer.
static struct jblock *jc_get(struct cpu16 *c, struct jit16 *j, uint32_t ip) {
    struct jblock *b = j->jc[jc_slot(c, ip, c->sreg[S_CS])];
    if (!b || !b->live || b->ip != ip || b->cs != c->sreg[S_CS] || b->gen != c->desc_gen || b->mode != jit_mode(c))
        return 0;
    if (!b->b16 && (b->ds != c->sreg[S_DS] || b->ss != c->sreg[S_SS])) return 0;
    if (b->b16 && b->ssbig != ss_big(c)) return 0;
    return b;
}

// The six arithmetic flags between c->flags and c->jit_fl, where translated code keeps them (cpu16.h):
// in before it runs and after everything in C it calls that may read or write them, out before.
#define FLAGS_LOW (F_CF | F_PF | F_AF | F_ZF | F_SF)
static inline void flags_in(struct cpu16 *c) {
    c->jit_fl = (uint16_t)((c->flags & FLAGS_LOW) << 8 | (c->flags & F_OF ? 1 : 0));
}
static inline void flags_out(struct cpu16 *c) {
    c->flags = (uint16_t)((c->flags & ~(FLAGS_LOW | F_OF)) | (c->jit_fl >> 8 & FLAGS_LOW) | (c->jit_fl & 1 ? F_OF : 0));
}

// One instruction by the interpreter, for translated code.
static void step_out(struct cpu16 *c) {
    flags_out(c);
    cpu16_jit_step(c);
    flags_in(c);
}

void jit16_popf(struct cpu16 *c, uint32_t v, int o32) {
    cpu16_popf(c, v, o32);
    flags_in(c);
}

const uint8_t *jit16_wmap(const struct cpu16 *c) { return c->jit ? c->jit->wmap : 0; }

// A far transfer or INT n that reached THE DPMI HOST'S OWN STUB (bop_cs), whose one instruction is a
// BOP answering in C -- INT 21h, 31h, 2Fh, 33h, 10h, a hooked vector chained to its default, an IRQ's
// return: the BOP stepped here, as the interpreter would step it next, so the block goes on into the
// program's code it returns to instead of leaving to the dispatcher (Jazz Jackrabbit asks INT 21h for
// its file position a million times a second). Not unless both fit in the run, and the BOP sees the
// time it runs at: `done`, the run's count not yet in c->steps, is added for it and taken off again.
// From a 16-bit block only (c->cs32 is still the caller's: a delivery leaves it to the next fetch).
// 1: done, c->ip where it went on; 0: not a stub's BOP, nothing done.
static int host_stub(struct cpu16 *c, struct jit16 *j, uint64_t done) {
    uint32_t avail;
    const uint8_t *p;
    if (!c->bop_cs || c->sreg[S_CS] != c->bop_cs || c->real || c->cs32 || c->cut || c->steps + done + 1 > c->jit_stop ||
        !(p = cpu16_code_at(c, c->ip, &avail)) || avail < 2 || p[0] != 0xC4 || p[1] != 0xC4)
        return 0;
    c->steps += done;
    step_out(c);
    c->steps += 1 - done;
    j->st.run_insns++;
    j->st.far_bop++;
    return 1;
}

static struct jblock *lookup(struct cpu16 *c, struct jit16 *j, uint32_t ip, uint64_t done) {
    if (host_stub(c, j, done)) {
        // A fault, an exit or a wait leaves through the interpreter's turn (jit16_run()); so does
        // anything a block could not go on through -- and anything but a 16-bit block of w16's own
        // protected mode, which is all a 16-bit block's body may jump into (a reflection is in real mode).
        if (c->fault || c->exited) c->jit_early = 1;
        if (c->fault || c->exited || c->cut || (c->flags & F_TF) || c->sreg[S_CS] == c->bop_cs || c->real ||
            c->gpm || memo_of(c, c->sreg[S_CS])->big) {
            j->st.lookup_miss++;
            return 0;
        }
        ip = c->ip;
        jseg_sync(c);                    // the call may have loaded any of them (ES:DI of a result)
    }
    struct jblock *b = jc_get(c, j, ip);
    if (!b) { j->st.lookup_miss++; return 0; }
    j->st.lookup_hit++;
    return b;
}

const uint8_t *jit16_lookup(struct cpu16 *c, uint32_t ip, uint64_t done) {
    struct jblock *b = lookup(c, c->jit, ip, done);
    // In past the loads of DS's and SS's bases: a 32-bit block's are compiled in, and the block that
    // jumped here may have been made for others -- a far transfer or a segment load came between.
    return b ? b->code + b->reseg : 0;
}

// A JMP's rel32 at `at` pointed at `to`, the page made writable for the write alone (W^X). -1 when
// it could not be made writable (nothing changed); -2 when it could not be made executable again,
// which turns the JIT off as translate() does. Called only from the dispatcher (the file's top).
static int patch_jmp(struct cpu16 *c, struct jit16 *j, uint8_t *at, const uint8_t *to) {
    uintptr_t lo = (uintptr_t)at & ~(uintptr_t)4095, hi = ((uintptr_t)at + 4 + 4095) & ~(uintptr_t)4095;
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_WRITE) != 0) return -1;
    int32_t rel = (int32_t)(to - (at + 4));
    memcpy(at, &rel, 4);
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_EXEC) != 0) {
        fprintf(stderr, "w16: the JIT could not make its code executable again -- interpreted from here\n");
        jit16_flush(c);
        j->off = 1;
        return -2;
    }
    return 0;
}

// Exit `i` of `a` linked to `b`, which the dispatcher is about to run after `a` left through it.
// -2 when the JIT turned off.
static int link(struct cpu16 *c, struct jit16 *j, struct jblock *a, unsigned i, struct jblock *b) {
    struct jexit *x = &a->exit[i];
    if (x->to || !a->live || !b->live || x->ip != b->ip || a->cs != b->cs || a->b16 != b->b16 ||
        a->ssbig != b->ssbig || a->mode != b->mode || !same_desc(&a->cs_d, &b->cs_d))
        return 0;
    if (!a->b16 && (a->ds != b->ds || a->ss != b->ss || !same_desc(&a->ds_d, &b->ds_d) ||
                    !same_desc(&a->ss_d, &b->ss_d)))
        return 0;
    // UNDER PAGING ONLY WITHIN ONE LINEAR PAGE (QEMU's goto_tb rule): `a` was entered through a lookup of
    // its physical code, so a target on the same page is on the same frame however the tables change
    // later; one on another page may be mapped elsewhere by then, and goes through the lookup.
    if ((a->mode & JIT_MODE_PG) && (a->cs_d.lin + a->ip) >> 12 != (b->cs_d.lin + b->ip) >> 12) return 0;
    int r = patch_jmp(c, j, a->code + x->at, b->code + b->body);
    if (r < 0) return r == -2 ? -2 : 0;      // -1: not linked, nothing changed
    x->to = b;
    x->next = b->in;
    x->next_i = b->in_i;
    b->in = a;
    b->in_i = (uint8_t)i;
    j->st.links++;
    return 0;
}

// The dropped blocks' incoming jumps pointed back at their own stubs. -2 when the JIT turned off.
static int unlink_dropped(struct cpu16 *c, struct jit16 *j) {
    while (j->unlink) {
        struct jblock *b = j->unlink;
        while (b->in) {
            struct jblock *a = b->in;
            struct jexit *x = &a->exit[b->in_i];
            b->in = x->next;
            b->in_i = x->next_i;
            x->to = 0;
            int r = patch_jmp(c, j, a->code + x->at, a->code + x->out);
            if (r == -2) return -2;                  // the flush took the list
            if (r < 0) { jit16_flush(c); return 0; } // a jump into a dropped block may not stay
        }
        j->unlink = b->unlink_next;
    }
    return 0;
}

// THE ONE WAY A BLOCK GOES before a flush: out of the table, out of its page's list, and its
// lines unmarked unless another block still covers them -- a mark left behind would send every
// store there to the interpreter for good. Its bytes stay in the arena until the flush. Its own
// exits leave their targets' lists now; the jumps INTO it are pointed back later (unlink_dropped()),
// and until then no translated code runs.
static void block_drop(struct cpu16 *c, struct jit16 *j, struct jblock *b) {
    b->live = 0;
    j->drops++;
    wmap_add(j, b, 0);
    for (unsigned i = 0; i < b->nexit; i++) {
        struct jexit *x = &b->exit[i];
        if (!x->to) continue;
        struct jblock **pa = &x->to->in;
        uint8_t *pi = &x->to->in_i;
        while (*pa && !(*pa == b && *pi == i)) {
            struct jexit *y = &(*pa)->exit[*pi];
            pa = &y->next;
            pi = &y->next_i;
        }
        if (*pa) { *pa = x->next; *pi = x->next_i; }
        x->to = 0;
    }
    if (b->in) {
        b->unlink_next = j->unlink;
        j->unlink = b;
    }
    struct jkey k = key_of(b);
    struct jent *e = tab_find(j, &k, 0);
    if (e && e->b == b) { e->b = 0; e->count = 0; }
    if (b->rel == JIT_NO_REL) return;
    uint32_t pg = b->rel >> 12;
    struct jblock **pp = &j->page_blocks[pg];
    while (*pp && *pp != b) pp = &(*pp)->page_next;
    if (*pp) *pp = b->page_next;
    lines_rebuild(c, j, pg);
    if ((b->rel + b->len - 1) >> 12 != pg && pg + 1 < j->npages) lines_rebuild(c, j, pg + 1);
}

// [rel, end) inside b's fields alone: a store the block reads as it runs, nothing to drop.
static int in_fields(const struct jblock *b, uint32_t rel, uint32_t end) {
    for (uint32_t a = rel; a < end; a++) {
        if (a < b->rel || a >= b->rel + b->len) continue;
        uint32_t f = 0;
        while (f < b->nfields && (a < b->fields[f].rel || a >= b->fields[f].rel + b->fields[f].n)) f++;
        if (f == b->nfields) return 0;
    }
    return 1;
}

// A store of an instruction's size is what rewrites an operand; a C-side copy over code (a file
// read, an overlay, an EMS or XMS move, MOVS in one piece) is the program loading new code: it
// drops what it covers and records nothing -- no rewritten bytes, no marks, no drop counted.
#define SMC_STORE_MAX 4

static void drop_by_store(struct cpu16 *c, struct jit16 *j, uint32_t rel, uint32_t len, int record) {
    uint32_t end = rel + len;        // the arena is far below 4 GiB: no wrap
    if (record && c->jit_smc)
        for (uint32_t a = rel; a < end; a++) c->jit_smc[a >> 3] |= (uint8_t)(1u << (a & 7));
    if (len <= SMC_STORE_MAX && j->wmap) {
        uint32_t a = rel;
        while (a < end && !j->wmap[a]) a++;
        if (a == end) { j->st.fields_kept++; return; }   // no block compiled these bytes in
    }
    uint32_t first = rel >> 12;
    if (first && (rel & 4095) < CROSS_MAX) first--;      // a block from the page before may reach in
    for (uint32_t pg = first; pg <= (end - 1) >> 12 && pg < j->npages; pg++) {
        for (struct jblock *b = j->page_blocks[pg], *n; b; b = n) {
            n = b->page_next;
            if (!(b->rel < end && rel < b->rel + b->len)) continue;
            if (record && b->nfields && in_fields(b, rel, end)) {
                j->st.fields_kept++;
                continue;
            }
            struct jkey k = key_of(b);
            struct jent *e = tab_find(j, &k, 0);
            if (record) {
                if (e && e->drops < 255) e->drops++;
                lines_mark(c, b, LINE_SMC);
            }
            block_drop(c, j, b);
            j->st.invalidated++;
        }
    }
}

void jit16_store(struct cpu16 *c, uint32_t rel, uint32_t len) {
    struct jit16 *j = c->jit;
    if (!j || !len) return;
    drop_by_store(c, j, rel, len, len <= SMC_STORE_MAX);
}

void cpu16_jit_store(struct cpu16 *c, const uint8_t *p, uint32_t len) {
    size_t rel = (size_t)(p - c->lin);
    if (!c->jit || rel >= c->lin_size) return;
    if (len > c->lin_size - rel) len = (uint32_t)(c->lin_size - rel);
    // Only when a line in the range is marked: the C side's big writes (a file read) come here
    // on every call, and most land on data.
    for (size_t l = rel >> CPU16_JIT_LINE; l <= (rel + len - 1) >> CPU16_JIT_LINE; l++)
        if (c->jit_lines[l]) { jit16_store(c, (uint32_t)rel, len); return; }
}

// Memory given back: its blocks and rewrite marks go. Its bits in c->jit_smc stay -- clearing them
// would fault in a bitmap page for every 32 KiB freed -- and cost code made there later only an
// operand read as it runs where a constant would do.
static void lin_released(void *p, uint32_t size) {
    struct cpu16 *c = g_lin_cpu;
    if (!c || !size || !c->jit) return;
    size_t rel = (size_t)((uint8_t *)p - c->lin);
    if (rel >= c->lin_size) return;
    if (size > c->lin_size - rel) size = (uint32_t)(c->lin_size - rel);
    drop_by_store(c, c->jit, (uint32_t)rel, size, 0);
    for (size_t l = rel >> CPU16_JIT_LINE; l <= (rel + size - 1) >> CPU16_JIT_LINE; l++)
        if (c->jit_lines[l] & LINE_SMC) c->jit_lines[l] &= LINE_CODE;
}

static int guard_ok(struct cpu16 *c, struct jblock *b) {
    if (b->mode != jit_mode(c)) return 0;
    if (b->b16) {                    // its data segments are read as it runs: CS alone was compiled in
        if (c->sreg[S_CS] != b->cs) return 0;
        if (c->desc_gen == b->gen) return 1;
        const struct cpu16_desc *cs = cpu16_seg(c, S_CS);
        if (!cs || !same_desc(cs, &b->cs_d)) return 0;
        b->gen = c->desc_gen;
        return 1;
    }
    if (c->sreg[S_CS] != b->cs || c->sreg[S_DS] != b->ds || c->sreg[S_SS] != b->ss) return 0;
    if (c->desc_gen == b->gen) return 1;
    const struct cpu16_desc *cs = cpu16_seg(c, S_CS), *ds = cpu16_seg(c, S_DS), *ss = cpu16_seg(c, S_SS);
    if (!cs || !ds || !ss || !same_desc(cs, &b->cs_d) || !same_desc(ds, &b->ds_d) || !same_desc(ss, &b->ss_d))
        return 0;
    b->gen = c->desc_gen;
    return 1;
}

// Translates the block at CS:EIP into the arena. NULL when it cannot be.
static struct jblock *translate(struct cpu16 *c, struct jit16 *j, const uint8_t *host, uint32_t avail) {
    struct jblock *b = calloc(1, sizeof *b);
    if (!b) return 0;
    size_t rel = (size_t)(host - c->lin);
    b->rel = c->lin && rel < c->lin_size ? (uint32_t)rel : JIT_NO_REL;
    uint32_t starts = 4096;
    if (b->rel != JIT_NO_REL) {
        // ITS INSTRUCTIONS START ON ONE PAGE, whose list it is on; the last may run up to CROSS_MAX bytes
        // into the next, so a store there also looks at the page before (drop_by_store(), lines_rebuild()).
        starts = 4096 - (b->rel & 4095);
        if (avail > starts + CROSS_MAX) avail = starts + CROSS_MAX;
    } else if (avail > 4096) {
        avail = 4096;
    }
    // 16-bit code's IP wraps at 64 KiB: a block stops short of it, and the interpreter wraps.
    if (!c->cs32 && avail > 0x10000 - (c->ip & 0xFFFF)) avail = 0x10000 - (c->ip & 0xFFFF);
    int stop_op = -1, stop_0f = -1;
    uint32_t n = jit16_translate(c, b, host, avail, starts, j->buf, JIT_CODE_MAX, &stop_op, &stop_0f);
    b->stop = (int16_t)(stop_op < 0 ? -1 : stop_op == 0x0F && stop_0f >= 0 ? 256 + stop_0f : stop_op);
    if (stop_op >= 0) {
        if (stop_op == 0x0F && stop_0f >= 0) j->st.stop_0f[stop_0f]++;
        else j->st.stop_op[stop_op]++;
    }
    if (!n) { free(b->fields), free(b->spin); free(b); return 0; }

    // W^X: the pages the copy lands on are writable only for the copy.
    uintptr_t lo = (uintptr_t)(j->code + j->top) & ~(uintptr_t)4095;
    uintptr_t hi = ((uintptr_t)(j->code + j->top + n) + 4095) & ~(uintptr_t)4095;
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_WRITE) != 0) { free(b->fields), free(b->spin); free(b); return 0; }
    memcpy(j->code + j->top, j->buf, n);
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_EXEC) != 0) {
        // The page is writable and NOT executable now, and earlier blocks live on it: every
        // block goes, and the program runs on interpreted.
        fprintf(stderr, "w16: the JIT could not make its code executable again -- interpreted from here\n");
        free(b->fields), free(b->spin);
        free(b);
        jit16_flush(c);
        j->off = 1;
        return 0;
    }
    b->code = j->code + j->top;
    b->fn = (uint32_t (*)(struct cpu16 *))(void *)(b->code + b->entry);
    j->top = (j->top + n + 15) & ~15u;

    b->host = host;
    b->ip = c->ip;           // cs, ds and ss: jit16_translate()'s
    b->gen = c->desc_gen;
    b->live = 1;
    b->all_next = j->all;
    j->all = b;
    if (b->rel != JIT_NO_REL) {
        b->page_next = j->page_blocks[b->rel >> 12];
        j->page_blocks[b->rel >> 12] = b;
        lines_take(c, b);
        wmap_add(j, b, 1);
    }
    j->st.blocks++;
    j->st.fields += b->nfields;
    j->st.insns += b->ninsn;
    j->st.code_bytes += n;
    return b;
}

// THE CALL-OUT RUNS THE INTERPRETER FROM INSIDE A BLOCK, so the block may not survive it: an
// instruction that loads a segment register changes what its accesses were compiled for, and a
// store into translated code may have dropped the block itself. Only instructions that cannot
// reach the program's own code again are called out (jit16_x86.c's callable()): a nested run could
// flush the arena under the block that is waiting here.
//
// A 16-BIT BLOCK RUNS ON THROUGH A SEGMENT LOAD: its accesses read c->jseg, made true again here. A
// 32-bit one leaves when DS or SS changed, which it was compiled for.
// AN INSTRUCTION THAT COUNTED MORE THAN ONE -- a REP, each repetition (string_op(), cpu16_movs()) --
// breaks the entry check's sum (jit16_x86.c): the rest of the block may no longer fit in the run. Then
// the block leaves after it unless a whole block still fits, and the interpreter runs to the end
// exactly. `at`: c->steps before the instruction, whose own 1 the block counts.
static int past_fit(const struct cpu16 *c, uint64_t at) {
    return c->steps != at && c->steps + JIT_MAX_INSNS > c->jit_stop;
}

uint32_t jit16_callout(struct cpu16 *c, uint32_t next, uint32_t op, uint64_t done) {
    struct jit16 *j = c->jit;
    c->steps += done;
    j->st.run_insns += done;
    uint16_t cs = c->sreg[S_CS], ds = c->sreg[S_DS], ss = c->sreg[S_SS];
    uint32_t gen = c->desc_gen;
    int b16 = !c->cs32;
    uint64_t dropped = j->st.invalidated + j->st.flushes;
    if (((op >= 0xD8 && op <= 0xDF) || op == 0x9B) && cpu16_x87_pending(c)) {
        j->st.callout_exit++;             // INT 75h, maybe: the interpreter's, from outside the block
        return 2;
    }
    j->st.callout[op & 511]++;
    uint64_t at = c->steps;
    step_out(c);
    // A FAULT IS AN INSTRUCTION RUN: run() counts the one that raised it (its ++steps comes after step()),
    // so the block counts it too (1) -- a V86 OUT that the I/O bitmap traps, every VGA write under WIN386.
    // Counted as not run (2), each left the translated run a step behind the interpreter's.
    if (c->fault || c->exited) { j->st.callout_exit++; return 1; }
    if (c->cut || c->ip != next || c->sreg[S_CS] != cs || (!b16 && (c->sreg[S_DS] != ds || c->sreg[S_SS] != ss)) ||
        c->desc_gen != gen || j->st.invalidated + j->st.flushes != dropped || (c->flags & F_TF) ||
        past_fit(c, at)) {
        j->st.callout_exit++;
        return 1;
    }
    if (b16) jseg_sync(c);
    return 0;
}

uint32_t jit16_port(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done) {
    struct jit16 *j = c->jit;
    uint16_t port = how & JIT_PORT_DX ? c->r[R_DX].w : (uint16_t)how;
    int w = (how >> 16) & 3, op = (int)(how >> 24);
    if (c->vm || (c->gpm && c->cpl > ((c->flags >> 12) & 3)) || !c->io)
        return jit16_callout(c, next, (uint32_t)op, done);   // the bitmap, or no ports: the interpreter's
    c->steps += done;                    // the device sees the time it runs at (a PIT's count)
    j->st.run_insns += done;
    uint32_t gen = c->desc_gen;
    uint64_t dropped = j->st.invalidated + j->st.flushes, at = c->steps;
    j->st.ports++;
    flags_out(c);                        // a device may look at the CPU (a snapshot, a stop)
    cpu16_port(c, port, w, (how & JIT_PORT_OUT) != 0);
    flags_in(c);
    if (c->fault || c->exited) { j->st.callout_exit++; return 1; }   // c->ip the instruction's, as a call-out's
    c->ip = next;
    // An interrupt it raised, the JIT's code dropped (a VGA mode switch closing the device window), or
    // its stall eating the rest of the run: as jit16_callout() leaves.
    if (c->cut || c->desc_gen != gen || j->st.invalidated + j->st.flushes != dropped || past_fit(c, at)) {
        j->st.callout_exit++;
        return 1;
    }
    return 0;
}

static int in_card(const struct cpu16 *c, uint32_t at, unsigned size) {
    const struct cpu16_mmio *m = &c->mmio[CPU16_MMIO_3D];
    return m->len >= size && at - m->lo <= m->len - size;
}

// No x87 parked: the 3D card's wr is integer code (cpu16.h's mmio[]). Glide streams a game's textures
// through here, Screamer 2 some 75,000 stores a frame.
static uint32_t card_wr(struct cpu16 *c, uint32_t next, uint64_t done, uint32_t at, uint32_t v, unsigned size) {
    struct jit16 *j = c->jit;
    const struct cpu16_mmio *m = &c->mmio[CPU16_MMIO_3D];
    c->steps += done;                    // the card sees the time it runs at (the retrace)
    j->st.run_insns += done;
    uint32_t gen = c->desc_gen;
    uint64_t dropped = j->st.invalidated + j->st.flushes, steps = c->steps;
    j->st.card_stores++;
    m->wr(c, at, size == 4 ? v : v & 0xFFFF, size);
    c->ip = next;
    // Its stall (the ring full) eating the rest of the run, and the rest as jit16_port() leaves.
    if (c->cut || c->desc_gen != gen || j->st.invalidated + j->st.flushes != dropped || past_fit(c, steps)) {
        j->st.callout_exit++;
        return 1;
    }
    return 0;
}

uint32_t jit16_card_store(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t at, uint32_t v) {
    unsigned size = 1u << (how >> 8);
    if (!in_card(c, at, size)) return jit16_callout(c, next, how & 0xFF, done);
    return card_wr(c, next, done, at, v, size);
}

// A triangle's vertices: Glide stores each parameter with FSTP. With an exception unmasked the store may
// not happen, and the interpreter answers that; masked, it always does.
uint32_t jit16_card_fst(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t at, uint32_t off) {
    struct cpu16_x87 *x = &c->x87;
    uint32_t v;
    if (!in_card(c, at, 4) || !cpu16_x87_fst32(c, (how >> 3 & 7) == 3, &v)) return jit16_callout(c, next, 0xD9, done);
    x->fip = c->ip;
    x->fcs = c->sreg[S_CS];
    x->fop = (uint16_t)(1u << 8 | (how & 0xFF));
    x->fdp = off;
    x->fds = c->sreg[how >> 8];
    return card_wr(c, next, done, at, v, 4);
}

// A FAR TRANSFER IN w16's OWN PROTECTED MODE -- far CALL and JMP, RETF, IRET, and INT n where `intr`
// only delivers (the DPMI host's) -- done by the interpreter from inside a 16-bit block, which then
// goes on into the block for the new CS:IP through the jump cache (jit16_x86.c's pm_far(), QEMU's
// helper-then-lookup_and_goto_ptr). ONLY BETWEEN THE PROGRAM'S OWN CODE SEGMENTS: a thunk or a
// sentinel runs host code that may run the program again, and a nested run may flush the arena under
// this block. The interpreter declines such a target before it touches CS:IP (c->jit_far); what the
// instruction changed before that -- SP, FLAGS -- is put back here, and the block leaves before it (2).
// 0: done, go on; 1: done, leave.
uint32_t jit16_far(struct cpu16 *c, uint32_t next, uint32_t op, uint64_t done) {
    struct jit16 *j = c->jit;
    (void)next;
    (void)op;
    c->steps += done;
    j->st.run_insns += done;
    uint32_t ip = c->ip, esp = c->r[R_SP].e, gen = c->desc_gen;
    uint16_t flags = c->flags, fl = c->jit_fl;
    uint8_t ac = c->ac, cs32 = c->cs32, gpm = c->gpm;
    uint64_t dropped = j->st.invalidated + j->st.flushes;
    c->jit_far = 1;
    c->jit_declined = 0;
    step_out(c);
    c->jit_far = 0;
    if (c->jit_declined) {
        c->jit_declined = 0;
        c->ip = ip;
        c->r[R_SP].e = esp;
        c->flags = flags;
        c->jit_fl = fl;
        c->ac = ac;
        j->st.far_declined++;
        return 2;
    }
    if (c->fault || c->exited) { j->st.far_declined++; return 1; }   // run, and counted (jit16_callout())
    j->st.far++;
    // THE PROGRAM'S OWN PROTECTED MODE goes on wherever the transfer went -- another ring, a size, V86
    // mode: the lookup keys on all of it (jc_get()) and enters past the segments' bases (b->reseg), and
    // the interpreter's transfer set c->cs32 (gpm_set_cs(), vm_enter()). Nothing it does runs a nested
    // run (gpm_int() goes through the program's IDT), so the arena under this block stands.
    if (gpm) {
        if (c->cut || j->st.invalidated + j->st.flushes != dropped || (c->flags & F_TF)) return 1;
        jseg_sync(c);
        return 0;
    }
    // On into a block of the same size only, BY THE NEW CS'S DESCRIPTOR: INT n's delivery (pm_deliver())
    // sets CS and leaves c->cs32 to the next fetch, and jit16_callout() takes the block's size from it -- a
    // 32-bit block's first call-out loading DS went on with DS's old base.
    const struct cpu16_desc *to = cpu16_desc_of(c, c->sreg[S_CS]);
    if (c->cut || !to || !(to->flags & CPU16_DF_BIG) != !cs32 || c->desc_gen != gen ||
        j->st.invalidated + j->st.flushes != dropped || (c->flags & F_TF))
        return 1;
    jseg_sync(c);
    return 0;
}

uint32_t jit16_gpm_far(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done, uint32_t target) {
    struct jit16 *j = c->jit;
    c->steps += done;
    j->st.run_insns += done;
    uint64_t dropped = j->st.invalidated + j->st.flushes;
    flags_out(c);
    cpu16_gpm_far16(c, (int)(how & 0xFF), (uint16_t)(target >> 16), (uint16_t)target, (uint16_t)(how >> 8), next);
    flags_in(c);
    if (c->fault || c->exited) { j->st.far_declined++; return 1; }   // run, and counted (jit16_callout())
    j->st.far++;
    j->st.far_direct++;
    // As jit16_far()'s program's own protected mode: on wherever it went, the lookup keyed on all of it.
    if (c->cut || j->st.invalidated + j->st.flushes != dropped || (c->flags & F_TF)) return 1;
    jseg_sync(c);
    return 0;
}

// The stack pointer after a far transfer whose stack work the block did, by its kind of stack: it checked
// (jit16_x86.c's ss_kind()).
static inline void far_sp(struct cpu16 *c, uint32_t sp) {
    if (c->jseg_ss_big) c->r[R_SP].e = sp;
    else c->r[R_SP].w = (uint16_t)sp;
}

// `sel`'s entry in the program's tables holds `raw` NOW: read as gpm_entry() reads it, from the table
// loaded now and inside its limit (LGDT and LLDT bump nothing). 0 also when it is not the common case --
// a page the soft TLB lacks, an entry across two, one a bounce buffer may hold newer -- for that to ask.
static inline int entry_is(const struct cpu16 *c, uint16_t sel, uint64_t raw) {
    uint32_t at = sel & 0xFFF8u, ldt = sel & 4;
    if (at + 7 > (ldt ? c->ldt.limit : c->gdtr.limit) || cpu16_bounce_live) return 0;
    uint32_t phys = (ldt ? c->ldt.lin : c->gdtr.base) + at;
    if (c->pg) {
        const struct cpu16_tlb *t = &c->tlb[(phys >> 12) & (CPU16_TLB - 1)];
        if (t->page != (phys >> 12) + 1 || (phys & 0xFFF) > 0xFF8) return 0;
        phys = t->frame | (phys & 0xFFF);
    }
    uint32_t rel = phys - c->lin_origin;
    uint64_t now;
    if (rel >= c->lin_size || c->lin_size - rel < 8) return 0;
    memcpy(&now, c->lin + rel, 8);
    return now == raw;
}

// THE FAR SITE (jit16_internal.h): CS's entry is read at every transfer, as a 386 reads it, and compared;
// what followed from those bytes the last time -- the checks, the parse, the reach, the block -- is
// remembered. INVARIANT: a hit is what the way below would do. The bytes, the selector with its RPL, the
// offset and this block's own CPL and RETF rules are all cpu16_gpm_cs_to() asks; the site is made from the
// memo's slot, in its generation (THE GPM MEMO's invariant); the block is jc_get()'s, live while none was
// dropped, its slot not emptied by an INVLPG since. THE TRAP: the site is written only if no flush came
// during the lookup (a DPMI host stub's BOP it ran), which frees the block holding the site.
const uint8_t *jit16_gpm_far_to(struct cpu16 *c, uint32_t sel, uint32_t off, uint32_t sp, uint64_t done,
                                struct jfar *site) {
    struct jit16 *j = c->jit;
    uint8_t ssbig = c->jseg_ss_big;                 // ss_big()'s: a block runs with c->jseg synced
    if (site->code && site->sel == sel && site->ip == off && site->gen == c->desc_gen &&
        site->ssbig == ssbig && site->drops == j->drops && site->invlpgs == j->invlpgs &&
        entry_is(c, (uint16_t)sel, site->raw)) {
        c->rm[S_CS] = site->d;
        c->jseg[S_CS] = site->g;
        uint16_t cs = (uint16_t)((sel & 0xFFFC) | c->cpl);
        c->sreg[S_CS] = c->segc_sel[S_CS] = c->jseg_sel[S_CS] = cs;
        c->segc[S_CS] = &c->rm[S_CS];
        c->fetch_gen = c->desc_gen - 1;
        c->ip = off;
        c->cs32 = 0;
        c->jit_probe = 1;
        far_sp(c, sp);
        j->st.far++;
        j->st.far_direct++;
        j->st.lookup_hit++;
        j->st.far_site++;
        return c->steps + done >= c->jit_stop ? JIT_FAR_LEAVE : site->code;
    }
    if (!cpu16_gpm_cs_to(c, site->ret, (uint16_t)sel, off)) return 0;
    far_sp(c, sp);
    j->st.far++;
    j->st.far_direct++;
    jseg_sync(c);                        // CS's, and every one's if the load moved desc_gen
    if (c->steps + done >= c->jit_stop) return JIT_FAR_LEAVE;   // the run's budget, as exit_r9()'s
    uint64_t flushes = j->st.flushes;
    struct jblock *b = lookup(c, j, c->ip, done);
    if (!b) return JIT_FAR_LEAVE;
    const struct jgpm *m = &j->gpm[(sel >> 2) & ((1u << JIT_GPM_BITS) - 1)];
    if (j->st.flushes == flushes && m->used && m->sel == (sel & 0xFFFC) && m->gen == c->desc_gen)
        *site = (struct jfar){ .code = b->code + b->reseg, .raw = m->raw, .ip = off, .gen = c->desc_gen,
                               .drops = j->drops, .invlpgs = j->invlpgs, .sel = (uint16_t)sel,
                               .ssbig = c->jseg_ss_big, .ret = site->ret, .g = m->g, .d = m->d };
    return b->code + b->reseg;
}

uint32_t jit16_far_to(struct cpu16 *c, uint32_t sel, uint32_t off, uint32_t sp) {
    const struct jmemo *m = memo_of(c, (uint16_t)sel);
    const struct cpu16_desc *d = m->d;
    if (!d || d->kind != D_CODE || off > d->limit || (d->flags & CPU16_DF_BIG)) {
        c->jit->st.far_declined++;
        return 0;
    }
    if (c->jseg_ss_big) c->r[R_SP].e = sp;          // the block's kind of stack: it checked (ss_kind())
    else c->r[R_SP].w = (uint16_t)sp;
    c->sreg[S_CS] = (uint16_t)sel;
    c->ip = off;
    c->jseg_sel[S_CS] = (uint16_t)sel;   // the others are true: a block runs with c->jseg synced
    c->jseg[S_CS] = m->g;
    c->jit->st.far++;
    return 1;
}

uint32_t jit16_sreg(struct cpu16 *c, uint32_t how, uint32_t sel, uint32_t val, uint32_t next) {
    struct jit16 *j = c->jit;
    int s = how & 7, after = (how >> 4) & 7, r = (how >> 8) & 7;
    uint16_t was = c->sreg[s];
    struct cpu16_desc was_d = c->rm[s];
    uint32_t gen = c->desc_gen;
    if (c->gpm) {
        // THE PROGRAM'S OWN TABLES: read again at every load, as a 386 reads them, even for the selector
        // the register holds -- the program may have rewritten its entry.
        if (cpu16_gpm_sreg(c, s, (uint16_t)sel) < 0) { j->st.sreg_declined++; return 2; }
        c->trap_skip = 0;                // SS's: TF is clear in translated code, and the interpreter's next
                                         // instruction is not the one after this load
    } else {
        int to = cpu16_pm_sreg_to(c, s, (uint16_t)sel);
        if (to < 0) { j->st.sreg_declined++; return 2; }
        c->sreg[s] = (uint16_t)to;
    }
    // dispatch-ok: what else the instruction writes, four shapes jit16_x86.c's pm_sreg() names.
    switch (after) {
    case JIT_SREG_SP16: c->r[R_SP].w = (uint16_t)val; break;
    case JIT_SREG_SP32: c->r[R_SP].e = val; break;
    case JIT_SREG_R16: c->r[r].w = (uint16_t)val; break;
    case JIT_SREG_R32: c->r[r].e = val; break;
    }
    j->st.sreg++;
    // The others' are true: a block runs with c->jseg synced. A load from the program's own tables made
    // its own (jit16_gpm_hit(), jit16_gpm_put()); the null selector's is made here.
    if (!c->gpm || !(sel & 0xFFFC)) jseg_fill(c, s);
    if (c->gpm) {
        if (c->desc_gen != gen) { c->ip = next; return 1; }   // a descriptor this block assumed went
        // A 32-bit block's DS and SS are compiled in: one that now holds another segment goes on in the
        // block made for it, through the jump cache (WIN386 switches DS between its flat one and a VM's).
        if ((how & JIT_SREG_BLOCK32) && (s == S_DS || s == S_SS) && !cpu16_same_hidden(&was_d, &c->rm[s])) {
            c->ip = next;
            return 3;
        }
    } else if ((how & JIT_SREG_BLOCK32) && (s == S_DS || s == S_SS) && c->sreg[s] != was) {
        c->ip = next;                    // a 32-bit block's DS or SS base is compiled in
        return 1;
    }
    return 0;
}

uint32_t jit16_movs(struct cpu16 *c, uint32_t next, uint32_t how, uint64_t done) {
    struct jit16 *j = c->jit;
    uint64_t dropped = j->st.invalidated + j->st.flushes;
    int some = !((how >> 3) & 1) || ((how >> 2) & 1 ? c->r[R_CX].e : c->r[R_CX].w);   // a REP with CX 0 copies nothing
    uint64_t at = c->steps + done;
    if (!cpu16_movs(c, how & 3, (how >> 2) & 1, (how >> 3) & 1, (int)(how >> 4) & 7))
        return jit16_callout(c, next, (how & 3) ? 0xA5 : 0xA4, done);
    c->steps += done;
    j->st.run_insns += done;
    j->st.movs += some;
    c->ip = next;
    // It copied over translated code, or its repetitions leave the rest of the block no room (past_fit()).
    if (j->st.invalidated + j->st.flushes != dropped || (c->flags & F_TF) || past_fit(c, at)) {
        j->st.callout_exit++;
        return 1;
    }
    return 0;
}

void jit16_real_limits(struct cpu16 *c) {
    struct jit16 *j = c->jit;
    int same = 1;
    for (int s = 0; s < CPU16_SREGS; s++) same &= j->rlim[s] == c->rm[s].limit;
    if (same) return;
    jit16_flush(c);
    for (int s = 0; s < CPU16_SREGS; s++) j->rlim[s] = c->rm[s].limit;
}

int jit16_run(struct cpu16 *c, uint64_t until) {
    struct jit16 *j = c->jit;
    int ran = 0;
    // Not the DPMI host's own stubs, whose BOPs (C4 C4 nn) call the host; not while real mode's or the
    // program's own protected mode's single-step trap is armed: the interpreter traps after each
    // instruction (cpu16.c run()).
    if (j->off || c->fault || c->exited || (!c->real && c->bop_cs && c->sreg[S_CS] == c->bop_cs) ||
        ((c->real || c->gpm) && (c->flags & F_TF)))
        return 0;
    // BACK TO THE RUN LOOP AT EVERY TICK (CPU16_TICK_STEPS instructions), however many blocks are
    // left to run: the tick is what plays a wave buffer to its end and marks it done, and a game
    // polling for that in a loop that calls nothing -- Lighthouse after New Game, clicked early, or
    // after Esc -- waited for ever inside translated code that never let it come.
    // ONE COMPARE A BLOCK: a fault, an exit or a CS of another size cannot arise between blocks
    // without the block that caused it leaving early, which ends this loop already.
    uint64_t stop = (c->steps | (CPU16_TICK_STEPS - 1)) + 1;
    if (until && until < stop) stop = until;
    c->jit_stop = stop;                  // where translated code stops (jit16_x86.c's branch(), exit_r9())
    struct jblock *from = 0;             // the block that just left through a direct exit...
    unsigned from_i = 0xFF;              // ...and which: linked to the next block run
    int full = 0;                        // a block did not fit in the budget: the interpreter runs to its end
    while (c->steps < stop) {
        struct jblock *b = jc_get(c, j, c->ip);
        if (!b) {
            // The DPMI host's stubs, which a far transfer or INT n taken in a block may reach: never translated.
            if (!c->real && c->bop_cs && c->sreg[S_CS] == c->bop_cs) break;
            uint32_t avail;
            const uint8_t *host = cpu16_code_at(c, c->ip, &avail);
            if (!host) break;
            int b16 = !c->cs32;
            struct jkey k = { host, c->ip, c->sreg[S_CS], b16 ? 0 : c->sreg[S_DS], b16 ? 0 : c->sreg[S_SS], jit_mode(c),
                              (uint8_t)(b16 && ss_big(c)) };
            struct jent *e = tab_find(j, &k, 1);
            if (!e) break;
            b = e->b;
            if (!b) {
                if (e->refused || e->drops >= JIT_GIVE_UP || ++e->count < j->threshold) break;
                if (j->top + JIT_CODE_MAX > JIT_ARENA) {
                    jit16_flush(c);          // the entry went with the table, and `from` with the blocks
                    from = 0;
                    e = tab_find(j, &k, 1);
                    if (!e) break;
                }
                b = translate(c, j, host, avail);
                if (j->off) break;           // the flush took `e` too
                if (!b) { e->refused = 1; j->st.refused++; break; }
                e->b = b;
            }
            if (!guard_ok(c, b)) {
                // A descriptor changed under it: translated again once the start is hot again.
                j->st.guard_miss++;
                block_drop(c, j, b);
                break;
            }
            j->jc[jc_slot_of(c, b)] = b;
        }
        if (j->unlink) {
            uint64_t flushes = j->st.flushes;
            if (unlink_dropped(c, j) < 0 || j->st.flushes != flushes) break;   // `b` went with a flush
        }
        if (from && from_i < from->nexit && link(c, j, from, from_i, b) < 0) break;
        if (b->b16) jseg_sync(c);
        c->jit_early = 0;
        c->jit_from = 0;
        c->jit_exit = 0xFF;
        flags_in(c);
        uint32_t n = b->fn(c);
        flags_out(c);
        c->steps += n;
        j->st.runs++;
        j->st.run_insns += n;
        ran = 1;
        if (until && c->cut) break;      // an interrupt to take: a budgeted run's (cpu16_run)
        if (c->jit_early == JIT_EARLY_FULL && c->steps < stop) {
            // Too few instructions left for the next block: the interpreter runs them, one at a time,
            // to the end of the run, and only the next jump looks for a block again (no jit_resume).
            full = 1;
            break;
        }
        if (c->jit_early == JIT_EARLY_FULL) break;   // the run ended exactly at a block's end
        if (c->jit_early) {
            // Left before an instruction it could not do: the interpreter does it, then looks again.
            // `b` and every block may be gone: a call-out can flush (cpu16_set_mmio()).
            j->st.exit_slow++;
            c->jit_resume = 1;
            c->jit_probe = 0;            // a far transfer a call-out made set it: not before the interpreter's turn
            break;
        }
        // At the end of the last block the run reached: its stub named it.
        struct jblock *last = c->jit_from ? (struct jblock *)c->jit_from : b;
        j->st.exit_end++;
        if (last->stop >= 0) j->st.run_stop[last->stop]++;
        from = last;
        from_i = c->jit_exit;
    }
    // The interpreter takes the next instruction; whatever comes after it may start a block.
    if (ran && !full) c->jit_resume = 1;
    return ran;
}

// --- wait loops (jit16_internal.h's struct jspin) -------------------------------------------------

uint32_t jit16_spin(struct cpu16 *c, struct jspin *s, uint64_t done) {
    uint64_t now = c->steps + done;
    uint32_t val[JIT_SPIN_OPS];
    for (unsigned i = 0; i < s->nop; i++) {
        const struct jspin_op *o = &s->op[i];
        uint32_t off = (uint32_t)o->disp;
        if (o->base >= 0) off += c->r[o->base].e;
        if (o->index >= 0) off += c->r[o->index].e << o->scale;
        if (o->a16) off &= 0xFFFF;
        const uint8_t *p = cpu16_peek_sreg(c, o->seg, off, o->size);
        // A device's window is no memory: its answer may move with time alone (a status port's).
        if (!p || (c->mmio_on && cpu16_mmio_hit(c, p, o->size) >= 0)) { s->at = 0; return 0; }
        val[i] = 0;
        memcpy(&val[i], p, o->size);
    }
    int same = s->at && now == s->at + s->n && !memcmp(val, s->val, s->nop * sizeof *val);
    memcpy(s->val, val, s->nop * sizeof *val);
    s->at = same ? 0 : now;
    if (!same) return 0;
    if (c->jit) c->jit->st.waits++;
    c->waiting = 1;
    c->cut = 1;
    return 1;
}

// c->jit_lines' bytes: one a line, and one past the last, which a store there reads beside its own
// (jit16_x86.c's check_tail()).
#define LINES_SIZE(c) (((c)->lin_size >> CPU16_JIT_LINE) + 1)

int jit16_init(struct cpu16 *c, unsigned threshold) {
    struct jit16 *j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->threshold = threshold ? threshold : JIT_THRESHOLD;
    void *code = mmap(0, JIT_ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    j->buf = malloc(JIT_CODE_MAX);
    if (code == MAP_FAILED || !j->buf || tab_alloc(j, 4096) < 0) goto fail;
    j->code = code;
    if (c->lin) {
        j->npages = c->lin_size >> 12;
        j->page_blocks = calloc(j->npages, sizeof *j->page_blocks);
        // One byte per 64 of the arena, and a bit per byte: demand-paged like the arena itself.
        void *lines = mmap(0, LINES_SIZE(c), PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        void *smc = mmap(0, c->lin_size >> 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        void *wmap = mmap(0, c->lin_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                          -1, 0);
        if (!j->page_blocks || lines == MAP_FAILED || smc == MAP_FAILED || wmap == MAP_FAILED) {
            if (lines != MAP_FAILED) munmap(lines, LINES_SIZE(c));
            if (smc != MAP_FAILED) munmap(smc, c->lin_size >> 3);
            if (wmap != MAP_FAILED) munmap(wmap, c->lin_size);
            goto fail;
        }
        j->wmap = wmap;
        c->jit_lines = lines;
        c->jit_smc = smc;
        g_lin_cpu = c;
        lin16_on_release = lin_released;
    }
    for (int s = 0; s < CPU16_SREGS; s++) j->rlim[s] = c->rm[s].limit;
    c->jit = j;
    return 0;
fail:
    if (code != MAP_FAILED) munmap(code, JIT_ARENA);
    free(j->buf);
    free(j->tab);
    free(j->page_blocks);
    free(j);
    return -1;
}

void jit16_free(struct cpu16 *c) {
    struct jit16 *j = c->jit;
    if (!j) return;
    jit16_flush(c);
    if (c->jit_lines) munmap(c->jit_lines, LINES_SIZE(c));
    if (c->jit_smc) munmap(c->jit_smc, c->lin_size >> 3);
    if (j->wmap) munmap(j->wmap, c->lin_size);
    if (g_lin_cpu == c) { g_lin_cpu = 0; lin16_on_release = 0; }
    munmap(j->code, JIT_ARENA);
    free(j->buf);
    free(j->tab);
    free(j->seen);
    free(j->page_blocks);
    free(j);
    c->jit = 0;
    c->jit_lines = 0;
    c->jit_smc = 0;
}

const struct jit16_stats *jit16_stats(const struct cpu16 *c) { return c->jit ? &c->jit->st : 0; }
