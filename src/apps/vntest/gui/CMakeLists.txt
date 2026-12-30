set(APP_TARGET_NAME VnTest)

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

# The product contract - windowed subsystem, executable name, folder, install rule - is one statement (see
# VineProductHelper.cmake). The id comes from the product root one directory up (../, vn_begin_product(vntest)), which
# is also the plugin domain `plugins/vine/vntest` this front end scans and the directory its own content plugins are
# installed from; app_shell and the render backend stay in the shared root because every product loads them.
vn_add_product(${APP_TARGET_NAME} GUI)

target_link_libraries(${APP_TARGET_NAME} PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    vn::Appfw vn::Di vn::Global vn::Logging vn::Crash
    ProductIdentity)
    
# add_custom_command(TARGET ${APP_TARGET_NAME} POST_BUILD
#     COMMAND ${CMAKE_COMMAND} -E copy_if_different
#         $<TARGET_FILE:Qt6::Core>
#         $<TARGET_FILE:Qt6::Gui>
#         $<TARGET_FILE:Qt6::Widgets>
#         $<TARGET_FILE_DIR:${APP_TARGET_NAME}>)
# set_target_properties(${APP_TARGET_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)

# copy_qt_dependencies(${APP_TARGET_NAME} Qt::Core Qt::Widgets Qt::Gui)

# find_package(Qt6 REQUIRED COMPONENTS Core)
# qt_standard_project_setup()

# qt_add_executable(MyApp main.cpp)

# install(TARGETS MyApp
#     BUNDLE  DESTINATION .
#     RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
# )

# qt_generate_deploy_app_script(
#     TARGET MyApp
#     OUTPUT_SCRIPT deploy_script
#     NO_UNSUPPORTED_PLATFORM_ERROR
# )
# install(SCRIPT ${deploy_script})

