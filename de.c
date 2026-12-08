// Third-Millennium Operating System - Il desktop come app (de.edxi)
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

// COMPILAZIONE: ./build_apps.sh (compila libreria, gfx.c per le app, le app
// e questo desktop), poi
// e2cp de.edxi disk.img:/system/de.edxi
// Si avvia con "de=app" sulla riga di comando (QEMU: -append "de=app").
//
// Tappa 3 del desktop fuori dal kernel. Il desktop del kernel resta intatto,
// come riserva: questo cresce accanto a lui, un pezzo alla volta, finche'
// non sa fare tutto e quello del kernel si puo' togliere. Le funzioni di
// disegno sono copiate dal kernel cosi' come sono (stessi nomi), togliendo
// solo cio' che ancora non c'e' qui: finestre, menu, mascotte.
//
// Oggi: tema, sfondo, barra in alto, taskbar con Main, Info e orologio,
// freccia del mouse, menu principale (elenco di /apps con ricerca, avvio,
// Exit). Ctrl+F12 chiude il desktop (e le sue app): lo schermo torna a chi
// l'aveva, la console se e' partito col comando desktop, altrimenti il
// desktop del kernel.

#include "gfx.h"
#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/unistd.h"
#include "antem_libc/string.h"
#include "antem_libc/image.h"
#include "antem_libc/svg.h"

// ============================================================================
// STATO
// ============================================================================
static int mouse_x, mouse_y;      // la freccia: ora e' del desktop, non del kernel
static int is_clicking;
static int is_rclicking;               // the right button, held
static rtc_time_t ora;

// Battiti dall'avvio, 100 al secondo (syscall 25)
static uint32_t ticks(void) {
    uint32_t t = 0;
    asm volatile ("int $0x80" : : "a"(25), "b"((unsigned int)&t) : "memory");
    return t;
}

// Taskbar: misura e altezza attuali, che inseguono quelle bersaglio (vedi
// de_anim_step). 5 = fluttuante, 0 = ancorata in basso.
static int taskbar_y_offset = 5, taskbar_target_offset = 5;
static int taskbar_w = 264, taskbar_target_w = 264;   // 220 + 2 * SHELF_PAD

#define TASKBAR_CONTENT_H 26     // altezza dei bottoni e degli altri elementi

// The taskbar is a marble shelf (marble.c, 26-11-2026): its top in
// perspective (SHELF_DEPTH rows, narrower at the back by SHELF_INSET on
// each side), then its front face. The things on it stand on the top,
// SHELF_SINK rows into it, and rise above the shelf. taskbar_y_offset is
// the gap under the shelf (5: it hangs on the wall; 0: at the bottom, when
// a maximized window is shown).
#define SHELF_DEPTH 20
#define SHELF_FACE  6
#define SHELF_INSET 12
#define SHELF_SINK  13
#define SHELF_SHADOW 22     // how far the shelf's shadow reaches beyond its ends
// Room left free at each end of the shelf, inside it (26-11-2026: the
// things on it stood near the edges)
#define SHELF_PAD   22
// What the taskbar takes from the bottom of the screen at the bottom
// (maximized windows end above it)
#define TASKBAR_BASE_H (TASKBAR_CONTENT_H - SHELF_SINK + SHELF_DEPTH + SHELF_FACE)

static int shelf_top(void)         { return fb_height - taskbar_y_offset - SHELF_FACE - SHELF_DEPTH; }
static int taskbar_content_y(void) { return shelf_top() + SHELF_SINK - TASKBAR_CONTENT_H; }

// THE LOGO in place of the Main button (26-11-2026): the system's logo
// (LOGO_PATH, the stained glass), twice as tall as the Info button, as
// wide as its shape. It is drawn once, with the image tool every app uses
// (image_render_file), cropped to what it covers, then copied at every
// frame. It stands on the shelf, sunk LOGO_SINK pixels into its top (its
// own shadow is part of the drawing). Without the file, the old Main
// button is drawn.
#define LOGO_PATH "/system/icons/third-millennium-logo.svg"
// The same logo drawn for small sizes (tools/logo_small.py: fewer, larger
// tiles, no grain): the full one turns to noise at dock size. Used first.
#define LOGO_SMALL_PATH "/system/icons/third-millennium-logo-small.svg"
#define LOGO_SINK 3
// The icons' height on the dock: dock_icon_size in system.conf (Settings >
// Dock), DOCK_ICON_DEFAULT (twice the Info button) without it
// (since 04-12-2026 the height in use: the chosen one, dock_cfg_h, or less
// when the dock would not fit the screen; see THE DOCK FITS THE SCREEN)
static int logo_target_h = DOCK_ICON_DEFAULT;
static int dock_cfg_h = DOCK_ICON_DEFAULT;   // the height chosen in Settings > Dock
static int fit_n = -1, fit_block = 1000;     // dock_autofit: apps counted, a height found too wide
static void dock_maximized_refit(void);   // THE DOCK FITS THE SCREEN
static uint32_t* logo_px = 0;
static int logo_w = 0, logo_h = 0;
static int logo_state = 0;              // 0 not tried, 1 ready, -1 not available
#define APP_ICON_PATH "/system/icons/app.svg"
#define APP_GAP   10                    // between two app icons on the dock
static uint32_t* appicon_px = 0;
static int appicon_w = 0, appicon_h = 0, appicon_state = 0;
static int appicon_ready(void);
// Each app's own icon, if it has one: /system/icons/apps/NAME/default.svg
// (NAME is the app's file without .edxi; the folder also holds the icons
// the app shows inside), drawn once and kept here; the others use the
// generic one
#define APP_ICONS_DIR "/system/icons/apps/"
#define APP_ICON_CACHE 16
typedef struct { char name[24]; uint32_t* px; int w, h, ok; } app_icon_t;
static app_icon_t app_icons[APP_ICON_CACHE];
static int app_icon_count = 0;
static void app_icons_forget(void);
static void icon_draw(const uint32_t* px, int w, int h, int x, int y, int dim);
static void icon_shadow_draw(const uint32_t* px, int w, int h, int x, int y);
static void icon_shadows_forget(void);
static void dock_tip(void);
static void logo_prepare(void);
static int main_button_hit(int mx, int my);
static int logo_ready(void) { if (!logo_state) logo_prepare(); return logo_state > 0; }

// THE CLOCK (01-12-2026): a glass clock as big as the dock's icons, three
// SVG layers from /system/icons/clock (tools/clock_icon.py): face.svg (case
// and dial) and glass.svg (the dome) drawn once, hands.svg drawn again at
// every second with the angles put in its rotate(HOUR/MINUTE/SECOND ...).
// Without the files, the old small square clock.
#define CLOCK_DIR "/system/icons/clock/"
static int clock_d(void) { return logo_ready() ? logo_h : 26; }
// Its left edge: at the right end of the shelf, as the old clock's right
static int clock_left(int tb_x, int tb_w) { return tb_x + tb_w - 7 - SHELF_PAD - clock_d(); }
static uint32_t *clk_face = 0, *clk_hands = 0, *clk_glass = 0;
static char* clk_text = 0;            // hands.svg, its angles still words
static int clk_state = 0;             // 0 not tried, 1 ready, -1 no files
static int clk_size = 0, clk_drawn = -1;   // its size, the second its hands show

static void clock_forget(void) {
    if (clk_face) free(clk_face);
    if (clk_hands) free(clk_hands);
    if (clk_glass) free(clk_glass);
    if (clk_text) free(clk_text);
    clk_face = clk_hands = clk_glass = 0;
    clk_text = 0;
    clk_state = 0;
    clk_drawn = -1;
}

// A whole text file, malloc'd and ended by 0 (0 if not there)
static char* read_text(const char* path) {
    int type;
    uint32_t size = 0;
    if (file_stat(path, &type, &size) != 0 || type != 0 || size == 0 || size > 256 * 1024) return 0;
    char* t = (char*)malloc(size + 1);
    if (!t) return 0;
    uint32_t got = 0;
    while (got < size) {
        int n = load_file_part(path, t + got, got, size - got, 0);
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    t[got] = '\0';
    return t;
}

static int clock_ready(void) {
    if (clk_state && clk_size == clock_d()) return clk_state > 0;
    clock_forget();
    clk_size = clock_d();
    int n = clk_size * clk_size;
    clk_state = -1;
    clk_face = (uint32_t*)malloc((size_t)n * 4);
    clk_hands = (uint32_t*)malloc((size_t)n * 4);
    clk_glass = (uint32_t*)malloc((size_t)n * 4);
    clk_text = read_text(CLOCK_DIR "hands.svg");
    if (!clk_face || !clk_hands || !clk_glass || !clk_text) return 0;
    memset(clk_face, 0, (size_t)n * 4);
    memset(clk_glass, 0, (size_t)n * 4);
    if (!svg_render_file(CLOCK_DIR "face.svg", (unsigned int*)clk_face, clk_size, clk_size) ||
        !svg_render_file(CLOCK_DIR "glass.svg", (unsigned int*)clk_glass, clk_size, clk_size)) return 0;
    clk_state = 1;
    return 1;
}

// The hands at h:m:s: hands.svg with the angles in place of HOUR, MINUTE,
// SECOND (the hour hand moves with the minutes, the minute hand with the
// seconds, as on a real clock), drawn into clk_hands
static void clock_hands(int h, int m, int sec) {
    const char* words[3] = { "HOUR", "MINUTE", "SECOND" };
    int tenths[3] = { ((h % 12) * 60 + m) * 5, (m * 60 + sec) * 1, sec * 60 };   // degrees x 10
    size_t len = strlen(clk_text);
    char* t = (char*)malloc(len + 64);
    if (!t) return;
    size_t o = 0;
    for (size_t i = 0; i < len; ) {
        int k = -1;
        for (int w = 0; w < 3 && k < 0; w++)
            if (!strncmp(clk_text + i, words[w], strlen(words[w]))) k = w;
        if (k < 0) { t[o++] = clk_text[i++]; continue; }
        int v = tenths[k];                    // "123.4"
        char num[16];
        int nn = 0;
        char rev[12];
        int r = 0, whole = v / 10;
        do { rev[r++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
        while (r) num[nn++] = rev[--r];
        num[nn++] = '.';
        num[nn++] = (char)('0' + v % 10);
        for (int q = 0; q < nn; q++) t[o++] = num[q];
        i += strlen(words[k]);
    }
    t[o] = '\0';
    memset(clk_hands, 0, (size_t)clk_size * clk_size * 4);
    svg_render(t, (unsigned int*)clk_hands, clk_size, clk_size);
    free(t);
}
static int logo_bottom(void) { return shelf_top() + SHELF_SINK + LOGO_SINK; }
// The width the Main button (or the logo) takes on the shelf
static int main_w(void) { return logo_ready() ? logo_w : 80; }

// What a maximized window leaves free at the bottom of the screen: the
// shelf at the bottom (a maximized window docks it: no gap) and, above its
// top, what stands on it up to the top of the tallest thing, the logo
// (whose size Settings > Dock chooses). The window's bottom edge stays
// above the logo's top.
static int dock_reserved_h(void) {
    int above = TASKBAR_CONTENT_H - SHELF_SINK;            // the buttons, the clock
    if (logo_ready() && logo_h - SHELF_SINK - LOGO_SINK > above) above = logo_h - SHELF_SINK - LOGO_SINK;
    return SHELF_DEPTH + SHELF_FACE + above;
}

// The dock's settings from system.conf: the icons' height. The logo is
// drawn again at the next frame.
// The icons are drawn again at logo_target_h at the next frame
static void dock_icons_forget(void) {
    if (logo_px) free(logo_px);
    logo_px = 0;
    logo_state = 0;
    if (appicon_px) free(appicon_px);
    appicon_px = 0;
    appicon_state = 0;
    app_icons_forget();
    clock_forget();                 // as big as the icons: made again
    icon_shadows_forget();          // they were keyed by the pixels just freed
}

static void dock_read_config(void) {
    char v[16];
    int h = DOCK_ICON_DEFAULT;
    if (config_get(CONFIG_SYSTEM, "dock_icon_size", v, sizeof(v))) h = atoi(v);
    if (h < DOCK_ICON_MIN) h = DOCK_ICON_MIN;
    if (h > DOCK_ICON_MAX) h = DOCK_ICON_MAX;
    dock_cfg_h = h;
    logo_target_h = h;              // the next frame makes it smaller if it does not fit
    fit_n = -1;                     // and tries every height again
    dock_icons_forget();
}

// Everything the taskbar draws (a few pixels of glow above the items, the
// logo above them)
static int taskbar_panel_top(void) {
    int t = taskbar_content_y() - 4;
    if (logo_state > 0 && logo_bottom() - logo_h - 2 < t) t = logo_bottom() - logo_h - 2;
    return t;
}
static int taskbar_panel_h(void)   { return fb_height - taskbar_panel_top(); }

// Does the box meet the clip rectangle? A frame redrawn piece by piece (see
// WHAT TO REDRAW) goes through the whole scene for each piece: what lies
// outside the piece is skipped here, a block at a time, instead of letting
// every primitive walk its pixels only to find them all outside
static int clip_meets(int x, int y, int w, int h) {
    return x < gfx_cx1 && x + w > gfx_cx0 && y < gfx_cy1 && y + h > gfx_cy0;
}

// ============================================================================
// BARRA IN ALTO (copiata dal kernel: draw_top_panel)
// ============================================================================
static void draw_top_panel(void) {
    uint32_t title_light = active_theme.titlebar_base;
    uint32_t title_dark  = active_theme.titlebar_lines;

    // A. Sfondo barra a tutta larghezza
    draw_rect(0, 0, fb_width, PANEL_BAR_H, title_light);

    // B. Linee decorative scure (stesso passo 6px della barra del titolo)
    for (int ly = 1; ly < PANEL_BAR_H; ly += 6) {
        int h = 4;
        if (ly + h > PANEL_BAR_H) h = PANEL_BAR_H - ly;
        if (h > 0) draw_rect(0, ly, fb_width, h, title_dark);
    }

    // C. Gradiente di luce (bianco che sfuma verso il basso)
    int cx0 = gfx_cx0 > 0 ? gfx_cx0 : 0, cx1 = gfx_cx1 < fb_width ? gfx_cx1 : fb_width;   // the clip
    for (int py = 0; py < PANEL_BAR_H; py++) {
        int white_mix = 30 - (py * 30 / PANEL_BAR_H);
        if (white_mix <= 0 || py < gfx_cy0 || py >= gfx_cy1) continue;
        uint32_t* row = &backbuffer[py * fb_width];
        for (int px = cx0; px < cx1; px++) {
            uint32_t cp = row[px];
            uint32_t r = (cp >> 16) & 0xFF, g = (cp >> 8) & 0xFF, b = cp & 0xFF;
            r += (255 - r) * white_mix / 100;
            g += (255 - g) * white_mix / 100;
            b += (255 - b) * white_mix / 100;
            row[px] = 0xFF000000 | (r << 16) | (g << 8) | b;
        }
    }

    // D. Ombra nera sfumata sotto la barra
    for (int i = 0; i < PANEL_SHADOW_H; i++) {
        int py = PANEL_BAR_H + i;
        if (py < 0 || py >= fb_height || py < gfx_cy0 || py >= gfx_cy1) continue;
        int f = (PANEL_SHADOW_H - i) * 100 / PANEL_SHADOW_H;
        int dark = 28 * f / 100 * f / 100;      // % di nero, caduta quadratica
        uint32_t* row = &backbuffer[py * fb_width];
        for (int px = cx0; px < cx1; px++) {
            uint32_t cp = row[px];
            uint32_t r = ((cp >> 16) & 0xFF) * (100 - dark) / 100;
            uint32_t g = ((cp >> 8) & 0xFF) * (100 - dark) / 100;
            uint32_t b = (cp & 0xFF) * (100 - dark) / 100;
            row[px] = 0xFF000000 | (r << 16) | (g << 8) | b;
        }
    }

    // Il nome del sistema o i menu della finestra in primo piano li scrive
    // draw_panel_menus, dopo
}

// ============================================================================
// TASKBAR (copiata dal kernel: draw_tech_marks e render_taskbar senza i
// pulsanti delle app, la mascotte e la memoria della barra)
// ============================================================================
static void draw_tech_marks(int fx0, int fy0, int fx1, int fy1, int ax, int ay) {
    const uint32_t ink = 0xFF000000;
    const int OVER_H = 6;    // sporgenza dei lati orizzontali
    const int OVER_V = 6;    // sporgenza dei lati verticali
    const int SUN_R  = 8;    // raggio da cui l'asse si stacca dal disco

    int fw = (fx1 - fx0) + 1;
    int fh = (fy1 - fy0) + 1;

    // Riquadro: ogni lato oltrepassa l'angolo, cosi' i tratti si incrociano
    draw_rect(fx0 - OVER_H, fy0, fw + OVER_H * 2, 1, ink);
    draw_rect(fx0 - OVER_H, fy1, fw + OVER_H * 2, 1, ink);
    draw_rect(fx0, fy0 - OVER_V, 1, fh + OVER_V * 2, ink);
    draw_rect(fx1, fy0 - OVER_V, 1, fh + OVER_V * 2, ink);

    // Asse di simmetria del logo: si interrompe sul disco invece di
    // attraversarlo, e sporge oltre il riquadro come una linea di riporto.
    int top_y = fy0 - OVER_V;
    int bot_y = fy1 + OVER_V;
    if (ay - SUN_R > top_y) draw_rect(ax, top_y, 1, (ay - SUN_R) - top_y, ink);
    if (bot_y > ay + SUN_R) draw_rect(ax, ay + SUN_R, 1, bot_y - (ay + SUN_R), ink);

    // Due riferimenti di quota che scendono dal lato inferiore
    draw_rect(fx0 + 9, fy1 + 2, 1, 3, ink);
    draw_rect(fx1 - 9, fy1 + 2, 1, 3, ink);
}

// The marble shelf (marble.c): its slab, made at the first frame
void marble_make(uint32_t* tex, int w, int h, uint32_t seed, int x0);
void marble_shelf(int x, int top, int w, int depth, int inset, int face, int gap, int spread,
                  const uint32_t* tex, int tw, int th);
void marble_contact_shadow(int cx, int y, int w, int strength);
void marble_light(int cx, int y, int w, uint32_t color);
// The marble slab, made once: as wide as the screen (at least 1024), so a
// shelf as wide as the screen never runs out of it; its middle is always
// the same marble, whatever the width (marble_make's x0). Made again when
// the screen grows wider than it.
#define SHELF_TEX_H 48
static uint32_t* shelf_tex = 0;
static int shelf_tex_w = 0;

// Definite piu' sotto, con le finestre
static void de_taskbar_layout(void);
static void de_taskbar_apps(int tb_y, int start_x, int start_w, int info_x);
static void draw_robots_box(void);                 // THE ROBOTS' BOX

static void render_taskbar(int mouse_x, int mouse_y, int is_clicking) {
    de_taskbar_layout();               // larghezza e ancoraggio, dalle finestre aperte
    int tb_y = taskbar_content_y();
    int tb_w = taskbar_w;
    int tb_x = (fb_width - tb_w) / 2;
    // (the tech marks of Main reach a few pixels above the items)
    if (!clip_meets(tb_x - SHELF_SHADOW, taskbar_panel_top() - 8, tb_w + 2 * SHELF_SHADOW, fb_height)) return;

    // The marble: made once, as wide as the screen (marble.c)
    if (shelf_tex && shelf_tex_w < fb_width) { free(shelf_tex); shelf_tex = 0; }
    if (!shelf_tex) {
        shelf_tex_w = fb_width > 1024 ? fb_width : 1024;
        shelf_tex = (uint32_t*)malloc((size_t)shelf_tex_w * SHELF_TEX_H * 4);
        if (shelf_tex) marble_make(shelf_tex, shelf_tex_w, SHELF_TEX_H, 1234, 512 - shelf_tex_w / 2);
    }
    if (shelf_tex) marble_shelf(tb_x, shelf_top(), tb_w, SHELF_DEPTH, SHELF_INSET, SHELF_FACE,
                                taskbar_y_offset, SHELF_SHADOW, shelf_tex, shelf_tex_w, SHELF_TEX_H);

    // --- Pulsante Main: fascio di luce ---
    uint32_t neon_base  = active_theme.primary_color;
    uint32_t beam_white = 0xFFFFFFFF;
    int start_x = tb_x + 7 + SHELF_PAD;
    int start_w = main_w();
    int is_pressed = main_button_hit(mouse_x, mouse_y) && is_clicking;
    uint32_t current_mid_color = is_pressed ? neon_base : beam_white;
    int base_y = shelf_top() + SHELF_SINK;          // where things stand on the marble
    if (logo_ready()) {
        // The logo, standing on the shelf; a little darker while pressed
        icon_shadow_draw(logo_px, logo_w, logo_h, start_x, logo_bottom() - logo_h);
        icon_draw(logo_px, logo_w, logo_h, start_x, logo_bottom() - logo_h, is_pressed);
    } else {
    marble_contact_shadow(start_x + start_w / 2, base_y, start_w - 16, 55);

    // Alone del pulsante Main: le attenuazioni orizzontale e verticale si
    // moltiplicano, cosi' agli angoli non si formano pieghe diagonali
    int bm_x = start_x,  bm_w = start_w;
    int bm_y = tb_y - 1, bm_h = 30;
    const int FEATHER = 8;
    for (int py = bm_y; py < bm_y + bm_h; py++) {
        int dt = py - bm_y;
        int db = (bm_y + bm_h - 1) - py;
        int vf = (dt < db) ? dt : db;
        int av = smooth255((vf >= FEATHER) ? 255 : vf * 255 / FEATHER);
        if (av <= 0) continue;
        for (int px = bm_x; px < bm_x + bm_w; px++) {
            int dl = px - bm_x;
            int dr = (bm_x + bm_w - 1) - px;
            int hf = (dl < dr) ? dl : dr;
            int ah = smooth255((hf >= FEATHER) ? 255 : hf * 255 / FEATHER);
            if (ah <= 0) continue;
            int a = ah * av / 255;
            blend_pixel(px, py, beam_white, a * 235 / 255);
            if (is_pressed) blend_pixel(px, py, current_mid_color, a * 110 / 255);
        }
    }

    int main_str_w = get_prop_string_width_bold("Main");
    int combined_w = 24 + 5 + main_str_w;
    int content_start_x = start_x + (start_w - combined_w) / 2;
    draw_tech_marks(bm_x + 5, bm_y + 4, bm_x + bm_w - 6, bm_y + bm_h - 5, content_start_x + 15, tb_y + 13);
    draw_os_logo(content_start_x, tb_y + 6);
    draw_prop_string_bold("Main", content_start_x + 29, tb_y + 5, 0xFF000000);
    }                                               // (the old Main button)

    // --- The clock ---
    int clock_x = clock_left(tb_x, tb_w);
    if (clock_ready()) {
        int d = clk_size, cy0 = logo_bottom() - d;
        int now = (ora.hour * 60 + ora.minute) * 60 + ora.second;
        if (now != clk_drawn) { clock_hands(ora.hour, ora.minute, ora.second); clk_drawn = now; }
        icon_shadow_draw(clk_face, d, d, clock_x, cy0);
        icon_draw(clk_face, d, d, clock_x, cy0, 0);
        icon_draw(clk_hands, d, d, clock_x, cy0, 0);
        icon_draw(clk_glass, d, d, clock_x, cy0, 0);
    } else {
        // without the files: the old small clock
        static const int clk_dx[60] = {
            0, 104, 207, 309, 406, 500, 587, 669, 743, 809, 866, 913, 951, 978, 994,
            1000, 994, 978, 951, 913, 866, 809, 743, 669, 587, 500, 406, 309, 207, 104,
            0, -104, -207, -309, -406, -500, -587, -669, -743, -809, -866, -913, -951, -978, -994,
            -1000, -994, -978, -951, -913, -866, -809, -743, -669, -587, -500, -406, -309, -207, -104
        };
        static const int clk_dy[60] = {
            -1000, -994, -978, -951, -913, -866, -809, -743, -669, -587, -500, -406, -309, -207, -104,
            0, 104, 207, 309, 406, 500, 587, 669, 743, 809, 866, 913, 951, 978, 994,
            1000, 994, 978, 951, 913, 866, 809, 743, 669, 587, 500, 406, 309, 207, 104,
            0, -104, -207, -309, -406, -500, -587, -669, -743, -809, -866, -913, -951, -978, -994
        };
        int clock_w = 26, clock_h = 26;
        int clock_y = tb_y;
        int cx = clock_x + 13, cy = clock_y + 13;
        marble_contact_shadow(cx, base_y, clock_w, 80);
        draw_rect(clock_x, clock_y, clock_w, clock_h, 0xFF000000);
        draw_rect(clock_x + 1, clock_y + 1, clock_w - 2, clock_h - 2, 0xFFFFFFFF);

        int s_idx = ora.second % 60;
        int m_idx = ora.minute % 60;
        int h_idx = ((ora.hour % 12) * 5) + (ora.minute / 12);
        for (int l = 0; l <= 6; l++) {
            int hx = cx + (clk_dx[h_idx] * l) / 1000; int hy = cy + (clk_dy[h_idx] * l) / 1000;
            draw_pixel(hx, hy, 0xFF000000); draw_pixel(hx + 1, hy, 0xFF000000);
            draw_pixel(hx, hy + 1, 0xFF000000); draw_pixel(hx + 1, hy + 1, 0xFF000000);
        }
        for (int l = 0; l <= 10; l++) {
            int mx = cx + (clk_dx[m_idx] * l) / 1000; int my = cy + (clk_dy[m_idx] * l) / 1000;
            draw_pixel(mx, my, 0xFF000000); if (l < 6) draw_pixel(mx + 1, my, 0xFF000000);
        }
        for (int l = 0; l <= 12; l++) {
            int sx = cx + (clk_dx[s_idx] * l) / 1000; int sy = cy + (clk_dy[s_idx] * l) / 1000;
            draw_pixel(sx, sy, 0xFFFF0000);
        }
        draw_pixel(cx, cy, 0xFFFF0000); draw_pixel(cx + 1, cy, 0xFFFF0000);

    }

    // The apps. (03-12-2026: the Info button and the robot's home tray
    // left the dock; Info is in Settings > About, the robot will find
    // another place)
    de_taskbar_apps(tb_y, start_x, start_w, clock_x);
    draw_robots_box();
}


// ============================================================================
// MENU PRINCIPALE (copiato dal kernel: si apre dal pulsante Main)
// Un solo pannello di vetro: in testa il nome del sistema su una lastra del
// display di vetro; a sinistra le applicazioni, con una ricerca che filtra
// mentre si scrive; a destra le voci di sistema; in fondo il pulsante Exit.
// Vetro, ombra e intestazione non cambiano finche' resta aperto: si
// disegnano una volta sola all'apertura e poi si ricopiano (sm_bg). A ogni
// fotogramma si ridisegna soltanto cio' che si muove.
// Nel kernel il menu e' una finestra e il suo stato sta nei campi di
// window_t; qui sono le variabili sm_* qui sotto.
// ============================================================================
// Since 05-12-2026 two tabs, Applications and System, over one white box
// with a grid of icons at the dock's medium size (SM_ICON), the name in bold
// under each; the search filters the applications.
#define SM_ICON       52                  // the icons' height (Settings > Dock's medium)
#define SM_TILE_W     104                 // a tile: the pill with the icon, the name's slip under it
#define SM_PILL_H     (SM_ICON + 30)      // the pill, the icon in its middle
#define SM_TILE_GAP   8                   // left and right of the pill: 16 px between two
#define SM_TILE_TOP   6                   // above the pill
#define SM_TILE_LOW   16                  // under it: the slip hangs there (22 px between rows)
#define SM_TILE_H     (SM_TILE_TOP + SM_PILL_H + SM_TILE_LOW)
#define SM_PILL_W     (SM_TILE_W - 2 * SM_TILE_GAP)
#define SM_COLS       5
#define SM_ROWS       3                   // rows shown; more scroll
#define SM_W          (10 + 6 + SM_COLS * SM_TILE_W + 6 + 10)   // no scrollbar: pages (06-12-2026)
#define SM_TAB_Y      12                  // the tabs, relative to the menu (no header since 06-12-2026)
#define SM_TAB_W      130
#define SM_TAB_H      26
#define SM_LIST_X     10                  // the white box
#define SM_LIST_Y     46
#define SM_LIST_W     (SM_W - 20)
#define SM_LIST_H     (36 + SM_ROWS * SM_TILE_H + 4)
#define SM_GRID_X     (SM_LIST_X + 6)     // the grid inside it (under the search)
#define SM_GRID_Y     (SM_LIST_Y + 36)
#define SM_H          (SM_LIST_Y + SM_LIST_H + 10 + 46)
#define SM_EXIT_X     (SM_W - 110)
#define SM_EXIT_Y     (SM_H - 38)
#define SM_EXIT_W     98
#define SM_EXIT_H     28
#define SM_QUERY_MAX  20
#define SM_SHADOW     8                   // estensione dell'ombra
#define SM_NAME       64

static int  sm_open = 0;
static uint32_t frame_ticks = 0;   // the instant of the frame being drawn (WHAT TO REDRAW)
static int  sm_x, sm_y;
// The two tabs' lists (05-12-2026: no fixed number, they grow as needed):
// each program's name (the file without ".edxi") and path
typedef struct { char name[SM_NAME]; char path[96]; } sm_entry_t;
static sm_entry_t* sm_list[2] = { 0, 0 };    // 0 Applications (/apps), 1 System
static int sm_list_n[2] = { 0, 0 }, sm_list_cap[2] = { 0, 0 };
static char sm_query[SM_QUERY_MAX + 1];
static int  sm_scroll = 0;                // the first row shown: always a page's first (SM_ROWS rows)

static uint32_t sm_exit_armed_until = 0;  // Exit chiede conferma per tre secondi
static int* sm_hits = 0;                  // the current tab's entries the search finds
static int sm_hits_cap = 0;

// Voce premuta, in attesa del rilascio. Un valore >= 0 e' un'app (il suo
// indice nell'elenco completo); i negativi sono le altre voci.
#define SM_PRESS_NONE      (-1)
#define SM_PRESS_EXIT      (-3)
#define SM_PRESS_TAB_APPS  (-7)
#define SM_PRESS_TAB_SYS   (-8)
#define SM_PRESS_PREV      (-9)            // the pages' arrows
#define SM_PRESS_NEXT      (-10)
static int sm_tab = 0;                    // 0 Applications, 1 System
static int icon_render(const char* path, int target_h, uint32_t** px, int* w, int* h);
static void icon_draw(const uint32_t* px, int w, int h, int x, int y, int dim);

// The system runs from the USB stick (its disk is the one in memory): only
// then the Main menu offers Install. Once installed, it starts from the
// hard disk and the item is gone; it comes back by itself if one day the
// stick is used to install on another PC.
static int sm_live = -1;           // -1 not asked yet
static int sm_is_live(void) {
    if (sm_live < 0) {
        static disks_info_t di;
        disks_info(&di);
        sm_live = 0;
        for (int i = 0; i < di.disk_count; i++)
            if (di.d[i].root && di.d[i].type == 1) sm_live = 1;
    }
    return sm_live;
}
static int sm_press = SM_PRESS_NONE;

// Strato fisso del menu, ombra compresa, memorizzato all'apertura
static uint32_t* sm_bg = 0;
static int sm_bg_cap = 0;
static int sm_bg_ok = 0;
static int sm_bg_x, sm_bg_y, sm_bg_w, sm_bg_h;
static uint32_t sm_bg_theme = 0;

// ---- ricerca ---------------------------------------------------------------
static char sm_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

// La ricerca trova il testo in qualunque punto del nome, senza badare alle
// maiuscole: "lay" trova "player"
static int sm_match(const char* name, const char* q) {
    if (!q[0]) return 1;
    for (int i = 0; name[i]; i++) {
        int k = 0;
        while (q[k] && name[i + k] && sm_lower(name[i + k]) == sm_lower(q[k])) k++;
        if (!q[k]) return 1;
    }
    return 0;
}

static void sm_label(const char* name, char* out);

// What the grid shows: the current tab's entries the search finds (by the
// file's name or by the name shown), into sm_hits; how many
static int sm_filter(void) {
    int t = sm_tab, total = sm_list_n[t];
    if (total > sm_hits_cap) {
        int* h = (int*)realloc(sm_hits, sizeof(int) * total);
        if (!h) return 0;
        sm_hits = h;
        sm_hits_cap = total;
    }
    int n = 0;
    for (int i = 0; i < total; i++) {
        char lb[32];
        sm_label(sm_list[t][i].name, lb);
        if (sm_match(sm_list[t][i].name, sm_query) || sm_match(lb, sm_query)) sm_hits[n++] = i;
    }
    return n;
}
static int sm_grid_rows(int n) { return (n + SM_COLS - 1) / SM_COLS; }
static void sm_area(void);

// THE PAGES (06-12-2026; before, a scrollbar): the grid shows SM_ROWS rows,
// a page; two small arrows of striped grey glass in the middle of the
// bottom row, level with Shutdown, turn them (the author chose grey over
// blue); an arrow with no page its way is lighter, faded, and does
// nothing. A dot for each page sits in the line above the bottom row,
// which breaks around them, as wide as they need.
#define SM_PG_W   26
#define SM_PG_H   20
#define SM_DOT_GAP 12
static int sm_pages(int n) { int r = sm_grid_rows(n); int p = (r + SM_ROWS - 1) / SM_ROWS; return p < 1 ? 1 : p; }
static int sm_page(void) { return sm_scroll / SM_ROWS; }
// The slide from one page to the next (06-12-2026): sm_scroll is already the
// new page (clicks go there at once); for SM_SLIDE_TICKS the grid draws the
// page left behind going out and the new one coming in, eased (smoothstep),
// inside the white box. The main loop redraws the grid at every frame
// meanwhile (sm_slide_tick).
#define SM_SLIDE_TICKS 30
static int sm_slide_on = 0, sm_slide_from = 0, sm_slide_dir = 0;
static uint32_t sm_slide_t0 = 0;
// The arrows' and dots' places for this many pages
#define SM_SEP_Y  (SM_H - 46)             // the line above the bottom row
// dx: the first dot's cell (SM_DOT_GAP wide each), on the line
static void sm_pager_place(int pages, int* lx, int* rx, int* dx, int* py) {
    int cx = sm_x + SM_W / 2;
    *py = sm_y + SM_EXIT_Y + (SM_EXIT_H - SM_PG_H) / 2;
    *dx = cx - pages * SM_DOT_GAP / 2;
    *lx = cx - 4 - SM_PG_W;
    *rx = cx + 4;
}

// Cosa c'e' sotto il puntatore: un'app, Terminal, Exit, oppure niente.
// Lo usano il disegno, la pressione e il rilascio: la geometria sta qui una
// volta sola, e i tre non possono mai trovarsi in disaccordo.
static int sm_target_at(int mx, int my) {
    int x = sm_x, y = sm_y;
    // the tabs
    int tx = x + SM_W / 2;
    if (my >= y + SM_TAB_Y && my < y + SM_TAB_Y + SM_TAB_H) {
        if (mx >= tx - SM_TAB_W - 2 && mx < tx - 2) return SM_PRESS_TAB_APPS;
        if (mx >= tx + 2 && mx < tx + 2 + SM_TAB_W) return SM_PRESS_TAB_SYS;
    }
    // the grid
    int gx = x + SM_GRID_X, gy = y + SM_GRID_Y;
    if (mx >= gx && mx < gx + SM_COLS * SM_TILE_W && my >= gy && my < gy + SM_ROWS * SM_TILE_H) {
        int n = sm_filter();
        int k = (sm_scroll + (my - gy) / SM_TILE_H) * SM_COLS + (mx - gx) / SM_TILE_W;
        return k < n ? sm_hits[k] : SM_PRESS_NONE;
    }
    if (mx >= x + SM_EXIT_X && mx < x + SM_EXIT_X + SM_EXIT_W &&
        my >= y + SM_EXIT_Y && my < y + SM_EXIT_Y + SM_EXIT_H) return SM_PRESS_EXIT;
    {
        int lx, rx, dx, py;
        sm_pager_place(sm_pages(sm_filter()), &lx, &rx, &dx, &py);
        if (my >= py && my < py + SM_PG_H) {
            if (mx >= lx && mx < lx + SM_PG_W) return SM_PRESS_PREV;
            if (mx >= rx && mx < rx + SM_PG_W) return SM_PRESS_NEXT;
        }
    }
    return SM_PRESS_NONE;
}

// ---- disegno ---------------------------------------------------------------
static int sm_isqrt(int n) {
    if (n <= 0) return 0;
    int x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}

// Ombra morbida tutto attorno, un po' spostata in basso. Una sola passata:
// l'intensita' cala con la distanza dal bordo arrotondato del pannello.
// Sotto il pannello non serve, perche' il vetro la coprirebbe comunque.
static void sm_shadow(int x, int y, int w, int h, int r) {
    int oy = y + 4;                                   // l'ombra scende di 4 px
    for (int py = oy - SM_SHADOW; py < oy + h + SM_SHADOW; py++) {
        if (py < 0 || py >= fb_height) continue;
        for (int px = x - SM_SHADOW; px < x + w + SM_SHADOW; px++) {
            if (px < 0 || px >= fb_width) continue;
            if (px >= x + r && px < x + w - r && py >= oy + r && py < oy + h - r) {
                px = x + w - r - 1;                   // l'interno si salta
                continue;
            }
            int ddx = 0, ddy = 0;
            if (px < x + r)          ddx = x + r - px;
            else if (px > x + w - 1 - r) ddx = px - (x + w - 1 - r);
            if (py < oy + r)         ddy = oy + r - py;
            else if (py > oy + h - 1 - r) ddy = py - (oy + h - 1 - r);

            int d = (ddx && ddy) ? sm_isqrt(ddx * ddx + ddy * ddy) - r : ddx + ddy - r;
            if (d < 0) d = 0;
            if (d > SM_SHADOW) continue;
            blend_pixel(px, py, 0xFF000000, (SM_SHADOW + 1 - d) * 3);
        }
    }
}

// Frosted glass: milky, denser at the top, with a glossy reflection and a
// thin dark line on the edge. Rounded corners are computed only where
// needed: on the straight sides the coverage is simply full.
// Since 28-11-2026 the panel is opaque: under the milk there is a slab of
// SM_UNDER, the Sea theme's desktop colour, so it keeps the light blue it
// had when it was see-through on that desktop (pixel for pixel), whatever
// lies behind it (windows, a wallpaper)
#define SM_UNDER 0xFFD1E6F7
static void sm_glass_panel(int x, int y, int w, int h, int r, int milk) {
    int gr = (r > 2) ? r - 2 : 1;                    // raggio del riflesso
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= fb_height) continue;
        int dy = py - y;
        int corner_row = (dy < r || dy >= h - r);
        int a_milk = milk - 25 * dy / h;
        int in_gloss = (dy >= 2 && dy < 24);
        int ga = in_gloss ? 70 - 60 * (dy - 2) / 22 : 0;

        for (int px = x; px < x + w; px++) {
            if (px < 0 || px >= fb_width) continue;
            int dx = px - x;
            int corner = corner_row && (dx < r || dx >= w - r);

            int c = corner ? rrect_coverage(px, py, x, y, w, h, r) : 255;
            if (c <= 0) continue;
            int in = corner ? rrect_coverage(px, py, x + 1, y + 1, w - 2, h - 2, r - 1)
                            : ((dx == 0 || dx == w - 1 || dy == 0 || dy == h - 1) ? 0 : 255);

            blend_pixel(px, py, SM_UNDER, c);
            blend_pixel(px, py, 0xFFF4F7FB, a_milk * c / 255);

            if (in_gloss) {
                int g;
                if (dx < gr + 3 || dx >= w - gr - 3) g = rrect_coverage(px, py, x + 2, y + 2, w - 4, 22, gr);
                else g = 255;
                if (g > 0) blend_pixel(px, py, 0xFFFFFFFF, ga * g / 255);
            }
            if (in < 255) blend_pixel(px, py, 0xFF5A6A80, (255 - in) * c / 255 * 150 / 255);
        }
    }
}

// Pulsante Aqua, disegnato con le stesse chiamate dei pulsanti delle app,
// compreso lo stato premuto. body = 0 usa i colori del tema, come BUTTON_DEFAULT.
static void sm_aqua(int x, int y, int w, int h, uint32_t body, const char* text, uint32_t fg, int pressed) {
    uint32_t veil, rim, body_pressed;
    if (body == 0) {
        body         = active_theme.button_body;
        body_pressed = active_theme.button_body_pressed;
        veil         = active_theme.button_veil;
        rim          = active_theme.button_rim;
    } else {
        body_pressed = gfx_derive_pressed(body);
        veil         = gfx_derive_veil(body);
        rim          = gfx_derive_rim(body);
    }

    uint32_t bg = body, light = 0xFFFFFFFF;
    if (pressed) {
        // Come nei pulsanti delle app: draw_button() rialza il corpo di 4/3
        // quando il light non e' bianco, quindi si pre-scurisce di 3/4
        bg = 0xFF000000
            | ((((body_pressed >> 16) & 0xFF) * 3 / 4) << 16)
            | ((((body_pressed >>  8) & 0xFF) * 3 / 4) <<  8)
            |  ((  body_pressed        & 0xFF) * 3 / 4);
        light = 0xFFC0C0C0;
    }

    gfx_style_aqua(veil, rim);
    draw_button(x, y, w, h, bg, light, 0xFF575757);
    draw_button_rays(x, y, w, h, RAYS_AUTO, pressed ? 55 : 70, active_theme.button_rays);
    gfx_style_reset();

    if (text) {
        int tw = get_prop_string_width_bold(text);
        int tx = x + w / 2 - tw / 2, ty = y + h / 2 - 10;
        draw_prop_string_bold_shadow(text, tx, ty, 3, 0xFF000000, 24);
        draw_prop_string_bold(text, tx, ty, fg);
    }
}

// Separatore inciso, che sfuma alle estremita'
static void sm_separator_gap(int x, int y, int w, int g0, int g1);
static void sm_separator(int x, int y, int w) { sm_separator_gap(x, y, w, 0, 0); }
// The same line broken between g0 and g1 (screen columns; g0 == g1: whole),
// fading out over 6 pixels at each side of the gap: the pages' dots sit in it
static void sm_separator_gap(int x, int y, int w, int g0, int g1) {
    for (int i = 0; i < w; i++) {
        int e = (i < 20) ? i * 255 / 20 : (i > w - 20 ? (w - i) * 255 / 20 : 255);
        int px = x + i;
        if (g1 > g0) {
            if (px >= g0 && px < g1) continue;
            int d = px < g0 ? g0 - px : px - g1 + 1;
            if (d < 6) e = e * d / 6;
        }
        blend_pixel(x + i, y,     0xFF7A8698, e * 110 / 255);
        blend_pixel(x + i, y + 1, 0xFFFFFFFF, e * 200 / 255);
    }
}

// Riquadro piatto: solo colore, senza ombre incise. Gli angoli appena
// arrotondati si calcolano solo dove servono.
#define SM_BOX_R 4
static void sm_flat_box(int x, int y, int w, int h, uint32_t color) {
    for (int py = y; py < y + h; py++) {
        int corner_row = (py < y + SM_BOX_R || py >= y + h - SM_BOX_R);
        for (int px = x; px < x + w; px++) {
            int corner = corner_row && (px < x + SM_BOX_R || px >= x + w - SM_BOX_R);
            int c = corner ? rrect_coverage(px, py, x, y, w, h, SM_BOX_R) : 255;
            if (c > 0) blend_pixel(px, py, color, c);
        }
    }
}

// The menu's icons, made once at SM_ICON (none wider than a tile): an app's
// own (/system/icons/apps/NAME/default.svg) or the generic one
typedef struct { char name[SM_NAME]; uint32_t* px; int w, h, ok; uint32_t* tile[2]; } sm_icon_t;   // tile: sm_tile_picture
static sm_icon_t* sm_icons = 0;          // grows as needed
static int sm_icon_n = 0, sm_icon_cap = 0;
static sm_icon_t* sm_icon(const char* name) {
    for (int i = 0; i < sm_icon_n; i++) if (strcmp(sm_icons[i].name, name) == 0) return &sm_icons[i];
    if (sm_icon_n == sm_icon_cap) {
        int c2 = sm_icon_cap ? sm_icon_cap * 2 : 32;
        sm_icon_t* g = (sm_icon_t*)realloc(sm_icons, sizeof(sm_icon_t) * c2);
        if (!g) return 0;
        sm_icons = g;
        sm_icon_cap = c2;
    }
    sm_icon_t* c = &sm_icons[sm_icon_n++];
    c->tile[0] = c->tile[1] = 0;
    strncpy(c->name, name, SM_NAME - 1);
    c->name[SM_NAME - 1] = '\0';
    char path[SM_NAME + 40];
    strcpy(path, APP_ICONS_DIR);
    strcat(path, name);
    strcat(path, "/default.svg");
    c->px = 0;
    c->ok = icon_render(path, SM_ICON, &c->px, &c->w, &c->h) ||
            icon_render(APP_ICON_PATH, SM_ICON, &c->px, &c->w, &c->h);
    if (c->ok && c->w > SM_PILL_W - 8) {                 // a wide drawing: less tall
        int th = SM_ICON * (SM_PILL_W - 8) / c->w;
        free(c->px); c->px = 0;
        c->ok = icon_render(path, th, &c->px, &c->w, &c->h) ||
                icon_render(APP_ICON_PATH, th, &c->px, &c->w, &c->h);
    }
    return c;
}

// The name shown: the first letter capital, "_" as spaces ("screen_test"
// -> "Screen test"), cut to the tile's width
// A name too long for its tile (it would touch the highlight's edges) is
// cut and ends with ".." (05-12-2026): "Screen testing" -> "Screen te.."
#define SM_LABEL_ROOM (SM_PILL_W - 4 - 6)   // on its slip, at most the pill's width - 4
static void sm_label(const char* name, char* out) {
    int k = 0;
    for (; name[k] && k < 29; k++) out[k] = name[k] == '_' ? ' ' : name[k];
    out[k] = '\0';
    if (out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
    if (get_prop_string_width_bold(out) <= SM_LABEL_ROOM) return;
    for (;;) {
        out[k] = '\0';
        while (k > 0 && out[k - 1] == ' ') out[--k] = '\0';     // no space before the dots
        strcpy(out + k, "..");
        if (k == 0 || get_prop_string_width_bold(out) <= SM_LABEL_ROOM) return;
        k--;
    }
}

// THE GLOSS ON A TILE (06-12-2026): a light veil over the top of the pill,
// in front of the icon too, as on the glossy icons of the 2000s: white
// fading from 65% at the top to 35% at its lower edge,
// a wide arc a little lower in the middle, then nothing. It follows the
// pill's rounded corners (radius 10, as draw_button) a pixel inside its rim.
static void sm_gloss(int x, int y, int w, int h) {
    x += 1; y += 1; w -= 2; h -= 2;
    int rad = 9;
    int edge0 = h * 40 / 100, bulge = h * 8 / 100;      // the lower edge: 40% down, 8% more in the middle
    for (int py = y; py < y + edge0 + bulge + 1; py++) {
        if (py < gfx_cy0 || py >= gfx_cy1) continue;
        for (int px = x; px < x + w; px++) {
            if (px < gfx_cx0 || px >= gfx_cx1) continue;
            // u from -1 to 1 across; the edge (in 1/16 px) at this column
            int u = (2 * (px - x) - w) * 256 / w;                  // -256..256
            int e16 = (edge0 + bulge - bulge * u / 256 * u / 256) * 16;
            int d16 = (py - y) * 16 + 8;
            if (d16 >= e16 + 16) continue;
            int cov = rrect_coverage(px, py, x, y, w, h, rad);
            if (cov <= 0) continue;
            // 0.65 at the top, 0.35 at the edge: a clear line where it ends
            int a = 166 - 77 * d16 / (e16 > 0 ? e16 : 1);
            if (d16 > e16) a = a * (e16 + 16 - d16) / 16;       // a soft pixel at the edge
            a = a * cov / 255;
            if (a > 0) blend_pixel(px, py, 0xFFFFFFFF, a);
        }
    }
}

// The tiles' back when the mouse is elsewhere: Exit's light grey (06-12-2026)
#define SM_TILE_REST 0xFFB9BDC4

// THE NAME'S SLIP (06-12-2026): a slip of white paper stuck across the
// pill's lower edge, half on it and half below, as wide as the name (never
// wider than the pill), a little crumpled: its four corners nudged by up to
// a pixel, a long crease across it and a short one cutting a corner, so it
// has three or four faces of a slightly different white (the light comes
// from the top left), a lit line on one side of each crease and a dark one
// on the other, and a soft shadow under it. The creases come from the name
// (FNV hash), so each app has its own slip, always the same. Integer maths
// in 1/4 pixels; 4 x 4 samples a pixel smooth its edges.
static unsigned sm_rnd;
static int sm_rand(int n) { sm_rnd = sm_rnd * 1103515245u + 12345u; return (int)((sm_rnd >> 16) % (unsigned)n); }
typedef struct { int x, y; } sm_pt;                       // in 1/4 pixels
static int sm_side(sm_pt a, sm_pt b, int x, int y) { return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x); }
static int sm_in_quad(const sm_pt* q, int x, int y) {
    for (int i = 0; i < 4; i++) if (sm_side(q[i], q[(i + 1) & 3], x, y) < 0) return 0;
    return 1;
}
#define SM_NOTE_H 20
static void sm_note(const char* label, int cx, int bottom, int maxw) {
    unsigned h = 2166136261u;
    for (const char* c = label; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
    sm_rnd = h;
    int tw = get_prop_string_width_bold(label);
    int nw = tw + 14, nh = SM_NOTE_H;
    if (nw > maxw) nw = maxw;
    int x0 = cx - nw / 2, y0 = bottom - nh;
    if (!clip_meets(x0 - 4, y0 - 3, nw + 9, nh + 9)) return;
    sm_pt q[4] = { { 4 * x0 + 4 * sm_rand(2), 4 * y0 + 4 * sm_rand(2) },
                   { 4 * (x0 + nw) - 4 * sm_rand(2), 4 * y0 + 4 * sm_rand(2) },
                   { 4 * (x0 + nw) - 4 * sm_rand(2), 4 * (y0 + nh) - 4 * sm_rand(2) },
                   { 4 * x0 + 4 * sm_rand(2), 4 * (y0 + nh) - 4 * sm_rand(2) } };
    // the long crease, top to bottom and leaning; the short one cuts a corner
    int lean = sm_rand(2) ? 24 : -24;
    sm_pt c1a = { 4 * x0 + 4 * nw * (30 + sm_rand(40)) / 100, 4 * y0 };
    sm_pt c1b = { 4 * x0 + 4 * nw * (30 + sm_rand(40)) / 100 + lean, 4 * (y0 + nh) };
    int left = sm_rand(2);
    sm_pt c2a = { left ? 4 * x0 : 4 * (x0 + nw), 4 * y0 + 4 * nh * (40 + sm_rand(30)) / 100 };
    sm_pt c2b = { left ? 4 * x0 + 4 * nw * 22 / 100 : 4 * x0 + 4 * nw * 78 / 100, 4 * (y0 + nh) };
    int l1 = sm_isqrt((c1b.x - c1a.x) * (c1b.x - c1a.x) + (c1b.y - c1a.y) * (c1b.y - c1a.y));
    int l2 = sm_isqrt((c2b.x - c2a.x) * (c2b.x - c2a.x) + (c2b.y - c2a.y) * (c2b.y - c2a.y));
    if (l1 < 1) l1 = 1;
    if (l2 < 1) l2 = 1;
    // the shadow: down and right, fading over three pixels
    for (int py = y0 - 2; py < y0 + nh + 5; py++) {
        if (py < gfx_cy0 || py >= gfx_cy1) continue;
        for (int px = x0 - 3; px < x0 + nw + 4; px++) {
            if (px < gfx_cx0 || px >= gfx_cx1) continue;
            int best = 9;
            for (int sy = -3; sy <= 3; sy++)
                for (int sx = -3; sx <= 3; sx++)
                    if (sx * sx + sy * sy < best && sm_in_quad(q, 4 * (px - 1 + sx) + 2, 4 * (py - 2 + sy) + 2))
                        best = sx * sx + sy * sy;
            if (best < 9) blend_pixel(px, py, 0xFF000000, 45 * (9 - best) / 9);
        }
    }
    // the faces
    for (int py = y0 - 1; py < y0 + nh + 1; py++) {
        if (py < gfx_cy0 || py >= gfx_cy1) continue;
        for (int px = x0 - 1; px < x0 + nw + 1; px++) {
            if (px < gfx_cx0 || px >= gfx_cx1) continue;
            int cov = 0, sum = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int fx = 4 * px + sx, fy = 4 * py + sy;     // a quarter pixel each
                    if (!sm_in_quad(q, fx, fy)) continue;
                    cov++;
                    // the distance from each crease, in quarter pixels
                    int d1 = sm_side(c1a, c1b, fx, fy) / l1, d2 = sm_side(c2a, c2b, fx, fy) / l2;
                    int shade = d1 > 0 ? 255 : 236;
                    int corner = left ? d2 < 0 : d2 > 0;            // the folded corner, darker
                    if (corner) shade -= 14;
                    if (d1 > 0 && d1 < 4) shade = 255;                 // lit along the crease
                    else if (d1 <= 0 && d1 > -4) shade -= 26;          // and dark on its other side
                    if (!corner && d2 < 4 && d2 > -4) shade -= 22;
                    sum += shade;
                }
            if (!cov) continue;
            int sh = sum / cov;
            blend_pixel(px, py, 0xFF000000 | (sh << 16) | (sh << 8) | (sh > 4 ? sh - 4 : 0), cov * 255 / 16);
        }
    }
    draw_prop_string_bold(label, cx - tw / 2, y0 + 2, 0xFF1A2230);
}

// A tile: an Aqua pill, light grey (SM_TILE_REST) at rest and the theme's
// colour under the mouse (darker while pressed), the icon in its middle,
// the name on its slip across the pill's lower edge, the gloss over the top
static void sm_tile_paint(int x, int y, const char* app, const char* name, int hover, int pressed) {
    int px = x + SM_TILE_GAP, py = y + SM_TILE_TOP;
    sm_aqua(px, py, SM_PILL_W, SM_PILL_H, hover ? 0 : SM_TILE_REST, 0, 0, hover && pressed);
    sm_icon_t* c = sm_icon(app);
    if (c && c->ok) icon_draw(c->px, c->w, c->h, x + (SM_TILE_W - c->w) / 2, py + (SM_PILL_H - c->h) / 2, 0);
    char t[32];
    sm_label(name, t);
    sm_note(t, x + SM_TILE_W / 2, py + SM_PILL_H + 11, SM_PILL_W - 4);
    sm_gloss(px, py, SM_PILL_W, SM_PILL_H);
}

// THE TILES' PICTURES (06-12-2026). Painting a tile is slow: the pill with
// its rays, the slip's shadow and creases (16 samples a pixel), the gloss.
// Moving the mouse from one tile to the next painted two of them in the
// frame, and the cursor jumped. So each app's tile is painted once, at rest
// and under the mouse, on the white of the grid's box (it is opaque there),
// into a picture kept with the app's icon; then a tile is a copy. Only the
// pressed one is painted each time. A new theme paints them again.
static uint32_t sm_theme_hash(void);
static uint32_t sm_tiles_theme = 0;
static void sm_tiles_forget(void) {
    for (int i = 0; i < sm_icon_n; i++)
        for (int k = 0; k < 2; k++) { free(sm_icons[i].tile[k]); sm_icons[i].tile[k] = 0; }
}
static uint32_t* sm_tile_picture(const char* app, const char* name, int hover) {
    uint32_t th = sm_theme_hash();
    if (th != sm_tiles_theme) { sm_tiles_forget(); sm_tiles_theme = th; }
    sm_icon_t* c = sm_icon(app);
    if (!c) return 0;
    if (c->tile[hover]) return c->tile[hover];
    uint32_t* buf = (uint32_t*)malloc(SM_TILE_W * SM_TILE_H * 4);
    if (!buf) return 0;
    for (int i = 0; i < SM_TILE_W * SM_TILE_H; i++) buf[i] = 0xFFFFFFFF;
    // paint into it: gfx draws into the backbuffer, pointed here for a moment
    uint32_t* bb = backbuffer;
    int fw = fb_width, fh = fb_height;
    int c0 = gfx_cx0, c1 = gfx_cy0, c2 = gfx_cx1, c3 = gfx_cy1;
    backbuffer = buf; fb_width = SM_TILE_W; fb_height = SM_TILE_H;
    gfx_clip_reset();
    sm_tile_paint(0, 0, app, name, hover, 0);
    backbuffer = bb; fb_width = fw; fb_height = fh;
    gfx_clip_set(c0, c1, c2 - c0, c3 - c1);
    c = sm_icon(app);                       // the cache may have moved meanwhile
    if (c) c->tile[hover] = buf;
    return buf;
}

// A tile at (x, y): its picture copied, inside the clip
static void sm_tile(int x, int y, const char* app, const char* name, int hover, int pressed) {
    if (!clip_meets(x - 3, y - 3, SM_TILE_W + 6, SM_TILE_H + 6)) return;   // not in this piece of the frame
    uint32_t* p = pressed ? 0 : sm_tile_picture(app, name, hover);
    if (!p) { sm_tile_paint(x, y, app, name, hover, pressed); return; }
    int x0 = x > gfx_cx0 ? x : gfx_cx0, x1 = x + SM_TILE_W < gfx_cx1 ? x + SM_TILE_W : gfx_cx1;
    int y0 = y > gfx_cy0 ? y : gfx_cy0, y1 = y + SM_TILE_H < gfx_cy1 ? y + SM_TILE_H : gfx_cy1;
    // Nothing of it inside the clip (clip_meets above has a margin of 3
    // pixels): without this a tile just left of the clip, met while the
    // pages slide, gave memcpy a negative length, a copy of gigabytes that
    // froze the desktop until it ran out of memory (06-12-2026)
    if (x1 <= x0 || y1 <= y0) return;
    for (int py = y0; py < y1; py++)                    // the backbuffer's rows are fb_width long
        memcpy(&backbuffer[py * fb_width + x0], &p[(py - y) * SM_TILE_W + (x0 - x)], (x1 - x0) * 4);
}

// THE TITLE: /system/icons/menu_title.svg (tools/menu_title.py), drawn once
// SM_TITLE_H tall, its middle at cy
#define SM_TITLE_PATH "/system/icons/menu_title.svg"
#define SM_TITLE_H    30
static uint32_t* sm_title_px = 0;
static int sm_title_w, sm_title_h, sm_title_state = 0;   // 0 not tried, 1 ready, -1 missing
static void sm_title_prepare(void) {
    if (!sm_title_state)
        sm_title_state = icon_render(SM_TITLE_PATH, SM_TITLE_H, &sm_title_px, &sm_title_w, &sm_title_h) ? 1 : -1;
}
static void sm_title_draw(int x, int cy) {
    sm_title_prepare();
    if (sm_title_state == 1) icon_draw(sm_title_px, sm_title_w, sm_title_h, x, cy - sm_title_h / 2, 0);
    else draw_prop_string_bold("Menu", x, cy - 8, 0xFF1A5CB0);
}

static void sm_draw_static(int x, int y) {
    sm_shadow(x, y, SM_W, SM_H, 10);
    sm_glass_panel(x, y, SM_W, SM_H, 10, 225);

    // The title, "Menu" in italic glass letters, left of the tabs (06-12-2026;
    // before, a dark glass header with "User" and the version)
    sm_title_draw(x + 16, y + SM_TAB_Y + SM_TAB_H / 2);

    sm_flat_box(x + SM_LIST_X, y + SM_LIST_Y, SM_LIST_W, SM_LIST_H, 0xFFFFFFFF);
    // the line above the bottom row is drawn with the pages' dots in it (sm_draw_dynamic)
}

// An arrow of the pages: a small rounded pill of grey glass with fine
// diagonal stripes (the material of the old Messages icon), a gloss on its
// top half and a white arrow pointing dir (-1 left, 1 right) with a dark
// edge. Off (no page that way): a lighter grey, faded. Lighter under the mouse,
// darker while pressed.
static void sm_pg_arrow(int x, int y, int dir, int on, int hover, int pressed) {
    if (!clip_meets(x - 2, y - 2, SM_PG_W + 4, SM_PG_H + 4)) return;
    int w = SM_PG_W, h = SM_PG_H, rad = 7;
    for (int py = y; py < y + h; py++) {
        if (py < gfx_cy0 || py >= gfx_cy1) continue;
        int t = (py - y) * 256 / h;                       // 0 at the top, 256 at the bottom
        for (int px = x; px < x + w; px++) {
            if (px < gfx_cx0 || px >= gfx_cx1) continue;
            int cov = rrect_coverage(px, py, x, y, w, h, rad);
            if (cov <= 0) continue;
            int in = rrect_coverage(px, py, x + 1, y + 1, w - 2, h - 2, rad - 1);
            int r, g, b;
            if (on) {      // grey glass, a little darker than an arrow that is off
                r = 0xc4 + (0x7c - 0xc4) * t / 256; g = 0xc9 + (0x83 - 0xc9) * t / 256; b = 0xcf + (0x8c - 0xcf) * t / 256;
            } else {
                r = 0xe2 + (0xb4 - 0xe2) * t / 256; g = 0xe4 + (0xb8 - 0xe4) * t / 256; b = 0xe7 + (0xbe - 0xe7) * t / 256;
            }
            if (((px + py) / 3) & 1) { r += (255 - r) / 7; g += (255 - g) / 7; b += (255 - b) / 7; }   // the stripes
            if (on && hover && !pressed) { r += (255 - r) / 6; g += (255 - g) / 6; b += (255 - b) / 6; }
            if (pressed) { r = r * 3 / 4; g = g * 3 / 4; b = b * 3 / 4; }
            if (py < y + h / 2 + 1) {                                         // the gloss
                int a = 150 - 110 * (py - y) / (h / 2 + 1);
                r += (255 - r) * a / 255; g += (255 - g) * a / 255; b += (255 - b) * a / 255;
            }
            uint32_t rim = on ? 0xFF4E555D : 0xFF9EA4AB;
            uint32_t col = 0xFF000000 | (r << 16) | (g << 8) | b;
            blend_pixel(px, py, rim, cov);
            if (in > 0) blend_pixel(px, py, col, in * cov / 255);
        }
    }
    // the arrow: a triangle 7 wide and 10 tall in the middle, 4 x 4 samples a pixel
    int cx = x + w / 2, cy = y + h / 2;
    for (int pass = 0; pass < 2; pass++) {            // its dark edge a pixel lower, then the white
        int oy = pass ? 0 : 1;
        uint32_t ink = pass ? (on ? 0xFFFFFFFF : 0xFFF4F5F6) : (on ? 0xFF2A2F35 : 0xFF7C828A);
        int alpha = pass ? (on ? 255 : 190) : (on ? 160 : 80);
        for (int py = cy - 6; py <= cy + 6; py++)
            for (int px = cx - 5; px <= cx + 5; px++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) {
                        int fx = (px - cx) * 8 + sx * 2 + 1, fy = (py - cy - oy) * 8 + sy * 2 + 1;   // eighths of a pixel
                        int ax = dir < 0 ? -fx : fx;                  // the tip towards dir
                        // tip at +28, base at -28, half height 40 at the base
                        if (ax <= 28 && ax >= -28 && (fy < 0 ? -fy : fy) * 56 <= (28 - ax) * 40) n++;
                    }
                if (n && px >= gfx_cx0 && px < gfx_cx1 && py >= gfx_cy0 && py < gfx_cy1)
                    blend_pixel(px, py, ink, alpha * n / 16);
            }
    }
}

// A page's dot: the page shown dark blue, the others grey
static void sm_pg_dot(int cx, int cy, int on) {
    uint32_t c = on ? 0xFF1F5F9E : 0xFFB4BAC2;
    for (int py = cy - 4; py <= cy + 4; py++)
        for (int px = cx - 4; px <= cx + 4; px++) {
            if (px < gfx_cx0 || px >= gfx_cx1 || py < gfx_cy0 || py >= gfx_cy1) continue;
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int fx = (px - cx) * 8 + sx * 2 - 3, fy = (py - cy) * 8 + sy * 2 - 3;
                    if (fx * fx + fy * fy <= 26 * 26) n++;    // radius 3.25 px
                }
            if (n) blend_pixel(px, py, c, 255 * n / 16);
        }
}

static void sm_draw_dynamic(int mouse_x, int mouse_y) {
    int x = sm_x, y = sm_y;
    int lx = x + SM_LIST_X, ly = y + SM_LIST_Y;

    // Cosa c'e' sotto il puntatore, e se e' la stessa voce che si sta premendo
    int under = sm_target_at(mouse_x, mouse_y);
    int down  = (sm_press != SM_PRESS_NONE && sm_press == under);

    // --- The tabs: the chosen one pressed in, the other grey ---
    int tx = x + SM_W / 2;
    sm_aqua(tx - SM_TAB_W - 2, y + SM_TAB_Y, SM_TAB_W, SM_TAB_H, sm_tab == 0 ? 0 : 0xFFB9BDC4,
            "Applications", 0xFF101418, sm_tab == 0 || (down && under == SM_PRESS_TAB_APPS));
    sm_aqua(tx + 2, y + SM_TAB_Y, SM_TAB_W, SM_TAB_H, sm_tab == 1 ? 0 : 0xFFB9BDC4,
            "System", 0xFF101418, sm_tab == 1 || (down && under == SM_PRESS_TAB_SYS));

    // --- The search, in both tabs: it filters the tab shown ---
    {
        draw_textfield(lx + 6, ly + 6, SM_LIST_W - 12, 22, 0xFFFFFFFF);
        int caret_x = lx + 13;
        if (sm_query[0]) {
            draw_prop_string(sm_query, lx + 14, ly + 9, 0xFF101418);
            caret_x = lx + 14 + get_prop_string_width(sm_query) + 1;
        } else {
            draw_prop_string("Search...", lx + 14, ly + 9, 0xFF9AA2AC);
        }
        if ((frame_ticks / 50) % 2 == 0) draw_rect(caret_x, ly + 10, 1, 14, 0xFF101418);
    }

    // --- The grid ---
    int n = sm_filter();
    int pages = sm_pages(n);
    if (sm_scroll > (pages - 1) * SM_ROWS) sm_scroll = (pages - 1) * SM_ROWS;
    if (sm_scroll < 0) sm_scroll = 0;
    sm_scroll -= sm_scroll % SM_ROWS;              // always a page's first row
    int gx = x + SM_GRID_X, gy = y + SM_GRID_Y;
    if (n == 0)
        draw_prop_string_bold(sm_list_n[sm_tab] ? "No app found" : "No app installed", gx + 8, gy + 8, 0xFF8A8F96);
    {
        // A page's tiles shifted by dx; during a slide two pages, kept inside
        // the white box (the clip narrowed to it, then put back)
        int c0 = gfx_cx0, c1 = gfx_cy0, c2 = gfx_cx1, c3 = gfx_cy1;
        int shift = 0, box0 = lx + 1, box1 = lx + SM_LIST_W - 1, span = SM_LIST_W;
        if (sm_slide_on) {
            int p = (int)(frame_ticks - sm_slide_t0) * 1024 / SM_SLIDE_TICKS;
            if (p > 1024) p = 1024;
            if (p < 0) p = 0;
            int e = p * p / 1024 * (3072 - 2 * p) / 1024;        // smoothstep, 0..1024
            shift = span * e / 1024;
            int a = c0 > box0 ? c0 : box0, b = c2 < box1 ? c2 : box1;
            if (b > a) gfx_clip_set(a, c1, b - a, c3 - c1);
            else shift = -1;                                  // this piece of the frame misses the box
        }
        for (int pass = sm_slide_on ? 0 : 1; pass < 2 && shift >= 0; pass++) {
            int first = (pass ? sm_scroll : sm_slide_from * SM_ROWS);
            int dx = !sm_slide_on ? 0 : pass ? sm_slide_dir * (span - shift) : -sm_slide_dir * shift;
            for (int k = first * SM_COLS; k < n && k < (first + SM_ROWS) * SM_COLS; k++) {
                int r = k / SM_COLS - first, c = k % SM_COLS;
                const char* app = sm_list[sm_tab][sm_hits[k]].name;
                int live = pass && !sm_slide_on;              // no hover on a moving page
                sm_tile(gx + c * SM_TILE_W + dx, gy + r * SM_TILE_H, app, app,
                        live && under == sm_hits[k], live && down && under == sm_hits[k]);
            }
        }
        if (sm_slide_on) gfx_clip_set(c0, c1, c2 - c0, c3 - c1);
    }

    // --- The pages: two arrows and the dots between them ---
    {
        int lx, rx, dx, py, page = sm_page();
        sm_pager_place(pages, &lx, &rx, &dx, &py);
        sm_pg_arrow(lx, py, -1, page > 0, under == SM_PRESS_PREV, down && under == SM_PRESS_PREV);
        sm_pg_arrow(rx, py, 1, page < pages - 1, under == SM_PRESS_NEXT, down && under == SM_PRESS_NEXT);
        // the line, broken around the dots (8 px of room at each side)
        sm_separator_gap(x + 10, y + SM_SEP_Y, SM_W - 20, dx - 8, dx + pages * SM_DOT_GAP + 8);
        for (int i = 0; i < pages; i++) sm_pg_dot(dx + i * SM_DOT_GAP + SM_DOT_GAP / 2, y + SM_SEP_Y + 1, i == page);
    }

    // --- Shutdown (it was Exit), grey: the first click asks to confirm ---
    int armed = (ticks() < sm_exit_armed_until);
    sm_aqua(x + SM_EXIT_X, y + SM_EXIT_Y, SM_EXIT_W, SM_EXIT_H, SM_TILE_REST,
            armed ? "Confirm" : "Shutdown", 0xFF101418, down && under == SM_PRESS_EXIT);
}

static uint32_t sm_theme_hash(void) {
    const uint8_t* p = (const uint8_t*)&active_theme;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < sizeof(active_theme); i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static void render_start_menu(int mouse_x, int mouse_y) {
    // Zona dello strato fisso: il menu piu' la sua ombra, tagliata dallo schermo
    int bx = sm_x - SM_SHADOW - 2, by = sm_y - SM_SHADOW + 2;
    int bw = SM_W + 2 * (SM_SHADOW + 2), bh = SM_H + 2 * SM_SHADOW + 4;
    if (bx < 0) { bw += bx; bx = 0; }
    if (by < 0) { bh += by; by = 0; }
    if (bx + bw > fb_width)  bw = fb_width - bx;
    if (by + bh > fb_height) bh = fb_height - by;

    uint32_t th = sm_theme_hash();
    int valid = sm_bg_ok && sm_bg_x == bx && sm_bg_y == by &&
                sm_bg_w == bw && sm_bg_h == bh && sm_bg_theme == th;

    if (valid) {
        // only inside the clip, as everything else drawn in a partial frame
        int r0 = gfx_cy0 > by ? gfx_cy0 - by : 0, r1 = gfx_cy1 < by + bh ? gfx_cy1 - by : bh;
        int c0 = gfx_cx0 > bx ? gfx_cx0 - bx : 0, c1 = gfx_cx1 < bx + bw ? gfx_cx1 - bx : bw;
        for (int r = r0; r < r1; r++) {
            uint32_t* dst = &backbuffer[(by + r) * fb_width + bx];
            uint32_t* src = &sm_bg[r * bw];
            for (int c = c0; c < c1; c++) dst[c] = src[c];
        }
    } else {
        sm_draw_static(sm_x, sm_y);
        // Si memorizza PRIMA di aggiungere cio' che si muove
        if (bw * bh > sm_bg_cap) {
            if (sm_bg) free(sm_bg);
            sm_bg = (uint32_t*)malloc((size_t)bw * bh * 4);
            sm_bg_cap = sm_bg ? bw * bh : 0;
        }
        if (sm_bg) {
            for (int r = 0; r < bh; r++) {
                uint32_t* src = &backbuffer[(by + r) * fb_width + bx];
                uint32_t* dst = &sm_bg[r * bw];
                for (int c = 0; c < bw; c++) dst[c] = src[c];
            }
            sm_bg_ok = 1;
            sm_bg_x = bx; sm_bg_y = by; sm_bg_w = bw; sm_bg_h = bh;
            sm_bg_theme = th;
        }
    }

    sm_draw_dynamic(mouse_x, mouse_y);
}

// ---- elenco, apertura, tastiera, click (dal kernel) ---------------------------

// The two lists, read again at every opening (always current), with no
// fixed limit: the folder is read with room for 128 names, then twice as
// many until they all fit.
static void sm_list_add(int t, const char* name, const char* dir) {
    if (sm_list_n[t] == sm_list_cap[t]) {
        int c = sm_list_cap[t] ? sm_list_cap[t] * 2 : 32;
        sm_entry_t* e = (sm_entry_t*)realloc(sm_list[t], sizeof(sm_entry_t) * c);
        if (!e) return;
        sm_list[t] = e;
        sm_list_cap[t] = c;
    }
    sm_entry_t* e = &sm_list[t][sm_list_n[t]++];
    strncpy(e->name, name, SM_NAME - 1);
    e->name[SM_NAME - 1] = '\0';
    strcpy(e->path, dir);
    if (strlen(dir) + strlen(name) + 6 <= sizeof(e->path)) strcat(e->path, name);
    strcat(e->path, ".edxi");
}

// The names of the .edxi files in dir (without ".edxi"); a malloc'd block
// of SM_NAME-wide names (free it), how many in *n
static char* sm_read_dir(const char* dir, int* n) {
    int cap = 128;
    for (;;) {
        char* names = (char*)malloc((size_t)cap * SM_NAME);
        if (!names) { *n = 0; return 0; }
        int got = list_dir(dir, names, SM_NAME, cap);
        if (got < cap) {
            int k = 0;
            for (int i = 0; i < got; i++) {
                char* nm = names + i * SM_NAME;
                int len = (int)strlen(nm);
                if (len < 5 || strcmp(nm + len - 5, ".edxi") != 0) continue;   // their folders too
                nm[len - 5] = '\0';
                if (k != i) memmove(names + k * SM_NAME, nm, SM_NAME);
                k++;
            }
            *n = k;
            return names;
        }
        free(names);
        cap *= 2;                                         // it was full: read again, wider
    }
}

// The System tab's order: these first, as they always were; then the
// others alphabetically
static int sm_sys_rank(const char* name) {
    static const char* first[] = { "terminal", "files", "settings" };
    for (int i = 0; i < 3; i++) if (strcmp(name, first[i]) == 0) return i;
    return 3;
}
static int sm_before(int t, const sm_entry_t* a, const sm_entry_t* b) {
    if (t == 1) {
        int ra = sm_sys_rank(a->name), rb = sm_sys_rank(b->name);
        if (ra != rb) return ra < rb;
    }
    // alphabetical as the names are shown, not by character codes (06-12-2026:
    // capitals came first, "ID3" and "TanksRT" before "app", and the order
    // looked random)
    const char* p = a->name;
    const char* q = b->name;
    for (;; p++, q++) {
        int x = (unsigned char)*p, y = (unsigned char)*q;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x == '_') x = ' ';
        if (y == '_') y = ' ';
        if (x != y || !x) return x < y;
    }
}

static void start_menu_load_apps(void) {
    for (int t = 0; t < 2; t++) {
        sm_list_n[t] = 0;
        int n;
        char* names = sm_read_dir(t == 0 ? "/apps" : "/system/sys_apps", &n);
        for (int i = 0; i < n; i++) {
            const char* nm = names + i * SM_NAME;
            if (t == 1) {
                // a system program is shown if it has a window (header byte 4),
                // or is the terminal; not the shell (a part of the terminal),
                // nor Info (its credits are in Settings > About), and Install
                // only when running from the stick
                if (strcmp(nm, "info") == 0) continue;
                if (strcmp(nm, "install") == 0 && !sm_is_live()) continue;
                if (strcmp(nm, "terminal") != 0) {
                    char path[96];
                    strcpy(path, "/system/sys_apps/");
                    strcat(path, nm);
                    strcat(path, ".edxi");
                    unsigned char head[16];
                    if (load_file_part(path, head, 0, 16, 0) != 16 || head[4] != 1) continue;
                }
            }
            sm_list_add(t, nm, t == 0 ? "/apps/" : "/system/sys_apps/");
        }
        free(names);
        // in order (by insertion: a few dozen)
        for (int i = 1; i < sm_list_n[t]; i++) {
            sm_entry_t tmp = sm_list[t][i];
            int j = i - 1;
            while (j >= 0 && sm_before(t, &tmp, &sm_list[t][j])) { sm_list[t][j + 1] = sm_list[t][j]; j--; }
            sm_list[t][j + 1] = tmp;
        }
    }
}

// The menu's icons drawn once while the desktop starts (05-12-2026): the
// boot screen stays until the desktop's first frame, so the time goes
// there, and the menu opens at once the first time too. Apps added later
// get their icon when the menu first shows them.
#ifdef DE_TRACE
// A diagnostic build (-DDE_TRACE, for os_debug.iso): a line in the kernel's
// log for every icon and tile the menu prepares
static void de_step(const char* step);
static void de_trace(const char* what, const char* name) {
    char line[100];
    strcpy(line, what);
    int k = (int)strlen(line);
    for (int i = 0; name[i] && i < 60; i++) line[k++] = name[i];
    line[k] = '\0';
    de_step(line);
}
#else
#define de_trace(what, name) ((void)0)
#endif

static void sm_preload(void) {
    start_menu_load_apps();
    de_trace("menu: lists read", "");
    sm_title_prepare();          // the title too (06-12-2026: it was drawn at the first opening)
    de_trace("menu: title drawn", "");
    for (int t = 0; t < 2; t++)
        for (int i = 0; i < sm_list_n[t]; i++) {
            de_trace("menu: icon ", sm_list[t][i].name);
            sm_icon(sm_list[t][i].name);
            // the tiles' pictures too, so the first passage of the mouse is smooth
            de_trace("menu: tiles ", sm_list[t][i].name);
            sm_tile_picture(sm_list[t][i].name, sm_list[t][i].name, 0);
            sm_tile_picture(sm_list[t][i].name, sm_list[t][i].name, 1);
        }
}

static void start_menu_open(void) {
    // In the middle of the screen (26-11-2026: before, above the Main button);
    // since 06-12-2026 in the middle of the room between the top bar and the
    // dock, so the taller menu clears the dock on a 600-line screen too
    sm_x = (fb_width - SM_W) / 2;
    int room_top = PANEL_BAR_H, room_bot = taskbar_panel_top();
    sm_y = room_top + (room_bot - room_top - SM_H) / 2;
    if (sm_y < room_top + 2) sm_y = room_top + 2;
    sm_query[0] = '\0';
    sm_scroll = 0;
    sm_tab = 0;                // it opens on the applications
    start_menu_load_apps();
    sm_bg_ok = 0;              // lo strato fisso va ridisegnato
    sm_exit_armed_until = 0;
    sm_press = SM_PRESS_NONE;
    sm_open = 1;
}

static void start_menu_close(void) {
    sm_open = 0;
    sm_slide_on = 0;
    sm_exit_armed_until = 0;
    sm_press = SM_PRESS_NONE;
}

// Starts a program. Byte 4 of the EDXI header: 1 an app with a window, 0 a
// terminal app, which has no window of its own: it runs in a terminal, in
// place of the shell.
static void launch_edxi(const char* path) {
    unsigned char head[16];
    // The terminal has a terminal app's header too (it is also the console),
    // but it opens its own window: wrapping it would make two terminals
    // (pinned on the dock, it came up inside another one)
    if (strcmp(path, "/system/sys_apps/terminal.edxi") == 0) { launch_app(path); return; }
    if (load_file_part(path, head, 0, 16, 0) == 16 && head[4] == 0) {
        char cmd[96];
        strcpy(cmd, "terminal ");
        strcat(cmd, path);
        launch_app_args("/system/sys_apps/terminal.edxi", cmd);
    } else {
        launch_app(path);
    }
}

// Chiude il menu e avvia il programma idx della scheda mostrata
static void start_menu_launch(int idx) {
    char path[96];
    strcpy(path, sm_list[sm_tab][idx].path);
    start_menu_close();
    launch_edxi(path);
}

// The keyboard while the menu is open: typing goes into the search, Enter
// starts the first app found, Esc closes the menu. ch is the character the
// kernel made of the key with the layout in use.
static void start_menu_key(uint8_t sc, int ch) {
    if (sc == 0x01) { start_menu_close(); return; }              // Esc
    sm_slide_on = 0;                                             // the search shows its first page at once

    char c = (char)ch;
    int n = 0;
    while (sm_query[n]) n++;

    if (c == '\b') {
        if (n > 0) sm_query[n - 1] = '\0';
        sm_scroll = 0;
    } else if (c == '\n') {
        if (sm_filter() > 0) start_menu_launch(sm_hits[0]);
    } else if ((unsigned char)c >= 32 && (unsigned char)c != 127 && n < SM_QUERY_MAX) {
        sm_query[n] = c;
        sm_query[n + 1] = '\0';
        sm_scroll = 0;
    }
}

// Pressione dentro il menu. La barra di scorrimento risponde subito; per tutto
// il resto ci si limita a ricordare cosa e' stato premuto, e il disegno lo
// mostra scurito. L'azione vera avviene al rilascio, in start_menu_release().
static void start_menu_click(int mouse_x, int mouse_y) {
    sm_press = sm_target_at(mouse_x, mouse_y);
}

// Rilascio del tasto del mouse. La voce premuta si apre solo se il puntatore
// e' ancora sopra di lei: chi si accorge di aver sbagliato puo' spostarsi
// fuori prima di lasciare il tasto, e non succede nulla.
static void start_menu_release(int mouse_x, int mouse_y) {
    if (sm_press == SM_PRESS_NONE || !sm_open) return;
    int pressed = sm_press;
    sm_press = SM_PRESS_NONE;
    if (sm_target_at(mouse_x, mouse_y) != pressed) return;

    if (pressed >= 0) {
        start_menu_launch(pressed);
    } else if (pressed == SM_PRESS_TAB_APPS || pressed == SM_PRESS_TAB_SYS) {
        int t = pressed == SM_PRESS_TAB_SYS;
        if (t != sm_tab) { sm_tab = t; sm_scroll = 0; sm_query[0] = '\0'; sm_slide_on = 0; }   // a new search in the other tab
    } else if (pressed == SM_PRESS_PREV || pressed == SM_PRESS_NEXT) {
        int page = sm_page() + (pressed == SM_PRESS_NEXT ? 1 : -1);
        if (page >= 0 && page < sm_pages(sm_filter())) {
            sm_slide_from = sm_page();
            sm_slide_dir = pressed == SM_PRESS_NEXT ? 1 : -1;
            sm_slide_t0 = ticks();
            sm_slide_on = 1;
            sm_scroll = page * SM_ROWS;
            sm_area();
        }
    } else if (pressed == SM_PRESS_EXIT) {
        // Il primo rilascio chiede conferma per tre secondi, il secondo spegne
        if (ticks() < sm_exit_armed_until) power_off();
        sm_exit_armed_until = ticks() + 300;
    }
}

static int sm_inside(int mx, int my) {
    return mx >= sm_x && mx < sm_x + SM_W && my >= sm_y && my < sm_y + SM_H;
}

// Il pulsante Main (or the logo), con la stessa geometria con cui lo
// disegna render_taskbar
static int main_button_hit(int mx, int my) {
    int tb_x = (fb_width - taskbar_w) / 2;
    int start_x = tb_x + 7 + SHELF_PAD, tb_y = taskbar_content_y();
    if (logo_ready())
        return mx >= start_x && mx < start_x + logo_w && my >= logo_bottom() - logo_h && my < logo_bottom();
    return mx >= start_x && mx <= start_x + 80 && my >= tb_y && my <= tb_y + 26;
}

// The logo, drawn once: first small, to find where its shapes are in the
// square of the file (most of it is empty), then at the size that makes
// them logo_target_h tall, cropped to them. Faint pixels (the far end of the
// shadow) do not count for the crop.
static int logo_box(const uint32_t* px, int n, int* x0, int* y0, int* x1, int* y1) {
    *x0 = *y0 = n; *x1 = *y1 = -1;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if ((px[y * n + x] >> 24) > 24) {
                if (x < *x0) *x0 = x;
                if (x > *x1) *x1 = x;
                if (y < *y0) *y0 = y;
                if (y > *y1) *y1 = y;
            }
    return *x1 >= *x0;
}

// Draws the image at path once, cropped to its shapes and target_h tall
// (see logo_box): into *px (w x h, straight alpha). 1 if it worked.
static int icon_render(const char* path, int target_h, uint32_t** px, int* w, int* h) {
    const int probe = 128;
    uint32_t* p = (uint32_t*)malloc(probe * probe * 4);
    if (!p) return 0;
    int x0, y0, x1, y1;
    if (!image_render_file(path, (unsigned int*)p, probe, probe) || !logo_box(p, probe, &x0, &y0, &x1, &y1)) { free(p); return 0; }
    free(p);
    int n = probe * target_h / (y1 - y0 + 1);          // the square that makes it that tall
    if (n < 16 || n > 1024) return 0;
    p = (uint32_t*)malloc((unsigned)n * n * 4);
    if (!p) return 0;
    if (!image_render_file(path, (unsigned int*)p, n, n) || !logo_box(p, n, &x0, &y0, &x1, &y1)) { free(p); return 0; }
    *w = x1 - x0 + 1;
    *h = y1 - y0 + 1;
    *px = (uint32_t*)malloc((unsigned)*w * *h * 4);
    if (*px)
        for (int y = 0; y < *h; y++)
            for (int x = 0; x < *w; x++) (*px)[y * *w + x] = p[(y0 + y) * n + x0 + x];
    free(p);
    return *px != 0;
}

static void logo_prepare(void) {
    logo_state = icon_render(LOGO_SMALL_PATH, logo_target_h, &logo_px, &logo_w, &logo_h) ||
                 icon_render(LOGO_PATH, logo_target_h, &logo_px, &logo_w, &logo_h) ? 1 : -1;
}

// The apps' icon on the dock: for now one for all (APP_ICON_PATH), until
// each app has its own. As tall as the logo, inside a box as wide as the
// logo (the drawing may be narrower), standing where the logo stands.
static int appicon_ready(void) {
    if (!appicon_state) {
        appicon_state = -1;
        if (logo_ready() && icon_render(APP_ICON_PATH, logo_h, &appicon_px, &appicon_w, &appicon_h)) {
            if (appicon_w > logo_w) { free(appicon_px); appicon_px = 0; }   // never wider than its box
            else appicon_state = 1;
        }
    }
    return appicon_state > 0;
}

// An icon that fits the logo's box: as tall as the logo, or narrower than
// the box if the drawing is wide (then it is drawn again, less tall)
static int icon_render_fit(const char* path, uint32_t** px, int* w, int* h) {
    if (!icon_render(path, logo_h, px, w, h)) return 0;
    if (*w <= logo_w) return 1;
    int th = logo_h * logo_w / *w;
    free(*px);
    *px = 0;
    return icon_render(path, th, px, w, h) && *w <= logo_w;
}

static void rbox_forget(void);
static void app_icons_forget(void) {
    for (int i = 0; i < app_icon_count; i++) if (app_icons[i].px) free(app_icons[i].px);
    app_icon_count = 0;
    rbox_forget();                       // the robots' box, made at the same size
}

// Draws an icon (straight alpha) at x, y; darker when dim
static void icon_draw(const uint32_t* px, int w, int h, int x, int y, int dim) {
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            uint32_t v = px[r * w + c];
            int a = (int)(v >> 24);
            if (!a) continue;
            if (dim) {
                int R = ((v >> 16) & 255) * 3 / 4, G = ((v >> 8) & 255) * 3 / 4, B = (v & 255) * 3 / 4;
                v = (uint32_t)R << 16 | (uint32_t)G << 8 | (uint32_t)B;
            }
            if (a == 255) draw_pixel(x + c, y + r, v | 0xFF000000u);
            else blend_pixel(x + c, y + r, v | 0xFF000000u, a);
        }
    }
}

// ============================================================================
// SHADOWS THAT FOLLOW THE ICON
// Each icon casts its own shadow on the marble, made from its shape once
// and kept (keyed by its pixels): every column of almost opaque pixels
// (faint ones are the soft shadows some drawings carry inside) drops a bit
// of shade on the ground below. The ground is the icon's lowest opaque row;
// a column touching it gives a small dark shade, one floating above it a
// wider, fainter one (the higher, the softer). So the logo's bars and disc
// each cast their own, a wide icon one long shadow. Behind (up, in
// perspective) the shade reaches further than in front.
// ============================================================================
#define ISH_PAD    12       // the map's room left and right of the icon
#define ISH_BACK   8        // rows behind the ground line
#define ISH_FRONT  3        // rows in front of it (the slab's edge is near)
#define ISH_ALPHA  90       // a touching wide object's darkest shade
#define ISH_CACHE  20
typedef struct { const uint32_t* px; uint8_t* map; int mw, ground; } icon_shadow_t;
static icon_shadow_t ish[ISH_CACHE];
static int ish_n = 0;

static void icon_shadows_forget(void) {
    for (int i = 0; i < ish_n; i++) if (ish[i].map) free(ish[i].map);
    ish_n = 0;
}

static icon_shadow_t* icon_shadow(const uint32_t* px, int w, int h) {
    for (int i = 0; i < ish_n; i++) if (ish[i].px == px) return &ish[i];
    if (ish_n == ISH_CACHE) icon_shadows_forget();
    icon_shadow_t* s = &ish[ish_n++];
    s->px = px; s->map = 0; s->mw = w + 2 * ISH_PAD; s->ground = -1;
    // the ground: the lowest row with an almost opaque pixel
    for (int r = h - 1; r >= 0 && s->ground < 0; r--)
        for (int c = 0; c < w; c++)
            if ((px[r * w + c] >> 24) >= 160) { s->ground = r; break; }
    if (s->ground < 0) return s;
    int mh = ISH_BACK + ISH_FRONT + 1;
    static float acc[(1024 + 2 * ISH_PAD) * (ISH_BACK + ISH_FRONT + 1)];
    if (s->mw > 1024 + 2 * ISH_PAD) return s;
    for (int i = 0; i < s->mw * mh; i++) acc[i] = 0;
    for (int c = 0; c < w; c++) {
        int r = s->ground;
        while (r >= 0 && (px[r * w + c] >> 24) < 160) r--;
        if (r < 0) continue;                              // nothing solid here
        float d = (float)(s->ground - r);                  // height above the ground
        float k = 1.0f / (1.0f + d / 8.0f);                // fainter when higher
        float rx = 1.6f + d * 0.45f;                       // and wider
        float rb = 3.0f + d * 0.30f, rf = 2.2f + d * 0.10f;
        if (rb > ISH_BACK) rb = ISH_BACK;
        if (rf > ISH_FRONT) rf = ISH_FRONT;
        // a smooth bump across, (1 - t^2)^2, scaled so a row of columns
        // side by side adds up to k (a wide object is evenly dark)
        int ir = (int)rx + 1;
        float sum = 0;
        for (int dx = -ir; dx <= ir; dx++) { float t = dx / rx; if (t * t < 1) sum += (1 - t * t) * (1 - t * t); }
        if (sum <= 0) continue;
        for (int dy = -ISH_BACK; dy <= ISH_FRONT; dy++) {
            float t = dy < 0 ? -dy / rb : dy / rf;
            if (t >= 1) continue;
            float vy = (1 - t * t) * (1 - t * t);
            for (int dx = -ir; dx <= ir; dx++) {
                float u = dx / rx;
                if (u * u >= 1) continue;
                acc[(dy + ISH_BACK) * s->mw + ISH_PAD + c + dx] += k * vy * (1 - u * u) * (1 - u * u) / sum;
            }
        }
    }
    s->map = (uint8_t*)malloc((unsigned)s->mw * mh);
    if (s->map)
        for (int i = 0; i < s->mw * mh; i++) {
            float a = acc[i] * ISH_ALPHA;
            s->map[i] = a > 255 ? 255 : (uint8_t)a;
        }
    return s;
}

// The shadow of an icon drawn (w x h) at x, y: draw it before the icon
static void icon_shadow_draw(const uint32_t* px, int w, int h, int x, int y) {
    icon_shadow_t* s = icon_shadow(px, w, h);
    if (!s->map) return;
    int ox = x - ISH_PAD, oy = y + s->ground - ISH_BACK;
    for (int r = 0; r < ISH_BACK + ISH_FRONT + 1; r++)
        for (int c = 0; c < s->mw; c++) {
            int a = s->map[r * s->mw + c];
            if (a) blend_pixel(ox + c, oy + r, 0xFF203040, a);
        }
}



// ============================================================================
// FINESTRE DELLE APP (superfici condivise)
// Ogni app disegna la propria finestra da sola, nella sua superficie, e ci
// avvisa con un messaggio WIN_SHOW. Qui si tiene dove sta ogni finestra, in
// che ordine e in che stato (minimizzata, massimizzata), e si disegna la
// cornice: ombra, barra del titolo con il vassoio e il titolo, i tre
// pulsanti, l'angolo di ridimensionamento. Tutto copiato dal kernel, con le
// sue misure: la tela parte da (1, 32) e la cornice e' larga 1 pixel ai lati
// e sotto. La misura la decide l'app (intestazione della superficie); il
// desktop gliene chiede una nuova con WIN_RESIZE.
// Mouse e tasti tornano all'app come messaggi, con le coordinate relative
// alla tela; WIN_FOCUS le dice se la sua finestra e' in primo piano.
// ============================================================================
// The windows: a table that grows (de_wins_grow), no fixed number since
// 29-11-2026. DE_MAX_WINS is its size now (arrays sized with it are VLAs).
#define DE_MAX_WINS de_cap
#define WIN_BORDER   1      // cornice ai lati e sotto
#define WIN_TITLE_H  (WIN_TITLE_BAR + 2)   // from the window's top edge to its content (gfx.h)
// The apps (the library) count a window's height as its content plus 33,
// as in the kernel's days (a title of 32): every height exchanged with an
// app (WIN_RESIZE, the minimum in the header) goes through these. Widths
// are the same for both (content plus the two borders).
#define APP_FRAME_H  33
static int app_h_from_de(int oh) { return oh - (WIN_TITLE_H + WIN_BORDER) + APP_FRAME_H; }
static int de_h_from_app(int h)  { return h - APP_FRAME_H + WIN_TITLE_H + WIN_BORDER; }

typedef struct {
    int used;
    int surf;               // numero della superficie
    int pid;                // l'app a cui mandare gli eventi
    int x, y;               // angolo della cornice
    int created;            // ordine di apertura: i pulsanti della taskbar lo seguono
    int is_minimized, is_maximized;
    int prev_x, prev_y, prev_w, prev_h;   // la misura da ripristinare
    int focused;            // ultimo WIN_FOCUS mandato
    int shown_w, shown_h;   // the size at its last frame: a change redraws everything
    char app[24];           // the app's name (its file without .edxi): its dock icon
    uint32_t sa, sbytes;    // where its surface is and how big (the kernel says:
                            // surface_where; it moves when the app resizes it)
} de_win_t;

// What to redraw (see WHAT TO REDRAW, further down)
static void damage_all(void);
static void damage(int x, int y, int w, int h);

static de_win_t* de_wins = 0;
static int* de_order = 0;           // de_order[0] e' in primo piano
static int de_cap = 0;

// Room for more windows: the table doubles (16 at first). 0 without memory.
static int de_wins_grow(void) {
    int n = de_cap ? 2 * de_cap : 16;
    de_win_t* w = (de_win_t*)realloc(de_wins, (size_t)n * sizeof(de_win_t));
    if (!w) return 0;
    de_wins = w;
    int* o = (int*)realloc(de_order, (size_t)n * sizeof(int));
    if (!o) return 0;
    de_order = o;
    for (int i = de_cap; i < n; i++) {
        for (int k = 0; k < (int)sizeof(de_win_t); k++) ((char*)&de_wins[i])[k] = 0;
        de_order[i] = 0;
    }
    de_cap = n;
    return 1;
}

// A window's surface: its header (a blank one while the kernel has not said
// where it is), the length of its rows and how many rows it has room for.
// The app writes the header: everything read from it is kept in bounds.
static surface_header_t* WHD(const de_win_t* w) {
    static surface_header_t blank;
    return w->sa ? SURF_HD(w->sa) : &blank;
}
static int win_stride(const de_win_t* w) {
    surface_header_t* h = WHD(w);
    int s = h->stride;
    if (s < 1) s = h->w;
    if (s < 1) s = 1;
    if (s > 8192) s = 8192;
    return s;
}
static int win_rows(const de_win_t* w) {
    if (w->sbytes <= 4096) return 0;
    return (int)((w->sbytes - 4096) / ((uint32_t)win_stride(w) * 4));
}
static int de_nwins = 0;
static int de_created = 0;
static int de_drag = -1;            // finestra trascinata, -1 = nessuna
static int de_drag_dx, de_drag_dy;
static int de_mouse_win = -1;       // finestra che riceve il mouse (premuto dentro)
static int de_resizing = -1;        // finestra di cui si trascina l'angolo
static int de_frame_w, de_frame_h;  // la misura nuova, mostrata dalla cornice
static int de_pressed_win = -1;     // pulsante della barra premuto: di chi,
static int de_pressed_btn = 0;      // e quale (1 chiudi, 2 massimizza, 3 minimizza)
static int de_menu_win = -1;        // finestra della tendina aperta, -1 nessuna
static int de_menu_idx = -1;        // e quale dei suoi menu (vedi MENU DELLA BARRA)
// THE ROBOTS (04-12-2026): as many as one wants, each in the robots' box
// on the dock (host -1) or on one app's tray (host = its window). Robot 1
// is always there and cannot be deleted; the others are numbered on (the
// highest + 1) and live only until the system goes off (nothing is saved).
typedef struct { int num; int host; } robot_t;
static robot_t* robots = 0;
static int robot_n = 0, robot_cap = 0;
static int robot_drag = -1;          // the robot being carried by the mouse, -1 none
static int robot_grab_dx = 0, robot_grab_dy = 0;
static int robots_open = 0;          // the robots' box's cloud is open (THE ROBOTS' BOX)
static int robot_menu = -1;          // the robot whose "Delete" cloud is open, -1 none
static int robots_right_press(void);

// The icon of window w_id on the dock: its app's own, else the generic one.
// 0 if there is none at all (then the name is written).
static int dock_icon_named(const char* name, const uint32_t** px, int* w, int* h) {
    if (name[0] && logo_ready()) {
        app_icon_t* a = 0;
        for (int i = 0; i < app_icon_count; i++)
            if (strcmp(app_icons[i].name, name) == 0) a = &app_icons[i];
        if (!a && app_icon_count < APP_ICON_CACHE) {
            a = &app_icons[app_icon_count++];
            strcpy(a->name, name);
            char path[64];
            strcpy(path, APP_ICONS_DIR);
            strcat(path, name);
            strcat(path, "/default.svg");
            a->px = 0;
            a->ok = icon_render_fit(path, &a->px, &a->w, &a->h);
        }
        if (a && a->ok) { *px = a->px; *w = a->w; *h = a->h; return 1; }
    }
    if (!appicon_ready()) return 0;
    *px = appicon_px; *w = appicon_w; *h = appicon_h;
    return 1;
}
static int dock_icon(int w_id, const uint32_t** px, int* w, int* h) {
    return dock_icon_named(de_wins[w_id].app, px, w, h);
}

// Misura della finestra, cornice compresa, dall'intestazione della
// superficie, tenuta dentro i limiti (l'app potrebbe scriverci qualunque cosa)
static void de_win_size(de_win_t* w, int* ow, int* oh) {
    surface_header_t* h = WHD(w);
    int cw = h->w, ch = h->h;
    int stride = win_stride(w), rows = win_rows(w);
    if (cw > stride) cw = stride;                  // never beyond its surface's pages
    if (ch > rows)   ch = rows;
    if (ch > fb_height) ch = fb_height;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    *ow = cw + 2 * WIN_BORDER;
    *oh = ch + WIN_TITLE_H + WIN_BORDER;
}

static int de_find_surf(int surf) {
    for (int i = 0; i < DE_MAX_WINS; i++)
        if (de_wins[i].used && de_wins[i].surf == surf) return i;
    return -1;
}

// La finestra in primo piano: la prima nell'ordine, se non e' minimizzata
static int de_active(void) {
    if (de_nwins == 0) return -1;
    int t = de_order[0];
    return de_wins[t].is_minimized ? -1 : t;
}

static void de_send(de_win_t* w, int type, uint32_t a, uint32_t b, uint32_t c) {
    msg_t m;
    m.type = type;
    m.data[0] = (uint32_t)w->surf;
    m.data[1] = a; m.data[2] = b; m.data[3] = c;
    msg_send(w->pid, &m);
}

// Dice a ogni app se la sua finestra e' in primo piano, solo quando cambia
static void de_update_focus(void) {
    int act = de_active();
    for (int i = 0; i < DE_MAX_WINS; i++) {
        if (!de_wins[i].used) continue;
        int f = (i == act);
        if (f != de_wins[i].focused) {
            de_wins[i].focused = f;
            de_send(&de_wins[i], WIN_FOCUS, (uint32_t)f, 0, 0);
        }
    }
}

static void de_raise(int idx) {
    int k = 0;
    while (k < de_nwins && de_order[k] != idx) k++;
    if (k == de_nwins) return;
    for (; k > 0; k--) de_order[k] = de_order[k - 1];
    de_order[0] = idx;
}

// In fondo all'ordine: la finestra minimizzata lascia il primo piano
static void de_lower(int idx) {
    int k = 0;
    while (k < de_nwins && de_order[k] != idx) k++;
    for (; k < de_nwins - 1; k++) de_order[k] = de_order[k + 1];
    de_order[de_nwins - 1] = idx;
}

static void de_win_new(int surf, int pid) {
    if (de_find_surf(surf) >= 0) return;
    int free_slot = -1;
    for (int i = 0; i < DE_MAX_WINS && free_slot < 0; i++) if (!de_wins[i].used) free_slot = i;
    if (free_slot < 0) {
        free_slot = de_cap;
        if (!de_wins_grow()) return;
    }
    for (int i = free_slot; i < DE_MAX_WINS; i++) {
        if (de_wins[i].used) continue;
        de_win_t* w = &de_wins[i];
        for (int k = 0; k < (int)sizeof(de_win_t); k++) ((char*)w)[k] = 0;
        w->used = 1;
        w->surf = surf;
        w->pid = pid;
        w->sa = surface_where(surf, &w->sbytes);
        w->created = de_created++;
        // The app's name, for its own icon on the dock
        proc_info_t* procs;
        int np = proc_list_all(&procs);
        for (int k = 0; k < np; k++)
            if (procs[k].pid == pid) { strncpy(w->app, procs[k].name, 23); w->app[23] = '\0'; }
        if (procs) free(procs);
        // Where it opens (04-12-2026): an alert (a dialog: the header's
        // kind) always in the middle of the screen; any other window in the
        // middle too, stepping down to the right only past the windows of its
        // own app already open (an app's child windows, a second copy), not
        // past every window on the screen
        int ow, oh;
        de_win_size(w, &ow, &oh);
        int step = 0;
        if (WHD(w)->kind != 1)
            for (int j = 0; j < DE_MAX_WINS; j++)
                if (j != i && de_wins[j].used && WHD(&de_wins[j])->kind != 1 &&
                    strcmp(de_wins[j].app, w->app) == 0) step++;
        w->x = (fb_width - ow) / 2 + 30 * (step % 6);
        w->y = (fb_height - 30 - oh) / 2 + 30 * (step % 6);
        if (w->x < 0) w->x = 0;
        if (w->y < 0) w->y = 0;
        for (int k = de_nwins; k > 0; k--) de_order[k] = de_order[k - 1];
        de_order[0] = i;
        de_nwins++;
        return;
    }
}

static void de_win_gone(int surf) {
    int idx = de_find_surf(surf);
    if (idx < 0) return;
    de_wins[idx].used = 0;
    int k = 0;
    while (k < de_nwins && de_order[k] != idx) k++;
    for (; k < de_nwins - 1; k++) de_order[k] = de_order[k + 1];
    de_nwins--;
    if (de_drag == idx) de_drag = -1;
    if (de_mouse_win == idx) de_mouse_win = -1;
    if (de_resizing == idx) de_resizing = -1;
    if (de_pressed_win == idx) de_pressed_win = -1;
    if (de_menu_win == idx) de_menu_win = de_menu_idx = -1;
    for (int r = 0; r < robot_n; r++)               // the app is gone: its robot goes back in the box
        if (robots[r].host == idx) robots[r].host = -1;
}

// ----------------------------------------------------------------------------
// Posizione dei tre pulsanti di finestra (copiata dal kernel). Quando la
// finestra e' massimizzata la sua barra del titolo scorre sotto il pannello,
// e i comandi migrano in alto a destra nel pannello stesso.
// Disegno, hover e click leggono tutti da qui.
// ----------------------------------------------------------------------------
// The three buttons are round, WIN_BTN across, WIN_BTN_STEP apart, 4 pixels
// above the bar's separator (26-11-2026: before they were ovals 24 x 20 on
// a taller bar)
#define WIN_BTN      18
#define WIN_BTN_STEP 23

static void window_btns(de_win_t* win, int* close_x, int* max_x, int* min_x, int* btn_y) {
    int ow, oh;
    de_win_size(win, &ow, &oh);
    if (win->is_maximized) {
        *close_x = fb_width - 6 - WIN_BTN;
        *btn_y   = (PANEL_BAR_H - WIN_BTN) / 2;
    } else {
        *close_x = win->x + ow - 5 - WIN_BTN;
        *btn_y   = win->y + WIN_TITLE_BAR - 4 - WIN_BTN;
    }
    *max_x = *close_x - WIN_BTN_STEP;
    *min_x = *close_x - 2 * WIN_BTN_STEP;
}

// Quale dei tre pulsanti sta sotto il punto: 1 chiudi, 2 massimizza,
// 3 minimizza, 0 nessuno
static int de_btn_at(de_win_t* w, int mx, int my) {
    int bx, mxx, mnx, by;
    window_btns(w, &bx, &mxx, &mnx, &by);
    if (my < by || my >= by + WIN_BTN) return 0;
    if (mx >= bx  && mx < bx + WIN_BTN)  return 1;
    if (mx >= mxx && mx < mxx + WIN_BTN) return 2;
    if (mx >= mnx && mx < mnx + WIN_BTN) return 3;
    return 0;
}

// La finestra (indice in de_wins) sotto il punto, -1 se nessuna.
// In *zone: 1 barra del titolo, 2 tela, 3 bordo, 4 angolo di
// ridimensionamento, 5 uno dei tre pulsanti.
static int de_win_at(int mx, int my, int* zone) {
    // I comandi della finestra massimizzata stanno nel pannello, sopra tutto
    int act = de_active();
    if (act >= 0 && de_wins[act].is_maximized && de_btn_at(&de_wins[act], mx, my)) {
        *zone = 5;
        return act;
    }
    for (int k = 0; k < de_nwins; k++) {
        de_win_t* w = &de_wins[de_order[k]];
        if (w->is_minimized) continue;
        int ow, oh;
        de_win_size(w, &ow, &oh);
        if (mx < w->x || mx >= w->x + ow || my < w->y || my >= w->y + oh) continue;
        if (!w->is_maximized && de_btn_at(w, mx, my)) *zone = 5;
        else if (!w->is_maximized && mx >= w->x + ow - 16 && my >= w->y + oh - 16) *zone = 4;
        else if (my < w->y + WIN_TITLE_H) *zone = 1;
        else if (mx >= w->x + WIN_BORDER && mx < w->x + ow - WIN_BORDER &&
                 my < w->y + oh - WIN_BORDER) *zone = 2;
        else *zone = 3;
        return de_order[k];
    }
    return -1;
}

// ----------------------------------------------------------------------------
// Ombra delle finestre (copiata dal kernel), precalcolata. L'intensita'
// dipende solo da quanto un pixel dista dal bordo della finestra, non dalle
// sue dimensioni: una sola tabella 13x13 vale per tutte le finestre.
// ----------------------------------------------------------------------------
#define SH_SIDE    8     // estensione ombre laterali
#define SH_BOT     12    // estensione ombra inferiore
#define SH_D       26    // intensita' massima (% di nero)
#define SH_TOP_OFF 6     // le ombre laterali partono qualche px piu' in basso
#define SH_REACH   12    // il maggiore fra SH_SIDE e SH_BOT

static uint8_t sh_tab[SH_REACH + 1][SH_REACH + 1];   // [dy][dx] -> % di nero
static int sh_ready = 0;

static int shadow_isqrt(int n) {
    if (n <= 0) return 0;
    int x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}

static void shadow_build(void) {
    for (int dy = 0; dy <= SH_REACH; dy++) {
        for (int dx = 0; dx <= SH_REACH; dx++) {
            int nx = dx * 100 / SH_SIDE;
            int ny = dy * 100 / SH_BOT;
            int nd = shadow_isqrt(nx * nx + ny * ny);
            int dark = 0;
            if ((dx || dy) && nd < 100) {
                int f = 100 - nd;                    // 100 al bordo, 0 al limite
                dark = SH_D * f / 100 * f / 100;     // caduta quadratica
            }
            sh_tab[dy][dx] = (uint8_t)dark;
        }
    }
    sh_ready = 1;
}

static void draw_window_shadow(int x, int y, int w, int h) {
    if (!sh_ready) shadow_build();

    int x0 = x - SH_REACH, x1 = x + w + SH_REACH;
    int y0 = y, y1 = y + h + SH_REACH;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fb_width)  x1 = fb_width;
    if (y1 > fb_height) y1 = fb_height;
    if (x0 < gfx_cx0) x0 = gfx_cx0;            // the clip rectangle
    if (y0 < gfx_cy0) y0 = gfx_cy0;
    if (x1 > gfx_cx1) x1 = gfx_cx1;
    if (y1 > gfx_cy1) y1 = gfx_cy1;

    for (int py = y0; py < y1; py++) {
        uint32_t* row = &backbuffer[py * fb_width];
        int dy = (py >= y + h) ? py - (y + h) + 1 : 0;

        // Accanto alla finestra le ombre laterali hanno un imbocco sfumato che
        // dipende solo dalla riga: si calcola una volta per riga, non per pixel.
        int fade = SH_SIDE;
        if (dy == 0) {
            int r = py - (y + SH_TOP_OFF);
            if (r < 0) continue;                  // primissime righe: nessuna ombra
            if (r < SH_SIDE) fade = r;
        }

        for (int px = x0; px < x1; px++) {
            // L'interno della finestra non va nemmeno visitato
            if (dy == 0 && px >= x && px < x + w) { px = x + w - 1; continue; }

            int dx = 0;
            if (px < x)           dx = x - px;
            else if (px >= x + w) dx = px - (x + w) + 1;

            int dark = sh_tab[dy][dx];
            if (fade < SH_SIDE) dark = dark * fade / SH_SIDE;
            if (dark <= 0) continue;

            uint32_t cp = row[px];
            uint32_t r = ((cp >> 16) & 0xFF) * (100 - dark) / 100;
            uint32_t g = ((cp >> 8)  & 0xFF) * (100 - dark) / 100;
            uint32_t b = (cp & 0xFF)         * (100 - dark) / 100;
            row[px] = 0xFF000000 | (r << 16) | (g << 8) | b;
        }
    }
}

// ----------------------------------------------------------------------------
// Vassoio a conca (copiato dal kernel: ellipse_cov, draw_tray). Sta nella
// barra del titolo e nella taskbar: e' la casa della mascotte, che qui non
// c'e' ancora.
// ----------------------------------------------------------------------------
static int ellipse_cov(int px, int py, int cx, int cy, int rx, int ry) {
    if (rx < 1 || ry < 1) return 0;
    int rr = rx * ry * 8;
    int hits = 0;
    for (int sy = 0; sy < 4; sy++) {
        int fy = (py * 8 + sy * 2 + 1) - (cy * 8 + 4);
        for (int sx = 0; sx < 4; sx++) {
            int fx = (px * 8 + sx * 2 + 1) - (cx * 8 + 4);
            long a = (long)fx * ry, b = (long)fy * rx;
            if (a * a + b * b <= (long)rr * rr) hits++;
        }
    }
    return hits * 255 / 16;
}

static void draw_tray(int cx, int base, uint32_t fill, uint32_t rim) {
    (void)fill;
    const int RX = 8, RY = 4, IRX = 7, IRY = 3, DY = 1;
    int cy = base - RY;

    static const short tray_metal[17] = {
        150, 198, 236, 255, 242, 208, 168, 134, 112,
        118, 138, 170, 206, 238, 250, 216, 176
    };

    for (int py = cy - RY - 1; py <= cy + RY + 1; py++) {
        for (int px = cx - RX - 1; px <= cx + RX + 1; px++) {
            int o = ellipse_cov(px, py, cx, cy, RX, RY);
            if (o <= 0) continue;
            int i = ellipse_cov(px, py, cx, cy - DY, IRX, IRY);
            int cov = o - i;
            if (cov <= 0) continue;

            // Sagoma rientrata di un pixel su entrambi i bordi: e' lo spessore
            // del filo scuro, lo stesso di mensola e mascotte.
            int o2 = ellipse_cov(px, py, cx, cy, RX - 1, RY - 1);
            int i2 = ellipse_cov(px, py, cx, cy - DY, IRX + 1, IRY + 1);
            int inr = o2 - i2;
            if (inr < 0) inr = 0;

            int col = px - (cx - RX);
            if (col < 0) col = 0;
            if (col > 16) col = 16;

            int v = tray_metal[col];
            uint32_t body = 0xFF000000 | (v << 16) | (v << 8) | v;

            blend_pixel(px, py, body, cov * inr / 255);
            if (inr < 255) blend_pixel(px, py, rim, cov * (255 - inr) / 255);
        }
    }
}


// ----------------------------------------------------------------------------
// MASCOTTE (copiata dal kernel: sample_ambient, visor_cov, draw_mascot,
// tray_hash, draw_tray_particles). Gli occhi si scambiano il colore con i
// secondi dell'orologio (ora.second), le particelle salgono con i battiti.
// ----------------------------------------------------------------------------
#define MASCOT_W 13
#define MASCOT_H 21
// ----------------------------------------------------------------------------
// Media di un rettangolo del backbuffer: e' cio' che una superficie riflettente
// "vede" in quella direzione. Va chiamato PRIMA di disegnarci sopra, altrimenti
// si campionerebbe se stessi e il colore si avvolgerebbe su se' stesso.
// ----------------------------------------------------------------------------
static void sample_ambient(int x, int y, int w, int h, int* r, int* g, int* b) {
    int sr = 0, sg = 0, sb = 0, n = 0;

    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= fb_height) continue;
        for (int px = x; px < x + w; px++) {
            if (px < 0 || px >= fb_width) continue;
            uint32_t c = backbuffer[py * fb_width + px];
            sr += (c >> 16) & 0xFF;
            sg += (c >> 8) & 0xFF;
            sb += c & 0xFF;
            n++;
        }
    }
    if (n == 0) { *r = 200; *g = 200; *b = 200; return; }
    *r = sr / n; *g = sg / n; *b = sb / n;
}
// ----------------------------------------------------------------------------
// Sagoma della visiera: spalle superiori appena raccordate e fondo a mezza
// ellisse. Serve una forma dedicata perche' un rettangolo arrotondato, per
// quanto tondo agli angoli, ha comunque il bordo inferiore dritto al centro.
// Supercampionata 4x4 come il resto dell'interfaccia; solo interi.
// ----------------------------------------------------------------------------
// split_y: riga in cui il rettangolo cede all'arco. E' un parametro a se'
// perche' altrimenti dipenderebbe dall'altezza, e allungare la maschera verso
// l'alto ne cambierebbe anche il mento.
static int visor_cov(int px, int py, int x, int y, int w, int h, int split_y) {
    int x0 = x * 8, x1 = (x + w) * 8;
    int y0 = y * 8;
    int cx8 = x0 + w * 4;
    int rx  = w * 4;                    // semilarghezza
    int topr = 24;                      // raccordo delle spalle: 3 px
    int split = split_y * 8;            // dove il rettangolo cede all'arco
    int ryb = (y + h) * 8 - split;      // semiasse verticale dell'arco
    if (rx < 1 || ryb < 1) return 0;

    int hits = 0;
    for (int sy = 0; sy < 4; sy++) {
        int fy = py * 8 + sy * 2 + 1;
        if (fy < y0) continue;

        for (int sx = 0; sx < 4; sx++) {
            int fx = px * 8 + sx * 2 + 1;
            if (fx < x0 || fx > x1) continue;

            if (fy <= split) {
                // Parte alta: rettangolo con le due spalle raccordate
                int dy = fy - (y0 + topr);
                if (dy < 0) {
                    int dl = fx - (x0 + topr);
                    int dr = fx - (x1 - topr);
                    if (dl < 0) { if (dl * dl + dy * dy > topr * topr) continue; }
                    else if (dr > 0) { if (dr * dr + dy * dy > topr * topr) continue; }
                }
                hits++;
            } else {
                // Parte bassa: quarto di ellisse, cosi' il mento e' curvo
                long a = (long)(fx - cx8) * ryb;
                long b = (long)(fy - split) * rx;
                long rr = (long)rx * ryb;
                if (a * a + b * b > rr * rr) continue;
                hits++;
            }
        }
    }
    return hits * 255 / 16;
}

// ----------------------------------------------------------------------------
// MASCOTTE: una capsula metallica con gli occhi che si scambiano il colore a
// ogni secondo. Prende la posizione dall'esterno perche' puo' vivere sulla
// taskbar, sul vassoio di una finestra o appesa al cursore.
// ----------------------------------------------------------------------------
static void draw_mascot(int bx2, int by2) {
    const uint32_t bot_edge = 0xFF6E6E6E;
    const uint32_t bot_core = 0xFFC8C8C8;

    int bw2 = MASCOT_W, bh2 = MASCOT_H;
    int sep_cx = bx2 + bw2 / 2;
    int brad = bw2 / 2;                 // meta' larghezza: calotte semicircolari

    
    // Profilo speculare lungo la larghezza. La differenza fra metallo e plastica
    // grigia sta tutta qui: la plastica schiarisce e scurisce una volta sola,
    // il metallo ha una luce viva vicino alla sorgente, un cuore scuro e una
    // SECONDA luce sul bordo opposto. Sono quei due picchi a farlo leggere come cromo.
    static const short metal[13] = {
        148, 196, 238, 255, 214, 158, 116,  96, 104, 132, 178, 222, 172
    };

    // Cosa riflette. Il centro della capsula prende cio' che le sta
    // direttamente sotto; i fianchi prendono la meta' corrispondente della
    // sua impronta allargata di un margine, cosi' la mascotte comincia a
    // tingersi gia' mentre si avvicina a qualcosa, prima di sovrapporvisi.
    // Il campionamento avviene PRIMA di disegnare corpo e alone, quindi legge
    // la scena pulita e non se stessa.
    const int REFL_M = 10;                       // margine di avvicinamento
    int lr, lg, lb, rr, rg, rb, ur, ug, ub;
    sample_ambient(bx2 - REFL_M,     by2 - REFL_M / 2,
                   REFL_M + bw2 / 2, bh2 + REFL_M,          &lr, &lg, &lb);
    sample_ambient(bx2 + bw2 / 2,    by2 - REFL_M / 2,
                   bw2 / 2 + REFL_M + 1, bh2 + REFL_M,      &rr, &rg, &rb);
    sample_ambient(bx2,              by2,
                   bw2,              bh2,                   &ur, &ug, &ub);

    // Bagliore dietro la mascotte. Sommando le coperture di capsule via via
    // piu' grandi si ottiene un alone che segue la sagoma alla stessa distanza
    // su ogni lato, invece di un cerchio che sui fianchi resterebbe largo e
    // sulle calotte stretto.
    // Va steso DOPO il campionamento dell'ambiente e PRIMA del corpo: altrimenti
    // la mascotte rifletterebbe il proprio alone e si schiarirebbe da sola.
    {
        const int GSPREAD = 6;    // quanto si allarga
        const int GMAX = 150;     // intensita' a ridosso del bordo

        for (int py = by2 - GSPREAD; py < by2 + bh2 + GSPREAD; py++) {
            for (int px = bx2 - GSPREAD; px < bx2 + bw2 + GSPREAD; px++) {
                // Sotto la sagoma non serve: la coprira' il corpo
                if (rrect_coverage(px, py, bx2, by2, bw2, bh2, brad) >= 250) continue;

                int acc = 0;
                for (int k = 1; k <= GSPREAD; k++)
                    acc += rrect_coverage(px, py, bx2 - k, by2 - k,
                                          bw2 + 2 * k, bh2 + 2 * k, brad + k);

                int s = acc / GSPREAD;
                if (s <= 0) continue;
                s = s * s / 255;                  // caduta quadratica
                int a = GMAX * s / 255;
                if (a > 1) blend_pixel(px, py, 0xFFB98CF5, a);
            }
        }
    }

    for (int py = by2; py < by2 + bh2; py++) {
        // Alle estremita' le calotte curvano via dalla sorgente e si spengono
        int t = (py - by2) * 255 / (bh2 - 1);
        int vshade = 255 - ((t < 40) ? (40 - t) * 2 : 0)
                         - ((t > 200) ? (t - 200) * 2 : 0);
        if (vshade < 150) vshade = 150;

        for (int px = bx2; px < bx2 + bw2; px++) {
            int cov = rrect_coverage(px, py, bx2, by2, bw2, bh2, brad);
            if (cov <= 0) continue;

            int inr = rrect_coverage(px, py, bx2 + 1, by2 + 1, bw2 - 2, bh2 - 2, brad - 1);

            int col = px - bx2;
            if (col < 0) col = 0;
            if (col > 12) col = 12;

            // Peso delle tre direzioni per questa colonna
            int wl = 0, wr = 0;
            if (col <= 3)      wl = (4 - col) * 64;
            else if (col >= 9) wr = (col - 8) * 64;
            int wu = 256 - wl - wr;

            int ar = (lr * wl + rr * wr + ur * wu) / 256;
            int ag = (lg * wl + rg * wr + ug * wu) / 256;
            int ab = (lb * wl + rb * wr + ub * wu) / 256;

            // Meta' riflesso, meta' grigio proprio: un metallo che riflettesse
            // al cento per cento perderebbe la sua identita' e cambierebbe
            // colore a ogni finestra che passa.
            int base = (bot_core >> 16) & 0xFF;
            ar = (ar + base) / 2;
            ag = (ag + base) / 2;
            ab = (ab + base) / 2;

            int lum = metal[col] * vshade / 255;
            int cr = ar * lum / 178;
            int cg = ag * lum / 178;
            int cb = ab * lum / 178;

            if (cr < 16) cr = 16;
            if (cr > 255) cr = 255;
            if (cg < 16) cg = 16;
            if (cg > 255) cg = 255;
            if (cb < 16) cb = 16;
            if (cb > 255) cb = 255;

            uint32_t body = 0xFF000000 | (cr << 16) | (cg << 8) | cb;

            blend_pixel(px, py, body, cov * inr / 255);
            if (inr < 255) blend_pixel(px, py, bot_edge, cov * (255 - inr) / 255);
        }
    }

    // Scintilla speculare: un solo pixel pieno sulla colonna piu' illuminata,
    // in alto. E' minuscola ma e' cio' che dice all'occhio "questa superficie
    // e' lucida", perche' solo una superficie levigata produce un punto netto.
    blend_pixel(bx2 + 3, by2 + 3, 0xFFFFFFFF, 200);
    blend_pixel(bx2 + 3, by2 + 4, 0xFFFFFFFF, 110);
    blend_pixel(bx2 + 4, by2 + 3, 0xFFFFFFFF, 90);


    // La maschera parte sopra la capsula e va larga quanto la sua parte
    // interna: il ritaglio piu' sotto le da' da solo la curvatura della
    // calotta, quindi copre tutto l'interno senza mai toccare il bordo.
    // Solo l'arco inferiore resta una forma sua.
    // Larghezza e mento identici a prima: ai fianchi ci pensa gia' il ritaglio
    // dentro la capsula. Cambia solo il bordo alto, che ora parte sopra il
    // corpo e prende da solo la curvatura della calotta.
    int vis_x = sep_cx - 8,  vis_w = 17;
    int vis_y = by2 - 2,     vis_h = 14;
    int vis_split = by2 + 7;            // stessa quota di prima: mento invariato

    for (int py = vis_y - 1; py < vis_y + vis_h + 1; py++) {
        for (int px = vis_x - 1; px < vis_x + vis_w + 1; px++) {
            // Ritagliata dentro la sagoma: sul bordo della capsula si ferma
            int in = rrect_coverage(px, py, bx2 + 1, by2 + 1, bw2 - 2, bh2 - 2, brad - 1);
            if (in <= 0) continue;

            int cv = visor_cov(px, py, vis_x, vis_y, vis_w, vis_h, vis_split);

            // Filo nero: e' la sagoma allargata di un pixel MENO la sagoma
            // vera. Piu' sottile di cosi' non si puo' fare, e resta morbido
            // perche' nasce dalla differenza di due coperture antialiasate.
            int out = visor_cov(px, py, vis_x - 1, vis_y - 1, vis_w + 2, vis_h + 2, vis_split + 1);
            if (out > cv) blend_pixel(px, py, 0xFF000000, (out - cv) * in / 255);

            //if (cv > 0) blend_pixel(px, py, 0xFFFFFFFF, cv * in / 255);
            if (cv > 0) {
                // Stesso profilo speculare del corpo, ma appena accennato:
                // e' la curva della riflessione a dire di che materiale e'
                // fatta una superficie, non il suo colore. Applicandola anche
                // qui, bianco e grigio diventano lo stesso metallo in due
                // finiture invece di due materiali diversi.
                int mc = px - bx2;
                if (mc < 0) mc = 0;
                if (mc > 12) mc = 12;

                // L'escursione va aperta sul serio: su un fondo quasi bianco
                // l'occhio distingue le differenze molto peggio che sui toni
                // medi, e trenta livelli spalmati su undici colonne finiscono
                // sotto la soglia di percezione.
                const int MASK_LO = 190;
                int sh = MASK_LO + (metal[mc] - 96) * (255 - MASK_LO) / 159;
                if (sh < 0) sh = 0;
                if (sh > 255) sh = 255;

                // La maschera raccoglie anche l'ambiente, come il corpo. Senza
                // questo, quando la mascotte riflette il colore di una finestra
                // il grigio cambia tinta e il bianco no: e i due tornano a
                // sembrare materiali diversi proprio quando si nota di piu'.
                int mr = (sh * 4 + ur) / 5;
                int mg = (sh * 4 + ug) / 5;
                int mb = (sh * 4 + ub) / 5;
                if (mr > 255) mr = 255;
                if (mg > 255) mg = 255;
                if (mb > 255) mb = 255;

                uint32_t mask = 0xFF000000 | (mr << 16) | (mg << 8) | mb;
                blend_pixel(px, py, mask, cv * in / 255);
            }
        }
    }
    // Occhi: due cerchi pieni nella calotta superiore, senza pupille.
    // Si scambiano rosso e verde a ogni secondo.
    uint32_t eye_l = (ora.second & 1) ? 0xFFF52A1C : 0xFF1C74F5;
    uint32_t eye_r = (ora.second & 1) ? 0xFF1C74F5 : 0xFFF52A1C;
    int eye_y = by2 + 6;

    fill_circle_aa(sep_cx - 3, eye_y, 2, eye_l);
    fill_circle_aa(sep_cx + 3, eye_y, 2, eye_r);
    
}

// Hash deterministico. Le traiettorie devono dipendere solo dal tempo e
// dall'indice: se fossero casuali a ogni fotogramma le particelle
// sfarfallerebbero invece di salire.
static unsigned tray_hash(int a) {
    unsigned h = (unsigned)a * 2654435761u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    return h;
}

// ----------------------------------------------------------------------------
// Particelle che salgono dalla conca del vassoio. Ognuna ha il proprio
// sfasamento, cosi' il flusso e' continuo invece che a ondate, e una deriva
// laterale che cresce con la quota, come una scintilla che si allarga salendo.
// ----------------------------------------------------------------------------
// The time of the frame being drawn, frame_ticks (declared with the Main
// menu's variables, which use it too): everything moving is drawn at the
// same instant, even across the rectangles of one frame (see WHAT TO REDRAW)
// The particles move one step every PARTICLE_STEP ticks, and only then is
// their place marked to redraw: between two steps they must stay where they
// are, or a rectangle redrawn over them for another reason (an app's new
// frame) would show them a little further on than the pixels around it
#define PARTICLE_STEP 6

static void draw_tray_particles(int cx, int base, int seed) {
    const int N    = 8;
    const int LIFE = 130;                 // tick di un ciclo completo
    const int RISE = 20;                  // quanto salgono, in pixel
    // La barra del titolo e' chiara (luminanza 204): un alone chiaro non ha
    // margine per schiarire e sparisce. Qui l'alone e' viola PROFONDO, che
    // contro la sabbia stacca di oltre cento punti, e il nucleo resta chiaro.
    // Cosi' la particella si legge come una gemma accesa invece che come un
    // velo. E' la stessa famiglia di viola della mascotte, solo piu' saturo.
    const uint32_t VIOLA  = 0xFF7C3AED;   // alone profondo
    const uint32_t NUCLEO = 0xFFF3E8FF;   // cuore quasi bianco

    for (int i = 0; i < N; i++) {
        unsigned h = tray_hash(seed * 977 + i * 131);

        int t = ((int)(frame_ticks / PARTICLE_STEP * PARTICLE_STEP % LIFE) + (int)(h % LIFE) + i * LIFE / N) % LIFE;
        int p = t * 255 / LIFE;           // avanzamento del ciclo, 0..255

        int y = base - 4 - p * RISE / 255;
        int x = cx + (((int)((h >> 8) & 7)) - 3) * p / 255;

        // Nasce in fretta, si spegne lentamente
        int a = (p < 60) ? (p * 255 / 60) : (255 - (p - 60) * 255 / 195);
        if (a <= 0) continue;
        a = a * (205 + (int)((h >> 16) & 50)) / 255;   // ogni scintilla ha la sua luce

        // Disco di circa cinque pixel: il colore passa dal nucleo chiaro al
        // viola della mascotte allontanandosi dal centro, e l'intensita' cala
        // con il quadrato della distanza. E' quel doppio gradiente, di tinta
        // e di luce insieme, a far sembrare la particella accesa invece che
        // semplicemente colorata.
        int nr = (NUCLEO >> 16) & 0xFF, ng = (NUCLEO >> 8) & 0xFF, nb = NUCLEO & 0xFF;
        int vr = (VIOLA  >> 16) & 0xFF, vg = (VIOLA  >> 8) & 0xFF, vb = VIOLA  & 0xFF;

        for (int oy = -3; oy <= 3; oy++) {
            for (int ox = -3; ox <= 3; ox++) {
                int d2 = ox * ox + oy * oy;
                if (d2 > 9) continue;

                int t = d2 * 255 / 9;              // 0 al centro, 255 al bordo
                int cr = nr + (vr - nr) * t / 255;
                int cg = ng + (vg - ng) * t / 255;
                int cb = nb + (vb - nb) * t / 255;

                int wgt = 255 - t;
                wgt = wgt * wgt / 255;             // caduta morbida

                blend_pixel(x + ox, y + oy,
                            0xFF000000 | (cr << 16) | (cg << 8) | cb,
                            a * wgt / 255);
            }
        }
    }
}


// ----------------------------------------------------------------------------
// THE ROBOTS ON THE WINDOWS. Bringing a robot onto an app's tray is the
// permission to use the artificial intelligence: the desktop tells the
// kernel, which checks it (syscall 85 marks each app that has one: since
// 04-12-2026 many apps can have one each; 41 named a single app). An app
// that wants a robot places a tray in its window (gui_robot_tray, an
// element like a button), and its surface header says where; the desktop
// draws the tray, the sparks and the robot there, on top of the app's
// pixels. The robots not on an app are in the robots' box on the dock: a
// click on it opens a cloud where they stand on their trays (THE ROBOTS'
// BOX, further down), from which they are carried to the apps.
// ----------------------------------------------------------------------------
static int robots_slot_pos(int r, int* x, int* y);   // in the box's cloud (further down)

static void robot_permit(int w, int on) {
    if (w < 0 || !de_wins[w].used) return;
    asm volatile ("int $0x80" : : "a"(85), "b"(de_wins[w].pid), "c"(on) : "memory");
}

// The robot on window w's tray, -1 none
static int robot_on(int w) {
    for (int r = 0; r < robot_n; r++) if (robots[r].host == w) return r;
    return -1;
}

// Robot r goes onto window w's tray (-1: back in the box). A robot already
// there goes back in the box (the app keeps its permission: one is there)
static void robot_set_host(int r, int w) {
    if (r < 0 || r >= robot_n) return;
    int old = robots[r].host;
    if (old == w) return;
    if (w >= 0) { int o = robot_on(w); if (o >= 0) robots[o].host = -1; }
    robots[r].host = w;
    if (old >= 0 && robot_on(old) < 0) robot_permit(old, 0);
    if (w >= 0) robot_permit(w, 1);
}

// A new robot in the box, numbered after the highest; its index, -1 if the
// memory is over. The list doubles when it is full: no fixed limit.
static int robot_add(void) {
    if (robot_n == robot_cap) {
        int c = robot_cap ? robot_cap * 2 : 8;
        robot_t* n = (robot_t*)realloc(robots, sizeof(robot_t) * c);
        if (!n) return -1;
        robots = n;
        robot_cap = c;
    }
    int num = 0;
    for (int r = 0; r < robot_n; r++) if (robots[r].num > num) num = robots[r].num;
    robots[robot_n].num = num + 1;
    robots[robot_n].host = -1;
    return robot_n++;
}

// Robot r goes away (never robot 1, the first): its app loses the permission
static void robot_remove(int r) {
    if (r <= 0 || r >= robot_n) return;
    int h = robots[r].host;
    robots[r].host = -1;
    if (h >= 0 && robot_on(h) < 0) robot_permit(h, 0);
    for (int k = r; k < robot_n - 1; k++) robots[k] = robots[k + 1];
    robot_n--;
    if (robot_drag == r) robot_drag = -1;
    else if (robot_drag > r) robot_drag--;
}

// Robot 1, at the start; nobody holds the old single permission
static void robots_init(void) {
    if (!robot_n) robot_add();
    asm volatile ("int $0x80" : : "a"(41), "b"(0) : "memory");
}

// Window i's tray, if it is shown: its center and base on the screen
static int window_tray(int i, int* cx, int* base) {
    de_win_t* w = &de_wins[i];
    if (!w->used || w->is_minimized) return 0;
    surface_header_t* h = WHD(w);
    if (h->magic != SURF_MAGIC || !h->tray_on) return 0;
    *cx = w->x + WIN_BORDER + h->tray_cx;
    *base = w->y + WIN_TITLE_H + h->tray_base;
    return 1;
}

static int window_has_tray(int i) { int a, b; return window_tray(i, &a, &b); }

// Where robot r stands (its top left): on its app's tray, in the box's
// cloud when that is open and shows it; 0 if it is not on the screen
static int robot_pos(int r, int* x, int* y) {
    int cx, base;
    if (robots[r].host >= 0) {
        if (!window_tray(robots[r].host, &cx, &base)) return 0;
        *x = cx - 6; *y = base - 24;
        return 1;
    }
    return robots_slot_pos(r, x, y);
}

static int robot_hit(int r, int mx, int my) {
    int x, y;
    if (!robot_pos(r, &x, &y)) return 0;
    return mx >= x && mx < x + MASCOT_W && my >= y && my < y + MASCOT_H;
}

// The tray of window idx, its sparks and its robot if it has one: over the
// app's pixels, right after them (a window above covers them)
static void draw_window_overlays(int idx) {
    int cx, base;
    if (!window_tray(idx, &cx, &base)) return;
    draw_tray(cx, base, 0xFFC8C8C8, 0xFF6E6E6E);
    draw_tray_particles(cx, base, idx + 1);
    int r = robot_on(idx);
    if (r >= 0 && r != robot_drag) draw_mascot(cx - 6, base - 24);
}

// A host closed, or took its tray away: its robot goes back in the box
// (and the permission with it)
static void taskbar_live_layer(void) {
    for (int r = 0; r < robot_n; r++) {
        int h = robots[r].host;
        if (h < 0) continue;
        if (!de_wins[h].used) { robots[r].host = -1; damage_all(); }
        else if (!de_wins[h].is_minimized && !window_has_tray(h)) { robot_set_host(r, -1); damage_all(); }
    }
}

// Robot r taken by the mouse
static void robot_grab(int r) {
    int x, y;
    if (!robot_pos(r, &x, &y)) return;
    robot_drag = r;
    robot_grab_dx = mouse_x - x;
    robot_grab_dy = mouse_y - y;
}

// A press on a robot standing on an app's tray: it is taken. 1 if so
static int robots_press_on_trays(void) {
    for (int r = 0; r < robot_n; r++)
        if (robots[r].host >= 0 && robot_hit(r, mouse_x, mouse_y)) { robot_grab(r); return 1; }
    return 0;
}

// Released: onto the nearest tray (centres within 40 pixels); anywhere
// else it goes back in the box
static void robot_release(void) {
    if (robot_drag < 0) return;
    int r = robot_drag;
    robot_drag = -1;
    int mcx = mouse_x - robot_grab_dx + MASCOT_W / 2;
    int mcy = mouse_y - robot_grab_dy + MASCOT_H / 2;
    int best = -1, bestd = 40 * 40;
    for (int i = 0; i < DE_MAX_WINS; i++) {
        int cx, base;
        if (!window_tray(i, &cx, &base)) continue;
        int dx = mcx - cx, dy = mcy - (base - 12);
        int d = dx * dx + dy * dy;
        if (d < bestd) { bestd = d; best = i; }
    }
    robot_set_host(r, best);
}

// ----------------------------------------------------------------------------
// I tre pulsanti della barra del titolo (copiato dal kernel)
// ----------------------------------------------------------------------------
static uint32_t darken75(uint32_t c) {
    return 0xFF000000
        | ((((c >> 16) & 0xFF) * 75 / 100) << 16)
        | ((((c >> 8) & 0xFF) * 75 / 100) << 8)
        |   ((c & 0xFF) * 75 / 100);
}

// The signs on the buttons: minus, plus, a cross, and "=" for restore,
// thin and engraved in the glass (a light line one pixel below, as cut
// into it; not under the mouse, where the sign turns white). Drawn as
// antialiased lines with round ends, in sixteenths of a pixel and integer
// maths only: 4 x 4 samples per pixel.
static void sign_line(int x0, int y0, int x1, int y1, int w, uint32_t col, int alpha) {
    int lo_x = (x0 < x1 ? x0 : x1) - w, hi_x = (x0 > x1 ? x0 : x1) + w;
    int lo_y = (y0 < y1 ? y0 : y1) - w, hi_y = (y0 > y1 ? y0 : y1) + w;
    int dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
    int r2 = w * w / 4;
    for (int py = lo_y >> 4; py <= hi_y >> 4; py++) {
        for (int px = lo_x >> 4; px <= hi_x >> 4; px++) {
            int hit = 0;
            for (int k = 0; k < 16; k++) {
                int sx = px * 16 + 2 + (k & 3) * 4, sy = py * 16 + 2 + (k >> 2) * 4;
                int t = (sx - x0) * dx + (sy - y0) * dy;     // where along the line
                int ex, ey;
                if (l2 == 0 || t <= 0) { ex = sx - x0; ey = sy - y0; }
                else if (t >= l2)      { ex = sx - x1; ey = sy - y1; }
                else { ex = sx - (x0 + dx * t / l2); ey = sy - (y0 + dy * t / l2); }
                if (ex * ex + ey * ey <= r2) hit++;
            }
            if (hit) blend_pixel(px, py, col, alpha * hit / 16);
        }
    }
}

// One sign, centered on the button at (bx, by): 0 minus, 1 plus, 2 cross,
// 3 restore ("=")
static void draw_sign(int bx, int by, int kind, uint32_t col, int engraved) {
    int cx = bx * 16 + WIN_BTN * 8, cy = by * 16 + WIN_BTN * 8;   // the center, in 1/16 px
    // Sized for the button (at 20 px: arm 3.8 px, cross 3.05, "=" 1.45
    // apart, 1.75 thick)
    const int A = 61 * WIN_BTN / 20, B = 49 * WIN_BTN / 20, E = 23 * WIN_BTN / 20;
    const int W = 28 * (WIN_BTN + 20) / 40;
    int seg[4][4];
    int n = 0;
    if (kind == 0 || kind == 1) { seg[n][0] = cx - A; seg[n][1] = cy; seg[n][2] = cx + A; seg[n][3] = cy; n++; }
    if (kind == 1) { seg[n][0] = cx; seg[n][1] = cy - A; seg[n][2] = cx; seg[n][3] = cy + A; n++; }
    if (kind == 2) {
        seg[n][0] = cx - B; seg[n][1] = cy - B; seg[n][2] = cx + B; seg[n][3] = cy + B; n++;
        seg[n][0] = cx + B; seg[n][1] = cy - B; seg[n][2] = cx - B; seg[n][3] = cy + B; n++;
    }
    if (kind == 3) {
        seg[n][0] = cx - A; seg[n][1] = cy - E; seg[n][2] = cx + A; seg[n][3] = cy - E; n++;
        seg[n][0] = cx - A; seg[n][1] = cy + E; seg[n][2] = cx + A; seg[n][3] = cy + E; n++;
    }
    if (engraved)
        for (int i = 0; i < n; i++) sign_line(seg[i][0], seg[i][1] + 16, seg[i][2], seg[i][3] + 16, W, 0xFFFFFFFF, 150);
    for (int i = 0; i < n; i++) sign_line(seg[i][0], seg[i][1], seg[i][2], seg[i][3], W, col, 255);
}

static void draw_window_controls(de_win_t* win, int w_idx, int is_top,
                                 int mouse_x, int mouse_y, int is_clicking) {
    int btn_x, max_x, min_x, btn_y;
    window_btns(win, &btn_x, &max_x, &min_x, &btn_y);

    // Under the mouse the signs turn white (all three, as on Mac OS X)
    int hover = is_top && mouse_x >= min_x && mouse_x < btn_x + WIN_BTN &&
                mouse_y >= btn_y && mouse_y < btn_y + WIN_BTN;
    uint32_t symbol_color = hover ? 0xFFFFFFFF : 0xFF000000;
    uint32_t glass_light = 0xFFFFFFFF;
    uint32_t glass_shadow = 0xFF575757;
    int pressed = is_clicking && de_pressed_win == w_idx;

    // --- CHIUDI ---
    uint32_t close_bg = is_top ? active_theme.window_close_btn : active_theme.window_bg;
    uint32_t light = glass_light;
    if (pressed && de_pressed_btn == 1) { close_bg = darken75(close_bg); light = 0xFFC0C0C0; }
    draw_button(btn_x, btn_y, WIN_BTN, WIN_BTN, close_bg, light, glass_shadow);
    draw_sign(btn_x, btn_y, 2, symbol_color, !hover);

    // --- MASSIMIZZA ---
    uint32_t max_bg = active_theme.window_ctrl_btn;
    light = glass_light;
    if (pressed && de_pressed_btn == 2) { max_bg = darken75(max_bg); light = 0xFFC0C0C0; }
    draw_button(max_x, btn_y, WIN_BTN, WIN_BTN, max_bg, light, glass_shadow);
    draw_sign(max_x, btn_y, win->is_maximized ? 3 : 1, symbol_color, !hover);

    // --- MINIMIZZA ---
    uint32_t min_bg = active_theme.window_ctrl_btn;
    light = glass_light;
    if (pressed && de_pressed_btn == 3) { min_bg = darken75(min_bg); light = 0xFFC0C0C0; }
    draw_button(min_x, btn_y, WIN_BTN, WIN_BTN, min_bg, light, glass_shadow);
    draw_sign(min_x, btn_y, 0, symbol_color, !hover);
}

// ----------------------------------------------------------------------------
// RIDIMENSIONAMENTO A CORNICE (copiato dal kernel). Mentre si trascina
// l'angolo, la finestra resta com'e' e sopra si disegna solo un filo che
// mostra la misura nuova. Al rilascio l'app riceve la misura e si ridisegna
// una volta sola. E' il modo in cui lo facevano Mac OS 9 e Windows 95.
// ----------------------------------------------------------------------------
static void frame_rect(int x, int y, int w, int h, uint32_t c, int a) {
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < w; i++) { blend_pixel(x + i, y, c, a); blend_pixel(x + i, y + h - 1, c, a); }
    for (int j = 1; j < h - 1; j++) { blend_pixel(x, y + j, c, a); blend_pixel(x + w - 1, y + j, c, a); }
}

static int put_uint(char* s, int k, int v) {
    char d[12];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
    while (n) s[k++] = d[--n];
    return k;
}

static void draw_resize_frame(void) {
    if (de_resizing < 0) return;
    int x = de_wins[de_resizing].x, y = de_wins[de_resizing].y;
    int w = de_frame_w, h = de_frame_h;

    // Doppio filo, scuro fuori e chiaro dentro: si vede su qualunque sfondo
    frame_rect(x, y, w, h, 0xFF000000, 150);
    frame_rect(x + 1, y + 1, w - 2, h - 2, 0xFFFFFFFF, 170);

    // La misura, in una piccola etichetta scura nell'angolo in basso a destra
    char s[24];
    int k = put_uint(s, 0, w);
    s[k++] = ' '; s[k++] = 'x'; s[k++] = ' ';
    k = put_uint(s, k, h);
    s[k] = '\0';

    int tw = get_prop_string_width_bold(s);
    int pw = tw + 14, ph = 20;
    int px0 = x + w - pw - 10, py0 = y + h - ph - 10;
    if (px0 < x + 6) px0 = x + 6;
    if (py0 < y + 6) py0 = y + 6;

    for (int py = py0; py < py0 + ph; py++)
        for (int px = px0; px < px0 + pw; px++) {
            int cov = rrect_coverage(px, py, px0, py0, pw, ph, 6);
            if (cov > 0) blend_pixel(px, py, 0xFF000000, cov * 150 / 255);
        }
    draw_prop_string_bold(s, px0 + 7, py0 + 2, 0xFFFFFFFF);
}

// La misura nuova seguendo il mouse, mai sotto il minimo dell'app ne' sotto
// il pavimento di sistema (120 x 60, come la syscall 19)
static void de_resize_follow(void) {
    de_win_t* w = &de_wins[de_resizing];
    surface_header_t* h = WHD(w);
    int min_w = h->min_w > 120 ? h->min_w : 120;
    int min_h = de_h_from_app(h->min_h) > 60 ? de_h_from_app(h->min_h) : 60;
    de_frame_w = mouse_x - w->x + 1;
    de_frame_h = mouse_y - w->y + 1;
    if (de_frame_w < min_w) de_frame_w = min_w;
    if (de_frame_h < min_h) de_frame_h = min_h;
    if (de_frame_w > fb_width) de_frame_w = fb_width;
    if (de_frame_h > fb_height)  de_frame_h = fb_height;
}

// ----------------------------------------------------------------------------
// Massimizza e ripristina (come il kernel): la barra del titolo (32px)
// scivola sotto il pannello, che la copre per intero, e la finestra arriva
// fino alla taskbar ancorata.
// ----------------------------------------------------------------------------
static void de_toggle_maximize(int idx) {
    de_win_t* w = &de_wins[idx];
    int ow, oh;
    de_win_size(w, &ow, &oh);
    if (w->is_maximized) {
        w->x = w->prev_x; w->y = w->prev_y;
        w->is_maximized = 0;
        de_send(w, WIN_RESIZE, (uint32_t)w->prev_w, (uint32_t)app_h_from_de(w->prev_h), 0);
    } else {
        w->prev_x = w->x; w->prev_y = w->y;
        w->prev_w = ow;   w->prev_h = oh;
        w->x = 0;
        w->y = PANEL_BAR_H - WIN_TITLE_H;        // the title bar slides under the top bar
        w->is_maximized = 1;
        de_send(w, WIN_RESIZE, (uint32_t)fb_width,
                (uint32_t)app_h_from_de((fb_height - dock_reserved_h()) - w->y), 0);
    }
}

static void de_genie_start(int idx);   // piu' sotto, con le animazioni

// Rilascio del tasto su un pulsante della barra: agisce solo se il puntatore
// e' ancora sullo stesso pulsante premuto
static void de_btn_release(void) {
    int idx = de_pressed_win, btn = de_pressed_btn;
    de_pressed_win = -1;
    de_pressed_btn = 0;
    if (idx < 0 || !de_wins[idx].used || de_btn_at(&de_wins[idx], mouse_x, mouse_y) != btn) return;
    de_win_t* w = &de_wins[idx];
    if (btn == 1) {
        de_send(w, WIN_CLOSE, 0, 0, 0);          // l'app decide: esce o chiude la figlia
    } else if (btn == 2) {
        de_toggle_maximize(idx);
    } else if (btn == 3) {
        de_genie_start(idx);
        w->is_minimized = 1;
        de_lower(idx);
    }
}

// ----------------------------------------------------------------------------
// TASKBAR: larghezza, ancoraggio e pulsanti delle app (copiati da
// render_taskbar e update_taskbar_state del kernel, senza animazioni)
// ----------------------------------------------------------------------------
// Le finestre nella taskbar, in ordine di apertura
static int de_taskbar_wins(int* out) {
    int n = 0;
    for (int i = 0; i < DE_MAX_WINS; i++) if (de_wins[i].used) out[n++] = i;
    for (int a = 0; a < n - 1; a++)
        for (int b = 0; b < n - a - 1; b++)
            if (de_wins[out[b]].created > de_wins[out[b + 1]].created) {
                int t = out[b]; out[b] = out[b + 1]; out[b + 1] = t;
            }
    return n;
}

// ----------------------------------------------------------------------------
// APPS PINNED TO THE DOCK. They stay on the dock when closed (a click starts
// them) and come first, in the order they were pinned; the other open apps
// follow. Saved in system.conf: dock_pins = /apps/note.edxi,/system/...
// The right button on an icon opens a little cloud to pin or unpin it.
// ----------------------------------------------------------------------------
#define PIN_MAX 12
typedef struct { char name[24]; char path[64]; } dock_pin_t;
static dock_pin_t pins[PIN_MAX];
static int pin_count = 0;

// The app's name from its path: the file without folder and ".edxi"
static void pin_name_of(const char* path, char* name) {
    const char* b = path;
    for (const char* q = path; *q; q++) if (*q == '/') b = q + 1;
    int k = 0;
    while (b[k] && k < 23 && strcmp(b + k, ".edxi") != 0) { name[k] = b[k]; k++; }
    name[k] = '\0';
}

static void pins_load(void) {
    static char v[PIN_MAX * 64 + 16];
    pin_count = 0;
    if (!config_get(CONFIG_SYSTEM, "dock_pins", v, sizeof(v))) return;
    char* p = v;
    while (*p && pin_count < PIN_MAX) {
        char* e = p;
        while (*e && *e != ',') e++;
        int len = (int)(e - p);
        if (len > 0 && len < 64) {
            dock_pin_t* d = &pins[pin_count++];
            for (int k = 0; k < len; k++) d->path[k] = p[k];
            d->path[len] = '\0';
            pin_name_of(d->path, d->name);
        }
        p = *e ? e + 1 : e;
    }
}

static void pins_save(void) {
    static char v[PIN_MAX * 64 + 16];
    v[0] = '\0';
    for (int i = 0; i < pin_count; i++) {
        if (i) strcat(v, ",");
        strcat(v, pins[i].path);
    }
    config_set(CONFIG_SYSTEM, "dock_pins", v);
}

// A pinned app's name as the dock shows it: capitalised, as its windows'
// titles are ("images" -> "Images")
static const char* pin_label(int p) {
    static char t[24];
    strncpy(t, pins[p].name, 23);
    t[23] = '\0';
    if (t[0] >= 'a' && t[0] <= 'z') t[0] -= 32;
    return t;
}

static int pin_find(const char* name) {
    for (int i = 0; i < pin_count; i++) if (strcmp(pins[i].name, name) == 0) return i;
    return -1;
}

// Where an app's program is: /apps, else the system's apps. 1 if found.
static int app_path_of(const char* name, char* out) {
    const char* dirs[2] = { "/apps/", "/system/sys_apps/" };
    for (int d = 0; d < 2; d++) {
        strcpy(out, dirs[d]);
        strcat(out, name);
        strcat(out, ".edxi");
        int type;
        uint32_t size;
        if (file_stat(out, &type, &size) == 0 && type == 0) return 1;
    }
    return 0;
}

static void pin_add(const char* name) {
    if (pin_count >= PIN_MAX || pin_find(name) >= 0 || strlen(name) > 23) return;
    char path[64];
    if (!app_path_of(name, path)) return;
    strcpy(pins[pin_count].name, name);
    strcpy(pins[pin_count].path, path);
    pin_count++;
    pins_save();
}

static void pin_remove(int i) {
    if (i < 0 || i >= pin_count) return;
    for (int k = i; k < pin_count - 1; k++) pins[k] = pins[k + 1];
    pin_count--;
    pins_save();
}

// What the dock shows, in order: each pinned app, then the other open
// apps, ONE item per app however many copies of it are running (29-11-2026).
// win is the app's window nearest the front (-1: a pinned app that is
// closed), count how many copies (processes) are running: from 2 a glass
// badge shows the number and a click opens the previews (THE PREVIEWS).
// A copy's dialogs are its own windows, so copies are counted by process.
typedef struct { int win, pin, count; const char* app; } dock_item_t;
#define DOCK_ITEMS (PIN_MAX + DE_MAX_WINS)

// Where window w is in the stacking order (0 = in front)
static int de_order_pos(int w) {
    for (int k = 0; k < de_nwins; k++) if (de_order[k] == w) return k;
    return DE_MAX_WINS;
}

// Is window w one of the item's? (an app without a name is one window)
static int item_has(const dock_item_t* it, int w) {
    if (w < 0 || !de_wins[w].used) return 0;
    if (it->app && it->app[0]) return strcmp(de_wins[w].app, it->app) == 0;
    return w == it->win;
}

// The item's windows, in the order they were opened. Since 04-12-2026
// every window counts on its own, an app's child windows too (Settings'
// Credits, a dialog): each has its picture in the previews, so one that
// was minimized can always be brought back. (Before, one per process: a
// minimized child window could not be reached.) Returns how many.
static int item_instances(const dock_item_t* it, int* out) {
    int list[DE_MAX_WINS];
    int n = de_taskbar_wins(list), k = 0;
    for (int j = 0; j < n; j++)
        if (item_has(it, list[j])) out[k++] = list[j];
    return k;
}

// Fills the item's win (its window nearest the front) and count
static void item_fill(dock_item_t* it) {
    int inst[DE_MAX_WINS];
    it->count = item_instances(it, inst);
    it->win = -1;
    for (int q = 0; q < it->count; q++)
        if (it->win < 0 || de_order_pos(inst[q]) < de_order_pos(it->win)) it->win = inst[q];
}

static int dock_items(dock_item_t* it) {
    int list[DE_MAX_WINS], taken[DE_MAX_WINS];
    int n = de_taskbar_wins(list), k = 0;
    for (int j = 0; j < n; j++) taken[j] = 0;
    for (int p = 0; p < pin_count; p++) {
        it[k].pin = p;
        it[k].app = pins[p].name;
        it[k].win = -1;
        item_fill(&it[k]);
        for (int j = 0; j < n; j++) if (item_has(&it[k], list[j])) taken[j] = 1;
        k++;
    }
    for (int j = 0; j < n; j++) {
        if (taken[j]) continue;
        it[k].pin = -1;
        it[k].app = de_wins[list[j]].app;
        it[k].win = list[j];
        item_fill(&it[k]);
        if (it[k].win < 0) { it[k].win = list[j]; it[k].count = 1; }
        for (int q = j; q < n; q++) if (item_has(&it[k], list[q])) taken[q] = 1;
        k++;
    }
    return k;
}

// La misura e l'altezza a cui la taskbar deve arrivare; ci arriva piano,
// in de_anim_step (come nel kernel)
// The shelf's width for n open apps: its ends (SHELF_PAD), the logo, an
// icon box per app (dock_slot), the robot's home tray, Info and the clock
static int dock_slot(void) { return main_w() + APP_GAP; }
#define DOCK_CLOCK_GAP 10      // between the last app and the clock
static int dock_width(int n) {
    // its ends, 7 px each side inside them, the logo and 8 px after it,
    // the apps, the gap, the clock
    int w = 2 * SHELF_PAD + 14 + main_w() + 8 + n * dock_slot() + DOCK_CLOCK_GAP + clock_d()
          + main_w() + DOCK_CLOCK_GAP;                     // the robots' box (04-12-2026)
    return w > fb_width - 20 ? fb_width - 20 : w;
}

static void de_taskbar_layout(void) {
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    taskbar_target_w = dock_width(n);
    if (taskbar_target_w > fb_width - 20) taskbar_target_w = fb_width - 20;
    // Una finestra massimizzata e visibile ancora la barra al fondo
    int docked = 0;
    for (int i = 0; i < DE_MAX_WINS; i++)
        if (de_wins[i].used && de_wins[i].is_maximized && !de_wins[i].is_minimized) docked = 1;
    taskbar_target_offset = docked ? 0 : 5;
}

// ----------------------------------------------------------------------------
// ANIMAZIONI (copiate dal kernel). Nel kernel avanzano a ogni battito
// dell'orologio, nello scheduler; qui avanzano dei battiti passati dall'ultimo
// giro, e mentre ce n'e' una in corso il desktop si sveglia a ogni battito.
// ----------------------------------------------------------------------------
static int anim_active = 0;
static int anim_frames_total = 0, anim_frames_left = 0;
static int anim_x, anim_y, anim_w, anim_h;
static int anim_start_x, anim_start_y, anim_start_w, anim_start_h;
static int anim_target_x, anim_target_y, anim_target_w, anim_target_h;

static int de_animating(void) {
    return anim_active || sm_slide_on || taskbar_w != taskbar_target_w || taskbar_y_offset != taskbar_target_offset;
}

// What de_anim_step moved: only the genie (its area is redrawn), or the
// taskbar too, or the genie just ended (both: the whole screen)
#define ANIM_GENIE 1
#define ANIM_ALL   2

// Fa avanzare le animazioni di dt battiti; ANIM_GENIE, ANIM_ALL, or 0
static int de_anim_step(int dt) {
    if (dt <= 0) return 0;
    int changed = 0;
    if (anim_active) {
        anim_frames_left -= dt;
        if (anim_frames_left < 0) anim_frames_left = 0;
        // Eased, not linear (29-11-2026): it starts and stops softly
        // (smoothstep, e = 3p^2 - 2p^3 in 1/1024), so the steps between two
        // frames are smallest where the eye follows it best
        int p = ((anim_frames_total - anim_frames_left) * 1024) / anim_frames_total;
        int e = (p * p / 1024) * (3072 - 2 * p) / 1024;
        anim_x = anim_start_x + ((anim_target_x - anim_start_x) * e) / 1024;
        anim_y = anim_start_y + ((anim_target_y - anim_start_y) * e) / 1024;
        anim_w = anim_start_w + ((anim_target_w - anim_start_w) * e) / 1024;
        anim_h = anim_start_h + ((anim_target_h - anim_start_h) * e) / 1024;
        if (anim_frames_left <= 0 || anim_w <= 0 || anim_h <= 0) { anim_active = 0; changed = ANIM_ALL; }
        else changed = ANIM_GENIE;
    }
    for (int t = 0; t < dt; t++) {
        // A. Animazione verticale: un pixel per battito
        if (taskbar_y_offset != taskbar_target_offset) {
            taskbar_y_offset += (taskbar_y_offset < taskbar_target_offset) ? 1 : -1;
            changed = ANIM_ALL;
        }
        // B. Animazione orizzontale: 16 pixel per battito
        if (taskbar_w < taskbar_target_w) {
            taskbar_w += 16;
            if (taskbar_w > taskbar_target_w) taskbar_w = taskbar_target_w;
            changed = ANIM_ALL;
        } else if (taskbar_w > taskbar_target_w) {
            taskbar_w -= 16;
            if (taskbar_w < taskbar_target_w) taskbar_w = taskbar_target_w;
            changed = ANIM_ALL;
        }
    }
    return changed;
}

// Animazione di minimizzazione (effetto lampada magica): sagoma a imbuto che
// si stringe verso il pulsante della taskbar
static void render_genie_animation(void) {
    if (!anim_active || anim_h <= 0) return;

    uint32_t bg_color        = 0xFFFFFFFF; // Bianco puro di fondo
    uint32_t pinstripe_color = 0xFFE8E8E8; // Grigio Pinstripe
    uint32_t border_color    = 0xFF808080; // Bordo di definizione

    // 1. Progresso temporale dell'animazione (da 0 a 100)
    int prog = 0;
    if (anim_frames_total > 0)
        prog = ((anim_frames_total - anim_frames_left) * 100) / anim_frames_total;
    if (prog > 100) prog = 100;

    // 2. Centri di gravita' e larghezze globali
    int c_start   = anim_start_x + (anim_start_w / 2);
    int c_target  = anim_target_x + (anim_target_w / 2);
    int c_current = anim_x + (anim_w / 2);

    // 3. La base si allinea nel primo 50% del tempo, con una frenata morbida
    int align_linear = prog * 2;
    if (align_linear > 100) align_linear = 100;
    int align_p = (align_linear * (200 - align_linear)) / 100;
    int c_bottom_target = c_start + ((c_target - c_start) * align_p) / 100;
    int w_bottom_target = anim_start_w + ((anim_target_w - anim_start_w) * align_p) / 100;

    // La sagoma a imbuto riga per riga
    for (int ly = anim_y; ly < anim_y + anim_h; ly++) {
        int dy = ly - anim_y;
        // A. Svasatura a tromba
        int t = (dy * 100) / anim_h;
        int inv_t = 100 - t;
        int pull = 100 - ((inv_t * inv_t * inv_t) / 10000);
        // B. Interpolazione della riga verso i bersagli della base
        int cx = c_current + ((c_bottom_target - c_current) * pull) / 100;
        int lw = anim_w + ((w_bottom_target - anim_w) * pull) / 100;
        if (lw < 4) lw = 4;
        int rx = cx - (lw / 2);
        // C. Riga con il pinstripe
        if (dy <= 1 || dy >= anim_h - 2) {
            draw_rect(rx, ly, lw, 1, border_color);
        } else {
            draw_rect(rx, ly, 2, 1, border_color);
            draw_rect(rx + lw - 2, ly, 2, 1, border_color);
            uint32_t row_color = (dy % 4 >= 2) ? pinstripe_color : bg_color;
            draw_rect(rx + 2, ly, lw - 4, 1, row_color);
        }
    }
}

// The rectangle the funnel covers now: its top (the window shrinking) and
// its bottom (the base going to the icon), both ends included. Each frame
// redraws only where it was and where it is (genie_damage), not the whole
// screen: many more frames, so even a long way looks smooth.
static int genie_last_x, genie_last_y, genie_last_w = 0, genie_last_h;
static void genie_box(int* x, int* y, int* w, int* h) {
    int prog = anim_frames_total > 0 ? ((anim_frames_total - anim_frames_left) * 100) / anim_frames_total : 100;
    int align_linear = prog * 2;
    if (align_linear > 100) align_linear = 100;
    int align_p = (align_linear * (200 - align_linear)) / 100;
    int c_start = anim_start_x + anim_start_w / 2, c_target = anim_target_x + anim_target_w / 2;
    int c_bottom = c_start + ((c_target - c_start) * align_p) / 100;
    int w_bottom = anim_start_w + ((anim_target_w - anim_start_w) * align_p) / 100;
    int x0 = anim_x, x1 = anim_x + anim_w;
    if (c_bottom - w_bottom / 2 < x0) x0 = c_bottom - w_bottom / 2;
    if (c_bottom + w_bottom / 2 > x1) x1 = c_bottom + w_bottom / 2;
    *x = x0 - 4; *y = anim_y - 2; *w = x1 - x0 + 8; *h = anim_h + 4;
}
static void genie_damage(void) {
    int x, y, w, h;
    genie_box(&x, &y, &w, &h);
    if (genie_last_w) damage(genie_last_x, genie_last_y, genie_last_w, genie_last_h);
    damage(x, y, w, h);
    genie_last_x = x; genie_last_y = y; genie_last_w = w; genie_last_h = h;
}

// Parte il genio dalla finestra idx verso il suo pulsante nella taskbar.
// Il bersaglio si calcola sulla geometria FUTURA della barra (come nel
// kernel): minimizzando, il numero dei pulsanti non cambia.
static void de_genie_start(int idx) {
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    int my_tb_index = -1;
    for (int i = 0; i < n; i++) if (item_has(&items[i], idx)) my_tb_index = i;

    // The window lands on its icon on the shelf, as big as the icon
    int fut_tb_w = dock_width(n);
    int fut_tb_x = (fb_width - fut_tb_w) / 2;
    int fut_tb_start_x = fut_tb_x + 7 + SHELF_PAD + main_w() + 8;
    int box_x = fut_tb_start_x + (my_tb_index < 0 ? 0 : my_tb_index) * dock_slot() + APP_GAP / 2;
    int target_x = box_x, target_w = main_w();
    int target_h = logo_ready() ? logo_h : 26;
    const uint32_t* ipx;
    int iw, ih;
    if (dock_icon(idx, &ipx, &iw, &ih)) { target_x = box_x + (logo_w - iw) / 2; target_w = iw; target_h = ih; }

    int ow, oh;
    de_win_size(&de_wins[idx], &ow, &oh);
    anim_start_x = anim_x = de_wins[idx].x;
    anim_start_y = anim_y = de_wins[idx].y;
    anim_start_w = anim_w = ow;
    anim_start_h = anim_h = oh;
    anim_target_x = target_x; anim_target_y = logo_ready() ? logo_bottom() - target_h : taskbar_content_y();
    anim_target_w = target_w; anim_target_h = target_h;
    // The time follows the way to go (29-11-2026): 0.30 s for a window near
    // its icon, up to 0.55 s across the screen, so the steps between frames
    // stay alike wherever it starts
    int dx = (anim_target_x + anim_target_w / 2) - (anim_start_x + ow / 2);
    int dy = anim_target_y - anim_start_y;
    int dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    int total = 30 + dist / 40;
    if (total > 55) total = 55;
    anim_frames_total = total; anim_frames_left = total;
    anim_active = 1;
    // Where it was drawn last: the whole window (the full redraw after the
    // click may come before the first step, with the funnel as big as the
    // window), so the first step redraws all of it and leaves no rows
    // behind at the top
    genie_last_x = anim_start_x - SH_REACH;
    genie_last_y = anim_start_y - 4;
    genie_last_w = ow + 2 * SH_REACH;
    genie_last_h = oh + SH_REACH + 8;
}

// La zona dei pulsanti delle app: stessi conti per disegno e clic
static void de_taskbar_area(int* start, int* end) {
    int tb_x = (fb_width - taskbar_w) / 2;
    int start_x = tb_x + 7 + SHELF_PAD, start_w = main_w();
    int clock_x = clock_left(tb_x, taskbar_w);
    *start = start_x + start_w + 8;
    *end = clock_x - DOCK_CLOCK_GAP - main_w() - DOCK_CLOCK_GAP;   // the robots' box first
}

// The app under the mouse on the dock (index in dock_items), -1 none:
// the name shows above its icon (dock_tip). Same geometry as the drawing.
static int dock_hover = -1;
#define HOVER_ROBOTS 1000              // dock_hover: the robots' box, the clock (04-12-2026)
#define HOVER_CLOCK  1001
static int robots_box_x(void);
static int dock_icon_at(int mx, int my) {
    if (!logo_ready()) return -1;
    int tb_start_x, tb_end_x;
    de_taskbar_area(&tb_start_x, &tb_end_x);
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    if (my < logo_bottom() - logo_h || my >= logo_bottom() || mx < tb_start_x) return -1;
    int i = (mx - tb_start_x) / dock_slot();
    return i < n ? i : -1;
}

// An open app (minimized too) has a small black dot on the shelf's front
// face, under its icon: a round core and a soft halo fading to nothing.
// The face is only SHELF_FACE rows tall, so the halo is an ellipse, wider
// than tall, that ends inside it (the dot is on the marble, not in the air)
#define DOT_CORE    1.25                // the core's radius, in pixels
#define DOT_HALO_X  6.0                 // the halo's half width
#define DOT_HALO_Y  2.7                 // and half height
static void dock_dot(int cx2) {         // cx2: twice the centre's x (half pixels)
    int y0 = shelf_top() + SHELF_DEPTH, y1 = y0 + SHELF_FACE;
    // centred on a pixel (a dot between two pixels looks like a square)
    double cx = (cx2 >> 1) + 0.5, cy = y0 + 0.5 + SHELF_FACE / 2;   // below the lit top row
    for (int y = y0 + 1; y < y1; y++) {
        for (int x = (int)(cx - DOT_HALO_X) - 1; x <= (int)(cx + DOT_HALO_X) + 1; x++) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            double e = dx * dx / (DOT_HALO_X * DOT_HALO_X) + dy * dy / (DOT_HALO_Y * DOT_HALO_Y);
            int a = 0;
            if (e < 1) { double t = 1 - e; a = (int)(115 * t * t); }   // the halo
            // the core: how much of the pixel it covers, 4 x 4 samples
            int in = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    double px = x + (sx + 0.5) / 4 - cx, py = y + (sy + 0.5) / 4 - cy;
                    if (px * px + py * py <= DOT_CORE * DOT_CORE) in++;
                }
            if (in) {
                int core = 245 * in / 16;
                a = core + (255 - core) * a / 255;     // the core over its halo
            }
            if (a > 0) blend_pixel(x, y, 0xFF000000u, a);
        }
    }
}

// Two or more copies of an app: a round glass badge at the bottom right of
// its icon, with how many: light grey glass (the windows' buttons' glass),
// black digits. The number is centred on the pixels it really covers
// (bold_ink_box: a digit fills only part of the font's 16-row cell), and the
// circle is 17 or 18 pixels across, whichever leaves the same room on both
// sides (no half pixel). Two digits make it a pill.
#define BADGE_GLASS 0xFFDADDE2
#define BADGE_LIGHT 0xFFFFFFFF
#define BADGE_DARK  0xFF83878E

// The pixels a bold string really covers, relative to where it is drawn
// (the same steps as draw_prop_string_bold)
static void bold_ink_box(const char* t, int* x0, int* y0, int* x1, int* y1) {
    *x0 = *y0 = 1000; *x1 = *y1 = -1;
    int cx = 0;
    for (; *t; t++) {
        unsigned char uc = (unsigned char)*t;
        if (uc == ' ' || !FONT_HAS(uc)) { cx += uc == ' ' ? 6 : 9; continue; }
        int w = font_prop[uc].width;
        for (int r = 0; r < 16; r++) {
            uint8_t g = font_prop[uc].glyph[r];
            for (int c = 0; c < w; c++) {
                if (!(g & (1 << (7 - c)))) continue;
                if (cx + c < *x0) *x0 = cx + c;
                if (cx + c + 1 > *x1) *x1 = cx + c + 1;      // bold: one more to the right
                if (r < *y0) *y0 = r;
                if (r > *y1) *y1 = r;
            }
        }
        cx += w + 2;
    }
    if (*x1 < 0) { *x0 = *y0 = 0; *x1 = *y1 = 0; }
}

static void dock_badge(int icon_r, int icon_bottom, int count) {
    char t[4];
    int k = 0;
    if (count > 99) count = 99;
    if (count >= 10) t[k++] = (char)('0' + count / 10);
    t[k++] = (char)('0' + count % 10);
    t[k] = '\0';
    int x0, y0, x1, y1;
    bold_ink_box(t, &x0, &y0, &x1, &y1);
    // the diameter: even or odd as the ink's height needs, so it sits in
    // the middle exactly (top and bottom room equal)
    int d = ((17 - 1 - (y0 + y1)) % 2 == 0) ? 17 : 18;
    int bw = d, inkw = x1 - x0 + 1;
    if (inkw + 8 > bw) bw = inkw + 8;                  // two digits: a pill
    if ((bw - 1 - (x0 + x1)) % 2) bw++;                // the same room left and right
    int bx = icon_r - bw + 4, by = icon_bottom - d + 2;
    draw_button(bx, by, bw, d, BADGE_GLASS, BADGE_LIGHT, BADGE_DARK);
    // pixel centres: the badge's (2 bx + bw - 1) / 2, the ink's (x0 + x1) / 2
    int tx = (2 * bx + bw - 1 - (x0 + x1)) / 2;
    int ty = (2 * by + d - 1 - (y0 + y1)) / 2;
    draw_prop_string_bold(t, tx, ty, 0xFF000000);
}

// The icon whose cloud is open (right button) is outlined with white
// dashes, each with a dark edge outside so it shows on the light marble
// too: moved with the arrows, the eye keeps it (04-12-2026)
static int dock_menu;
static void dock_outline(int box_x, int bw) {
    int x0 = box_x - 3, y0 = logo_bottom() - logo_h - 4, x1 = box_x + bw + 2, y1 = logo_bottom() + 1;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t c = pass ? 0xFFFFFFFF : 0xFF202428;
        int a = pass ? 255 : 110, o = pass ? 0 : 1;        // the dark edge one pixel outside
        for (int x = x0; x <= x1; x++) {
            if (((x - x0) % 7) >= 4) continue;              // 4 on, 3 off
            blend_pixel(x, y0 - o, c, a);
            blend_pixel(x, y1 + o, c, a);
        }
        for (int y = y0; y <= y1; y++) {
            if (((y - y0) % 7) >= 4) continue;
            blend_pixel(x0 - o, y, c, a);
            blend_pixel(x1 + o, y, c, a);
        }
    }
}

static void de_taskbar_apps(int tb_y, int start_x, int start_w, int info_x) {
    (void)start_x; (void)start_w;
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    int tb_start_x, tb_end_x;
    de_taskbar_area(&tb_start_x, &tb_end_x);
    int act = de_active();
    int base_y = shelf_top() + SHELF_SINK;
    int slot = dock_slot();

    for (int i = 0; i < n; i++) {
        int w_id = items[i].win;
        int box_x = tb_start_x + i * slot + APP_GAP / 2;
        int bw = logo_ready() ? logo_w : slot - APP_GAP;
        if (!clip_meets(box_x - 8, tb_y - 40, bw + 16, fb_height - tb_y + 40)) continue;
        // The app in front: a pool of light under its icon
        if (act >= 0 && item_has(&items[i], act)) marble_light(box_x + bw / 2, base_y, bw - 6, active_theme.primary_color);
        // Its name: the window's title, or the pinned app's name when closed
        const char* title = w_id >= 0 ? WHD(&de_wins[w_id])->title : pin_label(items[i].pin);
        const uint32_t* ipx;
        int iw, ih;
        int icon_r = box_x + bw;                    // the icon's right edge (for the badge)
        if (dock_icon_named(w_id >= 0 ? de_wins[w_id].app : pins[items[i].pin].name, &ipx, &iw, &ih)) {
            int ix = box_x + (logo_w - iw) / 2;
            icon_r = ix + iw;
            icon_shadow_draw(ipx, iw, ih, ix, logo_bottom() - ih);
            icon_draw(ipx, iw, ih, ix, logo_bottom() - ih, 0);
        } else {
            // Without the icon file: the name, as before, cut to the box
            char t[32];
            int k = 0, px = 0;
            while (title[k] && k < 31) {
                unsigned char uc = (unsigned char)title[k];
                int cw = FONT_HAS(uc) ? (uc == ' ' ? 6 : font_prop[uc].width + 2) : 9;
                if (px + cw > bw) break;
                t[k] = title[k];
                k++;
                px += cw;
            }
            t[k] = '\0';
            marble_contact_shadow(box_x + bw / 2, base_y, px, 45);
            draw_prop_string_bold(t, box_x + (bw - px) / 2, tb_y + 3, 0xFF000000);
        }
        if (w_id >= 0) dock_dot(2 * box_x + bw);   // it is open: the dot on the front face
        if (items[i].count >= 2) dock_badge(icon_r, logo_bottom(), items[i].count);
        if (i == dock_menu) dock_outline(box_x, bw);  // its cloud is open: easy to follow
    }

    (void)info_x;
}

// The name of the app under the mouse, in a little cloud above its icon
// (the icons are all alike until each app has its own)
#define DOCK_TIP_H 24
static int dock_tip_top(void) { return logo_bottom() - logo_h - DOCK_TIP_H - 8; }
static int dock_menu = -1;                 // the item whose cloud is open (right button), -1 none (declared above too)
static int dock_peek = -1;                 // the item whose previews are open, -1 none (THE PREVIEWS)
static int peek_first = 0;                 // the first copy they show
static void dock_tip(void) {
    if (dock_hover < 0 || dock_menu >= 0 || dock_peek >= 0 || !logo_ready()) return;
    const char* name;
    int cx;
    int tb_x = (fb_width - taskbar_w) / 2;
    if (dock_hover == HOVER_ROBOTS) {               // the robots' box (not over its open cloud)
        if (robots_open) return;
        name = "Robots";
        cx = robots_box_x() + logo_w / 2;
    } else if (dock_hover == HOVER_CLOCK) {
        name = "Clock";
        cx = clock_left(tb_x, taskbar_w) + clock_d() / 2;
    } else {
        dock_item_t items[DOCK_ITEMS];
        int n = dock_items(items);
        if (dock_hover >= n) return;
        name = items[dock_hover].win >= 0 ? WHD(&de_wins[items[dock_hover].win])->title
                                          : pin_label(items[dock_hover].pin);
        int tb_start_x, tb_end_x;
        de_taskbar_area(&tb_start_x, &tb_end_x);
        cx = tb_start_x + dock_hover * dock_slot() + APP_GAP / 2 + logo_w / 2;
    }
    int bw = get_prop_string_width(name) + 20, bh = DOCK_TIP_H;
    int bx = cx - bw / 2, by = dock_tip_top();
    if (bx < 2) bx = 2;
    if (bx + bw > fb_width - 2) bx = fb_width - 2 - bw;
    uint32_t bg = active_theme.tooltip_bg, ink = 0xFF000000;
    draw_rect(bx + 1, by, bw - 2, bh, bg);
    draw_rect(bx, by + 1, bw, bh - 2, bg);
    draw_rect(bx + 1, by, bw - 2, 1, ink);
    draw_rect(bx + 1, by + bh - 1, bw - 2, 1, ink);
    draw_rect(bx, by + 1, 1, bh - 2, ink);
    draw_rect(bx + bw - 1, by + 1, 1, bh - 2, ink);
    draw_prop_string(name, bx + 10, by + 4, ink);
}

// Clic sulla taskbar: la finestra del pulsante torna in primo piano
// (a pinned app that is closed starts)
static int de_taskbar_click(int mx, int my) {
    int i = dock_icon_at(mx, my);
    if (i < 0) return 0;
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    if (i >= n) return 0;
    if (items[i].win < 0) { launch_edxi(pins[items[i].pin].path); return 1; }
    if (items[i].count >= 2) { dock_peek = i; peek_first = 0; return 1; }   // THE PREVIEWS
    de_wins[items[i].win].is_minimized = 0;
    de_raise(items[i].win);
    return 1;
}

// ----------------------------------------------------------------------------
// THE DOCK'S CLOUD: the right button on an icon. From the top: "Open" (the
// app, or one more copy of it), a strip with two arrows that move the icon
// one place back or forward on the dock (03-12-2026), and "Pin in Dock"
// (open and not pinned) or "Unpin". Drawn like the menus' drop-downs,
// above the icon, with a point towards it.
// Pinned apps always come first, in pins[] order (saved); the others in
// the order they were opened (de_wins[].created): an arrow moves an icon
// only among its own kind, so the one that would cross is grey.
// ----------------------------------------------------------------------------
#define MENU_ITEM_H 20         // the height of a drop-down's entry (the dock's cloud too)
#define DOCK_MENU_ITEMS 3
#define DOCK_MENU_W     128
#define ACT_PIN    1
#define ACT_UNPIN  2
#define ACT_OPEN   3
#define ACT_ARROWS 4           // the strip: dock_menu_at says which arrow
#define AT_BACK    50          // dock_menu_at: the arrow back, the arrow forward
#define AT_FWD     51
#define ARROW_BW   34          // an arrow's button
#define ARROW_BH   16

// The program an item starts: its pin's, or found from its name
static int item_path(const dock_item_t* it, char* out) {
    if (it->pin >= 0) { strcpy(out, pins[it->pin].path); return 1; }
    return it->app && it->app[0] && app_path_of(it->app, out);
}

static int dock_menu_entries(int item, const char** labels, int* acts) {
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items), k = 0;
    if (item < 0 || item >= n) return 0;
    char path[64];
    if (item_path(&items[item], path)) { labels[k] = "Open"; acts[k++] = ACT_OPEN; }
    labels[k] = ""; acts[k++] = ACT_ARROWS;
    if (items[item].pin >= 0) { labels[k] = "Unpin"; acts[k++] = ACT_UNPIN; }
    else                      { labels[k] = "Pin in Dock"; acts[k++] = ACT_PIN; }
    return k;
}

// Can item i move back (dir -1) or forward (+1)? Only next to its own kind
static int dock_can_move(int i, int dir) {
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items), j = i + dir;
    if (i < 0 || i >= n || j < 0 || j >= n) return 0;
    return (items[i].pin >= 0) == (items[j].pin >= 0);
}

// Item i changes places with its neighbour (dir -1 back, +1 forward)
static void dock_move(int i, int dir) {
    if (!dock_can_move(i, dir)) return;
    dock_item_t items[DOCK_ITEMS];
    dock_items(items);
    int a = dir < 0 ? i - 1 : i, b = a + 1;           // a before b; b goes first
    if (items[a].pin >= 0) {
        dock_pin_t t = pins[items[a].pin];
        pins[items[a].pin] = pins[items[b].pin];
        pins[items[b].pin] = t;
        pins_save();
        return;
    }
    // Not pinned: the windows' opening order is written again as 4, 8,
    // 12... (keeping it), then b's windows go just before a's first: an
    // item stands where its first window is
    int list[DE_MAX_WINS];
    int n = de_taskbar_wins(list);
    for (int j = 0; j < n; j++) de_wins[list[j]].created = 4 * (j + 1);
    de_created = 4 * (n + 1);
    int first_a = -1, first_b = -1;
    for (int j = 0; j < n; j++) {
        if (first_a < 0 && item_has(&items[a], list[j])) first_a = de_wins[list[j]].created;
        if (first_b < 0 && item_has(&items[b], list[j])) first_b = de_wins[list[j]].created;
    }
    if (first_a < 0 || first_b < 0) return;
    for (int j = 0; j < n; j++)
        if (item_has(&items[b], list[j])) de_wins[list[j]].created += first_a - 2 - first_b;
}

// The cloud stays where it opened while its icon moves with the arrows,
// so the arrow under the mouse is the same at the next click; only its
// point follows the icon, and when the icon is beyond the cloud's ends the
// point is not drawn (04-12-2026: stopped at the edge, it pointed at
// nothing)
static int dock_menu_x = -1;
static void dock_menu_box(int* x, int* y, int* w, int* h, int* cx) {
    const char* labels[DOCK_MENU_ITEMS];
    int acts[DOCK_MENU_ITEMS];
    int k = dock_menu_entries(dock_menu, labels, acts);
    int tb_start_x, tb_end_x;
    de_taskbar_area(&tb_start_x, &tb_end_x);
    *cx = tb_start_x + dock_menu * dock_slot() + APP_GAP / 2 + logo_w / 2;
    *w = DOCK_MENU_W;
    *h = k * MENU_ITEM_H + 6;
    *x = dock_menu_x >= 0 ? dock_menu_x : *cx - *w / 2;
    if (*x < 2) *x = 2;
    if (*x + *w > fb_width - 2) *x = fb_width - 2 - *w;
    *y = logo_bottom() - logo_h - 10 - *h;                  // the point fills the 10 pixels
    dock_menu_x = *x;
}

// The arrows' buttons in the strip at row iy: side by side, in the middle
static void dock_arrow_btns(int x, int w, int iy, int* bx_back, int* bx_fwd, int* by) {
    *bx_back = x + w / 2 - 3 - ARROW_BW;
    *bx_fwd  = x + w / 2 + 3;
    *by = iy + (MENU_ITEM_H - ARROW_BH) / 2;
}

// The cloud's entry under the mouse (AT_BACK, AT_FWD on the arrows), -1 none
static int dock_menu_at(int mx, int my) {
    if (dock_menu < 0) return -1;
    int x, y, w, h, cx;
    dock_menu_box(&x, &y, &w, &h, &cx);
    if (mx <= x || mx >= x + w - 1 || my < y + 3 || my >= y + h - 3) return -1;
    int e = (my - (y + 3)) / MENU_ITEM_H;
    const char* labels[DOCK_MENU_ITEMS];
    int acts[DOCK_MENU_ITEMS];
    int k = dock_menu_entries(dock_menu, labels, acts);
    // the arrows' strip: its whole row counts, the left half for back and
    // the right half for forward (the buttons are smaller than the row)
    if (e < k && acts[e] == ACT_ARROWS) return mx < x + w / 2 ? AT_BACK : AT_FWD;
    return e;
}

// An arrow button of the strip: glass, a small triangle (grey when it
// cannot move that way)
static void dock_arrow_btn(int bx, int by, int dir, int on, int hot) {
    uint32_t body = hot && on ? active_theme.button_body : 0xFFE6E8EC;
    draw_button(bx, by, ARROW_BW, ARROW_BH, body, 0xFFFFFFFF, 0xFF8A8E95);
    uint32_t c = on ? 0xFF202020 : 0xFFB0B0B0;
    int cx = bx + ARROW_BW / 2, cy = by + ARROW_BH / 2;
    for (int r = -4; r <= 4; r++) {
        int len = 5 - (r < 0 ? -r : r);
        if (dir < 0) draw_rect(cx - 2 + (5 - len), cy + r, len, 1, c);
        else         draw_rect(cx - 2, cy + r, len, 1, c);
    }
}

static void draw_dock_menu(void) {
    if (dock_menu < 0) return;
    const char* labels[DOCK_MENU_ITEMS];
    int acts[DOCK_MENU_ITEMS];
    int k = dock_menu_entries(dock_menu, labels, acts);
    if (!k) { dock_menu = -1; return; }
    int x, y, w, h, cx;
    dock_menu_box(&x, &y, &w, &h, &cx);
    draw_window_shadow(x, y, w, h);
    draw_rect(x, y, w, h, 0xFFF2F2F2);
    draw_rect(x, y, w, 1, 0xFF000000);
    draw_rect(x, y + h - 1, w, 1, 0xFF000000);
    draw_rect(x, y, 1, h, 0xFF000000);
    draw_rect(x + w - 1, y, 1, h, 0xFF000000);
    // the point towards the icon: a small triangle, its two sides in black
    // (none when the icon has moved beyond the cloud's ends)
    if (cx >= x + 10 && cx <= x + w - 10) {
        for (int r = 0; r < 8; r++) {
            int half = 7 - r;
            draw_rect(cx - half, y + h - 1 + r, 2 * half + 1, 1, 0xFFF2F2F2);
            draw_pixel(cx - half - 1, y + h - 1 + r, 0xFF000000);
            draw_pixel(cx + half + 1, y + h - 1 + r, 0xFF000000);
        }
        draw_pixel(cx, y + h + 7, 0xFF000000);     // the tip: the two sides meet
    }
    int hot = dock_menu_at(mouse_x, mouse_y);
    for (int i = 0; i < k; i++) {
        int iy = y + 3 + i * MENU_ITEM_H;
        if (acts[i] == ACT_ARROWS) {
            int bb, bf, by;
            dock_arrow_btns(x, w, iy, &bb, &bf, &by);
            dock_arrow_btn(bb, by, -1, dock_can_move(dock_menu, -1), hot == AT_BACK);
            dock_arrow_btn(bf, by, +1, dock_can_move(dock_menu, +1), hot == AT_FWD);
            continue;
        }
        if (i == hot) draw_rect(x + 1, iy, w - 2, MENU_ITEM_H, active_theme.button_body);
        draw_prop_string_bold(labels[i], x + 14, iy + 2, 0xFF000000);
    }
}

// A left click while the cloud is open: its entry, or anywhere else closes
// it. 1 if the click was the cloud's.
static int dock_menu_click(void) {
    if (dock_menu < 0) return 0;
    const char* labels[DOCK_MENU_ITEMS];
    int acts[DOCK_MENU_ITEMS];
    int k = dock_menu_entries(dock_menu, labels, acts);
    int e = dock_menu_at(mouse_x, mouse_y);
    // the arrows: the icon moves, the cloud stays open on it (to move it again)
    if (e == AT_BACK || e == AT_FWD) {
        int dir = e == AT_BACK ? -1 : 1;
        if (dock_can_move(dock_menu, dir)) { dock_move(dock_menu, dir); dock_menu += dir; }
        damage_all();
        return 1;
    }
    if (e >= 0 && e < k) {
        dock_item_t items[DOCK_ITEMS];
        dock_items(items);
        dock_item_t it = items[dock_menu];
        char path[64];
        if (acts[e] == ACT_PIN && it.win >= 0) pin_add(de_wins[it.win].app);
        if (acts[e] == ACT_UNPIN) pin_remove(it.pin);
        if (acts[e] == ACT_OPEN && item_path(&it, path)) launch_edxi(path);
    }
    dock_menu = -1;
    return 1;
}

// The right button pressed: on an icon of the dock its cloud opens (or
// closes, on the same icon); anywhere else an open cloud closes
static void de_right_press(void) {
    // in the robots' cloud: a robot's "Delete" cloud (not robot 1)
    if (robots_open && robots_right_press()) return;
    robot_menu = -1;
    int i = sm_open ? -1 : dock_icon_at(mouse_x, mouse_y);
    dock_menu = (i >= 0 && i != dock_menu) ? i : -1;
    dock_menu_x = -1;                         // a new cloud: centred on its icon
    dock_peek = -1;
}

// ----------------------------------------------------------------------------
// THE PREVIEWS (29-11-2026). A click on an app with two or more copies
// opens a cloud above its icon with a small picture of each copy's window,
// side by side, as on Windows Vista and 7's taskbar: at most PEEK_SHOW at
// a time, with arrows at the ends to move along when there are more. A
// click on a picture brings that window to the front; anywhere else, Esc,
// or a window going away closes the cloud. The pictures are made from the
// windows' surfaces at every frame, so they move with the apps.
// ----------------------------------------------------------------------------
#define PEEK_SHOW  5
#define PEEK_TW    128          // a picture's box
#define PEEK_TH    84
#define PEEK_PAD   10
#define PEEK_GAP   10
#define PEEK_TITLE 20           // the window's name above its picture
#define PEEK_ARROW 16           // the arrows' width, at the ends

static int peek_list(int* inst) {
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    if (dock_peek < 0 || dock_peek >= n) return 0;
    return item_instances(&items[dock_peek], inst);
}

// The cloud's box (shown: how many pictures, more: arrows or not)
static void peek_box(int total, int* x, int* y, int* w, int* h, int* cx, int* shown, int* more) {
    int tb_start_x, tb_end_x;
    de_taskbar_area(&tb_start_x, &tb_end_x);
    *more = total > PEEK_SHOW;
    *shown = *more ? PEEK_SHOW : total;
    *cx = tb_start_x + dock_peek * dock_slot() + APP_GAP / 2 + logo_w / 2;
    *w = 2 * PEEK_PAD + *shown * PEEK_TW + (*shown - 1) * PEEK_GAP + (*more ? 2 * (PEEK_ARROW + 6) : 0);
    *h = PEEK_PAD + PEEK_TITLE + PEEK_TH + PEEK_PAD;
    *x = *cx - *w / 2;
    if (*x < 2) *x = 2;
    if (*x + *w > fb_width - 2) *x = fb_width - 2 - *w;
    *y = logo_bottom() - logo_h - 10 - *h;               // the point fills the 10 pixels
}

static int peek_slot_x(int x, int more, int s) {
    return x + PEEK_PAD + (more ? PEEK_ARROW + 6 : 0) + s * (PEEK_TW + PEEK_GAP);
}

// What is under the mouse: a picture (0..shown-1), PEEK_LEFT / PEEK_RIGHT
// for the arrows, PEEK_IN elsewhere inside, -1 outside
#define PEEK_LEFT  100
#define PEEK_RIGHT 101
#define PEEK_IN    102
#define PEEK_CLOSE 200          // + the picture: its close button

// A picture's close button (03-12-2026): the windows' own (WIN_BTN, the
// theme's red glass, the engraved cross) at the picture's top right
static void peek_close_pos(int sx, int y, int* bx, int* by) {
    *bx = sx + PEEK_TW - WIN_BTN + 4;
    *by = y + PEEK_PAD - 5;
}
static int dock_peek_at(int mx, int my) {
    if (dock_peek < 0) return -1;
    int inst[DE_MAX_WINS];
    int total = peek_list(inst);
    if (total < 2) return -1;
    int x, y, w, h, cx, shown, more;
    peek_box(total, &x, &y, &w, &h, &cx, &shown, &more);
    if (mx < x || mx >= x + w || my < y || my >= y + h) return -1;
    if (more && mx < x + PEEK_PAD + PEEK_ARROW) return PEEK_LEFT;
    if (more && mx >= x + w - PEEK_PAD - PEEK_ARROW) return PEEK_RIGHT;
    for (int s = 0; s < shown; s++) {
        int sx = peek_slot_x(x, more, s), bx, by;
        peek_close_pos(sx, y, &bx, &by);
        if (mx >= bx && mx < bx + WIN_BTN && my >= by && my < by + WIN_BTN) return PEEK_CLOSE + s;
        if (mx >= sx - 4 && mx < sx + PEEK_TW + 4 && my >= y + 4 && my < y + h - 4) return s;
    }
    return PEEK_IN;
}

// A window's content, shrunk to fit tw x th at (x, y), keeping its shape:
// each picture pixel is the average of 3 x 3 points of its part of the window
static void peek_picture(int win, int x, int y, int tw, int th) {
    de_win_t* dw = &de_wins[win];
    if (!dw->sa) return;
    surface_header_t* hd = WHD(dw);
    int cw = hd->w, ch = hd->h, stride = win_stride(dw), rows = win_rows(dw);
    if (cw > stride) cw = stride;
    if (ch > rows) ch = rows;
    if (cw < 1 || ch < 1) return;
    int pw = tw, ph = th;
    if (cw * th > ch * tw) ph = ch * tw / cw; else pw = cw * th / ch;
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    int ox = x + (tw - pw) / 2, oy = y + (th - ph) / 2;
    const uint32_t* src = SURF_PX(dw->sa);
    for (int r = 0; r < ph; r++) {
        int dy = oy + r;
        if (dy < gfx_cy0 || dy >= gfx_cy1) continue;
        for (int c = 0; c < pw; c++) {
            int dx = ox + c;
            if (dx < gfx_cx0 || dx >= gfx_cx1) continue;
            uint32_t R = 0, G = 0, B = 0;
            for (int j = 0; j < 3; j++) {
                int sy = (r * 6 + 2 * j + 1) * ch / (ph * 6);
                const uint32_t* row = src + sy * stride;
                for (int i = 0; i < 3; i++) {
                    uint32_t v = row[(c * 6 + 2 * i + 1) * cw / (pw * 6)];
                    R += (v >> 16) & 255; G += (v >> 8) & 255; B += v & 255;
                }
            }
            backbuffer[dy * fb_width + dx] = 0xFF000000u | (R / 9) << 16 | (G / 9) << 8 | (B / 9);
        }
    }
    // a thin dark edge and a soft shadow under it, as a little window
    for (int i = 0; i < pw; i++) { blend_pixel(ox + i, oy + ph, 0xFF000000, 70); blend_pixel(ox + i + 1, oy + ph + 1, 0xFF000000, 35); }
    for (int j = 0; j < ph; j++) { blend_pixel(ox + pw, oy + j + 1, 0xFF000000, 70); blend_pixel(ox + pw + 1, oy + j + 2, 0xFF000000, 35); }
    for (int i = 0; i < pw; i++) { blend_pixel(ox + i, oy, 0xFF000000, 90); blend_pixel(ox + i, oy + ph - 1, 0xFF000000, 90); }
    for (int j = 0; j < ph; j++) { blend_pixel(ox, oy + j, 0xFF000000, 90); blend_pixel(ox + pw - 1, oy + j, 0xFF000000, 90); }
}

// An arrow at the cloud's end: a triangle pointing left (dir -1) or right
static void peek_arrow(int x, int y, int h, int dir, int on, int hot) {
    uint32_t c = !on ? 0xFFB8B8B8 : (hot ? active_theme.primary_color : 0xFF303030);
    int cy = y + h / 2;
    for (int r = -7; r <= 7; r++) {
        int len = 8 - (r < 0 ? -r : r);
        if (len <= 0) continue;
        if (dir < 0) draw_rect(x + PEEK_ARROW / 2 - 4 + (8 - len), cy + r, len, 1, c);
        else         draw_rect(x + PEEK_ARROW / 2 - 4, cy + r, len, 1, c);
    }
}

static void draw_dock_peek(void) {
    if (dock_peek < 0) return;
    int inst[DE_MAX_WINS];
    int total = peek_list(inst);
    if (total < 2) { dock_peek = -1; return; }
    int x, y, w, h, cx, shown, more;
    peek_box(total, &x, &y, &w, &h, &cx, &shown, &more);
    if (peek_first > total - shown) peek_first = total - shown;
    if (peek_first < 0) peek_first = 0;
    // the cloud, as the dock's menu: light, a black edge, a point down
    draw_window_shadow(x, y, w, h);
    draw_rect(x, y, w, h, 0xFFF2F2F2);
    draw_rect(x, y, w, 1, 0xFF000000);
    draw_rect(x, y + h - 1, w, 1, 0xFF000000);
    draw_rect(x, y, 1, h, 0xFF000000);
    draw_rect(x + w - 1, y, 1, h, 0xFF000000);
    for (int r = 0; r < 8; r++) {
        int half = 7 - r;
        draw_rect(cx - half, y + h - 1 + r, 2 * half + 1, 1, 0xFFF2F2F2);
        draw_pixel(cx - half - 1, y + h - 1 + r, 0xFF000000);
        draw_pixel(cx + half + 1, y + h - 1 + r, 0xFF000000);
    }
    draw_pixel(cx, y + h + 7, 0xFF000000);         // the tip: the two sides meet
    int hot = dock_peek_at(mouse_x, mouse_y);
    for (int s = 0; s < shown; s++) {
        int win = inst[peek_first + s];
        int sx = peek_slot_x(x, more, s);
        int on_close = hot == PEEK_CLOSE + s;
        if (s == hot || on_close) draw_rect(sx - 4, y + 4, PEEK_TW + 8, h - 8, active_theme.button_body);
        // the window's name, cut to the room the close button leaves
        const char* title = WHD(&de_wins[win])->title;
        char t[64];
        int k = 0, room = PEEK_TW - 2 * WIN_BTN;
        while (title[k] && k < 63) { t[k] = title[k]; k++; }
        t[k] = '\0';
        while (k > 0 && get_prop_string_width_bold(t) > room) t[--k] = '\0';
        draw_prop_string_bold(t, sx + (PEEK_TW - get_prop_string_width_bold(t)) / 2, y + PEEK_PAD - 3, 0xFF000000);
        peek_picture(win, sx, y + PEEK_PAD + PEEK_TITLE, PEEK_TW, PEEK_TH);
        // its close button, as the windows' (under the mouse the cross
        // turns white, pressed the glass darkens)
        int bx, by;
        peek_close_pos(sx, y, &bx, &by);
        uint32_t bg = active_theme.window_close_btn, light = 0xFFFFFFFF;
        if (on_close && is_clicking) { bg = darken75(bg); light = 0xFFC0C0C0; }
        draw_button(bx, by, WIN_BTN, WIN_BTN, bg, light, 0xFF575757);
        draw_sign(bx, by, 2, on_close ? 0xFFFFFFFF : 0xFF000000, !on_close);
    }
    if (more) {
        peek_arrow(x + PEEK_PAD - 4, y, h, -1, peek_first > 0, hot == PEEK_LEFT);
        peek_arrow(x + w - PEEK_PAD - PEEK_ARROW + 4, y, h, 1, peek_first + shown < total, hot == PEEK_RIGHT);
    }
}

// The cloud's area, to redraw it when a window under it changes
static void damage_peek(void) {
    if (dock_peek < 0) return;
    int inst[DE_MAX_WINS];
    int total = peek_list(inst);
    if (total < 2) return;
    int x, y, w, h, cx, shown, more;
    peek_box(total, &x, &y, &w, &h, &cx, &shown, &more);
    damage(x - SH_REACH, y - SH_REACH, w + 2 * SH_REACH, h + 10 + 2 * SH_REACH);
}

// A left click while the previews are open. 1 if the click was theirs.
static int dock_peek_click(void) {
    if (dock_peek < 0) return 0;
    int inst[DE_MAX_WINS];
    int total = peek_list(inst);
    int at = dock_peek_at(mouse_x, mouse_y);
    if (at == PEEK_LEFT)  { if (peek_first > 0) peek_first--; return 1; }
    if (at == PEEK_RIGHT) { if (peek_first + PEEK_SHOW < total) peek_first++; return 1; }
    if (at == PEEK_IN) return 1;
    // a close button: that copy is asked to close (as its window's button
    // does); the cloud stays, and closes by itself when one copy is left
    if (at >= PEEK_CLOSE && peek_first + at - PEEK_CLOSE < total) {
        de_send(&de_wins[inst[peek_first + at - PEEK_CLOSE]], WIN_CLOSE, 0, 0, 0);
        return 1;
    }
    if (at >= 0 && peek_first + at < total) {
        int win = inst[peek_first + at];
        de_wins[win].is_minimized = 0;
        de_raise(win);
        de_update_focus();
        dock_peek = -1;
        return 1;
    }
    // elsewhere: the cloud closes; a click on the same icon only closes it
    int on = dock_icon_at(mouse_x, mouse_y);
    int same = on == dock_peek;
    dock_peek = -1;
    return same;
}

// ----------------------------------------------------------------------------
// THE ROBOTS' BOX (04-12-2026): a casket on the dock, left of the clock
// (/system/icons/robots/box.svg, by tools/robots_icon.py). A left click
// opens a cloud above it, as the previews' cloud: the robots in the box
// stand on their trays with their number under them (one on an app leaves
// its tray empty, its number grey; a click there brings that app to the
// front), and a "+" button (the windows' maximize button) adds one. At
// most RB_SHOW at a time, arrows at the ends when there are more. A robot
// is carried from here onto an app's tray, and back here or anywhere
// else to return to the box. The right button on a robot other than
// robot 1 opens a small cloud above it to delete it.
// ----------------------------------------------------------------------------
#define ROBOTS_BOX_PATH "/system/icons/robots/box.svg"
#define RB_SHOW   8             // robots shown at a time
#define RB_SLOT   40            // a robot's place in the cloud
#define RB_PAD    10
#define RB_TOP    34            // from the cloud's top to the trays' base (robot and sparks)
#define RB_LABEL  18            // the number under the tray
#define RB_ARROW  16
#define RB_PLUS   300           // robots_cloud_at: the + button, the arrows, elsewhere inside
#define RB_LEFT   301
#define RB_RIGHT  302
#define RB_IN     303
static int robots_first = 0;    // the first robot the cloud shows

// The box's icon, made once at the dock's size (made again with the others)
static uint32_t* rbox_px = 0;
static int rbox_w = 0, rbox_h = 0, rbox_state = 0;     // 0 to make, 1 ready, -1 missing
static int rbox_ready(void) {
    if (!rbox_state && logo_ready()) rbox_state = icon_render_fit(ROBOTS_BOX_PATH, &rbox_px, &rbox_w, &rbox_h) ? 1 : -1;
    return rbox_state > 0;
}
static void rbox_forget(void) { free(rbox_px); rbox_px = 0; rbox_state = 0; }

// The box's place on the dock: a box as wide as the logo, left of the clock
static int robots_box_x(void) {
    int tb_x = (fb_width - taskbar_w) / 2;
    return clock_left(tb_x, taskbar_w) - DOCK_CLOCK_GAP - logo_w;
}
static int robots_box_hit(int mx, int my) {
    if (!logo_ready()) return 0;
    int x = robots_box_x();
    return mx >= x && mx < x + logo_w && my >= logo_bottom() - logo_h && my < logo_bottom();
}
static void draw_robots_box(void) {
    if (!logo_ready()) return;
    int x = robots_box_x();
    if (!clip_meets(x - 8, logo_bottom() - logo_h - 8, logo_w + 16, logo_h + 24)) return;
    if (robots_open) marble_light(x + logo_w / 2, shelf_top() + SHELF_SINK, logo_w - 6, active_theme.primary_color);
    if (!rbox_ready()) return;
    int ix = x + (logo_w - rbox_w) / 2, iy = logo_bottom() - rbox_h;
    icon_shadow_draw(rbox_px, rbox_w, rbox_h, ix, iy);
    icon_draw(rbox_px, rbox_w, rbox_h, ix, iy, 0);
}

// The cloud's box (shown: how many robots, more: arrows or not)
static void robots_cloud_box(int* x, int* y, int* w, int* h, int* cx, int* shown, int* more) {
    *more = robot_n > RB_SHOW;
    *shown = *more ? RB_SHOW : robot_n;
    *cx = robots_box_x() + logo_w / 2;
    *w = 2 * RB_PAD + *shown * RB_SLOT + (WIN_BTN + 14) + (*more ? 2 * (RB_ARROW + 6) : 0);
    *h = RB_PAD + RB_TOP + RB_LABEL + RB_PAD;
    // it grows to the left: its right end (the + button) stays above the
    // box, so the + is still under the mouse after a robot is added
    *x = *cx + 40 - *w;
    if (*x < 2) *x = 2;
    if (*x + *w > fb_width - 2) *x = fb_width - 2 - *w;
    *y = logo_bottom() - logo_h - 10 - *h;
}
static int robots_slot_cx(int x, int more, int s) {
    return x + RB_PAD + (more ? RB_ARROW + 6 : 0) + s * RB_SLOT + RB_SLOT / 2;
}
// From the left: the left arrow (when there are more than RB_SHOW), the
// robots, the right arrow, then the + at the very end: it never moves under
// the mouse, not even when the arrows appear
static void robots_plus_pos(int x, int y, int w, int more, int* bx, int* by) {
    (void)more;
    *bx = x + w - RB_PAD - WIN_BTN - 4;
    *by = y + RB_PAD + RB_TOP - WIN_BTN - 6;
}
static int robots_right_arrow_x(int x, int w) {
    return x + w - RB_PAD - (WIN_BTN + 14) - (RB_ARROW + 6);
}

// Robot r in the open cloud: its top left (on its tray). 0 if not shown
static int robots_slot_pos(int r, int* x, int* y) {
    if (!robots_open || robot_n == 0) return 0;
    int bx, by, bw, bh, cx, shown, more;
    robots_cloud_box(&bx, &by, &bw, &bh, &cx, &shown, &more);
    if (r < robots_first || r >= robots_first + shown) return 0;
    int sx = robots_slot_cx(bx, more, r - robots_first);
    *x = sx - 6;
    *y = by + RB_PAD + RB_TOP - 24;
    return 1;
}

static int robots_cloud_at(int mx, int my) {
    if (!robots_open) return -1;
    int x, y, w, h, cx, shown, more;
    robots_cloud_box(&x, &y, &w, &h, &cx, &shown, &more);
    if (mx < x || mx >= x + w || my < y || my >= y + h) return -1;
    if (more && mx < x + RB_PAD + RB_ARROW) return RB_LEFT;
    int ra = robots_right_arrow_x(x, w);
    if (more && mx >= ra && mx < ra + RB_ARROW + 6) return RB_RIGHT;
    int bx, by;
    robots_plus_pos(x, y, w, more, &bx, &by);
    if (mx >= bx && mx < bx + WIN_BTN && my >= by && my < by + WIN_BTN) return RB_PLUS;
    for (int s = 0; s < shown; s++) {
        int sx = robots_slot_cx(x, more, s);
        if (mx >= sx - RB_SLOT / 2 && mx < sx + RB_SLOT / 2) return s;
    }
    return RB_IN;
}

// The light cloud with a black edge and a point down to (cx, y + h)
static void draw_cloud(int x, int y, int w, int h, int cx) {
    draw_window_shadow(x, y, w, h);
    draw_rect(x, y, w, h, 0xFFF2F2F2);
    draw_rect(x, y, w, 1, 0xFF000000);
    draw_rect(x, y + h - 1, w, 1, 0xFF000000);
    draw_rect(x, y, 1, h, 0xFF000000);
    draw_rect(x + w - 1, y, 1, h, 0xFF000000);
    for (int r = 0; r < 8; r++) {
        int half = 7 - r;
        draw_rect(cx - half, y + h - 1 + r, 2 * half + 1, 1, 0xFFF2F2F2);
        draw_pixel(cx - half - 1, y + h - 1 + r, 0xFF000000);
        draw_pixel(cx + half + 1, y + h - 1 + r, 0xFF000000);
    }
    draw_pixel(cx, y + h + 7, 0xFF000000);
}

static void draw_robots_cloud(void) {
    if (!robots_open) return;
    int x, y, w, h, cx, shown, more;
    robots_cloud_box(&x, &y, &w, &h, &cx, &shown, &more);
    if (robots_first > robot_n - shown) robots_first = robot_n - shown;
    if (robots_first < 0) robots_first = 0;
    draw_cloud(x, y, w, h, cx);
    int hot = robots_cloud_at(mouse_x, mouse_y);
    int base = y + RB_PAD + RB_TOP;
    for (int s = 0; s < shown; s++) {
        int r = robots_first + s;
        int sx = robots_slot_cx(x, more, s);
        int away = robots[r].host >= 0;              // on an app: its tray is empty
        if (s == hot || r == robot_menu) draw_rect(sx - RB_SLOT / 2 + 2, y + 4, RB_SLOT - 4, h - 8, active_theme.button_body);
        draw_tray(sx, base, 0xFFC8C8C8, 0xFF6E6E6E);
        if (!away) draw_tray_particles(sx, base, 1000 + robots[r].num);
        if (!away && r != robot_drag) draw_mascot(sx - 6, base - 24);
        // the number centred on the pixels it really covers (as the
        // badge's): a "1" is narrow, its cell is not
        char t[12];
        itoa(robots[r].num, t, 10);
        int ix0, iy0, ix1, iy1;
        bold_ink_box(t, &ix0, &iy0, &ix1, &iy1);
        draw_prop_string_bold(t, sx - (ix0 + ix1) / 2, base + 2, away ? 0xFF9AA0A8 : 0xFF000000);
    }
    // the + button: the windows' maximize button
    int bx, by;
    robots_plus_pos(x, y, w, more, &bx, &by);
    int on = hot == RB_PLUS;
    uint32_t bg = active_theme.window_ctrl_btn, light = 0xFFFFFFFF;
    if (on && is_clicking) { bg = darken75(bg); light = 0xFFC0C0C0; }
    draw_button(bx, by, WIN_BTN, WIN_BTN, bg, light, 0xFF575757);
    draw_sign(bx, by, 1, on ? 0xFFFFFFFF : 0xFF000000, !on);
    if (more) {
        peek_arrow(x + RB_PAD - 4, y, h, -1, robots_first > 0, hot == RB_LEFT);
        peek_arrow(robots_right_arrow_x(x, w) + 4, y, h, 1, robots_first + shown < robot_n, hot == RB_RIGHT);
    }
}

// The "Delete" cloud of robot robot_menu: above its place in the robots' cloud
#define RM_W 112
static int robot_menu_box(int* x, int* y, int* w, int* h, int* cx) {
    int rx, ry;
    if (robot_menu < 0 || robot_menu >= robot_n || !robots_slot_pos(robot_menu, &rx, &ry)) return 0;
    int bx, by, bw, bh, bcx, shown, more;
    robots_cloud_box(&bx, &by, &bw, &bh, &bcx, &shown, &more);
    *cx = rx + 6;
    *w = RM_W;
    *h = MENU_ITEM_H + 6;
    *x = *cx - *w / 2;
    if (*x < 2) *x = 2;
    if (*x + *w > fb_width - 2) *x = fb_width - 2 - *w;
    *y = by - 10 - *h;
    return 1;
}
static int robot_menu_at(int mx, int my) {
    int x, y, w, h, cx;
    if (!robot_menu_box(&x, &y, &w, &h, &cx)) return -1;
    return (mx > x && mx < x + w - 1 && my >= y + 3 && my < y + h - 3) ? 0 : -1;
}
static void draw_robot_menu(void) {
    int x, y, w, h, cx;
    if (!robot_menu_box(&x, &y, &w, &h, &cx)) { robot_menu = -1; return; }
    draw_cloud(x, y, w, h, cx);
    if (robot_menu_at(mouse_x, mouse_y) == 0) draw_rect(x + 1, y + 3, w - 2, MENU_ITEM_H, active_theme.button_body);
    char t[32];
    strcpy(t, "Delete robot ");
    itoa(robots[robot_menu].num, t + strlen(t), 10);
    draw_prop_string_bold(t, x + 12, y + 5, 0xFF000000);
}

// The clouds' areas, to draw them again when the mouse moves over them
static void damage_robots_clouds(void) {
    int x, y, w, h, cx, shown, more;
    if (robots_open) {
        robots_cloud_box(&x, &y, &w, &h, &cx, &shown, &more);
        damage(x - SH_REACH, y - SH_REACH, w + 2 * SH_REACH, h + 10 + 2 * SH_REACH);
    }
    if (robot_menu_box(&x, &y, &w, &h, &cx)) damage(x - SH_REACH, y - SH_REACH, w + 2 * SH_REACH, h + 10 + 2 * SH_REACH);
}

// A left press: on the box (opens or closes its cloud), in the cloud (a
// robot taken, +, arrows), in the "Delete" cloud. 1 if it was theirs. A
// press elsewhere closes the clouds and goes on to the rest.
static int robots_press(void) {
    if (robot_menu >= 0) {
        if (robot_menu_at(mouse_x, mouse_y) == 0) robot_remove(robot_menu);
        robot_menu = -1;
        damage_all();
        return 1;
    }
    if (robots_box_hit(mouse_x, mouse_y)) {
        robots_open = !robots_open;
        dock_menu = -1;
        dock_peek = -1;
        damage_all();
        return 1;
    }
    int at = robots_cloud_at(mouse_x, mouse_y);
    if (at < 0) {
        if (robots_open) { robots_open = 0; damage_all(); }
        return robots_press_on_trays();
    }
    damage_all();
    if (at == RB_PLUS) {
        int r = robot_add();
        if (r >= 0 && r >= robots_first + RB_SHOW) robots_first = r - RB_SHOW + 1;   // the new one in view
        return 1;
    }
    if (at == RB_LEFT)  { if (robots_first > 0) robots_first--; return 1; }
    if (at == RB_RIGHT) { if (robots_first + RB_SHOW < robot_n) robots_first++; return 1; }
    if (at == RB_IN) return 1;
    int r = robots_first + at;
    if (r >= robot_n) return 1;
    if (robots[r].host < 0) robot_grab(r);            // carried towards an app
    else {                                            // on an app: that app comes forward
        int wdx = robots[r].host;
        de_wins[wdx].is_minimized = 0;
        de_raise(wdx);
        de_update_focus();
    }
    return 1;
}

// The right button: on a robot of the open cloud (not robot 1) its
// "Delete" cloud opens; 1 if so
static int robots_right_press(void) {
    int at = robots_cloud_at(mouse_x, mouse_y);
    if (at >= 0 && at < RB_SHOW && robots_first + at < robot_n && robots_first + at > 0) {
        robot_menu = robots_first + at;
        return 1;
    }
    robot_menu = -1;
    return at >= 0;                                   // inside the cloud: nothing else
}

// ----------------------------------------------------------------------------
// Il disegno delle finestre, dal fondo alla cima (l'ordine del kernel:
// ombra, cornice, vassoio e titolo, angolo, contenuto, pulsanti)
// ----------------------------------------------------------------------------
static void render_windows(void) {
    int act = de_active();
    for (int k = de_nwins - 1; k >= 0; k--) {
        int idx = de_order[k];
        de_win_t* w = &de_wins[idx];
        if (w->is_minimized) continue;
        surface_header_t* h = WHD(w);
        if (h->magic != SURF_MAGIC) continue;           // non ancora pronta
        int ow, oh;
        de_win_size(w, &ow, &oh);
        int is_top = (idx == act);
        // The window, its shadow, and the particles and robot of its tray
        if (!clip_meets(w->x - SH_REACH, w->y - 4, ow + 2 * SH_REACH, oh + SH_REACH + 4)) continue;

        if (!w->is_maximized) draw_window_shadow(w->x, w->y, ow, oh);
        draw_window(w->x, w->y, ow, oh, is_top);

        // Vassoio, badge e titolo esistono solo a finestra normale: da
        // massimizzata la barra del titolo scorre sotto il pannello.
        if (!w->is_maximized) {
            char title[64];
            int t = 0;
            while (t < 63 && h->title[t]) { title[t] = h->title[t]; t++; }
            title[t] = '\0';
            int text_width_px = get_prop_string_width_bold(title);
            uint32_t dec_color = active_theme.titlebar_base;
            uint32_t border_color = 0xFFFFFFFF;
            int badge_x = w->x + 8;
            // From the bar's inner top to 3 px above its separator
            int badge_y = w->y + 3;
            int badge_w = text_width_px + 8;
            int badge_h = WIN_TITLE_BAR - 6;
            draw_rect(badge_x + 2, badge_y, badge_w - 4, badge_h, border_color);
            draw_rect(badge_x, badge_y + 2, badge_w, badge_h - 4, border_color);
            draw_rect(badge_x + 2, badge_y + 1, badge_w - 4, badge_h - 2, dec_color);
            draw_rect(badge_x + 1, badge_y + 2, badge_w - 2, badge_h - 4, dec_color);
            draw_pixel(badge_x + 1, badge_y + 1, border_color);
            draw_pixel(badge_x + badge_w - 2, badge_y + 1, border_color);
            draw_pixel(badge_x + 1, badge_y + badge_h - 2, border_color);
            draw_pixel(badge_x + badge_w - 2, badge_y + badge_h - 2, border_color);
            draw_prop_string_bold(title, badge_x + 4, badge_y + (badge_h - 16) / 2, 0xFF000000);

            // Angolo di ridimensionamento
            int res_x = w->x + ow - 16, res_y = w->y + oh - 16;
            draw_rect(res_x + 14, res_y, 2, 12, 0xFF000000);
            draw_rect(res_x, res_y + 14, 12, 2, 0xFF000000);
            draw_rect(res_x + 12, res_y, 2, 10, 0xFF808080);
            draw_rect(res_x, res_y + 12, 10, 2, 0xFF808080);
        }

        // I pixel dell'app, tagliati dallo schermo
        const uint32_t* src = SURF_PX(w->sa);
        int stride = win_stride(w);                   // de_win_size kept it inside the surface
        int cw = ow - 2 * WIN_BORDER, ch = oh - WIN_TITLE_H - WIN_BORDER;
        if (!w->sa) ch = 0;
        int cx = w->x + WIN_BORDER, cy = w->y + WIN_TITLE_H;
        for (int r = 0; r < ch; r++) {
            int sy = cy + r;
            if (sy < 0 || sy >= fb_height || sy < gfx_cy0 || sy >= gfx_cy1) continue;
            int c0 = (cx < 0) ? -cx : 0;
            int c1 = (cx + cw > fb_width) ? fb_width - cx : cw;
            if (cx + c0 < gfx_cx0) c0 = gfx_cx0 - cx;           // the clip rectangle
            if (cx + c1 > gfx_cx1) c1 = gfx_cx1 - cx;
            uint32_t* dst = &backbuffer[sy * fb_width + cx];
            const uint32_t* row = src + r * stride;
            for (int c = c0; c < c1; c++) dst[c] = row[c];
        }

        if (!w->is_maximized) draw_window_controls(w, idx, is_top, mouse_x, mouse_y, is_clicking);
        draw_window_overlays(idx);
    }
}


// ----------------------------------------------------------------------------
// MENU DELLA BARRA SUPERIORE (copiati dal kernel). Il pannello appartiene
// alla finestra in primo piano: se quella espone dei menu (li scrive l'app
// nell'intestazione della sua superficie) li mostra, altrimenti resta al
// desktop e porta il nome del sistema. La voce scelta torna all'app con
// WIN_MENU. Geometria in un posto solo: disegno e click concordano al pixel.
// ----------------------------------------------------------------------------
#define MENU_PAD    10         // respiro ai lati di ogni titolo

// de_menu_win e de_menu_idx sono dichiarati con le altre variabili delle finestre

static surface_header_t* menu_hd(int w) { return WHD(&de_wins[w]); }

static int menu_title_box(surface_header_t* h, int idx, int* out_w) {
    int x = 8;
    for (int i = 0; i < idx; i++)
        x += get_prop_string_width_bold(h->menu_titles[i]) + MENU_PAD * 2;
    if (out_w) *out_w = get_prop_string_width_bold(h->menu_titles[idx]) + MENU_PAD * 2;
    return x;
}

static int menu_drop_w(surface_header_t* h, int idx) {
    int w = 60;
    for (int i = 0; i < h->menu_item_count[idx]; i++) {
        int tw = get_prop_string_width_bold(h->menu_items[idx][i]) + 28;
        if (tw > w) w = tw;
    }
    return w;
}

// Quanti menu ha la finestra, tenuto dentro i limiti (lo scrive l'app)
static int menu_count_of(int w) {
    int n = menu_hd(w)->menu_count;
    return (n < 0) ? 0 : (n > 6 ? 6 : n);
}

static int menu_items_of(int w, int idx) {
    int n = menu_hd(w)->menu_item_count[idx];
    return (n < 0) ? 0 : (n > 8 ? 8 : n);
}

// Il titolo di menu sotto il punto, -1 se nessuno
static int menu_title_at(int w, int mx, int my) {
    if (w < 0 || my >= PANEL_BAR_H) return -1;
    for (int i = 0; i < menu_count_of(w); i++) {
        int bw, bx = menu_title_box(menu_hd(w), i, &bw);
        if (mx >= bx && mx < bx + bw) return i;
    }
    return -1;
}

// La voce della tendina aperta sotto il punto, -1 se nessuna
static int menu_item_at(int mx, int my) {
    if (de_menu_win < 0) return -1;
    surface_header_t* h = menu_hd(de_menu_win);
    int dx = menu_title_box(h, de_menu_idx, 0);
    int dw = menu_drop_w(h, de_menu_idx);
    int dy = PANEL_BAR_H;
    if (mx > dx && mx < dx + dw - 1 &&
        my >= dy + 3 && my < dy + 3 + menu_items_of(de_menu_win, de_menu_idx) * MENU_ITEM_H)
        return (my - (dy + 3)) / MENU_ITEM_H;
    return -1;
}

static void draw_panel_menus(int mouse_x, int mouse_y) {
    int f = de_active();

    // Nessuna finestra selezionata: la barra e' del sistema
    if (f < 0 || menu_count_of(f) <= 0) {
        draw_prop_string_bold_shadow("III-Millennium OS", 12, 4, 2, 0xFF000000, 34);
        draw_prop_string_bold("III-Millennium OS", 12, 4, 0xFF000000);
        return;
    }

    surface_header_t* h = menu_hd(f);
    for (int i = 0; i < menu_count_of(f); i++) {
        int bw, bx = menu_title_box(h, i, &bw);
        int open = (de_menu_win == f && de_menu_idx == i);
        int hot  = (mouse_x >= bx && mouse_x < bx + bw && mouse_y < PANEL_BAR_H);

        if (open || hot) {
            uint32_t hl = open ? 0xFF1E5FA8 : 0xFFFFFFFF;
            int a = open ? 255 : 90;
            for (int py = 1; py < PANEL_BAR_H - 1; py++)
                for (int px = bx; px < bx + bw; px++)
                    blend_pixel(px, py, hl, a);
        }

        uint32_t tc = open ? 0xFFFFFFFF : 0xFF000000;
        if (!open) draw_prop_string_bold_shadow(h->menu_titles[i], bx + MENU_PAD, 4, 2, 0xFF000000, 30);
        draw_prop_string_bold(h->menu_titles[i], bx + MENU_PAD, 4, tc);
    }
}

// La tendina esce dal pannello e copre le finestre: va disegnata per ultima
static void draw_panel_dropdown(int mouse_x, int mouse_y) {
    if (de_menu_win < 0 || de_menu_idx < 0) return;
    if (!de_wins[de_menu_win].used || de_menu_idx >= menu_count_of(de_menu_win)) {
        de_menu_win = de_menu_idx = -1;
        return;
    }
    surface_header_t* h = menu_hd(de_menu_win);
    int n = menu_items_of(de_menu_win, de_menu_idx);
    if (n <= 0) return;

    int dx = menu_title_box(h, de_menu_idx, 0);
    int dy = PANEL_BAR_H;
    int dw = menu_drop_w(h, de_menu_idx);
    int dh = n * MENU_ITEM_H + 6;

    draw_window_shadow(dx, dy, dw, dh);
    draw_rect(dx, dy, dw, dh, 0xFFF2F2F2);
    draw_rect(dx, dy, dw, 1, 0xFF000000);
    draw_rect(dx, dy + dh - 1, dw, 1, 0xFF000000);
    draw_rect(dx, dy, 1, dh, 0xFF000000);
    draw_rect(dx + dw - 1, dy, 1, dh, 0xFF000000);

    for (int i = 0; i < n; i++) {
        int iy = dy + 3 + i * MENU_ITEM_H;
        int hot = (mouse_x > dx && mouse_x < dx + dw - 1 &&
                   mouse_y >= iy && mouse_y < iy + MENU_ITEM_H);
        // Stesso azzurro chiaro del corpo dei bottoni
        if (hot) draw_rect(dx + 1, iy, dw - 2, MENU_ITEM_H, active_theme.button_body);
        draw_prop_string_bold(h->menu_items[de_menu_idx][i], dx + 14, iy + 2, 0xFF000000);
    }
}

// Un clic che riguarda i menu: 1 se lo ha consumato
static int de_menu_click(void) {
    // Tendina aperta: intercetta il clic prima di chiunque altro, altrimenti
    // finirebbe alla finestra che si trova sotto di essa
    if (de_menu_win >= 0) {
        int item = menu_item_at(mouse_x, mouse_y);
        if (item >= 0 && de_wins[de_menu_win].used)
            de_send(&de_wins[de_menu_win], WIN_MENU, (uint32_t)(de_menu_idx * 100 + item), 0, 0);
        int was_win = de_menu_win, was_idx = de_menu_idx;
        de_menu_win = de_menu_idx = -1;
        // Un clic sullo stesso titolo chiude e basta; su un altro titolo lo apre
        int t = menu_title_at(de_active(), mouse_x, mouse_y);
        if (t >= 0 && !(de_active() == was_win && t == was_idx)) {
            de_menu_win = de_active();
            de_menu_idx = t;
        }
        return 1;
    }
    // SCUDO PANNELLO: la barra appartiene alla finestra in primo piano. I
    // comandi della finestra massimizzata, che stanno qui, vanno avanti.
    if (mouse_y < PANEL_BAR_H) {
        int act = de_active();
        if (act >= 0 && de_wins[act].is_maximized && de_btn_at(&de_wins[act], mouse_x, mouse_y)) return 0;
        int t = menu_title_at(act, mouse_x, mouse_y);
        if (t >= 0) { de_menu_win = act; de_menu_idx = t; }
        return 1;
    }
    return 0;
}

// I comandi della finestra massimizzata vivono nel pannello: si disegnano
// dopo di lui, come nel kernel
static void render_panel_controls(void) {
    int act = de_active();
    if (act >= 0 && de_wins[act].is_maximized)
        draw_window_controls(&de_wins[act], act, 1, mouse_x, mouse_y, is_clicking);
}

// ----------------------------------------------------------------------------
// THE WALLPAPER: "wallpaper = /system/wallpapers/NAME.jpg" (or .svg) in
// system.conf; without one, the theme's plain colour. It is prepared once,
// as big as the screen (image_render_cover: it covers the whole screen
// keeping its proportions, the edges that do not fit are cut; a JPEG is
// decoded already smaller when it is much bigger than the screen), and
// copied at every frame inside the rectangle being redrawn. Prepared again
// when the screen changes size or Settings sends WALLPAPER_CHANGED.
// ----------------------------------------------------------------------------
static uint32_t* wp_px = 0;
static int wp_w = 0, wp_h = 0;

static void wallpaper_load(void) {
    if (wp_px) free(wp_px);
    wp_px = 0;
    char path[96];
    if (!config_get(CONFIG_SYSTEM, "wallpaper", path, sizeof(path)) || !path[0]) return;
    wp_px = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    if (!wp_px) return;
    if (!image_render_cover(path, (unsigned int*)wp_px, fb_width, fb_height)) {
        free(wp_px);
        wp_px = 0;
        return;
    }
    // An SVG may leave parts transparent: there the theme's colour shows
    uint32_t bg = active_theme.desktop_bg;
    for (int i = 0; i < fb_width * fb_height; i++) {
        uint32_t c = wp_px[i];
        int a = (int)(c >> 24);
        if (a == 255) continue;
        uint32_t r = 0xFF000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            int v = ((int)((c >> sh) & 255) * a + (int)((bg >> sh) & 255) * (255 - a)) / 255;
            r |= (uint32_t)v << sh;
        }
        wp_px[i] = r;
    }
    wp_w = fb_width;
    wp_h = fb_height;
}

// The background of the scene, inside the clip rectangle
static void draw_wallpaper(void) {
    if (!wp_px || wp_w != fb_width || wp_h != fb_height) {
        draw_rect(0, 0, fb_width, fb_height, active_theme.desktop_bg);
        return;
    }
    int x0 = gfx_cx0 > 0 ? gfx_cx0 : 0, x1 = gfx_cx1 < fb_width ? gfx_cx1 : fb_width;
    int y0 = gfx_cy0 > 0 ? gfx_cy0 : 0, y1 = gfx_cy1 < fb_height ? gfx_cy1 : fb_height;
    if (x1 <= x0) return;
    for (int y = y0; y < y1; y++)
        memcpy(&backbuffer[y * fb_width + x0], &wp_px[y * fb_width + x0], (size_t)(x1 - x0) * 4);
}

// Messaggi arrivati: finestre nuove o ridisegnate, finestre chiuse
// Lo schermo ha cambiato misura (l'app settings): lo si riprende, con la
// misura nuova e il framebuffer rimappato, si rifanno i buffer grandi
// quanto lui, e mouse e finestre si rimettono dentro. Le finestre
// ingrandite prendono la misura nuova.
static void de_schermo_nuovo(void) {
    display_info_t d;
    if (display_take(&d) != 0) return;
    fb = d.fb;
    fb_width = d.width;
    fb_height = d.height;
    fb_pitch = d.pitch / 4;
    free(backbuffer);
    free(shadow_buffer);
    backbuffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_buffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_ready = 0;
    cursor_drawn_x = -1;
    if (mouse_x >= fb_width)  mouse_x = fb_width - 1;
    if (mouse_y >= fb_height) mouse_y = fb_height - 1;
    start_menu_close();                 // il menu si riapre al suo posto nuovo
    sm_bg_ok = 0;
    for (int i = 0; i < DE_MAX_WINS; i++) {
        de_win_t* w = &de_wins[i];
        if (!w->used) continue;
        if (w->is_maximized) {
            de_send(w, WIN_RESIZE, (uint32_t)fb_width,
                    (uint32_t)app_h_from_de((fb_height - dock_reserved_h()) - w->y), 0);
            continue;
        }
        // La barra del titolo deve restare raggiungibile
        int ow, oh;
        de_win_size(w, &ow, &oh);
        if (w->x + ow > fb_width)  w->x = fb_width - ow;
        if (w->y + oh > fb_height - TASKBAR_BASE_H) w->y = fb_height - TASKBAR_BASE_H - oh;
        if (w->x < 0) w->x = 0;
        if (w->y < PANEL_BAR_H) w->y = PANEL_BAR_H;
    }
}

static int de_handle_messages(void) {
    int redraw = 0;
    msg_t m;
    while (msg_receive(&m, 0)) {
        if (m.from == 0 && m.type == SCREEN_CHANGED) {
            de_schermo_nuovo();
            wallpaper_load();               // again, as big as the new screen
            damage_all();
            continue;
        }
        if (m.type == WALLPAPER_CHANGED) {
            wallpaper_load();
            damage_all();
            continue;
        }
        // Il tema e' cambiato (comando theme): si ricarica e lo si dice a ogni
        // finestra, che le app disegnano da se'
        // The dock's settings changed (Settings > Dock): the icons' size
        if (m.type == DOCK_CHANGED) {
            dock_read_config();
            dock_maximized_refit();
            damage_all();
            continue;
        }
        if (m.type == THEME_CHANGED) {
            char tema[64];
            theme_get(tema);
            theme_load(tema);
            sm_bg_ok = 0;                   // lo strato fisso del menu ha i colori vecchi
            wallpaper_load();               // an SVG's transparent parts show the theme's colour
            for (int i = 0; i < DE_MAX_WINS; i++)
                if (de_wins[i].used) de_send(&de_wins[i], WIN_THEME, 0, 0, 0);
            damage_all();
            continue;
        }
        int surf = (int)m.data[0];
        if (surf < 0) continue;
        if (m.type == WIN_SHOW) {
            int idx = de_find_surf(surf);
            if (idx < 0) { de_win_new(surf, m.from); damage_all(); }
            else if (!de_wins[idx].is_minimized) {
                // A new frame of the app: only its window (and its shadow),
                // unless its size changed
                de_win_t* w = &de_wins[idx];
                int ow, oh;
                de_win_size(w, &ow, &oh);
                if (ow != w->shown_w || oh != w->shown_h) { w->shown_w = ow; w->shown_h = oh; damage_all(); }
                else damage(w->x - SH_REACH, w->y, ow + 2 * SH_REACH, oh + SH_REACH);
                damage_peek();                  // its picture in the previews
            }
        } else if (m.type == WIN_RAISE) {
            // Un'app chiede il primo piano per una sua finestra (un dialogo
            // aperto, quando si e' cliccata la finestra sotto): solo per le
            // sue, non per quelle degli altri
            int idx = de_find_surf(surf);
            if (idx >= 0 && de_wins[idx].pid == m.from) {
                de_wins[idx].is_minimized = 0;
                de_raise(idx);
                de_update_focus();
                damage_all();
            }
        } else if (m.type == SURF_MOVED && m.from == 0) {
            // Its app gave it a new size: the kernel moved it, ask where
            int idx = de_find_surf(surf);
            if (idx >= 0) de_wins[idx].sa = surface_where(surf, &de_wins[idx].sbytes);
            damage_all();
        } else if (m.type == WIN_GONE && m.from == 0) {   // solo dal kernel
            de_win_gone(surf);
            dock_menu = -1;               // the dock's items move: its cloud closes
            dock_peek = -1;
            damage_all();
        }
    }
    return redraw;
}

// ============================================================================
// IL FOTOGRAMMA
// ============================================================================
// ============================================================================
// WHAT TO REDRAW. Most frames change a small part of the screen: the
// particles rising from a tray (16 times a second, even with nothing else
// going on), the clock and the robot's eyes (once a second), one app's
// window (its new frame). Those mark small rectangles; everything else (a
// window dragged, a menu, a click) marks the whole screen. Each rectangle
// is redrawn with the clip set (gfx_clip_set): the whole scene, in the same
// order, so windows on top of each other come out right, but every
// primitive works only inside it, and swap_buffers compares and copies only
// its tiles. Before, the whole screen was drawn and compared every time:
// 16% of the processor with the desktop idle.
// ============================================================================
#define DMG_MAX 12
static int dmg_full = 1;                 // the first frame is whole
static int dmg_n = 0;
static int dmg_r[DMG_MAX][4];

static void damage_all(void) { dmg_full = 1; }

static void damage(int x, int y, int w, int h) {
    if (dmg_full) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb_width)  w = fb_width - x;
    if (y + h > fb_height) h = fb_height - y;
    if (w <= 0 || h <= 0) return;
    // A rectangle that meets one already marked (or comes within a few
    // pixels of it) joins it: every rectangle runs the whole scene again,
    // so overlapping ones cost twice (02-12-2026: a window dragged marked
    // two for every movement of the mouse, mostly on top of each other)
    for (int i = 0; i < dmg_n; i++) {
        int* r = dmg_r[i];
        if (x > r[0] + r[2] + 16 || r[0] > x + w + 16 || y > r[1] + r[3] + 16 || r[1] > y + h + 16) continue;
        int x0 = x < r[0] ? x : r[0], y0 = y < r[1] ? y : r[1];
        int x1 = x + w > r[0] + r[2] ? x + w : r[0] + r[2];
        int y1 = y + h > r[1] + r[3] ? y + h : r[1] + r[3];
        dmg_n--;                                   // out of the list, then in again grown
        r[0] = dmg_r[dmg_n][0]; r[1] = dmg_r[dmg_n][1]; r[2] = dmg_r[dmg_n][2]; r[3] = dmg_r[dmg_n][3];
        damage(x0, y0, x1 - x0, y1 - y0);          // it may meet others now
        return;
    }
    if (dmg_n == DMG_MAX) { dmg_full = 1; return; }
    dmg_r[dmg_n][0] = x; dmg_r[dmg_n][1] = y; dmg_r[dmg_n][2] = w; dmg_r[dmg_n][3] = h;
    dmg_n++;
}

// Where draw_tray_particles draws around a tray (cx, base)
static void damage_particles_at(int cx, int base) { damage(cx - 8, base - 30, 17, 32); }

static void damage_particles(void) {
    for (int i = 0; i < DE_MAX_WINS; i++) {
        int cx, base;
        if (window_tray(i, &cx, &base)) damage_particles_at(cx, base);
    }
    if (robots_open) damage_robots_clouds();          // the sparks on the box's trays
}

// A new second: the clock in the taskbar and the robot's eyes
static void damage_second(void) {
    damage((fb_width - taskbar_w) / 2 - SHELF_SHADOW, taskbar_panel_top(), taskbar_w + 2 * SHELF_SHADOW, taskbar_panel_h());
    for (int r = 0; r < robot_n; r++) {              // their eyes change colour
        int mx, my;
        if (robot_pos(r, &mx, &my)) damage(mx - 2, my - 2, MASCOT_W + 4, MASCOT_H + 4);
    }
}

static void render_desktop(void);

// The frame: what was marked, then nothing is marked any more
// The robot reads the scene around it (sample_ambient, up to 10 pixels
// away) to colour its reflections: a rectangle touching it must take in all
// it reads, or it would read last frame's pixels outside the clip
static void damage_around_one(int mx, int my);
static void damage_around_mascot(void) {
    for (int r = 0; r < robot_n; r++) {
        int mx, my;
        if (robot_pos(r, &mx, &my)) damage_around_one(mx, my);
    }
}
static void damage_around_one(int mx, int my) {
    int ax = mx - 16, ay = my - 16, aw = MASCOT_W + 32, ah = MASCOT_H + 32;
    for (int i = 0; i < dmg_n; i++) {
        int* r = dmg_r[i];
        if (r[0] >= ax + aw || r[0] + r[2] <= ax || r[1] >= ay + ah || r[1] + r[3] <= ay) continue;
        int x0 = r[0] < ax ? r[0] : ax, y0 = r[1] < ay ? r[1] : ay;
        int x1 = r[0] + r[2] > ax + aw ? r[0] + r[2] : ax + aw;
        int y1 = r[1] + r[3] > ay + ah ? r[1] + r[3] : ay + ah;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > fb_width) x1 = fb_width;
        if (y1 > fb_height) y1 = fb_height;
        r[0] = x0; r[1] = y0; r[2] = x1 - x0; r[3] = y1 - y0;
    }
}

// The frosted marble (marble.c) blurs what lies behind the shelf, reading
// up to SHELF_BLUR_READ pixels around it: a rectangle touching that area
// must take in the whole of it, or the blur would read last frame's pixels
// outside the clip, the marble itself among them (a seam in the shelf)
#define SHELF_BLUR_READ 30         // 3 * BLUR_R in marble.c
static void damage_around_shelf(void) {
    int ax = (fb_width - taskbar_w) / 2 - SHELF_BLUR_READ, ay = shelf_top() - SHELF_BLUR_READ;
    int aw = taskbar_w + 2 * SHELF_BLUR_READ, ah = SHELF_DEPTH + SHELF_FACE + 2 * SHELF_BLUR_READ;
    for (int i = 0; i < dmg_n; i++) {
        int* r = dmg_r[i];
        if (r[0] >= ax + aw || r[0] + r[2] <= ax || r[1] >= ay + ah || r[1] + r[3] <= ay) continue;
        int x0 = r[0] < ax ? r[0] : ax, y0 = r[1] < ay ? r[1] : ay;
        int x1 = r[0] + r[2] > ax + aw ? r[0] + r[2] : ax + aw;
        int y1 = r[1] + r[3] > ay + ah ? r[1] + r[3] : ay + ah;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > fb_width) x1 = fb_width;
        if (y1 > fb_height) y1 = fb_height;
        r[0] = x0; r[1] = y0; r[2] = x1 - x0; r[3] = y1 - y0;
    }
}

// ----------------------------------------------------------------------------
// THE DOCK FITS THE SCREEN (04-12-2026). With big icons and many apps the
// dock would be wider than the screen and its icons would overlap. Before
// each frame the largest height at which everything fits is worked out,
// and the icons are drawn at that height when it is smaller than the one
// chosen in Settings: the dock shrinks as apps are added, and grows back
// to the chosen height as they go. With S the icons' height and r the
// logo's width over its height, dock_width is
//   2 SHELF_PAD + 22 + 2 DOCK_CLOCK_GAP + n APP_GAP + S (r (n + 2) + 1)
// (n apps, plus the logo and the robots' box as wide as the logo, plus the
// clock as wide as tall). Even heights only, at least DOCK_ICON_FLOOR.
// ----------------------------------------------------------------------------
#define DOCK_ICON_FLOOR 16
// A maximized window ends above the logo, whose size changed
static void dock_maximized_refit(void) {
    for (int i = 0; i < DE_MAX_WINS; i++) {
        de_win_t* w = &de_wins[i];
        if (w->used && w->is_maximized)
            de_send(w, WIN_RESIZE, (uint32_t)fb_width,
                    (uint32_t)app_h_from_de((fb_height - dock_reserved_h()) - w->y), 0);
    }
}
// The estimate uses the logo's shape measured at the height in use, and the
// logo drawn at another height rounds a little differently: so it shrinks
// only when the dock really drawn is too wide, grows only when the estimate
// leaves room to spare, and a height found too wide is not tried again
// until the number of apps changes (no going back and forth)
static void dock_autofit(void) {
    if (!logo_ready() || logo_h <= 0 || logo_w <= 0) return;
    dock_item_t items[DOCK_ITEMS];
    int n = dock_items(items);
    if (n != fit_n) { fit_n = n; fit_block = 1000; }
    int avail = fb_width - 20;
    int fixed = 2 * SHELF_PAD + 22 + 2 * DOCK_CLOCK_GAP + n * APP_GAP;
    int need = fixed + logo_w * (n + 2) + logo_h;           // the dock as drawn now
    int den = (logo_w + 1) * (n + 2) + logo_h;               // a slightly wider logo: margin
    int est = (avail - 4 - fixed) > 0 ? (avail - 4 - fixed) * logo_h / den : DOCK_ICON_FLOOR;
    est &= ~1;
    if (est > dock_cfg_h) est = dock_cfg_h;
    if (est >= fit_block) est = fit_block - 2;
    if (est < DOCK_ICON_FLOOR) est = DOCK_ICON_FLOOR;
    int h = logo_target_h;
    if (need > avail) {                                      // too wide: smaller
        fit_block = logo_target_h;
        h = est < logo_target_h ? est : logo_target_h - 2;
        if (h < DOCK_ICON_FLOOR) h = DOCK_ICON_FLOOR;
    } else if (est > logo_target_h) {                        // room again: bigger
        h = est;
    }
    if (h == logo_target_h) return;
    logo_target_h = h;
    dock_icons_forget();
    dock_maximized_refit();
    damage_all();
}

static void de_render(void) {
    dock_autofit();
    frame_ticks = ticks();
    if (!dmg_full) damage_around_shelf();
    if (!dmg_full) damage_around_mascot();
    // Rectangles covering most of the screen: one whole pass costs less
    // than running the scene once for each of them
    if (!dmg_full) {
        int area = 0;
        for (int i = 0; i < dmg_n; i++) area += (dmg_r[i][2] * dmg_r[i][3]) >> 8;
        if (area > ((fb_width * fb_height) >> 8) / 2) dmg_full = 1;
    }
    // The open menu keeps its own layer (sm_bg), made from a whole frame:
    // once it is made, the menu's changes redraw only its box (sm_area)
    if (dmg_full || (sm_open && !sm_bg_ok)) {
        gfx_clip_reset();
        render_desktop();
    } else {
        for (int i = 0; i < dmg_n; i++) {
            gfx_clip_set(dmg_r[i][0], dmg_r[i][1], dmg_r[i][2], dmg_r[i][3]);
            render_desktop();
        }
        gfx_clip_reset();
#ifdef DE_CHECK
        // Test build (-DDE_CHECK): the clipped frame must equal a whole one.
        // Into the kernel's log (syscall 1): print would go to the console.
        // Build it as build_apps.sh builds de.edxi, with -DDE_CHECK added:
        //   i686-elf-gcc $F -O2 -DDE_CHECK -DGFX_BACKBUFFER_PTR -I. -I./antem_libc -c de.c -o de.o
        // then use the desktop for a while and run "dmesg | grep DE_CHECK"
#define klog(t) asm volatile ("int $0x80" : : "a"(1), "b"((unsigned int)(t)) : "memory")
        static uint32_t* check = 0;
        int dmg_saved = dmg_n;
        int dmg_copy[DMG_MAX][4];
        for (int r = 0; r < dmg_n; r++) for (int k = 0; k < 4; k++) dmg_copy[r][k] = dmg_r[r][k];
        if (!check) check = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
        if (check) {
            int n = fb_width * fb_height;
            for (int i = 0; i < n; i++) check[i] = backbuffer[i];
            render_desktop();
            int diff = 0, first = -1, x0 = 99999, y0 = 99999, x1 = -1, y1 = -1;
            for (int i = 0; i < n; i++) if (check[i] != backbuffer[i]) {
                if (first < 0) first = i;
                diff++;
                int xx = i % fb_width, yy = i / fb_width;
                if (xx < x0) x0 = xx; if (xx > x1) x1 = xx; if (yy < y0) y0 = yy; if (yy > y1) y1 = yy;
            }
            static int reported = 0, checks = 0;
            if (checks++ == 0) klog("DE_CHECK: on, comparing every clipped frame");
            if (checks == 2000) klog("DE_CHECK: 2000 clipped frames compared");
            if (diff && reported < 60) {
                char line[200], num[16];
                strcpy(line, "DE_CHECK: ");
                itoa(diff, num, 10); strcat(line, num);
                strcat(line, " px in ");
                itoa(x0, num, 10); strcat(line, num); strcat(line, ",");
                itoa(y0, num, 10); strcat(line, num); strcat(line, "-");
                itoa(x1, num, 10); strcat(line, num); strcat(line, ",");
                itoa(y1, num, 10); strcat(line, num);
                {
                    int fx = first % fb_width, fy = first / fb_width;
                    strcat(line, " @"); itoa(fx, num, 10); strcat(line, num);
                    strcat(line, ","); itoa(fy, num, 10); strcat(line, num);
                    strcat(line, " "); itoa((int)(check[first] & 0xFFFFFF), num, 16); strcat(line, num);
                    strcat(line, "/"); itoa((int)(backbuffer[first] & 0xFFFFFF), num, 16); strcat(line, num);
                }
                for (int r = 0; r < dmg_saved && r < 5; r++) {
                    strcat(line, " R");
                    itoa(dmg_copy[r][0], num, 10); strcat(line, num); strcat(line, ",");
                    itoa(dmg_copy[r][1], num, 10); strcat(line, num); strcat(line, "+");
                    itoa(dmg_copy[r][2], num, 10); strcat(line, num); strcat(line, "x");
                    itoa(dmg_copy[r][3], num, 10); strcat(line, num);
                }
                klog(line);
                reported++;
            }
        }
#endif
    }
    dmg_full = 0;
    dmg_n = 0;
}

static void render_desktop(void) {
    draw_wallpaper();
    render_windows();
    // Il menu e' una finestra: sta sotto la barra in alto, come nel kernel
    if (sm_open) render_start_menu(mouse_x, mouse_y);
    int top = clip_meets(0, 0, fb_width, PANEL_BAR_H + PANEL_SHADOW_H);
    if (top) draw_top_panel();
    draw_panel_menus(mouse_x, mouse_y);              // an open menu reaches down
    if (top) render_panel_controls();
    render_taskbar(mouse_x, mouse_y, is_clicking);
    taskbar_live_layer();
    draw_resize_frame();
    dock_tip();
    draw_dock_menu();
    draw_dock_peek();
    draw_robots_cloud();
    draw_robot_menu();
    render_genie_animation();
    // La tendina copre tutto: esce per ultima
    draw_panel_dropdown(mouse_x, mouse_y);
    // A robot being carried flies over everything, the panel too
    if (robot_drag >= 0) draw_mascot(mouse_x - robot_grab_dx, mouse_y - robot_grab_dy);
    swap_buffers();
    // La freccia resta sullo schermo durante lo swap: si riposiziona solo se
    // il mouse si e' spostato (come nel kernel)
    if (cursor_drawn_x != mouse_x || cursor_drawn_y != mouse_y)
        cursor_move(mouse_x, mouse_y);
}

// Finche' non cambia, la scena e' identica: basta spostare la freccia (come
// compute_hover_sig nel kernel). Contano i pulsanti della finestra in primo
// piano, che si accendono sotto il mouse, e la voce del menu sotto di lui.
// Il resto lo ridisegnano le app (WIN_SHOW) o i clic.
// What the mouse is over, in three parts that redraw different areas
// (01-12-2026: a change used to redraw the whole screen, which in QEMU's
// emulated processor made the cursor stop for a moment over the dock and
// the window buttons):
//   - the front window's three buttons: only their area (hover_btn_area)
//   - the dock's item under the mouse, whose name shows above it: only the
//     strip from that name's cloud down (hover_dock_area)
//   - the top bar's menus, the Main menu, the dock's clouds: their own
//     boxes (hover_menu_area, sm_area, hover_cloud_area; 02-12-2026)
static int hover_btn_sig(void) {
    int top = de_active();
    if (top < 0) return 0;
    int btn_x, max_x, min_x, btn_y;
    window_btns(&de_wins[top], &btn_x, &max_x, &min_x, &btn_y);
    int on = (mouse_x >= min_x && mouse_x < btn_x + WIN_BTN &&
              mouse_y >= btn_y && mouse_y < btn_y + WIN_BTN);
    return (top + 1) * 2 + on;
}
static void hover_btn_area(void) {
    int top = de_active();
    if (top < 0) return;
    int btn_x, max_x, min_x, btn_y;
    window_btns(&de_wins[top], &btn_x, &max_x, &min_x, &btn_y);
    damage(min_x - 4, btn_y - 4, btn_x + WIN_BTN - min_x + 8, WIN_BTN + 8);
}
static int hover_dock_sig(void) {
    dock_hover = dock_icon_at(mouse_x, mouse_y);
    if (dock_hover < 0 && logo_ready()) {
        int tb_x = (fb_width - taskbar_w) / 2, cl = clock_left(tb_x, taskbar_w);
        if (robots_box_hit(mouse_x, mouse_y)) dock_hover = HOVER_ROBOTS;
        else if (mouse_x >= cl && mouse_x < cl + clock_d() &&
                 mouse_y >= logo_bottom() - clock_d() && mouse_y < logo_bottom()) dock_hover = HOVER_CLOCK;
    }
    return dock_hover;
}
static void hover_dock_area(void) {
    // the name's cloud is centred on its icon and no wider than a long name
    int tb_x = (fb_width - taskbar_w) / 2;
    int y0 = dock_tip_top() - 6;
    damage(tb_x - 160, y0, taskbar_w + 320, fb_height - y0);
}

// The top bar's menu titles and the open drop-down's entries: only the bar
// and the drop-down (with its shadow) are drawn again (01-12-2026: the
// whole screen made the cursor jump in QEMU while running down a menu)
static int hover_menu_sig(void) {
    int sig = 2 + menu_title_at(de_active(), mouse_x, mouse_y);
    return sig * 41 + 2 + menu_item_at(mouse_x, mouse_y);
}
static void hover_menu_area(void) {
    damage(0, 0, fb_width, PANEL_BAR_H);
    if (de_menu_win < 0 || de_menu_idx < 0 || !de_wins[de_menu_win].used) return;
    surface_header_t* h = menu_hd(de_menu_win);
    int dx = menu_title_box(h, de_menu_idx, 0);
    int dw = menu_drop_w(h, de_menu_idx);
    int dh = menu_items_of(de_menu_win, de_menu_idx) * MENU_ITEM_H + 6;
    damage(dx - SH_REACH, PANEL_BAR_H, dw + 2 * SH_REACH, dh + SH_REACH);
}

// The open Main menu: only its box and shadow (02-12-2026)
static int hover_sm_sig(void) {
    return sm_open ? 2 + sm_target_at(mouse_x, mouse_y) : 0;
}
// Where a target of the menu is drawn (a tile, a tab, Exit): 0 if nowhere.
// The hover redraws only the one left and the one entered (05-12-2026: the
// whole menu, its fifteen icons, at every move made the mouse jerk)
static int sm_target_rect(int code, int* rx, int* ry, int* rw, int* rh) {
    int x = sm_x, y = sm_y, tx = x + SM_W / 2;
    if (code == SM_PRESS_TAB_APPS) { *rx = tx - SM_TAB_W - 2; *ry = y + SM_TAB_Y; *rw = SM_TAB_W; *rh = SM_TAB_H; return 1; }
    if (code == SM_PRESS_TAB_SYS)  { *rx = tx + 2; *ry = y + SM_TAB_Y; *rw = SM_TAB_W; *rh = SM_TAB_H; return 1; }
    if (code == SM_PRESS_EXIT) { *rx = x + SM_EXIT_X; *ry = y + SM_EXIT_Y; *rw = SM_EXIT_W; *rh = SM_EXIT_H; return 1; }
    if (code == SM_PRESS_PREV || code == SM_PRESS_NEXT) {
        int lx, r2, dx, py;
        sm_pager_place(sm_pages(sm_filter()), &lx, &r2, &dx, &py);
        *rx = code == SM_PRESS_PREV ? lx : r2; *ry = py; *rw = SM_PG_W; *rh = SM_PG_H;
        return 1;
    }
    if (code < 0) return 0;
    int n = sm_filter();
    for (int k = sm_scroll * SM_COLS; k < n && k < (sm_scroll + SM_ROWS) * SM_COLS; k++)
        if (sm_hits[k] == code) {
            *rx = x + SM_GRID_X + (k % SM_COLS) * SM_TILE_W;
            *ry = y + SM_GRID_Y + (k / SM_COLS - sm_scroll) * SM_TILE_H;
            *rw = SM_TILE_W; *rh = SM_TILE_H;
            return 1;
        }
    return 0;
}
static void sm_hover_area(int old_sig, int new_sig) {
    int sig[2] = { old_sig, new_sig };
    for (int i = 0; i < 2; i++) {
        int rx, ry, rw, rh;
        // an Aqua pill reaches a pixel or two beyond its box (its shadow)
        if (sig[i] >= 1 && sm_target_rect(sig[i] - 2, &rx, &ry, &rw, &rh)) damage(rx - 3, ry - 3, rw + 6, rh + 6);
    }
}
// The pages' slide: the grid is drawn again at every frame until it ends
static void sm_slide_tick(uint32_t now) {
    if (!sm_slide_on) return;
    if (!sm_open || (int)(now - sm_slide_t0) >= SM_SLIDE_TICKS + 1) sm_slide_on = 0;
    if (sm_open) damage(sm_x + SM_LIST_X, sm_y + SM_GRID_Y, SM_LIST_W, SM_ROWS * SM_TILE_H);
}
// The search field, for its blinking cursor
static void sm_caret_area(void) {
    damage(sm_x + SM_LIST_X + 4, sm_y + SM_LIST_Y + 4, SM_LIST_W - 8, 26);
}
static void sm_area(void) {
    damage(sm_x - SM_SHADOW - 4, sm_y - SM_SHADOW, SM_W + 2 * SM_SHADOW + 8, SM_H + 2 * SM_SHADOW + 6);
}
// The dock's clouds, the menu of an icon and the previews: only the cloud,
// its point and its shadow (02-12-2026: running over the previews redrew
// the whole screen at every picture, and the cursor jumped)
static int hover_cloud_sig(void) {
    return ((2 + dock_menu_at(mouse_x, mouse_y)) * 53 + 2 + dock_peek_at(mouse_x, mouse_y)) * 1031
           + (2 + robots_cloud_at(mouse_x, mouse_y)) * 7 + robot_menu_at(mouse_x, mouse_y);
}
static void hover_cloud_area(void) {
    int x, y, w, h, cx;
    if (dock_menu >= 0) {
        dock_menu_box(&x, &y, &w, &h, &cx);
        damage(x - SH_REACH, y - SH_REACH, w + 2 * SH_REACH, h + 10 + 2 * SH_REACH);
    }
    if (dock_peek >= 0) {
        int inst[DE_MAX_WINS], shown, more;
        int total = peek_list(inst);
        if (total >= 2) {
            peek_box(total, &x, &y, &w, &h, &cx, &shown, &more);
            damage(x - SH_REACH, y - SH_REACH, w + 2 * SH_REACH, h + 10 + 2 * SH_REACH);
        }
    }
    damage_robots_clouds();
}

// Pressione del tasto sinistro
// A press inside the front window's content, with nothing of the desktop
// open: only the app answers it (with a frame of its own), so the screen is
// not drawn again for the button going down or up (02-12-2026)
static int click_quiet = 0;

static void de_press(void) {
    click_quiet = 0;
    // Something of the desktop open (a cloud, a menu) closes with this
    // click: the screen must be drawn again
    int was_open = dock_peek >= 0 || dock_menu >= 0 || sm_open || de_menu_win >= 0 || robots_open || robot_menu >= 0;
    if (dock_menu_click()) return;
    if (dock_peek_click()) return;
    // THE ROBOTS: their box and cloud, or one taken from an app's tray, before
    // everything else (taking one does not raise the window under it)
    if (!sm_open && robots_press()) return;
    if (main_button_hit(mouse_x, mouse_y)) {
        if (sm_open) start_menu_close(); else start_menu_open();
        return;
    }
    if (sm_open && sm_inside(mouse_x, mouse_y)) { start_menu_click(mouse_x, mouse_y); return; }
    if (sm_open) { start_menu_close(); return; }        // clic nel vuoto
    if (de_menu_click()) return;
    if (de_taskbar_click(mouse_x, mouse_y)) return;

    int zone, wi = de_win_at(mouse_x, mouse_y, &zone);
    if (wi < 0) return;
    click_quiet = (!was_open && zone == 2 && de_nwins > 0 && de_order[0] == wi && de_active() == wi);
    de_raise(wi);
    if (zone == 5) {                          // un pulsante della barra
        de_pressed_win = wi;
        de_pressed_btn = de_btn_at(&de_wins[wi], mouse_x, mouse_y);
    } else if (zone == 4) {                   // l'angolo: si ridimensiona
        de_resizing = wi;
        de_resize_follow();
    } else if (zone == 1 && !de_wins[wi].is_maximized) {   // barra del titolo: si trascina
        de_drag = wi;
        de_drag_dx = mouse_x - de_wins[wi].x;
        de_drag_dy = mouse_y - de_wins[wi].y;
    } else if (zone == 2) {
        de_mouse_win = wi;                    // il tasto e' dell'app fino al rilascio
    }
}

// Rilascio del tasto sinistro
static void de_release(void) {
    robot_release();
    start_menu_release(mouse_x, mouse_y);
    de_drag = -1;
    if (de_pressed_win >= 0) de_btn_release();
    if (de_resizing >= 0) {
        de_win_t* w = &de_wins[de_resizing];
        de_send(w, WIN_RESIZE, (uint32_t)de_frame_w, (uint32_t)app_h_from_de(de_frame_h), 0);
        de_resizing = -1;
    }
}

// Uscendo, il desktop chiude le app che hanno una finestra: senza di lui
// resterebbero vive senza che nessuno le mostri
static void de_close_apps(void) {
    for (int i = 0; i < DE_MAX_WINS; i++) {
        if (!de_wins[i].used || de_wins[i].pid <= 0) continue;
        int pid = de_wins[i].pid;
        proc_kill(pid);
        for (int k = i; k < DE_MAX_WINS; k++)       // le sue altre finestre
            if (de_wins[k].pid == pid) de_wins[k].used = 0;
    }
}

// A line in the kernel's log: "de: STEP (N.NN s since the desktop started)"
static uint32_t de_t0 = 0;
static void de_step(const char* step) {
    uint32_t t = ticks() - de_t0;
    char line[120], num[12];
    strcpy(line, "de: ");
    strcat(line, step);
    strcat(line, " (");
    itoa((int)(t / 100), num, 10); strcat(line, num); strcat(line, ".");
    itoa((int)(t % 100 / 10), num, 10); strcat(line, num);
    itoa((int)(t % 10), num, 10); strcat(line, num);
    strcat(line, " s)");
    // straight into the kernel's log (syscall 1): print would write to the
    // console the desktop was started from
    asm volatile ("int $0x80" : : "a"(1), "b"((unsigned int)line) : "memory");
}

void main() {
    de_t0 = ticks();
    if (!de_wins_grow()) { print("de.edxi: no memory for the windows."); return; }
    display_info_t d;
    if (display_take(&d) != 0) {
        print("de.edxi: the screen already belongs to another app.");
        return;
    }
    // gfx.c disegna nel suo backbuffer e lo riversa in fb: basta dirgli dove
    // sta lo schermo in questa memoria
    fb = d.fb;
    fb_width = d.width;
    fb_height = d.height;
    fb_pitch = d.pitch / 4;               // le righe dello schermo, in pixel
    // gfx.c in user space ha il backbuffer come puntatore (GFX_BACKBUFFER_PTR):
    // per le app punta alla loro superficie, qui a un buffer grande quanto lo
    // schermo, come quello del kernel
    backbuffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_buffer = (uint32_t*)malloc((size_t)fb_width * fb_height * 4);
    shadow_ready = 0;
    cursor_drawn_x = -1;

    char tema[64];
    theme_get(tema);                    // il tema corrente, scelto dal kernel
    theme_load(tema);
    dock_read_config();
    pins_load();                           // the apps pinned to the dock
    robots_init();                         // robot 1, in its box
    // Each step of the start says when it is done, in the kernel's log (and
    // so on the serial port): a machine stuck at "Preparing the desktop..."
    // shows where (06-12-2026)
    de_step("theme, dock and robots ready");
    sm_preload();                          // the Main menu's icons, before the first frame
    de_step("Main menu's icons and tiles ready");
    wallpaper_load();                      // before the first frame: the boot screen waits for it
    de_step("wallpaper ready");

    mouse_x = fb_width / 2;
    mouse_y = fb_height / 2;
    get_time(&ora);
    render_desktop();

    input_event_t ev[32];
    int ctrl = 0;
    uint32_t last_tick = ticks();
    int last_hover = 0, last_hover_btn = 0, last_hover_dock = -1, last_hover_menu = 0, last_hover_cloud = 0;
    while (1) {
        // Un fotogramma almeno ogni 20 battiti, perche' l'orologio deve
        // avanzare; mentre un'animazione e' in corso, a ogni battito
        int n = input_wait(ev, 32, de_animating() ? 1 : 6);
        int moved = 0;
        uint32_t now = ticks();
        int moved_anim = de_anim_step((int)(now - last_tick));
        if (moved_anim == ANIM_ALL) damage_all();
        else if (moved_anim == ANIM_GENIE) genie_damage();   // only where it goes
        sm_slide_tick(now);
        // Le particelle dei vassoi salgono sempre: un fotogramma ogni 6 battiti,
        // come fa il kernel (only their rectangles are drawn again)
        if (now / PARTICLE_STEP != last_tick / PARTICLE_STEP) damage_particles();
        last_tick = now;

        for (int i = 0; i < n; i++) {
            if (ev[i].type == INPUT_MOUSE) {
                mouse_x += ev[i].dx;
                mouse_y -= ev[i].dy;           // il mouse conta verso l'alto
                if (mouse_x < 0) mouse_x = 0;
                if (mouse_y < 0) mouse_y = 0;
                if (mouse_x >= fb_width)  mouse_x = fb_width - 1;
                if (mouse_y >= fb_height) mouse_y = fb_height - 1;
                int click = ev[i].buttons & 1;
                int rclick = (ev[i].buttons >> 1) & 1;
                if (rclick && !is_rclicking) { de_right_press(); damage_all(); }
                is_rclicking = rclick;
                if (click && !is_clicking) de_press();
                else if (!click && is_clicking) de_release();
                if (robot_drag >= 0) damage_all();
                if (de_drag >= 0) {
                    // Only where the window was and where it is now, with
                    // its shadow (02-12-2026: the whole screen at every move)
                    de_win_t* dw = &de_wins[de_drag];
                    int ow, oh;
                    de_win_size(dw, &ow, &oh);
                    damage(dw->x - SH_REACH, dw->y - 4, ow + 2 * SH_REACH, oh + SH_REACH + 4);
                    de_wins[de_drag].x = mouse_x - de_drag_dx;
                    de_wins[de_drag].y = mouse_y - de_drag_dy;
                    // The title bar never goes under the top bar (it could
                    // not be grabbed again there), nor off the bottom
                    if (de_wins[de_drag].y < PANEL_BAR_H) de_wins[de_drag].y = PANEL_BAR_H;
                    if (de_wins[de_drag].y > fb_height - WIN_TITLE_H) de_wins[de_drag].y = fb_height - WIN_TITLE_H;
                    damage(dw->x - SH_REACH, dw->y - 4, ow + 2 * SH_REACH, oh + SH_REACH + 4);
                }
                if (de_resizing >= 0) { de_resize_follow(); damage_all(); }
                if (click != is_clicking) { is_clicking = click; if (!click_quiet) damage_all(); }
                moved = 1;
            } else if (ev[i].type == INPUT_KEY) {
                int sc = ev[i].scancode;
                if (sc == 0x1D) ctrl = 1;                  // Ctrl, anche quello destro (E0 1D)
                if (sc == 0x9D) ctrl = 0;
                // Ctrl+F12: il desktop esce. Lo schermo torna a chi l'aveva
                // (la console, o il desktop del kernel)
                if (sc == 0x58 && ctrl) { de_close_apps(); return; }
                if (dock_menu >= 0 && sc == 0x01) { dock_menu = -1; damage_all(); }   // Esc
                if ((robots_open || robot_menu >= 0) && sc == 0x01) { robots_open = 0; robot_menu = -1; damage_all(); }
                if (dock_peek >= 0 && sc == 0x01) { dock_peek = -1; damage_all(); }
                else if (sm_open) {
                    if (!(sc & 0x80)) { start_menu_key((uint8_t)sc, ev[i].ch); damage_all(); }
                } else if (de_active() >= 0) {
                    // The scan code and the character the kernel made of it
                    de_send(&de_wins[de_active()], WIN_KEY, (uint32_t)sc, (uint32_t)ev[i].ch, 0);
                }
            }
        }

        // Il mouse all'app: a quella in cui si e' premuto il tasto finche'
        // non lo si rilascia, altrimenti a quella sotto il puntatore. Un
        // messaggio per giro, non uno per movimento, per non riempirle la
        // casella.
        // Not while a top bar menu is open: the mouse belongs to the menu,
        // and the app under the drop-down would light up what is under it
        // (and draw its window again at every move)
        if (moved && de_drag < 0 && de_resizing < 0 && !sm_open && de_menu_win < 0) {
            int zone = 0, wi = de_mouse_win;
            if (wi < 0) { wi = de_win_at(mouse_x, mouse_y, &zone); if (zone != 2) wi = -1; }
            if (wi >= 0) {
                de_win_t* w = &de_wins[wi];
                de_send(w, WIN_MOUSE, (uint32_t)(mouse_x - w->x - WIN_BORDER),
                        (uint32_t)(mouse_y - w->y - WIN_TITLE_H), (uint32_t)is_clicking);
            }
            if (!is_clicking) de_mouse_win = -1;
        }
        // Pulsanti della finestra e voci del menu si accendono sotto il mouse:
        // si ridisegna solo se la firma cambia
        if (moved) {
            int hs = hover_sm_sig();
            if (hs != last_hover) { sm_hover_area(last_hover, hs); last_hover = hs; }
            int hc = hover_cloud_sig();
            if (hc != last_hover_cloud) { last_hover_cloud = hc; hover_cloud_area(); }
            int hm = hover_menu_sig();
            if (hm != last_hover_menu) { last_hover_menu = hm; hover_menu_area(); }
            int hb = hover_btn_sig();
            if (hb != last_hover_btn) { last_hover_btn = hb; hover_btn_area(); }
            int hd = hover_dock_sig();
            if (hd != last_hover_dock) { last_hover_dock = hd; hover_dock_area(); }
        }
        de_handle_messages();                 // marks what the messages change
        de_update_focus();
        // Col menu aperto il cursore della ricerca lampeggia
        static uint32_t last_blink = 0;
        if (sm_open && ticks() / 50 != last_blink) { last_blink = ticks() / 50; sm_caret_area(); }
        // Confirm turns back into Shutdown when its three seconds are over,
        // even with the mouse still (06-12-2026: it waited for something
        // else to redraw the menu)
        if (sm_exit_armed_until && ticks() >= sm_exit_armed_until) {
            sm_exit_armed_until = 0;
            if (sm_open) damage(sm_x + SM_EXIT_X - 3, sm_y + SM_EXIT_Y - 3, SM_EXIT_W + 6, SM_EXIT_H + 6);
        }

        rtc_time_t adesso;
        get_time(&adesso);
        if (adesso.second != ora.second) { ora = adesso; damage_second(); }

        if (dmg_full || dmg_n) {
            static int first = 1;
            de_render();
            if (first) { first = 0; de_step("first frame on the screen"); }
        }
        else if (moved) cursor_move(mouse_x, mouse_y);   // solo la freccia
    }
}
