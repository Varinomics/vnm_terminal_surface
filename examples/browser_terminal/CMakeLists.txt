cmake_minimum_required(VERSION 3.25)

project(browser_terminal LANGUAGES CXX)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Configure this example with a Qt WebAssembly toolchain.")
endif()

set(CMAKE_AUTOMOC ON)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_SURFACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_SURFACE_BUILD_FULL ON CACHE BOOL "" FORCE)
set(VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_QT_LICENSE_ROUTE "lgpl_static" CACHE STRING "Qt license route")

find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Quick)

add_subdirectory(../.. terminal_surface EXCLUDE_FROM_ALL)

qt_add_executable(browser_terminal MANUAL_FINALIZATION
    main.cpp
    browser_transport.cpp
    browser_transport.h
    browser_shell_backend.cpp
    browser_shell_backend.h
    browser_metrics.cpp
    browser_metrics.h
    browser_metrics_binding.cpp
)
target_compile_definitions(browser_terminal PRIVATE VNM_BROWSER_BUILD_CONFIGURATION="$<CONFIG>")
target_link_libraries(browser_terminal PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)
# This example uses one registered face; the shared catalog's other fonts are
# not needed by either browser backend.
vnm_fonts_embed_subset(browser_terminal UbuntuSansMonoDerivativeVnm-Regular.ttf)
target_link_options(browser_terminal PRIVATE "-lwebsocket.js")
set_target_properties(browser_terminal PROPERTIES
    NO_WASM_DEFAULT_FILES TRUE
    QT_WASM_PTHREAD_POOL_SIZE 4
    QT_WASM_INITIAL_MEMORY 134217728
)
qt_finalize_executable(browser_terminal)
configure_file(browser_terminal.html browser_terminal.html COPYONLY)
configure_file(browser_demo.html browser_demo.html COPYONLY)
configure_file(browser_shell.js browser_shell.js COPYONLY)
configure_file("${QT6_INSTALL_PREFIX}/plugins/platforms/qtloader.js" qtloader.js COPYONLY)
