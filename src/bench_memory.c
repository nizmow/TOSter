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
 * Atari ST system variables in protected low RAM ($0000-$07FF):
 * - _sysbase (0x4f2) points to the OSHEADER structure and has been initialized
 *   on both cold and warm resets since TOS 1.00. Its second 16-bit word
 *   (offset +2) is os_version (e.g. 0x0104 for TOS 1.04, 0x0106 for TOS 1.06).
 * - _p_cookies (0x5a0) points to the "cookie jar": a table of 4-character
 *   ASCII tags used by TOS 1.06+, EmuTOS, MagiC, and FreeMiNT to advertise
 *   features. Stock TOS 1.00-1.04 predate the cookie jar and do not clear
 *   0x5a0 on warm reset, so we only dereference _p_cookies when os_version or
 *   GEMDOS Sversion() confirms a cookie-aware environment.
 */
#define SYSBASE_PTR_ADDR 0x4f2UL
#define TOS_VERSION_1_00 0x0100U
#define TOS_VERSION_1_06 0x0106U
#define GEMDOS_VERSION_0_15 0x0015U
#define COOKIE_JAR_PTR_ADDR 0x5a0UL
#define COOKIE_MAGX 0x4d616758UL /* "MagX" in big-endian ASCII (MagiC OS) */
#define COOKIE_MINT 0x4d694e54UL /* "MiNT" in big-endian ASCII (FreeMiNT) */
#define COOKIE_JAR_MAX_ENTRIES 1024U
/*
 * MagiC stores a 16-byte Memory Control Block (MCB: magic, length, owner,
 * prev) inline immediately before each allocated block in RAM, so contiguous
 * 256-byte allocations sit 272 bytes apart rather than 256 bytes apart.
 */
#define MAGIC_MCB_SIZE 16UL
#define MAX_LIVE_BLOCKS 4096UL

static void *batch[BATCH_SIZE];
static void *random_slots[BATCH_SIZE];

static unsigned long release_batch(unsigned int count)
{
    unsigned int i;
    unsigned long failures = 0;

    for (i = 0; i < count; ++i) {
        if (batch[i] != NULL) {
            if (Mfree(batch[i]) == 0) {
                batch[i] = NULL;
            } else {
                ++failures;
            }
        }
    }

    return failures;
}

static int benchmark_immediate_pairs(void)
{
    unsigned long attempts = 0;
    unsigned long pairs = 0;
    unsigned long allocation_failures = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures = 0;
    unsigned long i;
    uint32_t start = timing_read_hz_200();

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

    timing_report_rate("Immediate Malloc(32)/Mfree pairs",
                       timing_elapsed_ticks(start, timing_read_hz_200()),
                       attempts, "pair attempts", "pair");
    output_printf("  completed pairs: %lu; allocation failures: %lu; "
                  "Mfree failures: %lu; cleanup failures: %lu",
                  pairs, allocation_failures, free_failures, cleanup_failures);
    return cleanup_failures == 0;
}

static int benchmark_batch_order(const char *name, int lifo)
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

        snprintf(label, sizeof(label), "%s allocation", name);
        timing_report_rate(label, allocation_ticks, allocation_attempts,
                           "call attempts", "call");
        snprintf(label, sizeof(label), "%s freeing", name);
        timing_report_rate(label, free_ticks, free_attempts,
                           "call attempts", "call");
    }
    output_printf("  successful allocations: %lu/%lu; successful frees: %lu/%lu; "
                  "allocation failures: %lu; timed Mfree failures: %lu; "
                  "cleanup failures: %lu",
                  allocation_successes, allocation_attempts,
                  free_successes, free_attempts, allocation_failures,
                  free_failures, cleanup_failures);
    return cleanup_failures == 0;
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

static int benchmark_randomized(void)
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
    }

    output_printf("  peak live blocks: %lu; successful allocations: %lu; "
                  "successful frees: %lu; allocation failures: %lu; "
                  "timed Mfree failures: %lu; cleanup failures: %lu",
                  maximum_live, allocation_successes, free_successes,
                  allocation_failures, free_failures, cleanup_failures);
    return cleanup_failures == 0;
}

static int benchmark_fragmented_heap(void)
{
    static const unsigned int hole_counts[] = { 0, 2, 4, 8 };
    unsigned int level;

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
        int setup_failed = 0;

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
            {
                uint32_t ticks =
                    timing_elapsed_ticks(start, timing_read_hz_200());
                char label[48];

                snprintf(label, sizeof(label), "Fragmented heap (%u holes)",
                         holes);
                timing_report_rate(label, ticks, attempts,
                                   "pair attempts", "pair");
            }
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
        if (cleanup_failures != 0) {
            return 0;
        }
    }

    return 1;
}

enum kernel_footprint_kind {
    KERNEL_FOOTPRINT_UNKNOWN = 0,
    KERNEL_FOOTPRINT_TOS = 1,
    KERNEL_FOOTPRINT_MAGIC = 2,
    KERNEL_FOOTPRINT_MINT = 3
};

/*
 * Read OSHEADER.os_version via _sysbase (0x4f2) in 68000 Supervisor Mode.
 *
 * Low RAM ($0000-$07FF) is hardware-protected against User Mode access on the
 * Atari ST; reading 0x4f2 directly from normal C code causes a Bus Error.
 * Unlike _p_cookies, _sysbase has existed and been reset-safe since TOS 1.00.
 */
static long read_os_version_supervisor(void)
{
    uintptr_t sysbase_addr = *(volatile uintptr_t *)SYSBASE_PTR_ADDR;
    const volatile uint16_t *os_header;

    /*
     * On the Motorola 68000, reading a 16-bit word from an odd memory address
     * triggers a hardware Address Error exception, so reject NULL or odd
     * pointers before dereferencing.
     */
    if (sysbase_addr == 0U || (sysbase_addr & 1U) != 0U) {
        return -1L;
    }
    os_header = (const volatile uint16_t *)sysbase_addr;
    /*
     * OSHEADER begins with two 16-bit words:
     *   os_header[0] = os_entry (branch instruction to startup code)
     *   os_header[1] = os_version (e.g. 0x0100, 0x0104, 0x0106, 0x0206)
     */
    return (long)os_header[1];
}

/*
 * Return the active GEMDOS version ordered as (major << 8) | minor so normal
 * integer comparisons work (e.g. 0.15 -> 0x0015, 0.19 -> 0x0019, 0.20 -> 0x0020).
 * Sversion() returns the two bytes swapped (minor in the high byte, major low).
 */
static unsigned int read_gemdos_version(void)
{
    unsigned short raw = (unsigned short)Sversion();
    unsigned int major = raw & 0xffU;
    unsigned int minor = (raw >> 8) & 0xffU;

    return (major << 8) | minor;
}

/*
 * Scan the Atari cookie jar in 68000 Supervisor Mode (called via Supexec).
 *
 * Call this ONLY after confirming a cookie-aware environment (TOS 1.06+,
 * EmuTOS, MagiC, or FreeMiNT). Stock TOS 1.00-1.04 do not clear _p_cookies on
 * warm reset, so a stale pointer left by a pre-reset installer could bus-error
 * if dereferenced here.
 */
static long scan_cookie_jar_supervisor(void)
{
    /*
     * volatile tells GCC not to cache or optimize away this OS memory read.
     * uintptr_t is an unsigned integer wide enough to hold a 32-bit address.
     */
    uintptr_t jar_addr = *(volatile uintptr_t *)COOKIE_JAR_PTR_ADDR;
    const volatile uint32_t *jar;
    unsigned int entries = 0;
    int saw_magx = 0;

    if (jar_addr == 0U) {
        return (long)KERNEL_FOOTPRINT_TOS;
    }
    if ((jar_addr & 1U) != 0U) {
        return (long)KERNEL_FOOTPRINT_UNKNOWN;
    }

    jar = (const volatile uint32_t *)jar_addr;
    /*
     * Each entry is a pair of 32-bit values: jar[0] is the 4-byte ASCII tag
     * and jar[1] is its value. A tag of 0 marks the end of the table.
     */
    while (entries < COOKIE_JAR_MAX_ENTRIES && jar[0] != 0UL) {
        uint32_t tag = jar[0];

        if (tag == COOKIE_MINT) {
            return (long)KERNEL_FOOTPRINT_MINT;
        }
        if (tag == COOKIE_MAGX) {
            saw_magx = 1;
        }
        jar += 2;
        ++entries;
    }

    /* If we hit our cap without finding the 0 terminator, do not trust it. */
    if (entries == COOKIE_JAR_MAX_ENTRIES && jar[0] != 0UL) {
        return (long)KERNEL_FOOTPRINT_UNKNOWN;
    }

    return (long)(saw_magx ? KERNEL_FOOTPRINT_MAGIC : KERNEL_FOOTPRINT_TOS);
}

/*
 * Return the known contiguous address spacing for FRAGMENT_BLOCK_SIZE (256 B)
 * allocations on the active kernel, or 0 when the kernel's allocation
 * footprint cannot be predicted safely.
 *
 * - Positively identified stock early TOS (os_version 1.00-1.04 and GEMDOS
 *   <= 0.15): uses external MDs (256 B) directly without touching _p_cookies.
 * - Cookie-aware environments (os_version >= 1.06 OR GEMDOS > 0.15, which
 *   includes TOS 1.06+/2.x/3.x/4.x, EmuTOS 192K with GEMDOS 0.20, and MagiC
 *   or FreeMiNT booted over TOS 1.04): scans _p_cookies to distinguish
 *   TOS/EmuTOS (256 B), MagiC (272 B with 16-byte inline MCB), and FreeMiNT
 *   (unknown, since its quantum/page size depends on configuration).
 * - Unrecognized or invalid OS headers: skips _p_cookies and returns 0.
 */
static uintptr_t detect_expected_block_footprint(const char **kernel_name_out)
{
    long os_version_raw = Supexec(read_os_version_supervisor);
    unsigned int gemdos_ver = read_gemdos_version();
    unsigned int os_version;
    enum kernel_footprint_kind kind;

    if (os_version_raw < 0) {
        *kernel_name_out = "unknown";
        return 0U;
    }
    os_version = (unsigned int)os_version_raw;

    if (os_version >= TOS_VERSION_1_00 && os_version < TOS_VERSION_1_06 &&
        gemdos_ver <= GEMDOS_VERSION_0_15) {
        *kernel_name_out = "TOS 1.00-1.04";
        return (uintptr_t)FRAGMENT_BLOCK_SIZE;
    }

    if (os_version < TOS_VERSION_1_06 && gemdos_ver <= GEMDOS_VERSION_0_15) {
        *kernel_name_out = "unknown";
        return 0U;
    }

    kind = (enum kernel_footprint_kind)Supexec(scan_cookie_jar_supervisor);
    switch (kind) {
    case KERNEL_FOOTPRINT_MAGIC:
        *kernel_name_out = "MagiC";
        return (uintptr_t)FRAGMENT_BLOCK_SIZE + MAGIC_MCB_SIZE;
    case KERNEL_FOOTPRINT_MINT:
        *kernel_name_out = "MiNT";
        return 0U;
    case KERNEL_FOOTPRINT_TOS:
        *kernel_name_out = "TOS/EmuTOS";
        return (uintptr_t)FRAGMENT_BLOCK_SIZE;
    case KERNEL_FOOTPRINT_UNKNOWN:
    default:
        *kernel_name_out = "unknown";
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
static int time_malloc_query_sample(unsigned int holes)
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
static int benchmark_malloc_query(void)
{
    static const unsigned int hole_steps[] = { 2U, 4U, 6U };
    const char *kernel_name = "unknown";
    uintptr_t expected_footprint = 0U;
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
        return cleanup_failures == 0;
    }

    /*
     * Step 2: Always measure the 0-hole baseline first, before any OS-specific
     * cookie or layout inspection, so the baseline is completely independent.
     */
    baseline_ok = time_malloc_query_sample(0U);

    if (baseline_ok) {
        /* Step 3: Detect kernel footprint, sort in place, and verify run. */
        expected_footprint = detect_expected_block_footprint(&kernel_name);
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
        output_printf("Malloc(-1) query: skipped fragmented queries "
                      "(2, 4, 6 holes) - unknown allocation footprint for %s",
                      kernel_name);
    } else if (baseline_ok && best_len < MALLOC_QUERY_MIN_RUN) {
        output_printf("Malloc(-1) query: skipped fragmented queries "
                      "(2, 4, 6 holes) - verified run %u < required %u blocks",
                      best_len, MALLOC_QUERY_MIN_RUN);
    } else if (baseline_ok) {
        unsigned int step_index;

        /*
         * sizeof(hole_steps) / sizeof(hole_steps[0]) is a standard C idiom
         * that computes the element count of a fixed-size array at compile
         * time. Each step frees the next two odd-offset blocks inside the
         * verified run (best_start + 1, +3, +5, +7, +9, +11), leaving every
         * even-offset block (best_start + 0, +2, ..., +12) live as a fence.
         */
        for (step_index = 0;
             step_index < sizeof(hole_steps) / sizeof(hole_steps[0]);
             ++step_index) {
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
                output_printf("Malloc(-1) query (%u holes): skipped queries "
                              "after %lu hole-free failure(s)",
                              target_holes, hole_free_failures);
                break;
            }

            if (!time_malloc_query_sample(holes)) {
                break;
            }
        }
    }

    /* Step 5: Release every block still live in the shared batch. */
    cleanup_failures = release_batch(allocated);
    output_printf("  batch cleanup: hole-free failures: %lu; "
                  "cleanup failures: %lu",
                  hole_free_failures, cleanup_failures);

    /*
     * Returning 0 tells bench_memory_run() to halt further tests if we could
     * not clean up, preventing leaked blocks from skewing later benchmarks.
     */
    return cleanup_failures == 0;
}

static int report_largest_block_after_fragmentation(long starting_largest)
{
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
    return cleanup_failures == 0;
}

static int report_maximum_live_blocks(void)
{
    void *list = NULL;
    unsigned long blocks = 0;
    unsigned long free_failures = 0;
    unsigned long cleanup_failures = 0;
    long allocation_result = 0;
    long largest_while_allocated;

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
    } else {
        output_printf("  allocation stopped with result %ld",
                      allocation_result);
    }
    output_printf("  Mfree failures while releasing blocks: %lu; "
                  "retry failures: %lu",
                  free_failures, cleanup_failures);
    return cleanup_failures == 0;
}

int bench_memory_run(void)
{
    long initial_largest;
    long final_largest;
    int safe_to_continue = 1;

    initial_largest = Malloc(-1L);
    if (initial_largest < 0) {
        output_printf("Largest free block before tests: query failed (%ld)",
                      initial_largest);
    } else {
        output_printf("Largest free block before tests: %ld bytes",
                      initial_largest);
    }

    output_puts("Running immediate allocation/free pairs...");
    safe_to_continue = benchmark_immediate_pairs();
    if (safe_to_continue) {
        output_puts("Running FIFO and LIFO batches...");
        safe_to_continue = benchmark_batch_order("FIFO", 0);
    }
    if (safe_to_continue) {
        safe_to_continue = benchmark_batch_order("LIFO", 1);
    }
    if (safe_to_continue) {
        output_puts("Running deterministic randomized operations...");
        safe_to_continue = benchmark_randomized();
    }
    if (safe_to_continue) {
        output_puts("Running increasingly fragmented heaps...");
        safe_to_continue = benchmark_fragmented_heap();
    }
    if (safe_to_continue) {
        /*
         * Time GEMDOS Malloc(-1L) queries across 0, 2, 4, and 6 fenced holes
         * introduced into a single verified contiguous batch.
         */
        output_puts("Running Malloc(-1) query latency vs. holes...");
        safe_to_continue = benchmark_malloc_query();
    }
    if (safe_to_continue) {
        safe_to_continue =
            report_largest_block_after_fragmentation(initial_largest);
    }
    if (safe_to_continue) {
        safe_to_continue = report_maximum_live_blocks();
    }
    if (!safe_to_continue) {
        output_puts("Stopping remaining tests because memory cleanup failed.");
    }

    final_largest = Malloc(-1L);
    if (final_largest < 0) {
        output_printf("Largest free block after all tests: query failed (%ld)",
                      final_largest);
    } else {
        output_printf("Largest free block after all tests: %ld bytes",
                      final_largest);
        if (initial_largest >= 0) {
            output_printf("Heap restored to starting largest block: %s",
                          final_largest == initial_largest ? "yes" : "no");
        }
    }

    return safe_to_continue;
}
