// Third-Millennium Operating System - keyboard layouts
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The keyboard sends scan codes (set 1): which key, not which character.
// The character depends on the layout printed on the keys. The kernel
// translates here, once for every program: each key event carries both
// the scan code (for keys like the arrows, or Ctrl+F12) and the character
// (Latin-9, the system's encoding; 0 for keys that write nothing).
//
// Each layout has four tables, one per level: the key alone, with Shift,
// with AltGr (the right Alt) and with Shift+AltGr. Caps Lock turns letters
// into capitals (accented ones too), as on every system. The layout in use
// is chosen in Settings and kept in the computer's configuration file
// ("keyboard = it"). To add one: four tables and a line in layouts[].

#include "keymap.h"

typedef struct {
    const char* code;            // "us", "it": what the configuration file says
    const char* name;            // what Settings shows
    unsigned char level[4][128]; // plain, Shift, AltGr, Shift+AltGr
} layout_t;

// Positions shared by every layout: Esc, Backspace, Tab, Enter, space and
// the keypad's operators
#define COMMON \
    [0x01] = 27, [0x0E] = '\b', [0x0F] = '\t', [0x1C] = '\n', [0x39] = ' ', \
    [0x37] = '*', [0x4A] = '-', [0x4E] = '+'

static const layout_t layouts[] = {
    { "us", "English (US)", {
        {   COMMON,
            [0x29] = '`', [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
            [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0', [0x0C] = '-',
            [0x0D] = '=',
            [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't', [0x15] = 'y',
            [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
            [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g', [0x23] = 'h',
            [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x2B] = '\\',
            [0x56] = '\\',
            [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b', [0x31] = 'n',
            [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/' },
        {   COMMON,
            [0x29] = '~', [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
            [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')', [0x0C] = '_',
            [0x0D] = '+',
            [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T', [0x15] = 'Y',
            [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P', [0x1A] = '{', [0x1B] = '}',
            [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G', [0x23] = 'H',
            [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = ':', [0x28] = '"', [0x2B] = '|',
            [0x56] = '|',
            [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B', [0x31] = 'N',
            [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?' },
        { COMMON },
        { COMMON },
    } },
    { "it", "Italian", {
        {   COMMON,
            [0x29] = '\\', [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
            [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0', [0x0C] = '\'',
            [0x0D] = 0xEC,                                                   // i grave
            [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't', [0x15] = 'y',
            [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p', [0x1A] = 0xE8, [0x1B] = '+',
            [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g', [0x23] = 'h',
            [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = 0xF2, [0x28] = 0xE0, [0x2B] = 0xF9,
            [0x56] = '<',
            [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b', [0x31] = 'n',
            [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '-' },
        {   COMMON,
            [0x29] = '|', [0x02] = '!', [0x03] = '"', [0x04] = 0xA3, [0x05] = '$', [0x06] = '%',
            [0x07] = '&', [0x08] = '/', [0x09] = '(', [0x0A] = ')', [0x0B] = '=', [0x0C] = '?',
            [0x0D] = '^',
            [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T', [0x15] = 'Y',
            [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P', [0x1A] = 0xE9, [0x1B] = '*',
            [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G', [0x23] = 'H',
            [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = 0xE7, [0x28] = 0xB0, [0x2B] = 0xA7,
            [0x56] = '>',
            [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B', [0x31] = 'N',
            [0x32] = 'M', [0x33] = ';', [0x34] = ':', [0x35] = '_' },
        {   COMMON,                                                     // AltGr
            [0x12] = 0xA4, [0x06] = 0xA4,                               // euro (AltGr+E, AltGr+5)
            [0x1A] = '[', [0x1B] = ']', [0x27] = '@', [0x28] = '#', [0x0C] = '`', [0x0D] = '~' },
        {   COMMON,                                                     // Shift+AltGr
            [0x1A] = '{', [0x1B] = '}' },
    } },
};
#define LAYOUTS ((int)(sizeof(layouts) / sizeof(layouts[0])))

static int current = 0;                  // English (US) until the configuration says otherwise
static int shift_l, shift_r, altgr, caps, extended;

int keymap_count(void) { return LAYOUTS; }
const char* keymap_code(int i) { return (i >= 0 && i < LAYOUTS) ? layouts[i].code : ""; }
const char* keymap_name(int i) { return (i >= 0 && i < LAYOUTS) ? layouts[i].name : ""; }
int keymap_current(void) { return current; }

int keymap_set(const char* code) {
    for (int i = 0; i < LAYOUTS; i++) {
        const char* a = layouts[i].code;
        int k = 0;
        while (a[k] && a[k] == code[k]) k++;
        if (!a[k] && !code[k]) { current = i; return i; }
    }
    return -1;
}

const unsigned char* keymap_table(int i, int level) {
    if (i < 0 || i >= LAYOUTS || level < 0 || level > 3) return 0;
    return layouts[i].level[level];
}

// Caps Lock: the capital of a Latin-9 letter (0 if it has none)
static unsigned char capital(unsigned char c) {
    if (c >= 'a' && c <= 'z') return (unsigned char)(c - 32);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return (unsigned char)(c - 32);
    if (c == 0xA8) return 0xA6;           // s caron
    if (c == 0xB8) return 0xB4;           // z caron
    if (c == 0xBD) return 0xBC;           // oe
    if (c == 0xFF) return 0xBE;           // y diaeresis
    return 0;
}

// One byte from the keyboard: the character it writes, 0 for none. Keeps
// track of Shift, AltGr and Caps Lock. Called for every byte, in order.
unsigned char keymap_translate(unsigned char sc) {
    if (sc == 0xE0) { extended = 1; return 0; }
    int ext = extended;
    extended = 0;
    int up = sc & 0x80;
    unsigned char key = sc & 0x7F;
    if (key == 0x2A && !ext) { shift_l = !up; return 0; }
    if (key == 0x36 && !ext) { shift_r = !up; return 0; }
    if (key == 0x38 && ext)  { altgr = !up; return 0; }      // the right Alt
    if (up) return 0;
    if (key == 0x3A && !ext) { caps = !caps; return 0; }
    if (ext) return (key == 0x1C) ? '\n' : (key == 0x35 ? '/' : 0);   // keypad Enter and /
    int shift = shift_l || shift_r;
    const layout_t* l = &layouts[current];
    unsigned char c = l->level[(altgr ? 2 : 0) + (shift ? 1 : 0)][key];
    if (!c && altgr) c = 0;               // AltGr with nothing on it: nothing
    if (caps && !altgr) {
        // Caps Lock: letters change case (Shift with Caps Lock: small again)
        unsigned char plain = l->level[0][key], cap = capital(plain);
        if (cap) c = shift ? plain : cap;
    }
    return c;
}
