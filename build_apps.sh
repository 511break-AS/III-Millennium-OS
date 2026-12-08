#!/bin/bash
# Third-Millennium Operating System - compila la libreria, le app e il desktop
# Copyright (C) 2026  Alberto Sanfelice
#
# Si ferma al primo errore: altrimenti un'app si collegherebbe con un pezzo
# di libreria vecchio senza che nessuno se ne accorga.
# Non scrive su disk.img: per installare, e2cp (vedi CLAUDE.md).
set -e
cd "$(dirname "$0")"

CC=i686-elf-gcc
F="-m32 -ffreestanding -fno-pie -fno-pic -nostdlib -fno-strict-aliasing"
# Everything optimized (24-11-2026: before, the library, the desktop and the
# apps were -O0, and drawing a frame took 2-3 times longer).
# -fno-strict-aliasing as for the kernel: pixels and surface headers are
# read with more than one type.
O=-O2

# La libreria. gui_surface.c disegna la finestra dell'app nella sua superficie
# con gfx.c, che in user space ha il backbuffer come puntatore.
$CC $F $O -c antem_libc/stdio.c  -o stdio.o
$CC $F $O -c antem_libc/stdlib.c -o stdlib.o
$CC $F $O -c antem_libc/string.c -o string.o
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c antem_libc/gui_surface.c -o gui_surface.o
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c antem_libc/gui_dialog.c -o gui_dialog.o
$CC $F $O -I./antem_libc -c antem_libc/svg.c -o svg.o
$CC $F $O -I./antem_libc -c antem_libc/image.c -o image.o
$CC $F $O -I./antem_libc -c antem_libc/jpeg.c -o jpeg.o
$CC $F $O -I./antem_libc -c antem_libc/ai.c -o ai.o         # libai: neural networks, NEAT
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -c gfx.c -o gfx_app.o
LIB="stdio.o stdlib.o string.o gui_surface.o gui_dialog.o svg.o image.o jpeg.o ai.o gfx_app.o"

# Le app: header_gui.bin per quelle con la finestra, header.bin per quelle
# da terminale
for a in calculator note player progress robot controls images bench app screen_test window_test; do
    h=header_gui.bin
    case $a in app|screen_test|window_test) h=header.bin;; esac
    $CC $F $O -I./antem_libc -c $a.c -o $a.o
    i686-elf-ld -T app_linker.ld $a.o $LIB -o $a.bin
    cat $h $a.bin > $a.edxi
done

# Hello, a window that smiles (06-12-2026): Hello.edxi, so it is called Hello
$CC $F $O -I./antem_libc -c hello.c -o hello.o
i686-elf-ld -T app_linker.ld hello.o $LIB -o Hello.bin
cat header_gui.bin Hello.bin > Hello.edxi

# ID3, the IDE: its file is ID3.edxi, so the window and the Main menu say
# ID3 (the title is the file's name)
$CC $F $O -I./antem_libc -c id3.c -o id3.o
i686-elf-ld -T app_linker.ld id3.o $LIB -o ID3.bin
cat header_gui.bin ID3.bin > ID3.edxi

# Tanks, the demonstration of libai: it draws with gfx.c into its own
# pixels (-DGFX_BACKBUFFER_PTR -I.); tanks_sim.h and tanks_draw.h are its
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c tanks.c -o tanks.o
i686-elf-ld -T app_linker.ld tanks.o $LIB -o tanks.bin
cat header_gui.bin tanks.bin > tanks.edxi

# TanksRT, the same tanks with rtNEAT: sixteen on one field, two teams
# evolving while they fight (tanksrt_sim.h, tanksrt_draw.h, and Tanks' files).
# Built as TanksRT.edxi, as ID3: title and Main menu say TanksRT
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c tanksrt.c -o tanksrt.o
i686-elf-ld -T app_linker.ld tanksrt.o $LIB -o tanksrt.bin
cat header_gui.bin tanksrt.bin > TanksRT.edxi     # the title is the file's name
# Meadow, an ecosystem with rtNEAT: grass, grazers and hunters, each kind
# evolving while it lives (meadow_sim.h, meadow_draw.h, and Tanks' drawing).
# Built as Meadow.edxi: title and Main menu say Meadow
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c meadow.c -o meadow.o
i686-elf-ld -T app_linker.ld meadow.o $LIB -o meadow.bin
cat header_gui.bin meadow.bin > Meadow.edxi       # the title is the file's name

# Il terminale, la shell e i comandi (terminale come su Linux). Il terminale
# disegna da se' con gfx.c, come il desktop. Vanno in /system/sys_apps e in
# /system/sys_apps/commands.
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c terminal.c -o terminal.o
i686-elf-ld -T app_linker.ld terminal.o $LIB -o terminal.bin
cat header.bin terminal.bin > terminal.edxi
$CC $F $O -I./antem_libc -c shell.c -o shell.o
i686-elf-ld -T app_linker.ld shell.o $LIB -o shell.bin
cat header.bin shell.bin > shell.edxi
for c in commands/*.c; do
    n=${c%.c}
    $CC $F $O -I./antem_libc -c $c -o $n.o
    i686-elf-ld -T app_linker.ld $n.o $LIB -o $n.bin
    cat header.bin $n.bin > $n.edxi
done

# The system apps with a window, in /system/sys_apps: info (the Info
# button), settings and install (the Settings and Install items of the Main menu), files (File Manager)
# (-DGFX_BACKBUFFER_PTR and -I.: settings draws with gfx.c too)
for a in info settings install files; do
    $CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c $a.c -o $a.o
    i686-elf-ld -T app_linker.ld $a.o $LIB -o $a.bin
    cat header_gui.bin $a.bin > $a.edxi
done

# Il desktop come app
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c de.c -o de.o
$CC $F $O -DGFX_BACKBUFFER_PTR -I. -c marble.c -o marble.o      # the marble shelf
i686-elf-ld -T app_linker.ld de.o marble.o $LIB -o de.bin
cat header.bin de.bin > de.edxi

echo "Built: library, apps, de.edxi, terminal, shell, commands"
