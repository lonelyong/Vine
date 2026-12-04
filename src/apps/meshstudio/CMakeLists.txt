# The meshstudio product root: two front ends, the algorithm library they share and the plugin that gives them their
# meaning (a document type and its panels). The id is stated once here; the plugin one directory down inherits it, so
# the two cannot drift apart (G1).
#
# PACKAGE names the SDK this product publishes: every library declared with vn_add_library() below joins
# `MeshStudioTargets`, and the root publishes it as ONE package at the end of this directory
# (`find_package(MeshStudio)` gives `meshstudio::Kit`). The id is a directory and a plugin domain; the package is what
# a third-party plugin's CMakeLists writes - and its lower-case spelling is the namespace every target of the package
# lives in (ADR-2026-12-04-a-package-names-its-own-targets).
vn_begin_product(meshstudio PACKAGE MeshStudio)

# First: the front ends and the plugin link it, and a target has to exist before its consumers name it.
add_subdirectory(kit)
add_subdirectory(gui)
add_subdirectory(cli)
add_subdirectory(plugins)
