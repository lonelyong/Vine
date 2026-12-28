#include <vine/brep/Topology.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "TopologyBuild.hpp"

VN_BREP_NS_BEGIN

namespace
{

constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

} // namespace

Topology::Topology() = default;

Topology::Topology(detail::TopologyData&& data)
  : tables_(std::move(data.tables))
  , edge_endpoints_(std::move(data.edge_endpoints))
  , wires_(std::move(data.wires))
  , face_wire_offsets_(std::move(data.face_wire_offsets))
  , coedges_(std::move(data.coedges))
  , shell_face_uses_(std::move(data.shell_face_uses))
  , shell_face_offsets_(std::move(data.shell_face_offsets))
{
    buildIndexes();
}

void Topology::buildIndexes()
{
    const auto sort_rows = [](const std::vector<std::uint32_t>& offsets, std::vector<ElementId>& values) {
        for (std::size_t row = 0u; row + 1u < offsets.size(); ++row) {
            if (offsets[row + 1u] - offsets[row] > 1u) {
                std::sort(values.begin() + offsets[row], values.begin() + offsets[row + 1u]);
            }
        }
    };
    const auto by_id = [](const IdOrdinal& left, const IdOrdinal& right) { return left.id < right.id; };

    for (std::size_t kind = 0u; kind < tables_.size(); ++kind) {
        std::vector<IdOrdinal>& index = id_index_[kind];
        index.resize(tables_[kind].size());
        for (std::uint32_t ordinal = 0u; ordinal < tables_[kind].size(); ++ordinal) {
            index[ordinal] = IdOrdinal{ tables_[kind][ordinal], ordinal };
        }
        if (!std::is_sorted(index.begin(), index.end(), by_id)) {
            std::sort(index.begin(), index.end(), by_id);
        }
    }

    // Build-time lookup: dense ids (the normal fresh-topology case and moderate edit history) resolve in O(1)
    // through a temporary table; a sparse history falls back to the same binary search as ordinalOf().
    const auto buildOrdinalTable = [](const std::vector<IdOrdinal>& index) {
        std::vector<std::uint32_t> dense;
        if (!index.empty()) {
            const std::uint64_t max_id = index.back().id.value();
            const std::uint64_t limit  = static_cast<std::uint64_t>(index.size()) * 8u + 1024u;
            if (max_id <= limit) {
                dense.assign(static_cast<std::size_t>(max_id + 1u), kNoIndex);
                for (const IdOrdinal& entry : index) {
                    dense[static_cast<std::size_t>(entry.id.value())] = entry.ordinal;
                }
            }
        }
        return dense;
    };
    const auto findOrdinal = [](const std::vector<IdOrdinal>& index, const std::vector<std::uint32_t>& dense,
                                const ElementId id) -> std::optional<std::uint32_t> {
        if (!dense.empty()) {
            const ElementId::Value value = id.value();
            if (value < dense.size()) {
                const std::uint32_t ordinal = dense[static_cast<std::size_t>(value)];
                if (ordinal != kNoIndex) {
                    return ordinal;
                }
            }
            return std::nullopt;
        }
        const auto found = std::lower_bound(index.begin(), index.end(), id,
                                            [](const IdOrdinal& entry, const ElementId wanted) {
                                                return entry.id < wanted;
                                            });
        if (found == index.end() || found->id != id) {
            return std::nullopt;
        }
        return found->ordinal;
    };

    const std::size_t vertex_count = elementCount(ElementKind::Vertex);
    const std::size_t edge_count   = elementCount(ElementKind::Edge);
    const std::size_t face_count   = elementCount(ElementKind::Face);
    const std::size_t shell_count  = elementCount(ElementKind::Shell);

    {
        const std::vector<std::uint32_t> vertex_ordinals = buildOrdinalTable(id_index_[static_cast<std::size_t>(ElementKind::Vertex)]);
        const std::vector<IdOrdinal>&    vertex_index    = id_index_[static_cast<std::size_t>(ElementKind::Vertex)];
        std::vector<std::uint32_t>       start_ordinals(edge_count, kNoIndex);
        std::vector<std::uint32_t>       end_ordinals(edge_count, kNoIndex);
        std::vector<std::uint32_t>       degrees(vertex_count, 0u);
        for (std::size_t edge_index = 0u; edge_index < edge_count; ++edge_index) {
            const EdgeEndpoints& endpoints = edge_endpoints_[edge_index];
            if (const std::optional<std::uint32_t> ordinal = findOrdinal(vertex_index, vertex_ordinals, endpoints.start);
                ordinal.has_value()) {
                start_ordinals[edge_index] = *ordinal;
                ++degrees[*ordinal];
            }
            if (endpoints.end != endpoints.start) {
                if (const std::optional<std::uint32_t> ordinal =
                      findOrdinal(vertex_index, vertex_ordinals, endpoints.end);
                    ordinal.has_value()) {
                    end_ordinals[edge_index] = *ordinal;
                    ++degrees[*ordinal];
                }
            }
        }
        vertex_edge_offsets_.assign(vertex_count + 1u, 0u);
        for (std::size_t vertex_index = 0u; vertex_index < vertex_count; ++vertex_index) {
            vertex_edge_offsets_[vertex_index + 1u] = vertex_edge_offsets_[vertex_index] + degrees[vertex_index];
        }
        vertex_edges_.assign(vertex_edge_offsets_.back(), ElementId{});
        std::vector<std::uint32_t> cursor = vertex_edge_offsets_;
        for (std::size_t edge_index = 0u; edge_index < edge_count; ++edge_index) {
            const ElementId edge_id = tables_[static_cast<std::size_t>(ElementKind::Edge)][edge_index];
            if (start_ordinals[edge_index] != kNoIndex) {
                vertex_edges_[cursor[start_ordinals[edge_index]]++] = edge_id;
            }
            if (end_ordinals[edge_index] != kNoIndex) {
                vertex_edges_[cursor[end_ordinals[edge_index]]++] = edge_id;
            }
        }
        sort_rows(vertex_edge_offsets_, vertex_edges_);
    }

    {
        const std::vector<IdOrdinal>&    edge_index    = id_index_[static_cast<std::size_t>(ElementKind::Edge)];
        const std::vector<std::uint32_t> edge_ordinals = buildOrdinalTable(edge_index);
        std::vector<std::uint32_t>       coedge_edge_ordinals(coedges_.size(), kNoIndex);
        for (std::size_t coedge_index = 0u; coedge_index < coedges_.size(); ++coedge_index) {
            if (const std::optional<std::uint32_t> edge =
                  findOrdinal(edge_index, edge_ordinals, coedges_[coedge_index].edge);
                edge.has_value()) {
                coedge_edge_ordinals[coedge_index] = *edge;
            }
        }

        std::vector<std::uint32_t> degrees(edge_count, 0u);
        std::vector<std::uint32_t> last_face(edge_count, kNoIndex);
        for (std::uint32_t face_index = 0u; face_index < face_count; ++face_index) {
            for (std::uint32_t wire_index = face_wire_offsets_[face_index];
                 wire_index < face_wire_offsets_[face_index + 1u]; ++wire_index) {
                const Wire& wire = wires_[wire_index];
                for (std::uint32_t coedge_index = wire.first_coedge;
                     coedge_index < wire.first_coedge + wire.coedge_count; ++coedge_index) {
                    const std::uint32_t edge = coedge_edge_ordinals[coedge_index];
                    if (edge == kNoIndex || last_face[edge] == face_index) {
                        continue;
                    }
                    last_face[edge] = face_index;
                    ++degrees[edge];
                }
            }
        }
        edge_face_offsets_.assign(edge_count + 1u, 0u);
        for (std::size_t edge_index = 0u; edge_index < edge_count; ++edge_index) {
            edge_face_offsets_[edge_index + 1u] = edge_face_offsets_[edge_index] + degrees[edge_index];
        }
        edge_faces_.assign(edge_face_offsets_.back(), ElementId{});
        std::vector<std::uint32_t> cursor = edge_face_offsets_;
        std::fill(last_face.begin(), last_face.end(), kNoIndex);
        for (std::uint32_t face_index = 0u; face_index < face_count; ++face_index) {
            const ElementId face_id = tables_[static_cast<std::size_t>(ElementKind::Face)][face_index];
            for (std::uint32_t wire_index = face_wire_offsets_[face_index];
                 wire_index < face_wire_offsets_[face_index + 1u]; ++wire_index) {
                const Wire& wire = wires_[wire_index];
                for (std::uint32_t coedge_index = wire.first_coedge;
                     coedge_index < wire.first_coedge + wire.coedge_count; ++coedge_index) {
                    const std::uint32_t edge = coedge_edge_ordinals[coedge_index];
                    if (edge == kNoIndex || last_face[edge] == face_index) {
                        continue;
                    }
                    last_face[edge] = face_index;
                    edge_faces_[cursor[edge]++] = face_id;
                }
            }
        }
        sort_rows(edge_face_offsets_, edge_faces_);
    }

    {
        const std::vector<IdOrdinal>&    face_index    = id_index_[static_cast<std::size_t>(ElementKind::Face)];
        const std::vector<std::uint32_t> face_lookup   = buildOrdinalTable(face_index);
        std::vector<std::uint32_t>       face_ordinals(shell_face_uses_.size(), kNoIndex);
        for (std::size_t use_index = 0u; use_index < shell_face_uses_.size(); ++use_index) {
            if (const std::optional<std::uint32_t> face =
                  findOrdinal(face_index, face_lookup, shell_face_uses_[use_index].face);
                face.has_value()) {
                face_ordinals[use_index] = *face;
            }
        }

        std::vector<std::uint32_t> degrees(face_count, 0u);
        std::vector<std::uint32_t> last_shell(face_count, kNoIndex);
        for (std::uint32_t shell_index = 0u; shell_index < shell_count; ++shell_index) {
            for (std::uint32_t use_index = shell_face_offsets_[shell_index];
                 use_index < shell_face_offsets_[shell_index + 1u]; ++use_index) {
                const std::uint32_t face = face_ordinals[use_index];
                if (face == kNoIndex || last_shell[face] == shell_index) {
                    continue;
                }
                last_shell[face] = shell_index;
                ++degrees[face];
            }
        }
        face_shell_offsets_.assign(face_count + 1u, 0u);
        for (std::size_t face_index = 0u; face_index < face_count; ++face_index) {
            face_shell_offsets_[face_index + 1u] = face_shell_offsets_[face_index] + degrees[face_index];
        }
        face_shells_.assign(face_shell_offsets_.back(), ElementId{});
        std::vector<std::uint32_t> cursor = face_shell_offsets_;
        std::fill(last_shell.begin(), last_shell.end(), kNoIndex);
        for (std::uint32_t shell_index = 0u; shell_index < shell_count; ++shell_index) {
            const ElementId shell_id = tables_[static_cast<std::size_t>(ElementKind::Shell)][shell_index];
            for (std::uint32_t use_index = shell_face_offsets_[shell_index];
                 use_index < shell_face_offsets_[shell_index + 1u]; ++use_index) {
                const std::uint32_t face = face_ordinals[use_index];
                if (face == kNoIndex || last_shell[face] == shell_index) {
                    continue;
                }
                last_shell[face] = shell_index;
                face_shells_[cursor[face]++] = shell_id;
            }
        }
        sort_rows(face_shell_offsets_, face_shells_);
    }
}

std::size_t Topology::elementCount(ElementKind kind) const noexcept
{
    return tables_[static_cast<std::size_t>(kind)].size();
}

std::span<const ElementId> Topology::elements(ElementKind kind) const noexcept
{
    return tables_[static_cast<std::size_t>(kind)];
}

const ElementId& Topology::element(ElementKind kind, std::uint32_t ordinal) const noexcept
{
    return tables_[static_cast<std::size_t>(kind)][ordinal];
}

std::optional<std::uint32_t> Topology::ordinalOf(ElementKind kind, ElementId id) const noexcept
{
    const std::vector<IdOrdinal>& index = id_index_[static_cast<std::size_t>(kind)];
    const auto                    found = std::lower_bound(index.begin(), index.end(), id,
                                                           [](const IdOrdinal& entry, ElementId wanted) {
                                                               return entry.id < wanted;
                                                           });
    if (found == index.end() || found->id != id) {
        return std::nullopt;
    }
    return found->ordinal;
}

std::span<const EdgeEndpoints> Topology::edgeEndpoints() const noexcept
{
    return edge_endpoints_;
}

std::optional<EdgeEndpoints> Topology::edgeEndpoints(ElementId edge) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Edge, edge);
    if (!ordinal.has_value() || *ordinal >= edge_endpoints_.size()) {
        return std::nullopt;
    }
    return edge_endpoints_[*ordinal];
}

std::span<const Wire> Topology::wiresOfFace(ElementId face) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Face, face);
    if (!ordinal.has_value() || static_cast<std::size_t>(*ordinal) + 1u >= face_wire_offsets_.size()) {
        return {};
    }
    const std::uint32_t begin = face_wire_offsets_[*ordinal];
    const std::uint32_t end   = face_wire_offsets_[*ordinal + 1u];
    if (begin == end) {
        return {};
    }
    return std::span<const Wire>(wires_).subspan(begin, end - begin);
}

std::span<const Coedge> Topology::coedgesOfWire(const Wire& wire) const noexcept
{
    if (wire.coedge_count == 0u) {
        return {};
    }
    return std::span<const Coedge>(coedges_).subspan(wire.first_coedge, wire.coedge_count);
}

std::span<const ShellFace> Topology::facesOfShell(ElementId shell) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Shell, shell);
    if (!ordinal.has_value() || static_cast<std::size_t>(*ordinal) + 1u >= shell_face_offsets_.size()) {
        return {};
    }
    const std::uint32_t begin = shell_face_offsets_[*ordinal];
    const std::uint32_t end   = shell_face_offsets_[*ordinal + 1u];
    if (begin == end) {
        return {};
    }
    return std::span<const ShellFace>(shell_face_uses_).subspan(begin, end - begin);
}

std::span<const ElementId> Topology::vertexEdges(ElementId vertex) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Vertex, vertex);
    if (!ordinal.has_value() || static_cast<std::size_t>(*ordinal) + 1u >= vertex_edge_offsets_.size()) {
        return {};
    }
    const std::uint32_t begin = vertex_edge_offsets_[*ordinal];
    const std::uint32_t end   = vertex_edge_offsets_[*ordinal + 1u];
    if (begin == end) {
        return {};
    }
    return std::span<const ElementId>(vertex_edges_).subspan(begin, end - begin);
}

std::span<const ElementId> Topology::edgeFaces(ElementId edge) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Edge, edge);
    if (!ordinal.has_value() || static_cast<std::size_t>(*ordinal) + 1u >= edge_face_offsets_.size()) {
        return {};
    }
    const std::uint32_t begin = edge_face_offsets_[*ordinal];
    const std::uint32_t end   = edge_face_offsets_[*ordinal + 1u];
    if (begin == end) {
        return {};
    }
    return std::span<const ElementId>(edge_faces_).subspan(begin, end - begin);
}

std::span<const ElementId> Topology::faceShells(ElementId face) const noexcept
{
    const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Face, face);
    if (!ordinal.has_value() || static_cast<std::size_t>(*ordinal) + 1u >= face_shell_offsets_.size()) {
        return {};
    }
    const std::uint32_t begin = face_shell_offsets_[*ordinal];
    const std::uint32_t end   = face_shell_offsets_[*ordinal + 1u];
    if (begin == end) {
        return {};
    }
    return std::span<const ElementId>(face_shells_).subspan(begin, end - begin);
}

namespace detail
{

Topology TopologyAccess::create(TopologyData&& data)
{
    return Topology(std::move(data));
}

} // namespace detail

VN_BREP_NS_END
