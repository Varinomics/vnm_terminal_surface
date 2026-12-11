set(VNM_TERMINAL_QT_LICENSE_ROUTE "lgpl_dynamic" CACHE STRING
    "Qt license route: lgpl_dynamic, lgpl_static, or commercial")
set_property(CACHE VNM_TERMINAL_QT_LICENSE_ROUTE PROPERTY STRINGS
    "lgpl_dynamic"
    "lgpl_static"
    "commercial")

function(vnm_terminal_allowed_qt_targets out_var)
    set(${out_var}
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        PARENT_SCOPE)
endfunction()

function(vnm_terminal_allowed_qt_link_targets out_var)
    vnm_terminal_allowed_qt_targets(public_qt_targets)
    set(${out_var}
        ${public_qt_targets}
        Qt6::GuiPrivate
        Qt6::QuickPrivate
        PARENT_SCOPE)
endfunction()

function(vnm_terminal_validate_qt_target target)
    vnm_terminal_allowed_qt_targets(allowed_qt_targets)

    if(target MATCHES "^\\$<.*\\$<TARGET_OBJECTS:\\$<TARGET_NAME:vnm_terminal_surface_resources_[0-9]+>>>$")
        return()
    endif()

    if(target MATCHES "\\$<.*Qt6::")
        message(FATAL_ERROR
            "Qt generator expression ${target} is outside the Qt module allowlist")
    endif()

    if(NOT target MATCHES "^Qt6::")
        return()
    endif()

    if(NOT target IN_LIST allowed_qt_targets)
        message(FATAL_ERROR
            "Qt target ${target} is outside the Qt module allowlist")
    endif()
endfunction()

function(vnm_terminal_validate_qt_link_target target)
    vnm_terminal_allowed_qt_link_targets(allowed_qt_targets)
    set(normalized_target "${target}")

    if(target MATCHES "^\\$<LINK_ONLY:(Qt6::[A-Za-z0-9_]+)>$")
        set(normalized_target "${CMAKE_MATCH_1}")
    elseif(target MATCHES "\\$<.*Qt6::")
        message(FATAL_ERROR
            "Qt generator expression ${target} is outside the Qt module allowlist")
    endif()

    if(NOT normalized_target MATCHES "^Qt6::")
        return()
    endif()

    if(NOT normalized_target IN_LIST allowed_qt_targets)
        message(FATAL_ERROR
            "Qt target ${normalized_target} is outside the Qt module allowlist")
    endif()
endfunction()

function(vnm_terminal_validate_qt_posture)
    set(options)
    set(one_value_args)
    set(multi_value_args DIRECT_TARGETS)
    cmake_parse_arguments(PARSE_ARGV 0 posture
        "${options}" "${one_value_args}" "${multi_value_args}")

    if(posture_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR
            "Unexpected Qt posture arguments: ${posture_UNPARSED_ARGUMENTS}")
    endif()

    set(allowed_routes
        "lgpl_dynamic"
        "lgpl_static"
        "commercial")

    if(NOT VNM_TERMINAL_QT_LICENSE_ROUTE IN_LIST allowed_routes)
        message(FATAL_ERROR
            "VNM_TERMINAL_QT_LICENSE_ROUTE must be lgpl_dynamic, lgpl_static, or commercial")
    endif()

    vnm_terminal_allowed_qt_targets(allowed_qt_targets)

    foreach(target IN LISTS posture_DIRECT_TARGETS)
        vnm_terminal_validate_qt_target(${target})
    endforeach()

    if(VNM_TERMINAL_QT_LICENSE_ROUTE STREQUAL "commercial")
        return()
    endif()

    if(VNM_TERMINAL_QT_LICENSE_ROUTE STREQUAL "lgpl_static")
        set(required_target_type "STATIC_LIBRARY")
        set(required_linkage "static")
        if(DEFINED QT_FEATURE_shared AND QT_FEATURE_shared)
            message(FATAL_ERROR
                "The lgpl_static Qt route requires a static Qt build")
        endif()
    else()
        set(required_target_type "SHARED_LIBRARY")
        set(required_linkage "shared")
        if(DEFINED QT_FEATURE_shared AND NOT QT_FEATURE_shared)
            message(FATAL_ERROR
                "The lgpl_dynamic Qt route requires a shared Qt build")
        endif()
    endif()

    foreach(target IN LISTS posture_DIRECT_TARGETS)
        if(NOT TARGET ${target})
            message(FATAL_ERROR "Required Qt target ${target} is missing")
        endif()

        get_target_property(target_type ${target} TYPE)
        if(NOT target_type STREQUAL required_target_type)
            message(FATAL_ERROR
                "The ${VNM_TERMINAL_QT_LICENSE_ROUTE} Qt route requires ${target} to be a ${required_linkage} library")
        endif()
    endforeach()
endfunction()

function(vnm_terminal_validate_qt_link_interface target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "Target ${target} does not exist")
    endif()

    foreach(property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_target_property(linked_libraries ${target} ${property})
        if(NOT linked_libraries OR linked_libraries STREQUAL "linked_libraries-NOTFOUND")
            continue()
        endif()

        foreach(linked_library IN LISTS linked_libraries)
            vnm_terminal_validate_qt_link_target(${linked_library})
        endforeach()
    endforeach()
endfunction()
