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

#include "vioarr_display_vali.h"
#include "../vioarr_utils.h"
#include "ctt_display_service_client.h"
#include "sys_device_service_client.h"
#include <errno.h>
#include <gracht/link/vali.h>
#include <os/convert/grants.h>
#include <os/handle.h>
#include <os/services/lookup.h>
#include <os/usched/cond.h>
#include <os/usched/mutex.h>
#include <os/usched/usched.h>
#include <stdlib.h>
#include <time.h>

// The connection of the runtime. The C library exports it, but no header of the SDK has it.
extern gracht_client_t* GetGrachtClient(void);

// Version 1 of the display contract can read the modes.
#define DISPLAY_VERSION 1U

// The flags of a session that can only read. Such a session needs no capability.
#define DISPLAY_READ_ONLY 0U

// The display contract has one output, and its index is 0.
#define FIRST_OUTPUT 0U

// Bit 0 of the flags of a mode: the monitor prefers it.
#define MODE_FLAG_PREFERRED 1U

// How long the service may take for an answer. It handles one call at a time, and a mode
// switch before this call can hold it for some seconds.
#define ANSWER_LIMIT_MS 10000U

// How long the search waits, first for the device manager and then for the display driver.
#define DEVICE_MANAGER_LIMIT_MS 10000U
#define SEARCH_LIMIT_US         10000000U

enum vioarr_session_state {
    SESSION_CLOSED,
    SESSION_OPEN // the reference and the handle are valid
};

typedef struct vioarr_display {
    uuid_t                       device;
    uuid_t                       driver;
    enum vioarr_session_state    state;
    struct ctt_displaysessionref reference;
    OSHandle_t                   handle; // the service ends the session when it is released
    vioarr_display_mode_t*       modes;
    int                          mode_count;
} vioarr_display_t;

enum vioarr_search_state {
    SEARCH_IDLE,
    SEARCH_WAITING,
    SEARCH_FOUND
};

/**
 * The search for the display driver. The device manager answers with an event, which the job of
 * the message loop handles, so the lock guards the members.
 */
static struct vioarr_search {
    struct usched_mtx        lock;
    struct usched_cnd        changed;
    enum vioarr_search_state state;
    uuid_t                   device;
    uuid_t                   driver;
} g_search = {
    .lock    = MUTEX_INIT(USCHED_MUTEX_PLAIN),
    .changed = COND_INIT
};

static void __on_protocol_device(gracht_client_t* client, void* context, const uuid_t deviceId,
    const uuid_t driverId, const uint16_t protocolId)
{
    (void)client;
    (void)context;

    // A driver can be reported twice, as the answer and as the news of a new driver. The first
    // one is used.
    usched_mtx_lock(&g_search.lock);
    if (g_search.state == SEARCH_WAITING && protocolId == SERVICE_CTT_DISPLAY_ID) {
        g_search.device = deviceId;
        g_search.driver = driverId;
        g_search.state  = SEARCH_FOUND;
        usched_cnd_notify_all(&g_search.changed);
    }
    usched_mtx_unlock(&g_search.lock);
}

/**
 * A monitor was plugged in or out, or the list of modes is another one. The window keeps its
 * mode, so there is nothing to do yet but to log it.
 *
 * This runs in the job of the message loop. It must not wait, and must not take a lock that is
 * held while a frame is drawn or shown. Making the window again for a new list will start here:
 * the handler will tell the draw job, which reads the list and makes the window.
 *
 * It will also wake the draw job so that a lost window is noticed. EGL tells about it only when a
 * frame is shown. Until then a server that nobody asks for a frame does not notice it, and goes on
 * without a window.
 */
static void __on_output_changed(gracht_client_t* client, void* context, const uint32_t output,
    const enum ctt_displayoutputstate state)
{
    (void)client;
    (void)context;
    vioarr_utils_notice(VISTR("[vioarr_display] output %u changed, its state is %i"), output, (int)state);
}

static const struct sys_device_client_events g_deviceEvents = {
    .protocol_device = __on_protocol_device
};

static const struct ctt_display_client_events g_displayEvents = {
    .output_changed = __on_output_changed
};

/**
 * Waits for the answer of a call. The send may have failed already, which sent tells.
 * Returns 0 if the answer can be read. A call without an answer is dropped, so that a late one
 * finds no receiver.
 */
static int __await_answer(struct vali_link_message* message, int sent, const char* call)
{
    if (sent) {
        vioarr_utils_warning(VISTR("[vioarr_display] sending %s failed, code %i"), call, errno);
        return -1;
    }

    // the wait also ends without an error for a call that the service could not answer
    if (gracht_client_await_timeout(GetGrachtClient(), &message->base, GRACHT_AWAIT_ASYNC, ANSWER_LIMIT_MS) ||
        gracht_client_get_status(GetGrachtClient(), &message->base) != GRACHT_MESSAGE_COMPLETED) {
        vioarr_utils_warning(VISTR("[vioarr_display] %s got no answer, code %i"), call, errno);
        if (gracht_client_abandon(GetGrachtClient(), &message->base) && errno != ENOENT) {
            vioarr_utils_error(VISTR("[vioarr_display] failed to drop %s, code %i"), call, errno);
        }
        return -1;
    }
    return 0;
}

/**
 * Checks an answer that was read. Its values are only valid if this returns 0.
 */
static int __check_answer(int read, oserr_t status, const char* call)
{
    if (read) {
        vioarr_utils_warning(VISTR("[vioarr_display] the answer of %s can not be read, code %i"), call, errno);
        return -1;
    }
    if (status != OS_EOK) {
        vioarr_utils_warning(VISTR("[vioarr_display] %s was refused, status %u"), call, status);
        return -1;
    }
    return 0;
}

/**
 * Waits until the event handler has found the driver. Returns -1 if it did not in time.
 */
static int __wait_for_driver(vioarr_display_t* display)
{
    struct timespec until;
    int             found;

    if (usched_deadline_after_us(SEARCH_LIMIT_US, &until)) {
        vioarr_utils_warning(VISTR("[vioarr_display] failed to read the clock, code %i"), errno);
        return -1;
    }

    usched_mtx_lock(&g_search.lock);
    while (g_search.state == SEARCH_WAITING) {
        if (usched_cnd_timedwait(&g_search.changed, &g_search.lock, &until)) {
            break;
        }
    }
    found = g_search.state == SEARCH_FOUND;
    if (found) {
        display->device = g_search.device;
        display->driver = g_search.driver;
    }
    usched_mtx_unlock(&g_search.lock);

    if (!found) {
        vioarr_utils_warning(VISTR("[vioarr_display] no display driver was found"));
        return -1;
    }
    return 0;
}

static void __set_search_state(enum vioarr_search_state state)
{
    usched_mtx_lock(&g_search.lock);
    g_search.state = state;
    usched_mtx_unlock(&g_search.lock);
}

/**
 * Asks the device manager for the display driver. The subscription comes first, as the device
 * manager can only send events to a client it knows, and a driver can come up in between.
 */
static int __ask_for_driver(vioarr_display_t* display)
{
    struct vali_link_message subscribe = VALI_MSG_INIT_HANDLE(OSServiceGetDevice());
    struct vali_link_message ask       = VALI_MSG_INIT_HANDLE(OSServiceGetDevice());

    if (sys_device_subscribe(GetGrachtClient(), &subscribe.base)) {
        vioarr_utils_warning(VISTR("[vioarr_display] subscribing to the device manager failed, code %i"), errno);
        return -1;
    }
    if (sys_device_get_devices_by_protocol(GetGrachtClient(), &ask.base, SERVICE_CTT_DISPLAY_ID)) {
        vioarr_utils_warning(VISTR("[vioarr_display] asking for the display driver failed, code %i"), errno);
        return -1;
    }
    return __wait_for_driver(display);
}

/**
 * Finds the display driver. The events of the device manager are only received during the
 * search.
 */
static int __find_driver(vioarr_display_t* display)
{
    struct vali_link_message unsubscribe;
    oserr_t                  oserr;
    int                      status;

    oserr = OSServiceWaitForDevice(DEVICE_MANAGER_LIMIT_MS);
    if (oserr != OS_EOK) {
        vioarr_utils_warning(VISTR("[vioarr_display] the device manager was not found, status %u"), oserr);
        return -1;
    }

    if (sys_device_client_register(GetGrachtClient(), &g_deviceEvents)) {
        vioarr_utils_warning(VISTR("[vioarr_display] registering the device events failed, code %i"), errno);
        return -1;
    }

    __set_search_state(SEARCH_WAITING);
    status = __ask_for_driver(display);
    __set_search_state(SEARCH_IDLE);

    unsubscribe = (struct vali_link_message)VALI_MSG_INIT_HANDLE(OSServiceGetDevice());
    if (sys_device_unsubscribe(GetGrachtClient(), &unsubscribe.base)) {
        vioarr_utils_error(VISTR("[vioarr_display] unsubscribing from the device manager failed, code %i"), errno);
    }
    sys_device_client_unregister(GetGrachtClient());
    return status;
}

/**
 * Tells the service to end the session. A failure is no reason to stop, as the release of the
 * handle ends the session as well.
 */
static void __send_close(vioarr_display_t* display)
{
    struct vali_link_message message = VALI_MSG_INIT_HANDLE(display->driver);
    oserr_t                  status  = OS_EUNKNOWN;
    int                      result;

    result = ctt_display_close(GetGrachtClient(), &message.base, &display->reference);
    if (__await_answer(&message, result, "close")) {
        return;
    }
    result = ctt_display_close_result(GetGrachtClient(), &message.base, &status);
    (void)__check_answer(result, status, "close");
}

/**
 * Takes the handle of the session from its token. The service ends the session when this
 * process ends, because the kernel then releases the handle.
 */
static int __import_handle(vioarr_display_t* display, const struct sys_grant_token* wireToken)
{
    GrantToken_t token;
    oserr_t      status;

    status = __FromSysGrantToken(wireToken, &token);
    if (status != OS_EOK) {
        vioarr_utils_warning(VISTR("[vioarr_display] the token of the session is invalid, status %u"), status);
        return -1;
    }
    status = OSHandleImport(&token, &display->handle);
    if (status != OS_EOK) {
        vioarr_utils_warning(VISTR("[vioarr_display] the handle of the session was refused, status %u"), status);
        return -1;
    }
    return 0;
}

static int __open_session(vioarr_display_t* display)
{
    struct vali_link_message message = VALI_MSG_INIT_HANDLE(display->driver);
    struct sys_grant_token   token   = { 0 };
    oserr_t                  status  = OS_EUNKNOWN;
    int                      result;

    result = ctt_display_open(GetGrachtClient(), &message.base, display->device, DISPLAY_VERSION, DISPLAY_READ_ONLY);
    if (__await_answer(&message, result, "open")) {
        return -1;
    }
    result = ctt_display_open_result(GetGrachtClient(), &message.base, &status, &display->reference, &token);
    if (__check_answer(result, status, "open")) {
        return -1;
    }

    // without its handle the session would stay when the server crashes
    if (__import_handle(display, &token)) {
        __send_close(display);
        return -1;
    }
    display->state = SESSION_OPEN;
    return 0;
}

static int __read_mode(vioarr_display_t* display, uint32_t index, vioarr_display_mode_t* modeOut)
{
    struct vali_link_message message = VALI_MSG_INIT_HANDLE(display->driver);
    struct ctt_displaymode   mode    = { 0 };
    oserr_t                  status  = OS_EUNKNOWN;
    int                      result;

    result = ctt_display_get_mode(GetGrachtClient(), &message.base, &display->reference, FIRST_OUTPUT, index);
    if (__await_answer(&message, result, "get_mode")) {
        return -1;
    }
    result = ctt_display_get_mode_result(GetGrachtClient(), &message.base, &status, &mode);
    if (__check_answer(result, status, "get_mode")) {
        return -1;
    }

    modeOut->width        = (int)mode.Width;
    modeOut->height       = (int)mode.Height;
    modeOut->refresh_rate = mode.RefreshRate;
    modeOut->preferred    = (mode.Flags & MODE_FLAG_PREFERRED) != 0;
    return 0;
}

static int __read_mode_count(vioarr_display_t* display, uint32_t* countOut)
{
    struct vali_link_message     message = VALI_MSG_INIT_HANDLE(display->driver);
    struct ctt_displayoutputinfo info    = { 0 };
    oserr_t                      status  = OS_EUNKNOWN;
    int                          result;

    result = ctt_display_get_output(GetGrachtClient(), &message.base, &display->reference, FIRST_OUTPUT);
    if (__await_answer(&message, result, "get_output")) {
        return -1;
    }
    result = ctt_display_get_output_result(GetGrachtClient(), &message.base, &status, &info);
    if (__check_answer(result, status, "get_output")) {
        return -1;
    }
    *countOut = info.ModeCount;
    return 0;
}

static int __read_modes(vioarr_display_t* display)
{
    uint32_t count = 0;
    uint32_t i;

    if (__read_mode_count(display, &count)) {
        return -1;
    }
    if (count == 0) {
        vioarr_utils_warning(VISTR("[vioarr_display] the output has no modes"));
        return -1;
    }

    display->modes = calloc(count, sizeof(vioarr_display_mode_t));
    if (!display->modes) {
        vioarr_utils_warning(VISTR("[vioarr_display] no memory for %u modes"), count);
        return -1;
    }

    for (i = 0; i < count; i++) {
        if (__read_mode(display, i, &display->modes[i])) {
            return -1;
        }
        display->mode_count++;
    }
    return 0;
}

/**
 * Lets the service send its events. It can only send them to a client it knows from a
 * subscription.
 */
static int __subscribe(vioarr_display_t* display)
{
    struct vali_link_message message = VALI_MSG_INIT_HANDLE(display->driver);

    if (ctt_display_client_register(GetGrachtClient(), &g_displayEvents)) {
        vioarr_utils_warning(VISTR("[vioarr_display] registering the display events failed, code %i"), errno);
        return -1;
    }
    if (ctt_display_subscribe(GetGrachtClient(), &message.base)) {
        vioarr_utils_warning(VISTR("[vioarr_display] subscribing to the display failed, code %i"), errno);
        ctt_display_client_unregister(GetGrachtClient());
        return -1;
    }
    return 0;
}

static void __unsubscribe(vioarr_display_t* display)
{
    struct vali_link_message message = VALI_MSG_INIT_HANDLE(display->driver);

    if (ctt_display_unsubscribe(GetGrachtClient(), &message.base)) {
        vioarr_utils_error(VISTR("[vioarr_display] unsubscribing from the display failed, code %i"), errno);
    }
    ctt_display_client_unregister(GetGrachtClient());
}

vioarr_display_t* vioarr_display_open(void)
{
    vioarr_display_t* display;

    display = calloc(1, sizeof(vioarr_display_t));
    if (!display) {
        vioarr_utils_warning(VISTR("[vioarr_display_open] out of memory"));
        return NULL;
    }
    display->state = SESSION_CLOSED;

    if (__find_driver(display) || __subscribe(display)) {
        free(display);
        return NULL;
    }
    if (__open_session(display) || __read_modes(display)) {
        vioarr_display_close(display);
        return NULL;
    }
    return display;
}

void vioarr_display_close(vioarr_display_t* display)
{
    oserr_t status;

    if (!display) {
        return;
    }

    if (display->state == SESSION_OPEN) {
        __send_close(display);
        status = OSHandleRelease(&display->handle);
        if (status != OS_EOK) {
            vioarr_utils_error(VISTR("[vioarr_display_close] releasing the session failed, status %u"), status);
        }
    }
    __unsubscribe(display);

    free(display->modes);
    free(display);
}

int vioarr_display_mode_count(vioarr_display_t* display)
{
    if (!display) {
        return 0;
    }
    return display->mode_count;
}

const vioarr_display_mode_t* vioarr_display_mode(vioarr_display_t* display, int index)
{
    if (!display || index < 0 || index >= display->mode_count) {
        return NULL;
    }
    return &display->modes[index];
}

const vioarr_display_mode_t* vioarr_display_find_mode(vioarr_display_t* display, int width, int height)
{
    const vioarr_display_mode_t* first = NULL;
    int                          i;

    for (i = 0; i < vioarr_display_mode_count(display); i++) {
        const vioarr_display_mode_t* mode = &display->modes[i];
        if (mode->width != width || mode->height != height) {
            continue;
        }
        if (mode->preferred) {
            return mode;
        }
        if (!first) {
            first = mode;
        }
    }
    return first;
}
