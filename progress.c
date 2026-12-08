// Third-Millennium Operating System - Demo della barra di avanzamento
// Copyright (C) 2026  Alberto Sanfelice

// COMPILAZIONE + CONVERSIONE + INSTALLAZIONE
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -c antem_libc/stdio.c -o stdio.o
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -c antem_libc/stdlib.c -o stdlib.o
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -c antem_libc/string.c -o string.o
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -I./antem_libc -c progress.c -o progress.o
// i686-elf-ld -T app_linker.ld progress.o stdio.o stdlib.o string.o gui_surface.o gfx_app.o -o progress.bin
// cat header_gui.bin progress.bin > progress.edxi
// e2cp progress.edxi disk.img:/apps/progress.edxi
//
// Premendo Start la barra arcobaleno si riempie in 10 secondi esatti,
// misurati sull'orologio del kernel.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"

int main_win = 0;

// ==========================================
// LA DEMO
// ==========================================
#define DURATA   1000          // 10 secondi, a 100 battiti al secondo
#define PASSO    2             // un fotogramma ogni 2 battiti: 50 al secondo

static int      running = 0;   // 1 mentre la barra avanza
static int      done = 0;      // 1 quando ha raggiunto il 100%
static uint32_t start_tick = 0;

void cmd_start(void) {
    if (running) return;       // gia' in corso: il pulsante non fa nulla
    start_tick = get_ticks();
    running = 1;
    done = 0;
}

void main() {
    gui_set_window_size(360, 190);
    gui_set_window_min_size(360, 190);

    while (1) {
        gui_poll_events();

        // Quanto tempo e' passato, in millesimi della durata totale
        uint32_t permille = done ? 1000 : 0;
        if (running) {
            uint32_t elapsed = get_ticks() - start_tick;
            if (elapsed >= DURATA) { elapsed = DURATA; running = 0; done = 1; }
            permille = elapsed * 1000 / DURATA;
        }

        // La percentuale da scrivere al centro della barra
        char pct[8];
        int p = (int)(permille / 10), n = 0;
        if (p >= 100) pct[n++] = '1';
        if (p >= 10)  pct[n++] = (char)('0' + (p / 10) % 10);
        pct[n++] = (char)('0' + p % 10);
        pct[n++] = '%';
        pct[n] = '\0';

        gui_set_context(main_win);
        gui_clear();

        gui_text_bold(ANCHOR_TL, 16, 14, "Progress bar...", 0xFF000000);
        gui_progress(16, 44, 320, 26, permille, 1000, (running || done) ? pct : "");

        const char* stato = running ? "Loading..."
                          : done    ? "Completed!"
                                    : "Press Start to begin.";
        gui_text_bold(ANCHOR_TL, 16, 80, stato, 0xFF4A5566);

        gui_action_button(ANCHOR_TL, 126, 110, 100, 28,
                          running ? 0xFFC9CCD2 : BUTTON_DEFAULT, 0xFF000000,
                          done ? "Again" : "Start", cmd_start);

        // Mentre la barra avanza ci si risveglia da soli 50 volte al secondo;
        // da ferma si dorme fino al prossimo clic, senza consumare nulla
        if (running) gui_yield_timeout(PASSO);
        else         gui_yield();
    }
}
