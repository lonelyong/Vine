set(TEST_NAME test_meshstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The product's business is the product library, not the content plugin: the cases link the same compiled image the
# plugin's commands link, so an algorithm exists once and the suite cannot drift from what ships (G10).
target_link_libraries(${TEST_NAME} vn::MeshStudioCore)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
