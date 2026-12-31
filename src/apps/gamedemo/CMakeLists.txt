# The gamedemo product root: one product id (gamedemo), one GUI front end, the pure gameplay kit and the content
# plugin that gives the product its document type and 3D view. The id is stated once here and every directory below
# inherits it.
#
# PACKAGE names the SDK this product publishes: the kit library joins `GameDemoTargets` and the root publishes it as
# one package at the end of this directory (`find_package(GameDemo)` gives `gamedemo::Kit`).
vn_begin_product(gamedemo PACKAGE GameDemo)

add_subdirectory(kit)
add_subdirectory(gui)
add_subdirectory(plugins)
