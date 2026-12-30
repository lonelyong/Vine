# vn_begin_product — a product root: the one directory that owns a product's front ends and its own plugins.
#
# Usage:
#
#     vn_begin_product(<product_id> [PACKAGE <PackageName>])
#
# @param product_id  Stable, lower-case, path-safe product id; it must equal the name of the directory this is called
#                    from (the directory states the domain - G12).
# @param PACKAGE     Optional. The name of the SDK package this product publishes - `find_package(<PackageName>)`, a
#                    library file under `lib/cmake/<PackageName>/`. It is not a second spelling of the id: the id is a
#                    directory and a plugin domain (lower case, path-safe), the package is a file name a consumer
#                    writes - the same split vn_add_product() makes between ID and NAME. Its LOWER-CASE spelling is the
#                    namespace every target of the package lives in (`MeshStudio` -> `meshstudio::Kit`), because the
#                    owner names its own targets (ADR-2026-12-04-a-package-names-its-own-targets). Omitted means "this
#                    product publishes no SDK", which is the normal case for a test harness - and a library declared in
#                    such a subtree is refused, since it has no namespace to publish in.
#
# ONE PACKAGE PER PRODUCT, NOT ONE PER LIBRARY. A product's libraries ship together, carry one version and one
# dependency chain, and a consumer asks for the PRODUCT ("the meshstudio SDK"), never for whichever library exists this
# month. It mirrors the framework, where find_package(Vine) is one package holding twenty modules: every library the
# product declares with vn_add_library() in this subtree joins `<PackageName>Targets`, and the package is generated once,
# here, at the END of this directory - only then is it known whether the product exports a library at all, since
# add_subdirectory(kit) runs after this call.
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
#
# VineModuleHelper.cmake states the framework's own namespace (`VN_FRAMEWORK_NAMESPACE`) and the rule that a module's
# target lives in its owner's namespace. A product's owner name is its package's lower-case spelling, derived once in
# vn_begin_product() and handed down as VN_PRODUCT_NAMESPACE; _vn_finish_product_package() exports the package under
# that same name. Reusing the framework's `vn::` here would put two independently versioned packages in one target
# namespace, where a third-party product could never be added without coordinating short names.
include("${CMAKE_CURRENT_LIST_DIR}/VineModuleHelper.cmake")

set(VN_PLUGIN_TARGET_PREFIX "vn_plugin_")

function(vn_begin_product product_id)
    cmake_parse_arguments(ARG "" "PACKAGE" "" ${ARGN})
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
    # The product root's own directory: helpers that embed product-owned artwork (vn_product_mark_header) derive it
    # from the root instead of restating "src/apps/<id>".
    set(VN_PRODUCT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" PARENT_SCOPE)

    if(DEFINED ARG_PACKAGE AND NOT "${ARG_PACKAGE}" STREQUAL "")
        if(NOT "${ARG_PACKAGE}" MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
            message(FATAL_ERROR
                "vn_begin_product(${product_id}): PACKAGE '${ARG_PACKAGE}' is not a package name (letters, digits and "
                "'_', starting with a letter) - it becomes lib/cmake/<PACKAGE>/<PACKAGE>Config.cmake and, in lower "
                "case, the namespace of every target it exports")
        endif()
        get_property(_vn_packages GLOBAL PROPERTY VN_PRODUCT_PACKAGES)
        if(DEFINED _vn_packages AND "${ARG_PACKAGE}" IN_LIST _vn_packages)
            message(FATAL_ERROR
                "vn_begin_product(${product_id}): PACKAGE '${ARG_PACKAGE}' is already another product's package; one "
                "package directory would serve two products")
        endif()
        # The namespace is the package's lower-case spelling - one derivation, two readers (the alias in
        # vn_add_library() and the export set here) - so a consumer that wrote find_package(MeshStudio) writes
        # meshstudio::Target. Two products sharing it, or a product taking the framework's, is refused: a target
        # namespace with two owners is exactly what this rule exists to prevent. The PACKAGE pattern above already
        # guarantees the lower-case spelling is a valid identifier, so no second check restates it.
        string(TOLOWER "${ARG_PACKAGE}" _vn_product_namespace)
        if("${_vn_product_namespace}" STREQUAL "${VN_FRAMEWORK_NAMESPACE}")
            message(FATAL_ERROR
                "vn_begin_product(${product_id}): PACKAGE '${ARG_PACKAGE}' would publish its targets in the "
                "framework's '${VN_FRAMEWORK_NAMESPACE}::' namespace; a product owns its own")
        endif()
        get_property(_vn_namespaces GLOBAL PROPERTY VN_PRODUCT_NAMESPACES)
        if(DEFINED _vn_namespaces AND "${_vn_product_namespace}" IN_LIST _vn_namespaces)
            message(FATAL_ERROR
                "vn_begin_product(${product_id}): namespace '${_vn_product_namespace}::' is already another "
                "product's; two packages in one target namespace cannot be told apart")
        endif()
        set_property(GLOBAL APPEND PROPERTY VN_PRODUCT_PACKAGES "${ARG_PACKAGE}")
        set_property(GLOBAL APPEND PROPERTY VN_PRODUCT_NAMESPACES "${_vn_product_namespace}")
        set(VN_PRODUCT_PACKAGE_NAME "${ARG_PACKAGE}" PARENT_SCOPE)
        set(VN_PRODUCT_NAMESPACE "${_vn_product_namespace}" PARENT_SCOPE)
    else()
        set(_vn_product_namespace "")
        set(VN_PRODUCT_PACKAGE_NAME "" PARENT_SCOPE)
        set(VN_PRODUCT_NAMESPACE "" PARENT_SCOPE)
    endif()

    # The package is finished at the END of this directory, because only then is it known whether the product exports a
    # library at all (add_subdirectory(kit) runs after this call). vn_add_plugin() defers its private-file deployment
    # for the same reason. The arguments are expanded NOW: this function's locals are gone when the call runs.
    cmake_language(EVAL CODE
        "cmake_language(DEFER CALL _vn_finish_product_package \"${product_id}\" \"${ARG_PACKAGE}\" "
        "\"${_vn_product_namespace}\")")
endfunction()

# _vn_finish_product_package(<product_id> <package_name> <product_namespace>) — the product's SDK package, made once, at
# the end of the product root (scheduled by vn_begin_product).
#
# It publishes what the product's libraries installed into `<PackageName>Targets` (vn_add_library in a product scope),
# under the namespace vn_begin_product() derived from the package name, with the framework package as its one
# dependency. A product that exports no library publishes nothing - an empty export set cannot be installed, and PACKAGE
# without a library is not an error: the library may arrive later.
function(_vn_finish_product_package product_id package_name product_namespace)
    get_property(_vn_products_with_libraries GLOBAL PROPERTY VN_PRODUCTS_WITH_LIBRARIES)
    if(NOT DEFINED _vn_products_with_libraries OR NOT "${product_id}" IN_LIST _vn_products_with_libraries)
        return()
    endif()
    if("${package_name}" STREQUAL "")
        message(FATAL_ERROR
            "vn_begin_product(${product_id}): the product exports a library, so its root must name the package it "
            "publishes - vn_begin_product(${product_id} PACKAGE <Name>)")
    endif()

    include(CMakePackageConfigHelpers)
    set(_vn_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/${package_name}")
    # The config template names the package it belongs to through this variable, set from the function's parameter so
    # the template and the export rule below read one fact.
    set(VN_PRODUCT_PACKAGE_NAME "${package_name}")
    # VineProductConfig.cmake.in is the template of a PRODUCT's package config, mirroring VineConfig.cmake.in for the
    # framework. It cannot be named after the package: the package's name is the product's choice
    # (@VN_PRODUCT_PACKAGE_NAME@), so the file is named after the one thing that is fixed - this config belongs to a
    # product.
    configure_package_config_file(
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VineProductConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/${package_name}Config.cmake"
        INSTALL_DESTINATION "${_vn_cmake_dir}")
    # The version follows the framework's release; the ABI a plugin actually binds to is the product's own
    # VN_<NAME>_ABI_VERSION in its global header, and that is what a breaking change bumps.
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/${package_name}ConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion)
    # The export set is named after the package, exactly as the framework's is after `Vine`, and CMake names the
    # installed file after the export set - so the set, the file and the config's include line are one name.
    install(EXPORT ${package_name}Targets
        NAMESPACE ${product_namespace}::
        DESTINATION "${_vn_cmake_dir}")
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/${package_name}Config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/${package_name}ConfigVersion.cmake"
        DESTINATION "${_vn_cmake_dir}")
    message("--------AddProductPackage:${package_name} (${product_id})")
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
# @param kind    GUI: a windowed product (WIN32_EXECUTABLE TRUE). CONSOLE: stdout/stderr stay attached on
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
    # The layout this helper installs is Windows' and Linux': one executable in bin/. A macOS .app is a second layout
    # (a bundle around the binary and its own BUNDLE DESTINATION), and claiming MACOSX_BUNDLE without that rule states a
    # layout the install step cannot place - the property is left unset instead, so the platform gets a plain executable.
    if(kind STREQUAL "GUI")
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE)
    else()
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE FALSE)
    endif()
    set_target_properties(${target} PROPERTIES FOLDER vine/apps)

    install(TARGETS ${target}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    message("--------AddProduct:${target}")
endfunction()

# vn_product_mark_header(<target> <symbol_prefix>)
#
# Embeds the product's primary application mark artwork (gui/res/<id>.svg) as a generated C++ header, so a product's
# content plugin hands VN_DECLARE_PLUGIN the SAME mark the GUI executable compiles instead of a second hand-copied SVG
# literal that drifts the moment the artwork changes (apps-product-template.md 2.2).
#
# The header is written to <target>'s build directory as <symbol_prefix>.hpp, added to <target>'s private include
# roots, and declares in namespace vn::apps:
#
#   inline constexpr char8_t <symbol_prefix>Svg[] = u8R"VNMARK(<svg ...>)VNMARK";
#
# The file and symbol carry the caller's prefix because several products' plugins are compiled into one GUI test image;
# a shared header name or symbol would collide there.
function(vn_product_mark_header target symbol_prefix)
    if(NOT DEFINED VN_PRODUCT_ID OR "${VN_PRODUCT_ID}" STREQUAL "" OR NOT DEFINED VN_PRODUCT_SOURCE_DIR)
        message(FATAL_ERROR
            "vn_product_mark_header(${target}): only a product's own plugin has a product mark; call it inside a "
            "product root declared with vn_begin_product()")
    endif()
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "vn_product_mark_header(${target}): '${target}' is not a target")
    endif()
    if(NOT "${symbol_prefix}" MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
        message(FATAL_ERROR
            "vn_product_mark_header(${target}): symbol prefix '${symbol_prefix}' is not a C++ identifier")
    endif()

    set(_mark_svg "${VN_PRODUCT_SOURCE_DIR}/gui/res/${VN_PRODUCT_ID}.svg")
    if(NOT EXISTS "${_mark_svg}")
        message(FATAL_ERROR
            "vn_product_mark_header(${target}): '${_mark_svg}' does not exist; a product's primary mark artwork is "
            "gui/res/<product_id>.svg")
    endif()
    # Re-configure when the artwork changes, so the generated header never serves the previous mark.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mark_svg}")

    file(READ "${_mark_svg}" _mark_text)
    if(_mark_text MATCHES "VNMARK")
        message(FATAL_ERROR
            "vn_product_mark_header(${target}): '${_mark_svg}' contains the raw-string delimiter VNMARK")
    endif()

    set(_out_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(CONFIGURE OUTPUT "${_out_dir}/${symbol_prefix}.hpp" CONTENT
"// Generated by vn_product_mark_header() from ${VN_PRODUCT_ID}/gui/res/${VN_PRODUCT_ID}.svg; do not edit.
#pragma once

namespace vn::apps {

inline constexpr char8_t @symbol_prefix@Svg[] = u8R\"VNMARK(@_mark_text@)VNMARK\";

} // namespace vn::apps
" @ONLY)
    target_include_directories(${target} PRIVATE "${_out_dir}")
endfunction()
