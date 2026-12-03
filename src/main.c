#include <mint/osbind.h>
#include <stdint.h>
#include <stdio.h>

#define IMMEDIATE_PAIRS 4096UL
#define BATCH_SIZE 16
#define BATCH_ROUNDS 512UL
#define RANDOM_OPERATIONS 8192UL
#define FRAGMENT_PROBES 2048UL
#define FRAGMENT_BLOCK_SIZE 256L
#define MAX_LIVE_BLOCKS 4096UL

static void *batch[BATCH_SIZE];
static void *random_slots[BATCH_SIZE];

static long read_clock_supervisor(void)
{
    return *(volatile long *)0x4baUL;
}

static uint32_t read_hz_200(void)
{
    return (uint32_t)Supexec(read_clock_supervisor);
}

static uint32_t elapsed_ticks(uint32_t start, uint32_t end)
{
    return end - start;
}

static void report_rate(const char *label, uint32_t ticks,
                        unsigned long operations, const char *unit,
                        const char *rate_unit)
{
    unsigned long long elapsed_ms = (unsigned long long)ticks * 5ULL;
    unsigned long long elapsed_us = (unsigned long long)ticks * 5000ULL;
    unsigned long long microseconds_per_operation = operations == 0
        ? 0
        : (elapsed_us + operations / 2UL) / operations;

    printf("%s: %lu ticks (%llu ms), %lu %s, about %llu us/%s\n",
           label, (unsigned long)ticks, elapsed_ms, operations, unit,
           microseconds_per_operation, rate_unit);
}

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
    uint32_t start = read_hz_200();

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

    report_rate("Immediate Malloc(32)/Mfree pairs",
                elapsed_ticks(start, read_hz_200()), attempts,
                "pair attempts", "pair");
    printf("  completed pairs: %lu; allocation failures: %lu; "
           "Mfree failures: %lu; cleanup failures: %lu\n",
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

        start = read_hz_200();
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

        middle = read_hz_200();
        allocation_ticks += elapsed_ticks(start, middle);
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
        free_ticks += elapsed_ticks(middle, read_hz_200());

        if (stopped || free_failures != 0) {
            break;
        }
    }

    cleanup_failures = release_batch(BATCH_SIZE);
    {
        char label[48];

        snprintf(label, sizeof(label), "%s allocation", name);
        report_rate(label, allocation_ticks, allocation_attempts,
                    "call attempts", "call");
        snprintf(label, sizeof(label), "%s freeing", name);
        report_rate(label, free_ticks, free_attempts,
                    "call attempts", "call");
    }
    printf("  successful allocations: %lu/%lu; successful frees: %lu/%lu; "
           "allocation failures: %lu; timed Mfree failures: %lu; "
           "cleanup failures: %lu\n",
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

    start = read_hz_200();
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
        uint32_t ticks = elapsed_ticks(start, read_hz_200());

        for (i = 0; i < BATCH_SIZE; ++i) {
            if (random_slots[i] != NULL) {
                if (Mfree(random_slots[i]) == 0) {
                    random_slots[i] = NULL;
                } else {
                    ++cleanup_failures;
                }
            }
        }
        report_rate("Deterministic randomized Malloc/Mfree",
                    ticks, operations, "operations", "operation");
    }

    printf("  peak live blocks: %lu; successful allocations: %lu; "
           "successful frees: %lu; allocation failures: %lu; "
           "timed Mfree failures: %lu; cleanup failures: %lu\n",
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
            printf("Fragmented heap (%u holes): setup stopped after %u/%u "
                   "blocks; cleanup failures: %lu\n",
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
            start = read_hz_200();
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
                uint32_t ticks = elapsed_ticks(start, read_hz_200());
                char label[48];

                snprintf(label, sizeof(label), "Fragmented heap (%u holes)",
                         holes);
                report_rate(label, ticks, attempts,
                            "pair attempts", "pair");
            }
        } else {
            printf("Fragmented heap (%u holes): skipped probes after "
                   "%lu hole-free failure(s)\n",
                   holes, hole_free_failures);
        }

        if (unfreed_probe != NULL && Mfree(unfreed_probe) != 0) {
            ++cleanup_failures;
        }
        cleanup_failures += release_batch(allocated);
        printf("  completed pairs: %lu; allocation failures: %lu; "
               "hole-free failures: %lu; timed Mfree failures: %lu; "
               "cleanup failures: %lu\n",
               pairs, allocation_failures, hole_free_failures,
               probe_free_failures, cleanup_failures);
        if (cleanup_failures != 0) {
            return 0;
        }
    }

    return 1;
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
        printf("Largest-block scenario: starting query failed (%ld); "
               "using %ld-byte requests\n",
               starting_largest, block_size);
    } else {
        printf("Largest-block scenario: starting largest block %ld bytes; "
               "%u requests of %ld bytes\n",
               starting_largest, BATCH_SIZE, block_size);
    }

    for (i = 0; i < BATCH_SIZE; ++i) {
        long address = Malloc(block_size);

        if (address <= 0) {
            cleanup_failures = release_batch(allocated);
            printf("Largest-block scenario: setup stopped after %u/%u "
                   "blocks; cleanup failures: %lu\n",
                   allocated, BATCH_SIZE, cleanup_failures);
            return cleanup_failures == 0;
        }
        batch[i] = (void *)address;
        ++allocated;
    }
    printf("  setup requested %lu bytes across %u blocks\n",
           (unsigned long)allocated * (unsigned long)block_size, allocated);

    before_holes = Malloc(-1L);
    if (before_holes < 0) {
        printf("Largest-block scenario: pre-hole query failed (%ld)\n",
               before_holes);
        cleanup_failures = release_batch(allocated);
        if (cleanup_failures != 0) {
            printf("  cleanup failures after query failure: %lu\n",
                   cleanup_failures);
        }
        return cleanup_failures == 0;
    }
    printf("Largest free block before holes: %ld bytes\n", before_holes);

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
        printf("Largest free block after fragmentation: query failed (%ld)\n",
               largest);
    } else {
        printf("Largest free block after fragmentation (%u holes): %ld bytes; "
               "freed-hole requests: %lu bytes\n",
               holes, largest, hole_request_bytes);
    }
    if (hole_free_failures != 0) {
        printf("  hole-free failures: %lu\n", hole_free_failures);
    }

    cleanup_failures = release_batch(allocated);
    after_cleanup = Malloc(-1L);
    if (after_cleanup < 0) {
        printf("Largest-block scenario: post-cleanup query failed (%ld)\n",
               after_cleanup);
    } else {
        printf("Largest free block after scenario cleanup: %ld bytes\n",
               after_cleanup);
    }
    if (cleanup_failures != 0) {
        printf("  cleanup failures: %lu\n", cleanup_failures);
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

    printf("Maximum simultaneously allocated minimum-size blocks: %lu\n",
           blocks);
    if (largest_while_allocated < 0) {
        printf("  Largest free block while held: query failed (%ld)\n",
               largest_while_allocated);
    } else {
        printf("  Largest free block while held: %ld bytes\n",
               largest_while_allocated);
    }
    if (blocks == MAX_LIVE_BLOCKS) {
        printf("  safety cap reached; result is at least %lu blocks\n",
               blocks);
    } else {
        printf("  allocation stopped with result %ld\n", allocation_result);
    }
    printf("  Mfree failures while releasing blocks: %lu; "
           "retry failures: %lu\n",
           free_failures, cleanup_failures);
    return cleanup_failures == 0;
}


int main(void)
{
    unsigned short version;
    unsigned int major;
    unsigned int minor;
    long initial_largest;
    long final_largest;
    int safe_to_continue = 1;

    puts("TOSter GEMDOS memory benchmark");
    version = (unsigned short)Sversion();
    major = version & 0xffU;
    minor = (version >> 8) & 0xffU;
    printf("GEMDOS version: %u.%02x (raw 0x%04x); "
           "timer: _hz_200, 200 Hz (5 ms/tick)\n",
           major, minor, (unsigned int)version);
    fflush(stdout);

    initial_largest = Malloc(-1L);
    if (initial_largest < 0) {
        printf("Largest free block before tests: query failed (%ld)\n",
               initial_largest);
    } else {
        printf("Largest free block before tests: %ld bytes\n",
               initial_largest);
    }

    puts("Running immediate allocation/free pairs...");
    fflush(stdout);
    safe_to_continue = benchmark_immediate_pairs();
    if (safe_to_continue) {
        puts("Running FIFO and LIFO batches...");
        fflush(stdout);
        safe_to_continue = benchmark_batch_order("FIFO", 0);
    }
    if (safe_to_continue) {
        safe_to_continue = benchmark_batch_order("LIFO", 1);
    }
    if (safe_to_continue) {
        puts("Running deterministic randomized operations...");
        fflush(stdout);
        safe_to_continue = benchmark_randomized();
    }
    if (safe_to_continue) {
        puts("Running increasingly fragmented heaps...");
        fflush(stdout);
        safe_to_continue = benchmark_fragmented_heap();
    }
    if (safe_to_continue) {
        safe_to_continue =
            report_largest_block_after_fragmentation(initial_largest);
    }
    if (safe_to_continue) {
        safe_to_continue = report_maximum_live_blocks();
    }
    if (!safe_to_continue) {
        puts("Stopping remaining tests because memory cleanup failed.");
    }

    final_largest = Malloc(-1L);
    if (final_largest < 0) {
        printf("Largest free block after all tests: query failed (%ld)\n",
               final_largest);
    } else {
        printf("Largest free block after all tests: %ld bytes\n",
               final_largest);
        if (initial_largest >= 0) {
            printf("Heap restored to starting largest block: %s\n",
                   final_largest == initial_largest ? "yes" : "no");
        }
    }

    puts("Press any key to return to the desktop.");
    fflush(stdout);
    (void)Cnecin();
    puts("Returning to desktop.");
    return 0;
}
