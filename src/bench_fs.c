#include "bench_fs.h"

#include "output.h"
#include "timing.h"

#include <mint/osbind.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * Number of read-only Fopen/Fclose pairs timed in one loop.
 * 512 pairs gives a solid _hz_200 tick count on an ACSI hard disk while
 * keeping runtime short enough for interactive use and headless CI.
 */
#define FOPEN_CLOSE_PAIRS 512UL
#define FOPEN_TEST_FILE_BYTES 1024L
#define FOPEN_TEST_FILENAME "TOSTOPEN.DAT"

/*
 * Workload parameters for small-file Fcreate/Fdelete benchmarking:
 * - 512 bytes equals one standard Atari FAT logical sector, forcing GEMDOS to
 *   allocate a cluster in the FAT and write real data (not just a 0-byte
 *   directory entry) while keeping total batch space tiny (64 KiB at 1 KiB
 *   clusters on our 8 MiB FAT16 image, fitting even on a 720 KiB floppy).
 * - 64 iterations per phase gives solid _hz_200 tick counts on real ST/ACSI
 *   media without making interactive or CI runs sluggish.
 */
#define FCREATE_FILE_BYTES 512L
#define FCREATE_CYCLE_COUNT 64UL
#define FCREATE_BATCH_COUNT 64UL
#define FCREATE_CYCLE_FILENAME "FCRCYC.DAT"

/*
 * Workload parameters for sequential and random Fread/Fwrite benchmarking:
 * - Two contrasting transfer/file sizes expose the difference between
 *   per-call GEMDOS/FAT overhead (512 B logical sectors over a 64 KiB file)
 *   and bulk DMA/ACSI transfer throughput (16 KiB chunks over a 256 KiB file).
 * - Keeping the static I/O buffer at 16 KiB preserves plenty of free RAM on
 *   512 KiB ST machines (even under stock TOS 2.06) while 256 KiB on disk
 *   easily exceeds TOS/EmuTOS's small sector buffer cache (BCB pool) and
 *   still fits comfortably on an 8 MiB HD image or 720 KiB floppy.
 * - Random I/O performs 128 deterministic sector-aligned 512 B operations
 *   across the 256 KiB file using offsets precomputed before starting timers.
 */
#define IO_SMALL_CHUNK_BYTES 512L
#define IO_SMALL_FILE_BYTES 65536UL
#define IO_SMALL_CALLS (IO_SMALL_FILE_BYTES / (unsigned long)IO_SMALL_CHUNK_BYTES)
#define IO_LARGE_CHUNK_BYTES 16384L
#define IO_LARGE_FILE_BYTES 262144UL
#define IO_LARGE_CALLS (IO_LARGE_FILE_BYTES / (unsigned long)IO_LARGE_CHUNK_BYTES)
#define IO_RANDOM_CHUNK_BYTES 512L
#define IO_RANDOM_OPS 128UL
#define IO_SMALL_FILENAME "TOSTIO51.DAT"
#define IO_LARGE_FILENAME "TOSTIO16.DAT"

/*
 * Workload parameters for large-file Fseek benchmarking:
 * - A 512 KiB file (512 clusters at 1 KiB/cluster on our 8 MiB FAT16 image)
 *   gives clear FAT cluster-chain traversal scaling across representative
 *   offsets (64 KiB, 256 KiB, and the final byte at 512 KiB - 1).
 * - GEMDOS kernels differ in when they walk the FAT cluster chain: EmuTOS
 *   walks the chain eagerly inside Fseek(), whereas some alternative
 *   implementations or XFS drivers may defer cluster resolution until the next
 *   Fread()/Fwrite(). We therefore time both raw Fseek() calls (64 calls:
 *   32 pairs of SEEK_END 512 KiB <-> SEEK_SET 0) and materialized Fseek() +
 *   1-byte Fread() probes that reset to offset 0 each iteration.
 */
#define FSEEK_FILE_BYTES 524288UL
#define FSEEK_WRITE_CALLS (FSEEK_FILE_BYTES / (unsigned long)IO_LARGE_CHUNK_BYTES)
#define FSEEK_RAW_PAIRS 32UL
#define FSEEK_RAW_CALLS (FSEEK_RAW_PAIRS * 2UL)
#define FSEEK_PROBES_PER_OFFSET 32UL
#define FSEEK_OFFSET_64K 65536L
#define FSEEK_OFFSET_256K 262144L
#define FSEEK_OFFSET_512K ((long)(FSEEK_FILE_BYTES - 1UL))
#define FSEEK_FILENAME "TOSTSEEK.DAT"

/*
 * Workload parameters for Fsfirst/Fsnext directory enumeration benchmarking:
 * - Creating 64 empty 8.3 files (FCR000.DAT .. FCR063.DAT) inside a fresh
 *   TOSTER.TMP subdirectory avoids FAT12/FAT16 root-directory slot limits
 *   and forces the subdirectory to span multiple 512-byte sectors (64 files *
 *   32 bytes/entry = 2,048 bytes, plus "." and ".." = 4+ directory sectors).
 * - Running 32 full directory scans inside one _hz_200 timing bracket visits
 *   2,048 matched entries (plus 32 terminating Fsnext() calls), giving a
 *   clean tick count while staying quick on real ST/ACSI media.
 * - GEMDOS trap_1 error codes are negative 32-bit longs: EFILNF (-33) means
 *   "no matching file" from Fsfirst(), while ENMFIL (-49) means "no more
 *   matching files" at the normal end of an Fsnext() loop.
 */
#define FSFIRST_FILE_COUNT 64UL
#define FSFIRST_SCAN_COUNT 32UL
#define FSFIRST_PATTERN "FCR*.DAT"

/*
 * Workload parameters for Dcreate/Ddelete directory operations:
 * - 64 immediate create/delete pairs reuse one directory slot in a fresh
 *   TOSTER.TMP parent, measuring steady-state directory allocation/removal.
 * - 64 sibling directories force the parent to span several 512-byte sectors
 *   (64 * 32-byte FAT entries = 2,048 bytes plus "." and ".."), while avoiding
 *   the fixed-size FAT12/FAT16 root directory.
 * - Directory names keep the TOSTER prefix within TOS 8.3 limits: TOSTERCY is
 *   exactly 8 characters, and TOSTER00..TOSTER3F use a two-digit hex suffix.
 */
#define DCREATE_CYCLE_COUNT 64UL
#define DCREATE_BATCH_COUNT 64UL
#define DCREATE_CYCLE_DIRNAME "TOSTERCY"

/*
 * GEMDOS Fsfirst() uses attr = 0x10 (FA_DIR) to find directories, returns
 * EFILNF (-33) when an exact path does not match, and reports a directory
 * match in the _DTA attribute byte. ENMFIL (-49) is only the Fsnext() end
 * marker, not an exact-path miss.
 */
#define GEMDOS_EFILNF (-33L)
#define GEMDOS_ENMFIL (-49L)
#define GEMDOS_FA_DIR 0x10U

/*
 * Shared 16 KiB static I/O buffer reused across fs.io and fs.fseek so adding
 * large-file disk benchmarks costs zero extra RAM on 512 KiB ST machines and
 * performs zero dynamic Malloc() calls.
 */
static unsigned char fs_io_buf[IO_LARGE_CHUNK_BYTES];

/*
 * Shared batch filename table and created-file flags in static .bss (~7.5 KiB)
 * reused across fs.fcreate and fs.fsfirst so neither case performs dynamic
 * Malloc() calls or inflates RAM footprint on 512 KiB ST machines.
 */
static unsigned char fs_batch_created[FCREATE_BATCH_COUNT];
static char fs_batch_paths[FCREATE_BATCH_COUNT][BENCH_PATH_MAX + 20U];
_Static_assert(FSFIRST_FILE_COUNT <= FCREATE_BATCH_COUNT,
               "fs_batch_* buffers must hold FSFIRST_FILE_COUNT entries");
_Static_assert(DCREATE_BATCH_COUNT <= FCREATE_BATCH_COUNT,
               "fs_batch_* buffers must hold DCREATE_BATCH_COUNT entries");

/*
 * Measure GEMDOS Fopen/Fclose overhead on an existing 1024-byte file.
 *
 * In Atari TOS / GEMDOS:
 * - Fcreate(path, 0) creates or truncates a normal file (attr 0) and returns
 *   a 32-bit signed long: non-negative values (0..32767) are a valid 16-bit
 *   file handle, while negative values are GEMDOS error codes (e.g. -33
 *   EFILNF, -35 ENHNDL, -36 EACCDN).
 * - Fopen(path, 0) opens an existing file read-only (mode 0 = FO_READ) using
 *   the same signed-long return convention. Always check handle < 0L before
 *   casting to (short) for Fread/Fwrite/Fclose.
 * - Fdelete(path) removes a file and returns 0 on success.
 * - Dcreate(dir) / Ddelete(dir) create and remove directories (8.3 TOS names).
 */
int bench_fs_fopen_close(struct bench_ctx *ctx)
{
    static unsigned char file_payload[FOPEN_TEST_FILE_BYTES];
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char file_path[BENCH_PATH_MAX + 20U];
    long handle;
    long dir_err;
    long written;
    unsigned long attempts = 0;
    unsigned long pairs = 0;
    unsigned long open_failures = 0;
    unsigned long close_failures = 0;
    unsigned long cleanup_failures = 0;
    long last_error = 0;
    unsigned long i;
    uint32_t start;
    uint32_t ticks;
    enum bench_status status;

    output_puts("Running Fopen/Fclose read-only pairs...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Fopen/Fclose read-only pairs: skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fopen/Fclose read-only pairs",
                          "no scratch directory");
        return 1;
    }

    snprintf(file_path, sizeof(file_path), "%s\\%s",
             scratch_dir, FOPEN_TEST_FILENAME);

    /*
     * Require creating a brand-new scratch directory so we never truncate or
     * delete pre-existing files inside an existing TOSTER.TMP directory.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Fopen/Fclose read-only pairs: setup Dcreate(%s) failed "
                      "(%ld); refusing to use existing or unwritable directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fopen/Fclose read-only pairs",
                          "Dcreate scratch dir failed");
        return 1;
    }

    /* Populate a deterministic 1024-byte file so directory + FAT entries exist. */
    for (i = 0; i < (unsigned long)FOPEN_TEST_FILE_BYTES; ++i) {
        file_payload[i] = (unsigned char)(i & 0xffUL);
    }

    handle = Fcreate(file_path, 0);
    if (handle < 0L) {
        output_printf("Fopen/Fclose read-only pairs: setup Fcreate(%s) failed (%ld)",
                      file_path, handle);
        if (Ddelete(scratch_dir) != 0L) {
            ++cleanup_failures;
        }
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fopen/Fclose read-only pairs",
                          "Fcreate setup failed");
        return 1;
    }

    written = Fwrite((short)handle, FOPEN_TEST_FILE_BYTES, file_payload);
    if (Fclose((short)handle) != 0L || written != FOPEN_TEST_FILE_BYTES) {
        output_printf("Fopen/Fclose read-only pairs: setup Fwrite/Fclose failed "
                      "(wrote %ld/%ld bytes)",
                      written, FOPEN_TEST_FILE_BYTES);
        if (Fdelete(file_path) != 0L) {
            ++cleanup_failures;
        }
        if (Ddelete(scratch_dir) != 0L) {
            ++cleanup_failures;
        }
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fopen/Fclose read-only pairs",
                          "Fwrite setup failed");
        return 1;
    }

    /* Time repeated read-only Fopen/Fclose pairs with one _hz_200 bracket. */
    start = timing_read_hz_200();
    for (i = 0; i < FOPEN_CLOSE_PAIRS; ++i) {
        ++attempts;
        handle = Fopen(file_path, 0);
        if (handle < 0L) {
            ++open_failures;
            last_error = handle;
            break;
        }
        if (Fclose((short)handle) != 0L) {
            ++close_failures;
            break;
        }
        ++pairs;
    }
    ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    if (Fdelete(file_path) != 0L) {
        ++cleanup_failures;
    }
    if (Ddelete(scratch_dir) != 0L) {
        ++cleanup_failures;
    }

    timing_report_rate("Fopen/Fclose read-only pairs",
                       ticks, attempts, "pair attempts", "pair");
    output_printf("  file: %s (%ld bytes); completed pairs: %lu; "
                  "open failures: %lu (last err %ld); close failures: %lu; "
                  "cleanup failures: %lu",
                  file_path, FOPEN_TEST_FILE_BYTES, pairs,
                  open_failures, last_error, close_failures, cleanup_failures);

    status = (open_failures == 0 && close_failures == 0 &&
              cleanup_failures == 0 && pairs == FOPEN_CLOSE_PAIRS)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fopen/Fclose read-only pairs",
                      ticks, attempts, "pair", status, NULL);
    return 1;
}

/*
 * Format one 8.3 TOS filename inside scratch_dir for the batch create/delete
 * workload (e.g. "C:\TOSTER.TMP\FCR000.DAT"). Classic TOS FAT12/FAT16 only
 * accepts 8.3 uppercase filenames, so keeping names strictly within 8.3 works
 * identically across TOS 1.x-4.x, EmuTOS, MagiC, and FreeMiNT.
 */
static void format_batch_file_path(char *out, size_t out_size,
                                   const char *scratch_dir,
                                   unsigned long index)
{
    snprintf(out, out_size, "%s\\FCR%03lu.DAT", scratch_dir, index);
}

/*
 * Measure GEMDOS Fcreate/Fdelete performance on small 512-byte files inside a
 * fresh, isolated TOSTER.TMP directory.
 *
 * We run two complementary workloads so directory growth is separated from
 * steady-state single-file overhead:
 * 1. Immediate cycle: repeatedly Fcreate + Fwrite(512) + Fclose + Fdelete the
 *    same file (FCRCYC.DAT) in an empty directory (constant directory size).
 * 2. Batch create then batch delete: create 64 distinct files (FCR000.DAT ..
 *    FCR063.DAT) in one timed bracket, then delete all 64 in a second timed
 *    bracket. This isolates creation cost from deletion cost and exposes how
 *    GEMDOS/FAT handles multi-sector directory entry scans and cluster reuse.
 */
int bench_fs_create_delete(struct bench_ctx *ctx)
{
    /*
     * Keep payload in static .bss storage (alongside the shared
     * fs_batch_created / fs_batch_paths tables) so this benchmark performs
     * zero Malloc() calls and never perturbs the GEMDOS heap between cases.
     */
    static unsigned char small_payload[FCREATE_FILE_BYTES];
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char file_path[BENCH_PATH_MAX + 20U];
    long dir_err;
    long handle;
    long written;
    long close_err;
    long del_err;
    unsigned long i;
    uint32_t start;
    uint32_t cycle_ticks = 0;
    uint32_t create_ticks = 0;
    uint32_t delete_ticks = 0;
    unsigned long cycle_attempts = 0;
    unsigned long cycle_completed = 0;
    unsigned long cycle_create_failures = 0;
    unsigned long cycle_write_failures = 0;
    unsigned long cycle_close_failures = 0;
    unsigned long cycle_delete_failures = 0;
    unsigned long cycle_cleanup_failures = 0;
    long cycle_last_error = 0;
    unsigned long batch_create_attempts = 0;
    unsigned long batch_created_count = 0;
    unsigned long batch_create_failures = 0;
    unsigned long batch_write_failures = 0;
    unsigned long batch_close_failures = 0;
    long batch_create_last_error = 0;
    unsigned long batch_delete_attempts = 0;
    unsigned long batch_deleted_count = 0;
    unsigned long batch_delete_failures = 0;
    long batch_delete_last_error = 0;
    unsigned long batch_cleanup_failures = 0;
    unsigned long dir_cleanup_failures = 0;
    int cycle_ok;
    int batch_create_ok = 0;
    int batch_delete_ran = 0;
    enum bench_status cycle_status;
    enum bench_status create_status;
    enum bench_status delete_status;

    output_puts("Running Fcreate/Fdelete small-file benchmarks...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Fcreate/Fdelete small files: skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fcreate/Fdelete small files (cycle)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fcreate small files (batch)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fdelete small files (batch)",
                          "no scratch directory");
        return 1;
    }

    /*
     * Require a brand-new scratch directory so we never overwrite or remove
     * pre-existing files inside an existing TOSTER.TMP directory.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Fcreate/Fdelete small files: setup Dcreate(%s) failed "
                      "(%ld); refusing to use existing or unwritable directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fcreate/Fdelete small files (cycle)",
                          "Dcreate scratch dir failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fcreate small files (batch)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fdelete small files (batch)",
                          "setup Dcreate failed");
        return 1;
    }

    for (i = 0; i < (unsigned long)FCREATE_FILE_BYTES; ++i) {
        small_payload[i] = (unsigned char)((i * 3UL + 17UL) & 0xffUL);
    }
    memset(fs_batch_created, 0, sizeof(fs_batch_created));
    for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
        format_batch_file_path(fs_batch_paths[i], sizeof(fs_batch_paths[i]),
                               scratch_dir, i);
    }

    /*
     * Phase 1: Immediate create/write/close/delete cycle on one filename in an
     * otherwise empty directory.
     */
    snprintf(file_path, sizeof(file_path), "%s\\%s",
             scratch_dir, FCREATE_CYCLE_FILENAME);

    start = timing_read_hz_200();
    for (i = 0; i < FCREATE_CYCLE_COUNT; ++i) {
        int file_exists = 0;

        ++cycle_attempts;
        handle = Fcreate(file_path, 0);
        if (handle < 0L) {
            ++cycle_create_failures;
            cycle_last_error = handle;
            break;
        }
        file_exists = 1;

        written = Fwrite((short)handle, FCREATE_FILE_BYTES, small_payload);
        close_err = Fclose((short)handle);
        if (written != FCREATE_FILE_BYTES) {
            ++cycle_write_failures;
            cycle_last_error = written;
            if (close_err != 0L) {
                ++cycle_close_failures;
            }
            if (file_exists && Fdelete(file_path) != 0L) {
                ++cycle_cleanup_failures;
            }
            break;
        }
        if (close_err != 0L) {
            ++cycle_close_failures;
            cycle_last_error = close_err;
            if (file_exists && Fdelete(file_path) != 0L) {
                ++cycle_cleanup_failures;
            }
            break;
        }

        del_err = Fdelete(file_path);
        if (del_err != 0L) {
            ++cycle_delete_failures;
            cycle_last_error = del_err;
            if (Fdelete(file_path) != 0L) {
                ++cycle_cleanup_failures;
            }
            break;
        }
        ++cycle_completed;
    }
    cycle_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    cycle_ok = (cycle_create_failures == 0 && cycle_write_failures == 0 &&
                cycle_close_failures == 0 && cycle_delete_failures == 0 &&
                cycle_cleanup_failures == 0 &&
                cycle_completed == FCREATE_CYCLE_COUNT);

    /*
     * Phase 2: Batch create 64 distinct small files inside TOSTER.TMP.
     * Skip the batch phases if Phase 1 failed so we don't cascade errors on a
     * full or read-only volume.
     */
    if (cycle_ok) {
        start = timing_read_hz_200();
        for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
            ++batch_create_attempts;
            handle = Fcreate(fs_batch_paths[i], 0);
            if (handle < 0L) {
                ++batch_create_failures;
                batch_create_last_error = handle;
                break;
            }
            fs_batch_created[i] = 1U;

            written = Fwrite((short)handle, FCREATE_FILE_BYTES, small_payload);
            close_err = Fclose((short)handle);
            if (written != FCREATE_FILE_BYTES) {
                ++batch_write_failures;
                batch_create_last_error = written;
                if (close_err != 0L) {
                    ++batch_close_failures;
                }
                break;
            }
            if (close_err != 0L) {
                ++batch_close_failures;
                batch_create_last_error = close_err;
                break;
            }
            ++batch_created_count;
        }
        create_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

        batch_create_ok = (batch_create_failures == 0 &&
                           batch_write_failures == 0 &&
                           batch_close_failures == 0 &&
                           batch_created_count == FCREATE_BATCH_COUNT);

        /*
         * Phase 3: Batch delete all 64 files in their own timed bracket if
         * Phase 2 completed cleanly.
         */
        if (batch_create_ok) {
            batch_delete_ran = 1;
            start = timing_read_hz_200();
            for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
                ++batch_delete_attempts;
                del_err = Fdelete(fs_batch_paths[i]);
                if (del_err != 0L) {
                    ++batch_delete_failures;
                    batch_delete_last_error = del_err;
                    break;
                }
                fs_batch_created[i] = 0U;
                ++batch_deleted_count;
            }
            delete_ticks = timing_elapsed_ticks(start, timing_read_hz_200());
        }

        /* Remove any batch files left behind after a create or delete error. */
        for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
            if (fs_batch_created[i] != 0U) {
                if (Fdelete(fs_batch_paths[i]) == 0L) {
                    fs_batch_created[i] = 0U;
                } else {
                    ++batch_cleanup_failures;
                }
            }
        }
    }

    if (Ddelete(scratch_dir) != 0L) {
        ++dir_cleanup_failures;
    }

    /* Emit logs and record structured results for all three sub-metrics. */
    timing_report_rate("Fcreate/Fdelete small files (cycle)",
                       cycle_ticks, cycle_attempts, "cycle attempts", "cycle");
    output_printf("  file size: %ld bytes; completed cycles: %lu; "
                  "create failures: %lu; write failures: %lu; "
                  "close failures: %lu; delete failures: %lu (last err %ld); "
                  "cleanup failures: %lu",
                  FCREATE_FILE_BYTES, cycle_completed,
                  cycle_create_failures, cycle_write_failures,
                  cycle_close_failures, cycle_delete_failures,
                  cycle_last_error,
                  cycle_cleanup_failures +
                      (cycle_ok ? 0UL : dir_cleanup_failures));

    cycle_status = cycle_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fcreate/Fdelete small files (cycle)",
                      cycle_ticks, cycle_attempts, "cycle", cycle_status, NULL);

    if (!cycle_ok) {
        output_puts("Fcreate small files (batch): skipped after cycle failure");
        output_puts("Fdelete small files (batch): skipped after cycle failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fcreate small files (batch)",
                          "skipped after cycle failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fdelete small files (batch)",
                          "skipped after cycle failure");
        return 1;
    }

    timing_report_rate("Fcreate small files (batch)",
                       create_ticks, batch_create_attempts,
                       "file attempts", "file");
    output_printf("  file size: %ld bytes; created files: %lu/%lu; "
                  "create failures: %lu; write failures: %lu; "
                  "close failures: %lu (last err %ld); cleanup failures: %lu",
                  FCREATE_FILE_BYTES, batch_created_count, FCREATE_BATCH_COUNT,
                  batch_create_failures, batch_write_failures,
                  batch_close_failures, batch_create_last_error,
                  batch_delete_ran ? 0UL
                                   : (batch_cleanup_failures +
                                      dir_cleanup_failures));

    create_status = batch_create_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fcreate small files (batch)",
                      create_ticks, batch_create_attempts,
                      "file", create_status, NULL);

    if (!batch_delete_ran) {
        output_puts("Fdelete small files (batch): skipped after batch create failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fdelete small files (batch)",
                          "skipped after batch create failure");
        return 1;
    }

    timing_report_rate("Fdelete small files (batch)",
                       delete_ticks, batch_delete_attempts,
                       "file attempts", "file");
    output_printf("  deleted files: %lu/%lu; delete failures: %lu "
                  "(last err %ld); cleanup failures: %lu",
                  batch_deleted_count, FCREATE_BATCH_COUNT,
                  batch_delete_failures, batch_delete_last_error,
                  batch_cleanup_failures + dir_cleanup_failures);

    delete_status = (batch_delete_failures == 0 &&
                     batch_cleanup_failures == 0 &&
                     dir_cleanup_failures == 0 &&
                     batch_deleted_count == FCREATE_BATCH_COUNT)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fdelete small files (batch)",
                      delete_ticks, batch_delete_attempts,
                      "file", delete_status, NULL);
    return 1;
}

struct io_phase_stats {
    uint32_t ticks;
    unsigned long bytes;
    unsigned long calls;
    unsigned long open_failures;
    unsigned long seek_failures;
    unsigned long io_failures;
    unsigned long close_failures;
    long last_error;
    int ok;
};

/*
 * Run one sequential Fwrite pass on a brand-new file created at path.
 *
 * On Atari TOS / GEMDOS (and EmuTOS / MagiC), Fwrite() may leave dirty data
 * or FAT sectors buffered in the OS sector cache (BCBs) until Fclose()
 * flushes them to the drive. Including Fclose() inside the timed window
 * guarantees we measure real flushed writes rather than cached writes.
 */
static void run_seq_write_phase(const char *path, unsigned char *buf,
                                long chunk_bytes, unsigned long total_calls,
                                int *file_exists, struct io_phase_stats *st)
{
    long handle;
    long written;
    long close_err;
    unsigned long i;
    uint32_t start;

    memset(st, 0, sizeof(*st));

    handle = Fcreate(path, 0);
    if (handle < 0L) {
        st->open_failures = 1UL;
        st->last_error = handle;
        return;
    }
    *file_exists = 1;

    start = timing_read_hz_200();
    for (i = 0; i < total_calls; ++i) {
        ++st->calls;
        written = Fwrite((short)handle, chunk_bytes, buf);
        if (written > 0L) {
            st->bytes += (unsigned long)written;
        }
        if (written != chunk_bytes) {
            ++st->io_failures;
            st->last_error = written;
            break;
        }
    }
    close_err = Fclose((short)handle);
    st->ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    if (close_err != 0L) {
        ++st->close_failures;
        if (st->last_error == 0L) {
            st->last_error = close_err;
        }
    }

    st->ok = (st->open_failures == 0UL && st->io_failures == 0UL &&
              st->close_failures == 0UL && st->calls == total_calls &&
              st->bytes == total_calls * (unsigned long)chunk_bytes);
}

/*
 * Run one sequential read-only Fread pass over an existing file.
 * Opening and closing outside the timed window isolates raw Fread() transfer
 * speed from directory-lookup overhead (which fs.fopen already measures).
 */
static void run_seq_read_phase(const char *path, unsigned char *buf,
                               long chunk_bytes, unsigned long total_calls,
                               struct io_phase_stats *st)
{
    long handle;
    long got;
    long close_err;
    unsigned long i;
    uint32_t start;

    memset(st, 0, sizeof(*st));

    /* Mode 0 = FO_READ (read-only). */
    handle = Fopen(path, 0);
    if (handle < 0L) {
        st->open_failures = 1UL;
        st->last_error = handle;
        return;
    }

    start = timing_read_hz_200();
    for (i = 0; i < total_calls; ++i) {
        ++st->calls;
        got = Fread((short)handle, chunk_bytes, buf);
        if (got > 0L) {
            st->bytes += (unsigned long)got;
        }
        if (got != chunk_bytes) {
            ++st->io_failures;
            st->last_error = got;
            break;
        }
    }
    st->ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    close_err = Fclose((short)handle);
    if (close_err != 0L) {
        ++st->close_failures;
        if (st->last_error == 0L) {
            st->last_error = close_err;
        }
    }

    st->ok = (st->open_failures == 0UL && st->io_failures == 0UL &&
              st->close_failures == 0UL && st->calls == total_calls &&
              st->bytes == total_calls * (unsigned long)chunk_bytes);
}

/*
 * Run one deterministic random-access pass (Fseek + Fread or Fseek + Fwrite)
 * using precomputed sector-aligned offsets so no PRNG arithmetic runs inside
 * the timed loop.
 *
 * In GEMDOS:
 * - Fseek(offset, handle, 0) seeks from the start of the file (SEEK_SET) and
 *   returns the resulting absolute byte offset, or a negative error code.
 * - Fopen(path, 0) opens read-only (FO_READ); Fopen(path, 2) opens read/write
 *   (FO_RW) without truncating the existing file.
 */
static void run_random_io_phase(const char *path, unsigned char *buf,
                                const long *offsets, unsigned long op_count,
                                long chunk_bytes, int is_write,
                                struct io_phase_stats *st)
{
    long handle;
    long pos;
    long transferred;
    long close_err;
    unsigned long i;
    uint32_t start;

    memset(st, 0, sizeof(*st));

    handle = Fopen(path, is_write ? 2 : 0);
    if (handle < 0L) {
        st->open_failures = 1UL;
        st->last_error = handle;
        return;
    }

    start = timing_read_hz_200();
    for (i = 0; i < op_count; ++i) {
        ++st->calls;
        pos = Fseek(offsets[i], (short)handle, 0);
        if (pos != offsets[i]) {
            ++st->seek_failures;
            st->last_error = pos;
            break;
        }
        transferred = is_write
            ? Fwrite((short)handle, chunk_bytes, buf)
            : Fread((short)handle, chunk_bytes, buf);
        if (transferred > 0L) {
            st->bytes += (unsigned long)transferred;
        }
        if (transferred != chunk_bytes) {
            ++st->io_failures;
            st->last_error = transferred;
            break;
        }
    }

    if (is_write) {
        /* Flush dirty BCB sector buffers inside the write timing window. */
        close_err = Fclose((short)handle);
        st->ticks = timing_elapsed_ticks(start, timing_read_hz_200());
    } else {
        st->ticks = timing_elapsed_ticks(start, timing_read_hz_200());
        close_err = Fclose((short)handle);
    }

    if (close_err != 0L) {
        ++st->close_failures;
        if (st->last_error == 0L) {
            st->last_error = close_err;
        }
    }

    st->ok = (st->open_failures == 0UL && st->seek_failures == 0UL &&
              st->io_failures == 0UL && st->close_failures == 0UL &&
              st->calls == op_count &&
              st->bytes == op_count * (unsigned long)chunk_bytes);
}

/*
 * Measure GEMDOS Fread/Fwrite sequential throughput and random I/O latency
 * across controlled transfer sizes and file sizes inside a fresh TOSTER.TMP:
 * 1. Sequential Fwrite / Fread in 512 B chunks over a 64 KiB file (TOSTIO51.DAT)
 * 2. Sequential Fwrite / Fread in 16 KiB chunks over a 256 KiB file (TOSTIO16.DAT)
 * 3. Random 512 B Fread / Fwrite (128 precomputed sector offsets) over the
 *    256 KiB file.
 */
int bench_fs_read_write(struct bench_ctx *ctx)
{
    /* Static .bss storage keeps zero dynamic Malloc() calls. */
    static long rand_offsets[IO_RANDOM_OPS];
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char small_path[BENCH_PATH_MAX + 20U];
    char large_path[BENCH_PATH_MAX + 20U];
    long dir_err;
    unsigned long i;
    uint32_t rng_state = 0x544f5338UL; /* Deterministic seed ("TOS8") */
    unsigned long num_sectors =
        IO_LARGE_FILE_BYTES / (unsigned long)IO_RANDOM_CHUNK_BYTES;
    unsigned long prev_sector = num_sectors;
    int small_exists = 0;
    int large_exists = 0;
    unsigned long cleanup_failures = 0;
    struct io_phase_stats small_wr;
    struct io_phase_stats small_rd;
    struct io_phase_stats large_wr;
    struct io_phase_stats large_rd;
    struct io_phase_stats rand_rd;
    struct io_phase_stats rand_wr;
    int small_rd_ran = 0;
    int large_wr_ran = 0;
    int large_rd_ran = 0;
    int rand_rd_ran = 0;
    int rand_wr_ran = 0;
    enum bench_status status;

    output_puts("Running Fread/Fwrite sequential and random I/O benchmarks...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Fread/Fwrite I/O: skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite seq 512 B (64 KiB)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 512 B (64 KiB)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite seq 16 KiB (256 KiB)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 16 KiB (256 KiB)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread random 512 B (256 KiB)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite random 512 B (256 KiB)",
                          "no scratch directory");
        return 1;
    }

    /*
     * Require a brand-new scratch directory so we never overwrite or remove
     * pre-existing files inside an existing TOSTER.TMP directory.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Fread/Fwrite I/O: setup Dcreate(%s) failed (%ld); "
                      "refusing to use existing or unwritable directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite seq 512 B (64 KiB)",
                          "Dcreate scratch dir failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 512 B (64 KiB)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite seq 16 KiB (256 KiB)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 16 KiB (256 KiB)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread random 512 B (256 KiB)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite random 512 B (256 KiB)",
                          "setup Dcreate failed");
        return 1;
    }

    snprintf(small_path, sizeof(small_path), "%s\\%s",
             scratch_dir, IO_SMALL_FILENAME);
    snprintf(large_path, sizeof(large_path), "%s\\%s",
             scratch_dir, IO_LARGE_FILENAME);

    /* Fill static payload buffer and precompute deterministic random offsets. */
    for (i = 0; i < (unsigned long)IO_LARGE_CHUNK_BYTES; ++i) {
        fs_io_buf[i] = (unsigned char)((i * 5UL + 11UL) & 0xffUL);
    }
    for (i = 0; i < IO_RANDOM_OPS; ++i) {
        unsigned long sector;

        rng_state = rng_state * 1664525UL + 1013904223UL;
        sector = (unsigned long)((rng_state >> 16) % num_sectors);
        /* Avoid two consecutive ops hitting the exact same cached sector. */
        if (sector == prev_sector) {
            sector = (sector + 17UL) % num_sectors;
        }
        prev_sector = sector;
        rand_offsets[i] = (long)(sector * (unsigned long)IO_RANDOM_CHUNK_BYTES);
    }

    memset(&small_wr, 0, sizeof(small_wr));
    memset(&small_rd, 0, sizeof(small_rd));
    memset(&large_wr, 0, sizeof(large_wr));
    memset(&large_rd, 0, sizeof(large_rd));
    memset(&rand_rd, 0, sizeof(rand_rd));
    memset(&rand_wr, 0, sizeof(rand_wr));

    /* Phase 1: 512 B sequential write & read over a 64 KiB file. */
    run_seq_write_phase(small_path, fs_io_buf, IO_SMALL_CHUNK_BYTES,
                        IO_SMALL_CALLS, &small_exists, &small_wr);
    if (small_wr.ok) {
        small_rd_ran = 1;
        run_seq_read_phase(small_path, fs_io_buf, IO_SMALL_CHUNK_BYTES,
                           IO_SMALL_CALLS, &small_rd);
    }
    if (small_exists) {
        if (Fdelete(small_path) == 0L) {
            small_exists = 0;
        } else {
            ++cleanup_failures;
        }
    }

    /*
     * Phase 2: 16 KiB sequential write & read plus 512 B random read & write
     * over a 256 KiB file. Skip if the 64 KiB write failed (e.g. disk full).
     */
    if (small_wr.ok && cleanup_failures == 0UL) {
        /* Restore deterministic write pattern in fs_io_buf before writing. */
        for (i = 0; i < (unsigned long)IO_LARGE_CHUNK_BYTES; ++i) {
            fs_io_buf[i] = (unsigned char)((i * 5UL + 11UL) & 0xffUL);
        }
        large_wr_ran = 1;
        run_seq_write_phase(large_path, fs_io_buf, IO_LARGE_CHUNK_BYTES,
                            IO_LARGE_CALLS, &large_exists, &large_wr);
        if (large_wr.ok) {
            large_rd_ran = 1;
            run_seq_read_phase(large_path, fs_io_buf, IO_LARGE_CHUNK_BYTES,
                               IO_LARGE_CALLS, &large_rd);

            rand_rd_ran = 1;
            run_random_io_phase(large_path, fs_io_buf, rand_offsets,
                                IO_RANDOM_OPS, IO_RANDOM_CHUNK_BYTES,
                                0, &rand_rd);

            rand_wr_ran = 1;
            run_random_io_phase(large_path, fs_io_buf, rand_offsets,
                                IO_RANDOM_OPS, IO_RANDOM_CHUNK_BYTES,
                                1, &rand_wr);
        }
        if (large_exists) {
            if (Fdelete(large_path) == 0L) {
                large_exists = 0;
            } else {
                ++cleanup_failures;
            }
        }
    }

    if (Ddelete(scratch_dir) != 0L) {
        ++cleanup_failures;
    }

    /* Log and record Phase 1 results. */
    timing_report_throughput("Fwrite seq 512 B (64 KiB)",
                             small_wr.ticks, small_wr.bytes, small_wr.calls);
    output_printf("  chunk: %ld bytes; open failures: %lu; write failures: %lu; "
                  "close failures: %lu (last err %ld)",
                  IO_SMALL_CHUNK_BYTES, small_wr.open_failures,
                  small_wr.io_failures, small_wr.close_failures,
                  small_wr.last_error);
    status = small_wr.ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_throughput(ctx, BENCH_SUBSYS_FILESYSTEM,
                            "Fwrite seq 512 B (64 KiB)",
                            small_wr.ticks, small_wr.bytes, status, NULL);

    if (small_rd_ran) {
        timing_report_throughput("Fread seq 512 B (64 KiB)",
                                 small_rd.ticks, small_rd.bytes, small_rd.calls);
        output_printf("  chunk: %ld bytes; open failures: %lu; "
                      "read failures: %lu; close failures: %lu (last err %ld)",
                      IO_SMALL_CHUNK_BYTES, small_rd.open_failures,
                      small_rd.io_failures, small_rd.close_failures,
                      small_rd.last_error);
        status = (small_rd.ok && (large_wr_ran || cleanup_failures == 0UL))
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;
        bench_record_throughput(ctx, BENCH_SUBSYS_FILESYSTEM,
                                "Fread seq 512 B (64 KiB)",
                                small_rd.ticks, small_rd.bytes, status, NULL);
    } else {
        output_puts("Fread seq 512 B (64 KiB): skipped after small write failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 512 B (64 KiB)",
                          "skipped after write failure");
    }

    /* Log and record Phase 2 results. */
    if (!large_wr_ran) {
        output_printf("Fwrite seq 16 KiB (256 KiB): skipped after small I/O failure; "
                      "cleanup failures: %lu", cleanup_failures);
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite seq 16 KiB (256 KiB)",
                          "skipped after small I/O failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 16 KiB (256 KiB)",
                          "skipped after small I/O failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread random 512 B (256 KiB)",
                          "skipped after small I/O failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite random 512 B (256 KiB)",
                          "skipped after small I/O failure");
        return 1;
    }

    timing_report_throughput("Fwrite seq 16 KiB (256 KiB)",
                             large_wr.ticks, large_wr.bytes, large_wr.calls);
    output_printf("  chunk: %ld bytes; open failures: %lu; write failures: %lu; "
                  "close failures: %lu (last err %ld)",
                  IO_LARGE_CHUNK_BYTES, large_wr.open_failures,
                  large_wr.io_failures, large_wr.close_failures,
                  large_wr.last_error);
    status = large_wr.ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_throughput(ctx, BENCH_SUBSYS_FILESYSTEM,
                            "Fwrite seq 16 KiB (256 KiB)",
                            large_wr.ticks, large_wr.bytes, status, NULL);

    if (!large_rd_ran) {
        output_printf("Fread seq 16 KiB (256 KiB): skipped after large write failure; "
                      "cleanup failures: %lu", cleanup_failures);
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread seq 16 KiB (256 KiB)",
                          "skipped after write failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread random 512 B (256 KiB)",
                          "skipped after write failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite random 512 B (256 KiB)",
                          "skipped after write failure");
        return 1;
    }

    timing_report_throughput("Fread seq 16 KiB (256 KiB)",
                             large_rd.ticks, large_rd.bytes, large_rd.calls);
    output_printf("  chunk: %ld bytes; open failures: %lu; read failures: %lu; "
                  "close failures: %lu (last err %ld)",
                  IO_LARGE_CHUNK_BYTES, large_rd.open_failures,
                  large_rd.io_failures, large_rd.close_failures,
                  large_rd.last_error);
    status = large_rd.ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_throughput(ctx, BENCH_SUBSYS_FILESYSTEM,
                            "Fread seq 16 KiB (256 KiB)",
                            large_rd.ticks, large_rd.bytes, status, NULL);

    if (rand_rd_ran) {
        timing_report_rate("Fread random 512 B (256 KiB)",
                           rand_rd.ticks, rand_rd.calls, "op attempts", "op");
        output_printf("  bytes: %lu; open failures: %lu; seek failures: %lu; "
                      "read failures: %lu; close failures: %lu (last err %ld)",
                      rand_rd.bytes, rand_rd.open_failures,
                      rand_rd.seek_failures, rand_rd.io_failures,
                      rand_rd.close_failures, rand_rd.last_error);
        status = rand_rd.ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
        bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fread random 512 B (256 KiB)",
                          rand_rd.ticks, rand_rd.calls, "op", status, NULL);
    }

    if (rand_wr_ran) {
        timing_report_rate("Fwrite random 512 B (256 KiB)",
                           rand_wr.ticks, rand_wr.calls, "op attempts", "op");
        output_printf("  bytes: %lu; open failures: %lu; seek failures: %lu; "
                      "write failures: %lu; close failures: %lu "
                      "(last err %ld); cleanup failures: %lu",
                      rand_wr.bytes, rand_wr.open_failures,
                      rand_wr.seek_failures, rand_wr.io_failures,
                      rand_wr.close_failures, rand_wr.last_error,
                      cleanup_failures);
        status = (rand_wr.ok && cleanup_failures == 0UL)
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;
        bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fwrite random 512 B (256 KiB)",
                          rand_wr.ticks, rand_wr.calls, "op", status, NULL);
    }

    return 1;
}

struct fseek_probe_stats {
    uint32_t ticks;
    unsigned long attempts;
    unsigned long completed;
    unsigned long seek_failures;
    unsigned long read_failures;
    unsigned long verify_failures;
    long last_error;
    int ok;
};

/*
 * Deterministic tag bytes stamped at the start (offset 0) and end (offset
 * 16383) of each 16 KiB block in TOSTSEEK.DAT. Stamping just 2 bytes per block
 * avoids refilling 512 KiB byte-by-byte on an 8 MHz 68000 while still giving
 * unique, verifiable bytes at 0, 64 KiB, 256 KiB, and 512 KiB - 1.
 */
static unsigned char fseek_block_start_byte(unsigned long block)
{
    return (unsigned char)((0xA0UL + block) & 0xffUL);
}

static unsigned char fseek_block_end_byte(unsigned long block)
{
    return (unsigned char)((0x50UL + block) & 0xffUL);
}

static unsigned char fseek_expected_byte(unsigned long offset)
{
    unsigned long block = offset / (unsigned long)IO_LARGE_CHUNK_BYTES;
    unsigned long within = offset % (unsigned long)IO_LARGE_CHUNK_BYTES;

    if (within == 0UL) {
        return fseek_block_start_byte(block);
    }
    if (within == (unsigned long)IO_LARGE_CHUNK_BYTES - 1UL) {
        return fseek_block_end_byte(block);
    }
    return (unsigned char)((within * 5UL + 11UL) & 0xffUL);
}

/*
 * Time `FSEEK_PROBES_PER_OFFSET` materialized seeks to `target_offset`.
 *
 * Each probe resets the file position to offset 0 and reads 1 byte (moving a
 * single-cursor FAT driver's current cluster back to the start of the file),
 * then seeks to `target_offset` and reads 1 byte. Pairing Fseek() with a
 * 1-byte Fread() ensures that kernels or XFS drivers which defer cluster
 * resolution out of Fseek() into Fread() (unlike EmuTOS, which walks the FAT
 * chain eagerly inside Fseek()) still include that work in the timed loop,
 * while letting us verify the byte read at each offset.
 */
static void run_fseek_offset_probe(short handle, long target_offset,
                                   unsigned char expected_zero,
                                   unsigned char expected_target,
                                   struct fseek_probe_stats *st)
{
    unsigned char byte_zero = 0;
    unsigned char byte_target = 0;
    long pos;
    long got;
    unsigned long i;
    uint32_t start;

    memset(st, 0, sizeof(*st));

    start = timing_read_hz_200();
    for (i = 0; i < FSEEK_PROBES_PER_OFFSET; ++i) {
        ++st->attempts;

        pos = Fseek(0L, handle, 0);
        if (pos != 0L) {
            ++st->seek_failures;
            st->last_error = pos;
            break;
        }
        got = Fread(handle, 1L, &byte_zero);
        if (got != 1L) {
            ++st->read_failures;
            st->last_error = got;
            break;
        }
        if (byte_zero != expected_zero) {
            ++st->verify_failures;
            break;
        }

        pos = Fseek(target_offset, handle, 0);
        if (pos != target_offset) {
            ++st->seek_failures;
            st->last_error = pos;
            break;
        }
        got = Fread(handle, 1L, &byte_target);
        if (got != 1L) {
            ++st->read_failures;
            st->last_error = got;
            break;
        }
        if (byte_target != expected_target) {
            ++st->verify_failures;
            break;
        }

        ++st->completed;
    }
    st->ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    st->ok = (st->seek_failures == 0UL && st->read_failures == 0UL &&
              st->verify_failures == 0UL &&
              st->completed == FSEEK_PROBES_PER_OFFSET);
}

/*
 * Measure GEMDOS Fseek latency at representative offsets in a 512 KiB file
 * inside a fresh TOSTER.TMP directory:
 * 1. Raw Fseek() calls alternating SEEK_END(0) <-> SEEK_SET(0) (64 calls)
 * 2. Materialized Fseek() + 1-byte Fread() probes at 64 KiB, 256 KiB, and
 *    512 KiB - 1 (32 probes each, verifying the byte read at each offset).
 */
int bench_fs_fseek(struct bench_ctx *ctx)
{
    static const struct {
        const char *label;
        long offset;
    } probe_levels[3] = {
        { "Fseek + 1B read (64 KiB)",  FSEEK_OFFSET_64K },
        { "Fseek + 1B read (256 KiB)", FSEEK_OFFSET_256K },
        { "Fseek + 1B read (512 KiB)", FSEEK_OFFSET_512K }
    };
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char file_path[BENCH_PATH_MAX + 20U];
    long dir_err;
    long handle;
    long written;
    long close_err;
    long pos;
    unsigned long block;
    unsigned long i;
    uint32_t start;
    uint32_t raw_ticks = 0;
    unsigned long raw_attempts = 0;
    unsigned long raw_completed = 0;
    unsigned long raw_seek_failures = 0;
    long raw_last_error = 0;
    int raw_ok = 0;
    unsigned long open_failures = 0;
    unsigned long close_failures = 0;
    unsigned long cleanup_failures = 0;
    long io_last_error = 0;
    struct fseek_probe_stats probes[3];
    unsigned char expected_zero;
    enum bench_status status;

    output_puts("Running Fseek large-file benchmarks...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Fseek in large files: skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fseek raw (0 <-> 512 KiB)",
                          "no scratch directory");
        for (i = 0; i < 3UL; ++i) {
            bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                              probe_levels[i].label,
                              "no scratch directory");
        }
        return 1;
    }

    /*
     * Require a brand-new scratch directory so we never overwrite or remove
     * pre-existing files inside an existing TOSTER.TMP directory.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Fseek in large files: setup Dcreate(%s) failed (%ld); "
                      "refusing to use existing or unwritable directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fseek raw (0 <-> 512 KiB)",
                          "Dcreate scratch dir failed");
        for (i = 0; i < 3UL; ++i) {
            bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                              probe_levels[i].label,
                              "setup Dcreate failed");
        }
        return 1;
    }

    snprintf(file_path, sizeof(file_path), "%s\\%s",
             scratch_dir, FSEEK_FILENAME);

    /* Create and populate a 512 KiB file with a deterministic byte pattern. */
    handle = Fcreate(file_path, 0);
    if (handle < 0L) {
        if (Ddelete(scratch_dir) != 0L) {
            ++cleanup_failures;
        }
        output_printf("Fseek in large files: setup Fcreate(%s) failed (%ld); "
                      "cleanup failures: %lu",
                      file_path, handle, cleanup_failures);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fseek raw (0 <-> 512 KiB)",
                          cleanup_failures != 0UL
                              ? "Fcreate setup + cleanup failed"
                              : "Fcreate setup failed");
        for (i = 0; i < 3UL; ++i) {
            bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                              probe_levels[i].label,
                              "setup Fcreate failed");
        }
        return 1;
    }

    /* Initialize the 16 KiB buffer once, then stamp unique start/end tags per block. */
    for (i = 0; i < (unsigned long)IO_LARGE_CHUNK_BYTES; ++i) {
        fs_io_buf[i] = (unsigned char)((i * 5UL + 11UL) & 0xffUL);
    }
    for (block = 0; block < FSEEK_WRITE_CALLS; ++block) {
        fs_io_buf[0] = fseek_block_start_byte(block);
        fs_io_buf[IO_LARGE_CHUNK_BYTES - 1] = fseek_block_end_byte(block);
        written = Fwrite((short)handle, IO_LARGE_CHUNK_BYTES, fs_io_buf);
        if (written != IO_LARGE_CHUNK_BYTES) {
            if (Fclose((short)handle) != 0L) {
                ++cleanup_failures;
            }
            if (Fdelete(file_path) != 0L) {
                ++cleanup_failures;
            }
            if (Ddelete(scratch_dir) != 0L) {
                ++cleanup_failures;
            }
            output_printf("Fseek in large files: setup Fwrite failed at block "
                          "%lu/%lu (wrote %ld/%ld bytes); cleanup failures: %lu",
                          block, FSEEK_WRITE_CALLS,
                          written, IO_LARGE_CHUNK_BYTES, cleanup_failures);
            bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                              "Fseek raw (0 <-> 512 KiB)",
                              cleanup_failures != 0UL
                                  ? "Fwrite setup + cleanup failed"
                                  : "Fwrite setup failed");
            for (i = 0; i < 3UL; ++i) {
                bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                                  probe_levels[i].label,
                                  "setup Fwrite failed");
            }
            return 1;
        }
    }

    close_err = Fclose((short)handle);
    if (close_err != 0L) {
        if (Fdelete(file_path) != 0L) {
            ++cleanup_failures;
        }
        if (Ddelete(scratch_dir) != 0L) {
            ++cleanup_failures;
        }
        output_printf("Fseek in large files: setup Fclose failed (%ld); "
                      "cleanup failures: %lu",
                      close_err, cleanup_failures);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fseek raw (0 <-> 512 KiB)",
                          cleanup_failures != 0UL
                              ? "Fclose setup + cleanup failed"
                              : "Fclose setup failed");
        for (i = 0; i < 3UL; ++i) {
            bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                              probe_levels[i].label,
                              "setup Fclose failed");
        }
        return 1;
    }

    memset(probes, 0, sizeof(probes));
    expected_zero = fseek_expected_byte(0UL);

    /* Open read-only (FO_READ) after Fclose flushed the 512 KiB file. */
    handle = Fopen(file_path, 0);
    if (handle < 0L) {
        open_failures = 1UL;
        io_last_error = handle;
    } else {
        /*
         * Phase 1: Raw Fseek() alternating SEEK_SET(0) and SEEK_END(0)
         * (returning 0 and 524288 respectively) without reading bytes.
         */
        start = timing_read_hz_200();
        for (i = 0; i < FSEEK_RAW_PAIRS; ++i) {
            ++raw_attempts;
            pos = Fseek(0L, (short)handle, 2);
            if (pos != (long)FSEEK_FILE_BYTES) {
                ++raw_seek_failures;
                raw_last_error = pos;
                break;
            }
            ++raw_completed;

            ++raw_attempts;
            pos = Fseek(0L, (short)handle, 0);
            if (pos != 0L) {
                ++raw_seek_failures;
                raw_last_error = pos;
                break;
            }
            ++raw_completed;
        }
        raw_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

        raw_ok = (raw_seek_failures == 0UL &&
                  raw_completed == FSEEK_RAW_CALLS);

        /*
         * Phase 2: Materialized Fseek() + 1-byte Fread() at 64 KiB, 256 KiB,
         * and 512 KiB - 1.
         */
        for (i = 0; i < 3UL; ++i) {
            unsigned char expected_target =
                fseek_expected_byte((unsigned long)probe_levels[i].offset);

            run_fseek_offset_probe((short)handle, probe_levels[i].offset,
                                   expected_zero, expected_target,
                                   &probes[i]);
        }

        close_err = Fclose((short)handle);
        if (close_err != 0L) {
            close_failures = 1UL;
            io_last_error = close_err;
        }
    }

    if (Fdelete(file_path) != 0L) {
        ++cleanup_failures;
    }
    if (Ddelete(scratch_dir) != 0L) {
        ++cleanup_failures;
    }

    if (open_failures != 0UL) {
        output_printf("Fseek raw (0 <-> 512 KiB): open failures: %lu "
                      "(last err %ld); cleanup failures: %lu",
                      open_failures, io_last_error, cleanup_failures);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fseek raw (0 <-> 512 KiB)",
                          "Fopen failed");
        for (i = 0; i < 3UL; ++i) {
            bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                              probe_levels[i].label,
                              "Fopen failed");
        }
        return 1;
    }

    timing_report_rate("Fseek raw (0 <-> 512 KiB)",
                       raw_ticks, raw_attempts, "call attempts", "call");
    output_printf("  file size: %lu bytes; completed calls: %lu/%lu; "
                  "seek failures: %lu (last err %ld)",
                  FSEEK_FILE_BYTES, raw_completed, FSEEK_RAW_CALLS,
                  raw_seek_failures, raw_last_error);
    status = raw_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fseek raw (0 <-> 512 KiB)",
                      raw_ticks, raw_attempts, "call", status, NULL);

    for (i = 0; i < 3UL; ++i) {
        int is_last = (i == 2UL);

        timing_report_rate(probe_levels[i].label,
                           probes[i].ticks, probes[i].attempts,
                           "probe attempts", "probe");
        if (is_last) {
            output_printf("  offset: %ld bytes; completed probes: %lu/%lu; "
                          "seek failures: %lu; read failures: %lu; "
                          "verify failures: %lu (last err %ld); "
                          "close failures: %lu; cleanup failures: %lu",
                          probe_levels[i].offset,
                          probes[i].completed, FSEEK_PROBES_PER_OFFSET,
                          probes[i].seek_failures, probes[i].read_failures,
                          probes[i].verify_failures,
                          probes[i].last_error != 0L
                              ? probes[i].last_error
                              : io_last_error,
                          close_failures, cleanup_failures);
            status = (probes[i].ok && close_failures == 0UL &&
                      cleanup_failures == 0UL)
                ? BENCH_STATUS_PASS
                : BENCH_STATUS_FAIL;
        } else {
            output_printf("  offset: %ld bytes; completed probes: %lu/%lu; "
                          "seek failures: %lu; read failures: %lu; "
                          "verify failures: %lu (last err %ld)",
                          probe_levels[i].offset,
                          probes[i].completed, FSEEK_PROBES_PER_OFFSET,
                          probes[i].seek_failures, probes[i].read_failures,
                          probes[i].verify_failures, probes[i].last_error);
            status = probes[i].ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
        }
        bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                          probe_levels[i].label,
                          probes[i].ticks, probes[i].attempts,
                          "probe", status, NULL);
    }

    return 1;
}

/*
 * Measure GEMDOS Fsfirst()/Fsnext() directory enumeration latency across a
 * fresh TOSTER.TMP directory containing 64 files.
 *
 * How directory searching works in Atari TOS / GEMDOS:
 * - Unlike POSIX opendir()/readdir(), classic GEMDOS has no directory handle.
 *   Instead, each process has one active 44-byte Disk Transfer Address (_DTA)
 *   buffer. The OS uses the first 21 bytes internally to remember where it is
 *   in the directory scan and fills the remaining fields (attribute, time,
 *   date, file size, and 8.3 dta_name) with each matched entry.
 * - By default, a newly launched program's DTA overlaps the 128-byte command
 *   line in its Basepage. Always save the active DTA with Fgetdta(), install
 *   a private _DTA with Fsetdta(), and restore the original DTA before
 *   returning so nothing in the caller or C runtime is clobbered.
 * - Fsfirst(pattern, attr) starts a search and returns 0 when at least one
 *   entry matches, or EFILNF (-33) when nothing matches. Passing attr = 0
 *   matches ordinary files (not subdirectories or volume labels).
 * - Fsnext() advances through remaining entries using the state saved in the
 *   active _DTA, returning 0 for each additional match and ENMFIL (-49) once
 *   the end of the directory is reached. That final ENMFIL call is the normal
 *   terminator of every scan, so we include it inside the timed loop.
 */
int bench_fs_fsfirst(struct bench_ctx *ctx)
{
    static _DTA search_dta;
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char search_pattern[BENCH_PATH_MAX + 20U];
    int setup_failed = 0;
    const char *setup_stage = NULL;
    long setup_error = 0;
    unsigned long setup_index = 0;
    long dir_err;
    long handle;
    long close_err;
    long search_err;
    unsigned long i;
    unsigned long scan;
    uint32_t start;
    uint32_t ticks = 0;
    unsigned long scan_attempts = 0;
    unsigned long scans_completed = 0;
    unsigned long total_entries = 0;
    unsigned long search_failures = 0;
    unsigned long count_failures = 0;
    unsigned long cleanup_failures = 0;
    long last_error = 0;
    enum bench_status status;

    output_puts("Running Fsfirst/Fsnext directory enumeration...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Fsfirst/Fsnext dir enum (64 files): skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fsfirst/Fsnext dir enum (64 files)",
                          "no scratch directory");
        return 1;
    }

    /*
     * Require a brand-new scratch directory so we never disturb pre-existing
     * files inside an existing TOSTER.TMP directory and never hit FAT12/FAT16
     * root-directory entry limits.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Fsfirst/Fsnext dir enum (64 files): setup Dcreate(%s) "
                      "failed (%ld); refusing to use existing or unwritable "
                      "directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fsfirst/Fsnext dir enum (64 files)",
                          "Dcreate scratch dir failed");
        return 1;
    }

    memset(fs_batch_created, 0, sizeof(fs_batch_created));
    for (i = 0; i < FSFIRST_FILE_COUNT; ++i) {
        format_batch_file_path(fs_batch_paths[i], sizeof(fs_batch_paths[i]),
                               scratch_dir, i);
    }
    snprintf(search_pattern, sizeof(search_pattern), "%s\\%s",
             scratch_dir, FSFIRST_PATTERN);

    /*
     * Populate 64 empty 8.3 files (FCR000.DAT .. FCR063.DAT) before timing.
     * Mark each file before closing it so cleanup still attempts to delete
     * it if Fclose reports an error.
     */
    for (i = 0; i < FSFIRST_FILE_COUNT; ++i) {
        handle = Fcreate(fs_batch_paths[i], 0);
        if (handle < 0L) {
            setup_failed = 1;
            setup_stage = "Fcreate";
            setup_error = handle;
            setup_index = i;
            break;
        }
        fs_batch_created[i] = 1U;

        close_err = Fclose((short)handle);
        if (close_err != 0L) {
            setup_failed = 1;
            setup_stage = "Fclose";
            setup_error = close_err;
            setup_index = i;
            break;
        }
    }

    if (!setup_failed) {
        /*
         * Save the caller's DTA and switch to our private _DTA buffer before
         * issuing any Fsfirst()/Fsnext() calls.
         */
        _DTA *saved_dta = Fgetdta();
        memset(&search_dta, 0, sizeof(search_dta));
        Fsetdta(&search_dta);

        /*
         * Time 32 warm full-directory scans in a single _hz_200 bracket.
         * Entries may be returned in any order; each scan must find all 64
         * files and terminate cleanly with Fsnext() == ENMFIL (-49).
         */
        start = timing_read_hz_200();
        for (scan = 0; scan < FSFIRST_SCAN_COUNT; ++scan) {
            unsigned long matches = 0;
            int scan_failed = 0;

            ++scan_attempts;
            search_err = Fsfirst(search_pattern, 0);
            if (search_err != 0L) {
                /*
                 * Includes EFILNF (-33, no matching files) as well as any
                 * unexpected GEMDOS I/O or path error.
                 */
                ++search_failures;
                last_error = search_err;
                break;
            }
            ++matches;

            for (;;) {
                search_err = Fsnext();
                if (search_err == GEMDOS_ENMFIL) {
                    break;
                }
                if (search_err != 0L) {
                    ++search_failures;
                    last_error = search_err;
                    scan_failed = 1;
                    break;
                }
                ++matches;
                if (matches > FSFIRST_FILE_COUNT) {
                    ++count_failures;
                    scan_failed = 1;
                    break;
                }
            }

            /* Count every match, even if the scan ended with an error. */
            total_entries += matches;
            if (scan_failed) {
                break;
            }
            if (matches != FSFIRST_FILE_COUNT) {
                ++count_failures;
                break;
            }
            ++scans_completed;
        }
        ticks = timing_elapsed_ticks(start, timing_read_hz_200());
        /* Restore the caller's DTA even if a search failed mid-scan. */
        Fsetdta(saved_dta);
    }

    /* Dcreate succeeded. Only remove files we created in this directory. */
    for (i = 0; i < FSFIRST_FILE_COUNT; ++i) {
        if (fs_batch_created[i] != 0U) {
            if (Fdelete(fs_batch_paths[i]) == 0L) {
                fs_batch_created[i] = 0U;
            } else {
                ++cleanup_failures;
            }
        }
    }

    if (Ddelete(scratch_dir) != 0L) {
        ++cleanup_failures;
    }

    if (setup_failed) {
        output_printf("Fsfirst/Fsnext dir enum (64 files): setup %s failed at "
                      "file %lu/%lu (%ld); cleanup failures: %lu",
                      setup_stage, setup_index + 1UL, FSFIRST_FILE_COUNT,
                      setup_error, cleanup_failures);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Fsfirst/Fsnext dir enum (64 files)",
                          cleanup_failures != 0UL
                              ? "setup + cleanup failed"
                              : "setup failed");
        return 1;
    }

    timing_report_rate("Fsfirst/Fsnext dir enum (64 files)",
                       ticks, scan_attempts, "scan attempts", "scan");
    output_printf("  pattern: %s; files: %lu; completed scans: %lu/%lu; "
                  "total entries: %lu; search failures: %lu (last err %ld); "
                  "count failures: %lu; cleanup failures: %lu",
                  search_pattern, FSFIRST_FILE_COUNT, scans_completed,
                  FSFIRST_SCAN_COUNT, total_entries, search_failures,
                  last_error, count_failures, cleanup_failures);

    status = (search_failures == 0UL && count_failures == 0UL &&
              cleanup_failures == 0UL &&
              scans_completed == FSFIRST_SCAN_COUNT &&
              total_entries == FSFIRST_SCAN_COUNT * FSFIRST_FILE_COUNT)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Fsfirst/Fsnext dir enum (64 files)",
                      ticks, scan_attempts, "scan", status, NULL);
    return 1;
}

/*
 * Format one 8.3 TOS directory name inside scratch_dir, for example
 * "C:\TOSTER.TMP\TOSTER00". The two-digit hex suffix keeps all 64 names
 * within the 8-character TOS filename base (TOSTER00..TOSTER3F).
 */
static int format_batch_dir_path(char *out, size_t out_size,
                                 const char *scratch_dir,
                                 unsigned long index)
{
    int written = snprintf(out, out_size, "%s\\TOSTER%02lX",
                           scratch_dir, index);

    return written >= 0 && (size_t)written < out_size;
}

/*
 * Check one exact path with Fsfirst() while borrowing the process DTA only
 * for the duration of the call. A validation lookup must not disturb the
 * caller's DTA, so save Fgetdta(), install our private _DTA with Fsetdta(),
 * and always restore the saved pointer before returning.
 *
 * Presence requires a successful Fsfirst() (0) whose returned attributes
 * include the directory bit (0x10). Absence requires exactly EFILNF (-33),
 * which means the path did not match. ENMFIL (-49) is only the Fsnext()
 * end-of-search code and is not an exact-path miss.
 */
static int fs_check_directory_path(const char *path, int expect_present,
                                   long *observed_error,
                                   unsigned char *observed_attr)
{
    static _DTA verify_dta;
    _DTA *saved_dta = Fgetdta();
    long err;
    unsigned char attr;
    int ok;

    memset(&verify_dta, 0, sizeof(verify_dta));
    Fsetdta(&verify_dta);
    err = Fsfirst(path, (short)GEMDOS_FA_DIR);
    attr = (unsigned char)verify_dta.dta_attribute;
    Fsetdta(saved_dta);

    if (observed_error != NULL) {
        *observed_error = err;
    }
    if (observed_attr != NULL) {
        *observed_attr = attr;
    }
    if (expect_present) {
        ok = (err == 0L && (attr & GEMDOS_FA_DIR) != 0U);
    } else {
        ok = (err == GEMDOS_EFILNF);
    }
    return ok;
}

/* Counts for untimed directory presence/absence validation passes. */
struct fs_dir_verify_stats {
    unsigned long checks;
    unsigned long passed;
    unsigned long failures;
    const char *first_failure_path;
    long first_failure_error;
    unsigned char first_failure_attr;
    long last_error;
    unsigned char last_attr;
    int have_failure;
};

static void fs_verify_record(struct fs_dir_verify_stats *st,
                             const char *path, long err, unsigned char attr,
                             int ok)
{
    ++st->checks;
    if (ok) {
        ++st->passed;
        return;
    }
    ++st->failures;
    st->last_error = err;
    st->last_attr = attr;
    if (!st->have_failure) {
        st->have_failure = 1;
        st->first_failure_path = path;
        st->first_failure_error = err;
        st->first_failure_attr = attr;
    }
}

/*
 * Verify one directory path after confirming the scratch parent still exists.
 * If the parent vanished, every child absence check would misleadingly return
 * EFILNF, so treat the whole check as failed instead of trusting that result.
 */
static void fs_verify_single_dir(struct fs_dir_verify_stats *st,
                                 const char *scratch_dir, const char *path,
                                 int expect_present)
{
    long err;
    unsigned char attr;
    int ok;

    memset(st, 0, sizeof(*st));
    if (!fs_check_directory_path(scratch_dir, 1, &err, &attr)) {
        st->checks = 1UL;
        st->failures = 1UL;
        st->first_failure_path = scratch_dir;
        st->first_failure_error = err;
        st->first_failure_attr = attr;
        st->last_error = err;
        st->last_attr = attr;
        st->have_failure = 1;
        return;
    }
    ok = fs_check_directory_path(path, expect_present, &err, &attr);
    fs_verify_record(st, path, err, attr, ok);
}

static void fs_verify_batch_dirs(struct fs_dir_verify_stats *st,
                                 const char *scratch_dir,
                                 char paths[][BENCH_PATH_MAX + 20U],
                                 unsigned long count, int expect_present)
{
    long err;
    unsigned char attr;
    unsigned long i;

    memset(st, 0, sizeof(*st));
    if (!fs_check_directory_path(scratch_dir, 1, &err, &attr)) {
        st->checks = count;
        st->failures = count;
        st->first_failure_path = scratch_dir;
        st->first_failure_error = err;
        st->first_failure_attr = attr;
        st->last_error = err;
        st->last_attr = attr;
        st->have_failure = 1;
        return;
    }
    for (i = 0; i < count; ++i) {
        int ok = fs_check_directory_path(paths[i], expect_present, &err,
                                         &attr);
        fs_verify_record(st, paths[i], err, attr, ok);
    }
}

enum dcreate_phase {
    DCREATE_PHASE_CYCLE = 0,
    DCREATE_PHASE_CREATE,
    DCREATE_PHASE_DELETE
};

static void fs_report_cleanup_errors(unsigned long child_failures,
                                     long child_error,
                                     unsigned long scratch_failures,
                                     long scratch_error,
                                     const char *scratch_dir)
{
    if (child_failures != 0UL) {
        output_printf("  child directory cleanup failures: %lu "
                      "(last Ddelete err %ld)",
                      child_failures, child_error);
    }
    if (scratch_failures != 0UL) {
        output_printf("  scratch directory cleanup Ddelete(%s) failed: %lu "
                      "(last err %ld)",
                      scratch_dir, scratch_failures, scratch_error);
    }
}

/*
 * Measure GEMDOS Dcreate()/Ddelete() directory operation latency inside a
 * fresh TOSTER.TMP parent directory.
 *
 * Three complements mirror fs.fcreate:
 * 1. Immediate cycle: Dcreate then Ddelete the same name 64 times, exercising
 *    directory entry allocation and release on a hot path.
 * 2. Batch create: create 64 sibling directories (TOSTER00..TOSTER3F) in one
 *    timed bracket, forcing the parent directory to span multiple sectors.
 * 3. Batch delete: delete those 64 empty directories in a second timed bracket
 *    after validating that all of them exist.
 *
 * Timed windows contain only GEMDOS calls, return checks, ownership flags, and
 * loop counters. Path formatting and untimed presence/absence validation stay
 * outside the clock brackets.
 */
int bench_fs_dcreate(struct bench_ctx *ctx)
{
    const char *scratch_dir = ctx->report->env.scratch_dir;
    char cycle_path[BENCH_PATH_MAX + 20U];
    long dir_err;
    long create_err;
    long delete_err;
    int written;
    int path_setup_failed = 0;
    int cycle_exists = 0;
    int cycle_ok;
    int batch_create_ok = 0;
    int batch_delete_ran = 0;
    int batch_delete_ok = 0;
    unsigned long i;
    uint32_t start;
    uint32_t cycle_ticks = 0;
    uint32_t create_ticks = 0;
    uint32_t delete_ticks = 0;
    unsigned long cycle_attempts = 0;
    unsigned long cycle_completed = 0;
    unsigned long cycle_create_failures = 0;
    unsigned long cycle_delete_failures = 0;
    long cycle_last_error = 0;
    unsigned long batch_create_attempts = 0;
    unsigned long batch_created_count = 0;
    unsigned long batch_create_failures = 0;
    long batch_create_last_error = 0;
    unsigned long batch_delete_attempts = 0;
    unsigned long batch_deleted_count = 0;
    unsigned long batch_delete_failures = 0;
    long batch_delete_last_error = 0;
    unsigned long cycle_cleanup_failures = 0;
    unsigned long batch_cleanup_failures = 0;
    unsigned long dir_cleanup_failures = 0;
    long cycle_cleanup_last_error = 0;
    long batch_cleanup_last_error = 0;
    long dir_cleanup_last_error = 0;
    unsigned long cycle_child_cleanup;
    unsigned long cycle_scratch_cleanup = 0;
    unsigned long cycle_cleanup_total;
    unsigned long create_child_cleanup = 0;
    unsigned long create_scratch_cleanup = 0;
    unsigned long create_cleanup_total;
    unsigned long delete_cleanup_total;
    unsigned long setup_cleanup_failures = 0;
    long setup_cleanup_error = 0;
    int cycle_final_ok;
    int create_final_ok;
    int delete_final_ok;
    enum dcreate_phase last_phase = DCREATE_PHASE_CYCLE;
    struct fs_dir_verify_stats cycle_verify = { 0 };
    struct fs_dir_verify_stats batch_create_verify = { 0 };
    struct fs_dir_verify_stats batch_delete_verify = { 0 };
    enum bench_status cycle_status;
    enum bench_status create_status;
    enum bench_status delete_status;

    output_puts("Running Dcreate/Ddelete directory benchmarks...");

    if (scratch_dir == NULL || scratch_dir[0] == '\0') {
        output_puts("Dcreate/Ddelete dirs: skipped (no scratch dir)");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate/Ddelete dirs (cycle)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate dirs (batch)",
                          "no scratch directory");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Ddelete dirs (batch)",
                          "no scratch directory");
        return 1;
    }

    /*
     * Require a brand-new scratch directory so we never overwrite or remove
     * pre-existing entries inside an existing TOSTER.TMP directory.
     */
    dir_err = Dcreate(scratch_dir);
    if (dir_err != 0L) {
        output_printf("Dcreate/Ddelete dirs: setup Dcreate(%s) failed (%ld); "
                      "refusing to use existing or unwritable directory",
                      scratch_dir, dir_err);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate/Ddelete dirs (cycle)",
                          "Dcreate scratch dir failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate dirs (batch)",
                          "setup Dcreate failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Ddelete dirs (batch)",
                          "setup Dcreate failed");
        return 1;
    }

    memset(fs_batch_created, 0, sizeof(fs_batch_created));

    /*
     * Prepare all directory paths before starting any timer so path formatting
     * never contributes to measured GEMDOS latency.
     */
    written = snprintf(cycle_path, sizeof(cycle_path), "%s\\%s",
                       scratch_dir, DCREATE_CYCLE_DIRNAME);
    if (written < 0 || (size_t)written >= sizeof(cycle_path)) {
        path_setup_failed = 1;
    }
    for (i = 0; i < DCREATE_BATCH_COUNT && !path_setup_failed; ++i) {
        if (!format_batch_dir_path(fs_batch_paths[i],
                                   sizeof(fs_batch_paths[i]),
                                   scratch_dir, i)) {
            path_setup_failed = 1;
        }
    }
    if (path_setup_failed) {
        setup_cleanup_error = Ddelete(scratch_dir);
        if (setup_cleanup_error != 0L) {
            ++setup_cleanup_failures;
        }
        output_printf("Dcreate/Ddelete dirs: setup path formatting failed; "
                      "scratch cleanup failures: %lu (last err %ld)",
                      setup_cleanup_failures, setup_cleanup_error);
        bench_record_fail(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate/Ddelete dirs (cycle)",
                          "setup path failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate dirs (batch)",
                          "setup path failed");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Ddelete dirs (batch)",
                          "setup path failed");
        return 1;
    }

    /* Phase 1: Immediate Dcreate/Ddelete cycle on one directory name. */
    start = timing_read_hz_200();
    for (i = 0; i < DCREATE_CYCLE_COUNT; ++i) {
        ++cycle_attempts;
        create_err = Dcreate(cycle_path);
        if (create_err != 0L) {
            ++cycle_create_failures;
            cycle_last_error = create_err;
            break;
        }
        cycle_exists = 1;

        delete_err = Ddelete(cycle_path);
        if (delete_err != 0L) {
            ++cycle_delete_failures;
            cycle_last_error = delete_err;
            break;
        }
        cycle_exists = 0;
        ++cycle_completed;
    }
    cycle_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

    fs_verify_single_dir(&cycle_verify, scratch_dir, cycle_path, 0);
    cycle_ok = (cycle_create_failures == 0UL &&
                cycle_delete_failures == 0UL &&
                cycle_completed == DCREATE_CYCLE_COUNT &&
                cycle_verify.passed == 1UL &&
                cycle_verify.failures == 0UL);

    /* Phase 2: Batch create 64 sibling directories if the cycle passed. */
    if (cycle_ok) {
        last_phase = DCREATE_PHASE_CREATE;
        start = timing_read_hz_200();
        for (i = 0; i < DCREATE_BATCH_COUNT; ++i) {
            ++batch_create_attempts;
            create_err = Dcreate(fs_batch_paths[i]);
            if (create_err != 0L) {
                ++batch_create_failures;
                batch_create_last_error = create_err;
                break;
            }
            fs_batch_created[i] = 1U;
            ++batch_created_count;
        }
        create_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

        fs_verify_batch_dirs(&batch_create_verify, scratch_dir,
                             fs_batch_paths, DCREATE_BATCH_COUNT, 1);
        batch_create_ok = (batch_create_failures == 0UL &&
                           batch_created_count == DCREATE_BATCH_COUNT &&
                           batch_create_verify.passed ==
                               DCREATE_BATCH_COUNT &&
                           batch_create_verify.failures == 0UL);
    }

    /* Phase 3: Batch delete all 64 directories if batch creation passed. */
    if (batch_create_ok) {
        batch_delete_ran = 1;
        last_phase = DCREATE_PHASE_DELETE;
        start = timing_read_hz_200();
        for (i = 0; i < DCREATE_BATCH_COUNT; ++i) {
            ++batch_delete_attempts;
            delete_err = Ddelete(fs_batch_paths[i]);
            if (delete_err != 0L) {
                ++batch_delete_failures;
                batch_delete_last_error = delete_err;
                break;
            }
            fs_batch_created[i] = 0U;
            ++batch_deleted_count;
        }
        delete_ticks = timing_elapsed_ticks(start, timing_read_hz_200());

        fs_verify_batch_dirs(&batch_delete_verify, scratch_dir,
                             fs_batch_paths, DCREATE_BATCH_COUNT, 0);
        batch_delete_ok = (batch_delete_failures == 0UL &&
                           batch_deleted_count == DCREATE_BATCH_COUNT &&
                           batch_delete_verify.passed == DCREATE_BATCH_COUNT &&
                           batch_delete_verify.failures == 0UL);
    }

    /*
     * Remove only directories this case created. Cleanup continues after an
     * error so one stuck child cannot stop the rest from being released.
     */
    if (cycle_exists) {
        delete_err = Ddelete(cycle_path);
        if (delete_err == 0L) {
            cycle_exists = 0;
        } else {
            ++cycle_cleanup_failures;
            cycle_cleanup_last_error = delete_err;
        }
    }
    for (i = 0; i < DCREATE_BATCH_COUNT; ++i) {
        if (fs_batch_created[i] != 0U) {
            delete_err = Ddelete(fs_batch_paths[i]);
            if (delete_err == 0L) {
                fs_batch_created[i] = 0U;
            } else {
                ++batch_cleanup_failures;
                batch_cleanup_last_error = delete_err;
            }
        }
    }
    delete_err = Ddelete(scratch_dir);
    if (delete_err != 0L) {
        ++dir_cleanup_failures;
        dir_cleanup_last_error = delete_err;
    }

    /*
     * Charge cleanup failures once to the last phase that actually ran, so
     * each cleanup error fails one result row instead of counting against
     * every phase.
     */
    cycle_child_cleanup = cycle_cleanup_failures;
    if (last_phase == DCREATE_PHASE_CYCLE) {
        cycle_child_cleanup += batch_cleanup_failures;
        cycle_scratch_cleanup = dir_cleanup_failures;
    }
    cycle_cleanup_total = cycle_child_cleanup + cycle_scratch_cleanup;

    if (last_phase == DCREATE_PHASE_CREATE) {
        create_child_cleanup = batch_cleanup_failures;
        create_scratch_cleanup = dir_cleanup_failures;
    }
    create_cleanup_total = create_child_cleanup + create_scratch_cleanup;
    delete_cleanup_total = batch_cleanup_failures + dir_cleanup_failures;

    cycle_final_ok = (cycle_ok && cycle_cleanup_total == 0UL);
    create_final_ok = (batch_create_ok && create_cleanup_total == 0UL);
    delete_final_ok = (batch_delete_ok && delete_cleanup_total == 0UL);

    timing_report_rate("Dcreate/Ddelete dirs (cycle)",
                       cycle_ticks, cycle_attempts,
                       "cycle attempts", "cycle");
    output_printf("  completed cycles: %lu/%lu; verified absent: %lu/%lu; "
                  "create failures: %lu; delete failures: %lu (last err %ld); "
                  "verify failures: %lu (Fsfirst %ld, attr 0x%02x); "
                  "cleanup failures: %lu (child %lu, scratch %lu)",
                  cycle_completed, DCREATE_CYCLE_COUNT,
                  cycle_verify.passed, cycle_verify.checks,
                  cycle_create_failures, cycle_delete_failures,
                  cycle_last_error, cycle_verify.failures,
                  cycle_verify.last_error,
                  (unsigned int)cycle_verify.last_attr,
                  cycle_cleanup_total, cycle_child_cleanup,
                  cycle_scratch_cleanup);
    if (cycle_verify.have_failure) {
        output_printf("  cycle verify failed for %s: Fsfirst %ld, attr 0x%02x",
                      cycle_verify.first_failure_path,
                      cycle_verify.first_failure_error,
                      (unsigned int)cycle_verify.first_failure_attr);
    }
    fs_report_cleanup_errors(
        cycle_child_cleanup,
        cycle_cleanup_failures != 0UL ? cycle_cleanup_last_error
                                      : batch_cleanup_last_error,
        cycle_scratch_cleanup, dir_cleanup_last_error, scratch_dir);

    cycle_status = cycle_final_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Dcreate/Ddelete dirs (cycle)",
                      cycle_ticks, cycle_attempts, "cycle",
                      cycle_status, NULL);

    if (!cycle_ok) {
        output_puts("Dcreate dirs (batch): skipped after cycle failure");
        output_puts("Ddelete dirs (batch): skipped after cycle failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Dcreate dirs (batch)",
                          "skipped after cycle failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Ddelete dirs (batch)",
                          "skipped after cycle failure");
        return 1;
    }

    timing_report_rate("Dcreate dirs (batch)",
                       create_ticks, batch_create_attempts,
                       "dir attempts", "dir");
    output_printf("  created dirs: %lu/%lu; verified present: %lu/%lu; "
                  "create failures: %lu (last err %ld); "
                  "verify failures: %lu (Fsfirst %ld, attr 0x%02x); "
                  "cleanup failures: %lu (child %lu, scratch %lu)",
                  batch_created_count, DCREATE_BATCH_COUNT,
                  batch_create_verify.passed, batch_create_verify.checks,
                  batch_create_failures, batch_create_last_error,
                  batch_create_verify.failures,
                  batch_create_verify.last_error,
                  (unsigned int)batch_create_verify.last_attr,
                  create_cleanup_total, create_child_cleanup,
                  create_scratch_cleanup);
    if (batch_create_verify.have_failure) {
        output_printf("  batch create verify failed for %s: Fsfirst %ld, "
                      "attr 0x%02x",
                      batch_create_verify.first_failure_path,
                      batch_create_verify.first_failure_error,
                      (unsigned int)batch_create_verify.first_failure_attr);
    }
    fs_report_cleanup_errors(create_child_cleanup, batch_cleanup_last_error,
                             create_scratch_cleanup, dir_cleanup_last_error,
                             scratch_dir);

    create_status = create_final_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Dcreate dirs (batch)",
                      create_ticks, batch_create_attempts, "dir",
                      create_status, NULL);

    if (!batch_delete_ran) {
        output_puts("Ddelete dirs (batch): skipped after batch create failure");
        bench_record_skip(ctx, BENCH_SUBSYS_FILESYSTEM,
                          "Ddelete dirs (batch)",
                          "skipped after batch create failure");
        return 1;
    }

    timing_report_rate("Ddelete dirs (batch)",
                       delete_ticks, batch_delete_attempts,
                       "dir attempts", "dir");
    output_printf("  deleted dirs: %lu/%lu; verified absent: %lu/%lu; "
                  "delete failures: %lu (last err %ld); "
                  "verify failures: %lu (Fsfirst %ld, attr 0x%02x); "
                  "cleanup failures: %lu (child %lu, scratch %lu)",
                  batch_deleted_count, DCREATE_BATCH_COUNT,
                  batch_delete_verify.passed, batch_delete_verify.checks,
                  batch_delete_failures, batch_delete_last_error,
                  batch_delete_verify.failures,
                  batch_delete_verify.last_error,
                  (unsigned int)batch_delete_verify.last_attr,
                  delete_cleanup_total, batch_cleanup_failures,
                  dir_cleanup_failures);
    if (batch_delete_verify.have_failure) {
        output_printf("  batch delete verify failed for %s: Fsfirst %ld, "
                      "attr 0x%02x",
                      batch_delete_verify.first_failure_path,
                      batch_delete_verify.first_failure_error,
                      (unsigned int)batch_delete_verify.first_failure_attr);
    }
    fs_report_cleanup_errors(batch_cleanup_failures, batch_cleanup_last_error,
                             dir_cleanup_failures, dir_cleanup_last_error,
                             scratch_dir);

    delete_status = delete_final_ok ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_FILESYSTEM,
                      "Ddelete dirs (batch)",
                      delete_ticks, batch_delete_attempts, "dir",
                      delete_status, NULL);
    return 1;
}
