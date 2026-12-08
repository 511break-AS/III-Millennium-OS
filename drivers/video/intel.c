// Third-Millennium Operating System - video driver: Intel integrated graphics
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The family of Intel's graphics inside the chipset or the processor (GMA,
// HD Graphics...), as Linux's i915: one driver, a table of the cards it
// knows, and a part of code per generation. New computers are added here.
// Built by build_drivers.sh; installed as /system/drivers/video/intel.drv,
// loaded at boot by the kernel (video_load_drivers). Rules in driver.ld.
//
// Generations known so far:
//   3rd: GMA 3150 (Pineview: Atom N4xx/N5xx/D4xx/D5xx, the Eee PC 1015PEM)
//        and the 945's GMA 950.
//
// How the 3rd generation changes size (it was in the kernel until
// 28-11-2026). The BIOS often does not offer a laptop panel's own size (the
// Eee PC: only 640x480 and 800x600): but these cards always drive the panel
// at its own timings (the "pipe") and lay the BIOS's picture on it stretched
// by the panel fitter. Telling the chip that the picture is as big as the
// panel (PIPESRC, and the plane's size and stride) makes the fitter work
// 1:1; smaller sizes are stretched, as the BIOS did. The timings, the PLL
// and the output to the panel are never touched.

#include "../../driver_api.h"

static kernel_api_t* k;
static video_driver_t drv;

// ---------------------------------------------------------------- the table
// device id -> generation (vendor 0x8086). To add a card: its line here, and
// if its generation is new, the code for it below.
typedef struct { uint16_t device; int gen; } intel_card_t;
#define CARDS 5
static int card_gen(uint16_t dev) {
    // (filled at run time: no statically initialized tables of pointers;
    // these are plain numbers, but keep the habit)
    intel_card_t cards[CARDS] = {
        { 0xA011, 3 },   // GMA 3150, Pineview mobile (Atom N4xx/N5xx)
        { 0xA001, 3 },   // GMA 3150, Pineview desktop (Atom D4xx/D5xx)
        { 0x27A2, 3 },   // GMA 950 (945GM)
        { 0x27AE, 3 },   // GMA 950 (945GME)
        { 0x2772, 3 },   // GMA 950 (945G)
    };
    for (int i = 0; i < CARDS; i++) if (cards[i].device == dev) return cards[i].gen;
    return 0;
}

// ---------------------------------------------------------------- helpers
static void hex(uint32_t v, char* out) {
    const char* d = "0123456789ABCDEF";
    out[0] = '0'; out[1] = 'x';
    for (int i = 0; i < 8; i++) out[2 + i] = d[(v >> (28 - 4 * i)) & 15];
    out[10] = '\0';
}

// A line of name/value pairs into the kernel's log
static void log_regs(const char* const* names, const uint32_t* v, int n) {
    char m[128], h[12];
    int len = 0;
    for (int i = 0; i < n; i++) {
        for (const char* c = names[i]; *c && len < 100; c++) m[len++] = *c;
        hex(v[i], h);
        for (char* c = h; *c && len < 120; c++) m[len++] = *c;
    }
    m[len] = '\0';
    k->print_term(m);
}

// ---------------------------------------------------------------- 3rd generation
static volatile uint32_t* mmio;
static uint32_t pipe_off, plane_off;   // 0 = A, 0x1000 = B
static uint32_t pfit_boot;             // the panel fitter as the BIOS left it
static int panel_w, panel_h;
static uint32_t boot_regs[6];          // read at start, for the log
#define REG(r) mmio[(r) / 4]

// A wait made of reads of the chip (the clock does not run in a syscall):
// each takes at least some tenths of a microsecond
static void gen3_delay(int n) {
    for (int i = 0; i < n; i++) (void)REG(0x70008 + pipe_off);
}

// The switch, as Linux's i915 does it for these cards: the fitter changes
// only with the pipe off, and at the panel's own size it is off (keeping
// only the dithering for 18-bit panels). First the Pineview's self-refresh
// goes, tuned by the BIOS for the old width.
static int gen3_set_mode(int w, int h) {
    uint32_t conf = 0x70008 + pipe_off;               // PIPECONF
    uint32_t cntr = REG(0x70180 + plane_off);         // DSPCNTR
    int native = (w == panel_w && h == panel_h);

    REG(0x7003C) = REG(0x7003C) & ~(1u << 30);        // DSPFW3: no self-refresh

    // 1. The plane off, then the pipe (waiting until it really is, bit 30)
    REG(0x70180 + plane_off) = cntr & ~0x80000000u;
    REG(0x70184 + plane_off) = REG(0x70184 + plane_off);
    gen3_delay(100000);
    REG(conf) = REG(conf) & ~0x80000000u;
    for (int i = 0; i < 2000000 && (REG(conf) & (1u << 30)); i++) ;

    // 2. The fitter and the picture's size
    REG(0x61230) = native ? (pfit_boot & (1u << 3)) : pfit_boot;              // PFIT_CONTROL
    REG(0x6001C + pipe_off) = ((uint32_t)(w - 1) << 16) | (uint32_t)(h - 1);   // PIPESRC

    // 3. The pipe again, then the plane with its new size and stride
    REG(conf) = REG(conf) | 0x80000000u;
    for (int i = 0; i < 2000000 && !(REG(conf) & (1u << 30)); i++) ;
    gen3_delay(100000);
    REG(0x7018C + plane_off) = 0;                                              // DSPPOS
    REG(0x70190 + plane_off) = ((uint32_t)(h - 1) << 16) | (uint32_t)(w - 1);  // DSPSIZE
    REG(0x70188 + plane_off) = (uint32_t)w * 4;                                // DSPSTRIDE
    REG(0x70180 + plane_off) = cntr | 0x80000000u;
    REG(0x70184 + plane_off) = REG(0x70184 + plane_off);   // DSPADDR: makes the plane take it
    gen3_delay(100000);

    // What the chip says now: to understand it, if the screen stayed black
    const char* names[6] = { "Intel after: conf ", " src ", " pfit ", " plane ", " stat ", " stride " };
    uint32_t v[6] = { REG(conf), REG(0x6001C + pipe_off), REG(0x61230),
                      REG(0x70180 + plane_off), REG(0x70024 + pipe_off), REG(0x70188 + plane_off) };
    log_regs(names, v, 3);
    log_regs(names + 3, v + 3, 3);
    return 0;
}

static void gen3_report(void) {
    const char* names[6] = { "Intel dev ", plane_off ? " plane B " : " plane A ", " htot ",
                             " vtot ", " src ", " pfit " };
    log_regs(names, boot_regs, 3);
    log_regs(names + 3, boot_regs + 3, 3);
}

// The 3rd generation at slot: its registers, the panel, the sizes. 1 if it
// can change size.
static int gen3_probe(uint8_t slot, uint16_t dev) {
    uint32_t bar0 = k->pci_read32(0, slot, 0, 0x10) & 0xFFFFFFF0u;
    // (the apps' zone, 0x40000000-0x48000000, is not mapped for the kernel)
    if (!bar0 || (bar0 >= 0x40000000u && bar0 < 0x48000000u)) return 0;
    mmio = (volatile uint32_t*)bar0;
    // The plane that is on (B first: on laptops the panel is on B) and the
    // pipe it is attached to (bit 24)
    uint32_t cntr_b = REG(0x71180), cntr_a = REG(0x70180), cntr;
    if (cntr_b & 0x80000000u) { plane_off = 0x1000; cntr = cntr_b; }
    else                      { plane_off = 0;      cntr = cntr_a; }
    pipe_off = (cntr & (1u << 24)) ? 0x1000 : 0;
    uint32_t htot = REG(0x60000 + pipe_off), vtot = REG(0x6000C + pipe_off);
    uint32_t src = REG(0x6001C + pipe_off), pfit = REG(0x61230);
    boot_regs[0] = dev; boot_regs[1] = cntr; boot_regs[2] = htot;
    boot_regs[3] = vtot; boot_regs[4] = src; boot_regs[5] = pfit;
    panel_w = (int)(htot & 0xFFF) + 1;
    panel_h = (int)(vtot & 0xFFF) + 1;
    pfit_boot = pfit;
    // It can change only if the plane is on at 32 bits (format 0110 in bits
    // 29:26) and the fitter is on: then the pipe runs at the panel's size
    int fmt32 = ((cntr >> 26) & 0xF) == 0x6;
    if (!(cntr & 0x80000000u) || !fmt32 || !(pfit & 0x80000000u)) {
        k->print_term("Intel GMA: plane or panel fitter not as expected, only the boot size");
        gen3_report();
        return 0;
    }
    drv.name = "Intel GMA (3rd generation)";
    drv.kind = VIDEO_KIND_PANEL;
    drv.panel_w = panel_w;
    drv.panel_h = panel_h;
    drv.count = 0;
    drv.w[drv.count] = panel_w; drv.h[drv.count++] = panel_h;     // the panel, 1:1
    if (panel_w >= 1024 && panel_h >= 768) { drv.w[drv.count] = 1024; drv.h[drv.count++] = 768; }
    if (panel_w >= 800 && panel_h >= 600)  { drv.w[drv.count] = 800;  drv.h[drv.count++] = 600; }
    drv.w[drv.count] = 640; drv.h[drv.count++] = 480;
    drv.set_mode = gen3_set_mode;
    drv.report = gen3_report;
    return 1;
}

// ---------------------------------------------------------------- the entry
int _start(kernel_api_t* api, void* base) {
    (void)base;
    k = api;
    for (uint8_t slot = 0; slot < 32; slot++) {
        uint32_t id = api->pci_read32(0, slot, 0, 0);
        if ((id & 0xFFFF) != 0x8086) continue;
        if ((api->pci_read32(0, slot, 0, 8) >> 24) != 0x03) continue;     // not a display
        uint16_t dev = (uint16_t)(id >> 16);
        int gen = card_gen(dev);
        if (gen == 3 && gen3_probe(slot, dev)) {
            api->register_video(&drv);
            return 1;                                    // stays
        }
        if (!gen) {
            char m[80] = "Intel graphics not known yet (device ";
            char h[12];
            hex(dev, h);
            int len = 0;
            while (m[len]) len++;
            for (char* c = h + 6; *c; c++) m[len++] = *c;      // the last four digits
            m[len++] = ')';
            m[len] = '\0';
            api->print_term(m);
        }
        return 0;
    }
    return 0;                                            // no Intel graphics here
}
