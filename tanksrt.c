// Third-Millennium Operating System - TanksRT
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Built by build_apps.sh (header_gui.bin, -DGFX_BACKBUFFER_PTR: it draws
// with gfx.c), installed as /apps/TanksRT.edxi (the title is the file's name, as
// ID3's) with its icon in /system/icons/apps/TanksRT/ (tools/tanksrt_icon.py).
//
// Tanks with rtNEAT (libai, ai_rtneat_replace): eight red tanks and eight
// blue ones fight on one field, each team a population of its own. There
// are no generations and nothing trains out of sight: what is on the
// screen is the evolution. A destroyed tank comes back after a moment;
// every 10 seconds of game the worst tank of each team that has lived at
// least 40 seconds makes room for a child of its team's better ones
// (tanksrt_sim.h). On the right the two teams' lists (fitness, and a pie
// that fills while a tank is too young to be judged), the network of the
// tank chosen with the mouse; under the field the graph of both teams.
//
// Layout B of three previews, chosen by the author (05-12-2026). The
// numbers of tanksrt_sim.h were tuned on the Mac without a window:
//   clang -O2 -DAI_HOST -iquote antem_libc -iquote . test.c antem_libc/ai.c
// with a main() calling rt_arena_init and rt_step.

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/string.h"
#include "tanksrt_draw.h"

#define PANEL_W      372        // the column on the right
#define MARGIN       12
#define TOP_H        40         // the buttons above the field
#define ROSTER_H     144        // a team's list: 8 rows of 17, and the frame
                                // (low: the network needs the room, 20 inputs)
#define TANK_FILE    "/apps/TanksRT/tank.neat"

int main_win = 0;

static arena_t ar;
static int ready_ = 0;                      // ar is set up

static int paused = 0;
static int speed = 1;                       // 1, 2, 4, or 0: as fast as it goes
static double due = 0;                      // steps owed to the clock
static uint32_t last_tick = 0;
static int sel = -1, sel_id = 0;            // the tank whose network is shown
static int order[2][RT_TEAM];               // the lists' rows: tank indices
static int was_down = 0;
static int logged_min = 0;
static int want_save = 0, want_load = 0, want_restart = 0, want_quit = 0;

// Pixels: the field (background kept apart), the graph, lists, network
static uint32_t* fbg = 0;
static uint32_t* fbuf = 0;
static int fw = 0, fh = 0;
static uint32_t* gbuf = 0;
static int gw = 0, gh = 0, g_drawn = -1;
static uint32_t* rbuf[2] = { 0, 0 };
static int rw_[2] = { 0, 0 }, rh_[2] = { 0, 0 };
static uint32_t* bbuf = 0;
static int bw = 0, bh = 0;
static uint32_t dot_red[12 * 12], dot_blue[12 * 12];

static void cmd_pause(void)   { paused = !paused; }
static void cmd_speed(void)   { speed = speed == 1 ? 2 : (speed == 2 ? 4 : (speed == 4 ? 0 : 1)); }
static void cmd_save(void)    { want_save = 1; }
static void cmd_load(void)    { want_load = 1; }
static void cmd_restart(void) { want_restart = 1; }
static void cmd_quit(void)    { want_quit = 1; }

static menu_item_t file_menu[] = {
    { "Save Tank...",  cmd_save },
    { "Load Tank...",  cmd_load },
    { "Start Again",   cmd_restart },
    { "Quit",          cmd_quit },
};

// ---------------------------------------------------------------------------
// The chosen tank
// ---------------------------------------------------------------------------
static void choose(int i) {
    sel = i;
    sel_id = i >= 0 ? ar.k[i].id : 0;
}

// The best tank of a team old enough to be judged (any, if none is)
static int team_best(int team) {
    int b = -1;
    for (int i = team * RT_TEAM; i < (team + 1) * RT_TEAM; i++) {
        const rt_tank_t* k = &ar.k[i];
        if (b < 0) { b = i; continue; }
        int rk = rt_ready(k), rb = rt_ready(&ar.k[b]);
        if (rk > rb || (rk == rb && rt_fitness(k) > rt_fitness(&ar.k[b]))) b = i;
    }
    return b;
}

// A tank replaced by a child is no longer the one chosen: its team's best
// is shown instead
static void keep_choice(void) {
    if (sel < 0 || ar.k[sel].id != sel_id) choose(team_best(sel < 0 ? 0 : ar.k[sel].team));
}

// ---------------------------------------------------------------------------
// The arena
// ---------------------------------------------------------------------------
static void arena_reset(void) {
    if (ready_) rt_arena_free(&ar);
    ready_ = rt_arena_init(&ar, 0);
    g_drawn = -1;
    logged_min = 0;
    due = 0;
    if (ready_) choose(team_best(0));
}

// The steps the clock asks for: 60 a second times the speed, or at the
// fastest as many as fit in about 60 ms (then a frame: drawing the field,
// the lists and the network takes time the arena could use)
static void advance(uint32_t now) {
    if (!ready_) return;
    if (paused) { last_tick = now; return; }
    if (speed == 0) {
        while (get_ticks() - now < 6)
            for (int i = 0; i < 20; i++) rt_step(&ar);
    } else {
        due += (double)(now - last_tick) * 60 / 100 * speed;
        int n = (int)due;
        if (n > 8 * speed) n = 8 * speed;       // a slow frame is not made up
        due -= (int)due;
        for (int i = 0; i < n; i++) rt_step(&ar);
    }
    last_tick = now;
    keep_choice();
    int min = (int)(ar.step / 3600);
    if (min >= logged_min + 10) {
        logged_min = min - min % 10;
        char line[120];
        snprintf(line, sizeof line, "tanksrt: %d min, births %d, kills red %d blue %d, species %d/%d",
                 min, ar.births[0] + ar.births[1], ar.kills[0], ar.kills[1],
                 ar.team[0]->n_species, ar.team[1]->n_species);
        print(line);                            // the kernel's log (dmesg)
    }
}

// ---------------------------------------------------------------------------
// Files: a tank's genome, as Tanks saves its champions
// ---------------------------------------------------------------------------
static void do_save(void) {
    if (sel < 0) return;
    char p[256];
    strcpy(p, TANK_FILE);
    if (!gui_file_save("Save Tank", p, sizeof p)) return;
    ai_genome_t* g = ar.team[ar.k[sel].team]->genomes[sel % RT_TEAM];
    g->fitness = rt_fitness(&ar.k[sel]);
    if (!ai_genome_save(g, p)) gui_message("Save Tank", "The file could not be written.");
}

static void do_load(void) {
    char p[256];
    strcpy(p, TANK_FILE);
    if (!gui_file_open("Load Tank", p, sizeof p)) return;
    ai_genome_t* g = ai_genome_load(p);
    if (!g || g->inputs != RT_INPUTS || g->outputs != TK_OUTPUTS) {
        ai_genome_free(g);
        gui_message("Load Tank", "That file is not a tank of TanksRT.");
        return;
    }
    // it joins the red team in place of its worst tank, and is shown
    int i = rt_put_genome(&ar, TEAM_RED, g);
    ai_genome_free(g);
    if (i < 0) { gui_message("Load Tank", "Not enough memory."); return; }
    choose(i);
}

// ---------------------------------------------------------------------------
// The mouse: a click on a tank in the field or on a row of a list
// ---------------------------------------------------------------------------
static void mouse(int fx, int fy, int rx[2], int ry) {
    int mx, my, down;
    get_mouse(&mx, &my, &down);
    if (down && !was_down) {
        int x = mx - fx, y = my - fy;
        if (x >= 0 && y >= 0 && x < fw && y < fh) {
            int i = rt_tank_at(&ar, fw, x, y);
            if (i >= 0) choose(i);
        }
        for (int t = 0; t < 2; t++) {
            int lx = mx - rx[t], ly = my - ry - 4;
            int rowh = (ROSTER_H - 8) / RT_TEAM;
            if (lx >= 0 && lx < rw_[t] && ly >= 0 && ly < rowh * RT_TEAM) choose(order[t][ly / rowh]);
        }
    }
    was_down = down;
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
    return 414 + 16 + get_prop_string_width("Births 99999  -  999:59");
}

int main(void) {
    if (gui_single_instance()) return 0;
    gui_set_window_size(968, 500);              // fits the Eee PC's 1024 x 600 too
    // the least field (field_least) with the panel's least width beside it
    gui_set_window_min_size(8 + MARGIN + field_least() + MARGIN + 2 + PANEL_W - MARGIN,
                            34 + TOP_H + field_least() * FIELD_H / FIELD_W + 60 + 2 * MARGIN);
    ai_seed(get_ticks() * 2654435761u + 1);
    td_names = rt_input_names;                  // the network's labels
    td_names_n = RT_INPUTS;
    td_pad = 6;
    arena_reset();
    if (!ready_) { gui_message("TanksRT", "Not enough memory for the arena."); return 1; }
    make_dot(dot_red, RT_RED_INK);
    make_dot(dot_blue, RT_BLUE_INK);
    last_tick = get_ticks();

    while (!want_quit) {
        gui_poll_events();
        gui_set_context(main_win);
        if (want_save) { want_save = 0; do_save(); }
        if (want_load) { want_load = 0; do_load(); }
        if (want_restart) {
            want_restart = 0;
            if (gui_ask("Start Again", "Forget both teams and start with new tanks?")) arena_reset();
            last_tick = get_ticks();
        }

        advance(get_ticks());

        gui_clear();
        gui_menu("File", file_menu, 4);
        int ww = 0, wh = 0;
        get_window_size(&ww, &wh);
        int cw = ww - 8, ch = wh - 34;              // the room inside the window

        // the field: as wide as fits left of the panel, leaving the graph
        // at least 60 pixels under it
        int aw = cw - PANEL_W - 3 * MARGIN, ah = ch - TOP_H - 60 - 2 * MARGIN;
        int nfw = aw, nfh = aw * FIELD_H / FIELD_W;
        if (nfh > ah) { nfh = ah; nfw = ah * FIELD_W / FIELD_H; }
        // never narrower than its row of buttons and text (field_least)
        int least = field_least();
        if (nfw < least) { nfw = least; nfh = least * FIELD_H / FIELD_W; }
        int fx = MARGIN, fy = TOP_H;
        if (fit_buffer(&fbuf, &fw, &fh, nfw, nfh) > 0) {
            uint32_t* p = realloc(fbg, nfw * nfh * 4);
            if (p) { fbg = p; td_field_background(fbg, fw, fh, FIELD_SAND); rt_walls_draw(fbg, fw, fh); }
        }

        // the panel's places, for the mouse too
        int px = fx + fw + MARGIN + 2, pw = cw - px - MARGIN;
        if (pw < PANEL_W - 2 * MARGIN) pw = PANEL_W - 2 * MARGIN;
        int cwid = (pw - 10) / 2;
        int rx[2] = { px, px + cwid + 10 }, ry = 36;
        mouse(fx, fy, rx, ry);

        if (fbuf && fbg) {
            memcpy(fbuf, fbg, fw * fh * 4);
            rt_scene(&ar, fbuf, fw, fh, FIELD_SAND, sel);
            gui_image_free(fx, fy, fw, fh, fbuf);
        }

        // the buttons and the clock above the field
        gui_action_button(ANCHOR_TL, fx, 8, 84, 25, BUTTON_DEFAULT, 0xFF000000, paused ? "Resume" : "Pause", cmd_pause);
        const char* sp = speed == 1 ? "Speed 1x" : speed == 2 ? "Speed 2x" : speed == 4 ? "Speed 4x" : "Speed max";
        gui_action_button(ANCHOR_TL, fx + 92, 8, 104, 25, BUTTON_DEFAULT, 0xFF000000, sp, cmd_speed);
        gui_action_button(ANCHOR_TL, fx + 204, 8, 96, 25, BUTTON_DEFAULT, 0xFF000000, "Save tank", cmd_save);
        gui_action_button(ANCHOR_TL, fx + 308, 8, 106, 25, BUTTON_DEFAULT, 0xFF000000, "Start again", cmd_restart);
        {
            char st[64];
            int secs = (int)(ar.step / 60);
            snprintf(st, sizeof st, "Births %d  -  %d:%02d", ar.births[0] + ar.births[1], secs / 60, secs % 60);
            gui_text(ANCHOR_TL, fx + fw - get_prop_string_width(st), 12, st, 0xFF4A5566);
        }

        // the graph under the field
        int gy = fy + fh + 10, ngh = ch - gy - MARGIN;
        if (ngh < 40) ngh = 40;
        int r = fit_buffer(&gbuf, &gw, &gh, fw, ngh);
        if (gbuf && (r > 0 || g_drawn != ar.n_hist)) { rt_graph(&ar, gbuf, gw, gh); g_drawn = ar.n_hist; }
        if (gbuf) gui_image_free(fx, gy, gw, gh, gbuf);

        // the teams
        for (int t = 0; t < 2; t++) {
            char line[48];
            snprintf(line, sizeof line, "%s  %d kills", t ? "Blue" : "Red", ar.kills[t]);
            gui_image(rx[t], 15, 12, 12, t ? dot_blue : dot_red);
            gui_text_bold(ANCHOR_TL, rx[t] + 18, 11, line, 0xFF101418);
            fit_buffer(&rbuf[t], &rw_[t], &rh_[t], cwid, ROSTER_H);
            if (rbuf[t]) {
                rt_roster(&ar, t, rbuf[t], rw_[t], rh_[t], sel, order[t]);
                gui_image_free(rx[t], ry, rw_[t], rh_[t], rbuf[t]);
            }
        }

        // the chosen tank and its network
        int ty = ry + ROSTER_H + 10;
        if (sel >= 0) {
            const rt_tank_t* k = &ar.k[sel];
            char line[96];
            int age = k->age / 60;
            if (rt_ready(k))
                snprintf(line, sizeof line, "%s #%d: %d s old, fitness %.1f, species %d",
                         k->team ? "Blue" : "Red", k->id, age, rt_fitness(k),
                         ar.team[k->team]->genomes[sel % RT_TEAM]->species + 1);
            else
                snprintf(line, sizeof line, "%s #%d: %d s old, too young to judge",
                         k->team ? "Blue" : "Red", k->id, age);
            gui_text_bold(ANCHOR_TL, px, ty, line, 0xFF101418);
        }
        int nby = ty + 22, nbh = ch - nby - MARGIN;
        if (nbh < 120) nbh = 120;
        fit_buffer(&bbuf, &bw, &bh, pw, nbh);
        if (bbuf) {
            const ai_genome_t* g = sel >= 0 ? ar.team[ar.k[sel].team]->genomes[sel % RT_TEAM] : 0;
            td_brain(g, sel >= 0 ? ar.k[sel].brain : 0, bbuf, bw, bh, 1);
            gui_image_free(px, nby, bw, bh, bbuf);
        }

        // running, the next frame comes at once; paused, it waits a little
        gui_yield_timeout(paused ? 2 : 0);
    }
    return 0;
}
