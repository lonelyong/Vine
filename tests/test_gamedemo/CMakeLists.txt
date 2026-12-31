set(TEST_NAME test_gamedemo)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The gameplay model is the kit, not the content plugin: the suite links the same compiled image the plugin links
# without vn::Appfw or vn::Graphics on the line, which is what proves the split is a boundary rather than a directory.
target_link_libraries(${TEST_NAME} gamedemo::Kit)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
