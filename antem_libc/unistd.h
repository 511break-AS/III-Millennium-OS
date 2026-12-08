// Third-Millennium Operating System - antem_unistd
// Copyright (C) 2026  Alberto Sanfelice

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; version 2
// of the License.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, see
// <https://www.gnu.org/licenses/>.


// The POSIX calls, and the system's own

#ifndef _ANTEM_UNISTD_H
#define _ANTEM_UNISTD_H

#include "stddef.h" // size_t and NULL

// ssize_t is the signed version of size_t: a read returns either an error
// (-1) or the number of bytes read. On a 32-bit system it is a plain int.
typedef int ssize_t;


// Streams, pipes and processes (syscalls 43-50). 0 = standard input,
// 1 = output, 2 = errors.
ssize_t read(int fd, void *buf, size_t count);       // 0 = end of the stream
ssize_t write(int fd, const void *buf, size_t count);
int close(int fd);
int pipe(int fds[2]);                                 // fds[0] reads, fds[1] writes
int chdir(const char *path);
// Starts path with the command line cmdline (argv[0] included). fd_in,
// fd_out, fd_err: our own descriptors the child gets as 0, 1, 2 (-1 = the
// same). Returns the pid, -1 if it does not start.
int spawn(const char *path, const char *cmdline, int fd_in, int fd_out, int fd_err);
int waitpid(int pid, int *status);                    // waits for the end; 0 if ok
int stdio_is_stream(void);                            // 1 if started with streams
// How many bytes can be read from fd right now (0 none, -1 the end),
// without waiting; from then on that pipe also wakes the process while it
// waits for a message (msg_receive). For whoever waits for two things.
int fd_poll(int fd);
// Files (syscalls 52-56): open with the flags of fcntl.h; paths are
// relative to the current directory. 0 (or the descriptor) on success, -1 if not.
int unlink(const char *pathname);
int open(const char *pathname, int flags, ...);
int mkdir(const char *pathname);
int rmdir(const char *pathname);          // an empty directory only
int rmdir_all(const char *pathname);      // the directory with everything in it (rm -r)
int file_stat(const char *pathname, int *type, __UINT32_TYPE__ *size);   // type: 0 file, 1 directory
// Links (syscall 86, 06-12-2026). file_stat follows symbolic links;
// file_lstat tells about the name itself: type 2 is a symbolic link.
// unlink removes a link, never what it names. link, symlink and rename
// return 0 on success, or: -1 a directory is in the way (link: old is a
// directory), -2 the parent directory is missing, -3 the new name exists,
// -4 a directory would go inside itself, -5 another error. rename replaces
// a file already at newpath; a directory there is refused. readlink puts
// the target (with a final 0) in buf and returns its length, -1 if path is
// not a symbolic link. file_links is the number of names a file has.
int file_lstat(const char *pathname, int *type, __UINT32_TYPE__ *size);
int link(const char *oldpath, const char *newpath);
int symlink(const char *target, const char *linkpath);
int readlink(const char *pathname, char *buf, int size);
int rename(const char *oldpath, const char *newpath);
int file_links(const char *pathname);

// System (syscalls 57-61), for the terminal's commands. The same
// structures are in the kernel (sys_info_t, proc_info_t): change them together.
typedef struct {
    __UINT32_TYPE__ heap_used, heap_free;       // the kernel's heap, in bytes
    __UINT32_TYPE__ frames_used, frames_free;   // physical 4 KB pages
    __UINT32_TYPE__ fs_inodes, fs_blocks;       // the file system (ext2)
    __UINT32_TYPE__ fs_block_size;
    __UINT32_TYPE__ uptime_ticks;               // ticks since boot (100 a second)
    __UINT32_TYPE__ fs_free_blocks, fs_free_inodes;
    __UINT32_TYPE__ kernel_ticks, idle_ticks;   // the kernel's main loop: running, and of those asleep
    __UINT32_TYPE__ cpus_found, cpus_online;    // processors: in the computer, and started
    __UINT32_TYPE__ cpus_idle_ticks;            // the other processors' ticks in their idle loops
    __UINT32_TYPE__ cpus_ticks;                 // and all their ticks
    __UINT32_TYPE__ lock_wait_kc;               // all processors' waits for the kernel lock (1024 cycles)
    __UINT32_TYPE__ tsc_kc_tick;                // 1024s of cycles in a tick (0: not measured)
} sys_info_t;
typedef struct {
    int pid, parent;
    int state;           // 0 ready, 1 waiting, 2 finished (to be collected), 3 stopped
    char name[24];
    __UINT32_TYPE__ cpu_ticks;                  // timer ticks spent running (100 a second)
} proc_info_t;
void sys_info(sys_info_t *out);
int  proc_list(proc_info_t *out, int max);      // how many processes
int  proc_list_all(proc_info_t **out);          // all of them, malloc'd (free it)
void memory_map(unsigned int *out);             // heap end, args, stack top, space end
int  proc_kill(int pid);                        // 0 if closed
// Has the kernel run one of its commands (pci, net, ping, arping, http,
// insmod) and returns its output in buf; -1 if there is no such command
int  kcmd(const char *name, const char *arg, char *buf, int max);
// The theme: theme_set changes it (0 on success, and it is saved in
// system.conf), theme_get says which it is
int  theme_set(const char *path);
void theme_get(char *path64);
// The kernel's log (boot messages, drivers, apps closed by an error), one
// line per message: how many bytes it wrote into buf
int  klog_read(char *buf, int max);

// The disks and their MBR partitions (syscall 65, command disks). type: 1 in
// memory, 2 ATA (IDE), 3 AHCI. position: for ATA 0 primary master, 1 primary
// slave, 2 secondary master, 3 secondary slave; for AHCI 10 + the port
// number; -1 for the disk in memory. root: the system
// lives there. Only the system's disk is writable.
typedef struct { int type, position, writable, root; __UINT32_TYPE__ sectors; char model[44]; } disk_info_t;
typedef struct { int disk, number, type, bootable, root; __UINT32_TYPE__ start, sectors; } part_info_t;
typedef struct { int disk_count, part_count; disk_info_t d[5]; part_info_t p[16]; } disks_info_t;
void disks_info(disks_info_t* out);

// Raw sectors, for the installer (syscall 66): count (at most 128) sectors
// of disk from lba into buf, or from buf onto the disk. Returns how many
// went through. Writes only work on a disk unlocked with disk_unlock;
// disk_flush makes sure everything written reached the disk.
int disk_read_raw(int disk, __UINT32_TYPE__ lba, int count, void* buf);
int disk_write_raw(int disk, __UINT32_TYPE__ lba, int count, const void* buf);
int disk_flush(int disk);
// Makes disk an installation target (syscall 67): never the system's disk,
// never the one in memory. 0 if it worked.
int disk_unlock(int disk);
// The installer's new volume (syscall 69), on a disk unlocked with
// disk_unlock: an ext2 is formatted in the given sectors a group at a time
// (begin returns how many groups, 0 or -1 if it cannot), then filled with
// directories and files, then closed (everything written back and flushed).
// target_mkdir and target_write return 1 on success, -1 if the name exists
// as the other kind, -2 if the parent directory is missing, 0 on error.
int target_format_begin(int disk, __UINT32_TYPE__ start, __UINT32_TYPE__ sectors);
int target_format_group(__UINT32_TYPE__ g);             // 0 if it worked
int target_format_end(void);                            // 0 if it worked
int target_mkdir(const char* path);
int target_write(const char* path, const void* data, __UINT32_TYPE__ size);
int target_close(void);                                 // 0 if it worked
int target_symlink(const char* target, const char* path);   // 1 on success
// The configuration files (syscall 70): "key = value" lines in
// /system/config/system.conf (CONFIG_SYSTEM: every computer) or in
// /system/config/machines/<maker-model>.conf (CONFIG_MACHINE: this
// computer only). config_get and config_set return 1 if they worked;
// machine_name gives the computer's maker and model.
#define CONFIG_SYSTEM  0
#define CONFIG_MACHINE 1
int config_get(int scope, const char* key, char* value, int max);
int config_set(int scope, const char* key, const char* value);
void machine_name(char* out, int max);
// Sessions and process groups (syscalls 71-76), as on Linux. A terminal
// starts a session (setsid); what runs in it ends with it. The shell gives
// each command line a group (setpgid; 0 = the caller, group 0 = the pid)
// and names the foreground one (tcsetpgrp, 0 = none): the terminal sends
// it Ctrl+C (SIGINT) and Ctrl+Z (SIGTSTP) with session_signal, which says
// how many processes got the signal. Signals themselves: signal.h.
// waitpid_nohang collects a finished child (pid, or -1 for any): its pid,
// 0 if none has finished, -1 if there is none. isatty: 1 if fd shows on a
// terminal (not a file, not a pipe to another program).
int setsid(void);
int setpgid(int pid, int group);
int tcsetpgrp(int group);
int session_signal(int sig);
int waitpid_nohang(int pid, int* status);
int isatty(int fd);
// Keyboard layouts (syscall 80, keymap.c in the kernel). The kernel turns
// keys into characters with the layout in use, for every program.
// keyboard_layout_info: code ("it") and name ("Italian") of layout i, and
// how many there are (0 past the end); keyboard_layout_current: the index
// of the one in use; keyboard_layout_set: switches to code (its index, -1
// if unknown; it is not saved: Settings writes "keyboard" in the computer's
// configuration); keyboard_layout_tables: the characters of its 128 keys
// (scan codes) at the four levels: plain, Shift, AltGr, Shift+AltGr.
int keyboard_layout_info(int i, char* code8, char* name32);
int keyboard_layout_current(void);
int keyboard_layout_set(const char* code);
int keyboard_layout_tables(int i, unsigned char tables[4][128]);
// Sleeps for ticks timer ticks, 100 a second (syscall 26); a signal with
// a handler cuts it short
void sleep_ticks(__UINT32_TYPE__ ticks);
// The profiler (syscall 81): profile_start(pid) samples where process pid
// is at every timer tick (100 a second); profile_stop copies the samples
// (addresses: the app's, or the kernel's below 0x40000000) and returns how many.
int profile_start(int pid);
int profile_stop(__UINT32_TYPE__* samples, int max);
// Restarts the computer (syscall 68)
void system_restart(void);
void *fdopen(int fd, const char *mode);
int lseek(int fd, int offset, int whence);
char *getcwd(char *buf, size_t size);

#endif