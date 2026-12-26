set(TEST_NAME test_brepstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The kit is the product's headless business: the suite links the compiled image without vn::Appfw on the line.
target_link_libraries(${TEST_NAME} PRIVATE brepstudio::Kit vn::Brep vn::BrepIO)

# The multi-part STEP fixture is written through XCAF in this suite, so the test needs the same optional backend
# modules the BrepIO assembly reader uses.
include(VineOpenCASCADE)
vn_link_opencascade(${TEST_NAME} VN_BREPSTUDIO_TEST_HAS_OCCT XCAF)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
