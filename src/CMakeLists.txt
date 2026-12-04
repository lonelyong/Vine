
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# VN_SHARED_LIBRARY_PREFIX - the FRAMEWORK's installed namespace (`vn::`) and the base name of its library files - is
# stated in cmake/VineModuleHelper.cmake, beside the helpers that read it; the includes below pull it in. Stating it
# here meant a helper included without this directory produced an alias with an empty namespace. A product's namespace
# is its package name, derived by vn_begin_product() (ADR-2026-12-04-a-package-names-its-own-targets).
include(VineLibraryHelper)
include(VinePluginHelper)

add_subdirectory(base)
# loaders (assimp) consumes the zlibstatic that base/iobase builds, so base
# must be configured before loaders for the target to exist when assimp runs
# find_package(ZLIB) (assimp's bundled zlib is disabled in loaders/meshio).
add_subdirectory(loaders)
add_subdirectory(viz)
add_subdirectory(fw)
add_subdirectory(robotics)
add_subdirectory(plugins)
# Products come last: every product root links the libraries above (the GUI product links Appfw, Di, Logging, Crash), and
# a product's own plugins are configured inside its root (src/apps/<id>/plugins/) with the id inherited from it.
add_subdirectory(apps)

file(GLOB VN_GLOBAL_HEADER_FILES LIST_DIRECTORIES false ${CMAKE_SOURCE_DIR}/include/vine/*.h)

install(FILES ${VN_GLOBAL_HEADER_FILES} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vine)
