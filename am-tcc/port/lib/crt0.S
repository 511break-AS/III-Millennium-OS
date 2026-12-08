/* Third-Millennium OS - the first bytes of a program made by tcc.
   tcc puts this object's .text first, at 0x40000010 (where the kernel
   starts a program); it jumps to antem_libc's _start, which gcc's apps
   find there through app_linker.ld (its .entry section) */
    .text
    .globl __tcc_entry
__tcc_entry:
    jmp _start
