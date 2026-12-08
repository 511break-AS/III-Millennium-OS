// Third-Millennium Operating System - comando dmesg
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/dmesg.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// dmesg: i messaggi del kernel (avvio, driver, app chiuse per un errore),
// dal piu' vecchio. Prima finivano nel terminale del kernel.

#include "stdio.h"
#include "unistd.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    static char buf[16384];
    int n = klog_read(buf, sizeof(buf));
    write(1, buf, n);
    return 0;
}
