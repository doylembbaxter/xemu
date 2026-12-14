/*
 * xemu QMP NV2A framebuffer screendump
 *
 * Copyright (C) 2026 xemu contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "qemu/atomic.h"
#include "qemu/thread.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-xemu.h"
#include "xemu-qmp-screendump.h"
#include "xui/xemu-hud.h"

#include <glib/gstdio.h>

#define XEMU_QMP_SCREENDUMP_TIMEOUT_MS 5000

typedef struct QmpScreendumpState {
    QemuMutex mutex;
    QemuCond cond;
    bool initialized;
    bool aborted;
    bool in_flight;
    bool pending;
    bool done;
    int max_width;
    int max_height;
    bool ok;
    uint8_t *png_data;
    size_t png_size;
    int out_width;
    int out_height;
    const char *err_msg;
} QmpScreendumpState;

static QmpScreendumpState g_sd;
static int g_sd_pending_flag;

void xemu_qmp_screendump_init(void)
{
    if (g_sd.initialized) {
        return;
    }
    qemu_mutex_init(&g_sd.mutex);
    qemu_cond_init(&g_sd.cond);
    g_sd.initialized = true;
    g_sd.aborted = false;
    g_sd.in_flight = false;
    g_sd.pending = false;
    g_sd.done = false;
    qatomic_set(&g_sd_pending_flag, 0);
}

void xemu_qmp_screendump_process(GLuint tex, bool flip)
{
    if (!g_sd.initialized || !qatomic_read(&g_sd_pending_flag)) {
        return;
    }

    int max_w = 0;
    int max_h = 0;

    qemu_mutex_lock(&g_sd.mutex);
    if (!g_sd.pending || g_sd.done) {
        qemu_mutex_unlock(&g_sd.mutex);
        return;
    }
    max_w = g_sd.max_width;
    max_h = g_sd.max_height;
    qemu_mutex_unlock(&g_sd.mutex);

    uint8_t *png_data = NULL;
    size_t png_size = 0;
    int out_w = 0;
    int out_h = 0;
    bool ok = xemu_render_framebuffer_to_png(tex, flip, max_w, max_h,
                                             &png_data, &png_size,
                                             &out_w, &out_h);

    qemu_mutex_lock(&g_sd.mutex);
    if (g_sd.pending && !g_sd.done) {
        g_sd.ok = ok;
        g_sd.png_data = png_data;
        g_sd.png_size = png_size;
        g_sd.out_width = out_w;
        g_sd.out_height = out_h;
        g_sd.err_msg = ok ? NULL : "Failed to capture NV2A framebuffer (no active surface)";
        g_sd.pending = false;
        g_sd.done = true;
        qatomic_set(&g_sd_pending_flag, 0);
        qemu_cond_broadcast(&g_sd.cond);
    } else if (png_data) {
        g_free(png_data);
    }
    qemu_mutex_unlock(&g_sd.mutex);
}

void xemu_qmp_screendump_abort_pending(void)
{
    if (!g_sd.initialized) {
        return;
    }
    qemu_mutex_lock(&g_sd.mutex);
    g_sd.aborted = true;
    if (g_sd.pending && !g_sd.done) {
        g_sd.ok = false;
        g_sd.err_msg = "Display loop is shutting down";
        g_sd.pending = false;
        g_sd.done = true;
        qatomic_set(&g_sd_pending_flag, 0);
    }
    qemu_cond_broadcast(&g_sd.cond);
    qemu_mutex_unlock(&g_sd.mutex);
}

XemuScreendumpResult *qmp_xemu_screendump(const char *filename,
                                          const char *format,
                                          bool has_width, int64_t width,
                                          bool has_height, int64_t height,
                                          Error **errp)
{
    if (!filename || filename[0] == '\0') {
        error_setg(errp, "filename must not be empty");
        return NULL;
    }
    if (format && g_ascii_strcasecmp(format, "png") != 0) {
        error_setg(errp, "unsupported screendump format '%s' (only 'png' is supported)", format);
        return NULL;
    }
    if ((has_width && width < 0) || (has_height && height < 0)) {
        error_setg(errp, "width and height must be non-negative");
        return NULL;
    }
    if (!g_sd.initialized) {
        error_setg(errp, "xemu display screendump is not initialized");
        return NULL;
    }

    qemu_mutex_lock(&g_sd.mutex);
    if (g_sd.aborted) {
        qemu_mutex_unlock(&g_sd.mutex);
        error_setg(errp, "xemu display is shutting down");
        return NULL;
    }
    if (g_sd.in_flight) {
        qemu_mutex_unlock(&g_sd.mutex);
        error_setg(errp, "another xemu-screendump request is already in flight");
        return NULL;
    }

    g_sd.in_flight = true;
    g_sd.pending = true;
    g_sd.done = false;
    g_sd.ok = false;
    g_sd.png_data = NULL;
    g_sd.png_size = 0;
    g_sd.out_width = 0;
    g_sd.out_height = 0;
    g_sd.err_msg = NULL;
    g_sd.max_width = has_width ? (int)width : 0;
    g_sd.max_height = has_height ? (int)height : 0;
    qatomic_set(&g_sd_pending_flag, 1);

    /*
     * Release QEMU main-loop lock + BQL before waiting on the UI/GL thread
     * so poll_events() / xemu_hud_update() can never deadlock against QMP.
     */
    xemu_main_loop_unlock();

    int64_t deadline_ms = qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + XEMU_QMP_SCREENDUMP_TIMEOUT_MS;
    bool timed_out = false;
    while (!g_sd.done && !g_sd.aborted) {
        int64_t rem = deadline_ms - qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
        if (rem <= 0) {
            timed_out = true;
            break;
        }
        qemu_cond_timedwait(&g_sd.cond, &g_sd.mutex, (int)rem);
    }

    bool ok = !timed_out && g_sd.done && g_sd.ok;
    uint8_t *png_data = g_sd.png_data;
    size_t png_size = g_sd.png_size;
    int out_w = g_sd.out_width;
    int out_h = g_sd.out_height;
    const char *err_msg = timed_out
        ? "Timed out waiting for NV2A display frame"
        : (g_sd.err_msg ? g_sd.err_msg : "Failed to encode PNG screendump");

    g_sd.png_data = NULL;
    g_sd.png_size = 0;
    g_sd.pending = false;
    g_sd.done = false;
    g_sd.in_flight = false;
    qatomic_set(&g_sd_pending_flag, 0);
    qemu_mutex_unlock(&g_sd.mutex);

    xemu_main_loop_lock();

    if (!ok || !png_data || png_size == 0) {
        g_free(png_data);
        error_setg(errp, "%s", err_msg);
        return NULL;
    }

    g_autofree char *tmp_path = g_strdup_printf("%s.tmp.%d", filename, (int)getpid());
    FILE *fp = qemu_fopen(tmp_path, "wb");
    if (!fp) {
        g_free(png_data);
        error_setg_errno(errp, errno, "Failed to open '%s' for writing", tmp_path);
        return NULL;
    }

    bool write_ok = (fwrite(png_data, 1, png_size, fp) == png_size) && (fflush(fp) == 0);
    int close_rc = fclose(fp);
    g_free(png_data);

    if (!write_ok || close_rc != 0) {
        g_unlink(tmp_path);
        error_setg(errp, "Failed to write screendump PNG to '%s'", filename);
        return NULL;
    }

    if (g_rename(tmp_path, filename) != 0) {
        int saved_errno = errno;
        g_unlink(tmp_path);
        error_setg_errno(errp, saved_errno, "Failed to rename '%s' to '%s'", tmp_path, filename);
        return NULL;
    }

    XemuScreendumpResult *res = g_new0(XemuScreendumpResult, 1);
    res->filename = g_strdup(filename);
    res->width = out_w;
    res->height = out_h;
    res->bytes = (int64_t)png_size;
    return res;
}
