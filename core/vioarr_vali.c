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

#include "vioarr_server.h"
#include "engine/vioarr_utils.h"
#include <ddk/service.h>
#include <os/usched/job.h>
#include <stdlib.h>

/**
 * The entry of the server on Vali, where it is a service. The runtime has the message loop and
 * calls ServiceInitialize, which must return soon. So the server runs in a job of its own.
 */

static const char* __describe(enum vioarr_engine_result result)
{
    switch (result) {
        case VIOARR_ENGINE_STOPPED:      return "it was stopped";
        case VIOARR_ENGINE_SCREEN_LOST:  return "the screen is lost";
        case VIOARR_ENGINE_START_FAILED: return "it did not start";
        default:                         return "the reason is not known";
    }
}

/**
 * Runs the server until it ends by itself, and then ends the process. Nothing asks the server to
 * stop, so its end is always a failure. The system starts a service only once, so the log stays
 * on the screen afterwards.
 */
static void __server_job(void* argument, void* cancellationToken)
{
    enum vioarr_engine_result result;

    (void)cancellationToken;

    if (!vioarr_server_start(argument)) {
        (void)vioarr_server_wait();
    }

    result = vioarr_server_stop();
    vioarr_utils_error(VISTR("[vioarr] the server ends after %u frames: %s"),
        vioarr_engine_frame_count(), __describe(result));
    exit(EXIT_FAILURE);
}

void ServiceInitialize(struct ServiceStartupOptions* startupOptions)
{
    // the options are gone when this returns, but the gracht server is not
    if (usched_job_queue(__server_job, startupOptions->Server) == UUID_INVALID) {
        vioarr_utils_error(VISTR("[vioarr] the server ends: its job could not be queued"));
        exit(EXIT_FAILURE);
    }
}
