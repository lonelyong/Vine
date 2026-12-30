#include "SceneSnapshot.hpp"

#include <algorithm>
#include <atomic>
#include <utility>

VN_GRAPHICS_NS_BEGIN

namespace detail
{
namespace
{

/// The publication id every new snapshot takes (see SceneSnapshot::revision). A counter, not a hash: two snapshots
/// must never share a memo key, however their row counts happen to line up.
std::atomic<std::uint64_t> s_next_revision{ 1 };

std::uint64_t mixRevision(std::uint64_t value) noexcept
{
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return value;
}

SceneSnapshotPtr buildSnapshot(const SceneBake&               rows,
                               const RowsVersion&             version,
                               const SceneSnapshotPtr&        previous,
                               const std::span<const std::uint32_t> dirty_chunks,
                               const bool                     use_dirty_set)
{
    auto snapshot        = std::make_shared<SceneSnapshot>();
    snapshot->row_count  = rows.rows.size();
    snapshot->revision   = s_next_revision.fetch_add(1, std::memory_order_relaxed);
    snapshot->version    = version;
    snapshot->content    = rows.content;
    snapshot->selection_revision =
        version.selection != 0U ? version.selection : mixRevision(version.table ^ (version.epoch * 0x9E3779B97F4A7C15ULL) ^
                                                                       (version.boxes * 0xC2B2AE3D27D4EB4FULL));
    snapshot->content_revision =
        version.content != 0U ? version.content : mixRevision(version.values ^ (version.table * 0x9E3779B97F4A7C15ULL) ^
                                                                   (version.epoch * 0x94D049BB133111EBULL) ^
                                                                   (version.boxes * 0xBF58476D1CE4E5B9ULL));

    const std::size_t chunk_count =
        (snapshot->row_count + SceneSnapshot::kRowsPerChunk - 1U) / SceneSnapshot::kRowsPerChunk;
    snapshot->chunks.reserve(chunk_count);

    // A different TABLE (another root, or a cleared one) shares nothing: the version says so instead of a row count
    // that happens to agree. Within one table, the dirty set names the only chunks that can differ; with no dirty set
    // (the test/one-off door), every chunk is compared row by row.
    const bool may_share = previous != nullptr && previous->row_count == snapshot->row_count &&
                           previous->version.table == version.table && previous->chunks.size() == chunk_count;

    std::vector<std::uint8_t> dirty_mask;
    if (may_share && use_dirty_set) {
        dirty_mask.assign(chunk_count, 0U);
        for (const std::uint32_t chunk : dirty_chunks) {
            if (chunk < chunk_count) {
                dirty_mask[chunk] = 1U;
            }
        }
    }

    for (std::size_t chunk = 0; chunk < chunk_count; ++chunk) {
        const std::size_t first = chunk * SceneSnapshot::kRowsPerChunk;
        const std::size_t last  = std::min(first + SceneSnapshot::kRowsPerChunk, snapshot->row_count);

        bool share = may_share;
        if (share && use_dirty_set && dirty_mask[chunk] == 0U) {
            // The bake did not touch this chunk since the previous publication: share it without visiting a row.
        }
        else if (share) {
            for (std::size_t index = first; share && index < last; ++index) {
                share = rows.rows[index] == previous->row(index);
            }
        }
        if (share) {
            snapshot->chunks.push_back(previous->chunks[chunk]);
            continue;
        }
        auto copied = std::make_shared<std::vector<Row>>(rows.rows.begin() + static_cast<std::ptrdiff_t>(first),
                                                         rows.rows.begin() + static_cast<std::ptrdiff_t>(last));
        snapshot->chunks.push_back(std::move(copied));
    }

    return snapshot;
}

} // namespace

SceneSnapshotPtr makeSceneSnapshot(const SceneBake&        rows,
                                   const RowsVersion&      version,
                                   const SceneSnapshotPtr& previous)
{
    return buildSnapshot(rows, version, previous, {}, false);
}

SceneSnapshotPtr makeSceneSnapshot(const SceneBake&               rows,
                                   const RowsVersion&             version,
                                   const SceneSnapshotPtr&        previous,
                                   const std::span<const std::uint32_t> dirty_chunks)
{
    return buildSnapshot(rows, version, previous, dirty_chunks, true);
}

Selection selectSnapshot(const SceneSnapshot& snapshot, const View& view)
{
    if (snapshot.row_count == 0U) {
        return Selection{};
    }
    const Frustum frustum = Frustum::fromViewProjection(view.viewProjection());
    return selectRows(static_cast<std::uint32_t>(snapshot.row_count),
                      [&snapshot](std::uint32_t index) -> const Row& { return snapshot.row(index); },
                      snapshot.content,
                      frustum,
                      view);
}

} // namespace detail

VN_GRAPHICS_NS_END
