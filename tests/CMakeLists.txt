include("${PROJECT_SOURCE_DIR}/cmake/vnm_cmake_dependency.cmake")
vnm_write_toolchain_context("${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake")
add_test(NAME vnm_terminal_conpty_source_package
    COMMAND "${CMAKE_COMMAND}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}/conpty_source_package"
        "-Dhelper=${PROJECT_SOURCE_DIR}/cmake/vnm_terminal_conpty_source.cmake"
        -P "${PROJECT_SOURCE_DIR}/tests/conpty_package/verify_source_package.cmake")
set_tests_properties(vnm_terminal_conpty_source_package PROPERTIES LABELS "package" TIMEOUT 30)
add_test(NAME vnm_terminal_surface_source_package_argument_transport
    COMMAND "${CMAKE_COMMAND}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dtest_root=${CMAKE_CURRENT_BINARY_DIR}/package_argument_transport"
        "-Ddriver=${PROJECT_SOURCE_DIR}/cmake/prepare_source_package.cmake"
        -P "${PROJECT_SOURCE_DIR}/tests/package_smoke/expect_source_package_arguments.cmake")
set_tests_properties(vnm_terminal_surface_source_package_argument_transport PROPERTIES
    LABELS "package;posture" TIMEOUT 120)
set(vnm_package_dependency_context "${CMAKE_CURRENT_BINARY_DIR}/package-dependencies.cmake")
file(WRITE "${vnm_package_dependency_context}"
    "set(CMAKE_PREFIX_PATH [==[${CMAKE_PREFIX_PATH}]==] CACHE STRING \"\" FORCE)\n")
foreach(package IN ITEMS vnm_msdf_text Freetype msdfgen Qt6)
    if(${package}_DIR AND NOT "${${package}_DIR}" MATCHES "-NOTFOUND$")
        file(APPEND "${vnm_package_dependency_context}"
            "set(${package}_DIR [==[${${package}_DIR}]==] CACHE PATH \"\" FORCE)\n")
    endif()
endforeach()

set(vnm_package_source_targets vnm::fonts vnm_qt_dispatch::vnm_qt_dispatch)
set(vnm_package_source_variables FETCHCONTENT_SOURCE_DIR_VNM_FONTS VNM_QT_DISPATCH_SOURCE_DIR)
foreach(target source_variable IN ZIP_LISTS vnm_package_source_targets vnm_package_source_variables)
    get_target_property(imported ${target} IMPORTED)
    if(NOT imported)
        get_target_property(source_directory ${target} SOURCE_DIR)
        file(APPEND "${vnm_package_dependency_context}"
            "set(${source_variable} [==[${source_directory}]==] CACHE PATH \"\" FORCE)\n")
    endif()
endforeach()
if(FETCHCONTENT_SOURCE_DIR_VNM_CMAKE)
    file(APPEND "${vnm_package_dependency_context}"
        "set(FETCHCONTENT_SOURCE_DIR_VNM_CMAKE [==[${FETCHCONTENT_SOURCE_DIR_VNM_CMAKE}]==] CACHE PATH \"\" FORCE)\n")
endif()

set(vnm_package_binary_dir "${CMAKE_BINARY_DIR}")
if(NOT vnm_terminal_msdf_text_package_dependency)
    get_target_property(vnm_package_msdf_source vnm_msdf_text::lcd_contract SOURCE_DIR)
    set(vnm_source_package_root "${CMAKE_BINARY_DIR}/package_smoke/source_package")
    set(vnm_package_binary_dir "${vnm_source_package_root}/surface-build")
    set(vnm_prepared_package_context "${vnm_source_package_root}/dependencies.cmake")
    add_test(NAME vnm_terminal_surface_prepare_source_package
        COMMAND "${CMAKE_COMMAND}"
            "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
            "-DVNM_PACKAGE_DEPENDENCY_CONTEXT=${vnm_package_dependency_context}"
            "-Dmsdf_source_dir=${vnm_package_msdf_source}"
            "-Dproducer_source_dir=${PROJECT_SOURCE_DIR}"
            "-Dpackage_root=${vnm_source_package_root}"
            "-Dpackage_binary_dir=${vnm_package_binary_dir}"
            "-Dpackage_context=${vnm_prepared_package_context}"
            "-Dinstall_config=$<CONFIG>"
            -P "${PROJECT_SOURCE_DIR}/cmake/prepare_source_package.cmake")
    set_tests_properties(vnm_terminal_surface_prepare_source_package PROPERTIES
        FIXTURES_SETUP vnm_surface_package
        LABELS "package;posture"
        TIMEOUT 600)
    set(vnm_package_dependency_context "${vnm_prepared_package_context}")
endif()

set(vnm_terminal_qsg_atlas_report_timeout_seconds 240)

if(WIN32)
    set(vnm_terminal_qt_runtime_path
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>$<SEMICOLON>$ENV{PATH}")
elseif(APPLE)
    set(vnm_terminal_qt_runtime_path
        "DYLD_LIBRARY_PATH=$<TARGET_FILE_DIR:Qt6::Core>:$ENV{DYLD_LIBRARY_PATH}")
else()
    set(vnm_terminal_qt_runtime_path
        "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:Qt6::Core>:$ENV{LD_LIBRARY_PATH}")
endif()

find_package(Qt6Gui 6.12 REQUIRED COMPONENTS QOffscreenIntegrationPlugin)
find_package(Threads REQUIRED)

add_executable(vnm_terminal_native_backend_cleanup_owner_tests
    native_backend_cleanup_owner_tests.cpp)
set_target_properties(vnm_terminal_native_backend_cleanup_owner_tests PROPERTIES AUTOMOC OFF)
target_include_directories(vnm_terminal_native_backend_cleanup_owner_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vnm_terminal_native_backend_cleanup_owner_tests PRIVATE Threads::Threads)
add_test(NAME vnm_terminal_native_backend_cleanup_owner_tests
    COMMAND vnm_terminal_native_backend_cleanup_owner_tests)
set_tests_properties(vnm_terminal_native_backend_cleanup_owner_tests PROPERTIES
    TIMEOUT 30 LABELS "native;shutdown;custody")

add_executable(vnm_terminal_bounded_render_retry_tests bounded_render_retry_tests.cpp)
set_target_properties(vnm_terminal_bounded_render_retry_tests PROPERTIES AUTOMOC OFF)
target_include_directories(vnm_terminal_bounded_render_retry_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vnm_terminal_bounded_render_retry_tests PRIVATE Threads::Threads)
add_test(NAME vnm_terminal_bounded_render_retry_tests COMMAND vnm_terminal_bounded_render_retry_tests)
set_tests_properties(vnm_terminal_bounded_render_retry_tests PROPERTIES TIMEOUT 10 LABELS "qsg;retry")


if(UNIX)
    add_executable(vnm_terminal_posix_owner_launch_tests
        posix_terminal_process_owner/launch_tests.cpp
        "${PROJECT_SOURCE_DIR}/src/posix_terminal_process_owner.cpp")
    set_target_properties(vnm_terminal_posix_owner_launch_tests PROPERTIES AUTOMOC OFF)
    target_include_directories(vnm_terminal_posix_owner_launch_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
    target_compile_options(vnm_terminal_posix_owner_launch_tests PRIVATE
        -include "${CMAKE_CURRENT_SOURCE_DIR}/posix_terminal_process_owner/launch_syscalls.h")
    target_link_libraries(vnm_terminal_posix_owner_launch_tests PRIVATE Threads::Threads)
    set(owner_launch_cases master slave signal fork_failure)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND owner_launch_cases pipe)
        target_link_libraries(vnm_terminal_posix_owner_launch_tests PRIVATE util)
    elseif(APPLE)
        list(APPEND owner_launch_cases pipe pipe_exec_event pipe_exited pipe_rejected pipe_signal)
    endif()
    foreach(scenario IN LISTS owner_launch_cases)
        add_test(NAME vnm_terminal_posix_owner_launch_${scenario}
            COMMAND vnm_terminal_posix_owner_launch_tests "${scenario}")
        set_tests_properties(vnm_terminal_posix_owner_launch_${scenario} PROPERTIES
            TIMEOUT 30 LABELS "native;shutdown;custody;pty")
    endforeach()

    add_executable(vnm_terminal_posix_pty_foreground_custody_tests
        posix_pty_foreground_custody_tests.cpp)
    set_target_properties(vnm_terminal_posix_pty_foreground_custody_tests PROPERTIES AUTOMOC OFF)
    target_include_directories(vnm_terminal_posix_pty_foreground_custody_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(vnm_terminal_posix_pty_foreground_custody_tests PRIVATE Threads::Threads)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(vnm_terminal_posix_pty_foreground_custody_tests PRIVATE util)
    endif()
    add_test(NAME vnm_terminal_posix_pty_foreground_custody_tests
        COMMAND vnm_terminal_posix_pty_foreground_custody_tests)
    set_tests_properties(vnm_terminal_posix_pty_foreground_custody_tests PROPERTIES
        TIMEOUT 30 SKIP_RETURN_CODE 77 LABELS "native;shutdown;custody;pty")

    add_executable(vnm_terminal_posix_process_group_custody_tests
        posix_process_group_custody/posix_process_group_custody_tests.cpp)
    set_target_properties(vnm_terminal_posix_process_group_custody_tests PROPERTIES AUTOMOC OFF)
    target_include_directories(vnm_terminal_posix_process_group_custody_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(vnm_terminal_posix_process_group_custody_tests PRIVATE Threads::Threads)
    add_test(NAME vnm_terminal_posix_process_group_custody_tests
        COMMAND vnm_terminal_posix_process_group_custody_tests)
    set_tests_properties(vnm_terminal_posix_process_group_custody_tests PROPERTIES
        TIMEOUT 20 LABELS "native;shutdown;custody")
endif()
include("${PROJECT_SOURCE_DIR}/cmake/vnm_terminal_msdf_text_dependency.cmake")

function(vnm_terminal_require_qt_plugin_file plugin_target purpose)
    if(NOT TARGET ${plugin_target})
        message(FATAL_ERROR
            "${purpose} requires Qt plugin target ${plugin_target}")
    endif()

    get_target_property(plugin_target_type ${plugin_target} TYPE)
    if(NOT plugin_target_type MATCHES "^(MODULE_LIBRARY|SHARED_LIBRARY)$")
        message(FATAL_ERROR
            "${purpose} requires ${plugin_target} to be a dynamic plugin; target type is ${plugin_target_type}")
    endif()
endfunction()

function(vnm_terminal_qt_offscreen_test_environment out_var)
    set(${out_var}
        "QT_QPA_PLATFORM=offscreen"
        "QT_QPA_PLATFORM_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::QOffscreenIntegrationPlugin>"
        PARENT_SCOPE)
endfunction()

function(vnm_terminal_qt_readback_test_environment out_var)
    if(WIN32)
        set(${out_var}
            "QT_QPA_PLATFORM=windows"
            "QSG_RENDER_LOOP=threaded"
            "QSG_RHI_BACKEND=d3d11"
            PARENT_SCOPE)
    else()
        set(${out_var}
            ${vnm_terminal_qt_offscreen_environment}
            PARENT_SCOPE)
    endif()
endfunction()

vnm_terminal_require_qt_plugin_file(
    Qt6::QOffscreenIntegrationPlugin
    "CTest offscreen runs")
vnm_terminal_qt_offscreen_test_environment(vnm_terminal_qt_offscreen_environment)
vnm_terminal_qt_readback_test_environment(vnm_terminal_qt_readback_environment)

if(WIN32)
    set(vnm_terminal_qt_windows_qpa_environment
        "QT_QPA_PLATFORM=windows"
    )
else()
    set(vnm_terminal_qt_windows_qpa_environment)
endif()

set(vnm_terminal_qt_scale_environment
    "QT_SCREEN_SCALE_FACTORS="
    "QT_AUTO_SCREEN_SCALE_FACTOR=0"
    "QT_DEVICE_PIXEL_RATIO="
    "QT_SCALE_FACTOR_ROUNDING_POLICY=PassThrough"
)

set(vnm_terminal_qt_unscaled_environment
    "QT_SCALE_FACTOR=1"
    ${vnm_terminal_qt_scale_environment}
)

set(vnm_terminal_qt_scaled_environment
    "QT_SCALE_FACTOR=1.5"
    ${vnm_terminal_qt_scale_environment}
)

set(vnm_terminal_qt_fractional_environment
    "QT_SCALE_FACTOR=1.25"
    ${vnm_terminal_qt_scale_environment}
)


find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(vnm_terminal_default_capture_replay_dir "")
if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/conformance/captures")
    set(vnm_terminal_default_capture_replay_dir
        "${CMAKE_CURRENT_SOURCE_DIR}/conformance/captures")
endif()

set(VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR "" CACHE PATH
    "Unicode data directory used by vnm_terminal_unicode_data_conformance.")
set(VNM_TERMINAL_UNICODE_ASPIRATIONAL_CONFORMANCE OFF CACHE BOOL
    "Add optional Unicode conformance checks for full GraphemeBreakTest and emoji ZWJ sequences.")
set(VNM_TERMINAL_CAPTURE_REPLAY_DIR "${vnm_terminal_default_capture_replay_dir}" CACHE PATH
    "Directory of local .raw/.vnm_capture captures for replay conformance.")
set(VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR "" CACHE PATH
    "Directory of graphics-protocol captures for replay conformance.")
set(VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR "${vnm_terminal_default_capture_replay_dir}" CACHE PATH
    "Directory of seed files for parser fuzz-smoke replay.")
set(VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR "" CACHE PATH
    "Optional directory of .ndjson transcript files replayed by vnm_terminal_transcript_replay.")
set(VNM_TERMINAL_BUILD_LIBFUZZER OFF CACHE BOOL
    "Build the parser libFuzzer harness target when the compiler supports it.")
set(VNM_TERMINAL_LIBVTERM_DIFF_COMMAND "" CACHE STRING
    "Semicolon-separated external libvterm differential command.")
set(VNM_TERMINAL_LIBVTERM_INCLUDE_DIR "" CACHE PATH
    "libvterm include directory for the optional linked differential harness.")
set(VNM_TERMINAL_LIBVTERM_LIBRARY "" CACHE FILEPATH
    "libvterm library path for the optional linked differential harness.")
set(VNM_TERMINAL_LIBVTERM_CORPUS_DIR "" CACHE PATH
    "Directory of .raw/.vnm_capture files for the linked libvterm differential harness.")
set(VNM_TERMINAL_GRAPHICS_CONFORMANCE_COMMAND "" CACHE STRING
    "Semicolon-separated external graphics conformance command.")
set(VNM_TERMINAL_EXTERNAL_CONFORMANCE_TIMEOUT "300" CACHE STRING
    "CTest timeout, in seconds, for external conformance commands.")
set(VNM_TERMINAL_ENABLE_GPU_ATLAS_SMOKE OFF CACHE BOOL
    "Add the canonical atlas QRhi render-node hardware smoke CTests.")
set(VNM_TERMINAL_ENABLE_GPU_ATLAS_PARITY OFF CACHE BOOL
    "Add renderer-specific atlas parity and routing hardware CTests.")
set(VNM_TERMINAL_ENABLE_GPU_ATLAS_REPORT OFF CACHE BOOL
    "Add the canonical atlas hardware report CTests.")
option(VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_USE_SYSTEM_LIBS
    "Prefer find_package dependencies for the qsg atlas vnm_msdf_text test dependency."
    OFF)
set(VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_SOURCE_DIR "" CACHE PATH
    "Optional vnm_msdf_text source checkout used only by the qsg atlas tests.")
mark_as_advanced(
    VNM_TERMINAL_QSG_ATLAS_ENABLE_MSDF_TEXT
    VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_SOURCE_DIR
    VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_USE_SYSTEM_LIBS
)

function(vnm_terminal_configure_test_process target_name)
    if(WIN32 AND NOT target_name STREQUAL "vnm_terminal_canvas_fixture")
        vnm_terminal_deploy_conpty(${target_name})
    endif()
    target_include_directories(${target_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
    )

    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /FIvnm_terminal_test_process.h
            /FS
        )
    endif()

    if(VNM_TERMINAL_SANITIZE_ADDRESS)
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
            # Match the library's string/vector annotation policy across the
            # uninstrumented Qt and graphics dependency boundaries.
            target_compile_definitions(${target_name} PRIVATE
                _DISABLE_VECTOR_ANNOTATION
                _DISABLE_STRING_ANNOTATION
            )
        else()
            target_compile_options(${target_name} PRIVATE -fsanitize=address)
            target_link_options(${target_name} PRIVATE -fsanitize=address)
        endif()
    endif()
endfunction()

function(vnm_terminal_add_test target_name)
    add_executable(${target_name} ${ARGN})
    target_link_libraries(${target_name} PRIVATE vnm_terminal_surface::vnm_terminal_surface)
    set_target_properties(${target_name} PROPERTIES AUTOMOC OFF)
    add_test(NAME ${target_name}
        COMMAND "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:${target_name}>")
    vnm_terminal_configure_test_process(${target_name})
endfunction()

function(vnm_terminal_add_external_conformance_command test_name labels command_value)
    if("${command_value}" STREQUAL "")
        return()
    endif()

    set(vnm_terminal_external_command ${command_value})
    add_test(
        NAME ${test_name}
        COMMAND ${vnm_terminal_external_command}
    )

    set_tests_properties(${test_name} PROPERTIES
        LABELS "${labels}"
        TIMEOUT "${VNM_TERMINAL_EXTERNAL_CONFORMANCE_TIMEOUT}"
    )
endfunction()

add_executable(vnm_terminal_profiler
    profiler/hierarchical_profiler_tests.cpp
)

target_include_directories(vnm_terminal_profiler PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
)

target_compile_definitions(vnm_terminal_profiler PRIVATE
    VNM_TERMINAL_PROFILING_ENABLED=1
)

target_link_libraries(vnm_terminal_profiler PRIVATE
    Threads::Threads
)

set_target_properties(vnm_terminal_profiler PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_profiler
    COMMAND
        "$<TARGET_FILE:vnm_terminal_profiler>"
)


vnm_terminal_add_test(vnm_terminal_parser_ir
    parser_ir/parser_ir_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_sixel_decoder
    sixel_decoder/sixel_decoder_tests.cpp
)
# A suspension that retries a byte at no progress loops inside one parser
# call, where no iteration limit reaches it.
set_tests_properties(vnm_terminal_sixel_decoder PROPERTIES TIMEOUT 60)

add_executable(vnm_terminal_sixel_placement
    sixel_placement/sixel_placement_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_content_tail_projection
    terminal_content_tail_projection/terminal_content_tail_projection_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_content_end
    content_end/content_end_tests.cpp
)

target_link_libraries(vnm_terminal_sixel_placement PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_sixel_placement PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_sixel_placement
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_sixel_placement>"
)

vnm_terminal_add_test(vnm_terminal_unicode_width
    unicode_width/unicode_width_tests.cpp
)

add_test(
    NAME vnm_terminal_unicode_width_generator
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/unicode_width/generate_unicode_width_tables.py"
        --self-test
)

vnm_terminal_add_test(vnm_terminal_unicode_width_tables
    unicode_width_tables/unicode_width_tables_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_history_ring
    history_ring/history_ring_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_interaction_trace
    interaction_trace/interaction_trace_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_history_row_record_codec
    history_row_record_codec/history_row_record_codec_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_retained_history_benchmark
    history_row_record_codec/retained_history_benchmark.cpp
)

set_tests_properties(vnm_terminal_retained_history_benchmark PROPERTIES
    LABELS "readiness;benchmark;structural"
)

vnm_terminal_add_test(vnm_terminal_retained_history_capacity_stress
    history_row_record_codec/retained_history_capacity_stress.cpp
)

set_tests_properties(vnm_terminal_retained_history_capacity_stress PROPERTIES
    LABELS "readiness;capacity;structural"
    TIMEOUT 120
)

add_executable(vnm_terminal_sequence_matrix
    sequence_matrix/sequence_matrix_tests.cpp
)

set_target_properties(vnm_terminal_sequence_matrix PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_sequence_matrix
    COMMAND
        "$<TARGET_FILE:vnm_terminal_sequence_matrix>"
        "${CMAKE_SOURCE_DIR}/docs/terminal_sequence_matrix.md"
        "${CMAKE_SOURCE_DIR}/docs/terminal_conformance_oracles.md"
)

add_executable(vnm_terminal_canvas_fixture_contract
    terminal_canvas_fixture/terminal_canvas_fixture_tests.cpp
)

add_dependencies(vnm_terminal_canvas_fixture_contract
    vnm_terminal_canvas_fixture
)

target_include_directories(vnm_terminal_canvas_fixture_contract PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
)

target_link_libraries(vnm_terminal_canvas_fixture_contract PRIVATE
    Qt6::Core
)

set_target_properties(vnm_terminal_canvas_fixture_contract PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_canvas_fixture_contract
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_canvas_fixture_contract>"
        "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
)

add_executable(vnm_terminal_qt_render_smoke
    qt_render_smoke/render_smoke_tests.cpp
)

target_link_libraries(vnm_terminal_qt_render_smoke PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    Qt6::QuickPrivate
)

set_target_properties(vnm_terminal_qt_render_smoke PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_qt_render_smoke
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_readback_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_qt_render_smoke>"
)

# The smoke test compares accelerated-atlas rasterization against a hardware GPU
# reference and reports return code 77 to skip on software/headless RHI backends
# (CI runners' llvmpipe/WARP devices, or an offscreen platform with no GPU).
set_tests_properties(
    vnm_terminal_qt_render_smoke
    PROPERTIES
        SKIP_RETURN_CODE 77
)

add_executable(vnm_terminal_qt_metrics
    qt_metrics/qt_metrics_tests.cpp
    ../examples/browser_terminal/browser_metrics.cpp
)

target_include_directories(vnm_terminal_qt_metrics PRIVATE
    ../examples/browser_terminal
)

target_link_libraries(vnm_terminal_qt_metrics PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    vnm::fonts
)

set_target_properties(vnm_terminal_qt_metrics PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_qt_metrics
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_qt_metrics>"
        "--expect-normal"
)

add_test(
    NAME vnm_terminal_qt_metrics_scaled
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_scaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_qt_metrics>"
        "--expect-scaled"
)

add_executable(vnm_terminal_profile_text
    profile_text/profile_text_tests.cpp
)

target_link_libraries(vnm_terminal_profile_text PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_profile_text PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_profile_text
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_profile_text>"
)

set_tests_properties(vnm_terminal_profile_text PROPERTIES
    TIMEOUT 60
)

# Golden serialization tests for the retained-history and atlas descriptor
# blocks. Fabricated fixtures exercise exact TEXT bytes and JSON key/value
# output through src/diagnostics/metric_descriptor.h and
# src/diagnostics/atlas_metric_descriptors.h, so the test reaches into the
# source tree for those internal headers.
add_executable(vnm_terminal_diagnostics_text_layout
    diagnostics_text_layout/diagnostics_text_layout_tests.cpp
)

target_include_directories(vnm_terminal_diagnostics_text_layout PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/src"
)

target_compile_definitions(vnm_terminal_diagnostics_text_layout PRIVATE
    VNM_TERMINAL_PROFILING_ENABLED=1
)

target_link_libraries(vnm_terminal_diagnostics_text_layout PRIVATE
    vnm_msdf_text::lcd_contract
    Qt6::Core
    Qt6::Gui
)

set_target_properties(vnm_terminal_diagnostics_text_layout PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_diagnostics_text_layout
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_diagnostics_text_layout>"
)

set_tests_properties(vnm_terminal_diagnostics_text_layout PROPERTIES
    LABELS "diagnostics;metrics;golden"
    TIMEOUT 30
)

vnm_terminal_add_test(vnm_terminal_render_cell_text
    render_cell_text/render_cell_text_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_render_snapshot
    render_snapshot/render_snapshot_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_canvas_export
    terminal_canvas_export/public_header_compile.cpp
    terminal_canvas_export/public_export_header_compile.cpp
    terminal_canvas_export/terminal_canvas_export_tests.cpp
)

add_executable(vnm_terminal_canvas_contract
    terminal_canvas_renderer/terminal_canvas_contract_tests.cpp
)

target_link_libraries(vnm_terminal_canvas_contract PRIVATE
    vnm_terminal_surface::vnm_terminal_surface_renderer
)

set_target_properties(vnm_terminal_canvas_contract PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_canvas_contract
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_canvas_contract>"
)

set_tests_properties(vnm_terminal_canvas_contract PROPERTIES
    LABELS "renderer;canvas;contract"
    TIMEOUT 30
)

add_executable(vnm_terminal_canvas_status
    terminal_canvas_renderer/terminal_canvas_status_tests.cpp
)
target_link_libraries(vnm_terminal_canvas_status PRIVATE
    vnm_terminal_surface::vnm_terminal_surface_renderer
    Threads::Threads
)
set_target_properties(vnm_terminal_canvas_status PROPERTIES AUTOMOC OFF)
add_test(
    NAME vnm_terminal_canvas_status
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_canvas_status>"
)
set_tests_properties(vnm_terminal_canvas_status PROPERTIES
    LABELS "renderer;canvas;contract"
    TIMEOUT 30
)

find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
add_executable(vnm_terminal_canvas_renderer
    terminal_canvas_renderer/terminal_canvas_renderer_tests.cpp
)

target_link_libraries(vnm_terminal_canvas_renderer PRIVATE
    vnm_terminal_surface::vnm_terminal_surface_renderer
    Qt6::Test
)

set_target_properties(vnm_terminal_canvas_renderer PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_canvas_renderer
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_readback_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_canvas_renderer>"
)

set_tests_properties(vnm_terminal_canvas_renderer PROPERTIES
    LABELS "renderer;canvas;host"
    SKIP_RETURN_CODE 77
    TIMEOUT 60
)

add_executable(vnm_terminal_renderer_surface_format
    terminal_renderer_surface_format/terminal_renderer_surface_format_tests.cpp
)

target_link_libraries(vnm_terminal_renderer_surface_format PRIVATE
    vnm_terminal_surface::vnm_terminal_surface_renderer
)

set_target_properties(vnm_terminal_renderer_surface_format PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_renderer_surface_format
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_renderer_surface_format>"
)

set_tests_properties(vnm_terminal_renderer_surface_format PROPERTIES
    LABELS "renderer;host"
    TIMEOUT 30
)

set(vnm_terminal_renderer_inventory_file
    "${CMAKE_CURRENT_BINARY_DIR}/renderer_target_inventory_$<CONFIG>.txt")
file(GENERATE
    OUTPUT "${vnm_terminal_renderer_inventory_file}"
    CONTENT "sources=$<JOIN:$<TARGET_PROPERTY:vnm_terminal_surface_renderer,SOURCES>,|>\nlinks=$<JOIN:$<TARGET_PROPERTY:vnm_terminal_surface_renderer,LINK_LIBRARIES>,|>\ninterface_links=$<JOIN:$<TARGET_PROPERTY:vnm_terminal_surface_renderer,INTERFACE_LINK_LIBRARIES>,|>\n"
)

add_test(
    NAME vnm_terminal_renderer_source_inventory
    COMMAND
        "${CMAKE_COMMAND}"
        "-Dinventory_file=${vnm_terminal_renderer_inventory_file}"
        "-Dsource_root=${PROJECT_SOURCE_DIR}"
        -P "${PROJECT_SOURCE_DIR}/tests/renderer_source_inventory/renderer_source_inventory_tests.cmake"
)

set_tests_properties(vnm_terminal_renderer_source_inventory PROPERTIES
    LABELS "renderer;architecture;inventory"
    TIMEOUT 30
)

vnm_terminal_add_test(vnm_terminal_render_frame
    render_frame/render_frame_tests.cpp
)

add_executable(vnm_terminal_diagnostics_schema_sync
    diagnostics_schema/schema_sync_tests.cpp
)

target_include_directories(vnm_terminal_diagnostics_schema_sync PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(vnm_terminal_diagnostics_schema_sync PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_diagnostics_schema_sync PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_diagnostics_schema_sync
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_diagnostics_schema_sync>"
        "${CMAKE_CURRENT_SOURCE_DIR}/../docs/diagnostics_schema.md"
)

if(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY)
    add_executable(vnm_terminal_transcript
        transcript/transcript_tests.cpp
    )

    add_dependencies(vnm_terminal_transcript
        vnm_terminal_transcript_replay
    )

    target_link_libraries(vnm_terminal_transcript PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_transcript PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_transcript
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_transcript>"
            "$<TARGET_FILE:vnm_terminal_transcript_replay>"
    )

    if(NOT VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR STREQUAL "")
        if(NOT IS_DIRECTORY "${VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR}")
            message(FATAL_ERROR
                "VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR is not a directory: "
                "${VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR}")
        endif()

        add_test(
            NAME vnm_terminal_transcript_replay_corpus
            COMMAND
                "${CMAKE_COMMAND}"
                "-Dreplay_executable=$<TARGET_FILE:vnm_terminal_transcript_replay>"
                "-Dcorpus_dir=${VNM_TERMINAL_TRANSCRIPT_REPLAY_CORPUS_DIR}"
                -P "${CMAKE_SOURCE_DIR}/tools/transcript_replay/run_transcript_corpus.cmake"
        )

        set_tests_properties(vnm_terminal_transcript_replay_corpus PROPERTIES
            LABELS "transcript;replay;corpus"
            TIMEOUT 300
        )
    endif()
endif()

set(vnm_terminal_qsg_atlas_msdf_text_enabled OFF)
if(VNM_TERMINAL_QSG_ATLAS_ENABLE_MSDF_TEXT)
    vnm_terminal_msdf_text_make_available(
        vnm_terminal_qsg_atlas_msdf_text_enabled
        CONTEXT "vnm_terminal_surface tests"
        REQUIRED_BY "qsg atlas tests"
        SOURCE_DIR_VAR VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_SOURCE_DIR
        USE_SYSTEM_LIBS "${VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_USE_SYSTEM_LIBS}")
endif()

add_executable(vnm_terminal_msdf_scene_scale
    msdf_scene_scale/msdf_scene_scale_tests.cpp
)
set_target_properties(vnm_terminal_msdf_scene_scale PROPERTIES AUTOMOC OFF)
target_include_directories(vnm_terminal_msdf_scene_scale PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(vnm_terminal_msdf_scene_scale PRIVATE Qt6::Gui Qt6::GuiPrivate)
target_compile_definitions(vnm_terminal_msdf_scene_scale PRIVATE
    VNM_TERMINAL_MSDF_SHADER_DIR="${PROJECT_SOURCE_DIR}/resources/shaders"
)

add_executable(vnm_terminal_qsg_atlas
    qsg_atlas/atlas_tests.cpp
)

target_link_libraries(vnm_terminal_qsg_atlas PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    vnm_qt_dispatch::vnm_qt_dispatch
    vnm::fonts
    Qt6::QuickPrivate
)

if(vnm_terminal_qsg_atlas_msdf_text_enabled)
    target_link_libraries(vnm_terminal_qsg_atlas PRIVATE
        vnm_msdf_text::vnm_msdf_text
    )
endif()

target_compile_definitions(vnm_terminal_qsg_atlas PRIVATE
    VNM_TERMINAL_QSG_ATLAS_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/qsg_atlas_renderer.cpp"
    VNM_TERMINAL_SURFACE_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/vnm_terminal_surface.cpp"
    VNM_TERMINAL_MSDF_TEXT_RENDERER_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER}>
    VNM_TERMINAL_QSG_ATLAS_MSDF_TEXT_ENABLED=$<BOOL:${vnm_terminal_qsg_atlas_msdf_text_enabled}>
    VNM_TERMINAL_TEST_BUILD_TYPE="$<CONFIG>"
    VNM_TERMINAL_PROFILING_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_PROFILING}>
)

set_target_properties(vnm_terminal_qsg_atlas PROPERTIES
    AUTOMOC OFF
)

if(WIN32)
    add_custom_command(
        TARGET vnm_terminal_qsg_atlas
        POST_BUILD
        COMMAND "$<TARGET_FILE_DIR:Qt6::Core>/windeployqt.exe"
            --no-compiler-runtime
            --no-translations
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
        VERBATIM
    )
endif()

add_test(
    NAME vnm_terminal_qsg_atlas
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
)

set_tests_properties(vnm_terminal_qsg_atlas PROPERTIES
    LABELS "qsg;atlas"
    TIMEOUT 60
)

if(APPLE OR WIN32)
    if(APPLE)
        set(vnm_terminal_dynamic_buffer_backend metal)
    else()
        set(vnm_terminal_dynamic_buffer_backend d3d11)
    endif()
    add_test(
        NAME vnm_terminal_qsg_atlas_dynamic_buffer
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--dynamic-buffer" "--backend" "${vnm_terminal_dynamic_buffer_backend}"
    )
    set_tests_properties(vnm_terminal_qsg_atlas_dynamic_buffer PROPERTIES
        LABELS "qsg;hardware;atlas;buffer"
        SKIP_RETURN_CODE 77
        TIMEOUT 60
    )
endif()

add_test(
    NAME vnm_terminal_qsg_atlas_post_verification_failure_contract
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
        "--post-verification-failure-contract"
)

set_tests_properties(
    vnm_terminal_qsg_atlas_post_verification_failure_contract
    PROPERTIES
        LABELS "qsg;atlas;failure-contract"
        TIMEOUT 60
)

if(WIN32)
    set(vnm_terminal_qsg_atlas_dense_grid_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        ${vnm_terminal_qt_fractional_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_dense_grid_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_dense_grid_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--dense-grid-smoke"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_dense_grid_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;dense-grid"
            SKIP_RETURN_CODE 77
            TIMEOUT 90
    )

    set(vnm_terminal_qsg_atlas_cursor_descender_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        ${vnm_terminal_qt_unscaled_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_cursor_descender_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_cursor_descender_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--cursor-descender-smoke"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_cursor_descender_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;cursor-descender"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
    )

    set(vnm_terminal_qsg_atlas_host_state_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        ${vnm_terminal_qt_unscaled_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_host_state_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_host_state_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--host-state-smoke"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_host_state_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;host-state"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
    )

    set(vnm_terminal_qsg_atlas_lcd_probe_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        "QSG_RHI_BACKEND=d3d11"
        "VNM_TERMINAL_LCD_ATLAS_ARTIFACT_DIR=${CMAKE_CURRENT_BINARY_DIR}/lcd_atlas_probe_d3d11"
        ${vnm_terminal_qt_unscaled_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_lcd_capability_probe_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_lcd_probe_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--lcd-capability-probe"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_lcd_capability_probe_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;lcd-probe"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
    )

    set(vnm_terminal_qsg_atlas_warm_lazy_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        "QSG_RHI_BACKEND=d3d11"
        ${vnm_terminal_qt_unscaled_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_warm_lazy_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_warm_lazy_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--warm-lazy-smoke"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_warm_lazy_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;warm-lazy"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
    )

    foreach(atlas_idle_render_loop IN ITEMS threaded basic)
        add_test(
            NAME vnm_terminal_qsg_atlas_idle_recovery_${atlas_idle_render_loop}_d3d11
            COMMAND
                "${CMAKE_COMMAND}" -E env
                ${vnm_terminal_qt_windows_qpa_environment}
                "QSG_RENDER_LOOP=${atlas_idle_render_loop}"
                ${vnm_terminal_qt_unscaled_environment}
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
                "--idle-recovery"
                "--backend" "d3d11"
        )
        set_tests_properties(
            vnm_terminal_qsg_atlas_idle_recovery_${atlas_idle_render_loop}_d3d11
            PROPERTIES
                LABELS "qsg;hardware;atlas;idle-recovery"
                SKIP_RETURN_CODE 77
                TIMEOUT 60
        )
    endforeach()

    set(vnm_terminal_qsg_atlas_report_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        ${vnm_terminal_qt_unscaled_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_report_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_report_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--atlas-report"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_report_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;report"
            SKIP_RETURN_CODE 77
            # The report suite includes several real-window transactional
            # render-loop regressions and can run slowly on debug D3D/WARP.
            TIMEOUT ${vnm_terminal_qsg_atlas_report_timeout_seconds}
    )

    add_test(
        NAME vnm_terminal_qsg_async_msdf_atlas_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_report_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--async-msdf-atlas"
            "--backend"
            "d3d11"
    )
    set_tests_properties(
        vnm_terminal_qsg_async_msdf_atlas_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;async"
            SKIP_RETURN_CODE 77
            TIMEOUT 60
    )

    set(vnm_terminal_qsg_atlas_arc_row_provenance_environment
        ${vnm_terminal_qt_windows_qpa_environment}
        "QSG_RENDER_LOOP=threaded"
        "QT_SCALE_FACTOR=1.3"
        ${vnm_terminal_qt_scale_environment}
    )
    add_test(
        NAME vnm_terminal_qsg_atlas_arc_row_provenance_d3d11
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qsg_atlas_arc_row_provenance_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
            "--arc-row-provenance"
            "--backend"
            "d3d11"
    )

    set_tests_properties(
        vnm_terminal_qsg_atlas_arc_row_provenance_d3d11
        PROPERTIES
            LABELS "qsg;hardware;atlas;row-provenance"
            SKIP_RETURN_CODE 77
            TIMEOUT 120
    )

    foreach(atlas_msdf_orientation_backend IN ITEMS d3d11 opengl)
        add_test(
            NAME vnm_terminal_qsg_atlas_msdf_orientation_${atlas_msdf_orientation_backend}
            COMMAND
                "${CMAKE_COMMAND}" -E env
                ${vnm_terminal_qt_windows_qpa_environment}
                "QSG_RENDER_LOOP=threaded"
                ${vnm_terminal_qt_unscaled_environment}
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
                "--msdf-orientation-discriminator"
                "--backend"
                "${atlas_msdf_orientation_backend}"
        )

        set_tests_properties(
            vnm_terminal_qsg_atlas_msdf_orientation_${atlas_msdf_orientation_backend}
            PROPERTIES
                LABELS "qsg;hardware;atlas;msdf;orientation"
                SKIP_RETURN_CODE 77
                TIMEOUT 120
        )
    endforeach()
endif()

if(VNM_TERMINAL_ENABLE_GPU_ATLAS_SMOKE)
    add_test(
        NAME vnm_terminal_msdf_scene_scale
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_windows_qpa_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_msdf_scene_scale>"
    )
    set_tests_properties(vnm_terminal_msdf_scene_scale PROPERTIES
        LABELS "qsg;atlas;msdf;scene-scale"
        SKIP_RETURN_CODE 77
        TIMEOUT 30
    )

    set(vnm_terminal_qsg_atlas_smoke_backends)
    if(WIN32)
        list(APPEND vnm_terminal_qsg_atlas_smoke_backends
            d3d11
            d3d12
            vulkan
            opengl
        )
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Linux|FreeBSD)$")
        list(APPEND vnm_terminal_qsg_atlas_smoke_backends
            vulkan
            opengl
        )
    elseif(APPLE)
        list(APPEND vnm_terminal_qsg_atlas_smoke_backends
            opengl
        )
    endif()

    foreach(atlas_backend IN LISTS vnm_terminal_qsg_atlas_smoke_backends)
        foreach(atlas_render_loop IN ITEMS threaded basic)
            add_test(
                NAME vnm_terminal_qsg_atlas_${atlas_render_loop}_${atlas_backend}
                COMMAND
                    "${CMAKE_COMMAND}" -E env
                    ${vnm_terminal_qt_windows_qpa_environment}
                    "QSG_RENDER_LOOP=${atlas_render_loop}"
                    ${vnm_terminal_qt_unscaled_environment}
                    "${vnm_terminal_qt_runtime_path}"
                    "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
                    "--render-smoke"
                    "--backend"
                    "${atlas_backend}"
            )

            set_tests_properties(
                vnm_terminal_qsg_atlas_${atlas_render_loop}_${atlas_backend}
                PROPERTIES
                    LABELS "qsg;hardware;atlas"
                    SKIP_RETURN_CODE 77
                    TIMEOUT 60
            )
        endforeach()
    endforeach()

endif()

if(VNM_TERMINAL_ENABLE_GPU_ATLAS_PARITY)
    set(vnm_terminal_qsg_atlas_parity_backends)
    if(WIN32)
        list(APPEND vnm_terminal_qsg_atlas_parity_backends
            d3d11
            d3d12
            vulkan
            opengl
        )
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Linux|FreeBSD)$")
        list(APPEND vnm_terminal_qsg_atlas_parity_backends
            vulkan
            opengl
        )
    elseif(APPLE)
        list(APPEND vnm_terminal_qsg_atlas_parity_backends
            opengl
        )
    endif()

    function(vnm_terminal_add_atlas_parity_test backend mode argument timeout)
        add_test(
            NAME vnm_terminal_qsg_atlas_${mode}_${backend}
            COMMAND
                "${CMAKE_COMMAND}" -E env
                ${vnm_terminal_qt_windows_qpa_environment}
                "QSG_RENDER_LOOP=threaded"
                ${vnm_terminal_qt_unscaled_environment}
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
                "${argument}"
                "--backend"
                "${backend}"
        )

        set_tests_properties(
            vnm_terminal_qsg_atlas_${mode}_${backend}
            PROPERTIES
                LABELS "qsg;hardware;atlas;renderer-parity;${mode}"
                SKIP_RETURN_CODE 77
                TIMEOUT ${timeout}
        )
    endfunction()

    foreach(atlas_parity_backend IN LISTS vnm_terminal_qsg_atlas_parity_backends)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" primitive_parity --primitive-parity 120)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" forced_glyph_parity --forced-glyph-parity 180)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" forced_msdf_parity --forced-msdf-parity 180)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" auto_text_renderer --auto-text-renderer 120)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" layout_contract --layout-contract 180)
        vnm_terminal_add_atlas_parity_test(
            "${atlas_parity_backend}" text_renderer_fallback --text-renderer-fallback 240)
    endforeach()
endif()

if(VNM_TERMINAL_ENABLE_GPU_ATLAS_REPORT)
    set(vnm_terminal_qsg_atlas_report_backends)
    if(WIN32)
        list(APPEND vnm_terminal_qsg_atlas_report_backends
            d3d12
            vulkan
            opengl
        )
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Linux|FreeBSD)$")
        list(APPEND vnm_terminal_qsg_atlas_report_backends
            vulkan
            opengl
        )
    elseif(APPLE)
        list(APPEND vnm_terminal_qsg_atlas_report_backends
            opengl
        )
    endif()

    foreach(atlas_report_backend IN LISTS vnm_terminal_qsg_atlas_report_backends)
        add_test(
            NAME vnm_terminal_qsg_atlas_report_${atlas_report_backend}
            COMMAND
                "${CMAKE_COMMAND}" -E env
                ${vnm_terminal_qt_windows_qpa_environment}
                "QSG_RENDER_LOOP=threaded"
                ${vnm_terminal_qt_unscaled_environment}
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_qsg_atlas>"
                "--atlas-report"
                "--backend"
                "${atlas_report_backend}"
        )

        set_tests_properties(
            vnm_terminal_qsg_atlas_report_${atlas_report_backend}
            PROPERTIES
                LABELS "qsg;hardware;atlas;report"
                SKIP_RETURN_CODE 77
                TIMEOUT ${vnm_terminal_qsg_atlas_report_timeout_seconds}
        )
    endforeach()

endif()

vnm_terminal_add_test(vnm_terminal_transport_backend
    transport_backend/transport_backend_tests.cpp)
set_tests_properties(vnm_terminal_transport_backend PROPERTIES
    ENVIRONMENT "${vnm_terminal_qt_offscreen_environment}"
    TIMEOUT 30 LABELS "terminal;transport;lifecycle")

vnm_terminal_add_test(vnm_terminal_shaping_contract
    shaping_contract/shaping_contract_tests.cpp
)

add_executable(vnm_terminal_surface_host
    surface_host/surface_host_tests.cpp
)

target_link_libraries(vnm_terminal_surface_host PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    Qt6::GuiPrivate
)

target_compile_definitions(vnm_terminal_surface_host PRIVATE
    VNM_TERMINAL_TRANSCRIPT_CAPTURE_REPLAY_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY}>
)

set_target_properties(vnm_terminal_surface_host PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_surface_host_resize_frontier
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --resize-frontier-only
)
set_tests_properties(vnm_terminal_surface_host_resize_frontier PROPERTIES
    LABELS "conformance;input;resize"
    TIMEOUT 30
)

set(vnm_terminal_surface_host_timeout 60)
if(WIN32)
    set(vnm_terminal_surface_host_timeout 120)
elseif(APPLE)
    set(vnm_terminal_surface_host_timeout 180)
endif()

set(vnm_terminal_surface_host_group_names
    vnm_terminal_surface_host
    vnm_terminal_surface_host_input
    vnm_terminal_surface_host_lifecycle)
set(vnm_terminal_surface_host_groups output input lifecycle)
foreach(test_name group IN ZIP_LISTS
        vnm_terminal_surface_host_group_names vnm_terminal_surface_host_groups)
    add_test(NAME ${test_name}
        COMMAND "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            "--core-${group}")
    set_tests_properties(${test_name} PROPERTIES
        LABELS "conformance;input;mouse;paste;focus;${group}"
        TIMEOUT "${vnm_terminal_surface_host_timeout}")
endforeach()

set(vnm_terminal_wheel_modifier_conventions physical)
if(APPLE)
    list(APPEND vnm_terminal_wheel_modifier_conventions qt_swapped)
endif()
foreach(convention IN LISTS vnm_terminal_wheel_modifier_conventions)
    set(convention_argument)
    if(convention STREQUAL "qt_swapped")
        set(convention_argument --qt-swaps-control-and-meta)
    endif()
    add_test(NAME vnm_terminal_surface_host_wheel_modifiers_${convention}
        COMMAND "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --physical-control-wheel-only ${convention_argument})
    set_tests_properties(vnm_terminal_surface_host_wheel_modifiers_${convention} PROPERTIES
        LABELS "conformance;surface;input;wheel" TIMEOUT 30)
    add_test(NAME vnm_terminal_surface_host_pointer_modifiers_${convention}
        COMMAND "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --physical-pointer-modifiers-only ${convention_argument})
    set_tests_properties(vnm_terminal_surface_host_pointer_modifiers_${convention} PROPERTIES
        LABELS "conformance;surface;input;mouse;hyperlink" TIMEOUT 30)
endforeach()

# Fractional display scaling makes neighbouring font sizes round up to the same
# device-pixel advance even where whole-pixel hinting keeps them apart at 100%.
add_test(
    NAME vnm_terminal_surface_host_control_wheel_zoom_scaled
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_scaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --control-wheel-zoom-only
)
set_tests_properties(vnm_terminal_surface_host_control_wheel_zoom_scaled PROPERTIES
    LABELS "conformance;surface;input;wheel"
    TIMEOUT 60
)

if(WIN32)
    add_test(
        NAME vnm_terminal_surface_content_tail_presentation
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_readback_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --content-tail-presentation
    )
    set_tests_properties(vnm_terminal_surface_content_tail_presentation PROPERTIES
        LABELS "renderer;surface;input;presentation"
        TIMEOUT 60
    )
endif()

add_test(
    NAME vnm_terminal_surface_host_async_resize_metadata
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --async-resize-metadata-only
)
set_tests_properties(vnm_terminal_surface_host_async_resize_metadata PROPERTIES
    LABELS "conformance;surface;resize"
    TIMEOUT 30
)

# These read the frames the renderer committed, so on Windows they run where
# windows draw. Offscreen windows draw nothing; there they read the frame the
# surface hands its renderer.
add_test(
    NAME vnm_terminal_surface_host_zoom_scroll_range
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_readback_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --zoom-scroll-range-only
)
set_tests_properties(vnm_terminal_surface_host_zoom_scroll_range PROPERTIES
    LABELS "conformance;surface;resize;wheel"
    TIMEOUT 180
)

add_test(
    NAME vnm_terminal_surface_host_resize_presentation
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_readback_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --resize-presentation-only
)
set_tests_properties(vnm_terminal_surface_host_resize_presentation PROPERTIES
    LABELS "conformance;surface;resize;presentation"
    TIMEOUT 60
)

add_test(
    NAME vnm_terminal_surface_host_clear_presentation
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_readback_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_surface_host>"
        --clear-presentation-only
)
set_tests_properties(vnm_terminal_surface_host_clear_presentation PROPERTIES
    LABELS "conformance;surface;presentation;wheel"
    TIMEOUT 120
)

# A real POSIX pty whose shell redraws its prompt on SIGWINCH, as zsh does.
if(NOT WIN32)
    add_test(
        NAME vnm_terminal_surface_host_shell_redraw_zoom
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_readback_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --shell-redraw-zoom-only
    )
    set_tests_properties(vnm_terminal_surface_host_shell_redraw_zoom PROPERTIES
        LABELS "conformance;surface;resize;presentation;wheel"
        TIMEOUT 180
    )
    add_test(
        NAME vnm_terminal_surface_host_shell_redraw_clear_zoom
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_readback_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --shell-redraw-clear-zoom-only
    )
    set_tests_properties(vnm_terminal_surface_host_shell_redraw_clear_zoom PROPERTIES
        LABELS "conformance;surface;resize;presentation;wheel"
        TIMEOUT 180
    )
endif()

# Input leasing against the painted frame needs a platform that draws.
if(WIN32)
    add_test(
        NAME vnm_terminal_surface_host_presentation_input_lease
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_readback_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --presentation-input-lease-only
    )
    set_tests_properties(vnm_terminal_surface_host_presentation_input_lease PROPERTIES
        LABELS "conformance;surface;input;presentation"
        TIMEOUT 60
    )
endif()

if(VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY)
    add_test(
        NAME vnm_terminal_surface_host_pending_mouse_wheel_trace
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --pending-mouse-wheel-trace-only
    )
    set_tests_properties(vnm_terminal_surface_host_pending_mouse_wheel_trace PROPERTIES
        LABELS "conformance;surface;input;wheel"
        TIMEOUT 30
    )
endif()

if(WIN32)
    add_test(
        NAME vnm_terminal_surface_host_held_resize_gui
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --held-resize-gui
    )
    set_tests_properties(vnm_terminal_surface_host_held_resize_gui PROPERTIES
        LABELS "conformance;windows;conpty;surface;resize"
        TIMEOUT 60
    )

    add_test(
        NAME vnm_terminal_surface_host_conpty_rows
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_surface_host>"
            --conpty-rows-only
    )
    set_tests_properties(vnm_terminal_surface_host_conpty_rows PROPERTIES
        LABELS "conformance;windows;conpty;surface;resize;mouse"
        TIMEOUT 180
    )
endif()

add_executable(vnm_terminal_msdf_availability
    msdf_availability/msdf_availability_tests.cpp
)

target_link_libraries(vnm_terminal_msdf_availability PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

target_compile_definitions(vnm_terminal_msdf_availability PRIVATE
    VNM_TERMINAL_MSDF_TEXT_RENDERER_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_MSDF_TEXT_RENDERER}>
)

set_target_properties(vnm_terminal_msdf_availability PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_msdf_availability
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_msdf_availability>"
)

set_tests_properties(vnm_terminal_msdf_availability PROPERTIES
    LABELS "conformance;rendering;threading"
    TIMEOUT 60
)

add_executable(vnm_terminal_input_encoder
    input_encoder/input_encoder_tests.cpp
)

target_link_libraries(vnm_terminal_input_encoder PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_input_encoder PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_input_encoder
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_input_encoder>"
)

set_tests_properties(vnm_terminal_input_encoder PROPERTIES
    LABELS "conformance;input;mouse;paste;focus"
    TIMEOUT 60
)

add_executable(vnm_terminal_behavior_smoke
    behavior_smoke/behavior_smoke_tests.cpp
)

add_dependencies(vnm_terminal_behavior_smoke
    vnm_terminal_canvas_fixture
)

target_link_libraries(vnm_terminal_behavior_smoke PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
)

set_target_properties(vnm_terminal_behavior_smoke PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_behavior_smoke
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_behavior_smoke>"
        "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
)

set_tests_properties(vnm_terminal_behavior_smoke PROPERTIES
    TIMEOUT 60
)

add_test(
    NAME vnm_terminal_surface_behavior_smokes
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_behavior_smoke>"
        "--surface-host"
)

set_tests_properties(vnm_terminal_surface_behavior_smokes PROPERTIES
    TIMEOUT 60
)

if(WIN32 OR CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    add_test(
        NAME vnm_terminal_native_surface_behavior_smokes
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_behavior_smoke>"
            "--native-surface-host"
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )

    set_tests_properties(vnm_terminal_native_surface_behavior_smokes PROPERTIES
        TIMEOUT 120
    )
endif()

if(WIN32 OR CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    add_executable(vnm_terminal_compat_smoke
        compat_smoke/compat_smoke_tests.cpp
    )

    add_dependencies(vnm_terminal_compat_smoke
        vnm_terminal_canvas_fixture
    )

    target_link_libraries(vnm_terminal_compat_smoke PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_compat_smoke PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_compat_smoke
        COMMAND
            "${CMAKE_COMMAND}" -E env
            ${vnm_terminal_qt_offscreen_environment}
            ${vnm_terminal_qt_unscaled_environment}
            "VNM_INHERITED_PROBE=host-value"
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_compat_smoke>"
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )

    set_tests_properties(vnm_terminal_compat_smoke PROPERTIES
        TIMEOUT 120
    )
endif()

add_test(NAME vnm_terminal_launch_environment_validation
    COMMAND "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_compat_smoke>" --launch-environment-only)
set_tests_properties(vnm_terminal_launch_environment_validation PROPERTIES TIMEOUT 30)

add_executable(vnm_terminal_parser_randomized
    parser_randomized/parser_randomized_tests.cpp
)

target_link_libraries(vnm_terminal_parser_randomized PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_parser_randomized PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_parser_randomized
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_parser_randomized>"
        "${CMAKE_CURRENT_SOURCE_DIR}/parser_randomized"
)

set_tests_properties(vnm_terminal_parser_randomized PROPERTIES
    LABELS "conformance;fuzz;parser"
    TIMEOUT 60
)

vnm_terminal_add_test(vnm_terminal_resource_lifecycle
    resource_lifecycle/resource_lifecycle_tests.cpp
)

set_tests_properties(vnm_terminal_resource_lifecycle PROPERTIES
    TIMEOUT 60
)

if(NOT VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR STREQUAL "")
    if(NOT IS_DIRECTORY "${VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR}")
        message(FATAL_ERROR
            "VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR is not a directory: "
            "${VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR}")
    endif()

    add_executable(vnm_terminal_unicode_data_conformance
        conformance/unicode_data_conformance_tests.cpp
    )

    target_link_libraries(vnm_terminal_unicode_data_conformance PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
        Qt6::Core
    )

    set_target_properties(vnm_terminal_unicode_data_conformance PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_unicode_data_conformance
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_unicode_data_conformance>"
            "${VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR}"
    )

    set_tests_properties(vnm_terminal_unicode_data_conformance PROPERTIES
        LABELS "conformance;unicode"
        TIMEOUT 120
    )

    if(VNM_TERMINAL_UNICODE_ASPIRATIONAL_CONFORMANCE)
        add_test(
            NAME vnm_terminal_unicode_data_aspirational_conformance
            COMMAND
                "${CMAKE_COMMAND}" -E env
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_unicode_data_conformance>"
                "${VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR}"
                "--include-aspirational"
        )

        set_tests_properties(vnm_terminal_unicode_data_aspirational_conformance PROPERTIES
            LABELS "conformance;unicode;aspirational"
            TIMEOUT 120
        )
    endif()
endif()

if((NOT VNM_TERMINAL_CAPTURE_REPLAY_DIR STREQUAL "") OR
    (NOT VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR STREQUAL ""))
    add_executable(vnm_terminal_capture_replay_conformance
        conformance/capture_replay_conformance_tests.cpp
    )

    target_link_libraries(vnm_terminal_capture_replay_conformance PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_capture_replay_conformance PROPERTIES
        AUTOMOC OFF
    )

    if(NOT VNM_TERMINAL_CAPTURE_REPLAY_DIR STREQUAL "")
        if(NOT IS_DIRECTORY "${VNM_TERMINAL_CAPTURE_REPLAY_DIR}")
            message(FATAL_ERROR
                "VNM_TERMINAL_CAPTURE_REPLAY_DIR is not a directory: "
                "${VNM_TERMINAL_CAPTURE_REPLAY_DIR}")
        endif()

        add_test(
            NAME vnm_terminal_capture_replay_conformance
            COMMAND
                "${CMAKE_COMMAND}" -E env
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_capture_replay_conformance>"
                "${VNM_TERMINAL_CAPTURE_REPLAY_DIR}"
        )

        set_tests_properties(vnm_terminal_capture_replay_conformance PROPERTIES
            LABELS "conformance;capture-replay"
            TIMEOUT 180
        )
    endif()

    if(NOT VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR STREQUAL "")
        if(NOT IS_DIRECTORY "${VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR}")
            message(FATAL_ERROR
                "VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR is not a directory: "
                "${VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR}")
        endif()

        add_test(
            NAME vnm_terminal_graphics_capture_replay_conformance
            COMMAND
                "${CMAKE_COMMAND}" -E env
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_capture_replay_conformance>"
                "${VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR}"
        )

        set_tests_properties(vnm_terminal_graphics_capture_replay_conformance PROPERTIES
            LABELS "conformance;graphics;capture-replay"
            TIMEOUT 180
        )
    endif()
endif()

if(NOT VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR STREQUAL "")
    if(NOT IS_DIRECTORY "${VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR}")
        message(FATAL_ERROR
            "VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR is not a directory: "
            "${VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR}")
    endif()

    add_executable(vnm_terminal_parser_fuzz_smoke
        conformance/parser_libfuzzer_harness.cpp
    )

    target_link_libraries(vnm_terminal_parser_fuzz_smoke PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_parser_fuzz_smoke PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_parser_fuzz_smoke
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_parser_fuzz_smoke>"
            "${VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR}"
    )

    set_tests_properties(vnm_terminal_parser_fuzz_smoke PROPERTIES
        LABELS "conformance;fuzz;parser"
        TIMEOUT 120
    )
endif()

if((NOT VNM_TERMINAL_LIBVTERM_INCLUDE_DIR STREQUAL "") OR
    (NOT VNM_TERMINAL_LIBVTERM_LIBRARY STREQUAL "") OR
    (NOT VNM_TERMINAL_LIBVTERM_CORPUS_DIR STREQUAL ""))
    if(NOT IS_DIRECTORY "${VNM_TERMINAL_LIBVTERM_INCLUDE_DIR}")
        message(FATAL_ERROR
            "VNM_TERMINAL_LIBVTERM_INCLUDE_DIR is not a directory: "
            "${VNM_TERMINAL_LIBVTERM_INCLUDE_DIR}")
    endif()
    if(NOT EXISTS "${VNM_TERMINAL_LIBVTERM_LIBRARY}")
        message(FATAL_ERROR
            "VNM_TERMINAL_LIBVTERM_LIBRARY does not exist: "
            "${VNM_TERMINAL_LIBVTERM_LIBRARY}")
    endif()
    if(NOT IS_DIRECTORY "${VNM_TERMINAL_LIBVTERM_CORPUS_DIR}")
        message(FATAL_ERROR
            "VNM_TERMINAL_LIBVTERM_CORPUS_DIR is not a directory: "
            "${VNM_TERMINAL_LIBVTERM_CORPUS_DIR}")
    endif()

    add_executable(vnm_terminal_libvterm_differential
        conformance/libvterm_differential_tests.cpp
    )

    target_include_directories(vnm_terminal_libvterm_differential PRIVATE
        "${VNM_TERMINAL_LIBVTERM_INCLUDE_DIR}"
    )

    target_link_libraries(vnm_terminal_libvterm_differential PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
        "${VNM_TERMINAL_LIBVTERM_LIBRARY}"
    )

    set_target_properties(vnm_terminal_libvterm_differential PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_libvterm_differential
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_libvterm_differential>"
            "${VNM_TERMINAL_LIBVTERM_CORPUS_DIR}"
    )

    set_tests_properties(vnm_terminal_libvterm_differential PROPERTIES
        LABELS "conformance;libvterm"
        TIMEOUT 180
    )
endif()

if(VNM_TERMINAL_BUILD_LIBFUZZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR
            "VNM_TERMINAL_BUILD_LIBFUZZER requires a Clang compiler")
    endif()

    add_executable(vnm_terminal_parser_libfuzzer
        conformance/parser_libfuzzer_harness.cpp
    )

    target_compile_definitions(vnm_terminal_parser_libfuzzer PRIVATE
        VNM_TERMINAL_LIBFUZZER
    )

    target_compile_options(vnm_terminal_parser_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined
    )

    target_link_options(vnm_terminal_parser_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined
    )

    target_link_libraries(vnm_terminal_parser_libfuzzer PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_parser_libfuzzer PROPERTIES
        AUTOMOC OFF
    )
endif()

vnm_terminal_add_external_conformance_command(
    vnm_terminal_external_libvterm_diff
    "conformance;libvterm;external"
    "${VNM_TERMINAL_LIBVTERM_DIFF_COMMAND}")

vnm_terminal_add_external_conformance_command(
    vnm_terminal_external_graphics_conformance
    "conformance;graphics;external"
    "${VNM_TERMINAL_GRAPHICS_CONFORMANCE_COMMAND}")

add_executable(vnm_terminal_qt_posture
    qt_posture/qt_posture_tests.cpp
)

set_target_properties(vnm_terminal_qt_posture PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_qt_posture
    COMMAND
        "$<TARGET_FILE:vnm_terminal_qt_posture>"
        "${CMAKE_COMMAND}"
        "${CMAKE_GENERATOR}"
        "$<IF:$<BOOL:${CMAKE_MAKE_PROGRAM}>,${CMAKE_MAKE_PROGRAM},->"
        "${CMAKE_SOURCE_DIR}"
        "${CMAKE_BINARY_DIR}/qt_posture_cases"
)

vnm_terminal_add_test(vnm_terminal_screen_basic
    screen_basic/basic_model_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_search_index
    search_index/search_index_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_screen_sgr
    screen_sgr/sgr_model_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_screen_operations
    screen_operations/model_ops_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_screen_alternate
    screen_alternate/alternate_screen_tests.cpp
)

vnm_terminal_add_test(vnm_terminal_terminal_modes
    terminal_modes/private_modes_tests.cpp
)

add_executable(vnm_terminal_wheel_gesture
    wheel_gesture/wheel_gesture_tests.cpp
)

target_link_libraries(vnm_terminal_wheel_gesture PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

set_target_properties(vnm_terminal_wheel_gesture PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_wheel_gesture
    COMMAND
        "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        ${vnm_terminal_qt_unscaled_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_wheel_gesture>"
)

vnm_terminal_add_test(vnm_terminal_viewport
    viewport/viewport_controller_tests.cpp
)

add_executable(vnm_terminal_touch_selection touch_selection/touch_selection_tests.cpp)
target_link_libraries(vnm_terminal_touch_selection PRIVATE
    vnm_terminal_surface::vnm_terminal_surface Qt6::Test)
set_target_properties(vnm_terminal_touch_selection PROPERTIES AUTOMOC OFF)
add_test(NAME vnm_terminal_touch_selection
    COMMAND "${CMAKE_COMMAND}" -E env
        ${vnm_terminal_qt_offscreen_environment}
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_touch_selection>")

add_executable(vnm_terminal_backend_session
    backend_session/backend_session_tests.cpp
)

target_link_libraries(vnm_terminal_backend_session PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

target_compile_definitions(vnm_terminal_backend_session PRIVATE
    VNM_TERMINAL_TRANSCRIPT_CAPTURE_REPLAY_ENABLED=$<BOOL:${VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY}>
)

set_target_properties(vnm_terminal_backend_session PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_backend_session_resize_frontier
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_backend_session>"
        --resize-frontier-only
)
set_tests_properties(vnm_terminal_backend_session_resize_frontier PROPERTIES
    LABELS "conformance;input;resize"
    TIMEOUT 30
)

add_test(
    NAME vnm_terminal_backend_session
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_backend_session>"
        --core-only
)

add_executable(vnm_terminal_backend_output_capture
    backend_output_capture/backend_output_capture_tests.cpp
)

target_link_libraries(vnm_terminal_backend_output_capture PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
)

target_compile_definitions(vnm_terminal_backend_output_capture PRIVATE
    VNM_TERMINAL_CAPTURE_TEST_HOOKS=1
)

set_target_properties(vnm_terminal_backend_output_capture PROPERTIES
    AUTOMOC OFF
)

add_test(
    NAME vnm_terminal_backend_output_capture
    COMMAND
        "${CMAKE_COMMAND}" -E env
        "${vnm_terminal_qt_runtime_path}"
        "$<TARGET_FILE:vnm_terminal_backend_output_capture>"
)

set_tests_properties(vnm_terminal_backend_output_capture PROPERTIES
    TIMEOUT 60
)

if(WIN32)
    add_executable(vnm_terminal_windows_conpty_backend
        windows_conpty_backend/windows_conpty_backend_tests.cpp
        windows_conpty_backend/store_powershell_fixture.cpp
        windows_conpty_backend/native_lifecycle_tests.cpp
    )

    # Kept out of vnm_terminal_test_process_targets: that setup replaces the
    # error mode at startup, and this program reports the one it inherited.
    add_executable(vnm_terminal_error_mode_reporter
        windows_conpty_backend/error_mode_reporter.cpp
    )

    add_dependencies(vnm_terminal_windows_conpty_backend
        vnm_terminal_canvas_fixture
        vnm_terminal_error_mode_reporter
    )

    target_link_libraries(vnm_terminal_windows_conpty_backend PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
        shell32
    )

    set_target_properties(vnm_terminal_windows_conpty_backend PROPERTIES
        AUTOMOC OFF
    )

    # Public CI exports this small native harness so Store-package checks can
    # also run on a workstation without rebuilding the surface there.
    set(conpty_test_artifact_dir "${PROJECT_BINARY_DIR}/conpty-native-check")
    add_custom_target(vnm_terminal_windows_conpty_test_artifact
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${conpty_test_artifact_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>" "${conpty_test_artifact_dir}/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
            "$<TARGET_FILE:vnm_terminal_error_mode_reporter>" "${conpty_test_artifact_dir}/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            $<TARGET_RUNTIME_DLLS:vnm_terminal_windows_conpty_backend> "${conpty_test_artifact_dir}/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/windows_conpty_backend/run_store_powershell.ps1"
            "${conpty_test_artifact_dir}/"
        COMMAND "$<TARGET_FILE_DIR:Qt6::Core>/windeployqt.exe"
            --compiler-runtime --no-translations --no-opengl-sw
            --dir "${conpty_test_artifact_dir}"
            "${conpty_test_artifact_dir}/$<TARGET_FILE_NAME:vnm_terminal_windows_conpty_backend>"
        DEPENDS vnm_terminal_windows_conpty_backend
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
    vnm_terminal_deploy_conpty(vnm_terminal_windows_conpty_test_artifact
        DESTINATION "${conpty_test_artifact_dir}")

    get_property(vnm_terminal_conpty_package_dir GLOBAL PROPERTY vnm_terminal_conpty_package_dir)
    add_test(NAME vnm_terminal_conpty_runtime_package
        COMMAND "${CMAKE_COMMAND}"
            "-Dpackage_dir=${vnm_terminal_conpty_package_dir}"
            "-Dhelper_file=${PROJECT_SOURCE_DIR}/cmake/vnm_terminal_conpty.cmake"
            "-Druntime_dir=$<TARGET_FILE_DIR:vnm_terminal_windows_conpty_backend>"
            "-DCMAKE_SIZEOF_VOID_P=${CMAKE_SIZEOF_VOID_P}"
            "-DCMAKE_CXX_COMPILER_ARCHITECTURE_ID=${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}"
            "-DCMAKE_SYSTEM_PROCESSOR=${CMAKE_SYSTEM_PROCESSOR}"
            -P "${PROJECT_SOURCE_DIR}/tests/conpty_package/verify_runtime.cmake")
    set_tests_properties(vnm_terminal_conpty_runtime_package PROPERTIES LABELS "package;windows;conpty")

    add_test(
        NAME vnm_terminal_windows_conpty_backend
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
            "$<TARGET_FILE:vnm_terminal_error_mode_reporter>"
    )

    add_test(NAME vnm_terminal_windows_conpty_native_lifecycle
        COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>" --native-lifecycle)
    set_tests_properties(vnm_terminal_windows_conpty_native_lifecycle PROPERTIES
        LABELS "conformance;windows;conpty;lifecycle" TIMEOUT 180)

    add_test(NAME vnm_terminal_windows_conpty_failed_start_handshake
        COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>" --failed-start-da1
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>")
    set_tests_properties(vnm_terminal_windows_conpty_failed_start_handshake PROPERTIES
        LABELS "conformance;windows;conpty;start-failure" TIMEOUT 120)

    add_test(
        NAME vnm_terminal_windows_conpty_process_snapshot
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --process-snapshot
    )
    set_tests_properties(vnm_terminal_windows_conpty_process_snapshot PROPERTIES
        LABELS "conformance;windows;conpty;process-snapshot"
        TIMEOUT 120
    )

    add_test(
        NAME vnm_terminal_windows_conpty_store_powershell
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --store-powershell-root
    )
    set_tests_properties(vnm_terminal_windows_conpty_store_powershell PROPERTIES
        LABELS "conformance;windows;conpty;store-powershell"
        SKIP_RETURN_CODE 77
        TIMEOUT 120
    )

    add_test(
        NAME vnm_terminal_windows_conpty_close_ownership
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --close-ownership
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )
    set_tests_properties(vnm_terminal_windows_conpty_close_ownership PROPERTIES
        LABELS "conformance;windows;conpty;shutdown"
        TIMEOUT 180
    )

    add_test(
        NAME vnm_terminal_windows_conpty_held_resize_stop
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --held-resize-stop
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )
    set_tests_properties(vnm_terminal_windows_conpty_held_resize_stop PROPERTIES
        LABELS "conformance;windows;conpty;shutdown"
        TIMEOUT 120
    )

    add_test(
        NAME vnm_terminal_windows_conpty_sixel_cursor_sync
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --sixel-cursor-sync
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )
    set_tests_properties(vnm_terminal_windows_conpty_sixel_cursor_sync PROPERTIES
        LABELS "conformance;windows;conpty;sixel"
        TIMEOUT 180
    )

    add_test(
        NAME vnm_terminal_windows_conpty_async_resize_stop
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --async-held-resize-stop
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )
    set_tests_properties(vnm_terminal_windows_conpty_async_resize_stop PROPERTIES
        LABELS "conformance;windows;conpty;resize;shutdown"
        TIMEOUT 120
    )

    add_test(
        NAME vnm_terminal_windows_conpty_escape_transport
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --escape-input-transport
    )
    set_tests_properties(vnm_terminal_windows_conpty_escape_transport PROPERTIES
        LABELS "conformance;windows;conpty;input;escape"
        TIMEOUT 300
    )

    add_test(
        NAME vnm_terminal_windows_native_cmd
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-script
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )
    add_test(
        NAME vnm_terminal_windows_native_cmd_startup_growth
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-startup-growth
    )
    set_tests_properties(vnm_terminal_windows_native_cmd_startup_growth PROPERTIES
        LABELS "conformance;windows;conpty;resize"
        TIMEOUT 180
    )
    add_test(
        NAME vnm_terminal_windows_native_cmd_resize
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-resize
    )
    set_tests_properties(vnm_terminal_windows_native_cmd_resize PROPERTIES
        LABELS "conformance;windows;conpty"
        TIMEOUT 180
    )
    add_test(
        NAME vnm_terminal_windows_native_cmd_alternate_resize
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-alternate-resize
    )
    set_tests_properties(vnm_terminal_windows_native_cmd_alternate_resize PROPERTIES
        LABELS "conformance;windows;conpty;resize"
        TIMEOUT 180
    )
    add_test(
        NAME vnm_terminal_windows_native_cmd_alternate_entry
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-alternate-entry
    )
    set_tests_properties(vnm_terminal_windows_native_cmd_alternate_entry PROPERTIES
        LABELS "conformance;windows;conpty"
        TIMEOUT 120
    )
    add_test(
        NAME vnm_terminal_windows_native_cmd_resize_text_below
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_windows_conpty_backend>"
            --native-cmd-resize-text-below
    )
    set_tests_properties(vnm_terminal_windows_native_cmd_resize_text_below PROPERTIES
        LABELS "conformance;windows;conpty;resize"
        TIMEOUT 120
    )

    set_tests_properties(vnm_terminal_windows_native_cmd PROPERTIES
        LABELS "conformance;windows;conpty"
        TIMEOUT 300
    )

    set_tests_properties(vnm_terminal_windows_conpty_backend PROPERTIES
        LABELS "conformance;windows;conpty"
        # This suite drives real ConPTY sessions and PowerShell fixtures, so its
        # runtime tracks host load rather than its own work: ~10s idle, ~58s on a
        # cold ASan run, and ~80s measured under full CPU saturation. At 120s a
        # busy CI runner was hitting the ceiling and reporting a timeout rather
        # than a result, which cost reruns. A real hang is still caught, just
        # with headroom over the slowest legitimate run.
        TIMEOUT 300
    )
endif()

if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    add_executable(vnm_terminal_posix_pty_foreground_interrupt
        posix_pty_backend/foreground_interrupt_tests.cpp
        posix_pty_backend/foreground_interrupt_fixture.cpp
    )
    target_link_libraries(vnm_terminal_posix_pty_foreground_interrupt PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )
    set_target_properties(vnm_terminal_posix_pty_foreground_interrupt PROPERTIES
        AUTOMOC OFF
    )
    add_test(
        NAME vnm_terminal_posix_pty_foreground_interrupt
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_posix_pty_foreground_interrupt>"
    )
    set_tests_properties(vnm_terminal_posix_pty_foreground_interrupt PROPERTIES
        LABELS "conformance;posix;pty"
        TIMEOUT 20
    )

    add_executable(vnm_terminal_posix_pty_backend
        posix_pty_backend/posix_pty_backend_tests.cpp
    )

    add_executable(vnm_terminal_posix_executable_lookup
        posix_pty_backend/executable_lookup_tests.cpp)
    target_link_libraries(vnm_terminal_posix_executable_lookup PRIVATE
        vnm_terminal_surface::vnm_terminal_surface)
    set_target_properties(vnm_terminal_posix_executable_lookup PROPERTIES AUTOMOC OFF)
    add_test(NAME vnm_terminal_posix_executable_lookup
        COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_posix_executable_lookup>")
    set_tests_properties(vnm_terminal_posix_executable_lookup PROPERTIES
        LABELS "conformance;posix;pty" TIMEOUT 90)

    add_executable(vnm_terminal_posix_pty_descriptor_inheritance
        posix_pty_backend/descriptor_inheritance_tests.cpp)
    target_link_libraries(vnm_terminal_posix_pty_descriptor_inheritance PRIVATE
        vnm_terminal_surface::vnm_terminal_surface)
    target_include_directories(vnm_terminal_posix_pty_descriptor_inheritance PRIVATE "${PROJECT_SOURCE_DIR}/src")
    set_target_properties(vnm_terminal_posix_pty_descriptor_inheritance PROPERTIES AUTOMOC OFF)
    add_test(NAME vnm_terminal_posix_pty_descriptor_inheritance
        COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_posix_pty_descriptor_inheritance>")
    set_tests_properties(vnm_terminal_posix_pty_descriptor_inheritance PROPERTIES
        LABELS "conformance;posix;pty;descriptors" TIMEOUT 30)

    add_executable(vnm_terminal_posix_pty_exit_output
        posix_pty_backend/exit_output_tests.cpp
        posix_pty_backend/exit_output_fixture.cpp)
    target_link_libraries(vnm_terminal_posix_pty_exit_output PRIVATE
        vnm_terminal_surface::vnm_terminal_surface)
    target_include_directories(vnm_terminal_posix_pty_exit_output PRIVATE "${PROJECT_SOURCE_DIR}/src")
    set_target_properties(vnm_terminal_posix_pty_exit_output PROPERTIES AUTOMOC OFF)
    if(APPLE)
        set(vnm_terminal_exit_output_cases finite small flow silent hangup bounded_reset graceful_cleanup_tail)
    else()
        set(vnm_terminal_exit_output_cases finite small flow external silent reset cleanup_tail)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND vnm_terminal_exit_output_cases peer_failure)
    endif()
    foreach(scenario IN LISTS vnm_terminal_exit_output_cases)
        add_test(NAME vnm_terminal_posix_pty_exit_output_${scenario}
            COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_posix_pty_exit_output>" "${scenario}")
        set_tests_properties(vnm_terminal_posix_pty_exit_output_${scenario} PROPERTIES
            LABELS "conformance;posix;pty" TIMEOUT 45)
    endforeach()

    add_dependencies(vnm_terminal_posix_pty_backend
        vnm_terminal_canvas_fixture
    )

    target_link_libraries(vnm_terminal_posix_pty_backend PRIVATE
        vnm_terminal_surface::vnm_terminal_surface
    )

    set_target_properties(vnm_terminal_posix_pty_backend PROPERTIES
        AUTOMOC OFF
    )

    add_test(
        NAME vnm_terminal_posix_pty_backend
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_posix_pty_backend>"
            "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
    )

    set_tests_properties(vnm_terminal_posix_pty_backend PROPERTIES
        LABELS "conformance;posix;pty"
        TIMEOUT 120
    )

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(vnm_terminal_posix_pty_readiness
            posix_pty_backend/readiness_tests.cpp)
        target_link_libraries(vnm_terminal_posix_pty_readiness PRIVATE
            vnm_terminal_surface::vnm_terminal_surface)
        target_include_directories(vnm_terminal_posix_pty_readiness PRIVATE "${PROJECT_SOURCE_DIR}/src")
        set_target_properties(vnm_terminal_posix_pty_readiness PROPERTIES AUTOMOC OFF)
        foreach(scenario IN ITEMS
            quiet capacity wake_eintr wake_full
            callback_revoke callback_terminate callback_root_exit callback_destroy drain_deadline)
            add_test(NAME vnm_terminal_posix_pty_readiness_${scenario}
                COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
                    "$<TARGET_FILE:vnm_terminal_posix_pty_readiness>" "${scenario}")
            set_tests_properties(vnm_terminal_posix_pty_readiness_${scenario} PROPERTIES
                LABELS "conformance;posix;pty;readiness" TIMEOUT 45)
        endforeach()

        add_executable(vnm_terminal_posix_pty_foreground_pipeline
            posix_pty_backend/foreground_pipeline_tests.cpp)
        target_link_libraries(vnm_terminal_posix_pty_foreground_pipeline PRIVATE
            vnm_terminal_surface::vnm_terminal_surface)
        set_target_properties(vnm_terminal_posix_pty_foreground_pipeline PROPERTIES AUTOMOC OFF)
        add_test(NAME vnm_terminal_posix_pty_foreground_pipeline
            COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_posix_pty_foreground_pipeline>")
        set_tests_properties(vnm_terminal_posix_pty_foreground_pipeline PROPERTIES
            LABELS "conformance;posix;pty;shutdown" TIMEOUT 30)

        add_test(NAME vnm_terminal_posix_pty_foreground_cleanup
            COMMAND "${CMAKE_COMMAND}" -E env "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_posix_pty_backend>" --foreground-cleanup)
        set_tests_properties(vnm_terminal_posix_pty_foreground_cleanup PROPERTIES
            LABELS "conformance;posix;pty;shutdown" TIMEOUT 30)

        add_test(
            NAME vnm_terminal_posix_pty_backend_failed_start_retries
            COMMAND
                "${CMAKE_COMMAND}" -E env
                "${vnm_terminal_qt_runtime_path}"
                "$<TARGET_FILE:vnm_terminal_posix_pty_backend>"
                "--failed-start-retries"
                "$<TARGET_FILE:vnm_terminal_canvas_fixture>"
        )

        set_tests_properties(vnm_terminal_posix_pty_backend_failed_start_retries PROPERTIES
            LABELS "conformance;posix;pty;start-failure"
            TIMEOUT 120
        )
    endif()
endif()

set(vnm_terminal_test_process_targets
    vnm_terminal_canvas_fixture
    vnm_terminal_profiler
    vnm_terminal_sixel_placement
    vnm_terminal_sequence_matrix
    vnm_terminal_canvas_fixture_contract
    vnm_terminal_qt_render_smoke
    vnm_terminal_qt_metrics
    vnm_terminal_profile_text
    vnm_terminal_diagnostics_text_layout
    vnm_terminal_diagnostics_schema_sync
    vnm_terminal_canvas_contract
    vnm_terminal_canvas_status
    vnm_terminal_canvas_renderer
    vnm_terminal_renderer_surface_format
    vnm_terminal_qsg_atlas
    vnm_terminal_msdf_availability
    vnm_terminal_input_encoder
    vnm_terminal_surface_host
    vnm_terminal_behavior_smoke
    vnm_terminal_parser_randomized
    vnm_terminal_qt_posture
    vnm_terminal_wheel_gesture
    vnm_terminal_backend_session
    vnm_terminal_touch_selection
    vnm_terminal_backend_output_capture
)

if(TARGET vnm_terminal_transcript)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_transcript
    )
endif()

if(WIN32)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_windows_conpty_backend
    )
endif()

if(TARGET vnm_terminal_posix_pty_backend)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_posix_pty_backend
        vnm_terminal_posix_executable_lookup
        vnm_terminal_posix_pty_descriptor_inheritance
        vnm_terminal_posix_pty_exit_output
        vnm_terminal_posix_pty_foreground_interrupt
    )
endif()

if(TARGET vnm_terminal_compat_smoke)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_compat_smoke
    )
endif()

if(TARGET vnm_terminal_posix_pty_foreground_pipeline)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_posix_pty_foreground_pipeline
    )
endif()

if(TARGET vnm_terminal_posix_pty_readiness)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_posix_pty_readiness
    )
endif()

add_test(NAME vnm_terminal_surface_package_prefix
    COMMAND "${CMAKE_COMMAND}"
        -S "${CMAKE_CURRENT_SOURCE_DIR}/package_prefix"
        -B "${CMAKE_CURRENT_BINARY_DIR}/package_prefix"
        "-DSURFACE_SOURCE_DIR=${PROJECT_SOURCE_DIR}")
set_tests_properties(vnm_terminal_surface_package_prefix PROPERTIES
    LABELS "package;windows;conpty" TIMEOUT 30)

if(TARGET vnm_terminal_unicode_data_conformance)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_unicode_data_conformance
    )
endif()

if(TARGET vnm_terminal_capture_replay_conformance)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_capture_replay_conformance
    )
endif()

if(TARGET vnm_terminal_parser_fuzz_smoke)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_parser_fuzz_smoke
    )
endif()

if(TARGET vnm_terminal_libvterm_differential)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_libvterm_differential
    )
endif()

if(TARGET vnm_terminal_parser_libfuzzer)
    list(APPEND vnm_terminal_test_process_targets
        vnm_terminal_parser_libfuzzer
    )
endif()

add_test(
    NAME vnm_terminal_surface_rejects_distribution_transcript_build
    COMMAND
        "${CMAKE_COMMAND}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dsource_dir=${PROJECT_SOURCE_DIR}"
        "-Dbinary_dir=${CMAKE_CURRENT_BINARY_DIR}/vnm_terminal_surface_distribution_guard"
        "-Dexpected_regex=VNM_TERMINAL_DISTRIBUTION_BUILD=ON requires"
        -P "${PROJECT_SOURCE_DIR}/tools/expect_configure_failure.cmake"
)

set_tests_properties(vnm_terminal_surface_rejects_distribution_transcript_build PROPERTIES
    TIMEOUT 30
)

if(PROJECT_VERSION_PATCH GREATER 0)
    math(EXPR vnm_terminal_surface_previous_patch
        "${PROJECT_VERSION_PATCH} - 1")
    set(vnm_terminal_surface_previous_version
        "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${vnm_terminal_surface_previous_patch}")
elseif(PROJECT_VERSION_MINOR GREATER 0)
    math(EXPR vnm_terminal_surface_previous_minor
        "${PROJECT_VERSION_MINOR} - 1")
    set(vnm_terminal_surface_previous_version
        "${PROJECT_VERSION_MAJOR}.${vnm_terminal_surface_previous_minor}.0")
elseif(PROJECT_VERSION_MAJOR GREATER 0)
    math(EXPR vnm_terminal_surface_previous_major
        "${PROJECT_VERSION_MAJOR} - 1")
    set(vnm_terminal_surface_previous_version
        "${vnm_terminal_surface_previous_major}.0.0")
else()
    message(FATAL_ERROR
        "Cannot derive an older adjacent package version from ${PROJECT_VERSION}")
endif()
math(EXPR vnm_terminal_surface_next_patch "${PROJECT_VERSION_PATCH} + 1")
set(vnm_terminal_surface_next_version
    "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${vnm_terminal_surface_next_patch}")

add_test(
    NAME vnm_terminal_surface_package_consumer_builds
    COMMAND
        "${CMAKE_COMMAND}"
        "-DVNM_PACKAGE_DEPENDENCY_CONTEXT=${vnm_package_dependency_context}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dpackage_binary_dir=${vnm_package_binary_dir}"
        "-Dpackage_version=${PROJECT_VERSION}"
        "-Dabbreviated_package_version=${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}"
        "-Dprevious_package_version=${vnm_terminal_surface_previous_version}"
        "-Dnext_package_version=${vnm_terminal_surface_next_version}"
        "-Dinstall_config=$<CONFIG>"
        "-Dinstall_dir=${CMAKE_BINARY_DIR}/package_smoke/install"
        "-Dconsumer_source_dir=${PROJECT_SOURCE_DIR}/tests/package_smoke"
        "-Dconsumer_binary_dir=${CMAKE_BINARY_DIR}/package_smoke/consumer"
        "-Dqt6_dir=${Qt6_DIR}"
        -P "${PROJECT_SOURCE_DIR}/tests/package_smoke/expect_consumer_builds.cmake"
)

set_tests_properties(vnm_terminal_surface_package_consumer_builds PROPERTIES
    LABELS "package;posture"
    TIMEOUT 180
)

add_test(
    NAME vnm_terminal_surface_renderer_only_package_consumer_builds
    COMMAND
        "${CMAKE_COMMAND}"
        "-DVNM_PACKAGE_DEPENDENCY_CONTEXT=${vnm_package_dependency_context}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dsource_dir=${PROJECT_SOURCE_DIR}"
        "-Dproducer_binary_dir=${CMAKE_BINARY_DIR}/package_smoke/renderer_only_producer"
        "-Dinstall_dir=${CMAKE_BINARY_DIR}/package_smoke/renderer_only_install"
        "-Dconsumer_source_dir=${PROJECT_SOURCE_DIR}/tests/package_smoke_renderer_only"
        "-Dconsumer_binary_dir=${CMAKE_BINARY_DIR}/package_smoke/renderer_only_consumer"
        "-Dqt6_dir=${Qt6_DIR}"
        "-Dvnm_fonts_source_dir=${vnm_terminal_surface_fonts_source_dir}"
        "-Dinstall_config=$<CONFIG>"
        -P "${PROJECT_SOURCE_DIR}/tests/package_smoke_renderer_only/expect_consumer_builds.cmake"
)

set_tests_properties(
    vnm_terminal_surface_renderer_only_package_consumer_builds
    PROPERTIES
        LABELS "package;renderer;architecture"
        TIMEOUT 240
)

add_test(
    NAME vnm_terminal_surface_package_rejects_qt_private_api_minor_mismatch
    COMMAND
        "${CMAKE_COMMAND}"
        "-DVNM_PACKAGE_DEPENDENCY_CONTEXT=${vnm_package_dependency_context}"
        "-DVNM_TOOLCHAIN_CONTEXT=${CMAKE_CURRENT_BINARY_DIR}/nested-toolchain.cmake"
        "-Dpackage_binary_dir=${vnm_package_binary_dir}"
        "-Dinstall_config=$<CONFIG>"
        "-Dinstall_dir=${CMAKE_CURRENT_BINARY_DIR}/package_smoke_private_qt_minor/install"
        "-Dmismatch_install_dir=${CMAKE_CURRENT_BINARY_DIR}/package_smoke_private_qt_minor/mismatch_install"
        "-Dconsumer_source_dir=${PROJECT_SOURCE_DIR}/tests/package_smoke"
        "-Dconsumer_binary_dir=${CMAKE_CURRENT_BINARY_DIR}/package_smoke_private_qt_minor/consumer_build"
        "-Dqt6_dir=${Qt6_DIR}"
        "-Dqt_private_api_version_major=${VNM_TERMINAL_SURFACE_QT_PRIVATE_API_VERSION_MAJOR}"
        "-Dqt_private_api_version_minor=${VNM_TERMINAL_SURFACE_QT_PRIVATE_API_VERSION_MINOR}"
        -P "${PROJECT_SOURCE_DIR}/tests/package_smoke/expect_private_qt_minor_mismatch.cmake"
)

set_tests_properties(vnm_terminal_surface_package_rejects_qt_private_api_minor_mismatch PROPERTIES
    LABELS "package;posture"
    TIMEOUT 120
)

set_tests_properties(
    vnm_terminal_surface_package_consumer_builds
    vnm_terminal_surface_renderer_only_package_consumer_builds
    vnm_terminal_surface_package_rejects_qt_private_api_minor_mismatch
    PROPERTIES FIXTURES_REQUIRED vnm_surface_package)






foreach(vnm_terminal_test_process_target IN LISTS vnm_terminal_test_process_targets)
    vnm_terminal_configure_test_process(${vnm_terminal_test_process_target})
endforeach()
