#include "SceneRows.hpp"

#include "ScenePublisher.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

SceneSnapshotPtr SceneRows::snapshot(const Scene& scene)
{
    // THE BUILDER LIVES WITH THE ROWS (see detail::ScenePublisher): the derived side of the scene owns the baked
    // table, the published version pair and the snapshot cache, so the build is one method there - and this class
    // stays the module's one door onto it, so the public SDK names no implementation type.
    return scene.publisher_->snapshot();
}

const SceneBake& SceneRows::liveRows(const Scene& scene)
{
    return scene.publisher_->liveRows();
}

DerivedStreamCache& SceneRows::derivedCache(const Scene& scene)
{
    return scene.publisher_->derivedCache();
}

} // namespace detail

VN_GRAPHICS_NS_END
