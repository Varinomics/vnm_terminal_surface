add_executable(vnm_terminal_search_incremental_benchmark
    search_incremental_benchmark.cpp
)
if(WIN32)
    vnm_terminal_deploy_conpty(vnm_terminal_search_incremental_benchmark)
endif()

target_link_libraries(vnm_terminal_search_incremental_benchmark PRIVATE
    vnm_terminal_surface::vnm_terminal_surface
    Qt6::Core
)

if(WIN32)
    target_link_libraries(vnm_terminal_search_incremental_benchmark PRIVATE
        psapi
    )
endif()

set_target_properties(vnm_terminal_search_incremental_benchmark PROPERTIES
    AUTOMOC OFF
)

if(MSVC)
    target_compile_options(vnm_terminal_search_incremental_benchmark PRIVATE
        /FS
    )
endif()

if(WIN32)
    set(vnm_terminal_search_benchmark_qt_runtime_path
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>$<SEMICOLON>$ENV{PATH}")
elseif(APPLE)
    set(vnm_terminal_search_benchmark_qt_runtime_path
        "DYLD_LIBRARY_PATH=$<TARGET_FILE_DIR:Qt6::Core>:$ENV{DYLD_LIBRARY_PATH}")
else()
    set(vnm_terminal_search_benchmark_qt_runtime_path
        "LD_LIBRARY_PATH=$<TARGET_FILE_DIR:Qt6::Core>:$ENV{LD_LIBRARY_PATH}")
endif()

if(vnm_terminal_surface_testing_enabled AND TARGET vnm_terminal_search_incremental_benchmark)
    add_test(
        NAME vnm_terminal_search_incremental_benchmark_validate
        COMMAND
            "${CMAKE_COMMAND}" -E env
            "${vnm_terminal_search_benchmark_qt_runtime_path}"
            "$<TARGET_FILE:vnm_terminal_search_incremental_benchmark>"
            "--iterations" "1"
            "--warmup" "0"
            "--scrollback-limit" "2000"
            "--rows" "24"
            "--columns" "80"
            "--published-lines" "8"
            "--match-stride" "17"
            "--navigation-steps" "2048"
            "--validate-json"
            "--quiet"
    )

    set_tests_properties(vnm_terminal_search_incremental_benchmark_validate PROPERTIES
        LABELS "readiness;benchmark;search"
        TIMEOUT 300
    )
endif()
