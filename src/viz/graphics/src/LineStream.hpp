#pragma once

#include <vine/graphics/graphics_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vine/Buffer.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/graphics/Topology.hpp>
#include <vine/math/Vector3.hpp>

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A read-only view of ONE draw's line-segment stream: positions, corners, topology and segment ordinals.
 *
 * @details
 * - The line counterpart of @ref TriangleStream: it is the single definition of "which segment is segment number
 *   `s`" for a draw, including the invalid-index and odd-corner rules. The linear world-space walk, the lazy
 *   segment-tree build and a segment-tree leaf test all read this view, so the ordinal a tree reports is the ordinal
 *   the linear walk reports.
 * - An indexed draw resolves each slot through its index buffer; a non-indexed draw reads slots in order. A corner
 *   that names no stored vertex makes its segment invalid (the linear walk skips it) without shifting the ordinals of
 *   later segments.
 * - `Topology::Lines` pairs corners `(2i, 2i+1)` and ignores a trailing odd corner. `Topology::LineStrip` forms one
 *   segment per consecutive pair `(i, i+1)`.
 * - It borrows the geometry's channel and primitive for one call; the view must not outlive the geometry or its
 *   buffers.
 */
class LineSegmentView
{
  public:
    /**
     * @brief Resolves draw @p draw of @p geometry as a line-segment stream.
     *
     * @param geometry Geometry to read.
     * @param draw     Primitive index.
     */
    LineSegmentView(const Geometry& geometry, std::size_t draw);

    /** @brief Returns whether the draw is a line primitive with usable position data. */
    bool valid() const noexcept
    {
        return valid_;
    }

    /** @brief Returns the number of segment slots (including slots whose corners resolve invalid). */
    std::size_t segmentCount() const noexcept
    {
        return segment_count_;
    }

    /**
     * @brief Resolves segment @p ordinal to its two local-space endpoints.
     *
     * @param ordinal Segment ordinal in [0, segmentCount()).
     * @param a       Receives the first endpoint.
     * @param b       Receives the second endpoint.
     * @return true when both corner slots name stored vertices; false for an out-of-range ordinal or an invalid
     *         corner (the linear walk skips those).
     */
    bool segmentAt(std::size_t ordinal, vn::math::Vec3d& a, vn::math::Vec3d& b) const
    {
        if (!valid_ || ordinal >= segment_count_) {
            return false;
        }
        std::size_t first_slot  = 0;
        std::size_t second_slot = 0;
        if (primitive_->topology == Topology::Lines) {
            first_slot  = ordinal * 2u;
            second_slot = first_slot + 1u;
        }
        else {
            first_slot  = ordinal;
            second_slot = ordinal + 1u;
        }
        std::uint32_t first  = 0;
        std::uint32_t second = 0;
        if (!resolve(first_slot, first) || !resolve(second_slot, second)) {
            return false;
        }
        a = point(first);
        b = point(second);
        return true;
    }

  private:
    /**
     * @brief Resolves one corner slot to the vertex index it names.
     *
     * @param slot Corner slot in the stream.
     * @param out  Receives the vertex index.
     * @return true when the slot names a stored position.
     */
    bool resolve(std::size_t slot, std::uint32_t& out) const noexcept
    {
        if (slot >= cornerCount()) {
            return false;
        }
        const std::size_t index = indexed_ ? static_cast<std::size_t>(indices_[slot]) : slot;
        if (index >= positions_->vertexCount()) {
            return false;
        }
        out = static_cast<std::uint32_t>(index);
        return true;
    }

    /** @brief Returns the corner count the topology reads. */
    std::size_t cornerCount() const noexcept
    {
        return indexed_ ? indices_.size() : positions_->vertexCount();
    }

    /** @brief Reads one vertex position in the geometry's local space. */
    vn::math::Vec3d point(std::size_t vertex) const
    {
        if (positions_->components == 3u) {
            const vn::math::Vec3f p = positions_->vec3View()[vertex];
            return vn::math::Vec3d(p.x, p.y, p.z);
        }
        const std::array<float, 3> p = positions_->xyz(vertex);
        return vn::math::Vec3d(p[0], p[1], p[2]);
    }

    const AttributeChannel*             positions_{ nullptr };
    const Primitive*                    primitive_{ nullptr };
    std::span<const std::uint32_t>      indices_{};
    std::size_t                         segment_count_{ 0 };
    bool                                indexed_{ false };
    bool                                valid_{ false };
};

inline LineSegmentView::LineSegmentView(const Geometry& geometry, std::size_t draw)
{
    primitive_ = geometry.primitive(draw);
    positions_ = geometry.buffer(attributeLocation(VertexAttribute::Position));
    if (primitive_ == nullptr || positions_ == nullptr || positions_->values == nullptr ||
        positions_->components < 3u || positions_->empty()) {
        return;
    }
    if (primitive_->topology != Topology::Lines && primitive_->topology != Topology::LineStrip) {
        return;
    }
    indices_ = primitive_->indices.span();
    // The existing line walk treats an empty resolved span as non-indexed (the index buffer contributes no corners).
    indexed_       = !indices_.empty();
    const std::size_t corners = indexed_ ? indices_.size() : positions_->vertexCount();
    segment_count_ = primitive_->topology == Topology::Lines ? corners / 2u : (corners >= 2u ? corners - 1u : 0u);
    valid_         = true;
}

VN_GRAPHICS_NS_END
