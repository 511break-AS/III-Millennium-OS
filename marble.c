// Third-Millennium Operating System - the marble shelf of the desktop
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built with the desktop (build_apps.sh: marble.c next to de.c, with
// -DGFX_BACKBUFFER_PTR); on the Mac with -DMARBLE_HOST for previews.
//
// The taskbar is a shelf of light marble seen a little from above, as if
// it hung on the wall under the logo's stained glass window (a sill): the
// top in perspective (narrower at the back), a front edge catching the
// light, the shadow it casts on the wall. The things on it (the Main
// button, the apps, the robot, the clock) stand on the top and rise above
// it.
//
// The marble is made, not loaded: warm white, a cloudy haze, and veins of
// grey-blue drawn by the classic recipe (the stripes of a sine bent by
// fractal noise). It is computed once, into a texture as wide as the
// screen (marble_make), and every frame the shelf only copies from it
// (marble_shelf): fast enough for the desktop, which redraws the bar at
// every change.

#include <stdint.h>
#include "gfx.h"

#ifdef MARBLE_HOST
#include <stdlib.h>
#include <math.h>
static double m_sin(double x) { return sin(x); }
#else
#include "antem_libc/stdlib.h"
static double m_sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
#endif

// ----------------------------------------------------------------------------
// NOISE: gradient noise on a lattice, from a hash of the corner (the same
// seed always makes the same slab), summed over octaves (fbm)
// ----------------------------------------------------------------------------
static uint32_t mhash(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static double grad(int ix, int iy, double fx, double fy, uint32_t seed) {
    uint32_t h = mhash(ix, iy, seed);
    // 8 directions
    static const double gx[8] = { 1, -1, 0, 0, 0.7071, -0.7071, 0.7071, -0.7071 };
    static const double gy[8] = { 0, 0, 1, -1, 0.7071, 0.7071, -0.7071, -0.7071 };
    return gx[h & 7] * fx + gy[h & 7] * fy;
}

static double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }

static double noise2(double x, double y, uint32_t seed) {
    int ix = (int)(x >= 0 ? x : x - 1), iy = (int)(y >= 0 ? y : y - 1);
    double fx = x - ix, fy = y - iy;
    double u = fade(fx), v = fade(fy);
    double a = grad(ix, iy, fx, fy, seed), b = grad(ix + 1, iy, fx - 1, fy, seed);
    double c = grad(ix, iy + 1, fx, fy - 1, seed), d = grad(ix + 1, iy + 1, fx - 1, fy - 1, seed);
    double ab = a + u * (b - a), cd = c + u * (d - c);
    return ab + v * (cd - ab);                       // about -0.7 .. 0.7
}

static double fbm(double x, double y, int oct, uint32_t seed) {
    double s = 0, amp = 1, norm = 0;
    for (int i = 0; i < oct; i++) {
        s += noise2(x, y, seed + i * 101) * amp;
        norm += amp;
        x *= 2.03; y *= 2.03; amp *= 0.5;
    }
    return s / norm;
}

// ----------------------------------------------------------------------------
// THE SLAB: w x h, 0xFFRRGGBB. Its rows are depth: 0 is the back of the
// shelf's top, the last ones its front edge (marble_shelf maps them).
// ----------------------------------------------------------------------------
// A vein across t: 1 on its line, falling off smoothly (no exp needed:
// 1 / (1 + k s^2) has the same bell shape)
static double vein(double t, double k) {
    double s = m_sin(t);
    return 1.0 / (1.0 + k * s * s);
}

// The marble at one point (straight RGB, 0..255 in r, g, b)
static void marble_at(double px, double py, uint32_t seed, double* r, double* g, double* b) {
    const double base_r = 245, base_g = 243, base_b = 239;       // warm white
    const double haze_r = 228, haze_g = 232, haze_b = 238;       // cool clouds
    const double vein_r = 104, vein_g = 126, vein_b = 156;       // grey-blue
    const double thin_r = 168, thin_g = 181, thin_b = 200;       // the faint ones
    double cloud = fbm(px / 110.0, py / 110.0, 4, seed) * 0.5 + 0.5;
    // The veins flow: their stripes are bent by noise that is itself bent
    // (domain warping), large and slow, so they wander instead of zigzag
    double wx = fbm(px / 160.0, py / 160.0, 3, seed + 3);
    double wy = fbm(px / 160.0 + 5.2, py / 160.0 + 1.3, 3, seed + 5);
    double qx = px + 90 * wx, qy = py + 90 * wy;
    double t1 = (qx * 0.62 + qy * 0.78) / 30.0 + fbm(qx / 90.0, qy / 90.0, 4, seed + 7) * 3.2;
    double life = fbm(qx / 160.0, qy / 160.0, 2, seed + 11) * 1.4 + 0.75;  // veins come and go
    if (life < 0) life = 0;
    if (life > 1) life = 1;
    double core = vein(t1, 500) * life, halo = vein(t1, 30) * 0.36 * life;
    double t2 = (qx * -0.55 + qy * 0.83) / 15.0 + fbm(qx / 50.0, qy / 50.0, 4, seed + 31) * 2.6;
    double life2 = fbm(qx / 70.0, qy / 70.0, 2, seed + 13) * 1.6 + 0.35;
    if (life2 < 0) life2 = 0;
    if (life2 > 1) life2 = 1;
    double fine = vein(t2, 1000) * 0.75 * life2;
    double R = base_r + (haze_r - base_r) * cloud;
    double G = base_g + (haze_g - base_g) * cloud;
    double B = base_b + (haze_b - base_b) * cloud;
    R += (thin_r - R) * (halo + fine); G += (thin_g - G) * (halo + fine); B += (thin_b - B) * (halo + fine);
    R += (vein_r - R) * core * 0.9; G += (vein_g - G) * core * 0.9; B += (vein_b - B) * core * 0.9;
    *r = R; *g = G; *b = B;
}

// x0: where the texture starts in the slab (the slab is endless: a wider
// texture with x0 = 512 - w / 2 has the old 1024-wide one in its middle)
void marble_make(uint32_t* tex, int w, int h, uint32_t seed, int x0) {
    for (int y = 0; y < h; y++) {
        for (int xi = 0; xi < w; xi++) {
            int x = x0 + xi;
            // The slab is seen foreshortened: its depth (y) is longer than
            // the rows that show it, so y counts three times. Two samples
            // per pixel, one above the other (that is where the squeeze
            // would leave steps in thin veins).
            double R = 0, G = 0, B = 0;
            for (int s2 = 0; s2 < 2; s2++) {
                double r, g, b;
                marble_at(x + 0.5, (y + 0.25 + 0.5 * s2) * 3.0, seed, &r, &g, &b);
                R += r; G += g; B += b;
            }
            int gr = (int)(mhash(x, y, seed + 999) & 3) - 1;      // a little grain
            int Ri = (int)(R / 2) + gr, Gi = (int)(G / 2) + gr, Bi = (int)(B / 2) + gr;
            if (Ri < 0) Ri = 0;
            if (Ri > 255) Ri = 255;
            if (Gi < 0) Gi = 0;
            if (Gi > 255) Gi = 255;
            if (Bi < 0) Bi = 0;
            if (Bi > 255) Bi = 255;
            tex[y * w + xi] = 0xFF000000u | (uint32_t)Ri << 16 | (uint32_t)Gi << 8 | (uint32_t)Bi;
        }
    }
}

// ----------------------------------------------------------------------------
// THE SHELF, on the backbuffer (inside the gfx clip rectangle)
// ----------------------------------------------------------------------------
static inline uint32_t shade(uint32_t c, int f) {       // f/256
    int r = ((c >> 16) & 255) * f >> 8, g = ((c >> 8) & 255) * f >> 8, b = (c & 255) * f >> 8;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static inline void put(int x, int y, uint32_t c) {
    if (x < 0 || y < 0 || x >= fb_width || y >= fb_height) return;
    if (x < gfx_cx0 || x >= gfx_cx1 || y < gfx_cy0 || y >= gfx_cy1) return;
    backbuffer[y * fb_width + x] = c;
}

static inline void mix(int x, int y, uint32_t c, int a) {
    if (a <= 0) return;
    if (x < 0 || y < 0 || x >= fb_width || y >= fb_height) return;
    if (x < gfx_cx0 || x >= gfx_cx1 || y < gfx_cy0 || y >= gfx_cy1) return;
    uint32_t d = backbuffer[y * fb_width + x];
    if (a > 255) a = 255;
    int ia = 255 - a;
    int r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
    int g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
    int b = ((c & 255) * a + (d & 255) * ia) / 255;
    backbuffer[y * fb_width + x] = 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

// ----------------------------------------------------------------------------
// FROSTED MARBLE (03-12-2026): the slab lets a little of what lies
// behind it through, blurred, as thin stone or frosted glass would. Before
// the slab is drawn, the screen under it (with a margin of BLUR_R) is
// copied and blurred: a box blur, three times each way (close to a
// Gaussian), with running sums, so the cost does not grow with the radius.
// Then every pixel of the slab is MARBLE_ALPHA marble over that blur.
// What lies outside the clip rectangle is the previous frame: when the
// blur reads it, it is the same picture unless something moves under the
// shelf's edge.
// ----------------------------------------------------------------------------
#define BLUR_R        10           // radius of each box pass (pixels)
#define MARBLE_ALPHA  192          // of 256: how much the marble hides
static uint32_t* behind = 0;       // the blur, one pixel per slab pixel
static int behind_cap = 0, bx0, by0, bw_, bh_;

// One box pass over n values (one channel of a row or a column), from src to dst
static void box_pass(const int* src, int* dst, int n, int r) {
    int sum = 0, win = 2 * r + 1;
    for (int i = -r; i <= r; i++) sum += src[i < 0 ? 0 : (i >= n ? n - 1 : i)];
    for (int i = 0; i < n; i++) {
        dst[i] = sum / win;
        int add = i + r + 1, sub = i - r;
        sum += src[add >= n ? n - 1 : add] - src[sub < 0 ? 0 : sub];
    }
}

// Blur the screen under the rectangle (x, y, w, h) into `behind`
static void blur_behind(int x, int y, int w, int h) {
    int ax = x - 3 * BLUR_R, ay = y - 3 * BLUR_R, aw = w + 6 * BLUR_R, ah = h + 6 * BLUR_R;
    bx0 = x; by0 = y; bw_ = w; bh_ = h;
    int need = aw * ah * 3 + (aw > ah ? aw : ah) * 2;
    if (need > behind_cap) {
        free(behind);
        behind = (uint32_t*)malloc((size_t)need * 4);
        behind_cap = behind ? need : 0;
        if (!behind) return;
    }
    int* ch = (int*)behind;                 // three planes aw x ah, then two lines
    int* la = ch + aw * ah * 3, *lb = la + (aw > ah ? aw : ah);
    for (int j = 0; j < ah; j++) {
        int sy = ay + j; if (sy < 0) sy = 0; if (sy >= fb_height) sy = fb_height - 1;
        for (int i = 0; i < aw; i++) {
            int sx = ax + i; if (sx < 0) sx = 0; if (sx >= fb_width) sx = fb_width - 1;
            uint32_t c = backbuffer[sy * fb_width + sx];
            ch[j * aw + i] = (c >> 16) & 255;
            ch[aw * ah + j * aw + i] = (c >> 8) & 255;
            ch[2 * aw * ah + j * aw + i] = c & 255;
        }
    }
    for (int k = 0; k < 3; k++) {
        int* p = ch + k * aw * ah;
        for (int j = 0; j < ah; j++) {                  // rows
            for (int i = 0; i < aw; i++) la[i] = p[j * aw + i];
            box_pass(la, lb, aw, BLUR_R); box_pass(lb, la, aw, BLUR_R); box_pass(la, lb, aw, BLUR_R);
            for (int i = 0; i < aw; i++) p[j * aw + i] = lb[i];
        }
        for (int i = 3 * BLUR_R; i < 3 * BLUR_R + w; i++) {   // columns (only those used)
            for (int j = 0; j < ah; j++) la[j] = p[j * aw + i];
            box_pass(la, lb, ah, BLUR_R); box_pass(lb, la, ah, BLUR_R); box_pass(la, lb, ah, BLUR_R);
            for (int j = 0; j < ah; j++) p[j * aw + i] = lb[j];
        }
    }
    // packed back, only the slab's own rectangle, at the start of the buffer
    // (the planes are read before they are overwritten: index o <= every source)
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int q = (j + 3 * BLUR_R) * aw + i + 3 * BLUR_R;
            int o = j * w + i;
            uint32_t r = ch[q], g = ch[aw * ah + q], b = ch[2 * aw * ah + q];
            behind[o] = 0xFF000000u | r << 16 | g << 8 | b;
        }
}

// The marble colour c at (px, y) over the blurred screen
static inline uint32_t frosted(int px, int y, uint32_t c) {
    if (!behind) return c;
    int i = px - bx0, j = y - by0;
    if (i < 0 || j < 0 || i >= bw_ || j >= bh_) return c;
    uint32_t d = behind[j * bw_ + i];
    int a = MARBLE_ALPHA, ia = 256 - a;
    int r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) >> 8;
    int g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) >> 8;
    int b = ((c & 255) * a + (d & 255) * ia) >> 8;
    return 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

// The shelf: front edge from x to x + w, its top surface from top to
// top + depth (narrower at the back by inset on each side), then the front
// face of height face. gap = room under it to the bottom of the screen
// (where its shadow falls on the wall); spread = how far its shadow
// reaches beyond its ends (the caller redraws that much around it).
void marble_shelf(int x, int top, int w, int depth, int inset, int face, int gap,
                  int spread, const uint32_t* tex, int tw, int th) {
    int cx = x + w / 2;
    // 0. What lies behind the slab, blurred, before anything is drawn on it
    blur_behind(x, top, w, depth + face);
    // 1. The shadow on the wall. The light comes from above, so the slab
    //    casts it downwards: nothing beside the back of the top, growing
    //    along the top's slanted ends and the front face, darkest at the
    //    face's bottom, then fading under it (when there is room). Beside
    //    the ends it fades outwards as (1 - d)^2, wider further down, as a
    //    real soft shadow does; it follows the top's slant, so it hugs the
    //    shape. The slab is drawn over its inner part.
    int fy = top + depth + face;                       // the face's bottom
    int y_end = fy + gap + 10;
    if (y_end > fb_height) y_end = fb_height;
    for (int y = top + 2; y < y_end; y++) {
        if (y < gfx_cy0 || y >= gfx_cy1) continue;
        double v;                                      // strength down the slab
        if (y < fy) {
            double t = (double)(y - top) / (fy - top);
            v = t * t * (3 - 2 * t);
        } else {
            double t = (double)(y - fy) / (gap + 10);
            v = (1 - t) * (1 - t);
        }
        if (v <= 0.01) continue;
        double ins = 0;                                // the top's slanted ends
        if (y < top + depth) ins = inset * (1 - (double)(y - top) / (depth - 1));
        double left = x + ins, right = x + w - ins;
        double sp = spread * (0.45 + 0.55 * v);
        for (int px = (int)(left - sp); px <= (int)(right + sp); px++) {
            // how far the pixel's centre is from the slab ([left, right)):
            // the column just past its right end is outside too (taking it
            // as covered left a thin light line there, over a window)
            double c = px + 0.5;
            double out = c < left ? left - c : (c > right ? c - right : 0);
            if (out == 0 && y < fy) continue;          // the slab covers it
            double e = 1 - out / sp;
            if (e <= 0) continue;
            mix(px, y, 0xFF101828, (int)(105 * v * e * e));
        }
    }
    // 2. The top, in perspective: row r goes from the back (narrow, dimmer)
    //    to the front (full width, brighter, a polished band near the edge)
    for (int r = 0; r < depth; r++) {
        int y = top + r;
        if (y < gfx_cy0 || y >= gfx_cy1 || y < 0 || y >= fb_height) continue;
        double f = depth > 1 ? (double)r / (depth - 1) : 1;           // 0 back, 1 front
        double ins = inset * (1 - f);
        double left = x + ins, right = x + w - ins;
        double rw = right - left;
        // texture row (the slab is already drawn foreshortened, see
        // marble_make): the back first, the face's rows after the top's
        int tv = (int)(f * (th - face - 1));
        if (tv >= th) tv = th - 1;
        // the back in a light shade (the wall and the things on the shelf
        // keep some light from it), easing into full light towards the front
        double back = (1 - f) * (1 - f);
        int light = 256 - (int)(30 * back);
        // polished stone: a soft sheen near the front edge
        double band = f - 0.86;
        if (band < 0) band = -band;
        int gloss = band < 0.12 ? (int)(12 * (1 - band / 0.12)) : 0;
        for (int px = (int)left; px <= (int)right; px++) {
            // antialiased ends
            double cov = 1;
            if (px < left) cov = 1 - (left - px);
            if (px + 1 > right) cov = right - px;
            if (cov <= 0) continue;
            int u = tw / 2 + (int)((px - cx) * (w / rw));
            if (u < 0) u = 0;
            if (u >= tw) u = tw - 1;
            uint32_t c = shade(tex[tv * tw + u], light);
            if (gloss) {
                int r2 = ((c >> 16) & 255) + gloss, g2 = ((c >> 8) & 255) + gloss, b2 = (c & 255) + gloss;
                c = 0xFF000000u | (uint32_t)(r2 > 255 ? 255 : r2) << 16 | (uint32_t)(g2 > 255 ? 255 : g2) << 8 | (uint32_t)(b2 > 255 ? 255 : b2);
            }
            c = frosted(px, y, c);
            if (cov >= 1) put(px, y, c); else mix(px, y, c, (int)(cov * 255));
        }
        // the back edge: a thin line where the top meets the wall
        if (r == 0) for (int px = (int)left; px <= (int)right; px++) mix(px, y, 0xFF9AA8BC, 70);
    }
    // 3. The front face: the same slab going on, in the shade, lighter at
    //    the top (the edge catching the light), darker at the bottom
    for (int r = 0; r < face; r++) {
        int y = top + depth + r;
        int tv = th - face + r;
        if (tv < 0) tv = 0;
        // the top row is the rounded edge catching the light
        int light = r == 0 ? 266 : 236 - (r - 1) * 44 / (face > 2 ? face - 2 : 1);
        for (int px = x; px < x + w; px++) {
            int u = tw / 2 + (px - cx);
            if (u < 0) u = 0;
            if (u >= tw) u = tw - 1;
            put(px, y, frosted(px, y, shade(tex[tv * tw + u], light)));
        }
    }
    // the bottom line of the face, and the first pixel of each end softened
    for (int px = x; px < x + w; px++) mix(px, top + depth + face - 1, 0xFF303848, 55);
    for (int r = 0; r < face; r++) {
        mix(x, top + depth + r, 0xFF606878, 90);
        mix(x + w - 1, top + depth + r, 0xFF606878, 90);
    }
}

// A soft shadow on the top where something stands (an ellipse w wide)
void marble_contact_shadow(int cx, int y, int w, int strength) {
    int hw = w / 2;
    for (int dy = -2; dy <= 3; dy++) {
        for (int dx = -hw - 4; dx <= hw + 4; dx++) {
            double ex = (double)dx / (hw + 4), ey = (double)dy / 3.5;
            double d = ex * ex + ey * ey;
            if (d >= 1) continue;
            mix(cx + dx, y + dy, 0xFF203040, (int)(strength * (1 - d) * (1 - d)));
        }
    }
}

// The app in front: a pool of light on the top around (cx, y), w wide, in
// color
void marble_light(int cx, int y, int w, uint32_t color) {
    int hw = w / 2 + 6;
    for (int dy = -7; dy <= 6; dy++) {
        for (int dx = -hw; dx <= hw; dx++) {
            double ex = (double)dx / hw, ey = (double)dy / 7.0;
            double d = ex * ex + ey * ey;
            if (d >= 1) continue;
            mix(cx + dx, y + dy, color, (int)(110 * (1 - d) * (1 - d)));
        }
    }
}
