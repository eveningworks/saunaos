// dos16.c -- DOS itself, in the host (dos16.h): the memory arena of MCBs, a
// program's environment and PSP, the loader for .COM and MZ files, and INT
// 21h. DOS 5's answers where a program can tell (the version, the PSP's
// layout, the registers a program starts with), so what runs on MS-DOS
// finds what it expects. A function not here stops the program and says
// which, as w16 does for a missing Windows call.
//
// THE PROGRAM IS UNTRUSTED and DOS's own structures live in its memory, as
// they did: an MCB chain it overwrote is walked with every link bounded below
// the top of conventional memory, and fails the call (error 7) as DOS did.
#include "dos16.h"
#include "dosfs16.h"
#include "jit16.h"
#include "lin16.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "kappend.h"

enum { E_FUNC = 1, E_TOO_MANY = 4, E_MCB = 7, E_MEMORY = 8, E_BLOCK = 9 };

#define MCB_OWNER_FREE 0x0000u
#define MCB_OWNER_DOS  0x0008u

static void dos_data_init(struct dos16 *d);

// A handle's byte in the JFT (below, "handles"): 0 AUX, 1 CON, 2 PRN, from 3 a file of dosfs16.c's.
enum { SFT_AUX = 0, SFT_CON = 1, SFT_PRN = 2, SFT_FILE = 3, SFT_NONE = 0xFF };
static uint8_t *jft(struct dos16 *d, unsigned h);
static int sft_of(struct dos16 *d, unsigned h);
static void sft_ref(struct dos16 *d, int sft);
static void sft_init(struct dos16 *d);
static void child_jft(struct dos16 *d, uint8_t *to);
static void std_out(struct dos16 *d, const uint8_t *b, unsigned n);

static uint32_t at(uint16_t seg, uint16_t off) { return (uint32_t)seg * 16 + off; }
static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32le(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static uint32_t rd32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }

// --- memory: the MCB chain ------------------------------------------------------
// An MCB is the paragraph before its block: 'M' (another follows) or 'Z' (the last), the owner's
// PSP (0 free), the block's size in paragraphs, and from DOS 4 the owner's name in bytes 8-15.

struct mcb { uint16_t seg; uint8_t sig; uint16_t owner, size; };

static int mcb_read(struct dos16 *d, uint16_t seg, struct mcb *m) {
    if (seg < DOS16_FIRST_MCB || seg >= DOS16_MEM_TOP) return -1;
    m->seg = seg;
    m->sig = dos16_rd8(d, at(seg, 0));
    m->owner = rd16(d, at(seg, 1));
    m->size = rd16(d, at(seg, 3));
    if (m->sig != 'M' && m->sig != 'Z') return -1;
    if ((uint32_t)seg + 1 + m->size > DOS16_MEM_TOP) return -1;
    if (m->sig == 'M' && (uint32_t)seg + 1 + m->size >= DOS16_MEM_TOP) return -1;
    return 0;
}

static void mcb_write(struct dos16 *d, uint16_t seg, uint8_t sig, uint16_t owner, uint16_t size) {
    uint8_t *p = dos16_lin(d, at(seg, 0), 16);
    if (!p) return;
    p[0] = sig;
    p[1] = (uint8_t)owner; p[2] = (uint8_t)(owner >> 8);
    p[3] = (uint8_t)size; p[4] = (uint8_t)(size >> 8);
    memset(p + 5, 0, 11);
}

// Free blocks that follow `m` folded into it, as DOS folds them when it next walks past.
static void mcb_merge(struct dos16 *d, struct mcb *m) {
    struct mcb n;
    while (m->sig == 'M' && mcb_read(d, (uint16_t)(m->seg + 1 + m->size), &n) == 0 && n.owner == MCB_OWNER_FREE) {
        m->sig = n.sig;
        m->size = (uint16_t)(m->size + 1 + n.size);
        mcb_write(d, m->seg, m->sig, m->owner, m->size);
    }
}

// Split `m` after `paras`: the rest becomes a free block of its own.
static void mcb_split(struct dos16 *d, struct mcb *m, uint16_t paras) {
    if (m->size <= paras) return;
    uint16_t rest = (uint16_t)(m->size - paras - 1);
    mcb_write(d, (uint16_t)(m->seg + 1 + paras), m->sig, MCB_OWNER_FREE, rest);
    m->sig = 'M';
    m->size = paras;
}

// [para + paras) of conventional memory is about to be written by the host itself, not through
// the CPU's stores: code translated from what was there before goes (jit16.c).
static void jit_drop(struct dos16 *d, uint16_t para, uint32_t paras) {
    if (d->cpu.jit_lines) cpu16_jit_store(&d->cpu, d->mem + at(para, 0), paras * 16);
}

// `paras` taken for `owner` by 5801h's strategy, as MS-DOS 4.0's $ALLOC: the whole chain walked, its
// free blocks folded together, then the first block that fits (0), the first of the smallest (1), or
// the top of the last (2 and up: the block split high, the rest below it left free). Bits 6-7 ask for
// upper memory first, which w16 has none of. The block's segment, or 0 with *err and *largest set.
// A BLOCK GIVEN TO A NEW OWNER loses the translations of what was there, its MCB's paragraph too: the
// host writes environments, PSPs and program images into it directly, and the next program often
// lands on the last one's paragraphs.
static uint16_t mem_alloc(struct dos16 *d, uint16_t paras, uint16_t owner, int *err, uint16_t *largest) {
    uint8_t method = d->alloc_strategy & 0x3F;
    struct mcb m, pick = { 0 };
    int found = 0;
    *largest = 0;
    for (uint16_t seg = DOS16_FIRST_MCB;;) {
        if (mcb_read(d, seg, &m) < 0) { *err = E_MCB; return 0; }
        if (m.owner == MCB_OWNER_FREE) {
            mcb_merge(d, &m);
            if (m.size > *largest) *largest = m.size;
            if (m.size >= paras && (!found || method > 1 || (method == 1 && m.size < pick.size))) pick = m;
            if (m.size >= paras) found = 1;
        }
        if (m.sig == 'Z') break;
        seg = (uint16_t)(seg + 1 + m.size);
    }
    if (!found) { *err = E_MEMORY; return 0; }
    if (method > 1 && pick.size > paras) {             // split high: the program's block on top
        uint16_t below = (uint16_t)(pick.size - paras - 1);
        uint16_t top = (uint16_t)(pick.seg + 1 + below);
        mcb_write(d, top, pick.sig, owner, paras);
        mcb_write(d, pick.seg, 'M', MCB_OWNER_FREE, below);
        jit_drop(d, top, 1u + paras);
        return (uint16_t)(top + 1);
    }
    mcb_split(d, &pick, paras);
    mcb_write(d, pick.seg, pick.sig, owner, pick.size);
    jit_drop(d, pick.seg, 1u + pick.size);
    return (uint16_t)(pick.seg + 1);
}

// The MCB of the block at `block`, found by walking the chain -- never by trusting block - 1.
static int mem_find(struct dos16 *d, uint16_t block, struct mcb *m) {
    for (uint16_t seg = DOS16_FIRST_MCB;;) {
        if (mcb_read(d, seg, m) < 0) return E_MCB;
        if (seg + 1 == block) return 0;
        if (m->sig == 'Z' || seg + 1 > block) return E_BLOCK;
        seg = (uint16_t)(seg + 1 + m->size);
    }
}

static int mem_free(struct dos16 *d, uint16_t block) {
    struct mcb m;
    int e = mem_find(d, block, &m);
    if (e) return e;
    mcb_write(d, m.seg, m.sig, MCB_OWNER_FREE, m.size);
    return 0;
}

// Resize in place: shrink by splitting, grow into the free blocks after it. *largest is the most it could be.
static int mem_resize(struct dos16 *d, uint16_t block, uint16_t paras, uint16_t *largest) {
    struct mcb m;
    int e = mem_find(d, block, &m);
    if (e) return e;
    uint16_t owner = m.owner;
    mcb_merge(d, &m);
    *largest = m.size;
    if (paras > m.size) {
        mcb_write(d, m.seg, m.sig, owner, m.size);   // what it merged is now its own, as DOS leaves it
        return E_MEMORY;
    }
    mcb_split(d, &m, paras);
    mcb_write(d, m.seg, m.sig, owner, m.size);
    return 0;
}

static void mcb_name(struct dos16 *d, uint16_t block, const char *dos_path) {
    const char *base = strrchr(dos_path, '\\');
    base = base ? base + 1 : dos_path;
    uint8_t *n = dos16_lin(d, at((uint16_t)(block - 1), 8), 8);
    if (!n) return;
    memset(n, 0, 8);
    for (int i = 0; i < 8 && base[i] && base[i] != '.'; i++) n[i] = (uint8_t)base[i];
}

// --- the swappable data area ----------------------------------------------------------
// THE SDA IN DOS'S MEMORY, NOT C, IS WHERE EACH VIRTUAL MACHINE KEEPS ITS DOS STATE: WIN386's DOSMGR
// finds it through 5D06h and keeps a copy per VM, as it does MS-DOS's. C works on its own copies --
// d->psp, dosfs16.c's DTA and current drive, d->break_check -- and meets the SDA at every host call
// (bop()): sda_in() takes each field whose guest copy changed since sda_out() last wrote it (another
// VM's, swapped in), and sda_out() writes C's back. The CDS's folders likewise while paging is on,
// against what cds_sync() last wrote. A DTA set in protected mode (a selector) stays C's alone.
enum { SDA_DTA = 0x0C, SDA_PSP = 0x10, SDA_DRIVE = 0x16, SDA_BREAK = 0x17, SDA_SWAP = 0x18 };

static void sda_in(struct dos16 *d) {
    const uint8_t *s = dos16_lin(d, at(DOS16_DATA_SEG, DOS16_SDA_OFF), SDA_SWAP);
    if (!s) return;
    const uint8_t *l = d->sda_last;
    if (memcmp(s + SDA_DTA, l + SDA_DTA, 4)) w16_dos_set_dta(rd32le(s + SDA_DTA));
    if (memcmp(s + SDA_PSP, l + SDA_PSP, 2)) d->psp = (uint16_t)(s[SDA_PSP] | s[SDA_PSP + 1] << 8);
    if (s[SDA_DRIVE] != l[SDA_DRIVE] && s[SDA_DRIVE] < 26) w16_dos_set_drive((char)('A' + s[SDA_DRIVE]));
    if (s[SDA_BREAK] != l[SDA_BREAK]) d->break_check = s[SDA_BREAK] & 1;
    if (!d->cpu.pg) return;
    for (int k = 0; k < 26; k++) {
        const char *e = (const char *)dos16_lin(d, at(DOS16_DATA_SEG, (uint16_t)(DOS16_CDS_OFF + k * DOS16_CDS_ENTRY)), 0x43);
        if (!e || !memcmp(e, d->cds_last[k], 0x43)) continue;
        memcpy(d->cds_last[k], e, 0x43);
        if (e[0] == 'A' + k && e[1] == ':' && e[2] == '\\' && memchr(e, 0, 0x43)) w16_dos_cd(e);
    }
}

static void sda_out(struct dos16 *d) {
    uint8_t *s = dos16_lin(d, at(DOS16_DATA_SEG, DOS16_SDA_OFF), SDA_SWAP);
    if (!s) return;
    if (w16_dos_dta_real()) put32le(s + SDA_DTA, w16_dos_get_dta());
    put16(s + SDA_PSP, d->psp);
    s[SDA_DRIVE] = (uint8_t)(w16_dos_cwd()[0] - 'A');
    s[SDA_BREAK] = d->break_check;
    memcpy(d->sda_last, s, SDA_SWAP);
}

// --- the machine ------------------------------------------------------------------

static int ctrlc_ret(struct dos16 *d);
static int crit_ret(struct dos16 *d);
static int bop_call(struct cpu16 *c, uint8_t n);

// A hardware interrupt's handler (the timer's, the keyboard's, the mouse's): it never reaches DOS's state,
// so it skips the SDA's walk -- many a second, under WIN386 each a walk through the page tables.
static int irq_bop(struct cpu16 *c, uint8_t n) {
    if (n == DOS16_BOP_MOUSE || n == DOS16_BOP_VIDEO) return 1;
    if (n != DOS16_BOP_INT) return 0;
    const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
    return v && ((*v >= 0x08 && *v <= 0x0F) || (*v >= 0x70 && *v <= 0x77));
}

static int bop(struct cpu16 *c, uint8_t n) {
    struct dos16 *d = c->user;
    if (irq_bop(c, n)) return bop_call(c, n);
    sda_in(d);
    if (c->fault) return -1;                           // its page to map first: nothing done yet
    int r = bop_call(c, n);
    if (!c->fault || c->fault == FAULT_HALT) sda_out(d);
    return r;
}

static int bop_call(struct cpu16 *c, uint8_t n) {
    struct dos16 *d = c->user;
    if (n == DOS16_BOP_INT) {
        const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
        if (!v) return -1;
        c->ip = (uint16_t)(c->ip + 1);
        return bios16_int(d, *v);
    }
    if (n == DOS16_BOP_VIDEO) {
        const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
        if (!v) return -1;
        c->ip = (uint16_t)(c->ip + 1);
        return bios16_video(d, *v);
    }
    if (n == DOS16_BOP_SHELL) {
        const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
        if (!v) return -1;
        c->ip = (uint16_t)(c->ip + 1);
        return command16_bop(d, *v);
    }
    if (n == DOS16_BOP_MOUSE) {
        const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
        if (!v) return -1;
        c->ip = (uint16_t)(c->ip + 1);
        return mouse16_bop(d, *v);
    }
    if (n == DOS16_BOP_DPMI || n == DOS16_BOP_PMVEC || n == DOS16_BOP_RMCB || n == DOS16_BOP_PMEXC) {
        const uint8_t *v = cpu16_ptr32(c, c->sreg[S_CS], c->ip, 1, 0);
        if (!v) return -1;
        uint8_t sub = *v;
        c->ip = c->real ? (uint16_t)(c->ip + 1) : c->ip + 1;
        return dosdpmi16_bop(d, n, sub);
    }
    if (n == DOS16_BOP_XMS) {
        c->ip = (uint16_t)(c->ip + 1);
        return xms16_bop(d);
    }
    if (n == DOS16_BOP_CTRLC) return ctrlc_ret(d);
    if (n == DOS16_BOP_CRIT) return crit_ret(d);
    if (n == DOS16_BOP_EMM) return dos16_emm_switch(d);
    cpu16_set_fault(c, FAULT_INT, n == DOS16_BOP_CPM ? "the CP/M call (CALL 5) is not implemented"
                                                       : "an unknown host call");
    return -1;
}

// UPPER MEMORY AS AN EMPTY BUS (cpu16.h's CPU16_MMIO_BUS) while a driver's INIT runs: C800h-EFFFh read
// FFh and keep no store, as a PC's address space with no option ROM or RAM there -- EMM386 picks its
// page frame and upper memory where its write test finds nothing. The rest of the time it is the RAM
// it always was: a window left open would cost every access a check, and after INIT the driver's page
// tables decide what those addresses reach. Not under our own EMS, whose page frame is there.
#define UMA_LO 0xC8000u
#define UMA_LEN 0x28000u
static uint32_t bus_rd(struct cpu16 *c, uint32_t off, unsigned size) {
    (void)c, (void)off;
    return size == 4 ? 0xFFFFFFFFu : size == 2 ? 0xFFFFu : 0xFFu;
}
static void bus_wr(struct cpu16 *c, uint32_t off, uint32_t v, unsigned size) { (void)c, (void)off, (void)v, (void)size; }

int dos16_init(struct dos16 *d) {
    struct cpu16_desc *desc = d->cpu.desc;
    if (d->cpu.jit) jit16_free(&d->cpu);              // a DPMI program's translations go with its run
    dosdpmi16_free(d);
    xms16_free(d);
    ems16_free(d);
    command16_free(d);
    conline16_free(d);
    free(d->keyb.comp);
    free(d->boot_path);
    free(d->boot_tail);
    free(d->boot_line);
    sb16_free(d);
    voodoo16_free(d);
    gus16_free(d);
    cdrom16_reset();                                   // the drives stay: the window's, not the machine's
    memset(d, 0, sizeof *d);
    struct cpu16 *c = &d->cpu;
    if (lin16_init_at(c, 0, DOS16_MEM_SIZE) < 0) return -1;
    // The table stays for what comes after real mode (DPMI); a DOS run makes no selector yet.
    c->desc = desc ? desc : calloc(CPU16_MAX_DESC, sizeof *c->desc);
    if (!c->desc) return -1;
    memset(c->desc, 0, CPU16_MAX_DESC * sizeof *c->desc);
    d->mem = c->lin;
    memset(d->mem, 0, DOS16_MEM_SIZE);
    c->mmio[CPU16_MMIO_BUS].rd = bus_rd;               // closed until a driver's INIT (dos16_device_load())
    c->mmio[CPU16_MMIO_BUS].wr = bus_wr;
    c->user = d;
    c->bop = bop;
    c->wait_skip = !dos16_no_wait_skip;               // a wait loop's time passes idle (pc16.c's run loop)
    cpu16_set_real(c, 1);
    pc16_init(d);
    mouse16_init(d);
    bios16_init(d);
    dos_data_init(d);
    // INT 30h's slot holds a far jump to the CP/M entry, which a PSP's CALL F01D:FEF0 reaches through
    // the 1 MiB wrap -- here at its HMA twin, A20 being on.
    static const uint8_t cpm_jmp[5] = { 0xEA, 0x80, 0x00, 0x00, 0xF0 };
    memcpy(d->mem + 0xC0, cpm_jmp, 5);
    memcpy(d->mem + 0x1000C0, cpm_jmp, 5);
    mcb_write(d, DOS16_FIRST_MCB, 'Z', MCB_OWNER_FREE, (uint16_t)(DOS16_MEM_TOP - DOS16_FIRST_MCB - 1));
    d->con_scan = -1;
    d->state = DOS16_RUNNING;
    dos16_set_machine(d, &(struct dos16_machine){ DOS16_CARD_SB16, DOS16_EMM386, DOS16_MEM_MB_DEFAULT, DOS16_CPU_486, DOS16_3D_NONE,
                                                  DOS16_VIDEO_VGA, DOS16_SOUND2_NONE });
    return 0;
}

static int load_fail(struct dos16 *d, const char *why) {
    snprintf(d->stop, sizeof d->stop, "%s", why);
    d->state = DOS16_STOPPED;
    return -1;
}

// The PSP's fields EXEC and a program's end use. PSP_DTA is ours, in DOS's reserved bytes: the DTA
// a parent had when it started a child, given back when the child ends.
enum { PSP_END = 0x02, PSP_INT22 = 0x0A, PSP_PARENT = 0x16, PSP_ENV = 0x2C, PSP_SAVE_SP = 0x2E,
       PSP_SAVE_SS = 0x30, PSP_DTA = 0x44 };
#define ENV_MAX 0x8000u                                // DOS's bound on an environment

// A caller's registers as DOS's entry pushed them below its INT frame -- MS-DOS 4.0's user_environ
// (DOSSYM.INC): AX BX CX DX SI DI BP DS ES, then the INT's IP CS flags -- which a child's end pops back
// into its parent (Pinball Fantasies' tables EXEC their sound driver and read their own DS after it).
static const uint8_t g_world[] = { R_AX, R_BX, R_CX, R_DX, R_SI, R_DI, R_BP };
enum { WORLD_BYTES = 18 };

// The caller's world written below SS:SP and SS:SP of it kept in `psp` (2Eh), as every INT 21h did.
// The bytes below SP are the caller's to lose, as DOS's own pushes took them; each word wraps in SS.
static void save_world(struct dos16 *d, uint16_t psp) {
    struct cpu16 *c = &d->cpu;
    uint16_t ss = c->sreg[S_SS], sp = (uint16_t)(c->r[R_SP].w - WORLD_BYTES);
    uint16_t v[9];
    for (unsigned i = 0; i < 7; i++) v[i] = c->r[g_world[i]].w;
    v[7] = c->sreg[S_DS];
    v[8] = c->sreg[S_ES];
    for (unsigned i = 0; i < 9; i++) {
        dos16_wr8(d, at(ss, (uint16_t)(sp + i * 2)), (uint8_t)v[i]);
        dos16_wr8(d, at(ss, (uint16_t)(sp + i * 2 + 1)), (uint8_t)(v[i] >> 8));
    }
    wr16(d, at(psp, PSP_SAVE_SP), sp);
    wr16(d, at(psp, PSP_SAVE_SS), ss);
}

// The registers save_world() wrote at ss:sp, back: a child's end into its parent, INT 24h's Retry and Fail.
static void load_world(struct dos16 *d, uint16_t ss, uint16_t sp) {
    struct cpu16 *c = &d->cpu;
    uint16_t v[9];
    for (unsigned i = 0; i < 9; i++) v[i] = rd16(d, at(ss, (uint16_t)(sp + i * 2)));
    for (unsigned i = 0; i < 7; i++) c->r[g_world[i]].w = v[i];
    c->sreg[S_DS] = v[7];
    c->sreg[S_ES] = v[8];
}

// A copy of environment `src` (0: the first program's -- PATH, COMSPEC, and where the sound cards the
// machine has are, as their makers' installers set it: BLASTER, ULTRASND and ULTRADIR), then the program's
// own full name after a count of 1, in a block of at least `room` bytes -- what SET has to grow into.
static uint16_t make_env(struct dos16 *d, uint16_t src, const char *dos_path, unsigned room) {
    char vars[160];
    const char *bl = dos16_blaster(d);
    struct k_text t;
    K_TEXT_OVER(&t, vars);
    k_append(&t, "PATH=Z:\\\nCOMSPEC=" DOS16_COMSPEC "\n");
    if (bl[0]) k_append(&t, "BLASTER=%s\n", bl);
    if (d->has_gus) k_append(&t, "ULTRASND=" GUS16_ULTRASND "\n");
    if (d->has_gus && gus16_dir[0]) k_append(&t, "ULTRADIR=%s\n", gus16_dir);
    size_t strings = strlen(vars) + 1;                 // ends in the block's empty string
    for (char *p = vars; *p; p++) if (*p == '\n') *p = 0;
    const uint8_t *from = (const uint8_t *)vars;
    if (src) {                                         // up to its empty string, bounded by memory and 32 KiB
        uint32_t a = at(src, 0);
        size_t i = 0;
        while (a + i + 1 < DOS16_MEM_TOP * 16u && i + 1 < ENV_MAX && (dos16_rd8(d, a + i) || dos16_rd8(d, a + i + 1))) i++;
        strings = i + 2;                               // empty: its two zeros
        if (!(from = dos16_lin(d, a, (uint32_t)strings))) return 0;
    }
    size_t n = strings + 2 + strlen(dos_path) + 1;
    size_t block = n > room ? n : room;
    int err;
    uint16_t largest;
    uint8_t *copy = malloc(strings);                   // `from` may be a bounce buffer the next pointer reuses
    if (!copy) return 0;
    memcpy(copy, from, strings);
    uint16_t seg = mem_alloc(d, (uint16_t)((block + 15) / 16), MCB_OWNER_DOS, &err, &largest);
    if (!seg) { free(copy); return 0; }
    uint8_t *p = cpu16_touch(&d->cpu, at(seg, 0), (uint32_t)(block + 15) / 16 * 16, 1) ? 0
                 : dos16_lin(d, at(seg, 0), (uint32_t)(block + 15) / 16 * 16);
    if (!p) {                                          // a page to map first (WIN386's): nothing kept
        free(copy);
        mem_free(d, seg);
        return 0;
    }
    memset(p, 0, (block + 15) / 16 * 16);
    memcpy(p, copy, strings);
    free(copy);
    p += strings;
    *p++ = 1;
    *p++ = 0;
    memcpy(p, dos_path, strlen(dos_path) + 1);
    return seg;
}

// An empty FCB: drive 0 (the default), a blank name.
static void blank_fcb(uint8_t *f) {
    f[0] = 0;
    memset(f + 1, ' ', 11);
}

// An argument into a PSP's FCB, as COMMAND.COM parsed the first two (21h 29h's way).
static void parse_fcb(const char *arg, uint8_t *fcb) {
    memset(fcb, 0, 12);
    memset(fcb + 1, ' ', 11);
    if (!arg || !*arg || *arg == '/') return;
    if (arg[0] && arg[1] == ':') {
        fcb[0] = (uint8_t)(toupper((unsigned char)arg[0]) - 'A' + 1);
        arg += 2;
    }
    const char *bs = strrchr(arg, '\\');
    if (bs) arg = bs + 1;
    int i = 0;
    for (; *arg && *arg != '.' && i < 8; arg++) {
        if (*arg == '*') { while (i < 8) fcb[1 + i++] = '?'; break; }
        fcb[1 + i++] = (uint8_t)toupper((unsigned char)*arg);
    }
    while (*arg && *arg != '.') arg++;
    if (*arg == '.') arg++;
    for (i = 0; *arg && i < 3; arg++) {
        if (*arg == '*') { while (i < 3) fcb[9 + i++] = '?'; break; }
        fcb[9 + i++] = (uint8_t)toupper((unsigned char)*arg);
    }
}

void dos16_tail_fcbs(struct dos16 *d, uint16_t psp, const char *tail) {
    char words[2][DOS_PATH] = { "", "" };
    for (int w = 0; w < 2; w++) {
        while (*tail == ' ' || *tail == '\t' || *tail == ',' || *tail == ';' || *tail == '=') tail++;
        size_t k = 0;
        while (*tail && *tail != ' ' && *tail != '\t' && *tail != ',' && *tail != ';' && k < DOS_PATH - 1)
            words[w][k++] = *tail++;
        words[w][k] = 0;
    }
    uint8_t *f = dos16_lin(d, at(psp, 0x5C), 0x20);
    if (!f) return;
    parse_fcb(words[0], f);
    parse_fcb(words[1], f + 0x10);
}

// The AX (and BX) a program starts with: AL FFh when its first FCB names a drive DOS lacks, AH the same
// for the second -- EXEC.ASM's "default AX". A drive byte of 0 is the current drive, always there.
static uint16_t fcb_drives(uint8_t first, uint8_t second) {
    uint16_t ax = 0;
    if (first && (first > 26 || !w16_dos_root((char)('A' + first - 1)))) ax |= 0x00FF;
    if (second && (second > 26 || !w16_dos_root((char)('A' + second - 1)))) ax |= 0xFF00;
    return ax;
}

// A PSP. `parent` 0 is the first program's (its own parent, COMMAND.COM's way); a child's handles are
// its parent's first 20, each file shared as DOS shared them.
static void make_psp(struct dos16 *d, uint16_t psp, uint16_t end, uint16_t env, uint16_t parent,
                     const uint8_t *tail, unsigned tail_len) {
    // Built here and stored once: under paging the PSP may straddle two frames (a bounce buffer).
    uint8_t p[0x100] = { 0 };
    p[0] = 0xCD; p[1] = 0x20;                          // INT 20h
    put16(p + PSP_END, end);                           // the first paragraph past the program's block
    static const uint8_t call5[5] = { 0x9A, 0xF0, 0xFE, 0x1D, 0xF0 };   // CALL F01D:FEF0, the CP/M entry
    memcpy(p + 5, call5, 5);
    const uint8_t *vec = dos16_lin(d, 0x22 * 4, 12);  // INT 22h, 23h and 24h as they are
    if (vec) memcpy(p + PSP_INT22, vec, 12);
    put16(p + PSP_PARENT, parent ? parent : psp);
    static const uint8_t first_jft[20] = { 1, 1, 1, 0, 2, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    memcpy(p + 0x18, first_jft, sizeof first_jft);
    if (parent) {
        uint16_t saved = d->psp;
        d->psp = parent;
        child_jft(d, p + 0x18);
        d->psp = saved;
    }
    put16(p + PSP_ENV, env);
    put16(p + 0x32, 20);
    put16(p + 0x34, 0x18);
    put16(p + 0x36, psp);
    put16(p + 0x38, 0xFFFF);
    put16(p + 0x3A, 0xFFFF);
    p[0x40] = 6; p[0x41] = 22;                         // the version SETVER would report
    p[0x50] = 0xCD; p[0x51] = 0x21; p[0x52] = 0xCB;    // INT 21h; RETF
    blank_fcb(p + 0x5C);
    blank_fcb(p + 0x6C);
    // The tail as COMMAND.COM leaves it: its count, the bytes (the blank before the words included),
    // a CR not counted. 126 bytes at most.
    if (tail_len > 126) tail_len = 126;
    p[0x80] = (uint8_t)tail_len;
    memcpy(p + 0x81, tail, tail_len);
    p[0x81 + tail_len] = 0x0D;
    uint8_t *to = dos16_lin(d, at(psp, 0), 0x100);
    if (!to) return;
    memcpy(to, p, 0x100);
    for (unsigned h = 0; parent && h < 20; h++)        // the files it shares, once it holds them
        if (p[0x18 + h] != SFT_NONE) sft_ref(d, p[0x18 + h]);
}

// Where a loaded program starts.
struct start { uint16_t cs, ip, ss, sp; };

// A program into memory as EXEC loads one: its environment (a copy of `env_src`), its block -- a
// .COM all there is, an MZ file its load module plus minalloc to maxalloc -- the PSP, the image with
// its relocations. 0 and *psp, or a DOS error with *why; nothing is left allocated on an error.
static int load(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m, const char *dos_path,
                uint16_t env_src, unsigned env_room, uint16_t parent, const uint8_t *tail, unsigned tail_len,
                uint16_t *psp_out, struct start *st, const char **why) {
    *why = "the program is shorter than its header says";
    if (m->load_off > size || m->load_size > size - m->load_off) return 11;
    uint16_t env = make_env(d, env_src, dos_path, env_room);
    *why = "not enough memory for the program";
    if (!env) return E_MEMORY;
    int err;
    uint16_t largest;
    uint32_t image = (m->load_size + 15) / 16;
    uint32_t need = 0x10 + image + (m->com ? 0x10 : m->minalloc);   // a .COM's stack wants room too
    mem_alloc(d, 0xFFFF, MCB_OWNER_DOS, &err, &largest);              // asks only for the largest
    // MAXALLOC 0 LOADS HIGH (EXEC.ASM's exec_load_high): the whole largest block, the image at its top
    // as the header's pages size it, the paragraphs between the PSP and it the program's to use --
    // KRNL386 gives them to the DPMI host for its data, which would otherwise land on its stack.
    int high = !m->com && m->maxalloc == 0;
    uint32_t want = m->com || high ? largest : 0x10 + image + m->maxalloc;
    if (want > largest) want = largest;
    if (want < need) want = need;
    uint16_t psp = need <= largest ? mem_alloc(d, (uint16_t)want, MCB_OWNER_DOS, &err, &largest) : 0;
    if (!psp) {
        mem_free(d, env);
        return E_MEMORY;
    }
    uint16_t end = (uint16_t)(psp + want);
    uint16_t load_seg = (uint16_t)(psp + 0x10);
    if (high) {
        uint32_t pages = (uint32_t)(img[4] | img[5] << 8), hdr = (uint32_t)(img[8] | img[9] << 8);
        uint32_t res = pages * 32 > hdr ? pages * 32 - hdr : image;    // the resident length DOS reads
        if (res < image) res = image;
        if (res <= want - 0x10) load_seg = (uint16_t)(psp + want - res);
    }
    for (unsigned i = 0; i < m->nrelocs; i++) {        // every site bounded before anything is written
        uint16_t off, seg;
        mz_reloc(m, img, i, &off, &seg);
        uint32_t a = at((uint16_t)(load_seg + seg), 0) + off;   // the segment sum wraps as a 16-bit add did
        if (a < at(load_seg, 0) || a + 2 > at(end, 0)) {
            mem_free(d, psp);
            mem_free(d, env);
            *why = "a relocation points outside the program";
            return 11;
        }
    }
    // Every page it will write there present first (WIN386 maps a VM's memory on demand): the #PF
    // leaves nothing allocated, and the call runs again once the page is in.
    uint8_t *to = cpu16_touch(&d->cpu, at(psp, 0), 0x100, 1) || cpu16_touch(&d->cpu, at(load_seg, 0), image * 16 + 16, 1)
                  || (m->com && cpu16_touch(&d->cpu, at(psp, (uint16_t)((uint32_t)want * 16 < 0x10000 ? (uint32_t)want * 16 - 2 : 0xFFFE)), 2, 1))
                  ? 0 : dos16_lin(d, at(load_seg, 0), m->load_size ? m->load_size : 1);
    if (!to) {
        mem_free(d, psp);
        mem_free(d, env);
        *why = "not enough memory for the program";
        return E_MEMORY;
    }
    memcpy(to, img + m->load_off, m->load_size);
    cpu16_pg_commit(&d->cpu);                          // the image's bounce, before anything else is reached
    wr16(d, at((uint16_t)(env - 1), 1), psp);          // both blocks are the program's
    wr16(d, at((uint16_t)(psp - 1), 1), psp);
    mcb_name(d, psp, dos_path);
    make_psp(d, psp, end, env, parent, tail, tail_len);
    for (unsigned i = 0; i < m->nrelocs; i++) {
        uint16_t off, seg;
        mz_reloc(m, img, i, &off, &seg);
        uint32_t a = at((uint16_t)(load_seg + seg), 0) + off;
        wr16(d, a, (uint16_t)(rd16(d, a) + load_seg));
    }
    if (m->com) {
        uint32_t top = (uint32_t)want * 16 < 0x10000 ? (uint32_t)want * 16 - 2 : 0xFFFE;
        *st = (struct start){ psp, 0x100, psp, (uint16_t)top };
        wr16(d, at(psp, (uint16_t)top), 0);            // a RET goes to PSP:0000, INT 20h
    } else {
        *st = (struct start){ (uint16_t)(load_seg + m->cs), m->ip, (uint16_t)(load_seg + m->ss), m->sp };
    }
    *psp_out = psp;
    return 0;
}

// The registers DOS 5 starts a program with: AX and BX fcb_drives()'s.
static void start_regs(struct dos16 *d, uint16_t psp, const struct start *st, uint16_t drives) {
    struct cpu16 *c = &d->cpu;
    memset(c->r, 0, sizeof c->r);
    c->r[R_AX].w = c->r[R_BX].w = drives;
    c->r[R_CX].w = 0x00FF;
    c->r[R_DX].w = psp;
    c->r[R_BP].w = 0x091C;
    c->flags = cpu16_real_flags(c, 0x0202);
    c->sreg[S_DS] = c->sreg[S_ES] = psp;
    c->sreg[S_CS] = st->cs;
    c->ip = st->ip;
    c->sreg[S_SS] = st->ss;
    c->r[R_SP].w = st->sp;
    c->r[R_SI].w = (uint16_t)c->ip;
    c->r[R_DI].w = c->r[R_SP].w;
    c->sreg[S_FS] = c->sreg[S_GS] = 0;
}

// The first program, with no parent: what the host check runs directly, and the shell's start.
static int load_first(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m,
                      const char *dos_path, const uint8_t *tail, unsigned tail_len, unsigned env_room) {
    uint16_t psp;
    struct start st;
    const char *why;
    if (load(d, img, size, m, dos_path, 0, env_room, 0, tail, tail_len, &psp, &st, &why)) return load_fail(d, why);
    d->psp = psp;
    w16_dos_set_dta((uint32_t)psp << 16 | 0x80);       // the DTA starts as the PSP's tail, as DOS left it
    char words[128];                                   // its first two words in its FCBs, as COMMAND.COM's EXEC
    if (tail_len >= sizeof words) tail_len = sizeof words - 1;
    memcpy(words, tail, tail_len);
    words[tail_len] = 0;
    dos16_tail_fcbs(d, psp, words);
    start_regs(d, psp, &st, fcb_drives(dos16_rd8(d, at(psp, 0x5C)), dos16_rd8(d, at(psp, 0x6C))));
    d->state = DOS16_RUNNING;
    return 0;
}

int dos16_load(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m,
               const char *dos_path, const char *tail) {
    // w16 refuses a command line past 125 characters before it gets here.
    uint8_t t[127];
    size_t n = strlen(tail);
    if (n > 125) n = 125;
    if (n) {
        t[0] = ' ';
        memcpy(t + 1, tail, n);
        n++;
    }
    return load_first(d, img, size, m, dos_path, t, (unsigned)n, 0);
}

int dos16_boot_shell(struct dos16 *d, const char *dos_path, const char *tail) {
    free(d->boot_path);
    free(d->boot_tail);
    free(d->boot_line);
    d->boot_path = d->boot_tail = d->boot_line = 0;
    if (dos_path && (!(d->boot_path = strdup(dos_path)) || !(d->boot_tail = strdup(tail ? tail : ""))))
        return load_fail(d, "no memory for the command");
    if (!dos_path && tail && tail[0] && !(d->boot_line = strdup(tail))) return load_fail(d, "no memory for the command");
    uint32_t size;
    const uint8_t *img = command16_image(&size);
    struct mz_image m;
    mz_com(size, &m);
    return load_first(d, img, size, &m, DOS16_COMSPEC, (const uint8_t *)"", 0, 1024);
}

void dos16_stopped(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    // A service that stopped it faulted inside its stub: name the program's INT instead, from the
    // frame the INT pushed -- its return address, less the CD nn when that is what called.
    uint16_t cs = c->fault_cs;
    uint32_t ip = c->fault_ip;
    const uint8_t *f = cs == DOS16_BIOS_SEG ? cpu16_ptr(c, c->sreg[S_SS], c->r[R_SP].w, 4, 0) : 0;
    if (f) {
        ip = (uint16_t)(f[0] | f[1] << 8);
        cs = (uint16_t)(f[2] | f[3] << 8);
        const uint8_t *i = cpu16_ptr(c, cs, (uint16_t)(ip - 2), 1, 0);
        if (i && *i == 0xCD) ip = (uint16_t)(ip - 2);
    }
    snprintf(d->stop, sizeof d->stop, "%s at %04X:%04X: %s",
             c->fault == FAULT_API ? "DOS call failed" : cpu16_fault_name(c->fault), cs, (unsigned)ip, c->fault_why);
    d->state = DOS16_STOPPED;
}

void dos16_exit(struct dos16 *d, int code) {
    d->exit_code = code;
    d->cpu.exit_code = code;
    d->cpu.exited = 1;
}

void dos16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    vga16_snapshot(d, s);            // the picture and the cursor, as the card scans them out
    mouse16_snapshot(d, s);          // the mouse's cursor over it, as the driver would have drawn it
    // The program's name from its MCB; none for a shell -- ours by its state, or by its name before its
    // first instruction has made that.
    memset(s->prog, 0, sizeof s->prog);
    if (d->psp > DOS16_FIRST_MCB && d->psp < DOS16_MEM_TOP && !command16_is_shell(d, d->psp))
        for (int i = 0; i < 8; i++) {
            uint8_t ch = d->mem[at((uint16_t)(d->psp - 1), (uint16_t)(8 + i))];   // the window's thread: no page walk
            if (ch < 0x21 || ch > 0x7E) break;
            s->prog[i] = (char)ch;
        }
    if (!strcmp(s->prog, "COMMAND")) s->prog[0] = 0;
}

size_t dos16_screen_bytes(const struct dos16_screen *s) {
    size_t px = s->gfx ? (size_t)s->w * s->h * (s->gfx == 2 ? 4u : 1u) : 0;
    return offsetof(struct dos16_screen, idx) + px;
}

void dos16_screen_copy(struct dos16_screen *dst, const struct dos16_screen *src) {
    memcpy(dst, src, dos16_screen_bytes(src));
}

int dos16_screen_same(const struct dos16_screen *a, const struct dos16_screen *b) {
    size_t n = dos16_screen_bytes(a);
    return n == dos16_screen_bytes(b) && !memcmp(a, b, n);
}

static void steady_drop(struct dos16_steady *k) {
    free(k->shown);
    free(k->gone);
    *k = (struct dos16_steady){ .found = k->found };
}

void dos16_steady_free(struct dos16_steady *k) {
    steady_drop(k);
    k->found = 0;
}

// COUNTED FROM WHEN THE SHOWN VALUE WENT, NOT FROM WHEN THE NEW ONE SETTLED: a pixel that changes at
// every retrace (a scrolling picture) never settles, and would stand still for ever.
#define STEADY(shown, now) do { \
        for (size_t i = 0; i < n; i++) { \
            int same = (shown)[i] == (now)[i], g = same ? 0 : k->gone[i] + 1; \
            back += same && k->gone[i]; \
            went += g == 1; \
            if (g == DOS16_STEADY_HOLD) (shown)[i] = (now)[i], g = 0; \
            k->gone[i] = (uint8_t)g; \
        } \
    } while (0)

int dos16_steady(struct dos16_steady *k, struct dos16 *d, struct dos16_screen *s, enum dos16_steady_mode mode) {
    int moved = d->mouse_moved;
    d->mouse_moved = 0;
    size_t n = (size_t)s->w * s->h, px = s->gfx == 2 ? sizeof *s->rgb : sizeof *s->idx;
    int on = mode == DOS16_STEADY_ON || (mode == DOS16_STEADY_AUTO && k->found);
    if (!s->gfx || !n || mode == DOS16_STEADY_OFF || (!on && (s->gfx == 2 || n > DOS16_STEADY_AUTO_MAX))) {
        steady_drop(k);
        return 0;
    }
    if (!k->shown || k->gfx != s->gfx || k->w != s->w || k->h != s->h) {
        steady_drop(k);
        k->shown = malloc(n * px);
        k->gone = calloc(n, 1);
        if (!k->shown || !k->gone) {
            steady_drop(k);
            return 0;
        }
        k->gfx = s->gfx, k->w = s->w, k->h = s->h;
        memcpy(k->shown, s->idx, n * px);
        return 0;
    }
    uint32_t went = 0, back = 0;
    if (s->gfx == 2) STEADY((uint32_t *)k->shown, s->rgb);
    else STEADY((uint8_t *)k->shown, s->idx);
    if (on) {
        memcpy(s->idx, k->shown, n * px);
        return 0;
    }
    if (moved) {                                      // the second starts over
        k->pics = k->back_pics = 0;
        k->went = k->back = 0;
        return 0;
    }
    k->went += went, k->back += back;
    k->back_pics += back * 2000ull >= n;
    if (++k->pics < DOS16_STEADY_PICS) return 0;
    k->found = k->went * 50ull >= n && k->back_pics >= DOS16_STEADY_PICS / 8 && k->back * 8ull >= k->went * 7ull;
    k->pics = k->back_pics = 0;
    k->went = k->back = 0;
    return k->found;
}
#undef STEADY

void dos16_row_text(const struct dos16_screen *s, int r, char *out, unsigned cap) {
    unsigned n = 0;
    for (int col = 0; col < s->cols && n + 1 < cap; col++) out[n++] = (char)s->cells[(r * s->cols + col) * 2];
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}

// --- DOS's data, below the first MCB ----------------------------------------------

_Static_assert(DOS16_DATA_SEG > DOS16_IO_SEG && DOS16_INTRET_OFF < (DOS16_DATA_SEG - DOS16_IO_SEG) * 16u &&
               DOS16_MSCD_OFF + 22 <= (DOS16_FIRST_MCB - DOS16_DATA_SEG) * 16u &&
               DOS16_MSCD_OFF >= DOS16_CLOCK_OFF + 18 && DOS16_MEDIA_OFF >= DOS16_MSCD_OFF + 22,
               "DOS's data lies above IO.SYS's 0070h and fits below the first MCB");

// The tables INT 21h hands out pointers to: an empty DBCS table, the US code page 437's uppercase
// table for 80h-FFh, the filename terminators and the collating sequence.
static void dos_data_init(struct dos16 *d) {
    uint8_t *base = d->mem + at(DOS16_DATA_SEG, 0);
    wr16(d, at(DOS16_DATA_SEG, DOS16_DBCS_OFF), 0);
    memset(base + DOS16_SDA_OFF, 0, 0x20);
    // Programs lean on the SEGMENT: at the BIOS's F000h, Redguard's menu, which reads a missing picture's
    // size through a NULL pointer (its height is the word at 0000:0006), filled 61,440 lines of a table.
    d->mem[at(DOS16_IO_SEG, DOS16_INTRET_OFF)] = 0xCF;
    static const uint8_t intret[] = { 1, 3, 4 };
    for (unsigned i = 0; i < sizeof intret; i++) {
        wr16(d, intret[i] * 4u, DOS16_INTRET_OFF);
        wr16(d, intret[i] * 4u + 2, DOS16_IO_SEG);
    }
    base[DOS16_CASEMAP_OFF] = 0xCB;                    // the case map: a RETF, every character as it is
    base[DOS16_MEDIA_OFF] = 0xF8;
    // The list of lists, DOS 5's layout, as far as a program reads it (MEM walks the MCBs from -2 and
    // the device chain from NUL; WIN386 the SFT's blocks and the CDS, VSHARE the FCBs' block): no DPBs
    // or buffers to hand out (FFFF:FFFF), LASTDRIVE Z:, booted from C:, a 386.
    uint8_t *lol = base + DOS16_LOL_OFF;
    memset(lol - 2, 0, 0x70);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF - 2), DOS16_FIRST_MCB);
    static const uint16_t none[2] = { 0xFFFF, 0xFFFF };
    for (unsigned o = 0x00; o <= 0x14; o += 4) memcpy(lol + o, none, 4);   // the CDS and FCBs: below
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x04), DOS16_SFT_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x06), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x08), DOS16_CLOCK_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0A), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0C), DOS16_CON_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0E), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x10), 512);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1A), DOS16_FCBS_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1C), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_FCBS_OFF), 0xFFFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_FCBS_OFF + 2), 0xFFFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_FCBS_OFF + 4), 0);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1E), 0);
    lol[0x20] = 0;                                     // block devices: drives are SaunaOS folders
    lol[0x21] = 26;
    // The device chain: NUL (in the list itself), CON, CLOCK$. Their entry points are a RETF.
    static const struct { uint16_t off, next, attr; const char *name; } dev[] = {
        { DOS16_LOL_OFF + 0x22, DOS16_CON_OFF, 0x8004, "NUL     " },
        { DOS16_CON_OFF, DOS16_CLOCK_OFF, 0x8013, "CON     " },
        { DOS16_CLOCK_OFF, 0xFFFF, 0x8008, "CLOCK$  " },
    };
    for (unsigned i = 0; i < 3; i++) {
        uint32_t a = at(DOS16_DATA_SEG, dev[i].off);
        wr16(d, a, dev[i].next);
        wr16(d, a + 2, dev[i].next == 0xFFFF ? 0xFFFF : DOS16_DATA_SEG);
        wr16(d, a + 4, dev[i].attr);
        wr16(d, a + 6, DOS16_CASEMAP_OFF);
        wr16(d, a + 8, DOS16_CASEMAP_OFF);
        memcpy(d->mem + a + 10, dev[i].name, 8);
    }
    lol[0x3F] = 15;                                    // BUFFERS=15
    lol[0x43] = 3;                                     // the boot drive, C:
    lol[0x44] = 1;                                     // a 386
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x66), 0xFFFF);   // no upper memory
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x16), DOS16_CDS_OFF);   // the CDS, LASTDRIVE's entries
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x18), DOS16_DATA_SEG);
    sft_init(d);
    d->cds_gen = 0;                                    // written at the first DOS call
    static const uint8_t upper_hi[128] = {
        0x80, 0x9A, 0x45, 0x41, 0x8E, 0x41, 0x8F, 0x80, 0x45, 0x45, 0x45, 0x49, 0x49, 0x49, 0x8E, 0x8F,
        0x90, 0x92, 0x92, 0x4F, 0x99, 0x4F, 0x55, 0x55, 0x59, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F,
        0x41, 0x49, 0x4F, 0x55, 0xA5, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF,
    };
    wr16(d, at(DOS16_DATA_SEG, DOS16_UPPER_OFF), 128);
    for (unsigned i = 0; i < 128; i++) base[DOS16_UPPER_OFF + 2 + i] = i < 48 ? upper_hi[i] : (uint8_t)(0x80 + i);
    static const uint8_t term[] = { 0x16, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x20, 0x02, 0x0E,
                                    '.', '"', '/', '\\', '[', ']', ':', '|', '<', '>', '+', '=', ';', ',' };
    memcpy(base + DOS16_TERM_OFF, term, sizeof term);
    wr16(d, at(DOS16_DATA_SEG, DOS16_COLLATE_OFF), 256);
    for (unsigned i = 0; i < 256; i++) {
        uint8_t ch = (uint8_t)i;
        if (ch >= 'a' && ch <= 'z') ch = (uint8_t)(ch - 32);
        else if (ch >= 0x80) ch = base[DOS16_UPPER_OFF + 2 + (ch - 0x80)];
        base[DOS16_COLLATE_OFF + 2 + i] = ch;
    }
}

// --- INT 21h --------------------------------------------------------------------

// The console's output: a TAB to the next multiple of 8, everything else to the BIOS teletype.
static void con_out(struct dos16 *d, uint8_t ch) {
    if (ch != 9) { bios16_tty(d, ch); return; }
    do bios16_tty(d, ' ');
    while (dos16_rd8(d, DOS16_BDA_SEG * 16u + 0x50) & 7 && !d->cpu.fault);
}

static void con_str(struct dos16 *d, const char *s) {
    while (*s) con_out(d, (uint8_t)*s++);
}

static int fail(struct dos16 *d, int err) {
    d->cpu.r[R_AX].w = (uint16_t)err;
    w16_dos_set_error(err);
    bios16_ret_flag(d, F_CF, 1);
    return 0;
}

static int ok(struct dos16 *d) {
    bios16_ret_flag(d, F_CF, 0);
    return 0;
}

static void set_al(struct dos16 *d, uint8_t v) { d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | v); }

// --- the console's input --------------------------------------------------------
// Keys come from the BIOS's buffer (kbd16.c). A call with no key waits in the BIOS's way: the BOP
// runs again once an interrupt has come (bios16_wait()), so a function that reads several keys
// keeps its progress in d (the line being typed) rather than on the program's stack.

enum { KEY_NONE = -1, KEY_BREAK = -2 };

// Ctrl-C typed where DOS checks for it: "^C", then INT 23h. Unhooked, it ends the program, as DOS's
// own handler did; a program's handler runs with CF clear and returns to DOS16_CTRLC_STUB, where
// ctrlc_ret() judges how it returned.
static int ctrl_c(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    con_str(d, "^C\r\n");
    conline16_end(d);
    d->line_len = 0;
    d->conin_pos = d->conin_len = 0;
    uint16_t off = rd16(d, 0x23 * 4), seg = rd16(d, 0x23 * 4 + 2);
    if (seg == DOS16_BIOS_SEG && off == 0x0100u + 0x23 * 5) {
        dos16_terminate(d, 0, DOS16_END_CTRL_C);
        return 0;
    }
    d->conc_cs = c->sreg[S_CS];
    d->conc_ip = (uint16_t)(c->ip - 4);                // the INT 21h stub's BOP, to run the call again
    d->conc_sp = c->r[R_SP].w;
    c->sreg[S_CS] = DOS16_BIOS_SEG;
    c->ip = DOS16_CTRLC_STUB - 2;                      // its INT 23h, run next
    c->flags &= (uint16_t)~F_CF;
    return 0;
}

// INT 23h's handler back, judged as MS-DOS's CNTCHAND did: SP where it was (IRET) runs the call again
// with the registers the handler left; SP moved (RETF) drops the flags word, then CF -- the handler's,
// not the dropped word's -- set ends the program as Ctrl-C, clear runs the call again.
static int ctrlc_ret(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (c->r[R_SP].w != d->conc_sp) {
        c->r[R_SP].w = (uint16_t)(c->r[R_SP].w + 2);
        if (c->flags & F_CF) {
            dos16_terminate(d, 0, DOS16_END_CTRL_C);
            return 0;
        }
    }
    c->sreg[S_CS] = d->conc_cs;
    c->ip = d->conc_ip;
    c->jit_probe = 1;
    return 0;
}

// --- INT 24h, the critical error ---------------------------------------------------------------
// A drive with no disc in it (dosfs16.h's W16_NO_DISC) met by a call: MS-DOS 4.0's HardErr raised INT
// 24h on the caller's stack and judged the reply (CTRLC.ASM). Only "not ready" reaches here.

enum { CRIT_FAIL = 0x08, CRIT_RETRY = 0x10, CRIT_IGNORE = 0x20, CRIT_DIR = 0x04 };   // AH's bits
enum { CRIT_ALLOWED = CRIT_FAIL | CRIT_RETRY };       // a directory's read: no Ignore, as DOS gave it

// What a failed call answers: the error mapped through its own list, as SYS_RET_ERR's ETAB_LK did --
// "not ready" is in none, so it becomes the list's last (MS_TABLE.ASM's I21_MAP_E_TAB); a call with no
// list keeps it. 59h says 83, "fail on INT 24".
static uint16_t crit_fail_code(uint8_t fn) {
    static const uint8_t last[][2] = { { 0x39, 5 }, { 0x3A, 5 }, { 0x3B, 3 }, { 0x3C, 5 }, { 0x3D, 5 },
                                        { 0x41, 5 }, { 0x43, 5 }, { 0x47, 15 }, { 0x4B, 5 }, { 0x4E, 18 },
                                        { 0x4F, 18 }, { 0x56, 5 }, { 0x5A, 5 }, { 0x5B, 5 }, { 0x6C, 5 } };
    for (unsigned i = 0; i < sizeof last / sizeof last[0]; i++)
        if (last[i][0] == fn) return last[i][1];
    return E_NOT_READY;
}

static void crit_fail(struct dos16 *d, uint8_t fn) {
    d->cpu.r[R_AX].w = crit_fail_code(fn);
    w16_dos_set_error(83);
    bios16_ret_flag(d, F_CF, 1);
}

// INT 24h for call `fn`, its caller's registers saved below the INT frame at SS:SP (save_world()): the
// handler runs with SP at them, as DOS's user_SP, and AH the flags, AL the drive (0 A:), DI 02h (not
// ready), BP:SI the device -- MSCDEX's. Its reply comes back to DOS16_CRIT_STUB.
static int critical(struct dos16 *d, uint8_t fn, char drive) {
    struct cpu16 *c = &d->cpu;
    d->crit_active = 1;
    d->crit_fn = fn;
    d->crit_ss = c->sreg[S_SS];
    d->crit_sp = c->r[R_SP].w;
    d->crit_cs = c->sreg[S_CS];
    d->crit_ip = (uint16_t)c->ip;                      // the INT 21h stub's IRET; its BOP 4 bytes before
    c->r[R_SP].w = (uint16_t)(c->r[R_SP].w - WORLD_BYTES);
    c->r[R_AX].w = (uint16_t)((CRIT_ALLOWED | CRIT_DIR) << 8 | (uint8_t)(drive - 'A'));
    c->r[R_DI].w = 0x0002;
    c->r[R_BP].w = DOS16_DATA_SEG;
    c->r[R_SI].w = DOS16_MSCD_OFF;
    c->sreg[S_CS] = DOS16_BIOS_SEG;
    c->ip = DOS16_CRIT_STUB - 2;                       // its INT 24h, run next
    return 0;
}

// The handler's reply in AL, triaged as HardErr's: an answer not allowed falls back -- Ignore and Retry
// to Fail, Fail to Abort -- and 2 or anything past 3 is Abort, the program ended as a critical error.
// Retry and Fail put the caller's registers back from the frame; Retry runs the call again as asked.
static int crit_ret(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    unsigned reply = c->r[R_AX].w & 0xFF;
    d->crit_active = 0;
    if ((reply == 0 && !(CRIT_ALLOWED & CRIT_IGNORE)) || (reply == 1 && !(CRIT_ALLOWED & CRIT_RETRY))) reply = 3;
    if (reply == 3 && !(CRIT_ALLOWED & CRIT_FAIL)) reply = 2;
    if (reply == 2 || reply > 3) {
        dos16_terminate(d, 0, DOS16_END_CRITICAL);
        return 0;
    }
    c->sreg[S_SS] = d->crit_ss;
    c->r[R_SP].w = d->crit_sp;
    load_world(d, d->crit_ss, (uint16_t)(d->crit_sp - WORLD_BYTES));
    c->sreg[S_CS] = d->crit_cs;
    c->ip = reply == 1 ? (uint16_t)(d->crit_ip - 4) : d->crit_ip;
    c->jit_probe = 1;
    if (reply != 1) crit_fail(d, d->crit_fn);
    return 0;
}

// The next key's character, the extended key's scan code on the call after its 00h; KEY_NONE when
// none waits, KEY_BREAK after Ctrl-C has been handled (`brk`: this function checks for it).
static int con_key(struct dos16 *d, int brk) {
    if (d->con_scan >= 0) {
        int s = d->con_scan;
        d->con_scan = -1;
        return s;
    }
    if (brk && d->break_pending) {                     // Ctrl+Break, read as the Ctrl-C it is to DOS
        d->break_pending = 0;
        ctrl_c(d);
        return KEY_BREAK;
    }
    int w;                                             // what INT 16h 00h gives, as DOS's CON read it --
    do w = kbd16_take_plain(d); while (w == 0);        // not Ctrl+Break's 0000h, which is no key
    if (w < 0) return KEY_NONE;
    if (brk && (w & 0xFF) == 3) { ctrl_c(d); return KEY_BREAK; }
    if ((w & 0xFF) == 0) {
        d->con_scan = w >> 8;
        return 0;
    }
    return w & 0xFF;
}

// Type a line of at most max-1 characters into d->line (conline16.c), with `tmpl` (NULL: the last line
// typed) as its template: 1 when Enter ended it, 0 when the call is waiting for a key (or Ctrl-C was
// handled).
static int read_line(struct dos16 *d, unsigned max, const uint8_t *tmpl, unsigned tlen) {
    if (!d->line_active) conline16_begin(d, 0, tmpl, tlen, 0);
    for (;;) {
        int ch = con_key(d, 1);
        if (ch == KEY_BREAK) return 0;
        if (ch == KEY_NONE) { bios16_wait(d); return 0; }
        if (conline16_key(d, ch, max)) return 1;
    }
}

static int f01(struct dos16 *d) {                      // a key, echoed
    int ch = con_key(d, 1);
    if (ch == KEY_BREAK) return 0;
    if (ch == KEY_NONE) return bios16_wait(d);
    if (ch) { uint8_t e = (uint8_t)ch; std_out(d, &e, 1); }
    set_al(d, (uint8_t)ch);
    return 0;
}

static int f07(struct dos16 *d) {                      // 07h raw, 08h with Ctrl-C: no echo
    int ch = con_key(d, (d->cpu.r[R_AX].w >> 8) == 0x08);
    if (ch == KEY_BREAK) return 0;
    if (ch == KEY_NONE) return bios16_wait(d);
    set_al(d, (uint8_t)ch);
    return 0;
}

// The console functions' output (01h's echo, 02h, 06h, 09h) goes to STANDARD OUTPUT, handle 1, as on
// DOS 2+: redirected to a file it lands there, to NUL (an installer quietening the UNPACK it runs) nowhere.
// Handle 1 closed keeps the screen -- a choice, not checked against DOS.
static void std_out(struct dos16 *d, const uint8_t *b, unsigned n) {
    if (sft_of(d, 1) < 0) {
        for (unsigned i = 0; i < n; i++) con_out(d, b[i]);
        return;
    }
    dos16_write(d, 1, b, n);
}

static int f02(struct dos16 *d) {
    uint8_t ch = (uint8_t)d->cpu.r[R_DX].w;
    std_out(d, &ch, 1);
    set_al(d, (uint8_t)d->cpu.r[R_DX].w);
    return 0;
}

static int f06(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_DX].w & 0xFF) != 0xFF) return f02(d);
    int ch = con_key(d, 0);                            // input that never waits
    bios16_ret_flag(d, F_ZF, ch == KEY_NONE);
    set_al(d, ch == KEY_NONE ? 0 : (uint8_t)ch);
    return 0;
}

static int f09(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t buf[256];
    unsigned n = 0;
    for (uint32_t i = 0; i < 0x10000; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p || *p == '$') break;
        buf[n++] = *p;
        if (n == sizeof buf) { std_out(d, buf, n); n = 0; }
    }
    if (n) std_out(d, buf, n);
    set_al(d, '$');
    return 0;
}

// A line into DS:DX: byte 0 its room, byte 1 the count typed, then the characters and a CR.
static int f0a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t *b = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 2, 1);
    if (!b) return -1;
    unsigned max = b[0], tlen = b[1];
    if (!max) return 0;
    // The buffer's own text is the template when it ends in its CR, as a caller reusing it left it.
    uint8_t *t = !d->line_active && tlen && tlen < max ? cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 3 + tlen, 0) : 0;
    if (t && t[2 + tlen] != '\r') t = 0;
    if (!read_line(d, max, t ? t + 2 : 0, t ? tlen : 0)) return 0;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 2 + d->line_len + 1, 1);
    if (!p) return -1;
    p[1] = (uint8_t)d->line_len;
    memcpy(p + 2, d->line, d->line_len);
    p[2 + d->line_len] = '\r';
    return 0;
}

static int f0b(struct dos16 *d) {                      // a key waiting: AL FFh
    int w = kbd16_peek(d, 0);
    if (w >= 0 && (w & 0xFF) == 3) { kbd16_peek(d, 1); return ctrl_c(d); }
    set_al(d, w >= 0 || d->con_scan >= 0 ? 0xFF : 0x00);
    return 0;
}

static int f0c(struct dos16 *d) {                      // the buffer emptied, then AL's input function
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (!d->line_active)                               // not again while 0Ah waits on its own call
        while (kbd16_peek(d, 1) >= 0) {}
    c->r[R_AX].w = (uint16_t)(al << 8 | al);
    int r;
    switch (al) {
    case 0x01: r = f01(d); break;
    case 0x06: r = f06(d); break;
    case 0x07: case 0x08: r = f07(d); break;
    case 0x0A: r = f0a(d); break;
    default: r = 0; break;
    }
    return r;                                          // AH stays AL's: a call that waits comes back to it, not to the flush
}

// --- handles: the PSP's job file table ------------------------------------------
// A handle is an index into the running program's JFT (PSP:34h, PSP:32h entries), and its byte an
// entry of DOS's system file table (dos16.h's `sft`): 0 AUX, 1 CON, 2 PRN -- the devices the PSP
// starts with, for good -- and from 3 an entry per open, a file or a device by name. Dup'd handles
// share the entry, and so its position, as DOS's did; `refs` counts them, and the entry goes with the
// last (a file closed).

_Static_assert(DOS16_SFT_OFF + 6 + 5 * DOS16_SFT_ENTRY <= DOS16_SFT2_OFF &&
               DOS16_SFT2_OFF + 6 + (DOS16_FILES - 5) * DOS16_SFT_ENTRY <= DOS16_FCBS_OFF &&
               DOS16_FCBS_OFF + 6 <= DOS16_CDS_OFF &&
               DOS16_CDS_OFF + 26 * DOS16_CDS_ENTRY <= DOS16_DATA_END &&
               DOS16_DATA_SEG * 16u + DOS16_DATA_END <= DOS16_FIRST_MCB * 16u, "DOS's data fits below the first MCB");

static uint8_t *jft(struct dos16 *d, unsigned h) {
    uint16_t n = rd16(d, at(d->psp, 0x32));
    uint16_t off = rd16(d, at(d->psp, 0x34)), seg = rd16(d, at(d->psp, 0x36));
    if (h >= n) return 0;
    return dos16_lin(d, at(seg, off) + h, 1);
}

static int sft_of(struct dos16 *d, unsigned h) {
    uint8_t *j = jft(d, h);
    return j && *j != SFT_NONE && d->sft[*j].kind != DOS16_SFT_FREE ? *j : -1;
}

static int sft_kind(const struct dos16 *d, int sft) { return sft >= 0 && sft < SFT_NONE ? d->sft[sft].kind : DOS16_SFT_FREE; }
static int sft_file(const struct dos16 *d, int sft) { return sft_kind(d, sft) == DOS16_SFT_FILE; }

// The running program's first 20 handles as its child gets them (4Bh and 55h): not those opened with
// mode 80h. Windows opens every module and font so; inherited, they left a DOS box no handle to open its program by.
static void child_jft(struct dos16 *d, uint8_t *to) {
    for (unsigned h = 0; h < 20; h++) {
        const uint8_t *j = jft(d, h);
        to[h] = j && *j != SFT_NONE && !d->sft[*j].no_inherit ? *j : SFT_NONE;
    }
}

int dos16_handle_is_con(struct dos16 *d, unsigned h) { return sft_kind(d, sft_of(d, h)) == DOS16_SFT_CON; }

// Entry `sft` as MS-DOS's SFT holds it, where its mirror is (the first DOS16_FILES): the count of
// handles, the open mode, the device word -- a device's as IOCTL 00h answers, a file's its drive --
// its device header, the name as an FCB spells it and the owner. What WIN386 and TSRs read; the files
// themselves are dosfs16.c's, so the size, the position and the clusters stay 0.
static void sft_mirror(struct dos16 *d, int sft) {
    if (sft < 0 || sft >= DOS16_FILES) return;
    uint32_t a = sft < 5 ? at(DOS16_DATA_SEG, (uint16_t)(DOS16_SFT_OFF + 6 + sft * DOS16_SFT_ENTRY))
                         : at(DOS16_DATA_SEG, (uint16_t)(DOS16_SFT2_OFF + 6 + (sft - 5) * DOS16_SFT_ENTRY));
    uint8_t *e = dos16_lin(d, a, DOS16_SFT_ENTRY);
    if (!e) return;
    const struct dos16_sft *f = &d->sft[sft];
    memset(e, 0, DOS16_SFT_ENTRY);
    if (f->kind == DOS16_SFT_FREE) return;
    put16(e + 0x00, sft < SFT_FILE ? 1 : f->refs);
    put16(e + 0x02, 0x0002);                           // read and write
    int file = f->kind == DOS16_SFT_FILE || f->kind == DOS16_SFT_SHELL;
    uint16_t dev = f->kind == DOS16_SFT_CON ? 0x80D3 : f->kind == DOS16_SFT_SHELL ? 0x0040 | ('Z' - 'A')
                 : file ? 0x0042 : 0x80C0;            // a file: its drive, not written
    put16(e + 0x05, (uint16_t)(dev | (f->no_inherit ? 0x1000 : 0)));
    if (!file) {                                       // the device's header in the chain
        put16(e + 0x07, f->kind == DOS16_SFT_CON ? DOS16_CON_OFF : DOS16_LOL_OFF + 0x22);
        put16(e + 0x09, DOS16_DATA_SEG);
    }
    memcpy(e + 0x20, f->name, 11);
    put16(e + 0x31, f->owner);
}

// An open's mode with 80h: no child program gets a handle to it (child_jft()).
static void keep_from_children(struct dos16 *d, int sft, unsigned mode) {
    if (sft < SFT_FILE || !(mode & 0x80)) return;
    d->sft[sft].no_inherit = 1;
    sft_mirror(d, sft);
}

// A free entry from 3 up taken for `kind` (a file: dosfs16.c's handle fh; `dos_name` its DOS name,
// the FCB-style name the mirror shows), its count still 0; -1 when the table is full.
static int sft_take(struct dos16 *d, int kind, unsigned fh, const char *dos_name) {
    for (int i = SFT_FILE; i < SFT_NONE; i++) {
        struct dos16_sft *f = &d->sft[i];
        if (f->kind != DOS16_SFT_FREE) continue;
        *f = (struct dos16_sft){ .kind = (uint8_t)kind, .fh = (uint16_t)fh, .owner = d->psp };
        memset(f->name, ' ', 11);
        const char *b = dos_name ? dos_name : "";
        for (const char *p = b; *p; p++) if (*p == '\\' || *p == '/' || (*p == ':' && p[1])) b = p + 1;   // "CON:" a device's
        unsigned k = 0;
        for (; *b && *b != '.' && *b != ':' && k < 8; b++) f->name[k++] = (char)toupper((unsigned char)*b);
        while (*b && *b != '.') b++;
        if (*b == '.') b++;
        for (k = 8; *b && k < 11; b++) f->name[k++] = (char)toupper((unsigned char)*b);
        return i;
    }
    return -1;
}

// One more JFT entry names `sft`.
static void sft_ref(struct dos16 *d, int sft) {
    if (sft < SFT_FILE || sft >= SFT_NONE || d->sft[sft].kind == DOS16_SFT_FREE) return;
    d->sft[sft].refs++;
    sft_mirror(d, sft);
}

static int new_handle(struct dos16 *d, uint8_t sft) {
    for (unsigned h = 0;; h++) {
        uint8_t *j = jft(d, h);
        if (!j) return -1;
        if (*j == SFT_NONE) {
            *j = sft;
            sft_ref(d, sft);
            return (int)h;
        }
    }
}

// One JFT entry fewer names `sft`: with the last the entry goes, a file closed.
static void drop_sft(struct dos16 *d, int sft) {
    if (sft < SFT_FILE || sft >= SFT_NONE) return;
    struct dos16_sft *f = &d->sft[sft];
    if (f->kind == DOS16_SFT_FREE || (f->refs && --f->refs)) { sft_mirror(d, sft); return; }
    if (f->kind == DOS16_SFT_FILE) w16_file_close(f->fh);
    f->kind = DOS16_SFT_FREE;
    sft_mirror(d, sft);
}

// The table at the machine's start: the three devices every PSP's JFT names, and the mirror's two
// blocks chained from the list of lists.
static void sft_init(struct dos16 *d) {
    memset(d->sft, 0, sizeof d->sft);
    static const char names[3][12] = { "AUX        ", "CON        ", "PRN        " };
    for (int i = 0; i < SFT_FILE; i++) {
        d->sft[i].kind = (uint8_t)(i == SFT_AUX ? DOS16_SFT_AUX : i == SFT_CON ? DOS16_SFT_CON : DOS16_SFT_PRN);
        memcpy(d->sft[i].name, names[i], 11);
    }
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF), DOS16_SFT2_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF + 2), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF + 4), 5);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT2_OFF), 0xFFFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT2_OFF + 2), 0xFFFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT2_OFF + 4), DOS16_FILES - 5);
    for (int i = 0; i < DOS16_FILES; i++) sft_mirror(d, i);
}

// The current directory structure as MS-DOS keeps it, LASTDRIVE (Z:) entries of 58h bytes: each
// drive's folder, "physical" (4000h) when the drive is there, its root's backslash at 2. What WIN386
// asks after (it stops with "Insufficient memory or address space" without one); the folders
// themselves are dosfs16.c's, rewritten here whenever they change.
static void cds_sync(struct dos16 *d) {
    for (int k = 0; k < 26; k++) {
        uint8_t *e = dos16_lin(d, at(DOS16_DATA_SEG, (uint16_t)(DOS16_CDS_OFF + k * DOS16_CDS_ENTRY)), DOS16_CDS_ENTRY);
        if (!e) return;
        const char *cwd = w16_dos_drive_cwd((char)('A' + k));
        memset(e, 0, DOS16_CDS_ENTRY);
        snprintf((char *)e, 0x43, "%s", cwd ? cwd : "A:\\");
        if (!cwd) e[0] = (uint8_t)('A' + k);
        for (int i = 0; e[i]; i++) e[i] = (uint8_t)toupper(e[i]);
        put16(e + 0x43, cwd ? 0x4000 : 0);
        put16(e + 0x49, 0xFFFF);                       // the folder's cluster: not looked at
        put16(e + 0x4F, 2);
    }
    d->cds_gen = w16_dos_folders_gen();                 // written whole: else the next call tries again
    for (int k = 0; k < 26; k++) {
        const uint8_t *e = dos16_lin(d, at(DOS16_DATA_SEG, (uint16_t)(DOS16_CDS_OFF + k * DOS16_CDS_ENTRY)), 0x43);
        if (e) memcpy(d->cds_last[k], e, 0x43);
    }
}

int dos16_sft_adopt(struct dos16 *d, int fh) {
    int sft = fh < 0 ? -1 : sft_take(d, DOS16_SFT_FILE, (unsigned)fh, 0);
    if (sft < 0) { if (fh >= 0) w16_file_close((unsigned)fh); return -1; }
    sft_ref(d, sft);
    return sft;
}

int dos16_sft_handle(const struct dos16 *d, int sft) {
    return sft_file(d, sft) && d->sft[sft].refs ? d->sft[sft].fh : -1;
}

void dos16_sft_drop(struct dos16 *d, int sft) { drop_sft(d, sft); }

// A file dosfs16.c opened, given a handle in the JFT; -1 (and the file closed) when it is full.
static int adopt(struct dos16 *d, unsigned fh, const char *dos_name) {
    int sft = sft_take(d, DOS16_SFT_FILE, fh, dos_name);
    int h = sft < 0 ? -1 : new_handle(d, (uint8_t)sft);
    if (h < 0) {
        if (sft >= 0) d->sft[sft].kind = DOS16_SFT_FREE;
        w16_file_close(fh);
    }
    return h;
}

// A file call that takes a handle in BX, with BX made dosfs16.c's for the call; its result's CF goes
// to the frame the IRET restores.
static int file_call(struct dos16 *d, int sft) {
    struct cpu16 *c = &d->cpu;
    uint16_t bx = c->r[R_BX].w;
    int reading = (c->r[R_AX].w >> 8) == 0x3F;
    c->r[R_BX].w = d->sft[sft].fh;
    int r = w16_dos_file(c);
    c->r[R_BX].w = bx;
    if (r < 0) return r;
    // A read into a device's window (a planar VGA's) landed in the arena behind it (file16.c writes
    // through cpu16_ptr, which the windows do not see): through the card, as the CPU's stores would go.
    // DS is a selector when protected mode called (Jazz Jackrabbit reads its sprites so): its base.
    uint32_t at = (uint32_t)c->sreg[S_DS] * 16u;
    if (reading && c->mmio_on && !(c->flags & F_CF) && (c->real || cpu16_linear_base(c, c->sreg[S_DS], &at) == 0)) {
        at += c->r[R_DX].w;
        for (uint32_t i = 0, n; i < c->r[R_AX].w; i += n) {   // a dword at a time where one fits
            uint8_t *p = d->mem + at + i;
            n = c->r[R_AX].w - i >= 4 && !((at + i) & 3) ? 4 : 1;
            int k = cpu16_mmio_hit(c, p, n);
            if (k >= 0) cpu16_mmio_store(c, k, p, (uint32_t)p[0] | (n == 4 ? (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0), n);
        }
    }
    bios16_ret_flag(d, F_CF, (c->flags & F_CF) != 0);
    return 0;
}

// Read from CON the way DOS's cooked console did: a line typed (with echo and editing), CR LF added,
// handed out over as many reads as the program makes.
static int con_read(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (d->conin_pos >= d->conin_len) {
        if (!read_line(d, 128, 0, 0)) return 0;
        con_out(d, '\n');
        memcpy(d->conin, d->line, d->line_len);
        d->conin_len = d->line_len;
        d->conin_pos = 0;
        if (!(d->conin_len && d->conin[0] == 0x1A)) {     // a line that starts with Ctrl-Z is the end of the file
            d->conin[d->conin_len++] = '\r';
            d->conin[d->conin_len++] = '\n';
        } else {
            d->conin_len = 0;
            c->r[R_AX].w = 0;
            return ok(d);
        }
    }
    unsigned n = c->r[R_CX].w, left = d->conin_len - d->conin_pos;
    if (n > left) n = left;
    uint8_t *p = n ? cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, n, 1) : 0;
    if (n && !p) return -1;
    if (n) memcpy(p, d->conin + d->conin_pos, n);
    d->conin_pos += n;
    c->r[R_AX].w = (uint16_t)n;
    return ok(d);
}

// One program's handles closed, as DOS closed them when it ended.
static void close_handles(struct dos16 *d) {
    for (unsigned h = 0;; h++) {
        uint8_t *j = jft(d, h);
        if (!j) break;
        if (*j != SFT_NONE) {
            int sft = *j;
            *j = SFT_NONE;
            drop_sft(d, sft);
        }
    }
}

// The machine's end: every file still open, whichever program of the chain holds it.
void dos16_release(struct dos16 *d) {
    for (unsigned sft = SFT_FILE; sft < SFT_NONE; sft++)
        if (d->sft[sft].kind == DOS16_SFT_FILE && d->sft[sft].refs) w16_file_close(d->sft[sft].fh);
    sft_init(d);
    memset(d->fcb_owner, 0, sizeof d->fcb_owner);
}

// The device a name opens (dosfs16.c's w16_dos_device()): its kind (dos16.h's DOS16_SFT_*), or -1 for
// a file. AUX, NUL, COMn and CLOCK$ have nothing attached.
static int device_kind(const char *dos_name) {
    const char *dev = w16_dos_device(dos_name);
    if (!dev) return -1;
    if (!strcmp(dev, "CON")) return DOS16_SFT_CON;
    return !strcmp(dev, "PRN") || !strncmp(dev, "LPT", 3) ? DOS16_SFT_PRN : DOS16_SFT_AUX;
}

// A character device an installed driver put in the chain (dos16_device_load()) named by `dos_name`,
// its folder and extension aside: EMM386's EMMXXXX0, which a program opens to find EMS.
static int chain_device(struct dos16 *d, const char *dos_name) {
    const char *b = dos_name;
    for (const char *p = dos_name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    char want[8];
    unsigned n = 0;
    for (; n < 8 && b[n] && b[n] != '.'; n++) want[n] = (char)(b[n] >= 'a' && b[n] <= 'z' ? b[n] - 32 : b[n]);
    if (!n || (b[n] && b[n] != '.')) return 0;
    memset(want + n, ' ', 8 - n);
    uint32_t a = at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x22);
    for (unsigned hops = 0; hops < 64; hops++) {
        const uint8_t *name = dos16_lin(d, a + 10, 8);
        if ((rd16(d, a + 4) & 0x8000) && name && !memcmp(name, want, 8)) return 1;
        uint16_t off = rd16(d, a), seg = rd16(d, a + 2);
        if (off == 0xFFFF) return 0;
        a = at(seg, off);
        if (a + 18 > DOS16_MEM_SIZE) return 0;
    }
    return 0;
}

static int f3c(struct dos16 *d) {                      // create, open, create-new, extended open: a file into the JFT
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    uint16_t at = ah == 0x6C ? c->r[R_SI].w : c->r[R_DX].w;
    char name[DOS_PATH];
    int named = cpu16_str(c, c->sreg[S_DS], at, name, sizeof name) >= 0;
    int kind = named ? device_kind(name) : -1;
    uint16_t mode = ah == 0x3D ? c->r[R_AX].w : ah == 0x6C ? c->r[R_BX].w : 0;   // before the call answers in AX
    // EMM386's device: how a program finds EMS by name -- a character device that answers IOCTL, as
    // NUL's entry does.
    if (named && ah == 0x3D && d->ems && ems16_is_device(d, name)) {
        dos16_emm_look(d, DOS16_REFUSED_EMM);
        kind = DOS16_SFT_AUX;
    }
    // An installed driver's character device, the same way: IOCTL's answers, nothing read or written.
    if (named && kind < 0 && (ah == 0x3D || ah == 0x6C) && chain_device(d, name)) kind = DOS16_SFT_AUX;
    if (kind >= 0) {                                   // a device: an entry of its own, as each open took
        int sft = sft_take(d, kind, 0, name);
        int h = sft < 0 ? -1 : new_handle(d, (uint8_t)sft);
        if (h < 0) {
            if (sft >= 0) d->sft[sft].kind = DOS16_SFT_FREE;
            return fail(d, E_TOO_MANY);
        }
        keep_from_children(d, sft, mode);
        c->r[R_AX].w = (uint16_t)h;
        if (ah == 0x6C) c->r[R_CX].w = 1;               // opened
        return ok(d);
    }
    int r = w16_dos_file(c);
    if (r < 0) return r;
    if ((c->flags & F_CF) && named && (ah == 0x3D || ah == 0x6C) && !(mode & 7) && !strcasecmp(name, DOS16_COMSPEC)) {
        int sft = sft_take(d, DOS16_SFT_SHELL, 0, name), h = sft < 0 ? -1 : new_handle(d, (uint8_t)sft);
        if (h < 0) {
            if (sft >= 0) d->sft[sft].kind = DOS16_SFT_FREE;
            return fail(d, E_TOO_MANY);
        }
        keep_from_children(d, sft, mode);
        c->r[R_AX].w = (uint16_t)h;
        if (ah == 0x6C) c->r[R_CX].w = 1;
        return ok(d);
    }
    if (c->flags & F_CF) return fail(d, c->r[R_AX].w);
    int h = adopt(d, c->r[R_AX].w, named ? name : 0);
    if (h < 0) return fail(d, E_TOO_MANY);
    keep_from_children(d, sft_of(d, (unsigned)h), mode);
    c->r[R_AX].w = (uint16_t)h;
    return ok(d);
}

static int f2c(struct dos16 *d);

// Create a unique file (5Ah), MS-DOS's own shape (FILE.ASM's $CreateTempFile): a '\' added unless the
// folder ends in one, the clock's CX:DX as 8 hex digits, and 5Bh tried until a name is free. The clock
// stands still inside one call here, so a taken name tries the next number.
static int f5a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t seg = c->sreg[S_DS], at = c->r[R_DX].w, attr = c->r[R_CX].w;
    char dir[DOS_PATH];
    if (cpu16_str(c, seg, at, dir, sizeof dir) < 0) return fail(d, E_PATH);
    if (attr & ~0x27) return fail(d, E_ACCESS);         // only read-only, hidden, system and archive
    size_t n = strlen(dir);
    int sep = n && (dir[n - 1] == '\\' || dir[n - 1] == '/');
    uint8_t *tail = cpu16_ptr(c, seg, (uint16_t)(at + n), sep ? 9 : 10, 1);
    if (!tail) return -1;
    if (!sep) *tail++ = '\\';
    f2c(d);
    uint32_t t = (uint32_t)c->r[R_CX].w << 16 | c->r[R_DX].w;
    for (unsigned tries = 0, denied = 0; tries < 1000; tries++, t++) {
        char name[9];
        snprintf(name, sizeof name, "%08X", (unsigned)t);
        memcpy(tail, name, 9);
        c->r[R_AX].w = 0x5B00;
        c->r[R_CX].w = attr;
        c->r[R_DX].w = at;
        int r = w16_dos_file(c);
        if (r < 0) return r;
        if (!(c->flags & F_CF)) {
            int h = adopt(d, c->r[R_AX].w, name);
            if (h < 0) return fail(d, E_TOO_MANY);
            c->r[R_AX].w = (uint16_t)h;
            return ok(d);
        }
        // Exists, or taken: the next name -- access denied only a few times, which a read-only drive
        // answers every one.
        if (c->r[R_AX].w != 0x50 && (c->r[R_AX].w != E_ACCESS || ++denied == 8)) break;
    }
    return fail(d, c->r[R_AX].w);
}

static int f3e(struct dos16 *d) {
    uint8_t *j = jft(d, d->cpu.r[R_BX].w);
    if (!j || *j == SFT_NONE) return fail(d, E_HANDLE);
    int sft = *j;
    *j = SFT_NONE;
    drop_sft(d, sft);
    return ok(d);
}

static int f3f(struct dos16 *d) {                      // read, write
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w), writing = (c->r[R_AX].w >> 8) == 0x40;
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft_file(d, sft)) return file_call(d, sft);
    if (sft_kind(d, sft) == DOS16_SFT_SHELL) {
        if (writing) return fail(d, E_ACCESS);
        uint32_t size, pos = d->sft[sft].fh, n = c->r[R_CX].w;
        const uint8_t *img = command16_image(&size);
        if (pos > size) pos = size;
        if (n > size - pos) n = size - pos;
        uint8_t *to = n ? cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, n, 1) : 0;
        if (n && !to) return -1;
        if (n) memcpy(to, img + pos, n);
        d->sft[sft].fh = (uint16_t)(pos + n);
        c->r[R_AX].w = (uint16_t)n;
        return ok(d);
    }
    if (sft_kind(d, sft) != DOS16_SFT_CON) {           // AUX and PRN: nothing attached -- writes go, reads end at once
        c->r[R_AX].w = writing ? c->r[R_CX].w : 0;
        return ok(d);
    }
    if (!writing) return con_read(d);
    for (uint32_t i = 0; i < c->r[R_CX].w; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p) return -1;
        con_out(d, *p);
    }
    c->r[R_AX].w = c->r[R_CX].w;
    return ok(d);
}

static int f57(struct dos16 *d) {                      // a file's date and time: a device has none
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft_file(d, sft)) return file_call(d, sft);
    if ((c->r[R_AX].w & 0xFF) == 0) c->r[R_CX].w = c->r[R_DX].w = 0;
    return ok(d);
}

static int f42(struct dos16 *d) {                      // seek: a device has no position to move
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft_file(d, sft)) return file_call(d, sft);
    if (sft_kind(d, sft) == DOS16_SFT_SHELL) {
        uint32_t size;
        command16_image(&size);
        uint8_t how = (uint8_t)c->r[R_AX].w;
        if (how > 2) return fail(d, E_FUNC);
        uint32_t to = ((uint32_t)c->r[R_CX].w << 16 | c->r[R_DX].w) + (how == 1 ? d->sft[sft].fh : how == 2 ? size : 0);
        d->sft[sft].fh = (uint16_t)(to > size ? size : to);   // wrapping as DOS's 32 bits do; reads past the end get 0
        c->r[R_AX].w = (uint16_t)to;
        c->r[R_DX].w = (uint16_t)(to >> 16);
        return ok(d);
    }
    c->r[R_AX].w = c->r[R_DX].w = 0;
    return ok(d);
}

// IOCTL. 00h a handle's device word: CON is stdin, stdout, the fast console, cooked; a file is on
// its drive. 01h sets it (raw or cooked: kept as cooked). 06h/07h: always ready. 08h fixed disk,
// 09h/0Ah local.
static int f44(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    int sft = al <= 0x07 || al == 0x0A ? sft_of(d, c->r[R_BX].w) : 0;
    if (sft < 0) return fail(d, E_HANDLE);
    switch (al) {
    case 0x00:
        if (sft_kind(d, sft) == DOS16_SFT_CON) c->r[R_DX].w = 0x80D3;
        else if (sft_kind(d, sft) == DOS16_SFT_SHELL) c->r[R_DX].w = 0x0040 | ('Z' - 'A');   // not written
        else if (!sft_file(d, sft)) c->r[R_DX].w = d->ems && !memcmp(d->sft[sft].name, "EMMXXXX0", 8)
                                                       ? 0xC0C0 : 0x80C0;   // bit 14: 4402h answers -- WIN386 asks
        else c->r[R_DX].w = (uint16_t)((w16_dos_cwd()[0] - 'A') & 0x1F);
        c->r[R_AX].w = c->r[R_DX].w;
        return ok(d);
    case 0x01:
        return ok(d);
    case 0x06: case 0x07: {
        int ready = 1;
        if (al == 0x06 && sft_kind(d, sft) == DOS16_SFT_CON) ready = kbd16_peek(d, 0) >= 0;
        if (al == 0x06 && sft_file(d, sft)) {          // a file is ready until its end
            unsigned fh = d->sft[sft].fh;
            long pos = w16_file_seek(fh, 0, 1), end = w16_file_seek(fh, 0, 2);
            w16_file_seek(fh, pos, 0);
            ready = pos < end;
        }
        set_al(d, ready ? 0xFF : 0x00);
        return ok(d);
    }
    case 0x08: {                                       // BL's drive: removable (A:) or fixed
        int fixed = w16_dos_fixed((uint8_t)c->r[R_BX].w);
        if (fixed < 0) return fail(d, E_DRIVE);
        c->r[R_AX].w = (uint16_t)fixed;
        return ok(d);
    }
    case 0x02: {                                       // read control data: EMMXXXX0's alone answers
        uint16_t n = c->r[R_CX].w;
        uint8_t *buf = n ? cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, n, 1) : 0;
        if (c->fault) return -1;
        int got = buf && sft_kind(d, sft) == DOS16_SFT_AUX && !memcmp(d->sft[sft].name, "EMMXXXX0", 8)
                      ? ems16_ioctl_read(d, buf, n) : -1;
        if (got < 0) return fail(d, E_FUNC);
        if (d->psp == d->emm_probe_psp) d->emm_probe_psp = 0;   // it found EMS and took it: no refusal
        c->r[R_AX].w = (uint16_t)got;
        return ok(d);
    }
    case 0x09: case 0x0A:
        c->r[R_DX].w = 0;
        return ok(d);
    default:
        return fail(d, E_FUNC);
    }
}

static int f45(struct dos16 *d) {                      // dup
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    int h = new_handle(d, (uint8_t)sft);
    if (h < 0) return fail(d, E_TOO_MANY);
    c->r[R_AX].w = (uint16_t)h;
    return ok(d);
}

static int f46(struct dos16 *d) {                      // force dup: CX becomes BX's, closed first if open
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    uint8_t *j = jft(d, c->r[R_CX].w);
    if (sft < 0 || !j) return fail(d, E_HANDLE);
    if (*j == sft) return ok(d);                       // already the same file: dropping it first would close it
    if (*j != SFT_NONE) drop_sft(d, *j);
    *j = (uint8_t)sft;
    sft_ref(d, sft);
    return ok(d);
}

static int f67(struct dos16 *d) {                      // more handles: a bigger JFT in a block of the program's own
    struct cpu16 *c = &d->cpu;
    uint16_t want = c->r[R_BX].w, n = rd16(d, at(d->psp, 0x32));
    if (want <= n) return ok(d);
    if (want > 255) return fail(d, E_TOO_MANY);
    int err;
    uint16_t largest, seg = mem_alloc(d, (uint16_t)((want + 15) / 16), d->psp, &err, &largest);
    if (!seg) return fail(d, err);
    uint8_t old[255];
    for (unsigned h = 0; h < n; h++) { const uint8_t *j = jft(d, h); old[h] = j ? *j : SFT_NONE; }
    uint16_t old_seg = rd16(d, at(d->psp, 0x36));
    uint8_t *to = dos16_lin(d, at(seg, 0), want);
    if (!to) { mem_free(d, seg); return d->cpu.fault ? -1 : fail(d, E_MEMORY); }
    memset(to, SFT_NONE, want);
    memcpy(to, old, n);
    if (old_seg != d->psp) mem_free(d, old_seg);       // a table an earlier 67h made
    wr16(d, at(d->psp, 0x32), want);
    wr16(d, at(d->psp, 0x34), 0);
    wr16(d, at(d->psp, 0x36), seg);
    return ok(d);
}

// --- the rest ---------------------------------------------------------------------

static int f00(struct dos16 *d) { dos16_terminate(d, 0, DOS16_END_NORMAL); return 0; }
static int f0d(struct dos16 *d) { (void)d; return 0; }    // disk reset: nothing is cached
static int f2e(struct dos16 *d) { d->verify = (uint8_t)(d->cpu.r[R_AX].w & 1); return 0; }   // verify on, off
static int f54(struct dos16 *d) { set_al(d, d->verify); return 0; }

// 2Ch, 2Dh: the time of day is the BIOS's tick count (40:6C), as MS-DOS's CLOCK$ keeps it -- EMULATED
// time, like INT 1Ah's 00h, with hundredths (a tick is ~5.5). A program timing itself by 2Ch must not
// see the host's clock: a headless run outran it, and SQ4 sat a minute behind its Wait cursor. The
// arithmetic is MS-DOS 4.0's MSCLOCK.ASM, both ways truncated, so 12:34:56.78 set reads back .77.
#define TICK_CS_NUM 327680u       // centiseconds = ticks x 5 x 65536 / 59659 (65536 x 100 / 1193180 Hz)
#define TICK_CS_DEN 59659u
static uint32_t bda_ticks(struct dos16 *d) {
    uint32_t a = DOS16_BDA_SEG * 16u + 0x6C;
    return (uint32_t)rd16(d, a) | (uint32_t)rd16(d, a + 2) << 16;
}
static int f2c(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t cs = (uint32_t)((uint64_t)bda_ticks(d) * TICK_CS_NUM / TICK_CS_DEN), s = cs / 100;
    c->r[R_CX].w = (uint16_t)((s / 3600 % 24) << 8 | (s / 60 % 60));
    c->r[R_DX].w = (uint16_t)((s % 60) << 8 | (cs % 100));
    return 0;
}
static int f2d(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    unsigned h = c->r[R_CX].w >> 8, m = c->r[R_CX].w & 0xFF, s = c->r[R_DX].w >> 8, cs = c->r[R_DX].w & 0xFF;
    if (h > 23 || m > 59 || s > 59 || cs > 99) {
        set_al(d, 0xFF);
        return 0;
    }
    uint64_t total = ((uint64_t)(h * 3600 + m * 60 + s) * 100 + cs) * TICK_CS_DEN;
    uint32_t t = (uint32_t)(total / TICK_CS_NUM), a = DOS16_BDA_SEG * 16u + 0x6C;   // 23:59:59.99 is 1573039
    wr16(d, a, (uint16_t)t);
    wr16(d, a + 2, (uint16_t)(t >> 16));
    dos16_wr8(d, a + 4, 0);                             // 40:70, midnight passed: not now
    set_al(d, 0);
    return 0;
}
void dos16_clock(struct dos16 *d, uint8_t ah) { (void)(ah == 0x2D ? f2d(d) : f2c(d)); }
static int f25(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    wr16(d, v, c->r[R_DX].w);
    wr16(d, v + 2, c->sreg[S_DS]);
    return 0;
}
static int f30(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    c->r[R_AX].w = 0x1606;                             // DOS 6.22, MS-DOS's last: its own tools want it exactly
    c->r[R_BX].w = 0xFF00;                             // OEM FFh (Microsoft), no serial number
    c->r[R_CX].w = 0;
    return 0;
}
static int f33(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w & 0xFF) {
    case 0: c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | d->break_check); return 0;
    case 1: d->break_check = (uint8_t)(c->r[R_DX].w & 1); return 0;
    case 5: c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | 3); return 0;   // booted from C:
    case 6: c->r[R_BX].w = 0x1606; c->r[R_DX].w = 0; return 0;                 // the true version
    default: set_al(d, 0xFF); return 0;
    }
}
static int f34(struct dos16 *d) {                      // the InDOS flag: never set while a program runs
    d->cpu.sreg[S_ES] = DOS16_DATA_SEG;
    d->cpu.r[R_BX].w = DOS16_INDOS_OFF;
    return 0;
}
static int f35(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    c->r[R_BX].w = rd16(d, v);
    c->sreg[S_ES] = rd16(d, v + 2);
    return 0;
}
static int f37(struct dos16 *d) {                      // the switch character: '/', and it stays
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) == 0) {
        c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | '/');
        set_al(d, 0);
    } else {
        set_al(d, (c->r[R_AX].w & 0xFF) == 1 ? 0 : 0xFF);
    }
    return 0;
}

// The United States' country information, DOS's 34-byte block: the date's order, the currency, the
// separators, and the case map's far address.
static void country_info(struct dos16 *d, uint8_t *p) {
    memset(p, 0, 34);
    p[0] = 0;                                          // month, day, year
    p[2] = '$';
    p[7] = ',';
    p[9] = '.';
    p[11] = '-';
    p[13] = ':';
    p[15] = 0;                                         // the currency symbol before the amount
    p[16] = 2;                                         // decimal places
    p[17] = 0;                                         // 12-hour clock
    p[18] = 0xCB;                                      // the case map: a RETF
    p[19] = 0;
    p[20] = (uint8_t)(DOS16_DATA_SEG & 0xFF);
    p[21] = (uint8_t)(DOS16_DATA_SEG >> 8);
    p[22] = ',';
    (void)d;
}

static int f38(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) != 0 || c->r[R_DX].w == 0xFFFF) return ok(d);   // setting it: kept as it is
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 34, 1);
    if (!p) return -1;
    country_info(d, p);
    p[18] = (uint8_t)DOS16_CASEMAP_OFF;
    p[19] = (uint8_t)(DOS16_CASEMAP_OFF >> 8);
    c->r[R_BX].w = 1;
    c->r[R_AX].w = 1;
    return ok(d);
}

static int f48(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    int err;
    uint16_t largest;
    uint16_t seg = mem_alloc(d, c->r[R_BX].w, d->psp, &err, &largest);
    if (!seg) {
        c->r[R_BX].w = largest;
        return fail(d, err);
    }
    c->r[R_AX].w = seg;
    return ok(d);
}
static int f49(struct dos16 *d) {
    uint16_t seg = d->cpu.sreg[S_ES];
    int err = mem_free(d, seg);
    if (!err) dosdpmi16_freed(d, seg);
    return err ? fail(d, err) : ok(d);
}
static int f4a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t largest = 0;
    int err = mem_resize(d, c->sreg[S_ES], c->r[R_BX].w, &largest);
    if (err) {
        c->r[R_BX].w = largest;
        return fail(d, err);
    }
    return ok(d);                                      // PSP:2 stays: MS-DOS 6.22 keeps it (DOS/32A reads it)
}
static int f4c(struct dos16 *d) { dos16_terminate(d, (uint8_t)d->cpu.r[R_AX].w, DOS16_END_NORMAL); return 0; }
static int f4d(struct dos16 *d) {                      // the last child's end, once
    d->cpu.r[R_AX].w = d->ret_code;
    d->ret_code = 0;
    return ok(d);
}
static int f31(struct dos16 *d) {                      // stay resident: DX paragraphs of the PSP's block kept
    struct cpu16 *c = &d->cpu;
    uint16_t keep = c->r[R_DX].w < 6 ? 6 : c->r[R_DX].w, largest;
    if (mem_resize(d, d->psp, keep, &largest) == 0) wr16(d, at(d->psp, PSP_END), (uint16_t)(d->psp + keep));
    dos16_terminate(d, (uint8_t)c->r[R_AX].w, DOS16_END_RESIDENT);
    return 0;
}
// --- EXEC and a program's end ------------------------------------------------------
// A child runs in the memory its parent left, with its own PSP and a copy of the parent's first 20
// handles. DOS keeps where the parent resumes in the child's PSP (INT 22h at 0Ah) and the parent's
// SS:SP in the parent's PSP (2Eh): the stack there holds the parent's registers and the frame of its
// INT 21h, which a child's end pops, as DOS's IRET to the INT 22h address did -- every register as the
// parent left it, CF clear.

#define EXEC_FILE_MAX (DOS16_MEM_TOP * 16u)       // no program larger than conventional memory loads

// An ASCIZ string at seg:off, at most cap-1 bytes; -1 when it does not end within them.
static int far_string(struct dos16 *d, uint16_t seg, uint16_t off, char *out, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        const uint8_t *p = cpu16_ptr(&d->cpu, seg, (uint16_t)(off + i), 1, 0);
        if (!p) return -1;
        out[i] = (char)*p;
        if (!*p) return 0;
    }
    return -1;
}

static uint8_t *read_program(const char *host, uint32_t *size) {
    FILE *f = fopen(host, "rb");
    if (!f) return 0;
    uint8_t *buf = malloc(EXEC_FILE_MAX);
    size_t n = buf ? fread(buf, 1, EXEC_FILE_MAX, f) : 0;
    fclose(f);
    *size = (uint32_t)n;
    return buf;
}

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    if (n < t) return 0;
    for (size_t i = 0; i < t; i++) {
        char a = s[n - t + i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (a != tail[i]) return 0;
    }
    return 1;
}

// --- installable device drivers (dos16.h) ------------------------------------------------
//
// SYSINIT's shape (MS-DOS 4's SYSCONF.ASM): the image at offset 0 of the largest free block, INIT's
// 26-byte request with the block's end as the memory it may use and the command line after DEVICE=,
// then the block cut to the break address INIT answered. Ours is a block of DOS's own (owner 8),
// named for the file as MEM /C shows a DOS 5 driver's.

enum { RQ_LEN = 26, RQ_STATUS = 3, RQ_BREAK = 14, RQ_ARGS = 18, RQ_DRIVE = 22 };

int dos16_device_load(struct dos16 *d, const char *dos_name, uint16_t req_seg, uint16_t req_off, uint16_t args_seg,
                      uint16_t args_off, uint16_t *seg_out, uint16_t *strat, uint16_t *intr, const char **why) {
    char host[1024], full[DOS_PATH * 2];
    *why = "the driver is not there";
    if (w16_dos_path(dos_name, host, sizeof host, 0, full, sizeof full)) return -1;
    uint32_t size;
    uint8_t *img = read_program(host, &size);
    if (!img) return -1;
    struct mz_image m;
    *why = "the driver is not a DOS driver";
    if (mz_open(img, size, &m) < 0 || m.load_off > size || m.load_size > size - m.load_off || m.load_size < 18) {
        free(img);
        return -1;
    }
    int err;
    uint16_t largest = 0;
    mem_alloc(d, 0xFFFF, MCB_OWNER_DOS, &err, &largest);   // asks only for the largest
    uint32_t image = (m.load_size + 15) / 16;
    uint16_t seg = image + (m.com ? 0 : m.minalloc) <= largest ? mem_alloc(d, largest, MCB_OWNER_DOS, &err, &largest) : 0;
    *why = "not enough memory for the driver";
    if (!seg) { free(img); return -1; }
    uint32_t base = at(seg, 0), end = base + (uint32_t)largest * 16;
    for (unsigned i = 0; i < m.nrelocs; i++) {
        uint16_t off, rs;
        mz_reloc(&m, img, i, &off, &rs);
        uint32_t a = at((uint16_t)(seg + rs), 0) + off;
        if (a < base || a + 2 > end) {
            mem_free(d, seg);
            free(img);
            *why = "a relocation points outside the driver";
            return -1;
        }
    }
    uint8_t *to = cpu16_touch(&d->cpu, base, m.load_size, 1) ? 0 : dos16_lin(d, base, m.load_size ? m.load_size : 1);
    if (!to) {
        mem_free(d, seg);
        free(img);
        *why = "not enough memory for the driver";
        return -1;
    }
    memcpy(to, img + m.load_off, m.load_size);
    jit_drop(d, seg, image);
    for (unsigned i = 0; i < m.nrelocs; i++) {
        uint16_t off, rs;
        mz_reloc(&m, img, i, &off, &rs);
        uint32_t a = at((uint16_t)(seg + rs), 0) + off;
        wr16(d, a, (uint16_t)(rd16(d, a) + seg));
    }
    free(img);
    mcb_name(d, seg, full);
    uint32_t r = at(req_seg, req_off);
    uint8_t *rq = dos16_lin(d, r, RQ_LEN);
    if (rq) memset(rq, 0, RQ_LEN);
    dos16_wr8(d, r, RQ_LEN);                           // unit 0, command 0: INIT
    wr16(d, r + RQ_BREAK, 0);                          // the memory it may use: to the block's end
    wr16(d, r + RQ_BREAK + 2, (uint16_t)(seg + largest));
    wr16(d, r + RQ_ARGS, args_off);
    wr16(d, r + RQ_ARGS + 2, args_seg);
    dos16_wr8(d, r + RQ_DRIVE, 3);                     // a block driver's first unit would be D:
    d->dev_init.block = seg;
    if (!d->ems) cpu16_set_mmio(&d->cpu, CPU16_MMIO_BUS, UMA_LO, UMA_LEN);
    d->dev_init.req_seg = req_seg;
    d->dev_init.req_off = req_off;
    *seg_out = seg;
    *strat = rd16(d, base + 6);
    *intr = rd16(d, base + 8);
    return 0;
}

int dos16_device_done(struct dos16 *d, const char **why) {
    uint16_t seg = d->dev_init.block;
    d->dev_init.block = 0;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_BUS, 0, 0);
    if (!seg) { *why = "no driver was loading"; return -1; }
    uint32_t r = at(d->dev_init.req_seg, d->dev_init.req_off), base = at(seg, 0);
    uint32_t brk = at(rd16(d, r + RQ_BREAK + 2), 0) + rd16(d, r + RQ_BREAK);
    if ((rd16(d, r + RQ_STATUS) & 0x8000) || brk <= base) {   // refused, or nothing left resident
        mem_free(d, seg);
        *why = "the driver did not install";
        return -1;
    }
    // Cut to the break, which may not reach past the block INIT was given.
    uint32_t have = (uint32_t)rd16(d, at((uint16_t)(seg - 1), 3)) * 16, keep = brk - base;
    if (keep > have) keep = have;
    uint16_t largest;
    if (mem_resize(d, seg, (uint16_t)((keep + 15) / 16), &largest)) {
        mem_free(d, seg);
        *why = "the driver's memory could not be kept";
        return -1;
    }
    // Its headers, one after another in the file (an offset of FFFFh ends them, each one's segment
    // DOS's to fill in, as SYSINIT did), in after NUL.
    uint32_t nul = at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x22), last = base;
    for (unsigned n = 0; n < 64; n++) {
        uint16_t next = rd16(d, last);
        if (next == 0xFFFF || next + 18u > keep) break;
        wr16(d, last + 2, seg);
        last = at(seg, next);
    }
    wr16(d, last, rd16(d, nul));
    wr16(d, last + 2, rd16(d, nul + 2));
    wr16(d, nul, 0);
    wr16(d, nul + 2, seg);
    return 0;
}

// 4Bh: AL 00h load and run, 01h load only (a debugger's), 03h an overlay into the caller's memory.
static int f4b(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al != 0 && al != 1 && al != 3) return fail(d, E_FUNC);
    char name[DOS_PATH], host[1024], full[DOS_PATH * 2];
    if (far_string(d, c->sreg[S_DS], c->r[R_DX].w, name, sizeof name) < 0) return fail(d, E_FILE);
    if (ends_with(name, ".BAT")) return fail(d, 11);   // COMMAND /C runs one; EXEC would run its text
    uint8_t *img = 0;
    const uint8_t *src;
    uint32_t size;
    int e = w16_dos_path(name, host, sizeof host, 0, full, sizeof full);
    if (!e) {
        if (!(img = read_program(host, &size))) return fail(d, E_FILE);
        src = img;
    } else if (ends_with(name, "\\COMMAND.COM") || ends_with(name, ":COMMAND.COM") || !strcasecmp(name, "COMMAND.COM")) {
        src = command16_image(&size);                  // the shell, wherever a program looks for it
        snprintf(full, sizeof full, "%s", DOS16_COMSPEC);
    } else {
        return fail(d, e == E_PATH ? E_PATH : E_FILE);
    }
    struct mz_image m;
    if (mz_open(src, size, &m) < 0 || m.load_off > size || m.load_size > size - m.load_off) {
        free(img);
        return fail(d, 11);
    }
    uint16_t pb_seg = c->sreg[S_ES], pb = c->r[R_BX].w;
    const uint8_t *p = cpu16_ptr(c, pb_seg, pb, al == 3 ? 4 : 14, 0);
    if (!p) { free(img); return fail(d, E_FUNC); }
    if (al == 3) {                                     // the image at the caller's segment, relocated by its factor
        uint16_t seg = (uint16_t)(p[0] | p[1] << 8), factor = (uint16_t)(p[2] | p[3] << 8);
        uint32_t base = at(seg, 0);
        if (base + m.load_size > DOS16_MEM_SIZE) { free(img); return fail(d, E_MEMORY); }
        for (unsigned i = 0; i < m.nrelocs; i++) {
            uint16_t off, rs;
            mz_reloc(&m, src, i, &off, &rs);
            uint32_t a = at((uint16_t)(seg + rs), 0) + off;
            if (a < base || a + 2 > base + m.load_size) { free(img); return fail(d, 11); }
        }
        uint8_t *to = cpu16_touch(c, base, m.load_size, 1) ? 0 : dos16_lin(d, base, m.load_size ? m.load_size : 1);
        if (!to) { free(img); return c->fault ? -1 : fail(d, E_MEMORY); }
        memcpy(to, src + m.load_off, m.load_size);
        jit_drop(d, seg, (m.load_size + 15) / 16);          // an overlay, into the caller's own memory
        for (unsigned i = 0; i < m.nrelocs; i++) {
            uint16_t off, rs;
            mz_reloc(&m, src, i, &off, &rs);
            uint32_t a = at((uint16_t)(seg + rs), 0) + off;
            wr16(d, a, (uint16_t)(rd16(d, a) + factor));
        }
        free(img);
        return ok(d);
    }
    c->pe_ever = d->auto_386 = d->auto_hits = 0;       // a new program: auto speed waits for its own code
    uint8_t pbc[14], fcbs[2][12];                      // all of it before the load reuses memory
    memcpy(pbc, p, sizeof pbc);
    p = pbc;
    // The FCBs as DOS's REP MOVSB copies them: the offset wraps in its segment, and nothing faults.
    // EDIT.COM passes FFFF:FFFF for "none"; DOS copies whatever is there, and QBasic ignores it.
    for (unsigned i = 0; i < 2; i++) {
        uint16_t fo = (uint16_t)(p[6 + i * 4] | p[7 + i * 4] << 8), fs = (uint16_t)(p[8 + i * 4] | p[9 + i * 4] << 8);
        for (unsigned k = 0; k < 12; k++) {
            uint32_t a = at(fs, (uint16_t)(fo + k));
            fcbs[i][k] = dos16_rd8(d, a);
        }
    }
    uint16_t env = (uint16_t)(p[0] | p[1] << 8);
    uint16_t toff = (uint16_t)(p[2] | p[3] << 8), tseg = (uint16_t)(p[4] | p[5] << 8);
    const uint8_t *tcount = cpu16_ptr(c, tseg, toff, 1, 0);
    unsigned tlen = tcount ? *tcount : 0;
    if (tlen > 126) tlen = 126;
    const uint8_t *tail = tlen ? cpu16_ptr(c, tseg, (uint16_t)(toff + 1), tlen, 0) : (const uint8_t *)"";
    if (!tail) tlen = 0, tail = (const uint8_t *)"";
    uint8_t tail_copy[127];                            // the tail may sit in memory the load reuses
    memcpy(tail_copy, tail, tlen);
    const uint8_t *frame = cpu16_ptr(c, c->sreg[S_SS], c->r[R_SP].w, 6, 0);
    if (!frame) { free(img); return -1; }
    uint16_t parent = d->psp;
    uint8_t int22[4], resume[4];
    memcpy(resume, frame, 4);
    uint8_t *vec22 = dos16_lin(d, 0x22 * 4, 4);
    if (!vec22) { free(img); return -1; }
    memcpy(int22, vec22, 4);
    memcpy(vec22, resume, 4);                          // the parent resumes after its INT 21h
    uint16_t child;
    struct start st;
    const char *why;
    e = load(d, src, size, &m, full, env ? env : rd16(d, at(parent, PSP_ENV)), 0, parent, tail_copy, tlen,
             &child, &st, &why);
    free(img);
    if (e) {
        if ((vec22 = dos16_lin(d, 0x22 * 4, 4))) memcpy(vec22, int22, 4);
        return fail(d, e);
    }
    uint8_t *cf = dos16_lin(d, at(child, 0x5C), 0x20);
    if (cf) for (unsigned i = 0; i < 2; i++) memcpy(cf + i * 0x10, fcbs[i], 12);
    save_world(d, parent);
    uint32_t dta = w16_dos_dta_seg_off(c);            // a DPMI program's, from 0300h: as the parent's segment
    wr16(d, at(parent, PSP_DTA), (uint16_t)dta);
    wr16(d, at(parent, PSP_DTA + 2), (uint16_t)(dta >> 16));
    d->psp = child;
    w16_dos_set_dta((uint32_t)child << 16 | 0x80);
    uint16_t drives = fcb_drives(fcbs[0][0], fcbs[1][0]);
    if (al == 0) {
        start_regs(d, child, &st, drives);
        return 0;
    }
    st.sp = (uint16_t)(st.sp - 2);                     // the child's AX on its stack, as DOS leaves it
    wr16(d, at(st.ss, st.sp), drives);
    uint8_t *out = cpu16_ptr(c, pb_seg, (uint16_t)(pb + 0x0E), 8, 1);
    if (out) {
        out[0] = (uint8_t)st.sp; out[1] = (uint8_t)(st.sp >> 8);
        out[2] = (uint8_t)st.ss; out[3] = (uint8_t)(st.ss >> 8);
        out[4] = (uint8_t)st.ip; out[5] = (uint8_t)(st.ip >> 8);
        out[6] = (uint8_t)st.cs; out[7] = (uint8_t)(st.cs >> 8);
    }
    return ok(d);
}

// Every block `psp` owns given back, as DOS freed a program's memory when it ended.
static void free_owned(struct dos16 *d, uint16_t psp) {
    struct mcb m;
    for (uint16_t seg = DOS16_FIRST_MCB; mcb_read(d, seg, &m) == 0;) {
        if (m.owner == psp) mcb_write(d, seg, m.sig, MCB_OWNER_FREE, m.size);
        if (m.sig == 'Z') break;
        seg = (uint16_t)(seg + 1 + m.size);
    }
}

// Whether linear `lin` lies in a block of conventional memory `psp` owns.
static int owns_linear(struct dos16 *d, uint16_t psp, uint32_t lin) {
    struct mcb m;
    for (uint16_t seg = DOS16_FIRST_MCB; mcb_read(d, seg, &m) == 0;) {
        uint32_t lo = at((uint16_t)(seg + 1), 0);
        if (m.owner == psp && lin >= lo && lin < lo + ((uint32_t)m.size << 4)) return 1;
        if (m.sig == 'Z') break;
        seg = (uint16_t)(seg + 1 + m.size);
    }
    return 0;
}

void dos16_terminate(struct dos16 *d, uint8_t code, uint8_t how) {
    struct cpu16 *c = &d->cpu;
    uint16_t psp = d->psp;
    int valid = psp >= DOS16_FIRST_MCB && psp < DOS16_MEM_TOP - 0x10;
    uint16_t parent = valid ? rd16(d, at(psp, PSP_PARENT)) : psp;
    d->ret_code = (uint16_t)(how << 8 | code);
    d->break_pending = 0;                              // a break the program never read ends with it
    if (d->emm_probe_psp == psp) {                     // it looked for EMM386, never used EMS: how soon it gave up
        if (how == DOS16_END_NORMAL && d->ms - d->emm_probe_ms <= DOS16_REFUSE_MS) {   // not Ctrl+C
            d->refused_emm = d->emm_probe_why;
            d->refusals++;
            snprintf(d->refused_line, sizeof d->refused_line, "%s", d->nhist ? d->hist[d->nhist - 1] : "");
        }
        d->emm_probe_psp = 0;
    }
    command16_ended(d, psp);
    // Windows ended without switching back (a fatal exit): V86 mode and EMS back as its switch would.
    if (d->emm_switch_psp == psp && c->real) {
        c->r[R_AX].w = 1;
        dos16_emm_switch(d);
    }
    mouse16_win_died(d, psp);
    // A program ending inside its own V86 monitor or protected mode (INT 21h 4Ch reflected from V86 mode,
    // Ctrl-C) takes its IDT with its memory: the CPU goes back to real mode, or the next interrupt would
    // run through freed memory. A monitor that stays -- resident, or a driver's -- keeps the machine as it is.
    if ((c->vm || c->gpm) && how != DOS16_END_RESIDENT && owns_linear(d, psp, c->idtr.base)) cpu16_set_real(c, 1);
    if (how == DOS16_END_RESIDENT) dosdpmi16_resident(d, psp);   // a DPMI client stays, in real mode
    else dosdpmi16_ended(d, psp);                      // a DPMI client's end: real mode, its selectors gone
    if (parent == psp || parent < DOS16_FIRST_MCB || parent >= DOS16_MEM_TOP - 0x10) {
        dos16_exit(d, code);                           // the first program: the machine's end
        return;
    }
    uint16_t ret_ip = rd16(d, at(psp, PSP_INT22)), ret_cs = rd16(d, at(psp, PSP_INT22 + 2));
    uint8_t vec[12];                                   // 22h, 23h, 24h as the program found them
    const uint8_t *was = dos16_lin(d, at(psp, PSP_INT22), 12);
    if (was) {
        memcpy(vec, was, 12);
        uint8_t *to = dos16_lin(d, 0x22 * 4, 12);
        if (to) memcpy(to, vec, 12);
    }
    if (how != DOS16_END_RESIDENT) {
        close_handles(d);
        fcb16_ended(d, psp);
        mouse16_ended(d, psp, parent);
        free_owned(d, psp);
    }
    d->psp = parent;
    w16_dos_set_dta((uint32_t)rd16(d, at(parent, PSP_DTA + 2)) << 16 | rd16(d, at(parent, PSP_DTA)));
    uint16_t ss = rd16(d, at(parent, PSP_SAVE_SS)), sp = rd16(d, at(parent, PSP_SAVE_SP));
    load_world(d, ss, sp);
    sp = (uint16_t)(sp + WORLD_BYTES);
    uint16_t flags = (uint16_t)(dos16_rd8(d, at(ss, (uint16_t)(sp + 4))) | dos16_rd8(d, at(ss, (uint16_t)(sp + 5))) << 8);
    c->sreg[S_SS] = ss;
    c->r[R_SP].w = (uint16_t)(sp + 6);
    c->flags = cpu16_real_flags(c, flags & ~F_CF);
    c->sreg[S_CS] = ret_cs;
    c->ip = ret_ip;
    c->cs32 = 0;
    c->jit_probe = 1;
}

// --- what the shell borrows --------------------------------------------------------

void dos16_con_out(struct dos16 *d, uint8_t ch) { con_out(d, ch); }

int dos16_read_line(struct dos16 *d, unsigned max, const char *prompt) {
    if (!d->line_active) conline16_begin(d, prompt != 0, 0, 0, prompt);
    for (;;) {
        int ch = d->break_pending ? 3 : con_key(d, 0);
        if (ch == KEY_NONE) { bios16_wait(d); return 0; }
        if (ch == 3) {                                 // Ctrl-C, or Ctrl+Break
            d->break_pending = 0;
            con_str(d, "^C\r\n");
            conline16_end(d);
            d->line_len = 0;
            return -1;
        }
        if (conline16_key(d, ch, max)) {
            con_out(d, '\n');
            return 1;
        }
    }
}

int dos16_read_key(struct dos16 *d) {
    if (d->break_pending) { d->break_pending = 0; return -2; }
    int ch = con_key(d, 0);
    if (ch == KEY_NONE) { bios16_wait(d); return -1; }
    if (ch == 0) d->con_scan = -1;
    return ch == 3 ? -2 : ch;
}

long dos16_write(struct dos16 *d, unsigned h, const void *buf, unsigned n) {
    int sft = sft_of(d, h);
    const uint8_t *b = buf;
    if (sft < 0) return -1;
    if (sft_file(d, sft)) return w16_file_write(d->sft[sft].fh, buf, n);
    if (sft_kind(d, sft) == DOS16_SFT_CON)
        for (unsigned i = 0; i < n; i++) con_out(d, b[i]);
    return n;
}

long dos16_read(struct dos16 *d, unsigned h, void *buf, unsigned n) {
    int sft = sft_of(d, h);
    if (sft < 0) return -1;
    return sft_file(d, sft) ? w16_file_read(d->sft[sft].fh, buf, n) : 0;
}

int dos16_redirect(struct dos16 *d, unsigned h, const char *dos_name, int how, uint8_t *saved) {
    uint8_t *j = jft(d, h);
    if (!j) return E_HANDLE;
    int kind = device_kind(dos_name), sft;
    if (kind >= 0) {                                   // a device: the shell's own entry for it
        sft = kind == DOS16_SFT_CON ? SFT_CON : kind == DOS16_SFT_PRN ? SFT_PRN : SFT_AUX;
    } else {
        int fh = w16_open_dos(dos_name, how ? 1 : 0, how == 1, 0, 0);
        if (fh < 0 && how == 2) fh = w16_open_dos(dos_name, 1, 1, 0, 0);   // >> to a file not there makes it
        if (fh < 0) return -fh;
        if ((sft = sft_take(d, DOS16_SFT_FILE, (unsigned)fh, dos_name)) < 0) { w16_file_close((unsigned)fh); return E_TOO_MANY; }
        if (how == 2) w16_file_seek((unsigned)fh, 0, 2);
    }
    *saved = *j;                                       // its reference stays with *saved
    *j = (uint8_t)sft;
    sft_ref(d, sft);
    return 0;
}

void dos16_unredirect(struct dos16 *d, unsigned h, uint8_t saved) {
    uint8_t *j = jft(d, h);
    if (!j) return;
    if (*j != SFT_NONE) drop_sft(d, *j);
    *j = saved;
}

int dos16_mem_resize(struct dos16 *d, uint16_t block, uint16_t paras) {
    uint16_t largest;
    return mem_resize(d, block, paras, &largest) ? -1 : 0;
}

uint16_t dos16_mem_alloc(struct dos16 *d, uint16_t paras) {
    uint16_t largest;
    return dos16_mem_alloc_largest(d, paras, &largest);
}

uint16_t dos16_mem_alloc_largest(struct dos16 *d, uint16_t paras, uint16_t *largest) {
    int err;
    return mem_alloc(d, paras, d->psp, &err, largest);
}

int dos16_mem_resize_largest(struct dos16 *d, uint16_t block, uint16_t paras, uint16_t *largest) {
    return mem_resize(d, block, paras, largest) ? -1 : 0;
}

void dos16_mem_free(struct dos16 *d, uint16_t block) { mem_free(d, block); }

static int f50(struct dos16 *d) { d->psp = d->cpu.r[R_BX].w; return 0; }

// A new PSP at DX (DEBUG's, for a program it has not loaded): the running one's copied with INT 22h-24h
// as they are now and a table of its own for the first 20 handles, the running program its parent
// (DOSBox's; it does not become the current PSP).
static int copy_psp(struct dos16 *d, uint16_t seg, int child) {
    if (seg < DOS16_FIRST_MCB || seg >= DOS16_MEM_TOP - 0x10 || seg == d->psp) return -1;
    uint8_t buf[0x100];
    const uint8_t *from = dos16_lin(d, at(d->psp, 0), 0x100), *vec = from ? dos16_lin(d, 0x22 * 4, 12) : 0;
    if (!vec) return -1;
    memcpy(buf, from, 0x100);
    memcpy(buf + PSP_INT22, vec, 12);
    put16(buf + PSP_PARENT, d->psp);
    for (unsigned h = 0; h < 20 && !child; h++) {
        uint8_t *j = jft(d, h);
        buf[0x18 + h] = j ? *j : SFT_NONE;
    }
    if (child) child_jft(d, buf + 0x18);
    put16(buf + 0x32, 20);
    put16(buf + 0x34, 0x18);
    put16(buf + 0x36, seg);
    uint8_t *p = dos16_lin(d, at(seg, 0), 0x100);      // built, then stored once: it may straddle two frames
    if (!p) return -1;
    jit_drop(d, seg, 0x10);                            // a PSP is code too: its INT 20h, its CALL 5
    memcpy(p, buf, 0x100);
    for (unsigned h = 0; h < 20; h++)
        if (buf[0x18 + h] != SFT_NONE) sft_ref(d, buf[0x18 + h]);
    return 0;
}

static int f26(struct dos16 *d) { copy_psp(d, d->cpu.r[R_DX].w, 0); return 0; }

// 55h, the child PSP: 26h's copy at DX but with the handles a child gets, SI its memory size, and it becomes
// the current PSP (RBIL) -- a loader's own EXEC (Second Reality's).
static int f55(struct dos16 *d) {
    uint16_t seg = d->cpu.r[R_DX].w;
    if (copy_psp(d, seg, 1) < 0) return 0;
    wr16(d, at(seg, PSP_END), d->cpu.r[R_SI].w);
    d->psp = seg;
    return 0;
}

// The volume serial number (00h, into DS:DX: an info level, the number, the label, "FAT16   "); 01h
// setting one is taken and forgotten. The number is the drive's folder hashed, so it stays put.
// 64h: DOS 3.2's device lookahead flag, and how a program asks whether it runs in OS/2's DOS box
// (CX 636Ch): plain DOS changes nothing, so the program goes on as on DOS.
static int f64(struct dos16 *d) {
    (void)d;
    return 0;
}

// The network's calls (5Fh: the redirection list, a drive redirected or cancelled) with no redirector
// loaded: "invalid function", as DOS answers when nothing on INT 2Fh 11h takes them.
static int f5f(struct dos16 *d) { return fail(d, E_FUNC); }

// Commit a file (68h, and 6Ah's DOS 4 copy): w16 writes through to the host file, so nothing is held.
static int f68(struct dos16 *d) {
    return sft_of(d, d->cpu.r[R_BX].w) < 0 ? fail(d, E_HANDLE) : ok(d);
}

// A drive's allocation (1Bh the current one, 1Ch DL's): 36h's made-up disk, DS:BX its media byte.
static int f1c(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t dl = (c->r[R_AX].w >> 8) == 0x1B ? 0 : (uint8_t)c->r[R_DX].w;   // 1Bh takes no drive
    char drv = !dl ? w16_dos_cwd()[0] : (char)('A' + dl - 1);
    if (dl > 26 || !w16_dos_root(drv)) {
        set_al(d, 0xFF);
        return 0;
    }
    set_al(d, 32);
    c->r[R_CX].w = 512;
    c->r[R_DX].w = 0x7FFF;
    c->sreg[S_DS] = DOS16_DATA_SEG;
    c->r[R_BX].w = DOS16_MEDIA_OFF;
    return 0;
}

// Windows 95's long-name calls (71h) and its FAT32 ones (73h, OSR2): neither here, answered as MS-DOS
// 7 without them did -- AX 7100h or 7300h, carry set -- so a program (DJGPP's libc, Dos Navigator)
// falls back to 8.3 names and 36h. NTVDM and DOSBox answer 71h the same.
static int f71(struct dos16 *d) {
    d->cpu.r[R_AX].w &= 0xFF00;
    bios16_ret_flag(d, F_CF, 1);
    return 0;
}

static int f69(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w, bl = (uint8_t)c->r[R_BX].w;
    char drv = bl ? (char)('A' + bl - 1) : w16_dos_cwd()[0], label[64];
    const char *root = bl <= 26 ? w16_dos_root(drv) : 0;
    if (!root) return fail(d, E_DRIVE);
    if (al == 1) return ok(d);
    if (al != 0) return fail(d, E_FUNC);
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 0x18, 1);
    if (!p) return -1;
    uint32_t serial = 2166136261u;
    for (const char *s = root; *s; s++) serial = (serial ^ (uint8_t)*s) * 16777619u;
    serial ^= (uint32_t)drv;
    memset(p, 0, 0x18);
    memcpy(p + 2, &serial, 4);
    memset(p + 6, ' ', 11);
    if (w16_dos_label(drv, label, sizeof label))
        for (unsigned i = 0; i < 11 && label[i]; i++) p[6 + i] = (uint8_t)toupper((unsigned char)label[i]);
    else
        memcpy(p + 6, "NO NAME    ", 11);
    memcpy(p + 0x11, "FAT16   ", 8);
    return ok(d);
}

// TRUENAME: DS:SI's path made canonical into ES:DI's 128 bytes.
static int f60(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    char in[DOS_PATH], out[DOS_PATH];
    if (far_string(d, c->sreg[S_DS], c->r[R_SI].w, in, sizeof in) < 0) return fail(d, E_PATH);
    int e = w16_dos_truename(in, out, sizeof out);
    if (e) return fail(d, e);
    uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DI].w, (uint32_t)strlen(out) + 1, 1);
    if (!p) return -1;
    memcpy(p, out, strlen(out) + 1);
    return ok(d);
}
static int f58(struct dos16 *d) {                      // the allocation strategy (mem_alloc()) and the UMB link
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al == 0) c->r[R_AX].w = d->alloc_strategy;
    else if (al == 1) d->alloc_strategy = (uint8_t)c->r[R_BX].w;   // kept as given, as ALLOC.ASM's $AllocOper
    else if (al == 2) set_al(d, 0);                    // no upper memory linked
    else if (al != 3) return fail(d, E_FUNC);
    return ok(d);
}
static int f52(struct dos16 *d) {                      // the list of lists
    _Static_assert((DOS16_LOL_OFF - 0x26) % 16 == 0, "the list of lists lies at 26h of a paragraph");
    d->cpu.sreg[S_ES] = (uint16_t)(DOS16_DATA_SEG + (DOS16_LOL_OFF - 0x26) / 16);
    d->cpu.r[R_BX].w = 0x26;
    return 0;
}
static int f62(struct dos16 *d) { d->cpu.r[R_BX].w = d->psp; return 0; }

// 06h: the swappable data area, which a DOS extender or a TSR saves around a DOS call it makes at
// interrupt time (CX the bytes to swap in DOS, DX those always) -- its flags, and the DTA, PSP, drive
// and BREAK that sda_in() takes back when the program restores them; 0Ah: the extended error 59h will report, from DS:DX's registers.
static int f5d(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al == 0x06) {
        c->sreg[S_DS] = DOS16_DATA_SEG;
        c->r[R_SI].w = DOS16_SDA_OFF;
        c->r[R_CX].w = 0x20;
        c->r[R_DX].w = 0x18;
        return ok(d);
    }
    if (al == 0x0A) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 2, 0);
        if (!p) return -1;
        w16_dos_set_error(p[0] | p[1] << 8);
        return ok(d);
    }
    return fail(d, E_FUNC);
}
static int f63(struct dos16 *d) {                      // the DBCS lead-byte table: none
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) != 0) return fail(d, E_FUNC);
    c->sreg[S_DS] = DOS16_DATA_SEG;
    c->r[R_SI].w = DOS16_DBCS_OFF;
    set_al(d, 0);
    return ok(d);
}

// Extended country information (code page 437, the United States): 01h the block, 02h/04h/05h/06h/
// 07h a table's far address after its id, 20h-22h a character, a counted string or an ASCIIZ one
// in capitals.
static int f65(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al >= 0x20 && al <= 0x22) {
        const uint8_t *up = d->mem + at(DOS16_DATA_SEG, DOS16_UPPER_OFF + 2);   // DOS's constant table: the arena's
        uint8_t *p;
        unsigned n = al == 0x21 ? c->r[R_CX].w : al == 0x20 ? 0 : 0xFFFF;
        if (al == 0x20) {
            uint8_t ch = (uint8_t)c->r[R_DX].w;
            ch = ch >= 'a' && ch <= 'z' ? (uint8_t)(ch - 32) : ch >= 0x80 ? up[ch - 0x80] : ch;
            c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | ch);
            return ok(d);
        }
        for (unsigned i = 0; i < n; i++) {
            if (!(p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 1))) return -1;
            if (al == 0x22 && !*p) break;
            if (*p >= 'a' && *p <= 'z') *p = (uint8_t)(*p - 32);
            else if (*p >= 0x80) *p = up[*p - 0x80];
        }
        return ok(d);
    }
    unsigned cx = c->r[R_CX].w;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DI].w, cx < 5 ? 5 : cx > 41 ? 41 : cx, 1);
    if (!p) return -1;
    uint16_t table;
    switch (al) {
    case 0x01: {
        if (cx < 5) return fail(d, E_FUNC);
        uint8_t info[41];
        info[0] = 1;
        info[1] = 38;
        info[2] = 0;
        info[3] = 1; info[4] = 0;                          // the country, 1
        info[5] = 0xB5; info[6] = 0x01;                    // the code page, 437
        country_info(d, info + 7);
        info[7 + 18] = (uint8_t)DOS16_CASEMAP_OFF;
        info[7 + 19] = (uint8_t)(DOS16_CASEMAP_OFF >> 8);
        unsigned n = cx < sizeof info ? cx : sizeof info;
        memcpy(p, info, n);
        c->r[R_CX].w = (uint16_t)n;
        return ok(d);
    }
    case 0x02: case 0x04: table = DOS16_UPPER_OFF; break;
    case 0x05: table = DOS16_TERM_OFF; break;
    case 0x06: table = DOS16_COLLATE_OFF; break;
    case 0x07: table = DOS16_DBCS_OFF; break;
    default: return fail(d, E_FUNC);
    }
    if (cx < 5) return fail(d, E_FUNC);
    p[0] = al;
    p[1] = (uint8_t)table;
    p[2] = (uint8_t)(table >> 8);
    p[3] = (uint8_t)DOS16_DATA_SEG;
    p[4] = (uint8_t)(DOS16_DATA_SEG >> 8);
    c->r[R_CX].w = 5;
    return ok(d);
}

static int f66(struct dos16 *d) {                      // the code page: 437, and it stays
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) == 1) {
        c->r[R_BX].w = c->r[R_DX].w = 437;
        return ok(d);
    }
    return (c->r[R_AX].w & 0xFF) == 2 ? ok(d) : fail(d, E_FUNC);
}

// FFh: no DOS function, but where DOS extenders and TSRs ask whether they are resident (DOS/32A's
// FF88h) -- nobody is: AL 00h, as MS-DOS answers a function it does not have.
static int fff(struct dos16 *d) {
    d->cpu.r[R_AX].w &= 0xFF00;
    return 0;
}

// The functions by AH; a gap is dosfs16.c's (files, folders, finds, the date) or, failing that,
// stops the program naming the function.
static int (*const g_fn[256])(struct dos16 *) = {
    [0x00] = f00, [0x01] = f01, [0x02] = f02, [0x06] = f06, [0x07] = f07, [0x08] = f07, [0x09] = f09,
    [0x0A] = f0a, [0x0B] = f0b, [0x0C] = f0c, [0x0D] = f0d, [0x25] = f25, [0x30] = f30, [0x33] = f33,
    [0x34] = f34, [0x35] = f35, [0x37] = f37, [0x38] = f38, [0x3C] = f3c, [0x3D] = f3c, [0x3E] = f3e,
    [0x3F] = f3f, [0x40] = f3f, [0x42] = f42, [0x44] = f44, [0x45] = f45, [0x46] = f46, [0x48] = f48,
    [0x49] = f49, [0x4A] = f4a, [0x4B] = f4b, [0x4C] = f4c, [0x31] = f31, [0x4D] = f4d, [0x50] = f50, [0x51] = f62, [0x52] = f52, [0x57] = f57,
    [0x58] = f58, [0x5A] = f5a, [0x5B] = f3c, [0x5D] = f5d, [0x5F] = f5f, [0x62] = f62, [0x63] = f63, [0x65] = f65, [0x66] = f66, [0x67] = f67,
    [0x6C] = f3c, [0x26] = f26, [0x55] = f55, [0x60] = f60, [0x69] = f69, [0xFF] = fff, [0x2E] = f2e, [0x54] = f54, [0x2C] = f2c, [0x2D] = f2d,
    [0x0F] = fcb16_int21, [0x10] = fcb16_int21, [0x11] = fcb16_int21, [0x12] = fcb16_int21, [0x13] = fcb16_int21,
    [0x14] = fcb16_int21, [0x15] = fcb16_int21, [0x16] = fcb16_int21, [0x17] = fcb16_int21, [0x21] = fcb16_int21,
    [0x22] = fcb16_int21, [0x23] = fcb16_int21, [0x24] = fcb16_int21, [0x27] = fcb16_int21, [0x28] = fcb16_int21,
    [0x29] = fcb16_int21, [0x71] = f71, [0x73] = f71, [0x64] = f64, [0x1B] = f1c, [0x1C] = f1c, [0x68] = f68, [0x6A] = f68,
};

// WIN386's DOSMGR asks a DOS 5 or later about itself (INT 2Fh 1607h, BX=0015h, CX the question) before
// it would patch an older DOS from its table of known versions -- which has no 6.22 in it ("Unsupported
// MS-DOS version"). Answered as DOSBox answers them: a DOS that keeps its own instance data (none, here:
// one virtual machine runs DOS calls) and does its own patches. -1: not one of these questions.
int dos16_dosmgr_callout(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_CX].w) {
    case 0x0000:                                     // DOS does the instancing: its drivers' segment, its patch table
        c->r[R_CX].w = 0x0001;
        c->r[R_DX].w = 0x0050;
        c->sreg[S_ES] = 0x0050;
        c->r[R_BX].w = 0x0060;
        return 0;
    case 0x0001:                                     // the patches DX asks for, done
        c->r[R_AX].w = 0xB97C;
        c->r[R_BX].w = c->r[R_DX].w & 0x16;
        c->r[R_DX].w = 0xA2AB;
        return 0;
    case 0x0003:                                     // a structure's size: the CDS's entry
        if (c->r[R_DX].w == 0x0001) {
            c->r[R_AX].w = 0xB97C;
            c->r[R_DX].w = 0xA2AB;
            c->r[R_CX].w = 0x000E;
        }
        return 0;
    case 0x0004: c->r[R_DX].w = 0; return 0;         // no instance data
    case 0x0005: c->r[R_AX].w = c->r[R_DX].w = 0; return 0;   // no device driver to size
    default: return -1;
    }
}

int dos16_int1b(struct dos16 *d) {
    d->break_pending = 1;
    return 0;
}

int dos16_int21(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    // Ctrl+Break is seen by the console's calls, or with BREAK ON by every call -- not by the ones
    // that end the program anyway.
    if (d->break_pending && ah != 0x00 && ah != 0x31 && ah != 0x4C &&
        (d->break_check || (ah >= 0x01 && ah <= 0x0C && ah != 0x06 && ah != 0x07))) {
        d->break_pending = 0;
        return ctrl_c(d);
    }
    // Every call keeps its caller's registers and SS:SP in the current PSP, as DOS's entry did: a
    // program's end returns on the stack its parent's PSP holds, and a loader that made its child's
    // PSP itself (55h) left it there with its own last call, not with an EXEC (Second Reality). 33h,
    // 50h, 51h, 62h and 64h save nothing, as DISP.ASM's: a TSR may call them inside another call.
    int saved = c->real && d->psp >= DOS16_FIRST_MCB && d->psp < DOS16_MEM_TOP - 0x10 && ah != 0x4C && ah != 0x00 &&
                ah != 0x31 && ah != 0x33 && ah != 0x50 && ah != 0x51 && ah != 0x62 && ah != 0x64;
    if (saved) save_world(d, d->psp);
    g_w16_not_ready = 0;
    if (d->cds_gen != w16_dos_folders_gen()) cds_sync(d);
    if (c->fault) return -1;                           // a page of those to map first: nothing done yet
    int r;
    if (g_fn[ah]) {
        r = g_fn[ah](d);
    } else if ((r = w16_dos_file(c)) == 0) {
        bios16_ret_flag(d, F_CF, (c->flags & F_CF) != 0);
    } else {
        if (c->fault) return -1;
        // Past MS-DOS's last call (6Ch) DOS answers AL=00h and nothing else (DISP.ASM's BADCALL): how WfW
        // asks whether Novell's shell (DCh) is there.
        if (ah > 0x6C) { c->r[R_AX].w &= 0xFF00; return 0; }
        char why[64];
        snprintf(why, sizeof why, "INT 21h function %02Xh is not implemented", ah);
        cpu16_set_fault(c, FAULT_INT, why);
        return -1;
    }
    if (d->cds_gen != w16_dos_folders_gen() && !c->fault) cds_sync(d);   // a CHDIR's, as DOS's own CDS changes
    // A missing disc: INT 24h -- not inside another (DOS's ERRORMODE: that one fails), and only from real
    // mode, whose caller's registers save_world() kept for a Retry.
    if (r == 0 && g_w16_not_ready && (c->flags & F_CF) && c->r[R_AX].w == E_NOT_READY) {
        if (saved && !d->crit_active) return critical(d, ah, g_w16_not_ready);
        crit_fail(d, ah);
    }
    return r;
}
