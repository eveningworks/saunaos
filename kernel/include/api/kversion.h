#ifndef KVERSION_H
#define KVERSION_H

// What kernel is running, from the kernel itself.
//
// The version macros exist in version.h and every program that includes
// them gets its OWN build's answer -- correct while kernel and userland
// ship as one image, wrong the moment a machine is updated a piece at a
// time. This is the kernel's own copy, reachable from ring 3 through
// QUERY_VERSION.
//
// **THE KERNEL NAMES ITSELF, NOT THE COMMIT**: its id is a hash of its own
// objects (build/gen/kernel_id.h, included by kversion.c alone), so a
// commit that changes no kernel code ships a byte-identical kernel.bin and
// an update of it needs no full restart. The OS's build is
// /etc/os-release.

// "SaunaOS kernel 0.7.0-dev (3f2a9c1d4e7b)" -- one line, for the boot log
// and a crash report. Linux calls this linux_banner.
const char *kversion_banner(void);

// "0.7.0-dev (kernel 3f2a9c1d4e7b)" -- for a panic's photograph and its
// stored record; tools/lib/panic_resolve.py matches the id against the
// kernel it resolves with. Arrays, never literals
// (tools/checks/check_stamps.py).
const char *kversion_full(void);

void kversion_query_init(void); // QUERY_VERSION

#endif // KVERSION_H
