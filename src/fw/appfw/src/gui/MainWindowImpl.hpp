#pragma once

#include <QShowEvent>
#include <SARibbon.h>

#include <vine/Signal.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The native main window: the SARibbon window the MainWindow wrapper owns.
 *
 * @details
 * - It carries the Qt-side behaviour MainWindow does not model: the one-shot startup placement and the connection that
 *   follows the application theme.
 */
class MainWindowImpl : public SARibbonMainWindow {
  public:
    /**
     * @brief Creates the window and connects it to the application's theme changes.
     *
     * @param parent Qt parent, or nullptr for none.
     */
    explicit MainWindowImpl(QWidget* parent = nullptr);
    ~MainWindowImpl() override;

  public:
    /**
     * @brief Applies the application's current theme to this window.
     */
    void applyAppTheme();

  private:
    /// Guards the one-shot default startup placement (open on the primary screen) applied when the window is first
    /// shown.
    bool startup_placed_ = false;

    /// Connection to the application theme; cancelling it is the handle's job.
    Connection theme_handler_{};
};

VN_APPFWGUI_NS_END
