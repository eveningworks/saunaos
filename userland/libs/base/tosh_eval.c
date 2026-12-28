// tosh's walk over a parsed command (tosh_internal.h's struct tosh_node).
//
// NOTHING HERE LONGJMPS. What must not go on -- `break`, `return`, a
// Ctrl-C, `exit` -- sets sh->unwind or sh->exit_requested, and every
// loop and list asks tosh_stopping() before its next command.
#include "base/tosh_internal.h"
#include "base/uappend.h"
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Nested commands past this are an error rather than a stack overflow: a
// function that calls itself for ever gets a message. Each level is a few
// hundred bytes of the 8 MiB a process has (uaddr.h).
#define DEPTH_MAX 6000

// --- one simple command -------------------------------------------------------

// `set -x`: one line of `parts` on fd 2, each quoted where it would not
// read back as the one word it is.
static void trace(struct tosh *sh, char **parts, const char *between) {
    struct k_text t;
    const char *ps4 = tosh_var_get(sh, "PS4");
    uappend_grow(&t);
    k_append(&t, "%s", ps4 ? ps4 : "+ ");
    for (int i = 0; parts[i]; i++) {
        int plain = parts[i][0] && !strpbrk(parts[i], " \t\n'\"\\$`|&;<>()*?[]#~");
        char *q = plain ? 0 : tosh_quote(parts[i]);
        k_append(&t, "%s%s", i ? between : "", q ? q : parts[i]);
        free(q);
    }
    k_append(&t, "\n");
    char *s = uappend_take(&t);
    if (s) tosh_put(sh, 2, s, strlen(s));
    free(s);
}

int tosh_assign_word(struct tosh *sh, const struct tosh_word *w, unsigned flags, int temp) {
    int n = tosh_assign_len(w->text);
    char *v = tosh_expand_one(sh, w, n + 1, TOSH_X_ASSIGN);
    char *name = v ? tosh_dup_n(w->text, (size_t)n) : 0;
    int ok = name && (!temp || tosh_local_save(sh, name)) && tosh_var_set(sh, name, v, flags);
    if (ok && (sh->opts & TOSH_O_XTRACE)) {
        trace(sh, (char *[]){ name, "=", v, 0 }, "");
    }
    free(name);
    free(v);
    return ok;
}

// `export X=$Y` and its kind take each NAME=value as ONE word, never
// split or globbed, as an assignment is.
static int is_declaration(const char *cmd) {
    return strcmp(cmd, "export") == 0 || strcmp(cmd, "readonly") == 0 || strcmp(cmd, "local") == 0;
}

static int expand_words(struct tosh *sh, const struct tosh_node *n, struct tosh_argv *av) {
    int declares = 0;
    for (int i = n->nassign; i < n->nword; i++) {
        const struct tosh_word *w = n->words[i];
        int len = declares ? tosh_assign_len(w->text) : 0;
        if (len) {
            char *v = tosh_expand_one(sh, w, len + 1, TOSH_X_ASSIGN);
            size_t vl = v ? strlen(v) : 0;
            char *a = v ? malloc((size_t)len + 1 + vl + 1) : 0;
            if (a) {
                memcpy(a, w->text, (size_t)len + 1);
                memcpy(a + len + 1, v, vl + 1);
            }
            free(v);
            if (!a || !tosh_argv_push(av, a)) return 0;
        } else if (tosh_expand(sh, w, TOSH_X_FIELDS, av) < 0) {
            return 0;
        }
        if (!declares && av->n) {
            int at = strcmp(av->v[0], "command") == 0 && av->n > 1;
            declares = is_declaration(av->v[at]);
        }
    }
    return 1;
}

// Its `local`s are put back by the caller, with its own `NAME=value`.
static int call_function(struct tosh *sh, struct tosh_fn *f, char **argv, int argc, int tested) {
    char **params = sh->params;
    int nparam = sh->nparam, loops = sh->loops, opt_at = sh->opt_at, line = sh->line;
    struct tosh_prog *prog = sh->prog, *mine = f->prog;
    sh->params = 0;
    sh->nparam = 0;
    int code = TOSH_ST_ERROR;
    if (tosh_set_params(sh, argv + 1, argc - 1)) {
        mine->refs++;            // it may define itself again, or unset itself
        sh->prog = mine;
        sh->loops = 0;           // `break` in it is not for the loop it is called in
        sh->fdepth++;
        code = tosh_eval(sh, f->body, tested);
        sh->fdepth--;
        if (sh->unwind == TOSH_U_RETURN) { sh->unwind = TOSH_U_NONE; code = sh->unwind_n; }
        for (int i = 0; i < sh->nparam; i++) free(sh->params[i]);
        free(sh->params);
        tosh_prog_unref(mine);
    }
    sh->prog = prog;
    sh->loops = loops;
    sh->params = params;
    sh->nparam = nparam;
    sh->opt_at = opt_at;
    sh->line = line;
    return code;
}

static void drop_word(struct tosh_argv *av, int i) {
    free(av->v[i]);
    memmove(av->v + i, av->v + i + 1, (size_t)(av->n - i) * sizeof *av->v);
    av->n--;
}

// Finds what av->v[0] is and runs it. `*kept`: its redirections stay.
static int run_command(struct tosh *sh, const struct tosh_node *n, struct tosh_argv *av,
                       int tested, int *kept) {
    // `command NAME`: no function of that name, and a special builtin's
    // errors end nothing.
    int plain = 0, code;
    while (av->n > 1 && strcmp(av->v[0], "command") == 0) {
        int option = strcmp(av->v[1], "--") == 0 || strcmp(av->v[1], "-p") == 0;
        if (!option && av->v[1][0] == '-') break;      // -v and -V are the builtin's
        drop_word(av, option);           // the option, or `command` itself
        plain = 1;
    }
    const struct tosh_builtin *b = tosh_builtin_get(av->v[0]);
    // Only the command this child was forked for may take its place, not
    // the first program of a file or a function it runs.
    int tail = sh->tail;
    sh->tail = 0;
    struct tosh_fn *f = plain || (b && (b->flags & TOSH_B_SPECIAL)) ? 0 : tosh_fn_get(sh, av->v[0]);
    int special = b && (b->flags & TOSH_B_SPECIAL) && !plain;
    int is_exec = b && strcmp(b->name, "exec") == 0;
    int temp = !special && !(b && (b->flags & TOSH_B_KEEPS));
    struct tosh_local *mark = tosh_locals_mark(sh);
    for (int i = 0; i < n->nassign; i++) {
        if (tosh_assign_word(sh, n->words[i], temp || is_exec ? TOSH_V_EXPORT : 0, temp)) continue;
        if (temp) tosh_locals_pop(sh, mark);
        tosh_fatal(sh, TOSH_ST_SYNTAX);
        return TOSH_ST_SYNTAX;
    }
    if (f) {
        code = call_function(sh, f, av->v, av->n, tested);
    } else if (b) {
        int was = sh->tested, soft = sh->no_fatal;
        if (!(b->flags & TOSH_B_RAW) && av->n > 1 && strcmp(av->v[1], "--") == 0) drop_word(av, 1);
        *kept = is_exec && av->n == 1;
        sh->tested = tested;
        sh->no_fatal = plain;
        code = b->fn(sh, av->v, av->n);
        sh->tested = was;
        sh->no_fatal = soft;
    } else {
        sh->tail = tail;
        code = tosh_run_external(sh, n, av);
    }
    if (temp) tosh_locals_pop(sh, mark);
    return code;
}

static int eval_simple(struct tosh *sh, const struct tosh_node *n, int tested) {
    struct tosh_argv av = { 0 };
    struct tosh_redirs r;
    int code = 0, kept = 0;
    sh->subst_status = -1;
    if (!expand_words(sh, n, &av)) goto expansion;
    if (av.n && (sh->opts & TOSH_O_XTRACE)) trace(sh, av.v, " ");
    int ok = tosh_redirs_apply(sh, n->redirs, &r);
    if (ok < 0) goto expansion;
    if (!ok) {
        // Nothing runs -- `cat < missing` must not run cat on the terminal.
        const struct tosh_builtin *b = av.n ? tosh_builtin_get(av.v[0]) : 0;
        code = TOSH_ST_SYNTAX;
        if (b && (b->flags & TOSH_B_SPECIAL)) tosh_fatal(sh, code);
        tosh_argv_free(&av);
        return code;
    }
    if (av.n) {
        // In force for whatever it runs: an `exec > f` in a function is not
        // to make the function's own redirections permanent with it.
        int held = r.moved != 0;
        sh->frames += held;
        code = run_command(sh, n, &av, tested, &kept);
        sh->frames -= held;
    } else {
        // Only assignments: they stay, one after another, so `a=1 b=$a`
        // works -- and the status is the last `$( )`'s, so `x=$(cmd) || ...`
        // does too.
        for (int i = 0; i < n->nassign; i++)
            if (!tosh_assign_word(sh, n->words[i], 0, 0)) { tosh_redirs_undo(sh, &r); goto expansion; }
        if (sh->subst_status > 0) code = sh->subst_status;
    }
    if (kept) tosh_redirs_keep(sh, &r); else tosh_redirs_undo(sh, &r);
    tosh_argv_free(&av);
    return code;

expansion:                       // it has said why
    tosh_argv_free(&av);
    if (tosh_stopping(sh)) return sh->last_status;
    tosh_fatal(sh, TOSH_ST_SYNTAX);
    return TOSH_ST_SYNTAX;
}

// --- the walk ---------------------------------------------------------------------

// After a loop's body or condition: must the loop end? Takes the `break`
// or `continue` that was meant for this loop, and passes an outer one's on.
static int loop_ends(struct tosh *sh) {
    if (sh->exit_requested) return 1;
    if (sh->unwind == TOSH_U_NONE) return 0;
    if (sh->unwind != TOSH_U_BREAK && sh->unwind != TOSH_U_CONTINUE) return 1;
    int go_on = sh->unwind == TOSH_U_CONTINUE && sh->unwind_n <= 1;
    if (--sh->unwind_n <= 0) sh->unwind = TOSH_U_NONE;
    return !go_on;
}

static int eval_while(struct tosh *sh, const struct tosh_node *n, int tested) {
    int code = 0;
    sh->loops++;
    for (;;) {
        int c = tosh_eval(sh, n->a, 1);
        if (tosh_stopping(sh)) { if (loop_ends(sh)) break; continue; }
        if ((c == 0) != (n->kind == N_WHILE)) break;
        code = tosh_eval(sh, n->b, tested);
        if (loop_ends(sh)) break;
    }
    sh->loops--;
    return tosh_stopping(sh) ? sh->last_status : code;
}

static int eval_for(struct tosh *sh, const struct tosh_node *n, int tested) {
    struct tosh_argv list = { 0 };
    int code = 0, ok = 1;
    if (n->has_in)
        for (int i = 1; i < n->nword && ok; i++) ok = tosh_expand(sh, n->words[i], TOSH_X_FIELDS, &list) == 0;
    else
        for (int i = 0; i < sh->nparam && ok; i++) {
            char *d = strdup(sh->params[i]);
            ok = d && tosh_argv_push(&list, d);
        }
    sh->loops++;
    for (int i = 0; ok && i < list.n; i++) {
        if (!(ok = tosh_var_set(sh, n->words[0]->text, list.v[i], 0))) break;
        code = tosh_eval(sh, n->a, tested);
        if (loop_ends(sh)) break;
    }
    sh->loops--;
    tosh_argv_free(&list);
    if (!ok && !tosh_stopping(sh)) { tosh_fatal(sh, TOSH_ST_SYNTAX); return TOSH_ST_SYNTAX; }
    return tosh_stopping(sh) ? sh->last_status : code;
}

static int eval_case(struct tosh *sh, const struct tosh_node *n, int tested) {
    char *s = tosh_expand_one(sh, n->words[0], 0, TOSH_X_ONE);
    int bad = !s;
    const struct tosh_node *hit = 0;
    for (const struct tosh_node *i = n->a; i && !hit && !bad; i = i->next) {
        for (int k = 0; k < i->nword && !hit; k++) {
            char *pat = tosh_expand_one(sh, i->words[k], 0, TOSH_X_PATTERN);
            if (!pat) { bad = 1; break; }
            if (fnmatch(pat, s, 0) == 0) hit = i;
            free(pat);
        }
    }
    free(s);
    if (bad) {
        if (!tosh_stopping(sh)) tosh_fatal(sh, TOSH_ST_SYNTAX);
        return sh->last_status;
    }
    return hit && hit->a ? tosh_eval(sh, hit->a, tested) : 0;
}

static int eval_node(struct tosh *sh, const struct tosh_node *n, int tested) {
    const struct tosh_builtin *b;
    int code = 0;
    switch (n->kind) {
    case N_SIMPLE:
        return eval_simple(sh, n, tested);
    case N_PIPE:
        return tosh_run_pipeline(sh, n->a, 1, n, 0, tested);
    case N_SUBSHELL:
        return tosh_run_pipeline(sh, n, 0, n, 0, tested);
    case N_BG:
        // One background job, whatever it is: `a && b &` runs both there,
        // the only reading in which `&` means what it says.
        return tosh_run_pipeline(sh, n->a->kind == N_PIPE ? n->a->a : n->a, n->a->kind == N_PIPE,
                            n->a, 1, 0);
    case N_SEQ:
        for (const struct tosh_node *c = n->a; c; c = c->next) {
            code = tosh_eval(sh, c, tested);
            if (tosh_stopping(sh)) break;
        }
        return code;
    case N_AND: case N_OR:
        code = tosh_eval(sh, n->a, 1);
        if (tosh_stopping(sh) || (code == 0) != (n->kind == N_AND)) return code;
        return tosh_eval(sh, n->b, tested);
    case N_NOT:
        code = tosh_eval(sh, n->a, 1);
        return tosh_stopping(sh) ? code : !code;
    case N_GROUP:
        return tosh_eval(sh, n->a, tested);
    case N_IF:
        code = tosh_eval(sh, n->a, 1);
        if (tosh_stopping(sh)) return code;
        if (code == 0) return tosh_eval(sh, n->b, tested);
        return n->c ? tosh_eval(sh, n->c, tested) : 0;
    case N_WHILE: case N_UNTIL:
        return eval_while(sh, n, tested);
    case N_FOR:
        return eval_for(sh, n, tested);
    case N_CASE:
        return eval_case(sh, n, tested);
    case N_FUNC:
        if ((b = tosh_builtin_get(n->words[0]->text)) && (b->flags & TOSH_B_SPECIAL)) {
            tosh_say(sh, n->words[0]->text, ": a function cannot take this builtin's name");
            tosh_fatal(sh, TOSH_ST_SYNTAX);
            return TOSH_ST_SYNTAX;
        }
        return tosh_fn_set(sh, n->words[0]->text, n->a) ? 0 : TOSH_ST_ERROR;
    }
    return code;
}

// Runs a node and answers its status, which is also `$?`. `tested`: its
// status is being asked, so a failure is an answer and not `set -e`'s.
int tosh_eval(struct tosh *sh, const struct tosh_node *n, int tested) {
    if (!n) return 0;
    tosh_poll(sh);
    if (tosh_stopping(sh)) return sh->last_status;
    if (sh->opts & TOSH_O_NOEXEC) return 0;
    if (sh->depth >= DEPTH_MAX) {
        tosh_say(sh, "commands nested too deeply -- a function calling itself?");
        tosh_fatal(sh, TOSH_ST_SYNTAX);
        return TOSH_ST_SYNTAX;
    }
    if (n->kind != N_SIMPLE) sh->tail = 0;
    sh->depth++;
    sh->line = n->line;
    int code, own_redirs = n->kind != N_SIMPLE && n->kind != N_SUBSHELL && n->redirs, refused = 0;
    if (own_redirs) {
        struct tosh_redirs r;
        int ok = tosh_redirs_apply(sh, n->redirs, &r);
        if (ok > 0) {
            sh->frames++;
            code = eval_node(sh, n, tested);
            sh->frames--;
            tosh_redirs_undo(sh, &r);
        } else {
            code = TOSH_ST_SYNTAX;
            refused = 1;
            if (ok < 0 && !tosh_stopping(sh)) tosh_fatal(sh, code);
        }
    } else {
        code = eval_node(sh, n, tested);
    }
    sh->depth--;
    // A job the user stopped is 128 + its signal, bash's 148 for Ctrl-Z
    // -- the waitpid code above 255 is this kernel's, not a status.
    if (SIGNAL_IS_STOP(code)) code = 128 + (code - SIGNAL_STOP_BASE);
    else if (code < 0) code = TOSH_ST_ERROR;   // a wait that failed is no status
    sh->last_status = code;
    if (code && !tested && (sh->opts & TOSH_O_ERREXIT) && !tosh_stopping(sh) &&
        (n->kind == N_SIMPLE || n->kind == N_PIPE || n->kind == N_SUBSHELL || refused)) {
        sh->exit_requested = 1;
        sh->exit_code = code;
    }
    return code;
}

