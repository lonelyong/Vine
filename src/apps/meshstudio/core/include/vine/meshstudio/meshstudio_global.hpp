#pragma once

#include <vine/vn_global.hpp>

// The product library's export macro: a Windows build must mark every symbol the plugin, a front end or a suite
// imports from MeshStudioCore, and on the other platforms both branches expand to nothing.
// VN_MESHSTUDIOCORE_LIB is stated by that library's own CMake target and by nothing else.
#ifdef VN_MESHSTUDIOCORE_LIB
#    define VN_MESHSTUDIO_API VN_EXPORT
#else
#    define VN_MESHSTUDIO_API VN_IMPORT
#endif
