/* Third-Millennium OS - Script del linker per i driver in formato piatto.
 *
 * Tre compiti:
 * 1. _start in testa al file: il kernel salta al primo byte del driver.
 *    Richiede -ffunction-sections, che mette _start in .text._start.
 * 2. Le variabili a zero (.bss) DENTRO il file. In un binario piatto la .bss
 *    normalmente non viene scritta: il kernel allocherebbe solo la dimensione
 *    del file, e quelle variabili finirebbero oltre il blocco allocato.
 * 3. Via tutto cio' che non serve a eseguire: commenti, note, tabelle di
 *    srotolamento delle eccezioni.
 */
ENTRY(_start)
SECTIONS {
    . = 0;
    .text   : { *(.text._start) *(.text*) }
    .rodata : { *(.rodata*) }
    .got    : { *(.got*) *(.got.plt*) }
    .data   : { *(.data*) *(.bss*) *(COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
