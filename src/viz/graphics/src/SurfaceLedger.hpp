#pragma once

#include <cstdint>

#include <vine/Ptr.hpp>

#include <vine/graphics/Diagnostics.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/graphics_global.hpp>

VN_GRAPHICS_NS_BEGIN

class PresentTarget;
class RenderArea;
class RenderBackend;
class RenderEngine;

namespace detail
{

/**
 * @brief THE SURFACE LEDGER: the one area an engine drives, its announced size, and the target the frame presents
 *        through.
 *
 * @details
 * - WHY IT IS NOT IN `RenderEngine` (`G5` / `G12`): "which surface does this frame land on, how big was it announced,
 *   and what has the swapchain already been told" is MECHANISM with its own lifetime - and the composition root grew
 *   four fields and three verbs for it. The ledger owns exactly that state; the engine composes it.
 * - ONE ENGINE, ONE AREA, ONE OWNER: the ledger owns the area the engine created (`createArea`), so the 1:1 relation
 *   has an owner instead of a paragraph, and a second area is refused once per episode - a second area would draw over
 *   the same frame and its size would silently drive the passes.
 * - TWO ROLES, ONE ANNOUNCED SIZE: the size the host ANNOUNCED belongs to the AREA (RenderArea::resize - what the
 *   passes lay themselves out on, recorded even before a device exists), and this ledger reads it from the area; the
 *   size already handed to the TARGET (the window half) is this ledger's cache, applied at a frame's head and only
 *   when it changed. The frame takes the announced size when it starts, so an announcement that lands while a frame
 *   is being answered belongs to the next one (design 2.12).
 * - The target itself is NOT owned: it is one of the device's objects (RenderDevice::createSurfaceTarget), so the
 *   ledger only borrows it and hands it back when the engine detaches (see `detach`).
 * - THE BINDING IS A VALUE, NOT A FIELD TWO THREADS SHARE: the content side owns `RenderArea` and its binding token;
 *   the frame head captures target + token into the frame, and the applied-size cache below is read/written only by
 *   the engine half (and cleared by `detach` with the interval quiet). A host binding while a frame is answered
 *   therefore moves the NEXT frame's token without touching this cache or racing `applyFrameSize`.
 *
 * @note The present table (which pass is the picture) lives on `RenderArea`, where a declaration belongs; the ledger
 *       answers "which target does the frame resolve to", never "who presents".
 */
class SurfaceLedger {
  public:
    /**
     * @brief Creates an empty ledger (no area, no announced size, no target).
     *
     * @param diagnostics The engine's one route (borrowed; the second-area refusal is reported through it).
     */
    explicit SurfaceLedger(Diagnostics& diagnostics) noexcept;

    /** @brief Releases the area (a host that kept a handle keeps a dead-lease surface, never a dangling one). */
    ~SurfaceLedger();

    SurfaceLedger(const SurfaceLedger&)            = delete;
    SurfaceLedger& operator=(const SurfaceLedger&) = delete;

  public:
    /**
     * @brief Creates and adopts the ONE area this engine drives.
     *
     * @details
     * - A SECOND ask is answered null and said once per episode: two areas on one engine would both declare the
     *   picture for one frame, and only one of them is the frame's default framebuffer.
     *
     * @param engine The caller's owning handle to the engine the area borrows.
     * @return The area (also owned here), or null when one already exists.
     */
    [[nodiscard]] sptr<RenderArea> createArea(const sptr<RenderEngine>& engine);

    /**
     * @brief Asks @p device for the window target the frame presents through (once, at attach).
     *
     * @details
     * - An AREA that holds a target keeps it (a host that bound one is never overridden); an area with none is asked
     *   for the device's own window, or told there is no presentation - which is a first-class answer.
     * - An engine with NO area keeps the device's own target here, because its frames still have to name one when the
     *   device presents through a window of its own. Asking is IDEMPOTENT while that target is held: a repeated
     *   initialize() does not ask a device that already gave one for a second target.
     *
     * @param device The device this engine borrows (must be up; the caller checked).
     */
    void attach(RenderBackend& device);

    /** @brief Unbinds the area's target and forgets what the swapchain was told (the device may destroy it next). */
    void detach();

    /** @brief Gets the area this engine drives, or null. */
    rptr<RenderArea> area() const noexcept;

    /** @brief Gets whether an area exists. */
    bool hasArea() const noexcept;

    /**
     * @brief Gets the target a frame resolves to and the binding token that names its latest binding.
     *
     * @details
     * - THE BINDING IS A VALUE TAKEN AT THE FRAME HEAD: the area owns the target and moves its token whenever
     *   `RenderArea::bindTarget` changes the binding, so a target bound at the same address later is still a new
     *   binding. The content half captures both into the frame; the engine half compares them with what it has
     *   applied and never reads the area's mutable target field.
     *
     * @return The target and its token (a null target has token 0).
     */
    struct FrameTarget {
        rptr<PresentTarget> target{ nullptr }; ///< The borrowed target this frame presents through, or null.
        std::uint64_t       generation{ 0 };    ///< The content-side binding token (changes whenever the binding moves).
    };
    FrameTarget frameTarget() const noexcept;

    /**
     * @brief Hands the size a frame was LAID OUT on to the window half, when it changed.
     *
     * @details
     * - One place a frame waits on the device: the swapchain follows the frame, so a host resizing twice between two
     *   frames costs one resize instead of two.
     * - ENGINE THREAD ONLY: called from the frame's engine half with the target and token its content half captured.
     *   The applied cache is read and written here alone (and cleared by `detach`, which runs with the interval quiet);
     *   a target binding from the host never mutates it.
     *
     * @param binding The target and binding token the frame captured at its head.
     * @param width   Width the frame was laid out on.
     * @param height  Height the frame was laid out on.
     */
    void applyFrameSize(const FrameTarget& binding, int width, int height);

    /**
     * @brief Forgets what the target was told, so the next frame hands it the size again.
     *
     * @details
     * - THE FAILED-PICTURE REPAIR: a swapchain that no longer matches the surface (`Outdated`) or a frame whose
     *   picture did not reach it (`Lost`) is rebuilt by re-announcing the extent, so either frame forgets the applied
     *   size and the next frame re-applies it - one repair attempt, on the side that owns the size; a presenter that
     *   cannot distinguish the two still gets that attempt, while a surface that is really gone keeps answering
     *   `Lost` until the host re-attaches.
     * - ENGINE-HALF CALL ONLY: a host binding a different target does not call this; its binding token is different,
     *   so the next frame resizes the new target without anyone touching engine-half state from the content thread.
     */
    void forgetFrameSize() noexcept;

    /** @brief Gets the width of the area this engine drives (logical pixels; 0 when it has no area or no resize). */
    int width() const noexcept;

    /** @brief Gets the height of the area this engine drives (logical pixels; 0 when it has no area or no resize). */
    int height() const noexcept;

    /** @brief Gets the device pixel ratio the host announced (see RenderArea::pixelRatio).
     *
     * @details
     * - The ratio belongs to the AREA, which owns the announcement; the ledger reads it from the area it owns rather
     *   than keeping a second copy (one fact, one home).
     *
     * @return Device pixels per logical pixel; 1.0 when no area exists.
     */
    double pixelRatio() const noexcept;

  private:
    /// The engine's one diagnostic route (borrowed; outlives every ledger).
    Diagnostics& diagnostics_;
    /// The one area this engine drives (owned; the 1:1 relation needs an owner).
    sptr<RenderArea> area_;
    /// The target the device made for itself when this engine has no area (borrowed; null when it presents nothing).
    rptr<PresentTarget> own_target_{ nullptr };
    /// What the target was LAST told: the swapchain half, applied at a frame's head when the number moved.
    int applied_width_{ 0 };
    /// What the target was LAST told: the swapchain half, applied at a frame's head when the number moved.
    int applied_height_{ 0 };
    /// WHICH target the applied size was handed to: a newly bound target at the same extent still needs its resize.
    rptr<PresentTarget> applied_target_{ nullptr };
    /// The content-side binding token the applied size belongs to: a new binding at a recycled address is new work.
    std::uint64_t       applied_generation_{ 0 };
    /// "A second area was asked for" is one condition, not a per-call event (see createArea).
    ReportOnce area_refused_{};
};

} // namespace detail

VN_GRAPHICS_NS_END
