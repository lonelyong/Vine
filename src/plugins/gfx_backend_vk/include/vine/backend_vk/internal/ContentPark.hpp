#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <functional>
#include <memory>
#include <utility>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief What the device does with an object that a frame may still name: park it, or destroy it now.
 *
 * @details
 * - THE DEVICE DECIDES, A CACHE REPORTS (`G4`): whether an object may be destroyed is a question about the device's
 *   completion watermark AND about who still names the entry, and the answer needs the submission timeline and the park queue -
 *   both of which belong to the device (`DeviceCore`), not to a cache. Every content cache (programs / pipelines,
 *   geometry / streams, images) hands its released objects over through this one seam, so the types keep naming
 *   neither the timeline nor the queue.
 * - `named` IS THE SECOND WINDOW: a weak view of the entry the act is about to destroy. The park keeps the act alive
 *   (the act holds the entry), asks `use_count` when its turn comes, and re-parks while a frame still holds a share
 *   it got from a borrow - so a release announced while another driver records neither waits nor destroys.
 * - EMPTY DESTROYS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has been
 *   submitted, and during `shutdown` the device has already idled its queue and flushed it.
 *
 * @see `ContentCaches::setRetirement` (the seam's one setter), `DeviceCore::releaseLater` (the device's answer).
 */
using ContentParkFn = std::function<void(std::weak_ptr<const void> named, std::function<void()> destroy)>;

/**
 * @brief A content cache's holder of the park seam: one place that decides whether a release runs now or parks.
 *
 * @details
 * - ONE BODY FOR THE CONTENT CACHES (`G1` / `G6`): `ContentImages`, `ContentGeometry`, `ContentPrograms` and
 *   `StreamCache` each used to carry an identical `park` field plus a `releaseLater` method, and each teardown had to
 *   remember to clear the seam before destroying its objects. This type owns both halves, so "park when the device is
 *   up, destroy now before a session exists" cannot be spelled differently by one cache.
 * - THE SEAM IS SET ONCE AND CLEARED AT TEARDOWN: empty destroys immediately, which is correct before `initialize()`
 *   and during `shutdown()` once the device has idled its queue and flushed the park queue.
 */
class ContentRetirement final {
  public:
    /** @brief Builds a retirement holder with no seam: every release destroys immediately. */
    ContentRetirement() = default;

    /**
     * @brief Installs the device's park seam.
     *
     * @param park The device's park operation, or empty to destroy immediately.
     */
    void set(ContentParkFn park)
    {
        park_ = std::move(park);
    }

    /** @brief Clears the seam before teardown so a release recorded afterwards cannot outlive the queue. */
    void clear() noexcept
    {
        park_ = {};
    }

    /**
     * @brief Runs @p destroy now, or hands it to the park seam with @p named as the share probe.
     *
     * @param named   The entry whose objects @p destroy will release (empty when no frame can hold a share).
     * @param destroy What to run when the object may go; it keeps the entry alive until then.
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
    {
        if (park_) {
            park_(std::move(named), std::move(destroy));
            return;
        }
        destroy();
    }

  private:
    ContentParkFn park_{};
};

VN_BACKEND_VK_NS_END
