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

#ifndef __VIOARR_GL_H__
#define __VIOARR_GL_H__

/**
 * Picks the header with the GL names and the first lines of every shader. The canvas
 * uses only what OpenGL 3.3 core and OpenGL ES 3.0 have in common, so this header is
 * the one place where the two differ.
 *
 * VIOARR_GL_ES:      OpenGL ES 3.0, with the Khronos header.
 * VIOARR_GL_KHRONOS: OpenGL 3.3 core without a loader. The program must link against a
 *                    library that exports the GL functions.
 * Neither:           OpenGL 3.3 core with the generated loader. The screen must load the
 *                    functions before the canvas is created.
 */
#if defined(VIOARR_GL_ES)
#include <GLES3/gl3.h>
#elif defined(VIOARR_GL_KHRONOS)
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/glcorearb.h>
#else
#include <glad.h>
#endif

// GLES has no default precision for floats in a fragment shader
#if defined(VIOARR_GL_ES)
#define VIOARR_GL_SHADER_HEADER "#version 300 es\nprecision highp float;\n"
#else
#define VIOARR_GL_SHADER_HEADER "#version 330 core\n"
#endif

#endif //!__VIOARR_GL_H__
