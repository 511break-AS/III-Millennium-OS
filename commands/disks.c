// Third-Millennium Operating System - disks command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, like on Linux: a program of its own in
// /system/sys_apps/commands/disks.edxi, started by the shell.
// BUILD: ./build_apps.sh
//
// disks: every disk the kernel knows (the disk in memory and the ATA ones),
// with its MBR partitions: type, size, first sector. Nothing is changed:
// it only reads what the kernel found at boot.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

// The name of the common MBR partition types
static const char* type_name(int t) {
    switch (t) {
        case 0x01: return "FAT12";
        case 0x04: case 0x06: case 0x0E: return "FAT16";
        case 0x05: case 0x0F: case 0x85: return "extended";
        case 0x07: return "NTFS/exFAT";
        case 0x0B: case 0x0C: return "FAT32";
        case 0x11: case 0x14: case 0x16: case 0x1B: case 0x1C: case 0x1E: return "hidden FAT (recovery?)";
        case 0x17: return "hidden NTFS (recovery?)";
        case 0x27: return "Windows recovery";
        case 0x82: return "Linux swap";
        case 0x83: return "Linux / ext2";
        case 0x8E: return "Linux LVM";
        case 0xA5: case 0xA6: case 0xA9: return "BSD";
        case 0xAF: return "macOS HFS+";
        case 0xEE: return "GPT (not read yet)";
        case 0xEF: return "EFI";
    }
    return "other";
}

// A size in sectors as "123 MB" or "12.3 GB"
static void size_text(unsigned int sectors, char* out) {
    unsigned int mb = sectors / 2048;
    if (mb < 10240) { itoa((int)mb, out, 10); strcat(out, " MB"); return; }
    unsigned int tenths = sectors / 209715;           // tenths of a GB
    char n[12];
    itoa((int)(tenths / 10), out, 10);
    strcat(out, ".");
    itoa((int)(tenths % 10), n, 10);
    strcat(out, n);
    strcat(out, " GB");
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    static disks_info_t di;
    disks_info(&di);
    if (di.disk_count == 0) { print("No disks."); return 1; }
    static const char* pos[4] = { "primary master", "primary slave", "secondary master", "secondary slave" };
    for (int i = 0; i < di.disk_count; i++) {
        disk_info_t* d = &di.d[i];
        char line[160], n[24];
        line[0] = '\0';
        strcat(line, "disk ");
        itoa(i, n, 10); strcat(line, n);
        strcat(line, ": ");
        strcat(line, d->model);
        strcat(line, ", ");
        n[0] = '\0'; size_text(d->sectors, n); strcat(line, n);
        if (d->type == 2 && d->position >= 0 && d->position < 4) { strcat(line, ", "); strcat(line, pos[d->position]); }
        if (d->type == 3) { strcat(line, ", AHCI port "); itoa(d->position - 10, n, 10); strcat(line, n); }
        strcat(line, d->writable ? ", writable" : ", read-only");
        if (d->root) strcat(line, ", system");
        print(line);
        int any = 0;
        for (int q = 0; q < di.part_count; q++) {
            part_info_t* p = &di.p[q];
            if (p->disk != i) continue;
            any = 1;
            line[0] = '\0';
            strcat(line, "  ");
            itoa(i, n, 10); strcat(line, n);
            strcat(line, ".");
            itoa(p->number, n, 10); strcat(line, n);
            strcat(line, "  ");
            strcat(line, type_name(p->type));
            strcat(line, " (0x");
            itoa(p->type, n, 16); strcat(line, n);
            strcat(line, "), ");
            n[0] = '\0'; size_text(p->sectors, n); strcat(line, n);
            strcat(line, ", from sector ");
            itoa((int)p->start, n, 10); strcat(line, n);
            if (p->bootable) strcat(line, ", boot");
            if (p->root) strcat(line, ", system");
            print(line);
        }
        if (!any) print("  (no partition table)");
    }
    return 0;
}
