#ifndef KERNEL_DEV_CLAIM_H
#define KERNEL_DEV_CLAIM_H

#include <stdint.h>

// WHICH PROCESS HAS TAKEN A PCI DEVICE -- docs/design/umdf-design.md stage 2,
// and the other half of pci_driver.h's binding: that says which ring-0
// driver was handed a device, this says which ring-3 process holds it
// instead. Both live in the bus's record of the device
// (pci_internal.h's struct pci_bus_state), addressed by its index.
//
// The claim is DEVICE state rather than process state, which is why it
// lives beside the binding and not in an fd. The fd is what vfio-pci
// uses and it remains the exit if a claim ever has to be passed between
// processes -- see docs/decisions.md.
//
// A CLAIM IS NOT CONTAINMENT. The kernel's identity map still covers a
// BAR below 4 GiB, and without an IOMMU a claimed card can be pointed
// at any physical page. What a claim buys is that exactly one driver
// programs a register file, and that a crash takes a process rather
// than the machine.

// One device's claim. OCCUPANCY IS THE PML4, NOT THE PID: the kernel
// context has no pid and a KTEST claims from it, so a pid of 0 is a
// legitimate holder.
struct dev_claim {
    uint64_t pml4;
    int pid;
    // The DMA buffer, if this holder asked for one. It belongs to the
    // CLAIM: a borrowed mapping of it dies with the address space, and
    // these frames are freed by dev_claim.c, after bus mastering is off.
    uint64_t dma_phys;
    uint64_t dma_pages;
    uint64_t dma_base;   // where the holder has it mapped, 0 if nowhere
};

// Takes the claim for `pml4`, releasing any ring-0 driver first.
// Re-claiming by the same address space is idempotent.
//   -EINVAL  no such device
//   -EPERM   `pml4` is 0 -- the caller has no address space
//   -EBUSY   another address space holds it
//   -ENOTSUP a ring-0 driver is bound and has no remove()
int dev_claim_take(int index, uint64_t pml4, int pid);

// Drops it. With `rebind`, the bus re-probes the device so its ring-0
// driver takes it back; without, the device stays unbound -- vfio-pci's
// behaviour, and what lets a supervised driver restart and re-claim.
//   -EINVAL  no such device
//   -EACCES  `pml4` does not hold it
int dev_claim_drop(int index, uint64_t pml4, int rebind);

// 0 when this address space does not hold the device: -EACCES when
// nobody does, -EBUSY when somebody else does. What dev_bar_check()
// asks, so every grant inherits it.
int dev_claim_check(int index, uint64_t pml4);

// The holder's pid, or 0. `lspci`'s column.
int dev_claim_holder_pid(int index);

// A pinned, physically contiguous, DMA32 buffer for the device the
// caller holds -- SYS_DEV_DMA_ALLOC. It also ENABLES BUS MASTERING,
// which is the whole reason it is a separate grant: a claimed device
// with only its registers mapped cannot reach memory.
//
// The frames belong to the CLAIM, not to the address space, so a
// borrowed mapping of them may die with the process while the kernel
// still clears bus mastering before handing them back to the allocator.
//   -EINVAL  no such device, or `pages` is 0 or over DEV_DMA_MAX_BYTES
//   -EACCES  `pml4` does not hold the device
//   -EBUSY   it already has a buffer
//   -ENOMEM  no contiguous run that long
//
// `base` is where the caller is about to map it: the claim remembers it
// so a release can take the MAPPING down before the frames go back.
int dev_claim_dma_take(int index, uint64_t pml4, uint64_t pages, uint64_t base,
                       uint64_t *phys_out);

// Gives that buffer back and lowers bus mastering, without dropping the
// claim itself -- the unwind for a grant that failed after the frames
// were taken, since they belong to the claim and no mapping teardown
// would reach them.
int dev_claim_dma_drop(int index, uint64_t pml4);

// Route the device's interrupt to its holder's WAKEWORD -- stage 4 of
// docs/design/umdf-design.md. The ring-0 stub masks the line and bumps the
// word; the holder services the device and calls the ack, which is
// what unmasks it. See abi/syscall_abi.h on why the mask is not
// optional for a level-triggered line.
int dev_claim_irq_enable(int index, uint64_t pml4);

// Unmask, and answer how many interrupts arrived since the last ack --
// which is how a driver sharing one wakeword between sources knows
// this device fired. Negative is an errno.
int dev_claim_irq_ack(int index, uint64_t pml4);

// Every claim an address space holds, dropped without a rebind. Called
// from release_process_state() -- a claim is one more thing keyed to a
// dying address space that no mapping teardown would reach.
void dev_claim_space_gone(uint64_t pml4);

#endif
