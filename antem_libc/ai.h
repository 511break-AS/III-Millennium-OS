// Third-Millennium Operating System - libai, neural networks
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Two kinds of neural networks for apps (man ai):
//
//   - classic feed-forward networks (layers of neurons, every neuron of a
//     layer joined to every neuron of the next), trained with
//     backpropagation and momentum: ai_net_*
//   - NEAT, NeuroEvolution of Augmenting Topologies (Stanley and
//     Miikkulainen, 2002): a population of genomes whose networks grow
//     new neurons and connections as they evolve, generation after
//     generation, by the fitness the app gives them: ai_neat_*,
//     ai_genome_*, ai_nnet_*
//   - rtNEAT, the same genomes without generations: the worst one is
//     replaced by a child while the others go on (ai_rtneat_replace)
//
// No fixed limits: every list grows by doubling (malloc/realloc).
// Numbers are doubles, computed on the x87. The library also has the
// mathematical functions it needs (antem_libc's math.h is empty): ai_exp,
// ai_tanh, ai_sqrt, ai_sin, ai_cos, ai_atan2. Random numbers come from
// its own generator (ai_seed), so a run can be repeated.

#ifndef _ANTEM_AI_H
#define _ANTEM_AI_H

// ---------------------------------------------------------------------------
// Maths and random numbers
// ---------------------------------------------------------------------------
#define AI_PI 3.14159265358979323846

double ai_exp(double x);
double ai_tanh(double x);
double ai_sqrt(double x);
double ai_sin(double x);
double ai_cos(double x);
double ai_atan2(double y, double x);
double ai_fabs(double x);

void     ai_seed(unsigned int seed);   // the same seed, the same numbers
unsigned ai_rand(void);                // 32 random bits
double   ai_rand01(void);              // in [0, 1)
double   ai_rand_range(double lo, double hi);
double   ai_rand_gauss(void);          // normal: mean 0, deviation 1

// ---------------------------------------------------------------------------
// Activation functions
// ---------------------------------------------------------------------------
#define AI_LINEAR        0   // y = x
#define AI_SIGMOID       1   // y = 1 / (1 + e^-x), in (0, 1)
#define AI_TANH          2   // in (-1, 1)
#define AI_RELU          3   // y = max(0, x)
#define AI_LEAKY_RELU    4   // x, or 0.01 x below 0
#define AI_NEAT_SIGMOID  5   // 1 / (1 + e^(-4.9 x)): the steep one of NEAT's paper

double ai_activate(int act, double x);

// ---------------------------------------------------------------------------
// Feed-forward networks with backpropagation
// ---------------------------------------------------------------------------
typedef struct {
    int      layers;      // how many, the input layer included (at least 2)
    int*     size;        // neurons in each layer
    int*     act;         // activation of each layer (act[0] unused)
    double** w;           // w[l], l >= 1: size[l] rows of size[l-1] + 1
                          // weights, the last one the bias
    double** dw;          // the last change of each weight (momentum)
    double** out;         // the outputs of each layer, out[0] the inputs
    double** delta;       // the errors, while training
    double   rate;        // learning rate (default 0.5)
    double   momentum;    // (default 0.9)
} ai_net_t;

// layers: how many; sizes: neurons per layer, inputs first, outputs last.
// The hidden layers get hidden_act, the last one out_act. The weights
// start random (from ai_rand: call ai_seed first to repeat a run).
ai_net_t*     ai_net_new(int layers, const int* sizes, int hidden_act, int out_act);
void          ai_net_free(ai_net_t* net);
void          ai_net_randomize(ai_net_t* net);
// Runs the network: the outputs, size[layers-1] of them, valid until the
// next call
const double* ai_net_run(ai_net_t* net, const double* inputs);
// One step of backpropagation on one example: runs the network, compares
// with target, changes the weights. Returns the mean squared error it had
// before the change.
double        ai_net_train(ai_net_t* net, const double* inputs, const double* targets);
// The mean squared error over n examples (inputs and targets one after
// the other in two arrays), without training
double        ai_net_error(ai_net_t* net, const double* inputs, const double* targets, int n);
// Text files: 1 if saved/loaded
int           ai_net_save(const ai_net_t* net, const char* path);
ai_net_t*     ai_net_load(const char* path);

// ---------------------------------------------------------------------------
// NEAT
// ---------------------------------------------------------------------------
#define AI_NODE_INPUT   0
#define AI_NODE_BIAS    1     // always 1
#define AI_NODE_OUTPUT  2
#define AI_NODE_HIDDEN  3

typedef struct {
    int id;          // the same id in every genome means the same neuron
    int type;        // AI_NODE_...
} ai_node_gene_t;

typedef struct {
    int    in, out;  // node ids
    double weight;
    int    enabled;
    int    innov;    // innovation number: the same in every genome for the
                     // same connection, so genomes can be lined up
} ai_conn_gene_t;

typedef struct {
    ai_node_gene_t* nodes;    // inputs, bias, outputs, then the hidden ones
    int n_nodes, cap_nodes;
    ai_conn_gene_t* conns;    // kept sorted by innovation number
    int n_conns, cap_conns;
    int inputs, outputs;
    int hidden_act, output_act;
    double fitness;           // set by the app before ai_neat_epoch
    double adjusted;          // shared fitness (the library's)
    int species;              // the species' id
} ai_genome_t;

typedef struct {
    int    population;        // genomes per generation
    int    inputs, outputs;
    int    hidden_act, output_act;   // AI_NEAT_SIGMOID, AI_TANH...
    int    recurrent;         // 1: connections may make loops
    double c1, c2, c3;        // distance: excess, disjoint, weight difference
    double threshold;         // the distance that makes a new species
    int    target_species;    // threshold moves to keep about this many (0: fixed)
    double p_weights;         // chance a child's weights are mutated
    double p_perturb;         // each weight: nudged (else replaced)
    double weight_power;      // size of a nudge
    double weight_max;        // weights stay in [-max, max]
    double p_add_node, p_add_conn, p_toggle;
    double p_crossover;       // a child of two parents (else a copy mutated)
    double p_interspecies;    // the other parent from another species
    double survival;          // the part of each species that may breed
    int    stagnation;        // generations without improvement before a
                              // species dies (the best two never do)
    int    elitism;           // champions copied unchanged per species
                              // (species with at least 5 members)
} ai_neat_config_t;

typedef struct {
    int     id;
    ai_genome_t* rep;         // representative: a copy of a member
    int*    members;          // indices into the population
    int     n_members, cap_members;
    double  best;             // the best fitness it ever had
    int     since;            // generations since it improved
    double  adjusted_sum;
    int     offspring;
} ai_species_t;

typedef struct {
    ai_neat_config_t cfg;
    ai_genome_t**  genomes;   // the current generation, cfg.population of them
    int            n;
    ai_species_t*  species;
    int            n_species, cap_species;
    int            next_species_id;
    int            generation;   // 0 for the first
    int            next_node_id;
    int            next_innov;
    ai_genome_t*   best;      // a copy of the best genome ever seen
    double         best_fitness;
    double         gen_best;  // the best fitness of the last generation evaluated
    double         gen_mean;
    // innovations: (in, out) -> number, and a split connection -> new node
    int*  inn_keys;           // 3 ints per entry: kind, a, b
    int*  inn_vals;
    int   inn_n, inn_cap;
    // rtNEAT
    int   births;             // genomes replaced so far
    int   rt_adjust;          // births since the species were last reassigned
} ai_neat_t;

void       ai_neat_defaults(ai_neat_config_t* cfg, int inputs, int outputs, int population);
ai_neat_t* ai_neat_new(const ai_neat_config_t* cfg);
void       ai_neat_free(ai_neat_t* neat);
// The app sets neat->genomes[i]->fitness for every i (higher is better,
// any sign), then calls this: speciation, fitness sharing, reproduction.
// After it, neat->genomes is the next generation.
void       ai_neat_epoch(ai_neat_t* neat);
// rtNEAT, real-time NEAT (Stanley, Bryant and Miikkulainen, 2005): no
// generations. The genomes all live at once (in a game, on the field);
// the app keeps each one's fitness up to date, as a rate (points per
// time), and now and then calls this. Among the genomes evaluated long
// enough (ready[i] != 0; NULL: all of them) the worst by fitness shared
// within its species is removed; a parent species is chosen with a
// probability that follows its members' mean fitness; one child of it
// (crossover, or a mutated copy) takes the removed genome's place, in its
// species or a new one. Every population/4 births the threshold moves
// towards target_species and every genome is placed in a species again.
// Returns the index replaced (neat->genomes[i] is the child, fitness 0),
// or -1 if no genome was ready. neat->best keeps the best ever seen.
int        ai_rtneat_replace(ai_neat_t* neat, const char* ready);
// Compatibility distance between two genomes
double     ai_genome_distance(const ai_neat_config_t* cfg, const ai_genome_t* a, const ai_genome_t* b);

ai_genome_t* ai_genome_copy(const ai_genome_t* g);
void         ai_genome_free(ai_genome_t* g);
int          ai_genome_hidden(const ai_genome_t* g);       // hidden neurons
int          ai_genome_enabled(const ai_genome_t* g);      // enabled connections
int          ai_genome_save(const ai_genome_t* g, const char* path);
ai_genome_t* ai_genome_load(const char* path);

// A genome as a network that runs (the phenotype)
typedef struct {
    int     n;            // neurons
    int     inputs, outputs;
    int*    type;
    int*    order;        // the order they are computed in
    int     n_order;
    double* value;        // the last values: a loop reads the previous one
    double* sum;
    int*    in_start;     // incoming connections of each neuron in order
    int*    in_from;
    double* in_w;
    int     hidden_act, output_act;
    double* outv;         // the outputs
} ai_nnet_t;

ai_nnet_t*    ai_genome_net(const ai_genome_t* g);
void          ai_nnet_free(ai_nnet_t* net);
void          ai_nnet_reset(ai_nnet_t* net);   // forget the last values
const double* ai_nnet_run(ai_nnet_t* net, const double* inputs);

#endif
