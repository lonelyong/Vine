# The product's business library: the mesh operations and the model document, compiled once and linked by the
# content plugin, both front ends and the product suites. The decision and its rejected alternatives are
# .ai/decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md.

# It is NOT a framework SDK module, so it does not use vn_add_library: that helper installs SDK headers into the
# framework's include/ and appends the target to VN_SDK_EXPORTED_TARGETS, which would publish a product as part of
# the framework. What a product library owes its host instead is what the four statements below state - a compiled
# image, an install rule into lib/, and VN_HOST_SHIPPED so vn_add_plugin does not give the plugin a private copy.
add_library(MeshStudioCore SHARED src/MeshOperations.cpp)
add_library(vn::MeshStudioCore ALIAS MeshStudioCore)

# PUBLIC, not sdk/: these headers are the product's in-tree API. Nothing outside this repository may depend on them
# yet, so they are not installed and carry no compatibility promise (see the ADR).
target_include_directories(MeshStudioCore PUBLIC include)

# vn::Models: the mesh vocabulary the operations transform. vn::MeshIO: the loader and exporter they compose.
# vn::Appfw: ModelDocument derives from appfw::Document, so the header is part of the interface.
target_link_libraries(MeshStudioCore PUBLIC vn::Models vn::MeshIO vn::Appfw)

# Selects VN_EXPORT in vine/meshstudio/meshstudio_global.hpp; nothing else defines it. On Linux the macro expands to
# nothing either way, but a Windows plugin imports these symbols across the DLL boundary.
target_compile_definitions(MeshStudioCore PRIVATE VN_MESHSTUDIOCORE_LIB)

# The MSVC options vn_add_library() applies to the framework's own code, restated because this target is a plain
# add_library() and inherits none of them: the SDK headers it compiles against (vn::Models' VN_OBJECT_META) use
# __VA_OPT__, which MSVC's traditional preprocessor cannot expand - without /Zc:preprocessor the header fails to parse
# ("syntax error before __VA_OPT__") rather than warning. /utf-8 and /EHsc match the same block for the same reasons.
if(MSVC)
    target_compile_options(MeshStudioCore PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endif()

set_target_properties(MeshStudioCore PROPERTIES
    FOLDER vine/apps
    VN_HOST_SHIPPED ON
)

# The DLL goes beside the executables on Windows and into lib/ elsewhere, the same destinations vn_add_library uses -
# the product root's RUNPATH (Linux) and the host's PATH (Windows) are what make the plugin find it.
install(TARGETS MeshStudioCore
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
