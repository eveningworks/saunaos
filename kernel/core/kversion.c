// See kversion.h.
//
// THE ONLY FILE THAT INCLUDES kernel_id.h, the hash of every other kernel
// object (tools/build/gen_kernel_id.py): it is rewritten only when that
// changes, so this recompiles only then -- and nothing here may name the
// commit or the build time, or every commit would change kernel.bin and
// every update would need a full restart.
#include "kversion.h"
#include "query.h"
#include "string.h"
#include "kfmt.h"
#include "version.h"      // SAUNAOS_VERSION, SAUNAOS_STAMP_ARRAY -- never its commit id
#include "kernel_id.h"    // SAUNAOS_KERNEL_ID -- and NOWHERE else
#include <stddef.h>
#include "initcall.h"

// ARRAYS, NEVER LITERALS: a literal goes to a string section the linker
// tail-merges, so a shorter string ending the same way is stored inside
// it and moves with the id (tools/checks/check_stamps.py). Linux's linux_banner[]
// is an array too; these are of one FIXED size (SAUNAOS_STAMP_ARRAY).
SAUNAOS_STAMP_ARRAY(k_banner, "SaunaOS kernel " SAUNAOS_VERSION " (" SAUNAOS_KERNEL_ID ")");
SAUNAOS_STAMP_ARRAY(k_full, SAUNAOS_VERSION " (kernel " SAUNAOS_KERNEL_ID ")");
SAUNAOS_STAMP_ARRAY(k_build_id, SAUNAOS_KERNEL_ID);

const char *kversion_banner(void) { return k_banner; }

const char *kversion_full(void) { return k_full; }

static int version_count(void) { return 1; } // scalar

static int version_fill(int index, void *out) {
    if (index != 0) return 0;
    struct query_version *v = out;
    k_memset(v, 0, sizeof *v);
    k_strlcpy(v->version,  SAUNAOS_VERSION,      sizeof v->version);
    k_strlcpy(v->build_id, k_build_id,           sizeof v->build_id);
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
