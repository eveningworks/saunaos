#ifndef ABI_QUERY_ABI_H
#define ABI_QUERY_ABI_H

// C++ spells C11's _Static_assert `static_assert` (from C++11; before it
// there is none, and the C build has checked these already). This
// header is in the SDK, so C++ reads it.
#if defined(__cplusplus) && !defined(_Static_assert)
#if __cplusplus >= 201103L
#define _Static_assert static_assert
#else
#define _Static_assert(expr, msg)
#endif
#endif

#include <stdint.h>
#include "ktrace_abi.h"   // struct ktrace_rec: QUERY_KTRACE's payload

// SYS_QUERY: reading FACTS -- live kernel state that is computed on
// every read and never persisted. See docs/reference/settings-and-queries.md's
// "The vocabulary" for how a fact differs from a setting and a tunable;
// docs/design/query-design.md for why this is a syscall and not a /proc.
//
// ONE SYSCALL, AN INFORMATION CLASS, A TYPED STRUCT. The shape is
// Windows' NtQuerySystemInformation rather than Linux's filesystem,
// because a /proc here would need a mount table vfs.c does not have, it
// would put diagnostics ON TOP of storage (so a machine that failed to
// mount loses them), and it would make the ABI text nobody can sort.
//
// A class is either SCALAR (exactly one record -- memory totals) or a
// LIST (many, walked by index -- the providers below, processes later).
// `count` says which, and a scalar simply reports 1.

#define QUERY_NAME_MAX 16 // a provider's short name, e.g. "mem"

// "<provider>.<field>" plus its NUL -- the qualified name `config` takes,
// deliberately the same (namespace, name) shape a setting has, so
// `mem.frame_free` and `system.font.size` read alike even though only one
// of them can be written.
#define QUERY_FIELD_PATH_MAX 48

// A message rather than registers, because a syscall here gets three
// (RDI/RSI/RDX) and this needs an op, a class, an index, a buffer and a
// capacity. Same precedent as struct setting_msg and struct
// win_request_msg -- and it leaves room to grow without spending another
// syscall number per operation.
enum {
    // In: cls, index, buf, len. Out: the record, and `returned` bytes.
    QUERY_OP_RECORD      = 0,
    // In: cls. Out: `returned` = how many named fields this class has.
    QUERY_OP_FIELD_COUNT = 1,
    // In: cls, index. Out: `name` and `type` for that field.
    QUERY_OP_FIELD_INFO  = 2,
    // In: `name`, qualified ("mem.frame.free"). Out: `value` and `type`.
    QUERY_OP_FIELD_GET   = 3,
};

// FIELD NAMES AND VALUES CROSS THIS BOUNDARY; FIELD OFFSETS DO NOT.
// A record's layout stays kernel-side, so it can still grow append-only
// without any client caring, and a bad offset cannot arrive from ring 3.
// What ring 3 gets is "a fact called mem.frame_free exists, it is a
// count, and it is 12345" -- which is all `config get` needs, and all a
// generated UI needs.
struct query_msg {
    uint32_t op;       // in:  QUERY_OP_*
    uint32_t cls;      // in:  QUERY_* below
    uint32_t index;    // in:  which record, or which field; 0 for a scalar
    uint32_t len;      // in:  capacity of `buf` in bytes (QUERY_OP_RECORD)
    uint32_t returned; // out: bytes written, or the field count
    uint32_t type;     // out: QUERY_TYPE_* (the field ops)
    uint64_t buf;      // in:  user address of the output record
    uint64_t value;    // out: the field's value (QUERY_OP_FIELD_GET)
    char     name[QUERY_FIELD_PATH_MAX]; // in for FIELD_GET, out for FIELD_INFO
};

// A field's type, which is what a formatter needs and a raw u64 cannot
// say. Deliberately few: this describes how to PRINT a number, not a
// type system.
#define QUERY_TYPE_U64   0 // a plain count
#define QUERY_TYPE_BYTES 1 // a byte count -- a formatter may humanise it

// VERSION TOLERANCE IS THE CALLER'S `len`, and it is why this is not
// just a pointer. The kernel writes min(len, sizeof(record)) and reports
// how much in `returned`, so a struct that GAINS a field does not break
// a binary built against the old one -- it simply does not see the new
// field. NtQuerySystemInformation's returned-length argument exists for
// exactly this. A caller that needs to know whether a field is present
// compares `returned` against the offset of that field.
//
// The rule that makes it work: a record's existing fields never move and
// never change meaning. Growth is append-only.

// ---- the classes ----------------------------------------------------

// THE REGISTRY DESCRIBING ITSELF. One record per registered provider, so
// "what facts exist?" is answered by the same syscall rather than by a
// second mechanism -- and so the LIST path has a real caller from the
// first commit instead of being an unvalidated half (this project's
// standing rule about a seam with one implementation).
//
// Class 0 deliberately: it is the one class a caller can ask for without
// having been told anything first.
#define QUERY_PROVIDERS 0

// Memory: the frame allocator and the kernel heap. SCALAR.
#define QUERY_MEMINFO   1

// The mounted filesystem: which backend, whether it persists, and how
// full it is. SCALAR.
#define QUERY_FSINFO    2

// The firmware memory map, one record per region. LIST.
#define QUERY_MEMMAP    3

// One record per DANGLING mapping found by walking every live address
// space against the frame allocator -- so ZERO RECORDS MEANS HEALTHY.
// LIST.
#define QUERY_MMAUDIT   4

// Where the random bytes SYS_GETRANDOM returns are coming from. SCALAR.
#define QUERY_RANDOM    5

// Each whole disk's partition table -- which kind, how many entries.
// LIST, one per disk, the boot disk first. The entries are QUERY_PARTITION.
#define QUERY_PARTTABLE 6

// One record per partition, every disk's. LIST.
#define QUERY_PARTITION 7

// The kernel heap: what kmalloc has, what it has handed out, and what
// its debug mode has caught. SCALAR.
#define QUERY_HEAP      8

// READING THIS PERFORMS A SCAN. Every poisoned free block is verified
// right now and the damage count comes back -- which is a FACT by this
// project's definition (computed fresh on every read, no stored form),
// not an action needing a write. QUERY_MMAUDIT already works this way.
// SCALAR.
#define QUERY_HEAPCHECK 9

// The ATA disk: which transfer path is in use, and what the hardware
// offers. SCALAR.
#define QUERY_ATA       10

// One record per live kernel stack. LIST.
#define QUERY_KSTACK    11

// One record per syscall that has been measured, when kernel.kstack_track
// is on. LIST -- and legitimately EMPTY when tracking is off, which is a
// different answer from "every syscall used 0 bytes".
#define QUERY_KSTACK_SYSCALL 12

// The terminals: who owns each, what is in front of it, and who is
// holding the keyboard away from it. LIST -- one record per live
// terminal, tty0 being the physical console.
//
// **IT WAS SCALAR FOR ONE COMMIT**, with a note saying it would become
// a list when there was more than one terminal. There is: a pty per
// Terminal window (docs/design/tty-design.md). This is the growth the registry
// is shaped for, and the reason nothing here was ever addressed as "the
// console" by name.
#define QUERY_TTY       13

// The last few hundred KEY EVENTS, as the driver saw them: the PS/2 wire
// byte, the evdev keycode, what entered the byte stream, and which
// modifiers were held. LIST, oldest retained record first.
//
// **A RING THE KERNEL KEEPS WHETHER OR NOT ANYTHING IS READING**, which
// is the whole point and the reason it is not an arm-and-drain
// interface: the question this answers is "what did the key I just
// pressed actually do", asked AFTER it did the wrong thing. An
// on-demand tap can only ever watch keys pressed from now on, so every
// use of it starts by reproducing the bug. dmesg makes the same trade.
#define QUERY_KBDTAP    14


// ONE GLYPH OF THE FONT THE MACHINE IS DRAWING WITH: its metrics, where
// its ink actually sits, and a 1-bit map of that ink. LIST -- one record
// per atlas slot, so `index` IS the slot and the set is the same 101
// glyphs everything else here uses (font_ttf.h).
//
// **WHAT IT IS FOR.** A glyph that rasterised to nothing is
// pixel-identical to a space, to a missing character and to a font that
// failed to load, and that has already cost one hunt here -- a client
// read a session-font cell as entirely blank while the kernel had
// logged 101/101 glyphs built (docs/roadmap/bugs.md). "Is this glyph empty
// right now" had no answer anywhere. It does now, and `max_coverage`
// answers the harder half: a glyph can have ink and still be too faint
// to read, which no yes/no flag can distinguish.
//
// **THIS IS RING 0's VIEW, WHICH IS NOT NECESSARILY A CLIENT'S.** A GUI
// client draws from its own read-only mapping of the atlas
// (WIN_REQ_FONT), so the interesting failure is the two DISAGREEING.
// `hash` is what makes that answerable without shipping the bitmap
// across: same coverage bytes, same hash. /bin/font computes the same
// hash over the mapping it was handed and says whether they match.
#define QUERY_FONTGLYPH 15

// The ink map is 1 BIT PER PIXEL, and the coverage bytes are 8. That is
// not a shortcut, it is the split of the two questions: WHERE the ink
// is belongs to ring 0, which is where a glyph either got rasterised or
// did not, and HOW DARK it is belongs to whoever draws it. A record is
// capped at QUERY_RECORD_MAX (256 bytes, api/query.h) and coverage
// bytes for one cell blow that at any size worth looking at -- the
// header's own advice is that a class needing more is a list of smaller
// records, and a list of ROWS would need a second selector this message
// has nowhere to put.
#define QUERY_FONTGLYPH_INK_MAX 200 // bytes of ink map carried per record
#define QUERY_FONTGLYPH_MAP_W_MAX 64 // columns; wider cells are CLIPPED

#define QUERY_FONTGLYPH_FACE      (1u << 0) // a face from /usr/share/fonts,
                                             // not the baked fallback
#define QUERY_FONTGLYPH_SYNTHETIC (1u << 1) // its bold was SMEARED, not loaded
#define QUERY_FONTGLYPH_CLIPPED_W (1u << 2) // the ink map lost columns
#define QUERY_FONTGLYPH_CLIPPED_H (1u << 3) // ...and/or rows

struct query_fontglyph {
    uint32_t slot;        // atlas slot, == `index`
    uint32_t codepoint;   // what this slot draws; 32..126 plus six Latin-1
    uint32_t flags;       // QUERY_FONTGLYPH_*
    // FNV-1a over the cell's COVERAGE bytes, cell_w * cell_h of them.
    // Over the whole cell rather than the ink box, so two glyphs that
    // agree on where the ink is and disagree on its shape still differ.
    uint32_t hash;

    // The line box. `cell_h` is the stride between glyph bitmaps and
    // `line_h` is how far apart two lines sit -- DIFFERENT NUMBERS, and
    // a glyph legitimately paints below its line (api/font_face.h).
    uint16_t cell_w, cell_h;
    uint16_t line_h, baseline;
    uint16_t advance;     // THIS glyph's advance; == cell_w on a monospace set
    uint16_t px;          // em size the set was rasterised at
    uint16_t count;       // glyphs in the set

    // The ink's bounding box within the cell, x1/y1 EXCLUSIVE. All zero
    // when there is no ink, which `max_coverage == 0` is the reliable
    // test for -- an empty box and a one-pixel box at the origin are
    // otherwise the same four numbers.
    uint16_t ink_x0, ink_y0, ink_x1, ink_y1;

    // The darkest byte anywhere in the cell. 0 means the glyph is
    // ENTIRELY BLANK. A low value means it rasterised, and faintly --
    // which looks like a font bug on screen and like a healthy glyph to
    // any has-ink test.
    uint8_t  max_coverage;
    uint8_t  weight;      // enum font_weight
    uint16_t map_w, map_h; // what the ink map below actually carries

    // 1 bit per pixel, row-major, rows padded to whole bytes:
    // bit (x & 7) of ink[y * ((map_w + 7) / 8) + (x >> 3)], MSB first.
    // Set means coverage was non-zero, not "coverage was high".
    uint8_t  ink[QUERY_FONTGLYPH_INK_MAX];
};

_Static_assert(sizeof(struct query_fontglyph) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");


// THE KERNEL LOG, in byte slices. LIST -- record `index` is the slice
// starting at `index * QUERY_KLOG_DATA`, counted from the OLDEST BYTE
// STILL RETAINED at the moment of the call.
//
// **THIS IS WHAT `dmesg` READS, and it is a fact rather than a file.**
// Linux hands the log over as a character device (/dev/kmsg, one
// record per read(), each carrying a sequence number so a reader can
// see that records aged out); FreeBSD exposes the whole ring through
// the kern.msgbuf SYSCTL instead. The second shape is the one that
// ports: there is no mount table here and SYS_QUERY is deliberately not
// /proc (docs/design/query-design.md), so a device node would need
// infrastructure that does not exist to buy nothing this does not
// already give.
//
// **BYTES, NOT LINES, and that is a real choice.** A record per line
// would be tidier to describe and would cost a scan of the ring per
// record -- O(n) each, O(n^2) to walk -- because klog.c stores bytes
// and a line has no index. A long line would still have to be split, so
// the tidiness would not even be complete. A reader writing the bytes
// to stdout does not care where the boundaries fall.
//
// `first` IS THE POINT OF THE RECORD. It is the absolute offset, since
// boot, that this slice's first byte came from -- so a reader walking
// several records can tell that the ring moved underneath it (the
// kernel kept logging while it read) rather than silently splicing two
// eras of the log together. Compare consecutive records: `first` must
// advance by exactly the previous record's `len`.
#define QUERY_KLOG      16

// The AHCI host bus adapter: its version, what it offers, and which
// port carries the drive. SCALAR. The ports themselves are
// QUERY_AHCI_PORT -- the same split as QUERY_PARTTABLE/QUERY_PARTITION,
// and for the same reason: one thing with one set of numbers, and rows.
#define QUERY_AHCI      18

// One record per IMPLEMENTED port. LIST -- so a machine with no AHCI
// controller has zero records, which is a successful answer.
#define QUERY_AHCI_PORT 19

// The USB devices an xHCI controller enumerated. A LIST -- one record
// per device -- read by /bin/lsusb. There is deliberately no scalar
// "controller" class beside it: `lsdev` already names the controller,
// and a second class carrying one line would be a second thing to keep
// true. A machine with no controller simply has zero records.
#define QUERY_USB       17

// Bytes of log per record. Sized so the whole record fits
// QUERY_RECORD_MAX (256, api/query.h) with the header on top.
// One record per registered block device -- disks and partitions.
// LIST. See block.h's device table and `/bin/lsblk`.
#define QUERY_BLKDEV 20

// One record per MAPPING of every live process: the image, the heap,
// the stack, and each SYS_MMAP region. LIST. `bytes` is the
// RESERVATION -- pages arrive on touch, so residency is a different
// (and unasked) question. /bin/pmap filters by pid client-side; the
// kernel enumerates everything because a list provider's index has
// nowhere to carry a second selector (QUERY_FONTGLYPH's reasoning).
#define QUERY_PROCMAP 21

// WHAT THE ACPI TABLES SAID, decoded. SCALAR. Read by /bin/acpi, and
// the reason it is a fact rather than a setting: nothing here is
// stored, it is what the firmware handed this boot.
//
// The fields worth knowing about are the ones a failed shutdown needs:
// `pm1a_cnt` (the port the S5 write goes to), `slp_typ_a` (the value
// the DSDT's `_S5_` object named), and `flags` -- ACPI_F_S5 and
// ACPI_F_S5_UACPI (uACPI's S5 after `_PTS`) both absent
// means the machine cannot be powered off through ACPI at all and the
// legacy path is what will run.
#define QUERY_ACPI 23

// One record per ACPI table this boot found and checksummed. LIST -- a
// machine with no ACPI has zero records, which is a successful answer.
// The split from QUERY_ACPI is the same one QUERY_PARTTABLE/
// QUERY_PARTITION already makes: one thing with one set of numbers,
// and rows.
#define QUERY_ACPI_TABLE 24

// One record per logical processor the MADT lists. LIST. Each says whether
// the kernel started it (QUERY_CPU_ONLINE) and whether it runs processes
// (QUERY_CPU_SCHEDULING).
#define QUERY_CPUS 25

// The network devices: one record per registered NIC, with its
// addresses and counters. LIST. What `/bin/netctl` reads.
#define QUERY_NETDEV 22

// THE RAW CONFIGURATION DESCRIPTOR of each enumerated USB device, in
// slices. LIST -- one record per QUERY_USBDESC_DATA bytes of one
// device, tagged with the slot it came from and the offset within it.
//
// A LIST OF SLICES rather than one record because a configuration runs
// to hundreds of bytes and QUERY_RECORD_MAX is 256 (api/query.h, which
// says a class needing more is a list of smaller records). Same shape
// as QUERY_KLOG, and for the same reason.
//
// WHY THE RAW BYTES AND NOT A DECODED RECORD. This is what a device
// that no driver here binds has to say for itself -- the class-specific
// descriptors a class driver refused to walk are exactly the ones a
// decoded record would have had to know about in advance. The bytes
// also paste straight into a KTEST fixture, which is the only way a
// device nobody has is ever tested against.
#define QUERY_USBDESC 26

// THE RAW BYTES OF EACH ACPI TABLE, in slices. LIST, the same shape as
// QUERY_USBDESC and for the same reason: a parser for firmware data has
// to be tested against real firmware data, and a hand-written fixture
// only ever agrees with the parser written beside it.
//
// ITS OWN ENUMERATION, not QUERY_ACPI_TABLE's. The DSDT is not in the
// XSDT -- it is reached through the FADT -- so a machine's `acpi` output
// lists 22 tables and none of them is the one with the AML in it. This
// class appends it, and every record carries its table's SIGNATURE so a
// reader never has to correlate two indexes.
#define QUERY_ACPIDUMP 27

// What kernel is actually running: its version, the commit it was built
// from, and when it was compiled. SCALAR.
//
// IT EXISTS BECAUSE A PROGRAM CANNOT KNOW THIS. `about` used to print
// SAUNAOS_VERSION_FULL from its own build, which is right only while the
// kernel and userland come from one image -- and wrong the moment a
// machine is updated over the network a piece at a time. That is not
// hypothetical: the bare-metal laptop reported 214d29e while running
// 083cf8e, and nothing on it could say otherwise, because the kernel
// prints its version in ONE place and that place is a panic.
#define QUERY_VERSION 28

// Which drivers this build has, and what each one is driving. LIST.
//
// The per-class registries answer "what devices are present", which is
// a different question: a driver compiled in and bound to nothing
// appears in none of them, and which driver claimed a given USB device
// was recorded only in the boot log. See api/driver.h.
#define QUERY_DRIVER 29

// How the machine's time was spent, so a caller can compute a SYSTEM
// CPU percentage rather than summing per-process ones. Summing misses a
// process that started and exited between two samples, and it has no
// denominator of its own.
#define QUERY_CPULOAD 30

// The screen: the mode being shown and, when the monitor answered an
// EDID, what it said about itself. SCALAR. Numbers first so they are
// addressable by name (`config get display.native_width`); the strings
// ride in the record only, as fs.backend does.
#define QUERY_DISPLAY 31

// THE CLOCK, as a fact: UTC, uptime, and how far the wall clock has
// been moved since boot. SCALAR.
//
// **THIS IS THE ONLY WAY RING 3 CAN READ UTC.** SYS_GETTIME hands back
// broken-down LOCAL civil time and libc's time() a local-derived epoch
// (see abi/syscall_abi.h's SYS_SETTIME), so neither can be compared
// against a timestamp that arrived off the wire. `/bin/ntpd` needs
// exactly that comparison to report an offset, which is what this
// exists for.
#define QUERY_CLOCK 32

// WHERE THE TIME WENT IN THE BLOCK LAYER: one record per operation kind
// -- read, write, flush, trim -- carrying the call count, the sectors
// moved and the nanoseconds spent inside the driver. LIST. Read by
// `/bin/diskbench`, which snapshots it around each profile.
//
// It exists because the three things that make a disk slow here are
// indistinguishable from a throughput number: commands that are too
// small, commands that are too many, and cache flushes. A flush moves
// no sectors and can still be most of the wall clock, which is exactly
// the shape a MB/s figure hides.
#define QUERY_BLKSTAT 33

// WHAT PATH RESOLUTION COSTS: how many times the filesystem has looked
// a path up from the root, how many block reads those lookups caused,
// and how long they took. SCALAR.
//
// Every fs_*(path, ...) call resolves from the root -- there is no
// inode cache -- so this is a per-SYSCALL cost that a throughput figure
// cannot separate from the data traffic beside it. It is counted rather
// than inferred because inferring it failed: comparing path depths
// disagreed with itself (docs/design/pagecache-design.md).
#define QUERY_FSSTAT 34

struct query_fsstat {
    uint64_t lookup_calls;  // path resolutions since boot
    uint64_t lookup_reads;  // block-device reads they caused
    uint64_t lookup_ns;     // nanoseconds spent in them
};

// SHARED MEMORY OBJECTS: every named region SYS_SHM_OPEN has created,
// one record each. LIST.
//
// This is the RENDEZVOUS half of shared memory -- a server finds the
// clients that have opened a channel to it by looking here, because
// there is no connect-by-name and no fd passing. `refs` counts open
// descriptors plus live mappings, so a record with refs == 1 and no
// mapper is a client that has not started yet or has gone away.
#define QUERY_SHM 36

// 38 WAS QUERY_WINDOWS, and is RETIRED rather than reused. It reported
// what win_server.c believed about each window, beside `guictl windows`
// -- a pair that made a disagreement between the two visible instead of
// inferred. Stage 6b left one believer: the kernel holds no window
// state, so there is nothing to disagree with. `guictl windows` is the
// window list now, and /bin/lswin went with this.

// QUERY_PROCPATH -- what PROGRAM each live process is running.
//
// The full path a process was spawned from, taken from the scheduler
// and never from anything the process said. That is the one identity a
// client cannot misdeclare, and the compositor keys single instance and
// taskbar grouping on it -- which is why the window table stopped
// holding a copy (docs/design/winserver-ring3-design.md, stage 6a). The kernel
// is the only party that knows this; answering it here costs it no
// window state.
//
// NOT QUERY_PROCESSES' `name`, which is a display string truncated to
// PROC_NAME_MAX: two programs in different directories can share one,
// and grouping on that merges two unrelated apps into one taskbar
// button.
//
// LIST, one record per live process.
#define QUERY_PROCPATH 39

// Bounded by the QUERY RECORD, not by FS_PATH_MAX: a record is capped
// at QUERY_RECORD_MAX (256, api/query.h), so this is what is left after
// the pid. A process whose spawn path is longer reports "" rather than
// a truncated one -- an identity that is nearly right is worse here
// than one that is absent, since both readers MATCH on it.
#define QUERY_PROCPATH_MAX 252

// LIST, one record per loaded kernel module (kernel/core/module.c) --
// `lsmod`. The record is struct query_module.
#define QUERY_MODULE 40

// HOW LONG EACH SYSCALL HELD THE CPU, while kernel.syscall_stall is on.
// LIST, one record per syscall that has been measured -- legitimately
// EMPTY when tracking is off, the same shape and for the same reason as
// QUERY_KSTACK_SYSCALL above.
//
// A syscall handler runs with interrupts off (docs/conventions/INDEX.md),
// so its duration IS the stall it imposed on everything else: nothing
// else runs, no timer tick lands, and a compositor waiting on a frame
// deadline simply wakes late. That makes this the attribution half of
// the compositor's own `gui latency` wake distribution -- which measures
// how late, while this says WHAT.
#define QUERY_SYSCALL_STALL 41

// WHAT A REMOTE SESSION DID: one record per command, transfer, spawn or
// session on a connection that arrived over the network. LIST.
//
// It exists so the machine's OWNER can see what somebody else is doing
// to it -- KDE's krfb puts a tray indicator up while a remote party is
// connected, and every Wayland screen-share portal does the same. This
// is that indicator's data.
//
// A SEPARATE RING RATHER THAN THE KLOG, because a flash writes hundreds
// of transfer lines and the klog is 16 KiB shared with the kernel's own
// output: the evidence would destroy the evidence beside it. Numbered
// like QUERY_CONNLOG so a reader that saw `seq` knows what is new AND
// how many it missed.
#define QUERY_REMOTELOG 42

// WHO HAS EACH PCI DEVICE: the ring-0 driver the bus bound, and the
// ring-3 process that has taken it instead (docs/design/umdf-design.md stage
// 2). One record per enumerated device, in SYS_PCI_INFO's order, so
// `index` is the number SYS_DEV_CLAIM and SYS_DEV_MAP_BAR take. A
// LIST: `lspci -k` is the reader, the way Linux's `lspci -k` shows
// "Kernel driver in use".
#define QUERY_PCIDEV 43

// THE SOUND DEVICES, and what each says it can do. There was no way to
// LIST them at all before this: the only view was the `audio_device`
// setting's choice list, which answers "what may I pick" and not "what
// is this". `lssound` reads it.
#define QUERY_SOUND 44

// THE PREVIOUS BOOT'S PANIC, recovered from the RAM store
// (kernel/panic_store.h) -- the kernel log as it stood when that boot
// died. LIST of slices, QUERY_KLOG's shape; zero records means there is
// none. logd appends it to the dead boot's log file and then clears it
// with `kernel.panic_record=clear`, which is systemd-pstore's job.
#define QUERY_PANIC 45
// The machine's own name for itself, from the SMBIOS/DMI tables: who made
// it and what model it is, and the firmware's vendor and version. One
// record. No SERIAL NUMBERS -- they identify a machine, and nothing here
// needs that.
#define QUERY_SMBIOS 46
// The ring-3 crashes of THIS boot, oldest first, the last 8 -- what the
// desktop's crash notice reads (struct query_crash). LIST. A crash is
// recorded whether or not its report file could be written; `report` is
// "" when it could not. Counted by `seq`, so a reader that remembers the
// last one it saw tells a new crash from an old one.
#define QUERY_CRASH 47
// THE PROCESS TABLE'S LIMITS: how many processes (threads included) may
// exist at once, the pid space, and how many exist now. SCALAR -- Linux's
// kernel.threads-max and kernel.pid_max. A program sizes a per-process
// table from `max_procs` and walks sys_proc_info() until it refuses an
// index; there is no compile-time count in the ABI.
#define QUERY_PROCLIMITS 48
// The command line GRUB gave this kernel -- Linux's /proc/cmdline. A
// LIST of slices in order, QUERY_CMDLINE_PART bytes each; concatenate
// them. No records means GRUB passed none, which is a real answer.
#define QUERY_CMDLINE 49
// What each live PROCESS costs -- private and shared memory, from a walk
// of its page tables (kernel/proc/procmem_query.c). A LIST, one record
// per process (threads are their leader's), pid in the record. Asked by
// Task Manager and meminfo only: the walk is why it is not a proc_info
// field, which every pid lookup in the kernel reads.
#define QUERY_PROCMEM 50
// THE DEVICES' LIFECYCLE this boot, oldest first: a driver bound one,
// declined one (and why), let one go, a process took one or gave it
// back, a device was plugged in or pulled out (struct query_devevent).
// LIST of the latest QUERY_DEVEVENT_KEEP; `seq` counts every event ever
// recorded, so a gap says the ring wrapped. kernel/core/devevent.c;
// Device Manager's Events section and `devctl events` read it.
#define QUERY_DEVEVENT 51

#define QUERY_REMOTE_SESSION  0 // a session opened or closed
#define QUERY_REMOTE_COMMAND  1 // a command line the remote shell ran
#define QUERY_REMOTE_SPAWN    2 // a program a remote session started
#define QUERY_REMOTE_XFER     3 // a file read or written over the network
// SYS_REMOTE_LOG only, never a record: the caller's live session's
// STATUS line ("VNC, full control") -- QUERY_REMOTESESS shows it.
#define QUERY_REMOTE_STATUS   4

#define QUERY_REMOTELOG_TEXT_MAX 120

struct query_remotelog {
    uint64_t seq;
    uint64_t utc;           // seconds since 1970-01-01 UTC
    uint64_t monotonic_ns;  // the same instant, since boot
    uint64_t kind;          // QUERY_REMOTE_*
    uint64_t remote_ip;     // host byte order; the peer this is about
    uint64_t pid;           // who did it
    // HOW MANY SESSIONS WERE OPEN when this record was written, which
    // makes the NEWEST record the answer to "is anybody on this machine
    // now" -- every open and close writes one, so it cannot go stale.
    // It rides on the record for the reason applog's `total`/`oldest`
    // do: a reader must not have to replay a ring that forgets its
    // beginning to learn a live fact. Counting `opened` minus `closed`
    // over the records was the first version, and it reported zero the
    // moment the ring wrapped past an `opened` whose `closed` it kept.
    uint64_t sessions;
    char     comm[24];      // that process's name (PROC_NAME_MAX)
    char     text[QUERY_REMOTELOG_TEXT_MAX];
};

// THE REMOTE SESSIONS OPEN NOW, one record each: a telnet shell, a VNC
// viewer. The remote log above is history; this is the present, so the
// tray flyout and System Settings list who is on without replaying a
// ring. `comm` is the program that CREATED the session (telnetd,
// remoted) -- the kernel's fact; `status` is the leader's own line,
// set with SYS_REMOTE_LOG's QUERY_REMOTE_STATUS, and empty until it does.
#define QUERY_REMOTESESS 52
#define QUERY_REMOTESESS_STATUS_MAX 64

// EVERY INTERFACE OF EVERY USB DEVICE, and the driver holding it. LIST,
// in QUERY_USB's device order and interface order within each, keyed by
// `slot`. A driver binds an INTERFACE (kernel/include/kernel/usb_driver.h),
// so a composite device -- a DAC with buttons -- is driven by two, and
// QUERY_USB's one `driver` is only the first of them.
#define QUERY_USB_IF 53

// WHAT A CACHE WOULD HAVE HIT, measured without one: a GHOST cache that
// keeps only keys, at two levels and four sizes. LIST, one record per
// (level, size); EMPTY unless the kernel booted with `cachesim`, since
// the keys cost ~5 MiB. `file` is what a page cache above the VFS would
// see -- 4 KiB of a file, dropped when anything changes that file;
// `block` is what a block cache under the filesystem would see,
// metadata included, kept current by writes (write-through).
// docs/design/pagecache-design.md says what the numbers decide.
#define QUERY_CACHESIM 54
#define QUERY_CACHESIM_LEVEL 8

struct query_cachesim {
    char level[QUERY_CACHESIM_LEVEL]; // "file" or "block"
    uint64_t size_kib;   // the simulated cache's size
    uint64_t lookups;    // 4 KiB pages read through this level since boot
    uint64_t hits;       // of those, ones a cache of this size held
    uint64_t resident;   // pages it holds now -- below capacity, the working set
};

// WHO MAKES THOSE READS, while `cachesim` is on: the heaviest readers
// kept in bounded tables (the smallest entry gives way to a newcomer),
// so a steady poller stays and a one-off read may not. LIST, empty when
// off. A "repeat" is a read of a page the 256 MiB ghost already held.
//
// QUERY_CACHESIM_PROC: per process, the BLOCK pages read and written
// while it was current -- iotop's view, metadata included. pid 0 is the
// kernel; a deferred journal commit is charged to whoever was running.
// QUERY_CACHESIM_PATH: per process and path, the filesystem lookups
// (any fs call: a stat and a listing count, not only a read) and the
// file pages read -- filetop's view.
#define QUERY_CACHESIM_PROC 55
#define QUERY_CACHESIM_PATH 56

// EACH PROCESS'S I/O SINCE IT STARTED -- Linux's /proc/<pid>/io, always
// on. A LIST, one record per process (threads are their leader's), and
// one for the kernel itself with pid 0. Cumulative: a rate is two reads
// and a difference (base/uprocio.h). `disk_*` reached a block device;
// `file_*` is every read()/write() through a file, /tmp and network
// shares included (api/scheduler.h's struct sched_io).
#define QUERY_PROCIO 57
#define QUERY_CACHESIM_NAME 16
#define QUERY_CACHESIM_PATH_MAX 96

struct query_procio {
    int32_t  pid;        // 0 = the kernel
    int32_t  pad;
    uint64_t disk_read_bytes, disk_write_bytes;
    uint64_t disk_reads, disk_writes;     // commands
    uint64_t file_read_bytes, file_write_bytes;
    uint64_t file_reads, file_writes;     // calls
};

// THE DISK CACHE (kernel/include/kernel/block_cache.h): one record. A
// hit is a read the block layer answered from memory, so it never
// reaches QUERY_PROCIO's disk counters or QUERY_BLKSTAT. `on` is 0 for
// a `nodiskcache` boot. Pages are 4 KiB.
#define QUERY_DISKCACHE 58

// WHICH FIRMWARE BOOTED THIS KERNEL: one record. `uefi` is 1 when GRUB
// passed an EFI system table (a UEFI boot, CSM off) and 0 on a BIOS/CSM
// one -- Linux's /sys/firmware/efi existing or not. What GRUB can set the
// screen to depends on it: GOP's modes on UEFI, the VESA BIOS's on BIOS.
#define QUERY_FIRMWARE 59

struct query_firmware {
    uint64_t uefi;
};

// THE BEAM: when the screen's last vertical blank began, on the
// monotonic clock (SYS_MONOTONIC_NS), and how long a refresh is -- read
// from the scanline at each fill, so two fills are two readings. `known`
// is 0 where the display cannot say (every emulated adapter, a
// firmware framebuffer); the rest is then 0. A flip asked for at time t
// is shown from the first vblank after t. Read by toywm to start each
// frame just before the vblank (userland/apps/system/toywm/wm.c).
#define QUERY_VBLANK 60

// THE SYSTEM IMAGE CACHE, one record per file it holds pages of
// (kernel/mm/imgcache.c) -- `meminfo --images`. `frames` counts every
// page cached for the file, code and data; `fallbacks` the pages of it
// that should have been shared and were not. A path longer than the
// record reports "" rather than a truncated name.
#define QUERY_IMGCACHE 61
#define QUERY_IMGCACHE_PATH_MAX 240

// HOW EACH CORE'S TIME WAS SPENT: one record per ONLINE core, the boot
// core first. LIST. QUERY_CPULOAD's split, per core: `busy_ns` is the
// time a process ran there, billed in the same bill_current() call that
// adds to QUERY_CPULOAD's proc_ns, so the cores' busy time sums to it.
// Task Manager's CPU page and `lscpu` read it (struct query_coreload).
#define QUERY_CORELOAD 62

// EACH CORE'S STATE, FOR A STUCK MACHINE: one record per core the kernel
// knows, the ones that failed, wedged or were stopped included -- they
// are the point. LIST, the boot core first (struct query_cpustate).
// `/bin/cpus` reads it; the debug console's `cpus` prints the same.
#define QUERY_CPUSTATE 63

// HOW CONTENDED EACH NAMED SPINLOCK IS, Linux's /proc/lock_stat: one
// record per counted lock (the kernel lock, the heap, the frame
// allocator), CUMULATIVE since boot -- a reader takes two samples for an
// interval, as `lockstat -i` does. LIST (struct query_lockstat).
#define QUERY_LOCKSTAT 64

// WHO USES THE KERNEL LOCK: a record per core, then one per entry that
// has taken it -- a vector, a syscall, the kernel itself -- with what it
// waited and held. CUMULATIVE. LIST (struct query_bklstat).
#define QUERY_BKLSTAT 65

// The kernel event trace (abi/ktrace_abi.h, `kernel.trace`): a row per
// core that has a ring -- what it holds and how much it lost -- and the
// records themselves, QUERY_KTRACE_PER at a time, each core's oldest
// first and the cores in order. LISTs (struct query_ktrace_cpu,
// struct query_ktrace). Empty until a trace was first started.
#define QUERY_KTRACE_CPU 66
#define QUERY_KTRACE     67

// WHAT LOCK-ORDER CHECKING FOUND (docs/design/lockdep-design.md), on a kernel
// built with `option lockdep`: record 0 is the summary (kind
// QUERY_LOCKDEP_STATS, Linux's /proc/lockdep_stats), then one per
// report, oldest first. A kernel without lockdep registers no provider,
// so the query fails. LIST (struct query_lockdep); `lockstat order`.
#define QUERY_LOCKDEP 68
// A PERSON'S INPUT since boot -- key presses and pointer movement,
// buttons and wheel, from every source (PS/2, USB, virtio, injected:
// the debug console's and a remote desktop's count, as a person at
// another machine is one). Windows' GetLastInputInfo, logind's idle
// hint: "has anyone touched this machine?" -- netheal asks it before
// restarting. Also the LOCK STATE: a password field asks it whether Caps
// Lock is on. SCALAR (struct query_input); `config get input.events`.
#define QUERY_INPUT 69
// THE EMBEDDED CONTROLLER the AML interpreter serves
// (kernel/acpi/uacpi_ec.c). SCALAR (struct query_acpi_ec); `via` 0 means
// none -- no EC, or no interpreter. Read by /bin/acpi.
#define QUERY_ACPI_EC 70
// POWER: batteries, the AC adapter and the lid (the AML interpreter,
// kernel/acpi/uacpi_supply.c). SCALAR (struct query_power): the summary
// and a `generation` that moves with every change, so a reader polls one
// small record and reads QUERY_POWER_SUPPLY only when it moved -- what
// the taskbar does. All zero with no interpreter or no such devices.
#define QUERY_POWER 71
// One record per AC adapter and battery bay, Linux's power_supply shape:
// energy in mWh and power in mW whatever the firmware counts in.
// LIST (struct query_power_supply); `acpi` prints them.
#define QUERY_POWER_SUPPLY 72
// Temperatures: the firmware's thermal zones (the AML interpreter,
// uacpi_thermal.c) and the CPU's own sensors (coretemp, cputherm.c) --
// Linux's thermal_zone and coretemp in one list, THE ZONES FIRST: a CPU
// row is an IPI to its core, so a reader wanting only zones stops at the
// first other kind. LIST (struct query_thermal); `acpi` and Task Manager
// print them.
#define QUERY_THERMAL 73
// Every device whose `_PRW` names a wake event (the AML interpreter,
// uacpi_wake.c): /proc/acpi/wakeup's rows. LIST (struct query_acpi_wake).
#define QUERY_ACPI_WAKE 74

// THE MODES THE SCREEN CAN BE SET TO: one record per size and refresh rate,
// sizes as the `resolution` setting lists them, a size's rates fastest
// first. LIST, empty where nothing can be changed. System Settings fills
// the rates of a size being picked from it (struct query_display_mode).
#define QUERY_DISPLAY_MODES 75

struct query_input {
    uint64_t events;    // key presses, moves, button changes, wheel notches
    uint64_t last_ms;   // sys_monotonic ms of the last one; 0 for none
    uint64_t locks;     // QUERY_INPUT_LOCK_* now on, which the lights show
};
#define QUERY_INPUT_LOCK_CAPS 0x04

struct query_imgcache {
    char     path[QUERY_IMGCACHE_PATH_MAX];
    uint64_t frames;
    uint64_t fallbacks;
};

struct query_display_mode {
    uint64_t width, height;
    uint64_t hz;      // whole hertz; 0 where the display has no choice of rate
    uint64_t flags;
#define QUERY_DISPLAY_MODE_F_PICKED (1u << 0) // the rate this size gets when none is asked for
};

struct query_vblank {
    uint64_t known;
    uint64_t last_ns;       // the start of the last vblank at or before the fill
    uint64_t period_ns;     // one refresh
    uint64_t scanline;      // the line being scanned at the fill
    uint64_t vtotal;        // lines per refresh, blanking included
    uint64_t vblank_start;  // the first blanking line
    uint64_t frame_count;   // the display's own frame counter, raw
};

struct query_diskcache {
    uint64_t on;
    uint64_t pages;        // resident now
    uint64_t cap_pages;    // the budget (storage.disk_cache, or automatic)
    uint64_t active;       // of `pages`, read at least twice
    uint64_t hits, misses; // read CALLS since boot
    uint64_t hit_sectors;  // 512-byte sectors the hits carried
    uint64_t fills, dropped_fills, evictions;
};

struct query_cachesim_proc {
    uint64_t pid;
    char name[QUERY_CACHESIM_NAME];
    uint64_t pages;      // 4 KiB block pages read
    uint64_t repeats;
    uint64_t written;    // 4 KiB block pages written
};

struct query_cachesim_path {
    uint64_t pid;
    char name[QUERY_CACHESIM_NAME];
    char path[QUERY_CACHESIM_PATH_MAX];  // truncated, still NUL-terminated
    uint64_t lookups;
    uint64_t pages;      // 4 KiB file pages read
    uint64_t repeats;
};

struct query_remotesess {
    uint64_t pid;           // the session leader: signal it to act on the session
    uint64_t remote_ip;     // host byte order
    uint64_t opened_utc;    // seconds since 1970-01-01 UTC
    char     comm[24];
    char     status[QUERY_REMOTESESS_STATUS_MAX];
};

#define QUERY_SYSCALL_STALL_NAME 24

// Buckets match the compositor's (userland/apps/system/toywm/wm_internal.h, WMWD_BUCKETS)
// so the two reports can be read side by side without rescaling. Bucket i
// counts durations in [2^i, 2^(i+1)) microseconds; the last holds
// everything above it, which at 2^21 us is ~2.1 s.
#define QUERY_SYSCALL_STALL_BUCKETS 22

struct query_syscall_stall {
    uint64_t nr;       // the syscall number
    uint64_t n;        // calls measured
    uint64_t sum_us;   // total time in the handler
    uint64_t max_us;   // the worst single call
    uint32_t bucket[QUERY_SYSCALL_STALL_BUCKETS];
    // The TSC rate these microseconds were converted with, latched when
    // tracking was armed. It rides on every row rather than living in a
    // class of its own because it is what makes the row READABLE: a
    // duration and the conversion that produced it are one fact.
    uint32_t tsc_mhz;
    char     name[QUERY_SYSCALL_STALL_NAME]; // from strace's table, never a second one
};

_Static_assert(sizeof(struct query_syscall_stall) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

struct query_procmem {
    int32_t  pid;
    int32_t  pad;
    // PRIVATE: its own frames, a copy-on-write one divided by how many
    // share it (Linux's PSS), so summed over processes each frame counts
    // once -- Task Manager's "Apps" row. SHARED: frames it maps that
    // another owner holds (shm, the image cache, scanouts); not summed.
    uint64_t private_bytes;
    uint64_t shared_bytes;
};

struct query_procpath {
    int32_t pid;
    // "" for a process the scheduler has no path for -- the legacy
    // loader. An empty path matches nothing, which is the safe
    // direction for both readers.
    char    path[QUERY_PROCPATH_MAX];
};

#define QUERY_APPLOG 37

struct query_applog {
    uint64_t seq;      // this record's sequence, from 1
    uint64_t cs;       // hundredths of a second since boot, as klog stamps
    uint64_t total;    // records ever written, as of this call
    uint64_t oldest;   // the oldest still held
    char     tag[16];  // the writing program
    char     text[200];
    uint16_t len;
    uint8_t  eol;      // this record ENDED a line -- see api/applog.h
};

_Static_assert(sizeof(struct query_applog) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

#define QUERY_SHM_UNLINKED (1u << 0) // no new openers; still alive
#define QUERY_SHM_PUBLIC   (1u << 1) // SHM_PUBLIC: anyone may open it
#define QUERY_SHM_ACCOUNT  (1u << 2) // SHM_USER: `uid`'s processes and root

#define QUERY_SHM_NAME_MAX 32 // SHM_NAME_MAX (abi/syscall_abi.h)

struct query_shm {
    char     name[QUERY_SHM_NAME_MAX];
    uint64_t bytes;
    uint32_t refs;
    int32_t  creator_pid;
    uint32_t flags;       // QUERY_SHM_*
    // WHICH object, as an inode number says which file: one name can
    // belong to two objects in turn (a process that execs and opens its
    // channel again), and a reader holding the first tells them apart by
    // this. Never 0 from a kernel that sets it; 0 from one that does not.
    uint32_t serial;
    uint32_t uid;         // the creator's effective uid
};

// WHO THIS MACHINE HAS TALKED TO: one record per connection, newest
// last. LIST, and a RING -- the oldest record is overwritten, which is
// what `seq` exists to make visible.
//
// A CONNECTION, NOT A PACKET. A TCP open (either direction) is one
// record; a UDP or ICMP socket makes one the first time it sends to a
// given destination, which is conntrack's flow rather than tcpdump's
// packet. What gets logged is `system.conn_log`'s business.
#define QUERY_CONNLOG 35

#define QUERY_CONNLOG_OUT 0 // this machine opened it
#define QUERY_CONNLOG_IN  1 // something connected to this machine

// The longest hostname carried with a record. Shorter than DNS's 253
// because this is a display field beside an address, not a name being
// resolved; a longer one is truncated and the address is still exact.
#define QUERY_CONNLOG_HOST_MAX 64

struct query_connlog {
    // Records are numbered from the first one this boot, so a reader
    // that saw `seq` last time knows both what is new and HOW MANY IT
    // MISSED -- a gap is records the ring dropped. Without it a full
    // ring and a quiet network look identical.
    uint64_t seq;
    uint64_t utc;           // seconds since 1970-01-01 UTC
    uint64_t monotonic_ns;  // the same instant, since boot
    uint64_t remote_ip;     // host byte order
    uint64_t remote_port;   // 0 for ICMP, which has no ports
    uint64_t local_port;
    uint64_t proto;         // IP_PROTO_* -- 1 ICMP, 6 TCP, 17 UDP
    uint64_t direction;     // QUERY_CONNLOG_*
    uint64_t pid;           // who asked; 0 when the kernel did
    char     comm[24];      // that process's name (PROC_NAME_MAX)
    // The name `remote_ip` was resolved from, or empty. The kernel
    // never parses DNS: a resolver REPORTS what it looked up
    // (SYS_NET_RESOLVED), so a name is present only for an address
    // something resolved through it on this boot.
    char     host[QUERY_CONNLOG_HOST_MAX];
};

// WHO ANSWERS FOR WHICH ADDRESS on the local networks: the ARP cache, one
// record per entry, the unanswered ones too. LIST. `arp` prints it.
#define QUERY_ARP 76

#define QUERY_ARP_ASKING 0 // asked, no answer yet
#define QUERY_ARP_KNOWN  1 // `mac` is it
#define QUERY_ARP_FAILED 2 // asked three times and nobody answered

struct query_arp {
    uint64_t ip;         // host byte order
    uint64_t state;      // QUERY_ARP_*
    uint64_t checking;   // KNOWN, old, and being asked about right now
    uint64_t age_ms;     // since it was confirmed; not KNOWN: since it was last asked for
    uint8_t  mac[6];     // zero unless KNOWN
    uint8_t  pad[2];
    char     dev[16];    // the card's name (NET_ABI_NAME_MAX)
};

struct query_clock {
    uint64_t utc;         // seconds since 1970-01-01 00:00:00 UTC
    uint64_t utc_ns;      // the same instant, to the clocksource's resolution
    uint64_t monotonic_ns; // since boot; SYS_MONOTONIC_NS's number
    // How far the last ktime_set() moved the clock, in seconds, and how
    // many times it has been moved. SIGNED, carried as u64 because every
    // field here is: a correction is as often backwards as forwards, and
    // a client casts it back.
    uint64_t last_step;
    uint64_t steps;
    char     source[16];  // the clocksource carrying it: "tsc", "pit"
    // THE TICK (kernel/clockevent.h). `tick_mode` is 0 periodic, 1
    // one-shot with the tick kept in idle, 2 one-shot and tickless idle.
    // The counters are since boot: every timer interrupt, the periodic
    // ticks among them, how often the idle loop stopped the tick, and
    // for how long in total.
    uint64_t tick_hz;
    uint64_t tick_mode;
    uint64_t tick_events;
    uint64_t tick_ticks;
    uint64_t tick_idle_stops;
    uint64_t tick_stopped_ns;
};

#define QUERY_KLOG_DATA 232

struct query_klog {
    // Absolute offset of data[0], counted from the first byte ever
    // logged. NOT a ring position -- see the class comment.
    uint64_t first;
    // Bytes ever written and bytes still retained, as of this call.
    // Reported on every record rather than once, because there is no
    // "once" in a list interface and a reader that sampled them
    // separately would be comparing two different instants.
    uint64_t total;
    uint32_t retained;
    uint32_t len;                     // valid bytes in data[]
    uint8_t  data[QUERY_KLOG_DATA];
};

_Static_assert(sizeof(struct query_klog) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

#define QUERY_PANIC_DATA 192
#define QUERY_PANIC_BUILD_MAX 40

struct query_panic {
    uint32_t total;                   // text bytes in the whole record
    uint32_t len;                     // valid bytes in data[]
    uint64_t uptime_ns;               // how long the dead boot had run
    char     build[QUERY_PANIC_BUILD_MAX]; // the build that panicked
    uint8_t  data[QUERY_PANIC_DATA];  // text from offset index * QUERY_PANIC_DATA
};

_Static_assert(sizeof(struct query_panic) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_USBDESC's record -- one slice of one device's configuration.
// Bytes of descriptor per record; the header above it makes 256.
#define QUERY_USBDESC_DATA 232

struct query_usbdesc {
    uint64_t slot;       // xHCI slot id -- which device this slice is from
    uint32_t total;      // wTotalLength of that device's whole configuration
    uint32_t offset;     // byte offset of data[0] within it
    uint32_t len;        // valid bytes in data[]
    uint32_t reserved;
    uint8_t  data[QUERY_USBDESC_DATA];
};

_Static_assert(sizeof(struct query_usbdesc) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_ACPIDUMP's record -- one slice of one table.
#define QUERY_ACPIDUMP_DATA 224

struct query_acpidump {
    uint64_t table;      // index in this class's own enumeration
    uint32_t total;      // that table's whole length, header included
    uint32_t offset;     // byte offset of data[0] within it
    uint32_t len;        // valid bytes in data[]
    uint32_t reserved;
    char     signature[8];   // NUL-terminated, unlike in the table itself
    uint8_t  data[QUERY_ACPIDUMP_DATA];
};

_Static_assert(sizeof(struct query_acpidump) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_BLKSTAT's record -- one kind of block-layer operation.
//
// `sectors` is 0 for flush and counts the range for trim, which moves
// none either. Timed around the DRIVER call, so a hit in a sector cache
// below this layer shows up as a fast call rather than as no call --
// the count is what the filesystem asked for, not what reached a disk.
#define QUERY_BLKSTAT_NAME 16
struct query_blkstat {
    char name[QUERY_BLKSTAT_NAME]; // "read", "write", "flush", "trim"
    uint64_t calls;
    uint64_t sectors;
    uint64_t ns;
    uint64_t failures;  // calls that returned 0
};

// QUERY_PROVIDERS' record.
struct query_provider_info {
    uint32_t cls;                 // the QUERY_* number to ask for
    uint32_t record_size;         // bytes in one of this class's records
    uint32_t count;               // records available RIGHT NOW; 1 for a scalar
    uint32_t flags;               // QUERY_F_*
    char     name[QUERY_NAME_MAX];
};

// This class is a LIST -- `count` may be anything, including 0, and a
// caller walks 0..count-1. Absent means SCALAR: exactly one record.
// Stated as a flag rather than inferred from `count == 1`, because a
// list that happens to hold one element is not a scalar and a caller
// deciding by arithmetic would get that wrong exactly once.
#define QUERY_F_LIST (1u << 0)

// QUERY_MEMINFO's record.
//
// Frames rather than bytes for the allocator, with the frame size
// alongside: the allocator counts frames, and a caller that wants bytes
// multiplies rather than assuming 4096 -- which is the assumption that
// would silently break the day this kernel gains huge pages.
struct query_meminfo {
    uint64_t frame_total;      // frames the allocator manages
    uint64_t frame_free;
    uint64_t frame_bytes;      // bytes per frame
    uint64_t heap_total_bytes; // the KERNEL heap (api/heap.h), not a process's
    uint64_t heap_used_bytes;
    uint64_t phys_usable_bytes; // RAM the firmware map calls usable, UNCAPPED --
                                // frame_total * frame_bytes is what is managed
    // The share of frame_total/frame_free at or above 4 GiB: managed,
    // mapped and used by the kernel heap, but not yet by ring-3 pages.
    // A reader wanting "what a process can get today" subtracts them.
    // APPENDED, so an older caller's shorter record still reads the
    // fields above.
    uint64_t frame_total_high;
    uint64_t frame_free_high;
    // The DMA32 floor an ANY allocation will not cross (api/pmm.h).
    // Zero on a machine with no memory above 4 GiB. APPENDED, same
    // rule as the pair above.
    uint64_t frame_reserve_dma32;
    // Two of Task Manager's composition rows, APPENDED: every shm
    // object's frames (window buffers; allocated at creation, counted
    // once however many processes map them), and the RAM held for the
    // screen (display_graphics_bytes). Apps is the sum of every
    // QUERY_PROCMEM record's private_bytes; Kernel is the rest.
    uint64_t shm_bytes;
    uint64_t graphics_bytes;
    // The OOM killer's books, APPENDED: the frames user pages may not
    // take (api/pmm.h's user reserve), how many user allocations it has
    // refused, and how many processes the killer ended (kernel/oom.h).
    uint64_t frame_reserve_user;
    uint64_t user_refusals;
    uint64_t oom_kills;
    // The system image cache's books, APPENDED (QUERY_IMGCACHE has them
    // per file): frames held, the files they belong to, pages that
    // should have been shared and were not, and frames of forgotten
    // (rewritten) files a live mapping may still borrow.
    uint64_t imgcache_frames;
    uint64_t imgcache_files;
    uint64_t imgcache_fallbacks;
    uint64_t imgcache_unhooked;
    // Free page reporting's books, APPENDED (a hypervisor's balloon,
    // kernel/page_report.h): 1 while a reporter is registered and
    // answering; the bytes the host holds NOW -- reported and not
    // allocated since, so a part of frame_free; and every byte ever
    // reported, a block counted again each time it comes back free.
    uint64_t host_report_on;
    uint64_t host_held_bytes;
    uint64_t host_reported_bytes;
    // Memory LENT to the host because it asked for a size (a balloon's
    // inflate), APPENDED. When host_lent_in_total is 0 it is already
    // OUT of frame_total (Linux's rule); when 1 -- the host may hand it
    // back under pressure (deflate-on-OOM) -- it stays in frame_total
    // and is counted as used, not free. Then the frames the OOM path got
    // back from it since boot.
    uint64_t host_lent_bytes;
    uint64_t host_lent_in_total;
    uint64_t host_lent_oom_bytes;
};

// QUERY_FSINFO's record.
//
// THE NAME IS IN THE RECORD, NOT A NAMED FIELD. Every named field is 64
// bits (see struct query_field), so a string cannot be one -- which is
// why `config get fs.backend` cannot print the name while
// `config get fs.used_bytes` works. That is the right trade: the fields
// facility exists to make NUMBERS addressable, and widening it to
// strings would put a length and an encoding into the ABI for one
// caller. A tool that wants the name reads the whole record, which is
// what /bin/df does.
//
// `flags` rather than a bool per property, and the record carries the
// usage numbers as well, so `df` is ONE read rather than this plus
// SYS_SYSINFO -- two reads of a changing filesystem can disagree with
// each other, and a "used" from one moment beside a "total" from
// another is a number nobody can trust.
#define QUERY_FS_PERSISTENT (1u << 0) // survives a reboot; absent means RAM-only
#define QUERY_FS_MOUNTED    (1u << 1) // a filesystem is mounted at all

#define QUERY_FS_RDONLY     (1u << 2) // mounted read-only; a write is refused
#define QUERY_FS_ROOT       (1u << 3) // this is the root mount
#define QUERY_FS_REMOTE     (1u << 4) // served by a process over the network (userfs)
#define QUERY_FS_REMOVABLE  (1u << 5) // on a disk a person can pull (a USB stick)
#define QUERY_FS_GONE       (1u << 6) // that disk was pulled: read-only until unmounted
#define QUERY_FS_IMAGE      (1u << 7) // a disc image mounted from a file: `source` is its path
#define QUERY_FS_NO_AUTOMOUNT (1u << 8) // its disk opted out of automountd: mounting AND tidying it are its owner's

// ONE RECORD PER MOUNT, root first. It was a scalar while there was one
// filesystem; Real mount points made that a lie the moment /boot was
// mounted, and `df` printing one line for a machine with three
// filesystems is the shape of wrong answer nobody notices. Index 0 is
// still the root, so a reader that only ever asks for record 0 keeps
// getting exactly what it used to.
struct query_fsinfo {
    uint64_t used_bytes;   // meaningful only with QUERY_FS_MOUNTED
    uint64_t total_bytes;  // usable DATA space, excluding metadata
    uint64_t flags;        // QUERY_FS_*
    char     name[QUERY_NAME_MAX]; // "tfs3" -- the backend
    char     point[64];    // "/" or "/boot" -- FS_PATH_MAX, spelled out since abi/ has no fs.h
    char     device[QUERY_NAME_MAX]; // "ata3", "virtio-blk2", or "" for a backend with no volume
    // A DISC IMAGE (QUERY_FS_IMAGE): `source` is the image file's path,
    // and a longer one ends in "..." -- compare it only when it does not.
    // A NETWORK mount (QUERY_FS_REMOTE): what it is a share of, and what
    // its server last said it was doing (USERFS_ST_*, userfs_abi.h) --
    // read without waking the server, so polling this never connects.
    char     source[64];   // "//nas/media"
    uint64_t remote_state;
    char     note[48];     // "No answer from 192.168.1.30"
};

// QUERY_MEMMAP's record. One firmware-reported region.
//
// The TYPE is the multiboot number, passed through rather than
// translated: a name is a formatter's business, and inventing an enum
// here would mean two tables to keep in step for no gain.
#define QUERY_MEMMAP_USABLE   1 // the one value worth naming in the ABI

struct query_memmap {
    uint64_t base;
    uint64_t length;
    uint64_t type; // 1 = usable RAM; anything else is reserved of some kind
};

// QUERY_CMDLINE's record: one slice, NUL-terminated (the last may be
// shorter).
#define QUERY_CMDLINE_PART 192

struct query_cmdline {
    char part[QUERY_CMDLINE_PART + 1];
};

// QUERY_MMAUDIT's record -- ONE DANGLING MAPPING.
//
// A list rather than a count, because the ADDRESSES are the diagnostic.
// A summary can say a space has two violations and cannot say where the
// second one is, which is exactly the point at which "how many" stops
// being enough. Zero records is the healthy answer, and it is a
// successful read rather than an error.
//
// The cost, stated because it is unusual for a provider: counting the
// records requires the same full walk as reading one, so a read of N
// findings walks every live address space N+1 times. That is deliberate
// and it is cheap where it matters -- a HEALTHY machine has N=0 and
// pays exactly one walk. A machine with findings is already broken and
// can afford a few more.
struct query_mmaudit {
    uint64_t pid;
    uint64_t vaddr; // the mapping
    uint64_t frame; // the physical frame it points at, which pmm thinks is FREE
};

// QUERY_RANDOM's record -- how good SYS_GETRANDOM's bytes are.
//
// WHY THIS IS A FACT AND NOT PART OF SYS_GETRANDOM. That syscall
// deliberately does not report quality (see abi/syscall_abi.h), and the
// reasoning there still holds: a program that could check it per draw
// would mostly use it to carry on anyway. This is the DIAGNOSTIC
// question -- "what is this machine's entropy source?" -- which is a
// different question with a different audience, and the answer nobody
// could get from ring 3 at all. `quality` is ORDERED BY TRUST, so a
// caller may compare it; the name is for printing.
#define QUERY_RANDOM_NONE   0 // krandom_init() has not run
#define QUERY_RANDOM_JITTER 1 // TSC jitter -- WEAK under an emulator
#define QUERY_RANDOM_VIRTIO 2 // virtio-rng: the host's entropy
#define QUERY_RANDOM_HW     3 // RDSEED/RDRAND

// QUERY_VERSION's record. Fixed char arrays rather than pointers: a
// query copies a record to ring 3, and a pointer into kernel .rodata is
// not something ring 3 can follow.
// QUERY_CPULOAD's record. Two CUMULATIVE nanosecond counters and the
// clock they were read against: a caller takes two samples and divides
// the deltas, which is the only form that survives a counter having
// been running since boot.
//
// The split is where the scheduler already bills (bill_current()), so
// it cannot drift from what `ps` reports. `kernel_ns` is time the
// machine was NOT running a scheduled process, which on a graphical
// boot is the halted idle loop -- but on a `text` boot it also holds
// the ring-0 shell, which is real work counted as not-busy. Stated
// rather than hidden: a true idle figure needs the halt bracketed, and
// a halt here can span another process's slice.
struct query_cpuload {
    uint64_t proc_ns;   // charged to scheduled processes, all slots
    uint64_t kernel_ns; // the ring-0 context: the idle halt, and the text shell
    uint64_t now_ns;    // the monotonic clock both were read against
};

// QUERY_CORELOAD's record. CUMULATIVE, like QUERY_CPULOAD's: a reader
// takes two samples and divides d(busy_ns) by d(now_ns) for that core's
// load. NOT-BUSY IS NOT IDLE ON THE BOOT CORE: its kernel context runs
// the text shell and the idle work (disk write-back, the network poll)
// as well as the halt, and none of that is a process -- QUERY_CPULOAD's
// caveat, per core. Another core's slice in progress is billed when it
// ends (a slice at most), so a short window can trail by that much; the
// CALLER's own core is billed up to the call.
struct query_coreload {
    uint64_t index;     // the kernel's number for the core: 0 is the boot core
    uint64_t apic_id;   // as QUERY_CPUS lists it
    uint64_t flags;     // QUERY_CPU_ONLINE; QUERY_CPU_SCHEDULING when it runs processes
    uint64_t busy_ns;   // a process ran here, since boot
    uint64_t now_ns;    // the monotonic clock busy_ns was read against
};
_Static_assert(sizeof(struct query_coreload) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_CPUSTATE's state, ABI-stable whatever the kernel's enum does.
#define QUERY_CPUSTATE_ABSENT   0   // never started (nosmp, maxcpus=, firmware)
#define QUERY_CPUSTATE_FAILED   1   // did not call in at bring-up
#define QUERY_CPUSTATE_WEDGED   2   // faulted, or did not take a call: no more calls
#define QUERY_CPUSTATE_STOPPED  3   // halted by a panic on another core
#define QUERY_CPUSTATE_STARTING 4
#define QUERY_CPUSTATE_ALIVE    5   // in C, replaying the boot core's setup
#define QUERY_CPUSTATE_PARKED   6   // halted, taking calls only (smp=park)
#define QUERY_CPUSTATE_RUNNING  7   // schedules processes

// QUERY_CPUSTATE's record: a snapshot, read without stopping the core, so
// fields of a busy one may be a moment apart. `pid` is what runs there
// now: 0 the core's idle (or the boot core's kernel) context. The counters
// are cumulative; a seq ahead of its done is a call or shootdown sent and
// not yet answered -- what a core that stopped answering shows.
struct query_cpustate {
    uint64_t index;          // the kernel's number: 0 is the boot core
    uint64_t apic_id;
    uint64_t state;          // QUERY_CPUSTATE_*
    int64_t  pid;            // running there now, 0 for none
    uint64_t bkl_depth;      // the running context's nesting of the kernel lock
    uint64_t bkl_holder;     // 1 when this core holds the kernel lock now
    uint64_t tick_age_ns;    // since its last timer interrupt; ~0 for never
    uint64_t tick_rip;       // where that interrupt landed
    uint64_t tick_cs;        // ...and in which ring (the low two bits)
    uint64_t wedge_vec;      // the exception that wedged it, + 1; 0 for none
    uint64_t nmi_stray;      // NMIs no stop asked for
    uint64_t calls_taken;    // cross-core calls run here
    uint64_t call_pending;   // 1: a call sent and not finished
    uint64_t flushes_taken;  // TLB shootdowns answered here
    uint64_t flush_pending;  // 1: a shootdown sent and not answered
    uint64_t bkl_vec;        // how it last took the lock: the vector,
    uint64_t bkl_rip;        // ...where, and
    int64_t  bkl_pid;        // ...for whom
    uint64_t sched_events;   // an AP's timer and reschedule events; 0 on the boot core
    uint64_t sched_switches; // context switches made here
    uint64_t sched_lockless; // events and yields handled here without the kernel lock
};
_Static_assert(sizeof(struct query_cpustate) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

#define QUERY_LOCKSTAT_NAME_MAX 24

// QUERY_LOCKSTAT's record. Every time is nanoseconds. A wait is the spin
// before the lock was had, a hold the time from then to its release; a
// counted lock is taken by kernel code only, so these are kernel time.
// HOLDS ARE COUNTED ONLY WHILE `kernel.lockstat` IS ON, from
// `timed_since_ns` (0: off, and the hold fields mean nothing); takes and
// waits are always counted, from boot.
struct query_lockstat {
    char     name[QUERY_LOCKSTAT_NAME_MAX];   // "kernel", "heap", "frames"
    uint64_t acquired;      // takes, waited for or not
    uint64_t contended;     // ...of which waited
    uint64_t wait_ns, wait_max_ns;
    uint64_t hold_ns, hold_max_ns;
    uint64_t now_ns;        // the monotonic clock, for a reader's interval
    uint64_t timed_since_ns; // when hold timing was armed; 0 while it is off
};
_Static_assert(sizeof(struct query_lockstat) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_BKLSTAT's kinds, ABI-stable.
#define QUERY_BKLSTAT_CORE    0   // id: the core's index
#define QUERY_BKLSTAT_VECTOR  1   // id: an interrupt or exception vector, `name` what it is
#define QUERY_BKLSTAT_SYSCALL 2   // id: the syscall number, `name` its name
#define QUERY_BKLSTAT_KERNEL  3   // the kernel itself: a retake after the idle halt, the boot

// QUERY_BKLSTAT's record. A hold is billed to the entry that TOOK the
// lock; a switch on that core may hand its release to another context.
// A core's row has no maxima (0). Holds only while `kernel.lockstat` is
// on, as QUERY_LOCKSTAT's.
struct query_bklstat {
    uint64_t kind;          // QUERY_BKLSTAT_*
    uint64_t id;
    char     name[QUERY_LOCKSTAT_NAME_MAX];
    uint64_t takes, contended;
    uint64_t wait_ns, wait_max_ns;
    uint64_t hold_ns, hold_max_ns;
    uint64_t lockless;      // calls answered WITHOUT it (a CORE's, or a SYSCALL's)
};
_Static_assert(sizeof(struct query_bklstat) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_KTRACE_CPU's record. `written` counts from the start of the
// trace, so `written - capacity` records (when positive) were
// overwritten before anyone could read them: `lost`.
struct query_ktrace_cpu {
    uint32_t cpu;
    uint32_t mask;          // KTRACE_G_* armed now; 0 once stopped
    uint64_t capacity;      // records this core's ring holds
    uint64_t written;
    uint64_t lost;
    uint64_t tsc_hz;
    uint64_t armed_tsc;     // when the trace was started
    uint64_t stopped_tsc;   // when it was stopped; 0 while it runs
};
_Static_assert(sizeof(struct query_ktrace_cpu) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_KTRACE's record: `n` records of one core, the first being that
// core's record number `seq` (counted from the start of the trace).
// **A RUNNING TRACE MOVES BETWEEN TWO READS**, so the index is only a
// position at the moment of the read: a reader drops a seq it has seen
// and counts a gap as lost -- what `/bin/trace` does. A stopped trace
// stands still.
#define QUERY_KTRACE_PER 5
struct query_ktrace {
    uint32_t cpu;
    uint32_t n;
    uint64_t seq;
    struct ktrace_rec rec[QUERY_KTRACE_PER];
};
_Static_assert(sizeof(struct query_ktrace) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_LOCKDEP's kinds, ABI-stable (kernel/include/kernel/lockdep.h's).
#define QUERY_LOCKDEP_STATS            0   // the summary: the counts below
#define QUERY_LOCKDEP_INVERSION        1   // a holding b, took... a cycle: see the record
#define QUERY_LOCKDEP_RECURSION        2   // two locks of class a held, no annotation
#define QUERY_LOCKDEP_IRQ_INCONSISTENT 3   // a taken in an interrupt and with interrupts on
#define QUERY_LOCKDEP_IRQ_UNSAFE_ORDER 4   // irq-safe a held while taking irq-unsafe b
#define QUERY_LOCKDEP_SLEEP_IN_SPIN    5   // kmutex b taken holding spinlock a
#define QUERY_LOCKDEP_KMUTEX_IN_IRQ    6   // kmutex a taken in a hardware interrupt
#define QUERY_LOCKDEP_BKL_IN_SPIN      7   // the kernel lock taken holding spinlock a
#define QUERY_LOCKDEP_HELD_TO_USER     8   // back to ring 3 holding kmutex a
#define QUERY_LOCKDEP_UNNAMED          9   // an embedded lock with no class, first taken at site[1]

#define QUERY_LOCKDEP_NAME_MAX 24
#define QUERY_LOCKDEP_SITE_MAX 36

// QUERY_LOCKDEP's record. A REPORT names its classes in a and b and its
// sites as "function+0xoff" (the kernel resolves them): site[0] where
// the held lock was taken and site[1] where the new one was, now; for an
// inversion site[2] and site[3] are the same for the edge first seen the
// other way, and path_len how many edges the cycle has. The STATS
// record fills the counts instead.
struct query_lockdep {
    uint32_t kind;          // QUERY_LOCKDEP_*
    uint32_t path_len;
    char     a[QUERY_LOCKDEP_NAME_MAX], b[QUERY_LOCKDEP_NAME_MAX];
    char     site[4][QUERY_LOCKDEP_SITE_MAX];
    // QUERY_LOCKDEP_STATS only:
    uint32_t classes, classes_max, edges, edges_max;
    uint32_t reports, reports_lost, max_spin_held, max_task_held, unmatched;
    uint32_t pad;
    uint64_t checked;       // acquisitions checked since boot
};
_Static_assert(sizeof(struct query_lockdep) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_DRIVER's record. `devices` is space-separated and may be empty,
// which is a real answer -- "in this build, driving nothing".
struct query_driver {
    char name[16];      // "ahci", "r8153"
    char cls[12];       // "block", "net", "input", ...
    char file[64];      // the source file it declared itself in, for -v
    char desc[48];      // one line saying what it is, or "" -- also -v
    char devices[64];   // "enp3s0 usb:13", or "" for none
    char module[16];    // the loaded module it came in, or "" when built in
};

#define QUERY_DEVEVENT_KEEP 128
#define QUERY_DEVEVENT_TEXT 96 // also query_pcidev's `why`

// QUERY_PCIDEV's record. Both fields can be empty at once -- a device
// no driver matched and nobody has claimed, which is most of them.
struct query_pcidev {
    uint32_t index;      // SYS_PCI_INFO's, and SYS_DEV_CLAIM's
    int32_t  holder_pid; // the process holding it, or 0
    char     driver[16]; // the bound ring-0 driver, or ""
    // Could a process take this device with SYS_DEV_CLAIM? True when no
    // ring-0 driver is bound, or when the bound one has a remove() --
    // the gate, since this kernel has no uid. Asked rather than probed:
    // probing means unbinding a live device to find out.
    uint32_t claimable;
    // The last driver that LOOKED AT this device and declined it, and
    // its reason ("no codec with an analog output"); "" when none did.
    // Kept beside the binding rather than only in QUERY_DEVEVENT's ring,
    // which wraps. Cleared when a driver binds it.
    char     declined_by[16];
    char     why[QUERY_DEVEVENT_TEXT];
};

// --- QUERY_DEVEVENT record ---------------------------------------------

#define QUERY_DEVEV_BOUND     1 // a ring-0 driver took it
#define QUERY_DEVEV_DECLINED  2 // a driver looked and said no; `text` says why
#define QUERY_DEVEV_RELEASED  3 // its driver let go: an unbind, a module unloading
#define QUERY_DEVEV_CLAIMED   4 // a process took it; `text` names the pid
#define QUERY_DEVEV_RETURNED  5 // that process gave it back
#define QUERY_DEVEV_ADDED     6 // it appeared: plugged in, a disk registered
#define QUERY_DEVEV_REMOVED   7 // it went: unplugged, a disk unregistered
#define QUERY_DEVEV_NO_DRIVER 8 // it appeared and no driver matched it
#define QUERY_DEVEV_EJECTED   9 // a removable disk was ejected: safe to pull out

struct query_devevent {
    uint32_t seq;          // 1 for this boot's first event, then on
    uint32_t kind;         // QUERY_DEVEV_*
    uint64_t uptime_ms;
    char     device_id[24];  // udevice's naming: "pci:00:1f.2", "usb:14:2357:0601"
    char     driver[16];     // the driver involved, or ""
    char     text[QUERY_DEVEVENT_TEXT];
};

_Static_assert(sizeof(struct query_devevent) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// QUERY_SOUND's record, one per registered sound device.
struct query_sound {
    char     name[16];    // "hda0", "ac97", "usb-audio"
    char     label[40];   // "Conexant HD Audio"
    char     driver[16];
    uint32_t active;      // 1 for the one the stream is on
    // SND_RATE_* and SND_DEPTH_* (abi/sound_abi.h) -- what the card
    // SAYS it takes, and what SND_CTL_FORMAT is checked against. 0 means
    // the driver does not report.
    uint32_t rates;
    uint32_t depths;
    // The width the driver PLAYS at, its pick from `depths`: below 32,
    // it rounds every sample of the s32 stream on the way out. 0: not said.
    uint32_t bits;
    // The rate it plays at, in Hz: the last format set, SND_RATE until
    // then.
    uint32_t rate;
    // The bus device it is, as userland/libs/base/udevice.c names devices
    // ("pci:00:1b.0", "usb:2:041e:3256"); "" when its driver does not say.
    char     device_id[24];
    // 1 when the stream follows the CARD's clock (a USB DAC's feedback
    // endpoint), `clock_ppm` its offset from nominal; 0 otherwise.
    uint32_t clock;
    int32_t  clock_ppm;
};

// QUERY_MODULE: one record per loaded module (kernel/core/module.c).
struct query_module {
    char     name[16];      // "e1000" -- the .ko's basename
    uint64_t base;          // where its frames start
    uint32_t text_bytes;    // page-rounded
    uint32_t data_bytes;
    uint32_t drivers;       // DRIVER_DECLAREs it carries
    uint32_t bound;         // PCI devices its drivers currently hold
    uint32_t removable;     // 0 when a driver holds devices it cannot release
    uint32_t pins;          // module_get() holds -- unload is refused while > 0
};

// The KERNEL's, not the OS's: build_id is a hash of the kernel's objects
// (tools/build/gen_kernel_id.py), the same across commits that change no
// kernel code, and there is no build time. The OS's commit and date are
// /etc/os-release (base/uosrelease.h), whose SAUNAOS_KERNEL_ID names
// the kernel it shipped with.
struct query_version {
    char version[16];   // "0.7.0-dev" -- SAUNAOS_VERSION
    char build_id[24];  // "3f2a9c1d4e7b" -- SAUNAOS_KERNEL_ID
    char stamp[24];     // "" -- kept for the layout: the kernel carries no build time
};

struct query_random {
    uint64_t quality;              // QUERY_RANDOM_*, ordered by trust
    char     name[QUERY_NAME_MAX]; // "TSC jitter", "hardware (RDSEED/RDRAND)"
};

// QUERY_BLKDEV's record -- one per registered block device, disks and
// partitions alike. A LIST: the table's shape is the whole answer, and
// what is in it depends on the machine.
//
// Every disk a driver found is here even when it carries nothing that
// is mounted, which is the point of the table (block.h): a device that
// is not enumerated cannot be named, and one that cannot be named
// cannot be mounted.
struct query_blkdev {
    char name[16];      // "ata0", "ahci0p1" -- what `mount` and `root=` take
    char parent[16];    // the disk a partition sits on; empty for a disk
    uint64_t sectors;   // 512 bytes each
    uint64_t base_lba;  // where it starts on its parent; 0 for a disk
    uint64_t is_root;   // 1 if this is the device the root is mounted from
    uint64_t persistent;// 0 for a RAM-backed live image
    uint64_t block_size;// the device's logical block, bytes: 512 or 4096.
                        // `sectors` and `base_lba` stay 512-byte units
    char model[48];     // the drive's own name ("SAMSUNG MZNLN128HAHQ-000H1"), or ""
    char driver[16];    // "ahci", "nvme"; "" for a partition
    char device_id[24]; // its controller, udevice's naming ("pci:00:1f.2"), or ""
    // WHAT FILESYSTEM IT HOLDS, by signature (kernel/fs_ident.h) -- blkid's
    // TYPE and LABEL, mounted or not, SaunaOS's own or a foreign one. ""
    // when nothing is recognised, and on a disk that carries a partition
    // table (its partitions answer instead).
    char fstype[16];    // "ntfs", "ext4", "tfs3", "fat32"
    char label[64];     // UTF-8; "" when it has none
    uint64_t fs_flags;  // QUERY_BLK_FS_*
};

// fstype names a filesystem this kernel can mount.
#define QUERY_BLK_FS_MOUNTABLE 0x1
// The DEVICE can be pulled out (a USB stick; a partition says its disk's).
// In fs_flags rather than a field of its own so the record's size stays.
#define QUERY_BLK_REMOVABLE    0x2
// Not to be mounted automatically (a test's disk); a partition says its disk's.
#define QUERY_BLK_NO_AUTOMOUNT 0x4
// What the data is on, when the drive says: an SSD, or a disk that spins.
// Neither for one that does not say. A partition says its disk's.
#define QUERY_BLK_SOLID        0x8
#define QUERY_BLK_SPINNING     0x10

// QUERY_NETDEV's record -- one registered network device.
//
// The counters are the CORE's, not the driver's, so "received" means
// "reached the stack" rather than "the hardware saw something". A card
// whose rx_packets climbs while rx_dropped climbs with it is being
// handed frames faster than net_poll() drains them, which is a
// different fault from a silent one.
struct query_netdev {
    char name[16];       // "enp3s0", "enx54ee75718ebf" (the longest)
    char driver[16];     // "e1000", "virtio-net"
    uint64_t mac;        // six bytes, low-order first (mac[0] is bits 0-7)
    uint64_t ip;         // host byte order; 0 means unconfigured
    uint64_t netmask;
    uint64_t gateway;
    uint64_t mtu;
    uint64_t rx_packets, rx_bytes, rx_dropped;
    uint64_t tx_packets, tx_bytes, tx_dropped;
    // LINK STATE, three-valued. `link_known` 0 means the driver has no
    // way to ask -- which is not the same as "down", and `netctl` says
    // nothing rather than guessing. `link_bps` is what the WIRE
    // negotiated, so a gigabit adapter on a USB 2 port still says
    // 1000000000.
    uint64_t link_known;
    uint64_t link_up;
    uint64_t link_bps;

    // WHERE THE CARD IS PLUGGED IN -- "pci3.0", "usb13", or "" when the
    // driver does not know. REPORTED, never part of the name: a name is
    // an identity and this changes when somebody moves the card, which
    // is exactly why the two are separate fields. Empty-string rather
    // than absent so `netctl` needs no second query to find out.
    char location[12];
    // ADMINISTRATIVELY DOWN (`netctl down`): nothing is sent or delivered,
    // whatever the cable says. Separate from link_up for the reason Linux
    // keeps IFF_UP apart from carrier: one is a decision, one is a fact.
    uint64_t admin_down;
    // The bus device it is, udevice's naming ("pci:00:03.0",
    // "usb:14:2357:0601"), or "" when the driver does not say.
    char device_id[24];
    // ADAPTER SETTINGS (SYS_NET_LINK). `link_caps` is which of them the
    // driver can change (NET_LINK_*), 0 for none -- the fields after it
    // mean nothing then. `rates_supported` is what the card can link at
    // (NET_RATE_*), `rates` what it currently offers; `eee_active` is
    // whether the link that came up NEGOTIATED EEE, which `eee` (the
    // request) does not decide alone -- the switch must agree.
    uint64_t link_caps;
    uint64_t rates_supported;
    uint64_t rates;
    uint64_t eee;
    uint64_t flow;
    uint64_t moderation;
    uint64_t eee_active;
};

// QUERY_PARTTABLE's record -- the table, not its entries.
//
// SEPARATE FROM THE ENTRIES because a table with no partitions and NO
// TABLE AT ALL are different answers, and a list alone cannot tell them
// apart: both are zero records. This repo's own disk has no partition
// table, so that is the common case rather than a corner one.
#define QUERY_PART_NONE 0
#define QUERY_PART_MBR  1
#define QUERY_PART_GPT  2

struct query_parttable {
    uint64_t kind;        // QUERY_PART_*
    uint64_t entry_count; // how many QUERY_PARTITION records exist
    uint8_t  disk_guid[16]; // GPT only; all-zero otherwise

    // The WHOLE DISK's size, in 512-byte sectors -- not the mounted
    // volume's, which is what `df` reports and which is smaller than
    // this once a filesystem lives in a partition. Carried on the
    // table's record because a partition layout cannot be reasoned
    // about without it: `mkpart` needs it to place `rest`, and a
    // reader needs it to say how much of the disk is unallocated.
    uint64_t disk_sectors;
    // The disk's logical block, bytes. The table's own LBAs count these;
    // every LBA a query reports is still 512-byte units, so a partition
    // on a 4096 disk starts and ends on a multiple of 8.
    uint64_t block_size;    // WHICH DISK: one record per whole disk, the boot disk's first, so a
    // reader of record 0 alone still gets the boot disk ("ahci0").
    char disk[16];
};

// QUERY_PARTITION's record -- one partition.
//
// MBR and GPT fields in one record rather than two classes: a caller
// switches on `kind` (carried here too, so a record is readable on its
// own) and reads the half that applies. Two classes would mean a
// program that had to ask which one to walk before walking it.
struct query_partition {
    uint64_t kind;         // QUERY_PART_*, so a record stands alone
    uint64_t lba_start;    // both flavours, in 512-byte sectors
    uint64_t lba_count;    // GPT reports an END; this is the length either way
    uint64_t mbr_type;     // MBR only
    uint8_t  type_guid[16];   // GPT only
    uint8_t  unique_guid[16]; // GPT only
    char     name[40];     // GPT only; "" for MBR
    // WHICH DISK, and the entry's 1-based slot in that disk's table --
    // the `<disk>p<number>` a rescan names it. Records run disk by disk,
    // the boot disk's first.
    char     disk[16];
    uint64_t number;
};

// EVERY USB `slot` IN THIS ABI -- QUERY_USB's, QUERY_USB_IF's,
// QUERY_USBDESC's and the ones the USB syscalls take -- names a device
// across every controller: the controller's index (in PCI order, among
// those the xhci driver took) in bits 15..8, its xHCI slot id below. On
// the first controller it is the plain slot id. Pass it back as given.
#define USB_DEV_HC(slot)    ((unsigned)(slot) >> 8)

// A USB device's stable name, `devctl`'s ID and every device_id field
// naming one: the first controller's devices by port, vendor and
// product, every other controller's with its index before the port --
// so the first controller's names, a persisted disable among them, are
// the ones they always were.
#define USB_NAME_FMT      "usb:%u:%04x:%04x"      // port, vendor, product
#define USB_NAME_FMT_BUS  "usb:%u-%u:%04x:%04x"   // controller, port, vendor, product

// QUERY_USB's record -- one enumerated USB device.
//
// BOTH THE IDS AND THE STRINGS ARE CARRIED, because they answer
// different questions and can legitimately disagree. The ids are what
// /usr/share/hwdata/usb.ids is keyed on; the strings are what the
// DEVICE says about itself, which PCI has no equivalent of. `lsusb`
// prints the database name and shows the strings under -v, which is
// what real lsusb does.
//
// Empty strings are normal: a device is not required to have any.
struct query_usb {
    uint64_t port;          // 1-based root port
    uint64_t slot;          // the device's id: controller << 8 | xHCI slot id
    uint64_t speed;         // QUERY_USB_SPEED_*
    uint64_t vendor_id;
    uint64_t product_id;
    uint64_t dev_class;     // from the device descriptor; often 0
    uint64_t if_class;      // the interface a driver bound, if any
    uint64_t if_subclass;
    uint64_t if_protocol;
    uint64_t bound;         // 1 when a driver in this build claimed it
    char     manufacturer[32];
    char     product[32];
    char     driver[16];    // which one, as QUERY_DRIVER names it; "" if none
};

// QUERY_USB_IF's record -- one interface (alternate setting 0).
struct query_usb_if {
    uint64_t slot;          // which device: QUERY_USB's `slot`
    uint64_t ifnum;         // bInterfaceNumber
    uint64_t if_class;
    uint64_t if_subclass;
    uint64_t if_protocol;
    // 1 when the driver took it as a SIBLING of an interface it was bound
    // through -- CDC-ECM's data interface, audio's streaming one -- and
    // was never offered it on its own.
    uint64_t claimed;
    char     driver[16];    // as QUERY_DRIVER names it; "" if none
};

// QUERY_USB's speed values. Named rather than passing the xHCI protocol
// speed ID through, because that one is redefinable per controller.
#define QUERY_USB_SPEED_UNKNOWN 0
#define QUERY_USB_SPEED_LOW     1
#define QUERY_USB_SPEED_FULL    2
#define QUERY_USB_SPEED_HIGH    3
#define QUERY_USB_SPEED_SUPER   4

// QUERY_HEAP's record.
//
// `quarantined` is its own field and does NOT belong to either of the
// other two: a block withdrawn by a red-zone violation is deliberately
// stranded, so used + free stops summing to total once it is nonzero.
// Reporting it separately is what stops that looking like an accounting
// bug (see api/heap.h).
struct query_heap {
    uint64_t total_bytes;       // claimed from pmm
    uint64_t used_bytes;
    uint64_t free_bytes;
    uint64_t quarantined_bytes;
    uint64_t rz_checks;         // red-zone checks performed since boot
    uint64_t violations;        // and how many found damage
    uint64_t debug;             // 1 when kernel.heap_debug is on
};

// QUERY_HEAPCHECK's record. `damaged` is 0 for a healthy heap, which is
// the normal answer; `checked` says how many blocks the scan looked at,
// so "0 damaged" and "nothing to look at" are distinguishable.
struct query_heapcheck {
    uint64_t damaged;
    uint64_t checked;
};

// QUERY_ATA's record.
#define QUERY_ATA_PRESENT   (1u << 0) // a drive answered IDENTIFY
#define QUERY_ATA_DMA_HW    (1u << 1) // the controller offers Bus-Master DMA
#define QUERY_ATA_DMA_ON    (1u << 2) // transfers are actually going through it
#define QUERY_ATA_TRIM      (1u << 3) // DATA SET MANAGEMENT: freed blocks are discarded

struct query_ata {
    uint64_t flags;             // QUERY_ATA_*
    uint64_t max_sectors_xfer;  // per transfer
    uint64_t sector_count;      // the drive's capacity, in sectors
    uint64_t dma_sleeps;        // DMA waits that PARKED their caller rather
                                // than polling; APPENDED
};

// QUERY_AHCI's record -- ONE PER HBA, in probe order. Record 0 exists
// even with no controller, PRESENT clear, so "no AHCI here" is an
// answer rather than an error. The drive fields (DRIVE, LBA48, TRIM,
// active_port, sector_count, model, the NCQ and sleep counters) are
// the HBA's FIRST drive; QUERY_AHCI_PORT has every drive's.
#define QUERY_AHCI_PRESENT (1u << 0) // a controller was found and mapped
#define QUERY_AHCI_DRIVE   (1u << 1) // a SATA drive answered IDENTIFY
#define QUERY_AHCI_IRQ     (1u << 2) // completions arrive by interrupt
#define QUERY_AHCI_64BIT   (1u << 3) // CAP.S64A
#define QUERY_AHCI_NCQ     (1u << 4) // CAP.SNCQ -- the HBA offers NCQ
#define QUERY_AHCI_SSS     (1u << 5) // CAP.SSS: staggered spin-up
#define QUERY_AHCI_LBA48   (1u << 6) // the DRIVE's addressing, not the HBA's
#define QUERY_AHCI_TRIM    (1u << 7) // DATA SET MANAGEMENT: freed blocks are discarded

#define QUERY_AHCI_MODEL_MAX 48 // IDENTIFY's 40 characters, rounded up

struct query_ahci {
    uint64_t flags;             // QUERY_AHCI_*
    uint64_t version;           // the VS register: 0x00010301 is 1.3.1
    uint64_t ports_impl;        // implemented ports, not ports with a drive
    uint64_t command_slots;     // CAP.NCS + 1; this driver uses one
    uint64_t active_port;       // the port carrying the block device
    uint64_t irq;               // PIC line, 0 when polled
    uint64_t sector_count;
    uint64_t max_sectors_xfer;
    char     model[QUERY_AHCI_MODEL_MAX];
    uint64_t cmd_sleeps;        // command waits that PARKED their caller
                                // rather than polling; APPENDED
    uint64_t ncq_depth;         // tags queued at once; 0 = NCQ not in use
    uint64_t ncq_rounds;        // batches that went out queued
    uint64_t ncq_cmds;          // commands those carried
    uint64_t ncq_fallbacks;     // rounds that failed and were replayed
                                // one at a time; all four APPENDED
    uint64_t drives;            // SATA drives driven on this HBA; APPENDED
};

// QUERY_AHCI_PORT's record: every implemented port of every HBA, HBA
// by HBA. `port` is the HARDWARE's number and the record index is a
// position in that list -- they differ whenever PI has a gap, which is
// why both exist. The drive fields are zero on a port with no drive.
#define QUERY_AHCI_PORT_DEVICE  (1u << 0) // DET says the link is up to a device
#define QUERY_AHCI_PORT_RUNNING (1u << 1) // PxCMD.ST and .FRE are both set
#define QUERY_AHCI_PORT_ACTIVE  (1u << 2) // a drive here is driven as a disk
#define QUERY_AHCI_PORT_LBA48   (1u << 3) // the drive's addressing
#define QUERY_AHCI_PORT_TRIM    (1u << 4) // DATA SET MANAGEMENT TRIM
#define QUERY_AHCI_PORT_IRQ     (1u << 5) // its completions interrupt

struct query_ahci_port {
    uint64_t port;
    uint64_t flags;             // QUERY_AHCI_PORT_*
    uint64_t det;               // PxSSTS.DET: 3 = present, link established
    uint64_t ipm;               // PxSSTS.IPM: 1 = active
    uint64_t speed;             // PxSSTS.SPD: 1/2/3 = 1.5/3/6 Gbps
    uint64_t signature;         // PxSIG: 0x00000101 is a SATA disk
    // Everything below APPENDED with multi-drive AHCI.
    uint64_t hba;               // which QUERY_AHCI record this port is on
    int64_t  drive;             // the driver's drive number, -1 for none
    uint64_t sector_count;
    uint64_t max_sectors_xfer;
    uint64_t cmd_sleeps;        // command waits that PARKED their caller
    uint64_t ncq_depth;         // tags queued at once; 0 = NCQ not in use
    uint64_t ncq_rounds;
    uint64_t ncq_cmds;
    uint64_t ncq_fallbacks;
    char     model[QUERY_AHCI_MODEL_MAX];
    char     device[16];        // its block device, "ahci1"; "" if none
};

// QUERY_KSTACK's record -- one live kernel stack.
//
// `used` is a HIGH-WATER MARK, not a current depth: it is how deep this
// stack has ever been, which is the number that says whether 16 KiB is
// enough. A current depth would be near zero for every process that is
// not running right now, i.e. all of them.
#define QUERY_KSTACK_CANARY_OK (1u << 0)
#define QUERY_KSTACK_FRAME_OK  (1u << 1) // kernel_rsp points inside this stack
// The legacy `run` loader's stack. It has no scheduler slot and so no
// pid, which is exactly why it is flagged rather than left to be
// inferred from a pid of 0 -- a reader would take that for init's.
#define QUERY_KSTACK_LEGACY    (1u << 2)

// The ABI carries its OWN name length rather than including
// api/scheduler.h: abi/ is the kernel<->userland contract and must not
// depend on a kernel API header (kernel/include/README.md). The two are
// kept in step by a _Static_assert in the provider, so a mismatch is a
// build error rather than a truncated name.
#define QUERY_KSTACK_NAME_MAX 32

struct query_kstack {
    uint64_t slot, pid, state;
    uint64_t size, used;        // bytes
    uint64_t flags;             // QUERY_KSTACK_*
    uint64_t base, guard;       // the stack, and the unmapped page below it
    uint64_t kernel_rsp, rip, cs;
    char     name[QUERY_KSTACK_NAME_MAX];
};

// QUERY_KSTACK_SYSCALL's record. The NAME travels with the number
// because the kernel's syscall-name table is strace's and has no
// ring-3 copy -- a client left to map numbers itself would grow a
// second table that drifts.
struct query_kstack_syscall {
    uint64_t nr;
    uint64_t peak;              // deepest this syscall has ever gone, bytes
    char     name[24];
};

// QUERY_TTY's record.
//
// **THREE PARTIES, NOT ONE, and that is the whole reason this exists.**
// A terminal with an owner and no foreground group, one nobody owns
// while a compositor holds the keyboard, and one nobody owns at all are
// three different machines, and from outside they all look like "typing
// does nothing". `tty` prints them apart.
//
// The pids are 64-bit because a named field would have to be
// (api/query.h). This class declares NO named fields -- a LIST is
// deliberately not addressable as `tty.owner_pid`, because an index
// baked into a name means a different record a second later, which is
// sysctl's worst corner and why Linux keeps processes out of it.
#define QUERY_TTY_COMPOSITOR (1u << 0) // a compositor owns the keyboard
#define QUERY_TTY_CLAIMED    (1u << 1) // a ring-3 process is reading fd 0
#define QUERY_TTY_SUSPENDED  (1u << 2) // ring 0's blocking readers stood down
#define QUERY_TTY_BYPASS     (1u << 3) // this terminal's discipline is muted

struct query_tty {
    uint64_t owner_pid;       // the process that owns it; 0 = nobody
    uint64_t foreground_pgid; // the group an interrupt reaches; 0 = none
    uint64_t compositor_pid;  // the registered compositor; 0 = none
    uint64_t flags;           // QUERY_TTY_*
    // Appended when this class became a LIST. The four above kept their
    // offsets, which is the append-only rule this whole header runs on.
    uint64_t index;           // 0 is the physical console
    uint64_t lflag;           // TTY_* (abi/tty_abi.h) -- what the
                              // discipline is doing: canonical, echoing,
                              // signal-generating
    char     driver[QUERY_NAME_MAX]; // "console", "pty"
};

// QUERY_KBDTAP's record -- ONE KEY EVENT, at every stage at once.
//
// The four columns are four different encodings of the same keypress,
// and a keyboard bug is almost always one stage disagreeing with the
// next: the wire said the right thing and the keycode is wrong (a hole
// in a translation table), or the keycode is right and the character is
// wrong (the layout file). Reading them one at a time cannot show that,
// which is why they are one record rather than four facts.
//
// A LIST, so NO named fields (see api/query.h): an index baked into a
// name would mean a different keypress a second later.

// `wire` carries the 0xE0 prefix as a FLAG rather than as a second
// record, because the prefix is not an event -- nothing happened when
// it arrived, and a reader counting keypresses must not see two.
#define QUERY_KBDTAP_EXTENDED (1u << 0) // the byte followed an 0xE0 prefix
#define QUERY_KBDTAP_DOWN     (1u << 1) // a press; absent means a release

// How many codes one event can put into the byte stream. TWO, because
// Alt-<key> is encoded terminal-style as ESC then the key (api/
// keyboard.h) and that is one keypress producing two bytes. Nothing
// here produces three.
#define QUERY_KBDTAP_PRODUCED_MAX 2

struct query_kbdtap {
    // MONOTONIC AND NEVER REUSED, which is what makes a ring readable
    // through a snapshot interface: a reader remembers the last seq it
    // printed, so a record it has already seen is recognisable and a
    // GAP is a burst it missed rather than a silent loss.
    uint64_t seq;
    uint64_t ticks;      // coarse_ticks() when it arrived (api/timer.h)
    uint64_t flags;      // QUERY_KBDTAP_*
    // The PS/2 wire byte, INCLUDING its release bit -- 0x1E is A down
    // and 0x9E is A up, which is what the wire really said. **ZERO
    // MEANS THE KEY DID NOT ARRIVE OVER PS/2 AT ALL** (0x00 is not a
    // scancode), and that is a fact worth reading rather than a hole:
    // a virtio-input or USB keyboard has no scancodes to report, and a
    // blank column names which driver you are debugging.
    uint64_t wire;
    uint64_t keycode;    // Linux evdev (kernel/input.h's INPUT_KEY_*)
    uint64_t mods;       // KEY_MOD_* held when it was processed
    // What this event put into the console byte stream: the KEY_* codes
    // and characters of api/keyboard.h. Zero-filled past `produced`,
    // and a `produced` of 0 is honest -- a modifier, a release, and a
    // key this layout does not map all produce nothing.
    uint64_t produced;   // how many of the two below are meaningful
    uint64_t produced_code[QUERY_KBDTAP_PRODUCED_MAX];
};


// --- QUERY_PROCMAP records -------------------------------------------

#define QUERY_PROCMAP_IMAGE 1
#define QUERY_PROCMAP_HEAP  2
#define QUERY_PROCMAP_STACK 3
#define QUERY_PROCMAP_ANON  4 // SYS_MMAP, MAP_ANONYMOUS
#define QUERY_PROCMAP_FILE  5 // SYS_MMAP, file-backed
// A DEVICE's register file (SYS_DEV_MAP_BAR). Named rather than folded
// into ANON because it is the one mapping in a process that is not
// memory at all: reading it touches hardware, and a reader counting a
// process's anonymous pages would be counting a BAR.
#define QUERY_PROCMAP_MMIO  6
// A claimed device's DMA buffer (SYS_DEV_DMA_ALLOC). Ordinary memory,
// unlike MMIO -- but pinned, physically contiguous and reachable by the
// device, so it is not anonymous either.
#define QUERY_PROCMAP_DMA   7
#define QUERY_PROCMAP_LOADER 8 // /lib/ld-toy.so, in a dynamic program

struct query_procmap {
    uint64_t pid;
    uint64_t kind;     // QUERY_PROCMAP_*
    uint64_t base;     // first virtual address
    uint64_t bytes;    // the reservation's span, not residency
    uint64_t prot;     // SYS_PROT_* for the mmap kinds, else 0
    uint64_t file_off; // QUERY_PROCMAP_FILE only
    char     path[64]; // likewise; FS_PATH_MAX's 64, not the field-name 48
};


// --- QUERY_ACPI / QUERY_ACPI_TABLE / QUERY_CPUS records ---------------

// EVERY FIELD IS u64 because every NAMED field must be (api/query.h),
// and a struct where some fields are addressable by name and others
// are not is a distinction nobody can see from `config get acpi.<tab>`.
struct query_acpi {
    uint64_t flags;          // ACPI_F_* (kernel/acpi.h) -- the kernel-side names
    uint64_t rsdp_source;    // ACPI_RSDP_*: 0 none, 1 multiboot2 tag, 2 BIOS scan
    uint64_t rsdp_revision;  // 0 for ACPI 1.0, 2 for 2.0+
    uint64_t table_count;
    uint64_t rsdt_phys;      // the RSDT or XSDT actually walked
    uint64_t dsdt_phys;
    uint64_t pm1a_cnt;       // I/O ports; 0 on a hardware-reduced platform
    uint64_t pm1b_cnt;
    uint64_t smi_cmd;
    uint64_t acpi_enable;    // the byte written to smi_cmd to enter ACPI mode
    uint64_t slp_typ_a;      // from `_S5_`; meaningless unless the S5 flag is set
    uint64_t slp_typ_b;
    uint64_t reset_space;    // 0 system memory, 1 system I/O
    uint64_t reset_addr;
    uint64_t reset_value;
    uint64_t sleep_control_space;
    uint64_t sleep_control_addr;
    uint64_t lapic_phys;
    uint64_t ioapic_count;
    uint64_t cpu_count;
    uint64_t sci_int;        // the SCI's line, from the FADT
    uint64_t pwrbtn_presses; // power-button presses taken since boot
    // The AML interpreter (uACPI; off with `acpi=noaml`): kernel/acpi.h's
    // enum acpi_uacpi_state -- 0 off, 1 loading, 2 ready, 3 failed.
    uint64_t uacpi_state;
    uint64_t uacpi_nodes;    // namespace nodes once ready
    uint64_t uacpi_devices;  // of which Devices
    uint64_t uacpi_load_us;  // initialize + load + namespace init
    int64_t  uacpi_status;   // uACPI's status code for a failed step
    char     uacpi_failed_at[16]; // the step that failed, NUL-terminated
};

_Static_assert(sizeof(struct query_acpi) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

struct query_acpi_ec {
    uint64_t via;            // 0 none, 1 the ECDT, 2 the device's _CRS
    uint64_t events;         // 0 off, 1 on, 2 turned off by a storm
    uint64_t cmd, data;      // the command/status port, the data port
    int64_t  gpe;            // -1: none known
    uint64_t transactions;   // RD_EC/WR_EC/QR_EC started
    uint64_t timeouts;       // waits that ran out (each fails its access)
    uint64_t flushed;        // stale output bytes read away
    uint64_t naps;           // waits past the 1 ms spin that parked
    uint64_t longest_wait_ns;
    uint64_t gpes;           // the EC's GPE taken
    uint64_t queries;        // events answered with a _Qxx
    uint64_t last_query;     // the last event's number
    uint64_t distinct;       // how many different numbers were seen
    char     path[48];       // the EC device's namespace path, NUL-terminated
};

_Static_assert(sizeof(struct query_acpi_ec) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

#define QUERY_POWER_AC_PRESENT    (1u << 0)
#define QUERY_POWER_AC_ONLINE     (1u << 1)
#define QUERY_POWER_BATTERY       (1u << 2) // a battery is in
#define QUERY_POWER_ON_BATTERY    (1u << 3) // running from it
#define QUERY_POWER_LID_PRESENT   (1u << 4)
#define QUERY_POWER_LID_OPEN      (1u << 5)
#define QUERY_POWER_SHUTDOWN_SENT (1u << 6) // the critical charge asked init to shut down

struct query_power {
    uint64_t generation;
    uint64_t flags;          // QUERY_POWER_*
    uint64_t lid_changes;    // open/close changes since boot
    uint64_t notifies;       // Notify()s the supplies took
    uint64_t polls;          // readings the timer took
    uint64_t critical_pct;   // the charge the kernel shuts down at
};

#define QUERY_POWER_UNKNOWN UINT64_MAX
#define QUERY_SUPPLY_MAINS   1
#define QUERY_SUPPLY_BATTERY 2
#define QUERY_SUPPLY_PRESENT     (1u << 0)
#define QUERY_SUPPLY_ONLINE      (1u << 1) // mains: plugged in
#define QUERY_SUPPLY_DISCHARGING (1u << 2)
#define QUERY_SUPPLY_CHARGING    (1u << 3)
#define QUERY_SUPPLY_CRITICAL    (1u << 4) // the firmware's own critical bit
#define QUERY_SUPPLY_MAH         (1u << 5) // counted in mAh by the firmware, converted

struct query_power_supply {
    uint64_t type;           // QUERY_SUPPLY_MAINS / _BATTERY
    uint64_t flags;          // QUERY_SUPPLY_*
    int64_t  percent;        // of the last full charge, 0..100; -1 unknown
    // QUERY_POWER_UNKNOWN where the firmware does not say:
    uint64_t design_mwh, full_mwh, now_mwh;
    uint64_t rate_mw;        // drawn or charged at, by the state bits
    uint64_t mv, cycles;
    char     name[8];        // the device's own, e.g. "BAT0"; NUL-terminated
    char     model[32], serial[32], kind[32], maker[32];
};

_Static_assert(sizeof(struct query_power_supply) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// --- QUERY_THERMAL --------------------------------------------------------
// Millidegrees Celsius, Linux's sysfs unit; QUERY_THERMAL_NONE where the
// sensor or the firmware gives no such number.
#define QUERY_THERMAL_NONE INT64_MIN
#define QUERY_THERMAL_ZONE        1   // an ACPI thermal zone
#define QUERY_THERMAL_CPU_PACKAGE 2   // the package sensor (coretemp's "Package id")
#define QUERY_THERMAL_CPU_CORE    3   // one core's sensor
#define QUERY_THERMAL_VALID     (1u << 0)  // temp_mc is a reading, not NONE
#define QUERY_THERMAL_PASSIVE   (1u << 1)  // passive cooling is slowing the CPUs (perf_pct < 100)
#define QUERY_THERMAL_APPLIED   (1u << 2)  // ...and the limit reached the hardware
#define QUERY_THERMAL_CRITICAL  (1u << 3)  // at or over its critical trip
#define QUERY_THERMAL_SHUTDOWN  (1u << 4)  // the critical trip asked init to shut down
#define QUERY_THERMAL_HOT_SOON  (1u << 5)  // within QUERY_THERMAL_WARN_MC of critical

#define QUERY_THERMAL_WARN_MC 5000         // the desktop's "too hot" margin

struct query_thermal {
    uint64_t kind;           // QUERY_THERMAL_ZONE / _CPU_PACKAGE / _CPU_CORE
    uint64_t flags;          // QUERY_THERMAL_*
    int64_t  temp_mc;
    int64_t  max_mc;         // the highest reading since boot
    int64_t  critical_mc;    // _CRT, or the CPU's TjMax for a CPU sensor
    int64_t  hot_mc;         // _HOT
    int64_t  passive_mc;     // _PSV: where passive cooling starts
    uint64_t perf_pct;       // passive cooling's limit on the CPUs, 1..100 (100: not slowed)
    uint64_t cpu;            // _CPU_CORE: the core's number in its package
    uint64_t readings;       // how many times it was read
    uint64_t notifies;       // the firmware's Notify()s (a zone)
    uint64_t generation;     // moves with every change to this record
    char     name[16];       // "THRM", "Package", "Core 0"
    char     path[48];       // a zone's full path, e.g. \_TZ_.THRM; "" for a CPU sensor
    char     why[48];        // why passive cooling cannot reach the hardware, or ""
};

_Static_assert(sizeof(struct query_thermal) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// --- QUERY_ACPI_WAKE ------------------------------------------------------
#define QUERY_WAKE_ARMED_S5  (1u << 0) // enabled for wake: armed at power-off when it wakes from S5
#define QUERY_WAKE_GPE_BLOCK (1u << 1) // the GPE is a block device's (ACPI0006), not \_GPE's
#define QUERY_WAKE_UNREAD    (1u << 2) // _PRW did not evaluate to a usable package

struct query_acpi_wake {
    uint64_t flags;          // QUERY_WAKE_*
    uint64_t gpe;            // the event's index in its block
    uint64_t sleep_state;    // the deepest state it wakes from: 3 = S3, 5 = soft off
    char     hid[16];        // its _HID, "" when it has none
    char     path[64];       // e.g. \_SB_.PCI0.XHC_
};

_Static_assert(sizeof(struct query_acpi_wake) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

struct query_acpi_table {
    uint64_t address;
    uint64_t length;
    uint64_t revision;
    // NUL-terminated here, unlike in the table itself, where all three
    // are fixed-width and a full-length value has no terminator.
    char     signature[8];
    char     oem_id[8];
    char     oem_table_id[12];
};

#define QUERY_DISPLAY_F_EDID    (1u << 0) // the monitor answered a parseable EDID
#define QUERY_DISPLAY_F_DIGITAL (1u << 1) // its input is digital
#define QUERY_DISPLAY_F_OFF     (1u << 2) // the screen is off for now (SYS_DISPLAY_POWER)
#define QUERY_DISPLAY_F_NOT_KEPT (1u << 3) // a mode set here is not back at the next boot
// The one caps bit ring 3 decides on: the driver can set a mode after
// boot (kernel/display.h's DISPLAY_CAP_MODESET, asserted equal there).
#define QUERY_DISPLAY_CAP_MODESET (1u << 4)
#define QUERY_DISPLAY_NAME_MAX 16

struct query_display {
    uint64_t width, height;    // the mode on screen now
    uint64_t bpp, pitch;
    uint64_t caps;             // DISPLAY_CAP_* (kernel/display.h)
    uint64_t scanouts;
    uint64_t flags;            // QUERY_DISPLAY_F_*
    uint64_t native_width, native_height;   // EDID's preferred timing, 0 without one
    uint64_t pixel_khz;        // its pixel clock
    uint64_t refresh_mhz;      // its refresh, in millihertz
    uint64_t width_mm, height_mm;           // the image size that timing describes
    char     driver[QUERY_DISPLAY_NAME_MAX]; // "intel-display"
    char     panel[QUERY_DISPLAY_NAME_MAX];  // the EDID monitor name, or ""
    char     vendor[4];                      // the PNP id's three letters
    uint64_t now_mhz;          // the refresh of the mode on screen, in millihertz; 0 unknown
    uint64_t own_width, own_height;   // the desktop's size, also while a game's mode is on screen
};

struct query_cpu {
    uint64_t acpi_id;
    uint64_t apic_id;
    uint64_t flags;   // QUERY_CPU_*
};

// A MADT entry's state. Firmware lists more processors than exist -- the
// Lenovo's lists eight for four threads -- and marks the spares neither
// enabled nor online-capable; a reader counting CPUs skips those.
#define QUERY_CPU_ENABLED        (1u << 0) // usable now
#define QUERY_CPU_ONLINE_CAPABLE (1u << 1) // ...or could be brought up later
#define QUERY_CPU_X2APIC         (1u << 2) // from a type-9 entry, not type 0
#define QUERY_CPU_ONLINE         (1u << 3) // the kernel started it (the BSP always is)
#define QUERY_CPU_SCHEDULING     (1u << 4) // it runs processes (the BSP always; an AP under smp=run)

// --- QUERY_CRASH record -------------------------------------------------

#define QUERY_CRASH_PROGRAM_MAX 64
#define QUERY_CRASH_FAULT_MAX   40
#define QUERY_CRASH_REPORT_MAX  80
// The process had set PR_SET_DUMPABLE 0 (SYS_PRCTL): noted, but no file
// was written and the desktop raises no card for it -- a test child
// faulting on purpose.
#define QUERY_CRASH_QUIET 1u

struct query_crash {
    uint32_t seq;          // 1 for this boot's first crash, then on
    int32_t  pid;
    uint64_t uptime_ns;    // when it faulted
    uint64_t rip;
    uint64_t cr2;          // page faults; 0 otherwise
    uint32_t vector;
    uint32_t error_code;
    uint32_t flags;        // QUERY_CRASH_QUIET
    char program[QUERY_CRASH_PROGRAM_MAX];   // its executable's path
    char fault[QUERY_CRASH_FAULT_MAX];       // "Page fault", "Stack overflow"
    char report[QUERY_CRASH_REPORT_MAX];     // /var/crash/<prog>-<pid>.crash, or ""
};

_Static_assert(sizeof(struct query_crash) <= 256,
               "a query record must fit QUERY_RECORD_MAX -- see api/query.h");

// --- QUERY_PROCLIMITS record --------------------------------------------

struct query_proclimits {
    uint64_t max_procs;   // processes and threads that may exist at once
    uint64_t pid_max;     // pids run 1 .. pid_max - 1
    uint64_t live;        // existing now, not counting zombies
};

// --- QUERY_SMBIOS record ------------------------------------------------

// Every string "" where the firmware gave none or gave a placeholder
// ("To be filled by O.E.M.", "System Product Name", ...), so a caller can
// test for empty rather than learn every vendor's filler.
// Exactly QUERY_RECORD_MAX (256) bytes, which is why the fields are the
// sizes they are and the board (type 2) is not carried.
struct query_smbios {
    uint64_t found;          // 1 if an entry point was found and parsed
    uint64_t major, minor;   // the SMBIOS version, 2.x or 3.x
    char sys_vendor[48];     // type 1: "ASUSTeK COMPUTER INC."
    char product[48];        // type 1: "UX305FA"
    char sys_version[24];    // type 1: the model's revision
    char family[32];         // type 1 (2.4+): "ZenBook"
    char bios_vendor[32];    // type 0
    char bios_version[32];   // type 0
    char bios_date[16];      // type 0: "MM/DD/YYYY", as the firmware writes it
};

#endif // ABI_QUERY_ABI_H
