// Third-Millennium Operating System - antem_libc: SVG images
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// BUILD: with the rest of the library (build_apps.sh). On the Mac, for
// previews, with -DSVG_HOST (the host's libc and math).
//
// How it works:
//  1. A small XML reader turns the text into a tree of elements (so forward
//     references, <use> and <style> sheets work).
//  2. The tree is walked with an inherited state: transform, fill, stroke,
//     opacities, line style. Every shape becomes a path: lines, Bezier
//     curves and arcs are cut into short segments, already transformed to
//     pixels.
//  3. Fills: a scanline rasterizer, 8 sub-rows per pixel row and exact
//     horizontal coverage, nonzero or evenodd. Strokes: every segment
//     becomes a quad, plus joins and caps, all with the same orientation
//     and filled together with nonzero, so they merge into one shape.
//  4. The color of every pixel: flat, or a linear/radial gradient looked up
//     in a 256-entry table. Compositing in premultiplied alpha.
//  5. Groups with an opacity, a filter, a clip path or a mask are drawn on a
//     layer of their own (as big as they are: measured first, and the
//     measure kept), then filtered, clipped, masked and put down at their
//     opacity (see LAYERS). Filters: gaussian blur, offset, flood, color
//     matrix, composite, merge, blend (as normal) and Perlin turbulence
//     (the specification's own code, so the same seed draws the same).
//  The tree lives in an arena and ids are found through a hash table: a
//  complex drawing has tens of thousands of pieces.

#ifdef SVG_HOST
#include <stdlib.h>
#include <string.h>
#include <math.h>
#else
#include "stdlib.h"
#include "string.h"
#include "stdio.h"
#endif
#include "svg.h"

typedef unsigned int u32;

// ============================================================================
// MATHS (the x87 has square root, sine, cosine and arctangent built in)
// ============================================================================
#ifdef SVG_HOST
static double m_sqrt(double x) { return x > 0 ? sqrt(x) : 0; }
static double m_sin(double x) { return sin(x); }
static double m_cos(double x) { return cos(x); }
static double m_atan2(double y, double x) { return atan2(y, x); }
#else
#ifdef __TINYC__
// tcc (the system's own compiler) does not know the x87 constraints t and
// u: the same instructions, through memory
static double m_sqrt(double x) { if (x <= 0) return 0; double r; __asm__("fldl %1; fsqrt; fstpl %0" : "=m"(r) : "m"(x)); return r; }
static double m_sin(double x) { double r; __asm__("fldl %1; fsin; fstpl %0" : "=m"(r) : "m"(x)); return r; }
static double m_cos(double x) { double r; __asm__("fldl %1; fcos; fstpl %0" : "=m"(r) : "m"(x)); return r; }
static double m_atan2(double y, double x) { double r; __asm__("fldl %1; fldl %2; fpatan; fstpl %0" : "=m"(r) : "m"(y), "m"(x)); return r; }
#else
static double m_sqrt(double x) { if (x <= 0) return 0; double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
static double m_sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
static double m_cos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
static double m_atan2(double y, double x) { double r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
#endif
#endif
#define PI 3.14159265358979323846
static double m_abs(double x) { return x < 0 ? -x : x; }
static int ifloor(double x) { int i = (int)x; return (x < i) ? i - 1 : i; }
static double clamp01(double x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

// ============================================================================
// THE ELEMENT TREE
// ============================================================================
typedef struct node {
    char* tag;
    char** attr;                 // name, value, name, value...
    int nattr;
    char* text;                  // character data (the text of a <style>)
    int own_text;                // text was copied with malloc
    struct node *parent, *child, *last, *next;
    // Its last measure (see LAYERS): the box, under which transform
    int mstate;                  // 0 none, 1 a box, 2 nothing drawn
    double mkey[6], mbox[4];
} node_t;

// The tree lives in an arena: big blocks handed out a piece at a time and
// all given back at once. A complex drawing has tens of thousands of
// pieces (elements and their attribute lists), and the library's malloc
// walks its whole list at every call.
#define ARENA_BLOCK (256 * 1024)
typedef struct arena_blk { struct arena_blk* next; unsigned used, size; } arena_blk_t;
static arena_blk_t* arena = 0;

static void* arena_get(unsigned n) {
    n = (n + 7) & ~7u;
    if (!arena || arena->used + n > arena->size) {
        unsigned size = n > ARENA_BLOCK ? n : ARENA_BLOCK;
        arena_blk_t* b = (arena_blk_t*)malloc(sizeof(arena_blk_t) + size);
        if (!b) return 0;
        b->next = arena; b->used = 0; b->size = size;
        arena = b;
    }
    void* p = (char*)(arena + 1) + arena->used;
    arena->used += n;
    return p;
}

static void arena_free_all(void) {
    while (arena) { arena_blk_t* n = arena->next; free(arena); arena = n; }
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static int str_eq(const char* a, const char* b) { return strcmp(a, b) == 0; }
static int starts(const char* s, const char* p) { while (*p) if (*s++ != *p++) return 0; return 1; }

static node_t* node_new(node_t* parent) {
    node_t* n = (node_t*)arena_get(sizeof(node_t));
    memset(n, 0, sizeof(node_t));
    n->parent = parent;
    if (parent) {
        if (parent->last) parent->last->next = n; else parent->child = n;
        parent->last = n;
    }
    return n;
}

static void node_free_one(node_t* n);

// The tree goes all at once, with the arena (n is not looked at)
static void node_free(node_t* n) { (void)n; arena_free_all(); }
static void node_free_one(node_t* n) { (void)n; }

static const char* attr(node_t* n, const char* name) {
    for (int i = 0; i < n->nattr; i++) if (str_eq(n->attr[2 * i], name)) return n->attr[2 * i + 1];
    return 0;
}

// The attribute list grows in the arena (the old one is simply left there)
static void attr_grow(node_t* n, int* cap) {
    int nc = *cap ? *cap * 2 : 8;
    char** a = (char**)arena_get(nc * 2 * sizeof(char*));
    for (int i = 0; i < 2 * n->nattr; i++) a[i] = n->attr[i];
    n->attr = a;
    *cap = nc;
}

// Reads the XML in buf (modified in place). Returns the root <svg> or 0.
static node_t* xml_parse(char* p) {
    node_t* doc = node_new(0);
    doc->tag = "";
    node_t* cur = doc;
    while (*p) {
        if (*p != '<') {
            // Character data: only a <style> needs it, copied (the text
            // must not lose its terminating '<')
            char* t = p;
            while (*p && *p != '<') p++;
            if (cur->tag && str_eq(cur->tag, "style") && !cur->text) {
                cur->text = (char*)arena_get(p - t + 1);
                memcpy(cur->text, t, p - t);
                cur->text[p - t] = '\0';
                cur->own_text = 1;
            }
            if (!*p) break;
        }
        // *p == '<'
        if (starts(p, "<!--")) {
            char* e = strstr(p + 4, "-->");
            if (!e) break;
            p = e + 3;
        } else if (starts(p, "<![CDATA[")) {
            char* s = p + 9;
            char* e = strstr(s, "]]>");
            if (!e) break;
            *e = '\0';
            if (str_eq(cur->tag, "style")) {
                cur->text = s;
                cur->own_text = 0;
            }
            p = e + 3;
        } else if (p[1] == '!' || p[1] == '?') {
            while (*p && *p != '>') p++;
            if (*p) p++;
        } else if (p[1] == '/') {
            while (*p && *p != '>') p++;
            if (*p) p++;
            if (cur->parent) cur = cur->parent;
        } else {
            p++;
            node_t* n = node_new(cur);
            n->tag = p;
            while (*p && !is_space(*p) && *p != '>' && *p != '/') p++;
            char end = *p;
            *p = '\0';
            char* colon = strchr(n->tag, ':');     // svg:path -> path
            if (colon) n->tag = colon + 1;
            if (end) p++;
            int cap = 0;
            int self = (end == '/');
            if (end != '>' && end != '/') {
                while (*p) {
                    while (is_space(*p)) p++;
                    if (*p == '>') { p++; break; }
                    if (*p == '/') { self = 1; p++; continue; }
                    char* name = p;
                    while (*p && *p != '=' && !is_space(*p) && *p != '>' && *p != '/') p++;
                    char* ne = p;
                    while (is_space(*p)) p++;
                    char* val = "";
                    if (*p != '=') {                 // an attribute without a value: skipped
                        if (ne == name && *p && *p != '>' && *p != '/') p++;   // never stall
                        continue;
                    }
                    {
                        p++;
                        while (is_space(*p)) p++;
                        char q = *p;
                        if (q == '"' || q == '\'') {
                            val = ++p;
                            while (*p && *p != q) p++;
                            if (*p) *p++ = '\0';
                        } else {
                            val = p;
                            while (*p && !is_space(*p) && *p != '>') p++;
                            if (*p == '>') { *p = '\0'; p++; *ne = '\0';
                                if (n->nattr + 1 > cap) attr_grow(n, &cap);
                                n->attr[2 * n->nattr] = name; n->attr[2 * n->nattr + 1] = val; n->nattr++;
                                break; }
                            if (*p) *p++ = '\0';
                        }
                    }
                    *ne = '\0';
                    if (n->nattr + 1 > cap) attr_grow(n, &cap);
                    n->attr[2 * n->nattr] = name;
                    n->attr[2 * n->nattr + 1] = val;
                    n->nattr++;
                }
            } else if (end == '/') {
                while (*p && *p != '>') p++;
                if (*p) p++;
            }
            if (!self) cur = n;
        }
    }
    // The root: the first <svg>; everything else goes
    node_t* found = 0;
    for (node_t* n = doc->child; n; n = n->next) if (str_eq(n->tag, "svg")) { found = n; break; }
    node_t* n = doc->child;
    while (n) {
        node_t* nx = n->next;
        if (n != found) node_free_one(n);
        n = nx;
    }
    if (found) { found->parent = 0; found->next = 0; }
    return found;
}

// ============================================================================
// NUMBERS, LENGTHS, COLORS
// ============================================================================
// A number at *s (sign, digits, point, exponent); moves *s past it
static int read_num(const char** s, double* out) {
    const char* p = *s;
    while (is_space(*p) || *p == ',') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (!((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9'))) return 0;
    double v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (*p == '.') {
        p++;
        double f = 0.1;
        while (*p >= '0' && *p <= '9') { v += (*p++ - '0') * f; f *= 0.1; }
    }
    if ((*p == 'e' || *p == 'E') && (p[1] == '-' || p[1] == '+' || (p[1] >= '0' && p[1] <= '9'))) {
        p++;
        int en = 0, e = 0;
        if (*p == '-') { en = 1; p++; } else if (*p == '+') p++;
        while (*p >= '0' && *p <= '9') e = e * 10 + (*p++ - '0');
        while (e-- > 0) v = en ? v / 10 : v * 10;
    }
    *out = neg ? -v : v;
    *s = p;
    return 1;
}

// A length with its unit; *pct = 1 if it was a percentage (value 0..1)
static double read_len(const char* s, double def, int* pct) {
    if (pct) *pct = 0;
    if (!s) return def;
    double v;
    const char* p = s;
    if (!read_num(&p, &v)) return def;
    if (*p == '%') { if (pct) *pct = 1; return v / 100.0; }
    if (starts(p, "pt")) return v * 1.25;
    if (starts(p, "pc")) return v * 15;
    if (starts(p, "mm")) return v * 3.543307;
    if (starts(p, "cm")) return v * 35.43307;
    if (starts(p, "in")) return v * 90;
    if (starts(p, "em")) return v * 16;
    return v;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int lower_eq(const char* a, const char* b) {   // a may end with space, ';', ')'
    while (*b) {
        char c = *a++;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != *b++) return 0;
    }
    return !*a || is_space(*a) || *a == ';' || *a == ')' || *a == '!';
}

static const struct { const char* n; u32 c; } named[] = {
    {"black",0x000000},{"white",0xFFFFFF},{"red",0xFF0000},{"green",0x008000},{"blue",0x0000FF},
    {"yellow",0xFFFF00},{"cyan",0x00FFFF},{"aqua",0x00FFFF},{"magenta",0xFF00FF},{"fuchsia",0xFF00FF},
    {"gray",0x808080},{"grey",0x808080},{"silver",0xC0C0C0},{"maroon",0x800000},{"olive",0x808000},
    {"lime",0x00FF00},{"navy",0x000080},{"purple",0x800080},{"teal",0x008080},{"orange",0xFFA500},
    {"pink",0xFFC0CB},{"brown",0xA52A2A},{"gold",0xFFD700},{"darkgray",0xA9A9A9},{"darkgrey",0xA9A9A9},
    {"lightgray",0xD3D3D3},{"lightgrey",0xD3D3D3},{"darkblue",0x00008B},{"darkred",0x8B0000},
    {"darkgreen",0x006400},{"lightblue",0xADD8E6},{"skyblue",0x87CEEB},{"steelblue",0x4682B4},
    {"royalblue",0x4169E1},{"dodgerblue",0x1E90FF},{"tomato",0xFF6347},{"crimson",0xDC143C},
    {"coral",0xFF7F50},{"salmon",0xFA8072},{"khaki",0xF0E68C},{"violet",0xEE82EE},{"indigo",0x4B0082},
    {"orchid",0xDA70D6},{"beige",0xF5F5DC},{"ivory",0xFFFFF0},{"tan",0xD2B48C},{"chocolate",0xD2691E},
    {"whitesmoke",0xF5F5F5},{"gainsboro",0xDCDCDC},{"dimgray",0x696969},{"slategray",0x708090},
    {0,0}
};

// A color: 1 and *out = 0xRRGGBB if it is one
static int read_color(const char* s, u32* out) {
    while (is_space(*s)) s++;
    if (*s == '#') {
        int d[6], n = 0;
        for (const char* p = s + 1; n < 6 && hexv(*p) >= 0; p++) d[n++] = hexv(*p);
        if (n == 3) { *out = (u32)((d[0] * 17) << 16 | (d[1] * 17) << 8 | d[2] * 17); return 1; }
        if (n == 6) { *out = (u32)(d[0] << 20 | d[1] << 16 | d[2] << 12 | d[3] << 8 | d[4] << 4 | d[5]); return 1; }
        return 0;
    }
    if (starts(s, "rgb(") || starts(s, "rgba(")) {
        const char* p = s + (s[3] == 'a' ? 5 : 4);
        int c[3];
        for (int i = 0; i < 3; i++) {
            double v;
            if (!read_num(&p, &v)) return 0;
            while (is_space(*p)) p++;
            if (*p == '%') { v = v * 2.55; p++; }
            c[i] = v < 0 ? 0 : (v > 255 ? 255 : (int)(v + 0.5));
        }
        *out = (u32)(c[0] << 16 | c[1] << 8 | c[2]);
        return 1;
    }
    for (int i = 0; named[i].n; i++) if (lower_eq(s, named[i].n)) { *out = named[i].c; return 1; }
    return 0;
}

// ============================================================================
// CSS: <style> rules and style="" attributes
// ============================================================================
typedef struct { char sel[64]; const char* decls; } rule_t;
static rule_t* rules = 0;
static int nrules = 0, caprules = 0;

static void css_collect(node_t* n) {
    for (; n; n = n->next) {
        if (str_eq(n->tag, "style") && n->text) {
            const char* p = n->text;
            while (*p) {
                while (is_space(*p)) p++;
                if (!*p) break;
                if (starts(p, "/*")) { const char* e = strstr(p + 2, "*/"); if (!e) break; p = e + 2; continue; }
                const char* sel = p;
                while (*p && *p != '{') p++;
                if (!*p) break;
                const char* se = p;
                const char* decls = ++p;
                while (*p && *p != '}') p++;
                // every selector of the list sel1, sel2 { }
                const char* a = sel;
                while (a < se) {
                    while (a < se && (is_space(*a) || *a == ',')) a++;
                    const char* b = a;
                    while (b < se && *b != ',') b++;
                    const char* c = b;
                    while (c > a && is_space(c[-1])) c--;
                    if (c > a && c - a < 63) {
                        if (nrules >= caprules) { caprules = caprules ? caprules * 2 : 16; rules = (rule_t*)realloc(rules, caprules * sizeof(rule_t)); }
                        memcpy(rules[nrules].sel, a, c - a);
                        rules[nrules].sel[c - a] = '\0';
                        rules[nrules].decls = decls;
                        nrules++;
                    }
                    a = b + 1;
                }
                if (*p) p++;
            }
        }
        css_collect(n->child);
    }
}

// Does the class list of n contain cls?
static int has_class(node_t* n, const char* cls, int len) {
    const char* c = attr(n, "class");
    if (!c) return 0;
    while (*c) {
        while (is_space(*c)) c++;
        const char* e = c;
        while (*e && !is_space(*e)) e++;
        if (e - c == len && !strncmp(c, cls, len)) return 1;
        c = e;
    }
    return 0;
}

// Simple selectors: *, tag, .class, #id, tag.class
static int sel_match(node_t* n, const char* s) {
    if (str_eq(s, "*")) return 1;
    if (*s == '#') { const char* id = attr(n, "id"); return id && str_eq(id, s + 1); }
    const char* dot = strchr(s, '.');
    if (strchr(s, ' ') || strchr(s, '>') || strchr(s, ':') || strchr(s, '[')) return 0;
    if (dot == s) return has_class(n, s + 1, strlen(s + 1));
    int tl = dot ? (int)(dot - s) : (int)strlen(s);
    if ((int)strlen(n->tag) != tl || strncmp(n->tag, s, tl)) return 0;
    return dot ? has_class(n, dot + 1, strlen(dot + 1)) : 1;
}

// Looks for name in a declaration list "a:b; c:d" (up to '}' or the end);
// copies the value into out
static int decl_find(const char* d, const char* name, char* out, int max) {
    int nl = strlen(name);
    while (*d && *d != '}') {
        while (is_space(*d) || *d == ';') d++;
        const char* k = d;
        while (*d && *d != ':' && *d != ';' && *d != '}') d++;
        const char* ke = d;
        while (ke > k && is_space(ke[-1])) ke--;
        if (*d != ':') continue;
        d++;
        while (is_space(*d)) d++;
        const char* v = d;
        while (*d && *d != ';' && *d != '}') d++;
        if (ke - k == nl && !strncmp(k, name, nl)) {
            const char* ve = d;
            while (ve > v && is_space(ve[-1])) ve--;
            int l = ve - v < max - 1 ? (int)(ve - v) : max - 1;
            memcpy(out, v, l);
            out[l] = '\0';
            return 1;
        }
    }
    return 0;
}

// A property of n: style="", then the <style> rules, then the attribute
static const char* prop(node_t* n, const char* name) {
    static char buf[8][128];
    static int k = 0;
    char* out = buf[k++ & 7];
    const char* st = attr(n, "style");
    if (st && decl_find(st, name, out, 128)) return out;
    for (int i = nrules - 1; i >= 0; i--)
        if (sel_match(n, rules[i].sel) && decl_find(rules[i].decls, name, out, 128)) return out;
    return attr(n, name);
}

// ============================================================================
// TRANSFORMS
// ============================================================================
typedef struct { double a, b, c, d, e, f; } mat_t;     // x' = a x + c y + e ; y' = b x + d y + f

static mat_t mat_mul(mat_t m, mat_t n) {               // m then... : result = m * n (n applied first)
    mat_t r;
    r.a = m.a * n.a + m.c * n.b;  r.b = m.b * n.a + m.d * n.b;
    r.c = m.a * n.c + m.c * n.d;  r.d = m.b * n.c + m.d * n.d;
    r.e = m.a * n.e + m.c * n.f + m.e;  r.f = m.b * n.e + m.d * n.f + m.f;
    return r;
}
static mat_t mat_make(double a, double b, double c, double d, double e, double f) {
    mat_t r = { a, b, c, d, e, f }; return r;
}
static int mat_inv(mat_t m, mat_t* r) {
    double det = m.a * m.d - m.b * m.c;
    if (m_abs(det) < 1e-12) return 0;
    double id = 1 / det;
    r->a = m.d * id;  r->b = -m.b * id;  r->c = -m.c * id;  r->d = m.a * id;
    r->e = -(r->a * m.e + r->c * m.f);
    r->f = -(r->b * m.e + r->d * m.f);
    return 1;
}

static mat_t read_transform(const char* s, mat_t m) {
    if (!s) return m;
    while (*s) {
        while (is_space(*s) || *s == ',') s++;
        if (!*s) break;
        const char* name = s;
        while (*s && *s != '(') s++;
        if (!*s) break;
        s++;
        double v[6]; int n = 0;
        while (n < 6 && read_num(&s, &v[n])) n++;
        while (*s && *s != ')') s++;
        if (*s) s++;
        mat_t t = mat_make(1, 0, 0, 1, 0, 0);
        if (starts(name, "matrix") && n == 6) t = mat_make(v[0], v[1], v[2], v[3], v[4], v[5]);
        else if (starts(name, "translate") && n >= 1) t = mat_make(1, 0, 0, 1, v[0], n > 1 ? v[1] : 0);
        else if (starts(name, "scale") && n >= 1) t = mat_make(v[0], 0, 0, n > 1 ? v[1] : v[0], 0, 0);
        else if (starts(name, "rotate") && n >= 1) {
            double a = v[0] * PI / 180, c = m_cos(a), sn = m_sin(a);
            t = mat_make(c, sn, -sn, c, 0, 0);
            if (n >= 3) t = mat_mul(mat_make(1, 0, 0, 1, v[1], v[2]), mat_mul(t, mat_make(1, 0, 0, 1, -v[1], -v[2])));
        }
        else if (starts(name, "skewX") && n >= 1) { double a = v[0] * PI / 180; t = mat_make(1, 0, m_sin(a) / m_cos(a), 1, 0, 0); }
        else if (starts(name, "skewY") && n >= 1) { double a = v[0] * PI / 180; t = mat_make(1, m_sin(a) / m_cos(a), 0, 1, 0, 0); }
        m = mat_mul(m, t);
    }
    return m;
}

// ============================================================================
// PATHS: points in pixels, cut into subpaths
// ============================================================================
typedef struct { int start, count, closed; } sub_t;
static double* pts = 0;            // x, y pairs, in pixels
static int npts = 0, cappts = 0;
static sub_t* subs = 0;
static int nsubs = 0, capsubs = 0;
static mat_t pm;                   // the transform of the shape being built
static double bminx, bminy, bmaxx, bmaxy;   // its bounding box in user space

static void bbox_add(double x, double y) {
    if (x < bminx) bminx = x;
    if (y < bminy) bminy = y;
    if (x > bmaxx) bmaxx = x;
    if (y > bmaxy) bmaxy = y;
}

static void path_reset(mat_t m) {
    npts = 0; nsubs = 0; pm = m;
    bminx = bminy = 1e30; bmaxx = bmaxy = -1e30;
}

static void add_dev(double x, double y) {
    if (npts >= cappts) { cappts = cappts ? cappts * 2 : 1024; pts = (double*)realloc(pts, cappts * 2 * sizeof(double)); }
    pts[2 * npts] = x; pts[2 * npts + 1] = y; npts++;
    subs[nsubs - 1].count++;
}

static void add_user(double x, double y) {
    bbox_add(x, y);
    add_dev(pm.a * x + pm.c * y + pm.e, pm.b * x + pm.d * y + pm.f);
}

static void sub_new(void) {
    if (nsubs >= capsubs) { capsubs = capsubs ? capsubs * 2 : 32; subs = (sub_t*)realloc(subs, capsubs * sizeof(sub_t)); }
    subs[nsubs].start = npts; subs[nsubs].count = 0; subs[nsubs].closed = 0;
    nsubs++;
}

static double dev_len(double x0, double y0, double x1, double y1) {   // user -> pixels
    double dx = pm.a * (x1 - x0) + pm.c * (y1 - y0), dy = pm.b * (x1 - x0) + pm.d * (y1 - y0);
    return m_sqrt(dx * dx + dy * dy);
}

static void cubic(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3) {
    double l = dev_len(x0, y0, x1, y1) + dev_len(x1, y1, x2, y2) + dev_len(x2, y2, x3, y3);
    int n = (int)(m_sqrt(l) * 2) + 2;
    if (n > 200) n = 200;
    bbox_add(x1, y1); bbox_add(x2, y2);
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        add_user(a * x0 + b * x1 + c * x2 + d * x3, a * y0 + b * y1 + c * y2 + d * y3);
    }
}

static void quad(double x0, double y0, double x1, double y1, double x2, double y2) {
    cubic(x0, y0, x0 + 2.0 / 3 * (x1 - x0), y0 + 2.0 / 3 * (y1 - y0),
          x2 + 2.0 / 3 * (x1 - x2), y2 + 2.0 / 3 * (y1 - y2), x2, y2);
}

// An elliptic arc by its center: from angle a0, sweeping da (radians)
static void arc_center(double cx, double cy, double rx, double ry, double phi, double a0, double da) {
    double cp = m_cos(phi), sp = m_sin(phi);
    double r = dev_len(0, 0, rx, 0) > dev_len(0, 0, 0, ry) ? dev_len(0, 0, rx, 0) : dev_len(0, 0, 0, ry);
    int n = (int)(m_abs(da) * (m_sqrt(r) + 2)) + 2;
    if (n > 360) n = 360;
    for (int i = 1; i <= n; i++) {
        double a = a0 + da * i / n;
        double ex = rx * m_cos(a), ey = ry * m_sin(a);
        add_user(cx + cp * ex - sp * ey, cy + sp * ex + cp * ey);
    }
}

// SVG arcs are given by their end points (the SVG spec, appendix F.6.5)
static void arc_to(double x1, double y1, double rx, double ry, double phi_deg, int large, int sweep, double x2, double y2) {
    if (rx == 0 || ry == 0 || (x1 == x2 && y1 == y2)) { add_user(x2, y2); return; }
    rx = m_abs(rx); ry = m_abs(ry);
    double phi = phi_deg * PI / 180, cp = m_cos(phi), sp = m_sin(phi);
    double dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
    double x1p = cp * dx + sp * dy, y1p = -sp * dx + cp * dy;
    double lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lam > 1) { double s = m_sqrt(lam); rx *= s; ry *= s; }
    double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    double co = den > 0 && num > 0 ? m_sqrt(num / den) : 0;
    if (large == sweep) co = -co;
    double cxp = co * rx * y1p / ry, cyp = -co * ry * x1p / rx;
    double cx = cp * cxp - sp * cyp + (x1 + x2) / 2, cy = sp * cxp + cp * cyp + (y1 + y2) / 2;
    double ux = (x1p - cxp) / rx, uy = (y1p - cyp) / ry, vx = (-x1p - cxp) / rx, vy = (-y1p - cyp) / ry;
    double a0 = m_atan2(uy, ux);
    double da = m_atan2(vy, vx) - a0;
    if (sweep && da < 0) da += 2 * PI;
    if (!sweep && da > 0) da -= 2 * PI;
    arc_center(cx, cy, rx, ry, phi, a0, da);
}

// The d="" of a <path>
static void parse_path(const char* s) {
    double cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;   // current, subpath start, last control
    char cmd = 0, last = 0;
    while (*s) {
        while (is_space(*s) || *s == ',') s++;
        if (!*s) break;
        if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) cmd = *s++;
        else if (!cmd) break;
        int rel = (cmd >= 'a');
        char c = rel ? cmd - 32 : cmd;
        double v[7];
        if (c == 'Z') {
            if (nsubs) subs[nsubs - 1].closed = 1;
            cx = sx; cy = sy;
            last = 'Z';
            cmd = 0;                       // nothing repeats after Z
            continue;
        }
        int need = (c == 'M' || c == 'L' || c == 'T') ? 2 : (c == 'H' || c == 'V') ? 1 :
                   (c == 'S' || c == 'Q') ? 4 : (c == 'C') ? 6 : (c == 'A') ? 7 : 0;
        if (!need) { s++; continue; }
        int ok = 1;
        for (int i = 0; i < need && ok; i++) {
            if (c == 'A' && (i == 3 || i == 4)) {   // flags: one character, maybe glued
                while (is_space(*s) || *s == ',') s++;
                if (*s == '0' || *s == '1') { v[i] = *s++ - '0'; } else ok = 0;
            } else ok = read_num(&s, &v[i]);
        }
        if (!ok) break;
        double ox = rel ? cx : 0, oy = rel ? cy : 0;
        switch (c) {
            case 'M':
                cx = v[0] + ox; cy = v[1] + oy; sx = cx; sy = cy;
                sub_new(); add_user(cx, cy);
                cmd = rel ? 'l' : 'L';     // more pairs after M are lines
                break;
            case 'L': if (!nsubs) { sub_new(); add_user(cx, cy); }
                      cx = v[0] + ox; cy = v[1] + oy; add_user(cx, cy); break;
            case 'H': if (!nsubs) { sub_new(); add_user(cx, cy); }
                      cx = v[0] + (rel ? cx : 0); add_user(cx, cy); break;
            case 'V': if (!nsubs) { sub_new(); add_user(cx, cy); }
                      cy = v[0] + (rel ? cy : 0); add_user(cx, cy); break;
            case 'C':
                if (!nsubs) { sub_new(); add_user(cx, cy); }
                cubic(cx, cy, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy, v[4] + ox, v[5] + oy);
                lcx = v[2] + ox; lcy = v[3] + oy; cx = v[4] + ox; cy = v[5] + oy; break;
            case 'S': {
                if (!nsubs) { sub_new(); add_user(cx, cy); }
                double c1x = cx, c1y = cy;
                if (last == 'C' || last == 'S') { c1x = 2 * cx - lcx; c1y = 2 * cy - lcy; }
                cubic(cx, cy, c1x, c1y, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy);
                lcx = v[0] + ox; lcy = v[1] + oy; cx = v[2] + ox; cy = v[3] + oy; break; }
            case 'Q':
                if (!nsubs) { sub_new(); add_user(cx, cy); }
                quad(cx, cy, v[0] + ox, v[1] + oy, v[2] + ox, v[3] + oy);
                lcx = v[0] + ox; lcy = v[1] + oy; cx = v[2] + ox; cy = v[3] + oy; break;
            case 'T': {
                if (!nsubs) { sub_new(); add_user(cx, cy); }
                double qx = cx, qy = cy;
                if (last == 'Q' || last == 'T') { qx = 2 * cx - lcx; qy = 2 * cy - lcy; }
                quad(cx, cy, qx, qy, v[0] + ox, v[1] + oy);
                lcx = qx; lcy = qy; cx = v[0] + ox; cy = v[1] + oy; break; }
            case 'A':
                if (!nsubs) { sub_new(); add_user(cx, cy); }
                arc_to(cx, cy, v[0], v[1], v[2], (int)v[3], (int)v[4], v[5] + ox, v[6] + oy);
                cx = v[5] + ox; cy = v[6] + oy; break;
        }
        last = c;
    }
}

// ============================================================================
// THE RASTERIZER
// ============================================================================
#define SUB 8                          // sub-rows per pixel row
typedef struct { float x0, y0, x1, y1; } edge_t;   // y0 < y1; dir = +1 if it went down
static edge_t* edges = 0;
static signed char* edir = 0;
static int nedges = 0, capedges = 0;
static float* cov = 0;                 // coverage of the current row
static float* xs = 0;                  // crossings of a sub-row
static int* ws = 0;
static int capx = 0;
static int* ord = 0;                   // the edges sorted by their top
static int* act = 0;                   // the edges crossing the current sub-row
static int capord = 0;

// Heap sort of the edge indices by y0 (no recursion, no extra memory)
static void sort_edges(int n) {
    for (int i = 0; i < n; i++) ord[i] = i;
    #define KEY(i) edges[ord[i]].y0
    for (int start = n / 2 - 1; start >= 0; start--) {
        int r = start;
        while (2 * r + 1 < n) {
            int c = 2 * r + 1;
            if (c + 1 < n && KEY(c + 1) > KEY(c)) c++;
            if (KEY(c) <= KEY(r)) break;
            int t = ord[r]; ord[r] = ord[c]; ord[c] = t; r = c;
        }
    }
    for (int end = n - 1; end > 0; end--) {
        int t = ord[0]; ord[0] = ord[end]; ord[end] = t;
        int r = 0;
        while (2 * r + 1 < end) {
            int c = 2 * r + 1;
            if (c + 1 < end && KEY(c + 1) > KEY(c)) c++;
            if (KEY(c) <= KEY(r)) break;
            t = ord[r]; ord[r] = ord[c]; ord[c] = t; r = c;
        }
    }
    #undef KEY
}

static int W, H;                       // the output
static u32* out;                       // premultiplied while drawing

// Where shapes are drawn: the output, or a layer (see LAYERS). A layer
// covers a rectangle of the output: its pixels start at (ox, oy) and have
// rows of ostride; nothing is drawn outside rx0..rx1, ry0..ry1.
static int ox = 0, oy = 0, ostride = 0;
static int rx0, ry0, rx1, ry1;

// Measuring: shapes are not drawn, only the box they would cover (in
// pixels) is collected, to know how big a layer must be
static int measuring = 0;
static double mx0, my0, mx1, my1;

static void edge_add(double x0, double y0, double x1, double y1) {
    if (y0 == y1) return;
    if (nedges >= capedges) {
        capedges = capedges ? capedges * 2 : 1024;
        edges = (edge_t*)realloc(edges, capedges * sizeof(edge_t));
        edir = (signed char*)realloc(edir, capedges);
    }
    int d = 1;
    if (y0 > y1) { double t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; d = -1; }
    edges[nedges].x0 = (float)x0; edges[nedges].y0 = (float)y0;
    edges[nedges].x1 = (float)x1; edges[nedges].y1 = (float)y1;
    edir[nedges] = (signed char)d;
    nedges++;
}

// A polygon (closed) of n points, counter... any orientation for fills
static void poly_edges(const double* p, int n) {
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        edge_add(p[2 * i], p[2 * i + 1], p[2 * j], p[2 * j + 1]);
    }
}

// The paint of a pixel: flat color, or a gradient table
typedef struct {
    int kind;                          // 1 flat, 2 linear, 3 radial
    u32 color;                         // 0xAARRGGBB (straight)
    u32 lut[256];
    mat_t inv;                         // pixels -> gradient space
    double x1, y1, x2, y2;             // linear
    double cx, cy, r, fx, fy;          // radial
    int spread;                        // 0 pad, 1 reflect, 2 repeat
} paint_t;

static u32 paint_at(paint_t* p, double px, double py) {
    if (p->kind == 1) return p->color;
    double gx = p->inv.a * px + p->inv.c * py + p->inv.e;
    double gy = p->inv.b * px + p->inv.d * py + p->inv.f;
    double t;
    if (p->kind == 2) {
        double dx = p->x2 - p->x1, dy = p->y2 - p->y1, l = dx * dx + dy * dy;
        t = l > 0 ? ((gx - p->x1) * dx + (gy - p->y1) * dy) / l : 0;
    } else {
        // The circles go from the focus (radius 0) to the outer circle (radius r)
        double dx = gx - p->fx, dy = gy - p->fy, ex = p->cx - p->fx, ey = p->cy - p->fy;
        double a = ex * ex + ey * ey - p->r * p->r, b = -2 * (dx * ex + dy * ey), c = dx * dx + dy * dy;
        if (m_abs(a) < 1e-9) t = b != 0 ? -c / b : 0;
        else {
            double disc = b * b - 4 * a * c;
            if (disc < 0) disc = 0;
            t = (-b - m_sqrt(disc)) / (2 * a);
            if (a > 0) t = (-b + m_sqrt(disc)) / (2 * a);
        }
    }
    if (p->spread == 2) t = t - ifloor(t);
    else if (p->spread == 1) { t = m_abs(t); int k = ifloor(t); t -= k; if (k & 1) t = 1 - t; }
    t = clamp01(t);
    return p->lut[(int)(t * 255 + 0.5)];
}

// Fills the edges collected so far with the paint, at opacity alpha (0..1)
static void raster(int evenodd, paint_t* p, double alpha) {
    if (!nedges || alpha <= 0) { nedges = 0; return; }
    float ymin = 1e30f, ymax = -1e30f, xmin = 1e30f, xmax = -1e30f;
    for (int i = 0; i < nedges; i++) {
        if (edges[i].y0 < ymin) ymin = edges[i].y0;
        if (edges[i].y1 > ymax) ymax = edges[i].y1;
        float a = edges[i].x0 < edges[i].x1 ? edges[i].x0 : edges[i].x1;
        float b = edges[i].x0 > edges[i].x1 ? edges[i].x0 : edges[i].x1;
        if (a < xmin) xmin = a;
        if (b > xmax) xmax = b;
    }
    if (measuring) {
        if (xmin < mx0) mx0 = xmin;
        if (ymin < my0) my0 = ymin;
        if (xmax > mx1) mx1 = xmax;
        if (ymax > my1) my1 = ymax;
        nedges = 0;
        return;
    }
    int y0 = ifloor(ymin), y1 = ifloor(ymax) + 1;
    if (y0 < ry0) y0 = ry0;
    if (y1 > ry1) y1 = ry1;
    int x0 = ifloor(xmin), x1 = ifloor(xmax) + 1;
    if (x0 < rx0) x0 = rx0;
    if (x1 > rx1) x1 = rx1;
    if (x0 >= x1 || y0 >= y1) { nedges = 0; return; }
    if (capx < nedges + 4 || capx < W + 2) {
        capx = (nedges + 4 > W + 2 ? nedges + 4 : W + 2) * 2;
        xs = (float*)realloc(xs, capx * sizeof(float));
        ws = (int*)realloc(ws, capx * sizeof(int));
        cov = (float*)realloc(cov, capx * sizeof(float));
    }
    // The edges by their top: each sub-row looks only at those crossing it
    // (a stroke with round joins has hundreds of edges, a row meets few)
    if (capord < nedges) {
        capord = nedges * 2;
        ord = (int*)realloc(ord, capord * sizeof(int));
        act = (int*)realloc(act, capord * sizeof(int));
    }
    sort_edges(nedges);
    int next = 0, nact = 0;
    for (int py = y0; py < y1; py++) {
        for (int x = x0; x <= x1 && x < W + 1; x++) cov[x] = 0;
        for (int s = 0; s < SUB; s++) {
            float y = py + (s + 0.5f) / SUB;
            while (next < nedges && edges[ord[next]].y0 <= y) act[nact++] = ord[next++];
            int keep = 0;
            for (int k = 0; k < nact; k++) if (edges[act[k]].y1 > y) act[keep++] = act[k];
            nact = keep;
            int n = 0;
            for (int k = 0; k < nact; k++) {
                int i = act[k];
                edge_t* e = &edges[i];
                if (y < e->y0 || y >= e->y1) continue;
                float x = e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                int k = n++;
                while (k > 0 && xs[k - 1] > x) { xs[k] = xs[k - 1]; ws[k] = ws[k - 1]; k--; }
                xs[k] = x; ws[k] = edir[i];
            }
            int wind = 0;
            for (int i = 0; i + 1 < n; i++) {
                wind += ws[i];
                int in = evenodd ? (wind & 1) : (wind != 0);
                if (!in) continue;
                float a = xs[i], b = xs[i + 1];
                if (a < x0) a = (float)x0;
                if (b > x1) b = (float)x1;
                if (b <= a) continue;
                int ia = ifloor(a), ib = ifloor(b);
                const float w = 1.0f / SUB;
                if (ia == ib) cov[ia] += (b - a) * w;
                else {
                    cov[ia] += (ia + 1 - a) * w;
                    for (int x = ia + 1; x < ib; x++) cov[x] += w;
                    if (ib < W) cov[ib] += (b - ib) * w;
                }
            }
        }
        u32* row = out + (py - oy) * ostride - ox;
        for (int x = x0; x < x1; x++) {
            float c = cov[x];
            if (c <= 0.002f) continue;
            if (c > 1) c = 1;
            u32 col = paint_at(p, x + 0.5, py + 0.5);
            int a = (int)(((col >> 24) & 255) * c * alpha + 0.5);
            if (a <= 0) continue;
            int ia = 255 - a;
            u32 d = row[x];
            int r = ((col >> 16) & 255) * a / 255 + ((d >> 16) & 255) * ia / 255;
            int g = ((col >> 8) & 255) * a / 255 + ((d >> 8) & 255) * ia / 255;
            int b = (col & 255) * a / 255 + (d & 255) * ia / 255;
            int A = a + ((d >> 24) & 255) * ia / 255;
            row[x] = (u32)A << 24 | (u32)r << 16 | (u32)g << 8 | (u32)b;
        }
    }
    nedges = 0;
}

// ============================================================================
// STROKES: quads, joins and caps, all counterclockwise, filled with nonzero
// ============================================================================
static void poly_pos(double* p, int n) {      // makes the orientation positive, then adds it
    double area = 0;
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; area += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1]; }
    if (area < 0) {
        for (int i = 0; i < n / 2; i++) {
            double tx = p[2 * i], ty = p[2 * i + 1];
            p[2 * i] = p[2 * (n - 1 - i)]; p[2 * i + 1] = p[2 * (n - 1 - i) + 1];
            p[2 * (n - 1 - i)] = tx; p[2 * (n - 1 - i) + 1] = ty;
        }
    }
    poly_edges(p, n);
}

static void disc(double x, double y, double r) {
    int n = 8 + (int)(r * 2);
    if (n > 64) n = 64;
    double p[128];
    for (int i = 0; i < n; i++) {
        double a = 2 * PI * i / n;
        p[2 * i] = x + r * m_cos(a); p[2 * i + 1] = y + r * m_sin(a);
    }
    poly_pos(p, n);
}

static void stroke_paths(double hw, int join, int cap, double miter) {
    for (int s = 0; s < nsubs; s++) {
        double* P = pts + 2 * subs[s].start;
        int n = subs[s].count;
        // Drop repeated points
        int m = 0;
        for (int i = 0; i < n; i++) {
            if (m && m_abs(P[2 * i] - P[2 * (m - 1)]) < 1e-6 && m_abs(P[2 * i + 1] - P[2 * (m - 1) + 1]) < 1e-6) continue;
            P[2 * m] = P[2 * i]; P[2 * m + 1] = P[2 * i + 1]; m++;
        }
        n = m;
        int closed = subs[s].closed;
        if (closed && n > 2 && m_abs(P[0] - P[2 * (n - 1)]) < 1e-6 && m_abs(P[1] - P[2 * (n - 1) + 1]) < 1e-6) n--;
        if (n < 2) {
            if (n == 1 && cap == 1) disc(P[0], P[1], hw);
            continue;
        }
        int segs = closed ? n : n - 1;
        for (int i = 0; i < segs; i++) {
            int j = (i + 1) % n;
            double ax = P[2 * i], ay = P[2 * i + 1], bx = P[2 * j], by = P[2 * j + 1];
            double dx = bx - ax, dy = by - ay, l = m_sqrt(dx * dx + dy * dy);
            if (l < 1e-9) continue;
            double ux = dx / l, uy = dy / l, nx = -uy * hw, ny = ux * hw;
            if (!closed && cap == 2) {          // square caps stretch the end segments
                if (i == 0) { ax -= ux * hw; ay -= uy * hw; }
                if (i == segs - 1) { bx += ux * hw; by += uy * hw; }
            }
            double q[8] = { ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny };
            poly_pos(q, 4);
        }
        // Joins at every vertex that has two segments
        for (int i = 0; i < n; i++) {
            if (!closed && (i == 0 || i == n - 1)) continue;
            int a = (i + n - 1) % n, b = (i + 1) % n;
            double vx = P[2 * i], vy = P[2 * i + 1];
            double d1x = vx - P[2 * a], d1y = vy - P[2 * a + 1], d2x = P[2 * b] - vx, d2y = P[2 * b + 1] - vy;
            double l1 = m_sqrt(d1x * d1x + d1y * d1y), l2 = m_sqrt(d2x * d2x + d2y * d2y);
            if (l1 < 1e-9 || l2 < 1e-9) continue;
            d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
            double cross = d1x * d2y - d1y * d2x;
            if (m_abs(cross) < 1e-9 && d1x * d2x + d1y * d2y > 0) continue;   // straight on
            if (join == 1) { disc(vx, vy, hw); continue; }
            double sgn = cross > 0 ? -1 : 1;           // the outer side
            double n1x = -d1y * hw * sgn, n1y = d1x * hw * sgn, n2x = -d2y * hw * sgn, n2y = d2x * hw * sgn;
            double ux = n1x + n2x, uy = n1y + n2y, ul = ux * ux + uy * uy;
            if (join == 0 && ul > 1e-12 && 2 * hw / m_sqrt(ul) <= miter) {
                double k = 2 * hw * hw / ul;
                double q[8] = { vx, vy, vx + n1x, vy + n1y, vx + ux * k, vy + uy * k, vx + n2x, vy + n2y };
                poly_pos(q, 4);
            } else {
                double q[6] = { vx, vy, vx + n1x, vy + n1y, vx + n2x, vy + n2y };
                poly_pos(q, 3);
            }
        }
        if (!closed && cap == 1) { disc(P[0], P[1], hw); disc(P[2 * (n - 1)], P[2 * (n - 1) + 1], hw); }
    }
}

// ============================================================================
// THE STATE THAT CHILDREN INHERIT, AND PAINTS
// ============================================================================
typedef struct {
    mat_t m;
    char fill[96];                    // paint strings, inherited as text ("" = none)
    char stroke[96];
    double fill_op, stroke_op, opacity, sw, miter;
    int join, cap, evenodd;
    u32 color;                        // currentColor
    int hidden;
    int clipmode;                     // drawing a clip path: geometry only, in white
    int clip_evenodd;                 // clip-rule
} state_t;

static node_t* root;
static double vw, vh;                 // the viewport, for percentages

// Elements by id: a hash table filled once after reading (a drawing may
// refer to hundreds of gradients, clip paths and filters by url(#id))
#define IDS 4096
static node_t* id_node[IDS];
static const char* id_name[IDS];

static unsigned id_hash(const char* s) {
    unsigned h = 2166136261u;
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

static void id_index(node_t* n) {
    for (; n; n = n->next) {
        const char* a = attr(n, "id");
        if (a) {
            unsigned h = id_hash(a) & (IDS - 1);
            for (int k = 0; k < IDS; k++, h = (h + 1) & (IDS - 1))
                if (!id_name[h]) { id_name[h] = a; id_node[h] = n; break; }
                else if (str_eq(id_name[h], a)) break;       // the first one wins
        }
        id_index(n->child);
    }
}

static node_t* find_id(node_t* n, const char* id) {
    (void)n;
    unsigned h = id_hash(id) & (IDS - 1);
    for (int k = 0; k < IDS && id_name[h]; k++, h = (h + 1) & (IDS - 1))
        if (str_eq(id_name[h], id)) return id_node[h];
    return 0;
}

static node_t* href(node_t* n) {
    const char* h = attr(n, "xlink:href");
    if (!h) h = attr(n, "href");
    if (!h || *h != '#') return 0;
    return find_id(root, h + 1);
}

// An attribute of a gradient, following href if it does not have it
static const char* gattr(node_t* g, const char* name) {
    for (int i = 0; g && i < 8; i++, g = href(g)) {
        const char* v = attr(g, name);
        if (v) return v;
    }
    return 0;
}

static double num_or(const char* s, double def) {
    if (!s) return def;
    double v; if (!read_num(&s, &v)) return def; return v;
}

// Opacity: a number, or a percentage
static double read_opacity(const char* s, double def) {
    if (!s) return def;
    int pct;
    double v = read_len(s, def, &pct);
    return clamp01(v);
}

// Builds a paint from "none", a color, currentColor or url(#id)
static int make_paint(const char* spec, state_t* st, paint_t* p) {
    if (!spec || !*spec) return 0;
    while (is_space(*spec)) spec++;
    if (starts(spec, "none") || starts(spec, "transparent")) return 0;
    u32 c;
    if (starts(spec, "currentColor")) { p->kind = 1; p->color = 0xFF000000u | st->color; return 1; }
    if (starts(spec, "url(")) {
        const char* s = spec + 4;
        while (is_space(*s) || *s == '\'' || *s == '"') s++;
        if (*s != '#') return 0;
        char id[64]; int k = 0;
        s++;
        while (*s && *s != ')' && *s != '\'' && *s != '"' && k < 63) id[k++] = *s++;
        id[k] = '\0';
        node_t* g = find_id(root, id);
        if (!g || (!str_eq(g->tag, "linearGradient") && !str_eq(g->tag, "radialGradient"))) {
            // a fallback color after the url
            while (*s && *s != ')') s++;
            if (*s) s++;
            return read_color(s, &c) ? (p->kind = 1, p->color = 0xFF000000u | c, 1) : 0;
        }
        // The stops: the gradient's own, or those of the one it refers to
        node_t* sg = g;
        for (int i = 0; sg && i < 8; i++) {
            int any = 0;
            for (node_t* ch = sg->child; ch; ch = ch->next) if (str_eq(ch->tag, "stop")) any = 1;
            if (any) break;
            sg = href(sg);
        }
        double off[32]; u32 col[32]; int ns = 0;
        if (sg) for (node_t* ch = sg->child; ch && ns < 32; ch = ch->next) {
            if (!str_eq(ch->tag, "stop")) continue;
            int pct;
            double o = clamp01(read_len(attr(ch, "offset"), 0, &pct));
            if (ns && o < off[ns - 1]) o = off[ns - 1];
            u32 sc = 0;
            const char* scs = prop(ch, "stop-color");
            if (!scs || !read_color(scs, &sc)) { if (scs && starts(scs, "currentColor")) sc = st->color; else sc = 0; }
            double so = read_opacity(prop(ch, "stop-opacity"), 1);
            off[ns] = o;
            col[ns] = (u32)((int)(so * 255 + 0.5)) << 24 | sc;
            ns++;
        }
        if (ns == 0) return 0;
        if (ns == 1) { p->kind = 1; p->color = col[0]; return 1; }
        for (int i = 0; i < 256; i++) {
            double t = i / 255.0;
            int k = 0;
            while (k < ns - 1 && off[k + 1] < t) k++;
            u32 a = col[k], b = col[k + 1 < ns ? k + 1 : k];
            double span = (k + 1 < ns) ? off[k + 1] - off[k] : 1;
            double f = (t <= off[0]) ? 0 : (span > 0 ? clamp01((t - off[k]) / span) : 1);
            if (t <= off[0]) { b = a = col[0]; }
            if (t >= off[ns - 1]) { a = b = col[ns - 1]; }
            int ch[4];
            for (int q = 0; q < 4; q++) {
                int sh = 24 - q * 8;
                ch[q] = (int)(((a >> sh) & 255) * (1 - f) + ((b >> sh) & 255) * f + 0.5);
            }
            p->lut[i] = (u32)ch[0] << 24 | (u32)ch[1] << 16 | (u32)ch[2] << 8 | (u32)ch[3];
        }
        // Gradient space: user space, or the shape's bounding box
        const char* units = gattr(g, "gradientUnits");
        int bbox = !(units && str_eq(units, "userSpaceOnUse"));
        mat_t gm = st->m;
        if (bbox) {
            double bw = bmaxx - bminx, bh = bmaxy - bminy;
            if (bw <= 0 || bh <= 0) return 0;
            gm = mat_mul(gm, mat_make(bw, 0, 0, bh, bminx, bminy));
        }
        gm = read_transform(gattr(g, "gradientTransform"), gm);
        if (!mat_inv(gm, &p->inv)) return 0;
        const char* sp = gattr(g, "spreadMethod");
        p->spread = sp && str_eq(sp, "reflect") ? 1 : (sp && str_eq(sp, "repeat") ? 2 : 0);
        int pc;
        double rw = bbox ? 1 : vw, rh = bbox ? 1 : vh, rd = bbox ? 1 : m_sqrt((vw * vw + vh * vh) / 2);
#define GLEN(name, def, ref) (pc = 0, v = read_len(gattr(g, name), def, &pc), (pc && !bbox) ? v * (ref) : v)
        double v;
        if (str_eq(g->tag, "linearGradient")) {
            p->kind = 2;
            p->x1 = GLEN("x1", 0, rw); p->y1 = GLEN("y1", 0, rh);
            p->x2 = GLEN("x2", bbox ? 1 : vw, rw); p->y2 = GLEN("y2", 0, rh);
        } else {
            p->kind = 3;
            p->cx = GLEN("cx", bbox ? 0.5 : vw / 2, rw); p->cy = GLEN("cy", bbox ? 0.5 : vh / 2, rh);
            p->r = GLEN("r", bbox ? 0.5 : rd / 2, rd);
            p->fx = gattr(g, "fx") ? GLEN("fx", 0, rw) : p->cx;
            p->fy = gattr(g, "fy") ? GLEN("fy", 0, rh) : p->cy;
            if (p->r <= 0) return 0;
        }
#undef GLEN
        return 1;
    }
    if (read_color(spec, &c)) { p->kind = 1; p->color = 0xFF000000u | c; return 1; }
    return 0;
}

// The state of n from its parent's
static state_t inherit(node_t* n, state_t st) {
    const char* v;
    if ((v = prop(n, "color")) && !starts(v, "inherit")) { u32 c; if (read_color(v, &c)) st.color = c; }
    if ((v = prop(n, "fill")) && !starts(v, "inherit")) { strncpy(st.fill, v, 95); st.fill[95] = 0; }
    if ((v = prop(n, "stroke")) && !starts(v, "inherit")) { strncpy(st.stroke, v, 95); st.stroke[95] = 0; }
    if ((v = prop(n, "fill-opacity"))) st.fill_op = read_opacity(v, 1);
    if ((v = prop(n, "stroke-opacity"))) st.stroke_op = read_opacity(v, 1);
    // (opacity is not inherited here: draw_node applies it, to the shape,
    // or to the whole group drawn apart: see LAYERS)
    if ((v = prop(n, "stroke-width"))) { int pc; double w = read_len(v, 1, &pc); st.sw = pc ? w * m_sqrt((vw * vw + vh * vh) / 2) : w; }
    if ((v = prop(n, "stroke-miterlimit"))) st.miter = num_or(v, 4);
    if ((v = prop(n, "stroke-linejoin"))) st.join = starts(v, "round") ? 1 : starts(v, "bevel") ? 2 : 0;
    if ((v = prop(n, "stroke-linecap"))) st.cap = starts(v, "round") ? 1 : starts(v, "square") ? 2 : 0;
    if ((v = prop(n, "fill-rule"))) st.evenodd = starts(v, "evenodd");
    if ((v = prop(n, "clip-rule"))) st.clip_evenodd = starts(v, "evenodd");
    if ((v = prop(n, "display")) && starts(v, "none")) st.hidden = 1;
    st.m = read_transform(attr(n, "transform"), st.m);
    return st;
}

// Fills and strokes the path built for a shape
static void draw_shape(state_t* st) {
    if (!nsubs) return;
    paint_t p;
    if (st->clipmode) {                           // a clip path: its inside, opaque
        p.kind = 1; p.color = 0xFFFFFFFFu;
        for (int s = 0; s < nsubs; s++) poly_edges(pts + 2 * subs[s].start, subs[s].count);
        raster(st->clip_evenodd, &p, 1);
        return;
    }
    if (make_paint(st->fill, st, &p)) {
        for (int s = 0; s < nsubs; s++) poly_edges(pts + 2 * subs[s].start, subs[s].count);
        raster(st->evenodd, &p, st->fill_op * st->opacity);
    }
    if (st->sw > 0 && make_paint(st->stroke, st, &p)) {
        double scale = m_sqrt(m_abs(st->m.a * st->m.d - st->m.b * st->m.c));
        double hw = st->sw * scale / 2;
        if (hw < 0.25) hw = 0.25;                     // a hairline stays visible
        stroke_paths(hw, st->join, st->cap, st->miter);
        raster(0, &p, st->stroke_op * st->opacity);
    }
}

static double alen(node_t* n, const char* name, double ref) {
    int pc;
    double v = read_len(attr(n, name), 0, &pc);
    return pc ? v * ref : v;
}

static void draw_node(node_t* n, state_t st, int depth);

static void draw_children(node_t* n, state_t st, int depth) {
    for (node_t* c = n->child; c; c = c->next) draw_node(c, st, depth + 1);
}

static state_t base_state;              // the defaults (fill black, no stroke...)

// The content of an element: its children (a group), or its shape. The
// effects (opacity of a group, filter, clip path, mask) are draw_node's.
static void draw_content(node_t* n, state_t st, int depth) {
    const char* t = n->tag;
    if (str_eq(t, "g") || str_eq(t, "a") || str_eq(t, "switch")) { draw_children(n, st, depth); return; }
    if (str_eq(t, "svg")) {                     // a nested svg: like a group at x, y
        st.m = mat_mul(st.m, mat_make(1, 0, 0, 1, alen(n, "x", vw), alen(n, "y", vh)));
        draw_children(n, st, depth);
        return;
    }
    if (str_eq(t, "use")) {
        node_t* r = href(n);
        if (!r) return;
        st.m = mat_mul(st.m, mat_make(1, 0, 0, 1, alen(n, "x", vw), alen(n, "y", vh)));
        if (str_eq(r->tag, "symbol")) { state_t s2 = inherit(r, st); draw_children(r, s2, depth + 1); }
        else draw_node(r, st, depth + 1);
        return;
    }

    path_reset(st.m);
    if (str_eq(t, "path")) {
        const char* d = attr(n, "d");
        if (d) parse_path(d);
    } else if (str_eq(t, "rect")) {
        double x = alen(n, "x", vw), y = alen(n, "y", vh), w = alen(n, "width", vw), h = alen(n, "height", vh);
        double rx = alen(n, "rx", vw), ry = alen(n, "ry", vh);
        if (w <= 0 || h <= 0) return;
        if (!attr(n, "rx") && attr(n, "ry")) rx = ry;
        if (!attr(n, "ry") && attr(n, "rx")) ry = rx;
        if (rx > w / 2) rx = w / 2;
        if (ry > h / 2) ry = h / 2;
        sub_new();
        if (rx <= 0 || ry <= 0) {
            add_user(x, y); add_user(x + w, y); add_user(x + w, y + h); add_user(x, y + h);
        } else {
            add_user(x + rx, y);
            add_user(x + w - rx, y);
            arc_center(x + w - rx, y + ry, rx, ry, 0, -PI / 2, PI / 2);
            add_user(x + w, y + h - ry);
            arc_center(x + w - rx, y + h - ry, rx, ry, 0, 0, PI / 2);
            add_user(x + rx, y + h);
            arc_center(x + rx, y + h - ry, rx, ry, 0, PI / 2, PI / 2);
            add_user(x, y + ry);
            arc_center(x + rx, y + ry, rx, ry, 0, PI, PI / 2);
        }
        subs[nsubs - 1].closed = 1;
    } else if (str_eq(t, "circle") || str_eq(t, "ellipse")) {
        double cx = alen(n, "cx", vw), cy = alen(n, "cy", vh), rx, ry;
        if (t[0] == 'c') rx = ry = alen(n, "r", m_sqrt((vw * vw + vh * vh) / 2));
        else { rx = alen(n, "rx", vw); ry = alen(n, "ry", vh); }
        if (rx <= 0 || ry <= 0) return;
        sub_new();
        add_user(cx + rx, cy);
        arc_center(cx, cy, rx, ry, 0, 0, 2 * PI);
        subs[nsubs - 1].closed = 1;
    } else if (str_eq(t, "line")) {
        sub_new();
        add_user(alen(n, "x1", vw), alen(n, "y1", vh));
        add_user(alen(n, "x2", vw), alen(n, "y2", vh));
        st.fill[0] = '\0';                             // a line is never filled
    } else if (str_eq(t, "polyline") || str_eq(t, "polygon")) {
        const char* s = attr(n, "points");
        if (!s) return;
        double x, y;
        sub_new();
        while (read_num(&s, &x) && read_num(&s, &y)) add_user(x, y);
        if (t[4] == 'g') subs[nsubs - 1].closed = 1;
    } else {
        draw_children(n, st, depth);                   // something unknown: its children
        return;
    }
    draw_shape(&st);
}


// ============================================================================
// LAYERS. A group with an opacity, a filter, a clip path or a mask cannot
// be drawn shape by shape onto the image: it is drawn apart, on a layer
// as big as what it covers (measured first), then the filter works on the
// layer, the clip path and the mask cut it, and it goes onto what is
// below at its opacity. The same order as the SVG specification: filter,
// clipping, masking, opacity.
// ============================================================================
typedef struct { u32* px; int x0, y0, w, h; } buf_t;

static int buf_new(buf_t* b, int x0, int y0, int x1, int y1) {
    b->x0 = x0; b->y0 = y0; b->w = x1 - x0; b->h = y1 - y0;
    b->px = 0;
    if (b->w <= 0 || b->h <= 0) return 0;
    b->px = (u32*)malloc((unsigned)b->w * b->h * 4);
    if (!b->px) return 0;
    memset(b->px, 0, (unsigned)b->w * b->h * 4);
    return 1;
}

static void buf_free(buf_t* b) { if (b->px) free(b->px); b->px = 0; }

typedef struct { u32* out; int ox, oy, ostride, rx0, ry0, rx1, ry1; } target_t;

static target_t target_get(void) {
    target_t t = { out, ox, oy, ostride, rx0, ry0, rx1, ry1 };
    return t;
}

static void target_set(target_t t) {
    out = t.out; ox = t.ox; oy = t.oy; ostride = t.ostride;
    rx0 = t.rx0; ry0 = t.ry0; rx1 = t.rx1; ry1 = t.ry1;
}

static void target_buf(buf_t* b) {
    out = b->px; ox = b->x0; oy = b->y0; ostride = b->w;
    rx0 = b->x0; ry0 = b->y0; rx1 = b->x0 + b->w; ry1 = b->y0 + b->h;
}

// Layer b onto the current target (which contains it), at opacity op
static void buf_over(buf_t* b, double op) {
    int k = (int)(op * 256 + 0.5);
    if (k <= 0) return;
    for (int y = 0; y < b->h; y++) {
        u32* src = b->px + y * b->w;
        u32* dst = out + (b->y0 + y - oy) * ostride + (b->x0 - ox);
        for (int x = 0; x < b->w; x++) {
            u32 c = src[x];
            if (!c) continue;
            int a = (int)(c >> 24), r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
            if (k < 256) { a = a * k >> 8; r = r * k >> 8; g = g * k >> 8; bl = bl * k >> 8; }
            if (a <= 0 && !r && !g && !bl) continue;
            u32 d = dst[x];
            int ia = 255 - a;
            int A = a + ((int)(d >> 24) * ia + 127) / 255;
            int R = r + ((int)((d >> 16) & 255) * ia + 127) / 255;
            int G = g + ((int)((d >> 8) & 255) * ia + 127) / 255;
            int B = bl + ((int)(d & 255) * ia + 127) / 255;
            if (A > 255) A = 255;
            if (R > A) R = A;
            if (G > A) G = A;
            if (B > A) B = A;
            dst[x] = (u32)A << 24 | (u32)R << 16 | (u32)G << 8 | (u32)B;
        }
    }
}

// Layer b times the alpha of m (a clip path), or its luminance (a mask:
// premultiplied, so luminance times alpha already)
static void buf_mul(buf_t* b, buf_t* m, int luminance) {
    int n = b->w * b->h;
    for (int i = 0; i < n; i++) {
        u32 c = b->px[i];
        if (!c) continue;
        u32 q = m->px[i];
        int f;
        if (luminance) f = (int)((((q >> 16) & 255) * 54 + ((q >> 8) & 255) * 183 + (q & 255) * 19) >> 8);
        else f = (int)(q >> 24);
        if (f >= 255) continue;
        if (f <= 0) { b->px[i] = 0; continue; }
        int a = (int)(c >> 24) * f / 255, r = (int)((c >> 16) & 255) * f / 255;
        int g = (int)((c >> 8) & 255) * f / 255, bl = (int)(c & 255) * f / 255;
        b->px[i] = (u32)a << 24 | (u32)r << 16 | (u32)g << 8 | (u32)bl;
    }
}

// ----------------------------------------------------------------------------
// FILTERS: feGaussianBlur, feOffset, feFlood, feColorMatrix, feComposite,
// feMerge, feBlend (as over) and feTurbulence, on layers of the same size
// ----------------------------------------------------------------------------
// e^x for x <= 0, enough for blur weights: (1 + x/1024)^1024
static double m_exp(double x) {
    if (x < -60) return 0;
    double r = 1 + x / 1024;
    if (r < 0) return 0;
    for (int i = 0; i < 10; i++) r *= r;
    return r;
}

static int* blur_tmp = 0;
static int blur_cap = 0;

// One line of n pixels (step apart) blurred with a gaussian of sigma
// pixels. Up to sigma 2 the true kernel; above, three box blurs, as the
// specification itself allows (and as browsers do)
static void blur_line(u32* p, int n, int step, double sigma) {
    if (blur_cap < 8 * (n + 2)) {
        blur_cap = 8 * (n + 2);
        blur_tmp = (int*)realloc(blur_tmp, blur_cap * sizeof(int));
    }
    int* c = blur_tmp;                 // 4 channels, then a second copy
    int* d = blur_tmp + 4 * n;
    for (int i = 0; i < n; i++) {
        u32 v = p[i * step];
        c[4 * i] = v >> 24; c[4 * i + 1] = (v >> 16) & 255; c[4 * i + 2] = (v >> 8) & 255; c[4 * i + 3] = v & 255;
    }
    if (sigma < 2.0) {
        int r = (int)(3 * sigma + 0.999);
        if (r < 1) r = 1;
        if (r > 16) r = 16;
        int w[17];
        double sum = 0, wd[17];
        for (int k = 0; k <= r; k++) { wd[k] = m_exp(-(double)k * k / (2 * sigma * sigma)); sum += k ? 2 * wd[k] : wd[k]; }
        for (int k = 0; k <= r; k++) w[k] = (int)(wd[k] / sum * 65536 + 0.5);
        for (int i = 0; i < n; i++) {
            int acc[4] = { 0, 0, 0, 0 };
            for (int k = -r; k <= r; k++) {
                int j = i + k;
                if (j < 0 || j >= n) continue;
                int wk = w[k < 0 ? -k : k];
                acc[0] += c[4 * j] * wk; acc[1] += c[4 * j + 1] * wk; acc[2] += c[4 * j + 2] * wk; acc[3] += c[4 * j + 3] * wk;
            }
            for (int q = 0; q < 4; q++) d[4 * i + q] = (acc[q] + 32768) >> 16;
        }
    } else {
        // Three boxes of size dd: offsets per the specification when dd is even
        int dd = (int)(sigma * 1.879971 + 0.5);    // 3 * sqrt(2 pi) / 4
        if (dd < 1) dd = 1;
        int lo[3], len[3];
        if (dd & 1) { for (int k = 0; k < 3; k++) { lo[k] = dd / 2; len[k] = dd; } }
        else { lo[0] = dd / 2; len[0] = dd; lo[1] = dd / 2 - 1; len[1] = dd; lo[2] = dd / 2; len[2] = dd + 1; }
        int* a = c;
        int* b2 = d;
        for (int pass = 0; pass < 3; pass++) {
            int L = len[pass], o = lo[pass];
            int mul = 65536 / L;
            for (int q = 0; q < 4; q++) {
                int sum = 0;
                // window [i - o, i - o + L - 1]
                for (int j = -o; j < -o + L; j++) if (j >= 0 && j < n) sum += a[4 * j + q];
                for (int i = 0; i < n; i++) {
                    b2[4 * i + q] = (sum * mul + 32768) >> 16;
                    int out_j = i - o, in_j = i - o + L;
                    if (out_j >= 0 && out_j < n) sum -= a[4 * out_j + q];
                    if (in_j >= 0 && in_j < n) sum += a[4 * in_j + q];
                }
            }
            int* t2 = a; a = b2; b2 = t2;
        }
        d = a;
    }
    for (int i = 0; i < n; i++) {
        int A = d[4 * i], R = d[4 * i + 1], G = d[4 * i + 2], B = d[4 * i + 3];
        if (A > 255) A = 255;
        if (R > A) R = A;
        if (G > A) G = A;
        if (B > A) B = A;
        p[i * step] = (u32)A << 24 | (u32)R << 16 | (u32)G << 8 | (u32)B;
    }
}

static void fe_blur(buf_t* b, double sx, double sy) {
    if (sx > 0.05) for (int y = 0; y < b->h; y++) blur_line(b->px + y * b->w, b->w, 1, sx);
    if (sy > 0.05) for (int x = 0; x < b->w; x++) blur_line(b->px + x, b->h, b->w, sy);
}

// Perlin's turbulence, exactly as the SVG specification gives it (its
// reference code): the same seed gives the same pattern as in a browser
#define T_BS 0x100
#define T_BM 0xff
#define T_N 0x1000
static int t_lat[T_BS + T_BS + 2];
static double t_grad[4][T_BS + T_BS + 2][2];

static int t_random(int seed) {
    int r = 16807 * (seed % 127773) - 2836 * (seed / 127773);
    if (r <= 0) r += 2147483647;
    return r;
}

static void t_init(int seed) {
    if (seed <= 0) seed = -(seed % (2147483647 - 1)) + 1;
    if (seed > 2147483647 - 1) seed = 2147483647 - 1;
    int i, j, k;
    for (k = 0; k < 4; k++) {
        for (i = 0; i < T_BS; i++) {
            t_lat[i] = i;
            for (j = 0; j < 2; j++) t_grad[k][i][j] = (double)(((seed = t_random(seed)) % (T_BS + T_BS)) - T_BS) / T_BS;
            double s2 = m_sqrt(t_grad[k][i][0] * t_grad[k][i][0] + t_grad[k][i][1] * t_grad[k][i][1]);
            if (s2 > 0) { t_grad[k][i][0] /= s2; t_grad[k][i][1] /= s2; }
        }
    }
    while (--i) {
        k = t_lat[i];
        t_lat[i] = t_lat[j = (seed = t_random(seed)) % T_BS];
        t_lat[j] = k;
    }
    for (i = 0; i < T_BS + 2; i++) {
        t_lat[T_BS + i] = t_lat[i];
        for (k = 0; k < 4; k++) for (j = 0; j < 2; j++) t_grad[k][T_BS + i][j] = t_grad[k][i][j];
    }
}

static double t_noise2(int ch, double vx, double vy) {
    double t = vx + T_N;
    int bx0 = ((int)t) & T_BM, bx1 = (bx0 + 1) & T_BM;
    double rx0 = t - (int)t, rx1 = rx0 - 1.0;
    t = vy + T_N;
    int by0 = ((int)t) & T_BM, by1 = (by0 + 1) & T_BM;
    double ry0 = t - (int)t, ry1 = ry0 - 1.0;
    int i = t_lat[bx0], j = t_lat[bx1];
    int b00 = t_lat[i + by0], b10 = t_lat[j + by0], b01 = t_lat[i + by1], b11 = t_lat[j + by1];
    double sx = rx0 * rx0 * (3. - 2. * rx0), sy = ry0 * ry0 * (3. - 2. * ry0);
    double* q;
    q = t_grad[ch][b00]; double u = rx0 * q[0] + ry0 * q[1];
    q = t_grad[ch][b10]; double v = rx1 * q[0] + ry0 * q[1];
    double a = u + sx * (v - u);
    q = t_grad[ch][b01]; u = rx0 * q[0] + ry1 * q[1];
    q = t_grad[ch][b11]; v = rx1 * q[0] + ry1 * q[1];
    double b = u + sx * (v - u);
    return a + sy * (b - a);
}

static void fe_turbulence(buf_t* o, node_t* f, state_t* st) {
    double fx = 0, fy;
    const char* s2 = attr(f, "baseFrequency");
    if (s2) read_num(&s2, &fx);
    fy = fx;
    if (s2) { double v; if (read_num(&s2, &v)) fy = v; }
    int oct = (int)num_or(attr(f, "numOctaves"), 1);
    if (oct > 8) oct = 8;
    double seedf = num_or(attr(f, "seed"), 0);
    int seed = (int)(seedf < 0 ? seedf - 0.5 : seedf + 0.5);
    const char* ty = attr(f, "type");
    int fractal = ty && str_eq(ty, "fractalNoise");
    t_init(seed);
    mat_t inv;
    if (!mat_inv(st->m, &inv)) return;
    for (int y = 0; y < o->h; y++) {
        for (int x = 0; x < o->w; x++) {
            double px = o->x0 + x + 0.5, py = o->y0 + y + 0.5;
            double ux = inv.a * px + inv.c * py + inv.e, uy = inv.b * px + inv.d * py + inv.f;
            int c4[4];
            for (int ch = 0; ch < 4; ch++) {
                double sum = 0, vx = ux * fx, vy = uy * fy, ratio = 1;
                for (int k = 0; k < oct; k++) {
                    double nz = t_noise2(ch, vx, vy);
                    sum += (fractal ? nz : m_abs(nz)) / ratio;
                    vx *= 2; vy *= 2; ratio *= 2;
                }
                double v = fractal ? (sum * 255 + 255) / 2 : sum * 255;
                c4[ch] = v < 0 ? 0 : (v > 255 ? 255 : (int)v);
            }
            int a = c4[3];                     // the result is not premultiplied: now it is
            o->px[y * o->w + x] = (u32)a << 24 | (u32)(c4[0] * a / 255) << 16 | (u32)(c4[1] * a / 255) << 8 | (u32)(c4[2] * a / 255);
        }
    }
}

static void fe_colormatrix(buf_t* in, buf_t* o, node_t* f) {
    double m[20];
    for (int i = 0; i < 20; i++) m[i] = (i % 6 == 0) ? 1 : 0;      // identity
    const char* ty = attr(f, "type");
    const char* vs = attr(f, "values");
    if (!ty || str_eq(ty, "matrix")) {
        if (vs) for (int i = 0; i < 20; i++) if (!read_num(&vs, &m[i])) break;
    } else if (str_eq(ty, "saturate")) {
        double v = num_or(vs, 1);
        double t[20] = { 0.213 + 0.787 * v, 0.715 - 0.715 * v, 0.072 - 0.072 * v, 0, 0,
                         0.213 - 0.213 * v, 0.715 + 0.285 * v, 0.072 - 0.072 * v, 0, 0,
                         0.213 - 0.213 * v, 0.715 - 0.715 * v, 0.072 + 0.928 * v, 0, 0,
                         0, 0, 0, 1, 0 };
        for (int i = 0; i < 20; i++) m[i] = t[i];
    } else if (str_eq(ty, "luminanceToAlpha")) {
        for (int i = 0; i < 20; i++) m[i] = 0;
        m[15] = 0.2125; m[16] = 0.7154; m[17] = 0.0721;
    }
    int n = in->w * in->h;
    for (int i = 0; i < n; i++) {
        u32 c = in->px[i];
        double a = (c >> 24) / 255.0, r = 0, g = 0, b = 0;
        if (a > 0) { r = ((c >> 16) & 255) / 255.0 / a; g = ((c >> 8) & 255) / 255.0 / a; b = (c & 255) / 255.0 / a; }
        double v[4];
        for (int k = 0; k < 4; k++) v[k] = clamp01(m[5 * k] * r + m[5 * k + 1] * g + m[5 * k + 2] * b + m[5 * k + 3] * a + m[5 * k + 4]);
        int A = (int)(v[3] * 255 + 0.5);
        o->px[i] = (u32)A << 24 | (u32)(int)(v[0] * A + 0.5) << 16 | (u32)(int)(v[1] * A + 0.5) << 8 | (u32)(int)(v[2] * A + 0.5);
    }
}

static void fe_composite(buf_t* a, buf_t* b, buf_t* o, node_t* f) {
    const char* op = attr(f, "operator");
    int kind = 0;                                      // over
    if (op) {
        if (str_eq(op, "in")) kind = 1;
        else if (str_eq(op, "out")) kind = 2;
        else if (str_eq(op, "atop")) kind = 3;
        else if (str_eq(op, "xor")) kind = 4;
        else if (str_eq(op, "arithmetic")) kind = 5;
    }
    double k1 = num_or(attr(f, "k1"), 0), k2 = num_or(attr(f, "k2"), 0), k3 = num_or(attr(f, "k3"), 0), k4 = num_or(attr(f, "k4"), 0);
    int n = a->w * a->h;
    for (int i = 0; i < n; i++) {
        u32 p = a->px[i], q = b->px[i];
        int pa = p >> 24, qa = q >> 24;
        int ch[4];
        for (int k = 0; k < 4; k++) {
            int sh = 24 - 8 * k;
            int x = (p >> sh) & 255, y = (q >> sh) & 255, v;
            switch (kind) {
                case 1: v = x * qa / 255; break;
                case 2: v = x * (255 - qa) / 255; break;
                case 3: v = (x * qa + y * (255 - pa)) / 255; break;
                case 4: v = (x * (255 - qa) + y * (255 - pa)) / 255; break;
                case 5: { double r = k1 * x * y / 255.0 + k2 * x + k3 * y + k4 * 255; v = r < 0 ? 0 : (r > 255 ? 255 : (int)(r + 0.5)); break; }
                default: v = x + y * (255 - pa) / 255; break;
            }
            ch[k] = v > 255 ? 255 : v;
        }
        for (int k = 1; k < 4; k++) if (ch[k] > ch[0]) ch[k] = ch[0];
        o->px[i] = (u32)ch[0] << 24 | (u32)ch[1] << 16 | (u32)ch[2] << 8 | (u32)ch[3];
    }
}

// a over o, in place
static void over_into(buf_t* o, buf_t* a) {
    int n = o->w * o->h;
    for (int i = 0; i < n; i++) {
        u32 p = a->px[i];
        if (!p) continue;
        u32 q = o->px[i];
        int ia = 255 - (int)(p >> 24);
        int ch[4];
        for (int k = 0; k < 4; k++) {
            int sh = 24 - 8 * k;
            int v = (int)((p >> sh) & 255) + (int)((q >> sh) & 255) * ia / 255;
            ch[k] = v > 255 ? 255 : v;
        }
        o->px[i] = (u32)ch[0] << 24 | (u32)ch[1] << 16 | (u32)ch[2] << 8 | (u32)ch[3];
    }
}

#define FE_MAX 16
static void apply_filter(node_t* filt, buf_t* L, state_t* st) {
    buf_t res[FE_MAX];
    const char* names[FE_MAX];
    int nres = 0;
    buf_t alpha = { 0, 0, 0, 0, 0 };
    buf_t* prev = L;
    double scx = m_sqrt(st->m.a * st->m.a + st->m.b * st->m.b);
    double scy = m_sqrt(st->m.c * st->m.c + st->m.d * st->m.d);
    for (node_t* f = filt->child; f && nres < FE_MAX; f = f->next) {
        const char* t = f->tag;
        if (!starts(t, "fe")) continue;
        // An input: SourceGraphic, SourceAlpha, a named result, or the last one
        buf_t* in[2];
        for (int k = 0; k < 2; k++) {
            const char* nm = attr(f, k ? "in2" : "in");
            in[k] = prev;
            if (!nm) continue;
            if (str_eq(nm, "SourceGraphic")) in[k] = L;
            else if (str_eq(nm, "SourceAlpha")) {
                if (!alpha.px && buf_new(&alpha, L->x0, L->y0, L->x0 + L->w, L->y0 + L->h))
                    for (int i = 0; i < L->w * L->h; i++) alpha.px[i] = L->px[i] & 0xFF000000u;
                if (alpha.px) in[k] = &alpha;
            } else
                for (int r = nres - 1; r >= 0; r--) if (names[r] && str_eq(names[r], nm)) { in[k] = &res[r]; break; }
        }
        buf_t* o = &res[nres];
        if (!buf_new(o, L->x0, L->y0, L->x0 + L->w, L->y0 + L->h)) break;
        names[nres] = attr(f, "result");
        nres++;
        int n = o->w * o->h;
        if (str_eq(t, "feGaussianBlur")) {
            const char* sd = attr(f, "stdDeviation");
            double sx = 0, sy;
            if (sd) read_num(&sd, &sx);
            sy = sx;
            if (sd) { double v; if (read_num(&sd, &v)) sy = v; }
            memcpy(o->px, in[0]->px, n * 4);
            fe_blur(o, sx * scx, sy * scy);
        } else if (str_eq(t, "feOffset")) {
            double dx = num_or(attr(f, "dx"), 0), dy = num_or(attr(f, "dy"), 0);
            int ddx = (int)(st->m.a * dx + st->m.c * dy + (dx >= 0 ? 0.5 : -0.5));
            int ddy = (int)(st->m.b * dx + st->m.d * dy + (dy >= 0 ? 0.5 : -0.5));
            for (int y = 0; y < o->h; y++) for (int x = 0; x < o->w; x++) {
                int sx2 = x - ddx, sy2 = y - ddy;
                if (sx2 >= 0 && sx2 < o->w && sy2 >= 0 && sy2 < o->h) o->px[y * o->w + x] = in[0]->px[sy2 * o->w + sx2];
            }
        } else if (str_eq(t, "feFlood")) {
            u32 c = 0;
            const char* fc = prop(f, "flood-color");
            if (!fc || !read_color(fc, &c)) c = 0;
            int a = (int)(read_opacity(prop(f, "flood-opacity"), 1) * 255 + 0.5);
            u32 v = (u32)a << 24 | (u32)(((c >> 16) & 255) * a / 255) << 16 | (u32)(((c >> 8) & 255) * a / 255) << 8 | (u32)((c & 255) * a / 255);
            for (int i = 0; i < n; i++) o->px[i] = v;
        } else if (str_eq(t, "feColorMatrix")) {
            fe_colormatrix(in[0], o, f);
        } else if (str_eq(t, "feComposite")) {
            fe_composite(in[0], in[1], o, f);
        } else if (str_eq(t, "feMerge")) {
            for (node_t* m = f->child; m; m = m->next) {
                if (!str_eq(m->tag, "feMergeNode")) continue;
                const char* nm = attr(m, "in");
                buf_t* src = prev;
                if (nm) {
                    if (str_eq(nm, "SourceGraphic")) src = L;
                    else if (str_eq(nm, "SourceAlpha") && alpha.px) src = &alpha;
                    else for (int r = nres - 2; r >= 0; r--) if (names[r] && str_eq(names[r], nm)) { src = &res[r]; break; }
                }
                over_into(o, src);
            }
        } else if (str_eq(t, "feBlend")) {
            memcpy(o->px, in[1]->px, n * 4);       // (every mode drawn as normal)
            over_into(o, in[0]);
        } else if (str_eq(t, "feTurbulence")) {
            fe_turbulence(o, f, st);
        } else {
            memcpy(o->px, in[0]->px, n * 4);       // unknown: passes its input on
        }
        prev = o;
    }
    if (prev != L) memcpy(L->px, prev->px, L->w * L->h * 4);
    for (int r = 0; r < nres; r++) buf_free(&res[r]);
    buf_free(&alpha);
}

// ----------------------------------------------------------------------------
// The element a url(#id) names, if it has that tag
static node_t* url_node(const char* spec, const char* tag) {
    if (!spec) return 0;
    while (is_space(*spec)) spec++;
    if (!starts(spec, "url(")) return 0;
    const char* s2 = spec + 4;
    while (is_space(*s2) || *s2 == '\'' || *s2 == '"') s2++;
    if (*s2 != '#') return 0;
    char id[64]; int k = 0;
    s2++;
    while (*s2 && *s2 != ')' && *s2 != '\'' && *s2 != '"' && k < 63) id[k++] = *s2++;
    id[k] = '\0';
    node_t* n = find_id(root, id);
    return (n && str_eq(n->tag, tag)) ? n : 0;
}

// A measure is kept on the element, with the transform it was made under:
// nested groups drawn apart would otherwise be measured again by every
// group around them, and once more when drawn
static int mcache_get(node_t* n, mat_t m, double* b) {
    if (!n->mstate || n->mkey[0] != m.a || n->mkey[1] != m.b || n->mkey[2] != m.c ||
        n->mkey[3] != m.d || n->mkey[4] != m.e || n->mkey[5] != m.f) return -1;
    for (int k = 0; k < 4; k++) b[k] = n->mbox[k];
    return n->mstate == 1;
}

static int mcache_put(node_t* n, mat_t m, const double* b, int ok) {
    n->mkey[0] = m.a; n->mkey[1] = m.b; n->mkey[2] = m.c; n->mkey[3] = m.d; n->mkey[4] = m.e; n->mkey[5] = m.f;
    for (int k = 0; k < 4; k++) n->mbox[k] = b[k];
    n->mstate = ok ? 1 : 2;
    return ok;
}

// The pixel box of what draw_content would draw: 0 if nothing
static int measure(node_t* n, state_t st, int depth, double* b) {
    int c = mcache_get(n, st.m, b);
    if (c >= 0) return c;
    int sm = measuring;
    double s0 = mx0, s1 = my0, s2 = mx1, s3 = my1;
    measuring = 1;
    mx0 = my0 = 1e30; mx1 = my1 = -1e30;
    draw_content(n, st, depth);
    b[0] = mx0; b[1] = my0; b[2] = mx1; b[3] = my1;
    measuring = sm;
    mx0 = s0; my0 = s1; mx1 = s2; my1 = s3;
    return mcache_put(n, st.m, b, b[0] <= b[2] && b[1] <= b[3]);
}

// A clip path: its shapes in white (geometry only), in the user space of
// the element using it
static void draw_clip(node_t* clip, state_t st, int depth) {
    state_t cs = st;
    cs.clipmode = 1;
    cs.clip_evenodd = 0;
    cs.opacity = 1;
    cs.m = read_transform(attr(clip, "transform"), st.m);
    const char* v = prop(clip, "clip-rule");
    if (v) cs.clip_evenodd = starts(v, "evenodd");
    for (node_t* c = clip->child; c; c = c->next) draw_node(c, cs, depth + 1);
}

static int measure_clip(node_t* clip, state_t st, int depth, double* b) {
    int c = mcache_get(clip, st.m, b);           // (a clip path is never measured as content)
    if (c >= 0) return c;
    int sm = measuring;
    double s0 = mx0, s1 = my0, s2 = mx1, s3 = my1;
    measuring = 1;
    mx0 = my0 = 1e30; mx1 = my1 = -1e30;
    draw_clip(clip, st, depth);
    b[0] = mx0; b[1] = my0; b[2] = mx1; b[3] = my1;
    measuring = sm;
    mx0 = s0; my0 = s1; mx1 = s2; my1 = s3;
    return mcache_put(clip, st.m, b, b[0] <= b[2] && b[1] <= b[3]);
}

// A mask's content, drawn with the defaults (it does not inherit from
// the element using it) in that element's user space
static void draw_mask(node_t* mask, state_t st, int depth) {
    state_t ms = base_state;
    ms.m = st.m;
    ms = inherit(mask, ms);
    ms.m = st.m;
    draw_children(mask, ms, depth + 1);
}

// The region of a filter or a mask: x, y, width, height in the units it
// says (the box of what is drawn, by default: -10% and 120%)
static void effect_region(node_t* e, const char* units_attr, const double* bb, state_t* st, double* r) {
    const char* u = attr(e, units_attr);
    int user = u && str_eq(u, "userSpaceOnUse");
    int pc;
    if (!user) {
        double w = bb[2] - bb[0], h = bb[3] - bb[1];
        double x = read_len(attr(e, "x"), -0.1, &pc), y = read_len(attr(e, "y"), -0.1, &pc);
        double ww = read_len(attr(e, "width"), 1.2, &pc), hh = read_len(attr(e, "height"), 1.2, &pc);
        r[0] = bb[0] + x * w; r[1] = bb[1] + y * h;
        r[2] = r[0] + ww * w; r[3] = r[1] + hh * h;
        return;
    }
    double x = read_len(attr(e, "x"), 0, &pc), y = read_len(attr(e, "y"), 0, &pc);
    double ww = read_len(attr(e, "width"), vw, &pc), hh = read_len(attr(e, "height"), vh, &pc);
    double cx[4] = { x, x + ww, x, x + ww }, cy[4] = { y, y, y + hh, y + hh };
    r[0] = r[1] = 1e30; r[2] = r[3] = -1e30;
    for (int k = 0; k < 4; k++) {
        double px = st->m.a * cx[k] + st->m.c * cy[k] + st->m.e, py = st->m.b * cx[k] + st->m.d * cy[k] + st->m.f;
        if (px < r[0]) r[0] = px;
        if (py < r[1]) r[1] = py;
        if (px > r[2]) r[2] = px;
        if (py > r[3]) r[3] = py;
    }
}

static void draw_isolated(node_t* n, state_t st, int depth, double op, node_t* filt, node_t* clip, node_t* mask) {
    double bb[4], r[4];
    if (!measure(n, st, depth, bb)) return;
    bb[0] -= 1; bb[1] -= 1; bb[2] += 1; bb[3] += 1;       // antialiasing reaches a pixel out
    for (int k = 0; k < 4; k++) r[k] = bb[k];
    if (filt) effect_region(filt, "filterUnits", bb, &st, r);
    if (mask) {
        double mr[4];
        effect_region(mask, "maskUnits", bb, &st, mr);
        if (mr[0] > r[0]) r[0] = mr[0];
        if (mr[1] > r[1]) r[1] = mr[1];
        if (mr[2] < r[2]) r[2] = mr[2];
        if (mr[3] < r[3]) r[3] = mr[3];
    }
    if (clip) {
        double cb[4];
        if (!measure_clip(clip, st, depth, cb)) return;
        if (cb[0] - 1 > r[0]) r[0] = cb[0] - 1;
        if (cb[1] - 1 > r[1]) r[1] = cb[1] - 1;
        if (cb[2] + 1 < r[2]) r[2] = cb[2] + 1;
        if (cb[3] + 1 < r[3]) r[3] = cb[3] + 1;
    }
    if (r[0] >= r[2] || r[1] >= r[3]) return;
    if (measuring) {
        if (r[0] < mx0) mx0 = r[0];
        if (r[1] < my0) my0 = r[1];
        if (r[2] > mx1) mx1 = r[2];
        if (r[3] > my1) my1 = r[3];
        return;
    }
    int x0 = ifloor(r[0]), y0 = ifloor(r[1]), x1 = ifloor(r[2]) + 1, y1 = ifloor(r[3]) + 1;
    if (x0 < rx0) x0 = rx0;
    if (y0 < ry0) y0 = ry0;
    if (x1 > rx1) x1 = rx1;
    if (y1 > ry1) y1 = ry1;
    if (x0 >= x1 || y0 >= y1) return;
    target_t saved = target_get();
    buf_t L;
    if (!buf_new(&L, x0, y0, x1, y1)) { st.opacity *= op; draw_content(n, st, depth); return; }   // no memory: as before
    target_buf(&L);
    draw_content(n, st, depth);
    if (filt) apply_filter(filt, &L, &st);
    if (clip) {
        buf_t C;
        if (buf_new(&C, x0, y0, x1, y1)) { target_buf(&C); draw_clip(clip, st, depth); buf_mul(&L, &C, 0); buf_free(&C); }
    }
    if (mask) {
        buf_t M;
        if (buf_new(&M, x0, y0, x1, y1)) { target_buf(&M); draw_mask(mask, st, depth); buf_mul(&L, &M, 1); buf_free(&M); }
    }
    target_set(saved);
    buf_over(&L, op);
    buf_free(&L);
}

static void draw_node(node_t* n, state_t st, int depth) {
    if (depth > 32) return;
    const char* t = n->tag;
    if (str_eq(t, "defs") || str_eq(t, "style") || str_eq(t, "title") || str_eq(t, "desc") ||
        str_eq(t, "metadata") || str_eq(t, "linearGradient") || str_eq(t, "radialGradient") ||
        str_eq(t, "symbol") || str_eq(t, "clipPath") || str_eq(t, "mask") || str_eq(t, "pattern") ||
        str_eq(t, "filter") || str_eq(t, "text") || str_eq(t, "marker")) return;
    st = inherit(n, st);
    if (st.hidden) return;
    // The effects (none while drawing a clip path, but a clip path of its own)
    double op = st.clipmode ? 1 : read_opacity(prop(n, "opacity"), 1);
    node_t* filt = st.clipmode ? 0 : url_node(prop(n, "filter"), "filter");
    node_t* clip = url_node(prop(n, "clip-path"), "clipPath");
    node_t* mask = st.clipmode ? 0 : url_node(prop(n, "mask"), "mask");
    int group = str_eq(t, "g") || str_eq(t, "svg") || str_eq(t, "use") || str_eq(t, "a") || str_eq(t, "switch");
    // A single shape at an opacity is the same as its paint at that opacity
    if (!filt && !clip && !mask && (op >= 1 || !group)) {
        st.opacity *= op;
        draw_content(n, st, depth);
        return;
    }
    draw_isolated(n, st, depth, op, filt, clip, mask);
}

// ============================================================================
// THE ENTRY POINTS
// ============================================================================
static int view_box(node_t* r, double* vb) {
    const char* s = attr(r, "viewBox");
    if (!s) return 0;
    for (int i = 0; i < 4; i++) if (!read_num(&s, &vb[i])) return 0;
    return vb[2] > 0 && vb[3] > 0;
}

int svg_render(const char* text, unsigned int* pixels, int w, int h) {
    if (!text || w <= 0 || h <= 0) return 0;
    int len = strlen(text);
    char* copy = (char*)malloc(len + 1);
    if (!copy) return 0;
    memcpy(copy, text, len + 1);
    root = xml_parse(copy);
    if (!root) { arena_free_all(); free(copy); return 0; }
    for (int i = 0; i < IDS; i++) { id_name[i] = 0; id_node[i] = 0; }
    id_index(root);
    nrules = 0;
    css_collect(root);

    // The viewport and the transform that fits it into w x h
    double vb[4];
    int has_vb = view_box(root, vb);
    int pw, ph;
    double dw = read_len(attr(root, "width"), has_vb ? vb[2] : w, &pw);
    double dh = read_len(attr(root, "height"), has_vb ? vb[3] : h, &ph);
    if (pw) dw = has_vb ? vb[2] : w;                 // "100%": the viewBox, or the buffer
    if (ph) dh = has_vb ? vb[3] : h;
    if (!has_vb) { vb[0] = 0; vb[1] = 0; vb[2] = dw > 0 ? dw : w; vb[3] = dh > 0 ? dh : h; }
    vw = vb[2]; vh = vb[3];
    double sx = w / vb[2], sy = h / vb[3];
    const char* par = attr(root, "preserveAspectRatio");
    mat_t m;
    if (par && starts(par, "none")) m = mat_make(sx, 0, 0, sy, -vb[0] * sx, -vb[1] * sy);
    else {
        double s = sx < sy ? sx : sy;
        if (par && strstr(par, "slice")) s = sx > sy ? sx : sy;
        double tx = (w - vb[2] * s) / 2, ty = (h - vb[3] * s) / 2;
        if (par && strstr(par, "xMin")) tx = 0;
        if (par && strstr(par, "xMax")) tx = w - vb[2] * s;
        if (par && strstr(par, "YMin")) ty = 0;
        if (par && strstr(par, "YMax")) ty = h - vb[3] * s;
        m = mat_make(s, 0, 0, s, tx - vb[0] * s, ty - vb[1] * s);
    }

    W = w; H = h; out = pixels;
    ox = oy = 0; ostride = w;
    rx0 = ry0 = 0; rx1 = w; ry1 = h;
    measuring = 0;
    for (int i = 0; i < w * h; i++) out[i] = 0;
    state_t st;
    memset(&st, 0, sizeof(st));
    st.m = m;
    strcpy(st.fill, "black");
    st.stroke[0] = '\0';
    st.fill_op = st.stroke_op = st.opacity = 1;
    st.sw = 1; st.miter = 4;
    base_state = st;
    state_t s0 = inherit(root, st);
    s0.m = m;                                        // the root's own transform is the fit
    s0.m = read_transform(attr(root, "transform"), m);
    draw_children(root, s0, 0);

    // Premultiplied -> straight alpha
    for (int i = 0; i < w * h; i++) {
        u32 c = out[i];
        int a = (c >> 24) & 255;
        if (a == 0 || a == 255) continue;
        int r = ((c >> 16) & 255) * 255 / a, g = ((c >> 8) & 255) * 255 / a, b = (c & 255) * 255 / a;
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        out[i] = (u32)a << 24 | (u32)r << 16 | (u32)g << 8 | (u32)b;
    }
    node_free(root);
    root = 0;
    free(copy);
    return 1;
}

int svg_size(const char* text, int* w, int* h) {
    int len = strlen(text);
    char* copy = (char*)malloc(len + 1);
    if (!copy) return 0;
    memcpy(copy, text, len + 1);
    node_t* r = xml_parse(copy);
    int ok = 0;
    if (!r) arena_free_all();
    if (r) {
        double vb[4];
        int has_vb = view_box(r, vb);
        double dw = read_len(attr(r, "width"), has_vb ? vb[2] : 0, 0);
        double dh = read_len(attr(r, "height"), has_vb ? vb[3] : 0, 0);
        if (dw > 0 && dh > 0) { *w = (int)(dw + 0.5); *h = (int)(dh + 0.5); ok = 1; }
        node_free(r);
    }
    free(copy);
    return ok;
}

#ifndef SVG_HOST
int svg_render_file(const char* path, unsigned int* pixels, int w, int h) {
    uint32_t size = 0;
    char probe;
    if (load_file_part(path, &probe, 0, 1, &size) < 0 || size == 0 || size > 4 * 1024 * 1024) return 0;
    char* text = (char*)malloc(size + 1);
    if (!text) return 0;
    unsigned int got = 0;
    while (got < size) {
        int n = load_file_part(path, text + got, got, size - got, 0);
        if (n <= 0) break;
        got += n;
    }
    text[got] = '\0';
    int ok = svg_render(text, pixels, w, h);
    free(text);
    return ok;
}
#endif
