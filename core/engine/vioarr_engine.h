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
 
#ifndef __VIOARR_ENGINE_H__
#define __VIOARR_ENGINE_H__

typedef struct vioarr_surface vioarr_surface_t;

/**
 * Why the engine ended.
 */
enum vioarr_engine_result {
    VIOARR_ENGINE_STOPPED,     // it was stopped, or it never ran
    VIOARR_ENGINE_SCREEN_LOST, // the screen can not show frames any more
    VIOARR_ENGINE_START_FAILED // there was no screen to draw on
};

/**
 * Creates the screen and starts to draw. Returns when the screen works. Returns -1 if it does
 * not, or if the engine has ended by the time the caller looks. The reason is logged. The engine
 * can be started once in the life of the server.
 */
int vioarr_engine_initialize(void);

/**
 * Stops the drawing and frees the screen. Returns when both are done, with the reason why the
 * engine ended. If it ended before, only the reason is returned.
 *
 * Destroy every surface and wait with vioarr_engine_sync before this call. Then the draw job has
 * freed them while the screen was still there.
 *
 * The engine also ends by itself when the screen is lost. It has then freed the screen, the
 * renderer and every texture. This is what a caller may still do after that:
 *  - vioarr_surface_destroy, and after it the end of the buffers and pools of the surface. The
 *    surface is freed at once, without GL.
 *  - The functions of a surface that do not use the screen. They change nothing that can be seen.
 *    vioarr_surface_maximize and vioarr_surface_screen use it and may not be called.
 *  - Every function of this header. A request for a frame does nothing.
 * This function must still be called, as only it frees the draw job, which is all that is left.
 *
 * The GLFW engine ends with its window. It does not have this function, vioarr_engine_wait,
 * vioarr_engine_sync and vioarr_engine_frame_count.
 */
enum vioarr_engine_result vioarr_engine_stop(void);

/**
 * Waits until the engine has ended, by itself or because another job stopped it. Returns the
 * reason. Returns at once if the engine never ran.
 */
enum vioarr_engine_result vioarr_engine_wait(void);

/**
 * Asks for a new frame. Several requests before the next frame give one frame. A request
 * that comes while a frame is drawn or shown gives one more.
 */
void vioarr_engine_request_redraw(void);

/**
 * Asks for a frame and waits until it was given to the display. Everything that was changed
 * before the call is in that frame, and every surface that was destroyed before it is freed.
 * The display shows the frame at its next refresh. Returns -1 if the engine ended before.
 * Only the draw job may not call this.
 */
int vioarr_engine_sync(void);

/**
 * Hands a surface to the draw job, which frees it at the start of the next frame. Returns -1
 * if the engine frees the screen or has freed it. The caller must then free the surface.
 */
int vioarr_engine_queue_cleanup(vioarr_surface_t*);

/**
 * Returns how many frames were given to the display.
 */
unsigned int vioarr_engine_frame_count(void);

int vioarr_engine_x_minimum(void);
int vioarr_engine_x_maximum(void);
int vioarr_engine_y_minimum(void);
int vioarr_engine_y_maximum(void);

#endif //!__VIOARR_ENGINE_H__
