// input16.c -- the MAIN thread's half of input: a key or a press on a
// top-level window (the program's, or a dialog's) posted to the task as
// the Win16 message for the window it is meant for -- the child under
// the pointer, the window holding the capture, or the one with the focus.
//
// toywm hands over the TRANSLATED key, so the character is known here:
// WM_KEYDOWN and then WM_CHAR are posted together, and TranslateMessage
// (user16.c) has nothing left to do. A message carries the Shift, Ctrl and
// Alt it was made with, which GetKeyState answers while it is handled.
#include "w16_internal.h"

#include "keyboard.h"
#include "win_proto.h"   // WIN_CURSOR_*
#include "input_keys.h"
#include "rt/sys.h"
#include "base/ucharset.h"
#include "base/ugrow.h" // a typed codepoint, as the program's Windows-1252 byte
#include <stdio.h>
#include <string.h>
#include <time.h>

#define VK_BACK   0x08
#define VK_TAB    0x09
#define VK_RETURN 0x0D
#define VK_ESCAPE 0x1B
#define W16_KEY_ALT (-VK_MENU)  // Alt by itself, as route_key() takes it: no toywm key is negative
#define CS_DBLCLKS 0x0008
#define HTHSCROLL 6
#define HTVSCROLL 7

// A key's Windows virtual-key code (VK_*): letters and digits are their
// own, the rest by table. 0 for a key with none.
static const struct { int key, vk; } VK[] = {
    { '\n', VK_RETURN }, { '\r', VK_RETURN }, { '\b', VK_BACK }, { '\t', VK_TAB }, { 0x1B, VK_ESCAPE },
    { KEY_ARROW_LEFT, VK_LEFT }, { KEY_ARROW_UP, VK_UP }, { KEY_ARROW_RIGHT, VK_RIGHT }, { KEY_ARROW_DOWN, VK_DOWN },
    { KEY_PAGE_UP, VK_PRIOR }, { KEY_PAGE_DOWN, VK_NEXT }, { KEY_END, VK_END }, { KEY_HOME, VK_HOME },
    { KEY_DELETE, VK_DELETE }, { KEY_INSERT, VK_INSERT },
    { KEY_F1, 0x70 }, { KEY_F2, 0x71 }, { KEY_F3, 0x72 }, { KEY_F4, 0x73 }, { KEY_F5, 0x74 },
    { KEY_F6, 0x75 }, { KEY_F7, 0x76 }, { KEY_F8, 0x77 }, { KEY_F9, 0x78 }, { KEY_F10, 0x79 },
    { KEY_F11, 0x7A }, { KEY_F12, 0x7B },
};

int w16_vk_of(int key) {
    if (key >= 'a' && key <= 'z') return key - 32;
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == ' ') return key;
    for (unsigned i = 0; i < sizeof VK / sizeof VK[0]; i++)
        if (VK[i].key == key) return VK[i].vk;
    return 0;
}

int w16_key_of_vk(int vk) {
    if (vk >= 'A' && vk <= 'Z') return vk + 32;
    if ((vk >= '0' && vk <= '9') || vk == ' ') return vk;
    for (unsigned i = 0; i < sizeof VK / sizeof VK[0]; i++)
        if (VK[i].vk == vk) return VK[i].key;
    return 0;
}

// The window of `top` a key goes to: the focus, when it is in `top`.
static uint16_t key_target(struct w16 *w, struct w16_wnd *top) {
    pthread_mutex_lock(&w->lock);
    struct w16_wnd *f = w16_wnd_get(w, w->focus);
    uint16_t to = f && w16_wnd_top(w, f) == top ? f->hwnd : top->hwnd;
    pthread_mutex_unlock(&w->lock);
    return to;
}

// Shift and Ctrl as keys of their own: a WM_KEYDOWN when one is first seen
// held with a key, a WM_KEYUP when a key arrives without it -- the messages
// a real keyboard sends, which a program tracking the keys itself (Write's
// Ctrl+Home, Shift+arrows) reads instead of GetKeyState. toywm sends no event
// for a modifier alone, so a release is seen at the next key.
static void modifiers(struct w16 *w, uint16_t to, unsigned mods) {
    static unsigned held;
    static const struct { unsigned mod; uint16_t vk; } M[] = { { KEY_MOD_SHIFT, VK_SHIFT }, { KEY_MOD_CTRL, VK_CONTROL } };
    for (unsigned i = 0; i < 2; i++) {
        if ((mods & M[i].mod) && !(held & M[i].mod)) w16_post_msg_mods(w, to, WM_KEYDOWN, M[i].vk, 1, mods);
        if (!(mods & M[i].mod) && (held & M[i].mod)) w16_post_msg_mods(w, to, WM_KEYUP, M[i].vk, 0xC0000001u, mods);
    }
    held = mods & (KEY_MOD_SHIFT | KEY_MOD_CTRL);
}

// --- a held key's repeat, on Windows' timing -------------------------------------------------
//
// A Windows program's held key repeats at WIN.INI's KeyboardDelay and KeyboardSpeed
// (w16_key_repeat()), as 3.1's keyboard driver set the 8042's typematic -- not at SaunaOS's,
// which repeats only a PS/2 keyboard's keys at all. So w16 hears keys BY POSITION too
// (WIN_EV_KEY_PHYS: both edges, never a repeat), pairs a physical press with the key it typed,
// makes that key's repeats itself from the tick until the physical release, and drops SaunaOS's
// own. A key with no physical press -- the debug console's, a tap on the on-screen keyboard --
// is passed on once and never repeated, so a release that never comes holds nothing down.

#define PAIR_US 250000L
#define SB_LINEUP   0
#define SB_LINEDOWN 1
#define SB_ENDSCROLL 8                          // a physical press and its key arrive this close

static int g_phys[8];                            // the keys physically down: USB boot keyboards report six
static int g_nphys;
static struct { int code; long at; } g_lone_phys;        // a press its key has not come for yet
static struct { int key; unsigned mods; uint16_t dlg; long at; } g_lone_key;   // and the other way
static struct { int key, phys; unsigned mods; uint16_t dlg; long next; int on; } g_rep;

static long now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000L + ts.tv_nsec / 1000;
}

static int phys_down(int code) {
    for (int i = 0; i < g_nphys; i++)
        if (g_phys[i] == code) return 1;
    return 0;
}

static void repeat_from(int key, unsigned mods, uint16_t dlg, int phys, long pressed) {
    long delay, period;
    w16_key_repeat(&delay, &period);
    g_rep.key = key;
    g_rep.mods = mods;
    g_rep.dlg = dlg;
    g_rep.phys = phys;
    g_rep.next = pressed + delay;
    g_rep.on = 1;
}

int w16_key_press(int key, unsigned mods, uint16_t dlg) {
    if (g_rep.on && key == g_rep.key && phys_down(g_rep.phys)) return 0;   // SaunaOS's own repeat
    long t = now_us();
    g_rep.on = 0;                                // a new key stops the last one's repeat, as 3.1's
    if (g_lone_phys.code && t - g_lone_phys.at < PAIR_US) {
        repeat_from(key, mods, dlg, g_lone_phys.code, g_lone_phys.at);
        g_lone_phys.code = 0;
    } else {
        g_lone_key.key = key;
        g_lone_key.mods = mods;
        g_lone_key.dlg = dlg;
        g_lone_key.at = t;
    }
    return 1;
}

// Modifiers and locks type nothing of their own: never paired, never repeated.
static int is_modifier(int code) {
    switch (code) {
    case INPUT_KEY_LEFTCTRL: case INPUT_KEY_RIGHTCTRL: case INPUT_KEY_LEFTSHIFT: case INPUT_KEY_RIGHTSHIFT:
    case INPUT_KEY_LEFTALT: case INPUT_KEY_RIGHTALT: case INPUT_KEY_LEFTMETA: case INPUT_KEY_RIGHTMETA:
    case INPUT_KEY_CAPSLOCK: case INPUT_KEY_NUMLOCK: case INPUT_KEY_SCROLLLOCK:
        return 1;
    default:
        return 0;
    }
}

// Alt went down with nothing pressed since -- a key toywm takes for itself (Alt+F4, Alt+Tab) still
// arrives here by position, and so does a press.
static int g_alt_clean;

void w16_key_phys(int code, int down) {
    if (down && code != INPUT_KEY_LEFTALT) g_alt_clean = 0;
    if (is_modifier(code)) return;
    if (!down) {
        for (int i = 0; i < g_nphys; i++)
            if (g_phys[i] == code) g_phys[i--] = g_phys[--g_nphys];
        if (g_rep.phys == code) g_rep.on = 0;
        if (g_lone_phys.code == code) g_lone_phys.code = 0;
        return;
    }
    if (!phys_down(code) && g_nphys < (int)(sizeof g_phys / sizeof g_phys[0])) g_phys[g_nphys++] = code;
    long t = now_us();
    if (g_lone_key.at && t - g_lone_key.at < PAIR_US) {
        repeat_from(g_lone_key.key, g_lone_key.mods, g_lone_key.dlg, code, g_lone_key.at);
        g_lone_key.at = 0;
    } else {
        g_lone_phys.code = code;
        g_lone_phys.at = t;
    }
}

void w16_key_release_all(void) {
    g_nphys = 0;
    g_rep.on = 0;
    g_lone_phys.code = 0;
    g_lone_key.at = 0;
}

int w16_key_due(int *key, unsigned *mods, uint16_t *dlg) {
    if (!g_rep.on) return 0;
    long t = now_us(), delay, period;
    if (t < g_rep.next) return 0;
    w16_key_repeat(&delay, &period);
    int n = (int)((t - g_rep.next) / period) + 1;
    if (n > 4) n = 4;                            // a tick that came late does not flood the program
    g_rep.next = t + period - (t - g_rep.next) % period;
    *key = g_rep.key;
    *mods = g_rep.mods;
    *dlg = g_rep.dlg;
    return n;
}

// INPUT WHILE A JOURNAL PLAYS is held, not lost: a press, a release or a key waits here until the
// program takes its hook out, then goes to the queue as if it came then -- the Windows Tutorial's
// demonstration plays segment after segment with no gap, and peeks for the WM_LBUTTONUP of a click
// made meanwhile to leave it, as it does on 3.11 (and Esc, its way out, must reach it). A move is
// dropped: the pointer is the journal's. Main thread, under `lock`.
// Its window by HWND, looked up again when it goes: a dialog may be gone by then.
struct held { uint16_t top, msg, wp; int x, y, key, up; unsigned mods; };
static struct held *g_held;
static int g_nheld, g_held_cap;

// 1 when held; 0 when the journal ended meanwhile -- the hook is taken out before the release takes
// the lock -- and the caller routes it now.
static int hold(struct w16 *w, struct held h) {
    pthread_mutex_lock(&w->lock);
    int held = w16_hook(WH_JOURNALPLAYBACK) != 0;
    if (held && UGROW(g_held, g_held_cap, g_nheld + 1)) g_held[g_nheld++] = h;
    pthread_mutex_unlock(&w->lock);
    return held;
}

static void route_key(struct w16 *w, struct w16_wnd *top, int key, unsigned mods, int up);
static int route_mouse(struct w16 *w, struct w16_wnd *top, uint16_t msg, uint16_t wp, int x, int y);

void w16_journal_release(struct w16 *w) {
    pthread_mutex_lock(&w->lock);
    struct held *v = g_held;
    int n = g_nheld;
    g_held = 0;
    g_nheld = g_held_cap = 0;
    pthread_mutex_unlock(&w->lock);
    if (g_w16_trace && n) {
        fprintf(g_w16_trace, "  journal ends: %d presses and keys held meanwhile go to the queue\n", n);
        fflush(g_w16_trace);
    }
    for (int i = 0; i < n; i++) {
        pthread_mutex_lock(&w->lock);
        struct w16_wnd *top = w16_wnd_get(w, v[i].top);
        pthread_mutex_unlock(&w->lock);
        if (!top) continue;                      // its window closed while the journal played
        if (v[i].msg) route_mouse(w, top, v[i].msg, v[i].wp, v[i].x, v[i].y);
        else route_key(w, top, v[i].key, v[i].mods, v[i].up);
    }
    free(v);
}

int g_w16_input_off;

void w16_route_key(struct w16 *w, struct w16_wnd *top, int key, unsigned mods, int up) {
    if (g_w16_input_off && !up) return;
    if (w16_hook(WH_JOURNALPLAYBACK) &&          // the keyboard is the journal's while it plays
        hold(w, (struct held){ .top = top->hwnd, .key = key, .mods = mods, .up = up }))
        return;
    route_key(w, top, key, mods, up);
}

void w16_route_alt(struct w16 *w, struct w16_wnd *top, int down) {
    if (w16_bar_has(top->hwnd) && w16_bar_alt(w, down)) return;
    w16_route_key(w, top, W16_KEY_ALT, down ? KEY_MOD_ALT : 0, !down);
}

// 3.1'S SYSTEM KEYS: a key pressed with Alt held (and not Ctrl), F10, and Alt itself are
// WM_SYSKEYDOWN and WM_SYSKEYUP, the character WM_SYSCHAR -- which DefWindowProc turns into the
// menus (SC_KEYMENU), and a program may take first. lParam's context bit says Alt was down.
static void route_key(struct w16 *w, struct w16_wnd *top, int key, unsigned mods, int up) {
    uint16_t to = key_target(w, top);
    mods &= KEY_MOD_SHIFT | KEY_MOD_CTRL | KEY_MOD_ALT;
    if (key == W16_KEY_ALT) {
        // NOT ALONE: a key or press came with it that the program never heard (toywm's shortcut).
        // A held Alt's repeat says so to DefWindowProc, as the keyboard's own repeat would have.
        if (up && !g_alt_clean) w16_post_msg_mods(w, to, WM_SYSKEYDOWN, VK_MENU, KF_ALT | 0x40000001u, KEY_MOD_ALT);
        if (up) w16_post_msg_mods(w, to, WM_SYSKEYUP, VK_MENU, 0xC0000001u, mods);
        else w16_post_msg_mods(w, to, WM_SYSKEYDOWN, VK_MENU, KF_ALT | 1, mods);
        g_alt_clean = !up;
        return;
    }
    int vk = w16_vk_of(key);
    int sys = ((mods & KEY_MOD_ALT) && !(mods & KEY_MOD_CTRL)) || vk == VK_F10;
    uint32_t ctx = mods & KEY_MOD_ALT ? KF_ALT : 0;
    if (!up) modifiers(w, to, mods);
    if (up) {
        if (vk) w16_post_msg_mods(w, to, sys ? WM_SYSKEYUP : WM_KEYUP, (uint16_t)vk, 0xC0000001u | ctx, mods);
        return;
    }
    if (vk) w16_post_msg_mods(w, to, sys ? WM_SYSKEYDOWN : WM_KEYDOWN, (uint16_t)vk, 1 | ctx, mods);
    int ch = key == '\n' ? '\r' : key;
    // A TYPED KEY IS A CODEPOINT, and a Windows program reads its ANSI
    // code page, Windows-1252: a character with a byte there (the euro
    // sign, s-caron, OE) arrives as that byte, and one without (a-ogonek)
    // is not typed at all -- Windows' own answer for a character the
    // program's code page lacks. The KEY_* specials are above every byte
    // and are not characters.
    if (ch > 0xFF && IS_UNICODE_CHAR(ch)) ch = ucharset_cp1252_byte((unsigned)ch);
    // Ctrl and a letter is its control character, as Windows made it.
    if ((mods & KEY_MOD_CTRL) && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) ch &= 0x1F;
    if ((ch >= 0x20 && ch <= 0xFF && ch != 0x7F) || (ch > 0 && ch < 0x20))
        w16_post_msg_mods(w, to, sys ? WM_SYSCHAR : WM_CHAR, (uint16_t)ch, 1 | ctx, mods);
}

// The last press, for a double click: when, where and on what.
static struct { uint64_t tick; uint16_t hwnd; int x, y; } g_last;

// Where the pointer was last seen, for the wheel, which carries no position: the top-level window
// and the point in its client coordinates.
static struct { uint16_t top; int x, y; } g_ptr;

int w16_route_mouse(struct w16 *w, struct w16_wnd *top, uint16_t msg, uint16_t wp, int x, int y) {
    if (g_w16_input_off && msg != WM_LBUTTONUP && msg != WM_RBUTTONUP) return -1;
    if (w16_hook(WH_JOURNALPLAYBACK)) {          // the mouse is the journal's while it plays
        if (msg == WM_MOUSEMOVE ||
            hold(w, (struct held){ .top = top->hwnd, .msg = msg, .wp = wp, .x = x, .y = y }))
            return -1;
    }
    return route_mouse(w, top, msg, wp, x, y);
}

// THE PROGRAM'S WINDOW UNDER THE POINT, when it is not the one the event came to: toywm keeps a pressed
// button's events on the window it was pressed in, where 3.1 sent each to the window under the pointer
// unless the program had SetCapture -- a drag from a popup let go over the main window is the main
// window's WM_LBUTTONUP (the Windows Tutorial's sizing exercise draws its tip on it). A point inside
// the window it came to stays there; outside every window of the program, too. Under `lock`.
static struct w16_wnd *top_under(struct w16 *w, struct w16_wnd *top, int *x, int *y) {
    if (w->capture) return top;
    int dx, dy;
    w16_screen_offset(w, top, &dx, &dy);
    int sx = *x + dx, sy = *y + dy;
    struct w16_wnd *at = 0;
    if (top != &w->win || sx < 0 || sy < 0 || sx >= top->w || sy >= top->h) {
        if (top != &w->win && sx >= top->x && sy >= top->y && sx < top->x + top->w && sy < top->y + top->h)
            return top;
        for (int i = 0; i < w->nwnds; i++) {     // the popups, the last shown on top, as screen_copy() lays them
            struct w16_wnd *d = w->wnds[i];
            if (!d || !d->used || d->kind != W16_K_DIALOG || !d->visible || d->fullscreen || d == top) continue;
            if (sx >= d->x && sy >= d->y && sx < d->x + d->w && sy < d->y + d->h && (!at || d->order > at->order))
                at = d;
        }
        if (!at && top != &w->win && w->win.used && sx >= 0 && sy >= 0 && sx < w->win.w && sy < w->win.h)
            at = &w->win;
    }
    if (!at) return top;
    w16_screen_offset(w, at, &dx, &dy);
    *x = sx - dx;
    *y = sy - dy;
    return at;
}

static int route_mouse(struct w16 *w, struct w16_wnd *top, uint16_t msg, uint16_t wp, int x, int y) {
    if (msg != WM_MOUSEMOVE) g_alt_clean = 0;
    pthread_mutex_lock(&w->lock);
    top = top_under(w, top, &x, &y);
    g_ptr.top = top->hwnd;
    g_ptr.x = x;
    g_ptr.y = y;
    struct w16_wnd *cap = w16_wnd_get(w, w->capture), *to;
    int cx, cy, nc = 0, dbl = 0, held = cap && w16_wnd_top(w, cap) == top;
    if (held) {
        // Held by one window: the point in its client coordinates, wherever it is -- except a press
        // on that window's OWN scroll bar, which is its frame's, as anywhere else: an open drop-down
        // holds the capture, and its list must still scroll.
        int ox, oy, l, t, r, b;
        w16_wnd_origin(w, cap, &ox, &oy);
        w16_wnd_insets(cap, &l, &t, &r, &b);
        to = cap;
        cx = x - ox;
        cy = y - oy;
        int wx = cx + l, wy = cy + t;
        if (msg == WM_LBUTTONDOWN && (cx < 0 || cy < 0 || cx >= cap->cw || cy >= cap->ch) &&
            wx >= 0 && wy >= 0 && wx < cap->w && wy < cap->h && w16_sbar_hit(cap, wx, wy) >= 0) {
            nc = 1;
            cx = wx;
            cy = wy;
        }
    } else {
        to = w16_wnd_at(w, top, x, y, &cx, &cy, &nc);
    }
    uint16_t hwnd = to ? to->hwnd : 0;
    int bar = nc && to ? w16_sbar_hit(to, cx, cy) : -1;
    // A PRESS IN A CAPTIONED CHILD'S FRAME is its WM_NCLBUTTONDOWN with the part's hit code -- a second
    // press there in the double-click time its WM_NCLBUTTONDBLCLK -- for DefWindowProc to move, size,
    // minimize or maximize it, as 3.1's did; an icon is all caption.
    int ht = 0, ncdbl = 0;
    if (nc && bar < 0 && to && w16_child_framed(to) && msg == WM_LBUTTONDOWN) {
        unsigned edges = 0;
        // Two statements: an argument list's order is unspecified, and `edges` read before the hit test
        // set it made an edge a corner (Program Manager's group collapsed when sized by its foot).
        enum w16_hit hit = to->iconic ? HIT_CAPTION : w16_frame_hit(to, cx, cy, &edges);
        ht = to->iconic ? 2 : w16_hit_code(hit, edges);
        static struct { uint64_t tick; uint16_t hwnd; int ht; } last;
        uint64_t now = sys_ticks();
        ncdbl = last.hwnd == hwnd && last.ht == ht && now - last.tick <= w16_dclick_ticks();
        last.tick = ncdbl ? 0 : now;
        last.hwnd = hwnd;
        last.ht = ht;
    }
    if (msg == WM_LBUTTONDOWN && !nc && to) {
        uint64_t now = sys_ticks();
        int near = cx - g_last.x < 4 && g_last.x - cx < 4 && cy - g_last.y < 4 && g_last.y - cy < 4;
        int wants = to->cls >= 0 && to->cls < w->ncls && (w->cls[to->cls].style & CS_DBLCLKS);
        dbl = wants && g_last.hwnd == hwnd && near && now - g_last.tick <= w16_dclick_ticks();
        g_last.tick = dbl ? 0 : now;
        g_last.hwnd = hwnd;
        g_last.x = cx;
        g_last.y = cy;
    }
    int disabled = to && (to->style & WS_DISABLED);
    // A client area's shape is the program's (WM_SETCURSOR as it takes this message); a child's
    // frame is w16's, the arrow. Nothing under a capture, as in 3.1.
    int shape = to && nc && !held ? w16_cursor_shape(W16_CURSOR_BASE) : -1;
    if (shape >= 0) w->cursor_now = W16_CURSOR_BASE;
    pthread_mutex_unlock(&w->lock);
    if (!hwnd || disabled) return WIN_CURSOR_DEFAULT;
    if (nc && ht > 1) {                          // a captioned child's frame
        w16_post_msg(w, hwnd, ncdbl ? 0x00A3 : WM_NCLBUTTONDOWN, (uint16_t)ht,   // WM_NCLBUTTONDBLCLK
                     (uint32_t)(uint16_t)cy << 16 | (uint16_t)cx);
        return shape;
    }
    if (nc) {                                    // the frame of a child: its scroll bars
        if (msg == WM_LBUTTONDOWN && bar >= 0)
            w16_post_msg(w, hwnd, WM_NCLBUTTONDOWN, bar == SB_VERT ? HTVSCROLL : HTHSCROLL,
                         (uint32_t)(uint16_t)cy << 16 | (uint16_t)cx);
        if (msg == WM_LBUTTONUP) {               // a tracking loop may be about to wait for it (user16.c)
            int l, t, r, b;
            w16_wnd_insets(to, &l, &t, &r, &b);
            w16_post_msg(w, hwnd, 0x00A2, 0, (uint32_t)(uint16_t)(cy - t) << 16 | (uint16_t)(cx - l));   // WM_NCLBUTTONUP
        }
        return shape;
    }
    w16_post_msg(w, hwnd, dbl ? WM_LBUTTONDBLCLK : msg, wp, (uint32_t)(uint16_t)cy << 16 | (uint16_t)cx);
    return shape;
}

// THE WHEEL, which Windows 3.1 never had, as the drivers that brought it to 3.1's programs did:
// each notch three WM_VSCROLL lines (up for +) to the window under the pointer that has a
// vertical scroll bar, or its nearest parent that has -- a list, an open drop-down's list, a
// multiline edit, a document window. Messages 3.1 already had; a program that never asked for a
// wheel scrolls by one anyway.
void w16_route_wheel(struct w16 *w, struct w16_wnd *top, int notches) {
    if (!notches || g_w16_input_off || w16_hook(WH_JOURNALPLAYBACK)) return;
    pthread_mutex_lock(&w->lock);
    struct w16_wnd *at = 0;
    if (g_ptr.top == top->hwnd) {
        int cx, cy, nc;
        at = w16_wnd_at(w, top, g_ptr.x, g_ptr.y, &cx, &cy, &nc);
    }
    for (int depth = 0; at && depth < 32 && !(at->style & WS_VSCROLL); depth++)
        at = at->kind == W16_K_CHILD ? w16_wnd_get(w, at->parent) : 0;
    uint16_t hwnd = at && !(at->style & WS_DISABLED) ? at->hwnd : 0;
    pthread_mutex_unlock(&w->lock);
    if (!hwnd) return;
    uint16_t code = notches > 0 ? SB_LINEUP : SB_LINEDOWN;
    for (int i = 0; i < 3 * (notches > 0 ? notches : -notches); i++) w16_post_msg(w, hwnd, WM_VSCROLL, code, 0);
    w16_post_msg(w, hwnd, WM_VSCROLL, SB_ENDSCROLL, 0);
}

// --- WH_JOURNALPLAYBACK: input a program plays back (task thread) -----------------------
//
// While a program has the hook set, the mouse and keyboard are its: w16 asks the hook for the next
// event (HC_GETNEXT, an EVENTMSG -- message, paramL, paramH, time -- and how many milliseconds to wait
// before it), plays it as real input once that time has passed, and moves on (HC_SKIP) once the
// program has TAKEN what it played -- the next time its queue runs dry, as 3.1 skipped when the message
// was removed. A hook that unhooks itself and posts on its last HC_SKIP (the Windows Tutorial's demos)
// so has its last click arrive first; skipped at once, the post overtook it and the click landed on
// the next page. Real input waits meanwhile (w16_journal_release()). A mouse event's paramL and paramH are the point on the screen:
// the pointer goes there and the message to the window under it, by the path real presses take. The
// Windows Tutorial shows dragging so.
//
// PACED AS 3.11 PLAYED IT, not as fast as w16 can: the Tutorial's hook moves the pointer a step each
// time it is asked and asks for no wait, so its speed was the machine's. Measured on the 3.11
// reference VM: a step that only moves the pointer every ~6 ms, one where the program drew (the hand
// and the dragged icon) every 55-80 ms -- a PC timer tick or more. So an event plays no sooner than
// JP_STEP_MS after the last, or JP_DRAWN_MS when the screen was drawn on since.
#define HC_GETNEXT 1
#define HC_SKIP    2
#define JP_STEP_MS  6
#define JP_DRAWN_MS 55
static struct { int have, skip, alt, waited; uint16_t msg, l, h; uint64_t due, last; unsigned buttons, draws; } g_jp;

static uint32_t journal_call(struct w16 *w, uint32_t hook, uint16_t code, uint16_t at) {
    const uint16_t words[] = { code, 0, (uint16_t)(at ? w->sysdata : 0), at };
    return w16_call_far(w, (uint16_t)(hook >> 16), (uint16_t)hook, words, 4);
}

// HC_GETNEXT once: the event into g_jp, and the wait it asks for; -1 when the hook went or faulted.
static long journal_ask(struct w16 *w, uint32_t hook) {
    uint16_t at = w16_sys_push(w, 10);
    if (w->cpu.fault) return -1;
    memset(w->sysmem + at, 0, 10);
    uint32_t delay = journal_call(w, hook, HC_GETNEXT, at);
    const uint8_t *e = w->sysmem + at;
    g_jp.msg = (uint16_t)(e[0] | e[1] << 8);
    g_jp.l = (uint16_t)(e[2] | e[3] << 8);
    g_jp.h = (uint16_t)(e[4] | e[5] << 8);
    w16_sys_pop(w, at);
    if (w->cpu.fault || w16_hook(WH_JOURNALPLAYBACK) != hook) return -1;
    return delay > 60000 ? 60000 : (long)delay;
}

// A played key to the window with the focus -- in any of the program's top-level windows, as 3.1
// sent keys -- or the main window when none has it. The character with it, as w16 makes WM_CHAR.
static void post_played(struct w16 *w, int arg) {
    uint16_t msg = (uint16_t)(WM_KEYDOWN + (arg >> 8 & 7)), vk = arg & 0xFF;
    int up = msg == WM_KEYUP || msg == WM_SYSKEYUP, alt = arg >> 24 & 1;
    uint32_t lp = 1u | (uint32_t)(arg >> 16 & 0xFF) << 16 | (alt ? KF_ALT : 0) | (up ? 0xC0000000u : 0);
    pthread_mutex_lock(&w->lock);
    struct w16_wnd *f = w16_wnd_get(w, w->focus);
    uint16_t to = f ? f->hwnd : w->win.hwnd;
    pthread_mutex_unlock(&w->lock);
    unsigned mods = alt ? KEY_MOD_ALT : 0;
    w16_post_msg_mods(w, to, msg, vk, lp, mods);
    int ch = w16_key_of_vk(vk);                  // the character it types, or a KEY_* special above a byte
    ch = ch == '\n' ? '\r' : ch > 0 && ch < 0x100 ? ch : 0;
    if (!up && ch) w16_post_msg_mods(w, to, msg == WM_SYSKEYDOWN ? WM_SYSCHAR : WM_CHAR, (uint16_t)ch, lp, mods);
}

static void played_key(struct w16 *w, int arg) {
    int vk = arg & 0xFF, up = arg >> 8 & 1;
    if (vk == VK_MENU) {
        if (w16_bar_alt(w, !up)) return;
    } else if (w16_bar_active()) {
        int key = w16_key_of_vk(vk);
        if (up || (key && w16_bar_key(w, key))) return;   // a release is the menus' with its press
    }
    post_played(w, arg);                         // the menus closed meanwhile: the program's after all
}

void w16_played_key(struct w16 *w, int arg) {
    played_key(w, arg);
    pthread_mutex_lock(&w->lock);
    if (w->journal_keys > 0) w->journal_keys--;
    pthread_mutex_unlock(&w->lock);
}

static void journal_event(struct w16 *w) {
    uint16_t msg = g_jp.msg;
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  journal plays %04x %04x %04x\n", msg, g_jp.l, g_jp.h);
        fflush(g_w16_trace);
    }
    if (msg >= WM_MOUSEMOVE && msg <= 0x0209) {
        int dx, dy;
        w16_screen_offset(w, &w->win, &dx, &dy);
        int x = (int16_t)g_jp.l - dx, y = (int16_t)g_jp.h - dy;
        unsigned bit = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ? 1 : msg == WM_RBUTTONDOWN || msg == 0x0205 ? 2 : 0;
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) g_jp.buttons |= bit;
        if (msg == WM_LBUTTONUP || msg == 0x0205) g_jp.buttons &= ~bit;
        w->mouse_hwnd = w->win.hwnd;              // GetCursorPos answers it, as SetCursorPos's
        w->mouse_x = (int16_t)x;
        w->mouse_y = (int16_t)y;
        w16_post_pointer(w, (int16_t)g_jp.l, (int16_t)g_jp.h);
        uint16_t wp = (uint16_t)((g_jp.buttons & 1 ? MK_LBUTTON : 0) | (g_jp.buttons & 2 ? MK_RBUTTON : 0));
        route_mouse(w, &w->win, msg, wp, x, y);
    } else if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) {
        uint16_t vk = g_jp.l & 0xFF;
        int up = msg == WM_KEYUP || msg == WM_SYSKEYUP;
        if (vk == VK_MENU) g_jp.alt = !up;
        int arg = (g_jp.alt ? 1 << 24 : 0) | (g_jp.l >> 8 & 0xFF) << 16 | (msg - WM_KEYDOWN) << 8 | vk;
        pthread_mutex_lock(&w->lock);
        uint16_t menus = w->menu_keys;
        pthread_mutex_unlock(&w->lock);
        // THE MENUS TAKE A PLAYED KEY while they have the keyboard, as 3.1's menu loop read it from
        // the queue: the main thread runs w16's menus, so it goes there, behind the SC_KEYMENU ask.
        // Counted until the main thread has handled it, so the journal moves on only after: a key the
        // menus closed before is the program's after all, and the next played key, posted straight
        // to the program, would overtake it -- an Enter's release landing between Alt's press and
        // release cost SC_KEYMENU (3.1's one system queue kept them in order).
        if (menus) {
            pthread_mutex_lock(&w->lock);
            w->journal_keys++;
            pthread_mutex_unlock(&w->lock);
            if (w16_task_post_arg(w, W16_POST_KEY, arg)) return;
            pthread_mutex_lock(&w->lock);
            w->journal_keys--;
            pthread_mutex_unlock(&w->lock);
        }
        post_played(w, arg);
    }
}

int w16_journal_play(struct w16 *w, int *wait_ms) {
    uint32_t hook = w16_hook(WH_JOURNALPLAYBACK);
    *wait_ms = 0;
    if (!hook) { g_jp.have = 0; g_jp.skip = 0; g_jp.alt = 0; g_jp.buttons = 0; g_jp.last = 0; return 0; }
    pthread_mutex_lock(&w->lock);
    int out = w->journal_keys;                   // a played key the main thread has yet to pass on
    pthread_mutex_unlock(&w->lock);
    if (out) {
        *wait_ms = 1;
        return 0;
    }
    if (g_jp.skip) {                             // what the last event made has been taken: move on
        g_jp.skip = 0;
        journal_call(w, hook, HC_SKIP, 0);
        if (w->cpu.fault || w16_hook(WH_JOURNALPLAYBACK) != hook) return 1;   // it unhooked: its posts are next
    }
    if (!g_jp.have) {
        long delay = journal_ask(w, hook);
        if (delay < 0) return 0;                 // it unhooked itself
        g_jp.have = 1;
        g_jp.waited = delay > 0;
        g_jp.due = w16_now_ms() + (uint64_t)delay;
        uint64_t paced = g_jp.last + (w->screen_draws != g_jp.draws ? JP_DRAWN_MS : JP_STEP_MS);
        if (g_jp.last && paced > g_jp.due) g_jp.due = paced;
    }
    uint64_t now = w16_now_ms();
    if (now < g_jp.due) {
        *wait_ms = (int)(g_jp.due - now);
        return 0;
    }
    // 3.1'S MENU LOOP PEEKED, THEN TOOK: while the menus have the keyboard each event is asked for
    // twice -- PeekMessage(PM_NOREMOVE) and then its removal -- and the second answer is what plays;
    // after a wait the peek is asked again first. A hook that moves on at every HC_GETNEXT (the
    // Windows Tutorial's) counts on it: its menu lesson lands on Open... and posts the WM_USER that
    // turns its page only so. Read off that hook's code and both of 3.11's results; not yet counted on 3.11.
    pthread_mutex_lock(&w->lock);
    int menus = w->menu_keys != 0;
    pthread_mutex_unlock(&w->lock);
    if (menus) {
        long delay = g_jp.waited ? journal_ask(w, hook) : 0;   // the peek again, once its wait is over
        if (delay == 0) delay = journal_ask(w, hook);          // the removal's own ask
        if (delay < 0) { g_jp.have = 0; return 0; }
        if (delay > 0) {                         // it asks to wait again: peeked, not taken
            g_jp.waited = 1;
            g_jp.due = now + (uint64_t)delay;
            *wait_ms = (int)delay;
            return 0;
        }
    }
    g_jp.have = 0;
    g_jp.last = now;
    g_jp.draws = w->screen_draws;
    journal_event(w);
    g_jp.skip = 1;
    return 1;
}
