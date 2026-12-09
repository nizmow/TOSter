#include "timing.h"

#include "output.h"

#include <mint/osbind.h>

static long read_clock_supervisor(void)
{
    return *(volatile long *)0x4baUL;
}

uint32_t timing_read_hz_200(void)
{
    return (uint32_t)Supexec(read_clock_supervisor);
}

uint32_t timing_elapsed_ticks(uint32_t start, uint32_t end)
{
    return end - start;
}

/*
 * Convert a 200 Hz tick count (5 ms = 5000 us per tick) and operation count
 * into rounded microseconds per operation using integer math (no floating
 * point is required on a plain Motorola 68000 without an FPU).
 */
unsigned long timing_us_per_op(uint32_t ticks, unsigned long operations)
{
    unsigned long long elapsed_us;

    if (operations == 0UL) {
        return 0UL;
    }
    elapsed_us = (unsigned long long)ticks * 5000ULL;
    return (unsigned long)((elapsed_us + operations / 2UL) / operations);
}

/*
 * Convert a 200 Hz tick count and transferred byte count into rounded KiB/s
 * (1 KiB = 1024 bytes). Returns 0 when ticks == 0 because the elapsed time
 * fell below one 5 ms tick.
 */
unsigned long timing_kb_per_sec(uint32_t ticks, unsigned long bytes)
{
    unsigned long long denom;

    if (ticks == 0U || bytes == 0UL) {
        return 0UL;
    }
    denom = (unsigned long long)ticks * 1024ULL;
    return (unsigned long)(((unsigned long long)bytes * 200ULL + denom / 2ULL) /
                           denom);
}

void timing_report_rate(const char *label, uint32_t ticks,
                        unsigned long operations, const char *unit,
                        const char *rate_unit)
{
    unsigned long long elapsed_ms = (unsigned long long)ticks * 5ULL;
    unsigned long microseconds_per_operation =
        timing_us_per_op(ticks, operations);

    output_printf("%s: %lu ticks (%llu ms), %lu %s, about %lu us/%s",
                  label, (unsigned long)ticks, elapsed_ms, operations, unit,
                  microseconds_per_operation, rate_unit);
}

void timing_report_throughput(const char *label, uint32_t ticks,
                              unsigned long bytes, unsigned long calls)
{
    unsigned long long elapsed_ms = (unsigned long long)ticks * 5ULL;
    unsigned long kb_per_sec = timing_kb_per_sec(ticks, bytes);

    if (ticks == 0U && bytes > 0UL) {
        output_printf("%s: 0 ticks (<5 ms), %lu bytes in %lu calls",
                      label, bytes, calls);
    } else {
        output_printf("%s: %lu ticks (%llu ms), %lu bytes in %lu calls, "
                      "about %lu KB/s",
                      label, (unsigned long)ticks, elapsed_ms, bytes, calls,
                      kb_per_sec);
    }
}
