#include "ScenePublisher.hpp"

#include "DerivedStreamCache.hpp"
#include "DrawBatchSelection.hpp"
#include "DrawListBake.hpp"
#include "DrawListMemo.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <vine/graphics/Group.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

std::shared_ptr<const std::vector<vn::graphics::DrawItem>> noCommands()
{
    static const auto kNoCommands = std::make_shared<const std::vector<vn::graphics::DrawItem>>();
    return kNoCommands;
}

/**
 * @brief The one empty publication ("nothing to draw"), shared rather than built.
 *
 * @details
 * - What a mid-batch query answers before the scene ever published: `publish()` reports an empty handle there (nothing
 *   was `Posted`), and selecting from this value answers the same "nothing". One allocation for the whole process,
 *   like `noCommands`.
 *
 * @return The shared empty publication.
 */
SceneSnapshotPtr emptyPublication()
{
    static const SceneSnapshotPtr kEmpty = [] {
        auto snapshot     = std::make_shared<SceneSnapshot>();
        snapshot->content = std::make_shared<SceneContent>();
        return SceneSnapshotPtr{ snapshot };
    }();
    return kEmpty;
}

namespace
{

std::uint64_t nodeKey(const NodeId id) noexcept
{
    return id.handle().bits();
}

/** Returns whether the rows below @p index still match @p node's visible child sequence. */
bool childRowsMatch(const SceneBake& bake, const std::uint32_t index, const Node& node)
{
    const Row&  row   = bake.rows[index];
    const auto* group = obj_cast<Group>(&node);
    if (group == nullptr) {
        return row.links.child_count == 0U;
    }
    // `child_count` is the Group's total direct child count (a hidden child states no row but still protects the
    // parent's structure check), so compare it against the live child list; the walk below checks the visible rows.
    if (group->children().size() != row.links.child_count) {
        return false;
    }
    std::uint32_t cursor = index + 1U;
    for (const auto& child : group->children()) {
        if (!child->isVisible()) {
            continue; // an invisible child states no row (see bakeSubtree)
        }
        if (cursor >= row.links.end || cursor >= bake.nodes.size() || bake.nodes[cursor].get() != child.get()) {
            return false;
        }
        cursor = bake.rows[cursor].links.end;
    }
    return cursor == row.links.end;
}

} // namespace

ScenePublisher::ScenePublisher(vn::graphics::Scene& scene)
  : scene_(scene)
  , derived_cache_(std::make_unique<DerivedStreamCache>())
{}

ScenePublisher::~ScenePublisher() = default;

bool ScenePublisher::refreshObservedChanges(const std::span<const NodeId> changed_nodes) const
{
    if (content_bake_ == nullptr) {
        return false;
    }
    auto& rows = refresh_scratch_.rows;
    rows.clear();
    if (rows.capacity() < changed_nodes.size()) {
        rows.reserve(changed_nodes.size());
    }
    for (const NodeId node_id : changed_nodes) {
        const auto found = row_of_node_.find(nodeKey(node_id));
        if (found == nullptr) {
            return false; // a node hidden or removed under this root: rebuild the row set
        }
        const std::uint32_t index = *found;
        if (index >= content_bake_->rows.size() || index >= content_bake_->nodes.size() ||
            content_bake_->nodes[index] == nullptr || !content_bake_->nodes[index]->isVisible())
        {
            return false;
        }
        const Node* const changed = content_bake_->nodes[index].get();
        const Row&        row     = content_bake_->rows[index];
        const Node* const expected_parent =
            row.links.parent == RowLinks::kNoParent ? nullptr : content_bake_->nodes[row.links.parent].get();
        if (changed->parent() != expected_parent || !childRowsMatch(*content_bake_, index, *changed)) {
            return false;
        }
        rows.push_back(index);
    }
    return applyRowRefreshes(rows);
}

bool ScenePublisher::applyRowRefreshes(const std::span<const std::uint32_t> rows) const
{
    if (content_bake_ == nullptr) {
        return false;
    }
    refresh_scratch_.refold_rows.clear();
    refresh_scratch_.touched_rows.clear();
    if (refresh_scratch_.refold_rows.capacity() < rows.size()) {
        refresh_scratch_.refold_rows.reserve(rows.size());
    }
    if (refresh_scratch_.touched_rows.capacity() < rows.size()) {
        refresh_scratch_.touched_rows.reserve(rows.size());
    }

    RefreshMarks marks;
    for (const std::uint32_t index : rows) {
        if (!refreshRowInPlace(index, marks)) {
            return false;
        }
    }
    if (!refreshWorldOnlyLeaves(marks)) {
        return false;
    }
    resolveTopmostRefolds();
    commitTouchedRowEpochs();
    if (contentCompactionNeeded(*content_bake_)) {
        return false;
    }
    if (marks.selection_moved) {
        ++selection_generation_;
    }
    if (marks.content_moved) {
        ++content_generation_;
    }
    return true;
}

bool ScenePublisher::refreshRowInPlace(const std::uint32_t index, RefreshMarks& marks) const
{
    if (index >= content_bake_->rows.size() || index >= content_bake_->nodes.size() ||
        content_bake_->nodes[index] == nullptr)
    {
        return false;
    }
    // Remove the row's old buffer dependencies before re-reading: a geometry refresh may replace its immutable
    // description (and release the old buffers), and the watch table must never hold a stale raw buffer key.
    change_feed_.unwatchRow(index);
    bool             content_changed = false;
    const RowRefresh answer          = refreshRow(*content_bake_, index, derived_cache_.get(), &content_changed);
    if (answer == RowRefresh::RebuildTable) {
        return false;
    }
    watchGeometryRow(index);
    if (answer == RowRefresh::RefoldSubtree) {
        marks.selection_moved = true;
        refresh_scratch_.refold_rows.push_back(index);
    }
    if (content_changed) {
        marks.content_moved   = true;
        marks.selection_moved = true;
    }
    refresh_scratch_.touched_rows.push_back(index);
    return true;
}

bool ScenePublisher::refreshWorldOnlyLeaves(RefreshMarks& marks) const
{
    // A custom leaf that answers only in WORLD space must re-read its box when an ancestor placement moves; standard
    // leaves state their box in their own frame and need nothing. The flag keeps this O(1) for the normal tree.
    const std::size_t initial_refold_rows = refresh_scratch_.refold_rows.size();
    for (std::size_t position = 0U; position < initial_refold_rows; ++position) {
        const std::uint32_t index = refresh_scratch_.refold_rows[position];
        if (index >= content_bake_->rows.size() || !content_bake_->rows[index].resolved.contains_world_leaf) {
            continue;
        }
        const std::uint32_t end = content_bake_->rows[index].links.end;
        for (std::uint32_t leaf = index + 1U; leaf < end; ++leaf) {
            const Row& row = content_bake_->rows[leaf];
            if (row.own.body.world_box.has_value() && !row.own.body.local_box.has_value()) {
                if (!refreshRowInPlace(leaf, marks)) {
                    return false;
                }
            }
        }
    }
    return true;
}

void ScenePublisher::resolveTopmostRefolds() const
{
    auto& refold_rows = refresh_scratch_.refold_rows;
    std::sort(refold_rows.begin(), refold_rows.end());
    refold_rows.erase(std::unique(refold_rows.begin(), refold_rows.end()), refold_rows.end());
    for (const std::uint32_t index : refold_rows) {
        bool has_ancestor = false;
        for (std::uint32_t above = content_bake_->rows[index].links.parent; above != RowLinks::kNoParent;
             above = content_bake_->rows[above].links.parent) {
            if (std::binary_search(refold_rows.begin(), refold_rows.end(), above)) {
                has_ancestor = true;
                break;
            }
        }
        if (!has_ancestor) {
            (void)resolveSubtree(*content_bake_, index);
        }
    }
}

void ScenePublisher::commitTouchedRowEpochs() const
{
    auto& touched_rows = refresh_scratch_.touched_rows;
    std::sort(touched_rows.begin(), touched_rows.end());
    touched_rows.erase(std::unique(touched_rows.begin(), touched_rows.end()), touched_rows.end());
    for (const std::uint32_t index : touched_rows) {
        for (std::uint32_t current = index; current != RowLinks::kNoParent;
             current = content_bake_->rows[current].links.parent) {
            if (current < content_bake_->nodes.size() && content_bake_->nodes[current] != nullptr) {
                content_bake_->node_epochs[current] = content_bake_->nodes[current]->contentEpoch();
            }
        }
    }
}

DerivedStreamCache& ScenePublisher::derivedCache() const noexcept
{
    return *derived_cache_;
}

const SceneBake& ScenePublisher::liveRows() const
{
    return ensureRows();
}

DerivedStreamCache* ScenePublisher::cacheOf(const vn::graphics::Scene& scene) noexcept
{
    return scene.publisher_ != nullptr ? scene.publisher_->derived_cache_.get() : nullptr;
}

DerivedStreamCache* sceneDerivedCache(const vn::graphics::Scene& scene) noexcept
{
    return ScenePublisher::cacheOf(scene);
}

std::shared_ptr<const std::vector<vn::graphics::DrawItem>>
ScenePublisher::collectDrawItems(const vn::graphics::View& view) const
{
    // THE EMPTY ANSWER, SHARED rather than built: an empty scene asks for nothing, and paying an allocation for
    // "nothing" would make the cheap case the expensive one. A root that is no longer a ROOT is the same answer,
    // and the check runs BEFORE any cache lookup on purpose: a list built while the node was still this scene's
    // root must not answer for a scene that no longer draws it (see Scene::setRoot).
    //
    // NOT INSIDE AN EDIT BATCH: there the answer is the previous PUBLICATION (see snapshot), whatever the live flags
    // say - the batch holds every edit back, a root swap and a hide included, exactly as `publish()` reports it.
    if (edit_depth_ == 0 && (!scene_.visible_ || !scene_.hasRootedRoot() || !scene_.root_->isVisible())) {
        return noCommands();
    }

    // ONE SELECTION RULE. The content query answers from the SAME immutable publication a frame draws: the snapshot
    // is brought up to date (rows, boxes and the values a row carries) and `selectSnapshot` is THE view half - the
    // function the frame's source also runs. The direct walk (`selectFromBake` over the live rows) is gone, so a
    // rule change is one edit, not two (G1 / G5).
    //
    // INSIDE AN EDIT BATCH the answer is the previous publication, exactly as `publish()` reports it: one publication
    // per batch is the contract a frame rests on, and the content query says the same thing.
    const SceneSnapshotPtr current = snapshot();

    // The memo is the same `DrawListMemo` the frame's source uses, keyed by the publication's revision: a new
    // snapshot (an edit, a moved box, a value that moved) is a new key, so invalidation is the snapshot's own
    // rule rather than a second epoch to compare.
    const bool  memoising = content_frame_ != 0; // nothing is memoised until a frame is open (a caller drives it)
    if (memoising && content_memo_ == nullptr) {
        content_memo_ = std::make_unique<DrawListMemo>();
    }
    if (memoising) {
        if (DrawListMemo::Entry* hit = content_memo_->find(view.camera, view.viewport, view.layer_mask, current->revision)) {
            ++content_reuse_count_;
            hit->last_used_frame = content_frame_;
            return hit->commands;
        }
    }
    ++content_collect_count_;

    Selection selection = selectSnapshot(*current, view);
    // Into the shared list by MOVE: the selection's result is the only copy that ever exists.
    auto shared = std::make_shared<const std::vector<vn::graphics::DrawItem>>(std::move(selection.commands));
    if (memoising) {
        (void)content_memo_->store(view.camera, view.viewport, view.layer_mask, selection.viewport_used, current->revision, shared, content_frame_);
    }
    return shared;
}

std::shared_ptr<const vn::graphics::DrawBatchList> ScenePublisher::collectDrawBatches(const vn::graphics::View& view) const
{
    const SceneSnapshotPtr current = snapshot();
    if (current == nullptr) {
        return {};
    }
    return DrawBatchBake::build(*current, view);
}

vn::graphics::ScenePublishResult ScenePublisher::publish()
{
    // A BATCH HOLDS THE PUBLICATION BACK (see Scene::beginEdit): the previous snapshot stays the answer, so a frame that
    // lands mid-batch draws the state the batch started from - and the answer says which picture that is.
    if (edit_depth_ > 0) {
        return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::InsideBatch, published_snapshot_ };
    }

    // `snapshot` is the one builder: it brings the rows up to date, shares unchanged chunks with the previous
    // publication, and returns the cached value when nothing moved. Its revision is the publication id, so the
    // question "is this a new publication" is one comparison on the handle the caller already holds.
    const SceneSnapshotPtr published = snapshot();
    if (!published_snapshot_.valid() || published_snapshot_.revision() != published->revision) {
        published_snapshot_ = vn::graphics::SceneSnapshotRef{ published };
        return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::Posted, published_snapshot_ };
    }
    return vn::graphics::ScenePublishResult{ vn::graphics::ScenePublishStatus::Unchanged, published_snapshot_ };
}

const vn::graphics::SceneSnapshotRef& ScenePublisher::publishedSnapshot() const noexcept
{
    return published_snapshot_;
}

void ScenePublisher::beginEdit()
{
    // A COUNTER, not a flag: a helper that opens its own batch must compose with the caller's (see Scene::beginEdit).
    ++edit_depth_;
}

void ScenePublisher::endEdit()
{
    if (edit_depth_ > 0) {
        --edit_depth_;
    }
    // The version is NOT forced up here: nothing has been collected yet, so `bake_epoch_` may be behind the graph. The
    // next collection catches the published version up (see ensureRows) - and that collection is the one a frame's
    // publication reads, which is exactly where the whole batch has to be visible.
}

void ScenePublisher::setContentFrame(std::uint64_t frame)
{
    if (content_frame_ == frame) {
        return; // idempotent: every pass of a frame may announce the same token
    }
    const std::uint64_t previous = content_frame_;
    content_frame_               = frame;
    if (content_memo_ == nullptr) {
        return;
    }
    // ONE FRAME OF GRACE, then the entry goes (see DrawListMemo::beginFrame): this is what replaced "clear everything at
    // every frame boundary" - a list is kept while some view keeps asking for it.
    content_memo_->beginFrame(previous);
}

void ScenePublisher::invalidateContent()
{
    if (scene_.root_ != nullptr) {
        // ONE WHOLE-SUBTREE SIGNAL, not one node id per node: the shared node stamps are reset once in a single
        // iterative pass (no ancestor re-walk, no N observer notifications, no inbox sort), and every observer of the
        // root receives one invalidation flag whose next publication rebuilds once.
        scene_.root_->invalidateSubtree();
    }
}

SceneSnapshotPtr ScenePublisher::snapshot() const
{
    // INSIDE AN EDIT BATCH THE ANSWER IS THE PREVIOUS PUBLICATION - one value, the one `publish()` answers
    // `InsideBatch` with - so a query, a frame source and a frame agree on "the state the batch started from" no matter
    // what the batch has edited so far. Building from the live rows here used to let a clear or a
    // root swap inside the batch discard the cache, and the query then answered the half-edited tree.
    if (edit_depth_ > 0) {
        return published_snapshot_.valid() ? published_snapshot_.published() : emptyPublication();
    }

    // Ensuring the rows is what makes the answer CURRENT: the build is keyed by the version, and the refresh is what
    // notices a box or material value that moved under it. The version compared is the PUBLISHED one, and that is
    // what keeps the edit batch's promise: it only advances outside a batch (see ensureRows).
    const SceneBake&  rows    = ensureRows();
    const RowsVersion version = published_version_;

    const SceneSnapshotPtr& cached = publication_cache_;
    if (cached != nullptr && cached->version == version) {
        return cached; // nothing moved: the previous publication is still the answer
    }

    SceneSnapshotPtr published = makeSceneSnapshot(rows, version, cached, rows.dirtyChunkFlags());
    content_bake_->clearDirtyRows();
    publication_cache_ = published;
    return published;
}

const SceneBake& ScenePublisher::ensureRows() const
{
    if (!scene_.visible_ || !scene_.hasRootedRoot() || !scene_.root_->isVisible()) {
        return resetToEmpty();
    }

    const Node&         root       = *scene_.root_;
    const std::uint64_t root_epoch = root.contentEpoch();
    RowsRefresh         refresh    = RowsRefresh::None;

    if (content_bake_ == nullptr || baked_root_ != root.id()) {
        rebuildRows(root_epoch);
        refresh = RowsRefresh::Rebuilt;
    }
    else {
        refresh = refreshFromChangeFeed(root_epoch);
        if (refresh != RowsRefresh::Rebuilt) {
            refoldSceneOpacity();
        }
    }

    if (refresh == RowsRefresh::Rebuilt) {
        rebuildBufferWatches();
    }
    else {
        if (change_feed_.takeValueChange()) {
            bool selection_changed = false;
            if (refreshValues(*content_bake_, &selection_changed) > 0U) {
                ++value_generation_;
                ++content_generation_;
                if (selection_changed) {
                    ++selection_generation_;
                }
            }
        }
        if (change_feed_.takeMovedRows(refresh_scratch_.moved_rows) &&
            refreshBoxes(*content_bake_, refresh_scratch_.moved_rows, derived_cache_.get()) > 0U)
        {
            ++box_generation_;
            ++selection_generation_;
        }
    }

    // Outside an edit batch a live row change is published at once. During a batch a geometric query may have
    // refreshed the rows; comparing the published version's visible-row generations catches that up without
    // republishing on an epoch-only change (an edit wholly inside a hidden subtree changes no row).
    if (edit_depth_ == 0 && rowsVersionMoved(published_version_)) {
        published_version_ = currentRowsVersion();
    }
    return *content_bake_;
}

ScenePublisher::RowsRefresh ScenePublisher::refreshFromChangeFeed(const std::uint64_t root_epoch) const
{
    SceneChangeFeed::NodeChangeFlags changes;
    change_feed_.takeNodeChanges(refresh_scratch_.changed_nodes, changes);
    if (changes.overflowed || changes.subtree_invalidated) {
        // The inbox lost ids or an explicit whole-subtree invalidation landed: rebuild once from the live graph
        // instead of guessing which edits survived.
        rebuildRows(root_epoch);
        return RowsRefresh::Rebuilt;
    }
    if (!refresh_scratch_.changed_nodes.empty()) {
        if (!refreshObservedChanges(refresh_scratch_.changed_nodes)) {
            rebuildRows(root_epoch);
            return RowsRefresh::Rebuilt;
        }
        bake_epoch_ = root_epoch;
        ++content_bake_count_;
        return RowsRefresh::Refreshed;
    }
    if (bake_epoch_ == root_epoch) {
        return RowsRefresh::None;
    }
    if (changes.hidden_subtree) {
        // Only hidden-subtree edits advanced the root clock: no published row can name them, so the table stays
        // current and only the epoch acknowledgement moves.
        bake_epoch_ = root_epoch;
        return RowsRefresh::None;
    }
    if (!refreshChangedRows()) {
        rebuildRows(root_epoch);
        return RowsRefresh::Rebuilt;
    }
    bake_epoch_ = root_epoch;
    ++content_bake_count_;
    return RowsRefresh::Refreshed;
}

void ScenePublisher::refoldSceneOpacity() const
{
    // Scene opacity is the root fold's parent input, not a table-structure change: re-fold in place.
    if (content_bake_->parent_opacity == scene_.opacity_) {
        return;
    }
    content_bake_->parent_opacity = scene_.opacity_;
    if (!content_bake_->rows.empty() && resolveSubtree(*content_bake_, 0U) > 0U) {
        ++selection_generation_;
    }
}

const SceneBake& ScenePublisher::resetToEmpty() const
{
    if (content_bake_ == nullptr) {
        content_bake_ = std::make_unique<SceneBake>();
    }
    if (content_bake_->rows.empty() && content_bake_->nodes.empty() && baked_root_.isNull()) {
        published_version_ = currentRowsVersion();
        return *content_bake_; // already the empty table: a hidden scene's steady query stays free
    }
    change_feed_.reset();
    row_of_node_.clear();
    content_bake_->rows.clear();
    content_bake_->nodes.clear();
    content_bake_->node_epochs.clear();
    content_bake_->content = SceneContent{};
    content_bake_->material_slots.clear();
    content_bake_->program_slots.clear();
    content_bake_->live_draw_slots   = 0U;
    content_bake_->wasted_draw_slots = 0U;
    content_bake_->clearDirtyRows();
    publication_cache_.reset();
    ++table_generation_;
    ++selection_generation_;
    ++content_generation_;
    baked_root_ = NodeId{};
    bake_epoch_ = 0U;
    published_version_ = currentRowsVersion();
    return *content_bake_;
}

RowsVersion ScenePublisher::currentRowsVersion() const noexcept
{
    return RowsVersion{ table_generation_, bake_epoch_, box_generation_, value_generation_, selection_generation_,
                        content_generation_ };
}

bool ScenePublisher::rowsVersionMoved(const RowsVersion& before) const noexcept
{
    return table_generation_ != before.table || box_generation_ != before.boxes ||
           value_generation_ != before.values || selection_generation_ != before.selection ||
           content_generation_ != before.content;
}

ScenePublisher::GraphScan ScenePublisher::rowsStillMatchTheGraph() const
{
    GraphScan scan;
    // THE TABLE'S ROOT is not re-checked here: `ensureRows` owns that answer (`baked_root_`), so
    // this scan only asks whether the SHAPE below that root still lines up with the graph.
    if (content_bake_ == nullptr || content_bake_->rows.empty() ||
        content_bake_->nodes.size() != content_bake_->rows.size() ||
        content_bake_->node_epochs.size() != content_bake_->rows.size()) {
        return scan;
    }

    scan.matches = true;
    for (std::uint32_t index = 0; index < content_bake_->rows.size(); ++index) {
        const Row&  row  = content_bake_->rows[index];
        const Node* node = content_bake_->nodes[index].get();
        if (node == nullptr || node->id() != row.identity || !node->isVisible()) {
            scan.matches = false;
            break;
        }
        const Node* expected_parent =
            row.links.parent == RowLinks::kNoParent ? nullptr : content_bake_->nodes[row.links.parent].get();
        if (node->parent() != expected_parent) {
            scan.matches = false;
            break;
        }
        // The row table's walk order IS the child order: the same check the inbox path runs catches a reorder or
        // a same-count child swap, which no child count can see (and which the hot path must not accept).
        if (!childRowsMatch(*content_bake_, index, *node)) {
            scan.matches = false;
            break;
        }
        if (node->contentEpoch() != content_bake_->node_epochs[index]) {
            scan.changed.push_back(index);
        }
    }
    if (!scan.matches) {
        scan.changed.clear(); // a partial list would invite a caller to use it against a shape it does not describe
    }
    return scan;
}

bool ScenePublisher::refreshChangedRows() const
{
    const GraphScan scan = rowsStillMatchTheGraph();
    if (!scan.matches) {
        return false;
    }
    if (scan.changed.empty()) {
        return true; // shapes line up and no row's own epoch moved: the table is already current
    }
    return applyRowRefreshes(scan.changed);
}

void ScenePublisher::watchGeometryRow(const std::uint32_t index) const
{
    if (content_bake_ == nullptr || index >= content_bake_->rows.size()) {
        return;
    }
    const Row& row = content_bake_->rows[index];
    if (row.own.body.geometry_slot == kNoGeometrySlot) {
        return;
    }
    const GeometrySlot& slot = content_bake_->content.geometries.at(row.own.body.geometry_slot);
    if (slot.description != nullptr) {
        change_feed_.watchRow(index, *slot.description);
    }
}

void ScenePublisher::rebuildBufferWatches() const
{
    change_feed_.beginWatchingRows(content_bake_ != nullptr ? content_bake_->rows.size() : 0U);
    if (content_bake_ == nullptr) {
        return;
    }
    for (std::size_t index = 0U; index < content_bake_->rows.size(); ++index) {
        watchGeometryRow(static_cast<std::uint32_t>(index));
    }
}

void ScenePublisher::rebuildRows(const std::uint64_t root_epoch) const
{
    ++table_generation_;
    ++selection_generation_;
    ++content_generation_;
    baked_root_ = scene_.root_->id();
    change_feed_.observe(scene_.root_);
    if (content_bake_ == nullptr) {
        content_bake_ = std::make_unique<SceneBake>();
    }
    // buildRows clears the row/node fields while preserving their capacities and the serial counter carried across
    // rebuilds (see SceneBake::next_serial); a structural rebuild no longer throws away a 500k-row allocation.
    buildRows(scene_.root_, *content_bake_, scene_.opacity_, derived_cache_.get());
    row_of_node_.clear();
    row_of_node_.reserve(content_bake_->rows.size());
    for (std::size_t index = 0; index < content_bake_->rows.size(); ++index) {
        (void)row_of_node_.insertOrAssign(nodeKey(content_bake_->rows[index].identity), static_cast<std::uint32_t>(index));
    }
    // The rebuild just read every node and value: pending inbox/value facts are stale by construction (a stale id for
    // a node the new table no longer holds would otherwise force a second rebuild on the next collect).
    change_feed_.syncAfterRebuild();
    bake_epoch_ = root_epoch;
    ++content_bake_count_;
}

std::uint64_t ScenePublisher::collectCount() const noexcept
{
    return content_collect_count_;
}

std::uint64_t ScenePublisher::reuseCount() const noexcept
{
    return content_reuse_count_;
}

std::uint64_t ScenePublisher::bakeCount() const noexcept
{
    return content_bake_count_;
}

} // namespace detail

VN_GRAPHICS_NS_END
