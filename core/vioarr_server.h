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

#ifndef __VIOARR_SERVER_H__
#define __VIOARR_SERVER_H__

#include "engine/vioarr_engine.h"
#include <gracht/server.h>

/**
 * The server on Vali, without its entry point. An entry file starts it, waits, and stops it.
 *
 * All three functions wait for the draw job. So they must be called by a job of the entry, and
 * never by the job of the message loop, which would stop the messages for that time. The start
 * and the stop must be called by the same job.
 */

/**
 * Starts the server. The gracht server is the one of the runtime, and must stay valid until the
 * server was stopped. No protocol is registered on it yet, so no client can reach the server.
 *
 * Returns 0 when the screen is black and surfaces can be created. Returns -1 on a failure,
 * which is logged. vioarr_server_stop must be called in both cases.
 */
int vioarr_server_start(gracht_server_t* server);

/**
 * Waits until the server has ended by itself, which it does when the screen is lost, and returns
 * the reason. The surfaces, buffers and pools are still valid afterwards, and vioarr_engine.h
 * says what may be done with them. A server that was stopped has ended as well.
 */
enum vioarr_engine_result vioarr_server_wait(void);

/**
 * Stops the server and gives the output back, so that the log returns to the screen. The caller
 * must have destroyed its surfaces before. Returns why the server ended, which is
 * VIOARR_ENGINE_STOPPED if this call ended it. A second call returns the same.
 *
 * Nothing of the engine may be used afterwards, except vioarr_engine_frame_count. The server can
 * not be started again. The gracht server is still valid.
 */
enum vioarr_engine_result vioarr_server_stop(void);

#endif //!__VIOARR_SERVER_H__
