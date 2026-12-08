// Third-Millennium Operating System - antem_libc: images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// BUILD: with the rest of the library (build_apps.sh).

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "svg.h"
#include "jpeg.h"
#include "image.h"

typedef unsigned int u32;
typedef unsigned char u8;

// The whole file in memory (zero-terminated, for the SVG text); 0 if it
// cannot be read. *size gets its length.
static u8* read_all(const char* path, unsigned int* size) {
    uint32_t sz = 0;
    char probe;
    if (load_file_part(path, &probe, 0, 1, &sz) < 0 || sz == 0 || sz > 16 * 1024 * 1024) return 0;
    u8* d = (u8*)malloc(sz + 1);
    if (!d) return 0;
    unsigned int got = 0;
    while (got < sz) {
        int n = load_file_part(path, d + got, got, sz - got, 0);
        if (n <= 0) break;
        got += n;
    }
    d[got] = 0;
    *size = got;
    return d;
}

static u32 rd32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static int rd16(const u8* p) { return p[0] | (p[1] << 8); }

// The BMP's header: size, bits per pixel, where the pixels start, the row
// length; 0 if it is not a BMP this loader knows
static int bmp_info(const u8* d, unsigned int n, int* w, int* h, int* bpp, int* top_down,
                    unsigned int* off, unsigned int* stride) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return 0;
    *off = rd32(d + 10);
    int iw = (int)rd32(d + 18), ih = (int)rd32(d + 22);
    *bpp = rd16(d + 28);
    u32 comp = rd32(d + 30);
    if (iw <= 0 || ih == 0 || (*bpp != 24 && *bpp != 32) || (comp != 0 && comp != 3)) return 0;
    *top_down = ih < 0;
    *w = iw;
    *h = ih < 0 ? -ih : ih;
    *stride = (unsigned int)((iw * *bpp / 8 + 3) & ~3);
    if (*off + *stride * (unsigned int)*h > n) return 0;
    return 1;
}

// One pixel of the BMP (x, y from the top-left), as 0xAARRGGBB
static u32 bmp_px(const u8* d, unsigned int off, unsigned int stride, int h, int bpp, int top_down, int x, int y) {
    int row = top_down ? y : h - 1 - y;
    const u8* p = d + off + (unsigned int)row * stride + (unsigned int)x * (bpp / 8);
    u32 a = bpp == 32 ? p[3] : 255;
    return a << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0];
}

// The BMP fitted into w x h with bilinear interpolation (fixed point, 8
// fractional bits: no floating point, no 64-bit division)
static int bmp_render(const u8* d, unsigned int n, u32* out, int w, int h) {
    int iw, ih, bpp, td;
    unsigned int off, stride;
    if (!bmp_info(d, n, &iw, &ih, &bpp, &td, &off, &stride)) return 0;
    for (int i = 0; i < w * h; i++) out[i] = 0;
    // The fitted size: the image's proportions, as large as the box allows
    int fw = w, fh = ih * w / iw;
    if (fh > h) { fh = h; fw = iw * h / ih; }
    if (fw < 1) fw = 1;
    if (fh < 1) fh = 1;
    int ox = (w - fw) / 2, oy = (h - fh) / 2;
    for (int y = 0; y < fh; y++) {
        // Where this row falls in the image, in 1/256 of a pixel
        int sy = (int)((((long)y * 2 + 1) * ih * 128) / fh) - 128;
        if (sy < 0) sy = 0;
        int y0 = sy >> 8, fy = sy & 255, y1 = y0 + 1 < ih ? y0 + 1 : y0;
        for (int x = 0; x < fw; x++) {
            int sx = (int)((((long)x * 2 + 1) * iw * 128) / fw) - 128;
            if (sx < 0) sx = 0;
            int x0 = sx >> 8, fx = sx & 255, x1 = x0 + 1 < iw ? x0 + 1 : x0;
            u32 c00 = bmp_px(d, off, stride, ih, bpp, td, x0, y0), c10 = bmp_px(d, off, stride, ih, bpp, td, x1, y0);
            u32 c01 = bmp_px(d, off, stride, ih, bpp, td, x0, y1), c11 = bmp_px(d, off, stride, ih, bpp, td, x1, y1);
            u32 r = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                int a = (int)((c00 >> sh) & 255) * (256 - fx) + (int)((c10 >> sh) & 255) * fx;
                int b = (int)((c01 >> sh) & 255) * (256 - fx) + (int)((c11 >> sh) & 255) * fx;
                int v = (a * (256 - fy) + b * fy) >> 16;
                r |= (u32)(v > 255 ? 255 : v) << sh;
            }
            out[(oy + y) * w + ox + x] = r;
        }
    }
    return 1;
}

// ---------------------------------------------------------------- rasters
static int is_jpeg(const u8* d, unsigned int n) { return n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF; }

// A JPEG or a BMP as plain pixels, at least need_w x need_h if the picture
// is that big: a JPEG is decoded already smaller (1/2, 1/4, 1/8) when it
// can be. A buffer from malloc, *sw x *sh; 0 if it cannot.
static u32* raster_decode(const u8* d, unsigned int n, int need_w, int need_h, int* sw, int* sh) {
    if (is_jpeg(d, n)) {
        int w, h, prog;
        if (!jpeg_info(d, n, &w, &h, &prog) || prog) return 0;
        int scale = 8;
        while (scale > 1 && ((w + scale - 1) / scale < need_w || (h + scale - 1) / scale < need_h)) scale >>= 1;
        return jpeg_decode(d, n, scale, sw, sh);
    }
    int iw, ih, bpp, td;
    unsigned int off, stride;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M' && bmp_info(d, n, &iw, &ih, &bpp, &td, &off, &stride)) {
        u32* p = (u32*)malloc((unsigned)iw * ih * 4);
        if (!p) return 0;
        for (int y = 0; y < ih; y++)
            for (int x = 0; x < iw; x++) p[y * iw + x] = bmp_px(d, off, stride, ih, bpp, td, x, y);
        *sw = iw;
        *sh = ih;
        return p;
    }
    return 0;
}

// The part cw x ch at (cx, cy) of src (sw wide) drawn into out (ostride
// wide) at (ox, oy), ow x oh, bilinear. 16.16 fixed point: no 64-bit maths.
// (Shrinking more than twice would skip pixels: raster_decode keeps the
// source at most about twice the size wanted.)
static void resample(const u32* src, int sw, int sh, int cx, int cy, int cw, int ch,
                     u32* out, int ostride, int ox, int oy, int ow, int oh) {
    int stepx = (int)(((unsigned)cw << 16) / (unsigned)ow), stepy = (int)(((unsigned)ch << 16) / (unsigned)oh);
    for (int y = 0; y < oh; y++) {
        int fyp = (cy << 16) + y * stepy + stepy / 2 - 32768;   // the row's centre, in the source
        if (fyp < 0) fyp = 0;
        int y0 = fyp >> 16, fy = (fyp >> 8) & 255;
        if (y0 >= sh) y0 = sh - 1;
        int y1 = y0 + 1 < sh ? y0 + 1 : y0;
        u32* o = out + (oy + y) * ostride + ox;
        for (int x = 0; x < ow; x++) {
            int fxp = (cx << 16) + x * stepx + stepx / 2 - 32768;
            if (fxp < 0) fxp = 0;
            int x0 = fxp >> 16, fx = (fxp >> 8) & 255;
            if (x0 >= sw) x0 = sw - 1;
            int x1 = x0 + 1 < sw ? x0 + 1 : x0;
            u32 c00 = src[y0 * sw + x0], c10 = src[y0 * sw + x1];
            u32 c01 = src[y1 * sw + x0], c11 = src[y1 * sw + x1];
            u32 r = 0;
            for (int s = 0; s < 32; s += 8) {
                int a = (int)((c00 >> s) & 255) * (256 - fx) + (int)((c10 >> s) & 255) * fx;
                int b = (int)((c01 >> s) & 255) * (256 - fx) + (int)((c11 >> s) & 255) * fx;
                int v = (a * (256 - fy) + b * fy) >> 16;
                r |= (u32)(v > 255 ? 255 : v) << s;
            }
            o[x] = r;
        }
    }
}

// A JPEG fitted into w x h keeping its proportions, centered
static int jpeg_render_fit(const u8* d, unsigned int n, u32* out, int w, int h) {
    int iw, ih, prog;
    if (!jpeg_info(d, n, &iw, &ih, &prog) || prog) return 0;
    int fw = w, fh = ih * w / iw;
    if (fh > h) { fh = h; fw = iw * h / ih; }
    if (fw < 1) fw = 1;
    if (fh < 1) fh = 1;
    int sw, sh;
    u32* src = raster_decode(d, n, fw, fh, &sw, &sh);
    if (!src) return 0;
    for (int i = 0; i < w * h; i++) out[i] = 0;
    resample(src, sw, sh, 0, 0, sw, sh, out, w, (w - fw) / 2, (h - fh) / 2, fw, fh);
    free(src);
    return 1;
}

int image_render_file(const char* path, unsigned int* pixels, int w, int h) {
    if (!path || !*path || w <= 0 || h <= 0) return 0;
    unsigned int n = 0;
    u8* d = read_all(path, &n);
    if (!d) return 0;
    int ok = 0;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') ok = bmp_render(d, n, pixels, w, h);
    else if (is_jpeg(d, n)) ok = jpeg_render_fit(d, n, pixels, w, h);
    else if (strstr((char*)d, "<svg")) ok = svg_render((char*)d, pixels, w, h);
    free(d);
    return ok;
}

int image_render_cover(const char* path, unsigned int* pixels, int w, int h) {
    if (!path || !*path || w <= 0 || h <= 0) return 0;
    unsigned int n = 0;
    u8* d = read_all(path, &n);
    if (!d) return 0;
    int ok = 0;
    if (is_jpeg(d, n) || (n >= 2 && d[0] == 'B' && d[1] == 'M')) {
        int sw, sh;
        u32* src = raster_decode(d, n, w, h, &sw, &sh);
        if (src) {
            // the largest part of the picture with the screen's proportions,
            // from its middle
            int cw = sw, ch = sh;
            if (sw * h > sh * w) cw = sh * w / h; else ch = sw * h / w;
            if (cw < 1) cw = 1;
            if (ch < 1) ch = 1;
            resample(src, sw, sh, (sw - cw) / 2, (sh - ch) / 2, cw, ch, pixels, w, 0, 0, w, h);
            free(src);
            ok = 1;
        }
    } else if (strstr((char*)d, "<svg")) {
        int iw, ih;
        if (!svg_size((char*)d, &iw, &ih) || iw <= 0 || ih <= 0) {
            ok = svg_render((char*)d, pixels, w, h);
        } else {
            // drawn as big as needed to cover w x h, then its middle
            int rw = w, rh = h;
            if (iw * h > ih * w) rw = (iw * h + ih - 1) / ih; else rh = (ih * w + iw - 1) / iw;
            u32* tmp = (u32*)malloc((unsigned)rw * rh * 4);
            if (tmp) {
                if (svg_render((char*)d, tmp, rw, rh)) {
                    int x0 = (rw - w) / 2, y0 = (rh - h) / 2;
                    for (int y = 0; y < h; y++)
                        for (int x = 0; x < w; x++) pixels[y * w + x] = tmp[(y0 + y) * rw + x0 + x];
                    ok = 1;
                }
                free(tmp);
            }
        }
    }
    free(d);
    return ok;
}

int image_size_file(const char* path, int* w, int* h) {
    unsigned int n = 0;
    u8* d = read_all(path, &n);
    if (!d) return 0;
    int ok = 0, bpp, td, prog;
    unsigned int off, stride;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') ok = bmp_info(d, n, w, h, &bpp, &td, &off, &stride);
    else if (is_jpeg(d, n)) ok = jpeg_info(d, n, w, h, &prog);
    else if (strstr((char*)d, "<svg")) ok = svg_size((char*)d, w, h);
    free(d);
    return ok;
}
