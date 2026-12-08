// Third-Millennium Operating System - Meadow, the ecosystem (no drawing)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by the app, and on the Mac by a small program that runs it
// without a window. A meadow where grass grows, grazers eat it and hunters
// eat the grazers. Each kind is a population of its own evolving with
// rtNEAT (libai, ai_rtneat_replace), as in TanksRT: every few seconds the
// worst mind of each kind that has been judged long enough makes room for
// a child of the better ones.
//
// The numbers, instead, are the ecology's: every animal has energy, spent
// to live and to run; grazers get it from the grass, hunters from the
// grazers. An animal that runs out of it dies. A well fed animal gives
// birth, and its young takes an empty place of its kind. So the grazers
// grow while the grass is plenty, the hunters follow them, the grass is
// eaten bare, the grazers starve, and the hunters with them: the
// populations rise and fall in turns (Lotka and Volterra's cycles).
//
// Places (slots): ECO_PREY_MAX grazers and ECO_HUNT_MAX hunters, each with
// its genome. A place is alive or empty; rtNEAT changes its genome either
// way (a new mind in the same body, or in the next one born there).

#ifndef MEADOW_SIM_H
#define MEADOW_SIM_H

#define FIELD_W      900
#define FIELD_H      560
#include "tanks_sim.h"            // tk_rel, tk_clamp, tk_wrap, tk_ray

// the grass: a grid of cells, each with how much grass it holds (0..its
// fertility)
#define ECO_CELL       20
#define ECO_GW         (FIELD_W / ECO_CELL)     // 45
#define ECO_GH         (FIELD_H / ECO_CELL)     // 28
#define ECO_GROW_EVERY 10         // steps between two growths of the grass

#define ECO_PREY       0          // the kinds
#define ECO_HUNT       1
#define ECO_PREY_MAX   60
#define ECO_HUNT_MAX   16
#define ECO_SLOTS      (ECO_PREY_MAX + ECO_HUNT_MAX)

#define ECO_PREY_IN    15
#define ECO_HUNT_IN    13
#define ECO_OUTPUTS    2          // turn, speed

#define ECO_PREY_R     7.0        // body radius, field pixels
#define ECO_HUNT_R     9.0

#ifndef ECO_MIN_AGE
#define ECO_MIN_AGE    900        // steps (15 s) a genome must have lived before it is judged
#define ECO_REPLACE    300        // steps between two new minds of a kind
#endif
#ifndef ECO_BITE
#define ECO_BITE       0.002      // grass a grazer eats a step, standing
#define ECO_EAT_EFF    0.4        // the energy it gets from a bite of grass, per bite
#define ECO_MEAL       0.35       // energy a hunter gets from a grazer
#define ECO_LIVE_P     0.00015    // energy a step: living (grazer, hunter)
#define ECO_LIVE_H     0.00030
#define ECO_RUN_P      0.00040    // and more at top speed (times speed squared)
#define ECO_RUN_H      0.00080
#define ECO_DIGEST     360        // steps a hunter rests after a meal
#define ECO_HERD_R     30.0       // a grazer with 2 friends this close is safe
#define ECO_GROW       0.0004     // grass growth where there is some (logistic)
#define ECO_GROW_BARE  0.00004    // and from bare ground
#endif
#define ECO_HIST_EVERY 300        // steps between two points of the graph
#define ECO_MAX_EVENTS 48

typedef struct {
    double x, y, a, ca, sa;
    double speed;              // 0..1 of its kind's top speed (the last order)
    double turn;
    double energy;             // 0..1
    double walk;               // how far the legs have gone, for the drawing
    int digest;                // a hunter after a meal: steps of rest left
} body_t;

typedef struct {
    int kind;                  // ECO_PREY, ECO_HUNT
    int alive;
    body_t b;
    ai_nnet_t* brain;          // NULL: the hand-written driver (tests)
    // the genome's record, since it took this place
    int age;                   // steps, alive or not
    int lived;                 // steps alive
    double score;
    int eaten, children, deaths;
    int id;                    // a number of its own for the window
    int born;                  // steps of the "new mind" glow left
    int fresh;                 // steps of the "just born" glow left
} animal_t;

// something to show for a moment: a hunt (a puff), a birth (a ring)
typedef struct { double x, y; int age, kind; } eco_event_t;
#define EV_CATCH  0
#define EV_BIRTH  1
#define EV_STARVE 2

typedef struct {
    ai_neat_t* pop[2];         // the two populations (genome i: place i of its kind)
    animal_t an[ECO_SLOTS];    // grazers first, then hunters
    float grass[ECO_GW * ECO_GH];
    float fert[ECO_GW * ECO_GH];   // each cell's most grass
    eco_event_t ev[ECO_MAX_EVENTS];
    int nev;
    unsigned step;
    int evolve;                // 0: no new minds (tests)
    int minds[2];              // new minds so far, per kind
    int births[2], deaths[2], catches, immigrants[2];
    int next_id;
    int grass_gen;             // changes when the grass changes (the drawing)
    double best[2];
    // the graph: how many of each are alive, how much grass, mean fitness
    float* h_count[2];
    float* h_grass;
    float* h_fit[2];
    int n_hist, cap_hist;
} eco_t;

static const char* eco_prey_names[ECO_PREY_IN] = {
    "Hunter left", "Hunter ahead", "Hunter near", "Hunters near",
    "Grass here", "Grass ahead", "Grass left", "Grass right",
    "Friend left", "Friend ahead", "Friend near",
    "Energy", "Wall ahead", "Wall side", "In a herd",
};
static const char* eco_hunt_names[ECO_HUNT_IN] = {
    "Prey left", "Prey ahead", "Prey near", "Prey fleeing", "Preys near",
    "Hunter left", "Hunter ahead", "Hunter near",
    "Energy", "Wall ahead", "Wall side", "Full", "Prey alone",
};
static const char* eco_out_names[ECO_OUTPUTS] = { "Turn", "Speed" };

// each kind's body: top speed, turning, costs
static const double eco_top[2]   = { 2.2, 2.3 };
static const double eco_turn[2]  = { 0.12, 0.075 };
static const double eco_live[2]  = { ECO_LIVE_P, ECO_LIVE_H };   // energy a step, standing
static const double eco_run[2]   = { ECO_RUN_P, ECO_RUN_H };   // more at top speed (times speed^2)
static const double eco_birth[2] = { 0.85, 0.95 };
static const double eco_child[2] = { 0.40, 0.50 };         // energy a birth costs (the young gets it)         // energy that gives birth
static const int    eco_max[2]   = { ECO_PREY_MAX, ECO_HUNT_MAX };
static const int    eco_first[2] = { 0, ECO_PREY_MAX };    // where each kind's places start
static const int    eco_floor[2] = { 6, 2 };               // fewer: some come from outside

// Judged only on the time it has lived: a mind waiting in an empty place
// for a body has done nothing, good or bad
static int eco_ready(const animal_t* k) { return k->lived >= ECO_MIN_AGE; }

// A genome's fitness: points per 10 seconds of life
static double eco_fitness(const animal_t* k) {
    return k->lived > 0 ? k->score * 600.0 / k->lived : 0;
}

// The empty place of a kind whose mind has lived least (new minds are
// tried first), -1 if every place is taken
static int eco_empty_place(const eco_t* e, int kind) {
    int f0 = eco_first[kind], n = eco_max[kind], best = -1;
    int start = (int)(ai_rand() % n);
    for (int j = 0; j < n; j++) {
        int i = f0 + (start + j) % n;
        if (e->an[i].alive) continue;
        if (best < 0 || e->an[i].lived < e->an[best].lived) best = i;
    }
    return best;
}

static int eco_cell(double x, double y) {
    int cx = (int)(x / ECO_CELL), cy = (int)(y / ECO_CELL);
    if (cx < 0) cx = 0;
    if (cx >= ECO_GW) cx = ECO_GW - 1;
    if (cy < 0) cy = 0;
    if (cy >= ECO_GH) cy = ECO_GH - 1;
    return cy * ECO_GW + cx;
}

static double eco_grass_at(const eco_t* e, double x, double y) {
    if (x < 0 || y < 0 || x >= FIELD_W || y >= FIELD_H) return 0;
    return e->grass[eco_cell(x, y)];
}

static void eco_event(eco_t* e, double x, double y, int kind) {
    if (e->nev == ECO_MAX_EVENTS) { memmove(e->ev, e->ev + 1, (ECO_MAX_EVENTS - 1) * sizeof(eco_event_t)); e->nev--; }
    eco_event_t* v = &e->ev[e->nev++];
    v->x = x; v->y = y; v->age = 0; v->kind = kind;
}

static void eco_place(animal_t* k, double x, double y, double energy) {
    body_t* b = &k->b;
    memset(b, 0, sizeof *b);
    b->x = tk_clamp(x, 10, FIELD_W - 10);
    b->y = tk_clamp(y, 10, FIELD_H - 10);
    b->a = ai_rand_range(-AI_PI, AI_PI);
    b->ca = ai_cos(b->a);
    b->sa = ai_sin(b->a);
    b->energy = energy;
    k->alive = 1;
    k->fresh = 40;
}

// Place i gets the network of its genome and a clean record
static int eco_new_mind(eco_t* e, int i) {
    animal_t* k = &e->an[i];
    ai_nnet_free(k->brain);
    k->brain = 0;
    ai_neat_t* p = e->pop[k->kind];
    if (p) {
        k->brain = ai_genome_net(p->genomes[i - eco_first[k->kind]]);
        if (!k->brain) return 0;
    }
    k->age = k->lived = 0;
    k->score = 0;
    k->eaten = k->children = k->deaths = 0;
    k->id = ++e->next_id;
    k->born = 40;
    return 1;
}

static ai_neat_t* eco_population(int kind) {
    ai_neat_config_t c;
    ai_neat_defaults(&c, kind == ECO_PREY ? ECO_PREY_IN : ECO_HUNT_IN, ECO_OUTPUTS, eco_max[kind]);
    c.hidden_act = AI_TANH;
    c.output_act = AI_TANH;
    c.p_add_conn = 0.10;
    c.p_add_node = 0.05;
    c.target_species = kind == ECO_PREY ? 5 : 3;
    c.survival = 0.5;
    return ai_neat_new(&c);
}

static void eco_free(eco_t* e) {
    for (int i = 0; i < ECO_SLOTS; i++) ai_nnet_free(e->an[i].brain);
    for (int t = 0; t < 2; t++) {
        ai_neat_free(e->pop[t]);
        free(e->h_count[t]);
        free(e->h_fit[t]);
    }
    free(e->h_grass);
    memset(e, 0, sizeof *e);
}

// The meadow's fertility: smooth noise, richer in some places than others
static double eco_smooth(int x, int y, int cell, unsigned seed) {
    int gx = x / cell, gy = y / cell;
    double fx = (double)(x % cell) / cell, fy = (double)(y % cell) / cell;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    double v[4];
    for (int j = 0; j < 4; j++) {
        unsigned h = (unsigned)(gx + (j & 1)) * 374761393u + (unsigned)(gy + (j >> 1)) * 668265263u + seed * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        v[j] = ((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
    }
    double a = v[0] + (v[1] - v[0]) * fx, b = v[2] + (v[3] - v[2]) * fx;
    return a + (b - a) * fy;
}

// A new meadow. bots: bit 0 grazers, bit 1 hunters driven by the
// hand-written drivers instead of a population (the tests on the Mac)
static int eco_init(eco_t* e, int bots) {
    memset(e, 0, sizeof *e);
    e->evolve = 1;
    unsigned seed = ai_rand() & 0xFFFF;
    for (int y = 0; y < ECO_GH; y++)
        for (int x = 0; x < ECO_GW; x++) {
            double f = 0.65 * eco_smooth(x, y, 9, seed) + 0.35 * eco_smooth(x, y, 4, seed + 7);
            f = (f - 0.25) / 0.6;
            f = tk_clamp(f, 0.08, 1.0);
            e->fert[y * ECO_GW + x] = (float)f;
            e->grass[y * ECO_GW + x] = (float)(f * 0.8);
        }
    for (int t = 0; t < 2; t++) {
        e->best[t] = -1e300;
        if (bots & (1 << t)) continue;
        e->pop[t] = eco_population(t);
        if (!e->pop[t]) { eco_free(e); return 0; }
    }
    for (int i = 0; i < ECO_SLOTS; i++) {
        animal_t* k = &e->an[i];
        k->kind = i < ECO_PREY_MAX ? ECO_PREY : ECO_HUNT;
        if (!eco_new_mind(e, i)) { eco_free(e); return 0; }
        k->born = 0;
        int start = k->kind == ECO_PREY ? 24 : 5;          // the rest are empty places
        if (i - eco_first[k->kind] < start)
            eco_place(k, ai_rand_range(20, FIELD_W - 20), ai_rand_range(20, FIELD_H - 20), 0.6);
    }
    return 1;
}

// A genome given from outside (a loaded mind) in place of its kind's worst
static int eco_put_genome(eco_t* e, int kind, const ai_genome_t* g) {
    ai_neat_t* p = e->pop[kind];
    if (!p) return -1;
    int f0 = eco_first[kind], w = -1;
    for (int i = 0; i < eco_max[kind]; i++) {
        // a living one, if any: the loaded mind should be seen at work
        const animal_t* k = &e->an[f0 + i];
        if (w < 0 || (k->alive && !e->an[f0 + w].alive) ||
            (k->alive == e->an[f0 + w].alive && eco_fitness(k) < eco_fitness(&e->an[f0 + w]))) w = i;
    }
    ai_genome_t* c = ai_genome_copy(g);
    if (!c) return -1;
    c->species = -1;
    c->fitness = 0;
    ai_genome_free(p->genomes[w]);
    p->genomes[w] = c;
    if (!eco_new_mind(e, f0 + w)) return -1;
    if (!e->an[f0 + w].alive) eco_place(&e->an[f0 + w], ai_rand_range(20, FIELD_W - 20), ai_rand_range(20, FIELD_H - 20), 0.7);
    return f0 + w;
}

// The nearest living animal of a kind, not i, -1 none
static int eco_nearest(const eco_t* e, int i, int kind, double* dist) {
    const body_t* me = &e->an[i].b;
    int best = -1;
    double bd = 1e18;
    for (int j = eco_first[kind]; j < eco_first[kind] + eco_max[kind]; j++) {
        const animal_t* o = &e->an[j];
        if (j == i || !o->alive) continue;
        double dx = o->b.x - me->x, dy = o->b.y - me->y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = j; }
    }
    *dist = best >= 0 ? ai_sqrt(bd) : 0;
    return best;
}

static int eco_count_near(const eco_t* e, const body_t* me, int kind, double r) {
    int n = 0;
    for (int j = eco_first[kind]; j < eco_first[kind] + eco_max[kind]; j++) {
        const animal_t* o = &e->an[j];
        if (!o->alive) continue;
        double dx = o->b.x - me->x, dy = o->b.y - me->y;
        if (dx * dx + dy * dy < r * r) n++;
    }
    return n;
}

// the walls (the meadow's edge) ahead and to the side (+ right, - left)
static void eco_walls(const body_t* me, double* ahead, double* side) {
    double f = tk_ray(me->x, me->y, me->ca, me->sa);
    double l = tk_ray(me->x, me->y, me->sa, -me->ca);
    double r = tk_ray(me->x, me->y, -me->sa, me->ca);
    *ahead = f < 100 ? 1 - f / 100 : 0;
    double ls = l < 100 ? 1 - l / 100 : 0, rs = r < 100 ? 1 - r / 100 : 0;
    *side = rs - ls;
}

// What animal i sees, every number in about [-1, 1]
static void eco_senses(const eco_t* e, int i, double* in) {
    const animal_t* k = &e->an[i];
    const body_t* me = &k->b;
    double d;
    if (k->kind == ECO_PREY) {
        for (int n = 0; n < ECO_PREY_IN; n++) in[n] = 0;
        int h = eco_nearest(e, i, ECO_HUNT, &d);
        if (h >= 0 && d < 260) {
            tk_rel(me->ca, me->sa, e->an[h].b.x - me->x, e->an[h].b.y - me->y, d, &in[0], &in[1]);
            in[2] = 1 - d / 260;
        }
        in[3] = eco_count_near(e, me, ECO_HUNT, 260) / 3.0;
        in[4] = eco_grass_at(e, me->x, me->y);
        double s = 30;
        in[5] = eco_grass_at(e, me->x + me->ca * s, me->y + me->sa * s);
        // left and right: 45 degrees off the heading
        double c45 = 0.7071;
        in[6] = eco_grass_at(e, me->x + (me->ca + me->sa) * c45 * s, me->y + (me->sa - me->ca) * c45 * s);
        in[7] = eco_grass_at(e, me->x + (me->ca - me->sa) * c45 * s, me->y + (me->sa + me->ca) * c45 * s);
        int f = eco_nearest(e, i, ECO_PREY, &d);
        if (f >= 0 && d < 200) {
            tk_rel(me->ca, me->sa, e->an[f].b.x - me->x, e->an[f].b.y - me->y, d, &in[8], &in[9]);
            in[10] = 1 - d / 200;
        }
        in[11] = me->energy;
        eco_walls(me, &in[12], &in[13]);
        in[14] = eco_count_near(e, me, ECO_PREY, ECO_HERD_R) >= 3;     // safe?
    } else {
        for (int n = 0; n < ECO_HUNT_IN; n++) in[n] = 0;
        int p = eco_nearest(e, i, ECO_PREY, &d);
        if (p >= 0 && d < 340) {
            const body_t* o = &e->an[p].b;
            double dx = o->x - me->x, dy = o->y - me->y;
            tk_rel(me->ca, me->sa, dx, dy, d, &in[0], &in[1]);
            in[2] = 1 - d / 340;
            // fleeing: running away from me (1) or towards me (-1)
            if (d > 1e-6) in[3] = (o->ca * dx + o->sa * dy) / d * o->speed;
            in[12] = eco_count_near(e, o, ECO_PREY, ECO_HERD_R) < 3;      // can be taken?
        }
        in[4] = eco_count_near(e, me, ECO_PREY, 200) / 4.0;
        if (in[4] > 1) in[4] = 1;
        int h = eco_nearest(e, i, ECO_HUNT, &d);
        if (h >= 0 && d < 260) {
            tk_rel(me->ca, me->sa, e->an[h].b.x - me->x, e->an[h].b.y - me->y, d, &in[5], &in[6]);
            in[7] = 1 - d / 260;
        }
        in[8] = me->energy;
        eco_walls(me, &in[9], &in[10]);
        in[11] = me->energy > 0.95 || me->digest;      // cannot eat now
    }
}

// Hand-written drivers (tests): grazers flee and graze, hunters chase
static const double* eco_bot(int kind, const double* in, double* o) {
    if (kind == ECO_PREY) {
        if (in[2] > 0.3) { o[0] = in[0] > 0 ? -1 : 1; o[1] = 1; }
        else {
            o[0] = in[6] > in[7] + 0.05 ? -0.6 : (in[7] > in[6] + 0.05 ? 0.6 : 0);
            o[1] = in[4] > 0.25 ? -0.8 : 0.2;
        }
        if (in[12] > 0.5) o[0] = in[13] > 0 ? -1 : 1;
    } else {
        o[0] = in[0] > 0.05 ? 1 : (in[0] < -0.05 ? -1 : in[0] * 20);
        o[1] = in[2] > 0 ? 1 : 0;
        if (in[9] > 0.5) o[0] = in[10] > 0 ? -1 : 1;
    }
    return o;
}

static void eco_hist_add(eco_t* e) {
    if (e->n_hist == e->cap_hist) {
        int c = e->cap_hist ? e->cap_hist * 2 : 256;
        float* p[5] = { e->h_count[0], e->h_count[1], e->h_grass, e->h_fit[0], e->h_fit[1] };
        for (int j = 0; j < 5; j++) {
            float* q = realloc(p[j], c * sizeof(float));
            if (!q) return;
            p[j] = q;
            if (j == 0) e->h_count[0] = q;
            else if (j == 1) e->h_count[1] = q;
            else if (j == 2) e->h_grass = q;
            else if (j == 3) e->h_fit[0] = q;
            else e->h_fit[1] = q;
        }
        e->cap_hist = c;
    }
    double g = 0;
    for (int c = 0; c < ECO_GW * ECO_GH; c++) g += e->grass[c];
    e->h_grass[e->n_hist] = (float)(g / (ECO_GW * ECO_GH));
    for (int t = 0; t < 2; t++) {
        int n = 0, m = 0;
        double sum = 0;
        for (int i = eco_first[t]; i < eco_first[t] + eco_max[t]; i++) {
            if (e->an[i].alive) n++;
            if (eco_ready(&e->an[i])) { sum += eco_fitness(&e->an[i]); m++; }
        }
        e->h_count[t][e->n_hist] = (float)n;
        e->h_fit[t][e->n_hist] = (float)(m ? sum / m : 0);
    }
    e->n_hist++;
}

// A new mind for a kind: its worst judged genome makes room for a child
static int eco_replace(eco_t* e, int kind) {
    ai_neat_t* p = e->pop[kind];
    if (!p) return -1;
    char ready[ECO_PREY_MAX];
    int f0 = eco_first[kind];
    for (int i = 0; i < eco_max[kind]; i++) {
        ready[i] = eco_ready(&e->an[f0 + i]);
        p->genomes[i]->fitness = eco_fitness(&e->an[f0 + i]);
    }
    int w = ai_rtneat_replace(p, ready);
    if (p->best && p->best_fitness > e->best[kind]) e->best[kind] = p->best_fitness;
    if (w < 0) return -1;
    if (!eco_new_mind(e, f0 + w)) return -1;
    e->minds[kind]++;
    return f0 + w;
}

// An animal dies (eaten or starved): its place is empty until a birth
static void eco_die(eco_t* e, animal_t* k, int how) {
    k->alive = 0;
    k->deaths++;
    e->deaths[k->kind]++;
    if (how == EV_STARVE) eco_event(e, k->b.x, k->b.y, EV_STARVE);
}

// A birth: a well fed animal gives an empty place of its kind a young one
static void eco_give_birth(eco_t* e, animal_t* k) {
    int ci = eco_empty_place(e, k->kind);
    if (ci >= 0) {
        animal_t* c = &e->an[ci];
        double a = ai_rand_range(-AI_PI, AI_PI);
        eco_place(c, k->b.x + ai_cos(a) * 14, k->b.y + ai_sin(a) * 14, eco_child[k->kind]);
        k->b.energy -= eco_child[k->kind];
        k->children++;
        k->score += k->kind == ECO_PREY ? 3 : 4;
        e->births[k->kind]++;
        eco_event(e, c->b.x, c->b.y, EV_BIRTH);
        return;
    }
}

// One step: every animal decides, then everything moves, eats, is born, dies
static void eco_step(eco_t* e) {
    double in[ECO_PREY_IN];
    for (int i = 0; i < ECO_SLOTS; i++) {
        animal_t* k = &e->an[i];
        k->age++;
        if (k->born) k->born--;
        if (k->fresh) k->fresh--;
        if (!k->alive) continue;
        k->lived++;
        body_t* b = &k->b;
        eco_senses(e, i, in);
        double bot[ECO_OUTPUTS];
        const double* o = k->brain ? ai_nnet_run(k->brain, in) : eco_bot(k->kind, in, bot);
        b->turn = tk_clamp(o[0], -1, 1);
        b->speed = (tk_clamp(o[1], -1, 1) + 1) / 2;
    }
    for (int i = 0; i < ECO_SLOTS; i++) {
        animal_t* k = &e->an[i];
        if (!k->alive) continue;
        body_t* b = &k->b;
        int t = k->kind;
        if (b->turn != 0) {
            b->a = tk_wrap(b->a + b->turn * eco_turn[t]);
            b->ca = ai_cos(b->a);
            b->sa = ai_sin(b->a);
        }
        if (b->digest) {                // resting after a meal: slow
            b->digest--;
            if (b->speed > 0.3) b->speed = 0.3;
        }
        double v = b->speed * eco_top[t];
        double r = t == ECO_PREY ? ECO_PREY_R : ECO_HUNT_R;
        b->x = tk_clamp(b->x + b->ca * v, r, FIELD_W - r);
        b->y = tk_clamp(b->y + b->sa * v, r, FIELD_H - r);
        b->walk += v;
        b->energy -= eco_live[t] + eco_run[t] * b->speed * b->speed;
        if (t == ECO_PREY) {
            // grazing: only while walking slowly
            int c = eco_cell(b->x, b->y);
            double bite = ECO_BITE * (1 - b->speed) * (1 - b->speed);
            if (bite > e->grass[c]) bite = e->grass[c];
            if (b->energy + bite * ECO_EAT_EFF > 1) bite = (1 - b->energy) / ECO_EAT_EFF;
            if (bite > 0) {
                e->grass[c] -= (float)bite;
                b->energy += bite * ECO_EAT_EFF;
                k->score += bite * ECO_EAT_EFF * 10;    // a full meal (energy 0 to 1): 10 points
            }
        }
        if (b->energy <= 0) {
            k->score -= 5;
            eco_die(e, k, EV_STARVE);
            continue;
        }
        if (b->energy >= eco_birth[t]) eco_give_birth(e, k);
    }
    // the hunt: a hunter touching a grazer eats it (one a step, and only
    // when it has room for it)
    for (int i = ECO_PREY_MAX; i < ECO_SLOTS; i++) {
        animal_t* h = &e->an[i];
        if (!h->alive || h->b.digest || h->b.energy > 0.95) continue;
        for (int j = 0; j < ECO_PREY_MAX; j++) {
            animal_t* p = &e->an[j];
            if (!p->alive) continue;
            double dx = p->b.x - h->b.x, dy = p->b.y - h->b.y;
            double rr = ECO_PREY_R + ECO_HUNT_R;
            if (dx * dx + dy * dy >= rr * rr) continue;
            // the herd protects: a grazer with two friends close by cannot
            // be taken (the hunter is pushed back and loses a little)
            if (eco_count_near(e, &p->b, ECO_PREY, ECO_HERD_R) >= 3) {
                double d = ai_sqrt(dx * dx + dy * dy) + 1e-6;
                h->b.x = tk_clamp(p->b.x - dx / d * (rr + 2), ECO_HUNT_R, FIELD_W - ECO_HUNT_R);
                h->b.y = tk_clamp(p->b.y - dy / d * (rr + 2), ECO_HUNT_R, FIELD_H - ECO_HUNT_R);
                h->b.energy -= 0.002;
                p->score += 0.2;
                continue;
            }
            h->b.energy += ECO_MEAL;
            h->b.digest = ECO_DIGEST;
            if (h->b.energy > 1) h->b.energy = 1;
            h->score += 10;
            h->eaten++;
            p->score -= 10;
            eco_die(e, p, EV_CATCH);
            eco_event(e, p->b.x, p->b.y, EV_CATCH);
            e->catches++;
            if (h->b.energy >= eco_birth[ECO_HUNT]) eco_give_birth(e, h);
            break;
        }
    }
    // the grass grows back: fast where there is some, slowly from bare ground
    if (e->step % ECO_GROW_EVERY == 0) {
        for (int c = 0; c < ECO_GW * ECO_GH; c++) {
            double g = e->grass[c], f = e->fert[c];
            g += ECO_GROW_EVERY * (ECO_GROW_BARE * f + ECO_GROW * g * (1 - g / f));
            if (g > f) g = f;
            e->grass[c] = (float)g;
        }
        e->grass_gen++;
    }
    for (int n = 0; n < e->nev; ) {
        if (++e->ev[n].age > 50) {
            memmove(e->ev + n, e->ev + n + 1, (e->nev - n - 1) * sizeof(eco_event_t));
            e->nev--;
        } else n++;
    }
    // too few of a kind: one comes from outside, from an edge, every 2
    // seconds (so no kind dies out, and new minds keep getting bodies)
    for (int t = 0; t < 2; t++) {
        int alive = 0;
        for (int i = eco_first[t]; i < eco_first[t] + eco_max[t]; i++) alive += e->an[i].alive;
        if (alive < eco_floor[t] && e->step % 120 == 0) {
            int i = eco_empty_place(e, t);
            if (i < 0) continue;
            int side = (int)(ai_rand() % 4);
            double x = side == 0 ? 15 : side == 1 ? FIELD_W - 15 : ai_rand_range(15, FIELD_W - 15);
            double y = side == 2 ? 15 : side == 3 ? FIELD_H - 15 : ai_rand_range(15, FIELD_H - 15);
            eco_place(&e->an[i], x, y, 0.6);
            e->immigrants[t]++;
        }
    }
    e->step++;
    if (e->evolve) {
        if (e->step % ECO_REPLACE == 0) eco_replace(e, ECO_PREY);
        if (e->step % ECO_REPLACE == ECO_REPLACE / 2) eco_replace(e, ECO_HUNT);
    }
    if (e->step % ECO_HIST_EVERY == 0) eco_hist_add(e);
}

#endif
