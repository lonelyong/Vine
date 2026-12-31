set(TEST_NAME test_gui)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)

# The RobotStudio plugin's translation units, globbed exactly as vn_add_plugin() globs the plugin's src/: the GUI suite
# compiles the same code the plugin's load() registers, and one glob keeps a new file from being added to one of the two
# lists only (the omission used to surface as an undefined symbol at link time).
# The module's own TU is the one exception: RobotStudioPlugin.cpp declares the plugin metadata (VN_DECLARE_PLUGIN), and
# that declaration must exist once per process - in the loaded module, never beside it (see the shell's plugin tests).
file(GLOB_RECURSE ROBOTSTUDIO_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/*.cpp)
list(REMOVE_ITEM ROBOTSTUDIO_PLUGIN_SOURCES
     ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/RobotStudioPlugin.cpp)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets)

add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)
# The RobotStudio plugin's translation units above include the `ui_*.h` headers their `.ui` files generate, so this
# target runs uic exactly as the plugin's own does; the `.ui` files sit beside their `.cpp`, which is where uic looks.
set_property(TARGET ${TEST_NAME} PROPERTY AUTOUIC ON)
# The product's ribbon names its icons by resource path; compiling the same qrc here keeps those paths resolvable
# (and a renamed file then fails beside the case that names it, instead of only in the plugin's window).
set_property(TARGET ${TEST_NAME} PROPERTY AUTORCC ON)

# 注意：不直接链接 tp::SARibbon —— 它同时被 viAppfwd.dll 静态链接，再链一份
# 会与 DLL 内副本形成两份静态元对象，导致跨 DLL 边界的 qobject_cast 失败。
# 这里只加头文件路径供 static_cast（impl<T>）使用，不用 qobject_cast 断言。
target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/third_party/SARibbon
                                             ${CMAKE_SOURCE_DIR}/third_party/DockingPanes/inc
                                             # PreviewFit.hpp is a pure-arithmetic helper of the demo
                                             # (it lives in the plugin's src/, like the private appfw
                                             # header below) so its unit test can include it directly.
                                             ${CMAKE_SOURCE_DIR}/src/apps/vntest/plugins/demo_plugin/src
                                             # MeshInfoPanel.hpp / MeshDocumentOpeners.hpp of the meshstudio plugin:
                                             # the info panel is a header-only Control (no metadata, no signals) and
                                             # the payload opener is a header-only function precisely so this test
                                             # can drive them without loading the plugin - the plugin's load() registers
                                             # exactly those functions. The document they speak (MeshDocument.hpp)
                                             # sits beside them in that same directory, so it is found through the
                                             # include path above.
                                             ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src
                                             # BrepStudio's plugin headers: the document, view, panels and commands
                                             # are header/unit compiled into this suite so its cases drive the same code
                                             # the plugin's load() registers.
                                             ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src
                                             ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands
                                             # RobotStudioTest.cpp includes the robotstudio plugin's own headers
                                             # (the two documents, the scene walk and the one view). Each layer is
                                             # its own include root, so a header keeps its bare name wherever it
                                             # lives (robotstudio.md 2.35).
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/commands
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/documents
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/forms
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/panels
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/ribbon
                                             ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/src/scene
                                             # ShadingModeCommands.hpp of the shared shell: the display
                                             # commands live there, and the cases include the plugin's
                                             # own path.
                                             ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src
                                             # ConsoleUserIO is appfw-private (it lives in
                                             # src/, not sdk/): the headless progress test
                                             # constructs it directly, like test_asyncqt
                                             # includes the private Qt coroutine glue.
                                             ${CMAKE_SOURCE_DIR}/src/fw/appfw/src)

# The meshstudio cases register the plugin's OWN payload opener, and registerOpener<T> needs T's metadata
# (it reads the Type to bind the payload to a document type). `MeshDocumentPayload` lives in
# meshstudio::Kit, which this target links, so its single metadata definition comes from the shipped
# library rather than from a second plugin-local copy.
target_sources(${TEST_NAME}
    PRIVATE             # Every RobotStudio plugin source: the cases drive the SAME code the plugin's load() registers (payload
            # metadata, document types, commands, panels and the view), and nothing here dlopens the robotstudio
            # module, so each metadata exists exactly once in this target. One glob rather than a list, because a new
            # plugin .cpp used to be added here by hand and the omission only showed up as an undefined symbol at
            # link time.
            ${ROBOTSTUDIO_PLUGIN_SOURCES}
            # The product's ribbon contribution is an ordinary function (not plugin metadata), so the cases call
            # the same one the plugin's load() calls; that is what makes the tab's placement testable here.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/MeshStudioRibbon.cpp
            # The product's status-bar selection-tool action following the current mesh view.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/MeshSelectionToolStatusPresenter.cpp
            # The file entries live in the shell's Backstage; this installer is likewise an ordinary function the
            # cases call directly, so the same code that runs in the plugin is what they pin.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/MeshStudioBackstage.cpp
            # Its icons, addressed by resource path (see AUTORCC above).
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/res/res.qrc
            # The app_shell icons its default file pages name by resource path.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/res/res.qrc
            # The robotstudio icons: likewise addressed by resource path (the qrc is named distinctly so its
            # generated source cannot collide with meshstudio's).
            ${CMAKE_SOURCE_DIR}/src/apps/robotstudio/plugins/robotstudio/res/robotstudio.qrc
            # The product's `frame_selection` command: it reads the selection from the view and moves the camera,
            # and the structure-panel cases run it through a REAL command manager, so its metadata lives here.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/FrameSelectionCommand.cpp
            # The editing commands: the cases run them through a REAL command manager too, so their metadata
            # has to exist in this target.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/DeleteTrianglesCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/MergeCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/MeshUndoEditCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/MeshRedoEditCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/HideSelectedCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/HideUnselectedCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/ShowAllCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/SelectAllCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/BoxSelectCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/ClickSelectCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/InvertSelectionCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/ClearSelectionCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/WeldVerticesCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/CompactVerticesCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/FlipNormalsCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/RenameNodeCommand.cpp
            # The command that states the kit's triangle-ratio domain: the case reads its declaration against the kit's
            # own constants, which is what keeps the declared interval from drifting
            # (appfw-command-constraints.md 2.10), so the same code the plugin registers is what the case reads.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/SimplifyCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/GenerateNormalsCommand.cpp
            # `export`: the selected-scope cases drive the same command the plugin registers, so its metadata lives here.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/ExportCommand.cpp
            # `reload_document`: the cases run it through a REAL command manager (the source record and the
            # read-first/install-second rule are pinned there), so its metadata lives here as well.
            ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src/commands/ReloadDocumentCommand.cpp
            # BrepStudio's editing/history/reload/frame commands: the BrepStudio cases run them through a REAL command
            # manager too, so their metadata and command implementations live in this target.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/DeleteFaceCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/ModifyFaceCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/BrepReloadDocumentCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/BrepFrameSelectionCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/UndoEditCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/RedoEditCommand.cpp
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/commands/ExportMeshCommand.cpp
            # The product's ribbon contribution: the Edit tab and the View page's panel toggles are ordinary code the
            # cases drive through the same installer the plugin calls.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepStudioRibbon.cpp
            # BrepStudio's per-kind scene partition owns the retained leaf table and reconciliation implementation.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepScenePartition.cpp
            # The product's Backstage contribution: the Export page binds `export_mesh` and withdraws by provider.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepStudioBackstage.cpp
            # The product's dirty-document close/quit wording and wrappers over the shared ProductSession policy.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepCloseQuestion.cpp
            # The product's status-bar display-mode action following the current B-rep view.
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepDisplayStatusPresenter.cpp
            # Its icons, addressed by resource path (see AUTORCC above).
            ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/res/brepstudio.qrc
            # The shell's display commands: the cases register and run them through a REAL command manager
            # (executeCommandAndWait), which is what the layer they live in is for, so the classes' metadata
            # has to exist in this target. The sandbox cases do load the real app_shell as well - that is
            # safe: the cases use a manager of their own (the names cannot collide), and Type::obtain answers
            # a second image with the descriptor it already has.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/commands/ShadingModeCommands.cpp
            # The shell's catalogue builder: the product command policy and the empty-group/tab rule are pinned
            # by the cases, so the same function the plugin's load() calls is what they exercise.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/AppShellUi.cpp
            # The shell's shared status-bar selection-domain presenter: the cases drive the same object the plugin
            # creates and withdraws at unload.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/SelectionStatusPresenter.cpp
            # The Backstage "Recent" page: built from the recent-documents list and rebuilt when it changes, so the
            # cases drive the same class the plugin's load() installs.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/RecentPage.cpp
            # The shell's standard Open/Save pages: built from the registered document types and rebuilt when the
            # registry changes.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/FilePages.cpp
            # The shell's type picker for `create_document`: the form the plugin registers for that command.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/CreateDocumentForm.cpp
            # The shell's file picker for `open_document`: the file-first form the plugin registers for that command.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/OpenDocumentForm.cpp
            # The shell's one open flow command: the flow every type with a readable file format is opened through.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/commands/OpenDocumentCommand.cpp
            # The shell's save-as command: its format filters and suffix selection are driven against the console prompt.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/commands/SaveDocumentAsCommand.cpp
            # The navigation preference's vocabulary (`turntable` / `trackball` / `first_person`) is what the
            # View page's combo and the configuration item both name, so the cases need it here as well.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/NavigationPreference.cpp
            # The console router and its toggle command: the cases drive the same routing object the plugin builds
            # and the toggle command through a real command manager.
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/ConsoleLogRouter.cpp
            ${CMAKE_SOURCE_DIR}/src/plugins/app_shell/src/commands/ToggleConsoleLogCommand.cpp)

# A plugin loaded from OUTSIDE the application directory (which is exactly what UserPluginSandbox
# copies into /tmp/vn_test_plugins) cannot use its own RUNPATH to find anything: the loader only
# has the libraries the HOST process already loaded, and dlopen reports the plugin itself as
# "missing dependency: <plugin>" without naming the library. The sandbox loads app_shell and
# test_plugin, and app_shell needs Appfw / Graphics / Qt (:Logging comes through Appfw) - all of
# which this target links. The demo plugin is NOT loaded here and is the one plugin that needs more
# (see cmake/VinePluginHelper.cmake): add vn::ImageIO / vn::System to this list if a case ever loads
# it from a sandbox.
target_link_libraries(${TEST_NAME}
    ProductSession
    vn::Appfw
    vn::Progress
    vn::Geom
    vn::Graphics
    Qt6::Core Qt6::Gui Qt6::Widgets
    # The command cases assert on the LOG LEVEL a status is recorded with (a NotApplicable result
    # must not be an error), so they attach a LogSink - same reason test_appfw links it.
    vn::Logging
    # The meshstudio cases drive its OPENERS, and the file opener calls MeshLoader: the plugin's own
    # registration just forwards to that header-only function, so this is the only extra library the
    # viewer's "open a model file" path needs here.
    vn::MeshIO
    # The algorithms those cases run through the plugin's real commands: the kit, compiled once and linked exactly
    # as the plugin links it (its include root is what makes meshstudio/kit/*.hpp resolvable).
    meshstudio::Kit
    # BrepStudio's suites build their STEP/IGES/BREP fixtures through the B-rep construction and brepio exporters.
    vn::Brep
    vn::BrepIO
    # BrepStudio's headless kit backs the product document's edit pipeline and its kit payload opener.
    brepstudio::Kit
    # The RobotStudio cases drive the product's real view over the product's real file rules: the device case opens
    # the shared .rsdev fixture through the kit, so the suite needs exactly what the plugin links.
    robotstudio::Kit)

# Plugins that a current host must refuse, to test the ABI guard end to end: one
# built before the handshake existed, one built against a newer framework. They live
# here (not in src/plugins) because only the tests consume them and they are never
# deployed; the tests load them by the paths injected below.
add_library(vn_plugin_fixture_legacy MODULE fixtures/LegacyPlugin.cpp)
add_library(vn_plugin_fixture_future MODULE fixtures/FuturePlugin.cpp)
add_library(vn_plugin_fixture_chain MODULE fixtures/ChainPlugin.cpp)
add_library(vn_plugin_fixture_loop_a MODULE fixtures/LoopAPlugin.cpp)
add_library(vn_plugin_fixture_loop_b MODULE fixtures/LoopBPlugin.cpp)
add_library(vn_plugin_fixture_colon MODULE fixtures/ColonNamePlugin.cpp)
foreach(fixture vn_plugin_fixture_legacy vn_plugin_fixture_future vn_plugin_fixture_chain
        vn_plugin_fixture_loop_a vn_plugin_fixture_loop_b vn_plugin_fixture_colon)
    set_target_properties(${fixture} PROPERTIES PREFIX "" FOLDER test)
    target_link_libraries(${fixture} PRIVATE vn::Appfw)
endforeach()

target_compile_definitions(${TEST_NAME} PRIVATE
    # The suite models the installed host, so it declares the same product id - read from the product target instead of
    # repeated here, or the two would drift apart silently (appfw-app-hosts.md N12).
    VN_TEST_PRODUCT_ID="$<TARGET_PROPERTY:VnTest,VN_PRODUCT_ID>"
    # Where the shared assets live: test_data/CMakeLists.txt stages them beside the binaries, so the RobotStudio
    # device case joins this with a relative path instead of inventing one.
    VN_TEST_DATA_DIR="${VN_TEST_DATA_STAGE_DIR}"
    VN_LEGACY_ABI_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_legacy>"
    VN_FUTURE_ABI_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_future>"
    VN_CHAIN_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_chain>"
    VN_LOOP_A_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_loop_a>"
    VN_LOOP_B_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_loop_b>"
    VN_COLON_NAME_PLUGIN="$<TARGET_FILE:vn_plugin_fixture_colon>")
add_dependencies(${TEST_NAME} vn_plugin_fixture_legacy vn_plugin_fixture_future vn_plugin_fixture_chain
                 vn_plugin_fixture_loop_a vn_plugin_fixture_loop_b vn_plugin_fixture_colon)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})

# A product's layout is a declaration (vn_add_product ID/NAME + vn_add_plugin PRODUCT): pin each one in the build tree
# so a mistyped or missing id fails here instead of at run time (an unscanned product root is silent - N12).
add_test(NAME meshstudio_product_layout
    COMMAND ${CMAKE_COMMAND}
        -DPLUGIN=$<TARGET_FILE:vn_plugin_meshstudio>
        -DPRODUCT=meshstudio
        -DAPP=$<TARGET_FILE:MeshStudio>
        -DAPP_NAME=meshstudio
        -DSHARED=$<TARGET_FILE:vn_plugin_app_shell>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ProductLayout.cmake)

add_test(NAME robotstudio_product_layout
    COMMAND ${CMAKE_COMMAND}
        -DPLUGIN=$<TARGET_FILE:vn_plugin_robotstudio>
        -DPRODUCT=robotstudio
        -DAPP=$<TARGET_FILE:RobotStudio>
        -DAPP_NAME=robotstudio
        -DSHARED=$<TARGET_FILE:vn_plugin_app_shell>
        -DPACKAGE_CONFIG=${CMAKE_BINARY_DIR}/src/apps/robotstudio/RobotStudioConfig.cmake
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ProductLayout.cmake)

add_test(NAME brepstudio_product_layout
    COMMAND ${CMAKE_COMMAND}
        -DPLUGIN=$<TARGET_FILE:vn_plugin_brepstudio>
        -DPRODUCT=brepstudio
        -DAPP=$<TARGET_FILE:BrepStudio>
        -DAPP_NAME=brepstudio
        -DSHARED=$<TARGET_FILE:vn_plugin_app_shell>
        -DPACKAGE_CONFIG=${CMAKE_BINARY_DIR}/src/apps/brepstudio/BrepStudioConfig.cmake
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ProductLayout.cmake)

# The test harness' own product: demo_plugin is installed into plugins/vine/<id>, the GUI front end is named after the
# id, and the shell every product loads stays shared.
add_test(NAME vntest_product_layout
    COMMAND ${CMAKE_COMMAND}
        -DPLUGIN=$<TARGET_FILE:vn_plugin_demo_plugin>
        -DPRODUCT=$<TARGET_PROPERTY:VnTest,VN_PRODUCT_ID>
        -DAPP=$<TARGET_FILE:VnTest>
        -DAPP_NAME=vntest
        -DSHARED=$<TARGET_FILE:vn_plugin_app_shell>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ProductLayout.cmake)
add_dependencies(${TEST_NAME} MeshStudio vn_plugin_meshstudio VnTest vn_plugin_demo_plugin vn_plugin_app_shell
                          RobotStudio vn_plugin_robotstudio stage_test_data)

# 这个用例会创建真实的 QWidget：在 ctest 下强制用 offscreen 平台，
# 否则 WSLg / 远程桌面里会弹出一堆窗口（被中断时会留下卡死的窗口）。
# 手跑时仍可自己指定：QT_QPA_PLATFORM=offscreen ./bin/test_gui
set_tests_properties(${TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# offscreen 插件得真在树里，否则 Qt 在**任何用例跑起来之前**就 abort
# （qt.qpa.plugin: Could not find the Qt platform plugin "offscreen"），下面那条 CTest 永远红 ——
# 实测：本机 Release 树只有 windeployqt 部署的 qwindows.dll，DeployQt 那个目标没人跑。
# 所以这里自己带上它：插件与 Qt 库同目录（测试可执行文件旁边），不依赖"有人记得跑 DeployQt"。
vn_find_qt_offscreen_plugin_dir(VN_QT_OFFSCREEN_PLUGIN_DIR)
if (VN_QT_OFFSCREEN_PLUGIN_DIR)
    add_custom_command(
            TARGET ${TEST_NAME}
            POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${TEST_NAME}>/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${VN_QT_OFFSCREEN_PLUGIN_DIR}/${VN_QT_OFFSCREEN_PLUGIN_NAME}"
                    "$<TARGET_FILE_DIR:${TEST_NAME}>/platforms/"
            COMMENT "--------Deploy the offscreen platform plugin (ctest uses QT_QPA_PLATFORM=offscreen)")
else ()
    message(WARNING "${TEST_NAME}: no offscreen platform plugin found; ctest will not start this suite "
            "(QT_QPA_PLATFORM=offscreen)")
endif ()
