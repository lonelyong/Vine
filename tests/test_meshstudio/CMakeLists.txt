set(TEST_NAME test_meshstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The product plugin's operation layer is header-only so a product suite can drive it without dlopen: the
# cases include the same header the plugin's commands include (a copy would let the two drift).
target_include_directories(${TEST_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src/apps/meshstudio/plugins/meshstudio/src)

# vn::MeshIO is the conversion itself; vn::Models and vn::Geom are the mesh vocabulary it moves.
target_link_libraries(${TEST_NAME} vn::MeshIO vn::Models vn::Geom)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
