// The desktop's one size (base/udisplaysize.h).
#include "base/udisplaysize.h"
#include "base/usetting.h"
#include "rt/sys.h"
#include "query_abi.h"
#include <stdlib.h>
#include <string.h>

int udisplaysize_for(int width_px, int w_mm, int h_mm) {
    if (width_px <= 0 || w_mm <= 0) return 0;
    if ((w_mm == 16 || w_mm == 160) && (h_mm * 16 == w_mm * 9 || h_mm * 16 == w_mm * 10)) return 0;
    // In percent x 100, rounded to the nearest quarter step.
    long v = (long)width_px * 2540 * 72 / ((long)w_mm * 96);
    long pct = (v + 1250) / 2500 * 25;
    return pct < 100 ? 100 : pct > 200 ? 200 : (int)pct;
}

int udisplaysize_recommended(void) {
    struct query_display d;
    memset(&d, 0, sizeof d);
    if (sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) < (int)sizeof d) return 0;
    return udisplaysize_for((int)d.width, (int)d.width_mm, (int)d.height_mm);
}

int udisplaysize_text_pct(const char *value) {
    int t = atoi(value);
    return t >= 100 && t <= 150 ? t : 100;
}

int udisplaysize_text(void) {
    char v[16];
    return usetting_get(UDISPLAYSIZE_TEXT_SETTING, v, sizeof v) > 0 ? udisplaysize_text_pct(v) : 100;
}

int udisplaysize_pct(const char *value, int recommended) {
    int s = strcmp(value, UDISPLAYSIZE_AUTO) ? atoi(value) : recommended;
    return s >= 100 && s <= 200 ? s : 100;
}
