// A desklet type's manifest -- see udesklet_file.h.
#include "base/udesklet_file.h"
#include "base/uconf.h"
#include "base/ulistdir.h"
#include "base/upath.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dup_in(const struct etc_config_buf *b, const char *section, const char *key) {
    return uconf_buf_dup(b, section, key);
}

// "320x128" -> 320, 128. 0 for anything else.
static int parse_size(const char *v, int *w, int *h) {
    if (!v) return 0;
    char *end;
    long a = strtol(v, &end, 10);
    if (end == v || *end != 'x') return 0;
    const char *p = end + 1;
    long b = strtol(p, &end, 10);
    if (end == p || *end || a <= 0 || b <= 0 || a > 4096 || b > 4096) return 0;
    *w = (int)a;
    *h = (int)b;
    return 1;
}

// "long:Long;short:Short" -> the pairs. A pair without its colon is its own label.
static int parse_choices(const char *v, struct udesklet_setting *s) {
    int n = 1;
    for (const char *p = v; *p; p++) n += *p == ';';
    s->choices = calloc((size_t)n, sizeof *s->choices);
    if (!s->choices) return 0;
    s->n_choices = 0;
    const char *p = v;
    while (*p) {
        const char *e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len) {
            char *item = strndup(p, len);
            if (!item) return 0;
            char *colon = strchr(item, ':');
            struct udesklet_choice *c = &s->choices[s->n_choices++];
            if (colon) {
                *colon = '\0';
                c->value = item;
                c->label = strdup(colon + 1);
            } else {
                c->value = item;
                c->label = strdup(item);
            }
            if (!c->label) return 0;
        }
        p += len + (e ? 1 : 0);
    }
    return s->n_choices > 0;
}

static void setting_free(struct udesklet_setting *s) {
    free(s->key); free(s->label); free(s->def);
    free(s->req_key); free(s->req_value);
    for (int i = 0; i < s->n_choices; i++) { free(s->choices[i].value); free(s->choices[i].label); }
    free(s->choices);
}

void udesklet_type_free(struct udesklet_type *t) {
    if (!t) return;
    free(t->id); free(t->name); free(t->comment); free(t->icon); free(t->library);
    for (int i = 0; i < t->n_settings; i++) setting_free(&t->settings[i]);
    free(t->settings);
    memset(t, 0, sizeof *t);
}

int udesklet_type_load(const char *path, const char *id, struct udesklet_type *t) {
    memset(t, 0, sizeof *t);
    struct etc_config_buf b = { 0 };
    if (!uconf_load(path, &b)) { etc_config_buf_free(&b); return 0; }
    t->id = strdup(id);
    t->name = dup_in(&b, "Desklet", "Name");
    t->comment = dup_in(&b, "Desklet", "Comment");
    t->icon = dup_in(&b, "Desklet", "Icon");
    t->library = dup_in(&b, "Desklet", "Library");
    char *size = dup_in(&b, "Desklet", "Size"), *min = dup_in(&b, "Desklet", "MinSize");
    if (!parse_size(size, &t->w, &t->h)) t->w = 240, t->h = 120;
    if (!parse_size(min, &t->min_w, &t->min_h)) t->min_w = t->w, t->min_h = t->h;
    free(size);
    free(min);
    int ok = t->id && t->name && t->name[0] && t->library && t->library[0];
    int ns = etc_config_section_count(&b);
    if (ok && ns > 0) t->settings = calloc((size_t)ns, sizeof *t->settings);
    for (int i = 0; ok && t->settings && i < ns; i++) {
        char sec[ETC_CONFIG_SECTION_MAX];
        if (!etc_config_section_name(&b, i, sec, sizeof sec)) continue;
        if (strncmp(sec, "Setting ", 8) || !sec[8]) continue;
        struct udesklet_setting *s = &t->settings[t->n_settings];
        memset(s, 0, sizeof *s);
        char *type = dup_in(&b, sec, "Type");
        s->key = strdup(sec + 8);
        s->label = dup_in(&b, sec, "Label");
        s->def = dup_in(&b, sec, "Default");
        s->req_key = dup_in(&b, sec, "Requires");
        char *eq = s->req_key ? strchr(s->req_key, '=') : 0;
        if (eq) { *eq = '\0'; s->req_value = strdup(eq + 1); }
        if (!s->req_value) { free(s->req_key); s->req_key = 0; }   // malformed: no condition
        int good = s->key && s->label && type;
        if (good && !strcmp(type, "switch")) {
            s->type = UDESKLET_SET_SWITCH;
            if (!s->def) s->def = strdup("off");
        } else if (good && !strcmp(type, "choice")) {
            s->type = UDESKLET_SET_CHOICE;
            char *ch = dup_in(&b, sec, "Choices");
            good = ch && parse_choices(ch, s);
            free(ch);
            if (good && !s->def) s->def = strdup(s->choices[0].value);
        } else {
            good = 0;
        }
        free(type);
        if (good && s->def) t->n_settings++;
        else setting_free(s);
    }
    etc_config_buf_free(&b);
    if (!ok) { udesklet_type_free(t); return 0; }
    return 1;
}

static int by_name(const void *a, const void *b) {
    const struct udesklet_type *x = a, *y = b;
    return strcmp(x->name, y->name);
}

int udesklet_types_list(const char *dir, struct udesklet_type **out) {
    *out = 0;
    struct ulist_entry *e = 0;
    int n = ulistdir(dir, &e);
    if (n <= 0) { free(e); return 0; }
    struct udesklet_type *t = calloc((size_t)n, sizeof *t);
    if (!t) { free(e); return 0; }
    int k = 0;
    size_t sl = strlen(UDESKLET_SUFFIX);
    for (int i = 0; i < n; i++) {
        size_t len = strlen(e[i].name);
        if (e[i].is_dir || len <= sl || strcmp(e[i].name + len - sl, UDESKLET_SUFFIX)) continue;
        char id[sizeof e[i].name];
        snprintf(id, sizeof id, "%.*s", (int)(len - sl), e[i].name);
        char *path = upath_join(dir, e[i].name);
        if (!path) continue;
        if (udesklet_type_load(path, id, &t[k])) k++;
        free(path);
    }
    free(e);
    if (!k) { free(t); return 0; }
    qsort(t, (size_t)k, sizeof *t, by_name);
    *out = t;
    return k;
}

void udesklet_types_free(struct udesklet_type *t, int n) {
    for (int i = 0; i < n; i++) udesklet_type_free(&t[i]);
    free(t);
}

const struct udesklet_type *udesklet_type_find(const struct udesklet_type *t, int n,
                                               const char *id) {
    for (int i = 0; i < n; i++)
        if (!strcmp(t[i].id, id)) return &t[i];
    return 0;
}

const struct udesklet_setting *udesklet_setting_find(const struct udesklet_type *t,
                                                     const char *key) {
    for (int i = 0; i < t->n_settings; i++)
        if (!strcmp(t->settings[i].key, key)) return &t->settings[i];
    return 0;
}

int udesklet_any_saved(void) {
    char *path = malloc(UCONF_USER_PATH_MAX);
    if (!path) return 0;
    if (uconf_user_path(UDESKLET_CONF, path, UCONF_USER_PATH_MAX) != 1) strlcpy(path, UDESKLET_CONF, UCONF_USER_PATH_MAX);
    struct etc_config_buf b = { 0 };
    int any = 0, ns = uconf_load(path, &b) ? etc_config_section_count(&b) : 0;
    for (int i = 0; i < ns && !any; i++) {
        char sec[ETC_CONFIG_SECTION_MAX];
        any = etc_config_section_name(&b, i, sec, sizeof sec) && !strncmp(sec, "desklet ", 8) &&
              atoi(sec + 8) > 0;
    }
    etc_config_buf_free(&b);
    free(path);
    return any;
}

uint32_t udesklet_type_hash(const char *id) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)id; *p; p++) h = (h ^ *p) * 16777619u;
    return h;
}
