// Third-Millennium Operating System - video driver: QEMU's standard card
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The family of the "Bochs" display (PCI 1234:1111): QEMU's -vga std and
// Bochs itself. Its size is set through two I/O ports (the VBE "dispi"
// interface, index 0x1CE and data 0x1CF), at any size: the screen's memory
// stays where it is. Linux's driver for it is bochs.
// The sizes offered (29-11-2026: up to 2560 x 1600) are the common ones
// that fit in its video memory (QEMU's default is 16 MB; vgamem_mb=...).
//
// Built by build_drivers.sh; installed as /system/drivers/video/bochs.drv,
// loaded at boot by the kernel (video_load_drivers). Rules in driver.ld.

#include "../../driver_api.h"

static kernel_api_t* k;
static video_driver_t drv;

#define DISPI_INDEX 0x1CE
#define DISPI_DATA  0x1CF

static void dispi(uint16_t reg, uint16_t value) {
    k->outw(DISPI_INDEX, reg);
    k->outw(DISPI_DATA, value);
}

static uint16_t dispi_read(uint16_t reg) {
    k->outw(DISPI_INDEX, reg);
    return k->inw(DISPI_DATA);
}

static int bochs_set_mode(int w, int h) {
    dispi(4, 0);                 // off
    dispi(1, (uint16_t)w);       // width
    dispi(2, (uint16_t)h);       // height
    dispi(3, 32);                // bits per pixel
    dispi(4, 0x41);              // on, with the linear frame buffer
    return 0;
}

int _start(kernel_api_t* api, void* base) {
    (void)base;
    k = api;
    int found = 0;
    for (uint8_t slot = 0; slot < 32 && !found; slot++)
        if (api->pci_read32(0, slot, 0, 0) == 0x11111234u) found = 1;     // device << 16 | vendor
    if (!found) return 0;                    // not this computer's card

    // (filled here: a driver has no statically initialized pointers)
    drv.name = "QEMU standard VGA (Bochs)";
    drv.kind = VIDEO_KIND_VIRTUAL;
    // Its video memory, in 64 KB units (register 0x0A); 4 MB if it does not say
    uint32_t vram = (uint32_t)dispi_read(0x0A) * 65536u;
    if (vram < 4u * 1024 * 1024) vram = 4u * 1024 * 1024;
    // (written one by one: a driver has no statically initialized data)
    int ws[16], hs[16], n = 0;
    ws[n] = 2560; hs[n++] = 1600;  ws[n] = 2560; hs[n++] = 1440;
    ws[n] = 1920; hs[n++] = 1200;  ws[n] = 1920; hs[n++] = 1080;
    ws[n] = 1680; hs[n++] = 1050;  ws[n] = 1600; hs[n++] = 900;
    ws[n] = 1440; hs[n++] = 900;   ws[n] = 1366; hs[n++] = 768;
    ws[n] = 1280; hs[n++] = 1024;  ws[n] = 1280; hs[n++] = 800;
    ws[n] = 1280; hs[n++] = 720;   ws[n] = 1024; hs[n++] = 768;
    ws[n] = 1024; hs[n++] = 600;   ws[n] = 800;  hs[n++] = 600;
    ws[n] = 640;  hs[n++] = 480;
    drv.count = 0;
    for (int i = 0; i < n && drv.count < VIDEO_SIZES; i++)
        if ((uint32_t)ws[i] * (uint32_t)hs[i] * 4 <= vram) { drv.w[drv.count] = ws[i]; drv.h[drv.count] = hs[i]; drv.count++; }
    drv.panel_w = drv.panel_h = 0;
    drv.set_mode = bochs_set_mode;
    drv.report = 0;
    api->register_video(&drv);
    return 1;                                // stays
}
