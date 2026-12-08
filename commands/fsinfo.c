// Third-Millennium Operating System - the fsinfo command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/fsinfo.edxi, started by the shell. It writes on
// standard output (1), errors on 2; main's value is the exit code.
// Built by ./build_apps.sh
//
// fsinfo: the system's file system (ext2): size and free space.

#include "stdio.h"
#include "unistd.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    sys_info_t s;
    sys_info(&s);
    if (!s.fs_blocks) { print("Unknown file system or unreadable disk."); return 1; }
    print("File system ext2");
    printf("  total inodes   %d\n", s.fs_inodes);
    printf("  free inodes    %d\n", s.fs_free_inodes);
    int per_mb = 1024 * 1024 / s.fs_block_size;
    printf("  total blocks   %d of %d bytes (%d MB)\n", s.fs_blocks, s.fs_block_size, s.fs_blocks / per_mb);
    printf("  free blocks    %d (%d MB)\n", s.fs_free_blocks, s.fs_free_blocks / per_mb);
    return 0;
}
