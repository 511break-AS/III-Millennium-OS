// Third-Millennium Operating System - TanksRT, the arena (no drawing)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by tanksrt.c, and on the Mac by a small program that runs the
// arena without a window. Sixteen tanks on one field, eight red and eight
// blue, each team a population of its own evolving with rtNEAT (libai,
// ai_rtneat_replace): no generations and no hidden training. Everybody
// fights all the time; a destroyed tank comes back after a moment with
// the same network; every RT_REPLACE steps the worst tank of each team
// that has lived at least RT_MIN_AGE steps is removed and a child of the
// team's better ones takes its place. The tanks and their weapons are
// Tanks' (tanks_sim.h), on a bigger field with a few walls on it
// (05-12-2026: on the open field the bullets flew everywhere and fighting
// was only firing first; walls give cover to hide, flank and ambush).

#ifndef TANKSRT_SIM_H
#define TANKSRT_SIM_H

#define FIELD_W      840
#define FIELD_H      520
#include "tanks_sim.h"

#define RT_TEAM        8          // tanks per team
#define RT_TANKS       16
#define RT_INPUTS      20
#define RT_MAX_BULLETS 64
#define RT_MAX_BOOMS   48
#ifndef RT_MIN_AGE
#define RT_MIN_AGE     2400       // steps (40 s) before a tank may be replaced (with 20 s the
                                  // points are too noisy: tested on the Mac, it stops improving)
#define RT_REPLACE     600        // steps between two births in a team (half the team
                                  // is always too young to be judged, as the paper suggests)
#endif
#define RT_RESPAWN     120        // steps a destroyed tank waits
#define RT_SHIELD      60         // steps a tank just (re)born cannot be hit
#define RT_HIST_EVERY  600        // steps between two points of the graph
#define RT_DIAG        990.0      // the field's diagonal, about

typedef struct {
    tank_t t;
    int team;                  // TEAM_RED 0, TEAM_BLUE 1
    ai_nnet_t* brain;          // NULL: the hand-written driver (tests)
    int alive, wait;           // wait: steps until it comes back
    int shield;                // steps it cannot be hit
    int age;                   // steps since it was born, alive or not
    double score;              // its points so far
    int hits, taken, kills, deaths;
    int born;                  // steps of the birth glow left
    int id;                    // a number of its own, from 1, for the window
} rt_tank_t;

typedef struct {
    ai_neat_t* team[2];        // the two populations (genome i drives k[team*8+i])
    rt_tank_t k[RT_TANKS];
    bullet_t b[RT_MAX_BULLETS];   // owner: the tank's index
    int nb;
    boom_t boom[RT_MAX_BOOMS];
    int nboom;
    unsigned step;
    int evolve;                // 0: nobody is replaced (tests)
    int births[2], kills[2];
    int next_id;
    double best[2];            // the best fitness ever seen in each team
    // the graph: each team's mean and best fitness every RT_HIST_EVERY steps
    double* hist_mean[2];
    double* hist_best[2];
    int n_hist, cap_hist;
} arena_t;

// ---------------------------------------------------------------------------
// The walls: rectangles on the field (field pixels). The list holds half
// of them, the other half is the same turned round the field's middle, so
// both teams find the same field (the middle one is its own twin).
// Tanks cannot cross them, bullets stop on them, the wall sensors and
// "Enemy hidden" see them.
// ---------------------------------------------------------------------------
typedef struct { double x, y, w, h; } rt_wall_t;

static const rt_wall_t rt_half_walls[] = {
    { 412, 205, 16, 110 },      // the middle (its own twin)
    { 300,  90, 90,  16 },
    { 318, 330, 16, 100 },
    { 210, 200, 16, 120 },      // cover in front of each team's side
    { 110,  70, 70,  16 },
};
#define RT_HALF_WALLS ((int)(sizeof rt_half_walls / sizeof rt_half_walls[0]))
static rt_wall_t rt_walls[2 * RT_HALF_WALLS];
static int rt_n_walls = 0;

static void rt_walls_init(void) {
    if (rt_n_walls) return;
    for (int i = 0; i < RT_HALF_WALLS; i++) {
        rt_wall_t w = rt_half_walls[i];
        rt_walls[rt_n_walls++] = w;
        rt_wall_t m = { FIELD_W - w.x - w.w, FIELD_H - w.y - w.h, w.w, w.h };
        if (m.x != w.x || m.y != w.y) rt_walls[rt_n_walls++] = m;
    }
}

// The distance from (x, y) along (dx, dy) (length 1) to the first wall or
// the field's edge
static double rt_ray(double x, double y, double dx, double dy) {
    double d = tk_ray(x, y, dx, dy);
    for (int i = 0; i < rt_n_walls; i++) {
        const rt_wall_t* w = &rt_walls[i];
        // the slabs: the stretch of the ray inside the wall's columns, then rows
        double t0 = 0, t1 = d;
        if (ai_fabs(dx) < 1e-9) { if (x < w->x || x > w->x + w->w) continue; }
        else {
            double a = (w->x - x) / dx, b = (w->x + w->w - x) / dx;
            if (a > b) { double c = a; a = b; b = c; }
            if (a > t0) t0 = a;
            if (b < t1) t1 = b;
        }
        if (ai_fabs(dy) < 1e-9) { if (y < w->y || y > w->y + w->h) continue; }
        else {
            double a = (w->y - y) / dy, b = (w->y + w->h - y) / dy;
            if (a > b) { double c = a; a = b; b = c; }
            if (a > t0) t0 = a;
            if (b < t1) t1 = b;
        }
        if (t0 <= t1 && t0 < d) d = t0;
    }
    return d;
}

// 1 if a wall stands between (x0, y0) and (x1, y1)
static int rt_blocked(double x0, double y0, double x1, double y1) {
    double dx = x1 - x0, dy = y1 - y0, d = ai_sqrt(dx * dx + dy * dy);
    if (d < 1e-9) return 0;
    for (int i = 0; i < rt_n_walls; i++) {
        const rt_wall_t* w = &rt_walls[i];
        // quick: both ends on one side of the wall
        if ((x0 < w->x && x1 < w->x) || (x0 > w->x + w->w && x1 > w->x + w->w)) continue;
        if ((y0 < w->y && y1 < w->y) || (y0 > w->y + w->h && y1 > w->y + w->h)) continue;
        double t0 = 0, t1 = 1;
        if (ai_fabs(dx) > 1e-9) {
            double a = (w->x - x0) / dx, b = (w->x + w->w - x0) / dx;
            if (a > b) { double c = a; a = b; b = c; }
            if (a > t0) t0 = a;
            if (b < t1) t1 = b;
        }
        if (ai_fabs(dy) > 1e-9) {
            double a = (w->y - y0) / dy, b = (w->y + w->h - y0) / dy;
            if (a > b) { double c = a; a = b; b = c; }
            if (a > t0) t0 = a;
            if (b < t1) t1 = b;
        }
        if (t0 <= t1) return 1;
    }
    return 0;
}

// How far (x, y) is from wall i's nearest point, and that point
static double rt_wall_dist(int i, double x, double y, double* nx, double* ny) {
    const rt_wall_t* w = &rt_walls[i];
    *nx = tk_clamp(x, w->x, w->x + w->w);
    *ny = tk_clamp(y, w->y, w->y + w->h);
    double dx = x - *nx, dy = y - *ny;
    return ai_sqrt(dx * dx + dy * dy);
}

// A tank pushed out of every wall it overlaps (1 if it touched one)
static int rt_push_out(tank_t* t) {
    int hit = 0;
    for (int i = 0; i < rt_n_walls; i++) {
        const rt_wall_t* w = &rt_walls[i];
        if (t->x < w->x - TANK_R || t->x > w->x + w->w + TANK_R ||
            t->y < w->y - TANK_R || t->y > w->y + w->h + TANK_R) continue;
        double nx, ny, d = rt_wall_dist(i, t->x, t->y, &nx, &ny);
        if (d >= TANK_R) continue;
        hit = 1;
        if (d > 1e-6) {
            t->x = nx + (t->x - nx) / d * TANK_R;
            t->y = ny + (t->y - ny) / d * TANK_R;
        } else {
            // the middle inside the wall: out by the nearest side
            double l = t->x - w->x, r = w->x + w->w - t->x, u = t->y - w->y, b = w->y + w->h - t->y;
            double m = l < r ? l : r, m2 = u < b ? u : b;
            if (m < m2) t->x = l < r ? w->x - TANK_R : w->x + w->w + TANK_R;
            else t->y = u < b ? w->y - TANK_R : w->y + w->h + TANK_R;
        }
    }
    t->x = tk_clamp(t->x, TANK_R, FIELD_W - TANK_R);
    t->y = tk_clamp(t->y, TANK_R, FIELD_H - TANK_R);
    return hit;
}

static const char* rt_input_names[RT_INPUTS] = {
    "Enemy left", "Enemy ahead", "Enemy far", "Aimed side", "Aimed at me",
    "Bullet side", "Bullet ahead", "Bullet near", "Bullet on me",
    "Wall ahead", "Wall left", "Wall right", "Wall behind",
    "Loaded", "Enemy loaded", "Ally left", "Ally ahead", "Ally near",
    "Enemies near", "Enemy hidden",
};

// A tank's fitness: points per 10 seconds of its life
static double rt_fitness(const rt_tank_t* k) {
    return k->age > 0 ? k->score * 600.0 / k->age : 0;
}

static int rt_ready(const rt_tank_t* k) { return k->age >= RT_MIN_AGE; }

// Somewhere in its team's third of the field, facing anywhere
static void rt_spawn(arena_t* a, rt_tank_t* k) {
    tank_t* t = &k->t;
    double third = FIELD_W / 3.0;
    // not on a wall, nor pressed against one
    for (int tries = 0; tries < 50; tries++) {
        t->x = (k->team ? 2 * third : 0) + ai_rand_range(TANK_R + 20, third - 20);
        t->y = ai_rand_range(TANK_R + 20, FIELD_H - TANK_R - 20);
        int ok = 1;
        for (int i = 0; i < rt_n_walls && ok; i++) {
            double nx, ny;
            ok = rt_wall_dist(i, t->x, t->y, &nx, &ny) > TANK_R + 8;
        }
        if (ok) break;
    }
    t->a = ai_rand_range(-AI_PI, AI_PI);
    t->ca = ai_cos(t->a);
    t->sa = ai_sin(t->a);
    t->hp = TANK_HP;
    t->reload = RELOAD / 2;
    t->flash = 0;
    k->alive = 1;
    k->wait = 0;
    k->shield = RT_SHIELD;
    (void)a;
}

// Tank i gets the network of its genome, a clean record and a new place
static int rt_birth(arena_t* a, int i) {
    rt_tank_t* k = &a->k[i];
    ai_nnet_free(k->brain);
    k->brain = 0;
    ai_neat_t* p = a->team[k->team];
    if (p) {
        k->brain = ai_genome_net(p->genomes[i % RT_TEAM]);
        if (!k->brain) return 0;
    }
    k->age = 0;
    k->score = 0;
    k->hits = k->taken = k->kills = k->deaths = 0;
    k->born = 40;
    k->id = ++a->next_id;
    memset(&k->t, 0, sizeof k->t);
    rt_spawn(a, k);
    return 1;
}

static ai_neat_t* rt_population(void) {
    ai_neat_config_t c;
    ai_neat_defaults(&c, RT_INPUTS, TK_OUTPUTS, RT_TEAM);
    c.hidden_act = AI_TANH;
    c.output_act = AI_TANH;
    c.p_add_conn = 0.10;
    c.p_add_node = 0.05;
    c.target_species = 3;
    c.survival = 0.5;
    return ai_neat_new(&c);
}

static void rt_arena_free(arena_t* a) {
    for (int i = 0; i < RT_TANKS; i++) ai_nnet_free(a->k[i].brain);
    for (int t = 0; t < 2; t++) {
        ai_neat_free(a->team[t]);
        free(a->hist_mean[t]);
        free(a->hist_best[t]);
    }
    memset(a, 0, sizeof *a);
}

// A new arena. bots: bit 0 red, bit 1 blue driven by the hand-written
// driver instead of a population (the tests on the Mac)
static int rt_arena_init(arena_t* a, int bots) {
    memset(a, 0, sizeof *a);
    rt_walls_init();
    a->evolve = 1;
    for (int t = 0; t < 2; t++) {
        a->best[t] = -1e300;
        if (bots & (1 << t)) continue;
        a->team[t] = rt_population();
        if (!a->team[t]) { rt_arena_free(a); return 0; }
    }
    for (int i = 0; i < RT_TANKS; i++) {
        a->k[i].team = i / RT_TEAM;
        if (!rt_birth(a, i)) { rt_arena_free(a); return 0; }
    }
    return 1;
}

// A team's genome in the arena replaced by a given one (a loaded champion):
// it takes the place of the team's worst tank
static int rt_put_genome(arena_t* a, int team, const ai_genome_t* g) {
    ai_neat_t* p = a->team[team];
    if (!p) return -1;
    int w = -1;
    for (int i = 0; i < RT_TEAM; i++) {
        double f = rt_fitness(&a->k[team * RT_TEAM + i]);
        if (w < 0 || f < rt_fitness(&a->k[team * RT_TEAM + w])) w = i;
    }
    ai_genome_t* c = ai_genome_copy(g);
    if (!c) return -1;
    c->species = -1;                    // placed in a species at the next birth
    c->fitness = 0;
    ai_genome_free(p->genomes[w]);
    p->genomes[w] = c;
    if (!rt_birth(a, team * RT_TEAM + w)) return -1;
    return team * RT_TEAM + w;
}

// The nearest living tank of the other team (or of this one: ally), -1 none
static int rt_nearest(const arena_t* a, int i, int ally, double* dist) {
    const rt_tank_t* me = &a->k[i];
    int best = -1;
    double bd = 1e18;
    for (int j = 0; j < RT_TANKS; j++) {
        const rt_tank_t* o = &a->k[j];
        if (j == i || !o->alive || (o->team == me->team) != ally) continue;
        double dx = o->t.x - me->t.x, dy = o->t.y - me->t.y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = j; }
    }
    *dist = best >= 0 ? ai_sqrt(bd) : 0;
    return best;
}

// What tank i sees, every number in about [-1, 1]
static void rt_senses(const arena_t* a, int i, double* in) {
    const rt_tank_t* mk = &a->k[i];
    const tank_t* me = &mk->t;
    for (int n = 0; n < RT_INPUTS; n++) in[n] = 0;
    double dist;
    int e = rt_nearest(a, i, 0, &dist);
    if (e >= 0) {
        const tank_t* en = &a->k[e].t;
        double dx = en->x - me->x, dy = en->y - me->y;
        tk_rel(me->ca, me->sa, dx, dy, dist, &in[0], &in[1]);
        in[2] = dist / RT_DIAG;
        tk_rel(en->ca, en->sa, -dx, -dy, dist, &in[3], &in[4]);
        in[14] = en->reload ? 1 - (double)en->reload / RELOAD : 1;
        in[19] = rt_blocked(me->x, me->y, en->x, en->y);     // behind a wall?
    } else in[2] = 1;
    // the nearest enemy bullet coming closer
    double best = 220;
    for (int k = 0; k < a->nb; k++) {
        const bullet_t* b = &a->b[k];
        if (a->k[b->owner].team == mk->team) continue;
        double bx = b->x - me->x, by = b->y - me->y;
        if (bx * b->vx + by * b->vy >= 0) continue;               // going away
        if (ai_fabs(bx) > best || ai_fabs(by) > best) continue;
        double d = ai_sqrt(bx * bx + by * by);
        if (d < best) {
            best = d;
            tk_rel(me->ca, me->sa, bx, by, d, &in[5], &in[6]);
            in[7] = 1 - d / 220;
            double miss = ai_fabs(bx * b->vy - by * b->vx) / BULLET_SPEED;
            in[8] = miss < 3 * TANK_R ? 1 - miss / (3 * TANK_R) : 0;
        }
    }
    // the walls (the field's edge and the walls on it)
    double f = rt_ray(me->x, me->y, me->ca, me->sa) - TANK_R;
    double l = rt_ray(me->x, me->y, me->sa, -me->ca) - TANK_R;
    double r = rt_ray(me->x, me->y, -me->sa, me->ca) - TANK_R;
    double bk = rt_ray(me->x, me->y, -me->ca, -me->sa) - TANK_R;
    in[9] = f < 150 ? 1 - f / 150 : 0;
    in[10] = l < 150 ? 1 - l / 150 : 0;
    in[11] = r < 150 ? 1 - r / 150 : 0;
    in[12] = bk < 150 ? 1 - bk / 150 : 0;
    in[13] = me->reload ? 1 - (double)me->reload / RELOAD : 1;
    // the nearest ally
    int al = rt_nearest(a, i, 1, &dist);
    if (al >= 0) {
        const tank_t* o = &a->k[al].t;
        tk_rel(me->ca, me->sa, o->x - me->x, o->y - me->y, dist, &in[15], &in[16]);
        in[17] = dist < 200 ? 1 - dist / 200 : 0;
    }
    // how many enemies within 300 pixels (a quarter each)
    int cnt = 0;
    for (int j = 0; j < RT_TANKS; j++) {
        const rt_tank_t* o = &a->k[j];
        if (!o->alive || o->team == mk->team) continue;
        double dx = o->t.x - me->x, dy = o->t.y - me->y;
        if (dx * dx + dy * dy < 300.0 * 300.0) cnt++;
    }
    in[18] = cnt >= 4 ? 1 : cnt / 4.0;
}

// The hand-written driver (tests): towards the nearest enemy, fire when aimed
static const double* rt_bot(const double* in, double* o) {
    double s = in[0], c = in[1];
    o[0] = s > 0.05 ? 1 : (s < -0.05 ? -1 : s * 20);
    o[1] = in[2] > 0.25 ? 0.6 : -0.4;
    if (in[9] > 0.6) o[1] = -0.5;
    o[2] = (c > 0.99 && in[19] < 0.5) ? 1 : -1;
    return o;
}

static void rt_boom(arena_t* a, double x, double y, int big) {
    if (a->nboom == RT_MAX_BOOMS) { memmove(a->boom, a->boom + 1, (RT_MAX_BOOMS - 1) * sizeof(boom_t)); a->nboom--; }
    boom_t* b = &a->boom[a->nboom++];
    b->x = x; b->y = y; b->age = 0; b->big = big;
}

static void rt_hist_add(arena_t* a) {
    if (a->n_hist == a->cap_hist) {
        int c = a->cap_hist ? a->cap_hist * 2 : 128;
        for (int t = 0; t < 2; t++) {
            double* m = realloc(a->hist_mean[t], c * sizeof(double));
            if (m) a->hist_mean[t] = m;
            double* b = realloc(a->hist_best[t], c * sizeof(double));
            if (b) a->hist_best[t] = b;
            if (!m || !b) return;
        }
        a->cap_hist = c;
    }
    for (int t = 0; t < 2; t++) {
        double sum = 0, best = -1e300;
        int n = 0;
        for (int i = t * RT_TEAM; i < (t + 1) * RT_TEAM; i++) {
            if (!rt_ready(&a->k[i])) continue;
            double f = rt_fitness(&a->k[i]);
            sum += f; n++;
            if (f > best) best = f;
        }
        a->hist_mean[t][a->n_hist] = n ? sum / n : 0;
        a->hist_best[t][a->n_hist] = n ? best : 0;
    }
    a->n_hist++;
}

// A birth in a team: the worst tank old enough makes room for a child.
// Returns the tank's index, or -1
static int rt_replace(arena_t* a, int team) {
    ai_neat_t* p = a->team[team];
    if (!p) return -1;
    char ready[RT_TEAM];
    for (int i = 0; i < RT_TEAM; i++) {
        rt_tank_t* k = &a->k[team * RT_TEAM + i];
        ready[i] = rt_ready(k);
        p->genomes[i]->fitness = rt_fitness(k);
    }
    int w = ai_rtneat_replace(p, ready);
    if (p->best && p->best_fitness > a->best[team]) a->best[team] = p->best_fitness;
    if (w < 0) return -1;
    if (!rt_birth(a, team * RT_TEAM + w)) return -1;
    a->births[team]++;
    return team * RT_TEAM + w;
}

// One step: every network decides, then everything moves
static void rt_step(arena_t* a) {
    double in[RT_INPUTS];
    for (int i = 0; i < RT_TANKS; i++) {
        rt_tank_t* k = &a->k[i];
        k->age++;
        if (k->born) k->born--;
        if (!k->alive) {
            if (--k->wait <= 0) rt_spawn(a, k);
            continue;
        }
        if (k->shield) k->shield--;
        tank_t* t = &k->t;
        rt_senses(a, i, in);
        double bot[TK_OUTPUTS];
        const double* o = k->brain ? ai_nnet_run(k->brain, in) : rt_bot(in, bot);
        t->turn = tk_clamp(o[0], -1, 1);
        t->move = tk_clamp(o[1], -1, 1);
        if (o[2] > 0 && !t->reload && a->nb < RT_MAX_BULLETS) {
            double c = t->ca, s = t->sa;
            double mx = t->x + c * (TANK_R + 6), my = t->y + s * (TANK_R + 6);
            // a barrel pressed against another tank cannot fire
            int blocked = 0;
            for (int j = 0; j < RT_TANKS && !blocked; j++) {
                const rt_tank_t* o2 = &a->k[j];
                if (j == i || !o2->alive) continue;
                double ox = mx - o2->t.x, oy = my - o2->t.y;
                blocked = ox * ox + oy * oy < (double)TANK_R * TANK_R;
            }
            if (!blocked) blocked = rt_blocked(t->x, t->y, mx, my);   // nor one in a wall
            if (!blocked) {
                bullet_t* b = &a->b[a->nb++];
                b->x = mx; b->y = my;
                b->vx = c * BULLET_SPEED;
                b->vy = s * BULLET_SPEED;
                b->owner = i;
            }
            t->reload = RELOAD;
            t->flash = 5;
            t->shots++;
            // how well aimed at the nearest enemy: a little, to start them
            double d;
            int e = rt_nearest(a, i, 0, &d);
            if (e >= 0 && !rt_blocked(t->x, t->y, a->k[e].t.x, a->k[e].t.y)) {
                double sn, cs;
                tk_rel(c, s, a->k[e].t.x - t->x, a->k[e].t.y - t->y, d, &sn, &cs);
                double err = ai_fabs(ai_atan2(sn, cs));
                if (err < 0.5) k->score += 0.25 * (err < 0.15 ? 1 : (0.5 - err) / 0.35);
            }
        }
    }
    for (int i = 0; i < RT_TANKS; i++) {
        rt_tank_t* k = &a->k[i];
        if (!k->alive) continue;
        tank_t* t = &k->t;
        if (t->reload) t->reload--;
        if (t->flash) t->flash--;
        if (t->turn != 0) {
            t->a = tk_wrap(t->a + t->turn * TURN_RATE);
            t->ca = ai_cos(t->a);
            t->sa = ai_sin(t->a);
        }
        double v = t->move > 0 ? t->move * SPEED_FWD : t->move * SPEED_BACK;
        t->x = tk_clamp(t->x + t->ca * v, TANK_R, FIELD_W - TANK_R);
        t->y = tk_clamp(t->y + t->sa * v, TANK_R, FIELD_H - TANK_R);
        rt_push_out(t);
        t->track += ai_fabs(v) + ai_fabs(t->turn) * 0.8;
    }
    // the tanks push each other apart; touching costs a little
    for (int i = 0; i < RT_TANKS; i++) {
        rt_tank_t* ka = &a->k[i];
        if (!ka->alive) continue;
        for (int j = i + 1; j < RT_TANKS; j++) {
            rt_tank_t* kb = &a->k[j];
            if (!kb->alive) continue;
            tank_t* p = &ka->t; tank_t* q = &kb->t;
            double dx = q->x - p->x, dy = q->y - p->y, d2 = dx * dx + dy * dy;
            if (d2 < 4.0 * TANK_R * TANK_R && d2 > 1e-9) {
                ka->score -= 0.01;
                kb->score -= 0.01;
                double d = ai_sqrt(d2), push = (2 * TANK_R - d) / 2;
                dx /= d; dy /= d;
                p->x = tk_clamp(p->x - dx * push, TANK_R, FIELD_W - TANK_R);
                p->y = tk_clamp(p->y - dy * push, TANK_R, FIELD_H - TANK_R);
                q->x = tk_clamp(q->x + dx * push, TANK_R, FIELD_W - TANK_R);
                q->y = tk_clamp(q->y + dy * push, TANK_R, FIELD_H - TANK_R);
                rt_push_out(p);             // not pushed into a wall
                rt_push_out(q);
            }
        }
    }
    // the bullets: they hit only the other team (they pass over allies)
    for (int n = 0; n < a->nb; ) {
        bullet_t* b = &a->b[n];
        double ox = b->x, oy = b->y;
        b->x += b->vx; b->y += b->vy;
        int gone = b->x < 0 || b->y < 0 || b->x > FIELD_W || b->y > FIELD_H;
        // a wall stops it: the whole step's path is checked, or a bullet
        // could jump over a wall's corner
        if (!gone && rt_blocked(ox, oy, b->x, b->y)) {
            double d = rt_ray(ox, oy, b->vx / BULLET_SPEED, b->vy / BULLET_SPEED);
            rt_boom(a, ox + b->vx / BULLET_SPEED * d, oy + b->vy / BULLET_SPEED * d, 0);
            gone = 1;
        }
        rt_tank_t* shooter = &a->k[b->owner];
        for (int j = 0; j < RT_TANKS && !gone; j++) {
            rt_tank_t* tk = &a->k[j];
            if (!tk->alive || tk->team == shooter->team) continue;
            double dx = b->x - tk->t.x, dy = b->y - tk->t.y;
            if (dx * dx + dy * dy >= (double)TANK_R * TANK_R) continue;
            gone = 1;
            if (tk->shield) { rt_boom(a, b->x, b->y, 0); break; }
            tk->t.hp--;
            tk->taken++;
            tk->score -= 4;
            shooter->hits++;
            shooter->score += 10;
            int dead = tk->t.hp <= 0;
            rt_boom(a, b->x, b->y, dead);
            if (dead) {
                tk->alive = 0;
                tk->wait = RT_RESPAWN;
                tk->deaths++;
                shooter->kills++;
                shooter->score += 5;
                a->kills[shooter->team]++;
                // its bullets in flight go on: they were fired
            }
        }
        if (gone) a->b[n] = a->b[--a->nb]; else n++;
    }
    for (int n = 0; n < a->nboom; ) {
        if (++a->boom[n].age > (a->boom[n].big ? 60 : 24)) {
            memmove(a->boom + n, a->boom + n + 1, (a->nboom - n - 1) * sizeof(boom_t));
            a->nboom--;
        } else n++;
    }
    a->step++;
    // the births: each team in turn, half a period apart
    if (a->evolve) {
        if (a->step % RT_REPLACE == 0) rt_replace(a, 0);
        if (a->step % RT_REPLACE == RT_REPLACE / 2) rt_replace(a, 1);
    }
    if (a->step % RT_HIST_EVERY == 0) rt_hist_add(a);
}

#endif
