#pragma once

#include <functional>
#include <utility>

#include <vine/Signal.hpp>

#include "Control.hpp"
#include "Gui.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The answer to one window close request: allowed, refused with a sentence, or cancelled by the user.
 *
 * @details
 * - THREE ANSWERS, NOT TWO: the close may happen; it may be REFUSED with something to tell the user; or the user may
 *   have said "do not close" in the product's own question, which needs no sentence - the person who answered it
 *   knows why nothing happened (`appfw-close-and-quit.md` `F2`, `F8`, the same rule for a document's close).
 * - A `String` could say only the first two, which is why the type grew when the gate gained its first consumer
 *   rather than a product inventing a sentence for a cancel (`4.3`).
 */
struct VN_APPFW_API CloseAnswer {
    /// True when the window may close.
    bool allowed = true;
    /// What to tell the user when it may not; empty when there is nothing to say (the user cancelled).
    String reason;

    /**
     * @brief Allows the close.
     *
     * @return The answer that lets the window close.
     */
    static CloseAnswer allow()
    {
        return {};
    }

    /**
     * @brief Refuses the close and states why.
     *
     * @param reason What to tell the user; presented through `UserIO`.
     * @return The answer that keeps the window open.
     */
    static CloseAnswer refuse(String reason)
    {
        return { false, std::move(reason) };
    }

    /**
     * @brief Records that the user answered "do not close".
     *
     * @return The answer that keeps the window open and presents nothing.
     */
    static CloseAnswer cancel()
    {
        return { false, String{} };
    }
};

/**
 * @brief Top-level window base class: wraps a native QWidget (top-level
 * window/dialog) and provides window-level capabilities.
 *
 * Inherits Control (enabled/visible/tooltip/size and other common control
 * properties) and adds window semantics: title (windowTitle), show/close
 * (show/close), modality (modal), size (resize). exec() applies only to
 * windows whose native widget is a QDialog (modal run). Derived by window
 * classes such as ConfigWindow and MainWindow; derived classes build their
 * content into impl<QWidget>().
 */
class VN_APPFW_API Window : public Control {
    VN_OBJECT_META_DECL

  public:
    explicit Window(QWidget* native, bool owns = true);
    ~Window() override;

  public:
    /**
     * @brief Window title.
     */
    void   setWindowTitle(const String& t);
    String windowTitle() const;
    /**
     * @brief Window modality (setWindowModality).
     */
    void setModal(bool on);
    /**
     * @brief Whether the window is modal (windowModality).
     */
    bool modal() const;
    /**
     * @brief Shows the window (non-modal).
     */
    void show();
    /**
     * @brief Closes the window.
     *
     * The close gate installed by setCloseGate() is asked first; a refusal leaves the window open.
     */
    void close();

    /**
     * @brief The rule asked when this window is about to close.
     *
     * @details
     * - It is asked for EVERY close request - the operating system's decoration, a programmatic close() - so one rule
     *   answers all of them, like DocumentManager's close gate answers every document close.
     * - A window is where a product asks before the PROCESS ends: the last window closing is what quits the
     *   application, so a product that must not lose unsaved state asks here, acts on the answer and answers the
     *   gate. The framework never asks on its own, and it presents a reason but never invents one.
     * - Asked on the application thread, once per close request; it may show a modal (a click is not a frame). It must
     *   not close the window itself and must be cheap enough for a user's click.
     */
    using CloseGate = std::function<CloseAnswer()>;

    /**
     * @brief Installs the rule asked when this window is about to close.
     *
     * @details
     * - An empty function removes the gate: the window then closes as it always did.
     * - Every close request asks it, including close() called by the product itself.
     *
     * @param gate Rule to consult; may be empty.
     */
    void setCloseGate(CloseGate gate);
    /**
     * @brief Runs modally (blocks until closed), returns the dialog result code.
     */
    int exec();
    /**
     * @brief Sets the window size (in pixels).
     */
    void resize(int w, int h);

  public:
    /**
     * @brief Window state (minimized/maximized/normal).
     */
    void        setWindowState(WindowState state);
    WindowState windowState() const;
    /**
     * @brief Initial window position (currently only recorded; applied on show as needed).
     */
    void            setStartupPosition(StartupPosition position);
    StartupPosition startupPosition() const;
    /**
     * @brief Activates the window (brings it to the foreground).
     */
    void activate();
    /**
     * @brief Whether the window is active.
     */
    bool isActive() const;

    /**
     * @brief Returns whether the window has painted at least once.
     *
     * A window that is up is not a window that has painted: painting it waits for the window system's "it is visible
     * now" notice, which arrives through the event queue, so nothing of the window is on screen - black under X11,
     * transparent for a translucent frame - until that notice has been dispatched. The boot is where this matters: its
     * first phase shows the startup frame and then suspends on this change (see GuiApplication::startupStart()), which
     * is what lets the loop dispatch the notice that makes the window real.
     *
     * The paint of the window itself and the paint of anything inside it both count: which of them comes first is the
     * layout's business, and a window whose area is covered by opaque children paints none of it itself.
     *
     * @return true once the window has painted, false while it has not.
     */
    bool hasPainted() const noexcept;

  public:
    /**
     * @brief Emitted when the window has painted for the first time.
     *
     * The change that goes with hasPainted(), for code that has to wait for a window it has just shown: the paint
     * arrives as an event, so waiting for it is a subscription rather than a poll (see
     * GuiApplication::startupStart(), which awaits it for the startup frame). Emitted once, from the paint event that
     * produced the first paint.
     */
    vn::Signal<> first_paint;

  protected:
    // Derived classes pass their own data block, deriving from WindowData (see the private
    // WindowData.hpp), so the data hierarchy mirrors the widget hierarchy.
    Window(UIElementData* data, QWidget* native, bool owns = true);
};

VN_APPFWGUI_NS_END
