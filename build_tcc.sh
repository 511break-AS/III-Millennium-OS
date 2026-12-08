#!/bin/bash
# Third-Millennium Operating System - builds tcc for the system
# Copyright (C) 2026  Alberto Sanfelice
#
# Makes, in tcc_out/ (copied by install_tcc.sh into a disk image):
#   tcc.edxi       the compiler, a terminal command (am-tcc + its own C
#                  library am-tcc/port, not antem_libc)
#   lib/crt0.o     the first bytes of every program tcc makes
#   lib/libtcc1.a  64-bit divisions and conversions, for those programs
#   lib/libantem.a the system's library (antem_libc), for those programs
#   lib/include/   tcc's own headers (stdarg.h, stddef.h, float.h...)
# Run ./build_apps.sh first: libantem.a is made from its objects.
set -e
cd "$(dirname "$0")"

CC=i686-elf-gcc
F="-m32 -ffreestanding -fno-pie -fno-pic -nostdlib -fno-strict-aliasing -O2"
O=tcc_out
rm -rf $O
mkdir -p $O/lib/include

# The compiler. libtcc1.c is linked into it too: tcc itself does 64-bit
# arithmetic (constants, long long), and gcc calls __udivdi3 & co. for it.
# -w: tcc's sources are old C, with many warnings that do not matter here
$CC $F -w -Iam-tcc/port/include -Iam-tcc -c am-tcc/antem_tcc.c -o $O/tcc_main.o
$CC $F -Wall -Iam-tcc/port/include -c am-tcc/port/port.c -o $O/port.o
$CC $F -w -c am-tcc/lib/libtcc1.c -o $O/libtcc1.o
i686-elf-ld -T app_linker.ld $O/port.o $O/tcc_main.o $O/libtcc1.o -o $O/tcc.bin
cat header.bin $O/tcc.bin > $O/tcc.edxi

# What the programs made by tcc are linked with
$CC -m32 -c am-tcc/port/lib/crt0.S -o $O/lib/crt0.o
i686-elf-ar rcs $O/lib/libtcc1.a $O/libtcc1.o
i686-elf-ar rcs $O/lib/libantem.a stdio.o stdlib.o string.o gui_surface.o gui_dialog.o svg.o image.o jpeg.o ai.o gfx_app.o
cp am-tcc/include/*.h am-tcc/port/lib/include/*.h $O/lib/include/

echo "Built: $O/tcc.edxi ($(stat -f %z $O/tcc.edxi) bytes) and $O/lib"
