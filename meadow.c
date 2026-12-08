// Third-Millennium Operating System - Meadow
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin, -DGFX_BACKBUFFER_PTR: it draws
// with gfx.c), installed as /apps/Meadow.edxi (the title is the file's
// name) with its icon in /system/icons/apps/Meadow/ (tools/meadow_icon.py).
//
// An ecosystem with rtNEAT (libai, ai_rtneat_replace): grass grows on a
// meadow, grazers eat it, hunters eat the grazers. Each kind is a
// population of its own, evolving while it lives: every 5 seconds of game
// the worst mind of each kind that has lived long enough makes room for a
// child of the better ones. How many there are is the ecology's business:
// well fed animals give birth, hungry ones die, and the populations rise
// and fall in turns (meadow_sim.h). On the right: how many grazers and
// hunters are alive, the births, the graph of both and of the grass, and
// the network of the animal chosen with the mouse.
//
// Layout A of three previews, chosen by the author (05-12-2026), as were
// the name and the animals. The numbers of meadow_sim.h were tuned on the
// Mac without a window:
//   clang -O2 -DAI_HOST -iquote antem_libc -iquote . test.c antem_libc/ai.c
// with a main() calling eco_init and eco_step.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "meadow_draw.h"

#define PANEL_W      360        // the column on the right
#define MARGIN       12
#define TOP_H        44         // the buttons above the meadow
#define LEGEND_H     28         // the legend under it
#define ANIMAL_FILE  "/apps/Meadow/animal.neat"

int main_win = 0;

static eco_t eco;
static int ready_ = 0;                      // eco is set up

static int paused = 0;
static int speed = 1;                       // 1, 2, 4, or 0: as fast as it goes
static double due = 0;                      // steps owed to the clock
static uint32_t last_tick = 0;
static int sel = -1, sel_id = 0;            // the animal whose network is shown
static int was_down = 0;
static int logged_min = 0;
static int want_save = 0, want_load = 0, want_restart = 0, want_quit = 0;

// Pixels: the meadow (the grass layer kept apart), the graph, the network
static uint32_t* mbg = 0;
static uint32_t* mbuf = 0;
static int mw = 0, mh = 0;
static int m_gen = -1;                      // the grass the layer shows
static uint32_t m_tick = 0;                 // when it was made
static uint32_t* gbuf = 0;
static int gw = 0, gh = 0, g_drawn = -1;
static uint32_t* bbuf = 0;
static int bw = 0, bh = 0;
static uint32_t* cbuf = 0;                  // the counters
static int cw_ = 0, ch_ = 0;
static uint32_t dots[3][12 * 12];           // grazers, hunters, grass

static void cmd_pause(void)   { paused = !paused; }
static void cmd_speed(void)   { speed = speed == 1 ? 2 : (speed == 2 ? 4 : (speed == 4 ? 0 : 1)); }
static void cmd_save(void)    { want_save = 1; }
static void cmd_load(void)    { want_load = 1; }
static void cmd_restart(void) { want_restart = 1; }
static void cmd_quit(void)    { want_quit = 1; }

static menu_item_t file_menu[] = {
    { "Save Animal...", cmd_save },
    { "Load Animal...", cmd_load },
    { "Start Again",    cmd_restart },
    { "Quit",           cmd_quit },
};

// ---------------------------------------------------------------------------
// The chosen animal
// ---------------------------------------------------------------------------
static void choose(int i) {
    sel = i;
    sel_id = i >= 0 ? eco.an[i].id : 0;
}

// The best living animal of a kind (judged ones first), -1 if none lives
static int kind_best(int kind) {
    int b = -1;
    for (int i = eco_first[kind]; i < eco_first[kind] + eco_max[kind]; i++) {
        const animal_t* k = &eco.an[i];
        if (!k->alive) continue;
        if (b < 0) { b = i; continue; }
        int rk = eco_ready(k), rb = eco_ready(&eco.an[b]);
        if (rk > rb || (rk == rb && eco_fitness(k) > eco_fitness(&eco.an[b]))) b = i;
    }
    return b;
}

// The chosen animal died or got a new mind: the best of its kind is shown
// instead (of the other kind if none of its own lives)
static void keep_choice(void) {
    if (sel >= 0 && eco.an[sel].alive && eco.an[sel].id == sel_id) return;
    int kind = sel >= 0 ? eco.an[sel].kind : ECO_HUNT;
    int b = kind_best(kind);
    if (b < 0) b = kind_best(1 - kind);
    choose(b);
}

static const ai_genome_t* sel_genome(void) {
    if (sel < 0) return 0;
    int kind = eco.an[sel].kind;
    return eco.pop[kind]->genomes[sel - eco_first[kind]];
}

// ---------------------------------------------------------------------------
// The meadow
// ---------------------------------------------------------------------------
static void meadow_reset(void) {
    if (ready_) eco_free(&eco);
    ready_ = eco_init(&eco, 0);
    g_drawn = -1;
    m_gen = -1;
    logged_min = 0;
    due = 0;
    sel = -1;
    if (ready_) keep_choice();
}

static int alive_of(int kind) {
    int n = 0;
    for (int i = eco_first[kind]; i < eco_first[kind] + eco_max[kind]; i++) n += eco.an[i].alive;
    return n;
}

// The steps the clock asks for: 60 a second times the speed, or at the
// fastest as many as fit in about 60 ms
static void advance(uint32_t now) {
    if (!ready_) return;
    if (paused) { last_tick = now; return; }
    if (speed == 0) {
        while (get_ticks() - now < 6)
            for (int i = 0; i < 10; i++) eco_step(&eco);
    } else {
        due += (double)(now - last_tick) * 60 / 100 * speed;
        int n = (int)due;
        if (n > 8 * speed) n = 8 * speed;       // a slow frame is not made up
        due -= (int)due;
        for (int i = 0; i < n; i++) eco_step(&eco);
    }
    last_tick = now;
    keep_choice();
    int min = (int)(eco.step / 3600);
    if (min >= logged_min + 10) {
        logged_min = min - min % 10;
        char line[120];
        snprintf(line, sizeof line, "meadow: %d min, grazers %d, hunters %d, births %d/%d, catches %d",
                 min, alive_of(ECO_PREY), alive_of(ECO_HUNT), eco.births[0], eco.births[1], eco.catches);
        print(line);                            // the kernel's log (dmesg)
    }
}

// ---------------------------------------------------------------------------
// Files: an animal's genome (its kind is in its number of inputs)
// ---------------------------------------------------------------------------
static void do_save(void) {
    if (sel < 0) return;
    char p[256];
    strcpy(p, ANIMAL_FILE);
    if (!gui_file_save("Save Animal", p, sizeof p)) return;
    ai_genome_t* g = (ai_genome_t*)sel_genome();
    g->fitness = eco_fitness(&eco.an[sel]);
    if (!ai_genome_save(g, p)) gui_message("Save Animal", "The file could not be written.");
}

static void do_load(void) {
    char p[256];
    strcpy(p, ANIMAL_FILE);
    if (!gui_file_open("Load Animal", p, sizeof p)) return;
    ai_genome_t* g = ai_genome_load(p);
    int kind = !g ? -1 : g->inputs == ECO_PREY_IN ? ECO_PREY : g->inputs == ECO_HUNT_IN ? ECO_HUNT : -1;
    if (kind < 0 || g->outputs != ECO_OUTPUTS) {
        ai_genome_free(g);
        gui_message("Load Animal", "That file is not an animal of Meadow.");
        return;
    }
    // it takes the place of its kind's worst, alive, and is shown
    int i = eco_put_genome(&eco, kind, g);
    ai_genome_free(g);
    if (i < 0) { gui_message("Load Animal", "Not enough memory."); return; }
    choose(i);
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
// A small glass ball, 12 x 12, straight alpha
static void make_dot(uint32_t* px, uint32_t color) {
    for (int y = 0; y < 12; y++)
        for (int x = 0; x < 12; x++) {
            double dx = x + 0.5 - 6, dy = y + 0.5 - 6;
            double c = 5.0 - ai_sqrt(dx * dx + dy * dy);
            if (c <= 0) { px[y * 12 + x] = 0; continue; }
            if (c > 1) c = 1;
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

// The three counters: glass displays with a name on the left and the
// number on the right, drawn into a picture of their own (gui_display's
// would count for the window's least size, and they follow its width:
// the window would grow at every frame)
static void counters(uint32_t* buf, int w, int h, const int* values) {
    static const char* names[3] = { "Grazers", "Hunters", "Births" };
    gfx_target_begin(buf, w, h, 0);             // with transparency: round corners
    int dw = (w - 16) / 3;
    for (int i = 0; i < 3; i++) {
        int x = i * (dw + 8), cw = i == 2 ? w - x : dw;
        draw_glass_display(x, 0, cw, h, 0xFF20404F);
        draw_prop_string(names[i], x + 10, (h - 16) / 2, 0xFF9CC4D8);
        char t[16];
        snprintf(t, sizeof t, "%d", values[i]);
        int tw = get_prop_string_width_bold(t);
        draw_prop_string_bold(t, x + cw - 10 - tw, (h - 16) / 2, 0xFFE6F7FF);
    }
    gfx_target_end();
}

int main(void) {
    if (gui_single_instance()) return 0;
    gui_set_window_size(980, 510);              // fits the Eee PC's 1024 x 600 too
    gui_set_window_min_size(880, 460);
    ai_seed(get_ticks() * 2654435761u + 1);
    td_out_names = eco_out_names;               // the network's labels
    td_out_n = ECO_OUTPUTS;
    td_pad = 8;
    meadow_reset();
    if (!ready_) { gui_message("Meadow", "Not enough memory for the meadow."); return 1; }
    make_dot(dots[0], ECO_PREY_INK);
    make_dot(dots[1], ECO_HUNT_INK);
    make_dot(dots[2], ECO_GRASS_INK);
    last_tick = get_ticks();

    while (!want_quit) {
        gui_poll_events();
        gui_set_context(main_win);
        if (want_save) { want_save = 0; do_save(); }
        if (want_load) { want_load = 0; do_load(); }
        if (want_restart) {
            want_restart = 0;
            if (gui_ask("Start Again", "Forget every animal and start a new meadow?")) meadow_reset();
            last_tick = get_ticks();
        }

        uint32_t now = get_ticks();
        advance(now);

        gui_clear();
        gui_menu("File", file_menu, 4);
        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int cw = ww - 8, ch = wh - 34;              // the room inside the window

        // the meadow: as big as fits left of the panel, over the legend
        int aw = cw - PANEL_W - 3 * MARGIN, ah = ch - TOP_H - LEGEND_H - MARGIN;
        int nmw = aw, nmh = aw * FIELD_H / FIELD_W;
        if (nmh > ah) { nmh = ah; nmw = ah * FIELD_W / FIELD_H; }
        if (nmw < 200) { nmw = 200; nmh = 200 * FIELD_H / FIELD_W; }
        int fx = MARGIN, fy = TOP_H;
        if (fit_buffer(&mbuf, &mw, &mh, nmw, nmh) > 0) {
            uint32_t* p = realloc(mbg, nmw * nmh * 4);
            if (p) mbg = p;
            m_gen = -1;
        }
        // the grass layer: again when the grass has grown or been eaten,
        // at most twice a second (it is the costliest drawing)
        if (mbg && eco.grass_gen != m_gen && (m_gen < 0 || now - m_tick >= 50)) {
            eco_meadow(&eco, mbg, mw, mh);
            m_gen = eco.grass_gen;
            m_tick = now;
        }

        // a click on an animal chooses it
        {
            int mx, my, down;
            get_mouse(&mx, &my, &down);
            if (down && !was_down) {
                int x = mx - fx, y = my - fy;
                if (x >= 0 && y >= 0 && x < mw && y < mh) {
                    int i = eco_animal_at(&eco, mw, x, y);
                    if (i >= 0) choose(i);
                }
            }
            was_down = down;
        }

        if (mbuf && mbg) {
            memcpy(mbuf, mbg, mw * mh * 4);
            eco_scene(&eco, mbuf, mw, mh, sel);
            gui_image_free(fx, fy, mw, mh, mbuf);
        }

        // the buttons and the clock above the meadow
        gui_action_button(ANCHOR_TL, fx, 10, 84, 25, BUTTON_DEFAULT, 0xFF000000, paused ? "Resume" : "Pause", cmd_pause);
        const char* sp = speed == 1 ? "Speed 1x" : speed == 2 ? "Speed 2x" : speed == 4 ? "Speed 4x" : "Speed max";
        gui_action_button(ANCHOR_TL, fx + 92, 10, 104, 25, BUTTON_DEFAULT, 0xFF000000, sp, cmd_speed);
        gui_action_button(ANCHOR_TL, fx + 204, 10, 104, 25, BUTTON_DEFAULT, 0xFF000000, "Start again", cmd_restart);
        {
            char st[32];
            int secs = (int)(eco.step / 60);
            snprintf(st, sizeof st, "%d:%02d", secs / 60, secs % 60);
            gui_text(ANCHOR_TL, fx + mw - get_prop_string_width(st), 14, st, 0xFF4A5566);
        }

        // the legend under the meadow
        {
            static const char* names[3] = { "Grazers", "Hunters", "Grass" };
            int ly = fy + mh + 8;
            for (int i = 0; i < 3; i++) {
                gui_image(fx + i * 90, ly + 3, 12, 12, dots[i]);
                gui_text(ANCHOR_TL, fx + i * 90 + 16, ly, names[i], 0xFF101418);
            }
            const char* hint = "Click an animal to see its mind";
            gui_text(ANCHOR_TL, fx + mw - get_prop_string_width(hint), ly, hint, 0xFF8A8F96);
        }

        // the panel: three counters, the graph, the chosen animal's network
        int px = fx + mw + MARGIN + 2, pw = cw - px - MARGIN;
        if (pw < PANEL_W - 2 * MARGIN) pw = PANEL_W - 2 * MARGIN;
        fit_buffer(&cbuf, &cw_, &ch_, pw, 36);
        if (cbuf) {
            int v[3] = { alive_of(ECO_PREY), alive_of(ECO_HUNT), eco.births[0] + eco.births[1] };
            counters(cbuf, cw_, ch_, v);
            gui_image_free(px, 10, cw_, ch_, cbuf);
        }

        int gy = 56, ngh = (ch - gy) / 3;
        if (ngh < 90) ngh = 90;
        int r = fit_buffer(&gbuf, &gw, &gh, pw, ngh);
        if (gbuf && (r > 0 || g_drawn != eco.n_hist)) { eco_graph(&eco, gbuf, gw, gh); g_drawn = eco.n_hist; }
        if (gbuf) gui_image_free(px, gy, gw, gh, gbuf);

        int ty = gy + ngh + 10;
        if (sel >= 0) {
            const animal_t* k = &eco.an[sel];
            char line[96];
            int life = k->lived / 60;
            if (k->kind == ECO_HUNT)
                snprintf(line, sizeof line, "Hunter #%d: %d s of life, %d eaten%s", k->id, life, k->eaten,
                         eco_ready(k) ? "" : ", too young to judge");
            else
                snprintf(line, sizeof line, "Grazer #%d: %d s of life, %d young%s", k->id, life, k->children,
                         eco_ready(k) ? "" : ", too young to judge");
            if (eco_ready(k)) {
                char f[24];
                snprintf(f, sizeof f, ", fitness %.1f", eco_fitness(k));
                strcat(line, f);
            }
            gui_text_bold(ANCHOR_TL, px, ty, line, 0xFF101418);
        } else
            gui_text_bold(ANCHOR_TL, px, ty, "Nobody is alive: newcomers are on their way", 0xFF101418);
        int nby = ty + 22, nbh = ch - nby - MARGIN;
        if (nbh < 120) nbh = 120;
        fit_buffer(&bbuf, &bw, &bh, pw, nbh);
        if (bbuf) {
            int kind = sel >= 0 ? eco.an[sel].kind : ECO_PREY;
            td_names = kind == ECO_HUNT ? eco_hunt_names : eco_prey_names;
            td_names_n = kind == ECO_HUNT ? ECO_HUNT_IN : ECO_PREY_IN;
            td_brain(sel_genome(), sel >= 0 ? eco.an[sel].brain : 0, bbuf, bw, bh, 1);
            gui_image_free(px, nby, bw, bh, bbuf);
        }

        // running, the next frame comes at once; paused, it waits a little
        gui_yield_timeout(paused ? 2 : 0);
    }
    return 0;
}
