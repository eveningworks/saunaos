// keyscript16.c -- a DOS program typed to by a script (`w16 --keys`, `dos16_check run --keys`): keys,
// held modifiers, waits, the mouse, and steps that wait on the picture rather than a guessed time.
// One parser and one stepper for the window and the host check, so a script tried on the host runs
// the same on a machine reached only over the network (tools/dev/remote.py launch).
//
// A KEY A STEP, EACH 30 EMULATED MS: Shift or Ctrl down, the key down, then up 10 ms later. A {dNN}
// or {uNN} is its one edge alone; an {until} holds the script, checked each UNTIL_MS, and the step
// after it comes the millisecond it held.
#include "dos16.h"
#include "input_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A character typed: its key and whether Shift is held, the US layout's. 0 for one not on it.
static int key_of(char ch, int *shift) {
    static const char row1[] = "1234567890-=", row1s[] = "!@#$%^&*()_+";
    static const char *letters = "qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./", *shifted = "QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    *shift = 0;
    for (int i = 0; i < 12; i++) {
        if (ch == row1[i]) return INPUT_KEY_1 + i;
        if (ch == row1s[i]) { *shift = 1; return INPUT_KEY_1 + i; }
    }
    for (int i = 0; i < 38; i++) {
        if (letters[i] && ch == letters[i]) return INPUT_KEY_Q + i;
        if (shifted[i] && ch == shifted[i]) { *shift = 1; return INPUT_KEY_Q + i; }
    }
    if (ch == ' ') return INPUT_KEY_SPACE;
    return 0;
}

// The keys of TEXT, each a code with Shift, Ctrl, Alt or AltGr (the right Alt) held: -1 entries end it.
// {sh} {ctl} {alt} {ra} hold theirs for the key after; {kNN} is evdev key NN; {dNN} and {uNN} only
// press it and only let it go, so a key stays down across the keys between (Alt with keypad digits);
// {brk} Ctrl+Pause; \r Enter, \b Backspace, \e Esc, \t Tab, \\ a backslash.
// WHAT A SCRIPT WAITS ON, NOT HOW LONG: {until X,Y=RRGGBB} (or !=) holds the script until the picture's
// pixel X,Y -- as the window shows it, text or graphics -- is (or stops being) that colour, so a key
// waits for the screen that takes it; {at X,Y} puts the pointer on picture pixel X,Y and {bN} sets the
// buttons (1 left, 2 right), so a click waits with the keys: {at 52,184}{b1}{w150}{b0}.
enum { T_KEY, T_DOWN, T_UP, T_WAIT, T_UNTIL, T_AT, T_BTN };
// A PIXEL WAIT LOOKS EACH UNTIL_MS (the window's SHOT_MS), NOT EACH MILLISECOND: a look is a snapshot
// and a whole render, and a program writing the picture every millisecond (Descent II's movies, into
// the card's front buffer) defeats picture_px()'s cache -- a run measured with an {until} open timed
// the script (68% on the ASUS), not the program.
#define UNTIL_MS 10
struct typed { int code, shift, ctrl, alt, altgr, only, x, y, neg; uint32_t rgb; };   // only: T_*
static int parse_keys(const char *t, struct typed *out, int cap) {
    static const struct { const char *name; int code; } named[] = {
        { "{up}", INPUT_KEY_UP }, { "{down}", INPUT_KEY_DOWN }, { "{left}", INPUT_KEY_LEFT },
        { "{right}", INPUT_KEY_RIGHT }, { "{f1}", INPUT_KEY_F1 }, { "{home}", INPUT_KEY_HOME },
        { "{end}", INPUT_KEY_END }, { "{pgdn}", INPUT_KEY_PAGEDOWN }, { "{f12}", INPUT_KEY_F12 },
        { "{f2}", INPUT_KEY_F2 }, { "{f3}", INPUT_KEY_F3 }, { "{f4}", INPUT_KEY_F4 }, { "{f5}", INPUT_KEY_F5 },
        { "{f6}", INPUT_KEY_F6 }, { "{f7}", INPUT_KEY_F7 }, { "{f8}", INPUT_KEY_F8 }, { "{f9}", INPUT_KEY_F9 },
        { "{ins}", INPUT_KEY_INSERT }, { "{del}", INPUT_KEY_DELETE }, { "{pgup}", INPUT_KEY_PAGEUP },
    };
    int n = 0;
    struct typed held = { 0 };
    while (*t && n < cap) {
        struct typed k = held;
        if (!strncmp(t, "{sh}", 4) || !strncmp(t, "{ctl}", 5) || !strncmp(t, "{alt}", 5) || !strncmp(t, "{ra}", 4)) {
            if (t[1] == 's') held.shift = 1;
            else if (t[1] == 'c') held.ctrl = 1;
            else if (t[1] == 'a') held.alt = 1;
            else held.altgr = 1;
            t = strchr(t, '}') + 1;
            continue;
        }
        held = (struct typed){ 0 };
        if (t[0] == '{' && t[1] == 'w' && t[2] >= '0' && t[2] <= '9') {   // {wMS}: nothing typed for MS
            for (int slots = (atoi(t + 2) + 29) / 30; slots-- > 0;) {
                if (n == cap) return -1;
                out[n++] = (struct typed){ .only = T_WAIT };
            }
            t = strchr(t, '}');
            if (!t) return -1;
            t++;
            continue;
        }
        int a, b, len = 0;
        char op[3];
        unsigned rgb;
        if (sscanf(t, "{until %d,%d%2[!=]%6x}%n", &a, &b, op, &rgb, &len) == 4 && len && (op[0] == '=' || !strcmp(op, "!="))) {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_UNTIL, .x = a, .y = b, .neg = op[0] == '!', .rgb = rgb };
            t += len;
            continue;
        }
        if (sscanf(t, "{at %d,%d}%n", &a, &b, &len) == 2 && len) {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_AT, .x = a, .y = b };
            t += len;
            continue;
        }
        if (t[0] == '{' && t[1] == 'b' && t[2] >= '0' && t[2] <= '9' && t[3] == '}') {
            if (n == cap) return -1;
            out[n++] = (struct typed){ .only = T_BTN, .x = t[2] - '0' };
            t += 4;
            continue;
        }
        if (t[0] == '{' && (t[1] == 'k' || t[1] == 'd' || t[1] == 'u') && t[2] >= '0' && t[2] <= '9') {
            k.code = atoi(t + 2);
            k.only = t[1] == 'd' ? T_DOWN : t[1] == 'u' ? T_UP : T_KEY;
            if (k.only && (k.shift || k.ctrl || k.alt || k.altgr)) return -1;   // its one edge alone, nothing held
            t = strchr(t, '}');
            if (!t) return -1;
            t++;
        } else if (!strncmp(t, "{brk}", 5)) {
            k.ctrl = 1;
            k.code = INPUT_KEY_PAUSE;
            t += 5;
        } else if (t[0] == '^' && t[1]) { k.ctrl = 1; k.code = key_of((char)(t[1] | 0x20), &k.shift); k.shift = 0; t += 2; }
        else if (t[0] == '\\' && t[1]) {
            k.code = t[1] == 'r' ? INPUT_KEY_ENTER : t[1] == 'b' ? INPUT_KEY_BACKSPACE : t[1] == 'e' ? INPUT_KEY_ESC
                   : t[1] == 't' ? INPUT_KEY_TAB : t[1] == '\\' ? key_of('\\', &k.shift) : 0;
            t += 2;
        } else if (t[0] == '{') {
            for (unsigned i = 0; i < sizeof named / sizeof named[0]; i++)
                if (!strncmp(t, named[i].name, strlen(named[i].name))) { k.code = named[i].code; t += strlen(named[i].name); break; }
            if (!k.code) return -1;
        } else {
            int sh;
            k.code = key_of(*t++, &sh);
            k.shift |= sh;
        }
        if (!k.code) return -1;
        out[n++] = k;
    }
    if (*t) return -1;                                // more than fits: refused, not cut short
    return n;
}

struct dos16_keys {
    struct typed *step;
    int n, at, until_open;
    unsigned next_ms, up_ms;
    struct typed *up;
    uint32_t *px;                                       // the picture, for {until} and {at}
    unsigned px_w, px_h;                                // ...its size, and the 3D card's picture_gen it
    uint64_t px_gen;                                    // was made at (px_card), to be used again until
    int px_card;                                        // that moves
};

// The picture's size and pixel (x, y) as the window shows it, text or graphics; 0 when outside it.
static int picture_px(struct dos16_keys *k, struct dos16 *d, int x, int y, uint32_t *rgb, unsigned *w, unsigned *h) {
    static struct dos16_screen s;                      // the thread running the machine's alone
    if (!k->px && !(k->px = malloc(sizeof(uint32_t) * (DOS16_GFX_MAX > DOS16_PIX_W * DOS16_PIX_H ? DOS16_GFX_MAX
                                                                                                  : DOS16_PIX_W * DOS16_PIX_H))))
        return 0;
    // THE 3D CARD'S PICTURE RENDERED AGAIN ONLY WHEN IT MAY HAVE CHANGED: a 640x480 snapshot and render
    // each millisecond an {until} waited cost more than the millisecond itself on a slow host. The VGA's
    // has no such count, and is rendered each time.
    struct voodoo16_counts vc;
    int card = voodoo16_showing(d);
    if (card) voodoo16_counts(d, &vc);
    if (card && k->px_card && vc.picture_gen == k->px_gen) {
        *w = k->px_w, *h = k->px_h;
    } else {
        dos16_snapshot(d, &s);
        if (s.gfx) {
            vga16_render_gfx(&s, k->px);
            *w = s.w, *h = s.h;
        } else {
            vga16_render_text(&s, 0, 1, k->px);
            *w = DOS16_PIX_W, *h = DOS16_PIX_H;
        }
        k->px_w = *w, k->px_h = *h, k->px_card = card;
        if (card) k->px_gen = vc.picture_gen;
    }
    if (x < 0 || y < 0 || (unsigned)x >= *w || (unsigned)y >= *h) return 0;
    *rgb = k->px[(unsigned)y * *w + (unsigned)x] & 0xFFFFFF;
    return 1;
}

struct dos16_keys *dos16_keys_new(const char *text, unsigned at_ms) {
    struct dos16_keys *k = calloc(1, sizeof *k);
    if (!k) return 0;
    // A step each 30 ms of a {w}: as many as the text asks for, counted before parsing into them.
    size_t cap = strlen(text) + 1;
    for (const char *p = text; (p = strstr(p, "{w")); p += 2) cap += (size_t)(atoi(p + 2) + 29) / 30;
    k->step = malloc(cap * sizeof *k->step);
    k->n = k->step ? parse_keys(text, k->step, (int)cap) : -1;
    if (k->n < 0) {
        dos16_keys_free(k);
        return 0;
    }
    k->next_ms = at_ms;
    return k;
}

void dos16_keys_free(struct dos16_keys *k) {
    if (!k) return;
    free(k->step);
    free(k->px);
    free(k);
}

void dos16_keys_ms(struct dos16_keys *k, struct dos16 *d, unsigned ms) {
    if (k->up && ms >= k->up_ms) {
        struct typed *u = k->up;
        dos16_key(d, u->code, 0);
        if (u->altgr) dos16_key(d, INPUT_KEY_RIGHTALT, 0);
        if (u->alt) dos16_key(d, INPUT_KEY_LEFTALT, 0);
        if (u->ctrl) dos16_key(d, INPUT_KEY_LEFTCTRL, 0);
        if (u->shift) dos16_key(d, INPUT_KEY_LEFTSHIFT, 0);
        k->up = 0;
    }
    while (k->at < k->n && ms >= k->next_ms) {
        struct typed *t = &k->step[k->at];
        uint32_t rgb = 0;
        unsigned w, h;
        if (t->only == T_UNTIL) {
            int have = picture_px(k, d, t->x, t->y, &rgb, &w, &h);
            if (!have || (rgb == t->rgb) == t->neg) {   // not yet: again UNTIL_MS on
                k->until_open = 1;
                k->next_ms = ms + UNTIL_MS;
                return;
            }
            k->until_open = 0;
            k->at++;
            continue;                                   // the next step this millisecond
        }
        if (t->only == T_AT) {
            if (picture_px(k, d, 0, 0, &rgb, &w, &h)) mouse16_at(d, t->x, t->y, (int)w, (int)h);
        } else if (t->only == T_BTN) {
            mouse16_buttons(d, (unsigned)t->x);
        } else if (t->only == T_DOWN || t->only == T_UP) {
            dos16_key(d, t->code, t->only == T_DOWN);
        } else if (t->only == T_KEY) {
            if (t->shift) dos16_key(d, INPUT_KEY_LEFTSHIFT, 1);
            if (t->ctrl) dos16_key(d, INPUT_KEY_LEFTCTRL, 1);
            if (t->alt) dos16_key(d, INPUT_KEY_LEFTALT, 1);
            if (t->altgr) dos16_key(d, INPUT_KEY_RIGHTALT, 1);
            dos16_key(d, t->code, 1);
            k->up = t;
            k->up_ms = ms + 10;
        }
        k->at++;
        k->next_ms = ms + 30;
        return;
    }
}

int dos16_keys_stuck(const struct dos16_keys *k, char *out, size_t cap) {
    if (!k->until_open || k->at >= k->n) return 0;
    const struct typed *t = &k->step[k->at];
    snprintf(out, cap, "until %d,%d%s%06x never held", t->x, t->y, t->neg ? "!=" : "=", (unsigned)t->rgb);
    return 1;
}
