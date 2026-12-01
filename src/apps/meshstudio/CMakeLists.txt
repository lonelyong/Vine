# The meshstudio product root: one front end and the plugin that gives it its meaning (a document type and its
# panels). The id is stated once here; the plugin one directory down inherits it, so the two cannot drift apart (G1).
vn_begin_product(meshstudio)

add_subdirectory(gui)
add_subdirectory(cli)
add_subdirectory(plugins)
