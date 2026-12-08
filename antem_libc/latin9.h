// Third-Millennium Operating System - antem_libc: the internal encoding
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Inside the system every character is one byte, in Latin-9 (ISO-8859-15):
// ASCII, the accented letters of western Europe, and the euro. It is
// Latin-1 with eight changes (the euro, S and Z with caron, OE and oe, Y
// with diaeresis in place of eight rare symbols). Both fonts draw it
// (tools/font8x8.py, tools/fontprop.py). Files, the network and the robot
// speak UTF-8: these functions convert, one character at a time. Header
// only, with no library behind it, so the kernel uses it too.

#ifndef _ANTEM_LATIN9_H
#define _ANTEM_LATIN9_H

// The eight places where Latin-9 differs from Latin-1
static const unsigned short latin9_changed[8][2] = {
    { 0xA4, 0x20AC },   // euro
    { 0xA6, 0x0160 },   // S caron
    { 0xA8, 0x0161 },   // s caron
    { 0xB4, 0x017D },   // Z caron
    { 0xB8, 0x017E },   // z caron
    { 0xBC, 0x0152 },   // OE
    { 0xBD, 0x0153 },   // oe
    { 0xBE, 0x0178 },   // Y diaeresis
};

// A Latin-9 byte as a Unicode code point
static inline unsigned int latin9_to_unicode(unsigned char c) {
    for (int i = 0; i < 8; i++) if (latin9_changed[i][0] == c) return latin9_changed[i][1];
    return c;
}

// A Unicode code point as a Latin-9 byte. What Latin-9 lacks becomes the
// nearest character (typographic quotes and dashes, the symbols Latin-9
// dropped) or "?"; 0 for what is better left out (emoji).
static inline unsigned char latin9_from_unicode(unsigned int cp) {
    if (cp < 0x80) return (unsigned char)cp;
    for (int i = 0; i < 8; i++) {
        if (latin9_changed[i][1] == cp) return (unsigned char)latin9_changed[i][0];
        if (latin9_changed[i][0] == cp) {        // a Latin-1 symbol whose place was taken
            switch (cp) {
                case 0xB4: return '\'';          // acute accent
                case 0xA8: return '"';           // diaeresis
                case 0xB8: return ',';           // cedilla
                case 0xA6: return '|';           // broken bar
                default:   return '?';           // currency sign, fractions
            }
        }
    }
    if (cp == 0xA0) return ' ';                  // no-break space
    if (cp <= 0xFF) return (unsigned char)cp;
    switch (cp) {
        case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
        case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
        case 0x2013: case 0x2014: case 0x2212:              return '-';
        case 0x2022:                                        return 0xB7;   // bullet: middle dot
        case 0x2026:                                        return '.';
        case 0x2009: case 0x202F:                           return ' ';
    }
    if (cp >= 0x10000) return 0;
    return '?';
}

// A Latin-9 byte in UTF-8: writes 1 to 3 bytes into out, returns how many
static inline int latin9_to_utf8(unsigned char c, char* out) {
    unsigned int cp = latin9_to_unicode(c);
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

#endif
