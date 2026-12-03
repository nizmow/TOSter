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

void timing_report_rate(const char *label, uint32_t ticks,
                        unsigned long operations, const char *unit,
                        const char *rate_unit)
{
    unsigned long long elapsed_ms = (unsigned long long)ticks * 5ULL;
    unsigned long long elapsed_us = (unsigned long long)ticks * 5000ULL;
    unsigned long long microseconds_per_operation = operations == 0
        ? 0
        : (elapsed_us + operations / 2UL) / operations;

    output_printf("%s: %lu ticks (%llu ms), %lu %s, about %llu us/%s",
                  label, (unsigned long)ticks, elapsed_ms, operations, unit,
                  microseconds_per_operation, rate_unit);
}
