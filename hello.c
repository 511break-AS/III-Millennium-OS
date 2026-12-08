// Third-Millennium Operating System - Hello
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A tiny app that only smiles: a window with ":)" in bold in its middle.
// It exists to have a sixteenth app, so the Main menu has a second page to
// slide to (06-12-2026). Built as Hello.edxi (build_apps.sh), so the window
// and the menu say Hello; its icon, a smiling face, is made by
// tools/hello_icon.py.

#include "antem_libc/stdio.h"

int main_win = 0;

int main(void) {
    if (gui_single_instance()) return 0;
    gui_set_window_size(260, 150);
    gui_set_window_min_size(200, 110);
    while (1) {
        gui_poll_events();
        gui_set_context(main_win);
        gui_clear();
        gui_text_bold(ANCHOR_CC, 0, 0, ":)", 0xFF101418);
        gui_yield();
    }
    return 0;
}
