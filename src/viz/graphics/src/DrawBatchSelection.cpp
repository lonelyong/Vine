#include "DrawBatchSelection.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/graphics/MaterialParameters.hpp>
#include <vine/graphics/StateResolution.hpp>

#include "DrawBatchHash.hpp"
#include "DrawListBake.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{
namespace
{

/**
 * @brief The interned vertex layouts of one selection; records carry an index so no per-record layout vector is built.
 */
struct LayoutTable {
    std::vector<DrawBatchLayout>                     layouts{};
    std::unordered_map<std::size_t, std::vector<std::uint32_t>> buckets{};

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
        const std::size_t hash  = hashOf(description);
        auto&             bucket = buckets[hash];
        for (const std::uint32_t index : bucket) {
            if (matches(layouts[index], description)) {
                return index;
            }
        }
        const std::uint32_t index = static_cast<std::uint32_t>(layouts.size());
        layouts.push_back(make(description));
        bucket.push_back(index);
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

struct StoredRecipe {
    RecipeKey key{};
    bool      order_independent{ false };
    /// The recipe's opaque order-independence relies on the pass' default TestAndWrite depth policy.
    bool      pass_dependent_order{ false };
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

    LayoutTable                       layouts;
    RecipeKeyHash                     recipe_hash;
    std::unordered_map<RecipeKey, std::uint32_t, RecipeKeyHash> recipe_lookup;
    std::vector<StoredRecipe>         recipes;
    std::vector<DrawBatchRecord>      raw_records;
    std::vector<SortKey>              keys;
    std::vector<std::uint32_t>        recipe_of;
    raw_records.reserve(snapshot.row_count);
    keys.reserve(snapshot.row_count);
    recipe_of.reserve(snapshot.row_count);

    bool unsupported = false;
    forEachSelectedDraw(static_cast<std::uint32_t>(snapshot.row_count),
                        [&snapshot](const std::uint32_t index) -> const Row& { return snapshot.row(index); },
                        snapshot.content,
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
                            if (const auto found = recipe_lookup.find(key); found != recipe_lookup.end()) {
                                recipe_index = found->second;
                            }
                            else {
                                recipe_index = static_cast<std::uint32_t>(recipes.size());
                                StoredRecipe stored;
                                stored.key = key;
                                stored.order_independent =
                                  isOpaqueOrderIndependent(key.authored_state, PassRenderState{}, key.topology, key.transparent);
                                stored.pass_dependent_order = stored.order_independent && !key.authored_state.depth.has_value();
                                recipes.push_back(std::move(stored));
                                (void)recipe_lookup.emplace(std::move(key), recipe_index);
                            }

                            DrawBatchRecord record;
                            record.model_matrix       = selected.world;
                            record.geometry_slot      = selected.row.own.body.geometry_slot;
                            record.primitive_index    = selected.draw.primitive_index;
                            record.opacity            = selected.opacity;
                            record.reverses_winding   = selected.world.determinant() < 0.0;

                            raw_records.push_back(record);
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

    const std::size_t count = raw_records.size();
    std::vector<std::uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0U);
    std::sort(order.begin(), order.end(),
              [&keys](const std::uint32_t lhs, const std::uint32_t rhs) { return keys[lhs] < keys[rhs]; });

    payload->records.reserve(count);
    payload->batches.reserve(std::min(count, recipes.size()));

    const auto emit_batch = [&](const std::uint32_t recipe_index, const std::span<const std::uint32_t> raw_indices) {
        if (raw_indices.empty()) {
            return;
        }
        const std::size_t begin = payload->records.size();
        for (const std::uint32_t raw_index : raw_indices) {
            payload->records.push_back(raw_records[raw_index]);
        }
        const StoredRecipe& stored = recipes[recipe_index];
        DrawBatch           batch;
        batch.recipe  = publicRecipe(stored, layouts.layouts[stored.key.layout_index]);
        batch.records = std::span<const DrawBatchRecord>(payload->records.data() + begin, raw_indices.size());
        payload->batches.push_back(std::move(batch));
    };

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
            std::unordered_map<std::uint32_t, std::uint32_t> group_of;
            std::vector<std::uint32_t>                       group_recipes;
            std::vector<std::vector<std::uint32_t>>          group_indices;
            group_recipes.reserve(end - run);
            for (std::size_t index = run; index < end; ++index) {
                const std::uint32_t raw_index = order[index];
                const std::uint32_t recipe    = recipe_of[raw_index];
                const auto [found, inserted]  = group_of.emplace(recipe, static_cast<std::uint32_t>(group_recipes.size()));
                if (inserted) {
                    group_recipes.push_back(recipe);
                    group_indices.emplace_back();
                }
                group_indices[found->second].push_back(raw_index);
            }
            if (group_recipes.size() > 1U) {
                for (const std::uint32_t recipe : group_recipes) {
                    if (recipes[recipe].pass_dependent_order) {
                        payload->requires_depth_test_and_write = true;
                    }
                }
            }
            for (std::size_t group = 0U; group < group_recipes.size(); ++group) {
                emit_batch(group_recipes[group], group_indices[group]);
            }
            run = end;
        }
        position = segment_end;
    }

    return payload;
}

} // namespace detail

VN_GRAPHICS_NS_END
