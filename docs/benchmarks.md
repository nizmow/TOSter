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

Returns the largest available block. Timing the query across different heap
states shows the cost of traversing the free list.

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

### Returning to the desktop

After printing the report, the program waits for one key via GEMDOS `Cnecin`
before returning to the desktop.
