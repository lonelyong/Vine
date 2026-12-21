# vn_add_library — one module: its sources, and the image(s) they are built into.
#
# Usage:
#
#     vn_add_library(<target_name_var> <ShortName> [OBJECT_TARGET <objects_var>])
#
# @param target_name_var  Name of the variable that receives the library's REAL target name (`vnModels`,
#                         `meshstudioKit`). `<owner>::<ShortName>` is its alias and its exported name, and the real name
#                         is the library file's base name as well - the owner is `vn` for a framework module, the
#                         product's namespace for a product library (`_vn_owner_namespace`).
# @param short_name       The module's name (`Graphics`): the alias suffix, the exported name (`vn::Graphics`) and the
#                         infix of the export macro (`VN_GRAPHICS_LIB`). The REAL target and the library FILE are
#                         `<owner><short_name>` (`vnGraphics` / `libvnGraphics.so`), because the owner's name leads.
# @param OBJECT_TARGET    Optional keyword. It takes the NAME OF A VARIABLE, not a target name: the helper derives
#                         the object set's target name itself (`<owner><ShortName>Objects`, e.g. `vnGraphicsObjects`)
#                         and sets that variable in the caller's scope, so the module, its test and any loop over both
#                         images cannot disagree about it. Asking for it makes the object set the target that COMPILES
#                         the module; the shared library becomes a shell around it, and both are configured from the
#                         same glob and the same includes.
#
# The object set has ONE consumer: the module's own test, when it drives the private half. Such a test may not link the
# library AND compile its translation units - two definitions of one class in one process is an out-of-line ODR
# violation, and AddressSanitizer aborts on the duplicate typeinfo before a single case runs. Because the object set
# is what compiles, whatever the shared image states for itself (compile definitions, compile options, link
# libraries) must be stated on the object set too; the helper compares the two at the end of the caller's directory
# and stops the configure when one is missing. Its name is the owner's as well (`<owner><ShortName>Objects`), for the
# same reason the library's is.
#
# The object set is a BUILD-TREE target: not installed, not exported, no alias - an alias is the installed package's
# name (`<owner>::<ShortName>`), and a name there that `find_package` cannot resolve is a promise the build cannot keep.
#
# Rationale and the rejected alternatives: ADR-2026-11-27-a-module-test-links-the-modules-objects.
#
# ONE FUNCTION, TWO PUBLISH MODES - THE SCOPE DECIDES, NOT A KEYWORD. `vn_begin_product` states the product id in
# the product root's directory and every subdirectory inherits it, so "is this a product's library?" is a fact the
# tree already holds; a second spelling at the call site could only disagree with the directory (the same rule
# vn_add_plugin() follows for the plugin domain).
#
#   framework module (outside a product root)
#       joins VineTargets and is what every consumer of the SDK receives.
#
#   product library (inside src/apps/<id>/, product root open)
#       the product's own SDK: marked VN_HOST_SHIPPED (so vn_add_plugin() knows the host already carries the image),
#       and installed into the PRODUCT's export set (`<Package>Targets`), which vn_begin_product() publishes as ONE
#       package for the whole product - a consumer asks for the product, not for whichever library exists. NOT in
#       VineTargets, because a product in the framework's export set would ship a product to every consumer of the
#       framework.
#
# The two modes differ in what they PUBLISH, not in what they are: the same glob, alias, export macro, compile options
# and header install serve both. The one silent direction - a library under src/apps/ with no product root open, which
# would ship as a framework module - is refused here, where the path is known.
#
# What a module's directory MEANS (sdk/ = interface, include/ = internal, src/ = implementation, *.rc = resources) is
# stated once in VineModuleHelper.cmake, because vn_add_plugin() builds an image from the same shape.
include("${CMAKE_CURRENT_LIST_DIR}/VineModuleHelper.cmake")

function(vn_add_library target_name_var short_name)
    cmake_parse_arguments(ARG "" "OBJECT_TARGET" "" ${ARGN})
    set(has_object_set FALSE)
    if(DEFINED ARG_OBJECT_TARGET)
        if("${ARG_OBJECT_TARGET}" STREQUAL "")
            message(SEND_ERROR
                "vn_add_library(${short_name}): OBJECT_TARGET needs the name of the variable that receives the object target")
        else()
            set(has_object_set TRUE)
        endif()
    endif()
    # The module's roles, their globs and their include roots are stated once in VineModuleHelper.cmake (and read by
    # vn_add_plugin too), so the interface cannot be globbed differently by the two helpers.
    _vn_module_sources(module)
    set(src_file_list "${module_SOURCES}")
    set(module_file_list ${module_SDK_HEADERS} ${module_INTERNAL_HEADERS}
        ${module_PRIVATE_HEADERS} ${module_SOURCES} ${module_RESOURCES})

    # The owner names the namespace (ADR-2026-12-04-a-package-names-its-own-targets): the framework's `vn` for a
    # framework module, the product's own namespace for a product library. The owner's name leads the REAL target and
    # the file (`vnModels` / `libvnModels.so`), so two products may each own a `Kit` without their targets colliding in
    # one build graph; the alias and the EXPORT_NAME below are the short public spelling.
    _vn_owner_namespace(owner_namespace)
    set(shared_target ${owner_namespace}${short_name})
    set(target_alias ${owner_namespace}::${short_name})
    if(TARGET ${shared_target})
        message(FATAL_ERROR
            "vn_add_library(${short_name}): a target named '${shared_target}' already exists. A real target is "
            "'<owner><ShortName>' so that two owners cannot collide; this one is taken by another module, a product "
            "library, or a hand-written target")
    endif()

    # ONE FUNCTION, TWO PUBLISH MODES: the scope decides (see the note above). VN_PRODUCT_ID is stated once, by
    # vn_begin_product, in the product root's directory, and every subdirectory inherits it - so the tree answers
    # "is this a product's library?" rather than the call site spelling it a second time.
    file(RELATIVE_PATH src_rel_dir ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
    string(REPLACE "\\" "/" src_rel_dir "${src_rel_dir}")
    set(is_product_library FALSE)
    if(NOT "${VN_PRODUCT_ID}" STREQUAL "")
        set(is_product_library TRUE)
    elseif(src_rel_dir MATCHES "^apps/")
        # The one direction that would otherwise be silent: without the product id this library joins VineTargets and
        # ships as a framework module to every consumer of the SDK. The path says it, so the configure stops here.
        message(FATAL_ERROR
            "vn_add_library(${short_name}): ${src_rel_dir} is under src/apps but no product root is open "
            "(vn_begin_product); without VN_PRODUCT_ID this library would join VineTargets and ship as a framework module")
    endif()

    # The image(s), from the lists the module's directory stated above.
    if(src_file_list)
        set(object_set "")
        set(compiling_target ${shared_target})
        if(has_object_set)
            # THE SOURCES ARE THE MODULE'S OBJECTS; THE SHARED LIBRARY IS ONE IMAGE OF THEM (see the note above).
            set(object_set ${shared_target}Objects)
            add_library(${object_set} OBJECT ${module_file_list})
            # PIC is not implied for an object set (a shared library would imply it for its own compilation), and
            # these objects go into one: a non-PIC object with a local-exec TLS reference cannot be linked into a
            # shared object at all.
            set_target_properties(${object_set} PROPERTIES POSITION_INDEPENDENT_CODE ON)
            add_library(${shared_target} SHARED)
            # PRIVATE: the objects are part of this image, not of the library's interface - an exported target may
            # not name a target that is never installed, and a test that wants the objects asks for them by name.
            target_link_libraries(${shared_target} PRIVATE ${object_set})
            set(compiling_target ${object_set})
        else()
            add_library(${shared_target} SHARED ${module_file_list})
        endif()
    else()
        if(has_object_set)
            message(SEND_ERROR
                "vn_add_library(${short_name}): OBJECT_TARGET needs sources to compile; src/ holds none")
        endif()
        set(object_set "")
        set(compiling_target "")
        add_library(${shared_target} INTERFACE ${module_file_list})
    endif()

    # The compile options (the MSVC set and the enum-switch warning) are stated once in vn_compile_options, not once
    # per helper (G1).
    if(src_file_list)
        vn_compile_options(${compiling_target})
    endif()
    # The alias is the PUBLIC name (`vn::Core`, `meshstudio::Kit`); the installed package defines the same spelling from
    # the export set, so a consumer writes one name before and after installation.
    add_library(${target_alias} ALIAS ${shared_target})
    # The real target's name is the library file's base name (`vnCore` -> `libvnCore.so` / `vnCore.dll`), so no
    # OUTPUT_NAME is stated; the PREFIX stays the platform's (`lib` on Unix, none on Windows) and is CMake's own -
    # spelling it here is how a macOS build ends up with `vnCore.dylib` beside every other module's `libvn*.dylib`.
    # EXPORT_NAME makes the IMPORTED target the short public spelling, so `find_package` yields `vn::Core` /
    # `meshstudio::Kit` even though the build-tree target carries the owner.
    set_target_properties(${shared_target} PROPERTIES EXPORT_NAME ${short_name})
    # The solution folder follows the module's own place in the tree: src/base/logging -> vine/base.
    set(target_folder "vine")
    if(NOT src_rel_dir STREQUAL "" AND NOT src_rel_dir MATCHES "^[.][.]/")
        string(REPLACE "/" ";" src_rel_parts "${src_rel_dir}")
        list(GET src_rel_parts 0 group_level)
        set(target_folder "vine/${group_level}")
    endif()
    set_target_properties(${shared_target} PROPERTIES FOLDER ${target_folder})
    if(object_set)
        set_target_properties(${object_set} PROPERTIES FOLDER ${target_folder})
    endif()

    # The scope is stated where the BUILD reads it, not only printed: VN_HOST_SHIPPED is what vn_add_plugin() reads to
    # decide the host already carries this image, and the other two let a layout test (or a future gate) assert what
    # was published without parsing the configure log.
    if(is_product_library)
        set_target_properties(${shared_target} PROPERTIES
            VN_HOST_SHIPPED ON
            VN_LIBRARY_SCOPE product
            VN_PRODUCT_PACKAGE_NAME "${VN_PRODUCT_PACKAGE_NAME}")
    else()
        set_target_properties(${shared_target} PROPERTIES VN_LIBRARY_SCOPE framework)
    endif()

    # The module's export macro selects VN_EXPORT while this image is compiled and VN_IMPORT for every consumer. The
    # head is the owner's (`VN_MODELS_LIB`, `MESHSTUDIO_KIT_LIB`), so two products may each own a `Kit` without their
    # macros colliding.
    string(TOUPPER "${owner_namespace}_${short_name}" owner_short_upper)
    set(lib_compile_def ${owner_short_upper}_LIB)

    if(src_file_list)
        if(object_set)
            # Every consumer of the object set is another image of the module (the module's own test), not an SDK
            # consumer: the objects are linked into it, so its API is defined in the same binary and must not be
            # declared VN_IMPORT. A PRIVATE definition left the test's own translation units reading dllimport while
            # the definitions sat in the same link - 2063 LNK4217/LNK4286 warnings on Windows. PUBLIC reaches the
            # test through the object set; the shell's links of it are PRIVATE, so installed consumers still read
            # VN_IMPORT.
            target_compile_definitions(${compiling_target} PUBLIC ${lib_compile_def})
        else()
            target_compile_definitions(${compiling_target} PRIVATE ${lib_compile_def})
        endif()
        _vn_module_interface(${compiling_target} PUBLIC)
        _vn_module_private_includes(${compiling_target})
        if(object_set)
            # The shell states the interface for its consumers: it does not compile, so it cannot forward the object
            # set's own requirements (its link to them is PRIVATE).
            _vn_module_interface(${shared_target} PUBLIC)
        endif()
        target_include_directories(${shared_target} PUBLIC "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    else()
        _vn_module_interface(${shared_target} INTERFACE)
        target_include_directories(${shared_target} INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
    endif()


    if("${target_name_var}" STREQUAL "")
        message(SEND_ERROR "vn_add_library(${short_name}): the variable that receives the target name is empty")
    else()
        set(${target_name_var} ${shared_target} PARENT_SCOPE)
    endif()
    if(object_set)
        # The caller's name for the image that compiles; the target's name stays the helper's to choose, so a
        # test, the module and the `foreach` over both images cannot disagree about it.
        set(${ARG_OBJECT_TARGET} ${object_set} PARENT_SCOPE)
        # The caller configures the two images AFTER this call, so they are compared at the end of its directory.
        # The names are expanded HERE: `DEFER` records its arguments for expansion when the call runs, and this
        # function's locals are gone by then.
        cmake_language(EVAL CODE
            "cmake_language(DEFER CALL _vn_check_module_images \"${shared_target}\" \"${object_set}\")")
    endif()


    # The SDK headers are the module's installed promise: <prefix>/<includedir>/<owner>/<module>/... - `vine/models`
    # for a framework module, `meshstudio/kit` for a product library. Stated relative to the prefix so --prefix and
    # DESTDIR both work.
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/sdk/" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    endif()

    if(is_product_library)
        # The PRODUCT's export set, not this library's: _vn_finish_product_package() publishes `<Package>Targets` as
        # one package at the end of the product root. NOT appended to VN_FRAMEWORK_EXPORTED_TARGETS - that set is the
        # framework's export set, and a product inside it would ship to every consumer of the framework.
        install(
            TARGETS ${shared_target}
            EXPORT ${VN_PRODUCT_PACKAGE_NAME}Targets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})

        # The root names the package (vn_begin_product(<id> PACKAGE <Name>)); _vn_owner_namespace already refused a
        # product library whose package is missing, because it has no namespace to publish in.
        # Record that the product has something to publish: the package is finished at the end of the product root.
        get_property(_vn_products_with_libraries GLOBAL PROPERTY VN_PRODUCTS_WITH_LIBRARIES)
        if(NOT DEFINED _vn_products_with_libraries OR NOT "${VN_PRODUCT_ID}" IN_LIST _vn_products_with_libraries)
            set_property(GLOBAL APPEND PROPERTY VN_PRODUCTS_WITH_LIBRARIES "${VN_PRODUCT_ID}")
        endif()
    else()
        install(
            TARGETS ${shared_target}
            EXPORT ${CMAKE_PROJECT_NAME}Targets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} # for executables(including .dll on Windows)
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} # for shared libraries(.so for Linux)
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}) # for static libraries(.a .lib)(including dll import library)

        # The export set is the one answer to "will every host built against this SDK already have this file?".
        # vn_add_plugin reads it to decide what it must NOT copy beside a plugin: a second copy of a framework
        # library would satisfy the plugin's imports from that copy and fork the process's registries.
        set_property(GLOBAL APPEND PROPERTY VN_FRAMEWORK_EXPORTED_TARGETS ${shared_target})
    endif()

    # The scope is shown once, here: the product case names what was published (the only line that differs), and the
    # framework case stays short. Nothing is printed per-dependency - the properties above are the machine-readable
    # statement, this is the human one. Both spellings appear, because the real target is what `ninja` takes and the
    # alias is what a consumer writes.
    if(is_product_library)
        message("--------AddLib:${target_alias} (${shared_target}) scope=product(${VN_PRODUCT_ID}) package=${VN_PRODUCT_PACKAGE_NAME}")
    else()
        message("--------AddLib:${target_alias} (${shared_target}) scope=framework")
    endif()

endfunction()

# _vn_check_module_images(shared_target object_target) — the one thing a caller can forget.
#
# The object set is what COMPILES the module, so every compile definition, compile option, include directory and link
# library the shared image states for itself must also be stated on the object set. A missing LINK library or
# INCLUDE directory is the silent half: the shell still builds (it compiles nothing) and its consumers then miss what
# the objects never applied - and a definition that only changes an `#ifdef` path does not fail at all. This runs at the
# end of the caller's directory, where both images are configured.
function(_vn_check_module_images shared_target object_target)
    set(missing "")
    foreach(property COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES LINK_LIBRARIES)
        get_target_property(stated ${shared_target} ${property})
        get_target_property(carried ${object_target} ${property})
        if("${stated}" STREQUAL "${property}-NOTFOUND")
            continue()
        endif()
        if("${carried}" STREQUAL "${property}-NOTFOUND")
            set(carried "")
        endif()
        if(property STREQUAL "LINK_LIBRARIES")
            # How the image is MADE (the shell links the objects), not a dependency to mirror.
            list(REMOVE_ITEM stated ${object_target})
        elseif(property STREQUAL "INCLUDE_DIRECTORIES")
            # An INSTALL_INTERFACE directory belongs to the EXPORTED image; the object set is build-tree only and must
            # not carry one. What compilation reads - the BUILD_INTERFACE spellings and plain paths - is compared.
            list(FILTER stated EXCLUDE REGEX "^\\$<INSTALL_INTERFACE:")
        endif()
        foreach(item IN LISTS stated)
            if(NOT item IN_LIST carried)
                list(APPEND missing "${item} (${property})")
            endif()
        endforeach()
    endforeach()
    if(missing)
        string(REPLACE ";" ", " missing_text "${missing}")
        message(FATAL_ERROR
            "${shared_target} states ${missing_text}, which ${object_target} does not.\n"
            "The object set is what compiles the module, so both images take the same settings - apply them in one "
            "loop over the two targets (src/viz/graphics/CMakeLists.txt is the shape).")
    endif()
endfunction()

# vn_group_targets_folder(dir folder)
# Recursively sets the FOLDER property on every target created in the given
# directory and all its subdirectories. FetchContent third-party projects may
# declare targets in nested subdirectories (e.g. mbedtls library/, 3rdparty/),
# so a single-level BUILDSYSTEM_TARGETS query misses them. This groups all of
# them under one solution folder, e.g. third_party.
function(vn_group_targets_folder dir folder)
    get_property(_targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_tgt IN LISTS _targets)
        set_target_properties(${_tgt} PROPERTIES FOLDER ${folder})
    endforeach()
    get_property(_subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(_sub IN LISTS _subdirs)
        vn_group_targets_folder(${_sub} ${folder})
    endforeach()
endfunction()
