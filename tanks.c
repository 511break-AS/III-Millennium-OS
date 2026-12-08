// Third-Millennium Operating System - Tanks
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin, -DGFX_BACKBUFFER_PTR: it draws
// with gfx.c), installed as /apps/tanks.edxi with its icon in
// /system/icons/apps/tanks/ (tools/tanks_icon.py).
//
// The demonstration of libai (antem_libc/ai.c): two small tanks seen from
// above learn to fight with NEAT. A population of genomes is trained in
// the background, a match at a time, without drawing (tanks_sim.h); every
// generation keeps its champion. Meanwhile the window shows a match
// between the last two champions, the red one the newest, so it can be
// seen how they get better: the generation, the best fitness and the
// species, a graph of the fitness of every generation and the red tank's
// network with its neurons lit while it plays (tanks_draw.h).
//
// The layout and the sand were chosen by the author among three previews
// (05-12-2026). Training without a window, on the Mac (the numbers of
// tanks_sim.h were tuned so):
//   clang -O2 -DAI_HOST -iquote antem_libc -iquote . train.c antem_libc/ai.c
// with a small main() calling tk_trainer_init and tk_train_one.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "tanks_draw.h"

#define POPULATION   60
#define PANEL_W      300        // the column on the right
#define MARGIN       12
#define TOP_H        40         // the names of the two tanks above the field
#define BOTTOM_H     48         // the buttons under it
#define CHAMP_FILE   "/apps/tanks/champion.neat"

int main_win = 0;

static trainer_t tr;
static int trained = 0;          // tr is ready

// The match on the screen
static match_t show;
static int show_on = 0;
static int show_red = -1, show_blue = -1;   // hall indices (-1: genome of the first generation)
static unsigned show_count = 0;             // matches shown
static uint32_t show_end_tick = 0;          // when the last one ended
static double show_due = 0;                 // steps owed to the clock
static uint32_t show_tick = 0;
static ai_genome_t* loaded = 0;             // a champion loaded from a file
static int loaded_in_hall = -1;

static int paused = 0;
static int speed = 1;                       // 1, 2, 4
static int want_save = 0, want_load = 0, want_unload = 0, want_restart = 0, want_quit = 0;

// Pixels: the field (background kept apart), the graph, the network
static uint32_t* fbg = 0;                   // the sand, made once per size
static uint32_t* fbuf = 0;
static int fw = 0, fh = 0;
static uint32_t* gbuf = 0;
static int gw = 0, gh = 0, g_drawn = -1;
static uint32_t* bbuf = 0;
static int bw = 0, bh = 0;
static uint32_t dot_red[12 * 12], dot_blue[12 * 12];

// Matches per second, for the panel
static unsigned rate_matches = 0;           // tr.matches at rate_tick
static uint32_t rate_tick = 0;
static int rate = 0;

static void cmd_pause(void)   { paused = !paused; }
static void cmd_speed(void)   { speed = speed >= 4 ? 1 : speed * 2; }
static void cmd_save(void)    { want_save = 1; }
static void cmd_load(void)    { want_load = 1; }
static void cmd_unload(void)  { want_unload = 1; }
static void cmd_restart(void) { want_restart = 1; }
static void cmd_quit(void)    { want_quit = 1; }

static menu_item_t file_menu[] = {
    { "Save Champion...", cmd_save },
    { "Load Champion...", cmd_load },
    { "Unload Champion",  cmd_unload },
    { "Start Again",      cmd_restart },
    { "Quit",             cmd_quit },
};

// ---------------------------------------------------------------------------
// The match on the screen
// ---------------------------------------------------------------------------
// The genomes of the match on the screen are kept here: the population's
// own are freed by every new generation
static ai_genome_t* show_g[2];

static const ai_genome_t* show_genome(int idx, int fallback) {
    if (idx >= 0 && idx < tr.n_hall) return tr.hall[idx];
    return tr.neat->genomes[fallback % tr.neat->n];
}

// A new match: the last champion (red) against the one before (blue), or a
// champion loaded from a file (red) against the last one
static void show_start(void) {
    if (show_on) tk_match_end(&show);
    show_on = 0;
    // the newest trained champion, and the one before it
    show_red = tr.n_hall - 1;
    while (show_red >= 0 && tr.hall_gen[show_red] == 0) show_red--;
    show_blue = show_red - 1;
    while (show_blue >= 0 && tr.hall_gen[show_blue] == 0) show_blue--;
    if (show_red < 0) show_blue = -2;                        // two of the first generation
    // a loaded champion plays red in every match, so its network is the
    // one shown, against the newest trained champion (05-12-2026: before,
    // it played blue every other match and its network never showed)
    if (loaded_in_hall >= 0) {
        show_blue = show_red < 0 ? -2 : show_red;
        show_red = loaded_in_hall;
    }
    for (int i = 0; i < 2; i++) {
        ai_genome_free(show_g[i]);
        show_g[i] = ai_genome_copy(show_genome(i ? show_blue : show_red, i));
    }
    if (show_g[0] && show_g[1] && tk_match_start(&show, show_g[0], show_g[1], 0)) {
        show_on = 1;
        show_count++;
    }
    show_due = 0;
}

static void show_advance(uint32_t now) {
    if (!show_on) { show_start(); show_tick = now; return; }
    if (show.over) {
        // a moment to see how it ended, then the next one
        if (now - show_end_tick > 150) { show_start(); show_tick = now; }
        return;
    }
    if (paused) { show_tick = now; return; }
    show_due += (double)(now - show_tick) * 60 / 100 * speed;   // 60 steps a second
    show_tick = now;
    int n = (int)show_due;
    if (n > 8 * speed) n = 8 * speed;
    show_due -= (int)show_due;
    for (int i = 0; i < n && !show.over; i++) tk_match_step(&show);
    if (show.over) show_end_tick = now;
}

static void gen_label(char* out, int size, int idx) {
    if (idx < 0 || idx >= tr.n_hall) snprintf(out, size, "First generation");
    else if (!tr.hall_gen[idx]) snprintf(out, size, "Loaded champion");
    else snprintf(out, size, "Generation %d champion", tr.hall_gen[idx]);
}

// ---------------------------------------------------------------------------
// Training
// ---------------------------------------------------------------------------
static void train_reset(void) {
    if (show_on) tk_match_end(&show);
    show_on = 0;
    if (trained) tk_trainer_free(&tr);
    trained = tk_trainer_init(&tr, POPULATION);
    loaded_in_hall = -1;
    g_drawn = -1;
    rate_matches = 0;
    show_count = 0;
    if (loaded && tk_hall_add(&tr, loaded, 0)) loaded_in_hall = tr.n_hall - 1;
}

// Pieces of matches until about 30 ms have gone, then back to the window
static void train_slice(uint32_t now) {
    if (!trained || paused) return;
    while (get_ticks() - now < 3) {
        int r = tk_train_some(&tr, 60);
        if (r < 0) break;                       // out of memory: try again later
        if (r > 0) {
            char line[96];
            snprintf(line, sizeof line, "tanks: generation %d, best %.1f, mean %.1f, species %d",
                     tr.n_hist, tr.best_hist[tr.n_hist - 1], tr.mean_hist[tr.n_hist - 1],
                     tr.species_hist[tr.n_hist - 1]);
            print(line);                        // the kernel's log (dmesg)
            break;                              // a new champion: show it soon
        }
    }
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
static void do_save(void) {
    int k = tr.n_hall - 1;
    while (k >= 0 && !tr.hall_gen[k]) k--;
    if (k < 0) { gui_message("Save Champion", "No generation has finished yet."); return; }
    char p[256];
    strcpy(p, CHAMP_FILE);
    if (!gui_file_save("Save Champion", p, sizeof p)) return;
    if (!ai_genome_save(tr.hall[k], p)) gui_message("Save Champion", "The file could not be written.");
}

static void do_load(void) {
    char p[256];
    strcpy(p, CHAMP_FILE);
    if (!gui_file_open("Load Champion", p, sizeof p)) return;
    ai_genome_t* g = ai_genome_load(p);
    if (!g || g->inputs != TK_INPUTS || g->outputs != TK_OUTPUTS) {
        ai_genome_free(g);
        gui_message("Load Champion", "That file is not a champion of Tanks.");
        return;
    }
    ai_genome_free(loaded);
    loaded = g;
    // it joins the hall of fame: the population trains against it too,
    // and every other match on the screen is against it
    if (tk_hall_add(&tr, loaded, 0)) loaded_in_hall = tr.n_hall - 1;
    show_start();
}

// Back to the trained champions on the screen; the loaded one stays in the
// hall of fame as an opponent until Start Again
static void do_unload(void) {
    if (!loaded) { gui_message("Unload Champion", "No champion is loaded."); return; }
    ai_genome_free(loaded);
    loaded = 0;
    loaded_in_hall = -1;
    show_start();
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
// A small glass ball of the team's colour, 12 x 12, straight alpha
static void make_dot(uint32_t* px, uint32_t color) {
    for (int y = 0; y < 12; y++)
        for (int x = 0; x < 12; x++) {
            double dx = x + 0.5 - 6, dy = y + 0.5 - 6;
            double c = 5.0 - ai_sqrt(dx * dx + dy * dy);
            if (c <= 0) { px[y * 12 + x] = 0; continue; }
            if (c > 1) c = 1;
            // darker at the bottom, a highlight up left
            uint32_t k = td_shade(color, -(int)(dy * 6));
            double hx = x + 0.5 - 4.6, hy = y + 0.5 - 4.2;
            double h = 1.8 - ai_sqrt(hx * hx + hy * hy);
            if (h > 0) k = td_mix(k, 0xFFFFFFFF, (int)(h > 1 ? 190 : h * 190));
            px[y * 12 + x] = ((uint32_t)(c * 255) << 24) | (k & 0xFFFFFF);
        }
}

static int fit_buffer(uint32_t** buf, int* bw_, int* bh_, int w, int h) {
    if (w == *bw_ && h == *bh_ && *buf) return 0;
    uint32_t* p = realloc(*buf, w * h * 4);
    if (!p) return -1;
    *buf = p; *bw_ = w; *bh_ = h;
    return 1;
}

// The field is never narrower than the row of buttons beside it plus the
// line of text at the row's end, at its longest (06-12-2026: a narrow field
// put that text over Start again). The window's least size is worked out
// from it, so the panel at its right is never cut either.
static int field_least(void) {
    return 426 + 16 + get_prop_string_width("Match 99999, 9999 s");
}

int main(void) {
    if (gui_single_instance()) return 0;
    gui_set_window_size(908, 470);              // fits the Eee PC's 1024 x 600 too
    // the least field (field_least) with the panel's least width beside it
    gui_set_window_min_size(8 + MARGIN + field_least() + MARGIN + 200 + MARGIN,
                            34 + TOP_H + field_least() * FIELD_H / FIELD_W + BOTTOM_H);
    ai_seed(get_ticks() * 2654435761u + 1);
    train_reset();
    if (!trained) { gui_message("Tanks", "Not enough memory to train."); return 1; }
    make_dot(dot_red, 0xFFE2402C);
    make_dot(dot_blue, 0xFF2F7FE0);
    rate_tick = get_ticks();

    while (!want_quit) {
        gui_poll_events();
        gui_set_context(main_win);
        if (want_save) { want_save = 0; do_save(); }
        if (want_load) { want_load = 0; do_load(); }
        if (want_unload) { want_unload = 0; do_unload(); }
        if (want_restart) {
            want_restart = 0;
            if (gui_ask("Start Again", "Forget every generation and train a new population?")) train_reset();
        }

        uint32_t now = get_ticks();
        train_slice(now);
        now = get_ticks();
        show_advance(now);
        if (now - rate_tick >= 100) {
            rate = (int)((tr.matches - rate_matches) * 100 / (now - rate_tick));
            rate_matches = tr.matches;
            rate_tick = now;
        }

        gui_clear();
        gui_menu("File", file_menu, 5);
        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int cw = ww - 8, ch = wh - 34;              // the room inside the window

        // the field: as big as fits left of the panel, in the arena's shape
        int aw = cw - PANEL_W - 3 * MARGIN, ah = ch - TOP_H - BOTTOM_H;
        int nfw = aw, nfh = aw * FIELD_H / FIELD_W;
        if (nfh > ah) { nfh = ah; nfw = ah * FIELD_W / FIELD_H; }
        // never narrower than its row of buttons and text (field_least)
        int least = field_least();
        if (nfw < least) { nfw = least; nfh = least * FIELD_H / FIELD_W; }
        int fx = MARGIN, fy = TOP_H;
        if (fit_buffer(&fbuf, &fw, &fh, nfw, nfh) > 0) {
            uint32_t* p = realloc(fbg, nfw * nfh * 4);
            if (p) { fbg = p; td_field_background(fbg, fw, fh, FIELD_SAND); }
        }
        if (fbuf && fbg) {
            memcpy(fbuf, fbg, fw * fh * 4);
            if (show_on) td_scene(&show, fbuf, fw, fh, FIELD_SAND);
            gui_image_free(fx, fy, fw, fh, fbuf);
        }

        // who plays
        char red[48], blue[48];
        gen_label(red, sizeof red, show_red);
        gen_label(blue, sizeof blue, show_blue);
        gui_image(fx + 2, 13, 12, 12, dot_red);
        gui_text_bold(ANCHOR_TL, fx + 20, 11, red, 0xFF101418);
        int bwid = get_prop_string_width_bold(blue);
        gui_text_bold(ANCHOR_TL, fx + fw - 20 - bwid, 11, blue, 0xFF101418);
        gui_image(fx + fw - 14, 13, 12, 12, dot_blue);
        gui_text(ANCHOR_TL, fx + fw / 2 - 6, 11, "vs", 0xFF4A5566);

        // the buttons
        int by = fy + fh + 12;
        gui_action_button(ANCHOR_TL, fx, by, 90, 25, BUTTON_DEFAULT, 0xFF000000, paused ? "Resume" : "Pause", cmd_pause);
        const char* sp = speed == 1 ? "Speed 1x" : (speed == 2 ? "Speed 2x" : "Speed 4x");
        gui_action_button(ANCHOR_TL, fx + 100, by, 96, 25, BUTTON_DEFAULT, 0xFF000000, sp, cmd_speed);
        gui_action_button(ANCHOR_TL, fx + 206, by, 100, 25, BUTTON_DEFAULT, 0xFF000000, "Save best", cmd_save);
        gui_action_button(ANCHOR_TL, fx + 316, by, 110, 25, BUTTON_DEFAULT, 0xFF000000, "Start again", cmd_restart);
        {
            char st[48];
            if (show_on) snprintf(st, sizeof st, "Match %u, %d s", show_count, show.step / 60);
            else st[0] = 0;
            gui_text(ANCHOR_TL, fx + fw - get_prop_string_width(st), by + 4, st, 0xFF4A5566);
        }

        // the panel
        int px = fx + fw + MARGIN, pw = cw - px - MARGIN;
        if (pw < 200) pw = 200;
        char num[48];
        gui_text_bold(ANCHOR_TL, px, 11, "Generation", 0xFF101418);
        snprintf(num, sizeof num, "%d", tr.n_hist + 1);
        // filling across: its right side does not count for the window's
        // minimum size (which would grow with it at every frame)
        gui_display(ANCHOR_FILL_H, px, 34, MARGIN, 48, 0xFF20404F, 0xFFE6F7FF, num);
        if (tr.n_hist) snprintf(num, sizeof num, "Best fitness  %.1f", tr.best_hist[tr.n_hist - 1]);
        else snprintf(num, sizeof num, "Best fitness  -");
        gui_text(ANCHOR_TL, px, 90, num, 0xFF101418);
        snprintf(num, sizeof num, "Species  %d", tr.n_hist ? tr.species_hist[tr.n_hist - 1] : 1);
        {
            // at the panel's right edge, so a narrow window does not cut it
            int sx = cw - MARGIN - get_prop_string_width(num);
            int least = px + get_prop_string_width("Best fitness  999.9") + 12;
            gui_text(ANCHOR_TL, sx < least ? least : (sx > px + 170 ? px + 170 : sx), 90, num, 0xFF101418);
        }
        if (paused) snprintf(num, sizeof num, "Training paused");
        else snprintf(num, sizeof num, "Training: %d matches a second", rate);
        gui_text(ANCHOR_TL, px, 110, num, 0xFF4A5566);

        int ngh = 72;                   // shorter: the network needs the rows (15 inputs)
        int r = fit_buffer(&gbuf, &gw, &gh, pw, ngh);
        if (gbuf && (r > 0 || g_drawn != tr.n_hist)) { td_graph(&tr, gbuf, gw, gh); g_drawn = tr.n_hist; }
        if (gbuf) gui_image_free(px, 134, gw, gh, gbuf);

        int nbh = ch - 214 - 12;
        if (nbh < 120) nbh = 120;
        fit_buffer(&bbuf, &bw, &bh, pw, nbh);
        if (bbuf) {
            const ai_genome_t* g = show_on ? show_g[0] : 0;
            td_brain(g, show_on ? show.brain[0] : 0, bbuf, bw, bh, 1);
            gui_image_free(px, 214, bw, bh, bbuf);
        }

        // while training, the frame comes as soon as the slice is done;
        // paused, it waits a little for the mouse
        gui_yield_timeout(paused ? 2 : 0);
    }
    return 0;
}
