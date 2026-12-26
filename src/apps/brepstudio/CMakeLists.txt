# The brepstudio product root: one GUI front end, the headless product library it shares and the plugin that gives
# the product its document type and surfaces. The id is stated once here; the plugin under plugins/ inherits it.
# PACKAGE names the SDK this product publishes (`find_package(BrepStudio)` -> `brepstudio::Kit`).
vn_begin_product(brepstudio PACKAGE BrepStudio)

add_subdirectory(kit)
add_subdirectory(gui)
add_subdirectory(plugins)
