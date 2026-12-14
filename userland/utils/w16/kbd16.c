// kbd16.c -- the keyboard as a DOS program finds it (dos16.h): keys by
// position become the scan codes a keyboard sends (set 1, through the 8042
// in pc16.c), the BIOS's INT 9 turns them into the shift states and the
// 16-key buffer in the BDA, and INT 16h hands keys out of that buffer.
//
// The path is the PC's own, so a game that hooks INT 9 and reads port 60h
// sees every make and break code, and a program that reads the BDA's
// buffer directly finds the keys there. THE CHARACTERS ARE KEYB'S: the
// layout in d->keyb (SaunaOS's, or the one KEYB named) where it has the key,
// else the US layout's, as a BIOS without KEYB gave them; the scan codes are
// the key's position whatever the layout, as with DOS's KEYB.
//
// Typematic repeat is the keyboard's job, so it is made here from emulated
// time: the AT's power-on 500 ms delay and 10.9 keys a second, or what INT
// 16h 0305h sets.
#include "dos16.h"
#include "input_keys.h"

#include <string.h>

#define BDA(o) (DOS16_BDA_SEG * 16u + (o))
#define BUF_START 0x1E
#define BUF_END 0x3E

// BDA 40:17 and 40:18.
enum {
    K_RSHIFT = 0x01, K_LSHIFT = 0x02, K_CTRL = 0x04, K_ALT = 0x08,
    K_SCROLL = 0x10, K_NUM = 0x20, K_CAPS = 0x40, K_INSERT = 0x80,
};
enum { K2_LCTRL = 0x01, K2_LALT = 0x02, K2_SCROLL_DOWN = 0x10, K2_NUM_DOWN = 0x20, K2_CAPS_DOWN = 0x40 };
// BDA 40:96: the last code was E0h; a right Ctrl or Alt is down.
enum { K3_E0 = 0x02, K3_RCTRL = 0x04, K3_RALT = 0x08 };
// BDA 40:19: the number typed so far on the keypad with Alt held, the IBM BIOS's own work area.
#define ALT_INPUT 0x19

// The digit a keypad key (not a grey E0h one) types with Alt held, else -1.
static int keypad_digit(int sc) {
    static const signed char DIG[] = { 7, 8, 9, -1, 4, 5, 6, -1, 1, 2, 3, 0 };   // scan codes 47h-52h
    return sc >= 0x47 && sc <= 0x52 ? DIG[sc - 0x47] : -1;
}

// THE BDA IS THE RUNNING PROGRAM'S, through its page tables (dos16_lin()): under WIN386 each virtual
// machine has its own, and the keys and shift states in the physical one were another machine's -- a
// windowed DOS prompt lost every other key. The whole BDA lies in one page; where it cannot be reached
// (the host call's #PF, run again once the page is in) a scratch copy.
static uint8_t *bda(struct dos16 *d) {
    static uint8_t scratch[0x100];
    uint8_t *p = dos16_lin(d, BDA(0), 0x100);
    return p ? p : scratch;
}
static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }

// --- keys by position into scan codes -------------------------------------------------

// evdev's numbers 1-88 ARE set 1's scan codes (Linux took them from it); the grey keys past them
// are E0-prefixed twins of the keypad's.
static int extended(int code) {
    switch (code) {
    case INPUT_KEY_KPENTER: return 0x1C;
    case INPUT_KEY_RIGHTCTRL: return 0x1D;
    case INPUT_KEY_KPSLASH: return 0x35;
    case INPUT_KEY_SYSRQ: return 0x37;
    case INPUT_KEY_RIGHTALT: return 0x38;
    case INPUT_KEY_HOME: return 0x47;
    case INPUT_KEY_UP: return 0x48;
    case INPUT_KEY_PAGEUP: return 0x49;
    case INPUT_KEY_LEFT: return 0x4B;
    case INPUT_KEY_RIGHT: return 0x4D;
    case INPUT_KEY_END: return 0x4F;
    case INPUT_KEY_DOWN: return 0x50;
    case INPUT_KEY_PAGEDOWN: return 0x51;
    case INPUT_KEY_INSERT: return 0x52;
    case INPUT_KEY_DELETE: return 0x53;
    case INPUT_KEY_LEFTMETA: return 0x5B;
    case INPUT_KEY_RIGHTMETA: return 0x5C;
    case INPUT_KEY_COMPOSE: return 0x5D;
    default: return 0;
    }
}

// A key's make code as the keyboard sends it: 1 or 2 bytes, 0 for a key set 1 has no code for.
static unsigned make_code(int code, uint8_t out[3]) {
    if (code >= 1 && code <= 88) { out[0] = (uint8_t)code; return 1; }
    int e = extended(code);
    if (!e) return 0;
    out[0] = 0xE0;
    out[1] = (uint8_t)e;
    return 2;
}

static int is_lock_or_shift(int code) {
    return code == INPUT_KEY_LEFTSHIFT || code == INPUT_KEY_RIGHTSHIFT || code == INPUT_KEY_LEFTCTRL ||
           code == INPUT_KEY_RIGHTCTRL || code == INPUT_KEY_LEFTALT || code == INPUT_KEY_RIGHTALT ||
           code == INPUT_KEY_CAPSLOCK || code == INPUT_KEY_NUMLOCK || code == INPUT_KEY_SCROLLLOCK;
}

void dos16_key(struct dos16 *d, int code, int down) {
    if (code == INPUT_KEY_PAUSE) {                   // make only, and the whole sequence at once
        static const uint8_t pause[6] = { 0xE1, 0x1D, 0x45, 0xE1, 0x9D, 0xC5 };
        static const uint8_t brk[4] = { 0xE0, 0x46, 0xE0, 0xC6 };   // with Ctrl held: Break
        if (down && d->ctrl_held) pc16_key_bytes(d, brk, 4);   // the keyboard knows, not the BIOS yet
        else if (down) pc16_key_bytes(d, pause, 6);
        return;
    }
    if (code == INPUT_KEY_LEFTCTRL || code == INPUT_KEY_RIGHTCTRL) {
        uint8_t bit = code == INPUT_KEY_LEFTCTRL ? 1 : 2;
        d->ctrl_held = down ? (uint8_t)(d->ctrl_held | bit) : (uint8_t)(d->ctrl_held & ~bit);
    }
    uint8_t b[3];
    unsigned n = make_code(code, b);
    if (!n) return;
    if (!down) b[n - 1] |= 0x80;
    pc16_key_bytes(d, b, n);
    // The keyboard repeats the key pressed last while it is held -- not the shifts and locks.
    if (down && !is_lock_or_shift(code)) {
        memcpy(d->rep_code, b, n);
        d->rep_len = (uint8_t)n;
        d->rep_next_ms = d->ms + d->rep_delay_ms;
    } else if (!down && d->rep_len && (b[n - 1] & 0x7F) == d->rep_code[d->rep_len - 1] && n == d->rep_len) {
        d->rep_len = 0;
    }
}

void kbd16_tick(struct dos16 *d) {
    if (!d->rep_len || d->ms < d->rep_next_ms) return;
    pc16_key_bytes(d, d->rep_code, d->rep_len);
    d->rep_next_ms = d->ms + d->rep_period_ms;
}

// --- INT 9: scan codes into the buffer --------------------------------------------------

// The IBM BIOS's words for scan codes 01h-58h: plain, Shift, Ctrl, Alt (scan code << 8 | character;
// 0 for a combination that gives nothing). Letters take Caps Lock, the keypad Num Lock.
static const uint16_t g_keys[0x59][4] = {
    [0x01] = { 0x011B, 0x011B, 0x011B, 0x0100 },
    [0x02] = { 0x0231, 0x0221, 0, 0x7800 }, [0x03] = { 0x0332, 0x0340, 0x0300, 0x7900 },
    [0x04] = { 0x0433, 0x0423, 0, 0x7A00 }, [0x05] = { 0x0534, 0x0524, 0, 0x7B00 },
    [0x06] = { 0x0635, 0x0625, 0, 0x7C00 }, [0x07] = { 0x0736, 0x075E, 0x071E, 0x7D00 },
    [0x08] = { 0x0837, 0x0826, 0, 0x7E00 }, [0x09] = { 0x0938, 0x092A, 0, 0x7F00 },
    [0x0A] = { 0x0A39, 0x0A28, 0, 0x8000 }, [0x0B] = { 0x0B30, 0x0B29, 0, 0x8100 },
    [0x0C] = { 0x0C2D, 0x0C5F, 0x0C1F, 0x8200 }, [0x0D] = { 0x0D3D, 0x0D2B, 0, 0x8300 },
    [0x0E] = { 0x0E08, 0x0E08, 0x0E7F, 0x0E00 }, [0x0F] = { 0x0F09, 0x0F00, 0x9400, 0xA500 },
    [0x1A] = { 0x1A5B, 0x1A7B, 0x1A1B, 0x1A00 }, [0x1B] = { 0x1B5D, 0x1B7D, 0x1B1D, 0x1B00 },
    [0x1C] = { 0x1C0D, 0x1C0D, 0x1C0A, 0x1C00 },
    [0x27] = { 0x273B, 0x273A, 0, 0x2700 }, [0x28] = { 0x2827, 0x2822, 0, 0x2800 },
    [0x29] = { 0x2960, 0x297E, 0, 0x2900 }, [0x2B] = { 0x2B5C, 0x2B7C, 0x2B1C, 0x2B00 },
    [0x33] = { 0x332C, 0x333C, 0, 0x3300 }, [0x34] = { 0x342E, 0x343E, 0, 0x3400 },
    [0x35] = { 0x352F, 0x353F, 0, 0x3500 }, [0x37] = { 0x372A, 0x372A, 0x9600, 0x3700 },
    [0x39] = { 0x3920, 0x3920, 0x3920, 0x3920 },
    [0x47] = { 0x4700, 0x4737, 0x7700, 0 }, [0x48] = { 0x4800, 0x4838, 0x8D00, 0 },
    [0x49] = { 0x4900, 0x4939, 0x8400, 0 }, [0x4A] = { 0x4A2D, 0x4A2D, 0x8E00, 0x4A00 },
    [0x4B] = { 0x4B00, 0x4B34, 0x7300, 0 }, [0x4C] = { 0x4C00, 0x4C35, 0x8F00, 0 },
    [0x4D] = { 0x4D00, 0x4D36, 0x7400, 0 }, [0x4E] = { 0x4E2B, 0x4E2B, 0x9000, 0x4E00 },
    [0x4F] = { 0x4F00, 0x4F31, 0x7500, 0 }, [0x50] = { 0x5000, 0x5032, 0x9100, 0 },
    [0x51] = { 0x5100, 0x5133, 0x7600, 0 }, [0x52] = { 0x5200, 0x5230, 0x9200, 0 },
    [0x53] = { 0x5300, 0x532E, 0x9300, 0 },
    [0x56] = { 0x565C, 0x567C, 0, 0 },
    [0x57] = { 0x8500, 0x8700, 0x8900, 0x8B00 }, [0x58] = { 0x8600, 0x8800, 0x8A00, 0x8C00 },
};
static const char g_letters[] = "qwertyuiop\0\0\0\0asdfghjkl\0\0\0\0\0zxcvbnm";   // scan codes 10h-32h

// The word for scan code `sc` with the shift states `f`; 0 for nothing.
static uint16_t key_word(int sc, uint8_t f, int e0) {
    int shift = (f & (K_LSHIFT | K_RSHIFT)) != 0;
    if (sc >= 0x3B && sc <= 0x44) {                  // F1-F10
        int i = sc - 0x3B;
        if (f & K_ALT) return (uint16_t)((0x68 + i) << 8);
        if (f & K_CTRL) return (uint16_t)((0x5E + i) << 8);
        if (shift) return (uint16_t)((0x54 + i) << 8);
        return (uint16_t)(sc << 8);
    }
    if (sc >= 0x10 && sc <= 0x32 && g_letters[sc - 0x10]) {
        uint8_t ch = (uint8_t)g_letters[sc - 0x10];
        if (f & K_ALT) return (uint16_t)(sc << 8);
        if (f & K_CTRL) return (uint16_t)(sc << 8 | (ch - 0x60));
        if (shift != ((f & K_CAPS) != 0)) ch = (uint8_t)(ch - 0x20);
        return (uint16_t)(sc << 8 | ch);
    }
    if (e0) {                                        // the grey keys: E0h for a character, their own Alt codes
        switch (sc) {
        case 0x1C: return f & K_ALT ? 0xA600 : f & K_CTRL ? 0xE00A : 0xE00D;
        case 0x35: return f & K_ALT ? 0xA400 : f & K_CTRL ? 0x9500 : 0xE02F;
        case 0x47: case 0x48: case 0x49: case 0x4B: case 0x4D: case 0x4F: case 0x50: case 0x51: case 0x52:
        case 0x53: {
            if (f & K_ALT) return (uint16_t)((sc + 0x50) << 8);
            uint16_t w = g_keys[sc][f & K_CTRL ? 2 : 0];
            return (uint16_t)((w & 0xFF00) | 0xE0);
        }
        default: return 0;
        }
    }
    if (sc >= 0x47 && sc <= 0x53 && sc != 0x4A && sc != 0x4E && !(f & (K_ALT | K_CTRL)))   // Num Lock flips Shift
        return g_keys[sc][shift != ((f & K_NUM) != 0)];
    if (sc > 0x58) return 0;
    return g_keys[sc][f & K_ALT ? 3 : f & K_CTRL ? 2 : shift ? 1 : 0];
}

static int buf_put(struct dos16 *d, uint16_t w);

// KEYB's character for scan code `sc` with the shift states `f` (*dead: a dead key's accent), or -1 to
// leave the key to the BIOS's own table: a key the layout lacks, Alt with it, Ctrl with no letter, AltGr
// over nothing.
static int keyb_char(struct dos16 *d, int sc, uint8_t f, int *dead, int *level) {
    const struct dos16_keyb *k = &d->keyb;
    *dead = 0;
    if (!k->code[0] || sc >= DOS16_KEYB_KEYS || !k->mapped[sc]) return -1;
    int shift = (f & (K_LSHIFT | K_RSHIFT)) != 0;
    if ((bda(d)[0x96] & K3_RALT) || ((f & K_CTRL) && (f & K_ALT))) {   // AltGr, or Ctrl+Alt
        int lv = shift && (k->ch[sc][3] || (k->dead[sc] & 8)) ? 3 : 2;      // level 4 falls back to 3
        if (!k->ch[sc][lv]) return -1;
        *dead = (k->dead[sc] >> lv) & 1;
        *level = lv;
        return k->ch[sc][lv];
    }
    if (f & K_ALT) return -1;
    if (f & K_CTRL) {                                // Ctrl+letter by the letter the layout puts there
        uint8_t c = k->ch[sc][0];
        return c >= 'a' && c <= 'z' ? c - 0x60 : -1;
    }
    if ((f & K_CAPS) && k->caps[sc]) shift = !shift;
    *dead = (k->dead[sc] >> shift) & 1;
    *level = shift;
    return k->ch[sc][shift];
}

// What the pending dead key makes of character ch: the composed character, or 0 for none.
static uint8_t keyb_compose(const struct dos16_keyb *k, int ch) {
    for (unsigned i = 0; i < k->ncomp; i++)
        if (k->comp[i].sc == k->pending_sc && k->comp[i].level == k->pending_level && k->comp[i].base == ch)
            return k->comp[i].out;
    return 0;
}

// A character of the layout's typed: a dead key waits for the next, which it composes with if it can
// -- otherwise its accent comes first (Windows' rule, and SaunaOS's: api/keyboard_layout.h).
static void keyb_typed(struct dos16 *d, int sc, int ch, int dead, int level) {
    struct dos16_keyb *k = &d->keyb;
    if (k->pending) {
        uint16_t accent = (uint16_t)(k->pending_sc << 8 | k->pending);
        int same = dead && sc == k->pending_sc && level == k->pending_level;
        uint8_t out = dead ? 0 : keyb_compose(k, ch);
        k->pending = 0;
        if (same || (!dead && ch == ' ')) { buf_put(d, accent); return; }   // the accent alone
        if (out) { buf_put(d, (uint16_t)(sc << 8 | out)); return; }
        buf_put(d, accent);
    }
    if (dead) {
        k->pending = (uint8_t)ch;
        k->pending_sc = (uint8_t)sc;
        k->pending_level = (uint8_t)level;
        return;
    }
    if (ch) buf_put(d, (uint16_t)(sc << 8 | ch));
}

static int buf_next(struct dos16 *d, uint16_t p) {
    uint16_t start = rd16(d, BDA(0x80)), end = rd16(d, BDA(0x82));
    p = (uint16_t)(p + 2);
    return p >= end ? start : p;
}

// The key into the buffer; 0 when it is full (the BIOS beeped and dropped it).
static int buf_put(struct dos16 *d, uint16_t w) {
    uint16_t tail = rd16(d, BDA(0x1C));
    uint16_t next = (uint16_t)buf_next(d, tail);
    if (next == rd16(d, BDA(0x1A))) return 0;
    if (tail >= 0x100 - 1) return 0;                 // a program pointed the buffer past the BDA
    wr16(d, BDA(tail), w);
    wr16(d, BDA(0x1C), next);
    return 1;
}

int kbd16_peek(struct dos16 *d, int take) {
    uint16_t head = rd16(d, BDA(0x1A));
    if (head == rd16(d, BDA(0x1C)) || head >= 0x100 - 1) return -1;
    uint16_t w = rd16(d, BDA(head));
    if (take) wr16(d, BDA(0x1A), (uint16_t)buf_next(d, head));
    return w;
}

void kbd16_init(struct dos16 *d) {
    wr16(d, BDA(0x1A), BUF_START);
    wr16(d, BDA(0x1C), BUF_START);
    wr16(d, BDA(0x80), BUF_START);
    wr16(d, BDA(0x82), BUF_END);
    bda(d)[0x17] = K_NUM;                            // Num Lock on, as most BIOSes booted
    bda(d)[0x96] = 0x10;                             // an MF2 keyboard
    d->rep_delay_ms = 500;
    d->rep_period_ms = 92;
}

int kbd16_int09(struct dos16 *d) {
    d->cpu.flags &= (uint16_t)~F_CF;                 // set only for Ctrl+Break: the stub's INT 1Bh
    uint8_t code = (uint8_t)d->cpu.r[R_AX].w;      // the stub's own IN from 60h
    uint8_t *b = bda(d), *f = &b[0x17], *f2 = &b[0x18], *f3 = &b[0x96];
    int e0 = (*f3 & K3_E0) != 0;
    *f3 &= (uint8_t)~K3_E0;
    if (code == 0xE0) { *f3 |= K3_E0; return 0; }
    if (code == 0xE1 || code >= 0xFA) { return 0; }   // Pause's prefix, the keyboard's replies
    int up = code & 0x80, sc = code & 0x7F;
    if (sc == 0x46 && (*f & K_CTRL)) {               // Ctrl+Break (Ctrl+Scroll Lock on an 84-key board)
        if (!up) {                                   // the buffer emptied but for 0000h, 40:71's bit, INT 1Bh
            wr16(d, BDA(0x1A), rd16(d, BDA(0x1C)));
            buf_put(d, 0x0000);
            b[0x71] |= 0x80;
            d->cpu.flags |= F_CF;                    // the handler's INT 1Bh (bios16.c's INT 09h stub)
            return 0;
        }
        return 0;
    }
    switch (sc) {
    case 0x2A: case 0x36:                            // the Shifts (E0 2A is the grey keys' fake one)
        if (!e0) {
            uint8_t bit = sc == 0x2A ? K_LSHIFT : K_RSHIFT;
            *f = up ? (uint8_t)(*f & ~bit) : (uint8_t)(*f | bit);
        }
        break;
    case 0x1D: case 0x38: {                          // Ctrl, Alt: left in 40:18, right in 40:96
        uint8_t left = sc == 0x1D ? K2_LCTRL : K2_LALT, right = sc == 0x1D ? K3_RCTRL : K3_RALT;
        uint8_t *which = e0 ? f3 : f2, bit = e0 ? right : left;
        *which = up ? (uint8_t)(*which & ~bit) : (uint8_t)(*which | bit);
        int on = (*f2 & left) || (*f3 & right);
        uint8_t both = sc == 0x1D ? K_CTRL : K_ALT;
        if (sc == 0x38 && !up && !(*f & K_ALT)) b[ALT_INPUT] = 0;
        *f = on ? (uint8_t)(*f | both) : (uint8_t)(*f & ~both);
        // Alt let go after digits on the keypad: the character they number, mod 256 and in the code
        // page as it stands, with scan code 0 -- Alt+132 is a-umlaut in CP437. A 0 types nothing.
        if (sc == 0x38 && up && !on && b[ALT_INPUT]) {
            if (d->keyb.pending) {                   // a dead key's accent first, as before any key it cannot take
                buf_put(d, (uint16_t)(d->keyb.pending_sc << 8 | d->keyb.pending));
                d->keyb.pending = 0;
            }
            buf_put(d, b[ALT_INPUT]);
            b[ALT_INPUT] = 0;
        }
        break;
    }
    case 0x3A: case 0x45: case 0x46: {               // Caps, Num and Scroll Lock toggle on the press
        uint8_t lock = sc == 0x3A ? K_CAPS : sc == 0x45 ? K_NUM : K_SCROLL;
        uint8_t held = sc == 0x3A ? K2_CAPS_DOWN : sc == 0x45 ? K2_NUM_DOWN : K2_SCROLL_DOWN;
        if (up) *f2 &= (uint8_t)~held;
        else if (!(*f2 & held)) { *f2 |= held; *f ^= lock; }
        break;
    }
    default:
        if (up) break;
        if ((*f & K_ALT) && !(*f & K_CTRL) && !e0 && keypad_digit(sc) >= 0) {   // whatever Num Lock says
            b[ALT_INPUT] = (uint8_t)(b[ALT_INPUT] * 10 + keypad_digit(sc));
            break;
        }
        if (*f & K_ALT) b[ALT_INPUT] = 0;            // any other key ends the number unsent
        if (sc == 0x52 && !(*f & (K_ALT | K_CTRL))) *f ^= K_INSERT;
        int dead, level = 0, ch = e0 ? -1 : keyb_char(d, sc, *f, &dead, &level);
        if (ch >= 0) { keyb_typed(d, sc, ch, dead, level); break; }
        uint16_t w = key_word(sc, *f, e0);
        if (w && d->keyb.pending) {                  // a dead key, then a key the layout left to the BIOS
            uint8_t accent = d->keyb.pending, out = keyb_compose(&d->keyb, w & 0xFF);
            d->keyb.pending = 0;
            if (sc == 0x0E || sc == 0x01) break;     // Backspace or Esc takes the accent back
            if (out && !(*f & (K_CTRL | K_ALT))) { buf_put(d, (uint16_t)(sc << 8 | out)); break; }
            buf_put(d, (uint16_t)(d->keyb.pending_sc << 8 | accent));
        }
        if (w) buf_put(d, w);
        break;
    }
    return 0;
}

// --- INT 16h ------------------------------------------------------------------------

// A key INT 16h 00h/01h may hand out: not one only the enhanced functions know (F11, F12, the Alt
// and Ctrl forms past 84h); a grey key's E0h reads as 00h.
static int plain(int w) { return (w >> 8) <= 0x84 || (w >> 8) == 0xE0; }
static uint16_t as_plain(int w) {
    if ((w & 0xFF) == 0xE0 && (w >> 8)) w &= 0xFF00;
    if ((w >> 8) == 0xE0) w = (w & 0xFF) | ((w & 0xFF) == 0x2F ? 0x3500 : 0x1C00);   // grey Enter and /
    return (uint16_t)w;
}

int kbd16_take_plain(struct dos16 *d) {
    int w;
    while ((w = kbd16_peek(d, 1)) >= 0)
        if (plain(w)) return as_plain(w);
    return -1;
}

int kbd16_int16(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    int w;
    switch (ah) {
    case 0x00: case 0x10:
        for (;;) {
            if ((w = kbd16_peek(d, 1)) < 0) return bios16_wait(d);
            if (ah == 0x10) break;
            if (plain(w)) { w = as_plain(w); break; }
        }
        c->r[R_AX].w = (uint16_t)w;
        return 0;
    case 0x01: case 0x11:
        while ((w = kbd16_peek(d, 0)) >= 0 && ah == 0x01 && !plain(w)) kbd16_peek(d, 1);
        bios16_ret_flag(d, F_ZF, w < 0);
        if (w >= 0) c->r[R_AX].w = ah == 0x01 ? as_plain(w) : (uint16_t)w;
        return 0;
    case 0x02:
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | bda(d)[0x17]);
        return 0;
    case 0x12: {
        uint8_t f2 = bda(d)[0x18], f3 = bda(d)[0x96];
        uint8_t hi = (uint8_t)((f2 & 0x73) | (f3 & K3_RCTRL ? 0x04 : 0) | (f3 & K3_RALT ? 0x08 : 0));
        c->r[R_AX].w = (uint16_t)(hi << 8 | bda(d)[0x17]);
        return 0;
    }
    case 0x03:
        if ((c->r[R_AX].w & 0xFF) == 0x05) {          // BH the delay (250 ms steps), BL the rate's code
            static const uint16_t rate[32] = { 33, 37, 42, 46, 48, 54, 58, 63, 67, 75, 83, 92, 100, 109, 116, 125,
                                               133, 149, 167, 182, 200, 217, 233, 250, 270, 303, 333, 370, 400,
                                               435, 476, 500 };
            d->rep_delay_ms = (uint16_t)(((c->r[R_BX].w >> 8) & 3) * 250 + 250);
            d->rep_period_ms = rate[c->r[R_BX].w & 31];
        }
        return 0;
    case 0x05:                                       // CX into the buffer: AL 0, or 1 when it was full
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | !buf_put(d, c->r[R_CX].w));
        return 0;
    case 0x09:                                       // what 03h can do: all of it
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | 0x0F);
        return 0;
    case 0x0A:                                       // an MF2 keyboard's ID
        c->r[R_BX].w = 0x41AB;
        return 0;
    default:
        return 0;                                    // the BIOS ignored what it did not know: KEYB's probes
    }
}
