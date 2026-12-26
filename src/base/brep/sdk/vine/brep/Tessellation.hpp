#pragma once

#include "brep_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "Backend.hpp"
#include "TopologyMap.hpp"

VN_BREP_NS_BEGIN

class Assembly;

/**
 * @brief Options that trade triangle count against how closely the mesh follows a curved face, and select which
 *        parts of the solid the tessellation converts.
 */
struct TessellationOptions {
    /// Maximum distance between a face and the triangles that stand in for it, in the solid's units.
    double deflection{ 1.0 };

    /// Maximum angle between the normals of two adjacent triangles inside one curved face, in radians.
    double angle{ 0.5 };

    /// Whether a normal is produced for every vertex; false keeps positions and indices only.
    bool compute_normals{ true };

    /// Whether faces are triangulated into face chunk entries of the model.
    bool faces{ true };

    /// Whether edges are discretized into line chunk entries of the model using the generic line-mesh family.
    bool edges{ false };
};

/**
 * @brief The materialised tessellation result: a generic model paired with the topology map of the same revision.
 *
 * @details
 * - `model` holds one solid node referring to bounded face and/or edge chunk entries; `topology_map` holds the ordered
 *   face and edge element records of the solid, with an `ElementSpan` on each element whose chunk geometry exists.
 * - Both values describe the same solid and must be kept together by their owner. The topology map is not stored on
 *   the model or on any geometry value; the document slot owns the pair and its revision token.
 */
struct TessellatedModel {
    /// Generic model holding the solid node and its bounded chunk entries.
    vn::sptr<vn::models::Model> model;
    /// Ordered face/edge element records paired with `model`.
    vn::sptr<const TopologyMap> topology_map;
};

/**
 * @brief One body's derived placement inside an `AssemblyTopology`.
 *
 * @details
 * - `part` indexes the source `Assembly`'s shared part definitions and `body` indexes that part's body list.
 * - `topology_map` maps the body's revision-local face/edge ordinals to spans in the paired generic model; its
 *   `ElementSpan::entry` values are indices into the assembly model's entries, shared by every instance of the part.
 * - `entries` lists the generic model entries that hold this body's chunks; empty when the body produced no geometry.
 */
struct AssemblyBodyRecord {
    std::uint32_t               part{ 0 };  ///< Index into the source assembly's part definitions.
    std::uint32_t               body{ 0 };  ///< Index into that part definition's body list.
    vn::sptr<const TopologyMap> topology_map; ///< Topology map for the body revision; never null in a filled result.
    std::vector<std::uint32_t>  entries;    ///< Generic model entry indices holding this body's chunks.
};

/**
 * @brief The B-rep sidecar paired with a tessellated assembly's generic model.
 *
 * @details
 * - One record per source body names its `TopologyMap`; `node_parts` mirrors the generic model's node table and
 *   names the part definition an instance node places (-1 for an assembly node). The mapping from a display node and
 *   entry to a body resolves through both tables, so one shared part definition is tessellated once and every
 *   instance keeps its own selection context.
 * - The sidecar is derived metadata paired with one model revision; it stores no coordinates or vertex/index buffers.
 */
class VN_BREP_API AssemblyTopology {
  public:
    /**
     * @brief Constructs an empty assembly topology.
     */
    AssemblyTopology();

    /**
     * @brief Constructs an assembly topology sidecar.
     *
     * @param bodies Per-body topology records in part/body order.
     * @param node_parts Part index per generic model node, or -1 for an assembly node.
     */
    AssemblyTopology(std::vector<AssemblyBodyRecord> bodies, std::vector<std::int32_t> node_parts);

    /**
     * @brief Returns the per-body records.
     *
     * @return Body records in part/body order.
     */
    std::span<const AssemblyBodyRecord> bodies() const noexcept;

    /**
     * @brief Returns the part index aligned with the paired model's node table.
     *
     * @return One entry per model node; -1 for an assembly node.
     */
    std::span<const std::int32_t> nodeParts() const noexcept;

    /**
     * @brief Resolves a display node/entry pair to its body record.
     *
     * @param node  Generic model node index.
     * @param entry Generic model entry index displayed by that node.
     * @return Borrowed body record, or null when the pair does not name a placed body entry.
     */
    vn::rptr<const AssemblyBodyRecord> bodyForNodeEntry(std::uint32_t node, std::uint32_t entry) const noexcept;

    /**
     * @brief Reports whether this sidecar fits @p model structurally.
     *
     * @details
     * - `nodeParts()` must have one entry per model node; every body topology map must fit the model's entries
     *   (`TopologyMap::matchesModel()`), every body entry must exist, and every node part index must name a part
     *   that has a record in this sidecar.
     *
     * @param model Model to test against; borrowed.
     * @return true when every structural reference resolves.
     */
    [[nodiscard]] VN_BREP_API bool matchesModel(const vn::models::Model& model) const;

  private:
    std::vector<AssemblyBodyRecord> bodies_;
    std::vector<std::int32_t>       node_parts_;
};

class TessellationCacheAccess;

/**
 * @brief Derived per-body tessellation results kept by an owner outside the source.
 *
 * @details
 * - Entries are keyed by an immutable `Body` revision object and hold its tessellated chunk entries plus local
 *   face/edge records; an unchanged body revision therefore reuses the same mesh buffers across projections while
 *   an edited body (a new revision) misses and is tessellated once. The cache owns a shared reference to each keyed
 *   body so an evicted source snapshot cannot leave a dangling key or let a new object reuse the address.
 * - An entry is reused only for the exact `TessellationOptions` it was produced with; a different option set
 *   recomputes and replaces it. The cache never changes a source body, never owns a projected model and may be
 *   cleared or dropped at any time without changing projection answers.
 * - It is not thread-safe; an owner uses it from one thread (typically the document's application thread). Entries
 *   are bounded only by the caller clearing or dropping the cache (`BS5`).
 */
class VN_BREP_API TessellationCache {
  public:
    /**
     * @brief Constructs an empty cache.
     */
    TessellationCache();

    ~TessellationCache();

    TessellationCache(const TessellationCache&)            = delete;
    TessellationCache& operator=(const TessellationCache&) = delete;

    /**
     * @brief Moves a cache, taking its entries and leaving @p other empty.
     *
     * @param other Cache to move from.
     */
    TessellationCache(TessellationCache&& other) noexcept;

    /// Moves a cache into this one, replacing its entries.
    TessellationCache& operator=(TessellationCache&& other) noexcept;

  public:
    /**
     * @brief Drops every cached body projection.
     */
    void clear() noexcept;

    /**
     * @brief Returns the number of cached body revisions.
     *
     * @return Entry count.
     */
    std::size_t size() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class TessellationCacheAccess;
};

/**
 * @brief The materialised projection of a B-rep assembly.
 *
 * @details
 * - `model` is a generic `models::Model` whose node tree mirrors the source product tree and whose entries are the
 *   shared per-body face/edge chunk entries; `topology` is the per-body `AssemblyTopology` sidecar. Both describe
 *   the same source revision and are owned as one pair by the product document.
 */
struct TessellatedAssembly {
    /// Generic display model mirroring the product tree.
    vn::sptr<vn::models::Model> model;
    /// Per-body topology sidecar paired with `model`.
    vn::sptr<const AssemblyTopology> topology;
};

/**
 * @brief Tessellates a B-rep assembly into a generic model plus its assembly topology sidecar.
 *
 * @details
 * - Each shared part definition is tessellated once; repeated instance nodes reference the same chunk entries and
 *   carry their local transforms in the model node tree. Assembly nodes keep their names/children and no entries.
 * - The model node count equals the source node count and the entry count is bounded by chunk budgets across bodies;
 *   no face or edge becomes a model node. `AssemblyTopology` pairs every body record with the source part/body and
 *   with its `TopologyMap`, whose spans name entries in the assembly model.
 * - The returned value is null when the source graph is structurally invalid, has no nodes, or no requested
 *   element family produced any geometry. A body with no geometry keeps its record and an all-empty topology map.
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns null and reports `hasBackend() == false`.
 *
 * @param assembly Source assembly snapshot; borrowed.
 * @param options  Deflection, angle, normal and face/edge selection options.
 * @return The paired projection, or null when nothing could be produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedAssembly>
tessellateToAssembly(const Assembly& assembly, const TessellationOptions& options = {});

/**
 * @brief Tessellates a B-rep assembly while reusing per-body projections from @p cache when their revision and
 *        options match.
 *
 * @details
 * - The projection answer is identical to the cache-less overload: each shared part definition is projected once,
 *   repeated instances share entries, and the returned model + `AssemblyTopology` pair describes the same source
 *   revision. The cache only avoids re-running the body worker for unchanged `Body` revisions; a cache hit still
 *   builds fresh `AssemblyTopology` records and a fresh model node table for this projection.
 * - Pass a null @p cache for the same behaviour as the two-argument overload.
 *
 * @param assembly Source assembly snapshot; borrowed.
 * @param options  Deflection, angle, normal and face/edge selection options.
 * @param cache    Optional derived body cache owned outside the source; may be null.
 * @return The paired projection, or null when nothing could be produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedAssembly> tessellateToAssembly(
  const Assembly& assembly, const TessellationOptions& options, TessellationCache* cache);

/**
 * @brief Tessellates a B-rep solid into one generic model plus its topology-map sidecar.
 *
 * @details
 * - The model holds one solid node (index 0) named after `shape.name()` whose `meshes` list references bounded chunk
 *   entries: face chunks are `TriangleMesh` entries and edge chunks are `LineMesh` entries. A chunk budget stops a
 *   chunk before its triangle or segment budget would be exceeded; one element larger than the budget occupies a chunk
 *   of its own and is never split across chunks. No face or edge gets its own node or mesh, and extraction tasks work
 *   over face/edge ranges rather than creating one task per element.
 * - Every entry's mesh is in the solid's own space - nothing is placed, scaled or transformed - with entry-local vertex
 *   indices and, when `compute_normals` is set, one normal per vertex. `Entry::material` is null because a B-rep
 *   declares no material. Vertices are not welded across a face seam; each face keeps its winding and triangle count.
 * - `topology_map` lists every face and edge of the solid in its own order, whatever the options asked for. A record
 *   carries an `ElementSpan { entry, first_ordinal, count, bounds }` when the element has geometry in the model and no
 *   span when it does not; records never store coordinates or duplicate index ranges.
 * - Edges use independent line segments (`LineMesh`, equivalent to `graphics::Topology::Lines` pairs), never a line
 *   strip, because consecutive edges must not connect across their shared endpoints and the engine has no primitive
 *   restart.
 * - A face the mesher could not triangulate, or whose triangulation holds no triangle, contributes no face geometry
 *   and keeps its record without a span. An edge that discretizes to fewer than two points or produces no segment is
 *   handled the same way.
 * - `tessellateToMesh()` runs the same face triangulation pass and serializes the per-face blocks directly into one
 *   `TriangleMesh`, for a caller that needs triangles and no structure.
 * - Failure is a null result: this build has no backend (ask `hasBackend()`), the solid holds no shape, or nothing
 *   the options asked for produced geometry (no face triangle or no edge segment, or both options are false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns null and reports false from `hasBackend()`.
 *
 * @param shape   The solid to tessellate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The paired model and topology map, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedModel>
tessellateToModel(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

/**
 * @brief Triangulates a B-rep solid into one triangle mesh: the direct serialization of its tessellation.
 *
 * @details
 * - Every face's block lands back to back in one mesh: each block's vertices land at a fixed base and its
 *   zero-based indices are shifted by that base. A caller that needs per-face identity uses `tessellateToModel()`'s
 *   paired topology map instead.
 * - The mesh stays in the solid's own space: nothing is placed, scaled or transformed here, so a caller applies
 *   its own transform to the result.
 * - Vertices are per face, not welded across a seam: two faces meeting at an edge keep one vertex each, because
 *   their normals differ there. The index stream is wound counter-clockwise as the owning face sees it.
 * - The result carries no bounds: a caller that needs them measures the returned positions with `Aabb::compute()`.
 * - `faces` selects the faces and `edges` the edges; this triangle-only entry point ignores `edges`, because a line
 *   segment has no triangles to serialize into a `TriangleMesh`.
 * - Failure is a null mesh: this build has no backend (ask `hasBackend()`), the solid holds no shape, or nothing the
 *   options asked for produced geometry (no triangulated face, or `faces` is false).
 *
 * @note
 * - The OpenCASCADE body is compiled only when the backend is found (`VN_BREP_HAS_OCCT`); a build without it
 *   returns a null mesh and reports false from `hasBackend()`.
 *
 * @param shape   The solid to triangulate.
 * @param options Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @return The triangle mesh, or null when nothing was produced.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::TriangleMesh>
tessellateToMesh(const vn::models::BrepShape& shape, const TessellationOptions& options = {});

VN_BREP_NS_END
