// w16prefs.h -- how a Win16 program runs: the defaults in ~/.config/win16.conf
// and one program's own overrides in ~/.config/win16/<key>.conf, as ONE TABLE
// (base/uprefs.h) that w16 and Retro Launcher both read, so
// they cannot disagree about a key or its default. A program's overrides
// file holds only the keys it overrides; a missing key is "the default".
//
// Also where a program's LAST RUN is recorded (~/.local/state/win16/<key>.last),
// which w16 writes and the launcher shows: "<seconds> ended" or "<seconds>
// stopped <why>", then a line each for what more is known --
//   missing USER.7 ExitWindows    the call w16 lacked that stopped it
//   zero USER.7 ExitWindows       a call w16 lacked, answered 0 (one each, in order)
//   trace ~/.local/state/win16/...      the trace the run wrote
#define W16_LAST_MISSING "missing "
#define W16_LAST_ZERO    "zero "
#define W16_LAST_TRACE   "trace "
// A DOS program's record adds its exit code and WHAT IT USED, one line each, in the order first seen --
//   exit 0                        the code it ended with (INT 21h 4Ch's AL)
//   used mode 13                  a BIOS video mode it set, or a VESA one (101...), in hex (each once)
//   used speaker|sb|fm|midi|mouse the PC speaker, the Sound Blaster's DSP, the OPL, MIDI out, the mouse
//   used dpmi|xms|ems 7424        the most of each memory it held at once, in KB
//   refused emm386                it looked for EMM386 and quit, or switched the CPU itself: it wants HIMEM only
// -- which Retro Launcher's DOS panel shows as "What it used at its last run".
#define W16_LAST_EXIT    "exit "
#define W16_LAST_USED    "used "
#define W16_LAST_REFUSED "refused "

#ifndef W16PREFS_H
#define W16PREFS_H

#include <stdint.h>
#include "base/uprefs.h"
#include "ui/ucrt.h"

#define W16_CONF        "win16.conf"
#define W16_PROG_DIR    "win16"
// Each call w16 answers, a section per call ("## USER.121 ..."), generated from
// the comments above its handler (tools/gen/gen_w16_calls.py)
#define W16_CALLS_DOC   "/usr/share/doc/windows/calls.md"
// ...and each call it does NOT answer that Windows 3.11's own programs import
// (userland/utils/w16/missing16.c)
#define W16_MISSING_DOC "/usr/share/doc/windows/missing.md"
// The person's state folder (users stage D1c, base/udatadir.h): a program's
// last run, its trace, the launcher's hand-off; root's is /var/lib/win16.
const char *w16_state_dir(void);
#define W16_STATE_DIR   w16_state_dir()
#define W16_PATH_MAX    128
// A per-program file's path: a folder in the home, then a key of up to
// W16_PATH_MAX. One that does not fit comes back EMPTY, never cut.
#define W16_PROG_PATH   (W16_PATH_MAX + 160)

// The scale: Auto, then the steps, as quarters (4 = 1x, 6 = 1.5x, 12 = 3x)
// in w16_prefs_scale_q[]. Between whole steps the METHOD says how a pixel
// is spread over 1.5 of the screen's: hard and uneven, smoothed, or
// doubled first and then smoothed down (sharp-bilinear) -- the three
// DOSBox and RetroArch offer.
enum { W16_SCALE_AUTO, W16_SCALE_1, W16_SCALE_1_25, W16_SCALE_1_5, W16_SCALE_1_75, W16_SCALE_2,
       W16_SCALE_2_5, W16_SCALE_3, W16_SCALE_COUNT };
extern const int w16_prefs_scale_q[W16_SCALE_COUNT];   // [W16_SCALE_AUTO] is 0
enum { W16_METHOD_SHARP, W16_METHOD_PIXELS, W16_METHOD_SMOOTH };
// Fullscreen in the program's own screen mode: on a CRT, on any display that takes it, or never.
enum { W16_OWNMODE_AUTO, W16_OWNMODE_ALWAYS, W16_OWNMODE_NEVER };
enum { W16_FRAME_31, W16_FRAME_DESKTOP };
enum { W16_VER_310, W16_VER_311, W16_VER_300 };
enum { W16_FAULT_BOX, W16_FAULT_REPORT };
// Whose fonts a program's text is drawn in: Windows 3.11's own .FON files
// from C:\WINDOWS\SYSTEM where they are there, else SaunaOS's stand-ins.
enum { W16_FONTS_WIN311, W16_FONTS_STANDIN };
// Whose sounds an event plays: what WIN.INI's [sounds] names on drive C:
// where it is there (else SaunaOS's own), SaunaOS's own always, or none --
// Off answers that there is no wave device at all.
enum { W16_SOUNDS_WIN311, W16_SOUNDS_SAUNAOS, W16_SOUNDS_OFF };
// What a program's Help opens in: SaunaOS's Help Viewer, or Windows' own WINHELP.EXE run under w16 when
// drive C: has it (the viewer when it does not).
enum { W16_HELP_VIEWER, W16_HELP_WINHELP };
// How many colours the display has: 256, as w16 draws by default, or Windows 3.11's 16-colour VGA, whose
// driver dithered a brush of any other colour (gdi16.c's dither, measured against the reference).
enum { W16_COLORS_256, W16_COLORS_16 };
// How a TrueType face's letters are drawn: smoothed, or with hard edges, each pixel in or out, as
// Windows 3.1's rasterizer drew them -- the layout the same either way.
enum { W16_TT_SMOOTH, W16_TT_HARD };
// What a call w16 lacks does: stop the program with the Application Error box, or answer 0 and let it go
// on (`--skip-missing`), each call so answered named in its last-run record.
enum { W16_MISSING_STOP, W16_MISSING_ZERO };

#define W16_DRIVES 22                // D: to Y:, the letters between C: and Z:
#define W16_LABEL_MAX 12             // a volume label: FAT's eleven characters and the NUL

// What the File Manager's Open does with a Windows 3.x program: run it,
// run it unless calls it uses are missing (then the run card), always
// show the card, or show it in the launcher.
enum { W16_FROM_RUN, W16_FROM_CHECK, W16_FROM_ASK, W16_FROM_SHOW };

// A DOS PROGRAM'S MACHINE (Retro Launcher's MS-DOS page and DOS panel): how fast it runs, as a machine of the
// day -- Auto (real mode paced, protected mode as fast as it goes), a fixed count of instructions per
// emulated millisecond from w16_dos_speed_cycles[], or as fast as the host goes -- the sound card it finds,
// how much memory above the first megabyte, and the memory manager: EMM386 with expanded memory, EMM386
// NOEMS, both of which put real mode in V86, or HIMEM alone, real mode as the CPU starts it -- with
// w16's DPMI host, or without one, so a DOS extender switches to protected mode by itself.
enum { W16_DOS_AUTO, W16_DOS_8088, W16_DOS_286, W16_DOS_386SX, W16_DOS_386DX, W16_DOS_486, W16_DOS_PENTIUM,
       W16_DOS_MAX, W16_DOS_SPEED_COUNT };
extern const uint32_t w16_dos_speed_cycles[W16_DOS_SPEED_COUNT];   // 0 for Auto and As fast as it goes
enum { W16_SB16, W16_SBPRO2, W16_SB2, W16_ADLIB, W16_SPEAKER, W16_DOS_SOUND_COUNT };
enum { W16_MEM_4, W16_MEM_8, W16_MEM_16, W16_MEM_32, W16_MEM_64, W16_DOS_MEM_COUNT };
enum { W16_MGR_EMM386, W16_MGR_NOEMS, W16_MGR_HIMEM, W16_MGR_NODPMI, W16_DOS_MGR_COUNT };
extern const uint32_t w16_dos_mem_mb[W16_DOS_MEM_COUNT];
// Their names as a person reads them -- Retro Launcher's panel and the DOS window's Machine menu -- and the
// short ones a row's current value shows.
extern const char *const w16_dos_speed_names[W16_DOS_SPEED_COUNT];   // "Like a 286, 12 MHz"
extern const char *const w16_dos_speed_short[W16_DOS_SPEED_COUNT];   // "286"
extern const char *const w16_dos_sound_names[W16_DOS_SOUND_COUNT];
extern const char *const w16_dos_mem_names[W16_DOS_MEM_COUNT];
extern const char *const w16_dos_mgr_names[W16_DOS_MGR_COUNT];
extern const char *const w16_dos_mgr_short[W16_DOS_MGR_COUNT];
// Fullscreen's picture: as large as the screen takes with its shape kept, or its lines a whole number of
// the screen's each (DOSBox Staging's integer_scaling = vertical), the shape kept the same way.
enum { W16_FIT_SCREEN, W16_FIT_WHOLE, W16_FIT_COUNT };
extern const char *const w16_dos_fit_names[W16_FIT_COUNT];        // "Fit the screen", "Whole steps"
// Reduce flicker (dos16.h's dos16_steady()): on once the program is seen blinking what it draws, always, never.
enum { W16_STEADY_AUTO, W16_STEADY_ON, W16_STEADY_OFF, W16_STEADY_COUNT };
extern const char *const w16_dos_steady_names[W16_STEADY_COUNT];  // "Auto", "On", "Off"
// The processor a DOS program finds (DOSBox's cputype): a 486, or a 386 for a program that needs one.
enum { W16_CPU_386, W16_CPU_486, W16_DOS_CPU_COUNT };
extern const char *const w16_dos_cpu_names[W16_DOS_CPU_COUNT];    // "386", "486"
// The second sound card, beside the first: none, or a Gravis Ultrasound (userland/utils/w16/gus16.c).
enum { W16_SOUND2_NONE, W16_SOUND2_GUS, W16_DOS_SOUND2_COUNT };
extern const char *const w16_dos_sound2_names[W16_DOS_SOUND2_COUNT];   // "None", "Gravis Ultrasound"
// The 3D card beside the VGA: none, or a 3dfx Voodoo Graphics for Glide games (docs/design/voodoo-design.md).
enum { W16_3D_NONE, W16_3D_VOODOO, W16_DOS_3D_COUNT };
extern const char *const w16_dos_3d_names[W16_DOS_3D_COUNT];      // "None", "3dfx Voodoo Graphics"
// The video card: the VGA with our VESA BIOS, or a Tseng ET4000 -- the same plus its own 256-colour modes,
// which Windows 3.11's "Super VGA" driver needs (userland/utils/w16/et4k16.c).
enum { W16_VIDEO_VGA, W16_VIDEO_ET4000, W16_DOS_VIDEO_COUNT };
extern const char *const w16_dos_video_names[W16_DOS_VIDEO_COUNT];   // "VGA + VESA BIOS", "Tseng ET4000"

struct w16_prefs {
    int scale;                       // W16_SCALE_*
    int frame;                       // W16_FRAME_*
    int version;                     // W16_VER_*: what GetVersion tells
    int on_fault;                    // W16_FAULT_*
    int trace;                       // log every call to w16_trace_path()
    char drive_c[W16_PATH_MAX];      // drive C:; INI files live in its WINDOWS
    int method;                      // W16_METHOD_*: how a fractional scale is drawn
    int fonts;                       // W16_FONTS_*
    // Drives D: to Y:, each a folder or "" -- C: is drive_c, Z: all of SaunaOS.
    char drive[W16_DRIVES][W16_PATH_MAX];
    int from_files;                  // W16_FROM_*
    int add_folder;                  // a program run from elsewhere adds its folder to the launcher
    int sounds;                      // W16_SOUNDS_*
    int help;                        // W16_HELP_*
    int colors;                      // W16_COLORS_*
    int truetype;                    // W16_TT_*
    int missing;                     // W16_MISSING_*
    // ITS OWN CD, a folder or a disc image (an .iso, mounted as it starts),
    // at `cd_letter` -- over the drive every program has at that letter.
    char cd[W16_PATH_MAX];
    char cd_letter[2];
    // ITS FLOPPY in drive A: -- a FAT12/16 image (an .img), mounted writable
    // as it starts, in the window's own folder (w16.c's mount_floppy()).
    char floppy[W16_PATH_MAX];
    int sound_drv;                   // SOUND.DRV's notes played (Minesweeper's)
    char cd_drives[W16_DRIVES + 1];  // the letters of D:-Y: that are CD-ROM drives, as MSCDEX tells them
    char label[W16_DRIVES][W16_LABEL_MAX];   // D: to Y:'s volume labels, "" for the folder's name
    // The CRT screen effect over the program's client area, and its look
    // (kept while off) -- ucrt.h's keys, `effect` and `crt_*`.
    int effect;
    struct ucrt_look crt;
    int jit;                         // translate a Win386 program's 32-bit code (userland/utils/w16/jit16.c)
    int dos_speed;                   // W16_DOS_* speed
    int dos_sound;                   // W16_SB16...W16_SPEAKER
    int dos_memory;                  // W16_MEM_*: extended memory, XMS and DPMI together
    int dos_manager;                 // W16_MGR_*: EMS at INT 67h, and V86 mode or real mode
    int dos_cpu;                     // W16_CPU_*
    int dos_3d;                      // W16_3D_*
    int dos_sound2;                  // W16_SOUND2_*
    int dos_video;                   // W16_VIDEO_*
    int dos_fullscreen;              // the DOS window opens fullscreen: Alt+Enter's last word, kept
    int dos_fit;                     // W16_FIT_*: how fullscreen's picture is sized
    int dos_lock;                    // the pointer locks once the program takes the mouse: Ctrl+F10's last word, kept
    int dos_steady;                  // W16_STEADY_*: Reduce flicker; Auto's finding is written as On
    int own_mode;                    // W16_OWNMODE_*: every program's, never one's own
    int dos_fps;                     // the DOS window's frame-rate readout shown: every program's, never one's own
};

// THE KEYS A PROGRAM MAY OVERRIDE, by their place in w16_prefs_keys --
// which is each one's bit in w16_prefs_overridden(). The table is indexed
// by these, so a key added here is a key placed there. The effect's eight
// (ucrt.h's UCRT_PREF_KEYS) are overridden as a group.
enum w16_prog_key {
    W16K_SCALE, W16K_FRAME, W16K_VERSION, W16K_ON_FAULT, W16K_TRACE, W16K_DRIVE_C, W16K_METHOD,
    W16K_FONTS, W16K_SOUNDS, W16K_HELP, W16K_COLORS, W16K_MISSING, W16K_CD, W16K_CD_LETTER, W16K_JIT,
    W16K_DOS_SPEED, W16K_DOS_SOUND, W16K_DOS_MEMORY, W16K_DOS_MANAGER, W16K_DOS_FULLSCREEN, W16K_DOS_FIT,
    W16K_DOS_LOCK, W16K_DOS_CPU, W16K_DOS_SOUND2, W16K_DOS_3D, W16K_DOS_VIDEO, W16K_DOS_STEADY, W16K_FLOPPY, W16K_EFFECT, W16K_PROGRAM_END = W16K_EFFECT + UCRT_PREF_KEY_COUNT,
};
#define W16_EFFECT_BIT W16K_EFFECT
#define W16_EFFECT_MASK (((1ull << UCRT_PREF_KEY_COUNT) - 1) << W16_EFFECT_BIT)
// What a DOS window writes of its own accord as it runs: no sign that anybody set the program up.
#define W16_KEPT_MASK (1ull << W16K_DOS_FULLSCREEN | 1ull << W16K_DOS_LOCK | 1ull << W16K_DOS_STEADY)

// The keys a program's own file may override, and the whole defaults table.
extern const struct uprefs w16_prefs_defaults;
// The short name a program goes by -- its NE description less "Microsoft "
// and "Windows ", anything from "(c)", a version, "Copyright" or a colon
// on, and a closing "Application": "Hearts", the launcher's row and the Volume panel's row. Allocated.
char *w16_short_title(const char *description);
extern const struct upref w16_prefs_keys[];
extern const int w16_prefs_program_keys;   // the first N keys are per-program

// A program's key: its path with '/' as '_', the leading one dropped --
// two copies of a program in two folders are two programs.
void w16_prog_key(const char *exe, char *out, int cap);
void w16_prog_conf(const char *exe, char *out, int cap);    // its overrides file
void w16_prog_last(const char *exe, char *out, int cap);    // its last-run record
void w16_prog_modes3d(const char *exe, char *out, int cap); // its 3D modes with no compiled loop (voodoo16_write_missed())
void w16_trace_path(const char *exe, char *out, int cap);   // where its trace goes
// Its picture for Retro Launcher, a QOI each, the first that is there shown: the one a person chose; its title
// screen, kept from the run that found it; a scene of its last run, until there is a title (w16's pic16.h).
enum { W16_PIC_OWN, W16_PIC_TITLE, W16_PIC_SCENE, W16_PIC_COUNT };
void w16_prog_picture(const char *exe, int which, char *out, int cap);
// The name the launcher shows for a program, kept in its overrides file ("" when it has none: the
// launcher's own); setting "" takes it away. 0, or -1 when the file could not be written.
void w16_prog_name(const char *exe, char *out, int cap);
int  w16_prog_set_name(const char *exe, const char *name);

// Drive C:'s WINDOWS folder, or with `system` its SYSTEM folder inside it, as it is spelt on disk
// (names matched without case, as w16 matches them): 0 and the path in `out`, or -1 when it is not
// there. `create` makes what is missing, spelt WINDOWS and SYSTEM -- where a program's missing DLL
// is copied to (Retro Launcher's Add file..., w16's "needs a file").
int w16_windows_dir(const char *drive_c, int system, int create, char *out, int cap);

// Does `dir` hold an entry `name`, matched without case as w16 matches names?
int w16_dir_has(const char *dir, const char *name);
// Is `exe` Windows' own WIN.COM -- so named, beside a SYSTEM folder holding USER.EXE? 1 and the folder
// above it in `parent` (its drive C:, so it is C:\WINDOWS\WIN.COM), else 0.
int w16_is_windows_com(const char *exe, char *parent, int cap);
// What `exe` has before its own file: Windows' WIN.COM drive C: above its folder and HIMEM only (WIN386
// refuses our EMM386's V86 mode, dos16_refused_emm()); any other program the defaults as they are.
void w16_prefs_program_defaults(struct w16_prefs *p, const char *exe);

// Is `d` (D to Y, either case) one of the CD-ROM drives `cd_drives` names? Its folder is not asked.
int w16_prefs_is_cd(const struct w16_prefs *p, char d);

// A character a volume label may hold, upper-cased (A-Z, 0-9, _, - and space), or 0.
int w16_label_char(char c);
// Drive `d`'s volume label into `out` (W16_LABEL_MAX): its `label_X` when set, else the last part of
// `root` (its folder) -- DOSBox labels a mounted folder so, and a CD copied to /home/DKMMSCIE stays the
// disc DKMMSCIE -- upper-cased, only what a FAT label may hold; "" or NULL `root` (Z:, the whole tree)
// is SAUNAOS. 0 when nothing is left.
int w16_drive_label(const struct w16_prefs *p, char d, const char *root, char *out);

// Drive C:'s default, <home>/Win16 -- under the person's home, so no
// table constant (udir_home(), users stage D1).
const char *w16_default_drive_c(void);
// An empty drive_c becomes w16_default_drive_c(): after uprefs_defaults().
void w16_prefs_fill(struct w16_prefs *p);
// The defaults, then w16_prefs_program_defaults(), then the program's overrides (exe NULL: the
// defaults alone), then w16_prefs_fill().
void w16_prefs_load(struct w16_prefs *p, const char *exe);

// Which of the per-program keys `exe`'s own file sets, as a bit each.
uint64_t w16_prefs_overridden(const char *exe);
// ...and those of them somebody chose, without what its DOS window keeps by itself.
uint64_t w16_prefs_chosen(const char *exe);

// Writes `exe`'s overrides file: the keys in `mask` from `p`, nothing else
// (an empty mask removes it). 0, or -1 when it could not be written.
int w16_prefs_save_program(const char *exe, const struct w16_prefs *p, uint64_t mask);

// `exe`'s own screen effect: "off" (the look kept), a preset by its
// ucrt_effect_word, or "custom" (on, the look the file holds), its other
// overrides untouched. 0, or -1
// for a word that is none of those or a file that could not be written.
int w16_prefs_save_effect(const char *exe, const char *word);
// ONE of `exe`'s own keys set to `word` as its file spells it (`dos_speed` `486`, `dos_fullscreen` `on`), its
// other overrides untouched -- for hlpbroker, saving what a sandboxed w16's window changed. Only the keys
// in `allowed` (a bit per enum w16_prog_key) and only a word the key takes: 0, or -1 for anything else
// and for a file that could not be written.
int w16_prefs_save_word(const char *exe, const char *key, const char *word, uint64_t allowed);
// One of the DEFAULTS' keys set to `word` for every program -- for hlpbroker, saving what a sandboxed w16's
// window changed. Only `dos_fps` (on, off): 0, or -1 for anything else and for a file that could not be written.
int w16_prefs_save_default_word(const char *key, const char *word);
// The word `value` is written as for program key `k` (BOOL and WORD keys), NULL for none.
const char *w16_prefs_word(int k, int value);

// THE LAUNCHER'S FOLDERS, as many as there are: `folders=N` and
// folderI / folderI_name / folderI_cat in ~/.config/win16.conf; with no
// `folders`, the samples (Windows and DOS) and drive C. `name` "" is "named
// for its folder"; `cat` is the launcher's category it is listed under, a
// path ("Games/Shooters", a flat name a top-level one), NULL or "" for none.
struct w16_folder { char *path, *name, *cat; };
int  w16_folders_load(struct w16_folder **out);              // how many; *out allocated
int  w16_folders_save(const struct w16_folder *f, int n);    // 0, or -1
void w16_folders_free(struct w16_folder *f, int n);

// Auto's scale, in quarters: the step nearest this screen's width over
// 1280, so a 3.1 program looks as big as on a 1280-wide screen -- 1920
// gives 1.5x, 2560 2x, 3840 3x. 4 (1x) when the width is not known.
int w16_prefs_auto_q(void);

// The version words: what GetVersion's AX and the DOS version answer.
uint16_t w16_prefs_winver(const struct w16_prefs *p);

// What a call is, as Markdown, for Retro Launcher's About, Why? and What?
// and `w16 --why`: `key` ("USER.161")'s section of the calls page, else of
// the missing calls' page, else a card of what is known -- `name` and
// `kind` (either NULL or "?" when not known). Allocated; *len its length;
// *from W16_DOC_CALLS, W16_DOC_MISSING or W16_DOC_MADE. NULL only out of
// memory. A sandboxed caller unveils both pages first.
enum { W16_DOC_MADE, W16_DOC_CALLS, W16_DOC_MISSING };
char *w16_call_doc(const char *key, const char *name, const char *kind, int *len, int *from);

#endif
