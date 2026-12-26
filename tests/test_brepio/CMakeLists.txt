set(TEST_NAME test_brepio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)
target_link_libraries(${TEST_NAME} PRIVATE vn::BrepIO vn::Brep vn::Geom)

# The backend is optional: when OCCT is configured the round-trip case builds a real solid, so the test needs the
# headers and the libraries. Use the shared probe so the include/library directories follow the target the same way
# they do for the BrepIO module. Runtime deployment is handled by vn_link_opencascade() as well (vcpkg's applocal step
# copies the DLLs of linked packages when the project is configured with the vcpkg toolchain).
include(VineOpenCASCADE)
vn_link_opencascade(${TEST_NAME} VN_BREPIO_HAS_OCCT XCAF)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
