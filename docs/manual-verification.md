# Manual Verification

These checks are the public verification path for the first portfolio release. They are intentionally simple enough to rerun from a fresh clone.

## 1. Build From Source

```sh
make clean all
make floppy.img disk2.img
```

Pass criteria:

- `make clean all` completes without relying on checked-in `.o`, `.a`, `.elf`, `.img`, or `.map` files.
- `kernel.elf`, `disk.img`, `floppy.img`, and `disk2.img` are generated locally.
- The linker may warn that the toy kernel image has an RWX load segment; that is expected for this simple linker script and is not treated as a boot failure.

## 2. Boot Smoke

```sh
make qemu
```

Pass criteria:

- QEMU reaches the MiniOS banner.
- Initialization reaches VFS and IDE without a panic.
- The prompt appears:

```text
MiniOS shell ready. Type help.
minios>
```

## 3. Shell And Timer

At the prompt:

```text
help
ticks
```

Pass criteria:

- `help` lists the public command set.
- `ticks` returns a numeric value and changes between runs.

## 4. Filesystem Walkthrough

At the prompt:

```text
hfs_format
mount
mkdir /disk/docs
touch /disk/docs/note
write /disk/docs/note hello
cat /disk/docs/note
rm /disk/docs/note
```

Pass criteria:

```text
hfs_format: ok
mount: ok
mkdir: ok
touch: ok
write: 5 bytes
hello
rm: ok
```

## 5. Publication Hygiene

Before pushing:

```sh
make clean
find . -type f \( -name '*.o' -o -name '*.a' -o -name '*.elf' -o -name '*.img' -o -name '*.map' -o -name '*.zip' -o -name '*.pdf' \)
rg -n "<course/package marker patterns>" .
git status --ignored
```

Pass criteria:

- The `find` command returns no generated binaries or archives after `make clean`.
- The `rg` command returns no public-facing course/package markers.
- Any generated files rebuilt during local testing are ignored by `.gitignore`.
