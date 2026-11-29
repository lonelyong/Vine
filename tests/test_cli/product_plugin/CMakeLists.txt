# T32 fixture: a plugin built for the CLI's product domain (plugins/vine/apps/vine-cli). See src/CliProductFixture.cpp.
#
# The plugin links a library in <build>/lib that no other module in the test process loads, so "loaded" in
# `vine-cli --list-plugins` is the proof that the product root is scanned AND that its RUNPATH reaches lib/ - the one
# fact that differs between the shared root and a product root.
add_library(CliFixtureDep SHARED dep/FixtureDep.cpp)
set_target_properties(CliFixtureDep PROPERTIES OUTPUT_NAME cli_fixture_dep FOLDER test)
target_compile_definitions(CliFixtureDep PRIVATE CLI_FIXTURE_DEP_BUILD)
# Inherits CMAKE_LIBRARY_OUTPUT_DIRECTORY (<build>/lib) on purpose: that is the directory the plugin must reach.

# NO_INSTALL: the fixture must never be installed, but it must use the same directory/RUNPATH rule a product plugin
# uses - that rule is what this test covers.
vn_add_plugin(CLI_PRODUCT_FIXTURE_TARGET cli_product_fixture PRODUCT vine-cli NO_INSTALL)
set_target_properties(${CLI_PRODUCT_FIXTURE_TARGET} PROPERTIES FOLDER test)

target_include_directories(${CLI_PRODUCT_FIXTURE_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/dep)
target_link_libraries(${CLI_PRODUCT_FIXTURE_TARGET} PRIVATE vn::Appfw CliFixtureDep)
