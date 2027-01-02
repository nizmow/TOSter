# TOSter

**Putting TOS under heat!**
TOSter is an Atari ST benchmarking application written in C.
It benchmarks both the machine and its operating system, including Atari TOS and alternatives such as EmuTOS, MagiC, and MiNT.

API references, source notes, and compatibility caveats are collected in
[docs/reference](docs/reference/README.md).

## Benchmark goals

| Status | Subsystem | Functions | Benchmark |
| --- | --- | --- | --- |
| ☑ | GEMDOS memory | `Malloc`, `Mfree` | Allocation and freeing latency |
| ☐ | GEMDOS memory | `Mxalloc` | ST-RAM versus TT-RAM allocation |
| ☑ | GEMDOS memory | `Malloc`, `Mshrink`, `Mfree` | Block shrinking |
| ☑ | GEMDOS memory | `Malloc(-1)` | Largest free block query time |
| ☑ | GEMDOS memory | `Malloc`, `Mfree` | Allocation under fragmentation |
| ☑ | GEMDOS memory | `Malloc`, `Mfree`, `Malloc(-1)` | Largest free block after fragmentation |
| ☑ | GEMDOS memory | `Malloc` | Maximum simultaneous allocations |
| ☑ | GEMDOS filesystem | `Fopen`, `Fclose` | File opening overhead |
| ☑ | GEMDOS filesystem | `Fcreate`, `Fdelete` | Small-file creation/deletion |
| ☑ | GEMDOS filesystem | `Fread`, `Fwrite` | Sequential and random I/O |
| ☑ | GEMDOS filesystem | `Fseek` | Seeking within large files |
| ☑ | GEMDOS filesystem | `Fsfirst`, `Fsnext` | Directory enumeration |
| ☑ | GEMDOS filesystem | `Dcreate`, `Ddelete` | Directory operations |
| ☐ | GEMDOS process | `Pexec` | Process loading and execution |
| ☐ | GEMDOS syscall | `Sversion` | Version query overhead |
| ☐ | BIOS | `Rwabs` | Sector throughput |
| ☐ | XBIOS | `Physbase`, `Getrez` | Screen information query overhead |
| ☐ | VDI | `vro_cpyfm` | Screen-to-screen and RAM-to-screen copying |
| ☐ | VDI | `v_gtext`, `v_pline`, `vr_recfl` | Drawing primitives |
| ☐ | VDI | `vq_extnd` | Non-rendering call overhead |
| ☐ | AES | `wind_create`, `wind_delete` | Window management |
| ☐ | AES | `objc_draw` | Object tree rendering |
| ☐ | AES | `appl_find` | Application lookup |

`☑` Implemented; `☐` not yet implemented.

Benchmark workloads and timing details are in
[docs/benchmarks.md](docs/benchmarks.md).

## Development setup

Requirements: `mise`, Podman, and network access for the pinned container
builds. Run from this directory:

```sh
mise install
mise run toolchain:build
mise run neost:build
mise run build
mise run st-image
mise run hd-image
```

This produces `build/toster.prg`, an Atari 68000 GEMDOS program. The toolchain
is GCC 15.2 for `m68k-atari-mintelf`, MiNTLib/GEM libraries, binutils, and vasm;
NeoST 0.6.5 is packaged with EmuTOS ROMs for headless emulator work. NeoST's
EmuTOS image is not an Atari TOS ROM.

`mise run st-image` creates `build/toster.st`, a 720 KiB FAT12 floppy image
with `TOSTER.PRG` in the root directory. It is a data disk, not a bootable TOS
system disk. `mise run hd-image` creates `build/toster-hd.img`, a disposable
8 MiB Atari AHDI FAT16 ACSI hard disk image with `TOSTER.PRG` for exercising
real filesystem benchmarks under EmuTOS or an ST emulator.

`mise run build` mounts the checkout into Podman and runs Make. Use
`mise run atari -- COMMAND` to run any command in the toolchain container;
`mise run clean` removes generated files. `mise run neost:version` checks the
container's NeoST runner.

GitHub Actions runs the benchmark on pushes and pull requests and uploads a
14-day artifact containing the PRG, `.st` image, ZIP, and benchmark logs.

Pushing a `v*` tag also publishes a GitHub Release with `toster.zip` and
`toster.st` attached; release assets are not limited by workflow-artifact
retention.

