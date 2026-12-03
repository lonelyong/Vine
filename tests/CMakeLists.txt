include(GoogleTest)
include(FetchContent)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(VN_USE_FETCHCONTENT)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(BUILD_GTEST ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE) # Tests are not installed.

    FetchContent_Declare(
      googletest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG        v1.17.0
    )
    FetchContent_MakeAvailable(googletest)

    set_target_properties(gtest PROPERTIES FOLDER third_party)
    set_target_properties(gtest_main PROPERTIES FOLDER third_party)
else()
    # Consume googletest from vcpkg or a local install.
    find_package(GTest CONFIG REQUIRED)
    # Normalize to the FetchContent target names used below.
    if(NOT TARGET gtest AND TARGET GTest::gtest)
        add_library(gtest ALIAS GTest::gtest)
        add_library(gtest_main ALIAS GTest::gtest_main)
    endif()
endif()
include_directories(${CMAKE_SOURCE_DIR}/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR})  # TestGeometryBuilders.hpp, shared by the SDK test targets.
link_directories(${CMAKE_LIBRARY_OUTPUT_DIRECTORY}/$<$<CONFIG:Debug>:Debug>$<$<CONFIG:Release>:Release>)
link_libraries(gtest gtest_main)

# MSVC options for the project's own test targets. Placed after the gtest
# FetchContent so the fetched gtest does not inherit them (see vn_add_library).
# /bigobj is required because an optimized build emits far more sections per
# object than a debug one: tests/test_graphics/GraphicsTest.cpp is a ~650 KB
# translation unit and fails RelWithDebInfo/MinSizeRel with C1128 otherwise.
if(MSVC)
    add_compile_options(/utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus /bigobj)
endif()

add_subdirectory(test_math)
add_subdirectory(test_geom_planar)
add_subdirectory(test_geom_spatial)
add_subdirectory(test_core)
add_subdirectory(test_async)
add_subdirectory(test_cppstd)
add_subdirectory(test_imaging)
add_subdirectory(test_graphics)
add_subdirectory(test_vk)
add_subdirectory(test_robotics_core)
add_subdirectory(test_robotics_io)
add_subdirectory(test_proximity)
add_subdirectory(test_di)
add_subdirectory(test_runtime)
add_subdirectory(test_system)
add_subdirectory(test_window)
add_subdirectory(test_crypto)
add_subdirectory(test_meshio)
add_subdirectory(test_meshstudio)
add_subdirectory(test_brep)
add_subdirectory(test_brepio)
add_subdirectory(test_imageio)
add_subdirectory(test_iobase)
add_subdirectory(test_progress)
add_subdirectory(test_crash)
add_subdirectory(test_gui)
add_subdirectory(test_appfw)
add_subdirectory(test_cli)
add_subdirectory(test_asyncqt)
add_subdirectory(test_logging)

add_test(
    NAME check_translations
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_translations.py --require-lupdate)

# A product's id is one fact. vn_add_product() states it (executable name, product plugin root, VN_PRODUCT_ID) and the
# app reads it as apps::kProductId; a literal written a second time can disagree and the failure is silent - no product
# root scanned, the product's plugins absent (appfw-app-hosts.md 2.15 / N12). The build cannot catch it, so it is a gate.
add_test(
    NAME check_product_ids
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_product_ids.py)

# A public header's comment is where a host reads the contract, so a `Class::member` it names must be a member
# the SDK declares (review 41 V9: `RenderPass::setDepthView` outlived the setter). check_doc_symbols.py applies
# the same resolver to the two living guides.
add_test(
    NAME check_header_symbols
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_header_symbols.py)

# One doc block carries one `@brief`, and it opens the block (review 41 V10: the 2026-12-02 comment conversion
# duplicated the tag in 87 files and nothing compiled the tag structure).
add_test(
    NAME check_comment_blocks
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_comment_blocks.py)

# THE BACKEND CONTRACT IS FROZEN AT ITS REVISION (.ai/design/graphics-architecture.md 2.16): a backend module is
# compiled against VN_RENDER_BACKEND_ABI_VERSION, and a value type or virtual set that crosses the boundary moves the
# revision with it. The registry already refuses a module that states another revision; this gate covers the other
# direction - a host whose surface moved while the number did not - because measured 2026-11-28 the Capabilities
# struct gained a field at an unchanged revision, and a stale module would have returned the shorter struct by value.
add_test(
    NAME backend_abi
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_backend_abi.py --root ${CMAKE_SOURCE_DIR})
