#pragma once

#include "windowing_global.hpp"

#include <vine/Ptr.hpp>
#include <vine/Object.hpp>
#include <vine/Signal.hpp>
#include <vine/String.hpp>

#include "NativeWindowHandle.hpp"

VN_WINDOWING_NS_BEGIN

/**
 * @brief What a window is created with.
 *
 * @details
 * - The size is the CLIENT area in pixels, which is what a swapchain is built from, not the outer frame.
 * - A description is a value: no method, and no back-pointer to the window it creates.
 *
 * @note `visible == false` creates the window unmapped; `Window::show()` maps it later.
 * @note A default-constructed `WindowOptions` names no valid client size (0x0) and is refused by `createWindow()`:
 *       a caller states `width` / `height`, because a window has no size a framework could invent.
 */
struct WindowOptions {
    String title;           ///< Window title, UTF-8.
    int    width{ 0 };      ///< Client width in pixels; must be positive.
    int    height{ 0 };     ///< Client height in pixels; must be positive.
    bool   visible{ true }; ///< Whether the window is mapped once it exists.
};

/**
 * @brief A native window the module owns, behind a platform-neutral contract.
 *
 * @details
 * - WHY THIS TYPE EXISTS (`windowing-design.md` 2.5). The module owns the concept, and the implementation is one file
 *   per OS compiled into it. A host without a window of its own - a tool, a headless-ish test host, a second render
 *   backend - gets one from `createWindow()` instead of from a render backend.
 * - WHO OWNS IT. The caller holds an `sptr`. The window outlives every device that presents into it, so the
 *   destroy order is surfaces -> devices -> window; a host that destroys it first sees surface creation fail rather
 *   than a crash.
 * - WHEN EVENTS ARRIVE. The module never starts a thread and never polls on its own: `processEvents()` dispatches
 *   what the platform queued, on the thread that owns the window. A host with an event loop calls it per iteration;
 *   on Win32 a host's own `GetMessage` loop already dispatches this window's messages, so the call is optional there.
 * - WHO MAY RELEASE THE WINDOW. A signal handler runs inside `processEvents()`, which takes the caller's handle to
 *   the window and keeps it alive until it returns: a handler MAY drop the owner's last `sptr` (the natural answer to
 *   `closeRequested`), and the window is destroyed as the pump returns - never in the middle of its own dispatch.
 * - WHAT IT DOES NOT DO. No decoration policy, no placement, no input translation yet: the first round reports the
 *   lifecycle a presentation target consumes (size, position, close request). Input mapping waits for a consumer
 *   (backlog `W3`).
 *
 * @warning Not thread-safe: create, use, pump and destroy on one thread. The X11 half owns a display connection and
 *          the Win32 half a message queue, and both belong to the calling thread.
 */
class VN_WINDOWING_API Window : public Object {
    VN_OBJECT_META_DECL;

  public:
    /** @brief Creates the contract's state; the platform half creates the native window. */
    Window();

    /** @brief Releases the contract; the platform half has already released the native window. */
    ~Window() override;

  public:
    /**
     * @brief Gets the native handle and the API that may interpret it.
     *
     * @return The handle by value; `isValid()` is false only when the platform window is gone, which a window
     *         `createWindow()` answered never is.
     */
    [[nodiscard]] virtual NativeWindowHandle nativeHandle() const = 0;

    /**
     * @brief Gets the client area's width in pixels.
     *
     * @details
     * - The value is the one the platform last reported, not the one last requested: a window manager may clamp a
     *   request, and the clamped size arrives through `resized`. Before the platform has reported one, it is the size
     *   the window was created with.
     *
     * @return Client width in pixels.
     */
    [[nodiscard]] virtual int width() const = 0;

    /**
     * @brief Gets the client area's height in pixels.
     *
     * @return Client height in pixels, under the same rule as @ref width.
     */
    [[nodiscard]] virtual int height() const = 0;

    /**
     * @brief Reports whether the window is mapped.
     *
     * @return true while the window is mapped and no unmap has been seen since.
     */
    [[nodiscard]] virtual bool isVisible() const = 0;

    /**
     * @brief Gets the title the window carries.
     *
     * @return The title in UTF-8.
     */
    [[nodiscard]] virtual String title() const = 0;

  public:
    /**
     * @brief Sets the title the platform shows.
     *
     * @param title Title in UTF-8.
     */
    virtual void setTitle(const String& title) = 0;

    /**
     * @brief Asks the platform for a new client size.
     *
     * @details
     * - The size is a REQUEST: a window manager may refuse or clamp it. The size the platform settled on arrives as
     *   `resized`, so a caller that needs the new size pumps until it reports: on X11 that is a later `processEvents()`
     *   (a reparenting manager acts after the request), on Win32 the message arrives before this call returns.
     *
     * @param width  Client width in pixels (positive; a non-positive value is ignored).
     * @param height Client height in pixels (positive; a non-positive value is ignored).
     */
    virtual void resize(int width, int height) = 0;

    /** @brief Maps the window so it becomes visible. */
    virtual void show() = 0;

    /** @brief Unmaps the window so it disappears from the screen. */
    virtual void hide() = 0;

    /**
     * @brief Asks the platform to close the window.
     *
     * @details
     * - Raises `closeRequested` exactly as the user's close button does, and never destroys anything: the owner decides
     *   whether to drop its `sptr`, hide the window, or ignore the request.
     */
    virtual void requestClose() = 0;

    /**
     * @brief Dispatches the platform events queued for this window, on the calling thread.
     *
     * @details
     * - The owner decides when events are delivered: the module holds no loop and starts no thread. One call per
     *   event-loop iteration is enough, and a call with nothing queued returns immediately.
     * - On Win32 the pump is scoped to this window's messages, so a host's own loop keeps its own.
     * - SIGNAL HANDLERS RUN INSIDE THIS CALL, and the `self` handle keeps the window alive until it returns: a handler
     *   may drop the owner's last `sptr`, and the window is then destroyed as this call returns - never between
     *   two events of the same pump.
     * - THE HOLD IS THE CONTRACT'S, not each half's (`N6`): this method is NOT virtual and dispatches through
     *   @ref dispatchPlatformEvents, so a future platform half cannot forget it.
     *
     * @param self The caller's own handle to this window, kept alive for the call.
     */
    void processEvents(const sptr<Window>& self);

  protected:
    /**
     * @brief The platform half's dispatch, called only by `processEvents`, which holds the window alive.
     *
     * @details
     * - A HALF TAKES NO REFERENCE OF ITS OWN: the base took one before this call, and a handler may release the owner's
     *   last reference during it - `processEvents` turns that into destruction after the dispatch returns.
     */
    virtual void dispatchPlatformEvents() = 0;

  public:
    /// Client area in pixels, after the platform settled on a size (a clamped request reports here).
    Signal<int, int> resized;

    /// The platform asked to close (the title bar's button or `requestClose`); the owner decides what happens.
    Signal<> closeRequested;
};

/**
 * @brief What `createWindow()` answers: the window, or the sentence that says why there is none.
 *
 * @details
 * - Exactly one member is set: a window with an empty reason, or no window with a non-empty reason. This is the repo's
 *   failure shape (`ModelFileReadResult`, `IoError`), not a `bool` with the reason left in a log.
 */
struct WindowCreateResult {
    sptr<Window> window; ///< The created window; null when the platform refused.
    String                reason; ///< Why no window exists; empty when @ref window is set.
};

/**
 * @brief Creates the native window this platform serves.
 *
 * @details
 * - One factory, one implementation per OS (`windowing-design.md` 2.5): X11 and Win32 are implemented, Cocoa is a
 *   placeholder that answers a reason. There is no backend registry and no configuration key - the operating system
 *   is the selection, and a platform this build does not serve refuses with a sentence instead of failing to link.
 * - Nothing is opened before the arguments are checked: a non-positive size is refused without touching the platform.
 *
 * @param options Title, client size and initial visibility.
 * @return The window, or a null window with the reason no window came up (no display, no window-system library, a
 *         platform not served yet).
 */
[[nodiscard]] VN_WINDOWING_API WindowCreateResult createWindow(const WindowOptions& options);

VN_WINDOWING_NS_END
