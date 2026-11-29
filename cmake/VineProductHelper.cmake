# vn_add_product — one installed application: its subsystem, name, grouping and install rule.
#
# Usage:
#
#     vn_add_product(<target> GUI|CONSOLE [ID <product_id>])
#
# @param target  The executable target, already created by add_executable() / qt_add_executable().
# @param kind    GUI: a windowed product (WIN32_EXECUTABLE TRUE, a macOS bundle). CONSOLE: stdout/stderr stay attached on
#                Windows (WIN32_EXECUTABLE FALSE), which is the whole reason a console product exists.
# @param ID      Optional stable, lower-case, path-safe product id. It names the executable (OUTPUT_NAME), the product
#                plugin domain `plugins/vine/apps/<product_id>` and the `AppConfig::product_id` the host must declare.
#                Omitted: the executable keeps the target's name and the product scans the shared plugin domain only.
#
# This helper writes the PRODUCT side of the distribution layout; the plugin side is vn_add_plugin() in
# VinePluginHelper.cmake. Both derive the build-tree layout from CMAKE_RUNTIME_OUTPUT_DIRECTORY and the installed layout
# from CMAKE_INSTALL_BINDIR - never from one executable's location, so either side builds without the other.
#
# The kind is a required argument and not a default: a product that silently gets the wrong subsystem has no stdout on
# Windows (a console tool) or flashes a console window (a GUI product), and neither failure is visible from the build.
function(vn_add_product target kind)
    cmake_parse_arguments(ARG "" "ID" "" ${ARGN})
    if("${target}" STREQUAL "" OR NOT TARGET "${target}")
        message(FATAL_ERROR "vn_add_product(): '${target}' is not a target; call it after add_executable()")
    endif()
    if(NOT "${kind}" STREQUAL "GUI" AND NOT "${kind}" STREQUAL "CONSOLE")
        message(FATAL_ERROR "vn_add_product(${target}): kind must be GUI or CONSOLE, not '${kind}'")
    endif()

    if(DEFINED ARG_ID AND NOT "${ARG_ID}" STREQUAL "")
        # The id is an executable name and a directory name (plugins/vine/apps/<id>): lower-case ASCII, digits, '-' and
        # '_'. Rejecting the rest here is cheaper than a runtime discovery that silently scans nothing (N12).
        if(NOT ARG_ID MATCHES "^[a-z0-9][a-z0-9_-]*$")
            message(FATAL_ERROR
                "vn_add_product(${target}): ID '${ARG_ID}' is not a path-safe product id "
                "(lower-case letters, digits, '-' and '_')")
        endif()
        set_target_properties(${target} PROPERTIES OUTPUT_NAME ${ARG_ID})
        set(VN_PRODUCT_ID "${ARG_ID}" PARENT_SCOPE)
    else()
        set(VN_PRODUCT_ID "" PARENT_SCOPE)
    endif()

    if(kind STREQUAL "GUI")
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE)
        if(APPLE)
            set_target_properties(${target} PROPERTIES MACOSX_BUNDLE TRUE)
        endif()
    else()
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE FALSE)
    endif()
    set_target_properties(${target} PROPERTIES FOLDER vine/apps)

    install(TARGETS ${target}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    message(--------AddProduct:${target})
endfunction()
