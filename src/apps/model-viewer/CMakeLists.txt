set(APP_TARGET_NAME ModelViewer)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

file(GLOB_RECURSE SRC_FILE_LIST LIST_DIRECTORIES false *.cpp)
file(GLOB_RECURSE HEADER_FILE_LIST LIST_DIRECTORIES false *.hpp *.h)
file(GLOB_RECURSE RC_FILE_LIST LIST_DIRECTORIES false *.rc)

qt_add_executable(${APP_TARGET_NAME} ${SRC_FILE_LIST} ${HEADER_FILE_LIST} ${RC_FILE_LIST})

if(MSVC)
    target_compile_options(${APP_TARGET_NAME} PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endif()

# The product contract - windowed subsystem, executable name, folder, install rule - is one statement
# (see VineProductHelper.cmake). The id selects plugins/vine/products/model-viewer and must match
# AppConfig::product_id in main.cpp: a mismatch leaves the product root unscanned (N12), which is silent.
vn_add_product(${APP_TARGET_NAME} GUI ID model-viewer)

target_link_libraries(${APP_TARGET_NAME} PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets
    vn::Appfw vn::Di vn::Global vn::Logging vn::Crash
    ProductIdentity)
