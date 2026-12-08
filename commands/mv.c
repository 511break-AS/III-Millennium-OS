// Third-Millennium Operating System - the mv command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/mv.edxi, started by the shell. Errors go on 2;
// main's value is the exit code (0 = it worked).
// Built by ./build_apps.sh
//
// mv SOURCE DESTINATION: moves or renames a file, a symbolic link or a
// folder. Since 06-12-2026 ext2 renames (syscall 86): nothing is copied,
// the new name points at the same inode and the old one goes. A
// DESTINATION that is a folder receives SOURCE inside it.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static void fail(const char* who, const char* what) {
    write(2, "mv: ", 4);
    write(2, who, strlen(who)); write(2, ": ", 2);
    write(2, what, strlen(what)); write(2, "\n", 1);
}

int main(int argc, char** argv) {
    if (argc != 3) { write(2, "usage: mv SOURCE DESTINATION\n", 29); return 2; }
    const char* src = argv[1];
    int t; uint32_t sz;
    char dest[256];
    if (strlen(argv[2]) > 200) { fail(argv[2], "name too long"); return 1; }
    strcpy(dest, argv[2]);
    if (file_lstat(src, &t, &sz) != 0) { fail(src, "no such file"); return 1; }
    if (file_stat(dest, &t, &sz) == 0 && t == 1) {    // into a folder
        int n = strlen(src);
        while (n > 1 && src[n - 1] == '/') n--;       // "a/" is "a"
        int s = n;
        while (s > 0 && src[s - 1] != '/') s--;
        n = strlen(dest);
        if (n && dest[n - 1] != '/') strcat(dest, "/");
        strcat(dest, src + s);
        n = strlen(dest);
        while (n > 1 && dest[n - 1] == '/') dest[--n] = '\0';
    }
    int r = rename(src, dest);
    if (r == 0) return 0;
    fail(r == -4 ? src : dest,
         r == -1 ? "a folder is in the way" :
         r == -2 ? "no such folder" :
         r == -4 ? "a folder cannot go inside itself" : "cannot move");
    return 1;
}
