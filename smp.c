// Third-Millennium Operating System - the other processors (SMP)
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A PC with more than one core (or with hyperthreading) starts only one of
// them, the bootstrap processor (BSP); the others (application processors,
// APs) wait until the system wakes them. Each processor has its local APIC,
// a small interrupt controller at the same physical address for all
// (usually 0xFEE00000): each sees its own. Through it one processor sends
// another an IPI (inter-processor interrupt).
//
// Waking an AP is the sequence of the Intel MultiProcessor specification:
// INIT (the AP resets and waits), 10 ms, then a start-up IPI twice: its
// vector is the page where the AP begins, in real mode. There smp_init puts
// the trampoline (smp_tramp.S), which brings it into protected mode with
// paging and calls ap_main on a stack of its own.
//
// Which processors there are, and their APIC ids, the firmware says in
// ACPI's MADT (acpi.c). Without a MADT, or with "smp=off" on the boot line,
// the system runs on the BSP alone, as before.
//
// What runs on them (the kernel lock, the scheduler on every processor,
// the idle loops) is in kernel.c, section PROCESSORS: this file is the
// hardware: the local APIC, its timer, the IPIs, the start-up.

#include <stdint.h>

void print_term(const char* msg);
void* kmalloc(unsigned int size);
int acpi_cpus(uint8_t* ids, int max, uint32_t* lapic);
extern volatile uint32_t system_ticks;
extern uint32_t page_directory[1024];

void ap_enter(int index);            // kernel.c: an AP joins the scheduler
extern char smp_tramp_start[], smp_tramp_end[];
extern char smp_tramp_cr3[], smp_tramp_stack[], smp_tramp_entry[], smp_tramp_gdtr[];

#define TRAMP_ADDR   0x8000          // page 8: the start-up IPI's vector is 0x08
#define AP_STACK     16384
#define SMP_MAX      16

// The local APIC's registers (offsets from its base)
#define LAPIC_ID     0x020
#define LAPIC_VER    0x030
#define LAPIC_TPR    0x080
#define LAPIC_EOI    0x0B0
#define LAPIC_SVR    0x0F0           // spurious vector; bit 8 = APIC on
#define LAPIC_ESR    0x280
#define LAPIC_ICR_LO 0x300
#define LAPIC_ICR_HI 0x310
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_LVT_PERF  0x340
#define LAPIC_LVT_LINT0 0x350
#define LAPIC_LVT_LINT1 0x360
#define LAPIC_LVT_ERROR 0x370
#define LAPIC_TIMER_INIT 0x380
#define LAPIC_TIMER_CUR  0x390
#define LAPIC_TIMER_DIV  0x3E0

#define SPURIOUS_VECTOR 0xFF

typedef struct {
    uint8_t apic_id;
    volatile int online;             // set by the processor itself in ap_main
    uint32_t stack;                  // its first stack (top)
} cpu_t;

static cpu_t cpus[SMP_MAX];
static int cpus_found = 0;           // in the MADT (1 without it)
static volatile int cpus_online = 1; // the BSP, and the APs that answered
static uint32_t lapic_base = 0;
static uint32_t bsp_pat_lo, bsp_pat_hi;
static int have_pat = 0;
static volatile int ap_starting = -1; // the index of the AP being started
static volatile int ap_entered = 0;   // an AP reached ap_main (the second SIPI is not needed)
static uint8_t index_of_apic[256];   // APIC id -> index in cpus[]
static uint32_t timer_count = 0;     // APIC timer counts in 10 ms (calibrated)
static uint32_t tsc_kc_tick = 0;     // the time stamp counter in 10 ms, in units of 1024
static uint32_t bsp_cr0, bsp_cr4;

static inline uint32_t lapic_read(uint32_t reg) {
    return *(volatile uint32_t*)(lapic_base + reg);
}
static inline void lapic_write(uint32_t reg, uint32_t v) {
    *(volatile uint32_t*)(lapic_base + reg) = v;
    (void)lapic_read(LAPIC_ID);      // the write has reached the APIC
}

// About a microsecond: port 0x80 (the POST code port) is the classic way
// to wait a little on a PC, with nothing else to count on
static void udelay(uint32_t us) {
    for (uint32_t i = 0; i < us; i++) __asm__ volatile("outb %%al, $0x80" : : "a"(0));
}

// Waits for the ICR's "send pending" bit to clear: the IPI went out
static void ipi_wait(void) {
    for (int i = 0; i < 100000 && (lapic_read(LAPIC_ICR_LO) & (1u << 12)); i++) udelay(1);
}

static void ipi_send(uint8_t apic_id, uint32_t low) {
    lapic_write(LAPIC_ESR, 0);
    lapic_write(LAPIC_ICR_HI, (uint32_t)apic_id << 24);
    lapic_write(LAPIC_ICR_LO, low);
    ipi_wait();
}

// A processor's own APIC: on (software enable, spurious vector), every
// interrupt priority accepted. The BSP keeps LINT0 as "ExtINT": the old
// interrupt controller (the 8259 PIC: timer, keyboard, mouse, disks) reaches
// it through there (virtual wire mode). The APs mask it: the PIC's
// interrupts are for the BSP only. LINT1 is the NMI on all.
static void lapic_setup(int bsp) {
    lapic_write(LAPIC_SVR, 0x100 | SPURIOUS_VECTOR);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);          // masked (for now)
    lapic_write(LAPIC_LVT_PERF, 1u << 16);
    lapic_write(LAPIC_LVT_ERROR, 1u << 16);
    lapic_write(LAPIC_LVT_LINT0, bsp ? 0x700 : (1u << 16));   // ExtINT : masked
    lapic_write(LAPIC_LVT_LINT1, 0x400);                      // NMI
    lapic_write(LAPIC_ESR, 0);
    lapic_write(LAPIC_ESR, 0);
}

static void say(const char* a, int n, const char* b) {
    char m[96];
    int k = 0;
    while (*a && k < 60) m[k++] = *a++;
    if (n >= 0) {
        char t[12];
        int j = 0;
        do { t[j++] = (char)('0' + n % 10); n /= 10; } while (n);
        while (j) m[k++] = t[--j];
    }
    while (b && *b && k < 94) m[k++] = *b++;
    m[k] = '\0';
    print_term(m);
}

// The first C code of an AP, on its own stack, in protected mode with the
// kernel's page directory and GDT
static void ap_main(void) {
    // Who am I: from this processor's own APIC id, not from ap_starting
    // (06-12-2026). The BSP sends the start-up IPI twice, as Intel says; on a
    // slow emulator (UTM) the first had already started the AP, which was
    // not online yet when the second came and started it all over again,
    // after ap_start had set ap_starting back to -1: that second run took
    // index -1 and wrote its TSS into GDT entry 5 - 1 = 4, the apps' data
    // segment, and the first app to start (the console) brought the kernel
    // down or died: the machine stayed at "Preparing the desktop...".
    ap_entered = 1;
    int me = index_of_apic[lapic_read(LAPIC_ID) >> 24];
    // Started a second time: the first run is this processor already
    if (me <= 0 || me >= cpus_found || cpus[me].online)
        for (;;) __asm__ volatile("cli; hlt");
    // The same control registers as the BSP (FPU flags, paging, PSE...)
    __asm__ volatile("mov %0, %%cr4" : : "r"(bsp_cr4));
    __asm__ volatile("mov %0, %%cr0" : : "r"(bsp_cr0));
    __asm__ volatile("fninit");
    // The same table of interrupts as the BSP (shared: it never changes)
    __asm__ volatile("lidt idtp");
    // The same memory types: the PAT is per processor, and two processors
    // seeing the screen's memory as different types is not allowed
    if (have_pat) __asm__ volatile("wrmsr" : : "a"(bsp_pat_lo), "d"(bsp_pat_hi), "c"(0x277));
    lapic_setup(0);
    cpus[me].online = 1;
    cpus_online++;
    ap_enter(me);                    // never returns: the AP's idle loop
    for (;;) __asm__ volatile("cli; hlt");
}

// Starts one AP and waits up to a second for it to answer: 1 if it did
static int ap_start(int i) {
    uint32_t stack = (uint32_t)kmalloc(AP_STACK);
    if (!stack) return 0;
    cpus[i].stack = stack + AP_STACK;

    // The trampoline at 0x8000, with this AP's numbers
    uint8_t* dst = (uint8_t*)TRAMP_ADDR;
    uint32_t len = (uint32_t)(smp_tramp_end - smp_tramp_start);
    for (uint32_t k = 0; k < len; k++) dst[k] = (uint8_t)smp_tramp_start[k];
    uint32_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    *(uint32_t*)(dst + (smp_tramp_cr3 - smp_tramp_start))   = cr3;
    *(uint32_t*)(dst + (smp_tramp_stack - smp_tramp_start)) = cpus[i].stack;
    *(uint32_t*)(dst + (smp_tramp_entry - smp_tramp_start)) = (uint32_t)ap_main;
    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) gdtr;
    __asm__ volatile("sgdt %0" : "=m"(gdtr));
    uint8_t* g = dst + (smp_tramp_gdtr - smp_tramp_start);
    *(uint16_t*)g = gdtr.limit;
    *(uint32_t*)(g + 2) = gdtr.base;
    ap_starting = i;
    ap_entered = 0;

    uint8_t id = cpus[i].apic_id;
    ipi_send(id, 0x0000C500);                        // INIT, level assert
    udelay(200);
    ipi_send(id, 0x00008500);                        // INIT, level de-assert
    udelay(10000);                                   // 10 ms
    for (int k = 0; k < 2; k++) {                    // start-up, twice
        ipi_send(id, 0x00000600 | (TRAMP_ADDR >> 12));
        udelay(200);
        // already on its way (it counted itself in ap_main): no second one
        if (cpus[i].online || ap_entered) break;
    }
    // up to about a second: a slow emulator (UTM, or QEMU under load) took
    // longer than the 100 ms of before, and the processor was counted missing
    for (int k = 0; k < 1000000 && !cpus[i].online; k++) udelay(1);
    ap_starting = -1;
    return cpus[i].online;
}

// The APIC timer runs at the bus clock (divided by 16 here), which is
// different on every machine: it is measured against the PIT, whose ticks
// (system_ticks, 100 a second) the BSP is already counting
uint64_t smp_tsc(void);
static void timer_calibrate(void) {
    lapic_write(LAPIC_TIMER_DIV, 0x3);               // divide by 16
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);          // masked, one shot
    uint32_t t = system_ticks;
    while (system_ticks == t) __asm__ volatile("pause");   // the start of a tick
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);
    uint64_t tsc0 = smp_tsc();
    t = system_ticks;
    while (system_ticks - t < 10) __asm__ volatile("pause");   // 100 ms
    uint32_t used = 0xFFFFFFFFu - lapic_read(LAPIC_TIMER_CUR);
    // The time stamp counter over the same 100 ms (for measuring short
    // times, such as the waits for the kernel lock), in 1024s: 32 bits,
    // and no 64-bit division
    tsc_kc_tick = (uint32_t)((smp_tsc() - tsc0) >> 10) / 10;
    lapic_write(LAPIC_TIMER_INIT, 0);
    // rounded, not cut: cut, the count was a little short and the other
    // processors' ticks came a little often (an app on them showed 101%)
    timer_count = (used + 5) / 10;
    say("CPU: APIC timer calibrated, ", (int)timer_count, " counts in 10 ms");
}

// The time stamp counter (cycles since power on)
uint64_t smp_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

// Its cycles in one timer tick (10 ms), divided by 1024 (0: not measured)
uint32_t smp_tsc_kc_tick(void) { return tsc_kc_tick; }

// The calling processor's timer: periodic, 100 times a second, on vector
void smp_timer_start(uint8_t vector) {
    if (!lapic_base || !timer_count) return;
    lapic_write(LAPIC_TIMER_DIV, 0x3);
    lapic_write(LAPIC_LVT_TIMER, (1u << 17) | vector);   // periodic
    lapic_write(LAPIC_TIMER_INIT, timer_count);
}

// Which processor is running this code: its index (0 = the BSP; always 0
// when there is no local APIC in use)
int smp_index(void) {
    if (!lapic_base) return 0;
    return index_of_apic[lapic_read(LAPIC_ID) >> 24];
}

// The end of an interrupt that came through the local APIC (timer, IPIs)
void smp_eoi(void) { lapic_write(LAPIC_EOI, 0); }

// An IPI to processor index i, on vector
void smp_ipi(int i, uint8_t vector) {
    if (!lapic_base || i < 0 || i >= cpus_found || !cpus[i].online) return;
    ipi_send(cpus[i].apic_id, 0x00004000u | vector);     // fixed, assert
}

// A kernel panic: every other processor stops. An NMI, which nothing can
// mask: a processor spinning for the kernel lock has its interrupts off.
// Its handler (isr_nmi in kernel.c) sees system_halting and halts.
void smp_halt_others(void) {
    if (!lapic_base || cpus_online <= 1) return;
    lapic_write(LAPIC_ESR, 0);
    lapic_write(LAPIC_ICR_HI, 0);
    lapic_write(LAPIC_ICR_LO, 0x000C4400u);        // NMI, to all but me
    ipi_wait();
}

// The spurious interrupt of the local APIC: nothing to do, no EOI
__attribute__((naked)) void isr_spurious(void) {
    __asm__ volatile("iret");
}

void smp_init(int allowed) {
    uint8_t ids[SMP_MAX];
    uint32_t lapic = 0;
    int n = acpi_cpus(ids, SMP_MAX, &lapic);
    cpus_found = n > 0 ? n : 1;
    if (n <= 1 || !lapic) {
        print_term(n == 1 ? "CPU: 1 processor (ACPI MADT)" : "CPU: 1 processor (no ACPI MADT)");
        return;
    }
    lapic_base = lapic;
    // The APIC's registers are not memory: the 4 MB page holding them (the
    // kernel maps all memory 1:1) must not be cached (PCD and PWT: the
    // PAT's entry 3, uncacheable)
    page_directory[lapic >> 22] |= 0x18;
    __asm__ volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" : : : "eax");

    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (d & (1u << 16)) {
        have_pat = 1;
        __asm__ volatile("rdmsr" : "=a"(bsp_pat_lo), "=d"(bsp_pat_hi) : "c"(0x277));
    }

    lapic_setup(1);
    uint8_t bsp_id = (uint8_t)(lapic_read(LAPIC_ID) >> 24);
    say("CPU: ", n, " processors in the ACPI MADT");
    __asm__ volatile("mov %%cr0, %0" : "=r"(bsp_cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(bsp_cr4));

    if (!allowed) {
        print_term("CPU: smp=off on the boot line: only the first one is used");
        return;
    }
    // The BSP is index 0 (the kernel's processor 0), the others follow
    for (int i = 0; i < n; i++)
        if (ids[i] == bsp_id && i) { ids[i] = ids[0]; ids[0] = bsp_id; }
    for (int i = 0; i < n; i++) index_of_apic[ids[i]] = (uint8_t)i;
    timer_calibrate();
    for (int i = 0; i < n; i++) {
        cpus[i].apic_id = ids[i];
        if (i == 0) { cpus[i].online = 1; continue; }
        if (ap_start(i)) say("CPU: processor with APIC id ", ids[i], " started");
        else             say("CPU: processor with APIC id ", ids[i], " did not answer");
    }
    say("CPU: ", cpus_online, " processors running");
}

// For sys_info: processors found, and those running
int smp_found(void)  { return cpus_found; }
int smp_online(void) { return cpus_online; }
