// Third-Millennium Operating System - The terminal (terminal.edxi)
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

// Built by ./build_apps.sh, then
// e2cp terminal.edxi disk.img:/system/sys_apps/terminal.edxi
//
// THE TERMINAL, AS ON LINUX: a window and nothing more. It knows no
// command: it starts the shell (/system/sys_apps/shell.edxi) connected
// through two pipes, one for its input and one for its output (errors
// included). It shows what the shell and its programs write; it collects
// the keys, shows them while they are typed (the "echo") and on Enter sends
// the whole line to the shell: the "line discipline" a tty does on Linux.
//
// The terminal starts a session (setsid): everything started from it
// belongs to it, and when the terminal closes the kernel sends the whole
// session SIGHUP (the hangup), so an app opened from a closed terminal does
// not live on unless it chooses to. Ctrl+C sends SIGINT to the foreground
// command, Ctrl+Z SIGTSTP (it stops; the shell's fg and bg continue it):
// session_signal, the shell says which group is in the foreground.
//
// Text arrives in UTF-8, as files and programs write it; it is shown in
// Latin-9, the system's internal encoding and the font's (accented letters,
// the euro, symbols like the degree or the pound). A character beyond
// Latin-9 shows as the nearest one (typographic quotes and dashes) or as
// "?" (antem_libc/latin9.h). A byte that is not UTF-8 (a program writing
// Latin-9) shows as it is.
//
// Of the ANSI sequences ESC [ ... letter it understands "2J" (clear the
// screen), "m" (colours: 0 reset, 1 bright, 22 normal, 30-37 and 90-97 the
// text colour, 39 the default) and "z", ours: a new line if the current
// one is not empty (the shell sends it before the prompt). Others are
// skipped.
//
// "terminal --console" is the console: no window, it takes the whole screen
// (like the desktop) and reads raw keys. It is what remains without the
// desktop, like Linux's consoles. The desktop command takes the screen from
// it (like startx); when the desktop exits the screen comes back here
// (DISPLAY_BACK) and the console draws itself again.
//
// "terminal PROGRAM [ARGUMENTS]" runs that program instead of the shell:
// this is how the desktop opens terminal apps (like app.edxi) in a window
// of their own, like "xterm -e" on Linux. When the program ends the window
// stays open, to read what it wrote, until a key is pressed.

#include "gfx.h"
#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/unistd.h"
#include "antem_libc/string.h"
#include "antem_libc/signal.h"
#include "antem_libc/latin9.h"

#define SHELL       "/system/sys_apps/shell.edxi"
#define ROWS        300           // lines kept in memory
#define COLS        512           // characters per line (then it wraps by itself)
#define ROW_H       14            // as the kernel's old terminal
#define CHAR_W      8
#define MARGIN      10
#define SB_W        20            // scrollbar
#define GREEN       0xFF00FF00
#define BLACK       0xFF000000

// The colours: 0 is the terminal's own green, 1-8 the ANSI colours 30-37,
// 9-16 their bright versions (90-97, or 30-37 after "1")
static const uint32_t palette[17] = {
    GREEN,
    0xFF4D4D4D, 0xFFCD3131, 0xFF0DBC79, 0xFFE5E510, 0xFF2472C8, 0xFFBC3FBC, 0xFF11A8CD, 0xFFE5E5E5,
    0xFF808080, 0xFFF14C4C, 0xFF23D18B, 0xFFF5F543, 0xFF3B8EEA, 0xFFD670D6, 0xFF29B8DB, 0xFFFFFFFF,
};

static int surf, de;
static uint32_t surf_at, surf_bytes;   // where the surface is and how big (it may move)
static int console = 0;                   // 1: the whole screen (terminal --console)
static int canvas_w = 640, canvas_h = 400;   // the inside of the window

// The text: logical lines in a ring, with a colour for every character.
// last() is the one being written.
static char lines[ROWS][COLS + 1];
static unsigned char tints[ROWS][COLS + 1];
static int first = 0, count = 1;          // the ring: first line and how many
static int scroll = 0;                    // visual lines above the bottom (Page up/down)
static unsigned char tint = 0;            // the colour of what arrives now
static int base_tint = 0, bright = 0;
// The scrollbar as it was last drawn: the mouse needs it
static int sb_max = 0, sb_th = 0;         // largest scroll, thumb height
static int sb_ty = 0;                     // top of the thumb
static int sb_held = 0;                   // the thumb is being dragged
static int sb_off = 0;                    // where it was taken, from its top

// The line the user is typing, not yet sent to the shell
static char input[256];
static int input_len = 0;
static int ctrl = 0;
static int focused = 0;                   // the window is in front
static int with_shell = 1;                // 0: "terminal PROGRAM"

static int ring(int i) { return (first + i) % ROWS; }
static char* line(int i) { return lines[ring(i)]; }
static char* last(void) { return line(count - 1); }

static void new_line(void) {
    if (count < ROWS) count++;
    else first = (first + 1) % ROWS;      // the oldest goes
    last()[0] = '\0';
}

static void clear_all(void) {
    first = 0;
    count = 1;
    lines[0][0] = '\0';
    scroll = 0;
}

static void add(char c, unsigned char t) {
    char* r = last();
    int n = strlen(r);
    if (n >= COLS) { new_line(); r = last(); n = 0; }
    r[n] = c;
    r[n + 1] = '\0';
    tints[ring(count - 1)][n] = t;
}

static void add_text(const char* s, unsigned char t) { while (*s) add(*s++, t); }

// "ESC [ ... m": the colour of what follows
static void set_colours(const char* par) {
    const char* p = par;
    do {
        int n = 0;
        while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
        if (n == 0) { base_tint = 0; bright = 0; }
        else if (n == 1) bright = 1;
        else if (n == 22) bright = 0;
        else if (n >= 30 && n <= 37) base_tint = n - 30 + 1;
        else if (n == 39) base_tint = 0;
        else if (n >= 90 && n <= 97) base_tint = n - 90 + 9;
        if (*p == ';') p++;
        else break;
    } while (1);
    tint = (unsigned char)((base_tint >= 1 && base_tint <= 8 && bright) ? base_tint + 8 : base_tint);
}

// What arrives from the shell and its programs
static int esc = 0;                       // 1 after ESC, 2 inside "ESC ["
static char esc_par[24];
static int esc_len = 0;

// UTF-8: a character of several bytes, being put together
static int utf_left = 0;
static unsigned int utf_cp = 0;

// A whole character (a Unicode code point) as one Latin-9 byte
static char to_latin9(unsigned int cp) {
    unsigned char c = latin9_from_unicode(cp);
    return c ? (char)c : '?';
}

static void receive(const char* buf, int n) {
    for (int i = 0; i < n; i++) {
        char c = buf[i];
        unsigned char u = (unsigned char)c;
        // UTF-8: a lead byte says how many continuation bytes follow
        if (utf_left) {
            if ((u & 0xC0) == 0x80) {
                utf_cp = (utf_cp << 6) | (u & 0x3F);
                if (--utf_left == 0) add(to_latin9(utf_cp), tint);
                continue;
            }
            utf_left = 0;                     // broken: what we had is lost
            add('?', tint);
        }
        if (u >= 0xC2 && u <= 0xDF) { utf_left = 1; utf_cp = u & 0x1F; continue; }
        if (u >= 0xE0 && u <= 0xEF) { utf_left = 2; utf_cp = u & 0x0F; continue; }
        if (u >= 0xF0 && u <= 0xF4) { utf_left = 3; utf_cp = u & 0x07; continue; }
        if (esc == 1) { esc = (c == '[') ? 2 : 0; esc_len = 0; continue; }
        if (esc == 2) {
            if ((c >= '0' && c <= '9') || c == ';') {
                if (esc_len < (int)sizeof(esc_par) - 1) esc_par[esc_len++] = c;
                continue;
            }
            esc_par[esc_len] = '\0';
            if (c == 'J' && esc_par[0] == '2') clear_all();
            else if (c == 'z' && last()[0]) new_line();
            else if (c == 'm') set_colours(esc_par);
            esc = 0;
            continue;
        }
        if (c == 27) { esc = 1; continue; }
        if (c == '\n') { new_line(); continue; }
        if (c == '\r') continue;
        if (c == '\b') { char* r = last(); int k = strlen(r); if (k) r[k - 1] = '\0'; continue; }
        if (c == '\t') { do add(' ', tint); while (strlen(last()) % 4); continue; }
        if (u >= 32 && (u < 127 || u >= 160)) add(c, tint);   // a Latin-9 byte as it is
    }
    scroll = 0;                           // text arrives: back to the bottom
}

// ----------------------------------------------------------------------------
// DRAWING
// Logical lines wrap at the window's width; the visual lines are counted to
// know where to start.
// ----------------------------------------------------------------------------
static int visible_cols(void) {
    int c = (canvas_w - 2 * MARGIN - SB_W) / CHAR_W;
    return c < 10 ? 10 : c;
}

// How many visual lines a text n long takes
static int visual_lines(int n, int cols) { return n == 0 ? 1 : (n + cols - 1) / cols; }

// Characters a..b of a line, in runs of the same colour
static void draw_piece(const char* t, const unsigned char* tc, int a, int b, int y) {
    char run[COLS + 1];
    int j = a;
    while (j < b) {
        unsigned char k = tc[j];
        int m = 0, x = MARGIN + (j - a) * CHAR_W;
        while (j < b && tc[j] == k) run[m++] = t[j++];
        run[m] = '\0';
        draw_string(run, x, y, palette[k <= 16 ? k : 0], 1);
    }
}

static void draw(void) {
    if (!console) {
        // The surface as big as the window (it may move: see surface_resize);
        // gfx.c draws into it, rows as long as the window is wide
        uint32_t a = surface_resize(surf, canvas_w, canvas_h);
        if (a) { surf_at = a; surface_where(surf, &surf_bytes); }
        int rows = (int)((surf_bytes - 4096) / ((uint32_t)canvas_w * 4));
        if (canvas_h > rows) canvas_h = rows;
        backbuffer = SURF_PX(surf_at);
        fb_width = canvas_w;
        fb_height = canvas_h;
    }
    draw_rect(0, 0, canvas_w, canvas_h, BLACK);

    int cols = visible_cols();
    int visible = (canvas_h - 2 * MARGIN) / ROW_H;

    // The last line is shown with what is being typed after it
    static char tail[COLS + 256 + 1];
    static unsigned char tail_tc[COLS + 256 + 1];
    int k = 0;
    const unsigned char* ltc = tints[ring(count - 1)];
    for (char* p = last(); *p && k < COLS; p++, k++) { tail[k] = *p; tail_tc[k] = ltc[k]; }
    for (int i = 0; i < input_len; i++, k++) { tail[k] = input[i]; tail_tc[k] = 0; }
    tail[k] = '\0';

    int total = 0;
    for (int i = 0; i < count - 1; i++) total += visual_lines(strlen(line(i)), cols);
    total += visual_lines(k + 1, cols);                 // +1: the cursor

    int max_scroll = total - visible;
    if (max_scroll < 0) max_scroll = 0;
    if (scroll > max_scroll) scroll = max_scroll;
    int skip = total - visible - scroll;                // visual lines above the top
    if (skip < 0) skip = 0;

    int y = MARGIN, seen = 0;
    for (int i = 0; i < count && y + ROW_H <= canvas_h - MARGIN; i++) {
        int is_last = (i == count - 1);
        const char* t = is_last ? tail : line(i);
        const unsigned char* tc = is_last ? tail_tc : tints[ring(i)];
        int n = strlen(t);
        int parts = visual_lines(n + is_last, cols);
        for (int p = 0; p < parts; p++, seen++) {
            if (seen < skip) continue;
            if (y + ROW_H > canvas_h - MARGIN) break;
            int a = p * cols, b = a + cols;
            if (b > n) b = n;
            draw_piece(t, tc, a, b, y);
            // The cursor: a block after the last character written
            if (is_last && n >= a && n < a + cols && focused)
                draw_rect(MARGIN + (n - a) * CHAR_W, y + 1, CHAR_W, ROW_H - 2, GREEN);
            y += ROW_H;
        }
    }

    // The console has no frame and no mouse: no scrollbar, Page up and down
    // scroll, and the drawing goes to the screen at once
    if (console) { swap_buffers(); return; }

    int sb_x = canvas_w - SB_W - 2, sb_h = canvas_h - 4;
    draw_scroll_track(sb_x, 2, SB_W, sb_h, 0);
    sb_max = max_scroll;
    if (max_scroll > 0) {
        int th = sb_h * visible / total;
        if (th < 15) th = 15;
        sb_th = th;
        int ty = 2 + (sb_h - th) * (max_scroll - scroll) / max_scroll;
        sb_ty = ty;
        draw_glass_scroll_thumb(sb_x, ty, SB_W, th, 1, 0);
    }

    surface_header_t* h = SURF_HD(surf_at);
    h->stride = canvas_w;
    h->w = canvas_w;
    h->h = canvas_h;
    h->min_w = 300;
    h->min_h = 160;
    h->version++;
    h->magic = SURF_MAGIC;

    msg_t m;
    m.type = WIN_SHOW;
    m.data[0] = (uint32_t)surf;
    msg_send(de, &m);
}

// ----------------------------------------------------------------------------
// KEYS. The kernel turns each key into a character with the keyboard layout
// in use (keymap.c); the scan code is still there for Ctrl and the pages.
// ----------------------------------------------------------------------------
// The mouse on the canvas. The thumb can be taken anywhere and follows the
// pointer, held where it was taken, while the button stays down (even
// outside the bar). Pressing on the track outside the thumb makes the thumb
// jump there by its centre, then follow the same way. 1 if the view moved.
static int mouse(int x, int y, int down) {
    if (!down) { sb_held = 0; return 0; }
    if (!sb_held) {
        if (x < canvas_w - SB_W - 2 || sb_max <= 0) return 0;
        sb_held = 1;
        sb_off = (y >= sb_ty && y < sb_ty + sb_th) ? y - sb_ty : sb_th / 2;
    }
    int travel = (canvas_h - 4) - sb_th;  // where the thumb's top can be
    if (sb_max <= 0 || travel <= 0) return 0;
    int top = y - 2 - sb_off;
    if (top < 0) top = 0;
    if (top > travel) top = travel;
    int before = scroll;
    scroll = sb_max - (top * sb_max + travel / 2) / travel;
    return scroll != before;
}

// Ctrl+C (SIGINT) and Ctrl+Z (SIGTSTP): the line typed so far is dropped
// and the foreground command gets the signal. If nothing was running (the
// shell waits for a line) the shell gets an empty line, so it shows a fresh
// prompt, as bash does.
static void interrupt(int to_prog, int sig, const char* shown) {
    input[input_len] = '\0';              // the line is kept without its end
    add_text(input, 0);
    add_text(shown, 0);
    new_line();
    input_len = 0;
    if (session_signal(sig) == 0 && with_shell) write(to_prog, "\n", 1);
}

// A key pressed: its scan code and its character (Latin-9, 0 for keys that
// write nothing). to_prog is the pipe into the shell's (or program's) input.
static void key(int sc, int ch, int to_prog) {
    if (sc == 0x1D) { ctrl = 1; return; }
    if (sc == 0x9D) { ctrl = 0; return; }
    if (sc >= 128) return;
    if (sc == 0x49) { scroll += 5; return; }             // Page up
    if (sc == 0x51) { scroll -= 5; if (scroll < 0) scroll = 0; return; }   // Page down

    unsigned char c = (unsigned char)ch;
    if (!c) return;
    scroll = 0;
    if (ctrl) {
        if (c == 'c' || c == 'C') interrupt(to_prog, SIGINT, "^C");
        // A program run without the shell has nobody to continue it
        else if ((c == 'z' || c == 'Z') && with_shell) interrupt(to_prog, SIGTSTP, "^Z");
        return;                           // other Ctrl keys do nothing yet
    }
    if (c == '\b') { if (input_len) input_len--; return; }
    if (c == '\n') {
        // The line goes to the program in UTF-8, as files and other systems
        // write text; it stays on the screen (the echo) in Latin-9
        static char line[sizeof(input) * 3 + 2];
        int n = 0;
        for (int i = 0; i < input_len; i++) {
            add(input[i], 0);
            n += latin9_to_utf8((unsigned char)input[i], line + n);
        }
        new_line();
        line[n++] = '\n';
        write(to_prog, line, n);
        input_len = 0;
        return;
    }
    if (((c >= 32 && c <= 126) || c >= 160) && input_len < (int)sizeof(input) - 2) input[input_len++] = (char)c;
}

// Starts prog with the command line cmd, connected through two pipes: *to
// writes its input, *from reads its output (errors included). Returns the
// pid, -1 if it does not start (and says so on the screen).
static int start(const char* prog, const char* cmd, int* to, int* from) {
    int a[2], b[2];
    *to = *from = -1;
    if (pipe(a) < 0) return -1;
    if (pipe(b) < 0) { close(a[0]); close(a[1]); return -1; }
    int pid = spawn(prog, cmd, a[0], b[1], b[1]);
    close(a[0]);                          // the child's ends: it keeps them
    close(b[1]);
    *to = a[1];
    *from = b[0];
    if (pid < 0) {
        add_text("Cannot find ", 0);
        add_text(prog, 0);
        new_line();
    }
    return pid;
}

// The screen came back to the console, or changed size (settings): it is
// taken again, so the kernel maps the framebuffer again and tells the size
// of now, and the buffers are made again if it changed
static void console_screen(void) {
    display_info_t d;
    if (display_take_console(&d) != 0) return;
    fb = d.fb;
    fb_pitch = d.pitch / 4;
    if (d.width != fb_width || d.height != fb_height) {
        fb_width = d.width;
        fb_height = d.height;
        free(backbuffer);
        free(shadow_buffer);
        backbuffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
        shadow_buffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
        canvas_w = fb_width;
        canvas_h = fb_height;
    }
    shadow_ready = 0;
}

// The console: the whole screen, raw keys, the shell inside. It never
// closes: if the shell exits another one starts, like Linux's login.
static int console_main(void) {
    display_info_t d;
    if (display_take_console(&d) != 0) return 1;
    console = 1;
    focused = 1;                          // the cursor always shows
    // As the desktop: gfx.c draws into a buffer as large as the screen and
    // swap_buffers copies to the screen only the parts that changed
    fb = d.fb;
    fb_width = d.width;
    fb_height = d.height;
    fb_pitch = d.pitch / 4;               // the screen's rows, in pixels
    backbuffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_buffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_ready = 0;
    cursor_drawn_x = -1;                  // no arrow
    canvas_w = fb_width;
    canvas_h = fb_height;

    // The first shell is a login shell: it runs /system/profile (which
    // starts the desktop). The ones after an exit are not, or the desktop
    // would start again by itself.
    int to, from;
    int shell = start(SHELL, "shell -l", &to, &from);
    // At boot the console keeps quiet: the boot screen stays ("Preparing
    // the desktop...") while the profile starts the desktop, which takes
    // the screen and shows it only when it is ready. The console shows
    // itself if a key is pressed, or if nobody takes the screen within
    // QUIET_TICKS (a profile without the desktop). What the shell writes
    // meanwhile is kept and shows then.
    #define QUIET_TICKS 300
    int quiet = 1;
    uint32_t quiet_end = get_ticks() + QUIET_TICKS;

    input_event_t ev[32];
    char buf[512];
    int hidden = 0;                       // the desktop has the screen
    while (1) {
        int dirty = 0;
        // Wait for a key or for output from the shell, as the window does.
        // Without the screen, wait for it to come back (a message), still
        // reading the shell: the text shows when it is back.
        if (shell >= 0) fd_poll(from);
        msg_t m;
        if (hidden) {
            if (msg_receive(&m, 50)) do {
                if (m.from == 0 && m.type == DISPLAY_BACK) {
                    hidden = 0;
                    console_screen();     // the desktop drew on the screen, and
                    dirty = 1;            // may have changed its size meanwhile
                }
            } while (msg_receive(&m, 0));
        } else {
            int n = input_wait(ev, 32, 50);
            if (n < 0) { hidden = 1; quiet = 0; }   // the screen went to the desktop
            for (int i = 0; i < n; i++)
                if (ev[i].type == INPUT_KEY) { key(ev[i].scancode, ev[i].ch, to); dirty = 1; quiet = 0; }
            if (quiet && !hidden && (int32_t)(get_ticks() - quiet_end) >= 0) { quiet = 0; dirty = 1; }
            // A message wakes whoever has the screen too: none is needed
            // here, but it must leave the mailbox
            while (msg_receive(&m, 0)) {
                if (m.from == 0 && (m.type == DISPLAY_BACK || m.type == SCREEN_CHANGED)) {
                    console_screen();
                    dirty = 1;
                }
            }
        }

        int n = 0;
        while (shell >= 0 && (n = fd_poll(from)) > 0) {
            int got = read(from, buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf));
            if (got <= 0) break;
            receive(buf, got);
            dirty = 1;
        }
        if (shell >= 0 && n < 0) {
            // The shell exited: collect it and start another
            waitpid(shell, 0);
            close(to);
            close(from);
            if (last()[0]) new_line();
            receive("\n", 1);
            shell = start(SHELL, "shell", &to, &from);
            dirty = 1;
        }
        if (dirty && !hidden && !quiet) draw();
    }
}

int main(int argc, char** argv) {
    setsid();                             // what starts from here ends with us
    if (argc >= 2 && strcmp(argv[1], "--console") == 0) return console_main();
    de = desktop_pid();
    if (de == 0) return 1;                // the desktop is needed, as an app
    surf = surface_create(canvas_w, canvas_h, &surf_at);
    if (surf < 0 || !surf_at) return 1;
    surface_where(surf, &surf_bytes);

    fb_width = canvas_w;                  // gfx.c draws into the surface (see draw)
    fb_height = canvas_h;
    char theme[64];
    theme_get(theme);                     // the current theme, chosen by the kernel
    theme_load(theme);

    // The program to run: the shell, or the one asked for. Its command line
    // starts with the name without folder or ".edxi" (argv[0]).
    const char* prog = SHELL;
    static char cmd[256];
    strcpy(cmd, "shell");
    if (argc >= 2) {
        with_shell = 0;
        prog = argv[1];
        const char* name = prog;
        for (const char* q = prog; *q; q++) if (*q == '/') name = q + 1;
        int k = 0;
        while (name[k] && k < 63 && strcmp(name + k, ".edxi") != 0) { cmd[k] = name[k]; k++; }
        cmd[k] = '\0';
        for (int i = 2; i < argc && strlen(cmd) + strlen(argv[i]) < sizeof(cmd) - 2; i++) {
            strcat(cmd, " ");
            strcat(cmd, argv[i]);
        }
    }

    surface_header_t* h = SURF_HD(surf_at);
    // The title: "Terminal", or the name of the program running in it
    const char* t = (argc >= 2) ? cmd : "Terminal";
    for (int i = 0; t[i] && t[i] != ' ' && i < 31; i++) h->title[i] = t[i];

    // The program: we write its input into to_prog and read its output
    // from from_prog
    int to_prog, from_prog;
    int child = start(prog, cmd, &to_prog, &from_prog);
    // A program run directly is the foreground group itself (Ctrl+C ends
    // it); the shell manages its own groups
    if (!with_shell && child > 0) { setpgid(child, child); tcsetpgrp(child); }
    int finished = 0;                     // the program (not the shell) ended

    draw();
    char buf[512];
    while (1) {
        msg_t m;
        int dirty = 0;
        // Wait for a key or for output from the shell (fd_poll makes the
        // pipe wake us); every half second anyway, to be safe
        if (!finished) fd_poll(from_prog);   // once the program ended the pipe is closed
        if (msg_receive(&m, 50)) {
            do {
                if (m.from != de || (int)m.data[0] != surf) continue;
                if (m.type == WIN_KEY) {
                    // Program ended: a key (pressed, not released) closes
                    if (finished && !(m.data[1] & 0x80) && m.data[1] != 0x2A && m.data[1] != 0x36 && m.data[1] != 0x1D)
                        return 0;
                    if (!finished) { key((int)m.data[1], (int)m.data[2], to_prog); dirty = 1; }
                }
                else if (m.type == WIN_MOUSE) {
                    if (mouse((int)m.data[1], (int)m.data[2], (int)(m.data[3] & 1))) dirty = 1;
                }
                else if (m.type == WIN_FOCUS) { focused = (int)m.data[1]; if (!focused) ctrl = 0; dirty = 1; }
                else if (m.type == WIN_THEME) {
                    char th[64];                // the theme changed: load it again
                    theme_get(th);
                    theme_load(th);
                    dirty = 1;
                }
                else if (m.type == WIN_RESIZE) {
                    canvas_w = (int)m.data[1] - 2;   // from the frame to the canvas
                    canvas_h = (int)m.data[2] - 33;
                    if (canvas_w < 1) canvas_w = 1;
                    if (canvas_h < 1) canvas_h = 1;
                    dirty = 1;
                }
                else if (m.type == WIN_CLOSE) {
                    // We exit: the kernel sends SIGHUP to our session, the
                    // shell and whatever it started
                    return 0;
                }
            } while (msg_receive(&m, 0));
        }
        // The output of the shell and its programs
        int n = 0;
        while (!finished && (n = fd_poll(from_prog)) > 0) {
            int got = read(from_prog, buf, n < (int)sizeof(buf) ? n : (int)sizeof(buf));
            if (got <= 0) break;
            receive(buf, got);
            dirty = 1;
        }
        if (n < 0 && !finished) {
            if (with_shell) return 0;            // the shell exited: close
            // The program exited: collect it, the window stays. The exit code
            // is not shown: old apps have "void main" and their code is
            // whatever was left in eax.
            int code = 0;
            if (child > 0) waitpid(child, &code);
            if (last()[0]) new_line();
            tint = 0; base_tint = bright = 0;
            receive("[Done. Press a key to close]", 28);
            finished = 1;
            dirty = 1;
        }
        if (dirty) draw();
    }
}
