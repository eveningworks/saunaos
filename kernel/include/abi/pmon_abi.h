#ifndef ABI_PMON_ABI_H
#define ABI_PMON_ABI_H

// C++ spells C11's _Static_assert `static_assert`; this header is in the SDK.
#if defined(__cplusplus) && !defined(_Static_assert)
#if __cplusplus >= 201103L
#define _Static_assert static_assert
#else
#define _Static_assert(expr, msg)
#endif
#endif

// THE MONITOR RING: what every process asks the system -- its file,
// process, settings, network and IPC calls, with the path, the result and
// how long each took -- for ONE monitor at a time (Process Monitor,
// `/bin/pmon`). docs/design/procmon-design.md. Not the strace ring
// (abi/trace_abi.h: one tracer's children, stalls when full) and not the
// kernel event ring (abi/ktrace_abi.h: switches and interrupts, read
// afterwards).
//
// The ring is an shm object the MONITOR created: page 0 holds the header,
// pages 1.. the records. Positions are free-running BYTE counts into the
// record area. **A RECORD NEVER STRADDLES A PAGE**: the kernel writes each
// through one frame, so one that would cross a page boundary is preceded
// by a PMON_REC_PAD record to the page's end. Every record is a multiple
// of 8 bytes long, so a pad always has room for its 8-byte head.
//
// **A FULL RING DROPS THE EVENT AND COUNTS IT** (`dropped`), as Procmon's
// driver and fanotify's queue do -- a process is never held for the
// monitor. The monitor's own calls are never recorded.
#include <stdint.h>

#define PMON_RING_MAGIC 0x314E4F4Du   // "MON1", written by the monitor

struct pmon_ring_hdr {
    uint32_t magic;            // PMON_RING_MAGIC
    uint32_t version;          // the KERNEL's: PMON_VERSION once started
    volatile uint64_t head;    // bytes written -- the KERNEL's
    volatile uint64_t tail;    // bytes consumed -- the MONITOR's
    volatile uint64_t events;  // events written since the start
    volatile uint64_t dropped; // events lost to a full ring
    uint64_t size;             // the record area's bytes (the KERNEL's): pages 1.. of the object
    uint64_t start_ns;         // clocksource time of the start
    uint32_t reserved[18];
};
_Static_assert(sizeof(struct pmon_ring_hdr) == 128, "struct pmon_ring_hdr is ABI: 128 bytes");

#define PMON_VERSION 1u

// A record's `type`
#define PMON_REC_PAD   1   // skip `len` bytes: the rest of this page
#define PMON_REC_EVENT 2

// CLASSES -- what a monitor arms (1 << class) and the chips it shows.
#define PMON_CLASS_FILE     1
#define PMON_CLASS_PROCESS  2
#define PMON_CLASS_SETTINGS 3
#define PMON_CLASS_NETWORK  4
#define PMON_CLASS_IPC      5
#define PMON_CLASS_COUNT    6   // one past the last
#define PMON_CLASS_ALL      0x3Eu

// `op`: a syscall number (abi/syscall_abi.h), or one of these for an
// event no syscall returns from. Decoded in ring 3, from the same rows
// strace decodes.
#define PMON_OP_EXIT  0x8001   // a process ended: d[0] its status
#define PMON_OP_IMAGE 0x8002   // an executable file mapping: s0 the file, d[0] where, d[1] bytes

// `flags`
#define PMON_F_CUT0    0x1   // s0 was longer than the record could carry
#define PMON_F_CUT1    0x2
#define PMON_F_PARKED  0x4   // the call slept before it returned

// One event. `s0_len` bytes of the first string and `s1_len` of the second
// follow the struct (no terminators), then zeros to a multiple of 8.
//
// What d[] and the strings carry, by class (the decoder's table, in
// userland/libs/base/upmon.h, is the full list):
//   File     s0 the path (a descriptor's: its file's), s1 a rename's
//            target; d[0] bytes moved, d[1] the offset or flags
//   Process  s0 the program or image; d[0] the new pid, the status
//   Settings s0 the setting's name; d[0] its op (SETTING_*), d[1] index
//   Network  d[0] the descriptor, d[1] bytes, d[2] an IPv4 address
//            and port (addr << 16 | port) when the call names one
//   IPC      s0 the object's name; d[0] bytes
struct pmon_rec {
    uint16_t len;      // bytes, this head included; a multiple of 8
    uint8_t  type;     // PMON_REC_*
    uint8_t  cls;      // PMON_CLASS_*; 0 on a pad
    uint16_t op;       // syscall number or PMON_OP_*
    uint16_t flags;    // PMON_F_*
    uint64_t seq;      // events written before this one
    uint64_t time_ns;  // when the call began (clocksource)
    uint64_t dur_ns;   // how long until it returned; 0 for an event
    int32_t  tgid, tid;
    int64_t  result;   // what the call returned: a count, or -errno
    uint64_t d[3];
    uint16_t s0_len, s1_len;
    uint32_t pad;
};
_Static_assert(sizeof(struct pmon_rec) == 80, "struct pmon_rec is ABI: 80 bytes");

// The longest string a record carries: two fit in one page beside the head.
#define PMON_STR_MAX 1984

// ---- SYS_PMON (abi/syscall_abi.h) ------------------------------------

#define PMON_START 1   // name a ring the caller created and start; -EBUSY: another monitor has it
#define PMON_STOP  2   // the caller's monitor stops; the ring is let go
#define PMON_CLASSES 3 // change the armed classes without restarting

struct pmon_msg {
    uint32_t op;       // PMON_START / _STOP / _CLASSES
    uint32_t classes;  // (1 << PMON_CLASS_*) armed
    const char *ring;  // PMON_START: the shm object's name
};

#endif
