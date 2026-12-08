
add_library(exprtk INTERFACE)
add_library(tp::exprtk ALIAS exprtk)

target_sources(exprtk INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/exprtk.hpp"
)

set_target_properties(exprtk PROPERTIES FOLDER third_party)

target_include_directories(exprtk INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>"
)
