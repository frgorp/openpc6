cmake_minimum_required(VERSION 3.16)
project(openpc6 VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(UI_BUNDLE_HPP "${CMAKE_CURRENT_BINARY_DIR}/ui_bundle.hpp")
add_custom_command(
    OUTPUT "${UI_BUNDLE_HPP}"
    COMMAND ${Python3_EXECUTABLE} -c
        "import pathlib, sys; h=pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'); pathlib.Path(sys.argv[2]).write_text('#pragma once\nnamespace openpc6 {\ninline constexpr const char* kStudioIndexHtml = R\"OPENPC6_HTML(' + h + ')OPENPC6_HTML\";\n}\n', encoding='utf-8')"
        "${CMAKE_CURRENT_SOURCE_DIR}/web/index.html"
        "${UI_BUNDLE_HPP}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/index.html"
    COMMENT "Embedding web/index.html into single-binary ui_bundle.hpp"
)

add_library(openpc6_core STATIC
    src/hid_transport.cpp
    src/usbv3.cpp
    src/pvm_format.cpp
    src/pc6_protocol.cpp
)
target_include_directories(openpc6_core PUBLIC src)

add_executable(openpc6
    src/web_server.cpp
    src/main.cpp
    "${UI_BUNDLE_HPP}"
)
target_include_directories(openpc6 PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(openpc6 PRIVATE openpc6_core)

if(WIN32)
    target_link_libraries(openpc6 PRIVATE ws2_32 hid setupapi shell32)
    if(MINGW)
        target_link_options(openpc6 PRIVATE -static -static-libgcc -static-libstdc++)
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
