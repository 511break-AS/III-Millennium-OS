// Third-Millennium Operating System - antem_libc
// Copyright (C) 2026  Alberto Sanfelice
//
// Interno alla libreria: il ponte fra le funzioni gui_* di stdio.c e la
// superficie della finestra (gui_surface.c). Le app non lo includono.

#ifndef GUI_SURFACE_H
#define GUI_SURFACE_H

#include "stdio.h"

// Un elemento grafico come lo manda l'app (stessa forma di gui_element_t nel
// kernel, syscall 7)
typedef struct {
    int type; int x, y, w, h; unsigned int c1, c2; char text[256];
} gui_el_t;

// Prepara la superficie della finestra alla prima chiamata e restituisce 1.
// Senza un desktop l'app non avrebbe dove disegnare: scrive perche' e si
// chiude (exit), quindi chi la chiama puo' contare sulla superficie.
int  gs_on(void);

// Nel tipo dell'elemento, come gli ancoraggi (0x100, 0x200) e il grassetto
// (0x400): l'elemento e' disattivato (gui_enabled(0))
#define GUI_OFF 0x0800

// Il menu a tendina (elemento 11): il pulsante e' alto GS_DD_H, ogni voce
// GS_DD_ITEM_H (come POPUP_ITEM_H in gfx.h). La tendina si apre sotto il
// pulsante, o sopra se sotto non ci sta. Lo usano sia il disegno sia
// stdio.c per capire su quale voce si e' cliccato: la regola e' una sola.
// y e h sono quelli del pulsante, win_h l'altezza della finestra.
#define GS_DD_H      22
#define GS_DD_ITEM_H 20
static inline int gs_dd_list_y(int y, int h, int n, int win_h) {
    int lh = n * GS_DD_ITEM_H + 8;
    int area_h = win_h - 33;                  // la tela: la finestra meno la cornice
    if (y + h + 2 + lh > area_h && y - 2 - lh >= 0) return y - 2 - lh;
    return y + h + 2;
}

// win e' il numero della finestra come lo usa l'app (current_gui_window):
// 0 la finestra madre, gli altri le finestre figlie
void gs_add(int win, const gui_el_t* el);            // come la syscall 7
void gs_set_size(int win, int w, int h);             // come la syscall 16
void gs_set_min(int win, int w, int h);              // come la syscall 19
void gs_get_size(int win, int* w, int* h);           // come la syscall 9
void gs_get_text(int win, int idx, char* dest);      // come la syscall 11
void gs_ta_write(int win, int idx, const char* text, int append);  // 20 e 22
void gs_ta_read(int win, int idx, char* dest, int max);
int gs_ta_length(int win, int idx);            // 21
int  gs_spawn(const char* title, int w, int h);      // come la syscall 14
// La syscall 17: il menu numero slot della finestra. items ha count voci da
// 32 caratteri, in UTF-8 come le scrive l'app
void gs_menu(int win, int slot, const char* title, const char (*items)[32], int count);
// La syscall 18: la voce di menu scelta (menu * 100 + voce), -1 se nessuna;
// si legge una volta sola
int  gs_menu_action(int win);
int  gs_is_open(int win);
// Per i dialoghi (gui_dialog.c): la finestra modale (-1 nessuna), la
// chiusura di una finestra figlia, il fuoco a un elemento
void gs_modal(int win);
void gs_close_win(int win);
void gs_raise_win(int win);
void gs_set_kind(int win, int kind);
void gs_focus(int win, int el, int cursor);
// Image views (element 13): draws the file at w x h if it changed; 1 if
// there is an image to show
int gs_imageview(int win, int idx, const char* path, int w, int h);
// Gli elenchi (elemento 12): le voci del giro, e cosa e' successo (0 niente,
// 1 scelta cambiata, 2 doppio clic o Invio), con la scelta in *sel
void gs_lb_items(int win, int idx, const char** items, int count, int app_sel);
int  gs_lb_event(int win, int idx, int* sel);                            // come la syscall 15
void gs_mouse(int* x, int* y, int* clicked, int* win_id);   // come la syscall 5
char gs_key(void);                                   // come la syscall 8
int gs_key_pressed(int win);                          // gui_key_pressed
// Disegna le finestre, le mostra al desktop e aspetta un evento, al piu'
// timeout battiti (ATTESA_SEMPRE = senza limite): come le syscall 6 e 26
void gs_yield(uint32_t timeout);

#endif
