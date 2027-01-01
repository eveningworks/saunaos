// cp's and mv's shared half, described in ufilecmd.h.
#include "base/ufilecmd.h"
#include "base/cmd.h"
#include "base/uask.h"
#include "kpath.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void on_error(void *ctx, const char *path, int err) {
    cmd_fail_err(((struct ufilecmd *)ctx)->name, path, err);
}

static void on_done(void *ctx, const char *src, const char *dst) {
    (void)ctx;
    printf("'%s' -> '%s'\n", src, dst);
}

static int on_conflict(void *ctx, const char *src, const char *dst, char *rename_out, int cap) {
    struct ufilecmd *c = ctx;
    (void)rename_out;
    (void)cap;
    // A FOLDER ONTO A FOLDER MERGES, and the files inside are each asked
    // about on their own. (Onto a file: folder_onto_file() refused it.)
    struct sys_stat st;
    if (sys_stat(src, &st) == 0 && st.is_dir) return UFILEOP_OVERWRITE;
    if (c->keep > c->ask) return UFILEOP_SKIP;
    if (!c->ask) return UFILEOP_OVERWRITE;

    char *q = 0;
    int yes = asprintf(&q, "%s: replace '%s'?", c->name, dst) < 0 ? 0 : uask_yes_no(q, 0);
    free(q);
    if (yes == UASK_NO_TERMINAL) {
        cmd_fail_msg(c->name, dst, "exists, and -i has no terminal to ask on");
        c->failed = 1;
    }
    return yes == 1 ? UFILEOP_OVERWRITE : UFILEOP_SKIP;
}

// The engine names a copy after its source's last component, and `dir/`,
// which is how Tab leaves a folder, has an empty one: it would spill the
// folder's contents into the destination.
static void trim_folder(char *path) {
    struct sys_stat st;
    size_t n = strlen(path);
    if (n < 2 || path[n - 1] != '/' || sys_stat(path, &st) != 0 || !st.is_dir) return;
    while (n > 1 && path[n - 1] == '/') path[--n] = '\0';
}

// Said here because the engine's move would set the file aside for it.
static int folder_onto_file(struct ufilecmd *c, const char *src, const char *dst) {
    struct sys_stat s, d;
    if (sys_stat(src, &s) != 0 || !s.is_dir) return 0;
    char *to = ufileop_resolve_dest(src, dst);
    int bad = to && sys_stat(to, &d) == 0 && !d.is_dir;
    if (bad) cmd_fail_msg(c->name, to, "is a file, and a folder does not replace it");
    free(to);
    return bad;
}

// Does an earlier source have this one's name? `mv a/x b/x dir` would
// put the second over the first, which is then nowhere. (`a/.` has no
// name: it is a's contents.)
static int same_name_before(char *const *arg, int i) {
    const char *name = k_path_basename(arg[i]);
    if (strcmp(name, ".") == 0) return 0;
    for (int k = 0; k < i; k++)
        if (strcmp(k_path_basename(arg[k]), name) == 0) return 1;
    return 0;
}

int ufilecmd_run(struct ufilecmd *c, char *const *arg, int n) {
    const char *dst = arg[n - 1];
    struct sys_stat st;
    if (n > 2 && (sys_stat(dst, &st) != 0 || !st.is_dir)) {
        cmd_fail_msg(c->name, dst, "is not a folder, and there are several sources");
        return 1;
    }
    struct ufileop_policy policy = {
        .ctx = c,
        .on_error = on_error,
        .on_conflict = c->ask || c->keep ? on_conflict : 0,
        .on_done = c->verbose ? on_done : 0,
        .keep = c->attrs,
    };
    for (int i = 0; i < n - 1; i++) trim_folder(arg[i]);
    for (int i = 0; i < n - 1; i++) {
        if (same_name_before(arg, i)) {
            cmd_fail_msg(c->name, arg[i], "another source has the same name -- not replacing it");
            c->failed = 1;
        } else if ((c->refuse && c->refuse(arg[i], dst)) || folder_onto_file(c, arg[i], dst)) {
            c->failed = 1;
        } else if (c->one(arg[i], dst, &c->op, &policy) != UFILEOP_OK) {
            c->failed = 1;
        }
    }
    int late = ufileop_settle(&c->op);
    if (late) {
        cmd_fail_msg(c->name, dst, strerror(-late));
        c->failed = 1;
    }
    fflush(stdout);
    return c->failed ? 1 : 0;
}
