// The `gui` console's reply: the sink every command writes through, and
// the column and JSON-string helpers. See wm_debug.c for the layout.
#include "wm_debug_internal.h"
#include <stdarg.h> // dbg_out_printf()'s varargs

// ---------------------------------------------------------------------
// The output sink
// ---------------------------------------------------------------------
//
// See wm_debug.h for why a caller-supplied sink rather than a klog
// redirect. Everything below writes through these two and nothing in
// this file calls sys_eprint() any more -- which is the property that
// keeps a `gui spawn`'s ELF-loader log lines on the serial port where
// tests read them, instead of inside the reply.

void dbg_out_write(struct dbg_out *o, const char *s) {
    if (!o || !o->buf || !s) return;
    int limit = o->cap - o->reserve;
    while (*s) {
        if (o->len + 1 >= limit) { o->overflow = 1; break; }
        o->buf[o->len++] = *s++;
    }
    o->buf[o->len] = '\0';
}

int dbg_out_mark(const struct dbg_out *o) { return o ? o->len : 0; }

void dbg_out_rollback(struct dbg_out *o, int mark) {
    if (!o || !o->buf || mark < 0 || mark > o->len) return;
    o->len = mark;
    o->buf[o->len] = '\0';
}

void dbg_out_reserve(struct dbg_out *o, int bytes) {
    if (!o) return;
    if (bytes < 0) bytes = 0;
    if (bytes > o->cap - 1) bytes = o->cap - 1;
    o->reserve = bytes;
}

static void dbg_out_sink(void *ctx, const char *s, size_t n) {
    struct dbg_out *o = ctx;
    int limit = o->cap - o->reserve;
    for (size_t i = 0; i < n; i++) {
        if (o->len + 1 >= limit) { o->overflow = 1; break; }
        o->buf[o->len++] = s[i];
    }
    o->buf[o->len] = '\0';
}

// Straight into the reply, with no line buffer between: a fixed line
// cut a long name, and the JSON with it, mid-object.
void dbg_out_printf(struct dbg_out *o, const char *fmt, ...) {
    if (!o || !o->buf) return;
    va_list ap;
    va_start(ap, fmt);
    k_vcbprintf(dbg_out_sink, o, fmt, ap);
    va_end(ap);
}

// A JSON string's body, escaped.
void dbg_out_jstr(struct dbg_out *o, const char *s) {
    char buf[64];
    int n = 0;
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        // Flushed only BETWEEN characters: the console's reader decodes
        // each write, and half a UTF-8 sequence reads as U+FFFD.
        if (n > (int)sizeof buf - 8 && (c & 0xC0) != 0x80) {
            buf[n] = '\0';
            dbg_out_write(o, buf);
            n = 0;
        }
        if (c == '"' || c == '\\') { buf[n++] = '\\'; buf[n++] = (char)c; }
        else if (c < 0x20) n += k_snprintf(buf + n, sizeof buf - (size_t)n, "\\u%04x", c);
        else buf[n++] = (char)c;
    }
    buf[n] = '\0';
    dbg_out_write(o, buf);
}

// kfmt's printf supports a zero-pad width (%04x) but NOT left-justify
// (%-4d) or a string width (%-14s) -- see api/kfmt.h. Passing one
// prints the specifier literally AND desyncs every argument after it,
// which is how the first version of this file emitted rows reading
// "y=%-4d centre=%-4d  app  <garbage>". These two do the padding
// explicitly instead of pretending the formatter can.

void col_str(struct dbg_out *o, const char *s, int width) {
    int n = 0;
    if (s) { dbg_out_write(o, s); n = (int)k_strlen(s); }
    for (int i = n; i < width; i++) dbg_out_write(o, " ");
}

void col_int(struct dbg_out *o, int v, int width) {
    char buf[16];
    k_snprintf(buf, sizeof buf, "%d", v);
    col_str(o, buf, width);
}
