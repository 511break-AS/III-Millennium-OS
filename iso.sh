#!/bin/bash
# Third-Millennium Operating System - l'immagine ISO avviabile
# Copyright (C) 2026  Alberto Sanfelice
#
# Costruisce os.iso: GRUB (per BIOS, non UEFI), il kernel e disk.img come
# modulo, cioe' un file che GRUB carica in memoria e passa al kernel. E' un'ISO
# "ibrida": si avvia come CD (in QEMU, -cdrom) e, copiata con dd su una
# chiavetta USB, da chiavetta, che e' come partira' l'Eee PC (niente CD).
#
# Prima: make (il kernel) e ./build_apps.sh con l'installazione su disk.img.
# Serve: brew install i686-elf-grub xorriso
# Non scrive su disk.img: ne mette una copia nell'immagine.
set -e
cd "$(dirname "$0")"

[ -f myos.bin ] || { echo "myos.bin is missing: run make first"; exit 1; }
[ -f disk.img ] || { echo "disk.img is missing"; exit 1; }

# La cartella dell'immagine si rifa' ogni volta da capo
D=iso_dir
rm -rf "$D"
mkdir -p "$D/boot/grub"
cp myos.bin "$D/boot/myos.bin"
cp disk.img "$D/boot/disk.img"

# What the installer needs, put into the system's copy of disk.img (the
# original disk.img is not touched): the kernel and the hard disk's GRUB
# menu in /boot, and in /system/install the two pieces of GRUB that go
# outside the partition: boot.img (the MBR code, first 440 bytes) and
# core.img (between the MBR and the first partition, from sector 1). Their
# defaults already fit that place: boot.img loads sector 1, and core.img
# goes on from sector 2. core.img finds the partition with /boot/myos.bin
# and reads /boot/grub/grub.cfg there.
GRUB_LIB=$(dirname "$(command -v i686-elf-grub-mkimage)")/../lib/i686-elf/grub/i386-pc
T=$(mktemp -d)
cat > "$T/early.cfg" <<'FINE'
search.file /boot/myos.bin root
set prefix=($root)/boot/grub
configfile ($root)/boot/grub/grub.cfg
FINE
cat > "$T/grub.cfg" <<'FINE'
set timeout=3
set timeout_style=menu
set default=0
insmod all_video
set gfxpayload=1024x600x32,1024x768x32,auto
menuentry "Third-Millennium OS" {
    multiboot /boot/myos.bin
    boot
}
menuentry "Third-Millennium OS (BIOS resolution)" {
    multiboot /boot/myos.bin screen=bios
    boot
}
FINE
i686-elf-grub-mkimage -O i386-pc -o "$T/core.img" -c "$T/early.cfg" -p /boot/grub \
    biosdisk part_msdos ext2 search search_fs_file configfile normal multiboot \
    all_video vbe video_bochs video_cirrus echo sleep test videoinfo
dd if="$GRUB_LIB/boot.img" of="$T/boot.img" bs=440 count=1 2>/dev/null
I="$D/boot/disk.img"
e2mkdir "$I:/boot" 2>/dev/null || true
e2mkdir "$I:/boot/grub" 2>/dev/null || true
e2mkdir "$I:/system/install" 2>/dev/null || true
for f in "/boot/myos.bin:myos.bin" "/boot/grub/grub.cfg:$T/grub.cfg" \
         "/system/install/boot.img:$T/boot.img" "/system/install/core.img:$T/core.img"; do
    dst=${f%%:*}; src=${f#*:}
    e2rm "$I:$dst" 2>/dev/null || true
    e2cp "$src" "$I:$dst"
done
rm -rf "$T"

# Il menu di GRUB: parte subito, senza chiedere. Il modulo si chiama
# disk.img: con quel nome il kernel lo riconoscera' come il suo disco.
cat > "$D/boot/grub/grub.cfg" <<'FINE'
# Il menu resta 3 secondi: la seconda voce serve a vedere quali modalita'
# video offre il BIOS della macchina (per l'Eee PC: c'e' 1024 x 600?)
set timeout=3
set timeout_style=menu
set default=0
# Il video: GRUB lo accende prima di passare al kernel. Prima la misura dello
# schermo dell'Eee PC (1024 x 600), poi 1024 x 768, se no quello che c'e'
# (e il kernel, se non gli va bene, prova la scheda Bochs di QEMU).
insmod all_video
set gfxpayload=1024x600x32,1024x768x32,auto
menuentry "Third-Millennium OS" {
    multiboot /boot/myos.bin
    module /boot/disk.img disk.img
    boot
}
# Se su una macchina il passaggio alla misura del pannello non va, questa
# voce lascia la modalita' accesa da GRUB col BIOS
menuentry "Third-Millennium OS (BIOS resolution)" {
    multiboot /boot/myos.bin screen=bios
    module /boot/disk.img disk.img
    boot
}
menuentry "List the video modes (diagnostics)" {
    insmod vbe
    set pager=1
    videoinfo
    echo
    echo "Take a photo of this list. Press Esc to go back to the menu."
    sleep --interruptible 600
}
FINE

i686-elf-grub-mkrescue -o os.iso "$D" 2>&1 | grep -v "^xorriso : UPDATE" || true
[ -f os.iso ] || { echo "os.iso was not created"; exit 1; }
echo "Created os.iso ($(du -h os.iso | cut -f1))"
