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

#include "../vioarr_memory.h"
#include "../vioarr_objects.h"
#include "../vioarr_utils.h"
#include <os/mollenos.h>
#include <os/shm.h>
#include <stdatomic.h>
#include <stdlib.h>

typedef struct vioarr_memory_pool {
    int          client;
    uint32_t     id;
    _Atomic(int) references;
    OSHandle_t   attachment;
} vioarr_memory_pool_t;

/**
 * Lets go of the shared memory, which also removes the mapping.
 */
static void __release_attachment(OSHandle_t* attachment)
{
    oserr_t status = SHMRelease(attachment);
    if (status != OS_EOK) {
        vioarr_utils_error(VISTR("[vioarr_memory] failed to release shared memory, status %u"), status);
    }
}

int vioarr_memory_create_pool(int client, uint32_t id, mhandle_t handle, size_t size, vioarr_memory_pool_t** poolOut)
{
    vioarr_memory_pool_t*  pool;
    oserr_t                status;
    
    if (!size) {
        return -1;
    }
    
    pool = malloc(sizeof(vioarr_memory_pool_t));
    if (!pool) {
        return -1;
    }

    status = SHMAttach(handle, &pool->attachment);
    if (status != OS_EOK) {
        vioarr_utils_error(VISTR("[vioarr_memory] failed to attach to shared memory %u, status %u"), handle, status);
        free(pool);
        OsErrToErrNo(status);
        return -1;
    }
    
    // the server only reads the pixels of a client
    status = SHMMap(&pool->attachment, 0, size, SHM_ACCESS_READ);
    if (status != OS_EOK) {
        vioarr_utils_error(VISTR("[vioarr_memory] failed to map shared memory %u, status %u"), handle, status);
        __release_attachment(&pool->attachment);
        free(pool);
        OsErrToErrNo(status);
        return -1;
    }
    
    pool->client     = client;
    pool->id         = id;
    atomic_init(&pool->references, 1);
    
    *poolOut = pool;
    return 0;
}

int vioarr_memory_pool_acquire(vioarr_memory_pool_t* pool)
{
    int references;
    
    if (!pool) {
        return -1;
    }
    
    references = atomic_fetch_add(&pool->references, 1);
    if (!references) {
        return -1;
    }
    return 0;
}

int vioarr_memory_destroy_pool(vioarr_memory_pool_t* pool)
{
    int references;
    
    if (!pool) {
        return -1;
    }
    
    references = atomic_fetch_sub(&pool->references, 1);
    if (references == 1) {
        vioarr_objects_remove_object(pool->client, pool->id);
        __release_attachment(&pool->attachment);
        free(pool);
    }
    return 0;
}

uint32_t vioarr_memory_pool_id(vioarr_memory_pool_t* pool)
{
    if (!pool) {
        return 0;
    }
    return pool->id;
}

mhandle_t vioarr_memory_pool_handle(vioarr_memory_pool_t* pool)
{
    if (!pool) {
        return UUID_INVALID;
    }
    return pool->attachment.ID;
}

void* vioarr_memory_pool_data(vioarr_memory_pool_t* pool, int index, size_t size)
{
    uint8_t* pointer;
    
    if (!pool) {
        return NULL;
    }
    
    if (index < 0 || ((size_t)index + size) > SHMBufferLength(&pool->attachment)) {
        return NULL;
    }
    
    pointer = (uint8_t*)SHMBuffer(&pool->attachment);
    return (void*)&pointer[index];
}
