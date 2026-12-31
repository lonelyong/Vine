#include "DrawBatchSelection.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

#include <vine/SmallVector.hpp>
#include <vine/graphics/MaterialParameters.hpp>
#include <vine/graphics/StateResolution.hpp>

#include "DrawBatchHash.hpp"
#include "DrawListBake.hpp"
#include "FlatIndex.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{
namespace
{

/**
 * @brief The interned vertex layouts of one selection; records carry an index so no per-record layout vector is built.
 */
struct LayoutTable {
    static constexpr std::uint32_t kNoLayout = std::numeric_limits<std::uint32_t>::max();

    std::vector<DrawBatchLayout>                                  layouts{};
    std::vector<std::uint32_t>                                    next{};
    FlatIndex<std::size_t, std::uint32_t, std::hash<std::size_t>> buckets{};

    static std::size_t hashOf(const GeometryDescription* const description) noexcept
    {
        std::size_t hash = 0U;
        if (description == nullptr) {
            return hash;
        }
        for (const GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue;
            }
            mixBatchHash(hash, channel.location);
            mixBatchHash(hash, channel.channel.components);
        }
        return hash;
    }

    static bool matches(const DrawBatchLayout& layout, const GeometryDescription* const description) noexcept
    {
        std::size_t index = 0U;
        if (description != nullptr) {
            for (const GeometryChannel& channel : description->channels()) {
                if (channel.channel.empty()) {
                    continue;
                }
                if (index >= layout.attributes.size() || layout.attributes[index].location != channel.location ||
                    layout.attributes[index].components != channel.channel.components)
                {
                    return false;
                }
                ++index;
            }
        }
        return index == layout.attributes.size();
    }

    static DrawBatchLayout make(const GeometryDescription* const description)
    {
        DrawBatchLayout layout;
        if (description != nullptr) {
            layout.attributes.reserve(description->channels().size());
            for (const GeometryChannel& channel : description->channels()) {
                if (channel.channel.empty()) {
                    continue;
                }
                layout.attributes.push_back(DrawBatchLayoutEntry{ channel.location, channel.channel.components });
            }
        }
        return layout;
    }

    std::uint32_t intern(const GeometryDescription* const description)
    {
        const std::size_t          hash     = hashOf(description);
        const std::uint32_t* const head_ptr = buckets.find(hash);
        const std::uint32_t        head     = head_ptr != nullptr ? *head_ptr : kNoLayout;
        for (std::uint32_t index = head; index != kNoLayout; index = next[index]) {
            if (matches(layouts[index], description)) {
                return index;
            }
        }
        const std::uint32_t index = static_cast<std::uint32_t>(layouts.size());
        layouts.push_back(make(description));
        next.push_back(head);
        (void)buckets.insertOrAssign(hash, index);
        return index;
    }
};

/**
 * @brief The uniform recipe key used while grouping; the layout is an interned index until a batch is emitted.
 */
struct RecipeKey {
    std::uint32_t program_slot{ 0 };
    std::uint32_t material_slot{ 0 };
    std::uint32_t layout_index{ 0 };
    RenderState   authored_state{};
    Topology      topology{ Topology::Triangles };
    bool          transparent{ false };

    bool operator==(const RecipeKey& other) const noexcept = default;
};

struct RecipeKeyHash {
    std::size_t operator()(const RecipeKey& key) const noexcept
    {
        std::size_t hash = 0U;
        mixBatchHash(hash, key.program_slot);
        mixBatchHash(hash, key.material_slot);
        mixBatchHash(hash, key.layout_index);
        mixBatchHash(hash, static_cast<std::uint64_t>(key.topology));
        mixBatchHash(hash, key.transparent ? 1U : 0U);
        hashBatchRenderState(hash, key.authored_state);
        return hash;
    }
};

/**
 * @brief Flat open-addressed recipe interner: one allocation-free lookup for small scenes, no node churn for large ones.
 */
class RecipeTable {
  public:
    struct Slot {
        RecipeKey     key{};
        std::uint32_t recipe{ 0U };
        bool          occupied{ false };
    };

    bool find(const RecipeKey& key, std::uint32_t& recipe) const noexcept
    {
        if (count_ == 0U) {
            return false;
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = RecipeKeyHash{}(key)&mask;
        for (;;) {
            const Slot& current = slots_[slot];
            if (!current.occupied) {
                return false;
            }
            if (current.key == key) {
                recipe = current.recipe;
                return true;
            }
            slot = (slot + 1U) & mask;
        }
    }

    /// Inserts @p key with @p recipe; the caller must have established that @p key is absent through @ref find.
    void insertNew(const RecipeKey& key, const std::uint32_t recipe)
    {
        if ((count_ + 1U) * 10U > slots_.size() * 7U) {
            rehash(slots_.size() * 2U);
        }
        Slot* const target = locateEmpty(key);
        target->key        = key;
        target->recipe     = recipe;
        target->occupied   = true;
        ++count_;
    }

  private:
    static constexpr std::size_t kInitialSlots = 8U;

    Slot* locateEmpty(const RecipeKey& key) noexcept
    {
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = RecipeKeyHash{}(key)&mask;
        while (slots_[slot].occupied) {
            slot = (slot + 1U) & mask;
        }
        return &slots_[slot];
    }

    void rehash(const std::size_t capacity)
    {
        vn::SmallVector<Slot, kInitialSlots> replacement(capacity);
        const std::size_t                    mask = replacement.size() - 1U;
        for (const Slot& current : slots_) {
            if (!current.occupied) {
                continue;
            }
            std::size_t slot = RecipeKeyHash{}(current.key) & mask;
            while (replacement[slot].occupied) {
                slot = (slot + 1U) & mask;
            }
            replacement[slot] = current;
        }
        slots_ = std::move(replacement);
    }

  private:
    vn::SmallVector<Slot, kInitialSlots> slots_{ kInitialSlots };
    std::size_t                          count_{ 0U };
};

struct StoredRecipe {
    RecipeKey key{};
    bool      order_independent{ false };
    /// The recipe's opaque order-independence relies on the pass' default TestAndWrite depth policy.
    bool      pass_dependent_order{ false };
};

/**
 * @brief Groups one order-independent opaque run by recipe with flat, reused storage.
 */
class OpaqueGroups {
  public:
    template <typename EmitBatch>
    void emit(const std::span<const std::uint32_t> order,
              const std::size_t                    begin,
              const std::size_t                    end,
              const std::span<const std::uint32_t> recipe_of,
              const std::span<const StoredRecipe>  recipes,
              bool&                                requires_depth_test_and_write,
              EmitBatch&&                          emit_batch)
    {
        const std::uint32_t first_recipe  = recipe_of[order[begin]];
        bool                single_recipe = true;
        for (std::size_t index = begin + 1U; index < end; ++index) {
            if (recipe_of[order[index]] != first_recipe) {
                single_recipe = false;
                break;
            }
        }
        if (single_recipe) {
            emit_batch(first_recipe, std::span<const std::uint32_t>(order.data() + begin, end - begin));
            return;
        }
        if (group_of_.size() < recipes.size()) {
            group_of_.resize(recipes.size(), kNoGroup);
        }
        group_recipes_.clear();
        group_counts_.clear();
        grouped_.resize(end - begin);
        for (std::size_t index = begin; index < end; ++index) {
            const std::uint32_t recipe = recipe_of[order[index]];
            if (group_of_[recipe] == kNoGroup) {
                group_of_[recipe] = static_cast<std::uint32_t>(group_recipes_.size());
                group_recipes_.push_back(recipe);
                group_counts_.push_back(0U);
            }
            ++group_counts_[group_of_[recipe]];
        }
        group_starts_.resize(group_counts_.size());
        group_cursor_.resize(group_counts_.size());
        std::size_t offset = 0U;
        for (std::size_t group = 0U; group < group_counts_.size(); ++group) {
            group_starts_[group] = static_cast<std::uint32_t>(offset);
            group_cursor_[group] = group_starts_[group];
            offset += group_counts_[group];
        }
        for (std::size_t index = begin; index < end; ++index) {
            const std::uint32_t raw_index    = order[index];
            const std::uint32_t group        = group_of_[recipe_of[raw_index]];
            grouped_[group_cursor_[group]++] = raw_index;
        }
        if (group_recipes_.size() > 1U) {
            for (const std::uint32_t recipe : group_recipes_) {
                if (recipes[recipe].pass_dependent_order) {
                    requires_depth_test_and_write = true;
                }
            }
        }
        for (std::size_t group = 0U; group < group_recipes_.size(); ++group) {
            emit_batch(group_recipes_[group], std::span<const std::uint32_t>(grouped_.data() + group_starts_[group], group_counts_[group]));
        }
        for (const std::uint32_t recipe : group_recipes_) {
            group_of_[recipe] = kNoGroup;
        }
    }

  private:
    static constexpr std::uint32_t kNoGroup = std::numeric_limits<std::uint32_t>::max();

    std::vector<std::uint32_t> group_of_{};
    std::vector<std::uint32_t> group_recipes_{};
    std::vector<std::uint32_t> group_counts_{};
    std::vector<std::uint32_t> group_starts_{};
    std::vector<std::uint32_t> group_cursor_{};
    std::vector<std::uint32_t> grouped_{};
};

/**
 * @brief Whether a selected draw is transparent, using the same rule as `DrawItem::isTransparent`.
 */
bool selectedIsTransparent(const MaterialSlot& material, const float opacity) noexcept
{
    if (material.description != nullptr) {
        return alphaModeSortsTransparent(material.description->values().alpha_mode, opacity);
    }
    return alphaModeSortsTransparent(material.binding.empty() ? AlphaMode::Opaque : material.binding.resolved().alpha_mode, opacity);
}

DrawBatchRecipe publicRecipe(const StoredRecipe& stored, const DrawBatchLayout& layout)
{
    DrawBatchRecipe recipe;
    recipe.program_slot     = stored.key.program_slot;
    recipe.material_slot    = stored.key.material_slot;
    recipe.authored_state   = stored.key.authored_state;
    recipe.topology         = stored.key.topology;
    recipe.vertex_layout    = layout;
    recipe.transparent      = stored.key.transparent;
    recipe.instanced        = false;
    return recipe;
}

} // namespace

std::shared_ptr<const DrawBatchPayload> buildDrawBatchPayload(const SceneSnapshot& snapshot, const View& view)
{
    auto payload = std::make_shared<DrawBatchPayload>();
    payload->selection_revision = snapshot.selection_revision;
    if (snapshot.row_count == 0U) {
        return payload;
    }

    const Frustum frustum = Frustum::fromViewProjection(view.viewProjection());

    LayoutTable                        layouts;
    RecipeTable                        recipe_lookup;
    vn::SmallVector<StoredRecipe, 8U>  recipes;
    vn::SmallVector<SortKey, 8U>       keys;
    vn::SmallVector<std::uint32_t, 8U> recipe_of;
    vn::SmallVector<std::uint32_t, 8U> final_order;

    struct PendingBatch {
        std::uint32_t recipe{ 0 };
        std::size_t   begin{ 0 };
        std::size_t   count{ 0 };
    };

    vn::SmallVector<PendingBatch, 8U> pending_batches;
    const std::size_t                 initial_capacity = std::min<std::size_t>(snapshot.row_count, 256U);
    payload->records.reserve(initial_capacity);
    keys.reserve(initial_capacity);
    recipe_of.reserve(initial_capacity);
    final_order.reserve(initial_capacity);
    OpaqueGroups opaque_groups;

    bool unsupported = false;
    forEachSelectedDraw(static_cast<std::uint32_t>(snapshot.row_count),
                        [&snapshot](const std::uint32_t index) -> const Row& { return snapshot.row(index); },
                        *snapshot.content,
                        frustum,
                        view,
                        payload->viewport_used,
                        [&](const SelectedDrawInfo& selected) {
                            if (unsupported) {
                                return;
                            }
                            if (selected.isInstanced()) {
                                unsupported = true;
                                return;
                            }

                            const GeometryDescription* const description = selected.geometry.description.get();
                            Topology topology = Topology::Triangles;
                            if (description != nullptr) {
                                const std::span<const Primitive> primitives = description->primitives();
                                if (selected.draw.primitive_index < primitives.size()) {
                                    topology = primitives[selected.draw.primitive_index].topology;
                                }
                            }
                            const bool transparent = selectedIsTransparent(selected.material, selected.opacity);

                            RecipeKey key;
                            key.program_slot   = selected.program_slot;
                            key.material_slot  = selected.material_slot;
                            key.layout_index   = layouts.intern(description);
                            key.authored_state = selected.row.resolved.state;
                            key.topology       = topology;
                            key.transparent    = transparent;

                            std::uint32_t recipe_index = 0U;
                            if (!recipe_lookup.find(key, recipe_index)) {
                                recipe_index = static_cast<std::uint32_t>(recipes.size());
                                StoredRecipe stored;
                                stored.key = key;
                                stored.order_independent =
                                  isOpaqueOrderIndependent(key.authored_state, PassRenderState{}, key.topology, key.transparent);
                                stored.pass_dependent_order = stored.order_independent && !key.authored_state.depth.has_value();
                                recipes.push_back(std::move(stored));
                                recipe_lookup.insertNew(key, recipe_index);
                            }

                            DrawBatchRecord record;
                            record.model_matrix       = selected.world;
                            record.geometry_slot      = selected.row.own.body.geometry_slot;
                            record.primitive_index    = selected.draw.primitive_index;
                            record.opacity            = selected.opacity;
                            record.reverses_winding   = selected.world.determinant() < 0.0;

                            payload->records.push_back(record);
                            recipe_of.push_back(recipe_index);
                            keys.push_back(makeSortKeyFor(transparent,
                                                          selected.row.resolved.draw_order,
                                                          selected.row.resolved.layers,
                                                          selected.sort_box,
                                                          selected.world,
                                                          view.camera.view,
                                                          (static_cast<std::uint64_t>(selected.row_index) << 32U) |
                                                            selected.draw.primitive_index));
                        });
    if (unsupported) {
        return nullptr;
    }

    const std::size_t count = payload->records.size();
    // A culled or filtered view must not keep a large slack capacity on the cached payload; the walk grows from a
    // small initial reservation, and anything still above 2x is released before batches take their spans.
    if (payload->records.capacity() > count * 2U + 8U) {
        payload->records.shrink_to_fit();
    }
    final_order.reserve(count);

    const auto emit_batch = [&](const std::uint32_t recipe_index, const std::span<const std::uint32_t> raw_indices) {
        if (raw_indices.empty()) {
            return;
        }
        const std::size_t begin = final_order.size();
        for (const std::uint32_t raw_index : raw_indices) {
            final_order.push_back(raw_index);
        }
        pending_batches.push_back(PendingBatch{ recipe_index, begin, raw_indices.size() });
    };
    const auto finish_batches = [&]() {
        // Permute the records into derived batch order in place; final_order[position] names the walk-order record
        // that belongs at that position. Moving the records once replaces the old second record array and copy.
        for (std::size_t start = 0U; start < count; ++start) {
            if (final_order[start] == start) {
                continue;
            }
            DrawBatchRecord held   = payload->records[start];
            std::size_t     cursor = start;
            while (final_order[cursor] != start) {
                const std::size_t source = final_order[cursor];
                payload->records[cursor] = std::move(payload->records[source]);
                final_order[cursor]      = static_cast<std::uint32_t>(cursor);
                cursor                   = source;
            }
            final_order[cursor]      = static_cast<std::uint32_t>(cursor);
            payload->records[cursor] = std::move(held);
        }
        payload->batches.reserve(std::min(count, recipes.size()));
        for (const PendingBatch& pending : pending_batches) {
            const StoredRecipe& stored = recipes[pending.recipe];
            DrawBatch           batch;
            batch.recipe  = publicRecipe(stored, layouts.layouts[stored.key.layout_index]);
            batch.records = std::span<const DrawBatchRecord>(payload->records.data() + pending.begin, pending.count);
            payload->batches.push_back(std::move(batch));
        }
    };
    if (count == 1U) {
        // A single draw needs no sort and no indirect-run split: emit its one batch directly.
        const std::uint32_t one = 0U;
        emit_batch(recipe_of.front(), std::span<const std::uint32_t>(&one, 1U));
        finish_batches();
        return payload;
    }

    vn::SmallVector<std::uint32_t, 8U> order(count);
    std::iota(order.begin(), order.end(), 0U);
    std::sort(order.begin(), order.end(), [&keys](const std::uint32_t lhs, const std::uint32_t rhs) { return keys[lhs] < keys[rhs]; });

    const auto same_segment = [&keys, &order](const std::size_t lhs, const std::size_t rhs) noexcept {
        const SortKey& left  = keys[order[lhs]];
        const SortKey& right = keys[order[rhs]];
        return left.draw_order == right.draw_order && left.layer == right.layer && left.transparent == right.transparent;
    };

    std::size_t position = 0U;
    while (position < count) {
        std::size_t segment_end = position + 1U;
        while (segment_end < count && same_segment(position, segment_end)) {
            ++segment_end;
        }
        const bool transparent = keys[order[position]].transparent;
        if (transparent) {
            // Transparent draws are order-sensitive: exact SortKey order, grouping only consecutive equal recipes.
            std::size_t run = position;
            while (run < segment_end) {
                const std::uint32_t recipe_index = recipe_of[order[run]];
                std::size_t         end          = run + 1U;
                while (end < segment_end && recipe_of[order[end]] == recipe_index) {
                    ++end;
                }
                emit_batch(recipe_index, std::span<const std::uint32_t>(order.data() + run, end - run));
                run = end;
            }
            position = segment_end;
            continue;
        }

        // Opaque segment: order-independent runs are grouped by recipe; order-sensitive draws are hard boundaries.
        std::size_t run = position;
        while (run < segment_end) {
            const std::uint32_t recipe_index = recipe_of[order[run]];
            if (!recipes[recipe_index].order_independent) {
                std::size_t end = run + 1U;
                while (end < segment_end && !recipes[recipe_of[order[end]]].order_independent &&
                       recipe_of[order[end]] == recipe_index)
                {
                    ++end;
                }
                emit_batch(recipe_index, std::span<const std::uint32_t>(order.data() + run, end - run));
                run = end;
                continue;
            }

            std::size_t end = run + 1U;
            while (end < segment_end && recipes[recipe_of[order[end]]].order_independent) {
                ++end;
            }
            opaque_groups.emit(order, run, end, recipe_of, recipes, payload->requires_depth_test_and_write, emit_batch);
            run = end;
        }
        position = segment_end;
    }

    finish_batches();
    return payload;
}

} // namespace detail

VN_GRAPHICS_NS_END
