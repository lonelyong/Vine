set(TEST_NAME test_meshstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The algorithms are the kit, not the content plugin: the cases link the same compiled image the plugin's commands
# link, so an algorithm exists once and the suite cannot drift from what ships (G10). The kit is linked WITHOUT
# vn::Appfw on purpose - a suite that needed the document layer to call an algorithm would mean the split is only a
# directory (G2), so this link line is the test of it.
# MeshStudio is mesh-only: the kit links no B-rep module and the suite needs none.
target_link_libraries(${TEST_NAME} meshstudio::Kit)
# The resolution-search boundary test pins the private candidate helper directly rather than materialising an
# 18-million-triangle mesh; this include edge is test-only and changes no link dependency.
target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/kit/src)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
