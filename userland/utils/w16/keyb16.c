// keyb16.c -- KEYB for w16's DOS machine (dos16.h's struct dos16_keyb): a SaunaOS keyboard layout
// (/usr/share/kbs/<name>, through the kernel's own translator compiled into libbase) turned into what
// the BIOS's INT 9 types -- code page 437's characters, by key and level, its dead keys and what
// they compose. The machine starts with the session's layout; KEYB names another.
//
// THE TRANSLATOR IS THE PROCESS'S (api/keyboard_layout.h): loading a layout here replaces the one
// this process translates with. A DOS run's w16 translates nothing else, and only the CPU thread
// (KEYB, a settings change it is told of) or the window before that thread starts calls this.
#include "dos16.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "base/ucharset.h"
#include "base/ukeymap.h"
#include "base/usetting.h"
#include "keyboard_layout.h"

// DOS 6.22's KEYB codes for the layouts SaunaOS has; SaunaOS's own names are taken as well.
static const struct { const char *dos, *ours; } g_codes[] = {
    { "US", "us" }, { "UK", "gb" }, { "GR", "de" }, { "FR", "fr" }, { "IT", "it" }, { "SP", "es" },
    { "LA", "latam" }, { "BR", "br" }, { "PO", "pt" }, { "SV", "se" }, { "SU", "fi" }, { "NO", "no" },
    { "DK", "dk" }, { "NL", "nl" }, { "BE", "be" }, { "SG", "ch" }, { "SF", "ch" }, { "CF", "ca" },
    { "PL", "pl" }, { "IS", "is" },
};

// The keys a layout moves: the typewriter block and the 102nd key, by set-1 scan code -- which is
// also their evdev number.
static int layout_key(int sc) {
    return (sc >= 0x02 && sc <= 0x0D) || (sc >= 0x10 && sc <= 0x1B) || (sc >= 0x1E && sc <= 0x29) ||
           (sc >= 0x2B && sc <= 0x35) || sc == 0x56;
}

// A dead key's accent typed alone where 437 lacks it: the nearest ASCII mark, as KEYB with code
// page 437 gave one.
static uint8_t accent_alone(unsigned cp) {
    int b = ucharset_cp437_byte(cp);
    if (b > 0) return (uint8_t)b;
    switch (cp) {
    case 0xB4: case 0x2DD: return '\'';               // acute, double acute
    case 0xA8: return '"';                            // diaeresis
    case 0xB8: case 0x2DB: return ',';                // cedilla, ogonek
    case 0xAF: return '-';                            // macron
    case 0x2DA: return 0xF8;                          // ring above: the degree sign
    case 0x2D9: return '.';                           // dot above
    default: return '?';
    }
}

int keyb16_load(struct dos16 *d, const char *code) {
    struct dos16_keyb *k = &d->keyb;
    char name[16];
    size_t n = 0;
    for (; code[n] && n < sizeof name - 1; n++) name[n] = (char)tolower((unsigned char)code[n]);
    name[n] = 0;
    for (size_t i = 0; i < sizeof g_codes / sizeof g_codes[0]; i++)
        if (!strcasecmp(code, g_codes[i].dos)) snprintf(name, sizeof name, "%s", g_codes[i].ours);
    if (!name[0]) return -1;
    struct ukeymap *m = calloc(1, sizeof *m);
    if (!m) return -1;
    if (strcmp(name, "us") && !ukeymap_load(m, name)) { free(m); return -1; }
    free(k->comp);
    memset(k, 0, sizeof *k);
    for (size_t i = 0; name[i] && i < sizeof k->code - 1; i++) k->code[i] = (char)toupper((unsigned char)name[i]);
    if (!strcmp(name, "us")) { free(m); return 0; }   // the BIOS's own keys
    char dead_set[8];
    int dead_keys = !(usetting_get("system.keyboard.dead_keys", dead_set, sizeof dead_set) && !strcmp(dead_set, "off"));
    keyboard_layout_set_dead_keys(1);
    size_t cap = 0;
    for (int sc = 1; sc < DOS16_KEYB_KEYS; sc++) {
        if (!layout_key(sc)) continue;
        for (int lv = 0; lv < 4; lv++) {
            int dead;
            int cp = ukeymap_char(m, sc, (enum ukeymap_level)lv, &dead);
            if (!cp) continue;
            k->mapped[sc] = 1;
            if (dead && dead_keys) {
                k->ch[sc][lv] = accent_alone((unsigned)cp);
                k->dead[sc] |= (uint8_t)(1 << lv);
                // What it makes of each printable ASCII character, where that is one 437 has.
                int sym = keyboard_layout_translate((uint16_t)sc, lv & 1, lv >> 1);
                for (int base = 0x21; base < 0x7F && KB_SYM_IS_DEAD(sym); base++) {
                    uint32_t out[2];
                    keyboard_layout_compose_reset();
                    keyboard_layout_compose(sym, out);
                    int got = keyboard_layout_compose(base, out), b = got == 1 ? ucharset_cp437_byte(out[0]) : -1;
                    if (b < 0x80) continue;
                    if (k->ncomp == cap) {
                        struct dos16_keyb_compose *g = realloc(k->comp, sizeof *g * (cap = cap * 2 + 64));
                        if (!g) break;
                        k->comp = g;
                    }
                    k->comp[k->ncomp++] = (struct dos16_keyb_compose){ (uint8_t)sc, (uint8_t)lv, (uint8_t)base, (uint8_t)b };
                }
                keyboard_layout_compose_reset();
            } else {
                int b = dead ? accent_alone((unsigned)cp) : ucharset_cp437_byte((unsigned)cp);
                k->ch[sc][lv] = b > 0 ? (uint8_t)b : 0;
            }
        }
        k->caps[sc] = keyboard_layout_translate_caps((uint16_t)sc, 0, 0, 1) != keyboard_layout_translate((uint16_t)sc, 0, 0);
    }
    free(m);
    return 0;
}

int keyb16_session(char *out, size_t cap) {
    if (!usetting_get("system.keyboard.layout", out, cap) || !out[0]) snprintf(out, cap, "us");
    return 0;
}
