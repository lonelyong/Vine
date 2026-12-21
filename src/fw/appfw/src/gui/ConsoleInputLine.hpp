#pragma once

#include <functional>

#include <QLineEdit>

#include <vine/appfw/appfw_global.hpp>

class QEvent;
class QKeyEvent;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The console's single-line input: routes keys to the panel and keeps Tab from moving focus.
 *
 * @details
 * - QWidget::event() answers Tab with focusNextPrevChild() before keyPressEvent() runs, so the Tab case is decided in
 *   event(). In a console line Tab is completion and must never move the focus, so it is consumed here even when no
 *   candidate exists.
 * - Each callback is optional: one that is empty leaves the key to QLineEdit's own handling.
 */
class ConsoleInputLine final : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;

    /// Invoked when Escape is pressed; empty leaves the key to QLineEdit.
    std::function<void()> on_escape;
    /// Invoked when Up is pressed (history recall or popup navigation); empty leaves the key to QLineEdit.
    std::function<void()> on_history_up;
    /// Invoked when Down is pressed (history recall or popup navigation); empty leaves the key to QLineEdit.
    std::function<void()> on_history_down;
    /// Invoked when Tab is pressed (completion).
    std::function<void()> on_tab;
    /// Invoked on the platform's open shortcut while a read offers a picker; cleared together with the button.
    std::function<void()> on_browse;

  protected:
    /**
     * @brief Routes a plain Tab to completion before QWidget::event() turns it into focus traversal.
     *
     * @details
     * - Shift+Tab (Key_Backtab) and Control/Alt/Meta combinations keep their platform meaning.
     *
     * @param e Event to inspect.
     * @return true when the event was handled here.
     */
    bool event(QEvent* e) override;

    /**
     * @brief Routes Escape, Up, Down and the open shortcut to their callbacks.
     *
     * @param e Key event to inspect.
     */
    void keyPressEvent(QKeyEvent* e) override;
};

VN_APPFWGUI_NS_END
