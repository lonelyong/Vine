#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <QAction>
#include <QKeySequence>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace meshstudio
{

/**
 * @brief One product shortcut: a window-level key installed for a command action.
 *
 * @details
 * - A `RibbonAction` bound through `setCommand()` is installed as a `QAction` with `Qt::WindowShortcut` on the scope
 *   widget: the command binding supplies the enabled state, refusal tooltip and dispatch. The key is not tied to
 *   `MeshRenderView::handleKey`, so it works while focus is in another panel and is inactive while the command is
 *   unavailable or user-disabled.
 * - The shortcut owns its action on the scope widget until destruction; a scope widget destroyed first is tracked
 *   weakly, so the owner may still be destroyed safely.
 *
 * @note Application (GUI) thread only.
 */
class MeshShortcut {
  public:
    MeshShortcut(const MeshShortcut&)            = delete;
    MeshShortcut& operator=(const MeshShortcut&) = delete;

    /**
     * @brief Installs @p command on @p key_sequence in the window of @p scope.
     *
     * @param scope        Control whose native widget receives the shortcut action.
     * @param command      Registered command or alias name the shortcut dispatches.
     * @param key_sequence Shortcut in `QKeySequence::fromString` syntax; an empty or unparsable sequence installs
     *                     nothing.
     */
    MeshShortcut(vn::appfw::gui::Control& scope, const vn::String& command, const vn::String& key_sequence)
    {
        auto* const widget = scope.impl<QWidget>();
        if (widget == nullptr) {
            return;
        }
        const QString sequence_text =
          QString::fromUtf8(reinterpret_cast<const char*>(key_sequence.data()), static_cast<int>(key_sequence.size()));
        const QKeySequence key = QKeySequence::fromString(sequence_text);
        if (key.isEmpty()) {
            return;
        }

        auto item = std::make_unique<vn::appfw::gui::RibbonAction>();
        item->setText(command);
        item->setCommand(command);
        QAction* const action = item->impl<QAction>();
        if (action == nullptr) {
            return;
        }
        action->setShortcut(key);
        action->setShortcutContext(Qt::WindowShortcut);
        widget->addAction(action);
        action_ = std::move(item);
        scope_  = widget;
    }

    ~MeshShortcut()
    {
        if (action_ == nullptr || scope_.isNull()) {
            return;
        }
        if (QAction* const action = action_->impl<QAction>(); action != nullptr) {
            scope_->removeAction(action);
        }
    }

  public:
    /**
     * @brief Reports whether a shortcut was parsed and installed.
     *
     * @return true when an action with a non-empty shortcut is installed on the scope widget.
     */
    bool isValid() const noexcept
    {
        return action_ != nullptr;
    }

  private:
    /// The command-bound action whose native QAction carries the shortcut; owned by this shortcut.
    std::unique_ptr<vn::appfw::gui::RibbonAction> action_;
    /// The widget the action was added to; cleared if that widget is destroyed first.
    QPointer<QWidget> scope_;
};

/**
 * @brief Installs the view-state command shortcuts on @p window and returns their owners.
 *
 * @details
 * - `F` frames the selection (`frame_selection`), `H` hides selected nodes (`hide_selected`), `Shift+H` hides
 *   unselected nodes (`hide_unselected`), `Alt+H` shows all hidden nodes (`show_all`) and `B` toggles the box
 *   selection tool (`box_select`). A command the product policy withholds gets no shortcut.
 * - The view's own tool handler no longer interprets these keys, so a disabled or withheld command cannot run through
 *   a viewport fallback; the view keeps only its direct chords (`Ctrl+A`, `Ctrl+I`, `Escape`, `1`/`2`).
 *
 * @param window Host main window; borrowed, and must outlive the returned owners.
 * @param policy Product command policy; a withheld command gets no shortcut.
 * @return Owners of the installed shortcuts; clearing the vector removes them from the window.
 */
inline std::vector<std::unique_ptr<MeshShortcut>> installMeshStudioShortcuts(vn::appfw::gui::MainWindow& window,
                                                                              const vn::appfw::CommandPolicy& policy)
{
    std::vector<std::unique_ptr<MeshShortcut>> shortcuts;
    const auto add = [&](const char8_t* command, const char8_t* key) {
        if (!policy.isShown(vn::String(command))) {
            return;
        }
        shortcuts.push_back(std::make_unique<MeshShortcut>(window, vn::String(command), vn::String(key)));
    };
    add(u8"frame_selection", u8"F");
    add(u8"box_select", u8"B");
    add(u8"hide_selected", u8"H");
    add(u8"hide_unselected", u8"Shift+H");
    add(u8"show_all", u8"Alt+H");
    return shortcuts;
}

} // namespace meshstudio
