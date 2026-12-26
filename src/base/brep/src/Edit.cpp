#include <vine/brep/Edit.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(VN_BREP_HAS_OCCT)
#    include <BRepTools_ReShape.hxx>
#    include <NCollection_DataMap.hxx>
#    include <Standard_Failure.hxx>
#    include <TopTools_ShapeMapHasher.hxx>
#    include <TopoDS_Shape.hxx>

#    include "TopologyOrder.hpp"
#endif

VN_BREP_NS_BEGIN

ElementMap::ElementMap() = default;

ElementMap::ElementMap(std::vector<std::pair<ElementId, ElementId>> kept,
                               std::vector<ElementId>                        deleted,
                               std::vector<ElementId>                        created)
  : kept_(std::move(kept))
  , deleted_(std::move(deleted))
  , created_(std::move(created))
{
    std::sort(kept_.begin(), kept_.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::sort(deleted_.begin(), deleted_.end());
}

std::span<const std::pair<ElementId, ElementId>> ElementMap::kept() const noexcept
{
    return kept_;
}

std::span<const ElementId> ElementMap::deleted() const noexcept
{
    return deleted_;
}

std::span<const ElementId> ElementMap::created() const noexcept
{
    return created_;
}

std::optional<ElementId> ElementMap::mapped(ElementId old_id) const noexcept
{
    const auto found = std::lower_bound(kept_.begin(), kept_.end(), old_id, [](const auto& pair, ElementId id) {
        return pair.first < id;
    });
    if (found == kept_.end() || found->first != old_id) {
        return std::nullopt;
    }
    return found->second;
}

bool ElementMap::wasDeleted(ElementId old_id) const noexcept
{
    return std::binary_search(deleted_.begin(), deleted_.end(), old_id);
}

EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids)
{
    EditResult result;
    if (face_ids.empty()) {
        result.reason = vn::String::fromUtf8("no face was named");
        return result;
    }
    const vn::rptr<const vn::models::BrepShape> shape_handle = body.shape();
    if (shape_handle == nullptr || !shape_handle->isValid() || shape_handle->shape() == nullptr) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }

#if !defined(VN_BREP_HAS_OCCT)
    result.reason = vn::String::fromUtf8("this build has no B-rep backend");
    return result;
#else
    if (shape_handle->shape()->IsNull()) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }
    try {
        const Topology& topology = body.topology();
        std::vector<bool>   remove_face(topology.faceCount(), false);
        std::size_t         selected_count = 0u;
        for (const ElementId id : face_ids) {
            const std::optional<std::uint32_t> ordinal = topology.faceOrdinal(id);
            if (!ordinal.has_value()) {
                result.reason = vn::String::fromUtf8("the selected element is not a face of this body revision");
                return result;
            }
            if (!remove_face[*ordinal]) {
                remove_face[*ordinal] = true;
                ++selected_count;
            }
        }
        if (selected_count == topology.faceCount()) {
            result.reason = vn::String::fromUtf8("deleting every face would leave no geometry");
            return result;
        }

        const TopoDS_Shape& source_shape = *shape_handle->shape();
        const std::vector<TopoDS_Face> source_faces = detail::mapFaces(source_shape);
        const std::vector<TopoDS_Edge> source_edges = detail::mapEdges(source_shape);
        if (source_faces.size() != topology.faceCount() || source_edges.size() != topology.edgeCount()) {
            result.reason = vn::String::fromUtf8("the body topology does not match its shape");
            return result;
        }

        BRepTools_ReShape reshaper;
        for (std::size_t face_index = 0u; face_index < source_faces.size(); ++face_index) {
            if (remove_face[face_index]) {
                reshaper.Remove(source_faces[face_index]);
            }
        }
        TopoDS_Shape edited_shape = reshaper.Apply(source_shape);
        if (edited_shape.IsNull()) {
            result.reason = vn::String::fromUtf8("the backend produced no shape for the face deletion");
            return result;
        }

        const std::vector<TopoDS_Face> edited_faces = detail::mapFaces(edited_shape);
        const std::vector<TopoDS_Edge> edited_edges = detail::mapEdges(edited_shape);
        if (edited_faces.empty()) {
            result.reason = vn::String::fromUtf8("the face deletion would leave no geometry");
            return result;
        }

        NCollection_DataMap<TopoDS_Shape, ElementId, TopTools_ShapeMapHasher> old_face_ids;
        NCollection_DataMap<TopoDS_Shape, ElementId, TopTools_ShapeMapHasher> old_edge_ids;
        ElementId::Value                                                     next_id = 1u;
        for (std::size_t face_index = 0u; face_index < source_faces.size(); ++face_index) {
            const ElementId id = topology.face(static_cast<std::uint32_t>(face_index));
            old_face_ids.Bind(source_faces[face_index], id);
            next_id = std::max(next_id, id.value() + 1u);
        }
        for (std::size_t edge_index = 0u; edge_index < source_edges.size(); ++edge_index) {
            const ElementId id = topology.edge(static_cast<std::uint32_t>(edge_index));
            old_edge_ids.Bind(source_edges[edge_index], id);
            next_id = std::max(next_id, id.value() + 1u);
        }

        std::vector<ElementId>                               new_face_ids;
        std::vector<ElementId>                               new_edge_ids;
        std::vector<std::pair<ElementId, ElementId>>         kept;
        std::vector<ElementId>                               created;
        std::unordered_set<ElementId::Value>                 surviving;
        new_face_ids.reserve(edited_faces.size());
        new_edge_ids.reserve(edited_edges.size());

        for (const TopoDS_Face& face : edited_faces) {
            ElementId id;
            if (old_face_ids.IsBound(face)) {
                id = old_face_ids.Find(face);
                kept.emplace_back(id, id);
                surviving.insert(id.value());
            }
            else {
                id = ElementId(next_id++);
                created.push_back(id);
            }
            new_face_ids.push_back(id);
        }
        for (const TopoDS_Edge& edge : edited_edges) {
            ElementId id;
            if (old_edge_ids.IsBound(edge)) {
                id = old_edge_ids.Find(edge);
                kept.emplace_back(id, id);
                surviving.insert(id.value());
            }
            else {
                id = ElementId(next_id++);
                created.push_back(id);
            }
            new_edge_ids.push_back(id);
        }

        for (const ElementId removed_id : face_ids) {
            if (surviving.contains(removed_id.value())) {
                result.reason = vn::String::fromUtf8("the backend did not remove the selected face");
                return result;
            }
        }

        std::vector<ElementId> deleted;
        deleted.reserve(topology.faceCount() + topology.edgeCount() - surviving.size());
        for (const ElementId id : topology.faces()) {
            if (!surviving.contains(id.value())) {
                deleted.push_back(id);
            }
        }
        for (const ElementId id : topology.edges()) {
            if (!surviving.contains(id.value())) {
                deleted.push_back(id);
            }
        }

        auto edited_shape_handle = vn::make_shared<vn::models::BrepShape>();
        edited_shape_handle->setName(shape_handle->name());
        edited_shape_handle->setRevision(shape_handle->revision() + 1u);
        edited_shape_handle->setShape(std::make_shared<const TopoDS_Shape>(std::move(edited_shape)));

        result.body = vn::make_shared<Body>(
          body.name(),
          vn::sptr<const vn::models::BrepShape>(edited_shape_handle),
          Topology(std::move(new_face_ids), std::move(new_edge_ids)));
        result.elements = ElementMap(std::move(kept), std::move(deleted), std::move(created));
        result.ok       = true;
        result.changed  = true;
        return result;
    }
    catch (const Standard_Failure&) {
        result.reason = vn::String::fromUtf8("the backend refused the face deletion");
        return result;
    }
    catch (const std::exception&) {
        result.reason = vn::String::fromUtf8("the face deletion failed");
        return result;
    }
#endif
}

VN_BREP_NS_END
