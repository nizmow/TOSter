# Benchmark details

This guide describes the workloads and measurements listed in the README
overview table.

## GEMDOS memory

### `Malloc`, `Mfree` — Allocation/deallocation latency

Measures immediate allocation/free pairs, batch allocation followed by FIFO or
LIFO frees, and deterministic randomized allocation/free sequences.

### `Mxalloc` — ST-RAM versus TT-RAM allocation

Requests memory from ST-RAM and TT-RAM to compare pool availability and
allocation latency.

### `Mshrink` — Block resizing

Shrinks allocated blocks and measures resize latency and whether the released
memory can be reused by later allocations.

### `Malloc(-1)` — Free-list traversal

Returns the largest available free block without allocating memory. TOSter
allocates a single 16-block batch of 256-byte blocks, times a 0-hole baseline
of 4096 `Malloc(-1)` calls with one `_hz_200` start/end pair, sorts the
pointers by address, and verifies a contiguous run of at least 13 blocks
matching the active kernel's known allocation footprint (256 bytes on standard
TOS/EmuTOS with external memory descriptors; 272 bytes on MagiC with inline
16-byte MCB headers). Inside that verified run it progressively frees two
strictly interior blocks per step (2, 4, and 6 fenced holes on the same heap
layout), reporting query latency versus holes introduced. If the kernel
footprint is unknown (such as FreeMiNT) or no 13-block verified run is found,
TOSter keeps the 0-hole baseline, logs the observed pointer spacing, and skips
the fragmented samples rather than reporting an unverified hole count.

### `Malloc`, `Mfree` — Fragmentation and coalescing

Allocates blocks, frees alternating blocks to create holes, then times larger
probe allocations that cannot fit in those holes. Varying the hole count shows
how fragmentation affects allocation search and the largest free block.

### `Malloc` — Maximum simultaneous allocations

Repeatedly allocates minimum-size blocks and records how many can be held at
once. The run is capped at 4096 blocks; the limit can reflect memory-descriptor
capacity as well as available RAM.

## GEMDOS filesystem

### `Fopen`, `Fclose` — File opening overhead

Opens and closes an existing file repeatedly to measure per-operation
overhead.

### `Fcreate`, `Fdelete` — Small-file creation/deletion

Creates and deletes small files to measure filesystem metadata-operation cost.

### `Fread`, `Fwrite` — Sequential and random I/O

Compares sequential and deterministic random reads and writes over a test file.

### `Fseek` — Seeking within large files

Measures seek latency at selected offsets within a large file.

### `Fsfirst`, `Fsnext` — Directory enumeration

Enumerates matching directory entries and records elapsed time and entry count.

### `Dcreate`, `Ddelete` — Directory operations

Creates and removes directories to measure directory-operation latency.

## GEMDOS process

### `Pexec` — Process loading and execution

Measures the end-to-end time to load and execute a child program.

## GEMDOS syscall

### `Sversion` — Basic trap dispatch overhead

Repeats `Sversion` calls and aggregates their trap-dispatch overhead.

## BIOS

### `Rwabs` — Sector throughput

Transfers sectors through BIOS and reports read/write throughput.

## XBIOS

### `Physbase`, `Getrez` — Basic trap dispatch overhead

Repeats screen-base and resolution queries to measure XBIOS call overhead
without rendering.

## VDI

### `vro_cpyfm` — Screen-to-screen and RAM-to-screen copying

Copies fixed-size rectangles between screen memory and RAM, and between screen
areas, measuring copy time and throughput.

### `v_gtext`, `v_pline`, `vr_recfl` — Drawing primitives

Draws fixed text, line, and filled-rectangle workloads and measures their
rendering cost.

### `vq_extnd` — Non-rendering call overhead

Queries extended workstation capabilities repeatedly to measure VDI call
overhead without drawing.

## AES

### `wind_create`, `wind_delete` — Window management

Creates and deletes windows with fixed attributes and geometry to measure
window-management overhead.

### `objc_draw` — Object tree rendering

Draws a fixed object tree and measures the time spent rendering it.

### `appl_find` — Application lookup

Repeats application-name lookups to measure lookup overhead.

## Measurement notes

### Timer resolution

Timed allocation scenarios report aggregate timings using TOS's `_hz_200`
counter (200 Hz, 5 ms/tick), read through `Supexec` in supervisor mode.
Individual calls are below that timer's resolution.

### Comparing FIFO/LIFO with immediate pairs

FIFO/LIFO measurements include per-round `Supexec` clock-read overhead. Compare
FIFO and LIFO with each other rather than directly with the immediate-pair
rate, which times the full loop with only two clock reads.

### Memory-descriptor limits

The batch and fragmentation cases hold at most 16 blocks at a time to limit
pressure on older TOS memory-descriptor pools.

### Display, report view, logging, and partial runs

When AES is available, TOSter opens a fullscreen borderless GEM window covering
the desktop work area below the menu bar, locks screen updates and mouse
control (`wind_update` + `graf_mouse(M_OFF)`) while benchmarks run, and renders
live progress and word-wrapped log output via VDI (`v_gtext`). This prevents
background desktop redraws on multitasking systems such as MagiC and MiNT, and
restores the desktop cleanly when the window closes. If AES is not active (for
example, when launched before GEM starts), TOSter falls back to GEMDOS console
output and `Cnecin`.

As benchmarks run, an orchestrator collects structured metrics (latency,
throughput, byte sizes, counts, and pass/skip/fail status) into static memory
without using `Malloc`. When the run finishes:

- The formatted **Summary Report** is appended to the output stream (so both
  `TOSTER.LOG` and console fallback runs end with the report table).
- In GEM mode, the window switches automatically to the **Report** view. Press
  `Tab` (or `L` / `R`) to toggle between the **Report** and raw **Log** views,
  `Up`, `Down`, and `Home` to scroll the active view, `S` to save `TOSTER.LOG`
  on demand, and any other key to close the window and return to the desktop.
  In console fallback mode (without AES), the interactive shortcuts are
  unavailable; any key exits immediately via `Cnecin`.

Log file output is disabled by default so normal desktop runs do not write to
disk. Logging and partial-run filtering can be configured via command-line
options or an optional `TOSTER.CFG` file in the working directory (command-line
options override `TOSTER.CFG`):

- `--log [path]` / `-l [path]` / `--log=<path>` (or `log=<path>` in
  `TOSTER.CFG`, defaulting to `TOSTER.LOG`) enables log file output.
- `--suite <name>` / `--suite=<name>` (or `suite=<name>` in `TOSTER.CFG`, e.g.
  `memory` / `mem` / `all`) runs only benchmarks in that subsystem.
- `--only <id>` / `--only=<id>` (or `only=<id>` in `TOSTER.CFG`, e.g.
  `mem.query`) runs a single registered benchmark case.
- `--list` lists all registered benchmark IDs and exits without running them.
