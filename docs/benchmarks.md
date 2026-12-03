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

### `Mshrink` — Block resizing

- [ ] Implement benchmark.

### `Malloc(-1)` — Free-list traversal

- [ ] Measure free-list traversal latency. Current `Malloc(-1)` calls only
  report the largest free block; they are not timed as a benchmark.

### `Malloc`, `Mfree` — Fragmentation and coalescing

- [x] Implemented.
- Measures allocation behavior as the heap becomes increasingly fragmented
  and reports the largest free block afterward.

### Maximum simultaneous allocations

- [x] Implemented.
- The scenario is capped at 4096 allocations. A lower observed limit can
  reflect memory-descriptor capacity as well as available RAM.

## GEMDOS filesystem

### `Fopen`, `Fclose` — File opening overhead

- [ ] Implement benchmark.

### `Fcreate`, `Fdelete` — Small-file creation/deletion

- [ ] Implement benchmark.

### `Fread`, `Fwrite` — Sequential and random I/O

- [ ] Implement benchmark.

### `Fseek` — Seeking within large files

- [ ] Implement benchmark.

### `Fsfirst`, `Fsnext` — Directory enumeration

- [ ] Implement benchmark.

### `Dcreate`, `Ddelete` — Directory operations

- [ ] Implement benchmark.

## GEMDOS process

### `Pexec` — Process loading and execution

- [ ] Implement benchmark.

## GEMDOS syscall

### `Sversion` — Basic trap dispatch overhead

- [ ] Implement benchmark.

## BIOS

### `Rwabs` — Sector throughput

- [ ] Implement benchmark.

## XBIOS

### `Physbase`, `Getrez` — Basic trap dispatch overhead

- [ ] Implement benchmark.

## VDI

### `vro_cpyfm` — Screen-to-screen and RAM-to-screen copying

- [ ] Implement benchmark.

### `v_gtext`, `v_pline`, `vr_recfl` — Drawing primitives

- [ ] Implement benchmark.

### `vq_extnd` — Non-rendering call overhead

- [ ] Implement benchmark.

## AES

### `wind_create`, `wind_delete` — Window management

- [ ] Implement benchmark.

### `objc_draw` — Object tree rendering

- [ ] Implement benchmark.

### `appl_find` — Application lookup

- [ ] Implement benchmark.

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
