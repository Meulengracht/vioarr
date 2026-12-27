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

#include <errno.h>
#include <gracht/server.h>
#include <gracht/client.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <gracht/link/socket.h>
#include <windows.h>
static const char* g_ipAddress = "127.0.0.1";
static uint16_t    g_portNo    = 55555;
#else
#include <gracht/link/socket.h>
#include <sys/epoll.h>
#include <sys/un.h>
#include <sys/socket.h>
static const char* g_serverPath = "/tmp/vi-srv";
#endif

#include "wm_core_service_server.h"
#include "wm_screen_service_server.h"
#include "wm_memory_service_server.h"
#include "wm_memory_pool_service_server.h"
#include "wm_buffer_service_server.h"
#include "wm_surface_service_server.h"
#include "wm_pointer_service_server.h"
#include "wm_keyboard_service_server.h"

#include "engine/vioarr_engine.h"
#include "engine/vioarr_objects.h"
#include "engine/vioarr_utils.h"

static gracht_server_t* g_valiServer = NULL;

gracht_server_t* vioarr_get_server_handle(void)
{
    return g_valiServer;
}

static void __gracht_handle_disconnect(int client)
{
    vioarr_objects_remove_by_client(client);
}

#if defined(_WIN32)
static int __create_platform_link(void)
{
    struct gracht_link_socket* link;
    struct sockaddr_in         addr = { 0 };

    // initialize the WSA library
    gracht_link_socket_setup();

    // AF_INET is the Internet address family.
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr(g_ipAddress);
    addr.sin_port = htons(g_portNo);

    gracht_link_socket_create(&link);
    gracht_link_socket_set_type(link, gracht_link_stream_based);
    gracht_link_socket_set_bind_address(link, (const struct sockaddr_storage*)&addr, sizeof(struct sockaddr_un));
    gracht_link_socket_set_domain(link, AF_INET);
    gracht_link_socket_set_listen(link, 1);
    
    return gracht_server_add_link(g_valiServer, (struct gracht_link*)link);
}
#else
static int __create_platform_link(void)
{
    struct gracht_link_socket* link;
    struct sockaddr_un         addr = { 0 };

    // delete any preexisting file
    unlink(g_serverPath);

    addr.sun_family = AF_LOCAL;
    strncpy (addr.sun_path, g_serverPath, sizeof(addr.sun_path));
    addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';

    gracht_link_socket_create(&link);
    gracht_link_socket_set_type(link, gracht_link_stream_based);
    gracht_link_socket_set_bind_address(link, (const struct sockaddr_storage*)&addr, sizeof(struct sockaddr_un));
    gracht_link_socket_set_domain(link, AF_LOCAL);
    gracht_link_socket_set_listen(link, 1);

    return gracht_server_add_link(g_valiServer, (struct gracht_link*)link);
}
#endif

#if defined(_WIN32)

int server_initialize(int* eventIodOut)
{
    struct gracht_server_configuration config;
    int                                status;
    
    gracht_server_configuration_init(&config);




    // Listen to client disconnects so we can remove resources
    config.callbacks.clientDisconnected = __gracht_handle_disconnect;
    
    status = gracht_server_create(&config, &g_valiServer);
    if (status) {
        vioarr_utils_error(VISTR("error initializing server library %i"), errno);
        close(config.set_descriptor);
    }

    // create the platform link
    status = __create_platform_link();
    if (status) {
        vioarr_utils_error(VISTR("error initializing server link %i"), errno);
        close(config.set_descriptor);
    }

    *eventIodOut = config.set_descriptor;
    return status;
}

/*******************************************
 * Entry Point
 *******************************************/
int main(int argc, char **argv)
{
    int eventIod;

    int status = client_initialize();
    if (status) {
        return status;
    }
    
    status = server_initialize(&eventIod);
    if (status) {
        return status;
    }
    
    status = vioarr_engine_initialize();
    if (status) {
        return status;
    }

    // add the server protocols we support
    gracht_server_register_protocol(g_valiServer, &wm_core_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_screen_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_memory_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_memory_pool_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_buffer_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_surface_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_pointer_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_keyboard_server_protocol);

    return server_run(eventIod);
}
#else

int server_initialize(void)
{
    struct gracht_server_configuration config;
    int                                status;
    
    gracht_server_configuration_init(&config);

    // Create the set descriptor we are listening to
    gracht_server_configuration_set_aio_descriptor(&config, epoll_create1(0));
    if (config.set_descriptor < 0) {
        vioarr_utils_error(VISTR("error creating event descriptor %i\n"), errno);
        return -1;
    }

    // Listen to client disconnects so we can remove resources
    config.callbacks.clientDisconnected = __gracht_handle_disconnect;
    
    status = gracht_server_create(&config, &g_valiServer);
    if (status) {
        vioarr_utils_error(VISTR("error initializing server library %i\n"), errno);
        close(config.set_descriptor);
    }

    // create the platform link
    status = __create_platform_link();
    if (status) {
        vioarr_utils_error(VISTR("error initializing server link %i\n"), errno);
        close(config.set_descriptor);
    }
    return status;
}

/*******************************************
 * Entry Point
 *******************************************/
int main(int argc, char **argv)
{
    int status = server_initialize();
    if (status) {
        return status;
    }
    
    status = vioarr_engine_initialize();
    if (status) {
        return status;
    }

    // not used
    (void)argc;
    (void)argv;
    
    // add the server protocols we support
    gracht_server_register_protocol(g_valiServer, &wm_core_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_screen_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_memory_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_memory_pool_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_buffer_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_surface_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_pointer_server_protocol);
    gracht_server_register_protocol(g_valiServer, &wm_keyboard_server_protocol);

#ifdef VIOARR_LAUNCHER
    pid_t childPid = fork();
    if (!childPid) {
        char* argv[] = { VIOARR_LAUNCHER, NULL };
        int   resultCode = execv(VIOARR_LAUNCHER, argv);
        exit(resultCode);
    }
#endif //VIOARR_LAUNCHER

    return gracht_server_main_loop(g_valiServer);
}

#endif
