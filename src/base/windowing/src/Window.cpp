#include <vine/windowing/Window.hpp>

#include "WindowPlatform.hpp"

VN_WINDOWING_NS_BEGIN

Window::Window() = default;

Window::~Window() = default;

VN_OBJECT_META_IMPL(Window, Object)

void Window::processEvents(const sptr<Window>& self)
{
    // THE WINDOW OUTLIVES ITS OWN DISPATCH (`N6`, see the header): a handler may release the owner's last reference,
    // and this local is what makes the window die after the platform half returned - never between two of its events.
    const sptr<Window> keep_alive = self;
    dispatchPlatformEvents();
}

WindowCreateResult createWindow(const WindowOptions& options)
{
    // THE ARGUMENT RULE IS THE CONTRACT'S (`G1`): a non-positive client size is refused before the platform is touched,
    // so every OS answers the same sentence and a platform half owns only what it creates.
    if (options.width <= 0 || options.height <= 0) {
        return { {}, String(u8"windowing: a window needs a positive client size") };
    }
    return createPlatformWindow(options);
}

VN_WINDOWING_NS_END
