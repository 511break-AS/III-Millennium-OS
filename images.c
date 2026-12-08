// Third-Millennium Operating System - Images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin), installed as /apps/images.edxi.
//
// Shows an image (SVG, BMP) as large as the window allows, keeping its
// proportions. All the work is done by the library's image view
// (gui_imageview): anchored with ANCHOR_FILL it follows the window when it
// grows and shrinks, and draws the image again, sharp, at every size.
// File > Open picks the file (it starts in /system/icons); a path on the
// command line opens it at once.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"

int main_win = 0;

#define MARGIN 8
#define STATUS_H 24                  // the line at the bottom with the file name

static char path[256] = "";

void cmd_open(void) {
    char p[256];
    strcpy(p, path[0] ? path : "/system/icons");
    if (gui_file_open("Open an image", p, sizeof(p))) strcpy(path, p);
}

void cmd_quit(void) { exit(0); }

static menu_item_t file_menu[] = {
    { "Open...", cmd_open },
    { "Quit",    cmd_quit },
};

int main(int argc, char** argv) {
    gui_set_window_size(420, 380);
    gui_set_window_min_size(200, 160);
    if (argc > 1) strncpy(path, argv[1], sizeof(path) - 1);

    while (1) {
        gui_poll_events();
        gui_set_context(main_win);
        gui_clear();
        gui_menu("File", file_menu, 2);

        // The view: margins on every side, the status line below it
        int shown = gui_imageview(0, ANCHOR_FILL, MARGIN, MARGIN, MARGIN, MARGIN + STATUS_H, path);

        const char* status = !path[0] ? "Open an image with File > Open." : (shown ? path : "This file is not an image the system can read.");
        gui_text(ANCHOR_BL, MARGIN, 6, status, 0xFF4A5566);

        gui_yield();
    }
    return 0;
}
