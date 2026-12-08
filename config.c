// Third-Millennium Operating System - configuration files
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The system's settings live in plain text files, one "key = value" per
// line ('#' starts a comment), so they survive a restart on an installed
// system and anyone can read or fix them with an editor:
//   /system/config/system.conf           what holds on every computer
//                                        (the theme...)
//   /system/config/machines/<id>.conf    what belongs to one computer (the
//                                        screen resolution...): <id> comes
//                                        from the firmware's SMBIOS tables,
//                                        maker and model, e.g.
//                                        ASUSTeK_Computer_INC-1015PEM
// The same disk can then start on several computers, each with its own
// settings. On the USB stick the disk is in memory: what is saved there
// lasts until the computer is turned off.

#include "config.h"
#include "ext2.h"

static char machine_id[64] = "unknown";
static char machine_name[96] = "unknown computer";
static char machine_file[128];

// The SMBIOS string number idx of a structure (strings follow its formatted
// part, each ending with a zero, the list with two)
static const char* smbios_string(const uint8_t* s, int idx) {
    if (idx <= 0) return 0;
    const char* p = (const char*)s + s[1];
    for (int i = 1; i < idx; i++) {
        while (*p) p++;
        p++;
        if (!*p) return 0;
    }
    return p;
}

// Makes a file name piece: letters and digits kept, the rest becomes '_'
static int name_piece(char* out, int k, int max, const char* s) {
    int last_us = 1;
    for (; s && *s && k < max - 1; s++) {
        char c = *s;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (ok) { out[k++] = c; last_us = 0; }
        else if (!last_us) { out[k++] = '_'; last_us = 1; }
    }
    while (k > 0 && out[k - 1] == '_') k--;
    return k;
}

// A maker name that says nothing (boards sold without a brand)
static int meaningless(const char* s) {
    if (!s || !*s) return 1;
    const char* bad[] = { "System manufacturer", "To be filled by O.E.M.", "Default string", "OEM", 0 };
    for (int i = 0; bad[i]; i++) {
        int k = 0;
        while (bad[i][k] && s[k] == bad[i][k]) k++;
        if (!bad[i][k] && !s[k]) return 1;
    }
    return 0;
}

// Reads the system's maker and model from SMBIOS. Call it at boot, before
// any app runs: the tables may lie in the zone where apps get mapped.
void machine_detect(void) {
    const uint8_t* table = 0;
    uint32_t len = 0;
    for (uint32_t a = 0xF0000; a < 0x100000; a += 16) {
        const uint8_t* e = (const uint8_t*)a;
        if (e[0] == '_' && e[1] == 'S' && e[2] == 'M' && e[3] == '_') {           // SMBIOS 2
            table = (const uint8_t*)(*(const uint32_t*)(e + 0x18));
            len = *(const uint16_t*)(e + 0x16);
            break;
        }
        if (e[0] == '_' && e[1] == 'S' && e[2] == 'M' && e[3] == '3' && e[4] == '_') { // SMBIOS 3
            if (*(const uint32_t*)(e + 0x14)) continue;                         // above 4 GB
            table = (const uint8_t*)(*(const uint32_t*)(e + 0x10));
            len = *(const uint32_t*)(e + 0x0C);
            break;
        }
    }
    const char* maker = 0;
    const char* model = 0;
    for (uint32_t off = 0; table && off + 4 <= len; ) {
        const uint8_t* s = table + off;
        if (s[1] < 4 || s[0] == 127) break;                 // broken, or the end
        if (s[0] == 1 && s[1] >= 6) {                        // system information
            maker = smbios_string(s, s[4]);
            model = smbios_string(s, s[5]);
            break;
        }
        const char* p = (const char*)s + s[1];               // past the strings
        while (off + (uint32_t)(p - (const char*)s) + 1 < len && (p[0] || p[1])) p++;
        off += (uint32_t)(p - (const char*)s) + 2;
    }
    if (meaningless(maker)) maker = 0;
    int k = 0;
    if (maker) {
        k = name_piece(machine_id, 0, 40, maker);
        if (model && *model) machine_id[k++] = '-';
    }
    k = name_piece(machine_id, k, sizeof(machine_id), model);
    if (k == 0) { const char* u = "unknown"; while (*u) machine_id[k++] = *u++; }
    machine_id[k] = '\0';
    // For people: "ASUSTeK Computer INC. 1015PEM"
    k = 0;
    for (const char* p = maker; p && *p && k < 60; p++) machine_name[k++] = *p;
    if (maker && model) machine_name[k++] = ' ';
    for (const char* p = model; p && *p && k < 94; p++) machine_name[k++] = *p;
    if (k == 0) { const char* u = "unknown computer"; while (*u) machine_name[k++] = *u++; }
    machine_name[k] = '\0';
    // The file
    const char* d = CONFIG_MACHINES_DIR "/";
    k = 0;
    while (*d) machine_file[k++] = *d++;
    for (const char* p = machine_id; *p; p++) machine_file[k++] = *p;
    const char* x = ".conf";
    while (*x) machine_file[k++] = *x++;
    machine_file[k] = '\0';
}

const char* machine_config_file(void) { return machine_file; }
const char* machine_description(void) { return machine_name; }

const char* config_file(int scope) { return scope == CONFIG_MACHINE ? machine_file : CONFIG_SYSTEM_FILE; }

#define CONF_MAX 8192

static int is_space(char c) { return c == ' ' || c == '\t'; }

// Where the line for key starts in text, -1 if none. *vs, *ve: its value.
static int find_key(const char* text, int len, const char* key, int* vs, int* ve) {
    int i = 0;
    while (i < len) {
        int ls = i, le = i;
        while (le < len && text[le] != '\n') le++;
        int p = ls;
        while (p < le && is_space(text[p])) p++;
        int k = 0;
        while (key[k] && p + k < le && text[p + k] == key[k]) k++;
        if (!key[k] && text[p] != '#') {
            int q = p + k;
            while (q < le && is_space(text[q])) q++;
            if (q < le && text[q] == '=') {
                q++;
                while (q < le && is_space(text[q])) q++;
                int e = le;
                while (e > q && (is_space(text[e - 1]) || text[e - 1] == '\r')) e--;
                *vs = q; *ve = e;
                return ls;
            }
        }
        i = le + 1;
    }
    return -1;
}

int config_get(int scope, const char* key, char* out, int max) {
    static char text[CONF_MAX + 1];
    uint32_t size = 0;
    if (max <= 0) return 0;
    out[0] = '\0';
    if (!ext2_read_file(config_file(scope), text, CONF_MAX, &size)) return 0;
    int len = size > CONF_MAX ? CONF_MAX : (int)size;
    text[len] = '\0';
    int vs, ve;
    if (find_key(text, len, key, &vs, &ve) < 0) return 0;
    int n = 0;
    while (vs < ve && n < max - 1) out[n++] = text[vs++];
    out[n] = '\0';
    return 1;
}

static int put(char* buf, int k, const char* s) {
    while (*s && k < 2 * CONF_MAX) buf[k++] = *s++;
    return k;
}

// Changes (or adds) one line, keeping every other line and comment as it is
int config_set(int scope, const char* key, const char* value) {
    static char text[CONF_MAX + 1], out[2 * CONF_MAX + 256];
    for (const char* p = key; *p; p++) if (*p == '=' || *p == '\n' || is_space(*p)) return 0;
    for (const char* p = value; *p; p++) if (*p == '\n') return 0;
    const char* file = config_file(scope);
    ext2_make_directory(CONFIG_DIR);                 // -1 if they are already there
    if (scope == CONFIG_MACHINE) ext2_make_directory(CONFIG_MACHINES_DIR);
    uint32_t size = 0;
    int len = 0;
    if (ext2_read_file(file, text, CONF_MAX, &size)) len = size > CONF_MAX ? CONF_MAX : (int)size;
    text[len] = '\0';
    int k = 0;
    if (len == 0) {
        k = put(out, k, scope == CONFIG_MACHINE ? "# Third-Millennium OS - the settings of this computer: "
                                                : "# Third-Millennium OS - the settings of the system\n");
        if (scope == CONFIG_MACHINE) { k = put(out, k, machine_name); k = put(out, k, "\n"); }
    }
    int vs, ve;
    int ls = find_key(text, len, key, &vs, &ve);
    if (ls >= 0) {
        for (int i = 0; i < vs; i++) out[k++] = text[i];
        k = put(out, k, value);
        for (int i = ve; i < len; i++) out[k++] = text[i];
    } else {
        for (int i = 0; i < len; i++) out[k++] = text[i];
        if (len && text[len - 1] != '\n') out[k++] = '\n';
        k = put(out, k, key);
        k = put(out, k, " = ");
        k = put(out, k, value);
        out[k++] = '\n';
    }
    return ext2_write_file(file, out, (uint32_t)k) == 1;
}
