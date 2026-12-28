// Hunks fitted to a file that may have moved on since the patch was made:
// each is looked for where it says, then further and further from there, and
// then again with its outermost unchanged lines not looked at (the fuzz). The
// order is GNU patch's, so the same patch lands in the same place.
#include "patch.h"
#include <string.h>

static int same(const struct pline *p, const struct udiff_text *t, int i) {
    const struct udiff_line *l = &t->line[i];
    return p->len == l->len && p->open == (t->open_end && i == t->n - 1) && !memcmp(p->s, l->s, l->len);
}

// The lines the file should have (without '+'; or, for `reversed`, those it
// has when the hunk is in already), from line `at` of the file.
static int fits(const struct hunk *h, int reversed, const struct udiff_text *in, int at, int skip, int leave) {
    char other = reversed ? '-' : '+';
    int count = reversed ? h->bn : h->an, k = 0;
    for (int i = 0; i < h->n; i++) {
        if (h->line[i].op == other) continue;
        if (k >= skip && k < count - leave && !same(&h->line[i], in, at + k)) return 0;
        k++;
    }
    return 1;
}

struct edges { int skip, leave; };   // lines not looked at, first and last

// Fewer unchanged lines at one end say that the file started or ended there:
// below 0 here, until the fuzz makes up for it.
static struct edges edges(const struct hunk *h, int fuzz) {
    int context = h->above > h->below ? h->above : h->below;
    return (struct edges){ fuzz + h->above - context, fuzz + h->below - context };
}

// Where in `in`, from line `from` on, the hunk fits; -1 when nowhere.
static int locate(const struct hunk *h, int reversed, const struct udiff_text *in, int from, int guess, int fuzz) {
    int count = reversed ? h->bn : h->an;
    struct edges e = edges(h, fuzz);
    int skip = e.skip > 0 ? e.skip : 0, leave = e.leave > 0 ? e.leave : 0;
    int last = in->n - (count - leave);
    if (!count) return guess < from ? from : guess > in->n ? in->n : guess;
    if (e.skip < 0) {
        if (from > 0 || last < 0 || (e.leave < 0 && last != 0)) return -1;
        return fits(h, reversed, in, 0, 0, leave) ? 0 : -1;
    }
    if (e.leave < 0) return last >= from && fits(h, reversed, in, last, skip, 0) ? last : -1;
    // From the file's end when the patch names a line far past it: it may name any.
    for (int off = guess > last ? guess - last : 0; last >= from && (guess + off <= last || guess - off >= from); off++) {
        if (guess + off >= from && guess + off <= last && fits(h, reversed, in, guess + off, skip, leave)) return guess + off;
        if (off && guess - off >= from && guess - off <= last && fits(h, reversed, in, guess - off, skip, leave)) return guess - off;
    }
    return -1;
}

static int g_owed;           // the last line written had no newline: right at the file's end, and only there

static void emit(struct k_text *out, const char *s, size_t len, int open) {
    if (g_owed) k_append_n(out, "\n", 1);
    if (len) k_append_n(out, s, len);
    if (!open) k_append_n(out, "\n", 1);
    g_owed = open;
}

static void keep(struct k_text *out, const struct udiff_text *in, int from, int to) {
    for (int i = from; i < to; i++) emit(out, in->line[i].s, in->line[i].len, in->open_end && i == in->n - 1);
}

int patch_apply(const struct section *s, const struct udiff_text *in, int max_fuzz, int force,
                struct k_text *out, struct result *result) {
    int done = 0;        // lines of `in` written out or left out: up to the last change, so that
                         // the unchanged ones after it can be the next hunk's first
    int offset = 0, grown = 0, failed = 0;
    g_owed = 0;
    for (int i = 0; i < s->nhunks; i++) {
        const struct hunk *h = &s->hunk[i];
        int most = h->above > h->below ? h->above : h->below, at = -1, fuzz;
        if (most > max_fuzz) most = max_fuzz;
        for (fuzz = 0;; fuzz++) {
            at = locate(h, 0, in, done, h->a + offset, fuzz);
            if (at >= 0) break;
            if (!i && !force && h->bn && locate(h, 1, in, 0, h->a, fuzz) >= 0) return -1;
            if (fuzz == most) break;
        }
        if (at < 0) {
            result[i] = (struct result){ .at = h->a + 1 + grown, .failed = 1, .grown = grown };
            failed++;
            continue;
        }
        offset = at - h->a;
        result[i] = (struct result){ .fuzz = fuzz, .offset = offset, .at = at + 1 + grown };
        // The file's own unchanged lines are kept, not the patch's: with fuzz they differ.
        keep(out, in, done, at + h->above);
        done = at + h->above;
        for (int k = h->above; k < h->n - h->below; k++) {
            const struct pline *l = &h->line[k];
            if (l->op == '+') { emit(out, l->s, l->len, l->open); continue; }
            if (l->op == ' ') keep(out, in, done, done + 1);
            done++;
        }
        grown += h->bn - h->an;
    }
    keep(out, in, done, in->n);
    return failed;
}
