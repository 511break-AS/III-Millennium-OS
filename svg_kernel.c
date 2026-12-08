// Third-Millennium Operating System - the SVG renderer inside the kernel
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The boot screen shows the system's logo, an SVG file (29-11-2026): the
// kernel draws it with the same renderer as the apps, antem_libc/svg.c,
// compiled a second time into the kernel (svg_k.o, see the makefile). What
// svg.c asks of a C library is here:
//   - malloc, realloc and free (zeroed memory, as an app's new heap pages
//     are) over an arena the kernel lends for one
//     drawing (svgk_arena) and takes back whole afterwards: a block is
//     handed out after the last one; the last block can grow in place and,
//     given back, is reused (most of svg.c's memory goes and comes in that
//     order); anything else is only given back with the arena. Out of
//     arena: 0, as malloc says when the memory is over;
//   - the few string functions it uses.
// Only the kernel uses these names: the apps have their own library.

typedef __SIZE_TYPE__ size_t;

static unsigned char* arena = 0;
static size_t arena_size = 0, arena_used = 0;

// The arena for the next drawing (0, 0: none)
void svgk_arena(void* p, size_t n) {
    arena = (unsigned char*)p;
    arena_size = n;
    arena_used = 0;
}

// Every block has 16 bytes before it: its size in the first four
#define HDR 16
static size_t block_size(void* p) { return *(size_t*)((unsigned char*)p - HDR); }

void* malloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!arena || arena_used + HDR + n > arena_size) return 0;
    unsigned char* h = arena + arena_used;
    *(size_t*)h = n;
    arena_used += HDR + n;
    // zeroed, as an app's fresh heap pages are: the renderer's layers
    // count on starting transparent
    for (size_t i = 0; i < n; i++) h[HDR + i] = 0;
    return h + HDR;
}

void free(void* p) {
    if (!p) return;
    unsigned char* b = (unsigned char*)p;
    if (b + block_size(p) == arena + arena_used) arena_used -= HDR + block_size(p);   // the last one
}

void* memcpy(void* dest, const void* src, size_t n);

void* realloc(void* p, size_t n) {
    if (!p) return malloc(n);
    size_t old = block_size(p);
    if (n <= old) return p;
    n = (n + 15) & ~(size_t)15;
    unsigned char* b = (unsigned char*)p;
    if (b + old == arena + arena_used) {                 // the last one: it grows where it is
        if (arena_used + (n - old) > arena_size) return 0;
        *(size_t*)(b - HDR) = n;
        arena_used += n - old;
        for (size_t i = old; i < n; i++) b[i] = 0;
        return p;
    }
    void* q = malloc(n);
    if (q) memcpy(q, p, old);
    return q;
}

void* memcpy(void* dest, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    while (n--) *d++ = *s++;
    return dest;
}

void* memset(void* s, int c, size_t n) {
    unsigned char* d = (unsigned char*)s;
    while (n--) *d++ = (unsigned char)c;
    return s;
}

void* memmove(void* dest, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    if (d < s) while (n--) *d++ = *s++;
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dest;
}

size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char* a, const char* b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}

char* strchr(const char* s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char*)s;
        if (!*s) return 0;
    }
}

char* strstr(const char* h, const char* n) {
    if (!*n) return (char*)h;
    for (; *h; h++) {
        size_t k = 0;
        while (n[k] && h[k] == n[k]) k++;
        if (!n[k]) return (char*)h;
    }
    return 0;
}

char* strcpy(char* d, const char* s) {
    char* r = d;
    while ((*d++ = *s++)) {}
    return r;
}

char* strncpy(char* d, const char* s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}

// svg_render_file's way to read a file: the kernel reads the logo itself
// and calls svg_render, so this says "no file"
int load_file_part(const char* path, void* buf, unsigned int off, unsigned int n, unsigned int* size) {
    (void)path; (void)buf; (void)off; (void)n; (void)size;
    return -1;
}
