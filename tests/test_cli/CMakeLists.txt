set(TEST_NAME test_cli)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core)

add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The CLI output formatter lives in appfw's private src/cli; the test reads it the way test_appfw reads Format.hpp.
target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/fw/appfw/src)

target_link_libraries(${TEST_NAME}
    vn::Appfw
    Qt6::Core)

# The host tests run against the real plugin tree: the same artefacts a product loads, including a GUI plugin that
# must stay headless-safe. meshstudio is built here for compile coverage, but it is deployed under the
# meshstudio product root, so the CLI does not discover it (appfw-app-hosts.md §2.14).
target_compile_definitions(${TEST_NAME} PRIVATE
    VN_CLI_PLUGIN_DIR="$<TARGET_FILE_DIR:vn_plugin_app_shell>"
    # The id the host under test declares, read from the product target: the fixture and the suite must model the same
    # product, and restating the literal would let the two drift apart silently (appfw-app-hosts.md N12).
    VN_TEST_PRODUCT_ID="$<TARGET_PROPERTY:VnTest,VN_PRODUCT_ID>")

add_dependencies(${TEST_NAME}
    VnTestCli
    MeshStudioCli
    BrepStudioCli
    vn_plugin_app_shell
    vn_plugin_demo_plugin
    vn_plugin_meshstudio
    vn_plugin_brepstudio
    vn_plugin_gfx_backend_vk
    vn_plugin_test_plugin)

# T32 fixture: a plugin built for the product domain, deployed by vn_add_plugin(... PRODUCT <id> NO_INSTALL).
# Built before the suite so the in-process host tests see a deterministic plugin tree.
add_subdirectory(product_plugin)
add_dependencies(${TEST_NAME} vn_plugin_cli_product_fixture CliFixtureDep CliPrivateDep)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})

# Process-level smoke tests: the console subsystem and the pre-boot answers, exercised through the installed contract.
# The version line also pins the shared product identity: "Vine Test CLI <project version>" comes from src/apps/common.
add_test(NAME vntest_cli_version COMMAND $<TARGET_FILE:VnTestCli> version)
set_tests_properties(vntest_cli_version PROPERTIES PASS_REGULAR_EXPRESSION "Vine Test CLI [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME vntest_cli_list_commands COMMAND $<TARGET_FILE:VnTestCli> list-commands)
set_tests_properties(vntest_cli_list_commands PROPERTIES PASS_REGULAR_EXPRESSION "list_commands")

# T32: the PRODUCT plugin target deploys under plugins/vine/<id>, a shared target keeps its root, and the product root
# resolves lib/ (the fixture links a library nothing else loads).
add_test(NAME vntest_cli_product_plugin
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:VnTestCli>
        -DPLUGIN_ROOT=$<TARGET_FILE_DIR:vn_plugin_cli_product_fixture>
        -DLIB_DIR=$<TARGET_FILE_DIR:CliFixtureDep>
        -DPRODUCT_ID=$<TARGET_PROPERTY:VnTest,VN_PRODUCT_ID>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/ProductPluginDeploys.cmake)

# T8: the pre-boot answers create no data directory. The script redirects HOME/XDG/APPDATA into one temp root and
# fails if anything appears below it.
add_test(NAME vntest_cli_preboot_creates_no_data
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:VnTestCli>
        -DROOT=${CMAKE_CURRENT_BINARY_DIR}/preboot-home
        -P ${CMAKE_CURRENT_SOURCE_DIR}/VersionCreatesNoData.cmake)

# The meshstudio product's console front end: the same host contract, a second product. Its version line
# pins the shared identity unit; its session command list must include the mesh operation commands the product
# plugin registers.
add_test(NAME meshstudio_cli_version COMMAND $<TARGET_FILE:MeshStudioCli> version)
set_tests_properties(meshstudio_cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "Vine Mesh Studio CLI [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME meshstudio_cli_list_commands COMMAND $<TARGET_FILE:MeshStudioCli> list-commands)
set_tests_properties(meshstudio_cli_list_commands PROPERTIES PASS_REGULAR_EXPRESSION "simplify")

# The conversion itself, end to end: write a triangle OBJ, convert it to an ASCII STL, and check the
# output is a real STL. The script drives the installed standalone `convert` action, not an internal helper.
add_test(NAME meshstudio_cli_convert
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -DIN_OBJ=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_convert_in.obj
        -DOUT_STL=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_convert_out.stl
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioConvert.cmake)

# The action help names its own configuration: `convert` is format/encoding conversion only, so the help names the
# shared conversion options and no processing switches.
add_test(NAME meshstudio_cli_convert_usage COMMAND $<TARGET_FILE:MeshStudioCli> convert --help)
set_tests_properties(meshstudio_cli_convert_usage PROPERTIES PASS_REGULAR_EXPRESSION "--encoding")

# Simplify and normal generation are standalone file actions beside convert.
add_test(NAME meshstudio_cli_simplify_usage COMMAND $<TARGET_FILE:MeshStudioCli> simplify --help)
set_tests_properties(meshstudio_cli_simplify_usage PROPERTIES PASS_REGULAR_EXPRESSION "--ratio")

add_test(NAME meshstudio_cli_generate_normals_usage COMMAND $<TARGET_FILE:MeshStudioCli> generate-normals --help)
set_tests_properties(meshstudio_cli_generate_normals_usage PROPERTIES PASS_REGULAR_EXPRESSION "--mode")

add_test(NAME meshstudio_cli_process_actions
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -DIN_OBJ=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_actions_in.obj
        -DOUT_SIMPLIFY=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_actions_simplify.stl
        -DOUT_SIMPLIFY_PRESERVE=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_actions_simplify_preserve.stl
        -DOUT_NORMALS=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_actions_normals.stl
        -DOUT_NORMALS_AUTO=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_actions_normals_auto.stl
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioActions.cmake)

# The brepstudio product's console front end: the same host contract, a third product. Its session command list must
# include the product document commands; `convert` is an explicit standalone action, not a command.
add_test(NAME brepstudio_cli_version COMMAND $<TARGET_FILE:BrepStudioCli> version)
set_tests_properties(brepstudio_cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "Vine BRep Studio CLI [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME brepstudio_cli_list_commands COMMAND $<TARGET_FILE:BrepStudioCli> list-commands)
set_tests_properties(brepstudio_cli_list_commands PROPERTIES PASS_REGULAR_EXPRESSION "export_mesh")

add_test(NAME brepstudio_cli_convert_usage COMMAND $<TARGET_FILE:BrepStudioCli> convert --help)
set_tests_properties(brepstudio_cli_convert_usage PROPERTIES PASS_REGULAR_EXPRESSION "--format")

if(VN_HAS_OCCT)
    # A STEP fixture written by the same construction/exporter path the product reads with; the conversion test
    # drives the real CLI and plugin command against it.
    add_executable(BrepStepFixture brep_fixture/BrepStepFixture.cpp)
    vn_compile_options(BrepStepFixture)
    set_target_properties(BrepStepFixture PROPERTIES FOLDER test)
    target_link_libraries(BrepStepFixture PRIVATE vn::Brep vn::BrepIO)
    add_dependencies(${TEST_NAME} BrepStepFixture)

    add_test(NAME brepstudio_cli_convert
        COMMAND ${CMAKE_COMMAND}
            -DCLI=$<TARGET_FILE:BrepStudioCli>
            -DFIXTURE=$<TARGET_FILE:BrepStepFixture>
            -DIN_STEP=${CMAKE_CURRENT_BINARY_DIR}/brepstudio_convert_in.step
            -DOUT_STL=${CMAKE_CURRENT_BINARY_DIR}/brepstudio_convert_out.stl
            -DOUT_OBJ=${CMAKE_CURRENT_BINARY_DIR}/brepstudio_convert_out.meshdata
            -DREFUSED_TEXT=${CMAKE_CURRENT_BINARY_DIR}/brepstudio_convert_refused_text.meshdata
            -DREFUSED_FORMAT=${CMAKE_CURRENT_BINARY_DIR}/brepstudio_convert_refused_format.meshdata
            -P ${CMAKE_CURRENT_SOURCE_DIR}/BrepStudioConvert.cmake)
endif()
