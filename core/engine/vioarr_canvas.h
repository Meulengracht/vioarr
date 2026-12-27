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

#ifndef __VIOARR_CANVAS_H__
#define __VIOARR_CANVAS_H__

#include "wm_memory_pool_service.h"

/**
 * The canvas is the part of the renderer that calls GL. It draws textures and window
 * shadows. All of its functions must be called from the thread that has the GL context
 * of the screen, while that context is current.
 *
 * Places and sizes on the screen are in screen units, with the origin at the top left.
 */
typedef struct vioarr_canvas  vioarr_canvas_t;
typedef struct vioarr_texture vioarr_texture_t;

typedef struct vioarr_rect {
    int x;
    int y;
    int width;
    int height;
} vioarr_rect_t;

enum vioarr_texture_flags {
    VIOARR_TEXTURE_FLIP_Y = 0x1 // the first row of the pixels is the bottom of the picture
};

/**
 * Creates the shaders and the vertex data. Returns NULL if one of them could not be made.
 * The reason is logged, with the driver's own message for a shader.
 */
vioarr_canvas_t* vioarr_canvas_create(void);

/**
 * Frees the canvas and every GL object it made. Textures that still exist are freed as
 * well, so no texture of this canvas may be used afterwards.
 */
void vioarr_canvas_destroy(vioarr_canvas_t*);

/**
 * Starts a frame with a black screen.
 *
 * The framebuffer size is in pixels. The screen size is in the units used for places and
 * sizes, and must be larger than zero. The two differ on a screen with a pixel ratio.
 */
void vioarr_canvas_begin_frame(vioarr_canvas_t*, int framebufferWidth, int framebufferHeight,
                               int screenWidth, int screenHeight);

/**
 * Ends the frame. Returns -1 if GL reported an error since the last check, which is logged.
 */
int vioarr_canvas_end_frame(vioarr_canvas_t*);

/**
 * Draws a texture into a rectangle of the screen and scales it to fit. An alpha of 1.0
 * draws the texture as it is, and 0.0 draws nothing.
 */
void vioarr_canvas_draw_texture(vioarr_canvas_t*, vioarr_texture_t*, const vioarr_rect_t* target,
                                float alpha);

/**
 * Draws the shadow of a window. Only pixels inside the area are drawn, and none inside the
 * window itself. The corner radius is the one of the shadow.
 */
void vioarr_canvas_draw_shadow(vioarr_canvas_t*, const vioarr_rect_t* window, const vioarr_rect_t* area,
                               float cornerRadius);

/**
 * Creates a texture for pixels of the given format. The content is undefined until the
 * first update. A format with alpha has colours that are not multiplied by their alpha.
 * A format without alpha is drawn opaque.
 * Returns NULL for an unknown format, or a size that GL can not provide. The reason is logged.
 */
vioarr_texture_t* vioarr_texture_create(vioarr_canvas_t*, int width, int height, enum wm_pixel_format,
                                        unsigned int flags);

/**
 * Copies a rectangle of a picture into the same rectangle of the texture.
 *
 * The pixels point to the first byte of the whole picture, which has the size of the
 * texture. The stride is the number of bytes from one row of the picture to the next. It
 * must be a multiple of four, and at least as long as a row of the texture.
 * Returns -1 if the rectangle or the stride does not fit, or if GL failed. The reason is logged.
 */
int vioarr_texture_update(vioarr_texture_t*, const vioarr_rect_t*, const void* pixels, int stride);

/**
 * Frees a texture. The texture may be NULL.
 */
void vioarr_texture_destroy(vioarr_canvas_t*, vioarr_texture_t*);

#endif //!__VIOARR_CANVAS_H__
