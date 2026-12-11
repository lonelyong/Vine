# VineModuleHelper — what a module's directory means, stated once for every helper that builds one.
#
# vn_add_library() and vn_add_plugin() build images from the same directory shape, and the shape is a rule, not a
# convention each helper re-globs: a module's four roles are
#
#   sdk/      the INTERFACE. What a consumer compiles against: a PUBLIC include root, installed under
#             <prefix>/<includedir>, and the file set check_public_docs / check_header_symbols judge. A header here is
#             a promise; nothing else in the module is.
#   include/  INTERNAL headers: a PRIVATE include root, never installed - reachable by this module's own translation
#             units and by nothing outside it (a plugin's <vine/backend_vk/internal/...> lives here).
#   src/      the IMPLEMENTATION: the translation units, plus private headers that may sit beside them. Also a PRIVATE
#             include root, so a file in a subdirectory reaches one at the module's root with "...".
#   *.rc / *.qrc   resources beside the CMakeLists, compiled into the same image.
#
# The two helpers differ in what they PUBLISH (an install rule, an export set), never in what they read from the
# directory - which is why the globs and the include roots are here and not in either of them (G1).
#
# THE OWNER NAMES THE NAMESPACE (ADR-2026-12-04-a-package-names-its-own-targets). A module's target lives in the
# namespace of whoever publishes it: the framework's (`VN_FRAMEWORK_NAMESPACE`) for a framework module, and the
# product's own for a product library - the lower-case spelling of the product's package name, derived once by
# vn_begin_product() and handed down as `VN_PRODUCT_NAMESPACE`. That one name is the alias head, the library file's
# base prefix, the export macro's head and the package's export NAMESPACE, so a helper, a package config and a
# consumer cannot spell the owner four ways.
#
# VN_FRAMEWORK_NAMESPACE lives here because it is the FRAMEWORK's name and both library modes read this file. It is
# included at the TOP LEVEL (CMakeLists.txt includes this file before add_subdirectory(src)), so the installed
# package's NAMESPACE, the build-tree alias and the library file name read one variable stated once.
include_guard(GLOBAL)

if(NOT DEFINED VN_FRAMEWORK_NAMESPACE)
    set(VN_FRAMEWORK_NAMESPACE "vn")
endif()

# _vn_owner_namespace(<out_var>) - the namespace the targets built in this directory live in.
#
# Reads the scope vn_begin_product() handed down (`VN_PRODUCT_ID`, `VN_PRODUCT_NAMESPACE`): a product library is
# published under the product's namespace, a framework module under the framework's prefix. A library inside a product
# root that names no PACKAGE has no namespace to publish in, so it is refused here - before a target exists - rather
# than producing an alias with an empty head.
function(_vn_owner_namespace out_var)
    if(NOT "${VN_PRODUCT_ID}" STREQUAL "")
        if("${VN_PRODUCT_NAMESPACE}" STREQUAL "")
            message(FATAL_ERROR
                "this library is inside product '${VN_PRODUCT_ID}', which names no package: a product library's "
                "targets, file name and headers are published under the package's namespace, so "
                "vn_begin_product(${VN_PRODUCT_ID} PACKAGE <Name>) must state it")
        endif()
        set(${out_var} "${VN_PRODUCT_NAMESPACE}" PARENT_SCOPE)
    else()
        set(${out_var} "${VN_FRAMEWORK_NAMESPACE}" PARENT_SCOPE)
    endif()
endfunction()

# _vn_module_sources(<prefix>)
#
# Globs this directory's roles and sets, in the caller's scope:
#
#   <prefix>_SDK_HEADERS      sdk/**/*.h, sdk/**/*.hpp
#   <prefix>_INTERNAL_HEADERS include/**/*.h(hh|hxx|hpp)
#   <prefix>_SOURCES          src/**/*.c(cc|cpp|cxx) - the list that decides whether the module compiles at all
#   <prefix>_PRIVATE_HEADERS  src/**/*.h(hh|hxx|hpp)
#   <prefix>_RESOURCES        *.rc, *.qrc beside this CMakeLists.txt
#
# Headers are part of the target's source list so an IDE shows them; a header is never compiled. The lists are also
# grouped per role, so every module reads the same way in a generated project.
#
# A missing directory is not an error: a header-only module has no src/, a plugin has no sdk/. What is NOT allowed is
# a module that states the same file through two roles, which cannot happen here because one function globs them all.
#
# The globs carry CONFIGURE_DEPENDS so a NEW translation unit or header joins the next build on its own: a source list
# that silently misses the file a change added is a link error three steps from its cause.
function(_vn_module_sources prefix)
    set(sdk_dir "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
    set(include_dir "${CMAKE_CURRENT_SOURCE_DIR}/include")
    set(src_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")

    file(GLOB_RECURSE sdk_headers CONFIGURE_DEPENDS LIST_DIRECTORIES false ${sdk_dir}/*.h ${sdk_dir}/*.hpp)
    file(GLOB_RECURSE internal_headers CONFIGURE_DEPENDS LIST_DIRECTORIES false
        ${include_dir}/*.h ${include_dir}/*.hh ${include_dir}/*.hxx ${include_dir}/*.hpp)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS LIST_DIRECTORIES false
        ${src_dir}/*.c ${src_dir}/*.cc ${src_dir}/*.cpp ${src_dir}/*.cxx)
    file(GLOB_RECURSE private_headers CONFIGURE_DEPENDS LIST_DIRECTORIES false
        ${src_dir}/*.h ${src_dir}/*.hh ${src_dir}/*.hxx ${src_dir}/*.hpp)
    file(GLOB_RECURSE resources CONFIGURE_DEPENDS LIST_DIRECTORIES false *.rc *.qrc)

    set(${prefix}_SDK_HEADERS "${sdk_headers}" PARENT_SCOPE)
    set(${prefix}_INTERNAL_HEADERS "${internal_headers}" PARENT_SCOPE)
    set(${prefix}_SOURCES "${sources}" PARENT_SCOPE)
    set(${prefix}_PRIVATE_HEADERS "${private_headers}" PARENT_SCOPE)
    set(${prefix}_RESOURCES "${resources}" PARENT_SCOPE)

    source_group(TREE ${sdk_dir} PREFIX sdk FILES ${sdk_headers})
    source_group(TREE ${include_dir} PREFIX include FILES ${internal_headers})
    source_group(TREE ${src_dir} PREFIX src FILES ${sources} ${private_headers})
    source_group(res FILES ${resources})
endfunction()

# _vn_module_interface(<target> <scope>)
#
# States sdk/ as the module's interface. <scope> is PUBLIC for a target that compiles its own sources and INTERFACE
# for a header-only module: CMake has one keyword per case and the caller knows which one it is.
#
# A module without sdk/ states no interface root; it is an implementation with no SDK, which is what a content plugin
# is today.
function(_vn_module_interface target scope)
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
        target_include_directories(${target} ${scope} "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/sdk>")
    endif()
endfunction()

# _vn_module_private_includes(<target>)
#
# States include/ and src/ as PRIVATE roots - the module's own translation units see them, nobody else does. Called
# only for a target that compiles; a header-only module has no implementation to include.
function(_vn_module_private_includes target)
    foreach(private_dir include src)
        if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${private_dir}")
            target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${private_dir}")
        endif()
    endforeach()
endfunction()
