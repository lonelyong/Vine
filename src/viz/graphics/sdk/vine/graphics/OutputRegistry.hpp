#pragma once
#include "graphics_global.hpp"

#include <cstddef>

#include <vine/String.hpp>
#include <vine/Ptr.hpp>

VN_GRAPHICS_NS_BEGIN

class RenderEngine;
class RenderTarget;

/**
 * @brief The engine's named outputs (and the transients it hands out) as a narrow handle.
 *
 * @details
 * - ONE PUBLICATION TABLE: a pass' output is published for the frame it ran in, a host binding lasts until it is
 *   replaced or withdrawn, and a frame's publication wins over a standing binding of the same name. Those rules are
 *   the engine's; this handle only reaches them.
 * - A TRANSIENT is the compile's product, not the build's: `transientTarget()` answers the instance live NOW, and a
 *   handle kept across a resize describes a target the compile has already let go.
 * - THREAD [ANY-THREAD LOCKED] (default): every verb is callable from any thread, including while a frame runs.
 *   The image tables are locked for a lookup, insert or withdrawal, and never across a device call; a frame already
 *   being built answers the bindings its head took, so a swap lands on the next frame. Returned targets are
 *   BORROWED (kept alive by the binding or by the pass that published them); `isValid` is `ANY-THREAD VALUE`.
 * - The engine may be destroyed first and the handle knows it (a `wptr`): once it is gone every call
 *   answers the empty value instead of reaching into freed memory.
 */
class VN_GRAPHICS_API OutputRegistry {
  public:
    /** @brief Constructs an empty handle that refers to no engine (see isValid). */
    OutputRegistry() noexcept = default;

  public:
    /** @brief Gets whether the engine this handle reads is still alive.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: checks the weak lease without locking the engine.
     *
     * @return true when the engine is there and the calls below reach it.
     */
    bool isValid() const noexcept;

    /** @brief Binds a render target to a published output name until it is replaced or withdrawn.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; a frame already building keeps the bindings its head took.
     *
     * @param name   Output name consumers resolve against.
     * @param target Target to bind (a reference is kept; null is reported once per name).
     */
    void publish(const String& name, sptr<RenderTarget> target);

    /** @brief Looks a published render target up by output name.
     *
     * @param name Output name to look up.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; the returned target is borrowed from the frame publication or standing binding.
     *
     * @return The target published this frame, or the standing binding, or nullptr when nothing serves @p name.
     */
    rptr<RenderTarget> resolve(const String& name) const;

    /** @brief Removes a host binding (a pass' publication lives for the compiled frame and is untouched).
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock; a frame already building keeps the bindings its head took.
     *
     * @param name Output name to remove (no-op when not published).
     */
    void unpublish(const String& name);

    /** @brief Gets the transient target a declaration asked for, by its declared identity.
     *
     * @param identity Identity a pass declared as its transient (PassDesc::target.name).
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock and returns a borrowed target; the next compile may replace or retire it.
     *
     * @return The instance live now, or null when nothing declares that identity yet.
     */
    rptr<RenderTarget> transientTarget(const String& identity) const;

    /** @brief Gets how many transient targets the current plan hands out.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: takes the image-table lock and returns one instant count.
     *
     * @return The number of DISTINCT live transients (not the frame count).
     */
    std::size_t transientTargetCount() const noexcept;

  private:
    friend class RenderEngine;

    /** @brief Mints a handle over @p engine's publication table (only the engine does this).
     *
     * @param engine Engine whose outputs this handle reads.
     */
    explicit OutputRegistry(wptr<RenderEngine> engine) noexcept;

  private:
    wptr<RenderEngine> engine_;
};

VN_GRAPHICS_NS_END
