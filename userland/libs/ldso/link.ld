/* /lib/ld-toy.so, linked at 0 and loaded wherever the kernel drew
   (sched_fork.c). NOTHING IN IT MAY NEED RELOCATING: nobody would do it --
   the kernel applies none and this program relocates only others -- so the
   ASSERT below is what stands between an initialised pointer and a jump to
   a low address in every dynamic program (docs/decisions/kernel-memory.md).
   Same three-segment W^X shape as userland/libs/rt/link.ld, minus TLS --
   this program has no __thread state, which is the point of its
   freestanding syscall stubs. */
ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0;

    .text : { *(.text .text.*) } :text
    . = ALIGN(4096);
    .rodata : { *(.rodata*) } :rodata
    .rela.dyn : { *(.rela .rela.*) } :rodata
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss : { *(COMMON) *(.bss .bss.*) } :data

    /* What -pie adds for a loader of its own, which this has none of: the
       kernel reads the whole file at every dynamic program's start. */
    /DISCARD/ : { *(.dynsym) *(.dynstr) *(.hash) *(.gnu.hash) *(.dynamic) *(.interp) }
}
ASSERT(SIZEOF(.rela.dyn) == 0, "ld-toy.so needs a relocation: a static pointer, or a table of them the compiler made (readelf -r shows which)")
