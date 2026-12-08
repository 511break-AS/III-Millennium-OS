// Third-Millennium Operating System - comando theme
// Copyright (C) 2026  Alberto Sanfelice
// Licenza GPL v2 (vedi LICENSE.TXT)
//
// Un comando del terminale, come su Linux: un programma a se' in
// /system/sys_apps/commands/theme.edxi, lanciato dalla shell. Legge
// dall'ingresso standard (0), scrive sull'uscita (1) e gli errori sul 2;
// il valore di main e' il codice d'uscita (0 = riuscito).
// COMPILAZIONE: ./build_apps.sh
//
// theme [FILE.json]: without arguments, the theme in use; with a file,
// applies it. A name alone is looked for in /system/themes, and ".json" is
// added if missing (theme sea). Since 01-12-2026 sea is the only theme.
// Il kernel tiene il tema corrente; il desktop, avvisato, lo ricarica e lo
// dice a ogni finestra.

#include "stdio.h"
#include "unistd.h"
#include "string.h"

int main(int argc, char** argv) {
    char path[128];
    if (argc < 2) {
        theme_get(path);
        print(path);
        return 0;
    }
    if (strchr(argv[1], '/')) strcpy(path, argv[1]);
    else { strcpy(path, "/system/themes/"); strcat(path, argv[1]); }
    int n = strlen(path);
    if (n < 5 || strcmp(path + n - 5, ".json") != 0) strcat(path, ".json");
    if (theme_set(path) != 0) {
        write(2, "theme: ", 7); write(2, path, strlen(path));
        write(2, ": theme not found or not valid\n", 32);
        return 1;
    }
    int de = desktop_pid();
    if (de) {
        msg_t m;
        m.type = THEME_CHANGED;
        msg_send(de, &m);
    }
    return 0;
}
