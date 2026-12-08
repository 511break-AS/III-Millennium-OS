// Third-Millennium Operating System - comando clear
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/clear.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// clear: pulisce lo schermo del terminale, con la sequenza ANSI di Linux.

#include "unistd.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    write(1, "\x1b[2J\x1b[H", 7);
    return 0;
}
