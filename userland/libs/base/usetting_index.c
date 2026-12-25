// See usetting_index.h.
#include "base/usetting_index.h"
#include "base/usetting.h"
#include "base/usetting_schema.h"   // uschema_group_text(): a page's own label
#include "setting_abi.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct names { char **v; int n, cap, failed; };

static int collect(int index, const char *ns, const char *name, void *ctx) {
    (void)index;
    struct names *l = ctx;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        char **v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) { l->failed = 1; return 1; }
        l->v = v;
        l->cap = cap;
    }
    size_t a = strlen(ns), b = strlen(name);
    char *q = malloc(a + b + 2);
    if (!q) { l->failed = 1; return 1; }
    memcpy(q, ns, a);
    q[a] = '.';
    memcpy(q + a + 1, name, b + 1);
    l->v[l->n++] = q;
    return 0;
}

static void entry_free(struct usetting_index_entry *e) {
    free(e->name); free(e->label); free(e->category); free(e->page); free(e->description);
}

// Appends one entry, every string its own copy; 0 when memory ran out.
static int add(struct usetting_index *ix, int kind, const char *name, const char *label,
               const char *category, const char *page, const char *desc) {
    if (ix->count == ix->cap) {
        int cap = ix->cap ? ix->cap * 2 : 64;
        struct usetting_index_entry *e = realloc(ix->e, (size_t)cap * sizeof *e);
        if (!e) return 0;
        ix->e = e;
        ix->cap = cap;
    }
    struct usetting_index_entry *e = &ix->e[ix->count];
    e->kind = kind;
    e->category_order = e->page_order = 0;
    e->name = strdup(name);
    e->label = strdup(label);
    e->category = strdup(category);
    e->page = strdup(page);
    e->description = strdup(desc);
    if (!e->name || !e->label || !e->category || !e->page || !e->description) {
        entry_free(e);
        return 0;
    }
    ix->count++;
    return 1;
}

static int has_page(const struct usetting_index *ix, const char *category, const char *page) {
    for (int i = 0; i < ix->count; i++)
        if (ix->e[i].kind == USETTING_INDEX_PAGE && !strcmp(ix->e[i].category, category) &&
            !strcmp(ix->e[i].page, page))
            return 1;
    return 0;
}

int usetting_index_load(struct usetting_index *ix) {
    struct names l = { 0 };
    int rc = usetting_each_name(collect, &l) < 0 || l.failed ? -1 : 0;
    for (int i = 0; i < l.n; i++) {
        struct setting_msg m;
        if (rc == 0 && usetting_info(l.v[i], &m) == 0 && m.label[0] && m.category[0] &&
            !(m.sflags & SETTING_ABI_SF_HIDDEN) && !usetting_page_debug(m.category, m.group)) {
            // The page's own label, or its key -- System Settings' rule.
            struct setting_msg g;
            memset(&g, 0, sizeof g);
            const char *page = m.group[0] ? m.group : m.category;
            const char *page_desc = "";
            if (m.group[0] && uschema_group_text(m.category, m.group, &g)) {
                if (g.label[0]) page = g.label;
                page_desc = g.description;
            }
            if (!has_page(ix, m.category, page)) {
                if (add(ix, USETTING_INDEX_PAGE, l.v[i], page, m.category, page, page_desc)) {
                    ix->e[ix->count - 1].category_order = usetting_category_order(m.category);
                    ix->e[ix->count - 1].page_order = usetting_group_order(m.category, m.group);
                } else {
                    rc = -1;
                }
            }
            // A setting named as its page is the page's row already (the
            // Screensaver setting on the Screensaver page): listed once.
            if (rc == 0 && strcasecmp(m.label, page) &&
                !add(ix, USETTING_INDEX_SETTING, l.v[i], m.label, m.category, page, m.description))
                rc = -1;
        }
        free(l.v[i]);
    }
    free(l.v);
    return rc;
}

void usetting_index_free(struct usetting_index *ix) {
    for (int i = 0; i < ix->count; i++) entry_free(&ix->e[i]);
    free(ix->e);
    memset(ix, 0, sizeof *ix);
}

static int starts(const char *s, const char *q, size_t n) { return !strncasecmp(s, q, n); }

int usetting_index_score(const struct usetting_index_entry *e, const char *q) {
    size_t n = strlen(q);
    if (!n) return USETTING_NO_MATCH;
    const char *l = e->label;
    if (!strcasecmp(l, q)) return 0;
    if (starts(l, q, n)) return 1;
    int inside = 0;
    for (const char *s = l + 1; *s; s++) {
        if (!starts(s, q, n)) continue;
        if (s[-1] == ' ' || s[-1] == '-' || s[-1] == '(') return 2;
        inside = 1;
    }
    if (inside) return 3;
    for (const char *s = e->description; *s; s++)
        if (starts(s, q, n)) return 4;
    return USETTING_NO_MATCH;
}
