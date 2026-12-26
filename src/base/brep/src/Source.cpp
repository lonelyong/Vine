#include <vine/brep/Source.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <utility>

#include "TopologyBuild.hpp"

VN_BREP_NS_BEGIN

OccurrencePath::OccurrencePath(std::vector<OccurrenceId> ids)
  : ids_(std::move(ids))
{}

bool OccurrencePath::empty() const noexcept
{
    return ids_.empty();
}

std::size_t OccurrencePath::depth() const noexcept
{
    return ids_.size();
}

std::span<const OccurrenceId> OccurrencePath::ids() const noexcept
{
    return ids_;
}

OccurrencePath OccurrencePath::appended(OccurrenceId id) const
{
    OccurrencePath result = *this;
    result.ids_.push_back(id);
    return result;
}

std::size_t OccurrencePathHash::operator()(const OccurrencePath& path) const noexcept
{
    std::size_t hash = 0xcbf29ce484222325ULL;
    for (const OccurrenceId id : path.ids()) {
        hash ^= static_cast<std::size_t>(id.value()) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
    }
    return hash;
}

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
            std::sort(values.begin() + offsets[row], values.begin() + offsets[row + 1u]);
        }
    };

    for (std::size_t kind = 0u; kind < tables_.size(); ++kind) {
        id_index_[kind].resize(tables_[kind].size());
        for (std::uint32_t ordinal = 0u; ordinal < tables_[kind].size(); ++ordinal) {
            id_index_[kind][ordinal] = IdOrdinal{ tables_[kind][ordinal], ordinal };
        }
        std::sort(id_index_[kind].begin(), id_index_[kind].end(),
                  [](const IdOrdinal& left, const IdOrdinal& right) { return left.id < right.id; });
    }

    const std::size_t vertex_count = elementCount(ElementKind::Vertex);
    const std::size_t edge_count   = elementCount(ElementKind::Edge);
    const std::size_t face_count   = elementCount(ElementKind::Face);
    const std::size_t shell_count  = elementCount(ElementKind::Shell);

    {
        std::vector<std::uint32_t> degrees(vertex_count, 0u);
        for (std::size_t edge_index = 0u; edge_index < edge_count; ++edge_index) {
            const EdgeEndpoints& endpoints = edge_endpoints_[edge_index];
            if (const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Vertex, endpoints.start);
                ordinal.has_value()) {
                ++degrees[*ordinal];
            }
            if (endpoints.end != endpoints.start) {
                if (const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Vertex, endpoints.end);
                    ordinal.has_value()) {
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
            const EdgeEndpoints& endpoints = edge_endpoints_[edge_index];
            const ElementId      edge_id   = tables_[static_cast<std::size_t>(ElementKind::Edge)][edge_index];
            const auto append_to_vertex = [&](ElementId vertex) {
                if (const std::optional<std::uint32_t> ordinal = ordinalOf(ElementKind::Vertex, vertex);
                    ordinal.has_value()) {
                    vertex_edges_[cursor[*ordinal]++] = edge_id;
                }
            };
            append_to_vertex(endpoints.start);
            if (endpoints.end != endpoints.start) {
                append_to_vertex(endpoints.end);
            }
        }
        sort_rows(vertex_edge_offsets_, vertex_edges_);
    }

    {
        std::vector<std::uint32_t> degrees(edge_count, 0u);
        std::vector<std::uint32_t> last_face(edge_count, kNoIndex);
        for (std::uint32_t face_index = 0u; face_index < face_count; ++face_index) {
            for (std::uint32_t wire_index = face_wire_offsets_[face_index];
                 wire_index < face_wire_offsets_[face_index + 1u]; ++wire_index) {
                const Wire& wire = wires_[wire_index];
                for (std::uint32_t coedge_index = wire.first_coedge;
                     coedge_index < wire.first_coedge + wire.coedge_count; ++coedge_index) {
                    const std::optional<std::uint32_t> edge =
                      ordinalOf(ElementKind::Edge, coedges_[coedge_index].edge);
                    if (!edge.has_value() || last_face[*edge] == face_index) {
                        continue;
                    }
                    last_face[*edge] = face_index;
                    ++degrees[*edge];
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
                    const std::optional<std::uint32_t> edge =
                      ordinalOf(ElementKind::Edge, coedges_[coedge_index].edge);
                    if (!edge.has_value() || last_face[*edge] == face_index) {
                        continue;
                    }
                    last_face[*edge] = face_index;
                    edge_faces_[cursor[*edge]++] = face_id;
                }
            }
        }
        sort_rows(edge_face_offsets_, edge_faces_);
    }

    {
        std::vector<std::uint32_t> degrees(face_count, 0u);
        std::vector<std::uint32_t> last_shell(face_count, kNoIndex);
        for (std::uint32_t shell_index = 0u; shell_index < shell_count; ++shell_index) {
            for (std::uint32_t use_index = shell_face_offsets_[shell_index];
                 use_index < shell_face_offsets_[shell_index + 1u]; ++use_index) {
                const std::optional<std::uint32_t> face =
                  ordinalOf(ElementKind::Face, shell_face_uses_[use_index].face);
                if (!face.has_value() || last_shell[*face] == shell_index) {
                    continue;
                }
                last_shell[*face] = shell_index;
                ++degrees[*face];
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
                const std::optional<std::uint32_t> face =
                  ordinalOf(ElementKind::Face, shell_face_uses_[use_index].face);
                if (!face.has_value() || last_shell[*face] == shell_index) {
                    continue;
                }
                last_shell[*face] = shell_index;
                face_shells_[cursor[*face]++] = shell_id;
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

Body::Body(BodyId id, vn::String name, vn::sptr<const vn::models::BrepShape> shape, Topology topology)
  : id_(id)
  , name_(std::move(name))
  , shape_(std::move(shape))
  , topology_(std::move(topology))
{}

BodyId Body::id() const noexcept
{
    return id_;
}

const vn::String& Body::name() const noexcept
{
    return name_;
}

vn::rptr<const vn::models::BrepShape> Body::shape() const noexcept
{
    return shape_.get();
}

const Topology& Body::topology() const noexcept
{
    return topology_;
}

Part::Part(PartId id, vn::String name, std::vector<vn::sptr<const Body>> bodies)
  : id_(id)
  , name_(std::move(name))
  , bodies_(std::move(bodies))
{
    std::sort(bodies_.begin(), bodies_.end(), [](const vn::sptr<const Body>& left, const vn::sptr<const Body>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    });
}

PartId Part::id() const noexcept
{
    return id_;
}

const vn::String& Part::name() const noexcept
{
    return name_;
}

std::span<const vn::sptr<const Body>> Part::bodies() const noexcept
{
    return bodies_;
}

vn::rptr<const Body> Part::body(BodyId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(bodies_.begin(), bodies_.end(), id,
                                        [](const vn::sptr<const Body>& body, BodyId wanted) {
                                            return body != nullptr && body->id() < wanted;
                                        });
    if (found == bodies_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

AssemblyDefinition::AssemblyDefinition(AssemblyId id, vn::String name, std::vector<Occurrence> occurrences)
  : id_(id)
  , name_(std::move(name))
  , occurrences_(std::move(occurrences))
{}

AssemblyId AssemblyDefinition::id() const noexcept
{
    return id_;
}

const vn::String& AssemblyDefinition::name() const noexcept
{
    return name_;
}

std::span<const Occurrence> AssemblyDefinition::occurrences() const noexcept
{
    return occurrences_;
}

vn::rptr<const Occurrence> AssemblyDefinition::occurrence(OccurrenceId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::find_if(occurrences_.begin(), occurrences_.end(),
                                    [id](const Occurrence& occurrence) { return occurrence.id == id; });
    return found != occurrences_.end() ? &*found : nullptr;
}

Assembly::Assembly() = default;

Assembly::Assembly(AssemblyId root, std::vector<vn::sptr<const AssemblyDefinition>> definitions,
                   std::vector<vn::sptr<const Part>> parts)
  : root_(root)
  , definitions_(std::move(definitions))
  , parts_(std::move(parts))
{
    const auto by_definition_id = [](const vn::sptr<const AssemblyDefinition>& left,
                                     const vn::sptr<const AssemblyDefinition>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    };
    const auto by_part_id = [](const vn::sptr<const Part>& left, const vn::sptr<const Part>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    };
    std::sort(definitions_.begin(), definitions_.end(), by_definition_id);
    std::sort(parts_.begin(), parts_.end(), by_part_id);
}

AssemblyId Assembly::root() const noexcept
{
    return root_;
}

std::span<const vn::sptr<const AssemblyDefinition>> Assembly::definitions() const noexcept
{
    return definitions_;
}

std::span<const vn::sptr<const Part>> Assembly::parts() const noexcept
{
    return parts_;
}

vn::rptr<const AssemblyDefinition> Assembly::definition(AssemblyId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(definitions_.begin(), definitions_.end(), id,
                                        [](const vn::sptr<const AssemblyDefinition>& definition, AssemblyId wanted) {
                                            return definition != nullptr && definition->id() < wanted;
                                        });
    if (found == definitions_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

vn::rptr<const Part> Assembly::part(PartId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(parts_.begin(), parts_.end(), id,
                                        [](const vn::sptr<const Part>& part, PartId wanted) {
                                            return part != nullptr && part->id() < wanted;
                                        });
    if (found == parts_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

std::optional<std::uint32_t> Assembly::definitionIndex(AssemblyId id) const noexcept
{
    if (!id.isValid()) {
        return std::nullopt;
    }
    const auto found = std::lower_bound(definitions_.begin(), definitions_.end(), id,
                                        [](const vn::sptr<const AssemblyDefinition>& definition, AssemblyId wanted) {
                                            return definition != nullptr && definition->id() < wanted;
                                        });
    if (found == definitions_.end() || *found == nullptr || (*found)->id() != id) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - definitions_.begin());
}

std::optional<std::uint32_t> Assembly::partIndex(PartId id) const noexcept
{
    if (!id.isValid()) {
        return std::nullopt;
    }
    const auto found = std::lower_bound(parts_.begin(), parts_.end(), id,
                                        [](const vn::sptr<const Part>& part, PartId wanted) {
                                            return part != nullptr && part->id() < wanted;
                                        });
    if (found == parts_.end() || *found == nullptr || (*found)->id() != id) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - parts_.begin());
}

vn::sptr<const Body> makeBody(BodyId id, vn::sptr<const vn::models::BrepShape> shape)
{
    if (!id.isValid()) {
        return {};
    }
#if defined(VN_BREP_HAS_OCCT)
    if (shape == nullptr || !shape->isValid() || shape->shape() == nullptr || shape->shape()->IsNull()) {
        return {};
    }

    try {
        std::optional<Topology> topology = detail::buildFreshTopology(*shape->shape());
        if (!topology.has_value()) {
            return {};
        }
        return vn::make_shared<Body>(id, shape->name(), std::move(shape), std::move(*topology));
    }
    catch (const std::exception&) {
        return {};
    }
#else
    (void)shape;
    return {};
#endif
}

namespace detail
{

Topology TopologyAccess::create(TopologyData&& data)
{
    return Topology(std::move(data));
}

} // namespace detail

VN_BREP_NS_END
