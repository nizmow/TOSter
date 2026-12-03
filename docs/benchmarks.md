# Benchmarks

This document tracks the benchmark roadmap and records details about the
implemented measurements. Checked items are implemented in the current app.

## GEMDOS memory

### `Malloc`, `Mfree` — Allocation/deallocation latency

- [x] Implemented.
- Covers immediate allocation/free pairs, FIFO and LIFO batch freeing, and
  deterministic randomized allocation/free operations.

### `Mxalloc` — ST-RAM versus TT-RAM allocation

- [ ] Implement benchmark.

Compare allocation behavior in ST-RAM and TT-RAM, including pool availability
and allocation latency.

### `Mshrink` — Block resizing

- [ ] Implement benchmark.

Shrink allocated blocks and measure resize latency and the effect of reclaimed
memory on subsequent allocations.

### `Malloc(-1)` — Free-list traversal

- [ ] Measure free-list traversal latency. Current `Malloc(-1)` calls only
  report the largest free block; they are not timed as a benchmark.

Vary the free-list state to measure the cost of finding the largest available
block.

### `Malloc`, `Mfree` — Fragmentation and coalescing

- [x] Implemented.
- Measures allocation behavior as the heap becomes increasingly fragmented
  and reports the largest free block afterward.

Alternate allocations and frees to create holes, then time larger probe
allocations that cannot reuse those holes directly.

### Maximum simultaneous allocations

- [x] Implemented.
- The scenario is capped at 4096 allocations. A lower observed limit can
  reflect memory-descriptor capacity as well as available RAM.

Repeatedly allocate minimum-size blocks until the limit is reached, recording
the number held simultaneously.

## GEMDOS filesystem

### `Fopen`, `Fclose` — File opening overhead

- [ ] Implement benchmark.

Open and close an existing file repeatedly to measure per-operation overhead.

### `Fcreate`, `Fdelete` — Small-file creation/deletion

- [ ] Implement benchmark.

Create and delete small files to measure filesystem metadata-operation cost.

### `Fread`, `Fwrite` — Sequential and random I/O

- [ ] Implement benchmark.

Compare sequential and deterministic random reads and writes over a test file.

### `Fseek` — Seeking within large files

- [ ] Implement benchmark.

Measure seek latency at selected offsets within a large file.

### `Fsfirst`, `Fsnext` — Directory enumeration

- [ ] Implement benchmark.

Enumerate matching directory entries with `Fsfirst`/`Fsnext` and record time
and entry count.

### `Dcreate`, `Ddelete` — Directory operations

- [ ] Implement benchmark.

Create and remove directories to measure directory-operation latency.

## GEMDOS process

### `Pexec` — Process loading and execution

- [ ] Implement benchmark.

Measure end-to-end time to load and execute a child program with `Pexec`.

## GEMDOS syscall

### `Sversion` — Basic trap dispatch overhead

- [ ] Implement benchmark.

Repeat `Sversion` calls and aggregate their trap-dispatch overhead.

## BIOS

### `Rwabs` — Sector throughput

- [ ] Implement benchmark.

Transfer sectors with `Rwabs` and report read/write throughput.

## XBIOS

### `Physbase`, `Getrez` — Basic trap dispatch overhead

- [ ] Implement benchmark.

Repeat `Physbase` and `Getrez` queries to measure XBIOS call overhead without
rendering.

## VDI

### `vro_cpyfm` — Screen-to-screen and RAM-to-screen copying

- [ ] Implement benchmark.

Copy fixed-size rectangles between screen memory and RAM, and between screen
areas, measuring copy time and throughput.

### `v_gtext`, `v_pline`, `vr_recfl` — Drawing primitives

- [ ] Implement benchmark.

Draw fixed text, line, and filled-rectangle workloads and measure their
rendering cost.

### `vq_extnd` — Non-rendering call overhead

- [ ] Implement benchmark.

Query extended workstation capabilities repeatedly to measure non-rendering
VDI call overhead.

## AES

### `wind_create`, `wind_delete` — Window management

- [ ] Implement benchmark.

Create and delete windows with fixed attributes and geometry, measuring
window-management overhead.

### `objc_draw` — Object tree rendering

- [ ] Implement benchmark.

Draw a fixed object tree and measure the time spent rendering it.

### `appl_find` — Application lookup

- [ ] Implement benchmark.

Repeat application-name lookups with `appl_find` and measure lookup overhead.

## Measurement notes

### Timer resolution

The timed memory benchmarks report aggregate timings using TOS's `_hz_200`
counter (200 Hz, 5 ms/tick), read through `Supexec` in supervisor mode.
Individual calls are below that timer's resolution.

### Comparing FIFO/LIFO with immediate pairs

FIFO/LIFO measurements include per-round `Supexec` clock-read overhead. Compare
FIFO and LIFO with each other rather than directly with the immediate-pair
rate, which times the full loop with only two clock reads.

### Memory-descriptor limits

The batch and fragmentation cases hold at most 16 blocks at a time to limit
pressure on older TOS memory-descriptor pools.

### Returning to the desktop

After printing the report, the program waits for one key via GEMDOS `Cnecin` before returning to the desktop.
