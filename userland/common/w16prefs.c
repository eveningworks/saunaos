// w16prefs.c -- the settings table w16 and Retro Launcher
// share (w16prefs.h).
#include "common/w16prefs.h"
#include "base/udatadir.h"

#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "base/uconf.h"
#include "base/umd.h"
#include "query_abi.h"
#include "rt/sys.h"
#include "base/udirs.h"
#include "base/uappend.h"

static const char *const SCALE_WORDS[] = { "auto", "1", "1.25", "1.5", "1.75", "2", "2.5", "3" };
const int w16_prefs_scale_q[W16_SCALE_COUNT] = { 0, 4, 5, 6, 7, 8, 10, 12 };
static const char *const OWNMODE_WORDS[] = { "auto", "always", "never" };
static const char *const METHOD_WORDS[] = { "sharp", "pixels", "smooth" };
static const char *const FRAME_WORDS[] = { "win31", "desktop" };
static const char *const VERSION_WORDS[] = { "3.10", "3.11", "3.00" };
static const char *const FAULT_WORDS[] = { "box", "report" };
static const char *const FONTS_WORDS[] = { "win311", "standin" };
static const char *const FROM_WORDS[] = { "run", "check", "ask", "show" };
static const char *const SOUNDS_WORDS[] = { "win311", "saunaos", "off" };
static const char *const HELP_WORDS[] = { "viewer", "winhelp" };
static const char *const COLORS_WORDS[] = { "256", "16" };
static const char *const TT_WORDS[] = { "smooth", "hard" };
static const char *const MISSING_WORDS[] = { "stop", "zero" };
static const char *const DOS_SPEED_WORDS[] = { "auto", "8088", "286", "386sx", "386dx", "486", "pentium", "max" };
static const char *const DOS_SOUND_WORDS[] = { "sb16", "sbpro2", "sb2", "adlib", "speaker" };
static const char *const DOS_MEM_WORDS[] = { "4", "8", "16", "32", "64" };
static const char *const DOS_FIT_WORDS[] = { "fit", "whole" };
static const char *const DOS_STEADY_WORDS[] = { "auto", "on", "off" };
static const char *const DOS_MGR_WORDS[] = { "emm386", "noems", "himem", "nodpmi" };
static const char *const DOS_CPU_WORDS[] = { "386", "486" };
static const char *const DOS_SOUND2_WORDS[] = { "none", "gus" };
static const char *const DOS_3D_WORDS[] = { "none", "voodoo" };
static const char *const DOS_VIDEO_WORDS[] = { "vga", "et4000" };
// Instructions per emulated millisecond, roughly as DOSBox's cycles for each machine; the 386SX is the
// 3000 w16 ran everything at before there was a choice.
const uint32_t w16_dos_speed_cycles[W16_DOS_SPEED_COUNT] = { 0, 300, 1500, 3000, 7800, 26800, 60000, 0 };
const uint32_t w16_dos_mem_mb[W16_DOS_MEM_COUNT] = { 4, 8, 16, 32, 64 };
// The canvas's S1: speed named for a machine of the day.
const char *const w16_dos_speed_names[W16_DOS_SPEED_COUNT] = {
    "Auto: 386SX, faster for 32-bit programs", "Like an 8088, 4.77 MHz", "Like a 286, 12 MHz", "Like a 386SX, 16 MHz",
    "Like a 386DX, 33 MHz", "Like a 486DX2, 66 MHz", "Like a Pentium, 90 MHz", "As fast as it goes" };
const char *const w16_dos_speed_short[W16_DOS_SPEED_COUNT] = { "Auto", "8088", "286", "386SX", "386DX",
                                                               "486DX2", "Pentium", "Fastest" };
const char *const w16_dos_sound_names[W16_DOS_SOUND_COUNT] = { "Sound Blaster 16", "Sound Blaster Pro 2",
                                                               "Sound Blaster 2.0", "AdLib only", "PC speaker only" };
const char *const w16_dos_mem_names[W16_DOS_MEM_COUNT] = { "4 MB", "8 MB", "16 MB", "32 MB", "64 MB" };
const char *const w16_dos_mgr_names[W16_DOS_MGR_COUNT] = { "EMM386: EMS, V86 mode", "EMM386 NOEMS: V86 mode",
                                                           "HIMEM only: real mode", "HIMEM, no DPMI host" };
const char *const w16_dos_mgr_short[W16_DOS_MGR_COUNT] = { "EMM386", "EMM386 NOEMS", "HIMEM only", "HIMEM, no DPMI" };
const char *const w16_dos_fit_names[W16_FIT_COUNT] = { "Fit the screen", "Whole steps" };
const char *const w16_dos_steady_names[W16_STEADY_COUNT] = { "Auto", "On", "Off" };
const char *const w16_dos_cpu_names[W16_DOS_CPU_COUNT] = { "386", "486" };
const char *const w16_dos_sound2_names[W16_DOS_SOUND2_COUNT] = { "None", "Gravis Ultrasound" };
const char *const w16_dos_3d_names[W16_DOS_3D_COUNT] = { "None", "3dfx Voodoo Graphics" };
const char *const w16_dos_video_names[W16_DOS_VIDEO_COUNT] = { "VGA + VESA BIOS", "Tseng ET4000" };

static int is_abs_path(const char *v) { return v[0] == '/' || v[0] == 0; }

// Drive letters from D to Y, each once, in either case.
static int is_drive_letters(const char *v) {
    for (const char *p = v; *p; p++) {
        char u = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
        if (u < 'D' || u > 'Y') return 0;
        for (const char *q = v; q < p; q++)
            if ((*q & ~0x20) == u) return 0;
    }
    return 1;
}

static int is_one_drive_letter(const char *v) { return v[0] && !v[1] && is_drive_letters(v); }

// What a FAT volume label may hold, at most its eleven characters; either case, as it is shown upper-cased.
int w16_label_char(char c) {
    char u = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    return (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == '-' || u == ' ' ? u : 0;
}

static int is_label(const char *v) {
    size_t n = 0;
    for (const char *p = v; *p; p++, n++)
        if (!w16_label_char(*p)) return 0;
    return n < W16_LABEL_MAX;
}

#define DRIVE_KEY(l, i) UPREF_TEXT_KEY("drive_" #l, struct w16_prefs, drive[i], "", is_abs_path)
#define LABEL_KEY(l, i) UPREF_TEXT_KEY("label_" #l, struct w16_prefs, label[i], "", is_label)

// THE FIRST W16K_PROGRAM_END ARE A PROGRAM'S TO OVERRIDE, placed by enum
// w16_prog_key (w16prefs.h) -- a key put between them without its own
// name there overrides another's place, which -Woverride-init reports;
// drives D: to Y: and the rest are for every program alike.
const struct upref w16_prefs_keys[] = {
    [W16K_SCALE] = UPREF_WORD_KEY("scale", struct w16_prefs, scale, SCALE_WORDS, W16_SCALE_COUNT, W16_SCALE_AUTO),
    [W16K_FRAME] = UPREF_WORD_KEY("frame", struct w16_prefs, frame, FRAME_WORDS, 2, W16_FRAME_31),
    [W16K_VERSION] = UPREF_WORD_KEY("version", struct w16_prefs, version, VERSION_WORDS, 3, W16_VER_310),
    [W16K_ON_FAULT] = UPREF_WORD_KEY("on_fault", struct w16_prefs, on_fault, FAULT_WORDS, 2, W16_FAULT_BOX),
    [W16K_TRACE] = UPREF_BOOL_KEY("trace", struct w16_prefs, trace, 0),
    [W16K_DRIVE_C] = UPREF_TEXT_KEY("drive_c", struct w16_prefs, drive_c, "", is_abs_path),   // "": w16_default_drive_c()
    [W16K_METHOD] = UPREF_WORD_KEY("method", struct w16_prefs, method, METHOD_WORDS, 3, W16_METHOD_SHARP),
    [W16K_FONTS] = UPREF_WORD_KEY("fonts", struct w16_prefs, fonts, FONTS_WORDS, 2, W16_FONTS_WIN311),
    [W16K_SOUNDS] = UPREF_WORD_KEY("sounds", struct w16_prefs, sounds, SOUNDS_WORDS, 3, W16_SOUNDS_WIN311),
    [W16K_HELP] = UPREF_WORD_KEY("help", struct w16_prefs, help, HELP_WORDS, 2, W16_HELP_VIEWER),
    [W16K_COLORS] = UPREF_WORD_KEY("colors", struct w16_prefs, colors, COLORS_WORDS, 2, W16_COLORS_256),
    [W16K_MISSING] = UPREF_WORD_KEY("missing", struct w16_prefs, missing, MISSING_WORDS, 2, W16_MISSING_STOP),
    [W16K_CD] = UPREF_TEXT_KEY("cd", struct w16_prefs, cd, "", is_abs_path),
    [W16K_CD_LETTER] = UPREF_TEXT_KEY("cd_letter", struct w16_prefs, cd_letter, "D", is_one_drive_letter),
    [W16K_JIT] = UPREF_BOOL_KEY("jit", struct w16_prefs, jit, 1),
    [W16K_DOS_SPEED] = UPREF_WORD_KEY("dos_speed", struct w16_prefs, dos_speed, DOS_SPEED_WORDS, W16_DOS_SPEED_COUNT,
                                      W16_DOS_AUTO),
    [W16K_DOS_SOUND] = UPREF_WORD_KEY("dos_sound", struct w16_prefs, dos_sound, DOS_SOUND_WORDS, W16_DOS_SOUND_COUNT,
                                      W16_SB16),
    [W16K_DOS_MEMORY] = UPREF_WORD_KEY("dos_memory", struct w16_prefs, dos_memory, DOS_MEM_WORDS, W16_DOS_MEM_COUNT,
                                       W16_MEM_16),
    [W16K_DOS_MANAGER] = UPREF_WORD_KEY("dos_manager", struct w16_prefs, dos_manager, DOS_MGR_WORDS, W16_DOS_MGR_COUNT,
                                        W16_MGR_EMM386),
    [W16K_DOS_FULLSCREEN] = UPREF_BOOL_KEY("dos_fullscreen", struct w16_prefs, dos_fullscreen, 0),
    [W16K_DOS_FIT] = UPREF_WORD_KEY("dos_fit", struct w16_prefs, dos_fit, DOS_FIT_WORDS, W16_FIT_COUNT, W16_FIT_SCREEN),
    [W16K_DOS_LOCK] = UPREF_BOOL_KEY("dos_lock", struct w16_prefs, dos_lock, 0),
    [W16K_DOS_CPU] = UPREF_WORD_KEY("dos_cpu", struct w16_prefs, dos_cpu, DOS_CPU_WORDS, W16_DOS_CPU_COUNT,
                                    W16_CPU_486),
    [W16K_DOS_SOUND2] = UPREF_WORD_KEY("dos_sound2", struct w16_prefs, dos_sound2, DOS_SOUND2_WORDS,
                                       W16_DOS_SOUND2_COUNT, W16_SOUND2_NONE),
    [W16K_DOS_3D] = UPREF_WORD_KEY("dos_3d", struct w16_prefs, dos_3d, DOS_3D_WORDS, W16_DOS_3D_COUNT, W16_3D_NONE),
    [W16K_DOS_VIDEO] = UPREF_WORD_KEY("dos_video", struct w16_prefs, dos_video, DOS_VIDEO_WORDS, W16_DOS_VIDEO_COUNT,
                                      W16_VIDEO_VGA),
    [W16K_DOS_STEADY] = UPREF_WORD_KEY("dos_steady", struct w16_prefs, dos_steady, DOS_STEADY_WORDS, W16_STEADY_COUNT,
                                       W16_STEADY_AUTO),
    [W16K_FLOPPY] = UPREF_TEXT_KEY("floppy", struct w16_prefs, floppy, "", is_abs_path),
    [W16K_EFFECT] = UCRT_PREF_KEYS(struct w16_prefs, effect, crt),
    [W16K_PROGRAM_END] =
    DRIVE_KEY(d, 0), DRIVE_KEY(e, 1), DRIVE_KEY(f, 2), DRIVE_KEY(g, 3), DRIVE_KEY(h, 4), DRIVE_KEY(i, 5),
    DRIVE_KEY(j, 6), DRIVE_KEY(k, 7), DRIVE_KEY(l, 8), DRIVE_KEY(m, 9), DRIVE_KEY(n, 10), DRIVE_KEY(o, 11),
    DRIVE_KEY(p, 12), DRIVE_KEY(q, 13), DRIVE_KEY(r, 14), DRIVE_KEY(s, 15), DRIVE_KEY(t, 16), DRIVE_KEY(u, 17),
    DRIVE_KEY(v, 18), DRIVE_KEY(w, 19), DRIVE_KEY(x, 20), DRIVE_KEY(y, 21),
    UPREF_WORD_KEY("from_files", struct w16_prefs, from_files, FROM_WORDS, 4, W16_FROM_CHECK),
    UPREF_BOOL_KEY("add_folder", struct w16_prefs, add_folder, 1),
    UPREF_BOOL_KEY("sound_drv", struct w16_prefs, sound_drv, 1),
    UPREF_WORD_KEY("truetype", struct w16_prefs, truetype, TT_WORDS, 2, W16_TT_SMOOTH),
    UPREF_WORD_KEY("own_mode", struct w16_prefs, own_mode, OWNMODE_WORDS, 3, W16_OWNMODE_AUTO),
    UPREF_BOOL_KEY("dos_fps", struct w16_prefs, dos_fps, 0),
    UPREF_TEXT_KEY("cd_drives", struct w16_prefs, cd_drives, "", is_drive_letters),
    LABEL_KEY(d, 0), LABEL_KEY(e, 1), LABEL_KEY(f, 2), LABEL_KEY(g, 3), LABEL_KEY(h, 4), LABEL_KEY(i, 5),
    LABEL_KEY(j, 6), LABEL_KEY(k, 7), LABEL_KEY(l, 8), LABEL_KEY(m, 9), LABEL_KEY(n, 10), LABEL_KEY(o, 11),
    LABEL_KEY(p, 12), LABEL_KEY(q, 13), LABEL_KEY(r, 14), LABEL_KEY(s, 15), LABEL_KEY(t, 16), LABEL_KEY(u, 17),
    LABEL_KEY(v, 18), LABEL_KEY(w, 19), LABEL_KEY(x, 20), LABEL_KEY(y, 21),
};
_Static_assert(W16K_PROGRAM_END <= 64, "a program's keys are bits of w16_prefs_overridden()'s uint64_t");
const int w16_prefs_program_keys = W16K_PROGRAM_END;
const struct uprefs w16_prefs_defaults = {
    W16_CONF, w16_prefs_keys, (int)(sizeof w16_prefs_keys / sizeof w16_prefs_keys[0])
};

void w16_prog_key(const char *exe, char *out, int cap) {
    int n = 0;
    for (const char *p = exe[0] == '/' ? exe + 1 : exe; *p && n < cap - 1; p++)
        out[n++] = *p == '/' ? '_' : *p;
    out[n] = 0;
}

const char *w16_state_dir(void) {
    const char *d = udatadir_state_file("win16", "/var/lib/win16");
    return d ? d : "/var/lib/win16";
}

static void prog_file(const char *dir, const char *exe, const char *ext, char *out, int cap) {
    char key[W16_PATH_MAX];
    w16_prog_key(exe, key, sizeof key);
    int n = snprintf(out, (size_t)cap, "%s/%s%s", dir, key, ext);
    if (n < 0 || n >= cap) {
        static int said;   // W16_PROG_PATH: a cap that stays logs when it bites
        if (!said++) fprintf(stderr, "w16: %s/%s%s is past %d bytes -- that program's file is not used\n",
                              dir, key, ext, cap - 1);
        out[0] = 0;
    }
}

void w16_prog_conf(const char *exe, char *out, int cap) { prog_file(W16_PROG_DIR, exe, ".conf", out, cap); }
void w16_prog_last(const char *exe, char *out, int cap) { prog_file(W16_STATE_DIR, exe, ".last", out, cap); }
void w16_prog_modes3d(const char *exe, char *out, int cap) { prog_file(W16_STATE_DIR, exe, ".3dmodes", out, cap); }
void w16_prog_picture(const char *exe, int which, char *out, int cap) {
    static const char *const EXT[W16_PIC_COUNT] = { ".own.qoi", ".title.qoi", ".scene.qoi" };
    prog_file(W16_STATE_DIR, exe, EXT[which], out, cap);
}
void w16_trace_path(const char *exe, char *out, int cap) { prog_file(W16_STATE_DIR, exe, ".trace", out, cap); }

void w16_prog_name(const char *exe, char *out, int cap) {
    char path[W16_PROG_PATH];
    w16_prog_conf(exe, path, sizeof path);
    if (cap > 0 && (!path[0] || !uconf_get(path, "launcher_name", out, cap))) out[0] = 0;
}

int w16_prog_set_name(const char *exe, const char *name) {
    char path[W16_PROG_PATH];
    w16_prog_conf(exe, path, sizeof path);
    if (!path[0]) return -1;
    if (!name[0]) { uconf_unset(path, "launcher_name"); return 0; }
    return uconf_set(path, "launcher_name", name) ? 0 : -1;
}

// `dir`/`name` as `dir` spells it, found without case, into `out`; made as `name` when `create`.
static int child_dir(const char *dir, const char *name, int create, char *out, int cap) {
    DIR *d = opendir(dir);
    int found = 0;
    for (struct dirent *e; d && !found && (e = readdir(d)) != 0;)
        if (!strcasecmp(e->d_name, name)) {
            found = snprintf(out, (size_t)cap, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name) < cap;
            if (!found) break;
        }
    if (d) closedir(d);
    struct stat st;
    if (found) return stat(out, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
    if (!create || snprintf(out, (size_t)cap, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", name) >= cap)
        return -1;
    return mkdir(out, 0755) == 0 ? 0 : -1;
}

int w16_windows_dir(const char *drive_c, int system, int create, char *out, int cap) {
    char win[512];
    if (!drive_c[0]) return -1;
    if (create) mkdir(drive_c, 0755);
    if (child_dir(drive_c, "WINDOWS", create, win, sizeof win) < 0) return -1;
    if (!system) return snprintf(out, (size_t)cap, "%s", win) < cap ? 0 : -1;
    return child_dir(win, "SYSTEM", create, out, cap);
}

int w16_dir_has(const char *dir, const char *name) {
    DIR *d = opendir(dir);
    int found = 0;
    for (struct dirent *e; d && !found && (e = readdir(d)) != 0;) found = !strcasecmp(e->d_name, name);
    if (d) closedir(d);
    return found;
}

int w16_is_windows_com(const char *exe, char *parent, int cap) {
    const char *base = strrchr(exe, '/');
    char dir[W16_PATH_MAX], sys[W16_PATH_MAX];
    if (!base || strcasecmp(base + 1, "WIN.COM") || base == exe || (size_t)(base - exe) >= sizeof dir) return 0;
    snprintf(dir, sizeof dir, "%.*s", (int)(base - exe), exe);
    if (child_dir(dir, "SYSTEM", 0, sys, sizeof sys) < 0 || !w16_dir_has(sys, "USER.EXE")) return 0;
    const char *up = strrchr(dir, '/');
    if (!up) snprintf(parent, (size_t)cap, ".");
    else snprintf(parent, (size_t)cap, "%.*s", up == dir ? 1 : (int)(up - dir), dir);
    return 1;
}

void w16_prefs_program_defaults(struct w16_prefs *p, const char *exe) {
    char parent[W16_PATH_MAX];
    if (!exe || !w16_is_windows_com(exe, parent, sizeof parent)) return;
    snprintf(p->drive_c, sizeof p->drive_c, "%s", parent);
    p->dos_manager = W16_MGR_HIMEM;
    p->dos_video = W16_VIDEO_ET4000;               // its Setup's "Super VGA" modes are the ET4000's
}

int w16_prefs_is_cd(const struct w16_prefs *p, char d) {
    char u = d >= 'a' && d <= 'z' ? (char)(d - 32) : d;
    if (u < 'D' || u >= 'D' + W16_DRIVES) return 0;
    for (const char *c = p->cd_drives; *c; c++)
        if ((*c & ~0x20) == u) return 1;
    return 0;
}

int w16_drive_label(const struct w16_prefs *p, char d, const char *root, char *out) {
    char u = d >= 'a' && d <= 'z' ? (char)(d - 32) : d;
    const char *own = u >= 'D' && u < 'D' + W16_DRIVES ? p->label[u - 'D'] : "";
    const char *slash = root ? strrchr(root, '/') : 0;
    const char *base = own[0] ? own : root && root[0] && slash ? slash + 1 : "SAUNAOS";
    int n = 0;
    for (const char *c = base; *c && n < W16_LABEL_MAX - 1; c++) {
        char k = (char)w16_label_char(*c);
        // A folder's name keeps what a label may hold; a label set by hand keeps its spaces too.
        if (k && (k != ' ' || own[0])) out[n++] = k;
    }
    out[n] = 0;
    return n > 0;
}

const char *w16_default_drive_c(void) {
    static char dir[W16_PATH_MAX];
    if (!dir[0]) {
        const char *h = udir_home();
        snprintf(dir, sizeof dir, "%s/Win16", strcmp(h, "/") ? h : "");
    }
    return dir;
}

void w16_prefs_fill(struct w16_prefs *p) {
    if (!p->drive_c[0]) snprintf(p->drive_c, sizeof p->drive_c, "%s", w16_default_drive_c());
}

void w16_prefs_load(struct w16_prefs *p, const char *exe) {
    memset(p, 0, sizeof *p);
    uprefs_load(&w16_prefs_defaults, p);
    w16_prefs_program_defaults(p, exe);
    if (exe) {
        char path[W16_PROG_PATH];
        w16_prog_conf(exe, path, sizeof path);
        const struct uprefs own = { path, w16_prefs_keys, w16_prefs_program_keys };
        uprefs_read(&own, p);
    }
    w16_prefs_fill(p);
}

uint64_t w16_prefs_overridden(const char *exe) {
    char path[W16_PROG_PATH], v[W16_PATH_MAX];
    w16_prog_conf(exe, path, sizeof path);
    struct etc_config_buf buf;                   // loaded once: Retro Launcher asks this of every program it lists
    uint64_t mask = 0;
    if (uconf_load(path, &buf))
        for (int i = 0; i < w16_prefs_program_keys; i++)
            if (etc_config_buf_get_in(&buf, 0, w16_prefs_keys[i].key, v, sizeof v)) mask |= 1ull << i;
    etc_config_buf_free(&buf);
    return mask;
}

uint64_t w16_prefs_chosen(const char *exe) { return w16_prefs_overridden(exe) & ~W16_KEPT_MASK; }

int w16_prefs_save_program(const char *exe, const struct w16_prefs *p, uint64_t mask) {
    char path[W16_PROG_PATH];
    w16_prog_conf(exe, path, sizeof path);
    int ok = 1;
    for (int i = 0; i < w16_prefs_program_keys; i++) {
        if (mask & (1ull << i)) {
            const struct uprefs one = { path, &w16_prefs_keys[i], 1 };
            if (uprefs_save(&one, p, 0) < 0) ok = 0;
        } else {
            uconf_unset(path, w16_prefs_keys[i].key);
        }
    }
    return ok ? 0 : -1;
}

int w16_prefs_save_effect(const char *exe, const char *word) {
    int custom = !strcmp(word, "custom"), k = custom ? 0 : ucrt_effect_parse(word);
    if (k < 0) return -1;
    static struct w16_prefs own;                 // ~3 KB with the drives: not on the stack
    w16_prefs_load(&own, exe);
    own.effect = k > 0 || custom;                // custom: on, with the look the file holds
    if (k > 0) own.crt = ucrt_presets[k - 1];
    return w16_prefs_save_program(exe, &own, w16_prefs_overridden(exe) | W16_EFFECT_MASK);
}

const char *w16_prefs_word(int k, int value) {
    if (k < 0 || k >= w16_prefs_program_keys) return 0;
    const struct upref *u = &w16_prefs_keys[k];
    if (u->type == UPREF_BOOL) return value ? "on" : "off";
    if (u->type == UPREF_WORD && value >= 0 && value < u->hi) return u->words[value];
    return 0;
}

int w16_prefs_save_word(const char *exe, const char *key, const char *word, uint64_t allowed) {
    for (int k = 0; k < w16_prefs_program_keys; k++) {
        const struct upref *u = &w16_prefs_keys[k];
        if (strcmp(u->key, key)) continue;
        if (!(allowed & (1ull << k)) || (u->type != UPREF_BOOL && u->type != UPREF_WORD)) return -1;
        int v = -1;
        if (u->type == UPREF_BOOL) v = !strcmp(word, "on") ? 1 : !strcmp(word, "off") ? 0 : -1;
        else
            for (int i = 0; i < u->hi; i++)
                if (!strcmp(u->words[i], word)) v = i;
        if (v < 0) return -1;
        static struct w16_prefs own;                 // ~3 KB with the drives: not on the stack
        w16_prefs_load(&own, exe);
        *(int *)((char *)&own + u->off) = v;
        return w16_prefs_save_program(exe, &own, w16_prefs_overridden(exe) | 1ull << k);
    }
    return -1;
}

int w16_prefs_save_default_word(const char *key, const char *word) {
    int on = !strcmp(word, "on") ? 1 : !strcmp(word, "off") ? 0 : -1;
    if (strcmp(key, "dos_fps") || on < 0) return -1;
    static struct w16_prefs now, was;                // ~3 KB each with the drives: not on the stack
    memset(&now, 0, sizeof now);
    uprefs_load(&w16_prefs_defaults, &now);
    was = now;
    now.dos_fps = on;
    return uprefs_save(&w16_prefs_defaults, &now, &was) < 0 ? -1 : 0;
}

// --- the launcher's folders ----------------------------------------------------------

#define FOLDER_PATH 1024                             // a path read back from the file

static int add_folder(struct w16_folder **f, int *n, const char *path, const char *name, const char *cat) {
    struct w16_folder *g = realloc(*f, sizeof **f * (size_t)(*n + 1));
    if (!g) return -1;
    *f = g;
    g[*n].path = strdup(path);
    g[*n].name = strdup(name);
    g[*n].cat = strdup(cat);
    if (!g[*n].path || !g[*n].name || !g[*n].cat) {
        free(g[*n].path); free(g[*n].name); free(g[*n].cat);
        return -1;
    }
    (*n)++;
    return 0;
}

int w16_folders_load(struct w16_folder **out) {
    struct w16_folder *f = 0;
    int n = 0;
    char *v = malloc(FOLDER_PATH), *name = malloc(FOLDER_PATH), *cat = malloc(FOLDER_PATH), key[32];
    if (!v || !name || !cat) {
        free(v); free(name); free(cat);
        *out = 0;
        return 0;
    }
    if (uconf_get(W16_CONF, "folders", v, FOLDER_PATH)) {
        int count = atoi(v);
        for (int i = 1; i <= count; i++) {
            snprintf(key, sizeof key, "folder%d", i);
            if (!uconf_get(W16_CONF, key, v, FOLDER_PATH) || v[0] != '/') continue;
            snprintf(key, sizeof key, "folder%d_name", i);
            if (!uconf_get(W16_CONF, key, name, FOLDER_PATH)) name[0] = 0;
            snprintf(key, sizeof key, "folder%d_cat", i);
            if (!uconf_get(W16_CONF, key, cat, FOLDER_PATH)) cat[0] = 0;
            add_folder(&f, &n, v, name, cat);
        }
    } else {
        // Never saved: the samples, Windows' and DOS', and drive C.
        add_folder(&f, &n, "/usr/share/w16", "", "");
        add_folder(&f, &n, "/usr/share/w16/dos", "", "");
        add_folder(&f, &n, w16_default_drive_c(), "", "");
    }
    free(v);
    free(name);
    free(cat);
    *out = f;
    return n;
}

int w16_folders_save(const struct w16_folder *f, int n) {
    char v[16], key[32];
    int was = uconf_get(W16_CONF, "folders", v, sizeof v) ? atoi(v) : 0, ok = 1;
    snprintf(v, sizeof v, "%d", n);
    if (!uconf_set(W16_CONF, "folders", v)) ok = 0;
    for (int i = 1; i <= n; i++) {
        snprintf(key, sizeof key, "folder%d", i);
        if (!uconf_set(W16_CONF, key, f[i - 1].path)) ok = 0;
        snprintf(key, sizeof key, "folder%d_name", i);
        if (f[i - 1].name[0] ? !uconf_set(W16_CONF, key, f[i - 1].name) : (uconf_unset(W16_CONF, key), 0)) ok = 0;
        snprintf(key, sizeof key, "folder%d_cat", i);
        const char *cat = f[i - 1].cat ? f[i - 1].cat : "";
        if (cat[0] ? !uconf_set(W16_CONF, key, cat) : (uconf_unset(W16_CONF, key), 0)) ok = 0;
    }
    for (int i = n + 1; i <= was; i++) {
        snprintf(key, sizeof key, "folder%d", i);
        uconf_unset(W16_CONF, key);
        snprintf(key, sizeof key, "folder%d_name", i);
        uconf_unset(W16_CONF, key);
        snprintf(key, sizeof key, "folder%d_cat", i);
        uconf_unset(W16_CONF, key);
    }
    return ok ? 0 : -1;
}

void w16_folders_free(struct w16_folder *f, int n) {
    for (int i = 0; i < n; i++) { free(f[i].path); free(f[i].name); free(f[i].cat); }
    free(f);
}

int w16_prefs_auto_q(void) {
    struct query_display d;
    if (sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) < (int)sizeof d || !d.width) return 4;
    int want = (int)(d.width * 4 + 640) / 1280, best = 4;
    for (int i = W16_SCALE_1; i < W16_SCALE_COUNT; i++) {
        int q = w16_prefs_scale_q[i];
        if (abs(q - want) < abs(best - want)) best = q;
    }
    return best;
}

uint16_t w16_prefs_winver(const struct w16_prefs *p) {
    switch (p->version) {
    case W16_VER_311: return 0x0B03;             // GetVersion's AX: minor in the high byte
    case W16_VER_300: return 0x0003;
    default:          return 0x0A03;
    }
}

char *w16_short_title(const char *d) {
    for (int again = 1; again; ) {
        again = 0;
        static const char *const PREFIX[] = { "Microsoft ", "Windows " };
        for (int i = 0; i < 2; i++) {
            size_t n = strlen(PREFIX[i]);
            if (!strncmp(d, PREFIX[i], n) && d[n]) { d += n; again = 1; }
        }
    }
    char *t = strdup(d);
    if (!t) return 0;
    for (char *c = t; *c; c++)
        if (c > t && c[-1] == ' ' &&
            (!strncmp(c, "(c)", 3) || !strncmp(c, "(C)", 3) || !strncmp(c, "Copyright", 9) ||
             (c[0] == 'v' && c[1] >= '0' && c[1] <= '9'))) {
            c[-1] = 0;
            break;
        }
    // "Calculator: Developed by ...", "Notepad Application File": the name is what comes first.
    char *cut = strstr(t, ": ");
    if (cut && cut > t) *cut = 0;
    static const char *const TAIL[] = { " Application File", " Application" };
    for (int i = 0; i < 2; i++) {
        size_t n = strlen(TAIL[i]), l = strlen(t);
        if (l > n && !strcmp(t + l - n, TAIL[i])) t[l - n] = 0;
    }
    return t;
}

// --- what a call is ---------------------------------------------------------------

static char *slurp(const char *path, int *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char *t = 0;
    size_t n = 0, cap = 0, got;
    do {
        if (n + 4096 > cap) {
            char *g = realloc(t, cap = cap * 2 + 8192);
            if (!g) { free(t); fclose(f); return 0; }
            t = g;
        }
        got = fread(t + n, 1, cap - n, f);
        n += got;
    } while (got);
    fclose(f);
    *len = (int)n;
    return t;
}

static char *section_of(const char *path, const char *key, int *len) {
    int n = 0, off = 0, size = 0;
    char *doc = slurp(path, &size);
    if (doc) n = umd_section_find(doc, size, key, &off);
    if (!n) { free(doc); return 0; }
    memmove(doc, doc + off, (size_t)n);
    *len = n;
    return doc;
}

char *w16_call_doc(const char *key, const char *name, const char *kind, int *len, int *from) {
    char *s = section_of(W16_CALLS_DOC, key, len);
    *from = W16_DOC_CALLS;
    if (s) return s;
    *from = W16_DOC_MISSING;
    if ((s = section_of(W16_MISSING_DOC, key, len))) return s;
    *from = W16_DOC_MADE;
    int named = name && name[0] && strcmp(name, "?");
    char module[16] = "";
    snprintf(module, sizeof module, "%.*s", (int)strcspn(key, "."), key);
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "## %s %s\n\n**Not there yet:** a program that makes this call stops with "
             "Application Error, naming it.\n\n", key, named ? name : "");
    if (named) {
        int kinded = kind && kind[0] && strcmp(kind, "?");
        k_append(&t, "### What Windows 3.1 does\n\nNo description is written for "
                 "this call yet%s%s%s%s%s.\n\n### Why it is not there\n\nNo program run under w16 so far "
                 "has needed it, and none of Windows 3.11's own programs imports it.\n",
                 kinded ? "; it is one of " : "", kinded ? module : "", kinded ? "'s " : "",
                 kinded ? kind : "", kinded ? " calls" : "");
    } else
        k_append(&t, "### What it is\n\nw16 knows no name for this export of %s. "
                 "When %s is a DLL of the program's own, its calls are that DLL's, and w16 runs them "
                 "once it finds %s.DLL beside the program, or in C:\\WINDOWS\\SYSTEM or C:\\WINDOWS. "
                 "One of Windows' own modules has no export by this number in Wine's list of them.\n",
                 module, module, module);
    *len = (int)t.len;
    return uappend_take(&t);
}
