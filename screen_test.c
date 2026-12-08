// Third-Millennium Operating System - Prova dello schermo come app
// Copyright (C) 2026  Alberto Sanfelice

// COMPILAZIONE (app da terminale: header.bin, cosi' gli errori si leggono)
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -I./antem_libc -c prova_schermo.c -o prova_schermo.o
// i686-elf-ld -T app_linker.ld prova_schermo.o stdio.o stdlib.o string.o gui_surface.o gfx_app.o -o prova_schermo.bin
// cat header.bin prova_schermo.bin > prova_schermo.edxi
// e2cp prova_schermo.edxi disk.img:/apps/prova_schermo.edxi
//
// Prova della tappa 2 del desktop fuori dal kernel. Prende lo schermo e
// disegna da sola nel framebuffer:
//   - il riquadro in alto e' verde se i messaggi mandati a se stessa sono
//     tornati giusti, rosso se no
//   - il quadratino bianco segue il mouse; diventa giallo col tasto sinistro
//   - ogni tasto premuto aggiunge una tacca in basso
//   - il quadratino in alto a destra cambia colore ogni mezzo secondo senza
//     eventi: prova che l'attesa con scadenza funziona
// Esc chiude l'app e lo schermo torna al desktop del kernel.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"

#define SFONDO 0xFF203048
#define LATO   10

static display_info_t d;

static void rett(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > d.width)  w = d.width - x;
    if (y + h > d.height) h = d.height - y;
    for (int j = 0; j < h; j++) {
        uint32_t* riga = d.fb + (y + j) * (d.pitch / 4) + x;
        for (int i = 0; i < w; i++) riga[i] = c;
    }
}

// Manda tre messaggi a se stessa e li rilegge: devono tornare uguali e in
// ordine. Poi la casella deve essere vuota e un pid inesistente rifiutato.
static int prova_messaggi(void) {
    int io = get_pid();
    msg_t m;
    for (int i = 0; i < 3; i++) {
        m.type = 10 + i;
        m.data[0] = i * 111;
        if (msg_send(io, &m) != 0) return 0;
    }
    for (int i = 0; i < 3; i++) {
        if (!msg_receive(&m, 0)) return 0;
        if (m.from != io || m.type != 10 + i || m.data[0] != (uint32_t)(i * 111)) return 0;
    }
    if (msg_receive(&m, 0)) return 0;          // casella vuota
    if (msg_send(15, &m) != -1) return 0;      // nessun processo 15
    return 1;
}

void main() {
    print("Screen test as an app. Esc to quit.");
    int messaggi_ok = prova_messaggi();
    print(messaggi_ok ? "Messages: OK" : "Messages: ERROR");

    if (display_take(&d) != 0) {
        print("The screen already belongs to another app.");
        return;
    }

    rett(0, 0, d.width, d.height, SFONDO);
    rett(20, 20, 200, 40, messaggi_ok ? 0xFF30C050 : 0xFFD03030);

    int x = d.width / 2, y = d.height / 2;
    int tasti = 0, battito = 0;
    uint32_t colore = 0xFFFFFFFF;
    rett(x, y, LATO, LATO, colore);

    input_event_t ev[32];
    while (1) {
        int n = input_wait(ev, 32, 50);           // mezzo secondo al massimo
        if (n == 0) {
            battito = !battito;
            rett(d.width - 60, 20, 40, 40, battito ? 0xFF80A0FF : 0xFF404860);
            continue;
        }
        for (int i = 0; i < n; i++) {
            if (ev[i].type == INPUT_MOUSE) {
                rett(x, y, LATO, LATO, SFONDO);   // via il quadratino vecchio
                x += ev[i].dx;
                y -= ev[i].dy;                    // il mouse conta verso l'alto
                if (x < 0) x = 0;
                if (y < 0) y = 0;
                if (x > d.width - LATO)  x = d.width - LATO;
                if (y > d.height - LATO) y = d.height - LATO;
                colore = (ev[i].buttons & 1) ? 0xFFFFD040 : 0xFFFFFFFF;
                rett(x, y, LATO, LATO, colore);
            } else if (ev[i].type == INPUT_KEY) {
                if (ev[i].scancode == 0x01) return;           // Esc premuto
                if (!(ev[i].scancode & 0x80) && tasti < 60) { // solo le pressioni
                    rett(20 + tasti * 16, d.height - 40, 10, 20, 0xFFE0E0E0);
                    tasti++;
                }
            }
        }
    }
}
