#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include <vine/Buffer.hpp>

#include <vine/graphics/View.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/Scene.hpp>

#include "FlatIndex.hpp"
#include "SceneChangeFeed.hpp"
#include "SceneSnapshot.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

class DrawListMemo;
class DerivedStreamCache;

/**
 * @brief Returns the process-wide empty command list (one allocation for "nothing to draw").
 *
 * @details
 * - One list for the whole module: a scene with nothing to draw and a caller with no camera answer the SAME shared
 *   list, so "the empty answer" stays one value rather than one allocation per path.
 *
 * @return The shared empty list.
 */
std::shared_ptr<const std::vector<vn::graphics::DrawItem>> noCommands();

/**
 * @brief THE DERIVED SIDE OF A SCENE: what a collection and a publication compute from the authored tree.
 *
 * @details
 * - WHAT IT IS. Everything a scene DERIVES from what the host wrote: the baked graph half (`SceneBake`: placements,
 *   world boxes, folded state), the per-view list memo, the rows' version (which table, and the clocks that move under
 *   it - see `RowsVersion`) the memo is keyed through, the edit batch's depth, and the publication (`Scene::publish`'s
 *   snapshot). `Scene` owns one of these and delegates every derived operation to it, so the authored tree and its
 *   derived state are two objects with one direction between them.
 * - WHY IT IS SEPARATE. `Scene` was one class living three lives: the authored tree, the derived cache and the
 *   publication value. A change to any one of them landed in the same class, and the authoring API had to carry the
 *   lifetime rules of caches and snapshots it does not own (`G1` / `G5`). Here the derived half has one owner and
 *   one thread, and the authoring half stays an object the host holds.
 * - WHAT IT DOES NOT OWN. The content: no node, no light, no material. It holds a reference to the scene it reads
 *   (the scene owns it, both live on the content thread) and only ever reads the authored side.
 * - THREADS. Content thread, like the scene: `collectDrawItems` selects from the publication and `publish`
 *   builds it. The immutable results (`SceneSnapshotPtr`, the shared command lists) are what may leave the thread.
 *
 * @note
 * - The publication value is `snapshot()`: the row layout stays an implementation type the public SDK does not
 *   name, and the algorithm lives next to the rows it reads (`G1`). `detail::SceneRows::snapshot` forwards to it as
 *   the private test door; production reaches it through Scene::publish / collectDrawItems.
 */
class ScenePublisher final
{
  public:
    /**
     * @brief Constructs the derived side of @p scene.
     *
     * @param scene The scene whose authored side this reads; it owns this object and outlives it.
     */
    explicit ScenePublisher(vn::graphics::Scene& scene);
    ~ScenePublisher();

    ScenePublisher(const ScenePublisher&)            = delete;
    ScenePublisher& operator=(const ScenePublisher&) = delete;

  public:
    /**
     * @brief Collects the commands @p view draws (see Scene::collectDrawItems).
     *
     * @details
     * - ONE SELECTION RULE: the query answers from the scene's current publication (the value a frame draws) through
     *   the same `selectSnapshot` the frame's source runs. There is no second walk over the live rows.
     * - NOT A FRAME SOURCE: a frame draws a publication (see SnapshotSource); this is the content thread's own query,
     *   which `Scene::collectDrawItems` forwards to - and inside an edit batch it answers the picture the batch
     *   started from, exactly as `publish()` reports it.
     *
     * @param view The view to collect for: camera value, device-pixel area and layer mask.
     * @return The shared, immutable command list.
     */
    std::shared_ptr<const std::vector<vn::graphics::DrawItem>>
    collectDrawItems(const vn::graphics::View& view) const;

    /**
     * @brief Collects the batch selection for @p view from the current publication (see Scene::collectDrawBatches).
     *
     * @param view The view to select for.
     * @return The batch list, or null when the view needs the legacy path.
     */
    std::shared_ptr<const vn::graphics::DrawBatchList> collectDrawBatches(const vn::graphics::View& view) const;

    /**
     * @brief Publishes the scene's current rows as an immutable snapshot, or answers why it did not.
     *
     * @return The status and the publication that is the scene's answer afterwards (see ScenePublishResult).
     */
    vn::graphics::ScenePublishResult publish();

    /** @brief Opens an edit batch: every edit until endEdit() lands as ONE publication (see Scene::beginEdit). */
    void beginEdit();

    /** @brief Closes an edit batch (see Scene::endEdit()). */
    void endEdit();

    /**
     * @brief Gets the publication `publish()` last answered `Posted` with (empty before the first one).
     *
     * @details
     * - THE PICTURE A FRAME DRAWS BY DEFAULT: a frame built after this call takes this value, which is what makes
     *   "the frame draws what was published" a property of the values rather than of an ordering rule.
     *
     * @return The published handle; empty when nothing was posted yet.
     */
    const vn::graphics::SceneSnapshotRef& publishedSnapshot() const noexcept;

    /**
     * @brief Opens @p frame on the memo (see Scene::setContentFrame).
     *
     * @param frame Opaque frame token; the same token means the same frame.
     */
    void setContentFrame(std::uint64_t frame);

    /** @brief Drops what the scene derived (see Scene::invalidateContent). */
    void invalidateContent();

    /**
     * @brief Builds (or returns the cached) immutable snapshot at the scene's published version.
     *
     * @details
     * - The one snapshot builder: it brings the rows up to date (boxes and material values included), shares unchanged
     *   chunks with the previous publication, and returns the cached value when its `RowsVersion` still equals the
     *   published one (this is the builder Scene::publish and the content query share; detail::SceneRows is the
     *   private test door that forwards here).
     * - INSIDE AN EDIT BATCH it answers the PREVIOUS PUBLICATION - the very value `publish()` answers `InsideBatch`
     *   with - so a query that lands mid-batch draws what a frame mid-batch draws, whatever the batch has edited so
     *   far: building from the live rows there made the answer depend on whether a publication had ever been cached).
     * - Const because a query (see collectDrawItems) reads it too: everything it maintains is a mutable cache.
     *
     * @return The immutable publication; never null (an empty one before anything moved).
     */
    SceneSnapshotPtr snapshot() const;

  public:
    /** @brief Gets how many times the tree was walked to collect commands. */
    std::uint64_t collectCount() const noexcept;

    /** @brief Gets how many collected lists came from the memo. */
    std::uint64_t reuseCount() const noexcept;

    /** @brief Gets how many times the graph was baked (the graph half of a collection). */
    std::uint64_t bakeCount() const noexcept;

    /** @brief Gets the scene-owned shared derived-geometry cache (bounds, lazy triangle/segment BVHs). */
    DerivedStreamCache& derivedCache() const noexcept;

    /**
     * @brief Gets the live baked rows for a geometric query (see Scene::picking and picking's region query).
     *
     * @details
     * - The rows are the scene's one derived table: their boxes are refreshed from the buffer watches, their layer
     *   and opacity folds carry the collection's gates, and their world matrices are the top-down accumulation.
     *   Geometric queries read them instead of walking the node graph and caching a second set of container boxes
     *   (`SceneRows::liveRows` is the module-facing door).
     * - Inside an edit batch this still updates the live rows (the batch holds the PUBLICATION back, not geometric
     *   queries); the publication catches up after endEdit() because ensureRows() publishes every moved version once
     *   it is outside a batch.
     *
     * @return The live rows; valid until the next edit/query mutates the derived table.
     */
    const SceneBake& liveRows() const;

    /**
     * @brief Gets the derived cache behind @p scene, or null when @p scene has none.
     *
     * @param scene Scene to inspect.
     * @return Borrowed cache pointer; valid while @p scene lives.
     */
    static DerivedStreamCache* cacheOf(const vn::graphics::Scene& scene) noexcept;

  private:
    /// What one change-feed intake did to the live row table.
    enum class RowsRefresh
    {
        None,      ///< Nothing visible moved (or only a hidden subtree changed).
        Refreshed, ///< Rows were brought up to date in place.
        Rebuilt    ///< The whole table was rebuilt from the live graph.
    };

    /** @brief Whether an incremental refresh moved selection data and/or content-table values. */
    struct RefreshMarks {
        bool selection_moved{ false };
        bool content_moved{ false };
    };

    /** @brief What comparing the row table with the graph found: whether the SHAPE still matches, and which rows moved. */
    struct GraphScan {
        /// True when the table's rows, the node each was read from and its recorded epoch still line up with the graph.
        bool                       matches{ false };
        /// The rows whose OWN content epoch moved (their ancestors' may have moved with them).
        std::vector<std::uint32_t> changed;
    };

    /**
     * @brief Scratch storage reused by the content-thread refresh paths.
     *
     * @details
     * - One owner, one thread (the content thread): reusing these capacities is what keeps a per-frame edit or a
     *   value refresh from allocating fresh scratch vectors on every publication.
     */
    struct RefreshScratch {
        std::vector<NodeId>        changed_nodes{};
        std::vector<std::uint32_t> rows{};
        std::vector<std::uint32_t> refold_rows{};
        std::vector<std::uint32_t> touched_rows{};
        std::vector<std::uint32_t> moved_rows{};
    };

    /**
     * @brief Consumes the change feed and brings the existing table up to date, rebuilding only when necessary.
     *
     * @param root_epoch The root's content epoch for this publication.
     * @return What happened to the table (see RowsRefresh).
     */
    RowsRefresh refreshFromChangeFeed(std::uint64_t root_epoch) const;

    /** @brief Re-folds the existing rows when the scene-level opacity input moved (a fold change, not a rebuild). */
    void refoldSceneOpacity() const;

    /**
     * @brief Maps the node ids reported since the last publication to rows and applies them.
     *
     * @param changed_nodes Distinct changed node ids from the root subscription.
     * @return false when a node is hidden/removed or the graph shape changed under the table (caller rebuilds).
     */
    [[nodiscard]] bool refreshObservedChanges(std::span<const NodeId> changed_nodes) const;

    /**
     * @brief Re-reads one set of rows, their world-space leaves and their topmost subtrees in place.
     *
     * @details
     * - THE ONE INCREMENTAL REFRESH PATH: the subscription path (`refreshObservedChanges`) and the epoch-scan fallback
     *   (`refreshChangedRows`) both end here, so world-space leaf re-reads, geometry buffer-watch updates, epoch
     *   bookkeeping and split-revision bumps cannot diverge between them.
     * - Returns false when a row is no longer valid or the content table's dead-slot share crossed its compaction
     *   bound; the caller then rebuilds the whole table.
     *
     * @param rows Row indices whose own node epochs moved (may include ancestors; deduplicated by the caller).
     * @return true when the rows were brought up to date in place.
     */
    [[nodiscard]] bool applyRowRefreshes(std::span<const std::uint32_t> rows) const;

    /** @brief Re-reads row @p index, updates its watches and records what moved in @p marks. */
    [[nodiscard]] bool refreshRowInPlace(std::uint32_t index, RefreshMarks& marks) const;

    /** @brief Re-reads world-space-only leaves under each re-folded subtree; returns false when a row needs a rebuild. */
    [[nodiscard]] bool refreshWorldOnlyLeaves(RefreshMarks& marks) const;

    /** @brief Re-folds each topmost row in the change set (ancestors are re-folded by `resolveSubtree`). */
    void resolveTopmostRefolds() const;

    /** @brief Records the current node epoch on every touched row and its ancestors. */
    void commitTouchedRowEpochs() const;

    /**
     * @brief Builds (once per epoch) and box-refreshes the rows a collection or geometric query reads, and returns them.
     *
     * @details
     * - The one step of the derived side that needs the content thread: building reads the graph, and the box refresh
     *   reads each leaf's own data box (a cache keyed by the buffers' revisions).
     * - It is a DISPATCHER over four steps that each answer one question (see the helpers below), so the contract above
     *   can be read once and the paths can be tested apart.
     *
     * @return The rows, valid until the graph changes.
     */
    [[nodiscard]] const SceneBake& ensureRows() const;

    /**
     * @brief Compares the table's shape with the graph's, and collects the rows whose own epoch moved.
     *
     * @details
     * - The structure half checks what no child count can see: the row walk order IS the child order, so a reorder or
     *   a same-count child swap is a mismatch (the fast path must not accept it).
     *
     * @return Whether the shape still matches, and which rows announced a change.
     */
    GraphScan rowsStillMatchTheGraph() const;

    /**
     * @brief Re-reads the rows whose epochs moved, and re-folds only their topmost subtrees.
     *
     * @details
     * - THE EPOCH-SCAN FALLBACK (used when the epoch moved without a node inbox entry): it verifies the graph shape
     *   first, then runs the same `applyRowRefreshes` as the subscription path.
     *
     * @return true when the rows were brought up to date in place.
     */
    [[nodiscard]] bool refreshChangedRows() const;

    /** @brief Registers the watched buffers of the geometry row @p index, when it has a geometry description. */
    void watchGeometryRow(std::uint32_t index) const;

    /** @brief Registers every geometry row's watched buffers after a table build. */
    void rebuildBufferWatches() const;

    /**
     * @brief Rebuilds the table in place, carries the serial counter across and records @p root_epoch.
     *
     * @param root_epoch The root's content epoch for this publication.
     */
    void rebuildRows(std::uint64_t root_epoch) const;

    /** @brief The one construction of the rows' version value from the current generation clocks. */
    [[nodiscard]] RowsVersion currentRowsVersion() const noexcept;

    /** @brief Whether any visible-row generation moved since @p before (ignores the acknowledged root epoch). */
    [[nodiscard]] bool rowsVersionMoved(const RowsVersion& before) const noexcept;

    /** @brief Empties the table for a scene with no rooted root, and drops the publication built from it. */
    const SceneBake& resetToEmpty() const;

  private:
    vn::graphics::Scene& scene_;

    // Token of the content frame currently open, 0 = none (no memoising).
    std::uint64_t content_frame_ = 0;

    // The scene-owned derived-geometry cache: local bounds and lazy triangle/segment BVHs keyed by exact validated
    // stream identity; it dies with the scene.
    std::unique_ptr<DerivedStreamCache> derived_cache_;
    // The collected lists of the views in use (one per view), reused while the publication does not change and
    // dropped when nothing asked for them in the previous frame.
    mutable std::unique_ptr<DrawListMemo> content_memo_;
    // The baked graph half of the same collection: placements, world boxes and folds in walk order. A view reads it
    // instead of recomputing it, which is why a moving camera costs the prune and the sort rather than a full walk.
    mutable std::unique_ptr<SceneBake> content_bake_;
    // The last immutable snapshot built from the rows (and the value a new one shares chunks/content with).
    mutable SceneSnapshotPtr publication_cache_;
    // The publication `publish()` last posted: the answer `Posted`, `Unchanged` and `InsideBatch` all hand back.
    vn::graphics::SceneSnapshotRef published_snapshot_;

    // WHICH ROOT THE ROW TABLE DESCRIBES: an epoch alone would let a replaced or re-rooted scene be served from the
    // previous tree's rows (two trees built by the same builder reach the same epoch). Invalid until built.
    mutable NodeId baked_root_{};

    // The row table's generation clocks (see RowsVersion): `table` moves on every rebuild/reset, `epoch` is the root
    // content epoch the rows were last brought up to date at, `boxes`/`values` move on content refreshes, and
    // `selection`/`content` are the split publication revisions. `currentRowsVersion()` is the only assembler.
    mutable std::uint64_t table_generation_     = 0;
    mutable std::uint64_t bake_epoch_           = 0;
    mutable std::uint64_t box_generation_       = 0;
    mutable std::uint64_t value_generation_     = 0;
    mutable std::uint64_t selection_generation_ = 0;
    mutable std::uint64_t content_generation_   = 0;

    // The version the cached publication was built at. Inside an edit batch it stays where it was, so a frame that
    // lands mid-batch publishes nothing; the next collection after the outermost endEdit() catches it up in one
    // step. Only a visible-row generation change advances it (hidden and no-op edits stay `Unchanged`).
    mutable RowsVersion published_version_{};
    // How deep the edit batch is (see Scene::beginEdit).
    int edit_depth_ = 0;

    /// NodeId bits -> row index for the current table (flat open-addressed so a 500k rebuild stays one allocation).
    mutable detail::FlatIndex<std::uint64_t, std::uint32_t, std::hash<std::uint64_t>> row_of_node_{};
    /// All external-change observation (root subscription, value clock, watched buffers) in one owner.
    mutable SceneChangeFeed change_feed_{};
    /// Reused scratch vectors of the incremental refresh paths (content thread only).
    mutable RefreshScratch refresh_scratch_{};

    // Observation counters exposed through Scene (content thread only).
    mutable std::uint64_t content_bake_count_    = 0;
    mutable std::uint64_t content_collect_count_ = 0;
    mutable std::uint64_t content_reuse_count_   = 0;
};

} // namespace detail

VN_GRAPHICS_NS_END
