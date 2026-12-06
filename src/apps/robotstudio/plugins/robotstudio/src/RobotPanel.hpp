#pragma once

#include <QWidget>

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include "RobotDocument.hpp"
#include "RobotRenderView.hpp"

namespace robotstudio
{

/**
 * @brief Gives Qt one of this product's strings.
 *
 * @details
 * - `vn::String` is UTF-8 and Qt takes the bytes, so this is the whole conversion a panel needs.
 * - The translation itself is written at the call site as `vn::appfw::translate(u8"robotstudio", u8"...")`: that call
 *   with two literals is what `lupdate` extracts, so a wrapper around it would keep the catalogue from being built.
 *
 * @param text The string to show.
 * @return The same text as a `QString`.
 */
inline QString robotText(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief The plumbing the robot panels share: follow the current document and its view, then ask.
 *
 * @details
 * - ONE SUBSCRIPTION SHAPE (2.10): a panel hears `currentChanged`, the current document's `changed` and `poseChanged`,
 *   and the current view's `selectionChanged`. It never polls and never keeps a snapshot of what it displays.
 * - THE VIEW IS RESOLVED, NOT REMEMBERED: "the view of this document" is the central host's answer, asked again on
 *   every event, so a view built late (lazily, on the first presentation) is picked up and a closed document leaves no
 *   pointer behind.
 * - TWO HOOKS, TWO REASONS: `rebuild()` for "what the panel lists may differ" (another document, or its content
 *   changed) and `onViewStateChanged()` for "the view's state moved" (selection, pose). A structure panel rebuilds its
 *   rows only for the first, because a rebuild would collapse the rows a user opened (`P6`).
 * - A DERIVED PANEL NEVER DELETES WIDGETS FROM `onViewStateChanged()`: that hook can run inside a slider's own signal
 *   (`F7` commits a pose on release), and tearing down the emitting widget there is the one Qt trap this base exists to
 *   keep out of reach. `rebuild()` is only reached from document events.
 *
 * Like the other plugin-private classes, it is header-only: a case can include a panel and drive the same code the
 * plugin docks, without loading the plugin's shared module.
 */
class RobotPanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief Wraps one panel's native widget.
     *
     * @param native The widget this panel fills; the base takes ownership of it.
     */
    explicit RobotPanel(QWidget* native)
      : Control(native)
    {}

  public:
    /**
     * @brief Starts following a document manager's current document.
     *
     * @details
     * - The window is needed because the central host (the authority on "which view shows this document") is reachable
     *   only through its dock manager.
     * - The host must have been constructed before this call: it subscribes to `currentChanged` first, so by the time a
     *   panel hears about a new current document the view for it already exists.
     *
     * @param documents The manager to follow; borrowed, must outlive the panel.
     * @param window    The host window; borrowed, must outlive the panel.
     */
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        current_connection_ = documents.currentChanged.connect(
          [this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); });
        setDocument(documents.current());
    }

    /**
     * @brief Shows one document, or nothing.
     *
     * @details
     * - A document that is not a `RobotDocument` is "nothing" for these panels: they show a posed scene, and a foreign
     *   type has none to show.
     *
     * @param document The document to show; null for none.
     */
    void setDocument(vn::appfw::Document* document)
    {
        document_connection_.disconnect();
        pose_connection_.disconnect();
        selection_connection_.disconnect();
        view_     = nullptr; // the view belonged to the previous document; never compared against after this point
        document_ = dynamic_cast<RobotDocument*>(document);

        if (document_ != nullptr) {
            document_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { refresh(); });
            pose_connection_     = document_->poseChanged.connect([this](RobotDocument&) { onViewStateChanged(); });
        }
        refresh();
    }

  protected:
    /**
     * @brief Rebuilds what the panel shows from the current document and its view.
     *
     * @details
     * - Reached on a new document, on a content change, and once from `follow()`. It may replace its own widgets: it is
     *   never called from inside one of them.
     */
    virtual void rebuild() = 0;

    /**
     * @brief Brings the panel's reading of the view up to date after the selection or the pose moved.
     *
     * @details
     * - The default does nothing, which is right for a panel that reads the document only.
     * - An override must not replace or delete widgets: the hook can fire inside a slider's own signal.
     */
    virtual void onViewStateChanged()
    {}

  protected:
    /**
     * @brief The document this panel shows.
     *
     * @return The current robot document, or null.
     */
    [[nodiscard]] RobotDocument* document() const
    {
        return document_;
    }

    /**
     * @brief The view that shows `document()`, resolved again on every call.
     *
     * @return The view, or null when the document is not presented (no central host, another document shown, or no view
     *         registered for the type).
     */
    [[nodiscard]] RobotRenderView* view()
    {
        return resolveView();
    }

  private:
    /**
     * @brief Asks the central host for the view of the current document, and (re)subscribes when it changed.
     *
     * @return The view, or null.
     */
    RobotRenderView* resolveView()
    {
        RobotRenderView* found = nullptr;
        if (window_ != nullptr && document_ != nullptr) {
            auto* docks = window_->dockPanelManager();
            auto* host =
              docks != nullptr ? dynamic_cast<vn::appfw::gui::CentralDocumentHost*>(docks->centralWidget()) : nullptr;
            auto* view = host != nullptr ? dynamic_cast<RobotRenderView*>(host->currentView()) : nullptr;
            if (view != nullptr && &view->document() == document_) {
                found = view;
            }
        }
        if (found != view_) {
            selection_connection_.disconnect();
            view_ = found;
            if (view_ != nullptr) {
                selection_connection_ = view_->selectionChanged.connect([this](RobotRenderView&) { onViewStateChanged(); });
            }
        }
        return view_;
    }

    /**
     * @brief Resolves the view first, then lets the panel rebuild: a rebuild reads both.
     */
    void refresh()
    {
        resolveView();
        rebuild();
    }

  private:
    vn::appfw::gui::MainWindow* window_{ nullptr };
    RobotDocument*              document_{ nullptr };
    /// Compared only, never dereferenced outside the event that resolved it; nulled whenever the document changes.
    RobotRenderView* view_{ nullptr };
    vn::Connection   current_connection_;
    vn::Connection   document_connection_;
    vn::Connection   pose_connection_;
    vn::Connection   selection_connection_;
};

} // namespace robotstudio
