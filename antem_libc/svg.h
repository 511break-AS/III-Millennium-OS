// Third-Millennium Operating System - antem_libc: SVG images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Draws SVG images into a pixel buffer, antialiased. What icons use:
// path (every command, arcs included), rect (rounded too), circle,
// ellipse, line, polyline, polygon, g, svg, use, symbol, defs; fill and
// stroke with colors, opacity, fill-rule, stroke width, joins and caps;
// linear and radial gradients (objectBoundingBox or userSpaceOnUse,
// gradientTransform, inheritance through href); transforms; style
// attributes and <style> sheets with class, id and element selectors;
// group opacity, clip paths, masks (luminance), filters (feGaussianBlur,
// feOffset, feFlood, feColorMatrix, feComposite, feMerge, feBlend as
// normal, feTurbulence).
// Not (yet): text, dashes, embedded images, patterns, markers; filters
// are computed in sRGB (color-interpolation-filters is not read).

#ifndef _ANTEM_SVG_H
#define _ANTEM_SVG_H

// Draws the SVG in text (UTF-8, zero-terminated) into pixels: w x h, rows
// of w, 0xAARRGGBB with straight alpha. The image is fitted into the
// buffer keeping its proportions and centered (the SVG default); where
// nothing is drawn the buffer becomes transparent (0). Returns 1 on
// success, 0 if the text is not an SVG.
int svg_render(const char* text, unsigned int* pixels, int w, int h);

// The size the SVG asks for (width/height, else the viewBox): 1 if known
int svg_size(const char* text, int* w, int* h);

// Reads an SVG file and draws it: 1 on success
int svg_render_file(const char* path, unsigned int* pixels, int w, int h);

#endif
