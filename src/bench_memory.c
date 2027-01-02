#include "bench_memory.h"

#include "output.h"
#include "timing.h"

#include <mint/osbind.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define IMMEDIATE_PAIRS 4096UL
#define BATCH_SIZE 16
#define BATCH_ROUNDS 512UL
#define RANDOM_OPERATIONS 8192UL
#define FRAGMENT_PROBES 2048UL
#define FRAGMENT_BLOCK_SIZE 256L
/*
 * Number of Malloc(-1L) calls timed at each hole count.
 * The "UL" suffix marks an unsigned 32-bit integer literal so loop counters
 * do not overflow on 68000 toolchains where plain "int" can be 16 bits.
 */
#define MALLOC_QUERY_CALLS 4096UL
/*
 * Maximum holes punched in the Malloc(-1) benchmark. Keeping a live fence
 * block on BOTH sides of every hole requires (2 * holes + 1) contiguous
 * blocks: 6 fenced holes need 13 blocks, leaving 3 blocks of slack inside
 * BATCH_SIZE (16) in case early allocations land in pre-existing small holes.
 */
#define MALLOC_QUERY_MAX_HOLES 6U
#define MALLOC_QUERY_MIN_RUN (2U * MALLOC_QUERY_MAX_HOLES + 1U)
/*
 * MagiC stores a 16-byte Memory Control Block (MCB: magic, length, owner,
 * prev) inline immediately before each allocated block in RAM, so contiguous
 * 256-byte allocations sit 272 bytes apart rather than 256 bytes apart.
 */
#define MAGIC_MCB_SIZE 16UL
#define MAX_LIVE_BLOCKS 4096UL
#define MSHRINK_ROUNDS 16UL
#define MSHRINK_ALLOC_BYTES 2048L
#define MSHRINK_RETAINED_BYTES 256L
#define MSHRINK_EXPECTED_CALLS (MSHRINK_ROUNDS * BATCH_SIZE)

static void *batch[BATCH_SIZE];
static void *random_slots[BATCH_SIZE];

/*
 * Free every still-owned pointer in batch[0..count-1] once and optionally
 * report the last signed GEMDOS Mfree() error. Successful frees clear their
 * slot so a retry pass cannot double-free a pointer; failed slots stay
 * non-NULL because the benchmark still owns that block.
 */
static unsigned long release_batch_track(unsigned int count, long *last_error)
{
    unsigned int i;
    unsigned long failures = 0;

    for (i = 0; i < count; ++i) {
        if (batch[i] != NULL) {
            long result = Mfree(batch[i]);

            if (result == 0) {
                batch[i] = NULL;
            } else {
                ++failures;
                if (last_error != NULL) {
                    *last_error = result;
                }
            }
        }
    }

    return failures;
}

static unsigned long release_batch(unsigned int count)
{
    return release_batch_track(count, NULL);
}

int bench_memory_immediate_pairs(struct bench_ctx *ctx)
{
    unsigned long attempts = 0;
    unsigned long pairs = 0;
    unsigned long allocation_failures = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures = 0;
    unsigned long i;
    uint32_t start;
    uint32_t ticks;
    enum bench_status status;

    output_puts("Running immediate allocation/free pairs...");
    start = timing_read_hz_200();

    for (i = 0; i < IMMEDIATE_PAIRS; ++i) {
        long address;

        ++attempts;
        address = Malloc(32L);
        if (address <= 0) {
            ++allocation_failures;
            break;
        }
        if (Mfree((void *)address) != 0) {
            ++free_failures;
            if (Mfree((void *)address) != 0) {
                ++cleanup_failures;
                break;
            }
            break;
        }
        ++pairs;
    }

    ticks = timing_elapsed_ticks(start, timing_read_hz_200());
    timing_report_rate("Immediate Malloc(32)/Mfree pairs",
                       ticks, attempts, "pair attempts", "pair");
    output_printf("  completed pairs: %lu; allocation failures: %lu; "
                  "Mfree failures: %lu; cleanup failures: %lu",
                  pairs, allocation_failures, free_failures, cleanup_failures);

    status = (allocation_failures == 0 && free_failures == 0 &&
              cleanup_failures == 0 && pairs == IMMEDIATE_PAIRS)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_MEMORY,
                      "Immediate Malloc(32)/Mfree pairs",
                      ticks, attempts, "pair", status, NULL);
    return cleanup_failures == 0;
}

static int benchmark_batch_order(struct bench_ctx *ctx, const char *name,
                                 int lifo)
{
    uint32_t allocation_ticks = 0;
    uint32_t free_ticks = 0;
    unsigned long allocation_attempts = 0;
    unsigned long allocation_successes = 0;
    unsigned long free_attempts = 0;
    unsigned long free_successes = 0;
    unsigned long allocation_failures = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures;
    unsigned long round;
    int stopped = 0;

    for (round = 0; round < BATCH_ROUNDS; ++round) {
        uint32_t start;
        uint32_t middle;
        unsigned int allocated = 0;
        unsigned int i;

        start = timing_read_hz_200();
        for (i = 0; i < BATCH_SIZE; ++i) {
            long address;

            ++allocation_attempts;
            address = Malloc(64L);
            if (address <= 0) {
                ++allocation_failures;
                stopped = 1;
                break;
            }
            batch[i] = (void *)address;
            ++allocated;
            ++allocation_successes;
        }

        middle = timing_read_hz_200();
        allocation_ticks += timing_elapsed_ticks(start, middle);
        for (i = 0; i < allocated; ++i) {
            unsigned int index = lifo ? allocated - i - 1U : i;

            ++free_attempts;
            if (Mfree(batch[index]) == 0) {
                batch[index] = NULL;
                ++free_successes;
            } else {
                ++free_failures;
            }
        }
        free_ticks += timing_elapsed_ticks(middle, timing_read_hz_200());

        if (stopped || free_failures != 0) {
            break;
        }
    }

    cleanup_failures = release_batch(BATCH_SIZE);
    {
        char label[48];
        enum bench_status alloc_status =
            (allocation_failures == 0 && cleanup_failures == 0)
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;
        enum bench_status free_status =
            (free_failures == 0 && cleanup_failures == 0)
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;

        snprintf(label, sizeof(label), "%s allocation", name);
        timing_report_rate(label, allocation_ticks, allocation_attempts,
                           "call attempts", "call");
        bench_record_rate(ctx, BENCH_SUBSYS_MEMORY, label,
                          allocation_ticks, allocation_attempts, "call",
                          alloc_status, NULL);

        snprintf(label, sizeof(label), "%s freeing", name);
        timing_report_rate(label, free_ticks, free_attempts,
                           "call attempts", "call");
        bench_record_rate(ctx, BENCH_SUBSYS_MEMORY, label,
                          free_ticks, free_attempts, "call",
                          free_status, NULL);
    }
    output_printf("  successful allocations: %lu/%lu; successful frees: %lu/%lu; "
                  "allocation failures: %lu; timed Mfree failures: %lu; "
                  "cleanup failures: %lu",
                  allocation_successes, allocation_attempts,
                  free_successes, free_attempts, allocation_failures,
                  free_failures, cleanup_failures);
    return cleanup_failures == 0;
}

int bench_memory_batch_fifo_lifo(struct bench_ctx *ctx)
{
    output_puts("Running FIFO and LIFO batches...");
    if (!benchmark_batch_order(ctx, "FIFO", 0)) {
        return 0;
    }
    return benchmark_batch_order(ctx, "LIFO", 1);
}

static uint32_t next_random(uint32_t *state)
{
    uint32_t value = *state;

    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

int bench_memory_randomized(struct bench_ctx *ctx)
{
    uint32_t state = 0x6d2b79f5UL;
    unsigned long live = 0;
    unsigned long maximum_live = 0;
    unsigned long allocation_successes = 0;
    unsigned long free_successes = 0;
    unsigned long allocation_failures = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures = 0;
    unsigned long operations = 0;
    unsigned long i;
    uint32_t start;

    output_puts("Running deterministic randomized operations...");

    for (i = 0; i < BATCH_SIZE; ++i) {
        random_slots[i] = NULL;
    }

    start = timing_read_hz_200();
    for (i = 0; i < RANDOM_OPERATIONS; ++i) {
        unsigned int index =
            (unsigned int)(next_random(&state) % BATCH_SIZE);
        ++operations;

        if (random_slots[index] != NULL) {
            if (Mfree(random_slots[index]) == 0) {
                random_slots[index] = NULL;
                --live;
                ++free_successes;
            } else {
                ++free_failures;
                break;
            }
        } else {
            long size = 16L + (long)(next_random(&state) & 0xffUL);
            long address = Malloc(size);

            if (address > 0) {
                random_slots[index] = (void *)address;
                ++live;
                ++allocation_successes;
                if (live > maximum_live) {
                    maximum_live = live;
                }
            } else {
                ++allocation_failures;
            }
        }
    }
    {
        uint32_t ticks = timing_elapsed_ticks(start, timing_read_hz_200());
        enum bench_status status;

        for (i = 0; i < BATCH_SIZE; ++i) {
            if (random_slots[i] != NULL) {
                if (Mfree(random_slots[i]) == 0) {
                    random_slots[i] = NULL;
                } else {
                    ++cleanup_failures;
                }
            }
        }
        timing_report_rate("Deterministic randomized Malloc/Mfree",
                           ticks, operations, "operations", "operation");
        status = (allocation_failures == 0 && free_failures == 0 &&
                  cleanup_failures == 0)
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;
        bench_record_rate(ctx, BENCH_SUBSYS_MEMORY,
                          "Deterministic randomized Malloc/Mfree",
                          ticks, operations, "op", status, NULL);
    }

    output_printf("  peak live blocks: %lu; successful allocations: %lu; "
                  "successful frees: %lu; allocation failures: %lu; "
                  "timed Mfree failures: %lu; cleanup failures: %lu",
                  maximum_live, allocation_successes, free_successes,
                  allocation_failures, free_failures, cleanup_failures);
    return cleanup_failures == 0;
}

int bench_memory_fragmented_heap(struct bench_ctx *ctx)
{
    static const unsigned int hole_counts[] = { 0, 2, 4, 8 };
    unsigned int level;

    output_puts("Running increasingly fragmented heaps...");

    for (level = 0; level < sizeof(hole_counts) / sizeof(hole_counts[0]);
         ++level) {
        unsigned int i;
        unsigned int allocated = 0;
        unsigned int holes = 0;
        unsigned int stride = hole_counts[level] == 0
            ? 1U
            : BATCH_SIZE / hole_counts[level];
        unsigned long attempts = 0;
        unsigned long pairs = 0;
        unsigned long allocation_failures = 0;
        unsigned long hole_free_failures = 0;
        unsigned long probe_free_failures = 0;
        unsigned long cleanup_failures = 0;
        void *unfreed_probe = NULL;
        uint32_t start;
        uint32_t ticks = 0;
        int setup_failed = 0;
        char label[48];

        snprintf(label, sizeof(label), "Fragmented heap (%u holes)",
                 hole_counts[level]);

        for (i = 0; i < BATCH_SIZE; ++i) {
            long address = Malloc(FRAGMENT_BLOCK_SIZE);

            if (address <= 0) {
                setup_failed = 1;
                break;
            }
            batch[i] = (void *)address;
            ++allocated;
        }

        if (setup_failed) {
            cleanup_failures = release_batch(allocated);
            output_printf("Fragmented heap (%u holes): setup stopped after "
                          "%u/%u blocks; cleanup failures: %lu",
                          hole_counts[level], allocated, BATCH_SIZE,
                          cleanup_failures);
            bench_record_fail(ctx, BENCH_SUBSYS_MEMORY, label,
                              "setup allocation failed");
            if (cleanup_failures != 0) {
                return 0;
            }
            break;
        }

        for (i = 0; i < allocated && holes < hole_counts[level]; ++i) {
            if (i % stride == 0) {
                if (Mfree(batch[i]) == 0) {
                    batch[i] = NULL;
                    ++holes;
                } else {
                    ++hole_free_failures;
                }
            }
        }

        if (hole_free_failures == 0) {
            start = timing_read_hz_200();
            for (i = 0; i < FRAGMENT_PROBES; ++i) {
                long address;

                ++attempts;
                /* 512 exceeds each 256-byte hole; the probe skips all holes. */
                /* Live held blocks fall from 16 to 16 minus the hole count. */
                address = Malloc(512L);
                if (address <= 0) {
                    ++allocation_failures;
                    break;
                }
                unfreed_probe = (void *)address;
                if (Mfree(unfreed_probe) != 0) {
                    ++probe_free_failures;
                    break;
                }
                unfreed_probe = NULL;
                ++pairs;
            }
            ticks = timing_elapsed_ticks(start, timing_read_hz_200());
            snprintf(label, sizeof(label), "Fragmented heap (%u holes)", holes);
            timing_report_rate(label, ticks, attempts,
                               "pair attempts", "pair");
        } else {
            output_printf("Fragmented heap (%u holes): skipped probes after "
                          "%lu hole-free failure(s)",
                          holes, hole_free_failures);
        }

        if (unfreed_probe != NULL && Mfree(unfreed_probe) != 0) {
            ++cleanup_failures;
        }
        cleanup_failures += release_batch(allocated);
        output_printf("  completed pairs: %lu; allocation failures: %lu; "
                      "hole-free failures: %lu; timed Mfree failures: %lu; "
                      "cleanup failures: %lu",
                      pairs, allocation_failures, hole_free_failures,
                      probe_free_failures, cleanup_failures);

        if (hole_free_failures != 0) {
            bench_record_fail(ctx, BENCH_SUBSYS_MEMORY, label,
                              "hole-free failed");
        } else {
            enum bench_status status =
                (allocation_failures == 0 && probe_free_failures == 0 &&
                 cleanup_failures == 0 && pairs == FRAGMENT_PROBES)
                ? BENCH_STATUS_PASS
                : BENCH_STATUS_FAIL;
            bench_record_rate(ctx, BENCH_SUBSYS_MEMORY, label,
                              ticks, attempts, "pair", status, NULL);
        }

        if (cleanup_failures != 0) {
            return 0;
        }
    }

    return 1;
}

/*
 * Map the orchestrator's detected kernel kind to the known contiguous address
 * spacing for FRAGMENT_BLOCK_SIZE (256 B) allocations, or 0 when the kernel's
 * footprint cannot be predicted safely:
 * - Standard Atari TOS (1.00-1.04 and 1.06+) / EmuTOS: 256 bytes (external MDs)
 * - MagiC: 272 bytes (256 + 16-byte inline MCB header)
 * - FreeMiNT / unknown: 0 (config-dependent quantum/page size)
 */
static uintptr_t expected_footprint_for_kernel(enum bench_kernel_kind kind)
{
    switch (kind) {
    case BENCH_KERNEL_TOS_EARLY:
    case BENCH_KERNEL_TOS:
        return (uintptr_t)FRAGMENT_BLOCK_SIZE;
    case BENCH_KERNEL_MAGIC:
        return (uintptr_t)FRAGMENT_BLOCK_SIZE + MAGIC_MCB_SIZE;
    case BENCH_KERNEL_MINT:
    case BENCH_KERNEL_UNKNOWN:
    default:
        return 0U;
    }
}

/*
 * Sort an array of pointers in ascending memory-address order using insertion
 * sort. Sorting in place lets us inspect physical adjacency even on top-down
 * allocators while keeping release_batch() simple and free of double-frees.
 */
static void sort_pointers_by_address(void **ptrs, unsigned int count)
{
    unsigned int i;

    for (i = 1; i < count; ++i) {
        void *key = ptrs[i];
        uintptr_t key_addr = (uintptr_t)key;
        unsigned int j = i;

        while (j > 0 && (uintptr_t)ptrs[j - 1U] > key_addr) {
            ptrs[j] = ptrs[j - 1U];
            --j;
        }
        ptrs[j] = key;
    }
}

/*
 * Time MALLOC_QUERY_CALLS invocations of Malloc(-1L) in a single tight loop.
 *
 * TOS's _hz_200 system clock only ticks every 5 ms (200 Hz), which is far
 * coarser than one GEMDOS trap. Reading the clock once before and once after
 * thousands of queries avoids per-call Supexec() overhead and yields a
 * measurable total tick count.
 */
static int time_malloc_query_sample(struct bench_ctx *ctx, unsigned int holes)
{
    unsigned long attempts = 0;
    unsigned long queries = 0;
    unsigned long query_failures = 0;
    unsigned long call;
    long last_largest = 0;
    long last_error = 0;
    int have_largest = 0;
    uint32_t start = timing_read_hz_200();
    uint32_t ticks;
    char label[48];
    enum bench_status status;

    for (call = 0; call < MALLOC_QUERY_CALLS; ++call) {
        long largest;

        ++attempts;
        largest = Malloc(-1L);
        /*
         * For Malloc(-1L), any non-negative value is the largest free block
         * size in bytes (0 is valid if RAM is completely full); only negative
         * values indicate a GEMDOS error code.
         */
        if (largest < 0) {
            ++query_failures;
            last_error = largest;
            break;
        }
        last_largest = largest;
        have_largest = 1;
        ++queries;
    }

    ticks = timing_elapsed_ticks(start, timing_read_hz_200());
    snprintf(label, sizeof(label), "Malloc(-1) query (%u holes)", holes);
    timing_report_rate(label, ticks, attempts, "call attempts", "call");

    if (have_largest) {
        output_printf("  completed queries: %lu; largest free block: "
                      "%ld bytes; query failures: %lu",
                      queries, last_largest, query_failures);
    } else {
        output_printf("  completed queries: %lu; largest free block: "
                      "query failed (%ld); query failures: %lu",
                      queries, last_error, query_failures);
    }

    status = (query_failures == 0 && queries == MALLOC_QUERY_CALLS)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_rate(ctx, BENCH_SUBSYS_MEMORY, label,
                      ticks, attempts, "call", status, NULL);
    return query_failures == 0;
}

/*
 * Measure Malloc(-1L) query latency as fenced holes are introduced into a
 * single allocated batch (0, 2, 4, and 6 holes).
 *
 * In Atari TOS / GEMDOS, passing -1L (all bits set as a 32-bit signed long)
 * to Malloc() does NOT allocate memory. Instead, it asks the kernel for the
 * byte size of the largest contiguous free block currently available.
 * Different Atari kernels implement this differently (e.g. TOS/EmuTOS walk a
 * free-MD list, while MagiC walks an inline MCB chain), so we report query
 * latency versus holes introduced rather than assuming one internal data
 * structure.
 *
 * GEMDOS does not guarantee that successive Malloc() calls return physically
 * adjacent blocks. To make sure freeing a block actually creates an isolated
 * hole instead of silently merging (coalescing) into an existing neighboring
 * free gap, we:
 *   1. Allocate one 16-block batch and time the 0-hole baseline immediately.
 *   2. Sort the pointers by address and look for a contiguous run of at least
 *      13 blocks spaced by the active kernel's known footprint (256 B on
 *      TOS/EmuTOS, 272 B on MagiC). We do NOT guess adjacency from the
 *      smallest observed gap, because pre-existing alternating gaps could
 *      produce a uniform spacing (e.g. 512 B) that is not actually contiguous.
 *   3. Progressively free two strictly interior blocks per step inside that
 *      verified run (indices +1,+3 -> +5,+7 -> +9,+11) so every freed block
 *      is physically bounded on both sides by live fence blocks from our
 *      batch, and each step adds two holes to the exact same heap layout.
 *   4. If the kernel footprint is unknown or no 13-block verified run exists,
 *      keep the 0-hole baseline and report why fragmented samples were skipped.
 */
static void record_skipped_query_levels(struct bench_ctx *ctx,
                                        const unsigned int *hole_steps,
                                        size_t step_count,
                                        size_t start_index,
                                        const char *reason)
{
    size_t k;

    for (k = start_index; k < step_count; ++k) {
        char label[48];

        snprintf(label, sizeof(label), "Malloc(-1) query (%u holes)",
                 hole_steps[k]);
        bench_record_skip(ctx, BENCH_SUBSYS_MEMORY, label, reason);
    }
}

int bench_memory_malloc_query(struct bench_ctx *ctx)
{
    static const unsigned int hole_steps[] = { 2U, 4U, 6U };
    const size_t step_count = sizeof(hole_steps) / sizeof(hole_steps[0]);
    const char *kernel_name = ctx->report->env.kernel_name;
    uintptr_t expected_footprint =
        expected_footprint_for_kernel(ctx->report->env.kernel_kind);
    unsigned int i;
    unsigned int allocated = 0;
    unsigned int best_start = 0;
    unsigned int best_len = 0;
    unsigned int holes = 0;
    unsigned long hole_free_failures = 0;
    unsigned long cleanup_failures = 0;
    uintptr_t min_spacing = 0;
    uintptr_t max_spacing = 0;
    int setup_failed = 0;
    int baseline_ok = 0;

    output_puts("Running Malloc(-1) query latency vs. holes...");

    /* Step 1: Allocate one 16-block batch used across all four levels. */
    for (i = 0; i < BATCH_SIZE; ++i) {
        long address = Malloc(FRAGMENT_BLOCK_SIZE);

        /*
         * GEMDOS Malloc() returns a positive 32-bit address on success,
         * 0 when out of memory, or a negative error code on failure.
         */
        if (address <= 0) {
            setup_failed = 1;
            break;
        }
        batch[i] = (void *)address;
        ++allocated;
    }

    if (setup_failed) {
        /* Always release any blocks we managed to allocate before leaving. */
        cleanup_failures = release_batch(allocated);
        output_printf("Malloc(-1) query: setup stopped after %u/%u blocks; "
                      "cleanup failures: %lu",
                      allocated, BATCH_SIZE, cleanup_failures);
        bench_record_fail(ctx, BENCH_SUBSYS_MEMORY, "Malloc(-1) query",
                          "setup allocation failed");
        bench_record_skip(ctx, BENCH_SUBSYS_MEMORY,
                          "Malloc(-1) query (0 holes)",
                          "skipped after setup failure");
        record_skipped_query_levels(ctx, hole_steps, step_count, 0U,
                                    "skipped after setup failure");
        if (cleanup_failures != 0) {
            bench_record_fail(ctx, BENCH_SUBSYS_MEMORY,
                              "Malloc(-1) batch cleanup",
                              "Mfree failed during cleanup");
        }
        return cleanup_failures == 0;
    }

    /*
     * Step 2: Always measure the 0-hole baseline first so it stays independent
     * of layout verification.
     */
    baseline_ok = time_malloc_query_sample(ctx, 0U);
    if (!baseline_ok) {
        record_skipped_query_levels(ctx, hole_steps, step_count, 0U,
                                    "skipped after baseline failure");
    }

    if (baseline_ok) {
        /* Step 3: Sort in place and verify a contiguous run. */
        sort_pointers_by_address(batch, allocated);
        if (allocated > 0) {
            unsigned int cur_start = 0;
            unsigned int cur_len = 1;

            best_start = 0;
            best_len = 1;
            for (i = 0; i + 1U < allocated; ++i) {
                uintptr_t gap =
                    (uintptr_t)batch[i + 1U] - (uintptr_t)batch[i];

                if (i == 0 || gap < min_spacing) {
                    min_spacing = gap;
                }
                if (i == 0 || gap > max_spacing) {
                    max_spacing = gap;
                }

                if (expected_footprint != 0U && gap == expected_footprint) {
                    ++cur_len;
                    if (cur_len > best_len) {
                        best_start = cur_start;
                        best_len = cur_len;
                    }
                } else {
                    cur_start = i + 1U;
                    cur_len = 1;
                }
            }
        }

        if (expected_footprint != 0U) {
            output_printf("Malloc(-1) layout: kernel %s; expected footprint "
                          "%lu bytes; verified run %u/%u blocks "
                          "(observed spacing: %lu..%lu bytes)",
                          kernel_name, (unsigned long)expected_footprint,
                          best_len, allocated, (unsigned long)min_spacing,
                          (unsigned long)max_spacing);
        } else {
            output_printf("Malloc(-1) layout: kernel %s; expected footprint "
                          "unknown (observed spacing: %lu..%lu bytes)",
                          kernel_name, (unsigned long)min_spacing,
                          (unsigned long)max_spacing);
        }
    }

    /*
     * Step 4: Only run the fragmented levels (2, 4, 6 holes) if the baseline
     * succeeded and we verified a contiguous run long enough to fence every
     * freed block on both sides.
     */
    if (baseline_ok && expected_footprint == 0U) {
        char reason[BENCH_NOTE_MAX];

        output_printf("Malloc(-1) query: skipped fragmented queries "
                      "(2, 4, 6 holes) - unknown allocation footprint for %s",
                      kernel_name);
        snprintf(reason, sizeof(reason), "unknown footprint (%s)", kernel_name);
        record_skipped_query_levels(ctx, hole_steps, step_count, 0U, reason);
    } else if (baseline_ok && best_len < MALLOC_QUERY_MIN_RUN) {
        char reason[BENCH_NOTE_MAX];

        output_printf("Malloc(-1) query: skipped fragmented queries "
                      "(2, 4, 6 holes) - verified run %u < required %u blocks",
                      best_len, MALLOC_QUERY_MIN_RUN);
        snprintf(reason, sizeof(reason), "verified run %u/%u blocks",
                 best_len, MALLOC_QUERY_MIN_RUN);
        record_skipped_query_levels(ctx, hole_steps, step_count, 0U, reason);
    } else if (baseline_ok) {
        size_t step_index;

        /*
         * Each step frees the next two odd-offset blocks inside the verified
         * run (best_start + 1, +3, +5, +7, +9, +11), leaving every even-offset
         * block (best_start + 0, +2, ..., +12) live as a fence.
         */
        for (step_index = 0; step_index < step_count; ++step_index) {
            unsigned int target_holes = hole_steps[step_index];

            while (holes < target_holes) {
                unsigned int idx = best_start + (2U * holes) + 1U;

                if (Mfree(batch[idx]) == 0) {
                    batch[idx] = NULL;
                    ++holes;
                } else {
                    ++hole_free_failures;
                    break;
                }
            }

            if (hole_free_failures != 0) {
                char label[48];

                output_printf("Malloc(-1) query (%u holes): skipped queries "
                              "after %lu hole-free failure(s)",
                              target_holes, hole_free_failures);
                snprintf(label, sizeof(label), "Malloc(-1) query (%u holes)",
                         target_holes);
                bench_record_fail(ctx, BENCH_SUBSYS_MEMORY, label,
                                  "hole-free failed");
                record_skipped_query_levels(ctx, hole_steps, step_count,
                                            step_index + 1U,
                                            "skipped after hole-free failure");
                break;
            }

            if (!time_malloc_query_sample(ctx, holes)) {
                record_skipped_query_levels(ctx, hole_steps, step_count,
                                            step_index + 1U,
                                            "skipped after query failure");
                break;
            }
        }
    }

    /* Step 5: Release every block still live in the shared batch. */
    cleanup_failures = release_batch(allocated);
    output_printf("  batch cleanup: hole-free failures: %lu; "
                  "cleanup failures: %lu",
                  hole_free_failures, cleanup_failures);
    if (cleanup_failures != 0) {
        bench_record_fail(ctx, BENCH_SUBSYS_MEMORY,
                          "Malloc(-1) batch cleanup",
                          "Mfree failed during cleanup");
    }

    /*
     * Returning 0 tells the orchestrator to halt further tests if we could not
     * clean up, preventing leaked blocks from skewing later benchmarks.
     */
    return cleanup_failures == 0;
}

int bench_memory_largest_after_fragmentation(struct bench_ctx *ctx)
{
    long starting_largest = ctx->report->env.initial_largest_block;
    unsigned int i;
    unsigned int allocated = 0;
    unsigned int holes = 0;
    unsigned long hole_free_failures = 0;
    unsigned long cleanup_failures;
    unsigned long hole_request_bytes;
    long block_size = FRAGMENT_BLOCK_SIZE;
    long before_holes;
    long largest;
    long after_cleanup;

    if (starting_largest > 0) {
        block_size = starting_largest / (2L * BATCH_SIZE);
        if (block_size < FRAGMENT_BLOCK_SIZE) {
            block_size = FRAGMENT_BLOCK_SIZE;
        }
    }
    if (starting_largest < 0) {
        output_printf("Largest-block scenario: starting query failed (%ld); "
                      "using %ld-byte requests",
                      starting_largest, block_size);
    } else {
        output_printf("Largest-block scenario: starting largest block %ld bytes; "
                      "%u requests of %ld bytes",
                      starting_largest, BATCH_SIZE, block_size);
    }

    for (i = 0; i < BATCH_SIZE; ++i) {
        long address = Malloc(block_size);

        if (address <= 0) {
            cleanup_failures = release_batch(allocated);
            output_printf("Largest-block scenario: setup stopped after %u/%u "
                          "blocks; cleanup failures: %lu",
                          allocated, BATCH_SIZE, cleanup_failures);
            bench_record_fail(ctx, BENCH_SUBSYS_MEMORY,
                              "Largest block after 8 holes",
                              "setup allocation failed");
            return cleanup_failures == 0;
        }
        batch[i] = (void *)address;
        ++allocated;
    }
    output_printf("  setup requested %lu bytes across %u blocks",
                  (unsigned long)allocated * (unsigned long)block_size,
                  allocated);

    before_holes = Malloc(-1L);
    if (before_holes < 0) {
        output_printf("Largest-block scenario: pre-hole query failed (%ld)",
                      before_holes);
        cleanup_failures = release_batch(allocated);
        if (cleanup_failures != 0) {
            output_printf("  cleanup failures after query failure: %lu",
                          cleanup_failures);
        }
        bench_record_fail(ctx, BENCH_SUBSYS_MEMORY,
                          "Largest block after 8 holes",
                          "pre-hole query failed");
        return cleanup_failures == 0;
    }
    output_printf("Largest free block before holes: %ld bytes", before_holes);

    for (i = 0; i < allocated; i += 2U) {
        if (Mfree(batch[i]) == 0) {
            batch[i] = NULL;
            ++holes;
        } else {
            ++hole_free_failures;
        }
    }

    hole_request_bytes = (unsigned long)holes * (unsigned long)block_size;
    largest = Malloc(-1L);
    if (largest < 0) {
        output_printf("Largest free block after fragmentation: query failed (%ld)",
                      largest);
    } else {
        output_printf("Largest free block after fragmentation (%u holes): %ld bytes; "
                      "freed-hole requests: %lu bytes",
                      holes, largest, hole_request_bytes);
    }
    if (hole_free_failures != 0) {
        output_printf("  hole-free failures: %lu", hole_free_failures);
    }

    cleanup_failures = release_batch(allocated);
    after_cleanup = Malloc(-1L);
    if (after_cleanup < 0) {
        output_printf("Largest-block scenario: post-cleanup query failed (%ld)",
                      after_cleanup);
    } else {
        output_printf("Largest free block after scenario cleanup: %ld bytes",
                      after_cleanup);
    }
    if (cleanup_failures != 0) {
        output_printf("  cleanup failures: %lu", cleanup_failures);
    }

    if (largest < 0) {
        bench_record_fail(ctx, BENCH_SUBSYS_MEMORY,
                          "Largest block after 8 holes",
                          "post-hole query failed");
    } else {
        enum bench_status status =
            (hole_free_failures == 0 && cleanup_failures == 0 &&
             after_cleanup >= 0)
            ? BENCH_STATUS_PASS
            : BENCH_STATUS_FAIL;
        bench_record_bytes(ctx, BENCH_SUBSYS_MEMORY,
                           "Largest block after 8 holes",
                           (unsigned long)largest, status, NULL);
    }
    return cleanup_failures == 0;
}

int bench_memory_max_live_blocks(struct bench_ctx *ctx)
{
    void *list = NULL;
    unsigned long blocks = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures = 0;
    long allocation_result = 0;
    long largest_while_allocated;
    enum bench_status status;
    const char *note = NULL;

    while (blocks < MAX_LIVE_BLOCKS) {
        long address = Malloc((long)sizeof(void *));

        if (address <= 0) {
            allocation_result = address;
            break;
        }
        *(void **)address = list;
        list = (void *)address;
        ++blocks;
    }

    largest_while_allocated = Malloc(-1L);
    while (list != NULL) {
        void *next = *(void **)list;

        if (Mfree(list) != 0) {
            ++free_failures;
            if (Mfree(list) != 0) {
                ++cleanup_failures;
            }
        }
        list = next;
    }

    output_printf("Maximum simultaneously allocated minimum-size blocks: %lu",
                  blocks);
    if (largest_while_allocated < 0) {
        output_printf("  Largest free block while held: query failed (%ld)",
                      largest_while_allocated);
    } else {
        output_printf("  Largest free block while held: %ld bytes",
                      largest_while_allocated);
    }
    if (blocks == MAX_LIVE_BLOCKS) {
        output_printf("  safety cap reached; result is at least %lu blocks",
                      blocks);
        note = "safety cap reached";
    } else {
        output_printf("  allocation stopped with result %ld",
                      allocation_result);
    }
    output_printf("  Mfree failures while releasing blocks: %lu; "
                  "retry failures: %lu",
                  free_failures, cleanup_failures);

    status = (blocks > 0UL && free_failures == 0 && cleanup_failures == 0 &&
              largest_while_allocated >= 0)
        ? BENCH_STATUS_PASS
        : BENCH_STATUS_FAIL;
    bench_record_count(ctx, BENCH_SUBSYS_MEMORY,
                       "Max simultaneously live blocks",
                       blocks, "blocks", status, note);
    return cleanup_failures == 0;
}

int bench_memory_mshrink(struct bench_ctx *ctx)
{
    const char *label = "Mshrink (2048 to 256 B)";
    unsigned long attempts = 0;
    unsigned long completed = 0;
    unsigned long verified = 0;
    unsigned long allocation_failures = 0;
    unsigned long shrink_failures = 0;
    unsigned long verification_failures = 0;
    unsigned long cleanup_failures = 0;
    unsigned long retry_failures = 0;
    long shrink_error = 0;
    uint32_t ticks = 0;
    unsigned long round;
    unsigned int i;
    const char *note = NULL;

    output_puts("Running Mshrink block shrinking...");

    /* Each round owns at most 16 * 2048 bytes (32 KiB). The shared
     * batch slots start empty and successful frees clear them again. */
    for (i = 0; i < BATCH_SIZE; ++i) {
        batch[i] = NULL;
    }

    for (round = 1; round <= MSHRINK_ROUNDS; ++round) {
        unsigned int allocated;
        unsigned int shrunk = 0;
        long free_error = 0;

        for (allocated = 0; allocated < BATCH_SIZE; ++allocated) {
            long address = Malloc(MSHRINK_ALLOC_BYTES);
            volatile uint8_t *bytes;

            if (address <= 0) {
                ++allocation_failures;
                note = "allocation failed";
                output_printf("  allocation failed at round %lu block %u: %ld",
                              round, allocated, address);
                break;
            }
            batch[allocated] = (void *)address;

            /* Give each block distinct markers at both ends of the part
             * we keep. Volatile forces a fresh read after the GEMDOS call. */
            bytes = batch[allocated];
            bytes[0] = (uint8_t)(0x30U + allocated);
            bytes[MSHRINK_RETAINED_BYTES - 1] = (uint8_t)(0xc0U + allocated);
        }

        /* Only time full batches. MiNTLib supplies the reserved zero word
         * for GEMDOS. The size is what we keep, not the amount to release. */
        if (allocated == BATCH_SIZE) {
            uint32_t start = timing_read_hz_200();

            while (shrunk < BATCH_SIZE) {
                ++attempts;
                shrink_error = Mshrink(batch[shrunk], MSHRINK_RETAINED_BYTES);
                if (shrink_error != 0) {
                    break;
                }
                ++shrunk;
            }
            ticks += timing_elapsed_ticks(start, timing_read_hz_200());
            completed += shrunk;

            if (shrink_error != 0) {
                ++shrink_failures;
                note = "Mshrink failed";
                output_printf("  Mshrink failed at round %lu block %u: "
                              "returned %ld", round, shrunk, shrink_error);
            }
        }

        /* Even after a failed call, check every earlier success. Bytes
         * from offset 256 onward may already belong to another allocation. */
        for (i = 0; i < shrunk; ++i) {
            const volatile uint8_t *bytes = batch[i];
            unsigned int first = bytes[0];
            unsigned int last = bytes[MSHRINK_RETAINED_BYTES - 1];

            if (first == 0x30U + i && last == 0xc0U + i) {
                ++verified;
            } else {
                ++verification_failures;
                note = "prefix verification failed";
                output_printf("  prefix verification failed at round %lu "
                              "block %u: first 0x%02x (expected 0x%02x), "
                              "last 0x%02x (expected 0x%02x)",
                              round, i, first, 0x30U + i, last, 0xc0U + i);
            }
        }

        /* A failed shrink leaves the original block ours to free. Retry
         * only the slots still occupied after the first cleanup pass. */
        cleanup_failures = release_batch_track(allocated, &free_error);
        if (cleanup_failures != 0) {
            note = "cleanup failed";
            output_printf("  cleanup Mfree failed for %lu block(s): last err %ld",
                          cleanup_failures, free_error);
            retry_failures = release_batch_track(allocated, &free_error);
            if (retry_failures != 0) {
                output_printf("  cleanup Mfree retry failed for %lu block(s): "
                              "last err %ld", retry_failures, free_error);
            }
        }
        if (note != NULL) {
            break;
        }
    }

    if (attempts != 0) {
        timing_report_rate(label, ticks, attempts, "call attempts", "call");
    }
    output_printf("  completed shrinks: %lu/%lu; verified prefixes: %lu/%lu; "
                  "allocation failures: %lu; shrink failures: %lu (last err %ld); "
                  "verification failures: %lu; cleanup failures: %lu; "
                  "retry failures: %lu",
                  completed, MSHRINK_EXPECTED_CALLS, verified,
                  MSHRINK_EXPECTED_CALLS, allocation_failures, shrink_failures,
                  shrink_error, verification_failures, cleanup_failures,
                  retry_failures);

    if (attempts == 0) {
        bench_record_fail(ctx, BENCH_SUBSYS_MEMORY, label, note);
    } else {
        enum bench_status status =
            (note == NULL && attempts == MSHRINK_EXPECTED_CALLS &&
             completed == attempts && verified == completed)
            ? BENCH_STATUS_PASS : BENCH_STATUS_FAIL;

        bench_record_rate(ctx, BENCH_SUBSYS_MEMORY, label, ticks, attempts,
                          "call", status, note);
    }

    /* A recovered cleanup error fails this row. Only a leaked block
     * makes later memory measurements unsafe. */
    return retry_failures == 0;
}
