# Vine plugin helper: builds a plugin MODULE the PluginManager can load and deploys it into its plugin root.
#
# A plugin is a loadable module that exports vinePluginAbi()/vinePluginQuery()/vinePluginCreate() via
# VN_DECLARE_PLUGIN. Plugins are not linked against each other; dependencies are declared in
# PluginInfo.dependencies and resolved by PluginManager. This helper owns the target and the deployment rule; the caller
# still adds find_package(Qt6) and target_link_libraries as needed.
#
# Usage:
#
#     vn_add_plugin(<target_name_var> <short_name> [PRODUCT <product_id>] [NO_INSTALL]
#                   [PRIVATE_TARGETS <target>...] [PRIVATE_FILES <file>...])
#
# @param target_name_var  Name of the variable that receives the plugin target's name; may be "". The target is
#                         `<VN_PLUGIN_TARGET_PREFIX><short_name>`, never the short name itself (see the note at
#                         `set(target_name ...)`).
# @param short_name       The plugin's name: the module file's base name, the plugin root's private directory and the
#                         name `PluginManager` reports. The CMake target carries the reserved prefix.
# @param PRIVATE_TARGETS  Same-tree libraries the plugin loads but does not link (a dlopen'd helper). Copied into the
#                         plugin's private directory like the derived ones; a framework-exported target is refused.
# @param PRIVATE_FILES    Data the plugin owns (shaders, tables): copied into the plugin's private directory.
# @param PRODUCT          Optional. Names the product plugin domain `plugins/vine/<product_id>` instead of the
#                         shared root `plugins/vine`. One keyword decides three facts that must agree: the build-tree
#                         directory, the install destination and the RUNPATH depth (`<id>` adds one path segment,
#                         so the root gains one `../`).
#                         Inside a product root (`src/apps/<id>/plugins/`, opened by `vn_begin_product`) the keyword is
#                         inherited from the directory and is never written: the ownership is the tree, so it cannot
#                         drift from the product that owns it. The keyword stays for the two callers configured outside
#                         such a root - a test fixture that models an installed plugin, and a plugin built for a host
#                         that is not in this tree - and the id must then match the product's `AppConfig::product_id`
#                         (a mismatch is what the manager listing shows, appfw-app-hosts.md §6.17).
# @param NO_INSTALL       Writes no install rule. For test fixtures: they deploy into the same root, through the same
#                         rule, but must never reach a distribution. It is not a deployment mode - a product plugin is
#                         installed.
#
# The build-tree root is derived from CMAKE_RUNTIME_OUTPUT_DIRECTORY (plus `$<CONFIG>` under a multi-config generator),
# NOT from an application target (appfw-app-hosts.md §2.10): a plugin target can be built without any product, and one
# shared root must serve every product. The installed layout follows
# PluginManager::defaultBuiltInPluginDirectory(): Windows/macOS keep plugins beside the executable (bin/plugins/vine),
# Linux installs them at the prefix root (plugins/vine, sibling of bin/). The `vine` level is the framework's own
# subdirectory of the plugin container: on Windows `windeployqt` deploys Qt's plugins into <exe>/plugins/<category>,
# so the container is shared. A product root is the subdirectory named after its id below that framework root.
#
# What a module's directory MEANS (sdk/ = interface, include/ = internal, src/ = implementation, *.rc = resources) is
# stated once in VineModuleHelper.cmake; this helper reads it the same way vn_add_library() does.
include("${CMAKE_CURRENT_LIST_DIR}/VineModuleHelper.cmake")

# _vn_deploy_private_files(<target> <short_name> <build dir> <install dir> <no_install> <targets> <files>)
#
# Deploys the files a plugin owns into its private directory, in the build tree and (unless NO_INSTALL) on install.
# Deferred from vn_add_plugin to the end of the caller's directory, because a plugin's LINK_LIBRARIES is only complete
# after the caller's target_link_libraries() call.
#
# What counts as private: a SHARED/MODULE target linked by the plugin that is built in this tree and that the host does
# not ship. "The host ships it" is the FRAMEWORK's export set (VN_FRAMEWORK_EXPORTED_TARGETS, filled by vn_add_library)
# plus a target marked VN_HOST_SHIPPED (a product library installed into lib/). Every other same-tree library would
# otherwise resolve only on the machine that built it - exactly the case of a plugin installed on someone else's
# machine.
#
# A framework library is refused: a second copy beside the plugin would satisfy the plugin's imports from that copy and
# fork the process's registries (appfw-plugin-system.md D8).
function(_vn_deploy_private_files target_name short_name private_dir install_dir no_install private_targets private_files)
    if(private_targets STREQUAL "__VN_NONE__")
        set(private_targets "")
    endif()
    if(private_files STREQUAL "__VN_NONE__")
        set(private_files "")
    endif()
    if(NOT TARGET ${target_name})
        return()
    endif()

    get_property(vn_framework_targets GLOBAL PROPERTY VN_FRAMEWORK_EXPORTED_TARGETS)
    set(deploy_targets "")

    get_target_property(vn_linked ${target_name} LINK_LIBRARIES)
    if(vn_linked)
        foreach(dep IN LISTS vn_linked)
            if(NOT TARGET "${dep}")
                continue()
            endif()
            get_target_property(dep_imported "${dep}" IMPORTED)
            get_target_property(dep_type "${dep}" TYPE)
            get_target_property(dep_host_shipped "${dep}" VN_HOST_SHIPPED)
            # An SDK target is linked through its alias (vn::Appfw); the export set records the real target name.
            get_target_property(dep_aliased "${dep}" ALIASED_TARGET)
            set(dep_real "${dep}")
            if(dep_aliased)
                set(dep_real "${dep_aliased}")
            endif()
            if(dep_imported OR dep_host_shipped OR NOT dep_type MATCHES "^(SHARED|MODULE)_LIBRARY$")
                continue()
            endif()
            if(dep_real IN_LIST vn_framework_targets)
                continue()
            endif()
            list(APPEND deploy_targets "${dep_real}")
        endforeach()
    endif()

    foreach(dep IN LISTS private_targets)
        if(NOT TARGET "${dep}")
            message(FATAL_ERROR "vn_add_plugin(${short_name}): PRIVATE_TARGETS names '${dep}', which is not a target")
        endif()
        get_target_property(dep_aliased "${dep}" ALIASED_TARGET)
        set(dep_real "${dep}")
        if(dep_aliased)
            set(dep_real "${dep_aliased}")
        endif()
        get_target_property(dep_imported "${dep_real}" IMPORTED)
        get_target_property(dep_type "${dep_real}" TYPE)
        get_target_property(dep_host_shipped "${dep_real}" VN_HOST_SHIPPED)
        # The SAME question the automatic pass asks: does the host already ship this image? A framework-exported target
        # and a product library marked VN_HOST_SHIPPED are both installed in the host's own lib/, so a copy beside the
        # plugin would satisfy its imports from the copy and fork the process's registries (appfw-plugin-system.md D8).
        if(dep_real IN_LIST vn_framework_targets OR dep_host_shipped)
            message(FATAL_ERROR
                "vn_add_plugin(${short_name}): '${dep}' is already shipped by the host (the framework export set or a "
                "VN_HOST_SHIPPED product library); a plugin uses the host's copy and never deploys its own (a second "
                "vn::Appfw would fork the process's command registry and plugin manager)")
        endif()
        if(dep_imported OR NOT dep_type MATCHES "^(SHARED|MODULE)_LIBRARY$")
            message(FATAL_ERROR
                "vn_add_plugin(${short_name}): PRIVATE_TARGETS names '${dep}', which is not a SHARED/MODULE library "
                "built in this tree; only an image the loader can open beside the plugin can be deployed")
        endif()
        list(APPEND deploy_targets "${dep_real}")
    endforeach()
    list(REMOVE_DUPLICATES deploy_targets)

    # The runtime files: the real file plus the SONAME link the loader asks for (libfoo.so.1, not libfoo.so.1.2.3).
    # A SONAME link is a POSIX notion; on a DLL platform the module file IS the runtime file, and naming
    # $<TARGET_SONAME_FILE> there is a generate-time error ("not allowed for DLL target platforms"), not a warning.
    set(deploy_files "")
    foreach(dep IN LISTS deploy_targets)
        list(APPEND deploy_files "$<TARGET_FILE:${dep}>")
        get_target_property(dep_type "${dep}" TYPE)
        if(NOT WIN32 AND dep_type STREQUAL "SHARED_LIBRARY")
            list(APPEND deploy_files "$<TARGET_SONAME_FILE:${dep}>")
        endif()
    endforeach()
    list(APPEND deploy_files ${private_files})

    if(NOT deploy_files)
        return()
    endif()

    add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${private_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${deploy_files} "${private_dir}"
        COMMENT "Deploying ${short_name}'s private files"
        VERBATIM)

    if(NOT no_install)
        if(deploy_targets)
            install(TARGETS ${deploy_targets}
                LIBRARY DESTINATION ${install_dir}
                RUNTIME DESTINATION ${install_dir})
        endif()
        if(private_files)
            install(FILES ${private_files} DESTINATION ${install_dir})
        endif()
    endif()
endfunction()

function(vn_add_plugin target_name_var short_name)
    if(NOT DEFINED VN_PLUGIN_TARGET_PREFIX)
        message(FATAL_ERROR
            "vn_add_plugin(${short_name}): VN_PLUGIN_TARGET_PREFIX is undefined; include VineProductHelper.cmake "
            "first - it owns the reserved plugin target namespace (apps-product-template.md 2.10)")
    endif()
    cmake_parse_arguments(ARG "NO_INSTALL" "PRODUCT" "PRIVATE_TARGETS;PRIVATE_FILES" ${ARGN})
    # Inside a product root the domain is the directory's, so PRODUCT is inherited and never repeated (G1). The two
    # directions are checked here rather than trusted: a plugin that names another product would install itself into
    # that product's root while living in this one's tree.
    if(DEFINED ARG_PRODUCT AND DEFINED VN_PRODUCT_ID AND NOT "${VN_PRODUCT_ID}" STREQUAL ""
            AND NOT "${ARG_PRODUCT}" STREQUAL "${VN_PRODUCT_ID}")
        message(SEND_ERROR
            "vn_add_plugin(${short_name}): PRODUCT '${ARG_PRODUCT}' disagrees with the enclosing product root "
            "'${VN_PRODUCT_ID}'; a plugin in a product's tree belongs to that product")
    elseif(NOT DEFINED ARG_PRODUCT AND DEFINED VN_PRODUCT_ID AND NOT "${VN_PRODUCT_ID}" STREQUAL "")
        set(ARG_PRODUCT "${VN_PRODUCT_ID}")
    endif()
    set(has_product FALSE)
    if(DEFINED ARG_PRODUCT)
        if("${ARG_PRODUCT}" STREQUAL "")
            message(SEND_ERROR
                "vn_add_plugin(${short_name}): PRODUCT needs a product id (plugins/vine/<product_id>)")
        elseif(NOT ARG_PRODUCT MATCHES "^[a-z0-9][a-z0-9_-]*$")
            message(SEND_ERROR
                "vn_add_plugin(${short_name}): PRODUCT '${ARG_PRODUCT}' is not a path-safe product id "
                "(lower-case letters, digits, '-' and '_')")
        endif()
        set(has_product TRUE)
    endif()

    # A product root and a plugin's private directory share one spelling in the flat layout: <root>/<product_id> versus
    # <root>/<short_name>. The two are configured in different directories, so no single call can see the other's name -
    # the overlap is recorded here and refused, which is what makes "plugins/<id>/" safe as the product root
    # (appfw-plugin-system.md 2.7). Without this rule a product root could silently be a plugin's private directory.
    get_property(_vn_product_ids GLOBAL PROPERTY VN_PRODUCT_IDS)
    get_property(_vn_plugin_names GLOBAL PROPERTY VN_PLUGIN_SHORT_NAMES)
    if(has_product AND DEFINED _vn_plugin_names AND ARG_PRODUCT IN_LIST _vn_plugin_names)
        message(SEND_ERROR
            "vn_add_plugin(${short_name}): PRODUCT '${ARG_PRODUCT}' is also a plugin's short name; the product root "
            "plugins/vine/${ARG_PRODUCT} would be that plugin's private directory")
    elseif(NOT has_product AND DEFINED _vn_product_ids AND short_name IN_LIST _vn_product_ids)
        message(SEND_ERROR
            "vn_add_plugin(${short_name}): '${short_name}' is also a product id; the product root plugins/vine/${short_name} "
            "would be this plugin's private directory")
    endif()
    set_property(GLOBAL APPEND PROPERTY VN_PLUGIN_SHORT_NAMES ${short_name})

    # The module's roles, their globs and their include roots are stated once in VineModuleHelper.cmake (vn_add_library
    # reads the same), so a plugin and a library cannot disagree about where their interface ends.
    _vn_module_sources(module)
    set(module_file_list ${module_SDK_HEADERS} ${module_INTERNAL_HEADERS}
        ${module_PRIVATE_HEADERS} ${module_SOURCES} ${module_RESOURCES})

    # The target is `<VN_PLUGIN_TARGET_PREFIX><short_name>`, never the short name itself. A front end's executable is
    # named after the product id or NAME (`bin/meshstudio`), and the ninja generator publishes a file alias for every
    # output basename: a target spelled `meshstudio` is shadowed by `bin/meshstudio`, so `ninja meshstudio` silently
    # builds the executable and leaves the plugin stale. The prefix is the namespace VineProductHelper.cmake reserves -
    # a product id or a front-end NAME may not start with it - which keeps the two spellings apart by construction
    # instead of by a rule each caller has to remember. Consumers use the name this call returns, never the short name
    # (apps-product-template.md 2.10).
    set(target_name "${VN_PLUGIN_TARGET_PREFIX}${short_name}")

    # MODULE: a loadable DLL that is not linked against (no import library).
    add_library(${target_name} MODULE ${module_file_list})

    vn_compile_options(${target_name})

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
        set(plugin_output_dir "${shared_plugin_dir}/${ARG_PRODUCT}")
        set(plugin_install_dir "plugins/vine/${ARG_PRODUCT}")
        # `<id>` is one path segment below the shared root: reach the build/prefix root and its lib/ from one directory
        # deeper.
        set(plugin_rpath_depth "../../..")
    else()
        set(plugin_output_dir "${shared_plugin_dir}")
        set(plugin_install_dir "plugins/vine")
        set(plugin_rpath_depth "../..")
    endif()

    # No lib prefix, grouped under vine/plugins in the solution. OUTPUT_NAME is the plugin's name, not the target's:
    # the module file stays `<short_name><debug postfix>`, which is where discovery looks, what `PluginManager` reads the
    # stem from for an unreadable library, and the directory `_vn_deploy_private_files()` stages beside it.
    set_target_properties(${target_name} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "${short_name}"
        FOLDER vine/plugins
        RUNTIME_OUTPUT_DIRECTORY "${plugin_output_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${plugin_output_dir}"
        ARCHIVE_OUTPUT_DIRECTORY "${plugin_output_dir}")

    # sdk/ is what another target would compile against (no plugin states one today); include/ and src/ are the plugin's
    # own implementation roots. A MODULE is never linked, so the scope states intent, not propagation.
    _vn_module_interface(${target_name} PUBLIC)
    _vn_module_private_includes(${target_name})

    # A plugin lives one level DEEPER than the app's plugin container root: (<exe>/plugins/vine on Windows,
    # <prefix>/plugins/vine on Linux), so the project-wide RPATH ($ORIGIN;$ORIGIN/../lib) names a directory that does not
    # exist from there. The consequence is not a warning but a plugin that quietly fails to load: its dependencies are
    # only found when the HOST happens to have loaded them already, so a plugin that links one more library than the app
    # does (the demo plugin's image codec was the first) fails at dlopen. Two levels up land on lib/ (or on bin/, which
    # holds the DLLs on Windows) in both trees - build/plugins/vine -> build/, <prefix>/plugins/vine -> <prefix>/ - and a
    # product root carries `<id>`, one segment more, so it gains exactly that level.
    # The plugin's own files live in <root>/<short_name>/: two plugins can then each bring a libfoo.so without
    # overwriting each other, while the module file stays exactly where discovery, path-keyed policy, shadowing and
    # uninstall already look (appfw-plugin-system.md 2.6 / C12). $ORIGIN comes first for the plugin's own directory.
    set(plugin_private_dir "${plugin_output_dir}/${short_name}")
    set_target_properties(${target_name} PROPERTIES
        INSTALL_RPATH "$ORIGIN;$ORIGIN/${short_name};$ORIGIN/${plugin_rpath_depth};$ORIGIN/${plugin_rpath_depth}/lib")

    # Which files are private CANNOT be decided here: the caller adds target_link_libraries() AFTER this call (the usage
    # above says so), so LINK_LIBRARIES is still empty. Defer to the end of the caller's directory, where the link
    # closure is complete. The values are inlined as literals because cmake_language(DEFER) re-evaluates its arguments
    # when it runs - by then this function's parameters no longer exist - and an empty list is written as a sentinel,
    # since an empty argument would be dropped and shift the parameters.
    set(_vn_priv_targets "${ARG_PRIVATE_TARGETS}")
    set(_vn_priv_files "${ARG_PRIVATE_FILES}")
    if(NOT _vn_priv_targets)
        set(_vn_priv_targets "__VN_NONE__")
    endif()
    if(NOT _vn_priv_files)
        set(_vn_priv_files "__VN_NONE__")
    endif()
    cmake_language(EVAL CODE "cmake_language(DEFER CALL _vn_deploy_private_files\n        \"${target_name}\"\n        \"${short_name}\"\n        \"${plugin_output_dir}/${short_name}\"\n        \"${plugin_install_dir}/${short_name}\"\n        \"${ARG_NO_INSTALL}\"\n        \"${_vn_priv_targets}\"\n        \"${_vn_priv_files}\")")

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
        # the plugin's private files are installed by _vn_deploy_private_files(), same relative path as in the build tree
    endif()

    message("--------AddPlugin:${target_name}")
endfunction()
