#include <vine/brep/Source.hpp>

#include <algorithm>
#include <cstddef>
#include <utility>

#if defined(VN_BREP_HAS_OCCT)
#    include "TopologyOrder.hpp"
#endif

VN_BREP_NS_BEGIN

Topology::Topology() = default;

Topology::Topology(std::vector<ElementId> faces, std::vector<ElementId> edges)
  : faces_(std::move(faces))
  , edges_(std::move(edges))
{}

std::size_t Topology::faceCount() const noexcept
{
    return faces_.size();
}

std::size_t Topology::edgeCount() const noexcept
{
    return edges_.size();
}

std::span<const ElementId> Topology::faces() const noexcept
{
    return faces_;
}

std::span<const ElementId> Topology::edges() const noexcept
{
    return edges_;
}

const ElementId& Topology::face(std::uint32_t ordinal) const noexcept
{
    return faces_[ordinal];
}

const ElementId& Topology::edge(std::uint32_t ordinal) const noexcept
{
    return edges_[ordinal];
}

std::optional<std::uint32_t> Topology::faceOrdinal(ElementId id) const noexcept
{
    const auto found = std::find(faces_.begin(), faces_.end(), id);
    if (found == faces_.end()) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - faces_.begin());
}

std::optional<std::uint32_t> Topology::edgeOrdinal(ElementId id) const noexcept
{
    const auto found = std::find(edges_.begin(), edges_.end(), id);
    if (found == edges_.end()) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - edges_.begin());
}

Body::Body(vn::String name, vn::sptr<const vn::models::BrepShape> shape, Topology topology)
  : name_(std::move(name))
  , shape_(std::move(shape))
  , topology_(std::move(topology))
{}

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

Part::Part(vn::String name, std::vector<vn::sptr<const Body>> bodies)
  : name_(std::move(name))
  , bodies_(std::move(bodies))
{}

const vn::String& Part::name() const noexcept
{
    return name_;
}

std::span<const vn::sptr<const Body>> Part::bodies() const noexcept
{
    return bodies_;
}

Assembly::Assembly() = default;

Assembly::Assembly(std::uint32_t root, std::vector<Node> nodes, std::vector<vn::sptr<const Part>> parts)
  : root_(root)
  , nodes_(std::move(nodes))
  , parts_(std::move(parts))
{}

std::uint32_t Assembly::root() const noexcept
{
    return root_;
}

const std::vector<Node>& Assembly::nodes() const noexcept
{
    return nodes_;
}

const std::vector<vn::sptr<const Part>>& Assembly::parts() const noexcept
{
    return parts_;
}

vn::sptr<const Body> makeBrepBody(vn::sptr<const vn::models::BrepShape> shape)
{
#if defined(VN_BREP_HAS_OCCT)
    if (shape == nullptr || !shape->isValid() || shape->shape() == nullptr || shape->shape()->IsNull()) {
        return {};
    }

    try {
        const std::vector<TopoDS_Face> faces = detail::mapFaces(*shape->shape());
        const std::vector<TopoDS_Edge> edges = detail::mapEdges(*shape->shape());
        if (faces.empty() && edges.empty()) {
            return {};
        }

        std::vector<ElementId> face_ids;
        face_ids.reserve(faces.size());
        std::vector<ElementId> edge_ids;
        edge_ids.reserve(edges.size());

        ElementId::Value next_id = 1;
        for (std::size_t index = 0u; index < faces.size(); ++index) {
            face_ids.emplace_back(next_id++);
        }
        for (std::size_t index = 0u; index < edges.size(); ++index) {
            edge_ids.emplace_back(next_id++);
        }

        auto body = vn::make_shared<Body>(shape->name(), std::move(shape), Topology(std::move(face_ids), std::move(edge_ids)));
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
