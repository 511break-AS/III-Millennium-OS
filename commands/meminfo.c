// Third-Millennium Operating System - comando meminfo
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/meminfo.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// meminfo: la memoria del sistema: l'heap del kernel e la RAM delle app.

#include "stdio.h"
#include "unistd.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    sys_info_t s;
    sys_info(&s);
    print("Kernel heap:");
    printf("  used  %d KB\n", s.heap_used / 1024);
    printf("  free  %d KB\n", s.heap_free / 1024);
    print("App RAM (4 KB pages):");
    printf("  used  %d MB\n", s.frames_used / 256);
    printf("  free  %d MB\n", s.frames_free / 256);
    return 0;
}
