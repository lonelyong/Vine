vn_add_library(WINDOW_TARGET_NAME Window)

# Header-only vocabulary: there is no source file, so vn_add_library() makes vn::Window an INTERFACE target. The
# values include vine/vn_global.hpp only, so the single dependency is Global; INTERFACE states that, and becomes
# PUBLIC if a source ever lands here (backlog W2).
target_link_libraries(${WINDOW_TARGET_NAME} INTERFACE vn::Global)
