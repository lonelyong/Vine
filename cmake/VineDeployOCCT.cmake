# Deploys the OpenCASCADE runtime next to a target for one configuration (Windows).
#
# Invoked from vn_link_opencascade()'s POST_BUILD: the Visual Studio generator expands one build command for
# every configuration, so the configuration arrives as -DOCCT_CONFIG and chooses the runtime directory here.
# vcpkg keeps the Debug binaries under <prefix>/debug/bin (TK*.dll plus freetyped.dll / libpng16d.dll / zd.dll /
# bz2d.dll; the brotli pair keeps its names) next to the Release ones under <prefix>/bin. Copying the Release
# DLLs next to a Debug build mixes CRTs across the OCCT DLL boundary: memory an OCCT DLL allocates for a member
# whose destructor is inline in an OCCT header (Poly_Connect -> NCollection_PackedMap::Clear) is then freed
# through the debug CRT's heap and the process stops in free_dbg with STATUS_BREAKPOINT.
#
# Parameters (-D):
#   OCCT_CONFIG        Build configuration ($<CONFIG>).
#   OCCT_RELEASE_DIR   Directory holding the Release runtime.
#   OCCT_DEBUG_DIR     Directory holding the Debug runtime; empty when the installation has no Debug set.
#   OCCT_WITH_FREETYPE Whether OCCT was built with FreeType, whose runtime closure TKService imports.
#   OCCT_TARGET_DIR    Directory the DLLs are copied into ($<TARGET_FILE_DIR:...>).

if(OCCT_CONFIG STREQUAL "Debug" AND OCCT_DEBUG_DIR)
    set(_occt_runtime_dir "${OCCT_DEBUG_DIR}")
else()
    set(_occt_runtime_dir "${OCCT_RELEASE_DIR}")
endif()

# TK*.dll alone is not enough: TKService (reached through TKXCAF, behind TKDESTEP / TKDEIGES) imports the
# FreeType DLL, which imports libpng16 / zlib / bzip2 / brotli; deploying the TK modules alone leaves LoadLibrary
# with error 126 as soon as a loaded module reaches TKService. Each dependency is probed in both spellings so the
# Release and Debug directories resolve to their own file.
file(GLOB _occt_runtime_dlls "${_occt_runtime_dir}/TK*.dll")
if(OCCT_WITH_FREETYPE)
    foreach(_occt_dep IN ITEMS freetype freetyped libpng16 libpng16d z zd bz2 bz2d brotlidec brotlicommon)
        if(EXISTS "${_occt_runtime_dir}/${_occt_dep}.dll")
            list(APPEND _occt_runtime_dlls "${_occt_runtime_dir}/${_occt_dep}.dll")
        endif()
    endforeach()
endif()

if(_occt_runtime_dlls)
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_occt_runtime_dlls} "${OCCT_TARGET_DIR}"
        RESULT_VARIABLE _occt_copy_result)
    if(NOT _occt_copy_result EQUAL 0)
        message(FATAL_ERROR "Deploying the OpenCASCADE runtime from ${_occt_runtime_dir} failed: ${_occt_copy_result}")
    endif()
endif()
