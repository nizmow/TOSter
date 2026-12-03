#include "bench_memory.h"
#include "output.h"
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

enum config_status {
    CONFIG_NONE = 0,
    CONFIG_OK,
    CONFIG_INVALID
};

static char config_log_path[LOG_PATH_MAX];

static int is_space_char(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static enum config_status parse_config_line(char *line, int line_overflow,
                                            char *out, size_t out_size)
{
    char *p = line;

    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0' || *p == '#' || *p == ';') {
        return CONFIG_NONE;
    }

    if (tolower((unsigned char)p[0]) == 'l' &&
        tolower((unsigned char)p[1]) == 'o' &&
        tolower((unsigned char)p[2]) == 'g') {
        char *val = p + 3;

        while (*val == ' ' || *val == '\t') {
            ++val;
        }
        if (*val == '=') {
            char *val_end;
            size_t val_len;

            if (line_overflow) {
                return CONFIG_INVALID;
            }
            ++val;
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
                return CONFIG_INVALID;
            }
            memcpy(out, val, val_len + 1U);
            return CONFIG_OK;
        }
    }

    return CONFIG_NONE;
}

static enum config_status parse_config_log_path(char *out, size_t out_size)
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
        return CONFIG_NONE;
    }

    for (;;) {
        char c;

        if (chunk_pos >= chunk_len) {
            chunk_len = Fread((short)handle, (long)sizeof(chunk), chunk);
            chunk_pos = 0;
            if (chunk_len < 0L) {
                (void)Fclose((short)handle);
                return CONFIG_INVALID;
            }
            if (chunk_len == 0L) {
                if (line_len > 0U || line_overflow) {
                    enum config_status st;

                    line[line_len] = '\0';
                    st = parse_config_line(line, line_overflow, out, out_size);
                    (void)Fclose((short)handle);
                    return st;
                }
                break;
            }
        }

        c = chunk[chunk_pos++];
        if (c == '\0') {
            (void)Fclose((short)handle);
            return CONFIG_INVALID;
        }
        if (c == '\n' || c == '\r') {
            if (line_len > 0U || line_overflow) {
                enum config_status st;

                line[line_len] = '\0';
                st = parse_config_line(line, line_overflow, out, out_size);
                if (st != CONFIG_NONE) {
                    (void)Fclose((short)handle);
                    return st;
                }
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
    return CONFIG_NONE;
}

static const char *resolve_log_path(int argc, char **argv,
                                    int *config_invalid_out)
{
    enum config_status status;
    int i;

    *config_invalid_out = 0;
    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];

        if (strcmp(arg, "--log") == 0 || strcmp(arg, "-l") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '\0' &&
                argv[i + 1][0] != '-') {
                return argv[++i];
            }
            return OUTPUT_DEFAULT_LOG_PATH;
        }
        if (strncmp(arg, "--log=", 6U) == 0 && arg[6] != '\0') {
            return arg + 6;
        }
    }

    status = parse_config_log_path(config_log_path, sizeof(config_log_path));
    if (status == CONFIG_OK) {
        return config_log_path;
    }
    if (status == CONFIG_INVALID) {
        *config_invalid_out = 1;
    }

    return NULL;
}

int main(int argc, char **argv)
{
    const char *log_path;
    int config_invalid = 0;
    int log_open_failed = 0;
    unsigned short version;
    unsigned int major;
    unsigned int minor;

    output_init();
    log_path = resolve_log_path(argc, argv, &config_invalid);
    if (log_path != NULL && !output_open_log(log_path)) {
        log_open_failed = 1;
    }

    (void)ui_init();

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

    output_puts("TOSter GEMDOS memory benchmark");
    if (config_invalid) {
        output_puts("Warning: ignored invalid or truncated log path in "
                    CONFIG_PATH);
    } else if (log_open_failed) {
        output_printf("Warning: could not open log file: %s", log_path);
    }

    version = (unsigned short)Sversion();
    major = version & 0xffU;
    minor = (version >> 8) & 0xffU;
    output_printf("GEMDOS version: %u.%02x (raw 0x%04x); "
                  "timer: _hz_200, 200 Hz (5 ms/tick)",
                  major, minor, (unsigned int)version);

    (void)bench_memory_run();

    output_puts("Press any key to return to the desktop.");

    ui_end_run();
    ui_wait_for_exit();

    output_puts("Returning to desktop.");
    output_close_log();
    ui_shutdown();
    return 0;
}
