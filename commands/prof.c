// Third-Millennium Operating System - the prof command
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A terminal command, as on Linux: a program of its own in
// /system/sys_apps/commands/prof.edxi, started by the shell. It writes on
// standard output (1), errors on 2; main's value is the exit code.
// Built by ./build_apps.sh
//
// prof PID [SECONDS]: where process PID spends its time. For SECONDS (5
// without it) the kernel notes, at every timer tick that finds PID running,
// the address it was at; prof then lists the addresses met most often,
// grouped by 64 bytes, with their share. Addresses from 0x40000010 up are
// the app's (the linker's map of the app tells which function each one is
// in); lower ones are the kernel's (in a syscall, or a page fault), marked
// "kernel" (i686-elf-nm myos.bin tells which function).

#include "stdio.h"
#include "stdlib.h"
#include "unistd.h"
#include "string.h"

#define MAXS 4096
static uint32_t s[MAXS];

static void say(const char* t) { write(1, t, strlen(t)); }
static void hex(uint32_t v) {
    char b[11] = "0x";
    for (int i = 0; i < 8; i++) { int d = (v >> (28 - 4 * i)) & 15; b[2 + i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[10] = 0;
    say(b);
}

int main(int argc, char** argv) {
    if (argc < 2) { say("usage: prof PID [SECONDS]\n"); return 2; }
    int pid = atoi(argv[1]), sec = argc > 2 ? atoi(argv[2]) : 5;
    if (sec < 1) sec = 1;
    if (profile_start(pid) != 0) { say("prof: cannot start\n"); return 1; }
    sleep_ticks((uint32_t)sec * 100);
    int n = profile_stop(s, MAXS);
    if (n > MAXS) n = MAXS;
    if (n <= 0) { say("prof: no samples (is the process running?)\n"); return 1; }
    // Into groups of 64 bytes, then sorted by how many samples (selection)
    for (int i = 0; i < n; i++) s[i] &= ~63u;
    static uint32_t key[MAXS]; static int cnt[MAXS];
    int k = 0;
    for (int i = 0; i < n; i++) {
        int j = 0;
        while (j < k && key[j] != s[i]) j++;
        if (j == k) { key[k] = s[i]; cnt[k] = 0; k++; }
        cnt[j]++;
    }
    char b[16];
    itoa(n, b, 10);
    say(b); say(" samples\n");
    for (int line = 0; line < 25 && line < k; line++) {
        int best = line;
        for (int j = line + 1; j < k; j++) if (cnt[j] > cnt[best]) best = j;
        uint32_t tk = key[line]; int tc = cnt[line];
        key[line] = key[best]; cnt[line] = cnt[best];
        key[best] = tk; cnt[best] = tc;
        itoa(cnt[line] * 100 / n, b, 10);
        int l = strlen(b);
        while (l++ < 3) say(" ");
        say(b); say("%  ");
        hex(key[line]);
        if (key[line] < 0x40000000u) say("  kernel");
        say("\n");
    }
    return 0;
}
