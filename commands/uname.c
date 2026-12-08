// Third-Millennium Operating System - comando uname
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/uname.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// uname: il nome del sistema (al posto del vecchio "info" del terminale del
// kernel).

#include "stdio.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    print("III-Millennium OS 0.1 i686");
    print("by Alberto Sanfelice");
    return 0;
}
