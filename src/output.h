#ifndef TOSTER_OUTPUT_H
#define TOSTER_OUTPUT_H

#include <stddef.h>

#define OUTPUT_DEFAULT_LOG_PATH "TOSTER.LOG"

void output_init(void);
int output_open_log(const char *path);
void output_close_log(void);
int output_is_logging(void);
const char *output_log_path(void);
int output_save_log(const char *path);

void output_puts(const char *line);
void output_printf(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));

const char *output_raw_data(void);
size_t output_raw_len(void);

#endif
