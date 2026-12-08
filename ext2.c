// Third-Millennium Operating System - the ext2 file system
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// See ext2.h for what it does. A few words on how:
//  - the superblock and every group descriptor live in memory while a
//    volume is mounted; allocating and freeing change them there, and
//    ext2_sync writes back what changed (plus one bitmap block, the only
//    one kept in memory) at the end of each operation, then flushes the
//    disk's cache once;
//  - indirect blocks go through a small cache (one block per level), so
//    writing a long file does not read and write its indirect block once
//    per data block;
//  - the buffers are static: the lock makes sure only one operation runs
//    at a time. The recursive deletion of a directory takes one buffer per
//    level from the heap instead.

#include "ext2.h"

ext2_vol_t ext2_root, ext2_target;

#define BMAX 4096                        // the largest block handled
#define EXT2_MAGIC 0xEF53
#define FEAT_INCOMPAT_FILETYPE 0x0002
#define FEAT_RO_SPARSE_SUPER   0x0001
#define FEAT_RO_LARGE_FILE     0x0002
#define INDEX_FL 0x1000                  // htree directory index (we keep directories linear)
#define S_IFDIR  0x4000
#define S_IFREG  0x8000
#define S_IFLNK  0xA000
#define IS_DIR(in) (((in)->i_mode & 0xF000) == S_IFDIR)
#define IS_LNK(in) (((in)->i_mode & 0xF000) == S_IFLNK)
#define LINK_HOPS 8                      // symbolic links followed in one path, at most
#define LINK_LEN  255                    // the longest target a symbolic link may hold
#define IS_REG(in) (((in)->i_mode & 0xF000) == S_IFREG)

static uint8_t ind[3][BMAX];             // the indirect block cache, one per level
static uint32_t ind_blk[3];
static int ind_dirty[3];
static ext2_vol_t* ind_vol;
static uint8_t treeb[3][BMAX];           // freeing a block tree, one per level
static uint8_t dirb[BMAX];               // a directory block
static uint8_t datab[BMAX];              // a data block (the partial ones)
static uint8_t zero[BMAX];
static uint8_t isec[512];                // the sector with an inode

// ---------------------------------------------------------------- the lock
static volatile int busy;

#ifdef EXT2_HOST                         // tests on the Mac (no interrupts there)
static void lock(void) { busy = 1; }
#else
static void lock(void) {
    uint32_t flags;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(flags) : : "memory");
    // Someone else is inside: give it the CPU (int 0x81, the kernel's
    // yield) so it can finish, then try again
    while (busy) __asm__ volatile("int $0x81" : : : "memory");   // the holder runs at once
    busy = 1;
    if (flags & 0x200) __asm__ volatile("sti" : : : "memory");
}
#endif

static void unlock(void) { busy = 0; }

// ---------------------------------------------------------------- helpers
static void mzero(void* p, uint32_t n) { uint8_t* b = p; while (n--) *b++ = 0; }
static void mcopy(void* d, const void* s, uint32_t n) {
    uint8_t* a = d; const uint8_t* b = s;
    while (n--) *a++ = *b++;
}

static int sec_read(ext2_vol_t* v, uint32_t lba, uint8_t* b) {
    if (lba >= v->sectors) return 0;
    return blk_read(v->disk, v->start + lba, b);
}
static int sec_write(ext2_vol_t* v, uint32_t lba, const uint8_t* b) {
    if (lba >= v->sectors) return 0;
    return blk_write(v->disk, v->start + lba, b);
}

static int bread(ext2_vol_t* v, uint32_t blk, void* buf) {
    if (!blk || blk >= v->sb.s_blocks_count) return 0;
    for (uint32_t s = 0; s < v->spb; s++)
        if (!sec_read(v, blk * v->spb + s, (uint8_t*)buf + s * 512)) return 0;
    return 1;
}
static int bwrite(ext2_vol_t* v, uint32_t blk, const void* buf) {
    if (blk >= v->sb.s_blocks_count) return 0;
    for (uint32_t s = 0; s < v->spb; s++)
        if (!sec_write(v, blk * v->spb + s, (const uint8_t*)buf + s * 512)) return 0;
    return 1;
}

static uint32_t group_blocks(ext2_vol_t* v, uint32_t g) {
    if (g + 1 < v->groups) return v->sb.s_blocks_per_group;
    return v->sb.s_blocks_count - v->sb.s_first_data_block - g * v->sb.s_blocks_per_group;
}

static void gd_touch(ext2_vol_t* v, uint32_t g) {
    uint32_t b = (g * 32) / v->bsize;
    if (v->gd_dirty_lo > v->gd_dirty_hi) { v->gd_dirty_lo = v->gd_dirty_hi = b; return; }
    if (b < v->gd_dirty_lo) v->gd_dirty_lo = b;
    if (b > v->gd_dirty_hi) v->gd_dirty_hi = b;
}

// ---------------------------------------------------------------- bitmaps
static int bm_flush(ext2_vol_t* v) {
    if (!v->bm_dirty) return 1;
    v->bm_dirty = 0;
    return bwrite(v, v->bm_blk, v->bm);
}

static int bm_load(ext2_vol_t* v, uint32_t blk) {
    if (v->bm_blk == blk) return 1;
    if (!bm_flush(v)) return 0;
    v->bm_blk = 0;
    if (!bread(v, blk, v->bm)) return 0;
    v->bm_blk = blk;
    return 1;
}

// A free bit among the first n of the bitmap in memory: its index, or -1
static int bm_find(ext2_vol_t* v, uint32_t n, uint32_t from) {
    for (uint32_t byte = from / 8; byte * 8 < n; byte++) {
        if (v->bm[byte] == 0xFF) continue;
        for (int bit = 0; bit < 8; bit++) {
            uint32_t i = byte * 8 + bit;
            if (i < from) continue;
            if (i >= n) return -1;
            if (!(v->bm[byte] & (1 << bit))) return (int)i;
        }
    }
    return -1;
}

static uint32_t alloc_block(ext2_vol_t* v) {
    for (uint32_t k = 0; k < v->groups; k++) {
        uint32_t g = (v->goal + k) % v->groups;
        ext2_bg_desc_t* d = &v->gd[g];
        if (!d->bg_free_blocks_count) continue;
        if (!bm_load(v, d->bg_block_bitmap)) continue;
        int i = bm_find(v, group_blocks(v, g), 0);
        if (i < 0) continue;              // the counter was wrong: the bitmap rules
        v->bm[i / 8] |= (uint8_t)(1 << (i % 8));
        v->bm_dirty = 1;
        d->bg_free_blocks_count--;
        v->sb.s_free_blocks_count--;
        gd_touch(v, g);
        v->sb_dirty = 1;
        v->goal = g;
        return v->sb.s_first_data_block + g * v->sb.s_blocks_per_group + (uint32_t)i;
    }
    return 0;                             // the volume is full
}

// A block for pointers or directory entries: it starts zeroed
static uint32_t alloc_zeroed(ext2_vol_t* v) {
    uint32_t b = alloc_block(v);
    if (b && !bwrite(v, b, zero)) return 0;
    return b;
}

static void free_block(ext2_vol_t* v, uint32_t b) {
    if (b < v->sb.s_first_data_block || b >= v->sb.s_blocks_count) return;
    uint32_t rel = b - v->sb.s_first_data_block;
    uint32_t g = rel / v->sb.s_blocks_per_group, i = rel % v->sb.s_blocks_per_group;
    if (!bm_load(v, v->gd[g].bg_block_bitmap)) return;
    if (!(v->bm[i / 8] & (1 << (i % 8)))) return;    // already free
    v->bm[i / 8] &= (uint8_t)~(1 << (i % 8));
    v->bm_dirty = 1;
    v->gd[g].bg_free_blocks_count++;
    v->sb.s_free_blocks_count++;
    gd_touch(v, g);
    v->sb_dirty = 1;
}

static uint32_t alloc_inode(ext2_vol_t* v, int dir) {
    for (uint32_t k = 0; k < v->groups; k++) {
        uint32_t g = (v->goal + k) % v->groups;
        ext2_bg_desc_t* d = &v->gd[g];
        if (!d->bg_free_inodes_count) continue;
        if (!bm_load(v, d->bg_inode_bitmap)) continue;
        // In group 0 the first inodes are reserved (s_first_ino)
        uint32_t from = (g == 0) ? v->sb.s_first_ino - 1 : 0;
        int i = bm_find(v, v->sb.s_inodes_per_group, from);
        if (i < 0) continue;
        v->bm[i / 8] |= (uint8_t)(1 << (i % 8));
        v->bm_dirty = 1;
        d->bg_free_inodes_count--;
        if (dir) d->bg_used_dirs_count++;
        v->sb.s_free_inodes_count--;
        gd_touch(v, g);
        v->sb_dirty = 1;
        return g * v->sb.s_inodes_per_group + (uint32_t)i + 1;
    }
    return 0;
}

static void free_inode(ext2_vol_t* v, uint32_t ino, int dir) {
    if (!ino || ino > v->sb.s_inodes_count) return;
    uint32_t g = (ino - 1) / v->sb.s_inodes_per_group, i = (ino - 1) % v->sb.s_inodes_per_group;
    if (!bm_load(v, v->gd[g].bg_inode_bitmap)) return;
    if (!(v->bm[i / 8] & (1 << (i % 8)))) return;
    v->bm[i / 8] &= (uint8_t)~(1 << (i % 8));
    v->bm_dirty = 1;
    v->gd[g].bg_free_inodes_count++;
    if (dir && v->gd[g].bg_used_dirs_count) v->gd[g].bg_used_dirs_count--;
    v->sb.s_free_inodes_count++;
    gd_touch(v, g);
    v->sb_dirty = 1;
}

// ---------------------------------------------------------------- inodes
static int inode_where(ext2_vol_t* v, uint32_t ino, uint32_t* lba, uint32_t* off) {
    if (!ino || ino > v->sb.s_inodes_count) return 0;
    uint32_t g = (ino - 1) / v->sb.s_inodes_per_group;
    uint32_t byte = ((ino - 1) % v->sb.s_inodes_per_group) * v->isize;
    uint32_t blk = v->gd[g].bg_inode_table + byte / v->bsize;
    uint32_t in = byte % v->bsize;
    *lba = blk * v->spb + in / 512;
    *off = in % 512;
    return 1;
}

static int read_inode(ext2_vol_t* v, uint32_t ino, ext2_inode_t* in) {
    uint32_t lba, off;
    mzero(in, sizeof(*in));
    if (!inode_where(v, ino, &lba, &off) || !sec_read(v, lba, isec)) return 0;
    mcopy(in, isec + off, sizeof(*in));
    return 1;
}

// fresh: a new inode. Its bytes beyond the first 128 (on volumes with
// larger inodes) are cleared, with the extra size the volume wants
// (s_want_extra_isize), as Linux does: e2fsck checks it.
static int write_inode(ext2_vol_t* v, uint32_t ino, const ext2_inode_t* in, int fresh) {
    uint32_t lba, off;
    if (!inode_where(v, ino, &lba, &off) || !sec_read(v, lba, isec)) return 0;
    mcopy(isec + off, in, sizeof(*in));
    if (fresh && v->isize > 128) {
        mzero(isec + off + 128, v->isize - 128);
        uint16_t want = (uint16_t)(v->sb.s_rest[0x15E - 204] | (v->sb.s_rest[0x15F - 204] << 8));
        if (want > v->isize - 128) want = 0;
        isec[off + 128] = (uint8_t)want;
        isec[off + 129] = (uint8_t)(want >> 8);
    }
    return sec_write(v, lba, isec);
}

static void inode_init(ext2_inode_t* in, uint16_t mode, uint16_t links) {
    mzero(in, sizeof(*in));
    in->i_mode = mode;
    in->i_links_count = links;
    in->i_atime = in->i_ctime = in->i_mtime = unix_time_now();
}

// ---------------------------------------------------------------- indirect blocks
static int ind_put(int k) {
    if (!ind_dirty[k]) return 1;
    ind_dirty[k] = 0;
    return bwrite(ind_vol, ind_blk[k], ind[k]);
}

// Writes back and forgets every cached indirect block
static int ind_drop(void) {
    int ok = 1;
    for (int k = 0; k < 3; k++) { if (ind_vol && !ind_put(k)) ok = 0; ind_blk[k] = 0; }
    ind_vol = 0;
    return ok;
}

static uint32_t* ind_get(ext2_vol_t* v, int k, uint32_t blk) {
    if (ind_vol != v) { ind_drop(); ind_vol = v; }
    if (ind_blk[k] != blk) {
        if (!ind_put(k)) return 0;
        ind_blk[k] = 0;
        if (!bread(v, blk, ind[k])) return 0;
        ind_blk[k] = blk;
    }
    return (uint32_t*)ind[k];
}

// The physical block of logical block lb of a file; with create, the
// missing blocks (data and pointers) are allocated and counted in i_blocks.
// 0: a hole, or no room.
static uint32_t bmap(ext2_vol_t* v, ext2_inode_t* in, uint32_t lb, int create) {
    uint32_t ppb = v->ppb;
    if (lb < 12) {
        if (!in->i_block[lb] && create) {
            uint32_t b = alloc_block(v);
            if (!b) return 0;
            in->i_block[lb] = b;
            in->i_blocks += v->spb;
        }
        return in->i_block[lb];
    }
    lb -= 12;
    int levels, root;
    if (lb < ppb) { levels = 1; root = 12; }
    else {
        lb -= ppb;
        if (lb < ppb * ppb) { levels = 2; root = 13; }
        else {
            lb -= ppb * ppb;
            if (lb / ppb / ppb >= ppb) return 0;
            levels = 3; root = 14;
        }
    }
    if (!in->i_block[root]) {
        if (!create) return 0;
        uint32_t b = alloc_zeroed(v);
        if (!b) return 0;
        in->i_block[root] = b;
        in->i_blocks += v->spb;
    }
    uint32_t blk = in->i_block[root];
    for (int k = 0; k < levels; k++) {
        uint32_t div = 1;
        for (int j = k + 1; j < levels; j++) div *= ppb;
        uint32_t idx = (lb / div) % ppb;
        uint32_t* t = ind_get(v, k, blk);
        if (!t) return 0;
        uint32_t next = t[idx];
        if (!next) {
            if (!create) return 0;
            next = (k == levels - 1) ? alloc_block(v) : alloc_zeroed(v);
            if (!next) return 0;
            t = ind_get(v, k, blk);
            if (!t) return 0;
            t[idx] = next;
            ind_dirty[k] = 1;
            in->i_blocks += v->spb;
        }
        blk = next;
    }
    return blk;
}

// Frees a block and, for an indirect one (level > 0), everything below it
static void free_tree(ext2_vol_t* v, uint32_t b, int level) {
    if (!b || b >= v->sb.s_blocks_count) return;
    if (level > 0) {
        uint32_t* t = (uint32_t*)treeb[level - 1];
        if (bread(v, b, t))
            for (uint32_t i = 0; i < v->ppb; i++) if (t[i]) free_tree(v, t[i], level - 1);
    }
    free_block(v, b);
}

// Gives back every block of a file: it becomes empty
static void truncate(ext2_vol_t* v, ext2_inode_t* in) {
    ind_drop();
    // A short symbolic link ("fast") keeps its target in i_block itself:
    // those bytes are not block numbers
    if (IS_LNK(in) && in->i_blocks == 0) {
        for (int i = 0; i < 15; i++) in->i_block[i] = 0;
        in->i_size = 0;
        return;
    }
    for (int i = 0; i < 12; i++) free_tree(v, in->i_block[i], 0);
    free_tree(v, in->i_block[12], 1);
    free_tree(v, in->i_block[13], 2);
    free_tree(v, in->i_block[14], 3);
    for (int i = 0; i < 15; i++) in->i_block[i] = 0;
    in->i_blocks = 0;
    in->i_size = 0;
}

// Reads len bytes from offset (already inside the file); holes read as zeros
static int read_data(ext2_vol_t* v, ext2_inode_t* in, uint32_t pos, uint8_t* dest, uint32_t len) {
    uint32_t end = pos + len;
    while (pos < end) {
        uint32_t lb = pos / v->bsize, in_blk = pos % v->bsize;
        uint32_t n = v->bsize - in_blk;
        if (n > end - pos) n = end - pos;
        uint32_t p = bmap(v, in, lb, 0);
        if (!p) mzero(dest, n);
        else if (in_blk == 0 && n == v->bsize) { if (!bread(v, p, dest)) return 0; }
        else { if (!bread(v, p, datab)) return 0; mcopy(dest, datab + in_blk, n); }
        dest += n; pos += n;
    }
    return 1;
}

// Writes a whole (empty) file's contents
static int write_data(ext2_vol_t* v, ext2_inode_t* in, const char* data, uint32_t size) {
    uint32_t nb = (size + v->bsize - 1) / v->bsize;
    for (uint32_t lb = 0; lb < nb; lb++) {
        uint32_t p = bmap(v, in, lb, 1);
        if (!p) return 0;
        uint32_t off = lb * v->bsize, n = size - off;
        if (n >= v->bsize && data) { if (!bwrite(v, p, data + off)) return 0; }
        else {
            mzero(datab, v->bsize);
            if (data) mcopy(datab, data + off, n < v->bsize ? n : v->bsize);
            if (!bwrite(v, p, datab)) return 0;
        }
    }
    in->i_size = size;
    return 1;
}

// ---------------------------------------------------------------- directories
static int ent_ok(ext2_vol_t* v, uint32_t off, const ext2_dir_entry_t* e) {
    return e->rec_len >= 8 && (e->rec_len & 3) == 0 && off + e->rec_len <= v->bsize &&
           8u + e->name_len <= e->rec_len;
}

static int name_is(const ext2_dir_entry_t* e, const char* name, uint32_t len) {
    if (e->name_len != len) return 0;
    const char* n = (const char*)(e + 1);
    for (uint32_t i = 0; i < len; i++) if (n[i] != name[i]) return 0;
    return 1;
}

static uint32_t dir_blocks(ext2_vol_t* v, const ext2_inode_t* d) {
    return (d->i_size + v->bsize - 1) / v->bsize;
}

// The type in the last entry lookup found (7 a symbolic link; 0 when the
// volume does not record types)
static uint8_t found_type;

// The inode of name in directory dino; 0 if not there
static uint32_t lookup(ext2_vol_t* v, uint32_t dino, const char* name, uint32_t len) {
    ext2_inode_t d;
    if (!read_inode(v, dino, &d) || !IS_DIR(&d)) return 0;
    uint32_t nb = dir_blocks(v, &d);
    for (uint32_t lb = 0; lb < nb; lb++) {
        uint32_t p = bmap(v, &d, lb, 0);
        if (!p || !bread(v, p, dirb)) continue;
        for (uint32_t off = 0; off + 8 <= v->bsize; ) {
            ext2_dir_entry_t* e = (ext2_dir_entry_t*)(dirb + off);
            if (!ent_ok(v, off, e)) break;
            if (e->inode && name_is(e, name, len)) { found_type = e->file_type; return e->inode; }
            off += e->rec_len;
        }
    }
    return 0;
}

// The directory entry's type for an inode: 1 file, 2 directory, 7 link
static int ent_type(const ext2_inode_t* in) {
    return IS_DIR(in) ? 2 : IS_LNK(in) ? 7 : 1;
}

// Points the existing entry name in directory dino at another inode
// (rename over a file, a moved directory's ".."); 0 if it is not there
static int dir_set(ext2_vol_t* v, uint32_t dino, const char* name, uint32_t len, uint32_t ino, int type) {
    ext2_inode_t d;
    if (!read_inode(v, dino, &d) || !IS_DIR(&d)) return 0;
    uint32_t nb = dir_blocks(v, &d);
    for (uint32_t lb = 0; lb < nb; lb++) {
        uint32_t p = bmap(v, &d, lb, 0);
        if (!p || !bread(v, p, dirb)) continue;
        for (uint32_t off = 0; off + 8 <= v->bsize; ) {
            ext2_dir_entry_t* e = (ext2_dir_entry_t*)(dirb + off);
            if (!ent_ok(v, off, e)) break;
            if (e->inode && name_is(e, name, len)) {
                e->inode = ino;
                if (v->sb.s_feature_incompat & FEAT_INCOMPAT_FILETYPE) e->file_type = (uint8_t)type;
                return bwrite(v, p, dirb);
            }
            off += e->rec_len;
        }
    }
    return 0;
}

static void ent_fill(ext2_vol_t* v, ext2_dir_entry_t* e, uint32_t ino, const char* name, uint32_t len, int type) {
    e->inode = ino;
    e->name_len = (uint8_t)len;
    e->file_type = (v->sb.s_feature_incompat & FEAT_INCOMPAT_FILETYPE) ? (uint8_t)type : 0;
    mcopy(e + 1, name, len);
}

// Adds name -> ino to directory dino: in the first gap large enough, or in
// a new block at the end
static int dir_add(ext2_vol_t* v, uint32_t dino, const char* name, uint32_t len, uint32_t ino, int type) {
    ext2_inode_t d;
    if (!read_inode(v, dino, &d) || !IS_DIR(&d)) return 0;
    uint32_t need = (8 + len + 3) & ~3u;
    uint32_t nb = dir_blocks(v, &d);
    int done = 0;
    for (uint32_t lb = 0; lb < nb && !done; lb++) {
        uint32_t p = bmap(v, &d, lb, 0);
        if (!p || !bread(v, p, dirb)) continue;
        for (uint32_t off = 0; off + 8 <= v->bsize; ) {
            ext2_dir_entry_t* e = (ext2_dir_entry_t*)(dirb + off);
            if (!ent_ok(v, off, e)) break;
            if (!e->inode && e->rec_len >= need) {
                ent_fill(v, e, ino, name, len, type);
                done = 1;
            } else if (e->inode) {
                uint32_t real = (8 + e->name_len + 3) & ~3u;
                if (e->rec_len >= real + need) {
                    ext2_dir_entry_t* n = (ext2_dir_entry_t*)(dirb + off + real);
                    n->rec_len = (uint16_t)(e->rec_len - real);
                    e->rec_len = (uint16_t)real;
                    ent_fill(v, n, ino, name, len, type);
                    done = 1;
                }
            }
            if (done) { if (!bwrite(v, p, dirb)) return 0; break; }
            off += e->rec_len;
        }
    }
    if (!done) {                                  // no room: one more block
        uint32_t p = bmap(v, &d, nb, 1);
        if (!p) return 0;
        mzero(dirb, v->bsize);
        ext2_dir_entry_t* e = (ext2_dir_entry_t*)dirb;
        e->rec_len = (uint16_t)v->bsize;
        ent_fill(v, e, ino, name, len, type);
        if (!bwrite(v, p, dirb)) return 0;
        d.i_size = (nb + 1) * v->bsize;
    }
    // An htree index would not know the new name: the directory goes back
    // to being a plain list, which every ext2 reader understands
    d.i_flags &= ~INDEX_FL;
    d.i_mtime = d.i_ctime = unix_time_now();
    return write_inode(v, dino, &d, 0);
}

// Removes name from directory dino: its inode, 0 if it was not there
static uint32_t dir_remove(ext2_vol_t* v, uint32_t dino, const char* name, uint32_t len) {
    ext2_inode_t d;
    if (!read_inode(v, dino, &d) || !IS_DIR(&d)) return 0;
    uint32_t nb = dir_blocks(v, &d);
    for (uint32_t lb = 0; lb < nb; lb++) {
        uint32_t p = bmap(v, &d, lb, 0);
        if (!p || !bread(v, p, dirb)) continue;
        int prev = -1;
        for (uint32_t off = 0; off + 8 <= v->bsize; ) {
            ext2_dir_entry_t* e = (ext2_dir_entry_t*)(dirb + off);
            if (!ent_ok(v, off, e)) break;
            if (e->inode && name_is(e, name, len)) {
                uint32_t ino = e->inode;
                // The previous entry swallows it; the first of a block stays,
                // empty (inode 0), to keep the block's chain whole
                if (prev >= 0) ((ext2_dir_entry_t*)(dirb + prev))->rec_len += e->rec_len;
                else e->inode = 0;
                if (!bwrite(v, p, dirb)) return 0;
                d.i_flags &= ~INDEX_FL;
                d.i_mtime = d.i_ctime = unix_time_now();
                write_inode(v, dino, &d, 0);
                return ino;
            }
            prev = (int)off;
            off += e->rec_len;
        }
    }
    return 0;
}

// ---------------------------------------------------------------- symbolic links
// A target shorter than 60 bytes lives in i_block itself (a "fast" link,
// as Linux writes them); a longer one in a data block
static int read_link(ext2_vol_t* v, ext2_inode_t* in, char* out, uint32_t max) {
    uint32_t n = in->i_size;
    if (!IS_LNK(in) || n == 0 || n >= max) return -1;
    if (in->i_blocks == 0) { if (n >= 60) return -1; mcopy(out, in->i_block, n); }
    else if (!read_data(v, in, 0, (uint8_t*)out, n)) return -1;
    out[n] = '\0';
    return (int)n;
}

// ---------------------------------------------------------------- paths
// Walks p from directory ino (from the root if p starts with "/"). Every
// symbolic link on the way is followed, relative to the directory holding
// it; the last name only if follow. ".." is the directories' own entry.
// LINK_HOPS links at most in one path, so a loop ends.
static char link_buf[LINK_HOPS + 1][LINK_LEN + 1];
static int link_hops;

static uint32_t walk(ext2_vol_t* v, uint32_t ino, const char* p, int follow, int depth) {
    if (*p == '/') ino = 2;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        uint32_t len = 0;
        while (p[len] && p[len] != '/') len++;
        if (len > 255) return 0;
        uint32_t next = lookup(v, ino, p, len);
        if (!next) return 0;
        uint8_t type = found_type;
        p += len;
        // "name/" is followed too, as on Linux; a recorded type other than
        // a link spares reading the inode
        int last = (*p == '\0');
        if ((!last || follow) && (type == 7 || type == 0)) {
            ext2_inode_t in;
            if (!read_inode(v, next, &in)) return 0;
            if (IS_LNK(&in)) {
                if (++link_hops > LINK_HOPS || depth >= LINK_HOPS) return 0;
                char* t = link_buf[depth];
                if (read_link(v, &in, t, LINK_LEN + 1) < 0) return 0;
                next = walk(v, ino, t, 1, depth + 1);
                if (!next) return 0;
            }
        }
        ino = next;
    }
    return ino;
}

// The inode a path names, following every symbolic link
static uint32_t resolve(ext2_vol_t* v, const char* path) {
    if (!v->mounted || !path || path[0] != '/') return 0;
    link_hops = 0;
    return walk(v, 2, path, 1, 0);
}

// The same, but a link as the last name is the link itself (lstat, unlink)
static uint32_t resolve_nofollow(ext2_vol_t* v, const char* path) {
    if (!v->mounted || !path || path[0] != '/') return 0;
    link_hops = 0;
    return walk(v, 2, path, 0, 0);
}

// "/a/b/c" -> parent "/a/b", name "c". 0 for "/" or an empty name.
static int split(const char* path, char* parent, char* name, uint32_t* nlen) {
    uint32_t len = 0, last = 0;
    while (path[len]) len++;
    while (len > 1 && path[len - 1] == '/') len--;            // "a/b/" is "a/b"
    if (len >= 256 || path[0] != '/') return 0;
    for (uint32_t i = 0; i < len; i++) if (path[i] == '/') last = i;
    *nlen = len - last - 1;
    if (*nlen == 0) return 0;
    for (uint32_t i = 0; i < *nlen; i++) name[i] = path[last + 1 + i];
    name[*nlen] = '\0';
    if (last == 0) { parent[0] = '/'; parent[1] = '\0'; }
    else { for (uint32_t i = 0; i < last; i++) parent[i] = path[i]; parent[last] = '\0'; }
    return 1;
}

// ---------------------------------------------------------------- sync
static int sync_nolock(ext2_vol_t* v) {
    if (!v->mounted) return 0;
    int ok = ind_drop();
    if (!bm_flush(v)) ok = 0;
    if (v->gd_dirty_lo <= v->gd_dirty_hi) {
        for (uint32_t b = v->gd_dirty_lo; b <= v->gd_dirty_hi; b++)
            if (!bwrite(v, v->sb.s_first_data_block + 1 + b, (uint8_t*)v->gd + b * v->bsize)) ok = 0;
        v->gd_dirty_lo = 1; v->gd_dirty_hi = 0;
    }
    if (v->sb_dirty) {
        v->sb.s_wtime = unix_time_now();
        if (!sec_write(v, 2, (uint8_t*)&v->sb) || !sec_write(v, 3, (uint8_t*)&v->sb + 512)) ok = 0;
        v->sb_dirty = 0;
    }
    if (!blk_flush(v->disk)) ok = 0;
    return ok;
}

int ext2v_sync(ext2_vol_t* v) { lock(); int r = sync_nolock(v); unlock(); return r; }

// ---------------------------------------------------------------- mount
static void unmount_nolock(ext2_vol_t* v) {
    if (v->mounted) sync_nolock(v);
    if (ind_vol == v) { ind_vol = 0; for (int k = 0; k < 3; k++) { ind_blk[k] = 0; ind_dirty[k] = 0; } }
    if (v->gd) kfree(v->gd);
    if (v->bm) kfree(v->bm);
    mzero(v, sizeof(*v));
    v->gd_dirty_lo = 1;
}

void ext2v_unmount(ext2_vol_t* v) { lock(); unmount_nolock(v); unlock(); }

static int mount_nolock(ext2_vol_t* v, int disk, uint32_t start, uint32_t sectors) {
    unmount_nolock(v);
    v->disk = disk; v->start = start; v->sectors = sectors;
    if (!sec_read(v, 2, (uint8_t*)&v->sb) || !sec_read(v, 3, (uint8_t*)&v->sb + 512)) return 0;
    ext2_superblock_t* s = &v->sb;
    if (s->s_magic != EXT2_MAGIC || s->s_log_block_size > 2 || !s->s_blocks_per_group || !s->s_inodes_per_group) return 0;
    if (s->s_rev_level >= 1 && (s->s_feature_incompat & ~FEAT_INCOMPAT_FILETYPE)) {
        print_term("ext2: the volume uses features this driver does not know (ext3/ext4?)");
        return 0;
    }
    v->bsize = 1024u << s->s_log_block_size;
    v->spb = v->bsize / 512;
    v->ppb = v->bsize / 4;
    v->isize = (s->s_rev_level >= 1) ? s->s_inode_size : 128;
    if (s->s_rev_level < 1) s->s_first_ino = 11;
    if (v->isize < 128 || v->isize > 512 || (v->isize & (v->isize - 1))) return 0;
    if ((uint64_t)s->s_blocks_count * v->spb > sectors) return 0;    // larger than its place
    v->groups = (s->s_blocks_count - s->s_first_data_block + s->s_blocks_per_group - 1) / s->s_blocks_per_group;
    v->desc_blocks = (v->groups * 32 + v->bsize - 1) / v->bsize;
    v->gd = (ext2_bg_desc_t*)kmalloc(v->desc_blocks * v->bsize);
    v->bm = (uint8_t*)kmalloc(v->bsize);
    if (!v->gd || !v->bm) { unmount_nolock(v); return 0; }
    for (uint32_t b = 0; b < v->desc_blocks; b++)
        if (!bread(v, s->s_first_data_block + 1 + b, (uint8_t*)v->gd + b * v->bsize)) { unmount_nolock(v); return 0; }
    v->gd_dirty_lo = 1; v->gd_dirty_hi = 0;
    v->mounted = 1;
    return 1;
}

int ext2v_mount(ext2_vol_t* v, int disk, uint32_t start, uint32_t sectors) {
    lock(); int r = mount_nolock(v, disk, start, sectors); unlock(); return r;
}

// ---------------------------------------------------------------- reading
static int file_inode(ext2_vol_t* v, const char* path, ext2_inode_t* in) {
    uint32_t ino = resolve(v, path);
    return ino && read_inode(v, ino, in) && IS_REG(in);
}

uint32_t ext2_resolve_path(const char* path) {
    lock(); uint32_t r = resolve(&ext2_root, path); ind_drop(); unlock(); return r;
}

ext2_inode_t ext2_get_inode_struct(uint32_t ino) {
    ext2_inode_t in;
    lock();
    if (!ext2_root.mounted || !read_inode(&ext2_root, ino, &in)) mzero(&in, sizeof(in));
    unlock();
    return in;
}

int ext2_read_file(const char* path, char* dest, int max, uint32_t* size) {
    ext2_vol_t* v = &ext2_root;
    ext2_inode_t in;
    lock();
    int ok = file_inode(v, path, &in);
    if (ok) {
        if (size) *size = in.i_size;
        uint32_t n = in.i_size;
        if (max > 0) {
            if (n > (uint32_t)max) n = (uint32_t)max;
            ok = read_data(v, &in, 0, (uint8_t*)dest, n);
            if (ok && n < (uint32_t)max) dest[n] = '\0';
        }
    }
    ind_drop();
    unlock();
    return ok;
}

int ext2_read_range(const char* path, uint32_t offset, uint8_t* dest, uint32_t len, uint32_t* got) {
    ext2_vol_t* v = &ext2_root;
    ext2_inode_t in;
    *got = 0;
    lock();
    int ok = file_inode(v, path, &in);
    if (ok && offset < in.i_size && len) {
        if (len > in.i_size - offset) len = in.i_size - offset;
        ok = read_data(v, &in, offset, dest, len);
        if (ok) *got = len;
    }
    ind_drop();
    unlock();
    return ok;
}

int ext2_list_dir(const char* path, char* names, int stride, int max) {
    ext2_vol_t* v = &ext2_root;
    ext2_inode_t d;
    lock();
    uint32_t ino = resolve(v, path);
    int count = -1;
    if (ino && read_inode(v, ino, &d) && IS_DIR(&d)) {
        count = 0;
        uint32_t nb = dir_blocks(v, &d);
        for (uint32_t lb = 0; lb < nb && count < max; lb++) {
            uint32_t p = bmap(v, &d, lb, 0);
            if (!p || !bread(v, p, dirb)) continue;
            for (uint32_t off = 0; off + 8 <= v->bsize && count < max; ) {
                ext2_dir_entry_t* e = (ext2_dir_entry_t*)(dirb + off);
                if (!ent_ok(v, off, e)) break;
                const char* nm = (const char*)(e + 1);
                int len = e->name_len;
                int dot = (len == 1 && nm[0] == '.') || (len == 2 && nm[0] == '.' && nm[1] == '.');
                if (e->inode && !dot) {
                    char* out = names + count * stride;
                    int k = 0;
                    for (; k < len && k < stride - 1; k++) out[k] = nm[k];
                    out[k] = '\0';
                    count++;
                }
                off += e->rec_len;
            }
        }
    }
    ind_drop();
    unlock();
    return count;
}

// ---------------------------------------------------------------- writing
static int write_file_nolock(ext2_vol_t* v, const char* path, const char* data, uint32_t size) {
    static char parent[256], name[256];
    uint32_t nlen;
    if (!v->mounted || !split(path, parent, name, &nlen)) return 0;
    uint32_t pino = resolve(v, parent);
    ext2_inode_t in;
    if (!pino || !read_inode(v, pino, &in) || !IS_DIR(&in)) return -2;
    uint32_t ino = lookup(v, pino, name, nlen);
    int fresh = 0;
    if (ino && (found_type == 7 || found_type == 0)) {
        // A symbolic link: write the file it names (none there: refused)
        if (!read_inode(v, ino, &in)) return 0;
        if (IS_LNK(&in) && !(ino = resolve(v, path))) return 0;
    }
    if (ino) {                                    // it exists: write over it
        if (!read_inode(v, ino, &in)) return 0;
        if (!IS_REG(&in)) return -1;
        truncate(v, &in);
    } else {
        v->goal = (pino - 1) / v->sb.s_inodes_per_group;
        ino = alloc_inode(v, 0);
        if (!ino) return 0;
        inode_init(&in, S_IFREG | 0644, 1);
        fresh = 1;
    }
    v->goal = (ino - 1) / v->sb.s_inodes_per_group;
    int ok = write_data(v, &in, data, size);
    if (!ok) truncate(v, &in);                    // the volume is full: no half files
    in.i_mtime = in.i_ctime = unix_time_now();
    ind_drop();                                   // the pointers reach the disk before the inode
    if (!write_inode(v, ino, &in, fresh)) return 0;
    if (fresh && !dir_add(v, pino, name, nlen, ino, 1)) {
        truncate(v, &in);
        in.i_links_count = 0;
        in.i_dtime = unix_time_now();
        write_inode(v, ino, &in, 0);
        free_inode(v, ino, 0);
        return 0;
    }
    return ok;
}

int ext2v_write_file(ext2_vol_t* v, const char* path, const char* data, uint32_t size) {
    lock();
    int r = write_file_nolock(v, path, data, size);
    if (v->mounted && !sync_nolock(v) && r == 1) r = 0;
    unlock();
    return r;
}

int ext2_write_file(const char* path, const char* data, uint32_t size) {
    return ext2v_write_file(&ext2_root, path, data, size);
}

static int mkdir_nolock(ext2_vol_t* v, const char* path) {
    static char parent[256], name[256];
    uint32_t nlen;
    if (!v->mounted || !split(path, parent, name, &nlen)) return 0;
    uint32_t pino = resolve(v, parent);
    ext2_inode_t in, par;
    if (!pino || !read_inode(v, pino, &par) || !IS_DIR(&par)) return -2;
    if (lookup(v, pino, name, nlen)) return -1;
    v->goal = (pino - 1) / v->sb.s_inodes_per_group;
    uint32_t ino = alloc_inode(v, 1);
    if (!ino) return 0;
    inode_init(&in, S_IFDIR | 0755, 2);
    uint32_t blk = bmap(v, &in, 0, 1);
    if (!blk) { free_inode(v, ino, 1); return 0; }
    mzero(dirb, v->bsize);
    ext2_dir_entry_t* dot = (ext2_dir_entry_t*)dirb;
    dot->rec_len = 12;
    ent_fill(v, dot, ino, ".", 1, 2);
    ext2_dir_entry_t* up = (ext2_dir_entry_t*)(dirb + 12);
    up->rec_len = (uint16_t)(v->bsize - 12);
    ent_fill(v, up, pino, "..", 2, 2);
    in.i_size = v->bsize;
    if (!bwrite(v, blk, dirb) || !write_inode(v, ino, &in, 1) ||
        !dir_add(v, pino, name, nlen, ino, 2)) {
        truncate(v, &in);
        in.i_links_count = 0;
        in.i_dtime = unix_time_now();
        write_inode(v, ino, &in, 0);
        free_inode(v, ino, 1);
        return 0;
    }
    // The new ".." is one more link to the parent
    if (read_inode(v, pino, &par)) { par.i_links_count++; write_inode(v, pino, &par, 0); }
    return 1;
}

int ext2v_make_directory(ext2_vol_t* v, const char* path) {
    lock();
    int r = mkdir_nolock(v, path);
    if (v->mounted) sync_nolock(v);
    unlock();
    return r;
}

int ext2_make_directory(const char* path) { return ext2v_make_directory(&ext2_root, path); }

// One link less; at none the inode and its blocks go back to the free ones.
// The deletion time marks it dead for ext2 and e2fsck.
static void drop_link(ext2_vol_t* v, uint32_t ino, ext2_inode_t* in) {
    int dir = IS_DIR(in);
    if (!dir && in->i_links_count > 1) {
        in->i_links_count--;
        in->i_ctime = unix_time_now();
        write_inode(v, ino, in, 0);
        return;
    }
    truncate(v, in);
    in->i_links_count = 0;
    in->i_dtime = unix_time_now();
    write_inode(v, ino, in, 0);
    free_inode(v, ino, dir);
}

int ext2_delete_file(const char* path) {
    ext2_vol_t* v = &ext2_root;
    static char parent[256], name[256];
    uint32_t nlen;
    ext2_inode_t in;
    int r = 0;
    lock();
    if (v->mounted && split(path, parent, name, &nlen)) {
        uint32_t pino = resolve(v, parent);
        uint32_t ino = pino ? lookup(v, pino, name, nlen) : 0;
        if (ino && read_inode(v, ino, &in)) {
            if (IS_DIR(&in)) r = -1;
            else if (dir_remove(v, pino, name, nlen) == ino) { drop_link(v, ino, &in); r = 1; }
        }
        sync_nolock(v);
    }
    unlock();
    return r;
}

// Deletes a directory with everything inside it. One directory block per
// level comes from the heap: the recursion cannot share a static buffer.
static void wipe(ext2_vol_t* v, uint32_t ino, int depth) {
    ext2_inode_t in;
    if (!read_inode(v, ino, &in)) return;
    if (IS_DIR(&in) && depth < 64) {
        uint8_t* blk = (uint8_t*)kmalloc(v->bsize);
        if (blk) {
            uint32_t nb = dir_blocks(v, &in);
            for (uint32_t lb = 0; lb < nb; lb++) {
                uint32_t p = bmap(v, &in, lb, 0);
                if (!p || !bread(v, p, blk)) continue;
                for (uint32_t off = 0; off + 8 <= v->bsize; ) {
                    ext2_dir_entry_t* e = (ext2_dir_entry_t*)(blk + off);
                    if (!ent_ok(v, off, e)) break;
                    const char* nm = (const char*)(e + 1);
                    int dot = (e->name_len == 1 && nm[0] == '.') ||
                              (e->name_len == 2 && nm[0] == '.' && nm[1] == '.');
                    if (e->inode && !dot) {
                        ext2_inode_t child;
                        if (read_inode(v, e->inode, &child)) {
                            if (IS_DIR(&child)) wipe(v, e->inode, depth + 1);
                            else drop_link(v, e->inode, &child);
                        }
                    }
                    off += e->rec_len;
                }
            }
            kfree(blk);
        }
        if (!read_inode(v, ino, &in)) return;
    }
    drop_link(v, ino, &in);
}

int ext2_remove_directory(const char* path) {
    ext2_vol_t* v = &ext2_root;
    static char parent[256], name[256];
    uint32_t nlen;
    ext2_inode_t in, par;
    int r = 0;
    lock();
    if (v->mounted && split(path, parent, name, &nlen)) {
        uint32_t pino = resolve(v, parent);
        uint32_t ino = pino ? lookup(v, pino, name, nlen) : 0;
        if (ino && ino != 2 && read_inode(v, ino, &in)) {
            if (!IS_DIR(&in)) r = -1;
            else if (dir_remove(v, pino, name, nlen) == ino) {
                wipe(v, ino, 0);
                // Its ".." no longer points at the parent
                if (read_inode(v, pino, &par) && par.i_links_count > 2) {
                    par.i_links_count--;
                    write_inode(v, pino, &par, 0);
                }
                r = 1;
            }
        }
        sync_nolock(v);
    }
    unlock();
    return r;
}

// ---------------------------------------------------------------- links
static uint32_t slen(const char* s) { uint32_t n = 0; while (s[n]) n++; return n; }

// A second name for a file (a hard link): one more link on the same inode.
// Not for directories, as on Linux. 1; -1 a directory, -2 no parent,
// -3 the new name exists, 0 old not found or no room.
int ext2_link(const char* oldp, const char* newp) {
    ext2_vol_t* v = &ext2_root;
    static char parent[256], name[256];
    uint32_t nlen;
    ext2_inode_t in, par;
    int r = 0;
    lock();
    uint32_t ino = resolve_nofollow(v, oldp);
    if (!ino || !read_inode(v, ino, &in)) r = 0;
    else if (IS_DIR(&in)) r = -1;
    else if (!split(newp, parent, name, &nlen)) r = 0;
    else {
        uint32_t pino = resolve(v, parent);
        if (!pino || !read_inode(v, pino, &par) || !IS_DIR(&par)) r = -2;
        else if (lookup(v, pino, name, nlen)) r = -3;
        else if (in.i_links_count < 65000 && dir_add(v, pino, name, nlen, ino, ent_type(&in))) {
            in.i_links_count++;
            in.i_ctime = unix_time_now();
            r = write_inode(v, ino, &in, 0) ? 1 : 0;
        }
    }
    if (v->mounted) sync_nolock(v);
    unlock();
    return r;
}

// A symbolic link at linkp holding target (any text: it is read only when
// the link is followed). 1; -2 no parent, -3 the name exists, 0 otherwise.
int ext2v_symlink(ext2_vol_t* v, const char* target, const char* linkp) {
    static char parent[256], name[256];
    uint32_t nlen, tlen = target ? slen(target) : 0;
    ext2_inode_t in, par;
    int r = 0;
    if (tlen == 0 || tlen > LINK_LEN) return 0;
    lock();
    if (v->mounted && split(linkp, parent, name, &nlen)) {
        uint32_t pino = resolve(v, parent);
        if (!pino || !read_inode(v, pino, &par) || !IS_DIR(&par)) r = -2;
        else if (lookup(v, pino, name, nlen)) r = -3;
        else {
            v->goal = (pino - 1) / v->sb.s_inodes_per_group;
            uint32_t ino = alloc_inode(v, 0);
            if (ino) {
                inode_init(&in, S_IFLNK | 0777, 1);
                int ok = 1;
                if (tlen < 60) { mcopy(in.i_block, target, tlen); in.i_size = tlen; }
                else ok = write_data(v, &in, target, tlen);
                ind_drop();
                if (ok && write_inode(v, ino, &in, 1) && dir_add(v, pino, name, nlen, ino, 7)) r = 1;
                else {
                    truncate(v, &in);
                    in.i_links_count = 0;
                    in.i_dtime = unix_time_now();
                    write_inode(v, ino, &in, 0);
                    free_inode(v, ino, 0);
                }
            }
        }
        sync_nolock(v);
    }
    unlock();
    return r;
}

int ext2_symlink(const char* target, const char* linkp) { return ext2v_symlink(&ext2_root, target, linkp); }

// The target a symbolic link holds, as text: its length, -1 if path is not
// a link
int ext2_readlink(const char* path, char* buf, uint32_t max) {
    ext2_vol_t* v = &ext2_root;
    ext2_inode_t in;
    int r = -1;
    lock();
    uint32_t ino = resolve_nofollow(v, path);
    if (ino && read_inode(v, ino, &in) && IS_LNK(&in)) {
        static char t[LINK_LEN + 1];
        int n = read_link(v, &in, t, sizeof(t));
        if (n >= 0 && (uint32_t)n < max) { mcopy(buf, t, (uint32_t)n + 1); r = n; }
    }
    ind_drop();
    unlock();
    return r;
}

// What a path names without following a last link: type 0 file, 1
// directory, 2 symbolic link; its size and links. 0, or -1 if not there.
int ext2_lstat(const char* path, int* type, uint32_t* size, uint32_t* links) {
    ext2_vol_t* v = &ext2_root;
    ext2_inode_t in;
    int r = -1;
    lock();
    uint32_t ino = resolve_nofollow(v, path);
    if (ino && read_inode(v, ino, &in)) {
        if (type) *type = IS_DIR(&in) ? 1 : IS_LNK(&in) ? 2 : 0;
        if (size) *size = in.i_size;
        if (links) *links = in.i_links_count;
        r = 0;
    }
    ind_drop();
    unlock();
    return r;
}

// Gives a file, link or directory a new name, in the same directory or
// another one, without copying: the new entry points at the same inode and
// the old one goes. A file already at the new name is replaced (its link
// goes); a directory there, or a directory moved into itself, is refused.
// A moved directory's ".." follows it. 1; -1 the new name is a directory
// (or a directory over a file), -2 no parent, -4 into itself, 0 otherwise.
int ext2_rename(const char* oldp, const char* newp) {
    ext2_vol_t* v = &ext2_root;
    static char opar[256], oname[256], npar[256], nname[256];
    uint32_t olen, nlen;
    ext2_inode_t in, ex, d;
    int r = 0;
    lock();
    if (!v->mounted || !split(oldp, opar, oname, &olen) || !split(newp, npar, nname, &nlen)) goto out;
    uint32_t opino = resolve(v, opar);
    uint32_t ino = opino ? lookup(v, opino, oname, olen) : 0;
    if (!ino || !read_inode(v, ino, &in)) goto out;
    uint32_t npino = resolve(v, npar);
    if (!npino || !read_inode(v, npino, &d) || !IS_DIR(&d)) { r = -2; goto out; }
    if (npino == opino && olen == nlen) {
        uint32_t i = 0;
        while (i < olen && oname[i] == nname[i]) i++;
        if (i == olen) { r = 1; goto out; }                  // the same name
    }
    if (IS_DIR(&in)) {
        // Walk up from the new parent: meeting the directory itself means
        // it would go inside itself
        uint32_t x = npino;
        for (int k = 0; k < 4096; k++) {
            if (x == ino) { r = -4; goto out; }
            if (x == 2) break;
            x = lookup(v, x, "..", 2);
            if (!x) goto out;
        }
    }
    uint32_t old_there = lookup(v, npino, nname, nlen);
    if (old_there == ino) {                                  // two names of one file
        if (dir_remove(v, opino, oname, olen) == ino) { drop_link(v, ino, &in); r = 1; }
        goto out;
    }
    if (old_there) {
        if (!read_inode(v, old_there, &ex)) goto out;
        if (IS_DIR(&ex) || IS_DIR(&in)) { r = -1; goto out; }
        if (!dir_set(v, npino, nname, nlen, ino, ent_type(&in))) goto out;
        drop_link(v, old_there, &ex);
    } else if (!dir_add(v, npino, nname, nlen, ino, ent_type(&in))) goto out;
    if (dir_remove(v, opino, oname, olen) != ino) goto out;
    if (IS_DIR(&in) && npino != opino) {
        // Its ".." now names the new parent: one link moves across
        dir_set(v, ino, "..", 2, npino, 2);
        if (read_inode(v, opino, &d) && d.i_links_count > 2) { d.i_links_count--; write_inode(v, opino, &d, 0); }
        if (read_inode(v, npino, &d)) { d.i_links_count++; write_inode(v, npino, &d, 0); }
    }
    if (read_inode(v, ino, &in)) { in.i_ctime = unix_time_now(); write_inode(v, ino, &in, 0); }
    r = 1;
out:
    if (v->mounted) sync_nolock(v);
    unlock();
    return r;
}

// Counts the free blocks and inodes in every bitmap and puts the counters
// right where they are wrong. Two block reads per group: cheap for the disk
// in memory (whose image comes from tools on another computer), too slow to
// do at every start on a large hard disk, whose counters this driver keeps.
// Returns how many counters it fixed.
int ext2v_recount(ext2_vol_t* v) {
    int fixed = 0;
    lock();
    if (v->mounted) {
        uint32_t tb = 0, ti = 0;
        for (uint32_t g = 0; g < v->groups; g++) {
            ext2_bg_desc_t* d = &v->gd[g];
            uint32_t fb = 0, fi = 0, n = group_blocks(v, g);
            if (!bm_load(v, d->bg_block_bitmap)) continue;
            for (uint32_t i = 0; i < n; i++) if (!(v->bm[i / 8] & (1 << (i % 8)))) fb++;
            if (!bm_load(v, d->bg_inode_bitmap)) continue;
            for (uint32_t i = 0; i < v->sb.s_inodes_per_group; i++) if (!(v->bm[i / 8] & (1 << (i % 8)))) fi++;
            if (d->bg_free_blocks_count != fb || d->bg_free_inodes_count != fi) {
                d->bg_free_blocks_count = (uint16_t)fb;
                d->bg_free_inodes_count = (uint16_t)fi;
                gd_touch(v, g);
                fixed++;
            }
            tb += fb; ti += fi;
        }
        if (v->sb.s_free_blocks_count != tb || v->sb.s_free_inodes_count != ti) {
            v->sb.s_free_blocks_count = tb;
            v->sb.s_free_inodes_count = ti;
            v->sb_dirty = 1;
            fixed++;
        }
        if (fixed) sync_nolock(v);
    }
    unlock();
    return fixed;
}

int ext2_mount(int disk, uint32_t start, uint32_t sectors) {
    return ext2v_mount(&ext2_root, disk, start, sectors);
}

// ---------------------------------------------------------------- formatting
// Groups 0, 1 and the powers of 3, 5 and 7 keep a copy of the superblock
// and of the descriptors (sparse_super)
static int has_super(uint32_t g) {
    if (g <= 1) return 1;
    for (uint32_t p = 3; p <= 7; p += 2) {
        uint32_t x = p;
        while (x < g) x *= p;
        if (x == g) return 1;
    }
    return 0;
}

static uint32_t fmt_overhead(uint32_t g, uint32_t desc_blocks, uint32_t itb) {
    return (has_super(g) ? 1 + desc_blocks : 0) + 2 + itb;
}

uint32_t ext2_format_begin(ext2_vol_t* v, int disk, uint32_t start, uint32_t sectors, const char* label) {
    lock();
    unmount_nolock(v);
    // Large volumes get 4 KB blocks (fewer groups, files up to 4 GB), small
    // ones 1 KB (less space lost in the last block of each file)
    uint32_t bsize = (sectors >= 1048576u) ? 4096 : 1024;      // 512 MB
    uint32_t spb = bsize / 512, blocks = sectors / spb, first = (bsize == 1024);
    uint32_t bpg = 8 * bsize;
    if (blocks < 2048) { unlock(); return 0; }
    uint32_t groups = (blocks - first + bpg - 1) / bpg;
    // Inodes: one per 16 KB, at most 512 thousand (their tables must be
    // cleared now: a few tens of MB, not gigabytes). A multiple of the
    // inodes in one block, so the tables fill whole blocks.
    uint32_t kb = blocks * (bsize / 1024);
    uint32_t want = kb / 16;
    if (want > 524288u) want = 524288u;
    uint32_t ipb = bsize / 128;
    uint32_t ipg, itb, desc_blocks;
    for (;;) {
        desc_blocks = (groups * 32 + bsize - 1) / bsize;
        ipg = (want + groups - 1) / groups;
        ipg = (ipg + ipb - 1) / ipb * ipb;
        if (ipg < ipb) ipg = ipb;
        if (ipg > bpg) ipg = bpg;
        itb = ipg / ipb;
        // The last group must hold its own tables and some room besides
        uint32_t last = blocks - first - (groups - 1) * bpg;
        if (groups > 1 && last < fmt_overhead(groups - 1, desc_blocks, itb) + 64) {
            groups--;
            blocks = first + groups * bpg;
            continue;
        }
        break;
    }
    if (fmt_overhead(0, desc_blocks, itb) + 64 > blocks) { unlock(); return 0; }

    v->disk = disk; v->start = start; v->sectors = sectors;
    v->bsize = bsize; v->spb = spb; v->ppb = bsize / 4;
    v->groups = groups; v->isize = 128; v->desc_blocks = desc_blocks;
    v->gd = (ext2_bg_desc_t*)kmalloc(desc_blocks * bsize);
    v->bm = (uint8_t*)kmalloc(bsize);
    if (!v->gd || !v->bm) { unmount_nolock(v); unlock(); return 0; }
    mzero(v->gd, desc_blocks * bsize);

    ext2_superblock_t* s = &v->sb;
    mzero(s, sizeof(*s));
    s->s_blocks_count = blocks;
    s->s_r_blocks_count = blocks / 20;
    s->s_first_data_block = first;
    s->s_log_block_size = s->s_log_frag_size = (bsize == 4096) ? 2 : 0;
    s->s_blocks_per_group = s->s_frags_per_group = bpg;
    s->s_inodes_per_group = ipg;
    s->s_inodes_count = ipg * groups;
    s->s_wtime = s->s_lastcheck = unix_time_now();
    s->s_max_mnt_count = 0xFFFF;
    s->s_magic = EXT2_MAGIC;
    s->s_state = 1;                       // clean
    s->s_errors = 1;                      // continue
    s->s_rev_level = 1;
    s->s_first_ino = 11;
    s->s_inode_size = 128;
    s->s_feature_incompat = FEAT_INCOMPAT_FILETYPE;
    s->s_feature_ro_compat = FEAT_RO_SPARSE_SUPER;
    uint32_t seed = system_ticks * 2654435761u ^ s->s_wtime;
    for (int i = 0; i < 16; i++) { seed = seed * 1103515245u + 12345u; s->s_uuid[i] = (uint8_t)(seed >> 16); }
    s->s_uuid[6] = (uint8_t)((s->s_uuid[6] & 0x0F) | 0x40);   // a random (version 4) UUID
    s->s_uuid[8] = (uint8_t)((s->s_uuid[8] & 0x3F) | 0x80);
    for (int i = 0; label && label[i] && i < 16; i++) s->s_volume_name[i] = label[i];

    uint32_t free_b = 0, free_i = 0;
    for (uint32_t g = 0; g < groups; g++) {
        uint32_t base = first + g * bpg;
        uint32_t o = base + (has_super(g) ? 1 + desc_blocks : 0);
        ext2_bg_desc_t* d = &v->gd[g];
        d->bg_block_bitmap = o;
        d->bg_inode_bitmap = o + 1;
        d->bg_inode_table = o + 2;
        d->bg_free_blocks_count = (uint16_t)(group_blocks(v, g) - (o + 2 + itb - base));
        d->bg_free_inodes_count = (uint16_t)ipg;
        if (g == 0) {
            // The root directory and lost+found: a block each, right after
            // the inode table; inodes 1-10 are reserved, 11 is lost+found
            v->fmt_root_blk = o + 2 + itb;
            v->fmt_lf_blk = o + 3 + itb;
            d->bg_free_blocks_count -= 2;
            d->bg_free_inodes_count -= 11;
            d->bg_used_dirs_count = 2;
        }
        free_b += d->bg_free_blocks_count;
        free_i += d->bg_free_inodes_count;
    }
    s->s_free_blocks_count = free_b;
    s->s_free_inodes_count = free_i;
    v->gd_dirty_lo = 1; v->gd_dirty_hi = 0;
    unlock();
    return groups;
}

// One group: superblock and descriptor copies (if it keeps them), the two
// bitmaps, the inode table cleared
int ext2_format_group(ext2_vol_t* v, uint32_t g) {
    if (g >= v->groups || !v->gd) return 0;
    lock();
    int ok = 1;
    uint32_t bsize = v->bsize, base = v->sb.s_first_data_block + g * v->sb.s_blocks_per_group;
    ext2_bg_desc_t* d = &v->gd[g];
    uint32_t itb = v->sb.s_inodes_per_group * 128 / bsize;
    if (has_super(g) && g > 0) {
        mzero(datab, bsize);
        mcopy(datab, &v->sb, 1024);
        ((ext2_superblock_t*)datab)->s_block_group_nr = (uint16_t)g;
        if (!bwrite(v, base, datab)) ok = 0;
        for (uint32_t b = 0; b < v->desc_blocks; b++)
            if (!bwrite(v, base + 1 + b, (uint8_t*)v->gd + b * bsize)) ok = 0;
    }
    // Block bitmap: the group's own tables are used; bits past the end of a
    // short last group are set, as ext2 wants
    uint32_t used = d->bg_inode_table + itb - base;
    if (g == 0) used += 2;
    uint32_t n = group_blocks(v, g);
    mzero(datab, bsize);
    for (uint32_t i = 0; i < 8 * bsize; i++)
        if (i < used || i >= n) datab[i / 8] |= (uint8_t)(1 << (i % 8));
    if (!bwrite(v, d->bg_block_bitmap, datab)) ok = 0;
    // Inode bitmap: the reserved ones in group 0, the padding past ipg
    mzero(datab, bsize);
    for (uint32_t i = 0; i < 8 * bsize; i++)
        if ((g == 0 && i < 11) || i >= v->sb.s_inodes_per_group) datab[i / 8] |= (uint8_t)(1 << (i % 8));
    if (!bwrite(v, d->bg_inode_bitmap, datab)) ok = 0;
    for (uint32_t b = 0; b < itb; b++)
        if (!bwrite(v, d->bg_inode_table + b, zero)) ok = 0;
    unlock();
    return ok;
}

int ext2_format_end(ext2_vol_t* v) {
    if (!v->gd) return 0;
    lock();
    int ok = 1;
    uint32_t bsize = v->bsize;
    v->mounted = 1;                           // the helpers below need a mounted volume
    ext2_inode_t in;
    // The root directory: ".", ".." and lost+found
    inode_init(&in, S_IFDIR | 0755, 3);
    in.i_size = bsize; in.i_blocks = v->spb; in.i_block[0] = v->fmt_root_blk;
    if (!write_inode(v, 2, &in, 1)) ok = 0;
    mzero(dirb, bsize);
    ext2_dir_entry_t* e = (ext2_dir_entry_t*)dirb;
    e->rec_len = 12; ent_fill(v, e, 2, ".", 1, 2);
    e = (ext2_dir_entry_t*)(dirb + 12);
    e->rec_len = 12; ent_fill(v, e, 2, "..", 2, 2);
    e = (ext2_dir_entry_t*)(dirb + 24);
    e->rec_len = (uint16_t)(bsize - 24); ent_fill(v, e, 11, "lost+found", 10, 2);
    if (!bwrite(v, v->fmt_root_blk, dirb)) ok = 0;
    // lost+found, where e2fsck puts what it finds without a name
    inode_init(&in, S_IFDIR | 0700, 2);
    in.i_size = bsize; in.i_blocks = v->spb; in.i_block[0] = v->fmt_lf_blk;
    if (!write_inode(v, 11, &in, 1)) ok = 0;
    mzero(dirb, bsize);
    e = (ext2_dir_entry_t*)dirb;
    e->rec_len = 12; ent_fill(v, e, 11, ".", 1, 2);
    e = (ext2_dir_entry_t*)(dirb + 12);
    e->rec_len = (uint16_t)(bsize - 12); ent_fill(v, e, 2, "..", 2, 2);
    if (!bwrite(v, v->fmt_lf_blk, dirb)) ok = 0;
    // The primary superblock (byte 1024) and descriptors
    for (uint32_t b = 0; b < v->desc_blocks; b++)
        if (!bwrite(v, v->sb.s_first_data_block + 1 + b, (uint8_t*)v->gd + b * bsize)) ok = 0;
    if (!sec_write(v, 2, (uint8_t*)&v->sb) || !sec_write(v, 3, (uint8_t*)&v->sb + 512)) ok = 0;
    if (!blk_flush(v->disk)) ok = 0;
    v->bm_blk = 0; v->bm_dirty = 0; v->sb_dirty = 0;
    v->gd_dirty_lo = 1; v->gd_dirty_hi = 0;
    if (!ok) unmount_nolock(v);
    unlock();
    return ok;
}
