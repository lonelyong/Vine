#pragma once

#include <memory>

#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Enforces the window background rule: every top-level window's native surface is in its palette's
 *   `QPalette::Window` colour from first exposure, before Qt's first paint.
 *
 * @details
 * - The concept: a window mapped for the first time has no Qt pixels until its first paint is dispatched, and the
 *   window system exposes its blank surface (white on Windows) for that interval whatever the palette says. The rule
 *   makes the background a property of the window's native surface rather than a side effect of paint timing: from
 *   first exposure the window shows its widget's `QPalette::Window` colour, and Qt's first paint covers the same
 *   pixels.
 * - The owner: one instance per GUI application. `GuiApplication` constructs it right after the Qt application
 *   object, before any window exists, and destroys it before that object; the rule is application-wide because the
 *   theme palette is, and plain Qt dialogs a plugin creates expose the same surface.
 * - The platform half: on Windows the constructor installs a native event filter that answers `WM_ERASEBKGND` with
 *   that colour; other platforms install no filter and rely on their window system's map/paint behaviour. Only
 *   top-level QWidgets are filled; child HWNDs, `Qt::WA_TranslucentBackground` windows (the startup frame),
 *   `Qt::WA_NoSystemBackground` surfaces and QWindow-only surfaces keep whatever they paint.
 */
class WindowBackgroundRule final {
  public:
    /**
     * @brief Installs the platform mechanism that enforces the rule on the running Qt application.
     */
    WindowBackgroundRule();
    /**
     * @brief Removes what the constructor installed.
     */
    ~WindowBackgroundRule();
    WindowBackgroundRule(const WindowBackgroundRule&) = delete;
    WindowBackgroundRule& operator=(const WindowBackgroundRule&) = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_APPFWGUI_NS_END
