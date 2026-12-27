# Application-support units shared by Vine's installed products: the product identity every front end shares (version,
# process name, links, credits, crash identity line), the standard boot both host leaves run, and the product-session
# close/quit question policy GUI products share. They are not framework modules: not installed, not exported, and only
# Vine's own front ends/plugins link them. Keeping them here is what makes "every front end is one product" true in
# the build as well as at run time.
find_package(Qt6 REQUIRED COMPONENTS Core Widgets)

add_library(ProductIdentity STATIC
    vine/apps/CliMeshConvert.hpp
    vine/apps/ProductIdentity.hpp
    vine/apps/ProductRun.hpp
    src/ProductIdentity.cpp
    src/ProductRun.cpp)

vn_compile_options(ProductIdentity)

set_target_properties(ProductIdentity PROPERTIES FOLDER vine/apps)

target_include_directories(ProductIdentity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The version is the project's, not a literal in a source file.
target_compile_definitions(ProductIdentity PRIVATE VN_PRODUCT_VERSION="${PROJECT_VERSION}")

# Appfw carries AppConfig/AppInfo and, through it, the text type and the Qt build the application uses.
# Crash and Logging are the process services the standard boot installs; Qt itself is used for the build facts and
# the boot-timing probe, so it stays private (no public header names a Qt type).
target_link_libraries(ProductIdentity PUBLIC vn::Appfw PRIVATE Qt6::Core vn::Crash vn::Logging)

# The product-session question shared by GUI products: unsaved close/quit prompting over the framework's close seams.
# Wording stays with each product's translation catalog; this library owns the policy, dialog and save-as flow.
add_library(ProductSession STATIC
    vine/apps/CloseQuestion.hpp
    src/CloseQuestion.cpp)

vn_compile_options(ProductSession)

set_target_properties(ProductSession PROPERTIES FOLDER vine/apps POSITION_INDEPENDENT_CODE ON)

target_include_directories(ProductSession PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(ProductSession PUBLIC vn::Appfw PRIVATE Qt6::Widgets vn::Logging)
