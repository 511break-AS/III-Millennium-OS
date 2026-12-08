<img width="1023" height="770" alt="Screenshot 2026-12-08 alle 01 27 46" src="https://github.com/user-attachments/assets/bce29126-bcd6-4c71-8f61-10c304fc6bd4" />
# 💿 Third-Millennium OS (III-Millennium) x86

## V 0.1 Alpha

![Version](https://img.shields.io/badge/version-0.1_Alpha-blue.svg)
![Architecture](https://img.shields.io/badge/arch-x86_32--bit-red.svg)
![License: GPL v2](https://img.shields.io/badge/License-GPL%20v2-blue.svg)

🌐 **Official website:** [thornmind.it/os](https://thornmind.it/os)

<img width="500" height="500" alt="third-millennium-logo-4096" src="https://github.com/user-attachments/assets/a51cd917-6086-47da-a49b-6240e7efedd6" />


**Third-Millennium OS** is an experimental 32-bit (x86) operating system written entirely from scratch (bare-metal) in C and Assembly.

It was born as a technical exploration of how classic operating systems work (preemptive multitasking, demand paging, an ext2 file system, loadable drivers) and grew into a complete system: a multiprocessor kernel, a Unix-like terminal, a glass-and-Aqua desktop inspired by the early 2000s, its own TCP/IP stack, a C compiler that runs on the system itself, a neural-network library, and a local AI assistant that apps can reach only with the user's explicit, physical permission.

It boots in QEMU and UTM and on real PCs from a USB stick, and it can install itself on a hard disk. Everything above the bootloader is its own: kernel, drivers, file system, graphics, the C library and SDK (`antem_libc`) for user-space apps in the proprietary `.edxi` format. The only third-party pieces are GRUB, to boot, and a fork of the Tiny C Compiler.


<img width="500" height="500" alt="icona-grafica" src="https://github.com/user-attachments/assets/9a5b3830-614f-4e73-bb09-02f82aeb9d42" />


---

## 🤖 The Robots: AI Access as a Physical Permission

Third-Millennium OS includes AI assistants connected to a large language model running locally (through [Ollama](https://ollama.com)). What makes them different is how permission works: **no app can talk to the AI on its own.**

The little robots live in an aluminium box on the dock. To let an application use the AI, you open the box and drag a robot onto the tray the app offers. From that moment, and only for that app, it can send questions to the model. Take the robot away and the permission is gone, even in the middle of an answer.

* The permission check lives in the **kernel**, not in the app, so a buggy or malicious program cannot bypass it.
* Each robot sits on **one app at a time**; you can add more robots from the box (and delete them), one for every app you trust.
* Answers are **streamed** word by word as the model writes them, without blocking the interface.

---

## 🧠 The Kernel

* **Multiprocessor (SMP):** every processor found in the ACPI tables is started and runs apps, under one big kernel lock that is handed fairly to the processor waiting for it. APIC timers calibrated against the PIT, IPIs for TLB shootdowns and wake-ups; a kernel panic stops every processor.
* **Memory:** paging with **demand paging** (4 KB pages mapped on first touch), a private address space of up to 2 GB per app, all the RAM up to 4 GB used (high memory through a kernel window), a growing kernel heap and a DMA heap for bus-master devices. The FPU state is saved at every switch.
* **No fixed limits:** processes, windows, pipes, open files and descriptors live in tables that grow as needed.
* **Unix-like processes:** `spawn`, `waitpid`, zombies, pipes, redirection, per-process working directory, **signals** with handlers (Linux numbering), **sessions and process groups** with job control (Ctrl+C, Ctrl+Z, `fg`, `bg`).
* **Storage:** IDE (legacy and native) and **AHCI/SATA** disks, MBR partitions with logical ones, a RAM disk for running from a USB stick, and an **installer** that partitions a hard disk, puts GRUB on it and copies the running system.
* **ext2 file system**, written from scratch: 1, 2 and 4 KB blocks, every block group, directories of any length, files up to the triple indirect block, **hard links, symbolic links and real renames**, formatting a new volume, and counters that `e2fsck` finds clean.
* **Hardware:** ACPI power-off, SMBIOS machine detection with per-machine settings, PS/2 keyboard (with **layouts**: English and Italian) and mouse (by interrupt, or polled when the interrupt never comes), PCI scan, and loadable **drivers** in position-independent flat binaries: AC'97 audio, RTL8139 network and two video drivers (QEMU/Bochs and **Intel GMA**, which switches the panel to its native resolution).
* **Network stack from scratch:** Ethernet, ARP, IPv4, ICMP, a TCP client with retransmission and an HTTP client (with streamed JSON for the AI).
* **Robust boot:** a serial log of every kernel message (useful in emulators), a panic screen that says where a fault happened, and boot options for diagnosis.

---

## 🖥️ The Desktop

The desktop is a user-space app (`de.edxi`) that composes the windows the apps draw into **shared surfaces**. It redraws only what changed, keeps the cursor smooth, and provides:

* **Windows** that move, resize, maximize and minimize with an animated **genie** effect into the dock; glass buttons, soft shadows, themes in JSON.
* A **dock** on a frosted **marble shelf**: the system logo opens the menu, apps can be pinned and reordered, several windows of one app show a badge and live **previews**, and the dock shrinks to fit the screen. A glass **clock** and the **robots' box** stand at its end.
* The **Main menu**: Applications and System tabs, a grid of glossy icons with names on paper slips, live search, and **pages that slide** with two glass arrows.
* **Wallpapers** (JPEG and SVG, including the author's photographs), chosen in Settings.
* **Graphics engine:** a proportional font covering all of Latin-9 (accented letters, €), an **SVG renderer** (paths, gradients, clipping, masks, filters, transforms) used for every icon, and a **JPEG decoder**.


<img width="1023" height="770" alt="Screenshot 2026-12-08 alle 01 27 46" src="https://github.com/user-attachments/assets/4fb56c56-085a-403c-a206-a13c4048e369" />


---

## 📚 antem_libc: the SDK

The C library every app links with, written from scratch:

* **C runtime:** `malloc`/`free`, a standard **printf** family (every flag and conversion, floating point included), files, strings, signals, `unistd`-style calls for the terminal programs.
* **GUI toolkit:** buttons, labels, text fields, **text areas** of any length (line numbers, horizontal scrolling, scrollbars only when needed), check boxes, radio buttons, drop-down menus, lists, images, image views, glass displays, rainbow progress bars, menus in the top bar, child windows, **dialogs** (message, question, open and save file), fill anchors for resizable layouts, and a guard that never lets a text cover a control.
* **libai**, neural networks for apps:
  * **feed-forward networks** with any number of layers and linear, sigmoid, tanh, ReLU and leaky ReLU activations, trained by **backpropagation** with momentum;
  * **NEAT**, which evolves the network's shape as well as its weights: innovation numbers, add-node and add-connection mutations, crossover, **speciation** with fitness sharing, stagnation and elitism;
  * **rtNEAT**, real-time evolution with no generations: the worst individual is replaced by a child while the others keep going;
  * saving and loading networks and genomes as text.

---

## 🧩 Included Applications

* **Terminal:** a Linux-like console with a shell (pipes, redirection, `&&`, `;`, background jobs, job control, shell scripts) and 30 commands, from `ls`, `cp`, `mv`, `ln`, `grep` and `man` to `ps`, `top`, `kill`, `dmesg`, `disks`, `pci`, `ping` and `http`. Every command has its manual page.
* **tcc:** the Tiny C Compiler runs on the system and builds `.edxi` programs and window apps from C sources.
* **ID3:** a small IDE: an editor with line numbers and a Build menu that compiles and runs with tcc, showing the errors.
* **Files:** a file manager with icons, multiple selection, copy, cut, paste, rename, folders, and symbolic links shown with their target's icon.
* **Settings:** screen resolution, keyboard layout (drawn live), appearance and wallpaper, dock, and system information.
* **Note:** a text editor (UTF-8 files). **Calculator:** twelve digits on a glass display. **Images:** a viewer for SVG, JPEG and BMP. **Player:** WAV playback. **Robot:** a chat with the AI.
* **AI demos:**
  * **Tanks**: two tanks seen from above learn to fight with NEAT, generation after generation;
  * **TanksRT**: eight against eight among sandstone walls, two teams evolving in real time;
  * **Meadow**: an ecosystem where grazers and hunters learn to live and survive.
* **Install:** puts the system on a hard disk (when running from a USB stick).


<img width="775" height="668" alt="Screenshot 2026-12-08 alle 01 53 48" src="https://github.com/user-attachments/assets/0c306d42-335b-4144-8f0e-7277440557bf" />


---

## 🚀 Getting Started

### QEMU

Download `os.iso` from the [Release v0.1 (build 142)](https://github.com/511break-AS/III-Millennium-OS/releases/tag/v0.1_build_142) and run:

```bash
qemu-system-i386 -cdrom os.iso -boot d -m 1G -smp 2 -device ac97 -netdev user,id=net0 -device rtl8139,netdev=net0
```

> `-smp 2` gives it two processors, `-device ac97` the audio, and the two `net` parameters the RTL8139 network card on QEMU's virtual network, where the system is `10.0.2.15` and the host computer is `10.0.2.2`.

### UTM (macOS)

Create a virtual machine with **Emulate**, architecture **x86_64**, system **Standard PC (Q35)**, 2 cores and at least 1 GB of RAM, and use `os.iso` as the CD. In the **Input** settings set **USB Support: Disabled**: the system drives PS/2 keyboards and mice, not USB ones yet. A **Serial** device shows the kernel's log.

### Real hardware

Write `os.iso` to a USB stick (`dd`) and boot from it on a PC with a BIOS (or UEFI in legacy/CSM mode). The system runs from memory; the **Install** app in the Main menu can then put it on the hard disk. Installing **erases the whole disk**. It is developed and tested on an Asus Eee PC 1015PEM (Atom N550, Intel GMA 3150).

### 🤖 Enabling the AI assistant (optional)

The robots connect to [Ollama](https://ollama.com) running on the **same computer** as the emulator:

1. Install Ollama and download the model: `ollama pull qwen3.5:2b`
2. Keep Ollama running (it listens on port `11434` by default, no configuration needed).
3. In the system, open the Robot app, take a robot from the box on the dock, drop it on the app's tray, and ask your question.

> The first answer can take a while: Ollama has to load the model into memory. Later answers start almost immediately.

### 🔧 Building from source

With a cross compiler for `i686-elf` (gcc and binutils), `i686-elf-grub`, `xorriso`, `e2fsprogs` and `e2tools` installed, one line builds everything from the sources up to `os.iso`:

```bash
make && ./build_drivers.sh && ./build_apps.sh && ./build_tcc.sh && ./make_disk.sh && ./iso.sh
```

---

## 👨‍💻 The Author

The creator and lead developer of Third-Millennium OS is **Alberto Sanfelice**.

On the web, his digital identity is historically tied to the number **511** (from which the proprietary executable extension `.edxi` is derived: "e" stands for executable, while "dxi" is the Roman numeral 511).

🌐 **Official website:** [thornmind.it/os](https://thornmind.it/os)

📹 **Official YouTube Channel:** [511break](https://www.youtube.com/@511break) - *Follow the "behind the scenes" and the code development.*

---

## ⚖️ License

This project is released under the GNU General Public License v2.0. The Tiny C Compiler fork in `am-tcc/` keeps its own license (GNU LGPL, see `am-tcc/COPYING`).
*Copyright (c) 2026 Alberto Sanfelice (511break).*

> **Disclaimer:** This operating system is an experimental project provided "AS IS", without any express or implied warranty. For full details, read the `LICENSE.TXT` file included in the release.
