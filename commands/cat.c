// Third-Millennium Operating System - comando cat
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/cat.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// cat [FILE...]: copia i file sull'uscita, uno dopo l'altro. Senza file
// copia l'ingresso: e' cosi' che sta in mezzo a un tubo.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

static char buf[4096];

int main(int argc, char** argv) {
    if (argc < 2) {
        int n;
        while ((n = read(0, buf, sizeof(buf))) > 0) write(1, buf, n);
        return 0;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        uint32_t size = 0, letti = 0;
        int n = load_file_part(argv[i], buf, 0, sizeof(buf), &size);
        if (n < 0) {
            write(2, "cat: ", 5); write(2, argv[i], strlen(argv[i]));
            write(2, ": no such file\n", 19);
            status = 1;
            continue;
        }
        // Il file si legge a pezzi: puo' essere piu' grande del buffer
        while (n > 0) {
            write(1, buf, n);
            letti += n;
            if (letti >= size) break;
            n = load_file_part(argv[i], buf, letti, sizeof(buf), &size);
        }
    }
    return status;
}
