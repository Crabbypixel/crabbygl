cmake_minimum_required(VERSION 3.20)
project(CrabbyGL LANGUAGES C CXX)

# Match the .vcxproj (stdcpp23). The code uses C++23 (std::println, std::expected); staying on 23 keeps
# both builds in the same mode so a C++23 feature can't compile on one and not the other.
# NOTE: tested with GCC 16 (CI); <print> needs GCC >= 14.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)   # -std=c++23, not gnu++23: catch GNU-only code MSVC would reject

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

set(EXT ${CMAKE_CURRENT_SOURCE_DIR}/externals)

# ---------------------------------------------------------------------------
# GLFW
# Repo ships prebuilt Windows binaries only (libraries/). They can't serve Linux,
# and MinGW ABI vs. the bundled .a is a gamble, so build GLFW from source unless
# the system already has it.
# ---------------------------------------------------------------------------
option(CRABBY_SYSTEM_GLFW "Use an installed glfw3 instead of fetching it" OFF)
if(EMSCRIPTEN)
    # Emscripten ships GLFW implemented in JS on top of the canvas/DOM. Nothing to
    # build; an INTERFACE target keeps every `target_link_libraries(... glfw)` below
    # unchanged on both platforms.
    add_library(glfw INTERFACE)
    # Link-only setting: glfw3.h is already in Emscripten's sysroot. Passing it at compile
    # time triggers -Wunused-command-line-argument, which -Werror turns into an error.
    target_link_options(glfw INTERFACE -sUSE_GLFW=3)
elseif(CRABBY_SYSTEM_GLFW)
    find_package(glfw3 3.3 REQUIRED)
else()
    include(FetchContent)
    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(glfw)
endif()

# ---------------------------------------------------------------------------
# Vendored third-party code. Separate static libs so our warning flags don't
# drown in their noise and they aren't recompiled when engine flags change.
# ---------------------------------------------------------------------------
# Web: no glad. WebGL2 functions are linked directly (see rendering/GL.h).
if(NOT EMSCRIPTEN)
    add_library(glad STATIC ${EXT}/glad/glad.c)
    target_include_directories(glad PUBLIC ${EXT})
    # glad's built-in loader references dlopen even when we use glfwGetProcAddress.
    target_link_libraries(glad PRIVATE ${CMAKE_DL_LIBS})
endif()

add_library(imgui STATIC
    ${EXT}/imgui/imgui.cpp
    ${EXT}/imgui/imgui_demo.cpp
    ${EXT}/imgui/imgui_draw.cpp
    ${EXT}/imgui/imgui_tables.cpp
    ${EXT}/imgui/imgui_widgets.cpp
    ${EXT}/imgui/imgui_impl_glfw.cpp
    ${EXT}/imgui/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${EXT}/imgui ${EXT})
target_link_libraries(imgui PUBLIC glfw)

# GLM, stb: header-only. externals/glm/glm.cppm is a C++20 *module* the .vcxproj
# compiles for no reason; it is deliberately not built here.

# ---------------------------------------------------------------------------
# Engine
# GLOB + CONFIGURE_DEPENDS: one-author repo where files are added in the .vcxproj
# too; re-globbing at build time means a new .cpp can't silently go missing here.
# ---------------------------------------------------------------------------
file(GLOB_RECURSE CRABBY_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

add_executable(CrabbyGL ${CRABBY_SOURCES})
target_include_directories(CrabbyGL PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/includes)
# SYSTEM: silence warnings coming from glm/stb headers.
target_include_directories(CrabbyGL SYSTEM PRIVATE ${EXT} ${EXT}/imgui)

find_package(Threads REQUIRED)
target_link_libraries(CrabbyGL PRIVATE imgui glfw Threads::Threads)
if(NOT EMSCRIPTEN)
    target_link_libraries(CrabbyGL PRIVATE glad)
endif()
# libstdc++ keeps the Windows console code behind std::print in a separate library
# (libstdc++exp); without it MinGW fails to link with undefined std::__open_terminal.
if(MINGW)
    target_link_libraries(CrabbyGL PRIVATE stdc++exp)
endif()

if(MSVC)
    target_compile_options(CrabbyGL PRIVATE /W3 /permissive- /utf-8)
else()
    target_compile_options(CrabbyGL PRIVATE -Wall -Wextra)
endif()

# Off by default so a newer compiler's new warning never breaks someone's local build.
# CI turns it on: a warning there fails the build instead of scrolling past unread.
# Engine target only; vendored libs keep their own warnings.
option(CRABBY_WERROR "Treat engine warnings as errors" OFF)
if(CRABBY_WERROR)
    if(MSVC)
        target_compile_options(CrabbyGL PRIVATE /WX)
    else()
        target_compile_options(CrabbyGL PRIVATE -Werror)
    endif()
endif()

# LTO for optimized builds. Chunk::GetUnchecked and the BlockRegistry IsX accessors live
# in .cpp files, so without LTO they stay out-of-line calls inside the per-voxel mesher
# loop (measured 7-12% slower ChunkMeshBuilder::Build). MSVC Release already has LTCG via
# the .vcxproj. Debug stays off: LTO slows every link and makes stepping harder.
include(CheckIPOSupported)
check_ipo_supported(RESULT CRABBY_IPO OUTPUT CRABBY_IPO_ERROR LANGUAGES CXX)
if(CRABBY_IPO)
    set_target_properties(CrabbyGL PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION_RELEASE        ON
        INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
else()
    message(STATUS "LTO not supported, building without it: ${CRABBY_IPO_ERROR}")
endif()

# Asset and save paths are cwd-relative ("assets/...", "saves/..."), so the game
# must run with the repo root as cwd. Don't copy assets into the build dir: saves/
# would then fork into two worlds depending on how it was launched.
set_target_properties(CrabbyGL PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_custom_target(run
    COMMAND $<TARGET_FILE:CrabbyGL>
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    DEPENDS CrabbyGL
    USES_TERMINAL)

# ---------------------------------------------------------------------------
# Web (Emscripten). Configure with:  emcmake cmake -B build-web && cmake --build build-web
# Output: build-web/index.html/.js/.wasm/.data -> serve with web/server.py (COOP/COEP).
# ---------------------------------------------------------------------------
if(EMSCRIPTEN)
    # -pthread must be on EVERY translation unit (imgui too), not just the link:
    # mixing atomics-enabled and non-atomics objects fails at link time.
    target_compile_options(imgui PRIVATE -pthread)
    target_compile_options(CrabbyGL PRIVATE -pthread -fwasm-exceptions)

    # GLFW_INCLUDE_NONE: glfw3.h must not drag in desktop <GL/gl.h> next to <GLES3/gl3.h>.
    target_compile_definitions(CrabbyGL PRIVATE GLFW_INCLUDE_NONE)
    target_compile_definitions(imgui PRIVATE GLFW_INCLUDE_NONE)

    set_target_properties(CrabbyGL PROPERTIES OUTPUT_NAME "index" SUFFIX ".html")
    target_link_options(CrabbyGL PRIVATE
        -pthread
        -fwasm-exceptions
        # Default 2 load + 4 mesh + 1 save = 7; 9 leaves headroom for config.ini overrides.
        # World spawns all of them inside Setup(), before the first yield to the browser; a Worker
        # that isn't pre-spawned can't start until then, so an undersized pool stalls startup.
        -sPTHREAD_POOL_SIZE=9
        -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2
        # Chunk map grows with view distance; don't cap memory at the 16 MB default.
        -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=256MB -sMAXIMUM_MEMORY=2GB
        -sSTACK_SIZE=1MB              # default 64 KB; BFS/greedy locals are larger
        -sDEFAULT_PTHREAD_STACK_SIZE=1MB
        # Packs assets/ into index.data, mounted at /assets in MEMFS. Paths stay
        # "assets/..." because the web cwd is "/".
        --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/assets@/assets
        # Minimal page: full-frame canvas, no Emscripten logo/console (itch.io embeds index.html as is).
        --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html
        # Runtime checks cost size and speed; keep them for Debug only.
        $<$<CONFIG:Debug>:-sASSERTIONS=1>)

    # --preload-file is a link step, but CMake doesn't know the assets are inputs:
    # editing only a shader would leave a stale index.data. Make every asset a link dependency.
    file(GLOB_RECURSE CRABBY_ASSETS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/assets/*)
    set_property(TARGET CrabbyGL APPEND PROPERTY LINK_DEPENDS ${CRABBY_ASSETS} ${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html)
endif()
