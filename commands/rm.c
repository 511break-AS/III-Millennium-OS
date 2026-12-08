// Third-Millennium Operating System - the rm command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/rm.edxi, started by the shell. Errors go on 2;
// main's value is the exit code (0 = it worked).
// Built by ./build_apps.sh
//
// rm [-r] FILE...: deletes files. With -r folders too, with everything
// they hold (careful: there is no going back). A symbolic link is removed
// itself, never what it names; a file with other names (hard links) stays
// under those.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static void errore(const char* cmd, const char* chi, const char* cosa) {
    write(2, cmd, strlen(cmd)); write(2, ": ", 2);
    write(2, chi, strlen(chi)); write(2, ": ", 2);
    write(2, cosa, strlen(cosa)); write(2, "\n", 1);
}

int main(int argc, char** argv) {
    int ricorsivo = 0, status = 0, i = 1;
    if (argc > 1 && strcmp(argv[1], "-r") == 0) { ricorsivo = 1; i = 2; }
    if (i >= argc) { write(2, "usage: rm [-r] FILE...\n", 21); return 2; }
    for (; i < argc; i++) {
        int t; uint32_t sz;
        // file_lstat: a symbolic link (type 2) is removed itself, never what it names
        if (file_lstat(argv[i], &t, &sz) != 0) { errore("rm", argv[i], "no such file"); status = 1; continue; }
        if (t == 1 && !ricorsivo) { errore("rm", argv[i], "is a folder (use rm -r)"); status = 1; continue; }
        int r = (t == 1) ? rmdir_all(argv[i]) : unlink(argv[i]);
        if (r != 0) { errore("rm", argv[i], "cannot delete"); status = 1; }
    }
    return status;
}
