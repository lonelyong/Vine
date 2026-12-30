find_package(Qt6 REQUIRED COMPONENTS Core Gui Svg)

add_executable(vnicon main.cpp)
set_target_properties(vnicon PROPERTIES FOLDER tools)
target_link_libraries(vnicon PRIVATE Qt6::Core Qt6::Gui Qt6::Svg)

vn_compile_options(vnicon)
