// Third-Millennium Operating System - ID3, a small IDE for C
// Copyright (C) 2026  Alberto Sanfelice
//
// Built by build_apps.sh (header_gui.bin), installed as /apps/ID3.edxi
// (the window's title and the Main menu show the file's name).
//
// Note's editor with what writing a program needs: line numbers on the
// left (the library's text area in TEXTAREA_CODE: Tab writes four spaces,
// Enter keeps the indentation), and a Build menu that compiles the file
// with tcc and runs the program. tcc's messages (errors with their line)
// appear in the pane at the bottom.
//
// Compiling: the file is saved, then "tcc [-gui] FILE.c -o FILE.edxi" runs
// as a child process whose output (1 and 2) comes back through a pipe,
// read a little at every frame, so the window stays alive meanwhile. A
// program that calls gui_ functions is compiled as an app with a window
// (-gui); the others are terminal programs, which Run opens inside a
// terminal (it stays open when the program ends, to read what it wrote).
//
// "ID3 FILE" opens FILE at once (the file manager and the shell).

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "antem_libc/unistd.h"
#include "antem_libc/fcntl.h"
#include "antem_libc/signal.h"
#include "antem_libc/latin9.h"

int main_win = 0;

#define MARGIN   8
#define GAP      6                         // between the code and the messages
#define OUT_H    110                       // the messages' pane
#define CODE     0                         // the text areas
#define OUT      1
#define TCC      "/system/sys_apps/commands/tcc.edxi"

static char file_name[256] = "";           // "" = untitled
// Any length (03-12-2026): the text is asked of the area when needed
static char* saved = 0;                    // the text at the last save (Latin-9)

// The area's text now, in a new buffer (free it)
static char* text_now(void) {
    int n = gui_textarea_length(CODE);
    char* t = (char*)malloc(n + 1);
    if (!t) return 0;
    gui_textarea_get(CODE, t, n + 1);
    return t;
}

// What is there now becomes "saved"
static void mark_saved(void) {
    free(saved);
    saved = text_now();
}

static const char* new_program =
    "#include <stdio.h>\n"
    "\n"
    "int main(int argc, char **argv) {\n"
    "    printf(\"Hello from ID3!\\n\");\n"
    "    return 0;\n"
    "}\n";

// The Examples menu: two programs to start from
static const char* example_terminal =
    "// Hello world in the terminal: Build > Compile & Run opens it in a\n"
    "// terminal of its own, which stays open to read what it wrote.\n"
    "#include <stdio.h>\n"
    "\n"
    "int main(int argc, char **argv) {\n"
    "    printf(\"Hello world!\\n\");\n"
    "    return 0;\n"
    "}\n";

static const char* example_window =
    "// Hello world in a window: a label and, under it, a button that\n"
    "// closes the app. ID3 sees the gui_ functions and compiles it as an\n"
    "// app with a window (tcc -gui).\n"
    "#include <stdio.h>\n"
    "#include <stdlib.h>\n"
    "\n"
    "// what the button does when it is clicked\n"
    "void on_close(void) {\n"
    "    exit(0);\n"
    "}\n"
    "\n"
    "int main(void) {\n"
    "    gui_set_window_size(240, 120);\n"
    "    while (1) {\n"
    "        gui_poll_events();              // mouse and keys\n"
    "        gui_clear();                    // the window is described again at every frame\n"
    "        gui_text_bold(ANCHOR_TC, 0, 20, \"Hello world!\", 0xFF000000);\n"
    "        gui_action_button(ANCHOR_BC, 0, 12, 120, 25, BUTTON_DEFAULT, 0xFF000000,\n"
    "                          \"Close\", on_close);\n"
    "        gui_yield();                    // the frame to the desktop, then wait\n"
    "    }\n"
    "}\n";

static char suggested[64] = "/program.c";       // Save as starts from it

static void out_add(const char* s) { gui_textarea_append(OUT, s); }   // the messages' pane

// ---------------------------------------------------------------- the file
static int modified(void) {
    char* t = text_now();
    int m = !t || strcmp(t, saved ? saved : "") != 0;    // nothing saved yet: an empty text
    free(t);
    return m;
}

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
    strcpy(p, file_name[0] ? file_name : suggested);
    if (!gui_file_save("Save as", p, sizeof(p))) return 0;
    if (!write_file(p)) return 0;
    strcpy(file_name, p);
    return 1;
}

static int save(void) {
    if (!file_name[0]) return save_as();
    return write_file(file_name);
}

static int can_leave(void) {
    if (!modified()) return 1;
    if (!gui_ask("ID3", "The program has unsaved changes. Save them?")) return 1;
    return save();
}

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
    gui_textarea_set(CODE, data);           // the library converts to Latin-9
    free(data);
    mark_saved();
    strcpy(file_name, p);
    gui_textarea_set(OUT, "");
}

// An example in place of the text, as a new untitled program
static void use_example(const char* code, const char* name) {
    if (!can_leave()) return;
    gui_textarea_set(CODE, code);
    mark_saved();
    file_name[0] = '\0';
    strcpy(suggested, name);
    gui_textarea_set(OUT, "");
    out_add("Example ready: Build > Compile & Run asks where to save it, then runs it.\n");
}
void cmd_example_terminal(void) { use_example(example_terminal, "/hello.c"); }
void cmd_example_window(void)   { use_example(example_window, "/hello_window.c"); }

void cmd_new(void) {
    if (!can_leave()) return;
    gui_textarea_set(CODE, new_program);
    mark_saved();
    file_name[0] = '\0';
    strcpy(suggested, "/program.c");
    gui_textarea_set(OUT, "");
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

// ---------------------------------------------------------------- building
static int build_pid = -1;                 // tcc while it runs
static int build_fd = -1;                  // its output
static int run_after = 0;                  // Compile & Run: run if it worked
static char program[260];                  // FILE.edxi
static int program_gui = 0;

// A program that calls gui_ functions is an app with a window
static int uses_gui(void) {
    char* t = text_now();
    int g = t && strstr(t, "gui_") != 0;
    free(t);
    return g;
}

// FILE.c -> FILE.edxi (any other name: FILE + .edxi)
static void program_path(void) {
    strcpy(program, file_name);
    char* dot = strrchr(program, '.');
    char* slash = strrchr(program, '/');
    if (dot && (!slash || dot > slash)) *dot = '\0';
    strcat(program, ".edxi");
}


static void run_program(void) {
    char cmd[300];
    if (program_gui) {
        if (launch_app(program) < 0) out_add("Cannot start the program.\n");
    } else {
        // a terminal of its own, which stays open when the program ends
        snprintf(cmd, sizeof(cmd), "terminal %s", program);
        if (launch_app_args("/system/sys_apps/terminal.edxi", cmd) < 0) out_add("Cannot start the terminal.\n");
    }
}

static void start_build(int then_run) {
    if (build_pid >= 0) return;                         // already compiling
    if (!save()) return;
    program_path();
    program_gui = uses_gui();                           // a window app?
    int p[2];
    if (pipe(p) != 0) { gui_message("Error", "Cannot start tcc (no pipe)."); return; }
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "tcc %s\"%s\" -o \"%s\"", program_gui ? "-gui " : "", file_name, program);
    gui_textarea_set(OUT, "");
    out_add(cmd);
    out_add("\n");
    build_pid = spawn(TCC, cmd, -1, p[1], p[1]);
    close(p[1]);                                        // the child keeps its own copy
    if (build_pid < 0) {
        close(p[0]);
        out_add("Cannot start tcc: is it installed (" TCC ")?\n");
        return;
    }
    build_fd = p[0];
    run_after = then_run;
}

// At every frame: what tcc wrote, and whether it ended
static void poll_build(void) {
    if (build_pid < 0) return;
    char buf[257];
    int n;
    while ((n = fd_poll(build_fd)) > 0) {
        int r = read(build_fd, buf, n > 256 ? 256 : n);
        if (r <= 0) break;
        buf[r] = '\0';
        out_add(buf);
    }
    if (n < 0) {                                        // the pipe's end: tcc ended
        int status = 0;
        waitpid(build_pid, &status);
        close(build_fd);
        build_pid = build_fd = -1;
        if (status == 0) {
            out_add(program_gui ? "Done: a window app.\n" : "Done: a terminal program.\n");
            if (run_after) run_program();
        } else {
            out_add("Not compiled: see the messages above.\n");
        }
        run_after = 0;
    }
}

void cmd_compile(void)     { start_build(0); }
void cmd_compile_run(void) { start_build(1); }
void cmd_run(void) {
    if (!file_name[0]) { gui_message("ID3", "Save and compile the program first."); return; }
    program_path();
    int type; uint32_t size;
    if (file_stat(program, &type, &size) != 0) { gui_message("ID3", "Compile the program first."); return; }
    program_gui = uses_gui();
    run_program();
}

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
static menu_item_t examples_menu[] = {
    { "Hello world (terminal)", cmd_example_terminal },
    { "Hello world (window)",   cmd_example_window },
};
static menu_item_t build_menu[] = {
    { "Compile",       cmd_compile },
    { "Run",           cmd_run },
    { "Compile & Run", cmd_compile_run },
};

static volatile int asked_to_quit = 0;
static void on_quit_signal(int sig) { asked_to_quit = sig; }

static char start_file[256] = "";
static int first = 1;

int main(int argc, char** argv) {
    if (argc > 1) strncpy(start_file, argv[1], sizeof(start_file) - 1);
    gui_set_window_size(640, 480);
    gui_set_window_min_size(320, 260);
    signal(SIGINT, on_quit_signal);
    signal(SIGTERM, on_quit_signal);
    signal(SIGHUP, on_quit_signal);

    while (1) {
        gui_poll_events();
        if (asked_to_quit) { asked_to_quit = 0; cmd_quit(); }
        poll_build();
        gui_set_context(main_win);
        gui_clear();
        gui_menu("File", file_menu, 5);
        gui_menu("Build", build_menu, 3);
        gui_menu("Examples", examples_menu, 2);
        view_menu[0].label = hscroll_on ? "Horizontal scrollbar: On" : "Horizontal scrollbar: Off";
        gui_menu("View", view_menu, 1);

        // Both panes fill the window (anchored bottom-right, as in note,
        // so the window can still shrink): the code on top, the messages
        // under it
        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int w = (ww - 8) - 2 * MARGIN;
        int h = (wh - 34) - 2 * MARGIN - GAP - OUT_H;
        if (w < 40) w = 40;
        if (h < 40) h = 40;
        gui_textarea(ANCHOR_BR, MARGIN, MARGIN + OUT_H + GAP, w, h, 0xFFFFFFFF, CODE, TEXTAREA_CODE | (hscroll_on ? TEXTAREA_HSCROLL : 0));
        gui_textarea(ANCHOR_BR, MARGIN, MARGIN, w, OUT_H, 0xFFF4F4F4, OUT, TEXTAREA_READONLY);

        if (first) {                    // the text areas exist now
            first = 0;
            if (start_file[0]) load_path(start_file);
            else { gui_textarea_set(CODE, new_program); mark_saved(); }
        }
        gui_yield();
    }
}
