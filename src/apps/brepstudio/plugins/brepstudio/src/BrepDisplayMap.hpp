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
    std::uint32_t                    entry{ 0 }; ///< Model entry index the leaf draws.
    ElementKind                      kind{ ElementKind::Face }; ///< Display table the leaf draws (Face or Edge).
    PlacedBody                       owner{}; ///< Placed body owning the element; resolved by `BrepDisplayMap::build()`.
};

/// One tessellated element's triangle/segment span inside one placement's entry stream.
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
 * - A shared part definition reused by two occurrence paths has two placements with different source paths; their
 *   element addresses therefore remain distinct even though both draw the same shared chunk entry and mesh buffer.
 * - Chunk entries carry primitive 0 only. An element record without an `ElementSpan` has no placement and never maps.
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
     * - The source occurrence resolves to one projected model node; the node's own placement list is filtered by
     *   part/body and the element's `ElementSpan` entry. No per-element placement scan or address index exists, so a
     *   shared part definition's placements cost one node lookup plus its chunk placements, independent of the
     *   number of occurrences or elements.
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
        (void)visitElementPlacements(owner.occurrence, owner.part, owner.body, kind, element,
                                     [&](const std::uint32_t placement, const BrepDisplayRange& range) {
                                         visitor(placement, range);
                                         return false;
                                     });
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
        if (topology_ == nullptr || !owner.part.isValid() || !owner.body.isValid() ||
            (kind != ElementKind::Face && kind != ElementKind::Edge)) {
            return;
        }
        const std::optional<std::uint32_t> node = topology_->nodeIndex(owner.occurrence);
        if (!node.has_value() || *node >= placements_by_node_.size()) {
            return;
        }
        for (const std::uint32_t placement_index : placements_by_node_[*node]) {
            const BrepDisplayPlacement& placement = placements_[placement_index];
            if (placement.kind == kind && placement.owner.part == owner.part && placement.owner.body == owner.body) {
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
    [[nodiscard]] std::size_t displayedElementCount(const PlacedBody& owner, ElementKind kind) const noexcept;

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

  private:
    /// One body entry's element ranges shared by every placement of that body entry.
    struct EntryTable {
        std::vector<BrepDisplayRange> ranges;
    };

    /// One body definition's shared range tables and tessellated element counts, parallel to `AssemblyTopology::bodies()`.
    struct BodyTable {
        struct EntryRef {
            std::uint32_t entry{ 0 };
            std::uint32_t table{ 0 };
        };

        bool                                resolved{ false };
        std::vector<EntryRef>               face_entries; ///< Sorted by model entry index.
        std::vector<EntryRef>               edge_entries; ///< Sorted by model entry index.
        std::size_t                         face_elements{ 0 };
        std::size_t                         edge_elements{ 0 };
    };

    static constexpr std::uint32_t kNoTable = 0xFFFFFFFFu;

    /// Visits placement/range pairs for one expanded element address; stops when @p visitor returns true.
    template <typename Visitor>
    bool visitElementPlacements(const vn::brep::OccurrencePath& occurrence, vn::brep::PartId part,
                                vn::brep::BodyId body, ElementKind kind, vn::brep::ElementId element,
                                Visitor&& visitor) const;

    /// Returns the built table of one topology body record, or null when its source body is unavailable.
    [[nodiscard]] const BodyTable* bodyTableFor(const vn::brep::AssemblyBodyRecord* record) const noexcept;

    /// Finds the shared table for one body entry/kind; returns kNoTable when absent.
    [[nodiscard]] std::uint32_t findEntryTable(const BodyTable& body_table, ElementKind kind,
                                               std::uint32_t entry) const noexcept;

    vn::sptr<const vn::brep::Assembly>         assembly_;
    vn::sptr<const vn::brep::AssemblyTopology> topology_;
    std::vector<BrepDisplayPlacement>          placements_;
    std::vector<EntryTable>                    entry_tables_;
    std::vector<BodyTable>                     body_tables_;
    std::vector<std::uint32_t>                 placement_tables_;
    std::vector<std::vector<std::uint32_t>>    placements_by_node_;
    std::unordered_map<const vn::graphics::Geometry*, std::uint32_t> placement_by_geometry_;
};

inline void BrepDisplayMap::build(vn::sptr<const vn::brep::Assembly> assembly,
                                  vn::sptr<const vn::brep::AssemblyTopology> topology,
                                  std::vector<BrepDisplayPlacement> placements)
{
    assembly_   = std::move(assembly);
    topology_   = std::move(topology);
    placements_ = std::move(placements);
    entry_tables_.clear();
    body_tables_.clear();
    placement_tables_.assign(placements_.size(), kNoTable);
    placements_by_node_.assign(topology_ != nullptr ? topology_->nodeRecords().size() : 0u, {});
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

    const auto appendKind = [&](BodyTable& table, const ElementKind kind,
                                const vn::brep::AssemblyBodyRecord& record,
                                const vn::brep::Topology& source_topology) {
        const vn::brep::TopologyMap* topology_map = record.topology_map.get();
        if (topology_map == nullptr) {
            return;
        }
        const std::span<const vn::brep::ElementId> source_ids = source_topology.elements(kind);
        const std::size_t limit = std::min(kind == ElementKind::Face ? topology_map->faceCount() : topology_map->edgeCount(),
                                            source_ids.size());
        struct Row {
            std::uint32_t     entry{ 0 };
            BrepDisplayRange  range{};
        };
        std::vector<Row> rows;
        rows.reserve(limit);
        for (std::size_t ordinal = 0u; ordinal < limit; ++ordinal) {
            const vn::brep::ElementRecord& record_row =
              kind == ElementKind::Face ? topology_map->face(static_cast<std::uint32_t>(ordinal))
                                        : topology_map->edge(static_cast<std::uint32_t>(ordinal));
            if (!record_row.span.has_value() || record_row.span->count == 0u) {
                continue;
            }
            rows.push_back(Row{ record_row.span->entry,
                                BrepDisplayRange{ record_row.span->first_ordinal, record_row.span->count,
                                                  source_ids[ordinal] } });
        }
        std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
            if (left.entry != right.entry) {
                return left.entry < right.entry;
            }
            return left.range.first_ordinal < right.range.first_ordinal;
        });

        std::vector<BodyTable::EntryRef>& table_refs =
          kind == ElementKind::Face ? table.face_entries : table.edge_entries;
        std::size_t& element_count = kind == ElementKind::Face ? table.face_elements : table.edge_elements;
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
            const std::uint32_t table_index = static_cast<std::uint32_t>(entry_tables_.size());
            entry_tables_.push_back(std::move(entry_table));
            table_refs.push_back(BodyTable::EntryRef{ rows[begin].entry, table_index });
            element_count += end - begin;
            begin = end;
        }
    };

    std::unordered_map<std::uint32_t, std::uint32_t> body_by_entry;
    std::size_t                                      entry_count = 0u;
    for (const vn::brep::AssemblyBodyRecord& body : bodies) {
        entry_count += body.entries.size();
    }
    body_by_entry.reserve(entry_count);

    for (std::size_t body_index = 0u; body_index < bodies.size(); ++body_index) {
        const vn::brep::AssemblyBodyRecord& record = bodies[body_index];
        for (const std::uint32_t entry : record.entries) {
            (void)body_by_entry.emplace(entry, static_cast<std::uint32_t>(body_index));
        }
        const vn::rptr<const vn::brep::Part> source_part = assembly_->part(record.part);
        const vn::rptr<const vn::brep::Body> source_body =
          source_part != nullptr ? source_part->body(record.body) : vn::rptr<const vn::brep::Body>{};
        if (record.topology_map == nullptr || source_body == nullptr) {
            continue;
        }
        BodyTable& table = body_tables_[body_index];
        table.resolved   = true;
        appendKind(table, ElementKind::Face, record, source_body->topology());
        appendKind(table, ElementKind::Edge, record, source_body->topology());
    }

    for (std::uint32_t index = 0u; index < placements_.size(); ++index) {
        BrepDisplayPlacement& placement = placements_[index];
        const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology_->nodeRecords();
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
        placement.owner = PlacedBody{ node_record.path, record.part, record.body };
        placements_by_node_[placement.node].push_back(index);
        const std::uint32_t table_index = findEntryTable(body_tables_[body_index], placement.kind, placement.entry);
        if (table_index != kNoTable) {
            placement_tables_[index] = table_index;
        }
    }
}

inline const BrepDisplayMap::BodyTable*
BrepDisplayMap::bodyTableFor(const vn::brep::AssemblyBodyRecord* const record) const noexcept
{
    if (topology_ == nullptr || record == nullptr) {
        return nullptr;
    }
    const std::span<const vn::brep::AssemblyBodyRecord> bodies = topology_->bodies();
    if (bodies.empty()) {
        return nullptr;
    }
    const std::size_t body_index = static_cast<std::size_t>(record - bodies.data());
    if (body_index >= body_tables_.size() || !body_tables_[body_index].resolved) {
        return nullptr;
    }
    return &body_tables_[body_index];
}

inline std::uint32_t BrepDisplayMap::findEntryTable(const BodyTable& body_table, const ElementKind kind,
                                                    const std::uint32_t entry) const noexcept
{
    if (kind != ElementKind::Face && kind != ElementKind::Edge) {
        return kNoTable;
    }
    const std::vector<BodyTable::EntryRef>& table_refs =
      kind == ElementKind::Face ? body_table.face_entries : body_table.edge_entries;
    const auto found = std::lower_bound(table_refs.begin(), table_refs.end(), entry,
                                        [](const BodyTable::EntryRef& ref, const std::uint32_t wanted) {
                                            return ref.entry < wanted;
                                        });
    return found != table_refs.end() && found->entry == entry ? found->table : kNoTable;
}

template <typename Visitor>
bool BrepDisplayMap::visitElementPlacements(const vn::brep::OccurrencePath& occurrence, const vn::brep::PartId part,
                                            const vn::brep::BodyId body, const ElementKind kind,
                                            const vn::brep::ElementId element, Visitor&& visitor) const
{
    if (assembly_ == nullptr || topology_ == nullptr || !part.isValid() || !body.isValid() ||
        (kind != ElementKind::Face && kind != ElementKind::Edge)) {
        return false;
    }
    const std::optional<std::uint32_t> node = topology_->nodeIndex(occurrence);
    if (!node.has_value() || *node >= placements_by_node_.size()) {
        return false;
    }
    const vn::rptr<const vn::brep::AssemblyBodyRecord> record = topology_->body(part, body);
    if (record == nullptr || record->topology_map == nullptr || bodyTableFor(record) == nullptr) {
        return false;
    }
    const vn::rptr<const vn::brep::Part> source_part = assembly_->part(part);
    const vn::rptr<const vn::brep::Body> source_body =
      source_part != nullptr ? source_part->body(body) : vn::rptr<const vn::brep::Body>{};
    if (source_body == nullptr) {
        return false;
    }
    const std::optional<std::uint32_t> ordinal = source_body->topology().ordinalOf(kind, element);
    if (!ordinal.has_value()) {
        return false;
    }
    const vn::brep::TopologyMap& topology_map = *record->topology_map;
    const std::size_t limit = kind == ElementKind::Face ? topology_map.faceCount() : topology_map.edgeCount();
    if (*ordinal >= limit) {
        return false;
    }
    const vn::brep::ElementRecord& element_record =
      kind == ElementKind::Face ? topology_map.face(*ordinal) : topology_map.edge(*ordinal);
    if (!element_record.span.has_value() || element_record.span->count == 0u) {
        return false;
    }
    const vn::brep::ElementSpan& span = *element_record.span;
    const BrepDisplayRange range{ span.first_ordinal, span.count, element };
    for (const std::uint32_t placement_index : placements_by_node_[*node]) {
        const BrepDisplayPlacement& placement = placements_[placement_index];
        if (placement.kind != kind || placement.entry != span.entry || placement.owner.part != part ||
            placement.owner.body != body) {
            continue;
        }
        if (visitor(placement_index, range)) {
            return true;
        }
    }
    return false;
}

inline std::size_t BrepDisplayMap::displayedElementCount(const PlacedBody& owner, const ElementKind kind) const noexcept
{
    if (assembly_ == nullptr || topology_ == nullptr || !owner.part.isValid() || !owner.body.isValid() ||
        (kind != ElementKind::Face && kind != ElementKind::Edge)) {
        return 0u;
    }
    const std::optional<std::uint32_t> node = topology_->nodeIndex(owner.occurrence);
    if (!node.has_value() || *node >= topology_->nodeRecords().size()) {
        return 0u;
    }
    if (topology_->nodeRecords()[*node].part != owner.part) {
        return 0u;
    }
    const BodyTable* table = bodyTableFor(topology_->body(owner.part, owner.body));
    if (table == nullptr) {
        return 0u;
    }
    return kind == ElementKind::Face ? table->face_elements : table->edge_elements;
}

inline std::optional<ElementAddress> BrepDisplayMap::resolve(const std::uint32_t placement_index,
                                                                 const std::uint32_t primitive_index,
                                                                 const std::size_t   ordinal) const
{
    if (placement_index >= placements_.size() || primitive_index != 0u ||
        ordinal > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return std::nullopt;
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size()) {
        return std::nullopt;
    }
    const std::vector<BrepDisplayRange>& ranges = entry_tables_[table_index].ranges;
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
    const BrepDisplayPlacement& placement = placements_[placement_index];
    if (!placement.owner.part.isValid() || !placement.owner.body.isValid()) {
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
    if (placement_index >= placements_.size()) {
        return std::nullopt;
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size() || range_index >= entry_tables_[table_index].ranges.size()) {
        return std::nullopt;
    }
    const BrepDisplayPlacement& placement = placements_[placement_index];
    if (!placement.owner.part.isValid() || !placement.owner.body.isValid()) {
        return std::nullopt;
    }
    return ElementAddress{ placement.owner, placement.kind, entry_tables_[table_index].ranges[range_index].element };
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
    if (placement_index >= placements_.size()) {
        return std::span<const BrepDisplayRange>{};
    }
    const std::uint32_t table_index = placement_tables_[placement_index];
    if (table_index >= entry_tables_.size()) {
        return std::span<const BrepDisplayRange>{};
    }
    return std::span<const BrepDisplayRange>(entry_tables_[table_index].ranges);
}

} // namespace brepstudio
