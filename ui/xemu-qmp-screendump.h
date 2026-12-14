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

#ifndef XEMU_QMP_SCREENDUMP_H
#define XEMU_QMP_SCREENDUMP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <epoxy/gl.h>

#ifdef __cplusplus
extern "C" {
#endif

void xemu_qmp_screendump_init(void);
void xemu_qmp_screendump_process(GLuint tex, bool flip);
void xemu_qmp_screendump_abort_pending(void);

bool xemu_render_framebuffer_to_png(GLuint tex, bool flip,
                                    int max_width, int max_height,
                                    uint8_t **out_data, size_t *out_size,
                                    int *out_width, int *out_height);

#ifdef __cplusplus
}
#endif

#endif
