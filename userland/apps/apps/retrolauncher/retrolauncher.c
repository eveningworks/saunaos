// retrolauncher.c -- Retro Launcher: the Windows 3.x programs in a few folders,
// each with its own icon and how far w16 runs it, run with a double click
// and set up per program (docs/design/w16-design.md). The design is the
// "Win16 Programs launcher" canvas (its old name)'s L1 and S2: folders on the left,
// program tiles or a Details table (searched from the toolbar, sorted by a
// header or View > Sort by), a details panel with the program's own
// settings, and an Options window for the defaults (common/w16prefs.h, which w16 reads too).
//
// THIS APP NEVER PARSES A PROGRAM. A Windows executable is hostile input;
// `w16 --check` reads it inside w16's sandbox and answers in plain lines
// -- its name, what it imports that w16 lacks, its icon as pixels -- and
// that answer is all this reads. A folder is checked a few programs a
// tick, so a big one fills in rather than holding the window shut.
//
// DOS PROGRAMS TOO (DOS stage 5, docs/design/dos-design.md): the sidebar is split by system, Windows
// 3.x and MS-DOS, each with its own All and the folders that hold its programs (one folder list; a
// folder holding both shows under both); a DOS program's panel has its machine's settings -- speed,
// sound card, memory, EMS -- and what its last run used (dos.c).
//
// `retrolauncher FILE` runs that program and exits without a window: what the
// File Manager's Open does for an .exe (Handles= in its desktop entry).
// `retrolauncher --calls FILE` is the window listing what it imports
// (apps/apps/retrolauncher/calls.c), which the details panel's button opens.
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
#include "base/uconf.h"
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
#include "ui/uui_dropdown.h"
#include "ui/uui_filedialog.h"
#include "ui/uui_grid.h"
#include "ui/uui_listedit.h"
#include "ui/uui_menubar.h"
#include "ui/uui_ctxmenu.h"
#include "base/udrive.h"
#include "base/uiso.h"
#include "ui/uui_nameask.h"
#include "ui/uui_builder.h"
#include "ui/uui_prefs.h"
#include "ui/uui_runask.h"
#include "ui/uui_tree.h"
#include "ui/uui_helptip.h"
#include "ui/uui_stackbar.h"
#include "ui/uui_statusbar.h"
#include "ui/uui_focus.h"
#include "ui/uui_table.h"
#include "ui/uui_textbox.h"
#include "ui/uui_infobar.h"
#include "ui/uui_segmented.h"
#include "ui/uui_toolbar.h"
#include "common/w16prefs.h"
#include "apps/apps/retrolauncher/retrolauncher.h"
#include "base/udirs.h"

#define MISSING_SHOWN 3                      // the panel names this many; the window lists all

// A stand-in's note and the calls w16 answers that way: "CreateDC, Escape"
// share "no printer to draw on" when w16 says the same of both.
struct partly {
    char *names;
    char *note;
    char *key;            // the first call's "USER.121", for its Why?
    char *first;          // ...and its name
};

// Every string is allocated (prog_free()); `icon` is w16_icon()'s largest.
struct prog {
    char *path;
    char *name;                      // its description, else its file name
    char *title;                     // what its tile says: w16_short_title()
    char *custom;                    // the name given it (Program > Rename...), "" for none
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
    char *missing[MISSING_SHOWN];    // what the panel says: the name, else "USER.150"
    char *mkey[MISSING_SHOWN];       // ...and for its What?: "USER.150", its name, its kind
    char *mname[MISSING_SHOWN], *mkind[MISSING_SHOWN];
    int nmissing;
    uint32_t icon[32 * 32];
    int iw, ih;
    struct uimg small;               // the icon at a table row's height, made when first drawn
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
    int asking;                      // in the batch the worker is asking of w16 (ask_next())
};

static struct prog *g_prog;
static int g_nprog;
static int g_nasked;                         // programs asked of w16 since find_programs(): no answer kept
static int g_settle;                         // find_programs() ran: its `checked` line and cache save are owed
static int *g_view, g_nview;                 // the programs the sidebar's choice shows
static struct w16_prefs g_def;               // the defaults
static struct w16_folder *g_folders;         // the folders programs are listed from
static int g_nfolders;
static struct uapp *g_app;

enum { CMD_RUN = 1, CMD_PROPS, CMD_ADD, CMD_REMOVE, CMD_REFRESH, CMD_OPTIONS, CMD_EXIT, CMD_CALLS,
       CMD_CHANGE, CMD_RENAME, CMD_UP, CMD_DOWN, CMD_VIEW_ICONS, CMD_VIEW_DETAILS,
       CMD_SORT_ASC, CMD_SORT_DESC, CMD_INSTALL, CMD_RUN_TRACE, CMD_RUN_SKIP, CMD_PROMPT,
       CMD_PROG_RENAME, CMD_CATMENU, CMD_CAT_NONE, CMD_CAT_NEW, CMD_SUBCAT, CMD_MOVEMENU, CMD_MOVE_TOP,
       CMD_SORT0 /* + a column: nine of them */,
       CMD_CAT0 = 2000 /* + a category's index (cats.c): the Category menu */,
       CMD_MOVE0 = 1 << 24 /* + a category's index: the Move to menu */ };
enum { ID_MENU = 1, ID_TOOLBAR, ID_SIDEBAR, ID_GRID, ID_STATUS, ID_SCALE, ID_VERSION, ID_FRAME,
       ID_TRACE, ID_RUN, ID_CALLS, ID_METHOD, ID_FONTS, ID_OPT_FONTCARD, ID_DRIVEC,
       ID_DRV_ADD, ID_DRV_CHANGE, ID_DRV_REMOVE, ID_TABLE, ID_SEARCH,
       ID_FOL_ADD, ID_FOL_CHANGE, ID_FOL_RENAME, ID_FOL_REMOVE, ID_FOL_UP, ID_FOL_DOWN, ID_SOUNDS, ID_SOUND, ID_HELP, ID_COLORS,
       ID_WINBAR, ID_MISSING, ID_RUN_MORE, ID_RUNMENU, ID_INI, ID_DRV_TABLE, ID_DRV_TYPE, ID_DRV_LABEL,
       ID_CD, ID_CD_LETTER, ID_ADDFILE, ID_EFFECT, ID_DOS_SPEED, ID_DOS_CPU, ID_DOS_VIDEO, ID_DOS_SOUND, ID_DOS_3D, ID_DOS_MEMORY, ID_DOS_MANAGER, ID_DOS_FULL, ID_DOS_FIT, ID_DOS_LOCK, ID_JIT, ID_DOS_JIT, ID_PROMPT,
       ID_HELPTIP, ID_OPT_FX /* + UUI_CRTPICK_IDS */ };

static struct uui_menubar g_menu;
static struct uui_menubar g_runmenu;         // the split Run button's other ways to run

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
static struct uui_tree g_side;            // the folders: each system, its categories and folders
static struct uui_grid g_grid;
static struct uui_table g_table;             // the Details view of the same list
static struct uui_textbox g_search;
static struct uui_focus g_focus;
static struct uui_focusable g_ring[3];       // the list (grid or table), the search box, the folders
static struct uui_statusbar g_sb;
#define NSET 12                              // the per-program settings: SETTINGS below
static struct uui_dropdown g_dd[NSET];
static struct uui_dropdown g_ddc;            // its drive C:, a folder rather than a choice
static struct uui_dropdown g_dcd, g_dcl;     // its own CD, and the letter it is at
#define NDOS 11                              // a DOS program's machine: DOS_SETTINGS below
static struct uui_dropdown g_dos[NDOS];
static struct uui_button g_prompt;           // "Open DOS prompt here", a DOS program's footer
// RUN IS A SPLIT BUTTON, as Windows' and KDE's are: Run, and beside it a down arrow whose menu holds
// the other ways to run -- two uui_buttons side by side and a uui_menubar popup, no widget of its own.
static struct uui_button g_run, g_run_more;
static struct uui_button g_calls;            // "Missing calls...": the calls window
static struct uui_button g_ini;              // "Open in Notepad" or "Make one...": its INI file
static struct uui_button g_addfile;          // "Add file...": the DLL it cannot start without
static struct uui_filedialog g_chooser;      // ~20 KB: file scope
static int g_panel = 1;                      // the details panel is open
static int g_px, g_py, g_pw, g_ph;           // where it is
static char g_st_count[40], g_st_runs[40], g_st_need[48];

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
        free(p->missing[i]); free(p->mkey[i]); free(p->mname[i]); free(p->mkind[i]);
    }
    for (int i = 0; i < p->npart; i++) {
        free(p->part[i].names); free(p->part[i].note); free(p->part[i].key); free(p->part[i].first);
    }
    free(p->part);
    for (int i = 0; i < p->nneeds; i++) { free(p->needs[i]); free(p->needs_what[i]); }
    free(p->needs);
    free(p->needs_what);
    uimg_free(&p->small);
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
        p->part[i].key = strdup(line + 12);
        p->part[i].first = strdup(name);
        if (!p->part[i].names || !p->part[i].note || !p->part[i].key || !p->part[i].first) {
            free(p->part[i].names); free(p->part[i].note); free(p->part[i].key); free(p->part[i].first);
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
            if (p->nmissing < MISSING_SHOWN) {
                // "call missing USER.150 LoadMenu Menus": the name, else USER.150
                int i = p->nmissing++;
                char *imp = line + 13, *name = strchr(imp, ' ');
                char *end = name ? strchr(name + 1, ' ') : 0;
                p->missing[i] = p->mkey[i] = p->mname[i] = p->mkind[i] = 0;
                set_str(&p->mkind[i], end ? end + 1 : "");
                if (end) *end = 0;
                if (name) *name++ = 0;
                set_str(&p->mkey[i], imp);
                set_str(&p->mname[i], name ? name : "?");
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
    // A DOS program is called by its file -- unless w16 named it: Windows' own WIN.COM.
    p->windows = p->dos && described;
    if (!p->name || !p->name[0] || (p->dos && !described)) set_str(&p->name, file_name(p->path));
    // A tile is narrow: "Microsoft Windows Notepad Application (c)1990"
    // says "Notepad Application" there, and the panel keeps the whole name.
    free(p->title);
    p->title = p->windows ? strdup(p->name) : w16_short_title(p->name);   // the short title drops "Windows"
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
static int add_prog(const char *path, int folder) {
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
    return add_prog(path, *(const int *)ctx) ? 1 : -1;
}

static void find_programs(void) {
    for (int i = 0; i < g_nprog; i++) prog_free(&g_prog[i]);
    g_nprog = g_nasked = 0;
    g_settle = 1;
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
            more = path && add_prog(path, f);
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
    // until then, so its folder does not leave a section to come back.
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

// --- the sidebar: each system, its All, then the folders and drives holding its programs ----------
//
// ONE FOLDER LIST, TWO SECTIONS: a folder (or CD-ROM drive) is listed under MS-DOS when it holds DOS
// programs it offers, and under Windows 3.x when it holds Windows programs or no DOS ones. A DOS program in
// WINDOWS' OWN DIRECTORY (one holding WIN.COM or KRNL386.EXE) is Windows' helper -- EMM386, SMARTDRV, MSD --
// and is not offered unless it was asked for by name (--show); WIN.COM itself is offered, as Windows (w16
// names it), so that folder is listed under MS-DOS too. Not every DOS program beside a Windows one:
// Warcraft II's game sits beside its Win16 editor stub. The maintainer's picks: no system tag per folder;
// Windows' helpers out. A row's id is the folder's index (-1 All, DRIVE_ID0 + n a
// drive) under Windows 3.x, and the same plus DOS_ID0 under MS-DOS; the headings' are below -1.
#define DOS_ID0 (1 << 20)
enum { SYS_NONE = -1, SYS_WIN, SYS_DOS };
static int side_id(int sys, int base) { return sys == SYS_DOS ? base + DOS_ID0 : base; }
// A CATEGORY's row (the maintainer's C1: categories you make, each folder in one; nested since 2026-12-11)
// is CAT_ID0 plus its index in the category table (cats.c); selecting it lists every folder in it or below it.
#define CAT_ID0 (1 << 16)
static int is_cat_id(int base) { return base >= CAT_ID0 && base < CAT_ID0 + rcat_count(); }
static const char *folder_cat(int f) { return f >= 0 && f < g_nfolders && g_folders[f].cat ? g_folders[f].cat : ""; }
static const char *cat_of_id(int base) { return is_cat_id(base) ? rcat_path(base - CAT_ID0) : ""; }
// Is folder `f` in the category row `base` stands for, or below it?
static int in_cat(int f, int base) { return is_cat_id(base) && rcat_under(folder_cat(f), cat_of_id(base)); }
static int id_sys(int id) { return id >= DOS_ID0 - 1 ? SYS_DOS : SYS_WIN; }
static int id_base(int id) { return id >= DOS_ID0 - 1 ? id - DOS_ID0 : id; }

// Which section a program is listed in: DOS by its name or once w16 says so, Windows until checked,
// neither when it is some other program (a Win32 one).
static int prog_sys(const struct prog *p) { return p->dos ? SYS_DOS : !p->checked || p->ok ? SYS_WIN : SYS_NONE; }

static struct uui_tree_node *g_rows;         // each system's heading, All, then its categories, folders, drives
static unsigned char *g_side_in;             // per folder, then per drive: the sections it is listed in
enum { HAS_WIN = 1, HAS_DOS = 2 };           // side_holdings(): what a folder offers
enum { IN_WIN = 1, IN_DOS = 2 };             // ...and so where it is listed (side_listing())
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

// What a program is called in the lists: the name given it, else its title -- and when that is only its
// file name and another program's file has the same name (one player in each music disk's folder),
// its folder's name.
static const char *prog_title(const struct prog *p) {
    if (p->custom && p->custom[0]) return p->custom;
    const char *t = str(p->title);
    if (p->dup_file && !strcmp(t, file_name(p->path)) && folder_name(p->folder)[0]) return folder_name(p->folder);
    return t;
}

// The slot of g_side_in a program's folder or drive is.
static int prog_slot(const struct prog *p) { return is_drive_id(p->folder) ? g_nfolders + p->folder - DRIVE_ID0 : p->folder; }

// A program as the lists show it: a DOS helper in neither (side_holdings() says which are).
static int listed_sys(const struct prog *p) {
    int sys = prog_sys(p);
    return sys == SYS_DOS && p->helper ? SYS_NONE : sys;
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

// Which DOS programs are helpers (each prog's `helper`), and what each folder and drive offers, into `has`
// (g_nfolders + W16_DRIVES slots). An .EXE not yet checked counts for neither.
static void side_holdings(unsigned char *has) {
    memset(has, 0, (size_t)(g_nfolders + W16_DRIVES));
    for (int i = 0; i < g_nprog; i++) {
        struct prog *p = &g_prog[i];
        int slot = prog_slot(p), sys = p->checked || p->dos ? prog_sys(p) : SYS_NONE;
        p->helper = 0;
        for (int j = 0; sys == SYS_DOS && !p->shown && !p->windows && j < g_nprog && !p->helper; j++)
            p->helper = g_prog[j].folder == p->folder && same_dir(g_prog[j].path, p->path) && windows_own(g_prog[j].path);
        if (slot < 0 || slot >= g_nfolders + W16_DRIVES) continue;
        has[slot] |= sys == SYS_WIN ? HAS_WIN : sys == SYS_DOS && !p->helper ? HAS_DOS : 0;
    }
}

// The sections each folder and drive is listed in, into `in`: MS-DOS when it offers DOS programs,
// Windows 3.x when it offers Windows ones or no DOS ones. WHILE PROGRAMS ARE STILL BEING CHECKED
// (`keep`) a folder stays in every section it is already listed in and can only gain one -- each
// answer moved folders between the sections until the last came in.
static struct ask_job *g_job;
static int checks_pending(void) {
    if (g_job) return 1;
    for (int i = 0; i < g_nprog; i++)
        if (!g_prog[i].checked || g_prog[i].stale) return 1;
    return 0;
}
static void side_listing(unsigned char *in, int slots, int keep) {
    side_holdings(in);
    for (int k = 0; k < slots; k++) {
        int has = in[k];
        in[k] = (unsigned char)((has & HAS_DOS ? IN_DOS : 0) | (has & HAS_WIN || !(has & HAS_DOS) ? IN_WIN : 0));
        if (keep && g_side_in && g_side_slots == slots) in[k] |= g_side_in[k];
    }
}

static void cat_menu_follow(void);

// --- the categories in the sidebar: a tree of paths (cats.c) -------------------------------------------
//
// A folder's row is at its category path's depth, a category's at its parent's depth + 1; under a category
// come its folders and sub-categories in order of first appearance, then its empty sub-categories. A
// category is listed in a section when a folder listed there is in it or below it -- or, empty, where its
// parent is (an empty top-level one in both).

// A section's rows being built: build_sidebar_as()'s, for emit_level() and emit_cat().
struct side_build {
    int s, in, n;                            // the section, its IN_ bit, the rows so far
    const unsigned char *h;                  // each folder's and drive's sections
    unsigned char *done_f, *done_c, *shown;  // folders and categories placed; categories listed here
};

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
    int kids = 0;
    for (int j = 0; j < g_nfolders && !kids; j++) kids = (b->h[j] & b->in) && rcat_under(folder_cat(j), path);
    for (int k = c + 1; k < rcat_count() && !kids; k++) kids = rcat_parent(k) == c && b->shown[k];
    int closed = !kids || rcat_closed(b->s, path);   // an empty one looks closed: nothing is under it
    g_rows[b->n++] = (struct uui_tree_node){ .label = rcat_leaf(path), .depth = depth, .id = side_id(b->s, CAT_ID0 + c),
                                             .kind = closed ? UUI_TREE_CLOSED : UUI_TREE_OPEN };
    if (!closed) emit_level(b, c, depth + 1);
}

// The rows under category `p` (-1: the section's top level) at `depth`, and at the top the CD-ROM drives last.
static void emit_level(struct side_build *b, int p, int depth) {
    const char *path = p >= 0 ? rcat_path(p) : "";
    for (int j = 0; j < g_nfolders; j++) {
        if (b->done_f[j] || !(b->h[j] & b->in)) continue;
        if (!strcmp(folder_cat(j), path)) {
            b->done_f[j] = 1;
            g_rows[b->n++] = (struct uui_tree_node){ .label = folder_label(&g_folders[j]), .depth = depth,
                                                     .id = side_id(b->s, j) };
            continue;
        }
        int c = child_toward(p, folder_cat(j));
        if (c >= 0 && !b->done_c[c]) emit_cat(b, c, depth);
    }
    for (int c = p + 1; c < rcat_count(); c++)   // a child comes after its parent in the table
        if (rcat_parent(c) == p && b->shown[c] && !b->done_c[c]) emit_cat(b, c, depth);
    for (int d = 0; p < 0 && d < W16_DRIVES; d++)
        if (g_drive_name[d][0] && (b->h[g_nfolders + d] & b->in))
            g_rows[b->n++] = (struct uui_tree_node){ .label = g_drive_name[d], .id = side_id(b->s, DRIVE_ID0 + d) };
}

// Row `base` chosen in section `sys`, else the innermost category above it that has a row (a closed one hides
// what is below it). 0 when neither has.
static int select_shown(int sys, int base) {
    uui_tree_select_id(&g_side, side_id(sys, base));
    if (uui_tree_selected_id(&g_side) == side_id(sys, base)) return 1;
    int cat = is_cat_id(base);
    char *p = strdup(cat ? cat_of_id(base) : folder_cat(base));
    if (!p) return 0;
    if (cat) p[rcat_parent_len(p)] = 0;
    int done = 0;
    for (; p[0] && !done; p[rcat_parent_len(p)] = 0) {
        int c = rcat_find(p, strlen(p));
        if (c < 0) continue;
        uui_tree_select_id(&g_side, side_id(sys, CAT_ID0 + c));
        done = uui_tree_selected_id(&g_side) == side_id(sys, CAT_ID0 + c);
    }
    free(p);
    return done;
}

// Rebuilt whenever g_folders, the drives or what their programs are change: the labels point into them.
static void build_sidebar_as(int keep) {
    int slots = g_nfolders + W16_DRIVES;
    // The listing first: g_rows is the sidebar's, so it moves only when the rows are set from it at once.
    int was_sel = uui_tree_selected_id(&g_side);   // before g_rows moves: the tree reads it
    // A category chosen is held by its path: a new table may give it another index.
    char *was_cat = is_cat_id(id_base(was_sel)) ? strdup(cat_of_id(id_base(was_sel))) : 0;
    if (rcat_build(g_folders, g_nfolders)) {
        cat_menu_follow();
        if (was_cat) {
            int c = rcat_find(was_cat, strlen(was_cat));
            was_sel = side_id(id_sys(was_sel), c >= 0 ? CAT_ID0 + c : -1);
        }
    }
    free(was_cat);
    int nc = rcat_count();
    unsigned char *h = malloc((size_t)slots), *done = malloc((size_t)slots), *dc = malloc((size_t)nc + 1),
                  *shown = malloc((size_t)nc + 1);
    struct uui_tree_node *g = h && done && dc && shown
                            ? realloc(g_rows, sizeof *g_rows * (size_t)(2 * (2 + slots + nc))) : 0;
    if (!g) { free(h); free(done); free(dc); free(shown); g_side_slots = 0; return; }   // follows again next time
    side_listing(h, slots, keep);
    free(g_side_in);
    g_side_in = h;
    g_rows = g;
    g_side_slots = slots;
    int n = 0;
    static const struct { const char *heading, *icon, *all; int id; } SYS[] = {
        { "Windows 3.x", "win16", "All Windows programs", -2 },
        { "MS-DOS", "dosprompt", "All DOS programs", -3 },
    };
    for (int s = SYS_WIN; s <= SYS_DOS; s++) {
        int in = s == SYS_DOS ? IN_DOS : IN_WIN;
        g_rows[n++] = (struct uui_tree_node){ .label = SYS[s].heading, .kind = UUI_TREE_HEADER, .icon = SYS[s].icon,
                                              .id = SYS[s].id };
        g_rows[n++] = (struct uui_tree_node){ .label = SYS[s].all, .id = side_id(s, -1) };
        memset(done, 0, (size_t)slots);
        memset(dc, 0, (size_t)nc + 1);
        for (int c = 0; c < nc; c++) {           // parents first: an empty one is listed where its parent is
            shown[c] = 0;
            for (int j = 0; j < g_nfolders && !shown[c]; j++)
                shown[c] = (h[j] & in) && rcat_under(folder_cat(j), rcat_path(c));
            if (!shown[c] && rcat_vacant(c)) shown[c] = rcat_parent(c) < 0 || shown[rcat_parent(c)];
        }
        struct side_build b = { s, in, n, h, done, dc, shown };
        emit_level(&b, -1, 0);
        n = b.n;
    }
    free(done);
    free(dc);
    free(shown);
    uui_tree_set_nodes_keep(&g_side, g_rows, n);   // a rebuild under the checks keeps where it was scrolled
    // The choice again by its id (an index may now be another row); a row a closed category hides is
    // chosen through that category, anything gone through All.
    uui_tree_select_id(&g_side, was_sel);
    if (uui_tree_selected_id(&g_side) != was_sel && !select_shown(id_sys(was_sel), id_base(was_sel)))
        uui_tree_select_id(&g_side, side_id(id_sys(was_sel), -1));
    // The rows, for a test to read, when they changed: "Windows 3.x: All Windows programs, Samples; MS-DOS: ...",
    // a category as its full path and "/" -- "Games/", "Games/Shooters/" -- before what is in it.
    static char *was;
    size_t cap = 64;
    for (int i = 0; i < n; i++) cap += strlen(g_rows[i].label) + 3;
    for (int c = 0; c < nc; c++) cap += 2 * (strlen(rcat_path(c)) + 1);
    char *now = malloc(cap);
    if (!now) return;
    now[0] = 0;
    for (int i = 0; i < n; i++) {
        int head = g_rows[i].kind == UUI_TREE_HEADER, cat = is_cat_id(id_base(g_rows[i].id));
        size_t k = strlen(now);
        snprintf(now + k, cap - k, "%s%s%s%s", head ? (i ? "; " : "") : (g_rows[i - 1].kind == UUI_TREE_HEADER ? "" : ", "),
                 cat ? cat_of_id(id_base(g_rows[i].id)) : g_rows[i].label, cat ? "/" : "", head ? ": " : "");
    }
    if (!was || strcmp(was, now)) ulogf("retrolauncher: sidebar: %s\n", now);
    free(was);
    was = now;
}

static void build_view(void);
static void fill_panel(void);
static void log_list(const char *why);

// A category's arrow: open or closed, kept, and the rows again.
static void cat_toggled(void *ctx, int id, int expand) {
    (void)ctx;
    int base = id_base(id);
    if (!is_cat_id(base)) return;
    int was = uui_tree_selected_id(&g_side);
    rcat_set_closed(id_sys(id), cat_of_id(base), !expand);
    build_sidebar_as(0);
    if (uui_tree_selected_id(&g_side) != was) {   // a folder closed away: its category is the choice now
        build_view();
        fill_panel();
        log_list("folder");
    }
    if (g_app) uapp_redraw(g_app);
}

static void build_sidebar(void) { build_sidebar_as(0); }

// The checks found what some program is: the sidebar again when a folder's sections changed -- only
// gaining sections while more answers are to come (side_listing()).
static void sidebar_follow(void) {
    int keep = checks_pending();
    if (g_side_slots != g_nfolders + W16_DRIVES) { build_sidebar_as(keep); return; }
    unsigned char *now = malloc((size_t)g_side_slots);
    if (!now) return;
    side_listing(now, g_side_slots, keep);
    if (memcmp(now, g_side_in, (size_t)g_side_slots)) build_sidebar_as(keep);
    free(now);
}

// The section shown (Windows 3.x or MS-DOS), from the sidebar's choice.
static int cur_sys(void) { return id_sys(uui_tree_selected_id(&g_side)); }

// Every closed category above row `base` -- a folder's own category too -- opened in section `at`; 1 if any was.
static int open_to(int at, int base) {
    int cat = is_cat_id(base), opened = 0;
    char *p = strdup(cat ? cat_of_id(base) : folder_cat(base));
    if (!p) return 0;
    if (cat) p[rcat_parent_len(p)] = 0;
    for (; p[0]; p[rcat_parent_len(p)] = 0)
        if (rcat_closed(at, p)) {
            rcat_set_closed(at, p, 0);
            opened = 1;
        }
    free(p);
    return opened;
}

// Row `base` (a folder or a category) chosen in section `sys`, else in the other one when a folder is listed
// only there; the closed categories above it open.
static void select_folder_in(int sys, int base) {
    for (int t = 0; t < 2; t++) {
        int at = t ? !sys : sys, in = at == SYS_DOS ? IN_DOS : IN_WIN;
        if (is_cat_id(base) || (base >= 0 && base < g_side_slots && (g_side_in[base] & in))) {
            if (open_to(at, base)) build_sidebar_as(0);
            break;
        }
    }
    uui_tree_select_id(&g_side, side_id(sys, base));
    if (uui_tree_selected_id(&g_side) != side_id(sys, base)) uui_tree_select_id(&g_side, side_id(!sys, base));
}

static void select_folder(int base) { select_folder_in(cur_sys(), base); }

// --- the order, the search, and the list's two views --------------------------------
//
// ONE LIST, TWO VIEWS: g_view is the programs the folder choice and the search
// let through, in the order g_sort says, and the icon grid and the Details table
// both show it -- their selections are the same index, kept equal by sync_sel().

// The Details view's columns; the Sort by menu and a header click name the same nine. Calls
// and Stand-ins start hidden: with the panel open, a 1280-wide window has room for four.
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

// The tile's second line, and the Status column.
static void status_text(const struct prog *p, char *st, size_t cap) {
    int missing = p->imports - p->has;
    if (!p->checked) snprintf(st, cap, "Checking...");
    else if (p->nneeds) snprintf(st, cap, "%d file%s missing", p->nneeds, p->nneeds == 1 ? "" : "s");
    else if (p->last == 2) snprintf(st, cap, "Stopped last time");
    else if (p->dos && !p->last) snprintf(st, cap, "Not run yet");
    else if (p->dos && !p->has_exit && !p->nused) snprintf(st, cap, "Ran last time");   // a record from before
    else if (p->dos) retro_dos_summary(p->used, p->nused, st, cap);   // "VGA \xb7 Sound Blaster"
    else if (missing) snprintf(st, cap, p->last == 1 ? "Ran last time" : "%d missing", missing);
    else if (p->partly) snprintf(st, cap, "Runs \xb7 %d partly", p->partly);
    else snprintf(st, cap, "Runs");
}

static void when_text(const struct prog *p, char *out, size_t cap) {
    out[0] = 0;
    if (!p->last) { snprintf(out, cap, "Never"); return; }
    time_t tt = (time_t)p->last_when;
    struct tm *tm = localtime(&tt);
    if (tm) strftime(out, cap, "%Y-%m-%d %H:%M", tm);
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

static int ci_has(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

// The search matches what a person might type for a program: its name on the tile,
// its description, its file name, its module.
static int matches(const struct prog *p, const char *q) {
    return !q[0] || ci_has(prog_title(p), q) || ci_has(str(p->title), q) || ci_has(str(p->name), q) || ci_has(file_name(p->path), q) ||
           ci_has(str(p->module), q);
}

static int cur_index(void) { return g_details ? g_table.selected : g_grid.selected; }

static struct prog *cur(void) {
    int i = cur_index();
    return i >= 0 && i < g_nview ? &g_prog[g_view[i]] : 0;
}

static void select_row(int i) { g_grid.selected = g_table.selected = i; }

// Run can start it: a Windows 3.x program w16 read, or a DOS one, with no file it cannot start without.
static int runnable(const struct prog *p) { return p && (p->ok || (p->dos && p->checked)) && !p->nneeds; }

// Whichever view was just used moved the selection; the other follows.
static void sync_sel(void) {
    if (g_details) g_grid.selected = g_table.selected;
    else g_table.selected = g_grid.selected;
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
static void build_view_keep(const char *keep) {
    int id = uui_tree_selected_id(&g_side), sys = id_sys(id), want = id_base(id), old = cur_index();
    const char *q = uui_textbox_text(&g_search);
    g_search.placeholder = sys == SYS_DOS ? "Search DOS programs" : "Search Windows programs";
    g_nview = g_nfolder_progs = 0;
    for (int i = 0; i < g_nprog; i++)
        if ((want < 0 || g_prog[i].folder == want || in_cat(g_prog[i].folder, want)) && listed_sys(&g_prog[i]) == sys) {
            g_nfolder_progs++;
            if (matches(&g_prog[i], q)) g_view[g_nview++] = i;
        }
    qsort(g_view, (size_t)g_nview, sizeof *g_view, view_cmp);
    snprintf(g_applied, sizeof g_applied, "%s", q);
    uui_grid_set(&g_grid, g_nview, g_grid.cell, 0);
    apply_sort();
    uui_table_set_rows(&g_table, g_nview);
    int at = -1;
    for (int i = 0; keep && i < g_nview; i++)
        if (!strcmp(g_prog[g_view[i]].path, keep)) at = i;
    if (at < 0) at = q[0] ? (g_nview ? 0 : -1) : old >= g_nview ? g_nview - 1 : old;
    select_row(at);
}

static void build_view(void) {
    const struct prog *p = cur();
    build_view_keep(p ? p->path : 0);
}

static void log_list(const char *why);

// The search box changed under a key: list again for what it says now.
static int query_changed(void) {
    if (!strcmp(uui_textbox_text(&g_search), g_applied)) return 0;
    build_view();
    log_list("search");
    return 1;
}

// What a person's change did to the list, for the log a test reads (not every rebuild: the
// folder is still being checked then).
static void log_list(const char *why) {
    char line[360];
    const struct prog *sel = cur();
    int n = snprintf(line, sizeof line, "%s: %s by %s %s, %d of %d programs, selected %s", why,
                     g_details ? "details" : "icons", COLS[g_sort].id, g_sort_desc ? "descending" : "ascending",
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
    uui_table_take_layout_changed(&g_table);
}

enum { RING_LIST, RING_SEARCH, RING_SIDE };

static void set_ring_list(void) {
    g_ring[RING_LIST] = g_details ? (struct uui_focusable){ &g_table, &uui_table_ops }
                                  : (struct uui_focusable){ &g_grid, &uui_grid_ops };
}

// Icons or Details: the selection comes along, and the keyboard stays with the list.
static void set_details(int details) {
    if (details == g_details) return;
    int sel = cur_index();
    uui_focus_set(&g_focus, -1);
    g_details = details;
    set_ring_list();
    select_row(sel);
    uui_focus_set(&g_focus, RING_LIST);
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
static const struct uimg *table_icon(void *ctx, int row, int px) {
    (void)ctx;
    struct prog *p = &g_prog[g_view[row]];
    if (p->dos) return icon_get(retro_dos_icon(p->path), px);
    if (!p->iw) return icon_get("win16", px);
    if (p->small.h != px) {
        uimg_free(&p->small);
        struct uimg src = { .w = p->iw, .h = p->ih, .px = p->icon, .has_alpha = 1 };
        if (uimg_scale(&src, px, px, &p->small) < 0) return 0;
        p->small.has_alpha = 1;
    }
    return &p->small;
}

static uint32_t table_dot(void *ctx, int row, int col) {
    (void)ctx;
    return col == COL_STATUS ? badge_of(&g_prog[g_view[row]]) : 0;
}

// --- the program's own settings, in the panel ------------------------------------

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
    // SETTINGS' (save_panel()), so this one is what a DOS program keeps.
    { "Translate code",  JIT_NAMES,       JIT_NAMES,       2,                   W16K_JIT,
      offsetof(struct w16_prefs, jit) },
    { "Video card",      w16_dos_video_names, w16_dos_video_names, W16_DOS_VIDEO_COUNT, W16K_DOS_VIDEO,
      offsetof(struct w16_prefs, dos_video) },
    { "Sound card",      w16_dos_sound_names, w16_dos_sound_names, W16_DOS_SOUND_COUNT, W16K_DOS_SOUND,
      offsetof(struct w16_prefs, dos_sound) },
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
    char *path = p->path;
    int folder = p->folder, bad = p->bad_copy, shown = p->shown;
    p->path = 0;
    prog_free(p);
    p->path = path;
    p->folder = folder;
    p->bad_copy = bad;
    p->shown = shown;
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
enum { POST_ASKED = 1 };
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

// What a DOS program's disc holds, read as the panel is filled: its label, and a sheet's music.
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
// GetPrivateProfileString looks for a file named without a path. Found without case, as DOS found it;
// its first lines shown. Worked out when the panel is filled, not as it paints.
static char g_ini_dos[24];                   // "C:\WINDOWS\FAULT.INI"
static char g_ini_host[W16_PATH_MAX + 48];   // where it is, or where Make one... puts it
static char g_ini_head[120];                 // "2 lines -- [Directory] Data=D:"
static int g_ini_found;
static int g_cur_skips;                      // the program's own setting answers missing calls 0

static void find_ini(const struct prog *p, const char *drive_c) {
    g_ini_found = 0;
    g_ini_head[0] = 0;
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
    if (!g_ini_found) return;
    FILE *f = fopen(g_ini_host, "r");
    if (!f) return;
    char *line = 0, head[100] = "";
    size_t cap = 0;
    int lines = 0;
    while (getline(&line, &cap, f) > 0) {
        line[strcspn(line, "\r\n")] = 0;
        lines++;
        size_t h = strlen(head);
        if (line[0] && h < sizeof head - 1) snprintf(head + h, sizeof head - h, "%s%s", h ? " " : "", line);
    }
    free(line);
    fclose(f);
    snprintf(g_ini_head, sizeof g_ini_head, "%d line%s%s%s", lines, lines == 1 ? "" : "s", head[0] ? " -- " : "", head);
}

static void fill_panel(void) {
    struct prog *p = cur();
    uint64_t mask = p ? w16_prefs_overridden(p->path) : 0;
    static struct w16_prefs eff, dflt;
    w16_prefs_load(&eff, p ? p->path : 0);
    dflt = g_def;                                // "Default (...)": the defaults as this program has them
    w16_prefs_program_defaults(&dflt, p ? p->path : 0);
    g_cur_skips = eff.missing == W16_MISSING_ZERO;
    if (p && p->ok) find_ini(p, eff.drive_c);
    g_ini.label = g_ini_found ? "Open in Notepad" : "Make one...";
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

static void save_panel(void) {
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

static const struct prog *g_pick_prog;       // whose drive C: the chooser is for
static void prog_drive_c(const char *path) {
    for (int i = 0; i < g_nprog; i++)
        if (&g_prog[i] == g_pick_prog) set_prog_drive_c(g_pick_prog, path);
    fill_panel();
}

static void pick_folder(int why, int row, const char *title, const char *start);
static void pick_image(int why, int row, const char *title, const char *start);

// The panel's Its CD list, or its letter, changed.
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
    fill_panel();
}

// The panel's Drive C: list changed.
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
    fill_panel();
}

// --- actions --------------------------------------------------------------------

// `how`: RUN_PLAIN, or with a trace to its own .trace file, or with missing calls answered 0 (w16's
// --trace and --skip-missing) -- this once, whatever its settings say.
enum { RUN_PLAIN, RUN_TRACE, RUN_SKIP };
static void run_as(const char *path, int how) {
    if (!path) return;
    static const char *const HOW[] = { "", " with trace", " skipping missing calls" };
    ulogf("retrolauncher: run %s%s\n", file_name(path), HOW[how]);
    char trace[W16_PROG_PATH];
    char *args[5] = { "w16", 0 };
    int n = 1;
    if (how == RUN_TRACE) {
        mkdir(W16_STATE_DIR, 0755);
        w16_trace_path(path, trace, sizeof trace);
        args[n++] = "--trace";
        args[n++] = trace;
    } else if (how == RUN_SKIP) {
        args[n++] = "--skip-missing";
    }
    args[n++] = (char *)path;
    args[n] = 0;
    int pid = sys_spawn_argv(W16_BIN, args);
    if (pid > 0 && g_app) uapp_track_child(g_app, pid);
}

static void run(const char *path) { run_as(path, RUN_PLAIN); }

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

// The launcher's folders changed: saved, and everything shown from them redone.
static void folders_changed(int select) {
    w16_folders_save(g_folders, g_nfolders);
    groups_follow();
    find_programs();
    build_sidebar();
    select_folder(select);
    build_view();
    fill_panel();
}

// Which folder a Folder command is for: the one right-clicked, else the
// sidebar's choice (-1 for All programs).
static int g_ctx_folder = -1;
static int g_ctx_sys;                        // ...its row's section
static int target_folder(void) { return g_ctx_folder >= 0 ? g_ctx_folder : id_base(uui_tree_selected_id(&g_side)); }

// --- choosing a folder, for whichever asked ----------------------------------------

enum pick { PICK_ADD, PICK_CHANGE, PICK_OPT_ADD, PICK_OPT_CHANGE, PICK_DRIVE_ADD, PICK_DRIVE_CHANGE, PICK_PROG_C,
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
    for (int i = 0; i < p->nneeds; i++) p->bad_copy |= !strcasecmp(p->needs[i], need);
    ulogf("retrolauncher: needs %s: %d%s\n", file_name(p->path), p->nneeds, p->bad_copy ? ", the copy unusable" : "");
    fill_panel();
}

static void chosen(void *ctx, const char *path) {
    (void)ctx;
    if (!path) return;
    switch (g_pick) {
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
        fill_panel();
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
static int g_ask_sys;                        // the section a category's row was in

// Category path `parent`/`name` (`name` alone at the top), allocated.
static char *cat_join(const char *parent, size_t plen, const char *name) {
    char *out = 0;
    if (asprintf(&out, "%.*s%s%s", (int)plen, parent, plen ? "/" : "", name) < 0) out = 0;
    return out;
}

// Category `path` chosen in section `sys`, the closed ones above it opened, and listed.
static void show_cat(int sys, const char *path) {
    int c = rcat_find(path, strlen(path));
    select_folder_in(sys, c >= 0 ? CAT_ID0 + c : -1);
    build_view();
    fill_panel();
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
            set_owned(&g_folders[g_pick_row].name, name);
            folders_changed(g_pick_row);
        }
        break;
    case ASK_CAT_RENAME: {                       // its own name: the path's last part
        char *to = g_ask_path && name[0] ? cat_join(g_ask_path, rcat_parent_len(g_ask_path), name) : 0;
        if (to && strcmp(to, g_ask_path)) {
            rcat_move(g_folders, g_nfolders, g_ask_path, to);
            folders_changed(-1);
            show_cat(g_ask_sys, to);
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
            show_cat(g_ask_sys, to);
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
                build_view();
                fill_panel();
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
    uui_nameask_open(&g_ask, g_app, "Rename folder", "Shown in the list as (empty: the folder's own name)",
                     folder_label(f), "Rename", name_check, renamed, 0);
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

// retrolauncher.ui's `options #options`, its rows bound to w16prefs.c's
// table; the font card, the sound table, the two lists and the Screen
// effect page are the program's. Read at start, so a mistake in it is
// the error window then.
static struct uui_builder *g_ui;
static const struct uui_builder_name OPT_NAMES[] = {
    { "fontcard", ID_OPT_FONTCARD }, { "sound-table", ID_SOUNDS }, { "drive-type", ID_DRV_TYPE },
    { "drive-label", ID_DRV_LABEL },
};

static void give(const char *name, const struct uui_widget_ops *ops, void *widget) {
    struct uui_item *it = uui_builder_item(g_ui, "options", name);
    if (it) {
        it->ops = ops;
        it->widget = widget;
    }
}

static int options_load(void) {
    static const struct uui_builder_prefs TABLES[] = { { &w16_prefs_defaults, 0 } };
    g_ui = uui_builder_load("retrolauncher", OPT_NAMES, (int)(sizeof OPT_NAMES / sizeof OPT_NAMES[0]));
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
// or ONTO a category's row (open or closed): in it, at its end. A category takes everything below it along, its
// folders as one block, and never goes into itself or below itself. The list's order is the folders' order in
// win16.conf. A row's id says what it is; -1 is both All Windows programs and "no row" at an end of a gap, told
// apart by the row on its other side.
//
// WHICH CATEGORY A GAP IS IN: under a row deeper than the one below the gap -- the last row of an open category,
// however nested -- it is the end of that row's category (the innermost open one); otherwise it is just before
// the lower row, in that row's category.
enum { ROW_NONE, ROW_HEAD, ROW_ALL, ROW_FOLDER, ROW_CAT, ROW_DRIVE };

static int row_kind(int id) {
    if (id == -2 || id == -3) return ROW_HEAD;
    int base = id_base(id);
    if (base == -1) return ROW_ALL;
    if (base >= 0 && base < g_nfolders) return ROW_FOLDER;
    if (is_cat_id(base)) return ROW_CAT;
    return is_drive_id(base) ? ROW_DRIVE : ROW_NONE;
}

static int side_can_drag(void *ctx, int id) {
    (void)ctx;
    return row_kind(id) == ROW_FOLDER || row_kind(id) == ROW_CAT;
}

// The category a folder's or a category's row is in (-1 the top), and the row's depth.
static int row_parent(int id) {
    int b = id_base(id);
    if (row_kind(id) == ROW_CAT) return rcat_parent(b - CAT_ID0);
    const char *c = folder_cat(b);
    return row_kind(id) == ROW_FOLDER && c[0] ? rcat_find(c, strlen(c)) : -1;
}

static int row_depth(int id) {
    for (int i = 0; i < g_side.count; i++)
        if (g_rows[i].id == id) return g_rows[i].kind == UUI_TREE_HEADER ? 0 : g_rows[i].depth;
    return 0;
}

// The list position after category `c`'s folders -- the folder to go before, -1 the end. An empty category's
// is the one it is in's; the top's is the end.
// Is folder j listed in section `sys` (any section when sys < 0)?
static int shown_in(int j, int sys) {
    return sys < 0 || (j < g_side_slots && (g_side_in[j] & (sys == SYS_DOS ? IN_DOS : IN_WIN)));
}

// A gap counts only the folders its SECTION lists: a category's row there sits at its first folder listed
// there, and a folder only the other section lists is no landmark for where a drop shows.
static int cat_end_in(int c, int sys) {
    for (; c >= 0; c = rcat_parent(c))
        for (int j = g_nfolders - 1; j >= 0; j--)
            if (shown_in(j, sys) && rcat_under(folder_cat(j), rcat_path(c))) return j + 1 < g_nfolders ? j + 1 : -1;
    return -1;
}
static int cat_end(int c) { return cat_end_in(c, -1); }

// The list position just after row `id` (a folder, or a category's block)...
static int after_row(int id) {
    int k = row_kind(id), b = id_base(id);
    if (k == ROW_FOLDER) return b + 1 < g_nfolders ? b + 1 : -1;
    if (k == ROW_CAT) return cat_end_in(b - CAT_ID0, id_sys(id));
    return k == ROW_ALL && g_nfolders ? 0 : -1;
}

// ...and just before it: -2 when no folder is there to go before (an empty category, a drive, a heading).
static int before_row(int id) {
    int k = row_kind(id), b = id_base(id), sys = id_sys(id);
    if (k == ROW_FOLDER) return b;
    for (int j = 0; k == ROW_CAT && j < g_nfolders; j++)
        if (shown_in(j, sys) && rcat_under(folder_cat(j), cat_of_id(b))) return j;
    return -2;
}

// Where a gap puts what is dropped: before folder *at (-1: the list's end), in category *into (-1 none).
// 0 when the gap is no place for `from`.
static int gap_place(int from, int after, int before, int *at, int *into) {
    int sys = id_sys(from);
    // The gap above the Windows heading, after a heading or between drives: not a place. -1 above is All Windows
    // programs unless the heading is below it.
    if (row_kind(after) == ROW_HEAD || row_kind(after) == ROW_DRIVE || (after == -1 && before == -2)) return 0;
    if (after != -1 && id_sys(after) != sys) return 0;
    if (before != -1 && row_kind(before) != ROW_HEAD && id_sys(before) != sys) return 0;
    if (after == -1 && sys != SYS_WIN) return 0;
    int ka = row_kind(after), kb = row_kind(before);
    int da = ka == ROW_FOLDER || ka == ROW_CAT ? row_depth(after) : 0;
    int db = kb == ROW_FOLDER || kb == ROW_CAT ? row_depth(before) : 0;
    if (da > db) {                                       // under an open category's last row: at its end
        *into = row_parent(after);
        *at = after_row(after);
    } else {                                             // before the lower row, in its category
        *into = kb == ROW_FOLDER || kb == ROW_CAT ? row_parent(before) : -1;
        *at = before_row(before);
        if (*at == -2) *at = after_row(after);
    }
    // A category never goes into itself or below itself, nor onto another of its name.
    if (row_kind(from) != ROW_CAT) return 1;
    const char *c = cat_of_id(id_base(from));
    return (*into < 0 || !rcat_under(rcat_path(*into), c)) && !cat_clash(c, *into);
}

static int side_can_insert(void *ctx, int from, int after, int before) {
    (void)ctx;
    int at, into;
    return side_can_drag(0, from) && gap_place(from, after, before, &at, &into);
}

// A folder or a category onto a category's row in its own section: in it -- a category not into itself or
// anything below it.
static int side_can_drop_on(void *ctx, int from, int onto) {
    (void)ctx;
    if (row_kind(onto) != ROW_CAT || id_sys(from) != id_sys(onto)) return 0;
    if (row_kind(from) == ROW_FOLDER) return 1;
    const char *c = cat_of_id(id_base(from));
    return row_kind(from) == ROW_CAT && !rcat_under(cat_of_id(id_base(onto)), c) &&
           !cat_clash(c, id_base(onto) - CAT_ID0);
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
// before folder `at` (-1 the end) -- and chosen in section `sys` (through a closed category it went into). Drag
// and Move to; nothing when `into` is it or below it.
static void cat_place(int sys, const char *from_path, int into, int at) {
    const char *in = into >= 0 ? rcat_path(into) : "";
    char *from = strdup(from_path), *to = from ? cat_join(in, strlen(in), rcat_leaf(from)) : 0;
    int *mv = malloc(sizeof *mv * (size_t)(g_nfolders ? g_nfolders : 1)), n = 0;
    if (from && to && mv && !rcat_under(in, from)) {
        for (int j = 0; j < g_nfolders; j++)
            if (rcat_under(folder_cat(j), from)) mv[n++] = j;
        if (n) folders_place(mv, n, at, 0);
        if (strcmp(from, to)) rcat_move(g_folders, g_nfolders, from, to);
        ulogf("retrolauncher: moved category %s to %s\n", from, to);
        folders_changed(-1);
        int c = rcat_find(to, strlen(to));
        if (c >= 0 && select_shown(sys, CAT_ID0 + c)) {
            build_view();
            fill_panel();
        }
    }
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
        into = id_base(onto) - CAT_ID0;
        at = cat_end(into);                              // at its end
    }
    int sys = id_sys(from), b = id_base(from);
    if (row_kind(from) == ROW_CAT) {
        cat_place(sys, cat_of_id(b), into, at);
        return;
    }
    // A folder, chosen where it went in the section it was dragged in -- through a closed category it went into.
    char *cat = strdup(into >= 0 ? rcat_path(into) : "");
    int to = cat ? folders_place(&b, 1, at, cat) : -1;
    if (to >= 0) {
        ulogf("retrolauncher: dropped folder %s in %s\n", folder_label(&g_folders[to]), cat[0] ? cat : "none");
        folders_changed(-1);
        if (select_shown(sys, to)) {
            build_view();
            fill_panel();
        }
    }
    free(cat);
}

// Which section a Folder command's row is in: the one right-clicked, else the sidebar's choice.
static int target_sys(void) { return g_ctx_folder >= 0 ? g_ctx_sys : cur_sys(); }

// The Folder menu's commands on the folder (or category) they are for -- target_folder().
static void folder_command(int cmd) {
    int f = target_folder(), folder = f >= 0 && f < g_nfolders;   // All, a drive or a category is none
    int cat = is_cat_id(f);
    switch (cmd) {
    case CMD_CHANGE: if (folder) pick_folder(PICK_CHANGE, f, "Choose the folder", g_folders[f].path); break;
    case CMD_RENAME:
        if (folder) rename_folder(0, f);
        else if (cat) { g_ask_sys = target_sys(); ask_name(ASK_CAT_RENAME, -1, cat_of_id(f)); }
        break;
    case CMD_SUBCAT: if (cat) { g_ask_sys = target_sys(); ask_name(ASK_CAT_SUB, -1, cat_of_id(f)); } break;
    case CMD_UP: case CMD_DOWN: {
        int j = sibling(f, cmd == CMD_UP ? -1 : 1);
        if (j >= 0) folders_changed(folders_move(g_folders, g_nfolders, f, j - f));
        break;
    }
    case CMD_CAT_NEW: if (folder) ask_name(ASK_CAT_NEW, f, 0); break;
    case CMD_REMOVE:
        if (!folder) break;
        folders_remove(g_folders, &g_nfolders, f);
        folders_changed(-1);
        break;
    case CMD_MOVE_TOP:                           // where it is already: nothing moves
        if (cat && rcat_parent(f - CAT_ID0) >= 0 && !cat_clash(cat_of_id(f), -1)) cat_place(target_sys(), cat_of_id(f), -1, -1);
        break;
    default:
        if (folder && (cmd == CMD_CAT_NONE || (cmd >= CMD_CAT0 && cmd < CMD_CAT0 + rcat_count()))) {
            set_owned(&g_folders[f].cat, cmd == CMD_CAT_NONE ? "" : rcat_path(cmd - CMD_CAT0));
            folders_changed(f);
        } else if (cat && cmd >= CMD_MOVE0 && cmd < CMD_MOVE0 + rcat_count()) {   // Move to: at the category's end
            int to = cmd - CMD_MOVE0;
            if (rcat_parent(f - CAT_ID0) != to && !cat_clash(cat_of_id(f), to))
                cat_place(target_sys(), cat_of_id(f), to, cat_end(to));
        }
        break;
    }
}

static void command(struct uapp *a, int cmd) {
    struct prog *p = cur();
    switch (cmd) {
    case CMD_RUN:     if (runnable(p)) run(p->path); break;
    case CMD_RUN_TRACE: if (p && p->ok && !p->nneeds) run_as(p->path, RUN_TRACE); break;
    case CMD_RUN_SKIP:  if (p && p->ok && !p->nneeds) run_as(p->path, RUN_SKIP); break;
    case CMD_PROMPT:  if (p && p->dos) open_prompt(p); break;
    case CMD_CALLS:   if (p && p->ok) show_calls(p->path); break;
    case CMD_PROPS:   g_panel = !g_panel; break;
    case CMD_VIEW_ICONS: case CMD_VIEW_DETAILS: set_details(cmd == CMD_VIEW_DETAILS); break;
    case CMD_SORT_ASC: case CMD_SORT_DESC: g_sort_desc = cmd == CMD_SORT_DESC; build_view(); save_state(); log_list("sort"); break;
    case CMD_ADD:    pick_folder(PICK_ADD, -1, "Add a folder of programs", udir_home()); break;
    case CMD_PROG_RENAME: if (p) ask_name(ASK_PROG, -1, p->path); break;
    case CMD_REFRESH: {
        char *keep = p ? strdup(p->path) : 0;
        find_programs();
        build_sidebar();                         // a CD-ROM drive's row comes and goes with its folder
        build_view_keep(keep);
        free(keep);
        break;
    }
    case CMD_OPTIONS: open_options(); break;
    case CMD_INSTALL: uapp_spawn(a, WININSTALL_BIN, 0); break;
    case CMD_EXIT:    uapp_quit(a, 0); break;
    default:
        if (cmd >= CMD_SORT0 && cmd < CMD_SORT0 + COL_COUNT) { g_sort = cmd - CMD_SORT0; build_view(); save_state(); log_list("sort"); }
        folder_command(cmd);
        break;
    }
    g_ctx_folder = -1;
    fill_panel();
}

// --- drawing --------------------------------------------------------------------------

static void tile(struct ugfx_surface *s, void *ctx, int index, int x, int y, int w, int h, int state) {
    (void)ctx;
    (void)h;
    const struct prog *p = &g_prog[g_view[index]];
    int sel = state & UUI_GRID_SELECTED, lh = ugfx_char_h();
    uint32_t ink = sel ? UTHEME_ACCENT_TEXT : UTHEME_TEXT, ground = sel ? UTHEME_ACCENT : uui_grid_c_bg(&g_grid);
    int ix = x + (w - 32) / 2, iy = y + lh / 2;
    if (p->iw) ugfx_blit_alpha(s, ix + (32 - p->iw) / 2, iy + (32 - p->ih) / 2, p->iw, p->ih, p->icon, p->iw);
    else {
        const struct uimg *ico = icon_get(p->dos ? retro_dos_icon(p->path) : "win16", 32);
        if (ico) ugfx_blit_alpha(s, ix, iy, ico->w, ico->h, ico->px, ico->w);
    }
    uint32_t badge = badge_of(p);
    ugfx_fill_rect(s, ix + 28, iy + 28, 9, 9, ground);
    ugfx_fill_rect(s, ix + 29, iy + 29, 7, 7, badge);
    int ty = iy + 32 + lh / 3;
    int tw = ugfx_text_width(prog_title(p));
    ugfx_draw_string_clipped(s, x + (tw < w ? (w - tw) / 2 : 2), ty, w - 4, prog_title(p), ink, ground);
    char st[48];
    status_text(p, st, sizeof st);
    int sw = ugfx_text_width(st);
    ugfx_draw_string_clipped(s, x + (sw < w ? (w - sw) / 2 : 2), ty + lh, w - 4, st,
                             sel ? ink : uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED), ground);
}

static void line(struct ugfx_surface *s, int x, int *y, int w, const char *t, uint32_t col) {
    ugfx_draw_string_clipped(s, x, *y, w, t, col, UTHEME_PANEL_BG);
    *y += ugfx_char_h() + 3;
}

static int g_dd_y[NSET], g_ddc_y, g_dcd_y, g_dcl_y, g_dos_y[NDOS];
#define ROW_OFF (-(1 << 20))                 // a settings row this program does not have: never in view
static struct uui_stackbar g_bar;            // works, partly, missing

// Each "Partly there" row's Why? link and each "Missing:" line's What?,
// where they were last drawn: an x span for each word, a y per link
// (allocated: the stand-ins' first, then the missing calls', then the
// calls answered 0 last run); the press that armed one.
static int g_why_x, g_why_w, g_what_x, g_what_w, *g_why_y, g_why_n, g_why_armed = -1;
static int g_zero_at = -1;                   // the "Answered 0 last run" heading, in content pixels
static int ini_w(void);
static int g_ini_y = -1;                     // the INI file's two lines, where last drawn

// Each setting's ? (ui/uui_helptip.h), where it was last drawn: a row's caption, and the button's
// top-left; its key is its place here. The panel's rows are a fixed set (draw_details()'s `rows`).
#define NHELP 32
static struct uui_helptip g_help;
static int view_y(void);
static int view_h(void);
static struct { const char *cap; int x, y; } g_helps[NHELP];
static int g_nhelp;

// The ? at (cx, cy), or -1.
static int help_at(int cx, int cy) {
    int d = uui_helptip_size();
    if (cy < view_y() || cy >= view_y() + view_h()) return -1;
    for (int i = 0; i < g_nhelp; i++)
        if (cx >= g_helps[i].x - 2 && cx < g_helps[i].x + d + 2 && cy >= g_helps[i].y - 2 && cy < g_helps[i].y + d + 2)
            return i;
    return -1;
}

static void draw_link(struct ugfx_surface *s, int x, int y, int w, const char *word, int armed) {
    uint32_t link = armed ? UTHEME_TEXT : UTHEME_ACCENT;
    ugfx_draw_string_clipped(s, x, y, w, word, link, UTHEME_PANEL_BG);
    ugfx_fill_rect(s, x, y + ugfx_char_h() - 1, w, 1, link);
}

// THE PANEL SCROLLS ABOVE A FOOTER that holds Run and the calls button --
// the "Retro Launcher details scroll" canvas's B. It is drawn by hand, its
// dropdowns placed over it, so the scrolling is the panel's own: an
// offset, a clip, the shared bar (uui_sbar), and a dropdown shown only
// while all of it is in view.
static int g_panel_for = -1;                 // the grid row the panel was last scrolled for
static int g_pscroll, g_pcontent_h;          // pixels scrolled; how tall the content was last drawn
static struct uui_sbar g_psb;

static int footer_h(void) { return ugfx_char_h() + ugfx_char_w() * 3; }
static int view_y(void) { return g_py; }
static int view_h(void) { return g_ph - footer_h(); }
static int row_h(void) { return ugfx_char_h() + ugfx_char_w(); }
// The settings' drop-downs' left edge, and the disc line's under Its CD.
static int cd_info_x(void) { return g_px + ugfx_char_w() * 16; }
static int scroll_max(void) { return g_pcontent_h > view_h() ? g_pcontent_h - view_h() : 0; }

static void bold_line(struct ugfx_surface *s, int x, int *y, int w, const char *t, uint32_t col) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    line(s, x, y, w, t, col);
    ugfx_set_font(was);
}

// THE FILE IT CANNOT START WITHOUT, first under its name -- the "w16: a missing runtime DLL"
// canvas's C: a warning-tinted box saying what the file is, and Add file... (layout() places it at
// g_add_y). The first of them; once it is supplied the next shows.
static int g_add_y = -1;
static char g_need_text[320];

static int add_w(void) { return ugfx_text_width("Add file...") + ugfx_char_w() * 3; }

static int draw_need(struct ugfx_surface *s, const struct prog *p, int x, int y, int w) {
    int pad = ugfx_char_w(), lh = ugfx_char_h(), rh = p->dos ? -pad / 2 : row_h();   // a DOS program's has no button
    const char *what = p->needs_what[0];
    int a = !strncmp(what, "a ", 2) || !strncmp(what, "an ", 3);
    // Add file... copies a DLL to C:\WINDOWS\SYSTEM; QBasic is looked for elsewhere, so it is said where.
    const char *fix = p->bad_copy ? "The file chosen is not one w16 can load."
                    : p->dos ? "SaunaOS does not include it: put it in the program's folder, or in C:\\DOS."
                    : "SaunaOS does not include it.";
    int n = snprintf(g_need_text, sizeof g_need_text, "Needs %s, %s%s. %s", p->needs[0], a ? "" : "the ", what, fix);
    if (p->nneeds > 1 && n > 0 && n < (int)sizeof g_need_text)
        snprintf(g_need_text + n, sizeof g_need_text - (size_t)n, " %d more after it.", p->nneeds - 1);
    uint32_t hue = utheme_severity(UTHEME_SEV_WARNING), tint = ugfx_blend(UTHEME_WHITE, hue, 34);
    const struct uimg *ico = icon_get("badge-warning", lh);
    int tx = x + pad + (ico ? ico->w + pad : 0), tw = x + w - pad - tx, lines = 0;
    char ln[200];
    for (const char *t = g_need_text; *t; lines++) t = uui_label_wrap_next(t, tw, ln, sizeof ln);
    int h = pad / 2 + lines * (lh + 2) + pad / 2 + rh + pad / 2;
    uui_fill_round_rect(s, x, y, w, h, ugfx_px(6), ugfx_blend(tint, hue, 70));
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, ugfx_px(5), tint);
    if (ico) ugfx_blit_alpha(s, x + pad, y + pad / 2, ico->w, ico->h, ico->px, ico->w);
    int ty = y + pad / 2;
    for (const char *t = g_need_text; *t; ty += lh + 2) {
        t = uui_label_wrap_next(t, tw, ln, sizeof ln);
        ugfx_draw_string_clipped(s, tx, ty, tw, ln, UTHEME_TEXT, tint);
    }
    g_add_y = ty + pad / 2;
    return y + h;
}

// A DOS program's part: what it is, the file it cannot start without, what its last run used and why it
// stopped. Its settings follow, drawn as every program's are.
static void draw_dos(struct ugfx_surface *s, const struct prog *p, int x, int *py, int w) {
    int lh = ugfx_char_h(), y = *py;
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    char t[200];
    const char *kind = p->foreign && p->foreign[0] ? p->foreign : "a DOS program";
    snprintf(t, sizeof t, "%c%s%s%s", kind[0] >= 'a' && kind[0] <= 'z' ? kind[0] - 32 : kind[0], kind + 1,
             p->extender ? " -- 32-bit, " : "", p->extender ? p->extender : "");
    line(s, x, &y, w, t, dim);
    if (p->nneeds) {
        y += lh / 2;
        y = draw_need(s, p, x, y, w);
    }
    // Only a record w16 wrote since it keeps one for DOS: an older one has neither line.
    if (p->last && (p->has_exit || p->nused || p->refused)) {
        char video[200], more[200];
        retro_dos_used(p->used, p->nused, video, sizeof video, more, sizeof more);
        y += lh / 2;
        bold_line(s, x, &y, w, "What it used at its last run", utheme_action(UTHEME_ACT_EDIT));
        line(s, x, &y, w, video, UTHEME_TEXT);
        if (more[0]) line(s, x, &y, w, more, UTHEME_TEXT);
        if (p->refused)   // the DOS window offered to run it so (dosapp16.c); the Memory manager row below
            line(s, x, &y, w, "Looked for EMM386 and quit \xE2\x80\x94 may need HIMEM only",
                 utheme_severity(UTHEME_SEV_WARNING));
    }
    if (p->last == 2 && p->last_text && p->last_text[0]) {
        y += lh / 3;
        bold_line(s, x, &y, w, "Why it stopped", utheme_severity(UTHEME_SEV_ERROR));
        line(s, x, &y, w, p->last_text, dim);
    }
    *py = y;
}

// The scrolling part: what the program is, its calls, its last run, its settings.
static void draw_details(struct ugfx_surface *s, const struct prog *p, int x, int y0, int w) {
    int pad = ugfx_char_w(), lh = ugfx_char_h(), y = y0;
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    char t[160];
    g_why_n = 0;                                 // no links until this program's are drawn
    g_add_y = -1;
    bold_line(s, x, &y, w, str(p->name), UTHEME_TEXT);
    line(s, x, &y, w, p->path, dim);
    if (p->ok) {
        snprintf(t, sizeof t, "Module %s", str(p->module));
        line(s, x, &y, w, t, dim);
        if (p->nneeds) {
            y += lh / 2;
            y = draw_need(s, p, x, y, w);
        }
        y += lh / 2;
        snprintf(t, sizeof t, "The %d calls it imports", p->imports);
        bold_line(s, x, &y, w, t, utheme_action(UTHEME_ACT_EDIT));
        int missing = p->imports - p->has, bh;
        uui_stackbar_set(&g_bar, 0, (uint64_t)(p->has - p->partly), 0);
        uui_stackbar_set(&g_bar, 1, (uint64_t)p->partly, 0);
        uui_stackbar_set(&g_bar, 2, (uint64_t)missing, 0);
        snprintf(g_bar.seg[0].value, sizeof g_bar.seg[0].value, "%d", p->has - p->partly);
        snprintf(g_bar.seg[1].value, sizeof g_bar.seg[1].value, "%d", p->partly);
        snprintf(g_bar.seg[2].value, sizeof g_bar.seg[2].value, "%d", missing);
        g_bar.seg[0].color = utheme_action(UTHEME_ACT_CREATE);
        g_bar.seg[1].color = utheme_severity(UTHEME_SEV_WARNING);
        g_bar.seg[2].color = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
        uui_stackbar_natural_size(&g_bar, &(int){ 0 }, &bh);
        g_bar.x = x; g_bar.y = y; g_bar.w = w; g_bar.h = bh;
        uui_stackbar_draw(s, &g_bar);
        y += bh + lh / 2;
        int *gy = realloc(g_why_y, sizeof *g_why_y * (size_t)(p->npart + p->nmissing + p->nzeroed + 1));
        if (gy) g_why_y = gy;
        g_why_n = gy ? p->npart + p->nmissing + p->nzeroed : 0;
        g_what_w = ugfx_text_width("What?");
        g_what_x = x + w - g_what_w;
        for (int i = 0; i < p->nmissing; i++) {
            snprintf(t, sizeof t, "Missing: %s%s", str(p->missing[i]),
                     i == p->nmissing - 1 && missing > p->nmissing ? ", ..." : "");
            if (p->npart + i < g_why_n) g_why_y[p->npart + i] = y;
            draw_link(s, g_what_x, y, g_what_w, "What?", g_why_armed == p->npart + i);
            line(s, x, &y, w - g_what_w - pad, t, dim);
        }
        // What w16 answers without doing, every one: the panel scrolls.
        if (p->npart) {
            y += lh / 3;
            bold_line(s, x, &y, w, "Partly there", utheme_action(UTHEME_ACT_EDIT));
            int nw = w * 2 / 5, ww = ugfx_text_width("Why?");
            g_why_x = x + w - ww;
            g_why_w = ww;
            for (int i = 0; i < p->npart; i++) {
                bold_line(s, x, &(int){ y }, nw - pad, str(p->part[i].names), UTHEME_TEXT);
                draw_link(s, g_why_x, y, ww, "Why?", g_why_armed == i);
                if (i < g_why_n) g_why_y[i] = y;
                line(s, x + nw, &y, w - nw - ww - pad, str(p->part[i].note), dim);
            }
        }
        // Why it stopped last time; the footer says when.
        if (p->last == 2 && p->last_text && p->last_text[0]) {
            y += lh / 3;
            bold_line(s, x, &y, w, "Why it stopped", utheme_severity(UTHEME_SEV_ERROR));
            line(s, x, &y, w, p->last_text, dim);
        }
        // What its last run was answered 0 for want of: the footer's "which?" scrolls here.
        g_zero_at = -1;
        if (p->nzeroed) {
            y += lh / 3;
            g_zero_at = y - y0;
            bold_line(s, x, &y, w, "Answered 0 last run", utheme_severity(UTHEME_SEV_WARNING));
            for (int i = 0; i < p->nzeroed; i++) {
                int k = p->npart + p->nmissing + i;
                if (k < g_why_n) g_why_y[k] = y;
                draw_link(s, g_what_x, y, g_what_w, "What?", g_why_armed == k);
                line(s, x, &y, w - g_what_w - pad, p->zeroed[i], dim);
            }
        }
        // Its own INI file, and the button (placed by layout()) that opens it or makes one.
        y += lh / 2;
        bold_line(s, x, &y, w, "Its INI file", utheme_action(UTHEME_ACT_EDIT));
        g_ini_y = y;
        int bw = ini_w();
        line(s, x, &y, w - bw - pad, g_ini_dos, UTHEME_TEXT);
        line(s, x, &y, w - bw - pad, g_ini_found ? g_ini_head : "None yet", dim);
    } else if (p->dos) {
        draw_dos(s, p, x, &y, w);
    } else if (p->checked) {
        line(s, x, &y, w, p->foreign ? p->foreign : "Not a Windows 3.x program w16 can read.", dim);
    }
    y += lh / 2;
    bold_line(s, x, &y, w, "This program's settings", utheme_action(UTHEME_ACT_EDIT));
    // The rows this program has, in order; the others' boxes stay out of view.
    struct { const char *cap; int *at; int dim; } rows[NSET + 3 + NDOS];
    int nr = 0;
    for (int i = 0; i < NSET; i++) g_dd_y[i] = ROW_OFF;
    for (int i = 0; i < NDOS; i++) g_dos_y[i] = ROW_OFF;
    g_ddc_y = g_dcd_y = g_dcl_y = ROW_OFF;
    if (p->dos) {
        for (int i = 0; i < NDOS; i++) rows[nr++] = (__typeof__(rows[0])){ DOS_SETTINGS[i].caption, &g_dos_y[i], 0 };
        for (int i = 0; i < DOS_SHARED; i++) rows[nr++] = (__typeof__(rows[0])){ SETTINGS[i].caption, &g_dd_y[i], 0 };
        rows[nr++] = (__typeof__(rows[0])){ "Drive C:", &g_ddc_y, 0 };
        rows[nr++] = (__typeof__(rows[0])){ "Its CD", &g_dcd_y, 0 };
        rows[nr++] = (__typeof__(rows[0])){ "As drive", &g_dcl_y, g_dcl.disabled };
    } else {
        for (int i = 0; i < NSET; i++) rows[nr++] = (__typeof__(rows[0])){ SETTINGS[i].caption, &g_dd_y[i], 0 };
        rows[nr++] = (__typeof__(rows[0])){ "Drive C:", &g_ddc_y, 0 };
        rows[nr++] = (__typeof__(rows[0])){ "Its CD", &g_dcd_y, 0 };
        rows[nr++] = (__typeof__(rows[0])){ "As drive", &g_dcl_y, g_dcl.disabled };
    }
    int nhelp = 0;
    for (int i = 0; i < nr; i++) {
        *rows[i].at = y;
        ugfx_draw_string_clipped(s, x, y + (row_h() - lh) / 2, w / 2, rows[i].cap, rows[i].dim ? dim : UTHEME_TEXT,
                                 UTHEME_PANEL_BG);
        // Its ? after the caption -- the bubble hangs from where it was drawn, so one up for a row that
        // moved (a scroll, another program) comes down.
        if (retro_setting_help(rows[i].cap) && nhelp < NHELP) {
            int d = uui_helptip_size(), hx = x + ugfx_text_width(rows[i].cap) + ugfx_char_w() / 2;
            int hy = y + (row_h() - d) / 2;
            if (g_help.key == nhelp && (g_helps[nhelp].cap != rows[i].cap || g_helps[nhelp].y != hy))
                uui_helptip_close(&g_help);
            g_helps[nhelp] = (__typeof__(g_helps[0])){ rows[i].cap, hx, hy };
            uui_helptip_draw_button(s, &g_help, nhelp, hx, hy);
            nhelp++;
        }
        y += row_h() + pad / 2;
        if (rows[i].at == &g_dcd_y && p->dos && g_cd_info[0]) {   // under the drop-down: what the disc holds
            int dx = cd_info_x() + 6;                  // under the drop-down's text: uui_dropdown.c's inset
            ugfx_draw_string_clipped(s, dx, y - pad / 4, x + w - dx, g_cd_info, dim, UTHEME_PANEL_BG);
            y += lh + pad / 2;
        }
    }
    if (g_help.key >= nhelp) uui_helptip_close(&g_help);
    g_nhelp = nhelp;
    g_pcontent_h = y - y0 + pad * 2;
}

// When it last ran, short: the time today, the date before.
static void short_when(long when, char *out, size_t cap) {
    time_t tt = (time_t)when, now = time(0);
    struct tm a, b;
    out[0] = 0;
    if (!localtime_r(&tt, &a) || !localtime_r(&now, &b)) return;
    strftime(out, cap, a.tm_year == b.tm_year && a.tm_yday == b.tm_yday ? "%H:%M" : "%Y-%m-%d", &a);
}

// THE FOOTER'S LINES beside its buttons: how it last ran, and under that a link when there is more --
// "which?" to the calls answered 0, "Open the trace" when the run wrote one. A line that does not fit
// `room` gives way to a shorter one rather than being cut.
enum { LINK_NONE, LINK_WHICH, LINK_TRACE };
struct footer { char l1[96], l2[64], link[24]; int kind; uint32_t col; };

static int fits(const char *t, int room) { return ugfx_text_width(t) <= room; }

static void footer_text(const struct prog *p, int room, struct footer *f) {
    memset(f, 0, sizeof *f);
    f->col = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    if (!p->last) { snprintf(f->l1, sizeof f->l1, "Not run yet"); return; }
    char when[32];
    short_when(p->last_when, when, sizeof when);
    if (p->last == 2) {
        f->col = utheme_severity(UTHEME_SEV_ERROR);
        // Why before when: the time is the first thing to go.
        snprintf(f->l1, sizeof f->l1, "Stopped %s: %s", when, str(p->stop_call));
        if (p->stop_call && !fits(f->l1, room)) snprintf(f->l1, sizeof f->l1, "Stopped: %s", p->stop_call);
        if (!p->stop_call || !fits(f->l1, room)) {
            snprintf(f->l1, sizeof f->l1, "Stopped %s", when);
            if (p->stop_call && !p->trace) snprintf(f->l2, sizeof f->l2, "%s", p->stop_call);
        }
    } else if (p->nzeroed) {
        const char *s = p->nzeroed == 1 ? "" : "s";
        snprintf(f->l1, sizeof f->l1, "Last run: %d missing call%s", p->nzeroed, s);
        if (!fits(f->l1, room)) snprintf(f->l1, sizeof f->l1, "%d missing call%s", p->nzeroed, s);
        snprintf(f->l2, sizeof f->l2, "answered 0 -- ");
        snprintf(f->link, sizeof f->link, "which?");
        f->kind = LINK_WHICH;
        return;
    } else if (p->dos && p->has_exit && p->exit_code) {
        snprintf(f->l1, sizeof f->l1, "Ran %s, exit code %d", when, p->exit_code);
        if (!fits(f->l1, room)) snprintf(f->l1, sizeof f->l1, "Exit code %d", p->exit_code);
    } else {
        snprintf(f->l1, sizeof f->l1, "Ran %s", when);
    }
    if (p->trace) {
        f->l2[0] = 0;
        snprintf(f->link, sizeof f->link, "Open the trace");
        f->kind = LINK_TRACE;
    }
}

// Run (with its arrow), then the calls button, in the footer: their widths, and where the
// line beside them starts.
static int run_w(void) { return ugfx_text_width("Run") + ugfx_char_w() * 4; }
static int run_more_w(void) { return ugfx_char_w() * 2; }
static const char *calls_label(const struct prog *p) {
    return p && p->imports > p->has ? "Missing calls..." : "Calls it imports...";
}
static int calls_w(const struct prog *p) { return ugfx_text_width(calls_label(p)) + ugfx_char_w() * 4; }
static int prompt_w(void) { return ugfx_text_width("Open DOS prompt here") + ugfx_char_w() * 4; }
static int ini_w(void) {
    int a = ugfx_text_width("Open in Notepad"), b = ugfx_text_width("Make one...");
    return (a > b ? a : b) + ugfx_char_w() * 2;
}

// The footer's link, where it was last drawn (w 0: none), and the press that armed it.
static int g_flink_x, g_flink_y, g_flink_w, g_flink_kind, g_flink_armed;
static struct footer g_foot;                 // what the footer last said, for the layout log

static void draw_panel(struct ugfx_surface *s) {
    ugfx_fill_rect(s, g_px, g_py, g_pw, g_ph, UTHEME_PANEL_BG);
    ugfx_fill_rect(s, g_px, g_py, 1, g_ph, UTHEME_SEPARATOR);
    const struct prog *p = cur();
    int pad = ugfx_char_w(), x = g_px + pad * 2, w = g_pw - pad * 3 - uui_sbar_width();
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    if (!p) {
        int y = g_py + pad;
        line(s, x, &y, w, g_nview ? "Pick a program." : "No programs here. Add a folder of them.", dim);
        g_pcontent_h = 0;
        g_nhelp = 0;                                 // no rows, no ?s to press
        uui_helptip_close(&g_help);
        return;
    }
    if (g_pscroll > scroll_max()) g_pscroll = scroll_max();
    ugfx_set_clip_rect(s, g_px + 1, view_y(), g_pw - 1, view_h());
    draw_details(s, p, x, view_y() + pad - g_pscroll, w);
    ugfx_clear_clip_rect(s);
    if (g_pscroll > scroll_max()) {              // the content got shorter: once more, in range
        g_pscroll = scroll_max();
        uapp_redraw(g_app);
    }
    uui_sbar_place(&g_psb, g_px + g_pw - uui_sbar_width(), view_y(), view_h());
    uui_sbar_set(&g_psb, g_pcontent_h, view_h(), g_pscroll);
    uui_sbar_draw(&g_psb, s, UTHEME_PANEL_BG, UTHEME_TEXT);
    // The footer, pinned.
    int fy = g_py + g_ph - footer_h();
    ugfx_fill_rect(s, g_px + 1, fy, g_pw - 1, 1, UTHEME_SEPARATOR);
    g_flink_w = 0;
    if (p->ok || p->dos) {
        int tx = p->dos ? g_px + pad * 4 + run_w() + prompt_w() : g_px + pad * 4 + run_w() + 1 + run_more_w() + calls_w(p);
        int room = g_px + g_pw - pad - tx;
        footer_text(p, room, &g_foot);
        int lh = ugfx_char_h(), two = g_foot.l2[0] || g_foot.link[0];
        int ty = fy + (footer_h() - lh * (two ? 2 : 1)) / 2;
        ugfx_draw_string_clipped(s, tx, ty, room, g_foot.l1, g_foot.col, UTHEME_PANEL_BG);
        if (two) {
            int lx = tx + ugfx_text_width(g_foot.l2);
            ugfx_draw_string_clipped(s, tx, ty + lh, room, g_foot.l2, uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED),
                                     UTHEME_PANEL_BG);
            if (g_foot.link[0] && lx < tx + room) {
                int lw = ugfx_text_width(g_foot.link);
                if (lw > tx + room - lx) lw = tx + room - lx;
                draw_link(s, lx, ty + lh, lw, g_foot.link, g_flink_armed);
                g_flink_x = lx; g_flink_y = ty + lh; g_flink_w = lw; g_flink_kind = g_foot.kind;
            }
        }
    }
}

// --- scrolling the panel: the wheel anywhere over it, and its bar ---------------

static void pscroll_to(int top) {
    g_pscroll = top < 0 ? 0 : top > scroll_max() ? scroll_max() : top;
}

static void ps_natural(const void *w, int *ow, int *oh) { (void)w; *ow = 0; *oh = 0; }
static void ps_geometry(void *w, int x, int y, int ww, int hh) { (void)w; (void)x; (void)y; (void)ww; (void)hh; }
static void ps_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    (void)w;
    *x = g_px; *y = view_y(); *ow = g_pw; *oh = view_h();
}
static void ps_draw(struct ugfx_surface *s, const void *w) { (void)s; (void)w; }   // draw_panel() did
// The footer's link at (cx, cy)?
static int on_flink(int cx, int cy) {
    return g_flink_w && cx >= g_flink_x && cx < g_flink_x + g_flink_w && cy >= g_flink_y - 2 &&
           cy < g_flink_y + ugfx_char_h() + 2;
}
static int ps_hit(const void *w, int cx, int cy) {
    (void)w;
    return (cx >= g_px && cx < g_px + g_pw && cy >= view_y() && cy < view_y() + view_h()) || on_flink(cx, cy);
}
// The link at (cx, cy) -- a "Partly there" row's Why? (its index), a
// "Missing:" line's What? (npart + its index) -- or -1.
static int why_at(int cx, int cy) {
    const struct prog *p = cur();
    if (!p || cy < view_y() || cy >= view_y() + view_h()) return -1;
    for (int i = 0; i < g_why_n && i < p->npart + p->nmissing + p->nzeroed; i++) {
        int x = i < p->npart ? g_why_x : g_what_x, w = i < p->npart ? g_why_w : g_what_w;
        if (cx >= x && cx < x + w && cy >= g_why_y[i] - 2 && cy < g_why_y[i] + ugfx_char_h() + 2) return i;
    }
    return -1;
}

static int ps_press(void *w, int cx, int cy, unsigned mods) {
    (void)w; (void)mods;
    int r = uui_sbar_press(&g_psb, cx, cy);
    if (r & UUI_SBAR_MOVED) pscroll_to(g_psb.top);
    if (r & UUI_SBAR_TOOK) return 1;
    int k = help_at(cx, cy);                      // a ?: armed for the release, as a link is
    if (k >= 0) {
        uui_helptip_press(&g_help, k);
        uapp_redraw(g_app);
        return 1;
    }
    // A link arms on the press and acts on a release over it.
    g_flink_armed = on_flink(cx, cy);
    g_why_armed = g_flink_armed ? -1 : why_at(cx, cy);
    return g_why_armed >= 0 || g_flink_armed;
}
static int ps_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)w;
    int r = uui_sbar_motion(&g_psb, cx, cy, buttons);
    if (r & UUI_SBAR_MOVED) pscroll_to(g_psb.top);
    return r != 0;
}
// The footer's link, released over: "which?" scrolls to the calls answered 0, "Open the trace" opens it.
static void flink_act(const struct prog *p) {
    if (g_flink_kind == LINK_WHICH && g_zero_at >= 0) pscroll_to(g_zero_at);
    else if (g_flink_kind == LINK_TRACE) open_trace(p);
    ulogf("retrolauncher: footer link %s\n", g_flink_kind == LINK_WHICH ? "which" : "trace");
}

// A call answered 0 last run, "USER.7 ExitWindows": its What?, as a missing call's.
static void zeroed_what(const char *call) {
    char key[32], name[64] = "";
    snprintf(key, sizeof key, "%.*s", (int)strcspn(call, " "), call);
    const char *sp = strchr(call, ' ');
    if (sp) snprintf(name, sizeof name, "%s", sp + 1);
    char *dot = strchr(key, '.');
    if (!dot) return;
    *dot = 0;
    retro_why_open(g_app, key, (unsigned)strtoul(dot + 1, 0, 10), name[0] ? name : 0, 0, RETRO_CALL_MISSING);
}

static int ps_release(void *w, int cx, int cy) {
    (void)w;
    if (g_help.armed >= 0) {
        int k = help_at(cx, cy), d = uui_helptip_size();
        const char *cap = k >= 0 ? g_helps[k].cap : 0;
        if (uui_helptip_release(&g_help, k, k >= 0 ? g_helps[k].x : 0, k >= 0 ? g_helps[k].y : 0, d, d, cap,
                                retro_setting_help(cap)))
            uapp_redraw(g_app);
        if (k >= 0) ulogf("retrolauncher: help %s\n", cap);
        return 1;
    }
    int armed = g_why_armed, farmed = g_flink_armed;
    g_why_armed = -1;
    g_flink_armed = 0;
    const struct prog *p = cur();
    if (farmed && p && on_flink(cx, cy)) {
        flink_act(p);
        return 1;
    }
    if (p && armed >= p->npart + p->nmissing && armed < g_why_n && why_at(cx, cy) == armed) {
        zeroed_what(p->zeroed[armed - p->npart - p->nmissing]);
        return 1;
    }
    if (armed >= 0 && p && armed < p->npart + p->nmissing && why_at(cx, cy) == armed) {
        int part = armed < p->npart;
        const char *key = part ? p->part[armed].key : p->mkey[armed - p->npart];
        char module[16];
        const char *dot = strchr(str(key), '.');
        snprintf(module, sizeof module, "%.*s", dot ? (int)(dot - key) : 0, str(key));
        if (dot && part) retro_why_open(g_app, module, (unsigned)strtoul(dot + 1, 0, 10), p->part[armed].first, 0,
                                        RETRO_CALL_PARTLY);
        else if (dot) retro_why_open(g_app, module, (unsigned)strtoul(dot + 1, 0, 10), p->mname[armed - p->npart],
                                     p->mkind[armed - p->npart], RETRO_CALL_MISSING);
        return 1;
    }
    return uui_sbar_release(&g_psb) != 0 || armed >= 0 || farmed;
}
static int ps_wheel(void *w, int notches) {
    (void)w;
    if (!scroll_max()) return 0;
    pscroll_to(g_pscroll - notches * row_h() * 2);   // up is positive, as uui_listbox_wheel()
    return 1;
}
static const struct uui_widget_ops g_pscroll_ops = {
    .natural_size = ps_natural, .set_geometry = ps_geometry, .bounds = ps_bounds, .draw = ps_draw,
    .hit = ps_hit, .press = ps_press, .motion = ps_motion, .release = ps_release, .wheel = ps_wheel,
};
static int g_pscroller;                      // the widget is the panel's state above; this is its handle

static struct uui_menu_item program_items[] = {
    UUI_MENU("Run", CMD_RUN, "Enter"),
    UUI_MENU("Run with trace", CMD_RUN_TRACE, 0),
    UUI_MENU("Run, skipping missing calls", CMD_RUN_SKIP, 0),
    UUI_MENU("Calls it imports...", CMD_CALLS, 0),
    UUI_MENU("Open DOS prompt here", CMD_PROMPT, 0),
    UUI_MENU("Rename...", CMD_PROG_RENAME, 0),
    UUI_MENU("Refresh", CMD_REFRESH, "F5"),
    UUI_MENU_SEP,
    UUI_MENU("Exit", CMD_EXIT, "Alt+F4"),
};
// View: how the list shows, and in what order -- a header click in Details sorts by the same columns.
static struct uui_menu_item sort_items[] = {
    UUI_MENU("Name", CMD_SORT0 + COL_NAME, 0),
    UUI_MENU("File name", CMD_SORT0 + COL_FILE, 0),
    UUI_MENU("Calls", CMD_SORT0 + COL_CALLS, 0),
    UUI_MENU("Missing calls", CMD_SORT0 + COL_MISSING, 0),
    UUI_MENU("Stand-ins", CMD_SORT0 + COL_STANDINS, 0),
    UUI_MENU("Last run", CMD_SORT0 + COL_LAST, 0),
    UUI_MENU("Status", CMD_SORT0 + COL_STATUS, 0),
    UUI_MENU("Folder", CMD_SORT0 + COL_FOLDER, 0),
    UUI_MENU("Description", CMD_SORT0 + COL_DESC, 0),
    UUI_MENU_SEP,
    UUI_MENU("Ascending", CMD_SORT_ASC, 0),
    UUI_MENU("Descending", CMD_SORT_DESC, 0),
};
static struct uui_menu_item view_items[] = {
    UUI_MENU("Icons", CMD_VIEW_ICONS, 0),
    UUI_MENU("Details", CMD_VIEW_DETAILS, 0),
    UUI_MENU_SEP,
    UUI_SUBMENU("Sort by", sort_items),
    UUI_MENU("Details panel", CMD_PROPS, "F4"),
};
// The Folder menu: a folder's commands, then a category's (each greyed for the other kind of row).
static struct uui_menu_item folder_items[] = {
    UUI_MENU("Add folder...", CMD_ADD, 0),
    UUI_MENU_SEP,
    UUI_MENU("Change folder...", CMD_CHANGE, 0),
    UUI_MENU("Rename...", CMD_RENAME, 0),
    { "Category", 0, CMD_CATMENU, 0, 0, 0, 0, 0 },   // its items: build_cat_menu(), set in cat_menu_follow()
    UUI_MENU_SEP,
    UUI_MENU("Move up", CMD_UP, 0),
    UUI_MENU("Move down", CMD_DOWN, 0),
    UUI_MENU_SEP,
    UUI_MENU("Remove from the list", CMD_REMOVE, 0),
    UUI_MENU_SEP,
    UUI_MENU("New sub-category...", CMD_SUBCAT, 0),
    { "Move to", 0, CMD_MOVEMENU, 0, 0, 0, 0, 0 },          // a category's: Top level, every category
};
#define FOLDER_CTX_FIRST 2                   // a folder's right-click menu: from Change folder... to Remove
#define FOLDER_CTX_COUNT 8
// A category's right-click menu.
static struct uui_menu_item cat_ctx_items[] = {
    UUI_MENU("New sub-category...", CMD_SUBCAT, 0),
    UUI_MENU("Rename...", CMD_RENAME, 0),
    { "Move to", 0, CMD_MOVEMENU, 0, 0, 0, 0, 0 },
};

static void cat_menu_follow(void) {
    build_cat_menu();
    struct uui_menu_item *menus[] = { folder_items, cat_ctx_items };
    size_t counts[] = { sizeof folder_items / sizeof folder_items[0], sizeof cat_ctx_items / sizeof cat_ctx_items[0] };
    for (int m = 0; m < 2; m++)
        for (size_t i = 0; i < counts[m]; i++) {
            const struct rcat_menu *r = menus[m][i].code == CMD_CATMENU ? &g_cat_menu
                                      : menus[m][i].code == CMD_MOVEMENU ? &g_move_menu : 0;
            if (!r) continue;
            menus[m][i].sub = r->items;
            menus[m][i].sub_count = r->items ? r->count : 0;
        }
}
// The split Run button's menu: the ways to run, Run first.
static struct uui_menu_item run_items[] = {
    UUI_MENU("Run", CMD_RUN, "Enter"),
    UUI_MENU("Run with trace", CMD_RUN_TRACE, 0),
    UUI_MENU("Run, skipping missing calls", CMD_RUN_SKIP, 0),
};
static struct uui_menu_item tools_items[] = {
    UUI_MENU("Install Windows 3.x from disks...", CMD_INSTALL, 0),
    UUI_MENU_SEP,
    UUI_MENU("Options...", CMD_OPTIONS, 0),
};
static const struct uui_menu_item menu_bar[] = {
    UUI_SUBMENU("Program", program_items),
    UUI_SUBMENU("View", view_items),
    UUI_SUBMENU("Folder", folder_items),
    UUI_SUBMENU("Tools", tools_items),
};
static struct uui_toolbar_item tb_items[] = {
    { "tb-play",    "Run the program (Enter)",   CMD_RUN,     "Run",           0, "Enter", UTHEME_ACT_CREATE },
    UUI_TOOLBAR_SEP,
    { "tb-mkdir",   "Add a folder of programs",  CMD_ADD,     "Add folder...", 0, 0,       UTHEME_ACT_CREATE },
    { "tb-info",    "Details panel (F4)",        CMD_PROPS,   "Panel",         0, "F4",    UTHEME_ACT_VIEW },
    { "tb-refresh", "Refresh (F5)",              CMD_REFRESH, 0,               0, "F5",    UTHEME_ACT_VIEW },
    UUI_TOOLBAR_SEP,
    { "tb-icons",   "Show the programs as icons", CMD_VIEW_ICONS,   0,         0, 0,       UTHEME_ACT_ARRANGE },
    { "tb-details", "Show the programs as a list with details", CMD_VIEW_DETAILS, 0, 0, 0, UTHEME_ACT_ARRANGE },
    UUI_TOOLBAR_SEP,
    { "tb-gear",    "Options for every program", CMD_OPTIONS, "Options...",    0, 0,       UTHEME_ACT_EDIT },
};

static unsigned item_flags(int code) {
    const struct prog *p = cur();
    if (code == CMD_RUN) return runnable(p) ? 0 : UUI_MI_DISABLED;
    if (code == CMD_PROMPT) return p && p->dos ? 0 : UUI_MI_DISABLED;
    if ((code == CMD_CALLS || code == CMD_RUN_TRACE || code == CMD_RUN_SKIP) && !(p && p->ok))
        return UUI_MI_DISABLED;
    // A DLL it cannot start without: run it and w16 would only ask for the file the panel offers.
    if ((code == CMD_RUN || code == CMD_RUN_TRACE || code == CMD_RUN_SKIP) && p->nneeds) return UUI_MI_DISABLED;
    // Skipping is Run itself when nothing is missing, or the program's own setting skips already.
    if (code == CMD_RUN_SKIP && ((p->checked && p->imports == p->has) || g_cur_skips)) return UUI_MI_DISABLED;
    if (code == CMD_PROG_RENAME) return p ? 0 : UUI_MI_DISABLED;
    int f = target_folder(), folder = f >= 0 && f < g_nfolders;   // a CD-ROM drive's row is no folder
    int cat = is_cat_id(f), ncat = rcat_count();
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
    if (code == CMD_PROPS && g_panel) return UUI_MI_CHECKED;
    if (code == CMD_VIEW_ICONS && !g_details) return UUI_MI_CHECKED;
    if (code == CMD_VIEW_DETAILS && g_details) return UUI_MI_CHECKED;
    if (code >= CMD_SORT0 && code < CMD_SORT0 + COL_COUNT && code - CMD_SORT0 == g_sort) return UUI_MI_CHECKED;
    if ((code == CMD_SORT_ASC && !g_sort_desc) || (code == CMD_SORT_DESC && g_sort_desc)) return UUI_MI_CHECKED;
    return 0;
}

static struct uui_item g_widgets[] = {
    { .ops = &uui_menubar_ops,   .widget = &g_menu,  .id = ID_MENU,    .name = "menu" },
    { .ops = &uui_toolbar_ops,   .widget = &g_tb,    .id = ID_TOOLBAR, .name = "toolbar" },
    { .ops = &uui_tree_ops,      .widget = &g_side,  .id = ID_SIDEBAR, .name = "folders" },
    { .ops = &uui_grid_ops,      .widget = &g_grid,  .id = ID_GRID,    .name = "programs" },
    { .ops = &uui_table_ops,     .widget = &g_table, .id = ID_TABLE,   .name = "programs-table", .hidden = 1 },
    // Under the dropdowns, so a click on one is theirs and the wheel over
    // them (a closed dropdown takes none) scrolls the panel.
    { .ops = &g_pscroll_ops,     .widget = &g_pscroller, .name = "details" },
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
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[5], .id = ID_DOS_3D, .name = "dos-3d" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[6], .id = ID_DOS_MEMORY, .name = "dos-memory" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[7], .id = ID_DOS_MANAGER, .name = "dos-manager" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[8], .id = ID_DOS_FULL, .name = "dos-full" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[9], .id = ID_DOS_FIT, .name = "dos-fit" },
    { .ops = &uui_dropdown_ops,  .widget = &g_dos[10], .id = ID_DOS_LOCK, .name = "dos-lock" },
    { .ops = &uui_button_ops,    .widget = &g_prompt, .id = ID_PROMPT, .name = "prompt" },
    { .ops = &uui_button_ops,    .widget = &g_run,   .id = ID_RUN,     .name = "run" },
    // A setting's ? bubble: no rect of its own; while up it takes every press first.
    { .ops = &uui_helptip_ops,   .widget = &g_help,  .id = ID_HELPTIP, .name = "helptip" },
    { .ops = &uui_button_ops,    .widget = &g_run_more, .id = ID_RUN_MORE, .name = "run-more" },
    { .ops = &uui_button_ops,    .widget = &g_calls, .id = ID_CALLS,   .name = "calls" },
    { .ops = &uui_button_ops,    .widget = &g_ini,   .id = ID_INI,     .name = "ini" },
    { .ops = &uui_button_ops,    .widget = &g_addfile, .id = ID_ADDFILE, .name = "add-file", .hidden = 1 },
    { .ops = &uui_statusbar_ops, .widget = &g_sb,    .id = ID_STATUS,  .name = "status" },
    { .ops = &uui_menubar_ops,   .widget = &g_runmenu, .id = ID_RUNMENU, .name = "runmenu" },
    { .ops = &uui_textbox_ops,   .widget = &g_search, .id = ID_SEARCH, .name = "search" },
    { .ops = &uui_infobar_ops,   .widget = &g_winbar, .id = ID_WINBAR, .hidden = 1, .name = "winbar" },
};
#define W_WINBAR ((int)(sizeof g_widgets / sizeof g_widgets[0]) - 1)
#define W_GRID 3    // the icons; W_TABLE, the Details view, is shown instead
#define W_TABLE 4
#define W_PSCROLL 5 // the panel's scrolling
#define W_PANEL 6   // then the NSET dropdowns, drive C:, its CD and its letter

static struct uui_item *item_of(const void *widget) {
    for (unsigned i = 0; i < sizeof g_widgets / sizeof g_widgets[0]; i++)
        if (g_widgets[i].widget == widget) return &g_widgets[i];
    return &g_widgets[0];                    // never: every caller names one of the table's
}

static void layout(int cw, int ch) {
    int pad = ugfx_char_w();
    int mh = uui_menubar_height(&g_menu);
    uui_menubar_set_geometry(&g_menu, 0, 0, cw, mh);
    uui_menubar_set_bounds(&g_menu, 0, 0, cw, ch);
    int th = uui_toolbar_height(&g_tb);
    // The search box sits INSIDE the toolbar's strip, a few pixels off its edges, and takes at most a
    // third of the width: the toolbar overflows into its menu before the box shrinks further.
    int searchw = pad * 26 < cw / 3 ? pad * 26 : cw / 3, inset = th > 12 ? 3 : 0, sh = th - 2 * inset;
    uui_toolbar_ops.set_geometry(&g_tb, 0, mh, cw - searchw - pad * 2, th);
    uui_textbox_set_geometry(&g_search, cw - searchw - pad, mh + inset, searchw, sh);
    int sbh = uui_statusbar_height(&g_sb);
    uui_statusbar_set_geometry(&g_sb, 0, ch - sbh, cw, sbh);
    int top = mh + th + 1, sidew = pad * 20, body_h = ch - sbh - top;
    uui_tree_ops.set_geometry(&g_side, 0, top, sidew, body_h);
    g_pw = g_panel ? pad * 34 : 0;
    g_px = cw - g_pw;
    g_py = top;
    g_ph = body_h;
    int lt = top, lh = body_h;
    int winbar = g_no_windows && cur_sys() != SYS_DOS;   // DOS programs need no Windows
    g_widgets[W_WINBAR].hidden = !winbar;
    if (winbar) {                            // the list starts under the bar
        int nbw, nb;
        uui_infobar_ops.natural_size(&g_winbar, &nbw, &nb);
        uui_infobar_ops.set_geometry(&g_winbar, sidew + 1, top, g_px - sidew - 1, nb);
        lt += nb;
        lh -= nb;
    }
    uui_grid_ops.set_geometry(&g_grid, sidew + 1, lt, g_px - sidew - 1, lh);
    uui_table_ops.set_geometry(&g_table, sidew + 1, lt, g_px - sidew - 1, lh);
    g_widgets[W_GRID].hidden = g_details;
    g_widgets[W_TABLE].hidden = !g_details;
    // The settings rows exist only beside a program, each only while all of
    // it is in the panel's scrolled view; Run and the calls button are the
    // footer's.
    const struct prog *p = cur();
    int show = g_panel && p, ok = show && p->ok, dos = show && p->dos, rh = row_h();
    g_widgets[W_PSCROLL].hidden = !show;
    for (int i = 0; i <= NSET + 2; i++) {
        int y = i < NSET ? g_dd_y[i] : i == NSET ? g_ddc_y : i == NSET + 1 ? g_dcd_y : g_dcl_y;
        g_widgets[W_PANEL + i].hidden = !show || y < view_y() || y + rh > view_y() + view_h();
    }
    for (int i = 0; i < NDOS; i++)
        item_of(&g_dos[i])->hidden = !dos || g_dos_y[i] < view_y() || g_dos_y[i] + rh > view_y() + view_h();
    item_of(&g_run_more)->hidden = item_of(&g_calls)->hidden = !ok;
    item_of(&g_run)->hidden = !ok && !dos;
    item_of(&g_prompt)->hidden = !dos;
    // The INI file's button beside its two lines, while both are in view.
    int iy = g_ini_y + ugfx_char_h() + 3 - rh / 2;
    item_of(&g_ini)->hidden = !ok || g_ini_y < 0 || iy < view_y() || iy + rh > view_y() + view_h();
    int needs = ok && p->nneeds;
    item_of(&g_addfile)->hidden = !needs || g_add_y < 0 || g_add_y < view_y() || g_add_y + rh > view_y() + view_h();
    if (!g_panel) return;
    int dx = cd_info_x(), dw = g_pw - pad * 17 - uui_sbar_width();
    for (int i = 0; i < NSET; i++) uui_dropdown_set_geometry(&g_dd[i], dx, g_dd_y[i], dw, rh);
    uui_dropdown_set_geometry(&g_ddc, dx, g_ddc_y, dw, rh);
    uui_dropdown_set_geometry(&g_dcd, dx, g_dcd_y, dw, rh);
    uui_dropdown_set_geometry(&g_dcl, dx, g_dcl_y, dw, rh);
    for (int i = 0; i < NDOS; i++) uui_dropdown_set_geometry(&g_dos[i], dx, g_dos_y[i], dw, rh);
    int bw = run_w(), mw = run_more_w();
    int by = g_py + g_ph - footer_h() + (footer_h() - rh) / 2;
    uui_button_set_geometry(&g_run, g_px + pad * 2, by, bw, rh);
    uui_button_set_geometry(&g_run_more, g_px + pad * 2 + bw + 1, by, mw, rh);
    g_run.disabled = g_run_more.disabled = !runnable(p);   // it cannot start without the file
    uui_button_set_geometry(&g_prompt, g_px + pad * 3 + bw, by, prompt_w(), rh);
    // The missing calls, or the whole list when none are.
    g_calls.label = calls_label(p);
    uui_button_set_geometry(&g_calls, g_px + pad * 3 + bw + 1 + mw, by, calls_w(p), rh);
    uui_button_set_geometry(&g_ini, g_px + g_pw - pad - uui_sbar_width() - ini_w(), iy, ini_w(), rh);
    uui_button_set_geometry(&g_addfile, g_px + g_pw - pad * 2 - uui_sbar_width() - add_w(), g_add_y, add_w(), rh);
}

static void status(void) {
    int runs = 0, need = 0, ok = 0;
    if (cur_sys() == SYS_DOS) {                  // how many ran, and how many have yet to
        for (int i = 0; i < g_nprog; i++) {
            if (listed_sys(&g_prog[i]) != SYS_DOS) continue;
            ok++;
            runs += g_prog[i].last == 1;
            need += !g_prog[i].last;
        }
        if (g_applied[0]) snprintf(g_st_count, sizeof g_st_count, "%d of %d match", g_nview, g_nfolder_progs);
        else snprintf(g_st_count, sizeof g_st_count, "%d DOS program%s", ok, ok == 1 ? "" : "s");
        snprintf(g_st_runs, sizeof g_st_runs, "%d ran", runs);
        snprintf(g_st_need, sizeof g_st_need, "%d not run yet", need);
        return;
    }
    for (int i = 0; i < g_nprog; i++) {
        if (!g_prog[i].ok) continue;
        ok++;
        if (!g_prog[i].nneeds && (g_prog[i].last == 1 || g_prog[i].has == g_prog[i].imports)) runs++;   // stand-ins run
        else need++;
    }
    if (g_applied[0]) snprintf(g_st_count, sizeof g_st_count, "%d of %d match", g_nview, g_nfolder_progs);
    else snprintf(g_st_count, sizeof g_st_count, "%d programs", ok);
    snprintf(g_st_runs, sizeof g_st_runs, "%d ready", runs);
    snprintf(g_st_need, sizeof g_st_need, "%d %s more of Windows", need, need == 1 ? "needs" : "need");
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = d->surface;
    // THE RIGHT-CLICKED FOLDER IS FORGOTTEN once its menu has gone without a
    // pick (a pick's command() forgets it itself): later commands act on the
    // selection again.
    if (g_ctx_folder >= 0 && !uui_ctxmenu_is_open()) g_ctx_folder = -1;
    status();
    // Laid out on both sides of the panel: before, so a resized window's
    // panel is drawn where it now is, not the last frame's place; after,
    // because drawing it places the dropdown rows the boxes go on.
    layout(s->w, s->h);
    if (g_panel) draw_panel(s);
    layout(s->w, s->h);
    if (!g_panel) uui_helptip_close(&g_help);         // its bubble is drawn by the router's overlay pass
    ugfx_fill_rect(s, 0, g_py - 1, s->w, 1, UTHEME_SEPARATOR);
    ugfx_fill_rect(s, g_side.w, g_py, 1, g_ph, UTHEME_SEPARATOR);
    uapp_log_layout(a, "retrolauncher");
    // Each Why? and What? link, for a test to click (they are drawn, not widgets).
    const struct prog *lp = cur();
    for (int i = 0; g_panel && lp && i < g_why_n; i++) {
        if (i < lp->npart)
            uapp_logf_layout("retrolauncher: layout why %d %d %d %d %d\n", i, g_why_x, g_why_y[i], g_why_w,
                             ugfx_char_h());
        else if (i < lp->npart + lp->nmissing)
            uapp_logf_layout("retrolauncher: layout what %d %d %d %d %d\n", i - lp->npart, g_what_x, g_why_y[i],
                             g_what_w, ugfx_char_h());
        else
            uapp_logf_layout("retrolauncher: layout zeroed %d %d %d %d %d\n", i - lp->npart - lp->nmissing, g_what_x,
                             g_why_y[i], g_what_w, ugfx_char_h());
    }
    uapp_logf_layout("retrolauncher: layout side-row-h %d\n", uui_tree_row_h(&g_side));
    for (int i = 0; g_panel && i < g_nhelp; i++)            // each setting's ?, for a test to click
        uapp_logf_layout("retrolauncher: layout help %d %d %d %d %s\n", i, g_helps[i].x, g_helps[i].y,
                         uui_helptip_size(), g_helps[i].cap);
    // A DOS program's: what its last run used, as the panel says it, and the footer.
    if (g_panel && lp && lp->dos) {
        char video[200], more[200];
        retro_dos_used(lp->used, lp->nused, video, sizeof video, more, sizeof more);
        uapp_logf_layout("retrolauncher: layout dos %s %s|%s|%s\n", file_name(lp->path),
                         lp->last && (lp->has_exit || lp->nused || lp->refused) ? video : "-", more, g_foot.l1);
        if (lp->refused) uapp_logf_layout("retrolauncher: layout dos-refused %s\n", file_name(lp->path));
        // Its name as listed, and the defaults its panel offers: drive C:'s, the memory manager's, the video card's.
        const char *mgr = "", *card = "";
        for (int i = 0; i < NDOS; i++) {
            if (DOS_SETTINGS[i].bit == W16K_DOS_MANAGER) mgr = g_dos_dflt[i];
            if (DOS_SETTINGS[i].bit == W16K_DOS_VIDEO) card = g_dos_dflt[i];
        }
        uapp_logf_layout("retrolauncher: layout dos-name %s %s|%s|%s|%s\n", file_name(lp->path), prog_title(lp),
                         g_dc_label[0], mgr, card);
    }
    // What the footer says and where its link is; the INI file it found -- for a test to read and click.
    if (g_panel && lp && lp->ok) {
        uapp_logf_layout("retrolauncher: layout footer-text %s|%s%s\n", g_foot.l1, g_foot.l2, g_foot.link);
        uapp_logf_layout("retrolauncher: layout footer-link %d %d %d %d\n", g_flink_x, g_flink_y, g_flink_w,
                         g_flink_w ? ugfx_char_h() : 0);
        uapp_logf_layout("retrolauncher: layout panel %d %d %d %d\n", g_px, g_py, g_pw, g_ph);
        uapp_logf_layout("retrolauncher: layout ini %s %s|%s\n", g_ini_found ? "found" : "none", g_ini_dos,
                         g_ini_found ? g_ini_head : "None yet");
        uapp_logf_layout("retrolauncher: layout scroll %d %d\n", g_pscroll, g_zero_at);
        uapp_logf_layout("retrolauncher: layout needs %d %s run %s|%s\n", lp->nneeds, lp->nneeds ? lp->needs[0] : "-",
                         g_run.disabled ? "greyed" : "enabled", lp->nneeds ? g_need_text : "");
    }
}

// --- input --------------------------------------------------------------------------

static void on_widget(struct uapp *a, int id, int reason) {
    int code;
    // A settings row's dropdown: the widget table knows which ids they are.
    for (int i = 0; i < NSET + NDOS; i++)
        if (id == item_of(i < NSET ? &g_dd[i] : &g_dos[i - NSET])->id) {
            save_panel();
            fill_panel();
            uapp_redraw(a);
            return;
        }
    switch (id) {
    case ID_MENU:    if ((code = uui_menubar_take_code(&g_menu)) > 0) command(a, code); break;
    case ID_TOOLBAR: if ((code = uui_toolbar_take_code(&g_tb)) > 0) command(a, code); break;
    case ID_SIDEBAR:
        if (reason == UUI_REASON_DROP) { side_dropped(); break; }
        // A thumb drag's every motion lands here too, and the panel reads files: the bar and the wheel choose nothing.
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;
        build_view(); fill_panel(); log_list("folder");
        break;
    case ID_WINBAR:  if (uui_infobar_take(&g_winbar)) command(a, CMD_INSTALL); break;
    case ID_GRID:
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;   // as the sidebar's
        sync_sel();
        if (g_grid.selected != g_panel_for) { g_panel_for = g_grid.selected; g_pscroll = 0; }
        fill_panel();
        if ((code = uui_grid_take(&g_grid)) >= 0) command(a, CMD_RUN);
        break;
    case ID_TABLE:
        // As the sidebar's; a column's new width is saved once, at the release.
        if (reason == UUI_REASON_MOTION || reason == UUI_REASON_WHEEL) break;
        sync_sel();
        if (g_table.selected != g_panel_for) { g_panel_for = g_table.selected; g_pscroll = 0; }
        // A header click re-sorted the table, or a column was chosen or moved: the other view and the file follow.
        if (g_table.sort_col != g_sort || (g_table.sort_dir < 0) != g_sort_desc) {
            if (g_table.sort_col >= 0) { g_sort = g_table.sort_col; g_sort_desc = g_table.sort_dir < 0; }
            build_view();
            save_state();
            log_list("sort");
        }
        if (uui_table_take_layout_changed(&g_table)) save_state();
        fill_panel();
        break;
    case ID_SEARCH:
        if (query_changed()) fill_panel();
        break;
    case ID_DRIVEC: drive_c_chosen(); break;
    case ID_CD: cd_chosen(0); break;
    case ID_CD_LETTER: cd_chosen(1); break;
    case ID_RUNMENU:
        if ((code = uui_menubar_take_code(&g_runmenu)) > 0) command(a, code);
        break;
    default: break;
    }
    uapp_redraw(a);
}

static void on_action(struct uapp *a, int code) {
    if (code == ID_RUN) command(a, CMD_RUN);
    if (code == ID_CALLS) command(a, CMD_CALLS);
    if (code == ID_PROMPT) command(a, CMD_PROMPT);
    if (code == ID_INI && cur()) open_ini();
    if (code == ID_ADDFILE) pick_dll(cur());
    // The arrow's menu, opened on its release (as a context menu is) ABOVE Run: the footer is the
    // window's bottom edge, and a menu dropped under it would leave the window. Opened once to learn its
    // height, then where it goes.
    if (code == ID_RUN_MORE) {
        int n = (int)(sizeof run_items / sizeof run_items[0]), x, y, w, h;
        uui_menubar_set_bounds(&g_runmenu, 0, 0, uapp_width(a), uapp_height(a));
        uui_menubar_open_at(&g_runmenu, run_items, n, g_run.x, g_run.y + g_run.h);
        if (uui_menubar_popup_rect(&g_runmenu, 0, &x, &y, &w, &h))
            uui_menubar_open_at(&g_runmenu, run_items, n, g_run.x, g_run.y - h);
    }
    if (code == ID_INI) fill_panel();
    uapp_redraw(a);
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    int code, at = g_focus.current;
    if (uui_menubar_key(&g_menu, key, &code)) {
        if (code > 0) command(a, code);
        uapp_redraw(a);
        return;
    }
    switch (key) {
    case KEY_F4: command(a, CMD_PROPS); break;
    case KEY_F5: command(a, CMD_REFRESH); break;
    case 0x06: uui_focus_set(&g_focus, RING_SEARCH); break;                      // Ctrl+F
    case 27:                                                                      // Esc clears the search
        if (at == RING_SEARCH) {
            uui_textbox_set_text(&g_search, "");
            uui_focus_set(&g_focus, RING_LIST);
        }
        break;
    case '\n': case '\r':                                                         // Enter runs the program shown
        if (at == RING_SEARCH || (g_details && at == RING_LIST)) command(a, CMD_RUN);
        break;
    default: break;
    }
    sync_sel();
    if (query_changed()) fill_panel();
    else if (cur_index() != g_panel_for) { g_panel_for = cur_index(); g_pscroll = 0; fill_panel(); }
    uapp_redraw(a);
}

// A few programs a tick, so a big folder fills in rather than holding the
// window shut. 0 when there was nothing left to check.
static int on_tick(struct uapp *a) {
    int did = 0;
    struct udrive_msg m;
    int mounted = 0;
    while (udrive_take_reply(&m)) mounted |= m.verb == UDRIVE_MOUNT_IMAGE && !m.result;
    if (mounted) {                               // a drive's disc image: its programs can be listed now
        find_programs();
        build_sidebar();
        build_view();
        did = 1;
    }
    if (take_job()) did = 1;                     // done, though its post was lost
    if (!g_job && checks_pending() && ask_next()) did = 1;   // (a --show checks its own first)
    if (settle()) did = 1;                       // a start whose answers were all kept
    if (did) {
        sidebar_follow();
        build_view();
        fill_panel();
        uapp_redraw(a);
    }
    return uui_toolbar_tick(&g_tb) | did;
}

static void consume_show(void);

// A batch of answers back from the worker (POST_ASKED): the list and the sidebar as they now stand.
static int on_user(struct uapp *a, int code, int arg) {
    (void)arg;
    if (code != POST_ASKED) return 0;
    if (!take_job()) return 1;                   // on_tick() took it already
    settle();
    sidebar_follow();
    build_view();
    fill_panel();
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
        int sel = uui_tree_selected_id(&g_side), sys = id_sys(sel), base = id_base(sel), cat = is_cat_id(base);
        // The folder or category chosen before, by its path: where the list has it now.
        char *path = cat ? strdup(cat_of_id(base)) : base >= 0 && base < g_nfolders ? strdup(g_folders[base].path) : 0;
        w16_folders_free(g_folders, g_nfolders);
        g_folders = now;
        g_nfolders = n;
        now = 0;
        n = 0;
        folders_changed(-1);                     // the category table again too
        if (path) {
            base = -1;
            int c = cat ? rcat_find(path, strlen(path)) : -1;
            if (c >= 0) base = CAT_ID0 + c;
            for (int i = 0; !cat && i < g_nfolders; i++)
                if (!strcmp(g_folders[i].path, path)) base = i;
            free(path);
        }
        select_folder_in(sys, base);
        command(a, CMD_REFRESH);
        int now_sel = uui_tree_selected_id(&g_side);
        const char *label = "?";
        for (int i = 0; i < g_side.count; i++)
            if (g_rows[i].id == now_sel && g_rows[i].kind != UUI_TREE_HEADER) label = g_rows[i].label;
        ulogf("retrolauncher: folders read again, chosen %s\n", label);   // for a test
    }
    w16_folders_free(now, n);
    for (int i = 0; i < g_nprog; i++) if (g_prog[i].checked) read_last(&g_prog[i]);
    uapp_redraw(a);
}

// A right-click on a folder in the sidebar: its menu, for that folder -- or a category's own: New
// sub-category..., Rename... (everything in and under it follows), Move to. ARMED on the press and
// opened on the release (uui_menubar_open_at()'s rule); the menu is the toolkit's
// (uapp_popup_menu()), its rows and state this app's.
static int g_ctx_armed = -1, g_ctx_arm_sys, g_ctx_x, g_ctx_y;   // the folder, while armed

static unsigned ctx_flags(void *w, int code) { (void)w; return item_flags(code); }
static int ctx_run(void *w, int code) {
    command(w, code);
    return 0;   // no widget changed: nobody is told
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    // A double click on a row of the table runs it (the grid reports its own).
    if ((buttons & 0x1) && g_details && uui_table_double_click(&g_table, x, y) >= 0) {
        command(a, CMD_RUN);
        uapp_redraw(a);
    }
    g_ctx_armed = -1;
    if (!(buttons & 0x2)) return;
    int row = uui_tree_hit(&g_side, x, y);
    if (row < 0 || row >= g_side.count || g_rows[row].kind == UUI_TREE_HEADER) return;
    int f = id_base(g_rows[row].id);
    if ((f < 0 || f >= g_nfolders) && !is_cat_id(f)) return;   // All, or a CD-ROM drive: no folder of the list
    g_ctx_armed = f;
    g_ctx_arm_sys = id_sys(g_rows[row].id);
    g_ctx_x = x;
    g_ctx_y = y;
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    int f = g_ctx_armed;
    g_ctx_armed = -1;
    if (f == -1) return;
    g_ctx_folder = f;
    g_ctx_sys = g_ctx_arm_sys;
    struct uui_ctxmenu_src src = { a, folder_items + FOLDER_CTX_FIRST, FOLDER_CTX_COUNT, ctx_flags, ctx_run };
    if (is_cat_id(f)) {
        src.items = cat_ctx_items;
        src.count = (int)(sizeof cat_ctx_items / sizeof cat_ctx_items[0]);
    }
    uapp_popup_menu(&src, 0, g_ctx_x, g_ctx_y);
    uapp_redraw(a);
}

static void on_open(struct uapp *a) { g_app = a; }

static void default_size(int *w, int *h) {
    *w = ugfx_char_w() * 110;
    *h = ugfx_char_h() * 40;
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
            int at = -1, sys = SYS_WIN;          // shown in its own system's section
            for (int i = 0; i < g_nprog; i++)
                if (!strcmp(g_prog[i].path, line)) {
                    if (!g_prog[i].checked) check(&g_prog[i]);
                    else if (g_prog[i].stale) recheck(&g_prog[i]);   // placed by w16's answer as it is now
                    g_prog[i].shown = 1;
                    at = i;
                }
            build_sidebar();
            if (at >= 0 && listed_sys(&g_prog[at]) == SYS_DOS) sys = SYS_DOS;
            select_folder_in(sys, k);
            build_view();
            for (int i = 0; i < g_nview; i++)
                if (!strcmp(g_prog[g_view[i]].path, line)) select_row(i);
            fill_panel();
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
    else if (act == ULAUNCH_SIDE1) show_calls(path);
    else if (act == ULAUNCH_SIDE2) {
        request_show(path);
        char *args[] = { "retrolauncher", 0 };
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
    uui_menubar_init(&g_menu, menu_bar, (int)(sizeof menu_bar / sizeof menu_bar[0]));
    g_menu.item_flags = item_flags;
    uui_menubar_init(&g_runmenu, 0, 0);
    g_runmenu.item_flags = item_flags;
    uui_toolbar_init(&g_tb, tb_items, (int)(sizeof tb_items / sizeof tb_items[0]));
    g_tb.item_flags = item_flags;
    g_tb.overflow = 1;
    uui_tree_init(&g_side, 0, 0, 0, 0, g_rows, 0);
    uui_tree_set_on_toggle(&g_side, cat_toggled, 0);
    uui_tree_set_reorder(&g_side, side_can_drag, side_can_insert, 0);
    uui_tree_set_row_drop(&g_side, side_can_drop_on);
    rcat_load();
    uui_grid_init(&g_grid, ugfx_char_w() * 12, ugfx_char_h() * 4 + 36);
    g_grid.cell = tile;
    uui_textbox_init(&g_search, "");
    g_search.placeholder = "Search programs";
    uui_table_init(&g_table, 0, 0, 0, 0, COLS, COL_COUNT, table_cell, 0);
    uui_table_set_compare(&g_table, table_cmp);
    uui_table_set_icon(&g_table, table_icon);
    uui_table_set_dot(&g_table, table_dot);
    uui_table_set_columns_mode(&g_table, UUI_TABLE_COLS_COLUMN);
    load_state();
    set_ring_list();
    g_ring[RING_SEARCH] = (struct uui_focusable){ &g_search, &uui_textbox_focus_ops };
    g_ring[RING_SIDE] = (struct uui_focusable){ &g_side, &uui_tree_ops };
    uui_focus_init(&g_focus, g_ring, 3);
    uui_focus_set(&g_focus, RING_LIST);
    for (int i = 0; i < NSET; i++) uui_dropdown_init(&g_dd[i], 0, 0, 0, 0, g_dd_items[i], 1);
    uui_dropdown_init(&g_ddc, 0, 0, 0, 0, g_dc_items, 1);
    uui_dropdown_init(&g_dcd, 0, 0, 0, 0, g_cd_items, 1);
    uui_dropdown_init(&g_dcl, 0, 0, 0, 0, g_cdl_items, 1);
    for (int i = 0; i < NDOS; i++) uui_dropdown_init(&g_dos[i], 0, 0, 0, 0, g_dos_items[i], 1);
    uui_button_init(&g_prompt, 0, 0, 0, 0, "Open DOS prompt here", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_PROMPT);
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
    uui_button_init(&g_run, 0, 0, 0, 0, "Run", UUI_ROLE(accent), UUI_ROLE(accent_text), ID_RUN);
    uui_button_init(&g_run_more, 0, 0, 0, 0, "\xe2\x96\xbe", UUI_ROLE(accent), UUI_ROLE(accent_text), ID_RUN_MORE);
    uui_button_init(&g_ini, 0, 0, 0, 0, "Make one...", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_INI);
    uui_button_init(&g_addfile, 0, 0, 0, 0, "Add file...", UUI_ROLE(accent), UUI_ROLE(accent_text), ID_ADDFILE);
    uui_button_init(&g_calls, 0, 0, 0, 0, "Calls it imports...", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_CALLS);
    uui_stackbar_init(&g_bar, 3);
    uui_sbar_init(&g_psb);
    uui_stackbar_add(&g_bar, "Work", 0);
    uui_stackbar_add(&g_bar, "Partly", 0);
    uui_stackbar_add(&g_bar, "Missing", 0);
    uui_statusbar_init(&g_sb);
    g_sb.count = 3;
    g_sb.panes[0].text = g_st_count; g_sb.panes[0].chars = 18;
    g_sb.panes[1].text = g_st_runs;  g_sb.panes[1].chars = 10;
    g_sb.panes[2].text = g_st_need;  g_sb.panes[2].chars = 26;
    uui_infobar_init(&g_winbar, "win16", "Windows is not installed on drive C:.", "Install Windows...");
    windows_check(g_def.drive_c);
    retro_cache_load(g_def.drive_c);
    find_programs();
    cat_menu_follow();
    build_sidebar();
    uui_tree_select_id(&g_side, -1);
    g_side.top = 0;                              // chosen before the first layout: the tree had no height to scroll in
    build_view();
    fill_panel();
    consume_show();

    struct uapp_desc desc = {
        .title        = "Retro Launcher",
        .app_id       = "retrolauncher",
        .on_size      = default_size,
        .flags        = UAPP_SINGLE_INSTANCE | UAPP_RESIZABLE,
        // From the font, as layout() is: the sidebar (20 'n'), a grid of
        // at least one tile and a bit (16), the details panel (34) -- a
        // fixed 640 let the panel slide over the sidebar at 1.5x.
        .min_w        = ugfx_char_w() * (20 + 16 + 34) + 2,
        .min_h        = ugfx_char_h() * 20,
        .widgets      = g_widgets,
        .widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]),
        .tick_ms      = 50,
        .on_tick      = on_tick,
        .on_user      = on_user,
        .on_open      = on_open,
        .on_press     = on_press,
        .on_release   = on_release,
        .on_focus     = on_focus,
        .on_draw      = on_draw,
        .on_widget    = on_widget,
        .on_action    = on_action,
        .on_key       = on_key,
        .focus        = &g_focus,
    };
    return uapp_run(&desc);
}
