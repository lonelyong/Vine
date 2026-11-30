set(APP_TARGET_NAME VineCli)

find_package(Qt6 REQUIRED COMPONENTS Core)

file(GLOB_RECURSE SRC_FILE_LIST LIST_DIRECTORIES false *.cpp)
file(GLOB_RECURSE HEADER_FILE_LIST LIST_DIRECTORIES false *.hpp *.h)

add_executable(${APP_TARGET_NAME} ${SRC_FILE_LIST} ${HEADER_FILE_LIST})

if(MSVC)
    target_compile_options(${APP_TARGET_NAME} PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endif()

# A console product: WIN32_EXECUTABLE FALSE is the contract that keeps stdout/stderr attached on Windows (C6). The id is
# also the product plugin domain (plugins/vine/products/vine-cli) and the executable name (vine-cli).
vn_add_product(${APP_TARGET_NAME} CONSOLE ID vine-cli)

# vn::Appfw brings the framework (and its Qt Widgets dependency, unused here) and the managers; the CLI itself needs
# Qt Core for the QCoreApplication the console leaf creates, and the process-wide logging and crash identity.
target_link_libraries(${APP_TARGET_NAME} PRIVATE
    Qt6::Core
    vn::Appfw
    vn::Logging
    vn::Crash
    ProductIdentity)
