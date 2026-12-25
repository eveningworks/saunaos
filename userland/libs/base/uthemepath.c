// Where a theme's file is, and the font it names -- see base/uthemepath.h.
#include "base/uthemepath.h"
#include "base/uconf.h"
#include "base/udatadir.h"
#include "base/usetting.h"
#include "etc_config.h"
#include "knum.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int utheme_stem_ok(const char *stem) {
    size_t n = stem ? strlen(stem) : 0;
    if (n == 0 || n >= UTHEME_STEM_MAX) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = stem[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return 0;
    }
    return 1;
}

static int stem_path(const char *dir, const char *stem, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s/%s.theme", dir, stem);
    return n > 0 && (size_t)n < cap;
}

// The person's folder, or 0 for root (base/uconf.h's rule: a root
// process never reads or writes a person's files).
int utheme_user_dir(char *out, size_t cap) {
    if (geteuid() == 0) return 0;
    char *p = udatadir_home(UTHEME_USER_DIR);
    int ok = p && strlen(p) < cap;
    if (ok) strlcpy(out, p, cap);
    free(p);
    return ok;
}

int utheme_dir(int i, char *out, size_t cap) {
    if (i < 0) return 0;
    if (utheme_user_dir(out, cap)) { if (i-- == 0) return 1; }
    const char *fixed[] = { UTHEME_LOCAL_DIR, UTHEME_SHIPPED_DIR };
    if (i >= 2) return 0;
    strlcpy(out, fixed[i], cap);
    return 1;
}

int utheme_path(const char *stem, char *out, size_t cap) {
    if (!utheme_stem_ok(stem)) return 0;
    char dir[UTHEME_PATH_MAX];
    // THROUGH THE CONFIG CACHE, not access(): it remembers a missing file
    // too, and the theme is read through it next anyway -- so a desktop
    // that trusts the cache (base/uconf.h) asks the disk nothing here.
    for (int i = 0; utheme_dir(i, dir, sizeof dir); i++) {
        if (!stem_path(dir, stem, out, cap)) continue;
        struct etc_config_buf buf;
        int there = uconf_load(out, &buf);
        etc_config_buf_free(&buf);
        if (there) return 1;
    }
    return 0;
}

int utheme_font(char *face, size_t cap, int *px) {
    char v[SETTING_ABI_VALUE_MAX] = "", path[UTHEME_PATH_MAX], size[16] = "";
    if (usetting_get("desktop.theme_font", v, sizeof v) > 0 && !strcmp(v, "off")) return 0;
    if (usetting_get("desktop.theme", v, sizeof v) <= 0 || !utheme_path(v, path, sizeof path)) return 0;
    struct etc_config_buf buf;
    if (!uconf_load(path, &buf)) return 0;
    int ok = etc_config_buf_get_in(&buf, "font", "face", face, (uint32_t)cap);
    etc_config_buf_get_in(&buf, "font", "size", size, sizeof size);
    etc_config_buf_free(&buf);
    uint32_t n;
    // A FILE NAME, never a path: the theme may be anyone's.
    if (!ok || !utheme_stem_ok(face) || !k_parse_u32(size, &n) || n < 8 || n > 32) return 0;
    *px = (int)n;
    return 1;
}
