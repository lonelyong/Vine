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

# T11 (app-vntest-cli.md F8): Ctrl-C cancels the live chain through test_plugin's test_wait and the process exits 130.
# The script needs a POSIX shell to deliver the signal to a child, so the test exists only on POSIX.
if(NOT WIN32)
    add_test(NAME vntest_cli_sigint
        COMMAND ${CMAKE_COMMAND}
            -DCLI=$<TARGET_FILE:VnTestCli>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/SigintCancels.cmake)

    # F7 (appfw-close-and-quit.md): --on-quit=wait lets the work finish, a second request escalates, and SIGTERM is a
    # quit request too (143). Same POSIX-only reason as the case above.
    add_test(NAME vntest_cli_stop_policies
        COMMAND ${CMAKE_COMMAND}
            -DCLI=$<TARGET_FILE:VnTestCli>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/StopPolicies.cmake)
endif()

# T8: the pre-boot answers create no data directory. The script redirects HOME/XDG/APPDATA into one temp root and
# fails if anything appears below it.
add_test(NAME vntest_cli_preboot_creates_no_data
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:VnTestCli>
        -DROOT=${CMAKE_CURRENT_BINARY_DIR}/preboot-home
        -P ${CMAKE_CURRENT_SOURCE_DIR}/VersionCreatesNoData.cmake)

# The meshstudio product's console front end: the same host contract, a second product. Its version line
# pins the shared identity unit; its command list must include the mesh operation commands the product
# plugin registers.
add_test(NAME meshstudio_cli_version COMMAND $<TARGET_FILE:MeshStudioCli> version)
set_tests_properties(meshstudio_cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "Vine Mesh Studio CLI [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME meshstudio_cli_list_commands COMMAND $<TARGET_FILE:MeshStudioCli> list-commands)
set_tests_properties(meshstudio_cli_list_commands PROPERTIES PASS_REGULAR_EXPRESSION "convert")

# A processing command declares the document it acts on: one-shot `simplify` has no current document, so the
# dispatcher refuses it before the body (NotApplicable, exit 3). The script asserts the exit code and the --json
# status document; it cannot grep the sentence, because the sentence is translated into the user's UI language.
add_test(NAME meshstudio_cli_simplify_needs_document
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioNeedsDocument.cmake)

# The conversion itself, end to end: write a triangle OBJ, convert it to an ASCII STL, and check the
# output is a real STL. The script drives the installed command contract, not an internal helper.
add_test(NAME meshstudio_cli_convert
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -DIN_OBJ=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_convert_in.obj
        -DOUT_STL=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_convert_out.stl
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioConvert.cmake)

# F2/T6: a successful open names the document it created in the result (`document`, `type` outputs), which is the
# CLI's answer to "what did the open produce" - the command declares it, the CLI only renders it.
add_test(NAME meshstudio_cli_open_document_reports_the_document
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -DIN_OBJ=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_open_in.obj
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioOpen.cmake)

# The generation help is generated from the declaration, so a new step appears in it without a second list: this
# pins that the batch chain is part of what the command says about itself.
add_test(NAME meshstudio_cli_convert_usage COMMAND $<TARGET_FILE:MeshStudioCli> exec convert --help)
set_tests_properties(meshstudio_cli_convert_usage PROPERTIES PASS_REGULAR_EXPRESSION "--simplify")

# The batch chain end to end: simplify and normals run before the export, so the written file holds fewer
# triangles than the source did.
add_test(NAME meshstudio_cli_convert_chain
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:MeshStudioCli>
        -DIN_OBJ=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_chain_in.obj
        -DOUT_STL=${CMAKE_CURRENT_BINARY_DIR}/meshstudio_chain_out.stl
        -P ${CMAKE_CURRENT_SOURCE_DIR}/MeshstudioConvertChain.cmake)

# The brepstudio product's console front end: the same host contract, a third product. Its command list must include
# the headless `convert` command the product plugin registers.
add_test(NAME brepstudio_cli_version COMMAND $<TARGET_FILE:BrepStudioCli> version)
set_tests_properties(brepstudio_cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "Vine BRep Studio CLI [0-9]+\\.[0-9]+\\.[0-9]+")

add_test(NAME brepstudio_cli_list_commands COMMAND $<TARGET_FILE:BrepStudioCli> list-commands)
set_tests_properties(brepstudio_cli_list_commands PROPERTIES PASS_REGULAR_EXPRESSION "convert")

add_test(NAME brepstudio_cli_convert_usage COMMAND $<TARGET_FILE:BrepStudioCli> exec convert --help)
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
