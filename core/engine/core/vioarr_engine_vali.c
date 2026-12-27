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

#include "../vioarr_engine.h"
#include "../vioarr_manager.h"
#include "../vioarr_renderer.h"
#include "../vioarr_screen.h"
#include "../vioarr_utils.h"
#include <errno.h>
#include <os/usched/cond.h>
#include <os/usched/job.h>
#include <os/usched/mutex.h>
#include <os/usched/usched.h>
#include <time.h>

// The display contract has one output, and its index is 0.
#define FIRST_OUTPUT 0

// The stack of the draw job. The shader compiler of Mesa is written for the 8 MiB of a Linux
// program's main thread, which is more than a job gets by default.
#define DRAW_JOB_STACK_BYTES (8U * 1024U * 1024U)

// How many frames in a row can fail to show before the screen counts as lost.
#define SHOW_FAILURE_LIMIT 10

// The refresh rate is in millihertz, so a refresh takes this many microseconds divided by it.
#define MICROSECONDS_IN_1000_SECONDS 1000000000U

enum vioarr_engine_state {
    ENGINE_IDLE,     // not started yet
    ENGINE_STARTING, // the draw job creates the screen
    ENGINE_RUNNING,  // the draw job draws when a frame is asked for
    ENGINE_STOPPING, // the draw job must end
    ENGINE_ENDED     // the draw job has freed everything, and result is valid
};

/**
 * The state lock guards every member, and state_changed is signalled when the state changes, a
 * frame is asked for or a frame was shown. The lock is never held while a frame is drawn or
 * shown.
 *
 * Only the draw job creates, uses, frees and names the screen, so it reads that member without
 * the lock. Other jobs use the screen only to hand it a surface (vioarr_engine_queue_cleanup),
 * and only while the lock is held and the member is not NULL.
 */
static struct vioarr_engine {
    struct usched_mtx         state_lock;
    struct usched_cnd         state_changed;
    enum vioarr_engine_state  state;
    enum vioarr_engine_result result;
    uuid_t                    draw_job;
    int                       redraw_requested;
    unsigned int              request_count; // the requests so far
    unsigned int              taken_count;   // the requests that the current frame answers
    unsigned int              served_count;  // the requests that a shown frame has answered
    unsigned int              frame_count;

    // The place and size of the screen. Other jobs ask for them, and may not use the screen.
    int x, y, width, height;

    vioarr_screen_t* screen;
} g_engine = {
    .state_lock    = MUTEX_INIT(USCHED_MUTEX_PLAIN),
    .state_changed = COND_INIT,
    .draw_job      = UUID_INVALID
};

/**
 * Every wait of the engine happens here. It waits until state_changed is signalled or the
 * time is reached, with no limit if until is NULL. The state lock must be held. Returns 0 if
 * it was signalled.
 */
static int __wait_for_change(const struct timespec* until)
{
    return usched_cnd_timedwait(&g_engine.state_changed, &g_engine.state_lock, until);
}

/**
 * Changes the state. The state lock must be held.
 */
static void __set_state(enum vioarr_engine_state state)
{
    g_engine.state = state;
    usched_cnd_notify_all(&g_engine.state_changed);
}

/**
 * Asks for a frame. The state lock must be held.
 */
static void __request_redraw(void)
{
    g_engine.redraw_requested = 1;
    g_engine.request_count++;
    usched_cnd_notify_all(&g_engine.state_changed);
}

/**
 * Waits until a frame is asked for, and takes the request. It is taken before the frame is
 * drawn, so a request that comes during the frame is kept for the next one.
 * Returns 0 if the engine must stop.
 */
static int __take_redraw_request(void)
{
    int running;

    usched_mtx_lock(&g_engine.state_lock);
    while (g_engine.state == ENGINE_RUNNING && !g_engine.redraw_requested) {
        (void)__wait_for_change(NULL);
    }
    running = g_engine.state == ENGINE_RUNNING;
    g_engine.redraw_requested = 0;
    g_engine.taken_count      = g_engine.request_count;
    usched_mtx_unlock(&g_engine.state_lock);
    return running;
}

static int __is_running(void)
{
    int running;

    usched_mtx_lock(&g_engine.state_lock);
    running = g_engine.state == ENGINE_RUNNING;
    usched_mtx_unlock(&g_engine.state_lock);
    return running;
}

/**
 * Waits for the length of one refresh, or until the engine must stop.
 */
static void __pause_for_refresh(void)
{
    uint64_t        microseconds;
    struct timespec until;

    microseconds = MICROSECONDS_IN_1000_SECONDS / vioarr_screen_refresh_rate(g_engine.screen);
    if (usched_deadline_after_us(microseconds, &until)) {
        vioarr_utils_error(VISTR("[vioarr_engine] failed to read the clock, code %i"), errno);
        return;
    }

    // a request for a frame signals the condition as well, and must not end the pause
    usched_mtx_lock(&g_engine.state_lock);
    while (g_engine.state == ENGINE_RUNNING && __wait_for_change(&until) == 0) { }
    usched_mtx_unlock(&g_engine.state_lock);
}

/**
 * Draws one frame and shows it. The show waits for the display, so it comes after the renderer
 * has let go of its locks. Other jobs can change the surfaces in that time.
 */
static enum vioarr_show_result __draw_frame(void)
{
    enum vioarr_show_result result;

    vioarr_renderer_render(vioarr_screen_renderer(g_engine.screen));
    result = vioarr_screen_show(g_engine.screen);
    if (result == VIOARR_SHOW_OK) {
        usched_mtx_lock(&g_engine.state_lock);
        g_engine.frame_count++;
        g_engine.served_count = g_engine.taken_count;
        usched_cnd_notify_all(&g_engine.state_changed);
        usched_mtx_unlock(&g_engine.state_lock);
    }
    return result;
}

/**
 * Draws a frame until it is shown. A frame that fails to show is drawn again after a pause.
 * Every call starts to count the failures at zero, so only failures in a row count.
 * Returns VIOARR_SHOW_LOST if the screen is of no more use, and VIOARR_SHOW_FAILED if the
 * engine was stopped before the frame was shown.
 */
static enum vioarr_show_result __draw_until_shown(void)
{
    enum vioarr_show_result result;
    int                     failures = 0;

    while ((result = __draw_frame()) == VIOARR_SHOW_FAILED) {
        failures++;
        if (failures == 1) {
            vioarr_utils_error(VISTR("[vioarr_engine] a frame was not shown, trying again"));
        }
        if (failures == SHOW_FAILURE_LIMIT) {
            vioarr_utils_error(VISTR("[vioarr_engine] %i frames in a row were not shown"), failures);
            return VIOARR_SHOW_LOST;
        }

        __pause_for_refresh();
        if (!__is_running()) {
            return VIOARR_SHOW_FAILED;
        }
    }
    return result;
}

/**
 * Draws a frame each time one is asked for. Showing a frame waits for the display, which sets
 * the pace. Returns the reason why the engine ends.
 */
static enum vioarr_engine_result __draw_frames(void)
{
    while (__take_redraw_request()) {
        if (__draw_until_shown() == VIOARR_SHOW_LOST) {
            vioarr_utils_error(VISTR("[vioarr_engine] the screen is lost"));
            return VIOARR_ENGINE_SCREEN_LOST;
        }
    }
    return VIOARR_ENGINE_STOPPED;
}

/**
 * Creates the screen and lets the engine run. Returns -1 if there is no screen.
 */
static int __start_screen(void)
{
    video_output_t   output = FIRST_OUTPUT;
    vioarr_screen_t* screen;
    vioarr_region_t* region;

    screen = vioarr_screen_create(&output);
    if (!screen) {
        vioarr_utils_error(VISTR("[vioarr_engine] failed to create the screen"));
        return -1;
    }
    region = vioarr_screen_region(screen);

    usched_mtx_lock(&g_engine.state_lock);
    g_engine.screen = screen;
    g_engine.x      = vioarr_region_x(region);
    g_engine.y      = vioarr_region_y(region);
    g_engine.width  = vioarr_region_width(region);
    g_engine.height = vioarr_region_height(region);

    // the engine may have been stopped while the screen was created
    if (g_engine.state == ENGINE_STARTING) {
        __set_state(ENGINE_RUNNING);
    }
    usched_mtx_unlock(&g_engine.state_lock);
    return 0;
}

/**
 * Frees the screen. The member is cleared first, so that no surface is handed to a renderer that
 * is about to be freed.
 */
static void __end_screen(void)
{
    vioarr_screen_t* screen = g_engine.screen;

    usched_mtx_lock(&g_engine.state_lock);
    g_engine.screen = NULL;
    usched_mtx_unlock(&g_engine.state_lock);

    vioarr_screen_destroy(screen);
}

/**
 * The draw job. The GL context is current on this job for its whole life, so everything that
 * calls GL happens here, from the creation of the screen to its end.
 */
static void __draw_job(void* argument, void* cancellationToken)
{
    enum vioarr_engine_result result = VIOARR_ENGINE_START_FAILED;

    (void)argument;
    (void)cancellationToken;

    if (!__start_screen()) {
        result = __draw_frames();
        __end_screen();
    }

    usched_mtx_lock(&g_engine.state_lock);
    g_engine.result = result;
    __set_state(ENGINE_ENDED);
    vioarr_utils_notice(VISTR("[vioarr_engine] ended after %u frames for %u requests"),
        g_engine.frame_count, g_engine.request_count);
    usched_mtx_unlock(&g_engine.state_lock);
}

int vioarr_engine_initialize(void)
{
    struct usched_job_parameters parameters;
    int                          running;

    usched_job_parameters_init(&parameters);
    parameters.stack_size = DRAW_JOB_STACK_BYTES;

    usched_mtx_lock(&g_engine.state_lock);
    if (g_engine.state != ENGINE_IDLE) {
        usched_mtx_unlock(&g_engine.state_lock);
        vioarr_utils_error(VISTR("[vioarr_engine_initialize] the engine was started before"));
        return -1;
    }

    vioarr_manager_initialize();

    // the first frame is drawn without being asked for, so that the screen shows the server
    __request_redraw();

    __set_state(ENGINE_STARTING);
    g_engine.draw_job = usched_job_queue3(__draw_job, NULL, &parameters);
    if (g_engine.draw_job == UUID_INVALID) {
        vioarr_utils_error(VISTR("[vioarr_engine_initialize] failed to queue the draw job"));
        g_engine.result = VIOARR_ENGINE_START_FAILED;
        __set_state(ENGINE_ENDED);
    }

    while (g_engine.state == ENGINE_STARTING) {
        (void)__wait_for_change(NULL);
    }
    running = g_engine.state == ENGINE_RUNNING;
    usched_mtx_unlock(&g_engine.state_lock);
    return running ? 0 : -1;
}

enum vioarr_engine_result vioarr_engine_stop(void)
{
    enum vioarr_engine_result result;
    uuid_t                    drawJob;

    usched_mtx_lock(&g_engine.state_lock);
    if (g_engine.state == ENGINE_IDLE) {
        usched_mtx_unlock(&g_engine.state_lock);
        return VIOARR_ENGINE_STOPPED;
    }

    if (g_engine.state != ENGINE_ENDED) {
        __set_state(ENGINE_STOPPING);
    }
    while (g_engine.state != ENGINE_ENDED) {
        (void)__wait_for_change(NULL);
    }
    result = g_engine.result;

    // only one caller can join the job
    drawJob = g_engine.draw_job;
    g_engine.draw_job = UUID_INVALID;
    usched_mtx_unlock(&g_engine.state_lock);

    if (drawJob != UUID_INVALID && usched_job_join(drawJob, NULL)) {
        vioarr_utils_error(VISTR("[vioarr_engine_stop] failed to join the draw job, code %i"), errno);
    }
    return result;
}

enum vioarr_engine_result vioarr_engine_wait(void)
{
    enum vioarr_engine_result result;

    usched_mtx_lock(&g_engine.state_lock);
    while (g_engine.state != ENGINE_ENDED && g_engine.state != ENGINE_IDLE) {
        (void)__wait_for_change(NULL);
    }
    result = g_engine.result;
    usched_mtx_unlock(&g_engine.state_lock);
    return result;
}

void vioarr_engine_request_redraw(void)
{
    usched_mtx_lock(&g_engine.state_lock);
    __request_redraw();
    usched_mtx_unlock(&g_engine.state_lock);
}

int vioarr_engine_sync(void)
{
    unsigned int request;
    int          served;

    usched_mtx_lock(&g_engine.state_lock);
    __request_redraw();
    request = g_engine.request_count;

    // the counters can wrap around, so their distance is compared
    while (g_engine.state == ENGINE_RUNNING && (int)(g_engine.served_count - request) < 0) {
        (void)__wait_for_change(NULL);
    }
    served = (int)(g_engine.served_count - request) >= 0;
    usched_mtx_unlock(&g_engine.state_lock);
    return served ? 0 : -1;
}

int vioarr_engine_queue_cleanup(vioarr_surface_t* surface)
{
    int status = -1;

    // the lock keeps the draw job from freeing the renderer in between
    usched_mtx_lock(&g_engine.state_lock);
    if (g_engine.screen) {
        vioarr_renderer_queue_cleanup(vioarr_screen_renderer(g_engine.screen), surface);
        __request_redraw();
        status = 0;
    }
    usched_mtx_unlock(&g_engine.state_lock);
    return status;
}

unsigned int vioarr_engine_frame_count(void)
{
    unsigned int count;

    usched_mtx_lock(&g_engine.state_lock);
    count = g_engine.frame_count;
    usched_mtx_unlock(&g_engine.state_lock);
    return count;
}

/**
 * Reads a member with the place or the size of the screen.
 */
static int __read_extent(const int* member)
{
    int value;

    usched_mtx_lock(&g_engine.state_lock);
    value = *member;
    usched_mtx_unlock(&g_engine.state_lock);
    return value;
}

int vioarr_engine_x_minimum(void)
{
    return __read_extent(&g_engine.x);
}

int vioarr_engine_x_maximum(void)
{
    return __read_extent(&g_engine.width);
}

int vioarr_engine_y_minimum(void)
{
    return __read_extent(&g_engine.y);
}

int vioarr_engine_y_maximum(void)
{
    return __read_extent(&g_engine.height);
}
