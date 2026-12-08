#!/bin/bash
# Third-Millennium Operating System - installs tcc into a disk image
# Copyright (C) 2026  Alberto Sanfelice
#
#   ./install_tcc.sh [IMAGE]        (default disk.img; run build_tcc.sh first)
#
# /system/sys_apps/commands/tcc.edxi   the command
# /system/lib/tcc/                     crt0.o, libtcc1.a, libantem.a, include/
# /system/src/libc/                    antem_libc's sources and build.sh
# /system/include/                     antem_libc's headers (stdio.h, ...):
#                                      symbolic links into /system/src/libc
set -e
cd "$(dirname "$0")"
IMG=${1:-disk.img}
export PATH="$(brew --prefix e2fsprogs)/sbin:$PATH"

if pgrep -f "qemu-system.*$(basename "$IMG")" >/dev/null; then
    echo "A QEMU is using $IMG: stop it first." >&2
    exit 1
fi

mkd() { e2mkdir "$IMG:$1" 2>/dev/null || true; }
mkd /system/lib
mkd /system/lib/tcc
mkd /system/lib/tcc/include

e2cp tcc_out/tcc.edxi "$IMG:/system/sys_apps/commands/tcc.edxi"
for f in crt0.o libtcc1.a libantem.a; do e2cp tcc_out/lib/$f "$IMG:/system/lib/tcc/$f"; done
for f in tcc_out/lib/include/*.h; do e2cp "$f" "$IMG:/system/lib/tcc/include/$(basename "$f")"; done
# The library's sources, which tcc can rebuild on the system (build.sh)
mkd /system/src
mkd /system/src/libc
mkd /system/src/libc/antem_libc
mkd /system/src/libc/antem_libc/sys
for f in antem_libc/*.c antem_libc/*.h; do e2cp "$f" "$IMG:/system/src/libc/antem_libc/$(basename "$f")"; done
for f in antem_libc/sys/*.h; do e2cp "$f" "$IMG:/system/src/libc/antem_libc/sys/$(basename "$f")"; done
e2cp gfx.c "$IMG:/system/src/libc/gfx.c"
e2cp gfx.h "$IMG:/system/src/libc/gfx.h"
e2cp src_system/libc_build.sh "$IMG:/system/src/libc/build.sh"

# The headers in /system/include are symbolic links to those sources
# (06-12-2026; before, copies that grew old when a source changed). Whatever
# is there goes first: copies from earlier installs, or the links.
# Everything goes through debugfs: e2tools' "e2rm -r" leaves the
# subfolders of a deleted folder unconnected (e2fsck finds them), and a
# later debugfs then wrote over blocks still in use.
CMDS=$(mktemp)
rm_tree() {   # the debugfs commands deleting $1 and all it holds, deepest first
    debugfs -R "ls -p $1" "$IMG" 2>/dev/null | while IFS=/ read -r _ ino mode _ _ name _; do
        [ -z "$name" ] || [ "$name" = "." ] || [ "$name" = ".." ] && continue
        case "$mode" in
            04*) rm_tree "$1/$name"; echo "rmdir $1/$name" ;;
            *)   echo "rm $1/$name" ;;
        esac
    done
}
{
    if debugfs -R "stat /system/include" "$IMG" 2>/dev/null | grep -q "Type: directory"; then
        rm_tree /system/include
        echo "rmdir /system/include"
    fi
    echo "mkdir /system/include"
    for f in antem_libc/*.h; do
        echo "symlink /system/include/$(basename "$f") /system/src/libc/antem_libc/$(basename "$f")"
    done
    echo "symlink /system/include/gfx.h /system/src/libc/gfx.h"
    echo "symlink /system/include/sys /system/src/libc/antem_libc/sys"
    # for the sources that write "antem_libc/stdio.h" (the system's own
    # apps, written in the repository)
    echo "symlink /system/include/antem_libc /system/src/libc/antem_libc"
} > "$CMDS"
debugfs -w -f "$CMDS" "$IMG" >/dev/null 2>&1
rm -f "$CMDS"
[ -f man/tcc ] && e2cp man/tcc "$IMG:/system/man/tcc"
echo "tcc installed in $IMG"
