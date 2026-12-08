// Third-Millennium Operating System - comando echo
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/echo.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// echo PAROLE...: scrive le parole separate da uno spazio, e va a capo.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (i > 1) write(1, " ", 1);
        write(1, argv[i], strlen(argv[i]));
    }
    write(1, "\n", 1);
    return 0;
}
