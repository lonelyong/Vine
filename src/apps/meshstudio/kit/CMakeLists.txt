# The kit: the product's mesh algorithms, compiled once and linked by the content plugin, both front ends and the
# suites - and the product's SDK: a third-party plugin compiles against `sdk/` and links `vn::MeshStudioKit` through
# `find_package(MeshStudioKit)`.
#
# vn_add_library() reads the publish scope from the directory: this one is inside the product root that
# vn_begin_product(meshstudio) opened, so the image is marked VN_HOST_SHIPPED (the host carries it, so vn_add_plugin
# gives the plugin no private copy) and the target is published as its own package instead of joining VineTargets.
# Framework modules keep the other half of that rule; both halves are stated once in cmake/VineLibraryHelper.cmake.
#
# sdk/ is the installed API (what an out-of-tree consumer compiles against, and what check_public_docs and
# check_header_symbols read, so the headers' documentation is checked rather than remembered); src/ is the
# implementation; the private header sits beside the translation units that share it.
# The decision and its rejected alternatives: .ai/decisions/ADR-2026-12-04-meshstudio-algorithms-are-a-library.md.
vn_add_library(MESHSTUDIOKIT_TARGET_NAME MeshStudioKit)

# vn::Models: the mesh and model vocabulary the algorithms transform. vn::MeshIO: the loader and exporter the
# composition reads and writes with - both are named by the public header, so both are PUBLIC.
# vn::Geom: the Aabb the bounds walk uses, which appears in no public signature and stays PRIVATE.
# Nothing else: the kit states no dependency on vn::Appfw or vn::Graphics, and a link line that grows one is the
# finding, not a build detail (G2) - the plugin, not the kit, owns the document.
target_link_libraries(${MESHSTUDIOKIT_TARGET_NAME}
    PUBLIC vn::Models vn::MeshIO
    PRIVATE vn::Geom
)
