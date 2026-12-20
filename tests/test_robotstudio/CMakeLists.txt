set(TEST_NAME test_robotstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The kit is the product's business: the cases link the same compiled image the plugin links, WITHOUT vn::Appfw on the
# line, which is what proves the split is a boundary rather than a directory (G2).
target_link_libraries(${TEST_NAME} robotstudio::Kit)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
