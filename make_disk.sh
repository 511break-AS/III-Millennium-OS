#!/bin/bash
# Third-Millennium Operating System - makes the system's disk from nothing
# Copyright (C) 2026  Alberto Sanfelice
#
#   ./make_disk.sh [--force] [IMAGE]      (default: disk.img)
#
# A new ext2 volume (50 MB, 1 KB blocks, as the kernel's driver and GRUB
# expect it), with every folder the system uses, filled from the sources'
# build: the apps and system apps with their icons (install_apps.sh), the
# commands, the desktop and the shell's profile, the drivers, the system's
# icons, wallpapers, theme, configuration and manual, and tcc with the C
# library's sources and headers (install_tcc.sh). Then ./iso.sh makes the
# bootable os.iso from it.
#
# Build first:  make && ./build_drivers.sh && ./build_apps.sh && ./build_tcc.sh
# Needs e2fsprogs and e2tools (brew install e2fsprogs e2tools).
# An existing IMAGE is not overwritten without --force.
set -e
cd "$(dirname "$0")"
export PATH="$(brew --prefix e2fsprogs 2>/dev/null)/sbin:$PATH"

FORCE=0
if [ "$1" = "--force" ]; then FORCE=1; shift; fi
IMG=${1:-disk.img}

if [ -e "$IMG" ] && [ $FORCE = 0 ]; then
    echo "$IMG exists: ./make_disk.sh --force $IMG to make it again (everything on it is lost)"
    exit 1
fi
if pgrep -f "qemu-system.*$(basename "$IMG")" > /dev/null; then
    echo "A QEMU is running on $IMG: stop it first"; exit 1
fi
for f in de.edxi terminal.edxi shell.edxi ac97.drv rtl8139.drv drivers/video/bochs.drv tcc_out/tcc.edxi; do
    [ -f "$f" ] || { echo "$f is missing: build first (see the top of this script)"; exit 1; }
done

# The volume: ext2 with 1 KB blocks and 256-byte inodes, as disk.img has
# always been
rm -f "$IMG"
mke2fs -q -t ext2 -b 1024 -I 256 -N 12824 -L Third-Millennium "$IMG" 51200
echo "Made $IMG (ext2, 50 MB)"

# Its folders
for d in /apps /system /system/sys_apps /system/sys_apps/commands \
         /system/drivers /system/drivers/video /system/icons /system/icons/apps \
         /system/icons/clock /system/wallpapers /system/themes /system/config \
         /system/config/machines /system/man; do
    e2mkdir "$IMG:$d"
done

# The apps, the system apps (settings, files, terminal, shell...) and their
# icons, the robots' box and the menu's title
./install_apps.sh "$IMG"

# The commands, the desktop, the login shell's profile
for f in commands/*.edxi; do e2cp "$f" "$IMG:/system/sys_apps/commands/$(basename "$f")"; done
e2cp de.edxi "$IMG:/system/de.edxi"
e2cp profile "$IMG:/system/profile"

# The drivers: audio and network, and the video cards'
e2cp ac97.drv "$IMG:/system/drivers/ac97.drv"
e2cp rtl8139.drv "$IMG:/system/drivers/rtl8139.drv"
for f in drivers/video/*.drv; do e2cp "$f" "$IMG:/system/drivers/video/$(basename "$f")"; done

# The system's own icons (the logo, the generic app, the clock...), the
# wallpapers, the theme, the configuration and the manual
for f in icons/*.svg; do e2cp "$f" "$IMG:/system/icons/$(basename "$f")"; done
for f in icons/clock/*.svg; do e2cp "$f" "$IMG:/system/icons/clock/$(basename "$f")"; done
for f in wallpapers/*.jpg wallpapers/*.svg; do
    case "$f" in *.src.svg) continue;; esac       # a drawing's source, not a wallpaper
    e2cp "$f" "$IMG:/system/wallpapers/$(basename "$f")"
done
e2cp sea.json "$IMG:/system/themes/sea.json"
e2cp config/system.conf "$IMG:/system/config/system.conf"
for f in man/*; do e2cp "$f" "$IMG:/system/man/$(basename "$f")"; done
echo "  commands, desktop, drivers, icons, wallpapers, theme, configuration, manual"

# tcc, its library and the C library's sources and headers
./install_tcc.sh "$IMG"

e2fsck -fn "$IMG" > /dev/null 2>&1 && echo "$IMG is ready (e2fsck: clean)" || { echo "e2fsck found errors on $IMG"; exit 1; }
