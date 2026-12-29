#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/Address.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Cone.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/Model.hpp>
#include <vine/progress/ProgressIndicator.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "TopologyBuild.hpp"

using vn::brep::Assembly;
using vn::brep::AssemblyDefinition;
using vn::brep::AssemblyEdit;
using vn::brep::AssemblyId;
using vn::brep::Body;
using vn::brep::BodyId;
using vn::brep::Coedge;
using vn::brep::EdgeEndpoints;
using vn::brep::EditResult;
using vn::brep::ElementAddress;
using vn::brep::PlacedBody;
using vn::brep::ElementKind;
using vn::brep::ElementMap;
using vn::brep::Occurrence;
using vn::brep::OccurrenceId;
using vn::brep::Orientation;
using vn::brep::OccurrencePath;
using vn::brep::Part;
using vn::brep::PartId;
using vn::brep::ShellFace;
using vn::brep::Topology;
using vn::brep::Wire;
using vn::brep::ElementId;
using vn::brep::deleteFaces;
using vn::brep::hasBackend;
using vn::brep::makeBrep;
using vn::brep::makeBody;
using vn::brep::offsetFace;
using vn::brep::tessellateToAssembly;
using vn::brep::TessellationCache;
using vn::brep::validateAssembly;

namespace
{

/// A body built from a box primitive, or null without a backend.
vn::sptr<const Body> boxBody(BodyId id = BodyId(1u))
{
    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("box"));
    const vn::sptr<vn::models::BrepShape> shape = makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    return makeBody(id, shape);
}

/// A shared part definition with one body.
vn::sptr<const Part> oneBodyPart(const vn::sptr<const Body>& body, PartId part_id = PartId(1u))
{
    return vn::make_shared<Part>(part_id, vn::String::fromUtf8("part"), std::vector<vn::sptr<const Body>>{ body });
}

/// An assembly with one root definition and two occurrences of one part definition.
vn::sptr<const Assembly> twoInstanceAssembly(const vn::sptr<const Body>& body)
{
    if (body == nullptr) {
        return {};
    }
    const auto                      part = oneBodyPart(body);
    std::vector<Occurrence>         occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String::fromUtf8("first");
    occurrences[0].target = part->id();
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String::fromUtf8("second");
    occurrences[1].target = part->id();
    occurrences[1].transform.element(0, 3) = 10.0;

    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// An assembly with one root occurrence placing one part definition with one body.
vn::sptr<const Assembly> singleBodyAssembly(const vn::sptr<const Body>& body, const PartId part_id)
{
    if (body == nullptr) {
        return {};
    }
    const auto part = oneBodyPart(body, part_id);
    std::vector<Occurrence> occurrences(1u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String::fromUtf8("instance");
    occurrences[0].target = part_id;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// Returns the single mesh entry of a one-body projection, or null when the projection is empty.
const vn::models::Mesh* onlyMesh(const vn::sptr<vn::brep::TessellatedAssembly>& projection)
{
    if (projection == nullptr || projection->model == nullptr || projection->model->meshes().empty()) {
        return nullptr;
    }
    return projection->model->meshes().front().mesh.get();
}

bool containsId(const std::span<const ElementId> ids, const ElementId wanted)
{
    return std::find(ids.begin(), ids.end(), wanted) != ids.end();
}

/**
 * @brief Checks the structural invariants every built topology must satisfy.
 *
 * @param topology Topology to verify; borrowed.
 */
void expectConsistentIncidence(const Topology& topology)
{
    const std::size_t vertex_count = topology.elementCount(ElementKind::Vertex);
    const std::size_t edge_count   = topology.elementCount(ElementKind::Edge);
    const std::size_t face_count   = topology.elementCount(ElementKind::Face);
    const std::size_t shell_count  = topology.elementCount(ElementKind::Shell);

    EXPECT_EQ(topology.edgeEndpoints().size(), edge_count);
    for (std::size_t edge_index = 0u; edge_index < edge_count; ++edge_index) {
        const ElementId      edge_id   = topology.element(ElementKind::Edge, static_cast<std::uint32_t>(edge_index));
        const EdgeEndpoints& endpoints = topology.edgeEndpoints()[edge_index];
        const std::optional<EdgeEndpoints> resolved = topology.edgeEndpoints(edge_id);
        ASSERT_TRUE(resolved.has_value());
        EXPECT_EQ(*resolved, endpoints);
        if (endpoints.start.isValid()) {
            EXPECT_TRUE(topology.ordinalOf(ElementKind::Vertex, endpoints.start).has_value());
            EXPECT_TRUE(containsId(topology.vertexEdges(endpoints.start), edge_id));
        }
        if (endpoints.end.isValid()) {
            EXPECT_TRUE(topology.ordinalOf(ElementKind::Vertex, endpoints.end).has_value());
            EXPECT_TRUE(containsId(topology.vertexEdges(endpoints.end), edge_id));
        }

        const std::span<const ElementId> incident_faces = topology.edgeFaces(edge_id);
        EXPECT_TRUE(std::is_sorted(incident_faces.begin(), incident_faces.end()))
          << "edge faces are listed in ascending element id order";
        EXPECT_EQ(std::adjacent_find(incident_faces.begin(), incident_faces.end()), incident_faces.end())
          << "an edge lists each incident face once";
        for (const ElementId face_id : incident_faces) {
            EXPECT_TRUE(topology.ordinalOf(ElementKind::Face, face_id).has_value());
            bool referenced = false;
            for (const Wire& wire : topology.wiresOfFace(face_id)) {
                for (const Coedge& coedge : topology.coedgesOfWire(wire)) {
                    referenced = referenced || coedge.edge == edge_id;
                }
            }
            EXPECT_TRUE(referenced) << "edge->face adjacency must be derived from face coedges";
        }
    }

    for (std::size_t vertex_index = 0u; vertex_index < vertex_count; ++vertex_index) {
        const ElementId vertex_id = topology.element(ElementKind::Vertex, static_cast<std::uint32_t>(vertex_index));
        const std::span<const ElementId> incident_edges = topology.vertexEdges(vertex_id);
        EXPECT_TRUE(std::is_sorted(incident_edges.begin(), incident_edges.end()))
          << "vertex edges are listed in ascending element id order";
        for (const ElementId edge_id : incident_edges) {
            const std::optional<EdgeEndpoints> endpoints = topology.edgeEndpoints(edge_id);
            ASSERT_TRUE(endpoints.has_value());
            EXPECT_TRUE(endpoints->start == vertex_id || endpoints->end == vertex_id);
        }
    }

    for (std::size_t face_index = 0u; face_index < face_count; ++face_index) {
        const ElementId face_id = topology.element(ElementKind::Face, static_cast<std::uint32_t>(face_index));
        const std::span<const Wire> wires = topology.wiresOfFace(face_id);
        std::size_t outer_count = 0u;
        for (const Wire& wire : wires) {
            if (wire.outer) {
                ++outer_count;
            }
            const std::span<const Coedge> coedges = topology.coedgesOfWire(wire);
            std::optional<ElementId> first;
            std::optional<ElementId> current;
            for (const Coedge& coedge : coedges) {
                EXPECT_TRUE(topology.ordinalOf(ElementKind::Edge, coedge.edge).has_value());
                const std::optional<EdgeEndpoints> endpoints = topology.edgeEndpoints(coedge.edge);
                ASSERT_TRUE(endpoints.has_value());
                EXPECT_TRUE(containsId(topology.edgeFaces(coedge.edge), face_id));
                const ElementId from = coedge.orientation == Orientation::Forward ? endpoints->start : endpoints->end;
                const ElementId to   = coedge.orientation == Orientation::Forward ? endpoints->end : endpoints->start;
                if (!from.isValid() || !to.isValid()) {
                    continue;
                }
                if (!first.has_value()) {
                    first   = from;
                    current = to;
                }
                else {
                    EXPECT_EQ(current, from) << "consecutive coedges must connect at their shared vertex";
                    current = to;
                }
            }
            if (first.has_value()) {
                EXPECT_EQ(current, first) << "a face boundary wire must be closed";
            }
        }
        if (!wires.empty()) {
            EXPECT_EQ(outer_count, 1u) << "a non-empty face has one outer wire and zero or more inner wires";
        }
        const std::span<const ElementId> shells = topology.faceShells(face_id);
        EXPECT_TRUE(std::is_sorted(shells.begin(), shells.end()))
          << "face shells are listed in ascending element id order";
        for (const ElementId shell_id : shells) {
            EXPECT_TRUE(topology.ordinalOf(ElementKind::Shell, shell_id).has_value());
            bool referenced = false;
            for (const ShellFace& use : topology.facesOfShell(shell_id)) {
                referenced = referenced || use.face == face_id;
            }
            EXPECT_TRUE(referenced) << "face->shell adjacency must be derived from shell face uses";
        }
    }

    for (std::size_t shell_index = 0u; shell_index < shell_count; ++shell_index) {
        const ElementId shell_id = topology.element(ElementKind::Shell, static_cast<std::uint32_t>(shell_index));
        for (const ShellFace& use : topology.facesOfShell(shell_id)) {
            EXPECT_TRUE(topology.ordinalOf(ElementKind::Face, use.face).has_value());
            EXPECT_TRUE(containsId(topology.faceShells(use.face), shell_id));
        }
    }
}

} // namespace

TEST(BrepSourceTest, ElementAddressCarriesOccurrencePartBodyAndElementIdentity)
{
    const OccurrencePath first_path({ OccurrenceId(1u) });
    const OccurrencePath second_path({ OccurrenceId(2u) });
    const PlacedBody first_owner{ first_path, PartId(1u), BodyId(2u) };
    const PlacedBody second_owner{ second_path, PartId(1u), BodyId(2u) };
    const PlacedBody expected_owner{ first_path, PartId(1u), BodyId(2u) };
    EXPECT_EQ(first_owner, expected_owner);
    EXPECT_NE(first_owner, second_owner);
    EXPECT_LT(first_owner, second_owner);

    const ElementAddress first_face{ first_owner, ElementKind::Face, ElementId(7u) };
    const ElementAddress second_face{ first_owner, ElementKind::Face, ElementId(8u) };
    const ElementAddress first_edge{ first_owner, ElementKind::Edge, ElementId(1u) };
    const ElementAddress other_occurrence{ second_owner, ElementKind::Face, ElementId(7u) };
    const ElementAddress expected_face{ first_owner, ElementKind::Face, ElementId(7u) };
    EXPECT_EQ(first_face, expected_face);
    EXPECT_LT(first_face, second_face);
    EXPECT_LT(first_edge, first_face);
    EXPECT_LT(second_face, other_occurrence);
}

TEST(BrepSourceTest, TessellationCacheTracksCapacityWithoutRequiringABackend)
{
    TessellationCache default_cache;
    EXPECT_EQ(default_cache.capacity(), TessellationCache::kDefaultCapacity);
    EXPECT_EQ(default_cache.size(), 0u);

    TessellationCache cache(3u);
    EXPECT_EQ(cache.capacity(), 3u);
    EXPECT_EQ(cache.size(), 0u);
    cache.setCapacity(0u);
    EXPECT_EQ(cache.capacity(), 0u);
    EXPECT_EQ(cache.size(), 0u);

    cache.clear();
    EXPECT_EQ(cache.size(), 0u);

    TessellationCache moved(std::move(cache));
    EXPECT_EQ(moved.capacity(), 0u);
    EXPECT_EQ(moved.size(), 0u);
    moved.setCapacity(5u);
    EXPECT_EQ(moved.capacity(), 5u);
}

TEST(BrepSourceTest, TessellationCacheIsBoundedAndEvictsLeastRecentlyUsed)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a cache hit needs tessellated bodies";
    }

    const auto body_a = boxBody(BodyId(1u));
    const auto body_b = boxBody(BodyId(2u));
    const auto body_c = boxBody(BodyId(3u));
    ASSERT_NE(body_a.get(), nullptr);
    ASSERT_NE(body_b.get(), nullptr);
    ASSERT_NE(body_c.get(), nullptr);
    const auto part_a  = singleBodyAssembly(body_a, PartId(1u));
    const auto part_b  = singleBodyAssembly(body_b, PartId(2u));
    const auto part_c  = singleBodyAssembly(body_c, PartId(3u));
    ASSERT_NE(part_a.get(), nullptr);
    ASSERT_NE(part_b.get(), nullptr);
    ASSERT_NE(part_c.get(), nullptr);

    TessellationCache cache(2u);
    EXPECT_EQ(cache.capacity(), 2u);
    const vn::brep::TessellationOptions options;

    const auto first_a = tessellateToAssembly(*part_a, options, &cache);
    ASSERT_NE(first_a.get(), nullptr);
    EXPECT_EQ(cache.size(), 1u);
    const vn::models::Mesh* const mesh_a = onlyMesh(first_a);
    ASSERT_NE(mesh_a, nullptr);

    const auto first_b = tessellateToAssembly(*part_b, options, &cache);
    ASSERT_NE(first_b.get(), nullptr);
    EXPECT_EQ(cache.size(), 2u);
    const vn::models::Mesh* const mesh_b = onlyMesh(first_b);
    ASSERT_NE(mesh_b, nullptr);

    const auto hit_a = tessellateToAssembly(*part_a, options, &cache);
    ASSERT_NE(hit_a.get(), nullptr);
    EXPECT_EQ(onlyMesh(hit_a), mesh_a) << "a hit reuses the cached chunk mesh";
    ASSERT_EQ(first_a->topology->bodies().size(), 1u);
    ASSERT_EQ(hit_a->topology->bodies().size(), 1u);
    EXPECT_EQ(hit_a->topology->bodies()[0].topology_map.get(), first_a->topology->bodies()[0].topology_map.get())
      << "a body at entry base zero shares its immutable local topology map on a cache hit";
    EXPECT_EQ(cache.size(), 2u);

    const auto second_c = tessellateToAssembly(*part_c, options, &cache);
    ASSERT_NE(second_c.get(), nullptr);
    EXPECT_EQ(cache.size(), 2u) << "storing a third body must evict the least recently used one";
    const vn::models::Mesh* const mesh_c = onlyMesh(second_c);
    ASSERT_NE(mesh_c, nullptr);

    const auto kept_a = tessellateToAssembly(*part_a, options, &cache);
    ASSERT_NE(kept_a.get(), nullptr);
    EXPECT_EQ(onlyMesh(kept_a), mesh_a) << "the recently used body must survive the eviction";

    const auto evicted_b = tessellateToAssembly(*part_b, options, &cache);
    ASSERT_NE(evicted_b.get(), nullptr);
    EXPECT_NE(onlyMesh(evicted_b), mesh_b) << "the evicted body is recomputed on its next projection";
    EXPECT_EQ(cache.size(), 2u);

    cache.setCapacity(1u);
    EXPECT_EQ(cache.size(), 1u) << "lowering capacity evicts least-recently-used entries immediately";
    const auto kept_b = tessellateToAssembly(*part_b, options, &cache);
    ASSERT_NE(kept_b.get(), nullptr);
    EXPECT_EQ(onlyMesh(kept_b), onlyMesh(evicted_b)) << "the most recently stored body stays cached";
    const auto evicted_a = tessellateToAssembly(*part_a, options, &cache);
    ASSERT_NE(evicted_a.get(), nullptr);
    EXPECT_NE(onlyMesh(evicted_a), mesh_a);

    cache.setCapacity(0u);
    EXPECT_EQ(cache.size(), 0u);
    const auto uncached = tessellateToAssembly(*part_c, options, &cache);
    ASSERT_NE(uncached.get(), nullptr);
    EXPECT_EQ(cache.size(), 0u) << "a zero-capacity cache stores nothing";
    EXPECT_NE(onlyMesh(uncached), mesh_c) << "dropping cached entries changes no projection answer";
}

TEST(BrepSourceTest, MakeBodyIndexesShapeAndAssignsUniqueIds)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody(BodyId(7u));
    ASSERT_NE(body.get(), nullptr);
    EXPECT_EQ(body->id(), BodyId(7u));
    EXPECT_EQ(body->name().as_std_str(), std::string("box"));
    ASSERT_NE(body->shape(), nullptr);
    EXPECT_TRUE(body->shape()->isValid());

    const Topology& topology = body->topology();
    EXPECT_EQ(topology.elementCount(ElementKind::Vertex), 8u);
    EXPECT_EQ(topology.elementCount(ElementKind::Edge), 12u);
    EXPECT_EQ(topology.elementCount(ElementKind::Face), 6u);
    EXPECT_EQ(topology.elementCount(ElementKind::Shell), 1u);

    std::set<ElementId::Value> ids;
    for (const ElementKind kind : vn::brep::kElementKinds) {
        for (const ElementId id : topology.elements(kind)) {
            EXPECT_TRUE(id.isValid());
            EXPECT_TRUE(ids.insert(id.value()).second) << "element ids must be unique across all element tables";
        }
    }
    EXPECT_EQ(ids.size(), 27u);

    for (const ElementKind kind : vn::brep::kElementKinds) {
        for (std::uint32_t ordinal = 0u; ordinal < topology.elementCount(kind); ++ordinal) {
            EXPECT_EQ(topology.ordinalOf(kind, topology.element(kind, ordinal)), ordinal);
        }
    }
    EXPECT_FALSE(topology.ordinalOf(ElementKind::Face, ElementId(9999u)).has_value());
    EXPECT_EQ(makeBody(BodyId{}, body->shape() == nullptr ? nullptr : vn::sptr<const vn::models::BrepShape>{}), nullptr);
}

TEST(BrepSourceTest, BoxTopologyExposesCompleteBoundaryIncidence)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody(BodyId(11u));
    ASSERT_NE(body.get(), nullptr);
    const Topology& topology = body->topology();
    expectConsistentIncidence(topology);

    EXPECT_EQ(topology.elementCount(ElementKind::Vertex), 8u);
    EXPECT_EQ(topology.elementCount(ElementKind::Edge), 12u);
    EXPECT_EQ(topology.elementCount(ElementKind::Face), 6u);
    EXPECT_EQ(topology.elementCount(ElementKind::Shell), 1u);

    for (const ElementId edge_id : topology.elements(ElementKind::Edge)) {
        const std::optional<EdgeEndpoints> endpoints = topology.edgeEndpoints(edge_id);
        ASSERT_TRUE(endpoints.has_value());
        EXPECT_TRUE(endpoints->start.isValid());
        EXPECT_TRUE(endpoints->end.isValid());
        EXPECT_NE(endpoints->start, endpoints->end) << "box edges are open segments";
        EXPECT_EQ(topology.edgeFaces(edge_id).size(), 2u) << "a closed box edge is shared by two faces";
        ASSERT_EQ(topology.vertexEdges(endpoints->start).size(), 3u);
        EXPECT_EQ(topology.faceShells(*topology.edgeFaces(edge_id).begin()).size(), 1u);
    }

    for (const ElementId vertex_id : topology.elements(ElementKind::Vertex)) {
        EXPECT_EQ(topology.vertexEdges(vertex_id).size(), 3u);
    }

    const auto shell_id = topology.element(ElementKind::Shell, 0u);
    const std::span<const ShellFace> shell_faces = topology.facesOfShell(shell_id);
    ASSERT_EQ(shell_faces.size(), 6u);
    std::size_t forward_faces  = 0u;
    std::size_t reversed_faces = 0u;
    for (const ShellFace& use : shell_faces) {
        EXPECT_EQ(topology.faceShells(use.face).size(), 1u);
        const std::span<const Wire> wires = topology.wiresOfFace(use.face);
        ASSERT_EQ(wires.size(), 1u);
        EXPECT_TRUE(wires.front().outer);
        EXPECT_EQ(topology.coedgesOfWire(wires.front()).size(), 4u);
        if (use.orientation == Orientation::Forward) {
            ++forward_faces;
        }
        else {
            ++reversed_faces;
        }
    }
    EXPECT_GT(forward_faces, 0u);
    EXPECT_GT(reversed_faces, 0u);
    EXPECT_EQ(forward_faces + reversed_faces, 6u);
}

TEST(BrepSourceTest, CurvedPrimitiveTopologiesMaintainBoundaryLoopsAndAdjacency)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto build = [](const vn::models::Primitive& primitive, BodyId id) {
        const vn::sptr<vn::models::BrepShape> shape = makeBrep(primitive);
        if (shape == nullptr) {
            return vn::sptr<const Body>{};
        }
        return makeBody(id, shape);
    };

    const vn::sptr<const Body> sphere = build(vn::models::Sphere(2.0f), BodyId(1u));
    const vn::sptr<const Body> cylinder = build(vn::models::Cylinder(1.0f, 4.0f), BodyId(2u));
    const vn::sptr<const Body> cone = build(vn::models::Cone(1.0f, 4.0f), BodyId(3u));
    const vn::sptr<const Body> ellipsoid = build(vn::models::Ellipsoid(1.0f, 2.0f, 3.0f), BodyId(4u));
    ASSERT_NE(sphere.get(), nullptr);
    ASSERT_NE(cylinder.get(), nullptr);
    ASSERT_NE(cone.get(), nullptr);
    ASSERT_NE(ellipsoid.get(), nullptr);

    for (const vn::sptr<const Body>& body : { sphere, cylinder, cone, ellipsoid }) {
        const Topology& topology = body->topology();
        expectConsistentIncidence(topology);
        EXPECT_GT(topology.elementCount(ElementKind::Face), 0u);
        EXPECT_GT(topology.elementCount(ElementKind::Edge), 0u);
        EXPECT_GT(topology.elementCount(ElementKind::Vertex), 0u);
        EXPECT_EQ(topology.elementCount(ElementKind::Shell), 1u);
        for (const ElementId vertex_id : topology.elements(ElementKind::Vertex)) {
            EXPECT_FALSE(topology.vertexEdges(vertex_id).empty());
        }
        for (const ElementId edge_id : topology.elements(ElementKind::Edge)) {
            const std::optional<EdgeEndpoints> endpoints = topology.edgeEndpoints(edge_id);
            ASSERT_TRUE(endpoints.has_value());
            EXPECT_TRUE(endpoints->start.isValid());
            EXPECT_TRUE(endpoints->end.isValid());
            EXPECT_FALSE(topology.edgeFaces(edge_id).empty());
        }
        const ElementId shell_id = topology.element(ElementKind::Shell, 0u);
        EXPECT_EQ(topology.facesOfShell(shell_id).size(), topology.elementCount(ElementKind::Face));
    }
}

TEST(BrepSourceTest, TopologyIncidenceQueriesRejectUnknownElements)
{
    const Topology empty;
    EXPECT_TRUE(empty.edgeEndpoints().empty());
    EXPECT_FALSE(empty.edgeEndpoints(ElementId(1u)).has_value());
    EXPECT_TRUE(empty.wiresOfFace(ElementId(1u)).empty());
    EXPECT_TRUE(empty.coedgesOfWire(Wire{}).empty());
    EXPECT_TRUE(empty.facesOfShell(ElementId(1u)).empty());
    EXPECT_TRUE(empty.vertexEdges(ElementId(1u)).empty());
    EXPECT_TRUE(empty.edgeFaces(ElementId(1u)).empty());
    EXPECT_TRUE(empty.faceShells(ElementId(1u)).empty());

    if (!hasBackend()) {
        GTEST_SKIP() << "a solid is needed for non-empty unknown-id queries";
    }
    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);
    const Topology& topology = body->topology();
    const ElementId unknown(999999u);
    EXPECT_FALSE(topology.edgeEndpoints(unknown).has_value());
    EXPECT_TRUE(topology.wiresOfFace(unknown).empty());
    EXPECT_TRUE(topology.facesOfShell(unknown).empty());
    EXPECT_TRUE(topology.vertexEdges(unknown).empty());
    EXPECT_TRUE(topology.edgeFaces(unknown).empty());
    EXPECT_TRUE(topology.faceShells(unknown).empty());
}

TEST(BrepSourceTest, DeleteFaceKeepsSurvivingIdentityAndReportsMap)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody(BodyId(3u));
    ASSERT_NE(body.get(), nullptr);
    const ElementId removed_face = body->topology().element(ElementKind::Face, 0u);
    const ElementId kept_face    = body->topology().element(ElementKind::Face, 1u);

    const EditResult result = deleteFaces(*body, std::span<const ElementId>(&removed_face, 1u));
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    ASSERT_TRUE(result.changed);
    ASSERT_NE(result.body.get(), nullptr);
    EXPECT_EQ(result.body->id(), body->id()) << "a revision keeps the stable body id";
    ASSERT_NE(result.body->shape(), nullptr);
    EXPECT_EQ(result.body->shape()->revision(), body->shape()->revision() + 1u);
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u)
      << "the input revision must not be mutated";

    EXPECT_EQ(result.body->topology().elementCount(ElementKind::Face), 5u);
    EXPECT_FALSE(result.body->topology().ordinalOf(ElementKind::Face, removed_face).has_value());
    EXPECT_TRUE(result.body->topology().ordinalOf(ElementKind::Face, kept_face).has_value());
    EXPECT_GT(result.body->topology().elementCount(ElementKind::Vertex), 0u);
    EXPECT_GT(result.body->topology().elementCount(ElementKind::Shell), 0u);
    EXPECT_EQ(result.elements.mapped(removed_face), std::nullopt);
    EXPECT_TRUE(result.elements.wasDeleted(removed_face));
    EXPECT_EQ(result.elements.mapped(kept_face), kept_face);
    EXPECT_FALSE(result.elements.created().empty())
      << "the reshaped shell gets a fresh id when backend identity is unproven";
    for (const ElementId created : result.elements.created()) {
        bool present = false;
        for (const ElementKind kind : vn::brep::kElementKinds) {
            present = present || result.body->topology().ordinalOf(kind, created).has_value();
        }
        EXPECT_TRUE(present);
    }
    EXPECT_TRUE(result.elements.deleted().size() >= 1u);

    for (const ElementKind kind : vn::brep::kElementKinds) {
        for (const ElementId old_id : body->topology().elements(kind)) {
            if (kind == ElementKind::Face && old_id != removed_face) {
                EXPECT_EQ(result.elements.mapped(old_id), old_id);
            }
            const std::optional<ElementId> mapped = result.elements.mapped(old_id);
            if (mapped.has_value()) {
                EXPECT_EQ(*mapped, old_id);
                EXPECT_TRUE(result.body->topology().ordinalOf(kind, *mapped).has_value());
            }
            else {
                EXPECT_TRUE(result.elements.wasDeleted(old_id));
            }
        }
    }
}

TEST(BrepSourceTest, DeleteFaceRebuildsBoundaryIncidenceAndPreservesIdentity)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody(BodyId(4u));
    ASSERT_NE(body.get(), nullptr);
    const Topology& before = body->topology();
    const ElementId removed_face = before.element(ElementKind::Face, 0u);
    const std::size_t removed_wires_before = 1u;

    const EditResult edited = deleteFaces(*body, std::span<const ElementId>(&removed_face, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    ASSERT_TRUE(edited.changed);
    ASSERT_NE(edited.body.get(), nullptr);
    const Topology& after = edited.body->topology();
    expectConsistentIncidence(after);

    EXPECT_EQ(after.elementCount(ElementKind::Face), 5u);
    EXPECT_EQ(after.elementCount(ElementKind::Shell), 1u);
    EXPECT_FALSE(after.ordinalOf(ElementKind::Face, removed_face).has_value());
    EXPECT_EQ(before.elementCount(ElementKind::Face), 6u);
    EXPECT_EQ(before.wiresOfFace(removed_face).size(), removed_wires_before);
    EXPECT_EQ(after.facesOfShell(after.element(ElementKind::Shell, 0u)).size(), 5u);
    std::size_t one_face_edges = 0u;
    for (const ElementId face_id : after.elements(ElementKind::Face)) {
        EXPECT_TRUE(after.wiresOfFace(face_id).size() >= 1u);
        EXPECT_EQ(after.faceShells(face_id).size(), 1u);
    }
    for (const ElementId edge_id : after.elements(ElementKind::Edge)) {
        if (after.edgeFaces(edge_id).size() == 1u) {
            ++one_face_edges;
        }
    }
    EXPECT_EQ(one_face_edges, 4u) << "deleting one box face leaves four boundary edges with one adjacent face";
    for (const ElementId edge_id : after.elements(ElementKind::Edge)) {
        const std::optional<EdgeEndpoints> endpoints = after.edgeEndpoints(edge_id);
        ASSERT_TRUE(endpoints.has_value());
        EXPECT_TRUE(endpoints->start.isValid());
        EXPECT_TRUE(endpoints->end.isValid());
    }

    for (const ElementKind kind : vn::brep::kElementKinds) {
        for (const ElementId old_id : before.elements(kind)) {
            const std::optional<ElementId> mapped = edited.elements.mapped(old_id);
            if (mapped.has_value()) {
                EXPECT_EQ(*mapped, old_id);
                EXPECT_TRUE(after.ordinalOf(kind, *mapped).has_value());
            }
            else {
                EXPECT_TRUE(edited.elements.wasDeleted(old_id));
                EXPECT_FALSE(after.ordinalOf(kind, old_id).has_value());
            }
        }
    }
    for (const ElementId created : edited.elements.created()) {
        bool present = false;
        for (const ElementKind kind : vn::brep::kElementKinds) {
            present = present || after.ordinalOf(kind, created).has_value();
        }
        EXPECT_TRUE(present);
    }
}

TEST(BrepSourceTest, DeleteRefusesStaleUnknownAndAllFacesWithoutMutation)
{
    const auto body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const EditResult empty = deleteFaces(*body, {});
    EXPECT_FALSE(empty.ok);
    EXPECT_FALSE(empty.changed);
    EXPECT_FALSE(empty.reason.empty());
    EXPECT_EQ(empty.body, nullptr);

    const ElementId unknown(99999u);
    const EditResult stale = deleteFaces(*body, std::span<const ElementId>(&unknown, 1u));
    EXPECT_FALSE(stale.ok);
    EXPECT_FALSE(stale.changed);
    EXPECT_EQ(stale.body, nullptr);

    std::vector<ElementId> all_faces;
    for (const ElementId id : body->topology().elements(ElementKind::Face)) {
        all_faces.push_back(id);
    }
    const EditResult all = deleteFaces(*body, all_faces);
    EXPECT_FALSE(all.ok);
    EXPECT_FALSE(all.changed);
    EXPECT_EQ(all.body, nullptr);
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u);
}

TEST(BrepSourceTest, AssemblyResolvesStableDefinitionIdsAndSortsById)
{
    const auto body = boxBody(BodyId(5u));
    if (body == nullptr) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }
    const auto part_b = vn::make_shared<Part>(PartId(9u), vn::String::fromUtf8("b"),
                                              std::vector<vn::sptr<const Body>>{ body });
    const auto part_a = vn::make_shared<Part>(PartId(2u), vn::String::fromUtf8("a"),
                                              std::vector<vn::sptr<const Body>>{ body });
    const auto def_b = vn::make_shared<AssemblyDefinition>(AssemblyId(8u), vn::String::fromUtf8("def_b"), std::vector<Occurrence>{});
    const auto def_a = vn::make_shared<AssemblyDefinition>(AssemblyId(1u), vn::String::fromUtf8("def_a"), std::vector<Occurrence>{});
    std::vector<vn::sptr<const Part>> parts{ part_b, part_a };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ def_b, def_a };
    const Assembly assembly(AssemblyId(1u), std::move(definitions), std::move(parts));

    ASSERT_EQ(assembly.definitions().size(), 2u);
    EXPECT_EQ(assembly.definitions()[0]->id(), AssemblyId(1u));
    EXPECT_EQ(assembly.definitions()[1]->id(), AssemblyId(8u));
    ASSERT_EQ(assembly.parts().size(), 2u);
    EXPECT_EQ(assembly.parts()[0]->id(), PartId(2u));
    EXPECT_EQ(assembly.parts()[1]->id(), PartId(9u));
    EXPECT_EQ(assembly.definition(AssemblyId(8u)), def_b.get());
    EXPECT_EQ(assembly.definition(AssemblyId(99u)), nullptr);
    EXPECT_EQ(assembly.part(PartId(2u)), part_a.get());
    EXPECT_EQ(assembly.part(PartId(99u)), nullptr);
    EXPECT_EQ(assembly.definitionIndex(AssemblyId(8u)), 1u);
    EXPECT_EQ(assembly.partIndex(PartId(2u)), 0u);
    EXPECT_EQ(assembly.part(PartId(2u))->body(BodyId(5u)), body.get());
    EXPECT_EQ(assembly.part(PartId(2u))->body(BodyId(6u)), nullptr);
}

TEST(BrepSourceTest, TessellateAssemblySharesPartEntriesAndPairsMaps)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    const auto assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);

    vn::brep::TessellationOptions options;
    options.edges = true;
    const auto result = tessellateToAssembly(*assembly, options);
    ASSERT_NE(result.get(), nullptr);
    ASSERT_NE(result->model.get(), nullptr);
    ASSERT_NE(result->topology.get(), nullptr);

    const vn::models::Model& model = *result->model;
    const vn::brep::AssemblyTopology& topology = *result->topology;
    ASSERT_EQ(model.nodes().size(), 3u);
    EXPECT_EQ(model.root(), 0u);
    EXPECT_TRUE(model.nodes()[0].meshes.empty());
    EXPECT_EQ(model.nodes()[0].children, (std::vector<std::uint32_t>{ 1u, 2u }));
    EXPECT_EQ(model.nodes()[1].meshes, model.nodes()[2].meshes)
      << "two occurrence paths of one part definition share their chunk entries";
    EXPECT_FALSE(model.nodes()[1].meshes.empty());
    EXPECT_DOUBLE_EQ(model.nodes()[2].transform.element(0, 3), 10.0);

    ASSERT_EQ(topology.nodeRecords().size(), 3u);
    EXPECT_TRUE(topology.nodeRecords()[0].path.empty());
    EXPECT_FALSE(topology.nodeRecords()[0].part.isValid());
    EXPECT_EQ(topology.nodeRecords()[1].path, OccurrencePath({ OccurrenceId(1u) }));
    EXPECT_EQ(topology.nodeRecords()[1].part, PartId(1u));
    EXPECT_EQ(topology.nodeRecords()[2].path, OccurrencePath({ OccurrenceId(2u) }));
    EXPECT_EQ(topology.nodeRecords()[2].part, PartId(1u));
    EXPECT_EQ(topology.nodeIndex(OccurrencePath({ OccurrenceId(1u) })), 1u);
    EXPECT_EQ(topology.nodeIndex(OccurrencePath({ OccurrenceId(2u) })), 2u);
    EXPECT_FALSE(topology.nodeIndex(OccurrencePath({ OccurrenceId(9u) })).has_value());

    ASSERT_EQ(topology.bodies().size(), 1u);
    EXPECT_EQ(topology.bodies()[0].part, PartId(1u));
    EXPECT_EQ(topology.bodies()[0].body, BodyId(1u));
    EXPECT_EQ(topology.bodies()[0].topology_map->faceCount(), 6u);
    EXPECT_EQ(topology.bodies()[0].topology_map->edgeCount(), 12u);
    EXPECT_EQ(topology.body(PartId(1u), BodyId(1u)), &topology.bodies()[0]);
    EXPECT_EQ(topology.body(PartId(9u), BodyId(1u)), nullptr);
    EXPECT_TRUE(topology.matchesModel(model));

    for (const std::uint32_t entry : model.nodes()[1].meshes) {
        const vn::brep::AssemblyBodyRecord* record = topology.bodyForNodeEntry(1u, entry);
        ASSERT_NE(record, nullptr);
        EXPECT_EQ(record, topology.bodyForNodeEntry(2u, entry));
    }
    EXPECT_EQ(topology.bodyForNodeEntry(0u, 0u), nullptr);

    EXPECT_EQ(model.meshes().size(), topology.bodies()[0].entries.size());
    for (std::uint32_t face = 0u; face < topology.bodies()[0].topology_map->faceCount(); ++face) {
        ASSERT_TRUE(topology.bodies()[0].topology_map->face(face).span.has_value());
    }
}

TEST(BrepSourceTest, TessellateAssemblyExpandsSharedSubassemblyDefinitionsWithUniquePaths)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);
    const auto part = oneBodyPart(body);

    std::vector<Occurrence> sub_occurrences(1u);
    sub_occurrences[0].id     = OccurrenceId(4u);
    sub_occurrences[0].name   = vn::String::fromUtf8("component");
    sub_occurrences[0].target = part->id();
    const auto sub = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String::fromUtf8("sub"), std::move(sub_occurrences));

    std::vector<Occurrence> root_occurrences(2u);
    root_occurrences[0].id       = OccurrenceId(1u);
    root_occurrences[0].name     = vn::String::fromUtf8("left");
    root_occurrences[0].target   = sub->id();
    root_occurrences[1].id       = OccurrenceId(2u);
    root_occurrences[1].name     = vn::String::fromUtf8("right");
    root_occurrences[1].target   = sub->id();
    root_occurrences[1].transform.element(0, 3) = 10.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::move(root_occurrences));

    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ sub, root };
    auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    vn::brep::TessellationOptions options;
    options.edges = true;
    const auto result = tessellateToAssembly(*assembly, options);
    ASSERT_NE(result.get(), nullptr);
    const vn::models::Model& model = *result->model;
    const vn::brep::AssemblyTopology& topology = *result->topology;

    ASSERT_EQ(model.nodes().size(), 5u);
    ASSERT_EQ(topology.nodeRecords().size(), 5u);
    const OccurrencePath left_sub{ std::vector<OccurrenceId>{ OccurrenceId(1u) } };
    const OccurrencePath left_part{ std::vector<OccurrenceId>{ OccurrenceId(1u), OccurrenceId(4u) } };
    const OccurrencePath right_sub{ std::vector<OccurrenceId>{ OccurrenceId(2u) } };
    const OccurrencePath right_part{ std::vector<OccurrenceId>{ OccurrenceId(2u), OccurrenceId(4u) } };
    EXPECT_EQ(topology.nodeIndex(left_sub), 1u);
    EXPECT_EQ(topology.nodeIndex(left_part), 2u);
    EXPECT_EQ(topology.nodeIndex(right_sub), 3u);
    EXPECT_EQ(topology.nodeIndex(right_part), 4u);
    EXPECT_EQ(topology.nodeRecords()[2].part, PartId(1u));
    EXPECT_EQ(topology.nodeRecords()[4].part, PartId(1u));
    EXPECT_EQ(model.nodes()[2].meshes, model.nodes()[4].meshes)
      << "both placements traverse the same shared part definition";
    EXPECT_DOUBLE_EQ(model.nodes()[3].transform.element(0, 3), 10.0);
    ASSERT_EQ(topology.bodies().size(), 1u);
    EXPECT_TRUE(topology.matchesModel(model));
}

TEST(BrepSourceTest, TessellatedAssemblyMatchesOnlyItsSourceAndNodePathsAreUnique)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }
    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);
    const auto assembly = singleBodyAssembly(body, PartId(1u));
    ASSERT_NE(assembly.get(), nullptr);
    vn::brep::TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    EXPECT_TRUE(display->matches(*assembly));
    EXPECT_TRUE(display->topology->matchesAssembly(*assembly));
    EXPECT_TRUE(display->topology->matchesModel(*display->model));

    const auto part = oneBodyPart(body);
    Occurrence occurrence;
    occurrence.id     = OccurrenceId(7u);
    occurrence.name   = vn::String::fromUtf8("instance");
    occurrence.target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::vector<Occurrence>{ occurrence });
    const auto other_structure = vn::make_shared<Assembly>(
      root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_FALSE(display->matches(*other_structure));
    EXPECT_FALSE(display->topology->matchesAssembly(*other_structure));

    // The topology sidecar carries structure and ids, not names or transforms; the full pairing check must still
    // reject a projection of a differently placed revision with the same ids and paths.
    occurrence.id        = OccurrenceId(1u);
    occurrence.name      = vn::String::fromUtf8("renamed");
    occurrence.transform.element(0, 3) = 5.0;
    const auto renamed_root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::vector<Occurrence>{ occurrence });
    const auto renamed = vn::make_shared<Assembly>(
      renamed_root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ renamed_root },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_TRUE(display->topology->matchesAssembly(*renamed));
    EXPECT_FALSE(display->matches(*renamed));

    std::vector<vn::brep::AssemblyNodeRecord> nodes(display->topology->nodeRecords().begin(),
                                                    display->topology->nodeRecords().end());
    ASSERT_GE(nodes.size(), 2u);
    nodes[1].path = OccurrencePath{};
    std::vector<vn::brep::AssemblyBodyRecord> bodies(display->topology->bodies().begin(),
                                                     display->topology->bodies().end());
    const vn::brep::AssemblyTopology duplicate_paths(std::move(bodies), std::move(nodes));
    EXPECT_FALSE(duplicate_paths.matchesModel(*display->model))
      << "duplicate node paths cannot resolve one path to one model node";
}

TEST(BrepSourceTest, TessellateAssemblyRejectsMalformedGraphs)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);

    const Assembly empty;
    EXPECT_EQ(tessellateToAssembly(empty), nullptr);

    const auto part = oneBodyPart(body);
    const auto no_root = vn::make_shared<Assembly>(
      AssemblyId(2u), std::vector<vn::sptr<const AssemblyDefinition>>{}, std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*no_root), nullptr);

    // A default-constructed target holds an invalid PartId and is refused; an occurrence can never set both kinds.
    Occurrence invalid_target;
    invalid_target.id = OccurrenceId(1u);
    const auto invalid_def = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(), std::vector<Occurrence>{ invalid_target });
    const auto invalid_assembly = vn::make_shared<Assembly>(
      invalid_def->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ invalid_def },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*invalid_assembly), nullptr);

    // A missing referenced part is refused.
    Occurrence missing_part;
    missing_part.id     = OccurrenceId(1u);
    missing_part.target = PartId(99u);
    const auto missing_def = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(), std::vector<Occurrence>{ missing_part });
    const auto missing_assembly = vn::make_shared<Assembly>(
      missing_def->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ missing_def },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*missing_assembly), nullptr);

    // A cycle in the product definition graph is refused.
    std::vector<Occurrence> a_occurrences(1u);
    a_occurrences[0].id     = OccurrenceId(1u);
    a_occurrences[0].target = AssemblyId(2u);
    std::vector<Occurrence> b_occurrences(1u);
    b_occurrences[0].id     = OccurrenceId(1u);
    b_occurrences[0].target = AssemblyId(1u);
    const auto cycle_a = vn::make_shared<AssemblyDefinition>(AssemblyId(1u), vn::String(), std::move(a_occurrences));
    const auto cycle_b = vn::make_shared<AssemblyDefinition>(AssemblyId(2u), vn::String(), std::move(b_occurrences));
    const auto cyclic = vn::make_shared<Assembly>(
      AssemblyId(1u), std::vector<vn::sptr<const AssemblyDefinition>>{ cycle_a, cycle_b },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*cyclic), nullptr);
}

TEST(BrepSourceTest, AssemblyEditReplacesMultipleBodiesInOneSnapshot)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto first  = boxBody(BodyId(1u));
    const auto second = boxBody(BodyId(2u));
    const auto other  = boxBody(BodyId(1u));
    ASSERT_NE(first.get(), nullptr);
    ASSERT_NE(second.get(), nullptr);
    ASSERT_NE(other.get(), nullptr);

    const auto two_body_part = vn::make_shared<Part>(
      PartId(1u), vn::String::fromUtf8("two"), std::vector<vn::sptr<const Body>>{ first, second });
    const auto other_part = vn::make_shared<Part>(
      PartId(2u), vn::String::fromUtf8("other"), std::vector<vn::sptr<const Body>>{ other });

    std::vector<Occurrence> root_occurrences(2u);
    root_occurrences[0].id     = OccurrenceId(1u);
    root_occurrences[0].target = PartId(1u);
    root_occurrences[1].id     = OccurrenceId(2u);
    root_occurrences[1].target = PartId(2u);
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::move(root_occurrences));
    const Assembly base(root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
                        std::vector<vn::sptr<const Part>>{ two_body_part, other_part });

    const ElementId first_face  = first->topology().element(ElementKind::Face, 0u);
    const ElementId second_face = second->topology().element(ElementKind::Face, 0u);
    const EditResult first_edit  = deleteFaces(*first, std::span<const ElementId>(&first_face, 1u));
    const EditResult second_edit = deleteFaces(*second, std::span<const ElementId>(&second_face, 1u));
    ASSERT_TRUE(first_edit.ok) << first_edit.reason.as_std_str();
    ASSERT_TRUE(second_edit.ok) << second_edit.reason.as_std_str();

    AssemblyEdit edit(base);
    edit.replaceBody(PartId(1u), BodyId(1u), first_edit.body);
    edit.replaceBody(PartId(1u), BodyId(2u), second_edit.body);
    const AssemblyEdit::CommitResult committed = edit.commit();
    ASSERT_TRUE(committed.ok) << committed.reason.as_std_str();
    ASSERT_TRUE(committed.changed);
    ASSERT_NE(committed.assembly.get(), nullptr);
    EXPECT_TRUE(committed.reason.empty());

    const auto edited_part = committed.assembly->part(PartId(1u));
    ASSERT_NE(edited_part, nullptr);
    EXPECT_NE(edited_part, two_body_part.get());
    EXPECT_EQ(edited_part->name().as_std_str(), std::string("two"));
    EXPECT_EQ(edited_part->body(BodyId(1u)), first_edit.body.get());
    EXPECT_EQ(edited_part->body(BodyId(2u)), second_edit.body.get());
    EXPECT_EQ(edited_part->body(BodyId(1u))->topology().elementCount(ElementKind::Face), 5u);
    EXPECT_EQ(edited_part->body(BodyId(2u))->topology().elementCount(ElementKind::Face), 5u);

    EXPECT_EQ(committed.assembly->part(PartId(2u)), other_part.get());
    EXPECT_EQ(committed.assembly->definition(AssemblyId(1u)), root.get());
    EXPECT_EQ(base.part(PartId(1u)), two_body_part.get());
    EXPECT_EQ(base.part(PartId(1u))->body(BodyId(1u)), first.get())
      << "the input snapshot must not be mutated";
}

TEST(BrepSourceTest, AssemblyEditStagesPartAndDefinitionStructureChanges)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody(BodyId(1u));
    ASSERT_NE(body.get(), nullptr);
    const auto part_one = oneBodyPart(body, PartId(1u));

    std::vector<Occurrence> root_occurrences(1u);
    root_occurrences[0].id     = OccurrenceId(1u);
    root_occurrences[0].name   = vn::String::fromUtf8("one");
    root_occurrences[0].target = part_one->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::move(root_occurrences));
    const Assembly base(root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
                        std::vector<vn::sptr<const Part>>{ part_one });

    const auto renamed_part = vn::make_shared<Part>(
      PartId(1u), vn::String::fromUtf8("renamed"), std::vector<vn::sptr<const Body>>{ body });
    const auto body_two = boxBody(BodyId(3u));
    ASSERT_NE(body_two.get(), nullptr);
    const auto part_two = vn::make_shared<Part>(
      PartId(2u), vn::String::fromUtf8("two"), std::vector<vn::sptr<const Body>>{ body_two });

    std::vector<Occurrence> expanded_occurrences(2u);
    expanded_occurrences[0].id     = OccurrenceId(1u);
    expanded_occurrences[0].name   = vn::String::fromUtf8("one");
    expanded_occurrences[0].target = PartId(1u);
    expanded_occurrences[1].id     = OccurrenceId(2u);
    expanded_occurrences[1].name   = vn::String::fromUtf8("two");
    expanded_occurrences[1].target = PartId(2u);
    const auto expanded_root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("expanded"), std::move(expanded_occurrences));

    AssemblyEdit first(base);
    first.setPart(renamed_part);
    first.setPart(part_two);
    first.setDefinition(expanded_root);
    const AssemblyEdit::CommitResult first_commit = first.commit();
    ASSERT_TRUE(first_commit.ok) << first_commit.reason.as_std_str();
    ASSERT_NE(first_commit.assembly.get(), nullptr);
    const auto staged = first_commit.assembly;

    ASSERT_EQ(staged->parts().size(), 2u);
    EXPECT_EQ(staged->part(PartId(1u)), renamed_part.get());
    EXPECT_EQ(staged->part(PartId(1u))->body(BodyId(1u)), body.get())
      << "a whole-part replacement still shares untouched bodies";
    EXPECT_EQ(staged->part(PartId(2u)), part_two.get());
    EXPECT_EQ(staged->definition(AssemblyId(1u)), expanded_root.get());
    EXPECT_EQ(staged->root(), AssemblyId(1u));
    EXPECT_EQ(base.parts().size(), 1u);
    EXPECT_EQ(base.definition(AssemblyId(1u)), root.get());

    std::vector<Occurrence> sub_occurrences(1u);
    sub_occurrences[0].id     = OccurrenceId(1u);
    sub_occurrences[0].name   = vn::String::fromUtf8("only");
    sub_occurrences[0].target = part_two->id();
    const auto sub = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String::fromUtf8("sub"), std::move(sub_occurrences));

    AssemblyEdit second(*staged);
    second.setDefinition(sub);
    second.setRoot(sub->id());
    second.removeDefinition(AssemblyId(1u));
    second.removePart(PartId(1u));
    const AssemblyEdit::CommitResult second_commit = second.commit();
    ASSERT_TRUE(second_commit.ok) << second_commit.reason.as_std_str();
    ASSERT_NE(second_commit.assembly.get(), nullptr);
    const auto final = second_commit.assembly;

    EXPECT_EQ(final->root(), AssemblyId(2u));
    ASSERT_EQ(final->definitions().size(), 1u);
    EXPECT_EQ(final->definitions()[0].get(), sub.get());
    ASSERT_EQ(final->parts().size(), 1u);
    EXPECT_EQ(final->parts()[0].get(), part_two.get())
      << "an untouched part stays shared across transactions";
    EXPECT_EQ(staged->root(), AssemblyId(1u));
    EXPECT_EQ(staged->parts().size(), 2u);

    const auto projected = tessellateToAssembly(*final);
    ASSERT_NE(projected.get(), nullptr);
    EXPECT_TRUE(projected->topology->matchesModel(*projected->model));
}

TEST(BrepSourceTest, AssemblyEditRefusesInvalidStagedSnapshotsWithoutMutation)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body     = boxBody();
    const auto assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);

    const AssemblyEdit noop_edit(*assembly);
    const AssemblyEdit::CommitResult noop = noop_edit.commit();
    EXPECT_TRUE(noop.ok);
    EXPECT_FALSE(noop.changed);
    EXPECT_EQ(noop.assembly, nullptr);
    EXPECT_TRUE(noop.reason.empty());

    const Assembly empty;
    const AssemblyEdit malformed_base(empty);
    const AssemblyEdit::CommitResult malformed = malformed_base.commit();
    EXPECT_FALSE(malformed.ok);
    EXPECT_FALSE(malformed.changed);
    EXPECT_EQ(malformed.assembly, nullptr);
    EXPECT_FALSE(malformed.reason.empty());

    const auto wrong_id_body = boxBody(BodyId(9u));
    ASSERT_NE(wrong_id_body.get(), nullptr);

    const auto expect_refusal = [](const AssemblyEdit& edit) {
        const AssemblyEdit::CommitResult result = edit.commit();
        EXPECT_FALSE(result.ok);
        EXPECT_FALSE(result.changed);
        EXPECT_EQ(result.assembly, nullptr);
        EXPECT_FALSE(result.reason.empty());
    };

    {
        AssemblyEdit edit(*assembly);
        edit.replaceBody(PartId(99u), BodyId(1u), wrong_id_body);
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.replaceBody(PartId(1u), BodyId(9u), wrong_id_body);
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.replaceBody(PartId(1u), BodyId(1u), wrong_id_body);
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.replaceBody(PartId(1u), BodyId(1u), {});
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.setPart(nullptr);
        expect_refusal(edit);
    }
    {
        const auto invalid_part = vn::make_shared<Part>(
          PartId{}, vn::String::fromUtf8("invalid"), std::vector<vn::sptr<const Body>>{ body });
        AssemblyEdit edit(*assembly);
        edit.setPart(invalid_part);
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.removePart(PartId(99u));
        expect_refusal(edit);
    }
    {
        const auto extra_part = vn::make_shared<Part>(
          PartId(2u), vn::String::fromUtf8("extra"), std::vector<vn::sptr<const Body>>{ body });
        AssemblyEdit edit(*assembly);
        edit.setPart(extra_part);
        edit.removePart(PartId(1u));
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.removeDefinition(AssemblyId(1u));
        expect_refusal(edit);
    }
    {
        AssemblyEdit edit(*assembly);
        edit.setRoot(AssemblyId(99u));
        expect_refusal(edit);
    }
    {
        std::vector<Occurrence> second_occurrences(1u);
        second_occurrences[0].id     = OccurrenceId(1u);
        second_occurrences[0].target = AssemblyId(3u);
        std::vector<Occurrence> third_occurrences(1u);
        third_occurrences[0].id     = OccurrenceId(1u);
        third_occurrences[0].target = AssemblyId(2u);
        const auto second = vn::make_shared<AssemblyDefinition>(
          AssemblyId(2u), vn::String::fromUtf8("second"), std::move(second_occurrences));
        const auto third = vn::make_shared<AssemblyDefinition>(
          AssemblyId(3u), vn::String::fromUtf8("third"), std::move(third_occurrences));

        AssemblyEdit edit(*assembly);
        edit.setDefinition(second);
        edit.setDefinition(third);
        expect_refusal(edit);
    }

    EXPECT_EQ(assembly->part(PartId(1u))->body(BodyId(1u)), body.get());
    EXPECT_EQ(assembly->definitions().size(), 1u);
    EXPECT_EQ(assembly->parts().size(), 1u);
}

TEST(BrepSourceTest, ElementMapResolvesKeptDeletedAndCreated)
{
    const ElementMap map(
      std::vector<std::pair<ElementId, ElementId>>{ { ElementId(3u), ElementId(4u) }, { ElementId(1u), ElementId(1u) } },
      std::vector<ElementId>{ ElementId(5u), ElementId(2u) },
      std::vector<ElementId>{ ElementId(6u) });

    EXPECT_EQ(map.mapped(ElementId(1u)), ElementId(1u));
    EXPECT_EQ(map.mapped(ElementId(3u)), ElementId(4u));
    EXPECT_EQ(map.mapped(ElementId(2u)), std::nullopt);
    EXPECT_TRUE(map.wasDeleted(ElementId(2u)));
    EXPECT_TRUE(map.wasDeleted(ElementId(5u)));
    EXPECT_FALSE(map.wasDeleted(ElementId(1u)));
    ASSERT_EQ(map.deleted().size(), 2u);
    EXPECT_EQ(map.deleted()[0], ElementId(2u));
    EXPECT_EQ(map.deleted()[1], ElementId(5u));
    ASSERT_EQ(map.kept().size(), 2u);
    EXPECT_EQ(map.kept()[0].first, ElementId(1u));
    EXPECT_EQ(map.created().size(), 1u);
    EXPECT_EQ(map.created()[0], ElementId(6u));
}

TEST(BrepSourceTest, ValidateAssemblyAcceptsAValidSnapshotAndRefusesACycle)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }
    const vn::sptr<const Assembly> valid = twoInstanceAssembly(body);
    ASSERT_NE(valid.get(), nullptr);
    EXPECT_TRUE(validateAssembly(*valid).empty());

    const auto part = oneBodyPart(body);
    Occurrence to_sub;
    to_sub.id     = OccurrenceId(1u);
    to_sub.target = AssemblyId(2u);
    Occurrence to_root;
    to_root.id     = OccurrenceId(2u);
    to_root.target = AssemblyId(1u);
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"root"), std::vector<Occurrence>{ to_sub });
    const auto sub = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(u8"sub"), std::vector<Occurrence>{ to_root });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root, sub };
    const auto cycle = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
    EXPECT_FALSE(validateAssembly(*cycle).empty()) << "a definition cycle is not a valid source snapshot";
}

TEST(BrepSourceTest, ValidateAssemblyRefusesInvalidAndDuplicateElementIds)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a body shape needs the backend";
    }
    vn::models::Box box(2.0f, 4.0f, 6.0f);
    const vn::sptr<vn::models::BrepShape> shape = makeBrep(box);
    ASSERT_NE(shape, nullptr);

    const auto assemblyWithTopology = [&](std::vector<EdgeEndpoints> endpoints,
                                           std::vector<ElementId> edges,
                                           std::vector<ElementId> faces) {
        vn::brep::detail::TopologyData data;
        data.tables[static_cast<std::size_t>(ElementKind::Edge)]  = std::move(edges);
        data.tables[static_cast<std::size_t>(ElementKind::Face)]  = std::move(faces);
        data.edge_endpoints                                       = std::move(endpoints);
        data.face_wire_offsets.assign(data.tables[static_cast<std::size_t>(ElementKind::Face)].size() + 1u, 0u);
        data.shell_face_offsets.push_back(0u);

        vn::sptr<const Body> body = vn::make_shared<Body>(
          BodyId(1u), vn::String::fromUtf8("custom"), shape,
          vn::brep::detail::TopologyAccess::create(std::move(data)));
        const auto part = oneBodyPart(body);
        Occurrence occurrence;
        occurrence.id     = OccurrenceId(1u);
        occurrence.name   = vn::String::fromUtf8("instance");
        occurrence.target = part->id();
        const auto root = vn::make_shared<AssemblyDefinition>(
          AssemblyId(1u), vn::String::fromUtf8("assembly"), std::vector<Occurrence>{ occurrence });
        return vn::make_shared<Assembly>(
          root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
          std::vector<vn::sptr<const Part>>{ part });
    };

    // Dense duplicate across two element kinds: one edge and one face share id 2.
    const auto duplicate =
      assemblyWithTopology(std::vector<EdgeEndpoints>(2u), std::vector<ElementId>{ ElementId(2u), ElementId(3u) },
                           std::vector<ElementId>{ ElementId(2u) });
    EXPECT_FALSE(validateAssembly(*duplicate).empty()) << "duplicate element ids are refused on the dense path";

    // Zero is the unset id and is refused before indexing a marker.
    const auto unset = assemblyWithTopology(std::vector<EdgeEndpoints>(1u), std::vector<ElementId>{ ElementId(0u) },
                                            std::vector<ElementId>{ ElementId(2u) });
    EXPECT_FALSE(validateAssembly(*unset).empty()) << "an unset element id is refused";

#if defined(VN_BREP_TEST_HAS_OCCT)
    // Sparse huge ids force the sorted fallback; distinct ids are accepted and duplicates are still refused.
    constexpr ElementId::Value kFarId = 1ull << 40u;
    const auto sparse = assemblyWithTopology(std::vector<EdgeEndpoints>(2u),
                                             std::vector<ElementId>{ ElementId(kFarId), ElementId(3u) },
                                             std::vector<ElementId>{ ElementId(4u) });
    EXPECT_TRUE(validateAssembly(*sparse).empty()) << "distinct sparse element ids are valid";
    const auto sparse_duplicate =
      assemblyWithTopology(std::vector<EdgeEndpoints>(2u),
                           std::vector<ElementId>{ ElementId(kFarId), ElementId(kFarId) },
                           std::vector<ElementId>{ ElementId(4u) });
    EXPECT_FALSE(validateAssembly(*sparse_duplicate).empty()) << "the sparse fallback still refuses duplicates";
#endif
}

TEST(BrepSourceTest, OffsetFaceMovesAPlanarFaceAndReportsAnElementMap)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }

    const ElementId face_id = body->topology().element(ElementKind::Face, 0u);
    const EditResult noop = offsetFace(*body, face_id, 0.0);
    EXPECT_TRUE(noop.ok);
    EXPECT_FALSE(noop.changed);
    EXPECT_EQ(noop.body, nullptr);

    const std::uint32_t old_revision = body->shape()->revision();
    const EditResult edited = offsetFace(*body, face_id, 1.0);
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    ASSERT_TRUE(edited.changed);
    ASSERT_NE(edited.body, nullptr);
    EXPECT_EQ(edited.body->id(), body->id());
    EXPECT_EQ(edited.body->shape()->revision(), old_revision + 1u);
    EXPECT_EQ(edited.body->topology().elementCount(ElementKind::Face), 6u);
    EXPECT_EQ(edited.body->topology().elementCount(ElementKind::Edge), 12u);
    EXPECT_EQ(edited.body->topology().elementCount(ElementKind::Vertex), 8u);
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u) << "the input body revision must not change";

    std::vector<ElementId> old_ids;
    for (const ElementKind kind : vn::brep::kElementKinds) {
        for (const ElementId id : body->topology().elements(kind)) {
            old_ids.push_back(id);
        }
    }
    for (const ElementId id : old_ids) {
        const std::optional<ElementId> mapped = edited.elements.mapped(id);
        const bool deleted = edited.elements.wasDeleted(id);
        EXPECT_NE(mapped.has_value(), deleted) << "every old element id is either kept or deleted exactly once";
        if (mapped.has_value()) {
            EXPECT_EQ(*mapped, id) << "a proven survivor keeps its stable id";
        }
    }
    EXPECT_FALSE(edited.elements.created().empty()) << "the moved face/adjacent rebuild produces fresh ids";

    const auto extent_sum = [](const Body& revision) {
        const auto mesh = vn::brep::tessellateToMesh(*revision.shape());
        if (mesh == nullptr || mesh->positions().empty()) {
            return 0.0f;
        }
        vn::math::Vec3f low = mesh->positions().front();
        vn::math::Vec3f high = low;
        for (const vn::math::Vec3f& point : mesh->positions()) {
            low.x  = std::min(low.x, point.x);
            low.y  = std::min(low.y, point.y);
            low.z  = std::min(low.z, point.z);
            high.x = std::max(high.x, point.x);
            high.y = std::max(high.y, point.y);
            high.z = std::max(high.z, point.z);
        }
        return (high.x - low.x) + (high.y - low.y) + (high.z - low.z);
    };
    const float original_extents = extent_sum(*body);
    const float edited_extents   = extent_sum(*edited.body);
    EXPECT_NEAR(edited_extents, original_extents + 1.0f, 1.0e-3f) << "the +1 offset grows one axis by one unit";
    EXPECT_GT(edited.body->shape()->revision(), old_revision);

    const vn::sptr<const Body> second = boxBody(BodyId(2u));
    ASSERT_NE(second, nullptr);
    const EditResult recessed = offsetFace(*second, second->topology().element(ElementKind::Face, 0u), -1.0);
    ASSERT_TRUE(recessed.ok) << recessed.reason.as_std_str();
    ASSERT_TRUE(recessed.changed);
    ASSERT_NE(recessed.body, nullptr);
    EXPECT_EQ(recessed.body->topology().elementCount(ElementKind::Face), 6u);
    EXPECT_NEAR(extent_sum(*recessed.body), extent_sum(*second) - 1.0f, 1.0e-3f)
      << "the -1 offset recesses one axis by one unit";
}

TEST(BrepSourceTest, OffsetFaceRefusesUnknownNonPlanarAndInvalidRequests)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }
    const ElementId face_id = body->topology().element(ElementKind::Face, 0u);

    const EditResult unknown = offsetFace(*body, ElementId(999999u), 1.0);
    EXPECT_FALSE(unknown.ok);
    EXPECT_FALSE(unknown.changed);
    EXPECT_EQ(unknown.body, nullptr);
    EXPECT_FALSE(unknown.reason.empty());

    const EditResult infinite = offsetFace(*body, face_id, std::numeric_limits<double>::infinity());
    EXPECT_FALSE(infinite.ok);
    EXPECT_FALSE(infinite.changed);
    EXPECT_EQ(infinite.body, nullptr);

    const EditResult nan = offsetFace(*body, face_id, std::numeric_limits<double>::quiet_NaN());
    EXPECT_FALSE(nan.ok);
    EXPECT_FALSE(nan.changed);

    vn::models::Sphere sphere(2.0f);
    const vn::sptr<vn::models::BrepShape> sphere_shape = makeBrep(sphere);
    ASSERT_NE(sphere_shape, nullptr);
    const vn::sptr<const Body> curved = makeBody(BodyId(3u), sphere_shape);
    ASSERT_NE(curved, nullptr);
    const ElementId curved_face = curved->topology().element(ElementKind::Face, 0u);
    const EditResult non_planar = offsetFace(*curved, curved_face, 1.0);
    EXPECT_FALSE(non_planar.ok);
    EXPECT_FALSE(non_planar.changed);
    EXPECT_EQ(non_planar.body, nullptr);
    EXPECT_NE(non_planar.reason.as_std_str().find("planar"), std::string::npos);
    EXPECT_EQ(curved->topology().elementCount(ElementKind::Face), 1u);
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u);
}

TEST(BrepSourceTest, DeleteFaceStopsOnCancellationWithoutMutation)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }
    const ElementId face_id = body->topology().element(ElementKind::Face, 0u);

    std::stop_source stop_source;
    stop_source.request_stop();
    vn::progress::ProgressIndicator indicator(stop_source.get_token());
    const EditResult cancelled_delete =
      deleteFaces(*body, std::span<const ElementId>(&face_id, 1u), indicator.start());
    EXPECT_FALSE(cancelled_delete.ok);
    EXPECT_FALSE(cancelled_delete.changed);
    EXPECT_EQ(cancelled_delete.body, nullptr);
    EXPECT_FALSE(cancelled_delete.reason.empty());
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u);

    std::stop_source offset_source;
    offset_source.request_stop();
    vn::progress::ProgressIndicator offset_indicator(offset_source.get_token());
    const EditResult cancelled_offset = offsetFace(*body, face_id, 1.0, offset_indicator.start());
    EXPECT_FALSE(cancelled_offset.ok);
    EXPECT_FALSE(cancelled_offset.changed);
    EXPECT_EQ(cancelled_offset.body, nullptr);
    EXPECT_EQ(body->topology().elementCount(ElementKind::Face), 6u);
}

TEST(BrepSourceTest, TessellationReportsProgressAndStopsOnCancellation)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }
    const vn::sptr<const Assembly> assembly = singleBodyAssembly(body, PartId(1u));
    ASSERT_NE(assembly, nullptr);

    vn::progress::ProgressIndicator indicator;
    int                             announcements = 0;
    indicator.setPositionCallback([&announcements] { ++announcements; });
    vn::brep::TessellationOptions options;
    options.edges = true;
    const auto projected = tessellateToAssembly(*assembly, options, nullptr, indicator.start());
    ASSERT_NE(projected, nullptr);
    EXPECT_NEAR(indicator.position(), 1.0, 1e-9);
    EXPECT_GE(announcements, 2) << "projection reports intermediate progress before completion";

    std::stop_source stop_source;
    stop_source.request_stop();
    vn::progress::ProgressIndicator stopped(stop_source.get_token());
    const auto cancelled = tessellateToAssembly(*assembly, options, nullptr, stopped.start());
    EXPECT_EQ(cancelled, nullptr);
}

TEST(BrepSourceTest, TessellationCacheIsSafeAcrossConcurrentProjections)
{
    const vn::sptr<const Body> body = boxBody();
    if (body == nullptr) {
        GTEST_SKIP() << "a box body needs the backend";
    }
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly, nullptr);

    TessellationCache cache(2u);
    vn::brep::TessellationOptions options;
    options.edges = true;

    constexpr int kWorkers = 4;
    std::vector<vn::sptr<vn::brep::TessellatedAssembly>> results(static_cast<std::size_t>(kWorkers));
    std::vector<std::thread> threads;
    threads.reserve(static_cast<std::size_t>(kWorkers));
    for (int worker = 0; worker < kWorkers; ++worker) {
        threads.emplace_back([&, worker] {
            for (int iteration = 0; iteration < 4; ++iteration) {
                results[static_cast<std::size_t>(worker)] =
                  tessellateToAssembly(*assembly, options, &cache);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    for (const auto& result : results) {
        ASSERT_NE(result, nullptr);
        EXPECT_TRUE(result->matches(*assembly));
    }
    EXPECT_LE(cache.size(), cache.capacity());
}
