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
    static unsigned char io_buf[IO_LARGE_CHUNK_BYTES];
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
        io_buf[i] = (unsigned char)((i * 5UL + 11UL) & 0xffUL);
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
    run_seq_write_phase(small_path, io_buf, IO_SMALL_CHUNK_BYTES,
                        IO_SMALL_CALLS, &small_exists, &small_wr);
    if (small_wr.ok) {
        small_rd_ran = 1;
        run_seq_read_phase(small_path, io_buf, IO_SMALL_CHUNK_BYTES,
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
        /* Restore deterministic write pattern in io_buf before writing. */
        for (i = 0; i < (unsigned long)IO_LARGE_CHUNK_BYTES; ++i) {
            io_buf[i] = (unsigned char)((i * 5UL + 11UL) & 0xffUL);
        }
        large_wr_ran = 1;
        run_seq_write_phase(large_path, io_buf, IO_LARGE_CHUNK_BYTES,
                            IO_LARGE_CALLS, &large_exists, &large_wr);
        if (large_wr.ok) {
            large_rd_ran = 1;
            run_seq_read_phase(large_path, io_buf, IO_LARGE_CHUNK_BYTES,
                               IO_LARGE_CALLS, &large_rd);

            rand_rd_ran = 1;
            run_random_io_phase(large_path, io_buf, rand_offsets,
                                IO_RANDOM_OPS, IO_RANDOM_CHUNK_BYTES,
                                0, &rand_rd);

            rand_wr_ran = 1;
            run_random_io_phase(large_path, io_buf, rand_offsets,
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
