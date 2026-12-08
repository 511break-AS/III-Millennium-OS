// Third-Millennium Operating System - antem_stdio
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


// antem_libc/stdio.c
// Implementazione della Standard C Library per III-M OS

#include "stdio.h"
#include "signal.h"
#include "stdlib.h"
#include "gui_surface.h"
#include "unistd.h"
#include "string.h"

// Il contesto grafico attivo (0 = Finestra Madre assegnata dal Kernel)
int current_gui_window = 0;

// Definizioni per leggere gli argomenti variabili (...)
typedef __builtin_va_list va_list;
#define va_start(v,l) __builtin_va_start(v,l)
#define va_end(v)     __builtin_va_end(v)
#define va_arg(v,l)   __builtin_va_arg(v,l)


// =====================================================================
// C RUNTIME BOOTSTRAPPER (crt0)
// Questo codice viene piazzato dal linker ESATTAMENTE a 0x40000010.
// È il vero punto di atterraggio del Kernel, e chiama in automatico il main!
// =====================================================================

// Dichiariamo che da qualche parte nel programma c'è una funzione main
extern void main();
extern void exit(int status);
static void antem_start(void);
void antem_stdio_init(void);

__attribute__((section(".entry"), naked)) void _start() {
    // Lo stack lo prepara il kernel (its top depends on the space's size).
    // Prima qui lo si spostava a 0x403FFFF0, la fine dei vecchi 4 MB: con lo
    // spazio da 64 MB quel punto cade nell'heap, e il primo buffer grande
    // (i 3 MB del desktop) sovrascriveva lo stack.
    asm volatile("call antem_start \n");
}

// La riga di comando l'ha messa il kernel (spawn) in una pagina sotto lo
// stack. Si divide in parole, come fa la shell: gli spazi separano, le
// virgolette tengono insieme. Un'app lanciata dal menu non ce l'ha: la
// pagina e' vuota e argc vale 0. Where it is depends on how big the app's
// space is (decided at boot): the kernel says (syscall 84, memory_map).
#define ARGV_MAX  32
static char  antem_args[1024];
static char* antem_argv[ARGV_MAX + 1];

__attribute__((used)) static void antem_start(void) {
    unsigned int map[4];
    memory_map(map);
    const char* src = (const char*)map[1];
    int argc = 0, k = 0, i = 0;
    while (src[i] && k < (int)sizeof(antem_args) - 1 && argc < ARGV_MAX) {
        while (src[i] == ' ') i++;
        if (!src[i]) break;
        antem_argv[argc++] = &antem_args[k];
        if (src[i] == '"') {                       // "parole con spazi"
            i++;
            while (src[i] && src[i] != '"' && k < (int)sizeof(antem_args) - 1) antem_args[k++] = src[i++];
            if (src[i] == '"') i++;
        } else {
            while (src[i] && src[i] != ' ' && k < (int)sizeof(antem_args) - 1) antem_args[k++] = src[i++];
        }
        antem_args[k++] = '\0';
    }
    antem_argv[argc] = 0;

    // main puo' essere void main() (le app di sempre) o int main(int argc,
    // char** argv) (i comandi): il valore restituito diventa il codice
    // d'uscita, quello che la shell guarda per "&&". Un void main che
    // ritorna lascia un valore a caso: i comandi devono restituire int.
    antem_stdio_init();
    int (*m)(int, char**) = (int (*)(int, char**))main;
    exit(m(argc, antem_argv));
}



// --- BUFFER GLOBALE ---
// Spostandolo qui, il Linker gli assegnerà un indirizzo assoluto perfetto in .bss
char printf_buffer[256];


// --- SYSCALL WRAPPERS ---

// ==========================================
// LA GRAFICA DELLE APP
// La finestra la disegna l'app stessa nella sua superficie (gui_surface.c),
// e il desktop la mostra. Ogni funzione gui_* qui sotto passa da gs_on(),
// che alla prima chiamata prepara la superficie (e chiude l'app, dicendo
// perche', se non c'e' un desktop).
// ==========================================
// gui_enabled(0): gli elementi dichiarati da qui in poi sono disattivati,
// grigi e sordi ai clic, fino a gui_enabled(1) o al prossimo gui_clear
static int antem_ui_enabled = 1;
void gui_enabled(int on) { antem_ui_enabled = on ? 1 : 0; }

static void gui_send(gui_el_t* el) {
    if (!antem_ui_enabled) el->type |= GUI_OFF;
    if (gs_on()) gs_add(current_gui_window, el);
}
void print(const char* str) {
    // Lanciata da una shell: una riga sull'uscita standard, come puts
    if (stdio_is_stream()) {
        int n = 0;
        while (str[n]) n++;
        write(1, str, n);
        write(1, "\n", 1);
        return;
    }
    asm volatile ("int $0x80" : : "a"(1), "b"((unsigned int)str));
}


// ==========================================
// ANTEM UI FRAMEWORK (Eventi e Oggetti Smart)
// ==========================================
int antem_ui_mx = -1, antem_ui_my = -1, antem_ui_mclick = 0, antem_ui_mwin = -1, antem_ui_prev_click = 0;
int antem_ui_needs_redraw = 0; // Segnala se la UI ha cambiato stato
int antem_menu_idx = 0;       // slot del prossimo gui_menu() del fotogramma
int antem_menu_action = -1;   // voce di menu scelta, letta una volta per giro

// Il menu a tendina aperto (al piu' uno): finestra e posizione del suo
// pulsante, che lo riconoscono da un fotogramma all'altro. L'app non tiene
// questo stato: dichiara la tendina a ogni giro come un pulsante.
static int dd_open = 0, dd_win = 0, dd_x = 0, dd_y = 0;
static int dd_seen = 0;       // dichiarata nell'ultimo giro?
// Era aperta all'inizio del giro: allora il clic e' suo (chiude la tendina,
// o sceglie una voce) e pulsanti e caselle sotto non devono sentirlo
static int antem_ui_modal = 0;

void yield() {
    if (gs_on()) gs_yield(ATTESA_SEMPRE);
}

// Sostituto intelligente di yield()
void gui_yield() {
    if (antem_ui_needs_redraw) {
        antem_ui_needs_redraw = 0;
        // Non andiamo in sleep (Syscall 6). Lasciamo che il ciclo ricominci all'istante!
    } else {
        yield(); // Riposo standard
    }
}



void gui_poll_events() {
    antem_ui_prev_click = antem_ui_mclick; // Salviamo lo storico
    get_mouse_ext(&antem_ui_mx, &antem_ui_my, &antem_ui_mclick, &antem_ui_mwin);

    // Una tendina che l'app non ha piu' dichiarato (ha cambiato schermata)
    // si chiude: altrimenti terrebbe per se' tutti i clic
    if (dd_open && !dd_seen) dd_open = 0;
    dd_seen = 0;
    antem_ui_modal = dd_open;

    // Voce di menu scelta dall'utente, se ce n'e' una in attesa
    if (gs_on()) antem_menu_action = gs_menu_action(current_gui_window);
}

// Controlla se una finestra è ancora aperta
int gui_is_window_open(int win_id) {
    return gs_on() ? gs_is_open(win_id) : 0;
}


// Pulisce lo schermo del terminale (Syscall 2)
void clear() {
    // In un terminale si pulisce con la sequenza ANSI, come su Linux
    if (stdio_is_stream()) { write(1, "\x1b[2J\x1b[H", 7); return; }
    asm volatile ("int $0x80" : : "a"(2));
}

// Chiede al Kernel di leggere l'input da tastiera (Syscall 3)
void read_string(char* buf, int max_len) {
    // Dall'ingresso standard: una riga, senza l'a capo
    if (stdio_is_stream()) {
        int k = 0;
        char c;
        while (k < max_len - 1 && read(0, &c, 1) == 1 && c != '\n') buf[k++] = c;
        buf[k] = '\0';
        return;
    }
    asm volatile ("int $0x80" : : "a"(3), "b"((unsigned int)buf), "c"(max_len));
}

// --- CONVERSIONE NUMERI (itoa) ---
void itoa(int num, char* str, int base) {
    int i = 0;
    int is_negative = 0;

    if (num == 0) {
        str[i++] = '0';
        str[i] = '\0';
        return;
    }

    if (num < 0 && base == 10) {
        is_negative = 1;
        num = -num;
    }

    while (num != 0) {
        int rem = num % base;
        str[i++] = (rem > 9) ? (rem - 10) + 'A' : rem + '0';
        num = num / base;
    }

    if (is_negative) str[i++] = '-';
    str[i] = '\0';

    // Ribaltiamo la stringa
    int start = 0;
    int end = i - 1;
    while (start < end) {
        char temp = str[start];
        str[start] = str[end];
        str[end] = temp;
        start++;
        end--;
    }
}

// printf and its family are near the end of the file (FORMATTED OUTPUT)


// ==========================================
// IMPLEMENTAZIONE DELLE NUOVE API GRAFICHE
// ==========================================

// The next key pressed in the current window while none of its elements
// has the focus, as a scan code (0: none) with GUI_KEY_CTRL and
// GUI_KEY_SHIFT. Arrows are 0x48 0x50 0x4B 0x4D (the E0 prefix is left
// out), Delete 0x53, Enter 0x1C, F2 0x3C.
// No element has the focus any more: the keys go to gui_key_pressed (the
// file manager, after a click on its list of places)
void gui_unfocus(void) {
    if (gs_on()) gs_focus(-1, -1, 0);
}

int gui_key_pressed(void) {
    return gs_on() ? gs_key_pressed(current_gui_window) : 0;
}

void gui_set_context(int win_id) {
    current_gui_window = win_id;
}

int gui_spawn_window(const char* title, int w, int h) {
    return gs_on() ? gs_spawn(title, w, h) : -1;
}

void gui_set_window_size(int w, int h) {
    // La misura della finestra del contesto grafico attivo
    if (gs_on()) gs_set_size(current_gui_window, w, h);
}

void gui_set_window_min_size(int w, int h) {
    // Misura sotto la quale l'utente non puo' ridimensionare la finestra
    if (gs_on()) gs_set_min(current_gui_window, w, h);
}

void save_file(const char* filename, const char* data, uint32_t size) {
    asm volatile ("int $0x80" : : "a"(4), "b"((unsigned int)filename), "c"((unsigned int)data), "d"(size));
}



// ==========================================
// NUOVA API: CARICA FILE DAL DISCO ALLA RAM
// ==========================================
void load_file(const char* filename, char* dest_buffer, uint32_t* out_size) {
    asm volatile ("int $0x80" : : "a"(10), "b"((unsigned int)filename), "c"((unsigned int)dest_buffer), "d"((unsigned int)out_size));
}

// Stessa forma di file_part_t nel kernel (syscall 27)
typedef struct {
    const char* path;
    void* buf;
    uint32_t offset;
    uint32_t len;
    uint32_t got;
    uint32_t size;
    int ok;
} file_part_t;

int load_file_part(const char* filename, void* dest, uint32_t offset, uint32_t len, uint32_t* file_size) {
    file_part_t req;
    req.path = filename; req.buf = dest; req.offset = offset; req.len = len;
    req.got = 0; req.size = 0; req.ok = 0;
    asm volatile ("int $0x80" : : "a"(27), "b"((unsigned int)&req) : "memory");
    if (file_size) *file_size = req.size;
    return req.ok ? (int)req.got : -1;
}

// ==========================================
// SCHERMO, EVENTI E MESSAGGI (syscall 28-32)
// ==========================================
// edx: 0 un desktop, 1 la console (vedi la syscall 28)
int display_take(display_info_t* info) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(28), "b"((unsigned int)info), "c"((unsigned int)&res),
                  "d"(0) : "memory");
    return res;
}

int display_take_console(display_info_t* info) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(28), "b"((unsigned int)info), "c"((unsigned int)&res),
                  "d"(1) : "memory");
    return res;
}

// Stessa forma di input_req_t nel kernel (syscall 29)
typedef struct {
    input_event_t* buf;
    int max;
    uint32_t timeout;
    int count;
} input_req_t;

int input_wait(input_event_t* events, int max, uint32_t timeout) {
    input_req_t req;
    req.buf = events; req.max = max; req.timeout = timeout; req.count = 0;
    asm volatile ("int $0x80" : : "a"(29), "b"((unsigned int)&req) : "memory");
    return req.count;
}

int msg_send(int to_pid, const msg_t* msg) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(30), "b"(to_pid), "c"((unsigned int)msg), "d"((unsigned int)&res) : "memory");
    return res;
}

int msg_receive(msg_t* msg, uint32_t timeout) {
    int got = 0;
    asm volatile ("int $0x80" : : "a"(31), "b"((unsigned int)msg), "c"(timeout), "d"((unsigned int)&got) : "memory");
    return got;
}

int get_pid(void) {
    int pid = 0;
    asm volatile ("int $0x80" : : "a"(32), "b"((unsigned int)&pid) : "memory");
    return pid;
}

void get_time(rtc_time_t* t) {
    asm volatile ("int $0x80" : : "a"(33), "b"((unsigned int)t) : "memory");
}

// Stessa forma di dir_req_t nel kernel (syscall 34)
typedef struct {
    const char* path;
    char* names;
    int stride;
    int max;
    int count;
} dir_req_t;

int list_dir(const char* path, char* names, int stride, int max) {
    dir_req_t req;
    req.path = path; req.names = names; req.stride = stride; req.max = max; req.count = -1;
    asm volatile ("int $0x80" : : "a"(34), "b"((unsigned int)&req) : "memory");
    return req.count;
}

void video_modes(video_modes_t* m) {
    m->count = 0; m->current = -1; m->type = 0;
    asm volatile ("int $0x80" : : "a"(63), "b"((unsigned int)m) : "memory");
}

int video_set(int w, int h) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(64), "b"(w), "c"(h), "d"((unsigned int)&res) : "memory");
    return res;
}

int launch_app(const char* path) {
    return launch_app_args(path, 0);
}

int launch_app_args(const char* path, const char* cmdline) {
    int pid = -1;
    asm volatile ("int $0x80" : : "a"(35), "b"((unsigned int)path), "c"((unsigned int)&pid),
                  "d"((unsigned int)cmdline) : "memory");
    return pid;
}

void power_off(void) {
    asm volatile ("int $0x80" : : "a"(36) : "memory");
}

int surface_create(int w, int h, uint32_t* addr) {
    int id = -1;
    uint32_t a = 0;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    asm volatile ("int $0x80" : : "a"(37), "b"((unsigned int)&id), "c"(SURF_BYTES(w, h)), "d"((unsigned int)&a) : "memory");
    if (addr) *addr = a;
    return id;
}

uint32_t surface_resize(int id, int w, int h) {
    uint32_t a = 0;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    asm volatile ("int $0x80" : : "a"(82), "b"(id), "c"(SURF_BYTES(w, h)), "d"((unsigned int)&a) : "memory");
    return a;
}

uint32_t surface_where(int id, uint32_t* bytes) {
    uint32_t a = 0, n = 0;
    asm volatile ("int $0x80" : : "a"(83), "b"(id), "c"((unsigned int)&a), "d"((unsigned int)&n) : "memory");
    if (bytes) *bytes = n;
    return a;
}

void surface_destroy(int id) {
    asm volatile ("int $0x80" : : "a"(38), "b"(id) : "memory");
}

uint32_t get_ticks(void) {
    uint32_t t = 0;
    asm volatile ("int $0x80" : : "a"(25), "b"((unsigned int)&t) : "memory");
    return t;
}

void gui_yield_timeout(uint32_t ticks) {
    if (gs_on()) gs_yield(ticks);
}

// Le coordinate partono dall'angolo in alto a sinistra della finestra
void gui_progress(int x, int y, int w, int h, uint32_t value, uint32_t max, const char* label) {
    gui_el_t el;
    el.type = 8;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = value;
    el.c2 = max;
    int i = 0;
    if (label) for (; label[i] && i < 255; i++) el.text[i] = label[i];
    el.text[i] = '\0';
    gui_send(&el);
}

// Il kernel dice -1 quando lo schermo e' della console: per chi chiede il
// desktop vuol dire che non c'e' (0); console_has_screen lo distingue
static int desktop_pid_kernel(void) {
    int pid = 0;
    asm volatile ("int $0x80" : : "a"(39), "b"((unsigned int)&pid) : "memory");
    return pid;
}

int desktop_pid(void) {
    int pid = desktop_pid_kernel();
    return pid > 0 ? pid : 0;
}

int console_has_screen(void) {
    return desktop_pid_kernel() < 0;
}

char get_key() {
    return gs_on() ? gs_key() : 0;
}

// Struttura aggiornata a 16 Byte
typedef struct { int x, y, clicked, win_id; } mouse_state_ext_t;

void get_mouse(int* x, int* y, int* clicked) {
    mouse_state_ext_t m = {-1, -1, 0, -1};
    if (gs_on()) gs_mouse(&m.x, &m.y, &m.clicked, &m.win_id);
    *x = m.x; *y = m.y; *clicked = m.clicked;
}

void get_mouse_ext(int* x, int* y, int* clicked, int* win_id) {
    mouse_state_ext_t m = {-1, -1, 0, -1};
    if (gs_on()) gs_mouse(&m.x, &m.y, &m.clicked, &m.win_id);
    *x = m.x; *y = m.y; *clicked = m.clicked; *win_id = m.win_id;
}

void get_window_size(int* w, int* h) {
    *w = *h = 0;
    if (gs_on()) gs_get_size(current_gui_window, w, h);
}

// Legge il testo attualmente contenuto in un elemento GUI (es. Textbox)
void gui_get_text(int element_idx, char* dest_buffer) {
    dest_buffer[0] = '\0';
    if (gs_on()) gs_get_text(current_gui_window, element_idx, dest_buffer);
}

// gui_el_t sta in gui_surface.h, condiviso con gui_surface.c



void gui_clear() {
    antem_menu_idx = 0;
    antem_ui_enabled = 1;          // ogni giro riparte con tutto attivo
    gui_el_t el = {0};
    gui_send(&el);
}

// ========================================================
// MOTORE MATEMATICO UNIVERSALE PER GLI ANCORAGGI A 9 PUNTI
// ========================================================
void apply_anchor_math(int anchor, int win_w, int win_h, int w, int h, int* x, int* y, int* flag_w, int* flag_h) {
    int area_w = win_w - 8;
    int area_h = win_h - 34;

    if (anchor == ANCHOR_TR) { 
        *x = area_w - w - *x; *flag_w = 0x0100; 
    } 
    else if (anchor == ANCHOR_BL) { 
        *y = area_h - h - *y; *flag_h = 0x0200; 
    } 
    else if (anchor == ANCHOR_BR) { 
        *x = area_w - w - *x; *y = area_h - h - *y; 
        *flag_w = 0x0100; *flag_h = 0x0200; 
    } 
    else if (anchor == ANCHOR_TC) {
        *x = (area_w / 2) - (w / 2) + *x; 
        *flag_w = 0x0100;
    } 
    else if (anchor == ANCHOR_BC) {
        *x = (area_w / 2) - (w / 2) + *x; *y = area_h - h - *y; 
        *flag_w = 0x0100; *flag_h = 0x0200;
    } 
    else if (anchor == ANCHOR_LC) {
        *y = (area_h / 2) - (h / 2) + *y; 
        *flag_h = 0x0200;
    } 
    else if (anchor == ANCHOR_RC) {
        *x = area_w - w - *x; *y = (area_h / 2) - (h / 2) + *y; 
        *flag_w = 0x0100; *flag_h = 0x0200;
    } 
    else if (anchor == ANCHOR_CC) {
        *x = (area_w / 2) - (w / 2) + *x; *y = (area_h / 2) - (h / 2) + *y; 
        *flag_w = 0x0100; *flag_h = 0x0200;
    }
}

// Like apply_anchor_math, plus the anchors that stretch (ANCHOR_FILL,
// ANCHOR_FILL_H, ANCHOR_FILL_V): there x, y, w, h are margins from the
// window's sides, and the element follows the window when it grows or
// shrinks. A stretched direction never counts for the window's minimum
// size (flag 0x100 / 0x200): otherwise the element, grown with the window,
// would hold it open and the window could never shrink again.
void anchor_box(int anchor, int win_w, int win_h, int* x, int* y, int* w, int* h, int* flag_w, int* flag_h) {
    int area_w = win_w - 8, area_h = win_h - 34;
    if (anchor == ANCHOR_FILL || anchor == ANCHOR_FILL_H) {
        *w = area_w - *x - *w;                   // w was the right margin
        if (*w < 0) *w = 0;
        *flag_w = 0x0100;
    }
    if (anchor == ANCHOR_FILL || anchor == ANCHOR_FILL_V) {
        *h = area_h - *y - *h;                   // h was the bottom margin
        if (*h < 0) *h = 0;
        *flag_h = 0x0200;
    }
    if (anchor == ANCHOR_FILL || anchor == ANCHOR_FILL_H || anchor == ANCHOR_FILL_V) return;
    apply_anchor_math(anchor, win_w, win_h, *w, *h, x, y, flag_w, flag_h);
}




// ========================================================================
// MISURAZIONE DEL FONT PROPORZIONALE IN USER SPACE
// ========================================================================
// Tabella delle larghezze grezze dei caratteri ASCII (0-127) estratta dal Kernel
static const unsigned char stdio_font_w[128] = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0-15
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 16-31
    4, 2, 4, 6, 5, 6, 6, 2, 3, 3, 5, 5, 2, 4, 2, 4, // 32-47  (spazio, !, ", #, ...)
    5, 4, 5, 5, 5, 5, 5, 5, 5, 5, 2, 2, 4, 5, 4, 5, // 48-63  (0-9, :, ;, ...)
    7, 6, 6, 6, 6, 5, 5, 6, 6, 3, 5, 6, 5, 7, 6, 6, // 64-79  (@, A-O)
    6, 6, 6, 6, 5, 6, 6, 7, 6, 6, 6, 3, 4, 3, 5, 5, // 80-95  (P-Z, ...)
    3, 5, 5, 5, 5, 5, 4, 5, 5, 2, 3, 5, 2, 7, 5, 5, // 96-111 (`, a-o)
    5, 5, 4, 5, 4, 5, 5, 7, 5, 5, 5, 4, 2, 4, 6, 0  // 112-127 (p-z, ...)
};

static int stdio_get_str_w(const char* str) {
    int w = 0;
    while (*str) {
        unsigned char uc = (unsigned char)*str;
        if (uc < 128) {
            if (uc == ' ') w += 5; // Spazio normale
            else w += stdio_font_w[uc] + 1; // +1px di respiro naturale
        } else w += 8;
        str++;
    }
    return w;
}

static int stdio_get_str_w_bold(const char* str) {
    int w = 0;
    while (*str) {
        unsigned char uc = (unsigned char)*str;
        if (uc < 128) {
            if (uc == ' ') w += 6; // Spazio grassetto allargato
            else w += stdio_font_w[uc] + 2; // +1 respiro, +1 spessore grassetto
        } else w += 9;
        str++;
    }
    return w;
}

// ORA LE FUNZIONI DELLA GUI USANO IL CALCOLO REALE MILLIMETRICO
void gui_text(int anchor, int x, int y, const char* text, uint32_t color) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    
    // Calcoliamo la larghezza in pixel REALI anziché approssimare a 7px
    int actual_w = stdio_get_str_w(text); 
    
    apply_anchor_math(anchor, win_w, win_h, actual_w, 16, &x, &y, &flag_w, &flag_h);
    
    // Azzerato: i campi non usati venivano spediti al kernel con spazzatura
    // di stack, e il ridimensionamento automatico li leggeva come dimensioni.
    gui_el_t el = {0};
    el.type = 3 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = actual_w; el.h = 16; el.c1 = color;
    int i=0; while(text[i] && i<255) { el.text[i] = text[i]; i++; } el.text[i] = '\0';

    

    gui_send(&el);
}

void gui_text_bold(int anchor, int x, int y, const char* text, uint32_t color) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    
    // Calcoliamo la larghezza in pixel REALI per il font Grassetto
    int actual_w = stdio_get_str_w_bold(text); 
    
    apply_anchor_math(anchor, win_w, win_h, actual_w, 16, &x, &y, &flag_w, &flag_h);
    
    // Azzerato: i campi non usati venivano spediti al kernel con spazzatura
    // di stack, e il ridimensionamento automatico li leggeva come dimensioni.
    gui_el_t el = {0};
    el.type = 3 | 0x0400 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = actual_w; el.h = 16; el.c1 = color;
    int i=0; while(text[i] && i<255) { el.text[i] = text[i]; i++; } el.text[i] = '\0';
    gui_send(&el);
}




void gui_textbox(int anchor, int x, int y, int w, int h, uint32_t bg, int max_chars, const char* initial_text) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);

    gui_el_t el; 
    el.type = 4 | flag_w | flag_h; 
    el.x = x; el.y = y; el.w = w; el.h = h; 
    el.c1 = bg; el.c2 = (unsigned int)max_chars; 
    int i=0; while(initial_text[i] && i<255) { el.text[i] = initial_text[i]; i++; } el.text[i] = '\0';
    gui_send(&el);
}
// ==========================================================
// AREA DI TESTO MULTILINEA
// Il testo vive nel kernel, non nell'elemento: l'app dichiara l'area a ogni
// fotogramma con gui_textarea (solo posizione e aspetto) e ne scrive o legge
// il contenuto solo quando le serve.
// ==========================================================
void gui_textarea(int anchor, int x, int y, int w, int h, uint32_t bg, int idx, int readonly) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);

    gui_el_t el = {0};
    el.type = 6 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = bg;
    // readonly: TEXTAREA_EDIT 0, TEXTAREA_READONLY 1, TEXTAREA_CODE 2, and
    // TEXTAREA_HSCROLL 4 added to either (since 05-12-2026 the bits add up)
    el.c2 = (unsigned int)(idx & 0xFF) | ((readonly & 1) ? 0x100u : 0u) | ((readonly & 2) ? 0x200u : 0u)
          | ((readonly & 4) ? 0x400u : 0u);
    gui_send(&el);
}

// Sostituisce tutto il testo dell'area. Non va chiamata a ogni fotogramma:
// riporterebbe ogni volta il cursore all'inizio.
void gui_textarea_set(int idx, const char* text) {
    if (gs_on()) gs_ta_write(current_gui_window, idx, text, 0);
}

// Aggiunge testo in fondo e porta la vista all'ultima riga
void gui_textarea_append(int idx, const char* text) {
    if (gs_on()) gs_ta_write(current_gui_window, idx, text, 1);
}

// A child window closes (from the app's own code, as its close button)
void gui_close_window(int win_id) { if (gs_on()) gs_close_win(win_id); }
// A window comes to the front
void gui_raise_window(int win_id) { if (gs_on()) gs_raise_win(win_id); }

// How many characters the area holds: gui_textarea_get needs one more
int gui_textarea_length(int idx) {
    return gs_on() ? gs_ta_length(current_gui_window, idx) : 0;
}

// Copia il testo dell'area in dest, al massimo max-1 caratteri piu' il terminatore
void gui_textarea_get(int idx, char* dest, int max) {
    if (max > 0) dest[0] = '\0';
    if (gs_on()) gs_ta_read(current_gui_window, idx, dest, max);
}

// ==========================================================
// IL ROBOTTINO: ACCESSO ALL'INTELLIGENZA ARTIFICIALE
// Funziona solo se l'utente ha trascinato il robottino sul vassoio della
// barra del titolo di questa finestra. Il controllo lo fa il kernel.
// ==========================================================

// Stato del robottino rispetto a questa finestra (vedi ROBOT_* in stdio.h)
int robot_status(void) {
    int st = 0;
    asm volatile ("int $0x80" : : "a"(23), "b"((unsigned int)&st), "c"(0), "d"(current_gui_window) : "memory");
    return st;
}

// Invia una domanda. La risposta viene scritta dal kernel, un pezzo alla
// volta, nell'area di testo indicata: l'app non deve aspettare nulla.
// Restituisce 1 se la richiesta e' stata accettata, 0 se il permesso manca.
int robot_ask(const char* prompt, int answer_area) {
    int r = answer_area;
    asm volatile ("int $0x80" : : "a"(24), "b"((unsigned int)prompt), "c"((unsigned int)&r), "d"(current_gui_window) : "memory");
    return r;
}

// ==========================================================
// DISPLAY DI VETRO
// Etichetta di sola lettura su una lastra di vetro colorato, pensata per
// calcolatrici, contatori e orologi. Il testo e' allineato a destra; se il
// display e' alto almeno 48 pixel le cifre vengono ingrandite.
// tint = colore del vetro, text_color = colore del testo.
// ==========================================================
void gui_display(int anchor, int x, int y, int w, int h, uint32_t tint, uint32_t text_color, const char* text) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);

    gui_el_t el = {0};
    el.type = 7 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = tint;
    el.c2 = text_color;
    int i = 0;
    while (text && text[i] && i < 255) { el.text[i] = text[i]; i++; }
    el.text[i] = '\0';
    gui_send(&el);
}

void gui_button(int anchor, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char* text) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);

    gui_el_t el; el.type = 2 | flag_w | flag_h; el.x = x; el.y = y; el.w = w; el.h = h; el.c1 = bg; el.c2 = fg;
    int i=0; while(text[i] && i<255) { el.text[i] = text[i]; i++; } el.text[i] = '\0';
    gui_send(&el);
}

// ==========================================================
void gui_long_text(int x, int y, const char* text, uint32_t color) {
    int cx = x; int cy = y; int i = 0;
    while(text[i] != '\0') {
        if (text[i] == '\n') { cx = x; cy += 16; i++; continue; }
        char chunk[16]; int c = 0;
        while(c < 15 && text[i] != '\0' && text[i] != '\n') chunk[c++] = text[i++];
        chunk[c] = '\0';
        gui_text(ANCHOR_TL, cx, cy, chunk, color); // Long text resta assoluto top-left
        cx += c * 8; 
    }
}

// ==========================================================
void gui_action_button(int anchor, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char* text, void (*callback)()) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    int abs_x = x; int abs_y = y;
    
    anchor_box(anchor, win_w, win_h, &abs_x, &abs_y, &w, &h, &flag_w, &flag_h);

    gui_el_t el; el.type = 2 | flag_w | flag_h; 
    el.x = abs_x; el.y = abs_y; el.w = w; el.h = h; el.c1 = bg; el.c2 = fg;
    int i=0; while(text[i] && i<255) { el.text[i] = text[i]; i++; } el.text[i] = '\0';
    gui_send(&el);

    if (antem_ui_enabled && !antem_ui_modal && antem_ui_mwin == current_gui_window &&
        antem_ui_mclick == 0 && antem_ui_prev_click == 1) {
        if (antem_ui_mx >= abs_x && antem_ui_mx <= abs_x + w && antem_ui_my >= abs_y && antem_ui_my <= abs_y + h) {
            if (callback != 0) callback();
            antem_ui_needs_redraw = 1; 
        }
    }
}

// ==========================================================
// CASELLE DI SPUNTA, PULSANTI DI SCELTA E MENU A TENDINA
// Come gui_action_button: l'app li dichiara a ogni giro e la libreria guarda
// se nell'ultimo giro c'e' stato un clic (il tasto rilasciato) sopra. Lo
// stato lo tiene l'app, in una variabile di cui passa l'indirizzo: la
// libreria la cambia al clic e restituisce 1 quando lo fa.
// ==========================================================

// Il clic dell'ultimo giro, se c'e' stato in questa finestra (e nessuna
// tendina aperta se lo prende)
static int ui_released(void) {
    return antem_ui_enabled && !antem_ui_modal && antem_ui_mwin == current_gui_window &&
           antem_ui_mclick == 0 && antem_ui_prev_click == 1;
}

// Il mouse e' nel riquadro? Il mouse dell'app sta 2 pixel sotto gli
// elementi (un'eredita' del kernel, vedi gs_app_y): qui si compensa.
static int ui_inside(int x, int y, int w, int h) {
    int my = antem_ui_my - 2;
    return antem_ui_mx >= x && antem_ui_mx < x + w && my >= y && my < y + h;
}

// La casella e la sua scritta sono un elemento solo, largo quanto tutte e
// due: si clicca anche sulla scritta, come nei sistemi veri
static int ui_toggle_el(int type, int anchor, int x, int y, const char* label, int on) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int w = 22 + stdio_get_str_w(label), h = 18;
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);

    gui_el_t el = {0};
    el.type = type | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = on ? 1 : 0;
    int i = 0; while (label && label[i] && i < 255) { el.text[i] = label[i]; i++; } el.text[i] = '\0';
    gui_send(&el);
    return ui_released() && ui_inside(x, y, w, h);
}

int gui_checkbox(int anchor, int x, int y, const char* label, int* checked) {
    if (!ui_toggle_el(9, anchor, x, y, label, *checked)) return 0;
    *checked = !*checked;
    antem_ui_needs_redraw = 1;
    return 1;
}

int gui_radio(int anchor, int x, int y, const char* label, int* group, int value) {
    if (!ui_toggle_el(10, anchor, x, y, label, *group == value)) return 0;
    if (*group == value) return 0;           // era gia' la scelta fatta
    *group = value;
    antem_ui_needs_redraw = 1;
    return 1;
}

int gui_dropdown(int anchor, int x, int y, int w, const char** items, int count, int* selected) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int h = GS_DD_H;
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);
    if (count < 1) count = 1;

    int open = dd_open && dd_win == current_gui_window && dd_x == x && dd_y == y;
    if (open && !antem_ui_enabled) { open = 0; dd_open = 0; }   // disattivata: si chiude
    if (open) dd_seen = 1;

    // Le voci in fila nel testo dell'elemento, separate da '\n' (255
    // caratteri in tutto: quelle che non ci stanno si perdono)
    gui_el_t el = {0};
    el.type = 11 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = (unsigned int)*selected;
    el.c2 = open ? 1 : 0;
    int k = 0, n = 0;
    for (int i = 0; i < count && k < 255; i++) {
        if (i > 0) el.text[k++] = '\n';
        for (int c = 0; items[i] && items[i][c] && k < 255; c++) el.text[k++] = items[i][c];
        n++;
    }
    el.text[k] = '\0';
    gui_send(&el);

    int clic = antem_ui_mclick == 0 && antem_ui_prev_click == 1;
    if (open) {
        // Aperta: il clic (anche in un'altra finestra) la chiude; se era su
        // una voce, quella diventa la scelta
        if (!clic) return 0;
        dd_open = 0;
        antem_ui_needs_redraw = 1;
        if (antem_ui_mwin != current_gui_window) return 0;
        int ly = gs_dd_list_y(y, h, n, win_h) + 4;
        if (!ui_inside(x, ly, w, n * GS_DD_ITEM_H)) return 0;
        int v = (antem_ui_my - 2 - ly) / GS_DD_ITEM_H;
        if (v == *selected) return 0;
        *selected = v;
        return 1;
    }
    // Chiusa: un clic sul pulsante la apre
    if (ui_released() && ui_inside(x, y, w, h)) {
        dd_open = 1; dd_win = current_gui_window; dd_x = x; dd_y = y;
        dd_seen = 1;
        antem_ui_needs_redraw = 1;
    }
    return 0;
}

// ==========================================================
// ELENCO CON SELEZIONE
// Come l'area di testo, l'elenco ha un numero (idx, da 0 a 3 per finestra):
// le voci, lo scorrimento e il fuoco li tiene la libreria, la scelta l'app.
// ==========================================================
int gui_listbox(int anchor, int x, int y, int w, int h, int idx, const char** items, int count, int* selected) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);
    if (!gs_on()) return 0;
    gs_lb_items(current_gui_window, idx, items, count, *selected);

    gui_el_t el = {0};
    el.type = 12 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c2 = (unsigned int)idx;
    gui_send(&el);

    int s = *selected;
    int r = gs_lb_event(current_gui_window, idx, &s);
    *selected = s;
    if (r) antem_ui_needs_redraw = 1;
    return r;
}

// ==========================================================
// IMAGE VIEW
// A box that shows an image file (any format image_render_file reads),
// fitted keeping its proportions; invisible while it has nothing to show.
// With the stretching anchors it grows and shrinks with the window, and
// the image is drawn again, sharp, at the new size.
// ==========================================================
int gui_imageview(int idx, int anchor, int x, int y, int w, int h, const char* path) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);
    if (!gs_on()) return 0;
    int ok = gs_imageview(current_gui_window, idx, path, w, h);
    gui_el_t el = {0};
    el.type = 13 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c2 = (unsigned int)idx;
    gui_send(&el);
    return ok;
}

// An icon that is a button (element 14): the image of path fitted in a
// square at the top of the box, label centred under it, a soft highlight
// while the mouse is over it. 1 when it is clicked. The image goes through
// image view slot idx (0-7), like gui_imageview.
int gui_icon(int idx, int anchor, int x, int y, int w, int h, const char* path, const char* label) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);
    if (!gs_on()) return 0;
    int side = w - 16;
    if (side > h - 34) side = h - 34;
    if (side < 8) side = 8;
    gs_imageview(current_gui_window, idx, path, side, side);
    gui_el_t el = {0};
    el.type = 14 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = (unsigned int)side;
    el.c2 = (unsigned int)idx;
    int i = 0; while (label && label[i] && i < 255) { el.text[i] = label[i]; i++; } el.text[i] = '\0';
    gui_send(&el);
    if (!(ui_released() && ui_inside(x, y, w, h))) return 0;
    antem_ui_needs_redraw = 1;               // the app changes page: draw it at once
    return 1;
}

// The robot's tray (element 15): the library only keeps the spot and
// writes where it is into the surface header (gs_render); the desktop draws
void gui_robot_tray(int anchor, int x, int y) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int w = ROBOT_TRAY_SIZE, h = ROBOT_TRAY_SIZE, flag_w = 0, flag_h = 0;
    anchor_box(anchor, win_w, win_h, &x, &y, &w, &h, &flag_w, &flag_h);
    if (!gs_on()) return;
    gui_el_t el = {0};
    el.type = 15 | flag_w | flag_h;
    el.x = x; el.y = y; el.w = w; el.h = h;
    gui_send(&el);
}

void gui_panel(int anchor, int x, int y, int w, int h, uint32_t bg) {
    int win_w = 0, win_h = 0; get_window_size(&win_w, &win_h);
    int area_w = win_w - 8; int area_h = win_h - 34;

    int abs_x = x; int abs_y = y; int abs_w = w; int abs_h = h;
    if (w == SIZE_FILL) abs_w = area_w - (x * 2); 
    if (h == SIZE_FILL) abs_h = area_h - (y * 2);

    int flag_w = 0, flag_h = 0;
    if (w == SIZE_FILL) flag_w = 0x0100;
    if (h == SIZE_FILL) flag_h = 0x0200;

    // The fill anchors (ANCHOR_FILL...) take margins, as for every boxed
    // element; the others as panels always did
    if (anchor == ANCHOR_FILL || anchor == ANCHOR_FILL_H || anchor == ANCHOR_FILL_V)
        anchor_box(anchor, win_w, win_h, &abs_x, &abs_y, &abs_w, &abs_h, &flag_w, &flag_h);
    else
        apply_anchor_math(anchor, win_w, win_h, abs_w, abs_h, &abs_x, &abs_y, &flag_w, &flag_h);

    gui_el_t el; el.type = 1 | flag_w | flag_h; 
    el.x = abs_x; el.y = abs_y; el.w = abs_w; el.h = abs_h; el.c1 = bg; el.c2 = 0; el.text[0] = '\0';
    gui_send(&el);
}




// =====================================================================
// IMPLEMENTAZIONE STANDARD C FILE I/O (Wrapper per Ante-M OS)
// =====================================================================

FILE* fopen(const char* filename, const char* mode) {
    FILE* f = (FILE*)malloc(sizeof(FILE));
    if (!f) return 0; 
    
    // Allochiamo 300 KB di RAM per ospitare file ed eseguibili
    f->buffer = (char*)malloc(300000); 
    if (!f->buffer) { free(f); return 0; }
    
    f->cursor = 0;
    int n = 0; while(filename[n] != '\0' && n < 63) { f->filename[n] = filename[n]; n++; }
    f->filename[n] = '\0';
    
    if (mode[0] == 'r') {
        f->mode = 1; 
        uint32_t actual_size = 0;
        load_file(filename, f->buffer, &actual_size);
        if (actual_size == 0) {
            free(f->buffer);
            free(f);
            return 0; // Ora TCC saprà che il file manca e non crasherà!
        }
        f->size = actual_size; 
    }
    else if (mode[0] == 'w') {
        f->mode = 2; 
        f->size = 0;
        // FIX: Aggiornato al nuovo limite di 300 KB
        for(int i = 0; i < 300000; i++) f->buffer[i] = 0; 
    }
    else {
        free(f->buffer); free(f); return 0; 
    }
    
    return f;
}

void fclose(FILE* stream) {
    if (!stream) return;
    
    if (stream->mode == 2) {
        save_file(stream->filename, stream->buffer, stream->size);
    }
    
    free(stream->buffer);
    free(stream);
}

unsigned int fread(void* ptr, unsigned int size, unsigned int count, FILE* stream) {
    if (!stream || stream->mode != 1) return 0;
    
    unsigned int total_bytes = size * count;
    unsigned int bytes_read = 0;
    char* dest = (char*)ptr;
    
    // Copiamo byte per byte dalla "Sala d'attesa" in RAM al programma
    while (bytes_read < total_bytes && stream->cursor < stream->size) {
        dest[bytes_read] = stream->buffer[stream->cursor];
        bytes_read++;
        stream->cursor++;
    }
    
    return bytes_read / size; // Ritorna quanti elementi interi abbiamo letto
}

unsigned int fwrite(const void* ptr, unsigned int size, unsigned int count, FILE* stream) {
    if (!stream || stream->mode != 2) return 0;
    
    unsigned int total_bytes = size * count;
    unsigned int bytes_written = 0;
    const char* src = (const char*)ptr;
    
    // FIX: Ora possiamo scrivere fino a 300 KB!
    while (bytes_written < total_bytes && stream->cursor < 300000) {
        stream->buffer[stream->cursor] = src[bytes_written];
        bytes_written++;
        stream->cursor++;
        // Se stiamo scrivendo oltre la vecchia fine del file, la sua dimensione totale cresce!
        if (stream->cursor > stream->size) stream->size = stream->cursor;
    }
    
    if (stream->size < 300000) stream->buffer[stream->size] = '\0';
    
    return bytes_written / size;
}

// Sposta il cursore di lettura/scrittura all'interno del file
int fseek(FILE* stream, int offset, int whence) {
    if (!stream) return -1;
    
    int new_pos = 0;
    if (whence == SEEK_SET) {
        new_pos = offset; // Offset esatto dall'inizio del file
    } else if (whence == SEEK_CUR) {
        new_pos = stream->cursor + offset; // Relativo a dove siamo ora
    } else if (whence == SEEK_END) {
        new_pos = stream->size + offset; // Relativo alla fine (spesso offset è negativo qui)
    } else {
        return -1; // Parametro non valido
    }
    
    // Sicurezza: non andiamo in negativo o oltre il buffer allocato
    if (new_pos < 0 || new_pos >= 300000) return -1;
    
    stream->cursor = new_pos;
    return 0; // 0 significa Successo per fseek
}

// Rivela la posizione attuale del cursore
int ftell(FILE* stream) {
    if (!stream) return -1;
    return stream->cursor;
}


// As gui_image, but its size does not count for the window's minimum: for
// pictures the app makes as big as the window (the file manager's grid),
// which would otherwise keep the window from shrinking again
void gui_image_free(int x, int y, int w, int h, uint32_t* pixel_array) {
    gui_el_t el = {0};
    el.type = 5 | 0x0100 | 0x0200;
    el.x = x; el.y = y; el.w = w; el.h = h;
    el.c1 = (unsigned int)pixel_array;
    gui_send(&el);
}

void gui_image(int x, int y, int w, int h, uint32_t* pixel_array) {
    gui_el_t el; 
    el.type = 5; 
    el.x = x; el.y = y; el.w = w; el.h = h; 
    el.c1 = (unsigned int)pixel_array; 
    gui_send(&el);
}


void audio_play(const char* path) { 
    asm volatile ("int $0x80" : : "a"(12), "b"((unsigned int)path)); 
}

void audio_stop() { 
    asm volatile ("int $0x80" : : "a"(12), "b"(0)); 
}



// ==========================================================
// MENU DELLA BARRA SUPERIORE
// Stesso schema dei bottoni: l'app ridichiara i menu a ogni giro e la
// libreria richiama da sola il callback della voce scelta.
// ==========================================================


void gui_menu(const char* title, menu_item_t* items, int count) {
    if (count > MENU_MAX_ITEMS) count = MENU_MAX_ITEMS;

    struct { char title[24]; int item_count; char items[MENU_MAX_ITEMS][32]; } pkt;

    int i = 0;
    while (title[i] && i < 23) { pkt.title[i] = title[i]; i++; }
    pkt.title[i] = '\0';

    pkt.item_count = count;
    for (int k = 0; k < count; k++) {
        int c = 0;
        const char* s = items[k].label;
        while (s && s[c] && c < 31) { pkt.items[k][c] = s[c]; c++; }
        pkt.items[k][c] = '\0';
    }

    if (gs_on()) gs_menu(current_gui_window, antem_menu_idx, pkt.title, pkt.items, count);

    if (antem_menu_action >= 0 && (antem_menu_action / 100) == antem_menu_idx) {
        int it = antem_menu_action % 100;
        antem_menu_action = -1;
        if (it < count && items[it].cb) {
            items[it].cb();
            antem_ui_needs_redraw = 1;
        }
    }
    antem_menu_idx++;
}

// ==========================================
// FLUSSI, TUBI E PROCESSI (syscall 43-50)
// Come su Unix: read/write sui descrittori 0 (ingresso), 1 (uscita),
// 2 (errori), pipe, spawn per lanciare un programma, waitpid per aspettarlo.
// Le stesse strutture stanno nel kernel: vanno cambiate insieme.
// ==========================================
typedef struct {
    const char* path;
    const char* cmdline;
    int fd_in, fd_out, fd_err;
    int pid;
} spawn_req_t;
typedef struct {
    int fd;
    char* buf;
    int n;
    int res;
} io_req_t;

ssize_t read(int fd, void *buf, size_t count) {
    io_req_t r = { fd, (char*)buf, (int)count, -1 };
    asm volatile ("int $0x80" : : "a"(46), "b"((unsigned int)&r) : "memory");
    return r.res;
}

ssize_t write(int fd, const void *buf, size_t count) {
    io_req_t r = { fd, (char*)buf, (int)count, -1 };
    asm volatile ("int $0x80" : : "a"(47), "b"((unsigned int)&r) : "memory");
    return r.res;
}

int pipe(int fds[2]) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(45), "b"((unsigned int)fds), "d"((unsigned int)&res) : "memory");
    return res;
}

int spawn(const char* path, const char* cmdline, int fd_in, int fd_out, int fd_err) {
    spawn_req_t r = { path, cmdline, fd_in, fd_out, fd_err, -1 };
    asm volatile ("int $0x80" : : "a"(43), "b"((unsigned int)&r) : "memory");
    return r.pid;
}

int waitpid(int pid, int* status) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(44), "b"(pid), "c"((unsigned int)status), "d"((unsigned int)&res) : "memory");
    return res;
}

// open con i flag di fcntl.h, come su Linux: O_RDONLY legge; O_WRONLY (o
// O_RDWR) scrive, creando il file e svuotandolo; con O_APPEND scrive in
// coda. Restituisce il descrittore, -1 se non si puo'.
int open(const char* path, int flags, ...) {
    int mode = 0;                                  // 0 lettura, 1 scrittura, 2 in coda
    if (flags & 3) mode = (flags & 0x0400) ? 2 : 1;
    int res = -1;
    asm volatile ("int $0x80" : : "a"(52), "b"((unsigned int)path), "c"(mode), "d"((unsigned int)&res) : "memory");
    return res;
}

// Tipo (0 file, 1 cartella) e grandezza: 0 se esiste, -1 se no
int file_stat(const char* path, int* type, uint32_t* size) {
    int out[2] = { 0, 0 }, res = -1;
    asm volatile ("int $0x80" : : "a"(53), "b"((unsigned int)path), "c"((unsigned int)out), "d"((unsigned int)&res) : "memory");
    if (res == 0) { if (type) *type = out[0]; if (size) *size = (uint32_t)out[1]; }
    return res;
}

static int fs_call(int n, const char* path, int arg) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(n), "b"((unsigned int)path), "c"(arg), "d"((unsigned int)&res) : "memory");
    return res;
}
int unlink(const char* path)    { return fs_call(54, path, 0); }
int mkdir(const char* path)     { return fs_call(55, path, 0); }
int rmdir(const char* path)     { return fs_call(56, path, 0); }   // solo se vuota
int rmdir_all(const char* path) { return fs_call(56, path, 1); }   // con il contenuto

// Links and renaming (syscall 86, 06-12-2026): see unistd.h. The kernel
// says 1 (or a length) for success, 0 or a negative code for failure.
typedef struct { int op; const char* a; const char* b; char* buf; int max; int type; uint32_t size, links; int res; } link_req_t;

static int link_call(link_req_t* r) {
    r->res = -1;
    asm volatile ("int $0x80" : : "a"(86), "b"((unsigned int)r) : "memory");
    return r->res;
}
static int link_result(int res) { return res == 1 ? 0 : (res < 0 ? res : -5); }

int link(const char* oldpath, const char* newpath) {
    link_req_t r = { 0, oldpath, newpath, 0, 0, 0, 0, 0, 0 };
    return link_result(link_call(&r));
}
int symlink(const char* target, const char* linkpath) {
    link_req_t r = { 1, target, linkpath, 0, 0, 0, 0, 0, 0 };
    return link_result(link_call(&r));
}
int readlink(const char* path, char* buf, int size) {
    link_req_t r = { 2, path, 0, buf, size, 0, 0, 0, 0 };
    return link_call(&r);
}
int rename(const char* oldpath, const char* newpath) {
    link_req_t r = { 3, oldpath, newpath, 0, 0, 0, 0, 0, 0 };
    return link_result(link_call(&r));
}
int file_lstat(const char* path, int* type, uint32_t* size) {
    link_req_t r = { 4, path, 0, 0, 0, 0, 0, 0, 0 };
    if (link_call(&r) != 0) return -1;
    if (type) *type = r.type;
    if (size) *size = r.size;
    return 0;
}
int file_links(const char* path) {
    link_req_t r = { 4, path, 0, 0, 0, 0, 0, 0, 0 };
    return link_call(&r) == 0 ? (int)r.links : -1;
}

void sys_info(sys_info_t* out) {
    asm volatile ("int $0x80" : : "a"(57), "b"((unsigned int)out) : "memory");
}

int proc_list(proc_info_t* out, int max) {
    int n = 0;
    asm volatile ("int $0x80" : : "a"(58), "b"((unsigned int)out), "c"(max), "d"((unsigned int)&n) : "memory");
    return n;
}

// Every process, however many: the list in a buffer that grows (malloc),
// in *out (the caller frees it). Returns how many; 0 and *out = 0 without
// memory. The kernel has no fixed number of processes (29-11-2026).
int proc_list_all(proc_info_t** out) {
    int max = 32;
    for (;;) {
        proc_info_t* b = (proc_info_t*)malloc(max * sizeof(proc_info_t));
        if (!b) { *out = 0; return 0; }
        int n = proc_list(b, max);
        if (n < max) { *out = b; return n; }
        free(b);
        max *= 2;
    }
}

// The app's own memory map (syscall 84): [0] where the heap ends, [1] the
// command line's page, [2] the stack's top, [3] the space's end
void memory_map(unsigned int* out) {
    asm volatile ("int $0x80" : : "a"(84), "b"((unsigned int)out) : "memory");
}

int proc_kill(int pid) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(59), "b"(pid), "d"((unsigned int)&res) : "memory");
    return res;
}

// Stessa forma di kcmd_req_t nel kernel (syscall 60)
typedef struct {
    const char* name;
    const char* arg;
    char* buf;
    int max;
    int len;
} kcmd_req_t;

int kcmd(const char* name, const char* arg, char* buf, int max) {
    kcmd_req_t r = { name, arg, buf, max, -1 };
    asm volatile ("int $0x80" : : "a"(60), "b"((unsigned int)&r) : "memory");
    return r.len;
}

int theme_set(const char* path) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(61), "b"((unsigned int)path), "c"(0), "d"((unsigned int)&res) : "memory");
    return res;
}

void theme_get(char* path64) {
    int res = 0;
    asm volatile ("int $0x80" : : "a"(61), "b"(0), "c"((unsigned int)path64), "d"((unsigned int)&res) : "memory");
}

void disks_info(disks_info_t* out) {
    out->disk_count = out->part_count = 0;
    asm volatile ("int $0x80" : : "a"(65), "b"((unsigned int)out) : "memory");
}

typedef struct { int disk; uint32_t lba; int count; void* buf; int write; int res; } disk_io_t;

static int disk_io(int disk, uint32_t lba, int count, void* buf, int write) {
    disk_io_t r = { disk, lba, count, buf, write, 0 };
    asm volatile ("int $0x80" : : "a"(66), "b"((unsigned int)&r) : "memory");
    return r.res;
}

int disk_read_raw(int disk, uint32_t lba, int count, void* buf)        { return disk_io(disk, lba, count, buf, 0); }
int disk_write_raw(int disk, uint32_t lba, int count, const void* buf) { return disk_io(disk, lba, count, (void*)buf, 1); }
int disk_flush(int disk)                                               { return disk_io(disk, 0, 0, 0, 1); }

int disk_unlock(int disk) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(67), "b"(disk), "d"((unsigned int)&res) : "memory");
    return res;
}

// The installer's new volume (syscall 69): see unistd.h
typedef struct { int op; int disk; uint32_t start, sectors; const char* path; const void* data; uint32_t size; int res; } target_fs_t;

static int target_fs(int op, int disk, uint32_t start, uint32_t sectors, const char* path, const void* data, uint32_t size) {
    target_fs_t r = { op, disk, start, sectors, path, data, size, -1 };
    asm volatile ("int $0x80" : : "a"(69), "b"((unsigned int)&r) : "memory");
    return r.res;
}

int target_format_begin(int disk, uint32_t start, uint32_t sectors) { return target_fs(0, disk, start, sectors, 0, 0, 0); }
int target_format_group(uint32_t g)                    { return target_fs(1, 0, 0, 0, 0, 0, g); }
int target_format_end(void)                            { return target_fs(2, 0, 0, 0, 0, 0, 0); }
int target_mkdir(const char* path)                     { return target_fs(3, 0, 0, 0, path, 0, 0); }
int target_write(const char* path, const void* data, uint32_t size) { return target_fs(4, 0, 0, 0, path, data, size); }
int target_close(void)                                 { return target_fs(5, 0, 0, 0, 0, 0, 0); }
int target_symlink(const char* target, const char* path) { return target_fs(6, 0, 0, 0, path, target, 0); }

// The configuration files (syscall 70): see unistd.h
typedef struct { int op, scope; const char* key; char* value; int max; int res; } config_req_t;

static int config_req(int op, int scope, const char* key, char* value, int max) {
    config_req_t r = { op, scope, key, value, max, 0 };
    asm volatile ("int $0x80" : : "a"(70), "b"((unsigned int)&r) : "memory");
    return r.res;
}

int config_get(int scope, const char* key, char* value, int max) { return config_req(0, scope, key, value, max); }
int config_set(int scope, const char* key, const char* value)    { return config_req(1, scope, key, (char*)value, 0); }
void machine_name(char* out, int max)                            { config_req(2, 0, 0, out, max); }

// Sessions, groups and terminals (syscalls 71-76): see unistd.h
static int sys3(int n, int a, int b) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(n), "b"(a), "c"(b), "d"((unsigned int)&res) : "memory");
    return res;
}
int setsid(void)                     { return sys3(71, 0, 0); }
int setpgid(int pid, int group)      { return sys3(72, pid, group); }
int tcsetpgrp(int group)             { return sys3(73, group, 0); }
int session_signal(int sig)          { return sys3(74, sig, 0); }
int waitpid_nohang(int pid, int* st) { return sys3(75, pid, (int)st); }
int isatty(int fd)                   { return sys3(76, fd, 0) == 1; }

// Signals (syscalls 77-79): see signal.h. When a handler returns it lands
// in the trampoline, which asks the kernel to put the program back as it was
// (sigreturn). It never comes back here.
__asm__(".globl __signal_trampoline\n"
        "__signal_trampoline:\n"
        "    mov $79, %eax\n"
        "    int $0x80\n"
        "    ud2\n");
extern void __signal_trampoline(void);

sighandler_t signal(int sig, sighandler_t handler) {
    int res;
    asm volatile ("int $0x80" : "=a"(res)
                  : "a"(78), "b"(sig), "c"((unsigned int)handler), "d"((unsigned int)__signal_trampoline)
                  : "memory");
    return res == -1 ? SIG_ERR : (sighandler_t)res;
}

int kill(int pid, int sig) {
    int res;
    asm volatile ("int $0x80" : "=a"(res) : "a"(77), "b"(pid), "c"(sig) : "memory");
    return res;
}

int raise(int sig) { return kill(get_pid(), sig); }

static const char* const sig_names[32] = {
    "", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL", "USR1", "SEGV",
    "USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT", "STOP", "TSTP", "TTIN", "TTOU",
    "URG", "XCPU", "XFSZ", "VTALRM", "PROF", "WINCH", "IO", "PWR", "SYS"
};

const char* signal_name(int sig) { return (sig > 0 && sig < 32) ? sig_names[sig] : ""; }

int signal_number(const char* name) {
    if (name[0] >= '0' && name[0] <= '9') {
        int n = 0;
        while (*name >= '0' && *name <= '9') n = n * 10 + (*name++ - '0');
        return (*name || n <= 0 || n >= 32) ? -1 : n;
    }
    if (name[0] == 'S' && name[1] == 'I' && name[2] == 'G') name += 3;
    for (int i = 1; i < 32; i++) {
        const char* a = sig_names[i];
        const char* b = name;
        while (*a && *a == *b) { a++; b++; }
        if (!*a && !*b) return i;
    }
    return -1;
}

// Keyboard layouts (syscall 80): see unistd.h
typedef struct { int op, index; char code[8]; char name[32]; unsigned char table[4][128]; int res; } keyboard_req_t;
static keyboard_req_t kb_req;

static int kb_call(int op, int index) {
    kb_req.op = op; kb_req.index = index; kb_req.res = -1;
    asm volatile ("int $0x80" : : "a"(80), "b"((unsigned int)&kb_req) : "memory");
    return kb_req.res;
}

int keyboard_layout_info(int i, char* code8, char* name32) {
    int n = kb_call(0, i);
    if (n <= 0) return 0;
    if (code8) strcpy(code8, kb_req.code);
    if (name32) strcpy(name32, kb_req.name);
    return n;
}
int keyboard_layout_current(void) { return kb_call(1, 0); }
int keyboard_layout_set(const char* code) {
    int k = 0;
    while (code[k] && k < 7) { kb_req.code[k] = code[k]; k++; }
    kb_req.code[k] = '\0';
    return kb_call(2, 0);
}
int keyboard_layout_tables(int i, unsigned char tables[4][128]) {
    if (kb_call(3, i) != 0) return -1;
    for (int l = 0; l < 4; l++) for (int k = 0; k < 128; k++) tables[l][k] = kb_req.table[l][k];
    return 0;
}

// Sleeps for ticks timer ticks (100 a second), without a window (syscall 26)
void sleep_ticks(uint32_t ticks) {
    asm volatile ("int $0x80" : : "a"(26), "b"(ticks) : "memory");
}

// The profiler (syscall 81): see unistd.h
int profile_start(int pid) {
    int res;
    asm volatile ("int $0x80" : "=a"(res) : "a"(81), "b"(0), "c"(pid) : "memory");
    return res;
}
int profile_stop(uint32_t* samples, int max) {
    int res;
    asm volatile ("int $0x80" : "=a"(res) : "a"(81), "b"(1), "c"(max), "d"((unsigned int)samples) : "memory");
    return res;
}

void system_restart(void) {
    asm volatile ("int $0x80" : : "a"(68) : "memory");
}

int klog_read(char* buf, int max) {
    int n = 0;
    asm volatile ("int $0x80" : : "a"(62), "b"((unsigned int)buf), "c"(max), "d"((unsigned int)&n) : "memory");
    return n;
}

int fd_poll(int fd) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(51), "b"(fd), "d"((unsigned int)&res) : "memory");
    return res;
}

int chdir(const char* path) {
    int res = -1;
    asm volatile ("int $0x80" : : "a"(49), "b"((unsigned int)path), "d"((unsigned int)&res) : "memory");
    return res;
}

char *getcwd(char *buf, size_t size) {
    asm volatile ("int $0x80" : : "a"(50), "b"((unsigned int)buf), "c"(size) : "memory");
    return buf;
}

// 1 se l'uscita standard e' un flusso (lanciati da spawn, per esempio da una
// shell), 0 se e' il terminale del kernel. Si chiede una volta sola: una
// scrittura di zero byte non fa nulla, ma dice se il descrittore esiste.
static int antem_streams = -1;
int stdio_is_stream(void) {
    if (antem_streams < 0) antem_streams = (write(1, "", 0) >= 0);
    return antem_streams;
}

// ============================================================================
// FORMATTED OUTPUT (03-12-2026): printf and its family as the C standard
// has them. printf writes exactly what it is given (no newline of its own:
// before, it was a print with %d %s %c). Flags - + space # 0, width and
// precision (also *), lengths hh h l ll z j t L, conversions d i u o x X
// c s p n % f F e E g G. No 64-bit division (no libgcc in the apps): 64-bit
// numbers are divided 16 bits at a time.
// The standard streams: with a shell (streams) they are descriptors 0, 1
// and 2; without, the text goes to the kernel's log one line at a time.
// ============================================================================
static FILE antem_std[3];                 // mode 10 + descriptor
FILE *stdin  = &antem_std[0];
FILE *stdout = &antem_std[1];
FILE *stderr = &antem_std[2];
static char con_line[256];
static int con_n = 0;

static void con_flush(void) {
    if (!con_n) return;
    con_line[con_n] = 0;
    asm volatile ("int $0x80" : : "a"(1), "b"((unsigned int)con_line) : "memory");
    con_n = 0;
}
// n bytes to the stream of descriptor fd (1 or 2)
static void con_write(int fd, const char* p, int n) {
    if (stdio_is_stream()) { if (n > 0) write(fd, p, n); return; }
    for (int i = 0; i < n; i++) {
        if (p[i] == '\n') { if (con_n) con_flush(); else { con_line[0] = ' '; con_n = 1; con_flush(); } continue; }
        if (con_n == (int)sizeof(con_line) - 1) con_flush();
        con_line[con_n++] = p[i];
    }
}

typedef struct {
    char* s; size_t n; size_t len;   // a string (snprintf)
    FILE* f;                         // or a stream
    char buf[128]; int bn;           // gathered before writing to a stream
} fmt_sink_t;

static void sink_flush(fmt_sink_t* k) {
    if (!k->bn) return;
    if (k->f->mode >= 10) con_write(k->f->mode - 10, k->buf, k->bn);
    else fwrite(k->buf, 1, k->bn, k->f);
    k->bn = 0;
}
static void sink_c(fmt_sink_t* k, char c) {
    if (k->f) { k->buf[k->bn++] = c; if (k->bn == (int)sizeof(k->buf)) sink_flush(k); }
    else if (k->len + 1 < k->n) k->s[k->len] = c;
    k->len++;
}
static void sink_pad(fmt_sink_t* k, char c, int n) { while (n-- > 0) sink_c(k, c); }

// v / d and v % d for a 64-bit v and a small d, with 32-bit divisions
static unsigned long long div64_small(unsigned long long v, unsigned int d, unsigned int* rem) {
    unsigned int part[4], r = 0;
    for (int i = 3; i >= 0; i--) {
        unsigned int cur = (r << 16) | (unsigned int)((v >> (i * 16)) & 0xFFFF);
        part[i] = cur / d;
        r = cur % d;
    }
    *rem = r;
    return ((unsigned long long)part[3] << 48) | ((unsigned long long)part[2] << 32) |
           ((unsigned long long)part[1] << 16) | part[0];
}
static int u64_digits(char* out, unsigned long long v, unsigned int base, int upper) {
    const char* dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[24]; int n = 0, k = 0;
    do { unsigned int r; v = div64_small(v, base, &r); rev[n++] = dg[r]; } while (v);
    while (n) out[k++] = rev[--n];
    return k;
}
static long double pow10_ld(int e) {
    long double r = 1, b = 10;
    int n = e < 0 ? -e : e;
    while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
    return e < 0 ? 1 / r : r;
}
// v (>= 0) as d.ddd x 10^e with prec digits after the point: the digits as
// an integer (a signed 64-bit conversion: the x87 does it, no libgcc).
// Only double constants: tcc can rebuild this file on any computer
static long long sci_digits(long double v, int prec, int* e10) {
    int e = 0;
    if (v != 0) {
        while (v >= 10) { v /= 10; e++; }
        while (v < 1) { v *= 10; e--; }
    }
    long long n = (long long)(v * pow10_ld(prec) + 0.5);
    if ((long double)n >= pow10_ld(prec + 1)) { n = (long long)((long double)n / 10 + 0.5); e++; }
    *e10 = e;
    return n;
}
static int fmt_float(char* buf, long double v, int prec, char conv, int alt) {
    int n = 0, up = conv < 'a';
    if (v != v) { memcpy(buf, up ? "NAN" : "nan", 4); return 3; }
    if (v - v != 0) { memcpy(buf, up ? "INF" : "inf", 4); return 3; }   // infinity: inf - inf is not 0
    if (prec < 0) prec = 6;
    char kind = conv | 32;
    int strip = 0;
    if (kind == 'g') {
        if (prec == 0) prec = 1;
        if (prec > 17) prec = 17;
        int x;
        sci_digits(v, prec - 1, &x);
        if (x < prec && x >= -4) { kind = 'f'; prec = prec - 1 - x; } else { kind = 'e'; prec = prec - 1; }
        strip = !alt;
    }
    if (prec > 17) prec = 17;
    if (kind == 'f' && v * pow10_ld(prec) >= 9.0e18) kind = 'e';   // past 63 bits
    char dg[40];
    int nd;
    if (kind == 'f') {
        long long iv = (long long)(v * pow10_ld(prec) + 0.5);
        nd = u64_digits(dg, (unsigned long long)iv, 10, 0);
        while (nd <= prec) { memmove(dg + 1, dg, nd); dg[0] = '0'; nd++; }
        int ip = nd - prec, fr = prec;
        if (strip) while (fr > 0 && dg[ip + fr - 1] == '0') fr--;
        memcpy(buf, dg, ip); n = ip;
        if (fr > 0 || alt) buf[n++] = '.';
        memcpy(buf + n, dg + ip, fr); n += fr;
    } else {
        int x;
        long long iv = sci_digits(v, prec, &x);
        nd = u64_digits(dg, (unsigned long long)iv, 10, 0);
        while (nd < prec + 1) dg[nd++] = '0';
        int fr = prec;
        if (strip) while (fr > 0 && dg[fr] == '0') fr--;
        buf[n++] = dg[0];
        if (fr > 0 || alt) buf[n++] = '.';
        memcpy(buf + n, dg + 1, fr); n += fr;
        buf[n++] = up ? 'E' : 'e';
        buf[n++] = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
        if (x >= 100) buf[n++] = (char)('0' + x / 100);
        buf[n++] = (char)('0' + x / 10 % 10);
        buf[n++] = (char)('0' + x % 10);
    }
    buf[n] = 0;
    return n;
}

static int fmt_do(fmt_sink_t* k, const char* fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { sink_c(k, *fmt); continue; }
        fmt++;
        int left = 0, plus = 0, space = 0, alt = 0, zero = 0;
        for (;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '#') alt = 1;
            else if (*fmt == '0') zero = 1;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = 1; width = -width; } fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int len = 0;                                   // 1 l, 2 ll, -1 h, -2 hh, 3 L
        for (;; fmt++) {
            if (*fmt == 'l') len = len == 1 ? 2 : 1;
            else if (*fmt == 'h') len = len == -1 ? -2 : -1;
            else if (*fmt == 'L') len = 3;
            else if (*fmt == 'z' || *fmt == 't') len = 0;
            else if (*fmt == 'j') len = 2;
            else break;
        }
        char c = *fmt;
        if (!c) break;
        char tmp[96];
        const char* body = tmp;
        int blen = 0;
        const char* prefix = "";
        switch (c) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': case 'p': {
            unsigned long long v;
            int neg = 0;
            unsigned int base = c == 'o' ? 8 : (c == 'x' || c == 'X' || c == 'p') ? 16 : 10;
            if (c == 'p') { v = (unsigned int)va_arg(ap, void*); alt = 1; }
            else if (c == 'd' || c == 'i') {
                long long sv = len == 2 ? va_arg(ap, long long) : va_arg(ap, int);
                if (len == -1) sv = (short)sv;
                if (len == -2) sv = (signed char)sv;
                if (sv < 0) { neg = 1; v = -(unsigned long long)sv; } else v = (unsigned long long)sv;
            } else {
                v = len == 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
                if (len == -1) v = (unsigned short)v;
                if (len == -2) v = (unsigned char)v;
            }
            if (prec >= 0) zero = 0;
            if (v == 0 && prec == 0) blen = 0;
            else blen = u64_digits(tmp, v, base, c == 'X');
            if (prec > blen && prec < 90) { memmove(tmp + (prec - blen), tmp, blen); memset(tmp, '0', prec - blen); blen = prec; }
            if (c == 'o' && alt && (blen == 0 || tmp[0] != '0')) { memmove(tmp + 1, tmp, blen); tmp[0] = '0'; blen++; }
            if (neg) prefix = "-";
            else if (plus && (c == 'd' || c == 'i')) prefix = "+";
            else if (space && (c == 'd' || c == 'i')) prefix = " ";
            if (alt && (c == 'x' || c == 'p') && v) prefix = "0x";
            if (alt && c == 'X' && v) prefix = "0X";
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            long double v = len == 3 ? va_arg(ap, long double) : va_arg(ap, double);
            if (v < 0) { prefix = "-"; v = -v; }
            else if (plus) prefix = "+";
            else if (space) prefix = " ";
            blen = fmt_float(tmp, v, prec, c, alt);
            break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); blen = 1; zero = 0; break;
        case 's':
            body = va_arg(ap, const char*);
            if (!body) body = "(null)";
            while (body[blen] && (prec < 0 || blen < prec)) blen++;
            zero = 0;
            break;
        case 'n': *va_arg(ap, int*) = (int)k->len; continue;
        default: sink_c(k, c); continue;          // %% and the unknown
        }
        int plen = (int)strlen(prefix);
        int pad = width - blen - plen;
        if (!left && !zero) sink_pad(k, ' ', pad);
        for (int i = 0; i < plen; i++) sink_c(k, prefix[i]);
        if (!left && zero) sink_pad(k, '0', pad);
        for (int i = 0; i < blen; i++) sink_c(k, body[i]);
        if (left) sink_pad(k, ' ', pad);
    }
    if (k->f) sink_flush(k);
    else if (k->n) k->s[k->len < k->n ? k->len : k->n - 1] = 0;
    return (int)k->len;
}

int vsnprintf(char* str, size_t size, const char* format, va_list ap) {
    fmt_sink_t k; k.s = str; k.n = size; k.len = 0; k.f = 0; k.bn = 0;
    return fmt_do(&k, format, ap);
}
int vsprintf(char* str, const char* format, va_list ap) { return vsnprintf(str, 0x7FFFFFFF, format, ap); }
int vfprintf(FILE* stream, const char* format, va_list ap) {
    if (!stream) return -1;
    fmt_sink_t k; k.s = 0; k.n = 0; k.len = 0; k.f = stream; k.bn = 0;
    return fmt_do(&k, format, ap);
}
int vprintf(const char* format, va_list ap) { return vfprintf(stdout, format, ap); }
int printf(const char* format, ...) { va_list ap; va_start(ap, format); int r = vfprintf(stdout, format, ap); va_end(ap); return r; }
int fprintf(FILE* stream, const char* format, ...) { va_list ap; va_start(ap, format); int r = vfprintf(stream, format, ap); va_end(ap); return r; }
int sprintf(char* str, const char* format, ...) { va_list ap; va_start(ap, format); int r = vsprintf(str, format, ap); va_end(ap); return r; }
int snprintf(char* str, size_t size, const char* format, ...) { va_list ap; va_start(ap, format); int r = vsnprintf(str, size, format, ap); va_end(ap); return r; }

int fputs(const char* str, FILE* stream) {
    if (!stream) return -1;
    int n = (int)strlen(str);
    if (stream->mode >= 10) con_write(stream->mode - 10, str, n);
    else fwrite(str, 1, n, stream);
    return 0;
}
int fputc(int c, FILE* stream) {
    char ch = (char)c;
    if (!stream) return -1;
    if (stream->mode >= 10) con_write(stream->mode - 10, &ch, 1);
    else fwrite(&ch, 1, 1, stream);
    return (unsigned char)c;
}
int putchar(int c) { return fputc(c, stdout); }
int puts(const char* str) { fputs(str, stdout); return fputc('\n', stdout); }
// Without a shell, the line written so far reaches the log now
int fflush(FILE* stream) { if (!stream || stream->mode >= 10) con_flush(); return 0; }

void antem_stdio_exit(void) { con_flush(); }

// The standard streams get their marks before main (antem_start)
void antem_stdio_init(void) {
    antem_std[0].mode = 10; antem_std[1].mode = 11; antem_std[2].mode = 12;
}

/*
// ==========================================
// TCC WRAPPERS (Funzioni fittizie per il Linker)
// ==========================================
int sprintf(char *str, const char *format, ...) { return 0; }
int snprintf(char *str, size_t size, const char *format, ...) { return 0; }
int fprintf(FILE *stream, const char *format, ...) { return 0; }
int fflush(FILE *stream) { return 0; }
int fputs(const char *str, FILE *stream) { return 0; }
int fputc(int chara, FILE *stream) { return chara; }

// --- MOCK POSIX I/O ---
// Li implementiamo qui dentro per comodità, così vengono inclusi in stdio.o
typedef int ssize_t; 
int unlink(const char *pathname) { return 0; }
int open(const char *pathname, int flags, ...) { return -1; }
void *fdopen(int fd, const char *mode) { return 0; }
int lseek(int fd, int offset, int whence) { return -1; }


// Flussi standard
FILE *stdout = NULL;
FILE *stderr = NULL;
FILE *stdin = NULL;

int vfprintf(FILE *stream, const char *format, va_list arg) { return 0; }
int vsnprintf(char *str, size_t size, const char *format, va_list arg) { return 0; }
int sscanf(const char *str, const char *format, ...) { return 0; }
int remove(const char *pathname) { return 0; }

*/