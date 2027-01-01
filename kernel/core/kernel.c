// Kernel entry point. Does hardware bring-up only -- once interrupts and
// the drivers are up, it hands off to apps_start() and never looks at
// app-level code again. Compare with kernel/shell/apps.c, which knows nothing
// about hardware.
#include "pending_replace.h" // staged /bin/update files, applied before init
#include "vga.h"
#include "gfx.h"
#include "serial.h"
#include "klog.h"
#include "kfmt.h"      // klog_printf() -- the SMEP/SMAP line
#include "idt.h"
#include "early_fault.h"
#include "gdt.h"
#include "paging.h"
#include "fpu.h"
#include "cpuinfo.h"
#include "clocksource.h"
#include "vmm.h"   // vmm_clock_slot_init()
#include "ktime.h"
#include "multiboot.h"
#include "pmm.h"
#include "heap.h"
#include "pci.h"
#include "initcall.h"
#include "netdev.h" // net_init()/e1000_init()/net_virtio_init() -- the network device class
#include "sound_config.h"
#include "virtio_blk.h"
#include "ahci.h"
#include "vmsvga.h"
#include "bochs.h"
#include "intel_display.h"
#include "nvidia_display.h"
#include "vesafb.h"
#include "display.h"
#include "fs.h"
#include "tz.h"
#include "timer.h"
#include "font_config.h"
#include "setting.h"
#include "lapic.h"  // lapic_init() -- the LAPIC, and the vectors MSI uses
#include "ioapic.h" // ioapic_init() -- the lines, off the 8259
#include "clockevent.h" // clockevent_init_lapic() -- the tick, per core
#include "smp.h"    // smp_init() -- the other cores, parked
#include "kcsan.h"   // kcsan_start()
#include "acpi.h"   // acpi_init() -- the firmware tables, and what poweroff needs from them
#include "query.h"   // the fact registry -- query_init() and the core's providers
#include "mm_audit.h" // mm_audit_query_init() -- QUERY_MMAUDIT
#include "cursor_config.h"
#include "mouse_config.h"
#include "keyboard_config.h"
#include "tty.h"    // tty_init() -- the console terminal, before input arrives
#include "vt.h"     // vt_start()
#include "apps.h"
#include "scheduler.h"
#include "syscalls.h"   // uheap_fault_init() -- demand paging for ring-3 heaps

// The one place this path is written. init is an ordinary ring-3
// program seeded to /bin like any other.
#define INIT_PATH "/bin/init"
#include "process.h"  // process_guard_page_init() -- the legacy loader's stack
#include "splash.h"   // splash_begin() -- the logo in place of the log
#include "string.h"
#include "target.h"   // target_init() -- the boot target init starts services for
#include "debug_console.h"
#include "i8042.h"      // i8042_register_sources() -- the PS/2 pair, into the input core
#include "krandom.h"      // entropy source -- krandom_init()
#include "virtio_rng.h"   // virtio-rng -- registers itself as a krandom source
#include "virtio_gpu.h"   // virtio-gpu -- a display_driver on the virtio transport
#include "virtio_input.h" // virtio-input -- keyboards/mice/tablets, into the input core
#include "usb.h"         // xHCI, and USB HID keyboards/mice into the same core
#include "kasan.h"
#include "reloc.h"        // the image's own relocation table -- kernel_relocate()

// Where the running image starts -- a relocated symbol, so under kernel
// ASLR it reports where the kernel actually IS, not where it was linked.
extern char __kimage_start[];
#include "stack_guard.h"  // stack_guard_randomize() -- read its header before moving the call
#include "knum.h"
#include <stdint.h>
#include "kversion.h" // kversion_banner(), kversion_query_init() -- QUERY_VERSION
#include "driver.h"   // driver_query_init() -- QUERY_DRIVER
#include "kdebug.h"    // kdebug_init() -- the GDB stub, when `kdebug=` asks
#include "bkl.h"

// Zero-padded 2-digit decimal, for the RTC boot-time log line below.
// klog_write_dec() (klog.h) deliberately doesn't pad, so this used to
// be a hand-rolled two-character helper; knum.h has the padded
// converter now, and klog.c's own "[secs.hh]" prefix -- which this
// helper's comment used to point at as the other copy -- goes through
// the same one.
static void klog_write_dec2(uint8_t n) {
    char buf[8];
    k_utoa_pad(n % 100, buf, sizeof buf, 2);
    klog_write(buf);
}

static int g_init_refused;
int boot_init_refused(void) { return g_init_refused; }

// WHY INIT DID NOT START, from the file itself: the spawn answers only
// "no", and a person at the kernel shell needs the cause (the X99's update
// cut short left it 0 bytes, 2026-12-14). Linux prints the error number.
const char *boot_init_problem(void) {
    struct fs_stat_info st;
    if (!fs_stat(INIT_PATH, &st)) return "it is missing";
    if (st.is_dir) return "it is a folder";
    if (st.size == 0) return "it is 0 bytes";
    char magic[4] = { 0 };
    if (fs_read_range(INIT_PATH, 0, magic, 4) != 4) return "it could not be read";
    if (magic[0] != 0x7F || magic[1] != 'E' || magic[2] != 'L' || magic[3] != 'F') return "it is not an ELF";
    return 0;   // its x bit is not asked: the kernel starts it without
}

void kernel_main(uint64_t multiboot_info_addr) {
    gdt_percpu_early();   // the preemption guard lives behind GS.base
    idt_early_init();     // this copy's: a fault before idt_init() is reported
    serial_init();
    // THE BANNER FIRST, so a captured log identifies its build before
    // anything else can go wrong -- which is the whole reason Linux
    // makes linux_banner the first line of dmesg. Until this existed,
    // the kernel named its build in ONE place and that place was a
    // panic (idt.c).
    klog_write(kversion_banner());
    klog_write("\n");
    klog_write("SaunaOS: kernel_main reached, initializing...\n");

    multiboot_set_info(multiboot_info_addr);
    early_fault_point("main", "reading the firmware's tables");
    // Before anything else logs: a `loglevel=` that arrived too late
    // to quieten the boot would be quietening the wrong half.
    klog_apply_cmdline(multiboot_cmdline());

    // Kernel ASLR already happened, in long_mode_start, before this
    // function was reached -- the image copied itself to a random
    // 2MiB-aligned base and applied its own relocation table. It has to
    // run there rather than here: it moves the stack, so it cannot
    // return into the frame that called it.
    //
    // All this does is report it, because that code cannot log at all
    // (serial_init() had not run) -- which is why every decision it
    // made is sitting in a global waiting to be printed.
    uint64_t reloc_delta = kernel_reloc_delta();
    if (reloc_delta) {
        klog_printf("SaunaOS: kernel relocated +0x%lx, running at 0x%lx (1 of %lu candidate bases, %s entropy)\n",
                    reloc_delta, (uint64_t)(uintptr_t)__kimage_start,
                    kernel_reloc_slots(),
                    kernel_reloc_entropy_hw() ? "hardware" : "TSC -- weak");
    } else {
        klog_printf("SaunaOS: kernel NOT relocated (%s)\n", kernel_reloc_note());
    }
    klog_printf("SaunaOS: relocation table: %lu fixups, %lu bytes\n",
                kernel_reloc_count(), kernel_reloc_table_bytes());

    // As early as the log allows. boot.asm hands over a 4GiB identity map
    // that is uniformly present+writable with no NX anywhere, so until
    // this runs the kernel's own .text is writable and every byte of RAM,
    // the framebuffer included, is executable. It needs nothing that is
    // initialized below -- no heap, no allocator, no interrupts -- only
    // the linker symbols, so there is no reason to run any of the rest of
    // this function unprotected first.
    if (paging_enforce_wx()) {
        klog_write("SaunaOS: kernel W^X applied (.text read-only+exec, everything else NX)\n");
    } else {
        klog_write(KLOG_WARN "SaunaOS: WARNING -- kernel W^X NOT applied; split table pool exhausted\n");
    }

    // The CPU's own half of the same idea, right beside it: SMEP stops
    // ring 0 executing a user page, SMAP stops it reading or writing
    // one. Both are absent on QEMU's default qemu64 model, so a boot
    // that reports neither is normal there rather than a failure --
    // `--cpu max` is what exercises them. See paging.h for the rule SMAP
    // imposes on every kernel access to user memory.
    int prot = paging_enable_smep_smap();
    klog_printf("SaunaOS: SMEP %s, SMAP %s\n",
                 (prot & PAGING_SMEP_ON) ? "on" : "unavailable",
                 (prot & PAGING_SMAP_ON) ? "on" : "unavailable");

    // The firmware's description tables, before any driver: nothing here
    // touches a device, and what it finds is what system_poweroff() and
    // system_reboot() need in order to stop this machine properly rather
    // than through the QEMU-shaped shortcuts they used to take. Needs
    // only boot.asm's identity map and the multiboot info block.
    acpi_init();

    // VIRTUAL PAGE 0 OUT OF THE MAP, so a ring-0 NULL dereference faults
    // instead of writing the real-mode IVT. After the RSDP search, its
    // last reader (the BDA's EBDA pointer); AML reaches it through
    // paging_low_alias(). Kept when the multiboot info lies in it.
    {
        uint64_t mb_lo = 0, mb_hi = 0;
        if (multiboot_get_info_range(&mb_lo, &mb_hi) && mb_lo < 0x1000)
            klog_write(KLOG_WARN "paging: the multiboot info is in page 0 -- left mapped\n");
        else if (!paging_unmap_kernel_page(0))
            klog_write(KLOG_WARN "paging: page 0 could not be unmapped\n");
    }

    // The frame allocator, HERE rather than beside the heap where it
    // used to sit, and the reason is the display block immediately
    // below: virtio-gpu's probe needs frames for its virtqueues and for
    // the framebuffer it is about to own, and every other card here
    // probes with nothing but port I/O. pmm_init() depends on the
    // multiboot memory map and the kernel's own symbols, both true
    // since the first instruction of kernel_main() -- it sat later
    // purely because nothing earlier had asked for a frame.
    early_fault_point("memory", "setting up memory");
    pmm_init();
    klog_write("SaunaOS: physical frame allocator initialized\n");
    // Page 0's alias, now that a page directory can be allocated and
    // while one core runs: it takes a device-arena slot (paging.h).
    paging_low_alias(0, 1);
    // The identity map over the RAM above 4 GiB, now that there are
    // frames for its page directories. Before any consumer of
    // PMM_ZONE_ANY -- the kernel heap is the first, in heap_init().
    {
        uint64_t hi = paging_extend_identity_map();
        if (hi) klog_printf("SaunaOS: identity map extended by %lu MiB above 4 GiB\n", hi >> 20);
    }
    // KASAN=1: real shadow behind every usable RAM range -- after the
    // identity map covers all of it, since the shadow frames are zeroed
    // through it -- then the globals' redzones. No-ops otherwise.
    kasan_init();
    kasan_run_constructors();

    // kmalloc()/kfree(): needs the frames, the identity map above 4 GiB
    // (PMM_ZONE_ANY) and, in a KASAN build, the shadow -- nothing else.
    heap_init();

    // Before any device driver: PCI enumeration is what a driver probes
    // against. AFTER THE HEAP, because the device table is allocated to
    // fit what the scan finds -- a fixed one dropped every device past
    // the 32nd without a word.
    pci_init();
    klog_write("SaunaOS: PCI bus enumerated\n");

    // Display drivers register, then probe -- specific cards first, the
    // generic GRUB framebuffer last as the fallback that always claims.
    // Must happen before vga_init(), which calls gfx_init() and needs a
    // surface to exist. They find their cards in pci_init()'s table.
    early_fault_point("display", "looking for the graphics card");
    virtio_gpu_display_register();
    vmsvga_register();
    // Intel integrated graphics: inherits the firmware's mode and adds a
    // cursor plane and the backlight; declines anything but a gen8 whose
    // live plane is GRUB's framebuffer. See intel_display.h.
    intel_display_register();
    nvidia_display_register();   // a GTX 900 card's firmware picture; its modes come once the clock runs
    // Between the cards that own specific hardware and the fallback:
    // bochs claims the ordinary `-vga std` adapter, but only when it can
    // set a BIGGER mode than GRUB negotiated -- otherwise it declines and
    // vesafb takes the same pixels with less machinery. See bochs.h.
    bochs_register();
    vesafb_register();
    display_probe();

    early_fault_point("console", "drawing to the screen");
    vga_init();
    // Mirror the kernel log to the screen for the rest of boot, the way
    // a real kernel shows its init sequence. Switched off again just
    // before apps_start() below -- and the console's scrollback (see
    // vga.h) keeps these lines readable with PageUp once the shell is
    // up, which is the whole point: they used to go past far too fast
    // to read and only existed on the serial line afterwards.
    klog_set_console_echo(1);
    vga_write("SaunaOS booting...\n");
    // The logo goes up NOW and the log collects behind it (splash.h);
    // a text boot gets it back once the target is known, below.
    splash_begin();

    early_fault_point("traps", "installing its fault handlers");
    gdt_init();
    klog_write("SaunaOS: GDT/TSS initialized\n");
    // The kernel lock, held from here on: the boot core is in the kernel
    // (bkl.h). After gdt_init(), since its depth lives behind GS.base.
    bkl_boot();

    idt_init();
    klog_write("SaunaOS: IDT/PIC/PIT initialized, interrupts enabled\n");

    // The Local APIC, in virtual wire mode so the 8259 keeps delivering
    // every legacy line. AFTER idt_init(), because the spurious vector
    // needs a gate before anything can be delivered to it, and before
    // any PCI driver looks for an MSI vector to claim. A machine with no
    // APIC, or one booted with `nomsi`, simply stays on the PIC.
    lapic_init();
    ioapic_init();   // every line moves off the 8259 here -- kernel/arch/x86_64/ioapic.c
    acpi_sci_init(); // ACPI mode and the power button's SCI, routed on whichever owns the lines

    // Monotonic time, on the PIT to begin with. Before anything wants a
    // timestamp and before cpu_info_init() below, which calibrates the
    // TSC against this clock and so cannot itself depend on a TSC-backed
    // one existing yet. The better source is registered after it.
    clocksource_init();
    // ...and straight onto the PM timer where there is one: it needs no
    // calibration, and unlike the PIT source it advances without the
    // tick -- which is what a tickless idle needs on a machine with no
    // invariant TSC. The TSC below still outranks it.
    clocksource_init_acpi_pm();
    // The clock page every process maps (abi/clock_abi.h), before the first.
    if (!vmm_clock_slot_init(clocksource_page_phys()))
        klog_printf(KLOG_ERR "vmm: no clock page -- ring 3 reads the time by syscall\n");

    // Before anything can reach ring 3. The kernel itself never uses FP
    // (see fpu.h on why it's ring-3-only), so nothing above this line
    // cares -- but a process starting without it would #UD on its first
    // SSE instruction.
    if (fpu_init()) {
        klog_write("SaunaOS: FPU/SSE enabled (ring-3 only, eager FXSAVE per switch)\n");
    } else {
        klog_write(KLOG_WARN "SaunaOS: WARNING -- no FXSR/SSE2 reported; ring-3 float unavailable\n");
    }

    // Calibrates RDTSC against the PM timer's nanoseconds in one 50 ms
    // window, or across PIT ticks (idt_init above) where there is none. Deliberately here and not on first use: see
    // cpuinfo.h, a lazy calibration inside a syscall can't ever finish.
    cpu_info_init();
    klog_write("SaunaOS: CPU identified, clock calibrated\n");

    // Now that a calibrated frequency exists, offer the TSC. It takes
    // over from the PIT source only if this CPU's TSC is INVARIANT --
    // see clocksource_tsc.c, where a varying-rate counter is refused
    // rather than installed with a calibration that quietly stops being
    // true.
    clocksource_init_tsc();

    // The tick moves to the LAPIC timer, if there is one. AFTER
    // lapic_init() for the obvious reason and after idt_init() for a
    // less obvious one: without a PM timer or TSC clock, calibrating it
    // counts coarse_ticks(), which needs the PIT ticking and interrupts
    // on. A machine
    // with no APIC, or one booted with `nomsi`, keeps the PIT's tick and
    // nothing here fails.
    clockevent_init_lapic();

    // The other cores, started and PARKED (docs/design/smp-design.md, stage 3):
    // after the LAPIC (IPIs), cpu_info (the INIT delay depends on the
    // CPU) and a clocksource that times microseconds; after the display
    // too, so the PAT and MTRRs each core copies include the
    // framebuffer's write-combining. Nothing runs on them yet.
    smp_init();

    // The wall clock, seeded from the RTC and carried by the clocksource
    // just chosen (api/ktime.h). After clocksource_init_tsc() so the
    // anchor is taken on the source the machine will actually use --
    // clocksource_now_ns() stays monotonic across a switch, so this is
    // tidiness rather than correctness, but an anchor and its clock
    // having the same origin is one less thing to reason about.
    ktime_init();

    // Entropy (Milestone 2, docs/roadmap/roadmap.md). Has to be after
    // cpu_info_init() -- it asks CPUID for RDSEED/RDRAND through
    // cpu_info -- and after idt_init(), because with neither
    // instruction it falls back to timing jitter measured against the
    // PIT, which has to be ticking.
    krandom_init();

    // ...and immediately: a random stack canary. This call must stay
    // HERE, a statement in kernel_main() itself rather than tucked
    // inside a helper -- changing __stack_chk_guard while any
    // instrumented frame is live makes that frame panic on return, and
    // kernel_main()'s own frame is the only one that can be live at
    // this point (it never returns). See kernel/lib/stack_protector.c.
    stack_guard_randomize();

    // The console terminal (kernel/tty.h). BEFORE any input source
    // registers, because the first keystroke goes through tty0's line
    // discipline and a terminal that does not exist yet would drop it.
    // Needs nothing itself -- no heap, no scheduler -- which is what
    // lets it sit this early.
    tty_init();

    // The input devices declare themselves to the input core. After
    // idt_init(), because the PS/2 pair is serviced by its own IRQs and
    // registering a device the machine cannot yet interrupt on would
    // advertise something that does not work yet.
    i8042_register_sources();

    // Before serial_irq_init(): claiming COM2 for the debugger must happen
    // before its IRQ is wired for the debug console. `kdebug=ttySN,wait`
    // stops right here until a debugger attaches.
    kdebug_init();
    serial_irq_init(); // COM1 RX -- see serial.c for why this can't run inside serial_init() itself
    // Which port the debug console uses, if any, is debug_console_init()'s
    // line: it is opt-in, and `debugcon=ttyS0` can move it.
    klog_printf("SaunaOS: serial RX enabled -- COM1%s\n",
                serial_dbg_separate() ? " and COM2" : "");


    // Everything from here that is "run after X" is an INITCALL
    // (kernel/include/kernel/initcall.h): declared at file scope beside
    // its own init(), walked here a level at a time. The levels are the
    // order; the comments that used to sit on each call are on the
    // level definitions and beside the calls that own them.
    initcalls_run(INIT_CORE);   // the class cores that own a table (net)
    initcalls_run(INIT_BUS);    // pci_bind() probes every PCI driver -- after heap_init(): a virtqueue is contiguous frames
    initcalls_run(INIT_SETTLE); // what the probes left for after them: USB's port scans

    klog_write("SaunaOS: kernel heap initialized\n");

    // No self-tests run here any more. pmm/heap/json/tfs each used to be
    // checked on every single boot -- see kernel/include/kernel/ktest.h
    // for why that stopped being a good idea and `ktest` for how to run
    // them now.


    // /etc and /tmp used to be created here, right after this call.
    // They are made by fs_init() itself now, because a mount also
    // happens when `fsformat` reformats a live disk and that path
    // skipped this line entirely -- see vfs.c's ensure_layout().
    initcalls_run(INIT_FS);
    // Before INIT_CONFIG reads /etc and long before init is spawned:
    // nothing may have a staged library mapped while it is swapped in.
    fs_apply_pending_replacements();
    // /bin binaries (e.g. lspci) are no longer bootstrap-installed here
    // at boot time -- tools/build/tfs3_writer.py seeds them into disk.img at
    // BUILD time now (see the Makefile's `seed` step), so by the time
    // SaunaOS actually boots they're already on disk. See
    // docs/decisions.md for why this replaced the old GRUB-module/
    // BIN_BOOTSTRAP-table approach.
    initcalls_run(INIT_CONFIG); // /etc readers: timezone, font, cursor, mouse, volume, keyboard, boot target
    vga_reflow(); // apply it to the console's cell layout (no-op if nothing was persisted)
    // Announce those four to the settings registry, AFTER their own
    // init(), because a setting registered before the /etc reader that
    // backs it would answer from nothing.
    // The FACT registry, before settings_init() only because a setting
    // may later want to read one. Each subsystem announces its own
    // providers; the core registers the registry's self-description.
    initcalls_run(INIT_QUERY);  // SYS_QUERY providers, each announced by its own subsystem
    settings_init();

    // One-shot boot-time CMOS/RTC readout, logged for the same reason a
    // real kernel's dmesg has an "rtc_cmos ...: setting system clock"
    // line -- proves the hardware clock is readable and shows what it
    // says at boot. Deliberately NOT logged from rtc_read() itself
    // (timer.c) -- that function is called continuously by the taskbar
    // clock reads it every time it redraws, so logging there would
    // flood the ring buffer; this is the one call site that only ever
    // runs once. Raw rtc_read() rather than the software clock: this is
    // "what the hardware says", which is what a real kernel's own RTC
    // probe logs.
    struct rtc_time boot_time;
    rtc_read(&boot_time);
    klog_write("rtc: hardware clock reads ");
    klog_write_dec(boot_time.year); // already a full 4-digit year -- see rtc_read()'s "2000 + year" in timer.c
    klog_write("-");
    klog_write_dec2(boot_time.month);
    klog_write("-");
    klog_write_dec2(boot_time.day);
    klog_write(" ");
    klog_write_dec2(boot_time.hour);
    klog_write(":");
    klog_write_dec2(boot_time.minute);
    klog_write(":");
    klog_write_dec2(boot_time.second);
    klog_write(" UTC\n");

    scheduler_init();
    klog_write("SaunaOS: scheduler initialized (continuously armed; see `schedtest`)\n");

    // AFTER paging_enforce_wx() above, which rewrites every PDE and
    // would put the huge pages back over these. A kernel stack that
    // overflows now faults on its guard page instead of silently
    // overwriting the next slot's saved trapframe -- which is exactly
    // what it used to do, presenting as a #GP on iretq in an innocent
    // process. See sched_internal.h's PROC_KSTACK_SIZE comment.
    scheduler_guard_pages_init();
    // The legacy blocking loader has its own kernel stack and therefore
    // its own guard page. `run` and `config set` from the physical
    // shell use THAT one, so leaving it unguarded left the overflow
    // reachable from the likeliest place to type the command.
    if (!process_guard_page_init()) {
        klog_write(KLOG_WARN "SaunaOS: WARNING -- the legacy loader's kernel stack has no "
                   "guard page (split table pool exhausted)\n");
    }

    // Demand paging for ring-3 heaps, BEFORE anything is spawned: with
    // no handler registered, the first heap page a process touches is
    // an ordinary fatal fault.
    uheap_fault_init();

    debug_console_init(); // serial debug console (COM1) -- see docs/decisions.md; polled from keyboard_getchar()'s and wm_run()'s idle-wait loops

    klog_printf("SaunaOS: boot target '%s'%s\n", target_get(),
                target_overridden() ? " (from the kernel command line)" : "");
    // A text or rescue target has no desktop to take the splash over:
    // the log and the shell are the screen (the persisted target is
    // only known now; the command line's was checked at the start).
    if (k_strcmp(target_get(), "graphical")) splash_end(1);

    // init, pid 1 -- spawned HERE, before anything else can take a
    // slot, because pids are handed out in order from 1. Nothing enforces
    // that init is pid 1; being first is what makes it so, which is also
    // how Linux does it.
    //
    // AFTER debug_console_init(), and that ordering is load-bearing now
    // that init starts the desktop itself (docs/design/init-design.md stage 2):
    // spawning first meant the desktop was loading its font, cursor
    // theme and nine desktop entries off the disk while the console was
    // still coming up, and `tools/tests/gate/ktest_run.py` timed out waiting for
    // the prompt on the first boot after a rebuild. The console owns no
    // process slot, so moving it ahead cannot cost init pid 1.
    //
    // A boot without it is survivable and deliberately quiet about
    // everything except the warning: scheduler_init_pid() stays 0, so
    // orphans are left parentless exactly as they were before init
    // existed, and slot 0 is an ordinary process again.
    {
        int init_pid = scheduler_spawn(INIT_PATH, 0);
        if (init_pid > 0) {
            scheduler_set_init_pid(init_pid);
            klog_printf("SaunaOS: init started as pid %d (" INIT_PATH ")\n",
                        init_pid);
            splash_stage_services();
        } else {
            const char *why = boot_init_problem();
            g_init_refused = !why;
            klog_printf(KLOG_ERR "SaunaOS: ERROR -- could not spawn " INIT_PATH
                        " (%s); orphaned processes will hold their slots\n",
                        why ? why : "the loader refused it -- see the lines above");
            splash_end(1);   // nothing will claim the screen: the shell's advice is under the logo
        }
    }

    // AFTER init, which must be pid 1: a kernel thread takes a slot too.
    fs_threads_start();
    acpi_uacpi_start();   // kacpid loads the AML namespace unless acpi=noaml (docs/design/aml-design.md, 4a)
    vt_start();   // Ctrl+Alt+F1..F4's switch is a kernel thread's work
    initcalls_run(INIT_THREADS); // drivers' own kernel threads (virtio-balloon's worker)
    smp_start_scheduling();   // smp=run: the other cores take processes from here
    kcsan_start();   // KCSAN=1: nothing to race before this

    // Boot is over; stop putting kernel log lines on top of whatever the
    // shell or the GUI draws. `dmesg`, the serial port and the console's
    // own scrollback all still have them.
    klog_set_console_echo(0);

    apps_start();

    for (;;) __asm__ volatile ("hlt");
}
