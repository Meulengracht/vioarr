set (SRCS "")

macro (add_sources)
    file (RELATIVE_PATH _relPath "${PROJECT_SOURCE_DIR}/core" "${CMAKE_CURRENT_SOURCE_DIR}")
    foreach (_src ${ARGN})
        if (_relPath)
            list (APPEND SRCS "${_relPath}/${_src}")
        else()
            list (APPEND SRCS "${_src}")
        endif()
    endforeach()
endmacro()

include_directories (
    ${VIOARR_PROTOCOL_DIRECTORY}
    ${PROJECT_SOURCE_DIR}/libs/common/include
)

set (GENERATED_SOURCES
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_core_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_screen_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_memory_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_memory_pool_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_buffer_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_surface_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_pointer_service_server.c
    ${VIOARR_PROTOCOL_DIRECTORY}/wm_keyboard_service_server.c
)

set_source_files_properties ( ${GENERATED_SOURCES} PROPERTIES GENERATED TRUE )


if (WIN32)
    add_sources (
        engine/core/vioarr_engine_glfw.c
        engine/memory/vioarr_ram_win32.c
        engine/screen/vioarr_screen_glfw.c
    )
elseif (UNIX)
    add_definitions(-Wall -Wextra -Wno-unused-function)
    add_sources (
        engine/core/vioarr_engine_glfw.c
        engine/memory/vioarr_ram_unix.c
        engine/screen/vioarr_screen_glfw.c
    )
elseif (MOLLENOS)
    add_definitions(-Wall -Wextra -Wno-unused-function)
    add_sources (
        vioarr_server.c
        engine/core/vioarr_engine_vali.c
        engine/memory/vioarr_ram_vali.c
        engine/screen/vioarr_display_vali.c
        engine/screen/vioarr_screen_egl.c
    )

    # the display session and the search for the display driver
    set (GENERATED_SOURCES ${GENERATED_SOURCES}
        ${VIOARR_PROTOCOL_DIRECTORY}/ctt_display_service_client.c
        ${VIOARR_PROTOCOL_DIRECTORY}/sys_device_service_client.c
    )
    set_source_files_properties (${GENERATED_SOURCES} PROPERTIES GENERATED TRUE)
endif ()

if (VIOARR_SCREEN STREQUAL "GLFW")
    include_directories (${CMAKE_CURRENT_BINARY_DIR}/../libs/glad/include/glad)
else ()
    include_directories (SYSTEM ${VIOARR_MESA_SOURCE}/include)
    add_definitions(-DVIOARR_SCREEN_EGL -DVIOARR_GL_ES)
endif ()

# add the protocol sources that handles communication
add_sources (
    ${GENERATED_SOURCES}

    vioarr_surface.c
    vioarr_screen.c
    vioarr_pointer.c
    vioarr_keyboard.c
    vioarr_memory.c
    vioarr_core.c
)

# add the engine sources
add_sources (
    engine/vioarr_buffer.c
    engine/vioarr_canvas.c
    engine/vioarr_input.c
    engine/vioarr_manager.c
    engine/vioarr_objects.c
    engine/vioarr_region.c
    engine/vioarr_renderer.c
    engine/vioarr_surface.c
    engine/vioarr_utils.c
)

# The server is a library, and the entry file makes it a program
add_library(vioarr-server STATIC ${SRCS})
add_dependencies(vioarr-server wm_server_service)
if (MOLLENOS)
    add_dependencies(vioarr-server os_client_service)
endif ()
if (VIOARR_SCREEN STREQUAL "GLFW")
    # the header of the loader is generated
    set (GL_LOADER glad)
    add_dependencies(vioarr-server glad)
endif ()

if (MOLLENOS)
    set (VIOARR_DEFAULT_ENTRY ${CMAKE_CURRENT_SOURCE_DIR}/vioarr_vali.c)
else ()
    set (VIOARR_DEFAULT_ENTRY ${CMAKE_CURRENT_SOURCE_DIR}/vioarr.c)
endif ()
set (VIOARR_SERVER_ENTRY ${VIOARR_DEFAULT_ENTRY} CACHE FILEPATH "Source file with the entry point of the server")

add_executable(vioarr ${VIOARR_SERVER_ENTRY})
add_dependencies(vioarr wm_server_service)
# an entry outside of this directory includes the headers of the engine as this directory does
target_include_directories(vioarr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vioarr vioarr-server common ${GRACHT_LIBRARY} ${GL_LOADER} ${LIBS})
if (MOLLENOS)
    # the server is a service, which has another entry of the C runtime than a console program
    target_link_options(vioarr PRIVATE -Wl,-entry:__CrtServiceEntry)
endif ()

# Setup install targets for vioarr
install(TARGETS vioarr
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)
