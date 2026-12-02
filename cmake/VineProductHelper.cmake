# vn_begin_product — a product root: the one directory that owns a product's front ends and its own plugins.
#
# Usage:
#
#     vn_begin_product(<product_id>)
#
# @param product_id  Stable, lower-case, path-safe product id; it must equal the name of the directory this is called
#                    from (the directory states the domain - G12).
#
# A product is a composition, not a layer: it ships one or more front ends (a GUI, a console) and the content plugins
# that give it meaning. Those plugins belong to the product and to nothing else, and the ownership has to be a fact the
# build can check rather than a string each plugin repeats - which is what this root is for. From here on:
#
# - `vn_add_product(<target> GUI|CONSOLE [NAME <exe>])` in a subdirectory takes the id from this root, not an `ID`;
# - `vn_add_plugin(<var> <short_name>)` in `plugins/` takes `PRODUCT` from this root the same way.
#
# Both literals therefore disappear from a product's own tree: one directory, one id, no second copy that can drift
# (G1). A plugin that had to name its product could name one that does not exist, and no call could compare the two
# because the two were configured in unrelated scopes; the directory makes that unexpressible instead of unverified
# (Fixing a Finding, "the duplicated answer IS the finding").
#
# The id is handed down as the variable `VN_PRODUCT_ID` in this directory's scope: a subdirectory (and its
# subdirectories) inherits it, a sibling does not. Nesting is refused - a product root inside another product root
# would state two domains for the same plugins.
#
# The CMake target namespace reserved for content-plugin targets. `vn_add_plugin()` creates every plugin target as
# `<prefix><short_name>`; a product id or a front-end NAME may not start with it, because the executable file would then
# carry the same spelling and ninja's output alias would shadow the plugin target. One definition, two rules that must
# agree - the creator and the refusal read the same string (apps-product-template.md 2.10).
set(VN_PLUGIN_TARGET_PREFIX "vn_plugin_")

function(vn_begin_product product_id)
    if(DEFINED VN_PRODUCT_ID AND NOT "${VN_PRODUCT_ID}" STREQUAL "")
        message(FATAL_ERROR
            "vn_begin_product(${product_id}): already inside product root '${VN_PRODUCT_ID}'; a product's plugins have "
            "one owner")
    endif()
    _vn_require_product_id(begin_product "${product_id}")
    get_filename_component(_vn_product_dir "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
    if(NOT "${_vn_product_dir}" STREQUAL "${product_id}")
        message(FATAL_ERROR
            "vn_begin_product(${product_id}): the directory is '${_vn_product_dir}'; the product root's name is its id "
            "(src/apps/<product_id>/), so the tree and the plugin domain cannot disagree")
    endif()
    set(VN_PRODUCT_ID "${product_id}" PARENT_SCOPE)
endfunction()

# _vn_require_product_id — the one validation every product id passes, whoever declares it.
#
# A product id becomes a directory name (`plugins/vine/<id>`) and a plugin's product id becomes the same string, so it
# has to be path-safe; it also shares one slot below the plugin root with a plugin's private directory
# (`<root>/<id>` versus `<root>/<short_name>/`), so the two namespaces must not meet (appfw-plugin-system.md 2.7).
# Recording the id here is what lets the reverse check in vn_add_plugin() see it.
#
# A macro, not a function: message(FATAL_ERROR) has to end the configure in the caller's file, and a function would
# leave its `_vn_*` temporaries behind while the caller still needs the registered list.
macro(_vn_require_product_id caller product_id)
    if("${product_id}" STREQUAL "")
        message(FATAL_ERROR "vn_${caller}(): a product needs an id")
    endif()
    if(NOT "${product_id}" MATCHES "^[a-z0-9][a-z0-9_-]*$")
        message(FATAL_ERROR
            "vn_${caller}(): ID '${product_id}' is not a path-safe product id (lower-case letters, digits, '-' and '_')")
    endif()
    if("${product_id}" MATCHES "^${VN_PLUGIN_TARGET_PREFIX}")
        message(FATAL_ERROR
            "vn_${caller}(): ID '${product_id}' starts with the reserved target prefix '${VN_PLUGIN_TARGET_PREFIX}', "
            "which vn_add_plugin() gives a plugin target; the executable file of that id would keep the same name, and "
            "ninja's output alias would shadow the plugin target (apps-product-template.md 2.10)")
    endif()
    get_property(_vn_plugin_names GLOBAL PROPERTY VN_PLUGIN_SHORT_NAMES)
    if(DEFINED _vn_plugin_names AND "${product_id}" IN_LIST _vn_plugin_names)
        message(FATAL_ERROR
            "vn_${caller}(): ID '${product_id}' is also a plugin's short name; the product root plugins/vine/${product_id} "
            "would be that plugin's private directory")
    endif()
    get_property(_vn_known_products GLOBAL PROPERTY VN_PRODUCT_IDS)
    if(DEFINED _vn_known_products AND "${product_id}" IN_LIST _vn_known_products)
        message(FATAL_ERROR
            "vn_${caller}(): product id '${product_id}' is declared twice; one directory is a product's root")
    endif()
    set_property(GLOBAL APPEND PROPERTY VN_PRODUCT_IDS "${product_id}")
endmacro()

# vn_add_product — one installed front end: its subsystem, name, grouping and install rule.
#
# Usage:
#
#     vn_add_product(<target> GUI|CONSOLE [ID <product_id>] [NAME <executable>])
#
# @param target  The executable target, already created by add_executable() / qt_add_executable().
# @param kind    GUI: a windowed product (WIN32_EXECUTABLE TRUE, a macOS bundle). CONSOLE: stdout/stderr stay attached on
#                Windows (WIN32_EXECUTABLE FALSE), which is the whole reason a console product exists.
# @param ID      Optional product id, for a product whose root does not declare one (`vn_begin_product`): a single-file
#                host, or an application built outside this tree. Inside a product root the id is inherited and this
#                keyword is never written - a second spelling could only disagree with the directory it lives in.
#                The id names the product plugin domain `plugins/vine/<product_id>` and the `AppConfig::product_id` the
#                host must declare. It is published to the target's C++ as the `VN_PRODUCT_ID` definition (empty when
#                the product has none), which `apps/BuildProductId.hpp` turns into `apps::kProductId`: the app reads its
#                own id from the build instead of stating it a second time, so the two cannot disagree
#                (appfw-app-hosts.md §2.10). It is also readable as the target property `VN_PRODUCT_ID`, so a consumer
#                that has to model the product - a test host, a deploy script - names it once, here, instead of
#                repeating the literal. Omitted: the product scans the shared plugin domain only.
# @param NAME    Optional executable file name (OUTPUT_NAME). Defaults to the id, then to the target's name. The id is
#                a plugin domain and NAME is a file, so one product can ship two front ends - a GUI and a console -
#                that share every product plugin while keeping their own executable name. It may not start with
#                `vn_plugin_`: that prefix is the reserved namespace of `vn_add_plugin()`'s targets, and a file name
#                landing in it would let ninja's output alias shadow a plugin target (apps-product-template.md 2.10).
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
        if(DEFINED VN_PRODUCT_ID AND NOT "${VN_PRODUCT_ID}" STREQUAL "")
            # Inside a product root the id is already stated (and registered) one directory up. Repeating it is
            # tolerated only when it agrees: a front end whose ID disagrees with its directory would publish
            # `plugins/vine/<ID>` while being installed inside the root of `<VN_PRODUCT_ID>`.
            if(NOT "${ARG_ID}" STREQUAL "${VN_PRODUCT_ID}")
                message(FATAL_ERROR
                    "vn_add_product(${target}): ID '${ARG_ID}' disagrees with the enclosing product root "
                    "'${VN_PRODUCT_ID}'; the front end inside a root states no id")
            endif()
            set(product_id "${ARG_ID}")
        else()
            _vn_require_product_id(add_product "${ARG_ID}")
            set(product_id "${ARG_ID}")
        endif()
    elseif(DEFINED VN_PRODUCT_ID AND NOT "${VN_PRODUCT_ID}" STREQUAL "")
        # The ordinary in-tree case: the front end states nothing, the root states the id once (G1).
        set(product_id "${VN_PRODUCT_ID}")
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
    if("${product_name}" MATCHES "^${VN_PLUGIN_TARGET_PREFIX}")
        message(FATAL_ERROR
            "vn_add_product(${target}): NAME '${product_name}' starts with the reserved target prefix "
            "'${VN_PLUGIN_TARGET_PREFIX}', which vn_add_plugin() gives a plugin target; the executable file would "
            "carry the same name, and ninja's output alias would shadow the plugin target (apps-product-template.md "
            "2.10)")
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${product_name})

    # Consumers that model the product (a test host that must declare the same AppConfig::product_id) read the id from
    # the target instead of restating it: one statement, one owner (G1).
    set_target_properties(${target} PROPERTIES VN_PRODUCT_ID "${product_id}")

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
