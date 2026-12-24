// The remembered sums' file; see calc_history.h. One line each,
// `<sum> TAB <the answer's bits, 16 hex digits>`, then how it is read where
// that is not all: ` rad` for angles in radians, ` hex64` or ` dec8u` for a
// Programmer sum's base, bits and no sign. A double as decimal text would
// follow the locale's mark and lose its last bits.
#include "apps/apps/calculator/calc_history.h"
#include "apps/apps/calculator/calc_engine.h"
#include "base/udatadir.h"
#include "base/ufile.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FILE_MAX (1024 * 1024)   // a file past this is not one this wrote

static const char *path(void) {
    return udatadir_state_file("calculator/history", "/var/lib/calculator/history");
}

static void drop(struct calc_history *h) {
    for (int i = 0; i < h->count; i++) free(h->item[i].expr);
    h->count = 0;
}

static uint64_t bits_of(const struct calc_hist_item *it) {
    uint64_t bits = it->word;
    if (!it->is_prog) memcpy(&bits, &it->value, sizeof bits);
    return bits;
}

#define UNIT_MAX 16
static void unit_of(const struct calc_hist_item *it, char out[UNIT_MAX]) {
    int base = it->mode.base;
    if (!it->is_prog) strlcpy(out, it->radians ? " rad" : "", UNIT_MAX);
    else snprintf(out, UNIT_MAX, " %s%d%s", base == 16 ? "hex" : base == 10 ? "dec" : "oct", it->mode.type.bits,
                  it->mode.type.is_unsigned ? "u" : "");
}

// `s` into what unit_of() writes it from; 0 when it writes no such thing.
static int read_unit(const char *s, struct calc_hist_item *it) {
    static const int BASES[] = { 16, 10, 8 };
    char t[UNIT_MAX];
    for (int i = 0; i < 2; i++) {
        *it = (struct calc_hist_item){ .radians = i };
        unit_of(it, t);
        if (!strcmp(s, t)) return 1;
    }
    for (int i = 0; i < 3 * 4 * 2; i++) {
        *it = (struct calc_hist_item){ .is_prog = 1, .mode = { BASES[i % 3], { 8 << i / 3 % 4, i / 12 } } };
        unit_of(it, t);
        if (!strcmp(s, t)) return 1;
    }
    return 0;
}

static int same(const struct calc_hist_item *a, const struct calc_hist_item *b) {
    char ua[UNIT_MAX], ub[UNIT_MAX];
    unit_of(a, ua);
    unit_of(b, ub);
    return bits_of(a) == bits_of(b) && !strcmp(ua, ub) && !strcmp(a->expr, b->expr);
}

// `line` into `it`; 0 for anything this did not write.
static int parse(char *line, struct calc_hist_item *it) {
    char *tab = strchr(line, '\t'), *end;
    if (!tab || tab == line) return 0;
    *tab = '\0';
    uint64_t bits = strtoull(tab + 1, &end, 16);
    if (end != tab + 17 || !read_unit(end, it)) return 0;
    if (it->is_prog) it->word = bits;
    else memcpy(&it->value, &bits, sizeof bits);
    if (!it->is_prog && !isfinite(it->value)) return 0;
    if (line[strspn(line, it->is_prog ? "0123456789ABCDEFx+-*/%&|^~<>() rolswap"
                                      : "0123456789.+-*/^%()!Eabcdefghijklmnopqrstuvwxyz")]) return 0;
    it->expr = strdup(line);
    return it->expr != NULL;
}

// What the file holds is in `h`: 1 changed, 0 not, or a negative errno with
// `h` as it was -- a file that is there and could not be read is not an empty
// one, and must not be saved over.
static int read_file(struct calc_history *h) {
    static struct calc_history now;   // too big for the stack; one thread
    now.count = 0;
    uint8_t *data = NULL;
    size_t n = 0;
    enum ufile_result r = path() ? ufile_slurp(path(), FILE_MAX, &data, &n) : UFILE_NOMEM;
    if (r != UFILE_OK && r != UFILE_NOENT && r != UFILE_EMPTY) return -EIO;
    if (r == UFILE_OK) {
        char *text = malloc(n + 1);
        if (!text) { free(data); return -ENOMEM; }
        memcpy(text, data, n);
        text[n] = '\0';
        for (char *line = text, *nl; now.count < CALC_HISTORY_MAX && (nl = strchr(line, '\n')); line = nl + 1) {
            *nl = '\0';
            if (parse(line, &now.item[now.count])) now.count++;
        }
        free(text);
        free(data);
    }
    int changed = now.count != h->count;
    for (int i = 0; !changed && i < now.count; i++) changed = !same(&now.item[i], &h->item[i]);
    drop(h);
    *h = now;
    return changed;
}

// Sums here the file has not: reading it now would lose them.
static int g_unsaved;

int calc_history_load(struct calc_history *h) { return !g_unsaved && read_file(h) == 1; }

static int save(const struct calc_history *h) {
    if (!path()) return -ENOMEM;
    size_t n = 0;
    for (int i = 0; i < h->count; i++) n += strlen(h->item[i].expr) + 18 + UNIT_MAX;
    char *text = malloc(n + 1);
    int rc = -ENOMEM;
    if (text) {
        char *at = text;
        *at = '\0';
        for (int i = 0; i < h->count; i++) {
            char unit[UNIT_MAX];
            unit_of(&h->item[i], unit);
            at += snprintf(at, n + 1 - (size_t)(at - text), "%s\t%016llx%s\n", h->item[i].expr,
                           (unsigned long long)bits_of(&h->item[i]), unit);
        }
        rc = ufile_replace(path(), text, n, geteuid(), getegid(), 0600);
        free(text);
    }
    return rc;
}

int calc_history_add(struct calc_history *h, const struct calc_hist_item *add) {
    int rc = g_unsaved ? 0 : read_file(h);
    struct calc_hist_item it = *add;
    it.expr = strdup(add->expr);
    if (!it.expr) return -ENOMEM;
    if (h->count && same(&it, &h->item[0])) { free(it.expr); return 0; }
    if (h->count == CALC_HISTORY_MAX) free(h->item[--h->count].expr);
    memmove(&h->item[1], &h->item[0], (size_t)h->count * sizeof h->item[0]);
    h->item[0] = it;
    h->count++;
    if (rc >= 0) rc = save(h);
    g_unsaved = rc < 0;
    return rc;
}

int calc_history_clear(struct calc_history *h) {
    drop(h);
    g_unsaved = 0;   // emptied, whatever the file says
    return save(h);
}
