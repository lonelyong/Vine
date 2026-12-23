#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <functional>
#include <memory>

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

VN_BACKEND_VK_NS_END
