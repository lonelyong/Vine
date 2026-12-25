# The kit: the product's mesh algorithms, compiled once and linked by the content plugin, both front ends and the
# suites - and the product's SDK: a third-party plugin compiles against `sdk/` and links `meshstudio::Kit` through
# `find_package(MeshStudio)`.
#
# vn_add_library() reads the publish scope from the directory: this one is inside the product root that
# vn_begin_product(meshstudio PACKAGE MeshStudio) opened, so the image is marked VN_HOST_SHIPPED (the host carries it,
# so vn_add_plugin gives the plugin no private copy) and the target joins the product's export set
# (`MeshStudioTargets`) instead of VineTargets. The product root finishes that package at its own end, so a second
# library in this subtree arrives in the same package rather than a package of its own.
# Framework modules keep the other half of that rule; the two halves are stated once in
# cmake/VineLibraryHelper.cmake and cmake/VineProductHelper.cmake.
#
# sdk/ is the installed API (what an out-of-tree consumer compiles against, and what check_public_docs and
# check_header_symbols read, so the headers' documentation is checked rather than remembered); src/ is the
# implementation; the private header sits beside the translation units that share it.
# The decision and its rejected alternatives: .ai/decisions/ADR-2026-12-04-meshstudio-algorithms-are-a-library.md.
#
# The short name is `Kit`, not `MeshStudioKit`: the owner is the namespace (meshstudio), and a library inside it does
# not repeat its product - `meshstudio::Kit`, `libmeshstudioKit.so`, `include/meshstudio/kit/`
# (ADR-2026-12-04-a-package-names-its-own-targets).
vn_add_library(KIT_TARGET_NAME Kit)

# vn::Models: the mesh and model vocabulary the algorithms transform. vn::MeshIO: the mesh loader and exporter the
# composition reads and writes with - both are named by the public header, so both are PUBLIC.
# vn::Brep: `vn::brep::TessellationOptions` is the precision parameter of loadModel()'s B-rep overload, so the type
# is in the installed header and the dependency is PUBLIC; the OpenCASCADE backend brep links PRIVATE stays its own.
# vn::Progress: `vn::progress::ProgressRange` is the one progress/cancellation vocabulary the SDK publishes
# (Operation.hpp, Operations.hpp), so the installed headers name it and the dependency is PUBLIC.
# vn::BrepIO: the STEP/IGES/B-rep reader the loader calls - an implementation detail, so it stays PRIVATE.
# vn::Geom: the Aabb the bounds walk uses, which appears in no public signature and stays PRIVATE.
# Nothing else: the kit states no dependency on vn::Appfw or vn::Graphics, and a link line that grows one is the
# finding, not a build detail (G2) - the plugin, not the kit, owns the document.
target_link_libraries(${KIT_TARGET_NAME}
    PUBLIC vn::Brep vn::Models vn::MeshIO vn::Progress
    PRIVATE vn::BrepIO vn::Geom
)
