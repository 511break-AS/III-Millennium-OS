// Third-Millennium Operating System - the ext2 file system
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// The kernel's ext2 driver (ext2.c). A volume (ext2_vol_t) is a run of
// sectors on one disk: the root volume (ext2_root, what every file syscall
// uses) and the installation target (ext2_target, while the installer
// fills a freshly formatted partition).
//
// Hard links (ext2_link), symbolic links (followed in every path, at most
// 8 in one: ext2_symlink, ext2_readlink, ext2_lstat) and renaming without
// copying (ext2_rename, 06-12-2026).
//
// What it handles: block sizes of 1, 2 and 4 KB; every block group;
// directories of any length; files up to the triple indirect block;
// superblock and group counters kept right (free blocks and inodes, used
// directories); overwriting a file; formatting a volume (ext2 revision 1,
// sparse superblocks, file types in directory entries). Not handled: the
// ext3/ext4 features (journal, extents, htree indexes): a volume with an
// incompatible feature is refused.
//
// Every public function takes the driver's lock, so the main loop and a
// syscall can never be inside it together. Writes reach the disk without
// a cache flush per sector; each operation that changes the volume ends
// with one flush (ext2_sync).

#ifndef EXT2_H
#define EXT2_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t s_inodes_count, s_blocks_count, s_r_blocks_count;
    uint32_t s_free_blocks_count, s_free_inodes_count;
    uint32_t s_first_data_block, s_log_block_size, s_log_frag_size;
    uint32_t s_blocks_per_group, s_frags_per_group, s_inodes_per_group;
    uint32_t s_mtime, s_wtime;
    uint16_t s_mnt_count, s_max_mnt_count, s_magic, s_state, s_errors, s_minor_rev_level;
    uint32_t s_lastcheck, s_checkinterval, s_creator_os, s_rev_level;
    uint16_t s_def_resuid, s_def_resgid;
    uint32_t s_first_ino;
    uint16_t s_inode_size, s_block_group_nr;
    uint32_t s_feature_compat, s_feature_incompat, s_feature_ro_compat;
    uint8_t  s_uuid[16];
    char     s_volume_name[16];
    char     s_last_mounted[64];
    uint32_t s_algo_bitmap;
    uint8_t  s_rest[1024 - 204];
} __attribute__((packed)) ext2_superblock_t;

typedef struct {
    uint32_t bg_block_bitmap, bg_inode_bitmap, bg_inode_table;
    uint16_t bg_free_blocks_count, bg_free_inodes_count, bg_used_dirs_count, bg_pad;
    uint32_t bg_reserved[3];
} __attribute__((packed)) ext2_bg_desc_t;

typedef struct {
    uint16_t i_mode, i_uid;
    uint32_t i_size, i_atime, i_ctime, i_mtime, i_dtime;
    uint16_t i_gid, i_links_count;
    uint32_t i_blocks;               // in 512-byte units, indirect blocks included
    uint32_t i_flags, i_osd1;
    uint32_t i_block[15];            // 12 direct, single, double, triple indirect
    uint32_t i_generation, i_file_acl, i_dir_acl, i_faddr;
    uint8_t  i_osd2[12];
} __attribute__((packed)) ext2_inode_t;

typedef struct {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t  name_len;
    uint8_t  file_type;              // 1 file, 2 directory, 7 symbolic link
} __attribute__((packed)) ext2_dir_entry_t;

typedef struct {
    int mounted;
    int disk;                        // index in the kernel's disks[]
    uint32_t start, sectors;         // where the volume lies on that disk
    ext2_superblock_t sb;            // the primary superblock, in memory
    uint32_t bsize, spb, ppb;        // block size, sectors and pointers per block
    uint32_t groups, isize, desc_blocks;
    ext2_bg_desc_t* gd;              // every group descriptor, in memory
    int sb_dirty;
    uint32_t gd_dirty_lo, gd_dirty_hi;   // descriptor blocks to write (lo > hi: none)
    uint32_t bm_blk;                 // the one bitmap block kept in memory
    uint8_t* bm;
    int bm_dirty;
    uint32_t goal;                   // the group where allocation starts
    uint32_t fmt_root_blk, fmt_lf_blk;   // formatting: the two directory blocks
} ext2_vol_t;

extern ext2_vol_t ext2_root, ext2_target;

// The root volume: every file syscall works here
int ext2_mount(int disk, uint32_t start, uint32_t sectors);
uint32_t ext2_resolve_path(const char* path);
ext2_inode_t ext2_get_inode_struct(uint32_t ino);
int ext2_read_file(const char* path, char* dest, int max, uint32_t* size);
int ext2_read_range(const char* path, uint32_t offset, uint8_t* dest, uint32_t len, uint32_t* got);
int ext2_list_dir(const char* path, char* names, int stride, int max);
int ext2_write_file(const char* path, const char* data, uint32_t size);   // 1, -1 a directory, -2 no parent, 0
int ext2_make_directory(const char* path);       // 1, -1 exists, -2 no parent, 0
int ext2_delete_file(const char* path);          // 1, -1 a directory, 0 not found
int ext2_remove_directory(const char* path);     // 1 (with all it holds), -1 not a directory, 0
int ext2_link(const char* oldp, const char* newp);          // a hard link: 1, -1 a directory, -2 no parent, -3 exists, 0
int ext2_symlink(const char* target, const char* linkp);   // 1, -2 no parent, -3 exists, 0
int ext2_readlink(const char* path, char* buf, uint32_t max);   // the target's length, -1 not a link
int ext2_lstat(const char* path, int* type, uint32_t* size, uint32_t* links);   // type 0 file, 1 dir, 2 link; 0 or -1
int ext2_rename(const char* oldp, const char* newp);        // 1, -1 a directory in the way, -2 no parent, -4 into itself, 0

// Any volume
int ext2v_mount(ext2_vol_t* v, int disk, uint32_t start, uint32_t sectors);
void ext2v_unmount(ext2_vol_t* v);
int ext2v_write_file(ext2_vol_t* v, const char* path, const char* data, uint32_t size);
int ext2v_make_directory(ext2_vol_t* v, const char* path);
int ext2v_symlink(ext2_vol_t* v, const char* target, const char* linkp);
int ext2v_sync(ext2_vol_t* v);
int ext2v_recount(ext2_vol_t* v);            // fixes the free counters from the bitmaps

// Formatting, a step at a time so the installer can show its progress:
// begin works out the layout and returns the number of groups (0 if the
// volume is too small), one step per group, end writes the root directory
// and lost+found, the superblock and the descriptors, and leaves the
// volume mounted.
uint32_t ext2_format_begin(ext2_vol_t* v, int disk, uint32_t start, uint32_t sectors, const char* label);
int ext2_format_group(ext2_vol_t* v, uint32_t g);
int ext2_format_end(ext2_vol_t* v);

// What the kernel gives the driver (kernel.c)
int  blk_read(int disk, uint32_t lba, uint8_t* buf);
int  blk_write(int disk, uint32_t lba, const uint8_t* buf);   // no cache flush
int  blk_flush(int disk);
uint32_t unix_time_now(void);
void* kmalloc(size_t size);
void kfree(void* ptr);
void print_term(const char* msg);
extern volatile uint32_t system_ticks;

#endif
