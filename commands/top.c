// Third-Millennium Operating System - the top command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/top.edxi, started by the shell. It writes on
// standard output (1), errors on 2; main's value is the exit code.
// Built by ./build_apps.sh
//
// top [-n COUNT]: how the processors' time is shared, measured over each
// second: every process, the kernel's main loop, and how long the
// processors slept because nobody needed them. It refreshes every second
// until Ctrl+C (or COUNT times). Each processor's timer (100 ticks a
// second) charges the tick to whoever was running there when it came. A
// process's share is of one processor, as on Linux: with two processors
// the total can reach 200%.

#include "stdio.h"
#include "stdlib.h"
#include "unistd.h"
#include "string.h"

static proc_info_t *a, *b;       // the list a second ago and now (any length)

static void say(const char* s) { write(1, s, strlen(s)); }

// A number right-aligned in w columns
static void num(int v, int w) {
    char t[12], o[16];
    int k = 0, n = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 11);
    while (n + k < w) o[n++] = ' ';
    while (k) o[n++] = t[--k];
    o[n] = '\0';
    say(o);
}

// A share of the time, "12.5" from parts out of total
static void pct(uint32_t part, uint32_t total) {
    if (!total) total = 1;
    uint32_t tenths = (part * 1000 + total / 2) / total;
    num((int)(tenths / 10), 4);
    char d[3] = { '.', (char)('0' + tenths % 10), 0 };
    say(d);
    say("%");
}

int main(int argc, char** argv) {
    int count = -1;
    if (argc > 2 && strcmp(argv[1], "-n") == 0) count = atoi(argv[2]);
    int tty = isatty(1);
    sys_info_t s1, s2;
    sys_info(&s1);
    int na = proc_list_all(&a);
    while (count != 0) {
        sleep_ticks(100);                            // one second
        sys_info(&s2);
        int nb = proc_list_all(&b);
        uint32_t total = s2.uptime_ticks - s1.uptime_ticks;
        uint32_t kernel = s2.kernel_ticks - s1.kernel_ticks;
        uint32_t idle = s2.idle_ticks - s1.idle_ticks;
        // All the processors together: the first one's sleep, and the
        // others' idle loops
        // (the others' ticks as they counted them: their timers are
        // calibrated, not exactly 100 a second)
        uint32_t cpus = s2.cpus_online ? s2.cpus_online : 1;
        uint32_t all = total + (s2.cpus_ticks - s1.cpus_ticks);
        uint32_t all_idle = idle + (s2.cpus_idle_ticks - s1.cpus_idle_ticks);
        if (all_idle > all) all_idle = all;
        if (tty) say("\033[2J");
        // (at most 74 columns, the terminal's width)
        if (cpus > 1) { num((int)cpus, 1); say(" processors, last second: "); }
        else say("CPU over the last second: ");
        pct(all - all_idle, all);
        say(" busy, ");
        pct(all_idle, all);
        say(" asleep (nothing to do)\n");
        // With more processors: how much of their time went in waiting for
        // the kernel lock (one processor in the kernel at a time). Both
        // numbers scaled down so the percentage fits in 32 bits.
        if (cpus > 1 && s2.tsc_kc_tick) {
            uint32_t wait = s2.lock_wait_kc - s1.lock_wait_kc;
            uint32_t span = all * s2.tsc_kc_tick;
            say("Kernel lock: ");
            pct(wait >> 8, (span >> 8) ? span >> 8 : 1);
            say(" of the time spent waiting for it\n");
        }
        say("\n");
        say("  PID  CPU     TIME  NAME\n");
        say("    0");
        pct(kernel - idle, total);
        say("      -  kernel main loop\n");
        for (int i = 0; i < nb; i++) {
            if (b[i].state == 2) continue;           // ended
            uint32_t before = 0;
            for (int j = 0; j < na; j++) if (a[j].pid == b[i].pid && strcmp(a[j].name, b[i].name) == 0) before = a[j].cpu_ticks;
            num(b[i].pid, 5);
            // One process runs on one processor at a time: never more than
            // 100%. (The other processors' timers are calibrated against
            // the first one's and may tick a little often.)
            uint32_t used = b[i].cpu_ticks - before;
            pct(used > total ? total : used, total);
            num((int)(b[i].cpu_ticks / 100), 7);
            say("s  ");
            say(b[i].name);
            say("\n");
        }
        if (!tty || count > 0) say("\n");
        s1 = s2;
        if (a) free(a);
        a = b;
        na = nb;
        if (count > 0) count--;
    }
    return 0;
}
