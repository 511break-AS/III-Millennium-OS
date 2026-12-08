// Third-Millennium Operating System - ACPI: turning the computer off
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// A PC turns itself off (the S5 "soft off" state) when the system writes a
// sleep type and the "sleep enable" bit into the PM1 control register(s).
// Which register and which value differ on every machine: the firmware
// tells them in its ACPI tables.
//   RSDP  "RSD PTR ", in the BIOS area (or the first KB of the EBDA): where
//         the RSDT is
//   RSDT  the list of the other tables
//   FADT  "FACP": the PM1a/PM1b control ports, the SMI command port and the
//         value that switches the chipset to ACPI mode, where the DSDT is
//   DSDT  the firmware's AML code; in it the object \_S5 is a package whose
//         first two numbers are the sleep types for PM1a and PM1b
//   MADT  "APIC": the processors (one local APIC each, cores and
//         hyperthreads alike) and where the local APIC's registers are
//         (see smp.c)
// acpi_init reads all this at boot, before any app runs (the tables may lie
// where apps get mapped), and keeps only the numbers. A full AML
// interpreter is not needed for \_S5: it is a plain constant package on
// practically every machine, as Linux's early code and many small systems
// rely on.

#include <stdint.h>

void print_term(const char* msg);

static inline void outb_(uint16_t p, uint8_t v)  { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline void outw_(uint16_t p, uint16_t v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline uint16_t inw_(uint16_t p) { uint16_t r; __asm__ volatile("inw %1, %0" : "=a"(r) : "Nd"(p)); return r; }

static int acpi_ok = 0;
static uint32_t pm1a_cnt, pm1b_cnt, smi_cmd;
static uint8_t acpi_enable_value;
static uint16_t slp_typa, slp_typb;

// The processors the MADT lists as usable: their local APIC ids
#define ACPI_MAX_CPUS 16
static uint8_t cpu_apic_ids[ACPI_MAX_CPUS];
static int cpu_count = 0;
static uint32_t lapic_address = 0;

static int checksum_ok(const uint8_t* p, uint32_t len) {
    uint8_t s = 0;
    for (uint32_t i = 0; i < len; i++) s += p[i];
    return s == 0;
}

static int sig_is(const uint8_t* p, const char* s, int n) {
    for (int i = 0; i < n; i++) if (p[i] != (uint8_t)s[i]) return 0;
    return 1;
}

static const uint8_t* find_rsdp(void) {
    // The EBDA's segment is in the BIOS data area, at 0x40E (read with an
    // instruction: the compiler refuses a pointer to such a low address)
    uint32_t seg;
    __asm__ volatile("movzwl 0x40E, %0" : "=r"(seg));
    uint32_t ebda = seg << 4;
    if (ebda >= 0x80000 && ebda < 0xA0000)
        for (uint32_t a = ebda; a < ebda + 1024; a += 16)
            if (sig_is((const uint8_t*)a, "RSD PTR ", 8) && checksum_ok((const uint8_t*)a, 20)) return (const uint8_t*)a;
    for (uint32_t a = 0xE0000; a < 0x100000; a += 16)
        if (sig_is((const uint8_t*)a, "RSD PTR ", 8) && checksum_ok((const uint8_t*)a, 20)) return (const uint8_t*)a;
    return 0;
}

// One AML number of the \_S5 package: ZeroOp, OneOp, BytePrefix n, or a
// plain byte. *p moves past it.
static int aml_small(const uint8_t** p) {
    const uint8_t* q = *p;
    int v;
    if (q[0] == 0x0A) { v = q[1]; q += 2; }          // BytePrefix
    else if (q[0] == 0x0B) { v = q[1] | (q[2] << 8); q += 3; }   // WordPrefix
    else if (q[0] == 0x00 || q[0] == 0x01) { v = q[0]; q += 1; } // ZeroOp, OneOp
    else { v = q[0]; q += 1; }
    *p = q;
    return v;
}

// \_S5 in the DSDT: "_S5_" after a NameOp (0x08, maybe with a root "\"),
// then a PackageOp (0x12), its length and number of elements, the values
static int find_s5(const uint8_t* dsdt, uint32_t len) {
    for (uint32_t i = 2; i + 8 < len; i++) {
        if (!sig_is(dsdt + i, "_S5_", 4)) continue;
        if (!(dsdt[i - 1] == 0x08 || (dsdt[i - 1] == '\\' && dsdt[i - 2] == 0x08))) continue;
        const uint8_t* p = dsdt + i + 4;
        if (*p != 0x12) continue;
        p++;
        p += ((*p >> 6) & 3) + 1;                    // PkgLength: 1 to 4 bytes
        p++;                                         // NumElements
        slp_typa = (uint16_t)aml_small(&p);
        slp_typb = (uint16_t)aml_small(&p);
        return 1;
    }
    return 0;
}

static void say_hex(const char* what, uint32_t v) {
    char m[64];
    int k = 0;
    while (*what) m[k++] = *what++;
    m[k++] = '0'; m[k++] = 'x';
    int started = 0;
    for (int s = 28; s >= 0; s -= 4) {
        int d = (v >> s) & 15;
        if (!d && !started && s) continue;
        started = 1;
        m[k++] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
    }
    m[k] = '\0';
    print_term(m);
}

// The MADT: after the header (36 bytes) the local APIC's address and some
// flags, then entries of (type, length, ...). Type 0 is a processor: ACPI
// id, APIC id, flags (bit 0 enabled; bit 1 "can be enabled", for CPUs a
// system could add later: those are not there now). Type 5 moves the local
// APIC (a 64-bit address: kept only if below 4 GB).
static void read_madt(const uint8_t* madt) {
    uint32_t len = *(const uint32_t*)(madt + 4);
    lapic_address = *(const uint32_t*)(madt + 36);
    for (uint32_t off = 44; off + 2 <= len; ) {
        const uint8_t* e = madt + off;
        if (e[1] < 2) break;                         // a broken table: stop
        if (e[0] == 0 && e[1] >= 8 && (*(const uint32_t*)(e + 4) & 1) && cpu_count < ACPI_MAX_CPUS)
            cpu_apic_ids[cpu_count++] = e[3];
        if (e[0] == 5 && e[1] >= 12 && *(const uint32_t*)(e + 8) == 0)
            lapic_address = *(const uint32_t*)(e + 4);
        off += e[1];
    }
}

// What the MADT said: how many processors (0 without a MADT), their APIC
// ids, and the local APIC's address
int acpi_cpus(uint8_t* ids, int max, uint32_t* lapic) {
    int n = cpu_count < max ? cpu_count : max;
    for (int i = 0; i < n; i++) ids[i] = cpu_apic_ids[i];
    *lapic = lapic_address;
    return n;
}

void acpi_init(void) {
    const uint8_t* rsdp = find_rsdp();
    if (!rsdp) { print_term("ACPI: no tables found (no RSDP)"); return; }
    const uint8_t* rsdt = (const uint8_t*)(*(const uint32_t*)(rsdp + 16));
    if (!rsdt || !sig_is(rsdt, "RSDT", 4)) { print_term("ACPI: the RSDT is missing"); return; }
    uint32_t rlen = *(const uint32_t*)(rsdt + 4);
    const uint8_t* fadt = 0;
    for (uint32_t off = 36; off + 4 <= rlen; off += 4) {
        const uint8_t* t = (const uint8_t*)(*(const uint32_t*)(rsdt + off));
        if (t && sig_is(t, "FACP", 4)) fadt = t;
        if (t && sig_is(t, "APIC", 4) && checksum_ok(t, *(const uint32_t*)(t + 4))) read_madt(t);
    }
    if (!fadt) { print_term("ACPI: the FADT is missing"); return; }
    uint32_t flen = *(const uint32_t*)(fadt + 4);
    const uint8_t* dsdt = (const uint8_t*)(*(const uint32_t*)(fadt + 40));
    if (!dsdt && flen >= 148 && !*(const uint32_t*)(fadt + 144))   // ACPI 2: X_DSDT, below 4 GB
        dsdt = (const uint8_t*)(*(const uint32_t*)(fadt + 140));
    smi_cmd = *(const uint32_t*)(fadt + 48);
    acpi_enable_value = fadt[52];
    pm1a_cnt = *(const uint32_t*)(fadt + 64);
    pm1b_cnt = *(const uint32_t*)(fadt + 68);
    if (!pm1a_cnt) { print_term("ACPI: the FADT has no PM1a control port"); return; }
    if (!dsdt || !sig_is(dsdt, "DSDT", 4) || !find_s5(dsdt, *(const uint32_t*)(dsdt + 4))) {
        print_term("ACPI: \\_S5 not found in the DSDT: cannot turn off by itself");
        return;
    }
    acpi_ok = 1;
    say_hex("ACPI: PM1a control port ", pm1a_cnt);
    if (pm1b_cnt) say_hex("ACPI: PM1b control port ", pm1b_cnt);
    say_hex("ACPI: S5 sleep type ", slp_typa);
}

// Turns the computer off; returns only if that did not happen
void acpi_poweroff(void) {
    if (!acpi_ok) return;
    // The chipset may still be in legacy mode: the SMI command switches it
    // to ACPI mode, and SCI_EN (bit 0 of PM1a control) says when it is
    if (smi_cmd && acpi_enable_value && !(inw_((uint16_t)pm1a_cnt) & 1)) {
        outb_((uint16_t)smi_cmd, acpi_enable_value);
        for (int i = 0; i < 3000000 && !(inw_((uint16_t)pm1a_cnt) & 1); i++) ;
    }
    uint16_t v = inw_((uint16_t)pm1a_cnt) & ~(7u << 10);
    outw_((uint16_t)pm1a_cnt, (uint16_t)(v | (slp_typa << 10) | (1u << 13)));
    if (pm1b_cnt) {
        v = inw_((uint16_t)pm1b_cnt) & ~(7u << 10);
        outw_((uint16_t)pm1b_cnt, (uint16_t)(v | (slp_typb << 10) | (1u << 13)));
    }
    for (int i = 0; i < 3000000; i++) (void)inw_((uint16_t)pm1a_cnt);   // a moment to go off
}
