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

// COMPILAZIONE (con build_apps.sh: va collegato a ogni app, come gli altri
// pezzi della libreria)
// i686-elf-gcc -m32 -ffreestanding -fno-pie -fno-pic -nostdlib -O0 -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c antem_libc/gui_dialog.c -o gui_dialog.o
//
// I DIALOGHI: un messaggio, una domanda Si'/No, la scelta di un file da
// aprire o da salvare. Sono bloccanti, come MessageBox di Windows: l'app
// chiama la funzione e riceve la risposta. Nel frattempo il dialogo e' una
// finestra figlia dell'app, che gira qui con le stesse funzioni gui_* delle
// app; le altre finestre dell'app restano ferme al loro ultimo fotogramma e
// non sentono mouse e tasti (gs_modal). Un dialogo puo' aprirne un altro
// (salvando sopra un file esistente si chiede se sostituirlo).

#include "gfx.h"
#include "stdio.h"
#include "string.h"
#include "unistd.h"
#include "gui_surface.h"

extern int current_gui_window;

#define DLG_MARGINE 16
#define DLG_RIGA    18          // distanza fra le righe del testo
#define DLG_RIGHE   12          // righe al massimo nel testo di un messaggio

// La risposta: -1 finche' l'utente non ha scelto. I pulsanti hanno un
// callback senza argomenti, quindi scrivono qui.
static int dlg_risposta = -1;
static void dlg_si(void)      { dlg_risposta = 1; }
static void dlg_no(void)      { dlg_risposta = 0; }
static void dlg_su(void)      { dlg_risposta = 2; }  // la cartella sopra

static int dlg_modale = -1;     // il dialogo aperto, per quelli annidati

// Apre la finestra del dialogo: diventa la tela delle gui_* e l'unica che
// sente mouse e tasti. Restituisce il suo numero, -1 se non si puo' aprire.
static int dlg_apri(const char* titolo, int w, int h) {
    int win = gui_spawn_window(titolo, w, h);
    if (win < 0) return -1;
    gs_set_kind(win, 1);         // an alert: the desktop opens it in the middle
    gui_set_context(win);
    gui_set_window_min_size(w, h);
    while (get_key()) ;          // via i tasti premuti prima
    gs_modal(win);
    dlg_risposta = -1;
    return win;
}

// Chiude il dialogo e rida' la tela e il mouse a chi c'era prima
static void dlg_chiudi(int win, int prima, int modale_prima) {
    gs_close_win(win);
    gs_modal(modale_prima);
    gui_set_context(prima);
}

// Divide il testo in righe larghe al piu' w pixel: a capo ai '\n' e
// all'ultimo spazio prima che la riga trabocchi. Restituisce quante righe.
static int dlg_righe(const char* t, int w, char out[][128]) {
    int n = 0;
    while (*t && n < DLG_RIGHE) {
        int k = 0, spazio = -1;
        char* r = out[n];
        while (*t && *t != '\n' && k < 127) {
            r[k] = *t;
            r[k + 1] = '\0';
            if (get_prop_string_width(r) > w && k > 0) {
                if (spazio > 0) { t -= k - spazio; k = spazio; }   // si torna allo spazio
                break;
            }
            if (*t == ' ') spazio = k;
            k++;
            t++;
        }
        r[k] = '\0';
        while (*t == ' ') t++;       // la riga dopo non comincia con uno spazio
        if (*t == '\n') t++;
        n++;
    }
    return n;
}

// Messaggio e domanda: il testo e i pulsanti (uno o due). Il primo e' quello
// scelto con Invio; Esc risponde 0.
static int dlg_avviso(const char* titolo, const char* testo, const char* si, const char* no) {
    static char righe[DLG_RIGHE][128];
    int W = 380;
    int n = dlg_righe(testo ? testo : "", W - 8 - 2 * DLG_MARGINE, righe);
    int H = 34 + 18 + n * DLG_RIGA + 20 + 25 + 14;   // (25: the buttons' standard height)

    int prima = current_gui_window, modale_prima = dlg_modale;
    int win = dlg_apri(titolo, W, H);
    if (win < 0) return 0;
    dlg_modale = win;

    while (dlg_risposta < 0) {
        gui_poll_events();
        if (!gui_is_window_open(win)) { dlg_risposta = 0; break; }   // chiuso con la X
        gui_set_context(win);
        gui_clear();
        for (int i = 0; i < n; i++)
            gui_text(ANCHOR_TL, DLG_MARGINE, 14 + i * DLG_RIGA, righe[i], 0xFF000000);
        gui_action_button(ANCHOR_BR, DLG_MARGINE, 12, 90, 25, BUTTON_DEFAULT, 0xFF000000, si, dlg_si);
        if (no)
            gui_action_button(ANCHOR_BR, DLG_MARGINE + 100, 12, 90, 25, 0xFFE8E8E8, 0xFF000000, no, dlg_no);
        char c;
        while ((c = get_key())) {
            if (c == '\n') dlg_risposta = 1;
            if (c == 27)   dlg_risposta = 0;
        }
        if (dlg_risposta < 0) gui_yield();
    }
    int r = dlg_risposta;
    dlg_modale = modale_prima;
    dlg_chiudi(win, prima, modale_prima);
    return r;
}

int gui_message(const char* title, const char* text) {
    return dlg_avviso(title, text, "OK", 0);
}

int gui_ask(const char* title, const char* text) {
    return dlg_avviso(title, text, "Yes", "No");      // "Si'" con l'accento, in UTF-8
}

// ============================================================================
// APRIRE E SALVARE: l'elenco di una cartella
// ============================================================================
#define DLG_NOMI  128            // voci al massimo in una cartella
#define DLG_NOME  64

static char dlg_cartella[256];
static char dlg_nomi[DLG_NOMI][DLG_NOME];
static int  dlg_tipo[DLG_NOMI];  // 1 cartella, 0 file
static char dlg_vista[DLG_NOMI][DLG_NOME + 2];   // come si vede: le cartelle con '/'
static const char* dlg_voci[DLG_NOMI];
static int  dlg_ordine[DLG_NOMI];
static int  dlg_n = 0;

// dir + "/" + nome in out (max caratteri)
static void dlg_unisci(char* out, int max, const char* dir, const char* nome) {
    int k = 0;
    for (int i = 0; dir[i] && k < max - 1; i++) out[k++] = dir[i];
    if (k > 0 && out[k - 1] != '/' && k < max - 1) out[k++] = '/';
    for (int i = 0; nome[i] && k < max - 1; i++) out[k++] = nome[i];
    out[k] = '\0';
}

// Legge la cartella: prima le cartelle, poi i file, ognuno in ordine
// alfabetico
static void dlg_leggi(void) {
    static char nomi[DLG_NOMI][DLG_NOME];
    int n = list_dir(dlg_cartella, &nomi[0][0], DLG_NOME, DLG_NOMI);
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) {
        char p[320];
        int t = 0;
        dlg_unisci(p, sizeof(p), dlg_cartella, nomi[i]);
        if (file_stat(p, &t, 0) != 0) t = 0;
        dlg_tipo[i] = t;
        dlg_ordine[i] = i;
    }
    // Ordinamento per inserzione: le cartelle vengono prima
    for (int i = 1; i < n; i++) {
        int v = dlg_ordine[i], j = i - 1;
        while (j >= 0) {
            int a = dlg_ordine[j];
            int prima = (dlg_tipo[a] != dlg_tipo[v]) ? (dlg_tipo[v] > dlg_tipo[a])
                                                     : (strcmp(nomi[v], nomi[a]) < 0);
            if (!prima) break;
            dlg_ordine[j + 1] = a;
            j--;
        }
        dlg_ordine[j + 1] = v;
    }
    int tipi[DLG_NOMI];
    for (int i = 0; i < n; i++) tipi[i] = dlg_tipo[dlg_ordine[i]];
    for (int i = 0; i < n; i++) {
        const char* s = nomi[dlg_ordine[i]];
        int k = 0;
        while (s[k] && k < DLG_NOME - 1) { dlg_nomi[i][k] = s[k]; dlg_vista[i][k] = s[k]; k++; }
        dlg_nomi[i][k] = '\0';
        if (tipi[i]) dlg_vista[i][k++] = '/';
        dlg_vista[i][k] = '\0';
        dlg_tipo[i] = tipi[i];
        dlg_voci[i] = dlg_vista[i];
    }
    dlg_n = n;
}

// Nella cartella sopra
static void dlg_sali(void) {
    int k = strlen(dlg_cartella);
    while (k > 1 && dlg_cartella[k - 1] == '/') k--;
    while (k > 1 && dlg_cartella[k - 1] != '/') k--;
    if (k > 1) k--;                       // via la barra, tranne quella iniziale
    dlg_cartella[k] = '\0';
    if (!dlg_cartella[0]) { dlg_cartella[0] = '/'; dlg_cartella[1] = '\0'; }
}

static int dlg_trova(const char* nome) {
    for (int i = 0; i < dlg_n; i++) if (strcmp(dlg_nomi[i], nome) == 0) return i;
    return -1;
}

// Il dialogo dei file. salva = 1 per "Salva" (con il campo del nome).
// path entra con la cartella (o il file) da cui partire, esce con la scelta.
static int dlg_file(const char* titolo, char* path, int max, int salva) {
    static char nome[256];
    nome[0] = '\0';
    dlg_cartella[0] = '/'; dlg_cartella[1] = '\0';

    // Da dove si parte: una cartella, oppure un file (cartella + nome)
    if (path && path[0] == '/') {
        int t = 0;
        if (file_stat(path, &t, 0) == 0 && t == 1) {
            strncpy(dlg_cartella, path, sizeof(dlg_cartella) - 1);
        } else {
            int k = strlen(path);
            while (k > 0 && path[k - 1] != '/') k--;
            strncpy(nome, path + k, sizeof(nome) - 1);
            if (k > 1) { strncpy(dlg_cartella, path, k - 1 < 255 ? k - 1 : 255); dlg_cartella[k - 1 < 255 ? k - 1 : 255] = '\0'; }
        }
    }
    dlg_leggi();
    int sel = salva ? dlg_trova(nome) : (dlg_n ? 0 : -1);

    int W = 460, H = salva ? 390 : 360;
    int prima = current_gui_window, modale_prima = dlg_modale;
    int win = dlg_apri(titolo, W, H);
    if (win < 0) return 0;
    dlg_modale = win;
    int lista_h = salva ? 220 : 236;
    int giro = 0, fatto = 0;

    while (!fatto) {
        gui_poll_events();
        if (!gui_is_window_open(win)) break;                 // chiuso con la X
        gui_set_context(win);
        // Il nome scritto dall'utente sta nel campo (il primo elemento):
        // si rilegge prima di ridisegnare
        if (salva && giro > 0) gui_get_text(0, nome);
        gui_clear();

        if (salva) {
            gui_textbox(ANCHOR_TL, 70, 40 + lista_h + 14, W - 8 - 70 - DLG_MARGINE, 26, 0xFFFFFFFF, 200, nome);
            if (giro == 0) gs_focus(win, 0, strlen(nome));   // si scrive subito il nome
            gui_text(ANCHOR_TL, DLG_MARGINE, 40 + lista_h + 18, "Name:", 0xFF000000);
        }
        gui_text_bold(ANCHOR_TL, DLG_MARGINE, 12, "Folder:", 0xFF000000);
        gui_text(ANCHOR_TL, DLG_MARGINE + 72, 12, dlg_cartella, 0xFF000000);
        gui_enabled(!(dlg_cartella[0] == '/' && dlg_cartella[1] == '\0'));
        gui_action_button(ANCHOR_TR, DLG_MARGINE, 6, 70, 25, 0xFFE8E8E8, 0xFF000000, "Up", dlg_su);
        gui_enabled(1);

        int r = gui_listbox(ANCHOR_TL, DLG_MARGINE, 40, W - 8 - 2 * DLG_MARGINE, lista_h, 0,
                            dlg_voci, dlg_n, &sel);
        // Un file scelto nell'elenco diventa il nome da salvare
        if (r && salva && sel >= 0 && !dlg_tipo[sel]) strncpy(nome, dlg_nomi[sel], 255);

        gui_action_button(ANCHOR_BR, DLG_MARGINE, 12, 90, 25, BUTTON_DEFAULT, 0xFF000000,
                          salva ? "Save" : "Open", dlg_si);
        gui_action_button(ANCHOR_BR, DLG_MARGINE + 100, 12, 90, 25, 0xFFE8E8E8, 0xFF000000,
                          "Cancel", dlg_no);

        char c;
        while ((c = get_key())) {
            if (c == '\n') dlg_risposta = 1;
            if (c == 27)   dlg_risposta = 0;
        }
        if (r == 2) dlg_risposta = 1;            // doppio clic o Invio nell'elenco
        giro++;

        // Le risposte. Una cartella scelta (dall'elenco, o scrivendone il
        // nome) non chiude il dialogo: ci si entra.
        if (dlg_risposta == 2) {
            dlg_sali();
            dlg_leggi();
            sel = dlg_n ? 0 : -1;
        } else if (dlg_risposta == 0) {
            break;
        } else if (dlg_risposta == 1) {
            // La voce da usare: quella scelta nell'elenco (per aprire, o col
            // doppio clic), altrimenti quella col nome scritto
            int i = (!salva || r == 2) ? sel : dlg_trova(nome);
            char p[256];
            if (i >= 0 && dlg_tipo[i]) {
                dlg_unisci(p, sizeof(p), dlg_cartella, dlg_nomi[i]);
                strncpy(dlg_cartella, p, 255);
                dlg_leggi();
                sel = dlg_n ? 0 : -1;
                if (salva) { nome[0] = '\0'; gs_focus(win, 0, 0); }
            } else if (salva && nome[0]) {
                dlg_unisci(p, sizeof(p), dlg_cartella, nome);
                int ok = 1;
                if (dlg_trova(nome) >= 0) {           // c'e' gia': si chiede
                    static char dom[320];
                    dom[0] = '\0';
                    strcat(dom, "The file ");
                    strcat(dom, nome);
                    strcat(dom, " already exists. Replace it?");
                    ok = gui_ask("Replace the file?", dom);
                    gui_set_context(win);
                }
                if (ok) { strncpy(path, p, max - 1); path[max - 1] = '\0'; fatto = 1; }
            } else if (!salva && i >= 0) {
                dlg_unisci(p, sizeof(p), dlg_cartella, dlg_nomi[i]);
                strncpy(path, p, max - 1);
                path[max - 1] = '\0';
                fatto = 1;
            }
        }
        dlg_risposta = -1;
        if (!fatto) gui_yield();
    }
    dlg_modale = modale_prima;
    dlg_chiudi(win, prima, modale_prima);
    return fatto;
}

int gui_file_open(const char* title, char* path, int max) {
    return dlg_file(title, path, max, 0);
}

int gui_file_save(const char* title, char* path, int max) {
    return dlg_file(title, path, max, 1);
}

// A question with a line to write: the text above, the field below with
// text already in it (a name to change), OK and Cancel. Enter is OK, Esc
// Cancel. 1 with the answer in text (UTF-8, at most max bytes), 0 if
// cancelled or left empty (text is then unchanged).
int gui_input(const char* title, const char* prompt, char* text, int max) {
    static char riga[256];
    strncpy(riga, text ? text : "", sizeof(riga) - 1);
    riga[sizeof(riga) - 1] = '\0';
    int W = 380, H = 34 + 14 + DLG_RIGA + 8 + 26 + 18 + 25 + 14;
    int prima = current_gui_window, modale_prima = dlg_modale;
    int win = dlg_apri(title, W, H);
    if (win < 0) return 0;
    dlg_modale = win;
    int giro = 0;
    while (dlg_risposta < 0) {
        gui_poll_events();
        if (!gui_is_window_open(win)) { dlg_risposta = 0; break; }   // closed with the X
        gui_set_context(win);
        if (giro > 0) gui_get_text(0, riga);        // what the user wrote so far
        gui_clear();
        gui_textbox(ANCHOR_TL, DLG_MARGINE, 14 + DLG_RIGA + 8, W - 8 - 2 * DLG_MARGINE, 26, 0xFFFFFFFF, 200, riga);
        if (giro == 0) gs_focus(win, 0, strlen(riga));   // the field takes the keys at once
        gui_text(ANCHOR_TL, DLG_MARGINE, 14, prompt ? prompt : "", 0xFF000000);
        gui_action_button(ANCHOR_BR, DLG_MARGINE, 12, 90, 25, BUTTON_DEFAULT, 0xFF000000, "OK", dlg_si);
        gui_action_button(ANCHOR_BR, DLG_MARGINE + 100, 12, 90, 25, 0xFFE8E8E8, 0xFF000000, "Cancel", dlg_no);
        char c;
        while ((c = get_key())) {
            if (c == '\n') dlg_risposta = 1;
            if (c == 27)   dlg_risposta = 0;
        }
        giro++;
        if (dlg_risposta < 0) gui_yield();
    }
    if (dlg_risposta == 1) gui_get_text(0, riga);
    int r = dlg_risposta == 1 && riga[0];
    if (r) { strncpy(text, riga, max - 1); text[max - 1] = '\0'; }
    dlg_modale = modale_prima;
    dlg_chiudi(win, prima, modale_prima);
    return r;
}
