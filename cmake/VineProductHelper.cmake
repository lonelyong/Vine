# vn_add_product — one installed application: its subsystem, name, grouping and install rule.
#
# Usage:
#
#     vn_add_product(<target> GUI|CONSOLE [ID <product_id>] [NAME <executable>])
#
# @param target  The executable target, already created by add_executable() / qt_add_executable().
# @param kind    GUI: a windowed product (WIN32_EXECUTABLE TRUE, a macOS bundle). CONSOLE: stdout/stderr stay attached on
#                Windows (WIN32_EXECUTABLE FALSE), which is the whole reason a console product exists.
# @param ID      Optional stable, lower-case, path-safe product id. It names the product plugin domain
#                `plugins/vine/<product_id>` and the `AppConfig::product_id` the host must declare.
#                The id is published to the target's C++ as the `VN_PRODUCT_ID` definition (empty when the product has
#                none), which `apps/BuildProductId.hpp` turns into `apps::kProductId`: the app reads its own id from
#                the build instead of stating it a second time, so the two cannot disagree (appfw-app-hosts.md §2.10).
#                It is also readable as the target property `VN_PRODUCT_ID`, so a consumer that has to model the
#                product - a test host, a deploy script - names it once, here, instead of repeating the literal.
#                Omitted: the product scans the shared plugin domain only.
# @param NAME    Optional executable file name (OUTPUT_NAME). Defaults to the id, then to the target's name. The id is
#                a plugin domain and NAME is a file, so one product can ship two front ends - a GUI and a console -
#                that share every product plugin while keeping their own executable name.
#
# This helper writes the PRODUCT side of the distribution layout; the plugin side is vn_add_plugin() in
# VinePluginHelper.cmake. Both derive the build-tree layout from CMAKE_RUNTIME_OUTPUT_DIRECTORY and the installed layout
# from CMAKE_INSTALL_BINDIR - never from one executable's location, so either side builds without the other.
#
# The kind is a required argument and not a default: a product that silently gets the wrong subsystem has no stdout on
# Windows (a console tool) or flashes a console window (a GUI product), and neither failure is visible from the build.
function(vn_add_product target kind)
    cmake_parse_arguments(ARG "" "ID;NAME" "" ${ARGN})
    if("${target}" STREQUAL "" OR NOT TARGET "${target}")
        message(FATAL_ERROR "vn_add_product(): '${target}' is not a target; call it after add_executable()")
    endif()
    if(NOT "${kind}" STREQUAL "GUI" AND NOT "${kind}" STREQUAL "CONSOLE")
        message(FATAL_ERROR "vn_add_product(${target}): kind must be GUI or CONSOLE, not '${kind}'")
    endif()

    if(DEFINED ARG_ID AND NOT "${ARG_ID}" STREQUAL "")
        # The id is a directory name (plugins/vine/<id>): lower-case ASCII, digits, '-' and '_'. Rejecting the rest here
        # is cheaper than a runtime discovery that silently scans nothing (N12).
        if(NOT ARG_ID MATCHES "^[a-z0-9][a-z0-9_-]*$")
            message(FATAL_ERROR
                "vn_add_product(${target}): ID '${ARG_ID}' is not a path-safe product id "
                "(lower-case letters, digits, '-' and '_')")
        endif()
        # The product root and a plugin's private directory share one slot below the plugin root, so the id must not be
        # a plugin's short name; vn_add_plugin() checks the other direction with the same list (appfw-plugin-system.md 2.7).
        get_property(_vn_plugin_names GLOBAL PROPERTY VN_PLUGIN_SHORT_NAMES)
        if(DEFINED _vn_plugin_names AND ARG_ID IN_LIST _vn_plugin_names)
            message(FATAL_ERROR
                "vn_add_product(${target}): ID '${ARG_ID}' is also a plugin's short name; the product root "
                "plugins/vine/${ARG_ID} would be that plugin's private directory")
        endif()
        set_property(GLOBAL APPEND PROPERTY VN_PRODUCT_IDS ${ARG_ID})
        set(product_id "${ARG_ID}")
    else()
        set(product_id "")
    endif()

    # The executable file name, resolved here and not inside the branch above: NAME wins, then the id (so a product that
    # declared one is named after it without repeating it), then the target's own name.
    if(DEFINED ARG_NAME AND NOT "${ARG_NAME}" STREQUAL "")
        set(product_name "${ARG_NAME}")
    elseif(product_id)
        set(product_name "${product_id}")
    else()
        set(product_name "${target}")
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${product_name})

    # Consumers that model the product (a test host that must declare the same AppConfig::product_id) read the id from
    # the target instead of restating it: one statement, one owner (G1).
    set_target_properties(${target} PROPERTIES VN_PRODUCT_ID "${product_id}")

    # The caller still sees the id as VN_PRODUCT_ID (a plugin directory or a test may want it), and the target sees the
    # same value as a definition. The local variable above is what both read: `set(... PARENT_SCOPE)` alone leaves this
    # scope's variable untouched, so reading VN_PRODUCT_ID here would silently define an empty id.
    set(VN_PRODUCT_ID "${product_id}" PARENT_SCOPE)

    # The build is the one statement of a product's id (G1): it names the product plugin root and, through this
    # definition, the value the app reads (apps/BuildProductId.hpp). The definition is always present - an empty string
    # when the product declared no id - so "shared domain only" is the build's answer too, and a host that reads it
    # cannot disagree with the layout it was installed into (N12).
    target_compile_definitions(${target} PRIVATE "VN_PRODUCT_ID=\"${product_id}\"")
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
