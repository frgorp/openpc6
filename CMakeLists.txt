cmake_minimum_required(VERSION 3.16)
project(openpc6 VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Minimal static FLTK 1.4.5 build (zero runtime dependencies, no browser)
set(FLTK_BUILD_TEST OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLUID OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_GL OFF CACHE BOOL "" FORCE)
set(FLTK_BUILD_FORMS OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_PRINT_SUPPORT OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_SVG OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_LIBPNG OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_LIBJPEG OFF CACHE BOOL "" FORCE)
set(FLTK_USE_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)

if(UNIX AND NOT APPLE AND NOT DEFINED FLTK_BACKEND_WAYLAND)
    # Use X11 by default so builds succeed with just libx11-dev; override with -DFLTK_BACKEND_WAYLAND=ON if desired
    set(FLTK_BACKEND_WAYLAND OFF CACHE BOOL "" FORCE)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.deps/fltk-1.4.5/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_FLTK "${CMAKE_CURRENT_SOURCE_DIR}/.deps/fltk-1.4.5" CACHE PATH "" FORCE)
endif()

FetchContent_Declare(
    fltk
    GIT_REPOSITORY https://github.com/fltk/fltk.git
    GIT_TAG        release-1.4.5
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(fltk)

add_library(openpc6_core STATIC
    src/hid_transport.cpp
    src/usbv3.cpp
    src/pvm_format.cpp
    src/pc6_protocol.cpp
)
target_include_directories(openpc6_core PUBLIC src)
if(WIN32)
    target_compile_definitions(openpc6_core PUBLIC NOMINMAX)
endif()

add_executable(openpc6
    src/map_widgets.cpp
    src/telemetry_widgets.cpp
    src/firmware_inspector.cpp
    src/gui_app.cpp
    src/main.cpp
)
target_include_directories(openpc6 PRIVATE src)
target_link_libraries(openpc6 PRIVATE openpc6_core fltk::fltk)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(openpc6 PRIVATE -Wall -Wextra -ffunction-sections -fdata-sections)
    target_link_options(openpc6 PRIVATE -Wl,--gc-sections)
endif()

if(WIN32)
    target_compile_definitions(openpc6 PRIVATE NOMINMAX)
    target_link_libraries(openpc6 PRIVATE hid setupapi comctl32 ole32 uuid gdiplus winspool)
    if(MINGW)
        target_link_options(openpc6 PRIVATE -static -static-libgcc -static-libstdc++ -mwindows)
    endif()
else()
    find_package(Threads REQUIRED)
    target_link_libraries(openpc6 PRIVATE Threads::Threads)
endif()

enable_testing()
add_executable(test_protocol tests/test_protocol.cpp)
target_link_libraries(test_protocol PRIVATE openpc6_core)
if(NOT WIN32)
    target_link_libraries(test_protocol PRIVATE Threads::Threads)
endif()
add_test(NAME test_protocol COMMAND test_protocol)
