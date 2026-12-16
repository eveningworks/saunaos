// See uosrelease.h.
//
// NO BUILD STAMP IN HERE: this is libbase, and a commit id compiled into it
// (base/ubuild.h) would change /lib/libbase.so with every commit -- and an
// update touching /lib waits for a restart. version.h's bare version moves
// only when VERSION does.
#include "base/uosrelease.h"
#include "base/uconf.h"
#include "version.h"   // SAUNAOS_VERSION only -- never its commit macros
#include <string.h>
#include <stdio.h>

// os-release(5) quotes a value with spaces; the shared parser keeps the quotes.
static void field(const struct etc_config_buf *b, const char *key, char *out, unsigned cap) {
    char v[192];
    out[0] = '\0';
    if (!etc_config_buf_get(b, key, v, sizeof v)) return;
    size_t n = strlen(v);
    char *s = v;
    if (n >= 2 && (v[0] == '"' || v[0] == '\'') && v[n - 1] == v[0]) {
        v[n - 1] = '\0';
        s++;
    }
    snprintf(out, cap, "%s", s);
}

static int read_one(const char *path, struct uos_release *r) {
    struct etc_config_buf b;
    memset(&b, 0, sizeof b);
    memset(r, 0, sizeof *r);
    if (!uconf_load(path, &b)) return 0;
    field(&b, "VERSION", r->version, sizeof r->version);
    field(&b, "VERSION_ID", r->version_id, sizeof r->version_id);
    field(&b, "BUILD_ID", r->build_id, sizeof r->build_id);
    field(&b, "SAUNAOS_BUILD_DATE", r->build_date, sizeof r->build_date);
    field(&b, "SAUNAOS_KERNEL_ID", r->kernel_id, sizeof r->kernel_id);
    field(&b, "SAUNAOS_SOURCE_URL", r->source_url, sizeof r->source_url);
    etc_config_buf_free(&b);
    return r->version[0] != '\0';
}

int uos_release_read(struct uos_release *r) {
    if (read_one(UOSRELEASE_PATH, r)) {
        if (!r->version_id[0]) snprintf(r->version_id, sizeof r->version_id, "%s", SAUNAOS_VERSION);
        return 1;
    }
    memset(r, 0, sizeof *r);
    snprintf(r->version, sizeof r->version, "%s", SAUNAOS_VERSION);
    snprintf(r->version_id, sizeof r->version_id, "%s", SAUNAOS_VERSION);
    return 0;
}
