#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Source.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>

using vn::brep::Assembly;
using vn::brep::Body;
using vn::brep::EditResult;
using vn::brep::ElementMap;
using vn::brep::Node;
using vn::brep::Part;
using vn::brep::Topology;
using vn::brep::ElementId;
using vn::brep::deleteFaces;
using vn::brep::hasBackend;
using vn::brep::makeBrep;
using vn::brep::makeBrepBody;
using vn::brep::tessellateToAssembly;

namespace
{

/// A body built from a box primitive, or null without a backend.
vn::sptr<const Body> boxBody()
{
    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("box"));
    const vn::sptr<vn::models::BrepShape> shape = makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    return makeBrepBody(shape);
}

/// An assembly with one assembly root and two instances of one part definition.
vn::sptr<const Assembly> twoInstanceAssembly(const vn::sptr<const Body>& body)
{
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(vn::String::fromUtf8("part"), std::vector<vn::sptr<const Body>>{ body });

    Node root;
    root.name = vn::String::fromUtf8("assembly");
    root.children = { 1u, 2u };

    Node first;
    first.name = vn::String::fromUtf8("first");
    first.part = 0u;

    Node second;
    second.name = vn::String::fromUtf8("second");
    second.part = 0u;
    second.transform.element(0, 3) = 10.0;

    std::vector<vn::sptr<const Part>> parts{ part };
    return vn::make_shared<Assembly>(0u, std::vector<Node>{ root, first, second }, std::move(parts));
}

} // namespace

TEST(BrepSourceTest, MakeBrepBodyIndexesShapeAndAssignsUniqueIds)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);
    EXPECT_EQ(body->name().as_std_str(), std::string("box"));
    ASSERT_NE(body->shape(), nullptr);
    EXPECT_TRUE(body->shape()->isValid());

    const Topology& topology = body->topology();
    EXPECT_EQ(topology.faceCount(), 6u);
    EXPECT_EQ(topology.edgeCount(), 12u);

    std::set<ElementId::Value> ids;
    for (const ElementId id : topology.faces()) {
        EXPECT_TRUE(id.isValid());
        EXPECT_TRUE(ids.insert(id.value()).second) << "face ids must be unique";
    }
    for (const ElementId id : topology.edges()) {
        EXPECT_TRUE(id.isValid());
        EXPECT_TRUE(ids.insert(id.value()).second) << "edge ids must be unique across both tables";
    }
    EXPECT_EQ(ids.size(), 18u);

    for (std::uint32_t ordinal = 0u; ordinal < topology.faceCount(); ++ordinal) {
        EXPECT_EQ(topology.faceOrdinal(topology.face(ordinal)), ordinal);
    }
    EXPECT_FALSE(topology.faceOrdinal(ElementId(9999u)).has_value());
}

TEST(BrepSourceTest, DeleteFaceKeepsSurvivingIdentityAndReportsMap)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);
    const ElementId removed_face = body->topology().face(0u);
    const ElementId kept_face    = body->topology().face(1u);

    const EditResult result = deleteFaces(*body, std::span<const ElementId>(&removed_face, 1u));
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    ASSERT_TRUE(result.changed);
    ASSERT_NE(result.body.get(), nullptr);
    ASSERT_NE(result.body->shape(), nullptr);
    EXPECT_EQ(result.body->shape()->revision(), body->shape()->revision() + 1u);
    EXPECT_EQ(body->topology().faceCount(), 6u) << "the input revision must not be mutated";

    EXPECT_EQ(result.body->topology().faceCount(), 5u);
    EXPECT_FALSE(result.body->topology().faceOrdinal(removed_face).has_value());
    EXPECT_TRUE(result.body->topology().faceOrdinal(kept_face).has_value());
    EXPECT_EQ(result.elements.mapped(removed_face), std::nullopt);
    EXPECT_TRUE(result.elements.wasDeleted(removed_face));
    EXPECT_EQ(result.elements.mapped(kept_face), kept_face);
    EXPECT_TRUE(result.elements.created().empty());
    EXPECT_TRUE(result.elements.deleted().size() >= 1u);

    for (const ElementId old_id : body->topology().faces()) {
        if (old_id != removed_face) {
            EXPECT_EQ(result.elements.mapped(old_id), old_id);
        }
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
    for (const ElementId id : body->topology().faces()) {
        all_faces.push_back(id);
    }
    const EditResult all = deleteFaces(*body, all_faces);
    EXPECT_FALSE(all.ok);
    EXPECT_FALSE(all.changed);
    EXPECT_EQ(all.body, nullptr);
    EXPECT_EQ(body->topology().faceCount(), 6u);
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
      << "two instances of one part definition share their chunk entries";
    EXPECT_FALSE(model.nodes()[1].meshes.empty());
    EXPECT_DOUBLE_EQ(model.nodes()[2].transform.element(0, 3), 10.0);

    ASSERT_EQ(topology.nodeParts().size(), 3u);
    EXPECT_LT(topology.nodeParts()[0], 0);
    EXPECT_EQ(topology.nodeParts()[1], 0);
    EXPECT_EQ(topology.nodeParts()[2], 0);
    ASSERT_EQ(topology.bodies().size(), 1u);
    EXPECT_EQ(topology.bodies()[0].part, 0u);
    EXPECT_EQ(topology.bodies()[0].body, 0u);
    EXPECT_EQ(topology.bodies()[0].topology_map->faceCount(), 6u);
    EXPECT_EQ(topology.bodies()[0].topology_map->edgeCount(), 12u);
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

TEST(BrepSourceTest, TessellateAssemblyRejectsMalformedGraphs)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend to exist";
    }

    const auto body = boxBody();
    ASSERT_NE(body.get(), nullptr);

    // Missing root / empty nodes.
    const Assembly empty;
    EXPECT_EQ(tessellateToAssembly(empty), nullptr);

    // A child index outside the node table.
    Node bad_child;
    bad_child.children = { 4u };
    const auto part = vn::make_shared<Part>(vn::String::fromUtf8("part"), std::vector<vn::sptr<const Body>>{ body });
    std::vector<vn::sptr<const Part>> parts{ part };
    const auto bad = vn::make_shared<Assembly>(0u, std::vector<Node>{ bad_child }, std::move(parts));
    EXPECT_EQ(tessellateToAssembly(*bad), nullptr);

    // A cycle in the product tree.
    Node cycle_a;
    cycle_a.children = { 1u };
    Node cycle_b;
    cycle_b.children = { 0u };
    const Assembly cyclic(0u, std::vector<Node>{ cycle_a, cycle_b }, {});
    EXPECT_EQ(tessellateToAssembly(cyclic), nullptr);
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
