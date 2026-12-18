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

# The test tree's own extra: a big translation unit (GraphicsTest.cpp is ~650 KB) overflows MSVC's object section table
# in an optimized build and needs /bigobj. Everything else MSVC needs is the shared policy below - it used to be
# restated here, which is the copy vn_directory_compile_options() exists to remove.
if(MSVC)
    add_compile_options(/bigobj)
endif()

# The options every target built from this repository's own sources gets, including the enum-switch warning the SDK's
# closed-set mappings are enforced by (see vn_compile_options). One scope out, because this directory's targets are
# added with plain add_library / add_executable (review 42 F1).
vn_directory_compile_options()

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
add_subdirectory(test_robotstudio)
add_subdirectory(test_proximity)
add_subdirectory(test_di)
add_subdirectory(test_runtime)
add_subdirectory(test_system)
add_subdirectory(test_windowing)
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
add_subdirectory(test_gui_background)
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

# THE REMAINING STATIC GATES RUN WITH CTEST (review 42 F10). Each rule below is named by a design page or a header as
# the enforcement point of a contract, and a gate nobody runs is worse than no gate: before this block they were
# mentioned only in comments, so a green `ctest` said nothing about the seam, the module layering, the export boundary
# or the docs. Every script resolves the repository root from its own path, so the build directory it runs in does not
# matter.
add_test(NAME check_include_hygiene
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_include_hygiene.py)
add_test(NAME check_geom_layering
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_geom_layering.py)
add_test(NAME check_api_style
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_api_style.py)
add_test(NAME check_public_docs
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_public_docs.py)
add_test(NAME check_export_annotations
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_export_annotations.py)
add_test(NAME check_diagnostic_formats
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_diagnostic_formats.py)
add_test(NAME check_doc_symbols
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_doc_symbols.py)
# A command icon is one palette across the whole tree (appfw-ribbon.md 2.9): the same six root attributes on every
# `res/icons/*.svg`, no `<g>` wrapper. Two product icons came out blue with nothing failing (measured 2026-12-05).
add_test(NAME check_icons
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_icons.py)
add_test(NAME check_ai_docs
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_ai_docs.py --strict)
add_test(NAME check_design_docs
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_design_docs.py)
add_test(NAME check_cross_refs
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_cross_refs.py)

# A DEVICE LIMIT IS READ ONCE (`vk-backend.md` 2.27): every `properties.limits.*` the plugin consumes is read in
# `Device::initialize` and nowhere else, so "the backend never compares against a limit it forgot to read" is a
# property. Measured 2026-12-03 (review 42 F2): `maxSamplerLodBias` and `maxSamplerAllocationCount` were consumed and
# never read, which the design point's own census sentence said could not happen.
add_test(NAME check_vk_limits
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_vk_limits.py)

# A LEASE'S PLACEMENT IS THE PROMISE (`Lease.hpp`, `graphics-threading.md` 2.22): `announceAlive` on a constructor's
# last line and `announceDead()` as a destructor body's first statement are what make "is it still there" answerable
# and "gone" observable before the object's members go away. Nothing compiles that placement, and a misplacement is
# visible only from another thread holding a lease - measured 2026-12-10, `~RenderEngine` announced after its teardown
# under a comment that claimed the opposite.
add_test(NAME check_lease_announcement
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_lease_announcement.py)
