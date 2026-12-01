// Memory, as a queryable FACT.
//
// The provider lives HERE, in the subsystem that owns the numbers,
// rather than in the registry or beside the syscall -- the same rule
// that puts a display_driver in its card's file and a struct setting
// next to the thing it configures. Adding a fact is a struct in abi/, a
// provider, and a registration in whichever subsystem knows the answer;
// there is no central table to edit.
//
// SCALAR: exactly one record, so count() reports 1 and index 0 is the
// only valid index. See docs/reference/settings-and-queries.md's "The vocabulary"
// for what makes this a fact rather than a setting -- nothing here is
// stored, and every field is recomputed on each read.
#include "query.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include <stddef.h>
#include "initcall.h"
#include "shm.h"
#include "display.h"
#include "oom.h"
#include "imgcache.h"
#include "page_report.h"

static int meminfo_count(void) { return 1; }

static int meminfo_fill(int index, void *out) {
    if (index != 0) return 0; // scalar: nothing else exists to report
    struct query_meminfo *m = out;
    k_memset(m, 0, sizeof *m);
    m->frame_total      = host_managed_frames();   // less what a balloon lent out of it
    m->frame_free       = pmm_free_frames();
    m->frame_bytes      = pmm_frame_size();
    m->heap_total_bytes = heap_total_bytes();
    m->heap_used_bytes  = heap_used_bytes();
    m->phys_usable_bytes = pmm_firmware_bytes();
    m->frame_total_high = host_managed_high_frames();
    m->frame_free_high  = pmm_zone_free_frames(PMM_ZONE_ANY);
    m->frame_reserve_dma32 = pmm_dma32_reserve_frames();
    m->shm_bytes        = shm_total_bytes();
    m->graphics_bytes   = display_graphics_bytes();
    m->frame_reserve_user = pmm_user_reserve_frames();
    m->user_refusals    = pmm_user_refusals();
    m->oom_kills        = oom_kills();
    struct imgcache_stats ic;
    imgcache_get_stats(&ic);
    m->imgcache_frames    = ic.frames;
    m->imgcache_files     = ic.files;
    m->imgcache_fallbacks = ic.fallbacks;
    m->imgcache_unhooked  = ic.unhooked;
    m->host_report_on      = (uint64_t)page_report_active();
    m->host_held_bytes     = page_report_held_bytes();
    m->host_reported_bytes = page_report_reported_bytes();
    m->host_lent_bytes     = host_lent_frames() * pmm_frame_size();
    m->host_lent_in_total  = (uint64_t)host_lent_in_total();
    m->host_lent_oom_bytes = oom_reclaimed_frames() * pmm_frame_size();
    return 1;
}

// The named fields, for `config get mem.frame_free`. Offsets are derived
// by QUERY_FIELD() rather than written out -- a hand-written offset is a
// number somebody has to keep true when the struct changes.
//
// The names are the STRUCT's, deliberately: two names for one number is
// how a doc and a header drift, and there is no reason for the wire name
// to differ from the field a reader will grep for.
static const struct query_field meminfo_fields[] = {
    QUERY_FIELD_AS(struct query_meminfo, frame_total, "frame.total", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, frame_free, "frame.free", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, frame_bytes, "frame.bytes", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, heap_total_bytes, "heap.total", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, heap_used_bytes, "heap.used", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, phys_usable_bytes, "phys.usable", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, frame_total_high, "frame.high.total", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, frame_free_high, "frame.high.free", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, frame_reserve_dma32, "frame.reserve.dma32", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, shm_bytes, "shm", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, graphics_bytes, "graphics", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, frame_reserve_user, "frame.reserve.user", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, user_refusals, "frame.user_refusals", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, oom_kills, "oom.kills", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, imgcache_frames, "imgcache.frames", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, imgcache_files, "imgcache.files", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, imgcache_fallbacks, "imgcache.fallbacks", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, imgcache_unhooked, "imgcache.unhooked", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, host_report_on, "host.report_on", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, host_held_bytes, "host.held", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, host_reported_bytes, "host.reported", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, host_lent_bytes, "host.lent", QUERY_TYPE_BYTES),
    QUERY_FIELD_AS(struct query_meminfo, host_lent_in_total, "host.lent_in_total", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_meminfo, host_lent_oom_bytes, "host.lent_oom", QUERY_TYPE_BYTES),
};

static const struct query_provider meminfo_provider = {
    .cls = QUERY_MEMINFO,
    .name = "mem",
    .record_size = sizeof(struct query_meminfo),
    .flags = 0, // scalar
    .count = meminfo_count,
    .fill = meminfo_fill,
    .fields = meminfo_fields,
    .field_count = sizeof meminfo_fields / sizeof meminfo_fields[0],
};

void mem_query_init(void) {
    query_register(&meminfo_provider);
}
INITCALL(mem_query_init, INIT_QUERY);
