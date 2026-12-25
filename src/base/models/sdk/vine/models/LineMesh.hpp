#pragma once

#include <vine/models/models_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vine/models/Mesh.hpp>

VN_MODELS_NS_BEGIN

/**
 * @brief A line/segment mesh whose optional index buffer pairs vertices into independent segments.
 *
 * @details
 * - Every two consecutive corners form one line segment; without indices the corners are read in vertex order, with
 *   indices they name the vertices in `positions()`. The pair is independent: a line mesh never joins two consecutive
 *   segments across a shared vertex, which is the `Topology::Lines` shape the renderer and picker consume.
 * - The mesh is filled through the setters inherited from `Mesh` (setPositions() and optionally setIndices()); the
 *   index buffer must hold an even number of entries and every entry must name a stored vertex.
 * - It carries no face topology: `triangleCount()` is zero and `segmentCount()` / `segmentAt()` are the line
 *   topology queries. A consumer that needs triangles (the mesh exporter, for example) handles the line type
 *   explicitly rather than reading a convert result that does not exist.
 */
class LineMesh : public Mesh {
    VN_OBJECT_META(LineMesh, Mesh);

  public:
    /**
     * @brief Constructs an empty line mesh.
     */
    LineMesh()
      : Mesh(ShapeType::LineMesh)
    {}

    /**
     * @brief Returns the number of independent line segments.
     *
     * @return Segment count (`corners / 2`).
     */
    std::size_t segmentCount() const override
    {
        return (this->hasIndices() ? this->indices().size() : this->vertexCount()) / 2u;
    }

    /**
     * @brief Returns the two vertex indices of the segment at @p segment.
     *
     * @param segment Segment ordinal, below segmentCount().
     * @return The two vertex indices, or std::nullopt when the segment does not exist or an index is out of range.
     */
    std::optional<std::array<std::uint32_t, 2>> segmentAt(std::size_t segment) const override
    {
        if (segment >= segmentCount()) {
            return std::nullopt;
        }
        const std::size_t   first    = segment * 2u;
        const std::uint32_t a        = this->hasIndices() ? this->indices()[first] : static_cast<std::uint32_t>(first);
        const std::uint32_t b        = this->hasIndices() ? this->indices()[first + 1u] : static_cast<std::uint32_t>(first + 1u);
        const std::size_t   vertices = this->vertexCount();
        if (a >= vertices || b >= vertices) {
            return std::nullopt;
        }
        return std::array<std::uint32_t, 2>{ a, b };
    }

    /**
     * @brief Reports whether the vertices and paired corners form a valid line mesh.
     *
     * @return true when there is at least one segment and every corner names a stored vertex.
     */
    bool isValid() const override
    {
        if (this->positions_->empty()) {
            return false;
        }
        const std::size_t corner_count = this->hasIndices() ? this->indices().size() : this->vertexCount();
        if (corner_count == 0u || corner_count % 2u != 0u) {
            return false;
        }
        if (this->hasIndices()) {
            for (const std::uint32_t index : this->indices()) {
                if (index >= this->vertexCount()) {
                    return false;
                }
            }
        }
        return true;
    }
};

VN_MODELS_NS_END
