find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(Qt6 CONFIG QUIET COMPONENTS LinguistTools)
qt_standard_project_setup()

# The brepstudio content plugin registers the `brep` document type, its readable formats, its view and its panels.
vn_add_plugin(BREPSTUDIO_TARGET brepstudio)

# The plugin's identity mark is the product's application artwork: embedded from gui/res/brepstudio.svg so there is one
# mark in the tree (the plugin does not copy the SVG into a source literal).
vn_product_mark_header(${BREPSTUDIO_TARGET} BrepStudioMark)

set_target_properties(${BREPSTUDIO_TARGET} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# brepstudio::Kit: headless B-rep read/projection. vn::Appfw: plugin, document, commands and dock panels.
# vn::Brep / vn::BrepIO: product types and format capability. vn::Graphics: the document view's render control and
# generic scene conversion. vn::Logging: opener/format refusal diagnostics.
# src/ is the plugin's private root; commands/ is its own layer root so command sources include their helpers by
# bare name (same rule as RobotStudio's layers).
target_include_directories(${BREPSTUDIO_TARGET} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/commands)

target_link_libraries(${BREPSTUDIO_TARGET} PRIVATE
    brepstudio::Kit
    ProductSession
    vn::Appfw
    vn::Brep
    vn::BrepIO
    vn::Graphics
    vn::Logging
    vn::Models
    Qt6::Core Qt6::Gui Qt6::Widgets)

vn_add_translations(${BREPSTUDIO_TARGET} CONTEXT brepstudio TS_FILES res/translations/brepstudio_zh_CN.ts)
