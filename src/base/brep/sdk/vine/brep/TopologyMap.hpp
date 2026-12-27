#pragma once

#include "brep_global.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/models/Model.hpp>

VN_BREP_NS_BEGIN

/**
 * @brief One B-rep element's location inside the model paired with a topology map.
 *
 * @details
 * - `entry` is the paired model's mesh entry; `first_ordinal` is the first triangle (for a face) or line segment (for
 *   an edge) in that entry's element stream; `count` is the number of elements in the span. The index range is not
 *   stored: deriving it uses the mesh's own triangle or line-pair rule, so the two values cannot drift.
 * - `bounds` is entry-local: the box of the element's positions in the entry's own coordinates, ready for a product
 *   candidate prefilter or box selection. It is derived metadata, never a second geometry store.
 */
struct ElementSpan {
    /// Index of the paired model entry that holds the element's geometry.
    std::uint32_t entry{ 0 };
    /// First triangle (face) or line-segment (edge) ordinal inside that entry.
    std::uint32_t first_ordinal{ 0 };
    /// Number of triangles (face) or line segments (edge) the element occupies.
    std::uint32_t count{ 0 };
    /// Entry-local axis-aligned bounds of the element's positions.
    vn::geom::spatial::Aabbf bounds{};
};

/**
 * @brief One face or edge record in a `TopologyMap`.
 *
 * @details
 * - A record without a span is **untessellated**: the element exists in the B-rep solid but has no geometry in the
 *   paired model yet, so it is not drawable, pickable or selectable. A record with a span is **tessellated** and
 *   resolves through the paired model entry and element ordinal.
 * - The record carries no ordinal field: its position in `TopologyMap::faces()` or `edges()` is its ordinal identity.
 */
struct ElementRecord {
    /// Geometry span when the element was tessellated; empty when only the element's ordinal exists.
    std::optional<ElementSpan> span{};
};

/**
 * @brief The B-rep topology sidecar for one solid: ordered face and edge element-record tables.
 *
 * @details
 * - The map is the derived display projection of the source `Topology`'s face and edge tables; source `Topology`
 *   also indexes vertices and shells, which have no display records here.
 * - The tables cover every face and every edge of the B-rep solid in the solid's own order, whether or not a face was
 *   triangulated or edges were requested into the paired model. A table position is the element ordinal; ordinals
 *   therefore do not renumber when tessellation options change.
 * - The map stores no coordinates, vertex/index buffers or duplicate index range. Coordinates and index bytes belong
 *   to the paired `models::Model` entries; deriving an index boundary uses the mesh's own rule.
 * - The map is a value paired with one model revision by the document that owns both. It is never stored on
 *   `models::Model`, `models::Model::Entry`, `models::BrepShape` or `graphics::Geometry`.
 */
class VN_BREP_API TopologyMap {
  public:
    /**
     * @brief Constructs an empty topology map.
     */
    TopologyMap();

    /**
     * @brief Constructs a topology map from its ordered face and edge record tables.
     *
     * @param faces Face records in face order; the vector index is the face ordinal.
     * @param edges Edge records in edge order; the vector index is the edge ordinal.
     */
    explicit TopologyMap(std::vector<ElementRecord> faces, std::vector<ElementRecord> edges);

  public:
    /**
     * @brief Returns the ordered face records.
     *
     * @return Face records; position is the face ordinal.
     */
    const std::vector<ElementRecord>& faces() const noexcept;

    /**
     * @brief Returns the ordered edge records.
     *
     * @return Edge records; position is the edge ordinal.
     */
    const std::vector<ElementRecord>& edges() const noexcept;

    /**
     * @brief Returns the face-element count.
     *
     * @return Number of face ordinals, including untessellated faces.
     */
    std::size_t faceCount() const noexcept;

    /**
     * @brief Returns the edge-element count.
     *
     * @return Number of edge ordinals, including untessellated edges.
     */
    std::size_t edgeCount() const noexcept;

    /**
     * @brief Returns one face record.
     *
     * @param ordinal Face ordinal; must be below faceCount().
     * @return Borrowed face record whose span may be empty.
     */
    const ElementRecord& face(std::uint32_t ordinal) const noexcept;

    /**
     * @brief Returns one edge record.
     *
     * @param ordinal Edge ordinal; must be below edgeCount().
     * @return Borrowed edge record whose span may be empty.
     */
    const ElementRecord& edge(std::uint32_t ordinal) const noexcept;

    /**
     * @brief Reports whether every `ElementSpan` in this map fits the entries of @p model.
     *
     * @details
     * - Untessellated records (no span) are accepted. A span must have a non-zero count, name an entry of @p model,
     *   and lie inside that entry's mesh: `first_ordinal + count` must not exceed the entry's triangle count for a
     *   face or its segment count for an edge.
     * - This is a structural fit check, not an identity check: a map from another solid with the same entry counts
     *   still fits. Pairing a map with the one model revision it was built for stays the owner's job
     *   (`AssemblyTopology`'s per-body pairing in BrepStudio).
     *
     * @param model Model to test against; borrowed.
     * @return true when every tessellated record resolves inside the entry it names; false otherwise.
     */
    [[nodiscard]] bool matchesModel(const vn::models::Model& model) const;

  private:
    std::vector<ElementRecord> faces_;
    std::vector<ElementRecord> edges_;
};

VN_BREP_NS_END
