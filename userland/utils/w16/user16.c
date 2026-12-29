// user16.c -- USER's exports: window classes and atoms, making windows,
// the message loop, sending and dispatching, and painting. The window
// tree itself is wnd16.c's; w16's own classes are ctl16.c's, edit16.c's
// and scroll16.c's; dialogs are dialog16.c's.
//
// A WINDOW'S PROCEDURE IS THE PROGRAM'S OR w16's. A program's class has a
// far pointer the CPU calls; a built-in class (BUTTON, EDIT...) has a C
// function, called directly -- Wine's builtin classes. SendMessage and
// DispatchMessage reach either through w16_send(), so a program cannot
// tell a C control from its own.
//
// GetMessage's order is Windows': posted messages first, then WM_QUIT,
// then a synthesized WM_PAINT while a window has an invalid region -- a
// parent before its children, so a child paints over what its parent
// erased -- so a program that never validates is asked to paint forever,
// exactly as on Windows, and BeginPaint/EndPaint (or DefWindowProc) is
// what stops it.
//
// ONE MAIN WINDOW PER PROGRAM, `w->win`. A second top-level window is a
// POPUP, made on the dialogs' machinery (its own buffer and toywm window,
// dialog16.c's w16_popup_new) with its class's procedure; one covering
// the whole screen shows fullscreen (Paintbrush's View Picture).
#include "w16_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "keyboard.h"
#include "win_proto.h"   // WIN_CURSOR_*
#include "ui/ugfx.h"
#include "ui/uapp.h"     // uapp_kick(): the loop asks the idle check again
#include "base/urace.h"

// CW_USEDEFAULT's size on the 640x480 screen GetSystemMetrics reports, for a session's first window:
// 3.11 put it at 0,0, short of the right edge by a frame and of the foot by its row of icons.
// CS_BYTEALIGNCLIENT moves the left edge alone, so Notepad and Write are 4 narrower than Paintbrush,
// Terminal and SysEdit.
#define W16_DEFAULT_W   636
#define W16_DEFAULT_H   408
#define GWL_WNDPROC     (-4)
#define GWL_STYLE       (-16)
#define GWL_EXSTYLE     (-20)
#define GWW_HINSTANCE   (-6)
#define GWW_HWNDPARENT  (-8)
#define GWW_ID          (-12)
#define WA_INACTIVE     0
#define WA_ACTIVE       1
#define HTCLIENT        1
#define HTCAPTION       2
#define HTSYSMENU       3
#define HTHSCROLL       6
#define HTVSCROLL       7
#define WM_NCLBUTTONUP     0x00A2
#define WM_NCLBUTTONDBLCLK 0x00A3

// Windows' system colours, COLOR_* order: 3.1's defaults at VGA, as VGA.DRV's OEMBIN resource gives
// them -- COLOR_GRAYTEXT and the desktop the light grey -- then WIN.INI's [colors] over them, read
// at the first ask as Windows read them at start, and SetSysColors' for the run.
static uint32_t g_syscolors[] = {
    0xC0C0C0, 0xC0C0C0, 0x000080, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0x000000, 0x000000,
    0x000000, 0xFFFFFF, 0xC0C0C0, 0xC0C0C0, 0xFFFFFF, 0x000080, 0xFFFFFF, 0xC0C0C0,
    0x808080, 0xC0C0C0, 0x000000, 0x000000, 0xFFFFFF,
};
#define NSYSCOLORS (sizeof g_syscolors / sizeof g_syscolors[0])

// WIN.INI's [colors] names, COLOR_* order.
static const char *const SYSCOLOR_KEYS[NSYSCOLORS] = {
    "Scrollbar", "Background", "ActiveTitle", "InactiveTitle", "Menu", "Window", "WindowFrame",
    "MenuText", "WindowText", "TitleText", "ActiveBorder", "InactiveBorder", "AppWorkspace", "Hilight",
    "HilightText", "ButtonFace", "ButtonShadow", "GrayText", "ButtonText", "InactiveTitleText",
    "ButtonHilight",
};

static void syscolors_read(void) {
    static int done;
    if (done) return;
    done = 1;
    for (unsigned i = 0; i < NSYSCOLORS; i++) {
        char v[32];
        unsigned r, g, b;
        if (w16_ini_get("WIN.INI", "colors", SYSCOLOR_KEYS[i], v, sizeof v) && sscanf(v, "%u %u %u", &r, &g, &b) == 3 &&
            r < 256 && g < 256 && b < 256)
            g_syscolors[i] = r << 16 | g << 8 | b;
    }
}

// COLOR_* (0..20) -> a ugfx colour.
uint32_t w16_syscolor(unsigned index) {
    syscolors_read();
    uint32_t rgb = index < NSYSCOLORS ? g_syscolors[index] : 0xFFFFFF;
    return ugfx_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

// SetSysColors' work: COLOR_* `index` made `rgb` (0xRRGGBB) for the run.
void w16_syscolor_set(unsigned index, uint32_t rgb) {
    syscolors_read();
    if (index < NSYSCOLORS) g_syscolors[index] = rgb & 0xFFFFFF;
}

static int put_bytes(struct w16 *w, uint32_t far, const void *src, unsigned len) {
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, len, 1);
    if (!p) return -1;
    memcpy(p, src, len);
    return 0;
}

static int get_bytes(struct w16 *w, uint32_t far, void *dst, unsigned len) {
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, len, 0);
    if (!p) return -1;
    memcpy(dst, p, len);
    return 0;
}

// A string the program passes, however long, as an allocation; "" for NULL.
static char *dup_far(struct w16 *w, uint32_t far);
char *w16_far_strdup(struct w16 *w, uint32_t far) {
    return dup_far(w, far);
}

static char *dup_far(struct w16 *w, uint32_t far) {
    if (!(far >> 16)) return strdup("");
    size_t cap = 256;
    for (;;) {
        char *s = malloc(cap);
        if (!s) return 0;
        int n = cpu16_str(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, s, (unsigned)cap);
        if (n < 0) { free(s); return 0; }
        if ((size_t)n < cap - 1 || cap >= 65536) return s;
        free(s);
        cap *= 4;
    }
}

static void set_result(struct cpu16 *c, uint32_t v) {
    c->r[R_AX].w = (uint16_t)v;
    c->r[R_DX].w = (uint16_t)(v >> 16);
}

// --- atoms and classes ----------------------------------------------------------

static int same_name(const char *a, const char *b) {
    while (*a && *b && (*a | 0x20) == (*b | 0x20)) { a++; b++; }
    return !*a && !*b;
}

uint16_t w16_atom_add(struct w16 *w, const char *name) {
    for (int i = 0; i < w->natoms; i++)
        if (same_name(w->atoms[i], name)) return (uint16_t)(W16_ATOM_BASE + i);
    if (w->natoms >= 0x3FFF) return 0;
    char **g = realloc(w->atoms, sizeof *g * (size_t)(w->natoms + 1));
    if (!g) return 0;
    w->atoms = g;
    if (!(w->atoms[w->natoms] = strdup(name))) return 0;
    return (uint16_t)(W16_ATOM_BASE + w->natoms++);
}

// A class name: a string, or an atom in the offset with a null selector.
char *w16_class_name(struct w16 *w, uint32_t far) {
    if ((far >> 16) == 0) {
        unsigned atom = far & 0xFFFF;
        if (atom >= W16_ATOM_BASE && atom - W16_ATOM_BASE < (unsigned)w->natoms)
            return strdup(w->atoms[atom - W16_ATOM_BASE]);
        char s[16];
        snprintf(s, sizeof s, "#%u", atom);
        return strdup(s);
    }
    return dup_far(w, far);
}

// EnableHardwareInput(bEnable) -> BOOL
// Windows: Turns the mouse and keyboard on or off for the whole system; while off, their input is
// thrown away. Answers whether input was on before. A benchmark turns it off around its timings.
// w16: The same for this program's windows, but a key or button RELEASE still arrives, so nothing
// stays held down when input comes back.
static int api_EnableHardwareInput(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    int on = w16_arg16(a) != 0;
    w->cpu.r[R_AX].w = !g_w16_input_off;
    g_w16_input_off = !on;
    return 2;
}

// GetQueueStatus(fuFlags) -> DWORD
// Windows: What kinds of message wait in the queue -- QS_KEY, QS_MOUSEMOVE, QS_MOUSEBUTTON,
// QS_POSTMESSAGE, QS_TIMER, QS_PAINT -- in the high word, those of fuFlags new since the program
// last looked in the low.
// w16: What waits, in both words: every kind waiting is counted as new.
static int api_GetQueueStatus(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t want = w16_arg16(a), qs = 0;
    pthread_mutex_lock(&w->lock);
    for (unsigned i = w->qhead; i != w->qtail; i = (i + 1) % w->qcap) {
        uint16_t m = w->q[i].message;
        qs |= m >= 0x0100 && m <= 0x0108 ? 0x01 : m == 0x0200 ? 0x02 : m >= 0x0201 && m <= 0x0209 ? 0x04 : 0x08;
    }
    for (int i = 0; i < w->ntimers; i++)
        if (w->timer[i].used && w->timer[i].pending) qs |= 0x10;
    if (w16_wnd_next_paint(w)) qs |= 0x20;
    pthread_mutex_unlock(&w->lock);
    w->cpu.r[R_DX].w = qs;
    w->cpu.r[R_AX].w = qs & want;
    return 2;
}

// UnregisterClass(lpClassName, hInstance) -> BOOL
// Windows: Takes a class the program registered off the list, so no new window is made of it; FALSE
// for a class it did not register, or one a window still uses.
// w16: The same.
static int api_UnregisterClass(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char *name = w16_class_name(w, w16_arg32(a));
    w16_arg16(a);
    int k = name ? w16_class_find(w, name) : -1;
    free(name);
    w->cpu.r[R_AX].w = 0;
    if (k < 0 || w->cls[k].host) return 6;       // w16's own classes stay
    if (w->win.used && w->win.cls == k) return 6;
    for (int i = 0; i < w->nwnds; i++)
        if (w->wnds[i] && w->wnds[i]->used && w->wnds[i]->cls == k) return 6;
    w->cls[k].name[0] = 0;                       // its slot stays: windows keep classes by index
    w->cpu.r[R_AX].w = 1;
    return 6;
}

int w16_class_find(struct w16 *w, const char *name) {
    for (int i = 0; i < w->ncls; i++)
        if (same_name(w->cls[i].name, name)) return i;
    return -1;
}

static int class_add(struct w16 *w, const struct w16_class *k) {
    if (w->ncls == w->cls_cap) {
        int cap = w->cls_cap ? w->cls_cap * 2 : 16;
        pthread_mutex_lock(&w->lock);        // the main thread reads a class's style
        struct w16_class *g = realloc(w->cls, sizeof *g * (size_t)cap);
        if (g) { w->cls = g; w->cls_cap = cap; }
        pthread_mutex_unlock(&w->lock);
        if (!g) return -1;
    }
    w->cls[w->ncls] = *k;
    return w->ncls++;
}

int w16_class_add_host(struct w16 *w, const char *name, w16_wndproc host, uint16_t style,
                       uint16_t background) {
    struct w16_class k = { .name = strdup(name), .host = host, .style = style, .background = background,
                           .cursor = W16_CURSOR_BASE };   // IDC_ARROW
    if (!k.name || !(k.atom = w16_atom_add(w, name))) { free(k.name); return -1; }
    int i = class_add(w, &k);
    if (i < 0) free(k.name);
    return i;
}

static int register_class(struct w16 *w, struct w16_args *a) {
    uint32_t far = w16_arg32(a);
    uint8_t wc[26];
    if (get_bytes(w, far, wc, sizeof wc) < 0) return -1;
    struct w16_class k = { 0 };
    k.style = (uint16_t)(wc[0] | wc[1] << 8);
    k.proc_off = (uint16_t)(wc[2] | wc[3] << 8);
    k.proc_sel = (uint16_t)(wc[4] | wc[5] << 8);
    k.wnd_extra = (uint16_t)(wc[8] | wc[9] << 8);
    k.cursor = (uint16_t)(wc[14] | wc[15] << 8);
    k.icon = (uint16_t)(wc[12] | wc[13] << 8);
    k.cls_extra = (uint16_t)(wc[6] | wc[7] << 8);
    k.background = (uint16_t)(wc[16] | wc[17] << 8);
    uint32_t cname = (uint32_t)(wc[22] | wc[23] << 8) | (uint32_t)(wc[24] | wc[25] << 8) << 16;
    uint32_t mname = (uint32_t)(wc[18] | wc[19] << 8) | (uint32_t)(wc[20] | wc[21] << 8) << 16;
    if (mname >> 16) k.menu = dup_far(w, mname);
    else k.menu_id = (uint16_t)mname;
    k.name = w16_class_name(w, cname);
    w->cpu.r[R_AX].w = 0;
    if (!k.name) return -1;
    if (k.cls_extra && !(k.extra = calloc(k.cls_extra, 1))) { free(k.name); free(k.menu); return 4; }
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  RegisterClass %s style %04x cursor %04x\n", k.name, k.style, k.cursor);
        fflush(g_w16_trace);
    }
    if (w16_class_find(w, k.name) >= 0 || !(k.atom = w16_atom_add(w, k.name)) || class_add(w, &k) < 0) {
        free(k.name);
        free(k.menu);
        free(k.extra);
        return 4;
    }
    w->cpu.r[R_AX].w = k.atom;
    return 4;
}

// --- sending ----------------------------------------------------------------------

// WH_CALLWNDPROC's hook, told of a sent message before its window hears it:
// (HC_ACTION, sent by this task, a CWPSTRUCT -- lParam, wParam, message, hwnd).
static void call_wndproc_hook(struct w16 *w, uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp) {
    uint32_t hook = w16_hook(WH_CALLWNDPROC);
    if (!hook) return;
    uint16_t at = w16_sys_push(w, 10);
    if (w->cpu.fault) return;
    uint8_t cwp[10];
    memcpy(cwp, &lp, 4);
    memcpy(cwp + 4, &wp, 2);
    memcpy(cwp + 6, &msg, 2);
    memcpy(cwp + 8, &hwnd, 2);
    memcpy(w->sysmem + at, cwp, sizeof cwp);
    const uint16_t words[] = { 0, 1, w->sysdata, at };
    w16_call_far(w, (uint16_t)(hook >> 16), (uint16_t)hook, words, 4);
    w16_sys_pop(w, at);
}

uint32_t w16_send(struct w16 *w, uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp) {
    struct w16_wnd *x = w16_wnd_get(w, hwnd);
    if (!x || w->cpu.fault) return 0;
    call_wndproc_hook(w, hwnd, msg, wp, lp);
    // Read again: the hook may have subclassed it (MFC does, on its first message).
    if (!(x = w16_wnd_get(w, hwnd)) || w->cpu.fault) return 0;
    if (x->host) return x->host(w, x, msg, wp, lp);
    return w16_call_wndproc(w, x->proc_sel, x->proc_off, hwnd, msg, wp, lp);
}

void w16_notify(struct w16 *w, struct w16_wnd *x, uint16_t code) {
    if (x->kind == W16_K_CHILD)
        w16_send(w, x->parent, WM_COMMAND, x->id, (uint32_t)code << 16 | x->hwnd);
}

uint32_t w16_host_proc_far(struct w16 *w, int cls) {
    return (uint32_t)w16_thunk_sel(w, W16_HOST_MODULE) << 16 | (uint16_t)cls;
}

int w16_host_proc_call(struct w16 *w, unsigned cls, struct w16_args *a) {
    uint16_t hwnd = w16_arg16(a), msg = w16_arg16(a), wp = w16_arg16(a);
    uint32_t lp = w16_arg32(a);
    struct w16_wnd *x = w16_wnd_get(w, hwnd);
    uint32_t r = x && cls < (unsigned)w->ncls && w->cls[cls].host ? w->cls[cls].host(w, x, msg, wp, lp) : 0;
    set_result(&w->cpu, r);
    return w->cpu.fault ? -1 : 10;
}

// --- the main window ------------------------------------------------------------

static void fill_buffer(struct w16 *w, struct w16_wnd *win, uint32_t colour) {
    pthread_mutex_lock(&w->lock);
    if (win->fb)
        for (int i = 0; i < win->fbw * win->fbh; i++) win->fb[i] = colour;
    pthread_mutex_unlock(&w->lock);
}

int w16_create_main(struct w16 *w, int k, const char *title, uint32_t style, int cx, int cy, uint16_t menu,
                    uint16_t inst, uint32_t param, uint32_t far_title, uint32_t far_class) {
    struct cpu16 *c = &w->cpu;
    struct w16_wnd *win = &w->win;
    memset(win, 0, sizeof *win);
    win->used = 1;
    win->hwnd = W16_HWND;
    win->kind = W16_K_MAIN;
    win->cls = k;
    win->style = style;
    win->inst = inst;
    win->proc_sel = w->cls[k].proc_sel;
    win->proc_off = w->cls[k].proc_off;
    win->host = w->cls[k].host;
    win->sb[SB_HORZ] = win->sb[SB_VERT] = (struct w16_sbar){ 0, 100, 0 };
    win->text = strdup(title);
    win->extra = w->cls[k].wnd_extra ? calloc(1, w->cls[k].wnd_extra) : 0;
    win->w = cx == W16_CW_USEDEFAULT || cx <= 0 ? W16_DEFAULT_W : cx;
    if (cx == W16_CW_USEDEFAULT && (w->cls[k].style & CS_BYTEALIGNCLIENT)) win->w -= w16_byte_align(W16_FRAME);
    win->h = cx == W16_CW_USEDEFAULT || cy <= 0 ? W16_DEFAULT_H : cy;
    w16_frame_fit(win, &win->w, &win->h);
    if (w16_top_fit(win) < 0 || !win->text || (w->cls[k].wnd_extra && !win->extra)) {
        cpu16_set_fault(c, FAULT_API, "out of memory for a window");
        return -1;
    }
    fill_buffer(w, win, w16_brush_px(w, w->cls[k].background));

    pthread_mutex_lock(&w->lock);
    w->window_ready = 1;
    pthread_cond_broadcast(&w->cond);
    pthread_mutex_unlock(&w->lock);
    w16_task_post(w, W16_POST_TOP_OPEN);

    // WM_CREATE, with a CREATESTRUCT the program may read.
    uint16_t at = w16_sys_push(w, 34);
    uint8_t cs[34] = { 0 };
    uint16_t v16[] = { inst, menu, 0, (uint16_t)win->h, (uint16_t)win->w, 0, 0 };
    memcpy(cs, &param, 4);
    memcpy(cs + 4, v16, sizeof v16);
    memcpy(cs + 18, &style, 4);
    memcpy(cs + 22, &far_title, 4);
    memcpy(cs + 26, &far_class, 4);
    put_bytes(w, (uint32_t)w->sysdata << 16 | at, cs, sizeof cs);
    uint32_t lp = (uint32_t)w->sysdata << 16 | at;
    // Its menu bar: the one named, else its class's, as Windows gave one
    // (Notepad names its own in its class).
    uint16_t hm = menu ? menu : w->cls[k].menu || w->cls[k].menu_id
                                ? w16_load_menu(w, w->cls[k].menu, w->cls[k].menu_id) : 0;
    if (hm) w16_set_menu_ex(w, win, hm, 0);
    // Windows' order before WM_CREATE: WM_GETMINMAXINFO, WM_NCCREATE (0
    // refuses the window), WM_NCCALCSIZE. MFC's hook attaches its C++ object
    // on the first of them, so none may be left out.
    uint16_t mm = w16_sys_push(w, 20);
    if (c->fault) return -1;
    int16_t mmi[10] = { 0, 0, 640 + 2 * W16_FRAME, 480 + 2 * W16_FRAME, -W16_FRAME, -W16_FRAME,
                        120, 2 * W16_FRAME + W16_CAPTION + 1, 640 + 2 * W16_FRAME, 480 + 2 * W16_FRAME };
    memcpy(w->sysmem + mm, mmi, sizeof mmi);
    w16_send(w, win->hwnd, 0x0024, 0, (uint32_t)w->sysdata << 16 | mm);      // WM_GETMINMAXINFO
    w16_sys_pop(w, mm);
    uint32_t r = c->fault ? 0 : w16_send(w, win->hwnd, WM_NCCREATE, 0, lp);
    if (r) {
        uint16_t rc = w16_sys_push(w, 8);
        int16_t wr[4] = { 0, 0, (int16_t)win->w, (int16_t)win->h };
        if (!c->fault) {
            memcpy(w->sysmem + rc, wr, sizeof wr);
            w16_send(w, win->hwnd, WM_NCCALCSIZE, 0, (uint32_t)w->sysdata << 16 | rc);
            w16_sys_pop(w, rc);
        }
        r = c->fault ? 0xFFFFFFFFu : w16_send(w, win->hwnd, WM_CREATE, 0, lp);
    } else {
        r = 0xFFFFFFFFu;
    }
    w16_sys_pop(w, at);
    if (c->fault) return -1;
    if (r == 0xFFFFFFFFu) {
        win->used = 0;
        return 0;
    }
    // An OVERLAPPED window hears its first WM_SIZE and WM_MOVE when first
    // shown, not here (Wine's WIN_NEED_SIZE): Solitaire builds its piles
    // between CreateWindow and ShowWindow, and its WM_SIZE walks them.
    if (style & (WS_CHILD | WS_POPUP)) w16_send(w, win->hwnd, WM_SIZE, 0, (uint32_t)win->ch << 16 | (uint16_t)win->cw);
    else win->need_size = 1;
    return win->hwnd;
}

// The size messages a window was owed until it was shown.
static void sized_on_show(struct w16 *w, struct w16_wnd *x) {
    if (!x->need_size) return;
    x->need_size = 0;
    w16_send(w, x->hwnd, WM_SIZE, x->maximized ? SIZE_MAXIMIZED : SIZE_RESTORED,
             (uint32_t)(uint16_t)x->ch << 16 | (uint16_t)x->cw);
    w16_send(w, x->hwnd, WM_MOVE, 0, 0);
}

// A popup shown: visible, painted, and its toywm window asked for the first time.
static void popup_show(struct w16 *w, struct w16_wnd *x) {
    uint16_t h0 = x->hwnd;
    pthread_mutex_lock(&w->lock);
    int shown = !x->visible;
    if (shown) w16_wnd_to_top(x);                // shown, it is on top and active at once
    x->visible = 1;
    x->style |= WS_VISIBLE;
    int first = !x->opened;
    x->opened = 1;
    pthread_mutex_unlock(&w->lock);
    if (first) w16_task_post_arg(w, W16_POST_DLG_OPEN, x->hwnd);
    if (shown) w16_activate(w, x, 0);
    if ((x = w16_wnd_get(w, h0)) != 0) w16_invalidate(w, x, 1);
}

static int create_window(struct w16 *w, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    uint32_t cname = w16_arg32(a), title = w16_arg32(a), style = w16_arg32(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    int16_t cx = (int16_t)w16_arg16(a), cy = (int16_t)w16_arg16(a);
    uint16_t parent = w16_arg16(a), menu = w16_arg16(a), inst = w16_arg16(a);
    uint32_t param = w16_arg32(a);
    char *name = w16_class_name(w, cname), *text = (title >> 16) ? dup_far(w, title) : strdup("");
    int k = name ? w16_class_find(w, name) : -1;
    free(name);
    c->r[R_AX].w = 0;
    if (!text) return -1;
    if (k < 0) { free(text); return 30; }
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  CreateWindow %s style %08x at %d,%d size %d,%d parent %04x id %04x\n",
                w->cls[k].name, style, x, y, cx, cy, parent, menu);
        fflush(g_w16_trace);
    }
    if ((style & WS_CHILD) && parent) {
        struct w16_wnd *ch = w16_wnd_create(w, k, text, style, x, y, cx, cy, parent, menu, inst, param);
        free(text);
        c->r[R_AX].w = ch ? ch->hwnd : 0;
        return c->fault ? -1 : 30;
    }
    if (w->win.used && !(style & WS_CHILD)) {    // a second top-level window: a popup of its own
        // Its menu bar, as the main window's: the one named, else its class's (the Windows Tutorial's
        // Program Manager is given File, Options, Window and Help through GetMenu so).
        uint16_t hm = menu ? menu : w->cls[k].menu || w->cls[k].menu_id
                                    ? w16_load_menu(w, w->cls[k].menu, w->cls[k].menu_id) : 0;
        struct w16_wnd *p = w16_popup_new(w, k, text, style, x, y, cx, cy, parent, inst, param, hm);
        free(text);
        if (p && (style & WS_VISIBLE)) popup_show(w, p);
        c->r[R_AX].w = p ? p->hwnd : 0;
        return c->fault ? -1 : 30;
    }
    if (w->win.used) {
        free(text);
        cpu16_set_fault(c, FAULT_API, "a child window with no parent is not supported");
        return -1;
    }
    int h = w16_create_main(w, k, text, style, cx, cy, menu, inst, param, title, cname);
    free(text);
    if (h < 0) return -1;
    c->r[R_AX].w = (uint16_t)h;
    return 30;
}

// --- painting ---------------------------------------------------------------------

// The caption button held down in a child's frame (DefWindowProc's tracking of HTREDUCE, HTZOOM).
static uint16_t g_nc_hwnd;
static int g_nc_hit;

// A CHILD WITH A CAPTION'S FRAME, as the main window's is drawn (frame16.c) -- active as WM_NCACTIVATE
// last said -- laid round its client in its top-level's buffer; minimized, its icon and title in its
// place. Under `lock` (w16_wnd_paint_nc()'s), the surface clipped to where it shows.
static void child_frame(const struct w16_wnd *x, struct ugfx_surface *s, int ox, int oy) {
    if (x->w <= 0 || x->h <= 0) return;
    uint32_t *px = malloc((size_t)x->w * x->h * 4);
    if (!px) return;
    struct ugfx_surface t = ugfx_surface_for_pixels(px, x->w, x->h);
    ugfx_fill_rect(&t, 0, 0, x->w, x->h, w16_rgb(0xFFFFFF));
    int f = w16_border_of(x->style), top = f + W16_CAPTION;
    if (x->iconic) {
        pthread_mutex_lock(&g_w16_text_lock);
        const struct ugfx_font *was = ugfx_set_font(w16_system_font());
        w16_paint_iconic(x, &t);
        ugfx_set_font(was);
        pthread_mutex_unlock(&g_w16_text_lock);
        f = top = 0;
    } else {
        w16_frame_draw(&t, x, x->active, g_nc_hwnd == x->hwnd ? g_nc_hit : 0);
    }
    for (int j = 0; j < x->h; j++)
        for (int i = 0; i < x->w; i++) {
            if (!x->iconic && i >= f && i < x->w - f && j >= top && j < x->h - f) {   // the client: its own
                i = x->w - f - 1;
                continue;
            }
            int dx = ox + i, dy = oy + j;
            if (s->clip_active && (dx < s->clip_x0 || dy < s->clip_y0 || dx >= s->clip_x1 || dy >= s->clip_y1)) continue;
            if (dx >= 0 && dy >= 0 && dx < s->w && dy < s->h) s->pixels[(size_t)dy * s->w + dx] = px[(size_t)j * x->w + i];
        }
    free(px);
}

void w16_paint_begin(struct w16 *w, struct w16_wnd *x) {
    struct ugfx_surface s;
    int ox, oy;
    if ((x->kind == W16_K_CHILD || (x->style & (WS_VSCROLL | WS_HSCROLL))) && w16_wnd_paint_nc(w, x, &s, &ox, &oy)) {
        if (w16_child_framed(x))
            child_frame(x, &s, ox, oy);
        else if (x->kind == W16_K_CHILD && (x->style & (WS_BORDER | WS_DLGFRAME)))
            ugfx_draw_rect(&s, ox, oy, x->w, x->h, w16_rgb(0x000000));
        w16_sbar_draw(w, x, &s, ox, oy);
        w16_wnd_paint_done(w);
    }
    pthread_mutex_lock(&w->lock);
    x->inval = x->erase = 0;
    x->upd_all = 0;
    urgn_free(&x->upd);
    pthread_mutex_unlock(&w->lock);
}

// A parent that does not clip its children erases over them, and Windows invalidates what it erased
// over: each child draws itself, its frame and scroll bars too, once the parent is done. box is the
// erase's (left, top, right, bottom) in the parent's client area.
static void erase_owes_children(struct w16 *w, struct w16_wnd *x, const int16_t *box) {
    if (x->style & WS_CLIPCHILDREN) return;
    int n;
    struct w16_wnd **v = w16_wnd_children(w, x->hwnd, &n);
    for (int i = 0; v && i < n; i++)
        if (w16_wnd_shown(w, v[i]) && v[i]->x < box[2] && v[i]->x + v[i]->w > box[0] &&
            v[i]->y < box[3] && v[i]->y + v[i]->h > box[1])
            w16_invalidate(w, v[i], 1);
    free(v);
}

// The update region's erase, as BeginPaint and an activation both run it: the window's DC taken and
// clipped to the region, WM_ERASEBKGND through it when `erase`, the children it reaches owed a paint,
// and what was drawn on the screen over the erased part cleared -- not when the program swallows the
// erase (the Tutorial's Write keeps the tip it drew so). `paint` is BeginPaint's: the region handed
// over (w16_paint_begin) before the DC is taken. box gets rcPaint, *erased whether the program erased;
// returns the DC.
static uint16_t erase_region(struct w16 *w, struct w16_wnd *x, int paint, int erase, int16_t *box, int *erased) {
    uint16_t hwnd = x->hwnd;
    struct urgn rgn, upd;                        // the region kept: the DC takes `rgn`
    urgn_init(&rgn);
    urgn_init(&upd);
    int all = w16_update_region(w, x, &rgn);
    box[0] = 0; box[1] = 0; box[2] = (int16_t)x->cw; box[3] = (int16_t)x->ch;
    if (!all) {
        struct urect b;
        urgn_bbox(&rgn, &b);
        box[0] = (int16_t)b.x; box[1] = (int16_t)b.y;
        box[2] = (int16_t)(b.x + b.w); box[3] = (int16_t)(b.y + b.h);
    }
    if (paint) w16_paint_begin(w, x);
    if (erase) erase_owes_children(w, x, box);
    int kept = all || urgn_copy(&upd, &rgn) == 0;
    uint16_t hdc = w16_gdi_take_dc(w, hwnd);
    if (!all) w16_gdi_paint_rgn(w, hdc, &rgn);
    urgn_free(&rgn);
    *erased = erase && w16_send(w, hwnd, WM_ERASEBKGND, hdc, 0) != 0;
    pthread_mutex_lock(&w->lock);
    if (*erased && kept && (x = w16_wnd_get(w, hwnd)) != 0) w16_over_clear(w, x, all ? 0 : &upd);
    pthread_mutex_unlock(&w->lock);
    urgn_free(&upd);
    w16_gdi_reset_dc(w, hdc);                    // WM_ERASEBKGND may have changed its state
    return hdc;
}

// THE BACKGROUND OWED IS ERASED INSIDE AN ACTIVATION THAT RAISES A WINDOW, the paint left owed, as
// 3.1's synchronous paint after SetWindowPos sent WM_ERASEBKGND: on 3.11 every window owing an erase --
// the owner, the one raised and the one it went over -- reads erased straight after such a SetFocus,
// and is drawn back only at its WM_PAINT, while an activation that raises nothing erases nothing
// (syscolor.exe). The Windows Tutorial raises Write over Program Manager and photographs Program
// Manager blank so on Windows Basics' page 43. A window whose WM_ERASEBKGND answers 0 is asked again
// at BeginPaint.
void w16_erase_owed(struct w16 *w) {
    int n = 0;
    pthread_mutex_lock(&w->lock);
    uint16_t *h = malloc(((size_t)w->nwnds + 1) * sizeof *h);
    if (h && w->win.used) h[n++] = w->win.hwnd;
    for (int i = 0; h && i < w->nwnds; i++)
        if (w->wnds[i] && w->wnds[i]->used) h[n++] = w->wnds[i]->hwnd;
    pthread_mutex_unlock(&w->lock);
    for (int i = 0; i < n && !w->cpu.fault; i++) {
        struct w16_wnd *x = w16_wnd_get(w, h[i]);
        pthread_mutex_lock(&w->lock);
        int owed = x && !x->destroyed && x->inval && x->erase;
        pthread_mutex_unlock(&w->lock);
        if (!owed || !w16_wnd_shown(w, x)) continue;
        int16_t box[4];
        int erased;
        w16_gdi_give_dc(w, erase_region(w, x, 0, 1, box, &erased));
        pthread_mutex_lock(&w->lock);
        if (erased && (x = w16_wnd_get(w, h[i])) != 0) x->erase = 0;   // BeginPaint's fErase: done
        pthread_mutex_unlock(&w->lock);
    }
    free(h);
}

// BeginPaint: the update region becomes the paint DC's clip -- the erase and all the program draws
// stay inside it -- and its box is rcPaint, as Windows did. A program that validates part of what it
// invalidated (the Windows Tutorial keeps a picture it just drew) relies on both.
static void begin_paint(struct w16 *w, struct w16_wnd *x, uint32_t lpps) {
    int erase = x->erase, erased;
    int16_t box[4];
    uint16_t hdc = erase_region(w, x, 1, erase, box, &erased);
    uint8_t ps[32] = { 0 };
    uint16_t v[6] = { hdc, (uint16_t)(erase && !erased), (uint16_t)box[0], (uint16_t)box[1], (uint16_t)box[2],
                      (uint16_t)box[3] };
    memcpy(ps, v, sizeof v);
    put_bytes(w, lpps, ps, sizeof ps);
}

// Every WM_PAINT owed, sent now, and the result shown: what a loop that
// reads only some messages (a scroll bar being tracked) calls so the
// window keeps up with it.
void w16_paint_now(struct w16 *w) {
    uint16_t last = 0;
    for (int guard = 0; guard < 1024 && !w->cpu.fault; guard++) {
        pthread_mutex_lock(&w->lock);
        struct w16_wnd *p = w16_wnd_next_paint(w);
        uint16_t h = p ? p->hwnd : 0;
        pthread_mutex_unlock(&w->lock);
        if (!h || h == last) break;              // one that never validates is asked once
        w16_send(w, h, WM_PAINT, 0, 0);
        last = h;
    }
    w16_gdi_flush(w);
}

// --- the queue ----------------------------------------------------------------------

// A Get/PeekMessage filter: a window (0 any; a window's children count as
// it) and a message range (0, 0 all). A program's modal loop --
// Minesweeper tracking a press on its face -- asks for the mouse messages
// alone, and the rest must wait for it.
struct msg_filter {
    uint16_t hwnd, min, max;
    uint16_t also;                  // one more message past the range, 0 none
    uint16_t min2, max2;            // a second range, 0 0 none
};

static int wanted(struct w16 *w, const struct msg_filter *f, uint16_t hwnd, uint16_t msg) {
    if (f->hwnd && hwnd && hwnd != f->hwnd && !w16_wnd_is_child(w, f->hwnd, hwnd)) return 0;
    return (!f->min && !f->max) || (msg >= f->min && msg <= f->max) || (f->also && msg == f->also) ||
           (f->max2 && msg >= f->min2 && msg <= f->max2);
}

static void take(struct w16 *w, unsigned i) {
    // Out of the middle of the ring: the ones after it close up.
    for (unsigned j = i; (j + 1) % w->qcap != w->qtail; j = (j + 1) % w->qcap)
        w->q[j] = w->q[(j + 1) % w->qcap];
    w->qtail = (w->qtail + w->qcap - 1) % w->qcap;
}

// A timer is its window and its id: several windows' timers may all be id 0.
static void clear_timer_pending(struct w16 *w, uint16_t hwnd, uint16_t id) {
    for (int i = 0; i < w->ntimers; i++) {
        struct w16_timer *t = &w->timer[i];
        if (t->used && t->id == id && (t->hwnd ? t->hwnd : w->win.hwnd) == hwnd) t->pending = 0;
    }
}

// THE CHARACTER A KEY MADE, once TranslateAccelerator has taken the key: w16 posts WM_CHAR or
// WM_SYSCHAR with the key (TranslateMessage does nothing), and 3.1 never made one for a key a
// program's accelerator took -- its loop skipped TranslateMessage. The next key or mouse message for
// hwnd in the queue, when it is that character. Under `lock`.
void w16_queue_drop_char(struct w16 *w, uint16_t hwnd) {
    for (unsigned i = w->qhead; i != w->qtail; i = (i + 1) % w->qcap) {
        uint16_t m = w->q[i].message;
        if (w->q[i].hwnd != hwnd || !((m >= WM_KEYDOWN && m <= 0x0108) || (m >= WM_MOUSEMOVE && m <= 0x0209))) continue;
        if (m == WM_CHAR || m == WM_SYSCHAR) take(w, i);
        return;
    }
}

// KillTimer's: a WM_TIMER already queued for the timer goes with it. 3.1 made WM_TIMER only when
// the queue was empty, so none arrived after KillTimer -- a program that counts its ticks counts
// one too many otherwise (the Windows Tutorial skipped a step). Under `lock`.
void w16_queue_drop_timer(struct w16 *w, uint16_t hwnd, uint16_t id) {
    if (!hwnd) hwnd = w->win.hwnd;               // where w16_timers_fire() posted it
    for (unsigned i = w->qhead; i != w->qtail;)
        if (w->q[i].message == WM_TIMER && w->q[i].hwnd == hwnd && w->q[i].wparam == id) take(w, i);
        else i = (i + 1) % w->qcap;
}

// w16's own requests, never a program's: handled between messages.
static void internal(struct w16 *w, const struct w16_msg *m) {
    if (m->message == W16_WM_MENUOPEN) {
        w16_menu_opening(w, m->hwnd, m->wparam, (int)m->lparam);
        return;
    }
    if (m->message == W16_WM_ACTIVATE && !w16_activate_reported(w, m->hwnd, m->wparam != 0)) return;
    if (m->message == W16_WM_ACTIVATE && w16_wnd_get(w, m->hwnd)) {
        // WM_NCACTIVATE first, as 3.1 sent it: an MDI frame's passes it on to its active child.
        w16_send(w, m->hwnd, WM_NCACTIVATE, m->wparam != 0, 0);
        if (w16_wnd_get(w, m->hwnd)) w16_send(w, m->hwnd, WM_ACTIVATE, m->wparam ? WA_ACTIVE : WA_INACTIVE, 0);
    }
    if (m->message == W16_WM_SIZED) {           // a framed popup's toywm window resized by the person
        struct w16_wnd *s = w16_wnd_get(w, m->hwnd);
        if (s) w16_dlg_resize(w, s, s->x, s->y, (int)(m->lparam & 0xFFFF), (int)(m->lparam >> 16));
        return;
    }
    struct w16_wnd *x = m->message == W16_WM_MOVED ? w16_wnd_get(w, m->hwnd) : 0;
    if (x) {                                     // WM_MOVE: its client area's corner on the screen
        int cx, cy;
        w16_screen_offset(w, x, &cx, &cy);
        w16_send(w, m->hwnd, WM_MOVE, 0, (uint32_t)(uint16_t)cy << 16 | (uint16_t)cx);
    }
}

// A short sleep with the lock let go, the caller looking again after it:
// SaunaOS's condition variable has no timed wait, and a tracking loop's
// repeat needs only a few milliseconds' accuracy.
static void timed_wait(struct w16 *w) {
    pthread_mutex_unlock(&w->lock);
    struct timespec ts = { 0, 2000000 };
    nanosleep(&ts, 0);
    pthread_mutex_lock(&w->lock);
}

// INPUT COMES AFTER WHAT WAS POSTED, as 3.1 kept it: the mouse and keyboard in the system queue, a
// PostMessage in the program's, and GetMessage emptied the program's first. A message posted after a
// click is still taken before it -- the Windows Tutorial posts itself one when a demonstration ends,
// and then peeks for the WM_LBUTTONUP of a click made meanwhile. A WM_TIMER keeps its place among
// the input, where w16 has always had it.
static int late_kind(uint16_t msg) {
    return (msg >= WM_KEYDOWN && msg <= 0x0108) || (msg >= WM_MOUSEMOVE && msg <= 0x0209) ||
           (msg >= 0x00A0 && msg <= 0x00A9) || msg == WM_TIMER;
}

// The next message the filter takes, Windows' order: posted ones, then input
// (late_kind), then WM_QUIT, then a WM_PAINT while a window is invalid. `remove` 0 leaves
// it queued (PM_NOREMOVE); `wait_ms` as w16_get_msg(). Before waiting,
// what the program drew is shown.
static int next_message(struct w16 *w, const struct msg_filter *f, int remove, int wait_ms,
                        struct w16_msg *m) {
    uint64_t deadline = wait_ms > 0 ? w16_now_ms() + (uint64_t)wait_ms : 0;
    w->asked_ms = w16_now_ms();
    pthread_mutex_lock(&w->lock);
    for (;;) {
        int found = 0, again = 0;
        for (int pass = 0; pass < 2 && !found && !again; pass++) {
            for (unsigned i = w->qhead; i != w->qtail; i = (i + 1) % w->qcap) {
                if (pass == 0 && late_kind(w->q[i].message)) continue;
                if (w->q[i].message == W16_WM_MENUOPEN || w->q[i].message == W16_WM_ACTIVATE ||
                    w->q[i].message == W16_WM_MOVED || w->q[i].message == W16_WM_SIZED) {
                    struct w16_msg req = w->q[i];
                    take(w, i);
                    pthread_mutex_unlock(&w->lock);
                    internal(w, &req);
                    pthread_mutex_lock(&w->lock);
                    again = 1;
                    break;
                }
                if (!wanted(w, f, w->q[i].hwnd, w->q[i].message)) continue;
                *m = w->q[i];
                if (remove) {
                    take(w, i);
                    if (m->message == WM_TIMER) clear_timer_pending(w, m->hwnd, m->wparam);
                }
                found = 1;
                break;
            }
        }
        if (again) continue;
        // A program that never runs out of messages still shows what it
        // drew, a frame at most every 30 ms -- between messages, and never
        // while a window is owed a paint (its children would be missing).
        if (found && w->fb_dirty && !w16_wnd_next_paint(w) && w16_now_ms() - w->committed_ms >= 30) {
            pthread_mutex_unlock(&w->lock);
            w16_gdi_flush(w);
            pthread_mutex_lock(&w->lock);
        }
        if (found) break;
        if (w->quit_posted && wanted(w, f, 0, WM_QUIT)) {
            *m = (struct w16_msg){ 0, WM_QUIT, w->quit_code, 0, 0 };
            break;
        }
        struct w16_wnd *p = w16_wnd_next_paint(w);
        if (p && wanted(w, f, p->hwnd, WM_PAINT)) {
            *m = (struct w16_msg){ p->hwnd, WM_PAINT, 0, 0, 0 };
            break;
        }
        if (w->fb_dirty) {
            pthread_mutex_unlock(&w->lock);
            w16_gdi_flush(w);
            pthread_mutex_lock(&w->lock);
            continue;
        }
        if (w16_wave_due()) {                    // buffers played: told before waiting on
            pthread_mutex_unlock(&w->lock);
            w16_wave_service(w);
            pthread_mutex_lock(&w->lock);
            continue;
        }
        if (w16_mci_due()) {                     // a video's next picture, before waiting on
            pthread_mutex_unlock(&w->lock);
            w16_mci_service(w);
            pthread_mutex_lock(&w->lock);
            continue;
        }
        int jwait = 0;                           // a journal playing: its next event, when due
        if (w16_hook(WH_JOURNALPLAYBACK) && !w->cpu.fault) {
            pthread_mutex_unlock(&w->lock);
            int played = w16_journal_play(w, &jwait);
            pthread_mutex_lock(&w->lock);
            if (played) continue;
        }
        if (wait_ms == 0 || w->cpu.fault) {
            // An empty PeekMessage is caught up too: a program that polls
            // instead of waiting must not read as busy for ever.
            if (wait_ms == 0 && !w->waiting) {
                w->waiting = 1;
                if (w->app) uapp_kick(w->app);
            }
            pthread_mutex_unlock(&w->lock);
            return 0;
        }
        if (jwait > 0 && (wait_ms < 0 || w16_now_ms() < deadline)) {
            // Until the event is due, in slices of a frame at most: a message posted meanwhile is
            // seen within one, and the queue is not scanned every 2 ms of a long wait.
            int ms = jwait < 16 ? jwait : 16;
            pthread_mutex_unlock(&w->lock);
            struct timespec ts = { 0, (long)ms * 1000000L };
            nanosleep(&ts, 0);
            pthread_mutex_lock(&w->lock);
        }
        else if (wait_ms < 0) {
            w->waiting = 1;
            if (w->app) uapp_kick(w->app);
            pthread_cond_wait(&w->cond, &w->lock);
            w->waiting = 0;
        }
        else if (w16_now_ms() >= deadline) { pthread_mutex_unlock(&w->lock); return 0; }
        else timed_wait(w);
    }
    if (m->message >= WM_KEYDOWN && m->message <= 0x0108) w->key_mods = m->mods;
    w->waiting = 0;
    pthread_mutex_unlock(&w->lock);
    // The race amplifier (base/urace.h): the program takes a test's input
    // late. Input only -- a paint or a timer held back would only be slow.
    if ((m->message >= WM_KEYDOWN && m->message <= 0x0108) ||
        (m->message >= WM_MOUSEMOVE && m->message <= 0x0209))
        urace_delay();
    return 1;
}

// A mouse message taken from the queue first asks the window under the pointer for its shape
// (WM_SETCURSOR, wParam that window, lParam its hit code and the message), as 3.1's input did -- not
// under a capture. DefWindowProc's answer is the class cursor; a program may answer itself.
static void ask_cursor(struct w16 *w, const struct w16_msg *m) {
    if (m->message < WM_MOUSEMOVE || m->message > 0x0209) return;
    pthread_mutex_lock(&w->lock);
    int held = w->capture != 0;
    pthread_mutex_unlock(&w->lock);
    if (held || !w16_wnd_get(w, m->hwnd)) return;
    w16_send(w, m->hwnd, WM_SETCURSOR, m->hwnd, (uint32_t)m->message << 16 | HTCLIENT);
}

int w16_get_msg(struct w16 *w, struct w16_msg *m, int wait_ms) {
    struct msg_filter f = { 0 };
    int got = next_message(w, &f, 1, wait_ms, m);
    if (got) ask_cursor(w, m);
    return got;
}

// A TRACKING LOOP'S MESSAGES: the mouse's for hwnd, and the button let go over its frame -- a quick
// click's release can be queued before the loop took the capture, and input16.c posts that one as
// WM_NCLBUTTONUP, which the loop is handed as the WM_LBUTTONUP it waits for.
int w16_get_mouse_msg(struct w16 *w, uint16_t hwnd, struct w16_msg *m, int wait_ms) {
    struct msg_filter f = { hwnd, WM_MOUSEMOVE, WM_RBUTTONUP, WM_NCLBUTTONUP, 0, 0 };
    int got = next_message(w, &f, 1, wait_ms, m);
    if (got && m->message == WM_NCLBUTTONUP) m->message = WM_LBUTTONUP;
    return got;
}

// ...and a KEYBOARD move's or size's: the keys too, whichever window has the focus (the capture
// already brings it every mouse message), WM_CHAR with them, so no Enter types after the loop.
static int track_msg(struct w16 *w, uint16_t hwnd, int kbd, struct w16_msg *m) {
    if (!kbd) return w16_get_mouse_msg(w, hwnd, m, -1);
    struct msg_filter f = { 0, WM_MOUSEMOVE, WM_RBUTTONUP, WM_NCLBUTTONUP, WM_KEYDOWN, WM_SYSCHAR };
    int got = next_message(w, &f, 1, -1, m);
    if (got && m->message == WM_NCLBUTTONUP) m->message = WM_LBUTTONUP;
    return got;
}

// The WM_CHAR posted with the key that ended a keyboard loop (input16.c posts the two together).
static void track_drop_char(struct w16 *w) {
    struct msg_filter f = { 0, WM_CHAR, WM_CHAR, 0, 0, 0 };
    struct w16_msg m;
    next_message(w, &f, 1, 0, &m);
}

// A MSG, its `pt` the cursor in SCREEN coordinates -- where a program
// tracking a press compares it with a rectangle it ClientToScreen()ed.
static int put_msg(struct w16 *w, uint32_t lpmsg, const struct w16_msg *m) {
    uint8_t out[18] = { 0 };
    memcpy(out, &m->hwnd, 2);
    memcpy(out + 2, &m->message, 2);
    memcpy(out + 4, &m->wparam, 2);
    memcpy(out + 6, &m->lparam, 4);
    uint32_t t = (uint32_t)w16_now_ms();
    memcpy(out + 10, &t, 4);
    if (m->message >= WM_MOUSEMOVE && m->message <= 0x0209) {
        w->mouse_x = (int16_t)m->lparam;
        w->mouse_y = (int16_t)(m->lparam >> 16);
        w->mouse_hwnd = m->hwnd;
        w->mouse_keys = m->wparam;
    } else if (m->message == WM_NCLBUTTONDOWN || m->message == 0x00A3) {   // ...and a press on a frame,
        struct w16_wnd *x = w16_wnd_get(w, m->hwnd);   // which a move or a size measures the pointer from:
        if (x) {                                 // posted in window coordinates, kept in its client's
            int l, t, r, b;
            w16_wnd_insets(x, &l, &t, &r, &b);
            w->mouse_x = (int16_t)((int16_t)m->lparam - l);
            w->mouse_y = (int16_t)((int16_t)(m->lparam >> 16) - t);
            w->mouse_hwnd = m->hwnd;
        }
    }
    int16_t pt[2];
    w16_cursor_screen(w, &pt[0], &pt[1]);
    memcpy(out + 14, pt, 4);
    return put_bytes(w, lpmsg, out, sizeof out);
}

// A press in a top-level window's client area asks the window where it is (WM_NCHITTEST), as Windows'
// input did: one that answers HTCAPTION -- Clock with No Title, dragged by its face -- gets the
// caption's message instead, which DefWindowProc turns into a move. Asked only for the left button's
// press and double click, the two a caption acts on.
static void caption_press(struct w16 *w, struct w16_msg *m) {
    if (m->message != WM_LBUTTONDOWN && m->message != WM_LBUTTONDBLCLK) return;
    struct w16_wnd *x = w16_wnd_get(w, m->hwnd);
    if (!x || x->kind == W16_K_CHILD) return;
    int dx, dy;
    w16_screen_offset(w, x, &dx, &dy);
    uint32_t at = (uint32_t)(uint16_t)((int16_t)(m->lparam >> 16) + dy) << 16 | (uint16_t)((int16_t)m->lparam + dx);
    if ((uint16_t)w16_send(w, m->hwnd, WM_NCHITTEST, 0, at) != HTCAPTION) return;
    m->message = m->message == WM_LBUTTONDOWN ? WM_NCLBUTTONDOWN : WM_NCLBUTTONDBLCLK;
    m->wparam = HTCAPTION;
    m->lparam = at;
}

// A button pressed in an MDI child activates it before the program hears the press, as 3.1's
// WM_MOUSEACTIVATE did; whatever then removed the press from the queue (GetMessage, PeekMessage).
static void press_activates(struct w16 *w, const struct w16_msg *m) {
    if (m->message == WM_LBUTTONDOWN || m->message == WM_LBUTTONDBLCLK || m->message == 0x0204 ||
        m->message == 0x0207 || m->message == WM_NCLBUTTONDOWN || m->message == WM_NCLBUTTONDBLCLK)
        w16_mdi_press(w, m->hwnd);
}

static int get_message(struct w16 *w, struct w16_args *a) {
    uint32_t lpmsg = w16_arg32(a);
    struct msg_filter f = { 0 };
    f.hwnd = w16_arg16(a);
    f.min = w16_arg16(a);
    f.max = w16_arg16(a);
    struct w16_msg m;
    if (!next_message(w, &f, 1, -1, &m)) return -1;    // the program faulted meanwhile
    ask_cursor(w, &m);
    press_activates(w, &m);
    caption_press(w, &m);
    if (put_msg(w, lpmsg, &m) < 0) return -1;
    w->cpu.r[R_AX].w = m.message != WM_QUIT;
    return 10;
}

// PeekMessage(lpMsg, hwnd, min, max, flags). A program polling with it would spin a core, so an
// empty queue costs a millisecond -- Windows yielded to other tasks there -- but only to a TIGHT
// poll, one that ran under PEEK_BUSY_STEPS instructions since the last empty answer: a game that
// peeks once a frame between its own work (Sierra's SCI) lost 7% of its time to the sleep.
#define PEEK_BUSY_STEPS 10000
static int peek_message(struct w16 *w, struct w16_args *a) {
    uint32_t lpmsg = w16_arg32(a);
    struct msg_filter f = { 0 };
    f.hwnd = w16_arg16(a);
    f.min = w16_arg16(a);
    f.max = w16_arg16(a);
    uint16_t flags = w16_arg16(a);
    struct w16_msg m;
    int got = next_message(w, &f, flags & 1, 0, &m);
    if (got && (flags & 1)) ask_cursor(w, &m);
    if (got && (flags & 1)) press_activates(w, &m);
    if (got) caption_press(w, &m);
    if (got && put_msg(w, lpmsg, &m) < 0) return -1;
    if (!got) {
        static uint64_t last_empty;              // the CPU's step count at the last empty answer
        int tight = w->cpu.steps - last_empty < PEEK_BUSY_STEPS;
        last_empty = w->cpu.steps;
        struct timespec ts = { 0, 1000000 };
        if (tight) nanosleep(&ts, 0);
    }
    w->cpu.r[R_AX].w = (uint16_t)got;
    return 12;
}


// A move's or a size's outline: dotted, one pixel wide round a child with no sizing border, as 3.11
// draws the Tutorial's pieces; the border's width round one that has it.
static int drag_frame(const struct w16_wnd *x) { return x->style & WS_THICKFRAME ? W16_FRAME : 1; }

// THE KEYBOARD'S MOVE AND SIZE -- SC_MOVE and SC_SIZE from the control menu, wParam's low bits 0 where
// the mouse's carry its hit test: the pointer is put on the window and the outline follows the arrows,
// 8 pixels a press (1 with Ctrl), or the mouse with no button held; Enter or a click ends it there and
// Esc where it began, as 3.1's DefWindowProc loop did (toywm runs the same for a top-level window).
enum { TRACK_NONE, TRACK_STEP, TRACK_DONE, TRACK_CANCEL };

#ifndef VK_RETURN
#define VK_RETURN 0x0D
#endif
#ifndef VK_ESCAPE
#define VK_ESCAPE 0x1B
#endif

static int track_key(struct w16 *w, const struct w16_msg *m, int *dx, int *dy) {
    *dx = *dy = 0;
    if (m->message != WM_KEYDOWN) return TRACK_NONE;
    int step = m->mods & KEY_MOD_CTRL ? 1 : 8;
    switch (m->wparam) {
    case VK_RETURN: track_drop_char(w); return TRACK_DONE;
    case VK_ESCAPE: track_drop_char(w); return TRACK_CANCEL;
    case VK_LEFT:   *dx = -step; return TRACK_STEP;
    case VK_RIGHT:  *dx = step; return TRACK_STEP;
    case VK_UP:     *dy = -step; return TRACK_STEP;
    case VK_DOWN:   *dy = step; return TRACK_STEP;
    default:        return TRACK_NONE;
    }
}

// Where a tracking loop's mouse message puts the pointer, in screen coordinates.
static void track_point(struct w16 *w, struct w16_wnd *x, const struct w16_msg *m, int *px, int *py) {
    int ox, oy;
    w16_screen_offset(w, x, &ox, &oy);
    *px = (int16_t)m->lparam + ox;
    *py = (int16_t)(m->lparam >> 16) + oy;
}

// A WARP ARRIVES LATE: w16_cursor_to() goes through the main thread, so a motion queued before it
// still names the old place. A keyboard loop's motions count again once one reaches the warp's
// point, or after a moment -- a warp the compositor refused never arrives.
struct track_warp { int x, y; uint64_t at; };

static void track_warp_to(struct w16 *w, struct track_warp *tw, int x, int y) {
    tw->x = x;
    tw->y = y;
    tw->at = w16_now_ms();
    w16_cursor_to(w, x, y);
}

static int track_stale(struct track_warp *tw, int px, int py) {
    if (!tw->at) return 0;
    if ((px - tw->x) * (px - tw->x) + (py - tw->y) * (py - tw->y) <= 2 || w16_now_ms() - tw->at > 250) {
        tw->at = 0;
        return 0;
    }
    return 1;
}

// A child's window rectangle on the screen (x->x, y are in its parent's), and the depth of its top
// edge -- frame and caption -- in *top.
static void track_rect(struct w16 *w, struct w16_wnd *x, int *l, int *t, int *r, int *b, int *top) {
    int ox, oy, il, it, ir, ib;
    w16_screen_offset(w, x, &ox, &oy);
    w16_wnd_insets(x, &il, &it, &ir, &ib);
    *l = ox - il;
    *t = oy - it;
    *r = *l + x->w;
    *b = *t + x->h;
    if (top) *top = it;
}

// SC_MOVE on a child window, as 3.1's DefWindowProc ran it: the mouse held until the button comes up,
// an outline of the window following the pointer, and the window moved there at the end -- the
// Windows Tutorial's drag exercise is pieces of a window moved so. The outline is drawn in the
// parent's DC over everything, and drawn again to take it away. `kbd`: the keyboard's (above).
static void move_track(struct w16 *w, struct w16_wnd *x, int kbd) {
    uint16_t hwnd = x->hwnd, parent = x->parent;
    int sx, sy;
    struct track_warp tw = { 0 };
    if (kbd) {                                   // the pointer on the caption's middle
        int l, t, r, b, top;
        track_rect(w, x, &l, &t, &r, &b, &top);
        sx = (l + r) / 2;
        sy = top ? t + top / 2 : (t + b) / 2;
        track_warp_to(w, &tw, sx, sy);
    } else {
        int16_t cx, cy;
        w16_cursor_screen(w, &cx, &cy);
        sx = cx;
        sy = cy;
    }
    pthread_mutex_lock(&w->lock);
    uint16_t held = w->capture;
    w->capture = hwnd;
    pthread_mutex_unlock(&w->lock);
    uint16_t dc = w16_gdi_take_dc(w, parent);
    int x0 = x->x, y0 = x->y, ww = x->w, wh = x->h, dx = 0, dy = 0, th = drag_frame(x);
    if (dc) w16_gdi_drag_frame(w, dc, x0, y0, x0 + ww, y0 + wh, th);
    for (;;) {
        struct w16_msg m;
        if (!track_msg(w, hwnd, kbd, &m) || w->cpu.fault) break;
        if (!(x = w16_wnd_get(w, hwnd))) break;
        int ndx = dx, ndy = dy, end = m.message == WM_LBUTTONUP, kx, ky;
        if (m.message == WM_MOUSEMOVE) {
            int px, py;
            track_point(w, x, &m, &px, &py);
            if (!track_stale(&tw, px, py)) {
                ndx = px - sx;
                ndy = py - sy;
            }
        } else switch (kbd ? track_key(w, &m, &kx, &ky) : TRACK_NONE) {
        case TRACK_STEP:
            ndx += kx;
            ndy += ky;
            track_warp_to(w, &tw, sx + ndx, sy + ndy);
            break;
        case TRACK_DONE: end = 1; break;
        case TRACK_CANCEL: ndx = ndy = 0; end = 1; break;
        default: break;
        }
        if (ndx != dx || ndy != dy) {
            if (dc) w16_gdi_drag_frame(w, dc, x0 + dx, y0 + dy, x0 + dx + ww, y0 + dy + wh, th);
            dx = ndx;
            dy = ndy;
            if (dc) w16_gdi_drag_frame(w, dc, x0 + dx, y0 + dy, x0 + dx + ww, y0 + dy + wh, th);
        }
        if (end) break;
    }
    if (dc) {
        w16_gdi_drag_frame(w, dc, x0 + dx, y0 + dy, x0 + dx + ww, y0 + dy + wh, th);
        w16_gdi_give_dc(w, dc);
    }
    pthread_mutex_lock(&w->lock);
    if (w->capture == hwnd) w->capture = held;
    pthread_mutex_unlock(&w->lock);
    if ((dx || dy) && (x = w16_wnd_get(w, hwnd))) w16_move_to(w, x, x0 + dx, y0 + dy, ww, wh);
}

// A FRAMED POPUP MINIMIZED, MAXIMIZED OR PUT BACK, by w16 as 3.1's USER did it rather than by toywm:
// maximized it covers the program's screen, its frame off it; minimized it is an icon with its title
// at the foot of that screen (dlgwin16.c draws it), and Restore puts back the place and size it had.
#define ICONIC_W 72
#define ICONIC_H 54

// WHERE AND HOW BIG A MAXIMIZED WINDOW GOES, asked as 3.1 asked (WM_GETMINMAXINFO): the screen with the
// frame off its edges unless the program says otherwise. mmi[2..3] the size, mmi[4..5] the place;
// 0 after a fault.
static int max_info(struct w16 *w, struct w16_wnd *x, int16_t mmi[10]) {
    uint16_t h = x->hwnd;
    int f = w16_border_of(x->style);
    int16_t m[10] = { 0, 0, (int16_t)(W16_SCREEN_W + 2 * f), (int16_t)(W16_SCREEN_H + 2 * f), (int16_t)-f, (int16_t)-f,
                      (int16_t)(2 * f + 3 * (W16_CAPTION + 1)), (int16_t)(2 * f + W16_CAPTION),
                      (int16_t)(W16_SCREEN_W + 2 * f), (int16_t)(W16_SCREEN_H + 2 * f) };
    uint16_t at = w16_sys_push(w, sizeof m);
    if (w->cpu.fault) return 0;
    memcpy(w->sysmem + at, m, sizeof m);
    w16_send(w, h, 0x0024, 0, (uint32_t)w->sysdata << 16 | at);   // WM_GETMINMAXINFO
    memcpy(m, w->sysmem + at, sizeof m);
    w16_sys_pop(w, at);
    if (w->cpu.fault) return 0;
    if (m[2] <= 0) m[2] = W16_SCREEN_W;
    if (m[3] <= 0) m[3] = W16_SCREEN_H;
    memcpy(mmi, m, sizeof m);
    return 1;
}

static void popup_state(struct w16 *w, struct w16_wnd *x, unsigned sc) {
    if (!w16_popup_framed(x)) return;
    uint16_t h = x->hwnd;                        // by handle across a send: the program may destroy it
    int normal = !x->maximized && !x->iconic;
    if ((sc == SC_RESTORE && normal) || (sc == SC_MAXIMIZE && x->maximized) || (sc == SC_MINIMIZE && x->iconic)) return;
    if ((sc == SC_MAXIMIZE && !(x->style & WS_MAXIMIZEBOX)) || (sc == SC_MINIMIZE && !(x->style & WS_MINIMIZEBOX))) return;
    if (normal) {
        x->rest_x = x->x;
        x->rest_y = x->y;
        x->rest_w = x->w;
        x->rest_h = x->h;
    }
    pthread_mutex_lock(&w->lock);
    x->maximized = sc == SC_MAXIMIZE;
    x->iconic = sc == SC_MINIMIZE;
    pthread_mutex_unlock(&w->lock);
    if (sc == SC_MAXIMIZE) {
        // WHERE AND HOW BIG, asked first as 3.1 asked (WM_GETMINMAXINFO): the screen with the frame off its
        // edges unless the program says otherwise -- the Windows Tutorial keeps its Write window above its
        // own button bar, frame and all.
        int16_t mmi[10];
        if (!max_info(w, x, mmi) || !(x = w16_wnd_get(w, h))) return;
        w16_dlg_resize(w, x, mmi[4], mmi[5], mmi[2], mmi[3]);
    }
    else if (sc == SC_MINIMIZE) w16_dlg_resize(w, x, 2, W16_SCREEN_H - ICONIC_H - 2, ICONIC_W, ICONIC_H);
    else w16_dlg_resize(w, x, x->rest_x, x->rest_y, x->rest_w, x->rest_h);
    if (w16_wnd_get(w, h)) w16_task_post_arg(w, W16_POST_DLG_PAINT, h);
}

// A captioned child's frame drawn again now: its caption lit or dimmed, a button held or let go.
static void nc_redraw(struct w16 *w, struct w16_wnd *x) {
    struct ugfx_surface s;
    int ox, oy;
    if (!w16_wnd_paint_nc(w, x, &s, &ox, &oy)) return;
    child_frame(x, &s, ox, oy);
    w16_wnd_paint_done(w);
}

// Minimize or Maximize held in a child's frame, as 3.1's DefWindowProc tracked one: drawn pressed while
// the pointer is on it, 1 when the button comes up there.
static int button_track(struct w16 *w, struct w16_wnd *x, int hit) {
    uint16_t hwnd = x->hwnd;
    pthread_mutex_lock(&w->lock);
    uint16_t held = w->capture;
    w->capture = hwnd;
    pthread_mutex_unlock(&w->lock);
    g_nc_hwnd = hwnd;
    g_nc_hit = hit;
    nc_redraw(w, x);
    int on = 1;
    for (;;) {
        struct w16_msg m;
        if (!w16_get_mouse_msg(w, hwnd, &m, -1) || w->cpu.fault) { on = 0; break; }
        if (!(x = w16_wnd_get(w, hwnd))) return 0;
        int l, t, r, b;
        unsigned edges;
        w16_wnd_insets(x, &l, &t, &r, &b);
        int wx = (int16_t)m.lparam + l, wy = (int16_t)(m.lparam >> 16) + t;   // the capture's client point, as window
        int now = (int)w16_frame_hit(x, wx, wy, &edges) == hit;
        if (now != on) {
            on = now;
            g_nc_hit = on ? hit : 0;
            nc_redraw(w, x);
        }
        if (m.message == WM_LBUTTONUP) break;
    }
    g_nc_hwnd = 0;
    g_nc_hit = 0;
    pthread_mutex_lock(&w->lock);
    if (w->capture == hwnd) w->capture = held;
    pthread_mutex_unlock(&w->lock);
    if ((x = w16_wnd_get(w, hwnd))) nc_redraw(w, x);
    return on;
}

// A press in a captioned child's frame, as 3.1's DefWindowProc took WM_NCLBUTTONDOWN: the caption moves
// it, an edge sizes it, a held Minimize or Maximize acts when let go there -- each through WM_SYSCOMMAND,
// which the program sees first.
static void child_nc_press(struct w16 *w, struct w16_wnd *x, unsigned ht, uint32_t lp) {
    uint16_t h = x->hwnd;
    if (ht == HTSYSMENU) {
        w16_task_post_arg(w, W16_POST_CHILD_BOX, h);   // its control menu, which the main thread runs
    } else if (ht == HTCAPTION) {
        w16_send(w, h, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, lp);
    } else if (ht >= 10 && ht <= 17) {           // HTLEFT .. HTBOTTOMRIGHT: SC_SIZE and WMSZ_LEFT .. _BOTTOMRIGHT
        w16_send(w, h, WM_SYSCOMMAND, (uint16_t)(SC_SIZE | (ht - 9)), lp);
    } else if (ht == 8 || ht == 9) {             // HTREDUCE, HTZOOM
        if (button_track(w, x, ht == 8 ? HIT_MIN : HIT_MAX) && (x = w16_wnd_get(w, h)))
            w16_send(w, h, WM_SYSCOMMAND, ht == 8 ? SC_MINIMIZE : x->maximized ? SC_RESTORE : SC_MAXIMIZE, lp);
    }
}

// SC_SIZE on a captioned child, as 3.1's DefWindowProc ran it: the edges `which` names (WMSZ_LEFT 1 ..
// WMSZ_BOTTOMRIGHT 8) follow the pointer as an outline the frame's width, held to the smallest 3.1
// allowed, and the window takes the size when the button comes up. The keyboard's (`which` 0) starts
// with the pointer in the middle: the first arrow, or a motion, picks the edge and puts the pointer
// on it, and an arrow across it makes it a corner.
static void size_track(struct w16 *w, struct w16_wnd *x, int which) {
    int left = which == 1 || which == 4 || which == 7, right = which == 2 || which == 5 || which == 8;
    int top = which == 3 || which == 4 || which == 5, bottom = which == 6 || which == 7 || which == 8;
    int kbd = !which;
    if (!kbd && !left && !right && !top && !bottom) return;
    uint16_t hwnd = x->hwnd, parent = x->parent;
    int sx, sy;
    struct track_warp tw = { 0 };
    if (kbd) {
        int l, t, r, b;
        track_rect(w, x, &l, &t, &r, &b, 0);
        sx = (l + r) / 2;
        sy = (t + b) / 2;
        track_warp_to(w, &tw, sx, sy);
    } else {
        int16_t cx, cy;
        w16_cursor_screen(w, &cx, &cy);
        sx = cx;
        sy = cy;
    }
    pthread_mutex_lock(&w->lock);
    uint16_t held = w->capture;
    w->capture = hwnd;
    pthread_mutex_unlock(&w->lock);
    uint16_t dc = w16_gdi_take_dc(w, parent);
    int th = drag_frame(x), f = w16_border_of(x->style);
    int min_w = 2 * f + 3 * (W16_CAPTION + 1), min_h = 2 * f + W16_CAPTION;
    int ox0 = x->x, oy0 = x->y, ox1 = x->x + x->w, oy1 = x->y + x->h;   // where it began, for Esc
    int x0 = ox0, y0 = oy0, x1 = ox1, y1 = oy1;  // where the edges' moves are measured from
    int l = x0, t = y0, r = x1, b = y1;
    int px = sx, py = sy;                        // the pointer
    if (dc) w16_gdi_drag_frame(w, dc, l, t, r, b, th);
    for (;;) {
        struct w16_msg m;
        if (!track_msg(w, hwnd, kbd, &m) || w->cpu.fault) break;
        if (!(x = w16_wnd_get(w, hwnd))) break;
        int end = m.message == WM_LBUTTONUP, cancel = 0, kx, ky;
        if (m.message == WM_MOUSEMOVE) {
            int mx, my;
            track_point(w, x, &m, &mx, &my);
            if (!track_stale(&tw, mx, my)) {
                px = mx;
                py = my;
            }
            if (!left && !right && !top && !bottom) {   // a motion picks the edges it went toward
                left = px - sx <= -8;
                right = px - sx >= 8;
                top = py - sy <= -8;
                bottom = py - sy >= 8;
                if (left || right || top || bottom) {
                    sx = px;                     // ...from here, so none of them jumps
                    sy = py;
                }
            }
        } else switch (kbd ? track_key(w, &m, &kx, &ky) : TRACK_NONE) {
        case TRACK_STEP:
            if ((kx && !left && !right) || (ky && !top && !bottom)) {
                // An edge picked, or a corner made: the pointer onto it, its moves measured from there.
                left |= kx < 0;
                right |= kx > 0;
                top |= ky < 0;
                bottom |= ky > 0;
                int ol, ot, oright, ob, sl, st, sr, sb;
                track_rect(w, x, &ol, &ot, &oright, &ob, 0);
                sl = ol + l - x->x;              // the outline's rectangle on the screen
                st = ot + t - x->y;
                sr = sl + r - l;
                sb = st + b - t;
                px = left ? sl : right ? sr - 1 : (sl + sr) / 2;
                py = top ? st : bottom ? sb - 1 : (st + sb) / 2;
                x0 = l; y0 = t; x1 = r; y1 = b;
                sx = px;
                sy = py;
            } else {
                px += kx;
                py += ky;
            }
            track_warp_to(w, &tw, px, py);
            break;
        case TRACK_DONE: end = 1; break;
        case TRACK_CANCEL: end = cancel = 1; break;
        default: break;
        }
        int dx = px - sx, dy = py - sy;
        int nl = left ? x0 + dx : x0, nr = right ? x1 + dx : x1, nt = top ? y0 + dy : y0, nb = bottom ? y1 + dy : y1;
        if (nr - nl < min_w) { if (left) nl = nr - min_w; else nr = nl + min_w; }
        if (nb - nt < min_h) { if (top) nt = nb - min_h; else nb = nt + min_h; }
        if (cancel) { nl = ox0; nt = oy0; nr = ox1; nb = oy1; }
        if (nl != l || nr != r || nt != t || nb != b) {
            if (dc) w16_gdi_drag_frame(w, dc, l, t, r, b, th);
            l = nl; r = nr; t = nt; b = nb;
            if (dc) w16_gdi_drag_frame(w, dc, l, t, r, b, th);
        }
        if (end) break;
    }
    if (dc) {
        w16_gdi_drag_frame(w, dc, l, t, r, b, th);
        w16_gdi_give_dc(w, dc);
    }
    pthread_mutex_lock(&w->lock);
    if (w->capture == hwnd) w->capture = held;
    pthread_mutex_unlock(&w->lock);
    if ((l != ox0 || t != oy0 || r != ox1 || b != oy1) && (x = w16_wnd_get(w, hwnd))) w16_move_to(w, x, l, t, r - l, b - t);
}

// A CAPTIONED CHILD MINIMIZED, MAXIMIZED OR PUT BACK, as 3.1's DefWindowProc did it: minimized it is an
// icon with its title at the foot of its parent's client area; maximized its client fills the parent's,
// its frame and caption outside it; Restore puts back the place and size it had.
void w16_child_state(struct w16 *w, struct w16_wnd *x, unsigned sc) {
    if (!w16_child_framed(x)) return;
    struct w16_wnd *p = w16_wnd_get(w, x->parent);
    if (!p) return;
    int normal = !x->maximized && !x->iconic;
    if ((sc == SC_RESTORE && normal) || (sc == SC_MAXIMIZE && x->maximized) || (sc == SC_MINIMIZE && x->iconic)) return;
    if ((sc == SC_MAXIMIZE && !(x->style & WS_MAXIMIZEBOX)) || (sc == SC_MINIMIZE && !(x->style & WS_MINIMIZEBOX))) return;
    if (normal) {
        x->rest_x = x->x;
        x->rest_y = x->y;
        x->rest_w = x->w;
        x->rest_h = x->h;
    }
    pthread_mutex_lock(&w->lock);
    x->maximized = sc == SC_MAXIMIZE;
    x->iconic = sc == SC_MINIMIZE;
    pthread_mutex_unlock(&w->lock);
    int f = w16_border_of(x->style);
    if (sc == SC_MAXIMIZE) w16_move_to(w, x, -f, -f - W16_CAPTION, p->cw + 2 * f, p->ch + 2 * f + W16_CAPTION);
    else if (sc == SC_MINIMIZE) {                // the first free place in the row of icons at its parent's foot
        int ix, iy;
        w16_icon_slot(p, w16_icon_free_slot(w, x), &ix, &iy);
        w16_move_to(w, x, ix, iy, ICONIC_W, ICONIC_H);
    }
    else w16_move_to(w, x, x->rest_x, x->rest_y, x->rest_w, x->rest_h);
}

// --- DefWindowProc ------------------------------------------------------------------

static void post_title(struct w16 *w, struct w16_wnd *x) {
    if (x->kind != W16_K_CHILD) w16_task_post_arg(w, W16_POST_TITLE, x->hwnd);
}

// SC_KEYMENU ON A TOP-LEVEL WINDOW, the task's half: Alt alone or F10 lights the bar, Alt+Space opens
// the control menu, and a letter drops the title it marks -- one that marks none is WM_MENUCHAR's to
// answer, as 3.1's menu loop asked the window (an MDI frame's Alt+- opens the active child's control
// menu so). The main thread runs the menus (barmode16.c); `menu_keys` is set here, before it hears,
// so a key a journal plays next goes after the ask rather than past it.
static void keymenu(struct w16 *w, struct w16_wnd *x, uint16_t ch) {
    uint16_t h = x->hwnd;
    int what = ch == ' ' ? W16_KEYMENU_BOX : !ch ? W16_KEYMENU_BAR : -1;
    if (what < 0) {
        pthread_mutex_lock(&w->lock);
        struct w16_wnd *y = w16_wnd_get(w, h);
        int t = y && y->menubar ? w16_menubar_mnemonic(y, ch) : -1;
        uint16_t bar = y ? y->hmenu : 0;
        pthread_mutex_unlock(&w->lock);
        if (t < 0) {                             // MF_POPUP clear: the bar's own letters
            uint32_t r = w16_send(w, h, WM_MENUCHAR, ch, (uint32_t)bar << 16);
            if (r >> 16 == 2) t = r & 0xFFFF;
        }
        if (t < 0 || t >= W16_KEYMENU_BOX) return;
        what = t;
    }
    pthread_mutex_lock(&w->lock);
    if (what != W16_KEYMENU_BOX) w->menu_keys = h;
    // Lit at once for the program's own screen reads, as 3.1's loop drew it before going on: the
    // Windows Tutorial photographs Write straight after.
    if (what == W16_KEYMENU_BAR) w->menu_lit = h;
    w->menu_asks++;                              // barmode16.c leaves menu_keys alone until it has heard
    pthread_mutex_unlock(&w->lock);
    if (!w16_task_post_arg(w, W16_POST_KEYMENU, (int)((uint32_t)h << 16 | (unsigned)what))) {
        pthread_mutex_lock(&w->lock);
        w->menu_asks--;
        pthread_mutex_unlock(&w->lock);
    }
}

uint32_t w16_def_window_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp) {
    // dispatch-ok: DefWindowProc's answers, one case per message Windows 3.1's own answered (Wine's is one switch too).
    switch (msg) {
    case WM_NCCREATE:
        return 1;
    case 0x0011:                                 // WM_QUERYENDSESSION: yes, as Windows' did -- 0 refused ExitWindows
    case 0x0013:                                 // WM_QUERYOPEN: an icon may be opened
        return 1;
    case WM_SYSCOMMAND:
        // What the frame and the control menu asked, carried out only
        // when the program lets it through, as Windows' DefWindowProc does.
        // A dialog's or popup's control menu closes it; the rest are the
        // main window's.
        if (x != &w->win) {
            unsigned sc = wp & 0xFFF0;           // one command each: WM_CLOSE may destroy the window
            int child = x->kind == W16_K_CHILD, framed = w16_child_framed(x);
            if (sc == SC_CLOSE) {
                if (!child || framed) w16_send(w, x->hwnd, WM_CLOSE, 0, 0);
            } else if (sc == SC_MOVE) {
                if (child && !x->maximized) move_track(w, x, !(wp & 0xF));
                else if (!child && !(wp & 0xF)) w16_task_post_arg(w, W16_POST_MOVE, (int)((uint32_t)x->hwnd << 16 | WIN_KBD_MOVE));
            } else if (sc == SC_SIZE) {
                if (framed && !x->iconic && !x->maximized) size_track(w, x, wp & 0xF);
                else if (!child && !(wp & 0xF) && (x->style & WS_THICKFRAME))
                    w16_task_post_arg(w, W16_POST_MOVE, (int)((uint32_t)x->hwnd << 16 | WIN_KBD_SIZE));
            } else if (sc == SC_MINIMIZE || sc == SC_MAXIMIZE || sc == SC_RESTORE) {
                if (child) w16_child_state(w, x, sc);
                else popup_state(w, x, sc);
            } else if (sc == SC_KEYMENU && child && framed && (lp == '-' || lp == ' ')) {
                w16_task_post_arg(w, W16_POST_CHILD_MENU, x->hwnd);   // its own control menu
            } else if (sc == SC_KEYMENU && child && lp == '-' && x->parent) {
                w16_send(w, x->parent, WM_SYSCOMMAND, wp, lp);   // the captioned child it is in, or MDI's frame
            } else if (sc == SC_KEYMENU && child) {
                // The menus are the top-level window's: 3.1 looked for the window with the bar.
                struct w16_wnd *t = w16_wnd_top(w, x);
                if (t && t != x) w16_send(w, t->hwnd, WM_SYSCOMMAND, wp, lp);
            } else if (sc == SC_KEYMENU) {
                keymenu(w, x, (uint16_t)lp);
            }
            return 0;
        }
        switch (wp & 0xFFF0) {
        case SC_CLOSE:
            w16_send(w, x->hwnd, WM_CLOSE, 0, 0);
            break;
        case SC_MOVE: case SC_SIZE:              // the keyboard's: toywm runs it (the mouse's never comes here)
            if (!(wp & 0xF))
                w16_task_post_arg(w, W16_POST_MOVE, (int)((uint32_t)x->hwnd << 16 |
                                                          ((wp & 0xFFF0) == SC_SIZE ? WIN_KBD_SIZE : WIN_KBD_MOVE)));
            break;
        case SC_MINIMIZE: case SC_MAXIMIZE: case SC_RESTORE:
            w16_task_post_arg(w, W16_POST_SYSCMD, wp & 0xFFF0);
            break;
        case SC_KEYMENU:
            keymenu(w, x, (uint16_t)lp);
            break;
        default:
            break;
        }
        return 0;
    case WM_CLOSE:
        w16_wnd_destroy(w, x);
        return 0;
    // 3.1'S SYSTEM KEYS (input16.c posts them): Alt or F10 pressed and let go with no key between is
    // SC_KEYMENU 0, the menu bar lit; Alt and a character is SC_KEYMENU with it, to the window whose
    // bar it is (a child's Alt+Space climbs to its parent's); Alt+F4 closes the top-level window.
    // A held Alt's repeat cancels it, as Wine's DefWindowProc has it.
    case WM_SYSKEYDOWN:
        if (lp & KF_ALT) {
            w->alt_alone = wp == VK_MENU && !(lp & 0x40000000u);
            struct w16_wnd *t = wp == VK_F4 ? w16_wnd_top(w, x) : 0;
            if (t) w16_post_msg(w, t->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
        } else if (wp == VK_F10) {
            w->f10_alone = 1;
        }
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        int menu = (wp == VK_MENU && w->alt_alone) || (wp == VK_F10 && w->f10_alone);
        w->alt_alone = w->f10_alone = 0;
        struct w16_wnd *t = menu ? w16_wnd_top(w, x) : 0;
        if (t) w16_send(w, t->hwnd, WM_SYSCOMMAND, SC_KEYMENU, 0);
        return 0;
    }
    case WM_SYSCHAR:
        w->alt_alone = 0;
        if (wp == '\r' && x->iconic) {
            w16_post_msg(w, x->hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
        } else if ((lp & KF_ALT) && wp && wp != '\t' && wp != 0x1B) {
            if (wp == ' ' && x->kind == W16_K_CHILD && x->parent) w16_send(w, x->parent, WM_SYSCHAR, wp, lp);
            else w16_send(w, x->hwnd, WM_SYSCOMMAND, SC_KEYMENU, wp);
        }
        return 0;
    case WM_PAINT: {
        uint16_t at = w16_sys_push(w, 32);
        begin_paint(w, x, (uint32_t)w->sysdata << 16 | at);
        w16_sys_pop(w, at);
        return 0;
    }
    case WM_ERASEBKGND: {
        // No class brush: nothing erased, and 0 says so -- BeginPaint's fErase stays TRUE, which a
        // program with no brush reads as its cue to erase itself (the Windows Tutorial does).
        uint16_t bg = x->cls >= 0 && x->cls < w->ncls ? w->cls[x->cls].background : 0;
        if (!bg) return 0;
        w16_gdi_fill(w, wp, 0, 0, x->cw, x->ch, bg);
        return 1;
    }
    case WM_ACTIVATE:
        // Activated, the window takes the focus unless a child of it has it.
        if (wp != WA_INACTIVE && w->focus != x->hwnd && !w16_wnd_is_child(w, x->hwnd, w->focus))
            w16_set_focus(w, x->hwnd);
        return 0;
    case WM_SETFONT:                             // the built-in controls draw in it
        x->font = wp;
        if (lp) w16_invalidate(w, x, 1);
        return 0;
    case WM_GETFONT:
        return x->font;
    case WM_SETTEXT: {
        char *t = dup_far(w, lp);
        if (!t) return 0;
        pthread_mutex_lock(&w->lock);
        free(x->text);
        x->text = t;
        pthread_mutex_unlock(&w->lock);
        post_title(w, x);
        if (x->kind == W16_K_CHILD) w16_invalidate(w, x, 1);
        return 1;
    }
    case WM_GETTEXT: {
        const char *t = x->text ? x->text : "";
        unsigned n = (unsigned)strlen(t);
        if (!wp) return 0;
        if (n > wp - 1u) n = wp - 1u;
        uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(lp >> 16), (uint16_t)lp, n + 1, 1);
        if (!p) return 0;
        memcpy(p, t, n);
        p[n] = 0;
        return n;
    }
    case WM_GETTEXTLENGTH:
        return x->text ? (uint32_t)strlen(x->text) : 0;
    case WM_NCACTIVATE:                          // a caption lit or dimmed: 3.1's MDI windows hear it, and
        if (w16_child_framed(x) && x->active != (wp != 0)) {   // every top-level window's is drawn so
            x->active = wp != 0;
            nc_redraw(w, x);
        } else if (x->kind != W16_K_CHILD && x->active != (wp != 0)) {
            pthread_mutex_lock(&w->lock);
            x->active = wp != 0;
            pthread_mutex_unlock(&w->lock);
            if (x == &w->win) w16_task_post(w, W16_POST_PAINT);
            else w16_task_post_arg(w, W16_POST_DLG_PAINT, x->hwnd);
        }
        return 1;
    case WM_NCLBUTTONDOWN:
        if (w16_child_framed(x) && wp != HTVSCROLL && wp != HTHSCROLL) {
            child_nc_press(w, x, wp, lp);
            return 0;
        }
        if (wp == HTVSCROLL || wp == HTHSCROLL)
            w16_sbar_track(w, x, wp == HTVSCROLL ? SB_VERT : SB_HORZ, (int16_t)lp, (int16_t)(lp >> 16));
        if (wp == HTCAPTION && x->kind != W16_K_CHILD) w16_task_post_arg(w, W16_POST_MOVE, (int)((uint32_t)x->hwnd << 16));
        return 0;
    case WM_NCCALCSIZE: {
        // The RECT (a window's, wherever its coordinates are from) shrunk to the client area its STYLE
        // gives -- frame, caption, menu bar, and a scroll bar for each WS_*SCROLL set, whatever its
        // range: Program Manager toggles WS_VSCROLL around this to find a group's scroll range, which
        // came out a frame and a caption too large while the rect came back as it went.
        uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(lp >> 16), (uint16_t)lp, 8, 1);
        if (!p) return 0;
        struct w16_wnd s = *x;                   // as its style says, the bars shown or not
        s.keep_sb = 1;
        int l, t, r, b;
        w16_wnd_insets(&s, &l, &t, &r, &b);
        if (x->kind != W16_K_CHILD) {            // a top-level's frame lies outside the buffer the insets are of
            int cx, cy, cw, ch;
            w16_client_rect(x, &cx, &cy, &cw, &ch);
            l += cx;
            t += cy;
            r += x->w - cx - cw;
            b += x->h - cy - ch;
        }
        int16_t rc[4];
        memcpy(rc, p, 8);
        rc[0] = (int16_t)(rc[0] + l);
        rc[1] = (int16_t)(rc[1] + t);
        rc[2] = (int16_t)(rc[2] - r);
        rc[3] = (int16_t)(rc[3] - b);
        memcpy(p, rc, 8);
        return 0;
    }
    case WM_NCHITTEST: {
        // HTCLIENT inside the client area (Clock calls this first, and makes HTCLIENT its caption with
        // No Title); the frame's parts are w16's own and never asked about, so anywhere else is nowhere.
        int dx, dy;
        w16_screen_offset(w, x, &dx, &dy);
        int cx = (int16_t)lp - dx, cy = (int16_t)(lp >> 16) - dy;
        return cx >= 0 && cy >= 0 && cx < x->cw && cy < x->ch ? HTCLIENT : 0;
    }
    case WM_SETCURSOR: {                         // a child's parent first, then wParam's class cursor
        if (x->kind == W16_K_CHILD && x->parent && w16_wnd_get(w, x->parent) &&
            w16_send(w, x->parent, WM_SETCURSOR, wp, lp))
            return 1;
        struct w16_wnd *u = w16_wnd_get(w, wp);
        uint16_t hc = u && u->cls >= 0 && u->cls < w->ncls ? w->cls[u->cls].cursor : 0;
        if ((uint16_t)lp != HTCLIENT || !hc) return 0;
        w16_set_cursor(w, hc);
        return 1;
    }
    case WM_NCLBUTTONDBLCLK:                     // on a caption: maximize or restore, as w16's own caption does
        if (wp == HTCAPTION && x->kind != W16_K_CHILD && (x->style & WS_MAXIMIZEBOX))
            w16_task_post_arg(w, W16_POST_SYSCMD, x->maximized ? SC_RESTORE : SC_MAXIMIZE);
        if (w16_child_framed(x) && wp == HTCAPTION && (x->iconic || (x->style & WS_MAXIMIZEBOX)))
            w16_send(w, x->hwnd, WM_SYSCOMMAND, x->iconic || x->maximized ? SC_RESTORE : SC_MAXIMIZE, lp);
        if (w16_child_framed(x) && wp == HTSYSMENU)
            w16_send(w, x->hwnd, WM_SYSCOMMAND, SC_CLOSE, lp);
        return 0;
    default:
        return 0;
    }
}

// --- moving and sizing ---------------------------------------------------------------

// The main window takes the size now, on this thread, so the program's
// next GetClientRect sees it; the main thread then gives the toywm
// surface the same size. The position is the compositor's.
static int move_main(struct w16 *w, int nw, int nh);

// THE MAIN WINDOW MAXIMIZED BY w16, as 3.1's USER did it, when toywm cannot: a window with no thick
// frame (Sierra's Setup backdrop, Lighthouse's game window -- popups shown SW_SHOWMAXIMIZED) takes the
// size WM_GETMINMAXINFO gives, the program's screen; Restore puts back the size it had. Covering the
// screen, it goes fullscreen (w16.c).
static void main_maximize(struct w16 *w, int on) {
    struct w16_wnd *win = &w->win;
    if (on == win->self_max) return;
    if (on) {
        int16_t mmi[10];
        win->rest_w = win->w;
        win->rest_h = win->h;
        if (!max_info(w, win, mmi)) return;
        win->self_max = 1;
        move_main(w, mmi[2], mmi[3]);
    } else {
        win->self_max = 0;
        move_main(w, win->rest_w, win->rest_h);
    }
}

static int move_main(struct w16 *w, int nw, int nh) {
    struct w16_wnd *win = &w->win;
    int fw = nw, fh = nh;
    w16_frame_fit(win, &fw, &fh);
    nw = fw;
    nh = fh;
    if (nw < 120 && !g_w16_desktop_frame) nw = 120;
    if (nh < 2 * W16_FRAME + W16_CAPTION + 1 && !g_w16_desktop_frame) nh = 2 * W16_FRAME + W16_CAPTION + 1;
    pthread_mutex_lock(&w->lock);
    int ok = !win->maximized;
    if (ok) {
        int ow = win->w, oh = win->h;
        win->w = nw;
        win->h = nh;
        if (w16_top_fit(win) < 0) { win->w = ow; win->h = oh; ok = 0; }
    }
    pthread_mutex_unlock(&w->lock);
    if (ok) {
        win->need_size = 0;
        w16_invalidate(w, win, 1);
        w16_task_post_arg(w, W16_POST_SIZE, 0);
        w16_send(w, win->hwnd, WM_SIZE, SIZE_RESTORED, (uint32_t)win->ch << 16 | (uint16_t)win->cw);
    }
    return ok;
}

// MoveWindow's work, SetWindowPos's too: 1 when x took the place.
int w16_move_to(struct w16 *w, struct w16_wnd *x, int nx, int ny, int nw, int nh) {
    uint16_t h = x ? x->hwnd : 0;
    int ok = 0;
    if (x == &w->win) {
        ok = move_main(w, nw, nh);
    } else if (x && x->kind == W16_K_CHILD) {
        if (!x->iconic && !x->maximized) nx = w16_byte_align_child(w, x, nx);
        int moved = x->x != nx || x->y != ny, sized = x->w != nw || x->h != nh;
        w16_invalidate(w, w16_wnd_get(w, x->parent), 1);   // what it covered
        w16_wnd_set_geometry(w, x, nx, ny, nw, nh);
        w16_invalidate(w, x, 1);
        if (sized) w16_send(w, h, WM_SIZE, x->iconic ? 1 : x->maximized ? SIZE_MAXIMIZED : SIZE_RESTORED,   // SIZE_MINIMIZED
                            (uint32_t)(uint16_t)x->ch << 16 | (uint16_t)x->cw);
        if (moved) w16_send(w, h, WM_MOVE, 0, (uint32_t)(uint16_t)x->y << 16 | (uint16_t)x->x);
        ok = 1;
    } else if (x && x->kind == W16_K_DIALOG) {
        ok = w16_dlg_resize_as_asked(w, x, nx, ny, nw, nh);
    }
    return ok;
}

// MoveWindow(hwnd, x, y, cx, cy, bRepaint)
static int move_window(struct w16 *w, struct w16_args *a) {
    uint16_t h = w16_arg16(a);
    int16_t nx = (int16_t)w16_arg16(a), ny = (int16_t)w16_arg16(a);
    int16_t nw = (int16_t)w16_arg16(a), nh = (int16_t)w16_arg16(a);
    w16_arg16(a);
    w->cpu.r[R_AX].w = (uint16_t)w16_move_to(w, w16_wnd_get(w, h), nx, ny, nw, nh);
    return 12;
}

#define SWP_NOSIZE       0x0001
#define SWP_NOMOVE       0x0002
#define SWP_NOZORDER     0x0004
#define HWND_TOPMOST     0xFFFF     // (HWND)-1
#define HWND_NOTOPMOST   0xFFFE     // (HWND)-2
#define SWP_FRAMECHANGED 0x0020
#define SWP_SHOWWINDOW   0x0040
#define SWP_HIDEWINDOW   0x0080

// The frame a changed style or menu draws, applied: the window keeps its size, the client area
// grows or shrinks inside it and the program hears WM_SIZE -- Clock's No Title and its way back.
static void frame_changed(struct w16 *w, struct w16_wnd *x) {
    int cw = x->cw, ch = x->ch;
    if (x == &w->win) {                          // the main window's buffer is its client area: refitted
        pthread_mutex_lock(&w->lock);
        if (x->used) w16_top_fit(x);
        pthread_mutex_unlock(&w->lock);
    } else {
        w16_wnd_set_geometry(w, x, x->x, x->y, x->w, x->h);
    }
    // SENT, inside SetWindowPos, as Windows sent it: the program sizes what it draws before the call returns.
    if (x->cw != cw || x->ch != ch)
        w16_send(w, x->hwnd, WM_SIZE, SIZE_RESTORED, (uint32_t)(uint16_t)x->ch << 16 | (uint16_t)x->cw);
    w16_invalidate(w, x, 1);
    if (x == &w->win) w16_task_post(w, W16_POST_PAINT);
}

// The z-order is the creation order (wnd16.c) and stays.
// One SetWindowPos: what the call and a DeferWindowPos batch both carry.
struct window_pos {
    uint16_t hwnd, after;
    int16_t x, y, cx, cy;
    uint16_t flags;
};

static void set_window_pos(struct w16 *w, struct w16_wnd *x, const struct window_pos *p) {
    uint16_t after = p->after, flags = p->flags;
    int16_t nx = p->x, ny = p->y, nw = p->cx, nh = p->cy;
    if (x == &w->win && !(flags & SWP_NOZORDER) && (after == HWND_TOPMOST || after == HWND_NOTOPMOST))
        w16_task_post_arg(w, W16_POST_ABOVE, after == HWND_TOPMOST);
    if (flags & SWP_NOMOVE) { nx = (int16_t)x->x; ny = (int16_t)x->y; }
    if (flags & SWP_NOSIZE) { nw = (int16_t)x->w; nh = (int16_t)x->h; }
    if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE) &&
        (x == &w->win ? (nw != x->w || nh != x->h) : (nx != x->x || ny != x->y || nw != x->w || nh != x->h)))
        w16_move_to(w, x, nx, ny, nw, nh);
    if (flags & SWP_FRAMECHANGED) frame_changed(w, x);
    if (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) {
        int show = (flags & SWP_SHOWWINDOW) != 0;
        pthread_mutex_lock(&w->lock);
        int was = x->visible;
        x->visible = show;
        if (show) x->style |= WS_VISIBLE;
        else x->style &= ~WS_VISIBLE;
        pthread_mutex_unlock(&w->lock);
        if (show) sized_on_show(w, x);
        if (show && !was) w16_invalidate(w, x, 1);
        else if (!show && was && x->kind == W16_K_CHILD) w16_invalidate(w, w16_wnd_get(w, x->parent), 1);
        if (x == &w->win) w16_task_post(w, W16_POST_PAINT);
    }
}

// SetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags) -> BOOL
// Windows: Moves, sizes, shows or hides a window, and changes its place in the stacking order; each
// SWP_NO* flag keeps one of them as it is. HWND_TOPMOST keeps it above every window that is not.
// w16: Moves and sizes as MoveWindow does, keeping what an SWP_NO* flag says to; SWP_FRAMECHANGED
// redraws the frame a style change made and resizes the client inside it. The stacking order of a
// program's windows stays their creation order; toywm stacks its top-level windows, and
// HWND_TOPMOST and HWND_NOTOPMOST on the main window are its Always on Top.
static int api_SetWindowPos(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct window_pos p = { .hwnd = w16_arg16(a), .after = w16_arg16(a) };
    p.x = (int16_t)w16_arg16(a);
    p.y = (int16_t)w16_arg16(a);
    p.cx = (int16_t)w16_arg16(a);
    p.cy = (int16_t)w16_arg16(a);
    p.flags = w16_arg16(a);
    struct w16_wnd *x = w16_wnd_get(w, p.hwnd);
    w->cpu.r[R_AX].w = x != 0;
    if (x) set_window_pos(w, x, &p);
    return 14;
}

// A DeferWindowPos batch: its moves kept until EndDeferWindowPos makes them, in the order given.
// Few are open at once (a program begins, defers and ends in one go), so a list searched by handle.
static struct dwp {
    uint16_t handle;
    struct window_pos *e;
    unsigned n, cap;
} *g_dwp;
static unsigned g_ndwp;
static uint16_t g_dwp_next = 1;

static struct dwp *dwp_get(uint16_t h) {
    for (unsigned i = 0; i < g_ndwp; i++)
        if (g_dwp[i].handle == h) return &g_dwp[i];
    return 0;
}

// BeginDeferWindowPos(nNumWindows) -> HDWP
// Windows: Starts a batch of window moves that EndDeferWindowPos makes together; nNumWindows is a
// hint of how many. NULL when out of memory.
// w16: The same: the batch is kept host-side and grows past the hint.
static int api_BeginDeferWindowPos(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);
    struct dwp *g = realloc(g_dwp, sizeof *g * (g_ndwp + 1));
    w->cpu.r[R_AX].w = 0;
    if (!g) return 2;
    g_dwp = g;
    if (!g_dwp_next) g_dwp_next = 1;
    g_dwp[g_ndwp] = (struct dwp){ .handle = g_dwp_next++ };
    w->cpu.r[R_AX].w = g_dwp[g_ndwp++].handle;
    return 2;
}

// DeferWindowPos(hWinPosInfo, hWnd, hWndInsertAfter, x, y, cx, cy, uFlags) -> HDWP
// Windows: Adds one SetWindowPos to a batch: the batch's handle back, or NULL (and the batch ended)
// on a bad window or no memory.
// w16: The same; the move is SetWindowPos's when EndDeferWindowPos makes it.
static int api_DeferWindowPos(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    struct window_pos p = { .hwnd = w16_arg16(a), .after = w16_arg16(a) };
    p.x = (int16_t)w16_arg16(a);
    p.y = (int16_t)w16_arg16(a);
    p.cx = (int16_t)w16_arg16(a);
    p.cy = (int16_t)w16_arg16(a);
    p.flags = w16_arg16(a);
    struct dwp *d = dwp_get(h);
    w->cpu.r[R_AX].w = 0;
    if (!d || !w16_wnd_get(w, p.hwnd)) return 16;
    if (d->n == d->cap) {
        unsigned cap = d->cap ? d->cap * 2 : 4;
        struct window_pos *e = realloc(d->e, sizeof *e * cap);
        if (!e) return 16;
        d->e = e;
        d->cap = cap;
    }
    d->e[d->n++] = p;
    w->cpu.r[R_AX].w = h;
    return 16;
}

// EndDeferWindowPos(hWinPosInfo) -> BOOL
// Windows: Makes every move of a batch, then frees it.
// w16: The same, one after another in the order deferred; a window destroyed since is skipped.
static int api_EndDeferWindowPos(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct dwp *d = dwp_get(w16_arg16(a));
    w->cpu.r[R_AX].w = d != 0;
    if (!d) return 2;
    struct dwp batch = *d;
    *d = g_dwp[--g_ndwp];                        // off the list first: a move's messages may begin another
    for (unsigned i = 0; i < batch.n; i++) {
        struct w16_wnd *x = w16_wnd_get(w, batch.e[i].hwnd);
        if (x) set_window_pos(w, x, &batch.e[i]);
        if (w->cpu.fault) break;
    }
    free(batch.e);
    return 2;
}

// What CreateWindow and MoveWindow take off again (w16_frame_fit under the desktop's frame), so the
// client is the one asked for.
// AdjustWindowRect(lpRect, dwStyle, bMenu) -> void
// Windows: Grows a client rectangle by the frame, caption and menu bar a window of that style has:
// the window rectangle that gives that client area. Scroll bars are not counted.
// w16: The same, by Windows 3.1's measures; under toywm's frame (the Window frame setting) the
// client asked for is still the one the program gets.
static int api_AdjustWindowRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t p = w16_arg32(a), style = w16_arg32(a);
    uint16_t menu = w16_arg16(a);
    int16_t r[4];
    if (get_bytes(w, p, r, 8) < 0) return -1;
    int f = w16_border_of(style);
    int top = f + ((style & WS_CAPTION) == WS_CAPTION ? W16_CAPTION : 0) + (menu ? W16_MENU_H : 0);
    r[0] = (int16_t)(r[0] - f);
    r[1] = (int16_t)(r[1] - top);
    r[2] = (int16_t)(r[2] + f);
    r[3] = (int16_t)(r[3] + f);
    if (put_bytes(w, p, r, 8) < 0) return -1;
    w->cpu.r[R_AX].w = 1;
    return 10;
}

// --- the exports ------------------------------------------------------------------------

// InitApp(hInstance) -> BOOL
// Windows: Part of a program's start-up: sets up its message queue.
// w16: Answers TRUE: the queue is there from the start.
static int api_InitApp(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    w16_arg16(a);
    c->r[R_AX].w = 1;
    return 2;
}

// PostQuitMessage(nExitCode) -> void
// Windows: Asks the program's message loop to end: GetMessage then returns FALSE with the code.
// w16: The same; the code becomes w16's exit status.
static int api_PostQuitMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    pthread_mutex_lock(&w->lock);
    w->quit_posted = 1;
    w->quit_code = w16_arg16(a);
    pthread_cond_signal(&w->cond);
    pthread_mutex_unlock(&w->lock);
    return 2;
}

// GetClientRect(hWnd, lpRect) -> void
// Windows: A window's client area -- inside its frame, caption, menu bar and scroll bars -- as a
// rectangle from 0,0.
// w16: The same.
static int api_GetClientRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    uint32_t rc = w16_arg32(a);
    uint16_t r[4] = { 0, 0, x ? (uint16_t)x->cw : 0, x ? (uint16_t)x->ch : 0 };
    if (put_bytes(w, rc, r, sizeof r) < 0) return -1;
    return 6;
}

// BeginPaint(hWnd, lpPaint) -> HDC
// Windows: Starts painting a window in answer to WM_PAINT: a device context clipped to the part
// that needs it, the background erased with the class brush first unless the program does it.
// w16: The same; the window's background is erased (WM_ERASEBKGND) when it was invalidated asking
// for that.
static int api_BeginPaint(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    uint32_t lpps = w16_arg32(a);
    c->r[R_AX].w = 0;
    if (x) {
        begin_paint(w, x, lpps);
        w->painting++;
        c->r[R_AX].w = x->dc;
    }
    return 6;
}

// EndPaint(hWnd, lpPaint) -> void
// Windows: Ends the painting BeginPaint began.
// w16: The same. What was drawn shows on screen when the program next waits for a message, as one
// finished frame, so a window never shows half a repaint.
static int api_EndPaint(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    uint32_t lpps = w16_arg32(a);
    const uint8_t *ps = cpu16_ptr(c, (uint16_t)(lpps >> 16), (uint16_t)lpps, 2, 0);
    if (!ps) return -1;
    w16_gdi_give_dc(w, (uint16_t)(ps[0] | ps[1] << 8));   // the DC BeginPaint handed out
    if (w->painting > 0) w->painting--;
    // NOT the children again: those the invalid area covered were owed a paint by InvalidateRect and
    // BeginPaint, and what the parent draws after a child painted stays on top -- the Windows Tutorial
    // paints its pieces with UpdateWindow midway, then its callout over them.
    (void)x;
    c->r[R_AX].w = 1;
    return 6;
}

// MoveWindow(hWnd, X, Y, nWidth, nHeight, bRepaint) -> BOOL
// Windows: Moves and sizes a window -- a top-level one on the screen, a child in its parent --
// sending WM_MOVE and WM_SIZE.
// w16: The same. A top-level window's size is its toywm window's, frame included as the program
// counted it.
static int api_MoveWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return move_window(w, a);
}

// GetDC(hWnd) -> HDC
// Windows: A device context to draw in a window's client area outside WM_PAINT; GetDC(NULL) one for
// the whole screen.
// w16: The window's device context, its defaults restored -- or a second one while the first is still
// held, as Windows' cache gave; GetDC(NULL) one for the program's screen, which draws over its main
// window and its own popups (screen16.c) but not over other programs' windows.
static int api_GetDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    c->r[R_AX].w = h ? w16_gdi_take_dc(w, h) : w16_gdi_screen_dc(w);
    return 2;
}

// ReleaseDC(hWnd, hDC) -> int
// Windows: Gives back a device context GetDC lent.
// w16: The same, and 1: the window's own DC is free to hand out again, a second one deleted.
static int api_ReleaseDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    w16_arg16(a);
    w16_gdi_give_dc(w, w16_arg16(a));
    c->r[R_AX].w = 1;
    return 4;
}

// PeekMessage(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg) -> BOOL
// Windows: Looks for a message without waiting -- for a window, in a range -- taking it off the
// queue with PM_REMOVE; FALSE when there is none. Programs that animate while idle loop on it.
// w16: The same. A program that finds nothing in a tight poll gives up a millisecond each time, where
// Windows let other programs run; one that did work since the last empty answer does not.
static int api_PeekMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return peek_message(w, a);
}

// PostMessage(hWnd, Msg, wParam, lParam) -> BOOL
// Windows: Puts a message on a window's queue and returns at once.
// w16: The same, on the program's one queue.
static int api_PostMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    uint16_t h = w16_arg16(a), msg = w16_arg16(a), wp = w16_arg16(a);
    uint32_t lp = w16_arg32(a);
    w16_post_msg(w, h, msg, wp, lp);
    c->r[R_AX].w = 1;
    return 10;
}

// SendMessage(hWnd, Msg, wParam, lParam) -> LRESULT
// Windows: Calls a window's procedure with a message now and returns its answer.
// w16: The same, for the program's windows and w16's own controls inside them; a hook on
// WH_CALLWNDPROC hears it first.
static int api_SendMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    uint16_t h = w16_arg16(a), msg = w16_arg16(a), wp = w16_arg16(a);
    uint32_t lp = w16_arg32(a);
    set_result(c, w16_send(w, h, msg, wp, lp));
    return c->fault ? -1 : 10;
}

// A RECT a program passed, or NULL: 1 with it in r, 0 for NULL, -1 for a pointer outside its memory.
static int far_rect(struct w16 *w, uint32_t far, int16_t r[4]) {
    if (!(far >> 16)) return 0;
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 0);
    if (!p) return -1;
    memcpy(r, p, 8);
    return 1;
}

// ValidateRect(hWnd, lpRect) -> void
// Windows: Marks part of a window as painted -- all of it with no rectangle -- so no WM_PAINT comes
// for it.
// w16: The same: the rectangle comes out of the window's update region.
static int api_ValidateRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    int16_t r[4];
    int have = far_rect(w, w16_arg32(a), r);
    if (have < 0) return -1;
    w16_validate_rect(w, x, have ? r : 0);
    return 6;
}

// LoadString(hInstance, uID, lpBuffer, nBufferMax) -> int
// Windows: Copies a string from the module's string table resource -- in blocks of 16 -- into a
// buffer; the length copied.
// w16: The same.
static int api_LoadString(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return w16_user_loadstring(w, a);
}

// CreateWindowEx(dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam) -> HWND
// Windows: CreateWindow with an extended style -- a dialog's frame, a window kept on top, one that
// takes dropped files.
// w16: CreateWindow; no extended style changes what w16 draws yet.
static int api_CreateWindowEx(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg32(a);
    int r = create_window(w, a);
    return r < 0 ? r : 34;
}

// CallWindowProc(lpPrevWndFunc, hWnd, Msg, wParam, lParam) -> LRESULT
// Windows: Calls a window procedure by its address -- how a subclass passes a message on to the
// procedure it replaced.
// w16: The same; when the procedure is one of w16's own controls', the call lands in w16's C code,
// so a program can subclass an EDIT or a BUTTON.
static int api_CallWindowProc(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t fn = w16_arg32(a);
    uint16_t hwnd = w16_arg16(a), msg = w16_arg16(a), wp = w16_arg16(a);
    uint32_t lp = w16_arg32(a);
    set_result(&w->cpu, w16_call_wndproc(w, (uint16_t)(fn >> 16), (uint16_t)fn, hwnd, msg, wp, lp));
    return w->cpu.fault ? -1 : 14;
}

// GetClassInfo(hInstance, lpClassName, lpWndClass) -> BOOL
// Windows: Fills a WNDCLASS with what a registered class was registered with.
// w16: The same; for w16's own classes (BUTTON, EDIT, LISTBOX...) the procedure is one a program
// can call, so it can superclass them -- register its own class on top, passing messages on.
static int api_GetClassInfo(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t inst = w16_arg16(a);
    uint32_t cname = w16_arg32(a), out = w16_arg32(a);
    char *name = w16_class_name(w, cname);
    int k = name ? w16_class_find(w, name) : -1;
    free(name);
    w->cpu.r[R_AX].w = 0;
    if (k < 0) return w->cpu.fault ? -1 : 10;
    const struct w16_class *cl = &w->cls[k];
    uint32_t proc = cl->host ? w16_host_proc_far(w, k) : (uint32_t)cl->proc_sel << 16 | cl->proc_off;
    uint8_t wc[26] = { 0 };
    uint16_t v16;
    v16 = cl->style;       memcpy(wc, &v16, 2);
    memcpy(wc + 2, &proc, 4);
    v16 = cl->wnd_extra;   memcpy(wc + 8, &v16, 2);
    v16 = cl->host ? 0 : inst; memcpy(wc + 10, &v16, 2);
    v16 = cl->background;  memcpy(wc + 16, &v16, 2);
    memcpy(wc + 22, &cname, 4);                  // lpszClassName: the caller's own string
    if (put_bytes(w, out, wc, sizeof wc) < 0) return -1;
    w->cpu.r[R_AX].w = 1;
    return 10;
}

// CreateWindow(lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam) -> HWND
// Windows: Makes a window of a registered class: a top-level window or a child in another, with its
// style, place, size and menu, sending WM_GETMINMAXINFO, WM_NCCREATE, WM_NCCALCSIZE and WM_CREATE
// as it is made.
// w16: The same messages in the same order -- MFC programs depend on it. A top-level window is a
// toywm window with Windows 3.1's frame drawn by w16 (or toywm's own frame, by the Window frame
// setting); a child is drawn into it. A second top-level window is a toywm window of its own, framed
// as its style says; one the size of the screen (640 x 480) covers the whole of SaunaOS's, at the
// program's scale and centred on black, as Paintbrush's View Picture covered 3.1's.
static int api_CreateWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return create_window(w, a);
}

// A HIDDEN WINDOW KEEPS NO FOCUS: 3.1 moved it to the parent (none for a top-level window, until the
// window activated next takes it), so a button clicked before its popup was hidden is not focused
// when the popup is shown again (the Windows Tutorial's Continue, reused page after page).
static void focus_off_hidden(struct w16 *w, struct w16_wnd *x) {
    pthread_mutex_lock(&w->lock);
    int in = x->visible && w->focus && (w->focus == x->hwnd || w16_wnd_is_child(w, x->hwnd, w->focus));
    uint16_t to = x->kind == W16_K_CHILD ? x->parent : 0;
    pthread_mutex_unlock(&w->lock);
    if (in) w16_set_focus(w, to);
}

// ShowWindow's work, for w16's own C too: the window's visibility before it, or -1 on a fault.
int w16_show_window(struct w16 *w, struct w16_wnd *x, uint16_t cmd) {
    struct cpu16 *c = &w->cpu;
    int show = cmd != 0;
    c->r[R_AX].w = 0;
    if (x == &w->win) {
        // SW_SHOWMINIMIZED, SW_MINIMIZE and SW_SHOWMINNOACTIVE; SW_MAXIMIZE;
        // SW_RESTORE -- toywm's to do, as the frame's buttons are.
        // A window toywm cannot size is maximized by w16 itself (main_maximize()).
        if (cmd == 2 || cmd == 6 || cmd == 7) w16_task_post_arg(w, W16_POST_SYSCMD, SC_MINIMIZE);
        else if (cmd == 3 && !(x->style & WS_THICKFRAME)) main_maximize(w, 1);
        else if (cmd == 3) w16_task_post_arg(w, W16_POST_SYSCMD, SC_MAXIMIZE);
        else if ((cmd == 1 || cmd == 9) && x->self_max) main_maximize(w, 0);
        else if (cmd == 9) w16_task_post_arg(w, W16_POST_SYSCMD, SC_RESTORE);
    }
    if (x->kind == W16_K_CHILD && w16_child_framed(x)) {
        // A captioned child minimized, maximized or put back as its control menu would do it; showing
        // one minimized or maximized puts it back first (SW_SHOWNORMAL, SW_RESTORE).
        unsigned sc = cmd == 2 || cmd == 6 || cmd == 7 ? SC_MINIMIZE : cmd == 3 ? SC_MAXIMIZE
                      : (cmd == 1 || cmd == 9) && (x->iconic || x->maximized) ? SC_RESTORE : 0;
        uint16_t h = x->hwnd;
        if (sc) {
            if (!x->visible) {
                pthread_mutex_lock(&w->lock);
                x->visible = 1;
                x->style |= WS_VISIBLE;
                pthread_mutex_unlock(&w->lock);
                c->r[R_AX].w = 0;
            } else {
                c->r[R_AX].w = 1;
            }
            w16_child_state(w, x, sc);
            if ((x = w16_wnd_get(w, h))) w16_invalidate(w, x, 1);
            return c->fault ? -1 : (int)c->r[R_AX].w;
        }
    }
    if (x->popup && w16_popup_framed(x)) {
        // The same for a framed popup, whether or not it is shown: the Windows Tutorial hides its
        // maximized Write, then SW_SHOWNORMALs it and reads GetWindowRect -- 3.1's normal rect.
        unsigned sc = cmd == 2 || cmd == 6 || cmd == 7 ? SC_MINIMIZE : cmd == 3 ? SC_MAXIMIZE
                      : (cmd == 1 || cmd == 9) && (x->iconic || x->maximized) ? SC_RESTORE : 0;
        uint16_t h = x->hwnd;
        if (sc) popup_state(w, x, sc);
        if (!(x = w16_wnd_get(w, h))) return c->fault ? -1 : (int)c->r[R_AX].w;
    }
    // A DIALOG IS SHOWN AND HIDDEN AS A POPUP IS, its toywm window with it: the Windows Tutorial hides
    // its Open dialog and paints a photograph of it, with its tips over it, on its own window.
    int own_window = x->popup || x->kind == W16_K_DIALOG;
    if (own_window && show) {                    // its toywm window opens on its first show
        c->r[R_AX].w = (uint16_t)x->visible;
        int was = x->visible;
        popup_show(w, x);
        // Shown already, SW_SHOW, SW_SHOWNORMAL, SW_SHOWMAXIMIZED and SW_RESTORE still ACTIVATE it, as
        // 3.1's did: the Windows Tutorial gives Write the focus back so after each page.
        if (was && (cmd == 1 || cmd == 3 || cmd == 5 || cmd == 9)) w16_task_post_arg(w, W16_POST_ACTIVATE, x->hwnd);
        return c->fault ? -1 : (int)c->r[R_AX].w;
    }
    if (!show) focus_off_hidden(w, x);
    if (own_window && !show) {                   // hidden: its toywm window goes until it is shown again
        pthread_mutex_lock(&w->lock);
        c->r[R_AX].w = (uint16_t)x->visible;
        int was = x->visible;
        x->visible = 0;
        x->style &= ~WS_VISIBLE;
        if (was) x->opened = 0;
        pthread_mutex_unlock(&w->lock);
        if (was) w16_task_post_arg(w, W16_POST_DLG_HIDE, x->hwnd);
        return c->fault ? -1 : (int)c->r[R_AX].w;
    }
    pthread_mutex_lock(&w->lock);
    c->r[R_AX].w = (uint16_t)x->visible;
    int was = x->visible;
    x->visible = show;
    if (show) x->style |= WS_VISIBLE;
    else x->style &= ~WS_VISIBLE;
    pthread_mutex_unlock(&w->lock);
    if (show) sized_on_show(w, x);
    if (show) w16_invalidate(w, x, 1);
    else if (was && x->kind == W16_K_CHILD) w16_invalidate(w, w16_wnd_get(w, x->parent), 1);
    if (x == &w->win) w16_task_post(w, W16_POST_PAINT);
    return c->fault ? -1 : (int)c->r[R_AX].w;
}

// ShowWindow(hWnd, nCmdShow) -> BOOL
// Windows: Shows, hides, minimizes, maximizes or restores a window; whether it was visible.
// w16: The same. The main window is minimized and maximized through toywm, a second top-level window
// and a captioned child by w16 as their frame's buttons do it; a window that was sized while hidden
// hears its WM_SIZE as it is first shown.
static int api_ShowWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    uint16_t cmd = w16_arg16(a);
    int was = x ? w16_show_window(w, x, cmd) : 0;
    w->cpu.r[R_AX].w = (uint16_t)(was > 0);
    return w->cpu.fault ? -1 : 4;
}

// OpenIcon(hWnd) -> BOOL
// Windows: Restores a minimized window to its size and place -- SkiFree's way back to the copy
// already running, found by FindWindow.
// w16: The main window restored through toywm, as ShowWindow's SW_RESTORE; any other window is
// never minimized, so stays as it is.
static int api_OpenIcon(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    if (x == &w->win) w16_task_post_arg(w, W16_POST_SYSCMD, SC_RESTORE);
    w->cpu.r[R_AX].w = x != 0;
    return 2;
}

// DestroyWindow(hWnd) -> BOOL
// Windows: Destroys a window and its children, sending WM_DESTROY to each.
// w16: The same.
static int api_DestroyWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    if (x) w16_wnd_destroy(w, x);
    c->r[R_AX].w = x != 0;
    return 2;
}

// RegisterClass(lpWndClass) -> ATOM
// Windows: Registers a window class: its procedure, background brush, icon, cursor and extra bytes
// per window.
// w16: The same.
static int api_RegisterClass(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return register_class(w, a);
}

// DefWindowProc(hWnd, Msg, wParam, lParam) -> LRESULT
// Windows: What Windows does with a message the program does not handle: erases the background,
// draws the frame, runs the control menu, closes on WM_CLOSE, gives the cursor.
// w16: The same for what w16's windows do: WM_ERASEBKGND with the class brush, WM_SYSCOMMAND
// (minimize, maximize, restore, close), WM_CLOSE destroying the window, WM_SETTEXT and WM_GETTEXT
// for the caption, the class cursor, TRUE to WM_QUERYENDSESSION and WM_QUERYOPEN.
static int api_DefWindowProc(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    uint16_t msg = w16_arg16(a), wp = w16_arg16(a);
    uint32_t lp = w16_arg32(a);
    set_result(c, x ? w16_def_window_proc(w, x, msg, wp, lp) : 0);
    return 10;
}

// GetMessage(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax) -> BOOL
// Windows: Waits for the program's next message: posted messages and input first, WM_PAINT for a
// window that needs it when nothing else waits, WM_TIMER after that; FALSE for WM_QUIT.
// w16: The same. A mouse move still waiting is replaced by a newer one, so a slow program is not
// handed a backlog of old positions.
static int api_GetMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return get_message(w, a);
}

// TranslateMessage(lpMsg) -> BOOL
// Windows: Turns a key press into WM_CHAR with the character it types, by the keyboard layout.
// w16: Answers FALSE and does nothing: w16 posts WM_CHAR itself as each key arrives, with the
// character SaunaOS's keyboard layout gave it.
static int api_TranslateMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    w16_arg32(a);                            // WM_CHAR itself (see w16.c's on_key)
    c->r[R_AX].w = 0;
    return 4;
}

uint32_t w16_dispatch(struct w16 *w, const struct w16_msg *m) {
    if (m->message == WM_TIMER && m->lparam) {   // a TIMERPROC: called, not the window procedure
        uint32_t t = (uint32_t)w16_now_ms();
        w16_call_wndproc(w, (uint16_t)(m->lparam >> 16), (uint16_t)m->lparam, m->hwnd, m->message,
                         m->wparam, t);
        return 0;
    }
    return w16_send(w, m->hwnd, m->message, m->wparam, m->lparam);
}

// DispatchMessage(lpMsg) -> LONG
// Windows: Calls the window procedure a message is for; a WM_TIMER with a procedure calls that.
// w16: The same.
static int api_DispatchMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    uint8_t m[10];
    if (get_bytes(w, w16_arg32(a), m, sizeof m) < 0) return -1;
    struct w16_msg msg = { (uint16_t)(m[0] | m[1] << 8), (uint16_t)(m[2] | m[3] << 8),
                           (uint16_t)(m[4] | m[5] << 8),
                           (uint32_t)(m[6] | m[7] << 8 | m[8] << 16 | (uint32_t)m[9] << 24), 0 };
    set_result(c, w16_dispatch(w, &msg));
    return 4;
}

// UpdateWindow(hwnd): its WM_PAINT now, then its children's
static void update(struct w16 *w, struct w16_wnd *x, int depth) {
    if (!x || depth > 32) return;
    uint16_t h = x->hwnd;
    if (x->inval && w16_wnd_shown(w, x)) w16_send(w, h, WM_PAINT, 0, 0);
    int n;
    struct w16_wnd **kids = w16_wnd_children(w, h, &n);
    for (int i = 0; kids && i < n; i++) update(w, kids[i], depth + 1);
    free(kids);
}

// UpdateWindow(hWnd) -> void
// Windows: Sends WM_PAINT now, rather than when the program next waits, if the window needs
// painting.
// w16: The same, then its children's.
static int api_UpdateWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    update(w, w16_wnd_get(w, w16_arg16(a)), 0);
    return 2;
}

#define RDW_INVALIDATE  0x0001
#define RDW_ERASE       0x0004
#define RDW_VALIDATE    0x0008
#define RDW_UPDATENOW   0x0100
#define RDW_ERASENOW    0x0200

// RedrawWindow(hWnd, lprcUpdate, hrgnUpdate, fuRedraw) -> BOOL
// Windows: InvalidateRect, ValidateRect and UpdateWindow in one: a rectangle, a region or the whole
// client area (when both are NULL) marked as needing paint (RDW_INVALIDATE, erased with RDW_ERASE)
// or as painted (RDW_VALIDATE), then painted at once with RDW_UPDATENOW or RDW_ERASENOW.
// w16: The same; the frame flags draw nothing more, w16 draws a window's frame itself.
static int api_RedrawWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    int16_t r[4];
    int have = far_rect(w, w16_arg32(a), r);
    uint16_t hrgn = w16_arg16(a), flags = w16_arg16(a);
    if (have < 0) return -1;
    w->cpu.r[R_AX].w = 1;
    if (!x) return 10;                               // the desktop: SaunaOS's, not the program's
    struct urgn g;
    urgn_init(&g);
    if (have) {
        if (r[2] > r[0] && r[3] > r[1]) urgn_set_rect(&g, r[0], r[1], r[2] - r[0], r[3] - r[1]);
    } else if (hrgn && w16_gdi_region_copy(w, hrgn, &g) < 0) {
        urgn_free(&g);
    }
    int whole = !have && !hrgn;
    if (flags & RDW_INVALIDATE) {
        if (whole) w16_invalidate(w, x, (flags & RDW_ERASE) != 0);
        for (int i = 0; i < g.n; i++)
            w16_invalidate_rect(w, x, g.r[i].x, g.r[i].y, g.r[i].x + g.r[i].w, g.r[i].y + g.r[i].h,
                                (flags & RDW_ERASE) != 0);
    } else if (flags & RDW_VALIDATE) {
        if (whole) w16_validate_rect(w, x, 0);
        for (int i = 0; i < g.n; i++) {
            int16_t rc[4] = { (int16_t)g.r[i].x, (int16_t)g.r[i].y, (int16_t)(g.r[i].x + g.r[i].w),
                              (int16_t)(g.r[i].y + g.r[i].h) };
            w16_validate_rect(w, x, rc);
        }
    }
    urgn_free(&g);
    if (flags & (RDW_UPDATENOW | RDW_ERASENOW)) update(w, x, 0);
    return 10;
}

// InvalidateRect(hWnd, lpRect, bErase) -> void
// Windows: Marks part of a window as needing paint -- all of it with no rectangle, erased first if
// asked -- so WM_PAINT comes for it; the parts accumulate into its update region.
// w16: The same, the children the rectangle covers owed a paint too.
static int api_InvalidateRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    int16_t r[4];
    int have = far_rect(w, w16_arg32(a), r);
    int erase = w16_arg16(a) != 0;
    if (have < 0) return -1;
    if (have) w16_invalidate_rect(w, x, r[0], r[1], r[2], r[3], erase);
    else w16_invalidate(w, x, erase);
    return 8;
}

// A cursor handle names Windows' cursor -- LoadCursor(NULL, IDC_*) is
// W16_CURSOR_BASE plus the IDC's low byte -- or is the program's own, a
// global block (w16_cursor_handle()); CURSOR_OWN is one whose resource
// could not be read, drawn as the arrow.
#define CURSOR_BASE W16_CURSOR_BASE
#define CURSOR_OWN  (CURSOR_BASE | 0xFF)

int w16_cursor_shape(uint16_t h) {
    if (!h) return WIN_CURSOR_NONE;
    int own = w16_cursor_index(h);
    if (own >= 0) return WIN_CURSOR_IMAGE(own);
    switch (h) {
    case CURSOR_BASE | 0x01: return WIN_CURSOR_TEXT;        // IDC_IBEAM
    case CURSOR_BASE | 0x02: return WIN_CURSOR_WAIT;        // IDC_WAIT
    case CURSOR_BASE | 0x03: return WIN_CURSOR_CROSSHAIR;   // IDC_CROSS
    case CURSOR_BASE | 0x80: case CURSOR_BASE | 0x86: return WIN_CURSOR_MOVE;   // IDC_SIZE, SIZEALL
    case CURSOR_BASE | 0x84: return WIN_CURSOR_RESIZE_H;    // IDC_SIZEWE
    case CURSOR_BASE | 0x85: return WIN_CURSOR_RESIZE_V;    // IDC_SIZENS
    default: return WIN_CURSOR_DEFAULT;
    }
}

// LoadCursor(hInstance, lpCursorName) -> HCURSOR
// LoadIcon(hInstance, lpIconName) -> HICON
// Windows: A cursor or an icon, from the module's resources or -- with hInstance NULL -- one of
// Windows' own (the arrow, the hourglass, IDI_APPLICATION...).
// w16: Windows' own cursors are SaunaOS's pointer shapes standing for them (arrow, I-beam,
// hourglass, cross, sizes); a program's own cursor resource is drawn as it is, its inverting
// pixels inverting what is under them, at the program's scale -- and its handle is a global block
// in 3.1's layout, whose bits a program may lock and rewrite. A cursor the module does not have is
// NULL, as on 3.1 -- SetCursor(NULL) then hides the pointer, which is how Sierra's SCI hides it to
// draw its own; one it has but w16 cannot read is drawn as the arrow. An icon from the program's
// resources is drawn as it is, its handle a block too; Windows' own icons are handles that draw
// nothing yet.
static int api_LoadCursor(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    uint16_t inst = w16_arg16(a);
    uint32_t name = w16_arg32(a);
    uint16_t own = 0;
    int absent = 0;
    if (inst) {
        char s[32] = "";
        if ((name >> 16) && cpu16_str(c, (uint16_t)(name >> 16), (uint16_t)name, s, sizeof s) < 0) return -1;
        const struct ne_module *m = w16_module_of(w, inst);
        uint16_t id = (name >> 16) ? 0 : (uint16_t)name;
        own = ordinal == 174 ? w16_icon_handle(w, m, id, s[0] ? s : 0) : w16_cursor_handle(w, m, id, s[0] ? s : 0);
        struct ne_resource r;
        absent = !own && m && ne_resource_find(m, 12, 0, id, s[0] ? s : 0, &r) < 0;   // RT_GROUP_CURSOR
    }
    if (ordinal == 174) c->r[R_AX].w = own ? own : (uint16_t)(0x4000 | ordinal);
    else if (!inst && !(name >> 16) && (name & 0xFF00) == 0x7F00) c->r[R_AX].w = (uint16_t)(CURSOR_BASE | (name & 0xFF));
    else c->r[R_AX].w = own ? own : absent ? 0 : CURSOR_OWN;
    return 6;
}

// GetSystemMetrics(nIndex) -> int
// Windows: Sizes of the screen and of Windows' parts: the screen's width and height, scroll bar and
// caption sizes, icon and cursor sizes...
// w16: Windows 3.1's values on a 640 x 480 VGA screen, the world a program is drawn in before any
// scaling; 0 for an index it does not know.
static int api_GetSystemMetrics(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    int16_t i = (int16_t)w16_arg16(a);
    // By index (SM_*): from SM_CXSCREEN to SM_CYFULLSCREEN, then SM_MOUSEPRESENT at 19 -- a
    // program told 0 there runs its keyboard interface (Write parks the pointer and never
    // sets the I-beam) -- the scroll bars again, the caption buttons (SM_CXSIZE),
    // the sizing border (SM_CXFRAME, W16_FRAME) and the double-click box at 36.
    static const int16_t m[] = { W16_SCREEN_W, W16_SCREEN_H, 17, 17, 20, 1, 1, 18, 18, 18, 18, 32, 32,
                                 32, 32, 18, W16_SCREEN_W, W16_SCREEN_H - 20, 0, 1, 17, 17, 0, 0, 0, 0, 0, 0,
                                 0, 0, 18, 18, W16_FRAME, W16_FRAME, 0, 0, 4, 4 };
    c->r[R_AX].w = (uint16_t)(i >= 0 && i < (int)(sizeof m / sizeof m[0]) ? m[i] : 0);
    return 2;
}

// EnableWindow(hWnd, bEnable) -> BOOL
// Windows: Enables or disables a window -- a disabled one takes no mouse or keys, a control greys;
// whether it was disabled.
// w16: The same; a control redraws greyed.
static int api_EnableWindow(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    int enable = w16_arg16(a) != 0;
    w->cpu.r[R_AX].w = 0;
    if (!x) return 4;
    pthread_mutex_lock(&w->lock);
    int was = (x->style & WS_DISABLED) != 0;
    if (enable) x->style &= ~WS_DISABLED;
    else x->style |= WS_DISABLED;
    pthread_mutex_unlock(&w->lock);
    w->cpu.r[R_AX].w = (uint16_t)was;
    if (was == enable) {
        if (!enable && (w->focus == x->hwnd || w16_wnd_is_child(w, x->hwnd, w->focus))) w16_set_focus(w, 0);
        w16_send(w, x->hwnd, WM_ENABLE, (uint16_t)enable, 0);
        if (x->kind == W16_K_CHILD) w16_invalidate(w, x, 1);
    }
    return 4;
}

// IsWindowEnabled(hWnd) -> BOOL
// Windows: Whether a window takes input.
// w16: The same.
static int api_IsWindowEnabled(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    w->cpu.r[R_AX].w = x && !(x->style & WS_DISABLED);
    return 2;
}

// GetWindowText(hWnd, lpString, nMaxCount) -> int
// Windows: A window's caption, or a control's text: WM_GETTEXT.
// w16: The same.
static int api_GetWindowText(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    uint16_t max = w16_arg16(a);
    w->cpu.r[R_AX].w = (uint16_t)w16_send(w, h, WM_GETTEXT, max, far);
    return w->cpu.fault ? -1 : 8;
}

// SetWindowText(hWnd, lpString) -> void
// Windows: Sets a window's caption or a control's text: WM_SETTEXT.
// w16: The same; a top-level window's caption shows in toywm's taskbar too.
static int api_SetWindowText(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    w16_send(w, h, WM_SETTEXT, 0, w16_arg32(a));
    return w->cpu.fault ? -1 : 6;
}

// GetWindowTextLength(hWnd) -> int
// Windows: The length of a window's text: WM_GETTEXTLENGTH.
// w16: The same.
static int api_GetWindowTextLength(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w->cpu.r[R_AX].w = (uint16_t)w16_send(w, w16_arg16(a), WM_GETTEXTLENGTH, 0, 0);
    return w->cpu.fault ? -1 : 2;
}

// Get/SetWindowWord and Get/SetWindowLong: a negative index is one of
// USER's own fields, a positive one the window's cbWndExtra bytes.
static uint32_t window_field(struct w16 *w, struct w16_wnd *x, int index, int bytes, int set, uint32_t v) {
    uint32_t old = 0;
    if (index >= 0) {
        unsigned extra = x->cls >= 0 && x->cls < w->ncls ? w->cls[x->cls].wnd_extra : 0;
        if (!x->extra || (unsigned)index + (unsigned)bytes > extra) return 0;
        memcpy(&old, x->extra + index, (size_t)bytes);
        if (set) memcpy(x->extra + index, &v, (size_t)bytes);
        return old;
    }
    switch (index) {
    case GWL_STYLE:
        old = x->style;
        if (set) {
            pthread_mutex_lock(&w->lock);
            x->style = v;
            pthread_mutex_unlock(&w->lock);
            if (x->kind == W16_K_CHILD) w16_wnd_set_geometry(w, x, x->x, x->y, x->w, x->h);
        }
        return old;
    case GWL_EXSTYLE:
        return 0;
    case GWL_WNDPROC: {
        // w16's own control answers its class's W16HOST far pointer, which
        // CallWindowProc (or a far call) takes back to the C procedure: a
        // program may subclass an EDIT and pass on what it does not handle.
        uint32_t host = x->cls >= 0 && x->cls < w->ncls && w->cls[x->cls].host ? w16_host_proc_far(w, x->cls) : 0;
        old = x->host ? host : (uint32_t)x->proc_sel << 16 | x->proc_off;
        if (set && host && v == host) {
            x->host = w->cls[x->cls].host;
        } else if (set) {
            x->host = 0;
            x->proc_sel = (uint16_t)(v >> 16);
            x->proc_off = (uint16_t)v;
        }
        return old;
    }
    case GWW_HINSTANCE:
        return x->inst;
    case GWW_HWNDPARENT:
        return x->parent;
    case GWW_ID:
        // A top-level window's is its MENU: Clock's No Title sets it to 0 to drop the menu bar, and
        // back to put it again (it never calls SetMenu).
        if (x->kind != W16_K_CHILD) {
            old = x->hmenu;
            if (set) w16_set_menu(w, x, (uint16_t)v);
            return old;
        }
        return x->id;
    default:
        return 0;
    }
}

// GetWindowWord(hWnd, nIndex) -> WORD
// SetWindowWord(hWnd, nIndex, wNewWord) -> WORD
// GetWindowLong(hWnd, nIndex) -> LONG
// SetWindowLong(hWnd, nIndex, dwNewLong) -> LONG
// Windows: Read or change a window's fields: a negative index is one of Windows' own -- its
// procedure (GWL_WNDPROC, how a window is subclassed), style, id, parent, instance -- a positive
// one the window's own extra bytes.
// w16: The same fields, and the window's extra bytes as its class asked for them.
static int api_GetWindowWord(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    int16_t index = (int16_t)w16_arg16(a);
    int set = ordinal == 134 || ordinal == 136, lng = ordinal == 135 || ordinal == 136;
    uint32_t v = set ? (lng ? w16_arg32(a) : w16_arg16(a)) : 0;
    set_result(&w->cpu, x ? window_field(w, x, index, lng ? 4 : 2, set, v) : 0);
    if (!lng) w->cpu.r[R_DX].w = 0;
    return 4 + (set ? (lng ? 4 : 2) : 0);
}

// RegisterWindowMessage(lpString) -> UINT
// Windows: A message number unique to a string, the same in every program that registers it -- how
// programs agree on a message, as the Find dialog's "commdlg_FindReplace".
// w16: The same, from the program's atom table.
static int api_RegisterWindowMessage(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char *s = dup_far(w, w16_arg32(a));
    if (!s) return -1;
    w->cpu.r[R_AX].w = w16_atom_add(w, s);
    free(s);
    return 4;
}

// GetParent(hWnd) -> HWND
// Windows: A child window's parent, or a top-level window's owner.
// w16: The same.
static int api_GetParent(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    w->cpu.r[R_AX].w = x ? x->parent : 0;
    return 2;
}

// IsChild(hWndParent, hWnd) -> BOOL
// Windows: Whether a window is a child -- at any depth -- of another.
// w16: The same.
static int api_IsChild(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t p = w16_arg16(a), h = w16_arg16(a);
    w->cpu.r[R_AX].w = (uint16_t)w16_wnd_is_child(w, p, h);
    return 4;
}

// GetKeyState(nVirtKey) -> int
// Windows: Whether a key was down when the message being handled was made (the high bit), and a
// toggle key's state (the low bit).
// w16: Shift, Ctrl and Alt as they were for the key message being handled, and the mouse buttons
// as they were for the last mouse message the program took -- how a drag loop learns the button is
// still held while its queue is empty (Write's selection). Any other key reads as up, and no toggle
// is kept.
static int api_GetKeyState(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t vk = w16_arg16(a);
    unsigned m = w->key_mods, b = w->mouse_keys;
    int down = (vk == VK_SHIFT && (m & KEY_MOD_SHIFT)) || (vk == VK_CONTROL && (m & KEY_MOD_CTRL)) ||
               (vk == 0x12 && (m & KEY_MOD_ALT)) ||
               (vk == 0x01 && (b & MK_LBUTTON)) || (vk == 0x02 && (b & MK_RBUTTON)) ||
               (vk == 0x04 && (b & MK_MBUTTON));
    w->cpu.r[R_AX].w = down ? 0x8000 : 0;
    return 2;
}

// GetAsyncKeyState(vKey) -> int
// Windows: Whether a key is down at this moment (the high bit), and whether it was pressed since the
// last call (the low bit) -- not as of the message being handled, as GetKeyState answers.
// w16: GetKeyState's answer: Shift, Ctrl and Alt as of the key message handled, the mouse buttons
// as of the last mouse message taken -- which is as late as w16 knows them (Clock asks for the left
// button while its title-less window is dragged). The low bit is never set.
static int api_GetAsyncKeyState(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    return api_GetKeyState(w, ordinal, a);
}

// GetDialogBaseUnits() -> DWORD
// Windows: The System font's average character width (low word) and height (high word): what a
// dialog unit is made of, a quarter of the width and an eighth of the height.
// w16: Windows 3.11's at VGA, 8 by 16 -- the units its dialogs are laid out in (dlgwin16.c).
static int api_GetDialogBaseUnits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    (void)a;
    int bx, by;
    w16_dlg_units(&bx, &by);
    w->cpu.r[R_AX].w = (uint16_t)bx;
    w->cpu.r[R_DX].w = (uint16_t)by;
    return 0;
}

// GetDlgCtrlID(hWnd) -> int
// Windows: A child window's id.
// w16: The same.
static int api_GetDlgCtrlID(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_wnd *x = w16_wnd_get(w, w16_arg16(a));
    w->cpu.r[R_AX].w = x ? x->id : 0;
    return 2;
}

const struct w16_api g_user_api[] = {
    { 5, api_InitApp },
    { 6, api_PostQuitMessage },
    { 33, api_GetClientRect },
    { 34, api_EnableWindow },
    { 35, api_IsWindowEnabled },
    { 36, api_GetWindowText },
    { 37, api_SetWindowText },
    { 38, api_GetWindowTextLength },
    { 39, api_BeginPaint },
    { 40, api_EndPaint },
    { 41, api_CreateWindow },
    { 42, api_ShowWindow },
    { 44, api_OpenIcon },
    { 46, api_GetParent },
    { 48, api_IsChild },
    { 53, api_DestroyWindow },
    { 56, api_MoveWindow },
    { 57, api_RegisterClass },
    { 66, api_GetDC },
    { 68, api_ReleaseDC },
    { 102, api_AdjustWindowRect },
    { 106, api_GetKeyState },
    { 107, api_DefWindowProc },
    { 108, api_GetMessage },
    { 109, api_PeekMessage },
    { 110, api_PostMessage },
    { 111, api_SendMessage },
    { 113, api_TranslateMessage },
    { 114, api_DispatchMessage },
    { 118, api_RegisterWindowMessage },
    { 122, api_CallWindowProc },
    { 124, api_UpdateWindow },
    { 125, api_InvalidateRect },
    { 127, api_ValidateRect },
    { 133, api_GetWindowWord },
    { 134, api_GetWindowWord },
    { 135, api_GetWindowWord },
    { 136, api_GetWindowWord },
    { 173, api_LoadCursor },
    { 174, api_LoadCursor },
    { 176, api_LoadString },
    { 179, api_GetSystemMetrics },
    { 232, api_SetWindowPos },
    { 243, api_GetDialogBaseUnits },
    { 249, api_GetAsyncKeyState },
    { 259, api_BeginDeferWindowPos },
    { 260, api_DeferWindowPos },
    { 261, api_EndDeferWindowPos },
    { 277, api_GetDlgCtrlID },
    { 290, api_RedrawWindow },
    { 331, api_EnableHardwareInput },
    { 334, api_GetQueueStatus },
    { 403, api_UnregisterClass },
    { 404, api_GetClassInfo },
    { 452, api_CreateWindowEx },
};
const unsigned g_user_api_n = sizeof g_user_api / sizeof g_user_api[0];

int w16_user(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    int r = w16_api_call(g_dialog_api, g_dialog_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_menu_api, g_menu_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_scroll_api, g_scroll_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_clip_api, g_clip_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_sysparam_api, g_sysparam_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_mdi_api, g_mdi_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_api_call(g_icon_api, g_icon_api_n, w, ordinal, a);
    if (r != -2) return r;
    r = w16_user_misc(w, ordinal, a);
    if (r != -2) return r;
    return w16_api_call(g_user_api, sizeof g_user_api / sizeof g_user_api[0], w, ordinal, a);
}
