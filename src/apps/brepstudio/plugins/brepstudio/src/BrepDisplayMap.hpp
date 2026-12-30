#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/Address.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/graphics/Geometry.hpp>

namespace brepstudio
{

/// Source topology element domain shared with `vn::brep`; display addresses use its Face and Edge tables.
using vn::brep::ElementKind;

/// Occurrence-qualified source element address shared with `vn::brep`.
using vn::brep::ElementAddress;

/// Placed body identity shared with `vn::brep`: occurrence path plus stable part/body ids.
using vn::brep::PlacedBody;

/// @return True when @p kind has a BrepStudio display table (Face or Edge).
constexpr bool isDisplayedElementKind(const ElementKind kind) noexcept
{
    return kind == ElementKind::Face || kind == ElementKind::Edge;
}

/**
 * @brief Caches one view placement-visibility predicate result per display-map placement id.
 *
 * @details
 * - Selection pruning and highlight planning ask whether a placement is visible for the selected elements or body
 *   on that placement. The first query samples the predicate and remembers the answer; placements no selected
 *   element or body touches stay unqueried, so a small selection does not sample the whole map.
 */
class PlacementVisibilityCache {
  public:
    /**
     * @brief Creates a cache for @p placement_count placements.
     *
     * @param placement_count Number of rows in `BrepDisplayMap::placements()`.
     */
    explicit PlacementVisibilityCache(const std::size_t placement_count)
      : samples_(placement_count, kUnknown)
    {}

    /**
     * @brief Answers whether @p placement is visible, sampling @p predicate on first use.
     *
     * @tparam Predicate Callable accepting `std::uint32_t` and returning bool.
     * @param placement Placement id from the display map.
     * @param predicate Placement-visibility predicate.
     * @return true when the placement is visible; false when it is hidden or out of range.
     */
    template <typename Predicate>
    bool visible(const std::uint32_t placement, Predicate&& predicate)
    {
        if (placement >= samples_.size()) {
            return false;
        }
        std::int8_t& sample = samples_[placement];
        if (sample == kUnknown) {
            sample = predicate(placement) ? 1 : 0;
        }
        return sample == 1;
    }

  private:
    static constexpr std::int8_t kUnknown = -1;
    std::vector<std::int8_t> samples_;
};

/**
 * @brief One displayed geometry leaf and the model reference it draws.
 *
 * @details
 * - `geometry` is the placement identity; `node`/`entry` name the model node and entry the leaf draws; `kind` selects
 *   the face or edge topology table of the body placed at that node/entry.
 */
struct BrepDisplayPlacement {
    vn::sptr<vn::graphics::Geometry> geometry; ///< Drawn geometry leaf.
    std::uint32_t                    node{ 0 }; ///< Model node that placed the entry.
    std::uint32_t                    entry{ 0 }; ///< Model entry index in the current revision; refreshed on reconcile.
    ElementKind                      kind{ ElementKind::Face }; ///< Display table the leaf draws (Face or Edge).
    PlacedBody                       owner{}; ///< Placed body owning the element; resolved by `BrepDisplayMap::build()`.
};

/**
 * @brief One tessellated element's triangle/segment span inside one placement's entry stream.
 *
 * @details
 * - `first_ordinal` is the first triangle (face) or line-segment (edge) ordinal in the entry's stream and `count` its
 *   length; `element` is the stable source id at that face/edge ordinal, while owner and kind come from the
 *   placement row.
 */
struct BrepDisplayRange {
    std::uint32_t       first_ordinal{ 0 };
    std::uint32_t       count{ 0 };
    vn::brep::ElementId element; ///< Stable source element id inside the placement's owner/kind table.
};

/**
 * @brief Product-owned bidirectional lookup between draw hits and source element addresses.
 *
 * @details
 * - Built from the current source assembly, its `AssemblyTopology`, and the scene placements; derived, never stored
 *   in the model, topology map or geometry. It maps `(geometry, primitive, triangle/segment ordinal)` to an
 *   occurrence-path-qualified `ElementAddress` and answers which placements display an address.
 * - Build indexes the placement rows and owners only; each body/kind's shared entry-range tables are derived on the
 *   first query for that body and kind and kept for the map's lifetime. A content revision therefore does not scan
 *   every face and edge of every unchanged body just to rebuild the address index; an untouched body's tables stay
 *   absent, and a shared body definition still owns one range table across all of its placements.
 * - A shared part definition reused by two occurrence paths has two placements with different source paths; their
 *   element addresses therefore remain distinct even though both draw the same shared chunk entry and mesh buffer.
 * - Chunk entries carry primitive 0 only. An element record without an `ElementSpan` has no placement and never maps.
 * - Lazy range-table materialization mutates map-owned derived state on const queries; the map is application-thread
 *   scene state and is not synchronized for concurrent queries.
 */
class BrepDisplayMap {
  public:
    BrepDisplayMap() = default;

    /**
     * @brief Builds the display map for one assembly revision and one scene's placements.
     *
     * @param assembly   Source assembly snapshot paired with @p topology.
     * @param topology   `AssemblyTopology` of the current projection.
     * @param placements Displayed placements in deterministic scene order.
     */
    void build(vn::sptr<const vn::brep::Assembly>            assembly,
               vn::sptr<const vn::brep::AssemblyTopology>        topology,
               std::vector<BrepDisplayPlacement>                 placements);

    /**
     * @brief Resolves a hit on a known placement to its element address.
     *
     * @param placement_index Index into placements().
     * @param primitive_index Hit primitive; only primitive 0 maps.
     * @param ordinal         Triangle ordinal (face) or line-segment ordinal (edge) inside the entry stream.
     * @return The element address, or no value when the placement/primitive/ordinal has no tessellated record.
     */
    std::optional<ElementAddress> resolve(std::uint32_t placement_index, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Resolves a hit on a geometry leaf to its element address.
     *
     * @param geometry        Hit geometry leaf.
     * @param primitive_index Hit primitive.
     * @param ordinal         Triangle or segment ordinal.
     * @return The element address, or no value when the leaf is not a mapped placement or the hit has no record.
     */
    std::optional<ElementAddress> resolve(const vn::graphics::Geometry* geometry, std::uint32_t primitive_index,
                                              std::size_t ordinal) const;

    /**
     * @brief Returns every placement that displays @p address.
     *
     * @param address Address to look up.
     * @return Placement indices in ascending placement order; empty when the address is unknown or untessellated.
     */
    [[nodiscard]] std::vector<std::uint32_t> placementsOf(const ElementAddress& address) const;

    /**
     * @brief Reports whether any placement displaying @p address satisfies @p predicate.
     *
     * @tparam Predicate Callable accepting a placement index and returning bool.
     * @param address   Address to look up.
     * @param predicate Placement predicate.
     * @return true when @p address is displayed by at least one placement accepted by @p predicate.
     */
    template <typename Predicate>
    [[nodiscard]] bool anyPlacement(const ElementAddress& address, Predicate&& predicate) const
    {
        return anyPlacement(address.owner.occurrence, address.owner.part, address.owner.body, address.kind,
                            address.element, std::forward<Predicate>(predicate));
    }

    /**
     * @brief Reports whether any placement displaying an expanded address satisfies @p predicate.
     *
     * @tparam Predicate Callable accepting a placement index and returning bool.
     * @param occurrence  Occurrence path of the placed part instance.
     * @param part        Stable part definition id.
     * @param body        Stable body definition id inside @p part.
     * @param kind        Element kind.
     * @param element     Stable source element id inside @p body.
     * @param predicate   Placement predicate.
     * @return true when the address is displayed by at least one placement accepted by @p predicate.
     */
    template <typename Predicate>
    [[nodiscard]] bool anyPlacement(const vn::brep::OccurrencePath& occurrence, vn::brep::PartId part,
                                    vn::brep::BodyId body, ElementKind kind, vn::brep::ElementId element,
                                    Predicate&& predicate) const
    {
        bool matched = false;
        (void)visitElementPlacements(
          occurrence, part, body, kind, element,
          [&](const std::uint32_t placement, const BrepDisplayRange&) {
              if (predicate(placement)) {
                  matched = true;
                  return true;
              }
              return false;
          });
        return matched;
    }

    /**
     * @brief Visits every placement that displays one source element, allocation-free.
     *
     * @details
     * - The source occurrence resolves to one projected model node; the element's `ElementSpan` names one entry, and
     *   the node's placements are indexed by entry, so the lookup is one node lookup plus one binary search over that
     *   node's chunks, independent of the number of occurrences or elements.
     *
     * @tparam Visitor Callable accepting `(std::uint32_t placement, const BrepDisplayRange& range)`.
     * @param owner   Placed body that owns the element.
     * @param kind    Element kind.
     * @param element Stable source element id inside @p owner.
     * @param visitor Callback invoked once per placement displaying the element.
     */
    template <typename Visitor>
    void forEachElementPlacement(const PlacedBody& owner, ElementKind kind, vn::brep::ElementId element,
                                 Visitor&& visitor) const
    {
        const vn::brep::ElementId one[] = { element };
        forEachElementPlacements(owner, kind, std::span<const vn::brep::ElementId>(one, 1u),
                                 std::forward<Visitor>(visitor));
    }

    /**
     * @brief Visits every placement displaying any of @p elements, resolving the owner context once.
     *
     * @details
     * - A bulk selection is the common product case (highlight planning, pruning): resolving the node, body record,
     *   topology map and source body once per owner/kind keeps the per-element work to one ordinal lookup, one span
     *   read and one node-entry placement lookup instead of repeating the owner resolution for every element.
     * - Order is deterministic: elements in the caller's order, placements in ascending placement order per element.
     *
     * @tparam Visitor Callable accepting `(std::uint32_t placement, const BrepDisplayRange& range)`.
     * @param owner    Placed body that owns all @p elements.
     * @param kind     Element kind.
     * @param elements Stable source element ids inside @p owner.
     * @param visitor  Callback invoked once per displayed (element, placement) pair.
     */
    template <typename Visitor>
    void forEachElementPlacements(const PlacedBody& owner, ElementKind kind,
                                  std::span<const vn::brep::ElementId> elements, Visitor&& visitor) const
    {
        if (!isDisplayedElementKind(kind)) {
            return;
        }
        const std::optional<OwnerContext> context = resolveOwnerContext(owner.occurrence, owner.part, owner.body);
        if (!context.has_value()) {
            return;
        }
        for (const vn::brep::ElementId element : elements) {
            const std::optional<ElementSpanLookup> lookup = elementSpanLookup(*context, kind, element);
            if (!lookup.has_value()) {
                continue;
            }
            (void)visitElementRangePlacements(
              *context, kind, *lookup,
              [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                  visitor(placement, range);
                  return false;
              });
        }
    }

    /**
     * @brief Visits every placement of one placed body and element kind, allocation-free.
     *
     * @tparam Visitor Callable accepting `(std::uint32_t placement, const BrepDisplayPlacement& row)`.
     * @param owner   Placed body to visit.
     * @param kind    Element kind (Face or Edge); other kinds have no display placements.
     * @param visitor Callback invoked once per matching placement in placement order.
     */
    template <typename Visitor>
    void forEachBodyPlacement(const PlacedBody& owner, ElementKind kind, Visitor&& visitor) const
    {
        if (!isDisplayedElementKind(kind)) {
            return;
        }
        const std::optional<OwnerContext> context = resolveOwnerContext(owner.occurrence, owner.part, owner.body);
        if (!context.has_value()) {
            return;
        }
        for (const std::uint32_t placement_index : node_placements_[context->node].by_placement) {
            const BrepDisplayPlacement& placement = placements_[placement_index];
            if (placement.kind == kind && placement.owner.part == context->part &&
                placement.owner.body == context->body) {
                visitor(placement_index, placement);
            }
        }
    }

    /**
     * @brief Returns how many tessellated elements of one kind the placed body has in this display revision.
     *
     * @details
     * - Counts the shared body range table once per body, independent of how many occurrences place it. Used by the
     *   highlight planner to detect a complete selection for one placed body without walking every selected element.
     *
     * @param owner Placed body to measure.
     * @param kind  Element kind (Face or Edge).
     * @return Element count displayed for @p owner/kind; zero for an invalid/unknown owner or other kinds.
     */
    [[nodiscard]] std::size_t displayedElementCount(const PlacedBody& owner, ElementKind kind) const;

    /**
     * @brief Builds the source element address for one displayed range of a placement.
     *
     * @param placement_index Index into placements().
     * @param range_index     Index into placementRanges(placement_index).
     * @return Address built from the placement's owner/kind and the range's stable element id; null when invalid or
     *         the placement has no resolved source owner.
     */
    [[nodiscard]] std::optional<ElementAddress> addressAt(std::uint32_t placement_index,
                                                              std::uint32_t range_index) const;

    /**
     * @brief Returns the placement that draws @p geometry.
     *
     * @param geometry Geometry leaf; may be null.
     * @return Borrowed placement, or null when @p geometry is not a placement of this map.
     */
    [[nodiscard]] const BrepDisplayPlacement* placementOf(const vn::graphics::Geometry* geometry) const noexcept;

    /**
     * @brief Returns the element ranges displayed by one placement.
     *
     * @param placement_index Index into placements().
     * @return Borrowed ranges sorted by first ordinal; empty for an invalid placement or no element spans.
     */
    [[nodiscard]] std::span<const BrepDisplayRange> placementRanges(std::uint32_t placement_index) const;

    /// @return Paint placements in deterministic scene order.
    [[nodiscard]] std::span<const BrepDisplayPlacement> placements() const noexcept
    {
        return placements_;
    }

    /// @return Source assembly paired with this map, or null for an empty map.
    [[nodiscard]] vn::rptr<const vn::brep::Assembly> assembly() const noexcept
    {
        return assembly_.get();
    }

    /// @return Projection sidecar paired with this map, or null for an empty map.
    [[nodiscard]] vn::rptr<const vn::brep::AssemblyTopology> topology() const noexcept
    {
        return topology_.get();
    }

    /// @return True when the map has no source assembly or no placements.
    [[nodiscard]] bool empty() const noexcept
    {
        return assembly_ == nullptr || topology_ == nullptr || placements_.empty();
    }

    /**
     * @brief Observability counters for the derived range tables.
     *
     * @details
     * - Cumulative over this map object's lifetime: a test or diagnostic can tell that building a display map did
     *   not materialize the element tables of untouched bodies, while the first query for a body/kind adds one.
     */
    struct Numbers {
        std::uint64_t kind_tables_built{ 0 }; ///< Per-body/kind range tables materialized on demand.
    };

    /// @return The range-table materialization totals.
    Numbers numbers() const noexcept
    {
        return Numbers{ kind_tables_built_ };
    }

  private:
    /// One body entry's element ranges shared by every placement of that body entry.
    struct EntryTable {
        std::vector<BrepDisplayRange> ranges;
    };

    /// One body definition's lazy range tables for one element kind.
    struct KindTable {
        struct EntryRef {
            std::uint32_t entry{ 0 }; ///< Model entry index.
            std::uint32_t table{ 0 }; ///< Index into @ref entries.
        };

        std::vector<EntryTable> entries;    ///< One table per displayed entry, built on first use.
        std::vector<EntryRef>   entry_refs; ///< Sorted by model entry index.
        std::size_t             elements{ 0 }; ///< Tessellated elements in this body/kind.
    };

    /// One body definition's source context and lazy range tables, parallel to `AssemblyTopology::bodies()`.
    struct BodyTable {
        const vn::brep::Topology*    source_topology{ nullptr }; ///< Source body topology, borrowed from assembly_.
        const vn::brep::TopologyMap* topology_map{ nullptr };    ///< Projection map paired with this body.
        bool                         resolved{ false };
        std::optional<KindTable>     face; ///< Materialized on the first face query for this body.
        std::optional<KindTable>     edge; ///< Materialized on the first edge query for this body.
    };

    /// One placement addressable by its node/entry pair; sorted by entry inside each node's row.
    struct NodeEntryPlacement {
        std::uint32_t entry{ 0 };     ///< Model entry index the placement draws.
        std::uint32_t placement{ 0 }; ///< Placement index into placements_.
    };

    /// The two orders in which one model node's resolved placements are visited.
    struct NodePlacements {
        std::vector<std::uint32_t>      by_placement; ///< Placement indices in ascending placement order.
        std::vector<NodeEntryPlacement> by_entry;     ///< Same placements sorted by entry, then placement.
    };

    /// The resolved source side of one placed body, reused across a body's element visits.
    struct OwnerContext {
        const BodyTable* body_table{ nullptr }; ///< Resolved body table holding source topology and projection map.
        std::uint32_t    body_index{ 0 };       ///< Index of @ref body_table in body_tables_.
        std::uint32_t    node{ 0 };             ///< Projected model node of the occurrence.
        vn::brep::PartId part{};                ///< Validated part definition id.
        vn::brep::BodyId body{};                ///< Validated body definition id.
    };

    /// One element's span plus the entry whose placement row resolves it.
    struct ElementSpanLookup {
        std::uint32_t     entry{ 0 }; ///< Model entry index named by the element's ElementSpan.
        BrepDisplayRange range{};     ///< Element span in that entry's stream.
    };

    static constexpr std::uint32_t kNoBody = 0xFFFFFFFFu;

    /// Resolves one placed body's source/display context, or nothing when the map has no record for it.
    [[nodiscard]] std::optional<OwnerContext> resolveOwnerContext(const vn::brep::OccurrencePath& occurrence,
                                                                  vn::brep::PartId part,
                                                                  vn::brep::BodyId body) const noexcept;

    /// Reads one element's span inside @p context, or nothing when it is absent or untessellated.
    [[nodiscard]] std::optional<ElementSpanLookup> elementSpanLookup(const OwnerContext& context, ElementKind kind,
                                                                     vn::brep::ElementId element) const noexcept;

    /// Visits placements of @p context's node whose entry is @p lookup.entry; stops when @p visitor returns true.
    template <typename Visitor>
    bool visitElementRangePlacements(const OwnerContext& context, ElementKind kind, const ElementSpanLookup& lookup,
                                     Visitor&& visitor) const;

    /// Visits placement/range pairs for one expanded element address; stops when @p visitor returns true.
    template <typename Visitor>
    bool visitElementPlacements(const vn::brep::OccurrencePath& occurrence, vn::brep::PartId part,
                                vn::brep::BodyId body, ElementKind kind, vn::brep::ElementId element,
                                Visitor&& visitor) const;

    /**
     * @brief Derives one body/kind's entry range tables from its resolved source topology and projection map.
     *
     * @details
     * - Untessellated records are skipped; ranges are grouped by absolute model entry and sorted by first ordinal so
     *   `resolve()` can binary-search them. Called once per body/kind by `ensureKindTable()`.
     *
     * @param body_table Resolved source/map context to derive from; borrowed.
     * @param kind       Element kind (Face or Edge).
     * @return The materialized range tables; empty when the body is unresolved.
     */
    [[nodiscard]] static KindTable deriveKindTable(const BodyTable& body_table, ElementKind kind);

    /// Materializes and returns the shared range table of one body/kind on first use.
    [[nodiscard]] const KindTable& ensureKindTable(std::uint32_t body_index, ElementKind kind) const;

    /// Finds the shared entry range table of one body/kind/entry; builds the body's kind table if needed.
    [[nodiscard]] const EntryTable* findEntryTable(std::uint32_t body_index, ElementKind kind,
                                                   std::uint32_t entry) const;

    /// Returns the shared entry table of one placement, materializing its body/kind table if needed.
    [[nodiscard]] const EntryTable* entryTableForPlacement(std::uint32_t placement_index) const;

    vn::sptr<const vn::brep::Assembly>         assembly_;
    vn::sptr<const vn::brep::AssemblyTopology> topology_;
    std::vector<BrepDisplayPlacement>          placements_;
    mutable std::vector<BodyTable>             body_tables_;
    std::vector<std::uint32_t>                 placement_body_indices_;
    std::vector<NodePlacements>                node_placements_;
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> placement_by_geometry_;
    mutable std::uint64_t                      kind_tables_built_{ 0 };
};

inline void BrepDisplayMap::build(vn::sptr<const vn::brep::Assembly> assembly,
                                  vn::sptr<const vn::brep::AssemblyTopology> topology,
                                  std::vector<BrepDisplayPlacement> placements)
{
    assembly_   = std::move(assembly);
    topology_   = std::move(topology);
    placements_ = std::move(placements);
    body_tables_.clear();
    placement_body_indices_.assign(placements_.size(), kNoBody);
    node_placements_.assign(topology_ != nullptr ? topology_->nodeRecords().size() : 0u, {});
    placement_by_geometry_.clear();
    placement_by_geometry_.reserve(placements_.size());

    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        placements_[index].owner = PlacedBody{};
        if (placements_[index].geometry != nullptr) {
            placement_by_geometry_[placements_[index].geometry.get()] = index;
        }
    }
    if (assembly_ == nullptr || topology_ == nullptr) {
        return;
    }

    const std::span<const vn::brep::AssemblyBodyRecord> bodies = topology_->bodies();
    body_tables_.resize(bodies.size());
    std::unordered_map<std::uint32_t, std::uint32_t> body_by_entry;
    std::size_t                                      entry_count = 0u;
    for (const vn::brep::AssemblyBodyRecord& body : bodies) {
        entry_count += body.entries.size();
    }
    body_by_entry.reserve(entry_count);

    for (std::size_t body_index = 0u; body_index < bodies.size(); ++body_index) {
        const vn::brep::AssemblyBodyRecord& record = bodies[body_index];
        BodyTable&                          table  = body_tables_[body_index];
        table.topology_map                         = record.topology_map.get();
        const vn::rptr<const vn::brep::Part> source_part = assembly_->part(record.part);
        const vn::rptr<const vn::brep::Body> source_body =
          source_part != nullptr ? source_part->body(record.body) : vn::rptr<const vn::brep::Body>{};
        if (table.topology_map == nullptr || source_body == nullptr) {
            continue;
        }
        table.source_topology = &source_body->topology();
        table.resolved        = true;
        for (const std::uint32_t entry : record.entries) {
            (void)body_by_entry.emplace(entry, static_cast<std::uint32_t>(body_index));
        }
    }

    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        BrepDisplayPlacement& placement = placements_[index];
        if (placement.node >= node_records.size()) {
            continue;
        }
        const vn::brep::AssemblyNodeRecord& node_record = node_records[placement.node];
        if (!node_record.part.isValid()) {
            continue;
        }
        const auto owner = body_by_entry.find(placement.entry);
        if (owner == body_by_entry.end() || owner->second >= body_tables_.size()) {
            continue;
        }
        const std::uint32_t body_index = owner->second;
        const vn::brep::AssemblyBodyRecord& record = bodies[body_index];
        if (!body_tables_[body_index].resolved || record.part != node_record.part) {
            continue;
        }
        placement.owner                 = PlacedBody{ node_record.path, record.part, record.body };
        placement_body_indices_[index]  = body_index;
        NodePlacements& node_row        = node_placements_[placement.node];
        node_row.by_placement.push_back(index);
        node_row.by_entry.push_back(NodeEntryPlacement{ placement.entry, index });
    }
    for (NodePlacements& node_row : node_placements_) {
        std::sort(node_row.by_entry.begin(), node_row.by_entry.end(),
                  [](const NodeEntryPlacement& left, const NodeEntryPlacement& right) {
                      if (left.entry != right.entry) {
                          return left.entry < right.entry;
                      }
                      return left.placement < right.placement;
                  });
    }
}

inline BrepDisplayMap::KindTable BrepDisplayMap::deriveKindTable(const BodyTable& table, const ElementKind kind)
{
    KindTable built;
    if (!table.resolved || table.topology_map == nullptr || table.source_topology == nullptr) {
        return built;
    }
    const vn::brep::TopologyMap&               topology_map    = *table.topology_map;
    const vn::brep::Topology&                  source_topology = *table.source_topology;
    const std::span<const vn::brep::ElementId> source_ids      = source_topology.elements(kind);
    const std::size_t limit =
      std::min(kind == ElementKind::Face ? topology_map.faceCount() : topology_map.edgeCount(), source_ids.size());
    struct Row {
        std::uint32_t    entry{ 0 };
        BrepDisplayRange range{};
    };
    std::vector<Row> rows;
    rows.reserve(limit);
    for (std::size_t ordinal = 0u; ordinal < limit; ++ordinal) {
        const vn::brep::ElementRecord& record =
          kind == ElementKind::Face ? topology_map.face(static_cast<std::uint32_t>(ordinal))
                                    : topology_map.edge(static_cast<std::uint32_t>(ordinal));
        if (!record.span.has_value() || record.span->count == 0u) {
            continue;
        }
        rows.push_back(Row{ record.span->entry,
                            BrepDisplayRange{ record.span->first_ordinal, record.span->count,
                                              source_ids[ordinal] } });
    }
    std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
        if (left.entry != right.entry) {
            return left.entry < right.entry;
        }
        return left.range.first_ordinal < right.range.first_ordinal;
    });
    for (std::size_t begin = 0u; begin < rows.size();) {
        std::size_t end = begin + 1u;
        while (end < rows.size() && rows[end].entry == rows[begin].entry) {
            ++end;
        }
        EntryTable entry_table;
        entry_table.ranges.reserve(end - begin);
        for (std::size_t row = begin; row < end; ++row) {
            entry_table.ranges.push_back(rows[row].range);
        }
        const std::uint32_t table_index = static_cast<std::uint32_t>(built.entries.size());
        built.entries.push_back(std::move(entry_table));
        built.entry_refs.push_back(KindTable::EntryRef{ rows[begin].entry, table_index });
        built.elements += end - begin;
        begin = end;
    }
    return built;
}

inline const BrepDisplayMap::KindTable& BrepDisplayMap::ensureKindTable(const std::uint32_t body_index,
                                                                        const ElementKind kind) const
{
    BodyTable&                table = body_tables_[body_index];
    std::optional<KindTable>& slot  = kind == ElementKind::Face ? table.face : table.edge;
    if (!slot.has_value()) {
        slot.emplace(deriveKindTable(table, kind));
        ++kind_tables_built_;
    }
    return *slot;
}

inline const BrepDisplayMap::EntryTable* BrepDisplayMap::findEntryTable(const std::uint32_t body_index,
                                                                        const ElementKind kind,
                                                                        const std::uint32_t entry) const
{
    if (!isDisplayedElementKind(kind) || body_index >= body_tables_.size()) {
        return nullptr;
    }
    const KindTable& table = ensureKindTable(body_index, kind);
    const auto found = std::lower_bound(table.entry_refs.begin(), table.entry_refs.end(), entry,
                                        [](const KindTable::EntryRef& ref, const std::uint32_t wanted) {
                                            return ref.entry < wanted;
                                        });
    if (found == table.entry_refs.end() || found->entry != entry) {
        return nullptr;
    }
    return &table.entries[found->table];
}

inline const BrepDisplayMap::EntryTable* BrepDisplayMap::entryTableForPlacement(
  const std::uint32_t placement_index) const
{
    if (placement_index >= placements_.size() || placement_index >= placement_body_indices_.size()) {
        return nullptr;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    if (!placement.owner.part.isValid() || !placement.owner.body.isValid()) {
        return nullptr;
    }
    const std::uint32_t body_index = placement_body_indices_[placement_index];
    if (body_index >= body_tables_.size()) {
        return nullptr;
    }
    return findEntryTable(body_index, placement.kind, placement.entry);
}

inline std::optional<BrepDisplayMap::OwnerContext>
BrepDisplayMap::resolveOwnerContext(const vn::brep::OccurrencePath& occurrence, const vn::brep::PartId part,
                                    const vn::brep::BodyId body) const noexcept
{
    if (assembly_ == nullptr || topology_ == nullptr || !part.isValid() || !body.isValid()) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> node = topology_->nodeIndex(occurrence);
    if (!node.has_value() || *node >= node_placements_.size()) {
        return std::nullopt;
    }
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
    if (*node >= node_records.size() || node_records[*node].part != part) {
        return std::nullopt;
    }
    const vn::rptr<const vn::brep::AssemblyBodyRecord> record = topology_->body(part, body);
    if (record == nullptr) {
        return std::nullopt;
    }
    const std::span<const vn::brep::AssemblyBodyRecord> bodies = topology_->bodies();
    const std::size_t body_index = static_cast<std::size_t>(record - bodies.data());
    if (body_index >= body_tables_.size() || !body_tables_[body_index].resolved) {
        return std::nullopt;
    }
    return OwnerContext{ &body_tables_[body_index], static_cast<std::uint32_t>(body_index), *node, part, body };
}

inline std::optional<BrepDisplayMap::ElementSpanLookup>
BrepDisplayMap::elementSpanLookup(const OwnerContext& context, const ElementKind kind,
                                  const vn::brep::ElementId element) const noexcept
{
    const std::optional<std::uint32_t> ordinal = context.body_table->source_topology->ordinalOf(kind, element);
    if (!ordinal.has_value()) {
        return std::nullopt;
    }
    const vn::brep::TopologyMap& topology_map = *context.body_table->topology_map;
    const std::size_t            limit =
      kind == ElementKind::Face ? topology_map.faceCount() : topology_map.edgeCount();
    if (*ordinal >= limit) {
        return std::nullopt;
    }
    const vn::brep::ElementRecord& element_record =
      kind == ElementKind::Face ? topology_map.face(*ordinal) : topology_map.edge(*ordinal);
    if (!element_record.span.has_value() || element_record.span->count == 0u) {
        return std::nullopt;
    }
    const vn::brep::ElementSpan& span = *element_record.span;
    return ElementSpanLookup{ span.entry, BrepDisplayRange{ span.first_ordinal, span.count, element } };
}

template <typename Visitor>
bool BrepDisplayMap::visitElementRangePlacements(const OwnerContext& context, const ElementKind kind,
                                                 const ElementSpanLookup& lookup, Visitor&& visitor) const
{
    const std::vector<NodeEntryPlacement>& rows = node_placements_[context.node].by_entry;
    const auto found = std::lower_bound(rows.begin(), rows.end(), lookup.entry,
                                        [](const NodeEntryPlacement& row, const std::uint32_t entry) {
                                            return row.entry < entry;
                                        });
    for (auto row = found; row != rows.end() && row->entry == lookup.entry; ++row) {
        const BrepDisplayPlacement& placement = placements_[row->placement];
        if (placement.kind != kind || placement.owner.part != context.part || placement.owner.body != context.body) {
            continue;
        }
        if (visitor(row->placement, lookup.range)) {
            return true;
        }
    }
    return false;
}

template <typename Visitor>
bool BrepDisplayMap::visitElementPlacements(const vn::brep::OccurrencePath& occurrence, const vn::brep::PartId part,
                                            const vn::brep::BodyId body, const ElementKind kind,
                                            const vn::brep::ElementId element, Visitor&& visitor) const
{
    if (!isDisplayedElementKind(kind)) {
        return false;
    }
    const std::optional<OwnerContext> context = resolveOwnerContext(occurrence, part, body);
    if (!context.has_value()) {
        return false;
    }
    const std::optional<ElementSpanLookup> lookup = elementSpanLookup(*context, kind, element);
    if (!lookup.has_value()) {
        return false;
    }
    return visitElementRangePlacements(*context, kind, *lookup, std::forward<Visitor>(visitor));
}

inline std::size_t BrepDisplayMap::displayedElementCount(const PlacedBody& owner, const ElementKind kind) const
{
    if (!isDisplayedElementKind(kind)) {
        return 0u;
    }
    const std::optional<OwnerContext> context = resolveOwnerContext(owner.occurrence, owner.part, owner.body);
    if (!context.has_value()) {
        return 0u;
    }
    return ensureKindTable(context->body_index, kind).elements;
}

inline std::optional<ElementAddress> BrepDisplayMap::resolve(const std::uint32_t placement_index,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (placement_index >= placements_.size() || primitive_index != 0u ||
        ordinal > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return std::nullopt;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    const EntryTable*           table     = entryTableForPlacement(placement_index);
    if (table == nullptr) {
        return std::nullopt;
    }
    const std::vector<BrepDisplayRange>& ranges = table->ranges;
    const auto upper = std::upper_bound(ranges.begin(), ranges.end(), static_cast<std::uint32_t>(ordinal),
                                        [](std::uint32_t value, const BrepDisplayRange& range) {
                                            return value < range.first_ordinal;
                                        });
    if (upper == ranges.begin()) {
        return std::nullopt;
    }
    const BrepDisplayRange& candidate = *(upper - 1);
    const auto              offset = static_cast<std::uint32_t>(ordinal) - candidate.first_ordinal;
    if (offset >= candidate.count) {
        return std::nullopt;
    }
    return ElementAddress{ placement.owner, placement.kind, candidate.element };
}

inline std::optional<ElementAddress> BrepDisplayMap::resolve(const vn::graphics::Geometry* geometry,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (geometry == nullptr) {
        return std::nullopt;
    }
    const auto found = placement_by_geometry_.find(geometry);
    if (found == placement_by_geometry_.end()) {
        return std::nullopt;
    }
    return resolve(found->second, primitive_index, ordinal);
}

inline std::optional<ElementAddress> BrepDisplayMap::addressAt(const std::uint32_t placement_index,
                                                                    const std::uint32_t range_index) const
{
    const EntryTable* table = entryTableForPlacement(placement_index);
    if (table == nullptr || range_index >= table->ranges.size()) {
        return std::nullopt;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    return ElementAddress{ placement.owner, placement.kind, table->ranges[range_index].element };
}

inline std::vector<std::uint32_t> BrepDisplayMap::placementsOf(const ElementAddress& address) const
{
    std::vector<std::uint32_t> result;
    (void)visitElementPlacements(
      address.owner.occurrence, address.owner.part, address.owner.body, address.kind, address.element,
      [&](const std::uint32_t placement, const BrepDisplayRange&) {
          result.push_back(placement);
          return false;
      });
    return result;
}

inline const BrepDisplayPlacement* BrepDisplayMap::placementOf(const vn::graphics::Geometry* geometry) const noexcept
{
    if (geometry == nullptr) {
        return nullptr;
    }
    const auto found = placement_by_geometry_.find(geometry);
    return found != placement_by_geometry_.end() ? &placements_[found->second] : nullptr;
}

inline std::span<const BrepDisplayRange> BrepDisplayMap::placementRanges(const std::uint32_t placement_index) const
{
    const EntryTable* table = entryTableForPlacement(placement_index);
    if (table == nullptr) {
        return std::span<const BrepDisplayRange>{};
    }
    return std::span<const BrepDisplayRange>(table->ranges);
}

} // namespace brepstudio
