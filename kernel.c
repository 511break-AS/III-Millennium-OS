// Third-Millennium Operating System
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


// COMPILAZIONE e AVVIO (NUOVO)
// i686-elf-as boot.S -o boot.o
// i686-elf-gcc -c kernel.c -o kernel.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra
// i686-elf-gcc -c gfx.c -o gfx.o -std=gnu99 -ffreestanding -O2 -Wall -Wextra
// i686-elf-gcc -T linker.ld -o myos.bin -ffreestanding -O2 -nostdlib boot.o kernel.o gfx.o -lgcc
// qemu-system-i386 -kernel myos.bin -drive file=disk.img,format=raw,index=0,media=disk -m 512M -device ac97 -netdev user,id=net0 -device rtl8139,netdev=net0 -object filter-dump,id=cap0,netdev=net0,file=rete.pcap

// MODO PIU' RAPIDO PER COMPILARE E AVVIARE
// make
// make run


#include <stdint.h>
#include <stddef.h>
#include "gfx.h"
#include "ext2.h"
#include "config.h"
#include "keymap.h"
#include "antem_libc/latin9.h"   // the internal encoding
void acpi_init(void);       // acpi.c
void smp_init(int allowed); // smp.c: the other processors
int smp_found(void);
int smp_online(void);
void isr_spurious(void);
void acpi_poweroff(void);

// ==========================================
// FORWARD DECLARATIONS (Prototipi di base)
// ==========================================
void print_term(const char* msg);
void* kmalloc(size_t size);
void kfree(void* ptr);
// --- FIRME PER IL DRIVER AUDIO ---
void* kmalloc_dma(size_t size);
void kfree_dma(void* ptr);
void sleep(uint32_t ms);

// --- VARIABILI GLOBALI DI STATO ---
volatile uint32_t system_ticks = 0;


// DEFINIZIONI COLORI STANDARD
#define COLOR_SKY_BLUE 0xFFC0C0C0  // C'è scritto skyblue ma in realtà è grigio. (c'è nebbia al nord!)


// --- VARIABILI GLOBALI PER LA BOOTSCREEN ---
// The system's logo, drawn from its SVG once the disk is there (see THE
// BOOT SCREEN): its pixels (straight alpha), cropped to its shapes
static uint32_t* bootscreen_logo_px = 0;
static int bootscreen_logo_w = 0, bootscreen_logo_h = 0;
#define BOOT_BG 0xFFFFFFFF                  // the boot screen is white


// ==========================================
// MMU E MEMORIA VIRTUALE (PAGING)
// ==========================================
uint32_t page_directory[1024] __attribute__((aligned(4096)));

// KMAP (29-11-2026). The kernel sees the physical memory below 1 GB as it is
// (identity). Above, from USER_BASE, the apps' zone is mapped over it at
// every switch, so RAM above 1 GB (which the apps get first) is reached
// through a window of its own, as Linux does with its "high memory":
// kmap(phys, slot) puts that page in slot's place in a 4 MB region that
// nothing else uses (0xFF400000: the firmware's flash aliases, never
// touched) and returns where it is. Only the processor holding the kernel
// lock uses it, and every kmap flushes its own page (invlpg); the slots
// keep two pages at once apart (a copy) and the page fault handler apart.
#define KMAP_PDE   1021
#define KMAP_BASE  ((uint32_t)KMAP_PDE << 22)
#define KMAP_COPY_FROM 0
#define KMAP_COPY_TO   1
#define KMAP_FAULT     2
static uint32_t kmap_pt[1024] __attribute__((aligned(4096)));
static void* kmap(uint32_t phys, int slot) {
    if (phys < 0x40000000u) return (void*)phys;        // low memory: as it is
    uint32_t va = KMAP_BASE + (uint32_t)slot * 4096;
    kmap_pt[slot] = (phys & 0xFFFFF000u) | 0x03;
    asm volatile("invlpg (%0)" :: "r"(va) : "memory");
    return (void*)(va + (phys & 0xFFF));
}


void init_paging() {
    // 1. Abilitiamo le pagine (4MB) per l'Identity Mapping del Kernel (PSE)
    uint32_t cr4; asm volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= 0x00000010; asm volatile("mov %0, %%cr4" :: "r"(cr4));

    // 2. Identity Map: I primi 4 GigaByte Fisici restano accessibili normalmente dal Kernel
    for(uint32_t i = 0; i < 1024; i++) {
        page_directory[i] = (i * 0x400000U) | 0x83; // Present, R/W, 4MB Page
    }

    // The kmap window (see KMAP below) instead of the identity there
    page_directory[KMAP_PDE] = (uint32_t)kmap_pt | 0x03;

    // 3. Carichiamo la Directory e accendiamo la Memoria Virtuale!
    asm volatile("mov %0, %%cr3":: "r"(page_directory));
    uint32_t cr0; asm volatile("mov %%cr0, %0": "=r"(cr0));
    cr0 |= 0x80000000; asm volatile("mov %0, %%cr0":: "r"(cr0));
}

// ==========================================
// WRITE-COMBINING FOR THE SCREEN
// On a real PC the BIOS usually leaves the video memory uncached: every
// write the CPU makes waits for the bus, and copying a frame to the screen
// crawls. Write-combining gathers the writes and sends them in bursts, many
// times faster for exactly this job. The PAT (page attribute table, since
// the Pentium III) chooses it per page: its entry 1 becomes write-combining
// and only the screen's pages point at it (the PWT bit, which nothing else
// in the system sets), both in the kernel's map and in the app holding the
// screen. Under QEMU it changes nothing: its video memory is plain RAM.
// ==========================================
static uint32_t fb_page_flags = 0;      // 0x08 (PWT) once PAT entry 1 is write-combining
static void fb_wc_mark(void);

static void fb_write_combining(void) {
    uint32_t a, b, c, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(d & (1u << 16))) return;      // no PAT
    uint32_t lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277));
    lo = (lo & ~0x0000FF00u) | (0x01u << 8);          // PA1 = write-combining
    asm volatile("wbinvd");
    asm volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(0x277));
    asm volatile("wbinvd");
    fb_page_flags = 0x08;
    fb_wc_mark();
}

// The kernel's own map of the screen (4 MB pages, identity mapped): the
// pages the screen's rows cover at its present size (again when it grows)
static void fb_wc_mark(void) {
    if (!fb_page_flags) return;
    uint32_t bytes = (uint32_t)(fb_pitch ? fb_pitch : fb_width) * (uint32_t)fb_height * 4;
    for (uint32_t addr = (uint32_t)fb & ~0x3FFFFFu; addr < (uint32_t)fb + bytes; addr += 0x400000u)
        page_directory[addr >> 22] |= 0x08;
    asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");
}

// ==========================================
// INFORMAZIONI HARDWARE DISCO FISSO
// ==========================================
// (The disks, the ATA driver and the partitions live further down, in the
// BLOCK DEVICES section.)


// ==========================================
// I/O HARDWARE
// ==========================================
static inline void outb(uint16_t port, uint8_t val) { asm volatile ( "outb %0, %1" : : "a"(val), "Nd"(port) ); }
static inline uint8_t inb(uint16_t port) { uint8_t ret; asm volatile ( "inb %1, %0" : "=a"(ret) : "Nd"(port) ); return ret; }
static inline void outw(uint16_t port, uint16_t val) { asm volatile ( "outw %0, %1" : : "a"(val), "Nd"(port) ); }
// Legge 16 bit (una Word) da una porta
static inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    asm volatile ( "inw %1, %0" : "=a"(ret) : "Nd"(port) );
    return ret;
}

static inline void outl(uint16_t port, uint32_t val) { asm volatile ( "outl %0, %1" : : "a"(val), "Nd"(port) ); }
static inline uint32_t inl(uint16_t port) { uint32_t ret; asm volatile ( "inl %1, %0" : "=a"(ret) : "Nd"(port) ); return ret; }


// --- HOOK DEL DRIVER AUDIO GLOBALE ---
int (*sys_audio_play)(const char* path) = 0; // Inizialmente nullo

void register_audio_driver(void* play_func_ptr) {
    // Il driver ci passa la sua funzione, noi la salviamo nel Kernel
    sys_audio_play = (int (*)(const char*))play_func_ptr;
}


// --- HOOK DEL DRIVER DI RETE ---
// Deve coincidere campo per campo con net_driver_t del driver.
typedef struct {
    int  (*send)(const uint8_t* frame, uint16_t len);   // 1 = inviato
    int  (*receive)(uint8_t* dest, uint16_t max);       // byte copiati, 0 = niente
    void (*get_mac)(uint8_t* mac);
    uint16_t io;
    uint8_t  irq;
} net_driver_t;

net_driver_t* net_drv = 0;   // resta nullo finche' nessun driver si registra

void register_net_driver(void* ops) {
    net_drv = (net_driver_t*)ops;
}


// ==========================================
// KERNEL API TABLE (Per i Driver)
// ==========================================
// The table the drivers get, and the video driver's structure: one
// definition for the kernel and the drivers, in driver_api.h
#include "driver_api.h"

kernel_api_t driver_api;

// The video driver that recognized the card (see THE SCREEN'S SIZES), or 0
static video_driver_t* video_drv = 0;
static void register_video_driver(video_driver_t* d) { if (!video_drv) video_drv = d; }
uint32_t pci_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void pci_write_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);

// Riempiamo il dizionario con gli indirizzi REALI delle funzioni del Kernel
void init_driver_api() {
    driver_api.print_term = print_term;
    driver_api.kmalloc = (void* (*)(unsigned int))kmalloc;
    driver_api.kfree = kfree;
    driver_api.outb = outb;
    driver_api.inb = inb;
    driver_api.outw = outw;
    driver_api.inw = inw;
    driver_api.kmalloc_dma = (void* (*)(unsigned int))kmalloc_dma;
    driver_api.ext2_read_file = ext2_read_file;
    driver_api.kfree_dma = kfree_dma;
    driver_api.register_audio = register_audio_driver;
    driver_api.register_net = register_net_driver;
    driver_api.pci_read32 = pci_read_dword;
    driver_api.pci_write32 = pci_write_dword;
    driver_api.register_video = register_video_driver;
}

// IL LUCCHETTO DEL DISCO: 0 = Libero, 1 = Occupato
volatile int vfs_lock = 0;

// ==========================================
// MULTITASKING E SCHEDULER (PREPARAZIONE)
// ==========================================


// Stack del kernel di ogni processo: ci girano le syscall e gli interrupt che
// le interrompono. 4 KB non bastavano: la syscall 4 (ext2_write_file ->
// ext2_resolve_path) arriva da sola a circa 5,3 KB.
#define PROC_STACK_SIZE 8192

// Spazio di memoria di ogni app: parte da USER_BASE e occupa USER_PDES voci
// della page directory, da 4 MB l'una. Le tabelle delle pagine si creano solo
// quando servono (al caricamento o al primo page fault in quella zona), quindi
// un'app piccola continua a costare una sola tabella. Con una sola voce
// (4 MB) il desktop non ci starebbe: solo il backbuffer 1024x768 fa 3 MB.
// Since 29-11-2026 (step 3 of removing the fixed limits) the space's size
// is decided at boot (user_layout_init): from USER_BASE up to the first
// address a device uses (the screen, the PCI cards' memory), at most 3 GB
// (USER_PDES_MAX entries). In QEMU that is 2 GB per app; it was 128 MB.
#define USER_BASE   0x40000000
#define USER_PDES_MAX 512                       // up to 0xC0000000
static int user_pdes = 32;                      // the entries in use (user_layout_init)
#define USER_PDES   user_pdes
#define USER_SIZE   (USER_PDES * 0x400000U)
#define USER_PDE0   (USER_BASE >> 22)           // prima voce: 256

// Mappa dello spazio di un'app (the addresses follow its size; the library
// asks for them with syscall 84):
//   USER_BASE        codice e variabili statiche, poi l'heap di malloc
//   USER_DEV_BASE    finestra dei dispositivi: qui si mappa il
//                    framebuffer per l'app che prende lo schermo; its last
//                    page (USER_ARGS) holds the command line
//   USER_STACK_LOW   the stack, going down from USER_STACK_TOP
//   USER_SURF_BASE   the surfaces' zone, to the end of the space (a quarter
//                    of it, at least 64 MB): each surface has a place of its
//                    own size there (see SUPERFICI CONDIVISE), the same
//                    address in the app that draws it and in the desktop
// With the old 128 MB space these are the old addresses.
static uint32_t user_dev_base  = 0x43000000;
static uint32_t user_stack_low = 0x43F00000;
static uint32_t user_surf_base = 0x44000000;
#define USER_DEV_BASE  user_dev_base
#define USER_STACK_LOW user_stack_low
#define USER_STACK_TOP user_surf_base
#define USER_SURF_BASE user_surf_base
// Bit 9 delle voci delle tabelle, libero per il sistema operativo: la pagina
// e' di un dispositivo e non va restituita all'allocatore quando l'app esce
#define PTE_DEVICE     0x200

// The signals' numbers, the same as Linux's (antem_libc/signal.h)
#define SIGHUP   1
#define SIGINT   2
#define SIGQUIT  3
#define SIGKILL  9
#define SIGSEGV  11
#define SIGPIPE  13
#define SIGTERM  15
#define SIGCHLD  17
#define SIGCONT  18
#define SIGSTOP  19
#define SIGTSTP  20
#define SIGTTIN  21
#define SIGTTOU  22
#define SIGWINCH 28
#define WAIT_STOPPED 0x10000     // waitpid's status: stopped, by the signal in the low bits
static int send_signal(int pid, int sig);
static uint32_t signals_ready(int pid);

// What a process left on its kernel stack when it entered the kernel from
// ring 3 (a syscall or the timer): the segments, pushal's registers, and
// what the CPU itself pushed. Changing it changes how the process goes back
// to user mode: signals (see SIGNALS) start a handler this way.
typedef struct {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp_unused, ebx, edx, ecx, eax;
    uint32_t eip, cs, eflags, uesp, ss;
} regs_t;
static int signals_deliver(int pid, regs_t* r);
static void sys_sigreturn(regs_t* r);

typedef struct {
    int from;          // lo scrive il kernel: il pid del mittente
    int type;          // lo sceglie chi manda
    uint32_t data[6];
} msg_t;
#define MAILBOX_SIZE 32

typedef struct {
    int active;             // 1 se il processo è vivo
    uint32_t esp;           // L'indirizzo esatto a cui era arrivato
    uint32_t stack_base;    // La memoria RAM privata (stack)
    uint32_t* page_tables[USER_PDES_MAX]; // Tabelle delle pagine dell'app (0 = non ancora creata)

    int waiting_for_input;
    uint32_t wake_tick;     // se non e' 0: battito a cui risvegliarsi da solo (syscall 26)
    char* input_buffer;
    int input_max;
    int input_idx;

    int is_critical_io;

    // --- FLUSSI E PROCESSI (vedi "FLUSSI, TUBI E PROCESSI") ---
    int* fds;               // descriptors: 0 input, 1 output, 2 errors; 0 = closed
    int nfds;               // how many it has room for (they grow: fd_alloc)
    char cwd[128];          // cartella corrente, ereditata da chi lancia
    int parent_pid;         // chi l'ha lanciato con spawn (0 = nessuno)
    int exit_code;          // il valore passato a exit, per wait
    int zombie;             // finito, aspetta che il padre lo raccolga con wait
    int wait_pipe;          // tubo su cui dorme (read/write), -1 nessuno
    int watch_pipe;         // tubo che lo sveglia anche se aspetta altro (fd_poll), -1 nessuno
    int wait_child;         // figlio che aspetta (wait)
    char name[24];          // nome del programma (per ps), dal file da cui parte
    // Sessions and process groups, as on Linux. A terminal starts a session
    // (setsid): what it runs belongs to it, and when the terminal goes the
    // whole session goes (close_app, the "hangup"). The shell puts each
    // command line in a group of its own (setpgid) and tells the session
    // which group is in the foreground (tcsetpgrp): Ctrl+C and Ctrl+Z in
    // the terminal signal that group (session_signal). 0 = none.
    int session, pgroup;
    int fg_group;           // for a session leader: the foreground group
    // Signals (see SIGNALS)
    uint32_t sig_pending, sig_blocked;
    uint32_t sig_handler[32];   // 0 the default action, 1 ignored, else the handler's address
    uint32_t sig_tramp;         // the library's code that calls sigreturn
    int stopped, stop_pending, stop_seen, stop_sig;
    int wait_intr;              // sleeping in a wait a signal may cut short
    regs_t* frame;              // its registers while it is inside a syscall
    uint32_t cpu_ticks;         // timer ticks it was running when the timer came (top, ps)
    int on_cpu;                 // the processor running it, plus 1 (0 = none)
    // Kept with the process since the table has no fixed size (29-11-2026):
    uint8_t fpu[108];           // its FPU state (fnsave / frstor at every switch)
    msg_t mailbox[MAILBOX_SIZE];    // its messages (see SCHERMO, EVENTI E MESSAGGI)
    uint32_t mb_head, mb_tail;
    int display_prev;           // who had the screen before it took it
    uint32_t stack_free;        // its old kernel stack, still to free (close_app)
    int robot_ok;               // a robot stands on its tray: it may ask the AI (syscall 85)
    // Being made (06-12-2026): spawn_edxi marks it, and no processor runs it
    // until its maker has given it its arguments, descriptors and folder
    // (spawn_ready). Before, a timer tick right after create_process could
    // run the console half made: its first instructions faulted, or the
    // kernel did (a GPF at the page fault's iret), and the machine stayed
    // at "Preparing the desktop..." (often in UTM, slower; sometimes in QEMU)
    int starting;
} process_t;

// THE PROCESSES' TABLE (29-11-2026): no fixed number of processes. A pid is
// an index into procs[], a table of pointers to process_t; there are proc_n
// slots, every one of them allocated (a loop over 0 .. proc_n - 1 may read
// any). When every slot is busy, proc_grow adds one (kmalloc), doubling the
// table of pointers when it is full. A slot is never freed, only reused:
// so a pointer to a process stays valid, and the old table of pointers is
// kept (another processor may have read it). The first PROC_FIRST slots
// are static, so the kernel has them before its heap.
// Each processor's idle loop has a slot of its own, out of the table, at
// PID_IDLE + its number: higher than any process, so "pid < proc_n" is
// still "a process", as "pid < MAX_PROCESSES" was.
#define CPU_MAX 16
#define PROC_FIRST 16
#define PID_IDLE   0x40000000
#define FD_FIRST   16           // descriptors a process starts with (they grow)
static int proc_boot_fds[PROC_FIRST][FD_FIRST];
static process_t proc_boot[PROC_FIRST] = {
    { .fds = proc_boot_fds[0], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[1], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[2], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[3], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[4], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[5], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[6], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[7], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[8], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[9], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[10], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[11], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[12], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[13], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[14], .nfds = FD_FIRST },
    { .fds = proc_boot_fds[15], .nfds = FD_FIRST }
};
static process_t* proc_first[PROC_FIRST] = { &proc_boot[0], &proc_boot[1], &proc_boot[2], &proc_boot[3], &proc_boot[4], &proc_boot[5], &proc_boot[6], &proc_boot[7], &proc_boot[8], &proc_boot[9], &proc_boot[10], &proc_boot[11], &proc_boot[12], &proc_boot[13], &proc_boot[14], &proc_boot[15] };
static process_t** procs = proc_first;
static int proc_n = PROC_FIRST, proc_cap = PROC_FIRST;
static process_t idle_procs[CPU_MAX];
static inline process_t* PT(int pid) {
    return pid >= PID_IDLE ? &idle_procs[pid - PID_IDLE] : procs[pid];
}
#define PROC(pid) (*PT(pid))
int current_pid = 0;   // 0 = Il Kernel, 1+ = Le Applicazioni

// Lo spazio di quale processo e' montato in questo momento (0 = nessuno).
// Di solito coincide con current_pid, ma il kernel a volte monta per un
// momento la memoria di un'altra app per leggerla o scriverci.
int user_space_pid = 0;
static void user_space_mount(int pid);

// ============================================================================
// PROCESSORS (SMP, 25-11-2026). Every processor runs apps; the kernel, which
// was written for one processor, is entered by one processor at a time: a
// single lock (the "big kernel lock", as Linux 2.0 did in 1996). The rule:
//   - ring 0 code holds the lock: whoever comes into the kernel (a syscall,
//     an interrupt, a page fault) takes it first (k_take), spinning if
//     another processor has it;
//   - it is let go (k_drop) on the way back to an app (ring 3), and while a
//     processor sleeps in hlt with nothing to do (the kernel's main loop,
//     the idle loops of the other processors);
//   - a switch to another process inside the kernel keeps it: the lock
//     belongs to the processor, not to the process.
// So apps run in parallel, and the kernel's code and data never see two
// processors at once: current_pid, user_space_pid, the page directory being
// written and the TSS are globals that k_take loads with the values of the
// processor that takes the lock, and k_drop saves back.
// Each processor has its own page directory (the kernel's part the same,
// the apps' zone its own: two processors run two apps) and its own TSS.
// The processors other than the first run the apps only: the PIC's
// interrupts, the kernel's main loop (pid 0) and its drivers stay on the
// first. When nothing can run, they sleep in their idle loop (a process
// slot of their own, at PID_IDLE + their number).
// IPIs: IPI_VECTOR asks a processor to flush its TLB (a page of an app's
// memory went away) and, with kick, to leave the process it runs (it was
// closed); WAKE comes with the same vector to an idle one: work is there.
// ============================================================================
#define IPI_VECTOR      0xF0
#define AP_TIMER_VECTOR 0xF1
int  smp_index(void);
void smp_eoi(void);
void smp_ipi(int i, uint8_t vector);
void smp_timer_start(uint8_t vector);
void smp_halt_others(void);
uint64_t smp_tsc(void);
uint32_t smp_tsc_kc_tick(void);
extern volatile int system_halting;

typedef struct {
    int online;
    int pid;                    // the process it runs (saved by k_drop)
    int space_pid;              // whose apps' zone its directory holds
    uint32_t* pd;               // its page directory
    void* tss;                  // its TSS
    volatile int has_lock;
    volatile int flush;         // a TLB flush is asked (IPI_VECTOR)
    volatile int kick;          // its process was closed: switch away
    volatile int halted;        // asleep with nothing to do: wake it for work
    int last;                   // where its round robin got to
    uint32_t idle_ticks;        // timer ticks that found it idle
    uint32_t ticks;             // all its timer ticks (its APIC timer is only about 100 Hz)
    uint32_t wait_kc;           // time spent waiting for the kernel lock, in 1024 cycles
} cpu_t;

static cpu_t cpus_k[CPU_MAX] = { [0] = { .online = 1, .has_lock = 1, .pd = page_directory } };
void* cur_tss = 0;                            // the TSS of the processor holding the lock
static int cpus_up = 1;                       // processors running (1 until smp_init)
static volatile int klock = 1;                // the big kernel lock: the BSP holds it at boot
static volatile int klock_wanted = 0;         // processors spinning in k_take for it (kernel_share_lock)
static int this_cpu = 0;                      // the processor holding the lock
uint32_t* cur_pd = page_directory;            // the directory user_space_mount writes
static uint32_t ap_pd[CPU_MAX][1024] __attribute__((aligned(4096)));

static int process_dead(int pid) { return pid > 0 && pid < proc_n && !PROC(pid).active; }

// Takes the lock for the calling processor (if it does not have it), and
// loads the globals with its values. While spinning, a TLB flush asked by
// the holder is done here: the holder may be waiting for it.
// Always with interrupts off: an interrupt during the spin would take the
// lock in its handler and come back holding it, and the spin it
// interrupted would then wait for itself forever.
static void k_take(void) {
    int me = smp_index();
    cpu_t* c = &cpus_k[me];
    if (c->has_lock) return;
    if (__sync_lock_test_and_set(&klock, 1)) {
        // Taken: how long this waits is measured (top shows it)
        uint64_t t0 = smp_tsc();
        __sync_fetch_and_add(&klock_wanted, 1);
        do {
            while (klock) {
                if (c->flush) { asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax"); c->flush = 0; }
                asm volatile("pause");
            }
        } while (__sync_lock_test_and_set(&klock, 1));
        __sync_fetch_and_sub(&klock_wanted, 1);
        c->wait_kc += (uint32_t)((smp_tsc() - t0) >> 10);
    }
    c->has_lock = 1;
    this_cpu = me;
    current_pid = c->pid;
    user_space_pid = c->space_pid;
    cur_pd = c->pd;
    cur_tss = c->tss;
}

static void cpus_wake_idle(void);

// Lets the lock go (interrupts must be off: an interrupt between this and
// the return to the app would take it again and keep it)
static void k_drop(void) {
    cpu_t* c = &cpus_k[smp_index()];         // only the caller's own lock
    if (!c->has_lock) return;
    if (cpus_up > 1) cpus_wake_idle();
    c->pid = current_pid;
    c->space_pid = user_space_pid;
    c->has_lock = 0;
    __sync_lock_release(&klock);
}

// Chi ha lo schermo: 0 = nessuno (l'avvio, il kernel); altrimenti l'app che
// l'ha preso con la syscall 28 (vedi "SCHERMO, EVENTI E MESSAGGI")
int display_owner_pid = 0;
// 1 se chi ha lo schermo e' un desktop, 0 se e' la console. Dalla console lo
// schermo si puo' prendere (il comando desktop, come startx): chi lo prende
// si ricorda in display_prev da chi l'aveva, e quando esce glielo rida'.
int display_is_desktop = 0;

// IL REGISTRO DEL KERNEL: i messaggi del kernel (avvio, driver, app chiuse
// per un errore) restano in un anello di righe, come il dmesg di Linux; il
// comando dmesg li legge (syscall 62). print_term e' il nome di sempre: lo
// usano anche i driver, attraverso la tabella dell'API.
#define KLOG_RIGHE 200
#define KLOG_COL   100
static char klog[KLOG_RIGHE][KLOG_COL];
static int  klog_testa = 0, klog_quante = 0;

// Cattura dell'uscita (comandi eseguiti per il terminale, vedi kcmd): se
// e' accesa, print_term scrive qui invece che nel registro
static int  kcmd_capture = 0;
static char kcmd_out[4096];
static int  kcmd_len = 0;

// THE SERIAL LOG (06-12-2026): every line of the kernel's log goes out of
// the first serial port too (COM1, 0x3F8, 115200 8N1), so a machine whose
// screen and keyboard are of no help (a virtual machine stuck at "Preparing
// the desktop", USB-only input) can still tell what it did: in UTM or QEMU
// a serial device shows it. serial_init finds the port by its scratch
// register; without one nothing is written. A line waits at most a few
// thousand polls per character, so a missing or stuck port cannot hang it.
static int serial_ok = 0;
static void serial_init(void) {
    outb(0x3F8 + 7, 0x5A);                      // the scratch register keeps what is written
    if (inb(0x3F8 + 7) != 0x5A) return;
    outb(0x3F8 + 1, 0x00);                      // no interrupts
    outb(0x3F8 + 3, 0x80);                      // divisor latch
    outb(0x3F8 + 0, 0x01);                      // 115200 baud
    outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x03);                      // 8 bits, no parity, one stop bit
    outb(0x3F8 + 2, 0xC7);                      // FIFO on, cleared
    outb(0x3F8 + 4, 0x03);                      // DTR, RTS
    serial_ok = 1;
}
static void serial_putc(char c) {
    for (int i = 0; i < 20000 && !(inb(0x3F8 + 5) & 0x20); i++) ;
    outb(0x3F8, (uint8_t)c);
}
static void serial_line(const char* msg) {
    if (!serial_ok) return;
    for (int i = 0; msg[i]; i++) {
        if (msg[i] == '\n') serial_putc('\r');
        serial_putc(msg[i]);
    }
    serial_putc('\r'); serial_putc('\n');
}

void print_term(const char* msg) {
    serial_line(msg);
    if (kcmd_capture) {
        for (int i = 0; msg[i] && kcmd_len < (int)sizeof(kcmd_out) - 2; i++) kcmd_out[kcmd_len++] = msg[i];
        kcmd_out[kcmd_len++] = '\n';
        kcmd_out[kcmd_len] = '\0';
        return;
    }
    // Il registro: le righe piu' vecchie lasciano il posto alle nuove
    char* r = klog[(klog_testa + klog_quante) % KLOG_RIGHE];
    if (klog_quante < KLOG_RIGHE) klog_quante++;
    else klog_testa = (klog_testa + 1) % KLOG_RIGHE;
    int c = 0;
    while (msg[c] && c < KLOG_COL - 1) { r[c] = (msg[c] == '\n') ? ' ' : msg[c]; c++; }
    r[c] = '\0';
}

// Funzione per convertire un numero in una stringa di testo
void itoa(uint32_t num, char* str) {
    if (num == 0) { str[0] = '0'; str[1] = '\0'; return; }
    int i = 0;
    uint32_t temp = num;
    while (temp > 0) { temp /= 10; i++; }
    str[i] = '\0';
    while (num > 0) {
        str[--i] = (num % 10) + '0';
        num /= 10;
    }
}

void itoa_hex(uint32_t num, char* str) {
    char hex_chars[] = "0123456789ABCDEF";
    str[0] = '0'; str[1] = 'x';
    if (num == 0) { str[2] = '0'; str[3] = '\0'; return; }
    int i = 2;
    uint32_t temp = num;
    while (temp > 0) { temp >>= 4; i++; }
    str[i] = '\0';
    while (num > 0) {
        str[--i] = hex_chars[num & 0x0F];
        num >>= 4;
    }
}

// Converte una stringa Esadecimale (es: "FFC0C0C0") in un numero intero a 32-bit
uint32_t hex_to_uint32(const char* hex_str) {
    uint32_t result = 0;
    int i = 0;
    // Ignoriamo un eventuale '#' iniziale per flessibilità
    if (hex_str[0] == '#') i++; 
    
    while (hex_str[i] != '\0' && hex_str[i] != '"') {
        char c = hex_str[i];
        uint32_t val = 0;
        
        if (c >= '0' && c <= '9') val = c - '0';
        else if (c >= 'A' && c <= 'F') val = 10 + (c - 'A');
        else if (c >= 'a' && c <= 'f') val = 10 + (c - 'a');
        else break; // Carattere non valido, interrompiamo
        
        result = (result << 4) | val;
        i++;
    }
    return result;
}


// ==========================================
// THEME LOADER (JSON Parser)
// ==========================================
// Cerca una "chiave" nel testo JSON e ne restituisce il valore esadecimale.
// Ritorna 0 se non la trova (usato per i fallback).
uint32_t json_get_color(const char* json_data, const char* key) {
    int data_len = 0; while(json_data[data_len]) data_len++;
    int key_len = 0; while(key[key_len]) key_len++;
    
    for (int i = 0; i < data_len - key_len; i++) {
        // Cerchiamo la chiave esatta
        int match = 1;
        for (int k = 0; k < key_len; k++) {
            if (json_data[i + k] != key[k]) { match = 0; break; }
        }
        
        if (match) {
            // Trovata! Saltiamo i ":" e gli spazi per arrivare al valore
            int val_idx = i + key_len;
            while (json_data[val_idx] == ' ' || json_data[val_idx] == ':' || json_data[val_idx] == '"') {
                val_idx++;
                if (val_idx >= data_len) return 0;
            }
            
            // Abbiamo l'inizio della stringa esadecimale, convertiamola
            return hex_to_uint32(&json_data[val_idx]);
        }
    }
    return 0; // Chiave non trovata
}


// Carica un file tema dal disco e lo applica istantaneamente
int load_theme(const char* filepath) {
    uint32_t file_size = 0;
    
    // 1. Chiediamo al disco quanto pesa il file
    if (!ext2_read_file(filepath, NULL, 0, &file_size)) return 0; // File non trovato
    if (file_size == 0 || file_size > 10000) return 0; // Vuoto o troppo grande
    
    // 2. Allochiamo la RAM per ospitarlo
    char* json_buf = (char*)kmalloc(file_size + 1);
    if (!json_buf) return 0; // RAM esaurita
    
    // 3. Leggiamo il file
    if (!ext2_read_file(filepath, json_buf, file_size, &file_size)) {
        kfree(json_buf); return 0;
    }
    json_buf[file_size] = '\0'; // Sicurezza stringa
    
    // 4. PARSER: Aggiorniamo la struttura globale attiva pescando i valori
    // Se una chiave manca nel file, manteniamo il colore attualmente attivo (Fallback sicuro)
    
    uint32_t c;
    if ((c = json_get_color(json_buf, "\"desktop_bg\""))) active_theme.desktop_bg = c;
    if ((c = json_get_color(json_buf, "\"primary_color\""))) active_theme.primary_color = c;
    if ((c = json_get_color(json_buf, "\"secondary_color\""))) active_theme.secondary_color = c;
    if ((c = json_get_color(json_buf, "\"taskbar_bg\""))) active_theme.taskbar_bg = c;
    if ((c = json_get_color(json_buf, "\"taskbar_btn_active\""))) active_theme.taskbar_btn_active = c;
    if ((c = json_get_color(json_buf, "\"taskbar_btn_idle\""))) active_theme.taskbar_btn_idle = c;
    if ((c = json_get_color(json_buf, "\"window_bg\""))) active_theme.window_bg = c;
    if ((c = json_get_color(json_buf, "\"window_close_btn\""))) active_theme.window_close_btn = c;
    if ((c = json_get_color(json_buf, "\"tooltip_bg\""))) active_theme.tooltip_bg = c;
    if ((c = json_get_color(json_buf, "\"scrollbar_track\""))) active_theme.scrollbar_track = c;
    if ((c = json_get_color(json_buf, "\"window_ctrl_btn\""))) active_theme.window_ctrl_btn = c;
    if ((c = json_get_color(json_buf, "\"titlebar_base\""))) active_theme.titlebar_base = c;
    if ((c = json_get_color(json_buf, "\"titlebar_lines\""))) active_theme.titlebar_lines = c;
    if ((c = json_get_color(json_buf, "\"window_ctrl_btn\""))) active_theme.window_ctrl_btn = c;
    if ((c = json_get_color(json_buf, "\"titlebar_base\""))) active_theme.titlebar_base = c;
    if ((c = json_get_color(json_buf, "\"titlebar_lines\""))) active_theme.titlebar_lines = c;
    if ((c = json_get_color(json_buf, "\"menu_hover_bg\""))) active_theme.menu_hover_bg = c;
    if ((c = json_get_color(json_buf, "\"menu_hover_lines\""))) active_theme.menu_hover_lines = c;
    if ((c = json_get_color(json_buf, "\"button_body\""))) active_theme.button_body = c;
    if ((c = json_get_color(json_buf, "\"button_body_pressed\""))) active_theme.button_body_pressed = c;
    if ((c = json_get_color(json_buf, "\"button_veil\""))) active_theme.button_veil = c;
    if ((c = json_get_color(json_buf, "\"button_rim\""))) active_theme.button_rim = c;
    if ((c = json_get_color(json_buf, "\"button_rays\""))) active_theme.button_rays = c;

    kfree(json_buf); // Pulizia
    
    // 5. Forza il Kernel a ridipingere l'intero schermo all'istante
    return 1;
}

// The ext2 structures and the driver are in ext2.h / ext2.c


// Lo schermo. Se il caricatore (GRUB) ha gia' acceso una modalita' grafica,
// la sua descrizione e' nelle informazioni multiboot (bit 12 dei flag):
// indirizzo, passo fra le righe, misura e bit per pixel. E' cosi' su un PC
// vero, dove la scheda e' quella che e' (sull'Eee PC una Intel GMA). Si usa
// solo se e' grafica RGB a 32 bit (il resto del sistema disegna a 32 bit),
// at any size up to SCREEN_MAX (since 29-11-2026: before, at most
// 1024 x 768; the kernel's buffers are made at the screen's size,
// screen_buffers).
// Altrimenti, come con -kernel in QEMU (che il video non lo accende), si usa
// la scheda Bochs di QEMU con le sue porte, a 1024 x 768.
static int video_da_grub = 0;      // per il registro del kernel
#define SCREEN_MAX 4096            // the largest width or height accepted
static void boot_schermo(int* w, int* h);   // l'opzione "screen=WxH", piu' sotto

void init_graphics(uint32_t magic, uint32_t mbi) {
    if (magic == 0x2BADB002 && mbi && (*(uint32_t*)mbi & (1u << 12))) {
        uint32_t addr_lo = *(uint32_t*)(mbi + 88);
        uint32_t addr_hi = *(uint32_t*)(mbi + 92);
        uint32_t pitch   = *(uint32_t*)(mbi + 96);
        uint32_t w       = *(uint32_t*)(mbi + 100);
        uint32_t h       = *(uint32_t*)(mbi + 104);
        uint8_t  bpp     = *(uint8_t*)(mbi + 108);
        uint8_t  tipo    = *(uint8_t*)(mbi + 109);
        // Sopra i 4 GB non ci arriviamo (the apps' zone stops below the
        // screen: user_layout_init)
        int fuori = addr_hi != 0;
        if (tipo == 1 && bpp == 32 && !fuori && w >= 640 && w <= SCREEN_MAX && h >= 480 && h <= SCREEN_MAX &&
            pitch >= w * 4 && (pitch % 4) == 0) {
            fb = (uint32_t*)addr_lo;
            fb_width = (int)w;
            fb_height = (int)h;
            fb_pitch = (int)(pitch / 4);
            video_da_grub = 1;
            return;
        }
    }
    // La misura si puo' scegliere all'avvio con "screen=WxH" (in QEMU,
    // -append): serve a provare lo schermo dell'Eee PC, 1024 x 600, che il
    // BIOS video di QEMU non offre a GRUB
    int w = 1024, h = 768;
    boot_schermo(&w, &h);
    fb_width = w;
    fb_height = h;
    fb_pitch = 0;
    uint16_t BGA_INDEX = 0x01CE, BGA_DATA  = 0x01CF;
    outw(BGA_INDEX, 4); outw(BGA_DATA, 0);       
    outw(BGA_INDEX, 1); outw(BGA_DATA, (uint16_t)w);
    outw(BGA_INDEX, 2); outw(BGA_DATA, (uint16_t)h);
    outw(BGA_INDEX, 3); outw(BGA_DATA, 32);      
    outw(BGA_INDEX, 4); outw(BGA_DATA, 0x41);    
}


// ========================================================
// MOTORE BMP INTEGRATO NEL KERNEL (Per Bootscreen)
// ========================================================

// ============================================================================
// THE BOOT SCREEN (29-11-2026): white, the system's logo in the middle, the
// copyright at the top right, the steps at the bottom. The logo is the
// dock's Main button's own SVG (since 04-12-2026: the small one, about 45
// large tiles; the full one if it is missing), drawn by the apps'
// own renderer compiled into the kernel (svg_k.o and svg_kernel.c): read
// once the disk is mounted, drawn about 30% of the screen's height, on a
// stack of its own (the boot stack is 16 KB), with an arena lent from the
// heap for its memory: one arena for both drawings (the probe and the real
// one), since svg.c keeps its work buffers in static variables between
// drawings. Before the disk the screen is white with the text.
// ============================================================================
int svg_render(const char* text, unsigned int* pixels, int w, int h);
void svgk_arena(void* p, unsigned int n);
#define BOOT_LOGO_PATH  "/system/icons/third-millennium-logo-small.svg"
#define BOOT_LOGO_FULL  "/system/icons/third-millennium-logo.svg"
#define BOOT_LOGO_STACK (256 * 1024)
#define BOOT_LOGO_ARENA (32u * 1024 * 1024)

// The drawing's request, for the call on the other stack
static const char* svgk_text;
static uint32_t* svgk_px;
static int svgk_n, svgk_ok;
// The renderer counts on the x87 as the apps get it (fninit: 64-bit
// precision, exceptions masked); the kernel's own was never set, and a
// processor can come up at 24-bit precision (stray lines in the logo)
static void svgk_draw(void) {
    asm volatile("fninit");
    svgk_ok = svg_render(svgk_text, (unsigned int*)svgk_px, svgk_n, svgk_n);
}

// fn on the stack whose top is top (it may be called with interrupts on:
// an interrupt just goes on that stack)
static void run_on_stack(void (*fn)(void), void* top) {
    asm volatile("mov %%esp, %%ebx\n\t"
                 "mov %0, %%esp\n\t"
                 "call *%1\n\t"
                 "mov %%ebx, %%esp"
                 : : "r"(top), "r"(fn) : "ebx", "eax", "ecx", "edx", "memory", "cc");
}

// The SVG text drawn in an n x n square: 1 if it worked
static int svg_square(const char* text, uint32_t* px, int n, void* stack_top) {
    svgk_text = text; svgk_px = px; svgk_n = n; svgk_ok = 0;
    for (int i = 0; i < n * n; i++) px[i] = 0;
    run_on_stack(svgk_draw, stack_top);
    return svgk_ok;
}

// Where the shapes are in an n x n drawing (faint pixels, the shadow's far
// end, do not count): 0 if there are none
static int svg_box(const uint32_t* px, int n, int* x0, int* y0, int* x1, int* y1) {
    *x0 = *y0 = n; *x1 = *y1 = -1;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if ((px[y * n + x] >> 24) > 24) {
                if (x < *x0) *x0 = x;
                if (x > *x1) *x1 = x;
                if (y < *y0) *y0 = y;
                if (y > *y1) *y1 = y;
            }
    return *x1 >= *x0;
}

int load_bootscreen_logo() {
    if (bootscreen_logo_px) { kfree(bootscreen_logo_px); bootscreen_logo_px = 0; }
    uint32_t size = 0;
    const char* path = BOOT_LOGO_PATH;
    if (!ext2_read_file(path, NULL, 0, &size) || size == 0) {
        path = BOOT_LOGO_FULL;
        if (!ext2_read_file(path, NULL, 0, &size) || size == 0) return 0;
    }
    char* text = (char*)kmalloc(size + 1);
    void* stack = kmalloc(BOOT_LOGO_STACK);
    void* arena = kmalloc(BOOT_LOGO_ARENA);
    uint32_t* sq = 0;
    int ok = 0;
    if (!text || !stack || !arena) goto done;
    ext2_read_file(path, text, size, &size);
    text[size] = '\0';
    void* top = (uint8_t*)stack + BOOT_LOGO_STACK;
    // A small drawing first finds where the shapes are in the file's square,
    // then the size that makes them about 30% of the screen's height
    {
        const int probe = 128;
        sq = (uint32_t*)kmalloc(probe * probe * 4);
        if (!sq) goto done;
        svgk_arena(arena, BOOT_LOGO_ARENA);
        int x0, y0, x1, y1;
        if (!svg_square(text, sq, probe, top) || !svg_box(sq, probe, &x0, &y0, &x1, &y1)) goto done;
        kfree(sq);
        int want = fb_height * 30 / 100;
        int n = probe * want / (y1 - y0 + 1);
        if (n < 64) n = 64;
        if (n > 2048) n = 2048;
        sq = (uint32_t*)kmalloc((uint32_t)n * n * 4);
        if (!sq) goto done;
        // (the same arena, not emptied: svg.c keeps its work buffers in
        // static variables from one drawing to the next)
        if (!svg_square(text, sq, n, top) || !svg_box(sq, n, &x0, &y0, &x1, &y1)) goto done;
        // its shadow goes a little beyond the shapes: a margin keeps it
        int m = n / 40;
        x0 = x0 > m ? x0 - m : 0; y0 = y0 > m ? y0 - m : 0;
        x1 = x1 + m < n ? x1 + m : n - 1; y1 = y1 + m < n ? y1 + m : n - 1;
        int w = x1 - x0 + 1, h = y1 - y0 + 1;
        bootscreen_logo_px = (uint32_t*)kmalloc((uint32_t)w * h * 4);
        if (!bootscreen_logo_px) goto done;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) bootscreen_logo_px[y * w + x] = sq[(y0 + y) * n + x0 + x];
        bootscreen_logo_w = w;
        bootscreen_logo_h = h;
        ok = 1;
    }
done:
    svgk_arena(0, 0);
    if (sq) kfree(sq);
    if (arena) kfree(arena);
    if (stack) kfree(stack);
    if (text) kfree(text);
    return ok;
}

// The copyright, at the top right: the years of the system's making, written
// out (the computer's clock may be wrong: one said 2002)
static void bootscreen_copyright(void) {
    const char* t = "\xA9 2026-2027 Alberto Sanfelice";
    int w = get_prop_string_width(t);
    draw_prop_string(t, fb_width - w - 24, 18, 0xFF5A5A5A);
}

void draw_bootscreen_background() {
    draw_rect(0, 0, fb_width, fb_height, BOOT_BG);
    if (bootscreen_logo_px) {
        // in the middle, a little above (the steps are written below)
        int cx = (fb_width - bootscreen_logo_w) / 2;
        int cy = fb_height * 45 / 100 - bootscreen_logo_h / 2;
        for (int y = 0; y < bootscreen_logo_h; y++)
            for (int x = 0; x < bootscreen_logo_w; x++) {
                uint32_t v = bootscreen_logo_px[y * bootscreen_logo_w + x];
                int a = (int)(v >> 24);
                if (a == 255) draw_pixel(cx + x, cy + y, v);
                else if (a) blend_pixel(cx + x, cy + y, v | 0xFF000000u, a);
            }
    }
    bootscreen_copyright();
    swap_buffers(); // Manda l'immagine finita a schermo
}

void bootscreen_status(const char* msg) {
    int text_x = 50;
    int text_y = fb_height - 60; // In basso
    int area_w = fb_width - 100;

    
    draw_rect(text_x, text_y - 5, area_w, 30, BOOT_BG);
    
    draw_prop_string_bold(msg, text_x, text_y, 0xFF000000);
    swap_buffers(); 
    
    // Ora generiamo un'attesa per permettere all'utente di leggere cosa sta succedendo
    sleep(1000);
}

// ==========================================
// SOTTOSISTEMA PCI (Peripheral Component Interconnect)
// ==========================================

uint32_t pci_read_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t address = (uint32_t)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((uint32_t)0x80000000));
    outl(0xCF8, address);
    return inl(0xCFC);
}

void pci_write_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
    uint32_t address = (uint32_t)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((uint32_t)0x80000000));
    outl(0xCF8, address);
    outl(0xCFC, value);
}

uint16_t pci_read_word(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t dword = pci_read_dword(bus, slot, func, offset);
    return (uint16_t)((dword >> ((offset & 2) * 8)) & 0xFFFF);
}

void pci_scan() {
    print_term("Scanning the PCI bus...");
    int found = 0;

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint16_t vendor = pci_read_word(bus, slot, 0, 0);
            
            if (vendor != 0xFFFF) {
                uint16_t device = pci_read_word(bus, slot, 0, 2);
                uint16_t class_subclass = pci_read_word(bus, slot, 0, 10);
                uint8_t class_id = (class_subclass >> 8) & 0xFF;

                char msg[100];
                char v_str[16], d_str[16];
                itoa_hex(vendor, v_str);
                itoa_hex(device, d_str);

                int idx = 0;
                char* l1 = "Found -> Vendor: "; while(*l1) msg[idx++] = *l1++;
                char* v = v_str; while(*v) msg[idx++] = *v++;
                char* l2 = " Dev: "; while(*l2) msg[idx++] = *l2++;
                char* d = d_str; while(*d) msg[idx++] = *d++;
                
                if (class_id == 0x04) {
                    char* l3 = " [ AUDIO CARD! ]"; while(*l3) msg[idx++] = *l3++;
                }
                
                msg[idx] = '\0';
                print_term(msg);
                found++;
            }
        }
    }
    
    if (found == 0) print_term("No PCI device found.");
}

// ==========================================
// THE SCREEN'S SIZES (Settings > Screen, syscalls 63 and 64)
// The kernel keeps the screen GRUB (or the BIOS) turned on: it works on any
// computer, at one size. Other sizes come from a video driver, one per
// family of cards as on Linux, in /system/drivers/video (drivers/video/ in
// the repository): video_load_drivers runs them at boot, right after the
// disk is mounted; the first one that knows the card registers itself
// (register_video) and the others are freed. Without one, only the boot
// size (Settings says the card is unknown).
// (28-11-2026: before, the Intel GMA and QEMU code was here, in the kernel.)
// ==========================================
#define VIDEO_MAX_MODI VIDEO_SIZES          // 16 (driver_api.h; antem_libc/stdio.h the same)
static int video_modi_w[VIDEO_MAX_MODI], video_modi_h[VIDEO_MAX_MODI];
static int video_nmodi = 0;
static int video_tipo = 0;            // 0 only the boot size, else the driver's kind (VIDEO_KIND_...)

// The kernel's drawing buffer (backbuffer: the boot screen, the panic
// screen) and the dirty rectangles' mirror (shadow_buffer), as big as a
// w x h screen; made again only when it is bigger than they are. 1 if done.
static uint32_t screen_buffers_px = 0;
static int screen_buffers(int w, int h) {
    uint32_t n = (uint32_t)w * (uint32_t)h;
    if (n <= screen_buffers_px && backbuffer && shadow_buffer) return 1;
    uint32_t* b = (uint32_t*)kmalloc(n * 4);
    uint32_t* m = (uint32_t*)kmalloc(n * 4);
    if (!b || !m) { if (b) kfree(b); if (m) kfree(m); return 0; }
    for (uint32_t i = 0; i < n; i++) b[i] = 0xFF000000;
    if (backbuffer) kfree(backbuffer);
    if (shadow_buffer) kfree(shadow_buffer);
    backbuffer = b;
    shadow_buffer = m;
    shadow_ready = 0;
    screen_buffers_px = n;
    return 1;
}

static void video_aggiungi(int w, int h) {
    if (w < 640 || h < 480 || w > SCREEN_MAX || h > SCREEN_MAX || video_nmodi >= VIDEO_MAX_MODI) return;
    for (int i = 0; i < video_nmodi; i++)
        if (video_modi_w[i] == w && video_modi_h[i] == h) return;
    video_modi_w[video_nmodi] = w;
    video_modi_h[video_nmodi] = h;
    video_nmodi++;
}

// The sizes: the driver's, and the boot one (always there)
static void video_init(void) {
    video_nmodi = 0;
    video_tipo = 0;
    if (video_drv) {
        video_tipo = video_drv->kind;
        if (video_drv->panel_w) video_aggiungi(video_drv->panel_w, video_drv->panel_h);
        for (int i = 0; i < video_drv->count && i < VIDEO_SIZES; i++) video_aggiungi(video_drv->w[i], video_drv->h[i]);
    }
    video_aggiungi(fb_width, fb_height);
}

int load_driver(const char* path);      // with the drivers, further down
// Every driver in /system/drivers/video, until one recognizes the card
#define VIDEO_DRIVERS "/system/drivers/video"
static void video_load_drivers(void) {
    static char names[16][64];
    int n = ext2_list_dir(VIDEO_DRIVERS, &names[0][0], 64, 16);
    for (int i = 0; i < n && !video_drv; i++) {
        int len = 0;
        while (names[i][len]) len++;
        if (len < 5 || names[i][len - 4] != '.' || names[i][len - 3] != 'd') continue;   // *.drv
        char path[96] = VIDEO_DRIVERS "/";
        int k = 0;
        while (path[k]) k++;
        for (int j = 0; j < len && k < 95; j++) path[k++] = names[i][j];
        path[k] = '\0';
        load_driver(path);
    }
    video_init();
}

// Accende la misura w x h, se e' fra quelle possibili: 0 se ci riesce.
// Chi ha lo schermo va avvisato (video_cambiata, piu' sotto).
static int video_imposta(int w, int h) {
    int ok = 0;
    for (int i = 0; i < video_nmodi; i++)
        if (video_modi_w[i] == w && video_modi_h[i] == h) ok = 1;
    if (!ok) return -1;
    if (w == fb_width && h == fb_height) return 0;
    if (!video_drv) return -1;
    // The screen black first: its rows change length
    int rows = fb_height, pitch = fb_pitch ? fb_pitch : fb_width;
    for (int i = 0; i < rows * pitch; i++) fb[i] = 0xFF000000;
    if (!screen_buffers(w, h)) return -1;        // the kernel's buffers, as big
    if (video_drv->set_mode(w, h) != 0) return -1;
    fb_width = w;
    fb_height = h;
    fb_pitch = w;
    shadow_ready = 0;
    fb_wc_mark();                                // its pages, write-combining
    return 0;
}

// ==========================================
// REAL TIME CLOCK (CMOS)
// ==========================================
uint8_t rtc_second, rtc_minute, rtc_hour, rtc_day, rtc_month, rtc_year;

// Legge un registro specifico dal chip CMOS
uint8_t get_rtc_register(int reg) {
    outb(0x70, reg);
    return inb(0x71);
}

// Controlla se l'orologio sta aggiornando i dati proprio in questo istante
int get_rtc_update_in_progress() {
    outb(0x70, 0x0A);
    return (inb(0x71) & 0x80);
}

// Funzione principale che legge data e ora perfette
void read_rtc() {
    // Aspettiamo che il chip abbia finito di "ticchettare" per non leggere dati a metà
    while (get_rtc_update_in_progress());

    rtc_second = get_rtc_register(0x00);
    rtc_minute = get_rtc_register(0x02);
    rtc_hour   = get_rtc_register(0x04);
    rtc_day    = get_rtc_register(0x07);
    rtc_month  = get_rtc_register(0x08);
    rtc_year   = get_rtc_register(0x09);

    uint8_t registerB = get_rtc_register(0x0B);

    // Se i dati sono nel vecchio formato BCD, li convertiamo nel nostro formato decimale standard
    if (!(registerB & 0x04)) {
        rtc_second = (rtc_second & 0x0F) + ((rtc_second / 16) * 10);
        rtc_minute = (rtc_minute & 0x0F) + ((rtc_minute / 16) * 10);
        rtc_hour = ( (rtc_hour & 0x0F) + (((rtc_hour & 0x70) / 16) * 10) ) | (rtc_hour & 0x80);
        rtc_day = (rtc_day & 0x0F) + ((rtc_day / 16) * 10);
        rtc_month = (rtc_month & 0x0F) + ((rtc_month / 16) * 10);
        rtc_year = (rtc_year & 0x0F) + ((rtc_year / 16) * 10);
    }
}


// ==========================================
// LETTURA RAM HARDWARE (CMOS)
// ==========================================
uint32_t detect_system_ram() {
    // Registri 0x34 e 0x35 del CMOS contengono la memoria oltre i 16MB (in blocchi da 64KB)
    outb(0x70, 0x34);
    uint8_t ext_lo = inb(0x71);
    outb(0x70, 0x35);
    uint8_t ext_hi = inb(0x71);
    
    // Uniamo le due metà (Bitwise shift)
    uint32_t ext_mem_64k = (ext_hi << 8) | ext_lo;
    
    if (ext_mem_64k > 0) {
        // RAM = 16 MB di base + i blocchi estesi convertiti in MB
        return 16 + ((ext_mem_64k * 64) / 1024);
    }
    
    // Fallback per PC storici con RAM < 16MB (Registri 0x30 e 0x31)
    outb(0x70, 0x30);
    uint8_t low = inb(0x71);
    outb(0x70, 0x31);
    uint8_t high = inb(0x71);
    uint32_t ext_mem_kb = (high << 8) | low;
    
    return 1 + (ext_mem_kb / 1024);
}

// ==========================================
// MOUSE PS/2
// ==========================================
void mouse_wait(uint8_t type) {
    uint32_t timeout = 100000;
    if (type == 0) { while (timeout--) { if ((inb(0x64) & 1) == 1) return; } } 
    else { while (timeout--) { if ((inb(0x64) & 2) == 0) return; } }
}

void mouse_init() {
    mouse_wait(1); outb(0x64, 0xA8); 
    mouse_wait(1); outb(0x64, 0x20); 
    mouse_wait(0); uint8_t status = (inb(0x60) | 2); 
    mouse_wait(1); outb(0x64, 0x60); mouse_wait(1); outb(0x60, status);
    mouse_wait(1); outb(0x64, 0xD4); mouse_wait(1); outb(0x60, 0xF4); 
    mouse_wait(0); (void)inb(0x60); 
}


// ============================================================================
// MOUSE VIA INTERRUPT (IRQ12)
// Il controller PS/2 genera un interrupt per ogni byte del mouse. Il gestore
// lo mette subito in un buffer ad anello, e il ciclo principale lo consuma con
// calma. Prima i byte venivano letti solo fra un fotogramma e l'altro: durante
// un disegno lungo il controller, che ha un buffer di un solo byte, perdeva i
// successivi e il cursore si "trascinava". Ora nessun byte va perso, qualunque
// cosa stia facendo il sistema.
// Indici a 8 bit: arrivati a 255 ripartono da 0 da soli, quindi il buffer da
// 256 posti si avvolge senza nessun calcolo di modulo.
// ============================================================================
volatile uint8_t mouse_ring[256];
volatile uint8_t mouse_ring_head = 0;   // lo avanza l'interrupt
volatile uint8_t mouse_ring_tail = 0;   // lo avanza il ciclo principale

void mouse_irq_handler(void) {
    uint8_t st = inb(0x64);
    if (st == 0xFF) return;                     // no controller there (see the main loop)

    // Il byte e' davvero del mouse solo se il bit 5 e' acceso. Un tasto non va
    // toccato: e' della tastiera, che resta letta in polling.
    if ((st & 0x21) == 0x21) {
        uint8_t b = inb(0x60);
        uint8_t next = (uint8_t)(mouse_ring_head + 1);
        if (next != mouse_ring_tail) {          // buffer pieno: il byte si perde
            mouse_ring[mouse_ring_head] = b;
            mouse_ring_head = next;
        }
    }

    // Fine interrupt: prima al PIC secondario, a cui e' collegato il mouse,
    // poi al primario, attraverso cui il secondario arriva alla CPU.
    outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

// Compone i pacchetti PS/2 del mouse, un byte alla volta (quelli del buffer ad
// anello). Quando un pacchetto e' completo restituisce 1 e scrive spostamento
// e pulsanti (bit 0 sinistro, 1 destro, 2 centrale); dy e' verso l'alto, come
// lo manda il mouse. Il ciclo principale ne fa eventi per chi ha lo schermo.
static int mouse_packet_add(uint8_t b, int* dx, int* dy, int* buttons) {
    static uint8_t pkt[3];
    static int n = 0;
    pkt[n++] = b;

    // RISINCRONIZZAZIONE: nel primo byte di ogni pacchetto il bit 3 vale
    // sempre 1. Se durante un render lungo il buffer PS/2 perde un byte,
    // senza questo controllo la sequenza resta sfasata per sempre e la
    // freccia impazzisce.
    if (n == 1 && !(pkt[0] & 0x08)) {
        n = 0;   // byte spurio: scartato, restiamo allineati
        return 0;
    }
    if (n < 3) return 0;
    n = 0;

    // GLI SPOSTAMENTI SONO NUMERI A 9 BIT: gli 8 bit bassi stanno nei
    // byte 1 e 2, il SEGNO nei bit 4 (X) e 5 (Y) del primo byte.
    // Leggerli come semplici int8_t funziona solo finche' il mouse si
    // sposta di meno di 128 unita' per pacchetto: nei movimenti veloci
    // il valore cambiava segno e la freccia saltava all'indietro,
    // tanto che sembrava sparire.
    uint8_t mflags = pkt[0];
    *dx = pkt[1];
    *dy = pkt[2];
    if (mflags & 0x10) *dx -= 256;
    if (mflags & 0x20) *dy -= 256;

    // OVERFLOW (bit 6/7): il movimento era piu' ampio di quanto stia
    // nel pacchetto. Invece di azzerarlo, e fermare la freccia, si
    // prende il massimo nella direzione giusta.
    if (mflags & 0x40) *dx = (mflags & 0x10) ? -255 : 255;
    if (mflags & 0x80) *dy = (mflags & 0x20) ? -255 : 255;

    *buttons = mflags & 0x07;
    return 1;
}

static void k_exit_to(regs_t* r);
static void k_take(void);
// The mouse's IRQ with the kernel lock (see PROCESSORS)
void mouse_entry(regs_t* r) {
    k_take();
    mouse_irq_handler();
    k_exit_to(r);
}

// Stessa struttura del gestore del timer, ma senza cambio di processo
__attribute__((naked)) void isr44_mouse() {
    asm volatile(
        "pushal \n"
        "push %ds \n"
        "push %es \n"
        "push %fs \n"
        "push %gs \n"
        "push %esp \n"
        "call mouse_entry \n"
        "add $4, %esp \n"
        "pop %gs \n"
        "pop %fs \n"
        "pop %es \n"
        "pop %ds \n"
        "popal \n"
        "iret \n"
    );
}

// ==========================================
// BLOCK DEVICES
// Every disk the system knows, in one list: the disk in memory (the
// disk.img module GRUB loaded) and up to four ATA disks (primary and
// secondary channel, master and slave). Each has its size, its model and a
// write permission. On top of a disk sit its MBR partitions.
// The root volume is where the system's ext2 lives: a disk, its first
// sector and its size (the whole disk, or a partition), mounted by ext2.c
// as ext2_root; ext2 reads and writes through blk_read and blk_write,
// always inside the volume's bounds. Only the root volume can be written:
// every other disk and partition is read-only, so a disk with another
// system on it (the Eee PC) is never changed.
// ==========================================
#define DISK_MAX  5
#define DISK_RAM  1
#define DISK_ATA  2
#define DISK_AHCI 3
#define ATA_TIMEOUT 5000000          // status polls before giving up (seconds on real hardware)

typedef struct {
    int type;                        // DISK_RAM or DISK_ATA
    uint16_t io, ctrl;               // ATA command and control ports
    int slave;                       // 0 master, 1 slave
    int channel;                     // 0 primary, 1 secondary
    int lba48;                       // the disk understands 48-bit addresses
    uint32_t sectors;                // size in 512-byte sectors
    int writable;                    // writes allowed (only the root disk)
    int target;                      // unlocked as an installation target (raw writes)
    uint8_t* ram;                    // DISK_RAM: where it is
    volatile uint32_t* port;         // DISK_AHCI: the port registers
    uint8_t* dma;                    // DISK_AHCI: command list, FIS, table, bounce buffer
    int ahci_index;                  // DISK_AHCI: port number
    char model[41];
} disk_t;

static int ahci_transfer(disk_t* d, uint32_t lba, uint8_t* buf, int write, int flush);   // further down
static int ahci_command(disk_t* d, uint8_t cmd, uint32_t lba, int write);

static disk_t disks[DISK_MAX];
static int disk_count = 0;

#define PART_MAX 16
typedef struct {
    int disk;                        // index in disks[]
    int number;                      // 1-4 primary, 5+ logical (as Linux counts them)
    uint8_t type;                    // MBR type byte (0x07 NTFS, 0x0C FAT32, 0x83 Linux...)
    int bootable;
    uint32_t start, sectors;
} part_t;

static part_t parts[PART_MAX];
static int part_count = 0;

static int root_disk = -1;           // the root volume: disk, first sector, size
static uint32_t root_start = 0, root_sectors = 0;
static int root_part = -1;           // its partition, -1 if it is the whole disk

// 400 ns: four reads of the control port, as the ATA standard asks after
// selecting a drive
static void ata_delay(disk_t* d) {
    inb(d->ctrl); inb(d->ctrl); inb(d->ctrl); inb(d->ctrl);
}

// Waits until the drive is not busy. With want_drq, also until it asks for
// data. 0 on error, timeout or no drive.
static int ata_wait(disk_t* d, int want_drq) {
    for (int i = 0; i < ATA_TIMEOUT; i++) {
        uint8_t st = inb(d->io + 7);
        if (st == 0xFF) return 0;            // nothing on the bus
        if (st & 0x80) continue;             // BSY
        if (st & 0x21) return 0;             // ERR or DF
        if (!want_drq) return 1;
        if (st & 0x08) return 1;             // DRQ
    }
    return 0;
}

// One sector in PIO mode, read or written
static int ata_transfer(disk_t* d, uint32_t lba, uint8_t* buf, int write, int flush) {
    int ext = d->lba48 && lba >= 0x0FFFFFFF;
    uint8_t sel = (uint8_t)((ext ? 0x40 : (0xE0 | ((lba >> 24) & 0x0F))) | (d->slave << 4));
    outb(d->io + 6, sel);
    ata_delay(d);
    if (!ata_wait(d, 0)) return 0;
    if (ext) {
        outb(d->io + 2, 0);
        outb(d->io + 3, (uint8_t)(lba >> 24));
        outb(d->io + 4, 0);
        outb(d->io + 5, 0);
    }
    outb(d->io + 2, 1);
    outb(d->io + 3, (uint8_t)lba);
    outb(d->io + 4, (uint8_t)(lba >> 8));
    outb(d->io + 5, (uint8_t)(lba >> 16));
    outb(d->io + 7, write ? (ext ? 0x34 : 0x30) : (ext ? 0x24 : 0x20));
    if (!ata_wait(d, 1)) return 0;
    uint16_t* w = (uint16_t*)buf;
    if (write) {
        for (int i = 0; i < 256; i++) outw(d->io, w[i]);
        if (!ata_wait(d, 0)) return 0;
        if (flush) {
            outb(d->io + 7, 0xE7);           // FLUSH CACHE
            if (!ata_wait(d, 0)) return 0;
        }
    } else {
        for (int i = 0; i < 256; i++) w[i] = inw(d->io);
    }
    return 1;
}

// A sector of disk i: 1 on success
static int disk_read(int i, uint32_t lba, uint8_t* buf) {
    if (i < 0 || i >= disk_count || lba >= disks[i].sectors) return 0;
    disk_t* d = &disks[i];
    if (d->type == DISK_RAM) {
        const uint32_t* src = (const uint32_t*)(d->ram + lba * 512);
        uint32_t* dst = (uint32_t*)buf;
        for (int k = 0; k < 128; k++) dst[k] = src[k];
        return 1;
    }
    if (d->type == DISK_AHCI) return ahci_transfer(d, lba, buf, 0, 0);
    return ata_transfer(d, lba, buf, 0, 0);
}

// INSTALLING. A disk becomes an installation target only on request
// (disk_unlock: never the system's disk, never the one in memory); then
// raw writes may go anywhere on it, without flushing the disk cache after
// every sector (a real hard disk would take ages), and disk_flush at the
// end makes sure everything reached the platter.
static int disk_unlock(int i) {
    if (i < 0 || i >= disk_count || i == root_disk || disks[i].type == DISK_RAM) return -1;
    disks[i].target = 1;
    return 0;
}

static int disk_write_raw(int i, uint32_t lba, const uint8_t* buf) {
    if (i < 0 || i >= disk_count || lba >= disks[i].sectors || !disks[i].target) return 0;
    disk_t* d = &disks[i];
    if (d->type == DISK_AHCI) return ahci_transfer(d, lba, (uint8_t*)buf, 1, 0);
    if (d->type == DISK_ATA)  return ata_transfer(d, lba, (uint8_t*)buf, 1, 0);
    return 0;
}

int blk_flush(int i);
static int disk_flush(int i) {
    if (i < 0 || i >= disk_count || !disks[i].target) return 0;
    return blk_flush(i);
}

// What ext2 uses (ext2.c): sectors of any disk. Writes go only to the
// root disk (writable) or to an installation target (unlocked), without a
// cache flush per sector: ext2 flushes once at the end of each operation.
int blk_read(int disk, uint32_t lba, uint8_t* buf) { return disk_read(disk, lba, buf); }

int blk_write(int i, uint32_t lba, const uint8_t* buf) {
    if (i < 0 || i >= disk_count || lba >= disks[i].sectors) return 0;
    disk_t* d = &disks[i];
    if (!d->writable && !d->target) return 0;
    if (d->type == DISK_RAM) {
        const uint32_t* src = (const uint32_t*)buf;
        uint32_t* dst = (uint32_t*)(d->ram + lba * 512);
        for (int k = 0; k < 128; k++) dst[k] = src[k];
        return 1;
    }
    if (d->type == DISK_AHCI) return ahci_transfer(d, lba, (uint8_t*)buf, 1, 0);
    return ata_transfer(d, lba, (uint8_t*)buf, 1, 0);
}

int blk_flush(int i) {
    if (i < 0 || i >= disk_count || (!disks[i].writable && !disks[i].target)) return 0;
    disk_t* d = &disks[i];
    if (d->type == DISK_RAM) return 1;
    if (d->type == DISK_AHCI) return ahci_command(d, 0xEA, 0, 0);
    outb(d->io + 6, (uint8_t)(0xE0 | (d->slave << 4)));
    ata_delay(d);
    outb(d->io + 7, 0xE7);
    return ata_wait(d, 0);
}

// The disk in memory (GRUB's disk.img module)
static void disk_add_ram(uint8_t* ram, uint32_t sectors) {
    if (disk_count >= DISK_MAX) return;
    disk_t* d = &disks[disk_count++];
    for (int k = 0; k < (int)sizeof(disk_t); k++) ((char*)d)[k] = 0;
    d->type = DISK_RAM;
    d->ram = ram;
    d->sectors = sectors;
    const char* m = "disk.img (in memory)";
    for (int k = 0; m[k]; k++) d->model[k] = m[k];
}

// IDENTIFY on one of the four ATA positions: adds the disk if there is one.
// CD and DVD drives (ATAPI) answer with a signature and are skipped.
static void ata_probe(uint16_t io, uint16_t ctrl, int channel, int slave) {
    if (disk_count >= DISK_MAX) return;
    if (inb(io + 7) == 0xFF) return;                 // empty channel (floating bus)
    disk_t t;
    for (int k = 0; k < (int)sizeof(disk_t); k++) ((char*)&t)[k] = 0;
    t.type = DISK_ATA; t.io = io; t.ctrl = ctrl; t.slave = slave; t.channel = channel;

    outb(io + 6, (uint8_t)(0xA0 | (slave << 4)));
    ata_delay(&t);
    outb(io + 2, 0); outb(io + 3, 0); outb(io + 4, 0); outb(io + 5, 0);
    outb(io + 7, 0xEC);                              // IDENTIFY
    if (inb(io + 7) == 0) return;                    // no drive in this position
    int i;
    for (i = 0; i < ATA_TIMEOUT && (inb(io + 7) & 0x80); i++) ;
    if (i == ATA_TIMEOUT) return;
    if (inb(io + 4) || inb(io + 5)) return;          // ATAPI or SATA bridge: not a hard disk
    if (!ata_wait(&t, 1)) return;

    uint16_t id[256];
    for (int k = 0; k < 256; k++) id[k] = inw(io);
    t.lba48 = (id[83] & (1 << 10)) != 0;
    if (t.lba48 && !id[102] && !id[103])
        t.sectors = ((uint32_t)id[101] << 16) | id[100];
    else if (t.lba48)
        t.sectors = 0xFFFFFFFFu;                     // over 2 TB: the first 2 TB
    else
        t.sectors = ((uint32_t)id[61] << 16) | id[60];
    if (!t.sectors) return;
    // The model: 40 characters, two per word with the bytes swapped
    for (int k = 0; k < 20; k++) {
        t.model[2 * k]     = (char)(id[27 + k] >> 8);
        t.model[2 * k + 1] = (char)(id[27 + k] & 0xFF);
    }
    t.model[40] = '\0';
    for (int k = 39; k >= 0 && (t.model[k] == ' ' || !t.model[k]); k--) t.model[k] = '\0';
    disks[disk_count++] = t;
}

// ==========================================
// AHCI (SATA in AHCI mode, what almost every PC since 2008 uses)
// Polling, no interrupts, one sector per command. Each port gets one 4 KB
// page from the DMA heap (identity mapped: physical = virtual):
//   +0     the command list (32 headers of 32 bytes; only slot 0 is used)
//   +1024  the received FIS area (256 bytes)
//   +2048  the command table: the command FIS, then one PRDT entry at +0x80
//   +3072  a 512-byte bounce buffer: the disk only ever reads and writes
//          here, never into an app's memory (whose addresses are virtual)
// ==========================================
#define AHCI_GHC   0x04
#define AHCI_PI    0x0C
#define PX_CLB     0x00
#define PX_FB      0x08
#define PX_IS      0x10
#define PX_CMD     0x18
#define PX_TFD     0x20
#define PX_SIG     0x24
#define PX_SSTS    0x28
#define PX_SERR    0x30
#define PX_CI      0x38
#define PREG(d, r) ((d)->port[(r) / 4])

// One command in slot 0: an H2D register FIS with cmd, lba and one sector,
// the data in the bounce buffer. 1 on success.
static int ahci_command(disk_t* d, uint8_t cmd, uint32_t lba, int write) {
    uint8_t* cl  = d->dma;                 // command list
    uint8_t* tbl = d->dma + 2048;          // command table
    uint32_t buf = (uint32_t)(d->dma + 3072);
    for (int i = 0; i < 32; i++) cl[i] = 0;
    for (int i = 0; i < 0x90; i++) tbl[i] = 0;
    // Header: FIS length 5 dwords, write flag (bit 6), one PRDT entry
    *(uint32_t*)(cl + 0) = 5 | (write ? (1u << 6) : 0) | (1u << 16);
    *(uint32_t*)(cl + 8) = (uint32_t)tbl;
    // The command FIS
    tbl[0] = 0x27;                         // host to device
    tbl[1] = 0x80;                         // it is a command
    tbl[2] = cmd;
    tbl[4] = (uint8_t)lba; tbl[5] = (uint8_t)(lba >> 8); tbl[6] = (uint8_t)(lba >> 16);
    tbl[7] = 0x40;                         // LBA mode
    tbl[8] = (uint8_t)(lba >> 24);
    tbl[12] = (cmd == 0xEC || cmd == 0xEA) ? 0 : 1;   // one sector
    // The PRDT entry: 512 bytes in the bounce buffer
    *(uint32_t*)(tbl + 0x80) = buf;
    *(uint32_t*)(tbl + 0x8C) = 511;

    for (int i = 0; i < ATA_TIMEOUT && (PREG(d, PX_TFD) & 0x88); i++) ;   // BSY or DRQ
    if (PREG(d, PX_TFD) & 0x88) return 0;
    PREG(d, PX_IS) = 0xFFFFFFFFu;
    PREG(d, PX_CI) = 1;
    for (int i = 0; i < ATA_TIMEOUT; i++) {
        if (PREG(d, PX_IS) & (1u << 30)) return 0;     // task file error
        if (!(PREG(d, PX_CI) & 1)) break;
    }
    if (PREG(d, PX_CI) & 1) return 0;
    return !(PREG(d, PX_TFD) & 0x01);                  // ERR
}

static int ahci_transfer(disk_t* d, uint32_t lba, uint8_t* buf, int write, int flush) {
    uint32_t* bounce = (uint32_t*)(d->dma + 3072);
    if (write) {
        for (int i = 0; i < 128; i++) bounce[i] = ((uint32_t*)buf)[i];
        if (!ahci_command(d, 0x35, lba, 1)) return 0;   // WRITE DMA EXT
        return flush ? ahci_command(d, 0xEA, 0, 0) : 1; // FLUSH CACHE EXT
    }
    if (!ahci_command(d, 0x25, lba, 0)) return 0;       // READ DMA EXT
    for (int i = 0; i < 128; i++) ((uint32_t*)buf)[i] = bounce[i];
    return 1;
}

// Stops a port's command engine (needed before changing its memory)
static int ahci_port_stop(volatile uint32_t* port) {
    port[PX_CMD / 4] &= ~(1u << 0);                     // ST
    for (int i = 0; i < ATA_TIMEOUT && (port[PX_CMD / 4] & (1u << 15)); i++) ;   // CR
    port[PX_CMD / 4] &= ~(1u << 4);                     // FRE
    for (int i = 0; i < ATA_TIMEOUT && (port[PX_CMD / 4] & (1u << 14)); i++) ;   // FR
    return !(port[PX_CMD / 4] & ((1u << 15) | (1u << 14)));
}

// One AHCI controller: every port with an ATA disk on it becomes a disk
static void ahci_init(uint8_t bus, uint8_t slot, uint8_t func) {
    uint32_t abar = pci_read_dword(bus, slot, func, 0x24) & 0xFFFFFFF0u;
    if (!abar || (abar >= 0x40000000u && abar < 0x48000000u)) return;   // the apps' zone
    // Memory space and bus mastering on (the disk writes into our memory)
    uint32_t cmd = pci_read_dword(bus, slot, func, 0x04);
    pci_write_dword(bus, slot, func, 0x04, cmd | 0x06);
    volatile uint32_t* hba = (volatile uint32_t*)abar;
    hba[AHCI_GHC / 4] |= (1u << 31);                    // AHCI mode on
    uint32_t pi = hba[AHCI_PI / 4];
    for (int p = 0; p < 32 && disk_count < DISK_MAX; p++) {
        if (!(pi & (1u << p))) continue;
        volatile uint32_t* port = (volatile uint32_t*)(abar + 0x100 + p * 0x80);
        uint32_t ssts = port[PX_SSTS / 4];
        if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) continue;      // no device, or asleep
        if (port[PX_SIG / 4] != 0x00000101u) continue;                     // not a hard disk (ATAPI...)
        if (!ahci_port_stop(port)) continue;
        uint8_t* mem = (uint8_t*)kmalloc_dma(4096);
        if (!mem) return;
        for (int i = 0; i < 4096; i++) mem[i] = 0;
        port[PX_CLB / 4] = (uint32_t)mem;        port[PX_CLB / 4 + 1] = 0;
        port[PX_FB / 4]  = (uint32_t)mem + 1024; port[PX_FB / 4 + 1] = 0;
        port[PX_SERR / 4] = 0xFFFFFFFFu;
        port[PX_IS / 4] = 0xFFFFFFFFu;
        port[PX_CMD / 4] |= (1u << 4);                  // FRE
        port[PX_CMD / 4] |= (1u << 0);                  // ST

        disk_t t;
        for (int k = 0; k < (int)sizeof(disk_t); k++) ((char*)&t)[k] = 0;
        t.type = DISK_AHCI; t.port = port; t.dma = mem; t.ahci_index = p; t.lba48 = 1;
        if (!ahci_command(&t, 0xEC, 0, 0)) continue;   // IDENTIFY
        uint16_t* id = (uint16_t*)(mem + 3072);
        if (!id[102] && !id[103]) t.sectors = ((uint32_t)id[101] << 16) | id[100];
        else                      t.sectors = 0xFFFFFFFFu;
        if (!t.sectors) t.sectors = ((uint32_t)id[61] << 16) | id[60];
        for (int k = 0; k < 20; k++) {
            t.model[2 * k]     = (char)(id[27 + k] >> 8);
            t.model[2 * k + 1] = (char)(id[27 + k] & 0xFF);
        }
        t.model[40] = '\0';
        for (int k = 39; k >= 0 && (t.model[k] == ' ' || !t.model[k]); k--) t.model[k] = '\0';
        if (t.sectors) disks[disk_count++] = t;
    }
}

// What the PCI scan found, for dmesg
#define STORAGE_MAX 4
static char storage_log[STORAGE_MAX][96];
static int storage_count = 0;

static void storage_note(uint8_t bus, uint8_t slot, uint8_t func, uint16_t ven, uint16_t dev,
                         const char* what, uint32_t a, uint32_t b) {
    if (storage_count >= STORAGE_MAX) return;
    char* m = storage_log[storage_count++];
    char n[16];
    int k = 0;
    const char* t = "Storage: PCI ";
    while (*t) m[k++] = *t++;
    itoa(bus, n); for (char* c = n; *c; c++) m[k++] = *c;
    m[k++] = ':';
    itoa(slot, n); for (char* c = n; *c; c++) m[k++] = *c;
    m[k++] = '.';
    itoa(func, n); for (char* c = n; *c; c++) m[k++] = *c;
    m[k++] = ' ';
    itoa_hex(ven, n); for (char* c = n; *c; c++) m[k++] = *c;
    m[k++] = ':';
    itoa_hex(dev, n); for (char* c = n; *c; c++) m[k++] = *c;
    m[k++] = ' ';
    for (t = what; *t && k < 70; t++) m[k++] = *t;
    if (a) { m[k++] = ' '; itoa_hex(a, n); for (char* c = n; *c && k < 82; c++) m[k++] = *c; }
    if (b) { m[k++] = ' '; itoa_hex(b, n); for (char* c = n; *c && k < 94; c++) m[k++] = *c; }
    m[k] = '\0';
}

// Every disk controller on the PCI bus (class 01): IDE in legacy mode
// (the classic ports), IDE in native mode (the ports come from the BARs:
// "Enhanced" in many BIOSes), AHCI. Without any (an old machine), the
// classic ports anyway.
static void ata_probe_all(void) {
    int legacy_done = 0;
    for (int bus = 0; bus < 8; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            if (pci_read_word((uint8_t)bus, (uint8_t)slot, 0, 0) == 0xFFFF) continue;
            int funcs = (pci_read_dword((uint8_t)bus, (uint8_t)slot, 0, 0x0C) & 0x00800000u) ? 8 : 1;
            for (int f = 0; f < funcs; f++) {
                uint32_t idr = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0);
                if ((idr & 0xFFFF) == 0xFFFF) continue;
                uint32_t cls = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x08);
                uint8_t c = cls >> 24, sub = (cls >> 16) & 0xFF, pif = (cls >> 8) & 0xFF;
                if (c != 0x01) continue;
                uint16_t ven = idr & 0xFFFF, dev = idr >> 16;
                if (sub == 0x06 && pif == 0x01) {                    // SATA, AHCI
                    storage_note(bus, slot, f, ven, dev, "SATA AHCI at",
                                 pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x24) & ~0xFu, 0);
                    ahci_init((uint8_t)bus, (uint8_t)slot, (uint8_t)f);
                } else if (sub == 0x01 || sub == 0x05 || sub == 0x06) {   // IDE (or SATA as IDE)
                    // Turn on I/O space access, which native mode needs
                    uint32_t cmd = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x04);
                    pci_write_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x04, cmd | 0x01);
                    for (int ch = 0; ch < 2; ch++) {
                        int native = (pif >> (ch * 2)) & 1;
                        uint16_t io, ctrl;
                        if (native) {
                            io   = (uint16_t)(pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x10 + ch * 8) & 0xFFFC);
                            ctrl = (uint16_t)((pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x14 + ch * 8) & 0xFFFC) + 2);
                            if (!io || ctrl == 2) continue;
                        } else {
                            if (legacy_done & (1 << ch)) continue;  // the classic ports, only once
                            legacy_done |= 1 << ch;
                            io = ch ? 0x170 : 0x1F0;
                            ctrl = ch ? 0x376 : 0x3F6;
                        }
                        storage_note(bus, slot, f, ven, dev, native ? "IDE native at" : "IDE legacy at", io, ctrl);
                        ata_probe(io, ctrl, ch, 0);
                        ata_probe(io, ctrl, ch, 1);
                    }
                } else {
                    storage_note(bus, slot, f, ven, dev, "unknown storage, class 01", (uint32_t)sub << 8 | pif, 0);
                }
            }
        }
    }
    if (!legacy_done && !storage_count) {          // no PCI storage at all: try the classic ports
        ata_probe(0x1F0, 0x3F6, 0, 0);
        ata_probe(0x1F0, 0x3F6, 0, 1);
        ata_probe(0x170, 0x376, 1, 0);
        ata_probe(0x170, 0x376, 1, 1);
    }
}

// One partition, if it makes sense (non-empty, inside the disk)
static void part_add(int disk, int number, const uint8_t* e, uint32_t base) {
    uint8_t type = e[4];
    uint32_t start = base + (e[8] | (e[9] << 8) | (e[10] << 16) | ((uint32_t)e[11] << 24));
    uint32_t count = e[12] | (e[13] << 8) | (e[14] << 16) | ((uint32_t)e[15] << 24);
    if (!type || !count || part_count >= PART_MAX) return;
    if (start >= disks[disk].sectors || count > disks[disk].sectors - start) return;
    part_t* p = &parts[part_count++];
    p->disk = disk; p->number = number; p->type = type;
    p->bootable = (e[0] == 0x80);
    p->start = start; p->sectors = count;
}

static int part_is_extended(uint8_t t) { return t == 0x05 || t == 0x0F || t == 0x85; }

// The MBR of a disk: four primary entries, and the logical partitions in
// the chain of an extended one. Read-only. A disk without the 0x55AA
// signature (an ext2 image like disk.img) has no partitions.
static void part_scan(int disk) {
    static uint8_t mbr[512], ebr[512];
    if (!disk_read(disk, 0, mbr) || mbr[510] != 0x55 || mbr[511] != 0xAA) return;
    int logical = 5;
    for (int i = 0; i < 4; i++) {
        const uint8_t* e = mbr + 446 + i * 16;
        part_add(disk, i + 1, e, 0);
        if (!part_is_extended(e[4])) continue;
        uint32_t ext_start = e[8] | (e[9] << 8) | (e[10] << 16) | ((uint32_t)e[11] << 24);
        uint32_t next = ext_start;
        for (int guard = 0; guard < 32 && next; guard++) {   // a broken chain cannot loop forever
            if (!disk_read(disk, next, ebr) || ebr[510] != 0x55 || ebr[511] != 0xAA) break;
            part_add(disk, logical++, ebr + 446, next);
            const uint8_t* link = ebr + 446 + 16;
            uint32_t rel = link[8] | (link[9] << 8) | (link[10] << 16) | ((uint32_t)link[11] << 24);
            next = (part_is_extended(link[4]) && rel) ? ext_start + rel : 0;
        }
    }
}

// Is there an ext2 at this place? (the magic 0xEF53 at byte 56 of the
// superblock, which starts at byte 1024)
static int has_ext2(int disk, uint32_t start) {
    static uint8_t sec[512];
    if (!disk_read(disk, start + 2, sec)) return 0;
    return (sec[56] | (sec[57] << 8)) == 0xEF53;
}

// Finds the root volume: the disk in memory if there is one; otherwise the
// first ATA disk with ext2 at sector 0 (an image like disk.img written
// whole), or the first Linux partition (0x83) with ext2. Only the root disk
// becomes writable.
static void root_choose(void) {
    for (int i = 0; i < disk_count && root_disk < 0; i++) {
        if (disks[i].type == DISK_RAM && has_ext2(i, 0)) {
            root_disk = i; root_start = 0; root_sectors = disks[i].sectors;
        }
    }
    for (int i = 0; i < disk_count && root_disk < 0; i++) {
        if (disks[i].type == DISK_ATA && has_ext2(i, 0)) {
            root_disk = i; root_start = 0; root_sectors = disks[i].sectors;
        }
    }
    for (int k = 0; k < part_count && root_disk < 0; k++) {
        if (parts[k].type == 0x83 && has_ext2(parts[k].disk, parts[k].start)) {
            root_disk = parts[k].disk; root_part = k;
            root_start = parts[k].start; root_sectors = parts[k].sectors;
        }
    }
    if (root_disk >= 0) disks[root_disk].writable = 1;
}

// The Unix time (seconds since 1-1-1970) from the motherboard clock, which
// keeps a two-digit year: read as 2000 + year. ext2 stamps files with it.
uint32_t unix_time_now(void) {
    read_rtc();
    static const int giorni_mese[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int anno = 2000 + rtc_year;
    uint32_t giorni = 0;
    for (int a = 1970; a < anno; a++)
        giorni += ((a % 4 == 0 && a % 100 != 0) || a % 400 == 0) ? 366 : 365;
    for (int m = 1; m < rtc_month && m <= 12; m++) {
        giorni += giorni_mese[m - 1];
        if (m == 2 && ((anno % 4 == 0 && anno % 100 != 0) || anno % 400 == 0)) giorni++;
    }
    giorni += rtc_day - 1;
    return giorni * 86400u + (rtc_hour & 0x7F) * 3600u + rtc_minute * 60u + rtc_second;
}

// ==========================================
// LOADABLE KERNEL MODULES (LKM) LOADER
// ==========================================
int load_driver(const char* path) {
    uint32_t file_size = 0;
    
    // 1. Chiediamo al file system quanto è grande il file del driver
    if (!ext2_read_file(path, NULL, 0, &file_size)) return -1; // File inesistente
    if (file_size == 0) return -2; // File vuoto

    // 2. Allochiamo la RAM direttamente nel Kernel Heap (Ring 0, Nessun limite di Page Table)
    void* driver_mem = kmalloc(file_size);
    if (!driver_mem) return -3; // OOM (Memoria Esaurita)

    // 3. Copiamo fisicamente il codice macchina dal disco alla RAM
    if (!ext2_read_file(path, (char*)driver_mem, file_size, &file_size)) {
        kfree(driver_mem);
        return -4; // Errore di lettura disco
    }

    // 4. LA MAGIA: Passiamo al driver la SUA STESSA posizione in memoria
    int (*driver_entry)(kernel_api_t*, void*) = (int (*)(kernel_api_t*, void*))driver_mem;

    // 5. Inneschiamo il Driver passandogli la "driver_api" e la sua Base (driver_mem)
    int result = driver_entry(&driver_api, driver_mem);

    // 1: the driver stays (it registered itself). Anything else: it is not
    // this computer's hardware, or it only ran once; its memory goes back.
    if (result != 1) kfree(driver_mem);
    return result;
}


// ==========================================
// GESTIONE DELLA MEMORIA (HEAP)
// ==========================================
// Decidiamo di far partire il nostro "Magazzino" dal Mega numero 16 della RAM
// (Un posto sicuro e lontano dal Kernel e dalla scheda video)
#define HEAP_START 0x01000000 
#define HEAP_SIZE  0x01000000 // 16 Megabyte di spazio a disposizione


// ==========================================
// PHYSICAL FRAME ALLOCATOR (Dinamico)
// ==========================================
uint32_t system_ram_mb = 0;
uint32_t pfa_start_addr = 0x02000000; // La RAM delle app inizia sempre dopo i primi 32 MB
uint32_t pfa_max_frames = 0;
uint32_t pfa_total_memory = 0;
uint32_t pfa_riservati = 0;           // pagine che non sono RAM libera (buchi, moduli)

// Every frame from pfa_start_addr up to the top of the RAM (at most 4 GB:
// without PAE a 32-bit processor sees no further), one bit each. Since
// 29-11-2026 the RAM above 1 GB is used too: the kernel reaches it through
// kmap. Two kinds of frames:
//   - low, below PFA_LOW_END: the kernel sees them as they are. Its heap
//     grows there (pfa_alloc_low_run), and so do GRUB's modules;
//   - high, above: for the apps (pfa_alloc_frame takes these first, so
//     the low ones stay for the kernel).
#define PFA_LOW_END 0x40000000u
#define PFA_LIMITE  PFA_LOW_END              // (the old name, for the modules)
uint32_t pfa_bitmap[32768];                  // (4 GB - 32 MB) / 4 KB bits
static uint32_t pfa_low_frames = 0;          // frames below PFA_LOW_END
static uint32_t pfa_hint_high = 0, pfa_hint_low = 0;   // where the last search ended

static void pfa_segna(uint32_t a, uint32_t b, int occupato);   // con la memoria di GRUB, piu' sotto
static int  boot_ram_usabile(void);

// total_ram_mb: la RAM installata, come la misura detect_system_ram. Le
// pagine libere sono quelle che la mappa della memoria di GRUB dice RAM
// (boot_ram_usabile), tolte quelle dei moduli; senza mappa, tutta la RAM
// fino a total_ram_mb, come prima.
void init_pfa(uint32_t total_ram_mb) {
    system_ram_mb = total_ram_mb;

    uint32_t fine = total_ram_mb >= 4095 ? 0xFFFFF000u : total_ram_mb << 20;
    if (fine <= pfa_start_addr) { pfa_max_frames = 0; pfa_total_memory = 0; return; }
    pfa_total_memory = fine - pfa_start_addr;
    pfa_max_frames = pfa_total_memory / 4096;
    pfa_low_frames = (PFA_LOW_END - pfa_start_addr) / 4096;
    if (pfa_low_frames > pfa_max_frames) pfa_low_frames = pfa_max_frames;
    pfa_hint_high = pfa_low_frames / 32;
    pfa_hint_low = 0;

    // Tutto occupato, poi si liberano le zone di RAM vera
    for (uint32_t i = 0; i < 32768; i++) pfa_bitmap[i] = 0xFFFFFFFF;
    if (!boot_ram_usabile()) pfa_segna(pfa_start_addr, fine, 0);
    pfa_riservati = 0;
    for (uint32_t f = 0; f < pfa_max_frames; f++)
        if (pfa_bitmap[f / 32] & (1u << (f % 32))) pfa_riservati++;
}

// A free frame among frames [from, to), starting the search at word *hint
// and going round once. 0 if none.
static uint32_t pfa_take(uint32_t from, uint32_t to, uint32_t* hint) {
    uint32_t w0 = from / 32, w1 = (to + 31) / 32;
    if (w1 <= w0) return 0;
    uint32_t n = w1 - w0;
    uint32_t start = (*hint >= w0 && *hint < w1) ? *hint : w0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t i = w0 + (start - w0 + k) % n;
        if (pfa_bitmap[i] == 0xFFFFFFFF) continue;
        for (int bit = 0; bit < 32; bit++) {
            uint32_t f = i * 32 + bit;
            if (f < from || f >= to || (pfa_bitmap[i] & (1u << bit))) continue;
            pfa_bitmap[i] |= 1u << bit;
            *hint = i;
            return pfa_start_addr + f * 4096;
        }
    }
    return 0;
}

// A frame for an app: high RAM first, then low. Reach it with kmap.
uint32_t pfa_alloc_frame() {
    if (pfa_max_frames == 0) return 0;
    uint32_t f = pfa_take(pfa_low_frames, pfa_max_frames, &pfa_hint_high);
    return f ? f : pfa_take(0, pfa_low_frames, &pfa_hint_low);
}

// A frame the kernel sees as it is (below PFA_LOW_END)
static uint32_t pfa_alloc_low(void) {
    return pfa_take(0, pfa_low_frames, &pfa_hint_low);
}

// n contiguous low frames (for the kernel's heap): the address of the
// first, 0 if there is no such run
static uint32_t pfa_alloc_low_run(uint32_t n) {
    uint32_t run = 0;
    for (uint32_t f = pfa_low_frames; f > 0; f--) {          // from the top down
        uint32_t g = f - 1;
        if (pfa_bitmap[g / 32] & (1u << (g % 32))) { run = 0; continue; }
        if (++run == n) {
            for (uint32_t k = g; k < g + n; k++) pfa_bitmap[k / 32] |= 1u << (k % 32);
            return pfa_start_addr + g * 4096;
        }
    }
    return 0;
}

void pfa_free_frame(uint32_t physical_address) {
    if (physical_address < pfa_start_addr || physical_address >= pfa_start_addr + pfa_total_memory) return;
    uint32_t frame_index = (physical_address - pfa_start_addr) / 4096;
    uint32_t array_index = frame_index / 32;
    uint32_t bit_index = frame_index % 32;
    pfa_bitmap[array_index] &= ~(1u << bit_index); // Lo liberiamo
}


// L'intestazione segreta di ogni blocco (Con Padding)
typedef struct mem_block {
    size_t size;            
    int is_free;            
    struct mem_block* next; 
    // Riempiamo lo spazio residuo per far pesare questa struct esattamente 4096 byte
    uint8_t padding[4096 - 12]; 
} mem_block_t;


// Il "Capo" della lista
mem_block_t* heap_head = (mem_block_t*)HEAP_START;

// Inizializza la RAM (Da chiamare all'avvio)
void init_heap() {
    heap_head->size = HEAP_SIZE - sizeof(mem_block_t);
    heap_head->is_free = 1;
    heap_head->next = NULL;
}


// The heap grows (29-11-2026): when no block is big enough, a run of low
// frames (the kernel sees them as they are) joins the list as one more free
// block, 4 MB at a time (or just what is asked, if no 4 MB run is left).
// Blocks of different runs are not next to each other: kfree only merges
// blocks that really touch.
#define HEAP_CHUNK (4u * 1024 * 1024)
static uint32_t heap_bytes = HEAP_SIZE;          // how big the heap is now
static int heap_grow(size_t size) {
    uint32_t need = (uint32_t)size + sizeof(mem_block_t);
    uint32_t n = (need + 4095) / 4096;
    uint32_t a = 0;
    if (n < HEAP_CHUNK / 4096) a = pfa_alloc_low_run(HEAP_CHUNK / 4096), n = a ? HEAP_CHUNK / 4096 : n;
    if (!a) a = pfa_alloc_low_run(n);
    if (!a) return 0;
    mem_block_t* b = (mem_block_t*)a;
    b->size = n * 4096 - sizeof(mem_block_t);
    b->is_free = 1;
    b->next = NULL;
    mem_block_t* c = heap_head;
    while (c->next) c = c->next;
    c->next = b;
    heap_bytes += n * 4096;
    return 1;
}

static void* kmalloc_try(size_t size);

// Alloca la memoria dinamica
void* kmalloc(size_t size) {
    // Arrotondiamo la dimensione richiesta al multiplo di 4KB più vicino
    if (size % 4096 != 0) size = size + (4096 - (size % 4096));
    void* p = kmalloc_try(size);
    if (!p && heap_grow(size)) p = kmalloc_try(size);
    return p;
}

static void* kmalloc_try(size_t size) {
    mem_block_t* current = heap_head;
    while (current != NULL) {
        if (current->is_free && current->size >= size) {
            if (current->size > size + sizeof(mem_block_t) + 16) {
                mem_block_t* new_block = (mem_block_t*)((uint8_t*)current + sizeof(mem_block_t) + size);
                new_block->size = current->size - size - sizeof(mem_block_t);
                new_block->is_free = 1;
                new_block->next = current->next;
                current->size = size;
                current->next = new_block;
            }
            current->is_free = 0;
            return (void*)((uint8_t*)current + sizeof(mem_block_t));
        }
        current = current->next;
    }
    return NULL; 
}

// Libera la memoria
void kfree(void* ptr) {
    if (!ptr) return;
    
    // Facciamo un passo indietro per leggere l'intestazione segreta
    mem_block_t* block = (mem_block_t*)((uint8_t*)ptr - sizeof(mem_block_t));
    block->is_free = 1;
    
    // De-frammentazione: Se due blocchi vicini sono liberi, li fondiamo in uno solo
    // (only when they touch: the heap's runs are apart, see heap_grow)
    mem_block_t* current = heap_head;
    while (current != NULL) {
        if (current->is_free && current->next != NULL && current->next->is_free &&
            (uint8_t*)current + sizeof(mem_block_t) + current->size == (uint8_t*)current->next) {
            current->size += sizeof(mem_block_t) + current->next->size;
            current->next = current->next->next;
        } else {
            current = current->next;
        }
    }
}


// Il chip DMA antico non vede oltre 16MB: restiamo sotto quella soglia,
// ma SOPRA la fine del kernel (il backbuffer lo porta oltre i 4MB).
#define DMA_HEAP_MIN   0x00800000   // 8 MB: pavimento di sicurezza
#define DMA_HEAP_SIZE  (2 * 1024 * 1024)

extern char kernel_end[];   // simbolo fornito dal linker

mem_block_t* dma_heap_head = 0;   // l'indirizzo vero lo calcola init_dma_heap()

void init_dma_heap() {
    // Partiamo dopo la fine del kernel, arrotondata al megabyte,
    // e comunque mai sotto il pavimento di sicurezza.
    uint32_t base = ((uint32_t)kernel_end + 0xFFFFF) & ~0xFFFFFu;
    if (base < DMA_HEAP_MIN) base = DMA_HEAP_MIN;

    dma_heap_head = (mem_block_t*)base;
    dma_heap_head->size = DMA_HEAP_SIZE - sizeof(mem_block_t);
    dma_heap_head->is_free = 1;
    dma_heap_head->next = NULL;
}

// Identico a kmalloc, ma pesca dal magazzino basso
void* kmalloc_dma(size_t size) {
    if (size % 4096 != 0) size = size + (4096 - (size % 4096));

    mem_block_t* current = dma_heap_head;
    while (current != NULL) {
        if (current->is_free && current->size >= size) {
            // FONDAMENTALE PER IL DMA: Il blocco non deve attraversare un confine di 64KB
            // Se lo fa, scartiamo questo blocco e passiamo al prossimo.
            uint32_t start_addr = (uint32_t)current + sizeof(mem_block_t);
            uint32_t end_addr = start_addr + size - 1;
            // Modifica il divisore per il DMA a 16-bit
            if ((start_addr / 131072) != (end_addr / 131072)) {
                current = current->next;
                continue;
            }

            if (current->size > size + sizeof(mem_block_t) + 16) {
                mem_block_t* new_block = (mem_block_t*)((uint8_t*)current + sizeof(mem_block_t) + size);
                new_block->size = current->size - size - sizeof(mem_block_t);
                new_block->is_free = 1;
                new_block->next = current->next;
                current->size = size;
                current->next = new_block;
            }
            current->is_free = 0;
            return (void*)start_addr;
        }
        current = current->next;
    }
    return NULL; 
}

// Libera la memoria nel magazzino basso (DMA)
void kfree_dma(void* ptr) {
    if (!ptr) return;
    
    // Leggiamo l'intestazione segreta
    mem_block_t* block = (mem_block_t*)((uint8_t*)ptr - sizeof(mem_block_t));
    block->is_free = 1;
    
    // De-frammentazione del DMA Heap
    mem_block_t* current = dma_heap_head;
    while (current != NULL) {
        if (current->is_free && current->next != NULL && current->next->is_free) {
            current->size += sizeof(mem_block_t) + current->next->size;
            current->next = current->next->next;
        } else {
            current = current->next;
        }
    }
}


// ============================================================================
// THE APPS' MEMORY SPACE
// Every app sees its own memory at the same address, USER_BASE: at every
// switch the USER_PDES entries of the page directory are rewritten with the
// tables of the process coming in. Each processor has its own directory
// (cur_pd, see PROCESSORS): the kernel's part the same, the apps' zone of
// the app it runs.
// ============================================================================

// The apps' space, sized at boot (29-11-2026): from USER_BASE up to the
// lowest address a device uses above it (the screen, every PCI card's
// memory: the kernel must keep seeing those as they are, and the apps' zone
// hides what it covers), rounded down to 4 MB, at most 0xC0000000, at least
// the old 128 MB. Inside, from the top: the surfaces (a quarter, at least
// 64 MB), the stack, the device window, and the heap below them all.
static void user_layout_init(void) {
    uint32_t e = 0xC0000000u;
    uint32_t screen = (uint32_t)fb;
    if (screen >= USER_BASE && screen < e) e = screen;
    for (int bus = 0; bus < 256; bus++)
        for (int slot = 0; slot < 32; slot++) {
            uint32_t id0 = pci_read_dword((uint8_t)bus, (uint8_t)slot, 0, 0);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;
            int funcs = (pci_read_dword((uint8_t)bus, (uint8_t)slot, 0, 0x0C) & 0x00800000u) ? 8 : 1;
            for (int f = 0; f < funcs; f++) {
                uint32_t id = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                int type = (pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, 0x0C) >> 16) & 0x7F;
                int bars = type == 0 ? 6 : (type == 1 ? 2 : 0);
                for (int i = 0; i < bars; i++) {
                    uint32_t bar = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, (uint8_t)(0x10 + 4 * i));
                    if (bar & 1) continue;                         // I/O ports
                    uint32_t base = bar & ~0xFu;
                    if (((bar >> 1) & 3) == 2) {                   // 64 bits: above 4 GB we never go
                        uint32_t hi = pci_read_dword((uint8_t)bus, (uint8_t)slot, (uint8_t)f, (uint8_t)(0x14 + 4 * i));
                        i++;
                        if (hi) continue;
                    }
                    if (base >= USER_BASE && base < e) e = base;
                }
            }
        }
    e &= ~0x3FFFFFu;
    if (e < USER_BASE + 32 * 0x400000u) e = USER_BASE + 32 * 0x400000u;
    user_pdes = (int)((e - USER_BASE) >> 22);
    uint32_t zone = e - USER_BASE;
    uint32_t surf = zone / 4;
    if (surf < 0x04000000u) surf = 0x04000000u;
    user_surf_base = e - surf;
    if (zone <= 0x08000000u) {                     // the old 128 MB: the old addresses
        user_stack_low = user_surf_base - 0x00100000u;
        user_dev_base = user_surf_base - 0x01000000u;
    } else {
        user_stack_low = user_surf_base - 0x00800000u;   // 8 MB of stack
        user_dev_base = user_stack_low - 0x04000000u;    // 64 MB for the screen (4K: 33 MB)
    }
    char m[160], n[16];
    int k = 0;
    const char* a = "Memory: apps get ";
    for (int i = 0; a[i]; i++) m[k++] = a[i];
    itoa(zone >> 20, n); for (char* c = n; *c; c++) m[k++] = *c;
    a = " MB each (heap ";
    for (int i = 0; a[i]; i++) m[k++] = a[i];
    itoa((user_dev_base - USER_BASE) >> 20, n); for (char* c = n; *c; c++) m[k++] = *c;
    a = " MB, windows ";
    for (int i = 0; a[i]; i++) m[k++] = a[i];
    itoa(surf >> 20, n); for (char* c = n; *c; c++) m[k++] = *c;
    a = " MB); RAM ";
    for (int i = 0; a[i]; i++) m[k++] = a[i];
    itoa((pfa_max_frames - pfa_riservati) / 256, n); for (char* c = n; *c; c++) m[k++] = *c;
    a = " MB free";
    for (int i = 0; a[i]; i++) m[k++] = a[i];
    m[k] = '\0';
    print_term(m);
}

// Monta lo spazio del processo pid. With no app (pid 0, the kernel's main
// loop, or an idle loop) the zone shows the physical memory as it is, as at
// boot, kernel only: the firmware's tables (ACPI, read at boot) may sit up
// there, at the top of a big RAM.
static void user_space_mount(int pid) {
    if (pid >= proc_n) pid = 0;           // an idle loop: no apps' zone
    for (int i = 0; i < USER_PDES; i++) {
        uint32_t* pt = (pid > 0) ? PROC(pid).page_tables[i] : 0;
        cur_pd[USER_PDE0 + i] = pt ? ((uint32_t)pt | 0x07)
                                   : (pid > 0 ? 0 : (((uint32_t)(USER_PDE0 + i) << 22) | 0x83));
    }
    user_space_pid = pid;
    asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax"); // Flush TLB
}

// Tabella delle pagine numero idx del processo; con create = 1 la crea vuota
// se manca, e se lo spazio e' montato la aggancia subito alla directory.
// kmalloc lavora a blocchi di 4 KB allineati: va bene come tabella.
static uint32_t* user_space_table(int pid, int idx, int create) {
    uint32_t* pt = PROC(pid).page_tables[idx];
    // Made meanwhile by another processor (the process was mounted there):
    // this processor's directory may not have it yet
    if (pt && user_space_pid == pid && cur_pd[USER_PDE0 + idx] != ((uint32_t)pt | 0x07)) {
        cur_pd[USER_PDE0 + idx] = (uint32_t)pt | 0x07;
        asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");
    }
    if (pt || !create) return pt;
    pt = (uint32_t*)kmalloc(4096);
    if (!pt) return 0;
    for (int k = 0; k < 1024; k++) pt[k] = 0;
    PROC(pid).page_tables[idx] = pt;
    if (user_space_pid == pid) {
        cur_pd[USER_PDE0 + idx] = (uint32_t)pt | 0x07;
        asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");
    }
    return pt;
}

static void tlb_shootdown(void);
static void cpu_kick_process(int pid);

// Restituisce tutte le pagine fisiche e le tabelle del processo
static void user_space_free(int pid) {
    if (user_space_pid == pid) user_space_mount(0);
    // Another processor may still have its tables in its directory (it ran
    // it last): those go before the pages are given back
    for (int c = 0; c < cpus_up; c++) {
        if (c == this_cpu || cpus_k[c].space_pid != pid) continue;
        for (int i = 0; i < USER_PDES; i++) cpus_k[c].pd[USER_PDE0 + i] = 0;
        cpus_k[c].space_pid = 0;
    }
    tlb_shootdown();
    for (int i = 0; i < USER_PDES; i++) {
        uint32_t* pt = PROC(pid).page_tables[i];
        if (!pt) continue;
        for (int k = 0; k < 1024; k++) {
            // Le pagine di un dispositivo (PTE_DEVICE, es. il framebuffer)
            // non sono della RAM dell'app: non si restituiscono
            if ((pt[k] & 0x01) && !(pt[k] & PTE_DEVICE)) pfa_free_frame(pt[k] & 0xFFFFF000);
        }
        kfree(pt);
        PROC(pid).page_tables[i] = 0;
    }
}

// Carica un eseguibile .edxi nello spazio del processo pid, che non deve
// ancora essere attivo. Il file si legge a pezzi da 64 KB: niente buffer
// grande quanto l'eseguibile, e niente limite fisso di dimensione oltre ai
// 64 MB dello spazio. Restituisce 1 se e' andato tutto bene e in *flags i
// byte 4 (grafica) e 5 (ring 3) dell'intestazione; in caso di errore libera
// cio' che aveva preso e scrive in *err il motivo.
#define EDXI_CHUNK 65536
static int edxi_load(int pid, const char* path, int* is_gui, int* is_virtual, const char** err) {
    for (int i = 0; i < USER_PDES; i++) PROC(pid).page_tables[i] = 0;

    uint32_t size = 0;
    if (!ext2_read_file(path, NULL, 0, &size) || size < 16) {
        *err = "Error: could not read the file.";
        return 0;
    }
    if (size > (USER_DEV_BASE - USER_BASE) / 2) {   // meta' zona almeno per l'heap
        *err = "ERROR: executable too large.";
        return 0;
    }

    uint8_t* chunk = (uint8_t*)kmalloc(EDXI_CHUNK);
    if (!chunk) { *err = "ERROR: out of kernel memory."; return 0; }

    for (uint32_t done = 0; done < size; done += EDXI_CHUNK) {
        uint32_t got = 0;
        if (!ext2_read_range(path, done, chunk, EDXI_CHUNK, &got) || got == 0) {
            *err = "Error: could not read the file.";
            goto fail;
        }
        // Le pagine coperte da questo pezzo, ognuna in un frame fisico nuovo
        for (uint32_t off = 0; off < got; off += 4096) {
            uint32_t f = (done + off) / 4096;
            uint32_t* pt = user_space_table(pid, f / 1024, 1);
            uint32_t phys = pt ? pfa_alloc_frame() : 0;
            if (!phys) { *err = "OOM ERROR: out of physical RAM!"; goto fail; }
            pt[f % 1024] = phys | 0x07;
            uint8_t* dest = (uint8_t*)kmap(phys, KMAP_COPY_TO);
            for (uint32_t b = 0; b < 4096; b++)
                dest[b] = (off + b < got) ? chunk[off + b] : 0;   // coda azzerata
        }
    }
    kfree(chunk);
    chunk = 0;

    uint8_t* hdr = (uint8_t*)kmap(PROC(pid).page_tables[0][0] & 0xFFFFF000, KMAP_COPY_FROM);
    if (hdr[0] != 'E' || hdr[1] != 'D' || hdr[2] != 'X' || hdr[3] != 'I') {
        *err = "ERROR: corrupted .edxi file.";
        goto fail;
    }
    *is_gui = (hdr[4] == 1);
    *is_virtual = (hdr[5] == 1);
    if (!*is_virtual) {
        *err = "SECURITY: obsolete app (ring 0). Not run!";
        goto fail;
    }
    return 1;

fail:
    if (chunk) kfree(chunk);
    user_space_free(pid);
    return 0;
}

// ============================================================================
// SCHERMO, EVENTI E MESSAGGI: i servizi per la console e il desktop
// Un'app puo' prendere lo schermo (syscall 28): il framebuffer compare nella
// sua memoria e mouse e tastiera arrivano a lei come eventi grezzi (syscall
// 29). Il kernel non disegna: dopo l'avvio lo schermo e' sempre della console
// o del desktop. Quando chi l'ha preso si chiude, lo schermo torna a chi
// l'aveva prima (vedi display_release). Fra processi viaggiano messaggi di grandezza fissa
// (syscall 30, 31), che il kernel copia passando da una sua casella: cosi'
// mittente e destinatario non devono mai vedere l'uno la memoria dell'altro.
// ============================================================================

// Chi ha lo schermo: display_owner_pid, dichiarato insieme ai processi

// Risposta della syscall 28 (stessa forma di display_info_t in antem_libc)
typedef struct {
    uint32_t* fb;      // indirizzo del framebuffer nello spazio dell'app
    int width, height;
    int pitch;         // byte per riga
    int bpp;           // bit per pixel
} display_info_t;

// Un evento grezzo (stessa forma di input_event_t in antem_libc)
#define INPUT_MOUSE 1
#define INPUT_KEY   2
typedef struct {
    int type;          // INPUT_MOUSE o INPUT_KEY
    int dx, dy;        // mouse: spostamento, dy verso l'alto come dal mouse
    int buttons;       // mouse: bit 0 sinistro, 1 destro, 2 centrale
    int scancode;      // tastiera: scancode di set 1, cosi' come arriva
    uint32_t tick;     // quando e' arrivato (100 battiti al secondo)
    int ch;            // keyboard: the character in the layout in use (Latin-9), 0 for none
} input_event_t;

// Coda degli eventi: la riempie il ciclo principale, la svuota la syscall 29.
// Un solo produttore e un solo consumatore: chi scrive avanza la testa solo
// dopo aver scritto l'evento, e non servono altre protezioni.
#define INPUT_QUEUE 256
static input_event_t input_queue[INPUT_QUEUE];
static volatile uint32_t input_head = 0, input_tail = 0;

// Un messaggio (stessa forma di msg_t in antem_libc)

static void surface_map_all(int pid);   // piu' sotto, con le superfici

// L'app pid prende lo schermo; desktop dice se e' un desktop (0: la
// console). Restituisce 0 se ci riesce, -1 se e' gia' di un desktop, -2 se
// manca memoria per le tabelle. Alla console si puo' prendere: tornera' a lei.
static int display_take(int pid, display_info_t* info, int desktop) {
    int prev = 0;
    if (display_owner_pid != 0 && display_owner_pid != pid) {
        if (display_is_desktop) return -1;
        prev = display_owner_pid;
    }

    // Le righe dello schermo possono essere piu' lunghe di fb_width (fb_pitch)
    uint32_t fb_bytes = (uint32_t)(fb_pitch ? fb_pitch : fb_width) * fb_height * 4;
    uint32_t pages = (fb_bytes + 4095) / 4096;
    if (pages * 4096 > USER_STACK_LOW - USER_DEV_BASE) return -2;

    for (uint32_t i = 0; i < pages; i++) {
        uint32_t va = USER_DEV_BASE + i * 4096;
        uint32_t* pt = user_space_table(pid, (va - USER_BASE) >> 22, 1);
        if (!pt) return -2;
        pt[(va >> 12) & 1023] = ((uint32_t)fb + i * 4096) | 0x07 | PTE_DEVICE | fb_page_flags;
    }
    asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");

    if (prev) PROC(pid).display_prev = prev;
    display_owner_pid = pid;
    display_is_desktop = desktop;
    surface_map_all(pid);
    input_head = input_tail = 0;      // gli eventi vecchi non sono per lei
    info->fb = (uint32_t*)USER_DEV_BASE;
    info->width = fb_width;
    info->height = fb_height;
    info->pitch = (fb_pitch ? fb_pitch : fb_width) * 4;
    info->bpp = 32;
    return 0;
}

// Chi aveva lo schermo e' uscito. Torna a chi l'aveva prima (la console,
// sotto il desktop); se non c'e' nessuno, cioe' e' uscita la console stessa,
// il ciclo principale ne lancia un'altra, come init con il login di Linux.
#define DISPLAY_BACK 112
#define SCREEN_CHANGED 114   // kernel -> chi ha lo schermo: ha cambiato misura, va ripreso
static volatile int console_da_rilanciare = 0;
static int msg_send(int from, int to, const msg_t* m);   // piu' sotto
static void display_release(void) {
    // Se l'aveva la console, torna a lei: lo ridisegna tutto lei, avvisata
    int prev = PROC(display_owner_pid).display_prev;
    PROC(display_owner_pid).display_prev = 0;
    if (prev > 0 && PROC(prev).active) {
        display_owner_pid = prev;
        display_is_desktop = 0;
        input_head = input_tail = 0;      // gli eventi vecchi non sono per lei
        msg_t m;
        m.type = DISPLAY_BACK;
        msg_send(0, prev, &m);
        return;
    }
    display_owner_pid = 0;
    display_is_desktop = 0;
    console_da_rilanciare = 1;
}

// Lo schermo ha cambiato misura (syscall 64): chi ce l'ha lo riprende con
// display_take, che gli rimappa il framebuffer e gli dice la misura nuova.
// La console nascosta sotto il desktop lo fara' quando lo schermo torna a
// lei (DISPLAY_BACK).
static void video_cambiata(void) {
    if (display_owner_pid > 0) {
        msg_t m;
        m.type = SCREEN_CHANGED;
        m.data[0] = (uint32_t)fb_width;
        m.data[1] = (uint32_t)fb_height;
        msg_send(0, display_owner_pid, &m);
    }
}

// Il ciclo principale consegna un evento all'app che ha lo schermo
static void input_push(int type, int dx, int dy, int buttons, int scancode, int ch) {
    uint32_t next = (input_head + 1) % INPUT_QUEUE;
    if (next == input_tail) return;              // coda piena: l'evento si perde
    input_event_t* e = &input_queue[input_head];
    e->type = type; e->dx = dx; e->dy = dy;
    e->buttons = buttons; e->scancode = scancode; e->ch = ch;
    e->tick = system_ticks;
    input_head = next;
    // Se dormiva aspettando un evento, si sveglia
    if (display_owner_pid > 0 && PROC(display_owner_pid).waiting_for_input == 2)
        PROC(display_owner_pid).waiting_for_input = 0;
}

// Fa dormire il processo in una syscall finche' pronto() non dice di si',
// al piu' per timeout battiti (0 = non aspettare, ATTESA_SEMPRE = senza
// limite). Come la syscall 26: la scadenza la controlla lo scheduler, e
// all'uscita gli interrupt si spengono di nuovo, come nel resto della syscall.
#define ATTESA_SEMPRE 0xFFFFFFFFu
static int watch_ready(int pid);   // con i tubi, piu' sotto
static void wait_until(int (*pronto)(int), uint32_t timeout) {
    if (timeout == 0 || pronto(current_pid)) return;
    uint32_t wake = 0;
    if (timeout != ATTESA_SEMPRE) {
        wake = system_ticks + timeout;
        if (wake == 0) wake = 1;
    }
    while (!pronto(current_pid) && !watch_ready(current_pid)) {
        // A wait a signal may cut short: one is there, the syscall returns
        // (with nothing) and the handler runs on the way out
        if (PROC(current_pid).wait_intr &&
            (signals_ready(current_pid) || PROC(current_pid).stop_pending)) break;
        PROC(current_pid).wake_tick = wake;
        PROC(current_pid).waiting_for_input = 2;
        asm volatile("sti");
        // The CPU goes to someone else at once (int 0x81), not when the
        // timer comes: spinning here wasted up to 10 ms at every wait
        while (PROC(current_pid).waiting_for_input == 2) {
            asm volatile("int $0x81");
        }
        asm volatile("cli");
        // Svegliata dalla scadenza (lo scheduler azzera wake_tick) o da un
        // evento che non era per lei: nel primo caso si smette di aspettare
        if (wake != 0 && PROC(current_pid).wake_tick == 0) break;
        // Il tubo tenuto d'occhio con fd_poll si e' mosso: chi aspettava un
        // messaggio torna lo stesso, a leggere il tubo
        if (watch_ready(current_pid)) break;
    }
    PROC(current_pid).wake_tick = 0;
}

static int mailbox_pronta(int pid) { return PROC(pid).mb_head != PROC(pid).mb_tail; }
// Chi ha lo schermo si sveglia anche per un messaggio: e' cosi' che le app
// gli dicono di aver ridisegnato la loro finestra
static int input_pronto(int pid) { return input_head != input_tail || mailbox_pronta(pid); }

// Manda un messaggio: 0 se consegnato, -1 destinatario inesistente, -2 la
// sua casella e' piena (non si aspetta: chi manda decide se riprovare)
static int msg_send(int from, int to, const msg_t* m) {
    if (to <= 0 || to >= proc_n || !PROC(to).active) return -1;
    uint32_t next = (PROC(to).mb_head + 1) % MAILBOX_SIZE;
    if (next == PROC(to).mb_tail) return -2;
    PROC(to).mailbox[PROC(to).mb_head] = *m;
    PROC(to).mailbox[PROC(to).mb_head].from = from;
    PROC(to).mb_head = next;
    if (PROC(to).waiting_for_input == 2) PROC(to).waiting_for_input = 0;
    return 0;
}

// ============================================================================
// SUPERFICI CONDIVISE: i pixel delle finestre
// Ogni app disegna la propria finestra da sola, in una superficie: pagine di
// memoria che compaiono sia nella sua memoria sia in quella del desktop, allo
// stesso indirizzo. Il desktop le compone sullo schermo. La prima pagina e'
// un'intestazione (titolo, misura...) che scrive l'app e legge il desktop;
// i pixel partono dalla pagina dopo.
// Since 29-11-2026 (step 2 of removing the fixed limits) a surface is as big
// as its window, not as the screen, and there is no fixed number of them:
//   - the surfaces are a table that grows (SURF(id), surf_alloc_id);
//   - each one has a place of its own size in the surfaces' zone
//     (USER_SURF_BASE .. USER_SURF_END), found in a bitmap of its pages
//     (surf_va_alloc, first run free): the same address in the app and in
//     the desktop;
//   - its size is chosen by the app (syscall 37 with the bytes it needs);
//     a window that grows or shrinks a lot asks again (syscall 82,
//     surface_resize): new pages at a new place, the header copied, the old
//     place blank for the desktop, which gets SURF_MOVED and asks where it
//     is now (syscall 83). The rows' length (stride) is the app's, written
//     in the header.
// The zone is shared by every surface, so it holds as many windows as fit
// in it (it grows with the apps' memory, the next step).
// Le pagine portano PTE_DEVICE nei due spazi: uscendo, nessuno dei due le
// restituisce. Le libera surface_destroy, quando l'app chiude la superficie
// o si chiude lei; e il desktop le perde nello stesso momento.
// ============================================================================
#define USER_SURF_END  (USER_BASE + USER_SIZE)
#define SURF_ZONE_PAGES ((USER_SURF_END - USER_SURF_BASE) / 4096)
#define SURF_ZONE_PAGES_MAX (USER_PDES_MAX * 1024)
#define SURF_DEFAULT_BYTES (4096 + 1024 * 768 * 4)   // an app that does not say (old ones)
#define SURF_MOVED 118                               // kernel -> desktop: data[0] = the surface, moved

typedef struct {
    int owner;                     // pid dell'app; 0 = posto libero
    uint32_t va;                   // where it is (in the app and in the desktop)
    uint32_t npages;               // its pages: the header and the pixels
    uint32_t* frames;              // their physical frames (kmalloc)
} surface_t;
static surface_t** surfs_p = 0;
static int surfs_n = 0, surfs_cap = 0;
#define SURF(i) (*surfs_p[i])
static int table_grow(void*** t, int* cap, int n);   // with the pipes, below
static int surf_valid(int id) { return id >= 0 && id < surfs_n && SURF(id).owner != 0; }

// The zone's pages in use, one bit each
static uint32_t surf_zone_used[SURF_ZONE_PAGES_MAX / 32];

// A free run of n pages in the zone: its address, 0 if there is none
static uint32_t surf_va_alloc(uint32_t n) {
    uint32_t run = 0;
    for (uint32_t i = 0; i < SURF_ZONE_PAGES; i++) {
        if (surf_zone_used[i >> 5] & (1u << (i & 31))) { run = 0; continue; }
        if (++run == n) {
            uint32_t first = i + 1 - n;
            for (uint32_t k = first; k <= i; k++) surf_zone_used[k >> 5] |= 1u << (k & 31);
            return USER_SURF_BASE + first * 4096;
        }
    }
    return 0;
}

static void surf_va_free(uint32_t va, uint32_t n) {
    uint32_t first = (va - USER_SURF_BASE) / 4096;
    for (uint32_t k = first; k < first + n && k < SURF_ZONE_PAGES; k++) surf_zone_used[k >> 5] &= ~(1u << (k & 31));
}

// Una pagina vuota, sempre la stessa, che prende il posto di quelle di una
// superficie chiusa nella memoria del desktop (vedi surface_destroy)
static uint32_t surf_blank_frame = 0;

// Come stanno le pagine della superficie id nello spazio di pid:
// SURF_ON le sue, SURF_OFF nessuna, SURF_BLANK la pagina vuota ovunque
#define SURF_OFF   0
#define SURF_ON    1
#define SURF_BLANK 2
static void surf_map_range(int pid, uint32_t va0, uint32_t n, const uint32_t* frames, int mode) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t va = va0 + i * 4096;
        uint32_t* pt = user_space_table(pid, (va - USER_BASE) >> 22, mode != SURF_OFF);
        if (!pt) continue;                   // togliendo: la tabella non c'e', niente da fare
        uint32_t f = (mode == SURF_ON) ? frames[i] : surf_blank_frame;
        pt[(va >> 12) & 1023] = (mode == SURF_OFF || !f) ? 0 : (f | 0x07 | PTE_DEVICE);
    }
    if (user_space_pid == pid) asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");
    // Pages taken away or replaced (a blank page by a surface's own): pid
    // may be running on another processor
    tlb_shootdown();
}
static void surface_map(int pid, int id, int mode) {
    surf_map_range(pid, SURF(id).va, SURF(id).npages, SURF(id).frames, mode);
}

static void surf_blank_ready(void) {
    if (surf_blank_frame) return;
    surf_blank_frame = pfa_alloc_low();
    if (surf_blank_frame) {
        uint32_t* p = (uint32_t*)surf_blank_frame;
        for (int k = 0; k < 1024; k++) p[k] = 0;
    }
}

// A place in the zone and its pages, zeroed: 1 if it worked (the surface
// keeps nothing otherwise)
static int surf_pages_new(surface_t* s, uint32_t bytes) {
    uint32_t n = (bytes + 4095) / 4096;
    if (n < 2) n = 2;                         // the header and at least a page of pixels
    s->va = surf_va_alloc(n);
    if (!s->va) return 0;
    s->frames = (uint32_t*)kmalloc(n * sizeof(uint32_t));
    if (!s->frames) { surf_va_free(s->va, n); s->va = 0; return 0; }
    s->npages = n;
    for (uint32_t i = 0; i < n; i++) s->frames[i] = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t f = pfa_alloc_frame();
        if (!f) {
            for (uint32_t k = 0; k < i; k++) pfa_free_frame(s->frames[k]);
            kfree(s->frames); s->frames = 0;
            surf_va_free(s->va, n); s->va = 0; s->npages = 0;
            return 0;
        }
        uint32_t* p = (uint32_t*)kmap(f, KMAP_COPY_TO);
        for (int k = 0; k < 1024; k++) p[k] = 0;
        s->frames[i] = f;
    }
    return 1;
}

static void surf_pages_free(uint32_t va, uint32_t n, uint32_t* frames) {
    for (uint32_t i = 0; i < n; i++) if (frames[i]) pfa_free_frame(frames[i]);
    kfree(frames);
    surf_va_free(va, n);
}

// Chiude una superficie. Al desktop le pagine non si tolgono: potrebbe
// essere fermo a meta' della copia di questa finestra, e alla ripresa
// andrebbe in crash. Si fanno puntare a una pagina vuota, e un messaggio
// WIN_GONE (104) gli dice di togliere la finestra.
#define WIN_GONE 104
static void surface_destroy(int id) {
    if (!surf_valid(id)) return;
    surface_t* s = &SURF(id);
    surface_map(s->owner, id, SURF_OFF);
    int de = display_owner_pid;
    if (de > 0 && de != s->owner) {
        surf_blank_ready();
        surface_map(de, id, SURF_BLANK);
        msg_t m;
        m.type = WIN_GONE;
        m.data[0] = (uint32_t)id;
        msg_send(0, de, &m);                 // dal kernel: pid 0
    }
    surf_pages_free(s->va, s->npages, s->frames);
    s->frames = 0; s->va = 0; s->npages = 0;
    s->owner = 0;
}

// A free surface number; with none, a new one. -1 without memory.
static int surf_alloc_id(void) {
    for (int i = 0; i < surfs_n; i++) if (SURF(i).owner == 0) return i;
    if (!table_grow((void***)&surfs_p, &surfs_cap, surfs_n)) return -1;
    surface_t* t = (surface_t*)kmalloc(sizeof(surface_t));
    if (!t) return -1;
    t->owner = 0; t->va = 0; t->npages = 0; t->frames = 0;
    surfs_p[surfs_n] = t;
    return surfs_n++;
}

// Crea una superficie di bytes (intestazione compresa) per pid e la mostra
// anche al desktop, se c'e'. Restituisce il suo numero, o -1 (memoria o
// zona esaurite).
static int surface_create(int pid, uint32_t bytes) {
    if (!bytes) bytes = SURF_DEFAULT_BYTES;
    if (bytes > USER_SURF_END - USER_SURF_BASE) return -1;
    int id = surf_alloc_id();
    if (id < 0) return -1;
    if (!surf_pages_new(&SURF(id), bytes)) return -1;
    SURF(id).owner = pid;
    surface_map(pid, id, SURF_ON);
    if (display_owner_pid > 0 && display_owner_pid != pid) surface_map(display_owner_pid, id, SURF_ON);
    return id;
}

// A new size for a surface (its window grew, or shrank a lot): new pages
// at a new place, the header copied over; the old place goes blank for the
// desktop (which may be copying from it) and SURF_MOVED tells it. If the
// pages it has are enough, and not more than four times too many, nothing
// changes. Returns its address (the new one, or the same); 0 if it could
// not (the old pages stay).
static uint32_t surface_resize(int id, uint32_t bytes) {
    if (!surf_valid(id)) return 0;
    surface_t* s = &SURF(id);
    uint32_t n = (bytes + 4095) / 4096;
    if (n < 2) n = 2;
    if (n <= s->npages && n * 4 >= s->npages) return s->va;
    surface_t nw;
    if (!surf_pages_new(&nw, bytes)) return 0;
    // the header (title, menus...) goes with it
    uint32_t* from = (uint32_t*)kmap(s->frames[0], KMAP_COPY_FROM);
    uint32_t* to = (uint32_t*)kmap(nw.frames[0], KMAP_COPY_TO);
    for (int k = 0; k < 1024; k++) to[k] = from[k];
    int de = display_owner_pid;
    surface_map(s->owner, id, SURF_OFF);
    if (de > 0 && de != s->owner) { surf_blank_ready(); surface_map(de, id, SURF_BLANK); }
    surf_pages_free(s->va, s->npages, s->frames);
    s->va = nw.va; s->npages = nw.npages; s->frames = nw.frames;
    surface_map(s->owner, id, SURF_ON);
    if (de > 0 && de != s->owner) {
        surface_map(de, id, SURF_ON);
        msg_t m;
        m.type = SURF_MOVED;
        m.data[0] = (uint32_t)id;
        msg_send(0, de, &m);
    }
    return s->va;
}

// Il desktop che prende lo schermo deve vedere anche le superfici gia' nate
static void surface_map_all(int pid) {
    for (int i = 0; i < surfs_n; i++)
        if (SURF(i).owner != 0 && SURF(i).owner != pid) surface_map(pid, i, SURF_ON);
}

// ============================================================================
// FLUSSI, TUBI E PROCESSI: i mattoni del terminale e della shell
// Come su Unix, ogni processo ha dei descrittori: 0 e' il suo ingresso, 1 la
// sua uscita, 2 l'uscita degli errori. Un descrittore puo' puntare a un capo
// di un tubo: un buffer del kernel in cui un processo scrive e un altro
// legge. Chi legge da un tubo vuoto dorme finche' qualcuno scrive; quando
// nessuno puo' piu' scriverci, legge la fine del flusso (0 byte). Cosi' la
// shell collega i programmi fra loro: "ls | grep txt".
// Un programma si lancia con spawn, dicendo quali flussi passargli e con
// quale riga di comando; il padre aspetta che finisca con wait e ne legge
// il codice d'uscita. Ogni processo ha anche una cartella corrente.
// ============================================================================
#define PIPE_SIZE  4096
#define FD_PIPE_R  (1 << 16)    // descrittore: capo di lettura del tubo (indice nei 16 bit bassi)
#define FD_PIPE_W  (2 << 16)    // descrittore: capo di scrittura
#define FD_FILE    (4 << 16)    // descrittore: un file aperto (vedi FILE COME FLUSSI)
#define EBADF_K    (-9)         // descrittore non valido: la libreria usa il vecchio terminale

// A free descriptor of pid: the first empty one; with none the table
// doubles (no fixed number of open descriptors). -1 without memory.
static int fd_alloc(int pid) {
    process_t* p = PT(pid);
    for (int i = 0; i < p->nfds; i++) if (!p->fds[i]) return i;
    int n = p->nfds ? 2 * p->nfds : FD_FIRST;
    int* t = (int*)kmalloc(n * sizeof(int));
    if (!t) return -1;
    for (int i = 0; i < n; i++) t[i] = i < p->nfds ? p->fds[i] : 0;
    int* old = p->fds;
    int was = p->nfds;
    p->fds = t;
    p->nfds = n;
    // the first slots' tables are static (proc_boot_fds)
    if (old && (old < &proc_boot_fds[0][0] || old >= &proc_boot_fds[0][0] + PROC_FIRST * FD_FIRST)) kfree(old);
    return was;
}

typedef struct {
    int used;
    int readers, writers;       // quanti descrittori aperti per capo
    uint32_t head, count;       // dove si legge, quanti byte ci sono
    char buf[PIPE_SIZE];
} pipe_t;
// The pipes, as many as memory allows: a table of pointers that doubles
// (an index fits the descriptor's low 16 bits, so at most 65535)
static pipe_t** pipes_p = 0;
static int pipes_n = 0, pipes_cap = 0;
#define PIPE(i) (*pipes_p[i])
#define TABLE_IDX_MAX 0xFFFF

// Doubles a table of pointers (the old one is kept: it may still be read)
static int table_grow(void*** t, int* cap, int n) {
    if (n < *cap) return 1;
    int nc = *cap ? 2 * *cap : 16;
    void** nt = (void**)kmalloc(nc * sizeof(void*));
    if (!nt) return 0;
    for (int i = 0; i < n; i++) nt[i] = (*t)[i];
    *t = nt;
    *cap = nc;
    return 1;
}

// A free pipe; with none, a new one. -1 without memory.
static int pipe_alloc(void) {
    for (int i = 0; i < pipes_n; i++) if (!PIPE(i).used) return i;
    if (pipes_n >= TABLE_IDX_MAX || !table_grow((void***)&pipes_p, &pipes_cap, pipes_n)) return -1;
    pipe_t* t = (pipe_t*)kmalloc(sizeof(pipe_t));
    if (!t) return -1;
    t->used = 0;
    pipes_p[pipes_n] = t;
    return pipes_n++;
}

// La riga di comando del programma sta in una pagina della sua memoria, sotto
// lo stack; la libreria la divide in argv prima di chiamare main
#define USER_ARGS  (USER_STACK_LOW - 4096)
#define ARGS_MAX   1024

// Sveglia chi dorme su questo tubo, e chi lo tiene d'occhio (fd_poll)
// mentre aspetta altro, per esempio un messaggio
static void pipe_wake(int idx) {
    for (int p = 1; p < proc_n; p++)
        if (PROC(p).active && PROC(p).waiting_for_input == 2 &&
            (PROC(p).wait_pipe == idx || PROC(p).watch_pipe == idx))
            PROC(p).waiting_for_input = 0;
}


// ----------------------------------------------------------------------------
// FILE COME FLUSSI: open restituisce un descrittore su un file, cosi' la
// shell puo' mandarci l'uscita di un comando ("ls > elenco.txt") o
// prenderne l'ingresso ("grep x < note.txt"). Il driver ext2 scrive i file
// interi: un file aperto in scrittura raccoglie i dati in memoria e va su
// disco quando si chiude l'ultimo descrittore. In lettura si legge a pezzi.
// ----------------------------------------------------------------------------
#define FILE_MAX    (4 * 1024 * 1024)    // tetto di un file scritto cosi'
#define F_READ      0
#define F_WRITE     1                    // nuovo, o svuotato
#define F_APPEND    2                    // in coda a quello che c'era

typedef struct {
    int used, refs;
    int mode;
    char path[128];
    uint32_t pos, size;                  // lettura
    char* data;                          // scrittura: il contenuto
    uint32_t len, cap;
} kfile_t;
// The open files, as many as memory allows (like the pipes)
static kfile_t** kfiles_p = 0;
static int kfiles_n = 0, kfiles_cap = 0;
#define KFILE(i) (*kfiles_p[i])

// A free open file; with none, a new one. -1 without memory.
static int kfile_alloc(void) {
    for (int i = 0; i < kfiles_n; i++) if (!KFILE(i).used) return i;
    if (kfiles_n >= TABLE_IDX_MAX || !table_grow((void***)&kfiles_p, &kfiles_cap, kfiles_n)) return -1;
    kfile_t* t = (kfile_t*)kmalloc(sizeof(kfile_t));
    if (!t) return -1;
    t->used = 0;
    t->data = 0;
    kfiles_p[kfiles_n] = t;
    return kfiles_n++;
}

static void abs_path(const char* p, char* out);   // piu' sotto, con la cartella corrente

// Il disco si usa uno alla volta (lo stesso lucchetto delle syscall 4 e 10)
static void vfs_acquire(void) {
    while (vfs_lock == 1) asm volatile("int $0x81");   // let the holder finish
    vfs_lock = 1;
}
static void vfs_release(void) { vfs_lock = 0; }

// Tipo (0 file, 1 cartella) e grandezza; 0 se esiste, -1 se no
static int path_stat(const char* full, int* type, uint32_t* size) {
    uint32_t ino = ext2_resolve_path(full);
    if (!ino) return -1;
    ext2_inode_t in = ext2_get_inode_struct(ino);
    *type = ((in.i_mode & 0xF000) == 0x4000) ? 1 : 0;
    *size = in.i_size;
    return 0;
}

// La cartella che contiene full esiste?
static int parent_exists(const char* full) {
    char par[128];
    int k = 0, last = 0;
    for (; full[k] && k < 127; k++) { par[k] = full[k]; if (full[k] == '/') last = k; }
    if (last == 0) { par[0] = '/'; par[1] = '\0'; }
    else par[last] = '\0';
    int t; uint32_t sz;
    return path_stat(par, &t, &sz) == 0 && t == 1;
}

// The contents of a file open for writing reach the disk (ext2 writes over
// the old file)
static void kfile_flush(kfile_t* f) {
    if (f->mode == F_READ) return;
    vfs_acquire();
    ext2_write_file(f->path, f->data ? f->data : "", f->len);
    vfs_release();
}

static void kfile_drop(int idx) {
    kfile_t* f = &KFILE(idx);
    if (!f->used || --f->refs > 0) return;
    kfile_flush(f);
    if (f->data) kfree(f->data);
    f->data = 0;
    f->used = 0;
}

// open: un descrittore libero sul file; -1 se non si puo'
static int sys_open(const char* path, int mode) {
    char full[128];
    abs_path(path, full);
    int idx = -1, fd = -1;
    idx = kfile_alloc();
    fd = fd_alloc(current_pid);
    if (idx < 0 || fd < 0) return -1;

    vfs_acquire();
    int t = -1; uint32_t sz = 0;
    int esiste = path_stat(full, &t, &sz) == 0;
    vfs_release();
    if (esiste && t == 1) return -1;                      // e' una cartella
    if (mode == F_READ && !esiste) return -1;
    if (mode != F_READ && !esiste && !parent_exists(full)) return -1;

    kfile_t* f = &KFILE(idx);
    f->used = 1; f->refs = 1; f->mode = mode;
    for (int i = 0; i < 128; i++) f->path[i] = full[i];
    f->pos = 0; f->size = sz;
    f->data = 0; f->len = 0; f->cap = 0;
    if (mode == F_APPEND && esiste && sz > 0) {
        // In coda: si parte da quello che c'era
        f->cap = sz + 4096;
        f->data = (char*)kmalloc(f->cap);
        if (!f->data) { f->used = 0; return -1; }
        vfs_acquire();
        ext2_read_range(full, 0, (uint8_t*)f->data, sz, &f->len);
        vfs_release();
    }
    PROC(current_pid).fds[fd] = FD_FILE | idx;
    return fd;
}

static int kfile_read(int idx, char* buf, int n) {
    kfile_t* f = &KFILE(idx);
    if (f->mode != F_READ) return EBADF_K;
    uint32_t got = 0;
    vfs_acquire();
    ext2_read_range(f->path, f->pos, (uint8_t*)buf, (uint32_t)n, &got);
    vfs_release();
    f->pos += got;
    return (int)got;
}

static int kfile_write(int idx, const char* buf, int n) {
    kfile_t* f = &KFILE(idx);
    if (f->mode == F_READ) return EBADF_K;
    if (f->len + n > FILE_MAX) return -1;
    if (f->len + n > f->cap) {
        uint32_t cap = f->cap ? f->cap : 4096;
        while (cap < f->len + n) cap *= 2;
        char* nd = (char*)kmalloc(cap);
        if (!nd) return -1;
        for (uint32_t i = 0; i < f->len; i++) nd[i] = f->data[i];
        if (f->data) kfree(f->data);
        f->data = nd;
        f->cap = cap;
    }
    for (int i = 0; i < n; i++) f->data[f->len++] = buf[i];
    return n;
}

// Un descrittore in piu' sullo stesso capo (spawn lo passa al figlio)
static void fd_ref(int v) {
    int idx = v & 0xFFFF;
    if (v & FD_FILE) { if (idx < kfiles_n && KFILE(idx).used) KFILE(idx).refs++; return; }
    if (idx >= pipes_n || !PIPE(idx).used) return;
    if (v & FD_PIPE_R) PIPE(idx).readers++;
    if (v & FD_PIPE_W) PIPE(idx).writers++;
}

// Un descrittore chiuso: quando un tubo non ha piu' capi aperti si libera
static void fd_drop(int v) {
    if (!v) return;
    int idx = v & 0xFFFF;
    if (v & FD_FILE) { if (idx < kfiles_n) kfile_drop(idx); return; }
    if (idx >= pipes_n || !PIPE(idx).used) return;
    if ((v & FD_PIPE_R) && PIPE(idx).readers > 0) PIPE(idx).readers--;
    if ((v & FD_PIPE_W) && PIPE(idx).writers > 0) PIPE(idx).writers--;
    if (PIPE(idx).readers == 0 && PIPE(idx).writers == 0) PIPE(idx).used = 0;
    pipe_wake(idx);    // chi legge vede la fine, chi scrive vede che non c'e' piu' nessuno
}

static int watch_ready(int pid) {
    int idx = PROC(pid).watch_pipe;
    if (idx < 0 || idx >= pipes_n || !PIPE(idx).used) return 0;
    return PIPE(idx).count > 0 || PIPE(idx).writers == 0;
}

static int pipe_readable(int pid) {
    pipe_t* t = &PIPE(PROC(pid).wait_pipe);
    return t->count > 0 || t->writers == 0;
}
static int pipe_writable(int pid) {
    pipe_t* t = &PIPE(PROC(pid).wait_pipe);
    return t->count < PIPE_SIZE || t->readers == 0;
}
static int child_done(int pid) {
    int c = PROC(pid).wait_child;
    return !PROC(c).active || (PROC(c).stopped && !PROC(c).stop_seen);
}

// Il valore del descrittore fd del processo corrente, 0 se non c'e'
static int fd_get(int fd) {
    if (current_pid <= 0 || fd < 0 || fd >= PROC(current_pid).nfds) return 0;
    return PROC(current_pid).fds[fd];
}

// read: al massimo n byte; restituisce quanti (0 = fine del flusso)
static int sys_read(int fd, char* buf, int n) {
    int v = fd_get(fd);
    if (v & FD_FILE) return kfile_read(v & 0xFFFF, buf, n);
    if (!(v & FD_PIPE_R)) return EBADF_K;
    int idx = v & 0xFFFF;
    // Il tubo tenuto d'occhio (fd_poll) non deve interrompere questa attesa
    int watch = PROC(current_pid).watch_pipe;
    PROC(current_pid).watch_pipe = -1;
    PROC(current_pid).wait_pipe = idx;
    wait_until(pipe_readable, ATTESA_SEMPRE);
    PROC(current_pid).wait_pipe = -1;
    PROC(current_pid).watch_pipe = watch;
    pipe_t* t = &PIPE(idx);
    int got = 0;
    while (got < n && t->count > 0) {
        buf[got++] = t->buf[t->head];
        t->head = (t->head + 1) % PIPE_SIZE;
        t->count--;
    }
    if (got) pipe_wake(idx);           // c'e' posto: chi scriveva puo' ripartire
    return got;
}

// write: scrive tutti gli n byte, aspettando se il tubo e' pieno; -1 se
// nessuno legge piu' (come EPIPE su Unix)
static int sys_write(int fd, const char* buf, int n) {
    int v = fd_get(fd);
    if (v & FD_FILE) return kfile_write(v & 0xFFFF, buf, n);
    if (!(v & FD_PIPE_W)) return EBADF_K;
    int idx = v & 0xFFFF;
    int put = 0;
    int watch = PROC(current_pid).watch_pipe;   // vedi sys_read
    PROC(current_pid).watch_pipe = -1;
    while (put < n) {
        PROC(current_pid).wait_pipe = idx;
        wait_until(pipe_writable, ATTESA_SEMPRE);
        PROC(current_pid).wait_pipe = -1;
        pipe_t* t = &PIPE(idx);
        if (t->readers == 0) { PROC(current_pid).watch_pipe = watch; return put ? put : -1; }
        while (put < n && t->count < PIPE_SIZE) {
            t->buf[(t->head + t->count) % PIPE_SIZE] = buf[put++];
            t->count++;
        }
        pipe_wake(idx);                // c'e' da leggere
    }
    PROC(current_pid).watch_pipe = watch;
    return put;
}

// pipe: due descrittori liberi, fds[0] per leggere e fds[1] per scrivere
static int sys_pipe(int* out) {
    int idx = pipe_alloc();
    if (idx < 0) return -1;
    int a = fd_alloc(current_pid);
    if (a < 0) return -1;
    PROC(current_pid).fds[a] = FD_PIPE_R | idx;      // taken, before looking for the second
    int b = fd_alloc(current_pid);
    if (b < 0) { PROC(current_pid).fds[a] = 0; return -1; }
    PIPE(idx).used = 1;
    PIPE(idx).readers = 1;
    PIPE(idx).writers = 1;
    PIPE(idx).head = PIPE(idx).count = 0;
    PROC(current_pid).fds[a] = FD_PIPE_R | idx;
    PROC(current_pid).fds[b] = FD_PIPE_W | idx;
    out[0] = a;
    out[1] = b;
    return 0;
}

// fd_poll: quanti byte si possono leggere subito da fd (0 nessuno, -1 fine
// del flusso), senza aspettare. Da qui in poi il tubo sveglia il processo
// anche mentre aspetta altro: e' cosi' che il terminale aspetta insieme i
// tasti (messaggi del desktop) e l'uscita della shell (un tubo).
static int sys_poll(int fd) {
    int v = fd_get(fd);
    if (v & FD_FILE) {                     // un file e' sempre pronto
        kfile_t* f = &KFILE(v & 0xFFFF);
        return (f->pos < f->size) ? (int)(f->size - f->pos) : -1;
    }
    if (!(v & FD_PIPE_R)) return EBADF_K;
    int idx = v & 0xFFFF;
    PROC(current_pid).watch_pipe = idx;
    if (PIPE(idx).count > 0) return (int)PIPE(idx).count;
    return PIPE(idx).writers == 0 ? -1 : 0;
}

static int sys_close(int fd) {
    int v = fd_get(fd);
    if (!v) return EBADF_K;
    PROC(current_pid).fds[fd] = 0;
    fd_drop(v);
    return 0;
}

// Percorso assoluto e ripulito da "." e "..", a partire dalla cartella
// corrente del processo. out ha almeno 128 byte.
static void abs_path(const char* p, char* out) {
    char tmp[256];
    int k = 0;
    if (p[0] != '/' && current_pid > 0) {
        const char* c = PROC(current_pid).cwd;
        while (c[k] && k < 127) { tmp[k] = c[k]; k++; }
        if (k == 0 || tmp[k - 1] != '/') tmp[k++] = '/';
    }
    for (int i = 0; p[i] && k < 255; i++) tmp[k++] = p[i];
    tmp[k] = '\0';

    // Si ricostruisce un pezzo alla volta: "." si salta, ".." toglie l'ultimo
    int o = 0;
    out[o++] = '/';
    int i = 0;
    while (tmp[i]) {
        while (tmp[i] == '/') i++;
        if (!tmp[i]) break;
        int s0 = i;
        while (tmp[i] && tmp[i] != '/') i++;
        int len = i - s0;
        if (len == 1 && tmp[s0] == '.') continue;
        if (len == 2 && tmp[s0] == '.' && tmp[s0 + 1] == '.') {
            if (o > 1) { o--; while (o > 1 && out[o - 1] != '/') o--; if (o > 1) o--; }
            if (o == 0) o = 1;
            continue;
        }
        if (o > 1) out[o++] = '/';
        for (int j = 0; j < len && o < 126; j++) out[o++] = tmp[s0 + j];
    }
    out[o] = '\0';
}

// La riga di comando nella memoria del figlio, in una pagina sua
static void spawn_put_args(int pid, const char* cmdline) {
    uint32_t va = USER_ARGS;
    uint32_t* pt = user_space_table(pid, (va - USER_BASE) >> 22, 1);
    if (!pt) return;
    uint32_t f = pfa_alloc_frame();
    if (!f) return;
    char* dst = (char*)kmap(f, KMAP_COPY_TO);
    int i = 0;
    if (cmdline) while (cmdline[i] && i < ARGS_MAX - 1) { dst[i] = cmdline[i]; i++; }
    for (; i < 4096; i++) dst[i] = 0;
    pt[(va >> 12) & 1023] = f | 0x07;
}

int get_free_pid();                                    // piu' sotto, coi processi
int create_process(void (*entry_point)(), int is_virtual, int pid);
static void fpu_state_clean(int pid);   // with the scheduler

// Avvia un .edxi: memoria (edxi_load) e processo. Tutte le strade che
// lanciano app (spawn, la syscall 35, la console all'avvio) passano da qui.
// Le finestre non sono affare del kernel: un'app grafica disegna nella sua
// superficie e la mostra il desktop. Restituisce il pid, o -1 dopo aver
// scritto il motivo nel registro.
// The process spawn_edxi made has all it needs: it may run now
static void spawn_ready(int pid) { if (pid >= 0 && pid < proc_n) PROC(pid).starting = 0; }

static int spawn_edxi(const char* path) {
    int pid = get_free_pid();
    if (pid == -1) {
        print_term("ERROR: maximum number of processes reached.");
        return -1;
    }

    int is_gui = 0, is_virtual = 0;
    const char* err = 0;
    if (!edxi_load(pid, path, &is_gui, &is_virtual, &err)) {
        print_term(err);
        return -1;
    }

    // Il codice parte subito dopo i 16 byte dell'intestazione EDXI
    void (*app_func)(void) = (void (*)(void))(USER_BASE + 16);
    // made with interrupts off and marked "starting" before they come back:
    // no tick can run it before spawn_ready
    uint32_t fl;
    asm volatile("pushf; pop %0; cli" : "=r"(fl) : : "memory");
    create_process(app_func, is_virtual, pid);
    PROC(pid).starting = 1;
    asm volatile("push %0; popf" : : "r"(fl) : "memory");
    // Il nome per ps: il file senza cartella e senza ".edxi"
    {
        const char* b = path;
        for (const char* q = path; *q; q++) if (*q == '/') b = q + 1;
        int k = 0;
        while (b[k] && k < 23 && !(b[k] == '.' && b[k+1] == 'e' && b[k+2] == 'd')) {
            PROC(pid).name[k] = b[k]; k++;
        }
        PROC(pid).name[k] = '\0';
    }
    return pid;
}

// spawn: lancia path con la riga di comando cmdline. in, out ed err sono i
// descrittori del padre da dare al figlio come 0, 1 e 2 (-1: gli stessi del
// padre). Restituisce il pid, -1 se non parte.
static int sys_spawn(const char* path, const char* cmdline, int in, int out, int err) {
    char full[128];
    abs_path(path, full);
    int pid = spawn_edxi(full);
    if (pid < 0) return -1;

    int src[3] = { in, out, err };
    for (int f = 0; f < 3; f++) {
        int pf = (src[f] < 0) ? f : src[f];
        int v = (pf < PROC(current_pid).nfds) ? PROC(current_pid).fds[pf] : 0;
        PROC(pid).fds[f] = v;
        fd_ref(v);
    }
    for (int i = 0; i < 128; i++) PROC(pid).cwd[i] = PROC(current_pid).cwd[i];
    PROC(pid).parent_pid = current_pid;
    PROC(pid).session = PROC(current_pid).session;   // inherited, as fork does
    PROC(pid).pgroup = PROC(current_pid).pgroup;
    spawn_put_args(pid, cmdline);
    spawn_ready(pid);
    return pid;
}

// wait: aspetta che il figlio pid finisca; in *status il suo codice d'uscita
static int sys_wait(int pid, int* status) {
    if (pid <= 0 || pid >= proc_n || PROC(pid).parent_pid != current_pid) return -1;
    if (!PROC(pid).active && !PROC(pid).zombie) return -1;
    PROC(current_pid).wait_child = pid;
    wait_until(child_done, ATTESA_SEMPRE);
    if (PROC(pid).active && PROC(pid).stopped) {
        // It stopped (Ctrl+Z): told once, and it stays the caller's child
        PROC(pid).stop_seen = 1;
        if (status) *status = WAIT_STOPPED | PROC(pid).stop_sig;
        return 0;
    }
    if (status) *status = PROC(pid).exit_code;
    PROC(pid).zombie = 0;          // raccolto: il posto torna libero
    PROC(pid).parent_pid = 0;
    return 0;
}

// Cosa resta da fare quando un processo si chiude: i suoi flussi si
// chiudono, chi lo aspetta si sveglia, e se ha un padre vivo resta da
// raccogliere. I suoi figli non hanno piu' nessuno che li raccolga.
static void stream_close_app(int pid) {
    for (int f = 0; f < PROC(pid).nfds; f++) {
        int v = PROC(pid).fds[f];
        PROC(pid).fds[f] = 0;
        fd_drop(v);
    }
    int par = PROC(pid).parent_pid;
    PROC(pid).zombie = (par > 0 && PROC(par).active);
    for (int c = 1; c < proc_n; c++) {
        if (PROC(c).parent_pid != pid) continue;
        PROC(c).parent_pid = 0;
        if (!PROC(c).active) PROC(c).zombie = 0;
    }
    if (par > 0 && PROC(par).active && PROC(par).wait_child == pid &&
        PROC(par).waiting_for_input == 2)
        PROC(par).waiting_for_input = 0;
}


// ============================================================================
// CHIUSURA DI UN'APPLICAZIONE
// Un'app si chiude in tre modi: exit() chiamata dall'app stessa (anche
// quando il desktop le chiede di chiudere la finestra), un crash, kill. Tutti
// passano da qui: ogni effetto della chiusura si scrive una volta sola, in
// questa funzione, e vale per tutte le strade. Libera la memoria (stack,
// pagine fisiche, tabelle), le superfici, lo schermo se era suo, la casella
// dei messaggi e i flussi.
//
// Non ferma la CPU. Se il processo che si chiude e' quello in esecuzione
// (exit o crash), chi chiama deve poi usare app_wait_for_end(): quel codice
// non esiste piu', e non c'e' nulla a cui tornare.
// ============================================================================
// Lo stack del kernel di un processo che si e' chiuso da solo: la CPU ci
// sta ancora sopra (siamo dentro la sua syscall exit, o nel suo crash), e
// lo restera' finche' lo scheduler non passa ad altro. Liberarlo subito
// voleva dire usare memoria gia' restituita: chiudendo i flussi, un file
// scritto va su disco, ext2 chiede memoria con kmalloc e kmalloc poteva
// restituire proprio questo stack, ancora in uso (lo heap si rompeva). Lo
// libera piu' tardi il ciclo principale, che gira sul suo stack d'avvio
// (libera_stack_rimasti), o create_process se il posto si riusa prima.

static void libera_stack_rimasti(void) {
    for (int p = 1; p < proc_n; p++) {
        if (!PROC(p).stack_free || PROC(p).active || p == current_pid || PROC(p).on_cpu) continue;
        kfree((void*)PROC(p).stack_free);
        PROC(p).stack_free = 0;
    }
}

static void close_app(int pid) {
    if (pid <= 0 || pid >= proc_n || !PROC(pid).active) return;

    // La memoria. Il processo si segna come spento per primo: da questo
    //    momento lo scheduler non lo scegliera' piu'.
    PROC(pid).active = 0;
    // Running on another processor: that one leaves its code first (an IPI
    // brings it into the kernel, where it waits for the lock and then
    // switches to someone else), before its pages go back
    cpu_kick_process(pid);
    user_space_free(pid);
    for (int i = 0; i < surfs_n; i++)
        if (SURF(i).owner == pid) surface_destroy(i);
    if (display_owner_pid == pid) display_release();
    for (int p = 0; p < proc_n; p++)       // non tornera' piu' a lui
        if (PROC(p).display_prev == pid) PROC(p).display_prev = 0;
    PROC(pid).mb_head = PROC(pid).mb_tail = 0;
    stream_close_app(pid);

    // Lo stack del kernel per ultimo, e solo se non ci stiamo sopra
    // (or another processor still is: it is waiting for the lock on it)
    if (pid == current_pid || PROC(pid).on_cpu) PROC(pid).stack_free = PROC(pid).stack_base;
    else kfree((void*)PROC(pid).stack_base);

    // A session leader (a terminal) is gone: everything its session still
    // runs goes too, like Linux's hangup. Otherwise an app started from a
    // closed terminal would live on with nobody to stop it. If the caller
    // itself is one of them, the syscall handler ends it on the way out.
    // Those that stopped are continued first, so they can see it.
    if (PROC(pid).session == pid) {
        for (int c = 1; c < proc_n; c++) {
            if (c == pid || !PROC(c).active || PROC(c).session != pid) continue;
            send_signal(c, SIGHUP);
            if (PROC(c).active && PROC(c).stopped) send_signal(c, SIGCONT);
        }
    }
}

// ============================================================================
// SIGNALS, as on Unix. A signal is a short message from the kernel (or
// another process) that something happened: Ctrl+C (SIGINT), the terminal
// closed (SIGHUP), please end (SIGTERM), Ctrl+Z (SIGTSTP)... Each has a
// default action (end the process with exit code 128 + the signal, stop
// it, or nothing), but a process may ignore it or catch it with a handler
// of its own (signal() in the library), except SIGKILL and SIGSTOP.
//
// A handler runs in the process, in user mode: when the process is about to
// go back to user mode (at the end of a syscall, or when the scheduler
// resumes it), signals_deliver puts a frame on its user stack (its
// registers and FPU as they were, the signal's number, and a return address
// in the library's trampoline) and sends it to the handler. When the
// handler returns, the trampoline calls sigreturn (syscall 79), which
// puts every register back: the program continues where it was. While a
// handler runs its own signal waits (sig_blocked).
//
// Stopping (SIGSTOP, SIGTSTP) only happens at a safe point: in user mode,
// or asleep in the kernel, never in the middle of kernel work. A stopped
// process is skipped by the scheduler until SIGCONT. Its parent, if it
// waits for it (waitpid), wakes up and learns it stopped (WAIT_STOPPED).
// ============================================================================
#define SIGFRAME_MAGIC 0x5167F4A3u
typedef struct {
    uint32_t ret;               // where the handler returns: the trampoline
    uint32_t sig;               // the handler's argument
    uint32_t magic;
    uint32_t blocked;           // sig_blocked before the handler
    regs_t regs;                // the process as it was
    uint8_t fpu[108];
} sigframe_t;

// The signals that would do something now
static uint32_t signals_ready(int pid) {
    return PROC(pid).sig_pending & ~PROC(pid).sig_blocked;
}

// Stops pid now; its parent learns it if it is waiting for it
static void do_stop(int pid) {
    process_t* p = &PROC(pid);
    p->stopped = 1;
    p->stop_pending = 0;
    p->stop_seen = 0;
    int par = p->parent_pid;
    if (par > 0 && PROC(par).active) {
        if (PROC(par).wait_child == pid && PROC(par).waiting_for_input == 2)
            PROC(par).waiting_for_input = 0;
        send_signal(par, SIGCHLD);
    }
}

// Is pid at a point where it can stop at once? Asleep in the kernel, or
// preempted in user mode (its saved frame is ring 3)
static int can_stop_now(int pid) {
    if (pid == current_pid) return 0;
    if (PROC(pid).waiting_for_input) return 1;
    regs_t* r = (regs_t*)PROC(pid).esp;
    return r && (r->cs & 3) == 3;
}

static int send_signal(int pid, int sig) {
    if (pid <= 0 || pid >= proc_n || !PROC(pid).active || sig < 0 || sig >= 32) return -1;
    if (sig == 0) return 0;                          // only "does it exist?"
    process_t* p = &PROC(pid);
    uint32_t h = p->sig_handler[sig];
    if (sig == SIGKILL) {
        p->exit_code = 128 + SIGKILL;
        close_app(pid);
        return 0;
    }
    if (sig == SIGCONT) {                            // always continues; a handler too
        p->stopped = p->stop_pending = 0;
        if (h > 1) p->sig_pending |= 1u << sig;
        return 0;
    }
    if (sig == SIGSTOP || (h == 0 && (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU))) {
        if (p->stopped) return 0;
        p->stop_sig = sig;
        if (can_stop_now(pid)) do_stop(pid);
        else p->stop_pending = 1;
        return 0;
    }
    if (h == 1) return 0;                            // ignored
    if (h == 0) {
        if (sig == SIGCHLD || sig == SIGWINCH) return 0;   // ignored by default
        p->exit_code = 128 + sig;                    // the default: the end
        close_app(pid);
        return 0;
    }
    p->sig_pending |= 1u << sig;                     // a handler: at its next return
    if (p->wait_intr && p->waiting_for_input == 2) p->waiting_for_input = 0;
    return 0;
}

// Before pid goes back to user mode with registers r: a pending stop, then
// the first pending signal with a handler. pid's memory and FPU are the
// ones loaded. Returns 1 if pid stopped (it must not run now).
static int signals_deliver(int pid, regs_t* r) {
    process_t* p = &PROC(pid);
    if (p->stop_pending) { do_stop(pid); return 1; }
    uint32_t ready = signals_ready(pid);
    if (!ready) return 0;
    int sig = 0;
    while (!(ready & (1u << sig))) sig++;
    p->sig_pending &= ~(1u << sig);
    uint32_t h = p->sig_handler[sig];
    if (h <= 1 || !p->sig_tramp) return 0;           // changed meanwhile: nothing to run

    // The frame on the user stack, 16-byte aligned for the handler's call
    uint32_t sp = ((r->uesp - sizeof(sigframe_t) - 16) & ~15u) + 12;
    if (sp < USER_STACK_LOW || sp + sizeof(sigframe_t) > USER_STACK_TOP) {
        p->exit_code = 128 + SIGSEGV;                // no room: as Linux, the end
        close_app(pid);
        return 1;
    }
    sigframe_t* f = (sigframe_t*)sp;
    f->ret = p->sig_tramp;
    f->sig = (uint32_t)sig;
    f->magic = SIGFRAME_MAGIC;
    f->blocked = p->sig_blocked;
    f->regs = *r;
    static uint8_t fpu_tmp[108] __attribute__((aligned(16)));
    asm volatile("fnsave %0" : "=m"(fpu_tmp));       // also gives the handler a clean FPU
    for (int i = 0; i < 108; i++) f->fpu[i] = fpu_tmp[i];
    p->sig_blocked |= 1u << sig;
    r->uesp = sp;
    r->eip = h;
    return 0;
}

// Syscall 79: the handler returned through the trampoline. Its frame is
// just above the user stack pointer (the handler's "ret" took the return
// address): every register goes back as it was.
static void sys_sigreturn(regs_t* r) {
    process_t* p = &PROC(current_pid);
    uint32_t sp = r->uesp - 4;
    if (sp < USER_STACK_LOW || sp + sizeof(sigframe_t) > USER_STACK_TOP ||
        ((sigframe_t*)sp)->magic != SIGFRAME_MAGIC) {
        p->exit_code = 128 + SIGSEGV;
        close_app(current_pid);
        return;
    }
    sigframe_t* f = (sigframe_t*)sp;
    f->magic = 0;
    regs_t saved = f->regs;
    // Only what the program may change: user selectors, no I/O privilege,
    // interrupts on
    saved.cs = 0x1B; saved.ss = 0x23;
    saved.ds = saved.es = saved.fs = saved.gs = 0x23;
    saved.eflags = (saved.eflags & 0x00000CD5u) | 0x202u;
    *r = saved;
    p->sig_blocked = f->blocked & ~((1u << SIGKILL) | (1u << SIGSTOP));
    static uint8_t fpu_tmp[108] __attribute__((aligned(16)));
    for (int i = 0; i < 108; i++) fpu_tmp[i] = f->fpu[i];
    asm volatile("frstor %0" : : "m"(fpu_tmp));
}

// Syscall 78: what the process does with sig from now on (0 default,
// 1 ignore, else a handler; tramp: the library's trampoline). Returns the
// previous setting, -1 for a signal that cannot be changed.
static int sys_signal(int sig, uint32_t h, uint32_t tramp) {
    if (sig <= 0 || sig >= 32 || sig == SIGKILL || sig == SIGSTOP) return -1;
    process_t* p = &PROC(current_pid);
    if (h > 1 && (h < USER_BASE || h >= USER_DEV_BASE)) return -1;
    if (tramp) p->sig_tramp = tramp;
    int old = (int)p->sig_handler[sig];
    p->sig_handler[sig] = h;
    p->sig_pending &= ~(1u << sig);
    return old;
}

// Syscall 77: kill(pid, sig); a negative pid is a process group
static int sys_kill(int pid, int sig) {
    if (sig < 0 || sig >= 32) return -1;
    if (pid > 0) return send_signal(pid, sig);
    if (pid == 0 || pid == -1) return -1;
    int n = 0;
    for (int c = 1; c < proc_n; c++)
        if (PROC(c).active && PROC(c).pgroup == -pid) { send_signal(c, sig); n++; }
    return n ? 0 : -1;
}

// The leader of the caller's session, 0 if it has none (or it is gone)
static int session_leader(void) {
    int s = PROC(current_pid).session;
    if (s <= 0 || s >= proc_n || !PROC(s).active || PROC(s).session != s) return 0;
    return s;
}

// Ctrl+C, Ctrl+Z: sig goes to the foreground group of the caller's session
// (never to the leader). Returns how many processes got it.
static int session_signal(int sig) {
    int s = session_leader();
    if (!s) return 0;
    int fg = PROC(s).fg_group, n = 0;
    if (fg <= 0) return 0;
    for (int c = 1; c < proc_n; c++) {
        if (c == s || !PROC(c).active || PROC(c).session != s ||
            PROC(c).pgroup != fg) continue;
        send_signal(c, sig);
        n++;
    }
    return n;
}

// Is fd a terminal? It is when it writes into a pipe whose reading end is
// held by the session's leader: the terminal shows what arrives there.
// Programs use it to colour their output only on screen (ls), as on Linux.
static int sys_isatty(int fd) {
    if (fd < 0 || fd >= PROC(current_pid).nfds) return 0;
    int v = PROC(current_pid).fds[fd];
    if (!(v & FD_PIPE_W)) return 0;
    int s = session_leader();
    if (!s) return 0;
    for (int f = 0; f < PROC(s).nfds; f++)
        if (PROC(s).fds[f] == (FD_PIPE_R | (v & 0xFFFF))) return 1;
    return 0;
}

// waitpid without waiting: a finished child (pid, or any with -1) is
// collected and its pid returned; 0 if none has finished yet, -1 if there
// is no such child
static int sys_wait_nohang(int pid, int* status) {
    int any = 0;
    for (int c = 1; c < proc_n; c++) {
        if (PROC(c).parent_pid != current_pid) continue;
        if (pid > 0 && c != pid) continue;
        if (!PROC(c).active && !PROC(c).zombie) continue;
        any = 1;
        if (PROC(c).active && PROC(c).stopped && !PROC(c).stop_seen) {
            PROC(c).stop_seen = 1;
            if (status) *status = WAIT_STOPPED | PROC(c).stop_sig;
            return c;
        }
        if (PROC(c).zombie && !PROC(c).active) {
            if (status) *status = PROC(c).exit_code;
            PROC(c).zombie = 0;
            PROC(c).parent_pid = 0;
            return c;
        }
    }
    return any ? 0 : -1;
}

// Il processo in esecuzione si e' appena chiuso: si aspetta che lo scheduler
// passi ad altro, e non si torna mai piu' qui.
static void app_wait_for_end(void) {
    // IL SALVAVITA: riaccendiamo il timer, altrimenti lo scheduler non
    // arriverebbe mai a toglierci la CPU
    asm volatile("sti");
    while (1) { asm volatile("int $0x81"); }    // gone at once: the scheduler skips us
}

void kill_process() {
    close_app(current_pid);
    app_wait_for_end();
}


// Helper: Trova il primo PID libero
// A new slot at the end of the table (see THE PROCESSES' TABLE): its
// process_t and its first descriptors; the table of pointers doubles when
// full (the old one is kept: it may still be read). -1 without memory.
static int proc_grow(void) {
    if (proc_n >= PID_IDLE - 1) return -1;
    process_t* p = (process_t*)kmalloc(sizeof(process_t));
    int* f = (int*)kmalloc(FD_FIRST * sizeof(int));
    if (!p || !f) { if (p) kfree(p); if (f) kfree(f); return -1; }
    for (uint32_t i = 0; i < sizeof(process_t); i++) ((char*)p)[i] = 0;
    for (int i = 0; i < FD_FIRST; i++) f[i] = 0;
    p->fds = f;
    p->nfds = FD_FIRST;
    if (proc_n == proc_cap) {
        process_t** t = (process_t**)kmalloc(2 * proc_cap * sizeof(process_t*));
        if (!t) { kfree(f); kfree(p); return -1; }
        for (int i = 0; i < proc_n; i++) t[i] = procs[i];
        procs = t;
        proc_cap *= 2;
    }
    procs[proc_n] = p;
    return proc_n++;
}

// The first free slot; with none, a new one
int get_free_pid() {
    for(int i=1; i<proc_n; i++) {
        // Un processo finito che il padre non ha ancora raccolto (wait) tiene
        // il posto: il suo codice d'uscita deve restare leggibile
        // (nor while a processor is still on its old stack: see close_app)
        if(!PROC(i).active && !PROC(i).zombie && !PROC(i).on_cpu) return i;
    }
    return proc_grow();
}

// La memoria dell'app (PROC(pid).page_tables) l'ha gia' preparata
// edxi_load
int create_process(void (*entry_point)(), int is_virtual, int pid) {
    if(pid <= 0 || pid >= proc_n) return -1;
    fpu_state_clean(pid);               // a fresh FPU, not the last owner's

    // Lo stack del processo che aveva questo posto, se non e' ancora
    // stato liberato (close_app): chi lo usava non tornera' piu'
    if (PROC(pid).stack_free) { kfree((void*)PROC(pid).stack_free); PROC(pid).stack_free = 0; }
    uint32_t* stack = (uint32_t*)kmalloc(PROC_STACK_SIZE); // Stack privato del kernel
    PROC(pid).stack_base = (uint32_t)stack;
    PROC(pid).is_critical_io = 0; // INIZIALIZZAZIONE DELLO SCUDO

    // Andiamo in cima alla RAM privata e scendiamo al contrario
    uint32_t* st = (uint32_t*)((uint8_t*)stack + PROC_STACK_SIZE);

    // 1. Se l'app esegue 'ret', salterà qui per suicidarsi pulendo la RAM
    *(--st) = (uint32_t)kill_process;

    
    
    // 2. L'Hardware Frame: i valori esatti che il comando 'iret' si aspetta di trovare
    if (is_virtual) {
        // === LANCIO IN RING 3 (USER MODE) ===
        // Per andare in Ring 3, IRET pretende 5 valori
        *(--st) = 0x23;                 // SS  (Segmento Dati Utente: 0x20 + Ring 3)
        // ESP: lo stack dell'app parte dalla cima del suo spazio e scende.
        // Prima stava a 128 KB dall'inizio, e un'app piu' grande (tcc) se lo
        // trovava sopra il proprio codice.
        *(--st) = USER_STACK_TOP;
        *(--st) = 0x0202;               // EFLAGS (Interrupt Abilitati)
        *(--st) = 0x1B;                 // CS  (Segmento Codice Utente: 0x18 + Ring 3)
        *(--st) = (uint32_t)0x40000010; // EIP (Punta dopo l'header EDXI)
    } else {
        // === LANCIO IN RING 0 (KERNEL MODE / VECCHIE APP PIATTE) ===
        // Per restare in Ring 0, IRET pretende solo 3 valori
        *(--st) = 0x0202;               // EFLAGS
        uint16_t cs; asm volatile("mov %%cs, %0" : "=r"(cs));
        *(--st) = (uint32_t)cs;         // CS
        *(--st) = (uint32_t)entry_point;// EIP
    }

    
    // 3. I Registri Generali: i valori esatti che il comando 'popal' si aspetta!
    // Vanno inseriti in ordine opposto (EAX in cima, EDI in fondo)
    *(--st) = 0; // EAX
    *(--st) = 0; // ECX
    *(--st) = 0; // EDX
    *(--st) = 0; // EBX
    *(--st) = 0; // ESP (ignorato dal popal, ma lo spazio serve)
    *(--st) = 0; // EBP
    *(--st) = 0; // ESI
    *(--st) = 0; // EDI

    // 4. NUOVO: I Registri di Segmento (Vitali per non far crashare il Ring 3)
    uint32_t data_seg = is_virtual ? 0x23 : 0x10; // 0x23 per Utenti, 0x10 per Kernel
    *(--st) = data_seg; // DS
    *(--st) = data_seg; // ES
    *(--st) = data_seg; // FS
    *(--st) = data_seg; // GS

    // Salviamo la posizione in cui siamo arrivati
    PROC(pid).esp = (uint32_t)st;
    PROC(pid).active = 1;
    
    PROC(pid).waiting_for_input = 0;
    PROC(pid).wake_tick = 0;

    // Flussi e famiglia: un processo appena nato non ne ha. Se lo lancia
    // spawn, e' spawn a darglieli subito dopo.
    for (int f = 0; f < PROC(pid).nfds; f++) PROC(pid).fds[f] = 0;
    PROC(pid).cwd[0] = '/';
    PROC(pid).cwd[1] = '\0';
    PROC(pid).parent_pid = 0;
    PROC(pid).exit_code = 0;
    PROC(pid).zombie = 0;
    PROC(pid).wait_pipe = -1;
    PROC(pid).watch_pipe = -1;
    PROC(pid).wait_child = 0;
    PROC(pid).session = PROC(pid).pgroup = PROC(pid).fg_group = 0;
    PROC(pid).sig_pending = PROC(pid).sig_blocked = 0;
    for (int i = 0; i < 32; i++) PROC(pid).sig_handler[i] = 0;
    PROC(pid).sig_tramp = 0;
    PROC(pid).stopped = PROC(pid).stop_pending = 0;
    PROC(pid).stop_seen = PROC(pid).stop_sig = 0;
    PROC(pid).robot_ok = 0;             // the robot's permission is never inherited
    PROC(pid).wait_intr = 0;
    PROC(pid).frame = 0;
    PROC(pid).cpu_ticks = 0;
    PROC(pid).on_cpu = 0;
    return pid;
}


// ==========================================
// GDT (GLOBAL DESCRIPTOR TABLE) E RING 3
// ==========================================

struct gdt_entry {
    uint16_t limit_low; uint16_t base_low; uint8_t base_middle;
    uint8_t access; uint8_t granularity; uint8_t base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit; uint32_t base;
} __attribute__((packed));

// Entries 0-4 the segments, 5 the first processor's TSS, 5 + i the TSS of
// processor i (see PROCESSORS)
struct gdt_entry gdt[5 + CPU_MAX];
struct gdt_ptr gdtp;

void gdt_set_gate(int num, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt[num].base_low = (base & 0xFFFF); gdt[num].base_middle = (base >> 16) & 0xFF;
    gdt[num].base_high = (base >> 24) & 0xFF; gdt[num].limit_low = (limit & 0xFFFF);
    gdt[num].granularity = (limit >> 16) & 0x0F; gdt[num].granularity |= gran & 0xF0;
    gdt[num].access = access;
}

// STRUTTURA DEL TSS (Il ponte di emergenza per il Ring 0)
struct tss_entry_struct {
    uint32_t prev_tss;
    uint32_t esp0;     // LO STACK DI EMERGENZA (Kernel Stack)
    uint32_t ss0;      // Il segmento dati del Kernel
    uint32_t esp1, ss1, esp2, ss2, cr3, eip, eflags, eax, ecx, edx, ebx, esp, ebp, esi, edi, es, cs, ss, ds, fs, gs, ldt, trap, iomap_base;
} __attribute__((packed));

struct tss_entry_struct tss_entry;
static struct tss_entry_struct ap_tss[CPU_MAX];   // the other processors' (index 0 unused)

// Processor i's TSS: its descriptor in the GDT, loaded with ltr (on that
// processor). Only esp0 and ss0 matter: the stack for coming into the
// kernel from an app, which the scheduler sets at every switch.
static void ap_tss_load(int i) {
    struct tss_entry_struct* t = &ap_tss[i];
    for (size_t k = 0; k < sizeof(*t); k++) ((uint8_t*)t)[k] = 0;
    t->ss0 = 0x10;
    t->iomap_base = sizeof(*t);
    gdt_set_gate(5 + i, (uint32_t)t, sizeof(*t), 0xE9, 0x00);
    uint16_t sel = (uint16_t)((5 + i) * 8 + 3);
    asm volatile("ltr %0" : : "r"(sel));
    cpus_k[i].tss = t;
}

void write_tss(int32_t num, uint16_t ss0, uint32_t esp0) {
    uint32_t base = (uint32_t) &tss_entry;
    uint32_t limit = sizeof(tss_entry);
    gdt_set_gate(num, base, limit, 0xE9, 0x00);
    for(size_t i=0; i<sizeof(tss_entry); i++) ((uint8_t*)&tss_entry)[i] = 0;
    tss_entry.ss0  = ss0;
    tss_entry.esp0 = esp0;
    tss_entry.iomap_base = sizeof(tss_entry);
}

void init_gdt() {
    gdtp.limit = (sizeof(struct gdt_entry) * (5 + CPU_MAX)) - 1;
    for (int i = 6; i < 5 + CPU_MAX; i++) gdt_set_gate(i, 0, 0, 0, 0);
    gdtp.base  = (uint32_t)&gdt;

    gdt_set_gate(0, 0, 0, 0, 0); // Nullo
    gdt_set_gate(1, 0, 0xFFFFFFFF, 0x9A, 0xCF); // Codice Kernel (Ring 0)
    gdt_set_gate(2, 0, 0xFFFFFFFF, 0x92, 0xCF); // Dati Kernel (Ring 0)
    gdt_set_gate(3, 0, 0xFFFFFFFF, 0xFA, 0xCF); // Codice App (Ring 3)
    gdt_set_gate(4, 0, 0xFFFFFFFF, 0xF2, 0xCF); // Dati App (Ring 3)
    write_tss(5, 0x10, 0x0); // TSS (Entry 5)

    asm volatile(
        "lgdt %0 \n"
        "mov $0x10, %%ax \n"
        "mov %%ax, %%ds \n"
        "mov %%ax, %%es \n"
        "mov %%ax, %%fs \n"
        "mov %%ax, %%gs \n"
        "mov %%ax, %%ss \n"
        "ljmp $0x08, $1f \n"
        "1: \n"
        "mov $0x2B, %%ax \n" // 0x28 (Entry 5) + 3 (RPL) = 0x2B
        "ltr %%ax \n"        // Installiamo il TSS nella CPU
        : : "m"(gdtp)
    );
    cpus_k[0].tss = &tss_entry;
    cur_tss = &tss_entry;
}


// ==========================================
// TERMINAZIONE FORZATA DELLE APP (Crash)
// ==========================================
void terminate_faulting_app(const char* reason) {
    k_take();                    // from an exception in an app: not taken yet
    print_term(reason);
    // Anche a chi l'ha lanciata, se c'e': il terminale lo mostra
    if (PROC(current_pid).fds[2]) {
        int n = 0;
        while (reason[n]) n++;
        sys_write(2, reason, n);
        sys_write(2, "\n", 1);
    }

    // Come ogni altra chiusura: anche le sue superfici se ne vanno, e il
    // desktop toglie le finestre
    close_app(current_pid);
    app_wait_for_end();
}


// ==========================================
// SCHERMATA BLU DELLA MORTE (KERNEL PANIC)
// ==========================================
void kernel_panic(const char* err_msg) {
    // 1. CHIUDIAMO LE PORTE: Niente più timer, niente più mouse. Il tempo si ferma.
    asm volatile("cli");
    serial_line("KERNEL PANIC:");
    serial_line(err_msg);
    // The other processors stop too (an NMI: see isr_nmi), or they would go
    // on running apps on a broken kernel
    system_halting = 1;
    smp_halt_others();

    // 2. Dipingiamo brutalmente tutta la RAM video di Blu Scuro
    // (before the buffers exist, on the screen itself)
    if (!backbuffer) { backbuffer = fb; if (fb_pitch) fb_width = fb_pitch; }
    for (int i = 0; i < fb_width * fb_height; i++) {
        backbuffer[i] = 0xFF0000AA; 
    }

    // 3. Disegniamo il testo di errore bypassando il Window Manager
    draw_string("==================================================", 50, 50, 0xFFFFFFFF, 2);
    draw_string("                   KERNEL PANIC                   ", 50, 80, 0xFFFFFFFF, 2);
    draw_string("==================================================", 50, 110, 0xFFFFFFFF, 2);
    
    draw_string("A fatal error stopped the system.", 50, 160, 0xFFFFFFFF, 1);
    draw_string("Reason for the halt:", 50, 190, 0xFFFFFFFF, 1);
    
    draw_string(err_msg, 50, 220, 0xFFFFFF00, 2); // Il messaggio di errore in Giallo
    
    draw_string("System halted to prevent data corruption.", 50, 280, 0xFFFFFFFF, 1);
    draw_string("Restart the machine by hand.", 50, 300, 0xFFFFFFFF, 1);

    swap_buffers();

    // 4. LA MORTE DELLA CPU: Un ciclo infinito in cui la CPU si mette a dormire (Halt)
    while(1) {
        asm volatile("hlt");
    }
}

// --- FUNZIONI C INTELLIGENTI CHE LEGGONO IL RING ---
// Il parametro 'cs' ci viene passato direttamente dall'Assembly

void panic_generic(uint32_t cs) { 
    if ((cs & 3) == 3) terminate_faulting_app("APP ERROR: hardware exception. Terminated.");
    else kernel_panic("Unhandled hardware exception in the kernel"); 
}

void panic_divzero(uint32_t cs) { 
    // L'operatore bitwise '& 3' isola gli ultimi 2 bit del registro CS
    if ((cs & 3) == 3) terminate_faulting_app("APP ERROR: division by zero! Process terminated.");
    else kernel_panic("Interrupt 0x00: division by zero in the kernel!"); 
}

void panic_gpf(uint32_t cs, uint32_t eip, uint32_t err, uint32_t* frame) { 
    if ((cs & 3) == 3) terminate_faulting_app("APP ERROR: memory violation (GPF)! Terminated.");
    else {
        // where, in the log (and so on the serial port): i686-elf-nm -n myos.bin
        char m[96] = "GPF in the kernel at EIP 0x", n[12];
        static const char hex[] = "0123456789ABCDEF";
        int k = 0;
        while (m[k]) k++;
        for (int i = 7; i >= 0; i--) m[k++] = hex[(eip >> (i * 4)) & 15];
        m[k] = '\0';
        const char* e = ", error code ";
        while (*e) m[k++] = *e++;
        itoa(err, n);
        for (char* c = n; *c; c++) m[k++] = *c;
        m[k] = '\0';
        print_term(m);
        // the words above the fault's own frame (err, eip, cs, eflags): when
        // the fault is on an iret, the frame it was returning with
        {
            char w[160] = "GPF stack:";
            int q = 0;
            while (w[q]) q++;
            for (int i = 4; i < 12; i++) {
                w[q++] = ' ';
                for (int b = 7; b >= 0; b--) w[q++] = hex[(frame[i] >> (b * 4)) & 15];
            }
            const char* t = ", cpu ";
            while (*t) w[q++] = *t++;
            itoa((uint32_t)smp_index(), n);
            for (char* c = n; *c; c++) w[q++] = *c;
            t = ", pid ";
            while (*t) w[q++] = *t++;
            itoa((uint32_t)current_pid, n);
            for (char* c = n; *c; c++) w[q++] = *c;
            w[q] = '\0';
            print_term(w);
            // the user segments as the GDT holds them now, and where this
            // processor's GDTR points
            struct { uint16_t lim; uint32_t base; } __attribute__((packed)) g;
            asm volatile("sgdt %0" : "=m"(g));
            const uint32_t* gw = (const uint32_t*)g.base;
            uint32_t vals[6] = { g.base, g.lim, gw[6], gw[7], gw[8], gw[9] };
            char z[120] = "GDT base, limit, entry 3, entry 4:";
            q = 0;
            while (z[q]) q++;
            for (int i = 0; i < 6; i++) {
                z[q++] = ' ';
                for (int b = 7; b >= 0; b--) z[q++] = hex[(vals[i] >> (b * 4)) & 15];
            }
            z[q] = '\0';
            print_term(z);
        }
        kernel_panic("Interrupt 0x0D: general protection fault in the kernel!");
    }
}

// ==========================================
// GESTORE DEL PAGE FAULT (Interrupt 14)
// ==========================================
static uint32_t fault_eip = 0;          // the faulting instruction (pagefault_entry)
void panic_pagefault(uint32_t cs) { 
    uint32_t cr2_val;
    asm volatile("mov %%cr2, %0" : "=r" (cr2_val));
    
    // IL CUORE DEL DEMAND PAGING
    // Solo sotto la finestra delle superfici: li' le pagine le mette il
    // kernel quando crea una superficie, e un accesso a un posto vuoto e'
    // un errore dell'app, non memoria da regalarle
    if (cr2_val >= USER_BASE && cr2_val < USER_STACK_TOP) {

        // La tabella delle pagine di quella zona da 4 MB, nello spazio montato
        // in questo momento. Se manca la si crea: le tabelle nascono qui, al
        // primo accesso, come le pagine.
        uint32_t* active_pt = 0;
        if (user_space_pid > 0)
            active_pt = user_space_table(user_space_pid, (cr2_val - USER_BASE) >> 22, 1);

        // The page is already there: another processor put it in (the
        // process was mounted there too), or this directory lacked the
        // table, which user_space_table has just hooked in. Nothing to add.
        if (active_pt != 0 && (active_pt[((cr2_val - USER_BASE) >> 12) & 1023] & 0x01)) {
            asm volatile("invlpg (%0)" :: "r" (cr2_val) : "memory");
            return;
        }

        // Se c'è una mappa montata, cuciamo la RAM su quella
        if (active_pt != 0) {
            uint32_t physical_frame = pfa_alloc_frame();
            if (physical_frame == 0) {
                terminate_faulting_app("OOM ERROR: out of physical RAM!");
                return;
            }

            uint8_t* frame_ptr = (uint8_t*)kmap(physical_frame, KMAP_FAULT);
            for(int i = 0; i < 4096; i++) {
                frame_ptr[i] = 0;
            }
            
            active_pt[((cr2_val - USER_BASE) >> 12) & 1023] = physical_frame | 0x07;
            
            asm volatile("invlpg (%0)" :: "r" (cr2_val) : "memory");
            return; 
        }
    }

    // Se arriviamo qui, il Page Fault non era previsto...
    if ((cs & 3) == 3) {
        char msg[160] = "APP ERROR: memory violation at: ";
        char num[32]; itoa(cr2_val, num);
        int i = 0; while(msg[i]) i++;
        int j = 0; while(num[j]) msg[i++] = num[j++];
        // Who, where in its code, and on which processor
        const char* more[3] = { " (", PROC(current_pid).name, ", code at " };
        for (int m = 0; m < 3; m++) for (j = 0; more[m][j] && i < 120; j++) msg[i++] = more[m][j];
        static const char hx[] = "0123456789ABCDEF";
        for (int sh = 28; sh >= 0; sh -= 4) msg[i++] = hx[(fault_eip >> sh) & 15];
        msg[i++] = ','; msg[i++] = ' '; msg[i++] = 'C'; msg[i++] = 'P'; msg[i++] = 'U'; msg[i++] = ' ';
        msg[i++] = (char)('0' + this_cpu); msg[i++] = ')';
        msg[i] = '\0';
        terminate_faulting_app(msg);
    } else {
        char msg[100] = "KERNEL PANIC: page fault at address: ";
        char num[32]; itoa(cr2_val, num);
        int i = 0; while(msg[i]) i++;
        int j = 0; while(num[j]) msg[i++] = num[j++]; msg[i] = '\0';
        kernel_panic(msg); 
    }
}

// The NMI (vector 2): another processor's kernel panic (system_halting),
// and then this one stops; otherwise a hardware NMI (a memory error), as
// before: the generic exception
volatile int system_halting = 0;
__attribute__((naked)) void isr_nmi() {
    asm volatile("cmpl $0, system_halting \n jne 1f \n"
                 "mov 4(%esp), %eax \n push %eax \n call panic_generic \n"
                 "1: cli \n hlt \n jmp 1b");
}

// --- Leggono il CS dallo Stack della CPU ---
// In x86, se non c'è l'Error Code, il CS è distante 4 byte dall'ESP.
// Se c'è l'Error Code (come nel Page Fault o GPF), il CS è distante 8 byte.

__attribute__((naked)) void isr_generic() { 
    asm volatile("mov 4(%esp), %eax \n push %eax \n call panic_generic"); 
}
// The exceptions that push an error code (8 double fault, 10 invalid TSS,
// 11 segment not present, 12 stack fault, 17 alignment check): there the
// CS is 8 bytes up, not 4. Before, they shared isr_generic and read the
// EIP as if it were the CS.
__attribute__((naked)) void isr_generic_err() {
    asm volatile("mov 8(%esp), %eax \n push %eax \n call panic_generic");
}
__attribute__((naked)) void isr0_divzero() { 
    asm volatile("mov 4(%esp), %eax \n push %eax \n call panic_divzero"); 
}
// panic_gpf(cs, eip, error code): the CPU pushed the error code, EIP, CS
__attribute__((naked)) void isr13_gpf() { 
    asm volatile("mov %esp, %edx \n mov 8(%esp), %eax \n mov 4(%esp), %ebx \n mov 0(%esp), %ecx \n"
                 "push %edx \n push %ecx \n push %ebx \n push %eax \n call panic_gpf"); 
}
// The page fault with the kernel lock: taken on the way in, let go on the
// way back to an app (see PROCESSORS)
void pagefault_entry(uint32_t* cs_slot) {
    uint32_t cs = *cs_slot;
    k_take();
    fault_eip = cs_slot[-1];
    panic_pagefault(cs);
    if ((cs & 3) == 3) {
        if (process_dead(current_pid)) app_wait_for_end();
        asm volatile("cli");
        k_drop();
    }
}

__attribute__((naked)) void isr14_pfault() { 
    asm volatile(
        "pushal \n"               // 1. Salva tutti i registri per non corrompere l'App
        
        // 2. Troviamo il CS: 32 byte (pushal) + 4 byte (Error Code) + 4 byte (EIP) = Offset 40
        "lea 40(%esp), %eax \n"   
        "push %eax \n"            // 3. Where the CS is (the EIP just below), to the C function
        
        "call pagefault_entry \n" // 4. Esegui la magia del Demand Paging
        
        "add $4, %esp \n"         // 5. Rimuovi l'argomento (CS) dallo Stack
        "popal \n"                // 6. Ripristina intatti i registri dell'App
        
        "add $4, %esp \n"         // 7. Rimuovi l'Error Code spinto dalla CPU
        "iret \n"                 // 8. Ritorno trionfale all'istruzione crashata!
    ); 
}

// La singola "voce" nella rubrica telefonica della CPU
struct idt_entry {
    uint16_t base_low;   // Parte bassa dell'indirizzo della nostra funzione C
    uint16_t sel;        // Il segmento di codice (Code Segment)
    uint8_t  zero;       // Sempre zero
    uint8_t  flags;      // Permessi (Chi può suonare questo campanello?)
    uint16_t base_high;  // Parte alta dell'indirizzo
} __attribute__((packed));

// Il puntatore speciale che daremo in pasto alla CPU
struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

struct idt_entry idt[256];
struct idt_ptr idtp;

// Struttura fittizia richiesta da GCC per le interruzioni
struct interrupt_frame; 


// --- IL BATTITO CARDIACO E LO SCHEDULER (Interrupt 32) ---
volatile uint32_t current_esp;


// THE FPU STATE OF EVERY PROCESS. The x87 registers (the numbers with a
// decimal point: the calculator, the SVG drawing) belong to the process
// that is running: at every switch they are saved (fnsave, 108 bytes) for
// the one leaving and loaded (frstor) for the one coming in. Without this,
// two programs doing maths at the same time would mix their numbers.
// (One more per processor: its idle loop.)

// A just-initialised FPU, written by hand (fninit would wipe the FPU of
// whoever is running): control word 0x037F (every exception masked, 64-bit
// precision), every register empty (tag word 0xFFFF)
static void fpu_state_clean(int pid) {
    for (int i = 0; i < 108; i++) PROC(pid).fpu[i] = 0;
    PROC(pid).fpu[0] = 0x7F; PROC(pid).fpu[1] = 0x03;
    PROC(pid).fpu[8] = 0xFF; PROC(pid).fpu[9] = 0xFF;
}

// The kernel's main loop sleeping (hlt) because it had nothing to do: the
// ticks that find it so are idle time (top)
volatile int kernel_idle = 0;
uint32_t idle_ticks = 0;

// The profiler (syscall 81, command prof): while prof_pid runs, each timer
// tick notes where it was (its user-mode eip; 1 if it was inside the kernel,
// in a syscall). Many samples show where a program spends its time.
#define PROF_MAX 4096
static uint32_t prof_eip[PROF_MAX];
static int prof_n = 0, prof_pid = 0;

static void schedule_switch(int yield);
static void app_wait_for_end(void);

// Can processor me run process p now? Alive, not asleep or stopped, not
// running on another processor; the kernel's main loop (pid 0) only on the
// first. One that must stop and is in user mode stops here, at a safe point.
static int runnable_on(int p, int me) {
    process_t* q = &PROC(p);
    if (!q->active || q->starting || q->waiting_for_input > 0 || q->stopped) return 0;
    if (q->on_cpu && q->on_cpu != me + 1) return 0;
    if (p == 0) return me == 0;
    if (q->stop_pending && (((regs_t*)q->esp)->cs & 3) == 3) { do_stop(p); return 0; }
    return 1;
}

// Is some process waiting for a processor? (none running it)
static int work_waiting(void) {
    for (int p = 1; p < proc_n; p++) {
        process_t* q = &PROC(p);
        if (q->active && !q->starting && !q->waiting_for_input && !q->stopped && !q->on_cpu) return 1;
    }
    return 0;
}

// A processor asleep in its idle loop (or the first, in kernel_rest) is
// woken with an IPI when there is work it could take: otherwise it would
// notice only at its next timer tick, 10 ms later
static void cpus_wake_idle(void) {
    if (!work_waiting()) return;
    for (int c = 0; c < CPU_MAX; c++) {
        if (c == this_cpu || !cpus_k[c].online || !cpus_k[c].halted) continue;
        cpus_k[c].halted = 0;
        smp_ipi(c, IPI_VECTOR);
        return;                                  // one is enough: it takes it
    }
}

// What a processor does when it is asked (IPI_VECTOR), also while it spins
// waiting for the lock: the holder may be waiting for its answer
static void cpu_service(cpu_t* c) {
    if (c->flush) {
        asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax");
        c->flush = 0;
    }
}

// Pages of an app's memory went away (or changed): every other processor
// flushes its TLB, which may still remember them, before they are reused.
// The caller holds the lock and has flushed its own.
static void tlb_shootdown(void) {
    if (cpus_up <= 1) return;
    for (int c = 0; c < CPU_MAX; c++) {
        if (c == this_cpu || !cpus_k[c].online) continue;
        cpus_k[c].flush = 1;
        smp_ipi(c, IPI_VECTOR);
    }
    for (int c = 0; c < CPU_MAX; c++) {
        if (c == this_cpu || !cpus_k[c].online) continue;
        for (uint32_t n = 0; cpus_k[c].flush && n < 50000000u; n++) asm volatile("pause");
        if (cpus_k[c].flush) { cpus_k[c].flush = 0; print_term("CPU: a processor did not answer a TLB flush"); }
    }
}

// Process pid is being closed: if another processor is running it, an IPI
// brings that processor into the kernel (it answers the flush at once,
// then waits for the lock, and once it has it switches to someone else:
// kick). From then on it does not touch the process's pages.
static void cpu_kick_process(int pid) {
    int c = PROC(pid).on_cpu - 1;
    if (c < 0 || c == this_cpu) return;
    cpus_k[c].kick = 1;
    cpus_k[c].flush = 1;
    smp_ipi(c, IPI_VECTOR);
    for (uint32_t n = 0; cpus_k[c].flush && n < 50000000u; n++) asm volatile("pause");
    cpus_k[c].flush = 0;
}

// The way out of the kernel towards an interrupted frame: back to an app
// (ring 3) means letting the lock go, unless the app was closed meanwhile
// (by another processor, while this one waited for the lock): then there
// is nothing to go back to. Interrupts off: see k_drop.
static void k_exit_to(regs_t* r) {
    if ((r->cs & 3) != 3) return;
    if (process_dead(current_pid)) app_wait_for_end();
    asm volatile("cli");
    k_drop();
}

// The same for the entries that switch stacks. The stack to go on with is
// read while the lock is still held: right after k_drop another processor
// may take it and change current_esp.
static uint32_t k_leave(uint32_t esp) {
    k_exit_to((regs_t*)esp);
    return esp;
}

// The PIT (100 times a second, first processor only): the time goes on,
// whoever was running is charged one tick, and the next process gets the
// CPU. The time moves before taking the lock: a processor holding it may
// be waiting for the time to pass.
uint32_t timer_entry(uint32_t esp) {
    system_ticks++;
    k_take();
    current_esp = esp;
    PROC(current_pid).cpu_ticks++;
    if (current_pid == 0 && kernel_idle) idle_ticks++;
    if (prof_pid && current_pid == prof_pid && prof_n < PROF_MAX) {
        regs_t* r = (regs_t*)current_esp;
        prof_eip[prof_n++] = r->eip;             // in the kernel too (below 0x40000000)
    }
    schedule_switch(0);
    outb(0x20, 0x20);                            // the PIC's EOI
    return k_leave(current_esp);
}

// The APIC timer of the other processors (100 times a second): the same,
// without the time (the first processor counts it)
uint32_t ap_timer_entry(uint32_t esp) {
    k_take();
    current_esp = esp;
    PROC(current_pid).cpu_ticks++;
    cpus_k[this_cpu].ticks++;
    if (current_pid >= proc_n) cpus_k[this_cpu].idle_ticks++;
    if (prof_pid && current_pid == prof_pid && prof_n < PROF_MAX)
        prof_eip[prof_n++] = ((regs_t*)current_esp)->eip;
    schedule_switch(0);
    smp_eoi();
    return k_leave(current_esp);
}

// int 0x81 (ring 0 only): whoever is in the kernel gives up the rest of its
// turn; the next process runs at once, the time does not move
uint32_t yield_entry(uint32_t esp) {
    k_take();
    current_esp = esp;
    schedule_switch(1);
    return k_leave(current_esp);
}

// IPI_VECTOR: a TLB flush, a kick (leave the process: it was closed), or
// just a wake up. Without the lock, unless there is a kick.
uint32_t ipi_entry(uint32_t esp) {
    cpu_t* c = &cpus_k[smp_index()];
    cpu_service(c);
    smp_eoi();
    if (c->kick && (((regs_t*)esp)->cs & 3) == 3) {
        k_take();
        current_esp = esp;
        schedule_switch(0);
        return k_leave(current_esp);
    }
    return esp;
}

// Il Direttore d'Orchestra: sceglie chi deve suonare ora (on the processor
// holding the lock). The first processor goes round all the processes,
// the kernel's main loop among them, as always; the others go round the
// apps, and with nothing to run go to their idle loop.
static void schedule_switch(int yield) {
    int me = this_cpu;
    cpu_t* c = &cpus_k[me];
    int leaving = current_pid;
    c->kick = 0;

    // Salviamo l'ESP nel processo che stiamo mettendo in pausa
    PROC(leaving).esp = current_esp;

    // Le app in attesa con scadenza (syscall 26) si risvegliano qui. Il ciclo
    // qui sotto salta chi dorme: da sole non avrebbero mai la CPU per
    // accorgersi che il tempo e' passato.
    for (int wp = 0; wp < proc_n; wp++) {
        if (PROC(wp).active && PROC(wp).waiting_for_input == 2 &&
            PROC(wp).wake_tick != 0 &&
            (int32_t)(system_ticks - PROC(wp).wake_tick) >= 0) {
            PROC(wp).waiting_for_input = 0;
            PROC(wp).wake_tick = 0;
        }
    }

    // Round robin
    int next = -1;
    if (me == 0) {
        int p = leaving;
        for (int k = 0; k < proc_n; k++) {
            p = (p + 1) % proc_n;
            if (runnable_on(p, 0)) { next = p; break; }
        }
        if (next < 0) next = 0;                  // the main loop is always there
    } else {
        int p = c->last;
        for (int k = 0; k < proc_n - 1; k++) {
            p = p % (proc_n - 1) + 1;            // 1 .. proc_n - 1
            if (runnable_on(p, me)) { next = p; break; }
        }
        if (next < 0) next = PID_IDLE + me;      // its idle loop
        else c->last = next;
    }

    // The FPU follows the process; so does the processor
    if (next != leaving) {
        asm volatile("fnsave %0" : "=m"(PROC(leaving).fpu));
        asm volatile("frstor %0" : : "m"(PROC(next).fpu));
        PROC(leaving).on_cpu = 0;
        PROC(next).on_cpu = me + 1;
    }
    current_pid = next;

    // Carichiamo l'ESP del nuovo processo
    current_esp = PROC(current_pid).esp;

    // TSS: Diciamo alla CPU dove si trova lo Stack di emergenza di QUESTO specifico processo
    ((struct tss_entry_struct*)cur_tss)->esp0 = PROC(current_pid).stack_base + PROC_STACK_SIZE;

    // RIMAPPATURA DELLA MEMORIA VIRTUALE: lo spazio dell'app che entra (per il
    // kernel, pid 0, la zona delle app resta vuota). Svuota anche il TLB.
    user_space_mount(current_pid);

    // Going back to user mode: a signal with a handler starts it now (its
    // memory and FPU are loaded)
    if (current_pid > 0 && current_pid < proc_n) {
        regs_t* r = (regs_t*)current_esp;
        if ((r->cs & 3) == 3 && signals_ready(current_pid)) signals_deliver(current_pid, r);
    }

    // A yield on another processor that finds nobody else: it goes back to
    // the same code in the kernel, which is probably waiting for something
    // (a pipe, a child, the disk...). The lock is let go for a moment, or
    // the first processor, which may be the one to bring it, could never
    // come in.
    // (current_esp is a global of whoever holds the lock: kept aside)
    if (yield && me != 0 && next == leaving && cpus_up > 1) {
        uint32_t keep = current_esp;
        k_drop();
        for (int n = 0; n < 2000 && !klock; n++) { cpu_service(c); asm volatile("pause"); }
        k_take();
        current_esp = keep;
        if (process_dead(current_pid)) schedule_switch(0);
    }
}

// The entries of the timer, the yield, the APIC timer and the IPI: the
// registers onto the interrupted stack (regs_t), then the C function, which
// returns the stack to go on with (another process's, after a switch)
#define SWITCH_STUB(name, fn) \
    __attribute__((naked)) void name() { \
        asm volatile("pushal \n push %ds \n push %es \n push %fs \n push %gs \n" \
                     "push %esp \n call " #fn " \n mov %eax, %esp \n" \
                     "pop %gs \n pop %fs \n pop %es \n pop %ds \n popal \n iret"); \
    }
SWITCH_STUB(isr32_timer, timer_entry)
SWITCH_STUB(isr129_yield, yield_entry)
SWITCH_STUB(isr_ap_timer, ap_timer_entry)
SWITCH_STUB(isr_ipi, ipi_entry)

// ============================================================================
// IL ROBOTTINO COME PERMESSO DI ACCESSO ALL'INTELLIGENZA ARTIFICIALE
// Un'applicazione puo' interrogare l'IA solo se l'utente le ha portato il
// robottino sul vassoio della sua barra del titolo: il permesso e' un gesto
// fisico, non una casella da spuntare. Il controllo sta QUI e non nell'app,
// altrimenti un programma scritto male, o in malafede, potrebbe saltarlo.
// Il robottino e' uno solo, quindi c'e' una sola richiesta per volta.
//
// La richiesta e' una POST /api/chat a Ollama, con "stream": true. La risposta
// arriva come una sequenza di righe JSON, ciascuna con un pezzetto di testo:
// li estraiamo e li scriviamo nell'area dell'app man mano che arrivano, cosi'
// il testo compare parola per parola invece che tutto insieme alla fine.
// Niente di tutto questo blocca il sistema: si avanza un po' per fotogramma.
// ============================================================================
#define ROBOT_ASSENTE 0    // il robottino non e' su questa finestra
#define ROBOT_PRONTO  1    // presente e libero
#define ROBOT_PENSA   2    // richiesta in corso
#define ROBOT_ERRORE  3

#define ROBOT_MODEL  "qwen3.5:2b"    // il modello installato in Ollama
#define ROBOT_PORT   11434

#define ROBOT_PROMPT_MAX 1024
#define ROBOT_REQ_MAX    3072
#define ROBOT_CONN_TO    500     // 5 s per aprire la connessione
#define ROBOT_IDLE_TO    18000   // 3 minuti senza un byte: il modello ci mette
                                 // molto solo la prima volta, quando lo carica

// Stati della connessione TCP, ripetuti identici a come sono definiti piu'
// avanti: il C lo consente, e ci permette di tenere il robottino qui sopra.
#define TCP_CHIUSA   0
#define TCP_ATTESA   1
#define TCP_APERTA   2
#define TCP_FINITA   3
#define TCP_ERRORE   4

// Funzioni della pila di rete, definite piu' avanti nel file
int  tcp_connect(const uint8_t* ip, uint16_t port);
int  tcp_send(const char* data, int len);
int  tcp_state(void);
int  tcp_rx_size(void);
const char* tcp_rx_data(void);
void tcp_rx_consume(int n);
void net_poll(void);
static const uint8_t net_gw_ip[4];

static int robot_state = ROBOT_PRONTO;
static int robot_pid   = 0;    // l'app che ha la richiesta in corso
static int robot_area  = 1;    // area di testo in cui scrivere la risposta
static int robot_phase = 0;    // 1 = connessione, 2 = risposta in arrivo
static int robot_parsed = 0;   // byte del flusso gia' esaminati
static int robot_first_line = 1;
static char robot_prompt[ROBOT_PROMPT_MAX + 1];
static char robot_req[ROBOT_REQ_MAX];
static int  robot_req_len = 0;
static uint32_t robot_t0 = 0;      // inizio della connessione
static uint32_t robot_last = 0;    // ultimo byte ricevuto

// ----------------------------------------------------------------------------
// La mascotte vive nel desktop: e' lui a dire su quale app si trova (syscall
// 41), e il permesso si controlla sul pid. La risposta si mette da parte qui,
// l'app riceve un messaggio ROBOT_TEXT e la ritira con la syscall 42, poi la
// accoda nella sua area di testo.
// ----------------------------------------------------------------------------
#define ROBOT_TEXT  108          // kernel -> app: c'e' testo da ritirare; data[1] = area
#define ROBOT_STATE 109          // kernel -> app: la richiesta e' finita
static int robot_host_pid = 0;   // l'app che ha la mascotte, per il desktop come app
static char robot_out[4096];     // risposta in attesa di essere ritirata
static int  robot_out_len = 0;
static int  robot_out_pid = 0;   // di chi e': la richiesta puo' finire prima del ritiro

// Il permesso: il robottino deve abitare proprio su questa app
// (since 04-12-2026 there can be many robots, each on an app: the desktop
// marks each host with syscall 85; 41 still names a single one)
static int robot_permesso(int pid) {
    if (pid <= 0) return 0;
    if (robot_host_pid == pid) return 1;
    return pid < proc_n && PROC(pid).active && PROC(pid).robot_ok;
}

// Il pid dell'app che ha fatto la richiesta in corso, 0 se nessuna
static int robot_app_pid(void) {
    int pid = robot_pid;
    return (pid > 0 && pid < proc_n && PROC(pid).active) ? pid : 0;
}

// Sveglia l'applicazione che aspetta: serve quando la richiesta finisce,
// perche' la scritta "Thinking..." la disegna lei e va aggiornata. Col
// L'app dorme aspettando un messaggio: le se ne manda uno.
static void robot_wake_app(void) {
    int pid = robot_app_pid();
    if (!pid) return;
    msg_t m;
    m.type = ROBOT_STATE;
    msg_send(0, pid, &m);
}

// Un pezzo di risposta: da parte per l'app, che lo ritira con la syscall 42
static void robot_emit(const char* s) {
    int pid = robot_app_pid();
    if (!pid) return;
    if (robot_out_pid != pid) robot_out_len = 0;   // avanzi di un'altra app
    robot_out_pid = pid;
    int was_empty = (robot_out_len == 0);
    for (int i = 0; s[i] && robot_out_len < (int)sizeof(robot_out) - 1; i++)
        robot_out[robot_out_len++] = s[i];
    robot_out[robot_out_len] = '\0';
    // Un solo avviso finche' l'app non ritira: la sua casella non si riempie
    if (was_empty) {
        msg_t m;
        m.type = ROBOT_TEXT;
        m.data[1] = (uint32_t)robot_area;
        msg_send(0, pid, &m);
    }
}

static void robot_reset(void) {
    robot_wake_app();
    robot_state = ROBOT_PRONTO;
    robot_pid = 0;
    robot_phase = 0;
    robot_parsed = 0;
    robot_first_line = 1;
}

// Compone la richiesta HTTP con dentro il JSON. Il testo dell'utente va
// protetto: virgolette e barre rovesciate hanno un significato nel JSON, e
// lasciarle passare tali e quali romperebbe il messaggio.
static void robot_build_request(const char* prompt) {
    static char body[ROBOT_REQ_MAX];   // fuori dallo stack del kernel, che e' di 4 KB
    int b = 0;

    const char* p1 = "{\"model\":\"" ROBOT_MODEL "\",\"stream\":true,"
                     "\"messages\":[{\"role\":\"user\",\"content\":\"";
    const char* p2 = "\"}]}";
    for (int i = 0; p1[i]; i++) body[b++] = p1[i];

    for (int i = 0; prompt[i] && b < ROBOT_REQ_MAX - 16; i++) {
        unsigned char c = (unsigned char)prompt[i];
        if      (c == '"')  { body[b++] = '\\'; body[b++] = '"';  }
        else if (c == '\\') { body[b++] = '\\'; body[b++] = '\\'; }
        else if (c == '\n') { body[b++] = '\\'; body[b++] = 'n';  }
        else if (c == '\t') { body[b++] = '\\'; body[b++] = 't';  }
        else if (c >= 32 && c < 127) body[b++] = (char)c;
        else if (c >= 0xA0) b += latin9_to_utf8(c, body + b);   // Latin-9 -> UTF-8, as JSON wants
        else body[b++] = ' ';              // caratteri di controllo: uno spazio
    }
    for (int i = 0; p2[i]; i++) body[b++] = p2[i];
    body[b] = '\0';

    // Intestazione, con la lunghezza del corpo contata davvero
    char num[12];
    int nl = 0, v = b;
    do { num[nl++] = (char)('0' + v % 10); v /= 10; } while (v);

    const char* h1 = "POST /api/chat HTTP/1.1\r\nHost: 10.0.2.2:11434\r\n"
                     "Content-Type: application/json\r\nContent-Length: ";
    const char* h2 = "\r\nConnection: close\r\n\r\n";

    int r = 0;
    for (int i = 0; h1[i]; i++) robot_req[r++] = h1[i];
    while (nl) robot_req[r++] = num[--nl];
    for (int i = 0; h2[i]; i++) robot_req[r++] = h2[i];
    for (int i = 0; i < b; i++) robot_req[r++] = body[i];
    robot_req_len = r;
}

// Estrae il testo da una riga JSON di Ollama e lo scrive nell'area.
// Cerchiamo direttamente il campo "content": le righe delle intestazioni HTTP
// e quelle con la lunghezza dei blocchi non lo contengono, quindi passano oltre
// da sole senza bisogno di interpretare tutto il protocollo.
static int robot_line(const char* s, int len) {
    static const char key[] = "\"content\":\"";
    int done = 0;

    for (int i = 0; i + 11 <= len; i++) {
        int m = 1;
        for (int k = 0; k < 11; k++) if (s[i + k] != key[k]) { m = 0; break; }
        if (!m) continue;

        int j = i + 11;
        char out[256];
        int o = 0;
        while (j < len && s[j] != '"') {
            char c = s[j];
            if (c == '\\' && j + 1 < len) {
                j++;
                char e = s[j];
                if      (e == 'n') c = '\n';
                else if (e == 't') c = ' ';
                else if (e == 'r') { j++; continue; }
                else if (e == 'u' && j + 4 < len) {
                    // \uXXXX: written again in UTF-8; the app's library
                    // converts it to Latin-9 with everything else
                    uint32_t cp = 0;
                    for (int h = 1; h <= 4; h++) {
                        char x = s[j + h];
                        cp = cp * 16 + (uint32_t)((x >= '0' && x <= '9') ? x - '0' : (x | 32) - 'a' + 10);
                    }
                    j += 5;
                    if (cp >= 0xD800 && cp <= 0xDFFF) continue;     // meta' di un'emoji
                    if (cp < 0x80) {
                        if (o < 250) out[o++] = (char)cp;
                    } else if (cp < 0x800) {
                        if (o < 249) { out[o++] = (char)(0xC0 | (cp >> 6));
                                       out[o++] = (char)(0x80 | (cp & 0x3F)); }
                    } else if (o < 248) {
                        out[o++] = (char)(0xE0 | (cp >> 12));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                    continue;
                }
                else c = e;                    // virgolette, barre, eccetera
            }
            if (o < 250) out[o++] = c;
            j++;
        }
        out[o] = '\0';
        if (o > 0) robot_emit(out);
        i = j;
    }

    // "done":true chiude la risposta
    for (int i = 0; i + 11 <= len; i++) {
        static const char dk[] = "\"done\":true";
        int m = 1;
        for (int k = 0; k < 11; k++) if (s[i + k] != dk[k]) { m = 0; break; }
        if (m) { done = 1; break; }
    }
    return done;
}

// Esamina i byte arrivati, una riga completa per volta: una riga a meta'
// resta in attesa del resto.
static int robot_consume(void) {
    int n = tcp_rx_size();
    const char* d = tcp_rx_data();
    int done = 0;

    while (robot_parsed < n) {
        int e = robot_parsed;
        while (e < n && d[e] != '\n') e++;
        if (e >= n) break;                       // riga incompleta

        int len = e - robot_parsed;
        if (len > 0 && d[robot_parsed + len - 1] == '\r') len--;

        if (robot_first_line) {
            robot_first_line = 0;
            // La prima riga e' l'esito HTTP: se non e' 200, lo mostriamo
            int ok = 0;
            for (int i = 0; i + 3 <= len; i++)
                if (d[robot_parsed + i] == '2' && d[robot_parsed + i + 1] == '0' &&
                    d[robot_parsed + i + 2] == '0') { ok = 1; break; }
            if (!ok) {
                robot_emit("[Ollama answered: ");
                char tmp[128];
                int t = 0;
                for (int i = 0; i < len && t < 120; i++) tmp[t++] = d[robot_parsed + i];
                tmp[t] = '\0';
                robot_emit(tmp);
                robot_emit("]");
                done = 1;
            }
        } else if (len > 0) {
            if (robot_line(&d[robot_parsed], len)) done = 1;
        }

        robot_parsed = e + 1;
        if (done) break;
    }

    // Quello che abbiamo letto si butta: cosi' il buffer non si riempie mai
    if (robot_parsed > 0) {
        tcp_rx_consume(robot_parsed);
        robot_parsed = 0;
    }
    if (n > 0) robot_last = system_ticks;
    return done;
}

// Fa avanzare la richiesta. Viene richiamata quando l'app chiede lo stato,
// cioe' a ogni suo fotogramma: nessuna attesa bloccante.
static void robot_tick(void) {
    if (robot_state != ROBOT_PENSA) return;

    // Il permesso decade se il robottino lascia l'app a meta' strada
    if (!robot_permesso(robot_pid)) {
        robot_emit("\n[The robot left: request stopped]");
        robot_reset();
        return;
    }

    net_poll();      // fa girare la pila di rete

    if (robot_phase == 1) {
        int st = tcp_state();
        if (st == TCP_APERTA) {
            tcp_send(robot_req, robot_req_len);
            robot_phase = 2;
            robot_last = system_ticks;
        } else if (st == TCP_ERRORE || system_ticks - robot_t0 > ROBOT_CONN_TO) {
            robot_emit("[No answer from Ollama: is it running on the Mac?]");
            robot_reset();
        }
        return;
    }

    if (robot_phase == 2) {
        int done = robot_consume();
        int st = tcp_state();

        if (done || st == TCP_FINITA) {
            robot_reset();
        } else if (st == TCP_ERRORE) {
            robot_emit("\n[Connection lost]");
            robot_reset();
        } else if (system_ticks - robot_last > ROBOT_IDLE_TO) {
            robot_emit("\n[Timed out]");
            robot_reset();
        }
    }
}

// --- IL VERO GESTORE DELLE SYSCALL ---
// Adesso riceve i parametri direttamente da Assembly
// Richiesta della syscall 27 (stessa forma di file_part_t in antem_libc/stdio.h)
typedef struct {
    const char* path;
    uint8_t* buf;
    uint32_t offset;   // da dove leggere
    uint32_t len;      // quanti byte al massimo
    uint32_t got;      // risposta: quanti byte letti
    uint32_t size;     // risposta: grandezza del file
    int ok;            // risposta: 0 se il file non c'e' o e' rovinato
} file_part_t;

// Definite piu' sotto, con il menu principale del kernel
static void system_shutdown(void);


// ============================================================================
// COMANDI DI SISTEMA PER IL TERMINALE
// I comandi del terminale sono programmi; quelli che guardano dentro il
// kernel gli chiedono i dati. Due strade:
//   - dati grezzi (sys_info, proc_list): il comando li formatta da se'
//   - kcmd: "esegui questa funzione del kernel e dammi cio' che stampa".
//     La esegue il ciclo principale, non la syscall: ping, http e arping
//     aspettano la risposta guardando l'orologio, che dentro una syscall e'
//     fermo, e la scheda di rete la deve toccare un solo ciclo.
// ============================================================================
void net_report(void);
void net_arping(void);
void net_http_test(void);
void net_ping(void);

// Richiesta della syscall 60 (stessa forma di kcmd_req_t in antem_libc)
typedef struct {
    const char* name;    // "pci", "net", "ping", "arping", "http", "insmod"
    const char* arg;     // l'argomento (insmod: il percorso del driver)
    char* buf;           // l'uscita
    int max;
    int len;             // risposta: byte scritti, -1 comando sconosciuto
} kcmd_req_t;

static volatile int kcmd_pid = 0;      // chi ha chiesto (0 = nessuno)
static volatile int kcmd_done = 0;
static char kcmd_name[16];
static char kcmd_arg[128];

static int kname_is(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

// Il ciclo principale esegue il comando in attesa, con print_term catturata
static void kcmd_service(void) {
    if (!kcmd_pid || kcmd_done) return;
    if (!PROC(kcmd_pid).active) { kcmd_pid = 0; return; }   // non c'e' piu' nessuno da servire
    kcmd_len = 0;
    kcmd_out[0] = '\0';
    kcmd_capture = 1;
    if      (kname_is(kcmd_name, "pci"))    pci_scan();
    else if (kname_is(kcmd_name, "net"))    net_report();
    else if (kname_is(kcmd_name, "ping"))   net_ping();
    else if (kname_is(kcmd_name, "arping")) net_arping();
    else if (kname_is(kcmd_name, "http"))   net_http_test();
    else if (kname_is(kcmd_name, "insmod")) {
        int res = load_driver(kcmd_arg);
        // Gli stessi messaggi del vecchio comando del terminale del kernel
        if (res == 0)       print_term("Module run and unloaded from RAM.");
        else if (res == 1)  print_term("Module loaded.");
        else if (res == -1) print_term("ERROR: .drv module not found on disk.");
        else if (res == -3) print_term("ERROR: not enough kernel memory.");
        else                print_term("ERROR: the driver failed to initialize.");
    }
    kcmd_capture = 0;
    kcmd_done = 1;
    if (PROC(kcmd_pid).active && PROC(kcmd_pid).waiting_for_input == 2)
        PROC(kcmd_pid).waiting_for_input = 0;
}

// Libero anche se chi lo occupava non c'e' piu' (ucciso mentre aspettava)
static int kcmd_free(int pid) { (void)pid; return kcmd_pid == 0 || !PROC(kcmd_pid).active; }
static int kcmd_mine(int pid) { return kcmd_pid == pid && kcmd_done; }

// La syscall 60: aspetta il proprio turno, consegna la richiesta al ciclo
// principale, aspetta che l'abbia eseguita e copia l'uscita
static void sys_kcmd(kcmd_req_t* r) {
    static const char* noti[] = { "pci", "net", "ping", "arping", "http", "insmod", 0 };
    int ok = 0;
    for (int i = 0; noti[i]; i++) if (kname_is(r->name, noti[i])) ok = 1;
    if (!ok) { r->len = -1; return; }
    wait_until(kcmd_free, ATTESA_SEMPRE);
    int k = 0;
    while (r->name[k] && k < 15) { kcmd_name[k] = r->name[k]; k++; }
    kcmd_name[k] = '\0';
    kcmd_arg[0] = '\0';
    if (r->arg) abs_path(r->arg, kcmd_arg);
    kcmd_done = 0;
    kcmd_pid = current_pid;
    wait_until(kcmd_mine, ATTESA_SEMPRE);
    int n = 0;
    while (n < kcmd_len && n < r->max - 1) { r->buf[n] = kcmd_out[n]; n++; }
    if (r->max > 0) r->buf[n] = '\0';
    r->len = n;
    kcmd_pid = 0;
}

// Risposta della syscall 57 (stessa forma di sys_info_t in antem_libc)
typedef struct {
    uint32_t heap_used, heap_free;       // heap del kernel, in byte
    uint32_t frames_used, frames_free;   // pagine fisiche da 4 KB
    uint32_t fs_inodes, fs_blocks;       // il file system (ext2)
    uint32_t fs_block_size;
    uint32_t uptime_ticks;               // ticks since boot (100 a second)
    uint32_t fs_free_blocks, fs_free_inodes;
    uint32_t kernel_ticks, idle_ticks;   // the kernel's main loop: running, and of those asleep
    uint32_t cpus_found, cpus_online;    // processors: in the computer, and started (smp.c)
    uint32_t cpus_idle_ticks;            // the other processors' ticks in their idle loops
    uint32_t cpus_ticks;                 // and all their ticks
    uint32_t lock_wait_kc;               // all processors' waits for the kernel lock (1024 cycles)
    uint32_t tsc_kc_tick;                // 1024s of cycles in a tick (0: not measured)
} sys_info_t;

static void sys_info(sys_info_t* o) {
    o->heap_used = o->heap_free = 0;
    for (mem_block_t* c = heap_head; c; c = c->next) {
        if (c->is_free) o->heap_free += c->size; else o->heap_used += c->size;
    }
    o->frames_used = o->frames_free = 0;
    for (uint32_t f = 0; f < pfa_max_frames; f++) {
        if (pfa_bitmap[f / 32] & (1u << (f % 32))) o->frames_used++; else o->frames_free++;
    }
    // Buchi e moduli non sono memoria usata dalle app: non si contano
    o->frames_used -= (o->frames_used >= pfa_riservati) ? pfa_riservati : o->frames_used;
    // The root volume's counters, which ext2.c keeps right
    ext2_superblock_t* sb = &ext2_root.sb;
    int m = ext2_root.mounted;
    o->fs_inodes = m ? sb->s_inodes_count : 0;
    o->fs_blocks = m ? sb->s_blocks_count : 0;
    o->fs_block_size = m ? ext2_root.bsize : 1024;
    o->fs_free_blocks = m ? sb->s_free_blocks_count : 0;
    o->fs_free_inodes = m ? sb->s_free_inodes_count : 0;
    o->uptime_ticks = system_ticks;
    o->kernel_ticks = PROC(0).cpu_ticks;
    o->idle_ticks = idle_ticks;
    o->cpus_found = (uint32_t)smp_found();
    o->cpus_online = (uint32_t)smp_online();
    o->cpus_idle_ticks = 0;
    o->cpus_ticks = 0;
    o->lock_wait_kc = 0;
    for (int c = 0; c < CPU_MAX; c++) o->lock_wait_kc += cpus_k[c].wait_kc;
    o->tsc_kc_tick = smp_tsc_kc_tick();
    for (int c = 1; c < CPU_MAX; c++) {
        o->cpus_idle_ticks += cpus_k[c].idle_ticks;
        o->cpus_ticks += cpus_k[c].ticks;
    }
}

// Una voce della syscall 58 (stessa forma di proc_info_t in antem_libc)
typedef struct {
    int pid, parent;
    int state;           // 0 ready, 1 waiting (input, pipe, message), 2 ended (zombie), 3 stopped
    char name[24];
    uint32_t cpu_ticks;  // timer ticks spent running (100 a second)
} proc_info_t;

static int proc_list(proc_info_t* out, int max) {
    int n = 0;
    for (int p = 1; p < proc_n && n < max; p++) {
        if (!PROC(p).active && !PROC(p).zombie) continue;
        out[n].pid = p;
        out[n].parent = PROC(p).parent_pid;
        out[n].state = PROC(p).zombie ? 2 : PROC(p).stopped ? 3 :
                       (PROC(p).waiting_for_input ? 1 : 0);
        for (int k = 0; k < 24; k++) out[n].name[k] = PROC(p).name[k];
        out[n].cpu_ticks = PROC(p).cpu_ticks;
        n++;
    }
    return n;
}

// Il tema corrente: lo leggono il desktop come app e le app all'avvio
static char current_theme[64] = "/system/themes/sea.json";

// Richiesta della syscall 34 (stessa forma di dir_req_t in antem_libc)
typedef struct {
    const char* path;
    char* names;       // max nomi, uno ogni stride byte
    int stride;
    int max;
    int count;         // risposta: quanti nomi, -1 se non e' una cartella
} dir_req_t;

// Richiesta della syscall 29 (stessa forma di input_req_t in antem_libc)
typedef struct {
    input_event_t* buf;
    int max;
    uint32_t timeout;  // battiti; 0 = non aspettare, ATTESA_SEMPRE = senza limite
    int count;         // risposta: eventi copiati, -1 se lo schermo non e' suo
} input_req_t;

// Richieste delle syscall 43 e 46/47 (stessa forma in antem_libc)
typedef struct {
    const char* path;
    const char* cmdline;
    int fd_in, fd_out, fd_err;   // -1: gli stessi del padre
    int pid;                     // risposta
} spawn_req_t;
typedef struct {
    int fd;
    char* buf;
    int n;
    int res;                     // risposta: byte letti/scritti, 0 fine, <0 errore
} io_req_t;

void syscall_handler(uint32_t sys_id, uint32_t arg1, uint32_t arg2, uint32_t arg3) {

    // SYSCALL 1: SCRIVERE UNA RIGA. Chi ha i flussi scrive sull'uscita
    // (antem_libc); senza flussi (un'app lanciata dal desktop) la riga
    // finisce nel registro del kernel.
    if (sys_id == 1) {
        print_term((const char*)arg1);
    }
    // SYSCALL 3: LEGGERE UNA RIGA senza flussi. Non c'e' piu' il
    // terminale del kernel da cui leggerla: la riga e' vuota.
    else if (sys_id == 3) {
        if (arg1 && arg2 > 0) ((char*)arg1)[0] = '\0';
    }
    else if (sys_id == 4) {
        PROC(current_pid).is_critical_io = 1; // ALZIAMO LO SCUDO
        // CODA DI ATTESA: Se il disco è bloccato (es. copia in corso), riaccendi
        // gli interrupt, aspetta un millisecondo e ritenta (Spinlock con Yield)
        while (vfs_lock == 1) {
            asm volatile("int $0x81");   // let the holder finish 
        }
        uint32_t file_size = arg3;
        vfs_lock = 1; // Chiudiamo a nostra volta il lucchetto

        // Passiamo il file_size alla funzione del file system
        char full[128];
        abs_path((const char*)arg1, full);       // relativo alla cartella corrente
        if (ext2_write_file(full, (const char*)arg2, file_size) == 1) {
            print_term("API: File saved to disk!");
        } else {
            print_term("API: ERROR! Could not save the file.");
        }
        vfs_lock = 0; // Apriamo il lucchetto
        PROC(current_pid).is_critical_io = 0; // ABBASSIAMO LO SCUDO
    }

    // ========================================================
    // SYSCALL 2, 5-9, 11, 14-22: IL VECCHIO DESKTOP DEL KERNEL (finestre,
    // elementi grafici, mouse e tasti delle finestre, terminale). Non c'e'
    // piu': le app disegnano nella loro superficie (antem_libc/gui_surface.c)
    // e i comandi usano i flussi. Un'app compilata con la libreria vecchia le
    // chiama ancora: si chiude, dicendo perche', invece di restare appesa ad
    // aspettare finestre che nessuno mostra.
    // ========================================================
    else if (sys_id == 2) {
        // clear senza flussi: non c'e' niente da pulire
    }
    else if ((sys_id >= 5 && sys_id <= 9) || sys_id == 11 || (sys_id >= 14 && sys_id <= 22)) {
        terminate_faulting_app("Old app (it uses the kernel desktop, which is gone): "
                               "it must be rebuilt with antem_libc. Terminated.");
    }


    // ========================================================
    // SYSCALL 25: OROLOGIO. Scrive in *arg1 i battiti dall'avvio
    // (100 al secondo): serve alle app per misurare il tempo.
    // ========================================================
    else if (sys_id == 25) {
        uint32_t* dest = (uint32_t*)arg1;
        if (dest) *dest = system_ticks;
    }

    // ========================================================
    // SYSCALL 26: ATTESA CON SCADENZA. Come la 6 (gui_yield), ma
    // l'app si risveglia comunque dopo arg1 battiti, anche se nessuno
    // tocca mouse o tastiera: serve per le animazioni.
    // ========================================================
    else if (sys_id == 26) {
        // La scadenza la controlla lo scheduler; qui si dorme come in gui_yield.
        // Un evento del mouse o della tastiera puo' svegliare l'app anche prima.
        uint32_t wake = system_ticks + (arg1 ? arg1 : 1);
        if (wake == 0) wake = 1;                  // 0 vorrebbe dire "nessuna scadenza"
        PROC(current_pid).wait_intr = 1;  // a signal ends the sleep
        if (!signals_ready(current_pid) && !PROC(current_pid).stop_pending) {
            PROC(current_pid).wake_tick = wake;
            PROC(current_pid).waiting_for_input = 2;
            asm volatile("sti");
            while (PROC(current_pid).waiting_for_input == 2) {
                asm volatile("int $0x81");           // someone else runs at once
            }
            asm volatile("cli");
        }
        PROC(current_pid).wait_intr = 0;
        PROC(current_pid).wake_tick = 0;
    }

    // ========================================================
    // SYSCALL 27: LETTURA DI UN PEZZO DI FILE. La syscall 10 legge
    // un file intero ma al massimo 300 KB, perche' non sa quanto e'
    // grande il buffer dell'app. Questa legge req->len byte da
    // req->offset: i file grandi (immagini, sfondi) si leggono a pezzi.
    // ========================================================
    else if (sys_id == 27) {
        file_part_t* req = (file_part_t*)arg1;
        PROC(current_pid).is_critical_io = 1; // ALZIAMO LO SCUDO
        while (vfs_lock == 1) {
            asm volatile("int $0x81");   // let the holder finish
        }
        vfs_lock = 1;
        req->got = 0;
        req->size = 0;
        char full[128];
        abs_path(req->path, full);               // relativo alla cartella corrente
        req->ok = ext2_read_file(full, NULL, 0, &req->size) &&
                  ext2_read_range(full, req->offset, req->buf, req->len, &req->got);
        vfs_lock = 0;
        PROC(current_pid).is_critical_io = 0; // ABBASSIAMO LO SCUDO
    }

    // ========================================================
    // SYSCALL 28: PRENDERE LO SCHERMO. Il framebuffer compare nella
    // memoria dell'app a USER_DEV_BASE; in *arg2 il risultato (0 = fatto).
    // arg3: 0 per un desktop, 1 per la console (display_take_console).
    // ========================================================
    else if (sys_id == 28) {
        int* res = (int*)arg2;
        int r = (current_pid > 0) ? display_take(current_pid, (display_info_t*)arg1, arg3 == 0) : -1;
        if (res) *res = r;
    }

    // ========================================================
    // SYSCALL 29: EVENTI GREZZI. Solo per chi ha lo schermo: copia in
    // req->buf fino a req->max eventi, aspettando al piu' req->timeout
    // battiti che ne arrivi almeno uno (ATTESA_SEMPRE = senza limite).
    // ========================================================
    else if (sys_id == 29) {
        input_req_t* req = (input_req_t*)arg1;
        req->count = 0;
        if (current_pid > 0 && current_pid == display_owner_pid) {
            PROC(current_pid).wait_intr = 1;
            wait_until(input_pronto, req->timeout);
            PROC(current_pid).wait_intr = 0;
            // Mentre dormiva lo schermo puo' essere passato al desktop: gli
            // eventi ora sono suoi
            if (current_pid != display_owner_pid) req->count = -1;
            else while (req->count < req->max && input_tail != input_head) {
                req->buf[req->count++] = input_queue[input_tail];
                input_tail = (input_tail + 1) % INPUT_QUEUE;
            }
        } else {
            req->count = -1;
        }
    }

    // ========================================================
    // SYSCALL 30: MANDARE UN MESSAGGIO a un processo (arg1 = pid,
    // arg2 = il messaggio). In *arg3: 0 consegnato, -1 destinatario
    // inesistente, -2 casella piena.
    // ========================================================
    else if (sys_id == 30) {
        int r = msg_send(current_pid, (int)arg1, (const msg_t*)arg2);
        if (arg3) *(int*)arg3 = r;
    }

    // ========================================================
    // SYSCALL 31: RICEVERE UN MESSAGGIO. Aspetta al piu' arg2 battiti;
    // in *arg3 1 se in arg1 c'e' un messaggio, 0 se non e' arrivato.
    // ========================================================
    else if (sys_id == 31) {
        int got = 0;
        if (current_pid > 0) {
            PROC(current_pid).wait_intr = 1;   // a signal cuts the wait short
            wait_until(mailbox_pronta, arg2);
            PROC(current_pid).wait_intr = 0;
            if (mailbox_pronta(current_pid)) {
                *(msg_t*)arg1 = PROC(current_pid).mailbox[PROC(current_pid).mb_tail];
                PROC(current_pid).mb_tail = (PROC(current_pid).mb_tail + 1) % MAILBOX_SIZE;
                got = 1;
            }
        }
        if (arg3) *(int*)arg3 = got;
    }

    // ========================================================
    // SYSCALL 33: DATA E ORA dall'orologio della scheda madre, in
    // *arg1 (stessa forma di rtc_time_t in antem_libc)
    // ========================================================
    else if (sys_id == 33) {
        int* t = (int*)arg1;
        if (t) {
            read_rtc();
            t[0] = rtc_second; t[1] = rtc_minute; t[2] = rtc_hour;
            t[3] = rtc_day;    t[4] = rtc_month;  t[5] = rtc_year;
        }
    }

    // ========================================================
    // SYSCALL 34: ELENCO DI UNA CARTELLA (vedi ext2_list_dir)
    // ========================================================
    else if (sys_id == 34) {
        dir_req_t* req = (dir_req_t*)arg1;
        PROC(current_pid).is_critical_io = 1;
        while (vfs_lock == 1) {
            asm volatile("int $0x81");   // let the holder finish
        }
        vfs_lock = 1;
        char full[128];
        abs_path(req->path, full);               // relativo alla cartella corrente
        req->count = (req->stride > 1 && req->max > 0)
                   ? ext2_list_dir(full, req->names, req->stride, req->max) : -1;
        vfs_lock = 0;
        PROC(current_pid).is_critical_io = 0;
    }

    // ========================================================
    // SYSCALL 35: AVVIARE UN'APP (arg1 = percorso del .edxi), come dal
    // menu principale. In *arg2 il pid, -1 se non e' partita. arg3, se c'e',
    // e' la riga di comando (argv): il desktop apre cosi' le app da terminale
    // dentro un terminale ("terminal /apps/app.edxi"). Diversamente da
    // spawn, l'app non ha un padre: nessuno deve raccoglierla.
    // ========================================================
    else if (sys_id == 35) {
        char full[128];
        abs_path((const char*)arg1, full);       // relativo alla cartella corrente
        int pid = spawn_edxi(full);
        if (pid >= 0 && arg3) spawn_put_args(pid, (const char*)arg3);
        spawn_ready(pid);
        if (arg2) *(int*)arg2 = pid;
    }

    // ========================================================
    // SYSCALL 36: SPEGNIMENTO (il pulsante Exit del menu). Non torna.
    // ========================================================
    else if (sys_id == 36) {
        system_shutdown();
    }

    // ========================================================
    // SYSCALL 37: CREARE UNA SUPERFICIE di arg2 byte (intestazione
    // compresa; 0 = grande come uno schermo 1024x768). In *arg1 il suo
    // numero (-1 se non si puo'), in *arg3 (se non e' 0) il suo indirizzo.
    // ========================================================
    else if (sys_id == 37) {
        int id = (current_pid > 0) ? surface_create(current_pid, arg2) : -1;
        if (arg1) *(int*)arg1 = id;
        if (arg3) *(uint32_t*)arg3 = (id >= 0) ? SURF(id).va : 0;
    }

    // ========================================================
    // SYSCALL 38: CHIUDERE UNA PROPRIA SUPERFICIE (arg1 = numero)
    // ========================================================
    else if (sys_id == 38) {
        int id = (int)arg1;
        if (surf_valid(id) && SURF(id).owner == current_pid)
            surface_destroy(id);
    }

    // ========================================================
    // SYSCALL 82: A NEW SIZE FOR ONE'S OWN SURFACE (arg1 = its number,
    // arg2 = the bytes it needs, header included). In *arg3 its address,
    // maybe new (0: it could not, the old one stays).
    // ========================================================
    else if (sys_id == 82) {
        int id = (int)arg1;
        uint32_t va = 0;
        if (surf_valid(id) && SURF(id).owner == current_pid && arg2 <= USER_SURF_END - USER_SURF_BASE)
            va = surface_resize(id, arg2);
        if (arg3) *(uint32_t*)arg3 = va;
    }

    // ========================================================
    // SYSCALL 83: WHERE A SURFACE IS (arg1 = its number): in *arg2 its
    // address, in *arg3 its size in bytes (0 and 0 if it is not there).
    // For its app and for the desktop.
    // ========================================================
    else if (sys_id == 84) {
        // SYSCALL 84: THE APP'S OWN MEMORY MAP. arg1 = 4 numbers: where its
        // heap ends, its command line, its stack's top, its space's end
        // (they follow the space's size, decided at boot)
        if (arg1) {
            uint32_t* o = (uint32_t*)arg1;
            o[0] = USER_DEV_BASE; o[1] = USER_ARGS; o[2] = USER_STACK_TOP; o[3] = USER_BASE + USER_SIZE;
        }
    }
    else if (sys_id == 83) {
        int id = (int)arg1;
        int ok = surf_valid(id) && (SURF(id).owner == current_pid || current_pid == display_owner_pid);
        if (arg2) *(uint32_t*)arg2 = ok ? SURF(id).va : 0;
        if (arg3) *(uint32_t*)arg3 = ok ? SURF(id).npages * 4096 : 0;
    }

    // ========================================================
    // SYSCALL 39: CHI E' IL DESKTOP. In *arg1 il pid del desktop, 0 se lo
    // schermo non e' di nessuno (l'avvio), -1 se e' della console.
    // ========================================================
    else if (sys_id == 39) {
        // -1: lo schermo e' della console, non c'e' nessun desktop
        if (arg1) *(int*)arg1 = display_is_desktop ? display_owner_pid
                                                   : (display_owner_pid > 0 ? -1 : 0);
    }

    // ========================================================
    // SYSCALL 40: IL TITOLO DELLA PROPRIA FINESTRA: il nome del file
    // (es. "calculator.edxi"), in arg1, al massimo arg2 byte. Serve all'app
    // che disegna nella sua superficie per intitolarla col suo nome.
    // ========================================================
    else if (sys_id == 40) {
        char* dst = (char*)arg1;
        int max = (int)arg2, k = 0;
        if (dst && max > 0) {
            const char* n = (current_pid > 0) ? PROC(current_pid).name : "";
            const char* est = ".edxi";
            for (int i = 0; n[i] && k < max - 1; i++) dst[k++] = n[i];
            for (int i = 0; est[i] && k < max - 1; i++) dst[k++] = est[i];
            dst[k] = '\0';
        }
    }

    // ========================================================
    // SYSCALL 41: LA MASCOTTE E' SULL'APP arg1 (0 = a casa). Solo il
    // desktop come app puo' dirlo: e' lui a disegnarla e a spostarla.
    // ========================================================
    else if (sys_id == 41) {
        if (current_pid > 0 && current_pid == display_owner_pid)
            robot_host_pid = (int)arg1;
    }

    // ========================================================
    // SYSCALL 85 (04-12-2026): a robot is on app arg1's tray (arg2 = 1) or
    // left it (0). Only the desktop (whoever has the screen) says so. Many
    // apps may have one at the same time: one robot each.
    // ========================================================
    else if (sys_id == 85) {
        int pid = (int)arg1;
        if (current_pid > 0 && current_pid == display_owner_pid && pid > 0 && pid < proc_n)
            PROC(pid).robot_ok = arg2 ? 1 : 0;
    }

    // ========================================================
    // SYSCALL 42: RITIRARE LA RISPOSTA DEL ROBOTTINO (desktop come app):
    // copia in arg1 al massimo arg2 byte; in *arg3 quanti. Solo l'app
    // che ha fatto la richiesta.
    // ========================================================
    else if (sys_id == 42) {
        char* dst = (char*)arg1;
        int max = (int)arg2, n = 0;
        if (dst && max > 0 && current_pid > 0 && current_pid == robot_out_pid) {
            while (n < robot_out_len && n < max - 1) { dst[n] = robot_out[n]; n++; }
            dst[n] = '\0';
            // Quello che non e' entrato resta per il prossimo ritiro
            for (int i = n; i < robot_out_len; i++) robot_out[i - n] = robot_out[i];
            robot_out_len -= n;
        }
        if (arg3) *(int*)arg3 = n;
    }

    // ========================================================
    // SYSCALL 43-50: FLUSSI, TUBI E PROCESSI (vedi la sezione omonima)
    // 43 spawn, 44 wait, 45 pipe, 46 read, 47 write, 48 close,
    // 49 chdir, 50 getcwd, 51 fd_poll. Il risultato va in *arg3 (o nel
    // campo res).
    // ========================================================
    else if (sys_id == 43) {
        spawn_req_t* r = (spawn_req_t*)arg1;
        r->pid = (current_pid > 0) ? sys_spawn(r->path, r->cmdline, r->fd_in, r->fd_out, r->fd_err) : -1;
    }
    else if (sys_id == 44) {
        int res = (current_pid > 0) ? sys_wait((int)arg1, (int*)arg2) : -1;
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 45) {
        int res = (current_pid > 0) ? sys_pipe((int*)arg1) : -1;
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 46 || sys_id == 47) {
        io_req_t* r = (io_req_t*)arg1;
        r->res = (sys_id == 46) ? sys_read(r->fd, r->buf, r->n) : sys_write(r->fd, r->buf, r->n);
    }
    // ========================================================
    // SYSCALL 52-56: I FILE PER IL TERMINALE. 52 open (arg2: 0 lettura,
    // 1 scrittura, 2 in coda), 53 stat (in arg2: tipo e grandezza),
    // 54 unlink, 55 mkdir, 56 rmdir (arg2 = 1: con tutto il contenuto).
    // Risultato in *arg3: 0 (o il descrittore) se riesce, -1 se no.
    // ========================================================
    else if (sys_id == 52) {
        int res = (current_pid > 0 && arg1) ? sys_open((const char*)arg1, (int)arg2) : -1;
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id >= 53 && sys_id <= 56) {
        int res = -1;
        if (current_pid > 0 && arg1) {
            char full[128];
            abs_path((const char*)arg1, full);
            int t = -1; uint32_t sz = 0;
            vfs_acquire();
            // stat follows symbolic links; unlink, mkdir and rmdir look at
            // the name itself (a link to a directory is unlinked, not removed)
            int esiste = (sys_id == 53) ? (path_stat(full, &t, &sz) == 0)
                                        : (ext2_lstat(full, &t, &sz, 0) == 0);
            if (sys_id == 53) {
                if (esiste && arg2) { ((int*)arg2)[0] = t; ((int*)arg2)[1] = (int)sz; res = 0; }
            } else if (sys_id == 54) {
                if (esiste && t != 1) res = (ext2_delete_file(full) == 1) ? 0 : -1;
            } else if (sys_id == 55) {
                if (!esiste) res = (ext2_make_directory(full) == 1) ? 0 : -1;
            } else {
                // Come su Linux, rmdir vuole la cartella vuota; con arg2 = 1
                // (rm -r) si porta via tutto quello che contiene
                static char nomi[1][4];
                if (esiste && t == 1 && !(full[0] == '/' && full[1] == '\0') &&
                    (arg2 == 1 || ext2_list_dir(full, &nomi[0][0], 4, 1) == 0))
                    res = (ext2_remove_directory(full) == 1) ? 0 : -1;
            }
            vfs_release();
        }
        if (arg3) *(int*)arg3 = res;
    }
    // ========================================================
    // SYSCALL 57-61: SISTEMA PER IL TERMINALE (vedi COMANDI DI SISTEMA)
    // 57 sys_info, 58 proc_list, 59 kill, 60 kcmd, 61 tema corrente
    // ========================================================
    else if (sys_id == 57) {
        if (arg1) sys_info((sys_info_t*)arg1);
    }
    else if (sys_id == 58) {
        int n = arg1 ? proc_list((proc_info_t*)arg1, (int)arg2) : 0;
        if (arg3) *(int*)arg3 = n;
    }
    else if (sys_id == 59) {
        int pid = (int)arg1, res = -1;
        if (pid > 0 && pid < proc_n && pid != current_pid && PROC(pid).active)
            res = send_signal(pid, SIGKILL);
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 60) {
        if (current_pid > 0 && arg1) sys_kcmd((kcmd_req_t*)arg1);
    }
    else if (sys_id == 61) {
        // arg1 = nuovo tema (0 = solo leggere), arg2 = dove scrivere quello corrente
        int res = 0;
        if (arg1) {
            char full[128];
            abs_path((const char*)arg1, full);
            res = -1;
            if (load_theme(full)) {
                int k = 0;
                while (full[k] && k < 63) { current_theme[k] = full[k]; k++; }
                current_theme[k] = '\0';
                config_set(CONFIG_SYSTEM, "theme", current_theme);   // kept for the next start
                res = 0;
            }
        }
        if (arg2) { int k = 0; while (current_theme[k]) { ((char*)arg2)[k] = current_theme[k]; k++; } ((char*)arg2)[k] = '\0'; }
        if (arg3) *(int*)arg3 = res;
    }
    // ========================================================
    // SYSCALL 62: IL REGISTRO DEL KERNEL (dmesg). Copia in arg1, al
    // massimo arg2 byte, le righe dalla piu' vecchia, ognuna con "\n";
    // in *arg3 quanti byte. Se non entrano tutte, restano le piu' recenti.
    // ========================================================
    else if (sys_id == 62) {
        char* dst = (char*)arg1;
        int max = (int)arg2, n = 0;
        if (dst && max > 0) {
            // Si salta dall'inizio quanto serve perche' le ultime righe entrino
            int tot = 0, prima = 0;
            for (int r = 0; r < klog_quante; r++) {
                const char* t = klog[(klog_testa + r) % KLOG_RIGHE];
                int k = 0; while (t[k]) k++;
                tot += k + 1;
            }
            while (tot > max - 1 && prima < klog_quante) {
                const char* t = klog[(klog_testa + prima) % KLOG_RIGHE];
                int k = 0; while (t[k]) k++;
                tot -= k + 1;
                prima++;
            }
            for (int r = prima; r < klog_quante; r++) {
                const char* t = klog[(klog_testa + r) % KLOG_RIGHE];
                for (int k = 0; t[k] && n < max - 2; k++) dst[n++] = t[k];
                if (n < max - 1) dst[n++] = '\n';
            }
            dst[n] = '\0';
        }
        if (arg3) *(int*)arg3 = n;
    }
    // ========================================================
    // SYSCALL 63: THE SCREEN SIZES. arg1 points to a video_modes_t (same
    // layout in antem_libc/stdio.h): how many, which one is on, which card,
    // the sizes.
    // SYSCALL 64: SWITCHES TO arg1 x arg2; *arg3 is 0 on success. The screen
    // owner gets SCREEN_CHANGED and takes the screen again (display_take).
    // ========================================================
    else if (sys_id == 63) {
        typedef struct { int count, current, type; int w[VIDEO_SIZES], h[VIDEO_SIZES]; char name[40]; } video_modes_t;
        video_modes_t* o = (video_modes_t*)arg1;
        if (o) {
            o->count = video_nmodi; o->current = -1; o->type = video_tipo;
            // The card's name, from its driver ("" without one)
            int k = 0;
            if (video_drv) for (; video_drv->name[k] && k < 39; k++) o->name[k] = video_drv->name[k];
            o->name[k] = '\0';
            for (int i = 0; i < video_nmodi && i < VIDEO_SIZES; i++) {
                o->w[i] = video_modi_w[i]; o->h[i] = video_modi_h[i];
                if (video_modi_w[i] == fb_width && video_modi_h[i] == fb_height) o->current = i;
            }
        }
    }
    else if (sys_id == 64) {
        int res = video_imposta((int)arg1, (int)arg2);
        if (res == 0) video_cambiata();
        if (arg3) *(int*)arg3 = res;
    }
    // ========================================================
    // SYSCALL 65: THE DISKS AND THEIR PARTITIONS (command disks). arg1
    // points to a disks_info_t (same layout in antem_libc/unistd.h).
    // ========================================================
    else if (sys_id == 65) {
        typedef struct { int type, position, writable, root; uint32_t sectors; char model[44]; } disk_info_t;
        typedef struct { int disk, number, type, bootable, root; uint32_t start, sectors; } part_info_t;
        typedef struct { int disk_count, part_count; disk_info_t d[5]; part_info_t p[16]; } disks_info_t;
        disks_info_t* o = (disks_info_t*)arg1;
        if (o) {
            o->disk_count = disk_count;
            o->part_count = part_count;
            for (int i = 0; i < disk_count && i < 5; i++) {
                o->d[i].type = disks[i].type;
                o->d[i].position = disks[i].type == DISK_ATA ? (disks[i].channel * 2 + disks[i].slave)
                                 : disks[i].type == DISK_AHCI ? 10 + disks[i].ahci_index : -1;
                o->d[i].writable = disks[i].writable;
                o->d[i].root = (i == root_disk && root_part < 0);
                o->d[i].sectors = disks[i].sectors;
                for (int k = 0; k < 41; k++) o->d[i].model[k] = disks[i].model[k];
            }
            for (int q = 0; q < part_count && q < 16; q++) {
                o->p[q].disk = parts[q].disk;
                o->p[q].number = parts[q].number;
                o->p[q].type = parts[q].type;
                o->p[q].bootable = parts[q].bootable;
                o->p[q].root = (q == root_part);
                o->p[q].start = parts[q].start;
                o->p[q].sectors = parts[q].sectors;
            }
        }
    }
    // ========================================================
    // SYSCALL 66: RAW SECTORS (the installer). arg1 points to a disk_io_t
    // (same layout in antem_libc/unistd.h): count sectors from lba, read or
    // written. Reads work on every disk; writes only on a disk unlocked
    // with syscall 67, and count 0 with write flushes its cache.
    // SYSCALL 67: UNLOCKS disk arg1 as an installation target; *arg3 0 if ok.
    // SYSCALL 68: RESTART THE COMPUTER.
    // ========================================================
    else if (sys_id == 66) {
        typedef struct { int disk; uint32_t lba; int count; uint8_t* buf; int write; int res; } disk_io_t;
        disk_io_t* r = (disk_io_t*)arg1;
        if (r) {
            int done = 0;
            if (r->write && r->count == 0) {
                done = disk_flush(r->disk) ? 0 : -1;
            } else {
                for (int k = 0; k < r->count && k < 128; k++) {
                    int ok = r->write ? disk_write_raw(r->disk, r->lba + k, r->buf + k * 512)
                                      : disk_read(r->disk, r->lba + k, r->buf + k * 512);
                    if (!ok) break;
                    done++;
                }
            }
            r->res = done;
        }
    }
    else if (sys_id == 67) {
        int res = disk_unlock((int)arg1);
        if (res == 0) {
            char m[60], n[12];
            int k = 0;
            const char* a = "Disk ";
            while (*a) m[k++] = *a++;
            itoa((uint32_t)arg1, n); for (char* c = n; *c; c++) m[k++] = *c;
            a = " unlocked as an installation target.";
            while (*a) m[k++] = *a++;
            m[k] = '\0';
            print_term(m);
        }
        if (arg3) *(int*)arg3 = res;
    }
    // ========================================================
    // SYSCALL 86: LINKS AND RENAMING (06-12-2026, ext2.c). arg1 points to a
    // link_req_t (same layout in antem_libc/unistd.h). op 0 link a -> b (a
    // hard link), 1 symlink: a link b holding the text a, 2 readlink a into
    // buf (max bytes), 3 rename a to b, 4 lstat a (type 0 file, 1 directory,
    // 2 link; size, links). Paths are relative to the current directory; a
    // symbolic link's target is kept as it is written. res as ext2.c gives
    // it (1 or the length; lstat 0), -1 or less if it failed.
    // ========================================================
    else if (sys_id == 86) {
        typedef struct { int op; const char* a; const char* b; char* buf; int max; int type; uint32_t size, links; int res; } link_req_t;
        link_req_t* r = (link_req_t*)arg1;
        if (r && current_pid > 0 && r->a) {
            static char fa[128], fb[128];        // guarded by the vfs lock
            int res = -1;
            vfs_acquire();
            if (r->op != 1) abs_path(r->a, fa);
            if (r->b) abs_path(r->b, fb);
            switch (r->op) {
                case 0: if (r->b) res = ext2_link(fa, fb); break;
                case 1: if (r->b) res = ext2_symlink(r->a, fb); break;
                case 2: if (r->buf && r->max > 0) res = ext2_readlink(fa, r->buf, (uint32_t)r->max); break;
                case 3: if (r->b) res = ext2_rename(fa, fb); break;
                case 4: res = ext2_lstat(fa, &r->type, &r->size, &r->links); break;
            }
            vfs_release();
            r->res = res;
        } else if (r) r->res = -1;
    }
    // ========================================================
    // SYSCALL 69: THE INSTALLER'S NEW VOLUME (ext2_target in ext2.c). arg1
    // points to a target_fs_t (same layout in antem_libc/unistd.h). op 0
    // starts formatting (disk, start, sectors: res = the number of groups),
    // 1 formats group `size`, 2 ends it (the volume is then mounted), 3 makes
    // the directory path, 4 writes the file path (data, size), 5 writes
    // everything back and unmounts, 6 makes a symbolic link at path whose
    // target is the text in data. Only on a disk unlocked with syscall 67.
    // ========================================================
    else if (sys_id == 69) {
        typedef struct { int op; int disk; uint32_t start, sectors; const char* path; const char* data; uint32_t size; int res; } target_fs_t;
        target_fs_t* r = (target_fs_t*)arg1;
        if (r) {
            int res = -1;
            int d = (r->op == 0) ? r->disk : ext2_target.disk;
            if (d >= 0 && d < disk_count && disks[d].target && (r->op == 0 || ext2_target.gd)) {
                switch (r->op) {
                    case 0:
                        if (r->start < disks[d].sectors && r->sectors <= disks[d].sectors - r->start)
                            res = (int)ext2_format_begin(&ext2_target, d, r->start, r->sectors, "Third-Millennium");
                        break;
                    case 1: res = ext2_format_group(&ext2_target, r->size) ? 0 : -1; break;
                    case 2: res = ext2_format_end(&ext2_target) ? 0 : -1; break;
                    case 3: res = r->path ? ext2v_make_directory(&ext2_target, r->path) : -1; break;
                    case 4: res = r->path ? ext2v_write_file(&ext2_target, r->path, r->data, r->size) : -1; break;
                    case 5: res = ext2v_sync(&ext2_target) ? 0 : -1; ext2v_unmount(&ext2_target); break;
                    // 6: a symbolic link at path holding the target in data
                    case 6: res = (r->path && r->data) ? ext2v_symlink(&ext2_target, r->data, r->path) : -1; break;
                }
            }
            r->res = res;
        }
    }
    // ========================================================
    // SYSCALL 70: THE CONFIGURATION FILES (config.c). arg1 points to a
    // config_req_t (same layout in antem_libc/unistd.h): op 0 reads key into
    // value (max bytes), 1 writes it, 2 puts the computer's name in value.
    // scope 0 is the system's file, 1 this computer's. res 1 if it worked.
    // ========================================================
    else if (sys_id == 70) {
        typedef struct { int op, scope; const char* key; char* value; int max; int res; } config_req_t;
        config_req_t* r = (config_req_t*)arg1;
        if (r && r->value && (r->scope == CONFIG_SYSTEM || r->scope == CONFIG_MACHINE)) {
            if (r->op == 0 && r->key) r->res = config_get(r->scope, r->key, r->value, r->max);
            else if (r->op == 1 && r->key) r->res = config_set(r->scope, r->key, r->value);
            else if (r->op == 2) {
                const char* a = machine_description();
                int k = 0;
                while (a[k] && k < r->max - 1) { r->value[k] = a[k]; k++; }
                if (r->max > 0) r->value[k] = '\0';
                r->res = 1;
            } else r->res = 0;
        }
    }
    // ========================================================
    // SYSCALLS 71-76: SESSIONS, GROUPS AND TERMINALS (see process_t).
    // 71 setsid: the caller starts a session of its own (a terminal).
    // 72 setpgid(arg1 pid, arg2 group): 0 = the caller, group 0 = the pid;
    //    only the caller or one of its children, in the same session.
    // 73 tcsetpgrp(arg1 group): the session's foreground group (0 = none).
    // 74 session_signal(arg1 sig): Ctrl+C (SIGINT), Ctrl+Z (SIGTSTP) to the
    //    foreground group.
    // 75 waitpid without waiting (arg1 pid or -1, arg2 the status).
    // 76 isatty(arg1 fd). The result goes to *arg3.
    // ========================================================
    else if (sys_id >= 71 && sys_id <= 76 && current_pid > 0) {
        process_t* me = &PROC(current_pid);
        int res = -1;
        if (sys_id == 71) {
            me->session = me->pgroup = current_pid;
            me->fg_group = 0;
            res = current_pid;
        } else if (sys_id == 72) {
            int pid = arg1 ? (int)arg1 : current_pid;
            int grp = arg2 ? (int)arg2 : pid;
            if (pid > 0 && pid < proc_n && PROC(pid).active &&
                (pid == current_pid || PROC(pid).parent_pid == current_pid) &&
                PROC(pid).session == me->session) {
                PROC(pid).pgroup = grp;
                res = 0;
            }
        } else if (sys_id == 73) {
            int s = session_leader();
            if (s) { PROC(s).fg_group = (int)arg1; res = 0; }
        } else if (sys_id == 74) {
            res = session_signal(arg1 ? (int)arg1 : SIGINT);
        } else if (sys_id == 75) {
            res = sys_wait_nohang((int)arg1, (int*)arg2);
        } else {
            res = sys_isatty((int)arg1);
        }
        if (arg3) *(int*)arg3 = res;
    }
    // ========================================================
    // SYSCALLS 77-79: SIGNALS (see SIGNALS). 77 kill(arg1 pid, arg2 sig),
    // a negative pid is a group; 78 signal(arg1 sig, arg2 handler or 0/1,
    // arg3 the trampoline) returns the previous setting; 79 sigreturn, from
    // the trampoline only. The result goes back in eax.
    // ========================================================
    else if (sys_id == 77 && current_pid > 0) {
        PROC(current_pid).frame->eax = (uint32_t)sys_kill((int)arg1, (int)arg2);
    }
    else if (sys_id == 78 && current_pid > 0) {
        PROC(current_pid).frame->eax = (uint32_t)sys_signal((int)arg1, arg2, arg3);
    }
    else if (sys_id == 79 && current_pid > 0) {
        sys_sigreturn(PROC(current_pid).frame);
    }
    // ========================================================
    // SYSCALL 80: KEYBOARD LAYOUTS (keymap.c). arg1 points to a
    // keyboard_req_t (same layout in antem_libc/unistd.h): op 0 tells the
    // code and name of layout `index` (res = how many there are), 1 the one
    // in use (res = its index), 2 switches to `code` (res = its index, -1
    // if unknown), 3 copies the four tables of layout `index`.
    // ========================================================
    else if (sys_id == 80) {
        typedef struct { int op, index; char code[8]; char name[32]; unsigned char table[4][128]; int res; } keyboard_req_t;
        keyboard_req_t* r = (keyboard_req_t*)arg1;
        if (r) {
            r->res = -1;
            if (r->op == 0 && r->index >= 0 && r->index < keymap_count()) {
                const char* c = keymap_code(r->index);
                const char* n = keymap_name(r->index);
                int k;
                for (k = 0; c[k] && k < 7; k++) r->code[k] = c[k];
                r->code[k] = '\0';
                for (k = 0; n[k] && k < 31; k++) r->name[k] = n[k];
                r->name[k] = '\0';
                r->res = keymap_count();
            } else if (r->op == 1) {
                r->res = keymap_current();
            } else if (r->op == 2) {
                r->code[7] = '\0';
                r->res = keymap_set(r->code);
            } else if (r->op == 3 && r->index >= 0 && r->index < keymap_count()) {
                for (int l = 0; l < 4; l++) {
                    const unsigned char* t = keymap_table(r->index, l);
                    for (int k = 0; k < 128; k++) r->table[l][k] = t[k];
                }
                r->res = 0;
            }
        }
    }
    // ========================================================
    // SYSCALL 81: THE PROFILER. arg1 = 0 starts sampling process arg2
    // (forgetting the old samples); arg1 = 1 stops and copies up to arg2
    // samples to arg3, returning in eax how many there were.
    // ========================================================
    else if (sys_id == 81 && current_pid > 0) {
        int res = -1;
        if (arg1 == 0) { prof_n = 0; prof_pid = (int)arg2; res = 0; }
        else if (arg1 == 1) {
            prof_pid = 0;
            uint32_t* out = (uint32_t*)arg3;
            res = prof_n;
            for (int i = 0; i < prof_n && i < (int)arg2 && out; i++) out[i] = prof_eip[i];
        }
        PROC(current_pid).frame->eax = (uint32_t)res;
    }
    else if (sys_id == 68) {
        // The keyboard controller pulls the reset line; if that does not
        // work, a triple fault (an empty IDT) restarts the CPU
        asm volatile("cli");
        for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++) ;
        outb(0x64, 0xFE);
        for (volatile int i = 0; i < 10000000; i++) ;
        struct { uint16_t len; uint32_t base; } __attribute__((packed)) vuota = { 0, 0 };
        asm volatile("lidt %0; int $3" : : "m"(vuota));
    }
    else if (sys_id == 51) {
        int res = (current_pid > 0) ? sys_poll((int)arg1) : -1;
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 48) {
        int res = sys_close((int)arg1);
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 49) {
        int res = -1;
        if (current_pid > 0 && arg1) {
            char full[128];
            abs_path((const char*)arg1, full);
            uint32_t ino = ext2_resolve_path(full);
            if (ino) {
                ext2_inode_t d = ext2_get_inode_struct(ino);
                if ((d.i_mode & 0xF000) == 0x4000) {
                    for (int i = 0; i < 128; i++) PROC(current_pid).cwd[i] = full[i];
                    res = 0;
                }
            }
        }
        if (arg3) *(int*)arg3 = res;
    }
    else if (sys_id == 50) {
        char* dst = (char*)arg1;
        int max = (int)arg2, k = 0;
        if (dst && max > 0 && current_pid > 0) {
            while (k < max - 1 && PROC(current_pid).cwd[k]) { dst[k] = PROC(current_pid).cwd[k]; k++; }
            dst[k] = '\0';
        }
    }

    // ========================================================
    // SYSCALL 32: IL PROPRIO PID, in *arg1 (serve per farsi rispondere)
    // ========================================================
    else if (sys_id == 32) {
        if (arg1) *(int*)arg1 = current_pid;
    }


    // ========================================================
    // SYSCALL 10: LETTURA FILE (Dal disco alla RAM App)
    // ========================================================
    else if (sys_id == 10) {
        PROC(current_pid).is_critical_io = 1; // ALZIAMO LO SCUDO
        // CODA DI ATTESA
        while (vfs_lock == 1) {
            asm volatile("int $0x81");   // let the holder finish 
        }
        uint32_t actual_size = 0;

        vfs_lock = 1; // Chiudiamo a nostra volta il lucchetto

        // Limite alzato a 300KB
        char full[128];
        abs_path((const char*)arg1, full);       // relativo alla cartella corrente
        int success = ext2_read_file(full, (char*)arg2, 300000, &actual_size);
        
        if (success) {
            // Consegniamo il pacchetto con la grandezza esatta all'App
            if (arg3 != 0) *((uint32_t*)arg3) = actual_size;
        } else {
            char* err_buf = (char*)arg2;
            err_buf[0] = '\0';
            if (arg3 != 0) *((uint32_t*)arg3) = 0; // CORRETTO: Usiamo arg3 direttamente
        }
        vfs_lock = 0; // Apriamo il lucchetto
        PROC(current_pid).is_critical_io = 0; // ABBASSIAMO LO SCUDO
    }


    // ========================================================
    // SYSCALL 12: RIPRODUCI AUDIO WAA (48kHz Stereo)
    // ========================================================
    else if (sys_id == 12) {
        char* audio_path = (char*)arg1;
        
        // Se c'è un driver audio registrato e attivo, passagli la stringa
        if (sys_audio_play != 0) {
            sys_audio_play(audio_path);
        }
    }

    // ========================================================
    // SYSCALL 13: EXIT (Suicidio volontario dell'App)
    // ========================================================
    else if (sys_id == 13) {
        if (current_pid > 0) {
            // Il codice d'uscita resta per chi lo aspetta con wait
            PROC(current_pid).exit_code = (int)arg1;
            // Memoria, superfici e flussi: pensa a tutto close_app()
            kill_process();
        }
    }
    


    // --- SYSCALL 23: stato del robottino per questa app ---
    // arg1 = puntatore a int dove scrivere lo stato (arg3, la finestra, non
    // conta piu': il robottino sta su un'app, lo dice il desktop)
    else if (sys_id == 23) {
        int* out = (int*)arg1;

        robot_tick();   // la richiesta avanza mentre l'app osserva

        if (current_pid > 0 && out) {
            if (!robot_permesso(current_pid))                             *out = ROBOT_ASSENTE;
            else if (robot_state == ROBOT_PENSA && robot_pid == current_pid) *out = ROBOT_PENSA;
            else if (robot_state == ROBOT_PENSA)                          *out = ROBOT_ERRORE;
            else                                                          *out = ROBOT_PRONTO;
        }
    }

    // --- SYSCALL 24: chiedi qualcosa all'intelligenza artificiale ---
    // arg1 = testo della domanda
    // arg2 = puntatore a int: in entrata l'indice dell'area in cui scrivere la
    //        risposta, in uscita 1 se la richiesta e' stata accettata
    // arg3 = finestra (non conta piu')
    else if (sys_id == 24) {
        const char* prompt = (const char*)arg1;
        int* io = (int*)arg2;

        if (current_pid > 0 && io) {
            int area = *io;
            *io = 0;

            if (prompt && area >= 0 &&
                robot_permesso(current_pid) && robot_state != ROBOT_PENSA) {

                int n = 0;
                while (prompt[n] && n < ROBOT_PROMPT_MAX) { robot_prompt[n] = prompt[n]; n++; }
                robot_prompt[n] = '\0';

                if (n > 0) {
                    robot_pid = current_pid;
                    robot_area = area;
                    robot_state = ROBOT_PENSA;
                    robot_t0 = system_ticks;
                    robot_phase = 1;
                    robot_parsed = 0;
                    robot_first_line = 1;
                    robot_build_request(robot_prompt);
                    tcp_connect(net_gw_ip, ROBOT_PORT);
                    *io = 1;
                }
            }
        }
    }


    else {
        print_term("ERROR: the app called an unknown syscall.");
    }

    // The caller may have ended during its own syscall: it killed the
    // terminal it runs in, and the hangup took it too. There is nothing to
    // go back to.
    if (current_pid > 0 && !PROC(current_pid).active) app_wait_for_end();
}
// From isr128_syscall: the number in eax, the arguments in ebx, ecx, edx.
// On the way out, a stop or a signal for the caller (it is about to go back
// to user mode): stopping means giving up the CPU here until SIGCONT.
static void syscall_body(regs_t* r);
void syscall_entry(regs_t* r) {
    k_take();
    // Closed by another processor while this one waited for the lock
    if (process_dead(current_pid)) app_wait_for_end();
    syscall_body(r);
    k_exit_to(r);
}

static void syscall_body(regs_t* r) {
    int me = current_pid;
    PROC(me).frame = r;
    syscall_handler(r->eax, r->ebx, r->ecx, r->edx);
    if (me <= 0 || !PROC(me).active || (r->cs & 3) != 3) return;
    asm volatile("cli");
    while (PROC(me).stop_pending || signals_ready(me)) {
        if (signals_deliver(me, r)) {
            if (!PROC(me).active) app_wait_for_end();
            asm volatile("sti");
            while (PROC(me).stopped) asm volatile("int $0x81");   // the scheduler skips us
            asm volatile("cli");
            continue;
        }
        break;                                   // a handler is set up (or nothing to run)
    }
}

// --- IL PORTIERE ASSEMBLY (Wrapper Syscall) ---
// Questa funzione intercetta l'hardware, prepara gli argomenti (arg3, arg2, arg1, sys_id)
// chiama il nostro codice C, e poi torna all'App chiudendo la porta in modo sicuro
// Every register is saved, as the timer does (regs_t): the program finds
// them unchanged, and a signal can send it to its handler on the way back
__attribute__((naked)) void isr128_syscall() {
    asm volatile(
        "pushal \n"
        "push %ds \n"
        "push %es \n"
        "push %fs \n"
        "push %gs \n"
        "push %esp \n"            // the regs_t just made
        "call syscall_entry \n"
        "add $4, %esp \n"
        "pop %gs \n"
        "pop %fs \n"
        "pop %es \n"
        "pop %ds \n"
        "popal \n"
        "iret \n"
    );
}


// THE OTHER HARDWARE INTERRUPTS. Only the timer (IRQ 0) and the mouse
// (IRQ 12) are unmasked in the PIC, but a real 8259 also sends "spurious"
// interrupts: when a request goes away before the processor acknowledges
// it, the PIC answers with IRQ 7 (the master) or IRQ 15 (the slave) anyway,
// masked or not. QEMU almost never does; real PCs do, now and then. Before,
// those vectors were empty: the processor raised an exception instead, and
// the kernel closed whatever app happened to be running (the installer on
// the Eee PC, 25-11-2026). Every IRQ now has a handler:
//   - a spurious IRQ 7 or 15 is recognised by the PIC's in-service register
//     (bit not set) and gets no EOI (the master still gets one for IRQ 15:
//     the cascade did happen);
//   - any other one (a device whose line is unmasked by mistake) gets its
//     EOI and is ignored.
// The first time each happens it goes into the kernel's log.
static uint32_t irq_counts[16];

static void irq_other(int irq);
void irq_entry(int irq, regs_t* r) {
    k_take();
    irq_other(irq);
    k_exit_to(r);
}

static void irq_other(int irq) {
    int spurious = 0;
    if (irq == 7 || irq == 15) {
        uint16_t port = irq == 7 ? 0x20 : 0xA0;
        outb(port, 0x0B);                            // read the in-service register
        spurious = !(inb(port) & 0x80);
    }
    if (!spurious) {
        if (irq >= 8) outb(0xA0, 0x20);
        outb(0x20, 0x20);
    } else if (irq == 15) {
        outb(0x20, 0x20);
    }
    if (irq_counts[irq]++ == 0) {
        char m[64] = "IRQ ";
        int k = 4;
        if (irq >= 10) m[k++] = '1';
        m[k++] = (char)('0' + irq % 10);
        const char* t = spurious ? ": spurious interrupt from the PIC (ignored)"
                                 : ": unexpected interrupt (ignored)";
        while (*t) m[k++] = *t++;
        m[k] = '\0';
        print_term(m);
    }
}

// One entry per IRQ: its number to irq_other, the registers as they were
#define IRQ_STUB(n) \
    __attribute__((naked)) void isr_irq##n(void) { \
        asm volatile("pushal \n push %ds \n push %es \n push %fs \n push %gs \n" \
                     "mov $0x10, %ax \n mov %ax, %ds \n mov %ax, %es \n" \
                     "push %esp \n push $" #n " \n call irq_entry \n add $8, %esp \n" \
                     "pop %gs \n pop %fs \n pop %es \n pop %ds \n popal \n iret"); \
    }
IRQ_STUB(1) IRQ_STUB(2) IRQ_STUB(3) IRQ_STUB(4) IRQ_STUB(5) IRQ_STUB(6) IRQ_STUB(7)
IRQ_STUB(8) IRQ_STUB(9) IRQ_STUB(10) IRQ_STUB(11) IRQ_STUB(13) IRQ_STUB(14) IRQ_STUB(15)

// Compila una voce della rubrica
void idt_set_gate(uint8_t num, uint32_t base, uint16_t sel, uint8_t flags) {
    idt[num].base_low = (base & 0xFFFF);
    idt[num].base_high = (base >> 16) & 0xFFFF;
    idt[num].sel = sel;
    idt[num].zero = 0;
    idt[num].flags = flags;
}

// Inizializza la IDT
void init_idt() {
    idtp.limit = (sizeof(struct idt_entry) * 256) - 1;
    idtp.base = (uint32_t)&idt;

    uint16_t current_cs;
    asm volatile("mov %%cs, %0" : "=r"(current_cs));

    // 1. Azzeriamo tutti i 256 campanelli
    for (int i = 0; i < 256; i++) {
        idt_set_gate(i, 0, 0, 0);
    }

    // 2. Mappiamo le 32 Eccezioni Hardware sul nostro Kernel Panic Generico!
    for (int i = 0; i < 32; i++) {
        idt_set_gate(i, (uint32_t)isr_generic, current_cs, 0x8E);
    }

    // 3. Specializziamo le eccezioni più gravi coi nostri investigatori
    idt_set_gate(0, (uint32_t)isr0_divzero, current_cs, 0x8E);
    idt_set_gate(2, (uint32_t)isr_nmi, current_cs, 0x8E);
    idt_set_gate(8, (uint32_t)isr_generic_err, current_cs, 0x8E);
    idt_set_gate(10, (uint32_t)isr_generic_err, current_cs, 0x8E);
    idt_set_gate(11, (uint32_t)isr_generic_err, current_cs, 0x8E);
    idt_set_gate(12, (uint32_t)isr_generic_err, current_cs, 0x8E);
    idt_set_gate(17, (uint32_t)isr_generic_err, current_cs, 0x8E);
    idt_set_gate(13, (uint32_t)isr13_gpf, current_cs, 0x8E);
    idt_set_gate(14, (uint32_t)isr14_pfault, current_cs, 0x8E);

    idt_set_gate(32, (uint32_t)isr32_timer, current_cs, 0x8E); // IL TIMER (IRQ0)
    idt_set_gate(0x81, (uint32_t)isr129_yield, current_cs, 0x8E);   // the kernel's yield (ring 0 only)

    idt_set_gate(44, (uint32_t)isr44_mouse, current_cs, 0x8E); // IL MOUSE (IRQ12)
    // The other IRQs, 33-47: spurious or unexpected (see irq_other)
    static void (* const others[16])(void) = {
        0, isr_irq1, isr_irq2, isr_irq3, isr_irq4, isr_irq5, isr_irq6, isr_irq7,
        isr_irq8, isr_irq9, isr_irq10, isr_irq11, 0, isr_irq13, isr_irq14, isr_irq15 };
    for (int i = 1; i < 16; i++)
        if (others[i]) idt_set_gate((uint8_t)(32 + i), (uint32_t)others[i], current_cs, 0x8E);

    // Flags 0xEE significa: "Presente, Eseguibile anche dal Ring 3 (User Mode)"
    idt_set_gate(128, (uint32_t)isr128_syscall, current_cs, 0xEE);
    idt_set_gate(0xFF, (uint32_t)isr_spurious, current_cs, 0x8E);   // the local APIC's spurious interrupt
    idt_set_gate(IPI_VECTOR, (uint32_t)isr_ipi, current_cs, 0x8E);  // between processors (PROCESSORS)
    idt_set_gate(AP_TIMER_VECTOR, (uint32_t)isr_ap_timer, current_cs, 0x8E);

    // 4. MAGIA: Carichiamo la rubrica nel cuore del processore x86
    asm volatile("lidt %0" : : "m" (idtp));
}

// ==========================================
// IL CUORE HARDWARE (PIC & PIT)
// ==========================================

// Riprogrammiamo il centralinista degli Interrupt (PIC)
static int boot_has(const char* word);   // the boot line (BOOT OPTIONS, below)
void init_pic() {
    // 1. Inizializzazione (ICW1)
    outb(0x20, 0x11); outb(0xA0, 0x11);
    
    // 2. Remapping (ICW2): Spostiamo gli interrupt hardware dal numero 32 in poi
    // (Perché da 0 a 31 sono riservati per gli errori della CPU come il "Divided by Zero")
    outb(0x21, 0x20); // Master PIC parte da 32 (0x20)
    outb(0xA1, 0x28); // Slave PIC parte da 40 (0x28)
    
    // 3. Cascading (ICW3): Diciamo come sono collegati tra loro
    outb(0x21, 0x04); outb(0xA1, 0x02);
    
    // 4. Modalità (ICW4): Modalità x86 standard
    outb(0x21, 0x01); outb(0xA1, 0x01);
    
    // 5. MASCHERE (FONDAMENTALE): 
    // Blocchiamo tutti gli interrupt hardware TRANNE il Timer (Bit 0 del Master).
    // In questo modo tastiera e mouse continueranno a funzionare col nostro vecchio metodo!
    // Master: timer (bit 0) e cascata verso lo slave (bit 2), da cui passa il mouse.
    outb(0x21, 0xFA); // 11111010
    // Slave: solo il mouse, IRQ12 (bit 4). La tastiera resta in polling.
    // "mouse=noirq" on the boot line leaves IRQ12 off too, as some virtual
    // machines behave (UTM, 06-12-2026): the main loop then reads the mouse
    // itself (see the main loop), and this is how that path is tested.
    outb(0xA1, boot_has("mouse=noirq") ? 0xFF : 0xEF); // 11101111
}

// Accendiamo il Metronomo (PIT)
void init_pit(uint32_t frequency) {
    // La frequenza base del chip è 1193180 Hz. La dividiamo per ottenere la nostra!
    uint32_t divisor = 1193180 / frequency;
    
    // Inviamo il comando: Canale 0, Modalità "Onda Quadra"
    outb(0x43, 0x36); 
    
    // Inviamo il divisore (prima la parte bassa, poi la parte alta)
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
}


// ==========================================
// MOTORE DEL TEMPO (SLEEP)
// ==========================================
void sleep(uint32_t ms) {
    // Controlliamo se gli interrupt sono abilitati leggendo il registro EFLAGS della CPU
    uint32_t eflags;
    asm volatile("pushf \n pop %0" : "=r"(eflags));

    if (eflags & 0x0200) { 
        // GLI INTERRUPT SONO ACCESI! Usiamo l'orologio hardware esatto (PIT)
        uint32_t ticks_to_wait = ms / 10; // 100 Hz = 1 tick ogni 10 ms
        if (ticks_to_wait == 0) ticks_to_wait = 1;
        uint32_t start_ticks = system_ticks;
        
        while (system_ticks - start_ticks < ticks_to_wait) {
            // Manda a dormire la CPU fino al prossimo "tick" per non surriscaldare il PC!
            asm volatile("hlt"); 
        }
    } else {
        // GLI INTERRUPT SONO SPENTI: Fallback di emergenza
        for(volatile uint32_t d = 0; d < (ms * 50000); d++);
    }
}


// ============================================================================
// RETE: comandi di prova
// ============================================================================
static void net_hex2(char* s, uint8_t v) {
    const char* h = "0123456789ABCDEF";
    s[0] = h[v >> 4];
    s[1] = h[v & 0xF];
}

// Scrive un MAC come "52:54:00:12:34:56" in s, restituisce la nuova lunghezza
static int net_put_mac(char* s, int k, const uint8_t* m) {
    for (int i = 0; i < 6; i++) {
        net_hex2(&s[k], m[i]);
        k += 2;
        if (i < 5) s[k++] = ':';
    }
    return k;
}

void net_report(void) {
    if (!net_drv) { print_term("Network: no driver loaded."); return; }

    uint8_t m[6];
    net_drv->get_mac(m);

    char s[64];
    int k = 0;
    const char* a = "Network: RTL8139, MAC ";
    while (*a) s[k++] = *a++;
    k = net_put_mac(s, k, m);
    a = ", IRQ ";
    while (*a) s[k++] = *a++;
    if (net_drv->irq >= 10) s[k++] = (char)('0' + net_drv->irq / 10);
    s[k++] = (char)('0' + net_drv->irq % 10);
    s[k] = '\0';
    print_term(s);
}

// Il primo pacchetto verso il mondo esterno: una richiesta ARP in broadcast,
// "chi ha l'indirizzo 10.0.2.2?". Nella rete virtuale di QEMU risponde il Mac.
void net_arping(void) {
    if (!net_drv) { print_term("Network: no driver loaded."); return; }

    uint8_t m[6];
    net_drv->get_mac(m);

    uint8_t f[42];
    for (int i = 0; i < 6; i++) { f[i] = 0xFF; f[6 + i] = m[i]; }   // a tutti, da noi
    f[12] = 0x08; f[13] = 0x06;                                      // protocollo: ARP
    f[14] = 0x00; f[15] = 0x01;                                      // rete Ethernet
    f[16] = 0x08; f[17] = 0x00;                                      // indirizzi IPv4
    f[18] = 6;    f[19] = 4;                                         // lunghezze MAC e IP
    f[20] = 0x00; f[21] = 0x01;                                      // e' una richiesta
    for (int i = 0; i < 6; i++) f[22 + i] = m[i];                    // il nostro MAC
    f[28] = 10; f[29] = 0; f[30] = 2; f[31] = 15;                    // il nostro IP
    for (int i = 0; i < 6; i++) f[32 + i] = 0;                       // MAC cercato: ignoto
    f[38] = 10; f[39] = 0; f[40] = 2; f[41] = 2;                     // IP cercato

    if (!net_drv->send(f, sizeof(f))) { print_term("ARP: send failed."); return; }
    print_term("ARP: who has 10.0.2.2? Request sent.");

    // Attesa della risposta, al massimo due secondi
    static uint8_t buf[1600];
    uint32_t start = system_ticks;
    while (system_ticks - start < 200) {
        int n = net_drv->receive(buf, sizeof(buf));
        if (n >= 42 && buf[12] == 0x08 && buf[13] == 0x06 &&          // ARP
            buf[20] == 0x00 && buf[21] == 0x02 &&                     // risposta
            buf[28] == 10 && buf[29] == 0 && buf[30] == 2 && buf[31] == 2) {
            char s[64];
            int k = 0;
            const char* a = "ARP: 10.0.2.2 answers from ";
            while (*a) s[k++] = *a++;
            k = net_put_mac(s, k, &buf[22]);
            s[k] = '\0';
            print_term(s);
            return;
        }
    }
    print_term("ARP: no answer within 2 seconds.");
}


// ============================================================================
// PILA DI RETE: Ethernet, ARP, IPv4, ICMP
// Nella rete virtuale di QEMU gli indirizzi sono fissi e noti, quindi per ora
// non serve il DHCP: noi siamo 10.0.2.15 e il Mac, visto da qui, e' 10.0.2.2.
// Tutto e' non bloccante: net_poll() viene chiamata dal ciclo principale e
// smaltisce i pacchetti arrivati senza mai fermare l'interfaccia.
// I numeri nei pacchetti di rete vanno scritti col byte piu' significativo per
// primo, al contrario di come li tiene l'x86: per questo si compongono a mano
// byte per byte invece di copiarci sopra una struttura.
// ============================================================================
static const uint8_t net_my_ip[4] = { 10, 0, 2, 15 };
static const uint8_t net_gw_ip[4] = { 10, 0, 2, 2  };
static uint8_t net_my_mac[6];
static int     net_mac_ready = 0;

#define ARP_CACHE 4
static struct {
    uint8_t ip[4];
    uint8_t mac[6];
    int     valid;
} arp_cache[ARP_CACHE];

static uint8_t  net_tx[1600];      // un frame in uscita per volta
static uint16_t net_ip_id = 1;

// Ultimo ping in attesa di risposta
static uint16_t ping_id = 0x3D00, ping_seq = 0;
static int      ping_ok = 0;
static uint32_t ping_t0 = 0, ping_ticks = 0;

static int net_ip_eq(const uint8_t* a, const uint8_t* b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static void net_my_mac_load(void) {
    if (!net_mac_ready && net_drv) {
        net_drv->get_mac(net_my_mac);
        net_mac_ready = 1;
    }
}

// Somma di controllo dei protocolli internet: somma a 16 bit con i riporti
// ripiegati sopra, poi invertita.
static uint16_t net_checksum(const uint8_t* p, int len) {
    uint32_t s = 0;
    int i = 0;
    for (; i + 1 < len; i += 2) s += (uint32_t)((p[i] << 8) | p[i + 1]);
    if (i < len) s += (uint32_t)(p[i] << 8);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)(~s);
}

static void arp_remember(const uint8_t* ip, const uint8_t* mac) {
    int free_slot = -1;
    for (int i = 0; i < ARP_CACHE; i++) {
        if (arp_cache[i].valid && net_ip_eq(arp_cache[i].ip, ip)) {
            for (int k = 0; k < 6; k++) arp_cache[i].mac[k] = mac[k];
            return;
        }
        if (!arp_cache[i].valid && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) free_slot = 0;   // nessuno libero: si ricicla il primo
    for (int k = 0; k < 4; k++) arp_cache[free_slot].ip[k] = ip[k];
    for (int k = 0; k < 6; k++) arp_cache[free_slot].mac[k] = mac[k];
    arp_cache[free_slot].valid = 1;
}

static const uint8_t* arp_lookup(const uint8_t* ip) {
    for (int i = 0; i < ARP_CACHE; i++)
        if (arp_cache[i].valid && net_ip_eq(arp_cache[i].ip, ip)) return arp_cache[i].mac;
    return 0;
}

// oper 1 = domanda "chi ha questo indirizzo?", 2 = risposta "ce l'ho io"
static void net_send_arp(int oper, const uint8_t* target_ip, const uint8_t* target_mac) {
    if (!net_drv) return;
    net_my_mac_load();

    uint8_t f[42];
    for (int i = 0; i < 6; i++) {
        f[i]     = target_mac ? target_mac[i] : 0xFF;   // senza destinatario: a tutti
        f[6 + i] = net_my_mac[i];
    }
    f[12] = 0x08; f[13] = 0x06;
    f[14] = 0x00; f[15] = 0x01;          // rete Ethernet
    f[16] = 0x08; f[17] = 0x00;          // indirizzi IPv4
    f[18] = 6;    f[19] = 4;
    f[20] = 0x00; f[21] = (uint8_t)oper;
    for (int i = 0; i < 6; i++) f[22 + i] = net_my_mac[i];
    for (int i = 0; i < 4; i++) f[28 + i] = net_my_ip[i];
    for (int i = 0; i < 6; i++) f[32 + i] = target_mac ? target_mac[i] : 0;
    for (int i = 0; i < 4; i++) f[38 + i] = target_ip[i];

    net_drv->send(f, sizeof(f));
}

// Spedisce un pacchetto IP. Se non sappiamo ancora a quale scheda corrisponde
// l'indirizzo, manda la domanda ARP e restituisce 0: chi chiama riprovera'.
static int net_send_ip(const uint8_t* dst_ip, uint8_t proto, const uint8_t* payload, int plen) {
    if (!net_drv || plen < 0 || plen > 1400) return 0;
    net_my_mac_load();

    const uint8_t* dmac = arp_lookup(dst_ip);
    if (!dmac) {
        net_send_arp(1, dst_ip, 0);
        return 0;
    }

    uint8_t* f = net_tx;
    for (int i = 0; i < 6; i++) { f[i] = dmac[i]; f[6 + i] = net_my_mac[i]; }
    f[12] = 0x08; f[13] = 0x00;

    uint8_t* ip = f + 14;
    int total = 20 + plen;
    ip[0] = 0x45;                        // versione 4, intestazione di 20 byte
    ip[1] = 0x00;
    ip[2] = (uint8_t)(total >> 8); ip[3] = (uint8_t)total;
    ip[4] = (uint8_t)(net_ip_id >> 8); ip[5] = (uint8_t)net_ip_id;
    net_ip_id++;
    ip[6] = 0x40; ip[7] = 0x00;          // non frammentare
    ip[8] = 64;                          // vite residue del pacchetto
    ip[9] = proto;
    ip[10] = 0; ip[11] = 0;
    for (int i = 0; i < 4; i++) { ip[12 + i] = net_my_ip[i]; ip[16 + i] = dst_ip[i]; }

    uint16_t ck = net_checksum(ip, 20);
    ip[10] = (uint8_t)(ck >> 8); ip[11] = (uint8_t)ck;

    for (int i = 0; i < plen; i++) ip[20 + i] = payload[i];
    return net_drv->send(f, 14 + total);
}

// ============================================================================
// TCP: client minimale, una connessione per volta
// Basta per parlare con un server HTTP sulla stessa macchina. Non c'e'
// controllo di congestione ne' riordino dei segmenti fuori sequenza: un
// segmento inatteso viene scartato e si rimanda la conferma precedente, cosi'
// l'altro capo lo ritrasmette. Sulla rete virtuale di QEMU, che non perde e
// non riordina, e' piu' che sufficiente; su Internet non basterebbe.
// ============================================================================
#define TH_FIN 0x01
#define TH_SYN 0x02
#define TH_RST 0x04
#define TH_PSH 0x08
#define TH_ACK 0x10

#define TCP_CHIUSA   0
#define TCP_ATTESA   1   // SYN inviato, aspettiamo la risposta
#define TCP_APERTA   2   // connessione stabilita
#define TCP_FINITA   3   // l'altro capo ha chiuso: i dati sono tutti qui
#define TCP_ERRORE   4

#define TCP_MSS      1400
#define TCP_TX_MAX   4096
#define TCP_RX_MAX   16384
#define TCP_RTO      50    // tick prima di ritrasmettere (mezzo secondo)
#define TCP_RETRIES  8

static struct {
    int      state;
    uint8_t  peer_ip[4];
    uint16_t local_port, peer_port;
    uint32_t snd_una;      // primo byte inviato e non ancora confermato
    uint32_t snd_nxt;      // prossima sequenza da usare
    uint32_t data_seq0;    // sequenza del primo byte di dati
    uint32_t rcv_nxt;      // prossimo byte che ci aspettiamo
    uint8_t  tx[TCP_TX_MAX];
    int      tx_len, tx_sent;
    uint32_t t_last;
    int      retries;
} tcp;

static uint8_t  tcp_rx[TCP_RX_MAX];
static int      tcp_rx_len = 0;

// Somma a 16 bit accumulabile su piu' pezzi: serve perche' la somma di
// controllo del TCP copre anche uno pseudo-intestazione che non viene spedita.
static uint32_t net_sum16(uint32_t s, const uint8_t* p, int len) {
    int i = 0;
    for (; i + 1 < len; i += 2) s += (uint32_t)((p[i] << 8) | p[i + 1]);
    if (i < len) s += (uint32_t)(p[i] << 8);
    return s;
}

static uint16_t net_fold(uint32_t s) {
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)(~s);
}

static uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

// Confronto fra sequenze: contano le differenze, non i valori assoluti,
// perche' i numeri di sequenza girano attorno allo zero.
static int seq_gt(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static void tcp_out(uint8_t flags, const uint8_t* data, int dlen) {
    // static: lo stack del kernel e' di 4 KB, e questo buffer da solo ne
    // occuperebbe un terzo abbondante. Non serve che sia rientrante.
    static uint8_t seg[20 + 4 + TCP_MSS];
    int opt = 0;

    if (flags & TH_SYN) {          // nel SYN si dichiara la misura massima accettata
        seg[20] = 2; seg[21] = 4;
        seg[22] = (uint8_t)(TCP_MSS >> 8); seg[23] = (uint8_t)TCP_MSS;
        opt = 4;
    }
    int hdr = 20 + opt;

    seg[0] = (uint8_t)(tcp.local_port >> 8); seg[1] = (uint8_t)tcp.local_port;
    seg[2] = (uint8_t)(tcp.peer_port >> 8);  seg[3] = (uint8_t)tcp.peer_port;
    put32(&seg[4], tcp.snd_nxt);
    put32(&seg[8], (flags & TH_ACK) ? tcp.rcv_nxt : 0);
    seg[12] = (uint8_t)((hdr / 4) << 4);
    seg[13] = flags;

    int win = TCP_RX_MAX - tcp_rx_len;       // quanto spazio ci resta
    if (win < 0) win = 0;
    if (win > 32768) win = 32768;
    seg[14] = (uint8_t)(win >> 8); seg[15] = (uint8_t)win;
    seg[16] = 0; seg[17] = 0;                // somma di controllo, dopo
    seg[18] = 0; seg[19] = 0;

    for (int i = 0; i < dlen; i++) seg[hdr + i] = data[i];
    int total = hdr + dlen;

    // Pseudo-intestazione: indirizzi, protocollo e lunghezza. Non viaggia sulla
    // rete, ma entra nel conto: e' cosi' che il TCP si accorge se un pacchetto
    // e' arrivato all'indirizzo sbagliato.
    uint8_t ph[12];
    for (int i = 0; i < 4; i++) { ph[i] = net_my_ip[i]; ph[4 + i] = tcp.peer_ip[i]; }
    ph[8] = 0; ph[9] = 6;
    ph[10] = (uint8_t)(total >> 8); ph[11] = (uint8_t)total;

    uint16_t ck = net_fold(net_sum16(net_sum16(0, ph, 12), seg, total));
    seg[16] = (uint8_t)(ck >> 8); seg[17] = (uint8_t)ck;

    net_send_ip(tcp.peer_ip, 6, seg, total);
}

// Manda i dati non ancora spediti, a pezzi non piu' grandi di un segmento
static void tcp_push(void) {
    while (tcp.tx_sent < tcp.tx_len) {
        int n = tcp.tx_len - tcp.tx_sent;
        if (n > TCP_MSS) n = TCP_MSS;
        tcp.snd_nxt = tcp.data_seq0 + (uint32_t)tcp.tx_sent;
        tcp_out(TH_ACK | TH_PSH, &tcp.tx[tcp.tx_sent], n);
        tcp.tx_sent += n;
        tcp.snd_nxt = tcp.data_seq0 + (uint32_t)tcp.tx_sent;
    }
    tcp.t_last = system_ticks;
}

int tcp_connect(const uint8_t* ip, uint16_t port) {
    if (!net_drv) return 0;
    for (int i = 0; i < 4; i++) tcp.peer_ip[i] = ip[i];
    tcp.peer_port  = port;
    tcp.local_port = (uint16_t)(40000 + (system_ticks & 0x3FFF));
    tcp.snd_nxt    = (system_ticks * 2654435761u) | 1;   // sequenza iniziale
    tcp.snd_una    = tcp.snd_nxt;
    tcp.rcv_nxt    = 0;
    tcp.tx_len = 0; tcp.tx_sent = 0;
    tcp.retries = 0;
    tcp_rx_len = 0;
    tcp.state = TCP_ATTESA;

    tcp_out(TH_SYN, 0, 0);
    tcp.snd_nxt++;                     // il SYN occupa una sequenza
    tcp.t_last = system_ticks;
    return 1;
}

// Mette i dati in coda. Vengono spediti appena la connessione e' aperta.
int tcp_send(const char* data, int len) {
    if (tcp.state != TCP_ATTESA && tcp.state != TCP_APERTA) return 0;
    if (len > TCP_TX_MAX) return 0;
    for (int i = 0; i < len; i++) tcp.tx[i] = (uint8_t)data[i];
    tcp.tx_len = len;
    tcp.tx_sent = 0;
    if (tcp.state == TCP_APERTA) {
        tcp.data_seq0 = tcp.snd_nxt;
        tcp_push();
    }
    return 1;
}

static void net_rx_tcp(const uint8_t* t, int len, const uint8_t* src_ip) {
    if (len < 20 || tcp.state == TCP_CHIUSA) return;

    uint16_t sport = (uint16_t)((t[0] << 8) | t[1]);
    uint16_t dport = (uint16_t)((t[2] << 8) | t[3]);
    if (dport != tcp.local_port || sport != tcp.peer_port || !net_ip_eq(src_ip, tcp.peer_ip)) return;

    uint32_t seq = be32(&t[4]);
    uint32_t ack = be32(&t[8]);
    int hdr = (t[12] >> 4) * 4;
    uint8_t fl = t[13];
    if (hdr < 20 || hdr > len) return;

    const uint8_t* data = t + hdr;
    int dlen = len - hdr;

    if (fl & TH_RST) { tcp.state = TCP_ERRORE; return; }

    // Stretta di mano: al SYN+ACK rispondiamo con la conferma e partiamo
    if (tcp.state == TCP_ATTESA) {
        if ((fl & (TH_SYN | TH_ACK)) == (TH_SYN | TH_ACK) && ack == tcp.snd_nxt) {
            tcp.rcv_nxt = seq + 1;
            tcp.snd_una = ack;
            tcp.state   = TCP_APERTA;
            tcp_out(TH_ACK, 0, 0);
            if (tcp.tx_len > 0 && tcp.tx_sent == 0) {
                tcp.data_seq0 = tcp.snd_nxt;
                tcp_push();
            }
        }
        return;
    }

    if ((fl & TH_ACK) && seq_gt(ack, tcp.snd_una)) {
        tcp.snd_una = ack;
        tcp.retries = 0;
        tcp.t_last = system_ticks;
    }

    if (dlen > 0) {
        if (seq == tcp.rcv_nxt) {
            for (int i = 0; i < dlen && tcp_rx_len < TCP_RX_MAX; i++)
                tcp_rx[tcp_rx_len++] = data[i];
            tcp.rcv_nxt += (uint32_t)dlen;
        }
        // In sequenza o no, si conferma: se no, la conferma ripetuta fa
        // ritrasmettere all'altro capo il pezzo che ci manca.
        tcp_out(TH_ACK, 0, 0);
    }

    if ((fl & TH_FIN) && seq + (uint32_t)dlen == tcp.rcv_nxt) {
        tcp.rcv_nxt++;                    // anche il FIN occupa una sequenza
        tcp_out(TH_ACK | TH_FIN, 0, 0);
        tcp.snd_nxt++;
        tcp.state = TCP_FINITA;
    }
}

// Ritrasmissione: se dopo mezzo secondo non e' arrivata conferma, si rimanda.
static void tcp_tick(void) {
    if (tcp.state != TCP_ATTESA && tcp.state != TCP_APERTA) return;

    // Se tutto quello che abbiamo mandato e' gia' stato confermato non c'e'
    // niente da ritrasmettere: stiamo solo aspettando che parli l'altro capo,
    // e puo' metterci minuti. Contare tentativi qui farebbe cadere la
    // connessione mentre il modello sta ancora pensando.
    if (tcp.state == TCP_APERTA && !seq_gt(tcp.snd_nxt, tcp.snd_una)) {
        tcp.t_last = system_ticks;
        tcp.retries = 0;
        return;
    }

    if (system_ticks - tcp.t_last < TCP_RTO) return;

    if (tcp.retries >= TCP_RETRIES) { tcp.state = TCP_ERRORE; return; }
    tcp.retries++;
    tcp.t_last = system_ticks;

    if (tcp.state == TCP_ATTESA) {
        tcp.snd_nxt = tcp.snd_una;
        tcp_out(TH_SYN, 0, 0);
        tcp.snd_nxt++;
    } else if (seq_gt(tcp.snd_nxt, tcp.snd_una)) {
        // Si riparte dal primo byte non confermato
        tcp.tx_sent = (int)(tcp.snd_una - tcp.data_seq0);
        if (tcp.tx_sent < 0 || tcp.tx_sent > tcp.tx_len) tcp.tx_sent = 0;
        tcp_push();
    }
}
// Butta via i primi n byte gia' letti: senza questo il buffer di ricezione
// si riempirebbe e le risposte lunghe verrebbero troncate.
void tcp_rx_consume(int n) {
    if (n <= 0) return;
    if (n > tcp_rx_len) n = tcp_rx_len;
    for (int i = n; i < tcp_rx_len; i++) tcp_rx[i - n] = tcp_rx[i];
    tcp_rx_len -= n;
}
int tcp_state(void)   { return tcp.state; }
int tcp_rx_size(void) { return tcp_rx_len; }
const char* tcp_rx_data(void) { return (const char*)tcp_rx; }

static void net_rx_arp(const uint8_t* f, int n) {
    if (n < 42) return;
    int oper = (f[20] << 8) | f[21];
    const uint8_t* sender_mac = &f[22];
    const uint8_t* sender_ip  = &f[28];
    const uint8_t* target_ip  = &f[38];

    arp_remember(sender_ip, sender_mac);          // vale sia per domande sia per risposte

    if (oper == 1 && net_ip_eq(target_ip, net_my_ip))
        net_send_arp(2, sender_ip, sender_mac);   // cercano noi: rispondiamo
}

static void net_rx_icmp(const uint8_t* ip, int iplen, const uint8_t* src_ip) {
    if (iplen < 8) return;
    uint8_t type = ip[0];

    if (type == 8) {                              // ci stanno pingando: rispondiamo
        static uint8_t rep[1400];
        int n = iplen < 1400 ? iplen : 1400;
        for (int i = 0; i < n; i++) rep[i] = ip[i];
        rep[0] = 0;                               // tipo: risposta
        rep[2] = 0; rep[3] = 0;
        uint16_t ck = net_checksum(rep, n);
        rep[2] = (uint8_t)(ck >> 8); rep[3] = (uint8_t)ck;
        net_send_ip(src_ip, 1, rep, n);
    }
    else if (type == 0) {                         // e' la risposta al nostro ping
        uint16_t id = (uint16_t)((ip[4] << 8) | ip[5]);
        if (id == ping_id) {
            ping_ok = 1;
            ping_ticks = system_ticks - ping_t0;
        }
    }
}

static void net_rx_ip(const uint8_t* f, int n) {
    const uint8_t* ip = f + 14;
    if (n < 34 || (ip[0] >> 4) != 4) return;

    int ihl = (ip[0] & 0x0F) * 4;
    int total = (ip[2] << 8) | ip[3];
    if (ihl < 20 || total < ihl || 14 + total > n) return;
    if (!net_ip_eq(&ip[16], net_my_ip)) return;   // non e' per noi

    const uint8_t* payload = ip + ihl;
    int plen = total - ihl;

    if (ip[9] == 1)      net_rx_icmp(payload, plen, &ip[12]);
    else if (ip[9] == 6) net_rx_tcp(payload, plen, &ip[12]);
}

// Smaltisce i pacchetti arrivati. Il tetto di sedici per giro evita che una
// raffica di traffico faccia aspettare la grafica.
void net_poll(void) {
    if (!net_drv) return;
    tcp_tick();                 // ritrasmissioni e scadenze
    static uint8_t buf[1600];
    for (int guard = 0; guard < 16; guard++) {
        int n = net_drv->receive(buf, sizeof(buf));
        if (n <= 0) return;
        if (n < 14) continue;
        uint16_t et = (uint16_t)((buf[12] << 8) | buf[13]);
        if (et == 0x0806)      net_rx_arp(buf, n);
        else if (et == 0x0800) net_rx_ip(buf, n);
    }
}


// Prova della pila completa: una richiesta HTTP a Ollama sul Mac.
// "Connection: close" chiede al server di chiudere appena ha finito: cosi'
// sappiamo che la risposta e' completa senza doverne interpretare la lunghezza.
void net_http_test(void) {
    if (!net_drv) { print_term("Network: no driver loaded."); return; }

    if (!tcp_connect(net_gw_ip, 11434)) { print_term("http: connection not started."); return; }
    print_term("http: connecting to 10.0.2.2:11434 ...");

    uint32_t t0 = system_ticks;
    while (system_ticks - t0 < 300 && tcp_state() == TCP_ATTESA) { net_poll(); }

    if (tcp_state() != TCP_APERTA) {
        print_term("http: no answer (is Ollama running on the Mac?)");
        return;
    }

    // La lunghezza si conta, non si scrive a mano: un byte in piu' o in meno
    // manderebbe spazzatura in coda alla richiesta.
    const char* req = "GET / HTTP/1.1\r\nHost: 10.0.2.2:11434\r\nConnection: close\r\n\r\n";
    int rl = 0; while (req[rl]) rl++;
    tcp_send(req, rl);

    t0 = system_ticks;
    while (system_ticks - t0 < 1000 && tcp_state() == TCP_APERTA) { net_poll(); }

    int n = tcp_rx_size();
    if (n <= 0) { print_term("http: no data received."); return; }

    // Stampa la risposta riga per riga, saltando i ritorni a capo
    const char* d = tcp_rx_data();
    char line[128];
    int k = 0;
    for (int i = 0; i < n; i++) {
        char c = d[i];
        if (c == '\n' || k >= 120) {
            line[k] = '\0';
            print_term(line);
            k = 0;
            if (c != '\n') i--;
        } else if (c != '\r') {
            line[k++] = c;
        }
    }
    if (k > 0) { line[k] = '\0'; print_term(line); }
}

// Comando ping: manda una domanda e aspetta la risposta, con un tetto di due
// secondi. E' l'unico punto bloccante, ed e' accettabile perche' lo chiede
// l'utente dal terminale.
void net_ping(void) {
    if (!net_drv) { print_term("Network: no driver loaded."); return; }
    net_my_mac_load();

    // Prima serve l'indirizzo fisico del destinatario
    if (!arp_lookup(net_gw_ip)) {
        net_send_arp(1, net_gw_ip, 0);
        uint32_t t = system_ticks;
        while (system_ticks - t < 100 && !arp_lookup(net_gw_ip)) net_poll();
        if (!arp_lookup(net_gw_ip)) { print_term("ping: 10.0.2.2 does not answer ARP."); return; }
    }

    uint8_t echo[40];
    ping_seq++;
    echo[0] = 8; echo[1] = 0;                     // domanda di eco
    echo[2] = 0; echo[3] = 0;
    echo[4] = (uint8_t)(ping_id >> 8); echo[5] = (uint8_t)ping_id;
    echo[6] = (uint8_t)(ping_seq >> 8); echo[7] = (uint8_t)ping_seq;
    for (int i = 8; i < 40; i++) echo[i] = (uint8_t)('a' + (i % 23));
    uint16_t ck = net_checksum(echo, 40);
    echo[2] = (uint8_t)(ck >> 8); echo[3] = (uint8_t)ck;

    ping_ok = 0;
    ping_t0 = system_ticks;
    if (!net_send_ip(net_gw_ip, 1, echo, 40)) { print_term("ping: send failed."); return; }

    while (system_ticks - ping_t0 < 200 && !ping_ok) net_poll();

    if (!ping_ok) { print_term("ping: no answer from 10.0.2.2."); return; }

    char s[64];
    int k = 0;
    const char* a = "ping: answer from 10.0.2.2 in ";
    while (*a) s[k++] = *a++;
    uint32_t ms = ping_ticks * 10;                // il timer batte ogni 10 ms
    if (ms == 0) {
        const char* b = "less than 10 ms";
        while (*b) s[k++] = *b++;
    } else {
        char d[12];
        int j = 0;
        do { d[j++] = (char)('0' + ms % 10); ms /= 10; } while (ms && j < 10);
        while (j) s[k++] = d[--j];
        s[k++] = ' '; s[k++] = 'm'; s[k++] = 's';
    }
    s[k] = '\0';
    print_term(s);
}

// ==========================================
// KERNEL (MAIN)
// ==========================================

// Turning off. First the ACPI way, with what acpi_init read from the
// firmware's tables (acpi.c): that is how a real PC turns itself off. If
// that is not there, the well-known ports of the virtual machines. If we
// are still here, the classic screen, and the CPU stops: the user turns the
// computer off with the button.
static void system_shutdown(void) {
    acpi_poweroff();
    outw(0x604, 0x2000);    // QEMU, recent machines
    outw(0xB004, 0x2000);   // Bochs and older QEMU
    outw(0x4004, 0x3400);   // VirtualBox

    // Still here: the machine did not turn itself off
    for (int i = 0; i < fb_width * fb_height; i++) backbuffer[i] = 0xFF000000;
    const char* msg = "You can now turn off the computer.";
    int tw = get_prop_string_width_bold(msg);
    draw_prop_string_bold(msg, (fb_width - tw) / 2, fb_height / 2 - 8, 0xFFF5A623);
    swap_buffers();
    asm volatile("cli");
    while (1) asm volatile("hlt");
}


// Riga di comando di avvio (multiboot, campo cmdline): in QEMU arriva da
// -append. Si copia subito, prima che qualcuno riusi la memoria bassa.
static char boot_cmdline[128];


static void boot_read_cmdline(uint32_t magic, uint32_t mbi) {
    boot_cmdline[0] = '\0';
    if (magic != 0x2BADB002 || mbi == 0) return;     // non avviati da multiboot
    uint32_t flags = *(uint32_t*)mbi;
    if (!(flags & 0x04)) return;                      // bit 2: c'e' la cmdline
    const char* src = (const char*)*(uint32_t*)(mbi + 16);
    int i = 0;
    while (src[i] && i < (int)sizeof(boot_cmdline) - 1) { boot_cmdline[i] = src[i]; i++; }
    boot_cmdline[i] = '\0';
}

// 1 se la riga di comando contiene la parola cercata (per esempio
// "screen=bios")
static int boot_has(const char* word) {
    for (int i = 0; boot_cmdline[i]; i++) {
        int k = 0;
        while (word[k] && boot_cmdline[i + k] == word[k]) k++;
        if (!word[k]) return 1;
    }
    return 0;
}

// ============================================================================
// LA MEMORIA COME LA DESCRIVE GRUB
// Il caricatore passa la mappa della memoria fisica (quali zone sono RAM e
// quali sono riservate: BIOS, ACPI, schede) e i moduli che ha caricato (il
// disco, disk.img). Tutto si copia subito, prima di toccare la memoria: le
// informazioni di GRUB possono stare ovunque, anche dove andra' lo heap.
// ============================================================================
#define BOOT_MMAP_MAX 32
typedef struct { uint32_t base, fine; uint32_t tipo; } boot_zona_t;   // [base, fine)
static boot_zona_t boot_zone[BOOT_MMAP_MAX];
static int boot_nzone = 0;
static uint32_t boot_mem_upper_kb = 0;         // la RAM sopra 1 MB (flag bit 0)

#define BOOT_MOD_MAX 4
typedef struct { uint32_t inizio, fine; char nome[32]; } boot_modulo_t;
static boot_modulo_t boot_moduli[BOOT_MOD_MAX];
static int boot_nmoduli = 0;

static void boot_read_memory(uint32_t magic, uint32_t mbi) {
    if (magic != 0x2BADB002 || mbi == 0) return;
    uint32_t flags = *(uint32_t*)mbi;
    if (flags & 0x01) boot_mem_upper_kb = *(uint32_t*)(mbi + 8);
    if (flags & 0x40) {                         // bit 6: la mappa
        uint32_t len = *(uint32_t*)(mbi + 44), addr = *(uint32_t*)(mbi + 48);
        uint32_t p = addr;
        while (p + 24 <= addr + len && boot_nzone < BOOT_MMAP_MAX) {
            uint32_t size   = *(uint32_t*)p;    // non conta se stesso
            uint32_t base   = *(uint32_t*)(p + 4),  base_hi = *(uint32_t*)(p + 8);
            uint32_t lung   = *(uint32_t*)(p + 12), lung_hi = *(uint32_t*)(p + 16);
            uint32_t tipo   = *(uint32_t*)(p + 20);
            p += size + 4;
            if (base_hi) continue;              // sopra i 4 GB: non ci arriviamo
            uint32_t fine = (lung_hi || base + lung < base) ? 0xFFFFF000u : base + lung;
            boot_zone[boot_nzone].base = base;
            boot_zone[boot_nzone].fine = fine;
            boot_zone[boot_nzone].tipo = tipo;  // 1 = RAM libera
            boot_nzone++;
        }
    }
    if (flags & 0x08) {                         // bit 3: i moduli
        uint32_t n = *(uint32_t*)(mbi + 20), addr = *(uint32_t*)(mbi + 24);
        for (uint32_t i = 0; i < n && boot_nmoduli < BOOT_MOD_MAX; i++) {
            uint32_t* m = (uint32_t*)(addr + i * 16);
            boot_modulo_t* d = &boot_moduli[boot_nmoduli++];
            d->inizio = m[0];
            d->fine = m[1];
            const char* nm = (const char*)m[2];
            int k = 0;
            while (nm && nm[k] && k < 31) { d->nome[k] = nm[k]; k++; }
            d->nome[k] = '\0';
        }
    }
}

static int boot_ram_usabile(void) { return boot_nzone > 0; }

// La RAM installata, in MB: la fine della zona di RAM piu' alta (la mappa),
// oppure 1 MB + mem_upper; 0 se GRUB non ha detto niente (allora il CMOS)
static uint32_t boot_ram_mb(void) {
    uint32_t top = 0;
    for (int i = 0; i < boot_nzone; i++)
        if (boot_zone[i].tipo == 1 && boot_zone[i].fine > top) top = boot_zone[i].fine;
    if (top) return (top + 0xFFFFF) >> 20;
    if (boot_mem_upper_kb) return 1 + boot_mem_upper_kb / 1024;
    return 0;
}

// Segna le pagine di [a, b) libere (occupato 0) od occupate, solo dentro la
// zona dell'allocatore
static void pfa_segna(uint32_t a, uint32_t b, int occupato) {
    uint32_t fine = pfa_start_addr + pfa_total_memory;
    if (a < pfa_start_addr) a = pfa_start_addr;
    if (b > fine) b = fine;
    if (occupato) { a &= ~0xFFFu; b = (b + 0xFFF) & ~0xFFFu; }      // tutta la pagina
    else          { a = (a + 0xFFF) & ~0xFFFu; b &= ~0xFFFu; }      // solo pagine intere
    for (uint32_t x = a; x < b; x += 4096) {
        uint32_t f = (x - pfa_start_addr) / 4096;
        if (occupato) pfa_bitmap[f / 32] |= (1u << (f % 32));
        else          pfa_bitmap[f / 32] &= ~(1u << (f % 32));
    }
}

// Dopo init_pfa: liberate le zone di RAM della mappa, poi riservati i moduli
static void boot_pfa_zone(void) {
    for (int i = 0; i < boot_nzone; i++)
        if (boot_zone[i].tipo == 1) pfa_segna(boot_zone[i].base, boot_zone[i].fine, 0);
    for (int i = 0; i < boot_nzone; i++)        // una zona riservata dentro una libera vince
        if (boot_zone[i].tipo != 1) pfa_segna(boot_zone[i].base, boot_zone[i].fine, 1);
    for (int i = 0; i < boot_nmoduli; i++) pfa_segna(boot_moduli[i].inizio, boot_moduli[i].fine, 1);
    pfa_riservati = 0;
    for (uint32_t f = 0; f < pfa_max_frames; f++)
        if (pfa_bitmap[f / 32] & (1u << (f % 32))) pfa_riservati++;
}

// Copia n byte da src a dst, anche se le due zone si sovrappongono
static void boot_sposta(uint8_t* dst, const uint8_t* src, uint32_t n) {
    if (dst < src) { for (uint32_t i = 0; i < n; i++) dst[i] = src[i]; }
    else           { for (uint32_t i = n; i > 0; i--) dst[i - 1] = src[i - 1]; }
}

// GRUB mette i moduli subito dopo il kernel: li' andranno lo heap DMA (da 8
// MB), lo heap (da 16 a 32 MB) e le pagine delle app, e il disco verrebbe
// sovrascritto. Prima di tutto, quindi, ogni modulo si sposta in cima alla
// RAM usabile sotto PFA_LIMITE (dove il kernel lo vede), e poi init_pfa non
// lo dara' a nessuno. Restituisce 0 se un modulo non ha trovato posto.
static int boot_sposta_moduli(void) {
    int ok = 1;
    uint32_t tetto = PFA_LIMITE;
    // Senza mappa, una sola zona: da 1 MB a 1 MB + mem_upper
    if (!boot_nzone && boot_mem_upper_kb) {
        boot_zone[0].base = 0x100000;
        boot_zone[0].fine = 0x100000 + boot_mem_upper_kb * 1024;
        boot_zone[0].tipo = 1;
        boot_nzone = 1;
    }
    for (int m = boot_nmoduli - 1; m >= 0; m--) {
        boot_modulo_t* mod = &boot_moduli[m];
        uint32_t size = mod->fine - mod->inizio;
        uint32_t meglio = 0;
        for (int i = 0; i < boot_nzone; i++) {
            if (boot_zone[i].tipo != 1) continue;
            uint32_t f = boot_zone[i].fine < tetto ? boot_zone[i].fine : tetto;
            uint32_t b = boot_zone[i].base > pfa_start_addr ? boot_zone[i].base : pfa_start_addr;
            if (f < size || f - size < b) continue;
            uint32_t dst = (f - size) & ~0xFFFu;
            if (dst >= b && dst > meglio) meglio = dst;
        }
        if (!meglio) { ok = 0; continue; }
        if (meglio != mod->inizio)
            boot_sposta((uint8_t*)meglio, (const uint8_t*)mod->inizio, size);
        mod->inizio = meglio;
        mod->fine = meglio + size;
        tetto = meglio;                          // il prossimo va sotto
    }
    return ok;
}

// Il modulo con quel nome (per il disco: "disk.img"): 1 e la sua zona, 0 se
// GRUB non l'ha caricato
static int boot_modulo(const char* nome, uint32_t* inizio, uint32_t* fine) {
    for (int i = 0; i < boot_nmoduli; i++) {
        int k = 0;
        while (nome[k] && boot_moduli[i].nome[k] == nome[k]) k++;
        if (!nome[k] && !boot_moduli[i].nome[k]) {
            *inizio = boot_moduli[i].inizio;
            *fine = boot_moduli[i].fine;
            return 1;
        }
    }
    return 0;
}

// "screen=WxH" nella riga di comando: la misura per la scheda Bochs.
// Any size from 640 x 480 to SCREEN_MAX.
static void boot_schermo(int* w, int* h) {
    const char* k = "screen=";
    for (int i = 0; boot_cmdline[i]; i++) {
        int j = 0;
        while (k[j] && boot_cmdline[i + j] == k[j]) j++;
        if (k[j]) continue;
        const char* p = boot_cmdline + i + j;
        int a = 0, b = 0;
        while (*p >= '0' && *p <= '9') a = a * 10 + (*p++ - '0');
        if (*p++ != 'x') return;
        while (*p >= '0' && *p <= '9') b = b * 10 + (*p++ - '0');
        if (a >= 640 && a <= SCREEN_MAX && b >= 480 && b <= SCREEN_MAX) { *w = a; *h = b; }
        return;
    }
}

// The configuration files (config.c), right after the disk is mounted: the
// computer's screen size (unless the boot line chose one with screen=...)
// and the system's theme. dmesg says which computer and which file.
static void config_at_boot(void) {
    machine_detect();
    char m[160], v[64];
    int k = 0;
    const char* a = "Machine: ";
    while (*a) m[k++] = *a++;
    for (a = machine_description(); *a && k < 100; ) m[k++] = *a++;
    m[k] = '\0';
    print_term(m);
    k = 0;
    a = "Its settings: ";
    while (*a) m[k++] = *a++;
    for (a = machine_config_file(); *a && k < 155; ) m[k++] = *a++;
    m[k] = '\0';
    print_term(m);
    if (!boot_has("screen=") && config_get(CONFIG_MACHINE, "screen", v, sizeof(v))) {
        int w = 0, h = 0;
        const char* p = v;
        while (*p >= '0' && *p <= '9') w = w * 10 + (*p++ - '0');
        if (*p == 'x') { p++; while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0'); }
        if (w && h && (w != fb_width || h != fb_height)) {
            if (video_imposta(w, h) == 0) { draw_bootscreen_background(); print_term("Screen size from the computer's settings"); }
            else print_term("WARNING: the screen size in the computer's settings is not available");
        }
    }
    // The keyboard layout of this computer
    if (config_get(CONFIG_MACHINE, "keyboard", v, sizeof(v)) && keymap_set(v) < 0)
        print_term("WARNING: the keyboard layout in the computer's settings is unknown");
    k = 0;
    a = "Keyboard: ";
    while (*a) m[k++] = *a++;
    for (a = keymap_name(keymap_current()); *a && k < 100; ) m[k++] = *a++;
    m[k] = '\0';
    print_term(m);
    if (config_get(CONFIG_SYSTEM, "theme", v, sizeof(v)) && v[0] == '/') {
        int i = 0;
        while (v[i] && i < 63) { current_theme[i] = v[i]; i++; }
        current_theme[i] = '\0';
    }
}

// The main loop had nothing to do. If an app can run, it gets the rest of
// the kernel's turn at once (int 0x81); if nobody can, the CPU sleeps until
// the next interrupt (the timer, the mouse, the network card). Before, the
// loop spun through its whole turn, every turn: a third of the CPU with the
// desktop and one app open, and the mouse waiting behind it.
static int idle_spin = 0;            // "idle=spin" on the boot line: the old way, to compare
static uint32_t mouse_polled = 0;    // mouse bytes the main loop read itself (procdump)
static uint8_t mouse_seen[16];       // the last mouse bytes, and the last packet (procdump)
static uint32_t mouse_seen_n = 0;
static int mouse_last_dx, mouse_last_dy, mouse_last_b, mouse_packets;

// The main loop holds the kernel's lock while it works, and a spinlock is
// not fair: letting it go for an instant and taking it back at the next
// turn, the main loop always won, and a processor waiting in k_take for a
// page fault or a syscall could wait for ever. In a UTM machine the mouse
// sent bytes all the time with no IRQ 12, the main loop never rested, and
// the desktop on the other processor stayed at "Preparing the desktop..."
// (06-12-2026). So at every busy turn, if some processor is waiting, the
// lock goes to it: the main loop waits (a bounded while) until another has
// taken it, then queues for it like everyone else.
static void kernel_share_lock(void) {
    if (!klock_wanted) return;
    asm volatile("cli");
    k_drop();
    for (int i = 0; i < 200000 && klock_wanted && !klock; i++) asm volatile("pause");
    k_take();
    asm volatile("sti");
}

static void kernel_rest(void) {
    if (idle_spin) return;
    // An app this processor could run (not one already running on another)
    if (work_waiting()) {
        asm volatile("int $0x81");
        return;
    }
    // Asleep, the lock goes: the other processors may need the kernel.
    // sti;hlt cannot be split by an interrupt: one that comes after the
    // cli finds the processor already in hlt, and wakes it.
    kernel_idle = 1;
    cpus_k[0].halted = 1;
    asm volatile("cli");
    k_drop();
    asm volatile("sti; hlt; cli");       // k_take with interrupts off (see k_take)
    k_take();                            // the interrupt that woke us may have it already
    asm volatile("sti");
    cpus_k[0].halted = 0;
    kernel_idle = 0;
}

// ----------------------------------------------------------------------------
// A processor other than the first joins (from smp.c's ap_main, on its own
// stack, interrupts off): its page directory (the kernel's part copied from
// the first's, the apps' zone empty), its TSS, its idle slot, its timer.
// Then this is its idle loop: an app to run, or sleep until an interrupt.
// ----------------------------------------------------------------------------
void ap_enter(int me) {
    cpu_t* c = &cpus_k[me];
    int idle = PID_IDLE + me;
    for (int i = 0; i < 1024; i++) ap_pd[me][i] = page_directory[i];
    for (int i = 0; i < USER_PDES; i++) ap_pd[me][USER_PDE0 + i] = 0;
    asm volatile("mov %0, %%cr3" : : "r"(ap_pd[me]));
    c->pd = ap_pd[me];
    c->pid = idle;
    c->space_pid = 0;
    k_take();                            // the GDT and the tables are shared
    ap_tss_load(me);
    cur_tss = c->tss;
    uint32_t esp;
    asm volatile("mov %%esp, %0" : "=r"(esp));
    PROC(idle).active = 1;
    PROC(idle).on_cpu = me + 1;
    PROC(idle).stack_base = (esp & ~0xFFFu) - PROC_STACK_SIZE + 4096;
    const char* nm = "idle";
    for (int k = 0; k < 5; k++) PROC(idle).name[k] = nm[k];
    fpu_state_clean(idle);
    asm volatile("frstor %0" : : "m"(PROC(idle).fpu));
    c->online = 1;
    cpus_up++;
    smp_timer_start(AP_TIMER_VECTOR);
    for (;;) {
        if (work_waiting()) { asm volatile("int $0x81"); continue; }
        c->halted = 1;
        asm volatile("cli");
        k_drop();
        asm volatile("sti; hlt; cli");
        k_take();
        c->halted = 0;
    }
}

// magic e mbi li passa boot.S: sono eax ed ebx come li lascia il caricatore
void kernel_main(uint32_t magic, uint32_t mbi) {
    serial_init();                      // the log on COM1 too, from the first line
    boot_read_cmdline(magic, mbi);
    idle_spin = boot_has("idle=spin");
    // La memoria e i moduli di GRUB si leggono e si mettono al sicuro per
    // primi, prima che lo heap e il resto scrivano sopra
    boot_read_memory(magic, mbi);
    int moduli_ok = boot_sposta_moduli();
    

    // 1. Accendiamo SOLO la scheda video (o prendiamo quella accesa da GRUB)
    init_graphics(magic, mbi);
    video_init();                       // for now only the boot size: the drivers are on the disk
    int video_al_pannello = 0;          // set once the video driver turns the panel's size on

    // --- FASE 1: MEMORIA ---
    // (before drawing anything: the kernel's drawing buffers are made at the
    // screen's size, which may be larger than the first heap, 29-11-2026)
    init_paging();
    fb_write_combining();               // the screen's memory, fast to write (PAT)
    init_heap();
    init_dma_heap();

    // La RAM: dalla mappa di GRUB; senza, dal CMOS (che pero' c'e' solo in
    // QEMU e Bochs: su un PC vero quei registri dicono altro)
    uint32_t detected_ram = boot_ram_mb();
    if (!detected_ram) detected_ram = detect_system_ram();
    init_pfa(detected_ram);
    if (boot_ram_usabile()) boot_pfa_zone();
    user_layout_init();                 // how big each app's space is (the devices' addresses)
    screen_buffers(fb_width, fb_height);   // the drawing buffer and its mirror

    // 2. Dipingiamo lo schermo di Azzurro per la Boot Screen Grafica
    draw_bootscreen_background();
    bootscreen_status("Starting III-Millennium...");
    bootscreen_status("Memory and paging... [OK]");

    // --- FASE 2: CORE KERNEL ---
    init_gdt();
    init_idt();
    bootscreen_status("x86 protected mode... [OK]");

    // --- FASE 3: HARDWARE E CONTROLLER ---
    mouse_init();
    init_pic();
    init_pit(100);

    
    // =======================================================
    // ACCENSIONE PRECOCE DEL MOTORE DEL TEMPO
    // Registriamo il Kernel nello Scheduler per evitare crash, 
    // e accendiamo gli interrupt hardware fin da ora
    // =======================================================
    PROC(0).active = 1;
    PROC(0).on_cpu = 1;         // on the first processor, holding the kernel lock
    asm volatile("sti"); 

    
    bootscreen_status("I/O devices... [OK]");

    // --- PHASE 4: DISKS AND FILE SYSTEM ---
    // The disk in memory first (GRUB's disk.img module), then the ATA disks
    // ("disks=off" skips them: a way out for a controller that misbehaves),
    // their partitions, and the root volume among them (root_choose)
    uint32_t rd_start = 0, rd_end = 0;
    if (boot_modulo("disk.img", &rd_start, &rd_end) && rd_end - rd_start >= 2048)
        disk_add_ram((uint8_t*)rd_start, (rd_end - rd_start) / 512);
    if (!boot_has("disks=off")) ata_probe_all();
    for (int i = 0; i < disk_count; i++) part_scan(i);
    root_choose();
    if (root_disk >= 0) {
        bootscreen_status(disks[root_disk].type == DISK_RAM ? "Disk in memory (disk.img from GRUB)... [OK]"
                                                            : "Hard disk... [OK]");
        if (ext2_mount(root_disk, root_start, root_sectors)) {
            // The image in memory was written by tools on another computer:
            // its free counters are checked against the bitmaps
            if (disks[root_disk].type == DISK_RAM && ext2v_recount(&ext2_root))
                print_term("ext2: free block and inode counters fixed");
            // The video driver for this card (/system/drivers/video), as
            // soon as the disk is there. On a laptop the BIOS often does not
            // offer the panel's own size (the Eee PC: only 800x600,
            // stretched): if the driver knows it, it is turned on now and the
            // boot screen drawn again. "screen=bios" (an item of GRUB's menu)
            // keeps the BIOS's mode: the way out if on a new machine the
            // switch went wrong.
            init_driver_api();
            video_load_drivers();
            if (video_drv && video_drv->panel_w && !boot_has("screen=bios") &&
                (fb_width != video_drv->panel_w || fb_height != video_drv->panel_h) &&
                video_imposta(video_drv->panel_w, video_drv->panel_h) == 0) {
                video_al_pannello = 1;
                draw_bootscreen_background();
            }
            config_at_boot();
            acpi_init();                // before any app: the tables may lie in the apps' zone
            smp_init(!boot_has("smp=off"));   // the other processors, from the MADT
#ifdef IRQ_TEST
            asm volatile("int $0x27; int $0x2F; int $0x23");   // as the PIC would: spurious 7 and 15, an IRQ 3
#endif
            if (load_bootscreen_logo()) draw_bootscreen_background();
            bootscreen_status("Mounting the ext2 file system... [OK]");
        } else {
            bootscreen_status("ERROR: ext2 superblock not found!");
        }
    } else {
        bootscreen_status("ERROR: no disk with the system on it!");
    }


    // No more waiting on purpose (26-11-2026: 2 + 5 seconds of timers):
    // this message stays on the screen while the desktop gets ready. The
    // console that starts it does not show itself at boot (terminal.c,
    // console_main), and the desktop shows its first frame only when it
    // is complete: the boot screen goes when the desktop is really there.
    bootscreen_status("Preparing the desktop...");


    // (the logo's pixels stay: the boot screen is drawn again if the console
    // has to start over, or the screen changes size before the desktop)


    // Prepariamo il "Dizionario" per i Moduli esterni
    init_driver_api();

    // I messaggi d'avvio vanno nel registro del kernel (comando dmesg)
    print_term("Operating system started.");
    {
        // Lo schermo: misura e da dove viene
        char m[96], n[16];
        int k = 0;
        const char* a = "Screen: ";
        while (*a) m[k++] = *a++;
        itoa((uint32_t)fb_width, n);  for (char* c = n; *c; c++) m[k++] = *c;
        m[k++] = 'x';
        itoa((uint32_t)fb_height, n); for (char* c = n; *c; c++) m[k++] = *c;
        a = video_da_grub ? " from GRUB, at " : " QEMU Bochs card, at ";
        while (*a) m[k++] = *a++;
        itoa_hex((uint32_t)fb, n);    for (char* c = n; *c; c++) m[k++] = *c;
        a = ", rows of ";
        while (*a) m[k++] = *a++;
        itoa((uint32_t)(fb_pitch ? fb_pitch : fb_width), n); for (char* c = n; *c; c++) m[k++] = *c;
        a = " pixels";
        while (*a) m[k++] = *a++;
        m[k] = '\0';
        print_term(m);
    }
    {
        // Le misure possibili, e per una Intel i registri letti (per capire
        // cosa succede su una macchina vera)
        char m[100], n[16];
        int k = 0;
        if (video_al_pannello) print_term("Screen set to the panel size (screen=bios to avoid it)");
        print_term(fb_page_flags ? "Screen memory: write-combining (PAT)" : "Screen memory: as the BIOS left it (no PAT)");
        const char* a = video_drv ? "Video: " : "Video: no driver for this card, only the boot size: ";
        while (*a) m[k++] = *a++;
        if (video_drv) {
            for (const char* c = video_drv->name; *c && k < 60; c++) m[k++] = *c;
            a = ", sizes: ";
            while (*a) m[k++] = *a++;
        }
        for (int i = 0; i < video_nmodi && k < 80; i++) {
            if (i) m[k++] = ' ';
            itoa((uint32_t)video_modi_w[i], n); for (char* c = n; *c; c++) m[k++] = *c;
            m[k++] = 'x';
            itoa((uint32_t)video_modi_h[i], n); for (char* c = n; *c; c++) m[k++] = *c;
        }
        m[k] = '\0';
        print_term(m);
        if (video_drv && video_drv->report) video_drv->report();   // the driver's own lines
    }
    for (int i = 0; i < storage_count; i++) print_term(storage_log[i]);
    // Every disk and partition: what it is, how big, and whether it is
    // the system's (the only one that can be written)
    for (int i = 0; i < disk_count; i++) {
        char m[100], n[16];
        int k = 0;
        const char* a = "Disk ";
        while (*a) m[k++] = *a++;
        itoa((uint32_t)i, n); for (char* c = n; *c; c++) m[k++] = *c;
        m[k++] = ':'; m[k++] = ' ';
        for (const char* c = disks[i].model; *c && k < 50; c++) m[k++] = *c;
        m[k++] = ','; m[k++] = ' ';
        itoa(disks[i].sectors / 2048, n); for (char* c = n; *c; c++) m[k++] = *c;
        a = " MB";
        while (*a) m[k++] = *a++;
        if (disks[i].type == DISK_ATA) {
            a = disks[i].channel == 0 ? (disks[i].slave ? ", primary slave" : ", primary master")
                                     : (disks[i].slave ? ", secondary slave" : ", secondary master");
            while (*a) m[k++] = *a++;
        } else if (disks[i].type == DISK_AHCI) {
            a = ", AHCI port ";
            while (*a) m[k++] = *a++;
            itoa((uint32_t)disks[i].ahci_index, n); for (char* c = n; *c; c++) m[k++] = *c;
        }
        a = (i == root_disk) ? (root_part < 0 ? ", system" : ", system on a partition") : ", read-only";
        while (*a && k < 98) m[k++] = *a++;
        m[k] = '\0';
        print_term(m);
        for (int q = 0; q < part_count; q++) {
            if (parts[q].disk != i) continue;
            k = 0;
            m[k++] = ' '; m[k++] = ' ';
            itoa((uint32_t)i, n); for (char* c = n; *c; c++) m[k++] = *c;
            m[k++] = '.';
            itoa((uint32_t)parts[q].number, n); for (char* c = n; *c; c++) m[k++] = *c;
            a = ": type ";
            while (*a) m[k++] = *a++;
            itoa_hex(parts[q].type, n); for (char* c = n; *c; c++) m[k++] = *c;
            m[k++] = ','; m[k++] = ' ';
            itoa(parts[q].sectors / 2048, n); for (char* c = n; *c; c++) m[k++] = *c;
            a = " MB from sector ";
            while (*a) m[k++] = *a++;
            itoa(parts[q].start, n); for (char* c = n; *c; c++) m[k++] = *c;
            if (parts[q].bootable) { a = ", boot"; while (*a) m[k++] = *a++; }
            if (q == root_part) { a = ", system"; while (*a) m[k++] = *a++; }
            m[k] = '\0';
            print_term(m);
        }
    }
    if (root_disk >= 0 && disks[root_disk].type == DISK_RAM)
        print_term("The system runs from memory: changes are lost at power off.");
    if (root_disk < 0) print_term("WARNING: no disk with the system on it!");
    {
        char ram_msg[64] = "Installed RAM: ";
        char ram_num[16]; itoa(detected_ram, ram_num);
        int r = 0;
        while (ram_msg[r]) r++;                    // after the label, whatever its length
        for (int k = 0; ram_num[k]; k++) ram_msg[r++] = ram_num[k];
        ram_msg[r++] = ' '; ram_msg[r++] = 'M'; ram_msg[r++] = 'B'; ram_msg[r] = '\0';
        print_term(ram_msg);
    }
    {
        // Da dove viene la misura della RAM, e quanta ne hanno le app
        char m[100], n[16];
        int k = 0;
        const char* a = boot_ram_usabile() ? "Memory: boot loader map, " : "Memory: from the CMOS, ";
        while (*a) m[k++] = *a++;
        itoa((pfa_max_frames - pfa_riservati) / 256, n); for (char* c = n; *c; c++) m[k++] = *c;
        a = " MB for apps";
        while (*a) m[k++] = *a++;
        if (boot_nmoduli) {
            a = ", modules: ";
            while (*a) m[k++] = *a++;
            itoa((uint32_t)boot_nmoduli, n); for (char* c = n; *c; c++) m[k++] = *c;
            if (boot_nmoduli) {
                a = " (";
                while (*a) m[k++] = *a++;
                for (const char* c = boot_moduli[0].nome; *c && k < 80; c++) m[k++] = *c;
                a = " at ";
                while (*a) m[k++] = *a++;
                itoa_hex(boot_moduli[0].inizio, n); for (char* c = n; *c; c++) m[k++] = *c;
                m[k++] = ')';
            }
        }
        m[k] = '\0';
        print_term(m);
        if (!moduli_ok) print_term("WARNING: a GRUB module found no room in memory.");
    }

    // AUTOMAZIONE AVVIO AUDIO
    print_term("Loading the AC97 audio driver...");
    load_driver("/system/drivers/ac97.drv");
    load_driver("/system/drivers/rtl8139.drv");

    // Il tema di partenza: lo leggono il desktop e le app (theme_get)
    if (!load_theme(current_theme))
        print_term("WARNING: the theme was not found.");

    // The boot sound is off for now (05-12-2026): BOOT_SOUND 1 brings it back.
#define BOOT_SOUND 0
    if (sys_audio_play != 0) {
        if (BOOT_SOUND) sys_audio_play("/system/media/startup.wav");
    } else {
        print_term("WARNING: audio driver not loaded.");
    }

    // All'avvio il kernel lancia la console (terminal --console), come
    // Linux il login sulla prima console: la sua shell esegue /system/profile,
    // che avvia il desktop. Il kernel non disegna piu' nulla: se la console
    // non parte, lo dice sulla schermata d'avvio e resta li'.
    console_da_rilanciare = 1;

    // IL CICLO PRINCIPALE: il kernel fa da postino. La rete e il robottino
    // avanzano, i comandi di sistema chiesti dal terminale si eseguono qui
    // (kcmd), mouse e tastiera diventano eventi per chi ha lo schermo.
    while (1) {
        libera_stack_rimasti();          // gli stack dei processi chiusi da soli
#ifdef PANIC_TEST
        if (system_ticks > 4000) kernel_panic("PANIC_TEST: a panic on purpose");
#endif
        if (console_da_rilanciare) {
            console_da_rilanciare = 0;
            int pid = spawn_edxi("/system/sys_apps/terminal.edxi");
            if (pid < 0) bootscreen_status("ERROR: the console /system/sys_apps/terminal.edxi does not start.");
            else { spawn_put_args(pid, "terminal --console"); spawn_ready(pid); }
        }
        kernel_share_lock();            // a processor waiting for the kernel gets it now
        net_poll();
        robot_tick();
        kcmd_service();
        // "procdump" on the boot line (06-12-2026, to find a machine that
        // stays at "Preparing the desktop..."): every 10 seconds a line per
        // process in the log, so on the serial port too
        {
            static int pd = -1;
            static uint32_t pd_next = 0;
            if (pd < 0) pd = boot_has("procdump");
            if (pd && system_ticks >= pd_next) {
                pd_next = system_ticks + 1000;
                char m[160], n[12];
                for (int p = 0; p < proc_n; p++) {
                    if (!PROC(p).active && !PROC(p).zombie) continue;
                    m[0] = 0;
                    #define PD_ADD(s) do { const char* q_ = (s); int k_ = 0; while (m[k_]) k_++; while (*q_ && k_ < 150) m[k_++] = *q_++; m[k_] = 0; } while (0)
                    #define PD_NUM(v) do { itoa((uint32_t)(v), n); PD_ADD(n); } while (0)
                    PD_ADD("procdump: pid "); PD_NUM(p); PD_ADD(" "); PD_ADD(PROC(p).name);
                    PD_ADD(" active "); PD_NUM(PROC(p).active);
                    PD_ADD(" input "); PD_NUM(PROC(p).waiting_for_input);
                    PD_ADD(" wake "); PD_NUM(PROC(p).wake_tick);
                    PD_ADD(" pipe "); PD_NUM(PROC(p).wait_pipe + 1);
                    PD_ADD(" child "); PD_NUM(PROC(p).wait_child + 1);
                    PD_ADD(" zombie "); PD_NUM(PROC(p).zombie);
                    PD_ADD(" stopped "); PD_NUM(PROC(p).stopped);
                    PD_ADD(" cpu "); PD_NUM(PROC(p).on_cpu);
                    PD_ADD(" ticks "); PD_NUM(PROC(p).cpu_ticks);
                    PD_ADD(" mail "); PD_NUM(PROC(p).mb_head - PROC(p).mb_tail);
                    print_term(m);
                }
                m[0] = 0;
                PD_ADD("procdump: screen owner "); PD_NUM(display_owner_pid + 1); PD_ADD(" (pid + 1), tick "); PD_NUM(system_ticks);
                PD_ADD(", mouse bytes polled "); PD_NUM(mouse_polled);
                print_term(m);
                // the last mouse bytes (hex) and the last packet they made
                m[0] = 0;
                PD_ADD("procdump: mouse bytes:");
                {
                    static const char hx[] = "0123456789ABCDEF";
                    int k = 0;
                    while (m[k]) k++;
                    uint32_t from = mouse_seen_n > 16 ? mouse_seen_n - 16 : 0;
                    for (uint32_t i = from; i < mouse_seen_n; i++) {
                        uint8_t v = mouse_seen[i % 16];
                        m[k++] = ' '; m[k++] = hx[v >> 4]; m[k++] = hx[v & 15];
                    }
                    m[k] = 0;
                }
                PD_ADD(" | packets "); PD_NUM(mouse_packets);
                PD_ADD(", last dx "); PD_NUM(mouse_last_dx + 1000); PD_ADD("-1000 dy "); PD_NUM(mouse_last_dy + 1000);
                PD_ADD("-1000 buttons "); PD_NUM(mouse_last_b);
                print_term(m);
                // how long each processor has waited for the kernel's lock
                // (in 1024s of TSC cycles; tsc_kc_tick of them make a tick)
                m[0] = 0;
                PD_ADD("procdump: lock wait (ticks):");
                for (int c = 0; c < CPU_MAX; c++) {
                    if (!cpus_k[c].online) continue;
                    PD_ADD(" cpu"); PD_NUM(c); PD_ADD(" ");
                    { uint32_t kt = smp_tsc_kc_tick(); PD_NUM(kt ? cpus_k[c].wait_kc / kt : 0); }
                }
                print_term(m);
                #undef PD_ADD
                #undef PD_NUM
            }
        }
        if (mouse_ring_tail != mouse_ring_head) {
            uint8_t mb = mouse_ring[mouse_ring_tail];
            mouse_ring_tail = (uint8_t)(mouse_ring_tail + 1);
            mouse_seen[mouse_seen_n++ % 16] = mb;
            int dx, dy, mbuttons;
            if (mouse_packet_add(mb, &dx, &dy, &mbuttons)) {
                mouse_last_dx = dx; mouse_last_dy = dy; mouse_last_b = mbuttons; mouse_packets++;
                if (display_owner_pid > 0) input_push(INPUT_MOUSE, dx, dy, mbuttons, 0, 0);
            }
        }
        uint8_t st = inb(0x64);
        // A status of 0xFF is no PS/2 controller at all: nothing answers on
        // the port (a UTM machine with USB input on, 07-12-2026). Read as a
        // status it says "a mouse byte is waiting" for ever, and the data
        // port gives FF FF FF: a move of -255 with all three buttons down
        // over and over, so the cursor sat in a corner and could not be
        // seen. No real controller has every bit on (parity and timeout
        // errors together): it means nothing is there to read.
        if (st == 0xFF) {
            static int said = 0;
            if (!said) { said = 1; print_term("PS/2: no keyboard and mouse controller (its status reads 0xFF): USB input is not supported yet"); }
            st = 0;
        }
        // A mouse byte waiting with no IRQ12 to take it (an interrupt lost
        // on the way). The controller holds one byte at a time: nobody would
        // ever read it, and keyboard and mouse would both stop for good. After
        // 5 ticks the main loop takes it itself, with interrupts off so the
        // handler cannot take it at the same time. dmesg says so.
        // 06-12-2026: while it waits it gives the CPU away (kernel_rest)
        // instead of spinning with the kernel's lock held: in a UTM machine
        // IRQ12 never came and the mouse sent bytes all the time, so the
        // main loop spun almost always and the desktop, needing the kernel
        // for every file it read, stayed at "Preparing the desktop...". And
        // once 20 bytes have had no interrupt, IRQ12 is taken as missing: the
        // main loop reads the mouse at once (polling), or it would move a
        // byte every 5 ticks. Polling is harmless if the interrupt does come:
        // whoever is first takes the byte, the other finds none.
        {
            static uint32_t aux_since = 0, aux_rescued = 0, aux_last = 0xFFFFFFFF;
            static int aux_polling = 0;
            if ((st & 0x21) == 0x21) {
                if (!aux_since) aux_since = system_ticks | 1;
                // Polling takes one byte a tick at most (100 a second, a
                // smooth mouse) and rests in between: a mouse that never
                // stops sending kept the first processor busy for ever, and
                // where both processors are emulated in turns (UTM) the
                // other one, with the desktop on it, got almost no time
                if (aux_polling && aux_last == system_ticks) { kernel_rest(); continue; }
                if (aux_polling || system_ticks - aux_since > 5) {
                    uint32_t fl;
                    asm volatile("pushf; pop %0; cli" : "=r"(fl));
                    if ((inb(0x64) & 0x21) == 0x21) {
                        uint8_t b = inb(0x60);
                        uint8_t next = (uint8_t)(mouse_ring_head + 1);
                        if (next != mouse_ring_tail) { mouse_ring[mouse_ring_head] = b; mouse_ring_head = next; }
                        aux_rescued++;
                        aux_last = system_ticks;
                        mouse_polled++;
                        if (aux_rescued == 1)
                            print_term("PS/2: a mouse byte had no interrupt, taken by the main loop");
                        if (aux_rescued == 20 && !aux_polling) {
                            aux_polling = 1;
                            print_term("PS/2: the mouse's interrupt (IRQ 12) does not come: the main loop reads the mouse itself");
                        }
                    }
                    asm volatile("push %0; popf" : : "r"(fl));
                    aux_since = 0;
                } else {
                    kernel_rest();                // wait for IRQ12 without holding the CPU
                    continue;
                }
            } else aux_since = 0;
        }
        if (!(st & 0x01) && mouse_ring_tail == mouse_ring_head) {
            kernel_rest();                       // nothing to deliver: give the CPU away
            continue;
        }
        if ((st & 0x01) && !(st & 0x20)) {       // byte della tastiera
            uint8_t sc = inb(0x60);
            // The layout turns the key into a character (keymap.c); every
            // byte goes through it, so Shift and AltGr are always known
            unsigned char ch = keymap_translate(sc);
            if (display_owner_pid > 0) input_push(INPUT_KEY, 0, 0, 0, sc, ch);
        }
    }
} 
