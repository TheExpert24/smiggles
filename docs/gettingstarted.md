# Getting Started

## What Smiggles is
Smiggles is a small x86 OS that boots in QEMU. As of 4/7/26 it features a persistent in-kernel filesystem, basic process support, a working RTL8139 based network stack, and many other features major and minor.

## How to run Smiggles

You'll need 5 tools:
1) i686 ELF cross compiler
2) NASM (builds bootloader and assembly files)
3) QEMU (emulator used to run Smiggles)
4) GNU Make (runs build steps from the makefile)
5) GRUB/EFI image tools

### Windows steps
Install i686:
1) Download the prebuilt toolchain i686-elf-tools-windows.zip from [lordmilko/i686-elf-tools](https://github.com/lordmilko/i686-elf-tools/releases)
2) Extract it to some directory (e.g. C:\i686-elf-tools)
3) Add C:\i686-elf-tools\bin to your PATH enviroment variable
4) Test by opening a terminal and running ```i686-elf-gcc --version```

Install NASM:
1) Download NASM from [nasm.us](https://www.nasm.us) and install to the default location
2) Add C:\Program Files\NASM to your PATH environment variable
3) Test by opening a terminal and running ```nasm -version```

Install QEMU
1) Install the latest Windows 64-bit installer from [QEMU](https://www.qemu.org/download/#windows), using default settings
2) Add C:\Program Files\qemu to your PATH environment variable
3) Test by opening a terminal and running ```qemu-system-i386 --version```

Install GNU Make
1) Download the "Complete package" from [GNUWin32](https://gnuwin32.sourceforge.net/packages/make.htm)
2) Add C:\Program Files (x86)\GnuWin32\bin to your PATH environment variable
3) Test by opening a terminal and running ```make --version```

The root Makefile quotes its recursive GNU Make calls, so the parentheses in
the default GNUWin32 install path are handled correctly.

Install the EFI image tools. In an MSYS2 terminal, run:
```bash
pacman -S --needed xorriso mingw-w64-x86_64-mtools
```

Install GRUB for Windows:
1) Download [`grub-2.12-for-windows.zip`](https://ftp.gnu.org/gnu/grub/grub-2.12-for-windows.zip) from GNU
2) Extract it so `grub-mkimage.exe`, `i386-pc/cdboot.img`, `i386-pc/`, and `x86_64-efi/` are available
3) Add the folder containing `grub-mkimage.exe` to your PATH

The build uses these tools to create a dual BIOS/UEFI boot image. Run the
Makefile from Bash (for example, an MSYS2 or Git Bash terminal), because it
uses Unix commands such as `mkdir -p` and `cp`.


![testing commands](images/image.png)

### Mac steps

1) Install homebrew from [brew.sh](https://brew.sh/)
2) Run ```brew install i686-elf-gcc nasm qemu make```
3) Test each installation by running:
```i686-elf-gcc --version```
```nasm --version```
```qemu-system-i386 --version```
```make --version```

<img width="976" height="570" alt="image" src="https://github.com/user-attachments/assets/8799101e-5eaf-4e16-a572-3de059a81a4c" />


### Linux (Ubuntu/Debian) steps

1) Update package lists with ```sudo apt-get update```
2) Install the tools with ```sudo apt-get install build-essential nasm qemu-system-i386 make```
3) Test each installation by running:
```i686-elf-gcc --version```
```nasm --version```
```qemu-system-i386 --version```
```make --version```

**I have tested this installation sequence on Windows and Mac but I can't verify if it works on Linux. I think it should work but I'm not sure.**

Instructions for running smiggles are in [buildandrun.md](buildandrun.md).

### Creating a ThinkPad UEFI USB image

From a Bash terminal at the repository root, run:
```bash
make usb-image
```

This creates `myos/smiggles-usb.img`, a standalone FAT32 UEFI image. Restore
that image to the USB with Ubuntu Disks using **Restore Disk Image...**. This
is the recommended image for the Lenovo ThinkPad; the ISO is still used for
QEMU and optical-style boot testing.

