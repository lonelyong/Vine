#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ReportEpisodes.hpp>
#include <vine/backend_vk/internal/WindowSystem.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/RenderDevice.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/windowing/Window.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;

/**
 * @brief THE WINDOW HALF OF THE DEVICE: the window system, the Probe own window, the presented targets and the one
 *        presentation state (`G1` / `G14`).
 *
 * @details
 * - WHAT IT OWNS. The `WindowSystem` (one per session, created on first use), the window a `Probe` device owns and its
 *   close subscription, the `WindowTarget` list (one per host handle), the creation intent (`mode_`), the presentation
 *   state (`presenting_`, the ONE source `Device::capabilities()` answers from), and the window report episodes.
 *   `DeviceCore` holds it as `windows`, and the window policy of `Device::initialize()` / `createSurfaceTarget()` lives
 *   here instead of in the facade (`G1`).
 * - LIFETIME ORDER IS STRUCTURAL. `window_system_` is declared before `targets_`, and `own_window_` before them both,
 *   so a target's surface is destroyed before the connection it was created on and before the window it names
 *   (`WindowSystem`'s and `Window`'s own warnings); `close()` states the order explicitly too.
 * - WHAT IT BORROWS. `DeviceCore& owner_` only to report through `owner_.report(...)`: a window refusal is one episode
 *   (see `Reports`) and the sink belongs to the device.
 *
 * @warning Not thread-safe: the window state is reached under the device's `body_gate` (a presenting frame, a host
 *          verb and `shutdown()` hold it exclusively, while off-screen frames may overlap in the shared side); its
 *          bring-up is `initialize()`'s, before any frame. The ONE exception is @ref presenting: `presenting_` is
 *          atomic (relaxed) because `Device::capabilities()` is askable from any thread while a frame pumps the
 *          window (`N6`).
 */
class VN_BACKEND_VK_API DeviceWindows final {
  public:
    /**
     * @brief The window half's refusals, one episode each (see ReportOnce).
     *
     * @details
     * - ONE EPISODE PER CONDITION, NOT ONE FLAG: "this device has no window of its own", "this window's surface could not be
     *   created" and "the frame's image could not be acquired" are different facts with different repairs.
     * - THE EPISODE ENDS WHEN THE HALF WORKS: `rearmCreation` once a window target is handed out, while the frame
     *   episodes (`presenter`, `not_ready`, `acquire`) are re-armed at the sites where their conditions end.
     */
    struct Reports {
        /// The creation-time refusal causes, all re-armed together when a window target is handed out.
        enum class Creation : std::uint8_t
        {
            /// A Handle device has no valid native window handle (its creation input at bring-up or a target ask).
            HandleMissing,
            /// A Probe device's own window could not be brought up.
            OwnWindow,
            /// A Probe device was handed a window it did not create (a host states Handle for its own window).
            ForeignWindow,
            /// A window target could not be attached to the device (its surface could not be created, or the queue
            /// cannot present to it); createTarget and attachSurfaces share this episode and code.
            Attach,
            /// Not a cause: the number of creation causes.
            Count
        };

        /// The window-level refusal causes: one ends with the session, the three frame ones at their own sites.
        enum class Window : std::uint8_t
        {
            /// A window this device already hands a target out for was asked for again.
            Occupied,
            /// A window pass named no presenter this device handed out.
            Presenter,
            /// A window pass named THIS device's presenter, but the window cannot present right now (see
            /// WindowTarget::presentationState). Its own code, because the repair is the window's and the sentence
            /// used to accuse the host of a foreign presenter.
            NotReady,
            /// The window's next image could not be acquired.
            Acquire,
            /// Not a cause: the number of window causes.
            Count
        };

        /// The creation episodes, indexed by Creation; `rearmCreation` ends every one.
        ReportEpisodes<Creation> creation{};
        /// The window episodes, indexed by Window.
        ReportEpisodes<Window> window{};

        /** @brief Ends every creation episode: a window target is being handed out (see createTarget). */
        void rearmCreation() noexcept
        {
            creation.rearmAll();
        }

        /**
         * @brief Ends every window episode: the next session starts with nothing reported (see close).
         *
         * @details
         * - `occupied` ends here and not in rearmCreation(): its episode is "the host still holds a target for a window", which is true until the session ends,
         * so a window created afterwards does not end it.
         *
         * @note
         * - The three FRAME episodes are re-armed at their own sites (a pass that found a presenter, an image that
         *   arrived), not by rearmCreation: those are the moments each condition is observed to have ended.
         */
        void rearmAll() noexcept
        {
            creation.rearmAll();
            window.rearmAll();
        }
    };

  public:
    /**
     * @brief Creates the window half of @p owner_device; nothing exists until @ref prepare.
     *
     * @param owner_device The device core that holds this unit (borrowed; outlives it).
     */
    explicit DeviceWindows(DeviceCore& owner_device) noexcept;

    DeviceWindows(const DeviceWindows&)            = delete;
    DeviceWindows& operator=(const DeviceWindows&) = delete;

  public:
    /**
     * @brief States the creation intent (`DeviceDesc::presentation`): what @ref presenting answers before a session
     *        and after @ref close.
     *
     * @param mode How the device intends to reach the display.
     */
    void setMode(vn::graphics::DevicePresentation mode) noexcept
    {
        mode_ = mode;
        presenting_.store(mode != vn::graphics::DevicePresentation::None, std::memory_order_relaxed);
    }

    /**
     * @brief Gets whether this device owns the window it presents through (the `Probe` creation intent).
     *
     * @details
     * - THE CREATION INTENT'S ONE QUESTION (`G1`): `mode_` is set once by @ref setMode, and the session bring-up's
     *   device choice asks this instead of reading `DeviceDesc::presentation` a second time.
     *
     * @return true when the creation intent makes this device's window its own (a `Probe` device).
     */
    bool ownsWindow() const noexcept
    {
        return mode_ == vn::graphics::DevicePresentation::Probe;
    }

    /**
     * @brief Answers whether this device presents now: the ONE source of `Capabilities::presentation`.
     *
     * @details
     * - BEFORE A SESSION AND AFTER @ref close it is the creation intent; a session that turned out unable to present
     *   (a missing surface extension, a window that would not come up, a failed surface or attach) answers false
     *   until a host asks again (see @ref stopPresenting).
     * - SAFE TO ASK FROM ANY THREAD: `presenting_` is atomic (relaxed), because `Device::capabilities()` is askable
     *   from any thread (`N6`) while a frame or host verb writes it.
     *
     * @return true when a window may present a frame right now.
     */
    bool presenting() const noexcept
    {
        return presenting_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Answers whether the instance was created with the surface extensions this build serves.
     *
     * @details
     * - Distinct from @ref presenting: a Handle device brought up with an invalid creation handle still creates its
     *   instance (and device) with surface capability, so a valid handle supplied later can attach to the live
     *   session instead of naming extensions the instance/device never enabled.
     */
    bool surfacesEnabled() const noexcept
    {
        return surfaces_enabled_;
    }

    /** @brief Answers whether the live device enabled `VK_KHR_swapchain` (see @ref surfacesEnabled). */
    bool swapchainEnabled() const noexcept
    {
        return swapchain_enabled_;
    }

    /** @brief Records whether the device was created with `VK_KHR_swapchain` (see @ref surfacesEnabled). */
    void setSwapchainEnabled(const bool enabled) noexcept
    {
        swapchain_enabled_ = enabled;
    }

    /**
     * @brief Records that the session cannot present (see @ref presenting): no surface extension, no valid handle, a
     *        surface / attach failure, or a close request on the own window.
     */
    void stopPresenting() noexcept
    {
        presenting_.store(false, std::memory_order_relaxed);
    }

    /**
     * @brief Borrows this session's window-system services, creating the object on first use.
     *
     * @details
     * - The object opens no connection itself: `WindowSystem::createSurface` opens the one a handle's API needs (see
     *   WindowSystem), so a Win32 session - or a device that never presents - holds none, and an X11 session holds only
     *   the APIs its windows use. One per session; @ref close closes and drops it.
     *
     * @return The window system (created on first use).
     */
    WindowSystem& system();

    /**
     * @brief Creates the window a `Probe` device owns, once per device.
     *
     * @details
     * - Never reports: the caller owns the severity and the episode (see `Device::initialize` / `createTarget`).
     *
     * @param why Receives the reason when no window came up, or null.
     * @return true when the own window exists (idempotent).
     */
    [[nodiscard]] bool ensureOwnWindow(vn::String* why);

    /**
     * @brief Pumps the own window and acts on a close request (called at a presenting frame's start).
     *
     * @details
     * - The module never pumps itself (window contract N5): this dispatches what the platform queued, on the thread
     *   that owns the window. A close request drops the window and its targets and ends the presentation
     *   (`presenting_` false), until a host asks again.
     */
    void pump() noexcept;

    /**
     * @brief Drops the own window: every target on it detaches first, then the window itself goes (idempotent).
     */
    void releaseOwnWindow() noexcept;

    /**
     * @brief Runs the presentation block of the session bring-up: the early refusals, the Probe own window and the
     *        creation-input Handle target.
     *
     * @details
     * - REPORTS THE REFUSALS AND CLEANS NOTHING: the caller tears the session down on false (the Probe session
     *   promised a window, so its failure is a failed session). A Handle device whose handle is invalid warns and
     *   runs off-screen (`presenting_` false).
     * - THE CREATION INTENT IS THIS UNIT'S (`mode_`, set by @ref setMode): the bring-up block reads it instead of
     *   taking a second copy of `DeviceDesc::presentation`.
     *
     * @param handle            The host's window for `DevicePresentation::Handle` (ignored otherwise).
     * @param surfaces_available Whether the instance offers `VK_KHR_surface` and at least one platform surface
     *                           extension.
     * @return false when a `Probe` session cannot present; true otherwise.
     */
    bool prepare(vn::windowing::NativeWindowHandle handle, bool surfaces_available);

    /**
     * @brief Creates each target's surface on @p instance (no-op when the session presents nothing).
     *
     * @details
     * - `createSurface` per target. A Probe session PROMISED its window: its failure is an initialization failure and
     *   answers false. A Handle session warns `vk.window.surface_failed`, calls `stopPresenting()` and continues
     *   off-screen, because the host may supply another window later.
     *
     * @param instance The instance the surfaces belong to.
     * @return true when the session may continue; false when a Probe session could not create its surface.
     */
    [[nodiscard]] bool createSurfaces(VkInstance instance);

    /**
     * @brief Attaches each target to @p device (no-op when the session presents nothing).
     *
     * @details
     * - `attach` per target, reporting `vk.window.attach_failed` through the `attach` episode. The same Probe/Handle
     *   split as @ref createSurfaces: a Probe failure answers false, a Handle failure calls `stopPresenting()` and
     *   continues off-screen.
     *
     * @param device The Vulkan handles the targets borrow.
     * @return true when the session may continue; false when a Probe session could not attach its target.
     */
    [[nodiscard]] bool attachSurfaces(const WindowDevice& device);

    /**
     * @brief Hands out a target for one window (the policy of `Device::createSurfaceTarget()`).
     *
     * @details
     * - `NoPresentation` for a `None` device; the invalid-handle and mode rules, the occupied window and the attach
     *   refusal are the same refusals and sentences the facade used to spell here; a refused ask answers no target.
     * - A target that attaches sets `presenting_` back to true, and a handed-out target re-arms the creation episodes.
     * - THE CREATION INTENT IS THIS UNIT'S (`mode_`, set by @ref setMode): the ask names a handle, not a presentation
     *   mode.
     *
     * @param handle The window the host asks for (invalid names the own window on a Probe device).
     * @param device The live device's handles to attach the target to, or null before the session is up.
     * @return The target and its classification.
     */
    vn::graphics::SurfaceTargetResult createTarget(vn::windowing::NativeWindowHandle handle, const WindowDevice* device);

    /**
     * @brief Resolves @p present_to to a window THIS device handed out, or null.
     *
     * @param present_to The presenter a frame named, or null.
     * @return The target, or null when the frame names none or a foreign one.
     */
    WindowTarget* presenter(const vn::graphics::PresentTarget* present_to) const noexcept;

    /**
     * @brief Gets the surface the physical-device selection must be able to present to, or `VK_NULL_HANDLE`.
     *
     * @details
     * - THE FIRST PRESENTED TARGET'S SURFACE, and only when the session presents: the candidate scan asks whether a
     *   queue family supports presenting to it (see `Device::initialize`), and a window created after the device is
     *   up is not an input to that choice.
     *
     * @return The surface handle, or `VK_NULL_HANDLE` when nothing is presented (or the surface failed).
     */
    VkSurfaceKHR presentationSurface() const noexcept;

    /**
     * @brief Drops every `WindowTarget` and ends the presentation (the device-path teardown step).
     *
     * @details
     * - MUST RUN BEFORE THE MEMORY POOL CLOSES AND `vkDestroyDevice`: a target's destructor waits for the device's
     *   queue and destroys its `VkSurfaceKHR`. Idempotent; @ref close calls it again.
     */
    void releaseTargets() noexcept;

    /**
     * @brief Ends the session's window half: targets, own window, window system and the report episodes; the
     *        creation intent survives and @ref presenting returns to it (idempotent).
     */
    void close() noexcept;

    /**
     * @brief Gets the window refusals (see Reports): the frame path and this unit read the same episodes.
     *
     * @return The episodes (borrowed; this object owns them).
     */
    Reports& reports() noexcept
    {
        return reports_;
    }

    /** @brief Gets the window refusals for a const reader. */
    const Reports& reports() const noexcept
    {
        return reports_;
    }

  private:
    /// The device whose sink this half reports through (it owns this object, so it outlives it).
    DeviceCore& owner_;

    /// The creation input (`DeviceDesc::presentation`): THE ONE carrier of the creation intent (@ref prepare and
    /// @ref createTarget read it); @ref close returns @ref presenting to it.
    vn::graphics::DevicePresentation mode_{ vn::graphics::DevicePresentation::None };
    /// Whether this session presents now: THE ONE SOURCE `Device::capabilities()` answers from. Atomic (relaxed)
    /// because `capabilities()` is askable from any thread while a frame or host verb writes it (an observation,
    /// not a synchronization point).
    std::atomic<bool> presenting_{ false };
    /// Whether the instance was created with surface capability (see @ref surfacesEnabled), and whether the live
    /// device enabled `VK_KHR_swapchain` (see @ref swapchainEnabled); both reset at @ref close.
    bool surfaces_enabled_{ false };
    bool swapchain_enabled_{ false };
    /// The window system this device's surfaces are created through (one per session, created on first use).
    ///
    /// DECLARED FIRST OF THE WINDOW STATE so it is destroyed LAST (reverse member order): a target's surface names
    /// the connection it was created on, and the connection must outlive every target made through it
    /// (`WindowSystem`'s warning). `close()` states that order explicitly as well.
    std::unique_ptr<WindowSystem> window_system_;
    /**
     * @brief The window a `Probe` device owns (see DevicePresentation): created through `windowing::createWindow()`.
     *
     * @details
     * - THE BACKEND CREATES NO WINDOW OF ITS OWN (`windowing-design.md` 2.6): this is the module's window, held here
     *   because the device is its owner until @ref close (or a close request, see @ref pump).
     * - IT BELONGS TO ONE THREAD: created on the thread that first asks for it and pumped at each presenting frame's
     *   start, so that thread is the one that drives the device's presenting frames.
     * - DECLARED BEFORE THE TARGETS so it is destroyed AFTER them (reverse member order): a target's surface still
     *   names the native window while the window exists (`Window`'s own note).
     */
    vn::sptr<vn::windowing::Window> own_window_;
    /// The subscription that records a close request (see @ref pump); disconnected when the window goes.
    vn::Connection own_window_close_;
    /// Set by the close handler, acted on by @ref pump: the platform raised `closeRequested`, the OWNER decides.
    bool own_window_close_requested_{ false };

    /// The windows this device presents through (one per host handle; owned here, borrowed by the host).
    std::vector<std::unique_ptr<WindowTarget>> targets_;
    /// The window half's refusals, one episode each (see Reports).
    Reports reports_{};
};

VN_BACKEND_VK_NS_END
