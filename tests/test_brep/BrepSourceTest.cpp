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
using vn::brep::AssemblyDefinition;
using vn::brep::AssemblyEdit;
using vn::brep::AssemblyId;
using vn::brep::Body;
using vn::brep::BodyId;
using vn::brep::EditResult;
using vn::brep::ElementKind;
using vn::brep::ElementMap;
using vn::brep::Occurrence;
using vn::brep::OccurrenceId;
using vn::brep::OccurrencePath;
using vn::brep::Part;
using vn::brep::PartId;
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
vn::sptr<const Body> boxBody(BodyId id = BodyId(1u))
{
    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("box"));
    const vn::sptr<vn::models::BrepShape> shape = makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    return makeBrepBody(id, shape);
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
    occurrences[0].id    = OccurrenceId(1u);
    occurrences[0].name  = vn::String::fromUtf8("first");
    occurrences[0].part  = part->id();
    occurrences[1].id    = OccurrenceId(2u);
    occurrences[1].name  = vn::String::fromUtf8("second");
    occurrences[1].part  = part->id();
    occurrences[1].transform.element(0, 3) = 10.0;

    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

} // namespace

TEST(BrepSourceTest, MakeBrepBodyIndexesShapeAndAssignsUniqueIds)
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
    EXPECT_EQ(makeBrepBody(BodyId{}, body->shape() == nullptr ? nullptr : vn::sptr<const vn::models::BrepShape>{}), nullptr);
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
    sub_occurrences[0].id   = OccurrenceId(4u);
    sub_occurrences[0].name = vn::String::fromUtf8("component");
    sub_occurrences[0].part = part->id();
    const auto sub = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String::fromUtf8("sub"), std::move(sub_occurrences));

    std::vector<Occurrence> root_occurrences(2u);
    root_occurrences[0].id       = OccurrenceId(1u);
    root_occurrences[0].name     = vn::String::fromUtf8("left");
    root_occurrences[0].assembly = sub->id();
    root_occurrences[1].id       = OccurrenceId(2u);
    root_occurrences[1].name     = vn::String::fromUtf8("right");
    root_occurrences[1].assembly = sub->id();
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

    // An occurrence with both targets set is invalid.
    Occurrence both;
    both.id       = OccurrenceId(1u);
    both.part     = part->id();
    both.assembly = AssemblyId(2u);
    const auto both_def = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(), std::vector<Occurrence>{ both });
    const auto both_assembly = vn::make_shared<Assembly>(
      both_def->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ both_def }, std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*both_assembly), nullptr);

    // A missing referenced part is refused.
    Occurrence missing_part;
    missing_part.id   = OccurrenceId(1u);
    missing_part.part = PartId(99u);
    const auto missing_def = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(), std::vector<Occurrence>{ missing_part });
    const auto missing_assembly = vn::make_shared<Assembly>(
      missing_def->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ missing_def },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_EQ(tessellateToAssembly(*missing_assembly), nullptr);

    // A cycle in the product definition graph is refused.
    std::vector<Occurrence> a_occurrences(1u);
    a_occurrences[0].id       = OccurrenceId(1u);
    a_occurrences[0].assembly = AssemblyId(2u);
    std::vector<Occurrence> b_occurrences(1u);
    b_occurrences[0].id       = OccurrenceId(1u);
    b_occurrences[0].assembly = AssemblyId(1u);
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
    root_occurrences[0].id   = OccurrenceId(1u);
    root_occurrences[0].part = PartId(1u);
    root_occurrences[1].id   = OccurrenceId(2u);
    root_occurrences[1].part = PartId(2u);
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
    root_occurrences[0].id   = OccurrenceId(1u);
    root_occurrences[0].name = vn::String::fromUtf8("one");
    root_occurrences[0].part = part_one->id();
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
    expanded_occurrences[0].id   = OccurrenceId(1u);
    expanded_occurrences[0].name = vn::String::fromUtf8("one");
    expanded_occurrences[0].part = PartId(1u);
    expanded_occurrences[1].id   = OccurrenceId(2u);
    expanded_occurrences[1].name = vn::String::fromUtf8("two");
    expanded_occurrences[1].part = PartId(2u);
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
    sub_occurrences[0].id   = OccurrenceId(1u);
    sub_occurrences[0].name = vn::String::fromUtf8("only");
    sub_occurrences[0].part = part_two->id();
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
        second_occurrences[0].id       = OccurrenceId(1u);
        second_occurrences[0].assembly = AssemblyId(3u);
        std::vector<Occurrence> third_occurrences(1u);
        third_occurrences[0].id       = OccurrenceId(1u);
        third_occurrences[0].assembly = AssemblyId(2u);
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
