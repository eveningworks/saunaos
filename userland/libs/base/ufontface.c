// The interface's font files (base/ufontface.h).
#include "base/ufontface.h"
#include "base/udisplaysize.h"
#include "base/usetting.h"
#include "base/uthemepath.h"
#include "ttf.h"   // ttf_strike_px(), inline
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STRIKE_DIR "strikes/"   // in UFONT_DIR: a pixel font's other sizes

int ufont_ui_face(char *face, size_t cap, int *px) {
    char own[SETTING_ABI_VALUE_MAX], file[sizeof UFONT_DIR + SETTING_ABI_VALUE_MAX + 8];
    // One that is not on this machine is no font: the person's own stays.
    if (utheme_font(own, sizeof own, px) &&
        snprintf(file, sizeof file, "%s%s.ttf", UFONT_DIR, own) < (int)sizeof file && access(file, R_OK) == 0 &&
        strlcpy(face, own, cap) < cap)
        return 1;
    *px = UDISPLAYSIZE_TEXT_PX;
    return usetting_get("system.font.face", face, cap) > 0;
}

int ufont_strike(const char *face, int strike, int px, char *out, size_t cap) {
    int best = strike, off = abs(ttf_strike_px(strike, px) - px);
    size_t n = strlen(face);
    DIR *d = opendir(UFONT_DIR STRIKE_DIR);
    for (struct dirent *e; d && (e = readdir(d)); ) {
        if (strncmp(e->d_name, face, n) || e->d_name[n] != '-') continue;
        char *end;
        long s = strtol(e->d_name + n + 1, &end, 10);
        if (s < 6 || s > 64 || strcmp(end, ".ttf")) continue;
        int o = abs(ttf_strike_px((int)s, px) - px);
        if (o > off || (o == off && s <= best)) continue;
        if (snprintf(out, cap, STRIKE_DIR "%s-%ld", face, s) >= (int)cap) continue;
        best = (int)s;
        off = o;
    }
    if (d) closedir(d);
    if (ttf_strike_px(best, px) > best && access(UFONT_DIR UFONT_SMOOTH ".ttf", R_OK) == 0 &&
        strlcpy(out, UFONT_SMOOTH, cap) < cap)
        return 0;
    return best;
}
