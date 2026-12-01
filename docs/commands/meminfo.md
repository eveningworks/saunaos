# meminfo

**a `/bin` program.**

**Category:** System information

## Synopsis

    meminfo [--map | --audit | --list | --images]

## Description

The memory map, the physical frame allocator and the kernel heap. Reads through the FACT registry (`SYS_QUERY`), so it and `/bin/meminfo` are one reader and cannot report different numbers.

On a machine with more than 4 GiB the frame section adds two rows. `above 4 GiB` is how much of `total`/`free` lies up there; every CPU-only allocation prefers it, so a busy machine's free count in that row is the one that moves. `DMA32 reserve` is the floor an allocation that could go anywhere will not drive the low zone below, printed beside what is actually left there -- the pair answers "is a driver about to be refused?", which is a different question from "is the machine out of memory?". A caller that specifically needs a low frame ignores the floor; see `api/pmm.h`. `config set kernel.dma32_reserve_kb <KiB>` changes it until the next restart, and `auto` puts the boot value back.

`user reserve` is what a user page may not take (`api/pmm.h`, Linux's min watermark): once a heap, stack or mmap page would dip below it, the page fault goes to the OOM killer (`kernel/include/kernel/oom.h`), which ends the process holding the most memory -- never init, a kernel thread or the compositor -- and retries. `reached` counts the user allocations refused at the floor since boot, and `out-of-memory kills` the processes the killer ended; `dmesg` names each one (`oom: out of memory -- ended pid N ...`). `kernel.oom_kill_allocating_task on` ends the process that faulted instead. Before choosing anything it asks one reclaimer for memory -- a hypervisor's balloon with `deflate-on-oom` -- and ends nothing while that gives some back. `kernel.min_free_kb` sets the reserve until the next restart (`auto` = the boot value).

`Disk cache` is the block layer's read cache (`docs/design/pagecache-design.md`, "Stage 1b"): how much it holds against its budget (`storage.disk_cache`, automatic by default), and how many disk reads since boot it answered from memory. Its pages are part of `kernel` below. `off (nodiskcache)` means the boot word turned it off.

`In use, by kind` splits `used` into four rows that sum to it, the ones Task Manager draws (`base/umemcomp.h`): `apps` is every process's private memory (a copy-on-write page divided between the processes sharing it), `shared` every shared-memory object counted once (window buffers), `graphics` the RAM held for the screen (extra scanouts, a cursor image, the console's back buffer -- not VRAM or the firmware's stolen memory), and `kernel` the remainder: heap, page tables, the kernel image, drivers' rings and the disk and library caches. Kernel is computed, not counted, so it absorbs anything the other three miss.

`Image cache` is the system image cache (`kernel/mm/imgcache.c`): one frame per page of a file under `/bin`, `/lib`, `/tests` or `/usr/share/fonts` that some process has mapped, however many processes map it -- a program's code and read-only data, and a library's, are held once and lent to every instance. It is part of `kernel` above and is never given back while the file is unchanged; it grows to fit what has been run. `not shared` counts pages that should have been lent and were not (no memory for the cache's entry, or the file changed while it was read) -- those processes got a private copy instead, and `dmesg` names the first few (`imgcache: ... not shared`). `replaced files`, shown only when there are any, is memory still held for files that were rewritten while running, until the next restart.

`Returned to the host`, shown when a hypervisor's balloon takes free memory back (virtio-balloon's free page reporting, `kernel/include/kernel/page_report.h`): `now` is what the host holds at this moment -- a part of `free`, in whole 2 MiB blocks, given back to SaunaOS the moment something allocates from one -- and `since boot` every byte ever reported, a block counted again each time it comes back free. `(reporting stopped)` means the device stopped answering. `lent`, shown while memory is lent or once some was taken back under pressure (the host asked for a size with QMP `balloon`, its balloon's inflate), is memory handed to it on request: `out of the total` -- `total` above already excludes it, as Linux counts it -- or, when the host allows it back under pressure (`deflate-on-oom`), `counted as used`, with a `lent:` row under `In use, by kind`. `taken back under pressure` is what the OOM path got back from it before choosing anything to end. Task Manager's Memory page shows `now` as `Returned to host` and `lent` as `Lent to host`. The same numbers are `config get mem.host.held`, `mem.host.reported`, `mem.host.report_on`, `mem.host.lent`, `mem.host.lent_in_total` and `mem.host.lent_oom`.

`--images` lists the cache file by file: the memory held for each and its `not shared` count. The same numbers are `config get mem.imgcache.frames`, `mem.imgcache.files`, `mem.imgcache.fallbacks` and `mem.imgcache.unhooked`.
