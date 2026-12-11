cmake_minimum_required(VERSION 3.21)

if(TARGET vnm_terminal_surface::native_backend)
    return()
endif()

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(vnm_terminal_native_backend LANGUAGES CXX)
endif()

include(GNUInstallDirs)
include(FetchContent)
find_package(Qt6 6.12 REQUIRED COMPONENTS Core)
find_package(Threads REQUIRED)

set(surface_source "${CMAKE_CURRENT_LIST_DIR}/..")
include("${surface_source}/cmake/vnm_terminal_qt_posture.cmake")
vnm_terminal_validate_qt_posture(DIRECT_TARGETS Qt6::Core)

add_library(vnm_terminal_native_backend STATIC
    "${surface_source}/src/native_backend_io_core.cpp"
    "${surface_source}/src/interaction_trace.cpp"
    "${surface_source}/src/diagnostics/diagnostic_sink.cpp")
add_library(vnm_terminal_surface::native_backend ALIAS vnm_terminal_native_backend)
set_target_properties(vnm_terminal_native_backend PROPERTIES
    AUTOMOC OFF
    EXPORT_NAME native_backend)
target_compile_features(vnm_terminal_native_backend PUBLIC cxx_std_20)
target_include_directories(vnm_terminal_native_backend PUBLIC
    "$<BUILD_INTERFACE:${surface_source}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(vnm_terminal_native_backend PUBLIC Qt6::Core PRIVATE Threads::Threads)

if(WIN32)
    target_sources(vnm_terminal_native_backend PRIVATE "${surface_source}/src/windows_conpty_backend.cpp")
    target_compile_definitions(vnm_terminal_native_backend PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(vnm_terminal_native_backend PRIVATE psapi user32)
    include("${surface_source}/cmake/vnm_terminal_conpty_dependency.cmake")
endif()

if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    target_sources(vnm_terminal_native_backend PRIVATE
        "${surface_source}/src/posix_pty_backend.cpp"
        "${surface_source}/src/posix_terminal_process_owner.cpp")
    find_library(VNM_TERMINAL_PTY_UTIL_LIBRARY util)
    if(VNM_TERMINAL_PTY_UTIL_LIBRARY)
        target_link_libraries(vnm_terminal_native_backend PRIVATE ${VNM_TERMINAL_PTY_UTIL_LIBRARY})
    endif()
endif()

if(MSVC)
    target_compile_options(vnm_terminal_native_backend PRIVATE /FS)
endif()
option(VNM_TERMINAL_SANITIZE_ADDRESS "Build terminal code with AddressSanitizer" OFF)
if(VNM_TERMINAL_SANITIZE_ADDRESS)
    if(MSVC)
        target_compile_options(vnm_terminal_native_backend PRIVATE /fsanitize=address)
        target_compile_definitions(vnm_terminal_native_backend PRIVATE
            _DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION)
    else()
        target_compile_options(vnm_terminal_native_backend PRIVATE -fsanitize=address)
        target_link_options(vnm_terminal_native_backend PUBLIC -fsanitize=address)
    endif()
endif()

cmake_language(DEFER CALL vnm_terminal_validate_qt_link_interface vnm_terminal_native_backend)
