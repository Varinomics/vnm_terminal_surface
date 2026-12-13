cmake_minimum_required(VERSION 3.21)

if(NOT EXISTS "${QSB}" OR NOT EXISTS "${MSDF_SHADER_DIR}/lcd_filter.glsl" OR NOT STAGING_DIR)
    message(FATAL_ERROR "Provide QSB, MSDF_SHADER_DIR from vnm_msdf_text, and STAGING_DIR")
endif()

# qsb runs fxc by name and can succeed with HLSL source if compilation fails.
find_program(_fxc NAMES fxc.exe PATHS ENV PATH NO_DEFAULT_PATH NO_CACHE REQUIRED)
set(_shaders "${CMAKE_CURRENT_LIST_DIR}/../resources/shaders")
string(RANDOM LENGTH 12 _suffix)
set(_work "${STAGING_DIR}/msdf-${_suffix}")
file(MAKE_DIRECTORY "${_work}")
configure_file("${MSDF_SHADER_DIR}/lcd_filter.glsl" "${_work}/lcd_filter.glsl" COPYONLY)

function(bake_msdf_stage stage glsl)
    set(_source "${_work}/atlas_msdf_text.${stage}")
    configure_file("${_shaders}/atlas_msdf_text.${stage}" "${_source}" COPYONLY)
    execute_process(COMMAND "${QSB}"
        --glsl "${glsl}" --hlsl 50 --msl 12 --fxc
        -o "${_source}.qsb" "${_source}"
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${QSB}" -x dxbc,50 -o "${_source}.dxbc" "${_source}.qsb"
        RESULT_VARIABLE _result)
    if(NOT _result STREQUAL "0" OR NOT EXISTS "${_source}.dxbc")
        message(FATAL_ERROR "Missing Shader Model 5.0 bytecode in ${_source}.qsb")
    endif()
    file(READ "${_source}.dxbc" _magic LIMIT 4 HEX)
    file(SIZE "${_source}.dxbc" _size)
    if(NOT _magic STREQUAL "44584243" OR _size LESS 32)
        message(FATAL_ERROR "Invalid DXBC header in ${_source}.qsb")
    endif()
endfunction()

bake_msdf_stage(vert "100 es,120,150,330")
bake_msdf_stage(frag "100 es,120,150")

# Keep both checked-in packages intact until both stages have passed.
foreach(_stage IN ITEMS vert frag)
    configure_file("${_work}/atlas_msdf_text.${_stage}.qsb"
        "${_shaders}/atlas_msdf_text.${_stage}.qsb" COPYONLY)
endforeach()
