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

// Include standard headers
#include <stdio.h>
#include <stdlib.h>

// The engine calls no GL, so GLFW must not include a GL header
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "../vioarr_manager.h"
#include "../vioarr_engine.h"
#include "../vioarr_renderer.h"
#include "../vioarr_screen.h"
#include "../vioarr_utils.h"
#include <stdatomic.h>
#include <time.h>

struct startup_sync_context {
    mtx_t lock;
    cnd_t signal;
    int   ready;
};

struct render_sync_context {
    atomic_uint update;
    clock_t last_update;
};

static int vioarr_engine_setup_screens(void);
static int vioarr_engine_update(void*);

static vioarr_screen_t*            primary_screen;
static thrd_t                      screen_thread;
static struct startup_sync_context startup_context;
static struct render_sync_context  render_sync;

int vioarr_engine_initialize(void)
{
    int status;

    // initialize systems
    vioarr_manager_initialize();
    
    // initialize the startup context that synchronizes
    // the startup sequence. 
    mtx_init(&startup_context.lock, mtx_plain);
    cnd_init(&startup_context.signal);
    startup_context.ready = 0;

    // initialize the rendering sync context that controls
    // how often we render
    atomic_init(&render_sync.update, 0);
    render_sync.last_update = 0;

    // create the renderer thread and allow it to initialize before ending engine init
    vioarr_utils_trace(VISTR("[vioarr] [initialize] creating renderer thread"));
    status = thrd_create(&screen_thread, vioarr_engine_update, NULL);
    if (status != thrd_success) {
        return status;
    }

    // wait for startup sequence to finish
    mtx_lock(&startup_context.lock);
    while (!startup_context.ready) {
        cnd_wait(&startup_context.signal, &startup_context.lock);
    }
    mtx_unlock(&startup_context.lock);
    return 0;
}

void vioarr_engine_request_redraw(void)
{
    atomic_store_explicit(&render_sync.update, 1, memory_order_relaxed);
}

int vioarr_engine_queue_cleanup(vioarr_surface_t* surface)
{
    // the screen is never freed here
    vioarr_renderer_queue_cleanup(vioarr_screen_renderer(primary_screen), surface);
    vioarr_engine_request_redraw();
    return 0;
}

int vioarr_engine_x_minimum(void)
{
    return vioarr_region_x(vioarr_screen_region(primary_screen));
}

int vioarr_engine_x_maximum(void)
{
    return vioarr_region_width(vioarr_screen_region(primary_screen));
}

int vioarr_engine_y_minimum(void)
{
    return vioarr_region_y(vioarr_screen_region(primary_screen));
}

int vioarr_engine_y_maximum(void)
{
    return vioarr_region_height(vioarr_screen_region(primary_screen));
}

static int vioarr_engine_setup_screens(void)
{
    // glfwGetMonitors
    struct GLFWmonitor* primary;
    
    vioarr_utils_trace(VISTR("vioarr_engine_setup_screens quering screen information"));
    primary = glfwGetPrimaryMonitor();
    if (!primary) {
        vioarr_utils_error(VISTR("vioarr_engine_setup_screens failed to get primary monitor information"));
        return -1;
    }
    
    vioarr_utils_trace(VISTR("[vioarr] [initialize] creating primary screen object"));
    // Create the primary screen object. In the future we will support
    // multiple displays and also listen for screen hotplugs
    primary_screen = vioarr_screen_create(primary);
    if (!primary_screen) {
        vioarr_utils_error(VISTR("[vioarr] [initialize] failed to create primary screen object"));
        return -1;
    }
    return 0;
}

static void signal_init_thread(void)
{
    mtx_lock(&startup_context.lock);
    startup_context.ready = 1;
    mtx_unlock(&startup_context.lock);

    cnd_signal(&startup_context.signal);
}

static int vioarr_engine_update(void* context)
{
    int status;

    (void)context;

    // Initialise GLFW
    if (!glfwInit()) {
        vioarr_utils_error(VISTR("Failed to initialize GLFW\n"));
        signal_init_thread();
        return -1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif

    vioarr_utils_trace(VISTR("vioarr_engine_update initializing screens"));
    status = vioarr_engine_setup_screens();
    if (status) {
        vioarr_utils_error(VISTR("vioarr_engine_update failed to initialize screens, code %i"), status);
        signal_init_thread();
        return status;
    }
    
    vioarr_utils_trace(VISTR("vioarr_engine_update started"));
    signal_init_thread();
    
    double renderInterval = 1.0 / 120.0;
    double nextFrameTimeout = renderInterval;
    unsigned int shouldRender = 0;
    while (vioarr_screen_valid(primary_screen)) {
        // time to next frame
        glfwWaitEventsTimeout(nextFrameTimeout);
        shouldRender = atomic_exchange(&render_sync.update, 0);
        if (!shouldRender) {
            continue;
        }
        render_sync.last_update = clock();
        vioarr_renderer_render(vioarr_screen_renderer(primary_screen));
        (void)vioarr_screen_show(primary_screen);
    }
    return 0;
}
