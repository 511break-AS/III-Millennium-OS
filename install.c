// Third-Millennium Operating System - Installer
// Copyright (C) 2026  Alberto Sanfelice

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; version 2
// of the License.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, see
// <https://www.gnu.org/licenses/>.

// Built by build_apps.sh (header_gui.bin), installed as
// /system/sys_apps/install.edxi: the Install item of the Main menu opens it.
//
// Installs the running system on a hard disk, which gets completely
// erased. What it writes:
//   sector 0         a new MBR: GRUB's boot code (/system/install/boot.img,
//                    440 bytes), a disk signature, one Linux partition
//                    (0x83) from sector 2048 to the end of the disk
//   sectors 1...     GRUB's core (/system/install/core.img), which finds the
//                    partition with /boot/myos.bin and reads its grub.cfg
//   sector 2048...   a new ext2 as large as the partition (the kernel
//                    formats it a group at a time: target_format_*), then
//                    every directory and file of the running system copied
//                    into it (target_mkdir, target_write)
// At the next start the kernel finds the 0x83 partition with ext2 and runs
// from it, and changes are kept. The kernel lets this app write a disk only
// after disk_unlock, which refuses the system's disk and the one in memory.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "antem_libc/unistd.h"
#include "antem_libc/fcntl.h"

int main_win = 0;

typedef unsigned char uint8_t;       // the library has uint32_t, not uint8_t

#define PART_START 2048              // the partition starts at 1 MB, as everyone does
#define CHUNK 128                    // sectors per raw transfer (64 KB)

enum { PAGE_WELCOME, PAGE_DISK, PAGE_WORK, PAGE_DONE, PAGE_ERROR };
static int page = PAGE_WELCOME;

static disks_info_t di;
static int cand[5], cand_count = 0;  // the disks one may install on
static char cand_label[5][80];
static const char* cand_items[5];
static int chosen = 0;
static int agree = 0;

static char error_text[160] = "";

// The work, a little at every frame so the window stays alive
enum { STEP_PREPARE, STEP_MBR, STEP_CORE, STEP_FORMAT, STEP_SCAN, STEP_COPY, STEP_CLOSE, STEP_CHECK, STEP_END };
static int step = STEP_PREPARE;
static int target = -1;              // the disk being installed
static uint32_t part_sectors = 0;    // the new partition
static uint32_t groups = 0, groups_done = 0;
static char status[96] = "";

// Everything to copy, found by walking the system's directories breadth
// first (so every directory comes before what it holds)
#define ENTRY_MAX 4096
#define PATH_LEN 160
static char entry_path[ENTRY_MAX][PATH_LEN];
static uint8_t entry_dir[ENTRY_MAX];
static uint32_t entry_size[ENTRY_MAX];
static int entry_count = 0, scanned = 0, copied_entries = 0;
static uint32_t total_kb = 0, copied_kb = 0;
static char names[512][128];
static uint8_t* file_buf = 0;
static uint32_t file_cap = 0;

static uint8_t buf[CHUNK * 512];
static uint8_t boot_code[440];
static uint8_t core[512 * 1024];
static int core_sectors = 0;

static void size_text(uint32_t sectors, char* out) {
    uint32_t mb = sectors / 2048;
    out[0] = '\0';
    if (mb < 10240) { itoa((int)mb, out, 10); strcat(out, " MB"); return; }
    uint32_t tenths = sectors / 209715;
    char n[12];
    itoa((int)(tenths / 10), out, 10);
    strcat(out, ".");
    itoa((int)(tenths % 10), n, 10);
    strcat(out, n);
    strcat(out, " GB");
}

static const char* type_name(int t) {
    switch (t) {
        case 0x07: return "NTFS/exFAT";
        case 0x0B: case 0x0C: return "FAT32";
        case 0x04: case 0x06: case 0x0E: return "FAT16";
        case 0x05: case 0x0F: case 0x85: return "extended";
        case 0x82: return "Linux swap";
        case 0x83: return "Linux";
        case 0x8E: return "Linux LVM";
        case 0x27: return "Windows recovery";
        case 0x17: case 0x1C: case 0x1B: return "hidden (recovery?)";
        case 0xEE: return "GPT";
    }
    return "other";
}

// The hard disks: every ATA or AHCI disk that is not the system's
static void find_disks(void) {
    disks_info(&di);
    cand_count = 0;
    for (int i = 0; i < di.disk_count && cand_count < 5; i++) {
        if (di.d[i].type != 2 && di.d[i].type != 3) continue;
        int has_root = di.d[i].root;
        for (int q = 0; q < di.part_count; q++)
            if (di.p[q].disk == i && di.p[q].root) has_root = 1;
        if (has_root) continue;
        char sz[24];
        size_text(di.d[i].sectors, sz);
        strcpy(cand_label[cand_count], di.d[i].model);
        strcat(cand_label[cand_count], "  (");
        strcat(cand_label[cand_count], sz);
        strcat(cand_label[cand_count], ")");
        cand_items[cand_count] = cand_label[cand_count];
        cand[cand_count++] = i;
    }
}

static int fail(const char* why) {
    strcpy(error_text, why);
    page = PAGE_ERROR;
    return 0;
}

// Reads a whole file into dst (at most max bytes): its size, -1 on error
static int read_file(const char* path, uint8_t* dst, int max) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = 0, r;
    while (n < max && (r = read(fd, dst + n, max - n)) > 0) n += r;
    close(fd);
    return n;
}

// Everything that can be checked before writing anything
static int prepare(void) {
    part_sectors = di.d[target].sectors - PART_START;
    // The system's files must fit, with room to spare
    sys_info_t si;
    sys_info(&si);
    uint32_t used_mb = (si.fs_blocks - si.fs_free_blocks) / (1024 * 1024 / (si.fs_block_size ? si.fs_block_size : 1024));
    if (di.d[target].sectors <= PART_START || part_sectors / 2048 < used_mb + 64)
        return fail("The disk is too small for the system.");
    // GRUB's two pieces
    if (read_file("/system/install/boot.img", boot_code, 440) != 440)
        return fail("Missing /system/install/boot.img.");
    int n = read_file("/system/install/core.img", core, sizeof(core));
    if (n <= 0) return fail("Missing /system/install/core.img.");
    core_sectors = (n + 511) / 512;
    if (core_sectors >= PART_START) return fail("GRUB's core does not fit before the partition.");
    if (disk_unlock(target) != 0) return fail("The kernel refused to unlock the disk.");
    return 1;
}

static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int write_mbr(void) {
    for (int i = 0; i < 512; i++) buf[i] = 0;
    for (int i = 0; i < 440; i++) buf[i] = boot_code[i];
    put32(buf + 440, 0x544D0000u | (get_ticks() & 0xFFFF));    // disk signature
    uint8_t* e = buf + 446;                                    // partition 1
    e[0] = 0x80;                                               // bootable
    e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF;                     // CHS: "use the LBA"
    e[4] = 0x83;                                               // Linux
    e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    put32(e + 8, PART_START);
    put32(e + 12, di.d[target].sectors - PART_START);
    buf[510] = 0x55; buf[511] = 0xAA;
    return disk_write_raw(target, 0, 1, buf) == 1;
}

static int write_core(void) {
    // The sectors of core.img, from sector 1 (the tail of the last one is zero)
    for (int s = 0; s < core_sectors; s += CHUNK) {
        int n = core_sectors - s < CHUNK ? core_sectors - s : CHUNK;
        if (disk_write_raw(target, 1 + s, n, core + s * 512) != n) return 0;
    }
    return 1;
}

// Formatting: a few groups per frame
static int format_some(void) {
    if (groups == 0) {
        int g = target_format_begin(target, PART_START, part_sectors);
        if (g <= 0) return fail("The kernel could not prepare the new file system.");
        groups = (uint32_t)g;
        groups_done = 0;
        return 1;
    }
    for (int k = 0; k < 16 && groups_done < groups; k++, groups_done++)
        if (target_format_group(groups_done) != 0) return fail("Writing the new file system failed.");
    if (groups_done == groups && target_format_end() != 0)
        return fail("Finishing the new file system failed.");
    return 1;
}

static void join(char* out, const char* dir, const char* name) {
    strcpy(out, dir);
    if (strcmp(dir, "/") != 0) strcat(out, "/");
    strcat(out, name);
}

// The list of what to copy: one directory per call
static int scan_some(void) {
    const char* dir = (scanned == 0) ? "/" : entry_path[scanned - 1];
    if (scanned > 0 && entry_dir[scanned - 1] != 1) { scanned++; return 1; }
    int n = list_dir(dir, &names[0][0], 128, 512);
    if (n < 0) return fail("Cannot read a directory of the system.");
    for (int i = 0; i < n; i++) {
        if (strlen(dir) + strlen(names[i]) + 2 > PATH_LEN) return fail("A path is too long to copy.");
        if (entry_count >= ENTRY_MAX) return fail("The system has too many files to copy.");
        char* p = entry_path[entry_count];
        join(p, dir, names[i]);
        if (strcmp(p, "/lost+found") == 0) continue;     // the new volume has its own
        int type = 0;
        uint32_t size = 0;
        // file_lstat: a symbolic link (type 2) is copied as a link, never
        // followed (a link to a folder would copy it twice, or forever)
        if (file_lstat(p, &type, &size) != 0) return fail("Cannot read a file of the system.");
        entry_dir[entry_count] = (uint8_t)type;
        entry_size[entry_count] = size;
        if (type == 0) total_kb += size / 1024 + 1;
        entry_count++;
    }
    scanned++;
    return 1;
}

// The copy: files and directories until about 1 MB per frame
static int copy_some(void) {
    uint32_t kb = 0;
    while (copied_entries < entry_count && kb < 1024) {
        const char* p = entry_path[copied_entries];
        if (entry_dir[copied_entries] == 1) {
            if (target_mkdir(p) != 1) return fail("Making a directory on the hard disk failed.");
        } else if (entry_dir[copied_entries] == 2) {
            static char to[256];
            if (readlink(p, to, sizeof(to)) < 0) return fail("Reading a link of the system failed.");
            if (target_symlink(to, p) != 1) return fail("Making a link on the hard disk failed.");
        } else {
            uint32_t size = entry_size[copied_entries];
            if (size > file_cap) {
                if (file_buf) free(file_buf);
                file_cap = size + 65536;
                file_buf = (uint8_t*)malloc(file_cap);
                if (!file_buf) { file_cap = 0; return fail("Not enough memory to copy a file."); }
            }
            if (size && read_file(p, file_buf, (int)size) != (int)size) return fail("Reading a file of the system failed.");
            if (target_write(p, file_buf, size) != 1) return fail("Writing a file on the hard disk failed.");
            kb += size / 1024 + 1;
            copied_kb += size / 1024 + 1;
        }
        copied_entries++;
    }
    return 1;
}

// Everything reached the disk: the volume is closed (written back, cache
// flushed), then its superblock and the partition table are read back
static int check(void) {
    if (target_close() != 0) return fail("The hard disk did not confirm the writes.");
    if (disk_flush(target) != 0) return fail("The hard disk did not confirm the writes.");
    if (disk_read_raw(target, PART_START + 2, 2, buf) != 2) return fail("Cannot read the hard disk back.");
    if ((buf[56] | (buf[57] << 8)) != 0xEF53) return fail("The file system on the hard disk is not right.");
    if (disk_read_raw(target, 0, 1, buf) != 1 || buf[510] != 0x55 || buf[511] != 0xAA)
        return fail("The new partition table did not reach the disk.");
    return 1;
}

static void work(void) {
    switch (step) {
        case STEP_PREPARE: strcpy(status, "Checking...");
                           if (prepare()) step = STEP_MBR; break;
        case STEP_MBR:     strcpy(status, "Writing the partition table...");
                           if (write_mbr()) step = STEP_CORE; else fail("Writing the partition table failed."); break;
        case STEP_CORE:    strcpy(status, "Writing the boot loader (GRUB)...");
                           if (write_core()) step = STEP_FORMAT; else fail("Writing the boot loader failed."); break;
        case STEP_FORMAT:  strcpy(status, "Preparing the file system...");
                           if (format_some() && groups && groups_done == groups) step = STEP_SCAN; break;
        case STEP_SCAN:    strcpy(status, "Looking at the system's files...");
                           if (scan_some() && scanned > entry_count) step = STEP_COPY; break;
        case STEP_COPY:    strcpy(status, "Copying the system...");
                           if (copy_some() && copied_entries >= entry_count) step = STEP_CHECK; break;
        case STEP_CHECK:   strcpy(status, "Checking the copy...");
                           if (check()) { step = STEP_END; page = PAGE_DONE; } break;
    }
}

void cmd_next(void)    { find_disks(); chosen = 0; agree = 0; page = PAGE_DISK; }
void cmd_back(void)    { page = PAGE_WELCOME; }
void cmd_quit(void)    { exit(0); }
void cmd_restart(void) { system_restart(); }

void cmd_install(void) {
    if (!agree || chosen < 0 || chosen >= cand_count) return;
    char q[200];
    strcpy(q, "Everything on ");
    strcat(q, cand_label[chosen]);
    strcat(q, " will be erased, for good. Go on?");
    if (!gui_ask("Erase the disk?", q)) return;
    target = cand[chosen];
    step = STEP_PREPARE;
    groups = groups_done = 0;
    entry_count = scanned = copied_entries = 0;
    total_kb = copied_kb = 0;
    page = PAGE_WORK;
}

void main() {
    gui_set_window_size(500, 330);
    gui_set_window_min_size(500, 330);
    find_disks();

    while (1) {
        gui_poll_events();
        if (page == PAGE_WORK) work();

        gui_set_context(main_win);
        gui_clear();
        gui_text_bold(ANCHOR_TL, 16, 12, "Install Third-Millennium OS", 0xFF000000);

        if (page == PAGE_WELCOME) {
            gui_text(ANCHOR_TL, 16, 44, "This copies the running system onto a hard disk, so the", 0xFF000000);
            gui_text(ANCHOR_TL, 16, 62, "computer can start from it without the USB stick, and", 0xFF000000);
            gui_text(ANCHOR_TL, 16, 80, "everything you change is kept.", 0xFF000000);
            gui_text_bold(ANCHOR_TL, 16, 112, "The disk you choose will be completely erased.", 0xFFB02020);
            gui_action_button(ANCHOR_BR, 16, 12, 100, 25, BUTTON_DEFAULT, 0xFF000000, "Next", cmd_next);
            gui_action_button(ANCHOR_BR, 126, 12, 100, 25, 0xFFE8E8E8, 0xFF000000, "Cancel", cmd_quit);
        } else if (page == PAGE_DISK) {
            gui_text(ANCHOR_TL, 16, 44, "Choose the disk to install on:", 0xFF000000);
            if (cand_count == 0) {
                gui_text(ANCHOR_TL, 16, 72, "No hard disk found (the system's own disk is not offered).", 0xFFB02020);
            } else {
                gui_listbox(ANCHOR_TL, 16, 66, 456, 70, 0, cand_items, cand_count, &chosen);
                // What will be lost
                int d = cand[chosen < 0 ? 0 : chosen], y = 146, any = 0;
                for (int q = 0; q < di.part_count && y < 210; q++) {
                    if (di.p[q].disk != d) continue;
                    char line[96], sz[24], n[12];
                    strcpy(line, "Partition ");
                    itoa(di.p[q].number, n, 10); strcat(line, n);
                    strcat(line, ": ");
                    strcat(line, type_name(di.p[q].type));
                    strcat(line, ", ");
                    size_text(di.p[q].sectors, sz); strcat(line, sz);
                    strcat(line, " - will be erased");
                    gui_text(ANCHOR_TL, 16, y, line, 0xFF4A5566);
                    y += 18;
                    any = 1;
                }
                if (!any) gui_text(ANCHOR_TL, 16, y, "No partitions on it.", 0xFF4A5566);
                gui_checkbox(ANCHOR_TL, 16, 224, "Erase everything on this disk", &agree);
            }
            gui_enabled(agree && cand_count > 0);
            gui_action_button(ANCHOR_BR, 16, 12, 100, 25, BUTTON_DEFAULT, 0xFF000000, "Install", cmd_install);
            gui_enabled(1);
            gui_action_button(ANCHOR_BR, 126, 12, 100, 25, 0xFFE8E8E8, 0xFF000000, "Back", cmd_back);
        } else if (page == PAGE_WORK) {
            gui_text(ANCHOR_TL, 16, 52, status, 0xFF000000);
            // The rainbow bar: formatting is the first quarter, the copy
            // (measured in KB) the rest
            int p = 0;
            if (step == STEP_FORMAT && groups) p = (int)(groups_done * 25 / groups);
            else if (step == STEP_SCAN) p = 25;
            else if (step == STEP_COPY) p = 25 + (int)((copied_kb / 16) * 75 / (total_kb / 16 ? total_kb / 16 : 1));
            else if (step >= STEP_CHECK) p = 100;
            if (p > 100) p = 100;
            char pct[8];
            itoa(p, pct, 10);
            strcat(pct, "%");
            gui_progress(16, 84, 456, 26, p, 100, pct);
            gui_text(ANCHOR_TL, 16, 124, "Do not turn the computer off.", 0xFF4A5566);
        } else if (page == PAGE_DONE) {
            gui_progress(16, 52, 456, 26, 1, 1, "100%");
            gui_text_bold(ANCHOR_TL, 16, 96, "Done!", 0xFF1C7A2C);
            gui_text(ANCHOR_TL, 16, 120, "Remove the USB stick and restart the computer:", 0xFF000000);
            gui_text(ANCHOR_TL, 16, 138, "it will start from the hard disk.", 0xFF000000);
            gui_action_button(ANCHOR_BR, 16, 12, 100, 25, BUTTON_DEFAULT, 0xFF000000, "Restart", cmd_restart);
            gui_action_button(ANCHOR_BR, 126, 12, 100, 25, 0xFFE8E8E8, 0xFF000000, "Close", cmd_quit);
        } else {
            gui_text_bold(ANCHOR_TL, 16, 52, "The installation stopped.", 0xFFB02020);
            gui_text(ANCHOR_TL, 16, 76, error_text, 0xFF000000);
            gui_action_button(ANCHOR_BR, 16, 12, 100, 25, BUTTON_DEFAULT, 0xFF000000, "Close", cmd_quit);
        }

        // While working, do not sleep: the next piece comes at once
        if (page == PAGE_WORK) gui_yield_timeout(1);
        else                   gui_yield();
    }
}
