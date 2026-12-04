// The window the module owns: one factory, one platform half. What these cases pin is the contract a consumer reads
// (`Window.hpp`) - the result shape, the handle's tag, the lifecycle a presentation target consumes - and that the
// halves answer alike: X11 and Win32 create, the Cocoa half refuses with a sentence.
//
// A case that needs a real window skips where no display is reachable, printing the platform's own reason; the
// refusal case has no such dependency and always runs.

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/windowing/NativeWindowHandle.hpp>
#include <vine/windowing/Window.hpp>

namespace
{

using vn::String;
using vn::intrusive_ptr;
using vn::windowing::createWindow;
using vn::windowing::NativeApi;
using vn::windowing::Window;
using vn::windowing::WindowCreateResult;
using vn::windowing::WindowOptions;

/**
 * @brief One real window per case, or a skip carrying the platform's own sentence.
 *
 * @details
 * - Creating in `SetUp` keeps the skip in one place: a machine with no display reports the module's reason instead of
 *   every case failing on a null window.
 */
class WindowTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        const WindowCreateResult created = createWindow(WindowOptions{ .title = String(u8"Vine window test"), .width = 320, .height = 240 });
        if (!created.window) {
            EXPECT_FALSE(created.reason.empty()) << "a refusal must say why there is no window";
            GTEST_SKIP() << std::string(created.reason.std_str_view());
        }
        EXPECT_TRUE(created.reason.empty()) << "a result carries a window or a reason, never both";
        window = created.window;
    }

    intrusive_ptr<Window> window;
};

/**
 * @brief Pumps the window until @p done answers true, or the deadline passes.
 *
 * @details
 * - X11 answers ASYNCHRONOUSLY: the server queues the ConfigureNotify/ClientMessage, and a reparenting window manager
 *   acts after the request that caused it (measured: `XSync` returns with the event still unqueued). A case that needs
 *   the answer therefore pumps with a deadline instead of assuming it arrived by the next line.
 *
 * @param window  The window to pump.
 * @param done    What the case is waiting for.
 * @param timeout How long to wait, in milliseconds.
 * @return true when @p done answered true before the deadline.
 */
bool pumpUntil(const intrusive_ptr<Window>& window, const std::function<bool()>& done, int timeout_ms = 2000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        window->processEvents();
        if (done()) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace

TEST(WindowCreationTest, CreationRefusesANonPositiveSize)
{
    // No display is touched: the arguments are checked first, so this case pins the refusal shape on every platform.
    const WindowCreateResult refused = createWindow(WindowOptions{ .title = String(u8"no size"), .width = 0, .height = 240 });

    EXPECT_FALSE(refused.window);
    EXPECT_FALSE(refused.reason.empty()) << "a refusal answers with the sentence, not a bare null";
}

TEST_F(WindowTest, ACreatedWindowReportsTheHandleAndClientSizeItWasAskedFor)
{
    const vn::windowing::NativeWindowHandle handle = window->nativeHandle();
    ASSERT_TRUE(handle.isValid()) << "a created window has a handle whose API is known";
#if defined(_WIN32)
    EXPECT_EQ(handle.api, NativeApi::Win32);
#elif defined(__APPLE__)
    EXPECT_EQ(handle.api, NativeApi::Cocoa);
#else
    EXPECT_EQ(handle.api, NativeApi::Xlib) << "the Linux half creates the window with Xlib";
#endif

    EXPECT_EQ(window->width(), 320) << "the client area is what the caller asked for, not the outer frame";
    EXPECT_EQ(window->height(), 240);
    EXPECT_EQ(window->title(), String(u8"Vine window test"));
    EXPECT_TRUE(window->isVisible()) << "the default WindowOptions asks for a visible window";
}

TEST_F(WindowTest, ResizeReportsTheSizeThePlatformSettledOn)
{
    std::vector<std::pair<int, int>> sizes;
    [[maybe_unused]] const auto      connection = window->resized.connect([&sizes](int width, int height) { sizes.emplace_back(width, height); });

    window->resize(400, 300);
    ASSERT_TRUE(pumpUntil(window, [&sizes]() { return !sizes.empty(); }))
        << "a resize must be reported, or the presentation path never rebuilds";
    EXPECT_EQ(sizes.back(), std::make_pair(400, 300));
    EXPECT_EQ(window->width(), 400);
    EXPECT_EQ(window->height(), 300);
}

TEST_F(WindowTest, RequestCloseReportsWithoutDestroyingTheWindow)
{
    int                         requests = 0;
    [[maybe_unused]] const auto connection = window->closeRequested.connect([&requests]() { ++requests; });
    const vn::windowing::NativeWindowHandle before = window->nativeHandle();

    window->requestClose();
    ASSERT_TRUE(pumpUntil(window, [&requests]() { return requests > 0; })) << "a close request must reach the owner";

    EXPECT_EQ(requests, 1);
    EXPECT_EQ(window->nativeHandle().value, before.value) << "the owner decides; a close request destroys nothing";
    EXPECT_TRUE(window->nativeHandle().isValid());
}

TEST_F(WindowTest, TitleAndVisibilityFollowTheCalls)
{
    window->setTitle(String(u8"renamed"));
    EXPECT_EQ(window->title(), String(u8"renamed"));

    window->hide();
    EXPECT_FALSE(window->isVisible());
    window->show();
    EXPECT_TRUE(window->isVisible());
}
