set(TEST_NAME test_asyncqt)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core)

add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

target_link_libraries(${TEST_NAME}
    vn::Appfw
    vn::Async
    Qt6::Core)

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
