#ifndef ULIB_UFONTFACE_H
#define ULIB_UFONTFACE_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ufontface -- which FILE the interface's text comes from: what fontd
// rasterizes, and what anything showing that text at another size opens.
#define UFONT_DIR "/usr/share/fonts/"

// The interface's face, a stem under UFONT_DIR or `builtin`, and its size at
// 100 %: the one the theme brings when its file is here, else
// `system.font.face`. 0 when no face can be read.
int ufont_ui_face(char *face, size_t cap, int *px);

// A PIXEL FONT'S FILE FOR `px`: a face whose dots are pixels at one size
// (ttf.h's `strike`) may have others drawn for it, `strikes/<face>-<px>.ttf`,
// and the nearest is the file to use -- the larger of two as near. Fills `out`
// with its stem under UFONT_DIR; returns its own size, or `strike` with `out`
// untouched. A size only a DOUBLED one comes near is UFONT_SMOOTH's instead,
// and the answer 0: dots two pixels wide are blocks, not letters.
#define UFONT_SMOOTH "liberation-sans"
int ufont_strike(const char *face, int strike, int px, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
