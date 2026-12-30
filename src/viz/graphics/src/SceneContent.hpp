#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/// Sentinel for a row that names no geometry (container or invisible drawable).
inline constexpr std::uint32_t kNoGeometrySlot = std::numeric_limits<std::uint32_t>::max();

/**
 * @brief One resolved primitive binding of a geometry: the content-side half of what the select reads.
 *
 * @details
 * - A geometry owns one entry per primitive in the immutable content table; every placement of that geometry
 *   shares the same binding slots. The inherited material/program remain the row's resolved slot indices, so a
 *   `StateNode` edit never rewrites every primitive binding.
 */
struct DrawBinding {
    std::uint32_t      primitive_index{ 0 };
    /// Non-zero when the primitive (or geometry default) names a material; 0 means inherit the row's resolved slot.
    std::uint32_t      material_slot{ 0 };
    /// Non-zero when the primitive (or geometry default) names a program; 0 means inherit the row's resolved slot.
    std::uint32_t      program_slot{ 0 };
    BufferSlice<float> instance_transforms{};
    std::uint32_t      first_instance{ 0 };
    std::uint32_t      instance_count{ 0 };
    bool               drawn{ true };

    bool operator==(const DrawBinding& other) const noexcept = default;
};

/**
 * @brief One geometry identity: its live lease, immutable shape and the range of primitive bindings it owns.
 */
struct GeometrySlot {
    sptr<Geometry>                    geometry{};
    sptr<const GeometryDescription>   description{};
    std::uint32_t                     draw_begin{ 0 };
    std::uint32_t                     draw_count{ 0 };

    bool operator==(const GeometrySlot& other) const noexcept = default;
};

/// One unique material binding and its immutable values at the snapshot's revision (slot 0 is the empty binding).
struct MaterialSlot {
    MaterialBinding                 binding{};
    sptr<const MaterialDescription> description{};

    bool operator==(const MaterialSlot& other) const noexcept = default;
};

/// One unique program and its immutable text at the snapshot's revision (slot 0 is "no program").
struct ProgramSlot {
    sptr<ShaderProgram>                    program{};
    sptr<const ShaderProgramDescription>   description{};

    bool operator==(const ProgramSlot& other) const noexcept = default;
};

/**
 * @brief A chunked, copy-on-write table: snapshots share chunks; a mutating bake copies only the touched chunk.
 *
 * @details
 * - A copy of the table object shares every chunk pointer. `push` / `replace` mutate a chunk in place only when the
 *   bake is its sole owner (`use_count() == 1`), otherwise they clone the one chunk before changing it. That gives
 *   an O(1) amortised build and an O(chunk) incremental edit while every already-published snapshot keeps its old
 *   values untouched.
 */
template <class T>
class ContentTable
{
  public:
    static constexpr std::size_t kChunkSize = 256U;

    using Chunk = std::vector<T>;

  public:
    std::size_t size() const noexcept
    {
        return count_;
    }

    bool empty() const noexcept
    {
        return count_ == 0U;
    }

    const T& at(const std::size_t index) const
    {
        assert(index < count_);
        return chunks_[index / kChunkSize]->at(index % kChunkSize);
    }

    const T& operator[](const std::size_t index) const
    {
        return at(index);
    }

    /// Appends @p value, cloning only a shared tail chunk when a snapshot has pinned it.
    void push(T value)
    {
        if (count_ % kChunkSize == 0U) {
            auto chunk = std::make_shared<Chunk>();
            chunk->reserve(kChunkSize);
            chunk->push_back(std::move(value));
            chunks_.push_back(std::move(chunk));
        }
        else {
            Chunk& tail = mutableTailChunk();
            tail.push_back(std::move(value));
        }
        ++count_;
    }

    /// Replaces the entry at @p index, copying only its chunk when that chunk is shared with a snapshot.
    void replace(const std::size_t index, T value)
    {
        assert(index < count_);
        const std::size_t chunk_index  = index / kChunkSize;
        const std::size_t chunk_offset = index % kChunkSize;
        if (chunks_[chunk_index].use_count() == 1U) {
            (*chunks_[chunk_index])[chunk_offset] = std::move(value);
            return;
        }
        auto copy = std::make_shared<Chunk>(*chunks_[chunk_index]);
        (*copy)[chunk_offset] = std::move(value);
        chunks_[chunk_index]  = std::move(copy);
    }

  private:
    Chunk& mutableTailChunk()
    {
        auto& last = chunks_.back();
        if (last.use_count() == 1U) {
            return *last;
        }
        auto copy  = std::make_shared<Chunk>(*last);
        chunks_.back() = std::move(copy);
        return *chunks_.back();
    }

  private:
    std::vector<std::shared_ptr<Chunk>> chunks_{};
    std::size_t                         count_{ 0 };
};

/**
 * @brief The immutable content tables of one scene publication.
 *
 * @details
 * - Rows carry slot indices and values only; geometry shapes, material/program descriptions and primitive bindings
 *   live here once. A value edit replaces a material/program slot description (one chunk copy) without touching
 *   rows; an old snapshot keeps its old content chunks.
 * - Slots are append-only within a publication lineage: a geometry slot keeps its index across a shape refresh and
 *   a material/program slot keeps its index across a value refresh, so a row/selection reference stays valid.
 */
struct SceneContent {
    ContentTable<GeometrySlot> geometries{};
    ContentTable<DrawBinding>  draws{};
    ContentTable<MaterialSlot> materials{};
    ContentTable<ProgramSlot>  programs{};

    SceneContent()
    {
        // Slot 0 is the sentinel every row/slot refers to for "inherit" or "no material/program".
        materials.push(MaterialSlot{});
        programs.push(ProgramSlot{});
    }
};

} // namespace detail

VN_GRAPHICS_NS_END
