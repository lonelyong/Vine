# The vntest product root: one product id (vntest), two front ends (a GUI and a console) and the content plugins that
# give the harness its meaning. The id is stated once, here, and every directory below inherits it - the front ends pass
# no ID and the plugins pass no PRODUCT, so neither can name a domain this directory does not own (G1: one fact, one
# home). app_shell and the render backends are not here: every product loads them, so they are shared (src/plugins/).
vn_begin_product(vntest)

add_subdirectory(gui)
add_subdirectory(cli)
add_subdirectory(plugins)
