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

bool lookupElementId(const ShapeIdMap& map, const TopoDS_Shape& shape, ElementId& out)
{
    if (shape.IsNull()) {
        out = ElementId{};
        return true;
    }
    if (!map.IsBound(shape)) {
        return false;
    }
    out = map.Find(shape);
    return out.isValid();
}

bool buildRelations(const ShapeElementBinding& elements, TopologyData& data)
{
    data.edge_endpoints.resize(elements.edges.size());
    for (std::size_t edge_index = 0u; edge_index < elements.edges.size(); ++edge_index) {
        TopoDS_Vertex start;
        TopoDS_Vertex end;
        TopExp::Vertices(elements.edges[edge_index], start, end, false);
        if (!lookupElementId(elements.vertex_ids, start, data.edge_endpoints[edge_index].start) ||
            !lookupElementId(elements.vertex_ids, end, data.edge_endpoints[edge_index].end)) {
            return false;
        }
    }

    data.face_wire_offsets.clear();
    data.face_wire_offsets.reserve(elements.faces.size() + 1u);
    data.face_wire_offsets.push_back(0u);
    data.wires.clear();
    data.coedges.clear();

    for (const TopoDS_Face& face : elements.faces) {
        const TopoDS_Face canonical_face = TopoDS::Face(face.Oriented(TopAbs_FORWARD));
        const TopoDS_Wire outer          = BRepTools::OuterWire(canonical_face);
        for (TopoDS_Iterator wire_it(canonical_face, false, false); wire_it.More(); wire_it.Next()) {
            const TopoDS_Shape& wire_value = wire_it.Value();
            if (wire_value.IsNull() || wire_value.ShapeType() != TopAbs_WIRE) {
                return false;
            }
            const TopoDS_Wire wire_shape = TopoDS::Wire(wire_value);
            Wire             wire;
            wire.first_coedge = static_cast<std::uint32_t>(data.coedges.size());
            wire.outer        = !outer.IsNull() && wire_shape.IsSame(outer);
            for (BRepTools_WireExplorer edge_it(wire_shape, canonical_face); edge_it.More(); edge_it.Next()) {
                const TopoDS_Edge& edge_shape = edge_it.Current();
                Coedge             coedge;
                if (!lookupElementId(elements.edge_ids, edge_shape, coedge.edge) || !coedge.edge.isValid()) {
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

    data.shell_face_offsets.clear();
    data.shell_face_offsets.reserve(elements.shells.size() + 1u);
    data.shell_face_offsets.push_back(0u);
    data.shell_face_uses.clear();
    for (const TopoDS_Shell& shell : elements.shells) {
        for (TopoDS_Iterator face_it(shell, true, false); face_it.More(); face_it.Next()) {
            const TopoDS_Shape& face_shape = face_it.Value();
            if (face_shape.IsNull() || face_shape.ShapeType() != TopAbs_FACE) {
                return false;
            }
            ShellFace use;
            if (!lookupElementId(elements.face_ids, face_shape, use.face) || !use.face.isValid()) {
                return false;
            }
            use.orientation = orientationOf(face_shape.Orientation());
            data.shell_face_uses.push_back(use);
        }
        data.shell_face_offsets.push_back(static_cast<std::uint32_t>(data.shell_face_uses.size()));
    }
    return true;
}

} // namespace

bool bindShapeElements(const TopoDS_Shape& shape, const Topology& topology, ShapeElementBinding& out,
                       vn::String& reason)
{
    out.vertices = mapVertices(shape);
    out.edges    = mapEdges(shape);
    out.faces    = mapFaces(shape);
    out.shells   = mapShells(shape);
    if (out.vertices.size() != topology.elementCount(ElementKind::Vertex) ||
        out.edges.size() != topology.elementCount(ElementKind::Edge) ||
        out.faces.size() != topology.elementCount(ElementKind::Face) ||
        out.shells.size() != topology.elementCount(ElementKind::Shell)) {
        reason = vn::String::fromUtf8("the body topology does not match its shape");
        return false;
    }

    for (const ElementKind kind : kElementKinds) {
        const std::span<const ElementId> table = topology.elements(kind);
        out.ids[static_cast<std::size_t>(kind)].assign(table.begin(), table.end());
    }

    std::unordered_set<ElementId::Value> seen;
    std::size_t total = 0u;
    for (const ElementKind kind : kElementKinds) {
        total += out.ids[static_cast<std::size_t>(kind)].size();
    }
    seen.reserve(total);
    out.next_id = 1u;

    const auto bind_ids = [&](ShapeIdMap& map, const auto& shapes, const ElementKind kind) {
        const std::vector<ElementId>& ids = out.ids[static_cast<std::size_t>(kind)];
        for (std::size_t index = 0u; index < shapes.size(); ++index) {
            const ElementId id = ids[index];
            if (!id.isValid() || !seen.insert(id.value()).second) {
                reason = vn::String::fromUtf8("the body topology has an invalid or duplicate element id");
                return false;
            }
            map.Bind(shapes[index], id);
            out.next_id = std::max(out.next_id, id.value() + 1u);
        }
        return true;
    };
    return bind_ids(out.vertex_ids, out.vertices, ElementKind::Vertex) &&
           bind_ids(out.edge_ids, out.edges, ElementKind::Edge) &&
           bind_ids(out.face_ids, out.faces, ElementKind::Face) &&
           bind_ids(out.shell_ids, out.shells, ElementKind::Shell);
}

std::optional<Topology> buildFreshTopology(const TopoDS_Shape& shape)
{
    if (shape.IsNull()) {
        return std::nullopt;
    }
    try {
        ShapeElementBinding elements;
        elements.vertices = mapVertices(shape);
        elements.edges    = mapEdges(shape);
        elements.faces    = mapFaces(shape);
        elements.shells   = mapShells(shape);
        if (elements.faces.empty() && elements.edges.empty()) {
            return std::nullopt;
        }

        ElementId::Value next_id = 1u;
        const auto assign_ids = [&](const auto& shapes, const ElementKind kind, ShapeIdMap& map) {
            std::vector<ElementId>& ids = elements.ids[static_cast<std::size_t>(kind)];
            ids.reserve(shapes.size());
            for (const auto& subshape : shapes) {
                const ElementId id(next_id++);
                ids.push_back(id);
                map.Bind(subshape, id);
            }
        };
        assign_ids(elements.vertices, ElementKind::Vertex, elements.vertex_ids);
        assign_ids(elements.edges, ElementKind::Edge, elements.edge_ids);
        assign_ids(elements.faces, ElementKind::Face, elements.face_ids);
        assign_ids(elements.shells, ElementKind::Shell, elements.shell_ids);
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
        elements.vertices = mapVertices(shape);
        elements.edges    = mapEdges(shape);
        elements.faces    = mapFaces(shape);
        elements.shells   = mapShells(shape);
        if (elements.faces.empty() && elements.edges.empty()) {
            return std::nullopt;
        }

        ElementId::Value                                  next_id = previous.next_id;
        std::vector<std::pair<ElementId, ElementId>>      kept;
        std::vector<ElementId>                            created;
        std::unordered_set<ElementId::Value>              surviving;
        std::size_t                                       new_elements = elements.vertices.size() + elements.edges.size() +
                                                                          elements.faces.size() + elements.shells.size();
        surviving.reserve(new_elements);
        kept.reserve(new_elements);
        created.reserve(new_elements);

        const auto assign_ids = [&](const auto& shapes, const ElementKind kind, ShapeIdMap& new_map,
                                    const ShapeIdMap& old_map) {
            std::vector<ElementId>& ids = elements.ids[static_cast<std::size_t>(kind)];
            ids.reserve(shapes.size());
            for (const auto& subshape : shapes) {
                ElementId id;
                if (old_map.IsBound(subshape)) {
                    id = old_map.Find(subshape);
                    if (surviving.insert(id.value()).second) {
                        kept.emplace_back(id, id);
                    }
                }
                else {
                    id = ElementId(next_id++);
                    created.push_back(id);
                }
                ids.push_back(id);
                new_map.Bind(subshape, id);
            }
        };
        assign_ids(elements.vertices, ElementKind::Vertex, elements.vertex_ids, previous.vertex_ids);
        assign_ids(elements.edges, ElementKind::Edge, elements.edge_ids, previous.edge_ids);
        assign_ids(elements.faces, ElementKind::Face, elements.face_ids, previous.face_ids);
        assign_ids(elements.shells, ElementKind::Shell, elements.shell_ids, previous.shell_ids);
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
