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

#include "vioarr_canvas.h"
#include "vioarr_gl.h"
#include "vioarr_utils.h"
#include <stdint.h>
#include <stdlib.h>

#define BYTES_PER_PIXEL 4

// The location of the corner attribute in the vertex shader
#define CORNER_ATTRIBUTE 0

// The shadow is a box of the size of the window. It lies a little lower than the window,
// and its edge fades from full strength to nothing over the length of the blur.
#define SHADOW_OFFSET_Y 2.0f
#define SHADOW_BLUR     10.0f
#define SHADOW_STRENGTH (128.0f / 255.0f)

// GL keeps one flag for each kind of error. The limit ends the loop if the context is
// lost, as GL can then report an error for every call.
#define GL_ERROR_LIMIT 8

typedef struct vioarr_texture {
    GLuint                 id;
    int                    width;
    int                    height;
    unsigned int           flags;
    struct vioarr_texture* link;
} vioarr_texture_t;

typedef struct vioarr_texture_program {
    GLuint id;
    GLint  screen;
    GLint  target;
    GLint  source;
    GLint  alpha;
} vioarr_texture_program_t;

typedef struct vioarr_shadow_program {
    GLuint id;
    GLint  screen;
    GLint  target;
    GLint  source;
    GLint  window;
    GLint  box;
    GLint  radius;
    GLint  blur;
    GLint  strength;
} vioarr_shadow_program_t;

typedef struct vioarr_canvas {
    vioarr_texture_program_t texture_program;
    vioarr_shadow_program_t  shadow_program;
    GLuint                   vertex_array;
    GLuint                   vertex_buffer;
    vioarr_texture_t*        textures;
} vioarr_canvas_t;

// The four corners of a rectangle of size one, in the order of a triangle strip
static const GLfloat g_corners[] = {
    0.0f, 0.0f,
    0.0f, 1.0f,
    1.0f, 0.0f,
    1.0f, 1.0f
};

/**
 * Both programs use this vertex shader. The target is the rectangle on the screen, and the
 * source is the rectangle that the fragment shader sees across it. Both are given as
 * x, y, width and height. GL has y = 1 at the top, so the y axis is turned around.
 */
static const char* g_vertexShader =
    VIOARR_GL_SHADER_HEADER
    "layout(location = 0) in vec2 a_corner;\n"
    "uniform vec2 u_screen;\n"
    "uniform vec4 u_target;\n"
    "uniform vec4 u_source;\n"
    "out vec2 v_point;\n"
    "void main() {\n"
    "    vec2 place = (u_target.xy + a_corner * u_target.zw) / u_screen;\n"
    "    v_point = u_source.xy + a_corner * u_source.zw;\n"
    "    gl_Position = vec4(place.x * 2.0 - 1.0, 1.0 - place.y * 2.0, 0.0, 1.0);\n"
    "}\n";

/**
 * The blending expects colours that are multiplied by their alpha. The colours of a client
 * are not, so it is done here. The sampler has no location in the program structure, as its
 * start value of zero is the texture unit that is used.
 */
static const char* g_textureShader =
    VIOARR_GL_SHADER_HEADER
    "uniform sampler2D u_texture;\n"
    "uniform float u_alpha;\n"
    "in vec2 v_point;\n"
    "out vec4 o_color;\n"
    "void main() {\n"
    "    vec4 color = texture(u_texture, v_point);\n"
    "    o_color = vec4(color.rgb * color.a, color.a) * u_alpha;\n"
    "}\n";

/**
 * Here the point is a place on the screen. The window is given as left, top, right and
 * bottom, and the shadow box as its centre and half of its size.
 * The edge is the distance from the point to the outline of the rounded box. It is negative
 * inside the box. The blur is centred on the outline, so the outline has half the strength.
 */
static const char* g_shadowShader =
    VIOARR_GL_SHADER_HEADER
    "uniform vec4 u_window;\n"
    "uniform vec4 u_box;\n"
    "uniform float u_radius;\n"
    "uniform float u_blur;\n"
    "uniform float u_strength;\n"
    "in vec2 v_point;\n"
    "out vec4 o_color;\n"
    "void main() {\n"
    "    if (all(greaterThanEqual(v_point, u_window.xy)) && all(lessThan(v_point, u_window.zw))) {\n"
    "        discard;\n"
    "    }\n"
    "    vec2 corner = abs(v_point - u_box.xy) - u_box.zw + u_radius;\n"
    "    float edge = length(max(corner, 0.0)) + min(max(corner.x, corner.y), 0.0) - u_radius;\n"
    "    o_color = vec4(0.0, 0.0, 0.0, u_strength * clamp(0.5 - edge / u_blur, 0.0, 1.0));\n"
    "}\n";

/**
 * Logs every error that GL has recorded since the last call. Returns -1 if there was one.
 */
static int __check_gl_errors(const char* operation)
{
    int status = 0;
    int i;

    for (i = 0; i < GL_ERROR_LIMIT; i++) {
        GLenum error = glGetError();
        if (error == GL_NO_ERROR) {
            break;
        }
        vioarr_utils_error(VISTR("[vioarr_canvas] gl error 0x%x from %s"), error, operation);
        status = -1;
    }
    return status;
}

static void __log_shader_failure(GLuint shader, const char* name)
{
    char message[1024] = { 0 };

    glGetShaderInfoLog(shader, sizeof(message), NULL, &message[0]);
    vioarr_utils_error(VISTR("[vioarr_canvas] the %s shader did not compile: %s"), name, &message[0]);
}

static void __log_program_failure(GLuint program, const char* name)
{
    char message[1024] = { 0 };

    glGetProgramInfoLog(program, sizeof(message), NULL, &message[0]);
    vioarr_utils_error(VISTR("[vioarr_canvas] the %s program did not link: %s"), name, &message[0]);
}

static GLuint __create_shader(GLenum type, const char* text, const char* name)
{
    GLuint shader;
    GLint  status = GL_FALSE;

    shader = glCreateShader(type);
    if (!shader) {
        vioarr_utils_error(VISTR("[vioarr_canvas] failed to create the %s shader"), name);
        return 0;
    }

    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status != GL_TRUE) {
        __log_shader_failure(shader, name);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

/**
 * Builds a program from the shared vertex shader and the given fragment shader.
 * Returns 0 on failure.
 */
static GLuint __create_program(const char* fragmentText, const char* name)
{
    GLuint vertexShader;
    GLuint fragmentShader;
    GLuint program;
    GLint  status = GL_FALSE;

    vertexShader = __create_shader(GL_VERTEX_SHADER, g_vertexShader, "vertex");
    if (!vertexShader) {
        return 0;
    }

    fragmentShader = __create_shader(GL_FRAGMENT_SHADER, fragmentText, name);
    if (!fragmentShader) {
        glDeleteShader(vertexShader);
        return 0;
    }

    program = glCreateProgram();
    if (!program) {
        vioarr_utils_error(VISTR("[vioarr_canvas] failed to create the %s program"), name);
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        return 0;
    }

    glAttachShader(program, vertexShader);
    glAttachShader(program, fragmentShader);
    glLinkProgram(program);

    // GL keeps the shaders for as long as the program uses them
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (status != GL_TRUE) {
        __log_program_failure(program, name);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

/**
 * Looks up a uniform. A uniform that the program does not have is a fault in the shader
 * text, and GL would ignore every value that is set for it.
 */
static int __find_uniform(GLuint program, const char* name, GLint* locationOut)
{
    *locationOut = glGetUniformLocation(program, name);
    if (*locationOut < 0) {
        vioarr_utils_error(VISTR("[vioarr_canvas] a shader has no uniform %s"), name);
        return -1;
    }
    return 0;
}

static int __create_texture_program(vioarr_texture_program_t* program)
{
    program->id = __create_program(g_textureShader, "texture");
    if (!program->id) {
        return -1;
    }

    if (__find_uniform(program->id, "u_screen", &program->screen) ||
        __find_uniform(program->id, "u_target", &program->target) ||
        __find_uniform(program->id, "u_source", &program->source) ||
        __find_uniform(program->id, "u_alpha", &program->alpha)) {
        return -1;
    }
    return 0;
}

static int __create_shadow_program(vioarr_shadow_program_t* program)
{
    program->id = __create_program(g_shadowShader, "shadow");
    if (!program->id) {
        return -1;
    }

    if (__find_uniform(program->id, "u_screen", &program->screen) ||
        __find_uniform(program->id, "u_target", &program->target) ||
        __find_uniform(program->id, "u_source", &program->source) ||
        __find_uniform(program->id, "u_window", &program->window) ||
        __find_uniform(program->id, "u_box", &program->box) ||
        __find_uniform(program->id, "u_radius", &program->radius) ||
        __find_uniform(program->id, "u_blur", &program->blur) ||
        __find_uniform(program->id, "u_strength", &program->strength)) {
        return -1;
    }
    return 0;
}

static int __create_vertices(vioarr_canvas_t* canvas)
{
    glGenVertexArrays(1, &canvas->vertex_array);
    glGenBuffers(1, &canvas->vertex_buffer);

    glBindVertexArray(canvas->vertex_array);
    glBindBuffer(GL_ARRAY_BUFFER, canvas->vertex_buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(g_corners), &g_corners[0], GL_STATIC_DRAW);
    glEnableVertexAttribArray(CORNER_ATTRIBUTE);
    glVertexAttribPointer(CORNER_ATTRIBUTE, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    return __check_gl_errors("creating the vertex data");
}

vioarr_canvas_t* vioarr_canvas_create(void)
{
    vioarr_canvas_t* canvas;

    canvas = calloc(1, sizeof(vioarr_canvas_t));
    if (!canvas) {
        vioarr_utils_error(VISTR("[vioarr_canvas_create] out of memory"));
        return NULL;
    }

    // an error that is left from the setup of the screen says nothing about the canvas,
    // so it is logged and does not count
    (void)__check_gl_errors("the setup of the screen");

    if (__create_texture_program(&canvas->texture_program) ||
        __create_shadow_program(&canvas->shadow_program) ||
        __create_vertices(canvas)) {
        vioarr_utils_error(VISTR("[vioarr_canvas_create] failed to create the gl objects"));
        vioarr_canvas_destroy(canvas);
        return NULL;
    }
    return canvas;
}

void vioarr_canvas_destroy(vioarr_canvas_t* canvas)
{
    if (!canvas) {
        return;
    }

    while (canvas->textures) {
        vioarr_texture_destroy(canvas, canvas->textures);
    }

    // GL ignores the name 0, which is what an object has that was never made
    glDeleteBuffers(1, &canvas->vertex_buffer);
    glDeleteVertexArrays(1, &canvas->vertex_array);
    glDeleteProgram(canvas->texture_program.id);
    glDeleteProgram(canvas->shadow_program.id);
    free(canvas);
}

void vioarr_canvas_begin_frame(vioarr_canvas_t* canvas, int framebufferWidth, int framebufferHeight,
    int screenWidth, int screenHeight)
{
    glViewport(0, 0, framebufferWidth, framebufferHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // the shaders write colours that are already multiplied by their alpha
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(canvas->vertex_array);

    glUseProgram(canvas->texture_program.id);
    glUniform2f(canvas->texture_program.screen, (float)screenWidth, (float)screenHeight);
    glUseProgram(canvas->shadow_program.id);
    glUniform2f(canvas->shadow_program.screen, (float)screenWidth, (float)screenHeight);
}

int vioarr_canvas_end_frame(vioarr_canvas_t* canvas)
{
    (void)canvas;
    return __check_gl_errors("drawing a frame");
}

static void __set_rectangle(GLint location, const vioarr_rect_t* rectangle)
{
    glUniform4f(location, (float)rectangle->x, (float)rectangle->y,
        (float)rectangle->width, (float)rectangle->height);
}

static void __draw_rectangle(void)
{
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vioarr_canvas_draw_texture(vioarr_canvas_t* canvas, vioarr_texture_t* texture,
    const vioarr_rect_t* target, float alpha)
{
    glUseProgram(canvas->texture_program.id);
    __set_rectangle(canvas->texture_program.target, target);

    // the first uploaded row is at 0.0 in the texture
    if (texture->flags & VIOARR_TEXTURE_FLIP_Y) {
        glUniform4f(canvas->texture_program.source, 0.0f, 1.0f, 1.0f, -1.0f);
    }
    else {
        glUniform4f(canvas->texture_program.source, 0.0f, 0.0f, 1.0f, 1.0f);
    }
    glUniform1f(canvas->texture_program.alpha, alpha);

    glBindTexture(GL_TEXTURE_2D, texture->id);
    __draw_rectangle();
}

void vioarr_canvas_draw_shadow(vioarr_canvas_t* canvas, const vioarr_rect_t* window,
    const vioarr_rect_t* area, float cornerRadius)
{
    float halfWidth  = (float)window->width * 0.5f;
    float halfHeight = (float)window->height * 0.5f;

    glUseProgram(canvas->shadow_program.id);
    __set_rectangle(canvas->shadow_program.target, area);
    __set_rectangle(canvas->shadow_program.source, area);

    glUniform4f(canvas->shadow_program.window, (float)window->x, (float)window->y,
        (float)(window->x + window->width), (float)(window->y + window->height));
    glUniform4f(canvas->shadow_program.box, (float)window->x + halfWidth,
        (float)window->y + halfHeight + SHADOW_OFFSET_Y, halfWidth, halfHeight);
    glUniform1f(canvas->shadow_program.radius, cornerRadius);
    glUniform1f(canvas->shadow_program.blur, SHADOW_BLUR);
    glUniform1f(canvas->shadow_program.strength, SHADOW_STRENGTH);
    __draw_rectangle();
}

/**
 * Sets which byte of a pixel each colour channel is read from.
 *
 * The name of a format lists the channels from the highest byte of a 32 bit value to the
 * lowest, and the values are little endian. So the first byte in memory is the last one in
 * the name. GL is told that the bytes are red, green, blue and alpha, which means that
 * GL_RED stands for the first byte and GL_ALPHA for the fourth.
 *
 * Returns -1 for an unknown format.
 */
static int __set_channel_order(enum wm_pixel_format format)
{
    GLint red;
    GLint green;
    GLint blue;
    GLint alpha;

    switch (format) {
        case WM_PIXEL_FORMAT_A8R8G8B8: red = GL_BLUE;  green = GL_GREEN; blue = GL_RED;   alpha = GL_ALPHA; break;
        case WM_PIXEL_FORMAT_X8R8G8B8: red = GL_BLUE;  green = GL_GREEN; blue = GL_RED;   alpha = GL_ONE;   break;
        case WM_PIXEL_FORMAT_A8B8G8R8: red = GL_RED;   green = GL_GREEN; blue = GL_BLUE;  alpha = GL_ALPHA; break;
        case WM_PIXEL_FORMAT_X8B8G8R8: red = GL_RED;   green = GL_GREEN; blue = GL_BLUE;  alpha = GL_ONE;   break;
        case WM_PIXEL_FORMAT_R8G8B8A8: red = GL_ALPHA; green = GL_BLUE;  blue = GL_GREEN; alpha = GL_RED;   break;
        case WM_PIXEL_FORMAT_B8G8R8A8: red = GL_GREEN; green = GL_BLUE;  blue = GL_ALPHA; alpha = GL_RED;   break;
        default:
            vioarr_utils_error(VISTR("[vioarr_canvas] unknown pixel format %i"), (int)format);
            return -1;
    }

    // GLES has no call that sets all four at once
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, red);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, green);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, blue);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, alpha);
    return 0;
}

vioarr_texture_t* vioarr_texture_create(vioarr_canvas_t* canvas, int width, int height,
    enum wm_pixel_format format, unsigned int flags)
{
    vioarr_texture_t* texture;

    if (width <= 0 || height <= 0) {
        vioarr_utils_error(VISTR("[vioarr_texture_create] invalid size %i x %i"), width, height);
        return NULL;
    }

    texture = calloc(1, sizeof(vioarr_texture_t));
    if (!texture) {
        vioarr_utils_error(VISTR("[vioarr_texture_create] out of memory"));
        return NULL;
    }
    texture->width  = width;
    texture->height = height;
    texture->flags  = flags;

    // the texture is on the list from here, so that destroy works for every failure below
    texture->link    = canvas->textures;
    canvas->textures = texture;

    glGenTextures(1, &texture->id);
    glBindTexture(GL_TEXTURE_2D, texture->id);
    if (__set_channel_order(format)) {
        vioarr_texture_destroy(canvas, texture);
        return NULL;
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    if (__check_gl_errors("creating a texture")) {
        vioarr_utils_error(VISTR("[vioarr_texture_create] no texture of %i x %i"), width, height);
        vioarr_texture_destroy(canvas, texture);
        return NULL;
    }
    return texture;
}

int vioarr_texture_update(vioarr_texture_t* texture, const vioarr_rect_t* rectangle,
    const void* pixels, int stride)
{
    const uint8_t* firstPixel;

    // written so that no sum can overflow
    if (rectangle->x < 0 || rectangle->y < 0 || rectangle->width <= 0 || rectangle->height <= 0 ||
        rectangle->x > texture->width - rectangle->width ||
        rectangle->y > texture->height - rectangle->height) {
        vioarr_utils_error(VISTR("[vioarr_texture_update] %i, %i, %i x %i is not inside the texture"),
            rectangle->x, rectangle->y, rectangle->width, rectangle->height);
        return -1;
    }

    // GL takes the length of a row in pixels
    if (stride % BYTES_PER_PIXEL != 0 || stride / BYTES_PER_PIXEL < texture->width) {
        vioarr_utils_error(VISTR("[vioarr_texture_update] invalid stride %i for a width of %i"),
            stride, texture->width);
        return -1;
    }

    firstPixel = (const uint8_t*)pixels +
        ((size_t)rectangle->y * (size_t)stride) + ((size_t)rectangle->x * BYTES_PER_PIXEL);

    glBindTexture(GL_TEXTURE_2D, texture->id);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / BYTES_PER_PIXEL);
    glTexSubImage2D(GL_TEXTURE_2D, 0, rectangle->x, rectangle->y, rectangle->width, rectangle->height,
        GL_RGBA, GL_UNSIGNED_BYTE, firstPixel);
    return __check_gl_errors("updating a texture");
}

void vioarr_texture_destroy(vioarr_canvas_t* canvas, vioarr_texture_t* texture)
{
    vioarr_texture_t** itr;

    if (!texture) {
        return;
    }

    itr = &canvas->textures;
    while (*itr && *itr != texture) {
        itr = &(*itr)->link;
    }
    if (!*itr) {
        vioarr_utils_error(VISTR("[vioarr_texture_destroy] the texture is not from this canvas"));
        return;
    }
    *itr = texture->link;

    glDeleteTextures(1, &texture->id);
    free(texture);
}
