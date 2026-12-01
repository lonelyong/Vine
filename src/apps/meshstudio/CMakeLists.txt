# The meshstudio product root: two front ends, the business library they share and the plugin that gives them their
# meaning (a document type and its panels). The id is stated once here; the plugin one directory down inherits it, so
# the two cannot drift apart (G1).
vn_begin_product(meshstudio)

# First: the front ends and the plugin link it, and a target has to exist before its consumers name it.
add_subdirectory(core)
add_subdirectory(gui)
add_subdirectory(cli)
add_subdirectory(plugins)
