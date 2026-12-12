if(NOT DEFINED BENCHMARK_EXE OR BENCHMARK_EXE STREQUAL "")
    message(FATAL_ERROR "BENCHMARK_EXE is required")
endif()

if(DEFINED QT_RUNTIME_DIR AND NOT QT_RUNTIME_DIR STREQUAL "")
    if(WIN32)
        set(ENV{PATH} "${QT_RUNTIME_DIR};$ENV{PATH}")
    elseif(APPLE)
        set(ENV{DYLD_LIBRARY_PATH} "${QT_RUNTIME_DIR}:$ENV{DYLD_LIBRARY_PATH}")
    else()
        set(ENV{LD_LIBRARY_PATH} "${QT_RUNTIME_DIR}:$ENV{LD_LIBRARY_PATH}")
    endif()
endif()

# The atlas uses five state-layer descriptors per frame. The probe adds
# eight content-layer descriptors and per-row descriptors.
set(frames 3)
math(EXPR state_layers "${frames} * 5")
math(EXPR all_layers "${frames} * 13")
set(benchmark_args
    --frames ${frames}
    --warmup-frames 1
    --rows 24
    --cols 80
    --dirty-rows 4
    --dirty-row-stride 7
    --text-pattern block
    --graphics-every 0)
execute_process(
    COMMAND "${BENCHMARK_EXE}" ${benchmark_args}
    RESULT_VARIABLE benchmark_result
    OUTPUT_VARIABLE benchmark_output
    ERROR_VARIABLE benchmark_error)
if(NOT benchmark_result EQUAL 0 OR
   NOT benchmark_output MATCHES "timing_endpoint=cpu_frame_build_complete" OR
   NOT benchmark_output MATCHES "frame_build_mode=atlas" OR
   NOT benchmark_output MATCHES "recipe_id=[^\n]+_frame_atlas" OR
   NOT benchmark_output MATCHES "frame_row_descriptors_built=0[\r\n]" OR
   NOT benchmark_output MATCHES "frame_layer_descriptors_built=${state_layers}[\r\n]")
    message(FATAL_ERROR
        "surface stress atlas frame contract failed with ${benchmark_result}\n"
        "stdout:\n${benchmark_output}\n"
        "stderr:\n${benchmark_error}")
endif()

execute_process(
    COMMAND "${BENCHMARK_EXE}" ${benchmark_args} --build-descriptors
    RESULT_VARIABLE benchmark_result
    OUTPUT_VARIABLE benchmark_output
    ERROR_VARIABLE benchmark_error)

if(NOT benchmark_result EQUAL 0 OR
   NOT benchmark_output MATCHES "timing_endpoint=cpu_frame_build_complete" OR
   NOT benchmark_output MATCHES "frame_build_mode=descriptors" OR
   NOT benchmark_output MATCHES "recipe_id=[^\n]+_frame_descriptors")
    message(FATAL_ERROR
        "surface stress benchmark failed with ${benchmark_result}\n"
        "stdout:\n${benchmark_output}\n"
        "stderr:\n${benchmark_error}")
endif()

if(NOT benchmark_output MATCHES "frame_row_descriptor_counters_available=true")
    message(FATAL_ERROR
        "surface stress descriptor availability contract missing\n"
        "stdout:\n${benchmark_output}")
endif()

if(NOT benchmark_output MATCHES
    "frame_row_descriptor_counter_semantics=frame_qsg_descriptor_reuse_counters")
    message(FATAL_ERROR
        "surface stress descriptor semantics contract missing\n"
        "stdout:\n${benchmark_output}")
endif()

if(NOT benchmark_output MATCHES "frame_row_descriptors_built=[1-9][0-9]*")
    message(FATAL_ERROR
        "surface stress row descriptor counter missing or zero\n"
        "stdout:\n${benchmark_output}")
endif()

if(NOT benchmark_output MATCHES "frame_layer_descriptors_built=${all_layers}[\r\n]")
    message(FATAL_ERROR
        "surface stress probe expected ${all_layers} layer descriptors\n"
        "stdout:\n${benchmark_output}")
endif()
