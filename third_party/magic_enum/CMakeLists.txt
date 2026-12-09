# magic_enum 0.10.0 (https://github.com/Neargye/magic_enum), MIT - the licence notice travels in the header.
# Only the self-contained core header is vendored (enum_name / enum_cast / enum_values / ...); the optional
# extensions beside it upstream (flags, fuse, iostream, switch, containers) are not copied until one is needed.

add_library(magic_enum INTERFACE)
add_library(tp::magic_enum ALIAS magic_enum)

target_sources(magic_enum INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/magic_enum/magic_enum.hpp"
)

set_target_properties(magic_enum PROPERTIES FOLDER third_party)

target_include_directories(magic_enum INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)
