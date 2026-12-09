#ifndef TOSTER_TIMING_H
#define TOSTER_TIMING_H

#include <stdint.h>

uint32_t timing_read_hz_200(void);
uint32_t timing_elapsed_ticks(uint32_t start, uint32_t end);
unsigned long timing_us_per_op(uint32_t ticks, unsigned long operations);
unsigned long timing_kb_per_sec(uint32_t ticks, unsigned long bytes);
void timing_report_rate(const char *label, uint32_t ticks,
                        unsigned long operations, const char *unit,
                        const char *rate_unit);
void timing_report_throughput(const char *label, uint32_t ticks,
                              unsigned long bytes, unsigned long calls);

#endif
