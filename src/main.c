#include <mint/osbind.h>
#include <stdint.h>
#include <stdio.h>

#define IMMEDIATE_PAIRS 4096UL
#define BATCH_SIZE 128
#define BATCH_ROUNDS 64UL
#define RANDOM_OPERATIONS 8192UL
#define FRAGMENT_PROBES 2048UL
#define FRAGMENT_BLOCK_SIZE 256L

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
                        unsigned long operations, const char *unit)
{
    unsigned long elapsed_ms = (unsigned long)ticks * 5UL;
    unsigned long microseconds_per_operation = operations == 0
        ? 0
        : ((unsigned long)ticks * 5000UL + operations / 2UL) / operations;

    printf("%s: %lu ticks (%lu ms), %lu %s, about %lu us/%s\n",
           label, (unsigned long)ticks, elapsed_ms, operations, unit,
           microseconds_per_operation, unit);
}

static unsigned long release_batch(unsigned int count)
{
    unsigned int i;
    unsigned long errors = 0;

    for (i = 0; i < count; ++i) {
        if (batch[i] != NULL) {
            if (Mfree(batch[i]) == 0) {
                batch[i] = NULL;
            } else {
                ++errors;
            }
        }
    }

    return errors;
}

static void benchmark_immediate_pairs(void)
{
    unsigned long pairs = 0;
    unsigned long errors = 0;
    unsigned long i;
    uint32_t start = read_hz_200();

    for (i = 0; i < IMMEDIATE_PAIRS; ++i) {
        long address = Malloc(32L);

        if (address == 0) {
            ++errors;
            break;
        }
        if (Mfree((void *)address) != 0) {
            ++errors;
            break;
        }
        ++pairs;
    }

    report_rate("Immediate Malloc(32)/Mfree pairs",
                elapsed_ticks(start, read_hz_200()), pairs, "pairs");
    if (errors != 0) {
        printf("  stopped after an allocation or free error\n");
    }
}

static void benchmark_batch_order(const char *name, int lifo)
{
    unsigned long allocation_ticks = 0;
    unsigned long free_ticks = 0;
    unsigned long allocation_calls = 0;
    unsigned long free_calls = 0;
    unsigned long errors = 0;
    unsigned long round;
    unsigned int allocated;
    int failed = 0;

    for (round = 0; round < BATCH_ROUNDS; ++round) {
        uint32_t start;
        unsigned int i;

        allocated = 0;
        start = read_hz_200();
        for (i = 0; i < BATCH_SIZE; ++i) {
            long address;

            ++allocation_calls;
            address = Malloc(64L);
            if (address == 0) {
                failed = 1;
                break;
            }
            batch[i] = (void *)address;
            ++allocated;
        }
        allocation_ticks += elapsed_ticks(start, read_hz_200());

        start = read_hz_200();
        for (i = 0; i < allocated; ++i) {
            unsigned int index = lifo ? allocated - i - 1U : i;

            if (Mfree(batch[index]) == 0) {
                batch[index] = NULL;
                ++free_calls;
            } else {
                ++errors;
            }
        }
        free_ticks += elapsed_ticks(start, read_hz_200());

        if (failed || errors != 0) {
            break;
        }
    }

    errors += release_batch(BATCH_SIZE);
    {
        char label[48];

        snprintf(label, sizeof(label), "%s allocation", name);
        report_rate(label, (uint32_t)allocation_ticks,
                    allocation_calls, "calls");
        snprintf(label, sizeof(label), "%s freeing", name);
        report_rate(label, (uint32_t)free_ticks, free_calls, "calls");
    }
    if (failed || errors != 0) {
        printf("  stopped early; allocation/free errors: %lu\n", errors);
    }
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

static void benchmark_randomized(void)
{
    uint32_t state = 0x6d2b79f5UL;
    unsigned long live = 0;
    unsigned long maximum_live = 0;
    unsigned long allocation_failures = 0;
    unsigned long errors = 0;
    unsigned long i;
    uint32_t start;

    for (i = 0; i < BATCH_SIZE; ++i) {
        random_slots[i] = NULL;
    }

    start = read_hz_200();
    for (i = 0; i < RANDOM_OPERATIONS; ++i) {
        unsigned int index = (unsigned int)(next_random(&state) % BATCH_SIZE);

        if (random_slots[index] != NULL) {
            if (Mfree(random_slots[index]) == 0) {
                random_slots[index] = NULL;
                --live;
            } else {
                ++errors;
            }
        } else {
            long size = 16L + (long)(next_random(&state) % 241UL);
            long address = Malloc(size);

            if (address != 0) {
                random_slots[index] = (void *)address;
                ++live;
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
                if (Mfree(random_slots[i]) != 0) {
                    ++errors;
                }
                random_slots[i] = NULL;
            }
        }
        report_rate("Deterministic randomized Malloc/Mfree",
                    ticks, RANDOM_OPERATIONS, "operations");
    }

    printf("  peak live blocks: %lu; allocation failures: %lu; free errors: %lu\n",
           maximum_live, allocation_failures, errors);
}

static void benchmark_fragmented_heap(void)
{
    static const unsigned int hole_counts[] = { 0, 16, 32, 64 };
    unsigned int level;

    for (level = 0; level < sizeof(hole_counts) / sizeof(hole_counts[0]);
         ++level) {
        unsigned int i;
        unsigned int allocated = 0;
        unsigned int holes = 0;
        unsigned int stride = hole_counts[level] == 0
            ? 1U
            : BATCH_SIZE / hole_counts[level];
        unsigned long pairs = 0;
        unsigned long errors = 0;
        uint32_t start;
        int failed = 0;

        for (i = 0; i < BATCH_SIZE; ++i) {
            long address = Malloc(FRAGMENT_BLOCK_SIZE);

            if (address == 0) {
                failed = 1;
                break;
            }
            batch[i] = (void *)address;
            ++allocated;
        }

        for (i = 0; i < allocated && holes < hole_counts[level]; ++i) {
            if (i % stride == 0 && Mfree(batch[i]) == 0) {
                batch[i] = NULL;
                ++holes;
            }
        }

        start = read_hz_200();
        for (i = 0; i < FRAGMENT_PROBES; ++i) {
            long address = Malloc(512L);

            if (address == 0) {
                failed = 1;
                break;
            }
            if (Mfree((void *)address) != 0) {
                ++errors;
                break;
            }
            ++pairs;
        }
        {
            uint32_t ticks = elapsed_ticks(start, read_hz_200());
            char label[48];

            snprintf(label, sizeof(label), "Fragmented heap (%u holes)",
                     holes);
            report_rate(label, ticks, pairs, "pairs");
        }

        errors += release_batch(allocated);
        if (failed || errors != 0) {
            printf("  fragmented-heap case stopped early; errors: %lu\n",
                   errors);
        }
    }
}

static void report_largest_block_after_fragmentation(void)
{
    unsigned int i;
    unsigned int allocated = 0;
    unsigned int holes = 0;
    int failed = 0;
    long largest;

    for (i = 0; i < BATCH_SIZE; ++i) {
        long address = Malloc(FRAGMENT_BLOCK_SIZE);

        if (address == 0) {
            failed = 1;
            break;
        }
        batch[i] = (void *)address;
        ++allocated;
    }

    for (i = 0; i < allocated; i += 2U) {
        if (Mfree(batch[i]) == 0) {
            batch[i] = NULL;
            ++holes;
        }
    }

    largest = Malloc(-1L);
    if (largest < 0) {
        printf("Largest block after fragmentation: query failed (%ld)\n",
               largest);
    } else {
        printf("Largest block after fragmentation (%u holes): %ld bytes\n",
               holes, largest);
    }
    if (failed) {
        printf("  heap did not provide all %u fragmentation blocks\n",
               BATCH_SIZE);
    }
    (void)release_batch(allocated);
}

static void report_maximum_live_blocks(void)
{
    void *list = NULL;
    unsigned long blocks = 0;
    unsigned long errors = 0;

    for (;;) {
        long address = Malloc((long)sizeof(void *));

        if (address == 0) {
            break;
        }
        *(void **)address = list;
        list = (void *)address;
        ++blocks;
    }

    while (list != NULL) {
        void *next = *(void **)list;

        if (Mfree(list) != 0) {
            ++errors;
        }
        list = next;
    }

    printf("Maximum simultaneously allocated minimum-size blocks: %lu\n",
           blocks);
    if (errors != 0) {
        printf("  free errors while releasing blocks: %lu\n", errors);
    }
}

int main(void)
{
    long largest = Malloc(-1L);

    puts("TOSter GEMDOS memory benchmark");
    printf("GEMDOS version: 0x%04x; timer: _hz_200, 200 Hz (5 ms/tick)\n",
           (unsigned int)(unsigned short)Sversion());
    printf("Largest free block before tests: %ld bytes\n", largest);

    puts("Running immediate allocation/free pairs...");
    fflush(stdout);
    benchmark_immediate_pairs();
    puts("Running FIFO and LIFO batches...");
    fflush(stdout);
    benchmark_batch_order("FIFO", 0);
    benchmark_batch_order("LIFO", 1);
    puts("Running deterministic randomized operations...");
    fflush(stdout);
    benchmark_randomized();
    puts("Running increasingly fragmented heaps...");
    fflush(stdout);
    benchmark_fragmented_heap();
    report_largest_block_after_fragmentation();
    report_maximum_live_blocks();

    puts("Press a key to return to the desktop.");
    fflush(stdout);
    (void)getchar();
    return 0;
}
