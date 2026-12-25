set(TEST_NAME test_meshstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The algorithms are the kit, not the content plugin: the cases link the same compiled image the plugin's commands
# link, so an algorithm exists once and the suite cannot drift from what ships (G10). The kit is linked WITHOUT
# vn::Appfw on purpose - a suite that needed the document layer to call an algorithm would mean the split is only a
# directory (G2), so this link line is the test of it.
# vn::Brep / vn::BrepIO: the STEP fixture is built through the same construction and exporter the product reads with,
# so the B-rep case exercises real bytes rather than a checked-in file.
target_link_libraries(${TEST_NAME} meshstudio::Kit vn::Brep vn::BrepIO)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
