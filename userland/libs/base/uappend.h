#ifndef ULIB_UAPPEND_H
#define ULIB_UAPPEND_H

// k_append()'s text that GROWS: a page, a file or a list of any length.
//
//     struct k_text t;
//     uappend_grow(&t);
//     for (...) k_append(&t, "%s\n", line[i]);
//     char *s = uappend_take(&t);      // free() it; NULL: out of memory
//
// Nothing between the two needs checking: once memory runs out the text
// takes no more, and uappend_take() says so. Over a buffer that is already
// there it is K_TEXT_OVER() (kappend.h).

#include <stdio.h>
#include "kappend.h"
#ifdef __cplusplus
extern "C" {
#endif

// An empty text that allocates as it is added to.
void uappend_grow(struct k_text *t);
// The finished string ("" when nothing was added), the caller's to free();
// NULL when a piece was lost to memory. The text is empty again after.
char *uappend_take(struct k_text *t);
// Drops an unfinished one.
void uappend_free(struct k_text *t);
// Everything left to read in `f`, added to a GROWING text: a pipe, or a file of
// any size. 1, or 0 with errno.
int uappend_stream(struct k_text *t, FILE *f);

#ifdef __cplusplus
}
#endif

#endif
