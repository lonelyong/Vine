#include "TopologyBuild.hpp"

#if defined(VN_BREP_HAS_OCCT)

#    include <algorithm>
#    include <cstddef>
#    include <cstdint>
#    include <exception>
#    include <unordered_set>
#    include <utility>
#    include <vector>

#    include <BRepTools.hxx>
#    include <BRepTools_WireExplorer.hxx>
#    include <Standard_Failure.hxx>
#    include <TopAbs_Orientation.hxx>
#    include <TopExp.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Iterator.hxx>
#    include <TopoDS_Wire.hxx>

#    include "TopologyOrder.hpp"

namespace vn::brep::detail
{

namespace
{

Orientation orientationOf(const TopAbs_Orientation orientation) noexcept
{
    return orientation == TopAbs_REVERSED ? Orientation::Reversed : Orientation::Forward;
}

/**
 * @brief Returns the ordered shape index for one element kind.
 *
 * @param subshapes Ordered subshapes containing the four per-kind indexes.
 * @param kind      Element kind whose index is requested.
 * @return Borrowed shape index whose 1-based positions match the kind's element vector.
 */
const ShapeIndexMap& shapeIndex(const OrderedSubshapes& subshapes, const ElementKind kind) noexcept
{
    switch (kind) {
    case ElementKind::Vertex: return subshapes.vertex_index;
    case ElementKind::Edge: return subshapes.edge_index;
    case ElementKind::Face: return subshapes.face_index;
    case ElementKind::Shell: return subshapes.shell_index;
    }
    return subshapes.vertex_index;
}

/**
 * @brief Resolves one shape to its stable element id through its kind's ordered shape index and id table.
 *
 * @param index Shape index whose 1-based position is the element ordinal.
 * @param ids   Element ids in ordinal order.
 * @param shape Shape to resolve; a null shape maps to an invalid id and succeeds.
 * @param out   Receives the resolved id, or an invalid id for a null shape.
 * @return true when the shape is null or found with a valid id.
 */
bool lookupElementId(const ShapeIndexMap& index, const std::vector<ElementId>& ids, const TopoDS_Shape& shape,
                     ElementId& out)
{
    if (shape.IsNull()) {
        out = ElementId{};
        return true;
    }
    const int position = index.FindIndex(shape);
    if (position <= 0 || static_cast<std::size_t>(position) > ids.size()) {
        return false;
    }
    out = ids[static_cast<std::size_t>(position) - 1u];
    return out.isValid();
}

/**
 * @brief Extracts every edge's start/end vertex ids into @p data.
 *
 * @param elements Ordered subshapes and element ids of the body revision.
 * @param data     Topology records receiving the endpoint table.
 * @return true when every endpoint resolved to a vertex of the revision.
 */
bool buildEdgeEndpoints(const ShapeElementBinding& elements, TopologyData& data)
{
    const std::vector<ElementId>& vertex_ids = elements.ids[static_cast<std::size_t>(ElementKind::Vertex)];
    const OrderedSubshapes&       subshapes  = elements.subshapes;
    data.edge_endpoints.resize(subshapes.edges.size());
    for (std::size_t edge_index = 0u; edge_index < subshapes.edges.size(); ++edge_index) {
        TopoDS_Vertex start;
        TopoDS_Vertex end;
        TopExp::Vertices(subshapes.edges[edge_index], start, end, false);
        if (!lookupElementId(subshapes.vertex_index, vertex_ids, start, data.edge_endpoints[edge_index].start) ||
            !lookupElementId(subshapes.vertex_index, vertex_ids, end, data.edge_endpoints[edge_index].end)) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Extracts every face's ordered wires and their oriented coedges into @p data.
 *
 * @param elements Ordered subshapes and element ids of the body revision.
 * @param data     Topology records receiving wires, coedges and face offsets.
 * @return true when every face boundary resolved to wires and edges of the revision.
 */
bool buildFaceWires(const ShapeElementBinding& elements, TopologyData& data)
{
    const std::vector<ElementId>& edge_ids  = elements.ids[static_cast<std::size_t>(ElementKind::Edge)];
    const OrderedSubshapes&       subshapes = elements.subshapes;

    data.face_wire_offsets.clear();
    data.face_wire_offsets.reserve(subshapes.faces.size() + 1u);
    data.face_wire_offsets.push_back(0u);
    data.wires.clear();
    data.coedges.clear();

    for (const TopoDS_Face& face : subshapes.faces) {
        const TopoDS_Face canonical_face = TopoDS::Face(face.Oriented(TopAbs_FORWARD));
        const TopoDS_Wire outer          = BRepTools::OuterWire(canonical_face);
        for (TopoDS_Iterator wire_it(canonical_face, false, true); wire_it.More(); wire_it.Next()) {
            const TopoDS_Shape& wire_value = wire_it.Value();
            if (wire_value.IsNull() || wire_value.ShapeType() != TopAbs_WIRE) {
                return false;
            }
            const TopoDS_Wire wire_shape = TopoDS::Wire(wire_value);
            Wire              wire;
            wire.first_coedge = static_cast<std::uint32_t>(data.coedges.size());
            wire.outer        = !outer.IsNull() && wire_shape.IsSame(outer);
            for (BRepTools_WireExplorer edge_it(wire_shape, canonical_face); edge_it.More(); edge_it.Next()) {
                const TopoDS_Edge& edge_shape = edge_it.Current();
                Coedge             coedge;
                if (!lookupElementId(subshapes.edge_index, edge_ids, edge_shape, coedge.edge) ||
                    !coedge.edge.isValid()) {
                    return false;
                }
                coedge.orientation = orientationOf(edge_shape.Orientation());
                data.coedges.push_back(coedge);
            }
            wire.coedge_count = static_cast<std::uint32_t>(data.coedges.size()) - wire.first_coedge;
            data.wires.push_back(wire);
        }
        data.face_wire_offsets.push_back(static_cast<std::uint32_t>(data.wires.size()));
    }
    return true;
}

/**
 * @brief Extracts every shell's ordered face uses into @p data.
 *
 * @param elements Ordered subshapes and element ids of the body revision.
 * @param data     Topology records receiving shell uses and shell offsets.
 * @return true when every shell child resolved to a face of the revision.
 */
bool buildShellFaces(const ShapeElementBinding& elements, TopologyData& data)
{
    const std::vector<ElementId>& face_ids  = elements.ids[static_cast<std::size_t>(ElementKind::Face)];
    const OrderedSubshapes&       subshapes = elements.subshapes;

    data.shell_face_offsets.clear();
    data.shell_face_offsets.reserve(subshapes.shells.size() + 1u);
    data.shell_face_offsets.push_back(0u);
    data.shell_face_uses.clear();
    for (const TopoDS_Shell& shell : subshapes.shells) {
        for (TopoDS_Iterator face_it(shell, true, true); face_it.More(); face_it.Next()) {
            const TopoDS_Shape& face_shape = face_it.Value();
            if (face_shape.IsNull() || face_shape.ShapeType() != TopAbs_FACE) {
                return false;
            }
            ShellFace use;
            if (!lookupElementId(subshapes.face_index, face_ids, face_shape, use.face) || !use.face.isValid()) {
                return false;
            }
            use.orientation = orientationOf(face_shape.Orientation());
            data.shell_face_uses.push_back(use);
        }
        data.shell_face_offsets.push_back(static_cast<std::uint32_t>(data.shell_face_uses.size()));
    }
    return true;
}

bool buildRelations(const ShapeElementBinding& elements, TopologyData& data)
{
    return buildEdgeEndpoints(elements, data) && buildFaceWires(elements, data) && buildShellFaces(elements, data);
}

} // namespace

bool bindShapeElements(const TopoDS_Shape& shape, const Topology& topology, ShapeElementBinding& out,
                       vn::String& reason)
{
    out.subshapes = mapOrderedSubshapes(shape);
    if (out.subshapes.vertices.size() != topology.elementCount(ElementKind::Vertex) ||
        out.subshapes.edges.size() != topology.elementCount(ElementKind::Edge) ||
        out.subshapes.faces.size() != topology.elementCount(ElementKind::Face) ||
        out.subshapes.shells.size() != topology.elementCount(ElementKind::Shell)) {
        reason = vn::String::fromUtf8("the body topology does not match its shape");
        return false;
    }

    for (const ElementKind kind : kElementKinds) {
        const std::span<const ElementId> table = topology.elements(kind);
        out.ids[static_cast<std::size_t>(kind)].assign(table.begin(), table.end());
    }

    std::unordered_set<ElementId::Value> seen;
    std::size_t                          total = 0u;
    for (const ElementKind kind : kElementKinds) {
        total += out.ids[static_cast<std::size_t>(kind)].size();
    }
    seen.reserve(total);
    out.next_id = 1u;

    for (const ElementKind kind : kElementKinds) {
        const std::vector<ElementId>& ids   = out.ids[static_cast<std::size_t>(kind)];
        const ShapeIndexMap&          index = shapeIndex(out.subshapes, kind);
        if (static_cast<std::size_t>(index.Extent()) != ids.size()) {
            reason = vn::String::fromUtf8("the body topology does not match its shape");
            return false;
        }
        for (const ElementId id : ids) {
            if (!id.isValid() || !seen.insert(id.value()).second) {
                reason = vn::String::fromUtf8("the body topology has an invalid or duplicate element id");
                return false;
            }
            out.next_id = std::max(out.next_id, id.value() + 1u);
        }
    }
    return true;
}

std::optional<Topology> buildFreshTopology(const TopoDS_Shape& shape)
{
    if (shape.IsNull()) {
        return std::nullopt;
    }
    try {
        ShapeElementBinding elements;
        elements.subshapes = mapOrderedSubshapes(shape);
        if (elements.subshapes.faces.empty() && elements.subshapes.edges.empty()) {
            return std::nullopt;
        }

        ElementId::Value next_id = 1u;
        for (const ElementKind kind : kElementKinds) {
            std::vector<ElementId>& ids = elements.ids[static_cast<std::size_t>(kind)];
            ids.resize(static_cast<std::size_t>(shapeIndex(elements.subshapes, kind).Extent()));
            for (ElementId& id : ids) {
                id = ElementId(next_id++);
            }
        }
        elements.next_id = next_id;

        TopologyData data;
        if (!buildRelations(elements, data)) {
            return std::nullopt;
        }
        data.tables = std::move(elements.ids);
        return TopologyAccess::create(std::move(data));
    }
    catch (const Standard_Failure&) {
        return std::nullopt;
    }
    catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<RebuiltTopology> rebuildTopology(const TopoDS_Shape& shape, const ShapeElementBinding& previous)
{
    if (shape.IsNull()) {
        return std::nullopt;
    }
    try {
        ShapeElementBinding elements;
        elements.subshapes = mapOrderedSubshapes(shape);
        if (elements.subshapes.faces.empty() && elements.subshapes.edges.empty()) {
            return std::nullopt;
        }

        ElementId::Value                            next_id = previous.next_id;
        std::vector<std::pair<ElementId, ElementId>> kept;
        std::vector<ElementId>                       created;
        std::unordered_set<ElementId::Value>         surviving;
        const std::size_t new_elements = elements.subshapes.vertices.size() + elements.subshapes.edges.size() +
                                         elements.subshapes.faces.size() + elements.subshapes.shells.size();
        surviving.reserve(new_elements);
        kept.reserve(new_elements);
        created.reserve(new_elements);

        const auto assign_ids = [&](const ElementKind kind) {
            const ShapeIndexMap&          new_shapes = shapeIndex(elements.subshapes, kind);
            const ShapeIndexMap&          old_shapes = shapeIndex(previous.subshapes, kind);
            const std::vector<ElementId>& old_ids    = previous.ids[static_cast<std::size_t>(kind)];
            std::vector<ElementId>&       ids        = elements.ids[static_cast<std::size_t>(kind)];
            ids.reserve(static_cast<std::size_t>(new_shapes.Extent()));
            for (int position = 1; position <= new_shapes.Extent(); ++position) {
                const TopoDS_Shape& subshape     = new_shapes.FindKey(position);
                const int           old_position = old_shapes.FindIndex(subshape);
                ElementId           id;
                if (old_position > 0 && static_cast<std::size_t>(old_position) <= old_ids.size()) {
                    id = old_ids[static_cast<std::size_t>(old_position) - 1u];
                    if (surviving.insert(id.value()).second) {
                        kept.emplace_back(id, id);
                    }
                }
                else {
                    id = ElementId(next_id++);
                    created.push_back(id);
                }
                ids.push_back(id);
            }
        };
        for (const ElementKind kind : kElementKinds) {
            assign_ids(kind);
        }
        elements.next_id = next_id;

        std::vector<ElementId> deleted;
        for (const ElementKind kind : kElementKinds) {
            for (const ElementId old_id : previous.ids[static_cast<std::size_t>(kind)]) {
                if (!surviving.contains(old_id.value())) {
                    deleted.push_back(old_id);
                }
            }
        }

        TopologyData data;
        if (!buildRelations(elements, data)) {
            return std::nullopt;
        }
        data.tables = std::move(elements.ids);

        RebuiltTopology rebuilt;
        rebuilt.topology = TopologyAccess::create(std::move(data));
        rebuilt.elements = ElementMap(std::move(kept), std::move(deleted), std::move(created));
        return rebuilt;
    }
    catch (const Standard_Failure&) {
        return std::nullopt;
    }
    catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace vn::brep::detail

#endif // defined(VN_BREP_HAS_OCCT)
