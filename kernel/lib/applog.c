// The application log ring -- see api/applog.h for what it is and why
// it is not klog.
#include "applog.h"
#include "irqflags.h"
#include "string.h"
#include "timer.h"

// 64 records is ~14 KiB of .bss and several seconds of ordinary service
// chatter at the rate this system produces it. It is a BUFFER between a
// writer and logd's one-second poll, not a history: the history is the
// file logd keeps, and sizing this to be one would be solving the
// problem twice in the place that cannot win.
#define APPLOG_RECS 64

static struct applog_rec g_rec[APPLOG_RECS];
static uint64_t g_next = 1;   // sequence of the NEXT record written

// Interrupts off: a write is preempted like any system call, and a second
// writer in here before g_next moves would be handed the same slot.
static void put_record(const char *tag, const char *text, uint32_t len, int eol) {
    uint64_t f = irq_save();
    struct applog_rec *r = &g_rec[g_next % APPLOG_RECS];
    r->seq = g_next;
    r->cs = coarse_ticks();
    k_strlcpy(r->tag, tag, APPLOG_TAG_MAX);
    k_memcpy(r->text, text, len);
    r->text[len] = '\0';
    r->len = (uint16_t)len;
    r->eol = (uint8_t)eol;
    g_next++;
    irq_restore(f);
}

// At most one line: text, and the newline that ends it if it came.
static void put_line(const char *tag, const char *text, uint32_t len) {
    // A trailing newline is the writer's line terminator, not part of
    // what it said. Stripped here so every record is a bare line and
    // whoever renders it decides the separator -- but REMEMBERED, since
    // it is what tells a reader the line is finished.
    int eol = 0;
    while (len && (text[len - 1] == '\n' || text[len - 1] == '\r')) { len--; eol = 1; }
    // Nothing but a newline still ENDS a line, and dropping it would
    // strand whatever fragments came before it. Only the SAME writer's
    // fragment may be closed this way: two processes interleave freely
    // here, so marking whatever happens to be last would hand one
    // program's terminator to another's half-line.
    if (!len) {
        uint64_t f = irq_save();
        if (eol && g_next > 1) {
            struct applog_rec *prev = &g_rec[(g_next - 1) % APPLOG_RECS];
            if (!k_strcmp(prev->tag, tag)) prev->eol = 1;
        }
        irq_restore(f);
        return;
    }
    for (; len > APPLOG_TEXT_MAX - 1; text += APPLOG_TEXT_MAX - 1, len -= APPLOG_TEXT_MAX - 1)
        put_record(tag, text, APPLOG_TEXT_MAX - 1, 0);
    put_record(tag, text, len, eol);
}

void applog_write(const char *tag, const char *text, uint32_t len) {
    if (!text) return;
    if (!tag || !tag[0]) tag = "?";
    while (len) {
        uint32_t n = 0;
        while (n < len && text[n] != '\n') n++;
        if (n < len) n++;   // the newline goes with its line
        put_line(tag, text, n);
        text += n;
        len -= n;
    }
}

uint64_t applog_total(void) { return g_next - 1; }

uint64_t applog_oldest(void) {
    return g_next > APPLOG_RECS ? g_next - APPLOG_RECS : 1;
}

int applog_get(uint64_t seq, struct applog_rec *out) {
    if (!out || !seq || seq >= g_next) return 0;
    if (seq < applog_oldest()) return 0;         // aged out
    const struct applog_rec *r = &g_rec[seq % APPLOG_RECS];
    // The slot could have been overwritten between the bound check and
    // here on a preemptible kernel, so the SEQUENCE is checked against
    // the record itself -- the bound alone would hand back a newer
    // record wearing an older sequence number, which is worse than
    // reporting the gap.
    if (r->seq != seq) return 0;
    *out = *r;
    return 1;
}
