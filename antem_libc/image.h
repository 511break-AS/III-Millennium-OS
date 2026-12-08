// Third-Millennium Operating System - antem_libc: images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// One loader for every image format the system reads, chosen from the
// file's content: SVG (svg.c), JPEG (baseline, jpeg.c) and BMP (24 and 32
// bits, uncompressed or with bit fields). New formats (PNG...) go here, and every app and the
// image view element (gui_imageview) get them at once.

#ifndef _ANTEM_IMAGE_H
#define _ANTEM_IMAGE_H

// Draws the image in the file into pixels (w x h, 0xAARRGGBB, straight
// alpha), fitted keeping its proportions and centered; the rest becomes
// transparent. 1 on success, 0 if the file cannot be read or the format is
// unknown.
int image_render_file(const char* path, unsigned int* pixels, int w, int h);

// Draws the image so that it covers all of w x h keeping its proportions
// (what does not fit is cut, equally on both sides): wallpapers. 1 on
// success.
int image_render_cover(const char* path, unsigned int* pixels, int w, int h);

// The natural size of the image in the file: 1 if known
int image_size_file(const char* path, int* w, int* h);

#endif
