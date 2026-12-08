// Third-Millennium Operating System - Settings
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

// Built by build_apps.sh (header_gui.bin), installed as
// /system/sys_apps/settings.edxi: the Settings item of the Main menu opens it.
//
// The system settings. The first page is a grid of icons (gui_icon), one
// per panel, in two groups; a click opens the panel, whose "All settings"
// button goes back. The icons are SVG files in /system/icons/apps/settings/
// (default.svg is the app's own, on the dock).
//   Screen      the resolution, among those the kernel can switch to. After
//               the switch the app asks whether to keep it and goes back by
//               itself after 15 seconds without an answer (if the screen
//               became unreadable you could not answer). Kept: saved in this
//               computer's configuration file (screen = WxH).
//   Keyboard    the layout (keyboard = it), applied at once by the kernel,
//               which turns keys into characters for every program. A field
//               to try it, and the keyboard drawn from the layout's own
//               tables (keyboard_layout_tables), its keys lit while pressed.
//   Appearance  the theme, among the files in /system/themes (the kernel
//               saves the choice in system.conf).
//   Dock        the size of the icons on the dock (dock_icon_size in
//               system.conf), applied at once by the desktop (DOCK_CHANGED).
//   About       the system, the computer, memory, disk, screen, keyboard.

#include "gfx.h"
#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "antem_libc/unistd.h"

int main_win = 0;

#define ICONS        "/system/icons/apps/settings/"
#define TRIAL_TICKS  1500            // 15 seconds, at 100 ticks per second
#define GREY         0xFF4A5566
#define LINE         0xFFC8CDD4

enum { PAGE_GRID, PAGE_SCREEN, PAGE_KEYBOARD, PAGE_APPEARANCE, PAGE_DOCK, PAGE_ABOUT };
static int page = PAGE_GRID;
static int drawn = -1;               // the page of the last frame

static char computer[96] = "";
static int live = 0;                 // running from the USB stick (the disk in memory)

static void cmd_back(void) { page = PAGE_GRID; }

// The top of every panel: back to the grid, the panel's icon and name
static void header(const char* icon, const char* name) {
    gui_action_button(ANCHOR_TL, 16, 12, 112, 28, BUTTON_DEFAULT, 0xFF000000, "All settings", cmd_back);
    char path[96];
    strcpy(path, ICONS);
    strcat(path, icon);
    gui_imageview(0, ANCHOR_TL, 142, 8, 36, 36, path);
    gui_text_bold(ANCHOR_TL, 186, 18, name, 0xFF000000);
    gui_panel(ANCHOR_FILL_H, 16, 52, 16, 1, LINE);
}

// ---------------------------------------------------------------- the grid
typedef struct { const char* icon; const char* label; int page; } entry_t;
static const entry_t hardware[] = {
    { "screen.svg",   "Screen",   PAGE_SCREEN },
    { "keyboard.svg", "Keyboard", PAGE_KEYBOARD },
};
static const entry_t system_items[] = {
    { "appearance.svg", "Appearance", PAGE_APPEARANCE },
    { "dock.svg",       "Dock",       PAGE_DOCK },
    { "about.svg",      "About",      PAGE_ABOUT },
};

static void group(const char* title, int y, const entry_t* e, int n, int slot) {
    gui_text_bold(ANCHOR_TL, 24, y, title, GREY);
    gui_panel(ANCHOR_FILL_H, 24, y + 20, 24, 1, LINE);
    for (int i = 0; i < n; i++) {
        char path[96];
        strcpy(path, ICONS);
        strcat(path, e[i].icon);
        if (gui_icon(slot + i, ANCHOR_TL, 24 + i * 132, y + 32, 120, 110, path, e[i].label))
            page = e[i].page;
    }
}

static void page_grid(void) {
    group("Hardware", 16, hardware, 2, 0);
    group("System", 176, system_items, 3, 2);
    gui_text(ANCHOR_BL, 24, 14, "Click an icon to open its settings.", GREY);
}

// ---------------------------------------------------------------- Screen
static video_modes_t modes;
#define MODES_MAX 16                       // as many as video_modes_t has
static char mode_labels[MODES_MAX][32];
static const char* mode_items[MODES_MAX];
static int mode_choice = 0;
// Trying a new resolution: back to prev_w x prev_h unless confirmed in time
static int trial = 0;
static int prev_w = 0, prev_h = 0;
static uint32_t deadline = 0;
static char screen_note[96] = "";

// "1024 x 600", with "(panel)" for the real size of an Intel panel
static void read_modes(void) {
    video_modes(&modes);
    for (int i = 0; i < modes.count && i < MODES_MAX; i++) {
        char n[12];
        mode_labels[i][0] = '\0';
        itoa(modes.w[i], n, 10); strcat(mode_labels[i], n);
        strcat(mode_labels[i], " x ");
        itoa(modes.h[i], n, 10); strcat(mode_labels[i], n);
        if (modes.type == 2 && i == 0) strcat(mode_labels[i], "  (panel)");
        mode_items[i] = mode_labels[i];
    }
    if (modes.current >= 0) mode_choice = modes.current;
}

static void cmd_apply(void) {
    if (mode_choice < 0 || mode_choice >= modes.count || mode_choice == modes.current) return;
    int old = modes.current;
    if (video_set(modes.w[mode_choice], modes.h[mode_choice]) != 0) {
        strcpy(screen_note, "This resolution could not be switched on.");
        return;
    }
    if (old >= 0) {
        prev_w = modes.w[old];
        prev_h = modes.h[old];
        trial = 1;
        deadline = get_ticks() + TRIAL_TICKS;
    }
    screen_note[0] = '\0';
    read_modes();
}

static void cmd_keep(void) {
    trial = 0;
    char v[24], n[12];
    itoa(modes.w[modes.current], v, 10);
    strcat(v, "x");
    itoa(modes.h[modes.current], n, 10);
    strcat(v, n);
    if (config_set(CONFIG_MACHINE, "screen", v)) strcpy(screen_note, "Resolution changed and saved for this computer.");
    else strcpy(screen_note, "Resolution changed, but it could not be saved.");
}

static void cmd_revert(void) {
    trial = 0;
    video_set(prev_w, prev_h);
    read_modes();
    strcpy(screen_note, "Back to the previous resolution.");
}

static void page_screen(void) {
    header("screen.svg", "Screen");
    // The card as its driver names it; no driver: only the boot resolution
    char card[64] = "No driver for this video card: only the boot resolution";
    if (modes.name[0]) { strcpy(card, "Video card: "); strcat(card, modes.name); }
    gui_text(ANCHOR_TL, 32, 70, card, GREY);
    gui_text(ANCHOR_TL, 32, 106, "Resolution:", 0xFF000000);
    // During the trial the drop-down and Apply are off
    gui_enabled(!trial && modes.count > 1);
    gui_dropdown(ANCHOR_TL, 126, 102, 200, mode_items, modes.count, &mode_choice);
    gui_enabled(!trial && mode_choice != modes.current);
    gui_action_button(ANCHOR_TL, 338, 100, 96, 28, BUTTON_DEFAULT, 0xFF000000, "Apply", cmd_apply);
    gui_enabled(1);
    if (trial) {
        char line[96], n[12];
        int sec = (int)(deadline - get_ticks() + 99) / 100;
        if (sec < 0) sec = 0;
        strcpy(line, "Keep this resolution? Going back to the previous one in ");
        itoa(sec, n, 10); strcat(line, n);
        strcat(line, " s.");
        gui_text(ANCHOR_TL, 32, 150, line, 0xFF1C4E9A);
        gui_action_button(ANCHOR_TL, 32, 176, 110, 28, BUTTON_DEFAULT, 0xFF000000, "Keep", cmd_keep);
        gui_action_button(ANCHOR_TL, 152, 176, 110, 28, 0xFFE8E8E8, 0xFF000000, "Revert", cmd_revert);
    } else if (screen_note[0]) {
        gui_text(ANCHOR_TL, 32, 150, screen_note, 0xFF1C4E9A);
    }
    gui_text(ANCHOR_BL, 32, 12, computer, GREY);
}

// ---------------------------------------------------------------- Keyboard
static char layout_codes[8][8], layout_names[8][32];
static const char* layout_items[8];
static int layouts = 0, layout_choice = 0, layout_shown = -1;
static unsigned char keys[4][128];   // the chosen layout: plain, Shift, AltGr, Shift+AltGr
static char kb_note[80] = "";
static char try_text[256] = "";      // what is typed in "Try it" (UTF-8)
#define TRY_FIELD 7                  // its place among the page's elements

static void read_layouts(void) {
    layouts = 0;
    while (layouts < 8 && keyboard_layout_info(layouts, layout_codes[layouts], layout_names[layouts]) > 0) {
        layout_items[layouts] = layout_names[layouts];
        layouts++;
    }
    layout_choice = keyboard_layout_current();
    if (layout_choice < 0) layout_choice = 0;
}

// The keyboard drawn from the tables, in a picture of its own (gfx.c draws
// into kb_px for a moment, then the library shows it as an image)
#define KB_W 540
#define KB_H 186
#define KEY  33                      // a key, with the gap
static uint32_t kb_px[KB_W * KB_H];

static void key_cap(int x, int y, int w, int sc, const char* name) {
    int held = sc >= 0 && gui_key_held(sc);
    draw_textfield(x, y, w, KEY - 3, held ? 0xFFBFD9F7 : 0xFFFFFFFF);
    if (name) {
        draw_prop_string(name, x + (w - get_prop_string_width(name)) / 2, y + 7, 0xFF000000);
        return;
    }
    unsigned char plain = keys[0][sc], shifted = keys[1][sc], alt = keys[2][sc];
    char t[2] = { 0, 0 };
    // A letter shows as its capital; a symbol shows what Shift gives above
    // it; what AltGr gives sits in the lower right corner, in blue
    int letter = (plain >= 'a' && plain <= 'z') || (shifted && shifted == (unsigned char)(plain - 32) && plain >= 0xE0);
    if (letter) {
        t[0] = (char)shifted;
        draw_prop_string(t, x + (w - get_prop_string_width(t)) / 2, y + 7, 0xFF000000);
    } else {
        if (shifted && shifted != ' ') { t[0] = (char)shifted; draw_prop_string(t, x + 4, y - 1, 0xFF000000); }
        if (plain) { t[0] = (char)plain; draw_prop_string(t, x + 4, y + 12, 0xFF000000); }
    }
    if (alt && alt != plain && alt != ' ') { t[0] = (char)alt; draw_prop_string(t, x + w - 4 - get_prop_string_width(t), y + 12, 0xFF2F6FC0); }
}

static void draw_keyboard(void) {
    uint32_t* save_bb = backbuffer;
    int save_w = fb_width, save_h = fb_height;
    backbuffer = kb_px; fb_width = KB_W; fb_height = KB_H;
    for (int i = 0; i < KB_W * KB_H; i++) kb_px[i] = 0;          // transparent
    draw_textfield(0, 0, KB_W, KB_H, 0xFFE9EDF2);
    int x0 = 12, y = 12;
    static const unsigned char r1[] = { 0x29, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
    static const unsigned char r2[] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B };
    static const unsigned char r3[] = { 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2B };
    static const unsigned char r4[] = { 0x56, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35 };
    int full = 13 * KEY + 60;                                     // the width of every row
    for (int i = 0; i < 13; i++) key_cap(x0 + i * KEY, y, KEY - 3, r1[i], 0);
    key_cap(x0 + 13 * KEY, y, full - 13 * KEY - 3, 0x0E, "Back");
    y += KEY;
    key_cap(x0, y, 47, 0x0F, "Tab");
    for (int i = 0; i < 12; i++) key_cap(x0 + 50 + i * KEY, y, KEY - 3, r2[i], 0);
    y += KEY;
    key_cap(x0, y, 56, 0x3A, "Caps");
    for (int i = 0; i < 12; i++) key_cap(x0 + 59 + i * KEY, y, KEY - 3, r3[i], 0);
    y += KEY;
    key_cap(x0, y, 38, 0x2A, "Shift");
    for (int i = 0; i < 11; i++) key_cap(x0 + 41 + i * KEY, y, KEY - 3, r4[i], 0);
    key_cap(x0 + 41 + 11 * KEY, y, full - 41 - 11 * KEY - 3, 0x36, "Shift");
    y += KEY;
    key_cap(x0 + 120, y, 230, 0x39, " ");
    backbuffer = save_bb; fb_width = save_w; fb_height = save_h;
}

static void page_keyboard(void) {
    header("keyboard.svg", "Keyboard");
    if (layout_shown != layout_choice) {                         // the tables of the one chosen
        keyboard_layout_tables(layout_choice, keys);
        layout_shown = layout_choice;
    }
    gui_text(ANCHOR_TL, 32, 66, "Layout:", 0xFF000000);
    if (gui_listbox(ANCHOR_TL, 32, 88, 190, 124, 0, layout_items, layouts, &layout_choice)) {
        // Applied at once, and kept for this computer
        keyboard_layout_set(layout_codes[layout_choice]);
        if (config_set(CONFIG_MACHINE, "keyboard", layout_codes[layout_choice])) strcpy(kb_note, "Saved for this computer.");
        else strcpy(kb_note, "In use now, but it could not be saved.");
    }
    gui_text(ANCHOR_TL, 248, 66, "Try it:", 0xFF000000);
    gui_textbox(ANCHOR_TL, 248, 88, 316, 26, 0xFFFFFFFF, 60, try_text);   // element TRY_FIELD
    gui_text(ANCHOR_TL, 248, 126, "The keys light up as you press them;", GREY);
    gui_text(ANCHOR_TL, 248, 144, "in blue what AltGr gives.", GREY);
    if (kb_note[0]) gui_text(ANCHOR_TL, 248, 172, kb_note, 0xFF1C4E9A);
    draw_keyboard();
    gui_image(32, 228, KB_W, KB_H, kb_px);
}

// ---------------------------------------------------------------- Appearance
static char theme_files[16][64], theme_names[16][32];
static const char* theme_items[16];
static int themes = 0, theme_choice = 0;
static char theme_note[80] = "";

static void read_themes(void) {
    themes = list_dir("/system/themes", &theme_files[0][0], 64, 16);
    if (themes < 0) themes = 0;
    char current[64];
    theme_get(current);
    theme_choice = 0;
    for (int i = 0; i < themes; i++) {
        // The name, without ".json", with a capital
        strcpy(theme_names[i], theme_files[i]);
        int n = strlen(theme_names[i]);
        if (n > 5 && strcmp(theme_names[i] + n - 5, ".json") == 0) theme_names[i][n - 5] = '\0';
        if (theme_names[i][0] >= 'a' && theme_names[i][0] <= 'z') theme_names[i][0] -= 32;
        theme_items[i] = theme_names[i];
        if (strstr(current, theme_files[i])) theme_choice = i;
    }
}

// The wallpapers: the files in /system/wallpapers (JPEG or SVG), plus
// "None" (the theme's plain colour). The choice goes into system.conf
// (wallpaper) and the desktop prepares it at once (WALLPAPER_CHANGED).
#define WP_DIR "/system/wallpapers/"
#define WP_MAX 24
static char wp_files[WP_MAX][64];
static char wp_names[WP_MAX + 1][64];
static const char* wp_items[WP_MAX + 1];
static int wps = 0, wp_choice = 0;
static char wp_preview[96] = "";

static void read_wallpapers(void) {
    int n = list_dir("/system/wallpapers", &wp_files[0][0], 64, WP_MAX);
    if (n < 0) n = 0;
    char current[96] = "";
    config_get(CONFIG_SYSTEM, "wallpaper", current, sizeof(current));
    strcpy(wp_names[0], "None (the theme's colour)");
    wp_items[0] = wp_names[0];
    wps = 1;
    wp_choice = 0;
    for (int i = 0; i < n; i++) {
        // only pictures (.jpg, .jpeg, .svg), moved to the front of the list
        const char* dot = strrchr(wp_files[i], '.');
        if (!dot || (strcmp(dot, ".jpg") && strcmp(dot, ".jpeg") && strcmp(dot, ".svg"))) continue;
        char* file = wp_files[wps - 1];
        if (file != wp_files[i]) strcpy(file, wp_files[i]);
        // its name: without the extension, '_' and '-' as spaces, a capital
        char* name = wp_names[wps];
        strcpy(name, file);
        *strrchr(name, '.') = '\0';
        for (char* c = name; *c; c++) if (*c == '_' || *c == '-') *c = ' ';
        if (name[0] >= 'a' && name[0] <= 'z') name[0] -= 32;
        wp_items[wps] = name;
        char path[96];
        strcpy(path, WP_DIR);
        strcat(path, file);
        if (strcmp(path, current) == 0) wp_choice = wps;
        wps++;
    }
    if (wp_choice) { strcpy(wp_preview, WP_DIR); strcat(wp_preview, wp_files[wp_choice - 1]); }
}

static void page_appearance(void) {
    header("appearance.svg", "Appearance");
    gui_text(ANCHOR_TL, 32, 66, "Theme:", 0xFF000000);
    if (gui_listbox(ANCHOR_TL, 32, 88, 220, 150, 0, theme_items, themes, &theme_choice)) {
        char path[96];
        strcpy(path, "/system/themes/");
        strcat(path, theme_files[theme_choice]);
        if (theme_set(path) == 0) {
            int de = desktop_pid();              // the desktop and every window reload it
            if (de) { msg_t m; m.type = THEME_CHANGED; msg_send(de, &m); }
            strcpy(theme_note, "Theme changed, and kept for the next start.");
        } else {
            strcpy(theme_note, "This theme could not be read.");
        }
    }
    gui_text(ANCHOR_TL, 276, 88, "The colours of the desktop and of the", GREY);
    gui_text(ANCHOR_TL, 276, 106, "windows. Themes are files in", GREY);
    gui_text(ANCHOR_TL, 276, 124, "/system/themes.", GREY);
    if (theme_note[0]) gui_text(ANCHOR_TL, 276, 156, theme_note, 0xFF1C4E9A);

    gui_text(ANCHOR_TL, 32, 254, "Wallpaper:", 0xFF000000);
    if (gui_listbox(ANCHOR_TL, 32, 276, 220, 124, 1, wp_items, wps, &wp_choice)) {
        char path[96] = "";
        if (wp_choice > 0) { strcpy(path, WP_DIR); strcat(path, wp_files[wp_choice - 1]); }
        strcpy(wp_preview, path);
        config_set(CONFIG_SYSTEM, "wallpaper", path);
        int de = desktop_pid();
        if (de) { msg_t m; m.type = WALLPAPER_CHANGED; msg_send(de, &m); }
    }
    // A preview, with the screen's proportions
    if (wp_choice > 0 && wp_preview[0]) gui_imageview(1, ANCHOR_TL, 276, 276, 210, 124, wp_preview);
    else gui_text(ANCHOR_TL, 276, 280, "A photo (JPEG) or a drawing (SVG)", GREY);
    if (wp_choice == 0) gui_text(ANCHOR_TL, 276, 298, "in /system/wallpapers.", GREY);
}

// ---------------------------------------------------------------- Dock
// The icons' height on the dock (the marble shelf at the bottom): saved in
// system.conf (dock_icon_size) and sent to the desktop, which draws them
// again at once. The logo is the dock's first icon.
static const int dock_sizes[3] = { DOCK_ICON_DEFAULT, 52, 64 };   // the default is the smallest
static int dock_choice = -1;            // -1: not read yet
static char dock_note[96] = "";

static void page_dock(void) {
    if (dock_choice < 0) {
        char v[16];
        int h = DOCK_ICON_DEFAULT;
        if (config_get(CONFIG_SYSTEM, "dock_icon_size", v, sizeof(v))) h = atoi(v);
        dock_choice = 0;
        for (int i = 0; i < 3; i++) if (dock_sizes[i] == h) dock_choice = i;
    }
    header("dock.svg", "Dock");
    gui_text(ANCHOR_TL, 32, 66, "Size of the icons on the dock:", 0xFF000000);
    int before = dock_choice;
    gui_radio(ANCHOR_TL, 32, 92,  "Small (40 pixels, the default)", &dock_choice, 0);
    gui_radio(ANCHOR_TL, 32, 118, "Medium (52 pixels, twice the Info button)", &dock_choice, 1);
    gui_radio(ANCHOR_TL, 32, 144, "Large (64 pixels)", &dock_choice, 2);
    if (dock_choice != before) {
        char v[16];
        itoa(dock_sizes[dock_choice], v, 10);
        if (config_set(CONFIG_SYSTEM, "dock_icon_size", v)) {
            int de = desktop_pid();
            if (de > 0) { msg_t m; m.type = DOCK_CHANGED; msg_send(de, &m); }
            strcpy(dock_note, "Changed, and kept for the next start.");
        } else {
            strcpy(dock_note, "The setting could not be saved.");
        }
    }
    gui_text(ANCHOR_TL, 32, 182, "The dock is the marble shelf at the bottom of the screen.", GREY);
    if (dock_note[0]) gui_text(ANCHOR_TL, 32, 206, dock_note, 0xFF1C4E9A);
}

// ---------------------------------------------------------------- About
// The credits (03-12-2026: before, the Info button on the dock): a window
// of their own, opened by the Credits button. Its text is written once,
// in its own context (each window has its own text areas).
static int credits_win = -1;
static void cmd_credits(void) {
    if (credits_win != -1) {                    // already open: to the front
        gui_raise_window(credits_win);
        return;
    }
    credits_win = gui_spawn_window("Credits", 380, 290);
    if (credits_win == -1) return;
    gui_set_context(credits_win);
    gui_textarea_set(0,
        "Third-Millennium OS\n"
        "Developed by Alberto Sanfelice\n"
        "thornmind.it\n"
        "\n"
        "Contributors\n"
        "Andrea Simonetti: SplitMix32 for random numbers, the operating system "
        "name change from Ante-Millennium OS to Third-Millennium OS, and other "
        "great ideas.\n"
        "\n"
        "tcc, the Tiny C Compiler, is Fabrice Bellard's.\n"
        "\n"
        "Thank you, Apple\n"
        "If today we have a passion for computers, it is thanks to your great "
        "work and your care for every detail. You made generations of kids "
        "dream, and those kids, no longer kids but grown men, now create new "
        "things inspired by the artistic taste you taught them over the years.");
    gui_set_context(main_win);
}
static void cmd_credits_close(void) { gui_close_window(credits_win); credits_win = -1; }

static void credits_frame(void) {
    if (credits_win == -1) return;
    if (!gui_is_window_open(credits_win)) { credits_win = -1; return; }   // closed by its button
    gui_set_context(credits_win);
    gui_clear();
    gui_textarea(ANCHOR_TL, 10, 10, 346, 200, 0xFFF4F4F4, 0, TEXTAREA_READONLY);
    gui_action_button(ANCHOR_BC, 0, 10, 120, 25, BUTTON_DEFAULT, 0xFF000000, "Close", cmd_credits_close);
    gui_set_context(main_win);
}

static void row(int y, const char* label, const char* value) {
    gui_text_bold(ANCHOR_TL, 32, y, label, 0xFF000000);
    gui_text(ANCHOR_TL, 160, y, value, 0xFF000000);
}

static void page_about(void) {
    header("about.svg", "About");
    char v[96], n[16];
    row(70, "System", "III-Millennium OS 0.1, i686");
    row(92, "Author", "Alberto Sanfelice");
    row(114, "Computer", computer);
    sys_info_t s;
    sys_info(&s);
    itoa((int)s.cpus_found, v, 10);
    if (s.cpus_online < s.cpus_found) {
        strcat(v, " (");
        itoa((int)s.cpus_online, n, 10);
        strcat(v, n);
        strcat(v, " in use)");
    }
    row(136, "Processors", v);
    itoa((int)((s.frames_used + s.frames_free) / 256), v, 10);
    strcat(v, " MB for the apps");
    row(158, "Memory", v);
    if (s.fs_blocks) {
        int per_mb = 1024 * 1024 / (int)s.fs_block_size;
        itoa((int)(s.fs_blocks / per_mb), v, 10);
        strcat(v, " MB, ");
        itoa((int)(s.fs_free_blocks / per_mb), n, 10);
        strcat(v, n);
        strcat(v, " MB free");
        row(180, "Disk", v);
    }
    strcpy(v, live ? "the USB stick (changes last until power off)" : "the hard disk");
    row(202, "Running from", v);
    if (modes.current >= 0) row(224, "Screen", mode_labels[modes.current]);
    int k = keyboard_layout_current();
    if (k >= 0 && k < layouts) row(246, "Keyboard", layout_names[k]);
    gui_action_button(ANCHOR_TL, 32, 286, 120, 25, BUTTON_DEFAULT, 0xFF000000, "Credits", cmd_credits);
}

void main() {
    // Only one Settings window: a second launch brings the first to the front
    if (gui_single_instance()) exit(0);
    gui_set_window_size(600, 470);
    gui_set_window_min_size(600, 470);
    read_modes();
    read_layouts();
    read_themes();
    read_wallpapers();
    machine_name(computer, sizeof(computer));
    disks_info_t di;
    disks_info(&di);
    for (int i = 0; i < di.disk_count; i++) if (di.d[i].root && di.d[i].type == 1) live = 1;

    while (1) {
        gui_poll_events();
        // The trial time is over without an answer: go back
        if (trial && (int)(get_ticks() - deadline) >= 0) cmd_revert();

        gui_set_context(main_win);
        // A text field keeps nothing by itself: what was typed is read back
        // before the page is drawn again
        // (only if the last frame was this page: the elements are its own)
        if (page == PAGE_KEYBOARD && drawn == PAGE_KEYBOARD) gui_get_text(TRY_FIELD, try_text);
        drawn = page;
        gui_clear();
        switch (page) {
            case PAGE_SCREEN:     page_screen();     break;
            case PAGE_KEYBOARD:   page_keyboard();   break;
            case PAGE_APPEARANCE: page_appearance(); break;
            case PAGE_DOCK:       page_dock();       break;
            case PAGE_ABOUT:      page_about();      break;
            default:              page_grid();       break;
        }
        credits_frame();
        if (live && (page == PAGE_KEYBOARD || page == PAGE_APPEARANCE))
            gui_text(ANCHOR_BR, 32, 12, "From the USB stick: settings last until power off.", GREY);

        // During the trial wake up every tenth of a second for the countdown;
        // otherwise sleep until the next event
        if (trial) gui_yield_timeout(10);
        else       gui_yield();
    }
}
