// meminfo -- memory, read as a FACT through SYS_QUERY.
//
// The first consumer of the query registry (docs/design/query-design.md's stage
// 0), and the proof that the mechanism works: this program and the
// kernel shell's own `meminfo` do not merely agree, they call the same
// provider through the same query_read() -- one reader, so they cannot
// drift.
//
// It asks for QUERY_MEMINFO directly rather than walking class 0 to find
// it. That is the purpose-built pattern: discovery exists for a generic
// tool that does not know what it is looking for, and this one does.
#include "rt/sys.h"
#include "base/cmd.h"
#include <stdio.h>
#include <string.h>
#include <locale.h>
#include "base/human.h"
#include "base/umemcomp.h"   // the In use, by kind rows

// --list walks the registry instead -- the generic path, and the reason
// class 0 exists. Worth having in the FIRST consumer rather than a later
// one: it is what proves the list half of the mechanism works, which a
// scalar-only caller would leave unexercised.
static int list_providers(void) {
    struct query_provider_info p;
    char line[96];
    sys_print("CLASS  NAME              RECORDS  SIZE  KIND\n");
    // `count` from the registry is a HINT, not a bound: a list's length
    // is itself a fact and can change between reads. The loop ends on
    // the record that is not there, which is the answer that cannot be
    // stale.
    for (unsigned i = 0; ; i++) {
        if (sys_query_record(QUERY_PROVIDERS, i, &p, sizeof p) <= 0) break;
        // NUMBERS ARE FORMATTED THEN PADDED AS STRINGS. kfmt's numeric
        // width ZERO-pads (%-6u of 0 is "000000"), which is right for a
        // timestamp and wrong for every column -- see CLAUDE.md.
        char cls[12], cnt[12], sz[12];
        snprintf(cls, sizeof cls, "%u", p.cls);
        snprintf(cnt, sizeof cnt, "%u", p.count);
        snprintf(sz, sizeof sz, "%u", p.record_size);
        snprintf(line, sizeof line, "%-6s %-17s %-8s %-5s %s\n",
                 cls, p.name, cnt, sz,
                 (p.flags & QUERY_F_LIST) ? "list" : "scalar");
        sys_print(line);
    }
    return 0;
}

// The firmware's own view of the machine, one record per region. This
// is what the kernel shell's `meminfo` builtin printed and this program
// could not: multiboot_print_meminfo() writes straight to the console,
// and there was no provider behind it until QUERY_MEMMAP.
//
// The type NUMBER comes across the ABI and the NAME is chosen here,
// deliberately -- naming is a formatter's business, and an enum in the
// ABI would be a second table to keep in step with multiboot's.
static const char *region_type(unsigned long long type) {
    switch (type) {
    case QUERY_MEMMAP_USABLE: return "usable";
    case 3:  return "ACPI reclaimable";
    case 4:  return "ACPI NVS";
    case 5:  return "bad";
    default: return "reserved";
    }
}

static int print_memmap(void) {
    struct query_memmap r;
    char line[160], base[24], len[16];
    unsigned long long usable = 0;
    int printed = 0;

    // The loop ends on the record that is NOT THERE rather than on a
    // count read beforehand: a list's length is itself a fact and can
    // change between reads. Same rule list_providers() above follows.
    for (unsigned i = 0; ; i++) {
        if (sys_query_record(QUERY_MEMMAP, i, &r, sizeof r) <= 0) break;
        if (!printed) {
            sys_print("Firmware memory map\n");
            printed = 1;
        }
        human_size(len, sizeof len, r.length);
        snprintf(base, sizeof base, "0x%llx", (unsigned long long)r.base);
        snprintf(line, sizeof line, "  %-18s %-9s %s\n",
                 base, len, region_type(r.type));
        sys_print(line);
        if (r.type == QUERY_MEMMAP_USABLE) usable += r.length;
    }
    // A map with no regions is a real answer, not an error -- it is what
    // a boot with no multiboot mmap tag reports. Say so rather than
    // printing a bare heading with nothing under it.
    if (!printed) {
        sys_print("Firmware memory map: none reported by the bootloader\n");
        return 0;
    }
    human_size(len, sizeof len, usable);
    snprintf(line, sizeof line, "  usable total: %s\n", len);
    sys_print(line);
    return 0;
}

// `--audit` -- every mapping in every live address space that points at
// a frame the allocator considers FREE. ZERO FINDINGS IS THE HEALTHY
// ANSWER, and it is what this prints for a working machine.
//
// The invariant, stated because a reader meeting this output needs it:
// a frame a live mapping points at must be one pmm has handed out. A
// mapping of a free frame costs nothing at all until pmm gives that
// frame to somebody else, which is why this class of bug goes unnoticed
// (it has twice here). See kernel/mm/mm_audit.c.
//
// It does NOT look for ordinary leaks -- a used frame nothing references
// -- and does not claim to. That needs every kernel-side owner to
// declare its frames and is a separate job.
static int print_audit(void) {
    struct query_mmaudit f;
    char line[160];
    int found = 0;

    for (unsigned i = 0; ; i++) {
        if (sys_query_record(QUERY_MMAUDIT, i, &f, sizeof f) <= 0) break;
        if (!found) {
            sys_print("DANGLING MAPPINGS -- a live mapping points at a FREE frame:\n");
            found = 1;
        }
        snprintf(line, sizeof line, "  pid %llu  va 0x%llx -> frame 0x%llx\n",
                 (unsigned long long)f.pid, (unsigned long long)f.vaddr,
                 (unsigned long long)f.frame);
        sys_print(line);
    }

    if (!found) {
        sys_print("audit: no dangling mappings -- every mapped frame is one\n"
                  "       the allocator considers handed out.\n");
        return 0;
    }
    // Non-zero exit, because this is the one thing here a script would
    // want to branch on.
    sys_print("audit: the allocator may hand these frames to somebody else\n"
              "       while their owner is still using them.\n");
    return 1;
}

// --images: the system image cache file by file (QUERY_IMGCACHE) -- what
// one copy of each program and library costs, shared by every process.
static int print_images(void) {
    sys_print("  size      not shared  file\n");
    struct query_imgcache r;
    QUERY_FOREACH(QUERY_IMGCACHE, r, i) {
        char sz[16], ns[24], line[300];
        human_size(sz, sizeof sz, r.frames * 4096);
        snprintf(ns, sizeof ns, "%llu", (unsigned long long)r.fallbacks);
        snprintf(line, sizeof line, "  %-9s %-11s %s\n", sz, ns,
                 r.path[0] ? r.path : "(path too long to report)");
        sys_print(line);
    }
    return 0;
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    if (argc > 1 && strcmp(argv[1], "--list") == 0) return list_providers();
    if (argc > 1 && strcmp(argv[1], "--audit") == 0) return print_audit();
    if (argc > 1 && strcmp(argv[1], "--map") == 0) return print_memmap();
    if (argc > 1 && strcmp(argv[1], "--images") == 0) return print_images();
    if (argc > 1) {
        cmd_usage("meminfo [--map | --audit | --list | --images]");
        return 1;
    }

    // The MAP first, then the allocator -- the order the kernel shell's
    // builtin used, and the order that reads as a narrowing: what the
    // firmware says the machine has, then what pmm is doing with it.
    print_memmap();
    sys_print("\n");

    struct query_meminfo m;
    int n = sys_query_record(QUERY_MEMINFO, 0, &m, sizeof m);
    if (n <= 0) {
        cmd_fail("meminfo", 0);
        return 1;
    }
    // `returned` is checked rather than assumed: the ABI promises
    // min(len, record), so a kernel whose struct is SHORTER than this
    // build expects would otherwise leave the tail reading as zeroes.
    // This is the version tolerance actually being used, not just
    // documented.
    if ((unsigned)n < sizeof m) {
        sys_print("meminfo: this kernel reports fewer fields than expected\n");
        return 1;
    }

    unsigned long long used = m.frame_total - m.frame_free;
    char t[16], f[16], u[16], line[128];
    human_size(t, sizeof t, m.frame_total * m.frame_bytes);
    human_size(f, sizeof f, m.frame_free * m.frame_bytes);
    human_size(u, sizeof u, used * m.frame_bytes);

    snprintf(line, sizeof line, "Physical frames (%llu bytes each)\n",
             (unsigned long long)m.frame_bytes);
    sys_print(line);
    // Same zero-padding rule as above: format, then pad as a string.
    char n1[24], n2[24], n3[24];
    snprintf(n1, sizeof n1, "%llu", (unsigned long long)m.frame_total);
    snprintf(n2, sizeof n2, "%llu", used);
    snprintf(n3, sizeof n3, "%llu", (unsigned long long)m.frame_free);
    snprintf(line, sizeof line, "  total: %-10s %s\n", n1, t);
    sys_print(line);
    snprintf(line, sizeof line, "  used:  %-10s %s\n", n2, u);
    sys_print(line);
    snprintf(line, sizeof line, "  free:  %-10s %s\n", n3, f);
    sys_print(line);
    if (m.frame_total_high) {
        human_size(t, sizeof t, m.frame_total_high * m.frame_bytes);
        human_size(f, sizeof f, m.frame_free_high * m.frame_bytes);
        snprintf(n1, sizeof n1, "%llu", (unsigned long long)m.frame_total_high);
        snprintf(line, sizeof line, "  above 4 GiB: %-4s %s (%s free)\n", n1, t, f);
        sys_print(line);
    }
    if (m.frame_reserve_dma32) {
        // The floor an ANY allocation will not drive DMA32 below, so a
        // 32-bit DMA engine still finds a frame. Printed with what is
        // actually left below 4 GiB, since the pair is the answer to
        // "is a driver about to be refused?".
        uint64_t low_free = m.frame_free - m.frame_free_high;
        human_size(t, sizeof t, m.frame_reserve_dma32 * m.frame_bytes);
        human_size(f, sizeof f, low_free * m.frame_bytes);
        snprintf(line, sizeof line, "  DMA32 reserve: %s (%s free below 4 GiB)\n", t, f);
        sys_print(line);
    }
    if (m.frame_reserve_user) {
        // Kept for the kernel once user pages have taken the rest; the
        // OOM killer runs when a fault reaches it (kernel/oom.h).
        human_size(t, sizeof t, m.frame_reserve_user * m.frame_bytes);
        snprintf(line, sizeof line, "  user reserve: %s (reached %llu times)\n"
                 "  out-of-memory kills: %llu\n", t,
                 (unsigned long long)m.user_refusals, (unsigned long long)m.oom_kills);
        sys_print(line);
    }

    human_size(t, sizeof t, m.heap_total_bytes);
    human_size(u, sizeof u, m.heap_used_bytes);
    snprintf(line, sizeof line, "Kernel heap\n  used:  %s of %s\n", u, t);
    sys_print(line);

    // Part of the kernel's share below, and the one part it gives back.
    struct query_diskcache dc;
    if (sys_query_record(QUERY_DISKCACHE, 0, &dc, sizeof dc) >= (int)sizeof dc) {
        if (!dc.on) {
            sys_print("Disk cache\n  off (nodiskcache)\n");
        } else {
            human_size(u, sizeof u, dc.pages * 4096);
            human_size(t, sizeof t, dc.cap_pages * 4096);
            uint64_t asks = dc.hits + dc.misses;
            unsigned pct = asks ? (unsigned)(dc.hits * 100 / asks) : 0;
            snprintf(line, sizeof line, "Disk cache\n  holds: %s of %s\n  reads: %llu, %u%% from memory\n",
                     u, t, (unsigned long long)asks, pct);
            sys_print(line);
        }
    }

    // Also the kernel's share: one frame per page of /bin, /lib and
    // /tests that something mapped, however many processes map it.
    human_size(u, sizeof u, m.imgcache_frames * m.frame_bytes);
    snprintf(line, sizeof line, "Image cache\n  holds: %s in %llu pages of %llu files\n"
             "  not shared: %llu pages\n", u, (unsigned long long)m.imgcache_frames,
             (unsigned long long)m.imgcache_files, (unsigned long long)m.imgcache_fallbacks);
    sys_print(line);
    if (m.imgcache_unhooked) {
        human_size(u, sizeof u, m.imgcache_unhooked * m.frame_bytes);
        snprintf(line, sizeof line, "  replaced files: %s, held until restart\n", u);
        sys_print(line);
    }

    // Free memory a hypervisor's balloon took back (free page reporting):
    // a part of `free` above, which costs the host nothing until used.
    // And memory LENT to it because it asked for a size (its balloon's
    // inflate): out of `total` above, or -- when pressure can take it back
    // -- counted there as used.
    if (m.host_report_on || m.host_reported_bytes || m.host_lent_bytes) {
        char now[16], ever[16];
        human_size(now, sizeof now, m.host_held_bytes);
        human_size(ever, sizeof ever, m.host_reported_bytes);
        snprintf(line, sizeof line, "Returned to the host\n  now:        %s%s\n  since boot: %s\n",
                 now, m.host_report_on ? "" : " (reporting stopped)", ever);
        sys_print(line);
        if (m.host_lent_bytes || m.host_lent_oom_bytes) {
            human_size(now, sizeof now, m.host_lent_bytes);
            snprintf(line, sizeof line, "  lent:       %s, %s\n", now,
                     m.host_lent_in_total ? "counted as used (comes back under pressure)"
                                          : "out of the total");
            sys_print(line);
        }
        if (m.host_lent_oom_bytes) {
            human_size(ever, sizeof ever, m.host_lent_oom_bytes);
            snprintf(line, sizeof line, "  taken back under pressure: %s\n", ever);
            sys_print(line);
        }
    }

    // The four rows Task Manager draws, summing to `used` above.
    struct umem_comp c;
    if (umem_comp_read(&c)) {
        static const char *const label[5] = { "apps:", "shared:", "graphics:", "kernel:", "lent:" };
        const uint64_t val[5] = { c.apps, c.shared, c.graphics, c.kernel, c.lent };
        sys_print("In use, by kind\n");
        for (int i = 0; i < (c.lent ? 5 : 4); i++) {
            human_size(u, sizeof u, val[i]);
            snprintf(line, sizeof line, "  %-10s %s\n", label[i], u);
            sys_print(line);
        }
    }
    return 0;
}
