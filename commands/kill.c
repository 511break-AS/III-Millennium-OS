// Third-Millennium Operating System - the kill command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/kill.edxi, started by the shell. It writes on
// standard output (1), errors on 2; main's value is the exit code.
// Built by ./build_apps.sh
//
// kill [-SIGNAL] PID...  sends a signal to processes (a negative PID is a
//                        process group). Without one, SIGTERM: a polite
//                        request to end, which a program may catch (to
//                        save its work). -9 or -KILL ends it at once.
//                        SIGNAL is a name (TERM, SIGTERM) or a number.
// kill -l                lists the signals.

#include "stdio.h"
#include "stdlib.h"
#include "unistd.h"
#include "string.h"
#include "signal.h"

static void say(int fd, const char* s) { write(fd, s, strlen(s)); }

int main(int argc, char** argv) {
    if (argc < 2) { say(2, "usage: kill [-SIGNAL] PID...   kill -l\n"); return 2; }
    if (strcmp(argv[1], "-l") == 0) {
        for (int i = 1; i < 32; i++) {
            char n[12];
            itoa(i, n, 10);
            say(1, n); say(1, ") SIG"); say(1, signal_name(i)); say(1, "\n");
        }
        return 0;
    }
    int sig = SIGTERM, first = 1;
    if (argv[1][0] == '-' && !(argv[1][1] >= '0' && argv[1][1] <= '9' && argc == 2)) {
        sig = signal_number(argv[1] + 1);
        if (sig < 0) { say(2, "kill: "); say(2, argv[1] + 1); say(2, ": no such signal\n"); return 2; }
        first = 2;
    }
    if (first >= argc) { say(2, "usage: kill [-SIGNAL] PID...\n"); return 2; }
    int status = 0;
    for (int i = first; i < argc; i++) {
        if (kill(atoi(argv[i]), sig) != 0) {
            say(2, "kill: "); say(2, argv[i]); say(2, ": no such process\n");
            status = 1;
        }
    }
    return status;
}
