// Third-Millennium Operating System - tcc, the Tiny C Compiler, as a command
// A fork of the Tiny C Compiler (TCC) by Fabrice Bellard (LGPL, see COPYING).
// This file: Copyright (C) 2026  Alberto Sanfelice, GPL v2.
//
//   tcc [-gui] [-o OUT.edxi] [tcc options] FILE.c ...
//
// compiles FILE.c (and the others) into a program of the system: the code
// is linked for 0x40000010, right after the 16-byte EDXI header, as
// app_linker.ld does, with crt0.o first (its first instruction jumps to
// antem_libc's _start), then the system's library (libantem.a) and tcc's
// own helpers (libtcc1.a: 64-bit divisions and conversions). tcc writes
// a flat binary whose first 16 bytes are empty (the page starts at
// 0x40000000): the header takes their place. -gui marks it as an app with a
// window (header_gui.bin), otherwise a terminal program (header.bin).
// With -c, -E or -ar tcc works as usual (objects, preprocessing, archives).
//
// Built by build_tcc.sh with the C library of am-tcc/port, not antem_libc.

#include "port/include/stdio.h"
#include "port/include/stdlib.h"
#include "port/include/string.h"

#define main tcc_main
#include "tcc.c"
#undef main

#define LIBDIR "/system/lib/tcc"

// port.c keeps a file written to this path in memory instead of the disk
extern const char *port_capture_path;
extern char *port_capture_data;
extern size_t port_capture_size;

// The GCC names antem_libc's headers use, as they are on i386; va_list is
// a pointer to the arguments on the stack, as for gcc, so a program
// compiled by tcc can pass one to the library's vsnprintf
static const char *predefs[] = {
    "-D__INT8_TYPE__=signed char", "-D__UINT8_TYPE__=unsigned char",
    "-D__INT16_TYPE__=short", "-D__UINT16_TYPE__=unsigned short",
    "-D__INT32_TYPE__=int", "-D__UINT32_TYPE__=unsigned int",
    "-D__INT64_TYPE__=long long", "-D__UINT64_TYPE__=unsigned long long",
    "-D__INTPTR_TYPE__=int", "-D__UINTPTR_TYPE__=unsigned int",
    "-D__builtin_va_list=char*",
    "-D__builtin_va_start(ap,last)=((ap)=((char*)&(last))+((sizeof(last)+3)&~3))",
    "-D__builtin_va_arg(ap,t)=(*(t*)(((ap)+=((sizeof(t)+3)&~3))-((sizeof(t)+3)&~3)))",
    "-D__builtin_va_end(ap)=((void)0)",
    "-D__THIRD_MILLENNIUM__=1",
};

static void usage(void) {
    printf("Usage: tcc [-gui] [-o OUT.edxi] [options] FILE.c ...\n"
           "Compiles C files into a program of the system (.edxi).\n"
           "  -gui      an app with a window (otherwise a terminal program)\n"
           "  -o FILE   the program's name (default: the first file's, .edxi)\n"
           "  -c, -E    an object file, or the preprocessed text (as tcc does)\n"
           "  -I DIR, -D NAME[=VALUE], -L DIR, -lNAME, -Wall, -g ...\n"
           "See man tcc.\n");
}

int main(int argc, char **argv) {
    int gui = 0, plain = 0, nfiles = 0;
    const char *out = 0, *first = 0;
    if (argc < 2) { usage(); return 1; }
    // tcc -ar (archives) wants to be the first option: as it is
    if (!strcmp(argv[1], "-ar")) return tcc_main(argc, argv);
    // a first look: our own options, and whether tcc should work as usual
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-gui")) gui = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help") || !strcmp(a, "-help")) { usage(); return 0; }
        else if (!strcmp(a, "-c") || !strcmp(a, "-E") || !strcmp(a, "-ar") || !strcmp(a, "-v") || !strcmp(a, "-vv")) plain = 1;
        else if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (a[0] == '-' && (a[1] == 'I' || a[1] == 'D' || a[1] == 'U' || a[1] == 'L') && !a[2] && i + 1 < argc) i++;
        else if (a[0] != '-') { if (!first) first = a; nfiles++; }
    }

    // the new command line for tcc
    int max = argc + 40;
    char **av = tcc_malloc(sizeof(char *) * max);
    int n = 0;
    av[n++] = "tcc";
    av[n++] = "-nostdinc";
    av[n++] = "-I" LIBDIR "/include";          // tcc's stdarg.h, stddef.h, float.h...
    av[n++] = "-I/system/include";             // the system's library
    for (unsigned k = 0; k < sizeof predefs / sizeof *predefs; k++) av[n++] = (char *)predefs[k];
    if (plain) {
        for (int i = 1; i < argc; i++) if (strcmp(argv[i], "-gui")) av[n++] = argv[i];
        av[n] = 0;
        return tcc_main(n, av);
    }
    if (!nfiles) { fprintf(stderr, "tcc: no input files\n"); return 1; }

    char outname[512];
    if (out) snprintf(outname, sizeof outname, "%s", out);
    else {
        // FILE.c -> FILE.edxi, in the current folder
        const char *b = strrchr(first, '/');
        b = b ? b + 1 : first;
        snprintf(outname, sizeof outname, "%s", b);
        char *dot = strrchr(outname, '.');
        if (dot) *dot = 0;
        strcat(outname, ".edxi");
    }

    av[n++] = "-nostdlib";
    av[n++] = "-static";
    av[n++] = "-Wl,-Ttext=0x40000010";
    av[n++] = "-Wl,--oformat=binary";
    av[n++] = LIBDIR "/crt0.o";                // first: its code is the first byte
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-gui")) continue;
        if (!strcmp(argv[i], "-o")) { i++; continue; }
        av[n++] = argv[i];
    }
    av[n++] = LIBDIR "/libantem.a";
    av[n++] = LIBDIR "/libtcc1.a";
    av[n++] = "-o";
    av[n++] = "/tcc.out";                      // never written: captured below
    av[n] = 0;

    port_capture_path = "/tcc.out";
    int r = tcc_main(n, av);
    if (r != 0) return r;
    if (!port_capture_data || port_capture_size <= 16) {
        fprintf(stderr, "tcc: nothing was produced\n");
        return 1;
    }

    // the header in place of the first 16 bytes (zeros: 0x40000000-0x4000000F)
    unsigned char *d = (unsigned char *)port_capture_data;
    // The kernel starts a program at 0x40000010, but tcc aligns .text as
    // its objects ask (gcc's want 64 bytes): the code may start a little
    // later, after zeros. crt0's jump is the first byte that is not zero;
    // a jump to it goes at 0x10.
    size_t at = 16;
    while (at < port_capture_size && d[at] == 0) at++;
    if (at >= port_capture_size) { fprintf(stderr, "tcc: no code in the output\n"); return 1; }
    if (at > 16) {
        if (at < 16 + 5) { fprintf(stderr, "tcc: unexpected layout\n"); return 1; }
        int rel = (int)at - (16 + 5);
        d[16] = 0xE9;                          // jmp rel32
        memcpy(d + 17, &rel, 4);
    }
    memset(d, 0, 16);
    d[0] = 'E'; d[1] = 'D'; d[2] = 'X'; d[3] = 'I';
    d[4] = gui ? 1 : 0;                        // 1: an app with a window
    d[5] = 1;                                  // ring 3
    FILE *f = fopen(outname, "w");
    if (!f || fwrite(d, 1, port_capture_size, f) != port_capture_size || fclose(f) != 0) {
        fprintf(stderr, "tcc: cannot write %s\n", outname);
        return 1;
    }
    printf("%s: %u bytes\n", outname, (unsigned)port_capture_size);
    return 0;
}
