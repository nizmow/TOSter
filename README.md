# TOSter

**Putting TOS under heat.** TOSter is an Atari ST benchmarking application
written in C. The current build runs GEMDOS `Malloc`/`Mfree` benchmarks; the
other subsystem benchmarks in the goals table are planned.

API references, source notes, and compatibility caveats are collected in
[docs/reference](docs/reference/README.md).

## Benchmark documentation

See [docs/benchmarks.md](docs/benchmarks.md) for the checklist, benchmark
descriptions, implementation status, and measurement notes.

## Development setup

Requirements: `mise`, Podman, and network access for the pinned container
builds. Run from this directory:

```sh
mise install
mise run toolchain:build
mise run neost:build
mise run build
mise run st-image
```

This produces `build/toster.prg`, an Atari 68000 GEMDOS program. The toolchain
is GCC 15.2 for `m68k-atari-mintelf`, MiNTLib/GEM libraries, binutils, and vasm;
NeoST 0.6.5 is packaged with EmuTOS ROMs for headless emulator work. NeoST's
EmuTOS image is not an Atari TOS ROM.

`mise run st-image` creates `build/toster.st`, a 720 KiB FAT12 floppy image
with `TOSTER.PRG` in the root directory. It is a data disk, not a bootable TOS
system disk.

`mise run build` mounts the checkout into Podman and runs Make. Use
`mise run atari -- COMMAND` to run any command in the toolchain container;
`mise run clean` removes generated files. `mise run neost:version` checks the
container's NeoST runner.

GitHub Actions runs the benchmark on pushes and pull requests and uploads a
14-day artifact containing the PRG, `.st` image, ZIP, and NeoST console log.

Pushing a `v*` tag also publishes a GitHub Release with `toster.zip` and
`toster.st` attached; release assets are not limited by workflow-artifact
retention.

