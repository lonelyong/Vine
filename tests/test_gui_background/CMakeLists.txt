set(TEST_NAME test_gui_background)
file(GLOB SRC_FILE_LIST CONFIGURE_DEPENDS *.cpp)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets)

add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)

target_link_libraries(${TEST_NAME}
    PRIVATE
    vn::Appfw
    vn::Logging
    ProductIdentity
    Qt6::Core Qt6::Gui Qt6::Widgets)

# The rule is the Windows platform's WM_ERASEBKGND surface: the real native window is required, so this suite runs on
# the host platform rather than headless. The test binary is registered on every platform and skips on the others (the
# fill is Windows-only).
add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})

if(WIN32)
    target_link_libraries(${TEST_NAME} PRIVATE Gdi32 User32)
    set_tests_properties(${TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")
endif()
