// Ante-Millennium Operating System - antem_stdio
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

// antem_libc/stdio.h
// La Libreria Standard I/O per Ante-Millennium OS

#ifndef _ANTEM_STDIO_H
#define _ANTEM_STDIO_H
#define BUTTON_DEFAULT 0
#include "stddef.h" 

// --- SISTEMA DI ANCORAGGIO GUI (Griglia a 9 punti) ---
#define ANCHOR_TL 0 // In alto a Sinistra (Top-Left)
#define ANCHOR_TR 1 // In alto a Destra (Top-Right)
#define ANCHOR_BL 2 // In basso a Sinistra (Bottom-Left)
#define ANCHOR_BR 3 // In basso a Destra (Bottom-Right)
#define ANCHOR_TC 4 // In alto al Centro (Top-Center)
#define ANCHOR_BC 5 // In basso al Centro (Bottom-Center)
#define ANCHOR_LC 6 // Al centro a Sinistra (Left-Center)
#define ANCHOR_RC 7 // Al centro a Destra (Right-Center)
#define ANCHOR_CC 8 // Al Centro Esatto (Center-Center)
// Anchors that stretch: x, y, w, h become margins from the window's sides,
// and the element grows and shrinks with the window (a stretched direction
// never counts for the window's minimum size)
#define ANCHOR_FILL   9  // both ways: x = left, y = top, w = right, h = bottom margins
#define ANCHOR_FILL_H 10 // across: x = left and w = right margins; y and h as usual (from the top)
#define ANCHOR_FILL_V 11 // down: y = top and h = bottom margins; x and w as usual (from the left)

// --- COSTANTI DI DIMENSIONE ---
#define SIZE_FILL 0 // Dichiara all'oggetto di riempire tutto lo spazio disponibile

// Definiamo i tipi interi a grandezza fissa per il nostro OS a 32-bit
typedef __UINT32_TYPE__ uint32_t; // stesso tipo del <stdint.h> di gcc: cosi' le app possono includere gfx.h

void gui_image(int x, int y, int w, int h, uint32_t* pixel_array);
// As gui_image, not counted for the window's minimum size (a picture as big
// as the window)
void gui_image_free(int x, int y, int w, int h, uint32_t* pixel_array);
void save_file(const char* filename, const char* data, uint32_t size);
void load_file(const char* filename, char* dest_buffer, uint32_t* out_size);
// Legge al massimo len byte del file a partire da offset (syscall 27), per i
// file troppo grandi per load_file. Restituisce quanti byte ha letto; in
// *file_size, se non e' NULL, la grandezza del file. -1 se il file non c'e'.
int load_file_part(const char* filename, void* dest, uint32_t offset, uint32_t len, uint32_t* file_size);

// ==========================================
// SCHERMO, EVENTI E MESSAGGI (syscall 28-32)
// Per le app di sistema, come il desktop: le stesse strutture stanno nel
// kernel, nella sezione "SCHERMO, EVENTI E MESSAGGI".
// ==========================================
typedef struct {
    uint32_t* fb;      // il framebuffer, nella memoria dell'app
    int width, height;
    int pitch;         // byte per riga
    int bpp;           // bit per pixel
} display_info_t;

#define INPUT_MOUSE 1
#define INPUT_KEY   2
typedef struct {
    int type;          // INPUT_MOUSE o INPUT_KEY
    int dx, dy;        // mouse: spostamento, dy verso l'alto
    int buttons;       // mouse: bit 0 sinistro, 1 destro, 2 centrale
    int scancode;      // tastiera: scancode di set 1 (bit 7 = tasto rilasciato)
    uint32_t tick;     // quando e' arrivato (100 battiti al secondo)
    int ch;            // keyboard: the character in the layout in use (Latin-9), 0 for none
} input_event_t;

typedef struct {
    int from;          // il pid del mittente (lo scrive il kernel)
    int type;          // lo sceglie chi manda
    uint32_t data[6];
} msg_t;

#define ATTESA_SEMPRE 0xFFFFFFFFu

// Prende lo schermo: da qui in poi il desktop del kernel non disegna piu' e
// mouse e tastiera arrivano a questa app. Lo schermo torna al kernel quando
// l'app si chiude. 0 se riesce, -1 se e' gia' di un'altra app.
int display_take(display_info_t* info);
// Come display_take, per la console: lo schermo le si puo' prendere (il
// comando desktop), e quando chi l'ha preso esce le torna con DISPLAY_BACK
int display_take_console(display_info_t* info);
// Eventi grezzi per chi ha lo schermo: ne copia al massimo max, aspettando
// al piu' timeout battiti che ne arrivi almeno uno. Restituisce quanti.
int input_wait(input_event_t* events, int max, uint32_t timeout);
// Messaggi fra processi. msg_send: 0 consegnato, -1 destinatario
// inesistente, -2 casella piena. msg_receive: 1 se e' arrivato un messaggio
// entro timeout battiti, 0 se no.
int msg_send(int to_pid, const msg_t* msg);
int msg_receive(msg_t* msg, uint32_t timeout);
int get_pid(void);
// Apps that may be open only once (Settings): call it first in main. If
// another copy is already running, it is asked to come to the front
// (APP_ACTIVATE) and 1 is returned: the caller exits without a window.
int gui_single_instance(void);

// Data e ora dall'orologio della scheda madre (syscall 33). Anno a due cifre.
typedef struct {
    int second, minute, hour;
    int day, month, year;
} rtc_time_t;
void get_time(rtc_time_t* t);

// Elenco di una cartella (syscall 34): un nome ogni stride byte in names,
// al massimo max. Restituisce quanti, -1 se il percorso non e' una cartella.
int list_dir(const char* path, char* names, int stride, int max);
// Avvia un'app dal suo .edxi, come il menu principale (syscall 35).
// Restituisce il pid, -1 se non e' partita.
int launch_app(const char* path);
// Come launch_app, con la riga di comando (argv[0] compreso) per l'app
int launch_app_args(const char* path, const char* cmdline);
// Spegne il computer (syscall 36). Non torna.
void power_off(void);

// ==========================================
// SUPERFICI E FINESTRE (syscall 37-39)
// Un'app disegna la propria finestra da sola, in una superficie che il
// kernel mostra anche al desktop, allo stesso indirizzo. La prima pagina e'
// l'intestazione (surface_header_t), poi i pixel, righe da stride pixel
// (scritto nell'intestazione). A surface is as big as its window (since
// 29-11-2026): the app gives its size when it makes it, and asks for a new
// one when the window changes (surface_resize); its address may change.
// Quando ha finito di disegnare, l'app avvisa il desktop con un messaggio
// WIN_SHOW; il desktop le risponde con i messaggi WIN_MOUSE, WIN_KEY e
// WIN_CLOSE. Le coordinate sono relative all'area interna della finestra.
// ==========================================
// The header and the pixels of the surface at addr; the bytes w x h needs
#define SURF_HD(addr) ((surface_header_t*)(addr))
#define SURF_PX(addr) ((uint32_t*)((addr) + 4096))
#define SURF_BYTES(w, h) (4096u + (uint32_t)(w) * (uint32_t)(h) * 4u)

#define SURF_MAGIC   0x46525553   // "SURF"
typedef struct {
    uint32_t magic;    // SURF_MAGIC quando l'intestazione e' pronta
    int w, h;          // misura dell'area interna, in pixel
    uint32_t version;  // cresce a ogni fotogramma disegnato
    char title[64];
    int min_w, min_h;  // misura minima della finestra, cornice compresa: sotto
                       // questa il desktop non la lascia stringere
    // I menu della barra in alto (gui_menu), gia' in Latin-1: il desktop li
    // mostra quando la finestra e' in primo piano
    int  menu_count;
    char menu_titles[6][24];
    int  menu_item_count[6];
    char menu_items[6][8][32];
    // The robot's tray (gui_robot_tray), if the app has one: its center
    // and its base, in the window's inner coordinates. The desktop draws
    // the tray, the sparks and the robot there.
    int  tray_on, tray_cx, tray_base;
    int  stride;       // the pixels' rows, in pixels (at least w)
    int  kind;         // 0 a window, 1 an alert (a dialog: always opened in the
                       // middle of the screen) (04-12-2026)
} surface_header_t;

// Tipi dei messaggi fra le app e il desktop (msg_t.type)
#define WIN_SHOW   100   // app -> desktop: data[0] = superficie, appena disegnata
#define WIN_MOUSE  101   // desktop -> app: data[0] = superficie, [1] x, [2] y, [3] pulsanti
#define WIN_KEY    102   // desktop -> app: data[0] = surface, [1] scan code, [2] character (Latin-9, 0 none)
#define WIN_CLOSE  103   // desktop -> app: data[0] = superficie, l'utente chiude
#define WIN_GONE   104   // kernel -> desktop: data[0] = superficie chiusa (l'app e' uscita)
#define WIN_RESIZE 105   // desktop -> app: data[0] = superficie, [1] larghezza, [2] altezza
                         // nuove, cornice compresa (ridimensionata o massimizzata)
#define WIN_FOCUS  106   // desktop -> app: data[0] = superficie, [1] 1 in primo piano, 0 no
#define WIN_MENU   107   // desktop -> app: data[0] = superficie, [1] menu * 100 + voce scelta
#define THEME_CHANGED 110 // chiunque -> desktop: il tema e' cambiato (theme_set)
#define WIN_THEME  111   // desktop -> app: data[0] = superficie, ricarica il tema (theme_get)
#define WIN_RAISE  113   // app -> desktop: data[0] = superficie da portare in primo piano
                         // (il dialogo aperto, quando si clicca la finestra sotto)
#define DISPLAY_BACK 112  // kernel -> console: lo schermo e' di nuovo suo, va ridisegnato
#define SCREEN_CHANGED 114 // kernel -> screen owner: the size changed (settings);
                           // take the screen again with display_take for the new size
#define DOCK_CHANGED 115  // anyone -> desktop: the dock's settings changed in
                          // system.conf (dock_icon_size): read them again
#define WALLPAPER_CHANGED 117 // anyone -> desktop: "wallpaper" in system.conf
                              // changed: prepare it again
#define SURF_MOVED 118   // kernel -> desktop: data[0] = a surface that moved
                         // (surface_resize): ask where it is (surface_where)
#define APP_ACTIVATE 116  // app -> another copy of itself (gui_single_instance):
                          // bring your main window to the front
// The dock's icon sizes (dock_icon_size in system.conf, the icons' height
// in pixels): the default and the limits the desktop accepts
#define DOCK_ICON_DEFAULT 40               // the smallest of Settings > Dock's sizes
#define DOCK_ICON_MIN     32
#define DOCK_ICON_MAX     80

// The screen sizes (syscall 63). type: 0 only the boot size (no driver for
// the card), 1 a virtual machine's card, 2 a laptop's panel (its own size
// is the first). current: the one that is on (-1 none). name: the card, as
// its driver (/system/drivers/video) calls it; "" without one.
typedef struct { int count, current, type; int w[16], h[16]; char name[40]; } video_modes_t;
void video_modes(video_modes_t* m);
// Switches to w x h (syscall 64): 0 on success
int  video_set(int w, int h);

// Crea una superficie per w x h pixel: restituisce il suo numero (-1 se
// non si puo') e in *addr il suo indirizzo
int surface_create(int w, int h, uint32_t* addr);
void surface_destroy(int id);
// A new size for one's surface: its address (maybe new); 0 if it could not
// (the old one stays, with its size)
uint32_t surface_resize(int id, int w, int h);
// Where a surface is and how many bytes it has (0 if it is not there):
// for its app and for the desktop
uint32_t surface_where(int id, uint32_t* bytes);
// Il pid del desktop come app, 0 se non c'e' (lo schermo e' del desktop del
// kernel o della console)
int desktop_pid(void);
// 1 se lo schermo e' della console: non c'e' nessun desktop che mostri finestre
int console_has_screen(void);

// Legge un tema JSON (/system/themes/...) e lo applica ai colori di gfx.c.
// La usano il desktop come app e le app che disegnano nella loro superficie.
int theme_load(const char* filepath);

// ==========================================
// TEMPO E BARRA DI AVANZAMENTO (prima stavano in progress.c)
// ==========================================
// Battiti dall'avvio del sistema: 100 al secondo (syscall 25)
uint32_t get_ticks(void);
// Come gui_yield, ma l'app si risveglia comunque dopo 'ticks' battiti,
// anche se nessuno tocca mouse o tastiera (syscall 26)
void gui_yield_timeout(uint32_t ticks);
// Barra di avanzamento arcobaleno (elemento di tipo 8). value su max dice
// quanto e' piena; label, se non e' vuota, compare al centro della barra.
void gui_progress(int x, int y, int w, int h, uint32_t value, uint32_t max, const char* label);

// *** AGGIORNATE CON L'ANCORAGGIO ***
void gui_textbox(int anchor, int x, int y, int w, int h, uint32_t bg, int max_chars, const char* initial_text);


// --- AREA DI TESTO MULTILINEA ---
// A text area holds any length (03-12-2026): its buffer grows. Before,
// 8192 characters at most; the old name stays for old sources.
#define TEXTAREA_MAX      8192
#define TEXTAREA_EDIT     0      // modificabile
#define TEXTAREA_READONLY 1      // sola lettura: si sfoglia ma non si scrive
#define TEXTAREA_CODE     2      // for code: line numbers, Tab = 4 spaces, Enter keeps the indent
#define TEXTAREA_HSCROLL  4      // added to the others: long lines are not wrapped,
                                 // a horizontal scrollbar moves them (05-12-2026)
void gui_textarea(int anchor, int x, int y, int w, int h, uint32_t bg, int idx, int readonly);
void gui_textarea_set(int idx, const char* text);
void gui_textarea_append(int idx, const char* text);
void gui_textarea_get(int idx, char* dest, int max);
int gui_textarea_length(int idx);                  // characters held (Latin-9 bytes)


// --- IL ROBOTTINO (accesso all'intelligenza artificiale) ---
#define ROBOT_ASSENTE 0   // non e' sul vassoio di questa finestra
#define ROBOT_PRONTO  1   // presente e libero
#define ROBOT_PENSA   2   // sta elaborando una risposta
#define ROBOT_ERRORE  3
int robot_status(void);
int robot_ask(const char* prompt, int answer_area);

// --- DISPLAY DI VETRO ---
// Etichetta di sola lettura su una lastra di vetro colorato. Testo allineato a
// destra; se il display e' alto almeno 48 pixel le cifre sono ingrandite.
void gui_display(int anchor, int x, int y, int w, int h, uint32_t tint, uint32_t text_color, const char* text);

void gui_text(int anchor, int x, int y, const char* text, uint32_t color);
void gui_text_bold(int anchor, int x, int y, const char* text, uint32_t color);

void gui_get_text(int element_idx, char* dest_buffer);   // UTF-8, at most 255 bytes + the end
char get_key();

void get_window_size(int* w, int* h);
void get_mouse_ext(int* x, int* y, int* clicked, int* win_id); // API Multi-Window
void get_mouse(int* x, int* y, int* clicked); // Mantiene vecchie app compatibili
void gui_clear();


void gui_button(int anchor, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char* text);


// Il motore degli eventi globale
void gui_poll_events();

// OGGETTO BOTTONE: Supporta Ancora e Callback!
void gui_action_button(int anchor, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char* text, void (*callback)());

// OGGETTO PANNELLO/WIDGET: Contenitore statico o Sfondo
void gui_panel(int anchor, int x, int y, int w, int h, uint32_t bg);

// ELEMENTI DISATTIVATI: dopo gui_enabled(0) gli elementi si disegnano
// sbiaditi e non rispondono ai clic, fino a gui_enabled(1). Ogni gui_clear
// riparte con tutto attivo.
void gui_enabled(int on);

// CASELLA DI SPUNTA (elemento 9): la casella con la scritta accanto, che
// si clicca anche sulla scritta. *checked (0 o 1) e' lo stato, che tiene
// l'app: al clic la libreria lo inverte e restituisce 1.
int gui_checkbox(int anchor, int x, int y, const char* label, int* checked);

// PULSANTE DI SCELTA (radio, elemento 10): uno di un gruppo. Il gruppo e'
// una variabile dell'app, *group, che vale la scelta fatta; ogni pulsante
// ha il suo value. Al clic *group diventa value e la funzione restituisce 1.
int gui_radio(int anchor, int x, int y, const char* label, int* group, int value);

// MENU A TENDINA (elemento 11): un pulsante largo w che mostra la voce
// scelta, *selected (da 0 a count - 1). Al clic si apre la tendina con
// tutte le voci (255 caratteri in tutto); scegliendone una *selected cambia
// e la funzione restituisce 1. Aperta, la tendina si prende il clic che la
// chiude: pulsanti e caselle sotto non lo sentono.
int gui_dropdown(int anchor, int x, int y, int w, const char** items, int count, int* selected);

// ELENCO CON SELEZIONE (elemento 12): le voci una per riga, a strisce, con
// la barra di scorrimento se non stanno tutte. idx (da 0 a 3) distingue gli
// elenchi della finestra. *selected e' la voce scelta (-1 nessuna), che tiene
// l'app. Restituisce 1 quando la scelta cambia (clic o frecce), 2 al doppio
// clic o a Invio (per "apri"). Con il fuoco: frecce, pagine, inizio e fine.
int gui_listbox(int anchor, int x, int y, int w, int h, int idx, const char** items, int count, int* selected);

// DIALOGHI (gui_dialog.c). Sono bloccanti: si aprono in una finestra a
// parte, e la funzione torna quando l'utente ha risposto. Intanto le altre
// finestre dell'app restano ferme e non sentono mouse e tasti. Invio
// sceglie il pulsante principale, Esc annulla.
// Un messaggio con OK. Restituisce 1 (0 se chiuso con la X o con Esc).
int gui_message(const char* title, const char* text);
// Una domanda Si'/No: 1 si', 0 no (o finestra chiusa, o Esc).
int gui_ask(const char* title, const char* text);
// A line to write: prompt above a field holding text at first; OK or
// Enter gives 1 and the answer in text (UTF-8), Cancel or Esc 0
int gui_input(const char* title, const char* prompt, char* text, int max);
// Scelta di un file da aprire: path (max caratteri) entra con la cartella o
// il file da cui partire ("" = la radice) ed esce con il percorso scelto.
// Restituisce 1 se si e' scelto un file, 0 se si e' annullato.
int gui_file_open(const char* title, char* path, int max);
// Come gui_file_open, con il campo del nome; se il file c'e' gia' chiede se
// sostituirlo. Il file non lo scrive: lo fa l'app con il percorso avuto.
int gui_file_save(const char* title, char* path, int max);

// IMAGE VIEW (element 13): shows the image in the file path (SVG, BMP: see
// image.h) fitted into its box, keeping its proportions; with no image (an
// empty path, or a file that cannot be read) it is invisible. idx (0 to 3)
// tells the views of a window apart: each keeps its drawing and draws it
// again only when the file or the size changes. With ANCHOR_FILL (or
// _FILL_H, _FILL_V) it follows the window's size. Returns 1 if the image
// is shown.
int gui_imageview(int idx, int anchor, int x, int y, int w, int h, const char* path);
// Icon button (element 14): an image (SVG or BMP) with its label under it,
// highlighted while the mouse is over it; 1 when clicked. The image is
// fitted in a square at the top of the w x h box; idx is its image view
// slot (0-7, shared with gui_imageview). Settings' grid is made of these.
int gui_icon(int idx, int anchor, int x, int y, int w, int h, const char* path, const char* label);
// The robot's tray (element 15): a 30 x 30 spot where the user can put the
// robot, the permission to use the artificial intelligence (robot_ask,
// robot_status). Only apps that use it place one, like a button; the
// desktop draws the tray, its sparks and the robot there. One per window.
#define ROBOT_TRAY_SIZE 30
void gui_robot_tray(int anchor, int x, int y);
// Is the key with this scan code held down now? (in the window in front)
int gui_key_held(int scancode);
// The next key pressed in the current window while no element has the
// focus, as a scan code (0: none) with GUI_KEY_CTRL and GUI_KEY_SHIFT
// added if they were held; for apps that draw their own lists
#define GUI_KEY_CTRL  0x100
#define GUI_KEY_SHIFT 0x200
int gui_key_pressed(void);
// Takes the focus away from every element (the keys go to gui_key_pressed)
void gui_unfocus(void);

// impaginazione per documenti grandi:
void gui_long_text(int x, int y, const char* text, uint32_t color);

// --- GESTIONE MULTI-WINDOW ---
// Crea una nuova finestra pop-up e restituisce il suo ID (Handle)
int gui_spawn_window(const char* title, int w, int h);

// Imposta la dimensione iniziale e di base personalizzata della finestra corrente
void gui_set_window_size(int w, int h);

// Imposta la dimensione minima sotto cui l'utente non puo' ridimensionare la finestra
void gui_set_window_min_size(int w, int h);

int gui_is_window_open(int win_id);
void gui_close_window(int win_id);      // closes a child window (03-12-2026)
void gui_raise_window(int win_id);      // brings a window to the front

// Cambia la "tela" su cui le funzioni gui_* andranno a dipingere (0 = Finestra Madre)
void gui_set_context(int win_id);

// Wrapper per la Syscall 1 (Stampa stringa pura)
void print(const char* str);

// printf as in standard C (03-12-2026): every format, no newline of its
// own (print adds one, as puts). Without a shell the text goes to the
// kernel's log, a line at each "\n".
int printf(const char* format, ...);

// Funzione di utilità per convertire numeri in stringhe
void itoa(int num, char* str, int base);

// Wrapper per la Syscall 6 (Pausa/Yield)
void yield();

// Sostituisce yield() per le App con Interfaccia Grafica
void gui_yield();



// --- STANDARD C FILE I/O ---

// Costanti per il posizionamento del cursore (fseek)
#define SEEK_SET 0 // Partendo dall'inizio del file
#define SEEK_CUR 1 // Partendo dalla posizione attuale
#define SEEK_END 2 // Partendo dalla fine del file

// La struttura che rappresenta un file aperto in RAM
typedef struct {
    char* buffer;       // Puntatore ai dati in RAM
    unsigned int size;  // Dimensione totale del file in byte
    unsigned int cursor;// Posizione attuale di lettura/scrittura
    int mode;           // 1 = Lettura ('r'), 2 = Scrittura ('w')
    char filename[64];  // Nome del file (ci servirà al momento della chiusura)
} FILE;

// Prototipi standard
FILE* fopen(const char* filename, const char* mode);
void fclose(FILE* stream);
unsigned int fread(void* ptr, unsigned int size, unsigned int count, FILE* stream);
unsigned int fwrite(const void* ptr, unsigned int size, unsigned int count, FILE* stream);
int fseek(FILE* stream, int offset, int whence);
int ftell(FILE* stream); 

// Comandi del Terminale
void clear();
void read_string(char* buf, int max_len);

// --- AUDIO API ---
void audio_play(const char* path);
void audio_stop();


// --- Formatted output and the standard streams (stdio.c, FORMATTED OUTPUT) ---
int sprintf(char *str, const char *format, ...);
int snprintf(char *str, size_t size, const char *format, ...);
int fprintf(FILE *stream, const char *format, ...);
int fflush(FILE *stream);
int fputs(const char *str, FILE *stream);
int fputc(int chara, FILE *stream);


// Flussi standard console per TCC
extern FILE *stdout;
extern FILE *stderr;
extern FILE *stdin;

// Altri Mock variadici e I/O
int vfprintf(FILE *stream, const char *format, __builtin_va_list arg);
int vsnprintf(char *str, size_t size, const char *format, __builtin_va_list arg);
int vsprintf(char *str, const char *format, __builtin_va_list arg);
int vprintf(const char *format, __builtin_va_list arg);
int puts(const char *str);
int putchar(int c);
int sscanf(const char *str, const char *format, ...);
int remove(const char *pathname);

// --- MENU DELLA BARRA SUPERIORE ---
#define MENU_MAX_ITEMS 8
typedef struct { const char* label; void (*cb)(void); } menu_item_t;
void gui_menu(const char* title, menu_item_t* items, int count);

#endif