# Architecture Notes

This file is a practical map of how MiniOS boots and where each subsystem starts. It is written for code review and maintenance, not as a textbook overview.

## Boot Path

1. `boot/boot.S` runs in real mode, prints the early boot message, and prepares the machine state.
2. `boot/mmap.s` and `boot/memsize.s` collect memory information for the kernel.
3. `boot/stage2.s` loads the higher-half kernel image.
4. `boot/protected_start.s` enters protected mode and transfers control to `kmain`.

The kernel is linked by `kernel_high.lds`, so most kernel code executes in the higher-half address space.

## Initialization Order

`init/kmain.c` does the minimum viable kernel bring-up in a deliberate order:

1. Clear BSS and initialize VGA terminal output.
2. Bring up serial logging.
3. Load the flat protected-mode GDT.
4. Remap the PIC, install IDT entries, and enable interrupts.
5. Initialize keyboard input and syscall dispatch.
6. Build physical and virtual memory management.
7. Initialize the kernel heap.
8. Start PIT ticks, floppy, VFS, and IDE.
9. Drop into the kernel shell.

That order matters: the filesystem path needs heap allocation; heap allocation needs virtual memory; keyboard input needs interrupts.

## Interrupt Model

`init/isr.s` defines the assembly stubs for CPU exceptions, hardware IRQs, and syscall vector `0x80`. Each stub builds an `interrupt_context_t` frame and calls `interrupt_dispatch()`.

`init/interrupts.c` owns handler registration and centralizes PIC end-of-interrupt signaling. Device handlers should do device-specific work only; they do not send their own EOI.

## Memory Model

`mm/kmm.c` uses the boot memory map to mark free and reserved physical frames.

`mm/vmm.c` builds the kernel page directory, maps low memory needed during bring-up, and creates a higher-half physical-memory window. That physmap is what lets the kernel safely manipulate page tables and freshly allocated frames.

`mm/kheap.c` provides a buddy-style heap over a mapped kernel heap region. Filesystem and block-device code use the global heap wrappers (`malloc`, `free`, `realloc`) once `kheap_init()` completes.

## Storage And Filesystems

The storage path is layered:

```text
driver/fdc.c, driver/ide.c
        ↓
driver/block.c
        ↓
fs/vfs.c
        ↓
fs/fat12.c or fs/hfs.c
```

FAT12 is used for the generated floppy image. HFS is the demo filesystem used by the kernel shell on the second IDE disk.

## Shell Boundary

`init/shell.c` is a kernel shell. It is not a user process and does not exercise process scheduling. It exists to make kernel state and storage behavior observable from QEMU:

- `kinfo` prints linker-symbol-derived kernel bounds.
- `ticks` reads the PIT-backed tick counter.
- `hfs_format`, `mount`, `mkdir`, `touch`, `write`, `cat`, and `rm` call the VFS/HFS path directly.
