// tosh's names: variables, `local`, functions, aliases, $1 and on.
//
// **AN EXPORTED VARIABLE LIVES IN THE ENVIRONMENT, AND ONLY THERE.** The
// table below holds the others, plus a flag for a name that is read-only
// or that is to be exported once it has a value. So `environ` is what a
// child gets as it stands, libc's getenv("HOME") and the shell's $HOME
// cannot disagree, and everything the shell inherited is exported without
// being copied in -- POSIX's rule for it.
#include "base/tosh_internal.h"
#include "base/ugrow.h"
#include "knum.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct tosh_var {
    char *name;
    char *value;      // NULL: unset, or exported and so in environ
    unsigned flags;
};

struct tosh_local {
    char *name, *value;   // value NULL: it was unset
    unsigned flags;
    struct tosh_local *next;
};

char *tosh_dup_n(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) return 0;
    if (n) memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

static int oom(struct tosh *sh) {
    tosh_say(sh, "out of memory");
    return 0;
}

// Where `name` is in the sorted table, or where it would go.
static int find(const struct tosh *sh, const char *name, int *hit) {
    int lo = 0, hi = sh->nvar;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(sh->vars[mid].name, name);
        if (c == 0) { *hit = 1; return mid; }
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    *hit = 0;
    return lo;
}

static struct tosh_var *entry(struct tosh *sh, const char *name) {
    int hit, i = find(sh, name, &hit);
    return hit ? &sh->vars[i] : 0;
}

static struct tosh_var *entry_make(struct tosh *sh, const char *name) {
    int hit, i = find(sh, name, &hit);
    if (hit) return &sh->vars[i];
    char *n = strdup(name);
    if (!n || !UGROW(sh->vars, sh->varcap, sh->nvar + 1)) { free(n); return 0; }
    memmove(&sh->vars[i + 1], &sh->vars[i], (size_t)(sh->nvar - i) * sizeof *sh->vars);
    sh->nvar++;
    sh->vars[i] = (struct tosh_var){ n, 0, 0 };
    return &sh->vars[i];
}

static void entry_drop(struct tosh *sh, const char *name) {
    int hit, i = find(sh, name, &hit);
    if (!hit) return;
    free(sh->vars[i].name);
    free(sh->vars[i].value);
    sh->nvar--;
    memmove(&sh->vars[i], &sh->vars[i + 1], (size_t)(sh->nvar - i) * sizeof *sh->vars);
}

const char *tosh_var_get(struct tosh *sh, const char *name) {
    if (*name == 'L' && strcmp(name, "LINENO") == 0) {
        static char num[24];
        k_itoa(sh->line, num, sizeof num);
        return num;
    }
    const struct tosh_var *v = entry(sh, name);
    return v && !(v->flags & TOSH_V_EXPORT) ? v->value : getenv(name);
}

unsigned tosh_var_flags(struct tosh *sh, const char *name) {
    const struct tosh_var *v = entry(sh, name);
    if (v) return v->flags;
    return getenv(name) ? TOSH_V_EXPORT : 0;
}

static int read_only(struct tosh *sh, const char *name) {
    const struct tosh_var *v = entry(sh, name);
    if (!v || !(v->flags & TOSH_V_READONLY)) return 0;
    tosh_say(sh, name, ": is read only");
    return 1;
}

// Sets it whatever its flags were: `flags` are what it has from now on.
static int store(struct tosh *sh, const char *name, const char *value, unsigned flags) {
    // Copied first: `value` may be this variable's own.
    char *copy = value ? strdup(value) : 0;
    if (value && !copy) return oom(sh);
    if (flags & TOSH_V_EXPORT) {
        int ok = value ? setenv(name, copy, 1) == 0 : (unsetenv(name), 1);
        free(copy);
        if (!ok) return oom(sh);
        if (value && !(flags & TOSH_V_READONLY)) { entry_drop(sh, name); return 1; }
        struct tosh_var *v = entry_make(sh, name);
        if (!v) return oom(sh);
        free(v->value);
        v->value = 0;
        v->flags = flags;
        return 1;
    }
    struct tosh_var *v = entry(sh, name);
    if (!v || (v->flags & TOSH_V_EXPORT)) unsetenv(name);   // else it is not there
    if (!value && !flags) { entry_drop(sh, name); return 1; }
    if (!v) v = entry_make(sh, name);
    if (!v) { free(copy); return oom(sh); }
    free(v->value);
    v->value = copy;
    v->flags = flags;
    return 1;
}

int tosh_var_set(struct tosh *sh, const char *name, const char *value, unsigned flags) {
    if (read_only(sh, name)) return 0;
    if (sh->opts & TOSH_O_ALLEXPORT) flags |= TOSH_V_EXPORT;
    if (*name == 'O' && strcmp(name, "OPTIND") == 0) sh->opt_at = 0;
    return store(sh, name, value, tosh_var_flags(sh, name) | flags);
}

int tosh_var_mark(struct tosh *sh, const char *name, unsigned flags) {
    unsigned had = tosh_var_flags(sh, name);
    if ((had & flags) == flags) return 1;
    return store(sh, name, tosh_var_get(sh, name), had | flags);
}

int tosh_var_unset(struct tosh *sh, const char *name) {
    if (read_only(sh, name)) return 0;
    return store(sh, name, 0, 0);
}

int tosh_var_assign(struct tosh *sh, const char *assign, unsigned flags) {
    const char *eq = strchr(assign, '=');
    char *name = tosh_dup_n(assign, (size_t)(eq - assign));
    if (!name) return oom(sh);
    int ok = tosh_var_set(sh, name, eq + 1, flags);
    free(name);
    return ok;
}

// `v` in single quotes, a `'` inside as `'\''` -- what `export` and
// `alias` print, so their output can be typed back in.
char *tosh_quote(const char *v) {
    size_t n = 3;
    for (const char *p = v; *p; p++) n += *p == '\'' ? 4 : 1;
    char *q = malloc(n);
    if (!q) return 0;
    char *o = q;
    *o++ = '\'';
    for (const char *p = v; *p; p++) {
        if (*p == '\'') { memcpy(o, "'\\''", 4); o += 4; }
        else *o++ = *p;
    }
    *o++ = '\'';
    *o = '\0';
    return q;
}

static int by_name(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

// Every name there is, sorted: allocated, `*n` of them, NULL out of memory.
static char **names_of(struct tosh *sh, int *n) {
    int nenv = 0, at = 0;
    while (environ && environ[nenv]) nenv++;
    char **names = calloc((size_t)(nenv + sh->nvar + 1), sizeof *names);
    *n = 0;
    if (!names) return 0;
    for (int i = 0; i < nenv; i++) {
        const char *eq = strchr(environ[i], '=');
        if (eq && (names[at] = tosh_dup_n(environ[i], (size_t)(eq - environ[i])))) at++;
    }
    for (int i = 0; i < sh->nvar; i++) {
        const struct tosh_var *v = &sh->vars[i];
        if ((v->flags & TOSH_V_EXPORT) && getenv(v->name)) continue;   // it is in environ
        if ((names[at] = strdup(v->name))) at++;
    }
    qsort(names, (size_t)at, sizeof *names, by_name);
    *n = at;
    return names;
}

void tosh_var_list(struct tosh *sh, const char *prefix, unsigned flags) {
    int n;
    char **names = names_of(sh, &n);
    if (!names) { oom(sh); return; }
    for (int i = 0; i < n; i++) {
        const char *v = tosh_var_get(sh, names[i]);
        if (flags ? (tosh_var_flags(sh, names[i]) & flags) != 0 : v != 0) {
            char *q = v ? tosh_quote(v) : 0;
            tosh_emit(sh, prefix);
            tosh_emit(sh, names[i]);
            if (q) { tosh_emit(sh, "="); tosh_emit(sh, q); }
            tosh_emit(sh, "\n");
            free(q);
        }
        free(names[i]);
    }
    free(names);
}

void tosh_var_each(struct tosh *sh, void (*fn)(const char *name)) {
    int n;
    char **names = names_of(sh, &n);
    for (int i = 0; names && i < n; i++) {
        if (tosh_var_get(sh, names[i])) fn(names[i]);
        free(names[i]);
    }
    free(names);
}

// --- local --------------------------------------------------------------------

int tosh_local_save(struct tosh *sh, const char *name) {
    struct tosh_local *l = calloc(1, sizeof *l);
    const char *v = tosh_var_get(sh, name);
    if (l) { l->name = strdup(name); l->value = v ? strdup(v) : 0; }
    if (!l || !l->name || (v && !l->value)) {
        if (l) { free(l->name); free(l->value); free(l); }
        return oom(sh);
    }
    l->flags = tosh_var_flags(sh, name);
    l->next = sh->locals;
    sh->locals = l;
    return 1;
}

struct tosh_local *tosh_locals_mark(struct tosh *sh) { return sh->locals; }

void tosh_locals_pop(struct tosh *sh, struct tosh_local *mark) {
    while (sh->locals != mark) {
        struct tosh_local *l = sh->locals;
        sh->locals = l->next;
        store(sh, l->name, l->value, l->flags);
        free(l->name);
        free(l->value);
        free(l);
    }
}

// --- $1 and on ------------------------------------------------------------------

int tosh_set_params(struct tosh *sh, char *const *v, int n) {
    char **p = calloc((size_t)n + 1, sizeof *p);
    if (!p) return oom(sh);
    for (int i = 0; i < n; i++) {
        if ((p[i] = strdup(v[i]))) continue;
        while (i-- > 0) free(p[i]);
        free(p);
        return oom(sh);
    }
    for (int i = 0; i < sh->nparam; i++) free(sh->params[i]);
    free(sh->params);
    sh->params = p;
    sh->nparam = n;
    sh->opt_at = 0;
    return 1;
}

// --- functions --------------------------------------------------------------------

struct tosh_fn *tosh_fn_get(struct tosh *sh, const char *name) {
    for (struct tosh_fn *f = sh->fns; f; f = f->next) if (strcmp(f->name, name) == 0) return f;
    return 0;
}

int tosh_fn_set(struct tosh *sh, const char *name, const struct tosh_node *body) {
    struct tosh_fn *f = tosh_fn_get(sh, name);
    if (!f) {
        f = calloc(1, sizeof *f);
        if (!f || !(f->name = strdup(name))) { free(f); return oom(sh); }
        f->next = sh->fns;
        sh->fns = f;
    }
    // The new one first: a function may define itself again while it runs,
    // out of the very tree being let go here.
    struct tosh_prog *old = f->prog;
    sh->prog->refs++;
    f->prog = sh->prog;
    f->body = body;
    tosh_prog_unref(old);
    return 1;
}

int tosh_fn_unset(struct tosh *sh, const char *name) {
    for (struct tosh_fn **at = &sh->fns; *at; at = &(*at)->next) {
        struct tosh_fn *f = *at;
        if (strcmp(f->name, name) != 0) continue;
        *at = f->next;
        tosh_prog_unref(f->prog);
        free(f->name);
        free(f);
        return 1;
    }
    return 0;
}

// --- aliases ---------------------------------------------------------------------

const char *tosh_alias_get(const struct tosh *sh, const char *name, int len) {
    for (int i = 0; i < sh->nalias; i++)
        if ((int)strlen(sh->aliases[i].name) == len &&
            memcmp(sh->aliases[i].name, name, (size_t)len) == 0)
            return sh->aliases[i].value;
    return 0;
}

int tosh_alias_set(struct tosh *sh, const char *name, int nlen, const char *value) {
    char *v = strdup(value), *n = tosh_dup_n(name, (size_t)nlen);
    if (!v || !n) { free(v); free(n); return 0; }
    int i = 0, c = 1;
    while (i < sh->nalias && (c = strcmp(sh->aliases[i].name, n)) < 0) i++;
    if (i < sh->nalias && c == 0) {
        free(n);
        free(sh->aliases[i].value);
        sh->aliases[i].value = v;
        return 1;
    }
    if (!UGROW(sh->aliases, sh->aliascap, sh->nalias + 1)) { free(v); free(n); return 0; }
    memmove(&sh->aliases[i + 1], &sh->aliases[i], (size_t)(sh->nalias - i) * sizeof *sh->aliases);
    sh->aliases[i].name = n;
    sh->aliases[i].value = v;
    sh->nalias++;
    return 1;
}

int tosh_alias_unset(struct tosh *sh, const char *name) {
    for (int i = 0; i < sh->nalias; i++) {
        if (strcmp(sh->aliases[i].name, name) != 0) continue;
        free(sh->aliases[i].name);
        free(sh->aliases[i].value);
        memmove(&sh->aliases[i], &sh->aliases[i + 1],
                (size_t)(sh->nalias - i - 1) * sizeof *sh->aliases);
        sh->nalias--;
        return 1;
    }
    return 0;
}

void tosh_alias_clear(struct tosh *sh) {
    for (int i = 0; i < sh->nalias; i++) {
        free(sh->aliases[i].name);
        free(sh->aliases[i].value);
    }
    sh->nalias = 0;
}
