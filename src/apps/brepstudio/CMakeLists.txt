# The brepstudio product root: a GUI front end and a console front end, the headless product library they share and
# the plugin that gives the product its document type and surfaces. The id is stated once here; the plugin under
# plugins/ inherits it. PACKAGE names the SDK this product publishes (`find_package(BrepStudio)` -> `brepstudio::Kit`).
vn_begin_product(brepstudio PACKAGE BrepStudio)

add_subdirectory(kit)
add_subdirectory(gui)
add_subdirectory(cli)
add_subdirectory(plugins)
