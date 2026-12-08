// Third-Millennium Operating System - TanksRT, the drawing
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by tanksrt.c (and on the Mac by the previews). Tanks' drawing
// (tanks_draw.h: the field, the tanks' SVG pictures, the network) plus
// what the arena needs: sixteen tanks with their births and shields, the
// tank chosen with the mouse, the graph of both teams, the teams' lists.

#ifndef TANKSRT_DRAW_H
#define TANKSRT_DRAW_H

#include "tanksrt_sim.h"
#include "tanks_draw.h"

#define RT_RED_INK   0xFFE2402C
#define RT_BLUE_INK  0xFF2F7FE0

// The walls, into the field's background (w x h pixels, the arena scaled):
// blocks of sandstone with a soft shadow down and right, lit from the top
// left, a joint every 40 field pixels or so
static void rt_walls_draw(uint32_t* buf, int w, int h) {
    rt_walls_init();
    td_begin(buf, w, h);
    double s = (double)w / FIELD_W;
    // the shadows first, all of them, so no shadow falls on a wall
    for (int i = 0; i < rt_n_walls; i++) {
        const rt_wall_t* wl = &rt_walls[i];
        int x0 = td_round(wl->x * s), y0 = td_round(wl->y * s);
        int x1 = td_round((wl->x + wl->w) * s), y1 = td_round((wl->y + wl->h) * s);
        int off = td_round(5 * s), soft = td_round(6 * s) + 1;
        for (int y = y0 - soft; y < y1 + off + soft; y++)
            for (int x = x0 - soft; x < x1 + off + soft; x++) {
                // the distance outside the shadow's rectangle, faded over soft
                int dx = x < x0 + off ? x0 + off - x : (x >= x1 + off ? x - x1 - off + 1 : 0);
                int dy = y < y0 + off ? y0 + off - y : (y >= y1 + off ? y - y1 - off + 1 : 0);
                int d = dx > dy ? dx : dy;
                if (d >= soft) continue;
                blend_pixel(x, y, 0xFF2E200E, 130 * (soft - d) / soft);
            }
    }
    for (int i = 0; i < rt_n_walls; i++) {
        const rt_wall_t* wl = &rt_walls[i];
        int x0 = td_round(wl->x * s), y0 = td_round(wl->y * s);
        int x1 = td_round((wl->x + wl->w) * s), y1 = td_round((wl->y + wl->h) * s);
        int bw = x1 - x0, bh = y1 - y0;
        int along = bw >= bh;                       // the joints cross the long side
        int len = along ? bw : bh;
        int blocks = (int)(len / (40 * s) + 0.5);
        if (blocks < 1) blocks = 1;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                int c = rrect_coverage(x, y, x0, y0, bw, bh, 3);
                if (!c) continue;
                uint32_t col = 0xFFAE9466;
                col = td_shade(col, (td_noise(x, y, 4, 7) - 128) / 10 + (int)(td_hash(x, y, 9) & 15) - 8);
                // lit from the top left: a light rim there, a dark one opposite
                int fl = x - x0, ft = y - y0, fr = x1 - 1 - x, fb = y1 - 1 - y;
                if (fl < 2 || ft < 2) col = td_mix(col, 0xFFFFF4DC, fl < 1 || ft < 1 ? 150 : 80);
                else if (fr < 2 || fb < 2) col = td_mix(col, 0xFF5E4A2C, fr < 1 || fb < 1 ? 150 : 80);
                // the joints between the blocks
                int pos = along ? fl : ft;
                for (int j = 1; j < blocks; j++) {
                    int at = len * j / blocks;
                    if (pos == at) col = td_mix(col, 0xFF6E5A3A, 150);
                    else if (pos == at + 1) col = td_mix(col, 0xFFFFF0D0, 90);
                }
                blend_pixel(x, y, col, c);
            }
    }
    td_end();
}

// Everything that moves, over the background already in buf. sel: the
// tank chosen (its network is shown), -1 none
static void rt_scene(const arena_t* a, uint32_t* buf, int w, int h, int style, int sel) {
    td_begin(buf, w, h);
    double s = (double)w / FIELD_W;
    uint32_t ghost = style == FIELD_STEEL ? 0xFFFFFFFF : 0xFF000000;
    // the waiting ones: a scorch where they fell
    for (int i = 0; i < RT_TANKS; i++) {
        const rt_tank_t* k = &a->k[i];
        if (!k->alive && k->wait > RT_RESPAWN / 3)
            td_disc(k->t.x * s, k->t.y * s, TANK_R * 1.4 * s, 0xFF1A1410, 120 * k->wait / RT_RESPAWN);
    }
    // the chosen one: a white ring under it
    if (sel >= 0 && a->k[sel].alive) {
        const tank_t* t = &a->k[sel].t;
        td_ring(t->x * s, t->y * s, (TANK_R + 9) * s, 2.2, 0xFF000000, 70);
        td_ring(t->x * s, t->y * s, (TANK_R + 8) * s, 2.0, 0xFFFFFFFF, 230);
    }
    for (int i = 0; i < RT_TANKS; i++) {
        const rt_tank_t* k = &a->k[i];
        if (!k->alive) continue;
        td_tank(&k->t, k->team, s);
        td_tank_hp(&k->t, k->team, s, ghost);
        // a shield: a faint bubble while it cannot be hit
        if (k->shield) td_ring(k->t.x * s, k->t.y * s, (TANK_R + 4) * s, 1.6, 0xFFFFFFFF, 40 + 100 * k->shield / RT_SHIELD);
        // a birth: a golden ring growing and fading
        if (k->born) {
            double t = 1 - k->born / 40.0;
            td_ring(k->t.x * s, k->t.y * s, (TANK_R + 4 + 26 * t) * s, 3 * s, 0xFFFFD34A, (int)(230 * (1 - t)));
        }
    }
    for (int n = 0; n < a->nb; n++) {
        const bullet_t* b = &a->b[n];
        uint32_t glow = a->k[b->owner].team == TEAM_RED ? 0xFFFF7A50 : 0xFF6FB8FF;
        td_line(b->x * s, b->y * s, (b->x - b->vx * 2.2) * s, (b->y - b->vy * 2.2) * s, glow, 0.55);
        td_disc(b->x * s, b->y * s, 4.2 * s, glow, 90);
        td_disc(b->x * s, b->y * s, 2.2 * s, 0xFFFFFFFF, 255);
    }
    for (int n = 0; n < a->nboom; n++) {
        const boom_t* b = &a->boom[n];
        int life = b->big ? 60 : 24;
        double t = (double)b->age / life;
        double r = (b->big ? 34 : 16) * s * (0.3 + t);
        int al = (int)(220 * (1 - t));
        td_disc(b->x * s, b->y * s, r * 0.7, 0xFFFFB347, al / 2);
        td_disc(b->x * s, b->y * s, r * 0.35, 0xFFFFF4C0, al);
        td_ring(b->x * s, b->y * s, r, 2.5 * s, 0xFFFFFFFF, al);
    }
    td_end();
}

// The tank under the point (px, py) of the field's picture w wide, -1 none
static int rt_tank_at(const arena_t* a, int w, int px, int py) {
    double s = (double)w / FIELD_W;
    double x = px / s, y = py / s;
    int best = -1;
    double bd = (TANK_R + 10.0) * (TANK_R + 10.0);
    for (int i = 0; i < RT_TANKS; i++) {
        const rt_tank_t* k = &a->k[i];
        if (!k->alive) continue;
        double dx = k->t.x - x, dy = k->t.y - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

// The graph: each team's mean fitness (strong) and best (faint) over time
static void rt_graph(const arena_t* a, uint32_t* buf, int w, int h) {
    td_begin(buf, w, h);
    draw_textfield(0, 0, w, h, 0xFFFFFFFF);
    int x0 = 8, y0 = 8, gw = w - 16, gh = h - 16;
    for (int i = 1; i < 4; i++) draw_rect(x0, y0 + gh * i / 4, gw, 1, 0xFFE6EAF0);
    int n = a->n_hist;
    if (n >= 2) {
        double lo = 0, hi = 1;
        int from = n > gw / 2 ? n - gw / 2 : 0;     // at least 2 pixels a point
        for (int t = 0; t < 2; t++)
            for (int i = from; i < n; i++) {
                if (a->hist_best[t][i] > hi) hi = a->hist_best[t][i];
                if (a->hist_mean[t][i] < lo) lo = a->hist_mean[t][i];
            }
        hi += (hi - lo) * 0.08;
        double span = hi - lo;
        int cnt = n - from;
        for (int pass = 0; pass < 4; pass++) {
            int t = pass & 1, mean = pass >= 2;
            const double* v = mean ? a->hist_mean[t] : a->hist_best[t];
            uint32_t col = t ? RT_BLUE_INK : RT_RED_INK;
            double alpha = mean ? 1 : 0.3;
            double px = 0, py = 0;
            for (int i = 0; i < cnt; i++) {
                double x = x0 + (double)gw * i / (cnt - 1);
                double y = y0 + gh - (v[from + i] - lo) / span * gh;
                if (i) {
                    td_line(px, py, x, y, col, alpha);
                    if (mean) td_line(px, py + 1, x, y + 1, col, 0.5);
                }
                px = x; py = y;
            }
            if (mean) td_disc(px, py, 3, col, 255);
        }
    } else {
        const char* t = "The tanks are getting to know each other...";
        draw_prop_string(t, (w - get_prop_string_width(t)) / 2, h / 2 - 8, 0xFF8A8F96);
    }
    td_end();
}

// ---------------------------------------------------------------------------
// A team's list: a row per tank, the best first. Each row: a pie that fills
// while the tank is too young to be judged (the team's colour once it may
// be), its number, a bar of its fitness (grey while young) and the number.
// order[r] gets the tank of row r, for the clicks.
// ---------------------------------------------------------------------------
static void rt_roster(const arena_t* a, int team, uint32_t* buf, int w, int h, int sel, int* order) {
    td_begin(buf, w, h);
    draw_textfield(0, 0, w, h, 0xFFFFFFFF);
    double hi = 1;
    for (int i = 0; i < RT_TANKS; i++) {
        double f = rt_fitness(&a->k[i]);
        if (rt_ready(&a->k[i]) && f > hi) hi = f;
    }
    uint32_t ink = team ? RT_BLUE_INK : RT_RED_INK;
    int* idx = order;
    for (int i = 0; i < RT_TEAM; i++) idx[i] = team * RT_TEAM + i;
    for (int i = 1; i < RT_TEAM; i++) {
        int v = idx[i], j = i;
        while (j > 0 && rt_fitness(&a->k[idx[j - 1]]) < rt_fitness(&a->k[v])) { idx[j] = idx[j - 1]; j--; }
        idx[j] = v;
    }
    int x = 4, rowh = (h - 8) / RT_TEAM, rw = w - 8;
    for (int r = 0; r < RT_TEAM; r++) {
        const rt_tank_t* k = &a->k[idx[r]];
        int yy = 4 + r * rowh;
        if (idx[r] == sel)
            for (int py = yy; py < yy + rowh - 2; py++)
                for (int px = x; px < x + rw; px++) {
                    int c = rrect_coverage(px, py, x, yy, rw, rowh - 2, 6);
                    if (c) blend_pixel(px, py, 0xFF2F7FE0, c * 40 / 255);
                }
        int cy = yy + rowh / 2 - 1;
        double fr = (double)k->age / RT_MIN_AGE;
        if (fr > 1) fr = 1;
        td_disc(x + 12, cy, 7, 0xFFDDE2E8, 255);
        for (int py = -7; py <= 7; py++)
            for (int px = -7; px <= 7; px++) {
                if (px * px + py * py > 36) continue;
                double ang = ai_atan2(px, -py);
                if (ang < 0) ang += 2 * AI_PI;
                if (ang <= fr * 2 * AI_PI) blend_pixel(x + 12 + px, cy + py, fr >= 1 ? ink : 0xFF8A96A6, 255);
            }
        char t[16];
        snprintf(t, sizeof t, "#%d", k->id);
        draw_prop_string_bold(t, x + 26, cy - 8, k->alive ? 0xFF101418 : 0xFF8A8F96);
        int bx = x + 74, bw = rw - 74 - 40, bh = 8;
        if (bw > 8) {
            for (int py = 0; py < bh; py++)
                for (int px = 0; px < bw; px++) {
                    int c = rrect_coverage(bx + px, cy - 4 + py, bx, cy - 4, bw, bh, 4);
                    if (c) blend_pixel(bx + px, cy - 4 + py, 0xFFE3E7EC, c);
                }
            double f = rt_fitness(k);
            int fw = f > 0 ? (int)(bw * f / hi) : 0;
            if (fw > bw) fw = bw;
            if (fw > 2)
                for (int py = 0; py < bh; py++)
                    for (int px = 0; px < fw; px++) {
                        int c = rrect_coverage(bx + px, cy - 4 + py, bx, cy - 4, fw, bh, 4);
                        if (c) blend_pixel(bx + px, cy - 4 + py, rt_ready(k) ? ink : 0xFF9AA6B4, c);
                    }
        }
        snprintf(t, sizeof t, "%.1f", rt_fitness(k));
        draw_prop_string(t, x + rw - 2 - get_prop_string_width(t), cy - 8, 0xFF4A5566);
    }
    td_end();
}

#endif
