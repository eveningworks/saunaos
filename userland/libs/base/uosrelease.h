// uosrelease.h -- which build of SaunaOS this machine runs: /etc/os-release, os-release(5)'s
// shape. The OS's version, commit and build date, and the kernel it shipped with. In /etc, not
// /usr/lib: the disk's /usr/lib is the SDK's sysroot; an update replaces it as an unedited /etc file.
//
// THE KERNEL DOES NOT KNOW THE COMMIT: its QUERY_VERSION id is a hash of its own objects
// (tools/build/gen_kernel_id.py), the same across commits that change no kernel code, so an update
// of an app is not a new kernel and needs no full restart. This file is what says which commit the
// machine runs; it is replaced by every update like any other file.
#ifndef UOSRELEASE_H
#define UOSRELEASE_H

#ifdef __cplusplus
extern "C" {
#endif

#define UOSRELEASE_PATH "/etc/os-release"

struct uos_release {
    char version[48];     // VERSION: "0.7.0-dev (2209b52b6)"
    char version_id[24];  // VERSION_ID: "0.7.0-dev"
    char build_id[24];    // BUILD_ID: "2209b52b6", "...-dirty"
    char build_date[24];  // SAUNAOS_BUILD_DATE: "2026-12-16 11:24"
    char kernel_id[24];   // SAUNAOS_KERNEL_ID: the kernel this build shipped, as QUERY_VERSION names it
    char source_url[160]; // SAUNAOS_SOURCE_URL: the repository at that commit
};

// 1 when the file was read and names a VERSION. 0 otherwise: then version and version_id are this
// library's SAUNAOS_VERSION and the rest is empty.
int uos_release_read(struct uos_release *r);

#ifdef __cplusplus
}
#endif

#endif // UOSRELEASE_H
