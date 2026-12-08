#!/bin/bash
# Third-Millennium Operating System - installs the apps into a disk image
# Copyright (C) 2026  Alberto Sanfelice
#
#   ./install_apps.sh [IMAGE] [APP...]     (default: disk.img, every app)
#
# Each app is a small package, always laid out the same way:
#   <place>/NAME.edxi              the program (place: /apps, or
#                                  /system/sys_apps for the system's apps)
#   <place>/NAME/                  its own files next to it: scripts,
#                                  plugins... (from apps/NAME/ in the
#                                  repository, if there is one)
#   /system/icons/apps/NAME/       its icons (from icons/apps/NAME/):
#                                  default.svg is the app's own icon, the
#                                  one on the dock; the others are the ones
#                                  it shows inside
# Build first with ./build_apps.sh. The desktop, the commands and the
# profile are not apps: e2cp them as CLAUDE.md says.
set -e
cd "$(dirname "$0")"

IMG=${1:-disk.img}
shift || true
if [ ! -f "$IMG" ]; then echo "No image $IMG"; exit 1; fi
# Never write on a disk a QEMU is using
if pgrep -f "qemu-system.*$(basename "$IMG")" > /dev/null; then
    echo "A QEMU is running on $IMG: stop it first"; exit 1
fi

USER_APPS="Hello ID3 tanks TanksRT Meadow calculator note player progress robot controls images bench app screen_test window_test"
SYSTEM_APPS="info settings install files terminal shell"
WANTED="$*"

# One app: program, its folder, its icons
install_one() {
    local name=$1 place=$2
    if [ -n "$WANTED" ] && ! [[ " $WANTED " == *" $name "* ]]; then return; fi
    if [ ! -f "$name.edxi" ]; then echo "  $name.edxi is missing: run ./build_apps.sh"; exit 1; fi
    e2cp "$name.edxi" "$IMG:$place/$name.edxi"
    e2mkdir "$IMG:$place/$name"
    if [ -d "apps/$name" ]; then
        for f in apps/"$name"/*; do [ -f "$f" ] && e2cp "$f" "$IMG:$place/$name/$(basename "$f")"; done
    fi
    if [ -d "icons/apps/$name" ]; then
        e2mkdir "$IMG:/system/icons/apps/$name"
        for f in icons/apps/"$name"/*; do [ -f "$f" ] && e2cp "$f" "$IMG:/system/icons/apps/$name/$(basename "$f")"; done
    fi
    echo "  $place/$name.edxi"
}

echo "Installing into $IMG:"
for a in $USER_APPS;   do install_one "$a" /apps; done
for a in $SYSTEM_APPS; do install_one "$a" /system/sys_apps; done

# The robots' box on the dock (the desktop's own icon, 04-12-2026)
if [ -z "$WANTED" ]; then
    e2mkdir "$IMG:/system/icons/robots" 2>/dev/null || true
    e2cp icons/robots/box.svg "$IMG:/system/icons/robots/box.svg"
    echo "  /system/icons/robots/box.svg"
    # the Main menu's title (06-12-2026)
    e2cp icons/menu_title.svg "$IMG:/system/icons/menu_title.svg"
    echo "  /system/icons/menu_title.svg"
fi
