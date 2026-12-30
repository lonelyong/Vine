# The BrepStudio kit: the product's headless B-rep read/projection rules, compiled once and linked by the content
# plugin and the suites. The product package is completed by the product root, so this image installs as
# `brepstudio::Kit` from `find_package(BrepStudio)`.
#
# The kit links no vn::Appfw and no vn::Graphics: the document, view, panels and commands belong to the plugin (G2).
vn_add_library(KIT_TARGET_NAME Kit)

# vn::Brep: the source assembly, tessellation projection and options named by the installed header.
# vn::Models: generic model values carried by the display projection and the derived export subset.
# vn::MeshIO: the mesh format vocabulary and exporter named by the installed Export.hpp/Operations.hpp headers.
# vn::Progress: the progress/cancellation range in readBrepFile()'s public signature.
# vn::BrepIO: the file reader implementation, an implementation detail of the kit and therefore PRIVATE.
# vn::Logging: trace-level read/projection timings, also PRIVATE (not part of the kit's public surface).
target_link_libraries(${KIT_TARGET_NAME}
    PUBLIC vn::Brep vn::Models vn::MeshIO vn::Progress
    PRIVATE vn::BrepIO vn::Logging
)
