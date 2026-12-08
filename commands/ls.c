// Third-Millennium Operating System - the ls command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/ls.edxi, started by the shell. It writes on
// standard output (1), errors on 2; main's value is the exit code.
// Built by ./build_apps.sh
//
// ls [FOLDER...]: the names inside the folders (without arguments, the
// current one), in alphabetical order, one per line. On the terminal the
// folders show in bright blue with a "/" after them; into a file or a
// pipe the names go plain, so other programs can read them. A symbolic
// link shows on the terminal in bright cyan with "-> TARGET" after it.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

#define MAX_NAMES 128
#define NAME      64

static char names[MAX_NAMES][NAME];
static int tty = 0;

static int list(const char* where) {
    int n = list_dir(where, &names[0][0], NAME, MAX_NAMES);
    if (n < 0) {
        write(2, "ls: ", 4); write(2, where, strlen(where));
        write(2, ": no such folder\n", 17);
        return 1;
    }
    // Alphabetical order (insertion sort: they are few)
    for (int i = 1; i < n; i++) {
        char t[NAME];
        strcpy(t, names[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], t) > 0) { strcpy(names[j + 1], names[j]); j--; }
        strcpy(names[j + 1], t);
    }
    for (int i = 0; i < n; i++) {
        int dir = 0;
        if (tty) {
            char path[192];
            uint32_t size;
            strcpy(path, where);
            if (path[strlen(path) - 1] != '/') strcat(path, "/");
            strcat(path, names[i]);
            int type = 0;
            if (file_lstat(path, &type, &size) == 0 && type == 2) {
                char to[256];
                if (readlink(path, to, sizeof(to)) < 0) to[0] = '\0';
                write(1, "\033[1;36m", 7);
                write(1, names[i], strlen(names[i]));
                write(1, "\033[0m -> ", 9);
                write(1, to, strlen(to));
                write(1, "\n", 1);
                continue;
            }
            dir = (type == 1);
        }
        if (dir) write(1, "\033[1;34m", 7);
        write(1, names[i], strlen(names[i]));
        if (dir) write(1, "/\033[0m", 5);
        write(1, "\n", 1);
    }
    return 0;
}

int main(int argc, char** argv) {
    tty = isatty(1);
    if (argc < 2) return list(".");
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (argc > 2) { write(1, argv[i], strlen(argv[i])); write(1, ":\n", 2); }
        if (list(argv[i])) status = 1;
    }
    return status;
}
