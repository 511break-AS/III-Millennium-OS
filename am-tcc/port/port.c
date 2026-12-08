// Third-Millennium Operating System - the C library tcc runs on
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// tcc is a big, ordinary C program: it wants a C library that behaves as
// the standard says (formatted printing with every flag, files it can seek
// in, setjmp for its errors, strtod for float constants). The system's own
// library (antem_libc) has its own ways (printf returns nothing, FILE is a
// buffer of the old syscalls), so tcc gets this one, small and complete
// enough, made only of syscalls. Programs compiled BY tcc still use
// antem_libc: this file is only inside tcc.edxi.
//
// Files: the system's descriptors read and write whole files and cannot
// seek, so a file opened here is read whole into memory (reads and lseek
// are served from there), and a file written here is kept in memory and
// written to disk at close.

#include <stddef.h>
#include <stdarg.h>
#include <stdint.h>
#include "include/stdlib.h"
#include "include/stdio.h"
#include "include/string.h"
#include "include/errno.h"
#include "include/fcntl.h"
#include "include/unistd.h"
#include "include/time.h"
#include "include/sys/time.h"
#include "include/sys/stat.h"

int errno;

// ----------------------------------------------------------------------------
// SYSCALLS (numbers and forms as in antem_libc)
// ----------------------------------------------------------------------------
typedef struct { int fd; char *buf; int count; int res; } io_req_t;

static int sys_read(int fd, void *buf, int n) {
    io_req_t r = { fd, (char *)buf, n, -1 };
    __asm__ volatile ("int $0x80" : : "a"(46), "b"((unsigned)&r) : "memory");
    return r.res;
}
static int sys_write(int fd, const void *buf, int n) {
    io_req_t r = { fd, (char *)buf, n, -1 };
    __asm__ volatile ("int $0x80" : : "a"(47), "b"((unsigned)&r) : "memory");
    return r.res;
}
static int sys_open(const char *path, int mode) {        // 0 read, 1 write, 2 append
    int res = -1;
    __asm__ volatile ("int $0x80" : : "a"(52), "b"((unsigned)path), "c"(mode), "d"((unsigned)&res) : "memory");
    return res;
}
static int sys_close(int fd) {
    int res = -1;
    __asm__ volatile ("int $0x80" : : "a"(48), "b"(fd), "d"((unsigned)&res) : "memory");
    return res;
}
static int sys_stat(const char *path, int *type, unsigned *size) {
    int out[2] = { 0, 0 }, res = -1;
    __asm__ volatile ("int $0x80" : : "a"(53), "b"((unsigned)path), "c"((unsigned)out), "d"((unsigned)&res) : "memory");
    if (res == 0) { *type = out[0]; *size = (unsigned)out[1]; }
    return res;
}
static int sys_path(int n, const char *path, int arg) {
    int res = -1;
    __asm__ volatile ("int $0x80" : : "a"(n), "b"((unsigned)path), "c"(arg), "d"((unsigned)&res) : "memory");
    return res;
}
static void sys_memory_map(unsigned *out) {
    __asm__ volatile ("int $0x80" : : "a"(84), "b"((unsigned)out) : "memory");
}
typedef struct { int second, minute, hour, day, month, year; } rtc_time_t;
static void sys_get_time(rtc_time_t *t) {
    __asm__ volatile ("int $0x80" : : "a"(33), "b"((unsigned)t) : "memory");
}

void exit(int status) {
    fflush(stdout);
    __asm__ volatile ("int $0x80" : : "a"(13), "b"(status));
    for (;;) ;
}
void abort(void) { exit(134); }

// ----------------------------------------------------------------------------
// START: the kernel jumps to the first byte after the header (.entry, first
// in app_linker.ld); the command line is split as antem_libc does
// ----------------------------------------------------------------------------
extern int main(int argc, char **argv);
extern char _end[];
static void port_start(void);
static void heap_init(void);

__attribute__((section(".entry"), naked)) void _start(void) {
    __asm__ volatile ("call port_start");
}

#define ARGV_MAX 64
static char args_copy[2048];
static char *args_v[ARGV_MAX + 1];

__attribute__((used)) static void port_start(void) {
    unsigned map[4];
    sys_memory_map(map);
    heap_init();
    const char *src = (const char *)map[1];
    int argc = 0, k = 0, i = 0;
    while (src[i] && k < (int)sizeof(args_copy) - 1 && argc < ARGV_MAX) {
        while (src[i] == ' ') i++;
        if (!src[i]) break;
        args_v[argc++] = &args_copy[k];
        if (src[i] == '"') {
            i++;
            while (src[i] && src[i] != '"' && k < (int)sizeof(args_copy) - 1) args_copy[k++] = src[i++];
            if (src[i] == '"') i++;
        } else {
            while (src[i] && src[i] != ' ' && k < (int)sizeof(args_copy) - 1) args_copy[k++] = src[i++];
        }
        args_copy[k++] = 0;
    }
    args_v[argc] = 0;
    exit(main(argc, args_v));
}

// ----------------------------------------------------------------------------
// MEMORY: blocks of a power of two (16 bytes to the whole heap), a free list
// for each size, new blocks cut from the heap. tcc allocates and frees a
// lot of small things: every call costs a few instructions, nothing is
// walked. A block wastes at most half of itself.
// ----------------------------------------------------------------------------
#define HDR 16                         // the size class, kept 16-aligned
static char *heap_cur, *heap_end;
static void *free_list[32];

static void heap_init(void) {
    unsigned map[4];
    sys_memory_map(map);
    heap_cur = (char *)(((unsigned)_end + 4095) & ~4095u);
    heap_end = (char *)map[0];
}

static int size_class(size_t n) {
    int c = 4;                                     // 16 bytes
    while (((size_t)1 << c) < n + HDR) c++;
    return c;
}

void *malloc(size_t n) {
    if (n > 0x7FFFFFF0u) { errno = ENOMEM; return 0; }
    int c = size_class(n);
    char *b;
    if (free_list[c]) {
        b = free_list[c];
        free_list[c] = *(void **)(b + HDR);
    } else {
        size_t sz = (size_t)1 << c;
        if ((size_t)(heap_end - heap_cur) < sz) { errno = ENOMEM; return 0; }
        b = heap_cur;
        heap_cur += sz;
    }
    *(int *)b = c;
    return b + HDR;
}

void free(void *p) {
    if (!p) return;
    char *b = (char *)p - HDR;
    int c = *(int *)b;
    *(void **)(b + HDR) = free_list[c];
    free_list[c] = b;
}

void *calloc(size_t n, size_t m) {
    size_t t = n * m;
    if (m && t / m != n) return 0;
    void *p = malloc(t);
    if (p) memset(p, 0, t);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return 0; }
    int c = *(int *)((char *)p - HDR);
    size_t room = ((size_t)1 << c) - HDR;
    if (n <= room) return p;
    void *q = malloc(n);
    if (!q) return 0;
    memcpy(q, p, room);
    free(p);
    return q;
}

// ----------------------------------------------------------------------------
// STRINGS
// ----------------------------------------------------------------------------
void *memcpy(void *d, const void *s, size_t n) {
    char *a = d; const char *b = s;
    while (n >= 4) { *(uint32_t *)a = *(const uint32_t *)b; a += 4; b += 4; n -= 4; }
    while (n--) *a++ = *b++;
    return d;
}
void *memmove(void *d, const void *s, size_t n) {
    char *a = d; const char *b = s;
    if (a == b || !n) return d;
    if (a < b || a >= b + n) return memcpy(d, s, n);
    a += n; b += n;
    while (n--) *--a = *--b;
    return d;
}
void *memset(void *d, int c, size_t n) {
    unsigned char *a = d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}
int memcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *a = s;
    for (; n; n--, a++) if (*a == (unsigned char)c) return (void *)a;
    return 0;
}
size_t strlen(const char *s) { const char *e = s; while (*e) e++; return e - s; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strncat(char *d, const char *s, size_t n) {
    char *e = d + strlen(d);
    while (n-- && *s) *e++ = *s++;
    *e = 0;
    return d;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int strcasecmp(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) a++, b++;
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}
int strncasecmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (lower(*a) != lower(*b)) return lower((unsigned char)*a) - lower((unsigned char)*b);
        if (!*a) return 0;
    }
    return 0;
}
char *strchr(const char *s, int c) {
    for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; }
}
char *strrchr(const char *s, int c) {
    const char *r = 0;
    for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char *)r; }
}
char *strstr(const char *h, const char *n) {
    size_t l = strlen(n);
    for (; *h; h++) if (!strncmp(h, n, l)) return (char *)h;
    return l ? 0 : (char *)h;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}
char *strerror(int e) {
    switch (e) {
    case ENOENT: return "No such file or directory";
    case ENOMEM: return "Out of memory";
    case EBADF:  return "Bad file descriptor";
    case EMFILE: return "Too many open files";
    case EIO:    return "Input/output error";
    default:     return "Error";
    }
}

// ----------------------------------------------------------------------------
// NUMBERS
// ----------------------------------------------------------------------------
static int isspace_(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static int digit_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

unsigned long long strtoull(const char *s, char **end, int base) {
    const char *p = s;
    while (isspace_(*p)) p++;
    int neg = 0;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit_val(p[2]) < 16) {
        p += 2; base = 16;
    } else if (base == 0) base = (*p == '0') ? 8 : 10;
    unsigned long long v = 0;
    const char *start = p;
    for (; digit_val(*p) < base; p++) v = v * base + digit_val(*p);
    if (end) *end = (char *)(p == start ? s : p);
    return neg ? -v : v;
}
long long strtoll(const char *s, char **end, int base) { return (long long)strtoull(s, end, base); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long strtol(const char *s, char **end, int base) { return (long)strtoull(s, end, base); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }
int abs(int x) { return x < 0 ? -x : x; }

// x * 2^e, on the x87 (fscale)
long double ldexpl(long double x, int e) {
    long double r;
    __asm__ ("fscale" : "=t"(r) : "0"(x), "u"((long double)e));
    return r;
}
double ldexp(double x, int e) { return (double)ldexpl(x, e); }
double fabs(double x) { return x < 0 ? -x : x; }
double frexp(double x, int *e) {
    *e = 0;
    if (x == 0) return x;
    double a = fabs(x);
    while (a >= 1) { a /= 2; (*e)++; }
    while (a < 0.5) { a *= 2; (*e)--; }
    return x < 0 ? -a : a;
}

// Decimal (and hexadecimal) floating numbers: the digits are gathered as a
// 64-bit integer (19 digits, the rest only move the exponent), then
// scaled by a power of ten made by squaring, on the x87's 64-bit mantissa
static long double pow10l_(int e) {
    long double r = 1, b = 10;
    int n = e < 0 ? -e : e;
    while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
    return e < 0 ? 1 / r : r;
}
long double strtold(const char *s, char **end) {
    const char *p = s;
    while (isspace_(*p)) p++;
    int neg = 0;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    const char *digits = p;
    unsigned long long m = 0;
    int ex = 0, nd = 0, any = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {            // 0x1.8p3
        p += 2;
        for (; digit_val(*p) < 16; p++, any = 1)
            if (m < (1ULL << 59)) m = m * 16 + digit_val(*p); else ex += 4;
        if (*p == '.') for (p++; digit_val(*p) < 16; p++, any = 1)
            if (m < (1ULL << 59)) { m = m * 16 + digit_val(*p); ex -= 4; }
        if (any && (*p == 'p' || *p == 'P')) {
            char *q; long e = strtol(p + 1, &q, 10);
            if (q != p + 1) { ex += (int)e; p = q; }
        }
        if (end) *end = (char *)(any ? p : s);
        long double v = ldexpl((long double)m, ex);
        return neg ? -v : v;
    }
    for (; *p >= '0' && *p <= '9'; p++, any = 1)
        if (nd < 19) { m = m * 10 + (*p - '0'); if (m) nd++; } else ex++;
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++, any = 1)
        if (nd < 19) { m = m * 10 + (*p - '0'); if (m) nd++; ex--; }
    if (!any) { if (end) *end = (char *)s; return 0; }
    if (*p == 'e' || *p == 'E') {
        char *q; long e = strtol(p + 1, &q, 10);
        if (q != p + 1 && (p[1] == '+' || p[1] == '-' || (p[1] >= '0' && p[1] <= '9'))) { ex += (int)e; p = q; }
    }
    (void)digits;
    if (end) *end = (char *)p;
    long double v = (long double)m;
    if (ex > 4950) v = m ? 1.0L / 0.0L : 0;
    else if (ex < -4950) v = 0;
    else v = ex < 0 ? v / pow10l_(-ex) : v * pow10l_(ex);
    return neg ? -v : v;
}
double strtod(const char *s, char **end) { return (double)strtold(s, end); }
float strtof(const char *s, char **end) { return (float)strtold(s, end); }
double atof(const char *s) { return strtod(s, 0); }

// gcc 15 asks for division and remainder at once; libtcc1 (linked in)
// has the division
unsigned long long __udivdi3(unsigned long long a, unsigned long long b);
unsigned long long __udivmoddi4(unsigned long long a, unsigned long long b, unsigned long long *r) {
    unsigned long long q = __udivdi3(a, b);
    if (r) *r = a - q * b;
    return q;
}

// A plain shell sort: tcc sorts little
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    char *a = base;
    char tmp[256];
    char *t = size <= sizeof tmp ? tmp : malloc(size);
    for (size_t gap = n / 2; gap > 0; gap /= 2)
        for (size_t i = gap; i < n; i++) {
            memcpy(t, a + i * size, size);
            size_t j = i;
            while (j >= gap && cmp(a + (j - gap) * size, t) > 0) {
                memcpy(a + j * size, a + (j - gap) * size, size);
                j -= gap;
            }
            memcpy(a + j * size, t, size);
        }
    if (t != tmp) free(t);
}

char *getenv(const char *name) { (void)name; return 0; }

// ----------------------------------------------------------------------------
// FILES: descriptors 0-2 are the process's streams; from 3 on, files held
// in memory (see the top)
// ----------------------------------------------------------------------------
typedef struct {
    int used, writing;
    char *data;
    size_t size, cap, pos;
    char *path;
} pfd_t;
#define PFD_MAX 64
static pfd_t pfds[PFD_MAX];

static pfd_t *pfd(int fd) {
    if (fd < 3 || fd >= 3 + PFD_MAX || !pfds[fd - 3].used) { errno = EBADF; return 0; }
    return &pfds[fd - 3];
}

int open(const char *path, int flags, ...) {
    int i;
    for (i = 0; i < PFD_MAX && pfds[i].used; i++) ;
    if (i == PFD_MAX) { errno = EMFILE; return -1; }
    pfd_t *f = &pfds[i];
    memset(f, 0, sizeof *f);
    if (flags & 3) {                                   // writing: kept until close
        f->writing = 1;
        f->path = strdup(path);
        if (flags & O_APPEND) {
            // what is there already, then the new bytes after it
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                pfd_t *o = pfd(fd);
                f->data = o->data; f->size = f->cap = f->pos = o->size;
                o->data = 0;
                close(fd);
            }
        }
        f->used = 1;
        return i + 3;
    }
    int type; unsigned size;
    if (sys_stat(path, &type, &size) != 0 || type != 0) { errno = ENOENT; return -1; }
    int os = sys_open(path, 0);
    if (os < 0) { errno = ENOENT; return -1; }
    f->cap = size + 1;
    f->data = malloc(f->cap);
    if (!f->data) { sys_close(os); errno = ENOMEM; return -1; }
    for (;;) {
        if (f->size == f->cap) {
            char *n = realloc(f->data, f->cap * 2);
            if (!n) break;
            f->data = n; f->cap *= 2;
        }
        int r = sys_read(os, f->data + f->size, (int)(f->cap - f->size));
        if (r <= 0) break;
        f->size += r;
    }
    sys_close(os);
    f->used = 1;
    return i + 3;
}

ssize_t read(int fd, void *buf, size_t n) {
    if (fd < 3) return sys_read(fd, buf, (int)n);
    pfd_t *f = pfd(fd);
    if (!f) return -1;
    if (f->pos >= f->size) return 0;
    if (n > f->size - f->pos) n = f->size - f->pos;
    memcpy(buf, f->data + f->pos, n);
    f->pos += n;
    return (ssize_t)n;
}

ssize_t write(int fd, const void *buf, size_t n) {
    if (fd < 3) return sys_write(fd, buf, (int)n);
    pfd_t *f = pfd(fd);
    if (!f || !f->writing) return -1;
    if (f->pos + n > f->cap) {
        size_t c = f->cap ? f->cap : 4096;
        while (c < f->pos + n) c *= 2;
        char *d = realloc(f->data, c);
        if (!d) { errno = ENOMEM; return -1; }
        f->data = d; f->cap = c;
    }
    if (f->pos > f->size) memset(f->data + f->size, 0, f->pos - f->size);
    memcpy(f->data + f->pos, buf, n);
    f->pos += n;
    if (f->pos > f->size) f->size = f->pos;
    return (ssize_t)n;
}

off_t lseek(int fd, off_t off, int whence) {
    pfd_t *f = pfd(fd);
    if (!f) return -1;
    long p = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)f->pos + off : (long)f->size + off;
    if (p < 0) { errno = EINVAL; return -1; }
    f->pos = (size_t)p;
    return p;
}

// A file written to this path stays in memory (antem_tcc.c takes tcc's
// output from here, puts the header on it and only then writes it)
const char *port_capture_path;
char *port_capture_data;
size_t port_capture_size;

int close(int fd) {
    if (fd < 3) return 0;
    pfd_t *f = pfd(fd);
    if (!f) return -1;
    int res = 0;
    if (f->writing && port_capture_path && !strcmp(f->path, port_capture_path)) {
        free(port_capture_data);
        port_capture_data = f->data;
        port_capture_size = f->size;
        f->data = 0;
        free(f->path);
    } else if (f->writing) {
        // the system writes the file whole when its descriptor closes
        int os = sys_open(f->path, 1);
        if (os < 0) res = -1;
        else {
            size_t done = 0;
            while (done < f->size) {
                int w = sys_write(os, f->data + done, (int)(f->size - done));
                if (w <= 0) { res = -1; break; }
                done += w;
            }
            if (sys_close(os) != 0) res = -1;
        }
        if (res) errno = EIO;
        free(f->path);
    }
    free(f->data);
    f->used = 0;
    return res;
}

int unlink(const char *path) { return sys_path(54, path, 0) == 0 ? 0 : -1; }
int remove(const char *path) { return unlink(path); }
int rename(const char *a, const char *b) { (void)a; (void)b; return -1; }

char *getcwd(char *buf, size_t n) {
    __asm__ volatile ("int $0x80" : : "a"(50), "b"((unsigned)buf), "c"(n) : "memory");
    return buf;
}

int stat(const char *path, struct stat *st) {
    int type; unsigned size;
    if (sys_stat(path, &type, &size) != 0) { errno = ENOENT; return -1; }
    st->st_mode = type ? 0040000 : 0100000;
    st->st_size = size;
    return 0;
}

// The path made absolute and tidied (no "." or ".."), as tcc wants for its
// file names
char *realpath(const char *path, char *out) {
    char tmp[1024];
    if (path[0] == '/') strncpy(tmp, path, sizeof tmp - 1);
    else {
        getcwd(tmp, sizeof tmp);
        if (strlen(tmp) > 1) strcat(tmp, "/");
        strncat(tmp, path, sizeof tmp - strlen(tmp) - 1);
    }
    tmp[sizeof tmp - 1] = 0;
    if (!out) out = malloc(1024);
    if (!out) return 0;
    size_t o = 0;
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        char *e = p; while (*e && *e != '/') e++;
        size_t l = e - p;
        if (l == 0) break;
        if (l == 1 && p[0] == '.') ;
        else if (l == 2 && p[0] == '.' && p[1] == '.') { while (o > 0 && out[--o] != '/') ; }
        else if (o + l + 2 < 1024) { out[o++] = '/'; memcpy(out + o, p, l); o += l; }
        p = e;
    }
    if (o == 0) out[o++] = '/';
    out[o] = 0;
    return out;
}

int execvp(const char *file, char *const argv[]) { (void)file; (void)argv; errno = ENOENT; return -1; }

// ----------------------------------------------------------------------------
// STREAMS (FILE): a descriptor, an end flag, one character pushed back;
// writes to the terminal are gathered in a buffer emptied at each new
// line, so a message is one write
// ----------------------------------------------------------------------------
struct port_file {
    int fd, eof, err, back;
    char buf[512];
    int n;                         // bytes waiting in buf (terminal streams)
};
static FILE f_in = { 0, 0, 0, -1, {0}, 0 }, f_out = { 1, 0, 0, -1, {0}, 0 }, f_err = { 2, 0, 0, -1, {0}, 0 };
FILE *stdin = &f_in, *stdout = &f_out, *stderr = &f_err;

FILE *fdopen(int fd, const char *mode) {
    (void)mode;
    FILE *f = calloc(1, sizeof(FILE));
    if (!f) return 0;
    f->fd = fd; f->back = -1;
    return f;
}
FILE *fopen(const char *path, const char *mode) {
    int fl = O_RDONLY;
    if (mode[0] == 'w') fl = O_WRONLY | O_CREAT | O_TRUNC;
    if (mode[0] == 'a') fl = O_WRONLY | O_CREAT | O_APPEND;
    if (strchr(mode, '+') && mode[0] == 'r') fl = O_RDWR;
    int fd = open(path, fl);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}
int fflush(FILE *f) {
    if (!f) { fflush(stdout); fflush(stderr); return 0; }
    if (f->n) { write(f->fd, f->buf, f->n); f->n = 0; }
    return 0;
}
int fclose(FILE *f) {
    fflush(f);
    int r = close(f->fd);
    if (f != stdin && f != stdout && f != stderr) free(f);
    return r;
}
size_t fwrite(const void *p, size_t size, size_t n, FILE *f) {
    size_t t = size * n;
    if (!t) return 0;
    if (f->fd < 3) {
        const char *s = p;
        for (size_t i = 0; i < t; i++) {
            f->buf[f->n++] = s[i];
            if (f->n == (int)sizeof f->buf || s[i] == '\n') fflush(f);
        }
        return n;
    }
    ssize_t w = write(f->fd, p, t);
    if (w < 0) { f->err = 1; return 0; }
    return (size_t)w / size;
}
size_t fread(void *p, size_t size, size_t n, FILE *f) {
    size_t t = size * n, got = 0;
    if (!t) return 0;
    char *d = p;
    if (f->back >= 0) { d[got++] = (char)f->back; f->back = -1; }
    while (got < t) {
        ssize_t r = read(f->fd, d + got, t - got);
        if (r <= 0) { f->eof = 1; break; }
        got += r;
    }
    return got / size;
}
int fputc(int c, FILE *f) { unsigned char ch = (unsigned char)c; return fwrite(&ch, 1, 1, f) ? ch : EOF; }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { return fwrite(s, 1, strlen(s), f) ? 0 : EOF; }
int puts(const char *s) { fputs(s, stdout); return fputc('\n', stdout); }
int fgetc(FILE *f) { unsigned char c; return fread(&c, 1, 1, f) ? c : EOF; }
int getc(FILE *f) { return fgetc(f); }
int ungetc(int c, FILE *f) { if (c == EOF) return EOF; f->back = c; f->eof = 0; return c; }
char *fgets(char *s, int n, FILE *f) {
    int i = 0;
    while (i < n - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (!i) return 0;
    s[i] = 0;
    return s;
}
int fseek(FILE *f, long off, int whence) {
    fflush(f);
    f->back = -1; f->eof = 0;
    return lseek(f->fd, off, whence) < 0 ? -1 : 0;
}
long ftell(FILE *f) { return lseek(f->fd, 0, SEEK_CUR); }
int feof(FILE *f) { return f->eof; }
int ferror(FILE *f) { return f->err; }
void perror(const char *s) {
    if (s && *s) { fputs(s, stderr); fputs(": ", stderr); }
    fputs(strerror(errno), stderr);
    fputc('\n', stderr);
}
int sscanf(const char *s, const char *fmt, ...) { (void)s; (void)fmt; return 0; }

// ----------------------------------------------------------------------------
// FORMATTED OUTPUT: flags - + space # 0, width, precision, * for both,
// lengths hh h l ll z j t L, conversions d i u o x X c s p n % f F e E g G
// ----------------------------------------------------------------------------
typedef struct { char *s; size_t n, len; FILE *f; } sink_t;

static void out_c(sink_t *k, char c) {
    if (k->f) fputc(c, k->f);
    else if (k->len + 1 < k->n) k->s[k->len] = c;
    k->len++;
}
static void out_pad(sink_t *k, char c, int n) { while (n-- > 0) out_c(k, c); }

// Digits of a non-negative long double, for %f %e %g: the value scaled to
// an integer with the digits wanted (rounded by adding one half), written
// out, the decimal point put in. Up to 18 significant digits (64 bits).
static int utoa_(char *b, unsigned long long v) {
    char r[24]; int n = 0, k = 0;
    do { r[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) b[k++] = r[--n];
    return k;
}
// v = d.ddd x 10^e10 with prec digits after the point: the digits, and e10
static unsigned long long sci_digits(long double v, int prec, int *e10) {
    int e = 0;
    if (v != 0) {
        while (v >= 10) { v /= 10; e++; }
        while (v < 1) { v *= 10; e--; }
    }
    unsigned long long n = (unsigned long long)(v * pow10l_(prec) + 0.5L);
    unsigned long long lim = (unsigned long long)pow10l_(prec + 1);
    if (n >= lim) { n /= 10; e++; }
    *e10 = e;
    return n;
}
static int fmt_float(char *buf, long double v, int prec, char conv, int alt) {
    int n = 0, up = conv < 'a';
    if (v != v) { strcpy(buf, up ? "NAN" : "nan"); return 3; }
    if (v > 1.18e4932L) { strcpy(buf, up ? "INF" : "inf"); return 3; }
    if (prec < 0) prec = 6;
    char kind = conv | 32;
    int strip = 0;
    if (kind == 'g') {
        if (prec == 0) prec = 1;
        if (prec > 18) prec = 18;
        int x;
        sci_digits(v, prec - 1, &x);
        if (x < prec && x >= -4) { kind = 'f'; prec = prec - 1 - x; }
        else { kind = 'e'; prec = prec - 1; }
        strip = !alt;
    }
    if (prec > 17 && kind == 'e') prec = 17;
    if (kind == 'f' && v * pow10l_(prec) >= 1.8e19L) {
        // too big for 64 bits: the leading digits, then zeros
        kind = 'e'; if (prec > 17) prec = 17;
    }
    char dg[40];
    int nd;
    if (kind == 'f') {
        if (prec > 18) prec = 18;
        unsigned long long iv = (unsigned long long)(v * pow10l_(prec) + 0.5L);
        nd = utoa_(dg, iv);
        while (nd <= prec) {                              // at least one digit before the point
            memmove(dg + 1, dg, nd); dg[0] = '0'; nd++;
        }
        int ip = nd - prec;
        int fr = prec;
        if (strip) while (fr > 0 && dg[ip + fr - 1] == '0') fr--;
        memcpy(buf, dg, ip); n = ip;
        if (fr > 0 || alt) buf[n++] = '.';
        memcpy(buf + n, dg + ip, fr); n += fr;
    } else {
        int x;
        unsigned long long iv = sci_digits(v, prec, &x);
        nd = utoa_(dg, iv);
        while (nd < prec + 1) dg[nd++] = '0';
        int fr = prec;
        if (strip) while (fr > 0 && dg[fr] == '0') fr--;
        buf[n++] = dg[0];
        if (fr > 0 || alt) buf[n++] = '.';
        memcpy(buf + n, dg + 1, fr); n += fr;
        buf[n++] = up ? 'E' : 'e';
        buf[n++] = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
        if (x >= 100) buf[n++] = (char)('0' + x / 100);
        buf[n++] = (char)('0' + x / 10 % 10);
        buf[n++] = (char)('0' + x % 10);
    }
    buf[n] = 0;
    return n;
}

static int do_format(sink_t *k, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { out_c(k, *fmt); continue; }
        fmt++;
        int left = 0, plus = 0, space = 0, alt = 0, zero = 0;
        for (;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == ' ') space = 1;
            else if (*fmt == '#') alt = 1;
            else if (*fmt == '0') zero = 1;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = 1; width = -width; } fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int len = 0;                                     // 1 l, 2 ll, -1 h, -2 hh, 3 L
        for (;; fmt++) {
            if (*fmt == 'l') len = len == 1 ? 2 : 1;
            else if (*fmt == 'h') len = len == -1 ? -2 : -1;
            else if (*fmt == 'L') len = 3;
            else if (*fmt == 'z' || *fmt == 't' || *fmt == 'j') len = *fmt == 'j' ? 2 : 0;
            else break;
        }
        char c = *fmt;
        if (!c) break;
        char tmp[96];
        const char *body = tmp;
        int blen = 0;
        const char *prefix = "";
        switch (c) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': case 'p': {
            unsigned long long v;
            int neg = 0;
            int base = c == 'o' ? 8 : (c == 'x' || c == 'X' || c == 'p') ? 16 : 10;
            if (c == 'p') { v = (unsigned)(uintptr_t)va_arg(ap, void *); alt = 1; }
            else if (c == 'd' || c == 'i') {
                long long s = len == 2 ? va_arg(ap, long long) : va_arg(ap, int);
                if (len == -1) s = (short)s;
                if (len == -2) s = (signed char)s;
                if (s < 0) { neg = 1; v = -(unsigned long long)s; } else v = s;
            } else {
                v = len == 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
                if (len == -1) v = (unsigned short)v;
                if (len == -2) v = (unsigned char)v;
            }
            const char *dg = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char rev[40]; int r = 0;
            while (v) { rev[r++] = dg[v % base]; v /= base; }
            if (prec < 0) prec = 1; else zero = 0;
            while (r < prec) rev[r++] = '0';
            if (c == 'o' && alt && (r == 0 || rev[r - 1] != '0')) rev[r++] = '0';
            for (int i = 0; i < r; i++) tmp[i] = rev[r - 1 - i];
            blen = r;
            if (neg) prefix = "-"; else if (plus && (c == 'd' || c == 'i')) prefix = "+";
            else if (space && (c == 'd' || c == 'i')) prefix = " ";
            if (alt && (c == 'x' || c == 'p') && blen) prefix = "0x";
            if (alt && c == 'X' && blen) prefix = "0X";
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            long double v = len == 3 ? va_arg(ap, long double) : va_arg(ap, double);
            if (v < 0) { prefix = "-"; v = -v; }
            else if (plus) prefix = "+";
            else if (space) prefix = " ";
            blen = fmt_float(tmp, v, prec, c, alt);
            break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); blen = 1; zero = 0; break;
        case 's': {
            body = va_arg(ap, const char *);
            if (!body) body = "(null)";
            blen = 0;
            while (body[blen] && (prec < 0 || blen < prec)) blen++;
            zero = 0;
            break;
        }
        case 'n': *va_arg(ap, int *) = (int)k->len; continue;
        default: out_c(k, c); continue;
        }
        int plen = (int)strlen(prefix);
        int pad = width - blen - plen;
        if (!left && !zero) out_pad(k, ' ', pad);
        for (int i = 0; i < plen; i++) out_c(k, prefix[i]);
        if (!left && zero) out_pad(k, '0', pad);
        for (int i = 0; i < blen; i++) out_c(k, body[i]);
        if (left) out_pad(k, ' ', pad);
    }
    if (k->n) k->s[k->len < k->n ? k->len : k->n - 1] = 0;
    return (int)k->len;
}

int vsnprintf(char *s, size_t n, const char *fmt, va_list ap) { sink_t k = { s, n, 0, 0 }; return do_format(&k, fmt, ap); }
int vsprintf(char *s, const char *fmt, va_list ap) { return vsnprintf(s, 0x7FFFFFFF, fmt, ap); }
int vfprintf(FILE *f, const char *fmt, va_list ap) { sink_t k = { 0, 0, 0, f }; return do_format(&k, fmt, ap); }
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int snprintf(char *s, size_t n, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(s, n, fmt, ap); va_end(ap); return r; }
int sprintf(char *s, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsprintf(s, fmt, ap); va_end(ap); return r; }
int fprintf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(f, fmt, ap); va_end(ap); return r; }
int printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(stdout, fmt, ap); va_end(ap); return r; }

// ----------------------------------------------------------------------------
// TIME (__DATE__ and __TIME__): the motherboard's clock, two-digit year
// ----------------------------------------------------------------------------
static struct tm the_tm;
time_t time(time_t *t) {
    rtc_time_t r;
    sys_get_time(&r);
    // seconds since 2000, only to be told apart (localtime reads the clock again)
    time_t v = ((((r.year * 12 + r.month) * 31 + r.day) * 24 + r.hour) * 60 + r.minute) * 60 + r.second;
    if (t) *t = v;
    return v;
}
struct tm *localtime(const time_t *t) {
    (void)t;
    rtc_time_t r;
    sys_get_time(&r);
    the_tm.tm_sec = r.second; the_tm.tm_min = r.minute; the_tm.tm_hour = r.hour;
    the_tm.tm_mday = r.day; the_tm.tm_mon = r.month - 1; the_tm.tm_year = r.year + 100;
    return &the_tm;
}
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    unsigned ticks = 0;
    __asm__ volatile ("int $0x80" : : "a"(25), "b"((unsigned)&ticks) : "memory");
    tv->tv_sec = ticks / 100;
    tv->tv_usec = (ticks % 100) * 10000;
    return 0;
}
clock_t clock(void) { struct timeval tv; gettimeofday(&tv, 0); return tv.tv_sec * 100 + tv.tv_usec / 10000; }

// ----------------------------------------------------------------------------
// SETJMP: tcc leaves a failed compilation through longjmp
// ----------------------------------------------------------------------------
__asm__(
    ".globl setjmp\n"
    "setjmp:\n"
    "  movl 4(%esp), %eax\n"
    "  movl %ebx, 0(%eax)\n"
    "  movl %esi, 4(%eax)\n"
    "  movl %edi, 8(%eax)\n"
    "  movl %ebp, 12(%eax)\n"
    "  leal 4(%esp), %ecx\n"          // the stack as the caller will see it
    "  movl %ecx, 16(%eax)\n"
    "  movl (%esp), %ecx\n"           // where to come back
    "  movl %ecx, 20(%eax)\n"
    "  xorl %eax, %eax\n"
    "  ret\n"
    ".globl longjmp\n"
    "longjmp:\n"
    "  movl 4(%esp), %edx\n"
    "  movl 8(%esp), %eax\n"
    "  testl %eax, %eax\n"
    "  jnz 1f\n"
    "  incl %eax\n"
    "1:\n"
    "  movl 0(%edx), %ebx\n"
    "  movl 4(%edx), %esi\n"
    "  movl 8(%edx), %edi\n"
    "  movl 12(%edx), %ebp\n"
    "  movl 16(%edx), %esp\n"
    "  jmp *20(%edx)\n"
);
