# The RobotStudio kit: the product's robotics file rules and scene edits, compiled once and linked by the content
# plugin and the suites - and the product's SDK: a third-party consumer compiles against `sdk/` and links
# `robotstudio::Kit` through `find_package(RobotStudio)`.
#
# vn_add_library() reads the publish scope from the directory: this one is inside the product root that
# vn_begin_product(robotstudio PACKAGE RobotStudio) opened, so the image is marked VN_HOST_SHIPPED and the target joins
# the product's export set instead of VineTargets. The product root finishes that package at its own end.
#
# sdk/ is the installed API (also the file set the documentation gates read); src/ is the implementation. The kit
# states no dependency on vn::Appfw or vn::Graphics: the document, the view and the panels are the plugin's, and a link
# line that grows one is the finding (G2).
vn_add_library(KIT_TARGET_NAME Kit)

target_link_libraries(${KIT_TARGET_NAME}
    PUBLIC vn::RoboticsCore vn::RoboticsIO vn::Models vn::MeshIO vn::Progress
)
