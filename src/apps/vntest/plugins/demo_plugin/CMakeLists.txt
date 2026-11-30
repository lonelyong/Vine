find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# This is content of the test harness, not a capability of the framework or of any product. Its domain is the directory
# - src/apps/vntest/plugins/, opened by vn_begin_product(vntest) - so it passes no PRODUCT and installs under
# plugins/vine/vntest, where the model-viewer product never discovers it (appfw-plugin-system.md 2.6).
vn_add_plugin(DEMO_PLUGIN_TARGET demo_plugin)

set_target_properties(${DEMO_PLUGIN_TARGET} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# vn::ImageIO: the demo's cube-mapped box decodes its six faces from test_data/images (a shipped
# asset, not a generated one), which is what this module is for.
# vn::System: Process::currentExecutablePath(), which is half of the asset lookup (see
# demoAssetDirectory: the assets sit beside the executable, wherever it was launched from).
# This is the plugin the RPATH note in VinePluginHelper.cmake was written for: it links two
# libraries the application itself does not need.
target_link_libraries(${DEMO_PLUGIN_TARGET} PRIVATE vn::Appfw vn::Models vn::Graphics vn::ImageIO vn::Logging vn::System
    Qt6::Core Qt6::Gui Qt6::Widgets)
