// Third-Millennium Operating System - comando rmdir
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/rmdir.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// rmdir CARTELLA...: toglie le cartelle vuote (per quelle piene: rm -r).

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static void errore(const char* cmd, const char* chi, const char* cosa) {
    write(2, cmd, strlen(cmd)); write(2, ": ", 2);
    write(2, chi, strlen(chi)); write(2, ": ", 2);
    write(2, cosa, strlen(cosa)); write(2, "\n", 1);
}

int main(int argc, char** argv) {
    if (argc < 2) { write(2, "usage: rmdir FOLDER...\n", 23); return 2; }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int t; uint32_t sz;
        if (file_stat(argv[i], &t, &sz) != 0 || t != 1) { errore("rmdir", argv[i], "not a folder"); status = 1; continue; }
        if (rmdir(argv[i]) != 0) { errore("rmdir", argv[i], "not empty"); status = 1; }
    }
    return status;
}
