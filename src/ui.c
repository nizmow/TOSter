#include "ui.h"

#include "output.h"
#include "report.h"

#include <mint/osbind.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef AP_TERM
#define AP_TERM 50
#endif

#ifndef TA_LEFT
#define TA_LEFT 0
#endif

#ifndef TA_TOP
#define TA_TOP 5
#endif

#define UI_MAX_LINES 512U
#define UI_MAX_COLS 120U
#define UI_STATUS_CAPACITY 128U

struct ui_line {
    uint16_t offset;
    uint8_t len;
    uint8_t indent;
};

static int gem_active = 0;
static int screen_locked = 0;
static short ap_id = -1;
static short vdi_handle = 0;
static short win_handle = -1;

static GRECT desk_rect;
static GRECT work_rect;
static short cell_w = 8;
static short cell_h = 16;
static short pad_x = 4;
static short pad_y = 2;
static short status_y = 0;
static int has_status_bar = 0;
static unsigned int visible_cols = 78U;
static unsigned int log_rows = 22U;

enum ui_view_mode {
    UI_VIEW_LOG = 0,
    UI_VIEW_REPORT = 1
};

static struct ui_line lines[UI_MAX_LINES];
static unsigned int line_count = 0;
static unsigned int top_line = 0;

static enum ui_view_mode active_view = UI_VIEW_LOG;
static int has_report = 0;
static unsigned int report_top_line = 0;

static char status_text[UI_STATUS_CAPACITY];
static int saved_on_demand = 0;

static void console_write_line(const char *text, size_t len)
{
    static const char crlf[2] = { '\r', '\n' };

    if (len > 0U) {
        (void)Fwrite(1, (long)len, text);
    }
    (void)Fwrite(1, (long)sizeof(crlf), crlf);
}

static void set_vdi_clip(const GRECT *clip)
{
    short pxy[4];

    pxy[0] = clip->g_x;
    pxy[1] = clip->g_y;
    pxy[2] = (short)(clip->g_x + clip->g_w - 1);
    pxy[3] = (short)(clip->g_y + clip->g_h - 1);
    vs_clip(vdi_handle, 1, pxy);
}

static void fill_rect(short x, short y, short w, short h, short color)
{
    short pxy[4];

    if (w <= 0 || h <= 0) {
        return;
    }
    pxy[0] = x;
    pxy[1] = y;
    pxy[2] = (short)(x + w - 1);
    pxy[3] = (short)(y + h - 1);
    vsf_color(vdi_handle, color);
    vr_recfl(vdi_handle, pxy);
}

static void draw_text_clamped(short x, short y, const char *text, size_t len,
                              unsigned int max_chars)
{
    char buf[UI_MAX_COLS + 1U];
    size_t copy_len = len;

    if (copy_len > max_chars) {
        copy_len = max_chars;
    }
    if (copy_len > UI_MAX_COLS) {
        copy_len = UI_MAX_COLS;
    }
    if (copy_len == 0U) {
        return;
    }
    memcpy(buf, text, copy_len);
    buf[copy_len] = '\0';
    v_gtext(vdi_handle, x, y, buf);
}

static void draw_log_row(unsigned int row)
{
    unsigned int idx = top_line + row;
    short y = (short)(work_rect.g_y + pad_y + (short)(row * (unsigned int)cell_h));
    const char *raw = output_raw_data();
    size_t raw_size = output_raw_len();

    if (idx >= line_count) {
        return;
    }
    if (lines[idx].len == 0U || lines[idx].offset >= raw_size) {
        return;
    }
    {
        short x = (short)(work_rect.g_x + pad_x +
                          (short)((unsigned int)lines[idx].indent *
                                  (unsigned int)cell_w));
        unsigned int max_chars = visible_cols > lines[idx].indent
            ? visible_cols - lines[idx].indent
            : 0U;
        size_t avail = raw_size - lines[idx].offset;
        size_t draw_len = lines[idx].len < avail ? lines[idx].len : avail;

        draw_text_clamped(x, y, raw + lines[idx].offset, draw_len, max_chars);
    }
}

static void draw_report_row(unsigned int row)
{
    unsigned int idx = report_top_line + row;
    short y = (short)(work_rect.g_y + pad_y + (short)(row * (unsigned int)cell_h));
    const char *text;

    if (idx >= report_line_count()) {
        return;
    }
    text = report_line_text(idx);
    if (text[0] == '\0') {
        return;
    }
    draw_text_clamped((short)(work_rect.g_x + pad_x), y,
                      text, strlen(text), visible_cols);
}

static void draw_status_bar_contents(void)
{
    if (!has_status_bar) {
        return;
    }
    fill_rect(work_rect.g_x, status_y, work_rect.g_w, 1, 1);
    fill_rect(work_rect.g_x, (short)(status_y + 1), work_rect.g_w,
              (short)(work_rect.g_y + work_rect.g_h - (status_y + 1)), 0);
    draw_text_clamped((short)(work_rect.g_x + pad_x), (short)(status_y + 2),
                      status_text, strlen(status_text), visible_cols);
}

static void paint_clipped_rect(const GRECT *clip)
{
    unsigned int row;

    set_vdi_clip(clip);
    fill_rect(clip->g_x, clip->g_y, clip->g_w, clip->g_h, 0);

    for (row = 0; row < log_rows; ++row) {
        short row_y = (short)(work_rect.g_y + pad_y +
                              (short)(row * (unsigned int)cell_h));

        if (row_y + cell_h <= clip->g_y || row_y >= clip->g_y + clip->g_h) {
            continue;
        }
        if (active_view == UI_VIEW_REPORT) {
            draw_report_row(row);
        } else {
            draw_log_row(row);
        }
    }

    if (has_status_bar && clip->g_y + clip->g_h > status_y) {
        draw_status_bar_contents();
    }
}

static void redraw_area(const GRECT *dirty)
{
    GRECT rect;
    int acquired_lock = 0;

    if (!gem_active || win_handle < 0) {
        return;
    }

    if (!screen_locked) {
        wind_update(BEG_UPDATE);
        graf_mouse(M_OFF, NULL);
        acquired_lock = 1;
    }

    wind_get(win_handle, WF_FIRSTXYWH,
             &rect.g_x, &rect.g_y, &rect.g_w, &rect.g_h);
    while (rect.g_w > 0 && rect.g_h > 0) {
        if (rc_intersect(dirty, &rect) && rc_intersect(&work_rect, &rect)) {
            paint_clipped_rect(&rect);
        }
        wind_get(win_handle, WF_NEXTXYWH,
                 &rect.g_x, &rect.g_y, &rect.g_w, &rect.g_h);
    }

    if (acquired_lock) {
        graf_mouse(M_ON, NULL);
        wind_update(END_UPDATE);
    }
}

static int window_fully_unobscured(void)
{
    GRECT first;
    GRECT next;

    wind_get(win_handle, WF_FIRSTXYWH,
             &first.g_x, &first.g_y, &first.g_w, &first.g_h);
    wind_get(win_handle, WF_NEXTXYWH,
             &next.g_x, &next.g_y, &next.g_w, &next.g_h);

    return first.g_x == work_rect.g_x &&
           first.g_y == work_rect.g_y &&
           first.g_w == work_rect.g_w &&
           first.g_h == work_rect.g_h &&
           next.g_w == 0 && next.g_h == 0;
}

static void fast_update_after_append(unsigned int old_count,
                                     unsigned int old_top)
{
    unsigned int delta_top = top_line - old_top;
    short log_top = (short)(work_rect.g_y + pad_y);
    short log_bottom = has_status_bar
        ? (short)(status_y - 1)
        : (short)(work_rect.g_y + work_rect.g_h - 1);

    if (!window_fully_unobscured()) {
        redraw_area(&work_rect);
        return;
    }

    set_vdi_clip(&work_rect);

    if (delta_top > 0U) {
        if (delta_top < log_rows) {
            MFDB screen_mfdb;
            short pxy[8];
            short shift_px = (short)(delta_top * (unsigned int)cell_h);
            short copy_h = (short)((log_rows - delta_top) * (unsigned int)cell_h);
            short clear_y = (short)(log_top + copy_h);
            unsigned int row;

            memset(&screen_mfdb, 0, sizeof(screen_mfdb));
            pxy[0] = work_rect.g_x;
            pxy[1] = (short)(log_top + shift_px);
            pxy[2] = (short)(work_rect.g_x + work_rect.g_w - 1);
            pxy[3] = (short)(log_top + shift_px + copy_h - 1);
            pxy[4] = work_rect.g_x;
            pxy[5] = log_top;
            pxy[6] = (short)(work_rect.g_x + work_rect.g_w - 1);
            pxy[7] = (short)(log_top + copy_h - 1);
            vro_cpyfm(vdi_handle, S_ONLY, pxy, &screen_mfdb, &screen_mfdb);

            fill_rect(work_rect.g_x, clear_y, work_rect.g_w,
                      (short)(log_bottom - clear_y + 1), 0);
            for (row = log_rows - delta_top; row < log_rows; ++row) {
                draw_log_row(row);
            }
        } else {
            redraw_area(&work_rect);
        }
    } else {
        unsigned int idx;

        for (idx = old_count; idx < line_count; ++idx) {
            if (idx >= top_line && idx < top_line + log_rows) {
                draw_log_row(idx - top_line);
            }
        }
    }
}

static void drain_startup_messages(void)
{
    short msg[8];
    short mx, my, mb, ks, kr, br;
    int i;

    for (i = 0; i < 8; ++i) {
        short events = evnt_multi(MU_MESAG | MU_TIMER,
                                  0, 0, 0,
                                  0, 0, 0, 0, 0,
                                  0, 0, 0, 0, 0,
                                  msg, 20UL,
                                  &mx, &my, &mb, &ks, &kr, &br);

        if ((events & MU_MESAG) == 0) {
            break;
        }
        if (msg[0] == WM_REDRAW && msg[3] == win_handle) {
            GRECT dirty;

            dirty.g_x = msg[4];
            dirty.g_y = msg[5];
            dirty.g_w = msg[6];
            dirty.g_h = msg[7];
            redraw_area(&dirty);
        }
    }
}

static void update_ready_status(void)
{
    const char *log_path = output_log_path();
    char buf[UI_STATUS_CAPACITY];

    if (has_report) {
        const char *view_label =
            active_view == UI_VIEW_REPORT ? "Report" : "Log";
        const char *other_label =
            active_view == UI_VIEW_REPORT ? "Log" : "Report";

        if (output_is_logging() && log_path != NULL) {
            snprintf(buf, sizeof(buf),
                     "%s | Tab: %s | Log: %s | Any key: exit",
                     view_label, other_label, log_path);
        } else if (saved_on_demand) {
            snprintf(buf, sizeof(buf),
                     "%s | Tab: %s | Saved %s | Any key: exit",
                     view_label, other_label, OUTPUT_DEFAULT_LOG_PATH);
        } else {
            snprintf(buf, sizeof(buf),
                     "%s | Tab: %s | S: save %s | Any key: exit",
                     view_label, other_label, OUTPUT_DEFAULT_LOG_PATH);
        }
        ui_set_status(buf);
        return;
    }

    if (output_is_logging() && log_path != NULL) {
        snprintf(buf, sizeof(buf),
                 "Up/Down: scroll | Log: %s | Any other key: exit",
                 log_path);
        ui_set_status(buf);
    } else if (saved_on_demand) {
        ui_set_status("Saved " OUTPUT_DEFAULT_LOG_PATH
                      " | Up/Down: scroll | Any other key: exit");
    } else {
        ui_set_status("Up/Down: scroll | S: save " OUTPUT_DEFAULT_LOG_PATH
                      " | Any other key: exit");
    }
}

int ui_init(void)
{
    short phys_handle;
    short work_in[11];
    short work_out[57];
    short char_w = 8;
    short char_h = 16;
    short box_w = 8;
    short box_h = 16;
    short attrib[10];
    short hor_out;
    short ver_out;
    int i;

    gem_active = 0;
    screen_locked = 0;
    ap_id = -1;
    vdi_handle = 0;
    win_handle = -1;
    line_count = 0;
    top_line = 0;
    active_view = UI_VIEW_LOG;
    has_report = 0;
    report_top_line = 0;
    saved_on_demand = 0;
    status_text[0] = '\0';

    ap_id = appl_init();
    if (ap_id < 0) {
        return 1;
    }

    wind_get(0, WF_WORKXYWH,
             &desk_rect.g_x, &desk_rect.g_y,
             &desk_rect.g_w, &desk_rect.g_h);

    phys_handle = graf_handle(&char_w, &char_h, &box_w, &box_h);
    work_in[0] = 1;
    for (i = 1; i < 10; ++i) {
        work_in[i] = 1;
    }
    work_in[10] = 2;
    vdi_handle = phys_handle;
    v_opnvwk(work_in, &vdi_handle, work_out);
    if (vdi_handle == 0) {
        appl_exit();
        ap_id = -1;
        return 1;
    }

    vswr_mode(vdi_handle, MD_REPLACE);
    vsf_interior(vdi_handle, FIS_SOLID);
    vsf_color(vdi_handle, 0);
    vst_color(vdi_handle, 1);
    vst_effects(vdi_handle, 0);
    vst_alignment(vdi_handle, TA_LEFT, TA_TOP, &hor_out, &ver_out);

    vqt_attributes(vdi_handle, attrib);
    cell_w = attrib[8] > 0 ? attrib[8] : (box_w > 0 ? box_w : 8);
    cell_h = attrib[9] > 0 ? attrib[9] : (box_h > 0 ? box_h : 16);
    pad_x = cell_w >= 4 ? (short)(cell_w / 2) : 2;
    pad_y = 2;

    win_handle = wind_create(0, desk_rect.g_x, desk_rect.g_y,
                             desk_rect.g_w, desk_rect.g_h);
    if (win_handle < 0) {
        v_clsvwk(vdi_handle);
        vdi_handle = 0;
        appl_exit();
        ap_id = -1;
        return 1;
    }

    wind_open(win_handle, desk_rect.g_x, desk_rect.g_y,
              desk_rect.g_w, desk_rect.g_h);
    wind_get(win_handle, WF_WORKXYWH,
             &work_rect.g_x, &work_rect.g_y,
             &work_rect.g_w, &work_rect.g_h);

    {
        short usable_w = (short)(work_rect.g_w - 2 * pad_x);
        short status_h = (short)(cell_h + 4);
        short usable_h = (short)(work_rect.g_h - 2 * pad_y);

        if (usable_w < cell_w) {
            usable_w = cell_w;
        }
        visible_cols = (unsigned int)(usable_w / cell_w);
        if (visible_cols > UI_MAX_COLS) {
            visible_cols = UI_MAX_COLS;
        }
        if (visible_cols < 20U) {
            visible_cols = 20U;
        }

        if (usable_h >= status_h + 2 * cell_h) {
            has_status_bar = 1;
            status_y = (short)(work_rect.g_y + work_rect.g_h - status_h);
            log_rows = (unsigned int)((status_y - (work_rect.g_y + pad_y)) /
                                      cell_h);
        } else {
            has_status_bar = 0;
            status_y = (short)(work_rect.g_y + work_rect.g_h);
            log_rows = (unsigned int)(usable_h / cell_h);
        }
        if (log_rows == 0U) {
            log_rows = 1U;
        }
    }

    gem_active = 1;
    ui_set_status("TOSter | Initializing...");
    drain_startup_messages();
    redraw_area(&work_rect);
    return 1;
}

void ui_shutdown(void)
{
    if (!gem_active) {
        return;
    }

    ui_end_run();

    if (win_handle >= 0) {
        wind_close(win_handle);
        wind_delete(win_handle);
        win_handle = -1;
    }
    if (vdi_handle != 0) {
        v_clsvwk(vdi_handle);
        vdi_handle = 0;
    }
    if (ap_id >= 0) {
        appl_exit();
        ap_id = -1;
    }
    gem_active = 0;
}

int ui_is_gem(void)
{
    return gem_active;
}

short ui_vdi_handle(void)
{
    return vdi_handle;
}

short ui_window_handle(void)
{
    return win_handle;
}

void ui_work_area(GRECT *out)
{
    if (out != NULL) {
        *out = work_rect;
    }
}

void ui_begin_run(void)
{
    if (!gem_active || screen_locked) {
        return;
    }
    wind_update(BEG_UPDATE);
    wind_update(BEG_MCTRL);
    graf_mouse(M_OFF, NULL);
    screen_locked = 1;
}

void ui_end_run(void)
{
    if (!gem_active || !screen_locked) {
        return;
    }
    graf_mouse(M_ON, NULL);
    graf_mouse(ARROW, NULL);
    wind_update(END_MCTRL);
    wind_update(END_UPDATE);
    screen_locked = 0;
}

void ui_set_status(const char *status)
{
    GRECT status_rect;

    if (status == NULL) {
        status_text[0] = '\0';
    } else {
        snprintf(status_text, sizeof(status_text), "%s", status);
    }

    if (!gem_active || !has_status_bar) {
        return;
    }
    status_rect.g_x = work_rect.g_x;
    status_rect.g_y = status_y;
    status_rect.g_w = work_rect.g_w;
    status_rect.g_h = (short)(work_rect.g_y + work_rect.g_h - status_y);
    redraw_area(&status_rect);
}

void ui_append_line(const char *text, size_t len, size_t raw_offset)
{
    unsigned int old_count = line_count;
    unsigned int old_top = top_line;
    size_t pos = 0;

    if (!gem_active) {
        console_write_line(text, len);
        return;
    }

    if (raw_offset >= output_raw_len()) {
        return;
    }

    if (len == 0U) {
        if (line_count < UI_MAX_LINES) {
            lines[line_count].offset = (uint16_t)raw_offset;
            lines[line_count].len = 0U;
            lines[line_count].indent = 0U;
            ++line_count;
        }
    } else {
        while (pos < len && line_count < UI_MAX_LINES) {
            unsigned int indent = (pos > 0U && visible_cols > 10U) ? 2U : 0U;
            unsigned int avail = visible_cols - indent;
            size_t remaining = len - pos;
            size_t chunk = remaining;
            size_t next_pos;

            if (remaining > avail) {
                size_t split = avail;
                size_t min_split = avail / 2U;

                while (split > min_split && text[pos + split] != ' ') {
                    --split;
                }
                if (split > min_split && text[pos + split] == ' ') {
                    chunk = split;
                    next_pos = pos + split + 1U;
                    while (next_pos < len && text[next_pos] == ' ') {
                        ++next_pos;
                    }
                } else {
                    chunk = avail;
                    next_pos = pos + chunk;
                }
            } else {
                next_pos = len;
            }

            lines[line_count].offset = (uint16_t)(raw_offset + pos);
            lines[line_count].len = (uint8_t)chunk;
            lines[line_count].indent = (uint8_t)indent;
            ++line_count;
            pos = next_pos;
        }
    }

    if (line_count > top_line + log_rows) {
        top_line = line_count - log_rows;
    }

    if (line_count != old_count && active_view == UI_VIEW_LOG) {
        if (screen_locked) {
            fast_update_after_append(old_count, old_top);
        } else {
            redraw_area(&work_rect);
        }
    }
}

void ui_show_report(const struct bench_report *report)
{
    if (report == NULL) {
        return;
    }
    report_build(report, visible_cols);
    has_report = 1;
    report_top_line = 0;

    if (!gem_active) {
        return;
    }
    active_view = UI_VIEW_REPORT;
    update_ready_status();
    redraw_area(&work_rect);
}

void ui_wait_for_exit(void)
{
    short msg[8];
    short mx, my, mb, ks, kr, br;

    if (!gem_active) {
        (void)Cnecin();
        return;
    }

    update_ready_status();

    for (;;) {
        short events = evnt_multi(MU_KEYBD | MU_MESAG,
                                  0, 0, 0,
                                  0, 0, 0, 0, 0,
                                  0, 0, 0, 0, 0,
                                  msg, 0UL,
                                  &mx, &my, &mb, &ks, &kr, &br);

        if ((events & MU_MESAG) != 0) {
            if (msg[0] == WM_REDRAW && msg[3] == win_handle) {
                GRECT dirty;

                dirty.g_x = msg[4];
                dirty.g_y = msg[5];
                dirty.g_w = msg[6];
                dirty.g_h = msg[7];
                redraw_area(&dirty);
            } else if (msg[0] == WM_TOPPED && msg[3] == win_handle) {
                wind_set(win_handle, WF_TOP, 0, 0, 0, 0);
            } else if (msg[0] == WM_CLOSED || msg[0] == AP_TERM) {
                break;
            }
        }

        if ((events & MU_KEYBD) != 0) {
            unsigned int scan = ((unsigned int)kr >> 8) & 0xffU;
            unsigned int ascii = (unsigned int)kr & 0xffU;
            unsigned int *cur_top = active_view == UI_VIEW_REPORT
                ? &report_top_line
                : &top_line;
            unsigned int cur_total = active_view == UI_VIEW_REPORT
                ? report_line_count()
                : line_count;

            if (scan == 0x48U) {
                if (*cur_top > 0U) {
                    --(*cur_top);
                    redraw_area(&work_rect);
                }
            } else if (scan == 0x50U) {
                if (*cur_top + log_rows < cur_total) {
                    ++(*cur_top);
                    redraw_area(&work_rect);
                }
            } else if (scan == 0x47U) {
                if (*cur_top != 0U) {
                    *cur_top = 0U;
                    redraw_area(&work_rect);
                }
            } else if (has_report && (ascii == 0x09U || scan == 0x0fU)) {
                /* Tab toggles between the summary Report and raw Log views. */
                active_view = active_view == UI_VIEW_REPORT
                    ? UI_VIEW_LOG
                    : UI_VIEW_REPORT;
                update_ready_status();
                redraw_area(&work_rect);
            } else if (has_report && (ascii == 'r' || ascii == 'R')) {
                if (active_view != UI_VIEW_REPORT) {
                    active_view = UI_VIEW_REPORT;
                    update_ready_status();
                    redraw_area(&work_rect);
                }
            } else if (has_report && (ascii == 'l' || ascii == 'L')) {
                if (active_view != UI_VIEW_LOG) {
                    active_view = UI_VIEW_LOG;
                    update_ready_status();
                    redraw_area(&work_rect);
                }
            } else if ((ascii == 's' || ascii == 'S') &&
                       !output_is_logging() && !saved_on_demand) {
                if (output_save_log(OUTPUT_DEFAULT_LOG_PATH)) {
                    saved_on_demand = 1;
                    update_ready_status();
                } else {
                    ui_set_status("Failed to save " OUTPUT_DEFAULT_LOG_PATH
                                  " | Any other key: exit");
                }
            } else {
                break;
            }
        }
    }
}
