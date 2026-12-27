# One OpenCASCADE probe for every module that needs the B-rep backend.
#
# Two modules want it for different reasons — `brep` for runtime operations
# (tessellation), `brepio` for file formats — so the search lives here instead
# of being repeated in both. The top-level CMakeLists includes this file once, so
# the imported targets OpenCASCADE exports live in the root directory scope and
# every module below sees the same targets; a module includes it again before
# calling vn_link_opencascade(), which the guard turns into a no-op.
include_guard(GLOBAL)

find_package(OpenCASCADE CONFIG QUIET)

if(OpenCASCADE_FOUND)
    set(VN_HAS_OCCT TRUE CACHE INTERNAL "OpenCASCADE was found")
    # OpenCASCADE publishes its directories as plain variables. The upstream config exports imported targets, so the
    # link names in vn_link_opencascade() resolve per configuration; the vcpkg-shaped config names plain libraries and
    # relies on these directories. Both are promoted to the cache here and attached to each target in
    # vn_link_opencascade().
    set(VN_OCCT_INCLUDE_DIR "${OpenCASCADE_INCLUDE_DIR}" CACHE INTERNAL "OpenCASCADE include directory")
    set(VN_OCCT_LIBRARY_DIR "${OpenCASCADE_LIBRARY_DIR}" CACHE INTERNAL "OpenCASCADE library directory")
    set(VN_OCCT_BINARY_DIR "${OpenCASCADE_BINARY_DIR}" CACHE INTERNAL "OpenCASCADE runtime directory")

    # The runtime deploy is per configuration. vcpkg installs the Debug binaries under <prefix>/debug/bin (the
    # Debug TK*.dll and freetyped.dll / libpng16d.dll / zd.dll / bz2d.dll) next to the Release ones under
    # <prefix>/bin; a build that only points OpenCASCADE_DIR at an installed tree has no vcpkg applocal step to copy
    # the matching set. Both runtime directories are recorded here and VineDeployOCCT.cmake picks the one matching
    # the configuration at build time (see vn_link_opencascade below for why the Release set must never be copied
    # into a Debug output directory).
    if(WIN32 AND VN_OCCT_BINARY_DIR)
        set(_vn_occt_debug_bin "")
        if(OpenCASCADE_INSTALL_PREFIX AND EXISTS "${OpenCASCADE_INSTALL_PREFIX}/debug/bin")
            set(_vn_occt_debug_bin "${OpenCASCADE_INSTALL_PREFIX}/debug/bin")
        endif()
        set(VN_OCCT_RUNTIME_DIR_RELEASE "${VN_OCCT_BINARY_DIR}" CACHE INTERNAL "OpenCASCADE runtime directory (Release)")
        set(VN_OCCT_RUNTIME_DIR_DEBUG "${_vn_occt_debug_bin}" CACHE INTERNAL "OpenCASCADE runtime directory (Debug)")
        set(VN_OCCT_WITH_FREETYPE "${OpenCASCADE_WITH_FREETYPE}" CACHE INTERNAL "OpenCASCADE built with FreeType")
        unset(_vn_occt_debug_bin)
    endif()

    message(STATUS "OpenCASCADE found - B-rep backends enabled")
else()
    set(VN_HAS_OCCT FALSE CACHE INTERNAL "OpenCASCADE was found")
    message(STATUS "OpenCASCADE not found - B-rep backends disabled")
endif()

# vn_link_opencascade(<target> <module_macro> [BOOLEANS])
#
# Links the found OpenCASCADE modules PRIVATE and defines <module_macro> on the
# target, so:
# - a consumer of <target> does not inherit the dependency (mesh-only consumers
#   keep not paying for it),
# - the module's own sources guard the backend with `#if defined(<module_macro>)`.
#
# BOOLEANS adds the boolean-operations modules, needed by code that builds one
# solid out of several (for example a capsule as a cylinder fused with two
# spheres). Leave it off otherwise: it is the heaviest part of the backend.
function(vn_link_opencascade target module_macro)
    if(NOT VN_HAS_OCCT)
        return()
    endif()

    target_compile_definitions(${target} PRIVATE ${module_macro})

    # The vcpkg config exports no imported targets: it sets `OpenCASCADE_INCLUDE_DIR` / `OpenCASCADE_LIBRARY_DIR` and
    # leaves the modules as plain library names. The top-level include above makes upstream OpenCASCADE's imported
    # targets visible to every directory below, so the names below resolve as targets and pick the per-configuration
    # file; attaching both directories still covers the vcpkg shape (and the include path).
    if(VN_OCCT_INCLUDE_DIR)
        target_include_directories(${target} SYSTEM PRIVATE ${VN_OCCT_INCLUDE_DIR})
    endif()
    if(VN_OCCT_LIBRARY_DIR)
        target_link_directories(${target} PRIVATE ${VN_OCCT_LIBRARY_DIR})
    endif()

    # TKPrim builds the parametric solids (BRepPrimAPI_*), which a caller that turns a geometry primitive into a
    # B-rep needs. TKG3d / TKGeomBase carry the geometry these operations touch (Geom_Surface, GeomLib::NormEstim in
    # tessellation, the GeomConvert approximation BRepBuilderAPI_GTransform produces); the boolean modules stay
    # behind BOOLEANS because they are the heaviest part.
    target_link_libraries(${target} PRIVATE
        TKDESTEP TKDEIGES TKXSBase TKBRep TKTopAlgo TKPrim TKG3d TKGeomBase TKernel TKMath)

    if("BOOLEANS" IN_LIST ARGN)
        target_link_libraries(${target} PRIVATE TKBO TKBool)
    endif()

    # FACE_EDIT adds the feature-modeling and healing modules used by the direct planar face offset edit
    # (`BRepFeat_MakePrism` / `ShapeUpgrade_UnifySameDomain`). TKFeat itself links against the boolean modules, so
    # they are named explicitly for linkers that do not resolve shared-library DT_NEEDED transitively; all stay
    # PRIVATE to the target that opts in.
    if("FACE_EDIT" IN_LIST ARGN)
        target_link_libraries(${target} PRIVATE TKFeat TKShHealing TKBO TKBool)
    endif()

    # XCAF adds the product-structure document tools used by the assembly reader (XCAFDoc_ShapeTool,
    # TDocStd_Document and TDataStd_Name). They stay optional because only a caller that reads product trees needs
    # them, and the modules are linked PRIVATE like the rest of the backend.
    if("XCAF" IN_LIST ARGN)
        target_link_libraries(${target} PRIVATE TKXCAF TKCAF TKLCAF TKCDF)
    endif()

    # Runtime: the modules are shared libraries, so anything that links the backend has to find them when it runs.
    # Windows: the modules are DLLs and vcpkg's applocal step only runs when the project is configured with its
    # toolchain, which a build that merely points OpenCASCADE_DIR at an installed tree is not, so the OCCT runtime is
    # copied next to the target instead. VineDeployOCCT.cmake does the copy per configuration: the release and debug
    # sets differ in binary and in the dependency names, and copying the Release DLLs into a Debug output directory
    # loads a Release OCCT into a Debug-CRT process, where memory an OCCT DLL allocates for a member whose destructor
    # is inline in an OCCT header (Poly_Connect -> NCollection_PackedMap::Clear) is freed through the wrong CRT heap
    # and the debug CRT stops at STATUS_BREAKPOINT on the first operator delete. All targets share one output
    # directory and the copy is `copy_if_different`, so calling this from several modules is cheap.
    # Unix: the libraries stay in the OCCT installation and the backend targets name that directory in their RPATH
    # (old dtags, inherited by the modules' own dependencies), so a program that links vn::Brep / vn::BrepIO (or a
    # plugin that links them) starts from the build or install tree without LD_LIBRARY_PATH. The project's
    # `CMAKE_BUILD_WITH_INSTALL_RPATH` is ON, so INSTALL_RPATH covers both trees; the existing `$ORIGIN` entries stay
    # in front so the Vine libraries themselves are still found first.
    if(WIN32 AND VN_OCCT_RUNTIME_DIR_RELEASE)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                    "-DOCCT_CONFIG=$<CONFIG>"
                    "-DOCCT_RELEASE_DIR=${VN_OCCT_RUNTIME_DIR_RELEASE}"
                    "-DOCCT_DEBUG_DIR=${VN_OCCT_RUNTIME_DIR_DEBUG}"
                    "-DOCCT_WITH_FREETYPE=${VN_OCCT_WITH_FREETYPE}"
                    "-DOCCT_TARGET_DIR=$<TARGET_FILE_DIR:${target}>"
                    -P "${CMAKE_SOURCE_DIR}/cmake/VineDeployOCCT.cmake"
            COMMENT "Copying OpenCASCADE runtime next to ${target}")
    elseif(UNIX AND VN_OCCT_LIBRARY_DIR)
        get_target_property(_vn_occt_rpath ${target} INSTALL_RPATH)
        if(NOT _vn_occt_rpath)
            set(_vn_occt_rpath "${CMAKE_INSTALL_RPATH}")
        endif()
        list(APPEND _vn_occt_rpath "${VN_OCCT_LIBRARY_DIR}")
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "${_vn_occt_rpath}")
        # The OCCT modules carry no RUNPATH of their own, so their own dependencies (TKShHealing and the rest) are
        # found only when this target's RPATH is the old, inherited DT_RPATH: DT_RUNPATH is searched for the direct
        # dependencies alone, which leaves the modules' transitive dependencies unresolved at run time.
        if(NOT APPLE)
            target_link_options(${target} PRIVATE "-Wl,--disable-new-dtags")
        endif()
    endif()
endfunction()
