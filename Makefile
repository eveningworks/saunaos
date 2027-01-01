# THE BUILD'S OWN CONFIGURATION IS READ BEFORE ANYTHING ELSE IN THIS
# FILE. See the block below for why the position is load-bearing.
#
# .DEFAULT_GOAL is set because the first TARGET in a makefile is what a
# bare `make` builds, and the conf.mk rule below is a target -- without
# this line, `make` would build the config fragment and stop.
.DEFAULT_GOAL := all

# --- QUIET OUTPUT (tools/build/quiet_sh.sh) ---------------------------------
#
# A build prints one short line per step -- Linux kbuild's `  CC  x.o` --
# with every warning and error in full; `make V=1` (or VERBOSE=1) echoes
# every command as it runs, as the build always did. The wrapper is make's
# SHELL, so it sees each recipe line, and .SILENT stops make's own echo.
# Decided here at parse time from the command line, which is why it is an
# `ifneq` and not a deferred `$(if)`.
V ?= $(if $(filter 1,$(VERBOSE)),1,0)
ifneq ($(V),1)
.SILENT:
SHELL := $(CURDIR)/tools/build/quiet_sh.sh
endif

# --- THE TEST LOCK (tools/lib/tree_lock.py) -------------------------------
#
# A test that boots this build reads the tree for minutes, and a rebuild
# under it surfaces as a stale-build 503 or a refused boot, reported as
# a test failure. So make refuses while a test holds the lock -- unless
# it is the holder's OWN make (SAUNAOS_TEST_LOCK_HELD, which the tool
# checks). Only the top-level make asks; `make -n` and `make help` never
# do. `filter-out --%` keeps `--jobserver-auth`'s letters out of the
# dry-run test (the Linux kernel's form).
TREE_LOCK_ASK = $(and $(filter 0,$(MAKELEVEL)),$(if $(findstring n,$(firstword -$(filter-out --%,$(MAKEFLAGS)))),,x),$(filter-out help,$(or $(MAKECMDGOALS),all)))
$(if $(TREE_LOCK_ASK),$(if $(shell python3 tools/lib/tree_lock.py >&2 || echo held),$(error the test lock is held -- see the line above)))

BUILD = build

# --- build.conf's OPTIONS half, and it must be read FIRST -----------
#
# Every setting it carries is a `?=` default further down this file
# (KCMDLINE, GRUB_TIMEOUT, STRIP, COMPRESS, HZ, UBSAN, KASAN,
# DEBUG_PREEMPT, LOCKDEP, DEBUGCON...), and `?=` takes the FIRST
# value it sees -- so an include placed after them silently does
# nothing. That is exactly what happened the first time, and the symptom
# was a `grub_timeout = 5` in the file producing `set timeout=0` in the
# built config, with no error anywhere.
#
# Through a GENERATED FILE rather than a $(shell), because $(shell)
# collapses newlines to spaces and `KCMDLINE ?= video=1920x1080 nokaslr`
# would arrive as two assignments. make remakes an included file and
# re-execs itself, which is the mechanism this relies on -- and unlike
# the .d files it has a REAL RULE, so it never falls through to the
# built-in one that caused the trap documented further down.
#
# The assignments are `?=`, so a command-line variable still wins: the
# file is this checkout's default and `make STRIP=0` is one build.
BUILD_CONF ?= build.conf
# What `make menuconfig` saves: untracked, read on top of BUILD_CONF.
BUILD_LOCAL_CONF ?= build.local.conf
# PROFILE=release: configs/release.conf on top of BUILD_CONF INSTEAD of
# the local file (FreeBSD's KERNCONF shape) -- a profile build is
# committed files alone, which is what lets one be published.
PROFILE ?=
BUILD_CONF_ARGS = $(BUILD_CONF) $(if $(PROFILE),--profile $(PROFILE),--local $(BUILD_LOCAL_CONF))

# FORCE, compared before it is moved: the local file can be DELETED, and
# a vanished prerequisite never remakes anything -- its overrides would
# outlive it. Rewritten only when the answer changed, so make re-execs
# only then.
$(BUILD)/conf.mk: FORCE
	@mkdir -p $(dir $@)
	@python3 tools/build/build_conf.py $(BUILD_CONF_ARGS) --options > $@.tmp \
	    || { rm -f $@.tmp; echo "make: $(BUILD_CONF) or $(if $(PROFILE),configs/$(PROFILE).conf,$(BUILD_LOCAL_CONF)): see the message above" >&2; exit 1; }
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@

-include $(BUILD)/conf.mk

# grub-mkrescue is named grub2-mkrescue on Fedora/RHEL and openSUSE.
# Resolved here rather than documented as a "symlink it yourself" step,
# so `make iso` just works on those distributions.
# Seconds GRUB waits on its menu before booting the default entry. 0
# (the default) draws no menu at all and boots instantly, which is what
# every automated path wants -- `make run MENU=1` asks for the menu, and
# GRUB_TIMEOUT= still overrides both.
GRUB_TIMEOUT ?= $(if $(MENU),5,0)

# Extra words appended to the kernel's GRUB command line, baked into the
# ISO at build time. Empty by default, so every automated path (the boot
# smoke test, ktest, CI, gui_regress) boots exactly as before.
#
#     make iso KCMDLINE="video=1920x1080"
#     make live-iso KCMDLINE="video=1600x900 nokaslr"
#
# This exists so a boot flag can be tried without pressing `e` in the
# GRUB menu and retyping it every boot. Every word the kernel looks for
# is listed in docs/reference/boot-flags.md; nothing here validates them, because
# the kernel matches by substring and an unknown word is simply ignored.
KCMDLINE ?=

# Files for the guest's disk that must never be published, kept in
# todisk/ (ignored by git) and copied over disk.img by tools/build/todisk.py.
#
#     make iso TODISK=1               # seed disk.img, then todisk/ over it
#     make run TODISK=1               # the same, through run's `iso` step
#     make iso TODISK=~/somefolder    # another folder, copied the same way
#
# The disk image only: the live ISO and the USB image are media that get
# published, so they never take it. `make iso` seeds without deleting, so
# the files stay on the image across later plain builds until `make
# clean-disk`. The folder is the guest's root as written.
TODISK ?=
TODISK_DIR = $(if $(filter 1,$(TODISK)),todisk,$(TODISK))

# The serial DEBUG CONSOLE listens only with `debugcon` on the kernel
# command line -- it is an unauthenticated root shell on a serial port
# (kernel/core/debug_console.c). ON by default here, because every test
# tool drives the guest through it; RELEASE media are built with
# PROFILE=release (configs/release.conf: debugcon = no). KCMDLINE is still yours:
# this only appends the word.
DEBUGCON ?= 1

# KDEBUG=1 -- the kernel's own GDB stub (kernel/debug/). `make run`
# adds a second serial port, a TCP socket on localhost:$(KDEBUG_PORT);
# `-serial stdio` is COM1, so it is COM2 and the boot word is
# `kdebug=ttyS1`. Baked into the media like MENU=1: the next plain
# `make iso`/`make run` takes it out again. Then, in another terminal:
#     gdb build/kernel.bin -ex "target remote localhost:1235"
# Not 1234, which is QEMU's own gdbstub under `make debug`.
#
# KDEBUG=net -- the NETWORK transport instead: a second e1000 the
# debugger owns, on its own SLIRP with host udp 127.0.0.1:50000 forwarded
# to it, and a key generated once into build/kdebug.key (so `make clean`
# makes a new one). Then `python3 tools/dev/kdebug_bridge.py`, which reads
# the same file, and the same gdb line as above.
KDEBUG ?=
KDEBUG_PORT ?= 1235
KDEBUG_NET_PORT ?= 50000
KDEBUG_KEY = $(shell mkdir -p $(BUILD) && { test -s $(BUILD)/kdebug.key || \
               od -An -N32 -tx1 /dev/urandom | tr -d ' \n' > $(BUILD)/kdebug.key; } && \
               cat $(BUILD)/kdebug.key)
KDEBUG_NET_WORD = kdebug=net,ip=10.0.2.15,key=$(KDEBUG_KEY)
GRUB_KCMDLINE = $(strip $(KCMDLINE) $(if $(filter 1,$(DEBUGCON)),debugcon) \
                        $(if $(filter 1,$(KDEBUG)),kdebug=ttyS1) \
                        $(if $(filter net,$(KDEBUG)),$(KDEBUG_NET_WORD)))

GRUB_MKRESCUE := $(shell command -v grub-mkrescue 2>/dev/null || command -v grub2-mkrescue 2>/dev/null)
# Without its defaults: the Unifont font, a theme and translations, each under
# a licence of its own, and boot/*.cfg uses none of them.
GRUB_RESCUE_BARE = --fonts= --themes= --locales=

# ccache in front of the compiler when it is installed, and plain gcc
# when it is not -- so a checkout without it builds identically.
#
# It earns its keep on the GATE, not on an ordinary edit: preflight.sh
# and `make verify` both start with `make clean`, so every run is a full
# rebuild of a tree that mostly did not change. Nothing else here is
# affected -- ccache hashes the preprocessed source and the flags, so a
# CFLAGS change correctly misses the cache (which matters, because the
# .d files do NOT track flags; see CLAUDE.md).
CCACHE := $(shell command -v ccache 2>/dev/null)
CC = $(CCACHE) gcc
LD = ld
AR = ar
ASM = nasm

# kernel/include holds the driver/core headers + kapi.h (the boundary
# apps are supposed to stick to). kernel/shell/ is also on the include path so
# core code can reach apps.h to call apps_start(), and so apps can
# include each other's headers if that's ever needed.
# -MMD -MP: emit a .d dependency file alongside each .o (see the
# -include line near the bottom of this file) so changing a header
# rebuilds every .o that includes it, not just files whose own .c
# changed -- see that -include line's comment for the full reasoning
# and kernel/include/api/version.h's generation (tools/build/gen_version.sh) for
# the one subtlety this tracking requires upstream of it.
# -g: DWARF debug info, for GDB -- attached to QEMU's own gdbstub
# (`make debug`) or to the kernel's own stub (`make run KDEBUG=1`,
# docs/design/kdebug-design.md). Without -g GDB only ever sees raw
# addresses -- no function names, no source lines. Kept
# at -O2 (not dropped to -Og/-O0) deliberately -- same binary as
# always, just now carrying symbols; some locals may show "optimized
# out" in GDB, a tradeoff accepted in favor of not needing a second
# build config to keep in sync.
# -fstack-protector-strong + -mstack-protector-guard=global: stack
# canaries (Milestone 2, docs/roadmap/roadmap.md), explicitly off before now.
# `global` (a plain extern uintptr_t __stack_chk_guard, see
# kernel/lib/stack_protector.c) instead of the default `tls` guard --
# GCC's default reads the canary via %fs:0x28, and this kernel never
# sets up a per-CPU/per-thread FS/GS base (no TLS infrastructure
# exists at all, see docs/decisions.md), so the TLS-based default
# would dereference an unconfigured segment. `strong` (not plain
# `-fstack-protector`, and not `-all`) instruments any function with a
# local array or a local whose address is taken -- the same middle
# ground GCC itself recommends over the two extremes.
# ---- header surfaces (see kernel/include/README.md) ----
#
# Three include directories, three audiences, enforced by which -I flags
# each thing is compiled with rather than by convention:
#
#   include/api/     what kernel/shell/ may use -- kapi.h and everything it
#                    aggregates. Anything in here is a promise.
#   include/abi/     the kernel<->userland contract (syscall numbers,
#                    the ELF entry contract). Shared by the kernel and
#                    the freestanding userland/ programs, nobody else.
#   include/kernel/  kernel internals -- paging, the syscall
#                    implementation, driver-private headers, the
#                    filesystem backend vtable. NOT on kernel/shell/'s or
#                    userland/'s include path, so reaching for one is a
#                    compile error rather than a code-review catch.
#
# This is the boundary CLAUDE.md has always described; before the split
# every header sat in one flat directory and nothing enforced it.
API_INCLUDES    = -Ikernel/include/api -Ikernel/include/abi -I$(BUILD)/gen
# The C library's PUBLIC headers, ring 3 only, and FIRST on the include
# path ahead of API_INCLUDES -- which it has to be, because both
# directories contain a `string.h` and an app asking for <string.h>
# means the C library's. The toolkit's is still reachable as
# <kstring.h>; see that file for why it exists.
#
# It is a separate variable rather than another -I on USERLAND_CFLAGS so
# that the shared-source rule can take it back OUT -- see the
# build/userland/shared/ rules near the bottom of this file.
LIBC_INCLUDES   = -Iuserland/libs/libc/include
KERNEL_INCLUDES = $(API_INCLUDES) -Ikernel/include/kernel

# -fno-asynchronous-unwind-tables: nothing in ring 0 unwinds. There is
# no C++, no _Unwind_*, and a panic is resolved on the HOST from DWARF
# (tools/lib/panic_resolve.py), not from .eh_frame at run time -- so the
# tables were 155 KB of an image that is copied into RAM at boot.
# kernel/arch/x86_64/linker.ld discards the section as well, since the flag does not cover
# hand-written .asm and an orphan .eh_frame would land in whichever
# segment ld chose.
# THE TARGET CPU IS NAMED, never the host compiler's default: Ubuntu
# 26.04's GCC defaults to -march=x86-64-v3, and a kernel built with it
# executed a BMI2 shrx in arch_has_rdseed() before its IDT existed --
# a triple fault on QEMU's default CPU (and any pre-Haswell machine).
# Linux pins its own in arch/x86/Makefile for the same reason.
TARGET_ARCH = -march=x86-64 -mtune=generic
CFLAGS = -std=gnu11 -ffreestanding -fstack-protector-strong -mstack-protector-guard=global -fno-pic -fno-pie \
         $(TARGET_ARCH) -mno-red-zone -mcmodel=kernel -mno-mmx -mno-sse -mno-sse2 \
         -fno-asynchronous-unwind-tables \
         -Wall -Wextra -Wframe-larger-than=1024 -O2 -g -c $(KERNEL_INCLUDES) -Ikernel/shell -MMD -MP \
         $(UBSAN_FOR) $(KASAN_FOR) $(KCSAN_FOR) $(DEBUG_PREEMPT_DEFS) $(LOCKDEP_DEFS)

# kernel/shell/ gets a looser frame budget than kernel/ on purpose. The tight
# 1024 above bounds what runs on a PER-PROCESS kernel stack -- i.e. what
# a syscall from ring 3 can reach -- and that is kernel/ only. kernel/shell/ (the
# shell, the WM) runs in the kernel CONTEXT, on its own stack, and three
# of its functions are legitimately 1.4-1.8 KiB of local buffers at the
# top of their call chains (gui_apps_load, shell_main, cmd_parttable).
# 2048 still catches the realistic mistake, which is a new multi-KiB
# buffer declared as a local.
APPS_CFLAGS = $(subst -Wframe-larger-than=1024,-Wframe-larger-than=2048,\
              $(subst -Ikernel/include/kernel,,$(CFLAGS)))

LDFLAGS = -n -T kernel/arch/x86_64/linker.ld -nostdlib

ASMFLAGS = -f elf64 $(if $(filter 1,$(KASAN)),-DSAUNAOS_KASAN)

KERNEL = $(BUILD)/kernel.bin

# WHAT ACTUALLY GOES ON THE MEDIA, which is not always $(KERNEL).
#
# With `option compress = yes` (the default) this is the kernel GZIPPED.
# GRUB decompresses it -- by CONTENT, so the name need not say so, and
# the disk needs `gzio` in its core image (tools/build/install_grub.py).
# Measured: 1.74 MB -> 745 KB, which is ~6 s -> ~2.7 s of every
# `remote.py flash` at the link's 280 KB/s.
#
# A SEPARATE FILE rather than gzipping $(KERNEL) in place, because
# panic_resolve.py, `make debug` and the whole DWARF story want the ELF
# -- and because `remote.py flash` verifies by hashing the local file
# against the machine's, so the two must be the same bytes.
#
# `-n`: NO NAME, NO TIME in the gzip header. The kernel relinks on every
# commit into the same bytes (gen_kernel_id.py), and a header carrying
# kernel.bin's mtime would make this file -- what a machine with gzio
# installs -- differ anyway, and every update a full restart again.
KERNEL_MEDIA = $(BUILD)/kernel.media

$(KERNEL_MEDIA): $(KERNEL) $(BUILD)/.compress-flag
	@if [ "$(COMPRESS)" != "0" ]; then \
	    gzip -9 -n -c $(KERNEL) > $@ && \
	    echo "  kernel.media `stat -c%s $@` bytes (gzip -9; GRUB unpacks it)"; \
	else \
	    cp $(KERNEL) $@ && \
	    echo "  COMPRESS=0: kernel.media is the plain ELF, `stat -c%s $@` bytes"; \
	fi
ISO = saunaos.iso

# A separate, genuinely writable raw disk image for kernel/drivers/ata.c
# + fs.c's persistent filesystem -- NOT part of the ISO above, which
# GRUB/QEMU only ever mount as a read-only CD-ROM (El Torito). Created
# once and then left alone by every other target (including `clean` --
# see below) so files written during one `make run` are still there the
# next time, exactly the point of it existing.
#
# 9GiB, sparse -- grown from the original 1MiB when TFS2's on-disk
# format switched from one fixed-size inline data blob per file to a
# real block allocator + indirect pointers, specifically to support
# multi-gigabyte files (see kernel/fs/tfs.c's FS_DISK_TOTAL_BYTES,
# which MUST match this). `truncate` makes a sparse file -- the actual
# bytes on YOUR disk only grow as SaunaOS actually writes into the
# image, not upfront, so creating this doesn't eat 9GiB of real space
# by itself (most filesystems support sparse files; if yours doesn't,
# this will actually allocate the full 9GiB up front).
#
# IMPORTANT: this rule only runs if disk.img doesn't already exist (see
# below) -- an existing 1MiB disk.img from before this change will NOT
# be auto-grown by `make`. TFS2's on-disk format also changed
# incompatibly at the same time (see tfs.c's top-of-file warning), so
# there's no upgrade path for an old image anyway: run `make clean-disk`
# once (wipes disk.img -- existing saved files are lost either way) to
# get a fresh, correctly-sized one.
DISK_IMG = disk.img

# userland programs (see the "Process isolation" section of README.md)
# -- plain freestanding binaries, no
# kernel-specific flags like -mcmodel=kernel needed since these run in
# ordinary ring-3 user space, not as part of the kernel image.
# -fpie -mcmodel=small, NOT -mcmodel=large: PIE code reaches every
# global RIP-relatively, so the 2 GiB constraint is on the image's SPAN,
# not its placement -- the binaries still link at VMM_USER_BASE
# (512GiB) and nothing in the address map moved (dynlink Stage 1).
# The one thing that could not survive the switch was the *ABS* TLS
# geometry symbols; they are data now (userland/libs/rt/link.ld's QUADs).
# The stack canary is GCC's default TLS guard, %fs:0x28 -- each thread's
# TCB holds a copy, seeded from the kernel's AT_RANDOM (rt/tls.c). rt/ and
# ld-toy run BEFORE %fs is set, so they keep the `global` guard, which
# reads userland/libs/rt/stack_chk.c's __stack_chk_guard (the same value);
# every userland ELF links that object for it and for __stack_chk_fail.
USERLAND_GUARD = -mstack-protector-guard=tls
$(BUILD)/userland/libs/rt/%.o $(BUILD)/userland/libs/ldso/%.o: USERLAND_GUARD = -mstack-protector-guard=global
# NOTE the deliberate asymmetry with CFLAGS above: userland ELFs are
# built WITHOUT -mno-mmx/-mno-sse/-mno-sse2, so ring-3 code gets real
# hardware floating point and SSE. The kernel (and kernel/shell/, which is ring
# 0 here) keeps them, and that split is the whole design -- Linux builds
# its own kernel with these same flags and brackets the rare kernel-side
# SIMD in kernel_fpu_begin()/kernel_fpu_end(); Windows requires
# KeSaveExtendedProcessorState() for the same reason. See
# kernel/include/kernel/fpu.h for why copying that split matters here:
# with SSE on, GCC emits XMM in ordinary code (struct copies, inlined
# memcpy), so an FP-enabled kernel would need an FXSAVE on every
# interrupt vector rather than only where the scheduler swaps processes.
USERLAND_CFLAGS = -std=gnu11 -ffreestanding -fstack-protector-strong $(USERLAND_GUARD) -fpie $(TARGET_ARCH) \
                   -mno-direct-extern-access -Wa,-mrelax-relocations=no \
                   -mno-red-zone -mcmodel=small -ftls-model=local-exec \
                   -Wall -Wextra -Wframe-larger-than=2048 -O2 -g -c $(LIBC_INCLUDES) $(API_INCLUDES) -Iuserland -Iuserland/libs \
                   -ffunction-sections -fdata-sections -MMD -MP \
                   -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables $(UBSAN_FOR)
# -Wa,-mrelax-relocations=no: userland links ABOVE 4 GiB (rt/link.ld,
# ldso/link.ld), where ld's GOTPCRELX relaxation to a 32-bit immediate
# cannot hold the address. binutils 2.42 (Ubuntu 24.04) fails the link
# with `failed to convert GOTPCREL relocation` instead of keeping the GOT
# slot, so every ELF fails. Plain GOTPCREL rules out only that form: ld
# still turns the load into a direct `lea`, so static links pay nothing.
#
# -ftls-model=local-exec: a `__thread` variable is reached as a fixed
# offset from %fs and nothing else. Right for EXECUTABLES; objects
# destined for a shared library (dynlink Stage 3) compile separately
# with initial-exec, because local-exec assumes the block the linker
# itself laid out. See userland/libs/rt/tls.c.
#
# -Wframe-larger-than for RING 3: this tree's frames stay small. The
# stack grows for a fault anywhere in its 8 MiB and has a 1 MiB guard
# below (Linux's stack_guard_gap, the Stack Clash fix), so a big frame is
# no longer fatal by itself -- the warning names a function that would
# spend the stack, which is still worth knowing. 2048 rather than the
# kernel's 1024 because a kernel stack is shared with an interrupt frame.
# That last flag stops GCC rewriting a hand-written copy loop into a
# call to memcpy(). It matters only in userland, and only since
# userland/libs/libc/string.c started providing a real memcpy: the rewrite
# applied to k_memcpy's own loop would make memcpy() call k_memcpy()
# call memcpy() forever. It would LINK -- every symbol resolves -- and
# blow the stack at runtime with no obvious cause. The kernel needs no
# such flag, because it defines no memcpy at all, so there the same
# rewrite is a loud undefined reference instead. -ffreestanding does
# not promise this on its own; Linux passes the same flag for the same
# reason. NOTE this is a CFLAGS change, which the .d files do not
# track -- `make clean` after touching it (see CLAUDE.md).
#
# -fno-asynchronous-unwind-tables: the tree's C programs carry no
# .eh_frame. Nothing reads one -- ucrash.c backtraces by scanning the
# stack against .symtab -- and keeping them cost every program ~14%
# once link.ld began KEEPing .eh_frame for C++ (docs/design/cc-design.md,
# stage 2). EXCEPT libc, below: a C++ program throws THROUGH it, out of
# a qsort()/bsearch() comparator or a pthread_once() routine, and an
# unwinder that meets a frame with no table calls std::terminate().
# glibc builds the same files with tables for the same reason. AND
# rt/tls.o: a DYNAMIC program takes libc from libc.so, and with no
# .eh_frame input at all ld writes link-dyn.ld's PT_GNU_EH_FRAME empty
# AT ADDRESS 0 (docs/conventions/build.md; initfini_dyn_test checks).
# tls.o because crt0 always calls its __rt_tls_init, so one 96-byte
# table survives --gc-sections in every executable; all of rt would add
# sys.o's 4 KB to each dynamic program. A program x86_64-saunaos-gcc
# builds keeps gcc's default, tables on.
$(BUILD)/userland/libs/libc/%.o $(BUILD)/userland-pic/libs/libc/%.o \
$(BUILD)/userland/libs/rt/tls.o: USERLAND_CFLAGS += -fasynchronous-unwind-tables
# --- userland source layout ------------------------------------------
#
# userland/ is split by ROLE, and the split is load-bearing rather than
# cosmetic -- the build derives what to build, and where to seed it,
# from which directory a file is in:
#
#   libs/   the LIBRARIES, one directory each, headers beside their code:
#             libs/rt/     the C runtime every ring-3 program starts
#                          through (crt0.asm, sys.c = libsys, stack_chk.c,
#                          sigtramp.c, link.ld)
#             libs/libc/   the C library (its public headers in include/)
#             libs/ldso/   the dynamic loader, /lib/ld-toy.so
#             libs/base/ libs/net/ libs/media/ libs/ui/  the toolkit, as
#                          four libraries IN AN ORDER (below, "the
#                          toolkit libraries"): /lib/lib<name>.so each
#   apps/   windowed programs, ONE DIRECTORY EACH, under a CLASS:
#             apps/system/<name>/ -> /bin/wm/system/<name>  (the desktop's own)
#             apps/apps/<name>/   -> /bin/wm/apps/<name>    (Notepad, Terminal)
#             apps/demos/<name>/  -> /bin/wm/demos/<name>   (Shapes, UI Demo)
#           and savers/, wallpapers/ the same way. The class directory
#           is the destination, so WHICH class a program belongs to is
#           stated by where it lives rather than in a table. Every .c in
#           the program's directory is linked into it; <name>.c holds
#           main(); its component.mk says what else it links (below).
#   services/  what init or inetd starts that is not a GUI program
#           (init, netd, logd, fontd, telnetd ...), ONE DIRECTORY EACH:
#             services/<name>/ -> /bin/<name>
#   utils/  command-line programs, ONE FILE EACH -> /bin/<name>; a
#           command of several files is a directory, as a service is
#           (utils/w16/, utils/webcontent/)
#   drivers/  ring-3 drivers: drivers/snd/<chip>.c -> /lib/snd/<chip>.so
#   desklets/ the desktop's widgets: desklets/<id>.c -> /lib/desklets/<id>.so,
#           dlopen'd by /bin/wm/system/desklets (ui/udesklet.h)
#   common/   code several programs link that is no one program's part
#           (w16prefs, upd) -- named in each one's EXTRA, not an archive
#   tests/  single-mechanism diagnostics -> seeded to /tests
#
# LIBRARY directories (libs/*, common) produce objects only. utils/
# and tests/ produce one ELF per .c file; apps/, services/ and the
# directories under utils/ one ELF per directory with a component.mk.
# No list to maintain -- which is the point. /bin vs /tests is a real
# distinction docs/reference/filesystem-layout.md enforces through
# tools/checks/check_layout.py, and it used to be restated here as two
# hand-written lists plus 29 FOO_ELF variables that could drift from
# them. Now the directory IS the statement.
#
# Note tests/ holds windowed diagnostics too (winclient, uiclient): the
# directories name a DESTINATION, and those two exercise the windowing
# protocol rather than being programs a user wants offered.

# --- component manifests (docs/design/tree-design.md, stages 3 and 4) --------
#
# A GUI program is a directory userland/apps/<class>/<name>/ holding a
# component.mk, a service userland/services/<name>/ and a command of
# several files userland/utils/<name>/ the same way; the manifest says
# only what the directory does not:
#
#   EXTRA      = objects from OUTSIDE the directory, as stems under
#                userland/ (common/w16prefs, $(DOOM_PORT_OBJS))
#   ULIBS      = shared libraries beyond libc.so and the toolkit's four
#   INSTALL_AS = the on-disk name, when it is not <name>
#   NEEDS_PORT = the vendored port it is useless without; NOGPL=1 drops
#                the program when that port is GPL-only
#
# Each manifest is included with those four reset, then copied into the
# per-program keys the link and seed rules already read -- EXTRA_OBJS_<name>
# (the directory's other .c files, then EXTRA), ULIB_SO_<name>,
# SEED_NAME_<stem>, NEEDS_PORT_<name> -- through $(value), so every one
# stays DEFERRED: an EXTRA naming $(DOOM_PORT_OBJS), defined further
# down, expands when it is used, not here. Keyed by bare <name> as
# EXTRA_OBJS_ always was, so utils/screenshot.c links the Screenshot app's
# settings code exactly as before. tools/checks/check_components.py
# refuses a manifest setting anything else, or a program directory
# without one.
COMPONENT_MKS  = $(sort $(wildcard userland/apps/*/*/component.mk userland/apps/*/*/*/component.mk \
                                   userland/services/*/component.mk userland/utils/*/component.mk))
COMPONENT_VARS = EXTRA ULIBS INSTALL_AS NEEDS_PORT
component_name = $(notdir $(patsubst %/,%,$(dir $(1))))
define component_capture
EXTRA_OBJS_$(2) = $$(patsubst userland/%.c,%,$$(filter-out $(1)$(2).c,$$(wildcard $(1)*.c))) $(value EXTRA)
$(if $(value ULIBS),ULIB_SO_$(2) = $(value ULIBS))
$(if $(value INSTALL_AS),SEED_NAME_$(patsubst userland/%,%,$(1))$(2) = $(value INSTALL_AS))
$(if $(value NEEDS_PORT),NEEDS_PORT_$(2) = $(value NEEDS_PORT))
endef
load_component = $(foreach v,$(COMPONENT_VARS),$(eval $(v) =))$(eval include $(1))$(eval $(call component_capture,$(dir $(1)),$(call component_name,$(1))))
$(foreach f,$(COMPONENT_MKS),$(call load_component,$(f)))
$(foreach v,$(COMPONENT_VARS),$(eval $(v) =))
COMPONENT_PROGRAMS = $(foreach f,$(COMPONENT_MKS),$(dir $(f))$(call component_name,$(f)).c)

# Every program source, and the ELF it builds to. A new command-line
# program is a .c file in utils/ or tests/; a new GUI program a directory
# under apps/<class>/, a new service one under services/ -- the same
# reasoning as C_SOURCES's recursive discovery below. utils/ is read ONE
# LEVEL deep: the .c files of utils/<name>/ are that program's parts.
USERLAND_PROGRAMS_ALL = $(sort $(wildcard userland/utils/*.c)) \
                        $(shell find userland/tests -name '*.c' 2>/dev/null | sort) $(COMPONENT_PROGRAMS)
USERLAND_PROGRAMS = $(filter-out $(if $(filter 1,$(NOGPL)),$(NOGPL_DROPS)),$(USERLAND_PROGRAMS_ALL))
USERLAND_ELVES    = $(patsubst userland/%.c,$(BUILD)/userland/%.elf,$(USERLAND_PROGRAMS))

# --- NOGPL=1: a build with no GPL code in it ---------------------------
#
# EVERY VENDORED PORT DECLARES ITS LICENCE HERE, as an SPDX expression of
# ids joined by OR -- tools/checks/check_licenses.py holds each line against the
# port's own licence file, and refuses a port with no line. The vendored
# trees stay byte for byte, which is why the declaration is not a file
# inside them.
PORT_LICENSE_cjson   = MIT
PORT_LICENSE_yescrypt = BSD-2-Clause
PORT_LICENSE_dash    = BSD-3-Clause
PORT_LICENSE_doom    = GPL-2.0-or-later
PORT_LICENSE_mbedtls = Apache-2.0 OR GPL-2.0-or-later
PORT_LICENSE_netsurf        = GPL-2.0-only
PORT_LICENSE_libcss         = MIT
PORT_LICENSE_libdom         = MIT
PORT_LICENSE_libhubbub      = MIT
PORT_LICENSE_libnsbmp       = MIT
PORT_LICENSE_libnsgif       = MIT
PORT_LICENSE_libnspsl       = MIT
PORT_LICENSE_libnsutils     = MIT
PORT_LICENSE_libsvgtiny     = MIT
PORT_LICENSE_expat          = MIT
PORT_LICENSE_libparserutils = MIT
PORT_LICENSE_libwapcaplet   = MIT
PORT_LICENSE_indeo3         = LGPL-2.1-or-later
PORT_LICENSE_nukedopl3      = LGPL-2.1-or-later
PORT_LICENSE_stbvorbis      = MIT
PORT_LICENSE_sdl3           = Zlib
PORT_LICENSE_sdl2compat     = Zlib
# A KERNEL port (kernel/third_party/<port>/upstream/) is linked into the
# kernel, which NOGPL=1 cannot leave out -- so check_licenses.py refuses
# a GPL-only one outright.
PORT_LICENSE_uacpi          = MIT

# ...and the programs built from it, under userland/ without the .c.
# DECLARED, not read off EXTRA_OBJS_<program>: those are defined further
# down, and `all:` above them expands its prerequisites as it is read --
# so a list derived from them is empty there (the trap the "deferred"
# rule at the top of this file is about).
PORT_PROGRAMS_netsurf = tests/nsmonkey utils/webcontent/webcontent
PORT_PROGRAMS_doom    = apps/apps/doom/doom

# GPL-ONLY means every alternative is GPL or AGPL. A dual licence with a
# permissive option (Mbed TLS) is not, and LGPL is not: it is a library
# licence a closed program may link. So NOGPL=1 drops what a closed
# product could not ship -- the programs of every GPL-only port (Yocto's
# INCOMPATIBLE_LICENSE, decided by the declared licence) -- and seed then
# leaves out any desktop entry whose program was not built.
# tools/runners/preflight.sh builds it and fails if ANYTHING was compiled from a
# GPL-only port, which is what catches a program missing from the list.
PORTS          = $(patsubst userland/third_party/%/upstream,%,$(wildcard userland/third_party/*/upstream))
KERNEL_PORTS   = $(patsubst kernel/third_party/%/upstream,%,$(wildcard kernel/third_party/*/upstream))
GPL_ONLY_PORTS = $(foreach p,$(PORTS),$(if $(filter-out GPL-% AGPL-% OR,$(PORT_LICENSE_$(p))),,$(p)))
# A GUI program declares its port in its component.mk (NEEDS_PORT): the
# ones built from it (DOOM) and the ones that are MIT but show nothing
# without it (the Web Browser: every page is /bin/webcontent's; Help and
# System Update fall back to drawing Markdown themselves, so they stay).
NOGPL_DROPS    = $(foreach p,$(GPL_ONLY_PORTS),$(patsubst %,userland/%.c,$(PORT_PROGRAMS_$(p)))) \
                 $(foreach f,$(COMPONENT_PROGRAMS),$(if $(filter $(GPL_ONLY_PORTS),$(NEEDS_PORT_$(basename $(notdir $(f))))),$(f)))

# For tools/runners/preflight.sh's NOGPL=1 gate: which ports must not appear.
gpl-only-ports:
	@echo $(GPL_ONLY_PORTS)
.PHONY: gpl-only-ports

# The handful of programs whose on-disk name isn't their file name --
# exceptions spelled once each, instead of a name column on every entry
# of a list. A GUI program says it in its component.mk (INSTALL_AS:
# terminal -> uterm, gfxdemo -> shapes); the rest are here:
#   tests/echo        -> echo_test  a syscall exercise, not echo(1)
#
# KEYED BY PATH UNDER userland/, NOT BY BASENAME, and that is not
# decoration. It was `SEED_NAME_echo` until /bin/echo was written --
# whereupon the rename meant for the syscall exercise in tests/ captured
# the real echo(1) in bin/ as well, and seeded it to /bin/echo_test.
# Nothing failed: the build was green, `ls /bin` looked plausible, and
# the only symptom was `echo` reporting "Unknown command" at a prompt
# where every other new program worked. A rename table addressed less
# specifically than the thing it renames will eventually rename
# something else.
SEED_NAME_tests/echo        = echo_test

# The on-disk name for one ELF path: its override if it has one, else
# its own basename. The override is looked up by the ELF's path under
# build/userland/ ("tests/echo"), so a name is only ever renamed where
# it was meant to be.
seed_name = $(or $(SEED_NAME_$(basename $(subst $(BUILD)/userland/,,$(1)))),$(basename $(notdir $(1))))
# The class directory of a GUI program's ELF: apps/<class>/<name>/<name>.elf.
app_class = $(patsubst %/,%,$(dir $(patsubst %/,%,$(dir $(subst $(BUILD)/userland/apps/,,$(1))))))

# Seed directory for the writer tools' `sync` (reached through
# tools/build/seed_disk.py, which probes the image's format) -- see the
# `seed` target below and docs/decisions.md. Not committed as a
# generic directory: SEED_DIR/sync/bin/* are build-generated copies of
# each userland ELF, staged fresh by the `seed` target's own recipe
# every build, not tracked source files.
SEED_DIR = seed

# The PCI ID Database (pci-ids.ucw.cz), bundled rather than fetched or
# read from the build host, so a build is reproducible and works
# offline. Read at runtime by /bin/lspci to turn 8086:7010 into "Intel
# Corporation 82371SB PIIX3 IDE"; the `seed` target below stages it to
# /usr/share/hwdata/pci.ids on the disk image, the same path Linux
# distributions use. NOT MIT -- redistributed under its 3-clause BSD
# option, see LICENSE. Refreshing it is a deliberate commit: download a
# new copy from https://pci-ids.ucw.cz/v2.2/pci.ids over data/pci.ids.
PCI_IDS = data/pci.ids

# The USB ID database, on exactly the same terms as pci.ids above --
# same directory, same seed step, same path a Linux distribution uses,
# and the same licence choice. Read at runtime by /bin/lsusb to turn
# 0627:0001 into "Adomax Technology Co., Ltd". NOT MIT -- upstream
# (https://www.linux-usb.org/usb-ids.html) offers it under either GPL v2
# or later or the 3-clause BSD Licence, and this repo redistributes it
# under the BSD option, see LICENSE. Refreshing it is a deliberate
# commit: download a new copy from https://www.linux-usb.org/usb.ids
# over data/usb.ids.
USB_IDS = data/usb.ids

# Source discovery is RECURSIVE and automatic: every .c under kernel/
# or kernel/shell/ is compiled, and every .asm under kernel/ is assembled, with
# build/ mirroring the source tree. Adding a directory needs no Makefile
# edit at all.
#
# It used to be one hand-written wildcard + pattern rule + mkdir target
# per directory, which is a tax paid every time the tree grows -- both
# apps/wm/ and apps/ui/ needed that treatment when they appeared, and
# the reshape into kernel/arch, kernel/mm, kernel/proc, kernel/fs and
# kernel/lib would have needed five more. `find` costs one subprocess
# per build and removes the whole category.
#
# The one thing to know: a .c file anywhere under kernel/ is
# now IN the kernel image. There's no "scratch file in the source tree"
# that the build ignores -- put throwaway code somewhere else.
# --- loadable modules (docs/design/modules-design.md) ----------------------
# build.conf says which drivers are MODULES (a .ko in /lib/modules,
# loaded at boot by PCI match, from /etc/modules, or by `modload`);
# everything else is in the image. tools/build/build_conf.py resolves the
# names to files and REFUSES an unknown one. modules/*.c -- the test
# modules -- are always modules; they are outside kernel/ because every
# .c under kernel/ is in the image. Evaluated once (:=): a python call
# per reference would be paid dozens of times.
# BUILD_CONF is set at the top of this file, with the conf.mk include
MODULE_DRIVER_SOURCES := $(shell python3 tools/build/build_conf.py $(BUILD_CONF_ARGS) || echo BUILD_CONF_ERROR)
# Not for the goals that repair or ignore it: menuconfig offers to set a
# broken local file aside, and clean/help build nothing from it.
CONF_EXEMPT_GOALS = menuconfig clean help
ifneq ($(filter BUILD_CONF_ERROR,$(MODULE_DRIVER_SOURCES)),)
ifneq ($(MAKECMDGOALS),)
ifeq ($(filter-out $(CONF_EXEMPT_GOALS),$(MAKECMDGOALS)),)
CONF_BROKEN_OK = 1
endif
endif
ifndef CONF_BROKEN_OK
$(error $(BUILD_CONF) or $(if $(PROFILE),configs/$(PROFILE).conf,$(BUILD_LOCAL_CONF)): see the message above)
endif
endif
MODULE_SOURCES := $(MODULE_DRIVER_SOURCES) $(sort $(wildcard kernel/samples/modules/*.c))
MODULE_KOS     := $(foreach s,$(MODULE_SOURCES),$(BUILD)/modules/$(basename $(notdir $(s))).ko)
MODULE_ALIAS   := $(BUILD)/modules/modules.alias
# The large code model is what lets a module's frames sit anywhere
# (kernel/include/kernel/module.h); every other flag is the kernel's.
# KASAN=1: no global redzones in a module -- nothing runs a module's
# constructors, so they would never be registered.
MODULE_CFLAGS = $(subst -mcmodel=kernel,-mcmodel=large,$(CFLAGS)) \
                $(if $(filter 1,$(KASAN)),--param asan-globals=0) \
                $(if $(filter 1,$(KCSAN)),-fno-sanitize=thread)

# uACPI, the vendored AML interpreter (docs/design/aml-design.md, stage 4):
# upstream/ is the release byte for byte (tools/fetch/uacpi_vendor.py),
# glue/ our configuration headers, and kernel/acpi/uacpi_*.c the
# callbacks. Its own test suite runs on the HOST
# (tools/hostchecks/uacpi_hostcheck.py), never in the kernel. The
# loop-distribution flag keeps GCC from turning a copy loop into a call
# to the memcpy() the kernel does not have (glue/uacpi_libc.h).
UACPI_DIR   = kernel/third_party/uacpi
UACPI_FLAGS = -I$(UACPI_DIR)/upstream/include -I$(UACPI_DIR)/glue \
              -DUACPI_OVERRIDE_LIBC -DUACPI_NATIVE_ALLOC_ZEROED -DUACPI_PLAIN_LOG_BUFFER_SIZE=256
$(BUILD)/$(UACPI_DIR)/upstream/%.o: CFLAGS += $(UACPI_FLAGS) -fno-tree-loop-distribute-patterns
$(BUILD)/kernel/acpi/uacpi_%.o: CFLAGS += $(UACPI_FLAGS)

C_SOURCES   = $(filter-out $(MODULE_SOURCES) $(UACPI_DIR)/upstream/tests/%,$(shell find kernel -name '*.c' | sort))
ASM_SOURCES = $(shell find kernel -name '*.asm' | sort)

C_OBJECTS   = $(patsubst %.c,   $(BUILD)/%.o, $(C_SOURCES))
ASM_OBJECTS = $(patsubst %.asm, $(BUILD)/%.o, $(ASM_SOURCES))

.PHONY: all clean clean-disk iso run debug help version seed test verify menuconfig

# The build's options and drivers in a text UI (tools/build/menuconfig.py):
# it SAVES TO $(BUILD_LOCAL_CONF), untracked, and writes $(BUILD_CONF)
# itself only on its S key -- so an experiment cannot be committed by
# accident.
menuconfig:
	@python3 tools/build/menuconfig.py $(BUILD_CONF) --local $(BUILD_LOCAL_CONF) --build $(BUILD)

# Regenerates kernel/include/api/version.h from VERSION (see
# tools/build/gen_version.sh) -- listed first so it always runs before
# anything gets compiled. Always considered out of date (.PHONY), so
# every `make all`/`make iso` re-embeds whatever VERSION currently
# holds -- but this step never changes VERSION itself; see
# tools/build/set_version.sh for the separate, deliberate step that does
# (starting a new dev round or cutting a release, not on every build
# or even every change -- see docs/decisions.md).
#
# Used to force-delete build/apps/about.o and build/apps/shell.o here,
# because this Makefile didn't track header dependencies at all (no
# -MMD/-MP) and version.h changing alone would never otherwise trigger
# anything to recompile. Now that -MMD/-MP is on (see CFLAGS above and
# the -include line near the bottom of this file), that's handled
# generically -- any .o whose .c (transitively) includes version.h
# rebuilds automatically once it actually changes. gen_version.sh is
# deliberately idempotent (only touches version.h's mtime when
# VERSION's value actually changed) specifically so this doesn't
# regress into "every file that includes kapi.h rebuilds on every
# single build" -- see that script's top comment.
# AND IT RUNS AT PARSE TIME, which is the only point early enough.
#
# As a prerequisite of `all` it was RACING the compilation it was meant
# to precede: with -j16 make builds `version` and the object tree as
# independent prerequisites concurrently, so a .o could be compiled
# against the PREVIOUS version.h. The symptom was that every program's
# embedded version was one build stale after a commit -- `make iso`
# twice fixed it, which is why iso_guard.py's advice has always been
# "run it again and it will be current". A second build should not be
# part of anyone's mental model.
#
# $(shell) here runs while the Makefile is being READ, before make
# evaluates a single dependency or starts a job, so version.h is already
# correct when the graph is built. The variable is never used; assigning
# it is just how a shell command runs at parse time.
VERSION_GEN := $(shell sh tools/build/gen_version.sh >/dev/null 2>&1 && echo ok)

# THE TIMER'S BUILD OPTIONS, as build/gen/kconfig.h -- build.conf's
# `option hz/tick/highres`, or `make HZ=250` for one build. Generated at
# parse time for the reason version.h is, and rewritten only when a value
# changed, so the .d files rebuild exactly what includes it. A value
# outside the known set stops the build here rather than reaching C.
HZ      ?= 1000
TICK    ?= idle
HIGHRES ?= 1
KCONFIG_GEN := $(shell sh tools/build/gen_kconfig.sh '$(HZ)' '$(TICK)' '$(HIGHRES)' $(BUILD)/gen/kconfig.h 2>&1 || echo FAILED)
$(if $(findstring FAILED,$(KCONFIG_GEN)),$(error $(KCONFIG_GEN)))

# THE BOOT WORDS bootcfg and the Boot Manager accept, as
# build/gen/bootwords.h -- parsed out of docs/reference/boot-flags.md's table, the
# only list of them there is. Parse time for the reason kconfig.h is;
# rewritten only when the table changed.
BOOTWORDS_GEN := $(shell QUIET_LABEL=no python3 tools/gen/gen_bootwords.py --out $(BUILD)/gen/bootwords.h 2>&1 || echo FAILED)
$(if $(findstring FAILED,$(BOOTWORDS_GEN)),$(error $(BOOTWORDS_GEN)))

# The target stays for `make version` by hand. NOTHING DEPENDS ON IT any
# more: the parse-time call above has already run by the time any rule is
# considered, and leaving it as a prerequisite made gen_version.sh run a
# SECOND time DURING the build -- rewriting the stamps after kernel.bin
# had linked, so iso_guard.py correctly called the fresh image stale.
version:
	@sh tools/build/gen_version.sh

# FIVE OF THESE ARE STILL EMPTY HERE -- see the second `all:` line
# beside SND_PLUGINS, which is what actually builds them.
all: $(KERNEL) $(USERLAND_ELVES) $(LDSO) $(DYNLIBS) $(SND_PLUGINS) $(LIBC_SO) $(TOOLKIT_SO) $(MODULE_KOS) $(MODULE_ALIAS)

# One explicit rule per module source, because the sources come from
# two trees (kernel/drivers/ and kernel/samples/modules/) and a pattern rule cannot
# say that. The .ko is the .o with its DWARF stripped -- the loader
# needs the symbol table and nothing else, and /lib/modules is on the
# disk.
define MODULE_RULE
$$(BUILD)/modules/$(basename $(notdir $(1))).o: $(1) $$(BUILD)/.sanitize-flag
	@mkdir -p $$(dir $$@)
	$$(CC) $$(MODULE_CFLAGS) $$< -o $$@
endef
$(foreach s,$(MODULE_SOURCES),$(eval $(call MODULE_RULE,$(s))))

$(BUILD)/modules/%.ko: $(BUILD)/modules/%.o
	objcopy --strip-debug $< $@

$(MODULE_ALIAS): $(MODULE_KOS) kernel/core/kexports.c tools/gen/gen_modalias.py
	python3 tools/gen/gen_modalias.py --exports kernel/core/kexports.c --out $@ $(MODULE_KOS)

help:
	@echo "SaunaOS -- available targets:"
	@echo "  all            Build kernel.bin and the userland test ELFs (default)"
	@echo "  sdk            Stage the SDK (headers, libc.a, crt objects) in build/sysroot (part of all)"
	@echo "  toolchain      Build the x86_64-saunaos cross GCC into toolchain/local (EXTRAS=1"
	@echo "                 fetches its GPL-3 source first; kept by make clean)"
	@echo "  native-toolchain  Build GCC, binutils and GNU make that run ON SaunaOS into"
	@echo "                 toolchain/native; every later image carries them in /usr (not under NOGPL=1)"
	@echo "  scummvm        Cross-build ScummVM (SDL stage 4) into toolchain/scummvm (EXTRAS=1"
	@echo "                 fetches its source); every later image carries it in /usr (not under NOGPL=1)"
	@echo "  iso            Build saunaos.iso, a bootable GRUB ISO (implies all)"
	@echo "  run            Boot SaunaOS in QEMU with an SDL window (the DISK, once"
	@echo "                 it carries GRUB; BOOT=cd for the ISO -- implies iso)"
	@echo "  usb-image      Build saunaos-usb.img -- compact, self-booting, for dd to a USB stick"
	@echo "  live-iso       Build saunaos-live.iso -- carries a filesystem image, boots with NO disk"
	@echo "  V=1            On any of them: print every command as it runs (VERBOSE=1 too);"
	@echo "                 by default each step is one short line, warnings and errors in full"
	@echo "  NOGPL=1        On any of them: leave out every program built from GPL-only code"
	@echo "                 (today DOOM) -- docs/guides/building.md, \"A build with no GPL code\""
	@echo ""
	@echo " Any of the three ISO targets can BAKE IN boot flags, so they need not be"
	@echo " typed into the GRUB menu every boot -- docs/reference/boot-flags.md lists every word:"
	@echo "   make iso KCMDLINE=\"video=1920x1080 nokaslr\""
	@echo "   video= goes up to 3840x2160 and works on EVERY VGA= below now (std"
	@echo "   included, through the bochs driver). A WINDOW still caps at 1920x1080."
	@echo ""
	@echo " THERE IS ONE RUN TARGET. Everything that used to be its own run-* target is a"
	@echo " variable on it, so any COMBINATION works without a target per combination:"
	@echo "   make run KVM=1            KVM instead of TCG emulation (needs /dev/kvm;"
	@echo "                             port-I/O-heavy paths can get SLOWER, so do not"
	@echo "                             compare throughput numbers against plain run)"
	@echo "   make run VIRTIO=1         virtio for EVERY device class below -- disk,"
	@echo "                             GPU and input at once. The modern machine."
	@echo ""
	@echo "   Each class also picks its own, and a per-class value overrides VIRTIO=1:"
	@echo "     DISK=ide|virtio|ahci|nvme  virtio removes the IDE controller ENTIRELY,"
	@echo "                             so the filesystem mounts only if virtio works;"
	@echo "                             ahci is a SATA drive on an ICH9 HBA, nvme an"
	@echo "                             NVMe SSD"
	@echo "     VGA=std|virtio|vmware   virtio is the virtio-gpu driver, which nothing"
	@echo "                             else in the build exercises; vmware has a"
	@echo "                             HARDWARE cursor, which screendump cannot"
	@echo "                             capture -- do not use it for screenshot tests."
	@echo "                             ALL THREE CAN SET MODES now (std through the"
	@echo "                             bochs DISPI driver), so video= works on any"
	@echo "                             of them -- see the KCMDLINE line above"
	@echo "     INPUT=ps2|virtio        virtio attaches keyboard/mouse/tablet BESIDE"
	@echo "                             PS/2, so the input core has two sources"
	@echo "     USB=none|xhci|xhci+mouse|xhci+hub|xhci+two an xHCI controller and USB HID"
	@echo "                             devices; xhci+hub puts them behind a hub,"
	@echo "                             xhci+two the keyboard on a SECOND controller."
	@echo "                             NOTE: attaching usb-kbd takes the keyboard"
	@echo "                             AWAY from PS/2 -- QEMU routes keys to it"
	@echo "   Which driver actually claimed the display: type lsdev at the serial"
	@echo "   debug console. lspci only says the device is on the bus."
	@echo ""
	@echo "   make run AUDIO=hda|usb|both|0 the sound card (default 1, the AC'97; 0 = none);"
	@echo "                             the host backend is probed (AUDIODEV=alsa etc. names one)"
	@echo "   make run AUDIO=1 MIC=1           ...and let the guest record (default: no host microphone)"
	@echo "   make run WINDOW=full      start full-screen -- no decorations, so a guest"
	@echo "                             mode as big as the monitor is pixel-exact AND fits"
	@echo "   make run WINDOW=fit       a resizable window the guest is SCALED into (gtk)."
	@echo "                             The only one that helps when the guest mode is"
	@echo "                             BIGGER than the monitor; it blurs the font"
	@echo "   make run NOGRAPHIC=1      serial only, no window -- use this over SSH"
	@echo "   make run MENU=1           show the GRUB boot menu (5s) instead of booting"
	@echo "   make run MEM=512          a smaller machine"
	@echo "   make run CPUS=4           four vCPUs, programs on every core (KCMDLINE=smp=park opts out)"
	@echo "   make run BALLOON=0        no virtio-balloon: freed guest memory is not"
	@echo "                             handed back to the host (on by default)"
	@echo "   make run LIVE=1           the live ISO, with NO disk attached (implies live-iso)"
	@echo "   make run NODISK=1         the ordinary ISO with no disk attached either"
	@echo "   make run BOOT=cd          boot the ISO instead of the disk (default: the"
	@echo "                             disk, when disk.img carries GRUB -- BOOT=disk"
	@echo "                             forces it, see tools/build/install_grub.py)"
	@echo "   make run KVM=1 VIRTIO=1   ...or any mix; a per-class value such as"
	@echo "                             VGA=std overrides what VIRTIO=1 chose"
	@echo ""
	@echo "  debug          Boot SaunaOS frozen (QEMU's -s -S) for real GDB"
	@echo "                 debugging -- attach with: gdb build/kernel.bin -ex"
	@echo "                 'target remote localhost:1234', then continue"
	@echo "  test           Run the in-kernel test suite (ktest) and exit non-zero on failure"
	@echo "  verify         The pre-delivery gate, tools/runners/preflight.sh: clean build, iso, the static"
	@echo "                 and host checks, the boot test, ktest and the ring-3 /tests"
	@echo "  clean          Remove build outputs (build/, ELFs, the ISOs and saunaos-usb.img) -- leaves disk.img alone"
	@echo "  clean-disk     Wipe disk.img -- the filesystem AND the bootloader on it;"
	@echo "                 the next make iso rebuilds both. Use with care"
	@echo "  version        Regenerate kernel/include/api/version.h (runs automatically as part of all/iso)"
	@echo "  PROFILE=name   On any of them: build.conf plus configs/<name>.conf (release, debug), no build.local.conf"
	@echo "  menuconfig     Browse and change build.conf's options and drivers in a text UI; saves"
	@echo "                 to the untracked build.local.conf (S makes a change build.conf's own)"
	@echo "  help           Show this message"

# Two generic rules, mirroring the source tree into build/. The mkdir
# is per-target (the object's own directory) rather than a set of
# order-only prerequisites naming every directory, so a new source
# directory needs nothing here either.
#
# `| version` is ORDER-ONLY and is what makes the generated headers
# (version.h, build_date.h) exist before anything includes them. It has
# to be here, on the compile rules, rather than on `all`: listing
# `version` first in `all:`s prerequisites orders nothing under `-j`,
# because make is free to build every prerequisite subtree at once. The
# failure is a `build_date.h: No such file or directory` on whichever
# object won the race -- apps/wm/desktop.c, the only file that includes
# it -- with gen_version.sh's own output appearing AFTER the error in
# the log. Order-only rather than a normal prerequisite because
# `version` is .PHONY and therefore always out of date: a normal one
# would rebuild every object on every build.
# THE KERNEL'S ID IS A HASH OF ITS OWN OBJECTS (tools/build/gen_kernel_id.py),
# compiled into kversion.o and nothing else -- no commit id, no build time.
# So a commit that changes no kernel object links a byte-identical
# kernel.bin, and an update that carries it needs only a soft restart.
# kversion.o is left out of the hash because the id goes into it; the
# header is rewritten only when the id changes, so kversion.o recompiles
# only then. The OS's commit and date are /etc/os-release (below).
KVERSION_O       = $(BUILD)/kernel/core/kversion.o
KERNEL_ID_H      = $(BUILD)/gen/kernel_id.h
# kversion.c and VERSION stand in for kversion.o: what it is compiled from.
# The Makefile is a prerequisite only so an LDFLAGS change rehashes.
KERNEL_ID_INPUTS = $(filter-out $(KVERSION_O),$(ASM_OBJECTS) $(C_OBJECTS)) kernel/arch/x86_64/linker.ld \
                   kernel/core/kversion.c VERSION $(BUILD)/.strip-flag
$(KERNEL_ID_H): $(KERNEL_ID_INPUTS) tools/build/gen_kernel_id.py Makefile
	@python3 tools/build/gen_kernel_id.py --out $@ --ldflags='$(LDFLAGS)' $(KERNEL_ID_INPUTS)
$(KVERSION_O): $(KERNEL_ID_H)

.PHONY: FORCE
FORCE:

# --- STRIP and COMPRESS: the two build axes, both ON by default -------
#
# STRIP=0 keeps the kernel's debug information IN build/kernel.bin, and
# the staged programs' in seed/sync (tools/build/strip_staged.py),
# instead of splitting it into build/kernel.debug, for a debugging
# session that would rather carry one file than two -- gdb against a
# kernel copied somewhere else, or a machine where kernel.debug cannot
# sit beside the binary. The default costs nothing: --add-gnu-debuglink
# means addr2line, gdb and panic_resolve.py all still resolve.
#
# COMPRESS=0 ships the live filesystem image uncompressed, roughly
# doubling saunaos-live.iso (59 MB -> 122 MB, measured). Worth having
# because GRUB is what decompresses it -- so a boot loader that does not,
# or a hand-assembled image, needs the plain one.
STRIP    ?= 1
COMPRESS ?= 1

# A FLAG IS NOT A HEADER, AND THE .d FILES ONLY TRACK HEADERS. Without
# these stamps, `make STRIP=0` after an ordinary build relinks NOTHING --
# make sees kernel.bin up to date and the flag silently does not apply.
# That is the same class of trap CLAUDE.md records for a CFLAGS change.
# Each stamp is rewritten only when its value actually changed, so a
# repeated build with the same flags relinks nothing.
$(BUILD)/.strip-flag: FORCE
	@mkdir -p $(dir $@)
	@echo '$(STRIP)' | cmp -s - $@ || echo '$(STRIP)' > $@

$(BUILD)/.compress-flag: FORCE
	@mkdir -p $(dir $@)
	@echo '$(COMPRESS)' | cmp -s - $@ || echo '$(COMPRESS)' > $@

# --- UBSAN=1: the undefined-behaviour sanitizer, OFF by default --------
#
# GCC's -fsanitize=undefined in BOTH rings. A failed check calls a
# __ubsan_handle_* in kernel/lib/ubsan.c, which logs the site ONCE and
# returns (Linux's CONFIG_UBSAN, not a trap). It roughly doubles the
# kernel's .text, hence opt-in; tools/tests/sweep/sanitize_run.py is what runs it.
# -fno-sanitize=alignment as Linux does on x86: the CPU does not care,
# and packed wire structs would bury everything else.
#
# UBSAN_EXCLUDE is matched against each rule's SOURCE ($<): the runtime
# itself (it would report into itself), code linked where no handler is
# (crt0/rt, the dynamic loader), the kernel debugger's stopped path, the
# relocation walk (a descriptor's pointers are half-patched while it
# runs), and the vendored Doom and dash, whose own UB is not ours to
# fix. userland/dynlib/ cannot be listed: its `:=` expands the flags at
# parse time, before there is a $<.
UBSAN ?=
UBSAN_CFLAGS = -fsanitize=undefined -fno-sanitize=alignment -DSAUNAOS_UBSAN=1
UBSAN_EXCLUDE = kernel/lib/ubsan.c kernel/lib/ubsan_report.c userland/libs/libc/ubsan_emit.c \
                kernel/arch/x86_64/reloc.c kernel/debug/% \
                userland/libs/rt/% userland/libs/ldso/% \
                userland/third_party/doom/upstream/% userland/third_party/doom/glue/% \
                userland/third_party/dash/upstream/% userland/third_party/dash/glue/% $(BUILD)/dash/%
UBSAN_FOR = $(if $(filter 1,$(UBSAN)),$(if $(filter $(UBSAN_EXCLUDE),$<),,$(UBSAN_CFLAGS)))

# --- KASAN=1: the kernel address sanitizer, OFF by default ------------
#
# GCC's -fsanitize=kernel-address, Linux's generic mode, KERNEL ONLY (ring
# 3's malloc would be ASan, a separate project). kernel/include/api/kasan.h
# has the shadow layout; kernel/lib/kasan.c the runtime; the heap, the
# frame allocator and the kernel stacks keep the shadow current.
#
# OUTLINE loads and stores (call threshold 0), so the runtime filters
# addresses; GCC still writes STACK redzones inline at the fixed offset,
# which is why the offset is a constant here and a matching one in
# kasan.h (asserted there). Frames grow with their redzones: the frame
# warning goes to 2048 as Linux's does, and kstack.h doubles the stacks.
#
# KASAN_EXCLUDE: the runtime and the shadow's page tables; the heap and
# the frame allocator, which write their own metadata inside poisoned
# memory; the relocation walk, which runs before the shadow is mapped;
# and the kdebug stub. Excluded files still see -DSAUNAOS_KASAN, which is
# what switches the heap's redzones and quarantine on.
KASAN ?=
KASAN_SHADOW_OFFSET = 0xFFFFC00000000000
KASAN_CFLAGS = -fsanitize=kernel-address -fasan-shadow-offset=$(KASAN_SHADOW_OFFSET) \
               --param asan-instrumentation-with-call-threshold=0 \
               --param asan-stack=1 --param asan-globals=1 -Wframe-larger-than=2048
KASAN_DEFS = -DSAUNAOS_KASAN=1 -DKASAN_SHADOW_OFFSET_CFG=$(KASAN_SHADOW_OFFSET)ULL
KASAN_EXCLUDE = kernel/lib/kasan.c kernel/mm/kasan_shadow.c kernel/lib/heap_core.c \
                kernel/mm/pmm.c kernel/arch/x86_64/reloc.c kernel/debug/%
KASAN_FOR = $(if $(filter 1,$(KASAN)),$(KASAN_DEFS) $(if $(filter $(KASAN_EXCLUDE),$<),,$(KASAN_CFLAGS)))

# --- KCSAN=1: the race detector, OFF by default -------------------------
#
# GCC's -fsanitize=thread with kernel/lib/kcsan.c's runtime, Linux's KCSAN:
# a sampled load or store that could be preempted is held open, and whoever
# touches the same bytes meanwhile is reported. The kernel only, and no
# module; stacks double (kstack.h). tools/tests/manual/race_hunt.py runs it.
#
# KCSAN_EXCLUDE: the runtime and what it reports through; the locks
# themselves and the clock's seqlock, which race on purpose; arch/ and the
# debugger, which run before %gs is set or with the machine stopped; and the
# two generated tables, whose constructors would outdate the count in them.
KCSAN ?=
KCSAN_CFLAGS = -fsanitize=thread --param tsan-distinguish-volatile=1 \
               --param tsan-instrument-func-entry-exit=0 -Wframe-larger-than=2048
KCSAN_DEFS = -DSAUNAOS_KCSAN=1 -fno-omit-frame-pointer
KCSAN_EXCLUDE = kernel/lib/kcsan.c kernel/arch/% kernel/debug/% kernel/proc/spinlock.c \
                kernel/proc/bkl.c kernel/proc/lockdep.c kernel/proc/lockstat.c \
                kernel/proc/kmutex.c kernel/core/clocksource.c kernel/core/ksyms.c \
                kernel/samples/% $(BUILD)/krelocs.c $(BUILD)/ksyms.c
KCSAN_FOR = $(if $(filter 1,$(KCSAN)),$(KCSAN_DEFS) $(if $(filter $(KCSAN_EXCLUDE),$<),,$(KCSAN_CFLAGS)))

# --- DEBUG_PREEMPT=1: per-core reads checked for preemption, OFF by default
# Linux's CONFIG_DEBUG_PREEMPT: this_cpu() and spin_cpu_index() log each
# call site that reads per-core state while it could be preempted and
# moved to another core (kernel/proc/preempt_debug.c). The kernel only;
# ring 3 has no per-core reads.
DEBUG_PREEMPT ?=
DEBUG_PREEMPT_DEFS = $(if $(filter 1,$(DEBUG_PREEMPT)),-DSAUNAOS_DEBUG_PREEMPT=1)

# --- LOCKDEP=1: lock-order checking, OFF by default --------------------
# Linux's CONFIG_PROVE_LOCKING: every spinlock and kmutex take checked
# against a learned order between lock classes, inversions and irq-safety
# mixes reported once each (kernel/proc/lockdep.c, docs/design/lockdep-design.md).
# The kernel only; without it the hooks compile to nothing.
LOCKDEP ?=
LOCKDEP_DEFS = $(if $(filter 1,$(LOCKDEP)),-DSAUNAOS_LOCKDEP=1)

# A prerequisite of EVERY compile rule, for the reason the two stamps
# above exist: the .d files track headers, not flags. One stamp for both
# sanitizers.
$(BUILD)/.sanitize-flag: FORCE
	@mkdir -p $(dir $@)
	@echo 'UBSAN=$(UBSAN) KASAN=$(KASAN) KCSAN=$(KCSAN) DEBUG_PREEMPT=$(DEBUG_PREEMPT) LOCKDEP=$(LOCKDEP)' | cmp -s - $@ || \
	    echo 'UBSAN=$(UBSAN) KASAN=$(KASAN) KCSAN=$(KCSAN) DEBUG_PREEMPT=$(DEBUG_PREEMPT) LOCKDEP=$(LOCKDEP)' > $@

$(BUILD)/%.o: %.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(if $(filter kernel/shell/%,$<),$(APPS_CFLAGS),$(CFLAGS)) $< -o $@

$(BUILD)/%.o: %.asm $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(ASM) $(ASMFLAGS) $< -o $@

# Userland ELFs: two generic rules instead of three hand-written lines
# per binary (17 binaries = ~55 lines before this). A new program is now
# a .c file in userland/apps, userland/utils or userland/tests and nothing
# else -- the directory says both that it is a program and where it
# seeds to (see "userland source layout" above).
$(BUILD)/userland/%.o: userland/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(USERLAND_CFLAGS) $< -o $@

# stack_chk.o carries __stack_chk_guard/__stack_chk_fail and is linked
# into every userland ELF -- see USERLAND_CFLAGS's comment above.
# .SECONDARY keeps the per-binary .o files: without it make treats them
# as intermediates of the pattern-rule chain and deletes them after
# linking, so every build recompiles all 17 userland programs.
.SECONDARY:

# The C runtime every ring-3 program now starts through. crt0.o must be
# FIRST on the link line so _start lands at the lowest address in .text
# -- userland/link.ld has no ENTRY() override, and the loader jumps to
# the ELF header's e_entry, which ld takes from the _start symbol; being
# first also keeps the entry point where a disassembly expects it.
#
# sys.o carries the syscall wrappers (userland/sys.c), stack_chk.o the
# canary symbols GCC emits references to, sigtramp.o the two
# instructions a signal handler returns through, and tls.o the
# thread-local storage crt0 installs before main(). All five are linked
# into every userland ELF, which is what lets a program be nothing but
# its own main().
#
# sigtramp.o is kept honest by --gc-sections rather than by anything
# here: nothing references __sigrestore unless a program installs a
# handler, so a program that does not use signals does not carry it.
USERLAND_RT = $(BUILD)/userland/libs/rt/crt0.o $(BUILD)/userland/libs/rt/sys.o \
              $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o \
              $(BUILD)/userland/libs/rt/tls.o

# THE TOOLKIT LIBRARIES -- four, IN AN ORDER: base < net < media < ui.
# A library may use the ones to its LEFT and never one to its right
# (docs/design/tree-design.md, "Named libraries", which has how the modules
# were assigned and why four):
#
#   libbase   strings, UTF-8, paths, files, archives, settings,
#             processes, crash, IPC, logging, the shell -- and the
#             kernel/lib sources compiled a second time for ring 3
#   libnet    DHCP, DNS, SMB mounts, site data
#   libmedia  image, sound and video codecs, fonts
#   libui     the toolkit, its widgets, uapp
#
# The ORDER IS ENFORCED AT LINK TIME: each .so links against only the
# ones to its left, and tools/build/check_lib_layers.py -- ld's `-z defs`
# with the executable's half named, see that file -- deletes the library
# when it uses a symbol from its right. A module that needs a library
# above its own MOVES UP (or the callee down); there is no waiver.
#
# Each is built twice, from the same sources: an ARCHIVE for the static
# programs (init, reboot, /tests), and a SHARED OBJECT, compiled again
# with -fpic, for everything else (see "the toolkit libraries, shared"
# below). An archive because of what an archive DOES: the linker pulls
# in only the members a program references, so a program names nothing
# and still gets exactly what it uses. -ffunction-sections
# -fdata-sections above plus --gc-sections below drop the rest of a
# member, and userland/libs/rt/link.ld's `.text.*` wildcards are
# load-bearing for the same reason -- see the comment there.
#
# A new module is a .c in the right directory; no Makefile edit.
# `shared/` holds kernel/lib's ring-3 copies (the shared-source rule
# below), which is why a program never names string or knum.
LIBBASE_SRCS  = $(shell find userland/libs/base -name '*.c' 2>/dev/null | sort)
LIBNET_SRCS   = $(shell find userland/libs/net -name '*.c' 2>/dev/null | sort)
LIBMEDIA_SRCS = $(shell find userland/libs/media -name '*.c' 2>/dev/null | sort)
LIBUI_SRCS    = $(shell find userland/libs/ui -name '*.c' 2>/dev/null | sort)
LIBBASE_OBJS  = $(patsubst userland/%.c,$(BUILD)/userland/%.o,$(LIBBASE_SRCS)) \
               $(BUILD)/userland/shared/geom.o \
               $(BUILD)/userland/shared/keyboard_layout.o \
               $(BUILD)/userland/shared/etc_config.o \
               $(BUILD)/userland/shared/fixed.o \
               $(BUILD)/userland/shared/ansi.o \
               $(BUILD)/userland/shared/klineedit.o \
               $(BUILD)/userland/shared/kgrapheme.o \
               $(BUILD)/userland/shared/termkey.o \
               $(BUILD)/userland/shared/completion.o \
               $(BUILD)/userland/shared/histsearch.o \
               $(BUILD)/userland/shared/klineedit_cases.o \
               $(BUILD)/userland/shared/etc_config_cases.o \
               $(BUILD)/userland/shared/tmppath.o \
               $(BUILD)/userland/shared/kcrc.o \
               $(BUILD)/userland/shared/grubenv.o \
               $(BUILD)/userland/shared/ktrace_fmt.o \
               $(BUILD)/userland/shared/pci_class.o \
               $(BUILD)/userland/shared/splash_layout.o \
               $(BUILD)/userland/shared/ubsan_cases.o
LIBNET_OBJS   = $(patsubst userland/%.c,$(BUILD)/userland/%.o,$(LIBNET_SRCS))
LIBMEDIA_OBJS = $(patsubst userland/%.c,$(BUILD)/userland/%.o,$(LIBMEDIA_SRCS))
LIBUI_OBJS    = $(patsubst userland/%.c,$(BUILD)/userland/%.o,$(LIBUI_SRCS))
LIBBASE_A     = $(BUILD)/userland/libbase.a
LIBNET_A      = $(BUILD)/userland/libnet.a
LIBMEDIA_A    = $(BUILD)/userland/libmedia.a
LIBUI_A       = $(BUILD)/userland/libui.a
# Indeo 3's codebooks are a vendored header (userland/third_party/indeo3,
# FFmpeg's, LGPL); glue/config.h answers the "config.h" it includes.
INDEO3_CFLAGS = -Iuserland/third_party/indeo3/upstream -Iuserland/third_party/indeo3/glue
$(BUILD)/userland/libs/media/uvid_indeo3.o $(BUILD)/userland-pic/libs/media/uvid_indeo3.o: USERLAND_CFLAGS += $(INDEO3_CFLAGS)
# For a static link, RIGHT TO LEFT: an archive resolves only what is
# undefined when the linker reaches it, so the user goes before the
# used -- and the order guarantees no archive needs one before it.
TOOLKIT_A     = $(LIBUI_A) $(LIBMEDIA_A) $(LIBNET_A) $(LIBBASE_A)

# libc.a -- the C LIBRARY, a second archive beside the toolkit.
#
# The split is by AUDIENCE, the same call userland/libs/libc/include/ made for the
# headers: a /bin program links the C library and nothing else, while a
# GUI app links the C library plus Toykit. One archive would have made
# the libc's audience "SaunaOS apps" rather than "any C program", which
# is the opposite of what docs/design/libc-design.md is aiming at -- and it is
# cheap to separate now and awkward once every program depends on the
# merged shape.
#
# The shared objects in here are the C library's implementation:
# string.c and knum.c are what <string.h>'s inlines call, kfmt.c is the
# formatter behind snprintf() and printf(), heap_core.c is malloc, and
# caltime.c is the calendar arithmetic behind <time.h>. They sit in
# libc.a rather than libbase.a for the same audience reason.
#
# LINK ORDER MATTERS AND IT IS THE TOOLKIT THEN libc. Toykit calls strlen()
# and snprintf(); the C library calls nothing in Toykit. A linker
# resolves an archive against what is still undefined at the moment it
# reaches it, so the dependency has to come first -- reversing these two
# fails at link time with undefined k_* references from widgets, which
# is at least a loud failure rather than a quiet one.
LIBC_SRCS = $(shell find userland/libs/libc -name '*.c' 2>/dev/null | sort)
# .S as well as .c: setjmp/longjmp cannot be written in C at all -- it
# is eight registers and a stack pointer -- and is the only assembly in
# the C library. GNU `.S` rather than the kernel's NASM `.asm` because
# everything under userland/ is built through gcc, which runs the
# preprocessor and the assembler itself.
LIBC_ASM  = $(shell find userland/libs/libc -name '*.S' 2>/dev/null | sort)
# kpath.o joined this list when Image Viewer needed to join a directory
# and a filename: k_path_join()/_basename()/_dirname() are the kernel's,
# they are covered by KTESTs, and kpath.c includes nothing kernel-only --
# so ring 3 links the same implementation rather than growing a fourth
# hand-rolled copy of "concatenate with exactly one slash", which is the
# duplication CLAUDE.md names by example.
LIBC_OBJS = $(patsubst userland/%.c,$(BUILD)/userland/%.o,$(LIBC_SRCS)) \
               $(patsubst userland/%.S,$(BUILD)/userland/%.o,$(LIBC_ASM)) \
               $(BUILD)/userland/shared/string.o \
               $(BUILD)/userland/shared/knum.o \
               $(BUILD)/userland/shared/kpath.o \
               $(BUILD)/userland/shared/kfmt.o \
               $(BUILD)/userland/shared/kappend.o \
               $(BUILD)/userland/shared/heap_core.o \
               $(BUILD)/userland/shared/caltime.o \
               $(BUILD)/userland/shared/keycombo.o \
               $(BUILD)/userland/shared/ksignal.o \
               $(BUILD)/userland/shared/kfmt_cases.o \
               $(BUILD)/userland/shared/ubsan.o
LIBC         = $(BUILD)/userland/libc.a

# The `rm -f` is load-bearing: `ar rcs` UPDATES an existing archive,
# adding and replacing members but never removing one whose source file
# has gone. Splitting uwidgets.c into per-widget files left uwidgets.o
# inside the archive, and it stayed there -- the link kept succeeding,
# because a linker pulls the first member that satisfies a symbol and
# only errors when two members it ALREADY pulled collide. So the build
# was quietly free to link the deleted file's code instead of its
# replacement, and said nothing until the two versions finally differed.
# Building the archive from scratch each time makes it a function of
# its objects rather than of every object that has ever existed.
$(LIBBASE_A): $(LIBBASE_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

$(LIBNET_A): $(LIBNET_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

$(LIBMEDIA_A): $(LIBMEDIA_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

$(LIBUI_A): $(LIBUI_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/userland/%.o: userland/%.S $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(USERLAND_CFLAGS) $< -o $@

$(LIBC): $(LIBC_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

# Kept as the escape hatch for an object that must be linked
# unconditionally rather than pulled from the archive on demand. Empty
# today for the single-file programs, and an empty list is the good
# outcome for those -- see the toolkit libraries above.
EXTRA_OBJS_uiclient   =
# The HD Audio codec parser, compiled a second time for ring 3 -- the
# geom.c/klineedit.c rule (see the shared-source section below), so
# /bin/lscodec and /lib/snd/hda.so walk the graph with the kernel's own
# implementation rather than a second copy of it.
EXTRA_OBJS_lscodec    = shared/hda_codec

# The window manager's parts are the .c files of its directory,
# userland/apps/system/toywm/. icon_cache is not one: it moved to the
# libraries when the toolkit's sidebar needed icons too (libmedia now,
# for its image decoder), so it comes from there like every other
# shared piece.

# --- DOOM ------------------------------------------------------------
#
# userland/third_party/doom/upstream/ is doomgeneric, vendored byte for byte (see its
# README). userland/third_party/doom/glue/ is OURS: the five DG_* platform
# the key translation, kept outside the vendored directory so the
# boundary between third-party and written-here is a directory boundary.
#
# WILDCARDED, and the reason is who owns the file list. This one is
# UPSTREAM's -- it is exactly what doomgeneric's own
# Makefile compiles -- so curating it here by hand would mean a second
# copy of somebody else's build to keep in step, and the failure mode of
# getting it wrong is a link error either way.
#
# EXCEPT sha1.c, GnuPG's and GPL-3.0-or-later: linked in, it would make
# /bin/wm/apps/doom GPL-3. glue/sha1.c is ours, with the same interface.
DOOM_PORT_SRCS = $(filter-out %/upstream/sha1.c,\
    $(shell find userland/third_party/doom/upstream -name '*.c' 2>/dev/null | sort))
DOOM_PORT_OBJS = $(patsubst userland/%.c,%,$(DOOM_PORT_SRCS))
# OUR backend is discovered the same way, so adding a piece of it (the
# sound module, the OPL driver) is a .c file and nothing else -- the
# rule the rest of userland/ already follows.
DOOM_BACKEND_SRCS = $(shell find userland/third_party/doom/glue -name '*.c' 2>/dev/null | sort)
DOOM_BACKEND_OBJS = $(patsubst userland/%.c,%,$(DOOM_BACKEND_SRCS))
# /bin/w16 runs 16-bit Windows programs (docs/design/w16-design.md): its parts
# are userland/utils/w16/, listed by its component.mk.
# hlpbroker saves a program's own screen effect for the sandboxed w16, through w16prefs.
EXTRA_OBJS_hlpbroker = common/w16prefs

# VENDORED CODE IS COMPILED WITH ITS WARNINGS OFF, on purpose.
#
# 36,000 lines of 1990s C does not pass -Wall -Wextra, and this project's
# rule for the directory is that nobody may "fix" it to match local
# conventions -- so a warning here is noise nobody is permitted to act
# on, and noise that would bury a real one from our own code.
#
# **EXCEPT THE FRAME-SIZE WARNING, WHICH IS KEPT AND RAISED.** That one
# is not style: a frame larger than the 1 MiB guard below the stack
# (UADDR_GUARD_PAGES, kernel/include/kernel/uaddr.h) can step over it
# into the heap. 16 KiB leaves a wide margin under that and still names
# anything alarming. It cannot simply be dropped to
# -w, because -w would silence this too.
DOOM_CFLAGS = $(subst -Wframe-larger-than=2048,-Wframe-larger-than=16384,\
                 $(subst -Wextra,,$(subst -Wall,-w,$(USERLAND_CFLAGS)))) \
               -Iuserland/third_party/doom/upstream -Iuserland/third_party/doom/upstream/opl \
               -Iuserland/third_party/doom/glue/compat \
               -DDOOMGENERIC_RESX=640 -DDOOMGENERIC_RESY=400 -DFEATURE_SOUND

# More specific than the generic userland rule below it, so make prefers
# it: a pattern rule with a shorter stem wins.
# midifile.c reaches SDL_SwapBE16/32 through i_swap.h, which upstream
# Chocolate Doom routes to SDL's endian header and doomgeneric's copy
# does not. FORCE-INCLUDED rather than patched, because i_swap.h is
# vendored -- and scoped to the one object that needs it rather than
# pushed through all eighty.
$(BUILD)/userland/third_party/doom/upstream/midifile.o: DOOM_CFLAGS += -include SDL.h

$(BUILD)/userland/third_party/doom/upstream/%.o: userland/third_party/doom/upstream/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(DOOM_CFLAGS) $< -o $@

# OUR backend needs doomgeneric's headers (doomgeneric.h, doomkeys.h) but
# is ours, so it keeps every warning. Scoped to this one object with a
# target-specific variable, so no other userland program gains the
# ability to include doom's headers.
# A PATTERN-specific variable, so every file of the backend gets it and
# adding one needs no Makefile edit. FEATURE_SOUND is defined HERE rather
# than in doomfeatures.h because that header is vendored: upstream ships
# it with the flag commented out, and editing it would be a divergence
# somebody has to carry forever (see that directory's README).
$(BUILD)/userland/third_party/doom/glue/%.o: USERLAND_CFLAGS += -Iuserland/third_party/doom/upstream \
                                     -Iuserland/third_party/doom/upstream/opl \
                                     -Iuserland/third_party/doom/glue/compat \
                                     -DDOOMGENERIC_RESX=640 -DDOOMGENERIC_RESY=400 \
                                     -DFEATURE_SOUND

# --- NetSurf, the web browser's engine --------------------------------
#
# NetSurf itself (GPL-2.0-only) and the MIT libraries it is built from
# (expat among them, under libsvgtiny), each vendored by
# tools/fetch/netsurf_vendor.py: upstream's files, plus OUR patches from
# userland/third_party/<port>/patches/, applied by the tool -- never an edit
# in place, which the next re-vendor deletes. userland/third_party/netsurf/glue/
# is OURS. docs/design/browser-design.md is the plan.
#
# **NOT WILDCARDED, unlike DOOM, and for DOOM's own reason.** The file
# list is upstream's, so it comes from upstream's build: the vendoring
# tool writes each port's sources.mk from the dependency files of a host
# build. A glob would be wrong -- libhubbub #includes one generated .c
# into another, so not every .c is a translation unit.
#
# **-nostdinc, as mbedTLS has it (see LIBSSL_SO below)**: a header tolibc
# lacks must fail here, not resolve to the host's /usr/include -- zlib.h
# and iconv.h both exist there.
NS_LIBS  = libwapcaplet libparserutils libhubbub libdom libcss libnsgif \
           libnsbmp libnsutils libnspsl libsvgtiny expat
NS_PORTS = $(NS_LIBS) netsurf
include $(wildcard $(patsubst %,userland/third_party/%/upstream/sources.mk,$(NS_PORTS)))

NS_BASE_CFLAGS = $(subst -Wframe-larger-than=2048,-Wframe-larger-than=16384,\
                   $(subst -Wextra,,$(subst -Wall,-w,$(USERLAND_CFLAGS)))) \
                 -std=c99 -nostdinc -isystem $(GCC_FREESTANDING_INC) \
                 -Uunix -U__unix -U__unix__ -U__linux__ -U__gnu_linux__ \
                 -D_ALIGNED='__attribute__((aligned))' -DSTMTEXPR=1 -DNDEBUG \
                 $(patsubst %,-Iuserland/third_party/%/upstream/include,$(NS_LIBS)) \
                 -Iuserland/third_party/netsurf/glue/include
# libparserutils' input filter converts through iconv() unless told not
# to, and then decodes with its own codecs instead -- which know more
# charsets than tolibc's iconv() does.
NS_LIB_CFLAGS_libparserutils = -DWITHOUT_ICONV_FILTER
# expat has no include/ of its own: its lib/ is the include path, for
# libdom's XML binding (libsvgtiny's parser) as for expat itself, and
# expat_config.h is ours.
NS_LIB_CFLAGS_expat  = -Iuserland/third_party/expat/upstream/lib -Iuserland/third_party/expat/glue
NS_LIB_CFLAGS_libdom = -Iuserland/third_party/expat/upstream/lib
# NetSurf's core: upstream's include roots and the defines its Makefiles
# pass for this configuration (tools/fetch/netsurf_vendor.py's NETSURF_FLAGS),
# and OUR platform switches in place of its utils/config.h.
NS_CORE_CFLAGS = -include userland/third_party/netsurf/glue/saunaos_config.h \
                 -Iuserland/third_party/netsurf/upstream -Iuserland/third_party/netsurf/upstream/include \
                 -Iuserland/third_party/netsurf/upstream/content/handlers \
                 -Iuserland/third_party/netsurf/upstream/frontends \
                 -Iuserland/third_party/netsurf/upstream/generated \
                 -Dmonkey -Dnsmonkey -DWITH_BMP -DWITH_GIF -DWITH_NSPSL -DWITH_NS_SVG -DDUK_OPT_HAVE_CUSTOM_H \
                 -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE

$(BUILD)/userland/third_party/netsurf/upstream/%.o: userland/third_party/netsurf/upstream/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(NS_BASE_CFLAGS) $(NS_CORE_CFLAGS) $< -o $@

define ns_lib_rule
$$(BUILD)/userland/third_party/$(1)/upstream/%.o: userland/third_party/$(1)/upstream/%.c $$(BUILD)/.sanitize-flag
	@mkdir -p $$(dir $$@)
	$$(CC) $$(NS_BASE_CFLAGS) -Iuserland/third_party/$(1)/upstream/src $$(NS_LIB_CFLAGS_$(1)) $$< -o $$@
endef
$(foreach l,$(NS_LIBS),$(eval $(call ns_lib_rule,$(l))))

NS_PORT_OBJS = $(patsubst userland/%.c,%,$(foreach p,$(NS_PORTS),$(NS_SRCS_$(p))))
NS_BACKEND_SRCS = $(shell find userland/third_party/netsurf/glue -name '*.c' 2>/dev/null | sort)
NS_BACKEND_OBJS = $(patsubst userland/%.c,%,$(NS_BACKEND_SRCS))

# OUR code keeps its warnings, and reaches NetSurf's headers the way the
# core does -- the same -nostdinc, the same platform switches.
$(BUILD)/userland/third_party/netsurf/glue/%.o: USERLAND_CFLAGS += -Iuserland/third_party/netsurf/glue/include
$(BUILD)/userland/tests/nsmonkey.o: USERLAND_CFLAGS += -std=gnu11 -nostdinc \
        -isystem $(GCC_FREESTANDING_INC) -Uunix -U__unix -U__unix__ -U__linux__ \
        -U__gnu_linux__ -D_ALIGNED='__attribute__((aligned))' -DSTMTEXPR=1 \
        $(patsubst %,-Iuserland/third_party/%/upstream/include,$(NS_LIBS)) \
        -Iuserland/third_party/netsurf/glue/include $(NS_CORE_CFLAGS)

# The headless engine: stage 1's test oracle (docs/design/browser-design.md).
# The http/https fetcher and the PNG/JPEG/QOI handler are ours but speak
# NetSurf's core headers.
$(BUILD)/userland/third_party/netsurf/glue/fetch_http.o $(BUILD)/userland/third_party/netsurf/glue/image_uimg.o: \
        USERLAND_CFLAGS += -std=gnu11 -nostdinc \
        -isystem $(GCC_FREESTANDING_INC) -Uunix -U__unix -U__unix__ -U__linux__ \
        -U__gnu_linux__ -D_ALIGNED='__attribute__((aligned))' -DSTMTEXPR=1 \
        $(patsubst %,-Iuserland/third_party/%/upstream/include,$(NS_LIBS)) $(NS_CORE_CFLAGS)

EXTRA_OBJS_nsmonkey = $(NS_BACKEND_OBJS) $(NS_PORT_OBJS)

# /bin/webcontent: a page's engine, one process per view (docs/design/browser-design.md,
# stage 5) -- the same engine WITHOUT monkey's front end, and ours in
# userland/utils/webcontent/ (fonts, plotters, bitmaps, timers, the page),
# which its component.mk links with the two lists below. The Web Browser
# app (userland/apps/apps/browser/) links none of it: it is MIT.
NS_CORE_OBJS = $(filter-out third_party/netsurf/upstream/frontends/%,$(NS_PORT_OBJS))
# Link-time hooks, not edits to the vendored source: find in page counts
# NetSurf's matches as they are added (ns_find.c), box_coords() survives
# a float with no container (ns_boxfix.c), an accepted certificate is
# told to the network process (wc_net.c), and a committed page is told to
# the app, whose back/forward list it is (wc_window.c); and NetSurf's file
# fetcher sits behind a dispatcher that sends every local file outside the
# sandbox's own to the app (wc_file.c); and each content's JavaScript is
# decided for its own site just before NetSurf creates it, and a page out of
# memory ends rather than spinning in Duktape's GC (both wc_js.c).
$(BUILD)/userland/utils/webcontent/webcontent.elf: DYN_LINK += --wrap=content_textsearch_add_match \
        --wrap=box_coords --wrap=urldb_set_cert_permissions \
        --wrap=browser_window_history_add --wrap=fetcher_add \
        --wrap=content_factory_create_content --wrap=duk_create_heap
$(BUILD)/userland/utils/webcontent/%.o $(BUILD)/userland/utils/webcontent/webcontent.o: USERLAND_CFLAGS += \
        -nostdinc -isystem $(GCC_FREESTANDING_INC) -Uunix -U__unix -U__unix__ -U__linux__ \
        -U__gnu_linux__ -D_ALIGNED='__attribute__((aligned))' -DSTMTEXPR=1 \
        $(patsubst %,-Iuserland/third_party/%/upstream/include,$(NS_LIBS)) \
        -Iuserland/third_party/netsurf/glue/include $(NS_CORE_CFLAGS)

# /bin/webnet: the Web Browser's network process (MIT; docs/design/browser-design.md,
# stage 5). It links ONE NetSurf library, libnspsl (MIT), for the public
# suffix list its cookie jar refuses a Domain on.
EXTRA_OBJS_webnet = third_party/libnspsl/upstream/src/nspsl
$(BUILD)/userland/utils/webnet.o: USERLAND_CFLAGS += -Iuserland/third_party/libnspsl/upstream/include

# --- dash, the vendored POSIX shell -----------------------------------
#
# userland/third_party/dash/upstream/ is upstream byte for byte; userland/third_party/dash/glue/
# is OURS and is almost entirely one file -- config.h, which is what
# autoconf would have written. Porting dash is mostly deciding what to
# answer, not writing code.
#
# **SIX GENERATORS RUN ON THE HOST**, which is why this needs rules of
# its own rather than the generic userland pattern. dash generates a
# parser table, a node layout, a builtin dispatch table and an
# initialiser from its own sources at build time; four of the six are C
# programs compiled for the BUILD machine, not the target.
# The BUILD machine's compiler, for the generators that run HERE. The
# same gcc as CC on this project (host and target are both x86-64), but
# named separately because what it must NOT take is the freestanding
# target flags -- a generator links against the host's libc.
HOSTCC ?= gcc

DASH_SRC  = userland/third_party/dash/upstream/src
DASH_GEN  = $(BUILD)/dash/gen
DASH_HOST = $(BUILD)/dash/host

# Upstream's dash_CFILES (src/Makefile.am), plus the generated units.
# Listed rather than wildcarded, unlike Doom's: this is a SUBSET of the
# directory -- mkinit.c, mknodes.c, mksyntax.c and mksignames.c are host
# generators that must not be compiled for the target, and one of them
# is GPL.
DASH_PORT_CFILES = alias.c arith_yacc.c arith_yylex.c cd.c error.c eval.c \
                   exec.c expand.c histedit.c input.c jobs.c mail.c main.c \
                   memalloc.c miscbltin.c mystring.c options.c parser.c \
                   redir.c show.c trap.c output.c system.c var.c \
                   bltin/printf.c bltin/test.c bltin/times.c
DASH_PORT_OBJS = $(patsubst %.c,dash/port/%,$(DASH_PORT_CFILES))
DASH_GEN_OBJS  = dash/gen/builtins dash/gen/init dash/gen/nodes \
                 dash/gen/signames dash/gen/syntax
# OURS, so it is built with the ordinary warnings rather than the port's
# -w: the libedit surface dash expects, answered by klineedit.
DASH_BACKEND_OBJS = dash/backend/histedit_shim
EXTRA_OBJS_dash = $(DASH_PORT_OBJS) $(DASH_GEN_OBJS) $(DASH_BACKEND_OBJS)

# Vendored code compiles with its warnings off, exactly as Doom's does
# and for the same reason -- nobody may "fix" the directory to match
# local conventions, so a warning here is noise nobody may act on. The
# FRAME budget is kept: a shell recurses through its own evaluator.
DASH_CFLAGS = $(subst -Wall,-w,$(subst -Wextra,,$(USERLAND_CFLAGS))) \
              -DBSD=1 -DSHELL -include userland/third_party/dash/glue/config.h \
              -I$(DASH_SRC) -I$(DASH_GEN) -Iuserland/third_party/dash/glue

# main() is upstream's, and userland/utils/dash.c is the ELF's entry --
# renamed in the BUILD so neither copy is edited.
$(BUILD)/userland/dash/port/main.o: DASH_CFLAGS += -Dmain=dash_main

$(BUILD)/userland/dash/backend/%.o: userland/third_party/dash/glue/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(USERLAND_CFLAGS) -Iuserland -Iuserland/third_party/dash/glue -c $< -o $@

$(BUILD)/userland/dash/port/%.o: $(DASH_SRC)/%.c $(DASH_GEN)/.stamp $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(DASH_CFLAGS) $< -o $@

# **THE GENERATED SOURCES NEED A RULE OF THEIR OWN, even though the
# stamp is what writes them.** Without this, make cannot see
# build/dash/gen/builtins.c as buildable on a CLEAN tree -- so it
# decides dash/gen/builtins.o is unmakeable, discards the .elf pattern
# rule whose prerequisite it is, and reports "No rule to make target
# build/userland/utils/dash.elf". The incremental build worked, which is
# the worst way for this to fail: `make all` was green until `make
# clean` came first, which is exactly what preflight does.
#
# The recipe is empty on purpose: the stamp already produced the file,
# and this rule exists only to tell make WHO produces it.
$(DASH_GEN)/%.c $(DASH_GEN)/%.h: $(DASH_GEN)/.stamp
	@:

$(BUILD)/userland/dash/gen/%.o: $(DASH_GEN)/%.c $(DASH_GEN)/.stamp $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(DASH_CFLAGS) $< -o $@

# The four host generators. Built for the BUILD machine with the host's
# own headers -- they run here, not on SaunaOS.
$(DASH_HOST)/%: $(DASH_SRC)/%.c
	@mkdir -p $(dir $@)
	$(HOSTCC) -O1 -w -I$(DASH_SRC) -I$(DASH_GEN) -o $@ $<

# ONE STAMP for all six, because they are not independent: mksyntax
# needs token.h from mktokens, and mkinit reads every source. Sequencing
# them through a single recipe is honest about that; a rule per output
# would let make run them in an order that cannot work.
#
# **signames.c IS OURS, NOT dash's.** Upstream's mksignames.c is GPL-2
# from bash and reads the HOST's signal set -- so it would put Linux's
# signals in a SaunaOS binary, and pull the GPL into it. See
# tools/gen/gen_signames.py.
# **THE GENERATORS ARE PREREQUISITES, NOT A NESTED $(MAKE).** The first
# version built them with `$(MAKE) -s ...` inside this recipe, which
# DEADLOCKS under `make -j`: a recursive make invoked from a recipe
# without a leading `+` does not inherit the jobserver, so the sub-make
# waits forever for a token it can never be given. It presented as four
# processes at 0% CPU and a log that had stopped -- stalled rather than
# spinning, which is what makes a jobserver deadlock look like a hang.
#
# mksyntax needs token.h, which mktokens writes, so that one is ordered
# INSIDE the recipe rather than as a prerequisite.
$(DASH_GEN)/.stamp: $(wildcard $(DASH_SRC)/*.c) $(DASH_SRC)/nodetypes \
                    $(DASH_SRC)/nodes.c.pat $(DASH_SRC)/builtins.def.in \
                    userland/third_party/dash/glue/config.h tools/gen/gen_signames.py \
                    $(DASH_HOST)/mkinit $(DASH_HOST)/mknodes
	@mkdir -p $(DASH_GEN) $(DASH_HOST)
	@cd $(DASH_GEN) && sh $(CURDIR)/$(DASH_SRC)/mktokens
	@$(HOSTCC) -O1 -w -I$(DASH_SRC) -I$(DASH_GEN) -o $(DASH_HOST)/mksyntax \
	    $(DASH_SRC)/mksyntax.c
	@cd $(DASH_GEN) && $(CURDIR)/$(DASH_HOST)/mknodes \
	    $(CURDIR)/$(DASH_SRC)/nodetypes $(CURDIR)/$(DASH_SRC)/nodes.c.pat
	@cd $(DASH_GEN) && $(CURDIR)/$(DASH_HOST)/mksyntax
	@$(HOSTCC) -E -x c -DBSD=1 -DSHELL \
	    -include userland/third_party/dash/glue/config.h \
	    -o $(DASH_GEN)/builtins.def $(DASH_SRC)/builtins.def.in
	@cd $(DASH_GEN) && sh $(CURDIR)/$(DASH_SRC)/mkbuiltins builtins.def
	@cd $(DASH_GEN) && $(CURDIR)/$(DASH_HOST)/mkinit \
	    $(addprefix $(CURDIR)/$(DASH_SRC)/,$(DASH_PORT_CFILES))
	@python3 tools/gen/gen_signames.py --out $(DASH_GEN)/signames.c
	@touch $@

# THE ONE VENDORED PROGRAM. cjson_test is ours; userland/third_party/cjson/upstream/ is
# upstream's source byte for byte (see its README), and it is linked in
# per-binary rather than added to an archive so that nothing else can
# accidentally depend on third-party code. docs/design/libc-design.md's Stage 6
# is what it is for: a program nobody working on this repo wrote,
# compiled against this C library.
# System Update: one engine behind the command and the window (the
# window's component.mk names it too).
EXTRA_OBJS_update    = common/upd
# The optional components: removing is libbase's (base/ucomponent.h), adding
# back fetches, so it is the update engine's too.
EXTRA_OBJS_component = common/upd

# yescrypt (userland/third_party/yescrypt/upstream/: upstream's files byte for
# byte, plus the LICENSE collected from their headers) is
# linked into privd alone -- its component.mk names the objects -- and
# privd's pass.c is the one file that includes it.
$(BUILD)/userland/services/privd/pass.o: USERLAND_CFLAGS += -Iuserland/third_party/yescrypt/upstream
# Upstream's own notes (#warning on the SIMD it picked) and one always-false
# overflow guard on 64-bit -- not ours to edit.
$(BUILD)/userland/third_party/yescrypt/upstream/%.o: USERLAND_CFLAGS += -Wno-cpp -Wno-type-limits

EXTRA_OBJS_cjson_test = third_party/cjson/upstream/cJSON
EXTRA_OBJS_cjson_bench = third_party/cjson/upstream/cJSON
# speedtest parses speedtest.net's server list: the vendored parser's
# first shipped caller, linked in per-binary like the two above.
EXTRA_OBJS_speedtest = third_party/cjson/upstream/cJSON

# The extras for one binary, as real object paths.
uextra = $(patsubst %,$(BUILD)/userland/%.o,$(EXTRA_OBJS_$(notdir $(1))))

# SHARED LIBRARIES one binary links, beside the objects above. A .so is
# not an archive: naming it here puts a DT_NEEDED in that program and
# nothing in any other, so the code sits in /lib once however many
# programs use it.
ULIB_SO_sum = $(BUILD)/lib/libhash.so
# libhttp NEEDS libhash (uhttp_download's SHA-256), and a program's link
# must name it too for ld to resolve libhttp's references.
ULIB_SO_wget = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
ULIB_SO_speedtest = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
ULIB_SO_hwdata = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
ULIB_SO_update = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
ULIB_SO_component = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
# NetSurf's http/https fetcher (userland/third_party/netsurf/glue/fetch_http.c).
# GPL-2.0 binaries: libssl is taken under mbedTLS's GPL-2.0-or-later
# option for these two (LICENSE): nsmonkey here, webcontent in its
# component.mk.
ULIB_SO_nsmonkey = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
# The network process the Web Browser starts (MIT): libssl under Apache-2.0.
ULIB_SO_webnet = $(LIBHTTP_SO) $(LIBSSL_SO) $(BUILD)/lib/libhash.so
# The SMB client (libsmb's crypto is in libssl); the share daemon,
# smbfsd, names the same two in its component.mk.
ULIB_SO_smb = $(LIBSMB_SO) $(LIBSSL_SO)

ulibso = $(ULIB_SO_$(notdir $(1)))

# .SECONDEXPANSION lets the prerequisite list reference the stem: `$$*`
# survives make's first expansion (when the rule is read, and the stem
# isn't known yet) and is expanded a second time per target, once it is.
# Without it there is no way for one pattern rule to depend on a
# per-target variable, which is the whole point here.
.SECONDEXPANSION:

# --- the shared C library (dynlink Stage 3) --------------------------
#
# The SAME sources as libc.a, compiled a second time with -fpic into
# build/userland-pic/ (the geom.c compiled-twice pattern, one axis
# over) -- minus pthread.c, whose `__thread g_self` is TLS a library
# may not carry here: it lands in LIBC_NONSHARED instead, glibc's own
# libc_nonshared.a shape, statically linked into every DYNAMIC program
# that references it. errno needs no such trick -- g_errno lives in
# rt/sys.o, which is static in every binary, and libc.so reaches it
# through the exe's exported __errno_location.
LIBC_PIC_CFLAGS = $(subst -fpie,-fpic,$(USERLAND_CFLAGS))
LIBC_PIC_SHARED_CFLAGS = $(subst -fpie,-fpic,$(SHARED_CFLAGS))

LIBC_PIC_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(filter-out userland/libs/libc/pthread.c,$(LIBC_SRCS))) \
                $(patsubst userland/%.S,$(BUILD)/userland-pic/%.o,$(LIBC_ASM)) \
                $(BUILD)/userland-pic/shared/string.o \
                $(BUILD)/userland-pic/shared/knum.o \
                $(BUILD)/userland-pic/shared/kpath.o \
                $(BUILD)/userland-pic/shared/kfmt.o \
                $(BUILD)/userland-pic/shared/kappend.o \
                $(BUILD)/userland-pic/shared/heap_core.o \
                $(BUILD)/userland-pic/shared/caltime.o \
                $(BUILD)/userland-pic/shared/keycombo.o \
                $(BUILD)/userland-pic/shared/ksignal.o \
                $(BUILD)/userland-pic/shared/kfmt_cases.o \
                $(BUILD)/userland-pic/shared/ubsan.o

LIBC_NONSHARED = $(BUILD)/userland/libc_nonshared.a

$(BUILD)/userland-pic/%.o: userland/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LIBC_PIC_CFLAGS) $< -o $@

$(BUILD)/userland-pic/%.o: userland/%.S $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LIBC_PIC_CFLAGS) $< -o $@

$(BUILD)/userland-pic/shared/%.o: kernel/lib/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LIBC_PIC_SHARED_CFLAGS) $< -o $@

# --eh-frame-hdr: libc is built WITH unwind tables (above), and libgcc
# finds a library's through its PT_GNU_EH_FRAME (dl_iterate_phdr), which
# ld writes only when asked -- a C++ throw out of a qsort() comparator in
# a dynamic program crosses this library's frames.
LIBC_SO = $(BUILD)/lib/libc.so
$(LIBC_SO): $(LIBC_PIC_OBJS)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 --eh-frame-hdr -soname libc.so -o $@ $(LIBC_PIC_OBJS)

# --- the toolkit libraries, shared ------------------------------------
#
# /lib/libbase.so, libnet.so, libmedia.so, libui.so -- the same sources
# as the archives compiled a second time with -fpic, exactly as libc.so
# is. Before stage 5 they were ONE library, libuapp.so, mapped by every
# program; split, a command loads libbase and the C library, a network
# daemon adds libnet, and only a GUI program maps the widgets. /lib
# pages are shared through the image cache, so each is one copy in
# memory however many programs map it. No --gc-sections on a .so: it
# carries the whole library, and only touched pages are read.
#
# EACH LINKS ONLY THE ONES TO ITS LEFT (--as-needed, so its DT_NEEDED
# lists what it uses), and then TOOLKIT_LAYERS checks it: a symbol from
# a library to its right deletes the .so and fails the build, naming
# the module the symbol is in. The executable's half -- rt/'s objects
# and libc_nonshared.a, which every library here leaves undefined on
# purpose -- is what keeps this from being a plain `-z defs`.
SO_LINK = $(LD) -shared --hash-style=sysv -z max-page-size=4096
TOOLKIT_EXE_SIDE = $(USERLAND_RT) $(LIBC_NONSHARED)
TOOLKIT_LAYERS = python3 tools/build/check_lib_layers.py --search $(BUILD)/userland-pic/libs \
                 --exe-surface tools/build/lib_exe_symbols.txt --exe $(TOOLKIT_EXE_SIDE)

LIBBASE_PIC_OBJS  = $(patsubst $(BUILD)/userland/%.o,$(BUILD)/userland-pic/%.o,$(LIBBASE_OBJS))
LIBNET_PIC_OBJS   = $(patsubst $(BUILD)/userland/%.o,$(BUILD)/userland-pic/%.o,$(LIBNET_OBJS))
LIBMEDIA_PIC_OBJS = $(patsubst $(BUILD)/userland/%.o,$(BUILD)/userland-pic/%.o,$(LIBMEDIA_OBJS))
LIBUI_PIC_OBJS    = $(patsubst $(BUILD)/userland/%.o,$(BUILD)/userland-pic/%.o,$(LIBUI_OBJS))
LIBBASE_SO  = $(BUILD)/lib/libbase.so
LIBNET_SO   = $(BUILD)/lib/libnet.so
LIBMEDIA_SO = $(BUILD)/lib/libmedia.so
LIBUI_SO    = $(BUILD)/lib/libui.so
# A program's link names all four, RIGHT TO LEFT, under --as-needed: its
# DT_NEEDED then lists the ones it calls, and nobody keeps a list.
TOOLKIT_SO  = $(LIBUI_SO) $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO)

$(LIBBASE_SO): $(LIBBASE_PIC_OBJS) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) tools/build/check_lib_layers.py tools/build/lib_exe_symbols.txt
	@mkdir -p $(dir $@)
	$(SO_LINK) -soname libbase.so -o $@ $(LIBBASE_PIC_OBJS) --as-needed $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBC_SO) -- $@ || { rm -f $@; exit 1; }

$(LIBNET_SO): $(LIBNET_PIC_OBJS) $(LIBBASE_SO) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) tools/build/check_lib_layers.py tools/build/lib_exe_symbols.txt
	@mkdir -p $(dir $@)
	$(SO_LINK) -soname libnet.so -o $@ $(LIBNET_PIC_OBJS) --as-needed $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBBASE_SO) $(LIBC_SO) -- $@ || { rm -f $@; exit 1; }

$(LIBMEDIA_SO): $(LIBMEDIA_PIC_OBJS) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) tools/build/check_lib_layers.py tools/build/lib_exe_symbols.txt
	@mkdir -p $(dir $@)
	$(SO_LINK) -soname libmedia.so -o $@ $(LIBMEDIA_PIC_OBJS) --as-needed $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) -- $@ || { rm -f $@; exit 1; }

$(LIBUI_SO): $(LIBUI_PIC_OBJS) $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) tools/build/check_lib_layers.py tools/build/lib_exe_symbols.txt
	@mkdir -p $(dir $@)
	$(SO_LINK) -soname libui.so -o $@ $(LIBUI_PIC_OBJS) --as-needed $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) -- $@ || { rm -f $@; exit 1; }

$(LIBC_NONSHARED): $(BUILD)/userland/libs/libc/pthread.o
	@mkdir -p $(dir $@)
	rm -f $@
	$(AR) rcs $@ $^

# What a dynamic program links after its own objects: the toolkit
# libraries under --as-needed, so each lands in DT_NEEDED only when the
# program calls it, then the C library, always.
#
# libc_nonshared.a WHOLE, and that is the trap --as-needed sets: a
# library the program reaches only THROUGH another (libbase under a
# netd that calls only libnet) is not in the program's DT_NEEDED, and
# ld then extracts no archive member for ITS undefined symbols -- so
# libbase's pthread_mutex_lock went unresolved and the link failed.
# Every program carried pthread.o anyway while libuapp.so was a direct
# DT_NEEDED of all of them; this keeps that -- all of pthread.o in every
# dynamic program, which grew with the keys, rwlocks and cancellation
# libstdc++ needed (docs/design/cc-design.md, stage 2).
TOOLKIT_LINK = --as-needed $(TOOLKIT_SO) --no-as-needed \
               --whole-archive $(LIBC_NONSHARED) --no-whole-archive $(LIBC_SO)

# One link line for every DYNAMIC executable. --gc-sections is safe
# here ONLY because --export-dynamic makes exported symbols gc roots
# (measured: every one of libc.so's imports survives) -- binding is
# eager, so a dropped sys_* would kill the program at LAUNCH, not at
# the missing call. No -n: it would force a static link.
DYN_LINK = $(LD) --gc-sections --eh-frame-hdr -T userland/libs/rt/link-dyn.ld -nostdlib \
           --dynamic-linker=/lib/ld-toy.so --export-dynamic \
           --hash-style=sysv -z nocopyreloc

# The Stage-3 proof: a binary whose WHOLE libc is /lib/libc.so -- no
# libc.a on this line at all.
$(BUILD)/userland/tests/dynlibc_test.elf: $(BUILD)/userland/tests/dynlibc_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# EVERY /bin AND GUI PROGRAM LINKS libc.so AND THE TOOLKIT LIBRARIES IT CALLS
# -- --as-needed over all four, so `readelf -d` is the list (the user's 2026-08-28
# call, docs/decisions.md): both are only ever started through
# SYS_SPAWN -- a bare name at either shell spawns -- so nothing loses
# the legacy `run`, which refuses dynamic by design. /tests stays
# static because usertest_run drives it THROUGH `run` for the exit
# codes. These three patterns beat the generic static rule below by
# stem length (make picks the most specific match).
#
# THREE EXCEPTIONS, static on purpose:
#   init   -- pid 1; the machine must reach a shell with /lib broken
#             or missing, and init is what starts every service.
#   reboot -- THE RESCUE LEVER, and it must not depend on the thing a
#             rescue is usually needed for. `remote.py flash` replaces
#             /lib while the machine still runs the OLD kernel, so
#             between that write and the reboot every dynamic program
#             is one ABI change away from dying at spawn -- telnetd
#             included. A dynamic /bin/reboot is then the one command
#             that cannot run at the one moment it is wanted, and the
#             machine needs its power button pressed by hand. That
#             happened to both test laptops on 2026-09-07.
#   (toywm is NOT in that set, whatever an earlier comment here said:
#    its main() is userland/apps/system/toywm/toywm.c, so it matches the
#    dynamic apps/%.elf rule below. `readelf -d` on the built ELF is the
#    answer, not this list -- see docs/roadmap/roadmap.md's papercut.)
$(BUILD)/userland/utils/%.elf: $(BUILD)/userland/utils/%.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO) $$(call uextra,$$*) $$(call ulibso,$$*)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,$*) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(call ulibso,$*) $(TOOLKIT_LINK)

$(BUILD)/userland/services/%.elf: $(BUILD)/userland/services/%.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO) $$(call uextra,$$*) $$(call ulibso,$$*)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,$*) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(call ulibso,$*) $(TOOLKIT_LINK)

$(BUILD)/userland/apps/%.elf: $(BUILD)/userland/apps/%.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO) $$(call uextra,$$*) $$(call ulibso,$$*)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,$*) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(call ulibso,$*) $(TOOLKIT_LINK)

$(BUILD)/userland/services/init/init.elf: $(BUILD)/userland/services/init/init.o $(call uextra,init) $(USERLAND_RT) userland/libs/rt/link.ld $(TOOLKIT_A) $(LIBC)
	$(LD) -n --gc-sections --eh-frame-hdr -T userland/libs/rt/link.ld -nostdlib -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,init) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC)

$(BUILD)/userland/utils/reboot.elf: $(BUILD)/userland/utils/reboot.o $(USERLAND_RT) userland/libs/rt/link.ld $(TOOLKIT_A) $(LIBC)
	$(LD) -n --gc-sections --eh-frame-hdr -T userland/libs/rt/link.ld -nostdlib -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC)

# --- dynamic linking (dynlink Stage 2, docs/design/dynlink-design.md) -------
#
# /lib/ld-toy.so is a fixed-base ET_EXEC at ELF_LDSO_BASE (its link.ld
# and kernel/include/kernel/elf.h must agree), freestanding except for
# stack_chk.o -- which is freestanding too. It is NOT a program
# directory's: it seeds to /lib, not /bin.
#
# A shared library compiles -fpic (not the executables' -fpie -- fpie
# objects may not enter a shared object) and links with
# --hash-style=sysv (the loader's symbol lookup is sysv-hash only) and
# -z max-page-size=4096 (the loader maps segments file-backed, and a
# 2 MiB-aligned .so's offsets are not page-congruent under 4 KiB
# pages -- ld-toy refuses such a file by name).
LDSO    = $(BUILD)/lib/ld-toy.so
DYNLIBS = $(BUILD)/lib/libhello.so $(BUILD)/lib/libplug.so $(BUILD)/lib/libhash.so $(LIBSSL_SO) $(LIBHTTP_SO) \
          $(BUILD)/lib/libinit_a.so $(BUILD)/lib/libinit_b.so \
          $(BUILD)/lib/libtlsdyn.so $(BUILD)/lib/libtlsplug.so $(BUILD)/lib/libtlsie.so \
          $(BUILD)/lib/libtlsalign.so \
          $(LIBSMB_SO) $(LIBSDL3_SO) $(LIBSDL2_SO)

# /lib/snd/<name>.so -- one sound driver per chip, dlopen'd by
# /bin/snddrv. **ADDING A CARD IS A FILE HERE AND NOTHING ELSE**: the
# host scans the directory, so no list in this Makefile and no edit to
# snddrv.c. Discovered like every other source in this tree.
SND_PLUGIN_SRCS = $(shell find userland/drivers/snd -name '*.c' 2>/dev/null | sort)
SND_PLUGINS = $(patsubst userland/drivers/snd/%.c,$(BUILD)/lib/snd/%.so,$(SND_PLUGIN_SRCS))
# /lib/desklets/<id>.so -- one widget for the desktop each, dlopen'd by the
# desklet host; its manifest is data/usr/share/desklets/<id>.desklet. The
# same discovery: a new desklet is a file here and a manifest there.
DESKLET_SRCS = $(shell find userland/desklets -name '*.c' 2>/dev/null | sort)
DESKLET_PLUGINS = $(patsubst userland/desklets/%.c,$(BUILD)/lib/desklets/%.so,$(DESKLET_SRCS))

# `all` IS DECLARED AT THE TOP so that it stays the default goal, but
# five of its prerequisites are defined hundreds of lines BELOW it --
# and make expands an explicit rule's prerequisites AS IT READS THE
# RULE, so up there `$(LDSO)`, `$(DYNLIBS)`, `$(SND_PLUGINS)`,
# `$(LIBC_SO)` and the toolkit's were every one of them the empty
# string. `make all` therefore skipped ld-toy.so, the dynamic
# libraries, the ring-3 sound plugins, libc.so and the toolkit in
# silence: editing `userland/drivers/snd/usbaudio.c` and running `make all`
# left the old .so in place BYTE FOR BYTE, with nothing printed and
# nothing failing. Only `make iso` rebuilt them, because `seed` names
# them below their definitions -- so the bug hid behind the one command
# everybody runs anyway, and surfaced as a driver change that "did
# nothing".
#
# Prerequisites are CUMULATIVE across several rules for one target when
# at most one of them carries a recipe, so this line COMPLETES the rule
# at the top rather than replacing it. Keep it below every variable it
# names.
all: $(LDSO) $(DYNLIBS) $(SND_PLUGINS) $(DESKLET_PLUGINS) $(LIBC_SO) $(TOOLKIT_SO)

# THE SDK -- what a program for SaunaOS is built against: the headers,
# the static archives, the runtime objects and the linker scripts
# (docs/design/cc-design.md, stage 0). ONE TREE FOR TWO USES: the seed step
# copies it to the disk's /usr/include and /usr/lib, and it is the
# sysroot the host's x86_64-saunaos-gcc is configured with, so both see
# the same bytes. tools/build/stage_sdk.py decides the layout and which
# kernel headers ship (the compiler's own -M closure); it replaces the
# tree whole, so a deleted header leaves it. Its lib/ (the shared libraries,
# for the cross linker) and usr/bin/ (sdl2-config, with a compiler only)
# are not the disk's /usr. The SDL libraries are named by path: their
# variables are defined below, and a prerequisite expands when its rule
# is read.
SYSROOT    = $(BUILD)/sysroot
SDK_STAMP  = $(SYSROOT)/.staged
SDK_INPUTS = $(shell find userland/libs/libc/include \
               userland/libs/base userland/libs/net userland/libs/media userland/libs/ui \
               kernel/include/api kernel/include/abi -name '*.h' 2>/dev/null) \
             $(wildcard userland/libs/uixx/*.hpp) \
             userland/libs/rt/sys.h userland/libs/rt/link.ld userland/libs/rt/link-dyn.ld \
             $(LIBC) $(LIBC_NONSHARED) $(TOOLKIT_A) $(USERLAND_RT) tools/build/stage_sdk.py \
             $(LIBC_SO) $(TOOLKIT_SO) $(BUILD)/lib/libSDL3.so.0 $(BUILD)/lib/libSDL2-2.0.so.0 \
             $(wildcard userland/third_party/sdl3/upstream/include/SDL3/*.h \
                        userland/third_party/sdl2compat/upstream/include/SDL2/*.h)
$(SDK_STAMP): $(SDK_INPUTS)
	python3 tools/build/stage_sdk.py --build $(BUILD) --out $(SYSROOT)
	@touch $@
.PHONY: sdk
sdk: $(SDK_STAMP)
all: $(SDK_STAMP)

# THE x86_64-saunaos CROSS TOOLCHAIN (docs/design/cc-design.md, stage 1): GCC and
# binutils taught this OS by toolchain/patches/, built from pinned
# tarballs into toolchain/local/ -- OUTSIDE $(BUILD), so `make clean`
# keeps a build that takes minutes. Its sysroot is the SDK above, through
# a symlink, so it sees every later `make sdk`. Only EXTRAS=1 fetches the
# tarballs (they are GPL-3, and the licence is shown first); without them
# this refuses by name. A second run is a no-op. TOOLCHAIN= names another
# checkout's toolchain/local to use instead of building one here.
TOOLCHAIN ?= toolchain/local
.PHONY: toolchain
toolchain: $(SDK_STAMP)
	$(if $(call extra_on,toolchain),SAUNAOS_LICENSE=$(LICENSE) python3 tools/fetch/fetch_extras.py --only toolchain,@true)
	tools/build/build_toolchain.sh --prefix $(TOOLCHAIN) --sysroot $(SYSROOT)

# THE COMPILER THAT RUNS ON SaunaOS (docs/design/cc-design.md, stage 3): the same
# GCC and binutils built by the cross toolchain FOR this OS, into a
# staged /usr tree in toolchain/native/. OPT-IN: nothing builds it but
# this target, and the seed step copies it to the image only when it
# exists -- a default build and a clean clone carry no compiler. NOGPL=1
# never carries it. EXTRAS=1 fetches GMP, MPFR and MPC first, which the
# compiler links in (the native-toolchain row, licence shown), and GNU
# make (the native-make row; cc-design.md, stage 4), built after the
# compiler into the same tree because its build deletes that tree.
# docs/decisions/build.md, "The compiler on the machine is opt-in, staged
# as /usr, and never in a NOGPL image".
# .built-with is the cross toolchain's stamp: a later `make toolchain` with new
# patches leaves this compiler BEHIND, still working and generating other code
# (the image shipped one for five weeks). The seed step says so and
# release_assets.sh refuses.
NATIVE_TC ?= toolchain/native
.PHONY: native-toolchain
native-toolchain: toolchain
	$(if $(call extra_on,native-toolchain),SAUNAOS_LICENSE=$(LICENSE) python3 tools/fetch/fetch_extras.py --only native-toolchain,@true)
	$(if $(call extra_on,native-make),SAUNAOS_LICENSE=$(LICENSE) python3 tools/fetch/fetch_extras.py --only native-make,@true)
	tools/build/build_native_toolchain.sh --cross $(TOOLCHAIN) --sysroot $(SYSROOT)
	tools/build/build_native_make.sh --cross $(TOOLCHAIN) --sysroot $(SYSROOT)
	cp $(TOOLCHAIN)/.saunaos-toolchain $(NATIVE_TC)/.built-with

# SCUMMVM (docs/design/sdl-design.md, stage 4): ScummVM on its SDL2 backend,
# cross-built by the toolchain above from a pinned tarball into a staged
# /usr tree in toolchain/scummvm/, the native compiler's shape: OPT-IN,
# carried to the image only while it exists, never under NOGPL=1.
# EXTRAS=1 fetches the tarballs (the scummvm row, licences shown).
SCUMMVM_STAGE ?= toolchain/scummvm
.PHONY: scummvm
scummvm: toolchain
	$(if $(call extra_on,scummvm),SAUNAOS_LICENSE=$(LICENSE) python3 tools/fetch/fetch_extras.py --only scummvm,@true)
	tools/build/build_scummvm.sh --cross $(TOOLCHAIN) --sysroot $(SYSROOT)

# The codec parser comes off the -fpic shared path, so the graph walk
# in ring 3 is the kernel's own implementation (the geom.c rule).
$(BUILD)/lib/snd/hda.so: $(BUILD)/userland-pic/drivers/snd/hda.o $(BUILD)/userland-pic/shared/hda_codec.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname hda.so -o $@ 	      $(BUILD)/userland-pic/drivers/snd/hda.o $(BUILD)/userland-pic/shared/hda_codec.o $(LIBC_SO)

# The USB audio descriptor walk, compiled a second time for ring 3 --
# the same rule hda.so's codec parser follows.
$(BUILD)/lib/snd/usbaudio.so: $(BUILD)/userland-pic/drivers/snd/usbaudio.o $(BUILD)/userland-pic/shared/usb_audio_parse.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname usbaudio.so -o $@ \
	      $(BUILD)/userland-pic/drivers/snd/usbaudio.o $(BUILD)/userland-pic/shared/usb_audio_parse.o $(LIBC_SO)

$(BUILD)/lib/snd/%.so: $(BUILD)/userland-pic/drivers/snd/%.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname $*.so -o $@ $< $(LIBC_SO)

# A desklet calls the toolkit, already loaded in its host: the same four
# under --as-needed a program links.
$(BUILD)/lib/desklets/%.so: $(BUILD)/userland-pic/desklets/%.o $(TOOLKIT_SO) $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(SO_LINK) -soname $*.so -o $@ $< --as-needed $(TOOLKIT_SO) $(LIBC_SO)

$(BUILD)/userland/dynlib/%.o: USERLAND_CFLAGS := $(subst -fpie,-fpic,$(USERLAND_CFLAGS))

# GCC turns two stores of addresses side by side into one vector store FROM
# A TABLE of them, each entry a relocation (link.ld there).
$(BUILD)/userland/libs/ldso/ldso.o: USERLAND_CFLAGS += -fno-tree-slp-vectorize

$(LDSO): $(BUILD)/userland/libs/ldso/entry.o $(BUILD)/userland/libs/ldso/ldso.o $(BUILD)/userland/libs/rt/stack_chk.o userland/libs/ldso/link.ld
	@mkdir -p $(dir $@)
	$(LD) -n -pie --no-dynamic-linker -z text --gc-sections -T userland/libs/ldso/link.ld -nostdlib -o $@ $(BUILD)/userland/libs/ldso/entry.o $(BUILD)/userland/libs/ldso/ldso.o $(BUILD)/userland/libs/rt/stack_chk.o

$(BUILD)/lib/libhello.so: $(BUILD)/userland/dynlib/hello_dl.o
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libhello.so -o $@ $<

# libplug.so -- the dlopen proof. Nothing links against it on purpose:
# a plugin reached at runtime is the case DT_NEEDED cannot test. It
# links against libc.so so that dlopen has a DT_NEEDED to satisfy too.
$(BUILD)/lib/libplug.so: $(BUILD)/userland/dynlib/plug_dl.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libplug.so -o $@ $< $(LIBC_SO)

# libinit_a.so and libinit_b.so -- /tests/initfini_dyn_test's libraries,
# whose constructors write the order the loader ran them in. B NEEDS A,
# and the test names A first, so a reversed load order is caught.
$(BUILD)/lib/libinit_a.so: $(BUILD)/userland/dynlib/initfini_a.o
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libinit_a.so -o $@ $<
$(BUILD)/lib/libinit_b.so: $(BUILD)/userland/dynlib/initfini_b.o $(BUILD)/lib/libinit_a.so
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libinit_b.so -o $@ $< $(BUILD)/lib/libinit_a.so

# libtlsdyn.so, libtlsplug.so, libtlsie.so and libtlsalign.so --
# /tests/tls_dyn_test's thread-local storage in shared objects: one linked
# at startup, one dlopen()ed, and two a dlopen() must refuse (initial-exec
# TLS; a block aligned past a page). Their
# objects compile WITHOUT the tree's -ftls-model=local-exec, which no
# shared object can use: -fpic's default, global-dynamic.
TLS_DL_CFLAGS = $(subst -ftls-model=local-exec,,$(subst -fpie,-fpic,$(USERLAND_CFLAGS)))
$(BUILD)/userland/dynlib/tls_lib.o $(BUILD)/userland/dynlib/tls_plug.o $(BUILD)/userland/dynlib/tls_plug_ie.o $(BUILD)/userland/dynlib/tls_plug_align.o: USERLAND_CFLAGS := $(TLS_DL_CFLAGS)
$(BUILD)/lib/libtlsdyn.so: $(BUILD)/userland/dynlib/tls_lib.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libtlsdyn.so -o $@ $< $(LIBC_SO)
$(BUILD)/lib/libtlsplug.so: $(BUILD)/userland/dynlib/tls_plug.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libtlsplug.so -o $@ $< $(LIBC_SO)
$(BUILD)/lib/libtlsie.so: $(BUILD)/userland/dynlib/tls_plug_ie.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libtlsie.so -o $@ $< $(LIBC_SO)
$(BUILD)/lib/libtlsalign.so: $(BUILD)/userland/dynlib/tls_plug_align.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libtlsalign.so -o $@ $< $(LIBC_SO)

# libhash.so -- the first shared library here that exists to be USED
# rather than to prove the loader works. kcrc.o and ksha256.o come off
# the -fpic shared path (the same sources the kernel compiles for its GPT
# headers and its debugger's link), so one implementation serves both. It links
# against libc.so for memcpy/strcmp: ld-toy loads a library's own
# DT_NEEDED breadth-first, so nothing else has to know.
$(BUILD)/lib/libhash.so: $(BUILD)/userland/dynlib/uhash.o $(BUILD)/userland-pic/shared/kcrc.o \
                         $(BUILD)/userland-pic/shared/ksha256.o $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libhash.so -o $@ \
	      $(BUILD)/userland/dynlib/uhash.o $(BUILD)/userland-pic/shared/kcrc.o \
	      $(BUILD)/userland-pic/shared/ksha256.o $(LIBC_SO)

# libssl.so -- mbedTLS, vendored, as one shared object.
#
# A SHARED library rather than linked into wget, which is the opposite
# of the Doom/cJSON precedent and for a licence reason that runs the
# other way: doomgeneric is GPL-2 in an MIT tree, so the per-binary link
# is what keeps anything else from depending on it. mbedTLS is
# Apache-2.0, aggregates freely, and has three callers coming (wget,
# update, and whatever speaks HTTPS next) -- 355 KB of text once in /lib
# rather than once per program.
#
# THE VENDORED TREE IS NOT EDITED. Everything it needs is here, as
# flags:
#
#   -nostdinc + -isystem $(GCC_FREESTANDING_INC)
#       Nothing else in this build passes -nostdinc, so a header tolibc
#       lacks silently resolves to /usr/include's. mbedTLS asks
#       `__has_include(<sys/socket.h>)` and takes the host's if it is
#       there, which then conflicts with our own <sys/types.h>. The
#       -isystem restores stddef.h/stdint.h/stdarg.h, which are the
#       COMPILER's rather than the C library's. This is also why tolibc
#       needed a <limits.h>: GCC's ends in `#include_next <limits.h>`,
#       so without one -nostdinc fails inside GCC's own header.
#
#   -Uunix -U__unix -U__unix__ -U__linux__ -U__gnu_linux__
#       GCC predefines all of these for every SaunaOS compile, because
#       the host triple is Linux. mbedTLS reads them (library/common.h)
#       and concludes it may include <unistd.h> and <sys/time.h> for
#       getpid()-based fork protection. SaunaOS has no fork, so the
#       block is meaningless as well as unbuildable.
#
# Warnings off for the vendored tree and the frame warning KEPT, the
# same split and the same reason as DOOM_CFLAGS above.
GCC_FREESTANDING_INC := $(shell gcc -print-file-name=include)

MBEDTLS_CFLAGS = $(subst -Wextra,,$(subst -Wall,-w,$(LIBC_PIC_CFLAGS))) \
                 -nostdinc -isystem $(GCC_FREESTANDING_INC) \
                 -Uunix -U__unix -U__unix__ -U__linux__ -U__gnu_linux__ \
                 -DMBEDTLS_CONFIG_FILE='"saunaos_mbedtls_config.h"' \
                 -Iuserland/third_party/mbedtls/glue \
                 -Iuserland/third_party/mbedtls/upstream/include \
                 -Iuserland/third_party/mbedtls/upstream/library

# WILDCARDED, for the reason the Doom rules give: this is upstream's file set, so curating
# it by hand would mean keeping a second copy of somebody else's build
# in step. net_sockets.c and timing.c are the two exclusions -- both are
# POSIX host glue this OS has no equivalent for, and neither is reachable
# from the configuration (see that directory's README).
MBEDTLS_SRCS = $(filter-out %/net_sockets.c %/timing.c, \
                 $(wildcard userland/third_party/mbedtls/upstream/library/*.c))
MBEDTLS_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(MBEDTLS_SRCS))

$(BUILD)/userland-pic/third_party/mbedtls/upstream/library/%.o: userland/third_party/mbedtls/upstream/library/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(MBEDTLS_CFLAGS) $< -o $@

# OUR backend keeps every warning, exactly as userland/third_party/doom/glue/
# does. It needs mbedTLS's headers and the same -nostdinc treatment,
# because it includes them.
$(BUILD)/userland-pic/third_party/mbedtls/glue/%.o: userland/third_party/mbedtls/glue/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(subst -Wframe-larger-than=2048,-Wframe-larger-than=2048,$(LIBC_PIC_CFLAGS)) \
	      -nostdinc -isystem $(GCC_FREESTANDING_INC) \
	      -Uunix -U__unix -U__unix__ -U__linux__ -U__gnu_linux__ \
	      -DMBEDTLS_CONFIG_FILE='"saunaos_mbedtls_config.h"' \
	      -Iuserland/third_party/mbedtls/glue -Iuserland/third_party/mbedtls/upstream/include \
	      -Iuserland/third_party/mbedtls/upstream/library $< -o $@

MBEDTLS_BACKEND_SRCS = $(shell find userland/third_party/mbedtls/glue -name '*.c' 2>/dev/null | sort)
MBEDTLS_BACKEND_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(MBEDTLS_BACKEND_SRCS))

LIBSSL_SO = $(BUILD)/lib/libssl.so
$(LIBSSL_SO): $(MBEDTLS_OBJS) $(MBEDTLS_BACKEND_OBJS) $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libssl.so -o $@ \
	      $(MBEDTLS_OBJS) $(MBEDTLS_BACKEND_OBJS) $(LIBC_SO)

# libhttp.so -- the HTTP client, over a plain socket or a TLS session.
#
# SEPARATE FROM libssl.so, which is the split the two headers already
# describe: <utls.h> names no engine and <uhttp.h> names no cipher. It
# links libssl.so for the TLS half, libnet.so for uresolv and libbase.so
# for uinflate, and is checked like a toolkit library: it may use those
# and nothing to their right.
#
# uhttp.c is in userland/dynlib/ rather than userland/libs/net/ ON
# PURPOSE: a library directory is globbed wholesale into its .so, so
# putting it there would give every network program a dependency on
# mbedTLS.
LIBHTTP_SO = $(BUILD)/lib/libhttp.so
$(LIBHTTP_SO): $(BUILD)/userland/dynlib/uhttp.o $(BUILD)/userland/dynlib/uhttp_download.o \
               $(LIBSSL_SO) $(BUILD)/lib/libhash.so $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) \
               $(TOOLKIT_EXE_SIDE) tools/build/check_lib_layers.py tools/build/lib_exe_symbols.txt
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libhttp.so -o $@ \
	      $(BUILD)/userland/dynlib/uhttp.o $(BUILD)/userland/dynlib/uhttp_download.o \
	      $(LIBSSL_SO) $(BUILD)/lib/libhash.so --as-needed $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBSSL_SO) $(BUILD)/lib/libhash.so $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) \
	      -- $@ || { rm -f $@; exit 1; }

# libsmb.so -- the SMB2/3 client (<usmb.h>), for /bin/smb and
# /bin/smbfsd. In userland/dynlib/ for libhttp's reason: its crypto
# (<ucrypto.h>) is in libssl.so, and the toolkit must not depend on mbedTLS.
# usmb_dial.c is the SaunaOS transport; the protocol files also build on
# the host (tools/hostchecks/smb_hostcheck.py).
LIBSMB_OBJS = $(BUILD)/userland/dynlib/usmb.o $(BUILD)/userland/dynlib/usmb_auth.o \
              $(BUILD)/userland/dynlib/usmb_dial.o
LIBSMB_SO = $(BUILD)/lib/libsmb.so
$(LIBSMB_SO): $(LIBSMB_OBJS) $(LIBSSL_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) \
              tools/build/check_lib_layers.py
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libsmb.so -o $@ \
	      $(LIBSMB_OBJS) $(LIBSSL_SO) --as-needed $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBSSL_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) \
	      -- $@ || { rm -f $@; exit 1; }

# libSDL3.so.0 and libSDL2-2.0.so.0 -- SDL3, and SDL2's API over it
# (sdl2-compat), as SaunaOS's platform layer for ported programs
# (docs/design/sdl-design.md). Both zlib-licensed, so they ship in the base image.
#
# SaunaOS IS AN SDL "PRIVATE PLATFORM" (-DSDL_PLATFORM_PRIVATE): SDL reads
# glue/SDL_build_config_private.h for its configuration and finds
# SaunaOS's drivers by name, so the vendored tree is unpatched. __unix__
# stays defined (POSIX threads, timers, dlopen) and every Linux macro GCC
# predefines goes, __linux included -- SDL's platform check reads all
# three spellings. -nostdinc for mbedTLS's reason.
#
# THE FILE NAMES ARE SONAMES: sdl2-compat dlopen()s "libSDL3.so.0" at
# start, and ld-toy looks a bare name up in /lib.
#
# -Bsymbolic ON libSDL3, OR SDL2 PROGRAMS CANNOT START VIDEO. SDL3 calls
# its own API by its public names, and libSDL2 -- loaded first, so first
# in the search order -- exports the same names with SDL2's meanings:
# SDL3's SDL_VideoInit called sdl2-compat's SDL_InitSubSystem, read its
# 0 ("success" in SDL2) as false, and failed with no error set. Upstream
# avoids it on Linux through its dynamic API layer, which renames every
# internal call (SDL_Foo_REAL) and is off on a private platform.
include $(wildcard userland/third_party/sdl3/upstream/sources.mk userland/third_party/sdl2compat/upstream/sources.mk)

SDL_PORT_CFLAGS = -nostdinc -isystem $(GCC_FREESTANDING_INC) \
                  -U__linux__ -U__linux -U__gnu_linux__ -Ulinux \
                  -DSDL_PLATFORM_PRIVATE -DSDL_PLATFORM_PRIVATE_NAME='"SaunaOS"' -DNDEBUG \
                  -fvisibility=hidden \
                  -Iuserland/third_party/sdl3/glue -Iuserland/third_party/sdl3/upstream/include \
                  -Iuserland/third_party/sdl3/upstream/include/build_config \
                  -Iuserland/third_party/sdl3/upstream/src
# Warnings off for the vendored tree, the frame warning kept but sized
# for it -- NetSurf's split.
SDL_UPSTREAM_CFLAGS = $(subst -Wframe-larger-than=2048,-Wframe-larger-than=16384,\
                        $(subst -Wextra,,$(subst -Wall,-w,$(LIBC_PIC_CFLAGS)))) $(SDL_PORT_CFLAGS)

SDL3_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(SDL3_SRCS))
SDL3_GLUE_SRCS = $(shell find userland/third_party/sdl3/glue -name '*.c' 2>/dev/null | sort)
SDL3_GLUE_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(SDL3_GLUE_SRCS))

$(BUILD)/userland-pic/third_party/sdl3/upstream/%.o: userland/third_party/sdl3/upstream/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(SDL_UPSTREAM_CFLAGS) $< -o $@

# OUR drivers keep every warning, as DOOM's and mbedTLS's glue do.
$(BUILD)/userland-pic/third_party/sdl3/glue/%.o: userland/third_party/sdl3/glue/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(LIBC_PIC_CFLAGS) $(SDL_PORT_CFLAGS) $< -o $@

LIBSDL3_SO = $(BUILD)/lib/libSDL3.so.0
$(LIBSDL3_SO): $(SDL3_OBJS) $(SDL3_GLUE_OBJS) $(TOOLKIT_SO) $(LIBC_SO) $(TOOLKIT_EXE_SIDE) \
               tools/build/check_lib_layers.py
	@mkdir -p $(dir $@)
	$(LD) -shared -Bsymbolic --hash-style=sysv -z max-page-size=4096 -soname libSDL3.so.0 -o $@ \
	      $(SDL3_OBJS) $(SDL3_GLUE_OBJS) --as-needed $(LIBUI_SO) $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO)
	@$(TOOLKIT_LAYERS) --below $(LIBUI_SO) $(LIBMEDIA_SO) $(LIBNET_SO) $(LIBBASE_SO) $(LIBC_SO) \
	      -- $@ || { rm -f $@; exit 1; }

SDL2COMPAT_OBJS = $(patsubst userland/%.c,$(BUILD)/userland-pic/%.o,$(SDL2COMPAT_SRCS))
# SOURCE_DATE_EPOCH, the time of the last commit to sdl2-compat itself: sdl2_compat.c puts __DATE__ and
# __TIME__ in its version text, and the build's own minute there changed libSDL2's bytes on every rebuild,
# so gui_regress's input cache reran every SDL program with nothing changed (reproducible-builds.org's
# variable; GCC reads it). NOT the HEAD commit's time: that moves with every commit, and a clean build
# would change libSDL2 just as often. The current time only where git knows no such commit.
$(BUILD)/userland-pic/third_party/sdl2compat/upstream/%.o: userland/third_party/sdl2compat/upstream/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	SOURCE_DATE_EPOCH=$$(e=$$(git log -1 --format=%ct -- userland/third_party/sdl2compat 2>/dev/null); \
	                     echo $${e:-$$(date +%s)}) \
	$(CC) $(SDL_UPSTREAM_CFLAGS) -Iuserland/third_party/sdl2compat/upstream/include \
	      -Iuserland/third_party/sdl2compat/upstream/include/SDL2 $< -o $@

# NOT linked against libSDL3: sdl2-compat finds it with dlopen(), which
# is how it lets a newer SDL3 be dropped in under an old program.
LIBSDL2_SO = $(BUILD)/lib/libSDL2-2.0.so.0
$(LIBSDL2_SO): $(SDL2COMPAT_OBJS) $(LIBC_SO)
	@mkdir -p $(dir $@)
	$(LD) -shared --hash-style=sysv -z max-page-size=4096 -soname libSDL2-2.0.so.0 -o $@ \
	      $(SDL2COMPAT_OBJS) $(LIBC_SO)

# The one test with its own link line: a DYNAMIC executable.
# link-dyn.ld adds the .interp/.dynamic/GOT/PLT homes the static script
# has no segments for; --export-dynamic is what lets the library call
# back into the program (the shape a shared libc needs for the exe's
# __errno_location); --hash-style=sysv because the loader resolves
# against the EXECUTABLE's hash table too; -z nocopyreloc because ld
# otherwise turns a lib-data reference into an R_X86_64_COPY the
# loader deliberately does not implement (the GOT indirection -fpie
# already pays for is strictly better).
$(BUILD)/userland/tests/dyn_test.elf: $(BUILD)/userland/tests/dyn_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC) $(DYNLIBS) $(LDSO)
	$(LD) --gc-sections --eh-frame-hdr -T userland/libs/rt/link-dyn.ld -nostdlib --dynamic-linker=/lib/ld-toy.so --export-dynamic --hash-style=sysv -z nocopyreloc -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(BUILD)/lib/libhello.so $(TOOLKIT_A) $(LIBC)

# /tests/initfini_dyn_test: constructors across two libraries, A NAMED
# FIRST on purpose (the rule above libinit_a.so says why).
$(BUILD)/userland/tests/initfini_dyn_test.elf: $(BUILD)/userland/tests/initfini_dyn_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(BUILD)/lib/libinit_a.so $(BUILD)/lib/libinit_b.so $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(BUILD)/lib/libinit_a.so $(BUILD)/lib/libinit_b.so $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/canary_dyn_test: canary_test's probe in a DYNAMIC program, where
# ld-toy seeds the canary (userland/tests/canary_probe.h).
$(BUILD)/userland/tests/canary_dyn_test.elf: $(BUILD)/userland/tests/canary_dyn_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/tls_dyn_test: the executable reaches a library's variable with
# `extern __thread`, which local-exec cannot name -- initial-exec, and the
# loader's TPOFF64.
$(BUILD)/userland/tests/tls_dyn_test.o: USERLAND_CFLAGS := $(subst -ftls-model=local-exec,-ftls-model=initial-exec,$(USERLAND_CFLAGS))
$(BUILD)/userland/tests/tls_dyn_test.elf: $(BUILD)/userland/tests/tls_dyn_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(BUILD)/lib/libtlsdyn.so $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(BUILD)/lib/libtlsdyn.so $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/hash_test is DYNAMIC, and that is the point of it: the code it
# checks now lives in /lib/libhash.so, so a static link would prove the
# algorithms and nothing about the library. Same link line as any /bin
# program, which is what makes it a fair test of one.
$(BUILD)/userland/tests/hash_test.elf: $(BUILD)/userland/tests/hash_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(BUILD)/lib/libhash.so $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(BUILD)/lib/libhash.so $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/imgshare_test is DYNAMIC so its instances share ld-toy.so's and
# libc.so's pages the way every real program does -- what it judges is the
# image cache across the loader AND the dynamic linker's mappings.
$(BUILD)/userland/tests/imgshare_test.elf: $(BUILD)/userland/tests/imgshare_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/aslr_test is DYNAMIC so a library's address is one of the things
# it can see move.
$(BUILD)/userland/tests/aslr_test.elf: $(BUILD)/userland/tests/aslr_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC_NONSHARED) $(LIBC_SO)

# /tests/nsmonkey is DYNAMIC for hash_test's reason the other way round:
# its http/https fetcher speaks through /lib/libhttp.so, which a static
# link cannot reach.
$(BUILD)/userland/tests/nsmonkey.elf: $(BUILD)/userland/tests/nsmonkey.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LDSO) $$(call uextra,nsmonkey) $(ULIB_SO_nsmonkey)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,nsmonkey) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(ULIB_SO_nsmonkey) $(TOOLKIT_LINK)

# /tests/sdl3_test and /tests/sdl2_test are DYNAMIC for hash_test's
# reason -- what they judge is the library in /lib -- and link the way a
# /bin program does (TOOLKIT_LINK): libSDL3 takes pthread_* from the
# PROGRAM, so a program built with a narrower line fails sdl2-compat's
# dlopen() of it, unresolved, where a real one would not. sdl2_test links
# only libSDL2, which dlopen()s libSDL3 itself -- that load is half its
# point, so libSDL3 is a prerequisite and NOT on its link line. A
# program built against SDL sees what the SaunaOS cross compiler
# predefines: no Linux macros.
SDL_APP_CFLAGS = -U__linux__ -U__linux -U__gnu_linux__ -Ulinux
$(BUILD)/userland/tests/sdl3_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl3/upstream/include
$(BUILD)/userland/tests/sdl2_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl2compat/upstream/include
$(BUILD)/userland/tests/sdl3_test.elf: $(BUILD)/userland/tests/sdl3_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL3_SO) $(TOOLKIT_LINK)
$(BUILD)/userland/tests/sdlwin_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl3/upstream/include
$(BUILD)/userland/tests/sdlwin_test.elf: $(BUILD)/userland/tests/sdlwin_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL3_SO) $(TOOLKIT_LINK)
$(BUILD)/userland/tests/sdlmisc_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl3/upstream/include
$(BUILD)/userland/tests/sdlmisc_test.elf: $(BUILD)/userland/tests/sdlmisc_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL3_SO) $(TOOLKIT_LINK)
$(BUILD)/userland/tests/sdltone_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl3/upstream/include
$(BUILD)/userland/tests/sdltone_test.elf: $(BUILD)/userland/tests/sdltone_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL3_SO) $(TOOLKIT_LINK)
$(BUILD)/userland/tests/sdl2tone_test.o: USERLAND_CFLAGS += $(SDL_APP_CFLAGS) -Iuserland/third_party/sdl2compat/upstream/include
$(BUILD)/userland/tests/sdl2tone_test.elf: $(BUILD)/userland/tests/sdl2tone_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL2_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL2_SO) $(TOOLKIT_LINK)
$(BUILD)/userland/tests/sdl2_test.elf: $(BUILD)/userland/tests/sdl2_test.o $(USERLAND_RT) userland/libs/rt/link-dyn.ld $(TOOLKIT_SO) $(LIBC_NONSHARED) $(LIBC_SO) $(LIBSDL2_SO) $(LIBSDL3_SO) $(LDSO)
	$(DYN_LINK) -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(LIBSDL2_SO) $(TOOLKIT_LINK)

# --gc-sections drops every section nothing reaches, which is what
# makes linking against one archive cheap: `hello` references nothing in
# the toolkit archives and gains nothing from them. The archives go
# LAST -- a linker resolves archive members against the undefined
# symbols it has accumulated so far, so an archive placed before its
# callers contributes nothing and the link fails with undefined
# references.
$(BUILD)/userland/%.elf: $(BUILD)/userland/%.o $(USERLAND_RT) userland/libs/rt/link.ld $(TOOLKIT_A) $(LIBC) $$(call uextra,$$*)
	$(LD) -n --gc-sections --eh-frame-hdr -T userland/libs/rt/link.ld -nostdlib -o $@ $(BUILD)/userland/libs/rt/crt0.o $< $(call uextra,$*) $(BUILD)/userland/libs/rt/sys.o $(BUILD)/userland/libs/rt/stack_chk.o $(BUILD)/userland/libs/rt/sigtramp.o $(BUILD)/userland/libs/rt/tls.o $(TOOLKIT_A) $(LIBC)

# Sources SHARED between the kernel image and userland ELFs, compiled a
# second time with USERLAND_CFLAGS into build/userland/shared/.
#
# This is not duplicated code -- it is the same .c file built for a
# different target. The kernel objects are -mcmodel=kernel and cannot be
# linked into a ring-3 ELF (which is -mcmodel=large and links at
# VMM_USER_BASE), so a second compile is the only way to share the
# SOURCE: one implementation, not two that have to be kept in step.
#
# Everything listed here must be freestanding -- kernel/lib/string.c and
# knum.c include only <stddef.h>/<stdint.h>. A file that reaches for
# kernel state does not belong on this path.
#
# AND THE C LIBRARY IS TAKEN BACK OFF THE INCLUDE PATH HERE. A file on
# this list is compiled into BOTH rings, so it may only use the toolkit
# -- kernel/lib/klineedit.c, kfmt.c and heap_core.c all include
# "string.h", and with -Iuserland/libs/libc/include in front that quoted include
# would silently resolve to the C library's header in the ring-3 build
# and the toolkit's in the kernel build: the same source line meaning
# two different files depending on which pass compiled it. Removing the
# flag makes "freestanding, toolkit only" something the build ENFORCES
# rather than something the comment above asks for.
SHARED_CFLAGS = $(subst $(LIBC_INCLUDES),,$(USERLAND_CFLAGS))

$(BUILD)/userland/shared/%.o: kernel/lib/%.c $(BUILD)/.sanitize-flag
	@mkdir -p $(dir $@)
	$(CC) $(SHARED_CFLAGS) $< -o $@

# The kernel is linked TWICE, and the reason is kernel ASLR.
#
# Pass 1 links with --emit-relocs (-q), which keeps the relocations in
# the output. tools/gen/genrelocs.py turns those into a table of every
# ABSOLUTE reference in the image, and pass 2 links that table in, so
# the kernel carries the list of words it must patch to run from a
# different address (kernel/arch/x86_64/reloc.c).
#
# This is not the usual two-pass chicken-and-egg, because kernel/arch/x86_64/linker.ld
# places .krelocs AFTER every section that can contain a fixup: adding
# the table cannot move any address the table records, so pass 1's
# addresses stay correct in pass 2. The --verify step re-derives the
# table from the FINAL image and fails the build if the two disagree,
# which is the only cheap way to notice that a section moved -- the
# expensive way is a kernel that does not boot.
KRELOCS_C = $(BUILD)/krelocs.c
KRELOCS_O = $(BUILD)/krelocs.o

# The panic's symbol table, generated the same way and for the same
# reason: kernel/arch/x86_64/linker.ld places .ksyms after every address it records, so
# pass 1's addresses stay correct in pass 2. See tools/gen/gen_syms.py.
KSYMS_C = $(BUILD)/ksyms.c
KSYMS_O = $(BUILD)/ksyms.o

$(BUILD)/kernel.pass1.elf: $(ASM_OBJECTS) $(C_OBJECTS) kernel/arch/x86_64/linker.ld
	$(LD) $(LDFLAGS) -q -o $@ $(ASM_OBJECTS) $(C_OBJECTS)

$(KRELOCS_C): $(BUILD)/kernel.pass1.elf tools/gen/genrelocs.py
	python3 tools/gen/genrelocs.py $< --out-c $@

$(KRELOCS_O): $(KRELOCS_C)
	$(CC) $(CFLAGS) -c $< -o $@

$(KSYMS_C): $(BUILD)/kernel.pass1.elf tools/gen/gen_syms.py
	python3 tools/gen/gen_syms.py $< --out-c $@

$(KSYMS_O): $(KSYMS_C)
	$(CC) $(CFLAGS) -c $< -o $@

.PRECIOUS: $(KSYMS_C)

# $(KRELOCS_C) is named here as well as via $(KRELOCS_O) because the
# recipe below READS it. Without that, make classifies it as an
# intermediate file -- generated only on the way to the .o -- and
# deletes it once the .o is built, so the next build's --verify has
# nothing to read and fails with a FileNotFoundError on a path that
# looks obviously correct. .PRECIOUS keeps it for the same reason.
.PRECIOUS: $(KRELOCS_C)

# kernel.map says which object each address came from: the GUI suite's
# cache maps a guest's kernel coverage through it (tools/lib/kcover.py).
$(KERNEL): $(ASM_OBJECTS) $(C_OBJECTS) $(KRELOCS_O) $(KRELOCS_C) $(KSYMS_O) $(KSYMS_C) kernel/arch/x86_64/linker.ld $(BUILD)/.strip-flag
	$(LD) $(LDFLAGS) -q -Map=$(BUILD)/kernel.map -o $(BUILD)/kernel.pass2.elf $(ASM_OBJECTS) $(C_OBJECTS) $(KRELOCS_O) $(KSYMS_O)
	@python3 tools/gen/genrelocs.py $(BUILD)/kernel.pass2.elf --verify $(KRELOCS_C)
	@python3 tools/gen/gen_syms.py $(BUILD)/kernel.pass2.elf --verify $(KSYMS_C)
	objcopy --remove-section='.rela.*' $(BUILD)/kernel.pass2.elf $@
	# THE DWARF COMES OUT, AND IT COMES OUT LAST -- after genrelocs and
	# gen_syms have read pass2, which both need the full symbol table.
	#
	# 4.3 MB of the 6.1 MB was debug information in sections no PT_LOAD
	# segment covers, so GRUB never read a byte of it: it cost only FILE
	# size, which is what TFTP copies on every `remote.py flash` and what
	# /boot has to hold. Splitting it out takes the installed kernel to
	# 1.7 MB and changes nothing about the running one.
	#
	# **--add-gnu-debuglink IS WHAT KEEPS EVERY TOOL WORKING.** It leaves
	# a pointer to kernel.debug in the stripped file, so addr2line, gdb
	# and tools/lib/panic_resolve.py resolve exactly as before with no
	# argument and no change -- as long as the two files stay in the same
	# directory, which is the one thing not to break here. `make debug`
	# and a panic address both depend on it.
	#
	# The in-kernel symbol table (.ksyms, from gen_syms.py) is NOT debug
	# information and survives, so a panic still prints function names on
	# a machine that has never seen kernel.debug.
	@if [ "$(STRIP)" != "0" ]; then \
	    objcopy --only-keep-debug $@ $(BUILD)/kernel.debug && \
	    objcopy --strip-debug $@ && \
	    objcopy --add-gnu-debuglink=$(BUILD)/kernel.debug $@ && \
	    echo "  kernel.bin `stat -c%s $@` bytes, debug info in kernel.debug"; \
	else \
	    rm -f $(BUILD)/kernel.debug; \
	    echo "  STRIP=0: kernel.bin keeps its debug info, `stat -c%s $@` bytes"; \
	fi

# Pulls in every .d file -MMD/-MP generated alongside its .o (same
# directory, same basename, e.g. build/apps/notepad.d next to
# build/apps/notepad.o) -- each one is a make fragment listing that .o's
# full header dependency chain, so changing a shared header like
# widgets.h or uappreg.h now correctly rebuilds every .o that includes
# it, not just the ones whose own .c file changed. This is what used to
# require "always make clean && make all before testing a GUI change"
# (see CLAUDE.md) -- a stale .o compiled against an old struct layout
# could silently sit next to freshly-rebuilt ones. Wrapped in `wildcard`
# so this is a no-op (no .d files exist yet) on a completely clean
# checkout, and `-include` (not `include`) so a missing/deleted .d file
# is silently ignored rather than a hard error -- both matter for
# `make clean` followed immediately by `make all` to still work.
#
# RECURSIVE, via `find`, and deliberately not a hand-written list of
# directories: this line used to name six of them
# ($(BUILD)/core/*.d $(BUILD)/drivers/*.d ...), which stopped matching
# anything under kernel/ the day source discovery went recursive and
# objects moved from build/core/ to build/kernel/core/. Nothing failed
# -- make simply had no dependency information for 88 of the 161 .d
# files, so `touch kernel/include/kernel/process.h && make all` rebuilt
# NOTHING and left every kernel object stale against the new header.
# That is precisely the bug this line exists to prevent (see the
# paragraph above), silently reintroduced by a directory move. A
# `find` can't drift that way. tools/checks/check_deps.py is the guard that
# proves it, and runs in preflight.sh and CI.
# **AND A .d IS NEVER REMADE.** make tries to rebuild every file it
# includes, and a .d has no rule -- so it falls through to the built-in
# `%: %.o` link rule, wants build/userland/dash/gen/builtins.d.o, and
# reaches the dash generated-source rule above, whose empty recipe
# claims it can produce ANY .c in that directory. The chain "succeeds"
# as far as make is concerned and then dies in the compiler:
#   cc1: fatal error: build/dash/gen/builtins.d.c: No such file
# It is intermittent (it needs the .d to look out of date) and it
# FAILS THE BUILD WITHOUT FAILING THE TARGET YOU ASKED FOR -- three
# times in one session, each leaving a stale kernel that tested as
# though the change had not been made. An empty rule says "already up
# to date" and stops the search.
%.d: ;

# FILES only, and not the live image's staging copy: a seeded /etc has
# directories named services.d and mounts.d, which make cannot include.
# SaunaOS programs for Linux: `make linux`.
include linux/linux.mk

-include $(shell find $(BUILD) -path $(BUILD)/live-seed -prune -o -name '*.d' -type f -print 2>/dev/null)

# Only created if it doesn't already exist -- see DISK_IMG's comment
# above for why this must never overwrite an existing image.
$(DISK_IMG):
	truncate -s 9G $@

# Every /bin binary this Makefile seeds onto $(DISK_IMG) -- the ELF
# build product on the left, the /bin name it's seeded as on the right.
# Add a row here (and nowhere else) to get a new binary onto disk at
# build time; no grub.cfg/iso recipe changes needed anymore, unlike
# when these were GRUB modules (see docs/decisions.md).

# Seeds $(DISK_IMG) with every userland ELF, plus the /usr/share/kbs/*
# keyboard-layout data files, via tools/build/seed_disk.py (see
# docs/decisions.md) -- this is what gets each binary onto disk now,
# replacing both the old boot-time BIN_BOOTSTRAP/GRUB-module install
# (kernel/core/kernel.c, lspci only) and the older still per-binary
# GRUB-module test harnesses (kernel/core/*_test.c, all the rest --
# see docs/decisions.md for the full migration). Runs every `make iso`,
# not just when $(DISK_IMG) is first created: `sync`'s content-hash
# compare makes every call after the first a fast no-op unless
# something actually changed, so this always leaves disk.img current
# with whatever was just built. PHONY (not a real file target)
# specifically so it re-runs every time rather than being skipped once
# its prerequisites look up to date -- the "up to date" check IS the
# content-hash compare inside sync itself, not something make's own
# mtime logic should try to shortcut.
#
# The /usr/share/kbs layouts are regenerated here (not hand-maintained) by
# tools/gen/gen_kbs.py --all, whose LAYOUTS table is the one list -- see
# that script's top comment. It needs `xkbcli` (Debian/Ubuntu: `apt-get install
# libxkbcommon-tools`). WITHOUT xkbcli the step is skipped with a warning
# -- nothing in $(SEED_DIR)/sync/usr/share/kbs reaches disk.img, and the
# kernel's compiled-in US table (keyboard_layout.c) keeps the keyboard
# working. WITH xkbcli, A LAYOUT THAT FAILS TO GENERATE FAILS THE BUILD
# (`|| exit 1`): Settings lists /usr/share/kbs, so a half-written set would
# offer a layout that falls back to US when picked.
# EXTRAS=1 fetches the optional, differently-licensed material before
# seeding -- today that is the Doom shareware IWAD. OFF by default, so no
# ordinary build reaches the network and no ordinary image carries
# anything but ours. LICENSE=agree answers the licence prompt, which a
# build with no terminal cannot answer and is REFUSED rather than hung on
# (the mtools trap, from a different direction). tools/fetch/fetch_extras.py
# holds the registry and the reasoning.
# EXTRAS=1 (or `all`) is every extra an image carries; EXTRAS=doom,soundfont
# names some (`tools/fetch/fetch_extras.py --list`). A licence answered NO
# leaves that extra out and the build goes on; one nobody could answer (no
# terminal) still fails it. extra_on: whether the extra NAME is wanted.
EXTRAS ?=
LICENSE ?=
EXTRAS_LIST = $(filter-out 0 no off,$(subst $(COMMA), ,$(EXTRAS)))
EXTRAS_ALL = $(filter 1 all yes,$(EXTRAS_LIST))
EXTRAS_NAMED = $(filter-out 1 all yes,$(EXTRAS_LIST))
extra_on = $(or $(EXTRAS_ALL),$(filter $(1),$(EXTRAS_NAMED)))
seed: $(DISK_IMG) $(USERLAND_ELVES) $(KERNEL) $(LDSO) $(DYNLIBS) $(SND_PLUGINS) $(DESKLET_PLUGINS) $(LIBC_SO) $(TOOLKIT_SO) $(MODULE_KOS) $(MODULE_ALIAS) $(BUILD)/conf.mk $(KERNEL_MEDIA) $(SDK_STAMP)
	$(if $(EXTRAS_LIST),SAUNAOS_LICENSE=$(LICENSE) python3 tools/fetch/fetch_extras.py$(if $(EXTRAS_ALL),,$(foreach e,$(EXTRAS_NAMED), --only $(e))),@true)
	# WHILE THIS EXISTS seed/sync IS HALF WRITTEN, and update_server.py's
	# /dev channel refuses rather than serve it. A failed seed leaves it
	# behind on purpose: that tree is half written too.
	@mkdir -p $(BUILD) && touch $(BUILD)/.seeding
	# The profile and local overrides THIS staging was built with, for
	# the publish refusal and preflight's note -- conf.mk itself is
	# rewritten by any later make, so it says nothing about the tree
	# staged here.
	@grep -hE '^# (profile: |.* overrides: )' $(BUILD)/conf.mk > $(BUILD)/seed-overrides 2>/dev/null || true
	$(if $(KDEBUG),@echo '# kdebug: $(KDEBUG)' >> $(BUILD)/seed-overrides,@true)
	mkdir -p $(SEED_DIR)/sync/bin $(SEED_DIR)/sync/tests
	# The dynamic loader and the shared libraries -- /lib is theirs
	# (docs/reference/filesystem-layout.md).
	mkdir -p $(SEED_DIR)/sync/lib
	cp $(LDSO) $(DYNLIBS) $(LIBC_SO) $(TOOLKIT_SO) $(SEED_DIR)/sync/lib/
	# The sound drivers, one .so per chip (userland/libs/libc/include/snd_driver.h).
	# /bin/snddrv scans this directory, so a new card lands here and
	# nothing else changes.
	mkdir -p $(SEED_DIR)/sync/lib/snd
	cp $(SND_PLUGINS) $(SEED_DIR)/sync/lib/snd/
	# The desktop's widgets, one .so each (ui/udesklet.h); the host lists
	# /usr/share/desklets and loads what a manifest names.
	mkdir -p $(SEED_DIR)/sync/lib/desklets
	cp $(DESKLET_PLUGINS) $(SEED_DIR)/sync/lib/desklets/
	# The loadable modules and their alias table (docs/design/modules-design.md).
	mkdir -p $(SEED_DIR)/sync/lib/modules
	cp $(MODULE_KOS) $(MODULE_ALIAS) $(SEED_DIR)/sync/lib/modules/
	# The SDK (the $(SDK_STAMP) rule). /usr/include and /usr/lib are the
	# build's outright, so they are replaced whole here, and seed/exact
	# has tfs3_writer.py's sync prune them on the image too -- sync is
	# otherwise additive, and a stale header still compiles.
	rm -rf $(SEED_DIR)/sync/usr/include $(SEED_DIR)/sync/usr/lib
	mkdir -p $(SEED_DIR)/sync/usr
	cp -r $(SYSROOT)/usr/include $(SYSROOT)/usr/lib $(SEED_DIR)/sync/usr/
	# The native toolchain, when this checkout built one (`make
	# native-toolchain`) and NOGPL is off: /usr/bin, /usr/libexec, and
	# GCC's runtime beside the SDK in /usr/lib and /usr/include. /usr/bin
	# and /usr/libexec are mirrored exactly too, so an image stops
	# carrying the compiler when the checkout stops having one -- rather
	# than keeping a gcc whose libgcc the /usr/lib mirror just removed.
	rm -rf $(SEED_DIR)/sync/usr/bin $(SEED_DIR)/sync/usr/libexec
	$(if $(filter 1,$(NOGPL)),@true,@if [ -x $(NATIVE_TC)/usr/bin/gcc ]; then \
	    echo "seed: the native toolchain ($(NATIVE_TC)) goes in /usr"; \
	    cp -r --preserve=links $(NATIVE_TC)/usr/. $(SEED_DIR)/sync/usr/; \
	    cp $(SYSROOT)/usr/bin/sdl2-config $(SEED_DIR)/sync/usr/bin/; \
	    cmp -s $(TOOLCHAIN)/.saunaos-toolchain $(NATIVE_TC)/.built-with || \
	        echo "seed: WARNING: the native compiler is older than the cross toolchain -- run make native-toolchain"; fi)
	# The shared C++ runtime, when this checkout's cross toolchain has one
	# (`make toolchain`) and NOGPL is off: /lib/libstdc++.so.6 and
	# /lib/libgcc_s.so.1, which every C++ program it builds links by
	# default, as on Linux (docs/design/cc-design.md, "A shared C++ runtime").
	# REMOVED FIRST, and named in seed/exact below: a NOGPL image, or one
	# after the toolchain is gone, must not keep the last build's copies.
	# Its notice and the exception it is under go with it, or go too.
	rm -f $(SEED_DIR)/sync/lib/libstdc++.so.6 $(SEED_DIR)/sync/lib/libgcc_s.so.1 \
	    $(SEED_DIR)/sync/usr/share/licenses/cxx-runtime.txt
	$(if $(filter 1,$(NOGPL)),@true,@if [ -f $(TOOLCHAIN)/x86_64-saunaos/lib/libstdc++.so.6 ]; then \
	    echo "seed: the shared C++ runtime ($(TOOLCHAIN)) goes in /lib"; \
	    mkdir -p $(SEED_DIR)/sync/usr/share/licenses && \
	    cp data/licenses/cxx-runtime.txt $(SEED_DIR)/sync/usr/share/licenses/ && \
	    cp -L $(TOOLCHAIN)/x86_64-saunaos/lib/libstdc++.so.6 $(TOOLCHAIN)/x86_64-saunaos/lib/libgcc_s.so.1 \
	       $(SEED_DIR)/sync/lib/; fi)
	# ScummVM, when this checkout built it (`make scummvm`) and NOGPL is
	# off: /usr/bin/scummvm, /usr/share/scummvm, its licences. Its data
	# directory is mirrored exactly, as /usr/bin is.
	rm -rf $(SEED_DIR)/sync/usr/share/scummvm
	$(if $(filter 1,$(NOGPL)),@true,@if [ -x $(SCUMMVM_STAGE)/usr/bin/scummvm ]; then \
	    echo "seed: ScummVM ($(SCUMMVM_STAGE)) goes in /usr"; \
	    cp -r $(SCUMMVM_STAGE)/usr/. $(SEED_DIR)/sync/usr/; fi)
	printf '# image directories (and files) tfs3_writer.py sync mirrors exactly (Makefile, seed)\n/usr/include\n/usr/lib\n/usr/bin\n/usr/libexec\n/usr/share/scummvm\n/lib/libstdc++.so.6\n/lib/libgcc_s.so.1\n' > $(SEED_DIR)/exact
	# Destination comes from the SOURCE DIRECTORY, not from a list:
	# build/userland/{gui,bin}/x.elf -> /bin/x, build/userland/tests/x.elf
	# -> /tests/x, with $(call seed_name,...) applying the three renames.
	# See "userland source layout" above for why this is derived.
	# apps/<class>/<name>/<name>.elf -> /bin/wm/<class>/<name>, keeping
	# the class directory: the path relative to apps/ less its last two
	# parts IS the class, so adding apps/games/ later needs no edit here.
	mkdir -p $(SEED_DIR)/sync/bin/wm
	$(foreach e,$(filter $(BUILD)/userland/apps/%,$(USERLAND_ELVES)),\
	    mkdir -p $(SEED_DIR)/sync/bin/wm/$(call app_class,$(e)) && \
	    cp $(e) $(SEED_DIR)/sync/bin/wm/$(call app_class,$(e))/$(call seed_name,$(e));)
	$(foreach e,$(filter $(BUILD)/userland/utils/% $(BUILD)/userland/services/%,$(USERLAND_ELVES)),cp $(e) $(SEED_DIR)/sync/bin/$(call seed_name,$(e));)
	# /bin/sh IS DASH, a hard link (tfs3_writer.py's sync seeds a link as
	# one): the POSIX shell a program asks for by that path -- make's
	# recipes, `#!/bin/sh` scripts. tosh stays the login shell and system()'s.
	ln -f $(SEED_DIR)/sync/bin/dash $(SEED_DIR)/sync/bin/sh
	$(foreach e,$(filter $(BUILD)/userland/tests/%,$(USERLAND_ELVES)),cp $(e) $(SEED_DIR)/sync/tests/$(call seed_name,$(e));)
	# The scripts /tests/toshscript_test runs in tosh and in dash.
	cp userland/tests/toshscript.cases $(SEED_DIR)/sync/tests/
	# ...and those /tests/scripttools_test runs, with GNU's answers in them.
	cp userland/tests/scripttools.cases $(SEED_DIR)/sync/tests/
	# The PCI ID database, staged the same way the ELFs above are, and
	# for the same reason: $(SEED_DIR)/sync is a build-staging tree that
	# `make clean` deletes wholesale and .gitignore excludes, so nothing
	# hand-authored can live there. The tracked master copy is
	# data/pci.ids -- see that directory's entry in README.md, and
	# LICENSE's "Third-party data" section for what governs it.
	mkdir -p $(SEED_DIR)/sync/usr/share/hwdata
	cp $(PCI_IDS) $(SEED_DIR)/sync/usr/share/hwdata/pci.ids
	cp $(USB_IDS) $(SEED_DIR)/sync/usr/share/hwdata/usb.ids
	# PROSE AND A FIXTURE SHIP, and they are deliberately not one.
	#
	# /usr/share/doc/guide/ is a DOCUMENT -- prose about this system,
	# meant to be read. /tests/sample.txt is a FIXTURE: every line names
	# its own number, and the content is hostile on purpose (a
	# 400-column line, an exactly-80 one, trailing spaces, a tab, and a
	# last line with no newline). Splitting them is what lets the
	# fixture be awkward without making the document worse to read, and
	# what lets the document be edited without breaking a test's line
	# numbers. Both exist because anything that pages, scrolls or edits
	# needed a real subject and had to manufacture one -- and the usual
	# way, repeating a line, produces content whose movement is
	# pixel-identical. See docs/reference/filesystem-layout.md.
	# /install -- THE FOUR FILES `install` NEEDS TO MAKE A DISK BOOT,
	# carried by every SaunaOS filesystem rather than read out of /boot.
	#
	# A LIVE BOOT HAS NO /boot AT ALL: GRUB loads the kernel and a
	# filesystem image into RAM and nothing drives the medium after
	# that (there is no USB mass-storage driver here), so /boot is an
	# empty mount point. Installing from live media is how a real
	# machine gets SaunaOS, so the payload travels in the ROOT -- which
	# also means /bin/install reads one path on every medium instead of
	# one path per boot kind, the shape that rots.
	#
	# Staged, not tracked: kernel.bin and grub.cfg are build outputs and
	# core.img is generated by grub-mkimage, so nothing here is
	# hand-authored (CLAUDE.md's rule about sync/). A checkout without
	# GRUB's BIOS target stages nothing and says so; that build still
	# boots, it just cannot install itself.
	sed -e 's/@GRUB_TIMEOUT@/$(GRUB_TIMEOUT)/' -e 's|@KCMDLINE@|$(GRUB_KCMDLINE)|' boot/grub.cfg > $(BUILD)/grub-disk.cfg
	python3 tools/build/install_grub.py --stage-payload $(SEED_DIR)/sync/install \
	    --kernel $(KERNEL_MEDIA) --grub-cfg $(BUILD)/grub-disk.cfg
	# Getting started, and each other category of hand-written pages:
	# Markdown like the command pages, so
	# Help and `doc` read them the same way. A category is a directory,
	# so a new one needs no line here.
	for d in data/usr/share/doc/*/; do \
		mkdir -p $(SEED_DIR)/sync/usr/share/doc/$$(basename $$d) && \
		cp $$d*.md $(SEED_DIR)/sync/usr/share/doc/$$(basename $$d)/ || exit 1; \
	done
	# Windows programs: every call w16 answers, and the stand-ins, GENERATED
	# from the comment above each handler in userland/utils/w16/ (Wine's c2man
	# shape); a call without its block fails here.
	python3 tools/gen/gen_w16_calls.py -o $(SEED_DIR)/sync/usr/share/doc/windows
	# The command pages, staged UNCONVERTED from docs/commands/ -- the
	# same Markdown the repository is written in, rendered at display
	# time by /bin/doc (userland/libs/base/umd.h says why not at build time).
	# README.md is the generated host-side index, not a page.
	mkdir -p $(SEED_DIR)/sync/usr/share/doc/cmd
	cp docs/commands/*.md $(SEED_DIR)/sync/usr/share/doc/cmd/
	rm -f $(SEED_DIR)/sync/usr/share/doc/cmd/README.md
	cp data/tests/sample.txt $(SEED_DIR)/sync/tests/sample.txt
	# Two more fixtures, beside it: the shatter effect's option file in
	# each of its motions. A test puts one in place with `cp` --
	# the debug console's `sh` runs a program and does not lex a
	# redirect, so a file a test needs on disk has to ship.
	cp data/tests/shatter_pour.conf data/tests/shatter_explode.conf $(SEED_DIR)/sync/tests/
	# Desktop entries -- what the Start menu and the desktop icons are
	# built FROM (see docs/reference/filesystem-layout.md). Hand-authored and
	# tracked under data/wm/, staged here for the same reason pci.ids is:
	# sync/ is a build-staging tree `make clean` deletes wholesale.
	mkdir -p $(SEED_DIR)/sync/usr/wm/applications $(SEED_DIR)/sync/usr/wm/startup
	cp data/wm/applications/*.desktop $(SEED_DIR)/sync/usr/wm/applications/
	# TryExec= (freedesktop's): an entry whose program this build does not
	# carry is left out -- ScummVM's two, without `make scummvm` or under
	# NOGPL=1 -- and so is ScummVM's front, which has nothing to start.
	@for f in $(SEED_DIR)/sync/usr/wm/applications/*.desktop; do \
	    t=$$(sed -n 's/^TryExec=//p' "$$f"); \
	    if [ -n "$$t" ] && [ ! -e "$(SEED_DIR)/sync$$t" ]; then rm -f "$$f"; echo "seed: no $$t, so no $$(basename $$f)"; fi; \
	done
	@[ -e $(SEED_DIR)/sync/usr/bin/scummvm ] || rm -f $(SEED_DIR)/sync/bin/wm/apps/scummvm
	# NOGPL=1: no entry for a program that was not built, and none of the
	# program itself left in staging by an earlier full build (sync/ only
	# adds, so a disk image needs `make clean-disk` too -- docs/guides/building.md).
	$(if $(filter 1,$(NOGPL)),@for d in $(NOGPL_DROPS); do \
	    n=$$(basename $$d .c); \
	    for f in $(SEED_DIR)/sync/usr/wm/applications/*.desktop; do \
	        if grep -qE "^Exec=/bin/(.*/)?$$n( |$$)" "$$f"; then rm -f "$$f"; echo "seed: NOGPL leaves out $$(basename $$f)"; fi; \
	    done; \
	    find $(SEED_DIR)/sync/bin -name "$$n" -type f -delete; \
	done)
	# Screensaver option descriptors -- what each saver lets you change
	# (userland/libs/base/usaver.h). NOT in /bin/wm/savers beside the programs:
	# the setting's choice list IS that directory, so a .saver file there
	# would become a saver you could select and which could not start.
	mkdir -p $(SEED_DIR)/sync/usr/wm/savers
	cp data/wm/savers/*.saver $(SEED_DIR)/sync/usr/wm/savers/
	# ...and each saver's gallery picture (tools/gen/gen_saver_thumbs.py).
	cp data/wm/savers/*.jpg $(SEED_DIR)/sync/usr/wm/savers/
	# Window files (userland/libs/ui/uui_builder.h): each program's .ui is
	# tracked BESIDE ITS SOURCE and read at start from /usr/share/ui. The
	# directory is flat, so two programs' files sharing a name are refused
	# rather than one silently replacing the other.
	mkdir -p $(SEED_DIR)/sync/usr/share/ui
	@dup=$$(find userland/apps userland/services userland/utils -name '*.ui' -printf '%f\n' | sort | uniq -d); \
	if [ -n "$$dup" ]; then echo "seed: two .ui files share a name: $$dup"; exit 1; fi
	find userland/apps userland/services userland/utils -name '*.ui' -exec cp {} $(SEED_DIR)/sync/usr/share/ui/ \;
	# ...and the directory their VALUES are written to, empty. Shipped so
	# the first save has somewhere to land: nothing here creates a parent
	# directory, so an absent /etc/savers is a write that fails with the
	# settings page reporting success.
	mkdir -p $(SEED_DIR)/sync/etc/savers
	# w16's per-program settings (common/w16prefs.h), the same reason: the
	# Win16 Programs launcher writes there, and nothing creates the parent.
	mkdir -p $(SEED_DIR)/sync/etc/win16
	# Window-effect option descriptors, and the directory their values
	# land in -- the same pair as the savers above and the same reason
	# (userland/libs/base/ueffect.h). An effect with no descriptor simply has
	# no options, which is every effect but `shatter`.
	mkdir -p $(SEED_DIR)/sync/usr/wm/effects $(SEED_DIR)/sync/etc/effects
	cp data/wm/effects/*.effect $(SEED_DIR)/sync/usr/wm/effects/
	# Live wallpapers' option descriptors and the directory their values
	# land in -- the savers' pair again (userland/libs/ui/ulivewall.h).
	mkdir -p $(SEED_DIR)/sync/usr/wm/wallpapers $(SEED_DIR)/sync/etc/wallpapers
	cp data/wm/wallpapers/*.wallpaper $(SEED_DIR)/sync/usr/wm/wallpapers/
	# Terminal colour schemes -- one .scheme per palette the GUI Terminal
	# offers (userland/apps/apps/terminal/term.h). Read-only data, so /usr/share rather
	# than beside the binary; the chosen one is a key in ~/.config/terminal.conf.
	mkdir -p $(SEED_DIR)/sync/usr/share/terminal
	cp data/usr/share/terminal/*.scheme $(SEED_DIR)/sync/usr/share/terminal/
	# Desktop themes -- one .theme per look (userland/libs/ui/utheme_file.h,
	# docs/design/theme-design.md); /etc/themes holds the ones made here.
	# Each desklet's manifest (base/udesklet_file.h), beside its /lib/desklets/ plugin.
	mkdir -p $(SEED_DIR)/sync/usr/share/desklets
	cp data/usr/share/desklets/*.desklet $(SEED_DIR)/sync/usr/share/desklets/
	# Languages for coloured text (userland/libs/base/usyntax.h): one file each.
	mkdir -p $(SEED_DIR)/sync/usr/share/syntax
	cp data/usr/share/syntax/*.syntax $(SEED_DIR)/sync/usr/share/syntax/
	mkdir -p $(SEED_DIR)/sync/usr/share/themes $(SEED_DIR)/sync/etc/themes
	cp data/usr/share/themes/*.theme $(SEED_DIR)/sync/usr/share/themes/
	# Cursor themes -- one directory per theme, one file per shape (see
	# docs/reference/filesystem-layout.md). Generated by tools/gen/gen_cursors.py into
	# data/cursors/ and staged here for exactly the reason above: a file
	# written straight into sync/ is gitignored and deleted by `make
	# clean`, so it works on the machine that made it and exists nowhere
	# else. That happened -- the themes shipped absent and the desktop
	# silently fell back to its built-in shapes.
	@for t in data/cursors/*/; do \
	    mkdir -p $(SEED_DIR)/sync/usr/share/cursors/$$(basename $$t); \
	    cp $$t* $(SEED_DIR)/sync/usr/share/cursors/$$(basename $$t)/; \
	done
	# Runtime-loadable fonts -- one .ttf per face (see
	# docs/reference/filesystem-layout.md and kernel/drivers/font_face.c). The face
	# NAME is the filename without the extension, so adding a face is
	# dropping a file into data/fonts/ and nothing else. Tracked (not
	# copied from the host's installed fonts) deliberately: a build-time
	# dependency on a system font is the same failure that shipped images
	# with no keyboard layouts at all for months, silently. The LICENSE-*
	# files travel with them, which the fonts' own licenses require.
	mkdir -p $(SEED_DIR)/sync/usr/share/fonts
	cp data/fonts/*.ttf data/fonts/LICENSE-*.txt $(SEED_DIR)/sync/usr/share/fonts/
	# A pixel font's other sizes, which fontd picks by itself (docs/commands/fontd.md).
	mkdir -p $(SEED_DIR)/sync/usr/share/fonts/strikes
	cp data/fonts/strikes/*.ttf $(SEED_DIR)/sync/usr/share/fonts/strikes/
	# FALLBACK faces: what draws a character the interface face lacks
	# (/etc/fonts/fallback.conf orders them). A folder of their own so the
	# face picker and fontd, which list /usr/share/fonts itself, never offer
	# a symbol or emoji font as the interface face.
	mkdir -p $(SEED_DIR)/sync/usr/share/fonts/fallback
	cp data/fonts/fallback/*.ttf data/fonts/fallback/*.ttc data/fonts/fallback/LICENSE-*.txt $(SEED_DIR)/sync/usr/share/fonts/fallback/
	# The Doom IWAD, and ONLY under EXTRAS=1. It is the one seeded file
	# deliberately NOT in the repository -- `tools/fetch/fetch_wad.py` puts it
	# in data/doom/, and a clean checkout has no such directory (see
	# docs/decisions.md for the licensing reason). A missing WAD is not a
	# build failure: DOOM installs either way and says in its own window
	# that it could not find one.
	#
	# **GATED ON THE FLAG, NOT ON THE FILE.** Keying this off data/doom/
	# merely existing makes every later ordinary build carry somebody
	# else's material with no flag on the command line, and `make clean`
	# cannot undo it -- it wipes staging, and the next build copies from
	# data/ again.
	$(if $(call extra_on,doom),@if ls data/doom/*.wad >/dev/null 2>&1; then 	    mkdir -p $(SEED_DIR)/sync/usr/share/doom; 	    cp data/doom/*.wad $(SEED_DIR)/sync/usr/share/doom/; 	fi,@true)
	# What this image carries that is NOT ours, written by
	# tools/fetch/fetch_extras.py. It rides INSIDE the image because that is
	# the only note still attached to it when somebody decides whether to
	# publish it -- so it is gated on the same flag as the material it
	# describes, or an ordinary image claims to carry what it does not.
	$(if $(EXTRAS_LIST),@if [ -f data/usr/share/licenses/extras.txt ]; then 	    mkdir -p $(SEED_DIR)/sync/usr/share/licenses; 	    cp data/usr/share/licenses/extras.txt $(SEED_DIR)/sync/usr/share/licenses/; 	fi,@true)
	# Wallpapers -- one JPEG per background, named by filename without
	# the extension exactly as a font face is (see
	# docs/reference/filesystem-layout.md). Generated by tools/gen/gen_imgdata.py into
	# data/wallpapers/ and tracked, so a checkout with no Pillow still
	# has backgrounds; staged here for the same reason everything above
	# is, since sync/ is deleted by `make clean`. Adding one is dropping
	# a file into data/wallpapers/ and nothing else -- the desktop lists
	# the directory rather than holding a list.
	mkdir -p $(SEED_DIR)/sync/usr/share/wallpapers
	cp data/wallpapers/*.jpg $(SEED_DIR)/sync/usr/share/wallpapers/
	# A picture's sizes, <name>/<W>x<H>.jpg beside its <name>.jpg --
	# what base/uwallpaper.h picks from for the screen.
	for d in data/wallpapers/*/; do n=$$(basename $$d); [ $$n = animated ] && continue; \
	    mkdir -p $(SEED_DIR)/sync/usr/share/wallpapers/$$n || exit 1; \
	    for f in $$d*; do [ -f "$$f" ] || continue; \
	        cp "$$f" $(SEED_DIR)/sync/usr/share/wallpapers/$$n/ || exit 1; done; done
	# Animated pictures are LIVE wallpapers, listed beside the effects
	# (userland/libs/ui/ulivewall.h), so they have a directory of their own.
	mkdir -p $(SEED_DIR)/sync/usr/share/wallpapers/animated
	cp data/wallpapers/animated/*.gif data/wallpapers/animated/*.mpg $(SEED_DIR)/sync/usr/share/wallpapers/animated/
	# Sample pictures -- a BMP and GIF of each kind the decoders read,
	# two GIFs animated, generated by tools/gen/gen_imgdata.py --pictures and
	# tracked like the music, so a machine can try each with nothing
	# brought from elsewhere.
	mkdir -p $(SEED_DIR)/sync/usr/share/pictures
	cp data/usr/share/pictures/*.bmp data/usr/share/pictures/*.gif $(SEED_DIR)/sync/usr/share/pictures/
	# Sounds -- one WAV per effect, named by filename without the
	# extension (the same rule as a wallpaper or a font face). Generated
	# by tools/gen/gen_audio.py into data/usr/share/sounds/ and tracked, so a
	# checkout has sound without regenerating anything. Every file is in
	# a DIFFERENT format on purpose -- see that script's header.
	# w16's sample programs (docs/design/w16-design.md): NE executables BUILT here
	# from userland/utils/w16/samples/*.asm by tools/gen/gen_ne.py -- the project
	# ships no Microsoft file and tracks no generated binary for them. A
	# source that says `;w16: library` is a DLL, and named .dll -- matched as gen_ne.py reads it.
	mkdir -p $(SEED_DIR)/sync/usr/share/w16
	for s in userland/utils/w16/samples/*.asm; do \
		ext=exe; grep -Eq '^[[:space:]]*;w16:[[:space:]]*library([[:space:]]|$$)' $$s && ext=dll; \
		python3 tools/gen/gen_ne.py $$s -o $(SEED_DIR)/sync/usr/share/w16/$$(basename $$s .asm).$$ext || exit 1; \
	done
	# Its DOS programs (docs/design/dos-design.md): .COM and MZ files assembled here from
	# userland/utils/w16/samples/dos/*.asm by nasm; a source that says `;dos: exe` writes its own
	# MZ header and is named .exe, one that says `;dos: iso` is a sample disc image (discimg.inc), and one
	# that says `;dos: img` a sample floppy image (floppyimg.inc).
	mkdir -p $(SEED_DIR)/sync/usr/share/w16/dos
	for s in userland/utils/w16/samples/dos/*.asm; do \
		ext=com; grep -Eq '^[[:space:]]*;dos:[[:space:]]*exe([[:space:]]|$$)' $$s && ext=exe; \
		grep -Eq '^[[:space:]]*;dos:[[:space:]]*iso([[:space:]]|$$)' $$s && ext=iso; \
		grep -Eq '^[[:space:]]*;dos:[[:space:]]*img([[:space:]]|$$)' $$s && ext=img; \
		nasm -f bin -i userland/utils/w16/samples/dos/ $$s -o $(SEED_DIR)/sync/usr/share/w16/dos/$$(basename $$s .asm).$$ext || exit 1; \
	done
	# The sample music CD's sheet and its two audio tracks, files beside musicdisc.iso (musicdisc.asm).
	cp userland/utils/w16/samples/dos/musicdisc.cue $(SEED_DIR)/sync/usr/share/w16/dos/
	cp data/tests/sine440.wav $(SEED_DIR)/sync/usr/share/w16/dos/musicdisc-2.wav
	cp data/usr/share/music/first-boot.mp3 $(SEED_DIR)/sync/usr/share/w16/dos/musicdisc-3.mp3
	# ...and the guard (tools/lib/iso_guard.py) judges userland/ against build/userland, where no sample lands:
	# a stamp there says the samples were built after their source changed.
	touch build/userland/.w16-samples
	mkdir -p $(SEED_DIR)/sync/usr/share/sounds
	cp data/usr/share/sounds/*.wav $(SEED_DIR)/sync/usr/share/sounds/
	# The audio FIXTURE, beside /tests/sample.txt and for the same
	# reason: a steady 1 kHz tone at 44.1 kHz is what tools/tests/sweep/audio_test.py
	# measures on the host, and the shipped sounds are musical rather
	# than measurable.
	cp data/tests/sine1k.wav $(SEED_DIR)/sync/tests/sine1k.wav
	# A SECOND tone, because one recording containing one frequency
	# cannot judge a mixer -- tools/tests/sweep/soundd_test.py plays both at once
	# and requires both in the same recording.
	cp data/tests/sine440.wav $(SEED_DIR)/sync/tests/sine440.wav
	# ...and the same tone as an MP3, so the one host-side oracle that
	# measures FREQUENCY covers the decoder as well as the WAV path.
	cp data/tests/sine1k.mp3 $(SEED_DIR)/sync/tests/sine1k.mp3
	cp data/tests/sine1k.flac data/tests/ramp24.flac $(SEED_DIR)/sync/tests/
	# Music -- one MP3 or MIDI file per track, named by filename without the extension,
	# the same rule as a sound or a wallpaper. Generated by
	# tools/gen/gen_music.py and tracked, so a checkout has something to play.
	mkdir -p $(SEED_DIR)/sync/usr/share/music
	cp data/usr/share/music/*.mp3 data/usr/share/music/*.mid data/usr/share/music/*.flac $(SEED_DIR)/sync/usr/share/music/
	# Videos -- generated by tools/gen/gen_video.py and tracked like the
	# music, each clip a different container/codec path through
	# userland/libs/media/uvid*.c; and the decoders' fixtures beside the others
	# in /tests, with ffmpeg's own decode of tiny.mpg as the reference.
	mkdir -p $(SEED_DIR)/sync/usr/share/videos
	cp data/usr/share/videos/*.mpg data/usr/share/videos/*.avi $(SEED_DIR)/sync/usr/share/videos/
	cp data/tests/tiny.avi data/tests/tiny.mpg data/tests/tiny.yuv $(SEED_DIR)/sync/tests/
	# The pages tools/hostchecks/browser_hostcheck.py lays out on both sides.
	mkdir -p $(SEED_DIR)/sync/tests/web
	cp data/tests/web/* $(SEED_DIR)/sync/tests/web/
	# The UTF-8 corpus (docs/design/utf8-design.md, "Testing"): every script the
	# fonts carry, a CJK line drawn as boxes, stray bytes, and a Latin-1
	# file -- notepad_client_test.py opens them and reads the pixels.
	mkdir -p $(SEED_DIR)/sync/tests/utf8
	cp data/tests/utf8/* $(SEED_DIR)/sync/tests/utf8/
	# Unicode's names and blocks for the characters the fonts can draw
	# (tools/gen/gen_unicode_names.py, tracked), for the Character Map, and the
	# emoji list (tools/gen/gen_emojidata.py) for the picker and its Emoji page --
	# Unicode, Inc.'s data, so its notice travels with it.
	mkdir -p $(SEED_DIR)/sync/usr/share/unicode $(SEED_DIR)/sync/usr/share/licenses
	cp data/usr/share/unicode/names data/usr/share/unicode/blocks data/usr/share/unicode/emoji \
	   $(SEED_DIR)/sync/usr/share/unicode/
	cp data/licenses/unicode.txt $(SEED_DIR)/sync/usr/share/licenses/
	# NetSurf's run-time resources -- the user-agent stylesheets and its
	# Messages -- straight from the vendored port (docs/design/browser-design.md),
	# and left out with the port under NOGPL=1.
	$(if $(filter 1,$(NOGPL)),@true,mkdir -p $(SEED_DIR)/sync/usr/share/netsurf)
	$(if $(filter 1,$(NOGPL)),@true,cp userland/third_party/netsurf/upstream/resources/*.css userland/third_party/netsurf/upstream/generated/res/Messages data/usr/share/netsurf/* $(SEED_DIR)/sync/usr/share/netsurf/)
	# A FILM, and only under EXTRAS=1: tools/fetch/fetch_video.py's Big Buck
	# Bunny is the Blender Foundation's (CC BY), transcoded on this
	# machine into data/videos-extra/ (gitignored), its credit beside it.
	$(if $(call extra_on,video),@if ls data/videos-extra/*.mpg >/dev/null 2>&1; then cp data/videos-extra/* $(SEED_DIR)/sync/usr/share/videos/; fi,@true)
	# SoundFonts for the MIDI codec (userland/libs/media/usnd_mid.c). The built-in
	# bank is generated by tools/gen/gen_sf2.py and tracked, so a clean image
	# plays MIDI. A fetched bank (tools/fetch/fetch_soundfont.py, into
	# data/soundfonts/, gitignored) is GATED ON EXTRAS=1 for the same
	# reason the Doom WAD is: it is somebody else's material, and an
	# ordinary build must not carry it because a file happens to exist.
	mkdir -p $(SEED_DIR)/sync/usr/share/soundfonts
	cp data/usr/share/soundfonts/toy-gm.sf2 $(SEED_DIR)/sync/usr/share/soundfonts/
	$(if $(call extra_on,soundfont),@if ls data/soundfonts/*.sf2 >/dev/null 2>&1; then cp data/soundfonts/* $(SEED_DIR)/sync/usr/share/soundfonts/; fi,@true)
	# Application icons -- one QOI per icon NAME, which is what a
	# .desktop entry's Icon= key names (freedesktop's rule, and the same
	# filename-is-the-name rule fonts and cursor themes follow here).
	# Generated by tools/gen/gen_icons.py into data/icons/ and tracked, for
	# the reason every other staged directory is: sync/ is deleted by
	# `make clean`, so a file written straight into it exists on exactly
	# one machine.
	mkdir -p $(SEED_DIR)/sync/usr/share/icons
	cp data/icons/*.qoi $(SEED_DIR)/sync/usr/share/icons/
	# Service descriptors -- what init starts, one file per service (see
	# docs/design/init-design.md and data/etc/services.d/README.md). Tracked
	# under data/ and staged here for the same reason pci.ids and the
	# cursor themes are: sync/ is deleted by `make clean`.
	# Every file but the README, so adding a service is dropping a file
	# here -- the same rule data/wm/applications/ follows.
	mkdir -p $(SEED_DIR)/sync/etc/services.d
	@for f in data/etc/services.d/*; do \
	    if [ "$$(basename $$f)" != "README.md" ]; then \
	        cp $$f $(SEED_DIR)/sync/etc/services.d/; fi; \
	done
	# Programs that are not services but may ask init for realtime when
	# started by hand (data/etc/realtime.d/README.md). Same rule.
	mkdir -p $(SEED_DIR)/sync/etc/realtime.d
	@for f in data/etc/realtime.d/*; do \
	    if [ "$$(basename $$f)" != "README.md" ]; then \
	        cp $$f $(SEED_DIR)/sync/etc/realtime.d/; fi; \
	done
	# Config files that live directly in /etc rather than in a directory
	# of their own. net.conf is the naming and addressing rules /bin/netd
	# reads; it is seeded rather than compiled in because absent is a
	# supported state, and the point of a rules file is that it can be
	# edited on the machine.
	@for f in data/etc/*.conf; do \
	    if [ -f "$$f" ]; then cp "$$f" $(SEED_DIR)/sync/etc/; fi; \
	done
	# /etc/fonts/fallback.conf: the font fallback order (base/ufontfallback.h).
	mkdir -p $(SEED_DIR)/sync/etc/fonts
	cp data/etc/fonts/fallback.conf $(SEED_DIR)/sync/etc/fonts/fallback.conf
	# /etc/modules: the boot-time module list, comments only by default.
	cp data/etc/modules $(SEED_DIR)/sync/etc/modules
	# /etc/timezones: the city database, one "name,offset,dst,Label" row
	# per line. SHIPPED DATA, so it syncs like pci.ids rather than being
	# seeded once -- the kernel used to carry the table and write the
	# file itself, and nothing in ring 0 reads the offsets now.
	cp data/etc/timezones $(SEED_DIR)/sync/etc/timezones
	# /etc/shells: the shells the Terminal offers (userland/apps/apps/terminal/term.h).
	cp data/etc/shells $(SEED_DIR)/sync/etc/shells
	# /etc/environment: what init puts in every process's environment
	# (userland/services/init/init.c, seed_environment()).
	cp data/etc/environment $(SEED_DIR)/sync/etc/environment
	# /etc/passwd and /etc/group: root, `user` and `greeter`, read by
	# <pwd.h>/<grp.h> and by init's User= (docs/design/users-design.md) -- ONCE,
	# never synced, since the machine adds accounts (users D3a): a `make iso`
	# must not take away the people added on it.
	mkdir -p $(SEED_DIR)/once/etc
	cp data/etc/passwd $(SEED_DIR)/once/etc/passwd
	cp data/etc/group $(SEED_DIR)/once/etc/group
	# /etc/shadow: the password hashes (users D2a) -- ONCE, never synced: a
	# password set on the machine must survive the next `make iso`, and
	# owners.conf makes it root's and 0600. Absent (a disk from before), it
	# reads as no password for `user` and root locked, and `passwd` makes it.
	mkdir -p $(SEED_DIR)/once/etc
	cp data/etc/shadow $(SEED_DIR)/once/etc/shadow
	# /etc/login.conf: `autologin=user`, ONCE as well -- the machine's own
	# answer from then on (Settings > Users; privd clears it when the
	# account gets a password). A disk without it signs `user` in (init).
	cp data/etc/login.conf $(SEED_DIR)/once/etc/login.conf
	# /etc/resolv.conf: the nameserver DHCP learned, rewritten by netd -- which
	# runs as its own account and owns this file (owners.conf) but cannot
	# create one in /etc, so a fresh disk starts with it empty. ONCE: a sync
	# would put back the empty one over the lease's.
	printf '# Written by netd from its DHCP lease (docs/commands/dhcp.md).\n' > $(SEED_DIR)/once/etc/resolv.conf
	# The greeter account's home (users D2b): the login screen keeps
	# nothing there, but init starts a seat service in its home.
	mkdir -p $(SEED_DIR)/sync/var/lib/greeter
	# ...and the XDG base directories it names: a program makes only its
	# own folder under them (ScummVM's scummvm/), so a missing one sent
	# its settings to the working directory.
	# They are under the ACCOUNT's home, /home/user (users stage D1).
	mkdir -p $(SEED_DIR)/sync/home/user/.config $(SEED_DIR)/sync/home/user/.local/share \
	    $(SEED_DIR)/sync/home/user/.local/state $(SEED_DIR)/sync/home/user/.cache
	# /etc/locales: the regional formats, the same kind of shipped table
	# (userland/libs/libc/locale.c reads it).
	cp data/etc/locales $(SEED_DIR)/sync/etc/locales
	# The TLS trust store: one PEM per anchor, EMPTY by default. An empty
	# store is a supported state -- nothing is verifiable, so https
	# refuses rather than connecting to something it cannot vouch for.
	# `make iso EXTRAS=1` fetches Mozilla's bundle into data/, and every image
	# this checkout makes from then on carries it -- with its notice.
	mkdir -p $(SEED_DIR)/sync/etc/ssl/certs
	# The desktop's FOLDER: what is on the desktop IS this directory
	# (userland/apps/system/toywm/desktop.c). A few launchers are seeded ONCE -- the
	# writer's once/ mode copies a file only when it is missing -- so a
	# launcher deleted from the desktop stays deleted across `make iso`.
	mkdir -p $(SEED_DIR)/sync/home/user/Desktop $(SEED_DIR)/once/home/user/Desktop
	@for a in about files notepad settings terminal; do \
	    cp data/wm/applications/$$a.desktop $(SEED_DIR)/once/home/user/Desktop/; done
	cp data/wm/desktop/trash.desktop $(SEED_DIR)/once/home/user/Desktop/
	# /etc/skel (users D3a): what privd copies into a NEW account's home --
	# the same XDG folders and desktop launchers /home/user is seeded with.
	mkdir -p $(SEED_DIR)/sync/etc/skel/.config $(SEED_DIR)/sync/etc/skel/.local/share \
	    $(SEED_DIR)/sync/etc/skel/.local/state $(SEED_DIR)/sync/etc/skel/.cache \
	    $(SEED_DIR)/sync/etc/skel/Desktop
	@for a in about files notepad settings terminal; do \
	    cp data/wm/applications/$$a.desktop $(SEED_DIR)/sync/etc/skel/Desktop/; done
	cp data/wm/desktop/trash.desktop $(SEED_DIR)/sync/etc/skel/Desktop/
	@for f in data/etc/ssl/certs/*; do \
	    if [ -f "$$f" ] && [ "$$(basename $$f)" != "README.md" ]; then \
	        cp "$$f" $(SEED_DIR)/sync/etc/ssl/certs/; fi; \
	done
	@mkdir -p $(SEED_DIR)/sync/usr/share/licenses; \
	if [ -f data/etc/ssl/certs/mozilla-roots.pem ]; then \
	    cp data/licenses/ca-bundle.txt $(SEED_DIR)/sync/usr/share/licenses/; \
	else rm -f $(SEED_DIR)/sync/usr/share/licenses/ca-bundle.txt \
	    $(SEED_DIR)/sync/etc/ssl/certs/mozilla-roots.pem; fi
	# AVAILABLE services, which init never reads: /usr/share/services is
	# the descriptor a `service enable` copies into /etc/services.d. The
	# split is systemd's /lib vs /etc, and it is what lets a service ship
	# turned OFF rather than not ship at all.
	# EVERY descriptor is available, the ones shipped ON as well: a
	# `service disable` deletes the /etc copy, and without one here there
	# would be nothing for `service enable` to bring back.
	mkdir -p $(SEED_DIR)/sync/usr/share/services
	@for f in data/usr/share/services/* data/etc/services.d/*; do \
	    if [ "$$(basename $$f)" != "README.md" ]; then \
	        cp $$f $(SEED_DIR)/sync/usr/share/services/; fi; \
	done
	# Every setting's declaration and text, a file per namespace and a
	# [section] per setting (data/usr/share/settings/README.md). Shipped
	# under /usr, so an update replaces them; /etc/settings.d is the
	# machine's own overrides and starts out empty.
	mkdir -p $(SEED_DIR)/sync/usr/share/settings $(SEED_DIR)/sync/etc/settings.d
	cp data/usr/share/settings/*.conf $(SEED_DIR)/sync/usr/share/settings/
	@if [ -n "$$(ls -A data/wm/startup 2>/dev/null)" ]; then \
	    cp data/wm/startup/* $(SEED_DIR)/sync/usr/wm/startup/; fi
	# Where this build's source is (tools/build/gen_version.sh writes it), so a
	# copy of the image handed on still says where to get the source.
	mkdir -p $(SEED_DIR)/sync/usr/share/licenses
	cp build/gen/SOURCE $(SEED_DIR)/sync/usr/share/licenses/SOURCE
	# WHICH BUILD THIS IS: the OS's commit and date (gen_version.sh) and the
	# kernel it shipped with -- /etc/os-release. Not systemd's /usr/lib copy:
	# the disk's /usr/lib is the SDK's sysroot, mirrored exactly. An update
	# always replaces it (remote.py's BUILD_OWNED).
	{ cat build/gen/os-release; \
	  sed -n 's/^#define SAUNAOS_KERNEL_ID "\(.*\)"/SAUNAOS_KERNEL_ID=\1/p' $(KERNEL_ID_H); } \
	    > $(SEED_DIR)/sync/etc/os-release
	# THE NOTICES TRAVEL WITH THE BINARIES: MIT's "all copies", BSD's
	# "documentation and/or other materials provided with the
	# distribution", Apache's copy of the licence, the GPL's copy with the
	# program. SaunaOS's own LICENSE (which carries the notices of code
	# adapted into it, such as ure(4)'s), then each vendored port's licence
	# file as <port>.txt -- every port, by the same file names
	# tools/checks/check_licenses.py requires one of, so a new port needs no
	# line here. NOGPL=1 leaves out a GPL-only port's, as it does the port.
	cp LICENSE $(SEED_DIR)/sync/usr/share/licenses/saunaos.txt
	# GRUB boots every image, a NOGPL=1 one too.
	cp data/licenses/grub.txt $(SEED_DIR)/sync/usr/share/licenses/
	# Data compiled in: the console's font (every kernel.bin), the DOS
	# window's, what SDL's and libnspsl's own licence files do not say, and
	# the licence of the IJG code the JPEG and MPEG codecs are adapted from.
	cp tools/OFL.txt $(SEED_DIR)/sync/usr/share/licenses/jetbrains-mono.txt
	cp tools/CC-BY-SA-4.0.txt $(SEED_DIR)/sync/usr/share/licenses/vgafont.txt
	cp data/licenses/sdl-parts.txt data/licenses/public-suffix-list.txt data/licenses/ijg.txt $(SEED_DIR)/sync/usr/share/licenses/
	$(foreach p,$(filter-out $(if $(filter 1,$(NOGPL)),$(GPL_ONLY_PORTS)),$(PORTS)),\
	    cp $(firstword $(wildcard $(addprefix userland/third_party/$(p)/upstream/,LICENSE LICENSE.txt LICENSE.md COPYING COPYING.txt))) \
	       $(SEED_DIR)/sync/usr/share/licenses/$(p).txt;)
	$(if $(filter 1,$(NOGPL)),rm -f $(foreach p,$(GPL_ONLY_PORTS),$(SEED_DIR)/sync/usr/share/licenses/$(p).txt))
	$(foreach p,$(KERNEL_PORTS),\
	    cp $(firstword $(wildcard $(addprefix kernel/third_party/$(p)/upstream/,LICENSE LICENSE.txt LICENSE.md COPYING COPYING.txt))) \
	       $(SEED_DIR)/sync/usr/share/licenses/$(p).txt;)
	# Duktape (MIT) sits INSIDE NetSurf's tree and NetSurf's COPYING does not
	# carry it; its licence is the comment that opens duktape.h, cut out
	# here so it cannot drift from the code it covers. Goes with NetSurf.
	$(if $(filter 1,$(NOGPL)),rm -f $(SEED_DIR)/sync/usr/share/licenses/duktape.txt,\
	    awk '/^\/\* AUTHORS.rst \*\//{p=0} /^\/\* LICENSE.txt \*\//{p=1} p' \
	        userland/third_party/netsurf/upstream/content/handlers/javascript/duktape/duktape.h \
	        > $(SEED_DIR)/sync/usr/share/licenses/duktape.txt)
	# The layouts are generated from the host's xkeyboard-config, so its
	# notices travel with them: an image that has /usr/share/kbs has
	# /usr/share/licenses/xkeyboard-config.txt (see LICENSE).
	@if command -v xkbcli >/dev/null 2>&1; then \
		python3 tools/gen/gen_kbs.py --all --write || exit 1; \
		mkdir -p $(SEED_DIR)/sync/usr/share/licenses; \
		cp data/licenses/xkeyboard-config.txt $(SEED_DIR)/sync/usr/share/licenses/; \
	else \
		echo "seed: xkbcli not found -- skipping /usr/share/kbs regeneration (apt-get install libxkbcommon-tools to enable; kernel falls back to compiled-in US regardless)"; \
	fi
	# DEBUG INFO STAYS IN build/, for gdb and panic_resolve.py; the staged
	# copies lose it (STRIP=0 keeps it), which was 131 of 186 MiB of the
	# tree. Nothing on SaunaOS reads DWARF; .symtab, which crash reports
	# name functions from, is kept. tools/build/strip_staged.py says what is.
	$(if $(filter 0,$(STRIP)),@echo "  STRIP=0: staged programs keep their debug info",python3 tools/build/strip_staged.py $(SEED_DIR)/sync)
	# Where the source of the GPL programs not in this repository is, decided
	# by what is staged, so after everything that stages one.
	python3 tools/build/release_sources.py $(SEED_DIR)/sync >> $(SEED_DIR)/sync/usr/share/licenses/SOURCE
	# The optional components (docs/design/software-design.md), LAST so each
	# definition carries the size of what is staged; checked, and a
	# problem fails the build (data/components/README.md).
	python3 tools/build/stage_components.py $(SEED_DIR)/sync $(if $(filter 1,$(NOGPL)),--nogpl)
	# What this build ships in /etc, for the first update of a machine
	# installed from it to tell an edited file by.
	python3 tools/build/stage_update_record.py $(SEED_DIR)/sync
	python3 tools/build/seed_disk.py $(DISK_IMG) $(SEED_DIR) --fbs-done
	$(if $(TODISK),python3 tools/build/todisk.py --disk $(DISK_IMG) --dir $(TODISK_DIR),@:)
	# THE KERNEL GOES ON THE DISK TOO. GRUB cannot read TFS3, so
	# /boot is a FAT32 partition in front of it and GRUB's core.img
	# is embedded in a BIOS boot partition in front of THAT -- see
	# tools/build/install_grub.py. Same grub.cfg as the ISO's, same paths
	# inside it, so the two media cannot drift. `--optional` is what
	# lets a disk.img built before this layout existed keep working:
	# it has nowhere to install to, so nothing is installed and every
	# launcher falls back to booting the ISO.
	python3 tools/build/install_grub.py $(DISK_IMG) --kernel $(KERNEL_MEDIA) \
	    --grub-cfg $(BUILD)/grub-disk.cfg --optional
	@touch $(BUILD)/.bootdisk
	# A stamp saying the seed step RAN, which disk.img's own mtime
	# cannot: seeding is content-hash based, so a rebuild producing
	# byte-identical ELFs correctly rewrites nothing and leaves the
	# image untouched. tools/lib/iso_guard.py compares the built ELFs
	# against this rather than against disk.img, so it does not cry
	# wolf on a no-op rebuild -- a guard that false-alarms is a guard
	# people switch off.
	@touch $(BUILD)/.seeded
	@rm -f $(BUILD)/.seeding

# The LIVE ISO is a SEPARATE ARTIFACT, and that is the point.
#
# It was briefly part of `make iso`, which made every ISO 162 MiB and
# every boot pay for GRUB reading a 129 MiB module off an emulated
# CD-ROM before the kernel got a single instruction. Locally that took
# the boot smoke test from ~2s to 7s; on CI's slower runner it blew the
# 12s timeout and turned the build red. Measured, not guessed.
#
# So the live image ships the way a distribution ships one: as its own
# image you build when you want it (`make live-iso` -> saunaos-live.iso),
# leaving the ordinary ISO exactly as fast as it was. The two differ
# only in the module and the menu.
#
# The 129 MiB is TFS3's floor, not a choice -- see $(LIVE_IMG_MB) below
# -- and shrinking it is a roadmap item. Once it is small, this can
# fold back into the default ISO.
#
# The LIVE IMAGE: a small TFS3 filesystem carried inside the ISO and
# handed to the kernel by GRUB as a module, so the OS can boot with no
# disk at all (docs/design/live-cd-design.md). Built from the same seed tree
# disk.img is, by the same writer tool -- one format, one builder, and
# the live path is the disk path with a different device underneath.
#
# Sized for the seed tree plus room to work in -- which is possible at
# all only because TFS3's LAST block group may now be partial, the rule
# ext2/3/4 have always had. It was 129 MiB when a whole 128 MiB group
# was the floor, and that made the live ISO 162 MiB and cost GRUB seven
# seconds reading the module off an emulated CD-ROM before the kernel
# ran a single instruction.
LIVE_IMG    = $(BUILD)/live.img

# DERIVED FROM THE SEED TREE, not a constant -- and the constant it
# replaces had already gone stale. It was 24 MiB; the seed tree reached
# ~33 MiB at some point nobody noticed, because the live image is built
# by an on-demand target and its failure ("image is out of free blocks")
# only reaches whoever types `make live-iso`. A number in a Makefile
# that some other directory has to stay smaller than is the
# pointer-somebody-must-maintain shape this repo keeps deleting.
#
# The tree, plus a quarter for TFS3's metadata and 4 KiB block
# granularity, plus 8 MiB of room to work in and to cover the partition
# table's own overhead (the 1 MiB alignment gap at the front and GPT's
# backup structures at the back). Deferred (`=`), so it is measured
# when the recipe runs -- which is after `seed` has populated the tree.
#
# A SHELL EXPRESSION, run by the recipe line that uses it: the tree it
# measures may be $(LIVE_SEED), which the recipe itself builds, and make
# expands a whole recipe before running its first line.
LIVE_IMG_MB = $$(( $$(du -sm --apparent-size $(LIVE_SEED)/sync | cut -f1) * 5 / 4 + 8 ))

# /tests IS LEFT OUT OF A RELEASE LIVE IMAGE: 85 MiB of the tree, every
# byte gunzipped by GRUB before the kernel runs (157 s -> 101 s to the
# desktop in a browser-hosted VM, measured). The test programs are driven
# through the debug console, so an image without one (DEBUGCON=0, how
# release media are built) cannot run them anyway -- LIVE_TESTS follows
# it unless named. /tests/web stays: the Web Browser's start page links
# its demo pages there. A hard-linked copy, so leaving files out of it
# touches nothing in $(SEED_DIR).
LIVE_TESTS ?= $(DEBUGCON)
LIVE_SEED   = $(if $(filter 0,$(LIVE_TESTS)),$(BUILD)/live-seed,$(SEED_DIR))

# PARTITIONED, like every other volume this OS mounts. The kernel takes
# a root from a partition and refuses a whole-disk volume (kernel/fs/
# vfs.c, docs/design/rootfs-design.md), and a RAM image is not an exception to
# that -- it is mounted through the same block layer and the same probe.
# An exemption would live in the one function whose whole job is to have
# one rule.
#
# One DATA partition and no boot partition: the ISO's GRUB loads the
# kernel here, so there is nothing for a BIOS boot or ESP partition to
# hold. `--print-volume` is how the trim afterwards finds the volume
# rather than assuming an offset.
$(LIVE_IMG): $(USERLAND_ELVES) seed
	@mkdir -p $(BUILD)
	rm -f $(LIVE_IMG)
	$(if $(filter 0,$(LIVE_TESTS)),rm -rf $(BUILD)/live-seed && cp -al $(SEED_DIR) $(BUILD)/live-seed && \
	    find $(BUILD)/live-seed/sync/tests -mindepth 1 -maxdepth 1 ! -name web -exec rm -rf {} +)
	truncate -s $$(( $(LIVE_IMG_MB) * 1024 * 1024 )) $(LIVE_IMG)
	python3 tools/build/seed_disk.py $(LIVE_IMG) $(LIVE_SEED) --layout rest
	V=`python3 tools/lib/mkpart_test.py $(LIVE_IMG) --print-volume`; \
	python3 tools/build/tfs3_writer.py trim $(LIVE_IMG) \
	    --at-lba $${V%% *} --sectors $${V##* }

iso: version $(KERNEL) $(USERLAND_ELVES) seed $(BUILD)/conf.mk $(KERNEL_MEDIA)
	mkdir -p iso/boot/grub
	rm -f iso/boot/live.img iso/boot/kernel.bin
	# At the ISO's ROOT, as on the disk's boot volume, so grub.cfg's one
	# `multiboot2 /kernel.bin` finds it on both media.
	cp $(KERNEL_MEDIA) iso/kernel.bin
	sed -e 's/@GRUB_TIMEOUT@/$(GRUB_TIMEOUT)/' -e 's|@KCMDLINE@|$(GRUB_KCMDLINE)|' boot/grub.cfg > iso/boot/grub/grub.cfg
	@if [ -z "$(GRUB_MKRESCUE)" ]; then \
		echo "make: grub-mkrescue not found (looked for grub-mkrescue and grub2-mkrescue)."; \
		echo "      Install GRUB's rescue tools + xorriso + mtools -- see README.md's"; \
		echo "      dependency table for your distribution's package names."; \
		exit 1; \
	fi
	$(GRUB_MKRESCUE) $(GRUB_RESCUE_BARE) -o $(ISO) iso

# The live ISO: same kernel, plus the filesystem image as a module and a
# menu that can force it. Built into its own staging tree so it cannot
# leave a stale module behind in the ordinary one.
LIVE_ISO = saunaos-live.iso

# A COMPACT, SELF-BOOTING IMAGE, for writing to a USB stick.
#
# WHY NOT JUST dd disk.img. That image is 9 GB because it is a
# development scratch disk and sparseness makes the size free -- but a
# stick is written byte for byte, so dd'ing it means 9 GB over USB for
# ~50 MB of content. This is the same thing at a size that writes in
# seconds. USB_SIZE overrides it; the root filesystem takes whatever is
# left after the 1 MiB BIOS boot partition and the 64 MiB ESP.
#
# BIOS AND UEFI, like disk.img: tools/build/install_grub.py puts GRUB's core
# image in front of the ESP and its EFI build at EFI/BOOT/BOOTX64.EFI
# inside it, so the stick boots with CSM on or off.
USB_IMG  = saunaos-usb.img
USB_SIZE = 512M

usb-image: version $(KERNEL) $(USERLAND_ELVES) seed $(BUILD)/conf.mk $(KERNEL_MEDIA)
	rm -f $(USB_IMG)
	truncate -s $(USB_SIZE) $(USB_IMG)
	python3 tools/build/seed_disk.py $(USB_IMG) $(SEED_DIR) --fbs-done
	sed -e 's/@GRUB_TIMEOUT@/$(GRUB_TIMEOUT)/' -e 's|@KCMDLINE@|$(GRUB_KCMDLINE)|' \
	    boot/grub.cfg > $(BUILD)/grub-usb.cfg
	python3 tools/build/install_grub.py $(USB_IMG) --kernel $(KERNEL_MEDIA) \
	    --grub-cfg $(BUILD)/grub-usb.cfg
	@echo ""
	@echo "  $(USB_IMG) is ready and boots itself (BIOS/CSM and UEFI)."
	@echo "  Find the stick with 'lsblk' and CHECK THE SIZE, then:"
	@echo "      sudo dd if=$(USB_IMG) of=/dev/sdX bs=4M status=progress conv=fsync"
	@echo "  /dev/sdX is the WHOLE DEVICE, not a partition (no digit)."
	@echo ""

live-iso: version $(KERNEL) $(USERLAND_ELVES) seed $(LIVE_IMG) $(BUILD)/.compress-flag $(BUILD)/conf.mk $(KERNEL_MEDIA)
	rm -rf iso-live
	mkdir -p iso-live/boot/grub
	cp $(KERNEL_MEDIA) iso-live/boot/kernel.bin
	# GZIPPED BY DEFAULT, AND GRUB IS WHAT UNPACKS IT. The image is
	# ~86 MiB of mostly-empty filesystem and compresses to about a
	# quarter, which halves the ISO (122 MB -> 59 MB, measured). GRUB's
	# gzio decompresses any file whose CONTENT begins with the gzip
	# magic, so the kernel is handed the full image and needs no
	# decompressor of its own -- and the peak memory is one copy rather
	# than two. The module keeps the .gz name for the reader's benefit
	# only; GRUB decides by content, not by extension.
	#
	# COMPRESS=0 ships it plain, for a loader that does not do this.
	@if [ "$(COMPRESS)" != "0" ]; then \
	    gzip -9 -c $(LIVE_IMG) > iso-live/boot/live.img.gz; \
	    echo "  live.img.gz `stat -c%s iso-live/boot/live.img.gz` bytes (gzip -9)"; \
	else \
	    cp $(LIVE_IMG) iso-live/boot/live.img.gz; \
	    echo "  COMPRESS=0: live image shipped uncompressed, `stat -c%s iso-live/boot/live.img.gz` bytes"; \
	fi
	sed -e 's/@GRUB_TIMEOUT@/$(GRUB_TIMEOUT)/' -e 's|@KCMDLINE@|$(GRUB_KCMDLINE)|' boot/grub-live.cfg > iso-live/boot/grub/grub.cfg
	@if [ -z "$(GRUB_MKRESCUE)" ]; then \
		echo "make: grub-mkrescue not found -- see README.md's dependency table."; \
		exit 1; \
	fi
	$(GRUB_MKRESCUE) $(GRUB_RESCUE_BARE) -o $(LIVE_ISO) iso-live
	@echo "live-iso: $(LIVE_ISO) -- boots with no disk; see docs/design/live-cd-design.md"

# -vga std: explicit (matches QEMU's own default, but pinned here so the
#   higher 1280x720 mode boot.asm requests isn't at the mercy of a
#   per-host/per-distro QEMU default changing underneath us).
# -display sdl,grab-mod=rctrl: shows the framebuffer at its native
#   resolution, one real pixel per emulated pixel. (This comment said
#   `gtk,zoom-to-fit=off` long after the recipe had moved to sdl; the
#   reasoning was the same either way -- scaling would blur the
#   deliberately sharp, nearest-neighbour font -- but sdl cannot scale
#   at all, which is what the WINDOW axis below exists for.)
#   grab-mod=rctrl sets the key that captures/releases the mouse once
#   it's grabbed (right Ctrl) -- only meaningful now that -device
#   usb-mouse (below) makes the pointer relative and therefore actually
#   need grabbing.
# -usb -device usb-mouse: without this, recent QEMU defaults to an
#   absolute USB tablet pointer for the GTK display, which never needs
#   grabbing but also means host and guest cursor positions are just
#   two independent mappings onto the same window -- easy for the
#   cursor to wander outside the window edges and lose sync. A plain
#   relative mouse also matches what kernel/drivers/mouse.c actually
#   implements: it's a PS/2-protocol relative-mouse driver only, with
#   no concept of an absolute/tablet pointer, so this is the more
#   correct device for this guest regardless of the ergonomics.
# -drive ...,if=ide: attaches disk.img as the primary IDE bus's master
# drive -- exactly what kernel/drivers/ata.c's fixed 0x1F0 ports talk to
# (see ata.h for why legacy PIO IDE, not AHCI/virtio). This ends up on a
# DIFFERENT bus than -cdrom's ATAPI drive (QEMU's default piix3-ide
# puts -cdrom on the secondary bus), so ata.c's IDENTIFY never sees the
# boot CD and mistakes it for a plain disk.
# --- ONE QEMU RUN RECIPE, AND ONE TARGET ----------------------------
#
# There is exactly one way to boot this OS interactively -- `make run`
# -- and everything that used to be its own target is a VARIABLE on it.
#
# It was twelve near-identical qemu-system-x86_64 lines, which grew by
# MULTIPLICATION rather than addition: adding `run-virtio` immediately
# forced `run-virtio-kvm`, and `run-virtio-audio` and `run-vmware-kvm`
# did not exist only because nobody had asked. Collapsing the recipe
# fixed the duplication and left the NAMES behind as thin aliases --
# which turned out to be the same problem one level up, because a name
# per combination multiplies just as fast as a recipe per combination.
# So the aliases are gone too, and the axes are all there is:
#
#   make run                        the default: TCG, IDE disk, a window
#   make run KVM=1                  KVM instead of TCG emulation
#   make run VIRTIO=1               virtio for disk, GPU and input at once
#   make run DISK=virtio            just the disk, no IDE controller at all
#   make run VGA=virtio             just the GPU -- the virtio-gpu driver
#   make run VGA=vmware             the adapter with a hardware cursor
#   make run INPUT=virtio           just input: virtio keyboard/mouse/tablet
#   make run AUDIO=0                no sound card (the AC'97 is on by default, on a probed backend)
#   make run WINDOW=full            full-screen, so a monitor-sized guest fits
#   make run WINDOW=fit             a resizable window the guest is scaled into
#   make run NOGRAPHIC=1            serial only, no window (over SSH)
#   make run MENU=1                 show GRUB's menu instead of booting
#   make run MEM=512                a smaller machine
#   make run LIVE=1                 the live ISO, with NO disk attached
#   make run UEFI=1                 OVMF instead of SeaBIOS: the EFI loader
#   make run KVM=1 VIRTIO=1         ...and any mix; a per-class value like
#                                   VGA=std overrides what VIRTIO=1 chose
#
# `make debug` is the one remaining relative, and it is not a
# combination of the above: it freezes the CPU for a debugger.
#
# This is the same shape CLAUDE.md legislates for C -- "a dispatch chain
# over ~20 branches should be a table", which tools/checks/check_dispatch.py
# enforces on .c files and cannot see in a Makefile.
#
# EVERY DEFINITION HERE IS DEFERRED (`=`, never `:=`) AND USES $(if ...)
# RATHER THAN ifeq. That is load-bearing: `ifeq` is evaluated once when
# the Makefile is read, so a target-specific `run-kvm: KVM=1` would be
# invisible to it. $(if) expands when the recipe runs, which is when
# the target-specific value exists.
COMMA := ,

MEM ?= 2048

# vCPUs. QEMU's default is one; the kernel starts the others and, under
# the default smp=run, runs processes on them (docs/design/smp-design.md), so
# CPUS=4 is a four-core machine.
CPUS ?= 1

# FREE PAGE REPORTING, on by default: the guest hands memory it has
# freed back to the host, so the VM costs what SaunaOS is using rather
# than the most it ever touched (kernel/include/kernel/page_report.h).
# Real hardware has no such device and loses nothing.
BALLOON ?= 1
QEMU_BALLOON = $(if $(filter 1,$(BALLOON)),-device virtio-balloon-pci$(COMMA)free-page-reporting=on)

# WHICH ISO, and what has to be built first. LIVE is an ordinary axis
# like the rest, but it is the one that changes the PREREQUISITE as well
# as the command line -- which works because a command-line variable is
# set before the Makefile is parsed, so $(if) expands correctly even in
# a prerequisite list.
QEMU_ISO     = $(if $(LIVE),$(LIVE_ISO),$(ISO))
RUN_PREREQ   = $(if $(LIVE),live-iso,iso $(DISK_IMG))
QEMU_ACCEL   = $(if $(KVM),-enable-kvm -cpu host,)

# WHAT THE FRAMEBUFFER APPEARS IN, and whether it may be SCALED.
#
# `-display sdl` cannot scale or place its window -- its only suboptions
# are gl/grab-mod/show-cursor/window-close -- so the window is exactly
# the guest's framebuffer plus decorations. Ask for a mode the size of
# the monitor (`make iso KCMDLINE="video=1920x1080"`) and it cannot fit
# on that monitor, which is what this axis is for:
#
#   sdl    the default, unchanged: one real pixel per emulated pixel
#   full   the same backend, started full-screen. No decorations, so a
#          guest mode the size of the monitor is pixel-exact AND fits
#   fit    gtk with zoom-to-fit: freely resizable, and the guest is
#          SCALED into whatever size the window is. The only one of the
#          three that helps when the guest mode is BIGGER than the
#          monitor, and the only one that blurs the font -- which is why
#          it is not the default
#
# NOGRAPHIC=1 still wins over all three: no window at all.
#
# An unknown value is REFUSED rather than falling back to the default.
# `fit` and `full` are this Makefile's names rather than QEMU's, so a
# typo cannot be caught downstream the way `VGA=vitrio` is -- it would
# silently give a plain sdl window and look like the flag doing nothing.
WINDOW ?= sdl
# $(strip) because the continuations below put whitespace inside the
# expansion, which a shell tolerates and `make -n run` should not print.
#
# `fit` carries no grab-mod: that is an sdl suboption, and gtk has no
# equivalent (its own list is clipboard/full-screen/gl/grab-on-hover/
# show-tabs/show-cursor/window-close/show-menubar/zoom-to-fit), so
# releasing the pointer there is GTK's own Ctrl+Alt rather than rctrl.
QEMU_DISPLAY = $(strip $(if $(NOGRAPHIC),none,\
                 $(if $(filter fit,$(WINDOW)),gtk$(COMMA)zoom-to-fit=on,\
                   $(if $(filter sdl full,$(WINDOW)),sdl$(COMMA)grab-mod=rctrl,\
                     $(error WINDOW=$(WINDOW) is not one of: sdl, full, fit)))))
# Separate from QEMU_DISPLAY because -full-screen is a GLOBAL flag, not
# a suboption of the backend -- it works with either one.
QEMU_FULLSCREEN = $(if $(NOGRAPHIC),,$(if $(filter full,$(WINDOW)),-full-screen,))

# --- the three DEVICE-CLASS axes, and the one switch over all of them --
#
# Each class picks an implementation by NAME rather than by a boolean,
# because a boolean cannot express a third one and this machine is going
# to grow them: NVMe is a roadmap item, and `NVME=1` sitting beside a
# `VIRTIO=1` would immediately raise "what does setting both mean?".
# A named value has no such question, and `DISK=ide` is the explicit
# spelling of today's default rather than a thing you can only get by
# leaving something unset.
#
# **VIRTIO=1 SETS THE DEFAULT FOR ALL THREE**, so it is the "give me the
# modern machine" switch and not a disk flag. It USED to mean the disk
# alone, which read as a general statement and was not one -- a
# `make run KVM=1 VIRTIO=1` still booted `-vga std`, so the virtio GPU
# driver was never exercised by the invocation everyone reached for.
# Per-class values still win over it, so `VIRTIO=1 VGA=std` is a legal
# and meaningful thing to ask for.
DISK_KIND  = $(if $(DISK),$(DISK),$(if $(VIRTIO),virtio,ide))
QEMU_VGA   = $(if $(VGA),$(VGA),$(if $(VIRTIO),virtio,std))
# std's 16 MiB holds three buffers -- what a frame needs to be flipped to
# rather than copied in view (bochs.c) -- only up to 1440x900.
QEMU_VGAMEM = $(if $(filter std,$(QEMU_VGA)),-global VGA.vgamem_mb=64)
INPUT_KIND = $(if $(INPUT),$(INPUT),$(if $(VIRTIO),virtio,ps2))

# The disk. `DISK=virtio` also removes the IDE controller entirely, and
# that is the point of the mode rather than a side effect -- ata_init()
# then finds nothing, so the filesystem mounts only if the whole virtio
# path works.
QEMU_DISK_IDE    = -drive file=$(DISK_IMG),format=raw,if=ide,discard=unmap
QEMU_DISK_VIRTIO = -drive file=$(DISK_IMG),format=raw,if=none,id=vblk,discard=unmap \
                   -device virtio-blk-pci,drive=vblk,disable-legacy=on
# DISK=ahci is a SATA drive behind an ICH9 host bus adapter -- what a
# machine built this decade presents, and what kernel/drivers/ahci.c
# drives. The legacy IDE controller is still on the bus (this is an
# i440fx machine) and has nothing attached to it, which is what makes
# `noahci` on the boot line a real fallback test rather than a
# no-disk boot.
QEMU_DISK_AHCI   = -device ich9-ahci,id=ahci \
                   -drive file=$(DISK_IMG),format=raw,if=none,id=sata0,discard=unmap \
                   -device ide-hd,drive=sata0,bus=ahci.0
# DISK=nvme is an NVMe SSD -- kernel/drivers/nvme.c -- with the image as
# namespace 1, which SeaBIOS boots like any disk.
QEMU_DISK_NVME   = -drive file=$(DISK_IMG),format=raw,if=none,id=nvm0,discard=unmap \
                   -device nvme,serial=saunaos-nvme0,drive=nvm0
# LIVE attaches NO -drive at all, and that is the whole point of it
# rather than an optimisation: pointing the live ISO at disk.img would
# let the ordinary disk path run and prove nothing about the live one.
QEMU_DISK = $(if $(NODISK)$(LIVE),,\
              $(if $(filter virtio,$(DISK_KIND)),$(QEMU_DISK_VIRTIO),\
                $(if $(filter ahci,$(DISK_KIND)),$(QEMU_DISK_AHCI),\
                  $(if $(filter nvme,$(DISK_KIND)),$(QEMU_DISK_NVME),$(QEMU_DISK_IDE)))))

# Input. PS/2 by default (the 8042 the console has always used);
# `INPUT=virtio` attaches the three virtio-input devices BESIDE it, so
# the input core has two sources registered and the shared-IRQ path is
# exercised -- see kernel/drivers/virtio/virtio_input.c and
# tools/tests/sweep/virtio_input_test.py, which is the only thing that attaches them
# in the suite.
QEMU_INPUT = $(if $(filter virtio,$(INPUT_KIND)),\
               -device virtio-keyboard-pci -device virtio-mouse-pci \
               -device virtio-tablet-pci,)

# USB. A BUS axis rather than a value of INPUT=, because USB is not an
# input class -- mass storage is the next thing to arrive on it, and an
# `INPUT=usb` would have to be renamed the day it does. Named rather
# than a boolean for the reason the other axes are: `USB=xhci+mouse` is
# a third value, and it has to be separate because attaching a usb-mouse
# changes where QMP pointer events go the moment the guest driver polls
# that endpoint.
#
# ATTACHING THIS TAKES THE KEYBOARD AWAY FROM PS/2. QEMU activates a
# keyboard handler when usb-kbd appears and routes keystrokes to it, so
# a guest whose USB driver is not working receives NOTHING -- measured,
# not assumed (see tools/tests/sweep/usb_test.py, whose control this property is).
# That is exactly why it is off by default: adding it to an existing
# test would silently kill that test's keyboard input.
#
# Devices carry ids so a test can aim `input-send-event` at one by name.
USB_KIND = $(if $(USB),$(USB),none)
# Every comma inside a device string has to be $(COMMA): make splits
# $(if)'s arguments on commas, so a literal one silently truncates the
# device list -- which is how `usb-kbd` disappeared entirely the first
# time this was written, leaving a controller with nothing plugged in.
QEMU_USB = $(if $(filter xhci xhci+mouse xhci+hub xhci+two,$(USB_KIND)),\
             -device qemu-xhci$(COMMA)id=xhci,)\
           $(if $(filter xhci xhci+mouse,$(USB_KIND)),\
             -device usb-kbd$(COMMA)id=usbkbd$(COMMA)bus=xhci.0,)\
           $(if $(filter xhci+mouse,$(USB_KIND)),\
             -device usb-mouse$(COMMA)id=usbmouse$(COMMA)bus=xhci.0,)\
           $(if $(filter xhci+hub,$(USB_KIND)),\
             -device usb-hub$(COMMA)id=usbhub$(COMMA)port=1$(COMMA)bus=xhci.0 \
             -device usb-kbd$(COMMA)id=usbkbd$(COMMA)bus=xhci.0$(COMMA)port=1.1 \
             -device usb-mouse$(COMMA)id=usbmouse$(COMMA)bus=xhci.0$(COMMA)port=1.2,)\
           $(if $(filter xhci+two,$(USB_KIND)),\
             -device usb-mouse$(COMMA)id=usbmouse$(COMMA)bus=xhci.0 \
             -device qemu-xhci$(COMMA)id=xhci2 \
             -device usb-hub$(COMMA)id=usbhub2$(COMMA)port=1$(COMMA)bus=xhci2.0 \
             -device usb-kbd$(COMMA)id=usbkbd$(COMMA)bus=xhci2.0$(COMMA)port=1.1,)

# Networking. A NIC and a user-mode (SLIRP) network behind it.
#
# `NET=e1000` IS WHAT QEMU ALREADY DID IMPLICITLY -- the default pc
# machine attaches an 8086:100E with user networking when no -net/-netdev
# option is given, which is why the e1000 driver needs no flag and why
# every guest in the suite has had an unclaimed NIC on the bus for as
# long as this project has existed. Naming it changes nothing about the
# machine and makes the other three values expressible.
#
# `NET=both` is the multi-NIC configuration, and it is the shape no other
# test here boots -- the same reason tools/tests/sweep/multidisk_test.py exists. Both
# cards are leased an address by /bin/netd at boot, each from its own
# SLIRP network.
#
# `NET=quiet` IS A SEGMENT WITH NOBODY ON IT -- a socket netdev listening
# for a peer that never connects. It is the one network SLIRP cannot be,
# because SLIRP always answers DHCP, and it is therefore the only way to
# SEE the link-local fallback (RFC 3927) that /bin/netd reaches for when
# nothing offers a lease. `NET=none` is a different thing: no card at all.
#
# On a SLIRP network the guest is leased 10.0.2.15, the gateway and DNS
# are 10.0.2.2 and 10.0.2.3; SLIRP answers ICMP to the gateway itself,
# which is what `ping 10.0.2.2` proves. Commas are $(COMMA) for the
# reason QEMU_USB documents above.
NET_KIND = $(if $(NET),$(NET),e1000)
QEMU_NET = $(if $(filter none,$(NET_KIND)),-nic none,\
             $(if $(filter quiet,$(NET_KIND)),\
               -netdev socket$(COMMA)id=n0$(COMMA)listen=127.0.0.1:14899 -device e1000$(COMMA)netdev=n0,\
             $(if $(filter e1000 both,$(NET_KIND)),\
               -netdev user$(COMMA)id=n0 -device e1000$(COMMA)netdev=n0,)\
             $(if $(filter virtio both,$(NET_KIND)),\
               -netdev user$(COMMA)id=n1 -device virtio-net-pci$(COMMA)netdev=n1$(COMMA)disable-legacy=on,)))

# QEMU has had no default audio backend since 5.x, and -machine
# pcspk-audiodev is what routes the emulated i8254 speaker to it.
# Without both, `beep` runs correctly and is simply silent.
#
# THE BACKEND IS PROBED, because naming one QEMU cannot open is not
# silence but a QEMU that refuses to start: `pa` with no PulseAudio
# server behind it exits 1 (measured, QEMU 11.1). So a backend is taken
# only when QEMU lists it (`-audiodev help`, which loads modules) AND its
# server is there -- the pulse or pipewire socket, a /dev/snd card --
# PulseAudio first, as what this was confirmed with. None found: the run
# is silent and says so. AUDIODEV= names one and skips the probe.
# A PROBED `pa` IS GIVEN THE SOCKET IT WAS FOUND BY: left to find the
# server itself, libpulse inside QEMU failed where `pactl` reached it
# ("could not stat pidfile", exit 1, QEMU 11.1), and with `server=` it
# plays.
AUDIODEV ?=
AUDIO_RUNDIR = $(or $(XDG_RUNTIME_DIR),/run/user/$(shell id -u))
AUDIO_DRIVERS = $(shell qemu-system-x86_64 -audiodev help 2>/dev/null)
AUDIODEV_FOUND = $(firstword \
  $(if $(and $(filter pa,$(AUDIO_DRIVERS)),$(or $(PULSE_SERVER),$(wildcard $(AUDIO_RUNDIR)/pulse/native))),pa) \
  $(if $(and $(filter pipewire,$(AUDIO_DRIVERS)),$(wildcard $(AUDIO_RUNDIR)/pipewire-0)),pipewire) \
  $(if $(and $(filter alsa,$(AUDIO_DRIVERS)),$(wildcard /dev/snd/controlC*)),alsa) \
  $(if $(filter coreaudio,$(AUDIO_DRIVERS)),coreaudio))
AUDIO_BACKEND = $(or $(AUDIODEV),$(AUDIODEV_FOUND))
AUDIO_BACKEND_OPTS = $(if $(and $(if $(AUDIODEV),,probed),$(filter pa,$(AUDIO_BACKEND)),$(if $(PULSE_SERVER),,local)),$(COMMA)server=$(AUDIO_RUNDIR)/pulse/native)

# THE GUEST HEARS NO MICROPHONE unless asked: `in.voices=0` on the audiodev
# stops QEMU opening a capture stream, and with PulseAudio/PipeWire an open
# one connects the guest to the host's default input -- the real
# microphone, live, with the host's recording indicator lit. `make run
# AUDIO=1 MIC=1` gives the guest the input back, for recording tests; the
# loopback tools (audio_loopback_test.py) use the real G6 passed through,
# not this.
MIC ?=
# A NAME rather than a boolean, for the reason DISK/VGA/INPUT are:
# `AUDIO=usb` and `AUDIO=hda` are the others. `AUDIO=1` still means the AC'97, so
# every existing invocation is unchanged.
#
# ON BY DEFAULT (the AC'97): a first `make run` should have sound. `AUDIO=0`
# turns it off; no backend found turns it off too (above).
AUDIO ?= 1
AUDIO_OFF = $(filter 0 no off none,$(AUDIO))
AUDIO_KIND = $(if $(or $(AUDIO_OFF),$(if $(AUDIO_BACKEND),,silent)),none,$(if $(filter usb both hda,$(AUDIO)),$(AUDIO),$(if $(AUDIO),ac97,none)))
# USB audio needs a controller. Derived rather than made the caller's
# problem -- and skipped when USB= already attached one, since a second
# `-device qemu-xhci,id=xhci` is a duplicate-id error, not a second bus.
# $(strip): the value carries the WHITESPACE that lines this up, and an
# expansion that is only spaces is still non-empty to $(if) -- make
# strips a condition's literal whitespace, never its expansion's.
# Without it the controller is attached twice and QEMU refuses the
# duplicate id.
AUDIO_XHCI = $(strip $(if $(filter usb both,$(AUDIO_KIND)),$(if $(filter xhci xhci+mouse xhci+hub xhci+two,$(USB_KIND)),,yes),))
QEMU_AUDIO = $(if $(filter-out none,$(AUDIO_KIND)),               -audiodev $(AUDIO_BACKEND)$(AUDIO_BACKEND_OPTS)$(COMMA)id=snd0$(if $(MIC),,$(COMMA)in.voices=0) -machine pcspk-audiodev=snd0                $(if $(AUDIO_XHCI),-device qemu-xhci$(COMMA)id=xhci,)               $(if $(filter ac97 both,$(AUDIO_KIND)),                 -device AC97$(COMMA)audiodev=snd0,)               $(if $(filter usb both,$(AUDIO_KIND)),                 -device usb-audio$(COMMA)id=usbaud$(COMMA)bus=xhci.0$(COMMA)audiodev=snd0,)               $(if $(filter hda,$(AUDIO_KIND)),                 -device ich9-intel-hda$(COMMA)id=hda -device hda-output$(COMMA)bus=hda.0$(COMMA)audiodev=snd0,),)

QEMU_EXTRA =

# WHICH MEDIUM BOOTS, and why this is derived rather than fixed.
#
# The disk is the boot medium now: disk.img carries GRUB and the kernel
# (tools/build/install_grub.py), so `-boot order=c` boots the machine the way
# a real one boots. The ISO is still a boot medium -- it is what the
# live image IS, and what a release ships -- so this is a choice rather
# than a replacement.
#
# It is DERIVED because an image built before the boot partition existed
# has no GRUB on it and must still work: is_bootable() asks the image,
# and `BOOT=disk`/`BOOT=cd` overrides the answer. Getting this wrong in
# the CD direction costs a slower boot; getting it wrong in the DISK
# direction hangs with no output at all, because SeaBIOS checks only for
# 0x55AA at LBA 0 and a protective MBR has one -- it then jumps into 446
# bytes of table as if they were boot code. That is why "it has a
# partition table" is exactly the wrong test, and why the predicate
# looks for GRUB's own stamp instead.
BOOT ?= auto
DISK_BOOTABLE = $(shell python3 tools/build/install_grub.py $(DISK_IMG) $(if $(UEFI),--check-efi,--check) >/dev/null 2>&1 && echo 1)
BOOT_MEDIUM = $(if $(NODISK)$(LIVE),cd,\
                $(if $(filter disk,$(BOOT)),disk,\
                  $(if $(filter cd,$(BOOT)),cd,\
                    $(if $(DISK_BOOTABLE),disk,cd))))
QEMU_BOOT = $(if $(filter disk,$(BOOT_MEDIUM)),-boot order=c,-boot order=d -cdrom $(QEMU_ISO))

# After -serial stdio, so it is COM2 (see KDEBUG above).
QEMU_KDEBUG_ARGS = -chardev socket,id=kdb,host=127.0.0.1,port=$(KDEBUG_PORT),server=on,wait=off \
                   -serial chardev:kdb
# After QEMU_NET, so it enumerates last: `kdebug=net` takes the LAST e1000.
QEMU_KDEBUG_NET_ARGS = -netdev user,id=kdbn,hostfwd=udp:127.0.0.1:$(KDEBUG_NET_PORT)-:50000 \
                       -device e1000,netdev=kdbn
QEMU_KDEBUG = $(if $(filter 1,$(KDEBUG)),$(QEMU_KDEBUG_ARGS))$(if $(filter net,$(KDEBUG)),$(QEMU_KDEBUG_NET_ARGS))

# UEFI=1 -- OVMF instead of SeaBIOS: the disk's EFI/BOOT/BOOTX64.EFI (or
# the ISO's EFI image), the path a machine with CSM off takes. The variable
# store is this checkout's own copy (tools/build/ovmf.py), so a boot entry the
# firmware writes outlives the run. No OVMF on the host is an error, not a
# quiet BIOS boot. q35, OVMF's own default chipset, where `if=ide` is an
# AHCI port: PIIX IDE DMA never completes under OVMF (docs/roadmap/bugs.md).
OVMF_VARS = $(BUILD)/ovmf_vars.fd
QEMU_UEFI = $(if $(UEFI),-machine q35 $(or $(shell python3 tools/build/ovmf.py --qemu-args $(OVMF_VARS)),$(error UEFI=1: no OVMF on this host -- `python3 tools/build/ovmf.py` says where it looked)))

QEMU_RUN = qemu-system-x86_64 $(QEMU_UEFI) $(QEMU_BOOT) $(QEMU_ACCEL) $(QEMU_DISK) \
	  $(QEMU_INPUT) $(QEMU_USB) \
	  -serial stdio -vga $(QEMU_VGA) $(QEMU_VGAMEM) -display $(QEMU_DISPLAY) $(QEMU_FULLSCREEN) -m $(MEM) -smp $(CPUS) \
	  $(QEMU_AUDIO) $(QEMU_NET) $(QEMU_BALLOON) $(QEMU_KDEBUG) $(QEMU_EXTRA)

run: $(RUN_PREREQ)
	$(if $(and $(TODISK),$(LIVE)),$(error TODISK is for the disk image; LIVE=1 boots the live ISO, which is published and must not carry those files),@:)
	$(if $(and $(AUDIO),$(if $(AUDIO_OFF),,on),$(if $(AUDIO_BACKEND),,none)),@echo "make run: no host audio backend answers (pa, pipewire, alsa) -- running without sound; AUDIODEV=NAME names one",@:)
	$(QEMU_RUN)

# WHAT EACH AXIS IS FOR, since the targets that used to carry this are
# gone and the knowledge is not obvious from a variable name.
#
# UEFI=1 -- WHICH FIRMWARE. OVMF rather than SeaBIOS, so GRUB's EFI build
#   loads the kernel and the framebuffer is GOP's, at the size grubenv's
#   toy_mode names (`bootcfg resolution`). Pair it with VGA=qxl to see what
#   a card with no driver here gets -- an RTX on a UEFI boot.
#
# VGA -- WHICH ADAPTER, and therefore WHAT SCREEN SIZE IS REACHABLE.
#   All three have a modesetting driver now, so `video=<W>x<H>` baked in
#   with KCMDLINE (docs/reference/boot-flags.md) is honoured whichever you pick:
#   `std` through kernel/drivers/display/bochs.c (the Bochs DISPI
#   register window, which QEMU's stdvga implements), `vmware` through
#   vmsvga.c, `virtio` through the virtio-gpu driver. Before bochs
#   existed `std` had none, so the flag was inert on the default -- and
#   the default is what every headless test boots.
#
#   A window can fill any screen the display layer drives: uapp bounds a
#   client's buffer by the screen, and WIN_CLIENT_MAX_W/H
#   (kernel/include/abi/win_proto.h) is only the ceiling, equal to the
#   display's.
#
# VGA=vmware -- the VMware SVGA II adapter, which has a HARDWARE MOUSE
#   CURSOR: kernel/drivers/vmsvga.c detects it, takes the display over
#   from GRUB's VBE mode and hands the cursor to the adapter, so the WM
#   stops drawing one. The default `std` has no cursor hardware at all
#   (plain VGA's only cursor is the text-mode underline). NOT the
#   default for two reasons: it is emulator-only (a real machine needs a
#   real GPU driver), and a hardware cursor is composited by the display
#   frontend rather than living in the framebuffer -- so QEMU's
#   `screendump` does NOT capture it, and every screenshot-based test
#   would stop seeing the pointer. Leave it off for anything you intend
#   to screenshot.
#
# VIRTIO=1 -- virtio for EVERY device class at once: DISK, VGA and INPUT.
#   A per-class value still wins over it, so `VIRTIO=1 VGA=std` is a
#   legal and meaningful thing to ask for.
#
#   **IT USED TO MEAN THE DISK ALONE**, and that was the whole problem:
#   the name reads as a general statement and was not one, so the
#   `make run KVM=1 VIRTIO=1` everybody reached for still booted
#   `-vga std` and never once exercised the virtio-gpu driver. A flag
#   whose name is broader than its effect is a flag people will misread,
#   and they did.
#
#   Each class picks its implementation BY NAME rather than by a boolean
#   (DISK=ide|virtio, VGA=std|virtio|vmware, INPUT=ps2|virtio), because a
#   boolean cannot express a third one and this machine is going to grow
#   them -- NVMe is a roadmap item, and an `NVME=1` sitting beside a
#   `VIRTIO=1` would immediately raise "what does setting both mean?".
#
# DISK=virtio -- the disk on virtio-blk and NO IDE controller at all,
#   which is the point rather than a detail: ata_init() then finds nothing, so
#   the filesystem mounts only if the whole virtio path works (PCI
#   capability walk, 64-bit BAR, feature negotiation, the virtqueue, the
#   block adapter). `dmesg` should say "block: virtio-blk active" and
#   `df` should report a persistent TFS3. Not the default because ATA
#   needs to stay the exercised path for an interactive run.
#   disable-legacy=on asks for a MODERN device (1af4:1042); drop it, or
#   use `-drive file=...,if=virtio`, for a TRANSITIONAL one (1af4:1001)
#   -- the driver handles both, and transitional is QEMU's default, so
#   it is worth exercising too.
#
# KVM=1 -- hardware virtualization instead of TCG software emulation;
#   guest instructions run natively. Needs /dev/kvm readable (usually
#   membership of the `kvm` group), which is why plain `make run` stays
#   the portable default. `-cpu host` is what makes it worth having:
#   without it QEMU masks the guest down to a conservative model.
#   NOT a uniform speedup -- compute-bound guest code gets much faster,
#   but every port-I/O instruction becomes a hardware VM exit costing
#   ~a microsecond where TCG services one in-process in tens of
#   nanoseconds, so the PIO disk path and other inb/outb-heavy loops can
#   get SLOWER. Any throughput figure in the git history should say
#   which of the two it came from; they are not comparable.
#
# AUDIO (default 1; 0 for none) -- the AC'97 and the PC speaker
#   (kernel/drivers/speaker.c's `beep`) on a host backend probed at run
#   time (QEMU_AUDIO's comment); AUDIODEV= names one.
#
# MENU=1 -- GRUB's menu, with 5 seconds to choose. It rebuilds the ISO,
#   because the timeout is baked into grub.cfg at ISO build time.

# -s: shorthand for -gdb tcp::1234 -- QEMU's own built-in GDB remote
#   stub, exposed on the standard GDB-over-QEMU port. Emulates the CPU
#   directly, so it can already do real breakpoints/single-stepping/
#   register+memory inspection on SaunaOS with ZERO kernel-side GDB
#   protocol code -- in QEMU only; `make run KDEBUG=1` is the kernel's
#   own stub, the one bare metal has. -g in CFLAGS/USERLAND_CFLAGS above is what makes this
#   actually useful (DWARF symbols -- function names/source lines, not
#   just raw addresses).
# -S: freeze the CPU at reset instead of booting immediately, so it
#   doesn't race past GRUB/kernel_main before a debugger attaches.
# In another terminal once this is running: `gdb build/kernel.bin -ex
#   "target remote localhost:1234"`, then `continue` (or `break
#   kernel_main` first if you want to stop right at kernel entry).
debug: QEMU_EXTRA=-s -S
debug: run

# Runs the in-kernel test suite and turns it into an exit code: boots
# headless, drives `ktest` over the serial debug console, exits non-zero
# if anything failed. See tools/tests/gate/ktest_run.py and
# kernel/include/kernel/ktest.h.
test: iso
	@python3 tools/tests/gate/ktest_run.py

# The pre-delivery gate: tools/runners/preflight.sh itself, whose header
# comment lists what it runs.
verify:
	@bash tools/runners/preflight.sh

clean:
	# One line, because userland ELFs land in $(BUILD) now like every
	# other build product. This used to name 21 $(FOO_ELF) variables by
	# hand -- they built into the source tree next to their .c files and
	# needed a .gitignore entry to stay out of the repo.
	rm -rf $(BUILD) $(ISO) $(LIVE_ISO) $(USB_IMG) iso/kernel.bin iso/boot/kernel.bin iso/boot/live.img iso-live $(SEED_DIR)/sync $(SEED_DIR)/once
	# Deliberately NOT touching $(DISK_IMG) here -- see its comment above.
	# Use `make clean-disk` to explicitly wipe the persistent filesystem.

clean-disk:
	rm -f $(DISK_IMG)
