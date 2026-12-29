set(TEST_NAME test_brepstudio)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

# The kit is the product's headless business: the suite links the compiled image without vn::Appfw on the line.
# The highlight witnesses drive the plugin-private BrepHighlight/BrepScene headers over the generic Graphics scene and
# material contracts (the appfw selection header is header-only), and the kit cases decide the projection cache and
# scene partition the product composes around them.
target_link_libraries(${TEST_NAME} PRIVATE brepstudio::Kit vn::Brep vn::BrepIO vn::Graphics)

target_include_directories(${TEST_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src
    ${CMAKE_SOURCE_DIR}/src/fw/appfw/sdk)

# BrepScene's retained per-kind partition implementation is compiled into the suite so its split face/edge cases drive
# the same code the plugin registers.
target_sources(${TEST_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src/apps/brepstudio/plugins/brepstudio/src/BrepScenePartition.cpp)

# The multi-part STEP fixture is written through XCAF in this suite, so the test needs the same optional backend
# modules the BrepIO assembly reader uses.
include(VineOpenCASCADE)
vn_link_opencascade(${TEST_NAME} VN_BREPSTUDIO_TEST_HAS_OCCT XCAF)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
