# RobotStudio product root. Front ends and product-owned plugins will be added here.
vn_begin_product(robotstudio PACKAGE RobotStudio)

# First: the front end and the plugin link it, and a target has to exist before its consumers name it.
add_subdirectory(kit)
add_subdirectory(gui)
add_subdirectory(plugins)