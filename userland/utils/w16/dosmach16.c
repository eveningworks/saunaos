// dosmach16.c -- the DOS machine a program's settings choose (docs/design/dos-design.md, stage 5):
// its sound card, the extended memory XMS, DPMI and EMS share, its memory manager, its processor --
// and what the program used of it, for its last-run record (common/w16prefs.h's `exit` and `used` lines).
//
// THE MEMORY CAP IS ONE BUDGET FOR THREE DRIVERS. XMS blocks (xms16.c), DPMI's linear blocks
// (dosdpmi16.c) and EMS pages (ems16.c) all come from the one arena (lin16.c), so each asks
// dos16_ext_room() before it takes and tells dos16_ext_held() what it took or gave back; what each
// reports free (XMS 08h, DPMI 0500h, EMS 42h) is that room, as one memory manager's pool was under
// EMM386. What the DPMI host takes for itself (its locked stack) is not the program's and not counted.
#include "dos16.h"
#include "lin16.h"

#include <stdio.h>
#include <string.h>

void dos16_set_machine(struct dos16 *d, const struct dos16_machine *m) {
    d->card = m->card <= DOS16_CARD_SPEAKER ? m->card : DOS16_CARD_SB16;
    uint32_t mb = m->mem_mb ? m->mem_mb : DOS16_MEM_MB_DEFAULT;
    if (mb > 1024) mb = 1024;
    d->ext_cap = mb << 20;
    uint8_t mgr = m->manager <= DOS16_NODPMI ? m->manager : DOS16_EMM386;
    ems16_install(d, mgr == DOS16_EMM386);
    d->cpu.v86 = mgr != DOS16_HIMEM && mgr != DOS16_NODPMI;
    d->no_dpmi = mgr == DOS16_NODPMI;
    d->cpu.cpu386 = m->cpu == DOS16_CPU_386;
    if (d->cpu.cpu386) d->cpu.ac = 0;
    d->video = m->video == DOS16_VIDEO_ET4000 ? DOS16_VIDEO_ET4000 : DOS16_VIDEO_VGA;
    if (d->video == DOS16_VIDEO_ET4000) {
        d->vga.et.crtc[0x07] = 0x0F;                   // 37h: a megabyte, as VDDSVGA.386 reads it
        if (!vbe16_vram(d)) {                          // its memory is the SVGA's: none, and it is a VGA
            fprintf(stderr, "w16: no ET4000: no video memory for it\n");
            d->video = DOS16_VIDEO_VGA;
        }
    }
    if (m->card3d == DOS16_3D_VOODOO) {
        if (!d->voodoo && voodoo16_install(d) < 0) fprintf(stderr, "w16: no 3D card: no memory for it\n");
    } else {
        voodoo16_free(d);
    }
}

void dos16_used(struct dos16 *d, enum dos16_use kind, uint16_t mode) {
    for (unsigned i = 0; i < d->nused; i++)
        if (d->used[i].kind == kind && (kind != DOS16_USE_MODE || d->used[i].mode == mode)) return;
    if (d->nused < DOS16_USES) d->used[d->nused++] = (typeof(d->used[0])){ (uint8_t)kind, mode };
}

static uint32_t held_total(const struct dos16 *d) {
    uint64_t t = 0;
    for (int k = 0; k < DOS16_EXT_KINDS; k++) t += d->ext_held[k];
    return t > UINT32_MAX ? UINT32_MAX : (uint32_t)t;
}

uint32_t dos16_ext_room(const struct dos16 *d) {
    uint32_t held = held_total(d), left = held < d->ext_cap ? d->ext_cap - held : 0, free = lin16_free_bytes();
    return left < free ? left : free;
}

uint32_t dos16_ext_largest(const struct dos16 *d) {
    uint32_t room = dos16_ext_room(d), big = lin16_largest_free();
    return room < big ? room : big;
}

void dos16_ext_held(struct dos16 *d, int kind, int64_t delta) {
    if (kind < 0 || kind >= DOS16_EXT_KINDS) return;
    int64_t v = (int64_t)d->ext_held[kind] + delta;
    d->ext_held[kind] = v < 0 ? 0 : v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
    if (d->ext_held[kind] > d->ext_peak[kind]) d->ext_peak[kind] = d->ext_held[kind];
    static const uint8_t use[DOS16_EXT_KINDS] = { DOS16_USE_DPMI, DOS16_USE_XMS, DOS16_USE_EMS };
    if (d->ext_held[kind]) dos16_used(d, use[kind], 0);
}

const char *dos16_blaster(const struct dos16 *d) {
    switch (d->card) {
    case DOS16_CARD_SB16: return SB16_BLASTER;
    case DOS16_CARD_SBPRO2: return "A220 I7 D1 T4";
    case DOS16_CARD_SB2: return "A220 I7 D1 T3";
    default: return "";
    }
}

int dos16_refused_emm(const struct dos16 *d) { return d->cpu.pe_refused ? DOS16_REFUSED_PE : d->refused_emm; }

// EMMXXXX0 opened, or Windows' start-up broadcast (INT 2Fh 1605h) in our EMM386's V86 mode, which
// nothing here answers -- a real EMM386 hands back a way out of V86 mode.
void dos16_emm_look(struct dos16 *d, int why) {
    if (d->emm_probe_psp == d->psp) {                  // the time from its first look; Windows' why wins
        if (why == DOS16_REFUSED_WIN) d->emm_probe_why = (uint8_t)why;
        return;
    }
    d->emm_probe_psp = d->psp;
    d->emm_probe_ms = d->ms;
    d->emm_probe_why = (uint8_t)why;
}

size_t dos16_last_lines(const struct dos16 *d, char *out, size_t cap) {
    static const char *const word[] = { [DOS16_USE_SPEAKER] = "speaker", [DOS16_USE_SB] = "sb", [DOS16_USE_FM] = "fm",
                                        [DOS16_USE_MIDI] = "midi", [DOS16_USE_MOUSE] = "mouse", [DOS16_USE_CDAUDIO] = "cd",
                                        [DOS16_USE_DPMI] = "dpmi", [DOS16_USE_XMS] = "xms", [DOS16_USE_EMS] = "ems" };
    size_t n = 0;
    char line[48];
    if (!cap) return 0;
    out[0] = 0;
    for (int i = -1; i < (int)d->nused; i++) {
        int k = i < 0 ? -1 : d->used[i].kind;
        if (i < 0 && d->state != DOS16_ENDED) continue;
        if (i < 0) snprintf(line, sizeof line, "exit %d\n", d->exit_code);
        else if (k == DOS16_USE_MODE) snprintf(line, sizeof line, "used mode %x\n", d->used[i].mode);
        else if (k >= DOS16_USE_DPMI)
            snprintf(line, sizeof line, "used %s %u\n", word[k], (unsigned)((d->ext_peak[k - DOS16_USE_DPMI] + 1023) >> 10));
        else snprintf(line, sizeof line, "used %s\n", word[k]);
        size_t l = strlen(line);
        if (n + l >= cap) break;
        memcpy(out + n, line, l + 1);
        n += l;
    }
    static const char refused[] = "refused emm386\n";   // w16prefs.h's W16_LAST_REFUSED
    if (dos16_refused_emm(d) && n + sizeof refused - 1 < cap) {
        memcpy(out + n, refused, sizeof refused);
        n += sizeof refused - 1;
    }
    return n;
}
