#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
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
 * @brief A chunked, copy-on-write table: snapshots share both the chunk directory and its chunks.
 *
 * @details
 * - A copy of the table object shares the directory and every chunk pointer in it (O(1), no allocation). `push` /
 *   `replace` first clone the directory when a snapshot pins it (`use_count() != 1`), then clone only the touched
 *   chunk when that chunk is also pinned. That gives an O(1) copy, an O(chunks) first mutation after a publication
 *   and an O(chunk) incremental edit while every already-published snapshot keeps its old values untouched.
 */
template <class T>
class ContentTable
{
  public:
    static constexpr std::size_t kChunkSize = 256U;

    using Chunk     = std::vector<T>;
    using Directory = std::vector<std::shared_ptr<Chunk>>;

  public:
    ContentTable() = default;
    ContentTable(const ContentTable&)            = default;
    ContentTable& operator=(const ContentTable&) = default;
    // A move transfers the directory and clears the source count, so a moved-from table reports empty.
    ContentTable(ContentTable&& other) noexcept
      : chunks_(std::move(other.chunks_))
      , count_(std::exchange(other.count_, 0U))
    {}
    ContentTable& operator=(ContentTable&& other) noexcept
    {
        if (this != &other) {
            chunks_ = std::move(other.chunks_);
            count_  = std::exchange(other.count_, 0U);
        }
        return *this;
    }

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
        return (*chunks_)[index / kChunkSize]->at(index % kChunkSize);
    }

    const T& operator[](const std::size_t index) const
    {
        return at(index);
    }

    /// Appends @p value, cloning the directory and tail chunk only when a snapshot has pinned them.
    void push(T value)
    {
        if (count_ % kChunkSize == 0U) {
            auto chunk = std::make_shared<Chunk>();
            chunk->reserve(kChunkSize);
            chunk->push_back(std::move(value));
            mutableDirectory().push_back(std::move(chunk));
        }
        else {
            mutableTailChunk().push_back(std::move(value));
        }
        ++count_;
    }

    /// Replaces the entry at @p index, copying only its directory/chunk when a snapshot has pinned them.
    void replace(const std::size_t index, T value)
    {
        assert(index < count_);
        mutableChunk(index / kChunkSize)[index % kChunkSize] = std::move(value);
    }

    /**
     * @brief Replaces @p count entries starting at @p first with @p values, cloning each touched shared chunk once.
     *
     * @details
     * - This is the bounded replacement used when a geometry re-resolves its primitive bindings with an unchanged
     *   count: reusing its old range keeps the draw-binding table bounded by the live geometry shapes instead of
     *   appending a new range on every material edit, while any already-published snapshot keeps its own old chunk.
     *
     * @param first  First slot to replace; `first + values.size()` must not exceed `size()`.
     * @param values Replacement values, in slot order.
     */
    void replaceRange(const std::size_t first, const std::span<const T> values)
    {
        assert(first <= count_ && values.size() <= count_ - first);
        std::size_t cursor    = first;
        std::size_t remaining = values.size();
        std::size_t position  = 0U;
        while (remaining != 0U) {
            const std::size_t chunk_index  = cursor / kChunkSize;
            const std::size_t chunk_offset = cursor % kChunkSize;
            const std::size_t available    = std::min(remaining, kChunkSize - chunk_offset);
            Chunk&            chunk        = mutableChunk(chunk_index);
            for (std::size_t index = 0U; index < available; ++index) {
                chunk[chunk_offset + index] = values[position + index];
            }
            cursor += available;
            position += available;
            remaining -= available;
        }
    }

  private:
    Directory& mutableDirectory()
    {
        if (chunks_ == nullptr) {
            chunks_ = std::make_shared<Directory>();
        }
        else if (chunks_.use_count() != 1U) {
            chunks_ = std::make_shared<Directory>(*chunks_);
        }
        return *chunks_;
    }

    Chunk& mutableChunk(const std::size_t chunk_index)
    {
        Directory&              directory = mutableDirectory();
        std::shared_ptr<Chunk>& chunk     = directory[chunk_index];
        if (chunk.use_count() != 1U) {
            chunk = std::make_shared<Chunk>(*chunk);
        }
        return *chunk;
    }

    Chunk& mutableTailChunk()
    {
        return mutableChunk(chunks_->size() - 1U);
    }

  private:
    std::shared_ptr<Directory> chunks_{};
    std::size_t                count_{ 0 };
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
