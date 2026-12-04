#ifndef TOSTER_REPORT_H
#define TOSTER_REPORT_H

#include "bench.h"

/*
 * Format a structured bench_report into an internal static line buffer sized
 * for `width` character columns (e.g. 78 on ST Med/High, 38 on ST Low).
 *
 * Keeping report formatting decoupled from src/ui.c lets both the current
 * fullscreen Report/Log toggle and a future titled/scrollable GEM Results
 * window render the exact same report data.
 */
void report_build(const struct bench_report *report, unsigned int width);

unsigned int report_line_count(void);
const char *report_line_text(unsigned int index);

/*
 * Emit the formatted summary report through output_puts() so it appears at the
 * end of TOSTER.LOG and in console fallback mode (when AES is unavailable).
 */
void report_emit_to_output(const struct bench_report *report,
                           unsigned int width);

#endif
