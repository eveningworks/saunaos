// retrolauncher.c -- Retro Launcher: the Windows 3.x programs in a few folders,
// each with its own icon and how far w16 runs it, run with a double click
// and set up per program (docs/design/w16-design.md). A PAGE PER PROGRAM (the maintainer's B, 2026-12-27; Steam's
// shape): the games in their categories on the left, one entry a game (mains.c), and the chosen one's page
// beside them -- Run, what it last did, its own settings in cards (page.c). A category or All lists its
// programs as tiles or a Details table instead; an Options window holds the defaults (common/w16prefs.h, which
// w16 reads too). One bar: the menus are behind its ≡.
//
// THIS APP NEVER PARSES A PROGRAM. A Windows executable is hostile input;
// `w16 --check` reads it inside w16's sandbox and answers in plain lines
// -- its name, what it imports that w16 lacks, its icon as pixels -- and
// that answer is all this reads. A folder is checked a few programs a
// tick, so a big one fills in rather than holding the window shut.
//
// DOS PROGRAMS TOO (DOS stage 5, docs/design/dos-design.md): one list, the bar's All / MS-DOS / Windows 3.x
// narrowing it; a DOS program's page has its machine's settings -- speed, sound card, memory, EMS -- and what
// its last run used (dos.c).
//
// `retrolauncher FILE` runs that program and exits without a window: what the
// File Manager's Open does for an .exe (Handles= in its desktop entry).
// `retrolauncher --calls FILE` is the window listing what it imports
// (apps/apps/retrolauncher/calls.c), which the page's "Show its Windows calls" opens.
#include <stdarg.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "keyboard.h"
#include "rt/sys.h"
#include "media/icon_cache.h"
#include "base/uappend.h"
#include "base/uconf.h"
#include "media/uclip.h"
#include "media/uimg.h"
#include "base/ulistdir.h"
#include "base/ucue.h"
#include "base/uwalk.h"
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "base/ufileop.h"
#include "base/ulog.h"
#include "ui/utheme.h"
#include "ui/uui.h"
#include "ui/uui_button.h"
#include "ui/uui_crtpick.h"
#include "ui/uui_dialog.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_filedialog.h"
#include "ui/uui_grid.h"
#include "ui/uui_listedit.h"
#include "ui/uui_herocard.h"
#include "ui/uui_menubar.h"
#include "ui/uui_para.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_stdcmd.h"   // std=options
#include "base/udrive.h"
#include "base/uiso.h"
#include "ui/uui_nameask.h"
#include "ui/uui_builder.h"
#include "ui/uui_prefs.h"
#include "ui/uui_runask.h"
#include "ui/uui_tree.h"
#include "ui/uui_helptip.h"
#include "ui/uui_scrollview.h"
#include "ui/uui_focus.h"
#include "ui/uui_table.h"
#include "ui/uui_textbox.h"
#include "ui/uui_infobar.h"
#include "ui/uui_segmented.h"
#include "ui/uui_toolbar.h"
#include "common/w16prefs.h"
#include "apps/apps/retrolauncher/info.h"
#include "apps/apps/retrolauncher/page.h"
#include "apps/apps/retrolauncher/pics.h"
#include "apps/apps/retrolauncher/retrolauncher.h"
#include "base/udirs.h"

#define MISSING_SHOWN 3                      // the run card names this many; the calls window lists all

// A stand-in's note and the calls w16 answers that way: "CreateDC, Escape"
// share "no printer to draw on" when w16 says the same of both.
struct partly {
    char *names;
    char *note;
};

// Every string is allocated (prog_free()); `icon` is w16_icon()'s largest.
struct prog {
    char *path;
    char *name;                      // its description, else its file name
    char *title;                     // what its tile says: w16_short_title()
    char *custom;                    // the name given it (Program > Rename...), "" for none
    int by_file;                     // its title is its file's name: w16 found no other
    int dup_file;                    // another program's file has its file's name (prog_title())
    char *module;
    char *foreign;                   // not a Windows 3.x program: what it is ("a DOS program")
    int dos;                         // ...and one w16 runs in a DOS window (`foreign` says which kind)
    int folder;                      // which folder it was found in
    int checked;                     // `w16 --check` has answered
    int ok;                          // ...and it is a Win16 program
    int imports, has;                // `has` counts the stand-ins too
    int partly;                      // ...this many of it
    struct partly *part;             // by note, `npart` of them
    int npart;
    char *missing[MISSING_SHOWN];    // what is said: the name, else "USER.150"
    int nmissing;
    char *kinds;                     // "OpenComm\tSerial ports\n" for every missing call: what a stop was for
    uint32_t icon[32 * 32];
    int iw, ih;
    struct uimg small;               // the icon at a table row's height, made when first drawn
    // Its picture (pics.h): which, -1 none; `pic_known` 0 until looked for; as a tile and a sidebar row draw it.
    int pic_which, pic_known;
    long long pic_stamp;
    struct uimg pic_tile, pic_row;
    int pic_tw, pic_th;              // the tile it was fitted to
    int last;                        // 0 never run, 1 ended, 2 stopped
    long last_when;
    char *last_text;
    char *stop_call;                 // ...the call it lacked when it stopped: "ExitWindows"
    char **zeroed;                   // the calls answered 0 on that run: "USER.7 ExitWindows"
    int nzeroed;
    char *trace;                     // the trace that run wrote, while it is there
    // The DLLs it cannot start without (`w16 --check`'s `needs` lines): "VBRUN300.DLL", and what each
    // is ("Visual Basic 3.0 runtime"). Run is greyed while there is one.
    char **needs, **needs_what;
    int nneeds;
    int bad_copy;                    // Add file... copied one and w16 still cannot use it
    char *extender;                  // a DOS program's DOS extender ("DOS/4GW"), `w16 --check` says
    char **used;                     // its last run's `used ...` lines, "used " taken off (w16prefs.h)
    int nused;
    int exit_code, has_exit;         // ...and the code it ended with
    int refused;                     // ...and that it refused EMM386 (`refused emm386`): it wants HIMEM only
    int helper;                      // a DOS program in Windows' own directory: not offered (side_holdings())
    int windows;                     // ...but Windows itself: a WIN.COM w16 named (`dos` and `description`)
    int shown;                       // ...unless --show asked for it by name
    int stale;                       // its answer is the one kept for an older file or w16: asked again
    long long size;                  // the file's
    int entry;                       // the program whose entry it is behind; its own index: an entry (find_entries())
    int fav;                         // a favourite; on an entry, one of those behind it counts too (find_entries())
    int solo, others;                // the one entry of its folder; how many programs are behind it
    int info, info_gen, info_auto;   // which game it is (info_of()), and what that was worked out for
    char *info_title;
    int asking;                      // in the batch the worker is asking of w16 (ask_next())
};

static struct prog *g_prog;
static int g_nprog;
static int g_nasked;                         // programs asked of w16 since find_programs(): no answer kept
static int g_pics_owed = 1;                  // sidebar rows whose picture is not made yet, for pics_tick()
static int g_settle;                         // find_programs() ran: its `checked` line and cache save are owed
static int *g_view, g_nview;                 // the programs the sidebar's choice shows
static struct w16_prefs g_def;               // the defaults
static struct w16_folder *g_folders;         // the folders programs are listed from
static int g_nfolders;
static struct uapp *g_app;

enum { CMD_RUN = 1, CMD_ADD, CMD_REMOVE, CMD_REFRESH, CMD_CALLS,
       CMD_CHANGE, CMD_RENAME, CMD_UP, CMD_DOWN, CMD_VIEW_ICONS, CMD_VIEW_DETAILS,
       CMD_SORT_ASC, CMD_SORT_DESC, CMD_INSTALL, CMD_RUN_TRACE, CMD_RUN_SKIP, CMD_PROMPT,
       CMD_PROG_RENAME, CMD_CATMENU, CMD_CAT_NONE, CMD_CAT_NEW, CMD_SUBCAT, CMD_MOVEMENU, CMD_MOVE_TOP,
       CMD_MAKE_MAIN, CMD_ONE_ENTRY, CMD_PIC_KEEP, CMD_PIC_AUTO, CMD_INFO_GET, CMD_INFO_REMOVE, CMD_INFO_FIND, CMD_FAV, CMD_ADD_GAME, CMD_GAME_FOLDER, CMD_GAME_FILE,
       CMD_SORT0 /* + a column: nine of them */,
       CMD_CAT0 = 2000 /* + a category's index (cats.c): the Category menu */,
       CMD_MOVE0 = 1 << 24 /* + a category's index: the Move to menu */,
       CMD_OTHER0 = 1 << 25 /* + a program's index: "Other programs in this folder" */ };
enum { ID_MENU = 1, ID_TOOLBAR, ID_SIDEBAR, ID_GRID, ID_FILTER, ID_SCROLL, ID_PAGE, ID_SCALE, ID_VERSION, ID_FRAME,
       ID_TRACE, ID_RUN, ID_GEAR, ID_DOTS, ID_METHOD, ID_FONTS, ID_OPT_FONTCARD, ID_DRIVEC,
       ID_DRV_ADD, ID_DRV_CHANGE, ID_DRV_REMOVE, ID_TABLE, ID_STAR, ID_ZONE, ID_TELL, ID_SEARCH,
       ID_FOL_ADD, ID_FOL_CHANGE, ID_FOL_RENAME, ID_FOL_REMOVE, ID_FOL_UP, ID_FOL_DOWN, ID_SOUNDS, ID_SOUND, ID_HELP, ID_COLORS,
       ID_WINBAR, ID_MISSING, ID_DRV_TABLE, ID_DRV_TYPE, ID_DRV_LABEL,
       ID_CD, ID_CD_LETTER, ID_ADDFILE, ID_EFFECT, ID_DOS_SPEED, ID_DOS_CPU, ID_DOS_VIDEO, ID_DOS_SOUND, ID_DOS_SOUND2, ID_DOS_3D, ID_DOS_MEMORY, ID_DOS_MANAGER, ID_DOS_FULL, ID_DOS_FIT, ID_DOS_LOCK, ID_DOS_STEADY, ID_JIT, ID_DOS_JIT,
       ID_HELPTIP, ID_ABOUT, ID_CARD, ID_INFO_GO, ID_INFO_NO, ID_OPT_FX /* + UUI_CRTPICK_IDS */ };
// A LONE BUTTON'S CODE is BTN + its router id: on_command hears it beside the
// CMD_* below, so it sits between them and CMD_CAT0.
#define BTN 1000
#define BTN_IDS 200

static struct uui_menubar g_menu;

// --- Windows itself on drive C: ----------------------------------------------------
//
// Its programs, Control Panel and Help come from its own setup disks:
// /bin/wm/apps/wininstall (w16 --install) puts them there. Until it has,
// a bar above the list says so. USER.EXE in SYSTEM is the file every
// install has and no sample does.
#define WININSTALL_BIN "/bin/wm/apps/wininstall"
static struct uui_infobar g_winbar;
static int g_no_windows;

static void windows_check(const char *drive_c) {
    char path[W16_PATH_MAX + 32];
    struct stat st;
    snprintf(path, sizeof path, "%s/WINDOWS/SYSTEM/USER.EXE", drive_c);
    g_no_windows = stat(path, &st) != 0;
}
static struct uui_toolbar g_tb;
static struct uui_segmented g_system;        // All / MS-DOS / Windows 3.x
static struct uui_tree g_side;               // the games, in their categories and folders
static struct uui_grid g_grid;
static struct uui_table g_table;             // the Details view of the same list
static struct uui_textbox g_search;
static struct uui_focus g_focus;
static struct uui_focusable g_ring[4];       // the list (grid or table), the search box, the folders, the other view (set_ring_list())
#define NSET 12                              // the per-program settings: SETTINGS below
static struct uui_dropdown g_dd[NSET];
static struct uui_dropdown g_ddc;            // its drive C:, a folder rather than a choice
static struct uui_dropdown g_dcd, g_dcl;     // its own CD, and the letter it is at
#define NDOS 13                              // a DOS program's machine: DOS_SETTINGS below
static struct uui_dropdown g_dos[NDOS];
#define GEAR_BG ugfx_rgb(0x45, 0x48, 0x5C)    // on the band and on a picture, whatever the theme
#define STAR_GOLD ugfx_rgb(0xF2, 0xB8, 0x4B)
static struct uui_button g_run, g_star, g_gear, g_dots;   // the page's Run, the favourite star, its settings, and the ⋯: the rest
static struct uui_button g_addfile;          // "Add file...": the DLL it cannot start without
static struct uui_filedialog g_chooser;      // ~20 KB: file scope
// --- reading what w16 says -----------------------------------------------------

static const char *file_name(const char *path) {
    const char *b = strrchr(path, '/');
    return b ? b + 1 : path;
}

// `*to` = a copy of `s`, the old one freed; an allocation that fails
// leaves "" rather than NULL, so a draw never checks.
static void set_str(char **to, const char *s) {
    free(*to);
    *to = strdup(s ? s : "");
}

static const char *str(const char *s) { return s ? s : ""; }

static void prog_free(struct prog *p) {
    free(p->path); free(p->name); free(p->title); free(p->custom); free(p->module); free(p->last_text); free(p->foreign);
    free(p->stop_call); free(p->trace); free(p->extender);
    for (int i = 0; i < p->nzeroed; i++) free(p->zeroed[i]);
    free(p->zeroed);
    for (int i = 0; i < p->nused; i++) free(p->used[i]);
    free(p->used);
    for (int i = 0; i < p->nmissing; i++) {
        free(p->missing[i]);
    }
    for (int i = 0; i < p->npart; i++) {
        free(p->part[i].names); free(p->part[i].note);
    }
    free(p->part);
    free(p->kinds);
    for (int i = 0; i < p->nneeds; i++) { free(p->needs[i]); free(p->needs_what[i]); }
    free(p->needs);
    free(p->needs_what);
    free(p->info_title);
    uimg_free(&p->small);
    uimg_free(&p->pic_tile);
    uimg_free(&p->pic_row);
    memset(p, 0, sizeof *p);
}

// Its last-run record (w16prefs.h): how it ended, then the call it lacked, the calls answered 0 and the
// trace written, a line each.
static void read_last(struct prog *p) {
    char path[W16_PROG_PATH];
    w16_prog_last(p->path, path, sizeof path);
    p->last = 0;
    free(p->stop_call); p->stop_call = 0;
    free(p->trace); p->trace = 0;
    for (int i = 0; i < p->nzeroed; i++) free(p->zeroed[i]);
    free(p->zeroed); p->zeroed = 0; p->nzeroed = 0;
    for (int i = 0; i < p->nused; i++) free(p->used[i]);
    free(p->used); p->used = 0; p->nused = 0;
    p->has_exit = p->refused = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *line = 0;
    size_t cap = 0;
    if (getline(&line, &cap, f) > 0) {
        char *rest;
        p->last_when = strtol(line, &rest, 10);
        while (*rest == ' ') rest++;
        rest[strcspn(rest, "\n")] = 0;
        p->last = !strncmp(rest, "stopped", 7) ? 2 : 1;
        set_str(&p->last_text, p->last == 2 ? rest + (rest[7] ? 8 : 7) : "");
        // Its window closed by the person playing, or by "run it again": an end like any other (dosapp16.c).
        if (!strcmp(p->last_text, "by closing its window") || !strcmp(p->last_text, "to run it again")) p->last = 1;
    }
    while (getline(&line, &cap, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        size_t nm = strlen(W16_LAST_MISSING), nt = strlen(W16_LAST_TRACE), nz = strlen(W16_LAST_ZERO);
        struct stat st;
        if (!strncmp(line, W16_LAST_MISSING, nm)) {
            const char *call = line + nm, *sp = strchr(call, ' ');
            set_str(&p->stop_call, sp && sp[1] ? sp + 1 : call);   // its name, else "USER.7"
        } else if (!strncmp(line, W16_LAST_TRACE, nt)) {
            if (stat(line + nt, &st) == 0) set_str(&p->trace, line + nt);
        } else if (!strncmp(line, W16_LAST_ZERO, nz)) {
            char **g = realloc(p->zeroed, sizeof *p->zeroed * (size_t)(p->nzeroed + 1));
            char *c = g ? strdup(line + nz) : 0;
            if (g) p->zeroed = g;
            if (c) p->zeroed[p->nzeroed++] = c;
        } else if (!strncmp(line, W16_LAST_EXIT, strlen(W16_LAST_EXIT))) {
            p->exit_code = atoi(line + strlen(W16_LAST_EXIT));
            p->has_exit = 1;
        } else if (!strcmp(line, W16_LAST_REFUSED "emm386")) {
            p->refused = 1;
        } else if (!strncmp(line, W16_LAST_USED, strlen(W16_LAST_USED))) {
            char **g = realloc(p->used, sizeof *p->used * (size_t)(p->nused + 1));
            char *c = g ? strdup(line + strlen(W16_LAST_USED)) : 0;
            if (g) p->used = g;
            if (c) p->used[p->nused++] = c;
        }
    }
    free(line);
    fclose(f);
}

// "call partly GDI.38 Escape Printing<tab>a printer's call; refused": the
// name joins the row for its note, or starts one.
static void add_partly(struct prog *p, char *line) {
    char *note = strchr(line, '\t'), *name = strchr(line + 12, ' ');
    if (!note || !name || name > note) return;
    *note++ = 0;
    *name = 0;                                   // line + 12: "USER.121"
    char *end = strchr(++name, ' ');
    if (end) *end = 0;
    int i = 0;
    while (i < p->npart && strcmp(p->part[i].note, note)) i++;
    if (i == p->npart) {
        struct partly *g = realloc(p->part, sizeof *p->part * (size_t)(p->npart + 1));
        if (!g) return;
        p->part = g;
        p->part[i].names = strdup(name);
        p->part[i].note = strdup(note);
        if (!p->part[i].names || !p->part[i].note) {
            free(p->part[i].names); free(p->part[i].note);
            return;
        }
        p->npart++;
        return;
    }
    size_t n = strlen(p->part[i].names) + strlen(name) + 3;
    char *joined = malloc(n);
    if (!joined) return;
    snprintf(joined, n, "%s, %s", p->part[i].names, name);
    free(p->part[i].names);
    p->part[i].names = joined;
}

// "needs VBRUN300.DLL Visual Basic 3.0 runtime": the file, then what it is.
static void add_need(struct prog *p, const char *line) {
    const char *sp = strchr(line, ' ');
    char **g = realloc(p->needs, sizeof *p->needs * (size_t)(p->nneeds + 1));
    if (g) p->needs = g;
    char **h = g ? realloc(p->needs_what, sizeof *p->needs_what * (size_t)(p->nneeds + 1)) : 0;
    if (h) p->needs_what = h;
    if (!g || !h) return;
    char *file = sp ? strndup(line, (size_t)(sp - line)) : strdup(line), *what = strdup(sp ? sp + 1 : "");
    if (!file || !what) { free(file); free(what); return; }
    p->needs[p->nneeds] = file;
    p->needs_what[p->nneeds++] = what;
}

// "WATZEE.EXE" and "WRITE" as a person writes them: Watzee, Write. A name with a small letter in it is left.
static void plain_name(char *t) {
    size_t n = t ? strlen(t) : 0;
    int file = n > 4 && !strcasecmp(t + n - 4, ".EXE"), small = 0;
    if (file) t[n - 4] = 0;
    for (char *c = t; c && *c; c++) small |= *c >= 'a' && *c <= 'z';
    if ((!file && small) || n < 4 || !t || strpbrk(t, " 0123456789")) return;
    for (char *c = t; *c; c++)
        if (c > t && *c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
    if (*t >= 'a' && *t <= 'z') *t = (char)(*t - 32);
}

// `w16 --check PATH`'s lines into `p`.
// What w16's answer `out` (freed here; NULL: w16 could not be run) says `p` is.
static void take_answer(struct prog *p, char *out) {
    p->checked = 1;
    p->dos = 0;                                  // its name said DOS; only w16's `dos` line says it runs
    p->windows = 0;
    if (!p->name) set_str(&p->name, file_name(p->path));   // recheck() freed them; no answer keeps the file's
    if (!p->title) set_str(&p->title, file_name(p->path));
    if (!out) return;
    int icon_row = -1, described = 0;
    struct k_text kinds;
    uappend_grow(&kinds);
    for (char *line = out; line && *line; ) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (icon_row >= 0 && icon_row < p->ih) {
            for (int x = 0; x < p->iw && line[x * 8]; x++) {
                char hex[9];
                memcpy(hex, line + x * 8, 8);
                hex[8] = 0;
                p->icon[icon_row * p->iw + x] = (uint32_t)strtoul(hex, 0, 16);
            }
            icon_row++;
        } else if (!strncmp(line, "module ", 7)) {
            set_str(&p->module, line + 7);
            p->ok = 1;
        } else if (!strncmp(line, "foreign ", 8)) {
            set_str(&p->foreign, line + 8);
        } else if (!strncmp(line, "dos ", 4)) {
            set_str(&p->foreign, line + 4);
            p->dos = 1;
        } else if (!strncmp(line, "extender ", 9)) {
            set_str(&p->extender, line + 9);
        } else if (!strncmp(line, "description ", 12)) {
            set_str(&p->name, line + 12);
            described = 1;
        } else if (!strncmp(line, "imports ", 8)) {
            p->imports = atoi(line + 8);
        } else if (!strncmp(line, "has ", 4)) {
            p->has = atoi(line + 4);
        } else if (!strncmp(line, "partly ", 7)) {
            p->partly = atoi(line + 7);
        } else if (!strncmp(line, "call partly ", 12)) {
            add_partly(p, line);
        } else if (!strncmp(line, "call missing ", 13)) {
            char *nm = strchr(line + 13, ' '), *kind = nm ? strchr(nm + 1, ' ') : 0;
            if (kind) k_append(&kinds, "%.*s\t%s\n", (int)(kind - nm - 1), nm + 1, kind + 1);
            if (p->nmissing < MISSING_SHOWN) {
                // "call missing USER.150 LoadMenu Menus": the name, else USER.150
                int i = p->nmissing++;
                char *imp = line + 13, *name = strchr(imp, ' ');
                char *end = name ? strchr(name + 1, ' ') : 0;
                p->missing[i] = 0;
                if (end) *end = 0;
                if (name) *name++ = 0;
                set_str(&p->missing[i], name && name[0] != '?' ? name : imp);
            }
        } else if (!strncmp(line, "needs ", 6)) {
            add_need(p, line + 6);
        } else if (!strncmp(line, "icon ", 5)) {
            int w = 0, h = 0;
            sscanf(line + 5, "%d %d", &w, &h);
            if (w > 0 && h > 0 && w <= 32 && h <= 32) { p->iw = w; p->ih = h; icon_row = 0; }
        }
        line = nl ? nl + 1 : 0;
    }
    free(out);
    free(p->kinds);
    p->kinds = uappend_take(&kinds);
    // A DOS program is called by its file -- unless w16 named it: Windows' own WIN.COM.
    p->windows = p->dos && described;
    if (!p->name || !p->name[0] || (p->dos && !described)) set_str(&p->name, file_name(p->path));
    // "Microsoft Windows Notepad Application File (c)1990" is Notepad in the lists; a description that is a
    // sentence ("Utility for easily selecting special characters.") is no name, and its file's is.
    p->by_file = !strcmp(p->name, file_name(p->path));
    free(p->title);
    p->title = p->windows ? strdup(p->name) : w16_short_title(p->name);   // the short title drops "Windows"
    size_t tl = strlen(str(p->title));
    if (tl && p->title[tl - 1] == '.' && strchr(p->title, ' ')) {
        set_str(&p->title, file_name(p->path));
        p->by_file = 1;
    }
    if (!p->dos) plain_name(p->title);
    read_last(p);
}

// Asked of w16 when the answer it gave before is not kept or no longer current (check.c).
static void check(struct prog *p) {
    int current;
    char *out = retro_cache_peek(p->path, &current);
    if (out && !current) { free(out); out = 0; }
    if (!out) g_nasked++;
    p->asking = 0;                               // answered here: a batch out for it brings nothing new
    take_answer(p, out ? out : retro_check_kept(p->path));
}


// A DRIVE THAT IS A DISC IMAGE: a file, an ISO 9660 image. Its folder is where it is mounted, asked of
// automountd the first time the list is built; until it answers, the drive has a row and no programs.
static int drive_is_image(const char *path) {
    struct stat st;
    return path[0] && stat(path, &st) == 0 && !S_ISDIR(st.st_mode) && uiso_is_image(path) == 1;
}

static char g_asked[W16_DRIVES][W16_PATH_MAX];   // each image's mount, asked once

// Where drive `i`'s disc image is mounted, into `out`; 0 (and asked for) when it is not yet.
static int image_root(int i, const char *image, char *out, size_t cap) {
    if (udrive_image_point(image, out, cap)) return 1;
    if (strcmp(g_asked[i], image) != 0) {
        snprintf(g_asked[i], sizeof g_asked[i], "%s", image);
        udrive_ask_mount_image(image);
    }
    return 0;
}

// A drive's label: the disc's for an image, else w16_drive_label()'s.
static int any_drive_label(const struct w16_prefs *p, char d, const char *root, char *out) {
    if (d >= 'D' && d < 'D' + W16_DRIVES && !p->label[d - 'D'][0] && root && drive_is_image(root)) {
        char l[64];
        int k = 0;
        if (uiso_label(root, l, sizeof l) == 0)
            for (const char *c = l; *c && k < W16_LABEL_MAX - 1; c++)
                if (w16_label_char(*c)) out[k++] = (char)w16_label_char(*c);
        out[k] = 0;
        if (k) return 1;
    }
    return w16_drive_label(p, d, root, out);
}

// THE CD-ROM DRIVES ARE LISTED TOO, each its own sidebar row under Drives, while its folder is there: the
// programs anywhere on it, as a disc's setup and its program are seldom in its root. A row's id is
// DRIVE_ID0 plus the letter's place after D:, never a folder's index; nothing of it is saved.
#define DRIVE_ID0 10000
static int is_drive_id(int id) { return id >= DRIVE_ID0 && id < DRIVE_ID0 + W16_DRIVES; }
static char g_drive_name[W16_DRIVES][W16_LABEL_MAX + 4];   // "D: DKMMSCIE", what its row says
static int g_prog_cap;

// `path` listed under `folder`; 0 when the list could not grow.
static int add_prog(const char *path, int folder, long long size) {
    if (g_nprog == g_prog_cap) {
        int c = g_prog_cap ? g_prog_cap * 2 : 64;
        struct prog *g = realloc(g_prog, sizeof *g_prog * (size_t)c);
        if (g) g_prog = g;
        int *v = g ? realloc(g_view, sizeof *g_view * (size_t)c) : 0;
        if (v) g_view = v;
        if (!g || !v) return 0;
        g_prog_cap = c;
    }
    struct prog *p = &g_prog[g_nprog];
    memset(p, 0, sizeof *p);
    if (!(p->path = strdup(path))) return 0;
    set_str(&p->name, file_name(path));
    set_str(&p->title, file_name(path));
    char given[128];
    w16_prog_name(path, given, sizeof given);
    set_str(&p->custom, given);
    p->folder = folder;
    p->size = size;
    p->entry = g_nprog;
    p->dos = retro_dos_by_name(path);            // an .exe is known once checked
    p->exit_code = -1;
    g_nprog++;
    return 1;
}

// A drive's walk: each .exe below its folder, unless a folder of the list has it already.
static int drive_entry(void *ctx, const char *path, const struct ulist_entry *e) {
    if (e->is_dir) return 1;
    if (!retro_is_program(e->name)) return 1;
    for (int i = 0; i < g_nprog; i++)
        if (!strcmp(g_prog[i].path, path)) return 1;
    return add_prog(path, *(const int *)ctx, (long long)e->size) ? 1 : -1;
}

static int *g_cells, g_ncells;               // the icon view's cells (build_cells()): programs, by their index
static int chosen_prog(void);
static int row_of(int p);
static char *g_kept;                         // the chosen program over find_programs(), which empties the list...
static int g_kept_row;                       // ...and its place in it
static void find_programs(void) {
    if (chosen_prog() >= 0) {
        g_kept_row = row_of(chosen_prog());
        free(g_kept);
        g_kept = strdup(g_prog[chosen_prog()].path);
    }
    for (int i = 0; i < g_nprog; i++) prog_free(&g_prog[i]);
    g_nprog = g_nasked = g_ncells = 0;
    g_settle = g_pics_owed = 1;
    g_nview = 0;                             // the list is stale: nothing is selected until build_view()
    for (int f = 0; f < g_nfolders; f++) {
        const char *dir = g_folders[f].path;
        struct ulist_entry *ents;
        int n = ulistdir(dir, &ents), more = 1;
        for (int i = 0; i < n && more; i++) {
            if (!retro_is_program(ents[i].name)) continue;
            size_t len = strlen(dir) + strlen(ents[i].name) + 2;
            char *path = malloc(len);
            if (path) snprintf(path, len, "%s/%s", dir, ents[i].name);
            more = path && add_prog(path, f, (long long)ents[i].size);
            free(path);
        }
        free(n >= 0 ? ents : 0);
    }
    static struct uwalk walk;                    // several KB: not on the stack
    for (int i = 0; i < W16_DRIVES; i++) {
        g_drive_name[i][0] = 0;
        const char *root = g_def.drive[i];
        if (!root[0] || !w16_prefs_is_cd(&g_def, (char)('D' + i))) continue;
        char label[W16_LABEL_MAX], point[64];
        int image = drive_is_image(root);
        any_drive_label(&g_def, (char)('D' + i), root, label);
        if (image) {
            snprintf(g_drive_name[i], sizeof g_drive_name[i], "%c: %s", 'D' + i, label);
            if (!image_root(i, root, point, sizeof point)) continue;   // its row, its programs once mounted
            root = point;
        }
        if (!uwalk_begin(&walk, root)) continue;
        snprintf(g_drive_name[i], sizeof g_drive_name[i], "%c: %s", 'D' + i, label);
        int id = DRIVE_ID0 + i;
        while (uwalk_step(&walk, drive_entry, &id)) {}
        uwalk_end(&walk);
    }
    // What w16 answered before, at once: the list and the sidebar right from the first frame, and
    // on_tick() asks w16 only of what is new or changed -- a changed one shown by its old answer
    // until then, so its row does not leave the list to come back.
    for (int i = 0; i < g_nprog; i++) {
        int current;
        char *out = retro_cache_peek(g_prog[i].path, &current);
        if (!out) continue;
        take_answer(&g_prog[i], out);
        g_prog[i].stale = !current;
    }
    for (int i = 0; i < g_nprog; i++)
        for (int j = 0; j < g_nprog && !g_prog[i].dup_file; j++)
            g_prog[i].dup_file = j != i && !strcasecmp(file_name(g_prog[i].path), file_name(g_prog[j].path));
}

// --- the sidebar: every game and program, in the categories you make -------------------------------------
//
// ONE FOLDER LIST, ONE TREE (the maintainer's B, 2026-12-27; the two systems' sections went): a folder whose
// programs are one game is that game's row -- its id the folder's index, so a drag or a right click means the
// folder -- and a folder of separate programs is a heading with a row for each. The bar's All / MS-DOS /
// Windows 3.x says which programs count (`g_filter`). A DOS program in WINDOWS' OWN DIRECTORY (one holding
// WIN.COM or KRNL386.EXE) is Windows' helper -- EMM386, SMARTDRV, MSD -- and is not offered unless it was asked
// for by name (--show); WIN.COM itself is offered, as Windows (w16 names it).
//
// THE WINDOW SHOWS A PAGE OR A LIST: `g_page` is the program whose page it is, by its path -- a re-read list
// moves the programs -- and NULL while a heading's programs are listed (`g_list_id`, that row's id).
enum { SYS_NONE = -1, SYS_WIN, SYS_DOS };
static int g_filter = SYS_NONE;              // SYS_NONE: both
static char *g_page;
enum { ALL_ID = -1, HOME_ID = -2, SYS_ID = -3, FAV_ID = -4 };   // rows that are no folder, drive, category or program
static int g_list_id = HOME_ID;
static char *g_list_path;                    // ...and a folder's path: its id is its place, which moves (list_follow())
// A CATEGORY's row (the maintainer's C1: categories you make, each folder in one; nested since 2026-12-11)
// is CAT_ID0 plus its index in the category table (cats.c); selecting it lists every program in it or below it.
#define CAT_ID0 (1 << 16)
#define PROG_ID0 (1 << 20)                   // + a program's index: a row of a folder of separate programs
static int is_cat_id(int id) { return id >= CAT_ID0 && id < CAT_ID0 + rcat_count(); }
static const char *folder_cat(int f) { return f >= 0 && f < g_nfolders && g_folders[f].cat ? g_folders[f].cat : ""; }
static const char *cat_of_id(int id) { return is_cat_id(id) ? rcat_path(id - CAT_ID0) : ""; }
// Is folder `f` in the category row `id` stands for, or below it?
static int in_cat(int f, int id) { return is_cat_id(id) && rcat_under(folder_cat(f), cat_of_id(id)); }
static struct prog *prog_of_id(int id) { return id >= PROG_ID0 && id < PROG_ID0 + g_nprog ? &g_prog[id - PROG_ID0] : 0; }

// SYSTEM TOOLS (the maintainer's 1B, 2026-12-27): what nobody plays is one closed heading at the sidebar's foot, and
// in no list but its own and a search's. That is the top category called System, the samples, Windows' and DOS' own
// directories where they are in no category, and the drives. While there is nothing else, nothing is set apart.
#define SYS_CAT "System"
static int g_apart;                          // there are both: the heading is shown
static unsigned char *g_sys_folder;          // per folder, worked out by find_system()
static int sys_cat(void) { return rcat_find(SYS_CAT, sizeof SYS_CAT - 1); }
static int sys_row(void) { int c = sys_cat(); return c >= 0 ? CAT_ID0 + c : SYS_ID; }   // the heading's id
static int is_system(int folder) {
    return g_apart && (is_drive_id(folder) || (folder >= 0 && folder < g_nfolders && g_sys_folder && g_sys_folder[folder]));
}

// DOS by its name or once w16 says so, Windows until checked, neither when it is some other program (a Win32 one).
static int prog_sys(const struct prog *p) { return p->dos ? SYS_DOS : !p->checked || p->ok ? SYS_WIN : SYS_NONE; }

static struct uui_tree_node *g_rows;         // All, then the games, the headings and what is under them, the drives
static char **g_labels;                      // the rows' labels, copies: an answer from w16 frees a program's title
static int g_nlabels;
static char (*g_counts)[8];                 // ...and a heading's count, a slot a row
static int *g_slot_n;                        // per folder, then per drive: how many entries the filter lets through
static int g_side_slots;

// What a folder is called: its own name, else the folder's.
static const char *folder_label(const struct w16_folder *f) {
    if (f->name[0]) return f->name;
    if (!strcmp(f->path, "/usr/share/w16/dos")) return "DOS samples";
    return !strcmp(f->path, "/usr/share/w16") ? "Samples" : file_name(f->path);
}

// A program's folder (or CD-ROM drive) by its id, as its row says it.
static const char *folder_name(int id) {
    if (is_drive_id(id)) return g_drive_name[id - DRIVE_ID0];
    return id >= 0 && id < g_nfolders ? folder_label(&g_folders[id]) : "";
}

// What a program is called: the name given it; for the game its folder is, the name given the folder, and for a
// DOS one named like its folder that folder's; else its title -- and when that is only its file name and another
// program's file has the same name (one player in each music disk's folder), its folder's name.
static const char *prog_title(const struct prog *p) {
    if (p->custom && p->custom[0]) return p->custom;
    if (p->solo && g_folders[p->folder].name[0]) return g_folders[p->folder].name;
    if (p->solo && p->dos && !p->windows && rmain_like(file_name(p->path), g_folders[p->folder].path, ""))
        return folder_name(p->folder);
    const char *t = str(p->title);
    if (p->solo && p->dup_file && (p->by_file || !p->title) && folder_name(p->folder)[0]) return folder_name(p->folder);
    return t;
}

// The slot a program's folder or drive is.
static int prog_slot(const struct prog *p) { return is_drive_id(p->folder) ? g_nfolders + p->folder - DRIVE_ID0 : p->folder; }

// A program as the lists show it: a DOS helper in neither system (find_helpers() says which are).
static int listed_sys(const struct prog *p) {
    int sys = prog_sys(p);
    return sys == SYS_DOS && p->helper ? SYS_NONE : sys;
}

// Is it an entry the lists show now: a game, or a program of its own, of the chosen system?
static int is_entry(const struct prog *p) { return p->entry == (int)(p - g_prog); }
static int listed(const struct prog *p) {
    int sys = listed_sys(p);
    return is_entry(p) && sys != SYS_NONE && (g_filter == SYS_NONE || sys == g_filter);
}

// Do `a` and `b` lie in the same directory? (A CD-ROM drive's programs are anywhere below its root.)
static int same_dir(const char *a, const char *b) {
    const char *sa = strrchr(a, '/'), *sb = strrchr(b, '/');
    return sa && sb && sa - a == sb - b && !strncmp(a, b, (size_t)(sa - a));
}

// Is `path` one of the files that make its directory Windows' own?
static int windows_own(const char *path) {
    const char *n = file_name(path);
    return !strcasecmp(n, "WIN.COM") || !strcasecmp(n, "KRNL386.EXE");
}

// Which DOS programs are Windows' helpers.
static void find_helpers(void) {
    for (int i = 0; i < g_nprog; i++) {
        struct prog *p = &g_prog[i];
        p->helper = 0;
        for (int j = 0; p->dos && !p->shown && !p->windows && j < g_nprog && !p->helper; j++)
            p->helper = g_prog[j].folder == p->folder && same_dir(g_prog[j].path, p->path) && windows_own(g_prog[j].path);
    }
}

// --- one entry per game (mains.c), and what the person said of a folder -----------------------------------
//
// `mains` in the launcher's state: "FILE:folder" entries between '|' -- the folder's game is FILE -- and
// "*FILE:folder", its programs separate, FILE the game it was before. A folder without one is by the rule.
static struct rconf_list g_mains;

static int main_at(const char *dir) {
    for (int i = 0; i < g_mains.n; i++) {
        const char *c = strchr(g_mains.s[i], ':');
        if (c && !strcmp(c + 1, dir)) return i;
    }
    return -1;
}

// What is said of folder `dir` is `said` from now on -- "FILE", "*FILE", or NULL: nothing, the rule decides.
static void main_set(const char *dir, const char *said) {
    char *e = 0;
    if (said && asprintf(&e, "%s:%s", said, dir) < 0) return;
    int i = main_at(dir);
    if (i < 0 && !e) return;
    if (i >= 0) rconf_list_drop(&g_mains, i);
    if (e) rconf_list_add(&g_mains, e);
    free(e);
    rconf_list_save("mains", &g_mains);
}

// What is said of folder `dir`, without the folder; NULL for nothing. Allocated.
static char *main_said(const char *dir) {
    int i = main_at(dir);
    return i < 0 ? 0 : strndup(g_mains.s[i], strcspn(g_mains.s[i], ":"));
}

// Is folder `f` a place of many programs whatever they are called -- Windows' own directory?
static int folder_is_windows(int f) {
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].folder == f && windows_own(g_prog[i].path)) return 1;
    return 0;
}

// FAVOURITES: `favourites` in the launcher's state, the programs' paths. A star is the ENTRY's: another main program
// for the folder keeps it, and a folder split into its programs leaves it on the one it was given.
static struct rconf_list g_favs;
static int fav_at(const char *path) {
    for (int i = 0; i < g_favs.n; i++)
        if (!strcmp(g_favs.s[i], path)) return i;
    return -1;
}

// Each program's `entry` -- the game it is part of, itself when it is its own -- and `solo`, `others`.
static void find_entries(void) {
    find_helpers();
    int *at = malloc(sizeof *at * (size_t)(g_nprog + 1));
    struct rmain_file *c = malloc(sizeof *c * (size_t)(g_nprog + 1));
    for (int i = 0; i < g_nprog; i++) { g_prog[i].entry = i; g_prog[i].solo = g_prog[i].others = 0; }
    for (int f = 0; at && c && f < g_nfolders; f++) {
        int n = 0, k = -1;
        for (int i = 0; i < g_nprog; i++)
            if (g_prog[i].folder == f && listed_sys(&g_prog[i]) != SYS_NONE) {
                c[n] = (struct rmain_file){ file_name(g_prog[i].path), g_prog[i].size, g_prog[i].last != 0 };
                at[n++] = i;
            }
        if (!n || folder_is_windows(f)) continue;
        int said = main_at(g_folders[f].path);
        for (int i = 0; said >= 0 && i < n && k < 0; i++) {
            size_t len = strlen(c[i].file);
            if (!strncmp(g_mains.s[said], c[i].file, len) && g_mains.s[said][len] == ':') k = i;
        }
        if (k < 0 && !(said >= 0 && g_mains.s[said][0] == '*')) k = rmain_pick(g_folders[f].path, g_folders[f].name, c, n);
        if (k < 0) continue;
        for (int i = 0; i < n; i++) g_prog[at[i]].entry = at[k];
        g_prog[at[k]].solo = 1;
        g_prog[at[k]].others = n - 1;
    }
    for (int i = 0; i < g_nprog; i++) g_prog[i].fav = fav_at(g_prog[i].path) >= 0;
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].fav) g_prog[g_prog[i].entry].fav = 1;
    free(at);
    free(c);
}

// The game folder `f` is, or NULL: a folder of separate programs, or of none.
static struct prog *folder_game(int f) {
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].folder == f && g_prog[i].solo) return &g_prog[i];
    return 0;
}

// Which folders are the system's, by what they hold; after find_entries().
static void find_system(void) {
    g_apart = 0;
    free(g_sys_folder);
    g_sys_folder = calloc((size_t)g_nfolders + 1, 1);
    for (int f = 0; g_sys_folder && f < g_nfolders; f++) {
        const char *cat = folder_cat(f);
        int dos = 0;                             // DOS' own directory: commands no game brings along, both of them
        for (int i = 0; !cat[0] && i < g_nprog; i++)
            if (g_prog[i].folder == f)
                dos |= (!strcasecmp(file_name(g_prog[i].path), "XCOPY.EXE") ? 1 : 0) |
                       (!strcasecmp(file_name(g_prog[i].path), "FORMAT.COM") ? 2 : 0);
        g_sys_folder[f] = cat[0] ? rcat_under(cat, SYS_CAT)
                                 : dos == 3 || folder_is_windows(f) || !strncmp(g_folders[f].path, "/usr/share/w16", 14);
    }
    int mine = 0, others = 0;
    for (int i = 0; i < g_nprog; i++) {
        int f = g_prog[i].folder;
        if (!is_entry(&g_prog[i]) || listed_sys(&g_prog[i]) == SYS_NONE) continue;
        if (is_drive_id(f) || (f >= 0 && f < g_nfolders && g_sys_folder && g_sys_folder[f])) others = 1;
        else mine = 1;
    }
    g_apart = mine && others;
}

static struct ask_job *g_job;
static int checks_pending(void) {
    if (g_job) return 1;
    for (int i = 0; i < g_nprog; i++)
        if (!g_prog[i].checked || g_prog[i].stale) return 1;
    return 0;
}

// --- the search, which the sidebar and the lists both follow ------------------------------------------

static int ci_has(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

static int text_matches(const struct prog *p, const char *q) {
    return ci_has(prog_title(p), q) || ci_has(str(p->title), q) || ci_has(str(p->name), q) ||
           ci_has(file_name(p->path), q) || ci_has(str(p->module), q);
}

// The search matches what a person might type for an entry: its name, its description, its file name, its
// module -- and those of the programs behind it.
static int matches(const struct prog *p, const char *q) {
    if (!q[0] || text_matches(p, q)) return 1;
    for (int i = 0; p->others && i < g_nprog; i++)
        if (g_prog[i].entry == p->entry && text_matches(&g_prog[i], q)) return 1;
    return 0;
}

// --- open and closed headings, kept in the launcher's state (cats.c) ----------------------------------
//
// A category is closed when either of the old sidebar's two sections had it so ('0', '1'). A folder of separate
// programs is open unless it is long, or as it was last left ('2' closed, '3' open).
#define LONG_FOLDER 12
static int cat_closed(const char *path) { return rcat_closed(0, path) || rcat_closed(1, path); }
static int slot_closed(int slot) {
    const char *path = slot < g_nfolders ? g_folders[slot].path : g_drive_name[slot - g_nfolders];
    return rcat_closed(2, path) || (g_slot_n[slot] > LONG_FOLDER && !rcat_closed(3, path));
}

// Heading `id` opened or closed, kept.
#define SYS_KEY "*system"                    // its closed state's name: no folder's path
static void set_closed(int id, int closed) {
    if (g_apart && id == sys_row()) { rcat_set_closed(3, SYS_KEY, !closed); return; }   // closed until opened
    if (is_cat_id(id)) {
        rcat_set_closed(0, cat_of_id(id), closed);
        if (!closed) rcat_set_closed(1, cat_of_id(id), 0);
        return;
    }
    const char *path = is_drive_id(id) ? g_drive_name[id - DRIVE_ID0] : id >= 0 && id < g_nfolders ? g_folders[id].path : 0;
    if (!path || strchr(path, '|')) return;
    rcat_set_closed(2, path, closed);
    rcat_set_closed(3, path, !closed);
}

static void cat_menu_follow(void);
static void relist(void);
static void choose(int id);

// --- the rows ----------------------------------------------------------------------------------------------
//
// Under a category come its folders and sub-categories in order of first appearance, then its empty ones. At
// the top the games in no category come first -- a tile in no heading, after one, would look like it was under
// it -- then the headings, the CD-ROM drives last. A category is listed when something under it is, or, empty,
// when nothing is searched for or filtered.

// The rows being built: build_sidebar()'s, for emit_level() and emit_cat().
struct side_build {
    int n;                                   // the rows so far
    unsigned char *done_f, *done_c, *shown;  // folders and categories placed; categories listed
};

static const struct uimg *row_picture(struct prog *p, int px);
static int side_icon_px(void) { return ugfx_px(19); }

static struct uui_tree_node *add_row(struct side_build *b, const char *label, int depth, int id) {
    g_labels[b->n] = strdup(label);
    g_rows[b->n] = (struct uui_tree_node){ .label = g_labels[b->n] ? g_labels[b->n] : "", .depth = depth, .id = id };
    g_nlabels = b->n + 1;
    return &g_rows[b->n++];
}

static void add_count(struct uui_tree_node *r, int n) {
    char *t = g_counts[r - g_rows];
    snprintf(t, sizeof g_counts[0], "%d", n);
    r->note = t;
}

// --- the programs' pictures (pics.h) -----------------------------------------------------------------------
//
// w16 WRITES THEM AS A PROGRAM RUNS; one with none of its own has the title screen its game information names (info.h),
// fetched the first time it is looked for. A tile on screen reads its own as it is drawn, once; the sidebar's rows are made a few milliseconds a tick (pics_tick()), so a start waits for none.
static int side_tile_w(void) { return ugfx_px(29); }
static int side_tile_h(void) { return ugfx_px(22); }

#define PIC_INFO W16_PIC_COUNT               // a picture not w16's: the game information's
static int games_cat(void) { return rcat_find("Games", 5); }

// Which game `p` is (info.h), or -1. Looked for only in the category Games: elsewhere the likest name is a wrong one.
static int info_of(struct prog *p) {
    int gen = rinfo_gen(), look = is_entry(p) && games_cat() >= 0 && in_cat(p->folder, CAT_ID0 + games_cat());
    if (!gen || !p->checked) return -1;          // whether it is DOS counts, and is w16's to say
    look |= p->dos << 1;
    if (p->info_gen != gen || p->info_auto != look || !p->info_title || strcmp(p->info_title, prog_title(p))) {
        set_str(&p->info_title, prog_title(p));
        p->info = rinfo_game(p->path, prog_title(p), p->dos, look & 1);
        p->info_gen = gen;
        p->info_auto = look;
    }
    return p->info;
}

static int pic_look(struct prog *p, long long *stamp) {
    int which = p->last ? rpic_find(p->path, stamp) : -1;
    return which >= 0 ? which : rinfo_picture(info_of(p), GINFO_SHOT, stamp) ? PIC_INFO : -1;
}

static int pic_of(struct prog *p) {
    if (!p->checked) return -1;                  // until then neither its last run nor its system is known
    if (!p->pic_known) p->pic_which = pic_look(p, &p->pic_stamp);
    p->pic_known = 1;
    return p->pic_which;
}

static void pic_forget(struct prog *p) {
    uimg_free(&p->pic_tile);
    uimg_free(&p->pic_row);
    memset(&p->pic_tile, 0, sizeof p->pic_tile);
    memset(&p->pic_row, 0, sizeof p->pic_row);
    p->pic_known = p->pic_tw = p->pic_th = 0;
}

// One that cannot be read is none, and is not tried again until its file changes.
static int pic_read(struct prog *p, struct uimg *im) {
    if (pic_of(p) < 0) return -1;
    if ((p->pic_which == PIC_INFO ? rinfo_picture_load(info_of(p), GINFO_SHOT, im) : rpic_load(p->path, p->pic_which, im)) == 0)
        return 0;
    p->pic_which = -1;
    return -1;
}

static void pic_row_make(struct prog *p, const struct uimg *im) {
    rpic_fit(im, 1, side_tile_w(), side_tile_h(), &p->pic_row);   // all of its tile: the tree rounds it
}

static const struct uimg *pic_tile(struct prog *p, int w, int h) {
    if (pic_of(p) < 0) return 0;
    if (!p->pic_tile.px || p->pic_tw != w || p->pic_th != h) {
        struct uimg im;
        if (pic_read(p, &im) < 0) return 0;
        int in = p->dos ? 0 : ugfx_px(8);
        p->pic_tw = w;
        p->pic_th = h;
        if (rpic_fit(&im, p->dos, w - 2 * in, h - 2 * in, &p->pic_tile) < 0) p->pic_which = -1;
        uimg_free(&im);
    }
    return p->pic_tile.px ? &p->pic_tile : 0;
}

#define PICS_TICK_NS 6000000u
// 1 when the last of them was made: the rows are to be built again.
static int pics_tick(void) {
    if (!g_pics_owed) return 0;
    uint64_t end = sys_monotonic_ns() + PICS_TICK_NS;
    int n = 0;
    for (int i = 0; i < g_nprog; i++) {
        struct prog *p = &g_prog[i];
        struct uimg im;
        if (p->pic_row.px) { n++; continue; }
        if (pic_of(p) < 0) continue;
        if (sys_monotonic_ns() > end) return 0;            // the rest at the next tick
        if (pic_read(p, &im) < 0) continue;
        pic_row_make(p, &im);
        uimg_free(&im);
        if (!p->pic_row.px) p->pic_which = -1;   // no memory: not tried for ever
        else n++;
    }
    g_pics_owed = 0;
    ulogf("retrolauncher: pictures seen %d\n", n);   // a test waits on it
    return 1;
}
// Back from a program, or a choice made: the pictures that are others now are read again.
static void pics_changed(void) {
    for (int i = 0; i < g_nprog; i++) {
        long long stamp = 0;
        struct prog *p = &g_prog[i];
        if (!p->pic_known) continue;
        int which = pic_look(p, &stamp);
        if (which != p->pic_which || stamp != p->pic_stamp) pic_forget(p);
    }
    g_pics_owed = 1;
}

// A program's row: its picture on a tile, and its name.
static void add_game(struct side_build *b, struct prog *p, int depth, int id) {
    struct uui_tree_node *r = add_row(b, prog_title(p), depth, id);
    r->tile = 1;
    if (p->pic_row.px) r->img = &p->pic_row;
    else if (p->dos) r->icon = retro_dos_icon(p->path);
    else if (!(r->img = row_picture(p, side_icon_px()))) r->icon = "win16";
}

static int title_cmp(const void *pa, const void *pb) {
    const struct prog *a = &g_prog[*(const int *)pa], *b = &g_prog[*(const int *)pb];
    int r = strcasecmp(prog_title(a), prog_title(b));
    return r ? r : strcmp(a->path, b->path);
}

// A folder of separate programs, or a drive: its heading, and a row for each while it is open.
static void emit_slot(struct side_build *b, int slot, int depth) {
    int id = slot < g_nfolders ? slot : DRIVE_ID0 + slot - g_nfolders;
    const char *q = uui_textbox_text(&g_search);
    int closed = !g_slot_n[slot] || (!q[0] && slot_closed(slot));
    struct uui_tree_node *r = add_row(b, folder_name(id), depth, id);
    r->kind = closed ? UUI_TREE_CLOSED : UUI_TREE_OPEN;
    r->bold = 1;
    add_count(r, g_slot_n[slot]);
    int *at = closed ? 0 : malloc(sizeof *at * (size_t)g_nprog), n = 0;
    for (int i = 0; at && i < g_nprog; i++)
        if (prog_slot(&g_prog[i]) == slot && listed(&g_prog[i]) && matches(&g_prog[i], q)) at[n++] = i;
    if (at) qsort(at, (size_t)n, sizeof *at, title_cmp);
    for (int i = 0; i < n; i++) add_game(b, &g_prog[at[i]], depth + 1, PROG_ID0 + at[i]);
    free(at);
}

// Is folder `j` in the rows: with something to show -- or empty, while nothing narrows them?
static int folder_shown(int j) {
    if (g_slot_n[j]) return 1;
    if (g_filter != SYS_NONE || uui_textbox_text(&g_search)[0]) return 0;
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].folder == j && listed_sys(&g_prog[i]) != SYS_NONE) return 0;
    return 1;
}

// The child of category `p` (-1 the top) that category path `cat` is or lies below, or -1.
static int child_toward(int p, const char *cat) {
    size_t from = 0;
    if (p >= 0) {
        if (!rcat_under(cat, rcat_path(p)) || !strcmp(cat, rcat_path(p))) return -1;
        from = strlen(rcat_path(p)) + 1;
    } else if (!cat[0]) {
        return -1;
    }
    const char *end = strchr(cat + from, '/');
    return rcat_find(cat, end ? (size_t)(end - cat) : strlen(cat));
}

static void emit_level(struct side_build *b, int p, int depth);

static void emit_cat(struct side_build *b, int c, int depth) {
    b->done_c[c] = 1;
    const char *path = rcat_path(c);
    int kids = 0, n = 0;
    for (int j = 0; j < g_nfolders; j++)
        if (folder_shown(j) && rcat_under(folder_cat(j), path)) { kids = 1; n += g_slot_n[j]; }
    for (int k = c + 1; k < rcat_count() && !kids; k++) kids = rcat_parent(k) == c && b->shown[k];
    // An empty one looks closed: nothing is under it. A search opens every one.
    int closed = !kids || (!uui_textbox_text(&g_search)[0] && cat_closed(path));
    struct uui_tree_node *r = add_row(b, rcat_leaf(path), depth, CAT_ID0 + c);
    r->kind = closed ? UUI_TREE_CLOSED : UUI_TREE_OPEN;
    r->bold = 1;
    add_count(r, n);
    if (!closed) emit_level(b, c, depth + 1);
}

static void emit_folder(struct side_build *b, int j, int depth) {
    struct prog *game = folder_game(j);
    b->done_f[j] = 1;
    if (game) add_game(b, game, depth, j);
    else emit_slot(b, j, depth);
}

// The rows under category `p` (-1: the top level) at `depth`.
static void emit_level(struct side_build *b, int p, int depth) {
    const char *path = p >= 0 ? rcat_path(p) : "";
    for (int j = 0; p < 0 && j < g_nfolders; j++)
        if (folder_shown(j) && !folder_cat(j)[0] && folder_game(j) && !is_system(j)) emit_folder(b, j, depth);
    for (int j = 0; j < g_nfolders; j++) {
        if (b->done_f[j] || !folder_shown(j) || (p < 0 && is_system(j))) continue;
        if (!strcmp(folder_cat(j), path)) { emit_folder(b, j, depth); continue; }
        int c = child_toward(p, folder_cat(j));
        if (c >= 0 && !b->done_c[c]) emit_cat(b, c, depth);
    }
    for (int c = p + 1; c < rcat_count(); c++)   // a child comes after its parent in the table
        if (rcat_parent(c) == p && b->shown[c] && !b->done_c[c]) emit_cat(b, c, depth);
    if (p < 0 && g_apart) return;                // the drives are among the system tools
    for (int d = 0; p < 0 && d < W16_DRIVES; d++)
        if (g_drive_name[d][0] && (g_slot_n[g_nfolders + d] || (g_filter == SYS_NONE && !uui_textbox_text(&g_search)[0])))
            emit_slot(b, g_nfolders + d, 0);
}

// System tools, the last row: its category's own rows, then the system's folders in none, then the drives.
static void emit_system(struct side_build *b) {
    const char *q = uui_textbox_text(&g_search);
    int c = sys_cat(), n = 0;
    for (int j = 0; j < g_nfolders + W16_DRIVES; j++)
        if (j >= g_nfolders || is_system(j)) n += g_slot_n[j];
    if (!n && (q[0] || g_filter != SYS_NONE)) return;
    int closed = !n || (!q[0] && !rcat_closed(3, SYS_KEY));
    struct uui_tree_node *r = add_row(b, "System tools", 0, sys_row());
    r->kind = closed ? UUI_TREE_CLOSED : UUI_TREE_OPEN;
    r->bold = 1;
    add_count(r, n);
    if (closed) return;
    if (c >= 0) emit_level(b, c, 1);
    for (int j = 0; j < g_nfolders; j++)
        if (is_system(j) && !folder_cat(j)[0] && folder_shown(j)) emit_folder(b, j, 1);
    for (int d = 0; d < W16_DRIVES; d++)
        if (g_drive_name[d][0] && (g_slot_n[g_nfolders + d] || (g_filter == SYS_NONE && !q[0])))
            emit_slot(b, g_nfolders + d, 1);
}

static struct prog *page_prog(void) {
    for (int i = 0; g_page && i < g_nprog; i++)
        if (!strcmp(g_prog[i].path, g_page)) return &g_prog[i];
    return 0;
}

// The row a program is: its folder's when it is the folder's game or behind it.
static int prog_row(const struct prog *p) {
    const struct prog *e = &g_prog[p->entry];
    return e->solo ? e->folder : PROG_ID0 + p->entry;
}

// Row `id` chosen, else the innermost heading above it that has a row (a closed one hides what is below it).
static int select_shown(int id) {
    uui_tree_select_id(&g_side, id);
    if (uui_tree_selected_id(&g_side) == id) return 1;
    const struct prog *pr = prog_of_id(id);
    if (pr) {
        uui_tree_select_id(&g_side, pr->folder);
        if (uui_tree_selected_id(&g_side) == pr->folder) return 1;
        id = pr->folder;
    }
    int cat = is_cat_id(id), done = 0;
    char *p = strdup(cat ? cat_of_id(id) : folder_cat(id));
    if (!p) return 0;
    if (cat) p[rcat_parent_len(p)] = 0;
    for (; p[0] && !done; p[rcat_parent_len(p)] = 0) {
        int c = rcat_find(p, strlen(p));
        if (c < 0) continue;
        uui_tree_select_id(&g_side, CAT_ID0 + c);
        done = uui_tree_selected_id(&g_side) == CAT_ID0 + c;
    }
    free(p);
    if (!done && !cat && is_system(id)) {
        uui_tree_select_id(&g_side, sys_row());
        done = uui_tree_selected_id(&g_side) == sys_row();
    }
    return done;
}

// The sidebar's choice from what the window shows: the page's program, or the heading listed.
static int g_side_said = -1;                 // the row chosen by the program itself: a row that differs is a person's choice
static int g_side_toggled;                   // the event on its way is a heading's arrow, which opens nothing
static void select_current(void) {
    const struct prog *p = page_prog();
    if (!select_shown(p ? prog_row(p) : g_list_id)) g_side.selected = -1;
    g_side_said = uui_tree_selected_id(&g_side);
}

// THE CHOSEN ROW IS SCROLLED TO once the sidebar has a height: at the start until the checks are in (they reorder
// the rows), and when a cleared search brings the others back. A scroll by hand ends it.
static int g_reveal = 1;
static void reveal_shown(void) {
    if (!g_reveal || g_side.h <= 0) return;
    int was = g_side.selected;
    g_side.selected = -1;                        // choosing what is chosen already scrolls nothing
    select_current();
    if (g_side.selected < 0) g_side.selected = was;
    if (!g_settle) g_reveal = 0;
}

// The rows, for a test to read, when they changed: "All programs, DOOM, Games/, Games/Shooters/, Samples:, Clock" --
// a category as its full path and "/", a folder of separate programs or a drive with ":", before what is in it.
static void log_rows(int n) {
    static char *was;
    struct k_text t;
    uappend_grow(&t);
    for (int i = 0; i < n; i++) {
        int cat = is_cat_id(g_rows[i].id);
        k_append(&t, "%s%s%s", i ? ", " : "", cat ? cat_of_id(g_rows[i].id) : g_rows[i].label,
                 cat ? "/" : g_rows[i].bold ? ":" : "");
    }
    char *now = uappend_take(&t);
    if (!now) return;
    if (!was || strcmp(was, now)) ulogf("retrolauncher: sidebar: %s\n", now);
    free(was);
    was = now;
}

// Rebuilt whenever the folders, the drives, the search or what a program is changes.
static void build_sidebar(void) {
    int slots = g_nfolders + W16_DRIVES;
    // A category listed is held by its path: a new table may give it another index.
    char *was_cat = is_cat_id(g_list_id) ? strdup(cat_of_id(g_list_id)) : 0;
    if (rcat_build(g_folders, g_nfolders)) {
        cat_menu_follow();
        if (was_cat) {
            int c = rcat_find(was_cat, strlen(was_cat));
            g_list_id = c >= 0 ? CAT_ID0 + c : -1;
        }
    }
    free(was_cat);
    find_entries();
    find_system();
    if (g_list_id == SYS_ID && (!g_apart || sys_cat() >= 0)) g_list_id = g_apart ? sys_row() : ALL_ID;
    int nc = rcat_count(), max = 4 + slots + nc + g_nprog;
    unsigned char *done = calloc((size_t)slots, 1), *dc = calloc((size_t)nc + 1, 1), *shown = calloc((size_t)nc + 1, 1);
    int *count = realloc(g_slot_n, sizeof *count * (size_t)slots);
    if (count) g_slot_n = count;
    struct uui_tree_node *g = done && dc && shown && count ? malloc(sizeof *g * (size_t)max) : 0;
    char **l = g ? calloc((size_t)max, sizeof *l) : 0, (*cn)[8] = l ? malloc(sizeof *cn * (size_t)max) : 0;
    if (!cn) { free(done); free(dc); free(shown); free(g); free(l); return; }
    for (int i = 0; i < g_nlabels; i++) free(g_labels[i]);
    free(g_labels);
    free(g_rows);
    free(g_counts);
    g_counts = cn;
    g_labels = l;
    g_rows = g;
    g_nlabels = 0;
    g_side_slots = slots;
    const char *q = uui_textbox_text(&g_search);
    int all = 0, favs = 0;
    memset(g_slot_n, 0, sizeof *g_slot_n * (size_t)slots);
    for (int i = 0; i < g_nprog; i++) {
        int slot = prog_slot(&g_prog[i]);
        if (slot < 0 || slot >= slots || !listed(&g_prog[i]) || !matches(&g_prog[i], q)) continue;
        g_slot_n[slot]++;
        all += !is_system(g_prog[i].folder);
        favs += g_prog[i].fav;
    }
    for (int c = 0; c < nc; c++) {               // parents first: an empty one is listed where its parent is
        for (int j = 0; j < g_nfolders && !shown[c]; j++)
            shown[c] = folder_shown(j) && rcat_under(folder_cat(j), rcat_path(c));
        if (!shown[c] && rcat_vacant(c) && g_filter == SYS_NONE && !q[0])
            shown[c] = rcat_parent(c) < 0 || shown[rcat_parent(c)];
    }
    struct side_build b = { 0, done, dc, shown };
    struct uui_tree_node *top_row = add_row(&b, "Home", 0, HOME_ID);
    top_row->tile = 1;
    top_row->icon = "tb-home";
    top_row = add_row(&b, "Favourites", 0, FAV_ID);
    add_count(top_row, favs);
    top_row->tile = 1;
    top_row->icon = "cat-favourites";
    top_row = add_row(&b, g_apart ? "All my programs" : "All programs", 0, ALL_ID);
    add_count(top_row, all);
    top_row->tile = 1;
    top_row->icon = "cat-all";
    if (g_apart && sys_cat() >= 0) dc[sys_cat()] = 1;    // emit_system()'s
    emit_level(&b, -1, 0);
    if (g_apart) emit_system(&b);
    free(done);
    free(dc);
    free(shown);
    uui_tree_set_nodes_keep(&g_side, g_rows, b.n);   // a rebuild under the checks keeps where it was scrolled
    int top = g_side.top;
    select_current();
    g_side.top = top;
    log_rows(b.n);
}

static void build_view(void);
static void fill_page(void);
static void log_list(const char *why);

// A heading's arrow: open or closed, kept, and the rows again.
static void side_toggled(void *ctx, int id, int expand) {
    (void)ctx;
    g_side_toggled = 1;
    set_closed(id, !expand);
    build_sidebar();
    if (g_app) uapp_redraw(g_app);
}

// Every closed heading above row `id` opened; 1 if any was.
static int open_to(int id) {
    int opened = 0;
    const struct prog *pr = prog_of_id(id);
    if (pr) {
        int slot = prog_slot(pr);
        if (slot >= 0 && slot < g_side_slots && slot_closed(slot)) { set_closed(pr->folder, 0); opened = 1; }
        id = pr->folder;
    }
    int cat = is_cat_id(id);
    if (!cat && is_system(id) && !rcat_closed(3, SYS_KEY)) { set_closed(sys_row(), 0); opened = 1; }
    char *p = strdup(cat ? cat_of_id(id) : folder_cat(id));
    if (!p) return opened;
    if (cat) p[rcat_parent_len(p)] = 0;
    for (; p[0]; p[rcat_parent_len(p)] = 0)
        if (cat_closed(p)) {
            int c = rcat_find(p, strlen(p));
            if (c < 0) continue;
            set_closed(CAT_ID0 + c, 0);
            opened = 1;
        }
    free(p);
    return opened;
}

static void page_opened(const struct prog *p);

// A folder just shown program by program, for the bar on its page: the folder, its game's name, and what was
// said of it before (NULL: nothing). Until another page or a list is opened.
static char *g_undo_dir, *g_undo_name, *g_undo_said;
static void undo_drop(void) {
    free(g_undo_dir);
    free(g_undo_said);
    g_undo_dir = g_undo_said = 0;
}

// The page of program `p`, remembered for the next start.
static void show_page(const struct prog *p) {
    if (g_page && !strcmp(g_page, p->path)) return;
    undo_drop();
    free(g_page);
    g_page = strdup(p->path);
    page_opened(p);
    ulogf("retrolauncher: page %s\n", file_name(p->path));
}

// What row `id` stands for shown: a game's page, or what a heading holds. Its headings open.
static void choose(int id) {
    struct prog *p = prog_of_id(id);
    if (!p && id >= 0 && id < g_nfolders) p = folder_game(id);
    if (p) {
        show_page(p);
    } else {
        undo_drop();
        free(g_page);
        g_page = 0;
        int was = g_list_id;
        g_list_id = is_cat_id(id) || is_drive_id(id) || (id >= 0 && id < g_nfolders) || id == HOME_ID || id == SYS_ID || id == FAV_ID ? id : ALL_ID;
        if (g_list_id != was) g_grid.scroll = 0;     // another list, from its top
        set_str(&g_list_path, id >= 0 && id < g_nfolders ? g_folders[id].path : "");
    }
    if (open_to(id)) build_sidebar();
    select_current();
}

// --- the order, the search, and the list's two views --------------------------------
//
// THE ICON VIEW'S CELLS ARE NOT g_view ITSELF: Home puts two shelves over it and a category parts it by its
// sub-categories (build_cells()), so a program may have several cells; the Details table shows g_view as it is.
//
// ONE LIST, TWO VIEWS: g_view is the programs the folder choice and the search
// let through, in the order g_sort says, and the icon grid and the Details table
// both show it -- their selections are the same program, kept so by sync_sel().

// The Details view's columns; the Sort by menu and a header click name the same nine. Calls
// and Stand-ins start hidden: a 1280-wide window has room for four.
enum { COL_NAME, COL_FILE, COL_CALLS, COL_MISSING, COL_STANDINS, COL_LAST, COL_STATUS, COL_FOLDER, COL_DESC,
       COL_COUNT };
static const struct uui_table_column COLS[COL_COUNT] = {
    { "Name",        0,  UUI_TALIGN_LEFT,  "name",        UUI_TCOL_LOCKED },
    { "File",        9,  UUI_TALIGN_LEFT,  "file",        0 },
    { "Calls",       5,  UUI_TALIGN_RIGHT, "calls",       UUI_TCOL_HIDDEN },
    { "Missing",     7,  UUI_TALIGN_RIGHT, "missing",     0 },
    { "Stand-ins",   8,  UUI_TALIGN_RIGHT, "standins",    UUI_TCOL_HIDDEN },
    { "Last run",    12, UUI_TALIGN_LEFT,  "last",        0 },
    { "Status",      20, UUI_TALIGN_LEFT,  "status",      UUI_TCOL_HIDDEN },
    { "Folder",      14, UUI_TALIGN_LEFT,  "folder",      UUI_TCOL_HIDDEN },
    { "Description", 30, UUI_TALIGN_LEFT,  "description", UUI_TCOL_HIDDEN },
};

static int g_details;                        // the Details view is showing, not the icons
static int g_sort = COL_NAME, g_sort_desc;   // the order both views show
static int g_nfolder_progs;                  // what the folder choice offered, before the search
static char g_applied[UUI_TEXTBOX_MAX];      // the search the list was last built for

// The how-far badge: red when it last stopped, green when it ran to the end
// last time or w16 has every call in full, amber when some are stand-ins,
// grey when some are missing.
static uint32_t badge_of(const struct prog *p) {
    int missing = p->imports - p->has;
    // A DOS program has no calls to count: how its last run went, grey until it has run.
    if (p->dos && p->checked && !p->nneeds && p->last != 2)
        return p->last ? utheme_action(UTHEME_ACT_CREATE) : uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    return !p->checked ? UTHEME_OUTLINE
         : p->nneeds ? utheme_severity(UTHEME_SEV_WARNING)
         : p->last == 2 ? utheme_severity(UTHEME_SEV_ERROR)
         : p->last == 1 || (!missing && !p->partly) ? utheme_action(UTHEME_ACT_CREATE)
         : missing ? uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED)
         : utheme_severity(UTHEME_SEV_WARNING);
}

// How a program is likely to run, in plain words; the calls behind it are its Details'.
static const char *verdict(const struct prog *p) {
    return p->imports > p->has ? "May not work" : p->partly ? "Should run fine" : "Runs well";
}

// The Status column.
static void status_text(const struct prog *p, char *st, size_t cap) {
    if (!p->checked) snprintf(st, cap, "Checking...");
    else if (p->nneeds) snprintf(st, cap, "Needs %s", p->needs[0]);
    else if (p->last == 2) snprintf(st, cap, "Stopped last time");
    else if (p->dos && !p->last) snprintf(st, cap, "Not run yet");
    else if (p->dos && !p->has_exit && !p->nused) snprintf(st, cap, "Ran last time");   // a record from before
    else if (p->dos) retro_dos_summary(p->used, p->nused, st, cap);   // "VGA \xb7 Sound Blaster"
    else snprintf(st, cap, "%s", p->imports > p->has && p->last == 1 ? "Ran last time" : verdict(p));
}

static void last_when_text(long when, char *out, size_t cap);
// A tile's second line: when it last ran, unless something is wrong.
static void tile_text(const struct prog *p, char *st, size_t cap) {
    if (!p->checked || p->nneeds || p->last == 2) { status_text(p, st, cap); return; }
    if (p->last) {
        last_when_text(p->last_when, st, cap);
        if (st[0] >= 'a' && st[0] <= 'z') st[0] = (char)(st[0] - 32);
        return;
    }
    snprintf(st, cap, "%s", !p->dos && p->imports > p->has ? verdict(p) : "Never run");
}

static void when_text(const struct prog *p, char *out, size_t cap) {
    out[0] = 0;
    if (!p->last) { snprintf(out, cap, "Never"); return; }
    time_t tt = (time_t)p->last_when;
    struct tm *tm = localtime(&tt);
    if (tm) strftime(out, cap, "%Y-%m-%d", tm);
}

// How the Status column orders: worst last, programs not yet checked first.
static int status_rank(const struct prog *p) {
    if (p->dos && p->checked) return p->last == 2 || p->nneeds ? 4 : p->last ? 1 : 3;
    return !p->checked ? -1 : p->last == 2 || p->nneeds ? 4 : p->imports > p->has ? 3 : p->partly ? 2 : 1;
}

// Two programs by one column, ascending; ties fall to the name and then the path, so a
// sort is the same order every time.
static int cmp_prog(const struct prog *a, const struct prog *b, int col) {
    long x = 0, y = 0;
    switch (col) {
    case COL_FILE: { int r = strcasecmp(file_name(a->path), file_name(b->path)); if (r) return r; break; }
    case COL_DESC: { int r = strcasecmp(str(a->name), str(b->name)); if (r) return r; break; }
    case COL_CALLS:    x = a->checked ? a->imports : -1;             y = b->checked ? b->imports : -1; break;
    case COL_MISSING:  x = a->checked ? a->imports - a->has : -1;    y = b->checked ? b->imports - b->has : -1; break;
    case COL_STANDINS: x = a->checked ? a->partly : -1;              y = b->checked ? b->partly : -1; break;
    case COL_LAST:     x = a->last ? a->last_when : 0;               y = b->last ? b->last_when : 0; break;
    case COL_STATUS:   x = status_rank(a);                           y = status_rank(b); break;
    case COL_FOLDER:   x = a->folder;                                y = b->folder; break;
    default: break;
    }
    if (x != y) return x < y ? -1 : 1;
    int r = strcasecmp(prog_title(a), prog_title(b));
    return r ? r : strcmp(str(a->path), str(b->path));
}

static int view_cmp(const void *pa, const void *pb) {
    int r = cmp_prog(&g_prog[*(const int *)pa], &g_prog[*(const int *)pb], g_sort);
    return g_sort_desc ? -r : r;
}


// Which of Home's shelves a cell is on, or the list itself: a program may be on all three.
enum { SHELF_RECENT, SHELF_FAV, SHELF_LIST };
struct shelf { int kind, id; char *title; char note[40]; };   // `id`: the list its title opens
static struct shelf *g_shelf;
static struct uui_grid_section *g_sec;       // ...and as the grid draws it, one for one
static int g_nsec, g_cell_cols;              // the columns the shelves were cut to
static char g_sort_said[40];                 // "Sort: Name"

static int cell_kind(int cell) {
    for (int k = 0; k < g_nsec; k++) {
        if (cell < g_sec[k].count) return g_shelf[k].kind;
        cell -= g_sec[k].count;
    }
    return SHELF_LIST;
}

// Program `p`'s cell, on `kind` if it is there; -1 when it is in none.
static int cell_of(int p, int kind) {
    int any = -1;
    for (int i = 0; i < g_ncells; i++)
        if (g_cells[i] == p) {
            if (cell_kind(i) == kind) return i;
            any = i;
        }
    return any;
}

// The list's chosen program, by its index; -1 none. In Details it is the table's or, on Home, one of the shelves' over
// it: the other has none (sync_sel()).
static int chosen_prog(void) {
    int t = g_table.selected, c = g_grid.selected;
    if (g_details && t >= 0) return t < g_nview ? g_view[t] : -1;
    return c >= 0 && c < g_ncells ? g_cells[c] : -1;
}

// Program `p`'s place in g_view, or -1.
static int row_of(int p) {
    for (int i = 0; p >= 0 && i < g_nview; i++) if (g_view[i] == p) return i;
    return -1;
}

// The program a command is for: the page's, else the list's choice.
static struct prog *cur(void) {
    if (g_page) return page_prog();
    int p = chosen_prog();
    return p >= 0 ? &g_prog[p] : 0;
}

// Run can start it: a Windows 3.x program w16 read, or a DOS one, with no file it cannot start without.
static int runnable(const struct prog *p) { return p && (p->ok || (p->dos && p->checked)) && !p->nneeds; }

// Whichever view was just used moved the selection; the other follows, to the same program.
static void sync_sel(void) {
    if (g_page) return;
    if (!g_details) g_table.selected = row_of(chosen_prog());
    else if (g_table.selected >= 0) g_grid.selected = -1;
}

// The table orders itself; g_view is in that order already, so the two agree.
static int table_cmp(void *ctx, int a, int b, int col) {
    (void)ctx;
    return cmp_prog(&g_prog[g_view[a]], &g_prog[g_view[b]], col);
}

static void apply_sort(void) { uui_table_set_sort(&g_table, g_sort, g_sort_desc ? -1 : 1); }

// The list rebuilt: the folder's programs the search lets through, sorted. The selection
// stays on the program at `keep` (a path) when it is still listed; else on the first one
// of a search, so Enter runs the top hit, and on the nearest row otherwise.
//
// Home's list is the category called Games and what is in no category, else everything not the system's. A search from Home
// or from All looks everywhere.
static int g_home_games;                     // Games holds something: Home is it, and the games in no category yet
static int in_shown_list(int folder, int want, int searching) {
    if (want == HOME_ID || want == ALL_ID) {
        if (searching) return 1;
        return !is_system(folder) && (want == ALL_ID || !g_home_games || !folder_cat(folder)[0] ||
                                      in_cat(folder, CAT_ID0 + games_cat()));
    }
    if (g_apart && want == sys_row()) return is_system(folder);
    return folder == want || in_cat(folder, want);
}

// --- the icon view's cells: shelves, groups, or one list ----------------------------------------------------
//
// HOME is what ran last, the favourites and the games, a row at most of the first two. A CATEGORY WITH
// SUB-CATEGORIES (the maintainer's K1, 2026-12-27) is what is in itself, then each sub-category's under its heading, in the
// sidebar's order. Every other list, and what a search found, is one section. IN DETAILS the table is the list, and the
// grid is Home's shelves alone, over it: as many as leave the table its room (layout()).
#define RECENT 5
static const char *list_title(void);
static int g_mx = -1, g_my = -1;             // the pointer, on_motion()'s

static void add_shelf(int kind, int id, const char *title, int count, const char *note) {
    struct shelf *h = realloc(g_shelf, sizeof *h * (size_t)(g_nsec + 1));
    if (h) g_shelf = h;
    struct uui_grid_section *g = realloc(g_sec, sizeof *g * (size_t)(g_nsec + 1));
    if (g) g_sec = g;
    if (!h || !g) return;
    h[g_nsec] = (struct shelf){ .kind = kind, .id = id, .title = strdup(title) };
    snprintf(h[g_nsec].note, sizeof h[g_nsec].note, "%s", note);
    g[g_nsec++] = (struct uui_grid_section){ .count = count };
}

// The five that ran last, newest first, after the cells there are; how many.
static int put_recent(int most) {
    int *rec = g_cells + g_ncells, n = 0;
    for (int i = 0; i < g_nprog; i++) {
        if (!g_prog[i].last || !listed(&g_prog[i])) continue;
        int at = n;
        while (at > 0 && g_prog[rec[at - 1]].last_when < g_prog[i].last_when) at--;
        if (at == most) continue;
        if (n < most) n++;
        for (int k = n - 1; k > at; k--) rec[k] = rec[k - 1];
        rec[at] = i;
    }
    return n;
}

// The direct sub-category of `cat` program `p` is in or below; -1: in `cat` itself.
static int group_of(const struct prog *p, int cat) { return child_toward(cat, folder_cat(p->folder)); }

static void sections_say(void);
static int g_shelves_fit = 2;                // in Details

// The cells and their sections again from g_view, program `sel` chosen where `kind` says. The grid keeps its scroll.
static void build_cells(int sel, int kind) {
    int *c = realloc(g_cells, sizeof *c * (size_t)(g_nprog * 2 + RECENT + 1));
    if (!c) return;
    g_cells = c;
    uui_grid_set_sections(&g_grid, 0, 0);
    for (int k = 0; k < g_nsec; k++) free(g_shelf[k].title);
    g_nsec = g_ncells = 0;
    int lit = g_grid.hot >= 0;
    char note[40];
    int cols = g_cell_cols = uui_grid_columns(&g_grid), plain = g_applied[0] != 0;
    if (g_list_id == HOME_ID && !plain) {
        int n = put_recent(cols < RECENT ? cols : RECENT);
        if (g_details && !g_shelves_fit) n = 0;
        if (n) add_shelf(SHELF_RECENT, HOME_ID, "Last played", n, "");
        g_ncells += n;
        int *fav = g_cells + g_ncells;
        n = 0;
        for (int i = 0; i < g_nprog; i++) if (g_prog[i].fav && listed(&g_prog[i])) fav[n++] = i;
        qsort(fav, (size_t)n, sizeof *fav, view_cmp);
        snprintf(note, sizeof note, "%d program%s", n, n == 1 ? "" : "s");
        if (g_details && g_nsec >= g_shelves_fit) n = 0;
        if (n) add_shelf(SHELF_FAV, FAV_ID, "Favourites", n < cols ? n : cols, note);
        g_ncells += n < cols ? n : cols;
    }
    int cat = is_cat_id(g_list_id) && !plain && !(g_apart && g_list_id == sys_row()) ? g_list_id - CAT_ID0 : -1, own = 0;
    for (int i = 0; !g_details && i < g_nview; i++)
        if (cat < 0 || group_of(&g_prog[g_view[i]], cat) < 0) { g_cells[g_ncells++] = g_view[i]; own++; }
    if (!g_details) add_shelf(SHELF_LIST, g_list_id, list_title(), own, "");
    for (int k = cat + 1; !g_details && cat >= 0 && k < rcat_count(); k++) {   // a child comes after its parent in the table
        int n = 0;
        for (int i = 0; rcat_parent(k) == cat && i < g_nview; i++)
            if (group_of(&g_prog[g_view[i]], cat) == k) { g_cells[g_ncells++] = g_view[i]; n++; }
        if (!n) continue;
        snprintf(note, sizeof note, "%d", n);
        add_shelf(SHELF_LIST, CAT_ID0 + k, rcat_leaf(rcat_path(k)), n, note);
    }
    sections_say();
    uui_grid_set_sections(&g_grid, g_sec, g_nsec);
    uui_grid_set(&g_grid, g_ncells, g_grid.cell, 0);
    g_grid.selected = sel < 0 || (g_details && kind == SHELF_LIST) ? -1 : cell_of(sel, kind);
    if (lit) g_grid.hot = uui_grid_cell_at(&g_grid, g_mx, g_my);
}

// "54 programs", "3 of 54 match", or how a first favourite is made.
static void list_note(char *out, size_t cap) {
    if (g_applied[0]) snprintf(out, cap, "%d of %d match", g_nview, g_nfolder_progs);
    else if (g_list_id == FAV_ID && !g_nview) snprintf(out, cap, "none yet: the star beside Run");
    else snprintf(out, cap, "%d program%s", g_nview, g_nview == 1 ? "" : "s");
}

// The sections' words, their strings in g_shelf where they stay while the array does.
static void sections_say(void) {
    snprintf(g_sort_said, sizeof g_sort_said, "Sort: %s", COLS[g_sort].title);
    int main = 1;                                // the list's own title comes before its groups
    for (int k = 0; k < g_nsec; k++) {
        struct uui_grid_section *g = &g_sec[k];
        int list = g_shelf[k].kind == SHELF_LIST, title = list && main;
        if (title) {
            list_note(g_shelf[k].note, sizeof g_shelf[k].note);
            main = 0;
        }
        g->title = str(g_shelf[k].title);
        g->note = g_shelf[k].note[0] ? g_shelf[k].note : 0;
        g->big = !list || title;
        g->opens = g_shelf[k].kind == SHELF_FAV || (list && !title);
        g->action = title && g_nview > 1 ? g_sort_said : 0;
    }
}

static void list_again(const char *keep) {
    const char *q = uui_textbox_text(&g_search);
    int want = g_page ? ALL_ID : g_list_id, was = g_grid.selected;
    int old = g_kept ? g_kept_row : row_of(chosen_prog());   // its place in the list, whatever shelf it was chosen on
    int kind = was >= 0 && was < g_ncells ? cell_kind(was) : SHELF_LIST;
    g_home_games = 0;
    for (int i = 0; games_cat() >= 0 && i < g_nprog && !g_home_games; i++)
        g_home_games = listed(&g_prog[i]) && in_cat(g_prog[i].folder, CAT_ID0 + games_cat());
    g_nview = g_nfolder_progs = 0;
    for (int i = 0; i < g_nprog; i++)
        if ((want == FAV_ID ? g_prog[i].fav : in_shown_list(g_prog[i].folder, want, q[0] != 0)) && listed(&g_prog[i])) {
            g_nfolder_progs++;
            if (matches(&g_prog[i], q)) g_view[g_nview++] = i;
        }
    qsort(g_view, (size_t)g_nview, sizeof *g_view, view_cmp);
    snprintf(g_applied, sizeof g_applied, "%s", q);
    apply_sort();
    uui_table_set_rows(&g_table, g_nview);
    int at = -1;
    for (int i = 0; keep && i < g_nview; i++)
        if (!strcmp(g_prog[g_view[i]].path, keep)) at = i;
    if (at < 0) at = q[0] ? (g_nview ? 0 : -1) : old >= g_nview ? g_nview - 1 : old;
    g_table.selected = at;
    if (g_page) return;                          // the cells are the list's, which comes back as it was
    int sel = at >= 0 ? g_view[at] : -1;
    for (int i = 0; keep && i < g_nprog; i++) if (!strcmp(g_prog[i].path, keep)) sel = i;
    build_cells(sel, kind);
    if (g_details && g_grid.selected >= 0) g_table.selected = -1;
    if (!g_details && sel >= 0 && g_grid.selected < 0 && at >= 0) g_grid.selected = cell_of(g_view[at], SHELF_LIST);
}

static void build_view_keep(const char *keep) {
    list_again(keep);
    free(g_kept);                                // `keep` may be it
    g_kept = 0;
}

static void build_view(void) {
    int p = chosen_prog();
    build_view_keep(g_kept ? g_kept : p >= 0 ? g_prog[p].path : 0);
}

// The search box changed under a key: the sidebar and the list again for what it says now. A page whose program
// it does not match gives way to the first that does, so what is beside the list is always in it.
static int query_changed(void) {
    if (!strcmp(uui_textbox_text(&g_search), g_applied)) return 0;
    build_sidebar();
    build_view();
    const struct prog *p = page_prog();
    if (p && g_applied[0] && g_nview && !matches(&g_prog[p->entry], g_applied)) {
        show_page(&g_prog[g_view[0]]);
        select_current();
    }
    if (!g_applied[0]) g_reveal = 1;
    log_list("search");
    return 1;
}

// What a person's change did to the list, for the log a test reads (not every rebuild: the
// folder is still being checked then).
static void log_list(const char *why) {
    char line[360];
    const struct prog *sel = cur();
    int n = snprintf(line, sizeof line, "%s: %s by %s %s, %d of %d programs, selected %s", why,
                     g_page ? "page" : g_details ? "details" : "icons", COLS[g_sort].id, g_sort_desc ? "descending" : "ascending",
                     g_nview, g_nfolder_progs, sel ? file_name(sel->path) : "none");
    if (g_nview && n > 0 && (size_t)n < sizeof line) {
        const struct prog *f = &g_prog[g_view[0]], *l = &g_prog[g_view[g_nview - 1]];
        snprintf(line + n, sizeof line - (size_t)n, ", first %s (%d calls, %d missing), last %s (%d calls, %d missing)",
                 file_name(f->path), f->imports, f->imports - f->has, file_name(l->path), l->imports,
                 l->imports - l->has);
    }
    ulogf("retrolauncher: %s\n", line);
}

// How the list is shown and ordered, kept for the next time (~/.config/retrolauncher.conf).
static void save_state(void) {
    char cols[200];
    uconf_set(LAUNCHER_CONF, "view", g_details ? "details" : "icons");
    uconf_set(LAUNCHER_CONF, "sort", COLS[g_sort].id);
    uconf_set(LAUNCHER_CONF, "order", g_sort_desc ? "descending" : "ascending");
    uconf_set(LAUNCHER_CONF, "system", g_filter == SYS_DOS ? "dos" : g_filter == SYS_WIN ? "windows" : "all");
    if (uui_table_columns_save(&g_table, cols, sizeof cols)) uconf_set(LAUNCHER_CONF, "columns", cols);
}

static void load_state(void) {
    char v[200];
    if (uconf_get(LAUNCHER_CONF, "view", v, sizeof v)) g_details = !strcmp(v, "details");
    if (uconf_get(LAUNCHER_CONF, "sort", v, sizeof v))
        for (int c = 0; c < COL_COUNT; c++)
            if (!strcmp(v, COLS[c].id)) g_sort = c;
    if (uconf_get(LAUNCHER_CONF, "order", v, sizeof v)) g_sort_desc = !strcmp(v, "descending");
    if (uconf_get(LAUNCHER_CONF, "columns", v, sizeof v)) uui_table_columns_load(&g_table, v);
    if (uconf_get(LAUNCHER_CONF, "system", v, sizeof v))
        g_filter = !strcmp(v, "dos") ? SYS_DOS : !strcmp(v, "windows") ? SYS_WIN : SYS_NONE;
    uui_table_take_layout_changed(&g_table);
}

enum { RING_LIST, RING_SEARCH, RING_SIDE, RING_SHELF };

static const struct uui_item *g_ring_page[4];   // the list's item: hidden under a page, it takes no click and no Tab
static struct uui_item *item_of(const void *widget);
static void set_ring_list(void) {
    g_ring_page[RING_LIST] = g_details ? item_of(&g_table) : item_of(&g_grid);
    // The view that is not the list is a stop of its own: in Details Home's shelves; the table is hidden among icons.
    g_ring_page[RING_SHELF] = g_details ? item_of(&g_grid) : item_of(&g_table);
    struct uui_focusable grid = { &g_grid, &uui_grid_ops }, table = { &g_table, &uui_table_ops };
    g_ring[RING_LIST] = g_details ? table : grid;
    g_ring[RING_SHELF] = g_details ? grid : table;
}

// The keys go to the list, or to the sidebar while a page stands in its place.
static void focus_list(void) { uui_focus_set(&g_focus, g_page ? RING_SIDE : RING_LIST); }

// Icons or Details: the selection comes along, and the keyboard stays with the list.
static void set_details(int details) {
    if (details == g_details) return;
    int p = chosen_prog(), kind = g_grid.selected >= 0 ? cell_kind(g_grid.selected) : SHELF_LIST;
    uui_focus_set(&g_focus, -1);
    g_details = details;
    build_cells(p, kind);
    g_table.selected = g_details && g_grid.selected >= 0 ? -1 : row_of(p);
    set_ring_list();
    focus_list();
    save_state();
    log_list("view");
}

// --- the Details view's rows ---------------------------------------------------------

static void table_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    const struct prog *p = &g_prog[g_view[row]];
    out[0] = 0;
    switch (col) {
    case COL_NAME:     snprintf(out, (size_t)cap, "%s", prog_title(p)); break;
    case COL_FILE:     snprintf(out, (size_t)cap, "%s", file_name(p->path)); break;
    case COL_CALLS:    if (p->checked) snprintf(out, (size_t)cap, "%d", p->imports); break;
    case COL_MISSING:  if (p->checked) snprintf(out, (size_t)cap, "%d", p->imports - p->has); break;
    case COL_STANDINS: if (p->checked) snprintf(out, (size_t)cap, "%d", p->partly); break;
    case COL_LAST:     when_text(p, out, (size_t)cap); break;
    case COL_STATUS:   status_text(p, out, (size_t)cap); break;
    case COL_FOLDER:   snprintf(out, (size_t)cap, "%s", folder_name(p->folder)); break;
    case COL_DESC:     snprintf(out, (size_t)cap, "%s", str(p->name)); break;
    default: break;
    }
}

// Its own icon at the row's height, made once; the stand-in until it has been read.
static const struct uimg *row_picture(struct prog *p, int px) {
    if (!p->iw) return 0;
    if (p->small.h != px) {
        uimg_free(&p->small);
        struct uimg src = { .w = p->iw, .h = p->ih, .px = p->icon, .has_alpha = 1 };
        if (uimg_scale(&src, px, px, &p->small) < 0) return 0;
        p->small.has_alpha = 1;
    }
    return &p->small;
}

static const struct uimg *table_icon(void *ctx, int row, int px) {
    (void)ctx;
    struct prog *p = &g_prog[g_view[row]];
    const struct uimg *own = p->dos ? 0 : row_picture(p, side_icon_px());
    return own ? own : icon_get(p->dos ? retro_dos_icon(p->path) : "win16", px);
}

static uint32_t table_dot(void *ctx, int row, int col) {
    (void)ctx;
    return col == COL_STATUS ? badge_of(&g_prog[g_view[row]]) : 0;
}

// --- the program's own settings, on its page ------------------------------------

static const char *const SCALE_NAMES[W16_SCALE_COUNT] = { "Auto", "1x", "1.25x", "1.5x", "1.75x", "2x",
                                                          "2.5x", "3x" };
// Named for what each looks like; the canvas's R3, R1 and R2.
static const char *const METHOD_NAMES[] = { "Sharp", "Pixels", "Smooth" };
static const char *const VERSION_NAMES[] = { "3.10", "3.11", "3.00" };
static const char *const FRAME_NAMES[] = { "Windows 3.1", "The desktop's" };
static const char *const TRACE_NAMES[] = { "Off", "On" };
static const char *const FONTS_NAMES[] = { "Windows 3.11's own", "SaunaOS's stand-ins" };
static const char *const SOUNDS_NAMES[] = { "Windows 3.11's own", "SaunaOS's own", "Off" };
static const char *const HELP_NAMES[] = { "SaunaOS Help Viewer", "WINHELP.EXE" };
static const char *const COLORS_NAMES[] = { "256", "16, dithered (VGA)" };
static const char *const MISSING_NAMES[] = { "Stop the program", "Answer 0 and go on" };
static const char *const JIT_NAMES[] = { "Off", "On" };   // the `jit` setting: a program's code translated as it runs
// The screen effect: off, a preset by its name, or a look set in Options' Customise.
static const char *EFFECT_NAMES[1 + UCRT_PRESET_COUNT + 1];
#define FX_CUSTOM (1 + UCRT_PRESET_COUNT)
static char g_dflt_label[NSET][48];
static const char *g_dd_items[NSET][W16_SCALE_COUNT + 1];   // the longest list, plus "Default"


// Each dropdown: "Default (what that is)", then the values. Its key's
// bit in w16_prefs_overridden() -- its place in w16_prefs_keys -- and
// the field it sets.
static const struct { const char *caption; const char *const *names; int n; int bit; size_t field; } SETTINGS[NSET] = {
    { "Scale",           SCALE_NAMES,   W16_SCALE_COUNT, W16K_SCALE, offsetof(struct w16_prefs, scale) },
    { "Scaled by",       METHOD_NAMES,  3, W16K_METHOD, offsetof(struct w16_prefs, method) },
    // Not one field: `effect` and its look, eight keys overridden together (fx_index()).
    { "Screen effect",   EFFECT_NAMES,  1 + UCRT_PRESET_COUNT, W16_EFFECT_BIT, 0 },
    { "Version told",    VERSION_NAMES, 3, W16K_VERSION, offsetof(struct w16_prefs, version) },
    { "Window frame",    FRAME_NAMES,   2, W16K_FRAME, offsetof(struct w16_prefs, frame) },
    { "Fonts",           FONTS_NAMES,   2, W16K_FONTS, offsetof(struct w16_prefs, fonts) },
    { "Colours",         COLORS_NAMES,  2, W16K_COLORS, offsetof(struct w16_prefs, colors) },
    { "Sound",           SOUNDS_NAMES,  3, W16K_SOUNDS, offsetof(struct w16_prefs, sounds) },
    { "Help",            HELP_NAMES,    2, W16K_HELP, offsetof(struct w16_prefs, help) },
    { "Trace its calls", TRACE_NAMES,   2, W16K_TRACE, offsetof(struct w16_prefs, trace) },
    { "Missing calls",   MISSING_NAMES, 2, W16K_MISSING, offsetof(struct w16_prefs, missing) },
    { "Translate code",  JIT_NAMES,     2, W16K_JIT, offsetof(struct w16_prefs, jit) },
};

#define FX_ROW 2                             // SETTINGS' screen effect row
#define DOS_SHARED 3                         // ...and a DOS program has SETTINGS' first three: scale, method, effect

// A DOS PROGRAM'S MACHINE, the "MS-DOS" choices, named as w16prefs.h names them (the DOS window's menu
// bar says the same), each with the short name its Default says.
static const char *const DOS_FULL_NAMES[] = { "In a window", "Full screen" };
static const char *const DOS_LOCK_NAMES[] = { "Seamless", "Locked" };
static const struct { const char *caption; const char *const *names, *const *dflt; int n; int bit; size_t field; }
    DOS_SETTINGS[NDOS] = {
    { "Speed",           w16_dos_speed_names, w16_dos_speed_short, W16_DOS_SPEED_COUNT, W16K_DOS_SPEED,
      offsetof(struct w16_prefs, dos_speed) },
    { "Processor",       w16_dos_cpu_names,   w16_dos_cpu_names,   W16_DOS_CPU_COUNT,   W16K_DOS_CPU,
      offsetof(struct w16_prefs, dos_cpu) },
    // SETTINGS' own "Translate code" too, the same key: a DOS program's row by its processor, saved after
    // SETTINGS' (save_settings()), so this one is what a DOS program keeps.
    { "Translate code",  JIT_NAMES,       JIT_NAMES,       2,                   W16K_JIT,
      offsetof(struct w16_prefs, jit) },
    { "Video card",      w16_dos_video_names, w16_dos_video_names, W16_DOS_VIDEO_COUNT, W16K_DOS_VIDEO,
      offsetof(struct w16_prefs, dos_video) },
    { "Sound card",      w16_dos_sound_names, w16_dos_sound_names, W16_DOS_SOUND_COUNT, W16K_DOS_SOUND,
      offsetof(struct w16_prefs, dos_sound) },
    { "Second sound card", w16_dos_sound2_names, w16_dos_sound2_names, W16_DOS_SOUND2_COUNT, W16K_DOS_SOUND2,
      offsetof(struct w16_prefs, dos_sound2) },
    { "3D card",         w16_dos_3d_names,    w16_dos_3d_names,    W16_DOS_3D_COUNT,    W16K_DOS_3D,
      offsetof(struct w16_prefs, dos_3d) },
    { "Memory",          w16_dos_mem_names,   w16_dos_mem_names,   W16_DOS_MEM_COUNT,   W16K_DOS_MEMORY,
      offsetof(struct w16_prefs, dos_memory) },
    { "Memory manager",  w16_dos_mgr_names,   w16_dos_mgr_short,   W16_DOS_MGR_COUNT,   W16K_DOS_MANAGER,
      offsetof(struct w16_prefs, dos_manager) },
    { "Opens",           DOS_FULL_NAMES,  DOS_FULL_NAMES,  2,                   W16K_DOS_FULLSCREEN,
      offsetof(struct w16_prefs, dos_fullscreen) },
    { "Full screen picture", w16_dos_fit_names, w16_dos_fit_names, W16_FIT_COUNT,       W16K_DOS_FIT,
      offsetof(struct w16_prefs, dos_fit) },
    { "Mouse",           DOS_LOCK_NAMES,  DOS_LOCK_NAMES,  2,                   W16K_DOS_LOCK,
      offsetof(struct w16_prefs, dos_lock) },
    { "Reduce flicker",  w16_dos_steady_names, w16_dos_steady_names, W16_STEADY_COUNT,   W16K_DOS_STEADY,
      offsetof(struct w16_prefs, dos_steady) },
};
static char g_dos_dflt[NDOS][48];
static const char *g_dos_items[NDOS][W16_DOS_SPEED_COUNT + 1];   // the longest list, plus "Default"

// The effect as EFFECT_NAMES says it: Off, a preset, or Custom.
static int fx_index(const struct w16_prefs *p) {
    if (!p->effect || !ucrt_look_on(&p->crt)) return 0;
    int k = ucrt_preset_of(&p->crt);
    return k >= 0 ? 1 + k : FX_CUSTOM;
}

static int setting_of(const struct w16_prefs *p, int i) {
    return i == FX_ROW ? fx_index(p) : *(const int *)((const char *)p + SETTINGS[i].field);
}

// Drive C: per program: the default, the folder the program is in, a
// folder of its own once chosen, and Choose a folder... -- a path, so a
// list of its own rather than a SETTINGS row.
enum { DC_DEFAULT, DC_ITS_FOLDER, DC_OWN, DC_CHOOSE };
static char g_dc_label[3][W16_PATH_MAX + 32];
static const char *g_dc_items[4];
static int g_dc_kind[4], g_dc_n;

static void prog_dir(const struct prog *p, char *out, size_t cap) {
    snprintf(out, cap, "%s", p->path);
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

static void fill_drive_c(const struct prog *p, uint64_t mask, const struct w16_prefs *eff, const struct w16_prefs *dflt) {
    char dir[W16_PATH_MAX] = "";
    if (p) prog_dir(p, dir, sizeof dir);
    int own = p && (mask & (1ull << W16K_DRIVE_C)), sel = 0;
    g_dc_n = 0;
    snprintf(g_dc_label[0], sizeof g_dc_label[0], "Default (%s)", dflt->drive_c);
    g_dc_items[g_dc_n] = g_dc_label[0]; g_dc_kind[g_dc_n++] = DC_DEFAULT;
    snprintf(g_dc_label[1], sizeof g_dc_label[1], "The folder it is in");
    if (own && !strcmp(eff->drive_c, dir)) sel = g_dc_n;
    g_dc_items[g_dc_n] = g_dc_label[1]; g_dc_kind[g_dc_n++] = DC_ITS_FOLDER;
    if (own && strcmp(eff->drive_c, dir)) {
        snprintf(g_dc_label[2], sizeof g_dc_label[2], "%s", eff->drive_c);
        sel = g_dc_n;
        g_dc_items[g_dc_n] = g_dc_label[2]; g_dc_kind[g_dc_n++] = DC_OWN;
    }
    g_dc_items[g_dc_n] = "Choose a folder..."; g_dc_kind[g_dc_n++] = DC_CHOOSE;
    uui_dropdown_set_items(&g_ddc, g_dc_items, g_dc_n);
    uui_dropdown_set_selected(&g_ddc, sel);
    g_ddc.disabled = !p || !(p->ok || p->dos);
}

// `w16 --check` once more for `p`, from nothing: after a DLL was supplied or its drive C: changed.
// `p` emptied for a new answer, keeping what is not w16's to say.
static void forget_answer(struct prog *p) {
    struct prog was = *p;                        // not w16's: where it is, the name given it, what it is part of
    p->path = p->custom = 0;
    prog_free(p);
    p->path = was.path;
    p->custom = was.custom;
    p->folder = was.folder;
    p->bad_copy = was.bad_copy;
    p->shown = was.shown;
    p->entry = was.entry;
    p->solo = was.solo;
    p->others = was.others;
    p->dup_file = was.dup_file;
    p->size = was.size;
    p->exit_code = -1;                           // as add_prog() starts it, until read_last() says
}

static void recheck(struct prog *p) {
    forget_answer(p);
    take_answer(p, retro_check_kept(p->path));   // asked again: what it needs may have changed
}

// --- asking w16, off the window's thread ---------------------------------------------------------
//
// THE PROGRAMS WITH NO CURRENT ANSWER GO TO ONE w16 A BATCH (`w16 --check FILE...`, a forked child a
// file), on a worker thread -- not a w16 started per program on the window's thread, where starting it
// was nearly all the cost. A batch's answers are shown as it ends, so a first start's list fills as it
// goes. The post only wakes the window: a full post queue loses nothing, as on_tick() reads `done` too.
#define ASK_BATCH 32
enum { POST_ASKED = 1, POST_INFO };
struct ask_job { int n, done; const char *paths[ASK_BATCH]; struct retro_answer ans[ASK_BATCH]; };

static void *ask_main(void *arg) {
    struct ask_job *j = arg;
    retro_check_many(j->paths, j->n, j->ans);
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    uapp_post(g_app, POST_ASKED, 0);
    return 0;
}

static void job_free(struct ask_job *j) {
    for (int i = 0; i < j->n; i++) {
        free((char *)j->paths[i]);
        free(j->ans[i].answer);
    }
    free(j);
}

// The next batch to the worker, unless one is out. A path the answers' lines cannot name (a newline in
// it) is asked alone, here: how many were, so the window shows them.
static int ask_next(void) {
    if (g_job || !g_app) return 0;
    struct ask_job *j = calloc(1, sizeof *j);
    if (!j) return 0;
    int here = 0;
    for (int i = 0; i < g_nprog && j->n < ASK_BATCH; i++) {
        struct prog *p = &g_prog[i];
        if ((p->checked && !p->stale) || p->asking) continue;
        if (strchr(p->path, '\n')) {
            if (p->stale) recheck(p), g_nasked++;
            else check(p);
            here++;
            continue;
        }
        char *path = strdup(p->path);
        if (!path) break;
        j->paths[j->n++] = path;
        p->asking = 1;
    }
    if (!j->n) { free(j); return here; }
    g_job = j;
    if (uapp_thread_start(g_app, 0, ask_main, j) != 0) ask_main(j);   // no thread: here, and posted all the same
    return here;
}

// The worker's batch back, once it is done: each answer taken by the programs still waiting for it, by
// path (the list may have been read again meanwhile, and one answered since -- recheck(), check() --
// waits no more: an older answer must not replace it, nor be kept). No answer (w16 not started, a check
// that never finished) leaves a program as it was and its kept answer kept, asked again at a later start.
// Then the next batch out. 1 when a batch came back.
static int take_job(void) {
    struct ask_job *j = g_job;
    if (!j || !__atomic_load_n(&j->done, __ATOMIC_ACQUIRE)) return 0;
    g_job = 0;
    for (int i = 0; i < j->n; i++) {
        int waiting = 0;
        for (int k = 0; k < g_nprog; k++) waiting |= g_prog[k].asking && !strcmp(g_prog[k].path, j->paths[i]);
        if (!waiting) continue;
        char *out = j->ans[i].answer ? retro_keep(&j->ans[i]) : 0;
        if (out) g_nasked++;
        for (int k = 0; k < g_nprog; k++) {
            struct prog *p = &g_prog[k];
            if (!p->asking || strcmp(p->path, j->paths[i])) continue;
            p->asking = 0;
            if (!out) {                          // nothing new: what it shows stays, asked no more this time
                if (!p->checked) take_answer(p, 0);
                p->stale = 0;
                continue;
            }
            if (p->checked) forget_answer(p);    // a stale one: w16's answer now in its place
            take_answer(p, strdup(out));
        }
        free(out);
    }
    job_free(j);
    ask_next();
    return 1;
}

// The last answer in -- or none was needed: kept, logged, and the sidebar as it settles. 1 when it did.
static int settle(void) {
    if (!g_settle || checks_pending()) return 0;
    g_settle = 0;
    retro_cache_save();
    ulogf("retrolauncher: checked %d programs, %d asked of w16\n", g_nprog, g_nasked);
    return 1;
}

// The program's own drive C: set to `path`, or back to the default (NULL).
static void set_prog_drive_c(const struct prog *p, const char *path) {
    static struct w16_prefs eff;                 // ~3 KB with the drives: not on the stack
    w16_prefs_load(&eff, p->path);
    uint64_t mask = w16_prefs_overridden(p->path) & ~(1ull << W16K_DRIVE_C);
    if (path) {
        snprintf(eff.drive_c, sizeof eff.drive_c, "%s", path);
        mask |= 1ull << W16K_DRIVE_C;
    }
    w16_prefs_save_program(p->path, &eff, mask);
    recheck((struct prog *)p);                   // its DLLs are looked for on its drive C:
    build_sidebar();
}

// ITS OWN CD (`cd`, `cd_letter`): None, the one it has, Choose a folder..., Choose a disc image...,
// and the letter it is at, greyed while it has none -- the "A program's own CD" canvas's C2.
enum { CDK_NONE, CDK_OWN, CDK_FOLDER, CDK_IMAGE };
static char g_cd_label[W16_PATH_MAX];
static const char *g_cd_items[4];
static int g_cd_kind[4], g_cd_n;
static char g_cdl_names[W16_DRIVES][4];
static const char *g_cdl_items[W16_DRIVES];
static char g_cd_info[96];                   // a DOS program's disc, under its row: "WARCRAFT2 · 16 audio tracks"

// What a DOS program's disc holds, read as the page is filled: its label, and a sheet's music.
static void cd_info(const char *cd) {
    g_cd_info[0] = 0;
    struct stat st;
    if (!cd[0] || stat(cd, &st) != 0 || S_ISDIR(st.st_mode)) return;
    char label[64] = "";
    if (uiso_label(cd, label, sizeof label) < 0) {
        snprintf(g_cd_info, sizeof g_cd_info, "Not a disc image it can read");
        return;
    }
    int audio = 0;
    struct ucue q;
    if (ucue_is_cue(cd) && ucue_read(cd, &q) == 0) {
        audio = ucue_audio_tracks(&q);
        ucue_free(&q);
    }
    char music[32] = "";
    if (audio) snprintf(music, sizeof music, "%d audio track%s", audio, audio == 1 ? "" : "s");
    snprintf(g_cd_info, sizeof g_cd_info, "%s%s%s", label[0] ? label : "No label", music[0] ? " \xc2\xb7 " : "", music);
}

static void fill_cd(const struct prog *p, uint64_t mask, const struct w16_prefs *eff) {
    int sel = 0;
    g_cd_n = 0;
    g_cd_items[g_cd_n] = "None"; g_cd_kind[g_cd_n++] = CDK_NONE;
    if (p && (mask & (1ull << W16K_CD)) && eff->cd[0]) {
        snprintf(g_cd_label, sizeof g_cd_label, "%s", file_name(eff->cd));
        sel = g_cd_n;
        g_cd_items[g_cd_n] = g_cd_label; g_cd_kind[g_cd_n++] = CDK_OWN;
    }
    g_cd_items[g_cd_n] = "Choose a folder..."; g_cd_kind[g_cd_n++] = CDK_FOLDER;
    g_cd_items[g_cd_n] = "Choose a disc image..."; g_cd_kind[g_cd_n++] = CDK_IMAGE;
    uui_dropdown_set_items(&g_dcd, g_cd_items, g_cd_n);
    uui_dropdown_set_selected(&g_dcd, sel);
    g_dcd.disabled = !p || (!p->ok && !p->dos);
    for (int i = 0; i < W16_DRIVES; i++) {
        snprintf(g_cdl_names[i], sizeof g_cdl_names[i], "%c:", 'D' + i);
        g_cdl_items[i] = g_cdl_names[i];
    }
    uui_dropdown_set_items(&g_dcl, g_cdl_items, W16_DRIVES);
    int l = (eff->cd_letter[0] & ~0x20) - 'D';
    uui_dropdown_set_selected(&g_dcl, l >= 0 && l < W16_DRIVES ? l : 0);
    g_dcl.disabled = !p || (!p->ok && !p->dos) || !sel;
    g_cd_info[0] = 0;
    if (p && p->dos && sel) cd_info(eff->cd);
}

// The program's own CD set to `path` (NULL: none, its letter forgotten too), or its letter to `letter`.
static void set_prog_cd(const struct prog *p, const char *path, char letter) {
    static struct w16_prefs eff;
    w16_prefs_load(&eff, p->path);
    uint64_t mask = w16_prefs_overridden(p->path);
    if (letter) {
        eff.cd_letter[0] = letter;
        eff.cd_letter[1] = 0;
        mask |= 1ull << W16K_CD_LETTER;
    } else if (path) {
        snprintf(eff.cd, sizeof eff.cd, "%s", path);
        mask |= 1ull << W16K_CD;
    } else {
        mask &= ~((1ull << W16K_CD) | (1ull << W16K_CD_LETTER));
    }
    w16_prefs_save_program(p->path, &eff, mask);
}

// ITS OWN INI FILE: C:\WINDOWS\<its file's name>.INI on the drive C: it runs with -- where a program's
// GetPrivateProfileString looks for a file named without a path. Found without case, as DOS found it.
// Worked out when the page is filled, not as it paints.
static char g_ini_dos[24];                   // "C:\WINDOWS\FAULT.INI"
static char g_ini_host[W16_PATH_MAX + 48];   // where it is, or where Its INI file makes it
static int g_ini_found;
static int g_cur_skips;                      // the program's own setting answers missing calls 0

static void find_ini(const struct prog *p, const char *drive_c) {
    g_ini_found = 0;
    char stem[16] = "";
    const char *base = file_name(p->path), *dot = strrchr(base, '.');
    size_t n = dot ? (size_t)(dot - base) : strlen(base);
    for (size_t i = 0; i < n && i < 8; i++) stem[i] = (char)(base[i] >= 'a' && base[i] <= 'z' ? base[i] - 32 : base[i]);
    snprintf(g_ini_dos, sizeof g_ini_dos, "C:\\WINDOWS\\%s.INI", stem);
    char dir[W16_PATH_MAX + 16], want[24];
    snprintf(dir, sizeof dir, "%s/WINDOWS", drive_c);
    snprintf(want, sizeof want, "%s.INI", stem);
    snprintf(g_ini_host, sizeof g_ini_host, "%s/%s", dir, want);
    struct ulist_entry *ents;
    int k = ulistdir(dir, &ents);
    for (int i = 0; i < k; i++)
        if (!ents[i].is_dir && !strcasecmp(ents[i].name, want)) {
            snprintf(g_ini_host, sizeof g_ini_host, "%s/%s", dir, ents[i].name);
            g_ini_found = 1;
        }
    free(k >= 0 ? ents : 0);
}

static void fill_settings(void) {
    struct prog *p = cur();
    uint64_t mask = p ? w16_prefs_overridden(p->path) : 0;
    static struct w16_prefs eff, dflt;
    w16_prefs_load(&eff, p ? p->path : 0);
    dflt = g_def;                                // "Default (...)": the defaults as this program has them
    w16_prefs_program_defaults(&dflt, p ? p->path : 0);
    g_cur_skips = eff.missing == W16_MISSING_ZERO;
    if (p && p->ok) find_ini(p, eff.drive_c);
    EFFECT_NAMES[0] = "Off";
    for (int i = 0; i < UCRT_PRESET_COUNT; i++) EFFECT_NAMES[1 + i] = ucrt_preset_names[i];
    EFFECT_NAMES[FX_CUSTOM] = "Custom";
    for (int i = 0; i < NSET; i++) {
        snprintf(g_dflt_label[i], sizeof g_dflt_label[i], "Default (%s)",
                 SETTINGS[i].names[setting_of(&dflt, i)]);
        // Auto says what it comes to on this screen.
        if (i == 0 && dflt.scale == W16_SCALE_AUTO) {
            int q = w16_prefs_auto_q();
            snprintf(g_dflt_label[i], sizeof g_dflt_label[i], "Default (Auto: %gx)", q / 4.0);
        }
        g_dd_items[i][0] = g_dflt_label[i];
        // The effect's row is the program's own when ANY of its eight keys is, so
        // saving another row never drops crt_* keys written without `effect`.
        int own = i == FX_ROW ? (mask & W16_EFFECT_MASK) != 0 : (mask & (1ull << SETTINGS[i].bit)) != 0;
        int v = setting_of(&eff, i);
        // Custom is offered to a program whose file holds a look of its own, on
        // or off -- Off keeps that look, and Custom turns it back on.
        int custom = i == FX_ROW && own && ucrt_look_on(&eff.crt) && ucrt_preset_of(&eff.crt) < 0;
        int n = SETTINGS[i].n + custom;
        for (int k = 0; k < n; k++) g_dd_items[i][k + 1] = SETTINGS[i].names[k];
        uui_dropdown_set_items(&g_dd[i], g_dd_items[i], n + 1);
        uui_dropdown_set_selected(&g_dd[i], own ? v + 1 : 0);
        g_dd[i].disabled = !p || !(p->ok || (p->dos && i < DOS_SHARED));
    }
    for (int i = 0; i < NDOS; i++) {
        int v = *(const int *)((const char *)&dflt + DOS_SETTINGS[i].field);
        snprintf(g_dos_dflt[i], sizeof g_dos_dflt[i], "Default (%s)", DOS_SETTINGS[i].dflt[v]);
        g_dos_items[i][0] = g_dos_dflt[i];
        for (int k = 0; k < DOS_SETTINGS[i].n; k++) g_dos_items[i][k + 1] = DOS_SETTINGS[i].names[k];
        uui_dropdown_set_items(&g_dos[i], g_dos_items[i], DOS_SETTINGS[i].n + 1);
        int own = (mask & (1ull << DOS_SETTINGS[i].bit)) != 0;
        uui_dropdown_set_selected(&g_dos[i], own ? *(const int *)((const char *)&eff + DOS_SETTINGS[i].field) + 1 : 0);
        g_dos[i].disabled = !p || !p->dos;
    }
    fill_drive_c(p, mask, &eff, &dflt);
    fill_cd(p, mask, &eff);
}

static void save_settings(void) {
    struct prog *p = cur();
    if (!p) return;
    static struct w16_prefs eff;
    w16_prefs_load(&eff, p->path);
    uint64_t mask = w16_prefs_overridden(p->path);
    for (int i = 0; i < NSET; i++) {
        int sel = uui_dropdown_selected(&g_dd[i]);
        if (i == FX_ROW) {
            if (sel <= 0) { mask &= ~W16_EFFECT_MASK; continue; }
            mask |= W16_EFFECT_MASK;
            eff.effect = sel - 1 > 0;
            if (sel - 1 >= 1 && sel - 1 <= UCRT_PRESET_COUNT) eff.crt = ucrt_presets[sel - 2];
            continue;                        // Off keeps the look; Custom turns its own on
        }
        uint64_t bit = 1ull << SETTINGS[i].bit;
        if (sel <= 0) mask &= ~bit;
        else { mask |= bit; *(int *)((char *)&eff + SETTINGS[i].field) = sel - 1; }
    }
    for (int i = 0; i < NDOS && p->dos; i++) {
        int sel = uui_dropdown_selected(&g_dos[i]);
        uint64_t bit = 1ull << DOS_SETTINGS[i].bit;
        if (sel <= 0) mask &= ~bit;
        else { mask |= bit; *(int *)((char *)&eff + DOS_SETTINGS[i].field) = sel - 1; }
    }
    w16_prefs_save_program(p->path, &eff, mask);
}

// --- the page: what page.h shows of the program ---------------------------------------------------------
//
// Which settings it has, in which column: SETTINGS' index, or DOS_SETTINGS' with P_DOS. All of them are there once
// the line is open, as many on each side: a DOS program's PC on the left, how it is shown and played on the right;
// a Windows one's look on the left, what it is told and may do on the right.
enum { P_DOS = 32, P_END = -2 };
static const signed char CARDS[2][2][9] = {
    { { 0, 1, FX_ROW, 4, 6, 5, P_END }, { 3, 7, 8, 10, 9, 11, P_END } },
    { { P_DOS + 0, P_DOS + 1, P_DOS + 7, P_DOS + 8, P_DOS + 3, P_DOS + 6, P_DOS + 4, P_DOS + 5, P_END },
      { P_DOS + 9, P_DOS + 10, 0, 1, FX_ROW, P_DOS + 12, P_DOS + 11, P_DOS + 2, P_END } },
};
enum { ACT_CALLS = RPAGE_ACT0, ACT_TRACE, ACT_INI, ACT_OTHERS, ACT_DEFAULTS, ACT_UNDO, ACT_MORE, ACT_WRONG };
static const char *const ACTS[] = { "calls", "trace", "ini", "others", "defaults", "undo", "more", "wrong" };   // for a test

static struct rpage g_rpage;
static struct uui_scrollview g_scroll;
static struct uui_item g_scroll_item[1];
static struct uui_layout g_scroll_layout = { .dir = UUI_COLUMN, .items = g_scroll_item, .count = 1 };
static struct uui_helptip g_help;

static struct uui_para g_about;              // the game's description

static struct uui_item g_page_items[] = {
    { .ops = &uui_para_ops,      .widget = &g_about, .id = ID_ABOUT,   .name = "about" },
    { .ops = &uui_button_ops,    .widget = &g_run,   .id = ID_RUN,     .name = "run" },
    { .ops = &uui_button_ops,    .widget = &g_star,  .id = ID_STAR,    .name = "run-star" },
    { .ops = &uui_button_ops,    .widget = &g_gear,  .id = ID_GEAR,    .name = "run-settings" },
    { .ops = &uui_button_ops,    .widget = &g_dots,  .id = ID_DOTS,    .name = "run-more" },
    { .ops = &uui_button_ops,    .widget = &g_addfile, .id = ID_ADDFILE, .name = "add-file" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[0], .id = ID_SCALE,   .name = "scale" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[1], .id = ID_METHOD,  .name = "method" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[2], .id = ID_EFFECT,  .name = "effect" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[3], .id = ID_VERSION, .name = "version" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[4], .id = ID_FRAME,   .name = "frame" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[5], .id = ID_FONTS,   .name = "fonts" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[6], .id = ID_COLORS,  .name = "colors" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[7], .id = ID_SOUND,   .name = "sound" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[8], .id = ID_HELP,    .name = "help" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[9], .id = ID_TRACE,   .name = "trace" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[10], .id = ID_MISSING, .name = "missing" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dd[11], .id = ID_JIT,     .name = "jit" },
    { .ops = &uui_dropdown_ops,  .widget = &g_ddc,   .id = ID_DRIVEC,  .name = "drive-c" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dcd,   .id = ID_CD,      .name = "its-cd" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dcl,   .id = ID_CD_LETTER, .name = "cd-letter" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[0], .id = ID_DOS_SPEED, .name = "dos-speed" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[1], .id = ID_DOS_CPU, .name = "dos-cpu" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[2], .id = ID_DOS_JIT, .name = "dos-jit" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[3], .id = ID_DOS_VIDEO, .name = "dos-video" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[4], .id = ID_DOS_SOUND, .name = "dos-sound" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[5], .id = ID_DOS_SOUND2, .name = "dos-sound2" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[6], .id = ID_DOS_3D, .name = "dos-3d" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[7], .id = ID_DOS_MEMORY, .name = "dos-memory" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[8], .id = ID_DOS_MANAGER, .name = "dos-manager" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[9], .id = ID_DOS_FULL, .name = "dos-full" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[10], .id = ID_DOS_FIT, .name = "dos-fit" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[11], .id = ID_DOS_LOCK, .name = "dos-lock" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[12], .id = ID_DOS_STEADY, .name = "dos-steady" },
};
#define NPAGE_ITEMS ((int)(sizeof g_page_items / sizeof g_page_items[0]))

static struct uui_item *page_item(const void *widget) {
    for (int i = 0; i < NPAGE_ITEMS; i++)
        if (g_page_items[i].widget == widget) return &g_page_items[i];
    return &g_page_items[0];                     // never: every caller names one of the table's
}

// When it last ran, as a person says it: "today, 21:48", "yesterday, 21:48", "15 November", "15 November 2025".
static void last_when_text(long when, char *out, size_t cap) {
    time_t tt = (time_t)when, now = time(0), before = now - 24 * 60 * 60;
    struct tm a, b, c;
    out[0] = 0;
    if (!localtime_r(&tt, &a) || !localtime_r(&now, &b) || !localtime_r(&before, &c)) return;
    char t[24];
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) strftime(t, sizeof t, "today, %H:%M", &a);
    else if (a.tm_year == c.tm_year && a.tm_yday == c.tm_yday) strftime(t, sizeof t, "yesterday, %H:%M", &a);
    else strftime(t, sizeof t, a.tm_year == b.tm_year ? "%d %B" : "%d %B %Y", &a);
    snprintf(out, cap, "%s", t + (t[0] == '0'));
}

// A Windows icon enlarged by whole pixels to at most `px` high, into `out` (whose memory it reuses); a DOS
// program's stand-in at that size.
static const struct uimg *big_picture(const struct prog *p, int px, struct uimg *out) {
    if (p->dos || !p->iw) return icon_get(p->dos ? retro_dos_icon(p->path) : "win16", px);
    int k = px / p->ih > 0 ? px / p->ih : 1, w = p->iw * k, h = p->ih * k;
    if (!out->px || out->w != w || out->h != h) {
        uimg_free(out);
        if (!(out->px = malloc(sizeof *out->px * (size_t)(w * h)))) return 0;
        out->w = w;
        out->h = h;
        out->has_alpha = 1;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) out->px[y * w + x] = p->icon[y / k * p->iw + x / k];
    return out;
}

static struct uimg g_big;                    // the page's: about an inch
static const struct uimg *page_picture(const struct prog *p) { return big_picture(p, ugfx_px(96), &g_big); }

// The page's own picture, whole: read for another program, or when its file changed. 1 when there is one.
static int page_shot(const struct prog *cp) {
    static struct uimg im;
    static char *of;
    static long long stamp;
    struct prog *p = &g_prog[cp - g_prog];
    int which = pic_of(p);
    if (which >= 0 && of && im.px && !strcmp(of, p->path) && stamp == p->pic_stamp) return 1;
    uimg_free(&im);
    memset(&im, 0, sizeof im);
    g_rpage.shot = 0;
    if (which < 0 || pic_read(p, &im) < 0) return 0;
    set_str(&of, p->path);
    stamp = p->pic_stamp;
    g_rpage.shot = &im;
    g_rpage.shot_fill = p->dos;
    g_rpage.shot_gen++;
    rpic_grounds(&im, &g_rpage.hero_a, &g_rpage.hero_b);
    return 1;
}

static void add_chip(const char *text, uint32_t dot, int act) {
    if (g_rpage.nchip < (int)(sizeof g_rpage.chip / sizeof g_rpage.chip[0]))
        g_rpage.chip[g_rpage.nchip++] = (struct rpage_chip){ text, dot, act };
}

// A DOS program's: what its last run used -- "VGA 320x200, 256 colours \xb7 the mouse" a chip each.
static char g_chip_text[420];
static void dos_chips(const struct prog *p) {
    if (p->last && (p->has_exit || p->nused)) {
        char video[200], more[200];
        retro_dos_used(p->used, p->nused, video, sizeof video, more, sizeof more);
        snprintf(g_chip_text, sizeof g_chip_text, "%s%s%s", video, video[0] && more[0] ? " \xc2\xb7 " : "", more);
        for (char *t = g_chip_text; t && *t;) {
            char *end = strstr(t, " \xc2\xb7 ");
            if (end) { *end = 0; end += 4; }
            if (*t >= 'a' && *t <= 'z') *t = (char)(*t - 32);
            add_chip(t, 0, 0);
            t = end;
        }
    }
    static char ext[64], code[32];
    if (p->extender) { snprintf(ext, sizeof ext, "32-bit, %s", p->extender); add_chip(ext, 0, 0); }
    if (p->last == 1 && p->has_exit && p->exit_code) {
        snprintf(code, sizeof code, "Exit code %d", p->exit_code);
        add_chip(code, 0, 0);
    }
}

// A Windows program's: how it should run, and the window with every call it makes, traces and all.
static void win_chips(const struct prog *p) {
    int missing = p->imports > p->has;
    add_chip(verdict(p), missing ? ugfx_rgb(0xE0, 0x5A, 0x5A) : p->partly ? utheme_severity(UTHEME_SEV_WARNING)
                                                                         : ugfx_rgb(0x4F, 0xBF, 0x6B), 0);
    add_chip("Details", 0, ACT_CALLS);
}

static void add_notice(int sev, const char *head, const char *text, const char *link, int act, struct uui_item *button) {
    if (g_rpage.nnotice < (int)(sizeof g_rpage.notice / sizeof g_rpage.notice[0]))
        g_rpage.notice[g_rpage.nnotice++] = (struct rpage_notice){ sev, head, text, link, act, button };
}

// THE FILE IT CANNOT START WITHOUT, first: what the file is, and Add file... for a DLL. The first of them;
// once it is supplied the next shows.
static char g_need_text[320];
static void need_notice(const struct prog *p) {
    const char *what = p->needs_what[0];
    int a = !strncmp(what, "a ", 2) || !strncmp(what, "an ", 3);
    // Add file... copies a DLL to C:\WINDOWS\SYSTEM; QBasic is looked for elsewhere, so it is said where.
    const char *fix = p->bad_copy ? "The file chosen is not one w16 can load."
                    : p->dos ? "SaunaOS does not include it: put it in the program's folder, or in C:\\DOS."
                    : "SaunaOS does not include it.";
    int n = snprintf(g_need_text, sizeof g_need_text, "Needs %s, %s%s. %s", p->needs[0], a ? "" : "the ", what, fix);
    if (p->nneeds > 1 && n > 0 && n < (int)sizeof g_need_text)
        snprintf(g_need_text + n, sizeof g_need_text - (size_t)n, " %d more after it.", p->nneeds - 1);
    add_notice(UTHEME_SEV_WARNING, 0, g_need_text, 0, 0, p->dos ? 0 : page_item(&g_addfile));
}

// What the call that stopped it was for, as a person would say it: by its kind (w16_names.c's).
static void stop_words(const struct prog *p, char *out, size_t cap) {
    static const struct { const char *kind, *say; } SAY[] = {
        { "Serial ports", "a serial port" }, { "Printing", "a printer" }, { "Drivers", "a device driver" },
        { "Sound", "a sound device" }, { "Multimedia", "a multimedia device" }, { "Registry", "Windows' registry" },
        { "DDE", "a way to talk to other programs (DDE)" }, { "OLE", "a way to share documents (OLE)" },
    };
    char kind[40] = "";
    size_t n = strlen(p->stop_call);
    for (const char *l = str(p->kinds); *l; l = strchr(l, '\n') + 1)
        if (!strncmp(l, p->stop_call, n) && l[n] == '\t') { snprintf(kind, sizeof kind, "%.*s", (int)strcspn(l + n + 1, "\n"), l + n + 1); break; }
    for (unsigned i = 0; i < sizeof SAY / sizeof SAY[0]; i++)
        if (!strcmp(kind, SAY[i].kind)) { snprintf(out, cap, "It needs %s, which SaunaOS does not have.", SAY[i].say); return; }
    snprintf(out, cap, "It used a part of Windows that SaunaOS does not have yet: %s%s%s%s.", p->stop_call, kind[0] ? " (" : "",
             kind, kind[0] ? ")" : "");
}

static void notices(const struct prog *p) {
    static char apart[200];
    if (g_undo_dir && p->folder >= 0 && p->folder < g_nfolders && !strcmp(g_undo_dir, g_folders[p->folder].path)) {
        snprintf(apart, sizeof apart, "%s's programs are now shown separately.", str(g_undo_name));
        add_notice(UTHEME_SEV_NONE, 0, apart, "Undo", ACT_UNDO, 0);
    }
    if (p->nneeds) need_notice(p);
    if (p->checked && !p->ok && !p->dos)
        add_notice(UTHEME_SEV_WARNING, 0, p->foreign ? p->foreign : "Not a Windows 3.x program w16 can read.", 0, 0, 0);
    static char why[240], zero[300];
    const char *trace = p->trace ? "Open the trace" : 0;
    if (p->last == 2) {
        if (p->stop_call) stop_words(p, why, sizeof why);
        else if (p->last_text && p->last_text[0]) snprintf(why, sizeof why, "%s", p->last_text);
        else snprintf(why, sizeof why, "It did not say why.");
        add_notice(UTHEME_SEV_ERROR, "It stopped last time", why, p->stop_call ? "Details" : trace,
                   p->stop_call ? ACT_CALLS : trace ? ACT_TRACE : 0, 0);
    }
    if (p->nzeroed) {
        struct k_text t;
        K_TEXT_OVER(&t, zero);
        k_append(&t, "Last time it asked for %d thing%s SaunaOS does not have, and went on without: ", p->nzeroed,
                 p->nzeroed == 1 ? "" : "s");
        for (int i = 0; i < p->nzeroed; i++) {
            const char *name = strchr(p->zeroed[i], ' ');
            k_append(&t, "%s%s", i ? ", " : "", name ? name + 1 : p->zeroed[i]);
        }
        add_notice(UTHEME_SEV_WARNING, 0, zero, "Details", ACT_CALLS, 0);
    }
    if (p->refused)                              // the DOS window offered to run it so (dosapp16.c)
        add_notice(UTHEME_SEV_WARNING, 0,
                   "It looked for EMM386 and quit. Setting its memory manager to HIMEM only may let it run.", 0, 0, 0);
}

static struct uui_dropdown *row_box(int k) { return k >= P_DOS ? &g_dos[k - P_DOS] : &g_dd[k]; }

static void fill_cards(const struct prog *p) {
    for (int c = 0; c < 2; c++) {
        struct rpage_card *card = &g_rpage.card[c];
        card->n = 0;
        for (const signed char *k = CARDS[p->dos][c]; (p->ok || p->dos) && *k != P_END; k++)
            card->row[card->n++] = (struct rpage_row){
                .caption = *k >= P_DOS ? DOS_SETTINGS[*k - P_DOS].caption : SETTINGS[(int)*k].caption,
                .control = page_item(row_box(*k)) };
    }
    struct rpage_card *d = &g_rpage.card[RPAGE_DRIVES];
    d->n = 0;
    if (!(p->ok || p->dos)) return;
    d->row[d->n++] = (struct rpage_row){ .caption = "Drive C:", .control = page_item(&g_ddc) };
    d->row[d->n++] = (struct rpage_row){ .caption = "Its CD", .control = page_item(&g_dcd),
                                         .sub = p->dos && g_cd_info[0] ? g_cd_info : 0 };
    d->row[d->n++] = (struct rpage_row){ .caption = "As drive", .control = page_item(&g_dcl), .dim = g_dcl.disabled };
}

// A setting not at its default, in the words of the Settings line: "32 MB memory", "full screen", "mouse locked".
static void lower_first(char *t) { if (t[0] >= 'A' && t[0] <= 'Z' && t[1] >= 'a' && t[1] <= 'z') t[0] = (char)(t[0] + 32); }
static void setting_words(int k, char *out, size_t cap) {
    // Its value says it all, or with a word after it; the others are the caption and the value.
    static const struct { int k; const char *after; } BY_VALUE[] = {
        { P_DOS + 0, " speed" }, { P_DOS + 1, " processor" }, { P_DOS + 3, "" }, { P_DOS + 4, "" }, { P_DOS + 5, "" },
        { P_DOS + 6, "" }, { P_DOS + 7, " memory" }, { P_DOS + 8, "" }, { P_DOS + 9, "" }, { FX_ROW, " effect" },
        { 0, " size" }, { 6, " colours" },
    };
    int sel = uui_dropdown_selected(row_box(k)) - 1;
    char cap_t[48], val[64];
    snprintf(cap_t, sizeof cap_t, "%s", k >= P_DOS ? DOS_SETTINGS[k - P_DOS].caption : SETTINGS[k].caption);
    snprintf(val, sizeof val, "%s", k >= P_DOS ? DOS_SETTINGS[k - P_DOS].dflt[sel] : SETTINGS[k].names[sel]);
    lower_first(cap_t);
    if (!strcmp(val, "None")) { snprintf(out, cap, "no %s", cap_t); return; }
    for (unsigned i = 0; i < sizeof BY_VALUE / sizeof BY_VALUE[0] && strcmp(val, "Off"); i++)
        if (BY_VALUE[i].k == k) {
            if (k == P_DOS + 9) lower_first(val);
            snprintf(out, cap, "%s%s", val, BY_VALUE[i].after);
            return;
        }
    lower_first(val);
    snprintf(out, cap, "%s %s", cap_t, val);
}

// The two lines: what was changed, and where the program is.
static void fill_lines(const struct prog *p) {
    static char set[400], files[W16_PATH_MAX + 120];
    struct rpage_line *l = &g_rpage.line[RPAGE_SETTINGS];
    struct k_text t;
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {       // how many, then which
        K_TEXT_OVER(&t, set);
        if (n) k_append(&t, "You changed %d: ", n);
        n = 0;
        for (int c = 0; c < 2; c++)
            for (const signed char *k = CARDS[p->dos][c]; *k != P_END; k++) {
                char one[120];
                if (uui_dropdown_selected(row_box(*k)) <= 0) continue;
                setting_words(*k, one, sizeof one);
                k_append(&t, "%s%s", n++ ? ", " : "", one);
            }
    }
    if (!n) snprintf(set, sizeof set, "All at their defaults");
    l->icon = "tb-gear";
    l->head = p->ok || p->dos ? "Settings" : 0;
    l->text = set;
    l->link = n ? "Set all to default" : 0;
    l->act = ACT_DEFAULTS;
    l = &g_rpage.line[RPAGE_FILES];
    int others = g_prog[p->entry].others;
    K_TEXT_OVER(&t, files);
    const char *slash = strrchr(g_rpage.path, '/');
    k_append(&t, "%.*s", slash && slash > g_rpage.path ? (int)(slash - g_rpage.path) : 1, g_rpage.path);
    if (others) k_append(&t, " \xc2\xb7 %d other program%s", others, others == 1 ? "" : "s");
    if (uui_dropdown_selected(&g_ddc) > 0) k_append(&t, " \xc2\xb7 its own drive C:");
    if (uui_dropdown_selected(&g_dcd) > 0) k_append(&t, " \xc2\xb7 its own CD");
    l->icon = "folder";
    l->head = "Files";
    l->text = files;
}

// Every setting of the Settings line back to its default; its drives and CD are the Files line's.
static void all_defaults(const struct prog *p) {
    static struct w16_prefs eff;
    w16_prefs_load(&eff, p->path);
    uint64_t mask = w16_prefs_overridden(p->path);
    for (int c = 0; c < 2; c++)
        for (const signed char *k = CARDS[p->dos][c]; *k != P_END; k++) {
            if (*k == FX_ROW) mask &= ~W16_EFFECT_MASK;
            else mask &= ~(1ull << (*k >= P_DOS ? DOS_SETTINGS[*k - P_DOS].bit : SETTINGS[(int)*k].bit));
        }
    w16_prefs_save_program(p->path, &eff, mask);
}

// A date of the game information: "1996-01-29" as "29 January 1996"; a year alone stays one.
static void date_words(const char *d, char *out, size_t cap) {
    struct tm tm = { 0 };
    if (sscanf(d, "%4d-%2d-%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3 || tm.tm_mon < 1 || tm.tm_mon > 12) {
        snprintf(out, cap, "%s", d);
        return;
    }
    tm.tm_year -= 1900;
    tm.tm_mon--;
    char t[40];
    strftime(t, sizeof t, "%d %B %Y", &tm);
    snprintf(out, cap, "%s", t + (t[0] == '0'));
}

// "Action; Adventure" as a person lists them.
static void list_words(const char *v, char *out, size_t cap) {
    snprintf(out, cap, "%s", v);
    for (char *c = out; *c; c++) if (*c == ';') *c = ',';
}

static void add_fact(const char *cap, const char *value) {
    struct rpage_about *a = &g_rpage.about;
    if (!value[0] || a->nfact == RPAGE_FACTS) return;
    a->fact[a->nfact].cap = cap;
    a->fact[a->nfact++].value = value;
}

// The box of game `i`, fitted to the page's room for it; NULL while there is none.
static const struct uimg *box_picture(int i) {
    static struct uimg fit;
    static long long of;
    static int w, h;
    long long stamp;
    if (!rinfo_picture(i, GINFO_BOX, &stamp)) return 0;
    if (fit.px && of == stamp && w == rpage_box_w() && h == rpage_box_h()) return &fit;
    struct uimg im;
    if (rinfo_picture_load(i, GINFO_BOX, &im) < 0) return 0;
    of = stamp;
    int ok = rpic_fit(&im, 0, w = rpage_box_w(), h = rpage_box_h(), &fit) == 0;
    uimg_free(&im);
    return ok ? &fit : 0;
}

// What is known of the game `p` is: the stars and the About card, and `meta` "1996 \xb7 3D Realms \xb7 Shooter". 1 when it is.
static int info_fill(struct prog *p, char *meta, size_t cap) {
    static int shown_id, shown_gen;
    static char score[8], rated[60], date[48], genres[160], players[24];
    struct rpage_about *a = &g_rpage.about;
    int i = info_of(p);
    const struct ginfo_game *e = rinfo_at(i);
    a->on = e != 0;
    a->nfact = 0;
    g_rpage.rated = 0;
    if (!e) return 0;
    if (shown_id != e->id || shown_gen != rinfo_gen()) {     // the text is read once, and keeps its selection
        char *t = rinfo_about(i);
        uui_para_free(&g_about);
        uui_para_init(&g_about, t ? t : "");
        free(t);
        shown_id = e->id;
        shown_gen = rinfo_gen();
        a->open = 0;
    }
    if (e->votes > 0 && e->rating > 0) {
        int tenths = (e->rating + 5) / 10;
        g_rpage.rating = e->rating;
        snprintf(score, sizeof score, "%d.%d", tenths / 10 % 10, tenths % 10);
        snprintf(rated, sizeof rated, "%d rating%s, LaunchBox", e->votes, e->votes == 1 ? "" : "s");
        g_rpage.score = score;
        g_rpage.rated = rated;
    }
    date_words(e->date, date, sizeof date);
    list_words(e->genres, genres, sizeof genres);
    int most = atoi(e->players);
    snprintf(players, sizeof players, most > 1 ? "Up to %d" : most == 1 ? "1" : "", most);
    add_fact("Released", date);
    add_fact("Developer", e->developer);
    add_fact("Publisher", e->publisher);
    add_fact("Genre", genres);
    add_fact("Players", players);
    a->text = page_item(&g_about);
    a->box = box_picture(i);
    a->from = "From the LaunchBox Games Database";
    a->from_short = "From LaunchBox";
    a->act_more = ACT_MORE;
    a->act_wrong = ACT_WRONG;
    const char *who = e->developer[0] ? e->developer : e->publisher;
    struct k_text t;
    k_text_init(&t, meta, cap);
    if (e->date[0]) k_append(&t, "%.4s \xc2\xb7 ", e->date);
    if (who[0]) k_append(&t, "%s \xc2\xb7 ", who);
    if (e->genres[0]) k_append(&t, "%.*s \xc2\xb7 ", (int)strcspn(e->genres, ";"), e->genres);
    return 1;
}

// Everything the page says of its program, from what is known of it now.
static void page_fill(const struct prog *p) {
    static char title[160], meta[240], path[W16_PATH_MAX + 8], others[48];
    g_rpage.nchip = g_rpage.nnotice = g_rpage.nlink = 0;
    g_rpage.title = 0;
    g_rpage.about.on = 0;
    if (!p) return;
    snprintf(title, sizeof title, "%s", prog_title(p));
    char when[40] = "";
    if (p->last) last_when_text(p->last_when, when, sizeof when);
    // A program behind a game, or in a folder of them: the folder it is in; else its category.
    const char *cat = folder_cat(p->folder), *in = is_entry(p) && p->solo ? (cat[0] ? rcat_leaf(cat) : "") : folder_name(p->folder);
    char game[200];
    if (info_fill(&g_prog[p - g_prog], game, sizeof game)) snprintf(meta, sizeof meta, "%s%s%s", game, p->last ? "last run " : "never run", when);
    else snprintf(meta, sizeof meta, "%s%s%s \xc2\xb7 %s%s", p->dos ? "MS-DOS" : p->ok ? "Windows 3.x" : p->checked ? "Not runnable" : "Checking...",
             in[0] ? " \xc2\xb7 " : "", in, p->last ? "last run " : "never run", when);
    const char *home = udir_home();
    size_t hl = strlen(home);
    int tilde = hl > 1 && !strncmp(p->path, home, hl) && p->path[hl] == '/';
    snprintf(path, sizeof path, "%s%s", tilde ? "~" : "", p->path + (tilde ? hl : 0));
    g_rpage.title = title;
    g_rpage.meta = meta;
    g_rpage.path = path;
    g_rpage.pic = page_picture(p);
    if (!page_shot(p)) {
        g_rpage.hero_a = p->dos ? ugfx_rgb(0x2B, 0x22, 0x42) : ugfx_rgb(0x3A, 0x47, 0x60);
        g_rpage.hero_b = p->dos ? ugfx_rgb(0x10, 0x11, 0x20) : ugfx_rgb(0x1C, 0x22, 0x30);
    }
    g_rpage.run = p->ok || p->dos || !p->checked ? page_item(&g_run) : 0;
    g_rpage.gear = p->ok || p->dos ? page_item(&g_gear) : 0;
    g_rpage.star = page_item(&g_star);
    g_star.fg = g_prog[p->entry].fav ? STAR_GOLD : ugfx_rgb(255, 255, 255);
    g_rpage.more = page_item(&g_dots);
    g_run.disabled = !runnable(p);               // it cannot start without the file
    if (p->dos) dos_chips(p);
    else if (p->ok) win_chips(p);
    notices(p);
    fill_cards(p);
    int n = g_prog[p->entry].others;
    if (n) {
        snprintf(others, sizeof others, "Other programs in this folder (%d)", n);
        g_rpage.link[g_rpage.nlink++] = (struct rpage_link){ others, ACT_OTHERS };
    }
    if (p->ok) g_rpage.link[g_rpage.nlink++] = (struct rpage_link){ "Its INI file", ACT_INI };
    if (p->dos && p->trace) g_rpage.link[g_rpage.nlink++] = (struct rpage_link){ "Open the trace", ACT_TRACE };   // no Details
    fill_lines(p);
}

static void page_opened(const struct prog *p) {
    (void)p;
    g_rpage.line[RPAGE_SETTINGS].open = g_rpage.line[RPAGE_FILES].open = g_rpage.about.open = 0;
    uui_edit_init(&g_about.ed);                  // nothing of it selected, as page_fill() may keep the text
    g_about.ed.flags = UUI_EDIT_READONLY;
    uui_scrollview_set_offset(&g_scroll, 0);
    uui_helptip_close(&g_help);
    fill_settings();
    page_fill(page_prog());
}

static void fill_page(void) {
    fill_settings();
    page_fill(cur());
}

static const struct prog *g_pick_prog;       // whose drive C: the chooser is for
static void prog_drive_c(const char *path) {
    for (int i = 0; i < g_nprog; i++)
        if (&g_prog[i] == g_pick_prog) set_prog_drive_c(g_pick_prog, path);
    fill_page();
}

static void pick_folder(int why, int row, const char *title, const char *start);
static void pick_image(int why, int row, const char *title, const char *start);

// The page's Its CD list, or its letter, changed.
static void cd_chosen(int letter_changed) {
    const struct prog *p = cur();
    if (!p) return;
    char dir[W16_PATH_MAX];
    if (letter_changed) {
        set_prog_cd(p, 0, (char)('D' + uui_dropdown_selected(&g_dcl)));
    } else {
        int sel = uui_dropdown_selected(&g_dcd);
        if (sel < 0 || sel >= g_cd_n) return;
        g_pick_prog = p;
        prog_dir(p, dir, sizeof dir);
        switch (g_cd_kind[sel]) {
        case CDK_NONE:   set_prog_cd(p, 0, 0); break;
        case CDK_FOLDER: pick_folder(7, -1, "Choose the folder that is its CD", dir); break;     // PICK_PROG_CD
        case CDK_IMAGE:  pick_image(8, -1, "Choose its CD's disc image", udir_home()); break;       // PICK_PROG_CD_IMAGE
        default: break;
        }
    }
    fill_page();
}

// The page's Drive C: list changed.
static void drive_c_chosen(void) {
    const struct prog *p = cur();
    int sel = uui_dropdown_selected(&g_ddc);
    if (!p || sel < 0 || sel >= g_dc_n) return;
    char dir[W16_PATH_MAX];
    switch (g_dc_kind[sel]) {
    case DC_DEFAULT:    set_prog_drive_c(p, 0); break;
    case DC_ITS_FOLDER: prog_dir(p, dir, sizeof dir); set_prog_drive_c(p, dir); break;
    case DC_CHOOSE:
        g_pick_prog = p;
        prog_dir(p, dir, sizeof dir);
        pick_folder(6, -1, "Choose the program's drive C:", dir);   // PICK_PROG_C
        break;
    default: break;
    }
    fill_page();
}

// --- actions --------------------------------------------------------------------

int retro_run(const char *path, int how) {
    static const char *const HOW[] = { "", " with trace", " skipping missing calls" };
    ulogf("retrolauncher: run %s%s\n", file_name(path), HOW[how]);
    char trace[W16_PROG_PATH];
    char *args[5] = { "w16", 0 };
    int n = 1;
    if (how == RETRO_RUN_TRACE) {
        mkdir(W16_STATE_DIR, 0755);
        w16_trace_path(path, trace, sizeof trace);
        args[n++] = "--trace";
        args[n++] = trace;
    } else if (how == RETRO_RUN_SKIP) {
        args[n++] = "--skip-missing";
    }
    args[n++] = (char *)path;
    args[n] = 0;
    return sys_spawn_argv(W16_BIN, args);
}

static void run_as(const char *path, int how) {
    int pid = path ? retro_run(path, how) : -1;
    if (pid > 0 && g_app) uapp_track_child(g_app, pid);
}
static void run(const char *path) { run_as(path, RETRO_RUN_PLAIN); }

// The DOS Prompt in a DOS program's folder (`w16 --prompt FOLDER`), as Windows' "Open command window here".
static void open_prompt(const struct prog *p) {
    char dir[W16_PATH_MAX];
    prog_dir(p, dir, sizeof dir);
    ulogf("retrolauncher: prompt %s\n", dir);
    char *args[] = { "w16", "--prompt", dir, 0 };
    int pid = sys_spawn_argv(W16_BIN, args);
    if (pid > 0 && g_app) uapp_track_child(g_app, pid);
}

// Its INI file in Notepad -- made first, empty, when there is none: a program whose installer cannot run
// here reads its settings from it all the same.
static void open_ini(void) {
    if (!g_ini_found) {
        char dir[sizeof g_ini_host];
        snprintf(dir, sizeof dir, "%s", g_ini_host);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        mkdir(dir, 0755);
        FILE *f = fopen(g_ini_host, "a");
        if (!f) { ulogf("retrolauncher: cannot make %s\n", g_ini_host); return; }
        fclose(f);
        g_ini_found = 1;
        ulogf("retrolauncher: made %s\n", g_ini_host);
    }
    ulogf("retrolauncher: ini %s\n", g_ini_host);
    uapp_spawn(g_app, ULAUNCH_EDIT_EXEC, g_ini_host);
}

// The trace a run wrote, in Log Viewer -- which keeps a long file's newest lines, the ones before a stop.
#define LOGVIEW_BIN "/bin/wm/apps/logview"
static void open_trace(const struct prog *p) {
    if (!p || !p->trace) return;
    ulogf("retrolauncher: trace %s\n", p->trace);
    uapp_spawn(g_app, LOGVIEW_BIN, p->trace);
}

// The calls window, its own process: `retrolauncher --calls PATH`.
static void show_calls(const char *path) {
    char *args[] = { "retrolauncher", "--calls", (char *)path, 0 };
    sys_spawn_argv("/bin/wm/apps/retrolauncher", args);
}

// --- the folders: a list kept in order, changed in place or in Options ------------

// `path` added at the end of `*f`; its index, or -1. Already there: that one.
static int folders_add(struct w16_folder **f, int *n, const char *path) {
    for (int i = 0; i < *n; i++)
        if (!strcmp((*f)[i].path, path)) return i;
    struct w16_folder *g = realloc(*f, sizeof **f * (size_t)(*n + 1));
    if (!g) return -1;
    *f = g;
    g[*n].path = strdup(path);
    g[*n].name = strdup("");
    g[*n].cat = strdup("");
    if (!g[*n].path || !g[*n].name || !g[*n].cat) { free(g[*n].path); free(g[*n].name); free(g[*n].cat); return -1; }
    return (*n)++;
}

static void folders_remove(struct w16_folder *f, int *n, int i) {
    if (i < 0 || i >= *n) return;
    free(f[i].path);
    free(f[i].name);
    free(f[i].cat);
    memmove(&f[i], &f[i + 1], sizeof *f * (size_t)(*n - i - 1));
    (*n)--;
}

// Row `i` one place up (by -1) or down (+1); where it went, or `i`.
static int folders_move(struct w16_folder *f, int n, int i, int by) {
    int j = i + by;
    if (i < 0 || j < 0 || i >= n || j >= n) return i;
    struct w16_folder t = f[i];
    f[i] = f[j];
    f[j] = t;
    return j;
}

// The nearest folder before (by -1) or after (+1) folder `f` in the same category -- where Move up and
// Move down take it, the sidebar listing a category's folders together -- or -1.
static int sibling(int f, int by) {
    if (f < 0 || f >= g_nfolders) return -1;
    for (int j = f + by; j >= 0 && j < g_nfolders; j += by)
        if (!strcmp(str(g_folders[j].cat), str(g_folders[f].cat))) return j;
    return -1;
}

static void set_owned(char **to, const char *s) {
    char *c = strdup(s);
    if (!c) return;
    free(*to);
    *to = c;
}

// A folder's .exe files, for a list's Programs column.
static int count_programs(const char *dir) {
    struct ulist_entry *ents;
    int n = ulistdir(dir, &ents), k = 0;
    for (int i = 0; i < n; i++) k += retro_is_program(ents[i].name);
    free(n >= 0 ? ents : 0);
    return k;
}

// Program Manager's group for each folder made again (`w16 --groups`, in w16's sandbox): its groups
// follow the list. Nothing waits for it.
static void groups_follow(void) {
    char *args[] = { "w16", "--groups", 0 };
    int pid = sys_spawn_argv(W16_BIN, args);
    if (pid > 0 && g_app) uapp_track_child(g_app, pid);
}


// Is the folder list `f` (n of them) the one shown -- each path, name and category, in order?
static int same_str(const char *a, const char *b) { return !strcmp(a ? a : "", b ? b : ""); }
static int folders_same(const struct w16_folder *f, int n) {
    if (n != g_nfolders) return 0;
    for (int i = 0; i < n; i++)
        if (!same_str(f[i].path, g_folders[i].path) || !same_str(f[i].name, g_folders[i].name) ||
            !same_str(f[i].cat, g_folders[i].cat))
            return 0;
    return 1;
}

// The sidebar for a list of programs read anew; a page whose program is gone gives way to All.
static void relist(void) {
    if (g_page && !page_prog()) choose(HOME_ID);
    build_sidebar();
}

// The folder listed, found again by its path: moved, removed, or among others now.
static void list_follow(void) {
    if (g_list_id < 0 || is_drive_id(g_list_id) || is_cat_id(g_list_id)) return;
    g_list_id = -1;
    for (int i = 0; i < g_nfolders; i++)
        if (!strcmp(g_folders[i].path, str(g_list_path))) g_list_id = i;
}

static void folders_changed(int select) {
    list_follow();
    w16_folders_save(g_folders, g_nfolders);
    groups_follow();
    find_programs();
    relist();
    if (select >= 0) choose(select);
    build_view();
    fill_page();
}

// Which folder a Folder command is for: the one right-clicked, else the
// sidebar's choice (-1 for All programs).
static int g_ctx_folder = -1;
static int target_folder(void) {
    const struct prog *p = page_prog();
    return g_ctx_folder >= 0 ? g_ctx_folder : p ? p->folder : g_list_id;
}

// --- choosing a folder, for whichever asked ----------------------------------------

enum pick { PICK_GAME = 100, PICK_ADD = 0, PICK_CHANGE, PICK_OPT_ADD, PICK_OPT_CHANGE, PICK_DRIVE_ADD, PICK_DRIVE_CHANGE, PICK_PROG_C,
            PICK_PROG_CD, PICK_PROG_CD_IMAGE, PICK_DLL };
_Static_assert(PICK_PROG_C == 6 && PICK_PROG_CD == 7 && PICK_PROG_CD_IMAGE == 8,
               "drive_c_chosen() and cd_chosen() name them by number, being above the enum");
static int g_pick;
static int g_pick_row;                       // the row a Change is for
static struct uui_nameask g_ask;             // Rename...

static void opt_folders_changed(int select);
static void opt_drives_changed(int select);
static struct w16_folder *g_ofold;           // Options' copy of the folders, until OK
static int g_nofold;
static struct w16_prefs g_edit;
static struct uui_crtpick g_fxpick;          // Options > Screen effect
static char g_drive_rows[W16_DRIVES + 2];    // Options' Drives list: its letters, C: to Z:
static int g_ndrive_rows;

static char *drive_slot(struct w16_prefs *p, char d) {
    return d == 'C' ? p->drive_c : d >= 'D' && d < 'D' + W16_DRIVES ? p->drive[d - 'D'] : 0;
}

static void cd_set(struct w16_prefs *p, char d, int on);
static struct uui_listedit g_drives;         // Options' Drives list (its page is below)

// --- ADD FILE...: the DLL a program cannot start without -------------------------------------
//
// SaunaOS ships no vendor runtime (docs/decisions/gui-w16.md, "Windows' own DLLs are w16's code; a
// program's redistributables run as shipped"), so the person supplies it. The file is copied into
// the program's drive C: WINDOWS\SYSTEM under the name the program imports -- where the loader looks
// after the program's own folder -- and `w16 --check` asked again: this app never reads a Windows
// file itself, so whether the copy is a library w16 can load is w16's answer, not ours.
static char *g_dll_for;                      // the program the chooser is for, by path
static void chosen(void *ctx, const char *path);

static void pick_dll(const struct prog *p) {
    static const struct uui_filedialog_filter FILTERS[] = {
        { "Windows libraries (*.DLL)", uui_filedialog_by_ext, (void *)".dll", 0 }, UUI_FILEDIALOG_ALL_FILES,
    };
    if (!p || !p->nneeds || uui_filedialog_is_open(&g_chooser)) return;
    free(g_dll_for);
    if (!(g_dll_for = strdup(p->path))) return;
    g_pick = PICK_DLL;
    static char title[64];
    snprintf(title, sizeof title, "Choose %s", p->needs[0]);
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_OPEN, .title = title, .start_dir = udir_home(),
                                     .filters = FILTERS, .filter_count = 2 };
    uui_filedialog_open(g_app, &g_chooser, &o, chosen, g_app);
}

static void add_dll(const char *from) {
    struct prog *p = 0;
    for (int i = 0; i < g_nprog && !p; i++)
        if (g_dll_for && !strcmp(g_prog[i].path, g_dll_for)) p = &g_prog[i];
    if (!p || !p->nneeds) return;
    static struct w16_prefs eff;                 // ~3 KB with the drives: not on the stack
    static struct ufileop op;                    // tens of KB: file scope
    w16_prefs_load(&eff, p->path);
    char dir[512], to[600], need[32];
    snprintf(need, sizeof need, "%s", p->needs[0]);
    if (w16_windows_dir(eff.drive_c, 1, 1, dir, sizeof dir) < 0 ||
        snprintf(to, sizeof to, "%s/%s", dir, need) >= (int)sizeof to) {
        ulogf("retrolauncher: add file: cannot make %s's C:\\WINDOWS\\SYSTEM\n", eff.drive_c);
        return;
    }
    int r = ufileop_copy(from, to, &op, &(struct ufileop_policy){ 0 });
    ulogf("retrolauncher: add file %s as %s: %s\n", from, to, r == UFILEOP_OK ? "copied" : "failed");
    if (r != UFILEOP_OK) return;
    recheck(p);
    p->bad_copy = 0;
    build_sidebar();
    for (int i = 0; i < p->nneeds; i++) p->bad_copy |= !strcasecmp(p->needs[i], need);
    ulogf("retrolauncher: needs %s: %d%s\n", file_name(p->path), p->nneeds, p->bad_copy ? ", the copy unusable" : "");
    fill_page();
}

static void ask_game(const char *path);
static void chosen(void *ctx, const char *path) {
    (void)ctx;
    if (!path) return;
    switch (g_pick) {
    case PICK_GAME: ask_game(path); break;
    case PICK_ADD: {
        int i = folders_add(&g_folders, &g_nfolders, path);
        if (i >= 0) folders_changed(i);
        break;
    }
    case PICK_CHANGE:
        if (g_pick_row >= 0 && g_pick_row < g_nfolders) {
            set_owned(&g_folders[g_pick_row].path, path);
            folders_changed(g_pick_row);
        }
        break;
    case PICK_OPT_ADD: opt_folders_changed(folders_add(&g_ofold, &g_nofold, path)); break;
    case PICK_OPT_CHANGE:
        if (g_pick_row >= 0 && g_pick_row < g_nofold) set_owned(&g_ofold[g_pick_row].path, path);
        opt_folders_changed(g_pick_row);
        break;
    case PICK_DRIVE_ADD:
        for (char d = 'D'; d < 'D' + W16_DRIVES; d++) {
            char *slot = drive_slot(&g_edit, d);
            if (slot[0]) continue;
            snprintf(slot, W16_PATH_MAX, "%s", path);
            if (drive_is_image(slot)) cd_set(&g_edit, d, 1);
            opt_drives_changed(d);
            break;
        }
        break;
    case PICK_DRIVE_CHANGE:
        if (g_pick_row >= 0 && g_pick_row < g_ndrive_rows) {
            char d = g_drive_rows[g_pick_row], *slot = drive_slot(&g_edit, d);
            if (slot) snprintf(slot, W16_PATH_MAX, "%s", path);
            // A disc image is a CD-ROM, labelled by the disc.
            if (slot && d != 'C' && drive_is_image(slot)) {
                cd_set(&g_edit, d, 1);
                g_edit.label[d - 'D'][0] = 0;
            }
            opt_drives_changed(d);
        }
        break;
    case PICK_PROG_C: prog_drive_c(path); break;
    case PICK_PROG_CD: case PICK_PROG_CD_IMAGE:
        for (int i = 0; i < g_nprog; i++)
            if (&g_prog[i] == g_pick_prog) set_prog_cd(g_pick_prog, path, 0);
        fill_page();
        break;
    case PICK_DLL: add_dll(path); break;
    }
    uapp_redraw(g_app);
}

static void pick_folder(int why, int row, const char *title, const char *start) {
    if (uui_filedialog_is_open(&g_chooser)) return;
    g_pick = why;
    g_pick_row = row;
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_FOLDER, .title = title,
                                     .start_dir = start && start[0] ? start : udir_home() };
    uui_filedialog_open(g_app, &g_chooser, &o, chosen, g_app);
}

static int is_iso_name(void *ctx, const char *dir, const struct ulist_entry *e) {
    (void)ctx;
    (void)dir;
    size_t n = strlen(e->name);
    return e->is_dir || (n > 4 && (!strcasecmp(e->name + n - 4, ".iso") || !strcasecmp(e->name + n - 4, ".cue")));
}

// A disc image to open: an .iso, a .cue, or any file (one is checked when it is used).
static int is_game_file(void *ctx, const char *dir, const struct ulist_entry *e) {
    size_t n = strlen(e->name);
    return is_iso_name(ctx, dir, e) || (n > 4 && !strcasecmp(e->name + n - 4, ".zip"));
}
static void pick_game_file(void) {
    static const struct uui_filedialog_filter FILTERS[] = {
        { "Games (*.zip, *.iso, *.cue)", is_game_file, 0, 0 }, UUI_FILEDIALOG_ALL_FILES,
    };
    if (uui_filedialog_is_open(&g_chooser)) return;
    g_pick = PICK_GAME;
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_OPEN, .title = "Choose the game's .zip or CD image",
                                     .start_dir = udir_path(UDIR_DOWNLOADS), .filters = FILTERS, .filter_count = 2 };
    uui_filedialog_open(g_app, &g_chooser, &o, chosen, g_app);
}

static void pick_image(int why, int row, const char *title, const char *start) {
    static const struct uui_filedialog_filter FILTERS[] = {
        { "Disc images (*.iso, *.cue)", is_iso_name, 0, 0 }, UUI_FILEDIALOG_ALL_FILES,
    };
    if (uui_filedialog_is_open(&g_chooser)) return;
    g_pick = why;
    g_pick_row = row;
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_OPEN, .title = title,
                                     .start_dir = start && start[0] ? start : udir_home(),
                                     .filters = FILTERS, .filter_count = 2 };
    uui_filedialog_open(g_app, &g_chooser, &o, chosen, g_app);
}

// ADD DRIVE... AND CHANGE... ASK WHICH KIND: a folder, or a disc image (R3 on the Retro Launcher
// canvas) -- a drop-down under the button (uapp_popup_menu()).
enum { DK_FOLDER = 1, DK_IMAGE };
static const struct uui_menu_item DRIVE_KIND_ITEMS[] = {
    UUI_MENU("A folder...", DK_FOLDER, 0),
    UUI_MENU("A disc image (.iso)...", DK_IMAGE, 0),
};
static int g_kind_change;                    // the drop-down is Change...'s, for g_pick_row

static int drive_kind_run(void *w, int code) {
    (void)w;
    int row = g_kind_change ? uui_listedit_selected(&g_drives) : -1;
    const char *start = row >= 0 && row < g_ndrive_rows ? drive_slot(&g_edit, g_drive_rows[row]) : udir_home();
    if (code == DK_FOLDER)
        pick_folder(g_kind_change ? PICK_DRIVE_CHANGE : PICK_DRIVE_ADD, row,
                    g_kind_change ? "Choose the drive's folder" : "Choose the folder for a new drive", start);
    else if (code == DK_IMAGE)
        pick_image(g_kind_change ? PICK_DRIVE_CHANGE : PICK_DRIVE_ADD, row,
                   g_kind_change ? "Choose the drive's disc image" : "Choose a disc image for a new drive", udir_home());
    return 0;
}

static void drive_kind_menu(int change) {
    static struct uui_ctxmenu_src src = { 0, DRIVE_KIND_ITEMS, 2, 0, drive_kind_run };
    g_kind_change = change;
    const struct uui_button *b = &g_drives.btn[change ? 1 : 0];
    uapp_popup_menu(&src, 0, b->x, b->y + b->h);
}

// Rename...: the launcher's folder, or Options' copy of it; a category (its own name: everything in and
// under it follows); the program shown. Category > New category...: a top-level category for the folder;
// New sub-category...: an empty category in the one it is for.
enum { ASK_FOLDER, ASK_OPT_FOLDER, ASK_CAT_RENAME, ASK_CAT_NEW, ASK_CAT_SUB, ASK_PROG };
static int g_ask_kind;
static char *g_ask_path;                     // the program, or the category, by path: the list may change under the dialog

// Category path `parent`/`name` (`name` alone at the top), allocated.
static char *cat_join(const char *parent, size_t plen, const char *name) {
    char *out = 0;
    if (asprintf(&out, "%.*s%s%s", (int)plen, parent, plen ? "/" : "", name) < 0) out = 0;
    return out;
}

// Category `path` chosen, the closed ones above it opened, and listed.
static void show_cat(const char *path) {
    int c = rcat_find(path, strlen(path));
    choose(c >= 0 ? CAT_ID0 + c : -1);
    build_view();
    fill_page();
}

// A name is kept in a settings file, where '#' starts a comment: one would cut it short. A category's
// may not hold '|' either, which divides the closed ones in the launcher's state.
static const char *name_check(void *ctx, const char *name) {
    (void)ctx;
    return strchr(name, '#') ? "A name cannot contain #" : 0;
}

// ...nor '/', which divides a category from the one it is in.
// Would category `from` put in `into` (-1 the top) land on ANOTHER category's path? Two would merge without a word,
// and their closed states with them: refused where the move is offered.
static int cat_clash(const char *from, int into) {
    const char *in = into >= 0 ? rcat_path(into) : "";
    char *to = cat_join(in, strlen(in), rcat_leaf(from));
    int clash = to && strcmp(to, from) && rcat_find(to, strlen(to)) >= 0;
    free(to);
    return clash;
}

static const char *cat_name_check(void *ctx, const char *name) {
    if (strchr(name, '/')) return "A category's name cannot contain /";
    if (strchr(name, '|')) return "A category's name cannot contain |";
    if (name[0] && g_ask_path && (g_ask_kind == ASK_CAT_RENAME || g_ask_kind == ASK_CAT_SUB)) {
        size_t plen = g_ask_kind == ASK_CAT_RENAME ? rcat_parent_len(g_ask_path) : strlen(g_ask_path);
        char *to = cat_join(g_ask_path, plen, name);
        int taken = to && strcmp(to, g_ask_path) && rcat_find(to, strlen(to)) >= 0;
        free(to);
        if (taken) return "A category of that name is already there";
    }
    return name_check(ctx, name);
}

static void renamed(void *ctx, const char *name) {
    (void)ctx;
    switch (g_ask_kind) {
    case ASK_OPT_FOLDER:
        if (g_pick_row >= 0 && g_pick_row < g_nofold) set_owned(&g_ofold[g_pick_row].name, name);
        opt_folders_changed(g_pick_row);
        break;
    case ASK_FOLDER:
        if (g_pick_row >= 0 && g_pick_row < g_nfolders) {
            // The folder is one game: the name is the game's, whatever its program was called before.
            struct prog *game = folder_game(g_pick_row);
            if (game && !strcmp(name, prog_title(game))) break;   // left as it was
            set_owned(&g_folders[g_pick_row].name, name);
            if (game && game->custom && game->custom[0]) w16_prog_set_name(game->path, "");
            folders_changed(g_pick_row);
        }
        break;
    case ASK_CAT_RENAME: {                       // its own name: the path's last part
        char *to = g_ask_path && name[0] ? cat_join(g_ask_path, rcat_parent_len(g_ask_path), name) : 0;
        if (to && strcmp(to, g_ask_path)) {
            rcat_move(g_folders, g_nfolders, g_ask_path, to);
            folders_changed(-1);
            show_cat(to);
            ulogf("retrolauncher: renamed category %s to %s\n", g_ask_path, to);
        }
        free(to);
        break;
    }
    case ASK_CAT_SUB: {
        char *to = g_ask_path && name[0] ? cat_join(g_ask_path, strlen(g_ask_path), name) : 0;
        if (to) {
            int added = rcat_add_empty(to) == 1;  // one there already is chosen instead
            build_sidebar();
            show_cat(to);
            if (added) ulogf("retrolauncher: new category %s\n", to);
        }
        free(to);
        break;
    }
    case ASK_CAT_NEW:
        if (g_pick_row >= 0 && g_pick_row < g_nfolders && name[0]) {
            set_owned(&g_folders[g_pick_row].cat, name);
            folders_changed(g_pick_row);
        }
        break;
    case ASK_PROG:
        for (int i = 0; g_ask_path && i < g_nprog; i++)
            if (!strcmp(g_prog[i].path, g_ask_path)) {
                // The name it would have anyway is no name of its own: it keeps following its folder.
                char *own = g_prog[i].custom;
                g_prog[i].custom = 0;
                if (!strcmp(name, prog_title(&g_prog[i]))) name = "";
                g_prog[i].custom = own;
                if (w16_prog_set_name(g_ask_path, name) == 0) set_str(&g_prog[i].custom, name);
                else ulogf("retrolauncher: %s's name could not be saved\n", g_ask_path);
                build_sidebar();
                build_view();
                fill_page();
                ulogf("retrolauncher: named %s \"%s\"\n", file_name(g_ask_path), prog_title(&g_prog[i]));
            }
        break;
    }
    uapp_redraw(g_app);
}

static void rename_folder(int opt, int row) {
    const struct w16_folder *f = opt ? &g_ofold[row] : &g_folders[row];
    if (uui_nameask_is_open(&g_ask)) return;
    g_ask_kind = opt ? ASK_OPT_FOLDER : ASK_FOLDER;
    g_pick_row = row;
    // A folder that is one game shows the game's name: that is the one changed.
    const struct prog *game = opt ? 0 : folder_game(row);
    uui_nameask_open(&g_ask, g_app, game ? "Rename" : "Rename folder",
                     "Shown in the list as (empty: the folder's own name)", game ? prog_title(game) : folder_label(f),
                     "Rename", name_check, renamed, 0);
}

// A category's or a program's name, asked for; `row` the folder it is about, `path` the program or category.
static void ask_name(int kind, int row, const char *path) {
    if (uui_nameask_is_open(&g_ask)) return;
    g_ask_kind = kind;
    g_pick_row = row;
    free(g_ask_path);
    g_ask_path = path ? strdup(path) : 0;
    if (kind == ASK_CAT_RENAME)
        uui_nameask_open(&g_ask, g_app, "Rename category", "The category's name", rcat_leaf(path), "Rename",
                         cat_name_check, renamed, 0);
    else if (kind == ASK_CAT_SUB)
        uui_nameask_open(&g_ask, g_app, "New sub-category", "A category in it named", "", "OK", cat_name_check,
                         renamed, 0);
    else if (kind == ASK_CAT_NEW)
        uui_nameask_open(&g_ask, g_app, "New category", "Put the folder in a new category named", "", "OK",
                         cat_name_check, renamed, 0);
    else {
        const struct prog *p = 0;
        for (int i = 0; i < g_nprog && path; i++)
            if (!strcmp(g_prog[i].path, path)) p = &g_prog[i];
        if (!p) return;
        uui_nameask_open(&g_ask, g_app, "Rename program", "Shown in the list as (empty: its own name)",
                         prog_title(p), "Rename", name_check, renamed, 0);
    }
}

// The Category submenu (Folder, and a folder's right-click menu): No category, every category as a tree, New
// category...; and Move to (a category's): Top level, every category -- itself and what is below it greyed.
// Made again whenever the category table changes: the items point into it.
static struct rcat_menu g_cat_menu, g_move_menu;

static void build_cat_menu(void) {
    static const struct uui_menu_item head[] = { UUI_MENU("No category", CMD_CAT_NONE, 0), UUI_MENU_SEP };
    static const struct uui_menu_item tail[] = { UUI_MENU_SEP, UUI_MENU("New category...", CMD_CAT_NEW, 0) };
    static const struct uui_menu_item top[] = { UUI_MENU("Top level", CMD_MOVE_TOP, 0), UUI_MENU_SEP };
    rcat_menu_build(&g_cat_menu, CMD_CAT0, head, 2, tail, 2);
    rcat_menu_build(&g_move_menu, CMD_MOVE0, top, 2, 0, 0);
}

// --- Options: the defaults ----------------------------------------------------------


// The Drives list: C:, the drives set, then Z:; what each holds, worked
// out when the list changes rather than as it paints.
static struct uui_listedit g_drives;
static char g_drive_holds[W16_DRIVES + 2][64];
static const struct uui_table_column DRIVE_COLS[] = {
    { "Drive", 6, UUI_TALIGN_LEFT, 0, 0 }, { "Folder", 0, UUI_TALIGN_LEFT, 0, 0 }, { "Type", 10, UUI_TALIGN_LEFT, 0, 0 },
    { "Label", 12, UUI_TALIGN_LEFT, 0, 0 }, { "Holds", 20, UUI_TALIGN_LEFT, 0, 0 },
};

// UNDER THE LIST, THE SELECTED DRIVE'S TYPE AND LABEL, edited in place: Folder or CD-ROM (`cd_drives`), and
// its label (`label_d`..), empty for its folder's name, which the field shows greyed. C: and Z: are always
// folders and keep their folders' labels: shown, not editable.
static const char *const TYPE_NAMES[] = { "Folder", "CD-ROM" };   // the log's words
// retrolauncher.ui's: the selected drive's Type and Label, under the list.
static struct uui_segmented *g_drv_type;
static int g_drv_cd_at;                      // the Type row's CD-ROM segment
static struct uui_textbox *g_drv_label;
static char g_drv_editing;                   // the drive the two rows show, 0 for none
static char g_drv_derived[W16_LABEL_MAX];    // its folder's name as a label: the field's greyed hint

static void cd_set(struct w16_prefs *p, char d, int on) {
    char out[W16_DRIVES + 1];
    int n = 0;
    for (char k = 'D'; k < 'D' + W16_DRIVES; k++)
        if (k == d ? on : w16_prefs_is_cd(p, k)) out[n++] = k;
    out[n] = 0;
    memcpy(p->cd_drives, out, (size_t)n + 1);
}

// Drive `d`'s label in Options' copy: its own, or (`own` 0) the one its folder gives it.
static void edit_label(char d, int own, char *out) {
    const char *root = d == 'Z' ? "" : drive_slot(&g_edit, d);
    char *slot = d >= 'D' && d < 'D' + W16_DRIVES ? g_edit.label[d - 'D'] : 0, keep[W16_LABEL_MAX] = "";
    if (slot && !own) { snprintf(keep, sizeof keep, "%s", slot); slot[0] = 0; }
    if (!any_drive_label(&g_edit, d, root, out)) out[0] = 0;
    if (slot && !own) snprintf(slot, W16_LABEL_MAX, "%s", keep);
}

static void drv_edit_show(void) {
    int row = uui_listedit_selected(&g_drives);
    char d = row >= 0 && row < g_ndrive_rows ? g_drive_rows[row] : 0;
    int fixed = !d || d == 'C' || d == 'Z';
    g_drv_editing = d;
    g_drv_type->selected = !fixed && w16_prefs_is_cd(&g_edit, d) ? g_drv_cd_at : !g_drv_cd_at;
    g_drv_type->disabled = fixed || drive_is_image(drive_slot(&g_edit, d));   // a disc image is a CD-ROM
    if (d) edit_label(d, 0, g_drv_derived);
    else g_drv_derived[0] = 0;
    uui_textbox_set_text(g_drv_label, fixed ? g_drv_derived : g_edit.label[d - 'D']);
    g_drv_label->placeholder = fixed ? 0 : g_drv_derived;
    g_drv_label->disabled = fixed;
}

// What the Label field says, into the drive it shows: upper-cased, what a FAT label may hold, eleven at most.
static void drv_label_take(void) {
    char d = g_drv_editing;
    if (!d || d == 'C' || d == 'Z') return;
    char out[W16_LABEL_MAX];
    int n = 0;
    for (const char *t = uui_textbox_text(g_drv_label); *t && n < W16_LABEL_MAX - 1; t++) {
        char u = (char)w16_label_char(*t);
        if (u) out[n++] = u;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    snprintf(g_edit.label[d - 'D'], W16_LABEL_MAX, "%s", out);
}

static int has_ci(const char *dir, const char *name, int *fonts) {
    struct ulist_entry *ents;
    int n = ulistdir(dir, &ents), found = 0;
    for (int i = 0; i < n; i++) {
        if (name && !strcasecmp(ents[i].name, name)) found = 1;
        size_t l = strlen(ents[i].name);
        if (fonts && l > 4 && !strcasecmp(ents[i].name + l - 4, ".fon")) (*fonts)++;
    }
    free(n >= 0 ? ents : 0);
    return found;
}

// A drive's Holds column, short; its card (drive_details) says the rest.
static void drive_holds(char d, char *out, size_t cap) {
    const char *root = d == 'Z' ? "/" : drive_slot(&g_edit, d);
    if (d == 'Z') { snprintf(out, cap, "all of SaunaOS"); return; }
    char point[64];
    if (d != 'C' && drive_is_image(root)) {
        if (!udrive_image_point(root, point, sizeof point)) { snprintf(out, cap, "a disc image, not mounted"); return; }
        root = point;
    }
    int n = count_programs(root);
    char sys[W16_PATH_MAX + 32];
    snprintf(sys, sizeof sys, "%s/WINDOWS/SYSTEM", root);
    int fonts = 0, dll = d == 'C' && has_ci(sys, "COMMDLG.DLL", &fonts);
    snprintf(out, cap, "%s%d program%s", dll || fonts ? "Windows files, " : "", n, n == 1 ? "" : "s");
}

// The card under the list for the selected drive: its folder, the programs
// in it by name, and for C: what of Windows 3.x's own files it holds.
// Built when the list changes or the selection moves, not as it paints.
static char *g_drive_card;
static int g_drive_card_row = -2;

static void card_add(char **t, size_t *n, size_t *cap, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void card_add(char **t, size_t *n, size_t *cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(0, 0, fmt, ap);
    va_end(ap);
    if (need < 0) return;
    if (*n + (size_t)need + 1 > *cap) {
        size_t c = (*n + (size_t)need + 1) * 2;
        char *g = realloc(*t, c);
        if (!g) return;
        *t = g;
        *cap = c;
    }
    va_start(ap, fmt);
    vsnprintf(*t + *n, *cap - *n, fmt, ap);
    va_end(ap);
    *n += (size_t)need;
}

static const char *drive_details(void *ctx, int row) {
    (void)ctx;
    if (row == g_drive_card_row && g_drive_card) return g_drive_card;
    free(g_drive_card);
    g_drive_card = 0;
    g_drive_card_row = row;
    if (row < 0 || row >= g_ndrive_rows) return 0;
    char d = g_drive_rows[row];
    const char *root = d == 'Z' ? "/" : drive_slot(&g_edit, d);
    size_t n = 0, cap = 0;
    char *t = 0, point[64];
    card_add(&t, &n, &cap, "Drive %c:\t%s\n", d, d == 'Z' ? "/ (all of SaunaOS)" : root);
    if (d != 'C' && d != 'Z' && drive_is_image(root)) {
        int at = udrive_image_point(root, point, sizeof point);
        card_add(&t, &n, &cap, "Disc image\tISO 9660, mounted %s%s\n", at ? "at " : "when a program uses it",
                 at ? point : "");
        if (at) root = point;
    }
    if (d != 'Z') {
        // The programs, by name, as many as there are.
        struct ulist_entry *ents;
        int k = ulistdir(root, &ents), np = 0;
        card_add(&t, &n, &cap, "Programs\t");
        for (int i = 0; i < k; i++)
            if (retro_is_program(ents[i].name)) card_add(&t, &n, &cap, "%s%s", np++ ? ", " : "", ents[i].name);
        if (!np) card_add(&t, &n, &cap, "none");
        card_add(&t, &n, &cap, "\n");
        free(k >= 0 ? ents : 0);
    }
    if (d == 'C') {
        char sys[W16_PATH_MAX + 32];
        snprintf(sys, sizeof sys, "%s/WINDOWS/SYSTEM", root);
        int fonts = 0, dll = has_ci(sys, "COMMDLG.DLL", &fonts);
        card_add(&t, &n, &cap, "WINDOWS folder\t%s\n", has_ci(root, "WINDOWS", 0)
                 ? "Found -- programs' INI files go here" : "Not yet -- made when a program first runs");
        card_add(&t, &n, &cap, "COMMDLG.DLL\t%s\n", dll ? "Found -- the Open dialog's own pictures"
                                                            : "Missing -- SaunaOS's own pictures stand in");
        if (fonts) card_add(&t, &n, &cap, "Fonts\t%d in WINDOWS\\SYSTEM\n", fonts);
        else card_add(&t, &n, &cap, "Fonts\tNone -- SaunaOS's stand-ins draw the text\n");
    }
    size_t hl = strlen(udir_home());
    int in_home = !strncmp(root, udir_home(), hl) && (root[hl] == '/' || root[hl] == 0);
    card_add(&t, &n, &cap, "Programs may\t%s", d == 'Z' ? "read everything, and write in your home folder"
                                         : in_home || d == 'C'
                                         ? "read and write here" : "only read here (it is outside your home folder)");
    g_drive_card = t;
    return t;
}

static void drive_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    if (row < 0 || row >= g_ndrive_rows) { out[0] = 0; return; }
    char d = g_drive_rows[row];
    char label[W16_LABEL_MAX];
    if (col == 0) snprintf(out, (size_t)cap, "%c:", d);
    else if (col == 1) snprintf(out, (size_t)cap, "%s", d == 'Z' ? "/" : drive_slot(&g_edit, d));
    else if (col == 2) snprintf(out, (size_t)cap, "%s", w16_prefs_is_cd(&g_edit, d) ? "CD-ROM" : "Folder");
    else if (col == 3) { edit_label(d, 1, label); snprintf(out, (size_t)cap, "%s", label); }
    else snprintf(out, (size_t)cap, "%s", g_drive_holds[row]);
}

static void opt_drives_changed(int select) {
    int at = -1;
    g_ndrive_rows = 0;
    for (char d = 'C'; d <= 'Z'; d++) {
        const char *slot = d == 'Z' ? "/" : drive_slot(&g_edit, d);
        if (!slot || (d != 'C' && !slot[0])) continue;
        if (d == select) at = g_ndrive_rows;
        drive_holds(d, g_drive_holds[g_ndrive_rows], sizeof g_drive_holds[0]);
        g_drive_rows[g_ndrive_rows++] = d;
    }
    uui_listedit_set_rows(&g_drives, g_ndrive_rows);
    if (at >= 0) uui_listedit_select(&g_drives, at);
    g_drive_card_row = -2;                       // the card is redone for what the list now says
    drv_edit_show();
    uui_prefs_redraw();
}

static int drive_enabled(void *ctx, int code, int row) {
    (void)ctx;
    char d = row >= 0 && row < g_ndrive_rows ? g_drive_rows[row] : 0;
    switch (code) {
    case ID_DRV_ADD:
        for (char k = 'D'; k < 'D' + W16_DRIVES; k++) if (!drive_slot(&g_edit, k)[0]) return 1;
        return 0;
    case ID_DRV_CHANGE: return d && d != 'Z';
    case ID_DRV_REMOVE: return d && d != 'C' && d != 'Z';
    default: return 0;
    }
}

// The Folders list: Options' copy of the launcher's.
static struct uui_listedit g_ofolders;
static int *g_ofold_count;                   // each folder's programs, counted when the list changes
static const struct uui_table_column FOLDER_COLS[] = {
    { "Name", 16, UUI_TALIGN_LEFT, 0, 0 }, { "Folder", 0, UUI_TALIGN_LEFT, 0, 0 }, { "Programs", 9, UUI_TALIGN_RIGHT, 0, 0 },
};

static void folder_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    if (row < 0 || row >= g_nofold) { out[0] = 0; return; }
    if (col == 0) snprintf(out, (size_t)cap, "%s", folder_label(&g_ofold[row]));
    else if (col == 1) snprintf(out, (size_t)cap, "%s", g_ofold[row].path);
    else snprintf(out, (size_t)cap, "%d", g_ofold_count ? g_ofold_count[row] : 0);
}

static void opt_folders_changed(int select) {
    int *c = realloc(g_ofold_count, sizeof *c * (size_t)(g_nofold ? g_nofold : 1));
    if (c) {
        g_ofold_count = c;
        for (int i = 0; i < g_nofold; i++) c[i] = count_programs(g_ofold[i].path);
    }
    uui_listedit_set_rows(&g_ofolders, g_nofold);
    if (select >= 0) uui_listedit_select(&g_ofolders, select);
    uui_prefs_redraw();
}

static int folder_enabled(void *ctx, int code, int row) {
    (void)ctx;
    int on = row >= 0 && row < g_nofold;
    switch (code) {
    case ID_FOL_ADD:  return 1;
    case ID_FOL_UP:   return on && row > 0;
    case ID_FOL_DOWN: return on && row < g_nofold - 1;
    default:          return on;
    }
}

static void opt_copy_folders(const struct w16_folder *from, int n) {
    w16_folders_free(g_ofold, g_nofold);
    g_ofold = 0;
    g_nofold = 0;
    for (int i = 0; i < n; i++) {
        int k = folders_add(&g_ofold, &g_nofold, from[i].path);
        if (k >= 0) set_owned(&g_ofold[k].name, from[i].name);
        if (k >= 0) set_owned(&g_ofold[k].cat, str(from[i].cat));
    }
}

static void opt_defaults(void) {
    const struct w16_folder DEF[] = { { "/usr/share/w16", "", "" }, { "/usr/share/w16/dos", "", "" },
                                      { (char *)w16_default_drive_c(), "", "" } };
    opt_copy_folders(DEF, 3);
    opt_folders_changed(-1);
    opt_drives_changed(-1);
    retro_sounds_mode(g_edit.sounds);
    uui_crtpick_set(&g_fxpick, g_edit.effect, &g_edit.crt);
}

static void opt_action(int code) {
    int row = uui_listedit_selected(&g_drives), fr = uui_listedit_selected(&g_ofolders);
    switch (code) {
    case ID_DRV_ADD: drive_kind_menu(0); break;
    case ID_DRV_CHANGE:
        if (row >= 0 && row < g_ndrive_rows && g_drive_rows[row] != 'C') drive_kind_menu(1);
        else if (row >= 0 && row < g_ndrive_rows)
            pick_folder(PICK_DRIVE_CHANGE, row, "Choose the drive's folder", drive_slot(&g_edit, g_drive_rows[row]));
        break;
    case ID_DRV_REMOVE:
        if (row >= 0 && row < g_ndrive_rows && g_drive_rows[row] != 'C' && g_drive_rows[row] != 'Z') {
            char d = g_drive_rows[row];
            drive_slot(&g_edit, d)[0] = 0;
            cd_set(&g_edit, d, 0);                 // the next drive at this letter starts as a folder
            g_edit.label[d - 'D'][0] = 0;
            opt_drives_changed(-1);
        }
        break;
    case ID_FOL_ADD:    pick_folder(PICK_OPT_ADD, -1, "Add a folder of programs", udir_home()); break;
    case ID_FOL_CHANGE: if (fr >= 0) pick_folder(PICK_OPT_CHANGE, fr, "Choose the folder", g_ofold[fr].path); break;
    case ID_FOL_RENAME: if (fr >= 0) rename_folder(1, fr); break;
    case ID_FOL_REMOVE: folders_remove(g_ofold, &g_nofold, fr); opt_folders_changed(fr < g_nofold ? fr : g_nofold - 1); break;
    case ID_FOL_UP:     opt_folders_changed(folders_move(g_ofold, g_nofold, fr, -1)); break;
    case ID_FOL_DOWN:   opt_folders_changed(folders_move(g_ofold, g_nofold, fr, +1)); break;
    default: break;
    }
}

static void opt_ok(void) {
    drv_label_take();
    static struct w16_prefs was;
    was = g_def;
    g_def = g_edit;
    uprefs_save(&w16_prefs_defaults, &g_def, &was);
    w16_folders_free(g_folders, g_nfolders);
    g_folders = 0;
    g_nfolders = 0;
    for (int i = 0; i < g_nofold; i++) {
        int k = folders_add(&g_folders, &g_nfolders, g_ofold[i].path);
        if (k >= 0) set_owned(&g_folders[k].name, g_ofold[i].name);
        if (k >= 0) set_owned(&g_folders[k].cat, str(g_ofold[i].cat));
    }
    folders_changed(-1);
    uapp_redraw(g_app);
}

static void edit_defaults(void *edit) { uprefs_defaults(&w16_prefs_defaults, edit); w16_prefs_fill(edit); }

// --- Options > Screen effect ---------------------------------------------------------


// A card's sample: a corner of a Windows 3.1 Minesweeper board -- raised
// cells, two opened, a blue 1 -- in 3.1's colours.
static void fx_sample(struct ugfx_surface *s, int x, int y, int w, int h,
                      const struct ucrt_look *look, struct ucrt *c, void *ctx) {
    (void)ctx;
    uint32_t grey = 0xC0C0C0, dark = 0x808080, white = 0xFFFFFF;
    ugfx_fill_rect(s, x, y, w, h, grey);
    // Cells big enough for the 1 in the UI font: three or four rows.
    int m = ucrt_margin(look, w, h), cs = (h - 2 * m) / 4;
    if (cs < ugfx_char_h() + 2) cs = ugfx_char_h() + 2;
    int cols = (w - 2 * m) / cs, rows = (h - 2 * m) / cs;
    int ox = x + (w - cols * cs) / 2, oy = y + (h - rows * cs) / 2;
    for (int r = 0; r < rows; r++)
        for (int k = 0; k < cols; k++) {
            int cx = ox + k * cs, cy = oy + r * cs, open = r == rows / 2 && (k == cols / 2 || k == cols / 2 + 1);
            if (open) {
                ugfx_fill_rect(s, cx, cy, cs, 1, dark);
                ugfx_fill_rect(s, cx, cy, 1, cs, dark);
                continue;
            }
            int b = cs >= 12 ? 2 : 1;
            ugfx_fill_rect(s, cx, cy, cs, b, white);
            ugfx_fill_rect(s, cx, cy, b, cs, white);
            ugfx_fill_rect(s, cx, cy + cs - b, cs, b, dark);
            ugfx_fill_rect(s, cx + cs - b, cy, b, cs, dark);
        }
    if (rows > 0 && cols > 1) {
        int tx = ox + (cols / 2) * cs, ty = oy + (rows / 2) * cs;
        int tw = ugfx_text_width("1");
        ugfx_draw_string_clipped(s, tx + (cs - tw) / 2, ty + (cs - ugfx_char_h()) / 2, cs, "1", 0x0000FF, UGFX_TRANSPARENT);
    }
    c->period = 3;
    c->bezel = 0;
}

static void opt_close(void) { uui_crtpick_free(&g_fxpick); }

// The Sound page's table follows the Sounds choice as it changes, and its
// Play cells play here.
static void opt_widget(int id, int reason) {
    (void)reason;
    if (uui_crtpick_changed(&g_fxpick, id)) {
        g_edit.effect = g_fxpick.on;
        g_edit.crt = g_fxpick.look;
    }
    retro_sounds_mode(uui_prefs_current(offsetof(struct w16_prefs, sounds), g_edit.sounds));
    if (id == ID_SOUNDS) retro_sounds_play(uui_table_take_action(&g_retro_sounds, 0));
    // The Drives list's selection moved; the selected drive's Type or Label changed.
    if (id == ID_DRV_TABLE && uui_listedit_selected(&g_drives) >= 0 &&
        g_drive_rows[uui_listedit_selected(&g_drives)] != g_drv_editing) {
        drv_label_take();
        drv_edit_show();
    }
    if (id == ID_DRV_TYPE && g_drv_editing) {
        cd_set(&g_edit, g_drv_editing, g_drv_type->selected == g_drv_cd_at);
        ulogf("retrolauncher options: drive %c is %s\n", g_drv_editing, TYPE_NAMES[g_drv_type->selected == g_drv_cd_at]);
    }
    if (id == ID_DRV_LABEL) drv_label_take();
    uui_prefs_redraw();
}

// Is there a WINHELP.EXE on drive C:? Looked for as Windows looked: in WINDOWS, then the root -- the
// names matched without case, as a 3.11 set copied off a case-sensitive disk has them either way.
static int winhelp_on_c(const char *drive_c) {
    static const char *const DIRS[] = { "/WINDOWS", "" };
    for (unsigned i = 0; i < sizeof DIRS / sizeof DIRS[0]; i++) {
        char dir[W16_PATH_MAX + 16];
        snprintf(dir, sizeof dir, "%s%s", drive_c, DIRS[i]);
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL)
            if (!strcasecmp(e->d_name, "winhelp.exe")) { closedir(d); return 1; }
        closedir(d);
    }
    return 0;
}

static struct uui_label *g_help_note;        // retrolauncher.ui's, its text the program's
static char g_help_note_text[200];

static void help_note_set(void) {
    snprintf(g_help_note_text, sizeof g_help_note_text, "%s",
             winhelp_on_c(g_def.drive_c)
                 ? "WINHELP.EXE is on drive C:. Chosen, it runs under w16 in place of the Help Viewer."
                 : "WINHELP.EXE is not on drive C: (WINDOWS or the root). The Help Viewer opens a program's Help either way.");
    uui_label_set_text(g_help_note, g_help_note_text);
}

// THE MENUS ARE retrolauncher.ui's (#bar, #run, #category), each command=
// word one of these; Category and Move to are filled here, one row per
// category (cat_menu_follow()).
static const struct uui_builder_name NAMES[] = {
    { "fontcard", ID_OPT_FONTCARD }, { "sound-table", ID_SOUNDS }, { "drive-type", ID_DRV_TYPE },
    { "drive-label", ID_DRV_LABEL },
    { "run", CMD_RUN },               { "run_trace", CMD_RUN_TRACE },     { "run_skip", CMD_RUN_SKIP },
    { "calls", CMD_CALLS },           { "prompt", CMD_PROMPT },           { "prog_rename", CMD_PROG_RENAME },
    { "refresh", CMD_REFRESH },       { "view_icons", CMD_VIEW_ICONS },   { "view_details", CMD_VIEW_DETAILS },
    { "sort_name", CMD_SORT0 + COL_NAME },       { "sort_file", CMD_SORT0 + COL_FILE },
    { "sort_calls", CMD_SORT0 + COL_CALLS },     { "sort_missing", CMD_SORT0 + COL_MISSING },
    { "sort_standins", CMD_SORT0 + COL_STANDINS }, { "sort_last", CMD_SORT0 + COL_LAST },
    { "sort_status", CMD_SORT0 + COL_STATUS },   { "sort_folder", CMD_SORT0 + COL_FOLDER },
    { "sort_description", CMD_SORT0 + COL_DESC },
    { "sort_asc", CMD_SORT_ASC },     { "sort_desc", CMD_SORT_DESC },     { "make_main", CMD_MAKE_MAIN },
    { "pic_keep", CMD_PIC_KEEP },     { "pic_auto", CMD_PIC_AUTO },
    { "info_get", CMD_INFO_GET },     { "info_remove", CMD_INFO_REMOVE }, { "info_find", CMD_INFO_FIND },
    { "one_entry", CMD_ONE_ENTRY },     { "favourite", CMD_FAV },
    { "add", CMD_ADD },               { "change", CMD_CHANGE },           { "rename", CMD_RENAME },
    { "category", CMD_CATMENU },      { "up", CMD_UP },                   { "down", CMD_DOWN },
    { "remove", CMD_REMOVE },         { "subcat", CMD_SUBCAT },           { "move_to", CMD_MOVEMENU },
    { "install", CMD_INSTALL },
};
// The builder's rows, which live as long as the app. WRITTEN: Category and
// Move to get their submenus (cat_menu_follow()).
static const struct uui_menu_item *g_bar_rows, *g_run_rows;
static struct uui_menu_item *g_cat_ctx;
static int g_bar_n, g_run_n, g_cat_ctx_n;
// A folder's right-click menu: the Folder menu's rows from Change folder...
// to Remove from the list (folder_menu_rows()).
static struct uui_menu_item *g_folder_ctx;
static int g_folder_ctx_n;

static void folder_menu_rows(void) {
    for (int i = 0; i < g_bar_n; i++) {
        struct uui_menu_item *sub = (struct uui_menu_item *)g_bar_rows[i].sub;
        int first = -1, last = -1;
        for (int k = 0; sub && k < g_bar_rows[i].sub_count; k++) {
            if (sub[k].code == CMD_CHANGE && first < 0) first = k;
            if (sub[k].code == CMD_REMOVE) last = k;
        }
        if (first >= 0 && last >= first) {
            g_folder_ctx = sub + first;
            g_folder_ctx_n = last - first + 1;
            return;
        }
    }
}

// Every Category and Move to row, in the bar and the category's menu.
static void patch_cats(struct uui_menu_item *rows, int n) {
    for (int i = 0; i < n; i++) {
        struct uui_menu_item *mi = &rows[i];
        const struct rcat_menu *r = mi->code == CMD_CATMENU ? &g_cat_menu : mi->code == CMD_MOVEMENU ? &g_move_menu : 0;
        if (r) {
            mi->sub = r->items;
            mi->sub_count = r->items ? r->count : 0;
        } else if (mi->sub) {
            patch_cats((struct uui_menu_item *)mi->sub, mi->sub_count);
        }
    }
}

static void cat_menu_follow(void) {
    build_cat_menu();
    patch_cats((struct uui_menu_item *)g_bar_rows, g_bar_n);
    patch_cats(g_cat_ctx, g_cat_ctx_n);
    patch_cats((struct uui_menu_item *)g_run_rows, g_run_n);
}
// retrolauncher.ui's `options #options`, its rows bound to w16prefs.c's
// table; the font card, the sound table, the two lists and the Screen
// effect page are the program's. Read at start, so a mistake in it is
// the error window then.
static struct uui_builder *g_ui;

static void give(const char *name, const struct uui_widget_ops *ops, void *widget) {
    struct uui_item *it = uui_builder_item(g_ui, "options", name);
    if (it) {
        it->ops = ops;
        it->widget = widget;
    }
}

static int options_load(void) {
    static const struct uui_builder_prefs TABLES[] = { { &w16_prefs_defaults, 0 } };
    g_ui = uui_builder_load("retrolauncher", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    g_drv_type = uui_builder_widget(g_ui, "options", "drive-type", "segmented");
    g_drv_cd_at = uui_builder_choice(g_ui, "options", "drive-type", "cd");
    uui_builder_choice(g_ui, "options", "drive-type", "folder");
    g_drv_label = uui_builder_widget(g_ui, "options", "drive-label", "textbox");
    g_help_note = uui_builder_widget(g_ui, "options", "help-note", "label");
    give("fontcard", &retro_fontcard_ops, &g_retro_fontcard);
    give("sound-table", &uui_table_ops, &g_retro_sounds);
    give("drives", &uui_listedit_ops, &g_drives);
    give("folder-list", &uui_listedit_ops, &g_ofolders);
    uui_builder_options(g_ui, "options", TABLES, 1);
    g_bar_rows = uui_builder_menu(g_ui, "bar", &g_bar_n);
    g_run_rows = uui_builder_menu(g_ui, "run", &g_run_n);
    g_cat_ctx = (struct uui_menu_item *)uui_builder_menu(g_ui, "category", &g_cat_ctx_n);
    folder_menu_rows();
    return !uui_builder_error(g_ui);
}

static void effect_rows(const char *name, int page) {
    (void)name;   // the file's one `rows`
    uui_crtpick_rows(&g_fxpick, page, ID_OPT_FX);
}

static void open_options(void) {
    g_edit = g_def;
    struct uui_prefs_desc d = {
        .on_close = opt_close, .log_prefix = "retrolauncher options", .on_defaults = opt_defaults,
        .on_ok = opt_ok, .on_action = opt_action, .on_widget = opt_widget, .edit = &g_edit,
        .edit_defaults = edit_defaults,
    };
    retro_fontcard_load(&g_retro_fontcard);
    retro_sounds_load(g_edit.sounds);
    uui_listedit_select(&g_drives, -1);
    opt_drives_changed('C');
    opt_copy_folders(g_folders, g_nfolders);
    uui_listedit_select(&g_ofolders, -1);
    opt_folders_changed(-1);
    help_note_set();
    uui_crtpick_init(&g_fxpick, g_edit.effect, &g_edit.crt, fx_sample, 0);
    if (!uui_builder_options_open(g_ui, "options", &d, g_app, NULL, effect_rows))
        ulog("retrolauncher: could not open Options\n");
}

// --- dragging in the sidebar: folders and categories (the maintainer's picks, 2026-12-10; nested 2026-12-11) --
//
// A folder's or a category's row is dragged into a gap -- the gap saying where it goes and in which category --
// or ONTO a category's row (open or closed): in it, at its end. A game's row is its folder's. A category takes
// everything below it along, its folders as one block, and never goes into itself or below itself. The list's
// order is the folders' order in win16.conf. A row's id says what it is; -1 is both All programs and "no row" at
// an end of a gap, told apart by which side of the gap it is.
//
// WHICH CATEGORY A GAP IS IN: under a row deeper than the one below the gap -- the last row of an open category,
// however nested -- it is the end of that row's category (the innermost open one); otherwise it is just before
// the lower row, in that row's category.
enum { ROW_NONE, ROW_FOLDER, ROW_CAT, ROW_DRIVE, ROW_PROG };

static int row_kind(int id) {
    if (id >= 0 && id < g_nfolders) return ROW_FOLDER;
    if (is_cat_id(id)) return ROW_CAT;
    return is_drive_id(id) ? ROW_DRIVE : prog_of_id(id) ? ROW_PROG : ROW_NONE;
}

static int side_can_drag(void *ctx, int id) {
    (void)ctx;
    if (g_apart && id == sys_row()) return 0;    // System tools is what it is by its category's name and place
    return row_kind(id) == ROW_FOLDER || row_kind(id) == ROW_CAT;
}

// The category a folder's or a category's row is in (-1 the top), and the row's depth.
static int row_parent(int id) {
    if (row_kind(id) == ROW_CAT) return rcat_parent(id - CAT_ID0);
    const char *c = folder_cat(id);
    return row_kind(id) == ROW_FOLDER && c[0] ? rcat_find(c, strlen(c)) : -1;
}

static int row_depth(int id) {
    for (int i = 0; i < g_side.count; i++)
        if (g_rows[i].id == id) return g_rows[i].depth;
    return 0;
}

// The list position after category `c`'s folders -- the folder to go before, -1 the end. An empty category's
// is the one it is in's; the top's is the end. A gap (`shown` 1) counts only the folders the sidebar lists: one
// the system filter hides is no landmark for where a drop shows.
static int cat_end_of(int c, int shown) {
    for (; c >= 0; c = rcat_parent(c))
        for (int j = g_nfolders - 1; j >= 0; j--)
            if ((!shown || folder_shown(j)) && rcat_under(folder_cat(j), rcat_path(c))) return j + 1 < g_nfolders ? j + 1 : -1;
    return -1;
}
static int cat_end(int c) { return cat_end_of(c, 0); }

// The list position just after row `id` (a folder, or a category's block)...
static int after_row(int id) {
    if (row_kind(id) == ROW_FOLDER) return id + 1 < g_nfolders ? id + 1 : -1;
    if (row_kind(id) == ROW_CAT) return cat_end_of(id - CAT_ID0, 1);
    return id == -1 && g_nfolders ? 0 : -1;
}

// ...and just before it: -2 when no folder is there to go before (an empty category, a drive).
static int before_row(int id) {
    if (row_kind(id) == ROW_FOLDER) return id;
    for (int j = 0; row_kind(id) == ROW_CAT && j < g_nfolders; j++)
        if (folder_shown(j) && rcat_under(folder_cat(j), cat_of_id(id))) return j;
    return -2;
}

// Is row `id` a game in no category: one of the rows the sidebar lists before every heading?
static int is_top_game(int id) { return row_kind(id) == ROW_FOLDER && !folder_cat(id)[0] && folder_game(id); }

// Where a gap puts what is dropped: before folder *at (-1: the list's end), in category *into (-1 none).
// 0 when the gap is no place for `from`.
static int gap_place(int from, int after, int before, int *at, int *into) {
    // Among a folder's own programs, or between the drives, is no place; under its last one is after the folder.
    if (row_kind(before) == ROW_PROG || row_kind(after) == ROW_DRIVE || before == FAV_ID) return 0;
    if (row_kind(after) == ROW_PROG) after = prog_of_id(after)->folder;
    if (is_drive_id(after)) return 0;
    if (after == -1 && before == -1) return 0;           // nothing but All
    // What is among the system tools is so by what it is: only their category's own rows take a drop between them.
    if (g_apart && (after == sys_row() || (row_kind(before) == ROW_FOLDER && is_system(before) && !folder_cat(before)[0]) ||
                    (row_kind(after) == ROW_FOLDER && is_system(after) && !folder_cat(after)[0])))
        return 0;
    int ka = row_kind(after), kb = row_kind(before);
    int da = ka == ROW_FOLDER || ka == ROW_CAT ? row_depth(after) : 0;
    int db = kb == ROW_FOLDER || kb == ROW_CAT ? row_depth(before) : 0;
    if (before == -1 && after != -1 && da == 0 && ka == ROW_NONE) return 0;
    if (da > db) {                                       // under an open category's last row: at its end
        *into = row_parent(after);
        *at = after_row(after);
    } else {                                             // before the lower row, in its category
        *into = kb == ROW_FOLDER || kb == ROW_CAT ? row_parent(before) : -1;
        *at = before_row(before);
        if (*at == -2) *at = after_row(after);
    }
    // At the top the games come before the headings whatever the folders' order: a drop that would show
    // somewhere else than its gap is refused.
    if (*into < 0) {
        int game = row_kind(from) == ROW_FOLDER && folder_game(from);
        if (game ? !(after == -1 || is_top_game(after) || is_top_game(before)) : is_top_game(before)) return 0;
    }
    // A category never goes into itself or below itself, nor onto another of its name.
    if (row_kind(from) != ROW_CAT) return 1;
    const char *c = cat_of_id(from);
    return (*into < 0 || !rcat_under(rcat_path(*into), c)) && !cat_clash(c, *into);
}

static int side_can_insert(void *ctx, int from, int after, int before) {
    (void)ctx;
    int at, into;
    return side_can_drag(0, from) && gap_place(from, after, before, &at, &into);
}

// A folder or a category onto a category's row: in it -- a category not into itself or anything below it.
static int side_can_drop_on(void *ctx, int from, int onto) {
    (void)ctx;
    if (row_kind(onto) != ROW_CAT) return 0;
    if (row_kind(from) == ROW_FOLDER) return 1;
    const char *c = cat_of_id(from);
    return row_kind(from) == ROW_CAT && !rcat_under(cat_of_id(onto), c) && !cat_clash(c, onto - CAT_ID0);
}

static int in_list(const int *mv, int n, int i) {
    for (int j = 0; j < n; j++)
        if (mv[j] == i) return 1;
    return 0;
}

// Folders `mv` (n of them, in order) moved to just before folder `at` (-1 the end), each put in `cat`
// unless it is NULL; where the first went, or -1.
static int folders_place(const int *mv, int n, int at, const char *cat) {
    struct w16_folder *f = malloc(sizeof *f * (size_t)(g_nfolders ? g_nfolders : 1));
    char *c = cat ? strdup(cat) : 0;                     // `cat` may be one of the moved folders' own
    if (!f || (cat && !c)) { free(f); free(c); return -1; }
    while (at >= 0 && in_list(mv, n, at)) at = at + 1 < g_nfolders ? at + 1 : -1;   // before itself: after the block
    int k = 0, first = -1;
    for (int i = 0; i <= g_nfolders; i++) {
        if (i == (at < 0 ? g_nfolders : at))
            for (int j = 0; j < n; j++) {
                if (first < 0) first = k;
                f[k] = g_folders[mv[j]];
                if (c) set_owned(&f[k].cat, c);
                k++;
            }
        if (i < g_nfolders && !in_list(mv, n, i)) f[k++] = g_folders[i];
    }
    memcpy(g_folders, f, sizeof *f * (size_t)g_nfolders);
    free(f);
    free(c);
    return first;
}

// Category `from_path` and everything below it put in category `into` (-1 the top) -- its folders as one block
// before folder `at` (-1 the end). Drag and Move to; nothing when `into` is it or below it. What the window
// shows stays: arranging the list opens nothing.
static void cat_place(const char *from_path, int into, int at) {
    const char *in = into >= 0 ? rcat_path(into) : "";
    char *from = strdup(from_path), *to = from ? cat_join(in, strlen(in), rcat_leaf(from)) : 0;
    char *listed_cat = is_cat_id(g_list_id) ? strdup(cat_of_id(g_list_id)) : 0;
    int *mv = malloc(sizeof *mv * (size_t)(g_nfolders ? g_nfolders : 1)), n = 0;
    if (from && to && mv && !rcat_under(in, from)) {
        for (int j = 0; j < g_nfolders; j++)
            if (rcat_under(folder_cat(j), from)) mv[n++] = j;
        if (n) folders_place(mv, n, at, 0);
        if (strcmp(from, to)) rcat_move(g_folders, g_nfolders, from, to);
        ulogf("retrolauncher: moved category %s to %s\n", from, to);
        folders_changed(-1);
        // The category listed was this one: under its new path it still is.
        if (listed_cat && !strcmp(listed_cat, from) && !g_page) {
            int c = rcat_find(to, strlen(to));
            if (c >= 0) g_list_id = CAT_ID0 + c;
            build_sidebar();
            build_view();
            fill_page();
        }
    }
    free(listed_cat);
    free(mv);
    free(from);
    free(to);
}

// A row dropped in the sidebar: in a gap, or onto a category.
static void side_dropped(void) {
    int from, after, before, at, into;
    if (uui_tree_drop_insert(&g_side, &from, &after, &before)) {
        if (!side_can_drag(0, from) || !gap_place(from, after, before, &at, &into)) return;
    } else {
        int onto = uui_tree_drop_id(&g_side);
        from = uui_tree_drop_from(&g_side);
        if (!side_can_drop_on(0, from, onto)) return;
        into = onto - CAT_ID0;
        at = cat_end(into);                              // at its end
    }
    if (row_kind(from) == ROW_CAT) {
        cat_place(cat_of_id(from), into, at);
        return;
    }
    char *cat = strdup(into >= 0 ? rcat_path(into) : "");
    int to = cat ? folders_place(&from, 1, at, cat) : -1;
    if (to >= 0) {
        ulogf("retrolauncher: dropped folder %s in %s\n", folder_label(&g_folders[to]), cat[0] ? cat : "none");
        folders_changed(-1);
    }
    free(cat);
}

// The Folder menu's commands on the folder (or category) they are for -- target_folder().
static void folder_command(int cmd) {
    int f = target_folder(), folder = f >= 0 && f < g_nfolders;   // All, a drive or a category is none
    int cat = is_cat_id(f);
    switch (cmd) {
    case CMD_CHANGE: if (folder) pick_folder(PICK_CHANGE, f, "Choose the folder", g_folders[f].path); break;
    case CMD_RENAME:
        if (folder) rename_folder(0, f);
        else if (cat) ask_name(ASK_CAT_RENAME, -1, cat_of_id(f));
        break;
    case CMD_SUBCAT: if (cat) ask_name(ASK_CAT_SUB, -1, cat_of_id(f)); break;
    case CMD_UP: case CMD_DOWN: {
        int j = sibling(f, cmd == CMD_UP ? -1 : 1);
        if (j < 0) break;
        folders_move(g_folders, g_nfolders, f, j - f);
        folders_changed(-1);
        break;
    }
    case CMD_CAT_NEW: if (folder) ask_name(ASK_CAT_NEW, f, 0); break;
    case CMD_REMOVE:
        if (!folder) break;
        folders_remove(g_folders, &g_nfolders, f);
        folders_changed(-1);
        break;
    case CMD_MOVE_TOP:                           // where it is already: nothing moves
        if (cat && rcat_parent(f - CAT_ID0) >= 0 && !cat_clash(cat_of_id(f), -1)) cat_place(cat_of_id(f), -1, -1);
        break;
    default:
        if (folder && (cmd == CMD_CAT_NONE || (cmd >= CMD_CAT0 && cmd < CMD_CAT0 + rcat_count()))) {
            set_owned(&g_folders[f].cat, cmd == CMD_CAT_NONE ? "" : rcat_path(cmd - CMD_CAT0));
            folders_changed(-1);
            if (open_to(f)) build_sidebar();     // where it went is seen
        } else if (cat && cmd >= CMD_MOVE0 && cmd < CMD_MOVE0 + rcat_count()) {   // Move to: at the category's end
            int to = cmd - CMD_MOVE0;
            if (rcat_parent(f - CAT_ID0) != to && !cat_clash(cat_of_id(f), to))
                cat_place(cat_of_id(f), to, cat_end(to));
        }
        break;
    }
}

// "Make this the main program", and the ticked "One entry for this folder": kept, and the list again. The page
// shown stays, whichever program's it is.
static unsigned item_flags(int code);
static void entries_again(int f, const char *what) {
    relist();
    build_view();
    fill_page();
    ulogf("retrolauncher: %s %s\n", what, folder_label(&g_folders[f]));
}

static void entry_command(const struct prog *p, int cmd) {
    if (item_flags(cmd) & UUI_MI_DISABLED) return;
    int f = p->folder;
    const char *dir = g_folders[f].path;
    struct prog *game = folder_game(f);
    undo_drop();
    if (cmd == CMD_MAKE_MAIN) {
        main_set(dir, file_name(p->path));
        entries_again(f, "one entry for");
        return;
    }
    char *said = main_said(dir);
    if (game) {                                  // apart: the game it was is kept, for the way back
        char *apart = 0;
        if (asprintf(&apart, "*%s", file_name(game->path)) < 0) apart = 0;
        set_str(&g_undo_name, prog_title(game));
        g_undo_dir = strdup(dir);
        g_undo_said = said;
        main_set(dir, apart ? apart : "*");
        free(apart);
        set_closed(f, 0);
        uui_scrollview_set_offset(&g_scroll, 0);  // the bar with Undo is at the top
        entries_again(f, "separate programs in");
        return;
    }
    // One again: the game it was; else what the rule says; else this program, for a folder never one before.
    main_set(dir, said && said[0] == '*' && said[1] ? said + 1 : 0);
    free(said);
    find_entries();
    if (!folder_game(f)) main_set(dir, file_name(p->path));
    entries_again(f, "one entry for");
}

// The page's Undo after a split: what was said of the folder before it, exactly.
static void undo_split(void) {
    for (int f = 0; g_undo_dir && f < g_nfolders; f++)
        if (!strcmp(g_folders[f].path, g_undo_dir)) {
            main_set(g_undo_dir, g_undo_said);
            undo_drop();
            entries_again(f, "one entry for");
        }
}

// --- a game added (addgame.c asks about it) -------------------------------------------------------------------

static struct uui_dialog g_tell;             // what could not be added, and why
static char **g_add_cats;                    // the window's categories: none, then each, "Games / Shooters"
static char **g_add_paths;                   // ...and what each is in the folder list
static int g_nadd_cats;

// The drive `path` is in already, or -1.
static int drive_of(const char *path) {
    for (int i = 0; i < W16_DRIVES; i++) if (!strcmp(g_def.drive[i], path)) return i;
    return -1;
}

static const char *game_added(const struct radd_result *r) {
    if (r->kind == RADD_IMAGE) {                 // a CD drive every program has, on the first free letter
        static struct w16_prefs was;
        was = g_def;
        char d = 'D';
        while (d < 'D' + W16_DRIVES && drive_slot(&g_def, d)[0]) d++;
        if (d == 'D' + W16_DRIVES) return "Every drive letter is taken: Options > Drives has them.";
        // Its label stays the disc's own: a game knows its CD by it.
        snprintf(drive_slot(&g_def, d), W16_PATH_MAX, "%s", r->path);
        cd_set(&g_def, d, 1);
        uprefs_save(&w16_prefs_defaults, &g_def, &was);
        folders_changed(-1);
        choose(DRIVE_ID0 + d - 'D');
    } else {
        int had = g_nfolders, f = folders_add(&g_folders, &g_nfolders, r->path);
        if (f < 0) return "There is no memory for it.";
        if (f == had) {                          // one listed already keeps what was said of it
            set_owned(&g_folders[f].name, r->name);
            if (r->cat >= 0 && r->cat < g_nadd_cats) set_owned(&g_folders[f].cat, g_add_paths[r->cat]);
            main_set(g_folders[f].path, r->main);
        }
        folders_changed(f);
        struct prog *p = folder_game(f);
        if (p) show_page(p);
        if (p && r->run) run(p->path);
    }
    build_view();
    fill_page();
    uapp_redraw(g_app);
    return 0;
}

static void add_cat(const char *path) {
    char **n = realloc(g_add_cats, sizeof *n * (size_t)(g_nadd_cats + 1));
    if (n) g_add_cats = n;
    char **q = n ? realloc(g_add_paths, sizeof *q * (size_t)(g_nadd_cats + 1)) : 0;
    if (!q) return;
    g_add_paths = q;
    struct k_text t;
    uappend_grow(&t);
    for (const char *c = path; *c; c++) k_append(&t, *c == '/' ? " / " : "%c", *c);
    q[g_nadd_cats] = strdup(path);
    n[g_nadd_cats] = path[0] ? uappend_take(&t) : strdup("No category");
    if (path[0] == 0) free(uappend_take(&t));
    if (q[g_nadd_cats] && n[g_nadd_cats]) g_nadd_cats++;
}

// Offered: the category shown, else Games -- which is offered before there is one. Not the system's.
static void ask_game(const char *path) {
    if (radd_is_open()) return;
    // There already: shown, as it is.
    int at_drive = drive_of(path), at_folder = -1;
    for (int i = 0; i < g_nfolders; i++) if (!strcmp(g_folders[i].path, path)) at_folder = i;
    if (at_drive >= 0 || at_folder >= 0) {
        ulogf("retrolauncher: %s is there already\n", file_name(path));
        choose(at_drive >= 0 ? DRIVE_ID0 + at_drive : at_folder);
        build_view();
        fill_page();
        uapp_redraw(g_app);
        return;
    }
    for (int i = 0; i < g_nadd_cats; i++) { free(g_add_cats[i]); free(g_add_paths[i]); }
    g_nadd_cats = 0;
    const struct prog *p = page_prog();
    char *want = strdup(p ? folder_cat(p->folder) : cat_of_id(g_list_id));
    int at = 0;
    add_cat("");
    if (games_cat() < 0) add_cat("Games");
    for (int c = 0; c < rcat_count(); c++) if (!rcat_under(rcat_path(c), SYS_CAT)) add_cat(rcat_path(c));
    for (int i = 1; i < g_nadd_cats; i++) if (!strcmp(g_add_paths[i], "Games")) at = i;
    for (int i = 1; want && i < g_nadd_cats; i++) if (!strcmp(g_add_paths[i], want)) at = i;
    free(want);
    const char *why = radd_open(g_app, path, (const char *const *)g_add_cats, g_nadd_cats, at, name_check, game_added);
    if (!why) return;
    static const char *row;
    static const struct uui_dialog_button OK[] = { { "OK", 1, UUI_DLG_PLAIN } };
    row = why;
    ulogf("retrolauncher: not added %s: %s\n", file_name(path), why);
    uui_dialog_open(&g_tell, "It was not added", &row, 1, OK, 1, 0, 1);
    uapp_redraw(g_app);
}

// The game information changed, or a program is another game now: its pictures and what the page says.
static void info_changed(void) {
    raskgame_follow();
    pics_changed();
    fill_page();
}
static void game_said(const char *exe, int id) {
    rinfo_choose(exe, id);
    info_changed();
    uapp_redraw(g_app);
}

// The game information's own commands: 1 when `cmd` is one.
// The program a command from a menu is for: the game whose folder was right-clicked, else the page's or the list's.
static struct prog *command_prog(void) {
    struct prog *g = g_ctx_folder >= 0 && g_ctx_folder < g_nfolders ? folder_game(g_ctx_folder) : 0;
    return g ? g : cur();
}

// The star of `p`'s entry on or off. THE CELL IT WAS PRESSED ON STAYS WHERE IT IS: Home's shelf comes, goes or grows
// over the list, and the list would jump under the pointer.
static void fav_toggle(const struct prog *p) {
    int e = p->entry, on = !g_prog[e].fav, at = g_grid.selected, x, y0, y1, w, h;
    int held = !g_page && !g_details && at >= 0 && at < g_ncells && g_cells[at] == e && uui_grid_cell_rect(&g_grid, at, &x, &y0, &w, &h);
    int kind = held ? cell_kind(at) : SHELF_LIST, lit = g_grid.hot >= 0;
    for (int i = 0; !on && i < g_nprog; i++) {
        int f = g_prog[i].entry == e ? fav_at(g_prog[i].path) : -1;
        if (f >= 0) rconf_list_drop(&g_favs, f);
    }
    if (on) rconf_list_add(&g_favs, g_prog[e].path);
    rconf_list_save("favourites", &g_favs);
    ulogf("retrolauncher: favourite %s %s\n", on ? "on" : "off", file_name(g_prog[e].path));
    relist();
    build_view();
    at = held ? cell_of(e, kind) : -1;
    if (at < 0 || cell_kind(at) != kind) return;
    uui_grid_cell_rect(&g_grid, at, &x, &y1, &w, &h);
    g_grid.scroll += y1 - y0;
    uui_grid_ops.set_geometry(&g_grid, g_grid.x, g_grid.y, g_grid.w, g_grid.h);   // ...as far as there is content
    if (lit) g_grid.hot = uui_grid_cell_at(&g_grid, g_mx, g_my);
}

static int info_command(struct uapp *a, struct prog *p, int cmd) {
    if (cmd == CMD_INFO_GET) {                   // the card is Home's
        if (g_page || g_list_id != HOME_ID) { choose(HOME_ID); build_view(); }
        uui_textbox_set_text(&g_search, "");
        query_changed();
        rinfo_offer();
    } else if (cmd == CMD_INFO_REMOVE) {
        rinfo_remove();
        info_changed();
    } else if (cmd == CMD_INFO_FIND) {
        if (p && rinfo_gen()) raskgame_open(a, p->path, prog_title(p), p->dos, info_of(p), game_said);
    } else {
        return 0;
    }
    return 1;
}

// What is done to one program: the page's, or the list's choice. 0: not one of these.
static int prog_command(struct prog *p, int cmd) {
    switch (cmd) {
    case CMD_MAKE_MAIN: case CMD_ONE_ENTRY: if (p) entry_command(p, cmd); break;
    case CMD_FAV: if (command_prog()) fav_toggle(command_prog()); break;
    case CMD_PIC_KEEP: case CMD_PIC_AUTO:
        if (!p || (item_flags(cmd) & UUI_MI_DISABLED)) break;
        ulogf("retrolauncher: picture %s %s%s\n", cmd == CMD_PIC_AUTO ? "automatic" : "kept", file_name(p->path),
              (cmd == CMD_PIC_AUTO ? rpic_automatic(p->path) : rpic_own(p->path)) < 0 ? ": it could not be" : "");
        pics_changed();
        break;
    case CMD_RUN:     if (runnable(p)) run(p->path); break;
    case CMD_RUN_TRACE: if (p && p->ok && !p->nneeds) run_as(p->path, RETRO_RUN_TRACE); break;
    case CMD_RUN_SKIP:  if (p && p->ok && !p->nneeds) run_as(p->path, RETRO_RUN_SKIP); break;
    case CMD_PROMPT:  if (p && p->dos) open_prompt(p); break;
    case CMD_CALLS:   if (p && p->ok) show_calls(p->path); break;
    // A game that is its whole folder is named by it, as its category menu's Rename... does.
    case CMD_PROG_RENAME:
        if (p && p->solo) rename_folder(0, p->folder);
        else if (p) ask_name(ASK_PROG, -1, p->path);
        break;
    default: return 0;
    }
    return 1;
}

static void command(struct uapp *a, int cmd) {
    struct prog *p = cur();
    if (!info_command(a, p, cmd) && !prog_command(p, cmd)) switch (cmd) {
    case CMD_VIEW_ICONS: case CMD_VIEW_DETAILS: set_details(cmd == CMD_VIEW_DETAILS); break;
    case CMD_SORT_ASC: case CMD_SORT_DESC: g_sort_desc = cmd == CMD_SORT_DESC; build_view(); save_state(); log_list("sort"); break;
    case CMD_GAME_FOLDER: pick_folder(PICK_GAME, -1, "Choose the game's folder", udir_home()); break;
    case CMD_GAME_FILE:   pick_game_file(); break;
    case CMD_ADD:    pick_folder(PICK_ADD, -1, "Add a folder of programs", udir_home()); break;
    case CMD_REFRESH: {
        char *keep = p ? strdup(p->path) : 0;
        find_programs();
        relist();                                // a CD-ROM drive's row comes and goes with its folder
        build_view_keep(keep);
        free(keep);
        break;
    }
    case UUI_CMD_OPTIONS: open_options(); break;
    case CMD_INSTALL: uapp_spawn(a, WININSTALL_BIN, 0); break;
    default:
        if (cmd >= CMD_SORT0 && cmd < CMD_SORT0 + COL_COUNT) { g_sort = cmd - CMD_SORT0; build_view(); save_state(); log_list("sort"); }
        if (cmd >= CMD_OTHER0 && cmd < CMD_OTHER0 + g_nprog) { show_page(&g_prog[cmd - CMD_OTHER0]); select_current(); }
        else folder_command(cmd);
        break;
    }
    g_ctx_folder = -1;
    fill_page();
}

// --- drawing --------------------------------------------------------------------------

static int tile_pad(void) { return ugfx_px(10); }
static int g_tile_h;                          // 4:3 of the cell's width: layout()'s
static int tile_h(void) { return g_tile_h; }

// ON THE PICTURE UNDER THE POINTER, three round buttons: the star, its settings, and Run. The grid knows cells, not what is in
// them, so where the pointer is comes from on_motion(), and a press counts where it began and ended on the same one.
enum { QUICK_NONE, QUICK_STAR, QUICK_GEAR, QUICK_RUN };
static int g_quick_hot, g_quick_armed;
static int quick_shown(const struct prog *p, int which) {
    return which == QUICK_RUN ? runnable(p) : which == QUICK_STAR || (which == QUICK_GEAR && (p->ok || p->dos));
}
// Button `which` of the picture at (tx, ty), `tw` wide: its left and top; the diameter.
static int quick_at_tile(int which, int tx, int ty, int tw, int *x, int *y) {
    int d = ugfx_px(34), m = ugfx_px(8);
    *x = tx + tw - m - d - (QUICK_RUN - which) * (d + ugfx_px(7));
    *y = ty + tile_h() - m - d;
    return d;
}
// The one under the pointer. By where it is, not the lit cell: a press that brings the window to the front has had the
// list rebuilt just before it.
static int quick_hit(void) {
    int cx, cy, cw, ch, cell = item_of(&g_grid)->hidden ? -1 : uui_grid_cell_at(&g_grid, g_mx, g_my);
    if (cell < 0 || cell >= g_ncells || !uui_grid_cell_rect(&g_grid, cell, &cx, &cy, &cw, &ch)) return QUICK_NONE;
    const struct prog *p = &g_prog[g_cells[cell]];
    for (int which = QUICK_STAR; which <= QUICK_RUN; which++) {
        int x, y, d = quick_at_tile(which, cx + tile_pad(), cy + tile_pad(), cw - 2 * tile_pad(), &x, &y);
        if (quick_shown(p, which) && uui_hit(x, y, d, d, g_mx, g_my)) return which;
    }
    return QUICK_NONE;
}
static void quick_draw(struct ugfx_surface *s, const struct prog *p, int tx, int ty, int tw) {
    static const char *const ICONS[] = { 0, "tb-star", "tb-gear", "tb-play" };
    for (int which = QUICK_STAR; which <= QUICK_RUN; which++) {
        if (!quick_shown(p, which)) continue;
        int x, y, d = quick_at_tile(which, tx, ty, tw, &x, &y);
        uint32_t bg = which == QUICK_RUN ? g_run.bg : GEAR_BG;
        if (g_quick_hot == which) bg = uui_state_bg(bg, UUI_STATE_HOVER);
        uui_fill_round_rect(s, x, y, d, d, UUI_CAPSULE, bg);
        const struct uimg *ico = icon_get(ICONS[which], ugfx_px(18));
        if (ico) ugfx_blit_tinted(s, x + (d - ico->w) / 2, y + (d - ico->h) / 2, ico->w, ico->h, ico->px, ico->w,
                                   which == QUICK_STAR && p->fav ? STAR_GOLD : 0xFFFFFF);
    }
}
static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    (void)buttons;
    g_mx = x;
    g_my = y;
    int q = quick_hit();
    if (q == g_quick_hot) return;
    g_quick_hot = q;
    uapp_redraw(a);
}
// What the click that activated a cell was on.
static int quick_taken(void) {
    int q = quick_hit(), armed = g_quick_armed;
    g_quick_armed = QUICK_NONE;
    return q == armed ? q : -1;                  // -1: began on one thing, ended on another
}
static void tile(struct ugfx_surface *s, void *ctx, int index, int x, int y, int w, int h, int state) {
    (void)h; (void)ctx; (void)state;
    struct prog *p = &g_prog[g_cells[index]];
    int hot = index == g_grid.hot;               // the chosen one too, which `state` calls only selected
    int lh = ugfx_char_h(), pad = tile_pad(), th = tile_h(), tw = w - 2 * pad, tx = x + pad, ty = y + pad;
    static struct uimg pic;                      // the cell being drawn's
    rpage_tile(s, tx, ty, tw, th, ugfx_px(6), hot);
    const struct uimg *own = pic_tile(p, tw, th), *ico = own ? 0 : big_picture(p, ugfx_px(64), &pic);
    if (own && p->dos) uui_blit_round_rect(s, tx, ty, own->w, own->h, ugfx_px(6), own->px, own->w);
    else if (own) ugfx_blit(s, tx + (tw - own->w) / 2, ty + (th - own->h) / 2, own->w, own->h, own->px, own->w);
    if (ico) ugfx_blit_alpha(s, tx + (tw - ico->w) / 2, ty + (th - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
    if (hot) quick_draw(s, p, tx, ty, tw);
    ty += th + ugfx_px(8);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    const struct uimg *star = p->fav ? icon_get("tb-star", lh * 4 / 5) : 0;
    int nw = ugfx_text_width(prog_title(p)), room = tw - (star ? star->w + ugfx_px(6) : 0);
    if (nw > room) nw = room;
    ugfx_draw_string_elided(s, tx, ty, nw, prog_title(p), UTHEME_TEXT, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    if (star) ugfx_blit_tinted(s, tx + nw + ugfx_px(6), ty + (lh - star->h) / 2, star->w, star->h, star->px, star->w, STAR_GOLD);
    char st[48];
    tile_text(p, st, sizeof st);
    ty += lh + ugfx_px(1);
    int bad = p->checked && (p->nneeds || p->last == 2), dot = bad ? ugfx_px(8) : 0;   // only what needs a look
    if (dot) uui_fill_round_rect(s, tx, ty + (lh - dot) / 2, dot, dot, UUI_CAPSULE, badge_of(p));
    int sx = tx + (dot ? dot + ugfx_px(6) : 0);
    ugfx_draw_string_elided(s, sx, ty, tx + tw - sx, st, uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED),
                            UGFX_TRANSPARENT);
}

// "Other programs in this folder": every program of the game's folder but the one shown; choosing one shows it.
static void others_menu(void) {
    static struct uui_menu_item *rows;           // the open menu points at them
    const struct prog *p = page_prog();
    struct uui_menu_item *g = p ? realloc(rows, sizeof *g * (size_t)(g_nprog + 1)) : 0;
    int n = 0;
    if (!g) return;
    rows = g;
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].entry == p->entry && &g_prog[i] != p)
            rows[n++] = (struct uui_menu_item)UUI_MENU(file_name(g_prog[i].path), CMD_OTHER0 + i, 0);
    for (int i = 0; n && i < g_rpage.nhot; i++)
        if (g_rpage.hot[i].act == ACT_OTHERS)
            uapp_context_menu(g_app, rows, n, g_rpage.hot[i].x, g_rpage.hot[i].y + g_rpage.hot[i].h);
}

// The page's Settings line opened, and all of it in view as far as it fits; or shut.
static void settings_open(int on) {
    struct rpage_line *l = &g_rpage.line[RPAGE_SETTINGS];
    if (!l->head) return;
    l->open = on;
    if (g_scroll.h <= 0) return;                 // not laid out yet: the page opens at its top
    rpage_measure(&g_rpage, g_scroll.w, g_scroll.h);
    uui_scrollview_content_changed(&g_scroll);
    int top = l->y - ugfx_px(12), foot = l->y + l->h + ugfx_px(12) - g_scroll.h;
    if (on && foot > uui_scrollview_offset(&g_scroll)) uui_scrollview_set_offset(&g_scroll, foot < top ? foot : top);
}

// A link or a chip of the page was clicked.
static void page_acted(int act) {
    const struct prog *p = page_prog();
    if (!p || !act) return;
    if (act >= ACT_CALLS) ulogf("retrolauncher: page link %s\n", ACTS[act - ACT_CALLS]);
    switch (act) {
    case ACT_CALLS:  show_calls(p->path); break;
    case ACT_TRACE:  open_trace(p); break;
    case ACT_INI:    open_ini(); break;
    case ACT_OTHERS: others_menu(); break;
    case ACT_UNDO:   undo_split(); break;
    case ACT_MORE:   g_rpage.about.open ^= 1; break;
    case ACT_WRONG:  command(g_app, CMD_INFO_FIND); break;
    case ACT_DEFAULTS: all_defaults(p); fill_page(); break;
    case RPAGE_ACT_LINE + RPAGE_FILES:           // the last thing on the page: opened, it is brought into view
        rpage_measure(&g_rpage, g_scroll.w, g_scroll.h);
        uui_scrollview_content_changed(&g_scroll);
        if (g_rpage.line[RPAGE_FILES].open) uui_scrollview_set_offset(&g_scroll, uui_scrollview_max_offset(&g_scroll));
        break;
    default: break;
    }
}

static struct uui_item g_bar_controls[] = {
    { .ops = &uui_segmented_ops, .widget = &g_system, .id = ID_FILTER, .name = "system" },
};
static struct uui_toolbar_item tb_items[] = {
    { 0, 0, 0, 0, UUI_TB_CONTROL, 0, 0 },
    { "tb-mkdir", "Add a game: a folder, a .zip or a CD image", CMD_ADD_GAME, "Add game...", UUI_TB_END, 0, UTHEME_ACT_CREATE },
    UUI_TOOLBAR_SEP,
    // One bar: the menus fold behind it (uapp does it); Ctrl+M shows the menu bar.
    { "tb-gear",  "Options: the defaults for every program, the drives, the sounds", UUI_CMD_OPTIONS, 0, 0, 0, 0 },
    { "tb-menu",  "Menu",                      UUI_CMD_MENU, 0,               0,          0, 0 },
};

static unsigned item_flags(int code) {
    const struct prog *p = cur();
    if (code == CMD_RUN) return runnable(p) ? 0 : UUI_MI_DISABLED;
    if (code == CMD_FAV) return !command_prog() ? UUI_MI_DISABLED : g_prog[command_prog()->entry].fav ? UUI_MI_CHECKED : 0;
    if (code == CMD_PROMPT) return p && p->dos ? 0 : UUI_MI_DISABLED;
    if (code == CMD_INFO_REMOVE) return rinfo_gen() ? 0 : UUI_MI_DISABLED;
    if (code == CMD_INFO_FIND) return p && rinfo_gen() ? 0 : UUI_MI_DISABLED;
    if ((code == CMD_CALLS || code == CMD_RUN_TRACE || code == CMD_RUN_SKIP) && !(p && p->ok))
        return UUI_MI_DISABLED;
    // A DLL it cannot start without: run it and w16 would only ask for the file the page offers.
    if ((code == CMD_RUN_TRACE || code == CMD_RUN_SKIP) && p->nneeds) return UUI_MI_DISABLED;
    // Skipping is Run itself when nothing is missing, or the program's own setting skips already.
    if (code == CMD_RUN_SKIP && ((p->checked && p->imports == p->has) || g_cur_skips)) return UUI_MI_DISABLED;
    if (code == CMD_PROG_RENAME) return p ? 0 : UUI_MI_DISABLED;
    // A scene is another after every run: it can be kept. One the person chose goes back to the automatic one.
    if (code == CMD_PIC_KEEP) return p && p->pic_known && p->pic_which == W16_PIC_SCENE ? 0 : UUI_MI_DISABLED;
    if (code == CMD_PIC_AUTO) return p && p->pic_known && p->pic_which == W16_PIC_OWN ? 0 : UUI_MI_DISABLED;
    // One entry for a folder's programs, or each its own: of a folder of the list that holds more than one, and
    // never Windows' own.
    int in = p && p->folder >= 0 && p->folder < g_nfolders ? p->folder : -1;
    if (code == CMD_MAKE_MAIN) return in >= 0 && !is_entry(p) ? 0 : UUI_MI_DISABLED;
    if (code == CMD_ONE_ENTRY) {
        int n = 0;
        for (int i = 0; in >= 0 && i < g_nprog; i++) n += g_prog[i].folder == in && listed_sys(&g_prog[i]) != SYS_NONE;
        if (n < 2 || folder_is_windows(in)) return UUI_MI_DISABLED;
        return folder_game(in) ? UUI_MI_CHECKED : 0;
    }
    int f = target_folder(), folder = f >= 0 && f < g_nfolders;   // a CD-ROM drive's row is no folder
    int cat = is_cat_id(f), ncat = rcat_count();
    if (g_apart && f == sys_row() && (code == CMD_RENAME || code == CMD_MOVEMENU)) return UUI_MI_DISABLED;
    int catcode = code >= CMD_CAT0 && code < CMD_CAT0 + ncat, movecode = code >= CMD_MOVE0 && code < CMD_MOVE0 + ncat;
    if (code == CMD_RENAME && !folder && !cat) return UUI_MI_DISABLED;   // a category renames too
    if ((code == CMD_REMOVE || code == CMD_CHANGE) && !folder) return UUI_MI_DISABLED;
    if ((code == CMD_CATMENU || code == CMD_CAT_NONE || code == CMD_CAT_NEW || catcode) && !folder)
        return UUI_MI_DISABLED;
    if (code == CMD_CAT_NONE) return folder_cat(f)[0] ? 0 : UUI_MI_CHECKED;
    if (catcode) return strcmp(folder_cat(f), rcat_path(code - CMD_CAT0)) ? 0 : UUI_MI_CHECKED;
    // A category's own: Move to offers neither itself nor what is below it, and ticks where it is.
    if ((code == CMD_SUBCAT || code == CMD_MOVEMENU || code == CMD_MOVE_TOP || movecode) && !cat) return UUI_MI_DISABLED;
    if (code == CMD_MOVE_TOP) {
        if (rcat_parent(f - CAT_ID0) < 0) return UUI_MI_CHECKED;
        return cat_clash(cat_of_id(f), -1) ? UUI_MI_DISABLED : 0;
    }
    if (movecode) {
        if (rcat_parent(f - CAT_ID0) == code - CMD_MOVE0) return UUI_MI_CHECKED;
        if (rcat_under(rcat_path(code - CMD_MOVE0), cat_of_id(f)) || cat_clash(cat_of_id(f), code - CMD_MOVE0))
            return UUI_MI_DISABLED;
        return 0;
    }
    if ((code == CMD_UP && sibling(f, -1) < 0) || (code == CMD_DOWN && sibling(f, 1) < 0)) return UUI_MI_DISABLED;
    // How a list is shown means nothing on a program's page.
    int how = code == CMD_VIEW_ICONS || code == CMD_VIEW_DETAILS || code == CMD_SORT_ASC || code == CMD_SORT_DESC ||
              (code >= CMD_SORT0 && code < CMD_SORT0 + COL_COUNT);
    unsigned off = how && g_page ? UUI_MI_DISABLED : 0;
    int on = code == CMD_VIEW_ICONS ? !g_details : code == CMD_VIEW_DETAILS ? g_details
           : code == CMD_SORT_ASC ? !g_sort_desc : code == CMD_SORT_DESC ? g_sort_desc : how && code - CMD_SORT0 == g_sort;
    return off | (how && on ? UUI_MI_CHECKED : 0);
}

// --- a game dropped on the window (addgame.c) -----------------------------------------------------------------
//
// THE WHOLE WINDOW IS THE TARGET for files from another one. The router asks the last item in the list first, so this
// one stands before the sidebar -- which moves rows within itself, and is let through for that (g_zone_off).
static struct zone { int over; } g_zone;
static int g_zone_off;                       // a row of the sidebar is being dragged
static int zone_over(void *w, int cx, int cy, const struct uui_drag *d) {
    struct zone *z = w;
    (void)cy;
    z->over = cx != UUI_NOWHERE && d->kind == UUI_DRAG_FILES && !d->source;
    // Not while a window of ours waits for an answer: Options' OK would put back the list it opened with.
    return z->over && d->count == 1 && !uapp_question_open(g_app);
}
static int zone_drop(void *w, int cx, int cy, const struct uui_drag *d) {
    (void)cx; (void)cy; (void)d;
    ((struct zone *)w)->over = 0;
    return 1;
}
static char g_zone_says[160];
static const char *zone_says(const void *w) { return ((const struct zone *)w)->over ? g_zone_says : 0; }
static void zone_draw(struct ugfx_surface *s, const void *w) {
    if (!((const struct zone *)w)->over) return;
    int m = ugfx_px(12), x = g_side.w + m, y = g_side.y + m, zw = s->w - x - m, zh = s->h - y - m, lh = ugfx_char_h();
    uint32_t ground = ugfx_blend(UTHEME_CARD, UTHEME_ACCENT, 34);
    uui_fill_round_rect(s, x, y, zw, zh, ugfx_px(12), ground);
    for (int i = 0; i < ugfx_px(3); i++) uui_stroke_round_rect(s, x + i, y + i, zw - 2 * i, zh - 2 * i, ugfx_px(12) - i, UTHEME_ACCENT);
    const struct uimg *ico = icon_get("tb-archive", ugfx_px(48));
    int cy = y + zh / 2;
    if (ico) ugfx_blit_tinted(s, x + (zw - ico->w) / 2, cy - ico->h - ugfx_px(10), ico->w, ico->h, ico->px, ico->w, UTHEME_ACCENT);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    int tw = ugfx_text_width(g_zone_says), th = ugfx_char_h();
    if (tw > zw - 2 * m) tw = zw - 2 * m;
    ugfx_draw_string_elided(s, x + (zw - tw) / 2, cy, tw, g_zone_says, UTHEME_TEXT, ground);
    ugfx_set_font(was);
    static const char SUB[] = "A folder, a .zip or a CD image";
    int sw = ugfx_text_width(SUB);
    if (sw < zw && cy + th + lh < y + zh) ugfx_draw_string(s, x + (zw - sw) / 2, cy + th + ugfx_px(6), SUB, uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED), ground);
}
static int zone_over_said(void *w, int cx, int cy, const struct uui_drag *d) {
    int ok = zone_over(w, cx, cy, d);
    if (((struct zone *)w)->over)
        snprintf(g_zone_says, sizeof g_zone_says, d->count == 1 ? "Drop to add %s" : "One game at a time", str(d->label));
    return ok;
}
static const struct uui_widget_ops zone_ops = {
    .drag_over = zone_over_said, .drop = zone_drop, .drop_says = zone_says, .draw_overlay = zone_draw,
};

static int side_drag_starts(void *ctx, int id);

static struct uui_item g_widgets[] = {
    { .ops = &uui_menubar_ops,   .widget = &g_menu,  .id = ID_MENU,    .name = "menu" },
    { .ops = &uui_toolbar_ops,   .widget = &g_tb,    .id = ID_TOOLBAR, .name = "toolbar" },
    { .ops = &uui_tree_ops,      .widget = &g_side,  .id = ID_SIDEBAR, .name = "folders" },
    { .ops = &uui_grid_ops,      .widget = &g_grid,  .id = ID_GRID,    .name = "programs" },
    { .ops = &uui_table_ops,     .widget = &g_table, .id = ID_TABLE,   .name = "programs-table", .hidden = 1 },
    { .ops = &uui_scrollview_ops, .widget = &g_scroll, .id = ID_SCROLL,  .name = "page", .hidden = 1 },
    { .ops = &uui_textbox_ops,   .widget = &g_search, .id = ID_SEARCH, .name = "search" },
    { .ops = &uui_infobar_ops,   .widget = &g_winbar, .id = ID_WINBAR, .hidden = 1, .name = "winbar" },
    { .ops = &uui_herocard_ops,  .widget = 0 /* main() */, .id = ID_CARD, .name = "information", .hidden = 1 },
    // A setting's ? bubble: no rect of its own; while up it takes every press first.
    { .ops = &uui_helptip_ops,   .widget = &g_help,  .id = ID_HELPTIP, .name = "helptip" },
    // A game dropped anywhere on the window; asked before the widgets under it.
    { .ops = &zone_ops,          .widget = &g_zone,  .id = ID_ZONE,    .name = "dropzone" },
    { .ops = &uui_dialog_ops,    .widget = &g_tell,  .id = ID_TELL,    .name = "tell" },
};

static struct uui_item *item_of(const void *widget) {
    for (unsigned i = 0; i < sizeof g_widgets / sizeof g_widgets[0]; i++)
        if (g_widgets[i].widget == widget) return &g_widgets[i];
    return &g_widgets[0];                    // never: every caller names one of the table's
}

// The tree asks as a row's drag starts: until it ends the rows are the target, not the whole window.
static int side_drag_starts(void *ctx, int id) {
    int ok = side_can_drag(ctx, id);
    if (ok) g_zone_off = item_of(&g_zone)->hidden = 1;
    return ok;
}

// What is listed, over the list: its name and how many.
static int g_head_x, g_head_y, g_head_h;     // over the Details table; the icon view's headings are its own
static void tile(struct ugfx_surface *s, void *ctx, int index, int x, int y, int w, int h, int state);
static const char *list_title(void) {
    if (g_list_id == FAV_ID) return "Favourites";
    if (g_list_id < 0 && g_applied[0]) return "Search results";
    if (g_apart && g_list_id == sys_row()) return "System tools";
    if (g_list_id == HOME_ID && g_home_games) return "Games";
    return is_cat_id(g_list_id) ? rcat_leaf(cat_of_id(g_list_id)) : g_list_id >= 0 ? folder_name(g_list_id)
         : g_filter == SYS_DOS ? "MS-DOS programs" : g_filter == SYS_WIN ? "Windows programs"
         : g_apart ? "All my programs" : "All programs";
}

static int title_h(void) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}

static int side_w(int cw) {
    int w = ugfx_char_advance('0') * 32;
    return w > cw / 3 ? cw / 3 : w;
}

static void layout(int cw, int ch) {
    uui_dialog_set_bounds(&g_tell, 0, 0, cw, ch);
    int pad = ugfx_px(8), mh = uui_menubar_height(&g_menu), sidew = side_w(cw);
    uui_menubar_set_geometry(&g_menu, 0, 0, cw, mh);
    // One bar: the search box over the list it narrows, then the system, Add folder... and the menu.
    int th = uui_toolbar_height(&g_tb) + ugfx_px(6), sh = utheme_control_h();
    uui_textbox_set_geometry(&g_search, pad, mh + (th - sh) / 2, sidew - 2 * pad, sh);
    uui_toolbar_ops.set_geometry(&g_tb, sidew, mh + ugfx_px(3), cw - sidew, th - ugfx_px(6));
    int top = mh + th + 1, body_h = ch - top;
    g_scroll.bg = g_rpage.ground = ugfx_blend(UTHEME_WINDOW_BG, UTHEME_CARD, 150);
    g_run.font = ugfx_font_session(UGFX_FONT_BOLD);
    g_gear.bg = g_rpage.line[RPAGE_SETTINGS].open ? UTHEME_ACCENT : GEAR_BG;   // latched while they show
    g_side.tile_w = side_tile_w();
    g_side.tile_h = side_tile_h();
    g_side.icon_px = side_icon_px();
    g_side.row_h = ugfx_px(30) > ugfx_char_h() + 6 ? ugfx_px(30) : ugfx_char_h() + 6;
    uui_tree_ops.set_geometry(&g_side, 0, top, sidew, body_h);
    reveal_shown();
    int lx = sidew + 1, lw = cw - lx, lt = top, lh = body_h;
    const struct prog *p = page_prog();
    int winbar = g_no_windows && g_filter != SYS_DOS && !(p && p->dos);   // DOS programs need no Windows
    item_of(&g_winbar)->hidden = !winbar;
    if (winbar) {                            // the rest starts under the bar
        int nbw, nb;
        uui_infobar_ops.natural_size(&g_winbar, &nbw, &nb);
        uui_infobar_ops.set_geometry(&g_winbar, lx, top, lw, nb);
        lt += nb;
        lh -= nb;
    }
    item_of(&g_scroll)->hidden = !p;
    item_of(&g_grid)->hidden = p || (g_details && !g_nsec);
    item_of(&g_table)->hidden = p || !g_details;
    int card = !p && g_list_id == HOME_ID && !uui_textbox_text(&g_search)[0] && rinfo_card_shown();
    item_of(rinfo_card())->hidden = !card;
    if (card) {                                  // over the lists, in their margins
        int m = ugfx_px(18), nw, nh;
        uui_herocard_set_width(rinfo_card(), lw - 2 * m);
        uui_herocard_ops.natural_size(rinfo_card(), &nw, &nh);
        uui_herocard_ops.set_geometry(rinfo_card(), lx + m, lt + m, lw - 2 * m, nh);
        lt += m + nh;
        lh -= m + nh;
    }
    if (p) {
        if (rpage_measure(&g_rpage, lw, lh)) uui_scrollview_content_changed(&g_scroll);
        uui_scrollview_ops.set_geometry(&g_scroll, lx, lt, lw, lh);
        return;
    }
    int m = ugfx_px(18), in = m - tile_pad();
    // The tiles' pictures start where the titles do.
    g_grid.cell_w = ugfx_px(180);
    g_grid.head_in = tile_pad();
    g_grid.w = lw - in;
    g_tile_h = (uui_grid_cell_width(&g_grid) - 2 * tile_pad()) * 3 / 4;
    g_grid.cell_h = tile_h() + 2 * ugfx_char_h() + 2 * tile_pad() + ugfx_px(12);
    g_head_h = title_h();
    int used = g_head_h + ugfx_px(24), fit = g_shelves_fit;
    if (g_details) {                             // over a title and eight rows of the table
        int room = lh - used - 8 * (ugfx_char_h() + ugfx_px(4)), one = used + g_grid.cell_h;
        fit = room < one ? 0 : room / one;
    }
    if (uui_grid_columns(&g_grid) != g_cell_cols || fit != g_shelves_fit) {   // Home's shelves are one row each
        g_shelves_fit = fit;
        build_cells(chosen_prog(), g_grid.selected >= 0 ? cell_kind(g_grid.selected) : SHELF_LIST);
        item_of(&g_grid)->hidden = g_details && !g_nsec;
    }
    int gh = g_details ? (g_nsec ? uui_grid_content_h(&g_grid) : 0) : lh;
    uui_grid_ops.set_geometry(&g_grid, lx + in, lt, lw - in, gh);
    if (g_details) { lt += gh; lh -= gh; }
    g_head_x = lx + m;
    g_head_y = lt + ugfx_px(14);
    uui_table_ops.set_geometry(&g_table, lx, lt + used, lw, lh - used);
}

static void draw_head(struct ugfx_surface *s) {
    char n[40];
    list_note(n, sizeof n);
    int room = s->w - g_head_x - ugfx_px(18), nw = ugfx_text_width(n), base = g_head_y + g_head_h - ugfx_char_h();
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    int tw = ugfx_text_width(list_title());
    if (tw > room - nw - ugfx_px(12)) tw = room - nw - ugfx_px(12);
    ugfx_draw_string_elided(s, g_head_x, g_head_y, tw, list_title(), UTHEME_TEXT, uui_grid_c_bg(&g_grid));
    ugfx_set_font(was);
    ugfx_draw_string_clipped(s, g_head_x + tw + ugfx_px(12), base - ugfx_px(2), nw, n,
                             uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED), uui_grid_c_bg(&g_grid));
}

// What the page says and where its links are, for a test to read and click: they are drawn, not widgets.
static void log_page(const struct prog *p) {
    static const char *const LINES[] = { "settings", "files" };
    uapp_logf_layout("retrolauncher: layout page %s %s|%s|%s\n", file_name(p->path), g_rpage.title, g_rpage.meta,
                     g_rpage.path);
    if (g_rpage.shot)
        uapp_logf_layout("retrolauncher: layout shot %d %d %d %d\n", g_rpage.frame_x, g_rpage.frame_y, g_rpage.frame_w,
                         g_rpage.frame_h);
    if (g_rpage.about.on) {
        const struct rpage_about *a = &g_rpage.about;
        uapp_logf_layout("retrolauncher: layout about %s box %d %d rated %s, %s\n", a->open ? "open" : "shut", a->box ? a->box->w : 0,
                         a->box ? a->box->h : 0, g_rpage.rated ? g_rpage.score : "-", g_rpage.rated ? g_rpage.rated : "-");
        for (int i = 0; i < a->nfact; i++) uapp_logf_layout("retrolauncher: layout fact %s: %s\n", a->fact[i].cap, a->fact[i].value);
    }
    struct k_text t;
    static char line[600];
    K_TEXT_OVER(&t, line);
    for (int i = 0; i < g_rpage.nchip; i++) k_append(&t, "%s%s", i ? "|" : "", g_rpage.chip[i].text);
    uapp_logf_layout("retrolauncher: layout chips %s\n", line);
    for (int i = 0; i < RPAGE_LINES; i++)
        if (g_rpage.line[i].head)
            uapp_logf_layout("retrolauncher: layout line %s %s %s\n", LINES[i], g_rpage.line[i].open ? "open" : "shut",
                             g_rpage.line[i].text);
    for (int i = 0; i < g_rpage.nnotice; i++)
        uapp_logf_layout("retrolauncher: layout notice %s%s%s\n", g_rpage.notice[i].head ? g_rpage.notice[i].head : "",
                         g_rpage.notice[i].head ? ": " : "", g_rpage.notice[i].text);
    for (int i = 0; i < g_rpage.nhot; i++) {
        int act = g_rpage.hot[i].act;
        uapp_logf_layout("retrolauncher: layout link %s %d %d %d %d\n",
                         act >= ACT_CALLS ? ACTS[act - ACT_CALLS] : LINES[act - RPAGE_ACT_LINE], g_rpage.hot[i].x,
                         g_rpage.hot[i].y, g_rpage.hot[i].w, g_rpage.hot[i].h);
    }
    for (int i = 0; i < g_rpage.nhelp; i++)
        uapp_logf_layout("retrolauncher: layout help %d %d %d %d %s\n", i, g_rpage.helps[i].x, g_rpage.helps[i].y,
                         uui_helptip_size(), g_rpage.helps[i].cap);
    uapp_logf_layout("retrolauncher: layout scroll %d of %d\n", uui_scrollview_offset(&g_scroll),
                     uui_scrollview_max_offset(&g_scroll));
    if (p->dos) {
        // The defaults its page offers: drive C:'s, the memory manager's, the video card's.
        const char *mgr = "", *card = "";
        for (int i = 0; i < NDOS; i++) {
            if (DOS_SETTINGS[i].bit == W16K_DOS_MANAGER) mgr = g_dos_dflt[i];
            if (DOS_SETTINGS[i].bit == W16K_DOS_VIDEO) card = g_dos_dflt[i];
        }
        uapp_logf_layout("retrolauncher: layout dos-defaults %s %s|%s|%s\n", file_name(p->path), g_dc_label[0], mgr, card);
    } else if (p->ok) {
        uapp_logf_layout("retrolauncher: layout ini %s %s\n", g_ini_found ? "found" : "none", g_ini_dos);
        uapp_logf_layout("retrolauncher: layout needs %d %s run %s\n", p->nneeds, p->nneeds ? p->needs[0] : "-",
                         g_run.disabled ? "greyed" : "enabled");
    }
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = d->surface;
    // THE RIGHT-CLICKED FOLDER IS FORGOTTEN once its menu has gone without a
    // pick (a pick's command() forgets it itself): later commands act on
    // what is shown again.
    if (g_ctx_folder >= 0 && !uui_ctxmenu_is_open()) g_ctx_folder = -1;
    layout(s->w, s->h);
    const struct prog *p = page_prog();
    ugfx_fill_rect(s, 0, 0, s->w, g_side.y - 1, UTHEME_CHROME);
    ugfx_fill_rect(s, 0, g_side.y - 1, s->w, 1, UTHEME_SEPARATOR);
    ugfx_fill_rect(s, g_side.w, g_side.y, 1, g_side.h, UTHEME_SEPARATOR);
    if (!p) {
        ugfx_fill_rect(s, g_side.w + 1, g_side.y, s->w - g_side.w - 1, g_side.h, uui_grid_c_bg(&g_grid));
        if (g_details) draw_head(s);
        uui_helptip_close(&g_help);          // its bubble is drawn by the router's overlay pass
    }
    uapp_log_layout(a, "retrolauncher");
    uapp_logf_layout("retrolauncher: layout side-row-h %d\n", uui_tree_row_h(&g_side));
    if (p) log_page(p);
    else uapp_logf_layout("retrolauncher: layout list %s, %d programs\n", list_title(), g_nview);
    if (!p) uapp_logf_layout("retrolauncher: layout tile %d %d\n", uui_grid_cell_width(&g_grid) - 2 * tile_pad(), tile_h());
    // Each section's title, note, number of cells, and its first one: the program and where its picture is.
    for (int k = 0, first = 0; !p && k < g_nsec; first += g_sec[k++].count) {
        int x = 0, y = 0, w = 0, h = 0;
        int seen = g_sec[k].count && uui_grid_cell_rect(&g_grid, first, &x, &y, &w, &h);
        uapp_logf_layout("retrolauncher: layout shelf %d %s|%s|%d %s %d %d %d %d\n", k, g_sec[k].title, str(g_sec[k].note), g_sec[k].count,
                         seen ? file_name(g_prog[g_cells[first]].path) : "-", x + tile_pad(), y + tile_pad(), w - 2 * tile_pad(), tile_h());
    }
}

// --- input --------------------------------------------------------------------------

// Did this event of the sidebar's choose something to show? A row not chosen before, or a click on the chosen one
// while something else is shown: a program behind the game that row is, or what a closed heading holds.
static int side_chosen(int reason) {
    int toggled = g_side_toggled, id = uui_tree_selected_id(&g_side);
    g_side_toggled = 0;
    if (toggled) return 0;
    if (id != g_side_said) return 1;
    if (reason != UUI_REASON_PRESS || g_side.press_node < 0 || g_side.press_node != g_side.selected) return 0;
    const struct prog *own = prog_of_id(id), *p = page_prog();
    if (!own && id >= 0 && id < g_nfolders) own = folder_game(id);
    return own ? own != p : p || id != g_list_id;
}

// A program of the list opened: its page.
static void open_chosen(void) {
    const struct prog *p = cur();
    if (g_page || !p) return;
    show_page(p);
    if (open_to(prog_row(p))) build_sidebar();
    select_current();
    fill_page();
    uui_focus_set(&g_focus, RING_SIDE);          // the list is gone: the keys go on from its row
}

// A tile clicked: on its Run, run where it is; on its star, a favourite or no more; else its page, with its settings
// open from the gear.
static void quick_open(const struct prog *p) {
    int q = quick_taken();
    if (!p || q < 0) return;
    if (q == QUICK_RUN) { run(p->path); return; }
    if (q == QUICK_STAR) { fav_toggle(p); fill_page(); return; }
    open_chosen();
    if (q == QUICK_GEAR) settings_open(1);
}

// Back from a page to the list last shown, on the program left.
static void leave_page(void) {
    char *was = strdup(g_page);
    int id = g_list_id;
    choose(id >= 0 && id < g_nfolders && folder_game(id) ? -1 : id);   // a folder that is one game now has no list
    if (was) build_view_keep(was);
    free(was);
    fill_page();
    uui_focus_set(&g_focus, RING_LIST);
    log_list("back");
}

// A heading of the icon view: a title opens its own list, "Sort: Name" is the View menu's Sort by.
static int heading_taken(struct uapp *a) {
    int action, k = uui_grid_take_heading(&g_grid, &action), x, y, w, h;
    if (k < 0 || k >= g_nsec) return 0;
    if (!action) {
        choose(g_shelf[k].id);
        build_view(); fill_page(); log_list("folder");
        return 1;
    }
    for (int i = 0; i < g_bar_n; i++)
        for (int j = 0; j < g_bar_rows[i].sub_count; j++) {
            const struct uui_menu_item *it = &g_bar_rows[i].sub[j];
            if (it->sub_count && it->sub[0].code == CMD_SORT0 && uui_grid_heading_rect(&g_grid, k, 1, &x, &y, &w, &h))
                uapp_context_menu(a, it->sub, it->sub_count, x, y + h + ugfx_px(4));
        }
    return 1;
}

static void on_widget(struct uapp *a, int id, int reason) {
    const struct prog *p;
    // A settings row's dropdown: the widget table knows which ids they are.
    for (int i = 0; i < NSET + NDOS; i++)
        if (id == page_item(i < NSET ? &g_dd[i] : &g_dos[i - NSET])->id) {
            save_settings();
            fill_page();
            uapp_redraw(a);
            return;
        }
    switch (id) {
    case ID_SIDEBAR:
        g_reveal = 0;
        if (reason == UUI_REASON_DROP) { side_dropped(); break; }
        // A thumb drag's every motion lands here too, and a page reads files: the bar and the wheel choose nothing.
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;
        if (!side_chosen(reason)) break;
        choose(uui_tree_selected_id(&g_side));
        build_view(); fill_page(); log_list("folder");
        break;
    case ID_FILTER: {
        int sys = g_system.selected == 1 ? SYS_DOS : g_system.selected == 2 ? SYS_WIN : SYS_NONE;
        if (sys == g_filter) break;
        g_filter = sys;
        p = page_prog();
        if (p && sys != SYS_NONE && listed_sys(p) != sys) choose(-1);   // its row has gone: the list
        save_state();
        g_reveal = 1;
        build_sidebar(); build_view();
        if (!g_page && g_list_id != ALL_ID && g_list_id != HOME_ID && g_list_id != FAV_ID && !g_nfolder_progs) {   // a heading with none of this system's has gone too
            choose(-1);
            build_view();
        }
        fill_page(); log_list("system");
        break;
    }
    // The page's own links and chips; a line opened only makes it longer.
    case ID_PAGE: if (reason == UUI_REASON_RELEASE) page_acted(rpage_take(&g_rpage)); break;
    case ID_WINBAR:  if (uui_infobar_take(&g_winbar)) command(a, CMD_INSTALL); break;
    case ID_GRID:
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;   // as the sidebar's
        if (g_details && g_grid.selected >= 0) g_table.selected = -1;   // chosen on a shelf over it
        sync_sel();
        if (heading_taken(a)) break;
        // Enter comes to on_key() after this: opened here, the page would be open there and Enter would run it.
        if (uui_grid_take(&g_grid) >= 0 && reason != UUI_REASON_KEY) quick_open(cur());
        else fill_page();                        // what the menus grey is the chosen program's
        break;
    case ID_TELL: if (uui_dialog_take_code(&g_tell) >= 0) uui_dialog_close(&g_tell); break;
    case ID_ZONE:
        if (reason == UUI_REASON_DROP) {
            static struct uclip c;
            uclip_drag_load(&c);
            char *path = uclip_kind(&c) == UCLIP_KIND_FILES && uclip_path(&c, 0) ? strdup(uclip_path(&c, 0)) : 0;
            uclip_free(&c);
            if (path) ask_game(path);
            free(path);
        }
        break;
    case ID_TABLE:
        // As the sidebar's; a column's new width is saved once, at the release.
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;
        sync_sel();
        // A header click re-sorted the table, or a column was chosen or moved: the other view and the file follow.
        if (g_table.sort_col != g_sort || (g_table.sort_dir < 0) != g_sort_desc) {
            if (g_table.sort_col >= 0) { g_sort = g_table.sort_col; g_sort_desc = g_table.sort_dir < 0; }
            build_view();
            save_state();
            log_list("sort");
        }
        if (uui_table_take_layout_changed(&g_table)) save_state();
        fill_page();
        break;
    case ID_SEARCH:
        if (query_changed()) fill_page();
        break;
    case ID_DRIVEC: drive_c_chosen(); break;
    case ID_CD: cd_chosen(0); break;
    case ID_CD_LETTER: cd_chosen(1); break;
    default: break;
    }
    uapp_redraw(a);
}

// The page's menu, without what can never apply to this program (a DOS one has no Windows calls, the main program is
// not made it): the rows item_flags() greys, which in the menu bar stay, greyed. No line without rows round it.
static void page_menu(struct uapp *a, int x, int y) {
    static struct uui_menu_item *rows;           // the open menu points at them
    struct uui_menu_item *g = realloc(rows, sizeof *g * (size_t)(g_run_n + 1));
    if (!g) return;
    rows = g;
    static char said[300];
    struct k_text t;
    K_TEXT_OVER(&t, said);
    int n = 0, gap = 0;
    for (int i = 0; i < g_run_n; i++) {
        const struct uui_menu_item *it = &g_run_rows[i];
        if (!it->label) { gap = n > 0; continue; }
        if (item_flags(it->code) & UUI_MI_DISABLED) continue;
        if (gap) { rows[n++] = (struct uui_menu_item)UUI_MENU_SEP; k_append(&t, "-|"); }
        gap = 0;
        rows[n++] = *it;
        k_append(&t, "%s|", it->label);
    }
    ulogf("retrolauncher: page menu %s\n", said);
    uapp_context_menu(a, rows, n, x, y);
}

static void on_button(struct uapp *a, int id) {
    if (id == ID_RUN) command(a, CMD_RUN);
    if (id == ID_GEAR) settings_open(!g_rpage.line[RPAGE_SETTINGS].open);
    if (id == ID_DOTS) page_menu(a, g_dots.x, g_dots.y + g_dots.h);
    if (id == ID_STAR) command(a, CMD_FAV);
    if (id == ID_ADDFILE) pick_dll(cur());
    if (id == ID_INFO_GO) rinfo_go();
    if (id == ID_INFO_NO) rinfo_not_now();
}

// Every command: the menus, the toolbar, a bound key, the right-click menu
// and the page's buttons (BTN + their router id).
static void on_command(struct uapp *a, int code) {
    if (code == CMD_ADD_GAME) {                  // from a folder, or from a file: the two choosers
        static const struct uui_menu_item HOW[] = {
            UUI_MENU("From a folder...", CMD_GAME_FOLDER, 0), UUI_MENU("From a .zip or CD image...", CMD_GAME_FILE, 0),
        };
        int x = 0, y = 0, w = 0, h = 0;
        for (int i = 0; i < (int)(sizeof tb_items / sizeof tb_items[0]); i++)
            if (tb_items[i].code == CMD_ADD_GAME) uui_toolbar_item_rect(&g_tb, i, &x, &y, &w, &h);
        uapp_context_menu(a, HOW, 2, x, y + h);
        return;
    }
    if (code >= BTN && code < BTN + BTN_IDS) on_button(a, code - BTN);
    else command(a, code);
    uapp_redraw(a);
}

// ENTER IS on_key's, never Run's accel: on a page it runs the program, in a list it opens the chosen one's
// page, and from the search box it runs what the search found.
static int wants_key(struct uapp *a, int key, unsigned mods) {
    (void)a; (void)mods;
    return key == '\n' || key == '\r';
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    int at = g_focus.current;
    if (uui_dialog_is_open(&g_tell)) {
        uui_dialog_key(&g_tell, key, mods);
        if (uui_dialog_take_code(&g_tell) >= 0) uui_dialog_close(&g_tell);
        uapp_redraw(a);
        return;
    }
    switch (key) {
    case 0x06: uui_focus_set(&g_focus, RING_SEARCH); break;                      // Ctrl+F
    case 27:                                                                      // Esc clears the search, or leaves a page
        if (at == RING_SEARCH && uui_textbox_text(&g_search)[0]) {
            uui_textbox_set_text(&g_search, "");
            focus_list();
        } else if (g_page) {
            leave_page();
        }
        break;
    case '\n': case '\r':                                                         // Enter runs the program shown
        if (g_page || at == RING_SEARCH) command(a, CMD_RUN);
        else if (at == RING_LIST || at == RING_SHELF) open_chosen();
        break;
    case 0x01: case 0x03:                                                         // the description's: Ctrl+A, Ctrl+C
        if (g_page && g_rpage.about.on && at != RING_SEARCH) uui_para_key(&g_about, key, mods);
        break;
    default: break;
    }
    sync_sel();
    if (query_changed()) fill_page();
    uapp_redraw(a);
}

// A few programs a tick, so a big folder fills in rather than holding the
// window shut. 0 when there was nothing left to check.
static int info_tick(void) {
    int what = rinfo_tick();
    if (what & (RINFO_PICTURES | RINFO_GAMES)) info_changed();
    return what;
}

static int on_tick(struct uapp *a) {
    int did = radd_tick();
    item_of(&g_zone)->hidden = g_zone_off && uapp_drag_active(a);
    if (!uapp_drag_active(a)) g_zone_off = 0;
    struct udrive_msg m;
    int mounted = 0;
    while (udrive_take_reply(&m)) mounted |= m.verb == UDRIVE_MOUNT_IMAGE && !m.result;
    if (mounted) {                               // a drive's disc image: its programs can be listed now
        find_programs();
        relist();
        build_view();
        fill_page();
        did = 1;
    }
    if (take_job()) did = 1;                     // done, though its post was lost
    if (info_tick()) uapp_redraw(a);
    if (!g_job && checks_pending() && ask_next()) did = 1;   // (a --show checks its own first)
    if (settle()) did = 1;                       // a start whose answers were all kept
    if (!checks_pending() && pics_tick()) did = 1;
    if (did) {
        relist();
        build_view();
        fill_page();
        uapp_redraw(a);
    }
    return did;
}

static void consume_show(void);

// A batch of answers back from the worker (POST_ASKED): the list and the sidebar as they now stand.
static int on_user(struct uapp *a, int code, int arg) {
    (void)arg;
    if (code == POST_INFO) {
        if (info_tick()) uapp_redraw(a);
        return 1;
    }
    if (code != POST_ASKED) return 0;
    if (!take_job()) return 1;                   // on_tick() took it already
    settle();
    relist();
    build_view();
    fill_page();
    uapp_redraw(a);
    return 1;
}

// Back from a program: what it did is in its last-run record.
static void on_focus(struct uapp *a, int focused) {
    if (!focused) return;
    consume_show();
    // Back from the installer: Windows on drive C:, and C:\WINDOWS among the folders (wininstall writes
    // win16.conf). Not C:\WINDOWS's mtime -- the launcher's own `w16 --groups` writes there.
    int had = g_no_windows;
    windows_check(g_def.drive_c);
    struct w16_folder *now = 0;
    int n = w16_folders_load(&now);
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) rcat_norm(now[i].cat);
    if (had != g_no_windows || !folders_same(now, n)) {
        // The category listed before, by its path, as list_follow() has a folder. A page is held by its own.
        int cat = is_cat_id(g_list_id);
        char *path = cat ? strdup(cat_of_id(g_list_id)) : 0;
        w16_folders_free(g_folders, g_nfolders);
        g_folders = now;
        g_nfolders = n;
        now = 0;
        n = 0;
        if (cat) g_list_id = -1;
        folders_changed(-1);                     // the category table again too
        if (path) {
            int c = rcat_find(path, strlen(path));
            if (c >= 0) g_list_id = CAT_ID0 + c;
            free(path);
        }
        relist();
        build_view();
        fill_page();
        const struct prog *p = page_prog();
        ulogf("retrolauncher: folders read again, chosen %s\n", p ? prog_title(p) : list_title());   // for a test
    }
    w16_folders_free(now, n);
    for (int i = 0; i < g_nprog; i++) if (g_prog[i].checked) read_last(&g_prog[i]);
    pics_changed();
    relist();                                    // the only program ever run of a folder may be its game now
    build_view();
    fill_page();
    uapp_redraw(a);
}

// A right-click on a folder in the sidebar: its menu, for that folder -- or a category's own: New
// sub-category..., Rename... (everything in and under it follows), Move to. ARMED on the press and
// opened on the release (uui_menubar_open_at()'s rule); the menu is the toolkit's
// (uapp_context_menu()), its rows and state this app's.
static int g_ctx_armed = -1, g_ctx_x, g_ctx_y;   // the folder, while armed
#define CTX_TILE -2                              // ...or a picture of the icon view: the menu its page has

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    // A double click on a row of the table opens its page (the grid reports its own).
    if ((buttons & 0x1) && g_details && !g_page && uui_table_double_click(&g_table, x, y) >= 0) {
        open_chosen();
        uapp_redraw(a);
    }
    if (buttons & 0x1) {
        g_mx = x;
        g_my = y;
        g_quick_armed = quick_hit();
    }
    g_ctx_armed = -1;
    if (!(buttons & 0x2)) return;
    g_ctx_x = x;
    g_ctx_y = y;
    int cell = item_of(&g_grid)->hidden ? -1 : uui_grid_cell_at(&g_grid, x, y);
    if (cell >= 0 && cell < g_ncells) {
        g_grid.selected = cell;
        sync_sel();
        fill_page();
        g_ctx_armed = CTX_TILE;
        uapp_redraw(a);
        return;
    }
    int row = uui_tree_hit(&g_side, x, y);
    if (row < 0 || row >= g_side.count) return;
    int f = g_rows[row].id;
    if (prog_of_id(f)) f = prog_of_id(f)->folder;    // a program's row: its folder's menu
    if ((f < 0 || f >= g_nfolders) && !is_cat_id(f)) return;   // All, or a CD-ROM drive: no folder of the list
    g_ctx_armed = f;
}

// A folder's menu; a game's begins with its star.
static void folder_menu(struct uapp *a, int f) {
    static struct uui_menu_item *rows;           // the open menu points at them
    struct uui_menu_item *g = folder_game(f) ? realloc(rows, sizeof *g * (size_t)(g_folder_ctx_n + 2)) : 0;
    if (g) {
        rows = g;
        rows[0] = (struct uui_menu_item)UUI_MENU("Favourite", CMD_FAV, 0);
        rows[1] = (struct uui_menu_item)UUI_MENU_SEP;
        memcpy(rows + 2, g_folder_ctx, sizeof *rows * (size_t)g_folder_ctx_n);
    }
    uapp_context_menu(a, g ? rows : g_folder_ctx, g_folder_ctx_n + (g ? 2 : 0), g_ctx_x, g_ctx_y);
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    int f = g_ctx_armed;
    g_ctx_armed = -1;
    if (f == -1) return;
    if (f == CTX_TILE) {
        if (cur() && cur()->folder < g_nfolders) g_ctx_folder = cur()->folder;   // Category and Remove are for its folder
        page_menu(a, g_ctx_x, g_ctx_y);
        uapp_redraw(a);
        return;
    }
    g_ctx_folder = f;
    if (is_cat_id(f)) uapp_context_menu(a, g_cat_ctx, g_cat_ctx_n, g_ctx_x, g_ctx_y);
    else folder_menu(a, f);
    uapp_redraw(a);
}

static void on_open(struct uapp *a) { g_app = a; rinfo_open(a); }

static void default_size(int *w, int *h) {
    *w = ugfx_char_w() * 130;
    *h = ugfx_char_h() * 42;
}

// --- from elsewhere: `retrolauncher FILE` (the File Manager's Open), --show, --details ----

// Asks the launcher -- the one open, or the one about to open -- to show
// `path`: a file it reads when it opens and whenever it gets the focus,
// since a second copy of it only raises the first (UAPP_SINGLE_INSTANCE).
static const char *show_file(void) {
    static char *f;
    if (!f && asprintf(&f, "%s/show", W16_STATE_DIR) < 0) f = 0;
    return f ? f : "/nonexistent";
}
#define SHOW_FILE show_file()
static void request_show(const char *path) {
    mkdir(W16_STATE_DIR, 0755);
    FILE *f = fopen(SHOW_FILE, "w");
    if (f) { fprintf(f, "%s\n", path); fclose(f); }
}

static void path_dir(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash) *(slash == out ? slash + 1 : slash) = 0;
}

// `path`'s folder in the launcher's list, added when it is not there; its index.
static int remember_folder(const char *path) {
    char dir[1024];
    path_dir(path, dir, sizeof dir);
    for (int i = 0; i < g_nfolders; i++)
        if (!strcmp(g_folders[i].path, dir)) return i;
    int i = folders_add(&g_folders, &g_nfolders, dir);
    if (i >= 0) {
        w16_folders_save(g_folders, g_nfolders);
        groups_follow();
    }
    return i;
}

// A pending --show: its folder listed and chosen, the program selected.
static void consume_show(void) {
    char *line = 0;
    size_t cap = 0;
    FILE *f = fopen(SHOW_FILE, "r");
    if (!f) return;
    ssize_t got = getline(&line, &cap, f);
    fclose(f);
    unlink(SHOW_FILE);
    if (got > 0) {
        line[strcspn(line, "\n")] = 0;
        // A program on a CD-ROM drive is shown under its drive, its folder not added.
        int k = -1, had = g_nfolders;
        for (int i = 0; i < g_nprog; i++)
            if (is_drive_id(g_prog[i].folder) && !strcmp(g_prog[i].path, line)) k = g_prog[i].folder;
        if (k < 0) k = remember_folder(line);
        if (k >= 0) {
            if (g_nfolders != had) folders_changed(k);
            struct prog *p = 0;
            for (int i = 0; i < g_nprog; i++)
                if (!strcmp(g_prog[i].path, line)) {
                    if (!g_prog[i].checked) check(&g_prog[i]);
                    else if (g_prog[i].stale) recheck(&g_prog[i]);   // shown by w16's answer as it is now
                    g_prog[i].shown = 1;
                    p = &g_prog[i];
                }
            if (p && g_filter != SYS_NONE && prog_sys(p) != g_filter) g_filter = SYS_NONE;
            g_system.selected = g_filter == SYS_DOS ? 1 : g_filter == SYS_WIN ? 2 : 0;
            uui_textbox_set_text(&g_search, "");
            build_sidebar();
            if (p) {
                show_page(p);
                if (open_to(prog_row(p))) build_sidebar();
                select_current();
                focus_list();
            } else {
                choose(k);
            }
            build_view();
            fill_page();
        }
    }
    free(line);
}

// `skip`: with the calls w16 lacks answered 0 (--skip-missing), this once.
static void run_from_elsewhere(const char *path, int skip) {
    int on_cd = 0;                               // shown under its drive: its folder is not added
    for (int i = 0; i < g_nprog && !on_cd; i++)
        on_cd = is_drive_id(g_prog[i].folder) && !strcmp(g_prog[i].path, path);
    if (g_def.add_folder && !on_cd) remember_folder(path);
    uapp_hand_over();
    char *args[] = { "w16", skip ? "--skip-missing" : (char *)path, skip ? (char *)path : 0, 0 };
    sys_spawn_argv(W16_BIN, args);
}

// `retrolauncher --details FILE`: the File Manager's rows for it (an X-Details
// command, base/uopen.h), "Label<tab>value".
static int details_main(const char *path) {
    static struct prog p;
    p.path = strdup(path);
    if (!p.path) return 1;
    check(&p);
    int missing = p.imports - p.has;
    if (p.dos) {
        printf("Program\t%s\n", !strcmp(str(p.foreign), "a DOS batch file") ? "DOS batch file" : "DOS program");
        printf("Runs\tYes, in a DOS window\n");
    } else if (!p.ok) {
        printf("Program\t%s\n", p.foreign ? p.foreign : "not one w16 can read");
        printf("Runs\tNo\n");
    } else {
        printf("Program\tWindows 3.x, %s\n", str(p.module));
        if (p.nneeds) printf("Runs\tNot yet: needs %s\n", p.needs[0]);
        else if (missing) printf("Runs\tPartly: %d call%s missing\n", missing, missing == 1 ? "" : "s");
        else if (p.partly) printf("Runs\tYes, %d stand-in%s\n", p.partly, p.partly == 1 ? "" : "s");
        else printf("Runs\tYes\n");
    }
    prog_free(&p);
    return 0;
}

static void card_done(void *ctx, const char *path, int kind, int act) {
    (void)ctx;
    (void)kind;
    if (act != ULAUNCH_ASK && uui_runask_always()) {
        static struct w16_prefs was;
        was = g_def;
        g_def.from_files = W16_FROM_RUN;
        uprefs_save(&w16_prefs_defaults, &g_def, &was);
        // ...and "Run, skipping them" asked never again is this program's own setting from now on.
        if (act == ULAUNCH_RUN_ALT) {
            static struct w16_prefs eff;
            w16_prefs_load(&eff, path);
            eff.missing = W16_MISSING_ZERO;
            w16_prefs_save_program(path, &eff, w16_prefs_overridden(path) | 1ull << W16K_MISSING);
        }
    }
    if (act == ULAUNCH_RUN || act == ULAUNCH_RUN_ALT) run_from_elsewhere(path, act == ULAUNCH_RUN_ALT);
    else if (act == ULAUNCH_SIDE1) { uapp_hand_over(); show_calls(path); }
    else if (act == ULAUNCH_SIDE2) {
        request_show(path);
        char *args[] = { "retrolauncher", 0 };
        uapp_hand_over();
        sys_spawn_argv("/bin/wm/apps/retrolauncher", args);
    }
}

// `retrolauncher FILE`: what the File Manager's Open does with a program, by the
// setting -- run it, or first the run card (ui/uui_runask.h) saying what
// w16 lacks of it, or what it is when it is no Windows 3.x program at all.
// -1 when the launcher's own window should open and show it.
static int open_from_elsewhere(const char *path) {
    static struct prog p;
    p.path = strdup(path);
    if (!p.path) return 1;
    check(&p);
    int missing = p.imports - p.has;
    if (p.dos) {                                 // nothing to warn of, and no folder for the Windows grid
        char *args[] = { "w16", (char *)path, 0 };
        uapp_hand_over();
        if (sys_spawn_argv(W16_BIN, args) >= 0) return 0;
        fprintf(stderr, "retrolauncher: cannot start %s for %s\n", W16_BIN, path);
        return 1;
    }
    if (p.ok && (g_def.from_files == W16_FROM_RUN || (g_def.from_files == W16_FROM_CHECK && !missing))) {
        run_from_elsewhere(path, 0);
        return 0;
    }
    if (p.ok && g_def.from_files == W16_FROM_SHOW) {
        request_show(path);
        return -1;
    }
    if (!ugfx_font_init()) return 2;
    static struct ulaunch_info info;
    info.kind = ULAUNCH_FOREIGN;
    info.runnable = 1;
    info.interp_found = p.ok;
    snprintf(info.app, sizeof info.app, "win16");
    if (!p.ok) {
        snprintf(info.what, sizeof info.what, "%s", p.foreign ? p.foreign : "a file w16 cannot read");
        snprintf(info.note, sizeof info.note, "w16 runs Windows 3.x programs only.");
    } else {
        snprintf(info.what, sizeof info.what, "a Windows 3.x program");
        if (missing)
            snprintf(info.note, sizeof info.note, "w16 lacks %d of the calls it uses, so it may stop partway.", missing);
        else
            snprintf(info.note, sizeof info.note, "w16 has every call it uses%s.", p.partly ? ", some as stand-ins" : "");
        int n = 0;
        // A DLL it cannot start without comes first: running it, w16 asks for the file.
        for (int i = 0; i < p.nneeds && n < ULAUNCH_HEAD_LINES; i++)
            snprintf(info.head[n++], sizeof info.head[0], "Needs %s (%s), which SaunaOS does not include",
                     p.needs[i], p.needs_what[i]);
        if (p.nmissing && n < ULAUNCH_HEAD_LINES - 1) {
            char list[ULAUNCH_HEAD_COLS + 1] = "";
            for (int i = 0; i < p.nmissing; i++)
                snprintf(list + strlen(list), sizeof list - strlen(list), "%s%s", i ? ", " : "", str(p.missing[i]));
            // A sample when there are more, and said to be one.
            if (missing > p.nmissing) {
                snprintf(info.head[n++], sizeof info.head[0], "Missing %d calls, among them: %s", missing, list);
                snprintf(info.head[n++], sizeof info.head[0], "...and %d more -- Show calls lists every one.",
                         missing - p.nmissing);
            } else {
                snprintf(info.head[n++], sizeof info.head[0], "Missing: %s", list);
            }
        }
        for (int i = 0; i < p.npart && n < ULAUNCH_HEAD_LINES; i++)
            snprintf(info.head[n++], sizeof info.head[0], "%s: %s", str(p.part[i].names), str(p.part[i].note));
        info.head_lines = n;
        snprintf(info.always, sizeof info.always, "Do not ask again");
        snprintf(info.side[0], sizeof info.side[0], "Show calls");
        snprintf(info.side[1], sizeof info.side[1], "Settings...");
        // Answering them 0 is offered while it is not already the program's way.
        static struct w16_prefs eff;
        w16_prefs_load(&eff, path);
        if (missing && eff.missing != W16_MISSING_ZERO) snprintf(info.run_alt, sizeof info.run_alt, "Run, skipping them");
    }
    struct uapp_desc d = { 0 };
    uui_runask_app_desc(&d, path, &info, card_done, 0);
    return uapp_run(&d);
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--calls")) return retro_calls_main(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "--details")) return details_main(argv[2]);
    uui_helptip_init(&g_help);
    w16_prefs_load(&g_def, 0);
    g_nfolders = w16_folders_load(&g_folders);
    for (int i = 0; i < g_nfolders; i++) rcat_norm(g_folders[i].cat);
    if (argc == 3 && !strcmp(argv[1], "--show")) request_show(argv[2]);
    else if (argc == 2 && argv[1][0] != '-') {   // the File Manager's Open
        int rc = open_from_elsewhere(argv[1]);
        if (rc >= 0) return rc;
    }
    if (!ugfx_font_init()) return 2;
    if (!options_load()) return uui_builder_run_error(g_ui);
    // HERE, not in on_open: uapp binds the rows' accel= as the window opens.
    uui_menubar_init(&g_menu, g_bar_rows, g_bar_n);
    uui_toolbar_init(&g_tb, tb_items, (int)(sizeof tb_items / sizeof tb_items[0]));
    g_tb.overflow = 1;
    g_tb.edgeless = 1;                       // the bar's edge runs under the search box too: on_draw()
    static const char *const SYSTEMS[] = { "All", "MS-DOS", "Windows 3.x" };
    uui_segmented_init(&g_system, SYSTEMS, 3, 0);
    g_system.snug = 1;
    g_tb.controls = g_bar_controls;
    g_tb.control_count = 1;
    uui_tree_init(&g_side, 0, 0, 0, 0, g_rows, 0);
    g_side.sel_style = UUI_SEL_ROUNDED;
    g_side.bar_overlay = 1;
    uui_tree_set_on_toggle(&g_side, side_toggled, 0);
    uui_tree_set_reorder(&g_side, side_drag_starts, side_can_insert, 0);
    uui_tree_set_row_drop(&g_side, side_can_drop_on);
    rcat_load();
    rconf_list_load("mains", &g_mains);
    rconf_list_load("favourites", &g_favs);
    for (size_t i = 0; i < sizeof g_widgets / sizeof g_widgets[0]; i++) if (g_widgets[i].id == ID_CARD) g_widgets[i].widget = rinfo_card();
    rinfo_init(BTN + ID_INFO_GO, BTN + ID_INFO_NO, POST_INFO);
    uui_para_init(&g_about, "");
    uui_grid_init(&g_grid, 0, 0);                // the cell's size is layout()'s, with the font
    g_grid.cell = tile;
    g_grid.click_opens = 1;
    uui_textbox_init(&g_search, "");
    g_search.placeholder = "Search programs";
    g_search.icon = "tb-find";
    uui_table_init(&g_table, 0, 0, 0, 0, COLS, COL_COUNT, table_cell, 0);
    uui_table_set_compare(&g_table, table_cmp);
    uui_table_set_icon(&g_table, table_icon);
    uui_table_set_dot(&g_table, table_dot);
    uui_table_set_columns_mode(&g_table, UUI_TABLE_COLS_COLUMN);
    load_state();
    g_system.selected = g_filter == SYS_DOS ? 1 : g_filter == SYS_WIN ? 2 : 0;
    set_ring_list();
    g_ring[RING_SEARCH] = (struct uui_focusable){ &g_search, &uui_textbox_focus_ops };
    g_ring[RING_SIDE] = (struct uui_focusable){ &g_side, &uui_tree_ops };
    uui_focus_init(&g_focus, g_ring, 4);
    g_focus.page = g_ring_page;
    focus_list();
    for (int i = 0; i < NSET; i++) uui_dropdown_init(&g_dd[i], 0, 0, 0, 0, g_dd_items[i], 1);
    uui_dropdown_init(&g_ddc, 0, 0, 0, 0, g_dc_items, 1);
    uui_dropdown_init(&g_dcd, 0, 0, 0, 0, g_cd_items, 1);
    uui_dropdown_init(&g_dcl, 0, 0, 0, 0, g_cdl_items, 1);
    for (int i = 0; i < NDOS; i++) uui_dropdown_init(&g_dos[i], 0, 0, 0, 0, g_dos_items[i], 1);
    static const char *const DRV_LABELS[] = { "Add drive...", "Change...", "Remove" };
    static const int DRV_CODES[] = { ID_DRV_ADD, ID_DRV_CHANGE, ID_DRV_REMOVE };
    static const char *const DRV_NAMES[] = { "drive-add", "drive-change", "drive-remove" };
    uui_listedit_init(&g_drives, DRIVE_COLS, 5, drive_cell, 0, ID_DRV_TABLE, "drive-table", DRV_LABELS, DRV_CODES,
                      DRV_NAMES, 3);
    g_drives.enabled = drive_enabled;
    g_drives.details = drive_details;
    static const char *const FOL_LABELS[] = { "Add...", "Change...", "Rename...", "Remove", "Move up", "Move down" };
    static const int FOL_CODES[] = { ID_FOL_ADD, ID_FOL_CHANGE, ID_FOL_RENAME, ID_FOL_REMOVE, ID_FOL_UP, ID_FOL_DOWN };
    static const char *const FOL_NAMES[] = { "folder-add", "folder-change", "folder-rename", "folder-remove",
                                             "folder-up", "folder-down" };
    uui_listedit_init(&g_ofolders, FOLDER_COLS, 3, folder_cell, 0, 0, "folder-table", FOL_LABELS, FOL_CODES,
                      FOL_NAMES, 6);
    g_ofolders.enabled = folder_enabled;
    retro_sounds_init();
    // The band is dark in every theme, so its buttons' colours are its own. Run's label leaves room for its triangle.
    uui_button_init(&g_run, 0, 0, 0, 0, "\xe2\x80\x83 Run", ugfx_rgb(0x2F, 0x8B, 0x4E), ugfx_rgb(255, 255, 255), BTN + ID_RUN);
    uui_button_init(&g_star, 0, 0, 0, 0, "Favourite", GEAR_BG, ugfx_rgb(255, 255, 255), BTN + ID_STAR);
    g_star.icon = "tb-star";
    uui_button_init(&g_gear, 0, 0, 0, 0, "Settings", GEAR_BG, ugfx_rgb(255, 255, 255), BTN + ID_GEAR);
    g_gear.icon = "tb-gear";
    uui_button_init(&g_dots, 0, 0, 0, 0, "More", ugfx_rgb(0x45, 0x48, 0x5C), ugfx_rgb(255, 255, 255), BTN + ID_DOTS);
    g_dots.icon = "tb-more";
    uui_button_init(&g_addfile, 0, 0, 0, 0, "Add file...", UUI_ROLE(accent), UUI_ROLE(accent_text), BTN + ID_ADDFILE);
    rpage_init(&g_rpage);
    g_rpage.items = g_page_items;
    g_rpage.nitems = NPAGE_ITEMS;
    g_rpage.help = &g_help;
    g_rpage.help_text = retro_setting_help;
    g_scroll_item[0] = (struct uui_item){ .ops = &rpage_ops, .widget = &g_rpage, .id = ID_PAGE, .flags = UUI_FILL_W };
    uui_scrollview_init(&g_scroll, &g_scroll_layout);
    uui_dialog_init(&g_tell);
    uui_infobar_init(&g_winbar, "win16", "Windows is not installed on drive C:.", "Install Windows...");
    windows_check(g_def.drive_c);
    retro_cache_load(g_def.drive_c);
    find_programs();
    cat_menu_follow();
    relist();
    g_side.top = 0;                              // chosen before the first layout: the tree had no height to scroll in
    build_view();
    fill_page();
    consume_show();

    struct uapp_desc desc = {
        .title        = "Retro Launcher",
        .app_id       = "retrolauncher",
        .on_size      = default_size,
        .flags        = UAPP_SINGLE_INSTANCE | UAPP_RESIZABLE,
        // From the font, as layout() is: the sidebar takes a third at most, a page's settings one column.
        .min_w        = ugfx_char_w() * 78,
        .min_h        = ugfx_char_h() * 20,
        .widgets      = g_widgets,
        .widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]),
        .tick_ms      = 50,
        .on_tick      = on_tick,
        .on_user      = on_user,
        .on_open      = on_open,
        .on_press     = on_press,
        .on_release   = on_release,
        .on_motion    = on_motion,
        .on_focus     = on_focus,
        .on_draw      = on_draw,
        .on_widget    = on_widget,
        .on_key       = on_key,
        .on_command   = on_command,
        .item_flags   = item_flags,
        .wants_key    = wants_key,
        .focus        = &g_focus,
    };
    int rc = uapp_run(&desc);
    rinfo_end();
    return rc;
}
