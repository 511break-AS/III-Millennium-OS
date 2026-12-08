// Third-Millennium Operating System - Tanks, the drawing
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by tanks.c (and on the Mac by the previews). Everything is drawn
// with gfx.c into the app's own buffers (backbuffer pointed there for a
// moment, as Files does with its grid), then shown with gui_image_free:
//   - the field: a background made once per size (sand, grass or steel),
//     then the tanks, the bullets and the hits over it at every frame;
//   - the graph of the best and mean fitness of every generation;
//   - the network of the red tank, its neurons lit by their values.
// The tanks are SVG drawings (svg.c) made once per angle and size.

#ifndef TANKS_DRAW_H
#define TANKS_DRAW_H

#include "gfx.h"
#include "svg.h"
#include "tanks_sim.h"

#define FIELD_SAND   0
#define FIELD_GRASS  1
#define FIELD_STEEL  2

#define TEAM_RED     0
#define TEAM_BLUE    1

#define ANGLES       72         // a tank drawn every 5 degrees

// ---------------------------------------------------------------------------
// Drawing into a buffer of our own
// ---------------------------------------------------------------------------
static uint32_t* td_save_bb;
static int td_save_w, td_save_h;

static void td_begin(uint32_t* buf, int w, int h) {
    td_save_bb = backbuffer; td_save_w = fb_width; td_save_h = fb_height;
    backbuffer = buf; fb_width = w; fb_height = h;
    gfx_clip_reset();
}

static void td_end(void) {
    backbuffer = td_save_bb; fb_width = td_save_w; fb_height = td_save_h;
    gfx_clip_reset();
}

static int td_round(double v) { return (int)(v < 0 ? v - 0.5 : v + 0.5); }

// A disc at a position between pixels, its edge smoothed over one pixel
static void td_disc(double cx, double cy, double r, uint32_t color, int alpha) {
    int x0 = (int)(cx - r - 1), x1 = (int)(cx + r + 2), y0 = (int)(cy - r - 1), y1 = (int)(cy + r + 2);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            double d = ai_sqrt(dx * dx + dy * dy);
            double c = r + 0.5 - d;
            if (c <= 0) continue;
            if (c > 1) c = 1;
            blend_pixel(x, y, color, (int)(alpha * c));
        }
}

// A ring (for the hits): radius r, thickness t
static void td_ring(double cx, double cy, double r, double t, uint32_t color, int alpha) {
    int x0 = (int)(cx - r - t - 1), x1 = (int)(cx + r + t + 2), y0 = (int)(cy - r - t - 1), y1 = (int)(cy + r + t + 2);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            double d = ai_fabs(ai_sqrt(dx * dx + dy * dy) - r);
            double c = t / 2 + 0.5 - d;
            if (c <= 0) continue;
            if (c > 1) c = 1;
            blend_pixel(x, y, color, (int)(alpha * c));
        }
}

// An antialiased line (Wu), a little thicker with width 2
static void td_plot(int x, int y, uint32_t color, double a) { if (a > 0) blend_pixel(x, y, color, (int)(a * 255 > 255 ? 255 : a * 255)); }

static void td_line(double x0, double y0, double x1, double y1, uint32_t color, double alpha) {
    int steep = ai_fabs(y1 - y0) > ai_fabs(x1 - x0);
    double t;
    if (steep) { t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
    if (x0 > x1) { t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    double dx = x1 - x0, g = dx > 1e-9 ? (y1 - y0) / dx : 0;
    int xs = td_round(x0), xe = td_round(x1);
    double y = y0 + g * (xs - x0);
    for (int x = xs; x <= xe; x++) {
        int yi = (int)y;
        if (y < 0 && y != yi) yi--;
        double f = y - yi;
        if (steep) { td_plot(yi, x, color, (1 - f) * alpha); td_plot(yi + 1, x, color, f * alpha); }
        else       { td_plot(x, yi, color, (1 - f) * alpha); td_plot(x, yi + 1, color, f * alpha); }
        y += g;
    }
}

static uint32_t td_mix(uint32_t a, uint32_t b, int t) {           // t of 255 towards b
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return 0xFF000000u | ((ar + (br - ar) * t / 255) << 16) | ((ag + (bg - ag) * t / 255) << 8) | (ab + (bb - ab) * t / 255);
}

// ---------------------------------------------------------------------------
// The field's background
// ---------------------------------------------------------------------------
static unsigned td_hash(int x, int y, int s) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + (unsigned)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// Value noise, 0..255, cells of `cell` pixels
static int td_noise(int x, int y, int cell, int seed) {
    int cx = x / cell, cy = y / cell;
    int fx = (x % cell) * 256 / cell, fy = (y % cell) * 256 / cell;
    int a = td_hash(cx, cy, seed) & 255, b = td_hash(cx + 1, cy, seed) & 255;
    int c = td_hash(cx, cy + 1, seed) & 255, d = td_hash(cx + 1, cy + 1, seed) & 255;
    // smoothstep weights
    fx = fx * fx * (768 - 2 * fx) / 65536;
    fy = fy * fy * (768 - 2 * fy) / 65536;
    int top = a + (b - a) * fx / 256, bot = c + (d - c) * fx / 256;
    return top + (bot - top) * fy / 256;
}

static uint32_t td_shade(uint32_t c, int delta) {
    int r = ((c >> 16) & 255) + delta, g = ((c >> 8) & 255) + delta, b = (c & 255) + delta;
    r = r < 0 ? 0 : (r > 255 ? 255 : r);
    g = g < 0 ? 0 : (g > 255 ? 255 : g);
    b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

// The field at w x h pixels (the arena scaled to it), in buf
static void td_field_background(uint32_t* buf, int w, int h, int style) {
    double s = (double)w / FIELD_W;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t c;
            int n1 = td_noise(x, y, 24, 1), n2 = td_noise(x, y, 5, 2), n3 = td_hash(x, y, 3) & 31;
            if (style == FIELD_GRASS) {
                // mown in bands, like a pitch
                int band = (int)(x / (40 * s)) & 1;
                c = band ? 0xFF6FB04E : 0xFF64A446;
                c = td_shade(c, (n1 - 128) / 10 + (n2 - 128) / 14 + n3 / 3 - 5);
            } else if (style == FIELD_STEEL) {
                c = 0xFF1E2A36;
                c = td_shade(c, (n1 - 128) / 24 + n3 / 8);
                double fx = x / s, fy = y / s;
                int gx = (int)fx % 20, gy = (int)fy % 20;
                int major = ((int)fx % 100 == 0) || ((int)fy % 100 == 0);
                if (gx == 0 || gy == 0) c = td_mix(c, major ? 0xFF4F7396 : 0xFF33495E, major ? 200 : 140);
            } else {
                c = 0xFFD8C298;
                c = td_shade(c, (n1 - 128) / 8 + (n2 - 128) / 12 + n3 / 2 - 8);
                // a few darker patches of packed sand
                int p = td_noise(x, y, 70, 4);
                if (p > 170) c = td_shade(c, -(p - 170) / 4);
            }
            // a soft vignette towards the edges
            int ex = x < w - 1 - x ? x : w - 1 - x, ey = y < h - 1 - y ? y : h - 1 - y;
            int e = ex < ey ? ex : ey;
            if (e < 24) c = td_shade(c, -(24 - e) * (style == FIELD_STEEL ? 1 : 2) / 2);
            buf[y * w + x] = c;
        }
    }
    // the field is sunk into the window: a dark rim, shadow along the top
    td_begin(buf, w, h);
    for (int x = 0; x < w; x++) {
        blend_pixel(x, 0, 0xFF000000, 140);
        blend_pixel(x, 1, 0xFF000000, 70);
        blend_pixel(x, 2, 0xFF000000, 35);
        blend_pixel(x, 3, 0xFF000000, 15);
        blend_pixel(x, h - 1, 0xFFFFFFFF, 120);
    }
    for (int y = 0; y < h; y++) {
        blend_pixel(0, y, 0xFF000000, 120);
        blend_pixel(1, y, 0xFF000000, 40);
        blend_pixel(w - 1, y, 0xFF000000, 80);
    }
    td_end();
}

// ---------------------------------------------------------------------------
// The tanks: SVG drawings, one per angle and team, made when first needed
// ---------------------------------------------------------------------------
typedef struct {
    int size;                  // pixels (square)
    uint32_t* px[2][ANGLES];
} sprites_t;

static sprites_t td_spr;

static void td_sprites_forget(void) {
    for (int t = 0; t < 2; t++)
        for (int a = 0; a < ANGLES; a++) { free(td_spr.px[t][a]); td_spr.px[t][a] = 0; }
    td_spr.size = 0;
}

static const char* td_tank_svg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 40' width='40' height='40'>"
    "<defs>"
    "<linearGradient id='h' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='%s'/><stop offset='0.45' stop-color='%s'/><stop offset='1' stop-color='%s'/></linearGradient>"
    "<radialGradient id='t' cx='0.38' cy='0.32' r='0.75'>"
    "<stop offset='0' stop-color='%s'/><stop offset='1' stop-color='%s'/></radialGradient>"
    "<linearGradient id='b' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#c9ced6'/><stop offset='0.5' stop-color='#7d8592'/><stop offset='1' stop-color='#3d434c'/></linearGradient>"
    "<linearGradient id='k' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#5a616c'/><stop offset='1' stop-color='#22262c'/></linearGradient>"
    "<filter id='s' x='-0.3' y='-0.3' width='1.6' height='1.6'><feGaussianBlur stdDeviation='1.3'/></filter>"
    "</defs>"
    "<g transform='translate(1.2 1.8) rotate(%d 20 20)' filter='url(#s)' opacity='0.45'>"
    "<rect x='6' y='6.5' width='28' height='27' rx='4' fill='#000'/></g>"
    "<g transform='rotate(%d 20 20)'>"
    "<rect x='6' y='6.5' width='28' height='7' rx='2.6' fill='url(#k)'/>"
    "<rect x='6' y='26.5' width='28' height='7' rx='2.6' fill='url(#k)'/>"
    "<path d='M9.5 7v6M13 7v6M16.5 7v6M20 7v6M23.5 7v6M27 7v6M30.5 7v6"
    "M9.5 27v6M13 27v6M16.5 27v6M20 27v6M23.5 27v6M27 27v6M30.5 27v6' stroke='#80868f' stroke-width='0.9'/>"
    "<rect x='8' y='10.5' width='24' height='19' rx='4' fill='url(#h)' stroke='%s' stroke-width='0.9'/>"
    "<rect x='10' y='11.6' width='20' height='6.5' rx='3' fill='#ffffff' opacity='0.38'/>"
    "<rect x='20' y='18.3' width='18.5' height='3.4' rx='1.1' fill='url(#b)' stroke='#2a2e34' stroke-width='0.6'/>"
    "<circle cx='19' cy='20' r='6.4' fill='url(#t)' stroke='%s' stroke-width='0.9'/>"
    "</g>"
    "<ellipse cx='17.6' cy='17.8' rx='3' ry='2' fill='#ffffff' opacity='0.55'/>"
    "</svg>";

static const char* td_colors[2][6] = {
    // light, middle, dark, turret light, turret dark, edge
    { "#ff9a86", "#e2402c", "#8e160c", "#ffb6a4", "#b3261a", "#5e0d06" },
    { "#9cc8ff", "#2f7fe0", "#0f3c80", "#b9d8ff", "#1f5fb8", "#0a2652" },
};

static uint32_t* td_sprite(int team, int ai_) {
    if (td_spr.px[team][ai_]) return td_spr.px[team][ai_];
    int n = td_spr.size;
    uint32_t* p = malloc(n * n * 4);
    if (!p) return 0;
    memset(p, 0, n * n * 4);
    static char svg[4096];
    const char** c = td_colors[team];
    int deg = ai_ * (360 / ANGLES);
    snprintf(svg, sizeof svg, td_tank_svg, c[0], c[1], c[2], c[3], c[4], deg, deg, c[5], c[5]);
    svg_render(svg, (unsigned int*)p, n, n);
    td_spr.px[team][ai_] = p;
    return p;
}

// The tank's picture over the field at (cx, cy) in pixels
static void td_tank(const tank_t* t, int team, double scale) {
    int n = (int)(40 * scale * 1.1 + 0.5);    // the hull about as wide as TANK_R says
    if (n < 16) n = 16;
    if (n != td_spr.size) { td_sprites_forget(); td_spr.size = n; }
    double deg = t->a * 180 / AI_PI;
    int k = td_round(deg / (360.0 / ANGLES));
    k = ((k % ANGLES) + ANGLES) % ANGLES;
    uint32_t* p = td_sprite(team, k);
    if (!p) return;
    int x0 = td_round(t->x * scale) - n / 2, y0 = td_round(t->y * scale) - n / 2;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t c = p[y * n + x];
            int a = c >> 24;
            if (a) blend_pixel(x0 + x, y0 + y, c | 0xFF000000u, a);
        }
    // the muzzle flash
    if (t->flash) {
        double r = (TANK_R + 12) * scale;
        double fx = t->x * scale + ai_cos(t->a) * r, fy = t->y * scale + ai_sin(t->a) * r;
        td_disc(fx, fy, 5.5 * scale * t->flash / 5, 0xFFFFE9A0, 150);
        td_disc(fx, fy, 2.8 * scale * t->flash / 5, 0xFFFFFFFF, 230);
    }
}

// Hit points: small pips under the tank
static void td_tank_hp(const tank_t* t, int team, double scale, uint32_t ink) {
    double cx = t->x * scale, cy = t->y * scale + (TANK_R + 10) * scale;
    double step = 7 * scale;
    double x = cx - step * (TANK_HP - 1) / 2;
    for (int i = 0; i < TANK_HP; i++, x += step) {
        td_disc(x, cy, 2.6 * scale + 0.4, 0xFF000000, 70);
        td_disc(x, cy, 2.2 * scale, i < t->hp ? (team == TEAM_RED ? 0xFFFF5A44 : 0xFF4A9CFF) : ink, i < t->hp ? 255 : 90);
    }
}

// Everything that moves, over the background already in buf
static void td_scene(const match_t* m, uint32_t* buf, int w, int h, int style) {
    td_begin(buf, w, h);
    double s = (double)w / FIELD_W;
    uint32_t ghost = style == FIELD_STEEL ? 0xFFFFFFFF : 0xFF000000;
    for (int i = 0; i < 2; i++) {
        const tank_t* t = &m->t[i];
        if (t->hp <= 0) {
            // a wreck: dark scorch where it stood
            td_disc(t->x * s, t->y * s, TANK_R * 1.4 * s, 0xFF1A1410, 120);
        }
        td_tank(t, i, s);
        td_tank_hp(t, i, s, ghost);
    }
    for (int k = 0; k < m->nb; k++) {
        const bullet_t* b = &m->b[k];
        uint32_t glow = b->owner == TEAM_RED ? 0xFFFF7A50 : 0xFF6FB8FF;
        // a short trail, then the bright core
        td_line(b->x * s, b->y * s, (b->x - b->vx * 2.2) * s, (b->y - b->vy * 2.2) * s, glow, 0.55);
        td_disc(b->x * s, b->y * s, 4.2 * s, glow, 90);
        td_disc(b->x * s, b->y * s, 2.2 * s, 0xFFFFFFFF, 255);
    }
    for (int k = 0; k < m->nboom; k++) {
        const boom_t* b = &m->boom[k];
        int life = b->big ? 60 : 24;
        double t = (double)b->age / life;
        double r = (b->big ? 34 : 16) * s * (0.3 + t);
        int a = (int)(220 * (1 - t));
        td_disc(b->x * s, b->y * s, r * 0.7, 0xFFFFB347, a / 2);
        td_disc(b->x * s, b->y * s, r * 0.35, 0xFFFFF4C0, a);
        td_ring(b->x * s, b->y * s, r, 2.5 * s, 0xFFFFFFFF, a);
    }
    td_end();
}

// ---------------------------------------------------------------------------
// The graph: best (blue) and mean (grey) fitness of every generation
// ---------------------------------------------------------------------------
static void td_graph(const trainer_t* tr, uint32_t* buf, int w, int h) {
    td_begin(buf, w, h);
    draw_textfield(0, 0, w, h, 0xFFFFFFFF);
    int x0 = 8, y0 = 8, gw = w - 16, gh = h - 16;
    for (int i = 1; i < 4; i++) draw_rect(x0, y0 + gh * i / 4, gw, 1, 0xFFE6EAF0);
    int n = tr->n_hist;
    if (n >= 1) {
        double lo = 0, hi = 1;
        for (int i = 0; i < n; i++) {
            if (tr->best_hist[i] > hi) hi = tr->best_hist[i];
            if (tr->mean_hist[i] < lo) lo = tr->mean_hist[i];
        }
        hi += (hi - lo) * 0.08;
        double span = hi - lo;
        int from = n > gw / 2 ? n - gw / 2 : 0;     // at least 2 pixels per generation
        int cnt = n - from;
        for (int pass = 0; pass < 2; pass++) {
            const double* v = pass ? tr->best_hist : tr->mean_hist;
            uint32_t col = pass ? 0xFF2A6FD6 : 0xFF9AA3AE;
            double px = 0, py = 0;
            for (int i = 0; i < cnt; i++) {
                double x = x0 + (cnt > 1 ? (double)gw * i / (cnt - 1) : gw / 2);
                double y = y0 + gh - (v[from + i] - lo) / span * gh;
                if (i) {
                    td_line(px, py, x, y, col, 1);
                    if (pass) td_line(px, py + 1, x, y + 1, col, 0.6);
                }
                px = x; py = y;
            }
            if (pass) td_disc(px, py, 3, col, 255);
        }
    } else {
        const char* t = "The first generation is playing...";
        draw_prop_string(t, (w - get_prop_string_width(t)) / 2, h / 2 - 8, 0xFF8A8F96);
    }
    td_end();
}

// ---------------------------------------------------------------------------
// The network of a genome, its neurons lit by their last values
// ---------------------------------------------------------------------------
static const char* td_input_names[TK_INPUTS] = {
    "Enemy left", "Enemy ahead", "Enemy far", "Aimed side", "Aimed at me",
    "Bullet side", "Bullet ahead", "Bullet near", "Wall ahead", "Wall left",
    "Wall right", "Loaded", "Enemy loaded", "Bullet on me", "Wall behind",
};
static const char* td_output_names[TK_OUTPUTS] = { "Turn", "Move", "Fire" };
// The inputs' names td_brain writes: TanksRT points these at its own
static const char** td_names = td_input_names;
static int td_names_n = TK_INPUTS;
static int td_pad = 14;                 // room above and below the neurons
static const char** td_out_names = td_output_names;   // and the outputs' (the ecosystem's)
static int td_out_n = TK_OUTPUTS;

static void td_brain(const ai_genome_t* g, const ai_nnet_t* net, uint32_t* buf, int w, int h, int labels) {
    td_begin(buf, w, h);
    draw_textfield(0, 0, w, h, 0xFFFFFFFF);
    if (!g) { td_end(); return; }
    int n = g->n_nodes;
    double* x = malloc(n * sizeof(double));
    double* y = malloc(n * sizeof(double));
    int* depth = malloc(n * sizeof(int));
    if (!x || !y || !depth) { free(x); free(y); free(depth); td_end(); return; }
    // depth: the longest way from the inputs (relaxed n times: no loops)
    for (int i = 0; i < n; i++) depth[i] = 0;
    for (int pass = 0; pass < n; pass++) {
        int changed = 0;
        for (int c = 0; c < g->n_conns; c++) {
            if (!g->conns[c].enabled) continue;
            int a = -1, b = -1;
            for (int i = 0; i < n; i++) {
                if (g->nodes[i].id == g->conns[c].in) a = i;
                if (g->nodes[i].id == g->conns[c].out) b = i;
            }
            if (a < 0 || b < 0 || g->nodes[b].type == AI_NODE_OUTPUT) continue;
            if (depth[b] < depth[a] + 1 && depth[a] + 1 < n) { depth[b] = depth[a] + 1; changed = 1; }
        }
        if (!changed) break;
    }
    int maxd = 1;
    for (int i = 0; i < n; i++) if (g->nodes[i].type == AI_NODE_HIDDEN && depth[i] + 1 > maxd) maxd = depth[i] + 1;
    int left = labels ? 96 : 16, right = labels ? 52 : 16;
    int top = td_pad, bottom = h - td_pad;
    int ni = g->inputs + 1;                         // with the bias
    int per_col[64] = {0}, at_col[64] = {0};
    for (int i = 0; i < n; i++) {
        int t = g->nodes[i].type;
        if (t == AI_NODE_HIDDEN) { int d = depth[i] < 63 ? depth[i] : 63; per_col[d]++; }
    }
    for (int i = 0; i < n; i++) {
        int t = g->nodes[i].type;
        if (t == AI_NODE_INPUT || t == AI_NODE_BIAS) {
            x[i] = left;
            y[i] = top + (double)(bottom - top) * i / (ni - 1);
        } else if (t == AI_NODE_OUTPUT) {
            int o = i - ni;
            x[i] = w - right;
            y[i] = top + (double)(bottom - top) * (o + 1) / (g->outputs + 1);
        } else {
            int d = depth[i] < 63 ? depth[i] : 63;
            x[i] = left + (double)(w - right - left) * d / maxd;
            y[i] = top + (double)(bottom - top) * (at_col[d] + 1) / (per_col[d] + 1);
            at_col[d]++;
        }
    }
    // the connections: blue positive, red negative, stronger is darker
    for (int c = 0; c < g->n_conns; c++) {
        const ai_conn_gene_t* cg = &g->conns[c];
        if (!cg->enabled) continue;
        int a = -1, b = -1;
        for (int i = 0; i < n; i++) {
            if (g->nodes[i].id == cg->in) a = i;
            if (g->nodes[i].id == cg->out) b = i;
        }
        if (a < 0 || b < 0) continue;
        double s = ai_fabs(cg->weight) / 3;
        if (s > 1) s = 1;
        uint32_t col = cg->weight >= 0 ? 0xFF2A6FD6 : 0xFFD8432F;
        td_line(x[a], y[a], x[b], y[b], col, 0.15 + 0.6 * s);
        if (s > 0.6) td_line(x[a], y[a] + 1, x[b], y[b] + 1, col, 0.4 * s);
    }
    // the neurons
    for (int i = 0; i < n; i++) {
        double v = net && i < net->n ? net->value[i] : 0;
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        int t = g->nodes[i].type;
        uint32_t lit = v >= 0 ? td_mix(0xFFFFFFFF, 0xFF2F8FFF, (int)(v * 255)) : td_mix(0xFFFFFFFF, 0xFFFF5A3C, (int)(-v * 255));
        if (t == AI_NODE_BIAS) lit = 0xFFD8DCE2;
        double r = t == AI_NODE_HIDDEN ? 4.2 : 4.8;
        td_disc(x[i], y[i] + 1, r + 1.2, 0xFF000000, 50);
        td_disc(x[i], y[i], r + 1, 0xFF505A66, 255);
        td_disc(x[i], y[i], r, lit, 255);
        td_disc(x[i] - 1.2, y[i] - 1.4, r * 0.4, 0xFFFFFFFF, 150);
        if (labels && t == AI_NODE_INPUT && i < td_names_n) {
            const char* s = td_names[i];
            draw_prop_string(s, (int)x[i] - 9 - get_prop_string_width(s), (int)y[i] - 8, 0xFF4A5566);
        }
        if (labels && t == AI_NODE_BIAS) draw_prop_string("Bias", (int)x[i] - 9 - get_prop_string_width("Bias"), (int)y[i] - 8, 0xFF8A8F96);
        if (labels && t == AI_NODE_OUTPUT && i - ni < td_out_n) draw_prop_string_bold(td_out_names[i - ni], (int)x[i] + 9, (int)y[i] - 8, 0xFF101418);
    }
    free(x); free(y); free(depth);
    td_end();
}

#endif
