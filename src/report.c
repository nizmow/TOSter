#include "report.h"

#include "output.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * Static line table holding the currently formatted report. No dynamic
 * Malloc() is used so building or re-formatting the report cannot fail due to
 * heap fragmentation and never disturbs GEMDOS memory state.
 */
#define REPORT_MAX_LINES 128U
#define REPORT_LINE_MAX 120U
#define REPORT_MIN_WIDTH 32U
#define REPORT_MAX_WIDTH 78U

static char report_lines[REPORT_MAX_LINES][REPORT_LINE_MAX + 1U];
static unsigned int report_count = 0;

static void append_line(const char *text)
{
    if (report_count >= REPORT_MAX_LINES) {
        return;
    }
    snprintf(report_lines[report_count], sizeof(report_lines[report_count]),
             "%s", text != NULL ? text : "");
    ++report_count;
}

static void append_printf(const char *fmt, ...)
{
    va_list args;

    if (report_count >= REPORT_MAX_LINES) {
        return;
    }
    va_start(args, fmt);
    (void)vsnprintf(report_lines[report_count],
                    sizeof(report_lines[report_count]), fmt, args);
    va_end(args);
    ++report_count;
}

static void append_rule(char ch, unsigned int width)
{
    char rule[REPORT_MAX_WIDTH + 1U];
    unsigned int len = width > REPORT_MAX_WIDTH ? REPORT_MAX_WIDTH : width;

    memset(rule, ch, len);
    rule[len] = '\0';
    append_line(rule);
}

static const char *status_text(enum bench_status status)
{
    switch (status) {
    case BENCH_STATUS_PASS:
        return "PASS";
    case BENCH_STATUS_SKIP:
        return "SKIP";
    case BENCH_STATUS_FAIL:
    default:
        return "FAIL";
    }
}

static void format_metric(const struct bench_result *res, int compact,
                          char *out, size_t out_size)
{
    switch (res->metric_kind) {
    case BENCH_METRIC_RATE_US:
        if (compact) {
            snprintf(out, out_size, "%lu us/%s",
                     res->computed_value, res->unit);
        } else {
            snprintf(out, out_size, "%lu us/%s (%lut)",
                     res->computed_value, res->unit,
                     (unsigned long)res->ticks);
        }
        break;
    case BENCH_METRIC_THROUGHPUT_KBS:
        if (res->ticks == 0U && res->primary_value > 0UL) {
            snprintf(out, out_size, "<5ms (%lu B)", res->primary_value);
        } else if (compact) {
            snprintf(out, out_size, "%lu KB/s", res->computed_value);
        } else {
            snprintf(out, out_size, "%lu KB/s (%lut)",
                     res->computed_value, (unsigned long)res->ticks);
        }
        break;
    case BENCH_METRIC_COUNT:
        if (res->unit[0] != '\0') {
            snprintf(out, out_size, "%lu %s", res->primary_value, res->unit);
        } else {
            snprintf(out, out_size, "%lu", res->primary_value);
        }
        break;
    case BENCH_METRIC_BYTES:
        snprintf(out, out_size, "%lu B", res->primary_value);
        break;
    case BENCH_METRIC_NONE:
    default:
        snprintf(out, out_size, "%s", "-");
        break;
    }
}

static void format_label_clamped(const char *src, unsigned int max_len,
                                 char *out, size_t out_size)
{
    size_t len = strlen(src);

    if (max_len >= out_size) {
        max_len = (unsigned int)(out_size - 1U);
    }
    if (len <= max_len) {
        memcpy(out, src, len + 1U);
        return;
    }
    if (max_len <= 2U) {
        memcpy(out, src, max_len);
        out[max_len] = '\0';
        return;
    }
    memcpy(out, src, max_len - 2U);
    out[max_len - 2U] = '.';
    out[max_len - 1U] = '.';
    out[max_len] = '\0';
}

static void format_header(const struct bench_report *report, unsigned int cols)
{
    const struct bench_env *env = &report->env;
    unsigned int pass_rows = 0;
    unsigned int skip_rows = 0;
    unsigned int fail_rows = 0;
    unsigned int i;

    for (i = 0; i < report->result_count; ++i) {
        switch (report->results[i].status) {
        case BENCH_STATUS_PASS:
            ++pass_rows;
            break;
        case BENCH_STATUS_SKIP:
            ++skip_rows;
            break;
        case BENCH_STATUS_FAIL:
        default:
            ++fail_rows;
            break;
        }
    }

    append_line("TOSter Benchmark Report");
    append_rule('=', cols);

    if (cols >= 64U) {
        if (env->os_version_valid) {
            append_printf("System: %s (OS %u.%02x) | GEMDOS %u.%02x | "
                          "Timer: _hz_200 (5 ms)",
                          env->kernel_name,
                          (env->os_version >> 8) & 0xffU,
                          env->os_version & 0xffU,
                          env->gemdos_major, env->gemdos_minor);
        } else {
            append_printf("System: %s | GEMDOS %u.%02x | "
                          "Timer: _hz_200 (5 ms)",
                          env->kernel_name,
                          env->gemdos_major, env->gemdos_minor);
        }

        if (env->heap_checked && env->initial_largest_block >= 0 &&
            env->final_largest_block >= 0) {
            append_printf("Heap:   %ld B start -> %ld B end (restored: %s)",
                          env->initial_largest_block,
                          env->final_largest_block,
                          env->heap_restored ? "yes" : "no");
        }

        if (env->scratch_ready) {
            append_printf("Disk:   %s (drive %c:)",
                          env->scratch_dir,
                          env->scratch_drive != '\0' ? env->scratch_drive : '?');
        } else if (env->scratch_is_floppy) {
            append_printf("Disk:   skipped on floppy %c: (use --scratch)",
                          env->scratch_drive);
        }

        append_printf("Run:    %u/%u cases | %u passed, %u skipped, %u failed",
                      report->cases_run, report->cases_selected,
                      pass_rows, skip_rows, fail_rows);
    } else {
        /* Compact multi-line header for 40-column ST Low screens. */
        if (env->os_version_valid) {
            append_printf("OS: %s %u.%02x | GEMDOS %u.%02x",
                          env->kernel_name,
                          (env->os_version >> 8) & 0xffU,
                          env->os_version & 0xffU,
                          env->gemdos_major, env->gemdos_minor);
        } else {
            append_printf("OS: %s | GEMDOS %u.%02x",
                          env->kernel_name,
                          env->gemdos_major, env->gemdos_minor);
        }

        if (env->heap_checked && env->initial_largest_block >= 0 &&
            env->final_largest_block >= 0) {
            append_printf("Heap: %ld->%ld B (%s)",
                          env->initial_largest_block,
                          env->final_largest_block,
                          env->heap_restored ? "ok" : "changed");
        }

        if (env->scratch_ready) {
            append_printf("Disk: %s", env->scratch_dir);
        } else if (env->scratch_is_floppy) {
            append_printf("Disk: floppy %c: skipped", env->scratch_drive);
        }

        append_printf("Run: %u/%u | %uP %uS %uF",
                      report->cases_run, report->cases_selected,
                      pass_rows, skip_rows, fail_rows);
    }

    if (report->aborted) {
        append_line("Warning: run stopped early after a cleanup failure.");
    }
    if (report->truncated) {
        append_line("Warning: result table full; some rows were omitted.");
    }
}

void report_build(const struct bench_report *report, unsigned int width)
{
    unsigned int cols = width;
    unsigned int subsys;

    report_count = 0;
    if (report == NULL) {
        return;
    }

    if (cols < REPORT_MIN_WIDTH) {
        cols = REPORT_MIN_WIDTH;
    }
    if (cols > REPORT_MAX_WIDTH) {
        cols = REPORT_MAX_WIDTH;
    }

    format_header(report, cols);

    if (report->result_count == 0U) {
        append_line("");
        append_line("No benchmark results recorded.");
        append_rule('=', cols);
        return;
    }

    /* Group rows by subsystem so multi-subsystem runs stay organized. */
    for (subsys = (unsigned int)BENCH_SUBSYS_MEMORY;
         subsys <= (unsigned int)BENCH_SUBSYS_AES; ++subsys) {
        int printed_section = 0;
        unsigned int i;

        for (i = 0; i < report->result_count; ++i) {
            const struct bench_result *res = &report->results[i];
            char metric[32];

            if ((unsigned int)res->subsystem != subsys) {
                continue;
            }
            if (!printed_section) {
                append_line("");
                append_line(bench_subsystem_name((enum bench_subsystem)subsys));
                append_rule('-', cols);
                printed_section = 1;
            }

            if (cols >= 64U) {
                /*
                 * Wide table layout (ST Medium/High 78-80 cols):
                 *   <label (cols - 30)>  <metric (22)>  <PASS|SKIP|FAIL (4)>
                 * Total width: (cols - 30) + 2 + 22 + 2 + 4 = cols.
                 */
                unsigned int label_w = cols - 30U;
                char label_buf[BENCH_LABEL_MAX + 1U];

                format_label_clamped(res->label, label_w,
                                     label_buf, sizeof(label_buf));
                format_metric(res, 0, metric, sizeof(metric));
                append_printf("%-*s  %-22s  %-4s",
                              (int)label_w, label_buf, metric,
                              status_text(res->status));
            } else {
                /* Narrow two-line layout for 40-column ST Low screens. */
                char label_buf[BENCH_LABEL_MAX + 1U];

                format_label_clamped(res->label, cols,
                                     label_buf, sizeof(label_buf));
                format_metric(res, 1, metric, sizeof(metric));
                append_line(label_buf);
                append_printf("  %-24s [%s]",
                              metric, status_text(res->status));
            }

            if (res->note[0] != '\0') {
                append_printf("  note: %s", res->note);
            }
        }
    }

    append_rule('=', cols);
}

unsigned int report_line_count(void)
{
    return report_count;
}

const char *report_line_text(unsigned int index)
{
    if (index >= report_count) {
        return "";
    }
    return report_lines[index];
}

void report_emit_to_output(const struct bench_report *report,
                           unsigned int width)
{
    unsigned int i;

    report_build(report, width);
    output_puts("");
    for (i = 0; i < report_count; ++i) {
        output_puts(report_lines[i]);
    }
}
