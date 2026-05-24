# MiniOS Kernel

MiniOS is a compact 32-bit x86 kernel project focused on the parts of an operating system that are easiest to hand-wave and hardest to fake: bootstrapping, descriptor tables, interrupts, physical/virtual memory, a kernel heap, keyboard/VGA I/O, block devices, and a small filesystem path that can be exercised from a shell.

This repo is intentionally source-first. Build outputs and old validation assets are not tracked; the kernel, bootloader, floppy image, and scratch disk are rebuilt locally.

## Current Status

| Area | Status | Notes |
| --- | --- | --- |
| Boot | Working | Two-stage bootloader enters protected mode and loads the higher-half kernel. |
| Interrupts | Working | GDT/IDT setup, PIC remap, ISR stubs, PIT timer, keyboard IRQ, and `int 0x80` syscall entry. |
| Terminal | Working | VGA text output, PS/2 keyboard input, serial logging for QEMU smoke tests. |
| Memory | Working | E820-backed frame allocator, kernel page directory, physmap window, buddy-style heap. |
| Storage | Working demo | IDE/floppy block paths, VFS mount resolution, FAT12 floppy support, HFS demo filesystem. |
| Shell | Working | Kernel shell for system info, timer ticks, and filesystem operations. |
| Processes | Out of v1 scope | User-program images are built for the floppy, but this public cut does not present scheduling/ELF execution as complete. |

## Repository Map

```text
boot/      real-mode and protected-mode boot code
init/      kernel entry, GDT/IDT/ISR/syscall/TTY/shell
driver/    VGA, keyboard, serial, PIC, PIT, DMA, floppy, IDE, block layer
mm/        physical frames, paging, kernel heap
fs/        VFS, FAT12, HFS
libc/      freestanding C helpers for kernel and user builds
user/      small user-space build artifacts copied into the floppy image
docs/      architecture and manual verification notes
```

## Build Requirements

macOS with Homebrew:

```sh
brew install i686-elf-binutils i686-elf-gcc qemu dosfstools mtools
```

Linux users can either adjust the tool names in `makefile` or install equivalent `i686-elf-*` cross tools plus:

```text
qemu-system-i386 mkfs.fat mcopy
```

## Commands

```sh
make all       # build bootloader + kernel + boot disk
make qemu      # build all images and boot in QEMU
make qemu-dbg  # boot paused with GDB attached
make clean     # remove generated images, maps, objects, archives, and logs
```

`make qemu` creates:

- `disk.img`: boot image containing the bootloader and kernel
- `floppy.img`: FAT12 image containing small user programs
- `disk2.img`: raw IDE disk used by the HFS shell demo

## Shell Walkthrough

Once QEMU reaches `minios>`, the quickest filesystem check is:

```text
hfs_format
mount
mkdir /disk/docs
touch /disk/docs/note
write /disk/docs/note hello
cat /disk/docs/note
rm /disk/docs/note
```

Expected output:

```text
hfs_format: ok
mount: ok
mkdir: ok
touch: ok
write: 5 bytes
hello
rm: ok
```

The default `hfs_format` target is `hd0`. The default `mount` is `hd0` mounted at `/disk` as `hfs`.

## Verified Smoke Output

The repo has been smoke-tested headlessly through QEMU serial output:

```text
~[ MiniOS kernel initializing ]~
[ + ] - Initializing system descriptors...
[ + ] - Initializing system interrupts...
[ + ] - Initializing terminal input...
[ + ] - Initializing kernel memory manager...
[ + ] - Initializing virtual memory manager...
[ + ] - Initializing kernel heap...
[ + ] - Initializing system timer at 1000 Hz...
[ + ] - Initializing VFS layer...
[ + ] - Initializing IDE controller...
MiniOS shell ready. Type help.
minios>
```

See [`docs/manual-verification.md`](docs/manual-verification.md) for the exact checks used before publishing.

## Why This Project Exists

MiniOS is meant to show systems-level competence in a small, inspectable codebase. The interesting work is not a large feature count; it is the chain of low-level details required to boot, receive interrupts, allocate memory, talk to devices, mount a filesystem, and keep the build reproducible without checked-in binaries.

## Provenance

This repository is a cleaned public edition of educational x86 OS experiments. Attribution and ownership boundaries are documented in [`NOTICE.md`](NOTICE.md). A broad license is intentionally deferred until provenance has been reviewed in full.
