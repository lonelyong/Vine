find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# The robotstudio product's own content plugin.
vn_add_plugin(ROBOTSTUDIO_TARGET robotstudio)

# The plugin's identity mark is the product's application artwork: embedded from gui/res/robotstudio.svg so there is one
# mark in the tree (the plugin does not copy the SVG into a source literal).
vn_product_mark_header(${ROBOTSTUDIO_TARGET} RobotStudioMark)

set_target_properties(${ROBOTSTUDIO_TARGET} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# robotstudio::Kit: the file rules and scene edits. vn::Appfw: the plugin base, documents, commands, panels.
# vn::RoboticsCore / vn::RoboticsIO: the device and workcell model the documents own. vn::MeshIO: the rigid-object
# command's mesh read (through the kit, but the plugin's command names the extension list). vn::Logging: the refusal
# paths of the openers.
target_link_libraries(${ROBOTSTUDIO_TARGET} PRIVATE
    robotstudio::Kit
    ProductSession
    vn::Appfw
    vn::Logging
    vn::MeshIO
    vn::Models
    vn::RoboticsCore
    vn::RoboticsIO
    Qt6::Core Qt6::Gui Qt6::Widgets)

# src/ is the module's private root; each LAYER below it is a root too, so a header keeps its bare name
# wherever it lives (the include rule reads a bare quoted include as "same directory", and a path with a
# slash would read as third-party in `check_include_hygiene.py`). One layer per directory document, scene,
# panels, forms, ribbon, commands - the split `robotstudio.md` 2.35 states.
target_include_directories(${ROBOTSTUDIO_TARGET} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/commands
    ${CMAKE_CURRENT_SOURCE_DIR}/src/documents
    ${CMAKE_CURRENT_SOURCE_DIR}/src/forms
    ${CMAKE_CURRENT_SOURCE_DIR}/src/panels
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ribbon
    ${CMAKE_CURRENT_SOURCE_DIR}/src/scene)

# The plugin's own UI text: res/translations/robotstudio_<locale>.ts, compiled into :/i18n/robotstudio_<locale>.qm.
# The loader installs it before load() runs and removes it on unload; the id here is the tr() context and the
# file-name prefix (see .ai/design/appfw-translation.md).
vn_add_translations(${ROBOTSTUDIO_TARGET} CONTEXT robotstudio TS_FILES res/translations/robotstudio_zh_CN.ts)
