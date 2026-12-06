find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# The robotstudio product's own content plugin.
vn_add_plugin(ROBOTSTUDIO_TARGET robotstudio)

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
    vn::Appfw
    vn::Logging
    vn::MeshIO
    vn::Models
    vn::RoboticsCore
    vn::RoboticsIO
    Qt6::Core Qt6::Gui Qt6::Widgets)

# The plugin's own UI text: res/translations/robotstudio_<locale>.ts, compiled into :/i18n/robotstudio_<locale>.qm.
# The loader installs it before load() runs and removes it on unload; the id here is the tr() context and the
# file-name prefix (see .ai/design/appfw-translation.md).
vn_add_translations(${ROBOTSTUDIO_TARGET} CONTEXT robotstudio TS_FILES res/translations/robotstudio_zh_CN.ts)
