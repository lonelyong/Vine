#pragma once

#include <vine/windowing/Window.hpp>

VN_WINDOWING_NS_BEGIN

/**
 * @brief Creates the native window this OS serves: the platform half's share of `createWindow()`.
 *
 * @details
 * - CALLED ONLY BY `createWindow()` (Window.cpp), which has already validated the options: a half states what it
 *   created or why it could not, and owns nothing about argument shapes (`windowing-design.md` 2.5).
 * - One definition per OS lives beside this header (`WindowX11.cpp`, `WindowWin32.cpp`, `WindowCocoa.cpp`), selected by
 *   CMake. The declaration is INTERNAL - it is not part of the module's SDK.
 *
 * @param options The validated creation input.
 * @return The window this platform created, or a null window with the platform's sentence.
 */
[[nodiscard]] WindowCreateResult createPlatformWindow(const WindowOptions& options);

VN_WINDOWING_NS_END
