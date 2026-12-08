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

ENTRY(_start)

SECTIONS
{
    /* Inizia a 1 Megabyte */
    . = 1M;

    /* Mettiamo la firma Multiboot primissima cosa, sennò il PC non la trova */
    .text BLOCK(4K) : ALIGN(4K)
    {
        *(.multiboot)
        *(.text)
    }

    .rodata BLOCK(4K) : ALIGN(4K)
    {
        *(.rodata)
    }

    .data BLOCK(4K) : ALIGN(4K)
    {
        *(.data)
    }

    .bss BLOCK(4K) : ALIGN(4K)
    {
        *(COMMON)
        *(.bss)
    }

    /* Fine del kernel, BSS inclusa: serve al codice per sapere
       fino a dove arriva la RAM occupata dal sistema. */
    kernel_end = .;
}