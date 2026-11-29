# The product identity every installed front end shares (version, process name, links, credits, crash identity line).
# It is an application-support unit, not a framework module: not installed, not exported, and only the two products link
# it. Keeping it here is what makes "both front ends are one product" true in the build as well as at run time.
add_library(ProductIdentity STATIC
    vine/apps/ProductIdentity.hpp
    src/ProductIdentity.cpp)

if(MSVC)
    target_compile_options(ProductIdentity PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endif()

set_target_properties(ProductIdentity PROPERTIES FOLDER vine/apps)

target_include_directories(ProductIdentity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The version is the project's, not a literal in a source file.
target_compile_definitions(ProductIdentity PRIVATE VN_PRODUCT_VERSION="${PROJECT_VERSION}")

# Appfw carries AppConfig/AppInfo and, through it, the text type and the Qt build the application uses.
target_link_libraries(ProductIdentity PUBLIC vn::Appfw)
