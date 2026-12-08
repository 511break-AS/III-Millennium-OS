// Third-Millennium Operating System - Bench
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin), installed as /apps/bench.edxi.
//
// A measuring tool for the drawing: a window with the usual elements
// (buttons, text, a list, a text area, the rainbow bar moving) drawn again
// as fast as the system allows, without waiting for events. Every five
// seconds it shows how many frames per second it got, and writes it in the
// kernel's log ("dmesg | grep bench"). While it runs, "top" shows how the
// processor's time splits between it, the desktop that puts its window on
// the screen, and the kernel.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"

int main_win = 0;

static const char* items[] = { "Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf" };
static int choice = 2;
static int box = 1;

void cmd_nothing(void) { }

void main() {
    gui_set_window_size(520, 400);
    gui_set_window_min_size(520, 400);
    uint32_t start = get_ticks();
    int frames = 0, frame = 0;
    char result[64] = "Measuring...";
    int first = 1;

    while (1) {
        gui_poll_events();
        gui_set_context(main_win);
        if (first) {
            gui_textarea_set(0, "The quick brown fox jumps over the lazy dog.\n"
                                "Perch\xc3\xa9 costa 5 \xe2\x82\xac? \xc3\x88 cos\xc3\xac.\n"
                                "Line three\nLine four\nLine five");
            first = 0;
        }
        gui_clear();
        gui_text_bold(ANCHOR_TL, 16, 12, "Drawing speed", 0xFF000000);
        gui_text(ANCHOR_TL, 16, 36, result, 0xFF1C4E9A);
        gui_action_button(ANCHOR_TL, 16, 64, 110, 25, BUTTON_DEFAULT, 0xFF000000, "Button", cmd_nothing);
        gui_action_button(ANCHOR_TL, 136, 64, 110, 25, 0xFFE8E8E8, 0xFF000000, "Another", cmd_nothing);
        gui_checkbox(ANCHOR_TL, 270, 70, "A check box", &box);
        gui_listbox(ANCHOR_TL, 16, 106, 200, 130, 0, items, 7, &choice);
        gui_textarea(ANCHOR_TL, 232, 106, 270, 130, 0xFFFFFFFF, 0, 0);
        gui_progress(16, 254, 486, 26, (uint32_t)(frame % 100), 100, "");
        char n[16];
        itoa(frame, n, 10);
        gui_text(ANCHOR_TL, 16, 296, "Frame", 0xFF4A5566);
        gui_text(ANCHOR_TL, 70, 296, n, 0xFF4A5566);
        frame++;
        frames++;

        uint32_t now = get_ticks();
        if (now - start >= 500) {                   // five seconds
            int fps10 = (int)((uint32_t)frames * 1000 / (now - start));   // tenths of a frame per second
            char a[12], b[4];
            itoa(fps10 / 10, a, 10);
            b[0] = '.'; b[1] = (char)('0' + fps10 % 10); b[2] = 0;
            strcpy(result, a);
            strcat(result, b);
            strcat(result, " frames per second");
            char line[80];
            strcpy(line, "bench: ");
            strcat(line, result);
            print(line);                            // into the kernel's log
            frames = 0;
            start = now;
        }
        gui_yield_timeout(0);                       // draw again at once
    }
}
