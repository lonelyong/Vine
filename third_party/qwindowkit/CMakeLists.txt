# QWindowKit: cross-platform frameless window customization for Qt (Apache-2.0). Built here as one
# static target like the other third_party libraries. The sources use Qt's private headers, so the
# Qt installation must ship them (Debian/Ubuntu: qt6-base-private-dev).
set(QT_NO_PRIVATE_MODULE_WARNING ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
find_package(Qt6 REQUIRED COMPONENTS CorePrivate GuiPrivate WidgetsPrivate)

file(GLOB_RECURSE HEADER_FILE_LIST ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
file(GLOB_RECURSE SRC_FILE_LIST ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

if(APPLE)
    enable_language(OBJCXX)
    file(GLOB_RECURSE OBJC_FILE_LIST ${CMAKE_CURRENT_SOURCE_DIR}/src/*.mm)
    list(APPEND SRC_FILE_LIST ${OBJC_FILE_LIST})
    set(PLATFORM_EXCLUDE "(windows|win32|_win|x11|wayland|_linux)")
elseif(WIN32)
    set(PLATFORM_EXCLUDE "(_linux|_mac|cocoa|x11|wayland)")
else()
    set(PLATFORM_EXCLUDE "(windows|win32|_win|_mac|cocoa)")
endif()

set(ALL_HEADERS ${HEADER_FILE_LIST})
list(FILTER HEADER_FILE_LIST EXCLUDE REGEX "${PLATFORM_EXCLUDE}")
list(FILTER SRC_FILE_LIST EXCLUDE REGEX "${PLATFORM_EXCLUDE}")

# The sources include <QWKCore/...>, <QWKWidgets/...> and <QWKCore/private/...>. Mirror that layout in
# the build tree with a forwarding header per source header.
set(QWK_INCLUDE_DIR ${CMAKE_CURRENT_BINARY_DIR}/include)
file(MAKE_DIRECTORY ${QWK_INCLUDE_DIR}/QWKCore/private ${QWK_INCLUDE_DIR}/QWKWidgets/private)

foreach(header IN LISTS ALL_HEADERS)
    file(RELATIVE_PATH rel ${CMAKE_CURRENT_SOURCE_DIR}/src ${header})
    if(rel MATCHES "^core")
        set(module QWKCore)
    else()
        set(module QWKWidgets)
    endif()
    get_filename_component(name ${header} NAME)
    if(name MATCHES "_p\\.")
        set(dest ${QWK_INCLUDE_DIR}/${module}/private/${name})
    else()
        set(dest ${QWK_INCLUDE_DIR}/${module}/${name})
    endif()
    file(GENERATE OUTPUT ${dest} CONTENT "#include \"${header}\"\n")
endforeach()

file(GENERATE OUTPUT ${QWK_INCLUDE_DIR}/QWKCore/qwkconfig.h CONTENT
"#ifndef QWINDOWKIT_QWKCONFIG_H
#define QWINDOWKIT_QWKCONFIG_H

#define QWINDOWKIT_FORCE_QT_WINDOW_CONTEXT -1
#define QWINDOWKIT_ENABLE_STYLE_AGENT 1
#define QWINDOWKIT_ENABLE_WINDOWS_SYSTEM_BORDERS 1

#endif // QWINDOWKIT_QWKCONFIG_H
")

add_library(QWindowKit STATIC "")
add_library(tp::QWindowKit ALIAS QWindowKit)

target_sources(QWindowKit
    PRIVATE
    ${HEADER_FILE_LIST}
    ${SRC_FILE_LIST})

set_target_properties(QWindowKit PROPERTIES
    AUTOMOC ON
    POSITION_INDEPENDENT_CODE ON
    FOLDER third_party
)

target_compile_definitions(QWindowKit PUBLIC
    QWK_CORE_STATIC
    QWK_WIDGETS_STATIC
)

target_include_directories(QWindowKit
    PUBLIC
    $<BUILD_INTERFACE:${QWK_INCLUDE_DIR}>
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/contexts
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/kernel
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/shared
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/style
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets
)

target_link_libraries(QWindowKit
    PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    PRIVATE
    Qt6::CorePrivate
    Qt6::GuiPrivate
    Qt6::WidgetsPrivate
)

if(WIN32)
    target_link_libraries(QWindowKit PRIVATE uxtheme advapi32)
elseif(APPLE)
    target_link_libraries(QWindowKit PRIVATE
        "-framework Foundation"
        "-framework Cocoa"
        "-framework AppKit")
endif()
