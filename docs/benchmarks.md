# Benchmark details

This guide covers the benchmarks you can run in TOSter today. They test how
GEMDOS, the part of TOS that provides services to programs, manages memory and
files.

## GEMDOS memory

### `mem.immediate` — Immediate allocation and freeing

TOSter uses `Malloc` to ask for a 32-byte block and `Mfree` to give it back,
then repeats the pair 4,096 times. This shows how much time a program spends
asking TOS for small, short-lived pieces of memory.

### `mem.batch` — Batch allocation and free order

TOSter allocates batches of sixteen 64-byte blocks and times allocation and
freeing separately. It frees blocks in the order they were allocated (FIFO)
in one pass and in reverse order (LIFO) in the other. Programs don't always
give memory back in the same order, so this test shows whether that order
affects how much work TOS has to do.

### `mem.random` — Mixed allocations and frees

TOSter times a repeatable sequence of 8,192 allocations and frees using
differently sized blocks across 16 slots. A slot can hold a block while other
slots change.
This models a program juggling several pieces of memory, rather than asking
for one block and giving it back right away.

### `mem.fragment` — Allocation under fragmentation

TOSter allocates sixteen 256-byte blocks, then frees selected blocks to leave
gaps. It times 2,048 allocation/free pairs using 512-byte requests, which are
larger than any one of the original blocks. The four setups free 0, 2, 4, or
8 blocks. This shows what a program pays to get memory when there are lots of
small gaps that may not be big enough for what it needs.

### `mem.query` — Largest free block query time

`Malloc(-1)` asks TOS for the size of the largest free block without reserving
memory. A program can use this to find out whether there is room for a large
buffer in one piece; the benchmark shows how long that question takes to
answer as gaps are added.

TOSter starts with sixteen 256-byte allocations and times 4,096 queries before
making any new holes. It checks for at least 13 neighboring blocks using the
expected spacing for the operating system: 256 bytes on standard TOS and
EmuTOS, or 272 bytes on MagiC, which stores bookkeeping next to each block.
In that run it frees blocks with a still-allocated neighbor on each side,
timing another 4,096 queries at each of 2, 4, and 6 new holes. If the spacing
is unknown (as on FreeMiNT) or fewer than 13 neighboring blocks are found,
TOSter reports the baseline and skips the hole timings.

### `mem.largest` — Largest free block after fragmentation

TOSter allocates sixteen blocks sized from the starting largest free block.
It reports the largest available block before freeing every other allocation,
after those frees, and after releasing the rest. This measures block size,
not speed or whether any particular gaps joined. Even with plenty of free
RAM in total, a program can still fail to get one large piece if that RAM is
spread across smaller gaps.

### `mem.maxlive` — Maximum simultaneous allocations

TOSter keeps allocating tiny blocks until the system stops granting requests
or the test reaches its cap of 4,096 blocks. Reaching the cap means **at least
4,096**, not an exact maximum. TOS needs a bookkeeping entry for each block,
so a program can run out of entries even when it still has RAM available.

### `mem.mshrink` — Block shrinking (`Mshrink`)

Each of 16 rounds allocates sixteen 2,048-byte blocks with `Malloc` (32 KiB
of live payload). TOSter writes distinct markers at offsets 0 and 255 in
each block, then calls `Mshrink(ptr, 256L)` once per block. The MiNTLib
binding supplies the reserved zero word for GEMDOS function `0x4A`. The
size specifies how many bytes to keep. The test only shrinks blocks it owns
and makes no assumptions about their physical layout.

One timer interval covers each full batch of 16 calls, including return
checks and loop bookkeeping. TOSter sums the ticks across rounds and divides
by the number of attempts. One additional 5 ms tick changes the full-run
average by about 19.5 us/call. Each interval is quantized separately, so a
zero total means no interval crossed a tick boundary.

Allocation, marker writes, verification, logging and freeing happen outside
the timed intervals. A partial allocation skips timing for that round. The
first nonzero `Mshrink` return counts as an attempt and stops the timed loop.
TOSter checks both markers for every successful shrink, including earlier
successes in a partial batch. It never reads the released tail.

TOSter frees every allocated block and retries failed frees once. Any failure
ends the case and fails its result, even if a retry succeeds. A failed retry
also stops the suite. Passing requires 256 attempts, 256 successful shrinks,
256 verified prefixes and zero failures.

## GEMDOS filesystem

### `fs.fopen` — File open and close overhead

TOSter creates a 1,024-byte test file (`TOSTOPEN.DAT`) inside a temporary
`TOSTER.TMP` folder, then times 512 read-only `Fopen` / `Fclose` pairs in a
single loop before deleting the file and folder. This measures how much work
TOS does to look up a directory entry, open a file handle, and close it again.

### `fs.fcreate` — Small-file creation and deletion

TOSter creates a fresh `TOSTER.TMP` folder and times two complementary
workloads using 512-byte files (one standard Atari FAT logical sector, so each
file allocates real data space rather than only a zero-byte directory entry):

- **Immediate cycle:** repeats `Fcreate` → `Fwrite` (512 bytes) → `Fclose` →
  `Fdelete` 64 times on a single filename (`FCRCYC.DAT`) in an otherwise empty
  folder. Keeping the directory size constant isolates steady-state creation
  and deletion cost.
- **Batch create and batch delete:** creates 64 distinct files (`FCR000.DAT`
  through `FCR063.DAT`) in one timed pass, then deletes all 64 in a second
  timed pass. This separates creation from deletion overhead and shows how the
  filesystem handles multi-sector directory growth and cluster reclamation.

### `fs.io` — Sequential and random `Fread` / `Fwrite` I/O

TOSter creates a fresh `TOSTER.TMP` folder and measures both sequential
throughput (`KB/s`) and random-access latency (`us/op`) across two controlled
transfer sizes and file sizes, using a 16 KiB static I/O buffer (zero dynamic
`Malloc()` calls):

- **Sequential 512 B (`64 KiB` file, `TOSTIO51.DAT`):** 128 sequential
  512-byte `Fwrite` calls followed by 128 sequential 512-byte `Fread` calls.
  This exposes per-call GEMDOS and FAT overhead on single-sector transfers.
- **Sequential 16 KiB (`256 KiB` file, `TOSTIO16.DAT`):** 16 sequential
  16 KiB `Fwrite` calls followed by 16 sequential 16 KiB `Fread` calls. The
  256 KiB file size exceeds TOS/EmuTOS's small sector cache so transfers hit
  real media.
- **Random 512 B (`256 KiB` file):** 128 `Fseek` + `Fread` operations and 128
  `Fseek` + `Fwrite` operations across precomputed deterministic sector-aligned
  offsets (with consecutive ops guaranteed to target distinct sectors).

Write timers include the closing `Fclose` so dirty GEMDOS sector buffers (BCBs)
are flushed inside the measured window; read timers open and close outside the
timed loop to isolate transfer speed from directory lookup overhead.

### `fs.fseek` — Seeking within large files

TOSter creates a 512 KiB test file (`TOSTSEEK.DAT`) inside a fresh `TOSTER.TMP`
folder using a deterministic byte pattern, closes it, reopens it read-only, and
times two aspects of `Fseek`:

- **Raw `Fseek` (`0 <-> 512 KiB`):** 64 `Fseek` calls (32 pairs alternating
  between `SEEK_END` `Fseek(0, handle, 2)` returning `524,288` and `SEEK_SET`
  `Fseek(0, handle, 0)` returning `0`) without reading data. This exposes
  whether an OS walks the FAT cluster chain eagerly inside `Fseek` (like
  EmuTOS) or defers it lazily until the next `Fread` / `Fwrite`.
- **Materialized `Fseek` + 1-byte `Fread` (`64 KiB`, `256 KiB`, `512 KiB`):**
  32 probes at each representative offset (`65,536`, `262,144`, and `524,287`).
  Each probe resets to offset `0` and reads 1 byte before seeking to the target
  offset and reading 1 byte, verifying the byte read at each offset. On classic
  FAT GEMDOS implementations that track only a single current-cluster cursor per
  open file, resetting to offset `0` moves the cursor back to the start of the
  file so each probe traverses the FAT chain again (filesystems or XFS drivers
  that cache cluster mappings per file may still avoid a full walk).

### `fs.fsfirst` — Directory enumeration (`Fsfirst` / `Fsnext`)

TOSter creates 64 empty 8.3 files (`FCR000.DAT` through `FCR063.DAT`) inside a
fresh `TOSTER.TMP` subdirectory (avoiding FAT12/FAT16 root-directory entry
limits and forcing the directory to span multiple 512-byte sectors), saves the
active GEMDOS Disk Transfer Address (`Fgetdta`) and installs a private `_DTA`
buffer (`Fsetdta`), then times 32 full directory scans using `Fsfirst` with
wildcard `FCR*.DAT` (attribute `0`, normal files) followed by `Fsnext` until
`ENMFIL` (`-49`) in a single `_hz_200` bracket.

Each scan must return exactly 64 matches and end with `ENMFIL`. The timed
loop counts matches without comparing filenames. The log counts only
successful scans as completed, but includes matches from a failed scan in
the entry total. A wrong count or search error, including `EFILNF` (`-33`,
no match) from `Fsfirst`, stops the scans and fails the benchmark.

TOSter leaves an existing `TOSTER.TMP` untouched. After scanning, even on
error, it restores the original DTA. If setup created the directory, TOSter
attempts to delete each file it created and then the directory itself.
Setup and cleanup errors also fail the benchmark.

Because the 64 files are created immediately before scanning and the loop scans
the same directory 32 times, measurements under NeoST/EmuTOS reflect
warm-cache directory traversal. Real Atari TOS and FreeMiNT/XFS drivers can
differ in wildcard matching rules and directory-sector caching.

### `fs.dcreate` — Directory operations (`Dcreate` / `Ddelete`)

TOSter creates a fresh `TOSTER.TMP` folder and measures three `Dcreate` /
`Ddelete` workloads using 8.3 directory names prefixed with `TOSTER`:

- **Immediate cycle (`TOSTERCY`):** 64 consecutive `Dcreate` / `Ddelete` pairs
  on the same name in the otherwise empty parent. Reusing one entry isolates
  steady-state directory allocation and removal from directory growth.
- **Batch create (`TOSTER00`–`TOSTER3F`):** creates 64 sibling directories in
  one timed pass. Their 32-byte FAT directory entries force the parent to span
  multiple 512-byte sectors without hitting the fixed-size FAT12/FAT16 root
  directory.
- **Batch delete:** deletes those 64 empty directories in a second timed pass.
  All 64 must have been verified present after creation before this phase runs.

Paths are formatted before timing. Each timer bracket includes only the GEMDOS
calls, return checks, ownership bookkeeping, and loop counters; validation and
cleanup are untimed. Exact-path `Fsfirst` checks use a private `_DTA` (saved
with `Fgetdta`, installed with `Fsetdta`, and restored before returning):
presence requires a zero return with the directory attribute (`0x10`), and
absence requires `EFILNF` (`-33`) while the parent directory still exists.
Validation lookups warm the directory cache before the deletion phase.

Cleanup removes only directories that this benchmark created. Setup, operation,
verification, and cleanup failures fail the affected result rows and are logged
with counts and signed GEMDOS error codes. TOSter leaves an existing
`TOSTER.TMP` untouched.

Directory benchmarks are intended for hard disks; running them on floppy media
is not recommended.

To avoid grinding slow floppy drives by accident, disk benchmarks default to
`TOSTER.TMP` in the current working directory only when TOSter runs from a hard
disk (`C:` or higher). On floppy drives (`A:` or `B:`), disk cases are skipped
unless you explicitly pass `--scratch` (or `scratch=` in `TOSTER.CFG`).

## Measurement notes

### Timer resolution

Timing cases measure groups of operations using the `_hz_200` clock, which
ticks every 5 ms. The batch case reads the clock around each allocation and
free phase, so its timings include repeated clock-read overhead. The
immediate-pair case reads the clock just once before and once after its loop.

### Display, report view, logging, and partial runs

In GEM, TOSter shows progress and the log in a fullscreen window, then
switches to the **Report** view. The report lists timings, byte sizes, counts,
and which results passed, were skipped, or failed. The same summary is
included in the log.

- Press `Tab` to switch views, `L` to show the **Log**, or `R` to show the
  **Report**. Use `Up` and `Down` to scroll and `Home` to return to the top of
  the current view.
- If logging was not enabled, press `S` to save `TOSTER.LOG` once. Other keys
  exit.
- Without GEM, TOSter prints the log and report to the console. Any key exits
  after the run; the view and save shortcuts are not available.

Log file output is disabled by default so normal desktop runs do not write to
disk. Logging and partial-run filtering can be configured via command-line
options or an optional `TOSTER.CFG` file in the working directory (command-line
options override `TOSTER.CFG`):

- `--log [path]` / `-l [path]` / `--log=<path>` enables logging. `--log` or
  `-l` without a path uses `TOSTER.LOG`. In `TOSTER.CFG`, use `log=<path>`.
- `--scratch <dir>` / `--scratch=<dir>` (or `scratch=<dir>` in `TOSTER.CFG`)
  chooses the base directory where filesystem benchmarks create `TOSTER.TMP`
  (also allowing explicit runs on floppies if desired).
- `--suite <name>` / `--suite=<name>` (or `suite=<name>` in `TOSTER.CFG`)
  selects a suite. `memory` / `mem` selects the memory cases, `fs` /
  `filesystem` selects filesystem cases, and `all` selects everything.
- `--only <id>` / `--only=<id>` (or `only=<id>` in `TOSTER.CFG`, e.g.
  `mem.query` or `fs.fopen`) runs a single registered benchmark case.
- `--list` lists all registered benchmark IDs and exits without running them.
