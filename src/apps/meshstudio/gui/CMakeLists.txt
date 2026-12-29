set(APP_TARGET_NAME MeshStudio)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

file(GLOB_RECURSE SRC_FILE_LIST LIST_DIRECTORIES false *.cpp)
file(GLOB_RECURSE HEADER_FILE_LIST LIST_DIRECTORIES false *.hpp *.h)
file(GLOB_RECURSE RC_FILE_LIST LIST_DIRECTORIES false *.rc)
file(GLOB_RECURSE QRC_FILE_LIST LIST_DIRECTORIES false *.qrc)

qt_add_executable(${APP_TARGET_NAME} ${SRC_FILE_LIST} ${HEADER_FILE_LIST} ${RC_FILE_LIST} ${QRC_FILE_LIST})
# The application mark (res/app.qrc) is compiled into the GUI image so the window icon and the startup frame find it
# before any plugin loads; res/app.rc embeds the same mark as the Windows executable icon.
set_target_properties(${APP_TARGET_NAME} PROPERTIES AUTORCC ON)

vn_compile_options(${APP_TARGET_NAME})

# The product contract - windowed subsystem, executable name, folder, install rule - is one statement
# (see VineProductHelper.cmake). The id comes from the product root one directory up (vn_begin_product(meshstudio));
# the host reads it from the build (apps::kProductId), so it cannot disagree with the root that was installed (N12).
vn_add_product(${APP_TARGET_NAME} GUI)

target_link_libraries(${APP_TARGET_NAME} PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    vn::Appfw vn::Di vn::Global vn::Logging vn::Crash
    ProductIdentity)
