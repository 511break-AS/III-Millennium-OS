// Third-Millennium Operating System - antem_libc: JPEG images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A decoder for baseline JPEG (the photos of cameras and of most
// programs): Huffman coding, 8-bit samples, one or three components with
// any sampling (4:4:4, 4:2:2, 4:2:0...), restart markers. Progressive and
// arithmetic-coded files are recognised and refused (jpeg_info says which).
//
// The picture can come out already smaller, 1/2, 1/4 or 1/8 of its size:
// every 8x8 block is averaged into its output cells as soon as it is
// decoded, so a 4K photo for a 1024x600 screen never needs the 33 MB of
// the whole picture. That is what wallpapers need.
//
// Integer maths only, 32 bits (no 64-bit division: no libgcc).
// BUILD: with the rest of the library (build_apps.sh). On the Mac,
// -DJPEG_HOST builds it with the host's libc, for tests.

#ifdef JPEG_HOST
#include <stdlib.h>
#include <string.h>
#else
#include "stdlib.h"
#include "string.h"
#endif
#include "jpeg.h"

typedef unsigned int u32;
typedef unsigned char u8;

// The order in which the 64 coefficients are stored (zigzag)
static const u8 zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

// The inverse DCT's cosines: idct_c[x][u] = 4096 * C(u)/2 * cos((2x+1)u pi/16),
// C(0) = 1/sqrt(2), else 1 (generated, see the commit that added this file)
static const short idct_c[8][8] = {
    {  1448,  2009,  1892,  1703,  1448,  1138,   784,   400 },
    {  1448,  1703,   784,  -400, -1448, -2009, -1892, -1138 },
    {  1448,  1138,  -784, -2009, -1448,   400,  1892,  1703 },
    {  1448,   400, -1892, -1138,  1448,  1703,  -784, -2009 },
    {  1448,  -400, -1892,  1138,  1448, -1703,  -784,  2009 },
    {  1448, -1138,  -784,  2009, -1448,  -400,  1892, -1703 },
    {  1448, -1703,   784,   400, -1448,  2009, -1892,  1138 },
    {  1448, -2009,  1892, -1703,  1448, -1138,   784,  -400 }
};

// A Huffman table: a quick look-up for codes up to 9 bits, and the
// canonical decoding for the longer ones
#define FAST_BITS 9
typedef struct {
    unsigned short fast[1 << FAST_BITS];   // (length << 8) | symbol, 0 = longer
    int maxcode[18];                       // largest code of each length (-1 none)
    int valptr[17], mincode[17];
    u8 vals[256];
    int present;
} huff_t;

typedef struct {
    int id, h, v, tq;          // sampling factors, quantization table
    int td, ta;                // DC and AC tables of the scan
    int dc;                    // the DC prediction
} comp_t;

typedef struct {
    const u8* d;
    u32 n, pos;
    u32 bits;                  // bit buffer, the next bit at the top
    int nbits;
    int marker;                // a marker was met inside the data
    int w, h, ncomp, hmax, vmax;
    int progressive, arithmetic, sof;
    unsigned short q[4][64];   // quantization tables, zigzag order
    huff_t dc[4], ac[4];
    comp_t c[3];
    int restart;               // MCUs between restart markers (0 none)
} jpg_t;

static int rd16(const u8* p) { return (p[0] << 8) | p[1]; }

static int build_huff(huff_t* t, const u8* counts, const u8* syms, int nsyms) {
    int code = 0, k = 0;
    for (int i = 0; i < (1 << FAST_BITS); i++) t->fast[i] = 0;
    for (int len = 1; len <= 16; len++) {
        t->valptr[len] = k;
        t->mincode[len] = code;
        for (int i = 0; i < counts[len - 1]; i++, k++, code++) {
            if (k >= nsyms) return 0;
            if (len <= FAST_BITS) {
                // every FAST_BITS-bit pattern starting with this code
                int first = code << (FAST_BITS - len), many = 1 << (FAST_BITS - len);
                for (int j = 0; j < many; j++) t->fast[first + j] = (unsigned short)((len << 8) | syms[k]);
            }
        }
        t->maxcode[len] = counts[len - 1] ? code - 1 : -1;
        code <<= 1;
    }
    t->maxcode[17] = 0x7FFFFFFF;
    for (int i = 0; i < nsyms && i < 256; i++) t->vals[i] = syms[i];
    t->present = 1;
    return 1;
}

// ---------------------------------------------------------------- the headers
// Reads the markers up to the scan. 1 if it is a JPEG this decoder knows
// (j->pos then at the scan's data); the reason otherwise in the flags.
static int read_headers(jpg_t* j) {
    const u8* d = j->d;
    if (j->n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    u32 p = 2;
    while (p + 4 <= j->n) {
        if (d[p] != 0xFF) { p++; continue; }           // garbage between markers
        int m = d[p + 1];
        if (m == 0xFF) { p++; continue; }               // fill bytes
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { p += 2; continue; }
        if (m == 0xD9) return 0;                         // the end, with no scan
        int len = rd16(d + p + 2);
        const u8* s = d + p + 4;
        u32 next = p + 2 + len;
        if (len < 2 || next > j->n) return 0;
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {      // the frame
            if (m == 0xC2) j->progressive = 1;
            if (s[0] != 8) return 0;                     // 12-bit samples
            j->h = rd16(s + 1);
            j->w = rd16(s + 3);
            j->ncomp = s[5];
            if (j->ncomp != 1 && j->ncomp != 3) return 0;   // CMYK: not yet
            if (j->w <= 0 || j->h <= 0) return 0;
            j->hmax = j->vmax = 1;
            for (int i = 0; i < j->ncomp; i++) {
                comp_t* c = &j->c[i];
                c->id = s[6 + 3 * i];
                c->h = s[7 + 3 * i] >> 4;
                c->v = s[7 + 3 * i] & 15;
                c->tq = s[8 + 3 * i] & 3;
                if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) return 0;
                if (c->h > j->hmax) j->hmax = c->h;
                if (c->v > j->vmax) j->vmax = c->v;
            }
            j->sof = 1;
        } else if ((m >= 0xC3 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            j->arithmetic = (m >= 0xC9);                 // lossless, hierarchical, arithmetic
            return 0;
        } else if (m == 0xC4) {                          // Huffman tables
            u32 q = 0;
            while (q + 17 <= (u32)len - 2) {
                int cls = s[q] >> 4, id = s[q] & 3;
                const u8* counts = s + q + 1;
                int total = 0;
                for (int i = 0; i < 16; i++) total += counts[i];
                if (q + 17 + total > (u32)len - 2) return 0;
                if (!build_huff(cls ? &j->ac[id] : &j->dc[id], counts, s + q + 17, total)) return 0;
                q += 17 + total;
            }
        } else if (m == 0xDB) {                          // quantization tables
            u32 q = 0;
            while (q < (u32)len - 2) {
                int prec = s[q] >> 4, id = s[q] & 3;
                for (int i = 0; i < 64; i++)
                    j->q[id][i] = prec ? (unsigned short)rd16(s + q + 1 + 2 * i) : s[q + 1 + i];
                q += 1 + (prec ? 128 : 64);
            }
        } else if (m == 0xDD) {                          // restart interval
            j->restart = rd16(s);
        } else if (m == 0xDA) {                          // the scan
            if (!j->sof || j->progressive) return 0;
            int ns = s[0];
            if (ns != j->ncomp) return 0;                // one component per scan: not yet
            for (int i = 0; i < ns; i++) {
                int id = s[1 + 2 * i], k;
                for (k = 0; k < j->ncomp && j->c[k].id != id; k++) ;
                if (k == j->ncomp) return 0;
                j->c[k].td = s[2 + 2 * i] >> 4 & 3;
                j->c[k].ta = s[2 + 2 * i] & 3;
                if (!j->dc[j->c[k].td].present || !j->ac[j->c[k].ta].present) return 0;
            }
            j->pos = next;
            return 1;
        }
        p = next;                                        // APPn, comments...: skipped
    }
    return 0;
}

int jpeg_info(const unsigned char* data, unsigned int n, int* w, int* h, int* progressive) {
    static jpg_t j;
    memset(&j, 0, sizeof(j));
    j.d = data;
    j.n = n;
    int ok = read_headers(&j);
    if (progressive) *progressive = j.progressive;
    if (j.sof) { *w = j.w; *h = j.h; }
    return ok || j.sof;
}

// ---------------------------------------------------------------- the bits
static void fill(jpg_t* j) {
    while (j->nbits <= 24) {
        u32 b = 0;
        if (!j->marker && j->pos < j->n) {
            b = j->d[j->pos];
            if (b == 0xFF) {
                u32 nx = j->pos + 1 < j->n ? j->d[j->pos + 1] : 0xD9;
                if (nx == 0) j->pos += 2;                // a stuffed 0xFF
                else { j->marker = 1; b = 0; }           // a marker: zeros from now on
            } else j->pos++;
        }
        j->bits |= b << (24 - j->nbits);
        j->nbits += 8;
    }
}

static int get_bits(jpg_t* j, int n) {
    if (!n) return 0;
    fill(j);
    int v = (int)(j->bits >> (32 - n));
    j->bits <<= n;
    j->nbits -= n;
    return v;
}

static int decode(jpg_t* j, huff_t* t) {
    fill(j);
    int f = t->fast[j->bits >> (32 - FAST_BITS)];
    if (f) {
        int len = f >> 8;
        j->bits <<= len;
        j->nbits -= len;
        return f & 255;
    }
    int code = 0;
    for (int len = 1; len <= 16; len++) {
        code = (code << 1) | (int)(j->bits >> 31);
        j->bits <<= 1;
        j->nbits--;
        if (t->maxcode[len] >= 0 && code <= t->maxcode[len])
            return t->vals[t->valptr[len] + code - t->mincode[len]];
    }
    return -1;                                           // a broken code
}

// s bits, read as a signed difference (the JPEG "extend")
static int receive(jpg_t* j, int s) {
    int v = get_bits(j, s);
    return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

// ---------------------------------------------------------------- one block
// The 64 coefficients of a block, dequantized, then the inverse DCT into
// out (8 x 8 samples, 0..255). 0 if the data is broken.
static int block(jpg_t* j, comp_t* c, u8* out, int stride) {
    int coef[64];
    for (int i = 0; i < 64; i++) coef[i] = 0;
    const unsigned short* q = j->q[c->tq];
    int s = decode(j, &j->dc[c->td]);
    if (s < 0 || s > 11) return 0;
    c->dc += s ? receive(j, s) : 0;
    coef[0] = c->dc * q[0];
    for (int k = 1; k < 64; ) {
        int rs = decode(j, &j->ac[c->ta]);
        if (rs < 0) return 0;
        int r = rs >> 4;
        s = rs & 15;
        if (!s) {
            if (r != 15) break;                          // end of block
            k += 16;
            continue;
        }
        k += r;
        if (k > 63) return 0;
        coef[zigzag[k]] = receive(j, s) * q[k];
        k++;
    }
    // Columns first (u along y), kept with one extra bit, then rows. With
    // the table at 4096 * C/2, both passes stay inside 32 bits.
    int tmp[64];
    for (int x = 0; x < 8; x++) {
        int* col = coef + x;
        if (!col[8] && !col[16] && !col[24] && !col[32] && !col[40] && !col[48] && !col[56]) {
            int dcv = (col[0] * idct_c[0][0] + 1024) >> 11;   // a flat column
            for (int y = 0; y < 8; y++) tmp[y * 8 + x] = dcv;
            continue;
        }
        for (int y = 0; y < 8; y++) {
            int sum = 0;
            for (int u = 0; u < 8; u++) sum += col[u * 8] * idct_c[y][u];
            tmp[y * 8 + x] = (sum + 1024) >> 11;
        }
    }
    for (int y = 0; y < 8; y++) {
        int* row = tmp + y * 8;
        u8* o = out + y * stride;
        for (int x = 0; x < 8; x++) {
            int sum = 0;
            for (int u = 0; u < 8; u++) sum += row[u] * idct_c[x][u];
            int v = ((sum + 4096) >> 13) + 128;
            o[x] = (u8)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
    return 1;
}

// ---------------------------------------------------------------- the picture
static u32 ycc_rgb(int y, int cb, int cr) {
    cb -= 128;
    cr -= 128;
    // 16.16 fixed point: 1.402, 0.344136, 0.714136, 1.772
    int r = y + ((91881 * cr + 32768) >> 16);
    int g = y - ((22554 * cb + 46802 * cr + 32768) >> 16);
    int b = y + ((116130 * cb + 32768) >> 16);
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    return 0xFF000000u | (u32)r << 16 | (u32)g << 8 | (u32)b;
}

unsigned int* jpeg_decode(const unsigned char* data, unsigned int n, int scale, int* ow, int* oh) {
    static jpg_t j;
    memset(&j, 0, sizeof(j));
    j.d = data;
    j.n = n;
    if (!read_headers(&j)) return 0;
    if (scale != 2 && scale != 4 && scale != 8) scale = 1;
    int W = (j.w + scale - 1) / scale, H = (j.h + scale - 1) / scale;
    u32* out = (u32*)malloc((unsigned)W * H * 4);
    if (!out) return 0;

    // One MCU: hmax*8 x vmax*8 pixels; each component's blocks in its own
    // plane at its own resolution (at most 32 x 32)
    int mw = j.hmax * 8, mh = j.vmax * 8;
    int mcux = (j.w + mw - 1) / mw, mcuy = (j.h + mh - 1) / mh;
    static u8 plane[3][32 * 32];
    // The sums of the output cells of one MCU (Y, Cb, Cr and how many)
    static int acc[4][32 * 32];
    int cw = (mw + scale - 1) / scale;          // output cells across one MCU
    int todo = j.restart;

    for (int my = 0; my < mcuy; my++) {
        for (int mx = 0; mx < mcux; mx++) {
            // a restart marker: the bits and the predictions start again
            if (j.restart) {
                if (!todo) {
                    j.nbits = 0;
                    j.bits = 0;
                    j.marker = 0;
                    while (j.pos + 1 < j.n && !(j.d[j.pos] == 0xFF && j.d[j.pos + 1] >= 0xD0 && j.d[j.pos + 1] <= 0xD7)) j.pos++;
                    j.pos += 2;
                    for (int i = 0; i < j.ncomp; i++) j.c[i].dc = 0;
                    todo = j.restart;
                }
                todo--;
            }
            for (int i = 0; i < j.ncomp; i++) {
                comp_t* c = &j.c[i];
                for (int by = 0; by < c->v; by++)
                    for (int bx = 0; bx < c->h; bx++)
                        if (!block(&j, c, plane[i] + by * 8 * 32 + bx * 8, 32)) { free(out); return 0; }
            }
            // into the output cells: each pixel of the MCU adds to its cell
            int x0 = mx * mw, y0 = my * mh;
            int pw = j.w - x0 < mw ? j.w - x0 : mw, ph = j.h - y0 < mh ? j.h - y0 : mh;
            int cells = cw * ((mh + scale - 1) / scale);
            for (int k = 0; k < 4; k++) for (int i = 0; i < cells; i++) acc[k][i] = 0;
            for (int py = 0; py < ph; py++) {
                int cy = py / scale;
                for (int px = 0; px < pw; px++) {
                    int cell = cy * cw + px / scale;
                    // each component at its own resolution (nearest sample:
                    // the chroma of 4:2:0 covers 2 x 2 pixels)
                    for (int i = 0; i < j.ncomp; i++) {
                        int sx = px * j.c[i].h / j.hmax, sy = py * j.c[i].v / j.vmax;
                        acc[i][cell] += plane[i][sy * 32 + sx];
                    }
                    acc[3][cell]++;
                }
            }
            int ox = x0 / scale, oy = y0 / scale;
            for (int cy = 0; cy * scale < ph; cy++) {
                for (int cx = 0; cx * scale < pw; cx++) {
                    int cell = cy * cw + cx, cnt = acc[3][cell];
                    if (!cnt || ox + cx >= W || oy + cy >= H) continue;
                    int y = (acc[0][cell] + cnt / 2) / cnt;
                    u32 px;
                    if (j.ncomp == 3) px = ycc_rgb(y, (acc[1][cell] + cnt / 2) / cnt, (acc[2][cell] + cnt / 2) / cnt);
                    else px = 0xFF000000u | (u32)y << 16 | (u32)y << 8 | (u32)y;
                    out[(oy + cy) * W + ox + cx] = px;
                }
            }
        }
    }
    *ow = W;
    *oh = H;
    return out;
}
