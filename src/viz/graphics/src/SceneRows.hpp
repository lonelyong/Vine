#pragma once

#include <cstdint>

#include <vine/graphics/Scene.hpp>

#include "DrawListBake.hpp"
#include "SceneSnapshot.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief THE PRIVATE DOOR onto a Scene's rows as an immutable snapshot (tests and the module's own seams).
 *
 * @details
 * - WHY A DOOR AND NOT A METHOD. The rows are `detail::SceneBake`, an implementation type the public SDK must not
 *   name - and tests that exercise snapshot sharing/selection need the same immutable value production builds. A
 *   friend accessor keeps the public surface from growing.
 * - PRODUCTION PUBLICATION DOES NOT CALL THIS: `Scene::publish()` -> `detail::ScenePublisher::snapshot()` builds
 *   the publication a frame draws; `Scene::publishedSnapshot()` is the public handle to it, and `SnapshotSource`
 *   answers views from the handle (never from a freshly built snapshot).
 * - IT IS A CONTENT-THREAD API. It may build and box-refresh the scene's rows, which reads the graph and each
 *   leaf's data box - the one step of a collection that needs the thread that owns the content.
 */
class SceneRows {
  public:
    /**
     * @brief Builds (or returns the cached) immutable snapshot at the scene's current published version.
     *
     * @details
     * - This is the bridge between the mutable `SceneBake` and the chunked snapshot: the copy drops the node record
     *   and takes the material values as they stand, so the result can be selected without touching the live graph.
     * - The returned value is immutable; editing the scene afterwards does not change what an older snapshot
     *   selects (the material / geometry values carried in its rows keep their revision).
     * - It delegates to `ScenePublisher::snapshot()` (the same builder production calls); a batch keeps the previous
     *   cached snapshot because the published version is frozen.
     *
     * @param scene The scene whose rows are published.
     * @return The immutable snapshot; never null.
     */
    static SceneSnapshotPtr snapshot(const Scene& scene);
};

} // namespace detail

VN_GRAPHICS_NS_END
