// Third-Millennium Operating System - Note
// Copyright (C) 2026  Alberto Sanfelice

// Built by build_apps.sh (header_gui.bin), installed as /apps/note.edxi.
//
// A notepad: the text area fills the window, and the File menu opens and
// saves files with the library dialogs; "note FILE" opens FILE at once.
// Files are UTF-8, as any other system
// writes them; inside the text area the text is Latin-9 (the internal
// encoding, antem_libc/latin9.h), so it is converted when saving and the
// library converts it back when opening. Before throwing away unsaved changes the app asks.
//
// It catches the signals that ask it to end (SIGINT: Ctrl+C in the terminal
// that started it, SIGTERM: kill, SIGHUP: that terminal closed): instead of
// vanishing with the text, it closes as File > Quit does, asking first if
// there are unsaved changes. The handler only takes note; the main loop
// acts, outside whatever the program was doing.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "antem_libc/unistd.h"
#include "antem_libc/fcntl.h"
#include "antem_libc/signal.h"
#include "antem_libc/latin9.h"

int main_win = 0;

#define MARGIN 8
static char file_name[256] = "";           // "" = untitled
// Any length (03-12-2026): the text is asked of the area when needed
static char* saved = 0;                    // the text at the last save (Latin-9)

// The area's text now, in a new buffer (free it)
static char* text_now(void) {
    int n = gui_textarea_length(0);
    char* t = (char*)malloc(n + 1);
    if (!t) return 0;
    gui_textarea_get(0, t, n + 1);
    return t;
}

// What is there now becomes "saved"
static void mark_saved(void) {
    free(saved);
    saved = text_now();
}

// Are there unsaved changes?
static int modified(void) {
    char* t = text_now();
    int m = !t || strcmp(t, saved ? saved : "") != 0;    // nothing saved yet: an empty text
    free(t);
    return m;
}

// Writes the text to the file path; 1 on success. Every Latin-9 character
// above 127 becomes two or three UTF-8 bytes.
static int write_file(const char* path) {
    char* t = text_now();
    if (!t) { gui_message("Error", "Out of memory."); return 0; }
    int len = (int)strlen(t);
    char* utf = (char*)malloc(3 * len + 1);          // the euro takes 3 bytes
    if (!utf) { free(t); gui_message("Error", "Out of memory."); return 0; }
    int n = 0;
    for (int i = 0; t[i]; i++) n += latin9_to_utf8((unsigned char)t[i], utf + n);
    free(t);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { free(utf); gui_message("Error", "Cannot write the file: does the folder exist?"); return 0; }
    int ok = (write(fd, utf, n) == n);
    close(fd);                         // the file reaches the disk here
    free(utf);
    if (!ok) { gui_message("Error", "The file was not written completely."); return 0; }
    mark_saved();
    return 1;
}

static int save_as(void) {
    char p[256];
    strcpy(p, file_name[0] ? file_name : "/");
    if (!gui_file_save("Save as", p, sizeof(p))) return 0;
    if (!write_file(p)) return 0;
    strcpy(file_name, p);
    return 1;
}

static int save(void) {
    if (!file_name[0]) return save_as();
    return write_file(file_name);
}

// Before throwing the text away: with changes, ask whether to save them.
// 1 = go on, 0 = stop (saving was cancelled).
static int can_leave(void) {
    if (!modified()) return 1;
    if (!gui_ask("Note", "The document has unsaved changes. Save them?")) return 1;
    return save();
}

void cmd_new(void) {
    if (!can_leave()) return;
    gui_textarea_set(0, "");
    file_name[0] = '\0';
    mark_saved();
}

// Reads the file p into the text area (the library makes it Latin-9)
static void load_path(const char* p) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) { gui_message("Error", "Cannot open the file."); return; }
    // the whole file, however long: the buffer doubles as it fills
    int cap = 4096, n = 0, r;
    char* data = (char*)malloc(cap + 1);
    while (data && (r = read(fd, data + n, cap - n)) > 0) {
        n += r;
        if (n == cap) {
            char* d = (char*)realloc(data, cap * 2 + 1);
            if (!d) { free(data); data = 0; break; }
            data = d; cap *= 2;
        }
    }
    close(fd);
    if (!data) { gui_message("Error", "The file is too large for the memory."); return; }
    data[n] = '\0';
    gui_textarea_set(0, data);           // the library converts to Latin-9
    free(data);
    mark_saved();
    strcpy(file_name, p);
}

void cmd_open(void) {
    if (!can_leave()) return;
    char p[256];
    strcpy(p, file_name[0] ? file_name : "/");
    if (!gui_file_open("Open", p, sizeof(p))) return;
    load_path(p);
}

void cmd_save(void)    { save(); }
void cmd_save_as(void) { save_as(); }
void cmd_quit(void)    { if (can_leave()) exit(0); }

// View: the horizontal scrollbar (long lines stay whole and scroll
// sideways), on unless turned off here; off, long lines wrap
static int hscroll_on = 1;
void cmd_hscroll(void) { hscroll_on = !hscroll_on; }
static menu_item_t view_menu[] = {
    { "Horizontal scrollbar: On", cmd_hscroll },
};

static menu_item_t file_menu[] = {
    { "New",        cmd_new },
    { "Open...",    cmd_open },
    { "Save",       cmd_save },
    { "Save as...", cmd_save_as },
    { "Quit",       cmd_quit },
};

static volatile int asked_to_quit = 0;
static void on_quit_signal(int sig) { asked_to_quit = sig; }

// A file given on the command line (note FILE, as the file manager opens
// one): read once the text area exists, after the first frame
static char start_file[256] = "";

int main(int argc, char** argv) {
    if (argc > 1) strncpy(start_file, argv[1], sizeof(start_file) - 1);
    gui_set_window_size(480, 360);
    gui_set_window_min_size(260, 180);
    signal(SIGINT, on_quit_signal);
    signal(SIGTERM, on_quit_signal);
    signal(SIGHUP, on_quit_signal);

    while (1) {
        gui_poll_events();
        if (asked_to_quit) {             // a signal asked us to end
            asked_to_quit = 0;
            cmd_quit();                  // asks about unsaved changes; may stay
        }
        gui_set_context(main_win);
        gui_clear();
        gui_menu("File", file_menu, 5);
        view_menu[0].label = hscroll_on ? "Horizontal scrollbar: On" : "Horizontal scrollbar: Off";
        gui_menu("View", view_menu, 1);

        // The text area fills the window, whatever its size. It is anchored
        // bottom-right on purpose: elements anchored right and bottom do not
        // count for the minimum size, otherwise the minimum would chase the
        // window and it could never shrink again. The usable room is the
        // window minus 8 pixels of borders in width and 34 in height (title
        // bar included).
        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int w = (ww - 8)  - 2 * MARGIN;
        int h = (wh - 34) - 2 * MARGIN;
        if (w < 40) w = 40;
        if (h < 40) h = 40;

        gui_textarea(ANCHOR_BR, MARGIN, MARGIN, w, h, 0xFFFFFFFF, 0, TEXTAREA_EDIT | (hscroll_on ? TEXTAREA_HSCROLL : 0));
        if (start_file[0]) { load_path(start_file); start_file[0] = '\0'; }

        gui_yield();
    }
}
