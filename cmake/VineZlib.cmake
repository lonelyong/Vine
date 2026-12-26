# zlib: ONE provisioning point for every target that bakes zlib in or links it.
#
# zlib is consumed in two places - base/iobase bakes it into IOBase (libzip links it) and loaders/meshio bakes it
# into MeshIO (assimp links it) - and both FetchContent projects call find_package(ZLIB) themselves. The lookup has
# to resolve to the project's zlib even when the vcpkg toolchain is active, and it has to happen BEFORE the first
# probe: the top-level OpenCASCADE probe pulls FreeType, whose config unconditionally calls find_dependency(ZLIB),
# and a lookup that runs first would create a directory-scoped ZLIB::ZLIB imported target (and ZLIB_* cache entries)
# pointing at vcpkg's zlib for the whole build - the modules would then link both copies and fail with duplicate
# symbols. Publishing a GLOBAL imported interface target first keeps the name owned by the fetched zlibstatic in
# every directory (a directory-scoped ALIAS is invisible to the sibling loaders/meshio).
include_guard(GLOBAL)

function(vn_provide_zlib)
    if(TARGET ZLIB::ZLIB)
        return()
    endif()

    if(NOT VN_USE_FETCHCONTENT)
        # Third-party dependencies come from vcpkg / a system install.
        find_package(ZLIB REQUIRED)
        # Normalize to the target name the modules link.
        if(NOT TARGET zlibstatic AND TARGET ZLIB::ZLIB)
            add_library(zlibstatic ALIAS ZLIB::ZLIB)
        endif()
        return()
    endif()

    include(FetchContent)
    # madler/zlib always defines both a shared and a static target; the patch removes the shared one so only
    # zlibstatic is built and listed.
    FetchContent_Declare(zlib
        GIT_REPOSITORY https://github.com/madler/zlib.git
        GIT_TAG        v1.3.1
        PATCH_COMMAND  "${CMAKE_COMMAND}"
                        -DZLIB_CMAKE_FILE=${CMAKE_BINARY_DIR}/_deps/zlib-src/CMakeLists.txt
                        -P ${CMAKE_SOURCE_DIR}/cmake/patches/ZlibStaticOnly.cmake
    )
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE) # No example executables.
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)     # zlib is baked into the modules; do not install it.
    FetchContent_MakeAvailable(zlib)
    # zlibstatic is linked into the framework's shared libraries (IOBase, MeshIO), so it must be position independent.
    set_target_properties(zlibstatic PROPERTIES POSITION_INDEPENDENT_CODE ON)

    # Every find_package(ZLIB) below this point (libzip, assimp, FreeType's dependency check) must see the fetched
    # zlib: point the cache variables FindZLIB reads at zlibstatic, and let the GLOBAL target own the name so no
    # imported ZLIB::ZLIB pointing elsewhere can be created in any directory. zlib.h lives in the source dir but
    # its generated zconf.h lives in the build dir, so both directories are on the include path.
    set(ZLIB_INCLUDE_DIR "${zlib_BINARY_DIR};${zlib_SOURCE_DIR}" CACHE PATH "" FORCE)
    set(ZLIB_LIBRARY zlibstatic CACHE FILEPATH "" FORCE)
    set(ZLIB_FOUND TRUE CACHE BOOL "" FORCE)
    add_library(ZLIB::ZLIB INTERFACE IMPORTED GLOBAL)
    set_target_properties(ZLIB::ZLIB PROPERTIES
        INTERFACE_LINK_LIBRARIES zlibstatic
        INTERFACE_INCLUDE_DIRECTORIES "${zlib_BINARY_DIR};${zlib_SOURCE_DIR}")

    # Consumers also read ZLIB_LIBRARIES / ZLIB_INCLUDE_DIRS directly (assimp links ${ZLIB_LIBRARIES}); they are
    # normal variables, so publish them in the calling (top-level) scope where every directory inherits them.
    set(ZLIB_LIBRARIES zlibstatic PARENT_SCOPE)
    set(ZLIB_INCLUDE_DIRS "${zlib_BINARY_DIR};${zlib_SOURCE_DIR}" PARENT_SCOPE)

    # Cosmetic (IDE folders). The provisioning runs at the TOP level, before src/ includes VineLibraryHelper, so the
    # helper may not exist yet - a folder that cannot be grouped is not a reason to fail the configure.
    if(COMMAND vn_group_targets_folder)
        vn_group_targets_folder(${zlib_SOURCE_DIR} third_party)
    endif()
endfunction()
