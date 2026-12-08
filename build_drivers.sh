#!/bin/bash
# Third-Millennium Operating System - builds the drivers (*.drv)
# Copyright (C) 2026  Alberto Sanfelice
#
# Flat binaries linked with driver.ld (its three rules: no relocations by
# hand, no statically initialized pointers, _start as the first byte).
# The video drivers (drivers/video/*.c, one per family of cards) go into
# /system/drivers/video, where the kernel looks for them at boot; the others
# (ac97, rtl8139) into /system/drivers. Stops at the first error.
# Does not write disk.img: to install, e2cp (see CLAUDE.md).
set -e
cd "$(dirname "$0")"
F="-m32 -O2 -fPIE -ffreestanding -fno-stack-protector -fno-asynchronous-unwind-tables -ffunction-sections -nostdlib"
build() {   # source -> .drv next to it
    local src=$1 base=${1%.c}
    i686-elf-gcc $F -c "$src" -o "$base.o"
    i686-elf-ld -m elf_i386 -T driver.ld -o "$base.elf" "$base.o"
    i686-elf-objcopy -O binary "$base.elf" "$base.drv"
    # _start must be the first byte: the kernel jumps there
    local first=$(i686-elf-nm "$base.elf" | awk '$3 == "_start" {print $1}')
    if [ "$first" != "00000000" ]; then echo "$src: _start is not at the start ($first)"; exit 1; fi
}
for d in drivers/video/*.c; do build "$d"; done
build ac97.c
build rtl8139.c
echo "Built: drivers/video/*.drv, ac97.drv, rtl8139.drv"
