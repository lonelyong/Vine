set(APP_TARGET_NAME BrepStudioCli)

find_package(Qt6 REQUIRED COMPONENTS Core)

file(GLOB_RECURSE SRC_FILE_LIST LIST_DIRECTORIES false *.cpp)
file(GLOB_RECURSE HEADER_FILE_LIST LIST_DIRECTORIES false *.hpp *.h)

add_executable(${APP_TARGET_NAME} ${SRC_FILE_LIST} ${HEADER_FILE_LIST})

vn_compile_options(${APP_TARGET_NAME})

# A console product: WIN32_EXECUTABLE FALSE is the contract that keeps stdout/stderr attached on Windows.
# The product root one directory up states the id (vn_begin_product(brepstudio)), so being the same product
# as the GUI front end costs no id here; NAME is what keeps this front end's own file name (brepstudio-cli)
# apart from it. Both front ends scan plugins/vine/brepstudio, so one product plugin install serves both.
vn_add_product(${APP_TARGET_NAME} CONSOLE NAME brepstudio-cli)

# vn::Appfw brings the framework (and its Qt Widgets dependency, unused here) and the managers; the CLI itself
# needs Qt Core for the QCoreApplication the console leaf creates, and the process-wide logging and crash
# identity. ProductIdentity carries the shared product facts every front end reads.
target_link_libraries(${APP_TARGET_NAME} PRIVATE
    brepstudio::Kit
    Qt6::Core
    vn::Appfw
    vn::Logging
    vn::Crash
    ProductIdentity)
