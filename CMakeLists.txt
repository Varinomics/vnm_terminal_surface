cmake_minimum_required(VERSION 3.21)

option(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY
    "Build diagnostic transcript capture/replay recorder, replay tool, and transcript tests"
    OFF)
option(VNM_TERMINAL_DISTRIBUTION_BUILD
    "Configure a distribution build; diagnostic transcript capture/replay must stay disabled"
    OFF)

if(VNM_TERMINAL_DISTRIBUTION_BUILD AND VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY)
    message(FATAL_ERROR
        "VNM_TERMINAL_DISTRIBUTION_BUILD=ON requires "
        "VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY=OFF")
endif()

project(vnm_terminal_surface LANGUAGES CXX VERSION 1.8.2)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)
include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

set(vnm_terminal_surface_build_testing_default OFF)
if(PROJECT_IS_TOP_LEVEL)
    set(vnm_terminal_surface_build_testing_default ON)
endif()

option(VNM_TERMINAL_SURFACE_BUILD_TESTING
    "Build vnm_terminal_surface tests"
    ${vnm_terminal_surface_build_testing_default})
option(VNM_TERMINAL_SURFACE_BUILD_FULL
    "Build the process/session/input-owning vnm_terminal_surface target"
    ON)
option(VNM_TERMINAL_BUILD_REQUIRED_READINESS "Build vnm_terminal_surface readiness validation gates" OFF)
option(VNM_TERMINAL_BUILD_BENCHMARKS "Build vnm_terminal_surface benchmark executables" OFF)
option(VNM_TERMINAL_BUILD_BROWSER_BACKEND "Build the native browser terminal backend companion" OFF)
option(VNM_TERMINAL_ENABLE_PROFILING "Compile vnm_terminal_surface profile scope instrumentation" OFF)
option(VNM_TERMINAL_SANITIZE_ADDRESS
    "Build vnm_terminal_surface and its tests with AddressSanitizer (our code only, not Qt/FetchContent deps)"
    OFF)
option(VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER
    "Build the MSDF text renderer"
    ON)
set(VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS OFF CACHE BOOL
    "Require installed vnm_msdf_text LCD and enabled atlas components.")
set(VNM_TERMINAL_MSDF_TEXT_RENDERER_SOURCE_DIR "" CACHE PATH
    "Optional vnm_msdf_text source checkout used by the MSDF text renderer.")
set(VNM_QT_DISPATCH_SOURCE_DIR "" CACHE PATH
    "Optional path to a local vnm_qt_dispatch source checkout.")

mark_as_advanced(
    VNM_TERMINAL_MSDF_TEXT_RENDERER_SOURCE_DIR
    VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS
)
if(VNM_TERMINAL_DISTRIBUTION_BUILD AND
    VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER AND
    NOT VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS)
    message(FATAL_ERROR
        "VNM_TERMINAL_DISTRIBUTION_BUILD with MSDF requires "
        "VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS=ON and a packaged "
        "vnm_msdf_text.")
endif()
if(VNM_TERMINAL_BUILD_REQUIRED_READINESS AND NOT VNM_TERMINAL_BUILD_BENCHMARKS)
    set(VNM_TERMINAL_BUILD_BENCHMARKS ON)
endif()
if(VNM_TERMINAL_BUILD_REQUIRED_READINESS AND NOT VNM_TERMINAL_ENABLE_PROFILING)
    set(VNM_TERMINAL_ENABLE_PROFILING ON)
endif()

set(vnm_terminal_surface_testing_enabled OFF)
if(BUILD_TESTING AND VNM_TERMINAL_SURFACE_BUILD_TESTING AND
    VNM_TERMINAL_SURFACE_BUILD_FULL)
    set(vnm_terminal_surface_testing_enabled ON)
endif()

if(VNM_TERMINAL_BUILD_REQUIRED_READINESS AND NOT vnm_terminal_surface_testing_enabled)
    message(FATAL_ERROR
        "VNM_TERMINAL_BUILD_REQUIRED_READINESS requires BUILD_TESTING=ON and "
        "VNM_TERMINAL_SURFACE_BUILD_TESTING=ON")
endif()

set(vnm_terminal_qt_components
    Core
    Gui
    Quick
    QuickPrivate
    GuiPrivate
)

find_package(Qt6 6.12 REQUIRED COMPONENTS ${vnm_terminal_qt_components})
include(cmake/vnm_terminal_qt_posture.cmake)

if(VNM_TERMINAL_SURFACE_BUILD_FULL AND
    NOT TARGET vnm_qt_dispatch::vnm_qt_dispatch)
    if(VNM_QT_DISPATCH_SOURCE_DIR)
        if(NOT EXISTS "${VNM_QT_DISPATCH_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR
                "VNM_QT_DISPATCH_SOURCE_DIR does not contain a "
                "vnm_qt_dispatch CMakeLists.txt:\n"
                "  ${VNM_QT_DISPATCH_SOURCE_DIR}")
        endif()
        FetchContent_Declare(vnm_terminal_surface_qt_dispatch
            SOURCE_DIR "${VNM_QT_DISPATCH_SOURCE_DIR}"
            BINARY_DIR
                "${CMAKE_BINARY_DIR}/_deps/vnm_qt_dispatch-build")
    else()
        FetchContent_Declare(vnm_terminal_surface_qt_dispatch
            GIT_REPOSITORY
                "https://github.com/Varinomics/vnm_qt_dispatch.git"
            GIT_TAG master
            GIT_SHALLOW FALSE
            BINARY_DIR
                "${CMAKE_BINARY_DIR}/_deps/vnm_qt_dispatch-build")
    endif()
    FetchContent_MakeAvailable(vnm_terminal_surface_qt_dispatch)
endif()

if(VNM_TERMINAL_SURFACE_BUILD_FULL AND
    NOT TARGET vnm_qt_dispatch::vnm_qt_dispatch)
    message(FATAL_ERROR
        "vnm_qt_dispatch target is unavailable after dependency discovery.")
endif()

# The renderer's default monospace face comes from the vnm_fonts registry. The
# derivative intentionally retains its exact published unmarked family name,
# "Ubuntu Sans Mono derivative vnm"; consumers use the family returned by the
# registry rather than spelling a local fallback. It is added by several
# dependency paths during one configure, so it guards its own repeated inclusion.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/vnm_cmake_dependency.cmake")
vnm_acquire_owned_dependency(NAME vnm_fonts
    GIT_REPOSITORY https://github.com/Varinomics/vnm_fonts.git
    TARGET vnm::fonts)

if(COMMAND vnm_fonts_install_package)
    vnm_fonts_install_package()
endif()

# The nested package smoke configures this project again from its own source
# tree. Hand it the checkout this configure resolved so it neither refetches
# vnm_fonts nor needs the network.
set(vnm_terminal_surface_fonts_source_dir "")
get_target_property(vnm_terminal_surface_fonts_imported vnm::fonts IMPORTED)
if(NOT vnm_terminal_surface_fonts_imported)
    get_target_property(vnm_terminal_surface_fonts_source_dir vnm::fonts SOURCE_DIR)
endif()

set(vnm_terminal_qt_targets
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
)

vnm_terminal_validate_qt_posture(DIRECT_TARGETS
    ${vnm_terminal_qt_targets}
)

set(VNM_TERMINAL_SURFACE_QT_PRIVATE_API_VERSION_MAJOR "${Qt6_VERSION_MAJOR}")
set(VNM_TERMINAL_SURFACE_QT_PRIVATE_API_VERSION_MINOR "${Qt6_VERSION_MINOR}")
set(VNM_TERMINAL_SURFACE_FULL_TARGET_AVAILABLE
    "${VNM_TERMINAL_SURFACE_BUILD_FULL}")
add_library(vnm_terminal_process_owner_contract INTERFACE)
add_library(vnm_terminal_surface::process_owner_contract ALIAS vnm_terminal_process_owner_contract)
set_target_properties(vnm_terminal_process_owner_contract PROPERTIES EXPORT_NAME process_owner_contract)
target_compile_features(vnm_terminal_process_owner_contract INTERFACE cxx_std_20)
target_include_directories(vnm_terminal_process_owner_contract INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

set(VNM_MSDF_TEXT_BUILD_QT_LCD ON CACHE BOOL "" FORCE)
option(VNM_TERMINAL_QSG_ATLAS_ENABLE_MSDF_TEXT
    "Make vnm_msdf_text available to the qsg atlas test executable." ON)
set(vnm_terminal_msdf_atlas_required ${VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER})
if(vnm_terminal_surface_testing_enabled AND VNM_TERMINAL_QSG_ATLAS_ENABLE_MSDF_TEXT)
    set(vnm_terminal_msdf_atlas_required ON)
endif()
if(vnm_terminal_msdf_atlas_required)
    set(VNM_MSDF_TEXT_BUILD_ATLAS ON CACHE BOOL "" FORCE)
elseif(NOT DEFINED VNM_MSDF_TEXT_BUILD_ATLAS AND NOT VNM_MSDF_TEXT_BUILD_RHI)
    set(VNM_MSDF_TEXT_BUILD_ATLAS OFF CACHE BOOL "")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/vnm_terminal_msdf_text_dependency.cmake")
vnm_terminal_msdf_text_make_available(
    vnm_terminal_msdf_text_renderer_enabled
    CONTEXT "vnm_terminal_surface"
    REQUIRED_BY "LCD display resolution"
    SOURCE_DIR_VAR VNM_TERMINAL_MSDF_TEXT_RENDERER_SOURCE_DIR
    USE_SYSTEM_LIBS "${VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS}")
get_target_property(vnm_terminal_msdf_text_package_dependency vnm_msdf_text::qt_lcd IMPORTED)
set(vnm_terminal_lcd_contract_link vnm_msdf_text::lcd_contract)
set(vnm_terminal_qt_lcd_link vnm_msdf_text::qt_lcd)
if(NOT vnm_terminal_msdf_text_package_dependency)
    set(vnm_terminal_lcd_contract_link "$<BUILD_INTERFACE:vnm_msdf_text::lcd_contract>")
    set(vnm_terminal_qt_lcd_link "$<BUILD_INTERFACE:vnm_msdf_text::qt_lcd>")
endif()

set(vnm_terminal_surface_renderer_sources
    include/vnm_terminal/terminal_canvas_appearance.h
    src/terminal_canvas_appearance.cpp
    src/terminal_color_scheme.cpp
    src/terminal_content_tail_projection.cpp
    include/vnm_terminal/internal/terminal_content_tail_projection.h
    include/vnm_terminal/internal/cell_stable_shaping.h
    include/vnm_terminal/internal/hierarchical_profiler.h
    include/vnm_terminal/internal/ime_contract.h
    include/vnm_terminal/internal/metrics_contract.h
    include/vnm_terminal/internal/qsg_atlas_font_bytes.h
    include/vnm_terminal/internal/qsg_atlas_renderer.h
    include/vnm_terminal/internal/qsg_atlas_warm_set.h
    include/vnm_terminal/internal/qsg_terminal_render_frame.h
    include/vnm_terminal/internal/qsg_terminal_renderer.h
    include/vnm_terminal/internal/qt_grid_metrics_provider.h
    include/vnm_terminal/internal/qt_window_metrics.h
    include/vnm_terminal/internal/render_snapshot.h
    include/vnm_terminal/internal/selection_contract.h
    include/vnm_terminal/internal/terminal_graphic_geometry.h
    include/vnm_terminal/internal/terminal_hyperlink.h
    include/vnm_terminal/internal/terminal_render_cell_text.h
    include/vnm_terminal/internal/terminal_style.h
    include/vnm_terminal/internal/unicode_width.h
    include/vnm_terminal/internal/unicode_width_tables.h
    include/vnm_terminal/internal/vnm_terminal_font.h
    include/vnm_terminal/internal/vnm_terminal_canvas_render_bridge.h
    include/vnm_terminal/internal/viewport_contract.h
    include/vnm_terminal/font_metrics.h
    include/vnm_terminal/process_cpu_time.h
    include/vnm_terminal/terminal_canvas_frame.h
    include/vnm_terminal/terminal_touch_selection.h
    include/vnm_terminal/terminal_mouse_input.h
    include/vnm_terminal/terminal_touch_selection_codec.h
    include/vnm_terminal/internal/terminal_touch_controller.h
    include/vnm_terminal/internal/terminal_mouse_input.h
    include/vnm_terminal/terminal_renderer_surface_format.h
    include/vnm_terminal/vnm_terminal_canvas.h
    src/qsg_atlas_font_bytes.cpp
    src/qsg_atlas_renderer.cpp
    src/qsg_terminal_renderer.cpp
    src/qt_grid_metrics_provider.cpp
    src/font_metrics.cpp
    src/metrics_contract.cpp
    src/terminal_renderer_surface_format.cpp
    src/unicode_width_tables.cpp
    src/vnm_terminal_font.cpp
    src/vnm_terminal_canvas.cpp
    src/terminal_touch_controller.cpp
)

add_library(vnm_terminal_surface_renderer STATIC
    ${vnm_terminal_surface_renderer_sources}
)

qt_add_resources(vnm_terminal_surface_renderer_resource_sources
    resources/vnm_terminal_surface.qrc
)

target_sources(vnm_terminal_surface_renderer PRIVATE
    ${vnm_terminal_surface_renderer_resource_sources}
)

target_include_directories(vnm_terminal_surface_renderer PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_compile_features(vnm_terminal_surface_renderer PUBLIC cxx_std_20)

target_link_libraries(vnm_terminal_surface_renderer PUBLIC
    ${vnm_terminal_qt_targets}
    ${vnm_terminal_lcd_contract_link}
)

target_link_libraries(vnm_terminal_surface_renderer PRIVATE
    Qt6::GuiPrivate
    Qt6::QuickPrivate
    vnm::fonts
)

target_compile_definitions(vnm_terminal_surface_renderer PUBLIC
    VNM_TERMINAL_PROFILING_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_PROFILING}>
)

target_compile_definitions(vnm_terminal_surface_renderer PRIVATE
    VNM_TERMINAL_MSDF_TEXT_RENDERER_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER}>
)

if(WIN32)
    target_link_libraries(vnm_terminal_surface_renderer PRIVATE
        dwrite
    )
endif()

if(MSVC)
    target_compile_options(vnm_terminal_surface_renderer PRIVATE
        /FS
    )
endif()

if(VNM_TERMINAL_SANITIZE_ADDRESS)
    if(MSVC)
        target_compile_options(vnm_terminal_surface_renderer PRIVATE /fsanitize=address)
        target_compile_definitions(vnm_terminal_surface_renderer PRIVATE
            _DISABLE_VECTOR_ANNOTATION
            _DISABLE_STRING_ANNOTATION
        )
    else()
        target_compile_options(vnm_terminal_surface_renderer PRIVATE -fsanitize=address)
        target_link_options(vnm_terminal_surface_renderer PUBLIC -fsanitize=address)
    endif()
endif()

cmake_language(DEFER CALL
    vnm_terminal_validate_qt_link_interface
    vnm_terminal_surface_renderer)

add_library(
    vnm_terminal_surface::vnm_terminal_surface_renderer
    ALIAS
    vnm_terminal_surface_renderer)

if(VNM_TERMINAL_SURFACE_BUILD_FULL)

find_package(Threads REQUIRED)

add_library(vnm_terminal_surface STATIC
    include/vnm_terminal/backend_output_capture.h
    include/vnm_terminal/internal/backend_output_capture_writer.h
    include/vnm_terminal/internal/backend_contract.h
    include/vnm_terminal/internal/csi_parameter_parsing.h
    include/vnm_terminal/internal/ime_contract.h
    include/vnm_terminal/internal/interaction_trace.h
    include/vnm_terminal/internal/metrics_contract.h
    include/vnm_terminal/internal/metrics_json_writers.h
    include/vnm_terminal/internal/msdf_availability_work.h
    include/vnm_terminal/internal/qt_window_metrics.h
    include/vnm_terminal/internal/parser_action.h
    include/vnm_terminal/internal/profile_text_writers.h
    include/vnm_terminal/internal/render_snapshot.h
    include/vnm_terminal/internal/selection_contract.h
    include/vnm_terminal/internal/session_contract.h
    include/vnm_terminal/internal/terminal_ascii_cell_text.h
    include/vnm_terminal/internal/terminal_canvas_fixture_contract.h
    include/vnm_terminal/internal/terminal_history_ring.h
    include/vnm_terminal/internal/terminal_history_row_record_codec.h
    include/vnm_terminal/internal/sixel_decoder.h
    include/vnm_terminal/internal/terminal_byte_stream_parser.h
    include/vnm_terminal/internal/terminal_input_mode.h
    include/vnm_terminal/internal/terminal_input_encoder.h
    include/vnm_terminal/internal/terminal_public_projection.h
    include/vnm_terminal/internal/terminal_repaint_recovery.h
    include/vnm_terminal/internal/terminal_resize_controller.h
    include/vnm_terminal/internal/terminal_render_cell_text.h
    include/vnm_terminal/internal/terminal_screen_model.h
    include/vnm_terminal/internal/terminal_search.h
    include/vnm_terminal/internal/terminal_session.h
    include/vnm_terminal/internal/terminal_transcript.h
    include/vnm_terminal/internal/terminal_style.h
    include/vnm_terminal/internal/utf8_scan.h
    include/vnm_terminal/internal/unicode_width.h
    include/vnm_terminal/internal/unicode_width_tables.h
    include/vnm_terminal/internal/viewport_contract.h
    include/vnm_terminal/internal/wheel_gesture.h
    include/vnm_terminal/internal/vnm_terminal_surface_render_bridge.h
    include/vnm_terminal/internal/posix_pty_backend.h
    include/vnm_terminal/internal/windows_conpty_backend.h
    include/vnm_terminal/diagnostics/metrics_json.h
    include/vnm_terminal/diagnostics/profile_text.h
    include/vnm_terminal/diagnostics/diagnostic_sink.h
    include/vnm_terminal/font_metrics.h
    include/vnm_terminal/terminal_canvas_frame.h
    include/vnm_terminal/terminal_canvas_export.h
    include/vnm_terminal/terminal_message_submission.h
    include/vnm_terminal/terminal_process_owner.h
    include/vnm_terminal/windows_terminal_lifecycle.h
    include/vnm_terminal/keyboard_modifiers.h
    include/vnm_terminal/vnm_terminal_surface.h
    src/native_backend_cleanup_owner.h
    src/backend_output_capture.cpp
    src/diagnostics/metric_descriptor.h
    src/diagnostics/atlas_metric_descriptors.h
    src/diagnostics/metrics_json.cpp
    src/diagnostics/diagnostic_sink.cpp
    src/diagnostics/profile_text.cpp
    src/interaction_trace.cpp
    src/terminal_history_ring.cpp
    src/terminal_history_row_record_codec.cpp
    src/terminal_input_encoder.cpp
    src/terminal_public_projection.cpp
    src/terminal_repaint_recovery.cpp
    src/terminal_resize_controller.cpp
    src/terminal_session.cpp
    src/terminal_session_touch_selection.cpp
    src/sixel_decoder.cpp
    src/terminal_byte_stream_parser.cpp
    src/terminal_canvas_export.cpp
    src/terminal_screen_model.cpp
    src/terminal_screen_model_snapshot.cpp
    src/terminal_search.cpp
    src/native_backend_io_core.cpp
    src/selection_contract.cpp
    src/session_contract.cpp
    src/viewport_contract.cpp
    src/vnm_terminal_surface.cpp
    src/wheel_gesture.cpp
)

if(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY)
    target_sources(vnm_terminal_surface PRIVATE
        src/terminal_transcript.cpp
    )
else()
    target_sources(vnm_terminal_surface PRIVATE
        src/terminal_transcript_disabled.cpp
    )
endif()

if(WIN32)
    target_sources(vnm_terminal_surface PRIVATE
        src/windows_conpty_backend.cpp
    )
    include(cmake/vnm_terminal_conpty_dependency.cmake)
    target_compile_definitions(vnm_terminal_surface PRIVATE
        _WIN32_WINNT=0x0A00
        WINVER=0x0A00)
    # Windows system APIs used by font discovery, clipboard, process observations,
    # and audible bell support.
    target_link_libraries(vnm_terminal_surface PRIVATE
        dwrite
        ole32
        psapi
        user32
    )
endif()

if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    target_sources(vnm_terminal_surface PRIVATE
        src/posix_pty_backend.cpp
        src/posix_terminal_process_owner.cpp
        src/posix_terminal_process_owner.h
    )
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(vnm_terminal_surface PRIVATE src/linux_terminal_foreground_custody.h)
endif()

target_include_directories(vnm_terminal_surface PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(vnm_terminal_surface PUBLIC
    ${vnm_terminal_qt_targets}
    vnm_terminal_surface::vnm_terminal_surface_renderer
)

target_link_libraries(vnm_terminal_surface PRIVATE
    Threads::Threads
    Qt6::GuiPrivate
    Qt6::QuickPrivate
    ${vnm_terminal_qt_lcd_link}
    vnm_qt_dispatch::vnm_qt_dispatch
)

target_compile_definitions(vnm_terminal_surface PUBLIC
    VNM_TERMINAL_PROFILING_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_PROFILING}>
)

target_compile_definitions(vnm_terminal_surface PRIVATE
    VNM_TERMINAL_MSDF_TEXT_RENDERER_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER}>
    VNM_TERMINAL_TRANSCRIPT_CAPTURE_REPLAY_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY}>
)

endif()

if(VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER)
    get_target_property(
        vnm_terminal_msdf_text_package_dependency
        vnm_msdf_text::vnm_msdf_text
        IMPORTED)
    if(vnm_terminal_msdf_text_package_dependency)
        target_link_libraries(vnm_terminal_surface_renderer PRIVATE
            vnm_msdf_text::vnm_msdf_text
        )
    else()
        target_link_libraries(vnm_terminal_surface_renderer PRIVATE
            "$<BUILD_INTERFACE:vnm_msdf_text::vnm_msdf_text>"
        )
    endif()
endif()

if(VNM_TERMINAL_SURFACE_BUILD_FULL AND MSVC)
    target_compile_options(vnm_terminal_surface PRIVATE
        /FS
    )
endif()

if(VNM_TERMINAL_SURFACE_BUILD_FULL AND VNM_TERMINAL_SANITIZE_ADDRESS)
    if(MSVC)
        target_compile_options(vnm_terminal_surface PRIVATE /fsanitize=address)
        # Qt and the graphics dependencies are not instrumented, so retain the
        # matching string/vector annotation policy across those boundaries.
        target_compile_definitions(vnm_terminal_surface PRIVATE
            _DISABLE_VECTOR_ANNOTATION
            _DISABLE_STRING_ANNOTATION
        )
    else()
        target_compile_options(vnm_terminal_surface PRIVATE -fsanitize=address)
        target_link_options(vnm_terminal_surface PUBLIC -fsanitize=address)
    endif()
endif()

if(VNM_TERMINAL_SURFACE_BUILD_FULL AND
    CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    find_library(VNM_TERMINAL_PTY_UTIL_LIBRARY util)
    if(VNM_TERMINAL_PTY_UTIL_LIBRARY)
        target_link_libraries(vnm_terminal_surface PRIVATE
            ${VNM_TERMINAL_PTY_UTIL_LIBRARY}
        )
    endif()
endif()

if(VNM_TERMINAL_SURFACE_BUILD_FULL)
    cmake_language(DEFER CALL vnm_terminal_validate_qt_link_interface vnm_terminal_surface)
    add_library(vnm_terminal_surface::vnm_terminal_surface ALIAS vnm_terminal_surface)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # FreeType is statically linked into consumers through vnm_msdf_text/msdfgen.
    # Without this, a consumer executable exports those FreeType symbols from its
    # dynamic symbol table and interposes Qt's system FreeType (Qt's font engine on
    # X11/Wayland), corrupting Qt glyph loading (FT_Load_Glyph err=7) and breaking
    # glyph rasterization. Exclude static-archive symbols from consumers' dynamic
    # exports so Qt keeps using its own FreeType.
    target_link_options(vnm_terminal_surface_renderer INTERFACE "-Wl,--exclude-libs,ALL")
endif()

set(vnm_terminal_surface_install_targets
    vnm_terminal_surface_renderer
    vnm_terminal_process_owner_contract
)
if(VNM_TERMINAL_SURFACE_BUILD_FULL)
    list(APPEND vnm_terminal_surface_install_targets
        vnm_terminal_surface
    )
endif()

install(TARGETS
    ${vnm_terminal_surface_install_targets}
    EXPORT vnm_terminal_surfaceTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

if(NOT vnm_terminal_msdf_text_package_dependency)
    install(CODE [[
        message(FATAL_ERROR
            "Installing vnm_terminal_surface requires packaged LCD components from "
            "vnm_msdf_text. Reconfigure with "
            "-DVNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS=ON and provide "
            "vnm_msdf_text_DIR or CMAKE_PREFIX_PATH.")
    ]])
endif()

install(FILES
    include/vnm_terminal/terminal_process_owner.h
    include/vnm_terminal/windows_terminal_lifecycle.h
    include/vnm_terminal/process_cpu_time.h
    include/vnm_terminal/process_snapshot.h
    include/vnm_terminal/terminal_canvas_appearance.h
    include/vnm_terminal/terminal_canvas_frame.h
    include/vnm_terminal/terminal_touch_selection.h
    include/vnm_terminal/terminal_mouse_input.h
    include/vnm_terminal/terminal_touch_selection_codec.h
    include/vnm_terminal/terminal_renderer_surface_format.h
    include/vnm_terminal/vnm_terminal_canvas.h
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vnm_terminal"
)

if(VNM_TERMINAL_SURFACE_BUILD_FULL)
    install(FILES
        include/vnm_terminal/backend_output_capture.h
        include/vnm_terminal/font_metrics.h
        include/vnm_terminal/keyboard_modifiers.h
        include/vnm_terminal/terminal_canvas_export.h
        include/vnm_terminal/terminal_message_submission.h
        include/vnm_terminal/vnm_terminal_surface.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vnm_terminal"
    )

    install(FILES
        include/vnm_terminal/diagnostics/diagnostic_sink.h
        include/vnm_terminal/diagnostics/metrics_json.h
        include/vnm_terminal/diagnostics/profile_text.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vnm_terminal/diagnostics"
    )
endif()

install(FILES
    LICENSE
    THIRD_PARTY_NOTICES.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/vnm_terminal_surface"
)

install(EXPORT vnm_terminal_surfaceTargets
    NAMESPACE vnm_terminal_surface::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/vnm_terminal_surface"
)

configure_package_config_file(
    cmake/vnm_terminal_surfaceConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/vnm_terminal_surfaceConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/vnm_terminal_surface"
    PATH_VARS CMAKE_INSTALL_DATADIR
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/vnm_terminal_surfaceConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY ExactVersion
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/vnm_terminal_surfaceConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/vnm_terminal_surfaceConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/vnm_terminal_surface"
)

add_executable(vnm_terminal_canvas_fixture
    tools/terminal_canvas_fixture/terminal_canvas_fixture.cpp
)

set_target_properties(vnm_terminal_canvas_fixture PROPERTIES
    AUTOMOC OFF
)

target_include_directories(vnm_terminal_canvas_fixture PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(vnm_terminal_surface_testing_enabled AND VNM_TERMINAL_SANITIZE_ADDRESS AND MSVC)
    get_filename_component(vnm_terminal_msvc_runtime_dir
        "${CMAKE_CXX_COMPILER}"
        DIRECTORY)
    set(vnm_terminal_asan_runtime
        "${vnm_terminal_msvc_runtime_dir}/clang_rt.asan_dynamic-x86_64.dll")
    if(NOT EXISTS "${vnm_terminal_asan_runtime}")
        message(FATAL_ERROR
            "MSVC AddressSanitizer runtime was not found beside ${CMAKE_CXX_COMPILER}")
    endif()

    # Exact-environment tests intentionally omit host PATH. Deploy the runtime
    # beside the instrumented child fixture so Windows resolves its dependency
    # without weakening the environment snapshot contract.
    add_custom_command(TARGET vnm_terminal_canvas_fixture POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${vnm_terminal_asan_runtime}"
            "$<TARGET_FILE_DIR:vnm_terminal_canvas_fixture>"
        VERBATIM)

    set(vnm_terminal_asan_debug_runtime
        "${vnm_terminal_msvc_runtime_dir}/clang_rt.asan_dbg_dynamic-x86_64.dll")
    if(EXISTS "${vnm_terminal_asan_debug_runtime}")
        add_custom_command(TARGET vnm_terminal_canvas_fixture POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${vnm_terminal_asan_debug_runtime}"
                "$<TARGET_FILE_DIR:vnm_terminal_canvas_fixture>"
            VERBATIM)
    endif()
endif()

if(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY)
    add_executable(vnm_terminal_transcript_replay
        tools/transcript_replay/terminal_transcript_replay.cpp
    )

    target_link_libraries(vnm_terminal_transcript_replay PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_transcript_replay PROPERTIES
        AUTOMOC OFF
    )

    if(WIN32)
        vnm_terminal_deploy_conpty(vnm_terminal_transcript_replay)
        add_custom_command(TARGET vnm_terminal_transcript_replay POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                $<TARGET_RUNTIME_DLLS:vnm_terminal_transcript_replay>
                $<TARGET_FILE_DIR:vnm_terminal_transcript_replay>
            COMMAND_EXPAND_LISTS
        )
    endif()
endif()

if(VNM_TERMINAL_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(VNM_TERMINAL_BUILD_BROWSER_BACKEND)
    if(NOT VNM_TERMINAL_SURFACE_BUILD_FULL)
        message(FATAL_ERROR "The browser backend requires VNM_TERMINAL_SURFACE_BUILD_FULL=ON")
    endif()
    add_executable(browser_terminal_backend examples/browser_terminal/native_backend.cpp)
    target_link_libraries(browser_terminal_backend PRIVATE vnm_terminal_surface::vnm_terminal_surface)
    set_target_properties(browser_terminal_backend PROPERTIES AUTOMOC OFF)
    if(WIN32)
        vnm_terminal_deploy_conpty(browser_terminal_backend)
        add_custom_command(TARGET browser_terminal_backend POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                $<TARGET_RUNTIME_DLLS:browser_terminal_backend>
                $<TARGET_FILE_DIR:browser_terminal_backend>
            COMMAND_EXPAND_LISTS)
    endif()
    if(vnm_terminal_surface_testing_enabled AND (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
        find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
        add_test(NAME vnm_terminal_browser_native_bridge
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/browser_terminal/native_bridge_tests.py"
                --backend "$<TARGET_FILE:browser_terminal_backend>")
        set_tests_properties(vnm_terminal_browser_native_bridge PROPERTIES
            TIMEOUT 90 LABELS "browser;backend;transport")
    endif()
endif()

if(vnm_terminal_surface_testing_enabled)
    target_compile_definitions(vnm_terminal_surface PRIVATE
        VNM_TERMINAL_CAPTURE_TEST_HOOKS=1
    )
    add_subdirectory(tests)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/more_tests/CMakeLists.txt")
        add_subdirectory(more_tests)
    endif()
endif()
