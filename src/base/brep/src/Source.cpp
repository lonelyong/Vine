#include <vine/brep/Source.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

#if defined(VN_BREP_HAS_OCCT)
#    include "TopologyOrder.hpp"
#endif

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

Topology::Topology() = default;

Topology::Topology(std::vector<ElementId> vertices, std::vector<ElementId> edges,
                   std::vector<ElementId> faces, std::vector<ElementId> shells)
{
    tables_[static_cast<std::size_t>(ElementKind::Vertex)] = std::move(vertices);
    tables_[static_cast<std::size_t>(ElementKind::Edge)]   = std::move(edges);
    tables_[static_cast<std::size_t>(ElementKind::Face)]   = std::move(faces);
    tables_[static_cast<std::size_t>(ElementKind::Shell)]  = std::move(shells);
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
    const std::vector<ElementId>& table = tables_[static_cast<std::size_t>(kind)];
    const auto                    found = std::find(table.begin(), table.end(), id);
    if (found == table.end()) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - table.begin());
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

vn::sptr<const Body> makeBrepBody(BodyId id, vn::sptr<const vn::models::BrepShape> shape)
{
    if (!id.isValid()) {
        return {};
    }
#if defined(VN_BREP_HAS_OCCT)
    if (shape == nullptr || !shape->isValid() || shape->shape() == nullptr || shape->shape()->IsNull()) {
        return {};
    }

    try {
        const std::vector<TopoDS_Vertex> vertices = detail::mapVertices(*shape->shape());
        const std::vector<TopoDS_Edge>   edges    = detail::mapEdges(*shape->shape());
        const std::vector<TopoDS_Face>   faces    = detail::mapFaces(*shape->shape());
        const std::vector<TopoDS_Shell>  shells   = detail::mapShells(*shape->shape());
        if (faces.empty() && edges.empty()) {
            return {};
        }

        ElementId::Value next_id = 1;

        std::vector<ElementId> vertex_ids;
        vertex_ids.reserve(vertices.size());
        for (std::size_t index = 0u; index < vertices.size(); ++index) {
            vertex_ids.emplace_back(next_id++);
        }
        std::vector<ElementId> edge_ids;
        edge_ids.reserve(edges.size());
        for (std::size_t index = 0u; index < edges.size(); ++index) {
            edge_ids.emplace_back(next_id++);
        }
        std::vector<ElementId> face_ids;
        face_ids.reserve(faces.size());
        for (std::size_t index = 0u; index < faces.size(); ++index) {
            face_ids.emplace_back(next_id++);
        }
        std::vector<ElementId> shell_ids;
        shell_ids.reserve(shells.size());
        for (std::size_t index = 0u; index < shells.size(); ++index) {
            shell_ids.emplace_back(next_id++);
        }

        auto body = vn::make_shared<Body>(id, shape->name(), std::move(shape),
                                          Topology(std::move(vertex_ids), std::move(edge_ids),
                                                   std::move(face_ids), std::move(shell_ids)));
        return body;
    }
    catch (const std::exception&) {
        return {};
    }
#else
    (void)shape;
    return {};
#endif
}

VN_BREP_NS_END
