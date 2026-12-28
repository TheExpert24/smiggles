SUBDIR := myos
ifeq ($(OS),Windows_NT)
	QEMU := C:\Program Files\qemu\qemu-system-i386.exe
	AUDIODEV := dsound
	QEMU_RUN := "$(QEMU)"
	QEMU_DISPLAY := -display sdl
	NETDEV := -netdev user,id=net0
else
	QEMU := /usr/bin/qemu-system-i386
	AUDIODEV := pipewire
	QEMU_RUN := "$(QEMU)"
	QEMU_DISPLAY := -display sdl
	comma := ,
	HOST_HTTP_PORT ?=
	ifeq ($(OS),Windows_NT)
        QEMU := C:\Program Files\qemu\qemu-system-i386.exe
        AUDIODEV := dsound
        QEMU_RUN := "$(QEMU)"
        QEMU_DISPLAY := -display sdl
	else
        QEMU := /usr/bin/qemu-system-i386
        AUDIODEV := pipewire
        QEMU_RUN := "$(QEMU)"
        QEMU_DISPLAY := -display sdl
	endif
	NETDEV := -netdev user,id=net0$(if $(HOST_HTTP_PORT),$(comma)hostfwd=tcp::$(HOST_HTTP_PORT)-:80)
endif

.PHONY: all run clean
all:
	"$(MAKE)" -C $(SUBDIR) all
usb-image:
	"$(MAKE)" -C $(SUBDIR) usb-image
run:
	"$(MAKE)" -C $(SUBDIR) all
	@$(QEMU_RUN) \
		$(QEMU_DISPLAY) \
		-drive file=$(SUBDIR)/smiggles.iso,media=cdrom,if=ide,bus=1,unit=0 \
		-drive file=$(SUBDIR)/hdd.img,format=raw,if=ide,bus=0,unit=0 \
		-boot d \
		-serial stdio \
		$(NETDEV) \
		-device rtl8139,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-pci,disable-modern=on,rng=rng0 \
		-audiodev $(AUDIODEV),id=snd0 \
		-device sb16,audiodev=snd0 \
		-machine pcspk-audiodev=snd0
clean:
	"$(MAKE)" -C $(SUBDIR) clean
	
