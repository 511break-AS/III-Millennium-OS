// Third-Millennium Operating System - Meadow, the drawing
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by the app (and on the Mac by the previews). Tanks' drawing
// helpers (tanks_draw.h: discs, rings, lines, noise, the network) plus:
//   - the meadow: two textures made once per size, dry ground and lush
//     grass, mixed pixel by pixel by how much grass each place holds (the
//     cells' amounts smoothed between their middles);
//   - the animals: SVG drawings made once per angle and size;
//   - what happens: a hunt, a birth, an animal starved;
//   - the graph of the populations and the grass.

#ifndef MEADOW_DRAW_H
#define MEADOW_DRAW_H

#include "meadow_sim.h"
#include "tanks_draw.h"

#define ECO_PREY_INK  0xFFE8D9B0      // the grazers' colour in the graph and lists
#define ECO_PREY_LINE 0xFFB08A3C
#define ECO_HUNT_INK  0xFF4A4F5A
#define ECO_GRASS_INK 0xFF5DA03C
#define SCREEN_COLS   4096           // the widest meadow drawn

// ---------------------------------------------------------------------------
// The meadow
// ---------------------------------------------------------------------------
static uint32_t* em_dry = 0;          // bare ground, w x h
static uint32_t* em_lush = 0;         // grass at its fullest
static int em_w = 0, em_h = 0;

static void eco_textures(int w, int h) {
    if (em_w == w && em_h == h && em_dry) return;
    free(em_dry); free(em_lush);
    em_dry = malloc(w * h * 4);
    em_lush = malloc(w * h * 4);
    if (!em_dry || !em_lush) { free(em_dry); free(em_lush); em_dry = em_lush = 0; return; }
    em_w = w; em_h = h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int n1 = td_noise(x, y, 22, 11), n2 = td_noise(x, y, 5, 12), n3 = td_hash(x, y, 13) & 31;
            // dry: packed earth with a few pebbles
            uint32_t d = td_shade(0xFFB8A27A, (n1 - 128) / 9 + (n2 - 128) / 12 + n3 / 3 - 6);
            if ((td_hash(x / 3, y / 3, 14) & 511) == 0) d = td_shade(d, 28);
            // lush: grass in blades (streaks) of several greens
            int blade = td_noise(x * 3, y, 4, 15);
            uint32_t g = td_mix(0xFF4E9334, 0xFF79B84A, blade);
            g = td_shade(g, (n1 - 128) / 7 + (n2 - 128) / 10 + n3 / 2 - 10);
            if ((td_hash(x, y, 16) & 255) < 6) g = td_shade(g, 30);          // a lit tip
            int ex = x < w - 1 - x ? x : w - 1 - x, ey = y < h - 1 - y ? y : h - 1 - y;
            int e = ex < ey ? ex : ey;
            if (e < 20) { d = td_shade(d, -(20 - e)); g = td_shade(g, -(20 - e)); }
            em_dry[y * w + x] = d;
            em_lush[y * w + x] = g;
        }
}

// The meadow as the grass is now, into buf (w x h): every pixel mixes the
// two textures by the grass there over the most a cell can hold
static void eco_meadow(const eco_t* e, uint32_t* buf, int w, int h) {
    eco_textures(w, h);
    if (!em_dry) return;
    // the grass at each cell's middle, 0..256
    static int lv[ECO_GW * ECO_GH];
    for (int c = 0; c < ECO_GW * ECO_GH; c++) {
        int v = (int)(e->grass[c] * 300);               // 0.85 of grass looks full
        lv[c] = v > 256 ? 256 : v;
    }
    // for each column and row: the two cells around it and the weight of
    // the second (0..255), measured between the cells' middles
    static int cx0[SCREEN_COLS], cx1[SCREEN_COLS], cwx[SCREEN_COLS];
    if (w > SCREEN_COLS) w = SCREEN_COLS;
    for (int x = 0; x < w; x++) {
        double f = (x + 0.5) * FIELD_W / w / ECO_CELL - 0.5;
        if (f < 0) f = 0;
        int a = (int)f;
        if (a >= ECO_GW - 1) { cx0[x] = cx1[x] = ECO_GW - 1; cwx[x] = 0; continue; }
        cx0[x] = a; cx1[x] = a + 1; cwx[x] = (int)((f - a) * 255);
    }
    for (int y = 0; y < h; y++) {
        double f = (y + 0.5) * FIELD_H / h / ECO_CELL - 0.5;
        if (f < 0) f = 0;
        int gy0 = (int)f, gy1 = gy0 + 1, wy = (int)((f - gy0) * 255);
        if (gy0 >= ECO_GH - 1) { gy0 = gy1 = ECO_GH - 1; wy = 0; }
        const int* r0 = lv + gy0 * ECO_GW;
        const int* r1 = lv + gy1 * ECO_GW;
        uint32_t* out = buf + y * w;
        const uint32_t* dr = em_dry + y * w;
        const uint32_t* lu = em_lush + y * w;
        for (int x = 0; x < w; x++) {
            int gx0 = cx0[x], gx1 = cx1[x], wx = cwx[x];
            int top = r0[gx0] + (((r0[gx1] - r0[gx0]) * wx) >> 8);
            int bot = r1[gx0] + (((r1[gx1] - r1[gx0]) * wx) >> 8);
            int t = top + (((bot - top) * wy) >> 8);
            // a little noise at the border between dry and green: ragged
            t += (int)(td_hash(x >> 1, y >> 1, 17) & 31) - 16;
            t = t < 0 ? 0 : (t > 256 ? 256 : t);
            uint32_t a = dr[x], b = lu[x];
            int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
            int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
            out[x] = 0xFF000000u | ((ar + (((br - ar) * t) >> 8)) << 16) | ((ag + (((bg - ag) * t) >> 8)) << 8) | (ab + (((bb - ab) * t) >> 8));
        }
    }
    // sunk into the window, as Tanks' field
    td_begin(buf, w, h);
    for (int x = 0; x < w; x++) {
        blend_pixel(x, 0, 0xFF000000, 140);
        blend_pixel(x, 1, 0xFF000000, 70);
        blend_pixel(x, 2, 0xFF000000, 35);
        blend_pixel(x, h - 1, 0xFFFFFFFF, 120);
    }
    for (int y = 0; y < h; y++) {
        blend_pixel(0, y, 0xFF000000, 120);
        blend_pixel(w - 1, y, 0xFF000000, 80);
    }
    td_end();
}

// ---------------------------------------------------------------------------
// The animals: drawn facing right in a 40 x 40 box, then turned
// ---------------------------------------------------------------------------
static const char* eco_prey_svg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 40' width='40' height='40'>"
    "<defs>"
    "<radialGradient id='w' cx='0.4' cy='0.35' r='0.8'>"
    "<stop offset='0' stop-color='#fffaf0'/><stop offset='0.6' stop-color='#efe2c4'/><stop offset='1' stop-color='#b9a57e'/></radialGradient>"
    "<radialGradient id='f' cx='0.35' cy='0.35' r='0.8'>"
    "<stop offset='0' stop-color='#6d5a48'/><stop offset='1' stop-color='#2e241c'/></radialGradient>"
    "<filter id='s' x='-0.3' y='-0.3' width='1.6' height='1.6'><feGaussianBlur stdDeviation='1.2'/></filter>"
    "</defs>"
    "<g transform='translate(1 1.6) rotate(%d 20 20)' filter='url(#s)' opacity='0.4'>"
    "<ellipse cx='18' cy='20' rx='11' ry='8.5' fill='#000'/></g>"
    "<g transform='rotate(%d 20 20)'>"
    "<ellipse cx='29.5' cy='15.8' rx='2.6' ry='1.3' fill='#3a2e24' transform='rotate(-35 29.5 15.8)'/>"
    "<ellipse cx='29.5' cy='24.2' rx='2.6' ry='1.3' fill='#3a2e24' transform='rotate(35 29.5 24.2)'/>"
    "<g fill='url(#w)' stroke='#a8946c' stroke-width='0.6'>"
    "<circle cx='11' cy='16' r='4.6'/><circle cx='11' cy='24' r='4.6'/>"
    "<circle cx='17' cy='13.6' r='4.8'/><circle cx='17' cy='26.4' r='4.8'/>"
    "<circle cx='23' cy='15' r='4.4'/><circle cx='23' cy='25' r='4.4'/>"
    "<ellipse cx='17.5' cy='20' rx='10' ry='7.6' stroke='none'/></g>"
    "<ellipse cx='30.5' cy='20' rx='5' ry='3.8' fill='url(#f)'/>"
    "<circle cx='32' cy='18.3' r='0.7' fill='#fff' opacity='0.8'/>"
    "<circle cx='32' cy='21.7' r='0.7' fill='#fff' opacity='0.8'/>"
    "</g>"
    "<ellipse cx='17' cy='18' rx='3.5' ry='2.4' fill='#ffffff' opacity='0.45'/>"
    "</svg>";

static const char* eco_hunt_svg =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 40 40' width='40' height='40'>"
    "<defs>"
    "<linearGradient id='b' x1='0' y1='0' x2='0' y2='1'>"
    "<stop offset='0' stop-color='#8c93a0'/><stop offset='0.5' stop-color='#4c525e'/><stop offset='1' stop-color='#262a32'/></linearGradient>"
    "<linearGradient id='t' x1='0' y1='0' x2='1' y2='0'>"
    "<stop offset='0' stop-color='#e8e4dc'/><stop offset='0.35' stop-color='#3a3f48'/><stop offset='1' stop-color='#4c525e'/></linearGradient>"
    "<filter id='s' x='-0.3' y='-0.3' width='1.6' height='1.6'><feGaussianBlur stdDeviation='1.2'/></filter>"
    "</defs>"
    "<g transform='translate(1 1.6) rotate(%d 20 20)' filter='url(#s)' opacity='0.45'>"
    "<ellipse cx='18' cy='20' rx='14' ry='6' fill='#000'/></g>"
    "<g transform='rotate(%d 20 20)'>"
    "<path d='M8 20 C5 17.5 2.5 18 1 20 C2.5 22 5 22.5 8 20Z' fill='url(#t)' stroke='#20242a' stroke-width='0.5'/>"
    "<ellipse cx='17' cy='20' rx='10.5' ry='5.6' fill='url(#b)' stroke='#20242a' stroke-width='0.6'/>"
    "<path d='M9 20 L24 20' stroke='#1c1f25' stroke-width='2.2' stroke-linecap='round' opacity='0.55'/>"
    "<path d='M26 15.2 L29.5 12.4 L30 17Z' fill='#3a3f48' stroke='#1c1f25' stroke-width='0.5'/>"
    "<path d='M26 24.8 L29.5 27.6 L30 23Z' fill='#3a3f48' stroke='#1c1f25' stroke-width='0.5'/>"
    "<path d='M24.5 16 C29 15.5 33 17.5 37.5 20 C33 22.5 29 24.5 24.5 24Z' fill='url(#b)' stroke='#1c1f25' stroke-width='0.6'/>"
    "<path d='M33 18.6 C35 19.2 36.5 19.6 37.5 20 C36.5 20.4 35 20.8 33 21.4Z' fill='#d9d4ca'/>"
    "<circle cx='31' cy='18' r='0.8' fill='#ffc23a'/><circle cx='31' cy='22' r='0.8' fill='#ffc23a'/>"
    "</g>"
    "</svg>";

typedef struct { int size; uint32_t* px[ANGLES]; } eco_spr_t;
static eco_spr_t eco_spr[2];

static void eco_sprites_forget(void) {
    for (int t = 0; t < 2; t++) {
        for (int a = 0; a < ANGLES; a++) { free(eco_spr[t].px[a]); eco_spr[t].px[a] = 0; }
        eco_spr[t].size = 0;
    }
}

static uint32_t* eco_sprite(int kind, int k) {
    eco_spr_t* sp = &eco_spr[kind];
    if (sp->px[k]) return sp->px[k];
    int n = sp->size;
    uint32_t* p = malloc(n * n * 4);
    if (!p) return 0;
    memset(p, 0, n * n * 4);
    static char svg[4096];
    int deg = k * (360 / ANGLES);
    snprintf(svg, sizeof svg, kind == ECO_PREY ? eco_prey_svg : eco_hunt_svg, deg, deg);
    svg_render(svg, (unsigned int*)p, n, n);
    sp->px[k] = p;
    return p;
}

static void eco_animal(const animal_t* k, double s, int alpha) {
    int kind = k->kind;
    // the drawings' bodies are about 9 (grazer) and 10 (hunter) units of 40 across the radius
    int n = (int)(40 * s * (kind == ECO_PREY ? ECO_PREY_R / 9.0 : ECO_HUNT_R / 10.5) * 1.15 + 0.5);
    if (n < 10) n = 10;
    if (n != eco_spr[kind].size) {
        for (int a = 0; a < ANGLES; a++) { free(eco_spr[kind].px[a]); eco_spr[kind].px[a] = 0; }
        eco_spr[kind].size = n;
    }
    double deg = k->b.a * 180 / AI_PI;
    int ai_ = td_round(deg / (360.0 / ANGLES));
    ai_ = ((ai_ % ANGLES) + ANGLES) % ANGLES;
    uint32_t* p = eco_sprite(kind, ai_);
    if (!p) return;
    // a little step up and down while it walks
    double bob = ai_sin(k->b.walk * 0.6) * 0.5 * k->b.speed;
    int x0 = td_round(k->b.x * s) - n / 2, y0 = td_round(k->b.y * s + bob) - n / 2;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t c = p[y * n + x];
            int a = c >> 24;
            if (a) blend_pixel(x0 + x, y0 + y, c | 0xFF000000u, a * alpha / 255);
        }
}

// Everything that lives, over the meadow already in buf. sel: the animal
// chosen (its network is shown), -1 none
static void eco_scene(const eco_t* e, uint32_t* buf, int w, int h, int sel) {
    td_begin(buf, w, h);
    double s = (double)w / FIELD_W;
    // what happened: under the animals
    for (int n = 0; n < e->nev; n++) {
        const eco_event_t* v = &e->ev[n];
        double t = v->age / 50.0;
        if (v->kind == EV_CATCH) {
            // a puff of wool
            for (int j = 0; j < 7; j++) {
                double a = j * 0.9 + v->x * 0.01, r = (4 + 14 * t) * s;
                td_disc(v->x * s + ai_cos(a) * r, v->y * s + ai_sin(a) * r, (2.6 - 1.4 * t) * s, 0xFFFFF8E8, (int)(220 * (1 - t)));
            }
            td_disc(v->x * s, v->y * s, 5 * s, 0xFF8A2A1A, (int)(90 * (1 - t)));
        } else if (v->kind == EV_BIRTH) {
            td_ring(v->x * s, v->y * s, (5 + 16 * t) * s, 2 * s, 0xFFFFF1A8, (int)(200 * (1 - t)));
        } else {
            td_disc(v->x * s, v->y * s, 8 * s, 0xFF3A2E22, (int)(110 * (1 - t)));
        }
    }
    if (sel >= 0 && e->an[sel].alive) {
        const body_t* b = &e->an[sel].b;
        double r = (e->an[sel].kind == ECO_PREY ? ECO_PREY_R : ECO_HUNT_R) + 8;
        td_ring(b->x * s, b->y * s, (r + 1) * s, 2.2, 0xFF000000, 70);
        td_ring(b->x * s, b->y * s, r * s, 2.0, 0xFFFFFFFF, 230);
    }
    // grazers first, hunters over them
    for (int t = 0; t < 2; t++)
        for (int i = eco_first[t]; i < eco_first[t] + eco_max[t]; i++) {
            const animal_t* k = &e->an[i];
            if (!k->alive) continue;
            eco_animal(k, s, 255);
            if (k->born) {                     // a new mind: a golden ring
                double q = 1 - k->born / 40.0;
                double r = (t == ECO_PREY ? ECO_PREY_R : ECO_HUNT_R) + 3 + 14 * q;
                td_ring(k->b.x * s, k->b.y * s, r * s, 2.2 * s, 0xFFFFD34A, (int)(230 * (1 - q)));
            }
            if (k->b.digest)                   // a full hunter: a sleepy dot
                td_disc(k->b.x * s, (k->b.y - ECO_HUNT_R - 5) * s, 1.6 * s + 0.6, 0xFFFFFFFF, 170 * k->b.digest / ECO_DIGEST);
        }
    td_end();
}

// The animal under a point of the meadow's picture (w wide), -1 none
static int eco_animal_at(const eco_t* e, int w, int px, int py) {
    double s = (double)w / FIELD_W;
    double x = px / s, y = py / s;
    int best = -1;
    double bd = 18.0 * 18.0;
    for (int i = 0; i < ECO_SLOTS; i++) {
        const animal_t* k = &e->an[i];
        if (!k->alive) continue;
        double dx = k->b.x - x, dy = k->b.y - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

// ---------------------------------------------------------------------------
// The graph: grazers and hunters alive (their own scales, the most each
// kind can be), and the grass as a green area behind
// ---------------------------------------------------------------------------
static void eco_graph(const eco_t* e, uint32_t* buf, int w, int h) {
    td_begin(buf, w, h);
    draw_textfield(0, 0, w, h, 0xFFFFFFFF);
    int x0 = 8, y0 = 8, gw = w - 16, gh = h - 16;
    for (int i = 1; i < 4; i++) draw_rect(x0, y0 + gh * i / 4, gw, 1, 0xFFE6EAF0);
    int n = e->n_hist;
    if (n >= 2) {
        int from = n > gw / 2 ? n - gw / 2 : 0;
        int cnt = n - from;
        // the grass: a soft area
        for (int i = 0; i < cnt - 1; i++) {
            int xa = x0 + gw * i / (cnt - 1), xb = x0 + gw * (i + 1) / (cnt - 1);
            for (int x = xa; x < xb; x++) {
                double f = (double)(x - xa) / (xb - xa);
                double g = e->h_grass[from + i] + (e->h_grass[from + i + 1] - e->h_grass[from + i]) * f;
                int top = y0 + gh - (int)(g / 0.6 * gh);
                if (top < y0) top = y0;
                for (int y = top; y < y0 + gh; y++) blend_pixel(x, y, ECO_GRASS_INK, 46);
                blend_pixel(x, top, ECO_GRASS_INK, 150);
            }
        }
        for (int t = 0; t < 2; t++) {
            const float* v = e->h_count[t];
            uint32_t col = t ? ECO_HUNT_INK : ECO_PREY_LINE;
            double px = 0, py = 0;
            for (int i = 0; i < cnt; i++) {
                double x = x0 + (double)gw * i / (cnt - 1);
                double y = y0 + gh - v[from + i] / eco_max[t] * gh;
                if (i) { td_line(px, py, x, y, col, 1); td_line(px, py + 1, x, y + 1, col, 0.5); }
                px = x; py = y;
            }
            td_disc(px, py, 3, col, 255);
        }
    } else {
        const char* t = "The meadow is waking up...";
        draw_prop_string(t, (w - get_prop_string_width(t)) / 2, h / 2 - 8, 0xFF8A8F96);
    }
    td_end();
}

#endif
