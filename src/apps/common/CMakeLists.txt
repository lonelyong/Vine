# The product identity every installed front end shares (version, process name, links, credits, crash identity line),
# and the standard boot both host leaves run. It is an application-support unit, not a framework module: not installed,
# not exported, and only the front ends link it. Keeping it here is what makes "every front end is one product" true in
# the build as well as at run time.
find_package(Qt6 REQUIRED COMPONENTS Core)

add_library(ProductIdentity STATIC
    vine/apps/ProductIdentity.hpp
    vine/apps/ProductRun.hpp
    src/ProductIdentity.cpp
    src/ProductRun.cpp)

if(MSVC)
    target_compile_options(ProductIdentity PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endif()

set_target_properties(ProductIdentity PROPERTIES FOLDER vine/apps)

target_include_directories(ProductIdentity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The version is the project's, not a literal in a source file.
target_compile_definitions(ProductIdentity PRIVATE VN_PRODUCT_VERSION="${PROJECT_VERSION}")

# Appfw carries AppConfig/AppInfo and, through it, the text type and the Qt build the application uses.
# Crash and Logging are the process services the standard boot installs; Qt itself is used for the build facts and
# the boot-timing probe, so it stays private (no public header names a Qt type).
target_link_libraries(ProductIdentity PUBLIC vn::Appfw PRIVATE Qt6::Core vn::Crash vn::Logging)
