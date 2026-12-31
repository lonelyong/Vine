#pragma once

#include <cstdint>

#include <vine/graphics/Scene.hpp>

#include "DrawListBake.hpp"
#include "SceneSnapshot.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

class DerivedStreamCache;
struct SceneBake;

/**
 * @brief THE PRIVATE DOORS onto a Scene's derived rows: its immutable publication and its live query table.
 *
 * @details
 * - WHY A DOOR AND NOT A METHOD. The rows are `detail::SceneBake`, an implementation type the public SDK must not
 *   name - and tests that exercise snapshot sharing/selection need the same immutable value production builds. A
 *   friend accessor keeps the public surface from growing.
 * - PRODUCTION PUBLICATION DOES NOT CALL `snapshot()`: `Scene::publish()` -> `detail::ScenePublisher::snapshot()`
 *   builds the publication a frame draws; `Scene::publishedSnapshot()` is the public handle to it, and
 *   `SnapshotSource` answers views from the handle (never from a freshly built snapshot).
 * - `liveRows()` is the geometric-query face: scene picking and region selection read the same baked rows as the
 *   collection, refreshed from node announcements and watched buffer revisions. It is NOT a publication: an edit
 *   batch holds the publication back while geometric queries still see the live content.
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

    /**
     * @brief Gets the scene's live baked rows for a geometric query.
     *
     * @details
     * - The rows are the scene's one derived table: boxes, folded layers/opacity and world matrices are refreshed
     *   from the change feed and the watched buffer revisions. Picking reads them instead of walking the node graph
     *   with a second container-box cache.
     * - Inside an edit batch they still reflect the live content (the batch holds the publication, not geometric
     *   queries); the publication catches up after endEdit().
     *
     * @param scene Scene to read.
     * @return The live rows; valid until the next edit/query mutates the derived table.
     */
    static const SceneBake& liveRows(const Scene& scene);

    /**
     * @brief Gets the scene-owned derived cache used by live row queries.
     *
     * @param scene Scene to read.
     * @return The derived stream cache.
     */
    static DerivedStreamCache& derivedCache(const Scene& scene);
};

} // namespace detail

VN_GRAPHICS_NS_END
