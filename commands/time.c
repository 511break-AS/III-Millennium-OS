// Third-Millennium Operating System - comando time
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/time.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// time: data e ora dall'orologio della scheda madre, e da quanto il sistema
// e' acceso.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    rtc_time_t t;
    get_time(&t);
    sys_info_t s;
    sys_info(&s);
    unsigned int sec = s.uptime_ticks / 100;
    // Due cifre per ciascuno (printf non conosce "%02d")
    char r[40];
    int v[6] = { t.day, t.month, t.year, t.hour, t.minute, t.second };
    const char* sep = "//\0::";
    int k = 0;
    for (int i = 0; i < 6; i++) {
        if (i == 2) { r[k++] = '2'; r[k++] = '0'; }
        r[k++] = (char)('0' + (v[i] / 10) % 10);
        r[k++] = (char)('0' + v[i] % 10);
        if (i < 5) r[k++] = (i == 2) ? ' ' : sep[i];
    }
    r[k] = '\0';
    print(r);
    printf("up for %d min %d s\n", sec / 60, sec % 60);
    return 0;
}
