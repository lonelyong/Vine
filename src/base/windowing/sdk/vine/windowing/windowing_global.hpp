#pragma once

#include <vine/vn_global.hpp>

// The event values are header-only (no symbol crosses a DLL boundary), but the window contract and its factory are
// out-of-line: they live in libvnWindowing, so a consumer resolves them through these two spellings.
#ifdef VN_WINDOWING_LIB
#    define VN_WINDOWING_API VN_EXPORT
#else
#    define VN_WINDOWING_API VN_IMPORT
#endif

#define VN_WINDOWING_NS_BEGIN                                                                                                                                     \
    namespace VN_ROOT_NS                                                                                                                                       \
    {                                                                                                                                                          \
    namespace windowing                                                                                                                                        \
    {

#define VN_WINDOWING_NS_END                                                                                                                                       \
    }                                                                                                                                                          \
    }
