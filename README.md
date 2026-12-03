# TOSter

**Putting TOS under heat.** TOSter is an Atari ST benchmarking application
written in C. The current build runs GEMDOS `Malloc`/`Mfree` benchmarks; the
other subsystem benchmarks in the goals table are planned.

API references, source notes, and compatibility caveats are collected in
[docs/reference](docs/reference/README.md).

## Benchmark goals

| Subsystem | Functions | Benchmark |
| --- | --- | --- |
| GEMDOS memory | `Malloc`, `Mfree` | Allocation/deallocation latency |
| GEMDOS memory | `Mxalloc` | ST-RAM versus TT-RAM allocation |
| GEMDOS memory | `Mshrink` | Block resizing |
| GEMDOS memory | `Malloc(-1)` | Free-list traversal |
| GEMDOS memory | `Malloc`, `Mfree` | Fragmentation and coalescing performance |
| GEMDOS filesystem | `Fopen`, `Fclose` | File opening overhead |
| GEMDOS filesystem | `Fcreate`, `Fdelete` | Small-file creation/deletion |
| GEMDOS filesystem | `Fread`, `Fwrite` | Sequential and random I/O |
| GEMDOS filesystem | `Fseek` | Seeking within large files |
| GEMDOS filesystem | `Fsfirst`, `Fsnext` | Directory enumeration |
| GEMDOS filesystem | `Dcreate`, `Ddelete` | Directory operations |
| GEMDOS process | `Pexec` | Process loading and execution |
| GEMDOS syscall | `Sversion` | Basic trap dispatch overhead |
| BIOS | `Rwabs` | Sector throughput |
| XBIOS | `Physbase`, `Getrez` | Basic trap dispatch overhead |
| VDI | `vro_cpyfm` | Screen-to-screen and RAM-to-screen copying |
| VDI | `v_gtext`, `v_pline`, `vr_recfl` | Drawing primitives |
| VDI | `vq_extnd` | Non-rendering call overhead |
| AES | `wind_create`, `wind_delete` | Window management |
| AES | `objc_draw` | Object tree rendering |
| AES | `appl_find` | Application lookup |

### Memory allocation scenarios

- Repeated allocation and immediate freeing.
- Batch allocation followed by FIFO and LIFO freeing.
- Deterministically randomized allocations and frees.
- Allocation into an increasingly fragmented heap.
- Largest allocatable block after fragmentation.
- Maximum number of simultaneously allocated blocks.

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

The first benchmark exercises GEMDOS `Malloc`/`Mfree`: immediate pairs,
batch allocation with FIFO/LIFO freeing, deterministic randomized operations,
increasing fragmentation, largest free block after fragmentation, and maximum
simultaneous allocations. It reports aggregate timings using TOS's `_hz_200`
counter (200 Hz, 5 ms/tick), read through `Supexec` in supervisor mode;
individual calls are below that timer's resolution.

FIFO/LIFO measurements include per-round `Supexec` clock-read overhead; compare
those orders with each other rather than directly against the immediate-pair
rate, which times the full loop with only two clock reads.
The batch and fragmentation cases hold at most 16 blocks at a time to limit
pressure on older TOS memory-descriptor pools. The maximum-live-block scenario
is capped at 4096 allocations; a lower observed limit can reflect descriptor
capacity as well as available RAM.
The report waits for one key via GEMDOS `Cnecin` before returning to the desktop.
