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
 
#ifndef __VIOARR_SCREEN_H__
#define __VIOARR_SCREEN_H__

#if defined(VIOARR_SCREEN_EGL)
// The index of a display output
typedef unsigned int video_output_t;
#elif defined(__linux__)
typedef struct GLFWmonitor video_output_t;
#endif

#include "wm_screen_service.h"
#include "vioarr_region.h"
#include "vioarr_surface.h"

typedef struct vioarr_screen vioarr_screen_t;
typedef struct vioarr_renderer vioarr_renderer_t;

vioarr_screen_t*   vioarr_screen_create(video_output_t*);
void               vioarr_screen_set_scale(vioarr_screen_t*, int);
void               vioarr_screen_set_transform(vioarr_screen_t*, enum wm_transform);
vioarr_region_t*   vioarr_screen_region(vioarr_screen_t*);
int                vioarr_screen_scale(vioarr_screen_t*);
enum wm_transform  vioarr_screen_transform(vioarr_screen_t*);
vioarr_renderer_t* vioarr_screen_renderer(vioarr_screen_t*);
int                vioarr_screen_publish_modes(vioarr_screen_t*, int);

/**
 * Returns 0 if the screen can not show frames any more. The GLFW screen can not after its
 * window was closed, and the EGL screen after its window was lost.
 */
int                vioarr_screen_valid(vioarr_screen_t*);

// Each screen file implements all of this for its own kind of GL context and window. The
// functions from here on must be called on the thread that created the screen.

/**
 * Frees the screen with its renderer, its window and its GL context. The screen may be NULL.
 */
void vioarr_screen_destroy(vioarr_screen_t*);

/**
 * Makes the GL context of the screen current on the calling thread. This must be done before
 * the renderer is created. Returns -1 on failure.
 */
int  vioarr_screen_make_current(vioarr_screen_t*);

/**
 * Reads the size of the framebuffer in pixels. It can differ from the screen region, which
 * is in screen units.
 */
void vioarr_screen_framebuffer_size(vioarr_screen_t*, int* widthOut, int* heightOut);

/**
 * What happened to a frame that was given to the screen.
 */
enum vioarr_show_result {
    VIOARR_SHOW_OK,
    VIOARR_SHOW_FAILED, // the frame was not shown, but a later one can be
    VIOARR_SHOW_LOST    // the screen can not show frames any more
};

/**
 * Puts the frame that was drawn last on the screen. The call waits for the display, so no lock
 * may be held. The reason for a failure is logged, but not again for the same reason in a row.
 */
enum vioarr_show_result vioarr_screen_show(vioarr_screen_t*);

/**
 * Returns how often the display shows a picture, in millihertz. 60 Hz is 60000. The result is
 * never 0.
 */
unsigned int vioarr_screen_refresh_rate(vioarr_screen_t*);

#endif //!__VIOARR_SCREEN_H__
