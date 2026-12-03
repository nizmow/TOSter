#ifndef TOSTER_UI_H
#define TOSTER_UI_H

#include <gem.h>
#include <stddef.h>

int ui_init(void);
void ui_shutdown(void);

int ui_is_gem(void);
short ui_vdi_handle(void);
short ui_window_handle(void);
void ui_work_area(GRECT *out);

void ui_begin_run(void);
void ui_end_run(void);

void ui_set_status(const char *status);
void ui_append_line(const char *text, size_t len, size_t raw_offset);
void ui_wait_for_exit(void);

#endif
