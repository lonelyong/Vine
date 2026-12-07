#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QWidget>

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Device.hpp>

#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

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
inline QString productText(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief The command-argument spelling of a Qt string.
 *
 * @details
 * - A form holds what the user typed as a `QString` and a command takes a `vn::String`; this is the ONE conversion
 *   between them, so two forms cannot encode the same text differently (`G6`).
 *
 * @param text The text a field holds.
 * @return The same text, as the UTF-8 string a command argument carries.
 */
inline vn::String commandText(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return vn::String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief The kind column of one joint: its motion type, not its name.
 *
 * @details
 * - One spelling for every surface that names a joint kind (the structure tree, the link info panel): two copies of
 *   this mapping would answer the same question differently the moment a frame type is added (`G1`).
 *
 * @param joint The joint to name.
 * @return The translated joint type.
 */
inline QString jointKindText(const vn::robotics::kinematics::Frame& joint)
{
    switch (joint.frameType()) {
        case vn::robotics::kinematics::FrameType::RevoluteJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · revolute"));
        case vn::robotics::kinematics::FrameType::PrismaticJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · prismatic"));
        case vn::robotics::kinematics::FrameType::PlanarJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · planar"));
        case vn::robotics::kinematics::FrameType::Fixed:
        default:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · fixed"));
    }
}

/**
 * @brief The plumbing the product's panels share: follow the current document and its view, then ask.
 *
 * @details
 * - THE NAME STATES ITS ROLE BECAUSE IT HAS NO SUBJECT: an abstract base cannot be named after what it shows - each
 *   derived panel is (`SceneObjectTreePanel`, `SceneObjectInfoPanel`, `TeachingPanel`, ...); "Base" is the one fact
 *   that is true of the class itself (`G4`, `G12`).
 * - ONE SUBSCRIPTION SHAPE (2.10): a panel hears `currentChanged`, the current document's `changed` and `poseChanged`,
 *   and the current view's `selectionChanged`. It never polls and never keeps a snapshot of what it displays.
 * - THE VIEW IS RESOLVED, NOT REMEMBERED: "the view of this document" is the window's document host's answer
 *   (`findView(document)`), asked again on every event, so a view built late (lazily, on the first presentation) is
 *   picked up and a closed document leaves no pointer behind. The host is reached through the window that owns it
 *   (`MainWindow::centralDocumentHost()`), never by walking the docking layout here.
 * - TWO HOOKS, TWO REASONS: `rebuild()` for "what the panel lists may differ" (another document, or its content
 *   changed) and `onViewStateChanged()` for "the view's state moved" (selection, pose). A structure panel rebuilds its
 *   rows only for the first, because a rebuild would collapse the rows a user opened (`P6`).
 * - A DERIVED PANEL NEVER DELETES WIDGETS FROM `onViewStateChanged()`: that hook can run inside a slider's own signal,
 *   and tearing down the emitting widget there is the one Qt trap this base exists to keep out of reach. `rebuild()`
 *   IS REACHED FROM A SLIDER'S SIGNAL TOO: a scene's joint write commits content (2.7), so the document announces
 *   `changed` from inside `sliderReleased`. A panel that can be triggered that way keeps its rows and rewrites their
 *   values while its subject is unchanged, which is the rule `F7` states.
 *
 * Like the other plugin-private classes, it is header-only: a case can include a panel and drive the same code the
 * plugin docks, without loading the plugin's shared module.
 */
class PanelBase : public vn::appfw::gui::Control {
  public:
    /**
     * @brief Wraps one panel's native widget.
     *
     * @param native The widget this panel fills; the base takes ownership of it.
     */
    explicit PanelBase(QWidget* native)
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
     * - A document that is not a `RoboticsDocument` is "nothing" for these panels: they show a posed scene, and a foreign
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
        document_ = dynamic_cast<RoboticsDocument*>(document);

        if (document_ != nullptr) {
            document_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { refresh(); });
            pose_connection_     = document_->poseChanged.connect([this](RoboticsDocument&) { onViewStateChanged(); });
        }
        refresh();
    }

  protected:
    /**
     * @brief Rebuilds what the panel shows from the current document and its view.
     *
     * @details
     * - Reached on a new document, on a content change, and once from `follow()`. It may replace its own widgets, but
     *   it CAN run inside a widget's signal: a scene's joint write commits content from inside a slider's release, so
     *   a panel in that position keeps the rows whose subject is unchanged and only rewrites their values.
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
    [[nodiscard]] RoboticsDocument* document() const
    {
        return document_;
    }

    /**
     * @brief The view that shows `document()`, resolved again on every call.
     *
     * @return The view, or null when the document is not presented (no central host, another document shown, or no view
     *         registered for the type).
     */
    [[nodiscard]] SceneRenderView* view()
    {
        return resolveView();
    }

    /**
     * @brief The device whose definition the builder's surfaces show.
     *
     * @details
     * - A device document always answers its own device, whether or not anything is selected: it IS one definition.
     * - A scene document answers the selected object when that object is a device, so the chain surfaces follow the
     *   picture's selection and show nothing while a part (or nothing) is picked.
     *
     * @return The device, or null when the document has none to show.
     */
    [[nodiscard]] const vn::robotics::workcell::Device* builderDevice()
    {
        if (document_ == nullptr) {
            return nullptr;
        }
        if (const vn::raw_ptr<const vn::robotics::workcell::Device> definition = document_->definitionDevice();
            definition != nullptr) {
            return definition;
        }
        const SceneRenderView* found = resolveView();
        return found != nullptr ? dynamic_cast<const vn::robotics::workcell::Device*>(found->selectedObject()) : nullptr;
    }

    /**
     * @brief Runs one edit command synchronously with the values a panel's fields carry.
     *
     * @details
     * - A builder panel states a definition edit; it never mutates the model itself (`C8`). The values travel as the
     *   command's arguments, so the command layer remains the ONE write path a script and a click share, and the
     *   panel's fields are only an input surface (`G1`, `G6`).
     * - The call is synchronous because the panel has to put its fields back when the edit is refused, and a rename
     *   whose field keeps a rejected spelling would advertise a name the definition does not have.
     * - A refusal is reported through the application's user I/O, exactly like a detached command; the caller only
     *   needs to know whether to refresh.
     *
     * @param command   Registered command name.
     * @param arguments The values the panel's fields state.
     * @return true when the edit was applied or stated no change; false when it was refused.
     */
    [[nodiscard]] bool runEdit(const vn::String& command, const vn::appfw::CommandArguments& arguments)
    {
        auto* app = vn::appfw::Application::current();
        auto* commands = app != nullptr ? app->commandManager() : nullptr;
        if (commands == nullptr) {
            return false;
        }
        const vn::appfw::CommandResult result =
          commands->executeCommandAndWait(command, arguments, vn::appfw::gui::resolveCommandTarget(window_));
        if (!result.succeeded() && app != nullptr) {
            if (vn::appfw::UserIO* io = app->userIO(); io != nullptr) {
                io->putString(result.message());
            }
        }
        return result.succeeded();
    }

    /**
     * @brief Opens the declared parameter form of a command (the GUI's interactive entry).
     *
     * @param command Registered command name.
     */
    void runCommandFromUi(const vn::String& command)
    {
        vn::appfw::gui::executeCommandFromUi(command);
    }

    /**
     * @brief The link of @p device the builder's surfaces name.
     *
     * @details
     * - A picked link is the answer; a picked DEVICE (no link) names its base link, which is what the info panel shows
     *   and what a builder's list marks. A device document with no selection still names its base link, because its
     *   definition is the document; a scene with another object picked names nothing.
     *
     * @param device The device the answer is about.
     * @return The index into `Device::links()`, or `kNoLink`.
     */
    [[nodiscard]] std::uint32_t builderLink(const vn::robotics::workcell::Device& device)
    {
        const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
        const std::uint32_t none = links.empty() ? kNoLink : 0u;

        const SceneRenderView* found = resolveView();
        if (found != nullptr && found->selectedObject() != nullptr) {
            if (found->selectedObject() != &device) {
                return kNoLink;
            }
            return found->selectedLink() != kNoLink ? found->selectedLink() : none;
        }
        return document_ != nullptr && document_->definitionDevice() == &device ? none : kNoLink;
    }

  private:
    /**
     * @brief Asks the central host for the view of the current document, and (re)subscribes when it changed.
     *
     * @return The view, or null.
     */
    SceneRenderView* resolveView()
    {
        SceneRenderView* found = nullptr;
        if (window_ != nullptr && document_ != nullptr) {
            // The window owns the host; the host answers "the view that shows THIS document". The command target is
            // not asked here: it names the view on screen NOW, which is a different question once a document floats.
            auto* host = window_->centralDocumentHost();
            found      = host != nullptr ? dynamic_cast<SceneRenderView*>(host->findView(*document_)) : nullptr;
        }
        if (found != view_) {
            selection_connection_.disconnect();
            view_ = found;
            if (view_ != nullptr) {
                selection_connection_ = view_->selectionChanged.connect([this](SceneRenderView&) { onViewStateChanged(); });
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
    RoboticsDocument*              document_{ nullptr };
    /// Compared only, never dereferenced outside the event that resolved it; nulled whenever the document changes.
    SceneRenderView* view_{ nullptr };
    vn::Connection   current_connection_;
    vn::Connection   document_connection_;
    vn::Connection   pose_connection_;
    vn::Connection   selection_connection_;
};

} // namespace robotstudio
