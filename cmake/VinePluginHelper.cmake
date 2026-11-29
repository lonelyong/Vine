# Vine plugin helper: builds a plugin MODULE the PluginManager can load and deploys it into its plugin root.
#
# A plugin is a loadable module that exports vinePluginAbi()/vinePluginQuery()/vinePluginCreate() via
# VN_DECLARE_PLUGIN. Plugins are not linked against each other; dependencies are declared in
# PluginInfo.dependencies and resolved by PluginManager. This helper owns the target and the deployment rule; the caller
# still adds find_package(Qt6) and target_link_libraries as needed.
#
# Usage:
#
#     vn_add_plugin(<target_name_var> <short_name> [PRODUCT <product_id>] [NO_INSTALL])
#
# @param target_name_var  Name of the variable that receives the plugin target's name; may be "".
# @param short_name       The plugin's name: the target name and the module file's base name.
# @param PRODUCT          Optional. Names the product plugin domain `plugins/vine/apps/<product_id>` instead of the
#                         shared root `plugins/vine`. One keyword decides three facts that must agree: the build-tree
#                         directory, the install destination and the RUNPATH depth (`apps/<id>` adds two path segments,
#                         so the root gains two `../`). The id must match the product's `AppConfig::product_id`; the
#                         helper cannot compare them because a plugin directory is configured outside the product's
#                         CMake scope, so a mismatch is what the manager listing shows (appfw-app-hosts.md §6.17).
# @param NO_INSTALL       Writes no install rule. For test fixtures: they deploy into the same root, through the same
#                         rule, but must never reach a distribution. It is not a deployment mode - a product plugin is
#                         installed.
#
# The build-tree root is derived from CMAKE_RUNTIME_OUTPUT_DIRECTORY (plus `$<CONFIG>` under a multi-config generator),
# NOT from an application target (appfw-app-hosts.md §2.10): a plugin target can be built without any product, and one
# shared root must serve every product. The installed layout follows
# PluginManager::defaultBuiltInPluginDirectory(): Windows/macOS keep plugins beside the executable (bin/plugins/vine),
# Linux installs them at the prefix root (plugins/vine, sibling of bin/).
function(vn_add_plugin target_name_var short_name)
    cmake_parse_arguments(ARG "NO_INSTALL" "PRODUCT" "" ${ARGN})
    set(has_product FALSE)
    if(DEFINED ARG_PRODUCT)
        if("${ARG_PRODUCT}" STREQUAL "")
            message(SEND_ERROR
                "vn_add_plugin(${short_name}): PRODUCT needs a product id (plugins/vine/apps/<product_id>)")
        elseif(NOT ARG_PRODUCT MATCHES "^[a-z0-9][a-z0-9_-]*$")
            message(SEND_ERROR
                "vn_add_plugin(${short_name}): PRODUCT '${ARG_PRODUCT}' is not a path-safe product id "
                "(lower-case letters, digits, '-' and '_')")
        endif()
        set(has_product TRUE)
    endif()

    set(sdk_dir "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
    set(inc_dir "${CMAKE_CURRENT_SOURCE_DIR}/include")
    set(src_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")

    # SDK headers
    file(GLOB_RECURSE sdk_file_list ${sdk_dir}/*.hpp ${sdk_dir}/*.h)
    # Headers (include dir only)
    file(GLOB_RECURSE header_file_list LIST_DIRECTORIES false
        ${inc_dir}/*.h ${inc_dir}/*.hh ${inc_dir}/*.hxx ${inc_dir}/*.hpp)
    # CPP + headers under src
    file(GLOB_RECURSE src_file_list LIST_DIRECTORIES false
        ${src_dir}/*.c ${src_dir}/*.cc ${src_dir}/*.cpp ${src_dir}/*.cxx
        ${src_dir}/*.h ${src_dir}/*.hh ${src_dir}/*.hxx ${src_dir}/*.hpp)
    # Resource files
    file(GLOB_RECURSE rc_file_list LIST_DIRECTORIES false *.rc *.qrc)

    set(target_name ${short_name})

    # MODULE: a loadable DLL that is not linked against (no import library).
    add_library(${target_name} MODULE ${sdk_file_list} ${header_file_list} ${src_file_list} ${rc_file_list})

    # MSVC options for the project's own plugin code only (see vn_add_library).
    if(MSVC)
        target_compile_options(${target_name}
            PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
    endif()

    # The layout answers where products put their executables. CMAKE_RUNTIME_OUTPUT_DIRECTORY is the top-level contract
    # both products inherit; a multi-config generator appends the configuration to it, so the plugin's output directory
    # states that level explicitly (a generator expression would otherwise suppress CMake's own append).
    if("${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" STREQUAL "")
        message(FATAL_ERROR
            "vn_add_plugin(${short_name}): CMAKE_RUNTIME_OUTPUT_DIRECTORY is not set; it names the directory products' "
            "executables are written to, and the plugin roots are derived from it")
    endif()
    get_property(vn_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(vn_is_multi_config)
        set(product_runtime_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>")
    else()
        set(product_runtime_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    endif()
    if(WIN32 OR APPLE)
        set(shared_plugin_dir "${product_runtime_dir}/plugins/vine")
    else()
        set(shared_plugin_dir "${product_runtime_dir}/../plugins/vine")
    endif()

    if(has_product)
        set(plugin_output_dir "${shared_plugin_dir}/apps/${ARG_PRODUCT}")
        set(plugin_install_dir "plugins/vine/apps/${ARG_PRODUCT}")
        # `apps/<id>` is two path segments below the shared root: reach the build/prefix root and its lib/ from two
        # directories deeper.
        set(plugin_rpath_depth "../../../..")
    else()
        set(plugin_output_dir "${shared_plugin_dir}")
        set(plugin_install_dir "plugins/vine")
        set(plugin_rpath_depth "../..")
    endif()

    # No lib prefix, grouped under vine/plugins in the solution.
    set_target_properties(${target_name} PROPERTIES
        PREFIX ""
        FOLDER vine/plugins
        RUNTIME_OUTPUT_DIRECTORY "${plugin_output_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${plugin_output_dir}"
        ARCHIVE_OUTPUT_DIRECTORY "${plugin_output_dir}")

    target_include_directories(${target_name}
        PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/sdk>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

    # A plugin lives one level DEEPER than the app (<exe>/plugins/vine on Windows,
    # <prefix>/plugins/vine on Linux), so the project-wide RPATH ($ORIGIN;$ORIGIN/../lib)
    # names a directory that does not exist from there. The consequence is not a warning but a
    # plugin that quietly fails to load: its dependencies are only found when the HOST happens to
    # have loaded them already, so a plugin that links one more library than the app does (the
    # demo plugin's image codec was the first) fails at dlopen. The two levels up land on lib/
    # in both trees (build/plugins/vine -> build/lib, <prefix>/plugins/vine -> <prefix>/lib); a
    # product root carries `apps/<id>`, two segments more, and gains exactly those two levels.
    set_target_properties(${target_name} PROPERTIES
        INSTALL_RPATH "$ORIGIN;$ORIGIN/${plugin_rpath_depth};$ORIGIN/${plugin_rpath_depth}/lib")

    source_group(TREE ${sdk_dir} PREFIX sdk FILES ${sdk_file_list})
    source_group(TREE ${inc_dir} PREFIX headers FILES ${header_file_list})
    source_group(TREE ${src_dir} PREFIX src FILES ${src_file_list})

    if(NOT "${target_name_var}" STREQUAL "")
        set(${target_name_var} ${target_name} PARENT_SCOPE)
    endif()

    # Runtime resolves plugins at <exe>/plugins/vine on Windows and
    # <prefix>/plugins/vine on Linux (PluginManager::defaultBuiltInPluginDirectory).
    # Match that layout so installed plugins are found next to the installed app:
    # Windows installs the plugin DLL under bin/ (RUNTIME), while Linux/macOS
    # install the shared object directly under the prefix (LIBRARY). CMake still
    # requires a LIBRARY DESTINATION on Windows because the target is a MODULE
    # library (the DLL itself still goes to RUNTIME_DESTINATION).
    if(NOT ARG_NO_INSTALL)
        if(WIN32)
            install(TARGETS ${target_name}
                RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}/${plugin_install_dir}
                LIBRARY DESTINATION ${plugin_install_dir})
        else()
            install(TARGETS ${target_name}
                LIBRARY DESTINATION ${plugin_install_dir})
        endif()
    endif()

    message(--------AddPlugin:${target_name})
endfunction()
