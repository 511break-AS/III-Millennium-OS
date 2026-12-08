// Third-Millennium Operating System - comando desktop
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/desktop.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// desktop: avvia il desktop (/system/de.edxi) e aspetta che finisca, come
// startx su Linux. Il desktop prende lo schermo alla console; con Ctrl+F12
// esce, lo schermo torna alla console e qui si torna al prompt.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

#define DESKTOP "/system/de.edxi"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    if (desktop_pid() > 0) {
        const char* e = "desktop: the desktop is already running\n";
        write(2, e, strlen(e));
        return 1;
    }
    int pid = spawn(DESKTOP, "de", -1, -1, -1);
    if (pid < 0) {
        const char* e = "desktop: cannot find " DESKTOP "\n";
        write(2, e, strlen(e));
        return 1;
    }
    int codice = 0;
    waitpid(pid, &codice);
    return 0;
}
