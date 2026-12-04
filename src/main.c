#include "bench.h"
#include "output.h"
#include "report.h"
#include "ui.h"

#include <ctype.h>
#include <mint/osbind.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define CONFIG_PATH "TOSTER.CFG"
#define CONFIG_CHUNK_SIZE 128U
#define CONFIG_LINE_MAX 256U
#define LOG_PATH_MAX 128U

struct app_config {
    char log_path[LOG_PATH_MAX];
    int has_log_path;
    int config_invalid;
    int cli_error;
    char cli_error_msg[128];
    int list_only;
    struct bench_filter filter;
};

/*
 * Keep the full benchmark report in static storage (.bss) instead of on the
 * stack. Atari ST programs often run with small default stacks (e.g. 4-8 KiB),
 * so placing multi-kilobyte structs in static memory prevents stack overflow.
 */
static struct bench_report run_report;

static int is_space_char(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int key_matches(const char *start, size_t len, const char *expected)
{
    size_t i;

    if (strlen(expected) != len) {
        return 0;
    }
    for (i = 0; i < len; ++i) {
        if (tolower((unsigned char)start[i]) !=
            tolower((unsigned char)expected[i])) {
            return 0;
        }
    }
    return 1;
}

static int copy_trimmed_value(char *val, int line_overflow,
                              char *out, size_t out_size)
{
    char *val_end;
    size_t val_len;

    if (line_overflow) {
        return 0;
    }
    while (*val == ' ' || *val == '\t') {
        ++val;
    }
    val_end = val + strlen(val);
    while (val_end > val && is_space_char(val_end[-1])) {
        --val_end;
    }
    *val_end = '\0';
    val_len = (size_t)(val_end - val);
    if (val_len == 0U || val_len >= out_size) {
        return 0;
    }
    memcpy(out, val, val_len + 1U);
    return 1;
}

static void parse_config_line(char *line, int line_overflow,
                              struct app_config *cfg)
{
    char *p = line;
    char *eq;
    char *key_end;
    size_t key_len;

    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0' || *p == '#' || *p == ';') {
        return;
    }

    eq = strchr(p, '=');
    if (eq == NULL) {
        return;
    }

    key_end = eq;
    while (key_end > p && (key_end[-1] == ' ' || key_end[-1] == '\t')) {
        --key_end;
    }
    key_len = (size_t)(key_end - p);

    if (key_matches(p, key_len, "log")) {
        if (copy_trimmed_value(eq + 1, line_overflow,
                               cfg->log_path, sizeof(cfg->log_path))) {
            cfg->has_log_path = 1;
        } else {
            cfg->config_invalid = 1;
        }
    } else if (key_matches(p, key_len, "suite")) {
        if (!copy_trimmed_value(eq + 1, line_overflow,
                                cfg->filter.suite, sizeof(cfg->filter.suite))) {
            cfg->config_invalid = 1;
        }
    } else if (key_matches(p, key_len, "only")) {
        if (!copy_trimmed_value(eq + 1, line_overflow,
                                cfg->filter.only, sizeof(cfg->filter.only))) {
            cfg->config_invalid = 1;
        }
    } else if (key_matches(p, key_len, "scratch")) {
        if (!copy_trimmed_value(eq + 1, line_overflow,
                                cfg->filter.scratch_base,
                                sizeof(cfg->filter.scratch_base))) {
            cfg->config_invalid = 1;
        }
    }
}

/*
 * Read optional key=value settings from TOSTER.CFG in the working directory
 * using GEMDOS Fopen/Fread/Fclose directly (so configuration loading works
 * identically with or without AES/desktop).
 */
static void parse_config_file(struct app_config *cfg)
{
    char chunk[CONFIG_CHUNK_SIZE];
    char line[CONFIG_LINE_MAX];
    long handle;
    long chunk_pos = 0;
    long chunk_len = 0;
    size_t line_len = 0;
    int line_overflow = 0;

    handle = Fopen(CONFIG_PATH, 0);
    if (handle < 0L) {
        return;
    }

    for (;;) {
        char c;

        if (chunk_pos >= chunk_len) {
            chunk_len = Fread((short)handle, (long)sizeof(chunk), chunk);
            chunk_pos = 0;
            if (chunk_len < 0L) {
                cfg->config_invalid = 1;
                (void)Fclose((short)handle);
                return;
            }
            if (chunk_len == 0L) {
                if (line_len > 0U || line_overflow) {
                    line[line_len] = '\0';
                    parse_config_line(line, line_overflow, cfg);
                }
                break;
            }
        }

        c = chunk[chunk_pos++];
        if (c == '\0') {
            cfg->config_invalid = 1;
            (void)Fclose((short)handle);
            return;
        }
        if (c == '\n' || c == '\r') {
            if (line_len > 0U || line_overflow) {
                line[line_len] = '\0';
                parse_config_line(line, line_overflow, cfg);
                line_len = 0U;
                line_overflow = 0;
            }
            continue;
        }

        if (line_len + 1U < sizeof(line)) {
            line[line_len++] = c;
        } else {
            line_overflow = 1;
        }
    }

    (void)Fclose((short)handle);
}

static int copy_bounded_str(const char *src, char *out, size_t out_size)
{
    size_t len;

    if (src == NULL || out_size == 0U) {
        return 0;
    }
    len = strlen(src);
    if (len == 0U || len >= out_size) {
        return 0;
    }
    memcpy(out, src, len + 1U);
    return 1;
}

static void set_cli_error(struct app_config *cfg, const char *msg)
{
    if (!cfg->cli_error) {
        cfg->cli_error = 1;
        snprintf(cfg->cli_error_msg, sizeof(cfg->cli_error_msg), "%s", msg);
    }
}

static void parse_cli_args(int argc, char **argv, struct app_config *cfg)
{
    int i;

    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];

        if (strcmp(arg, "--log") == 0 || strcmp(arg, "-l") == 0) {
            const char *path = OUTPUT_DEFAULT_LOG_PATH;

            if (i + 1 < argc && argv[i + 1][0] != '\0' &&
                argv[i + 1][0] != '-') {
                path = argv[++i];
            }
            if (!copy_bounded_str(path, cfg->log_path, sizeof(cfg->log_path))) {
                cfg->has_log_path = 0;
                set_cli_error(cfg, "Error: log path exceeds maximum length.");
            } else {
                cfg->has_log_path = 1;
            }
        } else if (strncmp(arg, "--log=", 6U) == 0) {
            if (arg[6] == '\0') {
                cfg->has_log_path = 0;
                set_cli_error(cfg, "Error: --log= requires a file path.");
            } else if (!copy_bounded_str(arg + 6, cfg->log_path,
                                         sizeof(cfg->log_path))) {
                cfg->has_log_path = 0;
                set_cli_error(cfg, "Error: log path exceeds maximum length.");
            } else {
                cfg->has_log_path = 1;
            }
        } else if (strcmp(arg, "--suite") == 0) {
            if (i + 1 >= argc || argv[i + 1][0] == '\0' ||
                argv[i + 1][0] == '-') {
                set_cli_error(cfg, "Error: --suite requires a subsystem name.");
            } else if (!copy_bounded_str(argv[++i], cfg->filter.suite,
                                         sizeof(cfg->filter.suite))) {
                set_cli_error(cfg, "Error: --suite value exceeds maximum length.");
            } else {
                cfg->filter.only[0] = '\0';
            }
        } else if (strncmp(arg, "--suite=", 8U) == 0) {
            if (arg[8] == '\0') {
                set_cli_error(cfg, "Error: --suite= requires a subsystem name.");
            } else if (!copy_bounded_str(arg + 8, cfg->filter.suite,
                                         sizeof(cfg->filter.suite))) {
                set_cli_error(cfg, "Error: --suite= value exceeds maximum length.");
            } else {
                cfg->filter.only[0] = '\0';
            }
        } else if (strcmp(arg, "--only") == 0) {
            if (i + 1 >= argc || argv[i + 1][0] == '\0' ||
                argv[i + 1][0] == '-') {
                set_cli_error(cfg, "Error: --only requires a benchmark id.");
            } else if (!copy_bounded_str(argv[++i], cfg->filter.only,
                                         sizeof(cfg->filter.only))) {
                set_cli_error(cfg, "Error: --only value exceeds maximum length.");
            } else {
                cfg->filter.suite[0] = '\0';
            }
        } else if (strncmp(arg, "--only=", 7U) == 0) {
            if (arg[7] == '\0') {
                set_cli_error(cfg, "Error: --only= requires a benchmark id.");
            } else if (!copy_bounded_str(arg + 7, cfg->filter.only,
                                         sizeof(cfg->filter.only))) {
                set_cli_error(cfg, "Error: --only= value exceeds maximum length.");
            } else {
                cfg->filter.suite[0] = '\0';
            }
        } else if (strcmp(arg, "--scratch") == 0) {
            if (i + 1 >= argc || argv[i + 1][0] == '\0' ||
                argv[i + 1][0] == '-') {
                set_cli_error(cfg, "Error: --scratch requires a directory path.");
            } else if (!copy_bounded_str(argv[++i], cfg->filter.scratch_base,
                                         sizeof(cfg->filter.scratch_base))) {
                set_cli_error(cfg,
                              "Error: --scratch path exceeds maximum length.");
            }
        } else if (strncmp(arg, "--scratch=", 10U) == 0) {
            if (arg[10] == '\0') {
                set_cli_error(cfg, "Error: --scratch= requires a directory path.");
            } else if (!copy_bounded_str(arg + 10, cfg->filter.scratch_base,
                                         sizeof(cfg->filter.scratch_base))) {
                set_cli_error(cfg,
                              "Error: --scratch= path exceeds maximum length.");
            }
        } else if (strcmp(arg, "--list") == 0) {
            cfg->list_only = 1;
        }
    }
}

int main(int argc, char **argv)
{
    struct app_config cfg;
    int log_open_failed = 0;

    memset(&cfg, 0, sizeof(cfg));
    output_init();

    /* Load TOSTER.CFG first so explicit command-line flags override it. */
    parse_config_file(&cfg);
    parse_cli_args(argc, argv, &cfg);

    /*
     * Reject malformed or overlong CLI options before opening any log file or
     * running benchmarks so truncated paths cannot overwrite the wrong file
     * and empty selectors cannot silently trigger a full run.
     */
    if (cfg.cli_error) {
        (void)ui_init();
        ui_set_status("TOSter | Invalid command-line option");
        output_puts(cfg.cli_error_msg);
        output_puts("Usage: TOSTER.PRG [--log [path]] [--scratch dir] "
                    "[--suite name | --only id] [--list]");
        output_puts("Press any key to return to the desktop.");
        ui_wait_for_exit();
        ui_shutdown();
        return 1;
    }

    if (cfg.has_log_path && !output_open_log(cfg.log_path)) {
        log_open_failed = 1;
    }

    (void)ui_init();

    if (cfg.list_only) {
        ui_set_status("TOSter | Benchmark list");
        bench_list_cases();
        output_puts("Press any key to return to the desktop.");
        ui_wait_for_exit();
        output_puts("Returning to desktop.");
        output_close_log();
        ui_shutdown();
        return 0;
    }

    /*
     * Reject unknown --suite / --only selectors with a non-zero exit code
     * instead of silently running zero benchmarks and returning 0.
     */
    if (!bench_filter_has_matches(&cfg.filter)) {
        ui_set_status("TOSter | Unknown benchmark selector");
        if (cfg.filter.only[0] != '\0') {
            output_printf("Error: no benchmark matches selector '%s'",
                          cfg.filter.only);
        } else {
            output_printf("Error: no benchmark matches suite '%s'",
                          cfg.filter.suite);
        }
        bench_list_cases();
        output_puts("Press any key to return to the desktop.");
        ui_wait_for_exit();
        output_puts("Returning to desktop.");
        output_close_log();
        ui_shutdown();
        return 1;
    }

    if (output_is_logging()) {
        char status[128];

        snprintf(status, sizeof(status),
                 "TOSter | Running benchmarks... (log: %s)",
                 output_log_path());
        ui_set_status(status);
    } else {
        ui_set_status("TOSter | Running benchmarks...");
    }

    ui_begin_run();

    output_puts("TOSter Atari TOS benchmark");
    if (cfg.config_invalid) {
        output_puts("Warning: ignored invalid or truncated setting in "
                    CONFIG_PATH);
    }
    if (log_open_failed) {
        output_printf("Warning: could not open log file: %s", cfg.log_path);
    }

    (void)bench_run(&cfg.filter, ui_is_gem(), &run_report);

    /*
     * Append the formatted summary table to the output stream so TOSTER.LOG
     * and console fallback mode both end with the structured report.
     */
    report_emit_to_output(&run_report, 78U);
    output_puts("Press any key to return to the desktop.");

    ui_end_run();
    ui_show_report(&run_report);
    ui_wait_for_exit();

    output_puts("Returning to desktop.");
    output_close_log();
    ui_shutdown();
    return 0;
}
