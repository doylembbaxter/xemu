/*
 * xemu QMP virtual XID gamepad commands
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
#include "qapi/error.h"
#include "qapi/qapi-commands-xemu-input.h"
#include "xemu-input.h"

static uint8_t clamp_u8(int64_t v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return (uint8_t)v;
}

static int16_t clamp_i16(int64_t v)
{
    if (v < -32768) {
        return -32768;
    }
    if (v > 32767) {
        return 32767;
    }
    return (int16_t)v;
}

void qmp_xemu_input_set_state(bool has_port, int64_t port,
                              bool has_buttons, int64_t buttons,
                              XemuGamepadAnalog *analog,
                              XemuGamepadAxes *axes,
                              bool has_duration_ms, int64_t duration_ms,
                              Error **errp)
{
    int64_t p = has_port ? port : 1;
    if (p < 1 || p > 4) {
        error_setg(errp, "port must be in range 1..4 (got %" PRId64 ")", p);
        return;
    }
    if (has_duration_ms && duration_ms < 0) {
        error_setg(errp, "duration-ms must be non-negative");
        return;
    }

    XemuQmpPadState pad;
    memset(&pad, 0, sizeof(pad));
    pad.active = true;
    pad.buttons = has_buttons ? (uint16_t)(buttons & 0xFFFF) : 0;

    if (analog) {
        if (analog->has_a) pad.analog[0] = clamp_u8(analog->a);
        if (analog->has_b) pad.analog[1] = clamp_u8(analog->b);
        if (analog->has_x) pad.analog[2] = clamp_u8(analog->x);
        if (analog->has_y) pad.analog[3] = clamp_u8(analog->y);
        if (analog->has_black) pad.analog[4] = clamp_u8(analog->black);
        if (analog->has_white) pad.analog[5] = clamp_u8(analog->white);
        if (analog->has_l) pad.analog[6] = clamp_u8(analog->l);
        if (analog->has_r) pad.analog[7] = clamp_u8(analog->r);
    }

    if (axes) {
        if (axes->has_lx) pad.axes[0] = clamp_i16(axes->lx);
        if (axes->has_ly) pad.axes[1] = clamp_i16(axes->ly);
        if (axes->has_rx) pad.axes[2] = clamp_i16(axes->rx);
        if (axes->has_ry) pad.axes[3] = clamp_i16(axes->ry);
    }

    xemu_input_qmp_set_state((int)(p - 1), &pad,
                             has_duration_ms ? duration_ms : 0);
}

void qmp_xemu_input_reset(bool has_port, int64_t port, Error **errp)
{
    if (has_port) {
        if (port < 1 || port > 4) {
            error_setg(errp, "port must be in range 1..4 (got %" PRId64 ")", port);
            return;
        }
        xemu_input_qmp_reset((int)(port - 1));
    } else {
        xemu_input_qmp_reset(-1);
    }
}

XemuGamepadPortStatusList *qmp_xemu_query_input(Error **errp)
{
    XemuGamepadPortStatusList *head = NULL;
    XemuGamepadPortStatusList **tail = &head;

    for (int i = 0; i < 4; i++) {
        ControllerState *con = xemu_input_get_bound(i);
        XemuQmpPadState qmp_pad;
        memset(&qmp_pad, 0, sizeof(qmp_pad));
        bool qmp_active = xemu_input_qmp_get_state(i, &qmp_pad);

        XemuGamepadPortStatus *st = g_new0(XemuGamepadPortStatus, 1);
        st->port = i + 1;
        st->bound = (con != NULL);
        st->driver = g_strdup(bound_drivers[i] ? bound_drivers[i] : "");
        st->device_name = g_strdup((con && con->name) ? con->name : "");
        st->qmp_active = qmp_active;
        st->buttons = qmp_active ? (int64_t)qmp_pad.buttons : 0;

        QAPI_LIST_APPEND(tail, st);
    }

    return head;
}
