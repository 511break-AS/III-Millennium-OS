// Third-Millennium Operating System - Tanks, the battle (no drawing)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by tanks.c, and on the Mac by a small program that trains
// without a window (tanks.c's header says how). Two tanks seen from above
// on a closed field: each turns, goes forward or back and fires along its
// hull; three hits destroy a tank. Each is driven by the network of a
// NEAT genome (libai, ai.h), which sees TK_INPUTS numbers and gives
// TK_OUTPUTS.

#ifndef TANKS_SIM_H
#define TANKS_SIM_H

#include "ai.h"

#ifndef FIELD_W                // TanksRT's arena is bigger: it defines them first
#define FIELD_W      560
#define FIELD_H      360
#endif
#define TANK_R       13        // a tank is a circle this big for hits and walls
#define TANK_HP      3
#define TURN_RATE    0.07      // radians per step at full turn
#define SPEED_FWD    2.2       // field pixels per step
#define SPEED_BACK   1.4
#define BULLET_SPEED 6.0
#define RELOAD       40        // steps between two shots
#define MATCH_STEPS  1200      // 20 seconds at 60 steps a second
#define MAX_BULLETS  16        // in flight: RELOAD keeps them far fewer
#define MAX_BOOMS    16

#define TK_INPUTS    15
#define TK_OUTPUTS   3         // turn, move, fire

typedef struct {
    double x, y, a;            // a: heading, radians, 0 = right, y down
    double ca, sa;             // its cosine and sine, worked out once per step
    int hp, reload;
    double turn, move;         // the last orders, for the drawing (tracks)
    double track;              // how far the tracks have rolled
    int flash;                 // steps of muzzle flash left
    int hits, shots;
} tank_t;

typedef struct { double x, y, vx, vy; int owner; } bullet_t;
typedef struct { double x, y; int age, big; } boom_t;   // a hit, for the drawing

typedef struct {
    tank_t t[2];
    bullet_t b[MAX_BULLETS];
    int nb;
    boom_t boom[MAX_BOOMS];
    int nboom;
    int step, over, winner;    // winner: 0, 1, or -1 (a draw)
    double fit[2];
    double aim[2];             // shaping: how well each aimed its shots
    int touch;                 // steps spent touching each other
    ai_nnet_t* brain[2];
} match_t;

static double tk_wrap(double a) {
    while (a > AI_PI) a -= 2 * AI_PI;
    while (a < -AI_PI) a += 2 * AI_PI;
    return a;
}

static double tk_clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// The distance from (x, y) along the direction (dx, dy) to the field's edge
static double tk_ray(double x, double y, double dx, double dy) {
    double d = 1e9;
    if (dx > 1e-6) { double t = (FIELD_W - x) / dx; if (t < d) d = t; }
    if (dx < -1e-6) { double t = -x / dx; if (t < d) d = t; }
    if (dy > 1e-6) { double t = (FIELD_H - y) / dy; if (t < d) d = t; }
    if (dy < -1e-6) { double t = -y / dy; if (t < d) d = t; }
    return d;
}

// The sine and cosine of the angle between a heading (ca, sa) and the
// direction (dx, dy) of length d: no atan2, sin and cos needed (they are
// slow on the x87, slower still in an emulator)
static void tk_rel(double ca, double sa, double dx, double dy, double d, double* sn, double* cs) {
    if (d < 1e-9) { *sn = 0; *cs = 1; return; }
    *sn = (dy * ca - dx * sa) / d;
    *cs = (dx * ca + dy * sa) / d;
}

// What tank i sees, every number in about [-1, 1]
static void tk_senses(const match_t* m, int i, double* in) {
    const tank_t* me = &m->t[i];
    const tank_t* en = &m->t[1 - i];
    double dx = en->x - me->x, dy = en->y - me->y;
    double dist = ai_sqrt(dx * dx + dy * dy);
    tk_rel(me->ca, me->sa, dx, dy, dist, &in[0], &in[1]);       // where the enemy is
    in[2] = dist / 660.0;
    tk_rel(en->ca, en->sa, -dx, -dy, dist, &in[3], &in[4]);     // is it aiming at me?
    // the nearest enemy bullet coming closer, and how close to my middle
    // its line passes (in[13]: 1 straight at me, 0 three radii away or
    // more): whether it will hit, not only that it comes
    double best = 220;
    in[5] = 0; in[6] = 0; in[7] = 0; in[13] = 0;
    for (int k = 0; k < m->nb; k++) {
        const bullet_t* b = &m->b[k];
        if (b->owner == i) continue;
        double bx = b->x - me->x, by = b->y - me->y;
        if (bx * b->vx + by * b->vy >= 0) continue;               // going away
        double d = ai_sqrt(bx * bx + by * by);
        if (d < best) {
            best = d;
            tk_rel(me->ca, me->sa, bx, by, d, &in[5], &in[6]);
            in[7] = 1 - d / 220;
            double miss = ai_fabs(bx * b->vy - by * b->vx) / BULLET_SPEED;
            in[13] = miss < 3 * TANK_R ? 1 - miss / (3 * TANK_R) : 0;
        }
    }
    // the walls: ahead, left, right (1 touching, 0 far)
    double f = tk_ray(me->x, me->y, me->ca, me->sa) - TANK_R;
    double l = tk_ray(me->x, me->y, me->sa, -me->ca) - TANK_R;     // a - 90 degrees
    double r = tk_ray(me->x, me->y, -me->sa, me->ca) - TANK_R;     // a + 90 degrees
    in[8] = f < 150 ? 1 - f / 150 : 0;
    in[9] = l < 150 ? 1 - l / 150 : 0;
    in[10] = r < 150 ? 1 - r / 150 : 0;
    in[11] = me->reload ? 1 - (double)me->reload / RELOAD : 1;
    in[12] = en->reload ? 1 - (double)en->reload / RELOAD : 1;
    // the wall behind (05-12-2026: they backed into walls without seeing them)
    double bk = tk_ray(me->x, me->y, -me->ca, -me->sa) - TANK_R;
    in[14] = bk < 150 ? 1 - bk / 150 : 0;
}

// A tank without a network: a simple hand-written driver (turns towards
// the enemy, keeps its distance, fires when aimed). Not used to train:
// a yardstick for the tests on the Mac.
static const double* tk_bot(const double* in, double* o) {
    double s = in[0], c = in[1];
    o[0] = s > 0.05 ? 1 : (s < -0.05 ? -1 : s * 20);
    o[1] = in[2] > 0.35 ? 0.6 : -0.4;
    if (in[8] > 0.6) o[1] = -0.5;
    o[2] = (c > 0.99) ? 1 : -1;
    return o;
}

// Where the tanks start: from a number of its own (place), so every genome
// of a generation meets the same starts and only its skill makes the
// difference; place 0: anywhere (ai_rand)
static unsigned tk_place_state;
static double tk_place_rand(int place, double lo, double hi) {
    if (!place) return ai_rand_range(lo, hi);
    unsigned z = (tk_place_state += 0x9e3779b9u);
    z = (z ^ (z >> 15)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    z ^= z >> 16;
    return lo + (hi - lo) * ((z >> 8) * (1.0 / 16777216.0));
}

// A new match between two genomes (b may be the same genome as a). The
// tanks start in the left and right thirds, facing anywhere.
static int tk_match_start(match_t* m, const ai_genome_t* a, const ai_genome_t* b, unsigned place) {
    memset(m, 0, sizeof *m);
    m->brain[0] = ai_genome_net(a);
    m->brain[1] = b ? ai_genome_net(b) : 0;           // no genome: tk_bot drives
    if (!m->brain[0] || (b && !m->brain[1])) {
        ai_nnet_free(m->brain[0]); ai_nnet_free(m->brain[1]);
        m->brain[0] = m->brain[1] = 0;
        return 0;
    }
    tk_place_state = place * 0x2545F491u;
    for (int i = 0; i < 2; i++) {
        tank_t* t = &m->t[i];
        double third = FIELD_W / 3.0;
        t->x = (i ? 2 * third : 0) + tk_place_rand(place, TANK_R + 20, third - 20);
        t->y = tk_place_rand(place, TANK_R + 30, FIELD_H - TANK_R - 30);
        t->a = tk_place_rand(place, -AI_PI, AI_PI);
        t->ca = ai_cos(t->a);
        t->sa = ai_sin(t->a);
        t->hp = TANK_HP;
        t->reload = RELOAD / 2;
    }
    m->winner = -1;
    return 1;
}

static void tk_match_end(match_t* m) {
    ai_nnet_free(m->brain[0]);
    ai_nnet_free(m->brain[1]);
    m->brain[0] = m->brain[1] = 0;
}

static void tk_boom(match_t* m, double x, double y, int big) {
    if (m->nboom == MAX_BOOMS) { memmove(m->boom, m->boom + 1, (MAX_BOOMS - 1) * sizeof(boom_t)); m->nboom--; }
    boom_t* b = &m->boom[m->nboom++];
    b->x = x; b->y = y; b->age = 0; b->big = big;
}

// The points of a match. Hits given count most, hits taken cost less (a
// tank that only hides learns nothing), winning adds a bonus and so does
// time, if it wins early. While nobody hits anybody, aimed shots earn a
// little: it is what starts the first generations.
static void tk_score(match_t* m) {
    for (int i = 0; i < 2; i++) {
        tank_t* me = &m->t[i];
        tank_t* en = &m->t[1 - i];
        double f = 10.0 * me->hits - 4.0 * (TANK_HP - me->hp) + m->aim[i];
        f -= 0.01 * m->touch;          // ramming is not fighting
        if (m->winner == i) f += 15 + 10.0 * (MATCH_STEPS - m->step) / MATCH_STEPS;
        if (me->hp > 0) f += 2;                                    // survived
        (void)en;
        m->fit[i] = f;
    }
}

// One step: both networks decide, then everything moves
static void tk_match_step(match_t* m) {
    if (m->over) return;
    double in[TK_INPUTS];
    for (int i = 0; i < 2; i++) {
        tank_t* t = &m->t[i];
        tk_senses(m, i, in);
        double bot[TK_OUTPUTS];
        const double* o = m->brain[i] ? ai_nnet_run(m->brain[i], in) : tk_bot(in, bot);
        t->turn = tk_clamp(o[0], -1, 1);
        t->move = tk_clamp(o[1], -1, 1);
        if (o[2] > 0 && !t->reload && m->nb < MAX_BULLETS) {
            double c = t->ca, s = t->sa;
            double mx = t->x + c * (TANK_R + 6), my = t->y + s * (TANK_R + 6);
            const tank_t* o2 = &m->t[1 - i];
            double ox = mx - o2->x, oy = my - o2->y;
            // a barrel pressed against the other tank cannot fire: the
            // shot is lost (otherwise ramming and firing point-blank wins)
            if (ox * ox + oy * oy >= (double)TANK_R * TANK_R) {
                bullet_t* b = &m->b[m->nb++];
                b->x = mx; b->y = my;
                b->vx = c * BULLET_SPEED;
                b->vy = s * BULLET_SPEED;
                b->owner = i;
            }
            t->reload = RELOAD;
            t->flash = 5;
            t->shots++;
            // how well aimed: full marks within 0.15 rad, none past 0.5
            tank_t* en = &m->t[1 - i];
            double ex = en->x - t->x, ey = en->y - t->y, sn, cs;
            tk_rel(c, s, ex, ey, ai_sqrt(ex * ex + ey * ey), &sn, &cs);
            double err = ai_fabs(ai_atan2(sn, cs));
            if (err < 0.5) m->aim[i] += 0.25 * (err < 0.15 ? 1 : (0.5 - err) / 0.35);
        }
    }
    for (int i = 0; i < 2; i++) {
        tank_t* t = &m->t[i];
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
        t->track += ai_fabs(v) + ai_fabs(t->turn) * 0.8;
    }
    // the tanks push each other apart
    {
        tank_t* a = &m->t[0]; tank_t* b = &m->t[1];
        double dx = b->x - a->x, dy = b->y - a->y, d2 = dx * dx + dy * dy;
        if (d2 < 4.0 * TANK_R * TANK_R && d2 > 1e-9) {
            m->touch++;
            double d = ai_sqrt(d2), push = (2 * TANK_R - d) / 2;
            dx /= d; dy /= d;
            a->x = tk_clamp(a->x - dx * push, TANK_R, FIELD_W - TANK_R);
            a->y = tk_clamp(a->y - dy * push, TANK_R, FIELD_H - TANK_R);
            b->x = tk_clamp(b->x + dx * push, TANK_R, FIELD_W - TANK_R);
            b->y = tk_clamp(b->y + dy * push, TANK_R, FIELD_H - TANK_R);
        }
    }
    // the bullets
    for (int k = 0; k < m->nb; ) {
        bullet_t* b = &m->b[k];
        b->x += b->vx; b->y += b->vy;
        int gone = b->x < 0 || b->y < 0 || b->x > FIELD_W || b->y > FIELD_H;
        tank_t* t = &m->t[1 - b->owner];
        double dx = b->x - t->x, dy = b->y - t->y;
        if (!gone && dx * dx + dy * dy < (double)TANK_R * TANK_R) {
            t->hp--;
            m->t[b->owner].hits++;
            tk_boom(m, b->x, b->y, t->hp <= 0);
            gone = 1;
        }
        if (gone) m->b[k] = m->b[--m->nb]; else k++;
    }
    for (int k = 0; k < m->nboom; ) {
        if (++m->boom[k].age > (m->boom[k].big ? 60 : 24)) {
            memmove(m->boom + k, m->boom + k + 1, (m->nboom - k - 1) * sizeof(boom_t));
            m->nboom--;
        } else k++;
    }
    m->step++;
    if (m->t[0].hp <= 0 || m->t[1].hp <= 0 || m->step >= MATCH_STEPS) {
        m->over = 1;
        if (m->t[0].hp <= 0 && m->t[1].hp > 0) m->winner = 1;
        else if (m->t[1].hp <= 0 && m->t[0].hp > 0) m->winner = 0;
        tk_score(m);
    }
}

// A whole match at once: the points of each side in fa, fb
static void tk_play(const ai_genome_t* a, const ai_genome_t* b, unsigned place, double* fa, double* fb, int* winner) {
    match_t m;
    *fa = *fb = 0;
    if (winner) *winner = -1;
    if (!tk_match_start(&m, a, b, place)) return;
    while (!m.over) tk_match_step(&m);
    *fa = m.fit[0];
    *fb = m.fit[1];
    if (winner) *winner = m.winner;
    tk_match_end(&m);
}

// ---------------------------------------------------------------------------
// THE TRAINING
// Each genome plays TK_MATCHES matches: half against genomes of its own
// generation, half against the champions of the earlier generations (the
// hall of fame), so it cannot just beat the ones it grew up with. A
// genome of the population met as an opponent scores too. Its fitness is
// the mean of its matches. The work goes in small pieces (tk_train_some)
// so the window keeps drawing.
// ---------------------------------------------------------------------------
#define TK_MATCHES  4
#define TK_HALL     1000      // the last champions used as opponents: in practice
                              // all of them (with only the last 10 it learnt less)

typedef struct {
    ai_neat_t* neat;
    double* sum;              // points of each genome so far
    int* count;               // matches each played
    int next;                 // the next genome to play its matches
    int round;                // which of its matches
    ai_genome_t** hall;       // the champion of every generation
    int* hall_gen;            // its generation (from 1; 0: loaded from a file)
    int n_hall, cap_hall;
    double* best_hist;        // the best fitness of every generation
    double* mean_hist;
    int* species_hist;
    int n_hist, cap_hist;
    unsigned matches;         // played in all
    match_t cur;              // the match being played
    int cur_on, cur_j;        // cur_j: the opponent's index, -1 not of the population
} trainer_t;

static int tk_trainer_init(trainer_t* tr, int population) {
    memset(tr, 0, sizeof *tr);
    ai_neat_config_t c;
    ai_neat_defaults(&c, TK_INPUTS, TK_OUTPUTS, population);
    c.hidden_act = AI_TANH;
    c.output_act = AI_TANH;
    c.p_add_conn = 0.10;
    c.p_add_node = 0.04;
    c.target_species = 8;
    tr->neat = ai_neat_new(&c);
    if (!tr->neat) return 0;
    tr->sum = malloc(population * sizeof(double));
    tr->count = malloc(population * sizeof(int));
    if (!tr->sum || !tr->count) return 0;
    for (int i = 0; i < population; i++) { tr->sum[i] = 0; tr->count[i] = 0; }
    return 1;
}

static void tk_trainer_free(trainer_t* tr) {
    if (tr->cur_on) tk_match_end(&tr->cur);
    ai_neat_free(tr->neat);
    free(tr->sum); free(tr->count);
    for (int i = 0; i < tr->n_hall; i++) ai_genome_free(tr->hall[i]);
    free(tr->hall);
    free(tr->hall_gen);
    free(tr->best_hist); free(tr->mean_hist); free(tr->species_hist);
    memset(tr, 0, sizeof *tr);
}

static void tk_hist_add(trainer_t* tr, double best, double mean, int species) {
    if (tr->n_hist == tr->cap_hist) {
        int c = tr->cap_hist ? tr->cap_hist * 2 : 64;
        double* b = realloc(tr->best_hist, c * sizeof(double));
        if (b) tr->best_hist = b;
        double* m = realloc(tr->mean_hist, c * sizeof(double));
        if (m) tr->mean_hist = m;
        int* s = realloc(tr->species_hist, c * sizeof(int));
        if (s) tr->species_hist = s;
        if (!b || !m || !s) return;
        tr->cap_hist = c;
    }
    tr->best_hist[tr->n_hist] = best;
    tr->mean_hist[tr->n_hist] = mean;
    tr->species_hist[tr->n_hist] = species;
    tr->n_hist++;
}

static int tk_hall_add(trainer_t* tr, const ai_genome_t* g, int gen) {
    if (tr->n_hall == tr->cap_hall) {
        int c = tr->cap_hall ? tr->cap_hall * 2 : 32;
        ai_genome_t** h = realloc(tr->hall, c * sizeof(ai_genome_t*));
        if (!h) return 0;
        tr->hall = h;
        int* hg = realloc(tr->hall_gen, c * sizeof(int));
        if (!hg) return 0;
        tr->hall_gen = hg;
        tr->cap_hall = c;
    }
    ai_genome_t* copy = ai_genome_copy(g);
    if (!copy) return 0;
    tr->hall_gen[tr->n_hall] = gen;
    tr->hall[tr->n_hall++] = copy;
    return 1;
}

// Plays up to `steps` steps of the current match (starting one if none is
// going): the window gives the training small pieces of time, and a whole
// match can take longer than a frame. Returns 1 when a match finished a
// generation, -1 if it could not start one (no memory).
static int tk_train_some(trainer_t* tr, int steps) {
    ai_neat_t* p = tr->neat;
    int i = tr->next;
    if (!tr->cur_on) {
        ai_genome_t* g = p->genomes[i];
        unsigned place = 1 + tr->n_hist * TK_MATCHES + tr->round;
        int kind = tr->round % 3;          // 0 the population, 1 the hall, 2 the bot
        if (kind == 1 && !tr->n_hall) kind = 0;
#ifndef TK_SPAR
        if (kind == 2) kind = tr->n_hall ? 1 : 0;
#endif
        const ai_genome_t* opp = 0;
        tr->cur_j = -1;
        if (kind == 1) {
            int lo = tr->n_hall > TK_HALL ? tr->n_hall - TK_HALL : 0;
            opp = tr->hall[lo + (int)(ai_rand() % (unsigned)(tr->n_hall - lo))];
        } else if (kind == 0) {
            int j = (int)(ai_rand() % (unsigned)p->n);
            if (j == i) j = (j + 1) % p->n;
            opp = p->genomes[j];
            tr->cur_j = j;
        }
        if (!tk_match_start(&tr->cur, g, opp, place)) return -1;
        tr->cur_on = 1;
    }
    for (int k = 0; k < steps && !tr->cur.over; k++) tk_match_step(&tr->cur);
    if (!tr->cur.over) return 0;
    // the match is over: its points
    if (tr->cur_j >= 0) {
        tr->sum[tr->cur_j] += tr->cur.fit[1];
        tr->count[tr->cur_j]++;
    }
    tr->sum[i] += tr->cur.fit[0];
    tr->count[i]++;
    tk_match_end(&tr->cur);
    tr->cur_on = 0;
    tr->matches++;
    if (++tr->round < TK_MATCHES) return 0;
    tr->round = 0;
    if (++tr->next < p->n) return 0;
    // the generation is over: its fitness, its champion, the next one
    int bi = 0;
    for (int k = 0; k < p->n; k++) {
        p->genomes[k]->fitness = tr->count[k] ? tr->sum[k] / tr->count[k] : 0;
        if (p->genomes[k]->fitness > p->genomes[bi]->fitness) bi = k;
    }
    tk_hall_add(tr, p->genomes[bi], tr->n_hist + 1);
    ai_neat_epoch(p);
    tk_hist_add(tr, p->gen_best, p->gen_mean, p->n_species);
    for (int k = 0; k < p->n; k++) { tr->sum[k] = 0; tr->count[k] = 0; }
    tr->next = 0;
    return 1;
}

// One whole match; returns 1 when it finished a generation
static int tk_train_one(trainer_t* tr) {
    int r;
    do r = tk_train_some(tr, MATCH_STEPS); while (r == 0 && tr->cur_on);
    return r;
}

#endif
