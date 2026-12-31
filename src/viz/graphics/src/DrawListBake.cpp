#include "DrawListBake.hpp"

#include "DerivedStreamCache.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <limits>
#include <typeinfo>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

void SceneBake::markRowDirty(const std::uint32_t index) noexcept
{
    const std::size_t chunk_count = (rows.size() + kSnapshotRowsPerChunk - 1U) / kSnapshotRowsPerChunk;
    if (chunk_count == 0U) {
        return;
    }
    const std::size_t chunk = index / kSnapshotRowsPerChunk;
    if (chunk >= chunk_count) {
        return;
    }
    if (dirty_chunk_flags.size() != chunk_count) {
        dirty_chunk_flags.assign(chunk_count, 0U);
        dirty_chunks.clear();
    }
    if (dirty_chunk_flags[chunk] == 0U) {
        dirty_chunk_flags[chunk] = 1U;
        dirty_chunks.push_back(static_cast<std::uint32_t>(chunk));
    }
}

void SceneBake::markAllRowsDirty() noexcept
{
    const std::size_t chunk_count = (rows.size() + kSnapshotRowsPerChunk - 1U) / kSnapshotRowsPerChunk;
    dirty_chunks.resize(chunk_count);
    for (std::size_t chunk = 0; chunk < chunk_count; ++chunk) {
        dirty_chunks[chunk] = static_cast<std::uint32_t>(chunk);
    }
    dirty_chunk_flags.assign(chunk_count, 1U);
}

void SceneBake::clearDirtyRows() noexcept
{
    for (const std::uint32_t chunk : dirty_chunks) {
        if (chunk < dirty_chunk_flags.size()) {
            dirty_chunk_flags[chunk] = 0U;
        }
    }
    dirty_chunks.clear();
}

namespace
{

/**
 * @brief ONE leaf's own bound as the node states it, and the frame it stated it in.
 *
 * @details
 * - The engine's leaf answers in its own frame (`Geometry::subtreeBounds`), and so does any node that can; that box is
 *   what every ancestor is folded from, and it survives a placement edit untouched.
 * - A leaf the engine cannot see inside (a Geometry subclass that places itself in ways only it knows) answers in
 *   WORLD space only. That answer is kept as a value and the FOLD converts it (see foldRow) - it cannot be converted
 *   here, because the row's own placement is what the fold computes.
 * - A leaf that cannot state a bound at all is UNCULLABLE rather than contributing an empty box, which would quietly
 *   drop everything above it.
 */
struct LeafBox {
    std::optional<Aabbd> local{};            ///< The answer in the leaf's own frame, when it stated one there.
    std::optional<Aabbd> world{};            ///< The answer in world space, when that is the only frame it can use.
    bool                 unbounded{ false }; ///< No box can be trusted for this leaf.
};

/**
 * @brief Reads @p node's own bound.
 *
 * @param node The leaf to read.
 * @return The box and the frame it was stated in (see LeafBox).
 */
LeafBox readLeafBox(const Node& node, DerivedStreamCache* cache)
{
    const ScopedDerivedStreamCache context(cache);
    if (cache != nullptr && typeid(node) == typeid(Geometry)) {
        return LeafBox{ derivedGeometrySubtreeBounds(static_cast<const Geometry&>(node), *cache), std::nullopt, false };
    }
    if (const std::optional<Aabbd> local = node.subtreeBounds(); local.has_value()) {
        return LeafBox{ *local, std::nullopt, false }; // the engine's own leaf: already in its own frame
    }
    const Aabbd world = node.boundingBox();
    if (!world.isValid()) {
        return LeafBox{ std::nullopt, std::nullopt, true }; // nothing to cull by
    }
    return LeafBox{ std::nullopt, world, false };
}

/**
 * @brief Writes @p box into @p body and says whether that changed anything the fold depends on.
 *
 * @details
 * - It writes only the body side. The resolved box is the FOLD's derivation (see foldRow), which is what keeps
 *   `Row::resolved` a value with one writer.
 *
 * @param body The leaf's own body facts.
 * @param box  The bound read from the node.
 * @return true when the own box or its cullability moved, so the rows above it have to be folded again.
 */
bool recordLeafBox(RowOwn::Body& body, const LeafBox& box)
{
    if (body.local_box == box.local && body.world_box == box.world && body.unbounded == box.unbounded) {
        return false; // nothing moved: write nothing, so the fold's previous answer stays exactly as it was
    }
    body.local_box = box.local;
    body.world_box = box.world;
    body.unbounded = box.unbounded;
    return true;
}

/**
 * @brief Stores the fold's answer for one row, moving the row's serial only when the answer actually moved.
 *
 * @details
 * - THE ONLY WAY THE RESOLVED SIDE IS WRITTEN, which is what makes `Row::resolved_serial` truthful: a row whose
 *   re-fold produced the same facts keeps the number it was published with, so its chunk can be shared - and a row
 *   whose facts moved gets a new one, so its chunk cannot (see `SceneSnapshot::makeSceneSnapshot`).
 * - Comparing BEFORE storing is the point, not an optimisation: the incremental path re-derives a whole subtree for
 *   one edit, and most of that subtree usually did not move. Without the comparison a single edit would cost the
 *   sharing of every chunk it touched.
 *
 * @param bake The table the answer belongs to (its counter numbers the rows).
 * @param row  The row to store into.
 * @param next The facts the fold just derived; consumed.
 */
void storeResolved(SceneBake& bake, const std::uint32_t index, Row& row, ResolvedRow&& next) noexcept
{
    if (row.resolved == next) {
        return;
    }
    row.resolved        = std::move(next);
    row.resolved_serial = bake.next_serial++;
    bake.markRowDirty(index);
}

/**
 * @brief Replays the fold for one row given what it inherits, and recurses into its children.
 *
 * @param bake   The table being folded.
 * @param index  The row to fold (the root of the subtree being re-derived).
 * @param parent What the row inherits: the PARENT's resolved row, verbatim (see ResolvedRow).
 */
void foldDown(SceneBake& bake, std::uint32_t index, const ResolvedRow& parent)
{
    Row& row = bake.rows[index];

    // THE ROW INHERITS EVERYTHING ITS PARENT HOLDS, then applies what it states itself - so a container's answer is
    // the whole seed a re-fold below it needs. The BOX half is the row's OWN (a leaf's own bound, or the union the
    // last fold derived): it is re-derived bottom-up by foldRow, so it is taken from the row, never from the parent.
    ResolvedRow next  = parent;
    next.local_box    = row.resolved.local_box;
    next.world_box    = row.resolved.world_box;
    next.layers_union       = row.resolved.layers_union;
    next.unbounded          = row.resolved.unbounded;
    next.contains_world_leaf = row.resolved.contains_world_leaf;

    next.world          = parent.world * row.own.fold.local;
    next.parent_world   = parent.world;
    next.opacity        = parent.opacity * row.own.fold.opacity;
    next.layers         = row.own.fold.layers.value_or(parent.layers);
    next.draw_order     = row.own.fold.draw_order.value_or(parent.draw_order);
    next.view_dependent = parent.view_dependent || row.own.fold.placement != nullptr;
    if (row.own.body.owns_state) {
        next.state.merge(row.own.body.state);
        if (row.own.body.material_slot != 0U) {
            next.material_slot = row.own.body.material_slot;
        }
        if (row.own.body.program_slot != 0U) {
            next.program_slot = row.own.body.program_slot;
        }
    }
    // KEPT WHETHER OR NOT THE ROW DRAWS. A container's row states no command of its own, but it is what a re-fold
    // BELOW it reads back as the seed (see resolveSubtree): storing only for rows with draws is what used to drop
    // every inherited state, material and program of an edited subtree.
    storeResolved(bake, index, row, std::move(next));

    const ResolvedRow& inherited = row.resolved;
    for (std::uint32_t cursor = index + 1; cursor < row.links.end;) {
        const std::uint32_t child_end = bake.rows[cursor].links.end;
        foldDown(bake, cursor, inherited);
        cursor = child_end;
    }
}

/**
 * @brief Recomputes ONE row's boxes and union from its children's rows, which must already be folded.
 *
 * @details
 * - A box climbs: a row's own box is its leaf answer or the union of its children's, so the fold is bottom-up and
 *   stops nowhere in particular. Keeping the one-row step separate is what lets an edit re-derive the EDITED subtree
 *   in full and then walk the ancestors, each with this step alone (see resolveSubtree) - instead of re-walking the
 *   ancestors' whole subtrees, which is what a per-frame edit would pay on a robot leg.
 *
 * @param bake  The table containing @p index.
 * @param index The row to re-derive (its children are read, never written).
 */
void foldRow(SceneBake& bake, std::uint32_t index)
{
    const std::uint32_t end = bake.rows[index].links.end;
    Row&                row = bake.rows[index];

    // The own-frame box is DERIVED here - the resolved side has one writer. A leaf states its bound in its own frame
    // (read at build time, or re-read by refreshBoxes when the bytes under it announce) or, failing that, in world
    // space; a container is the union of its children. A per-view child answers the union through its placement
    // instead of through `local`, because the orientation it may choose is not the axis-aligned one its own box was
    // measured in (see ViewPlacement::conservativeParentBox).
    ResolvedRow next      = row.resolved;
    Aabbd       local     = Aabbd::empty();
    bool        unbounded = row.own.body.unbounded;
    if (row.links.child_count == 0 && row.own.body.local_box.has_value()) {
        local = *row.own.body.local_box;
    }
    else if (row.links.child_count == 0 && row.own.body.world_box.has_value()) {
        // A leaf that could only answer in world space: undo this row's own placement so the row holds the same kind
        // of box every other row does. The AABB of the transformed corners is a SUPERSET for a rotated placement,
        // which errs on the side of drawing. This is the only place the conversion can happen - it needs `world`,
        // which is the fold's own answer.
        Mat4d inverse = next.world;
        if (inverse.invert()) {
            local = row.own.body.world_box->transformed(inverse);
        }
        else {
            unbounded = true; // a degenerate placement cannot be undone, so no box can be trusted
        }
    }

    std::uint32_t union_of_layers   = next.layers;
    bool          contains_world_leaf = row.own.body.world_box.has_value();
    for (std::uint32_t cursor = index + 1; cursor < end;) {
        const std::uint32_t child_end = bake.rows[cursor].links.end;
        const Row&          child     = bake.rows[cursor];
        const Aabbd         placed    = child.own.fold.placement != nullptr
                                            ? child.own.fold.placement->conservativeParentBox(child.resolved.local_box)
                                            : child.resolved.local_box.transformed(child.own.fold.local);
        if (placed.isValid()) {
            local.expandBy(placed);
        }
        union_of_layers |= child.resolved.layers_union;
        unbounded |= child.resolved.unbounded;
        contains_world_leaf = contains_world_leaf || child.resolved.contains_world_leaf;
        cursor = child_end;
    }
    next.local_box = local;
    // The world box covers EVERY view, so a cull above this row never depends on the camera: a per-view row folds
    // the parent-frame bound through the parent's placement; an ordinary row folds its own box through its own.
    next.world_box = row.own.fold.placement != nullptr
                         ? row.own.fold.placement->conservativeParentBox(local).transformed(next.parent_world)
                         : local.transformed(next.world);

    // A subtree whose bound cannot be stated without a view must not be culled anywhere on the way down: the flag
    // climbs with the boxes it invalidates. It is DERIVED, never carried: a leaf that gains a box later can become
    // cullable again.
    next.unbounded           = unbounded || (row.own.fold.placement != nullptr && !row.own.fold.placement->isBounded());
    next.layers_union        = union_of_layers;
    next.contains_world_leaf = contains_world_leaf;
    storeResolved(bake, index, row, std::move(next));
}

/**
 * @brief Recomputes one subtree's boxes and layer unions bottom-up.
 */
void foldUp(SceneBake& bake, std::uint32_t index)
{
    const std::uint32_t end = bake.rows[index].links.end;
    for (std::uint32_t cursor = index + 1; cursor < end;) {
        const std::uint32_t child_end = bake.rows[cursor].links.end;
        foldUp(bake, cursor);
        cursor = child_end;
    }
    foldRow(bake, index);
}

/**
 * @brief The identity key a material binding is deduplicated by inside one bake's content table.
 *
 * @param binding The material binding (empty yields the null key, which is reserved for slot 0).
 * @return The bound asset/instance object address, or null for an empty binding.
 */
const void* materialSlotKey(const MaterialBinding& binding)
{
    if (binding.empty()) {
        return nullptr;
    }
    if (binding.isInstance()) {
        const sptr<MaterialInstance> instance = binding.instance();
        return instance.get();
    }
    const sptr<Material> asset = binding.asset();
    return asset.get();
}

/**
 * @brief Gets (or appends) the content-table slot for @p binding.
 *
 * @details
 * - Slot 0 is the sentinel empty binding. Every later slot is one distinct loaded binding and carries the immutable
 *   description at the bake's current value revision; a value refresh replaces only that slot's description.
 *
 * @param bake    The bake whose content table and dedup map are used.
 * @param binding The material binding to resolve.
 * @return Its slot index in `SceneContent::materials`.
 */
std::uint32_t materialSlot(SceneBake& bake, const MaterialBinding& binding, bool& appended)
{
    if (binding.empty()) {
        return 0U;
    }
    const void* const key = materialSlotKey(binding);
    if (const std::uint32_t* const found = bake.material_slots.find(key)) {
        return *found;
    }
    const std::uint32_t slot = static_cast<std::uint32_t>(bake.content.materials.size());
    bake.content.materials.push(MaterialSlot{ binding, binding.description() });
    (void)bake.material_slots.insertOrAssign(key, slot);
    appended = true;
    return slot;
}

/**
 * @brief Gets (or appends) the content-table slot for @p program.
 *
 * @param bake    The bake whose content table and dedup map are used.
 * @param program The program handle, or null for "no program".
 * @param appended Receives whether a new content-table slot was appended.
 * @return Slot index in `SceneContent::programs` (0 when @p program is null).
 */
std::uint32_t programSlot(SceneBake& bake, const sptr<ShaderProgram>& program, bool& appended)
{
    if (program == nullptr) {
        return 0U;
    }
    const void* const key = program.get();
    if (const std::uint32_t* const found = bake.program_slots.find(key)) {
        return *found;
    }
    const std::uint32_t slot = static_cast<std::uint32_t>(bake.content.programs.size());
    bake.content.programs.push(ProgramSlot{ program, program->description() });
    (void)bake.program_slots.insertOrAssign(key, slot);
    appended = true;
    return slot;
}

/**
 * @brief Reads @p node's own facts: the row's half of the fold, and the only place a node is read for one.
 *
 * @details
 * - A FRESH VALUE, never a merge: the caller stores it as it is, so a field added to `RowOwn` can never survive an
 *   edit because somebody forgot to extend a reset list.
 * - A drawable's primitive bindings are resolved into the bake's `SceneContent::draws` table. On a refresh the
 *   existing geometry slot is reused: unchanged bindings reuse the old range, changed bindings append a new range
 *   and replace the slot, so an old snapshot keeps the old chunk.
 * - The leaf's bound is read here too (see readLeafBox); a container states none, because its box is the union the
 *   fold derives from its children.
 *
 * @param node                  The node to read.
 * @param bake                  The table to update.
 * @param cache                 Optional scene-owned derived cache for Geometry leaf bounds.
 * @param existing_geometry_slot The row's existing geometry slot on a refresh, or kNoGeometrySlot on a build.
 * @param content_changed       Receives whether the geometry content table entry changed (optional).
 * @return The node's own facts (see RowOwn).
 */
RowOwn readRowOwn(const sptr<Node>& node, SceneBake& bake, DerivedStreamCache* cache,
                  const std::uint32_t existing_geometry_slot, bool* const content_changed)
{
    RowOwn own;
    bool   table_changed = false;
    const auto mutating_slot = [&table_changed](bool& appended) {
        if (appended) {
            table_changed = true;
            appended      = false;
        }
    };
    own.fold.local      = node->localTransformMatrix();
    own.fold.opacity    = node->opacity();
    own.fold.layers     = node->layers();
    own.fold.draw_order = node->drawOrder();
    own.fold.placement  = node->viewPlacement();

    if (const auto* state_node = obj_cast<StateNode>(node.get())) {
        own.body.owns_state   = true;
        own.body.state        = state_node->renderState();
        bool appended = false;
        own.body.material_slot = materialSlot(bake, state_node->material(), appended);
        mutating_slot(appended);
        own.body.program_slot = programSlot(bake, state_node->program(), appended);
        mutating_slot(appended);
    }
    if (const Geometry* const geometry = obj_cast<Geometry>(node.get())) {
        const sptr<const GeometryDescription> description = geometry->description();
        const MaterialBinding                 geometry_material = geometry->material();
        const sptr<ShaderProgram>             geometry_program  = geometry->program();
        bool                                  appended = false;
        const std::uint32_t                   geometry_material_slot = materialSlot(bake, geometry_material, appended);
        mutating_slot(appended);
        const std::uint32_t                   geometry_program_slot  = programSlot(bake, geometry_program, appended);
        mutating_slot(appended);
        const std::size_t                     primitive_count        = geometry->primitiveCount();
        vn::SmallVector<DrawBinding, 4U>      bindings;
        for (std::size_t ordinal = 0; ordinal < primitive_count; ++ordinal) {
            const Primitive* primitive = geometry->primitive(ordinal);
            if (primitive == nullptr) {
                continue;
            }
            DrawBinding binding;
            binding.primitive_index = static_cast<std::uint32_t>(ordinal);
            const MaterialBinding primitive_material =
                !primitive->material.empty() ? primitive->material : geometry_material;
            const sptr<ShaderProgram> primitive_program =
                primitive->program != nullptr ? primitive->program : geometry_program;
            binding.material_slot = primitive_material.empty() ? geometry_material_slot : materialSlot(bake, primitive_material, appended);
            mutating_slot(appended);
            binding.program_slot  = primitive_program == nullptr ? geometry_program_slot : programSlot(bake, primitive_program, appended);
            mutating_slot(appended);
            binding.drawn = !(primitive->hasInstances() && primitive->instanceCount() == 0u);
            if (primitive->hasInstances()) {
                binding.instance_transforms = primitive->instance_transforms;
                binding.first_instance =
                    static_cast<std::uint32_t>(std::min<std::size_t>(primitive->firstInstance(), std::numeric_limits<std::uint32_t>::max()));
                binding.instance_count =
                    static_cast<std::uint32_t>(std::min<std::size_t>(primitive->instanceCount(), std::numeric_limits<std::uint32_t>::max()));
            }
            bindings.push_back(std::move(binding));
        }

        std::uint32_t draw_begin = 0U;
        std::uint32_t draw_count = static_cast<std::uint32_t>(bindings.size());
        bool          slot_changed = existing_geometry_slot == kNoGeometrySlot;
        if (existing_geometry_slot == kNoGeometrySlot) {
            draw_begin = static_cast<std::uint32_t>(bake.content.draws.size());
            for (const DrawBinding& binding : bindings) {
                bake.content.draws.push(binding);
            }
            bake.live_draw_slots += draw_count;
            own.body.geometry_slot = static_cast<std::uint32_t>(bake.content.geometries.size());
            bake.content.geometries.push(GeometrySlot{ vn::static_pointer_cast<Geometry>(node), description, draw_begin, draw_count });
            table_changed = true;
        }
        else {
            const GeometrySlot& old = bake.content.geometries.at(existing_geometry_slot);
            bool                same_bindings = old.draw_count == draw_count;
            if (same_bindings) {
                for (std::uint32_t index = 0; index < draw_count; ++index) {
                    if (!(bake.content.draws.at(old.draw_begin + index) == bindings[index])) {
                        same_bindings = false;
                        break;
                    }
                }
            }
            if (same_bindings) {
                draw_begin = old.draw_begin;
            }
            else if (old.draw_count == draw_count && draw_count != 0U) {
                // Reuse the old range COW: old snapshots keep their own chunk, while the current bake's draw table
                // stays bounded by live geometry shapes instead of appending a new range on every material edit.
                bake.content.draws.replaceRange(old.draw_begin, std::span<const DrawBinding>(bindings.data(), bindings.size()));
                draw_begin = old.draw_begin;
                slot_changed = true;
            }
            else {
                draw_begin = static_cast<std::uint32_t>(bake.content.draws.size());
                for (const DrawBinding& binding : bindings) {
                    bake.content.draws.push(binding);
                }
                if (old.draw_count != 0U) {
                    bake.wasted_draw_slots += old.draw_count;
                }
                bake.live_draw_slots -= old.draw_count;
                bake.live_draw_slots += draw_count;
                slot_changed = true;
            }
            slot_changed = slot_changed || old.geometry.get() != geometry || old.description != description ||
                           old.draw_begin != draw_begin || old.draw_count != draw_count;
            if (slot_changed) {
                bake.content.geometries.replace(existing_geometry_slot,
                                                GeometrySlot{ vn::static_pointer_cast<Geometry>(node), description, draw_begin, draw_count });
                table_changed = true;
            }
            own.body.geometry_slot = existing_geometry_slot;
        }
        own.body.draw_begin = draw_begin;
        own.body.draw_count = draw_count;
        (void)recordLeafBox(own.body, readLeafBox(*node, cache));
    }
    else if (obj_cast<Group>(node.get()) == nullptr) {
        // A leaf the engine does not own: the same rule (see readLeafBox).
        (void)recordLeafBox(own.body, readLeafBox(*node, cache));
    }
    if (table_changed && content_changed != nullptr) {
        *content_changed = true;
    }

    return own;
}

std::uint32_t bakeSubtree(const sptr<Node>& node, SceneBake& bake, std::uint32_t parent, DerivedStreamCache* cache)
{
    if (!node->isVisible()) {
        return static_cast<std::uint32_t>(bake.rows.size());
    }

    const std::uint32_t index = static_cast<std::uint32_t>(bake.rows.size());
    bake.rows.emplace_back();
    bake.nodes.push_back(node);
    bake.node_epochs.push_back(node->contentEpoch());
    {
        Row& row         = bake.rows[index];
        row.identity     = node->id();
        row.links.parent = parent;
        row.own          = readRowOwn(node, bake, cache, kNoGeometrySlot, nullptr);
    }
    std::uint32_t children = 0U;
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            (void)bakeSubtree(child, bake, index, cache);
            ++children;
        }
    }

    Row& row              = bake.rows[index];
    row.links.end         = static_cast<std::uint32_t>(bake.rows.size());
    row.links.child_count = children;
    return row.links.end;
}

} // namespace

RowRefresh refreshRow(SceneBake& bake, std::uint32_t index, DerivedStreamCache* cache, bool* content_changed)
{
    if (content_changed != nullptr) {
        *content_changed = false;
    }
    if (index >= bake.rows.size() || index >= bake.nodes.size() || bake.nodes[index] == nullptr) {
        return RowRefresh::RebuildTable;
    }
    Row&               row  = bake.rows[index];
    const RowOwn       next = readRowOwn(bake.nodes[index], bake, cache, row.own.body.geometry_slot, content_changed);
    RowRefresh         answer = RowRefresh::NoChange;
    if (row.own != next) {
        // A body change is now representable in the value row itself (slot/range indices): re-folding the row's
        // subtree derives every inherited resolved state from the new values without rebuilding the table.
        answer = RowRefresh::RefoldSubtree;
    }
    row.own = next;
    if (answer != RowRefresh::NoChange) {
        bake.markRowDirty(index);
    }
    return answer;
}

std::size_t countVisibleNodes(const sptr<Node>& node)
{
    if (node == nullptr || !node->isVisible()) {
        return 0U;
    }
    std::size_t count = 1U;
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            count += countVisibleNodes(child);
        }
    }
    return count;
}

void buildRows(const sptr<Node>& root, SceneBake& bake, float opacity, DerivedStreamCache* cache)
{
    bake.rows.clear();
    bake.nodes.clear();
    bake.node_epochs.clear();
    bake.material_slots.clear();
    bake.program_slots.clear();
    bake.content          = SceneContent{};
    bake.live_draw_slots  = 0U;
    bake.wasted_draw_slots = 0U;
    bake.parent_opacity   = opacity;
    const std::size_t reserve = countVisibleNodes(root);
    bake.rows.reserve(reserve);
    bake.nodes.reserve(reserve);
    bake.node_epochs.reserve(reserve);
    (void)bakeSubtree(root, bake, RowLinks::kNoParent, cache);
    if (!bake.rows.empty()) {
        (void)resolveSubtree(bake, 0U);
    }
    bake.markAllRowsDirty();
}

std::uint32_t resolveSubtree(SceneBake& bake, std::uint32_t index)
{
    if (index >= bake.rows.size()) {
        return 0U;
    }
    const std::uint32_t first_row = index;
    const std::uint32_t last_row  = bake.rows[index].links.end;

    // WHAT THIS SUBTREE INHERITS is the parent row's OWN resolved answer, read back verbatim: that is why the fold
    // stores the inherited state / material / program on EVERY row and not only on the rows that draw (see
    // foldDown). The table's first row inherits nothing but the scene's opacity.
    ResolvedRow parent;
    if (bake.rows[index].links.parent == RowLinks::kNoParent) {
        parent.opacity = bake.parent_opacity;
    }
    else {
        parent = bake.rows[bake.rows[index].links.parent].resolved;
    }
    foldDown(bake, index, parent);
    foldUp(bake, index);
    // THE CHAIN ABOVE. A box is a union, so the row just re-folded is part of every ancestor's box: leaving them
    // alone keeps a box that says the subtree is still where it was, and a cull then prunes content that moved INTO
    // view - the object silently disappears (a subset of the rows is stale, which no assertion in the edit path can
    // see). Each ancestor needs its OWN row recomputed and nothing more: its children are already folded, so one
    // `foldRow` per ancestor is the whole replay.
    for (std::uint32_t above = bake.rows[index].links.parent; above != RowLinks::kNoParent; above = bake.rows[above].links.parent) {
        foldRow(bake, above);
    }

    return last_row - first_row;
}

std::uint32_t refreshBoxes(SceneBake& bake, const std::span<const std::uint32_t> rows, DerivedStreamCache* const cache)
{
    if (bake.rows.empty() || rows.empty()) {
        return 0U;
    }
    // The boxes are the one part of the rows that a BYTE edit can stale without a delta, and the freshness key is the
    // geometry's own (its channels' revisions and their slices - see Geometry::localBounds). Asking a LEAF for its
    // own box is a cache hit unless something it reads announced; a container needs no ask at all (its box is the
    // union its children already answered).
    std::vector<std::uint32_t> changed;
    changed.reserve(rows.size());
    for (const std::uint32_t row : rows) {
        if (row >= bake.rows.size() || row >= bake.nodes.size()) {
            continue;
        }
        const sptr<Node>& node = bake.nodes[row];
        if (node == nullptr || bake.rows[row].links.child_count != 0U) {
            continue;
        }
        if (recordLeafBox(bake.rows[row].own.body, readLeafBox(*node, cache))) {
            bake.markRowDirty(row);
            changed.push_back(row);
        }
    }
    if (changed.empty()) {
        return 0U; // NOTHING moved: a collection over unchanged boxes folds nothing at all
    }
    const std::uint32_t refreshed = static_cast<std::uint32_t>(changed.size());
    // A changed box belongs to every box above it, so those rows have to be re-derived - one row each, from children
    // that are already folded. A few changed leaves simply repeat their short chains; a streaming buffer's mass
    // edit marks shared ancestors once so the walk stays their union rather than one copy of the chain per leaf.
    const std::size_t leaves = changed.size();
    constexpr std::size_t kSmallLeafBatch = 16U;
    if (leaves <= kSmallLeafBatch) {
        for (std::size_t position = 0; position < leaves; ++position) {
            for (std::uint32_t above = bake.rows[changed[position]].links.parent; above != RowLinks::kNoParent;
                 above = bake.rows[above].links.parent) {
                changed.push_back(above);
            }
        }
        std::sort(changed.begin(), changed.end(), [](std::uint32_t lhs, std::uint32_t rhs) { return lhs > rhs; });
        changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    }
    else {
        std::vector<std::uint8_t> seen(bake.rows.size(), 0U);
        for (std::size_t position = 0; position < leaves; ++position) {
            std::uint32_t above = bake.rows[changed[position]].links.parent;
            while (above != RowLinks::kNoParent && seen[above] == 0U) {
                seen[above] = 1U;
                changed.push_back(above);
                above = bake.rows[above].links.parent;
            }
        }
        // Deepest first: in walk order a child always sits after its parent, so DESCENDING row index folds children
        // before the rows that read them.
        std::sort(changed.begin(), changed.end(), [](std::uint32_t lhs, std::uint32_t rhs) { return lhs > rhs; });
    }
    for (const std::uint32_t row : changed) {
        foldRow(bake, row);
    }
    return refreshed;
}

std::uint32_t refreshBoxes(SceneBake& bake, DerivedStreamCache* const cache)
{
    if (bake.rows.empty()) {
        return 0U;
    }
    std::vector<std::uint32_t> rows;
    rows.reserve(bake.rows.size());
    for (std::size_t index = 0U; index < bake.rows.size(); ++index) {
        if (bake.rows[index].links.child_count == 0U) {
            rows.push_back(static_cast<std::uint32_t>(index));
        }
    }
    return refreshBoxes(bake, rows, cache);
}

std::uint32_t refreshValues(SceneBake& bake, bool* const selection_changed)
{
    if (selection_changed != nullptr) {
        *selection_changed = false;
    }
    // With content slots, a material/program value edit moves only the slot's description; rows reference slots by
    // index, so no row is visited or copied. Old snapshots keep their old content-table chunk. A material alpha-mode
    // edit ALSO changes the transparent/opaque classification and therefore the sort order: it moves selection.
    std::uint32_t moved = 0U;
    for (std::size_t index = 1U; index < bake.content.materials.size(); ++index) {
        const MaterialSlot& slot = bake.content.materials.at(index);
        if (slot.binding.empty()) {
            continue;
        }
        // The revision is the value's identity: only a moved source needs the description cache (and its lock).
        if (slot.description != nullptr && slot.description->revision() == slot.binding.revision()) {
            continue;
        }
        const sptr<const MaterialDescription> values = slot.binding.description();
        if (values != slot.description) {
            if (selection_changed != nullptr) {
                const vn::graphics::AlphaMode old_mode =
                  slot.description != nullptr ? slot.description->values().alpha_mode
                                              : (slot.binding.empty() ? vn::graphics::AlphaMode::Opaque : slot.binding.resolved().alpha_mode);
                const vn::graphics::AlphaMode new_mode =
                  values != nullptr ? values->values().alpha_mode
                                    : (slot.binding.empty() ? vn::graphics::AlphaMode::Opaque : slot.binding.resolved().alpha_mode);
                if (old_mode != new_mode) {
                    *selection_changed = true;
                }
            }
            bake.content.materials.replace(index, MaterialSlot{ slot.binding, values });
            ++moved;
        }
    }
    for (std::size_t index = 1U; index < bake.content.programs.size(); ++index) {
        const ProgramSlot& slot = bake.content.programs.at(index);
        if (slot.program == nullptr) {
            continue;
        }
        if (slot.description != nullptr && slot.description->revision() == slot.program->revision()) {
            continue;
        }
        const sptr<const ShaderProgramDescription> text = slot.program->description();
        if (text != slot.description) {
            bake.content.programs.replace(index, ProgramSlot{ slot.program, text });
            ++moved;
        }
    }
    return moved;
}

bool contentCompactionNeeded(const SceneBake& bake) noexcept
{
    if (bake.wasted_draw_slots > std::max<std::size_t>(4096U, bake.live_draw_slots)) {
        return true;
    }
    const std::size_t live_upper_bound = bake.live_draw_slots + bake.rows.size();
    return bake.content.materials.size() > 2U * live_upper_bound + 4096U ||
           bake.content.programs.size() > 2U * live_upper_bound + 4096U;
}

SortKey makeSortKeyFor(const bool          transparent,
                       const std::int32_t  draw_order,
                       const std::uint32_t layers,
                       const Aabbd&        box,
                       const Mat4d&        model,
                       const Mat4d&        view,
                       const std::uint64_t tie)
{
    SortKey key;
    key.draw_order  = draw_order;
    key.transparent = transparent;
    key.tie         = tie;
    // The SMALLEST layer index the row belongs to; a row that states no layers belongs to the default one (bit 0).
    key.layer = layers == 0U ? 0U : static_cast<std::uint32_t>(std::countr_zero(layers));

    // THE POINT THE PICTURE IS SORTED BY: the center of the world box the row already carries (the fold computed it), and
    // the node's own origin only when the row has NO box - see .ai/bugs/graphics-transparent-sort-uses-origin.md.
    const vn::math::Point3d origin = model * vn::math::Point3d(0.0, 0.0, 0.0);
    const vn::math::Point3d point  = box.isValid() ? box.center() : origin;
    // CAMERA-SPACE depth, not a Euclidean distance: the order then agrees with the depth the rasterizer writes at the edge
    // of the field of view. A camera looks down its own -z, so a smaller view-space z is FARTHER.
    constexpr double kMaxSortDepth = 1.0e9; // far enough for any scene in world units; keeps the ticks inside int64
    const double     depth         = -(view * point).z;
    const double     clamped       = std::isfinite(depth) ? std::clamp(depth, -kMaxSortDepth, kMaxSortDepth) : 0.0;
    key.depth                      = static_cast<std::int64_t>(std::llround(clamped * SortKey::kDepthStep));
    return key;
}

SortKey makeSortKey(const DrawItem& command, std::uint32_t layers, const Aabbd& box, const Mat4d& view, std::uint64_t tie)
{
    return makeSortKeyFor(command.isTransparent(), command.draw_order, layers, box, command.model_matrix, view, tie);
}

void sortCollected(std::vector<DrawItem>& commands, std::span<const SortKey> keys)
{
    // One key per command, in the commands' current order (see selectRows). A mismatch is a broken caller, not a case
    // to recover from: answering the walk order would hide the defect behind a picture that merely sorts differently.
    assert(keys.size() == commands.size());
    if (keys.size() != commands.size()) {
        return;
    }
    // NO EQUAL KEYS (the tie field is unique per command), so a plain sort is deterministic and no stability is needed - the
    // order is a property of the commands, not of the walk that collected them (R17 / T9).
    std::vector<std::uint32_t> order(commands.size());
    for (std::uint32_t index = 0; index < order.size(); ++index) {
        order[index] = index;
    }
    std::sort(order.begin(), order.end(), [&keys](std::uint32_t lhs, std::uint32_t rhs) { return keys[lhs] < keys[rhs]; });

    // APPLY THE PERMUTATION IN PLACE, cycle by cycle: `order[destination]` names the source command, so one held
    // command and one move per command replace the second full-size command vector a copy-out used to allocate on
    // every select. A large draw list is selected on every camera move, so that allocation and its traffic are
    // per-frame cost on the moving-camera path.
    for (std::uint32_t start = 0; start < order.size(); ++start) {
        if (order[start] == start) {
            continue;
        }
        DrawItem      held   = std::move(commands[start]);
        std::uint32_t cursor = start;
        while (order[cursor] != start) {
            const std::uint32_t source = order[cursor];
            order[cursor]              = cursor;
            commands[cursor]           = std::move(commands[source]);
            cursor                     = source;
        }
        order[cursor]    = cursor;
        commands[cursor] = std::move(held);
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
