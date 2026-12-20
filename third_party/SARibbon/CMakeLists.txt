find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

add_library(SARibbon STATIC "")
add_library(tp::SARibbon ALIAS SARibbon)

target_sources(SARibbon
    PRIVATE
        SARibbon.cpp
        SARibbon.h
)

set_target_properties(SARibbon PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
    POSITION_INDEPENDENT_CODE ON
    FOLDER third_party
)

target_include_directories(SARibbon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}>
)

target_link_libraries(SARibbon
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
)

# The frameless title bar is served by the third-party helper vendored beside this library:
# with this definition SARibbonMainWindow drives a `QWK::WidgetWindowAgent` instead of its own
# `SAFramelessHelper`, and Qt's private headers reach the vendored sources (Debian/Ubuntu:
# qt6-base-private-dev).
#
# PUBLIC, not PRIVATE: the definition changes the class's DECLARATIONS, not only its bodies.
# Without it SARibbonMainWindow offers framelessHelper() / setRubberBandOnResize() /
# isRubberBandOnResize(); with it those disappear and setFramelessHitTestVisible() and the
# Windows nativeEvent() go away. A consumer compiled with the other answer would call a member
# this library never built, so the choice travels with every user of this target.
target_compile_definitions(SARibbon PUBLIC SARIBBON_USE_3RDPARTY_FRAMELESSHELPER=1)

# QWindowKit is a PRIVATE build detail: SARibbon.h includes no QWK header (the agent appears
# only in SARibbon.cpp and in the private data), so no consumer needs its include path or its
# static-library defines. A static library still carries this dependency to the final link.
target_link_libraries(SARibbon PRIVATE tp::QWindowKit)