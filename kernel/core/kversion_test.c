// The kernel's own identity, as a queryable fact.
//
// WHAT THIS IS FOR, and it is not "does snprintf work": the strings are
// compiled in, so the only ways they can be wrong are a provider that
// answers the wrong class, a record that does not match what ring 3
// copies out, or a field that silently truncates. The id itself cannot
// be compared against kernel_id.h here: this object is one of the inputs
// that id is a hash of (tools/build/gen_kernel_id.py).
#include "ktest.h"
#include "query.h"
#include "kversion.h"
#include "string.h"
#include "version.h"

static int is_kernel_id(const char *s) {
    if (k_strlen(s) != 12) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return 0;
    return 1;
}

KTEST("kversion", "the provider answers with this kernel's identity") {
    struct query_version v;
    k_memset(&v, 0, sizeof v);
    KTEST_ASSERT_EQ(query_read(QUERY_VERSION, 0, &v, sizeof v),
                    (int)sizeof v);

    KTEST_ASSERT(k_strcmp(v.version, SAUNAOS_VERSION) == 0);
    // Twelve hex digits whole: a truncated id would be a prefix, which
    // compares unequal to os-release's and raises a mismatch that is not there.
    KTEST_ASSERT(is_kernel_id(v.build_id));
    // No build time: a time would change kernel.bin with every build.
    KTEST_ASSERT_EQ((int)k_strlen(v.stamp), 0);
}

KTEST("kversion", "the banner and the panic line name the version and the id") {
    struct query_version v;
    k_memset(&v, 0, sizeof v);
    query_read(QUERY_VERSION, 0, &v, sizeof v);
    const char *b = kversion_banner();
    KTEST_ASSERT(b && k_strstr(b, "SaunaOS kernel ") == b);
    KTEST_ASSERT(k_strstr(b, SAUNAOS_VERSION) != 0);
    KTEST_ASSERT(k_strstr(b, v.build_id) != 0);
    const char *f = kversion_full();
    KTEST_ASSERT(f && k_strstr(f, SAUNAOS_VERSION) == f);
    KTEST_ASSERT(k_strstr(f, v.build_id) != 0);
}
