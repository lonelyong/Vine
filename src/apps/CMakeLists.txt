# Products: a directory here is a product root (vn_begin_product(id)) holding that product's front ends and, in
# plugins/, the content plugins that belong to it; the id is stated once per root. `vntest/` owns the GUI front end and
# the console front end (one product, two front ends), `meshstudio/` owns its own; `common` is shared identity and is
# not a product. `robotstudio/` and `brepstudio/` are staged product roots with no front ends yet. Libraries live beside
# this directory in src/<layer>; plugins every product loads are shared and live in src/plugins; uninstalled developer
# tools stay in tools/.
add_subdirectory(common)
add_subdirectory(vntest)
add_subdirectory(meshstudio)
add_subdirectory(robotstudio)
add_subdirectory(brepstudio)
add_subdirectory(gamedemo)
