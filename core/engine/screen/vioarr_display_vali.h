/* MollenOS
 *
 * Copyright 2020, Philip Meulengracht
 *
 * This program is free software : you can redistribute it and / or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation ? , either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.If not, see <http://www.gnu.org/licenses/>.
 *
 *
 * Vioarr - Vali Compositor
 * - Implements the default system compositor for Vali. It utilizies the gracht library
 *   for communication between compositor clients and the server. The server renders
 *   using Mesa3D with either the soft-renderer or llvmpipe render for improved performance.
 */

#ifndef __VIOARR_DISPLAY_VALI_H__
#define __VIOARR_DISPLAY_VALI_H__

/**
 * A session of the display service that can only read. EGL has a session of its own, which
 * controls the output, but EGL tells neither the refresh rate nor the modes.
 *
 * The session uses the connection of the runtime, whose messages are read by the job of the
 * message loop. So the calls below wait for that job, and it must never call them itself.
 */
typedef struct vioarr_display vioarr_display_t;

typedef struct vioarr_display_mode {
    int          width;
    int          height;
    unsigned int refresh_rate; // in millihertz, and 0 if the display does not tell it
    int          preferred;    // the monitor prefers this mode
} vioarr_display_mode_t;

/**
 * Finds the display driver, opens the session and reads the modes of the first output. Every
 * wait has a time limit. Returns NULL if one of the steps fails. Nothing is left open then, and
 * one warning names the step.
 *
 * Only one session can be open at a time, as the events of the runtime's connection have one
 * receiver.
 */
vioarr_display_t* vioarr_display_open(void);

/**
 * Closes the session and frees the list of modes. A failure is logged, and the session ends all
 * the same, as its handle is released. The session may be NULL.
 */
void vioarr_display_close(vioarr_display_t*);

int                          vioarr_display_mode_count(vioarr_display_t*);
const vioarr_display_mode_t* vioarr_display_mode(vioarr_display_t*, int index);

/**
 * Finds the mode of a window. The EGL platform gives a window the mode that the monitor
 * prefers, so this is the preferred mode of the given size, or else the first one of that size.
 * Returns NULL if no mode has the size.
 */
const vioarr_display_mode_t* vioarr_display_find_mode(vioarr_display_t*, int width, int height);

#endif //!__VIOARR_DISPLAY_VALI_H__
