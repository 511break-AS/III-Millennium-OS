// Third-Millennium Operating System - the ln command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/ln.edxi, started by the shell. Errors go on 2;
// main's value is the exit code (0 = it worked).
// Built by ./build_apps.sh
//
// ln TARGET NAME: a second name for a file (a hard link: both names are
// the same file, it goes when the last one does). ln -s TARGET NAME: a
// symbolic link, a small file holding the text TARGET that is followed
// whenever NAME is used (TARGET may be relative: to NAME's folder). A
// NAME that is a folder gets the link inside it, named as TARGET.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static void fail(const char* who, const char* what) {
    write(2, "ln: ", 4);
    write(2, who, strlen(who)); write(2, ": ", 2);
    write(2, what, strlen(what)); write(2, "\n", 1);
}

int main(int argc, char** argv) {
    int sym = 0, i = 1;
    if (argc > 1 && strcmp(argv[1], "-s") == 0) { sym = 1; i = 2; }
    if (argc - i != 2) { write(2, "usage: ln [-s] TARGET NAME\n", 27); return 2; }
    const char* target = argv[i];
    char name[256];
    int t; uint32_t sz;
    if (strlen(argv[i + 1]) > 200) { fail(argv[i + 1], "name too long"); return 1; }
    strcpy(name, argv[i + 1]);
    if (file_stat(name, &t, &sz) == 0 && t == 1) {    // into a folder
        int n = strlen(target);
        while (n > 1 && target[n - 1] == '/') n--;
        int s = n;
        while (s > 0 && target[s - 1] != '/') s--;
        int k = strlen(name);
        if (k && name[k - 1] != '/') strcat(name, "/");
        k = strlen(name);
        for (int j = s; j < n; j++) name[k++] = target[j];
        name[k] = '\0';
    }
    if (!sym && file_lstat(target, &t, &sz) != 0) { fail(target, "no such file"); return 1; }
    int r = sym ? symlink(target, name) : link(target, name);
    if (r == 0) return 0;
    fail(r == -1 ? target : name,
         r == -1 ? "is a folder (a folder can only have symbolic links: ln -s)" :
         r == -2 ? "no such folder" :
         r == -3 ? "already exists" : "cannot make the link");
    return 1;
}
