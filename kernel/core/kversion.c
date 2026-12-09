// See kversion.h.
//
// THE ONLY FILE THAT INCLUDES build_stamp.h. That header is regenerated
// on every build, so every build rebuilds this object and relinks --
// and nothing else. It is Linux's init/version.c, for the same reason
// and at the same cost.
#include "kversion.h"
#include "query.h"
#include "string.h"
#include "kfmt.h"
#include "version.h"      // SAUNAOS_VERSION, SAUNAOS_BUILD_ID
#include "build_stamp.h"  // SAUNAOS_BUILD_STAMP -- and NOWHERE else
#include <stddef.h>
#include "initcall.h"

// ARRAYS, NEVER LITERALS: a literal goes to a string section the linker
// tail-merges, so a shorter string ending the same way ("ff" in a test,
// against an id ending ...ff) is stored inside it and moves with every
// commit id -- the kernel's bytes change with no kernel change
// (tools/checks/check_stamps.py). Linux's linux_banner[] is an array too;
// these are of one FIXED size, so a "-dirty" id moves nothing after them
// (SAUNAOS_STAMP_ARRAY, version.h).
SAUNAOS_STAMP_ARRAY(k_banner, "SaunaOS " SAUNAOS_VERSION " (" SAUNAOS_BUILD_ID ") built " SAUNAOS_BUILD_STAMP);
SAUNAOS_STAMP_ARRAY(k_full, SAUNAOS_VERSION_FULL);
SAUNAOS_STAMP_ARRAY(k_build_id, SAUNAOS_BUILD_ID);
SAUNAOS_STAMP_ARRAY(k_stamp, SAUNAOS_BUILD_STAMP);

const char *kversion_banner(void) { return k_banner; }

const char *kversion_full(void) { return k_full; }

static int version_count(void) { return 1; } // scalar

static int version_fill(int index, void *out) {
    if (index != 0) return 0;
    struct query_version *v = out;
    k_memset(v, 0, sizeof *v);
    k_strlcpy(v->version,  SAUNAOS_VERSION,      sizeof v->version);
    k_strlcpy(v->build_id, k_build_id,           sizeof v->build_id);
    k_strlcpy(v->stamp,    k_stamp,              sizeof v->stamp);
    return 1;
}

// No numeric fields: everything here is a string, and QUERY_OP_FIELD_GET
// only answers scalars. A caller reads the record.
static const struct query_provider version_provider = {
    .cls = QUERY_VERSION,
    .name = "version",
    .record_size = sizeof(struct query_version),
    .flags = 0, // scalar
    .count = version_count,
    .fill = version_fill,
    .fields = NULL,
    .field_count = 0,
};

void kversion_query_init(void) {
    query_register(&version_provider);
}
INITCALL(kversion_query_init, INIT_QUERY);
