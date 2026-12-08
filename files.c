// Third-Millennium Operating System - Files, the file manager
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin, -DGFX_BACKBUFFER_PTR -I.: it
// draws with gfx.c), installed as /system/sys_apps/files.edxi; the Main
// menu's "File Manager" starts it. Its icons are in
// /system/icons/apps/files (made by tools/files_icons.py).
//
// The window: a toolbar (Back, Up and the folder's path), the places on the
// left (a list), the folder's contents as a grid of icons with their names,
// a status line at the bottom. The grid is the app's own drawing: a pixel
// buffer the size of the grid, drawn with gfx.c (backbuffer pointed at it
// for a moment, as Settings draws the keyboard) and shown with gui_image.
// It is drawn again only when something in it changes (`dirty`).
//
// The mouse: a click selects (Ctrl adds or removes one, Shift a range), a
// drag on the empty space draws a band that selects what it touches, a
// double click opens. Opening: a folder is entered; pictures (.jpg .svg
// .bmp) go to images, text files to note, programs (.edxi) are started
// (those for the terminal inside a terminal). The keys (gui_key_pressed):
// arrows, Home, End, Page Up/Down move, Enter opens, Backspace goes up,
// Delete deletes, F2 renames, F5 reads the folder again, Ctrl+A C X V.
//
// The operations: New Folder, Rename, Delete (asks first: there is no
// trash), Cut, Copy and Paste of files and whole folders. Renaming and
// moving (Cut, Paste) rename in ext2 (06-12-2026): nothing is copied.
// Symbolic links are copied and deleted as links, never followed; they
// show the icon of what they point at with a glass badge at its bottom
// right (link.svg), a broken one a plain document's.

#include "gfx.h"
#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "antem_libc/unistd.h"
#include "antem_libc/fcntl.h"
#include "antem_libc/image.h"
#include "antem_libc/latin9.h"

int main_win = 0;

#define MARGIN    8
#define TOOL_H    40              // the toolbar
#define SIDE_W    150             // the places
#define STATUS_H  26              // the status line
#define CELL_W    100             // one icon with its name
#define CELL_H    86
#define ICON      48
#define SB_W      20              // the scrollbar, as the library's lists
#define PAD       10              // inside the grid, around the cells
#define DOUBLE_TICKS 45           // a double click: two presses within this

#define MAX_ITEMS 512
#define NAME_MAX  64
#define PATH_MAX  256

// ============================================================================
// PATHS
// ============================================================================

// dir + "/" + name into out
static void join(char* out, const char* dir, const char* name) {
    int k = 0;
    for (int i = 0; dir[i] && k < PATH_MAX - 1; i++) out[k++] = dir[i];
    if (k > 0 && out[k - 1] != '/' && k < PATH_MAX - 1) out[k++] = '/';
    for (int i = 0; name[i] && k < PATH_MAX - 1; i++) out[k++] = name[i];
    out[k] = '\0';
}

// The folder above (the path changes in place); "/" stays "/"
static void parent(char* p) {
    int k = strlen(p);
    while (k > 1 && p[k - 1] == '/') k--;
    while (k > 1 && p[k - 1] != '/') k--;
    if (k > 1) k--;
    p[k] = '\0';
    if (!p[0]) { p[0] = '/'; p[1] = '\0'; }
}

static const char* base_name(const char* p) {
    const char* b = strrchr(p, '/');
    return b ? b + 1 : p;
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

// Does the name end with this extension (".jpg"), any case?
static int has_ext(const char* name, const char* ext) {
    int n = strlen(name), e = strlen(ext);
    if (n <= e) return 0;
    for (int i = 0; i < e; i++) if (lower(name[n - e + i]) != ext[i]) return 0;
    return 1;
}

static int name_cmp(const char* a, const char* b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return (unsigned char)lower(*a) - (unsigned char)lower(*b);
}

// A name from the disk (UTF-8) in the system's letters (Latin-9), to draw
static void to_latin9(char* out, int max, const char* s) {
    int k = 0;
    const unsigned char* u = (const unsigned char*)s;
    while (*u && k < max - 1) {
        uint32_t cp = *u++;
        if (cp >= 0xC0) {
            int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
            cp &= 0x3F >> more;
            while (more-- && (*u & 0xC0) == 0x80) cp = (cp << 6) | (*u++ & 0x3F);
        }
        char c = cp < 128 ? (char)cp : latin9_from_unicode(cp);
        if (c) out[k++] = c;
    }
    out[k] = '\0';
}

// ============================================================================
// THE FOLDER
// ============================================================================

enum { K_FOLDER, K_DOC, K_TEXT, K_PICTURE, K_PROGRAM };

typedef struct {
    char name[NAME_MAX];
    char shown[NAME_MAX];        // the name as drawn, shortened with "..." if needed
    int kind;
    uint32_t size;
    int sel;
    int link;                    // a symbolic link: drawn with its target's icon and the badge
    char target[NAME_MAX];       // the name whose icon it shows (the target's, for a link)
} item_t;

static char cwd[PATH_MAX] = "/";
static item_t items[MAX_ITEMS];
static int n_items = 0;
static int anchor = -1;          // where a Shift range starts, and the arrows
static int scroll_y = 0;         // the grid's scroll, in pixels
static int dirty = 1;            // the grid must be drawn again

static int kind_of(const char* name, int dir) {
    if (dir) return K_FOLDER;
    if (has_ext(name, ".jpg") || has_ext(name, ".jpeg") || has_ext(name, ".svg") || has_ext(name, ".bmp"))
        return K_PICTURE;
    if (has_ext(name, ".edxi") || has_ext(name, ".drv")) return K_PROGRAM;
    if (has_ext(name, ".txt") || has_ext(name, ".conf") || has_ext(name, ".json") || has_ext(name, ".md") ||
        has_ext(name, ".c") || has_ext(name, ".h") || has_ext(name, ".sh") || has_ext(name, ".cfg") ||
        !strchr(name, '.'))
        return K_TEXT;
    return K_DOC;
}

static int item_before(const item_t* a, const item_t* b) {
    if ((a->kind == K_FOLDER) != (b->kind == K_FOLDER)) return a->kind == K_FOLDER;
    return name_cmp(a->name, b->name) < 0;
}

// Reads the folder: folders first, then files, each in alphabetical order.
// The names in keep (if any) come back selected.
static void read_folder(void) {
    static char names[MAX_ITEMS][NAME_MAX];
    int n = list_dir(cwd, &names[0][0], NAME_MAX, MAX_ITEMS);
    if (n < 0) n = 0;
    n_items = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(names[i], ".") || !strcmp(names[i], "..") || !strcmp(names[i], "lost+found")) continue;
        item_t* it = &items[n_items];
        char p[PATH_MAX];
        join(p, cwd, names[i]);
        int t = 0; uint32_t sz = 0;
        strncpy(it->name, names[i], NAME_MAX - 1);
        it->name[NAME_MAX - 1] = '\0';
        strcpy(it->target, it->name);
        // A symbolic link looks like what it points at (file_stat follows
        // it), named as its target for the kind and a program's icon
        it->link = (file_lstat(p, &t, 0) == 0 && t == 2);
        int broken = 0;
        if (it->link) {
            char to[PATH_MAX];
            if (readlink(p, to, sizeof(to)) > 0) {
                const char* b = to + strlen(to);
                while (b > to && b[-1] == '/') b--;              // "dir/" is "dir"
                const char* e = b;
                while (b > to && b[-1] != '/') b--;
                int n = (int)(e - b);
                if (n > 0 && n < NAME_MAX) { memcpy(it->target, b, n); it->target[n] = '\0'; }
            }
        }
        if (file_stat(p, &t, &sz) != 0) { t = 0; broken = it->link; }
        it->kind = broken ? K_DOC : kind_of(it->target, t == 1);
        it->size = sz;
        it->sel = 0;
        it->shown[0] = '\0';
        // insertion sort, as it comes
        int j = n_items;
        item_t tmp = *it;
        while (j > 0 && item_before(&tmp, &items[j - 1])) { items[j] = items[j - 1]; j--; }
        items[j] = tmp;
        n_items++;
    }
    dirty = 1;
}

static int find_item(const char* name) {
    for (int i = 0; i < n_items; i++) if (!strcmp(items[i].name, name)) return i;
    return -1;
}

static int count_selected(void) {
    int k = 0;
    for (int i = 0; i < n_items; i++) k += items[i].sel;
    return k;
}

static void select_none(void) { for (int i = 0; i < n_items; i++) items[i].sel = 0; dirty = 1; }

static void select_only(int i) {
    select_none();
    if (i >= 0 && i < n_items) { items[i].sel = 1; anchor = i; }
}

// History, for Back
#define HISTORY 16
static char history[HISTORY][PATH_MAX];
static int n_history = 0;

static void go_to(const char* path, int remember) {
    int t = 0;
    if (file_stat(path, &t, 0) != 0 || t != 1) {
        gui_message("Files", "This folder cannot be opened.");
        return;
    }
    if (remember && strcmp(path, cwd)) {
        if (n_history == HISTORY) {
            for (int i = 1; i < HISTORY; i++) strcpy(history[i - 1], history[i]);
            n_history--;
        }
        strcpy(history[n_history++], cwd);
    }
    char from[PATH_MAX];
    strcpy(from, cwd);
    strncpy(cwd, path, PATH_MAX - 1);
    cwd[PATH_MAX - 1] = '\0';
    read_folder();
    scroll_y = 0;
    anchor = -1;
    // Going up, the folder we came from stays selected
    int len = strlen(cwd);
    if (!strncmp(from, cwd, len) && (from[len] == '/' || cwd[len - 1] == '/')) {
        const char* rest = from + len + (from[len] == '/');
        char first[NAME_MAX];
        int k = 0;
        while (rest[k] && rest[k] != '/' && k < NAME_MAX - 1) { first[k] = rest[k]; k++; }
        first[k] = '\0';
        if (k) select_only(find_item(first));
    }
}

static void cmd_back(void) {
    if (n_history > 0) { n_history--; go_to(history[n_history], 0); }
}

static void cmd_up(void) {
    if (!strcmp(cwd, "/")) return;
    char p[PATH_MAX];
    strcpy(p, cwd);
    parent(p);
    go_to(p, 1);
}

// ============================================================================
// OPENING
// ============================================================================

static void open_item(int i) {
    if (i < 0 || i >= n_items) return;
    char p[PATH_MAX], cmd[PATH_MAX + 32];
    join(p, cwd, items[i].name);
    switch (items[i].kind) {
    case K_FOLDER:
        go_to(p, 1);
        return;
    case K_PICTURE:
        strcpy(cmd, "images \""); strcat(cmd, p); strcat(cmd, "\"");
        launch_app_args("/apps/images.edxi", cmd);
        return;
    case K_TEXT:
        strcpy(cmd, "note \""); strcat(cmd, p); strcat(cmd, "\"");
        launch_app_args("/apps/note.edxi", cmd);
        return;
    case K_PROGRAM: {
        if (has_ext(items[i].name, ".drv")) { gui_message("Files", "A driver is started by the system, not opened."); return; }
        // Byte 4 of the header: 1 for an app with a window, 0 for one that
        // lives in a terminal
        unsigned char hd[16];
        uint32_t size = 0;
        if (load_file_part(p, hd, 0, 16, &size) < 16 || hd[0] != 'E' || hd[1] != 'D' || hd[2] != 'X' || hd[3] != 'I') {
            gui_message("Files", "This is not a program the system can start.");
            return;
        }
        if (hd[4]) { launch_app(p); return; }
        strcpy(cmd, "terminal \""); strcat(cmd, p); strcat(cmd, "\"");
        launch_app_args("/system/sys_apps/terminal.edxi", cmd);
        return;
    }
    default:
        gui_message("Files", "No app on this system opens this kind of file.");
    }
}

static void cmd_open(void) {
    for (int i = 0; i < n_items; i++) if (items[i].sel) { open_item(i); return; }
}

// ============================================================================
// COPYING AND DELETING
// ============================================================================

static char copy_buf[8192];

// One file; 1 if it all went well
static int copy_file(const char* src, const char* dst) {
    int in = open(src, O_RDONLY);
    if (in < 0) return 0;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) { close(in); return 0; }
    int n, ok = 1;
    while ((n = read(in, copy_buf, sizeof(copy_buf))) > 0)
        if (write(out, copy_buf, n) != n) { ok = 0; break; }
    if (n < 0) ok = 0;
    close(in);
    close(out);                 // the file reaches the disk here
    return ok;
}

// A file or a whole folder; 1 if it all went well. A symbolic link is
// copied as a link (the same target text), never followed.
static int copy_tree(const char* src, const char* dst) {
    int t = 0;
    if (file_lstat(src, &t, 0) != 0) return 0;
    if (t == 2) {
        static char to[256];
        return readlink(src, to, sizeof(to)) >= 0 && symlink(to, dst) == 0;
    }
    if (t != 1) return copy_file(src, dst);
    if (mkdir(dst) != 0) return 0;
    char (*names)[NAME_MAX] = malloc(MAX_ITEMS * NAME_MAX);
    if (!names) return 0;
    int n = list_dir(src, &names[0][0], NAME_MAX, MAX_ITEMS), ok = n >= 0;
    for (int i = 0; i < n && ok; i++) {
        if (!strcmp(names[i], ".") || !strcmp(names[i], "..")) continue;
        char s[PATH_MAX], d[PATH_MAX];
        join(s, src, names[i]);
        join(d, dst, names[i]);
        ok = copy_tree(s, d);
    }
    free(names);
    return ok;
}

// A link goes itself, never what it names
static int remove_path(const char* p) {
    int t = 0;
    if (file_lstat(p, &t, 0) != 0) return 0;
    return (t == 1 ? rmdir_all(p) : unlink(p)) == 0;
}

static int exists(const char* p) { int t; return file_lstat(p, &t, 0) == 0; }   // a broken link too

// Is p inside folder (or folder itself)?
static int inside(const char* p, const char* folder) {
    int n = strlen(folder);
    return !strncmp(p, folder, n) && (p[n] == '\0' || p[n] == '/');
}

// A free name in cwd for a copy of name: "name copy", "name copy 2"...,
// before the extension of a file
static void copy_name(char* out, const char* name, int folder) {
    char stem[NAME_MAX], ext[NAME_MAX] = "";
    strcpy(stem, name);
    char* dot = folder ? 0 : strrchr(stem, '.');
    if (dot && dot != stem) { strcpy(ext, dot); *dot = '\0'; }
    for (int k = 1; k < 100; k++) {
        char p[PATH_MAX];
        strcpy(out, stem);
        strcat(out, " copy");
        if (k > 1) { char num[8]; int v = k, j = 0; char r[8]; while (v) { r[j++] = '0' + v % 10; v /= 10; }
                     num[0] = ' '; for (int q = 0; q < j; q++) num[q + 1] = r[j - 1 - q]; num[j + 1] = '\0'; strcat(out, num); }
        strcat(out, ext);
        join(p, cwd, out);
        if (!exists(p)) return;
    }
}

// The clipboard: whole paths, and whether they were cut
#define CLIP_MAX 128
static char clip[CLIP_MAX][PATH_MAX];
static int n_clip = 0, clip_cut = 0;

static void clip_take(int cut) {
    n_clip = 0;
    for (int i = 0; i < n_items && n_clip < CLIP_MAX; i++)
        if (items[i].sel) join(clip[n_clip++], cwd, items[i].name);
    clip_cut = cut;
    dirty = 1;                  // cut items are drawn paler
}

static void cmd_copy(void) { clip_take(0); }
static void cmd_cut(void)  { clip_take(1); }

static void cmd_paste(void) {
    if (!n_clip) return;
    static char done[CLIP_MAX][NAME_MAX];
    int n_done = 0, failed = 0;
    for (int i = 0; i < n_clip; i++) {
        const char* src = clip[i];
        if (!exists(src)) continue;
        int t = 0;
        file_stat(src, &t, 0);
        char name[NAME_MAX], dst[PATH_MAX], from_dir[PATH_MAX];
        strncpy(name, base_name(src), NAME_MAX - 1);
        name[NAME_MAX - 1] = '\0';
        strcpy(from_dir, src);
        parent(from_dir);
        if (t == 1 && inside(cwd, src)) {
            gui_message("Files", "A folder cannot be put inside itself.");
            continue;
        }
        if (!strcmp(from_dir, cwd)) {
            if (clip_cut) continue;                 // moved to where it is
            copy_name(name, base_name(src), t == 1);
        } else {
            join(dst, cwd, name);
            if (exists(dst)) {
                static char q[NAME_MAX + 80];
                strcpy(q, "An item named \""); strcat(q, name); strcat(q, "\" is already here. Replace it?");
                if (!gui_ask("Files", q)) continue;
                if (!remove_path(dst)) { failed++; continue; }
            }
        }
        join(dst, cwd, name);
        if (clip_cut) {
            // Moving renames (06-12-2026): nothing is copied
            if (rename(src, dst) != 0) { failed++; continue; }
        } else if (!copy_tree(src, dst)) { failed++; remove_path(dst); continue; }
        strcpy(done[n_done++], name);
    }
    if (clip_cut) n_clip = 0;                       // what was cut is now here
    read_folder();
    for (int i = 0; i < n_done; i++) { int k = find_item(done[i]); if (k >= 0) items[k].sel = 1; }
    if (failed) gui_message("Files", clip_cut ? "Some items could not be moved." : "Some items could not be copied: is the disk full, or read-only?");
}

static void cmd_select_all(void) { for (int i = 0; i < n_items; i++) items[i].sel = 1; dirty = 1; }

static void cmd_delete(void) {
    int k = count_selected();
    if (!k) return;
    static char q[NAME_MAX + 96];
    if (k == 1) {
        for (int i = 0; i < n_items; i++) if (items[i].sel) {
            strcpy(q, "Delete \""); strcat(q, items[i].name);
            strcat(q, items[i].kind == K_FOLDER ? "\" and everything in it?" : "\"?");
        }
    } else {
        char num[12]; itoa(k, num, 10);
        strcpy(q, "Delete these "); strcat(q, num); strcat(q, " items?");
    }
    strcat(q, " They cannot be brought back.");
    if (!gui_ask("Delete", q)) return;
    int failed = 0;
    for (int i = 0; i < n_items; i++) if (items[i].sel) {
        char p[PATH_MAX];
        join(p, cwd, items[i].name);
        if (!remove_path(p)) failed++;
    }
    read_folder();
    if (failed) gui_message("Files", "Some items could not be deleted.");
}

// A name the system can keep: not empty, no '/', not "." or ".."
static int good_name(const char* s) {
    if (!s[0] || strchr(s, '/') || !strcmp(s, ".") || !strcmp(s, "..")) {
        gui_message("Files", "A name cannot be empty, \".\", \"..\" or have a \"/\" in it.");
        return 0;
    }
    if ((int)strlen(s) >= NAME_MAX) { gui_message("Files", "The name is too long."); return 0; }
    return 1;
}

static void cmd_new_folder(void) {
    char name[NAME_MAX] = "untitled folder";
    if (!gui_input("New Folder", "Name of the new folder:", name, sizeof(name))) return;
    if (!good_name(name)) return;
    char p[PATH_MAX];
    join(p, cwd, name);
    if (exists(p)) { gui_message("Files", "There is already an item with this name here."); return; }
    if (mkdir(p) != 0) { gui_message("Files", "The folder could not be made."); return; }
    read_folder();
    select_only(find_item(name));
}

static void cmd_rename(void) {
    int i = -1;
    for (int k = 0; k < n_items; k++) if (items[k].sel) { i = k; break; }
    if (i < 0) return;
    char name[NAME_MAX];
    strcpy(name, items[i].name);
    if (!gui_input("Rename", "New name:", name, sizeof(name))) return;
    if (!strcmp(name, items[i].name) || !good_name(name)) return;
    char src[PATH_MAX], dst[PATH_MAX];
    join(src, cwd, items[i].name);
    join(dst, cwd, name);
    if (exists(dst)) { gui_message("Files", "There is already an item with this name here."); return; }
    if (rename(src, dst) != 0) {
        gui_message("Files", "The item could not be renamed.");
        return;
    }
    read_folder();
    select_only(find_item(name));
}

static void cmd_refresh(void) {
    static char keep[MAX_ITEMS][NAME_MAX];
    int n = 0;
    for (int i = 0; i < n_items; i++) if (items[i].sel) strcpy(keep[n++], items[i].name);
    read_folder();
    for (int i = 0; i < n; i++) { int k = find_item(keep[i]); if (k >= 0) items[k].sel = 1; }
}

static void cmd_quit(void) { exit(0); }

// ============================================================================
// THE ICONS
// ============================================================================

typedef struct { char key[NAME_MAX]; uint32_t px[ICON * ICON]; int ok; } icon_t;
static icon_t kind_icons[5];
#define APP_ICONS 24
static icon_t app_icons[APP_ICONS];
static int n_app_icons = 0;

// The badge on a symbolic link's icon (link.svg, a clear glass with an
// arrow going out), BADGE pixels at the icon's bottom right
#define BADGE 22
static uint32_t badge_px[BADGE * BADGE];
static int badge_ok = 0;

static void icon_load(icon_t* ic, const char* path) {
    memset(ic->px, 0, sizeof(ic->px));
    ic->ok = image_render_file(path, (unsigned int*)ic->px, ICON, ICON);
}

static void icons_init(void) {
    static const char* files[5] = { "folder", "document", "text", "picture", 0 };
    for (int k = 0; k < 4; k++) {
        char p[PATH_MAX];
        strcpy(p, "/system/icons/apps/files/");
        strcat(p, files[k]);
        strcat(p, ".svg");
        icon_load(&kind_icons[k], p);
    }
    icon_load(&kind_icons[K_PROGRAM], "/system/icons/app.svg");
    badge_ok = image_render_file("/system/icons/apps/files/link.svg", (unsigned int*)badge_px, BADGE, BADGE);
}

// A program's icon: its own (/system/icons/apps/NAME/default.svg) if it
// has one, otherwise the generic one. Kept once made.
static icon_t* program_icon(const char* file) {
    char name[NAME_MAX];
    strcpy(name, file);
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    for (int i = 0; i < n_app_icons; i++)
        if (!strcmp(app_icons[i].key, name)) return app_icons[i].ok ? &app_icons[i] : &kind_icons[K_PROGRAM];
    icon_t* ic = &app_icons[n_app_icons < APP_ICONS ? n_app_icons++ : APP_ICONS - 1];
    strcpy(ic->key, name);
    char p[PATH_MAX];
    strcpy(p, "/system/icons/apps/");
    strcat(p, name);
    strcat(p, "/default.svg");
    int t;
    if (file_stat(p, &t, 0) == 0) icon_load(ic, p);
    else ic->ok = 0;
    return ic->ok ? ic : &kind_icons[K_PROGRAM];
}

// ============================================================================
// THE GRID
// ============================================================================

static uint32_t* grid = 0;       // the pixels, gw x gh
static int gw = 0, gh = 0;       // the grid's size (its frame included)
static int hover = -1;           // the item under the mouse
static int band_on = 0, band_x0, band_y0, band_x1, band_y1;   // the selection band (content coordinates)
static int thumb_drag = 0, thumb_grab = 0;

static int columns(void) {
    int c = (gw - 4 - SB_W - 2 * PAD) / CELL_W;
    return c < 1 ? 1 : c;
}
static int rows(void) { int c = columns(); return (n_items + c - 1) / c; }
static int content_h(void) { return rows() * CELL_H + 2 * PAD; }
static int view_h(void) { return gh - 4; }
static int max_scroll(void) { int m = content_h() - view_h(); return m < 0 ? 0 : m; }

// The cell's place in content coordinates (from the grid's inside, unscrolled)
static int cell_x(int i) {
    int c = columns();
    int spare = (gw - 4 - SB_W - 2 * PAD) - c * CELL_W;      // the room left over, shared
    return PAD + (i % c) * CELL_W + spare / 2;
}
static int cell_y(int i) { return PAD + (i / columns()) * CELL_H; }

// The item at a point of the grid's inside (view coordinates), -1 none:
// only the icon and the name count, not the empty corners of the cell
static int item_at(int x, int y) {
    y += scroll_y;
    for (int i = 0; i < n_items; i++) {
        int cx = cell_x(i), cy = cell_y(i);
        if (x < cx || x >= cx + CELL_W || y < cy || y >= cy + CELL_H) continue;
        int ix = cx + (CELL_W - ICON) / 2 - 6;
        if (x >= ix && x < ix + ICON + 12 && y >= cy + 4 && y < cy + ICON + 12) return i;
        if (y >= cy + ICON + 12 && y < cy + ICON + 34) return i;
        return -1;
    }
    return -1;
}

static void keep_visible(int i) {
    if (i < 0 || i >= n_items) return;
    int y = cell_y(i);
    if (y - PAD < scroll_y) scroll_y = y - PAD;
    if (y + CELL_H + PAD > scroll_y + view_h()) scroll_y = y + CELL_H + PAD - view_h();
    if (scroll_y > max_scroll()) scroll_y = max_scroll();
    if (scroll_y < 0) scroll_y = 0;
    dirty = 1;
}

// A rounded rectangle, blended (alpha 0-255), only inside the clip
static void fill_round(int x, int y, int w, int h, int r, uint32_t c, int alpha) {
    for (int py = y; py < y + h; py++)
        for (int px = x; px < x + w; px++) {
            int cov = rrect_coverage(px, py, x, y, w, h, r);
            if (cov > 0) blend_pixel(px, py, c, cov * alpha / 255);
        }
}

// The thumb of the scrollbar: its place and length on the track
static void thumb_place(int* ty, int* th) {
    int track = gh - 4, ch = content_h();
    int len = ch > 0 ? track * view_h() / ch : track;
    if (len < 30) len = 30;
    if (len > track) len = track;
    int ms = max_scroll();
    *th = len;
    *ty = 2 + (ms ? (track - len) * scroll_y / ms : 0);
}

static int is_cut(int i) {
    if (!clip_cut || !n_clip) return 0;
    char p[PATH_MAX];
    join(p, cwd, items[i].name);
    for (int k = 0; k < n_clip; k++) if (!strcmp(clip[k], p)) return 1;
    return 0;
}

static void draw_icon(const icon_t* ic, int x, int y, int faded) {
    if (!ic || !ic->ok) return;
    for (int py = 0; py < ICON; py++)
        for (int px = 0; px < ICON; px++) {
            uint32_t c = ic->px[py * ICON + px];
            int a = c >> 24;
            if (faded) a /= 2;
            if (a == 255) draw_pixel(x + px, y + py, c);
            else if (a) blend_pixel(x + px, y + py, c | 0xFF000000u, a);
        }
}

static void draw_badge(int x, int y, int faded) {
    if (!badge_ok) return;
    for (int py = 0; py < BADGE; py++)
        for (int px = 0; px < BADGE; px++) {
            uint32_t c = badge_px[py * BADGE + px];
            int a = c >> 24;
            if (faded) a /= 2;
            if (a == 255) draw_pixel(x + px, y + py, c);
            else if (a) blend_pixel(x + px, y + py, c | 0xFF000000u, a);
        }
}

// The name as drawn: shortened with "..." to fit the cell
static void make_shown(item_t* it) {
    char l9[NAME_MAX];
    to_latin9(l9, NAME_MAX, it->name);
    int max = CELL_W - 8;
    if (get_prop_string_width(l9) <= max) { strcpy(it->shown, l9); return; }
    int n = strlen(l9);
    while (n > 1) {
        n--;
        char t[NAME_MAX];
        memcpy(t, l9, n);
        strcpy(t + n, "...");
        if (get_prop_string_width(t) <= max) { strcpy(it->shown, t); return; }
    }
    strcpy(it->shown, "...");
}

static void draw_grid(void) {
    uint32_t* save_bb = backbuffer;
    int save_w = fb_width, save_h = fb_height;
    backbuffer = grid; fb_width = gw; fb_height = gh;
    gfx_clip_reset();

    draw_rect(0, 0, gw, gh, 0xFFFFFFFF);
    draw_textfield(0, 0, gw, gh, 0xFFFFFFFF);
    int vw = gw - 4 - SB_W;
    gfx_clip_set(2, 2, vw, gh - 4);
    for (int i = 0; i < n_items; i++) {
        int x = 2 + cell_x(i), y = 2 + cell_y(i) - scroll_y;
        if (y + CELL_H < 2 || y > gh) continue;
        item_t* it = &items[i];
        if (!it->shown[0]) make_shown(it);
        int ix = x + (CELL_W - ICON) / 2;
        if (it->sel) fill_round(ix - 6, y + 4, ICON + 12, ICON + 8, 7, 0xFF8C96A3, 70);
        else if (i == hover) fill_round(ix - 6, y + 4, ICON + 12, ICON + 8, 7, 0xFF8C96A3, 30);
        icon_t* ic = it->kind == K_PROGRAM && has_ext(it->target, ".edxi") ? program_icon(it->target) : &kind_icons[it->kind];
        draw_icon(ic, ix, y + 8, is_cut(i));
        if (it->link) draw_badge(ix + ICON - BADGE + 2, y + 8 + ICON - BADGE + 2, is_cut(i));
        int tw = get_prop_string_width(it->shown);
        int tx = x + (CELL_W - tw) / 2, ty = y + ICON + 16;
        if (it->sel) {
            // the name in a blue pill, as the menus' highlight
            fill_round(tx - 6, ty - 2, tw + 12, 20, 9, active_theme.menu_hover_bg, 255);
            draw_prop_string(it->shown, tx, ty, 0xFFFFFFFF);
        } else {
            draw_prop_string(it->shown, tx, ty, is_cut(i) ? 0xFF8A8F96 : 0xFF101418);
        }
    }
    if (!n_items) {
        const char* t = "This folder is empty";
        draw_prop_string(t, 2 + (vw - get_prop_string_width(t)) / 2, gh / 2 - 8, 0xFF8A8F96);
    }
    // the selection band: a light blue veil with a darker edge
    if (band_on) {
        int x0 = band_x0 < band_x1 ? band_x0 : band_x1, x1 = band_x0 < band_x1 ? band_x1 : band_x0;
        int y0 = band_y0 < band_y1 ? band_y0 : band_y1, y1 = band_y0 < band_y1 ? band_y1 : band_y0;
        y0 -= scroll_y; y1 -= scroll_y;
        for (int py = y0; py <= y1; py++)
            for (int px = x0; px <= x1; px++) {
                int edge = py == y0 || py == y1 || px == x0 || px == x1;
                blend_pixel(2 + px, 2 + py, edge ? 0xFF3A78D0 : 0xFF8DB8F0, edge ? 200 : 70);
            }
    }
    gfx_clip_reset();
    // the scrollbar, as the library's lists draw it
    int sx = gw - 2 - SB_W;
    draw_scroll_track(sx, 2, SB_W, gh - 4, max_scroll() > 0);
    if (max_scroll() > 0) {
        int ty, th;
        thumb_place(&ty, &th);
        draw_glass_scroll_thumb(sx, ty, SB_W, th, 1, thumb_drag);
    }

    backbuffer = save_bb; fb_width = save_w; fb_height = save_h;
    gfx_clip_reset();
    dirty = 0;
}

static void band_select(int add) {
    int x0 = band_x0 < band_x1 ? band_x0 : band_x1, x1 = band_x0 < band_x1 ? band_x1 : band_x0;
    int y0 = band_y0 < band_y1 ? band_y0 : band_y1, y1 = band_y0 < band_y1 ? band_y1 : band_y0;
    for (int i = 0; i < n_items; i++) {
        int cx = cell_x(i) + (CELL_W - ICON) / 2 - 6, cy = cell_y(i) + 4;
        int hit = cx <= x1 && cx + ICON + 12 >= x0 && cy <= y1 && cy + ICON + 30 >= y0;
        if (hit) items[i].sel = 1;
        else if (!add) items[i].sel = 0;
    }
}

// ============================================================================
// MOUSE AND KEYS
// ============================================================================

static int was_down = 0;
static int last_press_item = -1;
static uint32_t last_press_tick = 0;

static void grid_mouse(int gx, int gy) {
    int mx, my, down;
    get_mouse(&mx, &my, &down);
    int x = mx - gx - 2, y = my - 2 - gy - 2;          // inside the grid's frame
    int in = x >= 0 && y >= 0 && x < gw - 4 && y < gh - 4;
    int vw = gw - 4 - SB_W;
    int ctrl = gui_key_held(0x1D), shift = gui_key_held(0x2A) || gui_key_held(0x36);

    int h = (in && x < vw && !band_on) ? item_at(x, y) : -1;
    if (h != hover) { hover = h; dirty = 1; }

    if (down && !was_down && in) {                      // a press
        if (x >= vw) {
            // the scrollbar: the thumb is taken, the track moves a page
            int ty, th;
            thumb_place(&ty, &th);
            if (max_scroll() > 0) {
                if (y + 2 >= ty && y + 2 < ty + th) { thumb_drag = 1; thumb_grab = y + 2 - ty; }
                else scroll_y += (y + 2 < ty ? -1 : 1) * (view_h() - CELL_H / 2);
            }
        } else {
            int i = item_at(x, y);
            uint32_t now = get_ticks();
            if (i >= 0 && i == last_press_item && now - last_press_tick < DOUBLE_TICKS && !ctrl && !shift) {
                last_press_item = -1;
                was_down = down;
                open_item(i);
                return;
            }
            last_press_item = i;
            last_press_tick = now;
            if (i >= 0) {
                if (ctrl) { items[i].sel = !items[i].sel; anchor = i; }
                else if (shift && anchor >= 0) {
                    int a = anchor < i ? anchor : i, b = anchor < i ? i : anchor;
                    for (int k = 0; k < n_items; k++) items[k].sel = (k >= a && k <= b);
                } else if (!items[i].sel) select_only(i);
                else anchor = i;
            } else {
                if (!ctrl && !shift) select_none();
                band_on = 1;
                band_x0 = band_x1 = x;
                band_y0 = band_y1 = y + scroll_y;
            }
        }
        dirty = 1;
    } else if (down && was_down) {                     // dragging
        if (thumb_drag) {
            int track = gh - 4, ty, th;
            thumb_place(&ty, &th);
            int pos = y + 2 - thumb_grab - 2;
            int room = track - th;
            scroll_y = room > 0 ? pos * max_scroll() / room : 0;
            dirty = 1;
        } else if (band_on) {
            if (x < 0) x = 0;
            if (x > vw - 1) x = vw - 1;
            // near the edges the grid scrolls by itself
            if (y < 0) scroll_y -= 12;
            if (y > gh - 4) scroll_y += 12;
            if (y < 0) y = 0;
            if (y > gh - 5) y = gh - 5;
            band_x1 = x;
            band_y1 = y + scroll_y;
            band_select(ctrl || shift);
            dirty = 1;
        }
    } else if (!down && was_down) {                    // let go
        if (band_on || thumb_drag) dirty = 1;
        band_on = 0;
        thumb_drag = 0;
    }
    if (scroll_y > max_scroll()) scroll_y = max_scroll();
    if (scroll_y < 0) scroll_y = 0;
    was_down = down;
}

// The arrows: from the anchor (or the first item) to the next one
static void move_to(int i, int shift) {
    if (n_items == 0) return;
    if (i < 0) i = 0;
    if (i >= n_items) i = n_items - 1;
    if (shift && anchor >= 0) {
        int a = anchor < i ? anchor : i, b = anchor < i ? i : anchor;
        for (int k = 0; k < n_items; k++) items[k].sel = (k >= a && k <= b);
        keep_visible(i);
        return;
    }
    select_only(i);
    keep_visible(i);
}

static int cursor_item(void) {
    if (anchor >= 0 && anchor < n_items) return anchor;
    for (int i = 0; i < n_items; i++) if (items[i].sel) return i;
    return -1;
}

static void keys(void) {
    int sc;
    while (get_key()) ;                 // the characters: this app reads scan codes
    while ((sc = gui_key_pressed())) {
        int ctrl = sc & GUI_KEY_CTRL, shift = sc & GUI_KEY_SHIFT;
        sc &= 0xFF;
        int cur = cursor_item(), c = columns(), page = (view_h() / CELL_H) * c;
        if (page < c) page = c;
        if (ctrl) {
            if      (sc == 0x1E) cmd_select_all();    // A
            else if (sc == 0x2E) cmd_copy();          // C
            else if (sc == 0x2D) cmd_cut();           // X
            else if (sc == 0x2F) cmd_paste();         // V
            continue;
        }
        switch (sc) {
        case 0x4D: move_to(cur < 0 ? 0 : cur + 1, shift); break;     // right
        case 0x4B: move_to(cur < 0 ? 0 : cur - 1, shift); break;     // left
        case 0x50: move_to(cur < 0 ? 0 : (cur + c < n_items ? cur + c : cur), shift); break;   // down
        case 0x48: move_to(cur < 0 ? 0 : (cur - c >= 0 ? cur - c : cur), shift); break;        // up
        case 0x51: move_to(cur < 0 ? 0 : cur + page, shift); break;  // Page Down
        case 0x49: move_to(cur < 0 ? 0 : cur - page, shift); break;  // Page Up
        case 0x47: move_to(0, shift); break;                         // Home
        case 0x4F: move_to(n_items - 1, shift); break;               // End
        case 0x1C: cmd_open(); break;                                // Enter
        case 0x0E: cmd_up(); break;                                  // Backspace
        case 0x53: cmd_delete(); break;                              // Delete
        case 0x3C: cmd_rename(); break;                              // F2
        case 0x3F: cmd_refresh(); break;                             // F5
        case 0x01: select_none(); break;                             // Esc
        }
    }
}

// ============================================================================
// THE WINDOW
// ============================================================================

static menu_item_t file_menu[] = {
    { "New Folder",   cmd_new_folder },
    { "Open",         cmd_open },
    { "Rename...",    cmd_rename },
    { "Delete",       cmd_delete },
    { "Refresh",      cmd_refresh },
    { "Close",        cmd_quit },
};
static menu_item_t edit_menu[] = {
    { "Cut",          cmd_cut },
    { "Copy",         cmd_copy },
    { "Paste",        cmd_paste },
    { "Select All",   cmd_select_all },
};
static menu_item_t go_menu[] = {
    { "Back",         cmd_back },
    { "Up",           cmd_up },
};

static const char* place_names[] = { "Computer", "Apps", "Wallpapers", "Icons", "Manual", "System" };
static const char* place_paths[] = { "/", "/apps", "/system/wallpapers", "/system/icons", "/system/man", "/system" };
#define PLACES 6

static void size_text(char* out, uint32_t n) {
    char num[16];
    if (n < 1024) { itoa(n, num, 10); strcpy(out, num); strcat(out, " bytes"); return; }
    if (n < 1024 * 1024) { itoa((n + 512) / 1024, num, 10); strcpy(out, num); strcat(out, " KB"); return; }
    uint32_t tenths = (n / 1024) * 10 / 1024;
    itoa(tenths / 10, num, 10); strcpy(out, num); strcat(out, ".");
    itoa(tenths % 10, num, 10); strcat(out, num); strcat(out, " MB");
}

int main(int argc, char** argv) {
    if (gui_single_instance()) return 0;
    gui_set_window_size(720, 470);
    gui_set_window_min_size(480, 320);
    icons_init();
    go_to(argc > 1 ? argv[1] : "/", 0);

    int place = 0;
    while (1) {
        gui_poll_events();
        gui_set_context(main_win);
        gui_clear();
        gui_menu("File", file_menu, 6);
        gui_menu("Edit", edit_menu, 4);
        gui_menu("Go", go_menu, 2);

        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int cw = ww - 8, ch = wh - 34;              // the room inside the window

        // the toolbar
        gui_enabled(n_history > 0);
        gui_action_button(ANCHOR_TL, MARGIN, 8, 70, 25, 0xFFE8E8E8, 0xFF000000, "Back", cmd_back);
        gui_enabled(strcmp(cwd, "/") != 0);
        gui_action_button(ANCHOR_TL, MARGIN + 78, 8, 60, 25, 0xFFE8E8E8, 0xFF000000, "Up", cmd_up);
        gui_enabled(1);
        {
            // the path, its start cut away if it is too long
            const char* p = cwd;
            int room = cw - (MARGIN + 150) - MARGIN;
            while (get_prop_string_width_bold(p) > room && strchr(p + 1, '/')) p = strchr(p + 1, '/');
            gui_text_bold(ANCHOR_TL, MARGIN + 150, 12, p, 0xFF101418);
        }

        // the places
        place = -1;
        for (int i = 0; i < PLACES; i++) if (!strcmp(cwd, place_paths[i])) place = i;
        int was = place;
        gui_listbox(ANCHOR_FILL_V, MARGIN, TOOL_H, SIDE_W, STATUS_H, 0, place_names, PLACES, &place);
        if (place != was && place >= 0) {
            go_to(place_paths[place], 1);
            gui_unfocus();                  // the keys stay with the grid
        }

        // the grid: its size follows the window
        int gx = MARGIN + SIDE_W + MARGIN, gy = TOOL_H;
        int nw = cw - gx - MARGIN, nh = ch - gy - STATUS_H;
        if (nw < 100) nw = 100;
        if (nh < 60) nh = 60;
        if (nw != gw || nh != gh || !grid) {
            uint32_t* g = realloc(grid, nw * nh * 4);
            if (g) {
                grid = g; gw = nw; gh = nh; dirty = 1;
                for (int i = 0; i < n_items; i++) items[i].shown[0] = '\0';
            }
        }
        grid_mouse(gx, gy);
        keys();
        if (dirty) draw_grid();
        // It does not count for the window's minimum size: it follows the
        // window, which can shrink again
        gui_image_free(gx, gy, gw, gh, grid);

        // the status line
        char st[96], num[12];
        int k = count_selected();
        itoa(n_items, num, 10);
        strcpy(st, num);
        strcat(st, n_items == 1 ? " item" : " items");
        if (k == 1) {
            for (int i = 0; i < n_items; i++) if (items[i].sel) {
                strcat(st, ", \"");
                int n = strlen(st);
                for (int c = 0; items[i].name[c] && c < 40; c++) st[n++] = items[i].name[c];
                st[n] = '\0';
                strcat(st, "\" selected");
                if (items[i].link) strcat(st, ", a link");
                else if (items[i].kind != K_FOLDER) { char sz[24]; size_text(sz, items[i].size); strcat(st, ", "); strcat(st, sz); }
            }
        } else if (k > 1) {
            itoa(k, num, 10);
            strcat(st, ", "); strcat(st, num); strcat(st, " selected");
        }
        gui_text(ANCHOR_BL, gx, 6, st, 0xFF4A5566);

        gui_yield();
    }
    return 0;
}
