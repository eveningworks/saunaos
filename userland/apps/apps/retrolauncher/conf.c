// conf.c -- paths in the launcher's own state file, one or a list of them between '|' (retrolauncher.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uappend.h"
#include "base/uconf.h"
#include "etc_config.h"
#include "apps/apps/retrolauncher/retrolauncher.h"

// '#' starts a comment in a setting's value and '|' parts a list, so they and '%' are written as a URL writes them.
char *rconf_path(const char *v) {
    struct k_text t;
    uappend_grow(&t);
    for (; *v; v++) k_append(&t, strchr("#|%", *v) ? "%%%02X" : "%c", (unsigned char)*v);
    return uappend_take(&t);
}
void rconf_plain(char *v) {
    char *o = v;
    for (; *v; v++) {
        unsigned c;
        if (*v == '%' && sscanf(v + 1, "%2x", &c) == 1 && strchr("#|%", (int)c) && c) { *o++ = (char)c; v += 2; }
        else *o++ = *v;
    }
    *o = 0;
}

void rconf_list_load(const char *key, struct rconf_list *l) {
    struct etc_config_buf buf;
    char *v = uconf_load(LAUNCHER_CONF, &buf) ? uconf_buf_dup(&buf, 0, key) : 0;
    for (char *e = v ? strtok(v, "|") : 0; e; e = strtok(0, "|")) {
        rconf_plain(e);
        rconf_list_add(l, e);
    }
    free(v);
    etc_config_buf_free(&buf);
}

int rconf_list_add(struct rconf_list *l, const char *s) {
    char **g = realloc(l->s, sizeof *g * (size_t)(l->n + 1)), *c = g ? strdup(s) : 0;
    if (g) l->s = g;
    if (!c) return 0;
    l->s[l->n++] = c;
    return 1;
}

void rconf_list_drop(struct rconf_list *l, int i) {
    free(l->s[i]);
    memmove(l->s + i, l->s + i + 1, sizeof *l->s * (size_t)(--l->n - i));
}

void rconf_list_save(const char *key, const struct rconf_list *l) {
    struct k_text t;
    uappend_grow(&t);
    for (int k = 0; k < l->n; k++) {
        char *one = rconf_path(l->s[k]);
        k_append(&t, "%s%s", k ? "|" : "", one ? one : "");
        free(one);
    }
    char *v = uappend_take(&t);
    if (v && l->n) uconf_set(LAUNCHER_CONF, key, v);
    else if (!l->n) uconf_unset(LAUNCHER_CONF, key);
    free(v);
}
