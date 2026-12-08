// Third-Millennium Operating System - Prova delle superfici condivise
// Copyright (C) 2026  Alberto Sanfelice

// COMPILAZIONE (header.bin: gli errori finiscono nel terminale)
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -I./antem_libc -c prova_finestra.c -o prova_finestra.o
// i686-elf-ld -T app_linker.ld prova_finestra.o stdio.o stdlib.o string.o gui_surface.o gfx_app.o -o prova_finestra.bin
// cat header.bin prova_finestra.bin > prova_finestra.edxi
// e2cp prova_finestra.edxi disk.img:/apps/prova_finestra.edxi
//
// Prova del passo B1 (strada B: superfici condivise). Serve il desktop come
// app (avvio con "de=app"). L'app crea una superficie, ci disegna da sola e
// avvisa il desktop, che la compone in una finestra:
//   - col tasto sinistro premuto disegna dove passa il mouse
//   - un tasto qualsiasi cambia il colore dello sfondo
//   - Esc chiude l'app, e la finestra sparisce
// Disegna a mano, pixel per pixel: i controlli veri (pulsanti, testi...)
// arriveranno nella libreria, nel passo B2.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"

#define W 300
#define H 200

static uint32_t* px;
static int surf;
static uint32_t surf_at;

static void sfondo(int tono) {
    for (int y = 0; y < H; y++) {
        uint32_t g = (uint32_t)(80 + y * 120 / H);
        uint32_t c = (tono % 3 == 0) ? (0xFF000000 | (40 << 16) | (g << 8) | 200)
                   : (tono % 3 == 1) ? (0xFF000000 | (200 << 16) | (g << 8) | 60)
                                     : (0xFF000000 | (g << 16) | (g << 8) | (g << 0));
        for (int x = 0; x < W; x++) px[y * W + x] = c;
    }
}

static void punto(int x, int y) {
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int a = x + dx, b = y + dy;
            if (a >= 0 && a < W && b >= 0 && b < H) px[b * W + a] = 0xFFFFFFFF;
        }
}

static void mostra(int de) {
    SURF_HD(surf_at)->version++;
    msg_t m;
    m.type = WIN_SHOW;
    m.data[0] = (uint32_t)surf;
    msg_send(de, &m);
}

void main() {
    int de = desktop_pid();
    if (de == 0) { print("This needs the desktop app (boot with de=app)."); return; }

    surf = surface_create(W, H, &surf_at);       // a fixed size: rows of W pixels
    if (surf < 0) { print("No surface available."); return; }
    px = SURF_PX(surf_at);

    surface_header_t* h = SURF_HD(surf_at);
    h->stride = W;
    h->w = W;
    h->h = H;
    const char* t = "Window test";
    int i = 0;
    while (t[i]) { h->title[i] = t[i]; i++; }
    h->title[i] = '\0';

    int tono = 0;
    sfondo(tono);
    h->magic = SURF_MAGIC;          // per ultimo: ora l'intestazione e' pronta
    mostra(de);

    msg_t m;
    while (1) {
        if (!msg_receive(&m, ATTESA_SEMPRE)) continue;
        if (m.from != de || (int)m.data[0] != surf) continue;
        if (m.type == WIN_MOUSE) {
            if (m.data[3] & 1) { punto((int)m.data[1], (int)m.data[2]); mostra(de); }
        } else if (m.type == WIN_KEY) {
            int sc = (int)m.data[1];
            if (sc == 0x01) return;                     // Esc
            if (!(sc & 0x80)) { tono++; sfondo(tono); mostra(de); }
        } else if (m.type == WIN_CLOSE) {
            return;
        }
    }
}
