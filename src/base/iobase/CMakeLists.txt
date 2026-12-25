vn_add_library(IOBASE_TARGET_NAME IOBase)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(FetchContent)
if(VN_USE_FETCHCONTENT)
    # zlib comes from vn_provide_zlib() (cmake/VineZlib.cmake), called at the top level before the OpenCASCADE probe:
    # it publishes zlibstatic, the ZLIB_* cache variables and a GLOBAL ZLIB::ZLIB target, so libzip's
    # find_package(ZLIB) below resolves to the fetched zlib instead of whatever the toolchain installs. This module
    # only links zlibstatic (see the bottom of this file). libzip-ng: static zip library only (no tools, tests,
    # fuzzers, examples, documentation or install rules).
    FetchContent_Declare(libzip
        GIT_REPOSITORY https://github.com/nih-at/libzip.git
        GIT_TAG        v1.11.4
    )
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE) # Static lib, baked into the DLL.
    set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)       # No zipcmp/zipmerge/ziptool.
    set(BUILD_REGRESS OFF CACHE BOOL "" FORCE)     # No regression tests.
    set(BUILD_OSSFUZZ OFF CACHE BOOL "" FORCE)     # No fuzzers.
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)    # No examples.
    set(BUILD_DOC OFF CACHE BOOL "" FORCE)         # No documentation.
    set(LIBZIP_DO_INSTALL OFF CACHE BOOL "" FORCE) # No install rules.
    set(ENABLE_BZIP2 OFF CACHE BOOL "" FORCE)      # No extra codecs.
    set(ENABLE_LZMA OFF CACHE BOOL "" FORCE)
    set(ENABLE_ZSTD OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPENSSL OFF CACHE BOOL "" FORCE)    # Windows crypto covers AES.
    set(ENABLE_GNUTLS OFF CACHE BOOL "" FORCE)
    set(ENABLE_COMMONCRYPTO OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(libzip)

    # Group the third-party target under the third_party solution folder (zlib is grouped by VineZlib.cmake).
    vn_group_targets_folder(${libzip_SOURCE_DIR} third_party)
else()
    # Consume zlib and libzip from vcpkg or a local install.
    find_package(ZLIB REQUIRED)
    find_package(LibZip CONFIG REQUIRED)
    # Normalize to the FetchContent target names used below.
    if(NOT TARGET zlibstatic AND TARGET ZLIB::ZLIB)
        add_library(zlibstatic ALIAS ZLIB::ZLIB)
    endif()
    if(NOT TARGET zip AND TARGET LibZip::zip)
        add_library(zip ALIAS LibZip::zip)
    endif()
endif()

target_link_libraries(${IOBASE_TARGET_NAME} PUBLIC vn::Global vn::Core)
# Static zlib and libzip are baked into the IOBase DLL.
target_link_libraries(${IOBASE_TARGET_NAME} PRIVATE zlibstatic zip)
