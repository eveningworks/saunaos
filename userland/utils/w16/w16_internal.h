// w16_internal.h -- what w16's parts share (docs/design/w16-design.md). Split by
// concern, as userland/apps/system/toywm/ is:
//   ne.c, ne_info.c   read the NE file; `--info`
//   cpu16.c           the 16-bit CPU
//   task16.c          load the program, its thread, the message queue,
//                     and the dispatch of its imports
//   kernel16.c        KERNEL (and INT 21h), user16.c USER, gdi16.c GDI
//   usermisc16.c      USER's rectangles, timers, capture, wsprintf
//   mem16.c           KERNEL's global and local heaps
//   lin16.c           the linear arena every selector's memory comes from
//   dpmi16.c          INT 31h, DPMI: descriptors and linear memory (Win386 programs)
//   io16.c            IN and OUT: the CMOS clock, the PIT, VGA status; other ports empty
//   res16.c           resources: FindResource, LoadResource, LoadString
//   blit16.c          GDI's pixel work: raster ops, lines, DIBs
//   frame16.c         the Windows 3.1 caption and frame (main thread)
//   menu16.c          a 3.1 popup menu; the control menu is its first
//   msgbox16.c        a 3.1 message box; the Application Error is its first
//   wnd16.c           the window tree: every HWND, its place, its painting
//   ctl16.c           the BUTTON and STATIC classes, and how a control draws
//   edit16.c          the EDIT class
//   scroll16.c        a window's scroll bars
//   dialog16.c        DialogBox, CreateDialog and the dialog manager,
//                     MessageBox (task thread)
//   dlgwin16.c        a dialog's own toywm window: its 3.1 frame (main thread)
//   barmode16.c       the one menu bar open or lit, and 3.1's menu-bar mode (main thread)
//   module16.c        binding an image to Windows' modules; a program's own
//                     DLLs (LoadLibrary, GetProcAddress)
//   ddeml16.c         DDEML, mmsystem16.c MMSYSTEM: stand-ins (no peer, no wave device)
//   font16.c          what an HFONT is: 3.11's bitmap fonts, TrueType faces, stand-ins
//   clip16.c          the clipboard, on SaunaOS's
//   meta16.c          metafiles: PlayMetaFile, an OLE object's picture
//   ole16.c           OLECLI's objects, and SHELL's registration database
//
// TWO THREADS. The program -- interpreter, message loop, GDI -- runs on
// the TASK thread, so a modal loop inside a window procedure simply
// blocks there. The uapp MAIN thread owns the toywm windows: it draws the
// frames, copies the client pixels, and turns input into messages. They
// meet in `struct w16` under `lock`: the queue, the windows' geometry and
// their client buffers. The task tells the main thread to repaint with
// uapp_post(), the one toolkit call a worker may make.
//
// EVERY PIXEL OF A CLIENT AREA IS PAINTED ON THE TASK THREAD -- the
// program's own windows and w16's controls alike, each into its top-level
// window's buffer, as Windows painted a child into its parent's screen
// area. The main thread only copies that buffer and draws the frame round
// it, so it never reads the program's memory, which the task may be
// moving.
#ifndef W16_INTERNAL_H
#define W16_INTERNAL_H

#include <pthread.h>
#include <stdint.h>

#include "cpu16.h"
#include "dosfs16.h"
#include "lin16.h"
#include "dpmi16.h"
#include "ne.h"
#include "w16_names.h"
#include "base/urgn.h"

struct uapp;

void ne_print_info(const struct ne_module *m);

// --- Win16 constants this layer uses -------------------------------------

#define WM_CREATE        0x0001
#define WM_DESTROY       0x0002
#define WM_MOVE          0x0003
#define WM_SIZE          0x0005
#define WM_ACTIVATE      0x0006
#define WM_SETFOCUS      0x0007
#define WM_KILLFOCUS     0x0008
#define WM_ENABLE        0x000A
#define WM_SETREDRAW     0x000B
#define WM_SETTEXT       0x000C
#define WM_SYSCOLORCHANGE 0x0015
#define WM_GETTEXT       0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_PAINT         0x000F
#define WM_CLOSE         0x0010
#define WM_QUIT          0x0012
#define WM_ERASEBKGND    0x0014
#define WM_SHOWWINDOW    0x0018
#define WM_CTLCOLOR      0x0019
#define CTLCOLOR_DLG     4                // WM_CTLCOLOR's lParam high word: the dialog's own background
#define WM_SETCURSOR     0x0020
#define WM_MOUSEACTIVATE 0x0021
#define WM_SETFONT       0x0030
#define WM_GETFONT       0x0031
#define WM_NCCREATE      0x0081
#define WM_NCDESTROY     0x0082
#define WM_NCCALCSIZE    0x0083
#define WM_NCHITTEST     0x0084
#define WM_NCPAINT       0x0085
#define WM_NCACTIVATE    0x0086
#define WM_GETDLGCODE    0x0087
#define WM_NCLBUTTONDOWN 0x00A1
#define WM_KEYDOWN       0x0100
#define WM_KEYUP         0x0101
#define WM_CHAR          0x0102
#define WM_SYSKEYDOWN    0x0104
#define WM_SYSKEYUP      0x0105
#define WM_SYSCHAR       0x0106
#define WM_INITDIALOG    0x0110
#define WM_COMMAND       0x0111
#define WM_SYSCOMMAND    0x0112
#define WM_TIMER         0x0113
#define WM_HSCROLL       0x0114
#define WM_VSCROLL       0x0115
#define WM_MOUSEMOVE     0x0200
#define MK_LBUTTON       0x0001   // a mouse message's wParam: the buttons held
#define MK_RBUTTON       0x0002
#define MK_MBUTTON       0x0010
#define WM_LBUTTONDOWN   0x0201
#define WM_LBUTTONUP     0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN   0x0204
#define WM_RBUTTONUP     0x0205
#define WM_CUT           0x0300
#define WM_COPY          0x0301
#define WM_PASTE         0x0302
#define WM_CLEAR         0x0303
#define WM_UNDO          0x0304
#define WM_RENDERFORMAT  0x0305
#define WM_RENDERALLFORMATS 0x0306
#define WM_USER          0x0400
// w16's own, never a program's: the main thread asks the task to open
// menu-bar title wParam (lParam 1: the first since none was open), and
// tells it a toywm window gained (wParam 1) or lost the focus, or that the
// person dragged a popup to a new place. Handled inside GetMessage, so the
// program never sees them.
#define W16_WM_MENUOPEN  0x7F01
#define W16_WM_ACTIVATE  0x7F02
#define W16_WM_MOVED     0x7F03
#define W16_WM_SIZED     0x7F04   // a framed popup the person resized: lparam its 1x height << 16 | width

// WM_SYSCOMMAND's wParam: what the frame, the control menu and Alt+Space
// ask, sent through the program so that it may refuse (DefWindowProc
// acts on them).
#define SC_SIZE          0xF000
#define SC_MOVE          0xF010
#define SC_MINIMIZE      0xF020
#define SC_MAXIMIZE      0xF030
#define SC_CLOSE         0xF060
#define SC_KEYMENU       0xF100
#define SC_RESTORE       0xF120

#define SIZE_RESTORED    0                        // WM_SIZE's wParam
#define SIZE_MAXIMIZED   2

#define WS_POPUP         0x80000000u
#define WS_CHILD         0x40000000u
#define WS_VISIBLE       0x10000000u
#define WS_CLIPCHILDREN  0x02000000u
#define WS_CLIPSIBLINGS  0x04000000u
#define WS_DISABLED      0x08000000u
#define WS_CAPTION       0x00C00000u
#define WS_BORDER        0x00800000u
#define WS_DLGFRAME      0x00400000u
#define WS_VSCROLL       0x00200000u
#define WS_HSCROLL       0x00100000u
#define WS_SYSMENU       0x00080000u
#define WS_THICKFRAME    0x00040000u
#define WS_GROUP         0x00020000u
#define WS_TABSTOP       0x00010000u
#define WS_MINIMIZEBOX   0x00020000u
#define WS_MAXIMIZEBOX   0x00010000u
#define DS_MODALFRAME    0x00000080u              // a dialog's thick (navy-banded) frame

// WM_GETDLGCODE's answers: what keys a control keeps from the dialog manager.
#define DLGC_WANTARROWS      0x0001
#define DLGC_WANTTAB         0x0002
#define DLGC_WANTALLKEYS     0x0004
#define DLGC_WANTMESSAGE     0x0004
#define DLGC_HASSETSEL       0x0008
#define DLGC_DEFPUSHBUTTON   0x0010
#define DLGC_UNDEFPUSHBUTTON 0x0020
#define DLGC_RADIOBUTTON     0x0040
#define DLGC_WANTCHARS       0x0080
#define DLGC_STATIC          0x0100
#define DLGC_BUTTON          0x2000

#define VK_SHIFT   0x10
#define VK_CONTROL 0x11
#define VK_MENU    0x12
#define VK_F4      0x73
#define VK_F10     0x79
#define KF_ALT     0x20000000u   // a key message's lParam: Alt was down (its context code)
#define WM_MENUCHAR 0x0120
#define VK_PRIOR   0x21
#define VK_NEXT    0x22
#define VK_END     0x23
#define VK_HOME    0x24
#define VK_LEFT    0x25
#define VK_UP      0x26
#define VK_RIGHT   0x27
#define VK_DOWN    0x28
#define VK_INSERT  0x2D
#define VK_DELETE  0x2E

#define W16_CW_USEDEFAULT ((int16_t)0x8000)
#define W16_SCREEN_W 640                         // the screen GetSystemMetrics reports
#define W16_SCREEN_H 480
#define W16_HWND         0x2001                   // the main window; wnd16.c numbers the rest
#define W16_DESKTOP      0x2000                   // GetDesktopWindow's
#define W16_SB           17                       // a scroll bar's width (SM_CXVSCROLL)

// --- the shared state ------------------------------------------------------

// A queued message. `mods` is the Shift/Ctrl/Alt state (KEY_MOD_*) as the
// main thread saw it with a key -- what GetKeyState answers while the
// program handles that message. Not part of a program's MSG.
struct w16_msg {
    uint16_t hwnd, message, wparam;
    uint32_t lparam;
    uint8_t mods;
};

// GDI HANDLES ARE 16-BIT WORDS, W16_GDI_BASE + 4 * slot (gdi16.c), so the
// handle space is the bound, mirrored: the slots past 0xFFFF have no
// handle to name them. The slots are allocated a block at a time and
// never move -- a `struct w16_gdiobj *` is held across a new object.
#define W16_GDI_BASE   0x6000
#define W16_GDI_SLOTS  ((0x10000 - W16_GDI_BASE) / 4)
#define W16_GDI_BLOCK  256

// A local-heap block, kept host-side (mem16.c).
struct w16_lblock {
    uint16_t off, size;
    uint8_t used;
};

// A GDI object (gdi16.c). A DC's drawing state lives in it; a bitmap's
// pixels are 32-bit, `mono` for a 1-bit one (black or white only).
enum { GDI_FREE, GDI_PEN, GDI_BRUSH, GDI_BITMAP, GDI_DC, GDI_FONT, GDI_REGION, GDI_PALETTE };
struct w16_gdiobj {
    uint8_t type;
    uint32_t color;               // pen, brush: a COLORREF
    uint16_t style, width;        // pen, brush; a hatched brush's HS_* is `width`
    struct urgn rg;               // region: its rectangles (lib/urgn)
    int bw, bh, mono;             // bitmap; a pattern brush's 8x8 in px (mono: 0 and 1)
    uint32_t *px;
    uint16_t in_dc;               // bitmap: the DC it is selected into
    struct w16_logfont *lf;       // font: what CreateFont asked for, allocated
    // DC
    uint16_t hwnd;                // a window's DC: it draws on that window's client area
    uint8_t screen;               // the display's DC before any window: answers, draws nothing;
                                  // 2: CreateDC's, which draws on the main window once there is one
    uint8_t owned;                // CreateDC's or CreateIC's: DeleteDC frees it, window or not
    uint8_t onscreen;             // GetDC(0)'s or CreateDC("DISPLAY")'s on the main window: screen
                                  // coordinates, and it draws over the program's popups (screen16.c)
    uint16_t bitmap, pen, brush, font;
    uint16_t palette;             // SelectPalette's logical palette: what a DIB_PAL_COLORS table indexes
    uint8_t taken, extra;         // a window DC: held by the program (GetDC, BeginPaint); a second one
    uint32_t text, bk;            // COLORREFs
    int bk_mode, rop2;
    uint16_t text_align;          // SetTextAlign's TA_* word
    int16_t cx, cy;               // the current position
    int16_t brush_ox, brush_oy;   // SetBrushOrg's: kept and answered, no brush is patterned yet
    // DC: its mapping (SetMapMode, Set{Window,Viewport}{Org,Ext}) -- a
    // logical point is (p - worg) * vext / wext + vorg in device pixels --
    // its clip rectangle in device pixels (IntersectClipRect, SelectClipRgn),
    // SetTextJustification's spaces, and SaveDC's copies of it all.
    int map_mode, stretch_mode, fill_mode;
    int16_t worg[2], wext[2], vorg[2], vext[2];
    int has_clip;
    int16_t clip[4];              // the clip's bounding box: what fill_target() bounds drawing by...
    struct urgn *cliprgn;         // ...and, when the clip is more than that box, its rectangles
    struct urgn *sysrgn;          // BeginPaint's: the update region, which nothing drawn leaves
    int16_t break_extra, break_count;
    struct w16_gdiobj *saved;     // SaveDC's stack, allocated
    int nsaved;
    int16_t dim[2];               // bitmap: SetBitmapDimension's, in 0.1 mm
    struct w16_wing *wing;        // bitmap: WinG's, its pixels the program's own (wing16.c); NULL not
};

// A WinG bitmap: an 8-bit DIB whose bytes the PROGRAM writes, in a global
// block, while GDI draws on the bitmap's px -- pulled into px before GDI
// looks, pushed back after each Windows call (wing16.c's top).
struct w16_wing {
    uint16_t bits;                // the global block: its handle is the selector the program writes through
    uint16_t hbm;                 // the bitmap's handle
    int topdown;                  // the rows run top-down (a negative biHeight)
    uint32_t stride;              // bytes a row, to 4
    uint32_t table[256];          // the colour table, as pixels
    int pulled;                   // px holds the bytes as of this call: a push is owed
    struct rev *rev;              // colour -> index, remembered; NULL until a push needs it
};

struct w16_timer {
    uint16_t hwnd, id;
    uint32_t proc;                // a TIMERPROC far pointer, or 0 for WM_TIMER to the window
    uint32_t interval_ms;
    uint64_t due_ms;
    int pending;                  // a WM_TIMER is queued and not yet retrieved
    int used;
};

struct w16;
struct w16_wnd;
// A window procedure written in C: a built-in class's (BUTTON, EDIT...)
// or the dialog manager's. Called on the task thread, as a program's is.
typedef uint32_t (*w16_wndproc)(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
// A dialog procedure written in C, for a dialog w16 builds (MessageBox,
// the common dialogs): nonzero when it handled the message, as a DLGPROC.
typedef int (*w16_dlgproc)(struct w16 *w, struct w16_wnd *d, uint16_t msg, uint16_t wp, uint32_t lp);

struct w16_class {
    char *name;                   // allocated
    uint16_t atom;                // what RegisterClass returned
    uint16_t proc_sel, proc_off;  // the program's window procedure...
    w16_wndproc host;             // ...or w16's own: a built-in class
    uint16_t background;          // an HBRUSH, or COLOR_* + 1
    uint16_t style;
    uint16_t wnd_extra;           // cbWndExtra: the bytes Get/SetWindowWord reach
    uint16_t cursor;              // hCursor, 0: the program sets the shape itself (SetCursor)
    uint16_t icon;                // hIcon
    uint16_t cls_extra;           // cbClsExtra: the bytes Get/SetClassWord reach...
    uint8_t *extra;               // ...allocated, zeroed
    char *menu;                   // lpszMenuName: its windows' menu, by name...
    uint16_t menu_id;             // ...or by number (an ordinal)
};

// A window: the program's main one (`g_w16.win`, whose RECT is the toywm
// window, frame16.c drawing the non-client part round its buffer), a
// dialog (a toywm window of its own, dlgwin16.c's), or a CHILD -- a
// program's or a control -- which has no surface of its own: it paints
// into its top-level window's buffer at its place, as on Windows.
enum w16_kind { W16_K_MAIN, W16_K_DIALOG, W16_K_CHILD };
struct uapp_window;
struct w16_prop { uint16_t atom, value; };   // SetProp's: the name as an atom

struct w16_wnd {
    int used;
    uint16_t hwnd;
    struct w16_prop *props;       // SetProp's, grown; freed with the window
    int nprops;
    unsigned order;               // its creation number: siblings' z-order and tab order
    int kind;                     // enum w16_kind
    int cls;                      // its class, an index into g_w16.cls
    uint32_t style;
    uint16_t parent;              // a child's parent; a dialog's owner
    uint16_t id;                  // a child's id (CreateWindow's hMenu)
    uint16_t inst;                // its hInstance: whose local heap an EDIT keeps its text in
    int x, y;                     // a child's place in its parent's client area
    int w, h;                     // the whole window, frame, border and scroll bars included
    int cw, ch;                   // the client area
    uint32_t *fb;                 // a top-level window's interior: client area and its scroll bars,
    int fbw, fbh;                 // fbw * fbh pixels, under `lock`
    // THE LAST COMPLETE FRAME, what the window shows: `fb` copied when the
    // program has painted all it owed (w16_gdi_flush) -- Wayland's commit.
    // The main thread draws this, never `fb`, which may be half painted.
    uint32_t *shown;
    int shw, shh;
    int visible;
    int transparent;              // a press goes through it to what is under (a label)
    int maximized;                // toywm's last proposal said so; under `lock`
    // A framed popup minimized (an icon with its title, at the foot of the program's screen, as 3.1
    // showed one) or maximized (the screen): the place and size Restore puts back.
    int iconic;
    int rest_x, rest_y, rest_w, rest_h;
    int self_max;                 // the main window maximized by w16 itself, toywm unable (user16.c)
    int need_size;                // an overlapped window's first WM_SIZE waits for its first show
    int inval, erase;             // a pending WM_PAINT, and whether it erases
    int upd_all;                  // ...of all the client area; else of `upd`, client pixels --
    struct urgn upd;              // InvalidateRect's rectangles less ValidateRect's, under `lock`
    char *text;                   // its title or label (WM_SETTEXT), allocated; an EDIT's is its own
    uint16_t proc_sel, proc_off;  // its window procedure: the class's until SetWindowLong
    w16_wndproc host;
    uint8_t *extra;               // cbWndExtra bytes, zeroed
    uint16_t dc;                  // its window DC, once one was asked for
    struct w16_sbar { int16_t min, max, pos; } sb[2];   // SB_HORZ, SB_VERT: WS_HSCROLL, WS_VSCROLL
    int keep_sb;                  // an empty range leaves its bars shown (LBS_DISABLENOSCROLL)
    void *ctl;                    // a built-in class's own state, freed with the window
    int destroyed;                // WM_DESTROY was sent
    uint16_t font;                // the HFONT a built-in control draws in (WM_SETFONT); 0 the System font
    int has_ctl_bg;               // its parent answered WM_CTLCOLOR before this paint...
    uint32_t ctl_bg;              // ...with this brush's colour, a pixel
    uint32_t ctl_fg;              // ...and set this text colour on the DC it was given, a pixel

    // A dialog's -- or a main window made from a DIALOG template (`dlg`),
    // the dialog manager's as much as a dialog's; the rest under `lock`.
    int dlg;
    uint32_t dlgproc;             // the program's DLGPROC, a far pointer...
    w16_dlgproc hostdlg;          // ...or w16's own
    void *dlgdata;                // w16's own dialog's state
    uint16_t focus;               // the control that last had the focus
    uint16_t defid;               // its default push button's id (DM_SETDEFID)
    int bx, by;                   // its base units: its template's FONT's, else 0 for the System font's
    int modal, ended;             // EndDialog was called (2: its window is gone)
    int16_t result;
    struct uapp_window *uwin;     // its toywm window (main thread's)
    int active;                   // its caption lit: DefWindowProc's WM_NCACTIVATE, as 3.1 drew it
    int menubar;                  // a top-level window has a menu bar (SetMenu); under `lock`
    int bar_rows;                 // the rows its bar wraps to (w16_frame_bar_fit), 0 or 1 one row
    uint16_t hmenu;               // ...that bar's HMENU, its own -- a second top-level window has one too
    // A second top-level window CreateWindow made beside the main one (W16_K_DIALOG's machinery: its
    // own buffer and toywm window, the class's procedure, no dialog manager): `opened` once its toywm
    // window was asked for; `fullscreen` when it covers the screen GetSystemMetrics reports, as
    // Paintbrush's View Picture does (main thread's).
    int popup, opened, fullscreen;
    // Its x, y are the program's -- CreateWindow's, its template's, a MoveWindow -- so toywm keeps
    // it there; 0 for w16's own boxes (MessageBox, the common dialogs), which toywm centres.
    int placed;
    struct w16_over *over;        // a popup's: what the program drew on the screen over it (screen16.c)
};

// What a program drew on the SCREEN over one of its popups, the whole window's size, under `lock`:
// pixels set (`on`) lie over what the popup paints, live and as last committed.
struct w16_over {
    int x, y, w, h;               // the popup's place and size when drawn on: either changed, it is dropped
    uint32_t *px, *spx;
    uint8_t *on, *son;
};

// A local heap (mem16.c): the program's, or a DLL's in its own DGROUP.
struct w16_lheap {
    struct w16_lblock *blk;                      // its blocks in address order, grown
    int n, cap;
    uint32_t end;                                // where it ends: it grows toward 64 KiB
    uint16_t *h;                                 // every moveable handle's entry
    int nh;
    uint8_t global;                              // in a global block (VB3's): grown by GlobalReAlloc
};

// A local heap LocalInit made in a global block, as VB3 makes them (mem16.c), found by its selector.
struct w16_segheap {
    uint16_t sel;
    struct w16_lheap heap;
};

// A program's own DLL, loaded (module16.c).
struct w16_dll {
    char name[16];                               // its module name, upper case
    char *path;                                  // the host file
    uint8_t *img;
    uint32_t size;
    struct ne_module ne;
    uint16_t seg_sel[NE_MAX_SEGMENTS + 1];
    uint16_t dgroup;                             // 0: it has no data segment
    uint16_t hinst;                              // its DGROUP, else its first segment
    struct w16_lheap heap;
    int refs;
    int broken;                                  // it failed to load: kept so it is not tried again
    int pending;                                 // bound at the program's load: LibEntry still to run
    int resonly;                                 // the display driver: for its resources, never run
};

struct w16 {
    const char *path;
    struct ne_module ne;
    struct cpu16 cpu;
    struct cpu16_desc *desc;
    uint16_t seg_sel[NE_MAX_SEGMENTS + 1];       // NE segment n -> its selector
    uint16_t dgroup, psp, sysdata;               // sysdata: what w16 hands the program
    uint8_t *sysmem;
    unsigned sys_top;                            // w16_sys_push()'s stack

    pthread_mutex_t lock;
    pthread_cond_t cond;                         // the task waits for messages on this
    struct w16_msg *q;                           // a ring, grown when full: w16_queue_room()
    unsigned qcap, qhead, qtail;
    int quit_posted;
    uint16_t quit_code;

    struct w16_class *cls;                       // registered classes, the built-in ones first
    int ncls, cls_cap;
    char **atoms;                                // the atom table: atom 0xC000 + i
    int natoms;
    struct w16_wnd win;                          // the main window
    struct w16_wnd **wnds;                       // wnd16.c: every other window, grown
    int nwnds;
    uint16_t focus;                              // the window with the keyboard focus; under `lock`
    uint16_t active_top;                         // the active top-level window, 3.1's hwndActive; under `lock`
    uint16_t want_active;                        // w16_activate()'s window toywm has yet to report; under `lock`
    uint64_t want_until;                         // ...until then (w16_now_ms), when its reports count again
    uint16_t menu_keys;                          // the top-level window whose menus have the keyboard
                                                 // (barmode16.c); under `lock`
    int menu_asks;                               // SC_KEYMENU asks posted, not yet heard; under `lock`
    int journal_keys;                            // played keys posted to the menus (W16_POST_KEY), not yet
                                                 // handled: the journal waits for them; under `lock`
    uint16_t menu_lit;                           // the bar SC_KEYMENU 0 asked lit, drawn so until heard
    int alt_alone, f10_alone;                    // DefWindowProc's: Alt or F10 down, nothing since (task)

    struct uapp *app;                            // the main thread's, once open
    int window_ready;                            // the first window exists (main waits)
    int task_done;
    int exit_code;
    int active;                                  // the toywm window has focus
    int pending_syscmd;                          // an SC_* asked before the window was up
    int pending_above;                           // W16_POST_ABOVE's arg + 1, asked before then
    char missing[64];                            // "USER.171 (WinHelp)": the call that is not there

    struct w16_lheap lheap;                      // the local heap of `dgroup` (mem16.c)
    struct w16_segheap *seg_heaps;               // heaps in global blocks, grown (mem16.c)
    int nseg_heaps, cap_seg_heaps;
    struct w16_dll **dlls;                       // module16.c: the program's own DLLs, grown
    int ndlls;
    struct { uint16_t sel; char name[16]; } *thunks;   // a Windows module's thunk selector each
    int nthunks;
    uint16_t bios_sel[17];                       // KERNEL's __0000H..__F000H (by segment >> 12), __0040H (16)
    uint8_t *bios_low;                           // the memory behind __0000H (and __0040H at +0x400), or 0
    uint16_t *res_sel;                           // a loaded resource's global block, by index;
    int res_cap;                                 // grown to the module's resources (res16.c)
    struct w16_gdiobj *gdi[W16_GDI_SLOTS / W16_GDI_BLOCK];   // gdi16.c: blocks, NULL until used
    int fb_dirty;                                // a window DC drew: post a repaint
    unsigned screen_draws;                       // ...counted, for a journal's pace (input16.c)
    int ptr_waiting, ptr_x, ptr_y;               // w16_post_pointer()'s, under `lock`
    // The program is CAUGHT UP: blocked for a message, or its last
    // PeekMessage found none. Under `lock`; w16.c's idle check reads it
    // with the queue, so a test's sync waits for the program itself.
    int waiting;
    uint16_t *wing;                              // wing16.c: every WinG bitmap's handle, grown
    int nwing, wing_cap, wing_pulled;            // ...and how many owe a push
    uint64_t committed_ms;                       // when w16_gdi_flush() last took a frame
    uint64_t asked_ms;                           // when the program last asked for a message (w16_gdi_busy_flush)
    uint64_t flash_ms;                           // when an inverting window-DC draw last ran (gdi16.c's hold_flash)
    int painting;                                // BeginPaint calls not yet ended: a window DC drawing is a repaint's
    struct w16_timer *timer;                     // set by the task, fired by the main thread;
    int ntimers, timer_cap;                      // grown, under `lock`
    uint16_t capture;                            // SetCapture's window, 0 none; under `lock`
    uint16_t cursor_now;                         // the HCURSOR shown: SetCursor's answer; under `lock`
    uint16_t sysmenu;                            // GetSystemMenu's: the items the PROGRAM added
    unsigned key_mods;                           // KEY_MOD_* of the key message being handled
    int16_t mouse_x, mouse_y;                    // the last mouse message's point, client coordinates
    uint16_t mouse_hwnd;                         // ...and the window it was for
    uint16_t mouse_keys;                         // ...and its MK_* buttons, GetKeyState's VK_LBUTTON
    // CreateCaret's caret (usermisc16.c), under `lock`: drawn over the window's last frame when it is
    // shown, never into the program's pixels, so nothing the program draws has to hide it first.
    struct {
        uint16_t hwnd;                           // its window, 0 when there is none
        int x, y, w, h;                          // client pixels of hwnd
        int hidden;                              // HideCaret's count: shown at 0 (it starts at 1)
        int grey;                                // hBitmap 1: every other pixel inverted
        uint32_t *bits;                          // a bitmap caret's pixels, XORed (w by h); else NULL
        unsigned blink_ms;                       // SetCaretBlinkTime's
        uint64_t since;                          // when it was last moved or shown: the blink's start
    } caret;
};

extern struct w16 g_w16;
#include <stdio.h>
extern int g_w16_input_off;                       // EnableHardwareInput(FALSE): presses and moves dropped
extern int g_w16_skip_missing;                    // --skip-missing or missing=zero: a call w16 lacks answers 0
extern uint8_t g_w16_dos_speed;                  // --cycles: a DOS program's speed (dos16.h's enum dos16_speed)
extern uint32_t g_w16_dos_cycles;                // ...and DOS16_SPEED_FIXED's count
extern int g_w16_jit_exec;                        // the sandbox kept prot_exec at the start: the JIT may come on
extern int g_w16_jit;                             // the `jit` setting, less --no-jit: translate 32-bit code
extern unsigned g_w16_jit_threshold;              // --jit-threshold N (0: the JIT's own)

// --- `--stats FILE` (stats16.c): where the time goes ---------------------------
#define W16_STATS_OWN "own code"                  // the program's own instructions
#define W16_STATS_INT "DOS/DPMI"                  // its INT 21h, 2Fh and 31h
#define W16_STATS_IDLE "idle"                     // a DOS program's machine waiting for the wall clock
#define W16_STATS_SCREEN "screen"                 // ...its picture taken and compared, each SHOT_MS
#define W16_STATS_SOUND "sound"                   // ...its millisecond of sound queued
int w16_stats_open(const char *path);             // 0, or -1 when FILE cannot be written
extern int g_w16_stats_on;
extern const char *g_w16_dos_keys;                 // --keys: typed into a DOS program (keyscript16.c)
extern uint64_t g_w16_dos_exit_ms;                 // --exit-after: the emulated ms its window closes at; 0 never
extern uint64_t g_w16_stats_pictures, g_w16_stats_emulated_ms;   // a DOS program's, kept by dosapp16.c:
extern uint64_t g_w16_stats_3d_swaps, g_w16_stats_3d_triangles;   // ...its 3D card's frames and drawing,
extern uint64_t g_w16_stats_3d_pixels, g_w16_stats_3d_draw_tsc;   // ...the TSC cycles drawing took,
extern uint64_t g_w16_stats_3d_table_pixels, g_w16_stats_3d_generic_pixels;   // ...its triangles' pixels, compiled or not,
extern uint64_t g_w16_stats_3d_wait_ns, g_w16_stats_3d_waits;     // ...the CPU thread's waits for it,
extern uint64_t g_w16_stats_3d_park_ns, g_w16_stats_3d_idle_ns;   // ...its thread parked at a retrace, idle,
extern uint64_t g_w16_stats_3d_frames[5], g_w16_stats_3d_busy[7]; // ...and dos16.h's frame histograms
extern uint64_t g_w16_stats_run_ns, g_w16_stats_slow_ms;          // ...the time its milliseconds took to run,
extern uint64_t g_w16_stats_cycles, g_w16_stats_idle;             // ...and their instructions, run and halted
// Max speed's pacing (dosapp16.c max_pace()): windows that lowered, raised or kept the count (waiting, or
// late already), and the times it fell so far behind that the lost time was let go, and how much.
extern uint64_t g_w16_stats_pace_down, g_w16_stats_pace_up, g_w16_stats_pace_kept, g_w16_stats_pace_late;
extern uint64_t g_w16_stats_let_go, g_w16_stats_let_go_ns;
// Its milliseconds by how long one took to run (up to 1, 5, 20, 100 ms, longer), and the longest: its time
// and where the program was as it began.
extern uint64_t g_w16_stats_ms_hist[5], g_w16_stats_ms_max_ns;
extern uint32_t g_w16_stats_ms_max_ip;
extern uint16_t g_w16_stats_ms_max_cs;
// Time is the named module's from here until the matching leave.
void w16_stats_enter(const char *name);
void w16_stats_leave(void);
void w16_stats_tick(struct cpu16 *c);             // rewrites FILE every few seconds
void w16_stats_close(struct cpu16 *c);
void w16_zeroed_write(FILE *f);                  // each call so answered, a W16_LAST_ZERO line each
extern FILE *g_w16_trace;                        // --trace FILE: each call into KERNEL/USER/GDI
extern const char *g_w16_trace_words;            // --trace-words: DGROUP words logged at each DispatchMessage
extern pthread_mutex_t g_w16_text_lock;          // ugfx's text is not thread-safe

// uapp_post() codes, task -> main.
#define W16_POST_PAINT 1
#define W16_POST_DONE  2
#define W16_POST_TITLE 3     // arg: a top-level window's hwnd -- its title changed
#define W16_POST_SYSCMD 4    // arg: the SC_* DefWindowProc carried out
#define W16_POST_FAULT  5    // the program stopped: show why, then end
#define W16_POST_SIZE   6    // MoveWindow resized the window: the surface follows
#define W16_POST_DLG_OPEN  7    // arg: a dialog's hwnd -- open its window
#define W16_POST_DLG_CLOSE 8    // arg: a dialog's hwnd -- close it, then the task frees it
#define W16_POST_DLG_PAINT 9    // arg: a dialog's hwnd -- redraw it
#define W16_POST_MENU_SHOW 10   // arg: its window << 16 | a menu-bar title -- the program has seen it open: show it
#define W16_POST_CURSOR    11   // arg: a WIN_CURSOR_* -- SetCursor: the pointer's shape now
#define W16_POST_POINTER   12   // SetCursorPos: w16_pointer_take() says where (one waits at most)
#define W16_POST_MOVE      13   // DefWindowProc took a press on the caption: the compositor runs the move;
                                // arg hwnd << 16 (0: the main window), | WIN_KBD_MOVE or _SIZE for the keyboard's
#define W16_POST_ABOVE     14   // arg: 1 or 0 -- SetWindowPos(HWND_TOPMOST / HWND_NOTOPMOST)
#define W16_POST_DLG_SIZE  15   // arg: a dialog's hwnd -- MoveWindow resized it: its window follows
#define W16_POST_TOP_OPEN  16   // the program made its main window: open the toplevel for it
#define W16_POST_DLG_HIDE  17   // arg: a popup's hwnd -- ShowWindow hid it: its window goes, the popup stays
#define W16_POST_CHILD_MENU 18  // arg: a captioned child's hwnd -- open its control menu (from the keyboard)
#define W16_POST_CHILD_BOX 19   // arg: a captioned child's hwnd -- open its control menu at its box (a press)
#define W16_POST_LAUNCH    20   // WinExec: start the program shell16.c holds (w16_launch_take()), answer w16_launch_done()
#define W16_POST_ACTIVATE  21   // arg: a top-level window's hwnd -- the program activated it: toywm brings it forward
#define W16_POST_KEYMENU   22   // arg: a top-level window's hwnd << 16 | W16_KEYMENU_* -- SC_KEYMENU's main-thread half
#define W16_POST_KEY       23   // arg: w16_played_key()'s -- a key a journal played while the menus had the keyboard
#define W16_KEYMENU_BAR    0xFF    // the bar's first title lit (Alt alone, F10)
#define W16_KEYMENU_BOX    0xFE    // the control menu (Alt+Space); a title's number drops that title

// --- task16.c --------------------------------------------------------------

// The program loaded, its command tail (what follows its name: a DOS
// command line, 126 characters at most) in its PSP.
int w16_load(struct w16 *w, const uint8_t *img, uint32_t size, const char *path, const char *tail);
// The module an hInstance names -- whose resources LoadBitmap and the rest
// read -- or NULL for 0 (Windows' own).
const struct ne_module *w16_module_of(struct w16 *w, uint16_t inst);
void *w16_task_main(void *arg);
void w16_post_msg(struct w16 *w, uint16_t hwnd, uint16_t msg, uint16_t wparam, uint32_t lparam);
// Room for one more queued message, the ring grown when it is full.
// Under `lock`. 0 when memory ran out (logged once): the post is lost,
// as one into a full queue was on Windows.
int w16_queue_room(struct w16 *w);
void w16_queue_drop_timer(struct w16 *w, uint16_t hwnd, uint16_t id);   // under `lock`
void w16_queue_drop_char(struct w16 *w, uint16_t hwnd);   // the char an accelerator's key made; under `lock`
// WH_JOURNALPLAYBACK's next event played when due (task thread, unlocked): 1 when one was, else 0 and
// *wait_ms the time until the next (0: none waiting).
int w16_journal_play(struct w16 *w, int *wait_ms);
void w16_journal_release(struct w16 *w);   // the presses and keys held while it played, queued now
void w16_post_msg_mods(struct w16 *w, uint16_t hwnd, uint16_t msg, uint16_t wparam, uint32_t lparam,
                       unsigned mods);
uint32_t w16_call_wndproc(struct w16 *w, uint16_t sel, uint16_t off, uint16_t hwnd,
                          uint16_t msg, uint16_t wparam, uint32_t lparam);
// A far PASCAL callback: `words` pushed first to last, entered with DS
// and AX the DGROUP; DX:AX back. The registers are the caller's again after.
uint32_t w16_call_far(struct w16 *w, uint16_t sel, uint16_t off, const uint16_t *words, unsigned n);
void w16_task_post(struct w16 *w, int code);     // uapp_post() once the main thread is up
int w16_task_post_arg(struct w16 *w, int code, int arg);   // 1 posted, 0 not (no loop yet, a full queue)
// The pointer to x, y in the main window, by the main thread. ONE MOVE WAITS AT MOST, the latest:
// a journal plays one every few ms, and a queue of them kept the main thread from its input.
void w16_post_pointer(struct w16 *w, int x, int y);
int w16_pointer_take(struct w16 *w, int *x, int *y);   // main thread: 0 when none waits
// Why the program stopped, filled by the task thread as it ends: the
// first line is the crash report's headline (set_abort_message()).
extern char g_w16_fault[1024];
extern char g_w16_fault_box[512];               // the same, as the Application Error box says it

// Pascal arguments, read FIRST TO LAST: the first was pushed first, so it
// sits highest, just under the byte count the function pops.
struct w16_args {
    struct cpu16 *c;
    unsigned pos;
};
uint16_t w16_arg16(struct w16_args *a);
uint32_t w16_arg32(struct w16_args *a);

// AN API IS A TABLE of ordinal -> handler, sorted by ordinal -- what a
// Wine .spec file says, here in C -- so each export is a named function
// (api_SetTimer) and a module grows by a row, not a case.
struct w16_api {
    uint16_t ordinal;
    int (*fn)(struct w16 *w, unsigned ordinal, struct w16_args *a);
};
extern const struct w16_api g_kernel_api[], g_kernel_mem_api[], g_kernel_res_api[], g_profile_api[],
                            g_user_api[], g_user_misc_api[], g_gdi_api[];
extern const unsigned g_kernel_api_n, g_kernel_mem_api_n, g_kernel_res_api_n, g_profile_api_n,
                      g_user_api_n, g_user_misc_api_n, g_gdi_api_n;
// Does w16 implement MODULE.ordinal? What `w16 --check` counts.
int w16_has(const char *module, unsigned ordinal);
// A STAND-IN's note: a call w16 answers without doing what Windows did (a
// beep that is silent, a printer that is not there), in the words the
// launcher shows as "Partly". NULL for a call w16 has in full, or lacks.
const char *w16_partly(const char *module, unsigned ordinal);

// The handler's result, or -2 when the table has no such ordinal.
int w16_api_call(const struct w16_api *t, unsigned n, struct w16 *w, unsigned ordinal,
                 struct w16_args *a);

// Each module's dispatcher: the bytes to pop, or -1 after naming the
// failure (cpu16_set_fault). `argbytes` is the generated table's.
int w16_kernel(struct w16 *w, unsigned ordinal, struct w16_args *a);
int w16_user(struct w16 *w, unsigned ordinal, struct w16_args *a);
int w16_gdi(struct w16 *w, unsigned ordinal, struct w16_args *a);
int w16_int(struct cpu16 *c, uint8_t n);
int w16_port_io(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val);   // IN/OUT (io16.c)

// Scratch in the sysdata segment for a structure w16 hands the program
// (a CREATESTRUCT, a PAINTSTRUCT): `len` zeroed bytes, their offset.
// Pushed and popped like a stack, as the calls that use them nest.
uint16_t w16_sys_push(struct w16 *w, unsigned len);
void w16_sys_pop(struct w16 *w, uint16_t at);

// --- user16.c / gdi16.c ------------------------------------------------------

#define COLOR_GRAYTEXT 17
uint32_t w16_syscolor(unsigned index);            // COLOR_* -> ugfx colour
void w16_syscolor_set(unsigned index, uint32_t rgb);   // SetSysColors', for the run
uint32_t w16_brush_color(uint16_t brush);
// A window's DC, its state reset -- BeginPaint's and GetDC's.
uint16_t w16_gdi_window_dc(struct w16 *w, uint16_t hwnd);
// GetDC(NULL): the main window's once there is one, else the display's.
uint16_t w16_gdi_screen_dc(struct w16 *w);
// What the windows drew, made the frame they show (each top-level's `shown`)
// and a repaint posted -- when nothing more is owed a WM_PAINT. Takes `lock`.
void w16_gdi_flush(struct w16 *w);
// The frame a top-level window shows: its last complete one, else (none
// yet) its buffer as it is. Under `lock`.
const uint32_t *w16_shown(const struct w16_wnd *x, int *w, int *h);
void w16_gdi_busy_flush(struct w16 *w);          // the CPU's tick: a busy program's drawing shown anyway
void w16_gdi_forget_window(struct w16 *w, uint16_t hwnd);   // its DC goes with it
// A bitmap made from a packed DIB (header, palette, bits): LoadBitmap's. 0 when malformed.
uint16_t w16_gdi_bitmap_of_dib(struct w16 *w, const uint8_t *dib, uint32_t len);
// A bitmap made from a device-dependent one as a program stores it (a
// Bitmap16: BITMAP's fields, perhaps its bits pointer, the bits) -- mono,
// the VGA's 4 planes or 24 bits. 0 for any other kind or a short one.
uint16_t w16_gdi_bitmap_of_ddb(struct w16 *w, const uint8_t *p, uint32_t len);
// A brush handle's colour as a pixel (stock, COLOR_*+1 or created); fill
// a client rectangle with it -- USER's FillRect and WM_ERASEBKGND.
uint32_t w16_brush_px(struct w16 *w, uint16_t brush);
void w16_gdi_fill(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, uint16_t brush);
void w16_gdi_invert(struct w16 *w, uint16_t hdc, int l, int t, int r, int b);   // InvertRect's
// A bitmap's pixels as screen colours (a mono one's 1s white), malloc'd; 0 when `h` is none.
uint32_t *w16_gdi_bitmap_copy(struct w16 *w, uint16_t h, int *bw, int *bh);
// For recording a metafile (meta16.c): an object's GDI_* kind, GetObject's description of it (its
// bytes), a rectangle of what a DC draws on and a pattern brush's 8x8, each as a malloc'd packed 24-bit
// DIB in the colours the program asked for, and a palette's entries (DEFAULT_PALETTE's for a stock one).
int w16_gdi_kind(struct w16 *w, uint16_t h);
unsigned w16_gdi_describe(struct w16 *w, uint16_t h, uint8_t buf[50]);
uint8_t *w16_gdi_dc_dib(struct w16 *w, uint16_t hdc, int x, int y, int cw, int ch, uint32_t *len);
uint8_t *w16_gdi_brush_dib(struct w16 *w, uint16_t h, uint32_t *len);
const uint32_t *w16_gdi_palette_entries(struct w16 *w, uint16_t h, int *n);
// meta16.c's recording: whether a DC is a metafile's; a GDI call recorded when its first argument is one
// (its argument bytes, or -2 when it is not recorded and runs as usual); an object deleted, which a
// metafile holding it records; SelectPalette and RealizePalette, recorded (1) when the DC is a metafile's.
int w16_meta_dc(uint16_t hdc);
int w16_meta_record(struct w16 *w, unsigned ordinal, struct w16_args *a);
void w16_meta_forget(struct w16 *w, uint16_t h);
int w16_meta_select_palette(struct w16 *w, uint16_t hdc, uint16_t hpal);
int w16_meta_realize_palette(uint16_t hdc);
// DrawText's work: DT_* `fmt`, `rc` in DC coordinates (DT_CALCRECT sets
// its right and bottom). The text's height.
int w16_gdi_draw_text(struct w16 *w, uint16_t hdc, const char *text, int16_t rc[4], unsigned fmt);
// `text` drawn through a DC (TextOut's work; tabs step `tab` pixels when
// tab > 0): its width, -1 for a bad DC.
int w16_gdi_text(struct w16 *w, uint16_t hdc, int x, int y, const char *text, int tab);
void w16_text_size(const char *text, int *cx, int *cy);   // in the system font
void w16_text_size_in(uint16_t hfont, const char *text, int *cx, int *cy);

// The next message for any window. `wait_ms` < 0 waits for one, 0 not at
// all, else at most that long: 1 got one, 0 none. A dialog's modal loop
// and a scroll bar's tracking loop read the program's queue with it.
int w16_get_msg(struct w16 *w, struct w16_msg *m, int wait_ms);
// Only mouse messages for `hwnd` (a tracking loop's), the rest left queued.
int w16_get_mouse_msg(struct w16 *w, uint16_t hwnd, struct w16_msg *m, int wait_ms);
void w16_cursor_to(struct w16 *w, int x, int y);   // SetCursorPos's: the pointer to a screen point, GetCursorPos at once
uint32_t w16_dispatch(struct w16 *w, const struct w16_msg *m);
void w16_paint_now(struct w16 *w);                // every WM_PAINT owed, sent now
void w16_erase_owed(struct w16 *w);               // every WM_ERASEBKGND owed, sent now; the paints stay owed
// SendMessage: the window's procedure called now, the program's or w16's.
uint32_t w16_send(struct w16 *w, uint16_t hwnd, uint16_t msg, uint16_t wp, uint32_t lp);
#define WH_JOURNALPLAYBACK 1
#define WH_CALLWNDPROC 4
uint32_t w16_hook(int id);                        // the hook procedure set for WH_* `id`, 0 none
// w16's OWN window procedures as far pointers a program can hold and call
// (GetWindowLong(GWL_WNDPROC), GetClassInfo): the thunk module W16HOST, its
// "ordinal" the class index; a call lands in w16_host_proc_call().
#define W16_HOST_MODULE "W16HOST"
// The far return an x87 exception's handler makes (win87em16.c).
#define W16_FPE_MODULE "W16FPE"
uint32_t w16_host_proc_far(struct w16 *w, int cls);
int w16_host_proc_call(struct w16 *w, unsigned cls, struct w16_args *a);
uint32_t w16_def_window_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
// A control telling its parent: WM_COMMAND(id, MAKELONG(hwnd, code)).
void w16_notify(struct w16 *w, struct w16_wnd *x, uint16_t code);
// BeginPaint's work for w16's own controls: the border and scroll bars
// drawn, the window validated.
void w16_paint_begin(struct w16 *w, struct w16_wnd *x);
// The registered class with this name (case does not matter), or -1.
int w16_class_find(struct w16 *w, const char *name);
char *w16_class_name(struct w16 *w, uint32_t far);       // a class named by string or atom, allocated
char *w16_far_strdup(struct w16 *w, uint32_t far);        // a program's string, allocated; NULL a bad one
// A captioned child minimized, maximized or restored (SC_*), as DefWindowProc's WM_SYSCOMMAND does it.
void w16_child_state(struct w16 *w, struct w16_wnd *x, unsigned sc);
// MoveWindow's work: 1 when x took the place (a child's WM_SIZE and WM_MOVE sent).
int w16_move_to(struct w16 *w, struct w16_wnd *x, int nx, int ny, int nw, int nh);
// --- mdi16.c: MDICLIENT and its calls ---
// A minimized child's place, 3.11's: a row along the foot of its parent, W16_ICON_SPACING apart;
// the icon itself (dlgwin16.c's w16_paint_iconic) sits W16_ICON_TOP into the minimized window.
#define W16_ICON_SPACING 77
#define W16_ICON_X0      4
#define W16_ICON_Y0      69
void w16_mdi_register(struct w16 *w);
struct w16_wnd *w16_mdi_client_of(struct w16 *w, const struct w16_wnd *child);   // its MDICLIENT, or NULL
void w16_mdi_press(struct w16 *w, uint16_t hwnd);           // a press: its MDI child activated first
void w16_icon_slot(const struct w16_wnd *parent, int i, int *x, int *y);
int w16_icon_free_slot(struct w16 *w, const struct w16_wnd *x);
int w16_arrange_icons(struct w16 *w, struct w16_wnd *parent);   // the icon row's height, 0 none
// "More Windows...": the Select Window box over the frame; the child chosen, 0 for Cancel.
uint16_t w16_mdi_more_windows(struct w16 *w, struct w16_wnd *client, const uint16_t *kid, int n, uint16_t active);
// --- shell16.c: starting programs, and their icons ---
// WinExec's work: a command line started as a second w16; 33, or a WinExec error.
int w16_launch(struct w16 *w, const char *cmdline, int show);
// Main thread: the launch waiting (its generation, 0 none), then its answer -- the new pid or a
// negative errno -- for that generation; an answer to a launch the task gave up on is dropped.
unsigned w16_launch_take(char *exe, size_t ecap, char *args, size_t acap);
void w16_launch_done(unsigned gen, int result);
// --- grp16.c: Program Manager's group files, made ---
struct uwinsetup;
int w16_grp_setup(const struct uwinsetup *s, FILE *log);   // Setup's groups, unless PROGMAN.INI has some
int w16_grp_folders(FILE *log);                            // one per Retro Launcher folder (RLn.GRP)
extern const struct w16_api g_shell_files_api[];
extern const unsigned g_shell_files_api_n;
extern const struct w16_api g_mdi_api[];
extern const unsigned g_mdi_api_n;
int w16_class_add_host(struct w16 *w, const char *name, w16_wndproc host, uint16_t style,
                       uint16_t background);
#define W16_ATOM_BASE 0xC000                     // a string atom; below it, an integer one
// An atom for `name` (RegisterClass, RegisterWindowMessage), 0 when out of memory.
uint16_t w16_atom_add(struct w16 *w, const char *name);

// --- wnd16.c: the window tree --------------------------------------------------

// The window an HWND names -- the main one or a table entry -- or NULL.
struct w16_wnd *w16_wnd_get(struct w16 *w, uint16_t hwnd);
struct w16_wnd *w16_wnd_new(struct w16 *w, int kind);   // zeroed, its hwnd set; under no lock
void w16_wnd_free(struct w16 *w, struct w16_wnd *x);
// CreateWindow's work, for the program and for w16 alike: the window of
// class `cls` made, WM_NCCREATE/WM_CREATE sent. NULL when refused.
struct w16_wnd *w16_wnd_create(struct w16 *w, int cls, const char *title, uint32_t style, int x, int y,
                               int cx, int cy, uint16_t parent, uint16_t id, uint16_t inst,
                               uint32_t param);
// DestroyWindow: WM_DESTROY to it and every child, then the windows gone.
void w16_wnd_destroy(struct w16 *w, struct w16_wnd *x);
// The top-level window `x` is in (itself, for one), and where x's client
// area lies in that window's client buffer.
struct w16_wnd *w16_wnd_top(struct w16 *w, struct w16_wnd *x);
void w16_wnd_origin(struct w16 *w, struct w16_wnd *x, int *ox, int *oy);
// The part of x's client area its ancestors leave showing, in its
// top-level's client coordinates; 0 when none does.
int w16_wnd_visible_rect(struct w16 *w, struct w16_wnd *x, int *x0, int *y0, int *x1, int *y1);
// The client area's inset in the window: the border and scroll bars.
void w16_wnd_insets(const struct w16_wnd *x, int *l, int *t, int *r, int *b);
void w16_wnd_set_geometry(struct w16 *w, struct w16_wnd *x, int nx, int ny, int nw, int nh);
// A top-level window's buffer made to fit what its frame and menu bar now
// leave inside it, cleared: 1 remade, 0 already fitted, -1 out of memory.
// The caller holds `lock` or owns the window.
int w16_top_fit(struct w16_wnd *win);
int w16_fb_resize(struct w16_wnd *win, int fbw, int fbh, uint32_t bg);   // its client buffer, kept where it fits
// Invalidate x and every child of it; posts nothing (GetMessage finds it).
void w16_invalidate(struct w16 *w, struct w16_wnd *x, int erase);
// The next window owed a WM_PAINT, a parent before its children; NULL none.
struct w16_wnd *w16_wnd_next_paint(struct w16 *w);
// Is x shown: it and every ancestor visible?
int w16_wnd_shown(struct w16 *w, struct w16_wnd *x);
// x's children in creation order, which is their z-order and tab order;
// allocated, *n of them.
struct w16_wnd **w16_wnd_children(struct w16 *w, uint16_t parent, int *n);
int w16_wnd_is_child(struct w16 *w, uint16_t parent, uint16_t hwnd);   // a descendant
// The child of top-level `top` under (x, y) of its client area, deepest
// first, and the point in that child's own coordinates (client, or
// window ones with *nc set when the point is on its border or scroll
// bars); `top` itself when none. Main thread, under `lock`.
struct w16_wnd *w16_wnd_at(struct w16 *w, struct w16_wnd *top, int x, int y, int *cx, int *cy, int *nc);
// SetFocus: WM_KILLFOCUS to the old window, WM_SETFOCUS to the new.
uint16_t w16_set_focus(struct w16 *w, uint16_t hwnd);
// A surface for painting x's client area in C: its top-level's buffer,
// clipped to what of x shows, (*ox, *oy) its origin. Takes `lock`;
// w16_wnd_paint_done() drops it and asks for the repaint. 0: nothing to paint.
struct ugfx_surface;
int w16_wnd_paint(struct w16 *w, struct w16_wnd *x, struct ugfx_surface *s, int *ox, int *oy);
void w16_wnd_paint_done(struct w16 *w);
// The same for the whole window, border and scroll bars included: (*ox,
// *oy) is the window's top-left.
int w16_wnd_paint_nc(struct w16 *w, struct w16_wnd *x, struct ugfx_surface *s, int *ox, int *oy);

// --- ctl16.c / edit16.c / scroll16.c: w16's own classes ---------------------------

// Registered first, so a program's class of the same name loses (Windows' rule).
void w16_register_builtins(struct w16 *w);
uint32_t w16_button_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
uint32_t w16_static_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
uint32_t w16_edit_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
uint32_t w16_dialog_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
char *w16_edit_text(struct w16 *w, struct w16_wnd *x);   // an EDIT's text, allocated
// Drawing in the 3.1 look, shared by the classes: a raised button face,
// text with its '&' mnemonic underlined, a dotted focus rectangle.
void w16_draw_bevel(struct ugfx_surface *s, int x, int y, int w, int h, int pressed);
void w16_draw_label(struct ugfx_surface *s, int x, int y, int w, const char *text, int prefix,
                    uint32_t fg, uint32_t bg);
void w16_draw_focus(struct ugfx_surface *s, int x, int y, int w, int h);
// A message box's icon (1 hand, 2 question, 3 exclamation, 4 asterisk),
// or 0xFF: the program's own.
void w16_draw_icon(struct ugfx_surface *s, struct w16 *w, int kind, int x, int y);
struct ugfx_surface;
// 3.1's grey text (GrayString): every other pixel of `ink` in the box made `ground`, a 50% dither.
void w16_gray_dither(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ink, uint32_t ground);
void w16_gray_text(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ink, uint32_t ground);
uint32_t w16_rgb(uint32_t rgb);                   // 0xRRGGBB -> a ugfx colour, as VGA showed it
uint32_t w16_vga(uint32_t rgb);                   // 0xRRGGBB as 3.11 at VGA showed it
// dither16.c: the Colours setting says 16; a brush colour's 8x8 dither by screen x % 8, y % 8 as
// shown pixels (0 when it is one of the sixteen: solid); the nearest of the sixteen, 0xRRGGBB.
int w16_colors16(void);
int w16_dither(uint32_t rgb, uint32_t pat[64]);
uint32_t w16_vga_nearest(uint32_t rgb);
uint32_t w16_vga_back(uint32_t rgb);              // ...and a shown colour back to the one asked for
// Paint a control's client area with `fn` (surface, origin), the system
// font set and the window validated; and the colour its parent shows.
void w16_ctl_paint(struct w16 *w, struct w16_wnd *x,
                   void (*fn)(struct w16 *, struct w16_wnd *, struct ugfx_surface *, int, int));
uint32_t w16_parent_bg(struct w16 *w, struct w16_wnd *x);
uint32_t w16_listbox_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
uint32_t w16_combo_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
// The common dialogs' folder list draws a folder before each item: item
// data's low byte 1 an open folder, 2 a closed one, the next byte its
// indent in steps. Set on a LISTBOX by w16's own code only. `on` 2 is the
// Font dialog's face list: rows the font's own height, the TrueType mark
// (kind 5) or its room (kind 6) before each.
void w16_list_not_owner_drawn(struct w16 *w, struct w16_wnd *x);   // w16 draws its rows after all
void w16_listbox_folders(struct w16_wnd *x, int on);
uint32_t w16_listbox_str(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, const char *s);
const char *w16_listbox_text(struct w16_wnd *x, int i);   // item i's text, or NULL
struct w16_wnd *w16_combo_list(struct w16 *w, struct w16_wnd *x);
void w16_combo_changed(struct w16 *w, struct w16_wnd *x);   // its list's selection set in C: show it
int  w16_combo_open(struct w16 *w, struct w16_wnd *x);       // a combo box with its list dropped
struct w16_wnd *w16_combo_of_edit(struct w16 *w, const struct w16_wnd *e);   // the box `e` is the edit of, or NULL

// A window's standard scroll bars (scroll16.c): drawn with its non-client
// area, tracked by DefWindowProc on WM_NCLBUTTONDOWN, set by the program.
#define SB_HORZ 0
#define SB_VERT 1
void w16_sbar_draw(struct w16 *w, struct w16_wnd *x, struct ugfx_surface *s, int ox, int oy);
void w16_sbar_track(struct w16 *w, struct w16_wnd *x, int bar, int sx, int sy);
int w16_sbar_hit(const struct w16_wnd *x, int wx, int wy);   // -1, SB_HORZ or SB_VERT
// Is bar `bar` of x shown: its style asks for it and its range is not
// empty -- 3.1 hid a standard bar whose range was (SetScrollRange 0, 0).
int w16_sbar_shown(const struct w16_wnd *x, int bar);
// SetScrollRange/SetScrollPos's work, the bar redrawn when `redraw`.
void w16_sbar_set(struct w16 *w, struct w16_wnd *x, int bar, int min, int max, int pos, int redraw);
uint32_t w16_scrollbar_proc(struct w16 *w, struct w16_wnd *x, uint16_t msg, uint16_t wp, uint32_t lp);
extern const struct w16_api g_scroll_api[];
extern const unsigned g_scroll_api_n;

// --- dialog16.c / dlgwin16.c ---------------------------------------------------

// The control of dialog `dlg` with id `id`, or NULL.
struct w16_wnd *w16_dlg_item(struct w16 *w, uint16_t dlg, uint16_t id);
// A dialog's frame and caption, in its window's 1x pixels.
int w16_dlg_frame(const struct w16_wnd *d);
int w16_dlg_resize(struct w16 *w, struct w16_wnd *d, int nx, int ny, int nw, int nh);   // MoveWindow's
int w16_dlg_resize_as_asked(struct w16 *w, struct w16_wnd *d, int nx, int ny, int nw, int nh);   // no byte alignment
int w16_dlg_frame_top(const struct w16_wnd *d);
// A dialog's template FONT, `pt` points: W16_FONT_DIALOG and its units.
void w16_dlg_set_font(struct w16_wnd *d, int pt);
// Dialog units to pixels as 3.11 mapped them (dialog16.c): a place from the
// template's origin `org`, a size on its own.
int w16_du_x(int org, int x, int bx);
int w16_du_y(int org, int y, int by);
int w16_du_w(int cx, int bx);
int w16_du_h(int cy, int by);
int w16_dlg_caption(const struct w16_wnd *d);
int w16_popup_framed(const struct w16_wnd *d);   // a second top-level window framed as the main one
// IsDialogMessage: the dialog keyboard for a message meant for dialog d
// or one of its controls -- 1 when handled (or dispatched) there.
int w16_is_dialog_message(struct w16 *w, struct w16_wnd *d, const struct w16_msg *m);
// A dialog from a DIALOG template (resource bytes), its controls made:
// modeless, or run to its end (the result) when `modal`.
struct w16_wnd *w16_dlg_create(struct w16 *w, const uint8_t *tmpl, uint32_t n, uint16_t owner,
                               uint16_t inst, uint32_t dlgproc, w16_dlgproc hostdlg, uint32_t param,
                               char *why, size_t why_cap);
int16_t w16_dlg_run(struct w16 *w, struct w16_wnd *d);
// The same dialog made and NOT shown: for a common dialog run from a program's own template
// (CF_ENABLETEMPLATE), whose controls it then fills by their standard ids before w16_dlg_show().
struct w16_wnd *w16_dlg_from_template(struct w16 *w, const uint8_t *tmpl, uint32_t n, uint16_t owner,
                                      uint16_t inst, w16_dlgproc hostdlg, char *why, size_t why_cap);
// A dialog built in code (MessageBox, the common dialogs) and its
// controls by class name; then w16_dlg_run() it, or leave it modeless.
struct w16_wnd *w16_dlg_new(struct w16 *w, uint16_t owner, uint16_t inst, uint32_t style, int cw, int ch,
                            const char *caption, uint32_t dlgproc, w16_dlgproc hostdlg);
// A second top-level window (a popup beside the main window): made and sent WM_CREATE, not shown.
struct w16_wnd *w16_popup_new(struct w16 *w, int cls, const char *title, uint32_t style, int x, int y, int cx,
                              int cy, uint16_t owner, uint16_t inst, uint32_t param, uint16_t menu);
struct w16_wnd *w16_dlg_add(struct w16 *w, struct w16_wnd *d, const char *cls, uint16_t id, uint32_t style,
                            int x, int y, int cw, int ch, const char *text);
// Shown, WM_INITDIALOG(param) sent, the focus put; then run it when modal.
// `dlgdata` is the caller's to free.
void w16_dlg_show(struct w16 *w, struct w16_wnd *d, int modal, uint32_t param);
// A dialog's toywm window closed and gone (DestroyWindow's part of it).
void w16_dlg_window_gone(struct w16 *w, struct w16_wnd *d);
extern const struct w16_api g_dialog_api[], g_shell_api[], g_sound_api[], g_menu_api[];
extern const unsigned g_menu_api_n;
// menubar16.c: the task's half of opening a bar title, and the main
// thread's -- the bar drawn, a title found, its popup built. Main-thread
// calls hold `lock`.
void w16_menu_opening(struct w16 *w, uint16_t hwnd, int pos, int first);
uint16_t w16_load_menu(struct w16 *w, const char *name, uint16_t id);   // a MENU resource's HMENU
// The program's main window, as CreateWindow makes it: its handle, 0
// refused (WM_CREATE said -1), -1 faulted.
int w16_create_main(struct w16 *w, int k, const char *title, uint32_t style, int cx, int cy, uint16_t menu,
                    uint16_t inst, uint32_t param, uint32_t far_title, uint32_t far_class);
// The dialog manager's to handle: a dialog, or a main window from a template.
static inline int w16_is_dialog(const struct w16_wnd *x) { return x->kind == W16_K_DIALOG || x->dlg; }
void w16_set_menu(struct w16 *w, struct w16_wnd *x, uint16_t hmenu);   // SetMenu
void w16_set_menu_ex(struct w16 *w, struct w16_wnd *x, uint16_t hmenu, int notify);   // notify 0: no WM_SIZE (CreateWindow)
struct w16_menu;
// USER's own bitmaps in an MDI frame's menu bar while a child is maximized (menubar16.c draws them):
// the child's control-menu box at the left, Restore at the right; each W16_MBMP_W wide.
enum { W16_MBMP_NONE, W16_MBMP_CHILDBOX, W16_MBMP_RESTORE };
#define W16_MBMP_W 19
// w16's own changes to a program's menus (an MDI client's Window menu and its frame's bar). Each
// takes `lock`; the flags are the MF_* the program's calls take.
#define W16_MI_GRAYED    0x0001
#define W16_MI_CHECKED   0x0008
#define W16_MI_POPUP     0x0010
#define W16_MI_SEPARATOR 0x0800
#define W16_MI_HELP      0x4000
int w16_menu_count(struct w16 *w, uint16_t h);                    // -1 not a menu
int w16_menu_pos_of(struct w16 *w, uint16_t h, uint16_t id);      // where command id is in h itself, -1
int w16_menu_bmp_at(struct w16 *w, uint16_t h, int pos);           // W16_MBMP_* of the item there
uint16_t w16_menu_create(struct w16 *w);
void w16_menu_destroy(struct w16 *w, uint16_t h);
void w16_menu_cut_at(struct w16 *w, uint16_t h, int from, int to); // items from..to-1 out, popups destroyed
// An item put at `at` (-1 the end): a popup's HMENU in `sub` with W16_MI_POPUP.
int w16_menu_put(struct w16 *w, uint16_t h, int at, const char *text, uint16_t id, unsigned flags, uint16_t sub, int bmp);
void w16_menu_check(struct w16 *w, uint16_t h, uint16_t id, int on);
int w16_menubar_count(const struct w16_wnd *x);
int w16_menubar_title_at(const struct w16_wnd *x, int at, int y, int *tx, int *ty, int *tw);   // at < 0: title -at-1's place
int w16_menubar_rows(const struct w16_wnd *x, int width);   // the rows its titles wrap to in a bar `width` wide
int w16_menubar_mnemonic(const struct w16_wnd *x, int ch);
void w16_menubar_draw(struct ugfx_surface *s, const struct w16_wnd *x, int left, int y, int width, int open);
void w16_menubar_build(const struct w16_wnd *x, int pos, struct w16_menu *out);
// A 3.1 message box, modal over `owner`: MB_* `type`, the IDOK... chosen.
int16_t w16_message_box(struct w16 *w, uint16_t owner, const char *text, const char *caption,
                        unsigned type);
extern const unsigned g_dialog_api_n, g_shell_api_n, g_sound_api_n;
// Main thread: a dialog's window, from the W16_POST_DLG_* codes.
void w16_dlgwin_open(struct w16 *w, struct uapp *a, uint16_t hwnd);
void w16_dlgwin_hide(struct w16 *w, uint16_t hwnd);   // a hidden popup: its window closed, reopened when shown
// A popup's or dialog's whole window as it shows, frame and all, into px (d->w x d->h) -- its last
// shown frame, or (`latest`) what the program has drawn since. Under `lock`, NOT the text lock.
void w16_dlgwin_paint(const struct w16_wnd *d, uint32_t *px, int latest);
// screen16.c, under `lock`: a popup's overlay laid on its painted pixels (`latest`: as drawn, else as
// committed); committed with its client; cleared over the update region (client pixels of x, NULL all)
// BeginPaint hands x; dropped.
void w16_over_apply(struct w16 *w, struct w16_wnd *d, uint32_t *px, int latest);
void w16_over_commit(struct w16_wnd *d);
void w16_over_clear(struct w16 *w, struct w16_wnd *x, const struct urgn *rgn);
void w16_over_drop(struct w16_wnd *d);
// A minimized window as 3.1 showed one -- its class's icon, its title under it -- filling `s` (its
// d->w x d->h); the caller holds the text lock and the w16 System font is selected.
void w16_paint_iconic(const struct w16_wnd *d, struct ugfx_surface *s);
void w16_dlgwin_keymenu(struct w16 *w, uint16_t hwnd);   // a framed popup's or dialog's control menu, by key
void w16_dlgwin_close(struct w16 *w, uint16_t hwnd);
void w16_dlgwin_resize(struct w16 *w, uint16_t hwnd);
void w16_dlgwin_redraw(struct w16 *w, uint16_t hwnd);
void w16_dlgwin_move(struct w16 *w, uint16_t hwnd, unsigned kbd);   // its keyboard move or size (WIN_KBD_*), toywm's
// The DLU -> pixel base units of the dialog font: x per 4, y per 8.
void w16_dlg_units(int *bx, int *by);
// Main thread: the key and mouse messages for a top-level window's
// client area, routed to the child under the pointer or with the focus.
// (input16.c) `key` is toywm's (KEY_*, or the character); (x, y) is in
// top's client coordinates.
void w16_route_key(struct w16 *w, struct w16_wnd *top, int key, unsigned mods, int up);
// A held key repeated on Windows' timing, not SaunaOS's (input16.c): w16_key_press() 0 for
// SaunaOS's own repeat, to drop; w16_key_phys() each physical edge; w16_key_due() how many
// repeats of the held key are owed now, and the window they go to (`dlg`, 0 for the program's main
// window); w16_key_release_all() when the focus goes. Main thread only.
int w16_key_press(int key, unsigned mods, uint16_t dlg);
void w16_key_phys(int code, int down);
void w16_key_release_all(void);
int w16_key_due(int *key, unsigned *mods, uint16_t *dlg);
// The wheel, which 3.1 never had: three WM_VSCROLL lines a notch (+ up) to the window under the
// pointer with a vertical scroll bar, or its nearest parent with one (input16.c).
void w16_route_wheel(struct w16 *w, struct w16_wnd *top, int notches);
// The pointer's shape there (WIN_CURSOR_*): the arrow over a child's frame, or -1 to leave it as it
// is -- over a client area, whose shape is the program's: WM_SETCURSOR as it takes the message
// (user16.c), whose default is the class cursor.
int w16_route_mouse(struct w16 *w, struct w16_wnd *top, uint16_t msg, uint16_t wp, int x, int y);
// A cursor handle (LoadCursor's) as a WIN_CURSOR_* shape -- or, for the
// program's own, WIN_CURSOR_IMAGE(its index), which w16.c defines with
// toywm the first time it is shown. NULL is WIN_CURSOR_NONE: no pointer.
int w16_cursor_shape(uint16_t hcursor);
uint16_t w16_set_cursor(struct w16 *w, uint16_t h);   // SetCursor: the old one
int w16_vk_of(int key);                           // a key's VK_* code, 0 for none
int w16_key_of_vk(int vk);                        // and back: toywm's key for a VK_* code, 0 for none
// Alt by itself, which toywm sends only as a physical edge: VK_MENU's WM_SYSKEYDOWN and WM_SYSKEYUP to
// the window with the focus, unless the menus have the keyboard (main thread).
void w16_route_alt(struct w16 *w, struct w16_wnd *top, int down);
// A key a journal played, as W16_POST_KEY carries it: handed to the menus, or else posted to the
// program after all (main thread).
void w16_played_key(struct w16 *w, int arg);

// --- barmode16.c: THE menu bar open or lit, the main window's or a framed popup's (main thread) ---
int w16_bar_active(void);                         // a title asked for, dropped or lit, anywhere
int w16_bar_has(uint16_t hwnd);                   // ...in hwnd's bar: the keys typed in hwnd are the menus'
void w16_bar_heard(struct w16 *w);                // a W16_POST_KEYMENU taken (the task's menu_asks)
int w16_bar_open_in(uint16_t hwnd);               // a title of hwnd's bar asked for or dropped
int w16_bar_pos(uint16_t hwnd);                   // that title, -1 none
int w16_bar_lit(uint16_t hwnd);                   // the title hwnd's bar draws lit, -1 none; under `lock`
struct w16_menu *w16_bar_menu(uint16_t hwnd);     // the popup dropped from hwnd's bar, NULL none
struct w16_menu *w16_bar_shown(uint16_t *hwnd);   // the one dropped, and whose bar: for a screen read (task)
void w16_bar_request(struct w16 *w, uint16_t hwnd, int pos, int by_key);   // drop title pos
int w16_bar_show(struct w16 *w, uint16_t hwnd, int pos);   // W16_POST_MENU_SHOW; 1 when it was the one asked
void w16_bar_close(struct w16 *w);                // and out of menu-bar mode
void w16_bar_choose(struct w16 *w, unsigned id);  // closed, and the command posted
void w16_bar_unlight(struct w16 *w, uint16_t hwnd);   // a press (hwnd 0: any) or the focus gone: out of menu-bar mode
void w16_bar_forget(struct w16 *w, uint16_t hwnd);    // the window closed or resized: all of it shut
int w16_bar_key(struct w16 *w, int key);          // 1: the menus took toywm's key
int w16_bar_alt(struct w16 *w, int down);         // 1: the menus took Alt itself
void w16_bar_keymenu(struct w16 *w, uint16_t hwnd, int title);   // SC_KEYMENU: -1 lit, else drop title
void w16_dlgwin_redraw_all(struct w16 *w);       // every open dialog shows its buffer again

// --- module16.c: binding images, Windows' modules, a program's own DLLs ----------

// A loaded NE image: the program's (in struct w16) or a DLL's.
struct w16_image {
    const struct ne_module *ne;
    uint16_t *seg_sel;                            // NE segment n -> its selector
    const char *path;
};
// Its segments given selectors (the DGROUP `dgroup_extra` bytes larger:
// heap and stack), then its relocations bound. -1 with `why` set.
int w16_load_segments(struct w16 *w, const struct w16_image *im, uint32_t dgroup_extra, char *why, size_t cap);
int w16_bind_image(struct w16 *w, const struct w16_image *im, char *why, size_t cap);
int w16_is_builtin(const char *module);           // one of Windows' own, answered in C
// A Windows module's function by NAME -> its ordinal, 0 if w16 knows no such name
unsigned w16_builtin_ordinal(const char *module, const char *name);
uint16_t w16_thunk_sel(struct w16 *w, const char *module);   // made on first use; 0 out of selectors
const char *w16_thunk_module(struct w16 *w, uint16_t sel);   // NULL: not a thunk
int w16_kernel_equate(const char *module, unsigned ordinal, uint16_t *value);
// A DLL loaded (once) by module name or path; NULL with *err 2 (not found)
// or 11 (not a library w16 can load).
struct w16_dll *w16_dll_load(struct w16 *w, const char *spec, int *err);
struct w16_dll *w16_dll_of(struct w16 *w, uint16_t hinst);   // NULL: not a DLL's
// THE DLL A PROGRAM CANNOT START WITHOUT, asked before w16_load(): the first module the program --
// or a DLL it imports, at any depth -- imports that w16 does not answer and that is in none of the
// places w16_dll_load() looks, or is there but no library. 1 with its name in `mod` ("VBRUN300") and in `by` the DLL importing
// it ("" for the program itself), else 0. A load that failed halfway could not be undone, so the
// question comes first (needdll16.c asks the person for the file).
int w16_missing_dll(struct w16 *w, const struct ne_module *ne, char *mod, size_t mcap, char *by, size_t bcap);
// What a DLL a program brings is, for a person: "Visual Basic 3.0 runtime" for the redistributables
// programs commonly need, "a DLL the program needs" for the rest; `*who` its maker, or NULL.
const char *w16_dll_what(const char *mod, const char **who);
uint8_t *w16_read_file(const char *path, uint32_t *size);   // a whole file, at most 16 MiB; NULL
// needdll16.c: "<program> needs a file" for `mod` (imported by DLL `by`, "" the program), on the MAIN
// thread before the program is loaded (`pre` is its parsed header). `done(a, 1)` once the file the
// person chose is in drive C:'s WINDOWS\SYSTEM; `done(a, 0)` on Cancel, or with no window to ask in.
struct uapp;
void w16_needdll_open(struct uapp *a, const struct ne_module *pre, const char *mod, const char *by,
                      void (*done)(struct uapp *, int));
int w16_dll_start_pending(struct w16 *w);         // the task's first act: their LibEntries
// A KERNEL call, made on the local heap DS names (a DLL's own, when its code calls).
int w16_kernel_heap_call(struct w16 *w, unsigned ordinal, struct w16_args *a,
                         int (*call)(struct w16 *, unsigned, struct w16_args *));
// --- sound16.c: MMSYSTEM, MessageBeep, SOUND.DRV ------------------------------------

// What an event plays (w16_sound_resolve): the file WIN.INI names, found
// on drive C:; SaunaOS's own because it is not there; SaunaOS's own by the
// setting; or nothing, sounds being off.
enum { W16_SND_FOUND, W16_SND_MISSING, W16_SND_SAUNAOS, W16_SND_OFF };
// An event's sound: `ini` what WIN.INI's [sounds] says ("" none), `host` the
// file that plays. Its W16_SND_*.
int w16_sound_resolve(const char *alias, char *ini, size_t ini_cap, char *host, size_t host_cap);
int w16_sound_event(struct w16 *w, const char *alias);   // played, async: 1 if it plays
const char *w16_beep_alias(unsigned type);                // MessageBeep's MB_* -> its event
void w16_sound_tick(void);                                // main thread: a looping sound again
void w16_sound_set_name(const char *name);                // the Volume panel's name for it
extern const struct w16_api g_module_api[], g_ddeml_api[], g_mmsystem_api[];
extern const unsigned g_module_api_n, g_ddeml_api_n, g_mmsystem_api_n;

// --- wave16.c -------------------------------------------------------------------

extern const struct w16_api g_wave_api[];
extern const unsigned g_wave_api_n;
extern const struct w16_api g_mmio_api[];        // mmio16.c
extern const unsigned g_mmio_api_n;

// --- mci16.c -------------------------------------------------------------------

extern const struct w16_api g_mci_api[];
extern const unsigned g_mci_api_n;
void w16_mci_tick(struct w16 *w);       // main thread: wake the task while a device plays
int w16_mci_due(void);                  // a playing device's pictures are owed a look
void w16_mci_service(struct w16 *w);    // task thread: the frames due drawn, ended plays notified
int w16_show_window(struct w16 *w, struct w16_wnd *x, uint16_t cmd);   // user16.c: ShowWindow's work
int w16_sound_ready(struct w16 *w);     // sound16.c: the sound daemon is there to play into
void w16_wave_tick(struct w16 *w);      // main thread: feed the daemon, find what has played
int w16_wave_due(void);                 // buffers played that the program has not been told of
void w16_wave_service(struct w16 *w);   // task thread: tell it -- WHDR_DONE, MM_WOM_DONE, its callback
void w16_wave_interrupt(struct w16 *w); // task thread, from the CPU tick: the same, but never a callback function

// --- wing16.c -------------------------------------------------------------------

extern const struct w16_api g_wing_api[];
extern const unsigned g_wing_api_n;
void w16_wing_pull(struct w16 *w, struct w16_gdiobj *bm);   // the program's bytes into px (fill_target)
void w16_wing_push(struct w16 *w);                          // what GDI changed back into the bytes
void w16_wing_free(struct w16 *w, struct w16_gdiobj *bm);   // DeleteObject's part

// --- win87em16.c -----------------------------------------------------------------

extern const struct w16_api g_win87em_api[];
extern const unsigned g_win87em_api_n;
int w16_fpu_irq(struct w16 *w);          // INT 75h: an unmasked x87 exception, to the program's handler
int w16_fpu_irq_return(struct w16 *w);   // ... and its return, through W16_FPE_MODULE's thunk

// --- mem16.c / res16.c --------------------------------------------------------

uint16_t w16_global_alloc(struct w16 *w, uint32_t size, const void *init);   // a selector, or 0
void w16_global_free(struct w16 *w, uint16_t h);
uint8_t *w16_global_ptr(struct w16 *w, uint16_t h, uint32_t *size);   // a global block's bytes; NULL: not one
void w16_local_init(struct w16 *w);
// The local heap for w16's own use -- an EDIT keeping its text there, as
// Windows' did: a handle (the program may be handed it), and its block.
uint16_t w16_local_alloc(struct w16 *w, uint16_t flags, uint16_t size);
uint16_t w16_local_realloc(struct w16 *w, uint16_t h, uint16_t size, uint16_t flags);
void w16_local_free(struct w16 *w, uint16_t h);
uint8_t *w16_local_ptr(struct w16 *w, uint16_t h, unsigned *size);   // NULL: no such block
int w16_kernel_mem(struct w16 *w, unsigned ordinal, struct w16_args *a);   // -2: not its own
int w16_kernel_res(struct w16 *w, unsigned ordinal, struct w16_args *a);
int w16_user_loadstring(struct w16 *w, struct w16_args *a);
int w16_user_misc(struct w16 *w, unsigned ordinal, struct w16_args *a);   // usermisc16.c
void w16_timers_fire(struct w16 *w);              // the main thread's tick
// A timer of w16's own on a window (an EDIT's caret blink): WM_TIMER
// with `id` every `ms` till killed; setting it again starts it over.
void w16_set_timer(struct w16 *w, uint16_t hwnd, uint16_t id, uint32_t ms);
void w16_kill_timer(struct w16 *w, uint16_t hwnd, uint16_t id);
void w16_cursor_screen(struct w16 *w, int16_t *x, int16_t *y);   // MSG.pt, GetCursorPos
// What x's client point is offset by in SCREEN coordinates -- which are
// its top-level window's own (usermisc16.c).
void w16_screen_offset(struct w16 *w, struct w16_wnd *x, int *dx, int *dy);
uint64_t w16_now_ms(void);
// The caret over `top`'s client area at (cx, cy) of `s`, when it is in that window, shown and in its
// on half (under `lock`); w16_caret_phase is that half (1 on, 0 off), -1 when there is no shown caret
// in `top` -- what a tick compares to know the window needs drawing again.
void w16_caret_draw(struct w16 *w, struct ugfx_surface *s, struct w16_wnd *top, int cx, int cy);
int w16_caret_phase(struct w16 *w, struct w16_wnd *top);
int w16_load_string(struct w16 *w, uint16_t id, char *out, unsigned cap);
uint16_t w16_res_load(struct w16 *w, unsigned index);
int w16_res_find(struct w16 *w, uint16_t type, const char *type_name, uint16_t id,
                 const char *name, struct ne_resource *out);

// --- file16.c (and dosfs16.h: DOS's paths, handles and INT 21h) ----------------

extern int g_w16_help_fd;                         // w16.c: the pipe to hlpbroker, -1 none
extern int g_w16_help_back;                       // w16.c: hlpbroker's answers (non-blocking), -1 none
int w16_listbox_dir(struct w16 *w, struct w16_wnd *x, unsigned attr, const char *spec);
extern const struct w16_api g_commdlg_api[];
extern const unsigned g_commdlg_api_n;
// dosapp16.c: a DOS program (mz.h's mz_is_dos()) or .BAT file run under our COMMAND.COM in a window of
// its own -- its exit code, or 1 -- or (W16_DOS_PROMPT) a DOS prompt in `path`'s folder, the window
// closing at EXIT. `path` is what was opened (its folder current, the title its name), `prog` the
// program run, its image `img` -- QBasic's for a .BAS file, else `path` itself.
enum { W16_DOS_PROGRAM, W16_DOS_BATCH, W16_DOS_PROMPT };
int w16_dos_run(const char *path, const char *prog, const uint8_t *img, uint32_t size, const char *tail, int kind);
// dosapp16.c: the `dos_speed` setting's W16_DOS_* `s` as the machine's speed, into g_w16_dos_speed and
// g_w16_dos_cycles (run_dos() at the start, the window's Speed menu as it runs).
void w16_dos_speed_from(int s);
// w16.c: a screen effect chosen -- 0 Off, 1 + i ucrt_presets[i], W16_FX_CUSTOM the program's own look --
// set in g_w16_prefs now and, when `keep`, kept for the program's next start (hlpbroker's EFFECT line).
#define W16_FX_CUSTOM (1u + UCRT_PRESET_COUNT)
void w16_effect_choose(unsigned k, int keep);
// w16.c: one of the program's own settings (w16prefs.h's key and its word) kept for its next start
// through hlpbroker -- the sandbox keeps this process from its settings file. 0, or -1 unsaid.
int w16_keep_setting(const char *key, const char *word);
// w16.c: a setting kept for EVERY program's next start (hlpbroker's DEFAULT: `dos_fps` alone). 0, or -1.
int w16_keep_default(const char *key, const char *word);
// w16.c: THE CD DRIVE'S DISC AS THE RUN STARTED (mount_discs()), for the DOS window's Drives menu: the
// letter's index from D:, and the image file ("" for a folder or none).
struct w16_disc_start { int index; const char *image; };
extern struct w16_disc_start g_w16_disc_start;
// w16.c: a disc image mounted now, from inside the sandbox, into `point` -- or where it is mounted already:
// 0, or -1 with errno (EPERM: written since the window started, hlpbroker's rule). WAITS on automountd --
// a worker thread's call. NEVER UNMOUNTED by the window: another window may use the same mount, and the
// File Manager or `eject` takes it away, as for an image mounted there.
int w16_disc_mount(const char *image, char *point, size_t cap);
// w16.c: A FLOPPY IMAGE (FAT12/16) mounted now for drive A:, writable, in this window's own folder
// (g_w16_floppy_dir, the one place under /media its sandbox may write), or where it is mounted already --
// then perhaps elsewhere, by the File Manager, and not writable here. hlpbroker unmounts this window's
// floppies when it ends, which lands their last writes in the files. As w16_disc_mount() otherwise.
int w16_floppy_mount(const char *image, char *point, size_t cap);
// w16.c: the floppy in A: as the run started (the `floppy` setting): its image, "" for none.
extern const char *g_w16_floppy_start;
extern char g_w16_floppy_dir[32];                 // "/media/w16-<pid>": where this window's floppies mount
// w16.c: the program's last-run record (w16prefs.h): `what` ("ended", "stopped WHY"), the call it
// lacked (or NULL), and more lines (NULL none) -- a DOS run's `exit` and `used`.
void w16_record_last(const char *what, const char *missing, const char *more);
// The program's picture for Retro Launcher (w16prefs.h's W16_PIC_*; pic16.h chooses it): whether one is kept, one
// kept -- 0, or -1 -- and at a run's end the one chosen. BEFORE w16_record_last(), whose file the launcher reads by.
struct pic16;
struct pic16_shot;
int w16_picture_there(int which);
int w16_picture_save(int which, const struct pic16_shot *s);
void w16_picture_end(const struct pic16 *p);
struct dos16;
void w16_record_modes3d(struct dos16 *d);        // its 3D modes no loop is compiled for (voodoo16_report_missed())
struct w16_lheap *w16_seg_heap(struct w16 *w, uint16_t sel, int create);   // a global block's heap, or 0
void w16_bios_refresh(struct w16 *w);               // 0040:006C, the BIOS tick count, made current
// OpenFile's work: the handle, HFILE_ERROR (the OFSTRUCT saying why), or -1 with the fault set.
void w16_prog_dir(struct w16 *w, char *out, size_t cap);
const struct ne_module *w16_display_ne(struct w16 *w);   // VGA.DRV's resources: OEMBIN, OBM_ bitmaps
int w16_open_file(struct w16 *w, uint32_t name, uint32_t ofs, uint16_t style);
// lz16.c: LZEXPAND.DLL, COMPRESS.EXE's files read as if they were not compressed.
extern const struct w16_api g_lz_api[];
extern const unsigned g_lz_api_n;
extern const struct w16_api g_file_api[], g_keyboard_api[];
extern const unsigned g_file_api_n, g_keyboard_api_n;

// --- clip16.c: the clipboard ------------------------------------------------------

// Text between a program and SaunaOS's clipboard: Windows' ANSI and "\r\n"
// one side, UTF-8 and "\n" the other. Put: 0 when it could not be copied.
// Get: allocated, *n bytes and a NUL; NULL when the clipboard holds no text.
int w16_clip_put_text(const char *ansi, int n);
char *w16_clip_get_text(int *n);
// The clipboard's data in a format (GetClipboardData's), and new data for one
// (SetClipboardData's, the clipboard open and the handle its own after).
uint16_t w16_clip_get(struct w16 *w, uint16_t format);
void w16_clip_set(struct w16 *w, uint16_t format, uint16_t h);
extern const struct w16_api g_clip_api[];
// ver16.c: VER.DLL, where a file is installed and where it belongs.
extern const struct w16_api g_ver_api[];
extern const unsigned g_ver_api_n;
// The product version an NE file's VERSIONINFO gives (VS_FIXEDFILEINFO's high word: 3 << 16 | 11 is
// 3.11): 0 and *ms, or -1 when the file has none.
int w16_ne_product_version(const uint8_t *img, uint32_t size, uint32_t *ms);
// sysparam16.c: SystemParametersInfo, and the settings it keeps in WIN.INI.
extern const struct w16_api g_sysparam_api[];
extern const unsigned g_sysparam_api_n;
// A system setting as a program sees it: this run's value, else WIN.INI's, else `dflt`.
int w16_sysparam(const char *sec, const char *key, int dflt);
int w16_dclick_ms(void);
uint64_t w16_dclick_ticks(void);
unsigned w16_mouse_swap(unsigned buttons);
void w16_key_repeat(long *delay_us, long *period_us);   // WIN.INI's KeyboardDelay, KeyboardSpeed
extern const unsigned g_clip_api_n;
// A bitmap's pixels as GDI keeps them (not copied) and its size; NULL: not
// a bitmap. And a new colour bitmap of `px` (copied): its handle, 0 none.
const uint32_t *w16_gdi_bitmap_pixels(struct w16 *w, uint16_t h, int *bw, int *bh);
uint16_t w16_gdi_bitmap_from(struct w16 *w, const uint32_t *px, int bw, int bh);
uint16_t w16_gdi_take_dc(struct w16 *w, uint16_t hwnd);   // GetDC, BeginPaint: another while one is held
void w16_gdi_give_dc(struct w16 *w, uint16_t hdc);         // ReleaseDC, EndPaint
void w16_gdi_reset_dc(struct w16 *w, uint16_t hdc);        // its defaults again
void w16_gdi_paint_rgn(struct w16 *w, uint16_t hdc, struct urgn *g);   // BeginPaint's clip; takes `g`
uint16_t w16_gdi_bitmap_new(struct w16 *w, int bw, int bh, uint32_t **px);   // a colour bitmap w16 paints
uint16_t w16_obm_standin(struct w16 *w, unsigned id);
int w16_border_of(uint32_t style);   // 3.1's frame for a style: thick, one pixel, or none (a bare WS_POPUP)   // an OBM_ bitmap drawn by w16; 0 for one it lacks
void w16_sbar_arrow(struct ugfx_surface *s, int x, int y, int dir, int pressed, int disabled);   // 0 up .. 3 right
void w16_invalidate_rect(struct w16 *w, struct w16_wnd *x, int l, int t, int r, int b, int erase);
void w16_validate_rect(struct w16 *w, struct w16_wnd *x, const int16_t *rc);   // rc NULL: all of it
int w16_update_region(struct w16 *w, struct w16_wnd *x, struct urgn *out);      // 1: all of it
uint16_t w16_gdi_new_memory_dc(struct w16 *w);   // CreateMetaFile, WinGCreateDC
// For WinG: an object by handle and type; a colour bitmap; a palette of `n` 0xRRGGBB entries; a
// solid brush; BitBlt's and StretchBlt's work (their BOOL).
struct w16_gdiobj *w16_gdi_obj(struct w16 *w, uint16_t h, int type);
struct w16_gdiobj *w16_gdi_new_bitmap(struct w16 *w, int bw, int bh, uint16_t *h);
uint16_t w16_gdi_new_palette(struct w16 *w, const uint32_t *rgb, int n);
uint16_t w16_gdi_new_brush(struct w16 *w, uint32_t colorref);
int w16_gdi_bitblt(struct w16 *w, uint16_t hd, int16_t x, int16_t y, int16_t cw, int16_t ch, uint16_t hs,
                   int16_t sx, int16_t sy, uint32_t rop);
int w16_gdi_stretchblt(struct w16 *w, uint16_t hd, int16_t x, int16_t y, int16_t cw, int16_t ch, uint16_t hs,
                       int16_t sx, int16_t sy, int16_t sw, int16_t sh, uint32_t rop);
uint16_t w16_gdi_select_palette(struct w16 *w, uint16_t hdc, uint16_t hpal);   // SelectPalette
void w16_gdi_delete(struct w16 *w, uint16_t h);   // DeleteObject's work
// ScrollDC's work: the pixels of `scroll` (NULL: the whole DC) moved by
// (dx, dy) inside `clip` (NULL: the scroll rectangle), logical units; *upd the
// rectangle uncovered. 0 for no DC. And a region made that rectangle.
void w16_gdi_focus_rect(struct w16 *w, uint16_t hdc, int l, int t, int r, int b);   // DrawFocusRect's XOR
void w16_gdi_drag_frame(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, int th);   // a move's outline
int w16_gdi_scroll(struct w16 *w, uint16_t hdc, int dx, int dy, const int16_t *scroll, const int16_t *clip,
                   int16_t upd[4]);
void w16_gdi_region_set(struct w16 *w, uint16_t hrgn, const int16_t rc[4]);
int w16_gdi_region_copy(struct w16 *w, uint16_t hrgn, struct urgn *out);   // -1 not a region
uint32_t w16_gdi_swap_text_color(struct w16 *w, uint16_t hdc, uint32_t colorref);   // the old one
uint32_t w16_gdi_text_color(struct w16 *w, uint16_t hdc);                          // a COLORREF
// meta16.c: a metafile's bytes (a METAHEADER and its records) drawn into a
// DC through w16's own GDI calls. 0 when it is no metafile or a record is malformed.
int w16_play_wmf(struct w16 *w, uint16_t hdc, const uint8_t *bytes, uint32_t len);
// A metafile drawn into a DC's rectangle (logical units): MM_ANISOTROPIC, its
// own extents -- or `pw` x `ph` when it sets none -- onto the rectangle.
int w16_gdi_play_into(struct w16 *w, uint16_t hdc, const int16_t rc[4], int32_t pw, int32_t ph,
                      const uint8_t *bytes, uint32_t len);
// A metafile drawn on white into a new bitmap of its size (`xext` x `yext`
// HIMETRIC, else 3 inches square): the bitmap, 0 when it could not be made.
uint16_t w16_render_metafile(struct w16 *w, const uint8_t *bytes, uint32_t len, int xext, int yext);
// A bitmap stretched into a DC's rectangle (logical units), SRCCOPY.
void w16_gdi_stretch_bitmap(struct w16 *w, uint16_t hdc, int x, int y, int cw, int ch, uint16_t bm);
extern const struct w16_api g_olecli_api[], g_reg_api[], g_olesvr_api[];
extern const unsigned g_olecli_api_n, g_reg_api_n, g_olesvr_api_n;
int w16_atom_call(struct w16 *w, unsigned ordinal, struct w16_args *a);   // kernel16.c: AddAtom's family
extern const struct w16_api g_meta_api[];
extern const unsigned g_meta_api_n;

// --- ini16.c ------------------------------------------------------------------

extern char g_w16_drive_c[128];                   // drive C:'s host folder
// Drive A:'s folder -- a floppy's mount point, W16_NO_DISC with none in it -- and its label; "" while the
// run has had no floppy, so there is no A:. The CPU thread's to change while it runs (dosapp16.c).
extern char g_w16_floppy[128];                   // W16_PATH_MAX (w16prefs.h)
extern char g_w16_floppy_label[12];             // W16_LABEL_MAX
const char *w16_drive_root(char d);              // a drive's host folder, "" for Z:, 0 for none
int w16_drive_is_cd(char d);                     // one of D:-Y: that `cd_drives` makes a CD-ROM (dosfs16.h)
struct w16_prefs;
extern struct w16_prefs g_w16_prefs;              // how this program runs (w16prefs.h)
int w16_icon(const struct ne_module *m, uint32_t *px, int *w, int *h);   // icon16.c
// Icon group `id` (or `name`, when not NULL) of a module; that group's picture.
int w16_icon_named(const struct ne_module *m, uint16_t id, const char *name, uint32_t *px, int *w, int *h);
int w16_icon_group(const struct ne_module *m, const struct ne_resource *grp, uint32_t *px, int *w, int *h);
int w16_icon_dib(const uint8_t *b, uint32_t len, uint32_t *px, int *w, int *h);   // an RT_ICON's or .ICO's bytes
// LoadIcon's handle for a module's icon group (0: it has none such), and
// the picture a handle names (32x32 at most), -1 for one that names none.
uint16_t w16_icon_handle(struct w16 *w, const struct ne_module *m, uint16_t id, const char *name);
int w16_icon_of_handle(uint16_t h, uint32_t *px, int *w, int *hh);
// An icon as 3.1 held one, a global block (CURSORICONINFO, AND rows, XOR rows): made from ARGB
// pixels, read back as them, any icon handle's picture, and a copy of any icon as a block.
uint32_t w16_icon_block_len(int iw, int ih);
void w16_icon_block_fill(uint8_t *out, const uint32_t *px, int iw, int ih);
uint16_t w16_icon_block_new(struct w16 *w, const uint32_t *px, int iw, int ih);
int w16_icon_block_argb(const uint8_t *b, uint32_t len, uint32_t *px, int *pw, int *ph);
int w16_icon_any(struct w16 *w, uint16_t h, uint32_t *px, int *iw, int *ih);
uint16_t w16_icon_copy(struct w16 *w, uint16_t h);
extern const struct w16_api g_icon_api[];
extern const unsigned g_icon_api_n;
// A program's own cursor, from its RT_GROUP_CURSOR by number or name: its
// handle is a global block in 3.1's layout (icon16.c), 0 when the program
// has none such. w16_cursor_index() says which of them a handle is (-1:
// not one); w16_cursor_refresh() re-reads its block -- the task thread, at
// SetCursor and SetClassWord; w16_cursor_image() draws index's cursor at
// scale num/den for toywm, ARGB and `inv` 1 where it inverts the screen,
// with the generation its bits are at -- any thread.
#define W16_CURSOR_BASE      0x4000       // + an IDC_*'s low byte: Windows' own (IDC_ARROW 0x7F00)
#define W16_CURSOR_IMG_MAX   128          // WIN_CURSOR_IMAGE_MAX: a side
uint16_t w16_cursor_handle(struct w16 *w, const struct ne_module *m, uint16_t id, const char *name);
int w16_cursor_index(uint16_t h);
void w16_cursor_refresh(struct w16 *w, uint16_t h);
int w16_cursor_image(int index, int scale_num, int scale_den, uint32_t *argb, uint8_t *inv,
                     int *w, int *h, int *hot_x, int *hot_y, uint32_t *gen);
// ARGB pixels (alpha 0 clear) drawn at (x, y) of a DC: DrawIcon's work.
void w16_gdi_draw_argb(struct w16 *w, uint16_t hdc, int x, int y, const uint32_t *px, int pw, int ph);
int w16_ini_get(const char *file, const char *sec, const char *key, char *out, size_t cap);
uint64_t w16_ini_version(const char *file);
size_t w16_ini_names(const char *file, const char *sec, char *out, size_t cap);
int w16_ini_set(const char *file, const char *sec, const char *key, const char *val);

// --- blit16.c -----------------------------------------------------------------

// What a DC draws into: a buffer, `w` pixels a row -- a bitmap's, or a
// top-level window's client area, in which a window DC's (0, 0) is at
// (ox, oy) and only [x0, x1) x [y0, y1) is its window's to draw on.
struct gdi_target {
    uint32_t *px;
    int w, h, mono;
    int ox, oy;
    int x0, y0, x1, y1;
};
void gdi_target_whole(struct gdi_target *t);      // no offset, the whole buffer drawable
// screen16.c: a screen DC's call over the program's popups. begin lays what the screen shows there into
// the main window's buffer; end moves what the call changed into the popups' overlays and puts the main
// window's pixels back. Under `lock`, the task thread's.
void w16_screen_begin(struct w16 *w, const struct gdi_target *t);
void w16_screen_end(struct w16 *w);

struct gdi_blit {
    const struct gdi_target *dst, *src;  // src NULL for a pattern-only ROP
    int x, y, w, h, sx, sy;
    uint32_t rop;                        // a ROP3, its code in bits 16-23
    uint32_t brush;                      // the pattern, a pixel...
    const uint32_t *pat;                 // ...or 8x8 of them (a hatched or bitmap brush), NULL none
    int pat_x, pat_y;                    // where the pattern's (0, 0) falls, buffer coordinates
    uint32_t dst_text, dst_bk;           // pixels, for a 1-bit source
    uint32_t src_bk;                     // a pixel, for a 1-bit destination
};

struct gdi_dib {
    int32_t w, h;                        // h < 0: rows top-down
    unsigned bpp, ncolors;
    uint32_t pal[256];                   // as pixels
    uint32_t stride, header_len;         // header plus palette
};

uint32_t w16_colorref_px(uint32_t cr);
uint32_t gdi_to_mono(uint32_t px);   // black or white, as a 1-bit bitmap holds a colour
uint32_t gdi_rop3(uint8_t code, uint32_t p, uint32_t s, uint32_t d);
uint32_t gdi_rop2(int r2, uint32_t p, uint32_t d);
void gdi_bitblt(const struct gdi_blit *b);
void gdi_pixel(const struct gdi_target *t, int x, int y, uint32_t px, int r2);
void gdi_line(const struct gdi_target *t, int x0, int y0, int x1, int y1, uint32_t px, int width, int r2);
int gdi_dib_header(const uint8_t *bmi, uint32_t bmi_len, int pal_indices, struct gdi_dib *out);
// commdlg16.c: a 16x16 ARGB picture from the user's own COMMDLG.DLL, or NULL
// when drive C: has none -- the caller then draws its own.
enum { W16_ICON_OPEN, W16_ICON_CURRENT, W16_ICON_SHUT, W16_ICON_FLOPPY, W16_ICON_DISK, W16_ICON_NET,
       W16_ICON_CD, W16_ICON_RAM, W16_ICON_COUNT };
const uint32_t *w16_commdlg_icon(int which);
#define W16_TT_W 20
#define W16_TT_H 12
const uint32_t *w16_commdlg_tt(void);            // the Font dialog's TrueType mark, 20 by 12, or NULL
uint32_t gdi_dib_px(const struct gdi_dib *d, const uint8_t *row, int x);
struct ugfx_font;
const struct ugfx_font *w16_system_font(void);   // under g_w16_text_lock
const struct ugfx_font *w16_fixed_font(void);    // Fixedsys's stand-in, likewise
const struct ugfx_font *w16_font_of(uint16_t hfont);   // the face an HFONT draws in
// A dialog template's FONT (3.11's "Helv" 8, MS Sans Serif, bold as 3.x
// drew it): units of 7 by 13 rather than the System font's 8 by 16. The handle
// controls are given by WM_SETFONT; GetObject knows nothing of it.
#define W16_FONT_DIALOG 0x5020
const struct ugfx_font *w16_dialog_font(void);   // under g_w16_text_lock
// A minimized window's title: 3.1's icon title font, MS Sans Serif 8 (WIN.INI's IconTitleFaceName).
#define W16_FONT_ICONTITLE 0x5021
const struct ugfx_font *w16_icon_title_font(void);   // under g_w16_text_lock
int w16_font_line_h(uint16_t hfont);              // a row of text in it, in pixels

// font16.c: what an HFONT draws in and what GetTextMetrics tells of it --
// 3.11's own raster font when `fonts` allows and C:\WINDOWS\SYSTEM has it,
// else a stand-in. Under g_w16_text_lock; the pointers stay valid.
struct w16_fontinfo {
    const struct ugfx_font *uf;
    int height, ascent, internal_leading, external_leading;
    int ave, maxw, weight, italic, pitch_family, charset;
    int first, last, def;
    const char *face;                              // the face it is, as GetTextFace names it
    int dy;                                        // its glyphs drawn this much below the cell's top
    // A size past what ugfx rasterizes is loaded at the largest and its numbers scaled up by
    // scale_num / scale_den (0: none): GDI measures any size, and Clock sizes its digits by
    // measuring them in a 1000-pixel font. The glyphs are drawn at the loaded size.
    int scale_num, scale_den;
};
const struct w16_fontinfo *w16_font_info(uint16_t hfont);
// `v`, a length measured in hfont's loaded glyphs, at the size the font was asked for.
int w16_font_scaled(uint16_t hfont, int v);
int w16_font_ascent(const struct ugfx_font *uf);   // pixels above its baseline
// GDI's tmOverhang: 1 for a raster font it emboldened itself (3.11's MS Sans
// Serif drawn bold), which an underline and a label's cleared box count.
int w16_font_overhang(const struct ugfx_font *uf);
extern int g_w16_fonts;                            // W16_FONTS_*: the program's setting
struct w16_logfont {                               // a CreateFont's request
    int16_t height, width, weight;
    uint8_t italic, underline, strikeout, charset, pitch_family;
    char face[32];
};
const struct w16_logfont *w16_gdi_logfont(struct w16 *w, uint16_t hfont);   // NULL: not a created font
uint16_t w16_gdi_font_new(struct w16 *w, const struct w16_logfont *lf);    // CreateFontIndirect's work
// EnumFonts' work: each font there is, `face` NULL one per face, else every
// size of that face; `fn` returning 0 stops. How many were reported. Under
// g_w16_text_lock.
#define W16_RASTER_FONTTYPE   0x0001
#define W16_TRUETYPE_FONTTYPE 0x0004
typedef int (*w16_font_enum_fn)(const struct w16_logfont *lf, const struct w16_fontinfo *tm, int type, void *ctx);
int w16_font_enum(const char *face, w16_font_enum_fn fn, void *ctx);
#include <stdio.h>
void w16_fonts_list(FILE *out);                    // `w16 --fonts`
// AddFontResource's work: the fonts of the file at host `path` -- a .FON, a .TTF, or the .TTF a
// .FOT names -- known from now on; how many it holds, 0 for none. Under g_w16_text_lock.
int w16_font_add(const char *path);
// The base units x is laid out in: its dialog's, else the System font's.
void w16_units_of(struct w16 *w, const struct w16_wnd *x, int *bx, int *by);
int w16_font_is_fixed(uint16_t hfont);

// --- frame16.c (main thread) ---------------------------------------------------

#define W16_FRAME      4                          // the sizing border
#define W16_CAPTION    19   // the caption, its bottom line included: 18 rows and a line, as 3.11 at VGA

struct ugfx_surface;
void w16_frame_draw(struct ugfx_surface *s, const struct w16_wnd *win, int active, int pressed);
// What a point of the window is: the client, the caption, a button, or a
// sizing edge (WIN_EDGE_* bits in *edges).
enum w16_hit { HIT_CLIENT, HIT_CAPTION, HIT_SYSMENU, HIT_MIN, HIT_MAX, HIT_EDGE, HIT_MENU, HIT_NONE };
#define W16_MENU_H     19                         // the menu bar, its bottom line included: 18 rows and a line, as 3.11
// A window's whole bar: W16_MENU_H a row, no line between rows (3.11's WinBench, two rows of 19).
#define W16_BAR_H(x) ((x)->menubar ? W16_MENU_H * ((x)->bar_rows > 1 ? (x)->bar_rows : 1) : 0)
// The menu bar's rectangle in window coordinates (zero height: none).
void w16_frame_menubar(const struct w16_wnd *win, int *x, int *y, int *w, int *h);
int w16_frame_bar_fit(struct w16_wnd *win);      // its bar's rows for its width now, kept in bar_rows (under `lock`)
enum w16_hit w16_frame_hit(const struct w16_wnd *win, int x, int y, unsigned *edges);
int w16_child_framed(const struct w16_wnd *x);   // a child with a caption: 3.1's frame drawn by w16
#define CS_SAVEBITS        0x0800
#define CS_BYTEALIGNCLIENT 0x1000
#define CS_BYTEALIGNWINDOW 0x2000
int w16_byte_align(int edge);   // how far CS_BYTEALIGN* moves a left edge: to the nearest multiple of 8
int w16_byte_align_child(struct w16 *w, const struct w16_wnd *x, int nx);   // CS_BYTEALIGN*'s x for a child
void w16_wnd_to_top(struct w16_wnd *x);
int w16_wnd_activate_now(struct w16 *w, struct w16_wnd *top);
int w16_activate(struct w16 *w, struct w16_wnd *top, int ask_toywm);   // 3.1's SetActiveWindow, inside the call
int w16_activate_reported(struct w16 *w, uint16_t hwnd, int on);       // toywm's W16_WM_ACTIVATE: 0 drops it
void w16_wnd_to_bottom(struct w16 *w, struct w16_wnd *x);
struct urect;
int w16_wnd_above(struct w16 *w, struct w16_wnd *x, struct urect **v, int *cap);   // WS_CLIPSIBLINGS' rects; under `lock`   // under its siblings; takes `lock`   // a shown top-level window above the program's others; under `lock`
int w16_hit_code(enum w16_hit hit, unsigned edges);   // as WM_NCHITTEST's HT* code
void w16_client_rect(const struct w16_wnd *win, int *x, int *y, int *cw, int *ch);
// scale16.c: the scale in quarters (4 = 1x, 6 = 1.5x) and how a
// fractional one is drawn (w16prefs.h's W16_METHOD_*); a 1x length in
// the window's real pixels, and back.
extern int g_w16_q, g_w16_method;
int w16_up(int v);
int w16_down(int v);
// A POINT, unlike a length, goes up by the CEILING: the first window pixel whose truncating way back
// (w16_down's, an input's) lands on it, so SetCursorPos's pointer reads back as the point it set at
// any scale of 1x or more -- nearest rounding sent 1 to 0 at 1.25x. q in quarters, as g_w16_q.
static inline int w16_point_up(int v, int q) { return (v * q + 3) / 4; }
static inline int w16_point_down(int v, int q) { return v * 4 / q; }
extern int g_w16_desktop_frame;                   // toywm's frame, not 3.1's
void w16_frame_fit(const struct w16_wnd *win, int *w, int *h);   // a 3.1 outer size -> the window's
void w16_scale_blit(struct ugfx_surface *dst, int dx, int dy, const uint32_t *src, int w, int h,
                    int stride);
// A window's pixels kept at the scale between frames: each frame re-scales
// only what changed since the last (a dragged card, not the whole window)
// and copies the rest. Zeroed to start; w16_scaler_free() to end.
struct tap;
struct w16_scaler {
    uint32_t *prev, *out;          // the last 1x frame; the scaled one
    struct tap *tx, *ty;           // each screen column's and row's source pixels
    int w, h, W, H, method;
};
void w16_scaler_show(struct w16_scaler *sc, struct ugfx_surface *dst, int dx, int dy, const uint32_t *cur,
                     int w, int h);
// The same at `q` quarters rather than the program's scale (a fullscreen main window's fit).
void w16_scaler_show_q(struct w16_scaler *sc, struct ugfx_surface *dst, int dx, int dy, const uint32_t *cur,
                       int w, int h, int q);
// The same onto W x H, each axis its own scale (a DOS graphics mode's 4:3 picture).
void w16_scaler_show_to(struct w16_scaler *sc, struct ugfx_surface *dst, int dx, int dy, const uint32_t *cur,
                        int w, int h, int W, int H);
void w16_scaler_free(struct w16_scaler *sc);
// fx16.c: the screen effect (ui/ucrt.h) over a window's picture -- a Windows program's client area,
// a DOS program's screen -- run after the picture is drawn at its scale, over (x, y, w, h) in window
// pixels, a scanline per one of the picture's `src_lines`. A redraw that changed nothing under the
// glass copies the last result. `on` and the rect say where it last ran, for the pointer's mapping.
#include "ui/ucrt.h"
struct w16_fx {
    struct ucrt crt;
    int on, x, y, w, h;
    uint32_t *in, *out;               // the rect as drawn and as effected, kept
    size_t cap;
    int kept;
    struct ucrt_look look;
};
void w16_fx_draw(struct w16_fx *fx, struct ugfx_surface *s, int x, int y, int w, int h, int src_lines, int effect,
                 const struct ucrt_look *look);
// A window point the picture asked for (a warp) to where it shows on the curved glass, and a window
// point on the glass back to the picture's; unchanged off the glass, or with no curve.
void w16_fx_to_glass(const struct w16_fx *fx, int *x, int *y);
void w16_fx_from_glass(const struct w16_fx *fx, int *x, int *y);
void w16_fx_free(struct w16_fx *fx);
// Where a fullscreen main window's picture starts on the screen (w16.c); 0, 0 when it is not fullscreen.
void w16_full_origin(int *ox, int *oy);
int w16_dlgwin_any_open(struct w16 *w);         // a dialog has a toywm window of its own; under `lock`

// The control-menu box drawn at (x, y): grey, its bar outlined; navy while
// its menu is open. The main window's frame and a dialog's share it.
void w16_draw_sysbox(struct ugfx_surface *s, int x, int y, int w, int h, int open);
void w16_draw_child_sysbox(struct ugfx_surface *s, int x, int y, int w, int h, int open);   // a child's shorter bar
// The control-menu box, in window coordinates: what its menu drops from.
void w16_frame_sysbox(const struct w16_wnd *win, int *x, int *y, int *w, int *h);

// --- menu16.c / msgbox16.c (main thread) -------------------------------------
//
// Both draw into a toolkit popup (UUI_POPUP_NO_DECOR: the 3.1 look is
// square, hard-shadowed and its own), so they may reach past a small
// window. Input arrives in WINDOW coordinates, as uapp hands it on.

#define W16_MF_GRAYED    0x1
#define W16_MF_SEPARATOR 0x2
#define W16_MF_CHECKED   0x4
#define W16_MF_POPUP     0x8      // opens `sub`, a cascade, to its right
#define W16_CASCADE_DEPTH 8      // cascades deeper than this are grey: a menu may hold itself

// A CASCADE IS A MENU OF ITS OWN, owned by the item that opens it: hovering
// the item (or Right, Enter or its letter) opens it beside the row, Left or
// Esc closes just it, and a choice in it closes the whole chain and comes
// back from the TOP menu's call, as any item's id does.
struct w16_menu;
struct w16_menu_item {
    char *text;                   // "&Restore": & marks the mnemonic; allocated
    char *accel;                  // "Alt+F4", right-aligned; "" none; allocated
    unsigned flags;               // W16_MF_*
    unsigned id;                  // what choosing it returns (an SC_* here)
    struct w16_menu *sub;         // W16_MF_POPUP's cascade; allocated
};

struct w16_menu {
    struct w16_menu_item *item;   // as many as it has: w16_menu_add()
    int n, cap;
    int popup;                    // the uui_popup id; 0 closed
    int x, y, w, h;               // where it landed, window coordinates
    int sel;                      // the highlighted item, -1 none
    int armed;                    // a press began inside it
    int row_h;                    // a row's height in the system font, set as it opens
    int accel_x;                  // where the shortcut column starts, set with it
    struct w16_menu *open;        // the cascade open beside it, NULL none
};

void w16_menu_open(struct w16_menu *m, int ax, int ay, int aw, int ah, int by_key);
void w16_menu_close(struct w16_menu *m);
void w16_menu_draw(struct w16_menu *m);
// Into px, its m->w x m->h at 1x, as it shows: a program reading the screen sees an open menu (gdi16.c).
// Its items change only under `lock`, which the reader holds.
void w16_menu_paint(struct w16_menu *m, uint32_t *px);
// Each returns the chosen item's id, 0 for nothing chosen yet, and -1
// once the menu has closed without a choice. w16_menu_key also returns
// W16_MENU_LEFT or W16_MENU_RIGHT for an arrow a menu bar moves on.
#define W16_MENU_LEFT  ((unsigned)-2)
#define W16_MENU_RIGHT ((unsigned)-3)
// 1 when what the menu or a cascade open from it shows changed -- a lit
// item, a cascade opened or closed -- and it must be drawn again.
int w16_menu_motion(struct w16_menu *m, int x, int y);
int w16_menu_press(struct w16_menu *m, int x, int y);    // 1: inside, 0: outside (now closed)
unsigned w16_menu_release(struct w16_menu *m, int x, int y);
unsigned w16_menu_key(struct w16_menu *m, int key);      // KEY_* or a character
int w16_menu_open_p(const struct w16_menu *m);

// The control menu of the main window, its items enabled as its style and
// state allow, then the ones the program added (GetSystemMenu).
void w16_sysmenu_build(struct w16_menu *m, struct w16 *w);
void w16_sysmenu_build_for(struct w16_menu *m, struct w16 *w, const struct w16_wnd *win);
void w16_dlg_sysmenu_build(struct w16_menu *m);
void w16_child_sysmenu_build(struct w16_menu *m, const struct w16_wnd *win);   // a captioned child's, under `lock`     // a dialog's: Move, Close
// Main thread: the program's own control-menu items appended to `m`.
void w16_sysmenu_extra(struct w16 *w, struct w16_menu *m);
// Empties `m` (closed or not); then items are added one by one.
void w16_menu_clear(struct w16_menu *m);
void w16_menu_add(struct w16_menu *m, const char *text, const char *accel, unsigned id, unsigned flags);
// Adds an item that opens a cascade, and returns that cascade to fill
// (NULL out of memory: the item is left off).
struct w16_menu *w16_menu_add_sub(struct w16_menu *m, const char *text, unsigned flags);

struct w16_msgbox {
    char caption[48];
    char text[512];               // wrapped to the box; '\n' breaks
    int popup;
    int x, y, w, h;
    int btn_x, btn_y, btn_w, btn_h;
    int pressed;                  // the Close button is held down
    void (*on_dismiss)(void);     // the compositor closed it: taken as the button
};

void w16_msgbox_open(struct w16_msgbox *b, int win_w, int win_h);
void w16_msgbox_draw(struct w16_msgbox *b);
void w16_msgbox_close(struct w16_msgbox *b);
// 1 when the box is answered: its button released on it, Enter or Esc.
int w16_msgbox_press(struct w16_msgbox *b, int x, int y);
int w16_msgbox_release(struct w16_msgbox *b, int x, int y);
int w16_msgbox_key(struct w16_msgbox *b, int key);
// 3.1's STOP sign, 32 pixels square: the Error box's and MB_ICONHAND's.
void w16_stop_sign(struct ugfx_surface *s, int x, int y);

#endif
