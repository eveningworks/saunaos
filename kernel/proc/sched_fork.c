// Making a process: the spawn path, fork, threads, exec, and the image
// loader under all of them -- including `#!`, which is the loader's job.
// Split out of scheduler.c; sched_internal.h has the map.

#include "uaddr.h" // uaddr_is_user() -- a new thread's RIP, RSP and FS
#include "sandbox.h"   // a child inherits it, at spawn and at fork
#include "cred.h"      // and its identity
#include "sandbox_abi.h" // PROMISE_PROT_EXEC: an executable stack needs it
#include "sched_internal.h"
#include "iowatch.h"   // exec: the new program unwatched
#include "futex.h"
#include "mmap.h"   // a fork's view of the mmap arena
#include "shm.h"    // shm_process_gone() -- undoing a half-inherited arena, and an exec
#include "sound.h"  // sound_process_gone() -- an exec drops the stream
#include "syscalls.h" // the fd table: a child inherits its parent's descriptors
#include "tty.h"      // a kernel-context terminal session (spawn_kernel())
#include "remote_log.h" // a session created from a socket is a REMOTE session
#include "pmm.h"
#include "elf.h"
#include "imgcache.h" // imgcache_epoch(), read before the file
#include "auxv.h" // the dynamic handoff, see spawn_from_fs()
#include "elf_run.h"
#include "fsdeps.h"  // every program and interpreter loaded is an input
#include "win_role.h"
#include "diag.h"     // diag_provider_gone() -- drop a dead service's name
#include "kfmt.h"      // klog_printf, vga_printf
#include "syscall_abi.h" // SYS_RETRY -- the wake value a blocked waiter sees
#include "heap.h"
#include "gdt.h"
#include "tls.h"    // FS.base -- a thread pointer is per THREAD, see switch_to()
#include "klog.h"
#include "strace.h"
#include "string.h" // k_strlcpy -- proc_name_from_path()

// The user stack's address and size, plus the guard region below it,
// come from uaddr.h -- this spawn path and elf_run.c's legacy loader
// build the SAME ring-3 layout, and used to say so in two places with
// nothing keeping them equal.

// --- `#!`, which is the LOADER's job and not the shell's ------------
//
// Linux does this in binfmt_script, and the reason to copy the position
// rather than the mechanism is that a script then runs the same way from
// `spawn`, from execve() and from either shell -- instead of from
// whichever one remembered to look for the line.
//
// Two limits, both Linux's: the line is read out of the first
// SHEBANG_MAX_LINE bytes (BINPRM_BUF_SIZE is 128 there), and a script
// whose interpreter is itself a script nests at most SHEBANG_MAX_DEPTH
// times, which is what stops `#!/x` in a file named `/x` looping the
// kernel. ONE optional argument after the interpreter, not a split word
// list -- every Unix does exactly this, and a shell writing
// `#!/bin/dash -e -x` gets `-e -x` as a single argument on all of them.
#define SHEBANG_MAX_LINE  128
#define SHEBANG_MAX_DEPTH 4

// Builds the interpreter's argument vector: [interp, arg?, script,
// caller's args after argv[0]]. argv[0] is the interpreter AS WRITTEN
// and the script's own path arrives as the next entry, which is how the
// interpreter learns what to open. Returns a kmalloc'd vector and its
// length, or 0 if it cannot fit -- refused, never truncated, the same
// rule elf_argv_from_string() follows.
static char *shebang_argv(const char *interp, const char *arg, const char *script,
                          const char *argvec, size_t argvec_len, size_t *out_len) {
    // The caller's args MINUS argv[0]: the interpreter replaces it.
    const char *rest = 0;
    size_t rest_len = 0;
    if (argvec && argvec_len) {
        size_t first = 0;
        while (first < argvec_len && argvec[first]) first++;
        if (first < argvec_len) {           // there is something after argv[0]
            rest = argvec + first + 1;
            rest_len = argvec_len - first - 1;
        }
    }

    size_t need = k_strlen(interp) + 1 + k_strlen(script) + 1 + rest_len;
    if (arg) need += k_strlen(arg) + 1;
    if (need > SPAWN_ARGS_MAX) return 0;

    char *out = kmalloc(need);
    if (!out) return 0;
    size_t n = 0;
    n += (size_t)k_strlcpy(out + n, interp, need - n) + 1;
    if (arg) n += (size_t)k_strlcpy(out + n, arg, need - n) + 1;
    n += (size_t)k_strlcpy(out + n, script, need - n) + 1;
    if (rest_len) { k_memcpy(out + n, rest, rest_len); n += rest_len; }
    *out_len = n;
    return out;
}

// Reads `path`'s first line and, if it is a `#!`, writes the interpreter
// into `interp` (cap `interp_cap`) and the optional single argument into
// `arg`. Returns 1 if this file is a script, 0 if it is not one (or the
// line is malformed, which is treated as "not a script" so the ordinary
// "not an ELF" error reaches the caller rather than a second one).
static int shebang_read(const char *path, char *interp, size_t interp_cap,
                        char *arg, size_t arg_cap) {
    char line[SHEBANG_MAX_LINE];
    fsdeps_note(path);   // every level of a #! chain, and the program at its end
    uint32_t got = fs_read_range(path, 0, line, sizeof line);
    if (got < 3 || line[0] != '#' || line[1] != '!') return 0;

    size_t i = 2, n = got < sizeof line ? got : sizeof line;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t start = i;
    while (i < n && line[i] != ' ' && line[i] != '\t' &&
           line[i] != '\n' && line[i] != '\r') i++;
    if (i == start || i - start >= interp_cap) return 0;
    k_memcpy(interp, line + start, i - start);
    interp[i - start] = 0;

    // The optional argument: everything left on the line, trimmed at
    // both ends, as ONE string.
    arg[0] = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t astart = i;
    while (i < n && line[i] != '\n' && line[i] != '\r') i++;
    while (i > astart && (line[i - 1] == ' ' || line[i - 1] == '\t')) i--;
    if (i > astart && i - astart < arg_cap) {
        k_memcpy(arg, line + astart, i - astart);
        arg[i - astart] = 0;
    }
    return 1;
}

// An image that could not be built for want of MEMORY says so in the
// log, with what it asked for: ENOMEM alone does not tell a small
// machine's owner that a 42 MB file was the problem.
static int exec_nomem(const char *path, const char *what, uint64_t file_bytes) {
    klog_printf(KLOG_WARN "exec: %s: no memory for %s (a %lu KiB file; %lu KiB free)\n",
                path, what, (unsigned long)(file_bytes >> 10),
                (unsigned long)(pmm_free_frames() * 4));
    return -ENOMEM;
}

// An image is READ AS IT LOADS (elf_load_from()), through a window this
// load owns -- never the backend's staging buffer: this runs in the
// kernel context as well as under a syscall, and a ring-3 file read
// could free that buffer mid-load. The window is up to 256 KiB and
// halves on a fragmented heap (fd_bounce_alloc()); segments are read in
// file order, so one refill serves 64 pages.
//
// IT USED TO READ THE WHOLE FILE INTO ONE kmalloc: a run of contiguous
// frames the size of the program, which a 256 MiB machine refused for
// cc1's 40 MB with 160 MB free -- `cc -pipe` failing, 2026-11-08.
#define IMAGE_WINDOW (256u * 1024u)
struct file_src { const char *path; uint8_t *win; uint64_t cap, off, len; };

static uint32_t file_read(void *ctx, uint64_t off, void *buf, uint32_t len) {
    struct file_src *f = ctx;
    uint32_t done = 0;
    while (done < len) {
        uint64_t at = off + done;
        if (at < f->off || at >= f->off + f->len) {
            f->off = at;
            f->len = fs_read_range(f->path, at, f->win, (uint32_t)f->cap);
            if (f->len == 0) break;   // the end, or a read that failed
        }
        uint64_t n = f->off + f->len - at;
        if (n > len - done) n = len - done;
        k_memcpy((uint8_t *)buf + done, f->win + (at - f->off), (size_t)n);
        done += (uint32_t)n;
    }
    return done;
}

static void (*g_load_hook)(void);   // KTESTs: runs between a load's read and its check

// Loads `path` (`fsz` bytes) into `as`. 0 or a negative errno, and
// -EAGAIN when the file changed while it was being read: the load reads
// by PATH, window by window, so a rename over it (System Update's way of
// replacing a program) could otherwise hand the process half of each.
//
// **THE GENERATION ONLY SAYS WHERE TO LOOK.** It moves for any mount, and
// for a write anywhere whose path shares its hash bucket, so a busy disk
// moved it on every try and a good program did not start: what decides is
// the file's own identity. FAT's times are whole seconds, so there a
// same-size rewrite in place within one passes.
static int load_file(const char *path, uint64_t fsz, uint64_t as, uint64_t *entry,
                     uint64_t *image_end, struct elf_dyn_info *dyn, uint64_t base) {
    struct elf_source src = { path, imgcache_epoch() };   // before the first read
    uint64_t gen = fs_generation_of(path);
    struct fs_stat_info was, now;
    if (!fs_stat(path, &was)) return -ENOENT;
    uint64_t cap = fsz < IMAGE_WINDOW ? fsz : IMAGE_WINDOW;
    uint8_t *win = fd_bounce_alloc(&cap);
    if (!win) return -ENOMEM;
    struct file_src f = { path, win, cap, 0, 0 };
    struct elf_reader r = { file_read, &f, fsz };
    int rc = elf_load_from(&r, as, entry, image_end, dyn, &src, base);
    fd_bounce_free(win);
    if (g_load_hook) g_load_hook();
    if (rc == 0 && (was.size != fsz ||
                    (fs_generation_of(path) != gen &&
                     (!fs_stat(path, &now) || now.ino != was.ino || now.size != was.size ||
                      now.created != was.created || now.modified != was.modified ||
                      now.modified_ns != was.modified_ns))))
        rc = -EAGAIN;
    return rc;
}

// THE IMAGE HALF OF A SPAWN, shared with exec (docs/design/fork-design.md):
// read the ELF, create the address space, load it and its interpreter,
// map the initial stack and lay argv/env/auxv out on it. On success (0)
// `*out_as` holds an address space nothing else refers to yet; on
// failure (a NEGATIVE errno, which exec hands its caller) nothing is
// held. `*out_image_end` is where the heap starts.
static int build_elf_image_once(const char *path, const char *argvec, size_t argvec_len,
                                const char *env, uint64_t *out_as, uint64_t *out_entry,
                                uint64_t *out_rsp, uint64_t *out_image_end,
                                int *out_exec_stack, struct uaddr_layout *lay) {
    uaddr_layout_pick(lay);
    uint64_t fsz = fs_size(path);
    if (fsz == 0) return fs_exists(path) ? -ENOEXEC : -ENOENT;   // empty, or not there
    uint64_t as = vmm_create_address_space();
    if (!as) return exec_nomem(path, "an address space", fsz);

    uint64_t entry = 0, image_end = 0;
    struct elf_dyn_info dyn;
    // On failure the address space is destroyed rather than leaked --
    // it owns whatever elf_load() mapped before giving up, and every
    // failure path below this point owes the same cleanup. This used to
    // be a bare `return -1`, leaking the PML4, every page table under
    // it and every segment frame.
    int lrc = load_file(path, fsz, as, &entry, &image_end, &dyn, 0);
    if (lrc < 0) {
        vmm_destroy_address_space(as);
        return lrc == -ENOMEM ? exec_nomem(path, "its pages", fsz) : lrc;
    }

    lay->bss_lo = dyn.bss_lo;
    lay->bss_hi = dyn.bss_hi;

    // A DYNAMIC executable: load the interpreter it names as a second
    // image and enter THAT (Linux's split -- the kernel's part in
    // dynamic linking ends here; /lib/ld-toy.so finishes the job in
    // ring 3 and jumps to the auxv's AT_ENTRY). It goes where this
    // process's mappings start, and they start after it.
    uint64_t auxv[4][2];
    int auxc = 0;
    if (dyn.interp[0]) {
        fsdeps_note(dyn.interp);
        uint64_t ifsz = fs_size(dyn.interp);
        if (ifsz == 0) {
            klog_printf("spawn: interpreter %s missing\n", dyn.interp);
            vmm_destroy_address_space(as);
            return -ENOENT;
        }
        uint64_t ientry = 0, iend = 0;
        int irc = load_file(dyn.interp, ifsz, as, &ientry, &iend, 0, lay->mmap_base);
        if (irc < 0) {
            klog_printf("spawn: interpreter %s did not load\n", dyn.interp);
            vmm_destroy_address_space(as);
            return irc;
        }
        lay->interp_base = lay->mmap_base;
        lay->mmap_base = lay->interp_end = iend;

        auxv[auxc][0] = AT_PHDR;  auxv[auxc][1] = ELF_IMAGE_BASE + dyn.phoff; auxc++;
        auxv[auxc][0] = AT_PHENT; auxv[auxc][1] = 56;         auxc++;
        auxv[auxc][0] = AT_PHNUM; auxv[auxc][1] = dyn.phnum;  auxc++;
        auxv[auxc][0] = AT_ENTRY; auxv[auxc][1] = entry;      auxc++;
        entry = ientry;
    }

    // The TOP pages hold argv and the environment, and RSP starts below
    // them; as many as those need, and never fewer than the starting
    // WORKING SET, so the common client takes no growth fault at all.
    // Everything below is reserved address space that uheap_fault()
    // maps on demand -- see kernel/uaddr.h. mm_reset() finds the bottom
    // from the RSP this returns.
    int npages = elf_argv_stack_pages(elf_argv_stack_bytes(path, argvec, argvec_len, env, auxc));
    if (!npages) { vmm_destroy_address_space(as); return -E2BIG; }
    if (npages < UADDR_STACK_INIT_PAGES) npages = UADDR_STACK_INIT_PAGES;
    uint64_t *frames = kmalloc(sizeof *frames * (size_t)npages);
    if (!frames) { vmm_destroy_address_space(as); return -ENOMEM; }
    for (int pg = 0; pg < npages; pg++) {
        uint64_t frame = pmm_alloc_user_frame();
        uint64_t va = lay->stack_vaddr - (uint64_t)pg * 4096;
        if (!frame || !vmm_map_user_page_flags(as, va, frame, 1, dyn.exec_stack)) {
            // An unmapped frame is not the address space's to reclaim --
            // free it here, then let the address space take what IS mapped.
            if (frame) pmm_free_frame(frame);
            kfree(frames);
            vmm_destroy_address_space(as);
            return -ENOMEM;
        }
        frames[pg] = frame;
    }

    uint64_t argc = 0, argv = 0, user_rsp = 0;
    int laid = elf_build_argv_on_stack(frames, npages, lay->stack_vaddr, path, argvec, argvec_len,
                                       env, auxc ? auxv : 0, auxc, &argc, &argv, &user_rsp);
    kfree(frames);
    if (!laid) {
        vmm_destroy_address_space(as);
        return -E2BIG;
    }
    (void)argc; (void)argv; // argc/argv reach the process on its STACK
    // The trace attaches HERE, once nothing can fail: a claim before a
    // failed load left an entry for a destroyed address space, which the
    // next process to reuse that CR3 inherited. Nothing has run yet, so
    // the trace still starts at the first syscall (kernel/proc/strace.c).
    strace_claim(as);
    *out_as = as;
    *out_entry = entry;
    *out_rsp = user_rsp;
    *out_image_end = image_end;
    *out_exec_stack = dyn.exec_stack;
    // W^X's one exception, so it is said out loud -- once the image is
    // built, and for the first few only, as the sandbox's refusals are.
    static int exec_stack_logged;
    if (dyn.exec_stack && exec_stack_logged < 8) {
        exec_stack_logged++;
        klog_printf("spawn: %s asks for an executable stack (PT_GNU_STACK RWX)%s\n", path,
                    exec_stack_logged == 8 ? " -- not logged again this boot" : "");
    }
    return 0;
}

// A file replaced mid-load is loaded again, from the start: three tries,
// and then the caller hears EAGAIN rather than getting a mixed image.
static int build_elf_image(const char *path, const char *argvec, size_t argvec_len,
                           const char *env, uint64_t *out_as, uint64_t *out_entry,
                           uint64_t *out_rsp, uint64_t *out_image_end,
                           int *out_exec_stack, struct uaddr_layout *lay) {
    int rc = -EAGAIN;
    for (int tries = 0; tries < 3 && rc == -EAGAIN; tries++)
        rc = build_elf_image_once(path, argvec, argvec_len, env, out_as, out_entry,
                                  out_rsp, out_image_end, out_exec_stack, lay);
    return rc;
}

int sched_test_build_image(const char *path, uint64_t *out_as) {
    uint64_t entry = 0, rsp = 0, end = 0;
    int xs = 0;
    struct uaddr_layout lay;
    *out_as = 0;
    return build_elf_image(path, 0, 0, 0, out_as, &entry, &rsp, &end, &xs, &lay);
}

void sched_test_load_hook(void (*fn)(void)) { g_load_hook = fn; }

void sched_test_drop_image(uint64_t as) {
    if (!as) return;
    strace_release(as);
    vmm_destroy_address_space(as);
}

// The per-address-space half of a slot's memory state, from a freshly
// built image: the heap starts past the image's end (elf.c's
// out_image_end, which is what lets a ring-3 binary be any size) by the
// gap `lay` drew, the stack has its initial working set, and no mmap region exists yet. A
// recycled slot still holds its previous owner's regions, and the
// frames behind them are long freed, so the wipe is load-bearing.
static void mm_reset(int slot, uint64_t image_end, uint64_t user_rsp, int exec_stack,
                     const struct uaddr_layout *lay) {
    uint64_t heap_base = uaddr_heap_base(lay, image_end);
    uint64_t init_bottom = uaddr_stack_init_bottom(lay->stack_vaddr);
    procs[slot].mm.image_end    = image_end;
    procs[slot].mm.bss_lo       = lay->bss_lo;
    procs[slot].mm.bss_hi       = lay->bss_hi;
    procs[slot].mm.stack_vaddr  = lay->stack_vaddr;
    procs[slot].mm.mmap_base    = lay->mmap_base;
    procs[slot].mm.interp_base  = lay->interp_base;
    procs[slot].mm.interp_end   = lay->interp_end;
    procs[slot].mm.heap_base    = heap_base;
    procs[slot].mm.brk          = heap_base;
    // The lowest mapped stack page: the working set's, or lower when the
    // arguments needed more (everything from RSP's page up is mapped).
    uint64_t rsp_page = user_rsp & ~4095ULL;
    procs[slot].mm.stack_bottom = user_rsp && rsp_page < init_bottom ? rsp_page : init_bottom;
    procs[slot].mm.exec_stack = (uint8_t)exec_stack;
    procs[slot].mm.mlock_future = 0;
    procs[slot].mm.data_refused = 0;
    procs[slot].mm.abort_msg_va = 0;
    procs[slot].mm.abort_msg_len = 0;
    // Frees any list a previous occupant of this slot left behind:
    // the teardown path should have, and a slot recycled without one
    // must not leak. Idempotent, so both calling is correct.
    mmap_regions_reset(&procs[slot].mm);
    mm_lock_reset(&procs[slot].mm);   // a recycled slot starts unlocked
}

// The program file's identity, read BEFORE its image: a rename over it
// between the two then reads as replaced (a needless restart offered),
// never as current. 0 when it cannot be read.
static uint64_t exe_ino_of(const char *path) {
    struct fs_stat_info st;
    return path && fs_stat(path, &st) ? st.ino : 0;
}

// The loader every caller actually reaches: resolves `#!` first, then
// loads a real ELF. A script's interpreter may itself be a script, so
// this loops rather than recursing once -- bounded by SHEBANG_MAX_DEPTH.
// 0, or a negative errno (build_elf_image()).
static int build_image(const char *path, const char *argvec, size_t argvec_len,
                       const char *env, uint64_t *out_as, uint64_t *out_entry,
                       uint64_t *out_rsp, uint64_t *out_image_end,
                       int *out_exec_stack, struct uaddr_layout *lay) {
    char interp[SHEBANG_MAX_LINE], arg[SHEBANG_MAX_LINE];
    char *owned = 0;

    for (int depth = 0; shebang_read(path, interp, sizeof interp,
                                     arg, sizeof arg); depth++) {
        if (depth >= SHEBANG_MAX_DEPTH) { kfree(owned); return -ELOOP; }
        size_t len = 0;
        char *next = shebang_argv(interp, arg[0] ? arg : 0, path,
                                  argvec, argvec_len, &len);
        if (!next) { kfree(owned); return -E2BIG; }
        kfree(owned);               // the vector this one was built from
        owned = next;
        argvec = next;
        argvec_len = len;
        path = interp;
        // `path` now aliases `interp`, which the next pass overwrites --
        // safe only because shebang_argv() above has already copied it
        // into `owned` before that happens.
    }

    int rc = build_elf_image(path, argvec, argvec_len, env,
                             out_as, out_entry, out_rsp, out_image_end, out_exec_stack, lay);
    kfree(owned);
    return rc;
}

// Loads a real ELF64 binary from the persistent filesystem as a fresh
// ring-3 process and marks it READY -- the scheduler's own counterpart
// to elf_run_from_fs() (elf_run.c), which does the same load but then
// blocks synchronously via process_run_ring3() instead of handing the
// process to this scheduler. Used to spawn both `schedtest` counter
// processes from /bin now that they're disk-hosted binaries rather
// than GRUB modules (this used to be spawn_from_module(int
// module_index), sourcing bytes via multiboot_get_module() -- replaced
// outright rather than kept alongside once nothing needed it anymore,
// see docs/decisions.md). `argvec` is the child's argument VECTOR in
// elf_build_argv_on_stack()'s blob form (NULL for argv = {path}; the
// string-taking wrappers below convert) -- laid out via that function into
// this process's own stack page, the same layout elf_run_from_fs() uses
// for a legacy-blocking process, so a scheduler-managed one gets a real
// argv[0]/argc too instead of the rdi=rsi=0/bare-top-of-page RSP this
// function used to synthesize unconditionally. Returns the slot index
// (>= 0) or a negative errno: build_image()'s, or EAGAIN with no slot.
static volatile int g_spawn_frozen;
static int g_frozen_said;   // one log line per freeze, not per refusal

void scheduler_spawn_freeze(int on) {
    if (on && !g_spawn_frozen) g_frozen_said = 0;
    g_spawn_frozen = on;
}

int spawn_from_fs(const char *path, const char *argvec, size_t argvec_len,
                          int stdout_desc, int stdin_desc, int stderr_desc,
                          const char *env, int want_pgid, uint64_t parent_pml4, int *out_pid) {
    if (g_spawn_frozen && scheduler_current_pid() != scheduler_init_pid()) {
        if (!g_frozen_said++) klog_printf("spawn: %s refused -- a soft restart is under way\n", path);
        return -EAGAIN;
    }
    int slot = slot_claim();   // BEFORE build_image(), which sleeps
    if (slot < 0) return -EAGAIN;   // the process table is full, fork()'s word for it

    uint64_t ino = exe_ino_of(path);
    uint64_t as = 0, entry = 0, user_rsp = 0, image_end = 0;
    int exec_stack = 0;
    struct uaddr_layout lay;
    int brc = build_image(path, argvec, argvec_len, env, &as, &entry, &user_rsp, &image_end,
                          &exec_stack, &lay);
    if (brc < 0) {
        slot_unclaim(slot);
        return brc;
    }

    // Synthesize this process's very first trapframe, at the top of its
    // own dedicated kernel stack -- laid out exactly like a real one
    // isr_common would have saved, so the ordinary epilogue can launch
    // it the first time exactly the same way it resumes it later.
    uint64_t *tf = (uint64_t *)(kernel_stack_top(slot) - TRAPFRAME_WORDS * 8);
    for (int i = 0; i < TF_VECTOR; i++) tf[i] = 0; // r15..rax start at 0
    // rdi/rsi stay 0: argc/argv reach the process on its STACK, in the
    // SysV layout elf_build_argv_on_stack() built and crt0.asm reads
    // (user_rsp points at argc).
    tf[TF_VECTOR]  = 0; // unused -- epilogue discards vector+error_code
    tf[TF_ERRCODE] = 0; //          via `add rsp, 16` without reading them
    tf[TF_RIP]     = entry;
    tf[TF_CS]      = SEL_USER_CODE;
    tf[TF_RFLAGS]  = 0x200; // IF set
    tf[TF_RSP]     = user_rsp;
    tf[TF_SS]      = SEL_USER_DATA;

    procs[slot].pml4_phys  = as;
    procs[slot].kernel_rsp = (uint64_t)tf;
    proc_start_context(slot, tf);
    kstack_arm_slot(slot);
    // A pristine FP state, not whatever the previous tenant of this
    // slot left behind -- slots get reused (scheduler_poll() reaps back
    // to SCHED_UNUSED), and inheriting the last process's registers
    // would be both wrong and an information leak between processes.
    fpu_init_state(procs[slot].fpu);
    procs[slot].wait_chan = 0;
    procs[slot].wait_reason = 0;
    // A NEW PROCESS LEADS ITS OWN THREAD GROUP -- everything below this
    // line is per-group state, and it has exactly one member.
    procs[slot].tgid     = procs[slot].pid;
    procs[slot].fs_base  = 0;
    procs[slot].detached = 0;
    procs[slot].ustack_lo = procs[slot].ustack_hi = 0;
    procs[slot].clear_tid = 0;

    // THE CHILD'S FILE DESCRIPTORS, built here because this is where
    // its address space first exists. It inherits the caller's whole
    // table (sharing every description, refcounted), which is what
    // lets a shell redirect a child by redirecting ITSELF around the
    // spawn -- the dance fork() normally exists to make possible:
    //
    //     saved = dup(1); dup2(f, 1); spawn(...); dup2(saved, 1);
    //
    // A kernel-context spawn has no table to inherit and the child
    // gets the console on all three -- fd 2 then overridden with the
    // kernel log for a detached start (spawn_kernel()).
    // THE PARENT IS WHOEVER IS EXECUTING, and that is CR3 -- not
    // procs[current_index]. The legacy blocking loader (a KTEST's; once `run`
    // at the physical shell) has its own address space and NO scheduler slot,
    // so a slot lookup answers "no parent" for it and its children
    // silently inherited nothing. The fd table is keyed by CR3
    // precisely so that path is not a special case; asking the
    // scheduler instead reintroduced the special case at the one site
    // that mattered.
    //
    // The parent is NAMED, never read off CR3. vmm_current_pml4() was
    // the parent here, and it was wrong in exactly one situation that
    // took an afternoon to find: a KERNEL-context caller (the shell's
    // bare-name spawn) runs with whatever address space the scheduler
    // last loaded, so the child inherited some arbitrary interrupted
    // process's terminal -- `ps` typed at the console printed into a
    // Terminal window. SYS_SPAWN passes its caller's pml4; a kernel
    // caller passes 0 and its child gets the standard three.
    fd_inherit(as, parent_pml4);
    if (stdout_desc >= 0) {
        // SYS_SPAWN's explicit stream overrides, which predate
        // inheritance and stay as the one-call shortcut. Applied
        // AFTER inheriting, so they win.
        fd_set_desc(as, FD_STDOUT, stdout_desc);
    }
    if (stdin_desc >= 0) fd_set_desc(as, FD_STDIN, stdin_desc);
    if (stderr_desc >= 0) fd_set_desc(as, FD_STDERR, stderr_desc);
    // The CALLER is the parent. 0 when the kernel context spawned this
    // -- scheduler_current_pid() returns 0 there, which is exactly the
    // "no parent" value, so this needs no special case.
    procs[slot].ppid = scheduler_current_tgid();
    // SET, NOT LEFT: a reused slot otherwise hands the next tenant its
    // last one's class. Nice inherited, as posix_spawn does; RT never.
    sched_class_reset(slot, current_index);
    procs[slot].vruntime = 0;   // sched_publish() joins it to its queue's pack
    // NOTHING IS PENDING AND NOTHING IS CAUGHT for a fresh process -- a
    // slot is reused, so a leftover pending bit would kill the NEXT tenant
    // on its first instruction. What the spawner IGNORES is the exception,
    // as across exec(): `cmd &` in a subshell relies on it
    // (SPAWN_SIGDEFAULT, abi/syscall_abi.h).
    signal_state_reset(slot);
    sched_spawn_inherit_ignored(slot);
    sched_spawn_stop_if_armed(slot);
    // Nothing has announced anything yet. See the field's comment: this
    // is the same slot-reuse hazard signal_state_reset() covers.
    procs[slot].ready = 0;
    procs[slot].group_dying = 0;
    // THE GROUP: what the caller asked for, else the spawner's, else a
    // group of this process's own. The third case is the kernel context
    // -- init, the demo, a KTEST -- which has no group to lend, and
    // leading its own is what keeps `pgid` non-zero for every live slot.
    if (want_pgid > 0) {
        procs[slot].pgid = want_pgid;              // join that group
    } else if (want_pgid == PGID_NEW) {
        procs[slot].pgid = procs[slot].pid;        // lead one of its own
    } else {
        int parent_pgid = scheduler_pgid(procs[slot].ppid);
        procs[slot].pgid = parent_pgid > 0 ? parent_pgid : procs[slot].pid;
    }
    // THE SESSION IS INHERITED HERE: a shell's children MUST stay in the
    // shell's session or none of them could ever take the terminal. A new
    // one is asked for after this, by SPAWN_SETSID (proc_syscalls.c). A
    // kernel-context spawn has no session to lend and leads its own -- so
    // its exit hangs up its terminal's foreground group (kernel/tty.h).
    {
        int parent_sid = scheduler_sid(procs[slot].ppid);
        procs[slot].sid = parent_sid > 0 ? parent_sid : procs[slot].pid;
    }
    // Reset, not inherited: slots are reused, and a reaped process's
    // name and CPU time showing up on its successor would be a
    // reporting bug that looks like a scheduling one.
    proc_name_from_path(procs[slot].name, sizeof procs[slot].name, path);
    k_strlcpy(procs[slot].ext->exec_path, path ? path : "", sizeof procs[slot].ext->exec_path);
    procs[slot].ext->exe_ino = ino;
    procs[slot].ext->no_crash_report = 0;   // a new program reports its crash
    procs[slot].cpu_ns = 0;
    // Armed here, at creation, rather than by a separate "set up this
    // process's heap" call the way the legacy loader does it: an init
    // step reachable by only one entry point is a bug waiting for a
    // second entry point, and this one already had that bug -- nothing
    // in the spawn path ever armed a heap, so SYS_SBRK refused every
    // scheduled process.
    //
    // heap_base comes from the IMAGE rather than from a constant, which
    // is what lets a ring-3 binary be any size (elf.c's out_image_end).
    mm_reset(slot, image_end, user_rsp, exec_stack, &lay);
    // The data limit is the spawner's, as setrlimit(2)'s are across
    // fork and exec; the kernel context spawns with none.
    {
        const struct sched_mm *pm = scheduler_current_mm();
        procs[slot].mm.data_cur = pm ? pm->data_cur : SYS_RLIM_INFINITY;
        procs[slot].mm.data_max = pm ? pm->data_max : SYS_RLIM_INFINITY;
    }
    // INHERITED, unlike the name and the CPU time above: the cwd is the
    // one piece of a parent's state a child is supposed to start with,
    // which is what makes `mkdir docs` from a shell standing in /tmp
    // create /tmp/docs rather than /docs. syscall_current_cwd() answers
    // for the kernel context too (the legacy loader's single slot), so
    // this needs no special case for a process the shell's `spawn`
    // started.
    k_strlcpy(procs[slot].ext->cwd.path, scheduler_cwd(), sizeof procs[slot].ext->cwd.path);
    // So is the sandbox, narrowed by SPAWN_SANDBOX if the spawn armed it.
    // Set in place rather than refusing here, which is past the point a
    // failure can be unwound: a child the kernel could not narrow gets
    // NOTHING -- an empty promise set ends it at its first syscall.
    if (sandbox_for_child(&procs[slot].ext->sandbox) < 0)
        sandbox_lockout(&procs[slot].ext->sandbox);
    if (!(sandbox_promises(procs[slot].ext->sandbox) & PROMISE_PROT_EXEC))
        mmap_drop_exec_stack(&procs[slot].mm, as);   // the ELF asked; the sandbox says no
    // And the identity: the caller's, or the one SPAWN_CREDS armed.
    procs[slot].ext->cred = cred_for_child();
    procs[slot].ext->umask = scheduler_umask();

    // WHAT A REMOTE SESSION STARTS IS RECORDED, auditd's execve shape --
    // here rather than in sys_spawn() because every spawn funnels
    // through this function, including the ones a script makes. A local
    // session logs nothing: remote_log_session_of() answers 0 and this
    // costs one walk of eight slots.
    uint32_t rip = remote_log_session_of(procs[slot].sid);
    if (rip) {
        char line[QUERY_REMOTELOG_TEXT_MAX];
        // The path plus the first argument, which is what makes `ls
        // /boot` distinguishable from `ls`. The whole vector would not
        // fit and the interesting part is the front of it.
        const char *arg = 0;
        if (argvec && argvec_len) {   // the same walk shebang_argv() makes
            size_t first = 0;
            while (first < argvec_len && argvec[first]) first++;
            if (first + 1 < argvec_len) arg = argvec + first + 1;
        }
        if (arg) k_snprintf(line, sizeof line, "%s %s", path, arg);
        else     k_strlcpy(line, path, sizeof line);
        remote_log_record(QUERY_REMOTE_SPAWN, rip, procs[slot].pid,
                          procs[slot].name, line);
    }

    // Before it may run, as a new thread's: a sibling's waitpid(-1) may reap it.
    if (out_pid) *out_pid = procs[slot].pid;
    sched_publish(slot);   // placed, READY, unclaimed and counted, under its queue's lock
    return slot;
}

// --- threads ---------------------------------------------------------
//
// A thread is an ordinary slot with somebody else's `tgid`. It gets its
// own kernel stack, FP state, trapframe, signal table and thread
// pointer; it shares its leader's address space, and through the
// address space the fd table, because that is keyed by CR3 and never
// learned about pids at all (syscall_fd.c).
//
// What this is NOT is fork(): there is no copy of anything. The new
// thread starts at an address ring 3 named, on a stack ring 3
// allocated, which is clone(CLONE_VM|CLONE_FILES)'s shape rather than
// pthread_create()'s -- the library half lives in ring 3 where it
// belongs (userland/libs/libc/pthread.c).
int scheduler_thread_create(uint64_t entry, uint64_t user_rsp, uint64_t arg,
                             uint64_t fs_base, int detached, uint32_t stack_size) {
    // The kernel context has no address space to share, and the legacy
    // loader has no slot to lead a group -- both are "not a process".
    if (current_index < 0) return -EPERM;
    int caller = current_index;
    int leader = leader_index(caller);

    if (!entry || !user_rsp) return -EFAULT;
    // Loaded into RIP, RSP and FS_BASE: non-canonical, each faults in ring 0.
    if (!uaddr_is_user(entry) || !uaddr_is_user(user_rsp) || !uaddr_is_user(fs_base))
        return -EINVAL;
    // THE STACK IS THE CALLER'S, so a bad pointer must fail HERE, where
    // the caller can see -EFAULT, rather than as a page fault on the new
    // thread's first push -- which would kill the whole process for a
    // mistake one call made. Validating also faults the page in, which
    // is what makes a freshly malloc'd stack usable: the heap is
    // demand-paged, so the memory the caller "has" is not mapped yet.
    if (!vmm_validate_user_range(procs[leader].pml4_phys, user_rsp - 64, 64))
        return -EFAULT;

    int slot = slot_claim();
    if (slot < 0) return -EAGAIN;

    // The same synthesized first trapframe a spawn builds, minus
    // everything about loading an image: this thread's code is already
    // mapped, because it is its creator's.
    uint64_t *tf = (uint64_t *)(kernel_stack_top(slot) - TRAPFRAME_WORDS * 8);
    for (int i = 0; i < TF_VECTOR; i++) tf[i] = 0;
    tf[TF_RDI]     = arg;   // the SysV first argument: void *arg
    tf[TF_VECTOR]  = 0;
    tf[TF_ERRCODE] = 0;
    tf[TF_RIP]     = entry;
    tf[TF_CS]      = SEL_USER_CODE;
    tf[TF_RFLAGS]  = 0x200; // IF set
    // **RSP % 16 == 8 AT ENTRY, NOT 0**, which is the same trap
    // crt0.asm documents and which this line got backwards for one
    // build. SysV states the rule at the CALLEE: a `call` has just
    // pushed 8 bytes, so a function begins with RSP % 16 == 8 and GCC
    // sizes its prologue from that. Hand it a 16-ALIGNED RSP and every
    // `movaps` it emits against a stack slot faults with a #GP.
    //
    // `(x & ~15) - 8`, not `(x - 8) & ~15` -- the second is always
    // 16-aligned, i.e. always the broken case. It passed every
    // thread test in the tree, because none of those workers used SSE;
    // the first GUI client to run one crashed on its first snprintf.
    tf[TF_RSP]     = (user_rsp & ~15ull) - 8;
    tf[TF_SS]      = SEL_USER_DATA;

    procs[slot].pml4_phys  = procs[leader].pml4_phys; // SHARED, not created
    procs[slot].kernel_rsp = (uint64_t)tf;
    proc_start_context(slot, tf);
    kstack_arm_slot(slot);
    fpu_init_state(procs[slot].fpu);
    procs[slot].wait_chan   = 0;
    procs[slot].wait_reason = 0;
    procs[slot].tgid     = procs[leader].pid;
    procs[slot].fs_base  = fs_base;
    procs[slot].detached = detached ? 1 : 0;
    procs[slot].ustack_hi = user_rsp;
    procs[slot].ustack_lo = stack_size <= user_rsp ? user_rsp - stack_size : 0;
    procs[slot].clear_tid = 0;
    // Its parent is its leader, which is what makes `ps --tree` show a
    // thread under the process it belongs to. Every walk over a
    // process's CHILDREN skips threads, so this is a display fact and
    // never a wait() one.
    procs[slot].ppid     = procs[leader].pid;
    procs[slot].pgid     = procs[leader].pgid;
    sched_class_reset(slot, caller);
    procs[slot].vruntime = 0;   // sched_publish()'s
    signal_state_reset(slot);
    // DISPOSITIONS ARE THE GROUP'S, read through the leader (sched_job.c's
    // group_actions()), so nothing is copied. `pending` is not inherited
    // -- a signal raised before this thread existed was not raised at it.
    // THE MASK TOO, POSIX's rule for pthread_create(): blocking a signal
    // around the create is how a program keeps it off a worker.
    procs[slot].blocked = procs[caller].blocked;
    procs[slot].ready   = 0;
    procs[slot].cpu_ns  = 0;
    k_strlcpy(procs[slot].name, procs[leader].name, sizeof procs[slot].name);
    k_strlcpy(procs[slot].ext->exec_path, procs[leader].ext->exec_path,
              sizeof procs[slot].ext->exec_path);
    procs[slot].ext->exe_ino = procs[leader].ext->exe_ino;
    // The heap and the cwd belong to the GROUP and are read through the
    // leader (scheduler_current_mm/_cwd). Zeroed rather than copied, so
    // a reader that forgets gets an obvious 0 instead of a second copy
    // that drifts.
    k_memset(&procs[slot].mm, 0, sizeof procs[slot].mm);
    procs[slot].ext->cwd.path[0] = '\0';
    procs[slot].ext->sandbox = 0;   // the leader's is the group's
    procs[slot].ext->cred = 0;      // ...and so is the identity
    // ITS PID FIRST: once published it may run, exit and be freed before the
    // next line, and its slot then names nobody, or somebody else.
    int pid = procs[slot].pid;
    sched_publish(slot);   // placed, READY, unclaimed and counted, under its queue's lock
    return pid;
}

// --- fork ------------------------------------------------------------
//
// What a fork copies is stated once, in docs/design/fork-design.md's table;
// this function is that table in order. Two things are not obvious
// from the table. THE FRAMES THE KERNEL HOLDS A PHYSICAL POINTER INTO
// ARE COPIED EAGERLY, not shared: a futex waiter is parked on its
// word's physical address and the wakeword is written by one, so if the
// parent un-shared such a page its waiters would be keyed to the frame
// the child now owns -- a lost wakeup. And the FP state is the
// caller's LIVE registers (the kernel is -mno-sse, so they are still in
// the CPU), which is what a fork means.
static int fork_inherits_borrowed(void *ctx, uint64_t va) {
    return mmap_inherits_at(ctx, va);
}

// A thread of the group that began a futex wait while its tables were being
// copied, too late for `pinned`: its word is on a page the copy has shared,
// and a store moves the word away from it -- or has, in a third thread. Told
// -EAGAIN, as if the word had changed; waiting again gets it a page of its
// own. By the sleep queue, so one that has armed and not parked yet is found
// too. EVERY one not in `pinned`: a page already moved looks unshared.
static void turn_back_waiters(int leader, const uint64_t *pinned, int npin) {
    for (int i = 0; i < MAX_PROCS; i++) {
        if (procs[i].tgid != procs[leader].pid) continue;
        if (!__atomic_load_n(&procs[i].sq_on, __ATOMIC_ACQUIRE) || !procs[i].sq_futex) continue;
        const void *chan = procs[i].sq_chan;
        uint64_t frame = (uint64_t)(uintptr_t)chan & ~0xFFFULL;
        int held = 0;
        for (int k = 0; k < npin && !held; k++) held = (pinned[k] & ~0xFFFULL) == frame;
        if (!held) scheduler_wake(chan, -EAGAIN);
    }
}

int scheduler_fork(const uint64_t *regs) {
    if (current_index < 0) return -EPERM; // the kernel context, or the legacy loader
    int caller = current_index;
    int leader = leader_index(caller);

    int slot = slot_claim();
    if (slot < 0) return -EAGAIN;

    // Counted first and ALLOCATED: one per blocked thread of the group,
    // which is a stack array of the whole table at the process limit.
    int want = 1;
    for (int i = 0; i < MAX_PROCS; i++)
        if (procs[i].state == SCHED_BLOCKED && procs[i].tgid == procs[leader].pid) want++;
    uint64_t *pinned = kmalloc((uint32_t)want * sizeof *pinned);
    if (!pinned) { slot_unclaim(slot); return -ENOMEM; }
    int npin = 0;
    uint64_t ww = futex_wakeword_phys(procs[leader].pid);
    if (ww) pinned[npin++] = ww;
    for (int i = 0; i < MAX_PROCS && npin < want; i++) {
        if (procs[i].state != SCHED_BLOCKED || procs[i].tgid != procs[leader].pid) continue;
        if (procs[i].wait_chan) pinned[npin++] = (uint64_t)(uintptr_t)procs[i].wait_chan;
    }
    // THE PARENT'S ADDRESS SPACE IS HELD from the copy of its tables to
    // the copy of its region list: a sibling's mmap or munmap in between
    // would give the child tables and regions that disagree.
    struct sched_mm *pmm = &procs[leader].mm;
    mm_lock(pmm);
    struct vmm_fork_opts o = { pinned, npin, fork_inherits_borrowed, pmm };
    uint64_t as = vmm_fork_address_space(procs[leader].pml4_phys, &o);
    turn_back_waiters(leader, pinned, npin);
    kfree(pinned);
    if (!as) { mm_unlock(pmm); slot_unclaim(slot); return -ENOMEM; }
    if (mmap_inherit_shm(as, pmm) < 0) {
        mm_unlock(pmm);
        vmm_destroy_address_space(as);
        slot_unclaim(slot);
        return -ENOMEM;
    }

    // The caller's trapframe, verbatim, on the child's own kernel stack
    // -- so the child resumes at the instruction after the `syscall`
    // with every register the parent had, except the one that tells
    // them apart.
    uint64_t *tf = (uint64_t *)(kernel_stack_top(slot) - TRAPFRAME_WORDS * 8);
    for (int i = 0; i < TRAPFRAME_WORDS; i++) tf[i] = regs[i];
    tf[TF_RAX] = 0;

    procs[slot].pml4_phys  = as;
    procs[slot].kernel_rsp = (uint64_t)tf;
    proc_start_context(slot, tf);
    kstack_arm_slot(slot);
    fpu_save(procs[slot].fpu);
    procs[slot].wait_chan   = 0;
    procs[slot].wait_reason = 0;
    procs[slot].wake_at_ns  = 0;
    procs[slot].tgid     = procs[slot].pid;
    procs[slot].fs_base  = procs[caller].fs_base;
    procs[slot].detached = 0;
    // The child runs on the stack the forking THREAD was on.
    procs[slot].ustack_lo = procs[caller].ustack_lo;
    procs[slot].ustack_hi = procs[caller].ustack_hi;
    procs[slot].clear_tid = 0;   // Linux's fork leaves the child none too
    fd_clone(as, procs[leader].pml4_phys);
    procs[slot].ppid = procs[leader].pid;
    sched_class_reset(slot, caller);
    procs[slot].vruntime = 0;   // sched_publish()'s
    signal_state_reset(slot);
    for (int i = 0; i <= SIGNAL_MAX; i++)
        procs[slot].actions[i] = procs[leader].actions[i];   // the group's
    procs[slot].blocked = procs[caller].blocked;
    procs[slot].syscall_reissue = 0;
    procs[slot].ready   = 0;
    procs[slot].pgid    = procs[leader].pgid;
    // THE SESSION TOO. A fork that copied the group and not the session
    // put the child in session 0, so it could not take the terminal its
    // parent owned -- which is the whole point of having sessions.
    procs[slot].sid     = procs[leader].sid;
    k_strlcpy(procs[slot].name, procs[leader].name, sizeof procs[slot].name);
    k_strlcpy(procs[slot].ext->exec_path, procs[leader].ext->exec_path,
              sizeof procs[slot].ext->exec_path);
    procs[slot].ext->exe_ino = procs[leader].ext->exe_ino;
    procs[slot].cpu_ns = 0;
    k_memcpy(&procs[slot].mm, &procs[leader].mm, sizeof procs[slot].mm);
    mm_lock_reset(&procs[slot].mm);   // ...and the lock this thread holds
    procs[slot].mm.mlock_future = 0;  // MCL_FUTURE is not inherited (Linux's)
    // ...which copied the region POINTER. Give the child its own, or
    // the two of them free one array twice.
    int cloned = mmap_clone_regions(&procs[slot].mm, pmm);
    mm_unlock(pmm);
    if (!cloned) {
        // After fd_clone(): the child's table holds references to the
        // parent's descriptions (a pipe end among them), so it has to be
        // released, or that pipe never reaches EOF -- and the address
        // space was leaked outright.
        fd_release_all(as);
        vmm_destroy_address_space(as);
        slot_unclaim(slot);   // never published, so this frees it -- once
        return -1;
    }
    k_memcpy(&procs[slot].ext->cwd, &procs[leader].ext->cwd, sizeof procs[slot].ext->cwd);
    procs[slot].ext->sandbox = sandbox_get(procs[leader].ext->sandbox);
    procs[slot].ext->cred = cred_get(procs[leader].ext->cred);
    procs[slot].ext->umask = procs[leader].ext->umask;
    procs[slot].ext->no_crash_report = procs[leader].ext->no_crash_report;
    strace_fork(procs[leader].pml4_phys, as);   // past the last failure path
    int pid = procs[slot].pid;   // first, as a new thread's: 0 would tell the parent it is the child
    sched_publish(slot);   // placed, READY, unclaimed and counted, under its queue's lock
    return pid;
}

// --- exec ------------------------------------------------------------
//
// The caller's slot keeps its pid, parent, group, cwd and descriptors
// and gets a new image. THE NEW ADDRESS SPACE IS BUILT BEFORE THE OLD
// ONE IS TOUCHED, so a program that cannot be loaded is reported to a
// caller that still exists (POSIX: exec fails in place). Everything
// keyed by the old address space is either re-keyed (descriptors, the
// trace) or dropped through the same hooks an exit uses (shared
// mappings, the wakeword, windows, sound) -- an exec'd program has no
// idea it holds any of them. Returns 0 into a rewritten trapframe, or
// -errno with nothing changed.
int scheduler_exec(const char *path, const char *argvec, size_t argvec_len,
                   const char *env, uint64_t *regs) {
    if (current_index < 0) return -EPERM;
    int me = current_index;
    if (is_thread(me)) {
        // POSIX makes the exec'ing thread the leader, pid and all. Not
        // worth a second exit path: refuse, loudly.
        klog_printf(KLOG_ERR "exec: refused from thread %d -- only a process may exec\n", procs[me].pid);
        return -EPERM;
    }
    uint64_t ino = exe_ino_of(path);
    uint64_t as = 0, entry = 0, user_rsp = 0, image_end = 0;
    int exec_stack = 0;
    struct uaddr_layout lay;
    int brc = build_image(path, argvec, argvec_len, env, &as, &entry, &user_rsp, &image_end,
                          &exec_stack, &lay);
    if (brc < 0) return brc;   // ENOENT, ENOEXEC, ENOMEM, E2BIG -- never one for all

    uint64_t old = procs[me].pml4_phys;
    group_wait_off_cores(me, me);   // smp=run: none may still run on another core
    group_release_threads(me);
    strace_rekey(old, as);
    fd_rekey(old, as);
    proc_syscall_release(old);
    win_server_client_gone(procs[me].pid);
    diag_provider_gone(procs[me].pid);
    sound_process_gone(old);
    iowatch_slot_reset(me);   // a new program starts unwatched, as at a spawn
    shm_process_gone(old);
    futex_wakeword_release(old);

    // A caught signal goes back to its default; an ignored one stays
    // ignored (POSIX). The pending set and the blocked mask are kept.
    struct k_sigaction *acts = procs[leader_index(me)].actions;
    for (int i = 0; i <= SIGNAL_MAX; i++)
        if (acts[i].handler > SIG_IGN)
            acts[i] = (struct k_sigaction){ 0, 0, 0, 0 };
    procs[me].syscall_reissue = 0;
    procs[me].ready = 0;
    procs[me].fs_base = 0;
    procs[me].ustack_lo = procs[me].ustack_hi = 0;   // the new image's main stack
    procs[me].clear_tid = 0;
    arch_set_fs_base(0);            // this return does not go through switch_to()
    fpu_init_state(procs[me].fpu);
    fpu_restore(procs[me].fpu);     // ...so the CPU's state is loaded here too
    mm_reset(me, image_end, user_rsp, exec_stack, &lay);
    if (!sandbox_allows(PROMISE_PROT_EXEC))
        mmap_drop_exec_stack(&procs[me].mm, as);     // a sandbox outlives exec
    proc_name_from_path(procs[me].name, sizeof procs[me].name, path);
    k_strlcpy(procs[me].ext->exec_path, path ? path : "", sizeof procs[me].ext->exec_path);
    procs[me].ext->exe_ino = ino;
    procs[leader_index(me)].ext->no_crash_report = 0;   // ...and so does an exec'd one
    // REALTIME ENDS AT EXEC; nice is kept. Init grants RT to a PROGRAM
    // (a service's, or one /etc/realtime.d lists) -- kept, a listed
    // program could exec an unlisted one into RT. Linux keeps the class
    // but recomputes file capabilities here, which is the same rule.
    sched_class_reset(me, me);

    // The caller's own trapframe, rewritten: it resumes at the new
    // image's entry with every register clear, as a spawn's first frame.
    for (int i = 0; i < TF_VECTOR; i++) regs[i] = 0;
    regs[TF_RIP]    = entry;
    regs[TF_CS]     = SEL_USER_CODE;
    regs[TF_RFLAGS] = 0x200;
    regs[TF_RSP]    = user_rsp;
    regs[TF_SS]     = SEL_USER_DATA;

    procs[me].pml4_phys = as;
    vmm_switch_address_space(as);   // CR3 first -- see vmm_destroy_address_space()
    vmm_destroy_address_space(old);
    return 0;
}

int scheduler_spawn(const char *path, const char *args) {
    return scheduler_spawn_piped(path, args, -1);
}

int scheduler_spawn_piped(const char *path, const char *args, int pipe_idx) {
    // No environment. Kernel-side spawners (init, the demo) have none
    // to pass -- an environment is a ring-3 idea that the kernel only
    // ever relays.
    return scheduler_spawn_env(path, args, pipe_idx, 0);
}

// The kernel-side spawns, all one path. `detached` decides fd 2 (below).
static int spawn_kernel(const char *path, const char *args, int pipe_idx,
                        const char *env, int detached) {
    // THE STRING FORM ENDS HERE: split into the vector everything below
    // carries, which is never longer than the path and the string.
    size_t vec_cap = k_strlen(path) + (args ? k_strlen(args) : 0) + 2;
    char *vec = kmalloc(vec_cap);
    if (!vec) return 0;
    int pid = 0;
    size_t vec_len = 0;
    if (elf_argv_from_string(path, args, vec, vec_cap, &vec_len)) {
        // 0 = inherit the spawner's group, which is what every kernel-side
        // caller wants: init's services and the demo's counters belong with
        // whatever started them. Parent 0 too: a kernel-side caller's child
        // gets the standard three fds (see spawn_from_fs()'s fd_inherit).
        //
        // **A DETACHED SPAWN'S STDERR IS THE KERNEL LOG** -- init (and
        // through it every service and the desktop), gui3's compositor,
        // the ktests' children. /bin/spawn reaches the same answer from
        // ring 3 with SPAWN_FD_KMSG. Nobody is waiting at the terminal for
        // them, so an error printed there lands on whatever the console
        // shows by then; `systemd-run` sends a transient unit's output to
        // the journal for the same reason. An ATTACHED one -- the shell
        // waiting on a command it ran -- keeps the console on all three.
        //
        // AND A DETACHED ONE NEVER GETS THE KERNEL CONTEXT'S TERMINAL:
        // while the serial debug console runs a command, a fresh table
        // names that terminal (fd_set_kernel_tty()), and a job started
        // in the background must not write into the console's replies.
        int err = detached ? fd_desc_alloc(&klog_fd_ops, -1) : -1;
        int con = detached && fd_kernel_tty() ? fd_desc_alloc(&console_fd_ops, -1) : -1;
        pid = scheduler_spawn_group(path, vec, vec_len, pipe_idx >= 0 ? pipe_idx : con,
                                    con, err, env, 0, 0);
        if (pid < 0) pid = 0;             // "no child", to every kernel-side caller
        if (err >= 0) fd_desc_unref(err); // the child holds its own
        if (con >= 0) fd_desc_unref(con);
        // An ATTACHED one leads the kernel context's terminal session, if
        // there is one: its group is what Ctrl-C there interrupts.
        if (pid > 0 && !detached && fd_kernel_tty())
            tty_attach_kernel_session(fd_kernel_tty(), pid);
    }
    kfree(vec);
    return pid;
}

int scheduler_spawn_env(const char *path, const char *args, int pipe_idx,
                         const char *env) {
    return spawn_kernel(path, args, pipe_idx, env, 1);
}

int scheduler_spawn_attached(const char *path, const char *args) {
    return spawn_kernel(path, args, -1, 0, 0);
}

int scheduler_spawn_group(const char *path, const char *argv, size_t argv_len,
                           int pipe_idx, int stdin_desc, int stderr_desc,
                           const char *env, int pgid, uint64_t parent_pml4) {
    int pid = 0;
    int slot = spawn_from_fs(path, argv, argv_len, pipe_idx, stdin_desc, stderr_desc,
                              env, pgid, parent_pml4, &pid);
    return slot < 0 ? slot : pid;
}
