// Third-Millennium Operating System - comando arping
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/arping.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// arping: chiede via ARP l'indirizzo del Mac (10.0.2.2).
// Lo esegue il kernel, nel suo ciclo principale (kcmd, syscall 60): guarda
// dentro il kernel o usa la rete, che aspetta guardando l'orologio. Qui si
// chiede e si stampa l'uscita.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static char out[4096];

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    int n = kcmd("arping", 0, out, sizeof(out));
    if (n < 0) return 1;
    write(1, out, n);
    return 0;
}
