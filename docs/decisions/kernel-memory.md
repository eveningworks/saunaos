# Decisions: Kernel: memory

Physical and virtual memory, the heaps, shared memory, mmap, swap and protection.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## Kernel stacks are 16 KiB, guarded, and canaried -- and the syscall dispatcher is why they had to be

A `/bin/config` write from the ring-3 desktop panicked the machine with
a #GP on `iretq` in a process that had done nothing wrong. The chain
took a day to find and none of it was where the symptom pointed:

  * The spawned child's syscall path -- `SYS_SETTING` -> the setting's
    `apply` -> `etc_config` rewrite -> VFS -> TFS3 journal -> ATA --
    used more than its whole 8 KiB kernel stack. Measured with a
    canary-painted stack: **8192 of 8192**, i.e. it ran off the bottom.
  * `kstack[]` was the LAST member of `struct sched_process`, so past
    the bottom lay ~670 bytes of that slot's own fields and then the
    PREVIOUS slot's stack -- including the saved trapframe sitting at
    its top.
  * The overflow zeroed that trapframe. The victim was the window
    manager, which was resumed from it on the next switch and `iretq`'d
    into CS=0, RIP=0.

**The single biggest consumer was `syscall_dispatch()` itself: a 4832-byte
frame**, because it is one long if/else chain and GCC does not overlap
the message structs of branches that cannot run together. Nearly 5 KiB
gone on every syscall entry before any handler starts. That was found by
adding `-Wframe-larger-than` -- not by reading the code, which several
sessions had done.

Four changes, which together are what Linux and Windows both do:

**16 KiB stacks.** `THREAD_SIZE` on x86-64 Linux, and Windows' x64
kernel stack. Linux ran 8 KiB for years and raised it for the same
reason: depth here is many medium frames, not one big one.

**A guard page below each stack.** The stacks moved out of
`struct sched_process` into their own page-aligned array with an
unmapped page beneath each, so an overflow FAULTS. This is
`CONFIG_VMAP_STACK`; before 4.9 Linux had precisely this bug, stacks in
the direct map with the next task's data underneath. `paging_unmap_kernel_page()`
splits the 2 MiB identity mapping to do it, and must run after
`paging_enforce_wx()`, which rewrites every PDE.

**A double-fault handler on an IST.** Without it the guard page is worse
than useless: RSP lands on the guard, the push that would report the #PF
faults too, and the CPU triple-faults -- a silent reboot. `tss.ist[0]`
existed as a field and had never been populated. This is the only gate
that needs one.

**A canary at each stack base**, checked on every switch
(Linux's `STACK_END_MAGIC` / `CONFIG_SCHED_STACK_END_CHECK`). It covers
what the guard page cannot: a frame big enough to STEP OVER the guard
and land in the neighbour anyway.

Plus the preventive half: `-Wframe-larger-than=1024` for `kernel/`
(2048 for `apps/`, which runs on the kernel context's own stack rather
than a per-process one).

**`syscall_dispatch()`'s 4832 bytes turned out to be ONE local, and the
obvious suspects were all wrong.** It was waived by name at first, with
the extraction scheduled; when that was done the cause was a 4 KiB
`unsigned char rbuf[SYS_GETRANDOM_MAX]` in the getrandom branch. Every
other local in the function -- a dozen message structs, four separate
KiB-sized bounce buffers -- overlapped in its shadow, so extracting them
first changed the total **by nothing at all**, twice. `-fstack-usage`
answered it in one command after two rounds of reasoning about which
struct was biggest.

The lesson generalises past this function: **a frame is not the sum of
what you can see; ask the compiler.** GCC overlaps locals whose live
ranges are disjoint and refuses to once an address escapes, and which is
which is not visible by reading. The dispatcher is ~864 bytes now, the
KiB-sized branches are `noinline` handlers that pay for themselves only
when they run, and their bounce buffers come from the heap. Measured end
to end, the deepest path in the kernel (a setting write through the TFS3
journal to ATA) went from **8680 bytes to 4456** -- from 53% of a kernel
stack to 27%.

**Dynamic growth was considered and rejected**, and no mainstream kernel
does it: growing on demand means taking a fault with no usable stack, so
every kernel path must tolerate a fault at any push. Linux stacks are
fixed; a 2024 dynamic-kernel-stacks RFC is not merged. Windows' one
escape hatch is `KeExpandKernelStackAndCallout()`, where a driver
explicitly runs one callout on a temporarily bigger stack. Growth also
hides depth problems rather than surfacing them, and surfacing them is
what the frame check and the canary are for.

Two things the reporting needed, both found by running the control
(shrink back to 8 KiB and re-run the original repro):

  * **The panic's stack scan faulted inside the panic handler**, because
    an overflow leaves RSP on an unmapped page and the existing
    plausibility check only rejected wild values. It checks each page is
    present now.
  * **The scan starts from the stack's BASE after an overflow**, not
    from RSP. RSP is on the guard page, so scanning from it yields
    nothing -- and the call chain that got too deep is the entire
    actionable content. It now prints `resolve -> tfs3_size ->
    read_inode -> atac_read`, which names the path to shorten.

**The legacy loader had its own stack, and fixing only the scheduler's
left the bug reachable from the likeliest place to hit it.**
`process.c`'s `g_legacy_kstack` was a bare 8 KiB array with a comment
claiming it was "sized to match the scheduler's own per-process
kstacks" -- true when written, false the moment those changed. `run` and
`config set` typed at the physical shell go through THAT path, so
`config set cursor_size normal` double-faulted the kernel on committed
`HEAD`, with the panic itself faulting on the way out. Both owners share
`kernel/include/kernel/kstack.h` now, which exists precisely so the next size or policy
change cannot apply to one and not the other. **When a comment asserts
two things are the same size, check whether anything enforces it.**

**Measuring the high-water mark: scan UP from the base, not down from
the top.** The obvious cheap version walks down from the known peak and
stops at the first poison byte, touching only what is new. It is wrong,
and wrong quietly: real stack data contains `0xAA` bytes, so it stops at
the first coincidental one. Measured -- a path that genuinely used 8680
bytes reported **184**, exactly one trapframe, because byte 185 happened
to be `0xAA`. Linux's `stack_not_used()` scans from the bottom for the
same reason. The known peak bounds the walk instead, so it shortens as
the peak grows.

**And attribute only the syscall that GREW the mark.** The peak is a
property of the stack, so recording it at every syscall exit credits
every later call with the deepest one's number -- `write` looked as
expensive as the setting write that really did it. `kstack syscalls`
now reports the one syscall that pushed the water line down: for the
overflow above, `#34` (`SYS_SETTING`) at 8680 bytes and nothing else.

## The physical map is the identity map, extended -- not Linux's higher-half direct map

Planned 2026-09-02, before any of the ">4 GiB" work is built, because
the obvious answer is the wrong one here. Linux keeps a linear map of
all RAM at `0xffff888000000000` and converts with `__va`/`__pa`; the
offset exists to free the low addresses for user space, and every
kernel that copied the layout inherited the conversion at every
physical access. SaunaOS's user space is not in the low range -- the
ring-3 map (`uaddr.h`) starts hundreds of GiB up -- so the only reason
for the offset does not apply, and a linear map at offset ZERO is the
existing identity map made longer.

What the audit found is that physical == virtual is load-bearing in
about 180 places, none of them accidental: the kernel heap is a frame
cast to a pointer, every DMA ring is programmed with the address it is
reached by, the user-copy helpers dereference the frame they walked to
(which is what makes SMAP absolute here), and KASLR's relocation skips
the P2 entries because identity entries do not depend on where the
table lives. A higher-half map would convert all of it for no property
this kernel needs.

The cost accepted: the map is bounded by the first user region, so a
machine with more RAM than that cannot use it all -- a limit no
hardware this project will run on approaches. And frames above 4 GiB
are handed out by ZONE, with every existing caller on `DMA32`, because
the ATA PRD and AC97 BDL registers are 32-bit by specification and a
missed caller is a silent DMA into the wrong 4 GiB.

**Built 2026-09-02, with one exception the plan had not seen: MMIO.**
The extension itself went as planned -- 2 MiB slots only, because
QEMU's default CPU has no 1 GiB pages and a path the gate never runs
is not worth a second path; page directories from `DMA32`; the high
zone managed at 2 MiB granules so a managed frame is always a mapped
one; every walker in `paging.c` descending from the boot PDPT instead
of indexing a 2048-entry array. What the plan got wrong was that a
64-bit BAR could be identity-mapped: on an 8 GiB machine SeaBIOS puts
the PCI 64-bit window at 768 GiB, which is INSIDE the ring-3 half, and
no identity mapping of it can exist. So `paging_map_device()` is
`ioremap` after all -- a window above 4 GiB gets a virtual slot in the
top 32 GiB of PML4[0] (`UADDR_KDEV_BASE`), uncached, and the driver
keeps the pointer. Below 4 GiB it still returns the physical address,
write-back as before; retyping those is the separate change
`docs/decisions/drivers.md` describes.

**Every CPU-only consumer moved on the same day.** User stacks, the
stack and heap fault-ins, mmap's anonymous and file-backed pages, ELF
images, the compositor's window buffers, and page tables -- which the
plan had not listed, and which are reached through the identity map
like anything else, so there was never a reason for them to be low.
What stays `DMA32` is what a device reads, plus the page directories
that CREATE the high map: those cannot live in the memory they are
about to map.

**Its one hole is virtual page 0 (2026-12-06).** Linux's offset has a
side effect the identity map lacked: kernel address 0 is unmapped, so a
NULL dereference faults. Here it read or wrote the real-mode IVT
instead -- and the first boot with page 0 gone found one doing exactly
that (`mouse_get_state()` writing through a NULL `buttons` on every
cursor-plane move). `kernel.c` unmaps it once the RSDP search, its last
reader, is done; firmware AML that names the BIOS data area reaches it
through `paging_low_alias()`, a write-back alias of the first 2 MiB --
not the uncached device arena, since two cache types over one frame are
undefined. The rest of the low MiB stays mapped: the SMP trampoline and
the VGA text buffer are reached through it.

## Swap picks its victims by walking FORWARD, and builds no reverse map

Every real system that swaps can answer "which page tables point at this
frame?". Linux builds `anon_vma` chains for it; Windows NT has the PFN
database and prototype PTEs. SaunaOS deliberately answers a different
question instead, and it is worth recording why, because the missing
structure looks like an omission.

**A reverse map exists to disambiguate.** It is needed when one frame
can be referenced by many PTEs, which is what `fork()`, copy-on-write
and `MAP_SHARED` create. SaunaOS has none of the three: there is no
`fork()`, no COW, and no shared anonymous memory. So a swappable page
has exactly ONE page table entry, and the reclaimer can pick a process,
walk its page tables forward, and take pages -- it never has to start
from a frame.

**The candidate rule was already in the tree, under another name.** A
page may be evicted iff its PTE is present, OWNED (not `PAGE_BORROWED`)
and pointing at a frame pmm manages. `PAGE_BORROWED` means "this address
space does not own this frame", and every mapping that must never be
evicted is borrowed for exactly the reason that disqualifies it: the
sound ring is a live DMA target, window buffers are contiguous runs a
per-page evictor cannot break up, the shared font is kernel image, the
compositor's poison page is many PTEs onto one frame, and shm and the
`/lib` image cache are shared between processes. That alignment is not
luck -- it falls out of `PAGE_BORROWED`'s own rule, "who calls
`pmm_free_frame()` for this frame?" -- but it is load-bearing, so
`vmm_set_swap_entry()` is the single place that applies it.

**One mapping escapes the bit**, and a reclaimer has to exclude it
separately: `win_syscalls.c` maps the raw framebuffer into a legacy GUI
client as OWNED, not borrowed. It is harmless today only because
framebuffer frames are unmanaged, so freeing one is a no-op. Hence the
"and managed" half of the rule.

**What this costs, stated plainly:** a future `fork()` or `MAP_SHARED`
invalidates the premise, and reclaim would have to stop until there is a
per-frame refcount -- which is the same prerequisite `fork()` already
carries on the roadmap, so the two arrive together or not at all. The
alternative was to build rmap first, for a machine with nothing to
disambiguate, and carry it unexercised until fork lands.

*Fork landed on 2026-09-11 with that refcount, and the premise was
kept rather than replaced: `vmm_set_swap_entry()` refuses a frame with
more than one owner. A shared frame is simply not a candidate, which
is what a machine with no reverse map can honestly say; the rmap is
still deferred, now until page-out is real and a forked shell's pages
are what it wants to evict (see "fork shares frames..." below).*

See `docs/design/swap-design.md` for the staged plan this belongs to.

## An ANY allocation stops at a DMA32 floor rather than draining it

Built 2026-09-02, with stage 3 of ">4 GiB", because moving user pages
to `PMM_ZONE_ANY` created a failure the zones existed to prevent.

`ANY` prefers the high zone and falls back into DMA32 when it is empty.
On an 8 GiB machine that fallback effectively never runs. On a 5 GiB
one it runs constantly: a gigabyte of high memory goes quickly, and
after that every user page, page table and window buffer comes out of
the zone a 32-bit DMA engine can reach. The first driver to want a
descriptor ring is then refused while `meminfo` reports gigabytes free
-- a failure that reads as a driver bug and is an allocator policy
mistake.

The obvious answer is to do nothing and let it happen, on the grounds
that the machines this runs on have plenty of high memory. That is true
of the 8 GiB laptop and of the QEMU guests, and it is exactly the
reasoning that makes the bug arrive on the machine nobody tested.

So the fallback keeps a floor: a sixteenth of DMA32, clamped to
[16 MiB, 128 MiB] and never more than half the zone. A fraction rather
than a constant because the devices needing low memory scale with the
machine. Zero when there is no high zone at all, since a floor there
would only lose memory with nothing to fall back FROM. A caller that
NAMES `DMA32` ignores it entirely -- the floor exists to keep memory
FOR those callers, so applying it to them would be backwards.

This is Linux's `lowmem_reserve_ratio`, simplified. Linux computes a
per-zone reserve from the size of the zones ABOVE it, because it has
several and the fallback order is long; SaunaOS has two, so the
arithmetic collapses to one number. Windows does not need an equivalent:
its PFN database is flat and a driver asks for below-4GB memory
explicitly through `MmAllocateContiguousMemorySpecifyCache`, which is
the same bargain reached from the other side.

The value is SETTABLE (`pmm_set_dma32_reserve_frames()`), and since
2026-11-30 a runtime tunable, `kernel.dma32_reserve_kb` -- KiB rather
than Linux's ratio, because the clamp means a ratio set is not the floor
you get, and a figure in KiB reads back as `meminfo`'s row. `auto` puts
the policy back; nothing persists, so a wrong floor dies with the boot.
With no high zone only 0 is accepted, for the reason the policy is 0.
The user reserve got the same knob, `kernel.min_free_kb`. Settable is
also what makes the refusal testable: enforcement only fires when the fallback
runs, and a machine with a high zone almost never runs it. The `mm`
KTEST jams the floor to four frames below what is free and requires the
next `ANY` request to be refused while the same request naming `DMA32`
succeeds. That check runs on the ORDINARY 256 MiB boot and skips at
8 GiB -- the inverse of every other check in this milestone.

## Contiguous memory: linear bitmap scan, not a buddy allocator

`pmm_alloc_contiguous()` (`kernel/mm/pmm.c`) finds a run of N
physically contiguous free frames by linearly scanning the same
one-bit-per-frame bitmap `pmm_alloc_frame()` already uses, rather than
reserving a dedicated always-contiguous region at boot, or replacing
the bitmap with a fundamentally different structure (a buddy/
segregated-free-list allocator, the standard answer to "finding
contiguous runs gets slow/fragmented"). A buddy allocator would win if
this got called often against a heavily fragmented pool -- it finds
and frees power-of-two-sized runs without a linear scan -- but nothing
in this kernel calls `pmm_alloc_contiguous()` on a hot path: today it
only exists for a future NIC driver to set up its descriptor ring once
at init, and no allocator changed size class, hot/cold split, or
scan strategy in a way this could regress. Replacing the whole
allocator to solve a fragmentation problem no code in this kernel has
actually hit yet was judged premature; it's flagged in
`docs/roadmap/roadmap.md` as the fix if that ever changes, not built now. See
`pmm.h`'s top comment and the commit for build 410 for the
full writeup, including `pmm_selftest()`'s boot-time verification
(no consumer exists yet to exercise these functions any other way).

## Kernel heap: coalesces by real address adjacency, not list order

`kmalloc()`/`kfree()` (`kernel/lib/heap_core.c`, with the kernel's half
of the platform hooks in `kernel/mm/heap_os.c`) grow the heap by calling
`pmm_alloc_contiguous()` again whenever the free list can't satisfy a
request, appending the new region's block to the end of the list. That
means list order and physical-address order agree *within* a region,
but nothing guarantees the next `pmm_alloc_contiguous()` call returns
frames adjacent to the previous region -- the PMM's bitmap allocator
is free to hand back frames from anywhere. `kfree()`'s coalescing
(`try_merge_next()`) checks the real pointer arithmetic
(`(uint8_t *)(b + 1) + b->size == (uint8_t *)n`) before merging two
list-adjacent blocks, not just "these are next to each other in the
list" -- merging on list-order alone would corrupt the heap the first
time two separately-grown regions happened to sit list-adjacent but
not address-adjacent (freeing block A would silently absorb block B's
header into A's payload size, and a later allocation into that
"merged" space would write past the actual end of A's real memory).
See the commit that added it for the full design and what
`heap_selftest()` verifies.

## `kfree()`'s coalescing only checked the block being merged in, not the block being merged into

The heap allocator's backward-coalescing call was `if (b->prev)
try_merge_next(b->prev)` -- correct-looking, since `try_merge_next()`
already checks its *argument's* `next` pointer is free before merging.
The bug: it never checked whether `b->prev` *itself* was free. Freeing
a block whose list-previous neighbor was still allocated silently
folded the freed block's size into the still-in-use neighbor's `size`
field (since `try_merge_next(prev)` saw `prev->next` was now free and
merged it in), with no corresponding adjustment to `g_used_bytes`. A
later `kfree()` of that neighbor then subtracted more than was ever
added, underflowing the unsigned `g_used_bytes` counter. This existed
since the heap allocator was first written and went completely
undetected -- nothing ever displayed `heap_used_bytes()` until Task
Manager did, and it showed an impossible ~16 exabyte figure. Fixed
with a `b->prev->free` guard; `heap_selftest()` now explicitly asserts
`heap_used_bytes() == 0` after freeing everything, so this class of
regression is caught at every future boot instead of needing another
UI to happen to surface it. See the commit that added it
(the Task Manager bullet).

## A length that is not page-aligned makes munmap fail SILENTLY

`SYS_MUNMAP` takes a page-aligned length and refuses anything else. A
window's buffer is `w * h * 4`, which almost never is one -- 320x200x4
is 62.5 pages -- so when window memory moved to the client, every unmap
of a replaced buffer was refused, the old mapping outlived its
replacement, and each resize leaked a buffer's worth of frames. Twelve
objects after three drags.

**What made it expensive is where it surfaced.** Not at the unmap, which
returned an error nobody read, but at the run's LARGEST allocation --
maximizing a window, the last check in `tools/tests/gui/uapp_test.py` -- because
that is where the leaked frames finally ran the guest out. Four
hypotheses were written and disproved before the leak was even
suspected: the kernel refusing (it was not), the extra syscall (it was
not), the two sides disagreeing about which buffer is the back one (they
were not), and the WM's lag heuristic (identical on both sides).

What found it was a COLUMN: `lswin`'s shm index, climbing on the branch
where it was reused on main. The general lesson is the one this repo
already states about probes -- an unread return value is not a
diagnostic, and the cheapest instrument is often the one that prints
state you can compare against a known-good build rather than one that
explains itself.

The paired mistake is worth keeping too: the fix rounded the length in
the allocator and not in the comparison that decides whether to
reallocate, so the sizes never matched and every present replaced the
buffer -- handing the app a freshly zeroed one each frame. Round in one
place or compare in the same units.

## A named shm object belongs to its creator, and PRIVATE is the default

`SYS_SHM_OPEN` had no access control at all -- its own comment said so:
"this system has no users, so any process may open any name". That
reasoning conflates two things. No USERS does not mean no isolation
between PROCESSES, and `lsshm` lists every name, so guessing was not
even required: any process could open `snd.<pid>` and write into another
program's audio ring.

An object now records its creator, who may grant others by pid
(`SYS_SHM_GRANT`). `SHM_PUBLIC` at creation opts out, for a BEACON --
the rendezvous every client has to be able to find.

**PRIVATE IS THE DEFAULT, and that is the load-bearing choice.** A
permission model added later cannot make existing callers private
retroactively; the sharing has to be the thing that is asked for. The
cost was paid immediately and is the evidence it was doing something:
every existing caller had to declare itself, and the one that was missed
-- the clipboard page, where the comment was added and the flag was not
-- broke every app's clipboard AND the terminal's copy, which is one
regression wearing two symptoms.

**WHEN THIS SYSTEM GAINED USERS none of it was wasted.** `pub` was the
degenerate case of a MODE (public 0666, private 0600), and the creator
gained a uid beside its pid: "An account's shared memory is a third
mode", below. The GRANT is the part POSIX has no equivalent
for: it is a capability naming ONE process, and it coexists with a mode
the way Linux has both file permissions and fd passing -- the mode is
the coarse policy, the grant the fine one.

The grant is by PID and a pid can be REUSED. The window is small -- a
grant lives only as long as the object, and an object dies with its
creator -- but a capability outliving its holder is what to look for if
this ever misbehaves.

## An account's shared memory is a third mode, not a public name behind a restart

Since users stage D one person's clipboard was the next person's: the
page was `SHM_PUBLIC`, made once per boot. Restarting clipboardd per
session, as fontd is, clears it between people -- but while a session
is on, ANY account's process (a telnet login) could still open the page
by name and read it live, because public means anyone. Every real
system keeps that out: Windows puts the clipboard in the session's
window station, X11 gates the display with an Xauthority cookie, and
Wayland's socket sits in the user's 0700 `XDG_RUNTIME_DIR`.

So shm has three modes now: the creator's (with grants), anyone's
(`SHM_PUBLIC`, a beacon), and the creator's ACCOUNT's (`SHM_USER`):
every process whose effective uid is the creator's, and root's. Root is
in the way root reads any file (remoted, which served the session as
root, now reaches the clipboard through the compositor). A sandboxed process still needs the
name in its unveil list, as for a public object, and making one is the
sandbox's PUBLISH.

**Not grants per paster.** clipboardd could `SYS_SHM_GRANT` each pid that
asks, and nothing would be opened by name at all; but a paste would
gain a round trip, every process that ever pasted would sit in a grant
table, and the page's whole point is that reading it costs no syscall.
The coarse rule (the account) is the right policy; the grant stays the
fine one.

**The page ends with its session.** clipboardd clears the page's magic
first, then the payload, then unlinks its objects and deletes the
pictures, as it stops -- and a client whose page lost its magic maps
the next one. A process that outlives the session is root's (remoted was, until
users stage E), so without the wipe it would keep reading the last
person's clipboard.
The stale mapping is left rather than unmapped: another thread of that
process may be reading it.

**The name is checked, not trusted.** Each sign-in and sign-out leaves
the name free for a moment, and another account could take it first. So
`SHM_USER` on an OPEN is a demand -- the object must be the caller's own
account's, or `EPERM` -- and every non-root client opens the page that
way. A root client cannot use "my account", so it checks who made the
page: `/bin/clipboardd`, started by init, as the account the page names.
And a daemon killed outright never clears the magic, so a client also
asks once a second, with `SHM_FROM` the pid the page records, whether the
name is still that daemon's: the kernel drops a dead creator's names.

**One name, for now.** Only one session holds the seat at a time, so the
page stays `clipboard`; concurrent sessions need a name per session
(Windows' `\Sessions\N`), which is on the roadmap.

## Stack canaries: `-mstack-protector-guard=global` and a fixed constant, not GCC's defaults

Milestone 2's stack-canary item (the commit that added it)
turns `-fstack-protector-strong` on for both `CFLAGS` and
`USERLAND_CFLAGS` (previously explicit `-fno-stack-protector` in both,
just a "not built yet" placeholder -- see this file's `docs/roadmap/roadmap.md`
excerpt for the original reasoning). Two things about the flags chosen
are worth knowing if this is ever revisited:

- **`-mstack-protector-guard=global`, not GCC's default `tls`.** The
  default reads the canary via `%fs:0x28` on x86-64 -- this kernel
  never sets up a per-CPU/per-thread FS/GS base at all (no `wrmsr` to
  `IA32_FS_BASE`/`GS_BASE`, no `swapgs`, confirmed by grep across
  `kernel/core/`), so the TLS-based default would dereference an
  unconfigured segment. `global` instead reads a plain
  `extern uintptr_t __stack_chk_guard` (`kernel/lib/stack_protector.c`
  for the kernel, `userland/libs/rt/stack_chk.c` for userland -- two separate
  symbols, two separate address spaces, no reason to share one).
  Building real TLS infrastructure just to use GCC's default guard
  would have been wildly disproportionate to what this milestone item
  actually needed.
- **The guard starts as a fixed compile-time constant and is REPLACED
  with a random one at boot.** It was constant-only at first, because
  this kernel had no entropy source at all; `krandom.h` exists now
  (see the entry below), and `stack_guard_randomize()` installs a
  random guard from it early in `kernel_main()`. The constant still
  protects everything before that point, so it is a fallback rather
  than a placeholder -- and it is KEPT, with a log line, if krandom
  reports no entropy, since a guard "randomized" from nothing is no
  stronger and only looks handled.

  Two details that are load-bearing rather than incidental: the install
  must happen directly in `kernel_main()` (changing the guard while an
  instrumented frame is live panics that frame on return -- the
  defence firing on innocent code), and the guard's low byte is forced
  to ZERO deliberately, as glibc does, so that the guard terminates a
  string-copy overflow instead of surviving one.
- **`__stack_chk_fail`, not a synthesized trap.** Neither the kernel
  nor userland implementation routes through `idt.c`'s existing fault
  dispatcher -- each is just a small, direct function GCC's generated
  epilogue calls on a mismatch. The kernel's prints a panic banner and
  falls into the same unconditional `cli; hlt` loop `idt.c`'s
  non-recoverable path already ends on (there's no "recoverable"
  case for a kernel-side canary trip -- nowhere to hand control back
  to). Userland's is even simpler: `SYS_WRITE` a message then
  `SYS_EXIT` with a distinct code (2) -- from the kernel's point of
  view that's just an ordinary process exit, no different from any
  other `run <name>` finishing, so nothing new was needed to "catch"
  it.
- **Verifying it actually works needs `noinline` on the test's overflow
  function.** `userland/tests/stack_smash_test.c`'s first version called an
  un-annotated `static void smash(void)` from `_start` -- at `-O2` GCC
  inlined it straight into `_start`, which moved the canary check to
  `_start`'s OWN epilogue, after `_start`'s later code (a "survived"
  message + `SYS_EXIT`) had already run and exited the process. The
  test printed "UNEXPECTEDLY SURVIVED" and exited normally with the
  canary silently corrupted underneath -- not because canaries don't
  work, but because the check was unreachable code by the time control
  got there (confirmed by disassembling `build/userland/stack_smash_test.o`
  and finding the compare-and-branch instructions positioned after the
  exit syscall). `__attribute__((noinline))` on `smash()` fixed it --
  a real, non-inlined function has its own `ret` and therefore its own
  canary check firing immediately on return, before `_start` ever
  reaches the "survived" path. Worth remembering for any future
  deliberate-crash test: inlining can silently move a compiler-inserted
  check somewhere your test's control flow never reaches.

Ring 3 moved to GCC's default guard on 2026-11-19: "Ring 3's canary is
GCC's default `%fs:0x28` guard, random per exec from `AT_RANDOM`" below.
The kernel keeps everything above.

## Ring 3's canary is GCC's default `%fs:0x28` guard, random per exec from `AT_RANDOM`

Picked 2026-11-19, once TLS existed in ring 3. Until then every program
compared against one compiled-in constant, `0x5A3CC5AA9900DEB1` in
`rt/stack_chk.c` -- the same in every process on every machine, so a
stack overflow's author knew the canary before writing the overflow.

**What real systems do.** Linux puts 16 random bytes on a new process's
stack and points `AT_RANDOM` at them; glibc's ld.so takes the canary
from them, zeroes its low byte (a string copy stops at it rather than
reading past it), stores it in the TCB at `%fs:0x28`, and
`pthread_create()` copies it into each new thread's TCB. musl does the
same and keeps a global `__stack_chk_guard` too. Windows' `/GS` keeps a
cookie per image, set by the CRT at startup.

**What SaunaOS does: musl's shape.**
- **Every process gets an auxv now** (it was a dynamic executable's
  alone), with `AT_RANDOM` and its 16 bytes from `krandom` above the
  argument strings, fresh per exec (`elf_build_argv_on_stack()`). A fork
  keeps its parent's canary, as on Linux.
- **The canary is in both places code reads it**: TCB word 5
  (`%fs:0x28`, `abi/ldso_api.h`'s `TCB_WORD_CANARY`) for code built with
  GCC's default guard -- the Makefile's `USERLAND_CFLAGS` and the cross
  compiler's specs now -- and `__stack_chk_guard` for the code that runs
  before `%fs` exists (`rt/` and ld-toy stay
  `-mstack-protector-guard=global`) and for programs built before the
  default changed. ld-toy seeds it in `ldso_seed_canary()`, called from
  its entry before `ldso_main()`; a program's `__rt_tls_init()` seeds it
  from the same bytes, so the two agree. Both are `no_stack_protector`:
  changing the guard under a live instrumented frame fails that frame's
  check.
- **`pthread_create()` copies the creating thread's `%fs:0x28`** into
  the new TCB, glibc's `THREAD_COPY_STACK_GUARD`.

Why not keep the global and only randomise it: the TLS guard is one
`%fs`-relative load where the global under `-fpie
-mno-direct-extern-access` is two (the GOT, then the value), and it is
what code built by anyone else's GCC for x86-64 reads.

## NX landed in userspace first, and the default mapper is the non-executable one

Milestone 2's "NX bit enforcement" and "W^X on kernel + userspace
mappings" roadmap items were done for the *userspace* half first
(`kernel/proc/elf.c`/`vmm.c`, `userland/libs/rt/link.ld`), deliberately not
touching `kernel/arch/x86_64/boot.asm`'s own flat 2MiB-huge-page
identity map, on the reasoning that process page tables get created
fresh per process anyway while the boot map is a boot-critical path.
The kernel half landed a milestone later and is its own entry below --
**the identity map is no longer RWX**, so don't take the ordering here
as a statement about today's state.

The default mapper (`vmm_map_user_page()`) was changed to be
non-executable by default rather than adding a parallel "safe" variant
-- every pre-existing call site (a process's stack, `SYS_SBRK` heap
growth, the GUI framebuffer, a window's pixel buffer) is data, never
code, so this is both the secure default and correct for all of them
with zero call-site changes; only `kernel/proc/elf.c` (needs real
per-segment control) and `kernel/proc/ring3_test.c` (its one
hand-assembled code page) call the explicit-flags variant instead. See
the commit that added it for the full mechanics and the QMP
verification (a purpose-built `userland/tests/nx_test.c` that jumps into a
non-executable data page and confirms the CPU actually faults --
`error_code=0x15` decodes to Present+User+Instruction-Fetch, not a
generic unmapped-page fault).

## Kernel W^X: NX on every huge PDE, one 4KiB split for `.text`, and CR0.WP

`paging_enforce_wx()` (`kernel/arch/x86_64/paging.c`, called from the
top of `kernel_main()`) rewrites the identity map boot.asm hands over.
It is deliberately NOT a general "make the map fine-grained" pass: all
2048 2MiB PDEs keep being huge pages and just get their NX bit set,
and only the slots holding something that must not be writable get
split down to 4KiB. That is one slot -- `.boot`/`.text`/`.rodata`/
`.eh_frame`/`.ktests` all fit inside the first 2MiB page -- so the
whole thing costs one 4KiB table out of `.bss` and needs no allocator,
which is why it can run before `pmm_init()` rather than after.

Two claims the previous entry made turned out not to hold, and both
are worth knowing before someone re-derives them:

- **`pmm.c` needed no changes.** The entry above predicted its
  frame reservation would have to become section-aware. It reserves
  `0.._kernel_end` as one blob and nothing here frees any of it, so
  section-awareness would only matter to a change that wants to hand
  parts of the image back, which this isn't.
- **The 2MiB granularity was never the obstacle.** The obstacle was
  believing the split had to happen in `boot.asm`'s 32-bit
  pre-long-mode code. Doing it in C afterwards is the same result with
  none of that risk, and it can read the linker symbols directly.

**Ring 3 is unaffected because user mappings never enter this map at
all**: `userland/libs/rt/link.ld` links at `0x8000000000`, i.e. PML4 index
1, while the identity map is everything under index 0. Every process's
PML4 shares entry 0 (`vmm_create_address_space()`), so the blanket NX
reaches every address space -- and touches no user page.

**CR0.WP is the half that is easy to omit and impossible to notice.**
With WP clear -- the state the CPU resets into, and what GRUB hands
over -- a supervisor write ignores the read/write bit entirely, so ring
0 can scribble over a `.text` mapping that reads as read-only in every
page table. NX needs no equivalent switch (EFER.NXE covers it), so the
failure mode is half-working protection whose page tables look
completely correct in a dump. The `paging` KTEST asserts the bit
separately for exactly this reason, and its positive control is the
demonstration: clearing that one line turns the CR0 check red and
leaves every page-table check green.

Verified live, not only by reading bits back: a one-byte write to
`__ktext_start` from `kernel_main()` produces `PANIC: Page fault`. That
probe is not committed -- a ring-0 fault ends the boot, so it cannot
live in a suite -- see the commit that added it for how to
reproduce it in two lines.

## The user stack's guard is an unmapped hole plus two rules, and the sbrk rule is the one that mattered

`kernel/include/kernel/uaddr.h` states the ring-3 address-space map
once -- heap base, heap limit, guard region, stack bottom and top --
and `sched_fork.c`'s spawn path, `elf_run.c`'s legacy loader,
`syscall.c`'s `SYS_SBRK` and `idt.c`'s fault report all read it. It used
to be two identical copies (`PROC_USTACK_*` and `ELF_RUN_STACK_*`) with
nothing keeping them equal, and the fault classifier would have been a
third.

**The guard region has no page-table representation, and does not need
one.** It is defined by being unmapped, which is what a page that was
never mapped already does. So a stack overflow ALREADY faulted before
any of this; nothing was added to make it fault. What the constants buy
is the two things a hole cannot do for itself:

- **`SYS_SBRK` is bounded against it.** This is the real defect the
  work found. The heap grows up from `0x8000100000` and the stack down
  from `0x8000200000`, about 1 MiB apart, and sbrk had no ceiling of
  any kind -- a large enough request mapped fresh pages straight over
  the live stack, one page at a time. Nothing faulted and nothing was
  logged; the process simply found its own locals changing underneath
  it. The check is written `inc > LIMIT - brk` rather than
  `brk + inc > LIMIT` because the sum overflows for a large enough
  increment and the comparison then passes.
- **The fault gets a NAME.** `uaddr_is_stack_guard(cr2)` in the ring-3
  branch of `isr_dispatch()` turns `Page fault / CR2=0x80001fc...` into
  `Stack overflow` plus the stack's range. Ring 0 is excluded
  deliberately: the kernel's own stacks are elsewhere, so a supervisor
  fault at that address is a wild pointer and mislabelling it would be
  worse than not labelling it.

One guard page does not catch a single frame LARGER than the guard
jumping clean over it -- the classic guard-page hole, which real
kernels close with a stack-probe ABI. `UADDR_GUARD_PAGES` is there to
be widened rather than have a second mechanism grow beside it.

**Both positive controls changed the design, and neither confirmed
what it was expected to.** Removing the sbrk bound left
`userland/tests/guard_test.c` entirely GREEN, because the test asked
for 1 GiB and the guest ran out of physical memory long before it ran
out of address space -- sbrk refused for the wrong reason and every
check passed. Asking for 2 MiB instead (just past the gap, trivially
allocatable) reddened the refusal checks, and writing through the
returned pointer was needed on top of that before the corruption became
visible at all: an alias costs nothing until somebody writes. And
`userland/tests/stackovf_test.c` first hung forever without faulting,
because GCC's accumulator form of tail-recursion elimination had turned
`return frame[0] + burn(depth + 1)` into a LOOP with one reused frame
at -O2. `volatile` on the frame does not prevent that; the call goes
through a `volatile` function pointer now, and the frame is read after
the call returns. `objdump -d` is what settled it, not reading the C.

## SMAP is absolute here because the kernel copies through its own identity map, not with STAC/CLAC

CR4.SMAP faults a supervisor access to a page whose mapping has U=1.
The standard answer is to bracket every deliberate kernel access to user
memory in `STAC`/`CLAC` -- which switches the protection OFF for exactly
the window a bug would use it in, and which requires getting every
window's extent right forever.

This kernel does not do that, and **sets EFLAGS.AC nowhere at all.**
`vmm_copy_from_user()`/`vmm_copy_to_user()`/`vmm_copy_string_from_user()`
walk the process's page tables to the physical frame and copy through
the kernel's OWN identity map -- a supervisor access to a supervisor
page, which SMAP does not police. That option exists because boot.asm
identity-maps the whole low 4 GiB; a kernel without a full physmap could
not choose it.

Three things follow, in descending order of how easy they are to
forget:

- **A raw `*(T *)user_ptr` in kernel code is now a page fault**, not a
  subtle bug. That is the point: the rule is enforced by the CPU rather
  than by review. All 23 sites that used to do it -- struct copy-outs,
  path strings, the `SYS_READ`/`SYS_WRITE` bulk buffers, `SYS_LISTDIR`'s
  per-entry writes, strace's argument strings -- go through the helpers.
- **The helpers subsume `vmm_validate_user_range()` where they replaced a
  validate-then-copy pair**, and close a TOCTOU gap in doing so: the walk
  and the copy are one operation per page, so there is no interval in
  which a checked mapping can change before it is used. The validator
  still stands alone where nothing is copied.
- **`paging_make_user_page()` is the live trap.** It adds U=1 to the
  KERNEL's own identity mapping of a page, which makes that page
  SMAP-protected against the kernel's ordinary access to it, at the
  address the kernel normally uses. Nothing calls it outside `paging.c`
  today; a future caller must go through the helpers or fault in code
  that looks innocent.

SMEP (ring 0 cannot execute a user page) needed no audit -- the kernel
never executes user pages -- and is the cheaper half by far.

**Both bits are absent on QEMU's default `qemu64` model**, so the
hardware path only runs under `--cpu max`. The KTESTs are written to
assert CR4 against CPUID rather than asserting the bits are on, so they
are meaningful under both models and can fail under either. What they
CANNOT show is enforcement: the helpers never touch a user mapping, so
they behave identically with SMAP on or off. That was proved separately
by putting one raw dereference back into `SYS_WIN_CREATE` (since
deleted) -- ring-0
`#PF`, `CR2` pointing at the client's stack, `error_code=0x1`, under
`--cpu max`, while the same build ran clean on `qemu64`.

## Heap debug mode is a runtime toggle, and `kfree()` tells the two block shapes apart by a magic that cannot be a pointer

Red-zones and use-after-free poisoning (`heap debug on`) could have been
a build flag -- `-DHEAP_DEBUG`, zero cost when off, no per-block
bookkeeping. They are a RUNTIME switch instead, for two reasons: the
mechanism is then reachable in a booted OS without producing a second
image, and one build exercises both states, so `make test` and CI cannot
silently cover only the half the Makefile happened to pick. This repo's
standing rule that a fallback nothing can reach is a guess applies to a
debug facility as much as to a driver path.

The cost is that blocks allocated before and after a toggle coexist, and
`kfree()` gets only a pointer. Its layouts are:

    off: [header][............ payload ............]
    on:  [header][span][MAGIC][ payload ][MAGIC][MAGIC]
                              ^-- what the caller holds

so it decides by reading the eight bytes immediately before the payload:
`HEAP_RZ_MAGIC` in a red-zoned block, the header's `prev` pointer in a
plain one. **That is sound rather than a heuristic, and the reason is
worth keeping**: every heap pointer is a canonical address with bits
63:48 clear -- the kernel map ends at 512 GiB and the ring-3 map sits
just above it -- while the magic's top 16 bits are `0xC0DE`, so no
`prev` can ever collide with it. (It used to say "fits in 32 bits",
which was true and narrower than the property; the heap lives above
4 GiB on a big machine now.) Break either fact -- a pointer with bits
63:48 set, or a magic whose top 16 bits are zero -- and the two cases
become indistinguishable on the freeing path, silently.

`prev` being the header's LAST field is load-bearing for the same
reason, which is why it carries a comment saying so.

Two smaller decisions inside it:

**A detected violation quarantines the block; it does not panic.** A
real kernel panics on a corrupt heap, and that is defensible -- but a
KTEST cannot then assert that detection works, so the mechanism would
only ever be proven by a manual crash. Reporting to the log and leaking
the block keeps it testable, and leaking is the right disposal anyway:
the block's metadata is exactly what proved untrustworthy, so returning
it to the free list hands the damage to the next allocation. Quarantined
bytes are counted in neither the used nor the free total, so those two
stop summing to `heap_total_bytes()` once any violation has happened --
stated in `heap.h` rather than left to be discovered.

**`kfree()`'s plain path checks the header, always, debug mode or not.**
An underflow of 1..8 bytes lands on the magic, which makes a red-zoned
block look plain -- and `kfree()` would then take its header from 16
bytes inside the real one and unlink whatever it found there. The guard
is a `HEAP_HDR_MAGIC` field sitting in four bytes of padding the
compiler was already inserting after `free`, so it costs nothing.

`heap_check()` exists because a use-after-free is otherwise only caught
by whatever allocation happens to reuse the block -- possibly a thousand
allocations later, in an unrelated subsystem, or never.

## The kernel's relocation table is placed after `.data`, and the image that is VERIFIED is not the image that ships

Kernel ASLR (`docs/roadmap/roadmap.md` M2) needs the kernel to know every
ABSOLUTE reference in its own image, so it can adjust them if the image
moves. `tools/gen/genrelocs.py` extracts those from a `ld --emit-relocs`
link and emits a table the kernel carries; `kernel/arch/x86_64/reloc.c`
applies it. That is Linux's `CONFIG_RELOCATABLE` shape -- a build-time
relocs tool, not a PIE link -- and it works here because the low 4 GiB
is identity-mapped, so VA == PA and only the ~7,300 absolute references
need help while the ~11,900 PC-relative ones survive a move untouched.

The obvious problem is circular: generating the table needs a linked
image, and linking the table in changes the image. **The fix is
placement, not a fixed point.** `kernel/arch/x86_64/linker.ld` puts `.krelocs` after
`.data` and before `.bss`, below every section that can contain a fixup
location -- so adding the table cannot move a single address the table
records, and pass 1's entries stay correct in the pass 2 image that
contains them. Moving it above `.data` instead makes exactly 8 entries
describe the image it displaced; `genrelocs.py --verify` reports that as
a same-size, different-content mismatch and names the cause.

It must also stay before `.bss`: `.bss` is NOBITS, so an allocated
section after it would force the file to materialise gfx's 13 MB back
buffer as real bytes on disk.

**The second decision cost a non-booting kernel to find.** The final
link also uses `--emit-relocs`, because `--verify` has to re-derive the
table from the FINAL image -- checking it against pass 1 would only
compare pass 1 to itself. But an image carrying its `.rela` sections is
2 MB larger and GRUB will not boot it: the symptom is a completely empty
serial log, with no kernel output at all, which reads like a code bug
and is a link one. So the build links `kernel.pass2.elf` with `-q`,
verifies THAT, and ships `objcopy --remove-section='.rela.*'` of it.
The verified artifact and the shipped artifact are deliberately
different files, differing only in sections that are never loaded.

A third, smaller trap in the same rule: `build/krelocs.c` is named as a
prerequisite of the kernel and marked `.PRECIOUS`, because make
otherwise classifies it as an intermediate file and DELETES it once the
`.o` is built -- after which the next build's `--verify` fails with a
FileNotFoundError on a path that looks obviously correct.

### What the table's tests can and cannot prove

`kernel_relocate(0)` runs on every boot, before `paging_enforce_wx()`
(the fixups write into `.text`, which that call makes read-only with
CR0.WP, after which every one of them is a ring-0 page fault). A delta
of zero patches nothing, so what it actually proves is that the table
describes ~7,300 real, mapped, writable words in this image.

`kernel_reloc_implausible()` checks that each entry points at a word
holding a reference into the image -- but only for the READ-ONLY part,
and that limit is the interesting half. A fixup in `.data` is a pointer
the kernel initialised and is then free to reassign, to a `kmalloc`'d
block or the framebuffer, so by the time a KTEST runs a healthy `.data`
entry routinely points outside the image. Checking it anyway reports a
working kernel as corrupt, which is how the function was first written.

The upper bound also carries a page of slack, because a relocation's
value is symbol + ADDEND: `pmm.c`'s `reserve_range(0, _kernel_end)`
constant-folds its page round-up into the relocation, so the image
genuinely contains one legitimate absolute reference to
`_kernel_end + 0xfff`. Exactly one entry needs it, which is why the
bound is a measured constant rather than a guess.

Since stage 3 landed, all of this runs against an image that HAS moved,
so the checks now offset every location by the delta -- reading the bare
link-time address reaches into the abandoned image, which is still
mapped and still holds pre-relocation values, so it does not fault. It
just answers questions about a kernel that is no longer running.

What no test inside a running kernel can do is prove the relocation
itself: it cannot move the image out from under itself. That claim is
carried by the whole suite passing on a randomized base instead --
every headless run picks a different one, so 175 KTESTs, the ring-3
diagnostics, the fault tests and the 13 GUI tools are collectively an
assertion that a relocated kernel works, across many bases rather than
one.

### CR3 *does* have to be repointed, for a reason that has nothing to do with mapping

Stage 2 concluded this step was unnecessary and was **wrong**, so the
reasoning is worth stating carefully rather than merely corrected.

The original argument was sound as far as it went: `boot.asm`'s
`p4_table`/`p3_table`/`p2_tables` identity-map the entire low 4 GiB, so
they already map wherever the image lands, and the old tables stay
reserved. Nothing about MAPPING requires a change.

What it missed is that `paging.c` reaches those tables by **linker
symbol** -- `extern uint64_t p2_tables[2048]`. After relocation that
symbol names the COPIED table, so `paging_enforce_wx()` and
`vmm_map_user_page()` write into a table the CPU is not walking. There
is no fault and no error: W^X simply never takes effect, and user
mappings land somewhere nobody reads.

So stage 3 repoints CR3 at the copied tables and rewrites the two
levels of internal pointers to match. The p2 entries need nothing --
they are pure identity mappings, whose values do not depend on where
the table itself lives. Every address in that code is computed as
`symbol + delta`, because it runs from the OLD image where the bare
symbols still name the old tables; writing through them would rewrite
the tables being abandoned and reload CR3 with the value it already
held, which looks exactly like a working call.

**The general lesson is about the test, not the code.** All six W^X
KTESTs stay GREEN with this step disabled, because they read
`p2_tables` through the same symbol `enforce_wx()` wrote -- test and
code agree with each other while the hardware walks something else
entirely. The check that catches it compares CR3 against the symbol,
i.e. asks the CPU rather than the program. When a subsystem is reached
through an indirection, at least one test has to bypass that
indirection, or the whole suite can be self-consistently wrong.

### Why a lower base is refused, and why delta zero cannot exercise the copy

The relocated base is always ABOVE the link base. `pmm.c` reserves the
old image and the new one as two SEPARATE ranges -- separate rather
than one span because on a randomized base the gap between them is most
of RAM -- and the abandoned image has to stay reserved because it is
still live: the CPU uses the GDT inside it until `gdt_init()` replaces
it. A base below the link address would put the old image above the new
one, outside anything the reservation covers, and hand those frames to
the allocator. Being above also makes the copy non-overlapping, so a
forward `k_memcpy` is correct.

`.bss` is COPIED rather than zeroed, which is what lets the caller
carry on: the relocated stack already holds the live frame byte for
byte, so adding the delta to `rsp` lands on the same position within it.

Delta zero is degenerate for the copy, which is why stage 2 could not
exercise it and did not pretend to: at zero the destination is the
source, so copying or zeroing `.bss` would wipe the live stack and the
page tables the CPU is currently walking.

### The base's entropy is bounded by RAM, and cannot come from the normal RNG

`krandom_init()` cannot be called this early. It harvests jitter by
spinning until `coarse_ticks()` changes, and the PIT is not initialised
yet -- so on a machine without RDSEED/RDRAND, which is QEMU's default
`qemu64` and therefore most test runs, it would spin forever. The base
gets its own minimal source instead: RDSEED, then RDRAND, then the
timestamp counter, and it REPORTS which one it got rather than letting
a reader assume the base is unpredictable.

The TSC fallback was measured rather than assumed, per the same rule
the entropy source itself was held to: five consecutive boots under TCG
produced five different bases.

The honest entropy figure is the number of candidate bases, not the
width of the random draw: 114 on a 256 MB guest, about 6.8 bits, which
matches the ~6.5 bits predicted when this was scoped. It is bounded by
RAM and by the image being ~14.5 MB in memory (gfx's 13 MB back buffer
in `.bss`), not by the random source. Linux's x86 physical KASLR gets
about 9 bits.

The relocation also cannot log -- `klog_write()` goes straight out the
serial port and `serial_init()` has not run -- so every decision it
makes is recorded in a global and printed by `kernel_main()` once it
can. And every one of those globals must be assigned BEFORE the copy,
because the copy is what carries them into the image that will actually
run; assigning after it writes only to the abandoned image, and the
running kernel would report a delta of zero while sitting at a
relocated address.

`nokaslr` on the GRUB command line turns it off -- the same spelling
Linux uses, and the recovery path if a machine turns out not to survive
being relocated.

## A user mapping records whether it OWNS its frame, in a spare PTE bit

`vmm_destroy_address_space()` walks a dying process's page tables and
frees every frame it finds. That is correct only while every mapping in
an address space owns its frame -- and that stopped being true the
moment anything was shared into a process.

**The bug this was found through.** Every ring-3 GUI client maps the
kernel's own glyph tables read-only at `WIN_FONT_VADDR` -- that is the
whole point of `WIN_REQ_FONT`, one instance of the font in memory
rather than a copy per client. Nothing unmapped them on exit. So an
exiting GUI client's teardown called `pmm_free_frame()` on pages of the
KERNEL IMAGE, putting them back in the physical allocator while the
kernel, the desktop and every other client were still reading them.

Measured on a fresh boot: opening and closing Calculator once returned
**four frames** of kernel `.rodata` to the allocator. A non-GUI process
returned zero, which is what identified the borrowed mapping rather
than process teardown generally as the cause.

**Why nobody had noticed, and this is the part worth carrying
elsewhere: an over-free shows up ONCE and then goes quiet.**
`pmm_free_frame()` only counts a frame that was marked used, so the
second client to exit finds the same font frames already free and
changes nothing at all. The first measurement of this looked like
`+4, +0, +0, +0` -- which reads as noise followed by a clean bill of
health, and was very nearly written off as exactly that. Any accounting
check for this class has to run on a fresh boot and believe only its
first cycle. Nothing broke visibly because a freed-but-still-mapped
frame is harmless right up until the allocator hands it out and
somebody writes to it.

**The fix: mappings state their ownership.** Bits 9-11 of a PTE are
ignored by the hardware and reserved for the OS; `PAGE_BORROWED` is one
of them. `vmm_map_user_borrowed()` sets it, and `destroy_pt()` unmaps
such a page without freeing the frame. The rule for a caller is a
single question -- *who calls `pmm_free_frame()` for this frame?* If the
answer is not "this address space's teardown", the mapping is borrowed.

Five call sites were, and each was a live over-free waiting for its
address space to die: the font (kernel image), the real framebuffer
(`WIN_FB_VADDR` and `SYS_GUI_INIT`'s `GUI_FB_VADDR`), a client window
buffer (the window server allocates it with `pmm_alloc_contiguous()`
and frees it in `destroy_window()`), another process's buffer shared
into the compositor, and the poison page -- which was the worst of
them, being ONE frame mapped at every page of a slot, so an owning
teardown would have freed the same permanent singleton dozens of times.

**Why a PTE bit and not a side table.** The teardown walk has the PTE
in hand and nothing else -- no VMA list, no `struct page`. A side table
would have to be kept in step with every map and unmap, which is the
same class of second-source-of-truth this repo keeps deleting. Linux
reaches the same answer from the other end: `vm_normal_page()` exists
precisely to ask whether a mapping has an owning `struct page` behind
it, and `VM_PFNMAP` marks the ones that do not.

**What this is NOT.** It is not refcounting, and it does not make a
frame shareable between two owners -- `PAGE_BORROWED` says "somebody
else frees this", not "count me". Copy-on-write and `MAP_SHARED` need a
real per-frame refcount in `pmm`, and that is `docs/roadmap/roadmap.md`'s
demand-paging milestone. This is the narrower fact that had to be true
first, and was not: an address space must not free what it does not
own. `tools/tests/sweep/frame_balance.py` is the standing check, and
`kernel/mm/uaccess_test.c` carries the pair of KTESTs -- an owned frame
comes back, a borrowed one does not -- that are each other's control.

## A killed process's address space is destroyed at KILL time, and needs its own entry point

`scheduler_kill()` marked the victim `SCHED_ZOMBIE` and
`scheduler_poll()` reaped it by marking the slot `SCHED_UNUSED`. Neither
freed any memory: `syscall_process_exit_cleanup()` ran only from
`sys_exit`, i.e. only when a process ended ITSELF. Every kill therefore
leaked the victim's whole address space -- ELF pages, stack, heap, any
window buffer -- plus its open fds, for the rest of the boot. Measured
at ~18 frames per kill, compounding, and reachable from the desktop
because Force Quit goes through `scheduler_kill()`.

**Why at kill and not at reap.** A zombie exists to hold an exit code
for whoever waits on it. Holding an entire address space as well buys
nothing -- nothing may run in it again -- so the memory should go at
death. That is also how Linux splits it: `exit_mm()` drops the `mm_struct`
when the task dies, while the `task_struct` lingers until it is reaped.
Waiting for the reap would also mean a process nobody ever waits on
holds its memory forever, which is the common case here: `gui spawn`
has no waiter at all.

**Why it could not reuse the exit path, which is the interesting part.**
`syscall_process_exit_cleanup()` switches CR3 to the kernel's address
space before destroying the tables, because freeing the frame CR3 still
points at is a use-after-free. That is free when the dying process is
the one running -- it is leaving anyway. It is WRONG when the caller is
somebody else: the window manager force-quitting a client is still
running in its own address space, and moving CR3 out from under it would
resume it somewhere else entirely. So `syscall_process_kill_cleanup()`
destroys the victim's tables and leaves CR3 alone, which is sound
precisely because they are not the live ones. It refuses loudly if
handed the caller's own address space -- leaking is survivable, pulling
CR3 out from under a running process is not.

**Ordering that matters.** The teardown runs AFTER
`win_server_client_gone()`, which unmaps this process's window buffers
from the compositor and clears the compositor role if this was the
desktop. Both of those reach into address spaces, so they have to happen
while this one still exists. `procs[slot].pml4_phys` is zeroed
immediately afterwards so nothing can follow it again.

Found by `tools/tests/sweep/frame_balance.py`, which is also the standing check:
free frames must return to baseline across a spawn/kill cycle as well as
a spawn/exit one. Its positive control is the original measurement --
reverting the fix takes the kill cycles from flat to -18 each.

## The audit compares page tables against the allocator, and only in the direction that is cheap

`meminfo audit` (`api/mm_audit.h`, walking with `vmm_audit_space()`)
walks every live process's page tables and asserts one invariant: **a
frame a live mapping points at must be one `pmm` considers handed out.**
A present mapping of a FREE frame is memory the allocator may give to
somebody else while the process is still reading and writing it.

**Why it exists.** Two bugs on 2026-08-18 were both exactly this, and
both were silent: an exiting GUI client returned pages of the kernel
image to the allocator (the font mapping it had never unmapped), and
`scheduler_kill()` freed nothing at all. Neither cost anything at the
moment it happened -- a freed-but-still-mapped frame behaves perfectly
until the allocator hands it out and somebody writes to it -- so nothing
in a 300-check GUI suite could see either. The invariant above is
checkable in one walk and would have caught both.

It does catch them, and that was verified rather than assumed: with the
`PAGE_BORROWED` fix reverted, closing one Calculator leaves the
still-running desktop holding **5 dangling mappings at `0x8003000000`**
-- the font region -- named with the address and the frame.

**Why only that direction.** The reverse -- a frame marked used that
nothing references, an ordinary leak -- is not symmetric. Page tables,
the kernel heap, the kernel image and any DMA buffer all hold frames no
page table points at, so a naive sweep reports every one of them.
Answering it needs each kernel-side owner to declare what it holds,
which is roughly what a `struct page` array buys a real kernel, and is
its own project (`docs/roadmap/roadmap.md`). Claiming a "leak detector" that
only worked in one direction would be worse than naming the one it
does.

**Two things about reading its output.** `unmanaged` is NORMAL and not a
finding: a framebuffer is MMIO, never RAM the firmware reported, so
`pmm` has nothing to compare against -- the desktop legitimately shows
~900 such pages, and telling "not mine" from "mine and free" is exactly
why `pmm_frame_is_managed()` is separate from `pmm_frame_is_used()`. And
BORROWED pages are audited too, deliberately: a borrowed mapping whose
real owner has already freed the frame is precisely the use-after-free
worth catching, so excusing them would audit away the interesting half.

**Where it lives, and why not in the shell.** The first version put the
walk in `kernel/shell/shell_sys.c` and did not compile -- `kernel/include/kernel/`
is off `apps/`'s include path, so `vmm.h` is unreachable from there.
That boundary was right: walking page tables is not something an app may
do. The walk is `kernel/mm/mm_audit.c` and `apps/` sees one function
that prints a report.

## sbrk RESERVES and the page arrives on touch -- and the copy helpers need the hook, not just the fault

The heap was ~14 MiB per process, bounded by where `WIN_CLIENT_BASE`
happened to sit, and `SYS_SBRK` mapped a frame for every page it moved
past. Both halves had to change together, and the second is why:
reserving ~2 GiB is only affordable because nothing is spent until it is
touched. A limit raised without demand paging would have meant handing
2 GiB of real frames to a process that asked for address space.

**What sbrk does now.** It moves a number and maps nothing. The break is
the process's claim; the frame arrives on first touch. The consequence
to know is that **sbrk can no longer report out of memory** -- it
refuses only a request past `UADDR_HEAP_LIMIT`, and the machine running
out is discovered at a page that cannot be given, which kills that
process. That is overcommit. Linux makes the same trade and backs it
with an OOM killer; here the fault is fatal to the process that took it,
which is a smaller blast radius than a kernel that cannot allocate.

**THE PART THAT IS EASY TO MISS: most of this kernel's user-memory
access never faults.** Ring 0 does not dereference user pointers -- it
walks the page tables and copies through its own identity map, which is
what makes SMAP absolute here with no STAC/CLAC window. So a buffer that
`sbrk` reserved and ring 3 has not touched, handed to `sys_read()`,
produces no #PF at all: it produces a walk that finds nothing, and the
syscall reports a perfectly legal buffer as a bad pointer. Demand paging
that only hooks the fault handler silently breaks every syscall taking a
caller-allocated buffer.

Hence a registered hook (`vmm_set_fault_handler`, the same shape as
`display_driver` and `block_device`) rather than a line in `idt.c`, with
three callers: the #PF handler, `user_phys_of()` inside the copy
helpers, and `vmm_validate_user_range()`. vmm cannot answer "is this
address inside somebody's heap" itself -- the break lives in the process
layer -- so that layer registers the answer.

**Its positive control is worth repeating before touching any of it.**
Disabling the retry in `user_phys_of()` ALONE reddens nothing, because
`sys_proc_info()` validates its pointer first and the validate path has
its own fault-in. Both had to be disabled for `guard_test`'s two new
checks to fail -- and they were the only two that failed, which is what
makes them load-bearing. A redundant path is exactly the shape that
makes a control look like it is measuring nothing.

**Two bounds, deliberately.** `sys_sbrk()` refuses a request past the
limit, and the fault handler independently refuses any address outside
`[UADDR_HEAP_BASE, UADDR_HEAP_LIMIT)` and past the caller's own break.
Either alone would do on a correct kernel; together, a bug in one still
cannot map a page over the stack, which is the failure this heap has
already had once.

**And `mapped_end` was DELETED rather than kept.** `struct sched_heap`
tracked how far pages had actually been allocated behind the break. With
demand paging the page tables already record which pages exist, and a
second record of the same fact can only ever disagree with them --
silently, and in the direction that matters (a page believed mapped that
is not). Same instinct as deleting the `fb_present_pending` flag that
duplicated `gfx.c`'s dirty box.

## The ring-3 map is sized for 4K, and the compositor region is why it had to be re-read as a whole

Raising the heap meant moving `WIN_CLIENT_BASE`, and the first attempt
moved it to `0x8080000000` -- straight into the middle of the
compositor's region. `WIN_COMPOSITOR_BASE` was `0x8010000000` and spans
`WIN_COMPOSITOR_MAX_PIDS * WIN_CLIENT_MAX * WIN_BUFFER_STRIDE`, which
was 2 GiB. The space below it looked spare and was not.

**The rule that falls out: in a map of derived regions, what the next
thing must clear is a region's END, never its base.** Three of the four
windowing addresses here are computed (`WIN_FONT_VADDR` from the client
base and stride; every window's address from the pair (pid, id)), so a
constant that looks isolated is the start of a range whose size lives
somewhere else entirely.

While the addresses were moving anyway, the map was sized for a 4K
display rather than for today's 1280x720, because virtual address space
is the one resource here that costs nothing:

- `WIN_BUFFER_STRIDE` 8 MiB -> 64 MiB. A 3840x2160x4 buffer is 31.6 MiB,
  so the old stride could not hold one however the other caps were set.
- `WIN_CLIENT_BASE` -> `0x8080000000`, `WIN_COMPOSITOR_BASE` ->
  `0x80A0000000` (16 GiB), `WIN_FB_VADDR` -> `0x8500000000`.
- The heap gets everything below the stack: ~2046 MiB.

Everything still sits inside one PML4 entry, with ~468 GiB spare above
the framebuffer.

**What this does NOT do is make 4K work**, and saying so is the point of
writing it down. Two things still bound it, neither of them addressing:
`WIN_CLIENT_MAX_W/H` is 1280x720, and a window buffer comes from
`pmm_alloc_contiguous()` -- 31.6 MiB is 8192 CONTIGUOUS frames from a
bitmap allocator with no buddy system, which fragmentation can refuse,
silently and by design (a refusal is a normal protocol outcome,
indistinguishable from a client declining). Raising the caps before
buffers are non-contiguous would convert a hard limit into an
intermittent silent failure, which is worse. See `docs/roadmap/roadmap.md`.

## malloc is the KERNEL's allocator compiled twice, not a second one

Ring 3 had no allocator at all: `SYS_SBRK` was the only
allocator-adjacent syscall, grow-only, with nothing on top. Every
Toykit app therefore sized its state statically, and the compositor's
back buffer was a single lifetime allocation that is never freed.

The obvious implementation is a small `malloc` in `userland/lib/`. This
repo's standing rule says otherwise, and an allocator is the worst place
to break it: `userland/utils/heap.c` (as it then was) was already a
first-fit, address-ordered,
coalescing free list with red-zones and use-after-free poisoning behind a
runtime toggle, all of it covered by KTESTs. A second implementation
would have started as a subset and drifted, and the drift would surface
as memory corruption rather than as a behaviour difference anyone could
see.

So it follows `geom.c`, `kfmt.c` and `etc_config.c`: the allocator moved
to `kernel/lib/heap_core.c` and is compiled twice, with everything
platform-specific behind three functions in `api/heap_os.h` --
`heap_os_alloc` (pmm frames / sbrk), `heap_os_report` (klog / stderr)
and `heap_os_should_fail_alloc` (fault injection / never). Ring 3 gets
the C names through `userland/libs/libc/include/stdlib.h`.

**The state stays in the file's statics rather than becoming a context
struct**, which is deliberate and is what kept the diff small: each
compilation unit gets its own free list, and the kernel's heap and a
process's heap are separate address spaces that must never hand out each
other's memory. A `struct heap *` parameter would have expressed the
same thing while touching every line.

**Two things a caller inherits from sbrk.** Nothing is ever returned to
the kernel -- `free()` puts a block back on this process's list and the
break never moves down, so a process that allocates 500 MiB and frees it
still holds it. And a fresh region's pages do not exist yet: the
allocator writes a block header into it immediately, so the first page
faults in there, and the rest arrive as the program uses them. Both go
away with `mmap`/`munmap`, which is a later step of the demand-paging
milestone and is one function's worth of change here.

**The test's coalescing check was not load-bearing at first, and the
reason generalises.** It asked whether the process's footprint grew
after freeing three 4 KiB blocks and requesting 12 KiB -- and stayed
GREEN with `try_merge_next()` disabled outright, because the allocator
claims memory in 64 KiB regions, so all three blocks sat inside one and
the region's own leftover satisfied the request either way. The fixture
never reached the branch. It compares the returned ADDRESS now: the list
is address-ordered and first-fit, so a merged block starts where the
first of the three did, and an allocator that did not merge cannot
return that address. That version reddens exactly one check.

## The heap keeps its free blocks in size classes, and ring 3 puts a slab in front

**The first-fit walk was quadratic, and a web page is what found it.**
`kmalloc()` walked the whole block list from its head, in-use blocks
included, so a program holding N allocations paid O(N) for the next
one. Measured 2026-10-13 with the host's NetSurf and `heap_core.c`
preloaded as its malloc (`tools/hostchecks/heap_hostcheck.py --netsurf`): a
Wikipedia article laid out in 0.1 s on glibc and had not laid out
after 200 s on this allocator; in the guest the browser was "not
responding" for minutes. Small programs never noticed -- a few
hundred live blocks walk in microseconds.

**What real allocators do.** glibc keeps free chunks in bins by size
(exact bins for small sizes, ranges above) with a per-thread cache in
front; musl's mallocng and mimalloc carve same-sized slots out of
groups per size class; Linux puts SLUB's per-size caches over the buddy
allocator; NT's Low Fragmentation Heap is size-class buckets over the
backend heap; real-time systems use TLSF, two levels of size classes
with a bitmap so a search is O(1).

**What SaunaOS did: TLSF's shape in `heap_core.c`, and a slab in front
in ring 3 only.** The block list stays -- coalescing needs address
neighbours -- and free blocks are ALSO linked into one of 512 size
classes: exact 16-byte classes below 1 KiB, eight slices per power of
two above, with a bitmap to find the next non-empty class. The links
live in the header (48 bytes, from 32), not in the free payload,
because a poisoned free block's payload is the evidence `heap debug`
checks. `krealloc()` came with it: a shrink gives its tail back and a
grow takes a free right neighbour, where `realloc` used to copy every
time. Ring 3's `malloc` (`userland/libs/libc/malloc.c`) puts 64 KiB spans
of same-sized slots in front for requests up to 1 KiB -- NetSurf's
DOM nodes and CSS objects are almost all that size -- because the
bins alone left it about 20 % slower than glibc and each small object
paid the 48-byte header. With both it matches glibc.

**Why the slab is not in the kernel too.** The kernel's allocations
are few and long-lived; one allocator in both rings is the rule
(`malloc is the KERNEL's allocator compiled twice`, above) and the
slab is a front end, not a second allocator: it gets its spans from
`kmalloc()`, and anything it does not take still goes there.

**How `free()` tells a slab slot from a heap block** is the trick
`heap debug` already relies on: the word before the pointer. A heap
block's is its header's `prev` pointer, top 16 bits clear; a red-zoned
block's is a magic with `0xC0DE` on top; a slot's is `0x51AB` on top
over its span's address. A freed slot's word changes to `0x51AF`, so a
double free is ignored, as `kfree()` ignores one.

**A zero-sized `malloc`/`calloc` returns a unique block in ring 3,
though `kmalloc(0)` is NULL.** C allows either; glibc, musl and the
BSDs return a pointer, and ported code reads NULL as out of memory.
NetSurf's flex layout `calloc()`s one item per child, and an empty
`display: flex` box made it abandon the whole page -- Wikipedia's Main
Page laid out as its header and nothing else. `data/tests/web/
flex_empty.html` keeps `browser_hostcheck.py` on it. `realloc(p, 0)`
still frees and returns NULL, as glibc does.

**A poisoned free block no longer coalesces.** Under `heap debug`, a
freed block that merged with a free neighbour lost its poison, so
whether a write through a stale pointer was caught depended on the
neighbours. First-fit hid that -- three blocks allocated in a row were
side by side, and the KTESTs freed the middle one. Size classes hand
out the closest hole instead, and `a write through a freed pointer is
caught by heap_check()` failed 3 runs in 10. Linux's KASAN quarantine
holds freed memory back for the same reason; here a poisoned block
stays apart until it is reused, which costs fragmentation only while
debug is on. 0 in 10 after.

**The two bins bugs, for whoever changes this next.** Both were a
merge unlinking a block from a list it had never been put on --
`release()` and `append_region()` merging a block that was not yet
listed into its left neighbour. Both wiped another list's head, and
neither showed up as corruption for thousands of steps;
`heap_validate()` (the lists against the blocks) caught each within
20 000. `heap_hostcheck.py --positive-control` restores the first.

## The heap starts where the image ends, so a ring-3 program has no size limit

`UADDR_HEAP_BASE` used to be a fixed `0x8000100000` -- one MiB above the
image base -- and `userland/libs/rt/link.ld` carried an `ASSERT` refusing any
binary whose sections reached it. That made a memory-map constant into
**a hard ceiling on how big a ring-3 program was allowed to be**, and it
was not a soft one: the linker was the only thing that knew how big the
image had got, so the failure was a link error with a message telling
you to raise a kernel constant.

One MiB is small. The measurement that made this urgent: the 83
translation units of a `doomgeneric` port compile to ~419 KB of text,
~80 KB of data and ~271 KB of bss -- 770 KB before this project's own
libc and toolkit are linked in. It would have fitted, with perhaps
150 KB to spare, which is not a margin anybody should be spending
thought on.

**The obvious fix is to raise the constant, and it is worth saying why
that was not done.** It would have worked -- address space below the
heap is free, nothing else lives there, and moving the base to 256 MiB
costs a heap span that is reserved rather than mapped, so the cost is
literally zero bytes of memory. What it does not do is stop anybody
having to think about it again. A constant that has already been raised
twice (this one moved with the stack top in M41 stage 4b, and the stack
pages went 1 -> 4 separately) is a constant that will be raised a third
time.

So the base is DERIVED instead. `elf_load()` reports the page-aligned
end of the highest `PT_LOAD` segment (`out_image_end`), and both loaders
arm the process's heap there -- `struct sched_mm.heap_base`, per
process, because it is a property of the binary and not of the map.
**This is what Linux does**: `fs/binfmt_elf.c`'s `set_brk()` sets
`mm->start_brk` and `mm->brk` from the end of the data segment, with
ASLR adding a randomised gap on top. There is no equivalent constant in
Linux to raise, which is the property worth copying.

Three consequences worth knowing:

- **`elf.c`'s bound moved rather than disappeared.** `ELF_IMAGE_END` is
  `UADDR_GUARD_BASE` now, not the heap base -- the loader still refuses
  a segment claiming an address the stack or its guard will occupy,
  because segments are mapped BEFORE the stack and a greedy one would
  be silently replaced by it. What is gone is the collision with the
  heap, because there is no longer a fixed heap address to collide
  with. An image that ran all the way to the guard would leave its
  process no heap at all and every `sbrk` would refuse -- a useless
  binary rather than an unsafe one, and the file's own doing.
- **The image end must be the MAXIMUM over segments, not the last
  one's.** Program headers are not required to be in address order, and
  a loader taking the last header's end would start the heap underneath
  a segment it had just mapped: no fault, corruption on the first
  `malloc`. `kernel/proc/elf_test.c` asserts this with a fixture whose
  low segment is declared last, and a positive control (making the last
  segment win) reddens exactly that check.
- **`UADDR_HEAP_MIN_BASE` survives as a FLOOR**, not a base. It is
  where the legacy `elf_run.c` loader starts a heap when it has no
  image end to derive one from, and the value a corrupt ELF cannot push
  a heap below.

`userland/tests/bigimage_test.c` is the proof: 4 MiB of `.bss`, four
times the old ceiling, which under the old `link.ld` **would not have
linked at all**. It fills every page with an address-derived pattern,
mallocs a megabyte, writes it, and re-reads the array -- the aliasing
the ASSERT existed to prevent, now prevented by arithmetic instead of
by refusal.

## The user stack is reserved and grown on fault, not allocated bigger

The user stack was one 4 KiB page, then four, and the comment above the
constant said plainly that four "is not a considered maximum" and that
it "should be REPLACED rather than raised again when a client outgrows
it". This is that replacement.

**Why not simply raise the page count, which is one line.** Because the
loader maps stack pages EAGERLY -- a `pmm_alloc_frame()` per page in
both `sched_fork.c` and `elf_run.c` -- so the count is not a limit, it is
a per-process tax. A 1 MiB stack would be a megabyte of physical memory
handed to every process at spawn whether it recursed or not, and this
system runs a desktop, a taskbar, a handful of clients and an init: the
cost scales with the process count and buys nothing for the processes
that never go deep.

So: **reserve, and commit on touch.** `UADDR_STACK_MAX_PAGES` is 2048
(8 MiB, deliberately Linux's default `RLIMIT_STACK` -- a number chosen
because it is what every C program has been tested against, not because
anything here measured it). The loader maps `UADDR_STACK_INIT_PAGES`, 4,
which is a starting working set rather than a limit, so the common
client never takes a growth fault at all. Everything below arrives
through `uheap_fault()`, the hook that already existed for the heap.
This is Linux's `expand_downwards()` in miniature.

**A fault anywhere in the reservation is growth (2026-11-11).** It was
not at first: a fault more than `UADDR_STACK_GROW_GAP` (64 KiB, x86
Linux's old "below RSP" limit) under the mapped bottom was refused, so a
wild pointer into the 8 MiB window would fault rather than be answered
with memory, and `-Wframe-larger-than=2048` kept this tree's frames
under the gap. Programs built with the SDK or on the machine carry no
such flag, and the cc corpus found the cost: a 256 KiB local array or
struct passed by value (`memcpy-1`, `pr28982b`) LEAPT the gap and died
on a stack that was willing to grow for it. Linux dropped its refusal in
4.20 for the same reason, and SaunaOS followed it: any fault in
`[UADDR_STACK_FLOOR, stack_bottom)` maps every page from the bottom down
to it. What still faults is the GUARD below the floor, widened from 16
pages to 256 -- 1 MiB, Linux's `stack_guard_gap` since the Stack Clash
fix (CVE-2017-1000364) -- so only a single frame larger than 1 MiB can
step over it, the hole real systems close with
`-fstack-clash-protection`. The wild-pointer case is the price, as it
is on Linux.

**Three things had to move with it, and each was a real bug avoided:**

- **`signal.c`'s `frame_fits()` tests the FLOOR, not the bottom.** It
  used to check a signal frame landed at or above `UADDR_STACK_BOTTOM`.
  With a moving bottom that would refuse a legal frame on any process
  that had grown -- the deeper the call chain, the likelier the refusal,
  which is exactly backwards for a signal. A frame landing on a
  reserved-but-unmapped page is fine: `vmm_copy_to_user()` goes through
  the same fault hook on the way in.
- **The guard widened from 1 page to 16** (and to 256 with the gap's
  removal, above). The old comment asked for exactly this if the guard
  hole ever mattered; a stack that can now grow 8 MiB is when it starts
  to.

**Why the stack goes through the same hook as the heap** rather than
being wired into the `#PF` handler: a syscall whose output lands in a
not-yet-grown stack page reaches it through `vmm`'s copy helpers, which
walk page tables rather than dereferencing user addresses and so never
fault at all. A growth path in the fault handler alone would work for
ordinary code and fail for `read(fd, buf, n)` with `buf` a deep local --
which is the same bug the heap had before the hook existed, arriving
from the opposite direction.

`userland/tests/stackgrow_test.c` proves it, and **no KTEST can**:
`uaddr_test.c` asserts the map's arithmetic, and every one of those
assertions passes just as happily on a kernel whose handler grows
nothing. Only a ring-3 process with a deep call chain can show the pages
arriving. It descends ~1.6 MiB in 1 KiB frames, fills each with a
pattern derived from the frame's own ADDRESS (a constant fill cannot
tell a working stack from two depths sharing one physical frame -- both
read back the constant), and verifies every frame on the way back OUT,
which is the half a growth bug breaks. With `grow_stack()` disabled it
faults at `0x807fefcff8`, the first byte below the four mapped pages.

## mmap is a fixed region list, its files are remembered by path, and MAP_FIXED refuses overlap

`SYS_MMAP` (`kernel/mm/mmap.c`, 2026-08-28) is Stage 0 of
`docs/design/dynlink-design.md`, built the way it is for four reasons a future
session will want re-litigated.

**The metadata is a fixed 16-slot array embedded in `struct sched_mm`,
not an allocated list.** An allocated list needs a teardown path, and
this kernel has TWO of those (exit and kill) with a history of one
forgetting what the other freed. Embedded metadata dies with the slot
by construction, and the frames behind the mappings are ordinary owned
user pages the address-space walk already frees. Sixteen regions is
plenty for the dynamic loader this exists for (an executable's
libraries are a handful of segments each); raising it is one constant.

**The arena is its own range (`UADDR_MMAP_BASE`, above the window
regions; 32 GiB until 2026-11-19, 64 TiB since -- "`PROT_NONE` keeps the
data" below), not holes carved between existing regions.** Every
region below is either per-process-movable (`heap_base`,
`stack_bottom`) or derived and gigabytes wide (the window strides), and
carving between them is how the compositor's back buffer got landed on
twice before. Address space is free; a separate range means nothing in
the existing map moved and the fault classifier tells the two apart
with one range check.

**A file-backed region remembers its file by absolute path, not by
pinning the open file.** POSIX says the mapping survives `close(fd)`,
so the fd cannot be the record. Linux pins the `struct file`; this
kernel's nearest equivalent would be holding an `open_file` slot
hostage to a mapping, invisible to the process's own fd table, for as
long as the region lives -- a lifetime bug shaped exactly like the ones
the fd refcounting was built to end. A path re-resolved per fault costs
a lookup and has one honest failure: a backing file deleted or renamed
makes the next untouched page's fault fatal (logged by name). A page
cache would be the real fix, and is the roadmap's item, not this one's.

**A file-backed fault-in refuses while `scheduler_preempt_depth() > 0`
rather than making the filesystem re-entrant.** The fault path reads
the backing file, and if that ever runs inside an `FS_OP` it re-enters
the backend's module-level scratch buffers -- the recursion the
preemption guard exists around but cannot itself see. No such path
exists today: backends touch only kernel buffers, and every syscall
faults its user ranges in (validation and the copy helpers' hook)
before the backend is called. The refusal turns "no such path exists"
from an accident of current call orders into an enforced invariant: a
future path that violates it gets a named log line and a dead process,
not silent scratch-buffer corruption on a preempted boot in three.

**MAP_FIXED refuses overlap with -EEXIST where POSIX silently
replaces.** Replace-on-overlap is what makes Linux's `mmap` able to
unmap live memory as a side effect of a typo'd address. The one caller
that wants replacement here -- the dynamic loader carving segment
mappings out of a reservation it made moments earlier -- can say so in
two calls (`munmap` then `MAP_FIXED`), which is race-free in a
single-threaded loader running before `main`. If a real port ever
needs POSIX's semantics, widen it then; a refusal can be widened,
a silent unmap cannot be taken back.

## The dynamic loader is a fixed-base ET_EXEC, and the kernel never learns ET_DYN

Dynlink Stage 2 (2026-08-28). Linux's split is copied exactly one
level up from where Linux draws it: the kernel maps the executable,
sees `PT_INTERP`, maps the interpreter and enters it -- but SaunaOS's
interpreter is an ordinary fixed-base `ET_EXEC` linked at
`ELF_LDSO_BASE` (0x8010000000, 256 MiB above the image base), so the
SAME `elf_load()` loads both images and the kernel contains no ET_DYN
mapping, no base-choosing and no relocation code at all. Shared
LIBRARIES are ET_DYN, and the loader maps them itself with Stage-0
`mmap` -- reserve a span, `munmap`, carve segments in with `MAP_FIXED`.

Why not a relocatable loader like `ld.so`: a loader that relocates
ITSELF runs code whose own globals are wrong until it finishes -- the
classic rtld bootstrap, a class of bug that presents as a crash before
main with no output. A fixed base deletes it for the price of one
reserved range, which `spawn` guards (an executable reaching
0x8010000000 is refused by name -- none comes within two orders of
magnitude). The a.out `ld.so` was fixed-base for the same reason.

Three constraints the build carries so the loader can stay ~400 lines:

- **`--hash-style=sysv`** on libraries AND dynamic executables -- the
  loader's only symbol lookup is the sysv hash, and the exe must be
  lookupable too (a library resolving `dyn_test_callback`, later the
  exe's `__errno_location`, searches the exe FIRST).
- **`-z max-page-size=4096`** on libraries -- segments are mapped
  file-backed, and a 2 MiB-aligned .so's offsets are not congruent to
  its vaddrs under 4 KiB pages. The loader refuses such a file by name
  rather than copying it in.
- **`-mno-direct-extern-access` + `-z nocopyreloc`** -- GCC's -fpie
  otherwise accesses extern data directly and leans on R_X86_64_COPY,
  which this loader deliberately does not implement: the GOT
  indirection is strictly better and the linker relaxes it back to a
  direct `lea` in static links, so static binaries pay nothing.

The auxv is minimal on purpose (AT_PHDR/AT_PHENT/AT_PHNUM/AT_ENTRY,
abi/auxv.h): only a dynamic executable gets those -- every process has
had an auxv with `AT_RANDOM` since 2026-11-19 (the canary's seed). AT_PHDR
points into the mapped image -- link-dyn.ld's first segment carries
FILEHDR PHDRS -- so the kernel copies nothing.

## The userland is dynamically linked, and the three bugs that cost the afternoon

Dynlink Stage 3 (2026-08-28, the maintainer's call): every `/bin` and
GUI program links `/lib/libc.so`. What stays static, and why: **init**
(pid 1 -- the machine must reach a shell with `/lib` broken or
missing), **toywm** (a rescue happens on the desktop), and **`/tests`**
(the harness drives it through `run`, whose exit banner is its entire
assertion -- and `run` IS the legacy loader, which refuses `PT_INTERP`
by design). tolibc's `pthread.c` sits in `libc_nonshared.a` -- glibc's
own shape -- because its `__thread g_self` is TLS a library here may
not carry; `errno` needs no such trick, because `g_errno` lives in
libsys (static in every binary) and libc.so imports the executable's
`__errno_location`.

Flipping ~45 binaries surfaced three real defects, each worth its
lesson:

**The kernel shell's bare name spawns now, and fd inheritance names
its parent.** The `#` console ran `/bin` through the legacy loader, so
the flip broke every `cat` the harness typed. Bare names became
spawn-and-wait (gui3.c's hlt loop; `run` keeps the legacy loader on
purpose) -- which exposed that `fd_inherit()` read its parent off
CR3: a kernel-context caller runs with whatever address space the
scheduler last loaded, so `ps` typed at the console printed into a
Terminal window. The parent is an explicit argument now; SYS_SPAWN
passes its caller's pml4, kernel callers pass 0.

**A foreground job's terminal handoff rides on the spawn
(`SPAWN_FOREGROUND`).** tosh called `tcsetpgrp()` after `sys_spawn()`
returned, and the child's first read could beat it -- a whole
timeslice, once dynamic spawns got heavy enough to end the shell's
slice inside the syscall. The child then stopped on its own SIGTTIN
having already drawn its screen, which read as "the editor is broken"
(`[4.22] SIGTTIN fg=4` / `[4.24] tcsetpgrp fg=6` in the log was the
whole diagnosis). POSIX shells close this from the child's side
between fork and exec; a spawn ABI has no child side, so the kernel
does that half when asked -- musl added POSIX_SPAWN_TCSETPGROUP for
exactly this hole in posix_spawn.

**`/lib` pages are served from a kernel image cache, shared when
read-only.** Without it every dynamic process re-read libc.so from
disk page by page, each fault a preempt-disabled device poll -- the
whole machine stuttered a little per spawn, and marginal GUI checks
flaked under load. One cache keyed by (path, offset), `/lib` only
(immutable within a boot, so never-invalidated is honest): a
read-only page is mapped BORROWED into every process -- the design's
frame sharing, one frame of libc text total -- and a writable page
(GOT, data) is a memcpy instead of a disk read. Bounded by the size
of /lib; nothing evicts.

**2026-11-04: the system image cache -- executables too, no cap, and
still not a page cache** (`kernel/mm/imgcache.c`). The fixed 512 frames
filled before `/lib`'s read-only pages alone did once the toolkit was
four libraries, and the overflow went private silently; and every
instance of a program carried its own copy of its code, because the
loader built private frames. Now the loader's read-only pages join the
cache (keyed by path, segment and address, built exactly as a private
page is), the cache grows to fit, and a page that should have been
shared and was not is counted and logged. Three calls a later session
will want to re-argue:

- **WHY NOT A GENERAL FILE PAGE CACHE.** Linux's page cache would serve
  this and every file read, but it needs a per-frame MAP COUNT (so a
  frame is freed when its last mapping goes) and EVICTION under
  pressure; the maintainer deferred a file page cache on 2026-10-17
  (`docs/design/pagecache-design.md`). This cache instead never frees a frame
  it has lent: honest only because its contents are bounded by the
  system image. The price, measured: text of a program that has EXITED
  stays resident until reboot -- about 200 KiB on an idle desktop,
  boot-time programs mostly. A map count is what would reclaim it.
- **THE PATH POLICY IS A PREFIX LIST, `/bin/`, `/lib/`, `/tests/`
  (and `/usr/share/fonts/` since 2026-11-19, whose pages are shared but
  are never code: `imgcache_code_path_ok()` keeps a sandbox's W^X rule to
  the first three), AND
  CANONICAL SPELLINGS ONLY.** What the build seeds; a program a user
  built in their home is never cached, so a rewrite of it cannot serve
  stale code whatever path the write took. Inside the policy, every
  vfs call that changes what a name holds forgets it -- they all end in
  `changed()`/`changed2()`, which call `imgcache_forget()` AFTER the
  op, plus the streamed write, a mount, an unmount and a repair -- and a
  forget bumps an EPOCH that a filler read before its disk read, so a
  page read while a write ran is refused rather than cached. Not
  covered: a HARD LINK from outside the policy to a file inside it
  (`ln /bin/x ~/x`, then a write to `~/x`), and a raw block write; the
  first is a limitation recorded in `docs/roadmap/roadmap.md`.
- **A LOADED PAGE IS KEYED BY (path, segment, address), NOT BY FILE
  OFFSET.** Linux maps file pages, which needs a segment's offset and
  address congruent modulo the page size; the static `-n` binaries here
  (init, reboot, `/tests`, ld-toy.so) are not, and a page built by the
  loader zeroes the bytes outside its segment where a file page would
  show the neighbours. Building the page and caching the result works
  for every binary and keeps the bytes a process sees unchanged.

Sharing a frame made a latent hole real: the copy helpers never checked
a leaf's W bit, so `read()` into a text address wrote the shared frame
-- fixed first (5de3f7d3), `vmm_user_phys_for_write()`.

Since 2026-11-09, `run` spawns a real process too, so it loads dynamic executables; "`run` IS the legacy loader" and "`run` keeps the legacy loader on purpose" no longer apply (see "`run` spawns a real process; the legacy loader is a KTEST's only"). Whether `/tests` may now be dynamic is not decided; the rescue contract for init and `/bin/reboot` is untouched.

## A write-combined range splits the 2 MiB page it lands in, rather than the allocator avoiding the page

Found on 2026-09-03 by `gfxbench` on the laptop, after the Intel
driver's extra scanouts (2026-09-02) moved write-combined memory from
the firmware's framebuffer into ordinary frames: a console scroll cost
37 ms a line. `pat_apply()` retyped every 2 MiB identity-map page a
range touched, so nine huge pages of RAM around the scanouts became
write-combined and gfx's back buffer, allocated next, read at bus speed.

Two fixes were possible. The allocator side: align every write-combined
allocation to 2 MiB and hand out whole huge pages, so nothing shares
one. The paging side: split a partly covered huge page into 4 KiB
leaves and type only the covered ones, Linux's `set_memory_wc` and the
guard-page splitter this file already has. The paging side won because
the bug is a property of the TYPING, not of one caller: a driver that
allocates a DMA ring beside a framebuffer, or a test typing one frame,
hits it just the same, and an alignment rule at every such call site is
the pointer-someone-must-remember shape. The cost is a fixed pool of
split tables (8, 32 KiB of bss) and a slightly larger TLB footprint for
the split ends; a range that covers a huge page whole is still typed
as one, so a 256 MiB aperture stays huge. The pool exhausting is logged
and leaves the range partly cached -- slow, never wrong -- rather than
retyping whole pages, which was the bug.

What the measurement then said about the blitter that prompted it is
under "Intel blitter acceleration" in `docs/roadmap/roadmap-details.md`.

## Shared memory is a NAMED object, and the name is the point

`SYS_SHM_OPEN` creates a run of kernel-owned frames under a name; a
process maps it with `SYS_MMAP`'s `MAP_SHARED`. It arrived because two
ring-3 processes here could not share a byte: every cross-process
mapping was bespoke and kernel-managed -- the sound ring to its one
owner, a window buffer to the registered compositor -- and `MAP_SHARED`
was refused outright.

**The NAMESPACE is the harder half, and it is what was actually
missing.** Shared frames alone are useless when neither side can say
which frames: there are no unix sockets here, no fd passing and no
connect-by-name, so two processes that never shared a parent had no way
to agree on anything. A name in a kernel-held namespace is that
agreement, and `QUERY_SHM` -- which lists every object with its size,
reference count and creating pid -- is how a server finds the clients
that have opened a channel to it. The roadmap had this the right way
round before it was built: *"the missing primitive is rendezvous, not
shared memory"*.

**Why not the compositor's pattern.** Windows already do cross-process
sharing here: `WIN_REQ_SET_COMPOSITOR` registers one role and
`WIN_REQ_MAP_WINDOW` lets that role map another process's buffer. A
sound server could have been a second copy of that -- kernel-owned
per-client rings plus a privileged mapper -- and it would have been less
code. It was rejected because the third caller would have been a third
copy: a settings daemon and `AF_UNIX` both want the same thing, and
three bespoke role-gated mechanisms is the shape this project deletes
wherever it finds one. POSIX's `shm_open` + `mmap` is the portable
spelling and costs one syscall pair.

**Two reference holders, and both are counted.** A descriptor and a
mapping. POSIX says `close(2)` leaves an existing mapping alone, so the
mapping table in `kernel/mm/shm.c` is not redundant with the fd table --
it is the half that survives the close, and without it the frames are
freed under a live mapping. An unlinked object keeps working for
everyone already holding it and merely accepts no new openers, which is
what makes "no new clients" expressible.

**Frames are zeroed at CREATION, not at fault.** A private mapping can
zero on first touch because each mapper faults separately; a shared one
has no per-mapper first touch to hang it on, and the second mapper must
never read what a previous owner of those frames left behind.

**A DEAD CREATOR'S NAME IS RELEASED AT ONCE, and that is not tidiness --
it breaks a deadlock.** A server holds a reference to each client's
object, so the object outlives the client; while it lives the NAME is
still in the namespace, and the namespace is the only thing the server
can watch. So the server never learns the client is gone, its own
reference is what keeps the name alive, and the next process to reuse
that pid unlinks a name it cannot free and creates a SECOND object
behind it -- which the server, still matching by name against the
corpse, never adopts. The client's ring is then read by nobody. That is
not a hypothetical: it is why `aplay` played its file and never exited,
found on real hardware after three wrong theories, and it took two
halves to fix -- the kernel releasing the name here, and the SERVER
skipping anything flagged `QUERY_SHM_UNLINKED`. Either alone leaves the
loop intact.

**No permissions, stated rather than implied.** Any process may open any
name. This system has no users, so a mode argument would be decoration
-- and a shared object is exactly as private as its name is unguessable,
which is not a security property and is not claimed as one.

**What it is not.** The size is fixed at creation: there is no
`ftruncate`, which is why `sys_shm_open()` takes a length and is
deliberately NOT spelled `shm_open(3)` in tolibc -- a function with that
name taking arguments that mean something else is worse than an honest
local one. The POSIX pair is on the roadmap.

## fork shares frames through a refcount in `pmm`, and a shared frame is never swapped

Asked and answered 2026-09-11, when `fork()` was built (`docs/design/fork-design.md`).
The obvious way to fork is to copy every page; the way every real
system does it is copy-on-write, which needs to know how many address
spaces reference a frame. Linux keeps that count in `struct page` and a
reverse map beside it; NT in the PFN database. SaunaOS had two bitmaps
and nothing per frame.

**The count lives in `pmm`, and `pmm_free_frame()` DECREMENTS.** A
`uint16_t` per frame beside the bitmaps, set to 1 by every allocation,
raised by `pmm_frame_ref()`, and the last owner's free is the one that
frees. Putting the decrement inside the existing free call -- rather
than adding a `pmm_unref()` for shared frames -- is what made every
teardown walk correct with no edit: `destroy_pt()`,
`vmm_release_user_page()` and `vmm_set_swap_entry()` all call
`pmm_free_frame()` and none of them can tell a shared frame from a
private one, which is exactly the property wanted. A double free, which
used to be a silent no-op, is logged now for the same reason.

**No reverse map, still.** The swap entry above records why none was
built; fork keeps that premise by refusing a frame with two owners as a
victim. The cost is that a forked process's shared pages cannot be
evicted until one side un-shares them -- acceptable while page-out is
a debug command, and the entry to revisit when it is not.

**The COW bit is in the PTE, not a side table**, for the reason
`PAGE_BORROWED` is: the teardown and fault walks have the PTE in hand
and nothing else. Bit 11 was the last free software bit.

## A fork copies eagerly what the kernel holds a physical pointer into

The futex is keyed by the WORD's PHYSICAL address (`futex_key()`,
`kernel/proc/futex.c`), a waiter parks on that address as its channel,
and the wakeword is bumped through one. Copy-on-write breaks that
quietly: the parent forks, its waiter stays parked on frame P, the
parent writes the page and is moved to a private copy P' -- and every
later wake in the parent keys to P', finds nobody, and the waiter never
runs. A lost wakeup, in the process that did nothing unusual.

Linux does not have this problem because a private futex is keyed by
`(mm, vaddr)`, and a shared one by the page's `struct page` -- the key
survives a COW break. Re-keying here would mean either that (a futex
namespace per address space, which is a real change to a working
mechanism) or a hook from `vmm_cow_break()` back into the scheduler to
move channels, for one consumer.

**Chosen: the fork walk takes a list of PINNED frames and copies those
eagerly for the child**, so the parent is never un-shared away from
them. `scheduler_fork()` pins the wakeword's frame and every frame a
parked thread of the group has as its `wait_chan`. It is a list rather
than a rule because the scheduler is the only thing that knows where its
waiters are parked, and vmm should not learn. The cost is one extra
page copy per parked waiter at fork time -- and the one hazard left is
documented in `docs/design/fork-design.md`: until the child un-shares such a
page, a wait in the child joins the parent's waiters, which is a
spurious wakeup and not a lost one.

## A dynamic program carries an ABI stamp, and the loader refuses a mismatch by name

`/bin/about` on the bare-metal laptop was left one build behind while
`/lib/libc.so` was replaced. It did not fail to start. It page-faulted
inside `__rt_tls_init`, writing into its own text segment, because an
old executable's static TLS geometry does not match a new libc's --
`error=0x7`, `cr2` in the R+E segment, and nothing anywhere near the
message "your binary is stale". Two hours went into that fault before
the cause turned out to be a sync that had skipped a file.

The fix is the cheap half of what every real system does. A shared
library declares the ABI it provides; a program records the one it was
built against; `ld-toy.so` compares them before relocating anything and
refuses with a sentence:

    ld-toy: built for userland ABI 99, this system provides 1: rebuild the program

**IT IS A STAMP, NOT SYMBOL VERSIONING, and that is the whole decision.**
glibc carries several ABIs in one file through version nodes
(`GLIBC_2.34`, `.gnu.version_r`), which is why decades-old binaries
still run on Linux; the SONAME major (`libc.so.6`) is the coarser
version of the same idea, and macOS's `LC_ID_DYLIB` compatibility
version a third. All of them let an OLD PROGRAM KEEP RUNNING across
compatible change, and all of them cost machinery -- a linker script
per library, version nodes, loader support, and a standing discipline
about what counts as breaking.

This project has one userland, built together and shipped together. It
does not need an old program to keep running; it needs to be TOLD when
one cannot. So the stamp is a single integer, the check is an equality,
and the answer to a mismatch is "rebuild it" rather than a compatibility
path. That is the same shape as everything else here that refuses
rather than guesses -- a progressive JPEG before it was implemented, a
config parser, `fs_read_into()` on an oversized file.

Three details worth keeping.

**BOTH SIDES ARE OPTIONAL.** `resolve(..., 1)` is the weak lookup, which
answers 0 rather than dying, and a missing stamp on either side skips
the check. An object built before this existed carries none, and a
version gate that bricks every older binary is a worse failure than the
one it replaces.

**THE MAGIC IS CHECKED** because these records are read out of an object
nothing has relocated yet, so a wrong address has to be recognisable as
garbage rather than believed.

**ONE NUMBER, IN LIBC, NOT ONE PER LIBRARY.** libuapp.so carries no
stamp of its own: two version numbers that can only ever agree are a
second thing to keep true for no benefit.

When to bump it: anything that makes an already-built program wrong --
the TLS block's size or alignment, a struct passed or returned BY VALUE
by an exported function, a signature, the meaning of a wrapper's
arguments. NOT adding a new exported function; an old program never
calls it, and a new program against an old library already fails to
resolve it by name, which reports itself clearly.

## Shared libraries hold thread-local data, with a DTV and blocks carved on first use

Chosen 2026-11-19, so a C++ runtime can be a shared library: libstdc++
keeps its exception state and `call_once` in `__thread` variables, and
`/lib/ld-toy.so` refused any TLS relocation. The maintainer picked the
whole of glibc's and musl's design over a startup-only subset:

- **Variant II with a DTV.** Every object with a `PT_TLS` is a module
  numbered by its row in the loader's table. Each module loaded at
  startup gets a static offset below the thread pointer, with the
  executable nearest it, exactly where its local-exec offsets already
  put it (so `rt/tls.c`'s layout and the loader's agree). A thread's
  area is one mapping: the static blocks, a TCB (`%fs:0` = itself,
  `%fs:8` = the DTV) and the DTV.
- **All four relocation models.** `DTPMOD64`/`DTPOFF64` for global- and
  local-dynamic code (`-fpic`'s default), `TPOFF64` for initial-exec.
  `__tls_get_addr()` is libc's, because the loader has no `.dynsym`. It
  takes the fast path through the DTV and asks the loader for anything
  else.
- **A dlopen()ed module's blocks are carved per thread on first use**,
  and a thread's DTV grows when it meets a module newer than itself.
  That is glibc's lazy allocation, without its generation counter. Both
  come from one per-thread arena of chained mappings, never a mapping
  per block, which would spend a page and a region slot on a few bytes.
- **A dlopen() that fails poisons what it loaded**: the objects stay
  mapped (nothing is unloaded) but are never a handle, a dependency or a
  definition again, so a retry fails too instead of half-working.
  `dl_iterate_phdr()`'s `dlpi_tls_data` is the calling thread's block, or
  NULL, as glibc reports it.
- **Initial-exec in a dlopen()ed library is refused by name.** glibc
  reserves a static surplus for it; that surplus is a cap this loader
  does not invent. TLS descriptors (`-mtls-dialect=gnu2`) are refused
  too, since GCC's default is the traditional dialect.
- **Rejected: static TLS for startup libraries only**, with any dlopen()
  of a TLS library refused. It is half the code, but a plugin with one
  `thread_local` could never load.

## The mmap region list is allocated and grown, not a fixed array

`struct sched_mm` carried `struct mmap_region regions[32]`, and a
process that wanted a 33rd got `-ENOMEM`. Two very different things
ran into it. The dynamic loader spends four regions per shared library
(one MAP_FIXED per PT_LOAD, plus an anonymous one where .bss runs past
the file), so `/bin/wget` with four libraries was already at 16 before
its own code ran. And the compositor spends THREE per client window --
a uchan ring and two buffers -- so its sixth window failed, measured at
16 baseline + 3 each.

The compositor's failure was the bad one, because of WHERE it landed.
With two slots left the create-time map of buffer 0 succeeded and the
first present's buffer 1 did not, so the window appeared with full
chrome and a taskbar button around a buffer nobody had ever written:
solid black, silently, every frame. Whether a window died at create or
opened black depended on `(32 - baseline) mod 3`, which is why it
looked intermittent and app-specific.

Raising the array was rejected. A region is **296 bytes** -- `path[256]`
is nearly all of it -- so 32 slots across 64 process slots is ~592 KB
of `.bss` resident on every boot, and doubling the ceiling doubles that
for a limit almost no process approaches. Interning the paths was the
other candidate (only file mappings use one, and a .so's four PT_LOADs
repeat it), which would have made a region ~40 bytes.

Neither was taken, because both keep a fixed ceiling that somebody has
to size correctly in advance, and **no real system does that**: Linux
keeps `vm_area_struct`s in a tree, NT keeps VADs in an AVL tree, and
both grow on demand with a high safety limit (`max_map_count`, 65530).
So the list is allocated, starts at 16 and doubles, with
`MMAP_MAX_REGIONS` kept as that safety limit rather than as a size.
Typical processes now use LESS memory than before, since nothing is
resident for a ceiling they never reach.

**What that costs, and where it is paid.** The old comment defended the
fixed array on the grounds that a slot's teardown cannot leak it. True,
and a pointer can, so the free lives at the one place both process-death
paths already funnel through -- `release_process_state()`, beside
`fd_release_all()` and the other per-address-space bookkeeping. Two
other sites matter: a spawn frees any array a previous occupant of the
slot left, so a recycled slot cannot leak; and **fork copies
`struct sched_mm` by value, pointer included**, so it deep-copies the
array or refuses the child -- sharing it would free one array twice.

## Task Manager's memory is a page-table walk on request, not a counter kept at map time

Task Manager's per-process figure was `mem_bytes`, a count kept as
pages are mapped: every present user PTE, whoever owns the frame. That
counted a window buffer in its app AND in the compositor, the scanouts
in the compositor, and the kernel in nobody, so the rows summed to
neither the machine's "in use" nor anything else.

**What real systems do.** Windows' Task Manager shows the PRIVATE
working set, computed by the memory manager from its page lists. Linux
keeps RSS as counters (`MM_FILEPAGES`, `MM_ANONPAGES`, `MM_SHMEMPAGES`)
but computes PSS -- a shared page divided by its mappers -- only on
request, by walking the page tables (`/proc/<pid>/smaps_rollup`),
because a page's share changes whenever ANOTHER process maps or unmaps
it, which no counter in this process sees.

**SaunaOS does Linux's PSS walk.** `vmm_audit_space()` already walked a
space for `meminfo --audit`; it now also sums `private_bytes` (owned
managed frames, a copy-on-write one as 4096 / refs) and `shared_bytes`
(borrowed managed frames). Its own fact, `QUERY_PROCMEM`, runs it per
process under the preemption guard, which on a uniprocessor kernel is
what keeps the owner from editing the tables mid-walk. NOT a
`proc_info` field: `scheduler_proc_info()` is read by signal delivery,
the connection log and every pid lookup, none of which should pay a
walk with preemption off, and `SYS_PROC_INFO` copies a fixed size with
no length from the caller, so growing its struct would overrun an
older binary's buffer. A query record carries the caller's size. The obvious alternative, a
private counter beside `mem_bytes`, cannot be right: fork raises a
frame's refcount in BOTH spaces without touching the parent's mapping
count, and a COW break lowers it from the other side. PSS is chosen
over "private = refs 1 only" because it makes the column SUM -- each
frame once over all processes -- which is the property the rows exist
for.

**The machine's rows are the walk's sum plus two facts and a
remainder.** Apps is the sum of `private_bytes`; Shared is every shm
object's frames (allocated at creation, so counted whether or not
faulted in); Graphics is what the display driver says it holds in RAM
(`display_driver.ram_bytes`) plus the console's back buffer; Kernel is
`used` minus the three. A remainder rather than a count because the
frame allocator has no owner tags and adding them to every allocation
site is a much larger job; the cost is that Kernel silently absorbs any
category the others miss (the /lib image cache and the block cache are
in it on purpose, as Linux counts buff/cache apart from processes). The
walk costs a few microseconds per process per Task Manager refresh;
`proc_info.mem_bytes` stays, unchanged, for `ps`.

## A process's memory is limited where it asks

Chosen 2026-10-16, measuring Duktape's heap against the Web Browser's
per-tab budget (the roadmap's "Duktape's heap per content process"). An
ordinary page's scripts cost little -- jQuery, React, moment with every
locale, Bootstrap and lodash together add about 1 MiB to the content
process on SaunaOS, 4 MiB on the host build -- but a HOSTILE one has no
bound: a loop keeping what it allocates reached 1.1 GiB in one tab on a
2 GiB guest within NetSurf's 10 s script timeout, and on a 1 GiB guest
it took the last frame. SaunaOS overcommits (`sbrk` reserves; a page
arrives on first touch), so the machine running out is found at a page
fault, and the process that faults dies -- the page's own engine that
time, but the desktop's compositor just as well.

**What real systems do.** Linux has `RLIMIT_DATA` (since 4.7 the heap
PLUS private writable mappings -- `is_data_mapping()`), `RLIMIT_AS`, and
cgroup v2's `memory.max`, which reclaims and then OOM-kills inside the
group. Windows has job objects' `JOB_OBJECT_LIMIT_PROCESS_MEMORY`.
Chromium's sandbox applies ONE figure (`kDataSizeLimit`,
`sandbox/constants.h`) as `RLIMIT_DATA` on POSIX and as the job's memory
limit on Windows, raised for renderers on a machine with more RAM; V8
sizes its own heap limit from physical memory too, and a renderer that
runs out is ended -- the tab shows "Aw, Snap! Out of memory".

**What SaunaOS does: `RLIMIT_DATA`, refused at the call that asks.**
- **The limit lives in `struct sched_mm`**, beside the break it bounds,
  and is checked in `sys_sbrk()` and a private `sys_mmap()` that counts (below):
  past it sbrk answers -1 and mmap -ENOMEM, so `malloc()` returns NULL
  and the program decides. Not at the fault, which is too late to say
  no to anything but the whole process. Usage is COUNTED when asked (the
  break, plus a walk of the regions), paid only by a process that set a
  limit.
- **Not `RLIMIT_AS`**: it would count the read-only font and `/lib`
  mappings and the shm window buffers, none of which a runaway grows.
- **Widened 2026-11-12 by the syscall-boundary audit, because a HOSTILE
  process grows what a runaway does not.** Any private ANONYMOUS mapping
  counts, read-only included: Linux can leave `PROT_READ` out because its
  read faults map one shared zero page, and `mmap_fault_in()` gives every
  touched page a frame. And the shm objects a process CREATES count
  against its own limit (`sys_shm_open()`), Linux's memory cgroup charging
  the allocating task: their frames are allocated at creation and live as
  long as a descriptor. A process with no limit -- everything but a web
  page -- still pays nothing, so window buffers are as free as before
  (`tests/mmlimit_test`).
  **Not a cgroup**: one process is the unit here, and SaunaOS has no
  reclaim for a group limit to trigger (the roadmap's direct reclaim).
  **Not a cap inside Duktape's allocator alone**: a loop creating DOM
  nodes grows libdom's heap, not Duktape's, just as fast.
- **setrlimit(2)'s rules**: anyone lowers either limit and raises the
  soft one to the hard one; raising the hard one is init's alone, as
  lowering a nice value is. Inherited by spawn, fork and exec.
- **The PROGRAM sets it on itself, from a figure its parent passes**
  (`webcontent --memory`): the app reads RAM and picks a quarter of it,
  at most 512 MiB; the engine applies it, soft and hard, before its
  sandbox. A `prlimit` on another process would need a permission rule
  SaunaOS has no user to hang on.
- **A page out of memory ENDS** (`wc_js.c`). Duktape answers a failed
  allocation by collecting and retrying, and from its later retries
  compacts every live object, each compaction another allocation that
  fails -- a heap filled at the limit spun for minutes. So one failure
  gets a garbage collection; a second in a row exits with
  `WEBVIEW_EXIT_NOMEM`, and the stopped bar says "This page ran out of
  memory." V8's last-resort GC, then Chrome's page.

**What it does not do.** Choose a better victim when the machine runs
out anyway -- that is still whoever faults (the roadmap's "an
out-of-memory killer"). Limit any other resource: every other
`RLIMIT_*` still reads unlimited, and setrlimit() refuses to pretend.

## Free memory goes back to a hypervisor by free page reporting, walked from the idle loop

Chosen 2026-10-22. QEMU allocates guest RAM lazily, so a VM only costs
the host what SaunaOS has touched -- but it never gets a page BACK, and a
machine that once ran something big costs that much until it exits.
`kernel/mm/page_report.c` walks the frame allocator for wholly free
2 MiB blocks and `kernel/drivers/virtio/virtio_balloon.c` hands them to
QEMU, which discards them with `madvise(DONTNEED)`. Measured on a 2 GiB
TCG guest: `memtest 400` raises QEMU's RSS from ~300 to ~700 MiB, and
3 s after it exits RSS is back at ~300 MiB; with no balloon it stays at
~550 MiB.

**What real systems do.** virtio-balloon has three mechanisms. Classic
inflate/deflate (2008) is host-driven: the host sets a target size and
the guest allocates pages to hand over -- a policy the HOST has to run.
Free page HINTING exists for live migration only. Free page REPORTING
(Linux 5.7, `mm/page_reporting.c`; QEMU `free-page-reporting=on`) is
guest-driven and needs no host policy: the guest reports free blocks of
pageblock order (2 MiB on x86) a couple of seconds after they appear,
in batches of 32. Hyper-V's Dynamic Memory and virtio-mem resize a VM;
neither reclaims idle pages. SaunaOS copies reporting's shape -- a
generic core in mm, one registered reporter, 2 MiB blocks, a 2 s
delay, 32 per batch -- because "the host uses what the guest uses" is
exactly what it does and nothing else does it.

**Why the idle loop and not the free.** A report is a device round
trip, and `pmm_free_frame()` runs with interrupts off on paths that
must stay short. Linux defers to a workqueue; SaunaOS has no kernel
threads, and `scheduler_idle()` is the one owner of idle work, so the
walk runs there, a few batches per pass, asking for its wake when due.

**Why a per-block bit and not a rescan.** Every allocation clears its
2 MiB block's "reported" bit (`pmm.c`), so a walk skips what the host
already has and a block is reported again only once it was used and
freed. Isolation is the ordinary used bit, so nothing can allocate a
block while the host is being told; a zone is never isolated below
32 MiB free (DMA32 also keeps its reserve), so a report in flight is not
what fails a single-frame allocation -- a large contiguous run can still
find a stretch split for the moment a batch is out. Interrupts go off
per block, not for the walk.

**Why STATS_VQ and FREE_PAGE_HINT are negotiated whenever offered.**
The spec numbers queues densely, skipping absent ones; QEMU creates the
stats queue always and the hinting queue whenever it offers hinting.
Taking both whenever offered makes the two numberings agree -- the
reporting queue is 3, or 4 with `free-page-hint=on` -- where a fixed 3
silently reported into the hinting queue. The hinting queue is never
driven: an unanswered hint request costs a migration only the pages it
would have skipped. The stats queue is driven since 2026-11-30 (below).

**The stats queue is answered by a kernel thread the device's interrupt
wakes, not from the idle loop** (chosen 2026-11-30). The queue holds one
buffer the host keeps until it polls; giving it back IS the request, and
the guest refills and re-adds it. Linux answers from a workqueue its
interrupt schedules (`stats_request()` -> `update_balloon_stats_func()`;
before 2012 a `vballoon` kthread, the name kept here). The idle loop,
which runs page reporting's walk, was the smaller choice and was turned
down: a guest busy on every core never reaches it, so the host would read
stale numbers exactly when they matter, and stage 2's inflate needs a
context that may sleep anyway. Only MSI-X wakes it; without MSI-X the
thread polls once a second rather than routing an INTx line for one
queue. It starts at `INIT_THREADS`, a level added for it: `probe()` runs
before the scheduler exists. Swap and page-fault tags are left out, not
sent as 0: there is no source for them, and QEMU reports an absent tag
as missing rather than as a confident zero.

**Lent memory is counted by Linux's rule, and pressure takes it back
before anything is killed** (chosen 2026-11-30). When the host asks for
a size (QMP `balloon`), `[vballoon]` allocates frames as user pages --
so never below the user reserve the OOM killer relies on -- and names
them on the inflate queue. Linux takes them out of `MemTotal`
(`adjust_managed_page_count()`) unless `DEFLATE_ON_OOM` was negotiated,
when they may come back and so stay in it as used; SaunaOS reports the
same way (`host_managed_frames()`, `query_meminfo.host_lent_*`) and
leaves pmm's own total alone, which the reserves were sized from.
Counting them always in, or always out, were the alternatives turned
down: always-in hides a request the host will never undo; always-out
makes the total move by itself under pressure. With `DEFLATE_ON_OOM`
the OOM killer asks one reclaimer (`oom_reclaimer_register()`, Linux's
OOM notifier) for 256 frames at a time before choosing a victim, and the
balloon then stops chasing the host's target until the host changes it
-- Linux's rule, or the worker and the faulting process trade the same
frames. Deflate tells the host before a frame is reused, whether or not
`MUST_TELL_HOST` was negotiated.

**It needs memory to reach the frame allocator.** A `kfree()` used to
return nothing to pmm, which left a deleted `/tmp` file resident on the
host; see "The kernel heap gives a region back once a free empties it".

## The kernel heap gives a region back once a free empties it

Chosen 2026-10-22, for free page reporting: `heap_core.c` only ever
appended regions, so the kernel heap was a high-water mark, and ramfs's
`/tmp` data -- kmalloc'd 4 KiB chunks -- stayed resident on the host
after the file was deleted (150 MiB filled and deleted: QEMU's RSS did
not move).

**What real systems do.** Linux's kmalloc is slab: an empty slab goes
back to the page allocator (SLUB keeps `min_partial` of them), and a
large kmalloc bypasses slab for whole pages that go back on `kfree()`.
tmpfs never uses kmalloc for file data -- its pages are page-cache
pages. glibc trims the top of its heap and `munmap`s chunks it got by
`mmap`; Windows' HeapFree decommits past a threshold. SaunaOS takes two
of those shapes:

- **ramfs's file data is whole frames from pmm** (`chunk_new()`), as
  tmpfs's are pages. A chunk was always exactly one frame; kmalloc only
  added a header that made it two and tied it to a region's lifetime.
- **A region a free leaves wholly free goes back** (`give_back_region()`,
  `heap_os_free()`), which covers every other kmalloc user and makes a
  big kmalloc behave like Linux's large path: its own region, returned
  at `kfree()`.

**Why region edges stop merging, in the kernel only.** Free blocks used
to merge by address across regions, which loses where a region starts.
A region's first header carries its own magic and no merge crosses it
where the platform can take memory back (`heap_os_returns_memory()`).
Ring 3's sbrk cannot shrink, so there regions still merge -- folding a
free tail into the next sbrk is what lets a growing buffer avoid a third
region.

**Why a cushion, and only for small regions.** A region of the 64 KiB
growth unit is kept while the heap's free bytes would be under 256 KiB
without it, so a burst of small kmalloc/kfree does not take and return a
contiguous run every time (pmm's run search is linear). A region bigger
than the cushion always goes back: keeping it would make the cushion
whatever the largest past allocation was. The hot `fd_bounce_alloc()`
buffers are a few KiB and live in kept regions -- except a transfer of
~60 KiB and up, which this rule handed a fresh run on every call and
took back on every free (a 64 KiB read 4x its copy in a KVM guest,
measured 2026-11-01; the ASUS showed no difference). Those are kept by `fd_bounce_free()` itself, one per size
class, rather than by bending the cushion.

**What it still cannot return.** A region with one live block stays, so
a long-lived small allocation pins its 64 KiB. Slab-style per-size pages
would bound that; nothing here measured it worth building.

## Kernel limits are sized from RAM, not settings or rlimits

The kernel's resource tables grow on demand, and the CEILING each one
refuses at is computed from RAM the first time it is asked -- a fraction
of RAM divided by what one entry costs, clamped to a floor (the old
fixed size) and a hard ceiling -- and reported by ONE log line the first
time a request is refused at it (`kernel/include/kernel/klimit.h`):

    limits: fd: open-file descriptions: ceiling of 4017 reached (sized from 255 MiB of RAM) -- refused, and not logged again

As built (2026-10-28), with the values a 256 MiB and a 2 GiB guest got:

| Table | Ceiling | 256 MiB | 2 GiB |
|---|---|---|---|
| open-file descriptions | RAM/16 / sizeof(struct open_file) | 4017 | ~32.2k |
| descriptors per process | an eighth of that | 502 | 4024 |
| ramfs nodes | the mount's byte budget (node + pointer each) | -- | -- |
| path watches | RAM/1024 / a watch, at most 65536 | ~8k | ~63k |
| userfs shares | RAM/8 / (a mount + its 1 MiB read-ahead) | 31 | ~254 |
| strace rings pinned | RAM/64, in KiB, at least 512 | 4 MiB | 32 MiB |
| mmap regions per process | FIXED 1024 | 1024 | 1024 |

**What real systems do.** Linux sizes `fs.file-max` from RAM at boot
(`files_maxfiles_init()`: about 10% of memory at a nominal 1 KiB per
file); tmpfs's `nr_inodes` defaults to half of RAM's pages; inotify's
`max_user_watches` is RAM-scaled (a twenty-fifth of low memory over a
watch's cost, clamped); the per-process fdtable starts at 64 and doubles
(`expand_files()`). Each of those is ALSO a sysctl or an rlimit a person
can change. `vm.max_map_count` is the odd one out: a fixed 65530. NT
bounds its handle tables and pools with pool quota, again tunable.

**SaunaOS copies the RAM-scaled default and deliberately not the knob.**
A sysctl or a new rlimit is a promise to honour a number somebody types,
a page in Settings, and a value that outlives the machine it was right
for -- for a ceiling whose only job is to stop one runaway spending the
kernel heap on metadata, which the RAM-derived value already does on
every machine. The maintainer chose this shape (2026-10-28): no setting,
no rlimit, the table growing up to a RAM-derived ceiling, one line when
it is reached. If a workload ever needs more, the fraction moves in the
code, where its reason is written next to it.

**Why one helper.** The arithmetic is three lines and the log-once is
three more, but five copies of them drift -- a floor forgotten here, a
ceiling that logs per refusal there (the log ring holds a few thousand
lines, CLAUDE.md). `struct klimit` keeps the fraction, the entry cost,
the floor and the hard ceiling side by side at each table, and
`klimit_test_set()` lets a KTEST reach a ceiling without allocating to
it. The process table's own `limit_from_ram()` (scheduler.c) predates it
and was left alone: it sizes a CONTIGUOUS array at boot rather than a
ceiling.

**Why the hard ceilings.** Each is a cost the RAM fraction does not
see: watches are scanned on every write in the machine; a description
index has to fit the int a descriptor stores (it was a short, which a
table past 32767 would have wrapped); Linux's `nr_open` (1M) is the
descriptors' cap too.

**Why mmap regions stay fixed**, as `max_map_count` does: `region_of()`
on every page fault, `overlap_of()` on every mmap and `arena_pick()`'s
hops all scan the list linearly, so a RAM-sized ceiling would buy slower
faults, not more memory, and `mmap_test` can only know the refusal
point as a constant. It is a `KLIMIT_FIXED` so reaching it is still
said. A tree of regions is what would let it move. What made the
ceiling bite was not region count but its spending (2026-11-11): every
anonymous `mmap()` took a slot, so cc1plus's collector, growing by a
mapping at a time, reached 1,024 near 4 GiB. Touching anonymous
regions of one prot now MERGE, as Linux's `vma_merge()` does, so a
growing heap is one region; file and shared regions still take their
own.

**Why ramfs has no node ceiling at all.** Each node already takes its
struct from the mount's byte budget (half of free memory by default);
charging its table pointer too makes the budget the bound, and a full
ramfs refuses a create as a full disk does. The table's comment claimed
it was `.bss` "so the root mounts when the heap is busy" -- stale since
ramfs state became per-mount and `kmalloc`'d; the first table is now
allocated with that state, so a mount that gets its state gets its root.

**Why the strace ceiling counts ring BYTES.** Every arm and trace pins
the tracer's ring until the trace ends, whatever the tracer does; what
a runaway costs is rings, and a count of traces would let one tracer pin
a gigabyte in a single ring as easily as eight small ones.

**What growing past a fixed size cost elsewhere.** The compositor's
event queue is static (pushed from interrupt handlers) and reserved one
notice slot per watch. It now names at most 16 watches and folds any
more into one `WIN_FSWATCH_OVERFLOW` notice that makes toywm re-read
every watched topic -- inotify's `IN_Q_OVERFLOW` -- so a notice is still
never refused.

## W^X for every mapping, and executable memory a program wrote needs `prot_exec`

Picked 2026-11-15, as stage 0 of `docs/design/w16-jit-design.md`: w16's JIT needs
executable memory in a sandboxed process, and `SYS_MMAP` (2026-08-28) had
taken `PROT_WRITE | PROT_EXEC` on an anonymous mapping since it landed --
W^X held for ELF segments and the kernel image, not for anonymous memory.

**What real systems do.** OpenBSD refuses a W|X mapping outright (`mmap`
and `mprotect` answer EACCES; `wxallowed` per mount is the escape) and
gates any `PROT_EXEC` after `pledge()` on the `prot_exec` promise. Linux
allows W|X unless an LSM forbids it (SELinux's `execmem`, PaX's
MPROTECT). Windows offers both: Arbitrary Code Guard refuses new
executable memory for a process that opted in; `VirtualProtect` is the
flip otherwise. A JIT gets its code memory one of three ways: FLIP
(`mprotect`, V8's write-protected code space), MAP TWICE (one object RW
and RX at two addresses: .NET's W^X mode, QEMU's `split-wx`), or a
per-thread switch (Apple's `MAP_JIT` with `pthread_jit_write_protect_np`).

**What SaunaOS does: OpenBSD's rule, enforced for everyone.**
- **W|X is -EACCES in `SYS_MMAP`, `SYS_MPROTECT` and the ELF loader**
  (a segment with PF_W and PF_X). Nothing the build stages had one --
  3,786 ELFs, no RWE `PT_LOAD` or stack -- so the refusal cost nothing to
  turn on, and it is a refusal rather than a warning because a warning
  is what a JIT bug looks like in a log nobody reads.
- **The JIT FLIPS.** `SYS_MPROTECT` was the smallest change (the region
  list already carried `prot`, the fault path already maps NX from it)
  and the guard-page item wanted it anyway; a dual mapping keeps a
  writable alias of the code alive for as long as the code is.
- **`mprotect()` changes ANONYMOUS memory only** (-EACCES otherwise). A
  read-only file page may be the image cache's one frame for every
  process (`kernel/mm/imgcache.c`), and an shm or device page belongs to
  someone else; Linux allows a private file mapping, which a COW copy
  makes safe there and which nothing here needs yet.
- **A frame another address space still shares is never made writable**
  by it: writable becomes COW when the frame's refcount is above one,
  and read-only DROPS COW -- `vmm_fault_in()` breaks COW on any write
  fault, so a COW bit left on an RX page would give it W back on the
  first store.
- **`prot_exec` covers executable memory a program could have WRITTEN**:
  anonymous memory, or a file outside `/bin`, `/lib` and `/tests` (the
  image cache's prefixes). OpenBSD gates every `PROT_EXEC`, but there
  the dynamic loader runs before `main()` calls `pledge()`; here
  `SPAWN_SANDBOX` applies the promises before the first instruction,
  so ld.so's own `mmap` of `/lib/libc.so` would kill webcontent. Gating
  only anonymous memory would leave a sandbox with `wpath` free to write
  a file and map it executable -- W^X through the filesystem.
- **A region split by `mprotect` folds back** when its neighbours have
  one protection again, Linux's `vma_merge()`: a JIT flipping pages one
  at a time holds a region per RUN of one protection, not one per flip.
  `munmap` spans adjacent regions for the same reason.

`PROT_NONE` came later (2026-11-19): "`PROT_NONE` keeps the data, costs
nothing until made accessible, and the arena is 64 TiB" below.

The one exception came later the same day: "A nested function's
trampoline goes on the heap, and an executable stack only when the
executable asks" below.

## A nested function's trampoline goes on the heap, and an executable stack only when the executable asks

Picked 2026-11-19 (the maintainer chose BOTH halves). A GNU C nested
function whose address is taken needs a trampoline -- a few instructions
that load the static chain and jump -- and GCC writes it ON THE STACK,
so it runs only where the stack is executable. Here no stack ever was,
and four cases of the cc corpus died of it.

**What real systems do.** Linux maps the stack executable when the
program's `PT_GNU_STACK` asks for PF_X (and, on x86-64, still when the
header is missing); glibc's `allocate_stack()` then maps thread stacks
`PROT_EXEC` too, and glibc 2.41 refuses to `dlopen()` a library that
asks, since nothing may make a running process's stacks executable
after the fact. OpenBSD never maps an executable stack. GCC 14 added
`-ftrampoline-impl=heap` for Apple silicon, which forbids one too: the
compiler calls `__gcc_nested_func_ptr_created()`/`_deleted()` and libgcc
keeps per-thread pages of trampolines.

**What SaunaOS does: heap by default, Linux's opt-in behind it.**
- **The cross compiler's specs default to `-ftrampoline-impl=heap`**
  (`gcc/config/saunaos.h`, patch 0004), and libgcc builds
  `heap-trampoline.c` for saunaos with one change: the page is mapped
  `PROT_READ|PROT_EXEC` and flipped to `PROT_READ|PROT_WRITE` only while
  a trampoline is written into it, since W^X refuses both at once (the
  JIT's FLIP, above). Each page is its creating thread's
  (`_Thread_local`), so only a signal handler on that thread could meet
  it writable. GCC's caveat stands: a `longjmp` out of the frames that
  made trampolines leaks their slots.
- **`-ftrampoline-impl=stack` still works, where the EXECUTABLE asks.**
  `PT_GNU_STACK` with PF_X makes the process's main stack RWX -- its
  first pages and every page it grows by -- and every `MAP_STACK`
  mapping it makes, which is how tolibc's `pthread_create()` asks for a
  thread stack. Logged at exec (`spawn: PATH asks for an executable
  stack`), the one place W^X is waived. A MISSING header means NX here,
  where Linux says executable. **ld writes the header's flags into a
  linker script's PHDRS only with binutils patch 0002**: the userland
  scripts list their segments, and stock ld gives a scripted
  PT_GNU_STACK with no `FLAGS()` the flags 0 whatever the objects'
  `.note.GNU-stack` or `-z execstack` say -- so the tree's own programs,
  linked by the host's ld, carry 0, which is NX.
- **A library cannot ask.** `dlopen()` refuses one whose `PT_GNU_STACK`
  has PF_X in a program whose stack is not executable (glibc 2.41's
  rule), naming `-ftrampoline-impl=heap`; a program linked `-z
  execstack` loads it. One the program NEEDS still loads, with a warning
  on stderr: the flag is often only an assembly object with no
  `.note.GNU-stack`, and refusing would stop the program for it -- a
  real stack trampoline in it faults.
- **`prot_exec` covers the stack.** Under a sandbox without it a
  `MAP_STACK` mapping stays NX, and a pledge or a sandboxed spawn or exec
  that gives it up makes the main stack and every RWX stack mapping NX
  (`mmap_drop_exec_stack()`).

Why both rather than heap alone: GCC on the machine (`make
native-toolchain`) builds stack trampolines until it is rebuilt with the
new specs, and code compiled elsewhere has them. Why heap first rather
than Linux's way alone: an executable stack is the textbook target of a
stack overflow, and W^X with one named exception is still W^X.

## `PROT_NONE` keeps the data, costs nothing until made accessible, and the arena is 64 TiB

Chosen 2026-11-19, as groundwork for porting a big C++ program (a
JavaScript engine reserves gigabytes it may never touch: V8's pointer
cage, JavaScriptCore's Gigacage, any GC heap) and for thread-stack guard
pages. Linux's shape in each part:

- **A hidden page keeps its frame and its bytes.** x86 cannot make a
  present user page unreadable (short of protection keys), so the PTE
  goes non-present with a software bit, `PAGE_PROTNONE`, and the rest of
  the entry unchanged -- `_PAGE_PROTNONE`. Freeing the frame instead
  would be simpler and is wrong: POSIX says a page made accessible again
  has what it had, and a GC that protects a heap page to catch a stray
  access relies on it.
- **A reservation is not charged to `RLIMIT_DATA` until made
  accessible**, then charged by the `mprotect()`, which fails with
  ENOMEM past the limit and changes nothing. That is Linux's
  `is_data_mapping()` (only writable private memory counts) and its
  commit accounting at `mprotect`. Charging at `mmap` would refuse a
  4 GiB reservation under the browser's 160 MiB tab cap.
- **A hidden page STAYS charged** (`sched_mm.hidden_pages`), which is
  stricter than Linux. There, touch-then-hide takes memory out of the
  limit while it stays resident, and here that limit is the browser's
  per-tab cap. Only a page never touched is free.
- **Anonymous memory only.** A hidden file or shm page is one
  `mprotect()` could not give back (it changes anonymous memory only).
- **`MAP_NORESERVE` is accepted and changes nothing**: every mapping
  here is already a reservation whose frames arrive on first touch.
- **The arena grew from 32 GiB to 64 TiB** (`UADDR_MMAP_LIMIT`, PML4[1]
  to PML4[128]). An untouched range costs no page table, and V8's
  sandbox alone asks for 1 TiB; Linux gives a process 128 TiB. Every
  loop over a mapping's pages skips absent page tables, which made the
  size free.
