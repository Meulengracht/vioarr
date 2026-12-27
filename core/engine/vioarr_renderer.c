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

#include <list.h>
#include "vioarr_canvas.h"
#include "vioarr_renderer.h"
#include "vioarr_screen.h"
#include "vioarr_surface.h"
#include "vioarr_manager.h"
#include "vioarr_utils.h"
#include <stdlib.h>
#include <threads.h>

typedef struct vioarr_renderer {
    vioarr_canvas_t* canvas;
    vioarr_screen_t* screen;
    int              width;
    int              height;
    int              scale;
    int              rotation;
    mtx_t            cleanup_lock; // guards the list, and is never held while a frame is drawn
    list_t           cleanup_list;
} vioarr_renderer_t;

vioarr_renderer_t* vioarr_renderer_create(vioarr_screen_t* screen, int width, int height)
{
    vioarr_renderer_t* renderer;

    renderer = (vioarr_renderer_t*)malloc(sizeof(vioarr_renderer_t));
    if (!renderer) {
        return NULL;
    }

    vioarr_utils_trace(VISTR("[vioarr_renderer_create] creating the canvas"));
    renderer->canvas = vioarr_canvas_create();
    if (!renderer->canvas) {
        vioarr_utils_error(VISTR("[vioarr_renderer_create] failed to create the canvas"));
        free(renderer);
        return NULL;
    }

    if (mtx_init(&renderer->cleanup_lock, mtx_plain) != thrd_success) {
        vioarr_utils_error(VISTR("[vioarr_renderer_create] failed to create the lock"));
        vioarr_canvas_destroy(renderer->canvas);
        free(renderer);
        return NULL;
    }

    renderer->screen   = screen;
    renderer->width    = width;
    renderer->height   = height;
    renderer->scale    = 1;
    renderer->rotation = 0;
    list_construct(&renderer->cleanup_list);
    
    return renderer;
}

static void cleanup_entry(element_t* item, void* context)
{
    vioarr_renderer_t* renderer = context;    
    vioarr_surface_free(renderer->canvas, item->value);
    free(item);
}

/**
 * Frees the surfaces that were queued. The list is taken first, so that the lock is not held
 * while GL is called.
 */
static void __free_queued_surfaces(vioarr_renderer_t* renderer)
{
    list_t queued;

    mtx_lock(&renderer->cleanup_lock);
    queued = renderer->cleanup_list;
    list_construct(&renderer->cleanup_list);
    mtx_unlock(&renderer->cleanup_lock);

    list_clear(&queued, cleanup_entry, renderer);
}

void vioarr_renderer_destroy(vioarr_renderer_t* renderer)
{
    if (!renderer) {
        return;
    }

    // the surfaces have textures of the canvas, so they are freed before it
    __free_queued_surfaces(renderer);
    vioarr_canvas_destroy(renderer->canvas);
    mtx_destroy(&renderer->cleanup_lock);
    free(renderer);
}

void vioarr_renderer_set_scale(vioarr_renderer_t* renderer, int scale)
{
    if (!renderer) {
        return;
    }
    
    renderer->scale = scale;
}

void vioarr_renderer_set_rotation(vioarr_renderer_t* renderer, int rotation)
{
    if (!renderer) {
        return;
    }
    
    renderer->rotation = rotation;
}

int vioarr_renderer_scale(vioarr_renderer_t* renderer)
{
    if (!renderer) {
        return 1;
    }
    return renderer->scale;
}

int vioarr_renderer_rotation(vioarr_renderer_t* renderer)
{
    if (!renderer) {
        return 0;
    }
    return renderer->rotation;
}

void vioarr_renderer_queue_cleanup(vioarr_renderer_t* renderer, vioarr_surface_t* surface)
{
    element_t* item;

    if (!renderer) {
        return;
    }

    item = malloc(sizeof(element_t));
    if (!item) {
        // the draw thread may still use the surface, so it can not be freed here
        vioarr_utils_error(VISTR("[vioarr_renderer_queue_cleanup] out of memory, a surface is not freed"));
        return;
    }
    item->key = NULL;
    item->value = surface;

    mtx_lock(&renderer->cleanup_lock);
    list_append(&renderer->cleanup_list, item);
    mtx_unlock(&renderer->cleanup_lock);
}

void vioarr_renderer_render(vioarr_renderer_t* renderer)
{
    element_t*       i;
    list_t*          surfaces;
    vioarr_region_t* drawRegion = vioarr_screen_region(renderer->screen);
    int              level;
    
    vioarr_canvas_begin_frame(renderer->canvas,
        renderer->width,
        renderer->height,
        vioarr_region_width(drawRegion),
        vioarr_region_height(drawRegion)
    );

    // cleanup all resources queued before starting
    __free_queued_surfaces(renderer);

    vioarr_manager_render_start(&surfaces);
    for (level = 0; level < SURFACE_LEVELS; level++) {
        _foreach(i, &surfaces[level]) {
            vioarr_surface_t* surface = i->value;
            if (vioarr_region_intersects(drawRegion, vioarr_surface_region(surface))) {
                vioarr_surface_render(renderer->canvas, surface, 0, 0);
            }
        }
    }
    vioarr_manager_render_end();
    
    if (vioarr_canvas_end_frame(renderer->canvas)) {
        vioarr_utils_error(VISTR("[vioarr_renderer_render] the frame may be incomplete"));
    }
}
