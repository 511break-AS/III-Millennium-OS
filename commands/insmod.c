// Third-Millennium Operating System - comando insmod
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/insmod.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// insmod DRIVER: carica un driver .drv nel kernel.
// Lo esegue il kernel, nel suo ciclo principale (kcmd, syscall 60): guarda
// dentro il kernel o usa la rete, che aspetta guardando l'orologio. Qui si
// chiede e si stampa l'uscita.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static char out[4096];

int main(int argc, char** argv) {
    if (argc < 2) { write(2, "usage: insmod DRIVER.drv\n", 23); return 2; }
    int n = kcmd("insmod", argv[1], out, sizeof(out));
    if (n < 0) return 1;
    write(1, out, n);
    return 0;
}
