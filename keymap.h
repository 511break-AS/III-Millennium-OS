// Third-Millennium Operating System - keyboard layouts (keymap.c)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)

#ifndef KEYMAP_H
#define KEYMAP_H

unsigned char keymap_translate(unsigned char scancode);   // the character, 0 for none
int keymap_count(void);
const char* keymap_code(int i);          // "us", "it"
const char* keymap_name(int i);          // "English (US)", "Italian"
int keymap_current(void);
int keymap_set(const char* code);        // the layout's number, -1 if unknown
const unsigned char* keymap_table(int i, int level);   // 128 characters; level 0-3

#endif
