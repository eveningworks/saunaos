// pics.h -- the programs' pictures (pics.c): a game's own screen in place of its icon, chosen by w16 as it ran
// (utils/w16/pic16.h) or by the person ("Use this picture" there, "Keep this picture" here).
#ifndef RETROLAUNCHER_PICS_H
#define RETROLAUNCHER_PICS_H

#include "media/uimg.h"

// Which picture `exe` has (W16_PIC_*), or -1; *stamp changes when it does.
int rpic_find(const char *exe, long long *stamp);
int rpic_load(const char *exe, int which, struct uimg *out);   // 0, or -1; uimg_free() it
// `src` for a w x h tile, into `out` (freed first): `fill` stretched to all of it -- a DOS screen, whose pixels a
// 4:3 monitor stretched so -- else whole, in its own shape, never enlarged: a window. 0, or -1.
int rpic_fit(const struct uimg *src, int fill, int w, int h, struct uimg *out);
void rpic_round(struct uimg *im, int r);     // its corners cut to arcs, in its alpha
void rpic_grounds(const struct uimg *im, uint32_t *left, uint32_t *right);   // a dark band's two ends, from its colours
int rpic_own(const char *exe);               // the last run's scene kept as the person's choice: 0, or -1
int rpic_automatic(const char *exe);         // the person's choice forgotten: 0, or -1

#endif
