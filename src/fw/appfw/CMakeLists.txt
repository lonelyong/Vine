
find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets Svg)
# lrelease only (never lupdate at build time): optional, so a Qt install without LinguistTools still builds.
find_package(Qt6 CONFIG QUIET COMPONENTS LinguistTools)
qt_standard_project_setup()

set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

vn_add_library(APPFW_TARGET_NAME Appfw)

# The version a plugin reports as "built against" (PluginAbi::framework_version).
# PUBLIC: the application, the plugins and the tests all link this target and
# therefore compile the same value, which is the point - a plugin reports the
# framework version it was built with, not the one it is loaded into.
target_compile_definitions(${APPFW_TARGET_NAME} PUBLIC VN_APPFW_VERSION="${PROJECT_VERSION}")

# gui/View3D is the SDK's ability interface for "this view has a 3D area". Its key function is compiled in
# src/gui/View3D.cpp, so this library emits the typeinfo once and a command's dynamic_cast crosses a plugin boundary
# against the same type.

set_target_properties(${APPFW_TARGET_NAME} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# The framework's own UI text: res/translations/appfw_zh_CN.ts (sources of truth, in git) compiled into
# :/i18n/appfw_zh_CN.qm. English is the source language now, so it needs no catalog; Chinese is the translation.
vn_add_translations(${APPFW_TARGET_NAME} CONTEXT appfw TS_FILES res/translations/appfw_zh_CN.ts)

target_link_libraries(${APPFW_TARGET_NAME}
    PUBLIC vn::Async vn::Core vn::Di vn::Math vn::Global vn::Graphics vn::Windowing vn::Progress
    PRIVATE
    vn::Logging
    vn::Runtime
    tp::SARibbon
    tp::DockingPanes
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)

if(WIN32)
    # WindowBackgroundRule.cpp (the Windows erase-background filter) fills a window's background through GDI and User32.
    target_link_libraries(${APPFW_TARGET_NAME} PRIVATE Gdi32 User32)
endif()

# Application factories: AppBuilder.cpp, GuiAppBuilder.cpp.
