// Theme files -- see ui/utheme_file.h and docs/design/theme-design.md.
#include "ui/utheme_file.h"
#include "ui/ustyle.h"
#include "base/uconf.h"
#include "base/usetting.h"
#include "base/udatadir.h"
#include "knum.h"
#include "rt/sys.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define ROLE(k, l, g, f) { k, l, g, (uint16_t)offsetof(struct utheme, f) }
const struct utheme_role utheme_roles[] = {
    ROLE("titlebar",               "Title bar",             "Window frame", titlebar),
    ROLE("titlebar_text",          "Title text",            "Window frame", titlebar_text),
    ROLE("titlebar_inactive",      "Title bar, inactive",   "Window frame", titlebar_inactive),
    ROLE("titlebar_inactive_text", "Title text, inactive",  "Window frame", titlebar_inactive_text),
    ROLE("caption_bg",             "Caption buttons",       "Window frame", caption_bg),
    ROLE("border",                 "Window and menu frame", "Window frame", border),
    ROLE("window_bg",              "Window ground",         "Pages and controls", window_bg),
    ROLE("panel_bg",               "Page",                  "Pages and controls", panel_bg),
    ROLE("control_bg",             "Control face",          "Pages and controls", control_bg),
    ROLE("field_bg",               "Field",                 "Pages and controls", field_bg),
    ROLE("card_bg",                "Cards on a page",       "Pages and controls", card_bg),
    ROLE("bar_bg",                 "Menu and status bars",  "Pages and controls", bar_bg),
    ROLE("chrome",                 "Command bars",          "Pages and controls", chrome),
    ROLE("tab_rest",               "Resting tab",           "Pages and controls", tab_rest),
    ROLE("outline",                "Control outline",       "Pages and controls", outline),
    ROLE("separator",              "Separator",             "Pages and controls", separator),
    ROLE("text",                   "Text",                  "Text and selection", text),
    ROLE("text_muted",             "Muted text",            "Text and selection", text_muted),
    ROLE("accent",                 "Accent",                "Text and selection", accent),
    ROLE("accent_text",            "Text on accent",        "Text and selection", accent_text),
    ROLE("selection_bg",           "Selection",             "Text and selection", selection_bg),
    ROLE("selection_text",         "Text on selection",     "Text and selection", selection_text),
    ROLE("accent_soft",            "Accent wash",           "Text and selection", accent_soft),
    ROLE("find_hit",               "Search match",          "Text and selection", find_hit),
    ROLE("find_hit_current",       "Current match",         "Text and selection", find_hit_current),
    ROLE("tooltip_bg",             "Tooltip",               "Text and selection", tooltip_bg),
    ROLE("tooltip_text",           "Tooltip text",          "Text and selection", tooltip_text),
    ROLE("action_nav",             "Navigate",              "Command colours", action[UTHEME_ACT_NAV]),
    ROLE("action_view",            "View",                  "Command colours", action[UTHEME_ACT_VIEW]),
    ROLE("action_create",          "Create",                "Command colours", action[UTHEME_ACT_CREATE]),
    ROLE("action_edit",            "Edit",                  "Command colours", action[UTHEME_ACT_EDIT]),
    ROLE("action_danger",          "Danger",                "Command colours", action[UTHEME_ACT_DANGER]),
    ROLE("action_arrange",         "Arrange",               "Command colours", action[UTHEME_ACT_ARRANGE]),
    ROLE("action_media",           "Media",                 "Command colours", action[UTHEME_ACT_MEDIA]),
    ROLE("danger_bg",              "Danger button",         "Command colours", danger_bg),
    ROLE("severity_error",         "Error",                 "Command colours", severity[UTHEME_SEV_ERROR]),
    ROLE("severity_warning",       "Warning",               "Command colours", severity[UTHEME_SEV_WARNING]),
};
const int utheme_role_count = sizeof utheme_roles / sizeof utheme_roles[0];

uint32_t *utheme_role_ptr(struct utheme *t, int role) {
    if (role < 0 || role >= utheme_role_count) return 0;
    return (uint32_t *)((char *)t + utheme_roles[role].offset);
}

// THE ROLES THAT ARE ANOTHER ONE'S COLOUR until a theme gives them their
// own: read so, edited so, and left out of a saved file while they are.
static const struct { uint16_t role, of; } FOLLOWS[] = {
#define FOLLOW(role, of) { offsetof(struct utheme, role), offsetof(struct utheme, of) }
    FOLLOW(selection_text, text), FOLLOW(accent_soft, selection_bg), FOLLOW(card_bg, field_bg),
#undef FOLLOW
};
#define FOLLOW_COUNT (int)(sizeof FOLLOWS / sizeof FOLLOWS[0])

static uint32_t *role_at(struct utheme *t, uint16_t offset) { return (uint32_t *)((char *)t + offset); }

static int following(struct utheme *t, const uint32_t *role) {
    for (int i = 0; i < FOLLOW_COUNT; i++)
        if (role_at(t, FOLLOWS[i].role) == role) return !(t->own_roles & (1u << i));
    return 0;
}

void utheme_role_set(struct utheme *t, int role, uint32_t rgb) {
    uint32_t *mine = utheme_role_ptr(t, role);
    if (!mine) return;
    for (int i = 0; i < FOLLOW_COUNT; i++) {
        uint32_t *p = role_at(t, FOLLOWS[i].role), *of = role_at(t, FOLLOWS[i].of);
        // REMEMBERED, not read off the colours: a colour dragged past
        // another role's would take that one along from there.
        if (of == mine && following(t, p)) *p = rgb;
        if (p == mine) t->own_roles = (uint8_t)(rgb == *of ? t->own_roles & ~(1u << i) : t->own_roles | (1u << i));
    }
    *mine = rgb;
}

const char *const utheme_bundle_names[UTHEME_BUNDLE_COUNT] = {
    "desktop.corners", "desktop.taskbar.theme", "system.cursor.theme",
    "desktop.wallpaper.type", "desktop.wallpaper", "desktop.background_colour",
    "desktop.transparency", "desktop.shadows",
    "desktop.taskbar.height", "desktop.start.button", "desktop.start.layout",
    "desktop.menu_spacing",
};

int utheme_parse_colour(const char *s, uint32_t *out) {
    if (!s) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        int d = k_hex_digit(s[i]);
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;
    }
    if (s[6]) return 0;
    *out = v;
    return 1;
}

int utheme_stem_from_name(const char *name, char *out, size_t cap) {
    size_t n = 0;
    for (const char *p = name; *p && n + 1 < cap; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
        else if (n && out[n - 1] != '-') out[n++] = '-';
    }
    while (n && out[n - 1] == '-') n--;
    out[n] = '\0';
    return utheme_stem_ok(out);
}

static int stem_path(const char *dir, const char *stem, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s/%s.theme", dir, stem);
    return n > 0 && (size_t)n < cap;
}

int utheme_is_shipped(const char *stem) {
    char p[UTHEME_PATH_MAX];
    return utheme_stem_ok(stem) && stem_path(UTHEME_SHIPPED_DIR, stem, p, sizeof p) &&
           access(p, F_OK) == 0;
}

int utheme_own_path(const char *stem, char *out, size_t cap) {
    char dir[UTHEME_PATH_MAX];
    if (!utheme_stem_ok(stem)) return 0;
    if (utheme_user_dir(dir, sizeof dir)) {
        char *made = udatadir_prepare(UTHEME_USER_DIR "/x");   // its folders, the person's
        free(made);
        mkdir(dir, 0755);
    } else if (geteuid() == 0) {
        strlcpy(dir, UTHEME_LOCAL_DIR, sizeof dir);   // root's are the machine's
    } else {
        return 0;   // no folder of the person's: /etc/themes is not theirs
    }
    return stem_path(dir, stem, out, cap);
}

int utheme_is_own(const char *stem) {
    char dir[UTHEME_PATH_MAX], p[UTHEME_PATH_MAX];
    if (!utheme_stem_ok(stem)) return 0;
    if (!utheme_user_dir(dir, sizeof dir)) {
        if (geteuid() != 0) return 0;
        strlcpy(dir, UTHEME_LOCAL_DIR, sizeof dir);
    }
    return stem_path(dir, stem, p, sizeof p) && access(p, F_OK) == 0;
}

static int word_of(const char *v, const char *const *words, int n, int *out) {
    for (int i = 0; i < n; i++) if (!strcmp(v, words[i])) { *out = i; return 1; }
    return 0;
}

static const char *const CAPTION_WORD[UTHEME_CAPTION_COUNT] = { "disc", "rect", "quiet", "round", "parts" };
static const char *const ALIGN_WORD[] = { "left", "center" };
static const char *const WEIGHT_WORD[] = { "normal", "bold" };
#define PAD_MIN 4
#define PAD_MAX 20

// Where the pictures of the theme at `path` are: a folder beside the file
// with its stem -- or, `[style] pictures=`, another theme's, which is what a
// theme saved from one with pictures names. "" when there is none.
static void picture_dir(const char *path, const struct etc_config_buf *buf, char *out, size_t cap) {
    char stem[UTHEME_STEM_MAX];
    if (etc_config_buf_get_in(buf, "style", "pictures", stem, sizeof stem) && utheme_stem_ok(stem)) {
        char dir[UTHEME_PATH_MAX];
        for (int i = 0; utheme_dir(i, dir, sizeof dir); i++)
            if (snprintf(out, cap, "%s/%s", dir, stem) < (int)cap && access(out, F_OK) == 0) return;
        out[0] = '\0';
        return;
    }
    size_t n = strlen(path), ext = strlen(".theme");
    if (n <= ext || n - ext >= cap || strcmp(path + n - ext, ".theme")) { out[0] = '\0'; return; }
    memcpy(out, path, n - ext);
    out[n - ext] = '\0';
}

int utheme_load_path(const char *path, struct utheme *out, struct utheme_bundle *b,
                     int *rejected) {
    utheme_default(out);
    if (b) memset(b, 0, sizeof *b);
    int bad = 0;
    struct etc_config_buf doc, *buf = &doc;
    if (!uconf_load(path, buf)) return 0;

    char v[SETTING_ABI_VALUE_MAX];
    if (etc_config_buf_get(buf, "Name", v, sizeof v) && v[0])
        strlcpy(out->name, v, sizeof out->name);
    for (int i = 0; i < FOLLOW_COUNT; i++) *role_at(out, FOLLOWS[i].role) = UUI_COLOR_UNSET;
    out->own_roles = 0;
    for (int r = 0; r < utheme_role_count; r++) {
        if (!etc_config_buf_get(buf, utheme_roles[r].key, v, sizeof v)) continue;
        if (!utheme_parse_colour(v, utheme_role_ptr(out, r))) bad++;
    }
    for (int i = 0; i < FOLLOW_COUNT; i++) {
        uint32_t *p = role_at(out, FOLLOWS[i].role);
        if (*p == UUI_COLOR_UNSET) *p = *role_at(out, FOLLOWS[i].of);
        else out->own_roles |= (uint8_t)(1u << i);
    }
    // The "none" slots follow the text, as the default's do.
    out->action[UTHEME_ACT_NONE] = out->text;
    out->severity[UTHEME_SEV_NONE] = out->text;

    int w;
    if (etc_config_buf_get_in(buf, "frame", "caption_buttons", v, sizeof v)) {
        if (word_of(v, CAPTION_WORD, UTHEME_CAPTION_COUNT, &w)) out->caption_style = (uint8_t)w; else bad++;
    }
    if (etc_config_buf_get_in(buf, "frame", "title_align", v, sizeof v)) {
        if (word_of(v, ALIGN_WORD, 2, &w)) out->title_align = (uint8_t)w; else bad++;
    }
    if (etc_config_buf_get_in(buf, "frame", "title_weight", v, sizeof v)) {
        if (word_of(v, WEIGHT_WORD, 2, &w)) out->title_bold = (uint8_t)w; else bad++;
    }
    if (etc_config_buf_get_in(buf, "frame", "titlebar_pad", v, sizeof v)) {
        uint32_t pad;
        if (k_parse_u32(v, &pad) && pad >= PAD_MIN && pad <= PAD_MAX) out->titlebar_pad = (uint8_t)pad;
        else bad++;
    }
    for (int i = 0; b && i < UTHEME_BUNDLE_COUNT; i++)
        etc_config_buf_get_in(buf, "apply", utheme_bundle_names[i], b->value[i], sizeof b->value[i]);
    char dir[UTHEME_PATH_MAX];
    picture_dir(path, buf, dir, sizeof dir);
    out->style = ustyle_from_conf(buf, dir, &bad);
    etc_config_buf_free(buf);
    if (rejected) *rejected = bad;
    return 1;
}

int utheme_load(const char *stem, struct utheme *out, struct utheme_bundle *b) {
    char path[UTHEME_PATH_MAX];
    if (!utheme_path(stem, path, sizeof path)) { utheme_default(out); return 0; }
    return utheme_load_path(path, out, b, 0);
}

static int save_as(const char *path, const struct utheme *t, const struct utheme_bundle *b,
                   const char *description, const char *pictures) {
    char tmp[UTHEME_PATH_MAX + 8];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return 0;
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    fprintf(f, "# SaunaOS theme -- docs/design/theme-design.md\nName=%s\n", t->name);
    if (description && description[0]) fprintf(f, "Description=%s\n", description);
    const char *group = "";
    struct utheme copy = *t;
    for (int r = 0; r < utheme_role_count; r++) {
        if (strcmp(group, utheme_roles[r].group)) {
            group = utheme_roles[r].group;
            fprintf(f, "\n# %s\n", group);
        }
        // Left out while they are another role's, so they go on following it.
        if (following(&copy, utheme_role_ptr(&copy, r))) continue;
        fprintf(f, "%s=%06X\n", utheme_roles[r].key, (unsigned)(*utheme_role_ptr(&copy, r) & 0xFFFFFF));
    }
    fprintf(f, "\n[frame]\ncaption_buttons=%s\ntitle_align=%s\ntitlebar_pad=%u\n",
            CAPTION_WORD[t->caption_style < UTHEME_CAPTION_COUNT ? t->caption_style : 0], ALIGN_WORD[t->title_align ? 1 : 0],
            (unsigned)t->titlebar_pad);
    if (t->title_bold) fputs("title_weight=bold\n", f);
    if (pictures[0]) fprintf(f, "\n[style]\npictures=%s\n", pictures);
    fputs(ustyle_source(t->style), f);
    int any = 0;
    for (int i = 0; b && i < UTHEME_BUNDLE_COUNT; i++) {
        if (!b->value[i][0]) continue;
        if (!any++) fprintf(f, "\n[apply]\n");
        fprintf(f, "%s=%s\n", utheme_bundle_names[i], b->value[i]);
    }
    if (fclose(f) != 0) { unlink(tmp); return 0; }
    // A rename does not replace a file here (base/urecent.c).
    unlink(path);
    return sys_rename(tmp, path) == 0;
}

int utheme_save(const char *path, const struct utheme *t, const struct utheme_bundle *b, const char *description) {
    return save_as(path, t, b, description, ustyle_pictures(t->style));
}

int utheme_import(const char *stem, const struct utheme *t, const struct utheme_bundle *b, int *lost) {
    char path[UTHEME_PATH_MAX], dir[UTHEME_PATH_MAX];
    *lost = 0;
    if (!utheme_own_path(stem, path, sizeof path)) return 0;
    int has = ustyle_pictures(t->style)[0] != 0;
    if (has) {
        strlcpy(dir, path, sizeof dir);
        dir[strlen(dir) - strlen(".theme")] = '\0';
        mkdir(dir, 0755);   // there already is fine: the copies say what went wrong
        *lost = ustyle_copy_pictures(t->style, dir);
    }
    return save_as(path, t, b, "Imported", has ? stem : "");
}

// WHAT A THEME CHANGED IS GIVEN BACK WHEN IT IS LEFT: the person's own
// file remembers, for each setting a theme wrote, what was there before
// and what was written. The next theme that does not name the setting puts
// the first back -- unless the person has changed it since, which is
// theirs. A theme after a theme keeps the value from before the first.
// (The font needs none of this: base/uthemepath.h.)
#define BEFORE "theme-before.conf"

// Is what setting `i` holds a theme's doing? `was` is then what to give back.
static int theme_wrote(int i, char *now, char *was, size_t cap) {
    const char *name = utheme_bundle_names[i];
    char wrote[SETTING_ABI_VALUE_MAX] = "";
    uconf_get_in(BEFORE, "wrote", name, wrote, sizeof wrote);
    return usetting_get(name, now, cap) > 0 && wrote[0] && !strcmp(wrote, now) &&
           uconf_get_in(BEFORE, "was", name, was, cap);
}

static void give_back(int i) {
    char now[SETTING_ABI_VALUE_MAX] = "", was[SETTING_ABI_VALUE_MAX] = "";
    // Refused (what it Requires= is not so now): still owed, to the next theme.
    if (theme_wrote(i, now, was, sizeof now) && usetting_set(utheme_bundle_names[i], was) <= 0) return;
    if (uconf_get_in(BEFORE, "wrote", utheme_bundle_names[i], now, sizeof now) && now[0])
        uconf_set_in(BEFORE, "wrote", utheme_bundle_names[i], "");
}

static int bundle_apply(int i, const char *want) {
    const char *name = utheme_bundle_names[i];
    char now[SETTING_ABI_VALUE_MAX] = "", was[SETTING_ABI_VALUE_MAX] = "";
    int ours = theme_wrote(i, now, was, sizeof now);
    if (usetting_set(name, want) <= 0) return 0;
    if (!now[0]) return 1;
    uconf_set_in(BEFORE, "was", name, ours ? was : now);
    uconf_set_in(BEFORE, "wrote", name, want);
    return 1;
}

int utheme_apply(const char *stem) {
    struct utheme t;
    struct utheme_bundle b;
    if (!utheme_load(stem, &t, &b)) return -1;
    int n = 0;
    // Backwards, and before anything is written: a setting refuses a value
    // while the one it Requires= does not hold (the colour, once the type is
    // a picture again).
    for (int i = UTHEME_BUNDLE_COUNT - 1; i >= 0; i--) if (!b.value[i][0]) give_back(i);
    for (int i = 0; i < UTHEME_BUNDLE_COUNT; i++) if (b.value[i][0]) n += bundle_apply(i, b.value[i]);
    // A theme brings its own title bar; the pick of another is made after it.
    usetting_set("desktop.titlebar", "theme");
    char now[UTHEME_STEM_MAX] = "";
    int in_use = usetting_get("desktop.theme", now, sizeof now) && !strcmp(now, stem);
    usetting_set("desktop.theme", stem);
    if (in_use) usetting_touch();      // the same name, its file edited: nobody would read it again
    return n;
}
