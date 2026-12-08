/* Ante-Millennium Operating System */
/* Copyright (C) 2026  Alberto Sanfelice */

/* This program is free software; you can redistribute it and/or */
/* modify it under the terms of the GNU General Public License */
/* as published by the Free Software Foundation; version 2 */
/* of the License. */

/* This program is distributed in the hope that it will be useful, */
/* but WITHOUT ANY WARRANTY; without even the implied warranty of */
/* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the */
/* GNU General Public License for more details. */

/* You should have received a copy of the GNU General Public License */
/*  along with this program; if not, see */
/* <https://www.gnu.org/licenses/>. */


/* app_linker.ld - SOLO PER LE APP USER-SPACE */
OUTPUT_FORMAT("binary")
ENTRY(_start) /* Diciamo al linker che l'avvio ufficiale è _start */
SECTIONS
{
    /* L'indirizzo base è 0x40000000 + 16 byte (0x10) di Header EDXI */
    . = 0x40000010;
    
    /* 1. Questa sezione sarà SEMPRE il primo byte del file */
    .entry : { *(.entry) }
    
    /* 2. Tutto il resto del codice dell'App */
    .text : { *(.text) }
    
    .rodata : { *(.rodata) *(.rodata.*) }
    
    .data : { *(.data) }
    .bss : { *(.bss) *(COMMON) }

    /* Fine del programma, variabili statiche comprese: l'heap di
       antem_libc (malloc) parte dalla pagina successiva */
    _end = .;
}