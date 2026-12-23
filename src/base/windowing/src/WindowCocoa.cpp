// The macOS half of `createWindow()`: a placeholder that compiles and refuses with a sentence.
//
// A platform this build does not serve must not fail to link or to start: the event vocabulary is useful without a
// window, and a test host that renders off-screen never calls this. The backend's window-system services refuse the
// same way on Apple (`WindowSystem::createSurface` answers a sentence and `instanceExtensions()` answers none), so the two
// halves of the framework tell one story (`window-creation` proposal, ADR-2026-12-04).

#include <vine/windowing/Window.hpp>

#include "WindowPlatform.hpp"

VN_WINDOWING_NS_BEGIN

WindowCreateResult createPlatformWindow(const WindowOptions& options)
{
    (void)options;
    return { {}, String(u8"windowing: no native window is served on this platform yet (X11 and Win32 are implemented)") };
}

VN_WINDOWING_NS_END
