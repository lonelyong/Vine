vn_add_library(WINDOWING_TARGET_NAME Windowing)

# The event values are header-only; the window contract and its factory are out-of-line, so the module is a library now
# and a consumer links it. Core supplies Object / RefCounted / Signal. NO platform library is linked: the X11 half
# resolves libX11 with dlopen, so this module builds without X11 development files and loads without a display
# (windowing-design.md C5, N1).
target_link_libraries(${WINDOWING_TARGET_NAME} PUBLIC vn::Global vn::Core)

# ONE PLATFORM FILE PER OS, chosen here - the shape src/base/crash already uses for CrashWindowWin / CrashWindowX11.
# vn_add_library() compiles every source under src/, so the other halves are marked HEADER_FILE_ONLY: still visible in
# the IDE, out of this build.
if(WIN32)
    set_source_files_properties(src/WindowX11.cpp src/WindowCocoa.cpp PROPERTIES HEADER_FILE_ONLY TRUE)
elseif(APPLE)
    set_source_files_properties(src/WindowX11.cpp src/WindowWin32.cpp PROPERTIES HEADER_FILE_ONLY TRUE)
else()
    set_source_files_properties(src/WindowWin32.cpp src/WindowCocoa.cpp PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
