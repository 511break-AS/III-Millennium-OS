/* Third-Millennium Operating System - where the other processors start */
/* Copyright (C) 2026  Alberto Sanfelice */
/* GPL v2 license (see LICENSE.TXT) */

/* A processor woken with a start-up IPI (see smp.c) begins in real mode,
   16 bits, at the start of the page the IPI names: smp.c copies this code
   to 0x8000 (page 8) and fills in the four numbers at the end. From there
   it loads the kernel's GDT, goes to protected mode, turns paging on with
   the kernel's page directory and jumps to ap_main on its own stack.
   Every address here is computed as an offset from the copy at 0x8000,
   since the code runs there and not where the linker put it. */

.set BASE, 0x8000

.section .rodata
.global smp_tramp_start, smp_tramp_end
.code16
smp_tramp_start:
    cli
    cld
    xor %ax, %ax
    mov %ax, %ds
    /* The kernel's GDT: its 6-byte pointer is in the parameters below */
    lgdtl BASE + (tramp_gdtr - smp_tramp_start)
    mov %cr0, %eax
    or $1, %eax                        /* protected mode */
    mov %eax, %cr0
    ljmpl $0x08, $(BASE + (tramp_32 - smp_tramp_start))

.code32
tramp_32:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    /* 4 MB pages (PSE), as the kernel's map uses, then paging */
    mov %cr4, %eax
    or $0x10, %eax
    mov %eax, %cr4
    mov BASE + (tramp_cr3 - smp_tramp_start), %eax
    mov %eax, %cr3
    mov %cr0, %eax
    or $0x80000000, %eax
    mov %eax, %cr0
    mov BASE + (tramp_stack - smp_tramp_start), %esp
    mov BASE + (tramp_entry - smp_tramp_start), %eax
    call *%eax
1:  cli                                /* ap_main does not return */
    hlt
    jmp 1b

/* The parameters, written by smp.c before each start-up */
.align 4
.global smp_tramp_cr3, smp_tramp_stack, smp_tramp_entry, smp_tramp_gdtr
smp_tramp_cr3:
tramp_cr3:   .long 0
smp_tramp_stack:
tramp_stack: .long 0
smp_tramp_entry:
tramp_entry: .long 0
smp_tramp_gdtr:
tramp_gdtr:  .word 0
             .long 0
smp_tramp_end:
