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

#include "../vioarr_gl.h"
#include "../vioarr_objects.h"
#include "../vioarr_region.h"
#include "../vioarr_renderer.h"
#include "../vioarr_screen.h"
#include "../vioarr_utils.h"
#include "vioarr_display_vali.h"
#include "wm_screen_service_server.h"
#include <EGL/egl.h>
#include <stdlib.h>

/**
 * The screen on Vali. It is a window of the EGL platform vali, which covers a whole output of
 * the display. Mesa draws with the GPU or with the CPU, and this file can not tell which.
 *
 * The platform shows a black picture when the window is created. After that a swap waits until
 * the frame before it is on the screen, so the display sets the pace.
 */

// How often eglInitialize is tried while no driver answers. The server can start before the
// drivers during boot. One try already waits some seconds for them.
#define INITIALIZE_TRIES 8

// The refresh rate in millihertz that is used when the display does not tell it.
#define DEFAULT_REFRESH_RATE 60000U

enum vioarr_display_state {
    DISPLAY_CLOSED, // eglTerminate is not needed
    DISPLAY_OPEN
};

enum vioarr_window_state {
    WINDOW_WORKS,
    WINDOW_LOST // every later swap would fail
};

typedef struct vioarr_screen {
    uint32_t                  id;
    EGLDisplay                display;
    enum vioarr_display_state display_state;
    EGLConfig                 config;
    EGLContext                context;
    EGLSurface                window;
    enum vioarr_window_state  window_state;
    EGLint                    swap_error; // of the last swap, to log a reason only once
    vioarr_display_t*         session;    // NULL if the display could not be asked
    unsigned int              refresh_rate;
    vioarr_region_t*          dimensions;
    vioarr_renderer_t*        renderer;
} vioarr_screen_t;

static void __log_egl_error(const char* call)
{
    vioarr_utils_error(VISTR("[vioarr_screen] %s failed, egl error 0x%x"), call, (unsigned int)eglGetError());
}

static int __open_display(vioarr_screen_t* screen)
{
    int i;

    screen->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (screen->display == EGL_NO_DISPLAY) {
        __log_egl_error("eglGetDisplay");
        return -1;
    }

    for (i = 1; i <= INITIALIZE_TRIES; i++) {
        EGLint error;

        if (eglInitialize(screen->display, NULL, NULL)) {
            screen->display_state = DISPLAY_OPEN;
            return 0;
        }

        error = eglGetError();
        vioarr_utils_error(VISTR("[vioarr_screen] eglInitialize failed on try %i, egl error 0x%x"),
            i, (unsigned int)error);
        if (error != EGL_NOT_INITIALIZED) {
            break;
        }
    }
    return -1;
}

static int __create_context(vioarr_screen_t* screen)
{
    static const EGLint configAttributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_NONE
    };
    static const EGLint contextAttributes[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    EGLint count = 0;

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        __log_egl_error("eglBindAPI");
        return -1;
    }

    if (!eglChooseConfig(screen->display, configAttributes, &screen->config, 1, &count)) {
        __log_egl_error("eglChooseConfig");
        return -1;
    }
    if (count == 0) {
        vioarr_utils_error(VISTR("[vioarr_screen] egl has no configuration for a window with OpenGL ES 3.0"));
        return -1;
    }

    screen->context = eglCreateContext(screen->display, screen->config, EGL_NO_CONTEXT, contextAttributes);
    if (screen->context == EGL_NO_CONTEXT) {
        __log_egl_error("eglCreateContext");
        return -1;
    }
    return 0;
}

/**
 * Creates the window of an output. The window has the size of the mode that the monitor
 * prefers, and keeps it.
 */
static int __create_window(vioarr_screen_t* screen, video_output_t output)
{
    int width  = 0;
    int height = 0;

    // the native window of the platform is the index of the output plus one
    screen->window = eglCreateWindowSurface(screen->display, screen->config,
        (EGLNativeWindowType)((uintptr_t)output + 1), NULL);
    if (screen->window == EGL_NO_SURFACE) {
        __log_egl_error("eglCreateWindowSurface");
        return -1;
    }

    vioarr_screen_framebuffer_size(screen, &width, &height);
    if (width <= 0 || height <= 0) {
        vioarr_utils_error(VISTR("[vioarr_screen] the window has no size"));
        return -1;
    }

    screen->dimensions = vioarr_region_create();
    if (!screen->dimensions) {
        vioarr_utils_error(VISTR("[vioarr_screen] out of memory"));
        return -1;
    }
    vioarr_region_add(screen->dimensions, 0, 0, width, height);
    return 0;
}

/**
 * Creates the renderer. It calls GL, so the context is made current first.
 */
static int __create_renderer(vioarr_screen_t* screen)
{
    if (vioarr_screen_make_current(screen)) {
        return -1;
    }

    screen->renderer = vioarr_renderer_create(screen, vioarr_region_width(screen->dimensions),
        vioarr_region_height(screen->dimensions));
    if (!screen->renderer) {
        vioarr_utils_error(VISTR("[vioarr_screen] failed to create the renderer"));
        return -1;
    }
    return 0;
}

/**
 * Asks the display for the refresh rate of the window. EGL does not tell it. The session stays
 * open, as it also tells when the output changes. The screen works without an answer, so a
 * failure only costs the real rate.
 */
static void __read_refresh_rate(vioarr_screen_t* screen)
{
    const vioarr_display_mode_t* mode;

    screen->session = vioarr_display_open();
    if (!screen->session) {
        // the reason was logged
        return;
    }

    mode = vioarr_display_find_mode(screen->session, vioarr_region_width(screen->dimensions),
        vioarr_region_height(screen->dimensions));
    if (!mode || mode->refresh_rate == 0) {
        vioarr_utils_warning(VISTR("[vioarr_screen] the display tells no refresh rate for the window"));
        return;
    }
    screen->refresh_rate = mode->refresh_rate;
}

vioarr_screen_t* vioarr_screen_create(video_output_t* video)
{
    const GLubyte*   drawnBy;
    vioarr_screen_t* screen;

    screen = calloc(1, sizeof(vioarr_screen_t));
    if (!screen) {
        vioarr_utils_error(VISTR("[vioarr_screen_create] out of memory"));
        return NULL;
    }
    screen->display       = EGL_NO_DISPLAY;
    screen->display_state = DISPLAY_CLOSED;
    screen->context       = EGL_NO_CONTEXT;
    screen->window        = EGL_NO_SURFACE;
    screen->window_state  = WINDOW_WORKS;
    screen->swap_error    = EGL_SUCCESS;
    screen->refresh_rate  = DEFAULT_REFRESH_RATE;

    if (__open_display(screen) || __create_context(screen) ||
        __create_window(screen, *video) || __create_renderer(screen)) {
        vioarr_screen_destroy(screen);
        return NULL;
    }

    __read_refresh_rate(screen);

    // clients are told about the screen, so this comes when it is complete
    screen->id = vioarr_objects_create_server_object(screen, WM_OBJECT_TYPE_SCREEN);
    if (!screen->id) {
        vioarr_utils_error(VISTR("[vioarr_screen_create] failed to register the screen"));
        vioarr_screen_destroy(screen);
        return NULL;
    }

    // GL gives no text after an error
    drawnBy = glGetString(GL_RENDERER);
    vioarr_utils_notice(VISTR("[vioarr_screen] %i x %i at %u mHz, drawn by %s"),
        vioarr_region_width(screen->dimensions), vioarr_region_height(screen->dimensions),
        screen->refresh_rate, drawnBy ? (const char*)drawnBy : "an unknown renderer");
    return screen;
}

/**
 * Each part is freed before the part it was made with: the GL objects of the renderer need the
 * context, the window needs the display, and closing the display gives the output back. The
 * session that only reads comes last, so that waiting for it does not hold the output.
 * A failure is logged, and the rest is freed all the same.
 */
void vioarr_screen_destroy(vioarr_screen_t* screen)
{
    if (!screen) {
        return;
    }

    if (screen->id) {
        vioarr_objects_remove_object(-1, screen->id);
    }
    vioarr_renderer_destroy(screen->renderer);

    if (screen->display_state == DISPLAY_OPEN) {
        // a window that is current would stay until it is released
        if (!eglMakeCurrent(screen->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT)) {
            __log_egl_error("eglMakeCurrent without a context");
        }
        if (screen->window != EGL_NO_SURFACE && !eglDestroySurface(screen->display, screen->window)) {
            __log_egl_error("eglDestroySurface");
        }
        if (screen->context != EGL_NO_CONTEXT && !eglDestroyContext(screen->display, screen->context)) {
            __log_egl_error("eglDestroyContext");
        }
        if (!eglTerminate(screen->display)) {
            __log_egl_error("eglTerminate");
        }
    }
    vioarr_display_close(screen->session);

    free(screen->dimensions);
    free(screen);
}

void vioarr_screen_set_scale(vioarr_screen_t* screen, int scale)
{
    if (!screen) {
        return;
    }
    vioarr_renderer_set_scale(screen->renderer, scale);
}

void vioarr_screen_set_transform(vioarr_screen_t* screen, enum wm_transform transform)
{
    if (!screen) {
        return;
    }

    vioarr_utils_trace(VISTR("[vioarr_screen_set_transform] FIXME: STUB FUNCTION"));
    (void)transform;
}

vioarr_region_t* vioarr_screen_region(vioarr_screen_t* screen)
{
    if (!screen) {
        return NULL;
    }
    return screen->dimensions;
}

int vioarr_screen_scale(vioarr_screen_t* screen)
{
    if (!screen) {
        return 1;
    }
    return vioarr_renderer_scale(screen->renderer);
}

enum wm_transform vioarr_screen_transform(vioarr_screen_t* screen)
{
    (void)screen;
    return WM_TRANSFORM_NO_TRANSFORM; // TODO
}

vioarr_renderer_t* vioarr_screen_renderer(vioarr_screen_t* screen)
{
    if (!screen) {
        return NULL;
    }
    return screen->renderer;
}

/**
 * Sends one mode to a client. The protocol wants the rate in hertz.
 */
static int __publish_mode(vioarr_screen_t* screen, int client, unsigned int attributes, int width, int height,
    unsigned int refreshRate)
{
    return wm_screen_event_mode_single(vioarr_get_server_handle(), client, screen->id,
        (enum wm_mode_attributes)attributes, width, height, (int)(refreshRate / 1000U));
}

int vioarr_screen_publish_modes(vioarr_screen_t* screen, int client)
{
    const vioarr_display_mode_t* current;
    int                          i;

    if (!screen) {
        return -1;
    }

    // without a list only the mode of the window is known
    current = vioarr_display_find_mode(screen->session, vioarr_region_width(screen->dimensions),
        vioarr_region_height(screen->dimensions));
    if (!current) {
        return __publish_mode(screen, client, WM_MODE_ATTRIBUTES_CURRENT | WM_MODE_ATTRIBUTES_PREFERRED,
            vioarr_region_width(screen->dimensions), vioarr_region_height(screen->dimensions), screen->refresh_rate);
    }

    for (i = 0; i < vioarr_display_mode_count(screen->session); i++) {
        const vioarr_display_mode_t* mode       = vioarr_display_mode(screen->session, i);
        unsigned int                 attributes = 0;
        unsigned int                 rate       = mode->refresh_rate;

        if (mode == current) {
            attributes |= WM_MODE_ATTRIBUTES_CURRENT;
            rate        = screen->refresh_rate;
        }
        if (mode->preferred) {
            attributes |= WM_MODE_ATTRIBUTES_PREFERRED;
        }
        if (__publish_mode(screen, client, attributes, mode->width, mode->height, rate)) {
            return -1;
        }
    }
    return 0;
}

int vioarr_screen_valid(vioarr_screen_t* screen)
{
    return screen != NULL && screen->window_state == WINDOW_WORKS;
}

int vioarr_screen_make_current(vioarr_screen_t* screen)
{
    if (!screen) {
        return -1;
    }

    if (!eglMakeCurrent(screen->display, screen->window, screen->window, screen->context)) {
        __log_egl_error("eglMakeCurrent");
        return -1;
    }
    return 0;
}

void vioarr_screen_framebuffer_size(vioarr_screen_t* screen, int* widthOut, int* heightOut)
{
    EGLint width  = 0;
    EGLint height = 0;

    if (!eglQuerySurface(screen->display, screen->window, EGL_WIDTH, &width) ||
        !eglQuerySurface(screen->display, screen->window, EGL_HEIGHT, &height)) {
        __log_egl_error("eglQuerySurface");
    }
    *widthOut  = width;
    *heightOut = height;
}

enum vioarr_show_result vioarr_screen_show(vioarr_screen_t* screen)
{
    EGLint error;

    if (screen->window_state == WINDOW_LOST) {
        return VIOARR_SHOW_LOST;
    }

    if (eglSwapBuffers(screen->display, screen->window)) {
        screen->swap_error = EGL_SUCCESS;
        return VIOARR_SHOW_OK;
    }

    // frames that fail one after the other often have the same reason
    error = eglGetError();
    if (error != screen->swap_error) {
        vioarr_utils_error(VISTR("[vioarr_screen] eglSwapBuffers failed, egl error 0x%x"), (unsigned int)error);
        screen->swap_error = error;
    }

    // the platform refuses every later swap of a lost window with the same error
    if (error == EGL_BAD_NATIVE_WINDOW) {
        screen->window_state = WINDOW_LOST;
        return VIOARR_SHOW_LOST;
    }
    return VIOARR_SHOW_FAILED;
}

unsigned int vioarr_screen_refresh_rate(vioarr_screen_t* screen)
{
    return screen->refresh_rate;
}
