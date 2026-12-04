#pragma once

#include <vine/vn_global.hpp>

// No export macro: this module is a header-only vocabulary (input values), so no symbol of it crosses a
// DLL boundary - every consumer compiles the same inline definitions from these headers.

#define VN_WINDOW_NS_BEGIN                                                                                                                                     \
    namespace VN_ROOT_NS                                                                                                                                       \
    {                                                                                                                                                          \
    namespace window                                                                                                                                           \
    {

#define VN_WINDOW_NS_END                                                                                                                                       \
    }                                                                                                                                                          \
    }
