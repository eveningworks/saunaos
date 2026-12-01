// The machine's change counters, read from the clock page with no syscall
// (abi/clock_abi.h): "did anything change since I last looked?" for a loop
// that wakes anyway -- a compositor frame, a server's scan, a service's
// poll. Compare for equality only. 0 means the kernel publishes none, and
// the caller asks the slow way every time.
#ifndef BASE_UCHANGE_H
#define BASE_UCHANGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Moves on every change to the shm namespace: a named object created,
// unlinked (a dead creator's names included), granted or freed.
uint32_t uchange_shm(void);

// The settings registry's generation, as every SYS_SETTING reply carries.
uint32_t uchange_settings(void);

// Has this process's WAKEWORD bumped on every settings change, or stops
// it (SETTING_OP_WATCH). 0, or -1 with no wakeword registered.
int uchange_settings_watch(int on);

#ifdef __cplusplus
}
#endif

#endif
