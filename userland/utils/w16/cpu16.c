// cpu16.c -- the 16-bit x86 interpreter (cpu16.h). One instruction per
// step(): prefixes, then the opcode switch. Flags are computed eagerly.
// Every memory access goes through mem(), which checks the selector and
// the limit; a failure sets the fault and hands back a scratch buffer,
// and the run loop stops before the next instruction, so nothing after
// a fault can reach host memory.
//
// An operand's SIZE is `w`: 0 a byte, 1 a word, 2 a dword -- what a word
// becomes under the 386's 66 prefix. Values travel as uint32_t, masked to
// their size by whoever stores them. The segments stay 16-bit (the B and
// D bits clear, as Windows 3.1 made a program's): the stack is SP, IP is
// 16 bits, and a 67-prefixed 32-bit address past a segment's limit is a
// fault like any other.
#include "cpu16.h"
#include "jit16.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Userland builds -ffreestanding, which makes every memcpy a call; the CPU's 2- and 4-byte loads and
// stores go through it, and inlined they run the interpreter 6% faster (tools/bench/cpu16_bench.py).
#define memcpy(d, s, n) __builtin_memcpy(d, s, n)
#define memset(d, c, n) __builtin_memset(d, c, n)

// What one instruction is decoding: its prefixes and where it began.
struct insn {
    int seg;            // segment override, or -1
    int rep;            // 0, 0xF2 (REPNE) or 0xF3 (REP/REPE)
    int o32, a32;       // 32-bit operands, 32-bit addresses: CS's D bit, flipped by 66 and 67
    uint16_t cs;        // the instruction's own address, for faults
    uint32_t ip;
};

struct modrm {
    int mod, reg, rm;
    int seg;            // the effective segment of a memory operand
    uint32_t off;       // 16 bits unless the address size is 32
};

static uint8_t g_dummy[8];

void cpu16_set_fault(struct cpu16 *c, int kind, const char *why) {
    if (c->fault) return;
    c->fault = kind;
    c->fault_err = 0;
    c->fault_limit = 0;
    memcpy(c->fault_r, c->r, sizeof c->fault_r);
    c->fault_flags = c->flags;
    memcpy(c->fault_sreg, c->sreg, sizeof c->fault_sreg);
    snprintf(c->fault_why, sizeof c->fault_why, "%s", why);
}

// A FAULT RESTARTS ITS INSTRUCTION, so its handler must meet the registers it began with: a load
// whose page was absent goes on to write its register, and MOV EAX,[EAX*4] restarted with that in EAX
// reads another vector (WIN386's Simulate_Int, reflecting a background VM's INT 8 as INT 98h). SP is
// the caller's to put back. A string instruction's SI, DI and CX stay where it had come to.
void cpu16_fault_undo(struct cpu16 *c) {
    uint32_t sp = c->r[R_SP].e;
    memcpy(c->r, c->fault_r, sizeof c->r);
    c->r[R_SP].e = sp;
    c->flags = c->fault_flags;
}

const char *cpu16_fault_name(int kind) {
    switch (kind) {
    case FAULT_GP:    return "general protection fault";
    case FAULT_SS:    return "stack fault";
    case FAULT_UD:    return "unimplemented instruction";
    case FAULT_DE:    return "divide error";
    case FAULT_INT:   return "unhandled interrupt";
    case FAULT_HLT:   return "privileged instruction";
    case FAULT_API:   return "Windows call failed";
    case FAULT_LIMIT: return "step budget exhausted";
    case FAULT_HALT:  return "halted";
    case FAULT_NP:    return "segment not present";
    case FAULT_W16:   return "not supported by w16";
    case FAULT_DF:    return "double fault";
    case FAULT_PF:    return "page fault";
    default:          return "no fault";
    }
}

uint16_t cpu16_alloc(struct cpu16 *c, uint8_t kind, uint8_t *base, uint32_t limit, uint16_t owner) {
    for (unsigned i = 1; i < CPU16_MAX_DESC; i++)
        if (c->desc[i].kind == D_FREE) {
            c->desc[i] = (struct cpu16_desc){ .base = base, .limit = limit, .kind = kind, .owner = owner };
            cpu16_desc_changed(c);
            return cpu16_sel(i);
        }
    return 0;
}

uint16_t cpu16_alloc_run(struct cpu16 *c, unsigned n, uint8_t kind, uint8_t *base, uint32_t size, uint16_t owner,
                         uint16_t tail_owner) {
    unsigned run = 0;
    for (unsigned i = 1; i < CPU16_MAX_DESC; i++) {
        run = c->desc[i].kind == D_FREE ? run + 1 : 0;
        if (run < n) continue;
        unsigned first = i + 1 - n;
        for (unsigned k = 0; k < n; k++) {
            c->desc[first + k] = (struct cpu16_desc){
                .base = base + (size_t)k * 0x10000,
                .limit = size - (uint32_t)k * 0x10000 - 1,   // to the block's end (cpu16.h)
                .kind = kind,
                .owner = k ? tail_owner : owner,
            };
        }
        cpu16_desc_changed(c);
        return cpu16_sel(first);
    }
    return 0;
}

static const struct cpu16_desc *gpm_desc(struct cpu16 *c, struct cpu16_desc *slot, uint16_t sel);

static const struct cpu16_desc *desc_of(struct cpu16 *c, uint16_t sel) {
    if (c->gpm) return gpm_desc(c, &c->rm_tmp, sel);
    if ((sel & 0xFFFC) == 0x40 && c->gdt40) return c->gdt40;
    unsigned i = cpu16_index(sel);
    if (i == 0 || i >= CPU16_MAX_DESC || (sel & 7) != 7 || c->desc[i].kind == D_FREE) return 0;
    return &c->desc[i];
}

// A real-mode segment load into its hidden descriptor (cpu16.h): the BASE, as a 386 writes it. The
// limit stays -- FFFFh, or what the program's own protected mode left (unreal mode). Its D bit and
// expand-down do not: real mode's code and stack here are 16-bit, and its segments grow up, until
// protected mode loads them again.
static const struct cpu16_desc *rm_fill(struct cpu16 *c, struct cpu16_desc *slot, uint16_t seg) {
    if (c->vm) slot->dpl = 3;                     // a V86 load writes DPL 3; real mode's keep the cache's
    slot->lin = c->lin_origin + ((uint32_t)seg << 4);
    slot->base = 0;
    slot->kind = D_DATA;
    slot->flags = CPU16_DF_LIN;
    return slot;
}

static const struct cpu16_desc *rm_fresh(struct cpu16 *c, struct cpu16_desc *slot, uint16_t seg) {
    slot->limit = 0xFFFF;
    return rm_fill(c, slot, seg);
}

// What `sel` names for the C side: a table entry, or in real mode the segment itself.
static const struct cpu16_desc *sel_desc(struct cpu16 *c, uint16_t sel) {
    return c->real ? rm_fresh(c, &c->rm_tmp, sel) : desc_of(c, sel);
}

static void pg_set(struct cpu16 *c, int on);

void cpu16_set_real(struct cpu16 *c, int on) {
    pg_set(c, 0);
    c->real = (uint8_t)(on != 0);
    c->gpm = 0;
    c->vm = 0;
    c->cpl = 0;
    c->gdtr = (struct cpu16_table){ 0, 0xFFFF };   // the tables a 386 holds after reset, until an LGDT or LIDT
    c->idtr = (struct cpu16_table){ 0, 0x03FF };
    for (int s = 0; s < CPU16_SREGS; s++) {
        c->segc[s] = 0;
        c->rm[s].limit = 0xFFFF;
    }
    if (c->jit) jit16_real_limits(c);
    c->fetch_sel = 0;
    c->fetch_host = 0;
    cpu16_desc_changed(c);
}

void cpu16_set_mmio(struct cpu16 *c, int slot, uint32_t lo, uint32_t len) {
    struct cpu16_mmio *m = &c->mmio[slot];
    if (m->lo == lo && m->len == len) return;
    int moved = m->lo != lo || !m->live;              // a live window's blocks read len; its lo they compiled in
    m->lo = lo;
    m->len = len;
    for (int k = 0; k < 4; k++) m->jlen[k] = len ? len + (k < 3 ? 1u << k : 16u) - 1 : 0;
    c->mmio_on = 0;
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) c->mmio_on |= c->mmio[i].len != 0;
    if (moved && c->jit) jit16_flush(c);
}

void cpu16_mmio_live(struct cpu16 *c, int slot, int live) {
    struct cpu16_mmio *m = &c->mmio[slot];
    if (!m->live == !live) return;
    m->live = (uint8_t)!!live;
    if (c->jit) jit16_flush(c);
}

int cpu16_mmio_hit(const struct cpu16 *c, const uint8_t *p, uint32_t len) {
    uint64_t off = (uintptr_t)p - (uintptr_t)c->lin;
    if (off >= c->lin_size) return -1;                    // outside the arena, where no window is
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) {
        const struct cpu16_mmio *m = &c->mmio[i];
        if (m->len && off + len > m->lo && off < (uint64_t)m->lo + m->len) return i;
    }
    return -1;
}

static int mmio_slot_of(const struct cpu16 *c, uint32_t at) {
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++)
        if (at - c->mmio[i].lo < c->mmio[i].len) return i;
    return -1;
}

// The x87 parked for a device's rd and wr (cpu16.h) -- but the 3D card's, integer and SSE code: Glide
// FSTPs each vertex into its registers, and a park and a reload around each cost more than the store.
static void mmio_park(struct cpu16 *c, int slot) {
    if (slot != CPU16_MMIO_3D) cpu16_x87_park(c);
}

uint32_t cpu16_mmio_load(struct cpu16 *c, int slot, const uint8_t *p, unsigned size) {
    const struct cpu16_mmio *m = &c->mmio[slot];
    uint32_t at = (uint32_t)((uintptr_t)p - (uintptr_t)c->lin);
    mmio_park(c, slot);
    if (at - m->lo <= m->len - size) return m->rd(c, at, size);
    cpu16_x87_park(c);                   // into the next window, whose device may be another
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++) {
        int k = mmio_slot_of(c, at + i);
        v |= (k >= 0 ? c->mmio[k].rd(c, at + i, 1) & 0xFF : p[i]) << 8 * i;
    }
    return v;
}

void cpu16_mmio_store(struct cpu16 *c, int slot, uint8_t *p, uint32_t v, unsigned size) {
    const struct cpu16_mmio *m = &c->mmio[slot];
    uint32_t at = (uint32_t)((uintptr_t)p - (uintptr_t)c->lin);
    mmio_park(c, slot);
    if (at - m->lo <= m->len - size) { m->wr(c, at, v, size); return; }
    cpu16_x87_park(c);
    for (unsigned i = 0; i < size; i++) {
        int k = mmio_slot_of(c, at + i);
        if (k >= 0) c->mmio[k].wr(c, at + i, (uint8_t)(v >> 8 * i), 1);
        else p[i] = (uint8_t)(v >> 8 * i);
    }
}

uint8_t *cpu16_phys_ptr(struct cpu16 *c, uint32_t phys, uint32_t len) {
    uint32_t rel = phys - c->lin_origin;
    if (!c->lin || len == 0 || rel >= c->lin_size || c->lin_size - rel < len) return 0;
    return c->lin + rel;
}

// --- paging (cpu16.h's `pg`) ----------------------------------------------------------
//
// A linear address is translated by the 386's two-level walk -- CR3's directory, a table, a 4 KiB
// frame -- and the answer kept in the soft TLB, one entry per (lin >> 12) & (CPU16_TLB - 1). An
// entry keeps what the walk allowed (`perm`): user reads, user writes, ring 0's writes (all of them
// unless CR0.WP, a 486's), and whether D is set already, so the first write after a read walks
// again to set it. A, and D for a write, are set in the tables as a 386 sets them.
//
// An access whose pages are not physically contiguous is gathered into a BOUNCE BUFFER and its
// pointer handed out as any other; one that may be written is copied back at the end of the
// instruction (step()), or sooner when its slot is wanted again. A pool of eight: an instruction
// takes at most a few (MOVS two, a far pointer one), and a REP's repetitions reuse them.

enum { TLB_UR = CPU16_TLB_UR, TLB_UW = CPU16_TLB_UW, TLB_SW = CPU16_TLB_SW, TLB_D = CPU16_TLB_D };
_Static_assert(sizeof(struct cpu16_tlb) == 12 && offsetof(struct cpu16_tlb, frame) == 4 &&
               offsetof(struct cpu16_tlb, perm) == 8, "jit16_x86.c's pg_probe() reads an entry as laid out");
#define PF_ERR 0x80000000u                         // pg_xlate()'s "no": the 386's error code below it

struct bounce { uint8_t *buf; uint32_t cap, len, lin; uint8_t live, back; };
static struct bounce g_bounce[8];
static unsigned g_bounce_next;
unsigned cpu16_bounce_live;

void cpu16_tlb_flush(struct cpu16 *c) {
    memset(c->tlb, 0, sizeof c->tlb);
    cpu16_desc_changed(c);                         // the fetch window and the JIT's jump cache hold translations
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// The walk for `lin`, filling `t`: 0, or PF_ERR | the error code (P set: a protection fault).
static uint32_t pg_walk(struct cpu16 *c, struct cpu16_tlb *t, uint32_t lin, int write, int user) {
    uint32_t err = PF_ERR | (write ? 2u : 0) | (user ? 4u : 0);
    uint8_t *pde = cpu16_phys_ptr(c, (c->cr3 & ~0xFFFu) + (lin >> 22) * 4, 4);
    uint32_t e1 = pde ? le32(pde) : 0;
    if (!(e1 & 1)) return err;
    uint8_t *pte = cpu16_phys_ptr(c, (e1 & ~0xFFFu) + (lin >> 12 & 0x3FF) * 4, 4);
    uint32_t e2 = pte ? le32(pte) : 0;
    if (!(e2 & 1)) return err;
    uint32_t both = e1 & e2;
    uint8_t perm = (uint8_t)((both & 4 ? TLB_UR : 0) | ((both & 6) == 6 ? TLB_UW : 0) |
                             (!(c->cr0 & 0x10000) || (both & 2) ? TLB_SW : 0));
    if (user ? !(perm & TLB_UR) || (write && !(perm & TLB_UW)) : write && !(perm & TLB_SW)) return err | 1;
    if (!(e1 & 0x20)) pde[0] |= 0x20;              // A
    if (!(e2 & 0x20) || (write && !(e2 & 0x40))) pte[0] |= (uint8_t)(0x20 | (write ? 0x40 : 0));   // A, D
    t->page = (lin >> 12) + 1;
    t->frame = e2 & ~0xFFFu;
    t->perm = (uint8_t)(perm | ((e2 & 0x40) || write ? TLB_D : 0));
    return 0;
}

static inline uint32_t pg_xlate(struct cpu16 *c, uint32_t lin, int write, int user, uint32_t *phys) {
    struct cpu16_tlb *t = &c->tlb[(lin >> 12) & (CPU16_TLB - 1)];
    uint8_t need = (uint8_t)(user ? (write ? TLB_UW | TLB_D : TLB_UR) : (write ? TLB_SW | TLB_D : 0));
    if (t->page != (lin >> 12) + 1 || (t->perm & need) != need) {
        uint32_t e = pg_walk(c, t, lin, write, user);
        if (e) return e;
    }
    *phys = t->frame | (lin & 0xFFF);
    return 0;
}

uint32_t cpu16_tlb_fill(struct cpu16 *c, uint32_t lin, uint32_t how) {
    uint32_t phys;
    return pg_xlate(c, lin, how & 1, (how >> 1) & 1, &phys);
}

// #PF at `lin`: CR2 and the error code, for the program's handler (cpu16_gpm_exception()).
static void pg_fault(struct cpu16 *c, uint32_t lin, uint32_t e) {
    if (c->fault) return;
    char why[80];
    snprintf(why, sizeof why, "page fault at linear %08x (%s, %s)", (unsigned)lin, e & 1 ? "protection" : "not present",
             e & 2 ? "write" : "read");
    cpu16_set_fault(c, FAULT_PF, why);
    c->fault_err = (uint16_t)(e & 7);
    c->cr2 = lin;
}

static void bounce_back(struct cpu16 *c, struct bounce *b);

// A bounce still to be written back that holds bytes of [lin, lin+len) goes back first: a REP's next
// repetition, or the C side, reads what the last one stored, not the arena's older bytes.
static void bounce_overlap(struct cpu16 *c, uint32_t lin, uint32_t len) {
    for (unsigned i = 0; i < 8; i++) {
        struct bounce *b = &g_bounce[i];
        if (b->live && b->back && lin - b->lin < b->len + (len - 1) && b->lin - lin < len + (b->len - 1))
            bounce_back(c, b);
    }
}

// [lin, lin+len) through the page tables: a direct pointer when its frames follow each other in the
// arena, else a bounce buffer -- or with `direct`, NULL. A page not present or not allowed raises #PF
// with `faults` (the scratch buffer back), else NULL. Bytes outside the arena read FFh and take no
// store, as a bus with nothing on it.
static uint8_t *pg_span(struct cpu16 *c, uint32_t lin, uint32_t len, int write, int user, int faults, int direct) {
    uint32_t first = 0, done = 0, p = 0;
    int contiguous = 1;
    if (cpu16_bounce_live) bounce_overlap(c, lin, len);
    while (done < len) {
        uint32_t a = lin + done, n = 0x1000 - (a & 0xFFF);
        uint32_t e = pg_xlate(c, a, write, user, &p);
        if (e) {
            if (faults) { pg_fault(c, a, e); return g_dummy; }
            // The host call's own access: the program's, as the instruction it is (V86 mode's at CPL 3).
            if (c->in_bop) pg_fault(c, a, e | (c->vm || c->cpl == 3 ? 4u : 0));
            return 0;
        }
        if (!done) first = p;
        else if (p != first + done) contiguous = 0;
        done += n < len - done ? n : len - done;
    }
    uint8_t *h = contiguous ? cpu16_phys_ptr(c, first, len) : 0;
    if (h || direct) return h;
    struct bounce *b = &g_bounce[g_bounce_next++ & 7];
    if (b->live) bounce_back(c, b);
    if (b->cap < len) {
        uint8_t *nb = realloc(b->buf, len);
        if (!nb) {
            if (faults) cpu16_set_fault(c, FAULT_W16, "no memory for a page-crossing access");
            return faults ? g_dummy : 0;
        }
        b->buf = nb;
        b->cap = len;
    }
    for (done = 0; done < len;) {
        uint32_t a = lin + done, n = 0x1000 - (a & 0xFFF);
        if (n > len - done) n = len - done;
        (void)pg_xlate(c, a, 0, 0, &p);            // in the TLB from the loop above
        uint8_t *src = cpu16_phys_ptr(c, p, n);
        if (src) memcpy(b->buf + done, src, n);
        else memset(b->buf + done, 0xFF, n);
        done += n;
    }
    b->len = len;
    b->lin = lin;
    b->back = (uint8_t)(write || !faults);         // the C side's: written back whatever it did
    b->live = 1;
    cpu16_bounce_live++;
    return b->buf;
}

static void bounce_back(struct cpu16 *c, struct bounce *b) {
    b->live = 0;
    cpu16_bounce_live--;
    if (!b->back || !c->pg) return;
    for (uint32_t done = 0, p = 0; done < b->len;) {
        uint32_t a = b->lin + done, n = 0x1000 - (a & 0xFFF);
        if (n > b->len - done) n = b->len - done;
        uint8_t *dst = pg_xlate(c, a, 0, 0, &p) ? 0 : cpu16_phys_ptr(c, p, n);
        if (dst) {
            if (c->jit_lines) cpu16_jit_store(c, dst, n);
            memcpy(dst, b->buf + done, n);
        }
        done += n;
    }
}

void cpu16_pg_commit(struct cpu16 *c) {
    for (unsigned i = 0; i < 8 && cpu16_bounce_live; i++)
        if (g_bounce[i].live) bounce_back(c, &g_bounce[i]);
}

// The bounce buffers of an instruction that faulted: it changes nothing.
static void pg_drop(void) {
    for (unsigned i = 0; i < 8; i++) g_bounce[i].live = 0;
    cpu16_bounce_live = 0;
}

uint8_t *cpu16_linear_ptr_rw(struct cpu16 *c, uint32_t lin, uint32_t len, int write) {
    if (__builtin_expect(c->pg, 0)) return len ? pg_span(c, lin, len, write, 0, 0, 0) : 0;
    return cpu16_phys_ptr(c, lin, len);
}

uint8_t *cpu16_linear_ptr(struct cpu16 *c, uint32_t lin, uint32_t len) { return cpu16_linear_ptr_rw(c, lin, len, 0); }

int cpu16_touch(struct cpu16 *c, uint32_t lin, uint32_t len, int write) {
    if (!c->pg || !len) return 0;
    for (uint32_t a = lin & ~0xFFFu; a - (lin & ~0xFFFu) < len + (lin & 0xFFF); a += 0x1000) {
        uint32_t p, e = pg_xlate(c, a < lin ? lin : a, write, 0, &p);
        if (e) {
            if (c->in_bop) pg_fault(c, a < lin ? lin : a, e | (c->vm || c->cpl == 3 ? 4u : 0));
            return -1;
        }
    }
    return 0;
}

// An operand of the program's at linear `lin`: the TLB's page when it lies in one, else pg_span().
static inline uint8_t *pg_mem(struct cpu16 *c, uint32_t lin, unsigned size, int write) {
    int user = c->cpl == 3;
    if (__builtin_expect(cpu16_bounce_live != 0, 0)) bounce_overlap(c, lin, size);
    if ((lin & 0xFFF) + size <= 0x1000) {
        uint32_t p = 0, e = pg_xlate(c, lin, write, user, &p);
        if (e) { pg_fault(c, lin, e); return g_dummy; }
        uint8_t *h = cpu16_phys_ptr(c, p, size);
        if (h) return h;
    }
    return pg_span(c, lin, size, write, user, 1, 0);
}

// --- the program's own descriptor tables (gpm, cpu16.h) ----------------------------

// The 8 bytes of `sel`'s entry in the program's GDT, or its LDT (TI), or NULL: past the table's limit,
// no LDT, or outside memory.
static const uint8_t *gpm_entry(struct cpu16 *c, uint16_t sel) {
    uint32_t base = c->gdtr.base, limit = c->gdtr.limit, at = sel & 0xFFF8u;
    if (sel & 4) {
        if (!(c->ldtr & 0xFFFC)) return 0;
        base = c->ldt.lin;
        limit = c->ldt.limit;
    }
    if (at + 7 > limit) return 0;
    uint32_t lin = base + at, p;
    // In one page (a table 8-aligned, as every one is): the TLB's frame, without pg_span()'s walk.
    if (c->pg && (lin & 0xFFF) <= 0xFF8 && !cpu16_bounce_live && !pg_xlate(c, lin, 0, 0, &p)) {
        const uint8_t *h = cpu16_phys_ptr(c, p, 8);
        if (h) return h;
    }
    return cpu16_linear_ptr(c, lin, 8);
}

// A descriptor's base and limit (G applied), and its type byte's S bit and type.
static uint32_t gd_base(const uint8_t *e) { return e[2] | e[3] << 8 | (uint32_t)e[4] << 16 | (uint32_t)e[7] << 24; }
static uint32_t gd_limit(const uint8_t *e) {
    uint32_t l = e[0] | e[1] << 8 | (uint32_t)(e[6] & 0x0F) << 16;
    return e[6] & 0x80 ? l << 12 | 0xFFF : l;
}

// `e` as w16's descriptor, written into `slot`: code or data, D_ABSENT when P is clear, D_FREE (unusable)
// for a system descriptor. Read-only data and execute-only code are not told apart from their full
// kinds; the loads check those bits themselves.
static void gpm_parse(const uint8_t *e, struct cpu16_desc *slot) {
    uint8_t acc = e[5];
    *slot = (struct cpu16_desc){ .lin = gd_base(e), .limit = gd_limit(e), .dpl = (uint8_t)(acc >> 5 & 3),
                                 .flags = (uint8_t)(CPU16_DF_LIN | (e[6] & 0x40 ? CPU16_DF_BIG : 0)) };
    if (!(acc & 0x10)) return;
    int code = acc & 8;
    if (!(acc & 0x80)) { slot->kind = D_ABSENT; slot->flags |= code ? CPU16_DF_CODE : 0; return; }
    slot->kind = code ? D_CODE : D_DATA;
    if (!code && (acc & 4)) slot->flags |= CPU16_DF_DOWN;
    if (code && (acc & 4)) slot->flags |= CPU16_DF_CONF;
}

// `sel` in the program's tables, written into `slot`; NULL for the null selector or one past its table.
static const struct cpu16_desc *gpm_desc(struct cpu16 *c, struct cpu16_desc *slot, uint16_t sel) {
    const uint8_t *e = (sel & 0xFFFC) ? gpm_entry(c, sel) : 0;
    if (!e) return 0;
    gpm_parse(e, slot);
    return slot;
}

int cpu16_linear_base(struct cpu16 *c, uint16_t sel, uint32_t *out) {
    const struct cpu16_desc *d = sel_desc(c, sel);
    if (!d || !c->lin) return -1;
    if (d->flags & CPU16_DF_LIN) { *out = d->lin; return 0; }
    if (!d->base || d->base < c->lin || d->base >= c->lin + c->lin_size) return -1;
    *out = c->lin_origin + (uint32_t)(d->base - c->lin);
    return 0;
}

void cpu16_set_linear_base(struct cpu16 *c, uint16_t sel, uint32_t lin) {
    unsigned i = cpu16_index(sel);
    if (i == 0 || i >= CPU16_MAX_DESC) return;
    c->desc[i].lin = lin;
    c->desc[i].flags |= CPU16_DF_LIN;
    c->desc[i].base = 0;
    cpu16_desc_changed(c);
}

// The host bytes of [off, off+size) in a data or code segment, or NULL: past
// its limit, or (a linear one) outside the arena. A linear base wraps modulo
// 2^32 as a 386's did -- a flat selector reaches below its base with a large
// offset -- and the arena bounds what it can reach.
static uint8_t *seg_bytes(struct cpu16 *c, const struct cpu16_desc *d, uint32_t off, uint32_t size, int write) {
    if (!cpu16_fits(d, off, size)) return 0;
    if (d->flags & CPU16_DF_LIN) return cpu16_linear_ptr_rw(c, d->lin + off, size, write);
    return d->base ? d->base + off : 0;
}

// A segment register's descriptor, found again only when the register's value changed (cpu16.h's
// descriptor cache). The entry itself is read live by every access.
static inline const struct cpu16_desc *seg_desc(struct cpu16 *c, int s) {
    uint16_t sel = c->sreg[s];
    if (c->segc_sel[s] != sel || !c->segc[s]) {
        c->segc[s] = c->real ? rm_fill(c, &c->rm[s], sel) : c->gpm ? gpm_desc(c, &c->rm[s], sel) : desc_of(c, sel);
        c->segc_sel[s] = sel;
        if (c->gpm) cpu16_desc_changed(c);         // not a load (gpm_hidden()): nothing saw it change
    }
    return c->segc[s];
}

static uint8_t *mem_slow(struct cpu16 *c, int s, const struct cpu16_desc *d, uint32_t off, unsigned size, int write);

// May the program store through d? Data, or a code selector of `desc` when the DOS host allows it
// (cpu16.h's code_writes). Asked only once the fast paths said no, so they keep the 386's rule.
static int writable(const struct cpu16 *c, const struct cpu16_desc *d) {
    return d->kind == D_DATA || (d->kind == D_CODE && c->code_writes && !c->real && !c->gpm);
}

// A store is about to land at p: the JIT's translations of those bytes go first (cpu16.h).
static inline void jit_store(struct cpu16 *c, const uint8_t *p, unsigned size) {
    size_t rel = (size_t)(p - c->lin);
    if (rel < c->lin_size &&
        (c->jit_lines[rel >> CPU16_JIT_LINE] | c->jit_lines[(rel + size - 1) >> CPU16_JIT_LINE]))
        cpu16_jit_store(c, p, size);
}

// A checked pointer to `size` bytes at sreg:off. On failure: the fault
// is set and a scratch buffer comes back, so the caller need not check.
// The common case -- a data or code segment, in its limit -- answers here;
// anything else, a fault included, is mem_slow()'s.
static inline uint8_t *mem(struct cpu16 *c, int s, uint32_t off, unsigned size, int write) {
    const struct cpu16_desc *d = seg_desc(c, s);
    uint8_t *p = 0;
    if (d && (d->kind == D_DATA || (d->kind == D_CODE && !write)) && cpu16_fits(d, off, size)) {
        if (!(d->flags & CPU16_DF_LIN)) {
            p = d->base ? d->base + off : 0;
        } else if (__builtin_expect(c->pg, 0)) {
            p = pg_mem(c, d->lin + off, size, write);
        } else {
            uint32_t rel = d->lin + off - c->lin_origin;
            if (c->lin && rel < c->lin_size && c->lin_size - rel >= size) p = c->lin + rel;
        }
    }
    if (!p) p = mem_slow(c, s, d, off, size, write);
    // AN INSTRUCTION THAT FAULTED CHANGES NOTHING: one whose fetch or operand already failed runs
    // on through its decoding on scratch bytes, so its stores go to the scratch buffer too.
    if (write && __builtin_expect(c->fault != 0, 0)) return g_dummy;
    if (write && c->jit_lines) jit_store(c, p, size);
    return p;
}

static uint8_t *mem_slow(struct cpu16 *c, int s, const struct cpu16_desc *d, uint32_t off, unsigned size, int write) {
    int kind = s == S_SS ? FAULT_SS : FAULT_GP;
    if (!d || (!d->base && !(d->flags & CPU16_DF_LIN))) {
        cpu16_set_fault(c, kind, "memory access through a null or unusable selector");
        return g_dummy;
    }
    if (write && !writable(c, d)) {
        cpu16_set_fault(c, kind, "write to a code segment");
        return g_dummy;
    }
    if (d->kind != D_DATA && d->kind != D_CODE) {
        cpu16_set_fault(c, kind, "data access through a call gate selector");
        return g_dummy;
    }
    uint8_t *p = seg_bytes(c, d, off, size, write);
    if (!p) {
        char why[96];
        if (!cpu16_fits(d, off, size)) {
            if (!(d->flags & CPU16_DF_DOWN))
                snprintf(why, sizeof why, "offset %04x+%u past the segment limit %04x", (unsigned)off, size,
                         (unsigned)d->limit);
            else if (!(d->flags & CPU16_DF_LIN))
                snprintf(why, sizeof why, "an expand-down segment over w16's own buffer, which w16 does not run");
            else
                snprintf(why, sizeof why, "offset %04x+%u at or below the expand-down segment's limit %04x",
                         (unsigned)off, size, (unsigned)d->limit);
            cpu16_set_fault(c, kind, why);
            c->fault_limit = 1;
            return g_dummy;
        }
        else
            snprintf(why, sizeof why, "linear address %08x outside w16's memory", (unsigned)(d->lin + off));
        cpu16_set_fault(c, kind, why);
        return g_dummy;
    }
    return p;
}

uint8_t *cpu16_ptr32(struct cpu16 *c, uint16_t sel, uint32_t off, uint32_t len, int write) {
    const struct cpu16_desc *d = sel_desc(c, sel);
    uint8_t *p = d && (d->kind == D_DATA || (d->kind == D_CODE && (!write || writable(c, d)))) && len
                 ? seg_bytes(c, d, off, len, write) : 0;
    if (!p) cpu16_set_fault(c, FAULT_API, c->real ? "a DOS call was passed a bad pointer"
                                                  : "a Windows call was passed a bad pointer");
    else if (write && c->jit_lines) cpu16_jit_store(c, p, len);   // every C-side write into the program's memory
    return p;
}

uint8_t *cpu16_ptr_sreg(struct cpu16 *c, int s, uint32_t off, uint32_t len, int write) {
    const struct cpu16_desc *d = seg_desc(c, s);
    uint8_t *p = d && (d->kind == D_DATA || (d->kind == D_CODE && (!write || writable(c, d)))) && len
                 ? seg_bytes(c, d, off, len, write) : 0;
    if (!p) cpu16_set_fault(c, FAULT_API, c->real || c->gpm ? "a DOS program's x87 operand is past its segment"
                                                         : "a Windows program's x87 operand is past its segment");
    else if (write && c->jit_lines) cpu16_jit_store(c, p, len);
    return p;
}

void (*cpu16_gpm_trace)(struct cpu16 *c, uint8_t n, int soft, int err);

const uint8_t *cpu16_peek_lin(struct cpu16 *c, uint32_t lin, uint32_t len) {
    if (!len || (lin & 0xFFF) + len > 0x1000) return 0;
    if (!c->pg) return cpu16_phys_ptr(c, lin, len);
    const uint8_t *pde = cpu16_phys_ptr(c, (c->cr3 & ~0xFFFu) + (lin >> 22) * 4, 4);
    if (!pde || !(le32(pde) & 1)) return 0;
    const uint8_t *pte = cpu16_phys_ptr(c, (le32(pde) & ~0xFFFu) + (lin >> 12 & 0x3FF) * 4, 4);
    if (!pte || !(le32(pte) & 1)) return 0;
    return cpu16_phys_ptr(c, (le32(pte) & ~0xFFFu) | (lin & 0xFFF), len);
}

const uint8_t *cpu16_peek_sreg(struct cpu16 *c, int s, uint32_t off, uint32_t len) {
    const struct cpu16_desc *d = seg_desc(c, s);
    return d && (d->kind == D_DATA || d->kind == D_CODE) && len ? seg_bytes(c, d, off, len, 0) : 0;
}

uint32_t cpu16_room(struct cpu16 *c, uint16_t sel, uint32_t off, int write) {
    const struct cpu16_desc *d = sel_desc(c, sel);
    if (!d || !(d->kind == D_DATA || (d->kind == D_CODE && (!write || writable(c, d)))) || !cpu16_fits(d, off, 1))
        return 0;
    uint64_t room = (uint64_t)cpu16_top(d) - off + 1;
    if (d->flags & CPU16_DF_LIN) {               // a flat DPMI limit reaches past the arena: stop where it does
        uint32_t rel = d->lin + off - c->lin_origin;
        if (!c->lin || rel >= c->lin_size) return 0;
        if (room > c->lin_size - rel) room = c->lin_size - rel;
    } else if (!d->base) {
        return 0;
    }
    return room > UINT32_MAX ? UINT32_MAX : (uint32_t)room;
}

// --- the JIT's view (cpu16.h) ---------------------------------------------------

const struct cpu16_desc *cpu16_seg(struct cpu16 *c, int s) { return seg_desc(c, s); }
const struct cpu16_desc *cpu16_desc_of(struct cpu16 *c, uint16_t sel) { return desc_of(c, sel); }

uint8_t *cpu16_ptr(struct cpu16 *c, uint16_t sel, uint16_t off, uint32_t len, int write) {
    return cpu16_ptr32(c, sel, off, len, write);   // a huge block's limit reaches its end
}

int cpu16_str(struct cpu16 *c, uint16_t sel, uint16_t off, char *out, unsigned cap) {
    const struct cpu16_desc *d = sel_desc(c, sel);
    if (!d || (d->kind != D_DATA && d->kind != D_CODE)) return -1;
    unsigned n = 0;
    for (uint32_t o = off; o <= cpu16_top(d); o++) {
        const uint8_t *p = seg_bytes(c, d, o, 1, 0);
        if (!p) return -1;
        char ch = (char)*p;
        if (!ch) { out[n] = 0; return (int)n; }
        if (n + 1 < cap) out[n++] = ch;
    }
    return -1;    // runs off the end of its segment
}

// A device window's slot for an access of `size` at `p` (cpu16.h's mmio[]), or -1: none open there.
static inline int mmio_of(const struct cpu16 *c, const uint8_t *p, unsigned size) {
    return __builtin_expect(c->mmio_on != 0, 0) ? cpu16_mmio_hit(c, p, size) : -1;
}

static uint8_t rd8(struct cpu16 *c, int s, uint32_t off) {
    uint8_t *p = mem(c, s, off, 1, 0);
    int k = mmio_of(c, p, 1);
    return k >= 0 ? (uint8_t)cpu16_mmio_load(c, k, p, 1) : *p;
}
static uint16_t rd16(struct cpu16 *c, int s, uint32_t off) {
    uint8_t *p = mem(c, s, off, 2, 0);
    int k = mmio_of(c, p, 2);
    if (k >= 0) return (uint16_t)cpu16_mmio_load(c, k, p, 2);
    return (uint16_t)(p[0] | p[1] << 8);
}
static uint32_t rd32(struct cpu16 *c, int s, uint32_t off) {
    uint8_t *p = mem(c, s, off, 4, 0);
    int k = mmio_of(c, p, 4);
    if (k >= 0) return cpu16_mmio_load(c, k, p, 4);
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void wr8(struct cpu16 *c, int s, uint32_t off, uint8_t v) {
    uint8_t *p = mem(c, s, off, 1, 1);
    int k = mmio_of(c, p, 1);
    if (k >= 0) cpu16_mmio_store(c, k, p, v, 1);
    else *p = v;
}
static void wr16(struct cpu16 *c, int s, uint32_t off, uint16_t v) {
    uint8_t *p = mem(c, s, off, 2, 1);
    int k = mmio_of(c, p, 2);
    if (k >= 0) { cpu16_mmio_store(c, k, p, v, 2); return; }
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void wr32(struct cpu16 *c, int s, uint32_t off, uint32_t v) {
    uint8_t *p = mem(c, s, off, 4, 1);
    int k = mmio_of(c, p, 4);
    if (k >= 0) { cpu16_mmio_store(c, k, p, v, 4); return; }
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i);
}
static uint32_t rdw(struct cpu16 *c, int s, uint32_t off, int w) {
    return w == 2 ? rd32(c, s, off) : w ? rd16(c, s, off) : rd8(c, s, off);
}
static void wrw(struct cpu16 *c, int s, uint32_t off, int w, uint32_t v) {
    if (w == 2) wr32(c, s, off, v);
    else if (w) wr16(c, s, off, (uint16_t)v);
    else wr8(c, s, off, (uint8_t)v);
}

// The stack pointer as SS's B bit has it: ESP in a 32-bit stack segment, SP
// (its high word kept) in a 16-bit one.
static int ss_big(struct cpu16 *c) {
    const struct cpu16_desc *d = seg_desc(c, S_SS);
    return d && (d->flags & CPU16_DF_BIG);
}
static uint32_t sp_get(struct cpu16 *c) {
    return ss_big(c) ? c->r[R_SP].e : c->r[R_SP].w;
}
static void sp_set(struct cpu16 *c, uint32_t v) {
    if (ss_big(c)) c->r[R_SP].e = v;
    else c->r[R_SP].w = (uint16_t)v;
}
static void sp_add(struct cpu16 *c, int32_t d) { sp_set(c, sp_get(c) + (uint32_t)d); }

// n writable bytes at SS:sp, nothing written: 0 with the stack fault set.
static int enter_room(struct cpu16 *c, uint32_t sp, unsigned n) {
    const struct cpu16_desc *d = seg_desc(c, S_SS);
    if (d && d->kind == D_DATA && cpu16_fits(d, sp, n)) return 1;
    (void)mem_slow(c, S_SS, d, sp, n, 1);
    return !c->fault;
}

void cpu16_push(struct cpu16 *c, uint16_t v) {
    sp_add(c, -2);
    wr16(c, S_SS, sp_get(c), v);
}

uint16_t cpu16_pop(struct cpu16 *c) {
    uint16_t v = rd16(c, S_SS, sp_get(c));
    sp_add(c, 2);
    return v;
}

static void push32(struct cpu16 *c, uint32_t v) {
    sp_add(c, -4);
    wr32(c, S_SS, sp_get(c), v);
}

static uint32_t pop32(struct cpu16 *c) {
    uint32_t v = rd32(c, S_SS, sp_get(c));
    sp_add(c, 4);
    return v;
}

void cpu16_push32(struct cpu16 *c, uint32_t v) { push32(c, v); }
uint32_t cpu16_pop32(struct cpu16 *c) { return pop32(c); }

// A push or pop of an operand's size: a word, or a dword under 66.
static void pushw(struct cpu16 *c, int w, uint32_t v) {
    if (w == 2) push32(c, v);
    else cpu16_push(c, (uint16_t)v);
}

// A segment register pushed as four bytes has zeros above the selector, as a Pentium writes it. The SDM
// also lets a CPU leave the slot's high word as it was.
static void push_sreg(struct cpu16 *c, int w, uint16_t sel) { pushw(c, w, sel); }
static uint32_t popw(struct cpu16 *c, int w) { return w == 2 ? pop32(c) : cpu16_pop(c); }

uint16_t cpu16_arg(struct cpu16 *c, unsigned byte_off) {
    uint32_t at = sp_get(c) + 4 + byte_off;
    return rd16(c, S_SS, ss_big(c) ? at : (uint16_t)at);
}

// IP advances as CS's D bit says: 16 bits wrap, 32 do not.
static void ip_add(struct cpu16 *c, unsigned n) { c->ip = c->cs32 ? c->ip + n : (uint16_t)(c->ip + n); }

// CS's fetch window (cpu16.h): the offsets [fetch_lo, fetch_lo + fetch_n] whose bytes are
// fetch_host[0..fetch_n], inside the segment's limit and (a linear one) the arena. Outside it a
// fetch goes the checked way, mem(), and faults as it always did. Built at the start of an
// instruction whenever CS or a descriptor changed; CS's D bit comes with it.
static void fetch_window(struct cpu16 *c) {
    // The program's own protected mode reads the hidden descriptor too: right after PE is set, CS is
    // still real mode's until a far JMP loads it.
    const struct cpu16_desc *d = c->real || c->gpm ? seg_desc(c, S_CS) : desc_of(c, c->sreg[S_CS]);
    c->fetch_sel = c->sreg[S_CS];
    c->fetch_gen = c->desc_gen;
    c->fetch_host = 0;
    c->cs32 = d && (d->flags & CPU16_DF_BIG);
    if (!d || (d->kind != D_CODE && !c->real && !c->gpm)) return;
    if (!(d->flags & CPU16_DF_LIN)) {
        if (!d->base) return;
        c->fetch_host = d->base;
        c->fetch_lo = 0;
        c->fetch_n = d->limit;
        return;
    }
    if (!c->lin) return;
    if (c->pg) {                                       // paging: the page IP is in, inside the limit
        uint32_t lin = d->lin + c->ip, p = 0;
        if (c->ip > d->limit || pg_xlate(c, lin, 0, c->cpl == 3, &p)) return;   // mem() raises it
        uint32_t lo = c->ip - (lin & 0xFFF), skip = 0;
        if (lo > c->ip) { skip = (uint32_t)0 - lo; lo = 0; }   // the page starts below offset 0
        uint64_t hi = (uint64_t)lo + 0xFFF - skip;
        if (hi > d->limit) hi = d->limit;
        uint8_t *h = cpu16_phys_ptr(c, (p & ~0xFFFu) + skip, (uint32_t)(hi - lo) + 1);
        if (!h) return;
        c->fetch_host = h;
        c->fetch_lo = lo;
        c->fetch_n = (uint32_t)(hi - lo);
        return;
    }
    uint32_t rel0 = d->lin - c->lin_origin;            // the arena byte offset 0 lands on, modulo 2^32
    uint32_t lo = rel0 < c->lin_size ? 0 : (uint32_t)0 - rel0;   // the first offset inside the arena
    if (lo > d->limit) return;
    uint64_t hi = (uint64_t)lo + (rel0 < c->lin_size ? c->lin_size - rel0 : c->lin_size) - 1;
    if (hi > d->limit) hi = d->limit;
    c->fetch_host = c->lin + (rel0 < c->lin_size ? rel0 : 0);
    c->fetch_lo = lo;
    c->fetch_n = (uint32_t)(hi - lo);
}

static inline uint8_t fetch8(struct cpu16 *c) {
    uint32_t k = c->ip - c->fetch_lo;
    uint8_t v = c->fetch_host && k <= c->fetch_n ? c->fetch_host[k] : rd8(c, S_CS, c->ip);
    ip_add(c, 1);
    return v;
}

static inline uint16_t fetch16(struct cpu16 *c) {
    uint32_t k = c->ip - c->fetch_lo;
    uint16_t v;
    if (c->fetch_host && (uint64_t)k + 1 <= c->fetch_n) v = (uint16_t)(c->fetch_host[k] | c->fetch_host[k + 1] << 8);
    else v = rd16(c, S_CS, c->ip);
    ip_add(c, 2);
    return v;
}

static inline uint32_t fetch32(struct cpu16 *c) {
    uint32_t k = c->ip - c->fetch_lo;
    uint32_t v;
    if (c->fetch_host && (uint64_t)k + 3 <= c->fetch_n) memcpy(&v, c->fetch_host + k, 4);
    else v = rd32(c, S_CS, c->ip);
    ip_add(c, 4);
    return v;
}

static uint32_t fetchw(struct cpu16 *c, int w) { return w == 2 ? fetch32(c) : w ? fetch16(c) : fetch8(c); }

const uint8_t *cpu16_code_at(struct cpu16 *c, uint32_t ip, uint32_t *avail) {
    // Under paging the window is one page, IP's: a jump to another leaves it behind until the next fetch.
    if (c->fetch_sel != c->sreg[S_CS] || c->fetch_gen != c->desc_gen ||
        (c->pg && ip == c->ip && ip - c->fetch_lo > c->fetch_n))
        fetch_window(c);
    uint32_t k = ip - c->fetch_lo;
    if (!c->fetch_host || k > c->fetch_n) { *avail = 0; return 0; }
    *avail = c->fetch_n - k + 1;
    return c->fetch_host + k;
}

// A fault with the 386's error code (a selector, or 0) for the program's own handler to read.
static void fault_err(struct cpu16 *c, int kind, uint16_t err, const char *why) {
    if (c->fault) return;
    cpu16_set_fault(c, kind, why);
    c->fault_err = err;
}

// A HIDDEN DESCRIPTOR THAT CHANGED bumps desc_gen. Translated code and its caches (jit16.c's guard_ok(),
// jc_get(), jseg_sync(), the fetch window) trust a selector they saw while desc_gen stands, and the
// program's tables change by its own stores, which tell nobody: one selector value reloaded after its
// entry was rewritten names a new segment with nothing else to say so. Register `s` was `was_sel` and
// `was`; the JIT bumps only for a selector naming another descriptor than before (jit16_seg_loaded());
// without it, at any change of the register's own.
static void gpm_hidden(struct cpu16 *c, int s, uint16_t was_sel, const struct cpu16_desc *was) {
    if (c->jit) jit16_seg_loaded(c, s, was_sel, was);
    else if (!cpu16_same_hidden(was, &c->rm[s])) cpu16_desc_changed(c);
}

// `e`, `sel`'s entry, into register `s` as `sel` -- the 386's checks passed. With the JIT the memo may
// answer for the parse and what follows it (jit16.c, "THE GPM MEMO"); the entry was read either way.
static void gpm_take(struct cpu16 *c, int s, const uint8_t *e, uint16_t sel) {
    if (!c->jit || !jit16_gpm_hit(c, s, sel, e)) {
        struct cpu16_desc was = c->rm[s];
        uint16_t was_sel = c->sreg[s];
        gpm_parse(e, &c->rm[s]);
        c->sreg[s] = sel;
        c->segc[s] = &c->rm[s];
        c->segc_sel[s] = sel;
        gpm_hidden(c, s, was_sel, &was);
        if (c->jit) jit16_gpm_put(c, s, e);
        return;
    }
    c->sreg[s] = sel;
    c->segc[s] = &c->rm[s];
    c->segc_sel[s] = sel;
}

// The null selector `sel` (0 to 3) into a data segment register of the program's own protected mode.
static void gpm_null(struct cpu16 *c, int s, uint16_t sel) {
    struct cpu16_desc was = c->rm[s];
    uint16_t was_sel = c->sreg[s];
    c->sreg[s] = sel;
    c->rm[s].kind = D_FREE;                        // unusable; its base and limit stay, as a 386's cache
    c->rm[s].flags = 0;                            // keeps them for real mode's next load
    c->rm[s].base = 0;
    c->segc[s] = &c->rm[s];
    c->segc_sel[s] = sel;
    gpm_hidden(c, s, was_sel, &was);
}

// A segment load in the program's own protected mode: its table's entry read into the register's hidden
// descriptor now, checked as a 386 checks it -- SS at exactly CPL, data and readable code no more
// privileged than CPL and the selector's RPL (conforming code is readable from any level).
// QUIET: a load that would fault changes nothing and raises nothing (-1), for translated code to leave
// before the instruction and the interpreter to raise it (cpu16_gpm_sreg()).
static int gpm_load_q(struct cpu16 *c, int s, uint16_t sel, int quiet) {
    char why[80];
    if (!(sel & 0xFFFC)) {                         // the null selector: legal until used, but never in SS
        if (s == S_SS) { if (!quiet) fault_err(c, FAULT_GP, 0, "loading the null selector into SS"); return -1; }
        gpm_null(c, s, sel);
        return 0;
    }
    const uint8_t *e = gpm_entry(c, sel);
    uint8_t acc = e ? e[5] : 0;
    int code = acc & 8, ok = e && (acc & 0x10) && (s == S_SS ? !code && (acc & 2) : !code || (acc & 2));
    unsigned dpl = acc >> 5 & 3, rpl = sel & 3, eff = rpl > c->cpl ? rpl : c->cpl;
    if (quiet && (!ok || (s == S_SS ? rpl != c->cpl || dpl != c->cpl : !(code && (acc & 4)) && dpl < eff) ||
                  !(acc & 0x80)))
        return -1;
    if (!ok) {
        snprintf(why, sizeof why, "loading selector %04x into a segment register", sel);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return -1;
    }
    if (s == S_SS ? rpl != c->cpl || dpl != c->cpl : !(code && (acc & 4)) && dpl < eff) {
        snprintf(why, sizeof why, "loading selector %04x (DPL %u) into a segment register at CPL %u", sel, dpl, c->cpl);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return -1;
    }
    if (!(acc & 0x80)) {
        snprintf(why, sizeof why, "selector %04x is not present", sel);
        fault_err(c, s == S_SS ? FAULT_SS : FAULT_NP, sel & 0xFFFC, why);
        return -1;
    }
    gpm_take(c, s, e, sel);
    if (s == S_SS) c->trap_skip = 1;
    return 0;
}

static int gpm_load(struct cpu16 *c, int s, uint16_t sel) { return gpm_load_q(c, s, sel, 0); }

int cpu16_gpm_sreg(struct cpu16 *c, int s, uint16_t sel) { return gpm_load_q(c, s, sel, 1); }

int cpu16_pm_sreg_to(struct cpu16 *c, int s, uint16_t sel) {
    const struct cpu16_desc *d = desc_of(c, sel);
    if (cpu16_index(sel) == 0 && s != S_SS) return sel;   // the null selector: legal until used
    unsigned ix = cpu16_index(sel);
    if (!d && c->freed_null && s != S_SS && (sel & 7) == 7 && ix < CPU16_MAX_DESC && c->desc[ix].kind == D_FREE)
        return 0;                                  // a client's own stale copy, popped after it freed it
    if (!d || d->kind == D_ABSENT || (s == S_SS && d->kind != D_DATA)) return -1;
    return sel;
}

int cpu16_load_sreg(struct cpu16 *c, int s, uint16_t sel) {
    if (s == S_CS) { cpu16_set_fault(c, FAULT_UD, "mov to CS"); return -1; }
    if (c->real) {                                 // any paragraph: its base now, its limit kept (rm_fill())
        c->sreg[s] = sel;
        c->segc[s] = rm_fill(c, &c->rm[s], sel);   // AT THE LOAD: a base left by protected mode (unreal
        c->segc_sel[s] = sel;                      // mode's) goes even when the value is the same
        if (s == S_SS) c->trap_skip = 1;           // no single-step trap between SS and SP's loads
        return 0;
    }
    if (c->gpm) return gpm_load(c, s, sel);
    int to = cpu16_pm_sreg_to(c, s, sel);
    if (to >= 0) {
        c->sreg[s] = (uint16_t)to;
        return 0;
    }
    const struct cpu16_desc *d = desc_of(c, sel);
    if (d && d->kind == D_ABSENT) {
        char why[64];
        snprintf(why, sizeof why, "selector %04x is not present", sel);
        if (!c->fault) {                               // a fault already raised keeps its own error code
            cpu16_set_fault(c, s == S_SS ? FAULT_SS : FAULT_NP, why);
            c->fault_err = sel & 0xFFFC;
        }
        return -1;
    }
    if (!d || (s == S_SS && d->kind != D_DATA)) {
        char why[64];
        snprintf(why, sizeof why, "loading selector %04x into a segment register", sel);
        cpu16_set_fault(c, s == S_SS ? FAULT_SS : FAULT_GP, why);
        return -1;
    }
    c->sreg[s] = sel;
    return 0;
}

// --- registers and flags ------------------------------------------------

static uint32_t wmask(int w) { return w == 2 ? 0xFFFFFFFFu : w ? 0xFFFFu : 0xFFu; }
static uint32_t wsign(int w) { return w == 2 ? 0x80000000u : w ? 0x8000u : 0x80u; }
static unsigned wbits(int w) { return w == 2 ? 32 : w ? 16 : 8; }
// An instruction's operand size from its W bit: a byte, else a word or (66) a dword.
static int osz(const struct insn *in, int wbit) { return wbit ? 1 + in->o32 : 0; }

static uint8_t get8(struct cpu16 *c, int r) {
    return r < 4 ? (uint8_t)c->r[r].w : (uint8_t)(c->r[r - 4].w >> 8);
}

static void set8(struct cpu16 *c, int r, uint8_t v) {
    if (r < 4) c->r[r].w = (uint16_t)((c->r[r].w & 0xFF00) | v);
    else c->r[r - 4].w = (uint16_t)((c->r[r - 4].w & 0x00FF) | v << 8);
}

static uint32_t get32(struct cpu16 *c, int r) { return c->r[r].e; }
static void set32(struct cpu16 *c, int r, uint32_t v) { c->r[r].e = v; }

static uint32_t reg_get(struct cpu16 *c, int r, int w) { return w == 2 ? get32(c, r) : w ? c->r[r].w : get8(c, r); }
static void reg_set(struct cpu16 *c, int r, int w, uint32_t v) {
    if (w == 2) set32(c, r, v);
    else if (w) c->r[r].w = (uint16_t)v;
    else set8(c, r, (uint8_t)v);
}

// PF for each low byte: set for an even number of ones.
static const uint8_t PARITY[256] = {
#define P2(n) n, n ^ F_PF, n ^ F_PF, n
#define P4(n) P2(n), P2(n ^ F_PF), P2(n ^ F_PF), P2(n)
#define P6(n) P4(n), P4(n ^ F_PF), P4(n ^ F_PF), P4(n)
    P6(F_PF), P6(0), P6(0), P6(F_PF)
#undef P2
#undef P4
#undef P6
};

static inline void setf(struct cpu16 *c, uint16_t f, int on) {
    c->flags = (uint16_t)((c->flags & ~f) | (on ? f : 0));
}

// ZF SF PF from a result, in one store.
static inline void szp(struct cpu16 *c, uint32_t v, int w) {
    uint16_t f = (uint16_t)(c->flags & ~(F_ZF | F_SF | F_PF));
    if (!(v & wmask(w))) f |= F_ZF;
    if (v & wsign(w)) f |= F_SF;
    c->flags = (uint16_t)(f | PARITY[v & 0xFF]);
}

// The eight ALU ops of 00-3F and group 1: add or adc sbb and sub xor cmp.
// The six arithmetic flags are made together and stored once.
static uint32_t alu(struct cpu16 *c, int op, uint32_t a, uint32_t b, int w) {
    uint32_t mask = wmask(w), sign = wsign(w);
    uint64_t r;
    uint32_t cf = c->flags & F_CF ? 1 : 0;
    uint16_t f = 0;
    a &= mask;
    b &= mask;
    switch (op) {
    case 0: case 2:                                       // add, adc
        if (op == 0) cf = 0;
        r = (uint64_t)a + b + cf;
        if (r > mask) f |= F_CF;
        if ((a ^ (uint32_t)r) & (b ^ (uint32_t)r) & sign) f |= F_OF;
        if ((a ^ b ^ (uint32_t)r) & 0x10) f |= F_AF;
        break;
    case 3: case 5: case 7:                               // sbb, sub, cmp
        if (op != 3) cf = 0;
        r = (uint64_t)a - b - cf;
        if ((uint64_t)a < (uint64_t)b + cf) f |= F_CF;
        if ((a ^ b) & (a ^ (uint32_t)r) & sign) f |= F_OF;
        if ((a ^ b ^ (uint32_t)r) & 0x10) f |= F_AF;
        break;
    default:                                              // or, and, xor
        r = op == 1 ? (a | b) : op == 4 ? (a & b) : (a ^ b);
        break;
    }
    uint32_t v = (uint32_t)r & mask;
    if (!v) f |= F_ZF;
    if (v & sign) f |= F_SF;
    c->flags = (uint16_t)((c->flags & ~(F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF)) | f | PARITY[v & 0xFF]);
    return v;
}

static uint32_t incdec(struct cpu16 *c, uint32_t a, int dec, int w) {
    uint16_t keep = c->flags & F_CF;
    uint32_t r = alu(c, dec ? 5 : 0, a, 1, w);
    c->flags = (uint16_t)((c->flags & ~F_CF) | keep);
    return r;
}

// Group 2: rol ror rcl rcr shl shr sal sar, by `count` (already masked).
static uint32_t shift(struct cpu16 *c, int op, uint32_t a, unsigned count, int w) {
    unsigned bits = wbits(w);
    uint64_t mask = wmask(w), sign = wsign(w);
    uint64_t v = a & mask;
    if (count == 0) return (uint32_t)v;
    int cf = c->flags & F_CF ? 1 : 0;
    switch (op) {
    case 0:                                               // rol
        for (unsigned i = 0; i < count; i++) { cf = (v & sign) != 0; v = ((v << 1) | (uint64_t)cf) & mask; }
        setf(c, F_CF, cf);
        setf(c, F_OF, ((v & sign) != 0) ^ cf);
        return (uint32_t)v;
    case 1:                                               // ror
        for (unsigned i = 0; i < count; i++) { cf = v & 1; v = (v >> 1) | (cf ? sign : 0); }
        setf(c, F_CF, cf);
        setf(c, F_OF, ((v ^ (v << 1)) & sign) != 0);
        return (uint32_t)v;
    case 2:                                               // rcl
        for (unsigned i = 0; i < count % (bits + 1); i++) {
            int out = (v & sign) != 0;
            v = ((v << 1) | (uint64_t)cf) & mask;
            cf = out;
        }
        setf(c, F_CF, cf);
        setf(c, F_OF, ((v & sign) != 0) ^ cf);
        return (uint32_t)v;
    case 3:                                               // rcr
        setf(c, F_OF, ((v & sign) != 0) ^ cf);
        for (unsigned i = 0; i < count % (bits + 1); i++) {
            int out = v & 1;
            v = (v >> 1) | (cf ? sign : 0);
            cf = out;
        }
        setf(c, F_CF, cf);
        return (uint32_t)v;
    case 4: case 6:                                       // shl, sal
        cf = count <= bits ? (v >> (bits - count)) & 1 : 0;
        v = count < 64 ? (v << count) & mask : 0;
        setf(c, F_CF, cf);
        setf(c, F_OF, ((v & sign) != 0) ^ cf);
        break;
    case 5:                                               // shr
        cf = count <= bits ? (v >> (count - 1)) & 1 : 0;
        setf(c, F_OF, (a & sign) != 0);
        v = count < 64 ? v >> count : 0;
        setf(c, F_CF, cf);
        break;
    default: {                                            // sar
        int64_t sv = w == 2 ? (int32_t)v : w ? (int16_t)v : (int8_t)v;
        unsigned n = count > bits ? bits : count;
        cf = (sv >> (n - 1)) & 1;
        sv >>= n;
        v = (uint64_t)sv & mask;
        setf(c, F_CF, cf);
        setf(c, F_OF, 0);
        break;
    }
    }
    setf(c, F_AF, 0);
    szp(c, (uint32_t)v, w);
    return (uint32_t)v;
}

// SHLD and SHRD: `dst` shifted by `count` (masked to 5 bits), the bits
// coming in from `src`. A word shifted past 16 is undefined on a 386.
static uint32_t dshift(struct cpu16 *c, int right, uint32_t dst, uint32_t src, unsigned count, int w) {
    unsigned bits = wbits(w);
    uint32_t mask = wmask(w);
    dst &= mask;
    src &= mask;
    if (count == 0) return dst;
    uint64_t r;
    int cf;
    if (right) {
        uint64_t cat = (uint64_t)src << bits | dst;
        r = (cat >> count) & mask;
        cf = (int)((cat >> (count - 1)) & 1);
    } else {
        uint64_t cat = (uint64_t)dst << bits | src;
        r = ((cat << count) >> bits) & mask;
        cf = (int)((cat >> (2 * bits - count)) & 1);
    }
    setf(c, F_CF, cf);
    setf(c, F_OF, ((r ^ dst) & wsign(w)) != 0);
    setf(c, F_AF, 0);
    szp(c, (uint32_t)r, w);
    return (uint32_t)r;
}

// --- operands -----------------------------------------------------------

// The 386's 32-bit addressing: [reg], [disp32], or a SIB byte's base +
// index << scale; EBP or ESP as the base means SS.
static uint32_t modrm32(struct cpu16 *c, struct modrm *m, int *bp) {
    uint32_t off;
    *bp = 0;
    if (m->rm == 4) {
        uint8_t sib = fetch8(c);
        unsigned scale = sib >> 6, index = (sib >> 3) & 7, base = sib & 7;
        off = index != 4 ? get32(c, (int)index) << scale : 0;
        if (base == 5 && m->mod == 0) off += fetch32(c);
        else {
            off += get32(c, (int)base);
            *bp = base == R_SP || base == R_BP;
        }
    } else if (m->rm == 5 && m->mod == 0) {
        off = fetch32(c);
    } else {
        off = get32(c, m->rm);
        *bp = m->rm == R_BP;
    }
    if (m->mod == 1) off += (uint32_t)(int32_t)(int8_t)fetch8(c);
    else if (m->mod == 2) off += fetch32(c);
    return off;
}

static void decode_modrm(struct cpu16 *c, struct insn *in, struct modrm *m) {
    uint8_t b = fetch8(c);
    m->mod = b >> 6;
    m->reg = (b >> 3) & 7;
    m->rm = b & 7;
    if (m->mod == 3) return;
    int bp;
    if (in->a32) {
        m->off = modrm32(c, m, &bp);
        m->seg = in->seg >= 0 ? in->seg : bp ? S_SS : S_DS;
        return;
    }
    static const int base_bp[8] = { 0, 0, 1, 1, 0, 0, 1, 0 };
    uint16_t off = 0;
    switch (m->rm) {
    case 0: off = (uint16_t)(c->r[R_BX].w + c->r[R_SI].w); break;
    case 1: off = (uint16_t)(c->r[R_BX].w + c->r[R_DI].w); break;
    case 2: off = (uint16_t)(c->r[R_BP].w + c->r[R_SI].w); break;
    case 3: off = (uint16_t)(c->r[R_BP].w + c->r[R_DI].w); break;
    case 4: off = c->r[R_SI].w; break;
    case 5: off = c->r[R_DI].w; break;
    case 6: off = m->mod == 0 ? 0 : c->r[R_BP].w; break;
    case 7: off = c->r[R_BX].w; break;
    }
    bp = base_bp[m->rm] && !(m->rm == 6 && m->mod == 0);
    if (m->mod == 0 && m->rm == 6) off = fetch16(c);
    else if (m->mod == 1) off = (uint16_t)(off + (int8_t)fetch8(c));
    else if (m->mod == 2) off = (uint16_t)(off + fetch16(c));
    m->off = off;
    m->seg = in->seg >= 0 ? in->seg : bp ? S_SS : S_DS;
}

// The operand `delta` bytes past a memory operand, wrapping as its address size does.
static uint32_t off_plus(const struct insn *in, const struct modrm *m, int32_t delta) {
    uint32_t o = m->off + (uint32_t)delta;
    return in->a32 ? o : (uint16_t)o;
}

static uint32_t rm_get(struct cpu16 *c, struct modrm *m, int w) {
    if (m->mod == 3) return reg_get(c, m->rm, w);
    return rdw(c, m->seg, m->off, w);
}

static void rm_set(struct cpu16 *c, struct modrm *m, int w, uint32_t v) {
    if (m->mod == 3) reg_set(c, m->rm, w, v);
    else wrw(c, m->seg, m->off, w, v);
}

// An index register (SI, DI, CX, BX) as the address size reads it.
static uint32_t idx_get(struct cpu16 *c, const struct insn *in, int r) { return in->a32 ? get32(c, r) : c->r[r].w; }
static void idx_add(struct cpu16 *c, const struct insn *in, int r, int32_t d) {
    if (in->a32) set32(c, r, get32(c, r) + (uint32_t)d);
    else c->r[r].w = (uint16_t)(c->r[r].w + d);
}

// --- control transfer -----------------------------------------------------

static void far_return(struct cpu16 *c, unsigned pop);

// CS's D bit for a CS just loaded. CS32 DESCRIBES THE FETCH WINDOW'S SEGMENT: a D bit that changes
// marks the window stale with it. Left current, a later CS written straight back to the window's
// selector (an interrupt delivered from translated 32-bit code into the 16-bit handler last fetched)
// skipped the rebuild and decoded the handler with the 32-bit code's operand size.
static void set_cs32(struct cpu16 *c, int big) {
    if (c->cs32 != (big != 0)) c->fetch_gen = c->desc_gen - 1;
    c->cs32 = (uint8_t)(big != 0);
}

// Transfer to SEL:OFF. A thunk runs here: its C function, then the
// Pascal return. A sentinel ends the cpu16_call_far() that pushed it.
// The offset is 32 bits only into a 32-bit code segment, or one whose
// limit is past 64 KiB; anything else must fit 16.
static void gpm_far(struct cpu16 *c, uint16_t sel, uint32_t off);
static void gpm_call(struct cpu16 *c, int o32, uint16_t sel, uint32_t off);
static void gpm_ret(struct cpu16 *c, int o32, unsigned pop);

static void far_jump(struct cpu16 *c, uint16_t sel, uint32_t off) {
    if (c->real) {
        if (off > c->rm[S_CS].limit) { cpu16_set_fault(c, FAULT_GP, "far transfer past the code segment"); return; }
        c->sreg[S_CS] = sel;
        c->segc[S_CS] = rm_fill(c, &c->rm[S_CS], sel);   // at the load, as cpu16_load_sreg()
        c->segc_sel[S_CS] = sel;
        c->fetch_gen = c->desc_gen - 1;
        c->ip = off;
        set_cs32(c, 0);
        c->jit_probe = 1;
        return;
    }
    if (c->gpm) { gpm_far(c, sel, off); return; }
    const struct cpu16_desc *d = desc_of(c, sel);
    if (c->jit_far && (!d || d->kind != D_CODE || off > d->limit)) { c->jit_declined = 1; return; }
    if (!d) {
        char why[64];
        snprintf(why, sizeof why, "far transfer to bad selector %04x", sel);
        cpu16_set_fault(c, FAULT_GP, why);
        return;
    }
    if (d->kind == D_ABSENT) {
        char why[64];
        snprintf(why, sizeof why, "far transfer to selector %04x, not present", sel);
        if (!c->fault) {
            cpu16_set_fault(c, FAULT_NP, why);
            c->fault_err = sel & 0xFFFC;
        }
        return;
    }
    if (d->kind == D_CODE) {
        if (off > d->limit) { cpu16_set_fault(c, FAULT_GP, "far transfer past the code segment"); return; }
        c->sreg[S_CS] = sel;
        c->ip = off;
        set_cs32(c, d->flags & CPU16_DF_BIG);
        c->jit_probe = 1;
        return;
    }
    if (off > 0xFFFF) { cpu16_set_fault(c, FAULT_GP, "a 32-bit far transfer into Windows"); return; }
    if (d->kind == D_THUNK) {
        c->sreg[S_CS] = sel;
        c->ip = off;
        set_cs32(c, 0);
        cpu16_x87_park(c);
        int n = c->thunk ? c->thunk(c, sel, (uint16_t)off) : -1;
        if (n < 0) {
            cpu16_set_fault(c, FAULT_API, "an imported function failed");
            return;
        }
        if (!c->fault && !c->exited) far_return(c, (unsigned)n);
        return;
    }
    if (d->kind == D_SENTINEL) {
        if (off != c->depth) { cpu16_set_fault(c, FAULT_GP, "return to a stale callback frame"); return; }
        c->sreg[S_CS] = sel;
        c->ip = off;
        set_cs32(c, 0);
        return;
    }
    cpu16_set_fault(c, FAULT_GP, "far transfer to a data segment");
}

// A Windows call is entered and left through a 16-bit frame only (its Pascal
// return pops one), so a 32-bit frame's transfer into a thunk is a fault.
static void far_jump32(struct cpu16 *c, uint16_t sel, uint32_t off) {
    if (c->real || c->gpm || c->jit_far) { far_jump(c, sel, off); return; }
    const struct cpu16_desc *d = desc_of(c, sel);
    if (d && d->kind != D_CODE && d->kind != D_ABSENT) {
        cpu16_set_fault(c, FAULT_GP, d->kind == D_THUNK ? "a 32-bit far transfer into Windows"
                                                        : "32-bit far transfer to a data segment");
        return;
    }
    far_jump(c, sel, off);
}

static void far_return(struct cpu16 *c, unsigned pop) {
    if (c->gpm) { gpm_ret(c, 0, pop); return; }
    uint16_t ip = cpu16_pop(c);
    uint16_t cs = cpu16_pop(c);
    sp_add(c, (int32_t)pop);
    if (!c->fault) far_jump(c, cs, ip);
}

static void far_return32(struct cpu16 *c, unsigned pop) {
    if (c->gpm) { gpm_ret(c, 1, pop); return; }
    uint32_t ip = pop32(c);
    uint16_t cs = (uint16_t)pop32(c);
    sp_add(c, (int32_t)pop);
    if (!c->fault) far_jump32(c, cs, ip);
}

static void far_call(struct cpu16 *c, struct insn *in, uint16_t sel, uint32_t off) {
    if (c->gpm) { gpm_call(c, in->o32, sel, off); return; }
    if (in->o32) {
        push32(c, c->sreg[S_CS]);
        push32(c, c->ip);
        if (!c->fault) far_jump32(c, sel, off);
        return;
    }
    cpu16_push(c, c->sreg[S_CS]);
    cpu16_push(c, (uint16_t)c->ip);
    if (!c->fault) far_jump(c, sel, (uint16_t)off);
}

// A near transfer: a 16-bit operand size truncates the target to 16 bits
// (in either kind of segment, as a 386 does); past CS's limit is a fault.
static void jump_near(struct cpu16 *c, const struct insn *in, uint32_t target) {
    if (!in->o32) target &= 0xFFFF;
    const struct cpu16_desc *d = seg_desc(c, S_CS);
    if (!d || target > d->limit) { cpu16_set_fault(c, FAULT_GP, "near transfer past the code segment"); return; }
    c->ip = target;
    c->jit_probe = 1;
}

// The FLAGS bits a program can set and read back. Real mode keeps IOPL and NT as a 386 does -- how a
// program tells a 386 from a 286, whose real mode holds them clear (DOS/4GW refuses a 286).
// The program's own protected mode sets them as freely at CPL 0 (popped_flags() limits the rest).
static inline uint16_t fmask(const struct cpu16 *c) { return c->real || c->gpm ? 0x7FD5 : 0x0FD5; }

static inline unsigned iopl(const struct cpu16 *c) { return c->flags >> 12 & 3; }

// A popped FLAGS word: real mode's through cpu16_real_flags() (the V86 face's fixed IOPL), protected
// mode's masked. In V86 mode IOPL stays (it is 3, or POPF and IRET never got here); in the program's own
// protected mode above CPL 0 IOPL stays too, and IF unless CPL is within IOPL -- silently, as a 386.
static inline uint16_t popped_flags(const struct cpu16 *c, uint32_t v) {
    if (c->vm) return (uint16_t)((v & 0x4FD5) | (c->flags & 0x3000) | 0x0002);
    if (c->real) return cpu16_real_flags(c, (uint16_t)v);
    uint16_t f = (uint16_t)((v & fmask(c)) | 0x0002);
    if (!c->gpm || !c->cpl) return f;
    uint16_t keep = (uint16_t)(0x3000 | (c->cpl > iopl(c) ? F_IF : 0));
    return (uint16_t)((f & ~keep) | (c->flags & keep));
}

// CLI and STI may run: always in real mode and w16's own protected mode; in V86 mode and the program's
// own protected mode only at a CPL within IOPL (V86 mode is CPL 3).
static inline int if_allowed(const struct cpu16 *c) { return !(c->vm || c->gpm) || c->cpl <= iopl(c); }

// A #GP with error code 0, for the program's own handler: what V86 mode and an outer ring may not do.
static void gp0(struct cpu16 *c, const char *why) {
    if (c->fault) return;
    cpu16_set_fault(c, FAULT_GP, why);
}

// Real mode's INT n: FLAGS, CS and IP pushed, IF and TF cleared, CS:IP from the vector at 0000:n*4.
static void interrupt_real(struct cpu16 *c, uint8_t n) {
    const uint8_t *v = cpu16_linear_ptr(c, c->lin_origin + n * 4u, 4);
    if (!v) { cpu16_set_fault(c, FAULT_GP, "the interrupt vector table is outside memory"); return; }
    uint16_t off = (uint16_t)(v[0] | v[1] << 8), seg = (uint16_t)(v[2] | v[3] << 8);
    if (!off && !seg) {                    // a free vector: a PC would run the table as code, w16 names it
        char why[64];
        snprintf(why, sizeof why, "INT %02Xh has no handler: its vector is 0000:0000", n);
        cpu16_set_fault(c, FAULT_INT, why);
        return;
    }
    cpu16_push(c, (uint16_t)((c->flags & fmask(c)) | 0x0002));
    cpu16_push(c, c->sreg[S_CS]);
    cpu16_push(c, (uint16_t)c->ip);
    if (c->fault) return;
    c->flags &= (uint16_t)~(F_IF | F_TF);
    far_jump(c, seg, off);
}

// --- the program's own protected mode (gpm, cpu16.h) --------------------------------

// What a 386 would raise while already switching stacks or delivering -- #TS, a fault on the new stack,
// a double fault: the program ends, named, the fault it met kept in the reason.
static void gpm_stop(struct cpu16 *c, const char *what) {
    char why[96];
    snprintf(why, sizeof why, "%s%s%.60s", what, c->fault ? ": " : "", c->fault ? c->fault_why : "");
    c->fault = FAULT_NONE;
    cpu16_set_fault(c, FAULT_DF, why);
}

// SS's offset `k` bytes above the stack pointer, wrapping as the stack's size does.
static uint32_t sp_off(struct cpu16 *c, uint32_t k) {
    uint32_t v = sp_get(c) + k;
    return ss_big(c) ? v : (uint16_t)v;
}

// CS loaded from the program's table entry `e`: its RPL the CPL, as a 386 makes it.
static void gpm_set_cs(struct cpu16 *c, const uint8_t *e, uint16_t sel, uint32_t off) {
    gpm_take(c, S_CS, e, (uint16_t)((sel & 0xFFFC) | c->cpl));
    c->fetch_gen = c->desc_gen - 1;               // the same selector may name a new descriptor
    c->ip = off;
    set_cs32(c, c->rm[S_CS].flags & CPU16_DF_BIG);
    c->jit_probe = 1;
}

// The stack the TSS holds for ring `pl` (SS0:ESP0 and its kin, a 286 TSS's words or a 386 one's), or -1
// with the stop set: a 386's #TS.
static int tss_stack(struct cpu16 *c, unsigned pl, uint16_t *ss, uint32_t *esp) {
    int big = c->tss.flags & CPU16_DF_BIG;
    uint32_t at = big ? 4 + pl * 8 : 2 + pl * 4, need = big ? 6 : 4;
    const uint8_t *p = (c->tr & 0xFFFC) && at + need - 1 <= c->tss.limit ? cpu16_linear_ptr(c, c->tss.lin + at, need) : 0;
    if (!p) {
        char why[80];
        snprintf(why, sizeof why, "invalid TSS: no stack for ring %u (task register %04x)", pl, c->tr);
        gpm_stop(c, why);
        return -1;
    }
    *esp = big ? (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24) : (uint32_t)(p[0] | p[1] << 8);
    *ss = big ? (uint16_t)(p[4] | p[5] << 8) : (uint16_t)(p[2] | p[3] << 8);
    return 0;
}

// Onto ring `pl`'s stack SS:ESP from the TSS (tss_stack()), CPL becoming `pl`: 0, or -1 with the stop set.
static int gpm_inward(struct cpu16 *c, unsigned pl, uint16_t ss, uint32_t esp) {
    c->cpl = (uint8_t)pl;
    if (gpm_load(c, S_SS, ss) < 0) { gpm_stop(c, "invalid TSS: its stack selector"); return -1; }
    c->r[R_SP].e = esp;
    return 0;
}

// After a return outward: DS, ES, FS and GS made null where they hold data or non-conforming code more
// privileged than the new CPL, so ring 3 cannot keep a ring-0 segment.
static void gpm_outward(struct cpu16 *c) {
    static const int segs[] = { S_ES, S_DS, S_FS, S_GS };
    for (unsigned i = 0; i < sizeof segs / sizeof *segs; i++) {
        const struct cpu16_desc *d = seg_desc(c, segs[i]);
        if (d && d->kind != D_FREE && !(d->kind == D_CODE && (d->flags & CPU16_DF_CONF)) && d->dpl < c->cpl)
            gpm_null(c, segs[i], 0);
    }
}

// The entry of a far JMP or CALL's selector: a code segment, or a call gate, or NULL with the fault
// set. A task gate or a TSS -- a task switch -- is w16's stop.
static const uint8_t *gpm_target(struct cpu16 *c, uint16_t sel) {
    char why[96];
    const uint8_t *e = (sel & 0xFFFC) ? gpm_entry(c, sel) : 0;
    if (!e) {
        snprintf(why, sizeof why, "far transfer to bad selector %04x", sel);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return 0;
    }
    unsigned type = e[5] & 0x1F;
    if (type == 0x01 || type == 0x03 || type == 0x05 || type == 0x09 || type == 0x0B) {
        snprintf(why, sizeof why, "far transfer to a task (selector %04x), which w16 does not run", sel);
        cpu16_set_fault(c, FAULT_W16, why);
        return 0;
    }
    if (type != 0x04 && type != 0x0C && (type & 0x18) != 0x18) {
        snprintf(why, sizeof why, "far transfer to data selector %04x", sel);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return 0;
    }
    return e;
}

// The code segment `e` (selector `sel`) as a far JMP or CALL reaches it without a gate, as a 386 checks
// it: non-conforming at exactly CPL with RPL no higher, conforming at CPL or more privileged. 0, or -1
// with the fault set.
static int gpm_code_ok(struct cpu16 *c, const uint8_t *e, uint16_t sel, uint32_t off) {
    char why[96];
    unsigned dpl = e[5] >> 5 & 3;
    if (e[5] & 4 ? dpl > c->cpl : dpl != c->cpl || (sel & 3) > c->cpl) {
        snprintf(why, sizeof why, "far transfer to selector %04x (DPL %u) at CPL %u", sel, dpl, c->cpl);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return -1;
    }
    if (!(e[5] & 0x80)) {
        snprintf(why, sizeof why, "far transfer to selector %04x, not present", sel);
        fault_err(c, FAULT_NP, sel & 0xFFFC, why);
        return -1;
    }
    if (off > gd_limit(e)) { fault_err(c, FAULT_GP, 0, "far transfer past the code segment"); return -1; }
    return 0;
}

// A call gate `e` (selector `sel`) as a far JMP or CALL takes it: its DPL admits CPL and RPL, its target
// a present code segment at CPL or more privileged. The target's entry, its selector and offset, the
// gate's size (1: a 386 gate's dwords) and parameter count; NULL with the fault set.
static const uint8_t *gpm_gate(struct cpu16 *c, const uint8_t *e, uint16_t sel, uint16_t *tsel, uint32_t *toff,
                               int *g32, unsigned *params) {
    char why[96];
    unsigned gdpl = e[5] >> 5 & 3;
    if (gdpl < c->cpl || gdpl < (sel & 3u)) {
        snprintf(why, sizeof why, "call gate %04x (DPL %u) at CPL %u", sel, gdpl, c->cpl);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return 0;
    }
    if (!(e[5] & 0x80)) {
        snprintf(why, sizeof why, "call gate %04x not present", sel);
        fault_err(c, FAULT_NP, sel & 0xFFFC, why);
        return 0;
    }
    *g32 = (e[5] & 0x1F) == 0x0C;
    *tsel = (uint16_t)(e[2] | e[3] << 8);
    *toff = (uint32_t)(e[0] | e[1] << 8) | (*g32 ? (uint32_t)(e[6] | e[7] << 8) << 16 : 0);
    *params = e[4] & 0x1F;
    const uint8_t *t = (*tsel & 0xFFFC) ? gpm_entry(c, *tsel) : 0;
    if (!t || (t[5] & 0x18) != 0x18 || (t[5] >> 5 & 3u) > c->cpl) {
        snprintf(why, sizeof why, "call gate %04x leads to selector %04x, no code segment at CPL %u or below", sel,
                 *tsel, c->cpl);
        fault_err(c, FAULT_GP, *tsel & 0xFFFC, why);
        return 0;
    }
    if (!(t[5] & 0x80)) {
        snprintf(why, sizeof why, "call gate %04x leads to selector %04x, not present", sel, *tsel);
        fault_err(c, FAULT_NP, *tsel & 0xFFFC, why);
        return 0;
    }
    if (*toff > gd_limit(t)) { fault_err(c, FAULT_GP, 0, "a call gate past its code segment"); return 0; }
    return t;
}

// A far JMP: to a code segment, or through a call gate to one at the same privilege.
static void gpm_far(struct cpu16 *c, uint16_t sel, uint32_t off) {
    const uint8_t *e = gpm_target(c, sel);
    if (!e) return;
    if (e[5] & 0x10) {
        if (gpm_code_ok(c, e, sel, off) == 0) gpm_set_cs(c, e, sel, off);
        return;
    }
    uint16_t tsel;
    uint32_t toff;
    int g32;
    unsigned params;
    const uint8_t *t = gpm_gate(c, e, sel, &tsel, &toff, &g32, &params);
    if (!t) return;
    if (!(t[5] & 4) && (t[5] >> 5 & 3u) != c->cpl) {
        fault_err(c, FAULT_GP, tsel & 0xFFFC, "a JMP through a call gate to another privilege level");
        return;
    }
    gpm_set_cs(c, t, tsel, toff);
}

// A far CALL: to a code segment, or through a call gate -- inward onto the TSS's stack for the target's
// ring, the caller's SS:ESP pushed there, then the gate's count of parameters copied from the caller's
// stack, in its words or dwords, then the return CS:(E)IP.
static void gpm_call(struct cpu16 *c, int o32, uint16_t sel, uint32_t off) {
    const uint8_t *e = gpm_target(c, sel);
    if (!e) return;
    uint16_t cs = c->sreg[S_CS];
    uint32_t ip = c->ip;
    if (e[5] & 0x10) {
        if (!o32) off &= 0xFFFF;
        if (gpm_code_ok(c, e, sel, off) < 0) return;
        pushw(c, o32 ? 2 : 1, cs);
        pushw(c, o32 ? 2 : 1, ip);
        if (!c->fault) gpm_set_cs(c, e, sel, off);
        return;
    }
    uint16_t tsel;
    uint32_t toff;
    int g32;
    unsigned params;
    const uint8_t *t = gpm_gate(c, e, sel, &tsel, &toff, &g32, &params);
    if (!t) return;
    int w = g32 ? 2 : 1;
    unsigned dpl = t[5] >> 5 & 3;
    if (!(t[5] & 4) && dpl < c->cpl) {
        uint16_t old_ss = c->sreg[S_SS];
        uint32_t old_esp = c->r[R_SP].e, arg[31], nesp;
        uint16_t nss;
        for (unsigned i = 0; i < params; i++) arg[i] = rdw(c, S_SS, sp_off(c, i * (g32 ? 4u : 2u)), w);
        if (c->fault || tss_stack(c, dpl, &nss, &nesp) < 0 || gpm_inward(c, dpl, nss, nesp) < 0) return;
        pushw(c, w, old_ss);
        pushw(c, w, old_esp);
        for (unsigned i = params; i-- > 0;) pushw(c, w, arg[i]);
        pushw(c, w, cs);
        pushw(c, w, ip);
        if (c->fault) { gpm_stop(c, "a fault on the call gate's stack"); return; }
    } else {
        pushw(c, w, cs);
        pushw(c, w, ip);
        if (c->fault) return;
    }
    gpm_set_cs(c, t, tsel, toff);
}

// The code segment a RETF or IRET returns to: never more privileged than CPL, non-conforming at
// exactly its RPL, conforming at its RPL or more privileged. Its entry, or NULL with the fault set.
static const uint8_t *gpm_ret_target(struct cpu16 *c, uint16_t cs, uint32_t ip) {
    char why[96];
    unsigned rpl = cs & 3;
    const uint8_t *e = (cs & 0xFFFC) ? gpm_entry(c, cs) : 0;
    unsigned dpl = e ? e[5] >> 5 & 3 : 0;
    if (!e || (e[5] & 0x18) != 0x18 || rpl < c->cpl || (e[5] & 4 ? dpl > rpl : dpl != rpl)) {
        snprintf(why, sizeof why, "return to selector %04x at CPL %u", cs, c->cpl);
        fault_err(c, FAULT_GP, cs & 0xFFFC, why);
        return 0;
    }
    if (!(e[5] & 0x80)) {
        snprintf(why, sizeof why, "return to selector %04x, not present", cs);
        fault_err(c, FAULT_NP, cs & 0xFFFC, why);
        return 0;
    }
    if (ip > gd_limit(e)) { fault_err(c, FAULT_GP, 0, "return past the code segment"); return 0; }
    return e;
}

// From the frame a RETF or IRET found -- `base` bytes above (E)SP after the return's own slots, `pop`
// more of parameters -- the outer ring's SS:(E)SP, CPL becoming CS's RPL. 0, or -1 with the fault set
// and CPL as it was.
static int gpm_outer_stack(struct cpu16 *c, int o32, uint32_t base, unsigned pop, unsigned rpl) {
    uint32_t sz = o32 ? 4 : 2;
    uint32_t esp = rdw(c, S_SS, sp_off(c, base + pop), o32 ? 2 : 1);
    uint16_t ss = (uint16_t)rdw(c, S_SS, sp_off(c, base + pop + sz), 1);
    if (c->fault) return -1;
    uint8_t was = c->cpl;
    c->cpl = (uint8_t)rpl;
    if (gpm_load(c, S_SS, ss) < 0) { c->cpl = was; return -1; }
    // Protected-mode code at an outer ring is a protected-mode system's -- Windows 3.11's KRNL386 and
    // its programs -- so auto speed runs as fast as it goes, as for a switch: the EXEC that loaded
    // KRNL386 from V86 mode cleared pe_ever, and WIN386 never switches again.
    if (rpl) c->pe_ever = 1;
    if (o32) c->r[R_SP].e = esp;
    else c->r[R_SP].w = (uint16_t)esp;
    return 0;
}

// RETF n: to the same ring, or outward -- the caller's SS:(E)SP popped after the n bytes of parameters,
// and n more released from the caller's stack.
static void gpm_ret(struct cpu16 *c, int o32, unsigned pop) {
    uint32_t sz = o32 ? 4 : 2;
    uint32_t ip = rdw(c, S_SS, sp_off(c, 0), o32 ? 2 : 1);
    uint16_t cs = (uint16_t)rdw(c, S_SS, sp_off(c, sz), 1);
    if (c->fault) return;
    const uint8_t *e = gpm_ret_target(c, cs, ip);
    if (!e) return;
    if ((cs & 3u) == c->cpl) {
        sp_add(c, (int32_t)(2 * sz + pop));
        gpm_set_cs(c, e, cs, ip);
        return;
    }
    if (gpm_outer_stack(c, o32, 2 * sz, pop, cs & 3u) < 0) return;
    sp_add(c, (int32_t)pop);
    gpm_set_cs(c, e, cs, ip);
    gpm_outward(c);
}

// IRETD at CPL 0 with VM set in the popped EFLAGS: into V86 mode, ESP, SS, ES, DS, FS and GS popped after
// it, every segment a paragraph with a 64 KiB limit.
static void vm_enter(struct cpu16 *c, uint32_t ip, uint16_t cs, uint32_t fl) {
    static const int segs[] = { S_SS, S_ES, S_DS, S_FS, S_GS };
    uint32_t v[6];
    for (int i = 0; i < 6; i++) v[i] = rd32(c, S_SS, sp_off(c, 12 + 4u * (unsigned)i));
    if (c->fault) return;
    if (ip > 0xFFFF) { fault_err(c, FAULT_GP, 0, "IRET into V86 mode past 64 KiB"); return; }
    if (c->jit) jit16_seen_regs(c);               // the selectors the registers leave, for when they come back
    c->gpm = 0;
    c->real = 1;
    c->vm = 1;
    c->cpl = 3;
    c->flags = (uint16_t)((fl & 0x7FD5) | 0x0002);
    c->ac = !c->cpu386 && (fl >> 18 & 1);
    c->r[R_SP].e = v[0];
    for (int s = 0; s < CPU16_SREGS; s++) c->rm[s].limit = 0xFFFF;
    for (int i = 0; i < 5; i++) {
        int s = segs[i];
        c->sreg[s] = (uint16_t)v[i + 1];
        c->segc[s] = rm_fill(c, &c->rm[s], c->sreg[s]);
        c->segc_sel[s] = c->sreg[s];
    }
    // desc_gen stands: one value is a paragraph here and a selector outside, but V86 mode's blocks, jump
    // cache entries and c->jseg are its own (the mode keys them), the CS load below makes the fetch
    // window again, and the selectors left are recorded above.
    far_jump(c, cs, ip);
}

// IRET: to the same ring, outward (SS:(E)SP popped after FLAGS), or at CPL 0 into V86 mode. FLAGS as
// the CPL it runs at allows (popped_flags()). With NT it would switch tasks: w16's stop.
static void gpm_iret(struct cpu16 *c, int o32) {
    if (c->flags & 0x4000) { cpu16_set_fault(c, FAULT_W16, "IRET to a task (NT), which w16 does not run"); return; }
    uint32_t sz = o32 ? 4 : 2;
    int w = o32 ? 2 : 1;
    uint32_t ip = rdw(c, S_SS, sp_off(c, 0), w);
    uint16_t cs = (uint16_t)rdw(c, S_SS, sp_off(c, sz), 1);
    uint32_t fl = rdw(c, S_SS, sp_off(c, 2 * sz), w);
    if (c->fault) return;
    if (o32 && (fl & 0x20000) && c->cpl == 0) { vm_enter(c, ip, cs, fl); return; }
    const uint8_t *e = gpm_ret_target(c, cs, ip);
    if (!e) return;
    uint16_t nf = popped_flags(c, fl);            // by the CPL the IRET ran at
    uint8_t ac = o32 ? (uint8_t)(!c->cpu386 && (fl >> 18 & 1)) : c->ac;
    int outward = (cs & 3u) != c->cpl;
    if (!outward) sp_add(c, (int32_t)(3 * sz));
    else if (gpm_outer_stack(c, o32, 3 * sz, 0, cs & 3u) < 0) return;
    gpm_set_cs(c, e, cs, ip);
    c->flags = nf;
    c->ac = ac;
    if (outward) gpm_outward(c);
}

// Vector n through the program's IDT, as a 386 delivers an interrupt or exception: `soft` for INT n,
// INT3 and INTO, whose gate's DPL must admit CPL. Into a more privileged ring -- from V86 mode always
// ring 0 -- on the TSS's stack for it, the old SS:ESP pushed first (from V86 mode GS, FS, DS and ES
// before them, those four null after); then FLAGS (VM's bit with them), CS, the return (E)IP and `err`
// when not negative, as the gate's size says; TF, NT and IF (an interrupt gate's) cleared. 0, or -1 with
// no fault set when the IDT has no usable gate: the caller decides what that is.
static int gpm_deliver(struct cpu16 *c, uint8_t n, uint32_t ret_ip, int32_t err, int soft) {
    char why[96];
    if (n * 8u + 7 > c->idtr.limit) return -1;
    const uint8_t *e = cpu16_linear_ptr(c, c->idtr.base + n * 8u, 8);
    if (!e) return -1;
    unsigned type = e[5] & 0x1F;
    if (!(e[5] & 0x80)) {                         // a gate marked not present: #NP naming the IDT entry
        if (type != 0x05 && type != 0x06 && type != 0x07 && type != 0x0E && type != 0x0F) return -1;
        if (soft && (e[5] >> 5 & 3u) < c->cpl) {  // ...after INT n's privilege check, as a 386 makes them
            snprintf(why, sizeof why, "INT %02Xh at CPL %u through a gate of DPL %u", n, c->cpl, e[5] >> 5 & 3u);
            fault_err(c, FAULT_GP, (uint16_t)(n * 8 + 2), why);
            return 0;
        }
        snprintf(why, sizeof why, "INT %02Xh's gate is not present", n);
        fault_err(c, FAULT_NP, (uint16_t)(n * 8 + 2), why);
        return 0;
    }
    if (type == 0x05) {
        snprintf(why, sizeof why, "INT %02Xh through a task gate, which w16 does not run", n);
        cpu16_set_fault(c, FAULT_W16, why);
        return 0;
    }
    if (type != 0x06 && type != 0x07 && type != 0x0E && type != 0x0F) return -1;
    if (soft && (e[5] >> 5 & 3u) < c->cpl) {
        snprintf(why, sizeof why, "INT %02Xh at CPL %u through a gate of DPL %u", n, c->cpl, e[5] >> 5 & 3u);
        fault_err(c, FAULT_GP, (uint16_t)(n * 8 + 2), why);
        return 0;
    }
    int big = type & 8, w = big ? 2 : 1;
    uint16_t sel = (uint16_t)(e[2] | e[3] << 8);
    uint32_t off = (uint32_t)(e[0] | e[1] << 8) | (big ? (uint32_t)(e[6] | e[7] << 8) << 16 : 0);
    const uint8_t *t = (sel & 0xFFFC) ? gpm_entry(c, sel) : 0;
    unsigned dpl = t ? t[5] >> 5 & 3 : 0;
    if (!t || (t[5] & 0x18) != 0x18 || dpl > c->cpl) {
        snprintf(why, sizeof why, "INT %02Xh's gate leads to selector %04x, no code segment at CPL %u or below", n,
                 sel, c->cpl);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return 0;
    }
    if (!(t[5] & 0x80)) {
        snprintf(why, sizeof why, "INT %02Xh's gate leads to selector %04x, not present", n, sel);
        fault_err(c, FAULT_NP, sel & 0xFFFC, why);
        return 0;
    }
    int inner = !(t[5] & 4) && dpl < c->cpl;
    if (c->vm && (!inner || dpl)) {
        snprintf(why, sizeof why, "INT %02Xh from V86 mode through a gate whose code is not ring 0", n);
        fault_err(c, FAULT_GP, sel & 0xFFFC, why);
        return 0;
    }
    if (off > gd_limit(t)) { fault_err(c, FAULT_GP, 0, "an interrupt gate past its code segment"); return 0; }
    uint32_t fl = (uint32_t)((c->flags & fmask(c)) | 0x0002) | (big ? (uint32_t)c->ac << 18 : 0) |
                  (c->vm ? 0x20000u : 0);
    uint16_t old_cs = c->sreg[S_CS], old_ss = c->sreg[S_SS];
    uint32_t old_esp = c->r[R_SP].e;
    if (inner) {
        static const int segs[] = { S_GS, S_FS, S_DS, S_ES };
        uint16_t seg[4];
        uint16_t nss;
        uint32_t nesp;
        int from_vm = c->vm;
        for (int i = 0; i < 4; i++) seg[i] = c->sreg[segs[i]];
        if (tss_stack(c, dpl, &nss, &nesp) < 0) return 0;
        if (from_vm) {                            // out of V86 mode: its segment registers go with it
            c->vm = 0;
            c->real = 0;
            c->gpm = 1;                           // desc_gen stands (vm_enter())
        }
        if (gpm_inward(c, dpl, nss, nesp) < 0) return 0;
        if (from_vm)
            for (int i = 0; i < 4; i++) {
                pushw(c, w, seg[i]);
                gpm_null(c, segs[i], 0);
            }
        pushw(c, w, old_ss);
        pushw(c, w, old_esp);
    }
    pushw(c, w, fl);
    pushw(c, w, old_cs);
    pushw(c, w, ret_ip);
    if (err >= 0) pushw(c, w, (uint32_t)err);
    if (c->fault) {
        if (inner) gpm_stop(c, "a fault on the interrupt's stack");
        return 0;
    }
    c->flags &= (uint16_t)~(F_TF | 0x4000 | ((type & 1) ? 0 : F_IF));   // TF, NT; IF for an interrupt gate
    gpm_set_cs(c, t, sel, off);
    return 0;
}

// INT n (soft) or an exception in the program's own protected mode or V86 mode: a vector with no gate is
// #GP, its error code naming the IDT entry, which the program's #GP handler may take
// (cpu16_gpm_exception()).
static void gpm_int(struct cpu16 *c, uint8_t n, int soft) {
    if (__builtin_expect(cpu16_gpm_trace != 0, 0)) cpu16_gpm_trace(c, n, soft, -1);
    // KERNEL'S IDLE CALL (INT 2Fh, AX 1689h: no message waits in Windows' system VM) passes its time as a
    // wait loop's, to the next event -- the HLT an idle driver runs there. Unheeded, Program Manager at
    // rest spins WIN386 through it as fast as the host goes.
    if (soft && n == 0x2F && !c->vm && c->r[R_AX].w == 0x1689 && c->wait_skip) {
        c->waiting = 1;
        c->cut = 1;
    }
    if (gpm_deliver(c, n, c->ip, -1, soft) < 0 && !c->fault) {
        char why[64];
        snprintf(why, sizeof why, "INT %02Xh has no gate in the program's IDT", n);
        fault_err(c, FAULT_GP, (uint16_t)(n * 8 + 2), why);
    }
}

void cpu16_irq_gpm(struct cpu16 *c, uint8_t n) {
    int r = gpm_deliver(c, n, c->ip, -1, 0);
    cpu16_pg_commit(c);                            // its frame, pushed outside an instruction
    if (r < 0 && !c->fault) {
        char why[64];
        snprintf(why, sizeof why, "hardware interrupt %02Xh has no gate in the program's IDT", n);
        cpu16_set_fault(c, FAULT_INT, why);
    }
}

int cpu16_gpm_exception(struct cpu16 *c) {
    if (!c->gpm && !c->vm) return -1;
    int k, has_err = 1;
    switch (c->fault) {
    case FAULT_DE: k = 0; has_err = 0; break;
    case FAULT_UD: k = 6; has_err = 0; break;
    case FAULT_NP: k = 11; break;
    case FAULT_SS: k = 12; break;
    case FAULT_GP: k = 13; break;
    case FAULT_PF: k = 14; break;                  // CR2 set by pg_fault()
    default: return -1;                            // w16's own stops, and what no 386 raises
    }
    char why[96];
    snprintf(why, sizeof why, "%s", c->fault_why);
    int kind = c->fault;
    uint16_t err = c->fault_err;
    // Its instruction restarts: everything as it found it (a far CALL's pushes undone).
    c->fault = FAULT_NONE;
    c->fault_why[0] = 0;
    cpu16_fault_undo(c);
    c->ip = c->fault_ip;
    c->r[R_SP].e = c->fault_sp;
    if (__builtin_expect(cpu16_gpm_trace != 0, 0)) cpu16_gpm_trace(c, (uint8_t)k, 0, has_err ? err : -1);
    if (gpm_deliver(c, (uint8_t)k, c->ip, has_err ? err : -1, 0) == 0) {
        cpu16_pg_commit(c);                        // its frame, pushed outside an instruction
        return c->fault ? -1 : 0;
    }
    // A 386 would raise a double fault and then shut down; w16 names the first one.
    cpu16_set_fault(c, kind, why);
    c->fault_err = err;
    size_t n = strlen(c->fault_why);
    snprintf(c->fault_why + n, sizeof c->fault_why - n, ", and the program's IDT has no gate for it");
    return -1;
}

// Paging on or off (cpu16.h's `pg`): translated code stops at the next block, as it does for V86 mode.
static void pg_set(struct cpu16 *c, int on) {
    if (c->pg == on) return;
    c->pg = (uint8_t)on;
    if (!on) c->cr0 &= ~0x80000000u;
    cpu16_tlb_flush(c);
    cpu16_desc_changed(c);
}

// Into the program's own protected mode (CR0.PE set) or out of it. Every register's hidden descriptor is
// made current first, by the mode it was loaded in, and then KEPT -- a 386's descriptor cache: a far
// JMP reloads CS, and clearing PE with a 4 GiB limit in DS leaves real mode reaching 4 GiB (unreal mode).
static void gpm_switch(struct cpu16 *c, int on) {
    for (int s = 0; s < CPU16_SREGS; s++) (void)seg_desc(c, s);
    c->cpl = 0;
    if (on) {
        c->real = 0;
        c->gpm = 1;
        c->pe_ever = 1;
    } else {
        c->gpm = 0;
        c->real = 1;
        // An expand-down register leaves as an ordinary 64 KiB one: real mode's segments grow up (rm_fill()),
        // and its kept limit alone would turn the offsets it allowed into the ones it refuses.
        for (int s = 0; s < CPU16_SREGS; s++)
            if (c->rm[s].flags & CPU16_DF_DOWN) {
                c->rm[s].flags &= (uint8_t)~CPU16_DF_DOWN;
                c->rm[s].limit = 0xFFFF;
            }
        if (c->jit) jit16_real_limits(c);         // translated real mode compiled the old limits in
    }
    cpu16_desc_changed(c);
}

// CR0 as MOV CR0 and LMSW write it: PE switches modes, PG turns paging on (PE with it, or #GP(0)).
// A change of PG or WP empties the TLB.
static void set_cr0(struct cpu16 *c, uint32_t v) {
    if ((v & 0x80000000u) && !(v & 1)) { fault_err(c, FAULT_GP, 0, "CR0.PG without PE"); return; }
    uint32_t was = c->cr0;
    c->cr0 = (v & ~1u) | 0x10;                    // ET: a 387 is there
    if ((v & 1) && c->real && !c->vm) gpm_switch(c, 1);
    else if (!(v & 1) && c->gpm) gpm_switch(c, 0);
    pg_set(c, (c->cr0 >> 31) != 0);
    if ((was ^ c->cr0) & 0x80010000u) cpu16_tlb_flush(c);
}

// CR0 as the program reads it.
static uint32_t get_cr0(const struct cpu16 *c) { return (c->cr0 | 0x10) | (c->gpm || c->vm ? 1 : 0); }

static void interrupt(struct cpu16 *c, uint8_t n) {
    if (c->vm || c->gpm) { gpm_int(c, n, 0); return; }
    if (c->real) { interrupt_real(c, n); return; }
    if (c->jit_far && !c->intr_delivers) { c->jit_declined = 1; return; }
    cpu16_x87_park(c);
    if (!c->intr || c->intr(c, n) < 0) {
        char why[48];
        // AH names the function for the DOS and BIOS services, so a
        // missing one says which.
        snprintf(why, sizeof why, "INT %02Xh function %02Xh is not implemented", n, c->r[R_AX].w >> 8);
        cpu16_set_fault(c, FAULT_INT, why);
    }
}

// INT n (`form_n`: CD nn), INT3 or INTO. In V86 mode below IOPL 3 INT n alone is #GP(0), for the
// monitor to reflect; there and in the program's own protected mode the gate's DPL must admit CPL.
static void interrupt_sw(struct cpu16 *c, uint8_t n, int form_n) {
    if (c->vm && form_n && iopl(c) < 3) { gp0(c, "INT n in V86 mode with IOPL below 3"); return; }
    if (c->vm || c->gpm) { gpm_int(c, n, 1); return; }
    interrupt(c, n);
}

// May the program reach ports [port, port + size)? Below IOPL in the program's own protected mode, and in
// V86 mode, only as its 386 TSS's I/O bitmap allows (the word at 66h its offset): a set bit, or a byte
// past the TSS's limit, is #GP(0). 1, or 0 with the fault set.
static int io_allowed(struct cpu16 *c, uint16_t port, unsigned size) {
    if (!c->vm && !(c->gpm && c->cpl > iopl(c))) return 1;
    const uint8_t *b = (c->tr & 0xFFFC) && (c->tss.flags & CPU16_DF_BIG) && c->tss.limit >= 0x67
                     ? cpu16_linear_ptr(c, c->tss.lin + 0x66, 2) : 0;
    uint32_t at = b ? (uint32_t)(b[0] | b[1] << 8) + port / 8u : 0;
    const uint8_t *m = b && at + 1 <= c->tss.limit ? cpu16_linear_ptr(c, c->tss.lin + at, 2) : 0;
    if (m && !((uint32_t)(m[0] | m[1] << 8) >> (port & 7) & ((1u << size) - 1))) return 1;
    char why[80];
    snprintf(why, sizeof why, "port %04Xh, which the TSS's I/O bitmap refuses at CPL %u", port, c->cpl);
    gp0(c, why);
    return 0;
}

int cpu16_port(struct cpu16 *c, uint16_t port, int w, int out) {
    if (!c->io || c->vm || (c->gpm && c->cpl > iopl(c))) return 0;   // no ports, or the TSS's bitmap: io_allowed()
    c->fault_cs = c->sreg[S_CS];                  // a fault the device raises is this instruction's (step_insn())
    c->fault_ip = c->ip;
    c->fault_sp = c->r[R_SP].e;
    uint32_t v = out ? reg_get(c, R_AX, w) : 0;
    cpu16_x87_park(c);
    if (c->io(c, port, wbits(w) / 8, out, &v) < 0 || c->fault) return 1;
    if (!out) reg_set(c, R_AX, w, v);
    return 1;
}

void cpu16_popf(struct cpu16 *c, uint32_t v, int o32) {
    c->flags = popped_flags(c, v);
    if (o32) c->ac = !c->cpu386 && (v >> 18 & 1);   // a 386's AC does not hold
}

static int cond(struct cpu16 *c, int cc) {
    uint16_t f = c->flags;
    int r;
    switch (cc >> 1) {
    case 0: r = (f & F_OF) != 0; break;
    case 1: r = (f & F_CF) != 0; break;
    case 2: r = (f & F_ZF) != 0; break;
    case 3: r = (f & (F_CF | F_ZF)) != 0; break;
    case 4: r = (f & F_SF) != 0; break;
    case 5: r = (f & F_PF) != 0; break;
    case 6: r = ((f & F_SF) != 0) != ((f & F_OF) != 0); break;
    default: r = (f & F_ZF) || (((f & F_SF) != 0) != ((f & F_OF) != 0)); break;
    }
    return cc & 1 ? !r : r;
}

// --- string instructions -----------------------------------------------

// [off, off+len) through segment register s as one run of host bytes, when every access there would
// pass mem()'s fast path -- the segment's kind and limit, inside the arena for a linear one -- else
// NULL. Never faults: a caller with NULL does the accesses one at a time.
static uint8_t *seg_run(struct cpu16 *c, int s, uint32_t off, uint64_t len, int write) {
    const struct cpu16_desc *d = seg_desc(c, s);
    if (!d || !len || !(d->kind == D_DATA || (d->kind == D_CODE && !write)) || !cpu16_fits(d, off, len))
        return 0;
    if (!(d->flags & CPU16_DF_LIN)) return d->base ? d->base + off : 0;
    if (c->pg) return len <= 0xFFFFFFFFu ? pg_span(c, d->lin + off, (uint32_t)len, write, c->cpl == 3, 0, 1) : 0;
    uint32_t rel = d->lin + off - c->lin_origin;
    return c->lin && rel < c->lin_size && c->lin_size - rel >= len ? c->lin + rel : 0;
}

int cpu16_movs(struct cpu16 *c, int w, int a32, int rep, int src) {
    uint32_t sz = wbits(w) / 8;
    uint64_t n = rep ? (a32 ? get32(c, R_CX) : c->r[R_CX].w) : 1;
    if (!n) return 1;                                     // nothing to do, as the loop would find
    if (c->fault) return 0;
    uint64_t len = n * sz, span = len - sz, top = a32 ? 0xFFFFFFFFu : 0xFFFFu;
    uint32_t si = a32 ? get32(c, R_SI) : c->r[R_SI].w, di = a32 ? get32(c, R_DI) : c->r[R_DI].w;
    int back = (c->flags & F_DF) != 0;
    // AN INDEX THAT WRAPS, AND RANGES THAT OVERLAP AHEAD OF THE COPY, ARE THE LOOP'S: a 16-bit SI wraps
    // at 64 KiB, and a destination the copy runs INTO (above the source going forward, below it going
    // back) is not memmove()'s answer -- REP MOVSB repeats a pattern. One it runs away from is: each
    // element is read before any store reaches it (WIN386 moves its lists down so, millions a minute).
    if (len > 0xFFFFFFFFu || (back ? si < span || di < span : si + len - 1 > top || di + len - 1 > top)) return 0;
    uint8_t *sp = seg_run(c, src, back ? si - (uint32_t)span : si, len, 0);
    uint8_t *dp = seg_run(c, S_ES, back ? di - (uint32_t)span : di, len, 1);
    if (!sp || !dp || (sp < dp + len && dp < sp + len && (back ? dp < sp : dp > sp))) return 0;
    if (c->mmio_on && (cpu16_mmio_hit(c, sp, (uint32_t)len) >= 0 || cpu16_mmio_hit(c, dp, (uint32_t)len) >= 0))
        return 0;                                         // a device window: its accesses one at a time
    if (c->jit_lines) cpu16_jit_store(c, dp, (uint32_t)len);
    memmove(dp, sp, len);
    uint32_t d = back ? (uint32_t)-len : (uint32_t)len;
    if (a32) {
        set32(c, R_SI, si + d);
        set32(c, R_DI, di + d);
        if (rep) set32(c, R_CX, 0);
    } else {
        c->r[R_SI].w = (uint16_t)(si + d);
        c->r[R_DI].w = (uint16_t)(di + d);
        if (rep) c->r[R_CX].w = 0;
    }
    c->steps += n - 1;                                    // each repetition a step, as string_op() counts
    return 1;
}

// SI, DI and CX are the address size's (ESI, EDI, ECX under 67). Each repetition is a step, as
// DOSBox counts cycles: counted as one, a REP MOVSD copying a frame cost what a MOV did, and a DOS
// game copying its frame until the timer moved copied it thousands of times an emulated millisecond.
static void string_op(struct cpu16 *c, struct insn *in, uint8_t op) {
    int w = osz(in, op & 1);
    int src = in->seg >= 0 ? in->seg : S_DS;
    if ((op & 0xFE) == 0xA4 && cpu16_movs(c, w, in->a32, in->rep != 0, src)) return;
    int32_t step = (c->flags & F_DF ? -1 : 1) * (int32_t)(wbits(w) / 8);
    for (uint64_t n = 0;; n++) {
        if (in->rep && idx_get(c, in, R_CX) == 0) break;
        if (n) c->steps++;
        uint32_t si = idx_get(c, in, R_SI), di = idx_get(c, in, R_DI);
        switch (op & 0xFE) {
        case 0xA4:                                        // movs
            wrw(c, S_ES, di, w, rdw(c, src, si, w));
            if (c->fault) return;                         // a fault restarts it here: SI, DI, CX as they are
            idx_add(c, in, R_SI, step);
            idx_add(c, in, R_DI, step);
            break;
        case 0xA6:                                        // cmps
            alu(c, 7, rdw(c, src, si, w), rdw(c, S_ES, di, w), w);
            if (c->fault) return;
            idx_add(c, in, R_SI, step);
            idx_add(c, in, R_DI, step);
            break;
        case 0xAA:                                        // stos
            wrw(c, S_ES, di, w, reg_get(c, R_AX, w));
            if (c->fault) return;
            idx_add(c, in, R_DI, step);
            break;
        case 0xAC:                                        // lods
            {
                uint32_t v = rdw(c, src, si, w);
                if (c->fault) return;
                reg_set(c, R_AX, w, v);
            }
            idx_add(c, in, R_SI, step);
            break;
        case 0xAE:                                        // scas
            alu(c, 7, reg_get(c, R_AX, w), rdw(c, S_ES, di, w), w);
            if (c->fault) return;
            idx_add(c, in, R_DI, step);
            break;
        case 0x6C: {                                      // ins: the port first, then the store
            uint32_t v = 0;
            if (c->io(c, c->r[R_DX].w, wbits(w) / 8, 0, &v) < 0 || c->fault) return;
            wrw(c, S_ES, di, w, v);
            if (c->fault) return;
            idx_add(c, in, R_DI, step);
            break;
        }
        case 0x6E: {                                      // outs: DS:SI (or its override) to DX
            uint32_t v = rdw(c, src, si, w);
            if (c->fault || c->io(c, c->r[R_DX].w, wbits(w) / 8, 1, &v) < 0) return;
            idx_add(c, in, R_SI, step);
            break;
        }
        }
        if (c->fault || !in->rep) break;
        idx_add(c, in, R_CX, -1);
        if ((op & 0xFE) == 0xA6 || (op & 0xFE) == 0xAE) {
            int zf = (c->flags & F_ZF) != 0;
            if ((in->rep == 0xF3 && !zf) || (in->rep == 0xF2 && zf)) break;
        }
    }
}

// --- group 3: test not neg mul imul div idiv ------------------------------

static void group3(struct cpu16 *c, struct modrm *m, int w) {
    uint32_t v = rm_get(c, m, w), mask = wmask(w);
    switch (m->reg) {
    case 0: case 1:
        alu(c, 4, v, fetchw(c, w), w);
        break;
    case 2:
        rm_set(c, m, w, ~v & mask);
        break;
    case 3: {
        uint32_t r = alu(c, 5, 0, v, w);
        setf(c, F_CF, (v & mask) != 0);
        rm_set(c, m, w, r);
        break;
    }
    case 4:                                               // mul
        if (w == 2) {
            uint64_t r = (uint64_t)get32(c, R_AX) * v;
            set32(c, R_AX, (uint32_t)r);
            set32(c, R_DX, (uint32_t)(r >> 32));
            setf(c, F_CF | F_OF, (r >> 32) != 0);
        } else if (w) {
            uint32_t r = (uint32_t)c->r[R_AX].w * (uint16_t)v;
            c->r[R_AX].w = (uint16_t)r;
            c->r[R_DX].w = (uint16_t)(r >> 16);
            setf(c, F_CF | F_OF, c->r[R_DX].w != 0);
        } else {
            c->r[R_AX].w = (uint16_t)((uint8_t)c->r[R_AX].w * (uint8_t)v);
            setf(c, F_CF | F_OF, (c->r[R_AX].w >> 8) != 0);
        }
        szp(c, reg_get(c, R_AX, w), w);
        break;
    case 5:                                               // imul
        if (w == 2) {
            int64_t r = (int64_t)(int32_t)get32(c, R_AX) * (int32_t)v;
            set32(c, R_AX, (uint32_t)r);
            set32(c, R_DX, (uint32_t)((uint64_t)r >> 32));
            setf(c, F_CF | F_OF, r != (int32_t)r);
        } else if (w) {
            int32_t r = (int32_t)(int16_t)c->r[R_AX].w * (int16_t)v;
            c->r[R_AX].w = (uint16_t)r;
            c->r[R_DX].w = (uint16_t)((uint32_t)r >> 16);
            setf(c, F_CF | F_OF, r != (int16_t)r);
        } else {
            int16_t r = (int16_t)((int8_t)c->r[R_AX].w * (int8_t)v);
            c->r[R_AX].w = (uint16_t)r;
            setf(c, F_CF | F_OF, r != (int8_t)r);
        }
        szp(c, reg_get(c, R_AX, w), w);
        break;
    case 6:                                               // div
        if (w == 2) {
            uint64_t n = (uint64_t)get32(c, R_DX) << 32 | get32(c, R_AX);
            if (v == 0 || n / v > 0xFFFFFFFFu) { cpu16_set_fault(c, FAULT_DE, "divide error (div)"); return; }
            set32(c, R_AX, (uint32_t)(n / v));
            set32(c, R_DX, (uint32_t)(n % v));
        } else if (w) {
            uint32_t n = (uint32_t)c->r[R_DX].w << 16 | c->r[R_AX].w;
            if (v == 0 || n / v > 0xFFFF) { cpu16_set_fault(c, FAULT_DE, "divide error (div)"); return; }
            c->r[R_AX].w = (uint16_t)(n / v);
            c->r[R_DX].w = (uint16_t)(n % v);
        } else {
            uint16_t n = c->r[R_AX].w;
            uint8_t d = (uint8_t)v;
            if (d == 0 || n / d > 0xFF) { cpu16_set_fault(c, FAULT_DE, "divide error (div)"); return; }
            c->r[R_AX].w = (uint16_t)((n % d) << 8 | (n / d));
        }
        break;
    default:                                              // idiv
        if (w == 2) {
            int64_t n = (int64_t)((uint64_t)get32(c, R_DX) << 32 | get32(c, R_AX));
            int64_t d = (int32_t)v;
            if (d == 0 || (n == INT64_MIN && d == -1)) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            int64_t q = n / d;
            if (q > INT32_MAX || q < INT32_MIN) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            set32(c, R_AX, (uint32_t)q);
            set32(c, R_DX, (uint32_t)(n % d));
        } else if (w) {
            int32_t n = (int32_t)((uint32_t)c->r[R_DX].w << 16 | c->r[R_AX].w);
            int32_t d = (int16_t)v;
            if (d == 0 || (n == INT32_MIN && d == -1)) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            int32_t q = n / d;
            if (q > 32767 || q < -32768) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            c->r[R_AX].w = (uint16_t)q;
            c->r[R_DX].w = (uint16_t)(n % d);
        } else {
            int16_t n = (int16_t)c->r[R_AX].w;
            int16_t d = (int8_t)v;
            if (d == 0) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            int16_t q = (int16_t)(n / d);
            if (q > 127 || q < -128) { cpu16_set_fault(c, FAULT_DE, "divide error (idiv)"); return; }
            c->r[R_AX].w = (uint16_t)((uint8_t)(n % d) << 8 | (uint8_t)q);
        }
        break;
    }
}

// imul r, rm (0F AF) and imul r, rm, imm (69, 6B): the product's low half,
// CF and OF when it did not fit.
static uint32_t imul2(struct cpu16 *c, uint32_t a, uint32_t b, int w) {
    int64_t r = w == 2 ? (int64_t)(int32_t)a * (int32_t)b : (int64_t)(int16_t)a * (int16_t)b;
    int fits = w == 2 ? r == (int32_t)r : r == (int16_t)r;
    setf(c, F_CF | F_OF, !fits);
    szp(c, (uint32_t)r, w);
    return (uint32_t)r & wmask(w);
}

// --- BCD -----------------------------------------------------------------

static void bcd(struct cpu16 *c, uint8_t op) {
    uint8_t al = (uint8_t)c->r[R_AX].w;
    int cf = (c->flags & F_CF) != 0, af = (c->flags & F_AF) != 0;
    switch (op) {
    case 0x27: case 0x2F: {                               // daa, das
        uint8_t old = al;
        int oldcf = cf;
        cf = 0;
        if ((al & 0x0F) > 9 || af) {
            if (op == 0x27) { cf = oldcf || al > 0xF9; al = (uint8_t)(al + 6); }
            else { cf = oldcf || al < 6; al = (uint8_t)(al - 6); }
            af = 1;
        } else af = 0;
        if (old > 0x99 || oldcf) {
            al = (uint8_t)(op == 0x27 ? al + 0x60 : al - 0x60);
            cf = 1;
        }
        set8(c, 0, al);
        szp(c, al, 0);
        setf(c, F_CF, cf);
        setf(c, F_AF, af);
        break;
    }
    case 0x37: case 0x3F:                                 // aaa, aas
        if ((al & 0x0F) > 9 || af) {
            if (op == 0x37) { c->r[R_AX].w = (uint16_t)(c->r[R_AX].w + 0x106); }
            else { c->r[R_AX].w = (uint16_t)(c->r[R_AX].w - 6); set8(c, 4, (uint8_t)(get8(c, 4) - 1)); }
            af = cf = 1;
        } else af = cf = 0;
        set8(c, 0, (uint8_t)(c->r[R_AX].w & 0x0F));
        setf(c, F_CF, cf);
        setf(c, F_AF, af);
        break;
    }
}

// --- one instruction -------------------------------------------------------

static void undefined(struct cpu16 *c, unsigned op) {
    char why[64];
    snprintf(why, sizeof why, "opcode %02X is not implemented", op);
    cpu16_set_fault(c, FAULT_UD, why);
}

// A 486 instruction on a CPU set to be a 386 (cpu16.h's cpu386): undefined, as on the 386.
static void not_386(struct cpu16 *c, const char *insn) {
    char why[96];
    snprintf(why, sizeof why, "%s is a 486 instruction; the program's Processor is set to 386", insn);
    cpu16_set_fault(c, FAULT_UD, why);
}

// LES LDS LSS LFS LGS: an offset of the operand size, then a selector.
static void load_far(struct cpu16 *c, struct insn *in, struct modrm *m, int s) {
    if (m->mod == 3) { undefined(c, 0xC4); return; }
    int w = osz(in, 1);
    uint32_t off = rdw(c, m->seg, m->off, w);
    uint16_t sel = rd16(c, m->seg, off_plus(in, m, w == 2 ? 4 : 2));
    if (!c->fault && cpu16_load_sreg(c, s, sel) == 0) reg_set(c, m->reg, w, off);
    if (s == S_SS) c->trap_skip = 0;               // LSS loads SP with SS: the trap is not held back
}

// BT BTS BTR BTC: bit `bit` of the operand into CF, then kept, set,
// cleared or flipped. A register's bit offset into MEMORY is signed and
// may reach past the operand, a word or dword at a time.
static void bit_op(struct cpu16 *c, struct insn *in, struct modrm *m, int w, int kind, uint32_t bit, int from_reg) {
    unsigned bits = wbits(w);
    if (m->mod != 3 && from_reg) {
        int32_t sb = w == 2 ? (int32_t)bit : (int16_t)bit;
        int32_t units = sb >= 0 ? sb / (int32_t)bits : -((-sb + (int32_t)bits - 1) / (int32_t)bits);
        m->off = off_plus(in, m, units * (int32_t)(bits / 8));
    }
    bit &= bits - 1;
    uint32_t v = rm_get(c, m, w);
    setf(c, F_CF, (v >> bit) & 1);
    if (kind == 0) return;
    uint32_t b = 1u << bit;
    rm_set(c, m, w, kind == 1 ? v | b : kind == 2 ? v & ~b : v ^ b);
}

// SLDT STR LLDT LTR in the program's own protected mode. An LDT's descriptor is cached as the 386 caches
// it, and so is LTR's TSS, whose stacks an inward interrupt or call takes and whose I/O bitmap V86 mode
// and an outer ring answer to; LTR marks it busy. No task switches.
static void gpm_table_op(struct cpu16 *c, struct modrm *m) {
    if (m->reg == 0 || m->reg == 1) { rm_set(c, m, 1, m->reg ? c->tr : c->ldtr); return; }
    if (m->reg != 2 && m->reg != 3) { undefined(c, 0x0F00); return; }
    if (c->cpl) { gp0(c, "LLDT or LTR outside ring 0"); return; }
    uint16_t sel = (uint16_t)rm_get(c, m, 1);
    if (c->fault) return;
    if (m->reg == 2 && !(sel & 0xFFFC)) { c->ldtr = 0; c->ldt = (struct cpu16_desc){ 0 }; return; }
    uint8_t *e = (sel & 4) || !(sel & 0xFFFC) ? 0 : (uint8_t *)gpm_entry(c, sel);
    unsigned type = e ? e[5] & 0x1F : 0;
    if (!e || (m->reg == 2 ? type != 0x02 : type != 0x01 && type != 0x09)) {
        fault_err(c, FAULT_GP, sel & 0xFFFC, m->reg == 2 ? "LLDT of a selector that is no LDT" : "LTR of a selector that is no free TSS");
        return;
    }
    if (!(e[5] & 0x80)) { fault_err(c, FAULT_NP, sel & 0xFFFC, "LLDT or LTR of a descriptor not present"); return; }
    if (m->reg == 2) {
        c->ldtr = sel;
        c->ldt = (struct cpu16_desc){ .lin = gd_base(e), .limit = gd_limit(e), .kind = D_DATA, .flags = CPU16_DF_LIN };
        return;
    }
    c->tr = sel;
    c->tss = (struct cpu16_desc){ .lin = gd_base(e), .limit = gd_limit(e), .kind = D_DATA,
                                  .flags = (uint8_t)(CPU16_DF_LIN | (type == 0x09 ? CPU16_DF_BIG : 0)) };
    cpu16_jit_store(c, e + 5, 1);
    e[5] |= 2;                                    // busy
}

// LAR and LSL in the program's own protected mode: its entry's own access bytes, every one readable at
// CPL 0. ZF clear for the null selector, one past its table, and the types a 386 refuses.
static void gpm_lar(struct cpu16 *c, struct modrm *m, int lsl, int w) {
    uint16_t sel = (uint16_t)rm_get(c, m, 1);
    const uint8_t *e = (sel & 0xFFFC) ? gpm_entry(c, sel) : 0;
    unsigned type = e ? e[5] & 0x1F : 0;
    // System types: 1 2 3 9 B (TSSes and the LDT) for both; 4 5 C (gates) for LAR alone. Visible only at a
    // DPL no more privileged than CPL and RPL, unless conforming code.
    int ok = e && ((type & 0x10) || (0x0A0E >> type & 1) || (!lsl && (0x1030 >> type & 1)));
    unsigned eff = (sel & 3u) > c->cpl ? sel & 3u : c->cpl;
    if (ok && (type & 0x1C) != 0x1C && (e[5] >> 5 & 3u) < eff) ok = 0;
    setf(c, F_ZF, ok);
    if (!ok) return;
    if (lsl) reg_set(c, m->reg, w, gd_limit(e));
    else reg_set(c, m->reg, w, (uint32_t)e[5] << 8 | (uint32_t)(e[6] & 0xF0) << 16);
}

static void op_0f(struct cpu16 *c, struct insn *in) {
    uint8_t op = fetch8(c);
    struct modrm m;
    int w = osz(in, 1);
    // The program owns the CPU: CPL 0, or real mode bare -- not V86's face, and not a DPMI client's real
    // mode, whose host (bop_cs) holds the descriptors. `user`: V86 mode or an outer ring of the program's
    // own protected mode, where the system instructions are #GP(0) for its ring 0 to see.
    int user = c->vm || (c->gpm && c->cpl);
    int own = ((c->real && !c->v86) || c->gpm) && !c->bop_cs && !user;
    if (op >= 0x80 && op <= 0x8F) {                       // jcc near
        uint32_t d = in->o32 ? fetch32(c) : (uint32_t)(int32_t)(int16_t)fetch16(c);
        if (cond(c, op & 0x0F)) jump_near(c, in, c->ip + d);
        return;
    }
    if (op >= 0x90 && op <= 0x9F) {                       // setcc
        decode_modrm(c, in, &m);
        rm_set(c, &m, 0, (uint32_t)cond(c, op & 0x0F));
        return;
    }
    if (c->cpu386 && ((op >= 0xC8 && op <= 0xCF) || op == 0xB0 || op == 0xB1 || op == 0xC0 || op == 0xC1)) {
        not_386(c, op >= 0xC8 ? "BSWAP" : op <= 0xB1 ? "CMPXCHG" : "XADD");
        return;
    }
    if (op >= 0xC8 && op <= 0xCF) {                       // bswap (486); a word's is undefined, kept as is
        if (w == 2) {
            uint32_t v = get32(c, op & 7);
            set32(c, op & 7, v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24);
        }
        return;
    }
    if (op == 0xB0 || op == 0xB1) {                       // cmpxchg (486)
        int cw = op & 1 ? w : 0;
        decode_modrm(c, in, &m);
        uint32_t v = rm_get(c, &m, cw);
        alu(c, 7, reg_get(c, R_AX, cw), v, cw);
        if (c->flags & F_ZF) rm_set(c, &m, cw, reg_get(c, m.reg, cw));
        else { rm_set(c, &m, cw, v); reg_set(c, R_AX, cw, v); }   // the 486 writes the old value back
        return;
    }
    if (op == 0xC0 || op == 0xC1) {                       // xadd (486)
        int xw = op & 1 ? w : 0;
        decode_modrm(c, in, &m);
        uint32_t d = rm_get(c, &m, xw), s = reg_get(c, m.reg, xw);
        uint32_t sum = alu(c, 0, d, s, xw);
        if (m.mod != 3) rm_set(c, &m, xw, sum);           // first: refused, it leaves the register alone
        reg_set(c, m.reg, xw, d);
        if (m.mod == 3) rm_set(c, &m, xw, sum);
        return;
    }
    // dispatch-ok: one case per 0F opcode, a set the 386 fixed in 1985.
    switch (op) {
    case 0x00:                                            // sldt str lldt ltr verr verw
        if (c->vm) { undefined(c, 0x0F00); return; }      // none of them in V86 mode, as in real mode
        decode_modrm(c, in, &m);
        if (m.reg == 4 || m.reg == 5) {
            uint16_t sel = (uint16_t)rm_get(c, &m, 1);
            const struct cpu16_desc *d = desc_of(c, sel);
            int code = d && (d->kind == D_CODE || (d->kind == D_ABSENT && (d->flags & CPU16_DF_CODE)));
            int data = d && (d->kind == D_DATA || (d->kind == D_ABSENT && !(d->flags & CPU16_DF_CODE)));
            int ok = data || (m.reg == 4 && code);      // the 386 does not look at P here
            unsigned eff = (sel & 3u) > c->cpl ? sel & 3u : c->cpl;
            if (ok && c->gpm && !(d->flags & CPU16_DF_CONF) && d->dpl < eff) ok = 0;
            setf(c, F_ZF, ok);
            return;
        }
        if (c->gpm) { gpm_table_op(c, &m); return; }
        cpu16_set_fault(c, FAULT_HLT, "system-table instruction (0F 00)");
        return;
    case 0x01:                                            // sgdt sidt lgdt lidt smsw lmsw
        decode_modrm(c, in, &m);
        if (m.reg == 4) {                                 // smsw: Open Watcom's C start-up asks
            rm_set(c, &m, 1, own || c->vm || c->gpm ? (uint16_t)get_cr0(c)
                                 : c->real ? 0x0011 : 0x0013);   // PE under EMM386; MP in 3.11's
            return;                                              // protected mode (reference VM)
        }
        if (m.reg <= 3 && m.mod == 3) { undefined(c, 0x0F01); return; }
        if ((user || (!c->real && !own)) && m.reg <= 1) { // sgdt, sidt: any ring may look, V86 mode and a
                                                         // DPMI client too (Screamer 2's START65H.EXE)
            const struct cpu16_table *t = m.reg ? &c->idtr : &c->gdtr;
            wr16(c, m.seg, m.off, t->limit);
            wr32(c, m.seg, m.off + 2, t->base);
            return;
        }
        if (user) { gp0(c, "LGDT, LIDT, LMSW or INVLPG outside ring 0"); return; }
        if (c->real && (m.reg == 0 || m.reg == 1) && !own) {     // sgdt, sidt: a V86 monitor's test
            wr16(c, m.seg, m.off, m.reg ? 0x03FF : 0xFFFF);      // (Second Reality's loader): the
            wr32(c, m.seg, m.off + 2, 0);                        // tables a 386 holds after reset
            return;
        }
        if (own && m.reg <= 3) {                          // the program's own tables
            struct cpu16_table *t = m.reg & 1 ? &c->idtr : &c->gdtr;
            if (m.reg <= 1) {
                wr16(c, m.seg, m.off, t->limit);
                wr32(c, m.seg, m.off + 2, t->base);
            } else {
                uint16_t limit = (uint16_t)rd16(c, m.seg, m.off);
                uint32_t base = rd32(c, m.seg, m.off + 2) & (in->o32 ? 0xFFFFFFFFu : 0x00FFFFFFu);
                if (c->fault) return;
                t->limit = limit;
                t->base = base;
            }
            return;
        }
        if (own && m.reg == 6) {                          // lmsw: PE, MP, EM, TS; it cannot clear PE
            uint32_t v = (get_cr0(c) & ~0xEu) | (rm_get(c, &m, 1) & 0xF);
            if (!c->fault) set_cr0(c, v);
            return;
        }
        if (own && m.reg == 7) {                          // invlpg (486): its page out of the TLB
            if (c->cpu386) { not_386(c, "INVLPG"); return; }
            if (m.mod == 3) { undefined(c, 0x0F01); return; }
            uint32_t lin = m.off;
            const struct cpu16_desc *d = seg_desc(c, m.seg);
            if (d && (d->flags & CPU16_DF_LIN)) lin += d->lin;
            struct cpu16_tlb *t = &c->tlb[(lin >> 12) & (CPU16_TLB - 1)];
            if (t->page == (lin >> 12) + 1) t->page = 0;
            c->fetch_gen = c->desc_gen - 1;              // the fetch window may be that page
            jit16_invlpg(c, lin);                        // and the jump cache's slots for it
            return;
        }
        if (c->real && m.reg <= 3) {                      // under EMM386 a V86 program's LGDT faults
            c->pe_refused = m.reg >= 2;                  // LGDT, LIDT: a switch coming; SGDT, SIDT only look
            cpu16_set_fault(c, FAULT_HLT, "LGDT: it switches the CPU itself; set its memory manager to "
                                          "HIMEM only");
            return;
        }
        cpu16_set_fault(c, FAULT_HLT, "system-table instruction (0F 01)");
        return;
    case 0x02: case 0x03: {                               // lar, lsl
        if (c->vm) { undefined(c, 0x0F00 | op); return; }
        decode_modrm(c, in, &m);
        if (c->gpm) { gpm_lar(c, &m, op == 0x03, w); return; }
        const struct cpu16_desc *d = desc_of(c, (uint16_t)rm_get(c, &m, 1));
        if (!d || (d->kind != D_DATA && d->kind != D_CODE && d->kind != D_ABSENT)) { setf(c, F_ZF, 0); return; }
        setf(c, F_ZF, 1);
        int code = d->kind == D_CODE || (d->kind == D_ABSENT && (d->flags & CPU16_DF_CODE));
        if (op == 0x03) reg_set(c, m.reg, w, d->limit);
        else reg_set(c, m.reg, w, (code ? 0x7A00u : d->flags & CPU16_DF_DOWN ? 0x7600u : 0x7200u)   // DPL 3, E
                                      | (d->kind != D_ABSENT ? 0x8000u : 0)         // P
                                      | (d->flags & CPU16_DF_BIG ? 0x400000u : 0)   // D/B
                                      | (d->limit > 0xFFFFF ? 0x800000u : 0));      // G
        return;
    }
    case 0x06:                                            // clts
        if (user) { gp0(c, "CLTS outside ring 0"); return; }
        if (own) { c->cr0 &= ~8u; return; }
        cpu16_set_fault(c, FAULT_HLT, "control or debug register access");
        return;
    case 0x20: case 0x21: case 0x22: case 0x23: {         // mov r32, crN / drN and back: register operands
        uint8_t b = fetch8(c);                            // whatever mod says
        unsigned n = (b >> 3) & 7, r = b & 7;
        if (user) { gp0(c, "a control or debug register outside ring 0"); return; }
        if (!own) {
            if (op == 0x20 && c->real && n == 0) {        // CR0 as EMM386 answers V86 code (PMODE/W asks
                c->r[r].e = 0x00000011;                   // after DPMI)
                return;
            }
            if (op == 0x22 && c->real) c->pe_refused = 1;
            cpu16_set_fault(c, FAULT_HLT, op == 0x22 && c->real ? "MOV CR0: it switches the CPU itself; set its "
                                                                  "memory manager to HIMEM only"
                                                                : "control or debug register access");
            return;
        }
        if (op == 0x21 || op == 0x23) {                   // DR4 and DR5 are DR6 and DR7; nothing breaks here
            uint32_t *dr = &c->dr[n == 4 || n == 5 ? n + 2 : n];
            if (op == 0x21) c->r[r].e = *dr;
            else *dr = c->r[r].e;
            return;
        }
        if (n == 1 || n > 3) { undefined(c, 0x0F00 | op); return; }   // a 386 has no CR1 or CR4
        uint32_t *cr = n == 2 ? &c->cr2 : &c->cr3;
        if (op == 0x20) c->r[r].e = n ? *cr : get_cr0(c);
        else if (n) {
            *cr = c->r[r].e;
            if (n == 3) cpu16_tlb_flush(c);       // a CR3 load empties the TLB, even of the same value
        } else {
            set_cr0(c, c->r[r].e);
        }
        return;
    }
    case 0x24: case 0x26:
        cpu16_set_fault(c, FAULT_HLT, "test register access");
        return;
    case 0xA0: case 0xA8:                                 // push fs, push gs
        push_sreg(c, w, c->sreg[op == 0xA0 ? S_FS : S_GS]);
        return;
    case 0xA1: case 0xA9:                                 // pop fs, pop gs
        cpu16_load_sreg(c, op == 0xA1 ? S_FS : S_GS, (uint16_t)popw(c, w));
        return;
    case 0xA3: case 0xAB: case 0xB3: case 0xBB:           // bt bts btr btc r/m, r
        decode_modrm(c, in, &m);
        bit_op(c, in, &m, w, (op >> 3) & 3, reg_get(c, m.reg, w), 1);
        return;
    case 0xBA:                                            // bt bts btr btc r/m, imm8
        decode_modrm(c, in, &m);
        if (m.reg < 4) { undefined(c, 0x0FBA); return; }
        bit_op(c, in, &m, w, m.reg - 4, fetch8(c), 0);
        return;
    case 0xA4: case 0xA5: case 0xAC: case 0xAD: {         // shld, shrd
        decode_modrm(c, in, &m);
        uint32_t v = rm_get(c, &m, w);
        unsigned n = (op & 1 ? (uint8_t)c->r[R_CX].w : fetch8(c)) & 0x1F;
        rm_set(c, &m, w, dshift(c, op >= 0xAC, v, reg_get(c, m.reg, w), n, w));
        return;
    }
    case 0xAF:                                            // imul r, r/m
        decode_modrm(c, in, &m);
        reg_set(c, m.reg, w, imul2(c, reg_get(c, m.reg, w), rm_get(c, &m, w), w));
        return;
    case 0xB2: case 0xB4: case 0xB5:                      // lss, lfs, lgs
        decode_modrm(c, in, &m);
        load_far(c, in, &m, op == 0xB2 ? S_SS : op == 0xB4 ? S_FS : S_GS);
        return;
    case 0xB6: case 0xB7: case 0xBE: case 0xBF: {         // movzx, movsx
        decode_modrm(c, in, &m);
        int sw = op & 1;                                  // the source: a byte or a word
        uint32_t v = rm_get(c, &m, sw);
        if (op >= 0xBE) v = sw ? (uint32_t)(int32_t)(int16_t)v : (uint32_t)(int32_t)(int8_t)v;
        reg_set(c, m.reg, w, v);
        return;
    }
    case 0xBC: case 0xBD: {                               // bsf, bsr
        decode_modrm(c, in, &m);
        uint32_t v = rm_get(c, &m, w);
        setf(c, F_ZF, v == 0);
        if (!v) return;                                   // the destination is left as it was
        unsigned i = 0;
        if (op == 0xBC) while (!((v >> i) & 1)) i++;
        else { i = wbits(w) - 1; while (!((v >> i) & 1)) i--; }
        reg_set(c, m.reg, w, i);
        return;
    }
    default: {
        char why[64];
        snprintf(why, sizeof why, "opcode 0F %02X is not implemented", op);
        cpu16_set_fault(c, FAULT_UD, why);
        return;
    }
    }
}

// The prefix bytes: segment overrides, 66, 67, REP/REPNE and LOCK.
static const uint8_t IS_PREFIX[256] = {
    [0x26] = 1, [0x2E] = 1, [0x36] = 1, [0x3E] = 1, [0x64] = 1, [0x65] = 1, [0x66] = 1, [0x67] = 1,
    [0xF0] = 1, [0xF2] = 1, [0xF3] = 1,
};

static void step_insn(struct cpu16 *c);

// One instruction; under paging, its bounce buffers written back after it -- or dropped, when it
// faulted -- and the fetch window moved with IP to its page.
static void step(struct cpu16 *c) {
    if (__builtin_expect(c->pg, 0)) {
        if (cpu16_bounce_live) cpu16_pg_commit(c);   // the C side's, from outside an instruction
        if (c->ip - c->fetch_lo > c->fetch_n) c->fetch_gen = c->desc_gen - 1;
        uint16_t flags = c->flags;
        step_insn(c);
        if (c->fault) c->fault_flags = flags;            // an ADC whose store is refused has set CF by then
        if (cpu16_bounce_live) {
            if (c->fault) pg_drop();
            else cpu16_pg_commit(c);
        }
        return;
    }
    step_insn(c);
    if (__builtin_expect(cpu16_bounce_live != 0, 0)) pg_drop();  // paging ended inside it: nowhere to go
}

static void step_insn(struct cpu16 *c) {
    if (c->fetch_sel != c->sreg[S_CS] || c->fetch_gen != c->desc_gen) fetch_window(c);
    struct insn in = { .seg = -1, .cs = c->sreg[S_CS], .ip = c->ip, .o32 = c->cs32, .a32 = c->cs32 };
    struct modrm m;
    uint8_t op;
    // Before the first fetch: a fault there (IP past CS's limit) is this instruction's, not the last one's.
    c->fault_cs = in.cs;
    c->fault_ip = in.ip;
    c->fault_sp = c->r[R_SP].e;
    for (;;) {
        op = fetch8(c);
        if (c->fault) return;
        if (!IS_PREFIX[op]) break;                        // most instructions have none
        if (op == 0x26) in.seg = S_ES;
        else if (op == 0x2E) in.seg = S_CS;
        else if (op == 0x36) in.seg = S_SS;
        else if (op == 0x3E) in.seg = S_DS;
        else if (op == 0x64) in.seg = S_FS;
        else if (op == 0x65) in.seg = S_GS;
        else if (op == 0x66) in.o32 = !c->cs32;
        else if (op == 0x67) in.a32 = !c->cs32;
        else if (op == 0xF2 || op == 0xF3) in.rep = op;
        else if (op == 0xF0) continue;
        else break;
    }

    if (op < 0x40 && (op & 7) < 6) {                      // the ALU block
        int alu_op = op >> 3, w = osz(&in, op & 1);
        uint32_t r;
        switch (op & 7) {
        case 0: case 1:
            decode_modrm(c, &in, &m);
            r = alu(c, alu_op, rm_get(c, &m, w), reg_get(c, m.reg, w), w);
            if (alu_op != 7) rm_set(c, &m, w, r);
            return;
        case 2: case 3:
            decode_modrm(c, &in, &m);
            r = alu(c, alu_op, reg_get(c, m.reg, w), rm_get(c, &m, w), w);
            if (alu_op != 7) reg_set(c, m.reg, w, r);
            return;
        default: {
            uint32_t imm = fetchw(c, w);
            r = alu(c, alu_op, reg_get(c, R_AX, w), imm, w);
            if (alu_op != 7) reg_set(c, R_AX, w, r);
            return;
        }
        }
    }

    int wd = osz(&in, 1);                                 // a word or dword operand's size
    // dispatch-ok: one case per x86 opcode, a set the 386 fixed in 1985.
    switch (op) {
    case 0x06: case 0x0E: case 0x16: case 0x1E:
        push_sreg(c, wd, c->sreg[op >> 3]);
        return;
    case 0x07: case 0x17: case 0x1F:
        cpu16_load_sreg(c, op >> 3, (uint16_t)popw(c, wd));
        return;
    case 0x0F: op_0f(c, &in); return;
    case 0x27: case 0x2F: case 0x37: case 0x3F: bcd(c, op); return;
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        reg_set(c, op & 7, wd, incdec(c, reg_get(c, op & 7, wd), 0, wd));
        return;
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        reg_set(c, op & 7, wd, incdec(c, reg_get(c, op & 7, wd), 1, wd));
        return;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: {
        uint32_t v = reg_get(c, op & 7, wd);              // push sp pushes the old value (286)
        pushw(c, wd, v);
        return;
    }
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        uint32_t v = popw(c, wd);
        reg_set(c, op & 7, wd, v);
        return;
    }
    case 0x60: {                                          // pusha, pushad
        uint32_t sp = reg_get(c, R_SP, wd);
        for (int i = 0; i < 8; i++) pushw(c, wd, i == R_SP ? sp : reg_get(c, i, wd));
        return;
    }
    case 0x61:                                            // popa, popad
        for (int i = 7; i >= 0; i--) {
            uint32_t v = popw(c, wd);
            if (i != R_SP) reg_set(c, i, wd, v);
        }
        return;
    case 0x62: {                                          // bound
        decode_modrm(c, &in, &m);
        if (m.mod == 3) { undefined(c, op); return; }
        int32_t v, lo, hi;
        if (wd == 2) {
            v = (int32_t)get32(c, m.reg);
            lo = (int32_t)rd32(c, m.seg, m.off);
            hi = (int32_t)rd32(c, m.seg, off_plus(&in, &m, 4));
        } else {
            v = (int16_t)c->r[m.reg].w;
            lo = (int16_t)rd16(c, m.seg, m.off);
            hi = (int16_t)rd16(c, m.seg, off_plus(&in, &m, 2));
        }
        if (!c->fault && (v < lo || v > hi)) interrupt(c, 5);
        return;
    }
    case 0x63:                                            // arpl
        if (c->vm) { undefined(c, op); return; }
        decode_modrm(c, &in, &m);
        if (c->gpm) {                                     // the program's own selectors: RPL raised to the source's
            uint16_t dst = (uint16_t)rm_get(c, &m, 1), src = c->r[m.reg].w;
            int raise = (dst & 3) < (src & 3);
            if (raise) rm_set(c, &m, 1, (uint16_t)((dst & ~3u) | (src & 3)));
            setf(c, F_ZF, raise);
            return;
        }
        setf(c, F_ZF, 0);                                 // w16's own selectors are all RPL 3
        return;
    case 0x68: pushw(c, wd, fetchw(c, wd)); return;
    case 0x6A: pushw(c, wd, (uint32_t)(int32_t)(int8_t)fetch8(c)); return;
    case 0x69: case 0x6B: {                               // imul r, rm, imm
        decode_modrm(c, &in, &m);
        uint32_t a = rm_get(c, &m, wd);
        uint32_t b = op == 0x69 ? fetchw(c, wd) : (uint32_t)(int32_t)(int8_t)fetch8(c);
        reg_set(c, m.reg, wd, imul2(c, a, b, wd));
        return;
    }
    case 0xE4: case 0xE5: case 0xE6: case 0xE7: case 0xEC: case 0xED: case 0xEE: case 0xEF: {
        uint16_t port = op & 0x08 ? c->r[R_DX].w : fetch8(c);
        int w = osz(&in, op & 1), out = (op & 0x02) != 0;
        uint32_t v = out ? reg_get(c, R_AX, w) : 0;
        if (!c->io) { cpu16_set_fault(c, FAULT_HLT, "port I/O"); return; }
        if (!io_allowed(c, port, wbits(w) / 8)) return;
        cpu16_x87_park(c);
        if (c->fault || c->io(c, port, wbits(w) / 8, out, &v) < 0) return;
        if (!out) reg_set(c, R_AX, w, v);
        return;
    }
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:          // ins, outs: a VGA palette or register run
        if (!c->io) { cpu16_set_fault(c, FAULT_HLT, "string port I/O"); return; }
        if (!io_allowed(c, c->r[R_DX].w, wbits(osz(&in, op & 1)) / 8)) return;
        cpu16_x87_park(c);
        string_op(c, &in, op);
        return;
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        int8_t d = (int8_t)fetch8(c);
        if (cond(c, op & 0x0F)) jump_near(c, &in, c->ip + (uint32_t)(int32_t)d);
        return;
    }
    case 0x80: case 0x81: case 0x82: case 0x83: {
        int w = osz(&in, op & 1);
        decode_modrm(c, &in, &m);
        uint32_t v = rm_get(c, &m, w);
        uint32_t imm = op == 0x81 ? fetchw(c, w) : op == 0x83 ? (uint32_t)(int32_t)(int8_t)fetch8(c) : fetch8(c);
        uint32_t r = alu(c, m.reg, v, imm, w);
        if (m.reg != 7) rm_set(c, &m, w, r);
        return;
    }
    case 0x84: case 0x85: {
        int w = osz(&in, op & 1);
        decode_modrm(c, &in, &m);
        alu(c, 4, rm_get(c, &m, w), reg_get(c, m.reg, w), w);
        return;
    }
    case 0x86: case 0x87: {
        int w = osz(&in, op & 1);
        decode_modrm(c, &in, &m);
        uint32_t a = rm_get(c, &m, w), b = reg_get(c, m.reg, w);
        rm_set(c, &m, w, b);
        reg_set(c, m.reg, w, a);
        return;
    }
    case 0x88: case 0x89:
        decode_modrm(c, &in, &m);
        rm_set(c, &m, osz(&in, op & 1), reg_get(c, m.reg, osz(&in, op & 1)));
        return;
    case 0x8A: case 0x8B:
        decode_modrm(c, &in, &m);
        reg_set(c, m.reg, osz(&in, op & 1), rm_get(c, &m, osz(&in, op & 1)));
        return;
    case 0x8C:                                            // a register takes it zero-extended
        decode_modrm(c, &in, &m);
        if (m.reg >= CPU16_SREGS) { undefined(c, op); return; }
        rm_set(c, &m, m.mod == 3 ? wd : 1, c->sreg[m.reg]);
        return;
    case 0x8D:
        decode_modrm(c, &in, &m);
        if (m.mod == 3) { undefined(c, op); return; }
        reg_set(c, m.reg, wd, m.off);
        return;
    case 0x8E:
        decode_modrm(c, &in, &m);
        if (m.reg >= CPU16_SREGS) { undefined(c, op); return; }
        cpu16_load_sreg(c, m.reg, (uint16_t)rm_get(c, &m, 1));
        return;
    case 0x8F: {
        // The pop comes first: a 386 adds to ESP before it works out the address, so POP [ESP+8]
        // writes 8 bytes above the NEW top (NovaLogic's extender rebuilds an interrupt frame so).
        uint32_t v = popw(c, wd);
        decode_modrm(c, &in, &m);
        rm_set(c, &m, wd, v);
        return;
    }
    case 0x90: return;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        uint32_t t = reg_get(c, R_AX, wd);
        reg_set(c, R_AX, wd, reg_get(c, op & 7, wd));
        reg_set(c, op & 7, wd, t);
        return;
    }
    case 0x98:                                            // cbw, cwde
        if (wd == 2) set32(c, R_AX, (uint32_t)(int32_t)(int16_t)c->r[R_AX].w);
        else c->r[R_AX].w = (uint16_t)(int8_t)c->r[R_AX].w;
        return;
    case 0x99:                                            // cwd, cdq
        reg_set(c, R_DX, wd, reg_get(c, R_AX, wd) & wsign(wd) ? 0xFFFFFFFFu : 0);
        return;
    case 0x9A: {
        uint32_t off = fetchw(c, wd);
        uint16_t sel = fetch16(c);
        far_call(c, &in, sel, off);
        return;
    }
    case 0x9B:                                            // wait
        if (cpu16_x87_pending(c)) {
            c->ip = in.ip;
            interrupt(c, 0x75);
        }
        return;
    case 0x9C:
        if (c->vm && iopl(c) < 3) { gp0(c, "PUSHF in V86 mode with IOPL below 3"); return; }
        pushw(c, wd, (uint32_t)((c->flags & fmask(c)) | 0x0002) | (wd == 2 ? (uint32_t)c->ac << 18 : 0));
        return;
    case 0x9D: {
        if (c->vm && iopl(c) < 3) { gp0(c, "POPF in V86 mode with IOPL below 3"); return; }
        uint32_t v = popw(c, wd);
        if (c->fault) return;
        c->flags = popped_flags(c, v);
        if (wd == 2) c->ac = !c->cpu386 && (v >> 18 & 1);   // a 386's AC does not hold
        return;
    }
    case 0x9E: c->flags = (uint16_t)((c->flags & 0xFF00) | (get8(c, 4) & 0xD5) | 0x02); return;
    case 0x9F: set8(c, 4, (uint8_t)((c->flags & 0xD5) | 0x02)); return;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {         // mov to and from moffs
        uint32_t off = in.a32 ? fetch32(c) : fetch16(c);
        int s = in.seg >= 0 ? in.seg : S_DS, w = osz(&in, op & 1);
        if (op <= 0xA1) reg_set(c, R_AX, w, rdw(c, s, off, w));
        else wrw(c, s, off, w, reg_get(c, R_AX, w));
        return;
    }
    case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB:
    case 0xAC: case 0xAD: case 0xAE: case 0xAF:
        string_op(c, &in, op);
        return;
    case 0xA8: alu(c, 4, c->r[R_AX].w, fetch8(c), 0); return;
    case 0xA9: alu(c, 4, reg_get(c, R_AX, wd), fetchw(c, wd), wd); return;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
        set8(c, op & 7, fetch8(c));
        return;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        reg_set(c, op & 7, wd, fetchw(c, wd));
        return;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        int w = osz(&in, op & 1);
        decode_modrm(c, &in, &m);
        uint32_t v = rm_get(c, &m, w);
        unsigned n = op <= 0xC1 ? fetch8(c) : op <= 0xD1 ? 1 : (uint8_t)c->r[R_CX].w;
        n &= 0x1F;                                        // the 186's mask
        rm_set(c, &m, w, shift(c, m.reg, v, n, w));
        return;
    }
    case 0xC2: {
        uint16_t n = fetch16(c);
        jump_near(c, &in, popw(c, wd));
        sp_add(c, n);
        return;
    }
    case 0xC3: jump_near(c, &in, popw(c, wd)); return;
    case 0xC4: case 0xC5:                                 // les, lds
        if (op == 0xC4 && (c->real || (c->bop_cs && c->sreg[S_CS] == c->bop_cs)) && rd8(c, S_CS, c->ip) == 0xC4) {   // the BOP
            ip_add(c, 1);
            uint8_t n = fetch8(c);
            if (c->fault) return;
            cpu16_x87_park(c);
            // A page the call reaches that is absent ends it with #PF (cpu16_linear_ptr()): the program's
            // handler maps it and the call runs again from the registers it began with.
            union cpu16_gpr saved[8];
            uint16_t flags = c->flags, sregs[CPU16_SREGS];
            memcpy(saved, c->r, sizeof saved);
            memcpy(sregs, c->sreg, sizeof sregs);
            c->in_bop = 1;
            int r = c->bop ? c->bop(c, n) : -1;
            c->in_bop = 0;
            if (c->fault == FAULT_PF) {
                memcpy(c->r, saved, sizeof saved);
                memcpy(c->sreg, sregs, sizeof sregs);  // the descriptor cache reloads by the selector
                c->flags = flags;
                memcpy(c->fault_r, saved, sizeof saved);   // what cpu16_fault_undo() puts back
                c->fault_flags = flags;
            } else if (r < 0) {
                char why[48];
                snprintf(why, sizeof why, "host call %02Xh failed", n);
                cpu16_set_fault(c, FAULT_API, why);
            }
            return;
        }
        decode_modrm(c, &in, &m);
        load_far(c, &in, &m, op == 0xC4 ? S_ES : S_DS);
        return;
    case 0xC6: case 0xC7: {
        int w = osz(&in, op & 1);
        decode_modrm(c, &in, &m);
        rm_set(c, &m, w, fetchw(c, w));
        return;
    }
    case 0xC8: {                                          // enter: the frame pointer is EBP in a 32-bit stack
        uint16_t size = fetch16(c);
        unsigned level = fetch8(c) & 31, step_bytes = wd == 2 ? 4 : 2;
        int sw = ss_big(c) ? 2 : 1;
        // The new SP is checked first, as a slot of the operand size (Bochs's touch): a 386's #SS for a
        // frame past SS's limit, with BP and SP as they were.
        uint32_t top = sp_get(c) - step_bytes * (level ? level + 1 : 1) - size;
        if (!enter_room(c, sw == 2 ? top : top & 0xFFFF, step_bytes)) return;
        pushw(c, wd, reg_get(c, R_BP, wd));
        uint32_t frame = sp_get(c);
        uint32_t bp = reg_get(c, R_BP, sw);               // BP itself last: a refused push restarts it
        for (unsigned i = 1; i < level; i++) {
            bp = (bp - step_bytes) & wmask(sw);
            pushw(c, wd, rdw(c, S_SS, bp, wd));
        }
        if (level) pushw(c, wd, frame);
        reg_set(c, R_BP, wd, frame);
        sp_add(c, -(int32_t)size);
        return;
    }
    case 0xC9:                                            // leave
        sp_set(c, reg_get(c, R_BP, ss_big(c) ? 2 : 1));
        reg_set(c, R_BP, wd, popw(c, wd));
        return;
    case 0xCA:
        if (in.o32) far_return32(c, fetch16(c));
        else far_return(c, fetch16(c));
        return;
    case 0xCB:
        if (in.o32) far_return32(c, 0);
        else far_return(c, 0);
        return;
    case 0xCC: c->trap_skip = 1; interrupt_sw(c, 3, 0); return;
    case 0xCD: { uint8_t n = fetch8(c); c->trap_skip = 1; interrupt_sw(c, n, 1); return; }
    case 0xCE: if (c->flags & F_OF) { c->trap_skip = 1; interrupt_sw(c, 4, 0); } return;
    case 0xCF: {                                          // iret, iretd
        if (c->vm && iopl(c) < 3) { gp0(c, "IRET in V86 mode with IOPL below 3"); return; }
        if (c->gpm) { gpm_iret(c, in.o32); return; }
        uint32_t ip = popw(c, wd);
        uint16_t cs = (uint16_t)popw(c, wd);
        uint32_t fl = popw(c, wd);
        if (c->fault) return;
        c->flags = popped_flags(c, fl);
        if (in.o32) c->ac = !c->cpu386 && (fl >> 18 & 1);   // IRETD restores a 486's AC, as POPFD does
        if (in.o32) far_jump32(c, cs, ip);
        else far_jump(c, cs, (uint16_t)ip);
        return;
    }
    case 0xD4: {                                          // aam
        uint8_t base = fetch8(c);
        if (!base) { cpu16_set_fault(c, FAULT_DE, "divide error (aam)"); return; }
        uint8_t al = (uint8_t)c->r[R_AX].w;
        c->r[R_AX].w = (uint16_t)((al / base) << 8 | (al % base));
        szp(c, (uint8_t)c->r[R_AX].w, 0);
        return;
    }
    case 0xD5: {                                          // aad
        uint8_t base = fetch8(c);
        uint8_t al = (uint8_t)(get8(c, 0) + get8(c, 4) * base);
        c->r[R_AX].w = al;
        szp(c, al, 0);
        return;
    }
    case 0xD6: set8(c, 0, c->flags & F_CF ? 0xFF : 0); return;     // salc
    case 0xD7: {                                          // xlat
        int s = in.seg >= 0 ? in.seg : S_DS;
        uint32_t at = idx_get(c, &in, R_BX) + (uint8_t)c->r[R_AX].w;
        set8(c, 0, rd8(c, s, in.a32 ? at : (uint16_t)at));
        return;
    }
    case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: {
        decode_modrm(c, &in, &m);
        if (c->fault) return;
        uint8_t b = (uint8_t)(m.mod << 6 | m.reg << 3 | m.rm);
        if (cpu16_x87_waits(op, b) && cpu16_x87_pending(c)) {   // the coprocessor's IRQ 13, before it runs
            c->ip = in.ip;
            interrupt(c, 0x75);
            return;
        }
        cpu16_x87_op(c, op, b, m.mod == 3 ? -1 : m.seg, m.off, in.cs, in.ip, in.o32);
        return;
    }
    case 0xE0: case 0xE1: case 0xE2: {                    // loopnz loopz loop: CX, or ECX under 67
        int8_t d = (int8_t)fetch8(c);
        idx_add(c, &in, R_CX, -1);
        int zf = (c->flags & F_ZF) != 0;
        if (idx_get(c, &in, R_CX) && (op == 0xE2 || (op == 0xE1 ? zf : !zf)))
            jump_near(c, &in, c->ip + (uint32_t)(int32_t)d);
        return;
    }
    case 0xE3: {                                          // jcxz, jecxz
        int8_t d = (int8_t)fetch8(c);
        if (!idx_get(c, &in, R_CX)) jump_near(c, &in, c->ip + (uint32_t)(int32_t)d);
        return;
    }
    case 0xE8: {
        uint32_t d = wd == 2 ? fetch32(c) : (uint32_t)(int32_t)(int16_t)fetch16(c);
        pushw(c, wd, c->ip);
        jump_near(c, &in, c->ip + d);
        return;
    }
    case 0xE9: {
        uint32_t d = wd == 2 ? fetch32(c) : (uint32_t)(int32_t)(int16_t)fetch16(c);
        jump_near(c, &in, c->ip + d);
        return;
    }
    case 0xEA: {
        uint32_t off = fetchw(c, wd);
        uint16_t sel = fetch16(c);
        if (in.o32) far_jump32(c, sel, off);
        else far_jump(c, sel, (uint16_t)off);
        return;
    }
    case 0xEB: { int8_t d = (int8_t)fetch8(c); jump_near(c, &in, c->ip + (uint32_t)(int32_t)d); return; }
    case 0xF4:
        if (c->vm || (c->gpm && c->cpl)) { gp0(c, "HLT outside ring 0"); return; }
        cpu16_set_fault(c, c->real || c->gpm ? FAULT_HALT : FAULT_HLT, "hlt");
        return;
    case 0xF5: c->flags ^= F_CF; return;
    case 0xF6: case 0xF7:
        decode_modrm(c, &in, &m);
        group3(c, &m, osz(&in, op & 1));
        return;
    case 0xF8: setf(c, F_CF, 0); return;
    case 0xF9: setf(c, F_CF, 1); return;
    case 0xFA: case 0xFB:
        if (!if_allowed(c)) { gp0(c, "CLI or STI at a CPL above IOPL"); return; }
        setf(c, F_IF, op == 0xFB);
        return;
    case 0xFC: setf(c, F_DF, 0); return;
    case 0xFD: setf(c, F_DF, 1); return;
    case 0xFE:
        decode_modrm(c, &in, &m);
        if (m.reg > 1) { undefined(c, op); return; }
        rm_set(c, &m, 0, incdec(c, rm_get(c, &m, 0), m.reg, 0));
        return;
    case 0xFF:
        decode_modrm(c, &in, &m);
        switch (m.reg) {
        case 0: case 1: rm_set(c, &m, wd, incdec(c, rm_get(c, &m, wd), m.reg, wd)); return;
        case 2: { uint32_t t = rm_get(c, &m, wd); pushw(c, wd, c->ip); jump_near(c, &in, t); return; }
        case 3: case 5: {
            if (m.mod == 3) { undefined(c, op); return; }
            uint32_t off = rdw(c, m.seg, m.off, wd);
            uint16_t sel = rd16(c, m.seg, off_plus(&in, &m, wd == 2 ? 4 : 2));
            if (c->fault) return;
            if (m.reg == 3) far_call(c, &in, sel, off);
            else if (in.o32) far_jump32(c, sel, off);
            else far_jump(c, sel, (uint16_t)off);
            return;
        }
        case 4: jump_near(c, &in, rm_get(c, &m, wd)); return;
        case 6: pushw(c, wd, rm_get(c, &m, wd)); return;
        default: undefined(c, op); return;
        }
    default:
        undefined(c, op);
        return;
    }
}

// The single-step trap after an instruction that started with TF set, in the mode it left behind.
static void step_trap(struct cpu16 *c) {
    if (c->vm || c->gpm) {
        if (gpm_deliver(c, 1, c->ip, -1, 0) < 0 && !c->fault)
            cpu16_set_fault(c, FAULT_INT, "the single-step trap has no gate in the program's IDT");
    } else if (c->real) {
        interrupt_real(c, 1);
    }
}

int cpu16_step(struct cpu16 *c) {
    if (c->fault) return -1;
    int tf = (c->flags & F_TF) && (c->real || c->gpm);
    step(c);
    if (tf && !c->trap_skip && (c->real || c->gpm) && !c->fault && !c->exited) step_trap(c);
    c->trap_skip = 0;
    c->steps++;
    cpu16_x87_park(c);
    return c->fault ? -1 : 0;
}

// trap_skip cleared, as run() clears it: a called-out MOV SS would hold back the trap of an instruction
// long after it. Translated code never runs with TF set (jit16_run()), so it has nothing to hold back.
void cpu16_jit_step(struct cpu16 *c) {
    step(c);
    c->trap_skip = 0;
}

int cpu16_gpm_cs_to(struct cpu16 *c, int ret, uint16_t sel, uint32_t off) {
    const uint8_t *e = (sel & 0xFFFC) && !cpu16_bounce_live ? gpm_entry(c, sel) : 0;
    if (!e || (e[5] & 0x98) != 0x98 || (e[6] & 0x40)) return 0;   // a present 16-bit code segment, no gate
    unsigned dpl = e[5] >> 5 & 3, rpl = sel & 3u, conf = e[5] & 4;
    // gpm_ret_target()'s rules at the same ring, gpm_code_ok()'s for a CALL or JMP.
    if (ret ? rpl != c->cpl || (conf ? dpl > rpl : dpl != rpl) : conf ? dpl > c->cpl : dpl != c->cpl || rpl > c->cpl)
        return 0;
    if (off > gd_limit(e)) return 0;
    gpm_set_cs(c, e, sel, off);
    return 1;
}

void cpu16_gpm_far16(struct cpu16 *c, int op, uint16_t sel, uint16_t off, uint16_t pop, uint32_t next) {
    if (cpu16_bounce_live) cpu16_pg_commit(c);
    c->fault_cs = c->sreg[S_CS];                   // a fault is this instruction's, as step_insn() sets it
    c->fault_ip = c->ip;
    c->fault_sp = c->r[R_SP].e;
    c->ip = next;                                  // what a CALL pushes
    if (op == 0x9A) gpm_call(c, 0, sel, off);
    else if (op == 0xEA) gpm_far(c, sel, off);
    else gpm_ret(c, 0, pop);
    if (cpu16_bounce_live) {
        if (c->fault) pg_drop();
        else cpu16_pg_commit(c);
    }
    c->trap_skip = 0;
}

// A tick for each period crossed from `before` to `now`.
static void ticks(struct cpu16 *c, uint64_t before, uint64_t now) {
    if (!c->tick || before / CPU16_TICK_STEPS == now / CPU16_TICK_STEPS) return;
    cpu16_x87_park(c);
    for (uint64_t k = before / CPU16_TICK_STEPS; k < now / CPU16_TICK_STEPS; k++) c->tick(c);
}

static int run(struct cpu16 *c, uint64_t max_steps);

int cpu16_run(struct cpu16 *c, uint64_t max_steps) {
    int r = run(c, max_steps);
    cpu16_x87_park(c);
    return r;
}

static int run(struct cpu16 *c, uint64_t max_steps) {
    uint64_t until = max_steps ? c->steps + max_steps : 0;
    unsigned depth = c->depth;
    c->jit_probe = 1;                    // a callback's first instruction may start a block
    while (!c->fault && !c->exited) {
        if (c->sentinel && c->sreg[S_CS] == c->sentinel && c->ip == depth) return 0;
        if (until && (c->steps >= until || c->cut)) {
            c->cut = 0;
            cpu16_set_fault(c, FAULT_LIMIT, "step budget");
            break;
        }
        // Translated blocks run only where control just arrived (cpu16.h): asking at every
        // instruction would cost the interpreted code a lookup each.
        if (c->jit_probe) {
            c->jit_probe = 0;
            if (c->jit) {
                uint64_t before = c->steps;
                if (jit16_run(c, until)) {
                    ticks(c, before, c->steps);   // a called-out REP can cross several periods
                    continue;
                }
            }
        }
        uint64_t before = c->steps;                    // a REP counts each repetition (string_op())
        int tf = (c->flags & F_TF) && (c->real || c->gpm);   // decided by the mode the instruction ran in
        step(c);
        // REAL MODE'S SINGLE-STEP TRAP: INT 1 after an instruction that STARTED with TF set -- so a
        // POPF or IRET setting it traps after the next one, one clearing it still traps -- but not
        // after INT n, INT3 or INTO, which clear TF for their handler (a BIOS stub, here), nor after
        // a load of SS, whose SP comes next. A loader decrypting itself an instruction at a time from
        // INT 1 (Second Reality's) needs it.
        if (tf && !c->trap_skip && (c->real || c->gpm) && !c->fault && !c->exited) step_trap(c);
        c->trap_skip = 0;
        if (c->jit_resume) { c->jit_resume = 0; c->jit_probe = 1; }
        uint64_t now = ++c->steps;                     // a tick each period crossed, a long REP several
        ticks(c, before, now);
    }
    return c->fault ? -1 : 0;
}

int cpu16_run_for(struct cpu16 *c, uint64_t n) {
    uint64_t until = c->steps + n;
    while (cpu16_run(c, until - c->steps) < 0) {
        // Real mode's divide error is INT 0 with IP at the DIV, as the 8086 raised it: a runtime that
        // hooked the vector reports it itself; the BIOS's default stops the program (bios16.c).
        if (c->real && !c->vm && c->fault == FAULT_DE && c->steps < until) {
            c->fault = FAULT_NONE;
            c->fault_why[0] = 0;
            c->ip = c->fault_ip;
            interrupt_real(c, 0);
            if (!c->fault) continue;
        }
        if (c->fault != FAULT_LIMIT && c->fault != FAULT_HALT) return -1;
        int halted = c->fault == FAULT_HALT;
        c->fault = FAULT_NONE;
        c->fault_why[0] = 0;
        return halted;
    }
    return 0;
}

void cpu16_irq_real(struct cpu16 *c, uint8_t n) {
    if (c->vm) cpu16_irq_gpm(c, n);
    else interrupt_real(c, n);
}

int cpu16_call_far(struct cpu16 *c, uint16_t sel, uint16_t off) {
    if (c->real) { cpu16_set_fault(c, FAULT_API, "a host call into real-mode code"); return -1; }
    if (!c->sentinel || desc_of(c, c->sentinel) == 0 || desc_of(c, c->sentinel)->kind != D_SENTINEL)
        c->sentinel = cpu16_alloc(c, D_SENTINEL, 0, 0xFFFF, 0);
    uint16_t sentinel = c->sentinel;
    if (!sentinel) { cpu16_set_fault(c, FAULT_API, "no selector for a callback"); return -1; }
    uint16_t cs = c->sreg[S_CS];
    uint32_t ip = c->ip;
    uint8_t cs32 = c->cs32;
    c->depth++;
    cpu16_push(c, sentinel);
    cpu16_push(c, (uint16_t)c->depth);
    far_jump(c, sel, off);
    int r = cpu16_run(c, 0);
    c->depth--;
    c->sreg[S_CS] = cs;
    c->ip = ip;
    set_cs32(c, cs32);
    return r;
}
