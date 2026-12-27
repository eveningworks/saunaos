// dosdpmi16.c -- the DPMI host a DOS program finds (docs/design/dos-design.md, stage 4): INT 2Fh
// 1687h's mode switch, then protected mode on w16's descriptor table with INT 31h's 0.9 services,
// the interrupts reflected to real mode, real-mode calls and callbacks, raw switches and exceptions
// -- what DOS/4GW and the other extenders of the 32-bit DOS games ask of Windows or of 386MAX.
//
// What real systems do: NTVDM's DOSX and dosemu2 are DPMI hosts in the same place, beside a DOS the
// host runs; DOSBox has none and lets the extender switch the emulated 386 itself (XMS, raw mode).
// Here the CPU has no GDT, IDT or CR0 to switch: protected mode IS cpu16's table, so the host is the
// only way in (the maintainer's pick, 2026-12-04).
//
// THE MODE SWITCHES ARE NOT NESTED CPU LOOPS. Going to real mode for an interrupt or a 0300h call
// saves the protected-mode context in a FRAME, points the CPU at the real-mode code with a return
// address in the BIOS segment, and lets the ordinary run loop go on -- so the timer, the keyboard and
// the Sound Blaster keep interrupting while a DOS call runs. The BOP at that return address pops the
// frame. Real mode reaching protected mode (a hardware interrupt with a protected-mode handler, a
// callback) is the same in the other direction. Frames nest as deep as the program's calls do.
//
// THE HOST'S ENTRY POINTS ARE BOPS IN BOTH MODES: protected mode reaches the BIOS segment's bytes
// through `host_cs`, the one code selector cpu16 lets run a BOP (cpu16.h's bop_cs). A default
// vector, an exception's default handler and every return address the host hands out live there.
//
// CLIENTS NEST: a client a running one started (gcc's cc1) is pushed over it, as Windows' DOS boxes
// and NTVDM nest them -- its own vectors, handlers, callbacks, memory and frames, the descriptor table
// shared. Its end puts back the table copied at its mode switch, which frees exactly its selectors, and
// the parent's routes. The parent waits in real mode under it (in its EXEC); one program switches once,
// and a RESIDENT client (RTM) still refuses a second: its callbacks serve the programs after it.
// A PARENT'S CALLBACK REACHED WHILE A CHILD RUNS (its mouse handler) RUNS AS THE PARENT: d->dpmi, the
// routes, the host's selector and 0040h become the parent's until the callback returns (dosemu2's
// shape), so d->dpmi is the CURRENT client, not always the top one -- `child` leads up from it.
#include "dos16.h"
#include "dossnap16.h"
#include "jit16.h"
#include "lin16.h"
#include "dpmi16.h"
#include "dosfs16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The stubs, F000:0800 up (bios16.c leaves 0800-9FFF free).
enum {
    STUB_ENTRY = 0x0800,     // real mode: the mode switch (1687h's ES:DI), far-called
    STUB_RM_RET = 0x0804,    // real mode: a reflection or 0300h-0302h returning to protected mode
    STUB_RM_RAW = 0x0808,    // real mode: 0306h's switch to protected mode, jumped to
    STUB_SAVE = 0x080C,      // both: 0305h's save/restore state -- nothing to save: RETF
    STUB_SAVE32 = 0x0810,    // ...a 32-bit client's: RETFD
    STUB_PM_IRQRET = 0x0814, // protected mode: a handler run from real mode returning there
    STUB_PM_CBRET = 0x0818,  // protected mode: a real-mode callback's procedure returning
    STUB_PM_RAW = 0x081C,    // protected mode: 0306h's switch to real mode, jumped to
    STUB_PM_EXCRET = 0x0820, // protected mode: an exception handler's RETF
    STUB_MSDOS = 0x0824,     // protected mode: the "MS-DOS" extension's entry point (2Fh 168Ah), far-called
    STUB_RM_ROUTE = 0x0840,  // real mode: 1Ch, 23h and 24h routed to protected mode, 6 bytes each
    STUB_EXC = 0x0900,       // protected mode: exception k's default handler, 4 bytes each (32)
    STUB_CB = 0x0A00,        // real mode: callback i, 4 bytes each
    STUB_PMVEC = 0x0C00,     // protected mode: vector n's default handler, 4 bytes each
};
#define NCB 32                // callbacks: DPMI 0.9 promises 16
#define RM_STACK_PARAS 0x100  // the host's real-mode stack, 4 KiB: 1687h's SI, in the client's memory
#define PM_STACK 0x4000u      // the locked protected-mode stack for interrupts and callbacks
#define OWNER_HOST 0xFFF0     // a descriptor the host made: 0002h's and its own, never the program's to change

enum { SUB_ENTRY, SUB_RM_RET, SUB_RM_RAW, SUB_PM_IRQRET, SUB_PM_CBRET, SUB_PM_RAW, SUB_PM_EXCRET, SUB_MSDOS, SUB_ROUTE };

// What a frame saved, and what its return does.
enum { K_REFLECT, K_CALLRM, K_RMIRQ, K_ROUTE, K_CALLBACK, K_EXC };

struct ctx {
    uint32_t r[8], eip;
    uint16_t sreg[CPU16_SREGS], flags;
    uint8_t real;
};

struct frame {
    uint8_t kind;
    struct ctx c;                 // the context to go back to
    uint16_t st_sel;              // K_CALLRM: the client's call structure (ES:EDI); K_CALLBACK: its
    uint32_t st_off;              // structure, from 0303h
    uint32_t rm_sp_was;           // K_CALLRM: the real-mode SS:SP it began on (SS << 16 | SP)
    uint32_t cb_lin_was;          // K_CALLBACK: where cb_ss pointed before (a callback inside a callback)
    uint8_t irq;                  // K_REFLECT of a PIC's vector: the interrupted code gets its own flags back
    uint8_t back;                 // K_CALLBACK: 0 its owner was current, else 1 + the depth of the one that was
};

struct vec { uint16_t sel; uint32_t off; };

struct dos16_dpmi {
    uint8_t bits32;
    uint16_t psp, env_seg;        // the client's PSP, and its environment's segment before it became a selector
    uint16_t psp_sel;             // ...and the PSP's selector, which 21h's 51h and 62h answer in protected mode
    uint16_t host_cs;             // the BIOS segment as protected-mode code: its BOPs are the host's
    uint16_t rm_stack;            // the host's real-mode stack: a segment of RM_STACK_PARAS
    uint16_t pm_stack;            // the locked stack's selector; its bytes
    uint8_t *pm_stack_mem;
    uint16_t cb_ss;               // a callback's DS: the real-mode stack as a selector, re-pointed each time
    struct vec pmvec[256];        // sel 0: the host's default (reflect to real mode)
    struct vec exc[32];           // sel 0: the default (end the program)
    struct { uint8_t used; struct vec proc, st; } cb[NCB];
    uint32_t route_old[3];        // 1Ch, 23h, 24h's real-mode vectors before a protected-mode hook routed them
    uint8_t resident;             // it ended with 31h: kept until its PSP's block is freed
    struct frame *fr;
    unsigned nfr, capfr;
    uint32_t *blocks;             // 0501h's handles, freed at the client's end
    unsigned nblocks, capblocks;
    struct { uint16_t seg, sel; } *segsel;   // 0002h's selectors, one a segment
    unsigned nsegsel, capsegsel;
    struct { uint16_t seg, sel, n; } *dosmem;   // 0100h's blocks and their selectors
    unsigned ndosmem, capdosmem;
    char exc_why[96];             // the fault an exception handler was given, for its default's report
    struct cpu16_desc bda;        // selector 0040h's: cpu16's gdt40 while this client runs
    struct dos16_dpmi *parent;    // the client that started this one, waiting under it; 0 the first
    struct dos16_dpmi *child;     // the one it started, above it; 0 the top
    struct cpu16_desc *table_was; // a nested client's: the descriptor table at its mode switch
};

static const uint8_t ROUTED[3] = { 0x1C, 0x23, 0x24 };

static uint32_t pair(uint16_t hi, uint16_t lo) { return (uint32_t)hi << 16 | lo; }
static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }

static int grow(void **p, unsigned *cap, unsigned need, size_t each) {
    if (need <= *cap) return 0;
    unsigned n = *cap ? *cap * 2 : 16;
    while (n < need) n *= 2;
    void *q = realloc(*p, n * each);
    if (!q) return -1;
    *p = q;
    *cap = n;
    return 0;
}

// --- contexts and the mode ------------------------------------------------------------------

static void ctx_save(const struct cpu16 *c, struct ctx *x) {
    for (int i = 0; i < 8; i++) x->r[i] = c->r[i].e;
    x->eip = c->ip;
    for (int s = 0; s < CPU16_SREGS; s++) x->sreg[s] = c->sreg[s];
    x->flags = c->flags;
    x->real = c->real;
}

static void set_mode(struct cpu16 *c, int real) {
    if (c->real != real) cpu16_set_real(c, real);
    else for (int s = 0; s < CPU16_SREGS; s++) c->segc[s] = 0;
    c->fetch_sel = 0;                                  // CS's window, and its D bit, found again
    c->jit_probe = 1;
}

static void ctx_load(struct cpu16 *c, const struct ctx *x) {
    set_mode(c, x->real);
    for (int i = 0; i < 8; i++) c->r[i].e = x->r[i];
    c->ip = x->eip;
    for (int s = 0; s < CPU16_SREGS; s++) c->sreg[s] = x->sreg[s];
    c->flags = x->flags;
}

static struct frame *push_frame(struct dos16 *d, int kind) {
    struct dos16_dpmi *p = d->dpmi;
    if (grow((void **)&p->fr, &p->capfr, p->nfr + 1, sizeof *p->fr) < 0) {
        cpu16_set_fault(&d->cpu, FAULT_API, "DPMI: no memory for a mode switch");
        return 0;
    }
    struct frame *f = &p->fr[p->nfr++];
    memset(f, 0, sizeof *f);
    f->kind = (uint8_t)kind;
    ctx_save(&d->cpu, &f->c);
    return f;
}

// The descriptor of `sel` in the table whatever mode the CPU is in, and the host bytes at sel:off.
static uint8_t *pm_ptr(struct dos16 *d, uint16_t sel, uint32_t off, uint32_t len) {
    struct cpu16 *c = &d->cpu;
    unsigned i = cpu16_index(sel);
    if (i == 0 || i >= CPU16_MAX_DESC || (sel & 7) != 7) return 0;
    const struct cpu16_desc *x = &c->desc[i];
    if (x->kind != D_DATA && x->kind != D_CODE) return 0;
    if (!len || !cpu16_fits(x, off, len)) return 0;
    if (x->flags & CPU16_DF_LIN) return cpu16_linear_ptr(c, x->lin + off, len);
    return x->base ? x->base + off : 0;
}

// --- selectors ------------------------------------------------------------------------------

static uint16_t new_sel(struct dos16 *d, uint8_t kind, uint32_t lin, uint32_t limit, int big, uint16_t owner) {
    struct cpu16 *c = &d->cpu;
    uint16_t sel = cpu16_alloc(c, kind, 0, limit, owner);
    if (!sel) return 0;
    struct cpu16_desc *x = &c->desc[cpu16_index(sel)];
    x->flags = (uint8_t)(CPU16_DF_LIN | (big ? CPU16_DF_BIG : 0));
    x->lin = lin;
    x->base = 0;
    cpu16_desc_changed(c);
    return sel;
}

static void free_sel(struct dos16 *d, uint16_t sel) {
    unsigned i = cpu16_index(sel);
    if (i && i < CPU16_MAX_DESC) {
        memset(&d->cpu.desc[i], 0, sizeof d->cpu.desc[i]);
        cpu16_desc_changed(&d->cpu);
    }
}

// 0002h: one selector a segment, the same one every time it is asked for.
static uint16_t seg_sel(struct dos16 *d, uint16_t seg) {
    struct dos16_dpmi *p = d->dpmi;
    for (unsigned i = 0; i < p->nsegsel; i++)
        if (p->segsel[i].seg == seg) return p->segsel[i].sel;
    if (grow((void **)&p->segsel, &p->capsegsel, p->nsegsel + 1, sizeof *p->segsel) < 0) return 0;
    uint16_t sel = new_sel(d, D_DATA, (uint32_t)seg << 4, 0xFFFF, 0, OWNER_HOST);
    if (sel) p->segsel[p->nsegsel++] = (typeof(*p->segsel)){ seg, sel };
    return sel;
}

// --- frames on the program's stacks ---------------------------------------------------------

// An interrupt's frame pushed on SS:(E)SP -- FLAGS, CS, (E)IP, 32 bits each for a 32-bit client --
// and control at `to`, IF and TF cleared, as the 386 delivers one.
static void pm_deliver(struct dos16 *d, struct vec to, uint16_t ret_cs, uint32_t ret_ip) {
    struct cpu16 *c = &d->cpu;
    if (d->dpmi->bits32) {
        cpu16_push32(c, c->flags);
        cpu16_push32(c, ret_cs);
        cpu16_push32(c, ret_ip);
    } else {
        cpu16_push(c, c->flags);
        cpu16_push(c, ret_cs);
        cpu16_push(c, (uint16_t)ret_ip);
    }
    if (c->fault) return;
    c->flags &= (uint16_t)~(F_IF | F_TF);
    c->sreg[S_CS] = to.sel;
    c->ip = to.off;
    c->jit_probe = 1;
}

// The IRET of an interrupt frame on the stack: CS:(E)IP back, and FLAGS -- the arithmetic ones as the
// service left them (`keep`), the rest as pushed.
static void pm_iret(struct dos16 *d, uint16_t keep) {
    struct cpu16 *c = &d->cpu;
    uint32_t ip, cs, fl;
    if (d->dpmi->bits32) { ip = cpu16_pop32(c); cs = cpu16_pop32(c); fl = cpu16_pop32(c); }
    else { ip = cpu16_pop(c); cs = cpu16_pop(c); fl = cpu16_pop(c); }
    if (c->fault) return;
    c->flags = (uint16_t)((((uint16_t)fl & ~keep) | (c->flags & keep) | 0x0002) & 0x0FD7);
    c->sreg[S_CS] = (uint16_t)cs;
    c->ip = ip;
    c->jit_probe = 1;
}

#define ARITH (F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF)

// The real-mode stack a switch down uses: below the most recent real-mode context a frame holds (a
// callback or interrupt that came up from there), else the host's own.
static void rm_stack(struct dos16 *d, uint16_t *ss, uint16_t *sp) {
    struct dos16_dpmi *p = d->dpmi;
    for (unsigned i = p->nfr; i-- > 0;) {
        if (p->fr[i].c.real) {
            *ss = p->fr[i].c.sreg[S_SS];
            *sp = (uint16_t)p->fr[i].c.r[R_SP];
            return;
        }
    }
    *ss = p->rm_stack;
    *sp = RM_STACK_PARAS * 16 - 2;
}

// The locked protected-mode stack a switch up uses: below where it stands if it is in use.
static uint32_t pm_stack_top(struct dos16 *d) {
    struct dos16_dpmi *p = d->dpmi;
    struct cpu16 *c = &d->cpu;
    if (!c->real && c->sreg[S_SS] == p->pm_stack) return c->r[R_SP].e;
    for (unsigned i = p->nfr; i-- > 0;)
        if (!p->fr[i].c.real && p->fr[i].c.sreg[S_SS] == p->pm_stack) return p->fr[i].c.r[R_SP];
    return PM_STACK - 16;
}

// Down to real mode at `cs:ip` on the stack `rm_stack()` gives, the segment registers the host's.
static void to_real(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t ss, sp;
    rm_stack(d, &ss, &sp);
    set_mode(c, 1);
    c->sreg[S_SS] = ss;
    c->r[R_SP].e = sp;
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = ss;
}

// Real mode's INT n made from the host: FLAGS and the return stub pushed, CS:IP from the vector -- for
// a vector routed up to protected mode, the handler it had before, or the route would loop.
static void rm_int(struct dos16 *d, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    cpu16_push(c, (uint16_t)(c->flags | 0x0002));
    cpu16_push(c, DOS16_BIOS_SEG);
    cpu16_push(c, STUB_RM_RET);
    c->flags &= (uint16_t)~(F_IF | F_TF);
    c->ip = rd16(d, n * 4u);
    c->sreg[S_CS] = rd16(d, n * 4u + 2);
    for (unsigned k = 0; k < 3; k++) {
        if (ROUTED[k] == n && d->dpmi->route_old[k]) {
            c->ip = (uint16_t)d->dpmi->route_old[k];
            c->sreg[S_CS] = (uint16_t)(d->dpmi->route_old[k] >> 16);
        }
    }
    if (!c->ip && !c->sreg[S_CS]) {
        char why[64];
        snprintf(why, sizeof why, "INT %02Xh has no handler: its vector is 0000:0000", n);
        cpu16_set_fault(c, FAULT_INT, why);
    }
}

// --- the client's start and end ---------------------------------------------------------------

static void free_all(struct dos16 *d) {
    struct dos16_dpmi *p = d->dpmi;
    if (!p) return;
    for (unsigned i = 0; i < p->nblocks; i++) {
        uint8_t *b = cpu16_linear_ptr(&d->cpu, p->blocks[i], 1);
        if (b && lin16_size_of(b)) {
            dos16_ext_held(d, DOS16_EXT_DPMI, -(int64_t)lin16_size_of(b));
            lin16_free(b);
        }
    }
    if (!p->parent) d->ext_held[DOS16_EXT_DPMI] = 0;   // the program's blocks: the host's stack is not one
    if (p->pm_stack_mem) lin16_free(p->pm_stack_mem);
    free(p->fr);
    free(p->blocks);
    free(p->segsel);
    free(p->dosmem);
    free(p->table_was);
    if (d->cpu.gdt40 == &p->bda) d->cpu.gdt40 = 0;
    d->cpu.freed_null = 0;
    d->cpu.code_writes = 0;
    d->dpmi = p->parent;
    if (p->parent) p->parent->child = 0;
    free(p);
}

void dosdpmi16_free(struct dos16 *d) {
    while (d->dpmi && d->dpmi->child) d->dpmi = d->dpmi->child;   // from the top, even inside a callback
    while (d->dpmi) free_all(d);
    d->cpu.bop_cs = 0;
}

int dosdpmi16_nested(const struct dos16 *d) { return d->dpmi && d->dpmi->parent; }

// Callback i held by any client of the chain: a slot is one client's, so a callback has one owner.
static int cb_held(const struct dos16_dpmi *p, unsigned i) {
    while (p->child) p = p->child;
    for (; p; p = p->parent)
        if (p->cb[i].used) return 1;
    return 0;
}

static void routes_set(struct dos16 *d, const struct dos16_dpmi *p, int on);

// A client's place in the chain: 0 the first.
static unsigned depth(const struct dos16_dpmi *p) {
    unsigned n = 0;
    while (p->parent) p = p->parent, n++;
    return n;
}

// The client `n` deep in the chain `p` is one of.
static struct dos16_dpmi *at_depth(struct dos16_dpmi *p, unsigned n) {
    while (p->parent) p = p->parent;
    while (n-- && p->child) p = p->child;
    return p;
}

// A client inside the callback of one under it ends (Ctrl-C in its DOS call): refused, as unwinding
// the owner's frames under a program that is gone has nothing to return to.
static int ending_inside_callback(struct dos16 *d, uint16_t psp) {
    for (struct dos16_dpmi *q = d->dpmi ? d->dpmi->child : 0; q; q = q->child)
        if (q->psp == psp) {
            cpu16_set_fault(&d->cpu, FAULT_API, "DPMI: a program ended inside a callback of the one under it");
            return 1;
        }
    return 0;
}

// Client `to` current in the running one's place -- its routes in the vectors, its host selector and
// 0040h the CPU's -- for a callback of a client waiting under it, and back at the callback's return.
static void switch_client(struct dos16 *d, struct dos16_dpmi *to) {
    struct cpu16 *c = &d->cpu;
    routes_set(d, d->dpmi, 0);
    routes_set(d, to, 1);
    d->dpmi = to;
    c->bop_cs = to->host_cs;
    c->gdt40 = &to->bda;
    cpu16_desc_changed(c);
}

// A client's routes in real mode's vectors (on), or the vectors they replaced: a nested client starts
// on the ones its parent found, and its parent's go back at its end.
static void routes_set(struct dos16 *d, const struct dos16_dpmi *p, int on) {
    for (unsigned k = 0; k < 3; k++) {
        if (!p->route_old[k]) continue;
        uint32_t v = on ? pair(DOS16_BIOS_SEG, (uint16_t)(STUB_RM_ROUTE + k * 6)) : p->route_old[k];
        wr16(d, ROUTED[k] * 4u, (uint16_t)v);
        wr16(d, ROUTED[k] * 4u + 2, (uint16_t)(v >> 16));
    }
}

// A client that stays resident (Borland's RTM, which serves the programs after it through INT 2Fh
// and switches itself up with 0306h's raw switch) keeps its selectors, memory and vectors -- what
// HDPMI and Windows' DOS boxes keep; only the calls it was in the middle of are abandoned.
void dosdpmi16_resident(struct dos16 *d, uint16_t psp) {
    struct dos16_dpmi *p = d->dpmi;
    if (ending_inside_callback(d, psp)) return;
    if (!p || p->psp != psp) return;
    if (p->parent) {                                    // nested: its parent's machine back, as at any end
        dosdpmi16_ended(d, psp);
        return;
    }
    p->resident = 1;
    p->nfr = 0;
    set_mode(&d->cpu, 1);
}

void dosdpmi16_freed(struct dos16 *d, uint16_t seg) {
    struct dos16_dpmi *p = d->dpmi;
    if (p && p->resident && seg == p->psp && d->cpu.real) dosdpmi16_ended(d, seg);
}

void dosdpmi16_ended(struct dos16 *d, uint16_t psp) {
    struct dos16_dpmi *p = d->dpmi;
    if (ending_inside_callback(d, psp)) return;
    if (!p || p->psp != psp) return;
    struct cpu16 *c = &d->cpu;
    if (psp >= DOS16_FIRST_MCB && psp < DOS16_MEM_TOP) wr16(d, psp * 16u + 0x2C, p->env_seg);
    routes_set(d, p, 0);
    struct dos16_dpmi *parent = p->parent;
    if (parent) memcpy(c->desc, p->table_was, CPU16_MAX_DESC * sizeof *c->desc);
    else memset(c->desc, 0, CPU16_MAX_DESC * sizeof *c->desc);   // every selector was the client's or its host's
    free_all(d);
    cpu16_desc_changed(c);
    if (parent) {                                       // the parent's machine, as its mode switch set it
        routes_set(d, parent, 1);
        c->bop_cs = parent->host_cs;
        c->gdt40 = &parent->bda;
        c->freed_null = c->code_writes = 1;
    } else {
        c->bop_cs = 0;
        c->intr = 0;
        c->intr_delivers = 0;
    }
    set_mode(c, 1);
    if (c->jit) jit16_flush(c);
}

// The mode switch (1687h's entry, far-called from real mode): AX bit 0 a 32-bit client, ES the
// host's data. Back in protected mode at the caller with CS, DS and SS as selectors of the same
// memory, ES the PSP's, and the PSP's environment a selector.
static int mode_switch(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t ip = cpu16_pop(c), cs = cpu16_pop(c);
    if (c->fault) return -1;
    struct dos16_dpmi *parent = d->dpmi, *p = 0;
    struct cpu16_desc *was = 0;
    // A second switch by the client's own program fails; one by a program it started nests.
    if (parent && !parent->resident && !parent->child && parent->psp != d->psp && (was = malloc(CPU16_MAX_DESC * sizeof *was)))
        memcpy(was, c->desc, CPU16_MAX_DESC * sizeof *was);
    if ((!parent || was) && !(p = calloc(1, sizeof *p))) free(was);
    if (!p) {
        c->flags |= F_CF;
        c->sreg[S_CS] = cs;
        c->ip = ip;
        return 0;
    }
    p->parent = parent;
    p->table_was = was;
    if (parent) parent->child = p;
    if (parent) routes_set(d, parent, 0);
    d->dpmi = p;
    p->bda = (struct cpu16_desc){ .kind = D_DATA, .flags = CPU16_DF_LIN, .lin = 0x400, .limit = 0xFFFF,
                                  .owner = OWNER_HOST };
    c->gdt40 = &p->bda;
    c->freed_null = 1;
    c->code_writes = 1;   // DOSBox's rule for its clients (cpu16.h)
    cpu16_desc_changed(c);
    p->bits32 = c->r[R_AX].w & 1;
    p->psp = d->psp;
    p->rm_stack = c->sreg[S_ES];
    p->pm_stack_mem = lin16_alloc(PM_STACK, 16);
    p->host_cs = new_sel(d, D_CODE, DOS16_BIOS_SEG * 16u, 0xFFFF, 0, OWNER_HOST);
    p->pm_stack = p->pm_stack_mem
                      ? new_sel(d, D_DATA, c->lin_origin + (uint32_t)(p->pm_stack_mem - c->lin), PM_STACK - 1,
                                p->bits32, OWNER_HOST)
                      : 0;
    p->cb_ss = new_sel(d, D_DATA, 0, 0xFFFF, 0, OWNER_HOST);
    uint16_t env = rd16(d, p->psp * 16u + 0x2C);
    p->env_seg = env;
    uint16_t sel_cs = new_sel(d, D_CODE, (uint32_t)cs << 4, 0xFFFF, 0, CPU16_OWNER_ALLOC);
    uint16_t sel_ds = new_sel(d, D_DATA, (uint32_t)c->sreg[S_DS] << 4, 0xFFFF, 0, CPU16_OWNER_ALLOC);
    uint16_t sel_ss = c->sreg[S_SS] == c->sreg[S_DS] ? sel_ds
                                                      : new_sel(d, D_DATA, (uint32_t)c->sreg[S_SS] << 4, 0xFFFF, 0,
                                                                CPU16_OWNER_ALLOC);
    uint16_t sel_psp = new_sel(d, D_DATA, (uint32_t)p->psp << 4, 0xFF, 0, CPU16_OWNER_ALLOC);
    uint16_t env_paras = env ? rd16(d, (env - 1u) * 16u + 3) : 0;
    uint16_t sel_env = env ? new_sel(d, D_DATA, (uint32_t)env << 4, env_paras ? env_paras * 16u - 1 : 0xFFFF, 0,
                                     CPU16_OWNER_ALLOC)
                           : 0;
    if (!p->host_cs || !p->pm_stack || !p->cb_ss || !sel_cs || !sel_ds || !sel_ss || !sel_psp || (env && !sel_env)) {
        dosdpmi16_ended(d, p->psp);
        c->flags |= F_CF;
        c->sreg[S_CS] = cs;
        c->ip = ip;
        return 0;
    }
    if (env) wr16(d, p->psp * 16u + 0x2C, sel_env);
    p->psp_sel = sel_psp;
    c->bop_cs = p->host_cs;
    set_mode(c, 0);
    c->sreg[S_CS] = sel_cs;
    c->ip = ip;
    c->sreg[S_DS] = sel_ds;
    c->sreg[S_SS] = sel_ss;
    c->sreg[S_ES] = sel_psp;
    c->sreg[S_FS] = c->sreg[S_GS] = 0;
    c->r[R_SP].e &= 0xFFFF;
    c->flags &= (uint16_t)~F_CF;
    c->intr = dosdpmi16_int;
    c->intr_delivers = 1;            // pm_deliver() alone: translated code takes INT n
    if (!c->jit && !d->no_jit) jit16_init(c, d->jit_threshold);   // the interpreter alone if not
    return 0;
}

// INT 2Fh in real mode: 1687h, the host's presence; 1680h, the time slice given back; MSCDEX's 15xxh.
int dosdpmi16_int2f(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t ax = c->r[R_AX].w;
    if (ax >> 8 == 0x15) return cdrom16_int2f(d);       // MSCDEX's family
    if (ax == 0x1687 && !d->no_dpmi && !c->vm) {          // none under a program's own V86 monitor
        c->r[R_AX].w = 0;
        c->r[R_BX].w = 1;                                 // 32-bit programs
        c->r[R_CX].w = (uint16_t)((c->r[R_CX].w & 0xFF00) | (c->cpu386 ? 3 : 4));   // the Processor
        c->r[R_DX].w = 0x005A;                            // 0.90
        c->r[R_SI].w = RM_STACK_PARAS;
        c->sreg[S_ES] = DOS16_BIOS_SEG;
        c->r[R_DI].w = STUB_ENTRY;
        return 0;
    }
    if (ax == 0x1680) { c->r[R_AX].w &= 0xFF00; return 0; }
    // Windows' start-up broadcast in our EMM386's V86 mode: the way out of it, as EMM386 answers.
    if (ax == 0x1605) dos16_emm_win_start(d);
    mouse16_int2f(d);
    if (ax == 0x1607 && c->r[R_BX].w == 0x0015 && dos16_dosmgr_callout(d) == 0) return 0;
    return xms16_int2f(d);
}

// --- protected mode's interrupts ---------------------------------------------------------------

static struct vec default_vec(const struct dos16_dpmi *p, uint8_t n) {
    return (struct vec){ p->host_cs, STUB_PMVEC + n * 4u };
}

// INT n in protected mode (cpu16's intr): the program's handler for n, or the host's default -- reached
// through its stub with the frame pushed, as a handler chaining to it would.
int dosdpmi16_int(struct cpu16 *c, uint8_t n) {
    struct dos16 *d = c->user;
    struct dos16_dpmi *p = d->dpmi;
    if (!p) return -1;
    pm_deliver(d, p->pmvec[n].sel ? p->pmvec[n] : default_vec(p, n), c->sreg[S_CS], c->ip);
    return c->fault ? -1 : 0;
}

// A hardware interrupt, as the PIC hands vector n to the CPU (IF set): in protected mode as INT n is;
// in real mode, the protected-mode handler if the program has one -- run on the locked stack, back to
// real mode after -- else the vector table's.
void dosdpmi16_irq(struct dos16 *d, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    if (c->gpm) { cpu16_irq_gpm(c, n); return; }   // the program's own protected mode: its IDT
    if (!p) { cpu16_irq_real(c, n); return; }
    if (!c->real) { dosdpmi16_int(c, n); return; }
    if (!p->pmvec[n].sel) { cpu16_irq_real(c, n); return; }
    if (!push_frame(d, K_RMIRQ)) return;
    uint32_t top = pm_stack_top(d);
    set_mode(c, 0);
    c->sreg[S_SS] = p->pm_stack;
    c->r[R_SP].e = top;
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = 0;
    pm_deliver(d, p->pmvec[n], p->host_cs, STUB_PM_IRQRET);
}

static int pm_int21(struct dos16 *d);

// INT 33h's calls that carry no segment -- the position, the buttons, the counters, the ranges, show
// and hide -- answered in protected mode by the driver itself, as DOS is (pm_int21()), while nothing
// has hooked real mode's vector: a game polling the mouse every frame (Tyrian, ~300 times an emulated
// millisecond) would otherwise switch modes down and back each time. A call with a pointer (a handler,
// a cursor shape, saved state) still goes down.
static int pm_mouse(struct dos16 *d) {
    static const uint8_t plain[0x27] = {
        [0x01] = 1, [0x02] = 1, [0x03] = 1, [0x04] = 1, [0x05] = 1, [0x06] = 1, [0x07] = 1, [0x08] = 1,
        [0x0B] = 1, [0x0F] = 1, [0x1A] = 1, [0x1B] = 1, [0x1D] = 1, [0x1E] = 1, [0x24] = 1, [0x26] = 1,
    };
    uint16_t fn = d->cpu.r[R_AX].w;
    if (fn >= sizeof plain || !plain[fn] || !bios16_vector_default(d, 0x33)) return 0;
    mouse16_int33(d);
    return 1;
}

// INT 10h's calls that take a buffer at ES:DX or ES:BP -- the palette's (10h: Jazz Jackrabbit's 1012h)
// and a string written (13h) -- answered in protected mode while nothing has hooked real mode's vector,
// as DOSX translated them: reflected down, ES would be real mode's stack segment and the BIOS would read
// and write there. A 16-bit client's alone: a 32-bit one's offsets do not fit the BIOS's 16-bit ones.
static int pm_video(struct dos16 *d) {
    uint8_t ah = (uint8_t)(d->cpu.r[R_AX].w >> 8);
    if ((ah != 0x10 && ah != 0x13) || d->dpmi->bits32 || !bios16_vector_default(d, 0x10)) return 0;
    uint16_t cf = d->cpu.flags & F_CF;                 // the service's word to its guest half, not the client's
    bios16_int(d, 0x10);
    d->cpu.flags = (uint16_t)((d->cpu.flags & ~F_CF) | cf);
    return 1;
}

// The host's default for vector n, its frame on the stack: INT 31h answered here, 2Fh's 1686h too,
// INT 21h's, INT 33h's plain and INT 10h's buffer calls in protected mode, anything else reflected to
// real mode's vector n.
static int pm_default(struct dos16 *d, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    if (n == 0x33 && pm_mouse(d)) {
        if (!c->fault) pm_iret(d, ARITH);
        return c->fault ? -1 : 0;
    }
    if (n == 0x10 && pm_video(d)) {
        if (!c->fault) pm_iret(d, ARITH);
        return c->fault ? -1 : 0;
    }
    if (n == 0x31) {
        int r = dosdpmi16_int31(d);
        if (r <= 0 && !c->fault && d->dpmi) pm_iret(d, ARITH);   // 1: the call switched modes, its return irets
        return r < 0 ? -1 : 0;
    }
    if (n == 0x2F && c->r[R_AX].w == 0x1686) {          // in protected mode? yes
        c->r[R_AX].w = 0;
        pm_iret(d, ARITH);
        return 0;
    }
    if (n == 0x2F && c->r[R_AX].w == 0x168A && !d->dpmi->bits32) {   // a vendor's extensions
        const uint8_t *name = pm_ptr(d, c->sreg[S_DS], c->r[R_SI].w, 7);
        if (name && !memcmp(name, "MS-DOS", 7)) {
            c->r[R_AX].w &= 0xFF00;
            c->sreg[S_ES] = d->dpmi->host_cs;
            c->r[R_DI].w = STUB_MSDOS;
        }
        pm_iret(d, ARITH);
        return 0;
    }
    if (n == 0x21 && !d->dpmi->bits32) {
        int r = pm_int21(d);
        if (r < 0) return -1;
        if (r == 0) {
            if (!c->fault) pm_iret(d, ARITH);              // a wait (FAULT_HALT) runs the stub again instead
            return 0;
        }
    }
    // THE PIC'S VECTORS ARE TAKEN FOR HARDWARE INTERRUPTS BY NUMBER: no DOS or BIOS service answers
    // there. Telling a software INT 70h by where its frame lies was weighed and dropped: a handler that
    // IRETs without chaining leaves such a mark stale, and a later INT n from the same stack depth
    // would lose its answer -- the commoner case by far.
    struct frame *f = push_frame(d, K_REFLECT);
    if (!f) return -1;
    f->irq = (n >= 0x08 && n <= 0x0F) || (n >= 0x70 && n <= 0x77);
    to_real(d);
    rm_int(d, n);
    return 0;
}

// An exception: the program's handler for it on the locked stack, with DPMI 0.9's frame -- a return to
// the host, the error code, then CS:(E)IP, (E)FLAGS and SS:(E)SP where it happened. 0 when delivered;
// -1 when the program has none, which ends it as the fault always did.
int dosdpmi16_exception(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    if (!p || c->real || c->fault_cs == p->host_cs) return -1;   // the host's own stubs' faults end it
    int k;
    switch (c->fault) {
    case FAULT_DE: k = 0; break;
    case FAULT_UD: k = 6; break;
    case FAULT_NP: k = 11; break;
    case FAULT_SS: k = 12; break;
    case FAULT_GP: case FAULT_HLT: k = 13; break;
    default: return -1;
    }
    if (!p->exc[k].sel) return -1;
    snprintf(p->exc_why, sizeof p->exc_why, "%s", c->fault_why);
    uint16_t cs = c->fault_cs, ss = c->sreg[S_SS];
    // #NP, and #SS from a load, are restarted once the handler has brought the segment in: SP as the
    // instruction found it, before a RETF's or a far CALL's pops and pushes (fault_sp is the
    // interpreter's; translated code faults only in 32-bit clients, which keep today's SP).
    cpu16_fault_undo(c);
    int restart = c->fault == FAULT_NP || (c->fault == FAULT_SS && c->fault_err);
    uint32_t ip = c->fault_ip, sp = restart ? c->fault_sp : c->r[R_SP].e, fl = c->flags;
    uint16_t err = c->fault_err;
    c->fault = FAULT_NONE;
    c->fault_why[0] = 0;
    if (!push_frame(d, K_EXC)) return -1;
    uint32_t top = pm_stack_top(d);
    c->sreg[S_SS] = p->pm_stack;
    c->r[R_SP].e = top;
    c->segc[S_SS] = 0;
    if (p->bits32) {
        uint32_t f[8] = { ss, sp, fl, cs, ip, err, p->host_cs, STUB_PM_EXCRET };
        for (int i = 0; i < 8; i++) cpu16_push32(c, f[i]);
    } else {
        uint16_t f[8] = { ss, (uint16_t)sp, (uint16_t)fl, cs, (uint16_t)ip, err, p->host_cs, STUB_PM_EXCRET };
        for (int i = 0; i < 8; i++) cpu16_push(c, f[i]);
    }
    if (c->fault) return -1;
    c->flags &= (uint16_t)~(F_IF | F_TF);
    c->sreg[S_CS] = p->exc[k].sel;
    c->ip = p->exc[k].off;
    c->jit_probe = 1;
    return 0;
}

// --- INT 31h -------------------------------------------------------------------------------

#define DPMI_UNSUPPORTED 0x8001
#define DPMI_DESC_UNAVAIL 0x8011
#define DPMI_DOS_MEM 0x8013     // 0100h-0102h report DOS's own code (8, 9) in AX, as hosts did
#define DPMI_CB_UNAVAIL 0x8015
#define DPMI_INVALID_VALUE 0x8021
#define DPMI_INVALID_SEL 0x8022
#define DPMI_INVALID_ADDR 0x8025
#define DPMI_LINEAR_UNAVAIL 0x8012
#define DPMI_INVALID_HANDLE 0x8023

static int ok(struct cpu16 *c) { c->flags &= (uint16_t)~F_CF; return 0; }
static int fail(struct cpu16 *c, uint16_t code) { c->r[R_AX].w = code; c->flags |= F_CF; return 0; }

static uint32_t reg_edx(struct dos16 *d) { return d->dpmi->bits32 ? d->cpu.r[R_DX].e : d->cpu.r[R_DX].w; }
static uint32_t reg_edi(struct dos16 *d) { return d->dpmi->bits32 ? d->cpu.r[R_DI].e : d->cpu.r[R_DI].w; }
static uint32_t reg_esi(struct dos16 *d) { return d->dpmi->bits32 ? d->cpu.r[R_SI].e : d->cpu.r[R_SI].w; }

// The real-mode call structure's layout (0300h-0302h, callbacks): 32 bytes of registers, then FLAGS,
// ES DS FS GS IP CS SP SS.
enum { RS_EDI = 0x00, RS_ESI = 0x04, RS_EBP = 0x08, RS_EBX = 0x10, RS_EDX = 0x14, RS_ECX = 0x18, RS_EAX = 0x1C,
       RS_FLAGS = 0x20, RS_ES = 0x22, RS_DS = 0x24, RS_FS = 0x26, RS_GS = 0x28, RS_IP = 0x2A, RS_CS = 0x2C,
       RS_SP = 0x2E, RS_SS = 0x30, RS_SIZE = 0x32 };
static const uint8_t RS_REG[8] = { RS_EAX, RS_ECX, RS_EDX, RS_EBX, 0xFF, RS_EBP, RS_ESI, RS_EDI };

static uint32_t g32(const uint8_t *s, unsigned o) { uint32_t v; memcpy(&v, s + o, 4); return v; }
static uint16_t g16(const uint8_t *s, unsigned o) { return (uint16_t)(s[o] | s[o + 1] << 8); }
static void p32(uint8_t *s, unsigned o, uint32_t v) { memcpy(s + o, &v, 4); }
static void p16(uint8_t *s, unsigned o, uint16_t v) { s[o] = (uint8_t)v; s[o + 1] = (uint8_t)(v >> 8); }

static void regs_from(struct cpu16 *c, const uint8_t *s) {
    for (int i = 0; i < 8; i++) if (RS_REG[i] != 0xFF) c->r[i].e = g32(s, RS_REG[i]);
    c->flags = cpu16_real_flags(c, g16(s, RS_FLAGS));
    c->sreg[S_ES] = g16(s, RS_ES);
    c->sreg[S_DS] = g16(s, RS_DS);
    c->sreg[S_FS] = g16(s, RS_FS);
    c->sreg[S_GS] = g16(s, RS_GS);
}

static void regs_to(const struct cpu16 *c, uint8_t *s) {
    for (int i = 0; i < 8; i++) if (RS_REG[i] != 0xFF) p32(s, RS_REG[i], c->r[i].e);
    p16(s, RS_FLAGS, c->flags);
    p16(s, RS_ES, c->sreg[S_ES]);
    p16(s, RS_DS, c->sreg[S_DS]);
    p16(s, RS_FS, c->sreg[S_FS]);
    p16(s, RS_GS, c->sreg[S_GS]);
}

// 0300h-0302h: a real-mode interrupt (BL), far procedure (RETF) or interrupt procedure (IRET) with
// the registers of the structure at ES:(E)DI and CX words copied from the protected-mode stack.
// Answers 1: the CPU is in real mode now, and STUB_RM_RET finishes the call.
static int call_real(struct dos16 *d, int how) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    uint16_t sel = c->sreg[S_ES];
    uint32_t off = reg_edi(d);
    uint8_t *s = pm_ptr(d, sel, off, RS_SIZE);
    if (!s) return fail(c, DPMI_INVALID_ADDR);
    unsigned words = c->r[R_CX].w;
    uint8_t vec = (uint8_t)c->r[R_BX].w;
    // The words above the INT 31h's own frame, as the program pushed them.
    uint32_t args = c->r[R_SP].e + (p->bits32 ? 12 : 6);
    uint8_t argv[2 * 256];
    if (words > 256) return fail(c, DPMI_INVALID_VALUE);
    if (words) {
        uint8_t *a = cpu16_ptr32(c, c->sreg[S_SS], p->bits32 ? args : (uint16_t)args, words * 2, 0);
        if (!a) { c->fault = 0; return fail(c, DPMI_INVALID_ADDR); }
        memcpy(argv, a, words * 2);
    }
    struct frame *f = push_frame(d, K_CALLRM);
    if (!f) return -1;
    f->st_sel = sel;
    f->st_off = off;
    uint16_t ss, sp;
    rm_stack(d, &ss, &sp);
    if (g16(s, RS_SS) || g16(s, RS_SP)) { ss = g16(s, RS_SS); sp = g16(s, RS_SP); }
    set_mode(c, 1);
    regs_from(c, s);
    c->sreg[S_SS] = ss;
    c->r[R_SP].e = sp;
    f->rm_sp_was = pair(ss, sp);
    for (unsigned i = words; i-- > 0;) cpu16_push(c, (uint16_t)(argv[2 * i] | argv[2 * i + 1] << 8));
    if (how == 0) {                                      // INT: the vector's handler
        rm_int(d, vec);
    } else {
        if (how == 2) cpu16_push(c, (uint16_t)(c->flags | 0x0002));
        cpu16_push(c, DOS16_BIOS_SEG);
        cpu16_push(c, STUB_RM_RET);
        c->sreg[S_CS] = g16(s, RS_CS);
        c->ip = g16(s, RS_IP);
        if (how == 2) c->flags &= (uint16_t)~(F_IF | F_TF);
    }
    return c->fault ? -1 : 1;
}

static int block_index(const struct dos16_dpmi *p, uint32_t h) {
    for (unsigned i = 0; i < p->nblocks; i++) if (p->blocks[i] == h) return (int)i;
    return -1;
}

static int dos_mem_find(struct dos16_dpmi *p, uint16_t sel) {
    for (unsigned i = 0; i < p->ndosmem; i++) if (p->dosmem[i].sel == sel) return (int)i;
    return -1;
}

// 0100h's selectors for a block of `paras` at `seg`: one each 64 KiB, the first reaching the end.
static uint16_t dos_mem_sels(struct dos16 *d, uint16_t seg, uint16_t paras, uint16_t *n_out) {
    unsigned n = (paras + 0xFFFu) >> 12;
    if (!n) n = 1;
    uint16_t first = cpu16_alloc_run(&d->cpu, n, D_DATA, 0, (uint32_t)n * 0x10000u, OWNER_HOST, OWNER_HOST);
    if (!first) return 0;
    uint32_t bytes = (uint32_t)paras * 16u;
    for (unsigned k = 0; k < n; k++) {
        struct cpu16_desc *x = &d->cpu.desc[cpu16_index(first) + k];
        uint32_t lin = (uint32_t)seg * 16u + k * 0x10000u, left = bytes - k * 0x10000u;
        *x = (struct cpu16_desc){ .kind = D_DATA, .flags = CPU16_DF_LIN, .lin = lin, .owner = OWNER_HOST,
                                  .limit = left > 0x10000u ? 0xFFFF : (left ? left - 1 : 0) };
    }
    cpu16_desc_changed(&d->cpu);
    *n_out = (uint16_t)n;
    return first;
}

// A rm vector's protected-mode hook for 1Ch, 23h or 24h: real mode's INT is routed up to it (DPMI 0.9
// reflects those three; the rest of real mode's interrupts stay there).
static void route(struct dos16 *d, uint8_t n, int on) {
    struct dos16_dpmi *p = d->dpmi;
    for (unsigned k = 0; k < 3; k++) {
        if (ROUTED[k] != n) continue;
        if (on && !p->route_old[k]) {
            p->route_old[k] = pair(rd16(d, n * 4u + 2), rd16(d, n * 4u));
            wr16(d, n * 4u, (uint16_t)(STUB_RM_ROUTE + k * 6));
            wr16(d, n * 4u + 2, DOS16_BIOS_SEG);
        } else if (!on && p->route_old[k]) {
            wr16(d, n * 4u, (uint16_t)p->route_old[k]);
            wr16(d, n * 4u + 2, (uint16_t)(p->route_old[k] >> 16));
            p->route_old[k] = 0;
        }
    }
}

// dpmi16.c's services, which take ES:EDI as 32 bits from 32-bit code: this INT 31h came through the
// host's 16-bit stub, so the client's size stands in for CS's.
static void shared(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t was = c->cs32;
    FILE *trace = g_w16_trace;                         // logged once, by dosdpmi16_int31()
    c->cs32 = d->dpmi->bits32;
    g_w16_trace = 0;
    w16_dpmi(c);
    g_w16_trace = trace;
    c->cs32 = was;
}

// --- the "MS-DOS" extension: DOS called from 16-bit protected mode ----------------------------
// What Windows 3.x's DPMI host gives its programs, and Borland's RTM asks for by name before it loads
// a Borland Pascal or C++ protected-mode program: INT 21h with SELECTORS in the registers. dosemu2's
// translator and Windows' DOSX copy each buffer through low memory and run real mode's INT 21h; DOS
// here is host C reaching memory through cpu16_ptr(), which resolves a selector as readily as a
// segment, so most calls run as they are -- only what takes or gives a segment is translated. A real-
// mode hook on INT 21h is not seen by these calls (NTVDM's DOSX is the same).

static int pm_dos_ok(struct cpu16 *c) { c->flags &= (uint16_t)~F_CF; return 0; }
static int pm_dos_fail(struct cpu16 *c, uint16_t err) { c->r[R_AX].w = err; c->flags |= F_CF; return 0; }

// A selector of conventional memory, as DOSX took one: the paragraph its base is.
static int conv_seg(struct dos16 *d, uint16_t sel, uint16_t *seg) {
    uint32_t base;
    if (cpu16_linear_base(&d->cpu, sel, &base) < 0 || (base & 15) || base >= 0x100000u) return 0;
    *seg = (uint16_t)(base >> 4);
    return 1;
}

// 0 answered here (CF says how), 1 for real mode as it is (no pointer in it), -1 a fault.
static int pm_int21(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8), al = (uint8_t)c->r[R_AX].w;
    if (g_w16_trace)
        fprintf(g_w16_trace, "PM INT 21h AX=%04x BX=%04x CX=%04x DX=%04x DS=%04x ES=%04x\n", c->r[R_AX].w,
                c->r[R_BX].w, c->r[R_CX].w, c->r[R_DX].w, c->sreg[S_DS], c->sreg[S_ES]);
    switch (ah) {
    case 0x00: case 0x31: case 0x4C:                     // the end: real mode's, where the PSP's return is
        return 1;
    case 0x25: {                                         // a vector: protected mode's, as 0205h
        int dflt = c->sreg[S_DS] == p->host_cs && c->r[R_DX].w == STUB_PMVEC + al * 4u;
        p->pmvec[al] = dflt ? (struct vec){ 0, 0 } : (struct vec){ c->sreg[S_DS], c->r[R_DX].w };
        route(d, al, !dflt);
        return 0;
    }
    case 0x35: {
        struct vec v = p->pmvec[al].sel ? p->pmvec[al] : default_vec(p, al);
        c->sreg[S_ES] = v.sel;
        c->r[R_BX].w = (uint16_t)v.off;
        return 0;
    }
    case 0x48: {                                         // memory: DOS's, as 0100h, AX its selector
        uint16_t bx = c->r[R_BX].w, largest = 0, n = 0;
        uint16_t seg = bx ? dos16_mem_alloc_largest(d, bx, &largest) : 0;
        if (!seg) { c->r[R_BX].w = largest; return pm_dos_fail(c, 8); }
        uint16_t sel = grow((void **)&p->dosmem, &p->capdosmem, p->ndosmem + 1, sizeof *p->dosmem) < 0
                           ? 0 : dos_mem_sels(d, seg, bx, &n);
        if (!sel) { dos16_mem_free(d, seg); c->r[R_BX].w = 0; return pm_dos_fail(c, 8); }
        p->dosmem[p->ndosmem++] = (typeof(*p->dosmem)){ seg, sel, n };
        c->r[R_AX].w = sel;
        return pm_dos_ok(c);
    }
    case 0x49: {
        int i = dos_mem_find(p, c->sreg[S_ES]);
        uint16_t seg;
        if (i < 0) {                                     // any other selector of a block: its paragraph
            if (!conv_seg(d, c->sreg[S_ES], &seg)) return pm_dos_fail(c, 9);
            dos16_mem_free(d, seg);
            return pm_dos_ok(c);
        }
        dos16_mem_free(d, p->dosmem[i].seg);
        for (unsigned k = 0; k < p->dosmem[i].n; k++) free_sel(d, (uint16_t)(p->dosmem[i].sel + 8 * k));
        p->dosmem[i] = p->dosmem[--p->ndosmem];
        c->sreg[S_ES] = 0;
        return pm_dos_ok(c);
    }
    case 0x4A: {
        int i = dos_mem_find(p, c->sreg[S_ES]);
        uint16_t bx = c->r[R_BX].w, largest = 0, seg;
        if (i < 0) {                                     // the PSP's block, say: resized where it is
            if (!conv_seg(d, c->sreg[S_ES], &seg)) return pm_dos_fail(c, 9);
            if (dos16_mem_resize_largest(d, seg, bx, &largest) < 0) {
                c->r[R_BX].w = largest;
                return pm_dos_fail(c, 8);
            }
            return pm_dos_ok(c);
        }
        if ((bx + 0xFFFu) >> 12 > p->dosmem[i].n) { c->r[R_BX].w = 0; return pm_dos_fail(c, 8); }
        if (dos16_mem_resize_largest(d, p->dosmem[i].seg, bx, &largest) < 0) {
            c->r[R_BX].w = largest;
            return pm_dos_fail(c, 8);
        }
        uint32_t bytes = (uint32_t)bx * 16u;
        for (unsigned k = 0; k < p->dosmem[i].n; k++) {
            uint32_t left = bytes > k * 0x10000u ? bytes - k * 0x10000u : 0;
            c->desc[cpu16_index(p->dosmem[i].sel) + k].limit = left > 0x10000u ? 0xFFFF : (left ? left - 1 : 0);
        }
        cpu16_desc_changed(c);
        return pm_dos_ok(c);
    }
    case 0x51: case 0x62:                                // the PSP: a selector of it
        c->r[R_BX].w = d->psp == p->psp ? p->psp_sel : seg_sel(d, d->psp);
        return 0;
    case 0x50: {                                         // ...and back: the segment its base is
        uint32_t base;
        if (cpu16_linear_base(c, c->r[R_BX].w, &base) == 0 && !(base & 15) && base < 0x100000u)
            d->psp = (uint16_t)(base >> 4);
        return 0;
    }
    case 0x2F:                                           // the DTA: one DOS set in real mode, as a selector
        if (w16_dos_dta_real()) {
            uint32_t dta = w16_dos_get_dta();
            c->sreg[S_ES] = seg_sel(d, (uint16_t)(dta >> 16));
            c->r[R_BX].w = (uint16_t)dta;
            return 0;
        }
        break;
    case 0x4B: case 0x26: case 0x55:                     // a program or a PSP by segment: not translated
        return pm_dos_fail(c, 1);
    }
    // A Ctrl+Break DOS sees at this call is INT 23h raised in real mode: a console call with no
    // pointer goes down to have it; one with a pointer leaves it pending for the next.
    int brk = d->break_pending;
    if (brk && ah >= 0x01 && ah <= 0x0B && ah != 0x09 && ah != 0x0A) return 1;
    d->break_pending = 0;
    int r = dos16_int21(d);
    if (brk && !d->break_pending) d->break_pending = 1;
    if (r < 0 || c->fault) return r;
    bios16_trace_dos(d, ah);
    // Answers that are a segment: 34h's InDOS flag, 52h's list of lists, 63h's lead-byte table, 5D06h's
    // swappable data area.
    if (ah == 0x34 || ah == 0x52) c->sreg[S_ES] = seg_sel(d, c->sreg[S_ES]);
    if ((ah == 0x63 || (ah == 0x5D && al == 0x06)) && !(c->flags & F_CF)) c->sreg[S_DS] = seg_sel(d, c->sreg[S_DS]);
    if ((ah == 0x1B || ah == 0x1C) && (uint8_t)c->r[R_AX].w != 0xFF) c->sreg[S_DS] = seg_sel(d, c->sreg[S_DS]);
    return 0;
}

// INT 31h. 0 answered (CF says how), 1 a real-mode call begun, -1 a fault.
int dosdpmi16_int31(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    uint16_t ax = c->r[R_AX].w, bx = c->r[R_BX].w, cx = c->r[R_CX].w, dx = c->r[R_DX].w;
    uint8_t bl = (uint8_t)bx;
    if (g_w16_trace) {
        fprintf(g_w16_trace, "INT 31h AX=%04x BX=%04x CX=%04x DX=%04x SI=%04x DI=%04x\n", ax, bx, cx, dx,
                c->r[R_SI].w, c->r[R_DI].w);
        fflush(g_w16_trace);
    }
    // dispatch-ok: one case per DPMI 0.9 function the DOS host answers itself; the rest are dpmi16.c's.
    switch (ax) {
    case 0x0002: {                                       // a real-mode segment's selector
        uint16_t s = seg_sel(d, bx);
        if (!s) return fail(c, DPMI_DESC_UNAVAIL);
        c->r[R_AX].w = s;
        return ok(c);
    }
    case 0x0004: case 0x0005: return ok(c);             // lock and unlock a selector: nothing pages out
    case 0x000D: return fail(c, DPMI_DESC_UNAVAIL);      // a specific descriptor: none of 04h-7Ch kept free
    case 0x0100: {                                       // DOS memory
        uint16_t largest = 0, n = 0;
        uint16_t seg = bx ? dos16_mem_alloc_largest(d, bx, &largest) : 0;
        if (!seg) { c->r[R_BX].w = largest; return fail(c, 8); }
        if (grow((void **)&p->dosmem, &p->capdosmem, p->ndosmem + 1, sizeof *p->dosmem) < 0) {
            dos16_mem_free(d, seg);
            return fail(c, 8);
        }
        uint16_t sel = dos_mem_sels(d, seg, bx, &n);
        if (!sel) { dos16_mem_free(d, seg); return fail(c, DPMI_DESC_UNAVAIL); }
        p->dosmem[p->ndosmem++] = (typeof(*p->dosmem)){ seg, sel, n };
        c->r[R_AX].w = seg;
        c->r[R_DX].w = sel;
        return ok(c);
    }
    case 0x0101: {                                       // ...freed
        int i = dos_mem_find(p, dx);
        if (i < 0) return fail(c, 9);
        dos16_mem_free(d, p->dosmem[i].seg);
        for (unsigned k = 0; k < p->dosmem[i].n; k++) free_sel(d, (uint16_t)(dx + 8 * k));
        p->dosmem[i] = p->dosmem[--p->ndosmem];
        return ok(c);
    }
    case 0x0102: {                                       // ...resized, in place
        int i = dos_mem_find(p, dx);
        if (i < 0) return fail(c, 9);
        uint16_t largest = 0;
        unsigned need = (bx + 0xFFFu) >> 12;
        if (need > p->dosmem[i].n) return fail(c, DPMI_DESC_UNAVAIL);   // its selectors cannot grow
        if (dos16_mem_resize_largest(d, p->dosmem[i].seg, bx, &largest) < 0) {
            c->r[R_BX].w = largest;
            return fail(c, 8);
        }
        uint32_t bytes = (uint32_t)bx * 16u;
        for (unsigned k = 0; k < p->dosmem[i].n; k++) {
            uint32_t left = bytes > k * 0x10000u ? bytes - k * 0x10000u : 0;
            c->desc[cpu16_index(dx) + k].limit = left > 0x10000u ? 0xFFFF : (left ? left - 1 : 0);
        }
        cpu16_desc_changed(c);
        return ok(c);
    }
    case 0x0200:                                         // a real-mode vector
        c->r[R_CX].w = rd16(d, bl * 4u + 2);
        c->r[R_DX].w = rd16(d, bl * 4u);
        return ok(c);
    case 0x0201:
        wr16(d, bl * 4u, dx);
        wr16(d, bl * 4u + 2, cx);
        return ok(c);
    case 0x0202: {                                       // an exception's handler
        if (bl >= 32) return fail(c, DPMI_INVALID_VALUE);
        struct vec v = p->exc[bl].sel ? p->exc[bl] : (struct vec){ p->host_cs, STUB_EXC + bl * 4u };
        c->r[R_CX].w = v.sel;
        if (p->bits32) c->r[R_DX].e = v.off; else c->r[R_DX].w = (uint16_t)v.off;
        return ok(c);
    }
    case 0x0203: {
        if (bl >= 32) return fail(c, DPMI_INVALID_VALUE);
        uint32_t off = reg_edx(d);
        p->exc[bl] = cx == p->host_cs ? (struct vec){ 0, 0 } : (struct vec){ cx, off };
        return ok(c);
    }
    case 0x0204: {                                       // a protected-mode vector
        struct vec v = p->pmvec[bl].sel ? p->pmvec[bl] : default_vec(p, bl);
        c->r[R_CX].w = v.sel;
        if (p->bits32) c->r[R_DX].e = v.off; else c->r[R_DX].w = (uint16_t)v.off;
        return ok(c);
    }
    case 0x0205: {
        uint32_t off = reg_edx(d);
        int dflt = cx == p->host_cs && off == STUB_PMVEC + bl * 4u;
        p->pmvec[bl] = dflt ? (struct vec){ 0, 0 } : (struct vec){ cx, off };
        route(d, bl, !dflt);
        return ok(c);
    }
    case 0x0300: return call_real(d, 0);
    case 0x0301: return call_real(d, 1);
    case 0x0302: return call_real(d, 2);
    case 0x0303: {                                       // a real-mode callback
        for (unsigned i = 0; i < NCB; i++) {
            if (cb_held(p, i)) continue;
            p->cb[i].used = 1;
            p->cb[i].proc = (struct vec){ c->sreg[S_DS], reg_esi(d) };
            p->cb[i].st = (struct vec){ c->sreg[S_ES], reg_edi(d) };
            c->r[R_CX].w = DOS16_BIOS_SEG;
            c->r[R_DX].w = (uint16_t)(STUB_CB + i * 4u);
            return ok(c);
        }
        // The stubs are a fixed run of the BIOS segment; DPMI 0.9 promises 16.
        fprintf(stderr, "w16: DPMI: all %d real-mode callbacks are in use\n", NCB);
        return fail(c, DPMI_CB_UNAVAIL);
    }
    case 0x0304: {
        unsigned i = (unsigned)(dx - STUB_CB) / 4u;
        if (cx != DOS16_BIOS_SEG || dx < STUB_CB || (dx - STUB_CB) % 4 || i >= NCB || !p->cb[i].used)
            return fail(c, DPMI_INVALID_ADDR);
        p->cb[i].used = 0;
        return ok(c);
    }
    case 0x0305:                                         // the state to save around raw switches: none
        c->r[R_AX].w = 0;
        c->r[R_BX].w = DOS16_BIOS_SEG;
        c->r[R_CX].w = STUB_SAVE;
        c->r[R_SI].w = p->host_cs;
        if (p->bits32) c->r[R_DI].e = STUB_SAVE32; else c->r[R_DI].w = STUB_SAVE;
        return ok(c);
    case 0x0306:                                         // the raw switches' addresses
        c->r[R_BX].w = DOS16_BIOS_SEG;
        c->r[R_CX].w = STUB_RM_RAW;
        c->r[R_SI].w = p->host_cs;
        if (p->bits32) c->r[R_DI].e = STUB_PM_RAW; else c->r[R_DI].w = STUB_PM_RAW;
        return ok(c);
    case 0x0400:                                         // the version: 0.9, 32-bit, interrupts reflected in real mode;
                                                         // CL the Processor, which Borland's RTM gives GetWinFlags
        c->r[R_AX].w = 0x005A;
        c->r[R_BX].w = 0x0003;
        c->r[R_CX].w = (uint16_t)((cx & 0xFF00) | (c->cpu386 ? 3 : 4));
        c->r[R_DX].w = 0x0870;
        return ok(c);
    case 0x0500: {                                       // dpmi16.c's, within the machine's extended memory
        shared(d);
        uint8_t *q = cpu16_ptr32(c, c->sreg[S_ES], p->bits32 ? c->r[R_DI].e : c->r[R_DI].w, 0x30, 1);
        if ((c->flags & F_CF) || !q) return 0;
        uint32_t big = dos16_ext_largest(d), bigp = big >> 12, room = dos16_ext_room(d) >> 12, all = d->ext_cap >> 12;
        memcpy(q + 0x00, &big, 4);
        memcpy(q + 0x04, &bigp, 4);
        memcpy(q + 0x08, &bigp, 4);
        memcpy(q + 0x10, &room, 4);                      // unlocked pages, free pages
        memcpy(q + 0x14, &room, 4);
        memcpy(q + 0x18, &all, 4);                       // physical pages: the machine's
        return 0;
    }
    case 0x0501: {                                       // dpmi16.c's, the handle kept to free at the end
        if (pair(bx, cx) > dos16_ext_largest(d)) return fail(c, DPMI_LINEAR_UNAVAIL);
        if (grow((void **)&p->blocks, &p->capblocks, p->nblocks + 1, sizeof *p->blocks) < 0)
            return fail(c, DPMI_LINEAR_UNAVAIL);
        shared(d);
        if (c->flags & F_CF) return 0;
        p->blocks[p->nblocks++] = pair(c->r[R_SI].w, c->r[R_DI].w);
        dos16_ext_held(d, DOS16_EXT_DPMI, lin16_size_of(cpu16_linear_ptr(c, p->blocks[p->nblocks - 1], 1)));
        return 0;
    }
    case 0x0502: case 0x0503: {                          // only a block 0501h gave this program: never
        int i = block_index(p, pair(c->r[R_SI].w, c->r[R_DI].w));   // the host's stack or an XMS block
        if (i < 0) return fail(c, DPMI_INVALID_HANDLE);
        uint32_t was = lin16_size_of(cpu16_linear_ptr(c, p->blocks[i], 1));
        if (ax == 0x0503 && pair(bx, cx) > was && pair(bx, cx) - was > dos16_ext_room(d))
            return fail(c, DPMI_LINEAR_UNAVAIL);
        shared(d);
        if (c->flags & F_CF) return 0;
        if (ax == 0x0503) p->blocks[i] = pair(c->r[R_SI].w, c->r[R_DI].w);
        else p->blocks[i] = p->blocks[--p->nblocks];
        uint32_t now = ax == 0x0503 ? lin16_size_of(cpu16_linear_ptr(c, p->blocks[i], 1)) : 0;
        dos16_ext_held(d, DOS16_EXT_DPMI, (int64_t)now - was);
        return 0;
    }
    case 0x0800: {                                       // a physical address: the first megabyte, the HMA and
        uint32_t phys = pair(bx, cx), size = pair(c->r[R_SI].w, c->r[R_DI].w), lfb = vbe16_lfb();   // the frame buffer
        uint32_t card = d->voodoo ? voodoo16_window() : 0;                                            // and the 3D card's
        int low = phys < DOS16_MEM_SIZE && size <= DOS16_MEM_SIZE - phys;
        int vram = lfb && phys >= lfb && phys - lfb < DOS16_VRAM && size <= DOS16_VRAM - (phys - lfb);
        int win = card && phys >= card && phys - card < VOODOO16_WINDOW && size <= VOODOO16_WINDOW - (phys - card);
        if (!size || (!low && !vram && !win)) return fail(c, DPMI_INVALID_VALUE);
        return ok(c);                                    // are themselves: BX:CX is the linear address already
    }
    case 0x0801: return ok(c);
    case 0x0900: case 0x0901: case 0x0902: {             // the virtual interrupt flag
        int was = (c->flags & F_IF) != 0;
        // The flag the INT 31h's frame will restore is the one that counts: set it there.
        uint32_t at = c->r[R_SP].e + (p->bits32 ? 8 : 4);
        uint8_t *f = cpu16_ptr32(c, c->sreg[S_SS], p->bits32 ? at : (uint16_t)at, 2, 1);
        if (!f) return -1;
        uint16_t fl = (uint16_t)(f[0] | f[1] << 8);
        was = (fl & F_IF) != 0;
        if (ax != 0x0902) {
            fl = ax == 0x0901 ? (uint16_t)(fl | F_IF) : (uint16_t)(fl & ~F_IF);
            f[0] = (uint8_t)fl;
            f[1] = (uint8_t)(fl >> 8);
        }
        c->r[R_AX].w = (uint16_t)((ax & 0xFF00) | was);
        return ok(c);
    }
    case 0x000E: case 0x000F: case 0x0A00: case 0x0B00: case 0x0B01: case 0x0B02: case 0x0B03:
    case 0x0E00: case 0x0E01:
        return fail(c, DPMI_UNSUPPORTED);                // 1.0's, vendors' and the debug registers
    default:
        shared(d);                                       // descriptors, memory, locking, the page size
        return c->fault ? -1 : 0;
    }
}

// --- the BOPs ------------------------------------------------------------------------------

// STUB_RM_RET: a reflection or real-mode call returning. Back up to the frame's protected mode.
static int rm_return(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    if (!p->nfr || (p->fr[p->nfr - 1].kind != K_REFLECT && p->fr[p->nfr - 1].kind != K_CALLRM)) {
        cpu16_set_fault(c, FAULT_API, "DPMI: a real-mode return with no call to return to");
        return -1;
    }
    struct frame f = p->fr[--p->nfr];
    if (f.kind == K_REFLECT && f.irq) {
        // A HARDWARE INTERRUPT answers nothing: the code it stopped resumes with its own registers and
        // FLAGS from the frame, as the IRET a DPMI host's default handler ends with gives them back --
        // not real mode's, nor those of a handler that changed them before chaining here.
        ctx_load(c, &f.c);
        pm_iret(d, 0);
        return 0;
    }
    if (f.kind == K_REFLECT) {
        uint32_t r[8];
        for (int i = 0; i < 8; i++) r[i] = c->r[i].e;
        uint16_t fl = c->flags;
        ctx_load(c, &f.c);
        for (int i = 0; i < 8; i++) if (i != R_SP) c->r[i].e = r[i];
        c->flags = (uint16_t)((c->flags & ~ARITH) | (fl & ARITH));
        pm_iret(d, ARITH);
        return 0;
    }
    uint8_t *s = pm_ptr(d, f.st_sel, f.st_off, RS_SIZE);
    if (g_w16_trace)
        fprintf(g_w16_trace, "  real mode returned AX=%04x BX=%04x CX=%04x DX=%04x ES=%04x FL=%04x\n", c->r[R_AX].w,
                c->r[R_BX].w, c->r[R_CX].w, c->r[R_DX].w, c->sreg[S_ES], c->flags);
    if (s) regs_to(c, s);
    ctx_load(c, &f.c);
    c->flags &= (uint16_t)~F_CF;
    pm_iret(d, ARITH);
    return 0;
}

// A real-mode callback: its registers into the structure, its stack as DS:(E)SI, ES:(E)DI the
// structure, and the program's procedure called on the locked stack with an interrupt's frame.
static int callback(struct dos16 *d, unsigned i) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi, *cur = d->dpmi;
    if (i < NCB) {                                       // its owner, anywhere in the chain
        while (p->child) p = p->child;
        while (p && !p->cb[i].used) p = p->parent;
    }
    if (i >= NCB || !p) {
        cpu16_set_fault(c, FAULT_API, "DPMI: a real-mode callback that was freed");
        return -1;
    }
    unsigned back = p == cur ? 0 : depth(cur) + 1;
    if (back > 0xFF) { cpu16_set_fault(c, FAULT_API, "DPMI: clients nested too deep"); return -1; }
    if (back) switch_client(d, p);                       // the owner's, until it returns
    uint8_t *s = pm_ptr(d, p->cb[i].st.sel, p->cb[i].st.off, RS_SIZE);
    if (!s) { cpu16_set_fault(c, FAULT_API, "DPMI: a callback's structure is not there"); return -1; }
    regs_to(c, s);
    p16(s, RS_IP, (uint16_t)c->ip);
    p16(s, RS_CS, c->sreg[S_CS]);
    p16(s, RS_SP, c->r[R_SP].w);
    p16(s, RS_SS, c->sreg[S_SS]);
    struct frame *f = push_frame(d, K_CALLBACK);
    if (!f) return -1;
    f->back = (uint8_t)back;
    f->st_sel = p->cb[i].st.sel;
    f->st_off = p->cb[i].st.off;
    struct cpu16_desc *x = &c->desc[cpu16_index(p->cb_ss)];
    f->cb_lin_was = x->lin;
    x->lin = (uint32_t)c->sreg[S_SS] << 4;
    cpu16_desc_changed(c);
    uint16_t rm_sp = c->r[R_SP].w;
    uint32_t top = pm_stack_top(d);
    set_mode(c, 0);
    c->sreg[S_DS] = p->cb_ss;
    c->r[R_SI].e = rm_sp;
    c->sreg[S_ES] = p->cb[i].st.sel;
    c->r[R_DI].e = p->cb[i].st.off;
    c->sreg[S_FS] = c->sreg[S_GS] = 0;
    c->sreg[S_SS] = p->pm_stack;
    c->r[R_SP].e = top;
    pm_deliver(d, p->cb[i].proc, p->host_cs, STUB_PM_CBRET);
    return c->fault ? -1 : 0;
}

// STUB_PM_CBRET: the procedure's IRET came here with ES:(E)DI the structure to go back to real mode with.
static int cb_return(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    if (!p->nfr || p->fr[p->nfr - 1].kind != K_CALLBACK) {
        cpu16_set_fault(c, FAULT_API, "DPMI: a callback return with no callback");
        return -1;
    }
    unsigned back = p->fr[p->nfr - 1].back;
    c->desc[cpu16_index(p->cb_ss)].lin = p->fr[--p->nfr].cb_lin_was;   // an outer callback's DS:ESI again
    cpu16_desc_changed(c);
    uint8_t *s = pm_ptr(d, c->sreg[S_ES], reg_edi(d), RS_SIZE);
    if (!s) { cpu16_set_fault(c, FAULT_API, "DPMI: a callback returned no structure"); return -1; }
    uint8_t st[RS_SIZE];
    memcpy(st, s, RS_SIZE);
    set_mode(c, 1);
    regs_from(c, st);
    c->sreg[S_CS] = g16(st, RS_CS);
    c->ip = g16(st, RS_IP);
    c->sreg[S_SS] = g16(st, RS_SS);
    c->r[R_SP].e = g16(st, RS_SP);
    if (back) switch_client(d, at_depth(p, back - 1));   // the client that was current when it came
    return 0;
}

// STUB_PM_IRQRET: a protected-mode handler run from real mode has IRETed: real mode as it was.
static int irq_return(struct dos16 *d) {
    struct dos16_dpmi *p = d->dpmi;
    struct cpu16 *c = &d->cpu;
    if (!p->nfr || (p->fr[p->nfr - 1].kind != K_RMIRQ && p->fr[p->nfr - 1].kind != K_ROUTE)) {
        cpu16_set_fault(c, FAULT_API, "DPMI: an interrupt return with no interrupt");
        return -1;
    }
    struct frame f = p->fr[--p->nfr];
    if (f.kind == K_RMIRQ) {                            // a hardware interrupt: real mode exactly as it was
        ctx_load(c, &f.c);
        return 0;
    }
    // A routed software interrupt (INT 23h, 24h) answers in its registers and flags, as K_REFLECT's do.
    uint32_t r[8];
    for (int i = 0; i < 8; i++) r[i] = c->r[i].e;
    uint16_t fl = c->flags;
    ctx_load(c, &f.c);
    for (int i = 0; i < 8; i++) if (i != R_SP) c->r[i].e = r[i];
    c->flags = (uint16_t)((c->flags & ~ARITH) | (fl & ARITH));
    return 0;
}

// STUB_PM_EXCRET: the exception handler's RETF; the frame below holds where to go on, as it left it.
static int exc_return(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_dpmi *p = d->dpmi;
    if (p->nfr && p->fr[p->nfr - 1].kind == K_EXC) p->nfr--;
    uint32_t err, ip, cs, fl, sp, ss;
    if (p->bits32) {
        err = cpu16_pop32(c); ip = cpu16_pop32(c); cs = cpu16_pop32(c);
        fl = cpu16_pop32(c); sp = cpu16_pop32(c); ss = cpu16_pop32(c);
    } else {
        err = cpu16_pop(c); ip = cpu16_pop(c); cs = cpu16_pop(c);
        fl = cpu16_pop(c); sp = cpu16_pop(c); ss = cpu16_pop(c);
    }
    (void)err;
    if (c->fault) return -1;
    c->sreg[S_SS] = (uint16_t)ss;
    c->r[R_SP].e = p->bits32 ? sp : (c->r[R_SP].e & 0xFFFF0000u) | (sp & 0xFFFF);
    c->segc[S_SS] = 0;
    c->flags = (uint16_t)((fl & 0x0FD5) | 0x0002);
    c->sreg[S_CS] = (uint16_t)cs;
    c->ip = ip;
    c->jit_probe = 1;
    return 0;
}

// 0306h's switches. Real to protected: AX DS, CX ES, DX SS, (E)BX (E)SP, SI CS, (E)DI (E)IP; the
// other way the same registers as segments.
static int raw_switch(struct dos16 *d, int to_pm) {
    struct cpu16 *c = &d->cpu;
    uint16_t ds = c->r[R_AX].w, es = c->r[R_CX].w, ss = c->r[R_DX].w, cs = c->r[R_SI].w;
    uint32_t sp = c->r[R_BX].e, ip = c->r[R_DI].e;
    if (!to_pm || !d->dpmi->bits32) { sp &= 0xFFFF; ip &= 0xFFFF; }
    set_mode(c, !to_pm);
    if (!to_pm) c->flags = cpu16_real_flags(c, c->flags);   // V86's IOPL 3, not protected mode's
    c->sreg[S_DS] = ds;
    c->sreg[S_ES] = es;
    c->sreg[S_SS] = ss;
    c->sreg[S_FS] = c->sreg[S_GS] = 0;
    c->r[R_SP].e = sp;
    c->sreg[S_CS] = cs;
    c->ip = ip;
    return 0;
}

// A routed interrupt (1Ch, 23h, 24h) from real mode: up to its protected-mode handler, as for a
// hardware one; the stub's IRET follows when it comes back.
static int routed(struct dos16 *d, unsigned k) {
    struct dos16_dpmi *p = d->dpmi;
    if (k >= 3 || !p->pmvec[ROUTED[k]].sel) return 0;
    unsigned was = p->nfr;
    dosdpmi16_irq(d, ROUTED[k]);
    if (p->nfr == was + 1) p->fr[was].kind = K_ROUTE;   // its answer comes back down (24h's AL)
    return d->cpu.fault ? -1 : 0;
}

// The stubs' BOPs: DOS16_BOP_DPMI's sub-function `n` (the next byte), DOS16_BOP_PMVEC's vector,
// DOS16_BOP_RMCB's callback, DOS16_BOP_PMEXC's exception.
int dosdpmi16_bop(struct dos16 *d, uint8_t bop, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    if (bop == DOS16_BOP_DPMI && n == SUB_ENTRY) return c->real && !c->vm ? mode_switch(d) : -1;
    if (!d->dpmi) {
        cpu16_set_fault(c, FAULT_API, "DPMI: a host call with no DPMI program running");
        return -1;
    }
    if (bop == DOS16_BOP_PMVEC) return c->real ? -1 : pm_default(d, n);
    if (bop == DOS16_BOP_RMCB) return c->real ? callback(d, n) : -1;
    if (bop == DOS16_BOP_PMEXC) {
        char why[160];
        snprintf(why, sizeof why, "exception %02Xh in the DPMI program: %s", n,
                 d->dpmi->exc_why[0] ? d->dpmi->exc_why : "raised by the program");
        cpu16_set_fault(c, FAULT_API, why);          // not FAULT_GP: never offered to its 0Dh handler
        return 0;
    }
    switch (n) {
    case SUB_RM_RET: return c->real ? rm_return(d) : -1;
    case SUB_RM_RAW: return c->real ? raw_switch(d, 1) : -1;
    case SUB_PM_IRQRET: return c->real ? -1 : irq_return(d);
    case SUB_PM_CBRET: return c->real ? -1 : cb_return(d);
    case SUB_PM_RAW: return c->real ? -1 : raw_switch(d, 0);
    case SUB_PM_EXCRET: return c->real ? -1 : exc_return(d);
    case SUB_MSDOS:                                      // the extension's functions: none (Windows' 0100h,
        if (c->real) return -1;                          // the LDT's own selector, is not offered)
        c->flags |= F_CF;
        return 0;
    default:
        if (n >= SUB_ROUTE && c->real) return routed(d, n - SUB_ROUTE);
        return -1;
    }
}

// The stubs, written into the BIOS segment at power-on (bios16_init()).
void dosdpmi16_stubs(uint8_t *bios) {
    static const struct { uint16_t at; uint8_t sub; } subs[] = {
        { STUB_ENTRY, SUB_ENTRY }, { STUB_RM_RET, SUB_RM_RET }, { STUB_RM_RAW, SUB_RM_RAW },
        { STUB_PM_IRQRET, SUB_PM_IRQRET }, { STUB_PM_CBRET, SUB_PM_CBRET }, { STUB_PM_RAW, SUB_PM_RAW },
        { STUB_PM_EXCRET, SUB_PM_EXCRET }, { STUB_MSDOS, SUB_MSDOS },
    };
    for (unsigned i = 0; i < sizeof subs / sizeof subs[0]; i++) {
        uint8_t *s = bios + subs[i].at;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_DPMI; s[3] = subs[i].sub;
    }
    bios[STUB_MSDOS + 4] = 0xCB;                         // retf
    bios[STUB_SAVE] = 0xCB;                              // retf
    bios[STUB_SAVE32] = 0x66; bios[STUB_SAVE32 + 1] = 0xCB;   // retfd
    for (unsigned k = 0; k < 3; k++) {                   // BOP, then IRET
        uint8_t *s = bios + STUB_RM_ROUTE + k * 6;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_DPMI; s[3] = (uint8_t)(SUB_ROUTE + k); s[4] = 0xCF;
    }
    for (unsigned k = 0; k < 32; k++) {
        uint8_t *s = bios + STUB_EXC + k * 4;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_PMEXC; s[3] = (uint8_t)k;
    }
    for (unsigned i = 0; i < NCB; i++) {
        uint8_t *s = bios + STUB_CB + i * 4;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_RMCB; s[3] = (uint8_t)i;
    }
    for (unsigned n = 0; n < 256; n++) {
        uint8_t *s = bios + STUB_PMVEC + n * 4;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_PMVEC; s[3] = (uint8_t)n;
    }
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------

// One client: its struct with the pointers cleared, its stack's place in the arena, its lists, and a
// nested one's copy of the table from its mode switch.
static void snap_client(struct dos16 *d, struct snap16_w *w, const struct dos16_dpmi *p) {
    struct dos16_dpmi *t = malloc(sizeof *t);         // 3 KiB of vectors: not the stack's
    if (!t) { snap16_fail(w, "no memory for the snapshot"); return; }
    *t = *p;
    t->pm_stack_mem = 0;
    t->fr = 0;
    t->blocks = 0;
    t->segsel = 0;
    t->dosmem = 0;
    t->table_was = 0;
    t->parent = t->child = 0;
    t->capfr = t->capblocks = t->capsegsel = t->capdosmem = 0;
    snap16_put(w, t, sizeof *t);
    free(t);
    snap16_u32(w, snap16_arena(w, d->cpu.lin, d->cpu.lin_size, p->pm_stack_mem, "the DPMI host's stack"));
    snap16_put(w, p->fr, p->nfr * sizeof *p->fr);
    snap16_put(w, p->blocks, p->nblocks * sizeof *p->blocks);
    snap16_put(w, p->segsel, p->nsegsel * sizeof *p->segsel);
    snap16_put(w, p->dosmem, p->ndosmem * sizeof *p->dosmem);
    if (p->parent) dossnap16_table_save(d, w, p->table_was);
}

// The chain of clients from the first up, and which of them is current (a callback's owner may be).
void dosdpmi16_snap_save(struct dos16 *d, struct snap16_w *w) {
    snap16_tag(w, "DPMI");
    snap16_u32(w, sizeof *d->dpmi);
    snap16_u32(w, sizeof *d->dpmi->fr);
    const struct dos16_dpmi *root = d->dpmi, *q;
    while (root && root->parent) root = root->parent;
    uint32_t n = 0, cur = 0;
    for (q = root; q; q = q->child, n++)
        if (q == d->dpmi) cur = n;
    snap16_u32(w, n);
    snap16_u32(w, cur);
    for (q = root; q; q = q->child) snap_client(d, w, q);
}

// One of the client's lists, `n` entries of `each` bytes, read into a new array.
static void *snap_list(struct snap16_r *r, unsigned n, size_t each) {
    if (!n || r->err) return 0;
    if (n > (r->n - r->at) / each) { snap16_bad(r, "the snapshot's DPMI client is damaged"); return 0; }
    void *v = malloc(n * each);
    if (!v) { snap16_bad(r, "no memory to restore the snapshot"); return 0; }
    snap16_get(r, v, n * each);
    return v;
}

int dosdpmi16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "DPMI") < 0 || snap16_rsize(r, sizeof *d->dpmi, "DPMI") < 0 ||
        snap16_rsize(r, sizeof *d->dpmi->fr, "DPMI's frames") < 0)
        return -1;
    uint32_t n = snap16_ru32(r), cur = snap16_ru32(r);
    if (r->err) return -1;
    if (n && cur >= n) { snap16_bad(r, "the snapshot's DPMI client is damaged"); return -1; }
    struct dos16_dpmi *below = 0;
    for (uint32_t k = 0; k < n; k++) {
        struct dos16_dpmi *p = calloc(1, sizeof *p);
        if (!p) { snap16_bad(r, "no memory to restore the snapshot"); return -1; }
        snap16_get(r, p, sizeof *p);
        p->fr = 0;
        p->blocks = 0;
        p->segsel = 0;
        p->dosmem = 0;
        p->table_was = 0;
        p->parent = below;
        p->child = 0;
        if (below) below->child = p;
        d->dpmi = p;                                  // freed with the machine, whatever follows
        below = p;
        p->pm_stack_mem = snap16_rarena(r, d->cpu.lin, d->cpu.lin_size, snap16_ru32(r), PM_STACK);
        unsigned nfr = p->nfr, nb = p->nblocks, ns = p->nsegsel, nd = p->ndosmem;
        p->nfr = p->nblocks = p->nsegsel = p->ndosmem = 0;
        p->fr = snap_list(r, nfr, sizeof *p->fr);
        p->blocks = snap_list(r, nb, sizeof *p->blocks);
        p->segsel = snap_list(r, ns, sizeof *p->segsel);
        p->dosmem = snap_list(r, nd, sizeof *p->dosmem);
        if (r->err) return -1;
        p->nfr = p->capfr = nfr;
        p->nblocks = p->capblocks = nb;
        p->nsegsel = p->capsegsel = ns;
        p->ndosmem = p->capdosmem = nd;
        if (p->parent) {
            if (!(p->table_was = malloc(CPU16_MAX_DESC * sizeof *p->table_was))) {
                snap16_bad(r, "no memory to restore the snapshot");
                return -1;
            }
            if (dossnap16_table_load(d, r, p->table_was) < 0) return -1;
        }
    }
    for (uint32_t k = n; k-- > cur + 1;) d->dpmi = d->dpmi->parent;   // the current one, as it was saved
    return 0;
}

void dosdpmi16_snap_bda(struct dos16 *d) {
    if (d->dpmi) d->cpu.gdt40 = &d->dpmi->bda;
}
