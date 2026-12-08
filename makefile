CC     = i686-elf-gcc
# -fno-strict-aliasing: the kernel reads the same bytes with different types
# (a sector written as 16-bit words and read as 32-bit numbers), as Linux does
# -DGFX_BACKBUFFER_PTR: the kernel's drawing buffer is made at the screen's
# size after the memory is ready (screen_buffers), as in the apps
CFLAGS = -std=gnu99 -ffreestanding -O2 -Wall -Wextra -fno-strict-aliasing -DGFX_BACKBUFFER_PTR
OBJS   = boot.o smp_tramp.o kernel.o gfx.o ext2.o config.o acpi.o keymap.o smp.o svg_kernel.o svg_k.o

all: myos.bin

boot.o: boot.S
	i686-elf-as boot.S -o boot.o

smp_tramp.o: smp_tramp.S
	i686-elf-as smp_tramp.S -o smp_tramp.o

%.o: %.c gfx.h ext2.h config.h keymap.h
	$(CC) -c $< -o $@ $(CFLAGS)

# The apps' SVG renderer, a second time for the kernel: the boot screen's
# logo (its C library needs are in svg_kernel.c)
svg_k.o: antem_libc/svg.c antem_libc/svg.h
	$(CC) -c antem_libc/svg.c -o svg_k.o $(CFLAGS) -I antem_libc

myos.bin: $(OBJS) linker.ld
	$(CC) -T linker.ld -o myos.bin -ffreestanding -O2 -nostdlib $(OBJS)

run: myos.bin
	qemu-system-i386 -kernel myos.bin -drive file=disk.img,format=raw,index=0,media=disk -m 512M -device ac97 -netdev user,id=net0 -device rtl8139,netdev=net0 -object filter-dump,id=cap0,netdev=net0,file=rete.pcap

clean:
	rm -f *.o myos.bin