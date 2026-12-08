// Third-Millennium Operating System - libai, neural networks
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Feed-forward networks trained with backpropagation, and NEAT
// (NeuroEvolution of Augmenting Topologies). The interface and the
// meaning of every field are in ai.h; the manual page is man/ai.
//
// Built into the apps' library as ai.o (build_apps.sh) and into
// libantem.a (the system's tcc). On the Mac, -DAI_HOST builds it with the
// host's libc, for tests and previews.
//
// Rules of the system kept here: no 64-bit integer division (no libgcc),
// no long double (tcc), every list grows by doubling.

#ifdef AI_HOST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#else
#include "stdlib.h"
#include "string.h"
#include "stdio.h"
#endif
#include "ai.h"

// ============================================================================
// MATHS
// ============================================================================
#ifdef AI_HOST
double ai_sqrt(double x) { return x > 0 ? sqrt(x) : 0; }
double ai_sin(double x) { return sin(x); }
double ai_cos(double x) { return cos(x); }
double ai_atan2(double y, double x) { return atan2(y, x); }
#elif defined(__TINYC__)
// tcc does not know the x87 constraints t and u: through memory
double ai_sqrt(double x) { if (x <= 0) return 0; double r; __asm__("fldl %1; fsqrt; fstpl %0" : "=m"(r) : "m"(x)); return r; }
double ai_sin(double x) { double r; __asm__("fldl %1; fsin; fstpl %0" : "=m"(r) : "m"(x)); return r; }
double ai_cos(double x) { double r; __asm__("fldl %1; fcos; fstpl %0" : "=m"(r) : "m"(x)); return r; }
double ai_atan2(double y, double x) { double r; __asm__("fldl %1; fldl %2; fpatan; fstpl %0" : "=m"(r) : "m"(y), "m"(x)); return r; }
#else
double ai_sqrt(double x) { if (x <= 0) return 0; double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
double ai_sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
double ai_cos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
double ai_atan2(double y, double x) { double r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
#endif

double ai_fabs(double x) { return x < 0 ? -x : x; }

// e^x: x = k ln2 + r with |r| <= ln2/2, e^r from its series, 2^k by
// squaring (no bit tricks on 64-bit integers: the same code everywhere)
double ai_exp(double x) {
    if (x > 700) x = 700;
    if (x < -700) return 0;
    const double LN2 = 0.69314718055994530942;
    int k = (int)(x / LN2 + (x < 0 ? -0.5 : 0.5));
    double r = x - k * LN2;
    double term = 1, sum = 1;
    for (int i = 1; i < 14; i++) { term *= r / i; sum += term; }
    double p = 1, b = 2;
    int n = k < 0 ? -k : k;
    while (n) { if (n & 1) p *= b; b *= b; n >>= 1; }
    return k < 0 ? sum / p : sum * p;
}

double ai_tanh(double x) {
    if (x > 20) return 1;
    if (x < -20) return -1;
    double e = ai_exp(2 * x);
    return (e - 1) / (e + 1);
}

// ============================================================================
// RANDOM NUMBERS (SplitMix32, as the library's rand, with its own state)
// ============================================================================
static unsigned ai_state = 0x1234567u;

void ai_seed(unsigned int seed) { ai_state = seed; ai_rand(); }

unsigned ai_rand(void) {
    unsigned z = (ai_state += 0x9e3779b9u);
    z = (z ^ (z >> 15)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
}

double ai_rand01(void) { return (ai_rand() >> 8) * (1.0 / 16777216.0); }

double ai_rand_range(double lo, double hi) { return lo + (hi - lo) * ai_rand01(); }

// Twelve uniform numbers less six: close enough to a normal one (the sum's
// tails stop at 6, which weights do not miss), and no logarithm needed
double ai_rand_gauss(void) {
    double s = 0;
    for (int i = 0; i < 12; i++) s += ai_rand01();
    return s - 6;
}

static int rand_int(int n) { return n > 0 ? (int)(ai_rand() % (unsigned)n) : 0; }

// ============================================================================
// ACTIVATIONS
// ============================================================================
double ai_activate(int act, double x) {
    switch (act) {
    case AI_SIGMOID:      return 1 / (1 + ai_exp(-x));
    case AI_NEAT_SIGMOID: return 1 / (1 + ai_exp(-4.9 * x));
    case AI_TANH:         return ai_tanh(x);
    case AI_RELU:         return x > 0 ? x : 0;
    case AI_LEAKY_RELU:   return x > 0 ? x : 0.01 * x;
    default:              return x;
    }
}

// The derivative, from the output y (what backpropagation has at hand)
static double derive(int act, double y) {
    switch (act) {
    case AI_SIGMOID:      return y * (1 - y);
    case AI_NEAT_SIGMOID: return 4.9 * y * (1 - y);
    case AI_TANH:         return 1 - y * y;
    case AI_RELU:         return y > 0 ? 1 : 0;
    case AI_LEAKY_RELU:   return y > 0 ? 1 : 0.01;
    default:              return 1;
    }
}

// ============================================================================
// TEXT FILES: a growing buffer to write, a reader of numbers
// ============================================================================
typedef struct { char* s; int n, cap; } sbuf_t;

static int sb_put(sbuf_t* b, const char* t) {
    int len = strlen(t);
    if (b->n + len + 1 > b->cap) {
        int c = b->cap ? b->cap : 256;
        while (c < b->n + len + 1) c *= 2;
        char* p = realloc(b->s, c);
        if (!p) return 0;
        b->s = p; b->cap = c;
    }
    memcpy(b->s + b->n, t, len + 1);
    b->n += len;
    return 1;
}

static void sb_num(sbuf_t* b, double v) {
    char t[40];
    snprintf(t, sizeof t, " %.10g", v);
    sb_put(b, t);
}

static void sb_int(sbuf_t* b, int v) {
    char t[16];
    snprintf(t, sizeof t, " %d", v);
    sb_put(b, t);
}

static int write_file(const char* path, sbuf_t* b) {
    if (!b->s) return 0;
#ifdef AI_HOST
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(b->s, 1, b->n, f);
    fclose(f);
#else
    save_file(path, b->s, b->n);
#endif
    return 1;
}

// The whole file, with a 0 at the end (NULL if it cannot be read)
static char* read_file(const char* path) {
#ifdef AI_HOST
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = malloc(n + 1);
    if (!s) { fclose(f); return 0; }
    n = fread(s, 1, n, f);
    s[n] = 0;
    fclose(f);
    return s;
#else
    uint32_t size = 0;
    char probe[4];
    if (load_file_part(path, probe, 0, 1, &size) < 0 || size == 0) return 0;
    char* s = malloc(size + 1);
    if (!s) return 0;
    int got = load_file_part(path, s, 0, size, &size);
    if (got < 0) { free(s); return 0; }
    s[got] = 0;
    return s;
#endif
}

// Words and numbers one after the other (strtod is not in the library)
typedef struct { const char* p; int bad; } reader_t;

static void skip_space(reader_t* r) { while (*r->p == ' ' || *r->p == '\n' || *r->p == '\r' || *r->p == '\t') r->p++; }

static int read_word(reader_t* r, const char* w) {
    skip_space(r);
    int n = strlen(w);
    if (strncmp(r->p, w, n) != 0) { r->bad = 1; return 0; }
    r->p += n;
    return 1;
}

static double read_num(reader_t* r) {
    skip_space(r);
    const char* p = r->p;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (!((*p >= '0' && *p <= '9') || *p == '.')) { r->bad = 1; return 0; }
    double v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (*p == '.') {
        p++;
        double f = 0.1;
        while (*p >= '0' && *p <= '9') { v += (*p++ - '0') * f; f *= 0.1; }
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        int eneg = 0, e = 0;
        if (*p == '-') { eneg = 1; p++; } else if (*p == '+') p++;
        while (*p >= '0' && *p <= '9') e = e * 10 + (*p++ - '0');
        while (e-- > 0) v = eneg ? v / 10 : v * 10;
    }
    r->p = p;
    return neg ? -v : v;
}

static int read_int(reader_t* r) { double v = read_num(r); return (int)(v < 0 ? v - 0.5 : v + 0.5); }

// ============================================================================
// FEED-FORWARD NETWORKS
// ============================================================================
static void* zalloc(int bytes) {
    void* p = malloc(bytes > 0 ? bytes : 1);
    if (p) memset(p, 0, bytes > 0 ? bytes : 1);
    return p;
}

ai_net_t* ai_net_new(int layers, const int* sizes, int hidden_act, int out_act) {
    if (layers < 2) return 0;
    ai_net_t* n = zalloc(sizeof(ai_net_t));
    if (!n) return 0;
    n->layers = layers;
    n->size = zalloc(layers * sizeof(int));
    n->act = zalloc(layers * sizeof(int));
    n->w = zalloc(layers * sizeof(double*));
    n->dw = zalloc(layers * sizeof(double*));
    n->out = zalloc(layers * sizeof(double*));
    n->delta = zalloc(layers * sizeof(double*));
    n->rate = 0.5;
    n->momentum = 0.9;
    if (!n->size || !n->act || !n->w || !n->dw || !n->out || !n->delta) { ai_net_free(n); return 0; }
    for (int l = 0; l < layers; l++) {
        n->size[l] = sizes[l] > 0 ? sizes[l] : 1;
        n->act[l] = l == layers - 1 ? out_act : hidden_act;
        n->out[l] = zalloc(n->size[l] * sizeof(double));
        n->delta[l] = zalloc(n->size[l] * sizeof(double));
        if (!n->out[l] || !n->delta[l]) { ai_net_free(n); return 0; }
        if (l) {
            int k = n->size[l] * (n->size[l - 1] + 1);
            n->w[l] = zalloc(k * sizeof(double));
            n->dw[l] = zalloc(k * sizeof(double));
            if (!n->w[l] || !n->dw[l]) { ai_net_free(n); return 0; }
        }
    }
    ai_net_randomize(n);
    return n;
}

void ai_net_free(ai_net_t* n) {
    if (!n) return;
    for (int l = 0; l < n->layers; l++) {
        if (n->w) free(n->w[l]);
        if (n->dw) free(n->dw[l]);
        if (n->out) free(n->out[l]);
        if (n->delta) free(n->delta[l]);
    }
    free(n->size); free(n->act); free(n->w); free(n->dw); free(n->out); free(n->delta);
    free(n);
}

// Uniform in +-sqrt(6 / (in + out)) (Glorot): neither saturated nor dead
void ai_net_randomize(ai_net_t* n) {
    for (int l = 1; l < n->layers; l++) {
        int in = n->size[l - 1], out = n->size[l];
        double r = ai_sqrt(6.0 / (in + out));
        int k = out * (in + 1);
        for (int i = 0; i < k; i++) {
            n->w[l][i] = ai_rand_range(-r, r);
            n->dw[l][i] = 0;
        }
        // the biases start at 0
        for (int j = 0; j < out; j++) n->w[l][j * (in + 1) + in] = 0;
    }
}

const double* ai_net_run(ai_net_t* n, const double* in) {
    memcpy(n->out[0], in, n->size[0] * sizeof(double));
    for (int l = 1; l < n->layers; l++) {
        int ni = n->size[l - 1];
        const double* x = n->out[l - 1];
        for (int j = 0; j < n->size[l]; j++) {
            const double* w = n->w[l] + j * (ni + 1);
            double s = w[ni];
            for (int i = 0; i < ni; i++) s += w[i] * x[i];
            n->out[l][j] = ai_activate(n->act[l], s);
        }
    }
    return n->out[n->layers - 1];
}

double ai_net_train(ai_net_t* n, const double* in, const double* target) {
    ai_net_run(n, in);
    int L = n->layers - 1;
    double err = 0;
    for (int j = 0; j < n->size[L]; j++) {
        double y = n->out[L][j], e = y - target[j];
        err += e * e;
        n->delta[L][j] = e * derive(n->act[L], y);
    }
    // the errors backwards, layer by layer
    for (int l = L - 1; l >= 1; l--) {
        int ni = n->size[l];
        for (int i = 0; i < ni; i++) {
            double s = 0;
            for (int j = 0; j < n->size[l + 1]; j++) s += n->w[l + 1][j * (ni + 1) + i] * n->delta[l + 1][j];
            n->delta[l][i] = s * derive(n->act[l], n->out[l][i]);
        }
    }
    // then every weight, with momentum
    for (int l = 1; l <= L; l++) {
        int ni = n->size[l - 1];
        for (int j = 0; j < n->size[l]; j++) {
            double d = n->delta[l][j];
            double* w = n->w[l] + j * (ni + 1);
            double* dw = n->dw[l] + j * (ni + 1);
            for (int i = 0; i <= ni; i++) {
                double x = i < ni ? n->out[l - 1][i] : 1;
                double c = -n->rate * d * x + n->momentum * dw[i];
                w[i] += c;
                dw[i] = c;
            }
        }
    }
    return err / n->size[L];
}

double ai_net_error(ai_net_t* n, const double* in, const double* target, int count) {
    int ni = n->size[0], no = n->size[n->layers - 1];
    double err = 0;
    for (int k = 0; k < count; k++) {
        const double* y = ai_net_run(n, in + k * ni);
        for (int j = 0; j < no; j++) { double e = y[j] - target[k * no + j]; err += e * e; }
    }
    return count ? err / (count * no) : 0;
}

int ai_net_save(const ai_net_t* n, const char* path) {
    sbuf_t b = { 0, 0, 0 };
    sb_put(&b, "AINET 1\nlayers"); sb_int(&b, n->layers);
    sb_put(&b, "\nsizes"); for (int l = 0; l < n->layers; l++) sb_int(&b, n->size[l]);
    sb_put(&b, "\nacts"); for (int l = 0; l < n->layers; l++) sb_int(&b, n->act[l]);
    sb_put(&b, "\nrate"); sb_num(&b, n->rate);
    sb_put(&b, "\nmomentum"); sb_num(&b, n->momentum);
    for (int l = 1; l < n->layers; l++) {
        int ni = n->size[l - 1];
        for (int j = 0; j < n->size[l]; j++) {
            sb_put(&b, "\nw");
            for (int i = 0; i <= ni; i++) sb_num(&b, n->w[l][j * (ni + 1) + i]);
        }
    }
    sb_put(&b, "\n");
    int ok = write_file(path, &b);
    free(b.s);
    return ok;
}

ai_net_t* ai_net_load(const char* path) {
    char* text = read_file(path);
    if (!text) return 0;
    reader_t r = { text, 0 };
    ai_net_t* n = 0;
    read_word(&r, "AINET"); read_int(&r);
    read_word(&r, "layers");
    int L = read_int(&r);
    if (r.bad || L < 2) goto out;
    {
        int* sizes = zalloc(L * sizeof(int));
        int* acts = zalloc(L * sizeof(int));
        read_word(&r, "sizes");
        for (int l = 0; l < L; l++) sizes[l] = read_int(&r);
        read_word(&r, "acts");
        for (int l = 0; l < L; l++) acts[l] = read_int(&r);
        if (!r.bad) n = ai_net_new(L, sizes, acts[0], acts[L - 1]);
        if (n) for (int l = 0; l < L; l++) n->act[l] = acts[l];
        free(sizes); free(acts);
    }
    if (!n) goto out;
    read_word(&r, "rate"); n->rate = read_num(&r);
    read_word(&r, "momentum"); n->momentum = read_num(&r);
    for (int l = 1; l < L && !r.bad; l++) {
        int ni = n->size[l - 1];
        for (int j = 0; j < n->size[l]; j++) {
            read_word(&r, "w");
            for (int i = 0; i <= ni; i++) n->w[l][j * (ni + 1) + i] = read_num(&r);
        }
    }
    if (r.bad) { ai_net_free(n); n = 0; }
out:
    free(text);
    return n;
}

// ============================================================================
// NEAT: GENOMES
// ============================================================================
static ai_genome_t* genome_new(int inputs, int outputs, int hidden_act, int output_act) {
    ai_genome_t* g = zalloc(sizeof(ai_genome_t));
    if (!g) return 0;
    g->inputs = inputs; g->outputs = outputs;
    g->hidden_act = hidden_act; g->output_act = output_act;
    return g;
}

void ai_genome_free(ai_genome_t* g) {
    if (!g) return;
    free(g->nodes);
    free(g->conns);
    free(g);
}

ai_genome_t* ai_genome_copy(const ai_genome_t* s) {
    ai_genome_t* g = zalloc(sizeof(ai_genome_t));
    if (!g) return 0;
    *g = *s;
    g->cap_nodes = s->n_nodes ? s->n_nodes : 1;
    g->cap_conns = s->n_conns ? s->n_conns : 1;
    g->nodes = malloc(g->cap_nodes * sizeof(ai_node_gene_t));
    g->conns = malloc(g->cap_conns * sizeof(ai_conn_gene_t));
    if (!g->nodes || !g->conns) { ai_genome_free(g); return 0; }
    memcpy(g->nodes, s->nodes, s->n_nodes * sizeof(ai_node_gene_t));
    memcpy(g->conns, s->conns, s->n_conns * sizeof(ai_conn_gene_t));
    return g;
}

static int has_node(const ai_genome_t* g, int id) {
    for (int i = 0; i < g->n_nodes; i++) if (g->nodes[i].id == id) return 1;
    return 0;
}

static int add_node_gene(ai_genome_t* g, int id, int type) {
    if (g->n_nodes == g->cap_nodes) {
        int c = g->cap_nodes ? g->cap_nodes * 2 : 16;
        ai_node_gene_t* p = realloc(g->nodes, c * sizeof(ai_node_gene_t));
        if (!p) return 0;
        g->nodes = p; g->cap_nodes = c;
    }
    g->nodes[g->n_nodes].id = id;
    g->nodes[g->n_nodes].type = type;
    g->n_nodes++;
    return 1;
}

// Kept in the order of the innovation numbers (new ones are usually the
// highest: they go at the end)
static int add_conn_gene(ai_genome_t* g, int in, int out, double w, int enabled, int innov) {
    if (g->n_conns == g->cap_conns) {
        int c = g->cap_conns ? g->cap_conns * 2 : 16;
        ai_conn_gene_t* p = realloc(g->conns, c * sizeof(ai_conn_gene_t));
        if (!p) return 0;
        g->conns = p; g->cap_conns = c;
    }
    int at = g->n_conns;
    while (at > 0 && g->conns[at - 1].innov > innov) at--;
    memmove(g->conns + at + 1, g->conns + at, (g->n_conns - at) * sizeof(ai_conn_gene_t));
    ai_conn_gene_t* c = &g->conns[at];
    c->in = in; c->out = out; c->weight = w; c->enabled = enabled; c->innov = innov;
    g->n_conns++;
    return 1;
}

int ai_genome_hidden(const ai_genome_t* g) {
    int n = 0;
    for (int i = 0; i < g->n_nodes; i++) if (g->nodes[i].type == AI_NODE_HIDDEN) n++;
    return n;
}

int ai_genome_enabled(const ai_genome_t* g) {
    int n = 0;
    for (int i = 0; i < g->n_conns; i++) if (g->conns[i].enabled) n++;
    return n;
}

double ai_genome_distance(const ai_neat_config_t* cfg, const ai_genome_t* a, const ai_genome_t* b) {
    int i = 0, j = 0, disjoint = 0, excess = 0, match = 0;
    double wdiff = 0;
    while (i < a->n_conns && j < b->n_conns) {
        int ia = a->conns[i].innov, ib = b->conns[j].innov;
        if (ia == ib) { wdiff += ai_fabs(a->conns[i].weight - b->conns[j].weight); match++; i++; j++; }
        else if (ia < ib) { disjoint++; i++; }
        else { disjoint++; j++; }
    }
    excess = (a->n_conns - i) + (b->n_conns - j);
    int n = a->n_conns > b->n_conns ? a->n_conns : b->n_conns;
    double N = n < 20 ? 1 : n;
    return cfg->c1 * excess / N + cfg->c2 * disjoint / N + cfg->c3 * (match ? wdiff / match : 0);
}

// ============================================================================
// NEAT: INNOVATIONS
// A hash table (kind, a, b) -> number, doubled when half full. Kind 0: the
// connection a -> b, its innovation number; kind 1: the connection with
// innovation a split, the id of the new node.
// ============================================================================
static unsigned inn_hash(int kind, int a, int b) {
    unsigned h = (unsigned)kind * 0x9e3779b1u ^ (unsigned)a * 0x85ebca6bu ^ (unsigned)b * 0xc2b2ae35u;
    return h ^ (h >> 16);
}

static int inn_find(ai_neat_t* p, int kind, int a, int b, int* val) {
    if (!p->inn_cap) return 0;
    unsigned m = p->inn_cap - 1, i = inn_hash(kind, a, b) & m;
    while (p->inn_keys[i * 3] != -1) {
        int* k = &p->inn_keys[i * 3];
        if (k[0] == kind && k[1] == a && k[2] == b) { *val = p->inn_vals[i]; return 1; }
        i = (i + 1) & m;
    }
    return 0;
}

static void inn_put(ai_neat_t* p, int kind, int a, int b, int val);

static int inn_grow(ai_neat_t* p) {
    int oc = p->inn_cap, nc = oc ? oc * 2 : 1024;
    int* ok = p->inn_keys; int* ov = p->inn_vals;
    p->inn_keys = malloc(nc * 3 * sizeof(int));
    p->inn_vals = malloc(nc * sizeof(int));
    if (!p->inn_keys || !p->inn_vals) {
        free(p->inn_keys); free(p->inn_vals);
        p->inn_keys = ok; p->inn_vals = ov;
        return 0;
    }
    for (int i = 0; i < nc; i++) p->inn_keys[i * 3] = -1;
    p->inn_cap = nc; p->inn_n = 0;
    for (int i = 0; i < oc; i++)
        if (ok[i * 3] != -1) inn_put(p, ok[i * 3], ok[i * 3 + 1], ok[i * 3 + 2], ov[i]);
    free(ok); free(ov);
    return 1;
}

static void inn_put(ai_neat_t* p, int kind, int a, int b, int val) {
    if ((p->inn_n + 1) * 2 > p->inn_cap && !inn_grow(p)) return;
    unsigned m = p->inn_cap - 1, i = inn_hash(kind, a, b) & m;
    while (p->inn_keys[i * 3] != -1) i = (i + 1) & m;
    p->inn_keys[i * 3] = kind; p->inn_keys[i * 3 + 1] = a; p->inn_keys[i * 3 + 2] = b;
    p->inn_vals[i] = val;
    p->inn_n++;
}

static int conn_innov(ai_neat_t* p, int in, int out) {
    int v;
    if (inn_find(p, 0, in, out, &v)) return v;
    v = p->next_innov++;
    inn_put(p, 0, in, out, v);
    return v;
}

// ============================================================================
// NEAT: MUTATIONS
// ============================================================================
static double clampw(const ai_neat_config_t* c, double w) {
    return w > c->weight_max ? c->weight_max : (w < -c->weight_max ? -c->weight_max : w);
}

static void mutate_weights(ai_neat_t* p, ai_genome_t* g) {
    const ai_neat_config_t* c = &p->cfg;
    for (int i = 0; i < g->n_conns; i++) {
        if (ai_rand01() < c->p_perturb) g->conns[i].weight += ai_rand_gauss() * c->weight_power;
        else g->conns[i].weight = ai_rand_range(-2, 2);
        g->conns[i].weight = clampw(c, g->conns[i].weight);
    }
}

// Is there a way from a to b along the connections (enabled or not: a
// disabled one may come back)? For networks without loops.
static int reaches(const ai_genome_t* g, int a, int b, int* stack, char* seen, int* ids) {
    // seen[] and ids[] index the genome's nodes by position
    int top = 0;
    for (int i = 0; i < g->n_nodes; i++) seen[i] = 0;
    for (int i = 0; i < g->n_nodes; i++) if (ids[i] == a) { stack[top++] = i; seen[i] = 1; }
    while (top) {
        int k = stack[--top];
        if (ids[k] == b) return 1;
        for (int c = 0; c < g->n_conns; c++) {
            if (g->conns[c].in != ids[k]) continue;
            for (int i = 0; i < g->n_nodes; i++)
                if (!seen[i] && ids[i] == g->conns[c].out) { seen[i] = 1; stack[top++] = i; }
        }
    }
    return 0;
}

static void mutate_add_conn(ai_neat_t* p, ai_genome_t* g) {
    int n = g->n_nodes;
    if (n < 2) return;
    int* stack = malloc(n * sizeof(int));
    int* ids = malloc(n * sizeof(int));
    char* seen = malloc(n);
    if (!stack || !ids || !seen) { free(stack); free(ids); free(seen); return; }
    for (int i = 0; i < n; i++) ids[i] = g->nodes[i].id;
    for (int tries = 0; tries < 30; tries++) {
        ai_node_gene_t* a = &g->nodes[rand_int(n)];
        ai_node_gene_t* b = &g->nodes[rand_int(n)];
        if (b->type == AI_NODE_INPUT || b->type == AI_NODE_BIAS) continue;
        if (!p->cfg.recurrent) {
            if (a->type == AI_NODE_OUTPUT || a->id == b->id) continue;
            if (reaches(g, b->id, a->id, stack, seen, ids)) continue;     // would make a loop
        }
        int exists = 0;
        for (int c = 0; c < g->n_conns; c++)
            if (g->conns[c].in == a->id && g->conns[c].out == b->id) { exists = 1; break; }
        if (exists) continue;
        add_conn_gene(g, a->id, b->id, ai_rand_range(-1, 1), 1, conn_innov(p, a->id, b->id));
        break;
    }
    free(stack); free(ids); free(seen);
}

static void mutate_add_node(ai_neat_t* p, ai_genome_t* g) {
    int en = ai_genome_enabled(g);
    if (!en) return;
    int pick = rand_int(en), k = -1;
    for (int c = 0; c < g->n_conns; c++) if (g->conns[c].enabled && pick-- == 0) { k = c; break; }
    if (k < 0) return;
    ai_conn_gene_t old = g->conns[k];
    // the same split in two genomes makes the same node...
    int id;
    if (!inn_find(p, 1, old.innov, 0, &id)) {
        id = p->next_node_id++;
        inn_put(p, 1, old.innov, 0, id);
    }
    // ...unless this genome already has it (the connection was split,
    // enabled again and split again): then a node of its own
    if (has_node(g, id)) id = p->next_node_id++;
    if (!add_node_gene(g, id, AI_NODE_HIDDEN)) return;
    g->conns[k].enabled = 0;
    add_conn_gene(g, old.in, id, 1.0, 1, conn_innov(p, old.in, id));
    add_conn_gene(g, id, old.out, old.weight, 1, conn_innov(p, id, old.out));
}

static void mutate_toggle(ai_genome_t* g) {
    if (!g->n_conns) return;
    ai_conn_gene_t* c = &g->conns[rand_int(g->n_conns)];
    c->enabled = !c->enabled;
}

static void mutate(ai_neat_t* p, ai_genome_t* g) {
    const ai_neat_config_t* c = &p->cfg;
    if (ai_rand01() < c->p_add_node) mutate_add_node(p, g);
    else if (ai_rand01() < c->p_add_conn) mutate_add_conn(p, g);
    else {
        if (ai_rand01() < c->p_weights) mutate_weights(p, g);
        if (ai_rand01() < c->p_toggle) mutate_toggle(g);
    }
}

// ============================================================================
// NEAT: CROSSOVER
// Genes lined up by innovation number: matching ones from either parent at
// random, the others (disjoint and excess) from the fitter one. A gene
// disabled in either parent stays disabled three times out of four.
// ============================================================================
static ai_genome_t* crossover(const ai_genome_t* a, const ai_genome_t* b) {
    if (b->fitness > a->fitness || (b->fitness == a->fitness && b->n_conns < a->n_conns)) {
        const ai_genome_t* t = a; a = b; b = t;
    }
    ai_genome_t* g = genome_new(a->inputs, a->outputs, a->hidden_act, a->output_act);
    if (!g) return 0;
    for (int i = 0; i < a->n_nodes; i++) add_node_gene(g, a->nodes[i].id, a->nodes[i].type);
    int j = 0;
    for (int i = 0; i < a->n_conns; i++) {
        const ai_conn_gene_t* ca = &a->conns[i];
        while (j < b->n_conns && b->conns[j].innov < ca->innov) j++;
        ai_conn_gene_t c = *ca;
        if (j < b->n_conns && b->conns[j].innov == ca->innov) {
            const ai_conn_gene_t* cb = &b->conns[j];
            if (ai_rand() & 1) c.weight = cb->weight;
            if (!ca->enabled || !cb->enabled) c.enabled = ai_rand01() >= 0.75;
        }
        add_conn_gene(g, c.in, c.out, c.weight, c.enabled, c.innov);
    }
    return g;
}

// ============================================================================
// NEAT: THE POPULATION
// ============================================================================
void ai_neat_defaults(ai_neat_config_t* c, int inputs, int outputs, int population) {
    memset(c, 0, sizeof *c);
    c->population = population;
    c->inputs = inputs; c->outputs = outputs;
    c->hidden_act = AI_NEAT_SIGMOID;
    c->output_act = AI_NEAT_SIGMOID;
    c->recurrent = 0;
    c->c1 = 1.0; c->c2 = 1.0; c->c3 = 0.4;
    c->threshold = 3.0;
    c->target_species = population >= 50 ? 8 : 4;
    c->p_weights = 0.8;
    c->p_perturb = 0.9;
    c->weight_power = 0.5;
    c->weight_max = 8.0;
    c->p_add_node = 0.03;
    c->p_add_conn = 0.08;
    c->p_toggle = 0.02;
    c->p_crossover = 0.75;
    c->p_interspecies = 0.01;
    c->survival = 0.2;
    c->stagnation = 15;
    c->elitism = 1;
}

ai_neat_t* ai_neat_new(const ai_neat_config_t* cfg) {
    ai_neat_t* p = zalloc(sizeof(ai_neat_t));
    if (!p) return 0;
    p->cfg = *cfg;
    if (p->cfg.population < 2) p->cfg.population = 2;
    p->n = p->cfg.population;
    p->genomes = zalloc(p->n * sizeof(ai_genome_t*));
    if (!p->genomes) { free(p); return 0; }
    int ni = cfg->inputs, no = cfg->outputs;
    // node ids: inputs 0..ni-1, the bias ni, outputs ni+1..ni+no
    p->next_node_id = ni + 1 + no;
    p->best_fitness = -1e300;
    // the first generation: every input and the bias joined to every
    // output, the same genes with weights of their own
    for (int k = 0; k < p->n; k++) {
        ai_genome_t* g = genome_new(ni, no, cfg->hidden_act, cfg->output_act);
        if (!g) { ai_neat_free(p); return 0; }
        for (int i = 0; i < ni; i++) add_node_gene(g, i, AI_NODE_INPUT);
        add_node_gene(g, ni, AI_NODE_BIAS);
        for (int o = 0; o < no; o++) add_node_gene(g, ni + 1 + o, AI_NODE_OUTPUT);
        for (int o = 0; o < no; o++)
            for (int i = 0; i <= ni; i++)
                add_conn_gene(g, i, ni + 1 + o, ai_rand_range(-1, 1), 1, conn_innov(p, i, ni + 1 + o));
        p->genomes[k] = g;
    }
    return p;
}

static void species_free(ai_species_t* s) {
    ai_genome_free(s->rep);
    free(s->members);
}

void ai_neat_free(ai_neat_t* p) {
    if (!p) return;
    for (int i = 0; i < p->n; i++) ai_genome_free(p->genomes[i]);
    free(p->genomes);
    for (int i = 0; i < p->n_species; i++) species_free(&p->species[i]);
    free(p->species);
    ai_genome_free(p->best);
    free(p->inn_keys); free(p->inn_vals);
    free(p);
}

static int species_add_member(ai_species_t* s, int idx) {
    if (s->n_members == s->cap_members) {
        int c = s->cap_members ? s->cap_members * 2 : 8;
        int* m = realloc(s->members, c * sizeof(int));
        if (!m) return 0;
        s->members = m; s->cap_members = c;
    }
    s->members[s->n_members++] = idx;
    return 1;
}

static ai_species_t* species_new(ai_neat_t* p, const ai_genome_t* rep) {
    if (p->n_species == p->cap_species) {
        int c = p->cap_species ? p->cap_species * 2 : 8;
        ai_species_t* s = realloc(p->species, c * sizeof(ai_species_t));
        if (!s) return 0;
        p->species = s; p->cap_species = c;
    }
    ai_species_t* s = &p->species[p->n_species++];
    memset(s, 0, sizeof *s);
    s->id = p->next_species_id++;
    s->rep = ai_genome_copy(rep);
    s->best = -1e300;
    return s;
}

static void species_remove(ai_neat_t* p, int k) {
    species_free(&p->species[k]);
    p->species[k] = p->species[--p->n_species];
}

// Members sorted by fitness, the best first (insertion sort: a species is
// small, and qsort is not in the library)
static void sort_members(ai_neat_t* p, ai_species_t* s) {
    for (int i = 1; i < s->n_members; i++) {
        int m = s->members[i], j = i;
        while (j > 0 && p->genomes[s->members[j - 1]]->fitness < p->genomes[m]->fitness) {
            s->members[j] = s->members[j - 1];
            j--;
        }
        s->members[j] = m;
    }
}

static void speciate(ai_neat_t* p) {
    for (int s = 0; s < p->n_species; s++) p->species[s].n_members = 0;
    for (int i = 0; i < p->n; i++) {
        ai_genome_t* g = p->genomes[i];
        int found = -1;
        for (int s = 0; s < p->n_species; s++)
            if (ai_genome_distance(&p->cfg, g, p->species[s].rep) < p->cfg.threshold) { found = s; break; }
        if (found < 0) {
            if (!species_new(p, g)) found = 0;
            else found = p->n_species - 1;
        }
        species_add_member(&p->species[found], i);
        g->species = p->species[found].id;
    }
    for (int s = 0; s < p->n_species; )
        if (!p->species[s].n_members) species_remove(p, s); else s++;
    // move the threshold towards the number of species wanted
    if (p->cfg.target_species > 0) {
        if (p->n_species < p->cfg.target_species) p->cfg.threshold -= 0.1;
        else if (p->n_species > p->cfg.target_species) p->cfg.threshold += 0.1;
        if (p->cfg.threshold < 0.3) p->cfg.threshold = 0.3;
    }
}

void ai_neat_epoch(ai_neat_t* p) {
    const ai_neat_config_t* c = &p->cfg;
    int n = p->n;

    // the generation's numbers, and the best genome ever
    double minf = 1e300, sum = 0;
    int bi = 0;
    for (int i = 0; i < n; i++) {
        double f = p->genomes[i]->fitness;
        if (f < minf) minf = f;
        if (f > p->genomes[bi]->fitness) bi = i;
        sum += f;
    }
    p->gen_best = p->genomes[bi]->fitness;
    p->gen_mean = sum / n;
    if (!p->best || p->gen_best > p->best_fitness) {
        ai_genome_free(p->best);
        p->best = ai_genome_copy(p->genomes[bi]);
        p->best_fitness = p->gen_best;
    }

    speciate(p);

    // stagnation: species that stopped improving die, the best two never
    for (int s = 0; s < p->n_species; s++) {
        ai_species_t* sp = &p->species[s];
        sort_members(p, sp);
        double top = p->genomes[sp->members[0]]->fitness;
        if (top > sp->best) { sp->best = top; sp->since = 0; } else sp->since++;
    }
    if (p->n_species > 2) {
        // the two best species by their record
        int a = -1, b = -1;
        for (int s = 0; s < p->n_species; s++) {
            if (a < 0 || p->species[s].best > p->species[a].best) { b = a; a = s; }
            else if (b < 0 || p->species[s].best > p->species[b].best) b = s;
        }
        int ida = p->species[a].id, idb = p->species[b].id;
        for (int s = 0; s < p->n_species; ) {
            ai_species_t* sp = &p->species[s];
            if (sp->since >= c->stagnation && sp->id != ida && sp->id != idb) species_remove(p, s);
            else s++;
        }
    }

    // fitness sharing: each genome's fitness (shifted to start at 0)
    // divided by the size of its species; the offspring follow the sums
    double total = 0;
    for (int s = 0; s < p->n_species; s++) {
        ai_species_t* sp = &p->species[s];
        sp->adjusted_sum = 0;
        for (int m = 0; m < sp->n_members; m++) {
            ai_genome_t* g = p->genomes[sp->members[m]];
            g->adjusted = (g->fitness - minf + 1e-6) / sp->n_members;
            sp->adjusted_sum += g->adjusted;
        }
        total += sp->adjusted_sum;
    }
    int given = 0, bestsp = 0;
    for (int s = 0; s < p->n_species; s++) {
        ai_species_t* sp = &p->species[s];
        sp->offspring = total > 0 ? (int)(n * sp->adjusted_sum / total) : n / p->n_species;
        given += sp->offspring;
        if (sp->adjusted_sum > p->species[bestsp].adjusted_sum) bestsp = s;
    }
    if (p->n_species) p->species[bestsp].offspring += n - given;

    // the next generation
    ai_genome_t** next = zalloc(n * sizeof(ai_genome_t*));
    if (!next) return;
    int k = 0;
    // the best of this generation always goes on unchanged
    next[k++] = ai_genome_copy(p->genomes[bi]);
    for (int s = 0; s < p->n_species && k < n; s++) {
        ai_species_t* sp = &p->species[s];
        int want = sp->offspring;
        if (sp->members[0] == bi) want--;            // already copied
        // the champion of a large species, unchanged
        for (int e = 0; e < c->elitism && want > 0 && sp->n_members >= 5 && k < n; e++) {
            if (sp->members[e] == bi) continue;
            next[k++] = ai_genome_copy(p->genomes[sp->members[e]]);
            want--;
        }
        int pool = (int)(sp->n_members * c->survival + 0.999);
        if (pool < 1) pool = 1;
        if (pool > sp->n_members) pool = sp->n_members;
        for (; want > 0 && k < n; want--) {
            ai_genome_t* mum = p->genomes[sp->members[rand_int(pool)]];
            ai_genome_t* child;
            if (ai_rand01() < c->p_crossover) {
                ai_genome_t* dad;
                if (ai_rand01() < c->p_interspecies && p->n_species > 1) {
                    ai_species_t* o = &p->species[rand_int(p->n_species)];
                    dad = p->genomes[o->members[0]];
                } else dad = p->genomes[sp->members[rand_int(pool)]];
                child = crossover(mum, dad);
                if (child && ai_rand01() < 0.8) mutate(p, child);
            } else {
                child = ai_genome_copy(mum);
                if (child) mutate(p, child);
            }
            if (!child) break;
            child->species = sp->id;
            next[k++] = child;
        }
    }
    // rounding, or out of memory: copies of the best mutated
    while (k < n) {
        ai_genome_t* g = ai_genome_copy(p->genomes[bi]);
        if (!g) break;
        mutate(p, g);
        next[k++] = g;
    }

    // new representatives: a random member of the old generation
    for (int s = 0; s < p->n_species; s++) {
        ai_species_t* sp = &p->species[s];
        ai_genome_t* r = ai_genome_copy(p->genomes[sp->members[rand_int(sp->n_members)]]);
        if (r) { ai_genome_free(sp->rep); sp->rep = r; }
    }
    for (int i = 0; i < n; i++) ai_genome_free(p->genomes[i]);
    free(p->genomes);
    p->genomes = next;
    p->n = k;
    for (int i = 0; i < k; i++) { next[i]->fitness = 0; next[i]->adjusted = 0; }
    p->generation++;
}

// ============================================================================
// rtNEAT: ONE GENOME AT A TIME
// The genomes keep their species id between calls; the members' lists are
// made again from those ids at every call (populations in real time are
// small). The representatives are refreshed whenever every genome is
// placed again, so the species follow their members as they change.
// ============================================================================
static int species_index(ai_neat_t* p, int id) {
    for (int s = 0; s < p->n_species; s++) if (p->species[s].id == id) return s;
    return -1;
}

// The first species close enough to g, or a new one with g as representative
static int rt_place(ai_neat_t* p, ai_genome_t* g) {
    for (int s = 0; s < p->n_species; s++)
        if (ai_genome_distance(&p->cfg, g, p->species[s].rep) < p->cfg.threshold) {
            g->species = p->species[s].id;
            return s;
        }
    ai_species_t* sp = species_new(p, g);
    if (!sp) { g->species = p->n_species ? p->species[0].id : 0; return p->n_species ? 0 : -1; }
    g->species = sp->id;
    return p->n_species - 1;
}

// Members from the genomes' ids; species left empty go away
static void rt_members(ai_neat_t* p) {
    for (int s = 0; s < p->n_species; s++) p->species[s].n_members = 0;
    for (int i = 0; i < p->n; i++) {
        int s = species_index(p, p->genomes[i]->species);
        if (s < 0) s = rt_place(p, p->genomes[i]);
        if (s >= 0) species_add_member(&p->species[s], i);
    }
    for (int s = 0; s < p->n_species; )
        if (!p->species[s].n_members) species_remove(p, s); else s++;
}

int ai_rtneat_replace(ai_neat_t* p, const char* ready) {
    const ai_neat_config_t* c = &p->cfg;
    int n = p->n;
    if (!p->n_species) speciate(p);
    rt_members(p);

    // the shift that makes every fitness start at 0, and the best ever
    double minf = 1e300;
    int nready = 0;
    for (int i = 0; i < n; i++) {
        if (ready && !ready[i]) continue;
        double f = p->genomes[i]->fitness;
        if (f < minf) minf = f;
        nready++;
        if (!p->best || f > p->best_fitness) {
            ai_genome_t* b = ai_genome_copy(p->genomes[i]);
            if (b) { ai_genome_free(p->best); p->best = b; p->best_fitness = f; }
        }
    }
    if (!nready) return -1;

    // the worst: its fitness shared by the size of its species
    int worst = -1;
    double wadj = 0;
    for (int i = 0; i < n; i++) {
        if (ready && !ready[i]) continue;
        ai_genome_t* g = p->genomes[i];
        int s = species_index(p, g->species);
        int size = s >= 0 ? p->species[s].n_members : 1;
        g->adjusted = (g->fitness - minf + 1e-6) / size;
        if (worst < 0 || g->adjusted < wadj) { worst = i; wadj = g->adjusted; }
    }

    // the parent species: its members evaluated long enough, the worst
    // left out; chosen with probability following their mean fitness
    double total = 0;
    for (int s = 0; s < p->n_species; s++) {
        ai_species_t* sp = &p->species[s];
        double sum = 0;
        int cnt = 0;
        for (int m = 0; m < sp->n_members; m++) {
            int i = sp->members[m];
            if (i == worst || (ready && !ready[i])) continue;
            sum += p->genomes[i]->fitness - minf + 1e-6;
            cnt++;
        }
        sp->adjusted_sum = cnt ? sum / cnt : 0;
        sp->offspring = cnt;                   // here: members that may breed
        total += sp->adjusted_sum;
    }
    int ps = -1;
    if (total > 0) {
        double r = ai_rand01() * total;
        for (int s = 0; s < p->n_species; s++) {
            if (!p->species[s].offspring) continue;
            ps = s;
            r -= p->species[s].adjusted_sum;
            if (r < 0) break;
        }
    }

    // the parents: the best members of that species (or, with nobody else
    // ready, the worst's own genome copied and mutated)
    ai_genome_t* child = 0;
    if (ps >= 0) {
        ai_species_t* sp = &p->species[ps];
        sort_members(p, sp);
        int* pool = malloc(sp->n_members * sizeof(int));
        int np = 0;
        if (pool) {
            for (int m = 0; m < sp->n_members; m++) {
                int i = sp->members[m];
                if (i != worst && (!ready || ready[i])) pool[np++] = i;
            }
            int keep = (int)(np * c->survival + 0.999);
            if (keep < 2) keep = 2;
            if (keep < np) np = keep;
            ai_genome_t* mum = p->genomes[pool[rand_int(np)]];
            if (ai_rand01() < c->p_crossover) {
                ai_genome_t* dad = p->genomes[pool[rand_int(np)]];
                if (ai_rand01() < c->p_interspecies && p->n_species > 1) {
                    ai_species_t* o = &p->species[rand_int(p->n_species)];
                    dad = p->genomes[o->members[0]];
                }
                child = crossover(mum, dad);
                if (child && ai_rand01() < 0.8) mutate(p, child);
            } else {
                child = ai_genome_copy(mum);
                if (child) mutate(p, child);
            }
            free(pool);
        }
    }
    if (!child) {
        child = ai_genome_copy(p->genomes[worst]);
        if (!child) return -1;                      // out of memory: nothing changes
        mutate(p, child);
    }
    child->fitness = 0;
    child->adjusted = 0;
    ai_genome_free(p->genomes[worst]);
    p->genomes[worst] = child;
    rt_place(p, child);
    rt_members(p);
    p->births++;

    // now and then: the threshold towards the species wanted, everybody
    // placed again, new representatives
    int every = n / 4 > 0 ? n / 4 : 1;
    if (++p->rt_adjust >= every) {
        p->rt_adjust = 0;
        speciate(p);
        for (int s = 0; s < p->n_species; s++) {
            ai_species_t* sp = &p->species[s];
            ai_genome_t* r = ai_genome_copy(p->genomes[sp->members[rand_int(sp->n_members)]]);
            if (r) { ai_genome_free(sp->rep); sp->rep = r; }
        }
    }
    return worst;
}

// ============================================================================
// NEAT: SAVING AND LOADING A GENOME
// ============================================================================
int ai_genome_save(const ai_genome_t* g, const char* path) {
    sbuf_t b = { 0, 0, 0 };
    sb_put(&b, "AINEAT 1\ninputs"); sb_int(&b, g->inputs);
    sb_put(&b, "\noutputs"); sb_int(&b, g->outputs);
    sb_put(&b, "\nacts"); sb_int(&b, g->hidden_act); sb_int(&b, g->output_act);
    sb_put(&b, "\nfitness"); sb_num(&b, g->fitness);
    sb_put(&b, "\nnodes"); sb_int(&b, g->n_nodes);
    for (int i = 0; i < g->n_nodes; i++) {
        sb_put(&b, "\nn"); sb_int(&b, g->nodes[i].id); sb_int(&b, g->nodes[i].type);
    }
    sb_put(&b, "\nconns"); sb_int(&b, g->n_conns);
    for (int i = 0; i < g->n_conns; i++) {
        const ai_conn_gene_t* c = &g->conns[i];
        sb_put(&b, "\nc"); sb_int(&b, c->in); sb_int(&b, c->out); sb_num(&b, c->weight);
        sb_int(&b, c->enabled); sb_int(&b, c->innov);
    }
    sb_put(&b, "\n");
    int ok = write_file(path, &b);
    free(b.s);
    return ok;
}

ai_genome_t* ai_genome_load(const char* path) {
    char* text = read_file(path);
    if (!text) return 0;
    reader_t r = { text, 0 };
    read_word(&r, "AINEAT"); read_int(&r);
    read_word(&r, "inputs"); int ni = read_int(&r);
    read_word(&r, "outputs"); int no = read_int(&r);
    read_word(&r, "acts"); int ha = read_int(&r), oa = read_int(&r);
    ai_genome_t* g = r.bad ? 0 : genome_new(ni, no, ha, oa);
    if (!g) { free(text); return 0; }
    read_word(&r, "fitness"); g->fitness = read_num(&r);
    read_word(&r, "nodes");
    int nn = read_int(&r);
    for (int i = 0; i < nn && !r.bad; i++) {
        read_word(&r, "n");
        int id = read_int(&r), type = read_int(&r);
        add_node_gene(g, id, type);
    }
    read_word(&r, "conns");
    int nc = read_int(&r);
    for (int i = 0; i < nc && !r.bad; i++) {
        read_word(&r, "c");
        int in = read_int(&r), out = read_int(&r);
        double w = read_num(&r);
        int en = read_int(&r), innov = read_int(&r);
        add_conn_gene(g, in, out, w, en, innov);
    }
    free(text);
    if (r.bad) { ai_genome_free(g); return 0; }
    return g;
}

// ============================================================================
// NEAT: THE NETWORK OF A GENOME
// Neurons in an order where each comes after the ones feeding it (Kahn's
// topological sort over the enabled connections); neurons left in a loop
// follow by id. Each run computes them in that order: a connection from a
// neuron not yet computed reads its value of the previous run, which is
// how recurrent networks remember.
// ============================================================================
ai_nnet_t* ai_genome_net(const ai_genome_t* g) {
    ai_nnet_t* t = zalloc(sizeof(ai_nnet_t));
    if (!t) return 0;
    int n = g->n_nodes;
    t->n = n; t->inputs = g->inputs; t->outputs = g->outputs;
    t->hidden_act = g->hidden_act; t->output_act = g->output_act;
    t->type = zalloc(n * sizeof(int));
    t->order = zalloc(n * sizeof(int));
    t->value = zalloc(n * sizeof(double));
    t->sum = zalloc(n * sizeof(double));
    t->in_start = zalloc((n + 1) * sizeof(int));
    t->in_from = zalloc((g->n_conns + 1) * sizeof(int));
    t->in_w = zalloc((g->n_conns + 1) * sizeof(double));
    t->outv = zalloc((g->outputs + 1) * sizeof(double));
    int* idx_of = 0;
    int* indeg = zalloc(n * sizeof(int));
    int* to = zalloc((g->n_conns + 1) * sizeof(int));
    char* done = zalloc(n);
    int maxid = 0;
    for (int i = 0; i < n; i++) if (g->nodes[i].id > maxid) maxid = g->nodes[i].id;
    idx_of = malloc((maxid + 1) * sizeof(int));
    if (!t->type || !t->order || !t->value || !t->sum || !t->in_start || !t->in_from ||
        !t->in_w || !t->outv || !idx_of || !indeg || !to || !done) {
        free(idx_of); free(indeg); free(to); free(done);
        ai_nnet_free(t);
        return 0;
    }
    for (int i = 0; i <= maxid; i++) idx_of[i] = -1;
    // the neurons in the genome's order: inputs, bias, outputs come first
    for (int i = 0; i < n; i++) { idx_of[g->nodes[i].id] = i; t->type[i] = g->nodes[i].type; }
    // incoming connections grouped by neuron (counting, then filling)
    int* fill = zalloc((n + 1) * sizeof(int));
    if (!fill) { free(idx_of); free(indeg); free(to); free(done); ai_nnet_free(t); return 0; }
    for (int c = 0; c < g->n_conns; c++) {
        const ai_conn_gene_t* cg = &g->conns[c];
        if (!cg->enabled) continue;
        int a = cg->in <= maxid ? idx_of[cg->in] : -1, b = cg->out <= maxid ? idx_of[cg->out] : -1;
        if (a < 0 || b < 0) continue;
        t->in_start[b + 1]++;
    }
    for (int i = 0; i < n; i++) t->in_start[i + 1] += t->in_start[i];
    for (int c = 0; c < g->n_conns; c++) {
        const ai_conn_gene_t* cg = &g->conns[c];
        if (!cg->enabled) continue;
        int a = cg->in <= maxid ? idx_of[cg->in] : -1, b = cg->out <= maxid ? idx_of[cg->out] : -1;
        if (a < 0 || b < 0) continue;
        int at = t->in_start[b] + fill[b]++;
        t->in_from[at] = a;
        t->in_w[at] = cg->weight;
        if (a != b) indeg[b]++;
    }
    free(fill);
    // Kahn: a queue in order[] itself
    int head = 0, tail = 0;
    for (int i = 0; i < n; i++) if (!indeg[i]) { t->order[tail++] = i; done[i] = 1; }
    while (head < tail) {
        int k = t->order[head++];
        // every connection leaving k
        for (int b = 0; b < n; b++) {
            if (done[b]) continue;
            for (int e = t->in_start[b]; e < t->in_start[b + 1]; e++)
                if (t->in_from[e] == k && --indeg[b] == 0) { t->order[tail++] = b; done[b] = 1; }
        }
    }
    for (int i = 0; i < n; i++) if (!done[i]) t->order[tail++] = i;      // in a loop
    t->n_order = tail;
    free(idx_of); free(indeg); free(to); free(done);
    return t;
}

void ai_nnet_free(ai_nnet_t* t) {
    if (!t) return;
    free(t->type); free(t->order); free(t->value); free(t->sum);
    free(t->in_start); free(t->in_from); free(t->in_w); free(t->outv);
    free(t);
}

void ai_nnet_reset(ai_nnet_t* t) {
    for (int i = 0; i < t->n; i++) t->value[i] = 0;
}

const double* ai_nnet_run(ai_nnet_t* t, const double* in) {
    // a genome keeps its inputs, the bias and the outputs at the start of
    // its node list (inputs 0.., bias, outputs): the same indices here
    for (int i = 0; i < t->inputs && i < t->n; i++) t->value[i] = in[i];
    for (int k = 0; k < t->n_order; k++) {
        int i = t->order[k];
        int ty = t->type[i];
        if (ty == AI_NODE_INPUT) continue;
        if (ty == AI_NODE_BIAS) { t->value[i] = 1; continue; }
        double s = 0;
        for (int e = t->in_start[i]; e < t->in_start[i + 1]; e++) s += t->value[t->in_from[e]] * t->in_w[e];
        t->sum[i] = s;
        t->value[i] = ai_activate(ty == AI_NODE_OUTPUT ? t->output_act : t->hidden_act, s);
    }
    for (int o = 0; o < t->outputs; o++) {
        int i = t->inputs + 1 + o;
        t->outv[o] = i < t->n ? t->value[i] : 0;
    }
    return t->outv;
}
