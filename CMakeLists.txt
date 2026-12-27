cmake_minimum_required (VERSION 3.14)

project (Vioarr C CXX)

set (CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules/")

include (CheckIncludeFiles)
check_include_files (threads.h HAVE_C11_THREADS)
check_include_files (pthread.h HAVE_PTHREAD)

# OFF builds the server alone. It needs none of the libraries of the client side.
option (VIOARR_BUILD_CLIENTS "Build the client library and the programs" ON)

# The screen decides which GL the server uses. GLFW is a window on a host with desktop GL.
# EGL is the whole output of a Vali machine with OpenGL ES.
if (MOLLENOS)
  set (VIOARR_DEFAULT_SCREEN EGL)
else ()
  set (VIOARR_DEFAULT_SCREEN GLFW)
endif ()
set (VIOARR_SCREEN ${VIOARR_DEFAULT_SCREEN} CACHE STRING "The screen of the server, GLFW or EGL")
if (NOT VIOARR_SCREEN STREQUAL VIOARR_DEFAULT_SCREEN)
  message (FATAL_ERROR "The screen ${VIOARR_SCREEN} does not exist on this system, use ${VIOARR_DEFAULT_SCREEN}")
endif ()

find_package (Gracht REQUIRED)
find_package (Python3 REQUIRED)
if (VIOARR_BUILD_CLIENTS)
  find_package (Freetype REQUIRED)
  find_package (ZIP REQUIRED)
  find_package (GLM REQUIRED)
  message (STATUS "Found GRLM in ${GLM_INCLUDE_DIR}")
endif ()

if (VIOARR_SCREEN STREQUAL "GLFW")
  find_package (GLFW3 REQUIRED)
  message (STATUS "Found GLFW3 in ${GLFW3_INCLUDE_DIR}")
endif ()

if (WIN32)
    set (LIBS glfw3 opengl32)
elseif (UNIX AND NOT APPLE)
    set (CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall")
    find_package (OpenGL REQUIRED)
    add_definitions (${OPENGL_DEFINITIONS})
    find_package (X11 REQUIRED)

    # the order of link libraries here is important
    set (LIBS ${GLFW3_LIBRARY} X11 Xrandr Xinerama Xi Xxf86vm Xcursor GL m pthread ${CMAKE_DL_LIBS})
    set (CMAKE_CXX_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE} -l${CMAKE_DL_LIBS}")
elseif (APPLE)
    include_directories (/System/Library/Frameworks)
    find_library (COCOA_LIBRARY Cocoa)
    find_library (OpenGL_LIBRARY OpenGL)
    find_library (IOKit_LIBRARY IOKit)
    find_library (CoreVideo_LIBRARY CoreVideo)
    mark_as_advanced (COCOA_LIBRARY OpenGL_LIBRARY)
    set (APPLE_LIBS ${COCOA_LIBRARY} ${IOKit_LIBRARY} ${OpenGL_LIBRARY} ${CoreVideo_LIBRARY})
    set (APPLE_LIBS ${APPLE_LIBS} ${GLFW3_LIBRARY})
    set (LIBS ${LIBS} ${APPLE_LIBS})
elseif (MOLLENOS)
  include($ENV{VALI_SDK_PATH}/lib/cmake/ValiDDKTargets.cmake)

  # Mesa is not a part of the SDK. The import libraries come from its build directory and
  # the headers from its source.
  set (VIOARR_MESA_BUILD "" CACHE PATH "Build directory of Mesa for Vali")
  set (VIOARR_MESA_SOURCE "" CACHE PATH "Source directory of Mesa")
  set (VIOARR_EGL_LIBRARY ${VIOARR_MESA_BUILD}/src/egl/EGL.dll.lib)
  set (VIOARR_GLES_LIBRARY ${VIOARR_MESA_BUILD}/src/mesa/glapi/es2api/GLESv2.dll.lib)
  foreach (_file ${VIOARR_EGL_LIBRARY} ${VIOARR_GLES_LIBRARY} ${VIOARR_MESA_SOURCE}/include/GLES3/gl3.h)
    if (NOT EXISTS ${_file})
      message (FATAL_ERROR "There is no ${_file}. Set VIOARR_MESA_BUILD and VIOARR_MESA_SOURCE.")
    endif ()
  endforeach ()
  set (LIBS ${VIOARR_EGL_LIBRARY} ${VIOARR_GLES_LIBRARY} ValiDDK::libddk)
endif ()

set (CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set (CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set (CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# this will be the directory the protocols are generated to
set (VIOARR_ROOT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set (VIOARR_PROTOCOL_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/protocols)

add_subdirectory (protocols)

add_subdirectory (libs/common)
if (VIOARR_BUILD_CLIENTS)
  add_subdirectory (libs/asgaard)
endif ()
if (VIOARR_SCREEN STREQUAL "GLFW")
  add_subdirectory (libs/glad)
endif ()

# include subdirectories required for building apps
include_directories(libs/common/include/vioarr)
include_directories(libs/freetype/include)
include_directories(libs/asgaard/include)

if (VIOARR_BUILD_CLIENTS)
  add_subdirectory (apps/alumni)
  add_subdirectory (apps/heimdall)
endif ()

add_subdirectory (core)

# configure global install targets
if (VIOARR_BUILD_CLIENTS)
  install (EXPORT AsgaardExport DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/cmake/asgaard)
endif ()
install (DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/protocols DESTINATION ${CMAKE_INSTALL_PREFIX}/share/vioarr/protocols)
