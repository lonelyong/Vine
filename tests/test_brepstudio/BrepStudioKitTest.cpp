#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <brepstudio/kit/Editing.hpp>
#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Source.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/Shape.hpp>

#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
#    include <BRepPrimAPI_MakeBox.hxx>
#    include <BRep_Builder.hxx>
#    include <STEPCAFControl_Writer.hxx>
#    include <STEPControl_StepModelType.hxx>
#    include <TDataStd_Name.hxx>
#    include <TDF_Label.hxx>
#    include <TDocStd_Document.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS_Compound.hxx>
#    include <XCAFApp_Application.hxx>
#    include <XCAFDoc_DocumentTool.hxx>
#    include <XCAFDoc_ShapeTool.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_Vec.hxx>
#endif

using brepstudio::kit::AssemblyEditResult;
using brepstudio::kit::BrepFileReadResult;
using brepstudio::kit::buildMeshExportModel;
using brepstudio::kit::deleteFacesInAssembly;
using brepstudio::kit::exportMesh;
using brepstudio::kit::MeshExportModelResult;
using brepstudio::kit::MeshExportOptions;
using brepstudio::kit::MeshExportResult;
using brepstudio::kit::MeshExportScope;
using brepstudio::kit::readBrepFile;
using vn::brep::Assembly;
using vn::brep::AssemblyDefinition;
using vn::brep::AssemblyId;
using vn::brep::Body;
using vn::brep::BodyId;
using vn::brep::Occurrence;
using vn::brep::OccurrenceId;
using vn::brep::Part;
using vn::brep::PartId;
using vn::brep::TessellatedAssembly;
using vn::brep::TessellationCache;
using vn::brep::TessellationOptions;
using vn::brep::makeBrep;
using vn::brep::makeBody;
using vn::brep::tessellateToAssembly;
using vn::brepio::BrepExporter;
using vn::brepio::BrepFormat;
using vn::brepio::BrepLoader;

namespace
{

bool hasBackend()
{
    return !BrepLoader::supportedExtensions().empty();
}

/// One body made from a box primitive, or null without a backend.
vn::sptr<const Body> boxBody(BodyId id, const float sx, const float sy, const float sz, const char8_t* name)
{
    vn::models::Box box(sx, sy, sz);
    box.setName(vn::String(name));
    const vn::sptr<vn::models::BrepShape> shape = makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    return makeBody(id, shape);
}

/// One part definition with two box bodies under one root assembly occurrence.
vn::sptr<const Assembly> twoBodyAssembly(const vn::sptr<const Body>& first,
                                             const vn::sptr<const Body>& second)
{
    if (first == nullptr || second == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String::fromUtf8("part"),
                                                std::vector<vn::sptr<const Body>>{ first, second });
    Occurrence instance;
    instance.id   = OccurrenceId(1u);
    instance.name = vn::String::fromUtf8("instance");
    instance.part = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::vector<Occurrence>{ instance });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)

/// One part definition with one body placed twice under the root assembly.
vn::sptr<const Assembly> twoInstanceAssembly(const vn::sptr<const Body>& body)
{
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String::fromUtf8("part"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id   = OccurrenceId(1u);
    occurrences[0].name = vn::String::fromUtf8("first");
    occurrences[0].part = part->id();
    occurrences[0].transform.element(0, 3) = -2.0;
    occurrences[1].id   = OccurrenceId(2u);
    occurrences[1].name = vn::String::fromUtf8("second");
    occurrences[1].part = part->id();
    occurrences[1].transform.element(0, 3) = 2.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// Counts triangles in triangle-bearing entries of a projected display model.
std::size_t faceTriangleCount(const TessellatedAssembly& display)
{
    std::size_t total = 0u;
    for (const vn::models::Model::Entry& entry : display.model->meshes()) {
        if (entry.mesh != nullptr && entry.mesh->shapeType() != vn::models::ShapeType::LineMesh) {
            total += entry.mesh->triangleCount();
        }
    }
    return total;
}

/// Writes a STEP document with one assembly and two instances of one shared part definition.
std::string makeSharedPartAssemblyStep()
{
    const auto application = XCAFApp_Application::GetApplication();
    occ::handle<TDocStd_Document> document;
    application->NewDocument("MDTV-XCAF", document);
    const auto shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());

    const TopoDS_Shape part_shape  = BRepPrimAPI_MakeBox(2.0, 4.0, 6.0).Shape();
    const TDF_Label    part_label  = shape_tool->AddShape(part_shape, false);
    TDataStd_Name::Set(part_label, "shared_part");

    TopoDS_Compound empty_assembly;
    BRep_Builder    builder;
    builder.MakeCompound(empty_assembly);
    const TDF_Label assembly_label = shape_tool->AddShape(empty_assembly, true);
    TDataStd_Name::Set(assembly_label, "assembly");

    gp_Trsf first;
    first.SetTranslation(gp_Vec(10.0, 0.0, 0.0));
    const TDF_Label first_instance = shape_tool->AddComponent(assembly_label, part_label, TopLoc_Location(first));
    TDataStd_Name::Set(first_instance, "first");

    gp_Trsf second;
    second.SetTranslation(gp_Vec(20.0, 0.0, 0.0));
    const TDF_Label second_instance = shape_tool->AddComponent(assembly_label, part_label, TopLoc_Location(second));
    TDataStd_Name::Set(second_instance, "second");
    shape_tool->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    EXPECT_TRUE(writer.Transfer(document, STEPControl_AsIs));
    std::ostringstream stream;
    EXPECT_EQ(writer.WriteStream(stream), IFSelect_RetDone);
    application->Close(document);
    return stream.str();
}

#endif

/// Writes a temporary STEP file from @p bytes and removes it when the guard goes out of scope.
class TemporaryStepFile {
  public:
    explicit TemporaryStepFile(const std::string& bytes)
      : path_(std::filesystem::temp_directory_path() / "vine_brepstudio_kit_test.step")
    {
        std::ofstream out(path_, std::ios::binary | std::ios::trunc);
        EXPECT_TRUE(out.good());
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        EXPECT_TRUE(out.good());
    }

    ~TemporaryStepFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    const std::filesystem::path& path() const noexcept
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

} // namespace

TEST(BrepStudioKitTest, ReadBrepFileReturnsSourceAndProjectedHierarchy)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const TemporaryStepFile file(makeSharedPartAssemblyStep());
    const BrepFileReadResult result = readBrepFile(file.path(), TessellationOptions{ 1.0, 0.5, true, true, true });
    ASSERT_TRUE(result.ok()) << result.reason.as_std_str();
    EXPECT_EQ(result.display_name.as_std_str(), std::string("vine_brepstudio_kit_test.step"));
    ASSERT_NE(result.assembly.get(), nullptr);
    ASSERT_NE(result.display.get(), nullptr);

    EXPECT_EQ(result.assembly->parts().size(), 1u);
    ASSERT_EQ(result.assembly->parts()[0]->bodies().size(), 1u);
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);

    const TessellatedAssembly& display = *result.display;
    ASSERT_NE(display.model.get(), nullptr);
    ASSERT_NE(display.topology.get(), nullptr);
    EXPECT_TRUE(display.topology->matchesModel(*display.model));
    ASSERT_GE(display.model->nodes().size(), 3u);
    EXPECT_EQ(display.topology->nodeRecords().size(), display.model->nodes().size());
    EXPECT_EQ(display.topology->bodies().size(), 1u);
    EXPECT_EQ(display.topology->bodies()[0].part, result.assembly->parts()[0]->id());
    EXPECT_EQ(display.topology->bodies()[0].body, result.assembly->parts()[0]->bodies()[0]->id());
    EXPECT_EQ(display.topology->bodies()[0].topology_map->faceCount(), 6u);

    std::size_t instance_count = 0u;
    for (const vn::brep::AssemblyNodeRecord& node : display.topology->nodeRecords()) {
        if (node.part.isValid()) {
            ++instance_count;
            EXPECT_EQ(node.part, result.assembly->parts()[0]->id());
            EXPECT_FALSE(node.path.empty());
        }
        else {
            EXPECT_TRUE(node.path.empty());
        }
    }
    EXPECT_EQ(instance_count, 2u);
#else
    GTEST_SKIP() << "the fixture needs XCAF";
#endif
}

TEST(BrepStudioKitTest, ReadBrepFileRefusesMissingAndGarbageFiles)
{
    BrepFileReadResult empty = readBrepFile({});
    EXPECT_FALSE(empty.ok());
    EXPECT_FALSE(empty.reason.empty());

    const TemporaryStepFile garbage("this is not a step file");
    const BrepFileReadResult result = readBrepFile(garbage.path());
    EXPECT_FALSE(result.ok());
    EXPECT_FALSE(result.reason.empty());
    EXPECT_EQ(result.assembly, nullptr);
    EXPECT_EQ(result.display, nullptr);
}

TEST(BrepStudioKitTest, DeleteFacesInAssemblyReplacesOneBodyAndReusesUnchangedProjection)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid edit needs the backend";
    }
    const vn::sptr<const Body> first  = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"first body");
    const vn::sptr<const Body> second = boxBody(BodyId(2u), 4.0f, 2.0f, 2.0f, u8"second body");
    const vn::sptr<const Assembly> assembly = twoBodyAssembly(first, second);
    ASSERT_NE(assembly.get(), nullptr);

    TessellationOptions options;
    options.edges = true;
    TessellationCache cache;
    const auto old_display = tessellateToAssembly(*assembly, options, &cache);
    ASSERT_NE(old_display.get(), nullptr);
    ASSERT_EQ(cache.size(), 2u);

    const vn::brep::ElementId removed = first->topology().element(vn::brep::ElementKind::Face, 0u);
    const vn::brep::ElementId kept    = first->topology().element(vn::brep::ElementKind::Face, 1u);
    const AssemblyEditResult result =
      deleteFacesInAssembly(*assembly, PartId(1u), BodyId(1u), std::span<const vn::brep::ElementId>(&removed, 1u), options, &cache);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    ASSERT_TRUE(result.changed);
    ASSERT_EQ(result.part, PartId(1u));
    ASSERT_EQ(result.body, BodyId(1u));
    ASSERT_NE(result.assembly.get(), nullptr);
    ASSERT_NE(result.display.get(), nullptr);
    EXPECT_TRUE(result.display->topology->matchesModel(*result.display->model));

    EXPECT_NE(result.assembly.get(), assembly.get());
    ASSERT_EQ(result.assembly->parts().size(), 1u);
    ASSERT_NE(result.assembly->parts()[0].get(), assembly->parts()[0].get());
    EXPECT_EQ(result.assembly->parts()[0]->id(), PartId(1u));
    ASSERT_EQ(result.assembly->parts()[0]->bodies().size(), 2u);
    EXPECT_NE(result.assembly->parts()[0]->bodies()[0].get(), first.get());
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[0]->id(), BodyId(1u));
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[1].get(), second.get()) << "the untouched body is shared";
    EXPECT_EQ(result.assembly->definitions()[0].get(), assembly->definitions()[0].get()) << "definitions stay shared";
    EXPECT_EQ(first->topology().elementCount(vn::brep::ElementKind::Face), 6u) << "the input body revision must not change";
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 5u);
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[1]->topology().elementCount(vn::brep::ElementKind::Face), 6u);
    EXPECT_EQ(result.elements.mapped(removed), std::nullopt);
    EXPECT_TRUE(result.elements.wasDeleted(removed));
    EXPECT_EQ(result.elements.mapped(kept), kept);

    const vn::brep::AssemblyTopology& old_topology = *old_display->topology;
    const vn::brep::AssemblyTopology& new_topology = *result.display->topology;
    ASSERT_EQ(new_topology.bodies().size(), 2u);
    EXPECT_EQ(new_topology.bodies()[0].topology_map->faceCount(), 5u);
    EXPECT_EQ(new_topology.bodies()[1].topology_map->faceCount(), 6u);

    // The unchanged body's cached chunk meshes are shared between the old and new display models.
    const vn::brep::AssemblyBodyRecord& old_second = old_topology.bodies()[1];
    const vn::brep::AssemblyBodyRecord& new_second = new_topology.bodies()[1];
    ASSERT_EQ(old_second.entries.size(), new_second.entries.size());
    for (std::size_t index = 0u; index < old_second.entries.size(); ++index) {
        const auto& old_mesh = old_display->model->meshes()[old_second.entries[index]].mesh;
        const auto& new_mesh = result.display->model->meshes()[new_second.entries[index]].mesh;
        EXPECT_EQ(old_mesh.get(), new_mesh.get()) << "an unchanged body must reuse its projected mesh from the cache";
    }
    const vn::brep::AssemblyBodyRecord& old_first = old_topology.bodies()[0];
    const vn::brep::AssemblyBodyRecord& new_first = new_topology.bodies()[0];
    ASSERT_FALSE(old_first.entries.empty());
    ASSERT_FALSE(new_first.entries.empty());
    EXPECT_NE(old_display->model->meshes()[old_first.entries[0]].mesh.get(),
              result.display->model->meshes()[new_first.entries[0]].mesh.get())
      << "the edited body revision is a cache miss";

    // The cache stores the new body revision; projecting the new snapshot again hits it.
    EXPECT_EQ(cache.size(), 3u);
    const auto projected_again = tessellateToAssembly(*result.assembly, options, &cache);
    ASSERT_NE(projected_again.get(), nullptr);
    EXPECT_EQ(cache.size(), 3u);
    const vn::brep::AssemblyBodyRecord& again_first = projected_again->topology->bodies()[0];
    ASSERT_EQ(again_first.entries.size(), new_first.entries.size());
    EXPECT_EQ(projected_again->model->meshes()[again_first.entries[0]].mesh.get(),
              result.display->model->meshes()[new_first.entries[0]].mesh.get());
}

TEST(BrepStudioKitTest, DeleteFacesInAssemblyRefusesInvalidTargetsWithoutMutatingInput)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid edit needs the backend";
    }
    const vn::sptr<const Body> first  = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"first body");
    const vn::sptr<const Body> second = boxBody(BodyId(2u), 4.0f, 2.0f, 2.0f, u8"second body");
    const vn::sptr<const Assembly> assembly = twoBodyAssembly(first, second);
    ASSERT_NE(assembly.get(), nullptr);

    TessellationOptions options;
    options.edges = true;
    TessellationCache cache;

    const vn::brep::ElementId face = first->topology().element(vn::brep::ElementKind::Face, 0u);
    const AssemblyEditResult bad_part =
      deleteFacesInAssembly(*assembly, PartId(9u), BodyId(1u), std::span<const vn::brep::ElementId>(&face, 1u), options, &cache);
    EXPECT_FALSE(bad_part.ok);
    EXPECT_FALSE(bad_part.changed);
    EXPECT_EQ(bad_part.assembly, nullptr);
    EXPECT_EQ(bad_part.display, nullptr);
    EXPECT_FALSE(bad_part.reason.empty());

    const AssemblyEditResult bad_body =
      deleteFacesInAssembly(*assembly, PartId(1u), BodyId(9u), std::span<const vn::brep::ElementId>(&face, 1u), options, &cache);
    EXPECT_FALSE(bad_body.ok);
    EXPECT_EQ(bad_body.assembly, nullptr);

    const vn::brep::ElementId unknown(99999u);
    const AssemblyEditResult stale =
      deleteFacesInAssembly(*assembly, PartId(1u), BodyId(1u), std::span<const vn::brep::ElementId>(&unknown, 1u), options, &cache);
    EXPECT_FALSE(stale.ok);
    EXPECT_FALSE(stale.changed);
    EXPECT_EQ(stale.assembly, nullptr);

    std::vector<vn::brep::ElementId> all_faces;
    for (const vn::brep::ElementId id : first->topology().elements(vn::brep::ElementKind::Face)) {
        all_faces.push_back(id);
    }
    const AssemblyEditResult all =
      deleteFacesInAssembly(*assembly, PartId(1u), BodyId(1u), all_faces, options, &cache);
    EXPECT_FALSE(all.ok);
    EXPECT_EQ(first->topology().elementCount(vn::brep::ElementKind::Face), 6u);
    EXPECT_EQ(cache.size(), 0u);
}

TEST(BrepStudioKitTest, BuildMeshExportModelAllPreservesHierarchyAndSkipsEdgeEntries)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::size_t expected_triangles = faceTriangleCount(*display);
    ASSERT_GT(expected_triangles, 0u);

    const MeshExportModelResult result = buildMeshExportModel(*assembly, *display);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    ASSERT_NE(result.model.get(), nullptr);
    EXPECT_EQ(result.nodes, 3u);
    EXPECT_EQ(result.triangles, expected_triangles * 2u);
    ASSERT_EQ(result.model->nodes().size(), 3u);
    EXPECT_EQ(result.model->nodes()[1].name.as_std_str(), std::string("first"));
    EXPECT_DOUBLE_EQ(result.model->nodes()[1].transform.element(0, 3), -2.0);
    EXPECT_EQ(result.model->nodes()[2].name.as_std_str(), std::string("second"));
    EXPECT_DOUBLE_EQ(result.model->nodes()[2].transform.element(0, 3), 2.0);
    for (const vn::models::Model::Entry& entry : result.model->meshes()) {
        EXPECT_NE(entry.mesh->shapeType(), vn::models::ShapeType::LineMesh)
          << "edge display entries are not part of a mesh export";
    }
}

TEST(BrepStudioKitTest, BuildMeshExportModelSelectedOccurrenceExportsOnlyThatSubtree)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::size_t expected_triangles = faceTriangleCount(*display);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    export_options.selection.occurrences = { vn::brep::OccurrencePath({ OccurrenceId(2u) }) };
    const MeshExportModelResult result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.nodes, 2u) << "the root is kept as the selected occurrence's ancestor";
    EXPECT_EQ(result.triangles, expected_triangles);
    ASSERT_EQ(result.model->nodes().size(), 2u);
    EXPECT_EQ(result.model->nodes()[1].name.as_std_str(), std::string("second"));
    EXPECT_DOUBLE_EQ(result.model->nodes()[1].transform.element(0, 3), 2.0);
    EXPECT_EQ(result.model->nodes()[0].children, (std::vector<std::uint32_t>{ 1u }));
}

TEST(BrepStudioKitTest, BuildMeshExportModelSelectedBodyExportsOnlyThatBody)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> first  = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"first body");
    const vn::sptr<const Body> second = boxBody(BodyId(2u), 4.0f, 2.0f, 2.0f, u8"second body");
    const vn::sptr<const Assembly> assembly = twoBodyAssembly(first, second);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::size_t all_triangles = faceTriangleCount(*display);
    ASSERT_GT(all_triangles, 0u);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    export_options.selection.bodies = { vn::brep::ElementOwner{
      vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(2u) } };
    const MeshExportModelResult result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.nodes, 2u);
    EXPECT_GT(result.triangles, 0u);
    EXPECT_LT(result.triangles, all_triangles) << "only the selected body's faces are exported";
    ASSERT_EQ(result.model->meshes().size(), 1u);
    EXPECT_EQ(result.model->meshes()[0].mesh->triangleCount(), result.triangles);
}

TEST(BrepStudioKitTest, BuildMeshExportModelSelectedFacesArePerOccurrenceForSharedPart)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const vn::brep::ElementId face_a = body->topology().element(vn::brep::ElementKind::Face, 0u);
    const vn::brep::ElementId face_b = body->topology().element(vn::brep::ElementKind::Face, 1u);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    export_options.selection.faces = {
        vn::brep::ElementAddress{ vn::brep::ElementOwner{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
                                  vn::brep::ElementKind::Face, face_a },
        vn::brep::ElementAddress{ vn::brep::ElementOwner{ vn::brep::OccurrencePath({ OccurrenceId(2u) }), PartId(1u), BodyId(1u) },
                                  vn::brep::ElementKind::Face, face_b },
    };
    const MeshExportModelResult result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.nodes, 3u);
    EXPECT_EQ(result.triangles, 4u) << "two selected faces, two triangles each";
    ASSERT_EQ(result.model->meshes().size(), 2u)
      << "different face selections of one shared part need distinct derived entries";
    EXPECT_EQ(result.model->meshes()[0].mesh->triangleCount(), 2u);
    EXPECT_EQ(result.model->meshes()[1].mesh->triangleCount(), 2u);
    ASSERT_EQ(result.model->nodes()[1].meshes.size(), 1u);
    ASSERT_EQ(result.model->nodes()[2].meshes.size(), 1u);
    EXPECT_NE(result.model->nodes()[1].meshes[0], result.model->nodes()[2].meshes[0]);
}

TEST(BrepStudioKitTest, BuildMeshExportModelVisibleExcludesHiddenOccurrenceAndDescendants)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::size_t expected_triangles = faceTriangleCount(*display);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Visible;
    export_options.selection.hidden_occurrences = { vn::brep::OccurrencePath({ OccurrenceId(1u) }) };
    const MeshExportModelResult result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.nodes, 2u);
    EXPECT_EQ(result.triangles, expected_triangles);
    ASSERT_EQ(result.model->nodes().size(), 2u);
    EXPECT_EQ(result.model->nodes()[1].name.as_std_str(), std::string("second"));

    export_options.selection.hidden_occurrences = { vn::brep::OccurrencePath{} };
    const MeshExportModelResult hidden_root = buildMeshExportModel(*assembly, *display, export_options);
    EXPECT_FALSE(hidden_root.ok);
    EXPECT_FALSE(hidden_root.reason.empty());
}

TEST(BrepStudioKitTest, BuildMeshExportModelRefusesEmptyAndInvalidSelections)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.occurrences = { vn::brep::OccurrencePath({ OccurrenceId(99u) }) };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.occurrences.clear();
    export_options.selection.faces = { vn::brep::ElementAddress{
      vn::brep::ElementOwner{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
      vn::brep::ElementKind::Edge, body->topology().element(vn::brep::ElementKind::Edge, 0u) } };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.faces = { vn::brep::ElementAddress{
      vn::brep::ElementOwner{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
      vn::brep::ElementKind::Face, vn::brep::ElementId(99999u) } };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.faces.clear();
    export_options.selection.bodies = { vn::brep::ElementOwner{
      vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(99u) } };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);
}

TEST(BrepStudioKitTest, ExportMeshWritesSelectedOccurrenceToStl)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Assembly> assembly = twoInstanceAssembly(body);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::size_t expected_triangles = faceTriangleCount(*display);

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_selected.stl";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    export_options.selection.occurrences = { vn::brep::OccurrencePath({ OccurrenceId(2u) }) };
    const MeshExportResult result =
      exportMesh(*assembly, *display, path, vn::meshio::MeshFormat::Stl, false, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.triangles, expected_triangles);

    vn::meshio::MeshLoader::Options loader_options;
    loader_options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    vn::meshio::MeshLoader loader(loader_options);
    auto                   loaded = loader.loadMerged(path);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    EXPECT_EQ(loaded.value()->triangleCount(), expected_triangles);
    std::filesystem::remove(path, ignored);
}
