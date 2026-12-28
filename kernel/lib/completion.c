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
//
// `expanded` is the word with its `~`/`$NAME` expanded, or NULL: the
// folder is found through it, the candidates keep what was typed. Both
// end in the same literal file part (read_shell() expands nothing past
// the last '/'), so splitting each at its last '/' splits them alike.
static void complete_path(const struct completion_env *env,
                           struct completion_collector *c, const char *word,
                           const char *expanded, int dirs_only) {
    int last_slash = -1;
    for (int i = 0; word[i]; i++) if (word[i] == '/') last_slash = i;
    if (expanded && last_slash < 0) {
        // `~` alone: its folder, as `~/` -- and a `~tilde` here as well,
        // since tosh reads `~` before anything but `/` literally.
        char *home = env->alloc(COMPLETION_PATH_MAX);
        if (!home) { c->out->truncated = 1; return; }
        if (env->resolve(expanded, home, COMPLETION_PATH_MAX) && env->is_dir(home))
            add_candidate_parts(c, word, word, "", "/");
        env->release(home);
        expanded = 0;
    }
    const char *src = expanded ? expanded : word;
    int src_slash = -1;
    for (int i = 0; src[i]; i++) if (src[i] == '/') src_slash = i;

    // dlen keeps the leading '/' for a root-relative word.
    int dlen = src_slash < 0 ? 0 : src_slash == 0 ? 1 : src_slash;
    char *dir_part = dup_n(env, src, (size_t)dlen);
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

// ---- variable names ----

static int name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static int name_char(char c) { return name_start(c) || (c >= '0' && c <= '9'); }

static const char *g_var_head;   // the word up to and including `$` or `${`
static int g_var_braced;

// A name the env lists: `}` after it in `${`, and `/` when its value is
// a folder (bash's), so the next Tab goes on into it.
//
// An environment key the shell cannot name (`A.B`, `A-B`) is not offered:
// `$A.B` expands `$A`.
static void var_cb(const char *name) {
    struct completion_collector *c = g_active;
    if (!name_start(name[0])) return;
    for (int i = 1; name[i]; i++) if (!name_char(name[i])) return;
    if (k_strncmp(name, c->prefix, (int)c->prefix_len) != 0) return;
    const char *suffix = "";
    if (g_var_braced) {
        suffix = "}";
    } else {
        const char *v = c->env->getvar(name);
        if (v && v[0] == '/' && c->env->is_dir(v)) suffix = "/";
    }
    add_candidate_parts(c, name, g_var_head, name, suffix);
}

// The `$NAME` the cursor is in, at byte `var_at` of `word`.
static void complete_vars(const struct completion_env *env, struct completion_collector *c,
                          const char *word, int var_at, int braced) {
    if (!env->list_vars || !env->getvar) return;
    size_t hl = (size_t)var_at + 1 + (size_t)braced;
    char *head = dup_n(env, word, hl);
    if (!head) { c->out->truncated = 1; return; }
    struct completion_collector inner = *c;
    inner.prefix = word + hl;
    inner.prefix_len = (uint32_t)k_strlen(word + hl);
    g_active = &inner;
    g_var_head = head;
    g_var_braced = braced;
    env->list_vars(var_cb);
    g_active = 0;
    *c = inner;
    c->prefix = word;
    c->prefix_len = (uint32_t)k_strlen(word);
    env->release(head);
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
    // `value` with its `~` and `$NAME` expanded, when the word has one
    // before its last '/' (or is `~`); NULL otherwise.
    char *expanded;
    int var_at;      // the `$` of a name the cursor is still in, -1 for none
    int var_braced;  // ...written `${`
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

// A string grown through the env's heap; `oom` once it could not grow.
struct sbuf {
    const struct completion_env *env;
    char *p;
    uint32_t n, cap;
    int oom;
};

static void sb_put(struct sbuf *b, const char *s, uint32_t len) {
    if (b->oom) return;
    if (b->n + len + 1 > b->cap) {
        uint32_t cap = b->cap ? b->cap * 2 : 64;
        while (cap < b->n + len + 1) cap *= 2;
        char *g = b->env->alloc(cap);
        if (!g) { b->oom = 1; return; }
        if (b->p) { k_memcpy(g, b->p, b->n); b->env->release(b->p); }
        b->p = g;
        b->cap = cap;
    }
    k_memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = '\0';
}

// One word being read: the text with its quoting removed, and beside it
// the same text with `~` and `$NAME` expanded.
struct word_read {
    char *buf;      // unquoted; sized to the line, which unquoting only shortens
    int n;
    struct sbuf x;  // expanded
    int exp_end;    // bytes of buf up to the end of the last expansion, -1 none
    int exp_bad;    // a `$` tosh expands and this cannot (`$?`): expand nothing
};

static void wr_put(struct word_read *r, char c) {
    r->buf[r->n++] = c;
    sb_put(&r->x, &c, 1);
}

static void wr_reset(struct word_read *r) {
    r->n = 0;
    r->x.n = 0;
    r->exp_end = -1;
    r->exp_bad = 0;
}

// The `$` at line[i], read as tosh_expand.c's dollar() reads it: `$NAME` or
// `${NAME}` is expanded, one the cursor is still in is marked for name
// completion. Returns the index of its last byte.
static int read_dollar(const struct completion_env *env, const char *line, int i, int cursor,
                       struct word_read *r, struct word_at *w) {
    int j = i + 1, braced = 0;
    if (j < cursor && line[j] == '{') { braced = 1; j++; }
    int ns = j;
    if (j < cursor && name_start(line[j])) {
        j++;
        while (j < cursor && name_char(line[j])) j++;
    }
    int len = j - ns;
    if (j == cursor) {   // still typing the name
        w->var_at = r->n;
        w->var_braced = braced;
        for (int k = i; k < j; k++) wr_put(r, line[k]);
        return j - 1;
    }
    if (braced ? len > 0 && line[j] == '}' : len > 0) {
        if (braced) j++;
        for (int k = i; k < j; k++) r->buf[r->n++] = line[k];
        char *name = dup_n(env, line + ns, (size_t)len);
        if (!name) { r->x.oom = 1; return j - 1; }   // the word stays; nothing expands
        const char *v = env->getvar(name);   // unset: nothing, as tosh
        env->release(name);
        if (v) sb_put(&r->x, v, (uint32_t)k_strlen(v));
        r->exp_end = r->n;
        return j - 1;
    }
    // `$?`, `$$`, `${1}`: tosh expands them and this does not; a `$`
    // before anything else is itself.
    if (braced || (line[j] && k_strchr("?$!#@*-0123456789", line[j]))) r->exp_bad = 1;
    wr_put(r, '$');
    return i;
}

// POSIX shell syntax, read as tosh_parse.c and dash read it: a word ends at
// an unquoted blank or operator, quotes and `\` are removed, and an
// operator other than a redirection starts a new command -- so
// `ls; ca<TAB>` completes a command, and `sort < da<TAB>` a file.
//
// With env->getvar, `~` and `$NAME` are also expanded as tosh expands
// them, into w->expanded -- only when they lie before the word's last
// '/', which is all a path needs: the folder to list.
static int read_shell(const struct completion_env *env, const char *line, int cursor,
                      struct word_at *w) {
    struct word_read r = { 0 };
    r.buf = env->alloc((uint32_t)cursor + 1);
    if (!r.buf) return 0;
    r.x.env = env;
    r.exp_end = -1;
    int words = 0, redir = 0, redir_op = 0, tilde_alone = 0;
    int vars = env->getvar != 0;
    char q = 0;
    w->started = 0;
    for (int i = 0; i < cursor; i++) {
        char c = line[i];
        int after_redir_op = redir_op;
        redir_op = 0;
        if (q == '\'') {
            if (c == '\'') q = 0; else wr_put(&r, c);
            continue;
        }
        if (q == '"') {
            if (c == '"') q = 0;
            else if (c == '\\' && i + 1 < cursor && k_strchr("\"\\$`", line[i + 1]))
                wr_put(&r, line[++i]);
            else if (c == '$' && vars) i = read_dollar(env, line, i, cursor, &r, w);
            else wr_put(&r, c);
            continue;
        }
        if (c == '\\') {
            w->started = 1;
            if (i + 1 < cursor) wr_put(&r, line[++i]);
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
                        w->cmd = dup_n(env, r.buf, (size_t)r.n);
                        if (!w->cmd) {
                            env->release(r.buf);
                            if (r.x.p) env->release(r.x.p);
                            return 0;
                        }
                    }
                    words++;
                }
                wr_reset(&r);
                w->var_at = -1;
                tilde_alone = 0;
                w->started = 0;
            }
            if (c == '<' || c == '>') {
                redir = 1;
                redir_op = 1;
            } else if (is_op(c)) {
                words = 0;
                redir = 0;
            }
        } else if (c == '$' && vars) {
            w->started = 1;
            i = read_dollar(env, line, i, cursor, &r, w);
        } else if (c == '~' && vars && !w->started && (i + 1 == cursor || line[i + 1] == '/')) {
            // `~` alone or before a `/`: $HOME, as tosh_expand.c's tilde().
            w->started = 1;
            const char *home = env->getvar("HOME");
            if (home) {
                r.buf[r.n++] = '~';
                sb_put(&r.x, home, (uint32_t)k_strlen(home));
                r.exp_end = r.n;
                tilde_alone = i + 1 == cursor;
            } else {
                wr_put(&r, c);
            }
        } else {
            w->started = 1;
            wr_put(&r, c);
        }
    }
    r.buf[r.n] = '\0';
    w->value = r.buf;
    if (r.exp_end >= 0 && !r.exp_bad && !r.x.oom && w->var_at < 0) {
        int last_slash = -1;
        for (int k = 0; k < r.n; k++) if (r.buf[k] == '/') last_slash = k;
        if ((tilde_alone && r.n == 1) || (last_slash >= 0 && r.exp_end <= last_slash)) {
            w->expanded = r.x.p;
            r.x.p = 0;
        }
    }
    if (r.x.p) env->release(r.x.p);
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
    w.var_at = -1;

    if (cursor < 0) cursor = 0;
    int ok = env->shell_syntax ? read_shell(env, line, cursor, &w)
                               : read_plain(env, line, cursor, &w);
    const char *word = w.value ? w.value : "";

    collector_init(&c, env, out, word);
    if (!ok) {
        out->truncated = 1;   // out of memory: nothing offered, and said so
    } else if (w.var_at >= 0) {
        complete_vars(env, &c, word, w.var_at, w.var_braced);
    } else if (w.is_file) {
        complete_path(env, &c, word, w.expanded, 0);
    } else if (w.arg_index == 0) {
        if (env->commands)
            for (int i = 0; env->commands[i]; i++) add_candidate(&c, env->commands[i]);
        complete_executables(env, &c);
    } else {
        enum completion_domain d = COMPLETION_PATHS;
        if (env->arg_domain) d = env->arg_domain(&c, w.cmd, w.arg_index);
        if (d == COMPLETION_PATHS)    complete_path(env, &c, word, w.expanded, 0);
        else if (d == COMPLETION_DIRS) complete_path(env, &c, word, w.expanded, 1);
        // FILLED and NONE both leave the collector as the env left it.
    }

    collector_finish(&c);
    if (ok && env->shell_syntax) quote_insert(env, out, &w);
    if (w.value) env->release(w.value);
    if (w.cmd) env->release(w.cmd);
    if (w.expanded) env->release(w.expanded);
    return out->count;
}
