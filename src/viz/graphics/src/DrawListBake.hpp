#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <vine/SmallVector.hpp>

#include <vine/graphics/View.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>

#include <vine/graphics/graphics_global.hpp>

#include "FlatIndex.hpp"
#include "Frustum.hpp"
#include "SceneContent.hpp"

VN_GRAPHICS_NS_BEGIN

using vn::geom::spatial::Aabbd;
using vn::math::Mat4d;

namespace detail
{

class DerivedStreamCache;

/**
 * @brief The facts the FOLD resolves for one row: what the row draws with, and what its children inherit from it.
 *
 * @details
 * - IT IS ONE VALUE BECAUSE IT MOVES AS ONE. A node's edit re-derives its whole subtree in this same step, so a
 *   publication has to ask "did any resolved fact move", not "did these nine fields move": storing this value is the
 *   only way the resolved side is written (`storeResolved`), and it moves `Row::resolved_serial` when it changes -
 *   which is what makes "this chunk is still the same picture" one comparison (see `SceneSnapshot`).
 * - THE STATE / MATERIAL / PROGRAM ARE HERE FOR EVERY ROW, not only for the rows that draw: they are what a re-fold
 *   below this row starts from (see `resolveSubtree`), so a container that stored nothing would reset its whole
 *   subtree to the defaults - the edit path's second, hidden rule (design `graphics-frame-pipeline.md` §3.3 F2).
 * - `local_box` covers both halves of one fact: a leaf's own bound (as its node states it) IS its folded box, so a
 *   leaf and a container do not need two spells of "this subtree's extent".
 * - EQUALITY IS DEFAULTED, FIELD FOR FIELD: the comparison is the definition of "the fold produced the same row
 *   again", so it must cover everything. A hand-written list is a list somebody forgets to extend; a defaulted one
 *   cannot fall out of step with the fields.
 */
struct ResolvedRow {
    /// This row's placement accumulated from the root; a per-view row is re-placed by the select.
    Mat4d world{};
    /// The placement accumulated ABOVE this row: a per-view placement composes with this, never with `world`.
    Mat4d parent_world{};
    float opacity{ 1.0F };
    std::uint32_t layers{ kDefaultLayer };
    std::int32_t draw_order{ 0 };
    RenderState state{};
    /// The content-table slot of this row's inherited material (0 = engine default / no material).
    std::uint32_t material_slot{ 0 };
    /// The content-table slot of this row's inherited program (0 = no program).
    std::uint32_t program_slot{ 0 };
    /// This subtree's box in this row's OWN frame (the frame `local` consumes): a leaf's own bounds, or the union of
    /// its children's boxes placed by their `local`. For a per-view row it does NOT cover the orientations the
    /// placement may choose - that bound is in the PARENT frame, see world_box.
    Aabbd local_box{};
    /// This subtree's box in world space, CONSERVATIVE for every view: what the frustum test reads.
    ///
    /// A per-view row folds `placement->conservativeParentBox(local_box)` through `parent_world`, so the box covers
    /// every orientation the placement can take - the cull above it therefore does not depend on the camera.
    Aabbd world_box{};
    /// OR of the resolved layers of this subtree.
    std::uint32_t layers_union{ 0U };
    /// This row or an ancestor resolves its placement per view: the select re-places the subtree from the view rather
    /// than reading `world`.
    bool view_dependent{ false };
    /// The subtree has NO view-independent bound, so a caller must not cull it (nor any ancestor, whose box was built
    /// from this one). Two causes: a per-view placement that can grow without a finite limit (screen scaling with no
    /// finite maximum), and a leaf that states no box at all.
    bool unbounded{ false };
    /// At least one leaf below this row answers only in WORLD space (a custom Geometry subclass); moving an ancestor
    /// must re-read that leaf's own bound before the fold converts it.
    bool contains_world_leaf{ false };

    /**
     * @brief Whether @p other is the same answer, field for field.
     *
     * @details
     * - Defaulted on purpose: this comparison IS the definition of "the fold changed nothing", so every field must
     *   take part. A hand-written version needs a note telling the next author to extend it; a defaulted one cannot
     *   fall out of step with the fields.
     *
     * @param other The value to compare against.
     * @return true when every field is equal.
     */
    bool operator==(const ResolvedRow& other) const noexcept = default;
};

/**
 * @brief WHERE ONE ROW SITS in the walk-ordered table: its parent, the end of its subtree, and its child count.
 *
 * @details
 * - THE TABLE IS THE STRUCTURE. The rows are in walk order (a row is followed by its own subtree), so these three
 *   numbers are everything a reader needs: the fold walks a child range, a select jumps to `end` to skip a pruned
 *   subtree, and nothing keeps a node map on the side.
 * - Equality is defaulted: a publication compares it to know a row's PLACE did not move (see `makeSceneSnapshot`).
 */
struct RowLinks {
    /// The parent value meaning "this row has no parent" (the table's first row).
    inline static constexpr std::uint32_t kNoParent = 0xFFFFFFFFU;

    /// 0-based row index of the parent, or `kNoParent` for the table's first row.
    std::uint32_t parent{ kNoParent };
    std::uint32_t end{ 0 };         ///< One past this row's subtree: the index a walk continues at after it.
    std::uint32_t child_count{ 0 }; ///< Direct `Group::children()` count (invisible children state no row but still count).

    bool operator==(const RowLinks& other) const noexcept = default;
};

/**
 * @brief WHAT A ROW'S NODE STATES: the fold's input, read once and never asked again.
 *
 * @details
 * - IT IS ONE VALUE BECAUSE IT IS READ IN ONE PASS. `readRowOwn` builds it from a node and the row takes it as it is,
 *   so a field added here can never survive an edit because somebody forgot to extend a reset list.
 * - IT IS TWO NAMED GROUPS FOR READABILITY: `fold` is the placement and fold input, `body` is the content the row
 *   names. Both groups compare through defaulted equality; a change in either is now representable in the value row
 *   (slots and ranges), so `refreshRow()` answers `RefoldSubtree` rather than rebuilding the table. The only
 *   `RebuildTable` answer is a row index that no longer names a source row.
 * - THE CONTENT VALUES LIVE IN `SceneContent`: geometry, material and program descriptions are taken once into the
 *   bake's immutable content tables, so nothing downstream has to ask a live object for its values on a thread that
 *   does not own it (see `.ai/design/graphics-threading.md`).
 */
struct RowOwn {
    /**
     * @brief The own facts a RE-FOLD re-derives from values alone (see RowRefresh::RefoldSubtree).
     *
     * The placement, the opacity, the layer and draw-order declarations and the view placement all feed the top-down
     * fold, so `resolveSubtree` reaches the same answer from them as a rebuilt table would.
     */
    struct Fold {
        Mat4d                        local{};       ///< Placement in the parent's frame (this node's own transform).
        float                        opacity{ 1.0F }; ///< This node's own multiplier, not the folded value.
        std::optional<std::uint32_t> layers{};      ///< The declaration this node states, or nullopt to inherit.
        std::optional<int>           draw_order{};  ///< The order this node declares, or nullopt to inherit.
        /// The per-view half of the placement, or null when the row is placed by `local` alone.
        ///
        /// A VALUE (see ViewPlacement): the select resolves it from the view it is drawing, which is what lets a side
        /// that owns no node draw a billboard without a graph walk. ITS IDENTITY IS PART OF THIS GROUP'S EQUALITY (`G4`):
        /// an unchanged node answers the same object (see Node::viewPlacement), so two rows comparing
        /// equal here would read the same placement from the select - which the fold's own answer cannot say, because
        /// two placements can fold to the same box.
        sptr<const ViewPlacement> placement{};

        bool operator==(const Fold& other) const noexcept = default;
    };

    /**
     * @brief The own content facts the row names: inherited state/material/program slots, own bounds and geometry
     *        slot/range. A body change is value-encoded and re-folds the row's subtree in place.
     */
    struct Body {
        /// A StateNode's contribution is meaningful (see `state`).
        bool owns_state{ false };
        /// The render state this node contributes; merged into the inherited one when `owns_state`.
        RenderState state{};
        /// The material this node names as a slot into SceneContent::materials (0 = inherit/none).
        std::uint32_t material_slot{ 0 };
        /// The program this node names as a slot into SceneContent::programs (0 = inherit/none).
        std::uint32_t program_slot{ 0 };
        /// The leaf's own bound as the NODE states it, in the leaf's OWN frame, when it can answer there.
        std::optional<Aabbd> local_box{};
        /// The leaf's own bound in world space, for leaves that can only answer in world space.
        std::optional<Aabbd> world_box{};
        /// The node states no box that can be trusted: the fold marks this subtree (and every ancestor) unbounded.
        bool unbounded{ false };
        /// The leaf's index into SceneContent::geometries, or kNoGeometrySlot for a container/non-geometry leaf.
        std::uint32_t geometry_slot{ kNoGeometrySlot };
        /// The range of primitive bindings in SceneContent::draws this leaf owns.
        std::uint32_t draw_begin{ 0 };
        std::uint32_t draw_count{ 0 };

        bool operator==(const Body& other) const noexcept = default;
    };

    Fold fold{};
    Body body{};

    bool operator==(const RowOwn& other) const noexcept = default;
};

/**
 * @brief ONE ROW OF A DRAW LIST: its identity, where it sits, what its node states, and what the fold resolved.
 *
 * @details
 * - THE THREE PARTS ARE THE THREE QUESTIONS A ROW ANSWERS: `links` says where it is in the table, `own` is the fold's
 *   INPUT (what the node states, in the form the select reads) and `resolved` is the fold's OUTPUT (what the select
 *   reads, and what a re-fold below this row starts from - see ResolvedRow).
 * - THE FOLD IS THE RESOLVED SIDE'S ONLY WRITER, through `storeResolved`. Nothing else may write `resolved`, which is
 *   what makes the serial below truthful.
 * - `identity` is the node id the table keys by, kept separately so a producer that has no object at all can still
 *   name what it mirrors.
 * - `resolved_serial` changes IF AND ONLY IF `resolved` did, so a publication can ask "is this row still the picture
 *   I published" with one comparison (see `SceneSnapshot`). A node's epoch cannot answer that: announcing an edit
 *   increments the edited node's and its ANCESTORS' counters (`Node::announceContentChange`), never its descendants',
 *   while an edit re-folds the whole subtree below it.
 */
struct Row {
    NodeId        identity{};
    RowLinks      links{};
    RowOwn        own{};
    ResolvedRow   resolved{};
    std::uint64_t resolved_serial{ 0 };

    /// Whether every published fact of two rows is equal (the snapshot chunk-sharing test).
    bool operator==(const Row& other) const noexcept = default;
};

/// Rows per snapshot chunk. The bake and the snapshot share the constant so dirty-row tracking names the same unit.
inline constexpr std::size_t kSnapshotRowsPerChunk = 32U;

/**
 * @brief THE ROW TABLE of one scene: every node's own facts in walk order, plus the bookkeeping the incremental edit
 *   path needs.
 *
 * @details
 * - WHY IT IS SHARED. `Scene` builds the rows by walking the live graph; a producer that was handed VALUES re-folds
 *   the same rows (see `.ai/design/graphics-threading.md`). Both must run the SAME fold, so the row type, the build
 *   and the passes over it live in one place (`DrawListBake.cpp`) instead of in two implementations that would drift.
 * - WHY AN ARRAY AND NOT A MAP. The build and the select are driven by the same order (children in order, invisible
 *   subtrees pruned), so the cursor IS the identity: no node-keyed map, no hashing. `RowLinks::end` keeps that
 *   alignment when a view prunes a subtree - the select jumps straight past it.
 * - WHAT IS NOT HERE. Anything a camera decides: the frustum test, the sort key, the final list. Nor anything a
 *   PUBLICATION decides: the last snapshot and its version belong to the publisher (see `ScenePublisher`), so a
 *   table cannot disagree with itself about which publication it is current with.
 * - LIFETIME. Rows name content by slot index; `SceneContent` owns the immutable descriptions and the live geometry
 *   leases, so a snapshot and the bake never share mutable content values. The table is dropped when the graph
 *   announces a structural change or the scene invalidates.
 * - WHAT IS CONTENT-SIDE ONLY. `nodes` / `node_epochs` are the build's record of which node each row came from and
 *   when it was read, used by `refreshRow` and `refreshBoxes` (a byte edit moves a buffer's revision, and the feed's
 *   watch table names exactly the rows whose boxes must be re-read). They are NOT part of the draw list: a published
 *   snapshot drops them, which is why nothing in the fold or the select reads a node.
 * - `live_draw_slots` / `wasted_draw_slots` witness the content-table budget. Re-resolving a geometry with the same
 *   primitive count rewrites its existing draw range copy-on-write; a primitive-count change appends a new range and
 *   records the orphaned one, and the publisher rebuilds the table when the orphaned share exceeds a bound.
 */
struct SceneBake {
    std::vector<Row> rows{};

    /// One per row: the node the row was read from, held for the table's lifetime like the content a row names.
    /// Content side only (a snapshot drops it).
    std::vector<sptr<Node>> nodes{};
    /// One per row: the node's content epoch when its own facts were read (see refreshRow). Content side only.
    std::vector<std::uint64_t> node_epochs{};

    /// Opacity accumulated ABOVE the table's first row (the scene's own).
    float parent_opacity{ 1.0F };

    /// The counter the rows' `resolved_serial`s are drawn from. CARRIED across a full rebuild (see
    /// `ScenePublisher::ensureRows`): a fresh table that started over at 1 would hand a row a number a previous
    /// publication already used for a different value, and the share test would serve that different value.
    std::uint64_t next_serial{ 1 };

    /// The immutable-content tables this bake currently references (chunks are shared with published snapshots).
    SceneContent content{};
    /// Identity dedup indexes for content slots; content-side build/refresh bookkeeping only (a snapshot drops them).
    FlatIndex<const void*, std::uint32_t, std::hash<const void*>> material_slots{};
    FlatIndex<const void*, std::uint32_t, std::hash<const void*>> program_slots{};

    /// Live primitive-binding slots referenced by the geometry rows (sum of `RowOwn::Body::draw_count`).
    std::size_t live_draw_slots{ 0 };
    /// Primitive-binding slots orphaned by a geometry shape-count change since the last rebuild (compaction trigger).
    std::size_t wasted_draw_slots{ 0 };

    /// Indices of the chunks touched since the last snapshot publication (used to clear their flags without a full
    /// scan). A row write marks its fixed-size chunk; `makeSceneSnapshot` copies only marked chunks and shares the
    /// rest, so an edit costs O(changed chunks) instead of O(rows).
    std::vector<std::uint32_t> dirty_chunks{};
    /// One byte per chunk: whether that chunk was touched since the last publication (`dirty_chunks` is its index).
    std::vector<std::uint8_t> dirty_chunk_flags{};

    /** @brief Marks the fixed-size snapshot chunk containing @p index as changed. */
    void markRowDirty(std::uint32_t index) noexcept;
    /** @brief Marks every chunk changed (a fresh build). */
    void markAllRowsDirty() noexcept;
    /** @brief Clears the dirty set after a snapshot consumed it. */
    void clearDirtyRows() noexcept;
    /** @brief Gets one flag per chunk: non-zero when that chunk was touched since the last publication. */
    std::span<const std::uint8_t> dirtyChunkFlags() const noexcept
    {
        return dirty_chunk_flags;
    }
};

/**
 * @brief Builds a draw list's rows from a graph: every node's OWN facts, then one fold over them.
 *
 * @details
 * - It is the ONLY code that reads a graph for a draw list, and it runs on the thread that owns that graph. What it
 *   writes is values; a side that owns no graph takes them as they are (see makeSceneSnapshot).
 * - Invisible subtrees produce no rows at all: the walk skipped them before, and a row that can never be drawn is
 *   memory nobody reads.
 * - A node that DECLARES a per-view placement answers `viewPlacement()`; the value goes on the row, and the select
 *   resolves it from the view it is drawing (see ViewPlacement). No run is handed back to a graph walk, so a
 *   snapshot (which owns no node) draws a billboard exactly like content does.
 *
 * @param root    Subtree root to build (kept by the table so every row's content stays owned).
 * @param bake    Receives the rows (its previous contents are dropped).
 * @param opacity Opacity accumulated above @p root (the scene's own).
 * @param cache   Optional scene-owned derived cache consulted for Geometry leaf bounds; null keeps per-leaf calls.
 */
void buildRows(const sptr<Node>& root, SceneBake& bake, float opacity = 1.0F, DerivedStreamCache* cache = nullptr);

/**
 * @brief Re-resolves ONE row's subtree: the one fold, run by the build once and by a producer on every edit.
 *
 * @details
 * - Top-down it recomputes the accumulated placement and the folded values from the own facts; bottom-up it
 *   recomputes each row's local and world boxes and its subtree layer union. Only the subtree of @p index is
 *   touched, which is what makes a joint edit cost the joint's subtree instead of the whole graph.
 * - THE CHAIN ABOVE is re-derived too, one row each: a box is a UNION, so the row just re-folded is part of every
 *   ancestor's box. Skipping that leaves a box that still says the subtree is where it was, and a cull then prunes
 *   content that moved INTO view - the object silently disappears.
 * - The boxes are values (`RowOwn::Body::local_box` for a leaf, the children's union for a container), so a fold never
 *   asks a node: a producer that owns no node re-folds exactly what content does.
 *
 * @param bake  The table containing @p index.
 * @param index The row to fold (with its subtree).
 * @return How many rows were re-resolved (0 when the row cannot be folded from values).
 */
std::uint32_t resolveSubtree(SceneBake& bake, std::uint32_t index);

/**
 * @brief Re-reads the own boxes of @p rows and folds the ancestors' boxes.
 *
 * @details
 * - Byte content does not travel as a delta (see the design): a writer announces it on the buffer, the publisher's
 *   buffer-watch dependency table names the leaf rows that read it, and this step re-reads only those leaves. This is
 *   the ONE step that still needs the content's thread, never a read inside the select.
 * - Only boxes are recomputed (plus the placement transform), and only for the leaves whose answer MOVED: a streaming
 *   buffer costs its own chain, and a collection over unchanged boxes folds nothing at all. The chains of several
 *   changed leaves are deduped and folded deepest-first, because in walk order a child always sits after its parent.
 * - A SNAPSHOT has no nodes, so it does not refresh: its boxes are the publication's until a box delta exists.
 *
 * @param bake  The table to refresh.
 * @param rows  Leaf row indices whose watched buffer moved (deduplicated by the caller).
 * @param cache Optional scene-owned derived cache consulted for Geometry leaf bounds; null keeps per-leaf calls.
 * @return How many rows' own box actually changed (0 when nothing moved, in which case nothing was folded).
 */
std::uint32_t refreshBoxes(SceneBake& bake, std::span<const std::uint32_t> rows, DerivedStreamCache* cache = nullptr);

/**
 * @brief Re-reads every leaf box in @p bake (standalone tables and tests; production passes the affected rows).
 *
 * @param bake  The table to refresh.
 * @param cache Optional scene-owned derived cache consulted for Geometry leaf bounds; null keeps per-leaf calls.
 * @return How many rows' own box actually changed.
 */
std::uint32_t refreshBoxes(SceneBake& bake, DerivedStreamCache* cache = nullptr);

/**
 * @brief Re-takes the content-table material/program descriptions and answers how many slots actually moved.
 *
 * @details
 * - THE TWO CONTENT FACTS THE GRAPH EPOCH CANNOT SEE. A geometry's shape, a node's placement and WHICH program or
 *   material a node names all change through a mutator that announces itself (`Node::announceContentChange`), which
 *   is what the epoch counts. A material's values and a program's stages are edited through LIVE OBJECTS
 *   (`Material::setXxx` / `ShaderProgram::replaceStages`) - no node is touched, so no epoch moves, and a list memoised
 *   on that epoch would keep drawing the old values forever.
 * - SO THIS IS THE PUBLISH BOUNDARY FOR VALUES: the content side (the only thread that may read the objects) walks
 *   the `SceneContent` material and program slots, re-takes their immutable descriptions, and replaces only a slot
 *   whose description moved (copy-on-write chunk). Rows are not visited or copied; an old snapshot keeps its old
 *   content chunks.
 * - An alpha-mode change also moves `selection_revision`, because it changes the opaque/transparent classification;
 *   any other value edit rebinds the content table and keeps the batch selection payload.
 *
 * @param bake              The table to refresh; its content slots are edited copy-on-write.
 * @param selection_changed Receives whether a material alpha mode moved, which changes transparent sorting and
 *                          therefore invalidates selection data; optional.
 * @return How many content slots' values changed (0 when nothing moved).
 */
std::uint32_t refreshValues(SceneBake& bake, bool* selection_changed = nullptr);

/**
 * @brief Answers whether orphaned content-table slots have grown past their compaction bound.
 *
 * @details
 * - A geometry re-resolves its draw range in place when its primitive count matches, but a primitive-count change
 *   appends a new range and every newly named material/program appends a slot. The table stays bounded by rebuilding
 *   the whole row table when the orphaned draw ranges or the material/program slot tables grow past twice the live
 *   upper bound (`live_draw_slots + rows` bounds both: every draw binding names at most one material/program, and every
 *   row's own state names at most one).
 *
 * @param bake The table to inspect.
 * @return true when the publisher should rebuild the table to reclaim dead slots.
 */
bool contentCompactionNeeded(const SceneBake& bake) noexcept;

/**
 * @brief What re-reading one row's own facts found, and therefore what the table needs.
 *
 * @details
 * - The three answers are the three costs: nothing, one subtree re-folded, or a rebuilt table. Body changes are
 *   representable in the value row (slots/range indices) and return `RefoldSubtree`; `RebuildTable` is the defensive
 *   answer for a row index that no longer names a source row (a caller that validated the row never sees it).
 */
enum class RowRefresh
{
    NoChange,      ///< The row's own facts are the same (an ancestor's epoch moved, nothing below did).
    RefoldSubtree, ///< The own values or content slots moved; the fold re-derives this row's subtree in place.
    RebuildTable   ///< The row index does not name a valid source row; the caller must rebuild from the graph.
};

/**
 * @brief Re-reads one row's own facts from the node the table recorded, for the incremental edit path.
 *
 * @details
 * - IT READS THE NODE THE TABLE KNOWS (`bake.nodes[index]`), never one handed in beside an index: the row and its
 *   source cannot disagree, so there is no "wrong node" answer to defend against.
 * - It never touches `links` or `resolved`: the structure is the caller's to rebuild when it changes, and the
 *   resolved side is the fold's to write (see `resolveSubtree`).
 * - A content-table mutation (a new material/program slot or a replaced geometry slot/draw range) sets
 *   @p content_changed so the publisher moves `content_revision` (and selection revision when the geometry recipe
 *   changed) even when the row's own placement/body index compares equal.
 *
 * @param bake            The table to refresh.
 * @param index           The row to refresh.
 * @param cache           Optional scene-owned derived cache consulted for Geometry leaf bounds; null keeps per-leaf calls.
 * @param content_changed Receives whether a content-table slot/range changed; optional.
 * @return What the caller has to do (see RowRefresh).
 */
RowRefresh refreshRow(SceneBake& bake, std::uint32_t index, DerivedStreamCache* cache = nullptr, bool* content_changed = nullptr);

/**
 * @brief ONE command's place in the order a frame draws it: THE total order `sortCollected` sorts by.
 *
 * @details
 * - A VALUE, compared field by field, in the order the fields are declared - so "why is this drawn before that"
 *   is answered by reading the struct (`G4` / `G11`):
 *   1. @ref draw_order - the content's own declaration (`Node::setDrawOrder`); a higher value is drawn later.
 *   2. @ref layer - the SMALLEST layer index the row belongs to (`Node::setLayers`): a pass that selects several
 *      layers still has one deterministic order among them.
 *   3. @ref transparent - the opaque segment first, the transparent segment after it.
 *   4. @ref depth - CAMERA-SPACE depth of the representative point, quantized: front-to-back for the opaque segment,
 *      back-to-front for the transparent one.
 *   5. @ref tie - the row index in the publication and the primitive index inside it: the last key exists so the
 *      order is TOTAL, not merely stable - any permutation of the same commands sorts to the same list (`R17`, `T9`).
 * - THE REPRESENTATIVE POINT is the world box CENTER when the row has a box, and the node's origin only when it has
 *   none: a mesh whose vertices sit far from its local origin (CAD parts, baked world coordinates) would otherwise
 *   sort by a point that is not on it - the defect `.ai/bugs/graphics-transparent-sort-uses-origin.md` records.
 * - DEPTH IS CAMERA-SPACE, not a Euclidean distance: the sort then agrees with the rasterized depth at the edge of
 *   the field of view, where the two disagree about "which is in front". It is quantized (see @ref kDepthStep) so
 *   that two runs on different machines break ties the same way.
 * - This is still an OBJECT-LEVEL approximation: it does not order self-intersections, non-convex meshes or
 *   concentric shells; content that needs more states it with `setDrawOrder` or splits its geometry
 *   (see `graphics-scene.md` N10).
 */
struct SortKey {
    std::int32_t  draw_order{ 0 };      ///< Declared draw order; a higher value is drawn later.
    std::uint32_t layer{ 0 };           ///< Smallest layer index the row belongs to (0 when it states none).
    bool          transparent{ false }; ///< Opaque segment first, transparent segment after it.
    std::int64_t  depth{ 0 };           ///< Quantized camera-space depth, growing away from the eye (see makeSortKey).
    std::uint64_t tie{ 0 };             ///< (row index << 32) | primitive index: what makes the order total.

    /// @brief Depth quantization: one step is 1/4096 of a world unit.
    static constexpr double kDepthStep = 4096.0;

    /** @brief Gets whether two keys name the same place in the order. */
    friend bool operator==(const SortKey& lhs, const SortKey& rhs) noexcept = default;

    /**
     * @brief Orders two keys (see the struct's note for the field order and for what each field means).
     *
     * @param lhs First key.
     * @param rhs Second key.
     * @return true when @p lhs is drawn before @p rhs.
     */
    friend bool operator<(const SortKey& lhs, const SortKey& rhs) noexcept
    {
        if (lhs.draw_order != rhs.draw_order) {
            return lhs.draw_order < rhs.draw_order;
        }
        if (lhs.layer != rhs.layer) {
            return lhs.layer < rhs.layer;
        }
        if (lhs.transparent != rhs.transparent) {
            return !lhs.transparent;
        }
        if (lhs.depth != rhs.depth) {
            return lhs.transparent ? lhs.depth > rhs.depth : lhs.depth < rhs.depth;
        }
        return lhs.tie < rhs.tie;
    }
};

/**
 * @brief Builds the sort key of one command (see SortKey).
 *
 * @param command  The command the key describes (its draw order and transparency are read from it).
 * @param layers   The layers of the ROW the command came from (its smallest bit is the key's layer).
 * @param box      The row's world box this view resolved (or the folded one); an invalid box falls back to the
 *                 command's own matrix origin.
 * @param view     The world-to-view matrix of the view being drawn (camera-space depth is measured with it).
 * @param tie      The row-and-primitive index that makes the order total.
 * @return The key.
 */
SortKey makeSortKey(const DrawItem& command, std::uint32_t layers, const Aabbd& box, const Mat4d& view, std::uint64_t tie);

/**
 * @brief Builds the sort key from the resolved facts directly (the batch path has no DrawItem to read).
 *
 * @param transparent Whether the draw belongs in the transparent queue.
 * @param draw_order  The row's resolved draw order.
 * @param layers      The row's resolved layer mask.
 * @param box         The row's world box (or the fallback origin when invalid).
 * @param model       The draw placement.
 * @param view        The world-to-view matrix.
 * @param tie         The row-and-primitive tie.
 * @return The key.
 */
SortKey makeSortKeyFor(bool          transparent,
                       std::int32_t  draw_order,
                       std::uint32_t layers,
                       const Aabbd&  box,
                       const Mat4d&  model,
                       const Mat4d&  view,
                       std::uint64_t tie);

/**
 * @brief Reorders @p commands into the order a frame draws them in, in place.
 *
 * @details
 * - The order is the TOTAL order @ref SortKey states: declared draw order, then layer, then the opaque segment before
 *   the transparent one, then quantized camera-space depth (front-to-back opaque, back-to-front transparent), and
 *   finally the row/primitive index. Because the last field is unique, no two commands compare equal - so any
 *   permutation of the same commands sorts to the same list and `std::sort` (not `stable_sort`) is correct.
 * - It is the last step of `selectRows`, not a second interface: the keys are built where the row facts are, and no
 *   producer owns a second copy of the list.
 *
 * @param commands Commands to reorder (replaced by their sorted order).
 * @param keys     The key of every command, in the commands' current order. Must have one entry per command.
 */
void sortCollected(std::vector<DrawItem>& commands, std::span<const SortKey> keys);

/**
 * @brief ONE VIEW'S SELECTION: the commands in the order the frame draws them, and what the select had to know.
 *
 * @details
 * - SORTED, NOT WALK ORDER: `selectRows` fills the commands while it walks the rows and then applies the total order
 *   `SortKey` states, so a caller never has to know which of the two orders it is holding.
 * - `viewport_used` records whether the collected list DEPENDS on the device-pixel viewport: it is set when a per-view
 *   placement the walk reached DECLARES `ViewDependence::ViewAndViewport`, not when one view happened to resolve the
 *   viewport. A caller that memoises the list has to key it by the viewport too when it is true, and may share it
 *   across rectangles when it is false (see DrawListMemo). Deriving it from the resolution is how a viewport-less
 *   collection was stored as viewport-insensitive and a later view with a viewport reused it: the
 *   declaration is the widest answer, which is what a cache key must cover.
 */
struct Selection {
    std::vector<DrawItem> commands{};             ///< The commands, in draw order (see SortKey).
    bool                  viewport_used{ false }; ///< A placement the walk reached declares `ViewAndViewport`.
};

/**
 * @brief ONE selected draw of one view: the row/content facts the command builders read.
 *
 * @details
 * - THE SHARED WALK'S ANSWER (`G1`): `selectRows` turns it into a `DrawItem`, and the batch selector turns it into a
 *   `DrawBatchRecord` plus recipe facts, so layer pruning, frustum culling and per-view placement have one owner.
 * - Every reference points into the snapshot/table passed to the walk and is valid for the callback only.
 */
struct SelectedDrawInfo {
    const Row&          row;
    std::uint32_t       row_index;
    std::uint32_t       draw_ordinal;
    const DrawBinding&  draw;
    const GeometrySlot& geometry;
    const MaterialSlot& material;
    const ProgramSlot&  program;
    const Mat4d&        world;
    const Aabbd&        sort_box;
    std::uint32_t       material_slot;
    std::uint32_t       program_slot;
    float               opacity;
    bool                view_resolved;

    /** @brief Whether this draw reads an instance stream (the batch path leaves instanced draws to the legacy path). */
    bool isInstanced() const noexcept
    {
        return draw.instance_transforms.values != nullptr && draw.instance_count != 0U;
    }
};

/**
 * @brief Walks one view's visible draws and hands each to @p emit (the ONE selection walk).
 *
 * @tparam RowAt Callable `const Row&(std::uint32_t)`.
 * @tparam Emit  Callable `void(const SelectedDrawInfo&)`.
 *
 * @param row_count      Number of rows to walk.
 * @param row_at         Accessor answering one row.
 * @param content        Immutable content tables the rows reference.
 * @param frustum        The view's frustum.
 * @param view           The view being drawn.
 * @param viewport_used  Receives whether a reached placement declares `ViewAndViewport`.
 * @param emit           Receives every draw a legacy select would emit, in walk order (not draw order).
 */
template <class RowAt, class Emit>
void forEachSelectedDraw(std::uint32_t      row_count,
                         RowAt              row_at,
                         const SceneContent& content,
                         const Frustum&     frustum,
                         const View&        view,
                         bool&              viewport_used,
                         Emit&&             emit)
{
    // The rows are in walk order, so the rows currently being resolved form the ancestor chain, deepest last. A row
    // whose placement was resolved for THIS view hands its world down; every other row is already placed by the fold.
    struct OpenRow {
        std::uint32_t end{ 0 };          ///< One past the row's subtree: it stops being an ancestor there.
        bool          resolved{ false }; ///< Its world was resolved from the view (children must compose with it).
        Mat4d         world{};           ///< The world the row resolved to.
    };
    // A TREE'S DEPTH, not a scene's size: the chain of rows currently being resolved. The inline capacity covers an
    // ordinary assembly, and the vector in the repo only grows past it for a pathological hierarchy - which is why this
    // is a SmallVector and not a std::vector: a collection happens per view per frame, and it must not allocate.
    vn::SmallVector<OpenRow, 32U> open;

    for (std::uint32_t index = 0; index < row_count;) {
        while (!open.empty() && open.back().end <= index) {
            open.pop_back();
        }
        const Row&  row             = row_at(index);
        const bool  parent_resolved = !open.empty() && open.back().resolved;
        const bool  in_run          = row.resolved.view_dependent || parent_resolved;
        const Mat4d parent_world    = parent_resolved ? open.back().world : row.resolved.parent_world;

        Mat4d world    = row.resolved.world;
        bool  resolved = false;
        if (row.own.fold.placement != nullptr) {
            // THE MEMO'S KEY IS WHAT THE PLACEMENT **DECLARES**, NOT WHAT THIS VIEW RESOLVED: a view
            // without a viewport resolves an auto-scaled billboard like a camera-only one, so asking `dependence(view)`
            // keyed the list without the rectangle - and a later view with the same camera and a viewport reused the
            // billboards at their authored scale, silently. The declaration is the widest answer, which is what a cache
            // key has to cover.
            if (row.own.fold.placement->declaredDependence() == ViewDependence::ViewAndViewport) {
                viewport_used = true;
            }
            const ViewDependence dependence = localToWorldForView(*row.own.fold.placement, parent_world, view, world);
            if (dependence == ViewDependence::None) {
                world = parent_world * row.own.fold.local; // this view keeps the node's own placement
            }
            resolved = true;
        }
        else if (in_run) {
            world    = parent_world * row.own.fold.local; // an ancestor was re-placed, so this row's folded world is stale
            resolved = true;
        }

        if ((row.resolved.layers_union & view.layer_mask) == 0U) {
            index = row.links.end;
            continue;
        }
        // AN OPACITY OF ZERO DRAWS NOTHING. The fold multiplies the scene and every ancestor into this
        // value, so a zero here is zero for every drawable below it: the whole subtree leaves the list. The pick
        // applies the same rule (see RayIntersection), which is what keeps "faded out" one answer and not two.
        if (row.resolved.opacity <= 0.0F) {
            index = row.links.end;
            continue;
        }
        // A row with no view-independent bound must not be culled: no box can promise it is out of the frustum.
        if (!row.resolved.unbounded &&
            frustum.isOutside(resolved ? row.resolved.local_box.transformed(world) : row.resolved.world_box)) {
            index = row.links.end;
            continue;
        }
        if (resolved) {
            open.push_back(OpenRow{ row.links.end, true, world });
        }
        if (row.own.body.draw_count != 0U) {
            const float effective = std::clamp(row.resolved.opacity, 0.0f, 1.0f);
            // The box the key's representative point is taken from: the one this view resolved for a per-view row,
            // otherwise the box the fold published.
            const Aabbd sort_box = resolved ? row.resolved.local_box.transformed(world) : row.resolved.world_box;
            const GeometrySlot& geometry = content.geometries.at(row.own.body.geometry_slot);
            for (std::uint32_t ordinal = 0; ordinal < row.own.body.draw_count; ++ordinal) {
                const DrawBinding& draw = content.draws.at(row.own.body.draw_begin + ordinal);
                if (!draw.drawn) {
                    continue;
                }
                const std::uint32_t material_slot = draw.material_slot != 0U ? draw.material_slot : row.resolved.material_slot;
                const std::uint32_t program_slot  = draw.program_slot != 0U ? draw.program_slot : row.resolved.program_slot;
                const MaterialSlot& material      = content.materials.at(material_slot);
                const ProgramSlot&  program       = content.programs.at(program_slot);
                emit(SelectedDrawInfo{ row,
                                       index,
                                       ordinal,
                                       draw,
                                       geometry,
                                       material,
                                       program,
                                       world,
                                       sort_box,
                                       material_slot,
                                       program_slot,
                                       effective,
                                       resolved });
            }
        }
        ++index;
    }
}

/**
 * @brief Selects one view's commands from a walk-ordered row range, through an accessor.
 *
 * @details
 * - THE WHOLE VIEW HALF IN ONE CALL: layer prune, frustum cull, per-view placement, command construction and the
 *   total order. A caller asks a view one question and receives the list a frame draws.
 * - The accessor is what lets the one algorithm run over a flat `SceneBake` and over the chunked `SceneSnapshot`
 *   without materialising either into the other's layout; `row_at(index)` must be stable for the duration of the
 *   call.
 * - A pruned subtree is skipped by jumping to its `RowLinks::end`, so the walk visits only the rows a view can draw.
 *
 * @tparam RowAt Callable `const Row&(std::uint32_t)`.
 *
 * @param row_count Number of rows to walk.
 * @param row_at    Accessor answering one row.
 * @param content   Immutable content tables the rows reference.
 * @param frustum   The view's frustum.
 * @param view      The view being drawn (its layer mask is the content selection).
 * @return The commands, in draw order, and whether the viewport took part (see Selection).
 */
template <class RowAt>
Selection selectRows(std::uint32_t row_count, RowAt row_at, const SceneContent& content, const Frustum& frustum, const View& view)
{
    Selection            selection;
    std::vector<SortKey> keys;
    // Grow from a small initial capacity rather than reserving the whole scene: a culled/masked view must not
    // allocate (and retain in its memo) one DrawItem per row it never selected. A large visible selection grows
    // geometrically, keeping its capacity within 2x of its size.
    const std::size_t initial_capacity = std::min<std::size_t>(row_count, 256U);
    selection.commands.reserve(initial_capacity);
    keys.reserve(initial_capacity);

    forEachSelectedDraw(row_count, row_at, content, frustum, view, selection.viewport_used,
                        [&selection, &keys, &view](const SelectedDrawInfo& selected) {
                            const Row& row = selected.row;
                            // THE SNAPSHOT IS THE ONLY SOURCE: every field below comes from the row or the snapshot's
                            // immutable content tables, so the select stays a pure read and no live object is touched.
                            DrawItem& cmd            = selection.commands.emplace_back();
                            cmd.geometry             = selected.geometry.geometry;
                            cmd.description          = selected.geometry.description;
                            cmd.primitive_index      = selected.draw.primitive_index;
                            cmd.material             = selected.material.binding;
                            cmd.material_description = selected.material.description;
                            cmd.model_matrix         = selected.world;
                            cmd.node                 = row.identity;
                            cmd.opacity              = selected.opacity;
                            cmd.draw_order           = row.resolved.draw_order;
                            cmd.authored_state       = row.resolved.state;
                            cmd.program              = selected.program.program;
                            cmd.program_description  = selected.program.description;
                            cmd.instance_transforms  = selected.draw.instance_transforms;
                            cmd.first_instance       = selected.draw.first_instance;
                            cmd.instance_count       = selected.draw.instance_count;
                            cmd.applyMaterialSides();
                            keys.push_back(makeSortKey(selection.commands.back(),
                                                       row.resolved.layers,
                                                       selected.sort_box,
                                                       view.camera.view,
                                                       (static_cast<std::uint64_t>(selected.row_index) << 32U) |
                                                         selected.draw.primitive_index));
                        });

    // THE DRAW ORDER: the walk order is not the draw order. One reordering, here, so the result is a property of the
    // commands rather than of the walk that collected them (see SortKey and sortCollected).
    sortCollected(selection.commands, keys);
    return selection;
}

} // namespace detail

VN_GRAPHICS_NS_END
