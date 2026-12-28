#ifndef ULIB_UESCAPE_H
#define ULIB_UESCAPE_H

// Text put into a page or an address so it stays TEXT: a file's name in
// HTML, a path in a URL, and a URL's %XX read back.
//
//     k_append(&t, "<a href=\"");
//     uescape_url(&t, path);
//     k_append(&t, "\">");
//     uescape_html(&t, name);
//
// Added to a k_text (kappend.h), fixed or growing; each returns 1, or 0
// when it did not all fit.

#include "kappend.h"
#ifdef __cplusplus
extern "C" {
#endif

// As HTML, in an element or a quoted attribute.
int uescape_html(struct k_text *t, const char *s);

// As a URL's PATH: letters, digits and "/-._~" are kept, every other byte is
// %XX. A ':' too, or a link to the file "a:b" would name a scheme "a".
int uescape_url(struct k_text *t, const char *path);

// The first `n` bytes of `s` with each %XX decoded. `out` needs n + 1 at
// most, and may be `s` itself. The length, or -1 for a '%' without two hex
// digits, a NUL (it would end the string early, after any check of the
// rest) or a result that does not fit; `out` is then not to be used. CHECK A
// PATH AFTER THIS, never before: "%2e%2e" is "..".
long uescape_url_decode(const char *s, size_t n, char *out, size_t cap);

// A file's name in a patch or a listing read by a program: as it is, or, when a
// blank, a quote or a control character would make it unclear, in double quotes
// with C's escapes ("a b\tc") -- GNU's and git's.
int uescape_name(struct k_text *t, const char *name);

// The name at `s`, quoted so or plain; a plain one ends before `stop` (a string
// of characters) or at the end. Added to `t`; what follows it, or NULL for a
// quote that does not end or an escape that is none.
const char *uescape_name_read(struct k_text *t, const char *s, const char *stop);

#ifdef __cplusplus
}
#endif

#endif
