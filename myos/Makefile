ASM = nasm
CC = i686-elf-gcc
LD = i686-elf-ld
CFLAGS = -ffreestanding -m32 -O2 -Wall -Wextra -MMD -MP
LDFLAGS = -T linker.ld -nostdlib

#PUT PNGS TO SEED HERE as in PNG_FILES ?= image.png image2.png image3.png... etc
PNG_FILES ?= bliss.png peasa.png
PNG_ASSETS = $(addprefix ../tools/,$(PNG_FILES))
# WAV modules are installed into the filesystem root during boot.
AUDIO_FILES ?= starspangledbanner.wav
AUDIO_ASSETS = $(addprefix ../tools/,$(AUDIO_FILES))

QEMU ?= $(shell \
	command -v qemu-system-i386 2>/dev/null || \
	command -v qemu-system-i386.exe 2>/dev/null || \
	echo qemu-system-i386)

GRUB_MKRESCUE ?= $(shell \
	command -v grub-mkrescue 2>/dev/null || \
	command -v i686-elf-grub-mkrescue 2>/dev/null || \
	command -v grub2-mkrescue 2>/dev/null || \
	{ [ -x ./grub-mkrescue ] && echo ./grub-mkrescue; })

GRUB_FILE ?= $(shell \
	command -v grub-file 2>/dev/null || \
	command -v i686-elf-grub-file 2>/dev/null)

GRUB_MKIMAGE ?= $(shell \
	command -v grub-mkimage 2>/dev/null || \
	command -v x86_64-elf-grub-mkimage 2>/dev/null || \
	command -v i686-elf-grub-mkimage 2>/dev/null || \
	command -v grub2-mkimage 2>/dev/null)

define check_tool
	@test -n "$(1)" || { echo "ERROR: $(2) not found. Install it or set $(3)= on the make command line."; exit 1; }
endef

HOST_UDP_PORT ?=
HOST_HTTP_PORT ?=

ifneq ($(HOST_UDP_PORT),)
	HOSTFWD_UDP := ,hostfwd=udp::$(HOST_UDP_PORT)-:$(HOST_UDP_PORT)
else
	HOSTFWD_UDP :=
endif

ifneq ($(HOST_HTTP_PORT),)
	HOSTFWD_HTTP := ,hostfwd=tcp::$(HOST_HTTP_PORT)-:80
else
	HOSTFWD_HTTP :=
endif

C_SOURCES = \
	kernel.c interrupts.c memory.c \
	filesystem_disk.c filesystem_inode.c filesystem_fileio.c filesystem_vfs.c filesystem_path.c strings.c \
	display.c gui.c png.c boot_assets.c calculator.c basic.c editor.c commands.c clipboard.c \
	diskio.c ramdisk.c ata.c process.c syscall.c protection.c \
	elf_load.c \
	pci.c virtio_rng.c rtl8139.c arp.c ipv4.c icmp.c udp.c net.c \
	tcp.c sockets.c http.c hash.c sha256.c hmac.c hkdf.c aes_gcm.c tls13.c tweetnacl_x25519.c x25519.c logger.c sb16_vfs.c player.c dns.c


ASM_SOURCES = kernel_entry.asm

OBJS = $(C_SOURCES:.c=.o) $(ASM_SOURCES:.asm=.o)
DEPS = $(C_SOURCES:.c=.d)
BIOS_OBJS = $(C_SOURCES:.c=.o) kernel_entry_bios.o

all: smiggles.iso hdd.img

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.asm
	$(ASM) -f elf32 $< -o $@

kernel_entry_bios.o: kernel_entry.asm
	$(ASM) -f elf32 -dBIOS $< -o $@

kernel.elf: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@
	@if [ -n "$(GRUB_FILE)" ]; then \
		$(GRUB_FILE) --is-x86-multiboot2 $@ || { echo "Not multiboot2!"; exit 1; }; \
	fi

iso/boot/grub/grub.cfg: Makefile $(PNG_ASSETS) $(AUDIO_ASSETS)
	mkdir -p iso/boot/grub
	{ printf 'set timeout=0\nset default=0\nset gfxmode=1024x768x32\nset gfxpayload=keep\nterminal_input console\nterminal_output console\ninsmod multiboot2\nmultiboot2 /boot/kernel.elf\n'; \
	  for png in $(PNG_FILES); do printf 'module2 /%s smiggles-image:%s\n' "$$png" "$$png"; done; \
	  for audio in $(AUDIO_FILES); do printf 'module2 /%s smiggles-audio:%s\n' "$$audio" "$$audio"; done; \
	  printf 'boot\n'; \
	} > $@

smiggles.iso: kernel-bios.elf iso/boot/grub/grub.cfg $(PNG_ASSETS) $(AUDIO_ASSETS)
	$(call check_tool,$(GRUB_MKRESCUE),grub-mkrescue / i686-elf-grub-mkrescue,GRUB_MKRESCUE)
	mkdir -p iso/boot
	cp kernel-bios.elf iso/boot/kernel.elf
	@if [ -n "$(strip $(PNG_FILES))" ]; then cp $(PNG_ASSETS) iso/; fi
	@if [ -n "$(strip $(AUDIO_FILES))" ]; then cp $(AUDIO_ASSETS) iso/; fi
	@if [ -d ../tools ] ; then cp -f ../tools/*.bgf iso/ 2>/dev/null || true ; fi
	$(GRUB_MKRESCUE) -o $@ iso >/dev/null

kernel-bios.elf: $(BIOS_OBJS) linker.ld
	$(LD) $(LDFLAGS) $(BIOS_OBJS) -o $@
	@if [ -n "$(GRUB_FILE)" ]; then \
		$(GRUB_FILE) --is-x86-multiboot2 $@ || { echo "Not multiboot2!"; exit 1; }; \
	fi

smiggles-usb.img: kernel.elf Makefile make-uefi-usb.sh $(PNG_ASSETS)
	bash ./make-uefi-usb.sh "$@" kernel.elf "$(GRUB_MKIMAGE)" "$(PNG_FILES)"

usb-image: smiggles-usb.img

HDD_QEMU_OPTS ?= file=hdd.img,format=raw,if=ide,bus=0,unit=0

hdd.img:
	@if [ ! -f $@ ]; then qemu-img create -f raw $@ 10M; fi

run: smiggles.iso hdd.img
	@echo "Launcher redirected upstream."

clean:
	rm -f *.o *.d *.elf *.iso *.img
	rm -rf iso

-include $(DEPS)

.PHONY: all run clean usb-image