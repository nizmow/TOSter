#include "output.h"

#include "ui.h"

#include <mint/osbind.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define OUTPUT_RAW_CAPACITY 16384U
#define OUTPUT_LINE_CAPACITY 256U
#define OUTPUT_PATH_CAPACITY 128U

static char raw_buf[OUTPUT_RAW_CAPACITY];
static size_t raw_len = 0;
static int raw_truncated = 0;

static long log_handle = -1L;
static char active_log_path[OUTPUT_PATH_CAPACITY];

static void write_all(long handle, const char *data, size_t len)
{
    if (handle < 0L || len == 0U) {
        return;
    }
    (void)Fwrite((short)handle, (long)len, data);
}

static void write_line_crlf(long handle, const char *line, size_t len)
{
    static const char crlf[2] = { '\r', '\n' };

    if (handle < 0L) {
        return;
    }
    write_all(handle, line, len);
    write_all(handle, crlf, sizeof(crlf));
}

void output_init(void)
{
    raw_len = 0;
    raw_truncated = 0;
    log_handle = -1L;
    active_log_path[0] = '\0';
}

int output_open_log(const char *path)
{
    long handle;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }
    output_close_log();

    handle = Fcreate(path, 0);
    if (handle < 0L) {
        return 0;
    }

    log_handle = handle;
    snprintf(active_log_path, sizeof(active_log_path), "%s", path);
    return 1;
}

void output_close_log(void)
{
    if (log_handle >= 0L) {
        (void)Fclose((short)log_handle);
        log_handle = -1L;
    }
}

int output_is_logging(void)
{
    return log_handle >= 0L;
}

const char *output_log_path(void)
{
    return active_log_path[0] != '\0' ? active_log_path : NULL;
}

int output_save_log(const char *path)
{
    long handle;
    size_t pos = 0;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }

    handle = Fcreate(path, 0);
    if (handle < 0L) {
        return 0;
    }

    while (pos < raw_len) {
        size_t start = pos;

        while (pos < raw_len && raw_buf[pos] != '\n') {
            ++pos;
        }
        write_line_crlf(handle, raw_buf + start, pos - start);
        if (pos < raw_len && raw_buf[pos] == '\n') {
            ++pos;
        }
    }

    (void)Fclose((short)handle);
    return 1;
}

static void emit_single_line(const char *line, size_t len)
{
    size_t stored_offset = OUTPUT_RAW_CAPACITY;

    if (log_handle >= 0L) {
        write_line_crlf(log_handle, line, len);
    }

    if (!raw_truncated && raw_len + len + 1U <= OUTPUT_RAW_CAPACITY) {
        stored_offset = raw_len;
        if (len > 0U) {
            memcpy(raw_buf + raw_len, line, len);
            raw_len += len;
        }
        raw_buf[raw_len++] = '\n';
    } else {
        raw_truncated = 1;
    }

    ui_append_line(line, len, stored_offset);
}

void output_puts(const char *line)
{
    const char *cursor;

    if (line == NULL) {
        emit_single_line("", 0U);
        return;
    }

    cursor = line;
    for (;;) {
        const char *nl = strchr(cursor, '\n');

        if (nl == NULL) {
            emit_single_line(cursor, strlen(cursor));
            break;
        }
        emit_single_line(cursor, (size_t)(nl - cursor));
        cursor = nl + 1;
        if (*cursor == '\0') {
            break;
        }
    }
}

void output_printf(const char *fmt, ...)
{
    char line[OUTPUT_LINE_CAPACITY];
    va_list args;
    int written;

    va_start(args, fmt);
    written = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);

    if (written < 0) {
        return;
    }
    output_puts(line);
}

const char *output_raw_data(void)
{
    return raw_buf;
}

size_t output_raw_len(void)
{
    return raw_len;
}
