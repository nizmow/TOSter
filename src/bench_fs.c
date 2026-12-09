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
     * Keep payload and created-file tracking in static .bss storage so this
     * benchmark performs zero Malloc() calls and never perturbs the GEMDOS
     * heap between cases.
     */
    static unsigned char small_payload[FCREATE_FILE_BYTES];
    static unsigned char batch_created[FCREATE_BATCH_COUNT];
    /*
     * Precompute all 64 batch paths in static .bss storage (~7.25 KiB) before
     * starting the timers so C-library snprintf() formatting and path-length
     * work are excluded from both batch timings, matching Phase 1.
     */
    static char batch_paths[FCREATE_BATCH_COUNT][BENCH_PATH_MAX + 20U];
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
    memset(batch_created, 0, sizeof(batch_created));
    for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
        format_batch_file_path(batch_paths[i], sizeof(batch_paths[i]),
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
            handle = Fcreate(batch_paths[i], 0);
            if (handle < 0L) {
                ++batch_create_failures;
                batch_create_last_error = handle;
                break;
            }
            batch_created[i] = 1U;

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
                del_err = Fdelete(batch_paths[i]);
                if (del_err != 0L) {
                    ++batch_delete_failures;
                    batch_delete_last_error = del_err;
                    break;
                }
                batch_created[i] = 0U;
                ++batch_deleted_count;
            }
            delete_ticks = timing_elapsed_ticks(start, timing_read_hz_200());
        }

        /* Remove any batch files left behind after a create or delete error. */
        for (i = 0; i < FCREATE_BATCH_COUNT; ++i) {
            if (batch_created[i] != 0U) {
                if (Fdelete(batch_paths[i]) == 0L) {
                    batch_created[i] = 0U;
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
