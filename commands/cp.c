// Third-Millennium Operating System - comando cp
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/cp.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// cp ORIGINE DESTINAZIONE: copia un file. Se la destinazione e' una cartella,
// il file ci finisce dentro con lo stesso nome.

#include "stdio.h"
#include "unistd.h"
#include "string.h"
#include "fcntl.h"

static void errore(const char* cmd, const char* chi, const char* cosa) {
    write(2, cmd, strlen(cmd)); write(2, ": ", 2);
    write(2, chi, strlen(chi)); write(2, ": ", 2);
    write(2, cosa, strlen(cosa)); write(2, "\n", 1);
}

static char buf[4096];

// Copia src in dst; 0 se riesce. La usa anche mv.
int copia(const char* src, const char* dst) {
    int t; uint32_t sz;
    char dest[256];
    strcpy(dest, dst);
    if (file_stat(dst, &t, &sz) == 0 && t == 1) {     // dentro una cartella
        const char* nome = strrchr(src, '/') ? strrchr(src, '/') + 1 : src;
        int n = strlen(dest);
        if (n && dest[n - 1] != '/') strcat(dest, "/");
        strcat(dest, nome);
    }
    if (file_stat(src, &t, &sz) != 0) { errore("cp", src, "no such file"); return 1; }
    if (t == 1) { errore("cp", src, "is a folder"); return 1; }
    int in = open(src, O_RDONLY);
    if (in < 0) { errore("cp", src, "cannot read"); return 1; }
    int out = open(dest, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) { close(in); errore("cp", dest, "cannot write"); return 1; }
    int n;
    while ((n = read(in, buf, sizeof(buf))) > 0) write(out, buf, n);
    close(in);
    close(out);                  // qui il file va su disco
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 3) { write(2, "usage: cp SOURCE DESTINATION\n", 29); return 2; }
    return copia(argv[1], argv[2]);
}
