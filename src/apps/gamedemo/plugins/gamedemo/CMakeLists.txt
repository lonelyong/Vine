find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# The gamedemo product's own content plugin: the domain is the directory (src/apps/gamedemo/plugins/, opened by
# vn_begin_product(gamedemo)), so it passes no PRODUCT and installs under plugins/vine/gamedemo.
vn_add_plugin(GAMEDEMO_TARGET gamedemo)

# The plugin's identity mark is the product's application artwork: embedded from gui/res/gamedemo.svg so there is one
# mark in the tree (the plugin does not copy the SVG into a source literal).
vn_product_mark_header(${GAMEDEMO_TARGET} GameDemoMark)

set_target_properties(${GAMEDEMO_TARGET} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# gamedemo::Kit: the pure level/player model. vn::Appfw: the plugin base, document and view APIs.
# vn::Graphics: the scene, camera, manipulator and frame update. vn::Imaging: procedural texture and mip generation.
# vn::Math: translation and vector types. vn::Logging: refusal and benchmark diagnostics.
target_link_libraries(${GAMEDEMO_TARGET} PRIVATE
    gamedemo::Kit
    vn::Appfw
    vn::Graphics
    vn::Imaging
    vn::Math
    vn::Logging
    Qt6::Core Qt6::Gui Qt6::Widgets)
