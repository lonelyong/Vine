#pragma once

#include <DockingPaneContainer.h>

#include <vine/appfw/gui/DockPanel.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Answers one pane's close request: the hook `DockingPaneContainer` installs on the pane.
 *
 * @details
 * - WHY THIS LIVES HERE. The pane type belongs to the docking library, whose headers are not installed with this SDK;
 *   a public header that named it would hand every consumer a name it cannot complete. `DockPanel.hpp` therefore
 *   declares the nested types and this file, which is private to the implementation, defines them.
 * - A pane with no panel behind it (a `userData` nobody set) is the library's to close.
 *
 * @param container Pane whose request arrived.
 * @return true when the library may close the pane itself; false when the panel owns the decision.
 */
struct DockPanel::CloseRequest
{
    static bool answer(DockingPaneContainer* container);
};

/**
 * @brief Takes the close request off a pane for the duration of one framework command, and puts it back.
 *
 * @details
 * - The library asks the hook on two paths: the title button, and a tab group taking one of its members out. A
 *   framework command drives the second one (`collapse()`, and `floatPane()` on a tab child), so without this the panel
 *   would run `onClosing()` - a product's save prompt - for a command that was never a close request.
 * - Muting the hook is the RULE, not a flag on one known re-entry: it covers every path the library takes now and
 *   later, and a missing hook reads as "allowed", which is what a command that has already decided needs.
 * - The hook is put back when the guard leaves scope, so a command that fails part-way leaves the pane answering its
 *   own close button again.
 */
struct DockPanel::MutedCloseRequest
{
    explicit MutedCloseRequest(DockingPaneContainer* pane)
      : pane_(pane)
    {
        pane_->setCloseCallback(nullptr);
    }

    ~MutedCloseRequest() { pane_->setCloseCallback(&CloseRequest::answer); }

    MutedCloseRequest(const MutedCloseRequest&)            = delete;
    MutedCloseRequest& operator=(const MutedCloseRequest&) = delete;

  private:
    DockingPaneContainer* pane_;
};

VN_APPFWGUI_NS_END
