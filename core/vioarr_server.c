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

enum vioarr_server_state {
    SERVER_IDLE,
    SERVER_STARTED, // the start was tried, so there may be something to stop
    SERVER_STOPPED
};

// Only the job that starts and stops the server uses the state.
static enum vioarr_server_state  g_state  = SERVER_IDLE;
static enum vioarr_engine_result g_result = VIOARR_ENGINE_STOPPED;
static gracht_server_t*          g_server = NULL;

gracht_server_t* vioarr_get_server_handle(void)
{
    return g_server;
}

int vioarr_server_start(gracht_server_t* server)
{
    if (g_state != SERVER_IDLE) {
        vioarr_utils_error(VISTR("[vioarr_server_start] the server was started before"));
        return -1;
    }

    // the engine tells clients about the screen, so the gracht server is set before it starts
    g_server = server;
    g_state  = SERVER_STARTED;
    if (vioarr_engine_initialize()) {
        vioarr_utils_error(VISTR("[vioarr_server_start] the engine did not start"));
        return -1;
    }
    return 0;
}

enum vioarr_engine_result vioarr_server_wait(void)
{
    return vioarr_engine_wait();
}

enum vioarr_engine_result vioarr_server_stop(void)
{
    if (g_state == SERVER_STARTED) {
        g_result = vioarr_engine_stop();
        g_state  = SERVER_STOPPED;
    }
    return g_result;
}
