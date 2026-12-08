// Third-Millennium Operating System - antem_libc
// Copyright (C) 2026  Alberto Sanfelice

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; version 2
// of the License.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, see
// <https://www.gnu.org/licenses/>.

// COMPILAZIONE (con gfx.c compilato per le app; i comandi completi sono in
// CLAUDE.md)
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c antem_libc/gui_surface.c -o gui_surface.o
//
// LA FINESTRA DELL'APP COME SUPERFICIE (strada B, passo B2)
// La finestra la disegna l'app stessa, qui, nella sua superficie, con gfx.c,
// e il desktop la mostra. Le funzioni gui_* di stdio.c chiamano gs_*. Una
// volta lo facevano il desktop del kernel (syscall 5-9, 16 e 19) e
// render_app_gui: le parti di disegno vengono da li', con gli stessi nomi.
//
// Il desktop manda il mouse e i tasti con i messaggi WIN_MOUSE e WIN_KEY,
// con le coordinate relative all'area interna (la "tela"). Le misure sono
// quelle del kernel: la finestra e' larga w e alta h cornice compresa; la tela
// parte da (1, 32) ed e' grande (w - 2) x (h - 33); gli elementi partono da
// (4, 32), cioe' 3 pixel dentro la tela.
//
// Per ora: pannelli, pulsanti, testi, display di vetro, barra arcobaleno,
// immagini, caselle di spunta, pulsanti di scelta e menu a tendina; campi di
// testo solo disegnati. Aree di testo, menu della barra e
// finestre figlie arriveranno (passi B2b e B4).

#include "gfx.h"
#include "stdio.h"
#include "stdlib.h"
#include "gui_surface.h"
#include "unistd.h"
#include "string.h"
#include "image.h"
#include "latin9.h"

#define TELA_X     1      // la tela dentro la finestra
#define TELA_Y     32
#define EL_X       4      // gli elementi dentro la finestra
#define EL_Y       32

static int gs_state = 0;          // 0 da preparare, 1 pronta, -1 niente desktop
static int gs_de = 0;             // pid del desktop

// ---- AREE DI TESTO (come textarea_t nel kernel) ----
#define TA_MAX    4       // aree di testo per finestra
#define TA_FIRST  1024    // a text area's first buffer; it doubles as it fills
                          // (03-12-2026: before, 8192 characters at most)
#define TA_LINE_H 16      // altezza di una riga
#define TA_SB_W   20      // larghezza della barra di scorrimento
#define TA_GUTTER 38      // the column of line numbers (TEXTAREA_CODE)

typedef struct {
    char* buf;            // 0 = non ancora creata
    int   len;
    int   cursor;         // posizione del cursore nel testo
    int   scroll;         // prima riga visibile, dopo l'andata a capo
    int   follow;         // 1 = il cursore si e' mosso: il disegno lo porta in vista
    int   cap;            // the buffer's size, the terminator excluded
    unsigned int ver;     // changes with the text: the frame's signature reads it
    int   hscroll;        // TEXTAREA_HSCROLL: how far it is scrolled sideways (pixels)
    // which bars the text needs (ta_bars: 1 vertical, 2 horizontal), kept
    // for the text's version and the element's size and flags
    int   bars, bars_ok, bars_w, bars_h, bars_c2;
    unsigned int bars_ver;
} gs_ta_t;
static int ta_create(gs_ta_t* ta);

// ---- ELENCHI CON SELEZIONE (elemento 12) ----
// Le voci stanno qui e non nell'elemento (che ha solo 256 caratteri): l'app
// le passa a ogni giro con gui_listbox, la libreria le copia. Qui stanno
// anche lo scorrimento e la scelta; l'app ne tiene una copia (*selected).
#define LB_MAX  4         // elenchi per finestra
#define LB_CAP  16384     // caratteri di tutte le voci di un elenco
#define LB_ROW  20        // altezza di una riga
#define LB_DOPPIO 40      // due clic entro 0,4 secondi sono un doppio clic

typedef struct {
    char* buf;            // le voci in Latin-1, separate da '\n'; 0 = non creato
    int   n;              // quante voci
    int   sel;            // la voce scelta, -1 nessuna
    int   scroll;         // la prima riga visibile
    int   changed;        // 1 scelta cambiata, 2 doppio clic o Invio (per l'app)
    int   last;           // voce dell'ultimo clic, per il doppio clic
    uint32_t t_last;
} gs_lb_t;

// ---- IMAGE VIEWS (element 13) ----
// The image of every view is drawn once, at the view's size, and kept: it
// is drawn again only when the file or the size changes.
#define IV_MAX 8                  // image views per window (icons too)
typedef struct {
    char path[256];
    int w, h;                     // the size it was drawn at
    uint32_t* px;                 // the drawing (0 = none)
    int ok;                       // the file was read
} gs_iv_t;

// Una finestra dell'app, con le stesse regole di window_t nel kernel. La 0
// e' la finestra madre; le altre sono le finestre figlie (gui_spawn_window),
// e il loro numero e' quello che l'app usa con gui_set_context.
#define GS_WINS 4
typedef struct {
    int used;
    int surf;                     // la sua superficie
    uint32_t sa, sbytes;          // where it is and how big (it may move: gs_fit)
    int w, h;                     // misura, cornice compresa
    int min_w, min_h, base_w, base_h, dev_min_w, dev_min_h;
    int focused;                  // 1 se e' la finestra in primo piano (WIN_FOCUS)
    int menu_action;              // voce di menu scelta (WIN_MENU), -1 nessuna
    gui_el_t el[32];
    unsigned char off[32];        // 1 = elemento disattivato (gui_enabled(0))
    int count;
    // L'ultimo fotogramma finito (copiato a ogni gui_clear): con un dialogo
    // aperto le altre finestre si disegnano da qui, perche' il loro
    // fotogramma puo' essere a meta' (il dialogo aperto da un pulsante)
    gui_el_t prev[32];
    unsigned char prev_off[32];
    int prev_count;
    gs_ta_t ta[TA_MAX];
    gs_lb_t lb[LB_MAX];
    gs_iv_t iv[IV_MAX];
    uint32_t last_sig;            // the signature of the last frame sent (gs_frame_sig)
    int text_warned;              // gs_draw_text wrote its line in dmesg already
} gs_win_t;
static gs_win_t gs_win[GS_WINS];

// Il fuoco: quale campo o area di testo riceve i tasti (come
// focused_window_id e focused_element_idx nel kernel)
static int gs_focus_win = -1, gs_focus_el = -1;
static int gs_cursor = 0;         // cursore del campo a riga singola

// Mouse, relativo alla tela della finestra gs_mwin; tasti in caratteri
static int gs_mx = -1, gs_my = -1, gs_click = 0, gs_mwin = 0;
static char gs_keys[32];
static int gs_key_head = 0, gs_key_tail = 0;

// Il cursore lampeggia come nel kernel: acceso per mezzo secondo su uno
static int gs_blink_on(void) { return (get_ticks() / 50) % 2 == 0; }

// ============================================================================
// TEMA (copiato dal desktop: json_get_color, hex_to_uint32, load_theme)
// L'app disegna da sola i suoi pulsanti: deve conoscere i colori del tema.
// ============================================================================
static uint32_t hex_to_uint32(const char* hex_str) {
    uint32_t result = 0;
    int i = 0;
    if (hex_str[0] == '#') i++;
    while (hex_str[i] != '\0' && hex_str[i] != '"') {
        char c = hex_str[i];
        uint32_t val = 0;
        if (c >= '0' && c <= '9') val = c - '0';
        else if (c >= 'A' && c <= 'F') val = 10 + (c - 'A');
        else if (c >= 'a' && c <= 'f') val = 10 + (c - 'a');
        else break;
        result = (result << 4) | val;
        i++;
    }
    return result;
}

static uint32_t json_get_color(const char* json_data, const char* key) {
    int data_len = 0; while (json_data[data_len]) data_len++;
    int key_len = 0; while (key[key_len]) key_len++;
    for (int i = 0; i < data_len - key_len; i++) {
        int match = 1;
        for (int k = 0; k < key_len; k++) {
            if (json_data[i + k] != key[k]) { match = 0; break; }
        }
        if (match) {
            int val_idx = i + key_len;
            while (json_data[val_idx] == ' ' || json_data[val_idx] == ':' || json_data[val_idx] == '"') {
                val_idx++;
                if (val_idx >= data_len) return 0;
            }
            return hex_to_uint32(&json_data[val_idx]);
        }
    }
    return 0;
}

// Le chiavi mancanti nel file lasciano il colore che c'era
int theme_load(const char* filepath) {
    static char json_buf[10001];
    uint32_t size = 0;
    int n = load_file_part(filepath, json_buf, 0, 10000, &size);
    if (n <= 0) return 0;
    json_buf[n] = '\0';

    uint32_t c;
    if ((c = json_get_color(json_buf, "\"desktop_bg\""))) active_theme.desktop_bg = c;
    if ((c = json_get_color(json_buf, "\"primary_color\""))) active_theme.primary_color = c;
    if ((c = json_get_color(json_buf, "\"secondary_color\""))) active_theme.secondary_color = c;
    if ((c = json_get_color(json_buf, "\"taskbar_bg\""))) active_theme.taskbar_bg = c;
    if ((c = json_get_color(json_buf, "\"taskbar_btn_active\""))) active_theme.taskbar_btn_active = c;
    if ((c = json_get_color(json_buf, "\"taskbar_btn_idle\""))) active_theme.taskbar_btn_idle = c;
    if ((c = json_get_color(json_buf, "\"window_bg\""))) active_theme.window_bg = c;
    if ((c = json_get_color(json_buf, "\"window_close_btn\""))) active_theme.window_close_btn = c;
    if ((c = json_get_color(json_buf, "\"tooltip_bg\""))) active_theme.tooltip_bg = c;
    if ((c = json_get_color(json_buf, "\"scrollbar_track\""))) active_theme.scrollbar_track = c;
    if ((c = json_get_color(json_buf, "\"window_ctrl_btn\""))) active_theme.window_ctrl_btn = c;
    if ((c = json_get_color(json_buf, "\"titlebar_base\""))) active_theme.titlebar_base = c;
    if ((c = json_get_color(json_buf, "\"titlebar_lines\""))) active_theme.titlebar_lines = c;
    if ((c = json_get_color(json_buf, "\"menu_hover_bg\""))) active_theme.menu_hover_bg = c;
    if ((c = json_get_color(json_buf, "\"menu_hover_lines\""))) active_theme.menu_hover_lines = c;
    if ((c = json_get_color(json_buf, "\"button_body\""))) active_theme.button_body = c;
    if ((c = json_get_color(json_buf, "\"button_body_pressed\""))) active_theme.button_body_pressed = c;
    if ((c = json_get_color(json_buf, "\"button_veil\""))) active_theme.button_veil = c;
    if ((c = json_get_color(json_buf, "\"button_rim\""))) active_theme.button_rim = c;
    if ((c = json_get_color(json_buf, "\"button_rays\""))) active_theme.button_rays = c;
    return 1;
}

// ============================================================================
// TEXT: FROM UTF-8 TO LATIN-9
// Inside the system every character is one byte, in Latin-9 (latin9.h):
// that is what the fonts draw. Apps write UTF-8 strings; the library
// converts them here, one character at a time.
// ============================================================================
static unsigned char utf8_take(const unsigned char* s, int n, int* used) {
    unsigned char c = s[0];
    if (c < 0x80) { *used = 1; return c; }
    if ((c & 0xE0) == 0xC0 && n >= 2 && (s[1] & 0xC0) == 0x80) {
        *used = 2;
        return latin9_from_unicode(((uint32_t)(c & 0x1F) << 6) | (s[1] & 0x3F));
    }
    if ((c & 0xF0) == 0xE0 && n >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *used = 3;
        return latin9_from_unicode(((uint32_t)(c & 0x0F) << 12) |
                              ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F));
    }
    if ((c & 0xF8) == 0xF0 && n >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *used = 4;
        return 0;                                        // emoji: left out
    }
    *used = 1;
    return c;                                            // already Latin-9
}

static int utf8_to_latin9(char* dst, int dst_max, const char* src, int src_max) {
    const unsigned char* s = (const unsigned char*)src;
    int i = 0, o = 0;
    while (i < src_max && s[i] && o < dst_max - 1) {
        int used;
        unsigned char c = utf8_take(s + i, src_max - i, &used);
        i += used;
        if (c) dst[o++] = (char)c;
    }
    dst[o] = '\0';
    return o;
}

// ============================================================================
// LE FINESTRE E LE LORO SUPERFICI
// ============================================================================
static gs_win_t* gs_get(int win) {
    if (win < 0 || win >= GS_WINS || !gs_win[win].used) win = 0;
    return &gs_win[win];
}

// Prepara la finestra numero idx con una superficie nuova e il titolo dato
// (0 = quello che il kernel darebbe alla finestra madre, il nome del file)
static int gs_open(int idx, const char* title, int w, int h) {
    uint32_t sa = 0;
    int surf = surface_create(w - 2, h - 33, &sa);     // the content's size (see APP_FRAME_H)
    if (surf < 0 || !sa) return 0;
    gs_win_t* g = &gs_win[idx];
    for (int i = 0; i < (int)sizeof(gs_win_t); i++) ((char*)g)[i] = 0;
    g->used = 1;
    g->surf = surf;
    g->sa = sa;
    surface_where(surf, &g->sbytes);
    g->w = g->min_w = g->base_w = w;
    g->h = g->min_h = g->base_h = h;
    g->menu_action = -1;

    surface_header_t* hd = SURF_HD(sa);
    if (title) {
        int i = 0;
        while (title[i] && i < (int)sizeof(hd->title) - 1) { hd->title[i] = title[i]; i++; }
        hd->title[i] = '\0';
    } else {
        asm volatile ("int $0x80" : : "a"(40), "b"((unsigned int)hd->title), "c"(sizeof(hd->title)) : "memory");
        // The kernel gives the program's file name ("settings.edxi"): the
        // window and the dock show the app's name instead ("Settings")
        char* t = hd->title;
        int n = 0;
        while (t[n]) n++;
        if (n > 5 && strcmp(t + n - 5, ".edxi") == 0) t[n - 5] = '\0';
        if (t[0] >= 'a' && t[0] <= 'z') t[0] -= 32;
    }
    return 1;
}

static void gs_close(int idx) {
    gs_win_t* g = &gs_win[idx];
    if (!g->used) return;
    surface_destroy(g->surf);          // il kernel avvisa il desktop (WIN_GONE)
    for (int t = 0; t < TA_MAX; t++) if (g->ta[t].buf) free(g->ta[t].buf);
    for (int t = 0; t < LB_MAX; t++) if (g->lb[t].buf) free(g->lb[t].buf);
    for (int t = 0; t < IV_MAX; t++) if (g->iv[t].px) free(g->iv[t].px);
    g->used = 0;
    if (gs_focus_win == idx) { gs_focus_win = -1; gs_focus_el = -1; }
}

// ============================================================================
// LA PRIMA VOLTA: LA SUPERFICIE
// Le finestre le mostra il desktop: senza (lanciata dalla console) l'app non
// avrebbe dove disegnare, e si chiude dicendo cosa fare.
// ============================================================================
static void gs_niente(const char* e) {
    write(2, e, strlen(e));
    exit(1);
}

int gs_on(void) {
    if (gs_state != 0) return gs_state > 0;
    gs_state = -1;

    gs_de = desktop_pid();
    if (gs_de == 0) gs_niente("This needs the desktop: type desktop to start it.\n");
    // 400 x 300: la misura di partenza della finestra
    if (!gs_open(0, 0, 400, 300)) gs_niente("No free surface for the window.\n");

    // gfx.c draws into the canvas: its size is set at every frame (gs_render_el)
    fb_width = 1024;
    fb_height = 768;
    char tema[64];
    theme_get(tema);                        // il tema corrente, scelto dal kernel
    theme_load(tema);
    gs_state = 1;
    return 1;
}

// La syscall 14: una finestra figlia. Restituisce il suo numero, -1 se no.
int gs_spawn(const char* title, int w, int h) {
    for (int i = 1; i < GS_WINS; i++)
        if (!gs_win[i].used) return gs_open(i, title, w, h) ? i : -1;
    return -1;
}

// La syscall 17: i menu stanno nell'intestazione della superficie, dove il
// desktop li legge. Come nel kernel, il numero dei menu non cala mai.
void gs_menu(int win, int slot, const char* title, const char (*items)[32], int count) {
    if (slot < 0 || slot >= 6) return;
    surface_header_t* hd = SURF_HD(gs_get(win)->sa);
    utf8_to_latin9(hd->menu_titles[slot], 24, title, 24);
    if (count < 0) count = 0;
    if (count > 8) count = 8;
    hd->menu_item_count[slot] = count;
    for (int i = 0; i < count; i++)
        utf8_to_latin9(hd->menu_items[slot][i], 32, items[i], 32);
    if (slot + 1 > hd->menu_count) hd->menu_count = slot + 1;
}

int gs_menu_action(int win) {
    gs_win_t* g = gs_get(win);
    int a = g->menu_action;
    g->menu_action = -1;            // letta una volta sola
    return a;
}

// I dialoghi (gui_dialog.c): finche' ce n'e' uno aperto, mouse, tasti e
// menu delle altre finestre dell'app non arrivano (-1 = nessun dialogo)
static int gs_modale = -1;
void gs_modal(int win) { gs_modale = win; }

// Chiude una finestra figlia (un dialogo che ha finito)
void gs_close_win(int win) { if (win > 0 && win < GS_WINS) gs_close(win); }
// What kind of window win is (surface_header_t.kind): the desktop reads it
// when the window first shows, to place it
void gs_set_kind(int win, int kind) {
    if (win < 0 || win >= GS_WINS || !gs_win[win].used || !gs_win[win].sa) return;
    SURF_HD(gs_win[win].sa)->kind = kind;
}
// Asks the desktop to bring window win to the front (and un-minimize it)
void gs_raise_win(int win) {
    if (win < 0 || win >= GS_WINS || !gs_win[win].used || gs_de <= 0) return;
    msg_t r;
    r.type = WIN_RAISE;
    r.data[0] = (uint32_t)gs_win[win].surf;
    msg_send(gs_de, &r);
}

// Il fuoco a un elemento della finestra, con il cursore alla posizione
// cursor (per un campo di testo): il dialogo di salvataggio lo da' al nome
void gs_focus(int win, int el, int cursor) {
    gs_focus_win = win;
    gs_focus_el = el;
    gs_cursor = cursor;
}

// La syscall 15: 1 se la finestra e' ancora aperta
int gs_is_open(int win) {
    return win >= 0 && win < GS_WINS && gs_win[win].used;
}

// ============================================================================
// GLI ELEMENTI (la syscall 7 del kernel)
// ============================================================================
void gs_add(int win, const gui_el_t* app_gui) {
    gs_win_t* g = gs_get(win);
    if (app_gui->type == 0) {
        for (int i = 0; i < g->count; i++) { g->prev[i] = g->el[i]; g->prev_off[i] = g->off[i]; }
        g->prev_count = g->count;
        g->count = 0;                       // Type 0: si svuota la tela
        // Reset del pavimento, da cui ripartira' la crescita sui contenuti.
        // Se lo sviluppatore ha scelto un minimo vale quello; altrimenti la
        // misura d'apertura, come e' sempre stato.
        if (g->dev_min_w > 0) { g->min_w = g->dev_min_w; g->min_h = g->dev_min_h; }
        else                  { g->min_w = g->base_w;    g->min_h = g->base_h; }
        return;
    }
    if (g->count >= 32) return;

    // --- DECODIFICA DEI FLAG ---
    int incoming_type = app_gui->type;
    int base_type = incoming_type & 0xFF;
    int ignore_w = incoming_type & 0x0100; // Flag: Evita espansione X
    int ignore_h = incoming_type & 0x0200; // Flag: Evita espansione Y

    gui_el_t* dest = &g->el[g->count];
    dest->type = base_type | (incoming_type & 0x0400);   // il grassetto resta
    dest->x = app_gui->x; dest->y = app_gui->y;
    dest->w = app_gui->w; dest->h = app_gui->h;
    dest->c1 = app_gui->c1;
    dest->c2 = app_gui->c2;
    // Il testo dell'app e' UTF-8: dentro il sistema diventa Latin-1
    utf8_to_latin9(dest->text, 256, app_gui->text, 256);
    // Disattivato: il segno arriva nel tipo (GUI_OFF) ma si tiene a parte,
    // cosi' i confronti sul tipo restano quelli di sempre
    g->off[g->count] = (incoming_type & GUI_OFF) != 0;
    g->count++;

    // Area di testo: il suo buffer si crea al primo fotogramma in cui l'app
    // la dichiara (nel kernel lo fa la syscall 7)
    if (base_type == 6) {
        int ti = dest->c2 & 0xFF;
        if (ti < TA_MAX && !g->ta[ti].buf) ta_create(&g->ta[ti]);
    }

    // IL CUORE DEL CONTENT-AWARE WINDOW SIZING
    int el_w = dest->w, el_h = dest->h;
    if ((dest->type & 0xFF) == 3) {
        el_w = get_prop_string_width(dest->text);
        el_h = 16;
    }
    int req_w = dest->x + el_w + 24;
    int req_h = dest->y + el_h + 40;
    if (!ignore_w && (dest->type & 0xFF) != 3 && req_w > g->min_w) g->min_w = req_w;
    if (!ignore_h && req_h > g->min_h) g->min_h = req_h;
    if (g->w < g->min_w) g->w = g->min_w;
    if (g->h < g->min_h) g->h = g->min_h;
}

// La syscall 16: misura d'apertura
void gs_set_size(int win, int req_w, int req_h) {
    gs_win_t* g = gs_get(win);
    g->base_w = req_w;
    g->base_h = req_h;
    if (g->dev_min_w > 0) { g->min_w = g->dev_min_w; g->min_h = g->dev_min_h; }
    else                  { g->min_w = req_w;        g->min_h = req_h; }
    g->w = (req_w > g->min_w) ? req_w : g->min_w;
    g->h = (req_h > g->min_h) ? req_h : g->min_h;
}

// La syscall 19: misura minima scelta dallo sviluppatore
void gs_set_min(int win, int req_w, int req_h) {
    gs_win_t* g = gs_get(win);
    // Pavimento di sistema: sotto questa misura la barra del titolo
    // non conterrebbe nemmeno i tre comandi della finestra.
    if (req_w < 120) req_w = 120;
    if (req_h < 60)  req_h = 60;
    g->dev_min_w = req_w; g->dev_min_h = req_h;
    g->min_w = req_w;     g->min_h = req_h;
    if (g->w < req_w) g->w = req_w;
    if (g->h < req_h) g->h = req_h;
}

void gs_get_size(int win, int* w, int* h) { gs_win_t* g = gs_get(win); *w = g->w; *h = g->h; }

// Il mouse come lo vede l'app: origine a (x + 4, y + 30) dalla finestra,
// come nel kernel. Gli elementi invece si disegnano da (x + 4, y + 32).
static int gs_app_x(void) { return gs_mx + TELA_X - 4; }
static int gs_app_y(void) { return gs_my + TELA_Y - 30; }

// La syscall 5: il clic conta solo dentro la tela
void gs_mouse(int* x, int* y, int* clicked, int* win_id) {
    gs_win_t* g = gs_get(gs_mwin);
    *x = gs_app_x();
    *y = gs_app_y();
    *clicked = gs_click;
    if (*x < 0 || *y < 0 || *x > g->w - 8 || *y > g->h - 34) *clicked = 0;
    *win_id = gs_mwin;
}

// La syscall 8: il prossimo tasto, 0 se non ce n'e'
char gs_key(void) {
    if (gs_key_head == gs_key_tail) return 0;
    char c = gs_keys[gs_key_tail];
    gs_key_tail = (gs_key_tail + 1) % 32;
    return c;
}

// La syscall 11: il testo dell'elemento numero idx (un campo modificato
// dall'utente, per esempio)
// The text of element idx, in UTF-8 like every string apps give the library
// (inside it is Latin-9): at most 255 bytes, a character never cut in half
void gs_get_text(int win, int idx, char* dest) {
    gs_win_t* g = gs_get(win);
    if (idx < 0 || idx >= g->count) { dest[0] = '\0'; return; }
    int t = 0;
    for (int k = 0; g->el[idx].text[k] && k < 255; k++) {
        char u[3];
        int n = latin9_to_utf8((unsigned char)g->el[idx].text[k], u);
        if (t + n > 255) break;
        for (int j = 0; j < n; j++) dest[t++] = u[j];
    }
    dest[t] = '\0';
}

// ============================================================================
// AREE DI TESTO (copiate dal kernel: ta_*)
// ============================================================================
// Inizi di riga dopo l'andata a capo. Un solo array condiviso: l'app ha un
// solo filo, quindi due impaginazioni non avvengono mai insieme.
// It grows with the text (ta_layout makes it big enough each time)
static int* ta_starts = 0;
static int ta_starts_cap = 0;

static int ta_create(gs_ta_t* ta) {
    ta->buf = (char*)malloc(TA_FIRST + 1);
    if (!ta->buf) return 0;
    ta->buf[0] = '\0';
    ta->cap = TA_FIRST;
    ta->len = ta->cursor = ta->scroll = 0;
    ta->ver++;
    ta->bars_ok = 0;
    return 1;
}

// Room for need characters (and the terminator): the buffer doubles.
// 0 if the memory is over (the text then stays as it is).
static int ta_reserve(gs_ta_t* ta, int need) {
    if (need <= ta->cap) return 1;
    int c = ta->cap ? ta->cap : TA_FIRST;
    while (c < need) c *= 2;
    char* b = (char*)realloc(ta->buf, c + 1);
    if (!b) return 0;
    ta->buf = b;
    ta->cap = c;
    return 1;
}

static gs_ta_t* gs_ta(int win, int idx) {
    gs_win_t* g = gs_get(win);
    if (idx < 0 || idx >= TA_MAX) return 0;
    // Si puo' scrivere in un'area prima di dichiararla (robot lo fa)
    if (!g->ta[idx].buf && !ta_create(&g->ta[idx])) return 0;
    return &g->ta[idx];
}

// Aggiunge testo UTF-8 in coda, convertendolo
static void ta_append_text(gs_ta_t* ta, const char* src) {
    const unsigned char* s = (const unsigned char*)src;
    int i = 0, n = 0;
    while (s[n]) n++;
    if (!ta_reserve(ta, ta->len + n)) return;      // at most one character per byte
    while (s[i]) {
        int used;
        unsigned char c = utf8_take(s + i, 4, &used);    // stringa terminata: bastano 4
        i += used;
        if (c) ta->buf[ta->len++] = (char)c;
    }
    ta->buf[ta->len] = '\0';
    ta->ver++;
}

// Le syscall 20 e 22: scrive (o accoda) testo in un'area
void gs_ta_write(int win, int idx, const char* text, int append) {
    gs_ta_t* ta = gs_ta(win, idx);
    if (!ta) return;
    if (!append) { ta->len = 0; ta->cursor = 0; ta->scroll = 0; ta->buf[0] = '\0'; ta->ver++; }
    ta_append_text(ta, text);
    if (append) ta->scroll = 1 << 20;   // in coda si va in fondo (il disegno ridimensiona)
    else ta->cursor = ta->len;
}

// How many characters (Latin-9 bytes) an area holds
int gs_ta_length(int win, int idx) {
    gs_ta_t* ta = gs_ta(win, idx);
    return ta ? ta->len : 0;
}

// La syscall 21: legge il testo di un'area
void gs_ta_read(int win, int idx, char* dest, int max) {
    gs_ta_t* ta = gs_ta(win, idx);
    int k = 0;
    if (ta) while (k < ta->len && k < max - 1) { dest[k] = ta->buf[k]; k++; }
    if (max > 0) dest[k] = '\0';
}

static int ta_char_w(unsigned char c) {
    if (c == ' ') return 5;
    if (FONT_HAS(c)) return font_prop[c].width + 1;
    return 8;
}

// TEXTAREA_CODE (03-12-2026, for ID3): line numbers in a column on the
// left, Tab writes four spaces, Enter keeps the line's indentation
static int ta_code(gui_el_t* el) { return (el->c2 & 0x200) != 0; }
static int ta_gutter(gui_el_t* el) { return ta_code(el) ? TA_GUTTER : 0; }

// TEXTAREA_HSCROLL (05-12-2026): long lines are not wrapped, they stay
// whole and a horizontal scrollbar along the bottom moves the text sideways
static int ta_hs(gui_el_t* el) { return (el->c2 & 0x400) != 0; }

static int ta_layout(gs_ta_t* ta, int width);
static int ta_max_w(gs_ta_t* ta, int n);

// Which scrollbars the text needs now (05-12-2026: a bar and its track are
// shown only when the text does not fit; an empty or short document has
// none, and the text takes their room). 1 = vertical, 2 = horizontal. The
// two depend on each other (a vertical bar narrows the text, a horizontal
// one lowers it), so it starts with none and adds what is missing until
// nothing changes: a bar added is needed with even less room, so it never
// goes back and forth. Kept until the text, the size or the flags change.
static int ta_bars(gs_ta_t* ta, gui_el_t* el) {
    if (ta->bars_ok && ta->bars_ver == ta->ver && ta->bars_w == el->w &&
        ta->bars_h == el->h && ta->bars_c2 == el->c2) return ta->bars;
    int hs = ta_hs(el), gut = ta_gutter(el), bars = 0;
    for (int pass = 0; pass < 4; pass++) {
        int iw = el->w - 8 - ((bars & 1) ? TA_SB_W : 0) - gut;
        int th = el->h - 4 - ((bars & 2) ? TA_SB_W : 0);
        int vis = (th - 4) / TA_LINE_H;
        if (vis < 1) vis = 1;
        int n = ta_layout(ta, hs ? (1 << 29) : iw);
        int nb = bars;
        if (n > vis) nb |= 1;
        if (hs && ta_max_w(ta, n) + 8 > iw) nb |= 2;
        if (nb == bars) break;
        bars = nb;
    }
    ta->bars = bars; ta->bars_ok = 1; ta->bars_ver = ta->ver;
    ta->bars_w = el->w; ta->bars_h = el->h; ta->bars_c2 = el->c2;
    return bars;
}
static int ta_vb_w(gs_ta_t* ta, gui_el_t* el) { return (ta_bars(ta, el) & 1) ? TA_SB_W : 0; }
static int ta_hb_h(gs_ta_t* ta, gui_el_t* el) { return (ta_bars(ta, el) & 2) ? TA_SB_W : 0; }

static int ta_inner_w(gs_ta_t* ta, gui_el_t* el) { return el->w - 8 - ta_vb_w(ta, el) - ta_gutter(el); }
static int ta_wrap_w(gs_ta_t* ta, gui_el_t* el) { return ta_hs(el) ? (1 << 29) : ta_inner_w(ta, el); }
static int ta_text_h(gs_ta_t* ta, gui_el_t* el) { return el->h - 4 - ta_hb_h(ta, el); }   // above the bar

static int ta_visible(gs_ta_t* ta, gui_el_t* el) {
    int v = (ta_text_h(ta, el) - 4) / TA_LINE_H;
    return v < 1 ? 1 : v;
}

// Divide il testo in righe che stanno nella larghezza data. Una riga finisce a
// un '\n' oppure quando la parola successiva non ci sta piu': in quel caso si
// va a capo dopo l'ultimo spazio, e una parola piu' lunga dell'intera riga
// viene spezzata di netto. Restituisce il numero di righe.
static int ta_layout(gs_ta_t* ta, int width) {
    const char* s = ta->buf;
    int len = ta->len;
    int n = 0;
    int ls = 0, x = 0, last_sp = -1, i = 0;

    // a row cannot be empty unless it ends at a '\n': len + 2 starts at most
    if (ta_starts_cap < len + 2) {
        int c = ta_starts_cap ? ta_starts_cap : 4096;
        while (c < len + 2) c *= 2;
        int* p = (int*)realloc(ta_starts, sizeof(int) * c);
        if (!p) { static int one[1]; ta_starts = ta_starts ? ta_starts : one; ta_starts[0] = 0; return 1; }
        ta_starts = p;
        ta_starts_cap = c;
    }
    ta_starts[n++] = 0;
    while (i < len && n < ta_starts_cap) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n') {
            ls = i + 1;
            ta_starts[n++] = ls;
            x = 0;
            last_sp = -1;
            i++;
            continue;
        }
        int cw = ta_char_w(c);
        if (x + cw > width && i > ls) {
            ls = (last_sp >= ls) ? last_sp + 1 : i;
            ta_starts[n++] = ls;
            // La nuova riga comincia con il pezzo di parola gia' percorso
            x = 0;
            last_sp = -1;
            for (int k = ls; k < i; k++) {
                x += ta_char_w((unsigned char)s[k]);
                if (s[k] == ' ') last_sp = k;
            }
            continue;   // si rivaluta lo stesso carattere sulla riga nuova
        }
        if (c == ' ') last_sp = i;
        x += cw;
        i++;
    }
    return n;
}

// Riga che contiene la posizione pos
static int ta_line_of(int n, int pos) {
    int L = 0;
    while (L + 1 < n && ta_starts[L + 1] <= pos) L++;
    return L;
}

// Fine della riga L, escluso l'eventuale '\n' che la chiude
static int ta_line_end(gs_ta_t* ta, int n, int L) {
    int e = (L + 1 < n) ? ta_starts[L + 1] : ta->len;
    if (e > ta_starts[L] && ta->buf[e - 1] == '\n') e--;
    return e;
}

// Distanza in pixel fra l'inizio della riga L e la posizione pos
static int ta_x_of(gs_ta_t* ta, int L, int pos) {
    int x = 0;
    for (int i = ta_starts[L]; i < pos && i < ta->len; i++)
        x += ta_char_w((unsigned char)ta->buf[i]);
    return x;
}

// Posizione nel testo piu' vicina alla coordinata px sulla riga L
static int ta_pos_at_x(gs_ta_t* ta, int n, int L, int px) {
    int b = ta_line_end(ta, n, L);
    int x = 0;
    for (int i = ta_starts[L]; i < b; i++) {
        int cw = ta_char_w((unsigned char)ta->buf[i]);
        if (px < x + cw / 2) return i;
        x += cw;
    }
    return b;
}

static int ta_readonly(gui_el_t* el) { return (el->c2 & 0x100) != 0; }
static void ta_insert(gs_ta_t* ta, char c) {
    if (!ta_reserve(ta, ta->len + 1)) return;
    memmove(ta->buf + ta->cursor + 1, ta->buf + ta->cursor, ta->len - ta->cursor + 1);
    ta->buf[ta->cursor++] = c;
    ta->ver++;
    ta->len++;
}

// Se il fuoco e' su un'area di testo, la restituisce
static int ta_focus(gs_ta_t** ta, gui_el_t** el) {
    if (gs_focus_win < 0 || gs_focus_el < 0) return 0;
    gs_win_t* g = &gs_win[gs_focus_win];
    if (!g->used || gs_focus_el >= g->count) return 0;
    gui_el_t* e = &g->el[gs_focus_el];
    if (e->type != 6) return 0;
    int t = e->c2 & 0xFF;
    if (t >= TA_MAX || !g->ta[t].buf) return 0;
    *ta = &g->ta[t];
    *el = e;
    return 1;
}

// Frecce sinistra/destra: il cursore scorre nel testo
static void ta_move_h(gs_ta_t* ta, gui_el_t* el, int d) {
    if (ta_readonly(el)) return;
    ta->follow = 1;
    ta->cursor += d;
    if (ta->cursor < 0) ta->cursor = 0;
    if (ta->cursor > ta->len) ta->cursor = ta->len;
}

// Home and End (05-12-2026): to the start or the end of the cursor's row
static void ta_home_end(gs_ta_t* ta, gui_el_t* el, int end) {
    if (ta_readonly(el)) return;
    int n = ta_layout(ta, ta_wrap_w(ta, el));
    int L = ta_line_of(n, ta->cursor);
    ta->cursor = end ? ta_line_end(ta, n, L) : ta_starts[L];
    ta->follow = 1;
}

// Frecce su/giu' e pagine. In sola lettura non c'e' un cursore da spostare:
// si fa scorrere il testo. Altrimenti il cursore cambia riga cercando di
// restare alla stessa distanza dal margine sinistro.
static void ta_move_v(gs_ta_t* ta, gui_el_t* el, int d) {
    if (ta_readonly(el)) {
        ta->scroll += d;
        if (ta->scroll < 0) ta->scroll = 0;
        return;
    }
    ta->follow = 1;
    int n = ta_layout(ta, ta_wrap_w(ta, el));
    int L = ta_line_of(n, ta->cursor);
    int x = ta_x_of(ta, L, ta->cursor);
    int T = L + d;
    if (T < 0) T = 0;
    if (T >= n) T = n - 1;
    ta->cursor = ta_pos_at_x(ta, n, T, x);
}

// Un carattere digitato: inserimento, cancellazione, ritorno a capo
static void ta_key(gs_ta_t* ta, gui_el_t* el, char c) {
    if (ta_readonly(el)) return;
    ta->follow = 1;
    if (c == '\b') {
        if (ta->cursor > 0) {
            memmove(ta->buf + ta->cursor - 1, ta->buf + ta->cursor, ta->len - ta->cursor + 1);
            ta->cursor--;
            ta->len--;
            ta->ver++;
        }
    } else if (c == '\t' && ta_code(el)) {
        for (int k = 0; k < 4; k++) ta_insert(ta, ' ');
    } else if (c == '\n' && ta_code(el)) {
        // the new line starts as indented as the one the cursor was on
        int a = ta->cursor;
        while (a > 0 && ta->buf[a - 1] != '\n') a--;
        int ind = 0;
        while (a + ind < ta->cursor && ta->buf[a + ind] == ' ') ind++;
        ta_insert(ta, '\n');
        for (int k = 0; k < ind; k++) ta_insert(ta, ' ');
    } else if (c == '\n' || (c >= 32 && c <= 126) || (unsigned char)c >= 160) {   // ASCII and Latin-9
        ta_insert(ta, c);
    }
}

// La maniglia presa col mouse (di un'area di testo o di un elenco): la
// finestra, l'elemento, e dove la si e' presa dalla sua cima
static int lb_drag_win = -1, lb_drag_el = -1, lb_drag_off = 0;

// La barra di scorrimento dell'area di testo, relativa all'elemento, con le
// misure del disegno: gy e gh la corsa, ty e th la maniglia, *ms lo
// scorrimento massimo. 0 se il testo sta tutto.
static int ta_bar(gs_ta_t* ta, gui_el_t* el, int* gy, int* gh, int* ty, int* th, int* ms) {
    if (!(ta_bars(ta, el) & 1)) return 0;
    int n = ta_layout(ta, ta_wrap_w(ta, el));
    int vis = ta_visible(ta, el);
    if (n <= vis) return 0;
    int sh = ta_text_h(ta, el);
    int end = (sh >= 2 * 20 + 15) ? 20 : 0;
    *gy = 2 + end;
    *gh = sh - 2 * end;
    *th = *gh * vis / n;
    if (*th < 15) *th = 15;
    if (*th > *gh) *th = *gh;
    *ms = n - vis;
    int sc = ta->scroll > *ms ? *ms : ta->scroll;
    *ty = *gy + (*gh - *th) * sc / *ms;
    return 1;
}

// The widest row of the text, in pixels (after ta_layout, n rows)
static int ta_max_w(gs_ta_t* ta, int n) {
    int m = 0;
    for (int L = 0; L < n; L++) {
        int b = ta_line_end(ta, n, L), x = 0;
        for (int i = ta_starts[L]; i < b; i++) x += ta_char_w((unsigned char)ta->buf[i]);
        if (x > m) m = x;
    }
    return m;
}

// The horizontal scrollbar (TEXTAREA_HSCROLL), relative to the element: the
// track gx..gx+gw at the bottom, the thumb tx, tw, the largest scroll *ms.
// 0 when every row fits (the track is there, with no thumb).
static int ta_hbar(gs_ta_t* ta, gui_el_t* el, int n, int* gx, int* gw, int* tx, int* tw, int* ms) {
    int view = ta_inner_w(ta, el);
    int content = ta_max_w(ta, n) + 8;                    // room for the cursor at the end
    *gx = 2 + ta_gutter(el);
    *gw = el->w - 4 - ta_vb_w(ta, el) - ta_gutter(el);
    *ms = content - view;
    if (!(ta_bars(ta, el) & 2) || *ms <= 0) { *ms = 0; return 0; }
    *tw = *gw * view / content;
    if (*tw < 15) *tw = 15;
    if (*tw > *gw) *tw = *gw;
    int sc = ta->hscroll > *ms ? *ms : ta->hscroll;
    *tx = *gx + (*gw - *tw) * sc / *ms;
    return 1;
}

// A horizontal thumb held by the mouse (lb_drag_h), and its offset
static int lb_drag_h = 0;
static void ta_hdrag_to(gs_ta_t* ta, gui_el_t* el, int rx) {
    int n = ta_layout(ta, ta_wrap_w(ta, el));
    int gx, gw, tx, tw, ms;
    if (!ta_hbar(ta, el, n, &gx, &gw, &tx, &tw, &ms) || gw - tw <= 0) return;
    int left = rx - lb_drag_off - gx;
    ta->hscroll = (left * ms + (gw - tw) / 2) / (gw - tw);
    if (ta->hscroll < 0) ta->hscroll = 0;
    if (ta->hscroll > ms) ta->hscroll = ms;
}

// La maniglia segue il mouse; ry relativo all'elemento
static void ta_drag_to(gs_ta_t* ta, gui_el_t* el, int ry) {
    int gy, gh, ty, th, ms;
    if (!ta_bar(ta, el, &gy, &gh, &ty, &th, &ms) || gh - th <= 0) return;
    int cima = ry - lb_drag_off - gy;
    ta->scroll = (cima * ms + (gh - th) / 2) / (gh - th);
    if (ta->scroll < 0) ta->scroll = 0;
    if (ta->scroll > ms) ta->scroll = ms;
}

// Click dentro l'area: sulla maniglia la si prende, sulla rotaia si sfoglia
// di una pagina verso il clic, sul testo si posiziona il cursore. rx e ry
// sono relativi all'angolo dell'area (ry gia' corretto dei 2 pixel del mouse).
static void ta_click(int win, int e, gs_ta_t* ta, gui_el_t* el, int rx, int ry) {
    int vis = ta_visible(ta, el);
    lb_drag_h = 0;
    int bars = ta_bars(ta, el);
    if ((bars & 2) && ry >= el->h - 2 - TA_SB_W && rx < el->w - 2 - ta_vb_w(ta, el)) {
        // the horizontal bar: the thumb is taken, the track moves a page
        int n = ta_layout(ta, ta_wrap_w(ta, el));
        int gx, gw, tx, tw, ms;
        if (!ta_hbar(ta, el, n, &gx, &gw, &tx, &tw, &ms)) return;
        if (rx >= tx && rx < tx + tw) {
            lb_drag_win = win; lb_drag_el = e; lb_drag_off = rx - tx; lb_drag_h = 1;
            return;
        }
        ta->hscroll += (rx < tx) ? -ta_inner_w(ta, el) : ta_inner_w(ta, el);
        if (ta->hscroll < 0) ta->hscroll = 0;
        if (ta->hscroll > ms) ta->hscroll = ms;
        return;
    }
    if ((bars & 1) && rx >= el->w - 2 - TA_SB_W) {
        int gy, gh, ty, th, ms;
        if (!ta_bar(ta, el, &gy, &gh, &ty, &th, &ms)) return;
        if (ry >= ty && ry < ty + th) {
            lb_drag_win = win; lb_drag_el = e; lb_drag_off = ry - ty;
            return;
        }
        ta->scroll += (ry < ty) ? -vis : vis;
        if (ta->scroll < 0) ta->scroll = 0;
        if (ta->scroll > ms) ta->scroll = ms;
    } else if (!ta_readonly(el)) {
        int n = ta_layout(ta, ta_wrap_w(ta, el));
        int L = ta->scroll + (ry - 4) / TA_LINE_H;
        if (L < 0) L = 0;
        if (L >= n) L = n - 1;
        ta->cursor = ta_pos_at_x(ta, n, L, rx - 4 - ta_gutter(el) + (ta_hs(el) ? ta->hscroll : 0));
        ta->follow = 1;
    }
}

// ============================================================================
// ELENCHI CON SELEZIONE
// ============================================================================
static gs_lb_t* gs_lb(int win, int idx) {
    if (idx < 0 || idx >= LB_MAX) return 0;
    gs_lb_t* lb = &gs_get(win)->lb[idx];
    if (!lb->buf) {
        lb->buf = (char*)malloc(LB_CAP);
        if (!lb->buf) return 0;
        lb->buf[0] = '\0';
        lb->n = 0; lb->sel = -1; lb->scroll = 0; lb->changed = 0; lb->last = -1;
    }
    return lb;
}

// Le voci del giro. Se l'app ha cambiato la scelta da se' (e non c'e' una
// scelta nostra ancora da consegnarle), vale la sua.
void gs_lb_items(int win, int idx, const char** items, int count, int app_sel) {
    gs_lb_t* lb = gs_lb(win, idx);
    if (!lb) return;
    int k = 0, n = 0;
    for (int i = 0; i < count && k < LB_CAP - 2; i++) {
        if (i > 0) lb->buf[k++] = '\n';
        char t[128];
        utf8_to_latin9(t, 128, items[i] ? items[i] : "", 128);
        for (int c = 0; t[c] && k < LB_CAP - 2; c++) if (t[c] != '\n') lb->buf[k++] = t[c];
        n++;
    }
    lb->buf[k] = '\0';
    lb->n = n;
    if (!lb->changed) lb->sel = app_sel;
    if (lb->sel >= n) lb->sel = n - 1;
    if (lb->sel < -1) lb->sel = -1;
}

// Cosa e' successo dall'ultimo giro: 0 niente, 1 scelta cambiata, 2 doppio
// clic o Invio. In *sel la scelta.
int gs_lb_event(int win, int idx, int* sel) {
    gs_lb_t* lb = gs_lb(win, idx);
    if (!lb) return 0;
    int r = lb->changed;
    lb->changed = 0;
    *sel = lb->sel;
    return r;
}

static int lb_visible(gui_el_t* el) {
    int v = (el->h - 4) / LB_ROW;
    return v < 1 ? 1 : v;
}
static int lb_max_scroll(gs_lb_t* lb, gui_el_t* el) {
    int m = lb->n - lb_visible(el);
    return m < 0 ? 0 : m;
}

// La barra di scorrimento, relativa all'elemento (come nell'area di testo):
// gy e gh la corsa, ty e th la maniglia. 0 se le voci stanno tutte.
static int lb_bar(gs_lb_t* lb, gui_el_t* el, int* gy, int* gh, int* ty, int* th) {
    int vis = lb_visible(el);
    if (lb->n <= vis) return 0;
    int sh = el->h - 4;
    int end = (sh >= 2 * 20 + 15) ? 20 : 0;
    *gy = 2 + end;
    *gh = sh - 2 * end;
    *th = *gh * vis / lb->n;
    if (*th < 15) *th = 15;
    if (*th > *gh) *th = *gh;
    int ms = lb_max_scroll(lb, el);
    *ty = *gy + (ms ? (*gh - *th) * lb->scroll / ms : 0);
    return 1;
}


// La maniglia segue il mouse; ry relativo all'elemento
static void lb_drag_to(gs_lb_t* lb, gui_el_t* el, int ry) {
    int gy, gh, ty, th;
    if (!lb_bar(lb, el, &gy, &gh, &ty, &th) || gh - th <= 0) return;
    int ms = lb_max_scroll(lb, el);
    int cima = ry - lb_drag_off - gy;
    lb->scroll = (cima * ms + (gh - th) / 2) / (gh - th);
    if (lb->scroll < 0) lb->scroll = 0;
    if (lb->scroll > ms) lb->scroll = ms;
}

// Clic dentro l'elenco, relativo all'elemento: sulla barra si sfoglia (o si
// prende la maniglia), su una riga la si sceglie
static void lb_click(int win, int e, gs_lb_t* lb, gui_el_t* el, int rx, int ry) {
    int gy, gh, ty, th;
    if (lb_bar(lb, el, &gy, &gh, &ty, &th) && rx >= el->w - 2 - TA_SB_W) {
        if (ry >= ty && ry < ty + th) {
            lb_drag_win = win; lb_drag_el = e; lb_drag_off = ry - ty;
        } else {
            int vis = lb_visible(el);
            lb->scroll += (ry < ty) ? -vis : vis;
            if (lb->scroll < 0) lb->scroll = 0;
            if (lb->scroll > lb_max_scroll(lb, el)) lb->scroll = lb_max_scroll(lb, el);
        }
        return;
    }
    int row = lb->scroll + (ry - 2) / LB_ROW;
    if (ry < 2 || row >= lb->n) return;
    uint32_t now = get_ticks();
    if (row == lb->last && now - lb->t_last < LB_DOPPIO) {
        lb->sel = row;
        lb->changed = 2;
        lb->last = -1;                  // un terzo clic ricomincia
        return;
    }
    if (lb->sel != row) { lb->sel = row; lb->changed = 1; }
    lb->last = row;
    lb->t_last = now;
}

// Frecce, pagine, inizio e fine; Invio come il doppio clic
static int lb_key(gs_lb_t* lb, gui_el_t* el, int sc) {
    int vis = lb_visible(el), s = lb->sel;
    if      (sc == 0x48) s--;
    else if (sc == 0x50) s++;
    else if (sc == 0x49) s -= vis;
    else if (sc == 0x51) s += vis;
    else if (sc == 0x47) s = 0;
    else if (sc == 0x4F) s = lb->n - 1;
    else if (sc == 0x1C) { if (lb->sel >= 0) lb->changed = 2; return 1; }
    else return 0;
    if (lb->n == 0) return 1;
    if (s < 0) s = 0;
    if (s >= lb->n) s = lb->n - 1;
    if (s != lb->sel) { lb->sel = s; if (lb->changed != 2) lb->changed = 1; }
    // La scelta resta in vista
    if (s < lb->scroll) lb->scroll = s;
    if (s >= lb->scroll + vis) lb->scroll = s - vis + 1;
    return 1;
}

// ============================================================================
// IMAGE VIEWS
// ============================================================================
// The view idx of the window shows the file path at w x h: drawn again only
// if the file or the size changed. 1 if there is an image to show.
int gs_imageview(int win, int idx, const char* path, int w, int h) {
    if (idx < 0 || idx >= IV_MAX) return 0;
    gs_iv_t* v = &gs_get(win)->iv[idx];
    if (!path) path = "";
    if (!strcmp(v->path, path) && v->w == w && v->h == h) return v->ok;
    strncpy(v->path, path, sizeof(v->path) - 1);
    v->path[sizeof(v->path) - 1] = '\0';
    v->ok = 0;
    if (v->px && w * h > v->w * v->h) { free(v->px); v->px = 0; }
    v->w = w; v->h = h;
    if (!path[0] || w < 2 || h < 2) return 0;
    if (!v->px) v->px = (uint32_t*)malloc((size_t)w * h * 4);
    if (!v->px) return 0;
    v->ok = image_render_file(path, (unsigned int*)v->px, w, h);
    return v->ok;
}

// ============================================================================
// CLIC E TASTI SUI CAMPI (copiati dal ciclo principale del kernel)
// ============================================================================
// Larghezza di un carattere nel campo a riga singola (come nel kernel)
static int tb_char_w(unsigned char uc) {
    if (FONT_HAS(uc)) return (uc == ' ') ? 5 : font_prop[uc].width + 1;
    return 8;
}

// Il numero della tendina aperta nella finestra (elemento 11 con c2 a 1),
// -1 se non ce n'e'. Finche' e' aperta il mouse e' suo: gli altri elementi
// non si premono e i campi non prendono il fuoco.
static int gs_dd_aperta(gs_win_t* g) {
    for (int e = 0; e < g->count; e++)
        if (g->el[e].type == 11 && g->el[e].c2) return e;
    return -1;
}

// Pressione del tasto nella finestra win: fuoco a un campo o a un'area di
// testo, oppure via il fuoco se si clicca altrove
static void gs_press(int win) {
    gs_win_t* g = &gs_win[win];
    int mx = gs_app_x(), my = gs_app_y();      // coordinate come nel kernel
    int clicked_on_textbox = 0;
    if (gs_dd_aperta(g) >= 0) return;          // il clic e' della tendina (stdio.c)

    for (int e = 0; e < g->count; e++) {
        gui_el_t* el = &g->el[e];
        if (g->off[e]) continue;                // disattivato: il clic non lo tocca
        int inside = (mx >= el->x && mx <= el->x + el->w && my >= el->y && my <= el->y + el->h);
        // ELENCO: fuoco, e la riga o la barra sotto il mouse. Il mouse
        // dell'app sta 2 pixel sotto gli elementi (gs_app_y): si compensa.
        if (el->type == 12) {
            int my2 = my - 2;
            if (mx >= el->x && mx < el->x + el->w && my2 >= el->y && my2 < el->y + el->h) {
                gs_lb_t* lb = gs_lb(win, (int)el->c2);
                if (!lb) continue;
                gs_focus_win = win;
                gs_focus_el = e;
                clicked_on_textbox = 1;
                lb_click(win, e, lb, el, mx - el->x, my2 - el->y);
                break;
            }
            continue;
        }
        // AREA DI TESTO MULTILINEA: fuoco, cursore o pagina
        if (el->type == 6) {
            int ti = el->c2 & 0xFF;
            if (ti < TA_MAX && g->ta[ti].buf && inside) {
                gs_focus_win = win;
                gs_focus_el = e;
                clicked_on_textbox = 1;
                ta_click(win, e, &g->ta[ti], el, mx - el->x, my - 2 - el->y);
                break;
            }
            continue;
        }
        if (el->type == 4 && inside) {
            gs_focus_win = win;
            gs_focus_el = e;
            clicked_on_textbox = 1;

            // CALCOLO CLICK PROPORZIONALE (con lo scorrimento del campo)
            int t_len = 0; while (el->text[t_len] != '\0') t_len++;
            int temp_cursor_offset = 0;
            for (int k = 0; k < gs_cursor && el->text[k] != '\0'; k++)
                temp_cursor_offset += tb_char_w((unsigned char)el->text[k]);
            int text_area_w = el->w - 8;
            int scroll_x = 0;
            if (temp_cursor_offset > text_area_w - 12) scroll_x = temp_cursor_offset - (text_area_w - 12);

            int click_x_rel = mx - (el->x + 4) + scroll_x;
            int current_x = 0, click_pos = 0;
            for (int k = 0; k < t_len; k++) {
                int char_w = tb_char_w((unsigned char)el->text[k]);
                if (click_x_rel < current_x + (char_w / 2)) break;
                current_x += char_w;
                click_pos++;
            }
            gs_cursor = click_pos;
            break;
        }
    }
    // Se clicchiamo sulla finestra, ma NON su un campo, perdiamo il fuoco
    if (!clicked_on_textbox && gs_focus_win == win) { gs_focus_win = -1; gs_focus_el = -1; }
}

// ============================================================================
// KEYS. The kernel turns each key into a character with the keyboard
// layout in use (keymap.c); the desktop passes on both. The scan code still
// matters for the keys that write nothing (arrows, pages).
// ============================================================================
// A rounded rectangle of colour c laid over what is there (alpha 0-255):
// the icon buttons' highlight
static void gs_tint_round(int x, int y, int w, int h, int r, uint32_t c, int alpha) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int dx = i < r ? r - i : (i >= w - r ? i - (w - r - 1) : 0);
            int dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
            if (dx * dx + dy * dy > r * r) continue;
            blend_pixel(x + i, y + j, c | 0xFF000000u, alpha);
        }
}

// A character a text field takes: printable ASCII and Latin-9
static int gs_printable(unsigned char c) { return (c >= 32 && c <= 126) || c >= 160; }

// Which keys are held down (gui_key_held), by scan code
static unsigned char gs_held[128];
int gui_key_held(int sc) { return sc >= 0 && sc < 128 && gs_held[sc]; }

// Keys pressed while no element of the window has the focus, by scan code
// with GUI_KEY_CTRL and GUI_KEY_SHIFT (gui_key_pressed): the arrows, Delete, F2... that get_key cannot give,
// for apps that draw their own lists (the file manager). Each one remembers
// its window, so a dialog's keys never reach the window under it.
#define GS_SCQ 32
static unsigned short gs_scq_sc[GS_SCQ];
static unsigned char gs_scq_win[GS_SCQ];
static int gs_scq_head = 0, gs_scq_tail = 0;

int gs_key_pressed(int win) {
    while (gs_scq_head != gs_scq_tail) {
        int sc = gs_scq_sc[gs_scq_tail], w = gs_scq_win[gs_scq_tail];
        gs_scq_tail = (gs_scq_tail + 1) % GS_SCQ;
        if (w == win) return sc;
    }
    return 0;
}

static void gs_scancode(int win, int sc, int ch) {
    if (sc != 0xE0) gs_held[sc & 0x7F] = !(sc & 0x80);
    if (sc >= 128) return;                  // a key let go
    int focus_here = (gs_focus_win == win && gs_focus_el >= 0);
    if (!focus_here) {
        int next = (gs_scq_head + 1) % GS_SCQ;
        if (next != gs_scq_tail) {
            // Ctrl and Shift as they are now: when the app reads the queue
            // they may have been let go already
            int mods = (gs_held[0x1D] ? 0x100 : 0) | ((gs_held[0x2A] || gs_held[0x36]) ? 0x200 : 0);
            gs_scq_sc[gs_scq_head] = (unsigned short)(sc | mods);
            gs_scq_win[gs_scq_head] = (unsigned char)win;
            gs_scq_head = next;
        }
    }

    // AREA DI TESTO MULTILINEA: frecce e pagine. ta_nav impedisce che le
    // gestisca anche il campo a riga singola.
    int ta_nav = 0;
    gs_ta_t* fta; gui_el_t* fel;
    if (focus_here && ta_focus(&fta, &fel)) {
        if      (sc == 0x4B) { ta_move_h(fta, fel, -1);               ta_nav = 1; }
        else if (sc == 0x4D) { ta_move_h(fta, fel, +1);               ta_nav = 1; }
        else if (sc == 0x47 || sc == 0x4F) { ta_home_end(fta, fel, sc == 0x4F); ta_nav = 1; }
        else if (sc == 0x48) { ta_move_v(fta, fel, -1);               ta_nav = 1; }
        else if (sc == 0x50) { ta_move_v(fta, fel, +1);               ta_nav = 1; }
        else if (sc == 0x49) { ta_move_v(fta, fel, -ta_visible(fta, fel)); ta_nav = 1; }
        else if (sc == 0x51) { ta_move_v(fta, fel, +ta_visible(fta, fel)); ta_nav = 1; }
    }
    // ELENCO con il fuoco: frecce, pagine, Invio
    if (focus_here && gs_focus_el < gs_win[win].count && gs_win[win].el[gs_focus_el].type == 12) {
        gui_el_t* el = &gs_win[win].el[gs_focus_el];
        gs_lb_t* lb = gs_lb(win, (int)el->c2);
        if (lb && lb_key(lb, el, sc)) return;
    }
    // Frecce per il campo a riga singola
    if (!ta_nav && focus_here && gs_win[win].el[gs_focus_el].type == 4) {
        int t_len = 0;
        while (gs_win[win].el[gs_focus_el].text[t_len]) t_len++;
        if (sc == 0x4B) { if (gs_cursor > 0) gs_cursor--; return; }
        if (sc == 0x4D) { if (gs_cursor < t_len) gs_cursor++; return; }
    }
    if (ta_nav) return;

    char ascii = (char)ch;
    if (ascii == 0) return;

    // All'app, per get_key
    int next = (gs_key_head + 1) % 32;
    if (next != gs_key_tail) { gs_keys[gs_key_head] = ascii; gs_key_head = next; }

    // Nell'area di testo con il fuoco
    if (focus_here && ta_focus(&fta, &fel)) { ta_key(fta, fel, ascii); return; }

    // Nel campo a riga singola con il fuoco
    if (focus_here) {
        gui_el_t* el = &gs_win[win].el[gs_focus_el];
        int t_len = 0;
        while (el->text[t_len] != '\0') t_len++;
        if (ascii == '\b') {            // si cancella la lettera PRIMA del cursore
            if (gs_cursor > 0) {
                for (int k = gs_cursor; k <= t_len; k++) el->text[k - 1] = el->text[k];
                gs_cursor--;
            }
        } else if (gs_printable((unsigned char)ascii)) {
            int max_chars = el->c2;
            if (max_chars <= 0 || max_chars > 250) max_chars = 250;
            if (t_len < max_chars) {
                for (int k = t_len; k >= gs_cursor; k--) el->text[k + 1] = el->text[k];
                el->text[gs_cursor] = ascii;
                gs_cursor++;
            }
        }
    }
}

// ============================================================================
// IL DISEGNO (render_app_gui del kernel, con la tela al posto della finestra)
// Si disegna in un buffer dell'app e solo alla fine si copia la tela finita
// nella superficie: il desktop la ricopia quando vuole, anche a meta' di un
// nostro fotogramma, e se trovasse il lavoro in corso vedrebbe la tela appena
// pulita, senza i pulsanti (un lampo, che si notava sulla calcolatrice: tanti
// pulsanti di vetro ridisegnati a ogni passaggio del mouse). Cosi' al
// peggio legge un misto di due fotogrammi finiti, quasi identici.
// ============================================================================
static uint32_t* gs_tela = 0;      // il buffer di disegno, righe da gs_stride
static uint32_t* gs_spento = 0;    // dove si disegnano gli elementi disattivati
static uint32_t gs_tela_px = 0;    // how many pixels the two buffers hold
static int gs_stride = 0;          // the canvas' rows (its width, at this frame)

// The window's surface fits its content (w x h): bigger when the window
// grew, smaller when it shrank a lot (the kernel decides; it may move it).
// Returns how many rows fit (h, or fewer if there was no memory).
static int gs_fit(gs_win_t* g, int w, int h) {
    uint32_t a = surface_resize(g->surf, w, h);
    if (a) {
        if (a != g->sa) { g->sa = a; surface_where(g->surf, &g->sbytes); }
        else if (g->sbytes < SURF_BYTES(w, h)) surface_where(g->surf, &g->sbytes);
    }
    int rows = (int)((g->sbytes - 4096) / ((uint32_t)w * 4));
    return rows < h ? rows : h;
}

// The canvas buffers, at least n pixels (the old contents do not matter)
static void gs_tela_ready(uint32_t n) {
    if (n <= gs_tela_px && gs_tela) return;
    if (gs_tela) free(gs_tela);
    if (gs_spento) free(gs_spento);
    gs_spento = 0;
    gs_tela = (uint32_t*)malloc(n * 4);
    gs_tela_px = gs_tela ? n : 0;
}

// Un elemento disattivato si disegna come gli altri, ma in gs_spento (che
// ha sotto la stessa tela), e poi si appoggia sulla tela sbiadito: i colori
// verso il grigio e a meta' trasparenza, come i controlli spenti di Aqua.
// Cosi' vale per ogni tipo di elemento, anche quelli che disegnano con
// gfx_target (la maniglia, la tendina), senza toccare gfx.c.
#define SPENTO_M 6                 // margine attorno: l'ombra dei pulsanti
static void gs_spento_fine(int x, int y, int w, int h, int cw, int ch) {
    int x0 = x - SPENTO_M, y0 = y - SPENTO_M, x1 = x + w + SPENTO_M, y1 = y + h + SPENTO_M;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cw) x1 = cw;
    if (y1 > ch) y1 = ch;
    for (int py = y0; py < y1; py++) {
        uint32_t* o = gs_tela + py * gs_stride;
        uint32_t* d = gs_spento + py * gs_stride;
        for (int px = x0; px < x1; px++) {
            uint32_t a = o[px], b = d[px];
            if (a == b) continue;
            int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
            int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
            int l = (br * 30 + bg * 59 + bb * 11) / 100;
            // Il colore va per tre quarti verso il suo grigio, schiarito
            l = l + (255 - l) / 5;
            br = (br + 3 * l) / 4; bg = (bg + 3 * l) / 4; bb = (bb + 3 * l) / 4;
            // E sulla tela solo per meta'
            ar = (ar * 45 + br * 55) / 100;
            ag = (ag * 45 + bg * 55) / 100;
            ab = (ab * 45 + bb * 55) / 100;
            o[px] = 0xFF000000 | ((uint32_t)ar << 16) | ((uint32_t)ag << 8) | (uint32_t)ab;
        }
    }
}

// Copia n pixel con rep movsl: una parola da 32 bit per volta, fatta dalla
// CPU (il memcpy della libreria va a byte, e qui si copiano fino a 3 MB)
static void gs_copia_pixel(uint32_t* dst, const uint32_t* src, int n) {
    asm volatile ("cld; rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

static void gs_render_el(int win);

// Con un dialogo aperto le altre finestre mostrano il loro ultimo fotogramma
// finito: lo si mette al posto di quello in corso solo per il disegno
static void gs_render(int win) {
    gs_win_t* g = &gs_win[win];
    if (gs_modale < 0 || win == gs_modale) { gs_render_el(win); return; }
    static gui_el_t salva[32];
    static unsigned char salva_off[32];
    int n = g->count;
    for (int i = 0; i < n; i++) { salva[i] = g->el[i]; salva_off[i] = g->off[i]; }
    for (int i = 0; i < g->prev_count; i++) { g->el[i] = g->prev[i]; g->off[i] = g->prev_off[i]; }
    g->count = g->prev_count;
    gs_render_el(win);
    for (int i = 0; i < n; i++) { g->el[i] = salva[i]; g->off[i] = salva_off[i]; }
    g->count = n;
}

// ============================================================================
// A TEXT NEVER COVERS A CONTROL (06-12-2026)
// A label placed by the app's own arithmetic (aligned to the right of
// something that shrinks with the window, say) can slide over a button when
// the window gets smaller: Tanks' "Match" over Start again. So before a
// text is drawn, the controls on its rows push it: one covering its start
// moves it just past their right edge, one further right ends it there
// (with "..." when it no longer fits). The first time a window's text is
// moved or cut, a line in the kernel's log (dmesg) names it, so the app's
// layout can be put right.
// ============================================================================
static int gs_is_control(int type) {
    switch (type & 0xFF) {
        case 2: case 4: case 6: case 9: case 10: case 11: case 12: case 14: return 1;
    }
    return 0;
}

// The text e's place (*x) and the first column it may not reach (*limit):
// 1 if a control moved or bounds it, 0 if only the window's edge does (a
// text running out of the window is cut with "..." too, but that is no
// layout error to report)
static int gs_text_room(gs_win_t* g, int e, int ox, int oy, int tw, int canvas_w, int* x, int* limit) {
    gui_el_t* t = &g->el[e];
    int y0 = oy + t->y, y1 = y0 + t->h;
    *limit = canvas_w;
    int hit = 0;
    for (int pass = 0; pass < 8; pass++) {           // moving past one may meet another
        int moved = 0;
        for (int k = 0; k < g->count; k++) {
            gui_el_t* c = &g->el[k];
            if (!gs_is_control(c->type)) continue;
            int cx0 = ox + c->x, cx1 = cx0 + c->w, cy0 = oy + c->y, cy1 = cy0 + c->h;
            if (cy1 <= y0 || cy0 >= y1) continue;        // not on its rows
            if (cx0 <= *x && cx1 > *x) { *x = cx1 + 8; moved = hit = 1; }
        }
        if (!moved) break;
    }
    for (int k = 0; k < g->count; k++) {
        gui_el_t* c = &g->el[k];
        if (!gs_is_control(c->type)) continue;
        int cx0 = ox + c->x, cy0 = oy + c->y, cy1 = cy0 + c->h;
        if (cy1 <= y0 || cy0 >= y1) continue;
        if (cx0 > *x && cx0 < *x + tw && cx0 - 6 < *limit) { *limit = cx0 - 6; hit = 1; }
    }
    return hit;
}

static void gs_draw_text(gs_win_t* g, int e, int ox, int oy, int canvas_w) {
    gui_el_t* el = &g->el[e];
    int bold = (el->type & 0x0400) != 0;
    int tw = bold ? get_prop_string_width_bold(el->text) : get_prop_string_width(el->text);
    int x = ox + el->x, y = oy + el->y, limit;
    int hit = gs_text_room(g, e, ox, oy, tw, canvas_w, &x, &limit);
    char cut[256];
    const char* s = el->text;
    if (x + tw > limit) {
        // as much as fits, with "..."
        int n = 0, dots = bold ? get_prop_string_width_bold("...") : get_prop_string_width("...");
        while (el->text[n] && n < 250) {
            cut[n] = el->text[n]; cut[n + 1] = '\0';
            int w = bold ? get_prop_string_width_bold(cut) : get_prop_string_width(cut);
            if (x + w + dots > limit) break;
            n++;
        }
        cut[n] = '\0';
        if (n) { cut[n] = '.'; cut[n + 1] = '.'; cut[n + 2] = '.'; cut[n + 3] = '\0'; }
        s = cut;
    }
    if (s != el->text || x != ox + el->x) {
        if (hit && !g->text_warned) {
            static char line[200];
            int k = 0;
            const char* a = "GUI: a text would cover a control and was moved or cut: \"";
            while (*a && k < 150) line[k++] = *a++;
            for (int i = 0; el->text[i] && k < 190; i++) line[k++] = el->text[i];
            line[k++] = '"'; line[k] = '\0';
            asm volatile ("int $0x80" : : "a"(1), "b"((unsigned int)line) : "memory");
            g->text_warned = 1;
        }
        if (!*s) return;
    }
    if (bold) draw_prop_string_bold(s, x, y, el->c1);
    else      draw_prop_string(s, x, y, el->c1);
}

static void gs_render_el(int win) {
    gs_win_t* g = &gs_win[win];
    int canvas_w = g->w - 2;
    int canvas_h = g->h - 33;
    if (canvas_w < 1) canvas_w = 1;
    if (canvas_h < 1) canvas_h = 1;
    canvas_h = gs_fit(g, canvas_w, canvas_h);          // the surface as big as the window
    if (canvas_h < 1) return;
    gs_tela_ready((uint32_t)canvas_w * canvas_h);
    // Senza memoria si disegna direttamente nella superficie, come prima
    backbuffer = gs_tela ? gs_tela : SURF_PX(g->sa);
    gs_stride = canvas_w;                              // gfx.c's rows are the canvas'
    fb_width = canvas_w;
    fb_height = canvas_h;

    // Coordinate degli elementi dentro la tela
    int app_x = EL_X - TELA_X, app_y = EL_Y - TELA_Y;
    int here = (gs_mwin == win);
    int mouse_x = here ? gs_mx : -1000, mouse_y = here ? gs_my : -1000;
    int is_clicking = here ? gs_click : 0;
    int blink = gs_blink_on();
    int dd = gs_dd_aperta(g);                  // la tendina aperta, -1 nessuna
    if (dd >= 0) is_clicking = 0;              // il mouse e' suo: niente si preme

    // A. SFONDO CENTRALE PINSTRIPE (righe da 2 pixel)
    draw_rect(0, 0, canvas_w, canvas_h, 0xFFFFFFFF);
    for (int ly = 2; ly < canvas_h; ly += 4) {
        int h = 2;
        if (ly + h > canvas_h) h = canvas_h - ly;
        draw_rect(0, ly, canvas_w, h, 0xFFE8E8E8);
    }

    for (int e = 0; e < g->count; e++) {
        gui_el_t* el = &g->el[e];
        int ex = app_x + el->x;
        int ey = app_y + el->y;
        // Il fuoco si vede solo nella finestra in primo piano, come nel kernel
        int focused = (g->focused && gs_focus_win == win && gs_focus_el == e);

        // Disattivato: si disegna a parte (gs_spento, con sotto la stessa
        // tela), senza pressione ne' fuoco, e alla fine si sbiadisce
        int spento = g->off[e] && gs_tela;
        int clic_vero = is_clicking;
        if (spento) {
            if (!gs_spento) gs_spento = (uint32_t*)malloc(gs_tela_px * 4);
            if (!gs_spento) spento = 0;
        }
        if (spento) {
            int y0 = ey - SPENTO_M, y1 = ey + el->h + SPENTO_M;
            if (y0 < 0) y0 = 0;
            if (y1 > canvas_h) y1 = canvas_h;
            for (int py = y0; py < y1; py++)
                gs_copia_pixel(gs_spento + py * gs_stride, gs_tela + py * gs_stride, canvas_w);
            backbuffer = gs_spento;
            is_clicking = 0;
            focused = 0;
        }

        if (el->type == 1) { // 1 = Pannello Satinato Dinamico
            uint32_t p_br = (el->c1 >> 16) & 0xFF;
            uint32_t p_bg = (el->c1 >> 8) & 0xFF;
            uint32_t p_bb = el->c1 & 0xFF;
            int p_sx = ex; if (p_sx < 0) p_sx = 0;
            int p_sy = ey; if (p_sy < 0) p_sy = 0;
            int p_ex = ex + el->w; if (p_ex > canvas_w) p_ex = canvas_w;
            int p_ey = ey + el->h; if (p_ey > canvas_h) p_ey = canvas_h;
            for (int py = p_sy; py < p_ey; py++) {
                uint32_t* row_ptr = &backbuffer[py * fb_width];
                for (int px = p_sx; px < p_ex; px++) {
                    uint32_t rel_x = px - ex;
                    uint32_t rel_y = py - ey;
                    uint32_t n = rel_x + (rel_y * 57325);
                    n = (n << 13) ^ n;
                    uint32_t nn = (n * (n * n * 15731 + 789221) + 1376312589);
                    int shift = ((nn % 7) - 3) * 6;     // escursione di +/- 18
                    int mod_r = p_br + shift, mod_g = p_bg + shift, mod_b = p_bb + shift;
                    if (mod_r < 0) mod_r = 0; else if (mod_r > 255) mod_r = 255;
                    if (mod_g < 0) mod_g = 0; else if (mod_g > 255) mod_g = 255;
                    if (mod_b < 0) mod_b = 0; else if (mod_b > 255) mod_b = 255;
                    row_ptr[px] = 0xFF000000 | (mod_r << 16) | (mod_g << 8) | mod_b;
                }
            }
        }
        else if (el->type == 2) { // 2 = Bottone 3D
            int is_pressed = (is_clicking && mouse_x >= ex && mouse_x <= ex + el->w &&
                              mouse_y >= ey && mouse_y <= ey + el->h);
            uint32_t light  = 0xFFFFFFFF;
            uint32_t shadow = 0xFF575757;

            // BUTTON_DEFAULT (0) = colore del tema. Qualunque altro valore e'
            // una scelta dell'app: velo, bordo e stato premuto si ricavano da li'.
            uint32_t body, veil, rim, body_pressed;
            if (el->c1 == BUTTON_DEFAULT) {
                body         = active_theme.button_body;
                body_pressed = active_theme.button_body_pressed;
                veil         = active_theme.button_veil;
                rim          = active_theme.button_rim;
            } else {
                body         = el->c1;
                body_pressed = gfx_derive_pressed(body);
                veil         = gfx_derive_veil(body);
                rim          = gfx_derive_rim(body);
            }
            uint32_t btn_bg = body;
            if (is_pressed) {
                // draw_button() rialza il corpo di 4/3 quando il light non e'
                // bianco: pre-scuriamo di 3/4 per ottenere il colore voluto.
                btn_bg = 0xFF000000
                    | ((((body_pressed >> 16) & 0xFF) * 3 / 4) << 16)
                    | ((((body_pressed >>  8) & 0xFF) * 3 / 4) <<  8)
                    |  ((  body_pressed        & 0xFF) * 3 / 4);
                light = 0xFFC0C0C0;
            }
            gfx_style_aqua(veil, rim);
            draw_button(ex, ey, el->w, el->h, btn_bg, light, shadow);
            draw_button_rays(ex, ey, el->w, el->h, RAYS_AUTO, is_pressed ? 55 : 70, active_theme.button_rays);
            gfx_style_reset();

            int text_width_px = get_prop_string_width_bold(el->text);
            int text_x = ex + (el->w / 2) - (text_width_px / 2);
            int text_y = ey + (el->h / 2) - 10;   // alzato di 2px
            draw_prop_string_bold_shadow(el->text, text_x, text_y, 3, 0xFF000000, 24);
            draw_prop_string_bold(el->text, text_x, text_y, el->c2);
        }
        else if ((el->type & 0xFF) == 3) { // 3 = free text (0x0400 = bold); never over a control
            gs_draw_text(g, e, app_x, app_y, canvas_w);
        }
        else if (el->type == 4) { // 4 = Campo di testo a riga singola
            draw_textfield(ex, ey, el->w, el->h, el->c1);

            // 1. La larghezza del testo fino al cursore
            int cursor_offset = 0;
            for (int k = 0; k < gs_cursor && el->text[k] != '\0'; k++)
                cursor_offset += tb_char_w((unsigned char)el->text[k]);

            // 2. Scorrimento orizzontale, solo per il campo con il fuoco
            int text_area_w = el->w - 8;
            int scroll_x = 0;
            if (focused && cursor_offset > text_area_w - 12) scroll_x = cursor_offset - (text_area_w - 12);

            // 3. Testo tagliato sui bordi
            draw_prop_string_clipped(el->text, ex + 4 - scroll_x, ey + 4, 0xFF000000, ex + 2, ey + 2, el->w - 4, el->h - 4);

            // 4. Cursore a blocco, largo quanto il carattere che copre
            if (focused && blink) {
                int cx = ex + 4 + cursor_offset - scroll_x;
                int cy = ey + 4;
                char char_under_cursor = el->text[gs_cursor];
                int block_w = 8;
                if (char_under_cursor != '\0' && FONT_HAS((unsigned char)char_under_cursor))
                    block_w = tb_char_w((unsigned char)char_under_cursor);
                if (cx >= ex + 2 && cx + block_w <= ex + el->w - 2) {
                    draw_rect(cx, cy, block_w, 16, 0xFF000000);
                    if (char_under_cursor != '\0') {
                        char temp_str[2] = {char_under_cursor, '\0'};
                        draw_prop_string_clipped(temp_str, cx, cy, 0xFFFFFFFF, ex + 2, ey + 2, el->w - 4, el->h - 4);
                    }
                }
            }
        }
        else if (el->type == 6) { // 6 = AREA DI TESTO MULTILINEA
            draw_textfield(ex, ey, el->w, el->h, el->c1);
            int ti = el->c2 & 0xFF;
            if (ti < TA_MAX && g->ta[ti].buf) {
                gs_ta_t* ta = &g->ta[ti];
                int ro  = ta_readonly(el);
                int n   = ta_layout(ta, ta_wrap_w(ta, el));
                int vis = ta_visible(ta, el);
                int cl  = ta_line_of(n, ta->cursor);

                // Quando il cursore si muove (si scrive, frecce, clic) torna in
                // vista; non a ogni disegno, se no la maniglia trascinata
                // tornerebbe subito indietro
                int hs = ta_hs(el), view_w = ta_inner_w(ta, el), hmax = 0;
                if (hs) {
                    hmax = ta_max_w(ta, n) + 8 - view_w;
                    if (hmax < 0) hmax = 0;
                }
                if (focused && !ro && ta->follow) {
                    if (cl < ta->scroll) ta->scroll = cl;
                    if (cl >= ta->scroll + vis) ta->scroll = cl - vis + 1;
                    if (hs) {                                 // and sideways, with some room
                        int cx0 = ta_x_of(ta, cl, ta->cursor);
                        if (cx0 < ta->hscroll) ta->hscroll = cx0 - view_w / 4;
                        if (cx0 > ta->hscroll + view_w - 4) ta->hscroll = cx0 - view_w * 3 / 4;
                    }
                }
                ta->follow = 0;
                if (ta->hscroll > hmax) ta->hscroll = hmax;
                if (ta->hscroll < 0 || !hs) ta->hscroll = 0;
                int hx = ta->hscroll;
                int max_scroll = n - vis;
                if (max_scroll < 0) max_scroll = 0;
                if (ta->scroll > max_scroll) ta->scroll = max_scroll;
                if (ta->scroll < 0) ta->scroll = 0;

                // The line numbers: a grey column, one number for each line
                // of the text (a line wrapped onto more rows has it only on
                // its first), the cursor's line darker
                int gut = ta_gutter(el);
                if (gut) {
                    draw_rect(ex + 2, ey + 2, gut, ta_text_h(ta, el), 0xFFECEEF2);
                    draw_rect(ex + 2 + gut - 1, ey + 2, 1, ta_text_h(ta, el), 0xFFC8CCD4);
                    int num = 1;                              // the line of the first row shown
                    for (int i = 0; i < ta_starts[ta->scroll] && i < ta->len; i++) if (ta->buf[i] == '\n') num++;
                    int cur_num = 1;
                    for (int i = 0; i < ta->cursor && i < ta->len; i++) if (ta->buf[i] == '\n') cur_num++;
                    for (int L = ta->scroll; L < n && L < ta->scroll + vis; L++) {
                        int first = (L == 0) || ta->buf[ta_starts[L] - 1] == '\n';
                        if (L > ta->scroll && first) num++;
                        if (!first) continue;
                        char t[12];
                        itoa(num, t, 10);
                        int tw = get_prop_string_width(t);
                        draw_prop_string(t, ex + 2 + gut - 6 - tw, ey + 4 + (L - ta->scroll) * TA_LINE_H,
                                         (num == cur_num && focused) ? 0xFF303844 : 0xFF98A0AC);
                    }
                }

                // Righe visibili, tagliate prima della barra di scorrimento
                int bars = ta_bars(ta, el);
                int clip_w = el->w - 4 - ta_vb_w(ta, el) - gut;
                for (int L = ta->scroll; L < n && L < ta->scroll + vis; L++) {
                    int a = ta_starts[L], b = ta_line_end(ta, n, L);
                    // scrolled sideways: the characters wholly left of the
                    // view are skipped (a long line has more than 255)
                    int px = 0;
                    while (hx && a < b && px + ta_char_w((unsigned char)ta->buf[a]) <= hx) px += ta_char_w((unsigned char)ta->buf[a++]);
                    char line[256];
                    int k = 0;
                    for (int i = a; i < b && k < 255; i++) line[k++] = ta->buf[i];
                    line[k] = '\0';
                    draw_prop_string_clipped(line, ex + 4 + gut + px - hx, ey + 4 + (L - ta->scroll) * TA_LINE_H,
                                             0xFF000000, ex + 2 + gut, ey + 2, clip_w, ta_text_h(ta, el));
                }

                // Cursore: una barretta sottile
                if (focused && !ro && blink && cl >= ta->scroll && cl < ta->scroll + vis) {
                    int cx = ex + 4 + gut + ta_x_of(ta, cl, ta->cursor) - hx;
                    int cy = ey + 4 + (cl - ta->scroll) * TA_LINE_H;
                    if (cx >= ex + 2 + gut && cx < ex + 2 + gut + clip_w) draw_rect(cx, cy, 2, TA_LINE_H, 0xFF000000);
                }

                // Barra di scorrimento, solo se il testo non ci sta tutto
                if ((bars & 1) && n > vis) {
                    int sx = ex + el->w - 2 - TA_SB_W;
                    int sy = ey + 2, sh = ta_text_h(ta, el);
                    int end = (sh >= 2 * 20 + 15) ? 20 : 0;
                    draw_scroll_track(sx, sy, TA_SB_W, sh, end > 0);
                    int gy = sy + end, gh = sh - 2 * end;
                    int th = gh * vis / n;
                    if (th < 15) th = 15;
                    if (th > gh) th = gh;
                    int tyy = gy + (gh - th) * ta->scroll / max_scroll;
                    draw_glass_scroll_thumb(sx, tyy, TA_SB_W, th, 1,
                                            lb_drag_win == win && lb_drag_el == e && !lb_drag_h);
                }
                // The horizontal bar along the bottom, only when a row is
                // wider than the view
                if (bars & 2) {
                    int gx, gw, tx, tw, ms;
                    int by = ey + el->h - 2 - TA_SB_W;
                    int has = ta_hbar(ta, el, n, &gx, &gw, &tx, &tw, &ms);
                    draw_scroll_track(ex + gx, by, gw, TA_SB_W, 0);
                    if (has) draw_glass_scroll_thumb(ex + tx, by, TA_SB_W, tw, 0,
                                                     lb_drag_win == win && lb_drag_el == e && lb_drag_h);
                }
            }
        }
        else if (el->type == 7) { // 7 = DISPLAY DI VETRO
            draw_glass_display(ex, ey, el->w, el->h, el->c1);
            // Cifre ingrandite se il display e' abbastanza alto, allineate a
            // destra come su ogni calcolatrice, centrate in verticale
            int sc = (el->h >= 48) ? 2 : 1;
            int tw = get_prop_string_width_bold_scaled(el->text, sc);
            if (sc == 2 && tw > el->w - 20) {
                sc = 1;
                tw = get_prop_string_width_bold_scaled(el->text, sc);
            }
            int tx = ex + el->w - 12 - tw;
            if (tx < ex + 8) tx = ex + 8;
            int ty = ey + (el->h - 16 * sc) / 2;
            draw_prop_string_bold_scaled(el->text, tx + 1, ty + 1, 0xFF000000, sc, 90);  // ombra
            draw_prop_string_bold_scaled(el->text, tx, ty, el->c2, sc, 255);
        }
        else if (el->type == 8) { // 8 = BARRA DI AVANZAMENTO ARCOBALENO
            draw_rainbow_progress(ex, ey, el->w, el->h, el->c1, el->c2);
            if (el->text[0] && el->h >= 18) {
                int tw = get_prop_string_width_bold(el->text);
                draw_prop_string_bold_halo(el->text, ex + (el->w - tw) / 2,
                                           ey + (el->h - 16) / 2, 0xFF101418);
            }
        }
        else if (el->type == 9 || el->type == 10) { // 9 CASELLA, 10 SCELTA (radio)
            // Si preme tenendo giu' il tasto sulla casella o sulla scritta
            int pr = (is_clicking && mouse_x >= ex && mouse_x <= ex + el->w &&
                      mouse_y >= ey && mouse_y <= ey + el->h);
            int by = ey + (el->h - 16) / 2;
            if (el->type == 9) draw_checkbox(ex, by, 16, el->c1 != 0, pr);
            else               draw_radio(ex, by, 16, el->c1 != 0, pr);
            draw_prop_string(el->text, ex + 22, ey + (el->h - 16) / 2, 0xFF000000);
        }
        else if (el->type == 11) { // 11 = MENU A TENDINA: qui solo il pulsante
            // Il testo e' l'elenco delle voci separate da '\n'; c1 la scelta
            char t[64];
            const char* p = el->text;
            for (int i = 0; i < (int)el->c1 && *p; i++) {
                while (*p && *p != '\n') p++;
                if (*p == '\n') p++;
            }
            int k = 0;
            while (*p && *p != '\n' && k < 63) t[k++] = *p++;
            t[k] = '\0';
            int pr = (e == dd) || (is_clicking && mouse_x >= ex && mouse_x <= ex + el->w &&
                                   mouse_y >= ey && mouse_y <= ey + el->h);
            draw_popup_button(ex, ey, el->w, el->h, t, pr);
        }
        else if (el->type == 12) { // 12 = ELENCO CON SELEZIONE
            draw_textfield(ex, ey, el->w, el->h, 0xFFFFFFFF);
            gs_lb_t* lb = gs_lb(win, (int)el->c2);
            if (lb) {
                int vis = lb_visible(el);
                int ms = lb_max_scroll(lb, el);
                if (lb->scroll > ms) lb->scroll = ms;
                if (lb->scroll < 0) lb->scroll = 0;
                int gy, gh, ty, th;
                int bar = lb_bar(lb, el, &gy, &gh, &ty, &th);
                int iw = el->w - 4 - (bar ? TA_SB_W : 0);       // larghezza delle righe
                int top = ey + 2, bot = ey + el->h - 2;
                // Righe a strisce, come gli elenchi di Mac OS X: bianca e
                // azzurrina, anche sotto l'ultima voce
                const char* p = lb->buf;
                for (int i = 0; i < lb->scroll && *p; i++) {
                    while (*p && *p != '\n') p++;
                    if (*p == '\n') p++;
                }
                for (int r = 0; top + r * LB_ROW < bot; r++) {
                    int item = lb->scroll + r;
                    int ry = top + r * LB_ROW;
                    int rh = LB_ROW;
                    if (ry + rh > bot) rh = bot - ry;
                    uint32_t ink = 0xFF000000;
                    if (item == lb->sel) {
                        if (focused) {
                            // Con il fuoco nel colore dei menu, piu' chiaro in cima
                            for (int k = 0; k < rh; k++) {
                                int a = 256 - k * 256 / LB_ROW;
                                uint32_t c1 = active_theme.menu_hover_lines, c2 = active_theme.menu_hover_bg;
                                uint32_t c = 0xFF000000
                                    | (((((c1 >> 16) & 0xFF) * a + ((c2 >> 16) & 0xFF) * (256 - a)) >> 8) << 16)
                                    | (((((c1 >> 8) & 0xFF) * a + ((c2 >> 8) & 0xFF) * (256 - a)) >> 8) << 8)
                                    | ((((c1 & 0xFF) * a + (c2 & 0xFF) * (256 - a)) >> 8));
                                draw_rect(ex + 2, ry + k, iw, 1, c);
                            }
                            ink = 0xFFFFFFFF;
                        } else {
                            draw_rect(ex + 2, ry, iw, rh, 0xFFD4D4D4);   // senza fuoco: grigio
                        }
                    } else {
                        draw_rect(ex + 2, ry, iw, rh, (item % 2) ? 0xFFEDF3FE : 0xFFFFFFFF);
                    }
                    if (item < lb->n && *p) {
                        char t[128];
                        int k = 0;
                        while (*p && *p != '\n') { if (k < 127) t[k++] = *p; p++; }
                        if (*p == '\n') p++;
                        t[k] = '\0';
                        draw_prop_string_clipped(t, ex + 8, ry + (LB_ROW - 16) / 2, ink,
                                                 ex + 2, top, iw - 4, bot - top);
                    }
                }
                if (bar) {
                    int sx = ex + el->w - 2 - TA_SB_W;
                    draw_scroll_track(sx, ey + 2, TA_SB_W, el->h - 4, gy > 2);
                    draw_glass_scroll_thumb(sx, ey + ty, TA_SB_W, th, 1,
                                            lb_drag_win == win && lb_drag_el == e);
                }
            }
        }
        else if (el->type == 14) { // 14 = ICON BUTTON: highlight, image, label
            int in = mouse_x >= ex && mouse_x < ex + el->w && mouse_y >= ey && mouse_y < ey + el->h;
            if (in) gs_tint_round(ex, ey, el->w, el->h, 8, active_theme.menu_hover_bg, is_clicking ? 110 : 60);
            int side = (int)el->c1, iv = (int)el->c2;
            int ix = ex + (el->w - side) / 2, iy = ey + 6;
            if (iv >= 0 && iv < IV_MAX && g->iv[iv].ok && g->iv[iv].px &&
                g->iv[iv].w == side && g->iv[iv].h == side) {
                uint32_t* pixels = g->iv[iv].px;
                for (int py = 0; py < side; py++)
                    for (int px = 0; px < side; px++) {
                        uint32_t c = pixels[py * side + px];
                        uint32_t a = c >> 24;
                        if (a == 255)   draw_pixel(ix + px, iy + py, c);
                        else if (a > 0) blend_pixel(ix + px, iy + py, c | 0xFF000000u, (int)a);
                    }
            }
            int tw = get_prop_string_width(el->text);
            draw_prop_string(el->text, ex + (el->w - tw) / 2, iy + side + 8, 0xFF000000);
        }
        else if (el->type == 13) { // 13 = IMAGE VIEW: invisible while it has no image
            int iv = (int)el->c2;
            if (iv >= 0 && iv < IV_MAX && g->iv[iv].ok && g->iv[iv].px &&
                g->iv[iv].w == el->w && g->iv[iv].h == el->h) {
                uint32_t* pixels = g->iv[iv].px;
                for (int iy = 0; iy < el->h; iy++)
                    for (int ix = 0; ix < el->w; ix++) {
                        uint32_t c = pixels[iy * el->w + ix];
                        uint32_t a = c >> 24;
                        if (a == 255)   draw_pixel(ex + ix, ey + iy, c);
                        else if (a > 0) blend_pixel(ex + ix, ey + iy, c | 0xFF000000u, (int)a);
                    }
            }
        }
        else if (el->type == 5) { // 5 = A 32-BIT IMAGE: the pixels are in the app
            // 0xAARRGGBB with straight alpha: transparent pixels let the
            // window show through (icons have no box around them). The old
            // images (alpha 0xFF everywhere) look the same as before.
            uint32_t* pixels = (uint32_t*)el->c1;
            for (int iy = 0; iy < el->h; iy++)
                for (int ix = 0; ix < el->w; ix++) {
                    uint32_t c = pixels[iy * el->w + ix];
                    uint32_t a = c >> 24;
                    if (a == 255)   draw_pixel(ex + ix, ey + iy, c);
                    else if (a > 0) blend_pixel(ex + ix, ey + iy, c | 0xFF000000u, (int)a);
                }
        }

        if (spento) {
            backbuffer = gs_tela;
            is_clicking = clic_vero;
            gs_spento_fine(ex, ey, el->w, el->h, canvas_w, canvas_h);
        }
    }

    // La tendina aperta va sopra tutto il resto, per ultima
    if (dd >= 0) {
        gui_el_t* el = &g->el[dd];
        int n = 1;
        for (const char* p = el->text; *p; p++) if (*p == '\n') n++;
        int lx = app_x + el->x;
        int ly = app_y + gs_dd_list_y(el->y, el->h, n, g->h);
        int hover = -1;
        if (here && mouse_x >= lx && mouse_x < lx + el->w &&
            mouse_y >= ly + 4 && mouse_y < ly + 4 + n * GS_DD_ITEM_H)
            hover = (mouse_y - ly - 4) / GS_DD_ITEM_H;
        draw_popup_list(lx, ly, el->w, el->text, (int)el->c1, hover);
    }

    // La tela finita va nella superficie, una riga dopo l'altra
    if (gs_tela) {
        // same rows on both sides: one copy
        gs_copia_pixel(SURF_PX(g->sa), gs_tela, canvas_w * canvas_h);
    }

    surface_header_t* hd = SURF_HD(g->sa);
    hd->stride = canvas_w;
    // The robot's tray, if one of the elements is it (element 15): its
    // center and base inside the content, for the desktop
    hd->tray_on = 0;
    for (int i = 0; i < g->count; i++) {
        if ((g->el[i].type & 0xFF) != 15) continue;
        hd->tray_cx = app_x + g->el[i].x + g->el[i].w / 2;
        hd->tray_base = app_y + g->el[i].y + g->el[i].h - 2;
        hd->tray_on = 1;
        break;
    }
    hd->w = canvas_w;
    hd->h = canvas_h;
    hd->min_w = g->min_w;
    hd->min_h = g->min_h;
    hd->version++;
    hd->magic = SURF_MAGIC;
}

// ============================================================================
// IL GIRO: disegno, avviso al desktop, attesa di un evento
// ============================================================================
static int gs_win_of_surf(int surf) {
    for (int i = 0; i < GS_WINS; i++)
        if (gs_win[i].used && gs_win[i].surf == surf) return i;
    return -1;
}

// Is another copy of this app running? Same name in the process list (the
// file without ".edxi"), not finished. Before any window is made.
int gui_single_instance(void) {
    proc_info_t* list;
    int n = proc_list_all(&list), me = get_pid();
    const char* name = 0;
    for (int i = 0; i < n; i++) if (list[i].pid == me) name = list[i].name;
    int found = 0;
    for (int i = 0; name && i < n && !found; i++) {
        if (list[i].pid == me || list[i].state == 2) continue;
        if (strcmp(list[i].name, name) != 0) continue;
        msg_t m;
        m.type = APP_ACTIVATE;
        msg_send(list[i].pid, &m);
        found = 1;
    }
    if (list) free(list);
    if (found) return 1;
    return 0;
}

// Messaggi del kernel per il robottino (ROBOT_TEXT, ROBOT_STATE in kernel.c)
#define ROBOT_TEXT  108
#define ROBOT_STATE 109

// ============================================================================
// THE SAME FRAME AGAIN (02-12-2026)
// ============================================================================
// An app goes round its loop at every message, and every round used to draw
// the whole window and send it to the desktop, which drew it on the screen
// again: the mouse only passing over a big window (the file manager) cost
// two full redraws per movement, and in QEMU the cursor jumped. Now each
// frame has a signature of everything it shows; when it matches the last
// one sent, nothing is drawn or sent. It covers: the elements as the app
// gave them, the disabled ones, the size, the pixels of the app's images,
// the text areas' and lists' contents and places, the focus and the
// cursor's blink, the modal dialog, the mouse's place over an icon and
// the button, and gs_gen, which every message but a plain mouse move
// changes. An open drop-down follows the mouse inside its list: always drawn.
static uint32_t gs_gen = 0;

static uint32_t fnv(uint32_t h, const void* p, int n) {
    const unsigned char* b = (const unsigned char*)p;
    for (int i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
static uint32_t fnv_words(uint32_t h, const uint32_t* p, int n) {
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static int gs_dd_aperta(gs_win_t* g);

static uint32_t gs_frame_sig(int win) {
    gs_win_t* g = &gs_win[win];
    if (gs_dd_aperta(g) >= 0) return g->last_sig + 1;
    uint32_t h = 2166136261u;
    int v[8] = { g->w, g->h, g->count, g->focused, gs_gen, gs_modale, gs_focus_win, gs_focus_el };
    h = fnv(h, v, sizeof(v));
    if (gs_focus_win == win && g->focused) {
        int f[2] = { gs_cursor, gs_blink_on() };
        h = fnv(h, f, sizeof(f));
    }
    h = fnv(h, g->off, g->count);
    int here = (gs_mwin == win);
    int mx = here ? gs_app_x() : -1000, my = here ? gs_app_y() : -1000;
    int ck = here ? gs_click : 0;
    h = fnv(h, &ck, sizeof(ck));
    for (int e = 0; e < g->count; e++) {
        gui_el_t* el = &g->el[e];
        int tl = 0;
        while (tl < 255 && el->text[tl]) tl++;
        h = fnv(h, el, (int)((char*)el->text - (char*)el));      // type, place, size, c1, c2
        h = fnv(h, el->text, tl);
        int t = el->type & 0xFF;
        // The mouse with the button up changes only the icons' highlight
        // (the rest moves only while pressed, and that bumps gs_gen): over
        // an icon its exact place counts, as gs_render tests it. (A margin
        // here once made the frame drawn just before the mouse entered and
        // not again when it did: the highlight came and went.)
        if (t == 14 && mx >= el->x - 4 && mx <= el->x + el->w + 4 && my >= el->y - 4 && my <= el->y + el->h + 6) {
            int at[2] = { mx, my };
            h = fnv(h, at, sizeof(at));
        }
        if (t == 5 && el->c1 && el->w > 0 && el->h > 0)       // the app's own pixels
            h = fnv_words(h, (const uint32_t*)el->c1, el->w * el->h);
    }
    for (int i = 0; i < TA_MAX; i++) {
        gs_ta_t* ta = &g->ta[i];
        if (!ta->buf) continue;
        // the text by its version: hashing a long text at every frame would cost
        int f[6] = { ta->len, ta->cursor, ta->scroll, ta->follow, (int)ta->ver, ta->hscroll };
        h = fnv(h, f, sizeof(f));
    }
    for (int i = 0; i < LB_MAX; i++) {
        gs_lb_t* lb = &g->lb[i];
        if (!lb->buf) continue;
        int f[3] = { lb->n, lb->sel, lb->scroll };
        h = fnv(h, f, sizeof(f));
        int n = 0;
        while (n < LB_CAP && lb->buf[n]) n++;
        h = fnv(h, lb->buf, n);
    }
    for (int i = 0; i < IV_MAX; i++) {
        int f[4] = { g->iv[i].w, g->iv[i].h, (int)g->iv[i].px, g->iv[i].ok };
        h = fnv(h, f, sizeof(f));
    }
    return h | 1;                 // never 0: a new window's last_sig
}

static void gs_message(const msg_t* m) {
    // Anything but the mouse moving with the button up may change what the
    // window shows in ways the elements do not tell (a key in a text area,
    // a click on a list, the theme): the next frame is drawn in any case
    if (!(m->type == WIN_MOUSE && !(m->data[3] & 1) && !gs_click)) gs_gen++;
    // Dal kernel: un pezzo di risposta del robottino da ritirare e accodare
    // nell'area di testo che l'app ha indicato a robot_ask. ROBOT_STATE serve
    // solo a svegliare l'app, che rilegge lo stato e si ridisegna.
    if (m->from == 0) {
        if (m->type == ROBOT_TEXT) {
            static char buf[4096];
            int n = 0;
            asm volatile ("int $0x80" : : "a"(42), "b"((unsigned int)buf), "c"(sizeof(buf)),
                          "d"((unsigned int)&n) : "memory");
            if (n > 0) gs_ta_write(0, (int)m->data[1], buf, 1);
        }
        return;
    }
    // Another copy of this app was started (gui_single_instance): the main
    // window comes to the front instead (or the dialog open over it)
    if (m->type == APP_ACTIVATE) {
        int w = gs_modale >= 0 ? gs_modale : 0;
        if (gs_win[w].used) {
            msg_t r;
            r.type = WIN_RAISE;
            r.data[0] = (uint32_t)gs_win[w].surf;
            msg_send(gs_de, &r);
        }
        return;
    }
    if (m->from != gs_de) return;
    int win = gs_win_of_surf((int)m->data[0]);
    if (win < 0) return;
    // Con un dialogo aperto le altre finestre non si toccano (si possono
    // pero' ridimensionare, ridisegnare e chiudere)
    if (gs_modale >= 0 && win != gs_modale &&
        (m->type == WIN_MOUSE || m->type == WIN_KEY || m->type == WIN_MENU)) {
        // Il mouse e' altrove: per il dialogo e' come se fosse uscito (un
        // tasto premuto nel dialogo e rilasciato qui non e' un clic)
        if (m->type == WIN_MOUSE) {
            gs_mwin = win; gs_mx = gs_my = -1000; gs_click = 0;
            // Un clic sulla finestra sotto: il desktop l'ha portata davanti,
            // ma chi deve rispondere e' il dialogo, che torna in primo piano
            if (m->data[3] & 1) {
                msg_t r;
                r.type = WIN_RAISE;
                r.data[0] = (uint32_t)gs_win[gs_modale].surf;
                msg_send(gs_de, &r);
            }
        }
        return;
    }
    if (m->type == WIN_MOUSE) {
        int click = (int)(m->data[3] & 1);
        gs_mwin = win;
        gs_mx = (int)m->data[1];
        gs_my = (int)m->data[2];
        if (click && !gs_click) gs_press(win);
        else if (click && lb_drag_win == win) {
            // La maniglia di un elenco presa: segue il mouse
            gs_win_t* g = &gs_win[win];
            if (lb_drag_el < g->count && g->el[lb_drag_el].type == 12) {
                gui_el_t* el = &g->el[lb_drag_el];
                gs_lb_t* lb = gs_lb(win, (int)el->c2);
                if (lb) lb_drag_to(lb, el, gs_app_y() - 2 - el->y);
            } else if (lb_drag_el < g->count && g->el[lb_drag_el].type == 6) {
                gui_el_t* el = &g->el[lb_drag_el];
                int ti = el->c2 & 0xFF;
                if (ti < TA_MAX && g->ta[ti].buf) {
                    if (lb_drag_h) ta_hdrag_to(&g->ta[ti], el, gs_app_x() - el->x);
                    else ta_drag_to(&g->ta[ti], el, gs_app_y() - 2 - el->y);
                }
            }
        }
        if (!click) lb_drag_win = -1;
        gs_click = click;
    } else if (m->type == WIN_KEY) {
        gs_scancode(win, (int)m->data[1], (int)m->data[2]);
    } else if (m->type == WIN_RESIZE) {
        // La nuova misura, mai sotto il minimo (come fa il kernel al rilascio
        // della cornice)
        gs_win_t* g = &gs_win[win];
        g->w = (int)m->data[1];
        g->h = (int)m->data[2];
        if (g->w < g->min_w) g->w = g->min_w;
        if (g->h < g->min_h) g->h = g->min_h;
    } else if (m->type == WIN_MENU) {
        gs_win[win].menu_action = (int)m->data[1];
    } else if (m->type == WIN_THEME) {
        char tema[64];                      // il tema e' cambiato: si ricarica
        theme_get(tema);
        theme_load(tema);
    } else if (m->type == WIN_FOCUS) {
        gs_win[win].focused = (int)m->data[1];
    } else if (m->type == WIN_CLOSE) {
        if (win == 0) exit(0);
        gs_close(win);              // una finestra figlia: l'app continua
    }
}

void gs_yield(uint32_t timeout) {
    msg_t m;
    for (int i = 0; i < GS_WINS; i++) {
        if (!gs_win[i].used) continue;
        // Nothing to show that is not already shown: neither drawn nor sent
        uint32_t sig = gs_frame_sig(i);
        if (sig == gs_win[i].last_sig) continue;
        gs_win[i].last_sig = sig;
        gs_render(i);
        m.type = WIN_SHOW;
        m.data[0] = (uint32_t)gs_win[i].surf;
        msg_send(gs_de, &m);
    }

    // Con un campo che ha il fuoco ci si sveglia ogni mezzo secondo: il
    // cursore deve lampeggiare anche se nessuno tocca niente
    if (gs_focus_win >= 0 && gs_win[gs_focus_win].focused && timeout > 50) timeout = 50;

    // Si leggono gli eventi arrivati, ma ci si ferma a ogni pressione o
    // rilascio del tasto: l'app deve vederli in due giri distinti, altrimenti
    // un clic veloce (premuto e rilasciato nello stesso pacchetto) le
    // sfuggirebbe. Il resto resta nella casella per il giro dopo.
    int prima = gs_click;
    if (!msg_receive(&m, timeout)) return;
    gs_message(&m);
    while (gs_click == prima && msg_receive(&m, 0)) gs_message(&m);
}
