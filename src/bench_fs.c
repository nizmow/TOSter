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
