#pragma once

#include "brep_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "Assembly.hpp"
#include "Backend.hpp"
#include "Body.hpp"
#include "Part.hpp"
#include "TopologyMap.hpp"

VN_BREP_NS_BEGIN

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

    /// Whether edges are emitted into line chunk entries using the generic line-mesh family; when faces are
    /// tessellated, each edge polyline reuses the boundary polygon of an adjacent face triangulation.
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
 * @brief One expanded source placement in the paired generic model's node table.
 *
 * @details
 * - `path` names the occurrence path from the assembly snapshot root to this model node; the empty path names the
 *   root assembly node. A shared assembly definition expands into one model subtree per placement, and each
 *   placement keeps a distinct path even when occurrence ids inside the shared definition repeat.
 * - `part` names the referenced part definition for a part-instance node and is invalid for an assembly node.
 */
struct AssemblyNodeRecord {
    OccurrencePath path;  ///< Occurrence path from the snapshot root; empty for the root node.
    PartId         part;  ///< Referenced part definition for a part node; invalid for an assembly node.
};

/**
 * @brief One body definition's derived projection inside an `AssemblyTopology`.
 *
 * @details
 * - `part` and `body` are stable source definition ids, so the record stays addressable across snapshots while the
 *   derived projection itself is paired with one model revision.
 * - `topology_map` maps the body's revision-local face/edge ordinals to spans in the paired generic model; its
 *   `ElementSpan::entry` values are indices into the assembly model's entries, shared by every placement of the part.
 * - `entries` lists the generic model entries that hold this body's chunks; empty when the body produced no geometry.
 */
struct AssemblyBodyRecord {
    PartId                      part;           ///< Stable source part definition id.
    BodyId                      body;           ///< Stable source body definition id.
    vn::sptr<const TopologyMap> topology_map;   ///< Topology map for the body revision; never null in a filled result.
    std::vector<std::uint32_t>  entries;        ///< Generic model entry indices holding this body's chunks.
};

/**
 * @brief The B-rep sidecar paired with a tessellated assembly's generic model.
 *
 * @details
 * - One record per source body carries its stable part/body ids and `TopologyMap`; one node record per generic model
 *   node carries its source occurrence path and part definition id. The mapping from a display node and entry to a
 *   body resolves through both tables, so one shared part definition is tessellated once and every placement keeps
 *   its own source path.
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
     * @param bodies Per-body topology records in ascending part/body id order.
     * @param nodes  Per-model-node source placement records in model node order.
     */
    AssemblyTopology(std::vector<AssemblyBodyRecord> bodies, std::vector<AssemblyNodeRecord> nodes);

    /**
     * @brief Returns the per-body records.
     *
     * @return Body records in part/body id order.
     */
    std::span<const AssemblyBodyRecord> bodies() const noexcept;

    /**
     * @brief Returns the source placement record for each paired model node.
     *
     * @return One record per model node, in model node order.
     */
    std::span<const AssemblyNodeRecord> nodeRecords() const noexcept;

    /**
     * @brief Finds the generic model node index for one occurrence path.
     *
     * @param path Occurrence path from the snapshot root.
     * @return Model node index, or no value when this projection has no such placement.
     */
    std::optional<std::uint32_t> nodeIndex(const OccurrencePath& path) const noexcept;

    /**
     * @brief Resolves a source body definition to its body record.
     *
     * @param part Stable part definition id.
     * @param body Stable body definition id inside that part.
     * @return Borrowed body record, or null when this body has no record.
     */
    vn::rptr<const AssemblyBodyRecord> body(PartId part, BodyId body) const noexcept;

    /**
     * @brief Resolves a display node/entry pair to its body record.
     *
     * @param node  Generic model node index.
     * @param entry Generic model entry index displayed by that node.
     * @return Borrowed body record, or null when the pair does not name a placed body entry.
     */
    vn::rptr<const AssemblyBodyRecord> bodyForNodeEntry(std::uint32_t node, std::uint32_t entry) const noexcept;

    /**
     * @brief Reports whether this sidecar fits the projection tree and entries of @p model.
     *
     * @details
     * - `nodeRecords()` must have one unique path per model node, the model root record must be the empty root path
     *   with no part, and every child path must extend its parent's path by one occurrence id. A part node's mesh
     *   entries must be exactly the chunk entries of that part's body records; assembly and root nodes must carry no
     *   entries; every body's topology map must fit the model and address only that body's own entries
     *   (`TopologyMap::matchesModel()`), and body entries must partition the model's entries.
     *
     * @param model Model to test against; borrowed.
     * @return true when every structural reference resolves.
     */
    [[nodiscard]] bool matchesModel(const vn::models::Model& model) const;

    /**
     * @brief Reports whether this sidecar describes the expansion of @p assembly.
     *
     * @details
     * - Validates @p assembly with the shared source validator, then requires one body record per source body with
     *   matching stable ids and face/edge table counts, and one node record per expanded occurrence path with the
     *   same part target (assembly/root nodes carry an invalid part). This checks source identity and structure;
     *   `TessellatedAssembly::matches()` additionally checks the paired model's names and transforms.
     *
     * @param assembly Source assembly snapshot to compare against; borrowed.
     * @return true when this sidecar is the topology projection of @p assembly.
     */
    [[nodiscard]] bool matchesAssembly(const Assembly& assembly) const;

  private:
    std::vector<AssemblyBodyRecord> bodies_;
    std::vector<AssemblyNodeRecord> nodes_;
    std::unordered_map<OccurrencePath, std::uint32_t, OccurrencePathHash> node_by_path_;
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
 * - The cache holds at most `capacity()` body revisions. When a store would exceed it, the least recently used
 *   revision (lookup or store refreshes recency) is evicted; eviction only drops a derived entry, so a later
 *   projection recomputes it and answers identically. A capacity of zero stores nothing.
 * - Entry lookup/store/eviction are internally synchronized, so a document may own one cache while a worker
 *   projection borrows it. The lock guards only the derived-map bookkeeping; backend tessellation runs outside it.
 *   Source bodies are immutable, so concurrent projections that share a cache observe the same answers.
 */
class VN_BREP_API TessellationCache {
  public:
    /// Default maximum number of cached body revisions; a conservative fixed bound, not a measured tuning value.
    static constexpr std::size_t kDefaultCapacity = 64u;

  public:
    /**
     * @brief Constructs an empty cache with `kDefaultCapacity` entries.
     */
    TessellationCache();

    /**
     * @brief Constructs an empty cache with an explicit maximum entry count.
     *
     * @param capacity Maximum number of cached body revisions; zero stores nothing.
     */
    explicit TessellationCache(std::size_t capacity);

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
     * @brief Returns the maximum number of cached body revisions.
     *
     * @return Configured capacity; zero means the cache stores nothing.
     */
    std::size_t capacity() const noexcept;

    /**
     * @brief Sets the maximum number of cached body revisions and evicts overflow in least-recently-used order.
     *
     * @details
     * - Lowering the capacity immediately drops the least recently used entries until `size() <= capacity()`.
     *   Raising it keeps the current entries; a later store evicts only when the new bound is exceeded.
     *
     * @param capacity New maximum entry count; zero empties the cache and disables storage.
     */
    void setCapacity(std::size_t capacity);

    /**
     * @brief Returns the number of cached body revisions.
     *
     * @return Entry count; never above `capacity()`.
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
 * - `model` is a generic `models::Model` whose node tree is the expanded product structure and whose entries are the
 *   shared per-body face/edge chunk entries; `topology` is the per-body/node `AssemblyTopology` sidecar. Both
 *   describe the same source revision and are owned as one pair by the product document.
 */
struct VN_BREP_API TessellatedAssembly {
    /// Generic display model mirroring the product tree.
    vn::sptr<vn::models::Model> model;
    /// Per-body topology sidecar paired with `model`.
    vn::sptr<const AssemblyTopology> topology;

    /**
     * @brief Reports whether this projection is the valid display pair of @p assembly.
     *
     * @details
     * - Requires both `model` and `topology` non-null, the sidecar to fit the model (`matchesModel()`) and describe
     *   the source expansion (`matchesAssembly()`), and every model node to carry the name and local transform of the
     *   source occurrence its node record names. This is the one pairing check a document, opener or export calls;
     *   comparing only table counts would accept a projection of a differently placed or renamed revision.
     *
     * @param assembly Source assembly snapshot the projection must describe; borrowed.
     * @return true when this value is the paired display projection of @p assembly.
     */
    [[nodiscard]] bool matches(const Assembly& assembly) const;
};

/**
 * @brief Tessellates a B-rep assembly into a generic model plus its assembly topology sidecar.
 *
 * @details
 * - Each shared part definition is tessellated once; shared assembly definitions are expanded into model subtrees
 *   per occurrence path, where repeated placements of a part reference the same chunk entries. Assembly nodes keep
 *   their names/children and no entries; each occurrence path is unique in the projected model.
 * - The model node table reflects expanded placements while entries stay bounded by chunk budgets across source
 *   bodies; no face or edge becomes a model node. `AssemblyTopology` pairs every body record with stable part/body
 *   ids and its `TopologyMap`, and every model node with its occurrence path and part id.
 * - The returned value is null when the source graph is structurally invalid (missing ids, cycles, malformed
 *   occurrences), produces no nodes, or no requested element family produced any geometry. A body with no geometry
 *   keeps its record and an all-empty topology map.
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
 * @brief Tessellates a B-rep assembly into a generic model plus its assembly topology sidecar while reporting
 *        progress and observing cancellation.
 *
 * @details
 * - Same projection and pairing contract as `tessellateToAssembly(assembly, options, cache)`.
 * - @p progress is consumed by the call: each body gets a portion, the OCCT mesher reports its own progress through
 *   a private adapter, and extraction phases observe the range's cancellation. A cancelled projection returns null
 *   and never mutates the source or cache entries for an unfinished body.
 *
 * @param assembly Source assembly snapshot; borrowed.
 * @param options  Deflection, angle, normal and face/edge selection options.
 * @param cache    Optional derived body cache owned outside the source; may be null.
 * @param progress Caller-owned progress portion for this projection; empty = unobserved.
 * @return The paired projection, or null when nothing could be produced or the run was cancelled.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedAssembly> tessellateToAssembly(
  const Assembly& assembly, const TessellationOptions& options, TessellationCache* cache,
  vn::progress::ProgressRange progress);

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
 *   restart. When faces are tessellated, each edge's polyline is copied from the boundary polygon of an adjacent face
 *   triangulation, so edge segments coincide with the face mesh; free edges and edge-only requests discretize the
 *   curve with `deflection`.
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
 * @brief Tessellates one B-rep solid into a paired model and topology map while reporting progress and observing
 *        cancellation.
 *
 * @details
 * - Same result contract as `tessellateToModel(shape, options)`.
 * - @p progress is consumed by the call; a cancelled request returns null without mutating the solid.
 *
 * @param shape    The solid to tessellate.
 * @param options  Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @param progress Caller-owned progress portion for this projection; empty = unobserved.
 * @return The paired model and topology map, or null when nothing was produced or the run was cancelled.
 */
[[nodiscard]] VN_BREP_API vn::sptr<TessellatedModel> tessellateToModel(
  const vn::models::BrepShape& shape, const TessellationOptions& options, vn::progress::ProgressRange progress);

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

/**
 * @brief Triangulates one B-rep solid into one triangle mesh while reporting progress and observing cancellation.
 *
 * @details
 * - Same result contract as `tessellateToMesh(shape, options)`.
 * - @p progress is consumed by the call; a cancelled request returns null without mutating the solid.
 *
 * @param shape    The solid to triangulate.
 * @param options  Deflection, angular tolerance, normal production and which parts of the solid to convert.
 * @param progress Caller-owned progress portion for this projection; empty = unobserved.
 * @return The triangle mesh, or null when nothing was produced or the run was cancelled.
 */
[[nodiscard]] VN_BREP_API vn::sptr<vn::models::TriangleMesh> tessellateToMesh(
  const vn::models::BrepShape& shape, const TessellationOptions& options, vn::progress::ProgressRange progress);

VN_BREP_NS_END
