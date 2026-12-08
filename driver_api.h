// Third-Millennium Operating System - what the kernel gives its drivers
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Included by the kernel and by the drivers (the video ones in
// drivers/video/): one definition, so they cannot disagree.
//
// A driver is a flat binary (driver.ld): its first byte is
// _start(kernel_api_t* api, void* base). It runs in ring 0, with all of the
// physical memory mapped one to one (below 0x40000000, and the devices'
// memory above 0x48000000), so it reads its card's registers directly.
// _start returns 1 if the driver stays (it registered itself); anything
// else and the kernel frees it (not its hardware, or it only ran once).
// Rules (driver.ld): no relocations by hand, no pointers initialized
// statically (fill structures in _start), _start first.
//
// The table only grows at its end: drivers built before keep working.

#ifndef DRIVER_API_H
#define DRIVER_API_H

#include <stdint.h>

// A video driver (one per family of cards, as Linux does: Intel, QEMU's
// Bochs card...). It looks at the PCI bus in _start and, if it knows the
// card, fills one of these and calls register_video. The kernel keeps the
// screen GRUB or the BIOS turned on (fb, any computer) and asks the driver
// for the other sizes.
#define VIDEO_SIZES 16          // (antem_libc/stdio.h's video_modes_t has as many)
#define VIDEO_KIND_VIRTUAL 1   // a virtual machine's card: any size
#define VIDEO_KIND_PANEL   2   // a laptop's panel: one native size, others scaled
typedef struct {
    const char* name;              // "Intel GMA (3rd generation)": Settings and dmesg
    int kind;                      // VIDEO_KIND_...
    int count;                     // the sizes it can switch to
    int w[VIDEO_SIZES], h[VIDEO_SIZES];
    int panel_w, panel_h;          // a panel's own size (0: none): the kernel turns it on at boot
    // Switches to w x h; the screen's rows are then w pixels apart. 0 on
    // success. The screen's memory stays where it was.
    int (*set_mode)(int w, int h);
    // A few lines for the kernel's log (registers...): may be 0
    void (*report)(void);
} video_driver_t;

typedef struct {
    void (*print_term)(const char*);
    void* (*kmalloc)(unsigned int);
    void (*kfree)(void*);
    void (*outb)(uint16_t, uint8_t);
    uint8_t (*inb)(uint16_t);
    void (*outw)(uint16_t, uint16_t);
    uint16_t (*inw)(uint16_t);
    void* (*kmalloc_dma)(unsigned int);
    int (*ext2_read_file)(const char*, char*, int, uint32_t*);
    void (*kfree_dma)(void*);
    void (*register_audio)(void*);
    void (*register_net)(void*);
    // Since 28-11-2026 (the video drivers)
    uint32_t (*pci_read32)(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
    void (*pci_write32)(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);
    void (*register_video)(video_driver_t*);
} kernel_api_t;

#endif
