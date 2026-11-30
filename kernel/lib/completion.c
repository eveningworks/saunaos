// Tab-completion candidate generation -- see api/completion.h for the
// API, for why this is a pure function, and for why every filesystem
// touch goes through `struct completion_env`.
//
// COMPILED TWICE, into the kernel image and into libbase, the same
// as klineedit.c and ansi.c. It must therefore stay freestanding: the
// only includes here are the toolkit's, and memory comes from the env's
// `alloc`/`release` (kmalloc in ring 0, malloc in ring 3).
//
// Structure: split the line into words, decide which "domain" the word
// under the cursor belongs to (commands, a command's argument set, or
// the filesystem), then feed every candidate through add_candidate(),
// which does the prefix filtering and the common-prefix arithmetic in
// one place.
#include "completion.h"
#include "string.h"

// What `insert` points at when there is nothing to type: never freed.
static char g_none[1];

// ---- candidate collection ----

struct completion_collector {
    const struct completion_env *env;
    struct completion_result *out;
    const char *prefix;
    uint32_t prefix_len;
    uint32_t common;   // bytes of candidates[0] that every candidate shares
};

void completion_result_free(const struct completion_env *env, struct completion_result *r) {
    if (!r) return;
    for (int i = 0; i < r->count; i++) env->release(r->candidates[i]);
    if (r->candidates) env->release(r->candidates);
    if (r->insert && r->insert != g_none) env->release(r->insert);
    r->candidates = 0;
    r->count = r->cap = r->truncated = r->add_space = 0;
    r->insert = g_none;
}

static void collector_init(struct completion_collector *c, const struct completion_env *env,
                           struct completion_result *out, const char *prefix) {
    completion_result_free(env, out);
    c->env = env;
    c->out = out;
    c->prefix = prefix;
    c->prefix_len = (uint32_t)k_strlen(prefix);
    c->common = 0;
}

// Adds head + tail + suffix as a candidate if `match` starts with the
// collector's prefix.
//
// The two differ for paths: the prefix being matched is just the
// filename part ("ti"), while what the caller has to insert is the whole
// word ("/etc/timezones"). Comparing the full text against the filename
// prefix was the bug the first live test caught -- `cat /etc/ti<TAB>`
// silently found nothing.
//
// OUT OF MEMORY DROPS THE CANDIDATE AND SETS `truncated`, which every
// caller shows as "more matches not shown".
static void add_candidate_parts(struct completion_collector *c, const char *match,
                                const char *head, const char *tail, const char *suffix) {
    if (k_strncmp(match, c->prefix, (int)c->prefix_len) != 0) return;
    struct completion_result *out = c->out;

    // A duplicate is stored and dropped after the sort (collector_finish),
    // so a big folder costs n log n, not n squared.
    if (out->count == out->cap) {
        int cap = out->cap ? out->cap * 2 : 16;
        char **grown = cap > out->cap ? c->env->alloc((uint32_t)cap * (uint32_t)sizeof *grown) : 0;
        if (!grown) { out->truncated = 1; return; }
        for (int i = 0; i < out->count; i++) grown[i] = out->candidates[i];
        if (out->candidates) c->env->release(out->candidates);
        out->candidates = grown;
        out->cap = cap;
    }
    size_t hl = k_strlen(head), tl = k_strlen(tail), sl = k_strlen(suffix);
    char *s = c->env->alloc((uint32_t)(hl + tl + sl + 1));
    if (!s) { out->truncated = 1; return; }
    k_memcpy(s, head, hl);
    k_memcpy(s + hl, tail, tl);
    k_memcpy(s + hl + tl, suffix, sl + 1);

    if (out->count == 0) {
        c->common = (uint32_t)(hl + tl + sl);
    } else {
        uint32_t i = 0;
        while (i < c->common && out->candidates[0][i] == s[i]) i++;
        c->common = i;
    }
    out->candidates[out->count++] = s;
}

static void add_candidate(struct completion_collector *c, const char *name) {
    add_candidate_parts(c, name, "", name, "");
}

void completion_add(struct completion_collector *c, const char *name) {
    add_candidate(c, name);
}

// Heapsort of the pointers: in place and n log n, since a folder may
// hold thousands of matches and the list has no cap.
static void sift_down(char **a, int root, int n) {
    for (;;) {
        int child = 2 * root + 1;
        if (child >= n) return;
        if (child + 1 < n && k_strcmp(a[child], a[child + 1]) < 0) child++;
        if (k_strcmp(a[root], a[child]) >= 0) return;
        char *t = a[root]; a[root] = a[child]; a[child] = t;
        root = child;
    }
}

static void sort_candidates(struct completion_result *out) {
    char **a = out->candidates;
    int n = out->count;
    for (int i = n / 2 - 1; i >= 0; i--) sift_down(a, i, n);
    for (int end = n - 1; end > 0; end--) {
        char *t = a[0]; a[0] = a[end]; a[end] = t;
        sift_down(a, 0, end);
    }
}

// A NAME OFFERED TWICE IS OFFERED ONCE. Several domains overlap by
// design -- a name can be both a builtin and a program in PATH -- and
// without this each is listed twice. Sorted, a duplicate is a neighbour.
static void drop_duplicates(const struct completion_env *env, struct completion_result *out) {
    int w = 0;
    for (int i = 0; i < out->count; i++) {
        if (w > 0 && !k_strcmp(out->candidates[w - 1], out->candidates[i])) {
            env->release(out->candidates[i]);
            continue;
        }
        out->candidates[w++] = out->candidates[i];
    }
    out->count = w;
}

// Turns the common prefix into what to actually TYPE: the part of it the
// user has not typed already. Every candidate shares it, so it is read
// off any one of them.
static void collector_finish(struct completion_collector *c) {
    struct completion_result *out = c->out;
    out->insert = g_none;
    if (out->count == 0) return;

    // Fewer agreed bytes than are typed can only happen when the prefix
    // being matched is not the prefix being replaced (the path case).
    if (c->common > c->prefix_len) {
        uint32_t extra = c->common - c->prefix_len;
        char *ins = c->env->alloc(extra + 1);
        if (ins) {
            k_memcpy(ins, out->candidates[0] + c->prefix_len, extra);
            ins[extra] = '\0';
            out->insert = ins;
        } else {
            out->truncated = 1;   // nothing typed, and no space after it either
        }
    }
    sort_candidates(out);
    drop_duplicates(c->env, out);

    if (out->count == 1 && !out->truncated) {
        size_t clen = k_strlen(out->candidates[0]);
        out->add_space = (clen > 0 && out->candidates[0][clen - 1] == '/') ? 0 : 1;
    }
}

// Copies `n` bytes of `s` into a fresh string from the env, or NULL.
static char *dup_n(const struct completion_env *env, const char *s, size_t n) {
    char *d = env->alloc((uint32_t)n + 1);
    if (!d) return 0;
    k_memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

// ---- filesystem candidates ----

// The listing callback takes no context pointer -- it matches ring 0's
// fs_list(), which has none -- so the in-flight collector is reachable
// from a file-scope pointer. Safe because nothing re-enters completion
// mid-listing, and NOT for the reason it looks like. This file is
// compiled TWICE, so each ring has its own copy of these statics: the
// kernel's is reached only from kernel/shell/shell.c (the rescue shell, on no
// syscall path), and ring 3's lives in one single-threaded process's
// own address space. A ring-3 process preempting the rescue shell
// mid-Tab therefore cannot touch the statics it is standing on --
// which is what keeps this true now a syscall can be preempted.
static struct completion_collector *g_active;
static const char *g_dir_prefix; // the part of the word before the last '/'
static int g_skip_dirs;          // walking PATH: a directory is not a command
static int g_only_dirs;          // completing `cd`: a file is not a directory

static void list_cb(const char *name, uint32_t size, int is_dir) {
    (void)size;
    // A DIRECTORY IS NEVER A COMMAND. Walking PATH used to offer
    // /bin/wm as the candidate `wm/`, which cannot be a first word.
    if (g_skip_dirs && is_dir) return;
    if (g_only_dirs && !is_dir) return;
    // The filename prefix has no '/' (the word was split at its last
    // one), so matching the bare name is matching "name/" too. What is
    // stored is the directory part typed, the name, and a '/' for a
    // directory so the next Tab descends.
    add_candidate_parts(g_active, name, g_dir_prefix, name, is_dir ? "/" : "");
}

// Completes `word` as a path. The word is split at its last '/': the
// part before it names the directory to list (resolved against the
// shell's cwd), the part after it is the prefix to match. Candidates
// come back as whole words (directory part included) so the caller can
// treat them uniformly with every other domain.
static void complete_path(const struct completion_env *env,
                           struct completion_collector *c, const char *word,
                           int dirs_only) {
    int last_slash = -1;
    for (int i = 0; word[i]; i++) if (word[i] == '/') last_slash = i;

    // dlen keeps the leading '/' for a root-relative word.
    int dlen = last_slash < 0 ? 0 : last_slash == 0 ? 1 : last_slash;
    char *dir_part = dup_n(env, word, (size_t)dlen);
    char *dir_prefix = dup_n(env, word, (size_t)(last_slash + 1));
    char *resolved = env->alloc(COMPLETION_PATH_MAX);
    if (!dir_part || !dir_prefix || !resolved) {
        c->out->truncated = 1;
        goto out;
    }
    if (!env->resolve(dir_part[0] ? dir_part : 0, resolved, COMPLETION_PATH_MAX)) goto out;
    if (!env->is_dir(resolved)) goto out;

    // Re-point the collector's prefix at the filename part only; the
    // callback prepends dir_prefix so candidates stay whole words.
    const char *file_prefix = last_slash < 0 ? word : word + last_slash + 1;
    struct completion_collector inner = *c;
    inner.prefix = file_prefix;
    inner.prefix_len = (uint32_t)k_strlen(file_prefix);

    g_active = &inner;
    g_dir_prefix = dir_prefix;
    g_only_dirs = dirs_only;
    env->list_dir(resolved, list_cb);
    g_only_dirs = 0;
    g_active = 0;

    // add_candidate() matched against the filename part, but the caller
    // is replacing the whole word -- so the prefix the common-prefix
    // arithmetic must subtract is the whole word, not just the filename.
    *c = inner;
    c->prefix = word;
    c->prefix_len = (uint32_t)k_strlen(word);
out:
    if (dir_part) env->release(dir_part);
    if (dir_prefix) env->release(dir_prefix);
    if (resolved) env->release(resolved);
}

// Everything a bare name can resolve to: whatever the env declares as
// non-file names, then every executable in every PATH directory.
//
// A name appearing in more than one PATH directory is offered once --
// add_candidate_parts() dedupes. That is not the same as PATH order
// becoming irrelevant: the FIRST match still wins at run time, and
// completion is only saying the name exists.
static void complete_executables(const struct completion_env *env,
                                  struct completion_collector *c) {
    if (env->extra_count && env->extra_name)
        for (int i = 0, n = env->extra_count(); i < n; i++)
            add_candidate(c, env->extra_name(i));

    if (!env->path_count || !env->path_dir) return;

    struct completion_collector inner = *c;
    g_active = &inner;
    g_dir_prefix = g_none;
    g_skip_dirs = 1;
    for (int i = 0, n = env->path_count(); i < n; i++) {
        const char *dir = env->path_dir(i);
        if (dir && env->is_dir(dir)) env->list_dir(dir, list_cb);
    }
    g_skip_dirs = 0;
    g_active = 0;
    *c = inner;
}

// ---- reading the line ----

// The word under the cursor, as the shell will read it.
struct word_at {
    char *value;     // its text so far with the quoting removed: what to match
    char *cmd;       // its command's first word, unquoted; NULL in first position
    int arg_index;   // 0 = the command itself, 1 = its first argument, ...
    int is_file;     // the target of a `<`/`>`: a path, whatever the command
    char quote;      // the quote open at the cursor: '\'', '"' or 0
    int escaped;     // a `\` was typed last, so it escapes what comes next
    int started;     // anything of the word is typed, a quote included
};

// Words split at spaces only -- the rescue shell's syntax, which has no
// quoting and no operators.
static int read_plain(const struct completion_env *env, const char *line, int cursor,
                      struct word_at *w) {
    int start = cursor;
    while (start > 0 && line[start - 1] != ' ') start--;
    w->value = dup_n(env, line + start, (size_t)(cursor - start));

    // Skipping runs of spaces, so "cat   /et<TAB>" behaves like "cat /et<TAB>".
    int i = 0, words = 0;
    while (i < start) {
        while (i < start && line[i] == ' ') i++;
        if (i >= start) break;
        int wstart = i;
        while (i < start && line[i] != ' ') i++;
        if (words == 0) w->cmd = dup_n(env, line + wstart, (size_t)(i - wstart));
        words++;
    }
    w->arg_index = words;
    return w->value && (words == 0 || w->cmd);
}

static int is_blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int is_op(char c) {
    return c == ';' || c == '&' || c == '|' || c == '(' || c == ')' || c == '<' || c == '>';
}

// POSIX shell syntax, read as tosh_lex() and dash read it: a word ends at
// an unquoted blank or operator, quotes and `\` are removed, and an
// operator other than a redirection starts a new command -- so
// `ls; ca<TAB>` completes a command, and `sort < da<TAB>` a file.
static int read_shell(const struct completion_env *env, const char *line, int cursor,
                      struct word_at *w) {
    char *buf = env->alloc((uint32_t)cursor + 1);   // unquoting only shortens
    if (!buf) return 0;
    int n = 0, words = 0, redir = 0, redir_op = 0;
    char q = 0;
    w->started = 0;
    for (int i = 0; i < cursor; i++) {
        char c = line[i];
        int after_redir_op = redir_op;
        redir_op = 0;
        if (q == '\'') {
            if (c == '\'') q = 0; else buf[n++] = c;
            continue;
        }
        if (q == '"') {
            if (c == '"') q = 0;
            else if (c == '\\' && i + 1 < cursor && k_strchr("\"\\$`", line[i + 1]))
                buf[n++] = line[++i];
            else buf[n++] = c;
            continue;
        }
        if (c == '\\') {
            w->started = 1;
            if (i + 1 < cursor) buf[n++] = line[++i];
            else w->escaped = 1;
        } else if (c == '\'' || c == '"') {
            w->started = 1;
            q = c;
        } else if (c == '&' && after_redir_op) {
            // `>&2`, `2>&1`: dash's descriptor copy, still the redirection
        } else if (is_blank(c) || is_op(c)) {
            if (w->started) {
                if (redir) {
                    redir = 0;             // that word was the file
                } else {
                    if (words == 0) {
                        if (w->cmd) env->release(w->cmd);
                        w->cmd = dup_n(env, buf, (size_t)n);
                        if (!w->cmd) { env->release(buf); return 0; }
                    }
                    words++;
                }
                n = 0;
                w->started = 0;
            }
            if (c == '<' || c == '>') {
                redir = 1;
                redir_op = 1;
            } else if (is_op(c)) {
                words = 0;
                redir = 0;
            }
        } else {
            w->started = 1;
            buf[n++] = c;
        }
    }
    buf[n] = '\0';
    w->value = buf;
    w->quote = q;
    w->is_file = redir;
    w->arg_index = words;
    if (words == 0 && w->cmd) { env->release(w->cmd); w->cmd = 0; }
    return 1;
}

// Needs a `\` outside quotes to stay one literal character of one word.
// `#` and `~` mean something only where a word starts.
static int needs_escape(char c, int word_start) {
    switch (c) {
    case ' ': case '\t': case '\n': case ';': case '&': case '|': case '(': case ')':
    case '<': case '>': case '\'': case '"': case '\\': case '$': case '`':
    case '*': case '?': case '[':
        return 1;
    case '#': case '~':
        return word_start;
    default:
        return 0;
    }
}

// Rewrites out->insert in the quoting open at the cursor -- `\ ` outside
// quotes, `'\''` inside single ones, `\"` inside double ones -- and
// closes that quote after the one candidate that is complete (bash's and
// zsh's shape). A `\` typed last has already escaped the first byte.
static void quote_insert(const struct completion_env *env, struct completion_result *out,
                         const struct word_at *w) {
    const char *raw = out->insert;
    int close = out->add_space && w->quote;
    if (w->escaped && !raw[0]) out->add_space = 0;   // `\` + space is not a separator
    if (!raw[0] && !close) return;

    uint32_t len = 0;
    for (int pass = 0; pass < 2; pass++) {
        char *d = 0;
        if (pass) {
            d = env->alloc(len + 1);
            if (!d) {   // nothing typed rather than something unquoted
                if (raw != g_none) env->release((void *)raw);
                out->insert = g_none;
                out->add_space = 0;
                out->truncated = 1;
                return;
            }
        }
        uint32_t o = 0;
        for (int k = 0; raw[k]; k++) {
            char c = raw[k];
            int raw_first = k == 0 && w->escaped;
            const char *esc = 0;
            if (w->quote == '\'') {
                if (c == '\'') esc = "'\\''";
            } else if (w->quote == '"') {
                if (!raw_first && k_strchr("\"\\$`", c)) esc = "\\";
            } else if (!raw_first && needs_escape(c, k == 0 && !w->started)) {
                esc = "\\";
            }
            if (esc && esc[1]) {   // replaces the byte
                for (int j = 0; esc[j]; j++) { if (pass) d[o] = esc[j]; o++; }
                continue;
            }
            if (esc) { if (pass) d[o] = '\\'; o++; }
            if (pass) d[o] = c;
            o++;
        }
        if (close) { if (pass) d[o] = w->quote; o++; }
        if (pass) {
            d[o] = '\0';
            if (raw != g_none) env->release((void *)raw);
            out->insert = d;
        }
        len = o;
    }
}

// ---- entry point ----

int completion_run_env(const struct completion_env *env, const char *line,
                        int cursor, struct completion_result *out) {
    struct completion_collector c;
    struct word_at w = { 0 };

    if (cursor < 0) cursor = 0;
    int ok = env->shell_syntax ? read_shell(env, line, cursor, &w)
                               : read_plain(env, line, cursor, &w);
    const char *word = w.value ? w.value : "";

    collector_init(&c, env, out, word);
    if (!ok) {
        out->truncated = 1;   // out of memory: nothing offered, and said so
    } else if (w.is_file) {
        complete_path(env, &c, word, 0);
    } else if (w.arg_index == 0) {
        if (env->commands)
            for (int i = 0; env->commands[i]; i++) add_candidate(&c, env->commands[i]);
        complete_executables(env, &c);
    } else {
        enum completion_domain d = COMPLETION_PATHS;
        if (env->arg_domain) d = env->arg_domain(&c, w.cmd, w.arg_index);
        if (d == COMPLETION_PATHS)    complete_path(env, &c, word, 0);
        else if (d == COMPLETION_DIRS) complete_path(env, &c, word, 1);
        // FILLED and NONE both leave the collector as the env left it.
    }

    collector_finish(&c);
    if (ok && env->shell_syntax) quote_insert(env, out, &w);
    if (w.value) env->release(w.value);
    if (w.cmd) env->release(w.cmd);
    return out->count;
}
