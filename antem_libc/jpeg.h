// Third-Millennium Operating System - antem_libc: JPEG images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Baseline JPEG (jpeg.c). Apps use image.h, which reads every format;
// these are for image.c, and for tests.

#ifndef _ANTEM_JPEG_H
#define _ANTEM_JPEG_H

// Whether data is a JPEG with a frame: its size; *progressive 1 for a
// progressive file (which jpeg_decode refuses). 1 if the size is known.
int jpeg_info(const unsigned char* data, unsigned int n, int* w, int* h, int* progressive);

// Decodes the picture at 1/scale of its size (scale 1, 2, 4 or 8):
// a buffer from malloc of *ow x *oh pixels, 0xFFRRGGBB, or 0 if the file
// is not a baseline JPEG this decoder knows (or is broken).
unsigned int* jpeg_decode(const unsigned char* data, unsigned int n, int scale, int* ow, int* oh);

#endif
