#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <brepstudio/kit/Editing.hpp>
#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/Shape.hpp>
#include <vine/progress/ProgressIndicator.hpp>

#include <vine/models/TriangleMesh.hpp>

#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
#    include <BRepPrimAPI_MakeBox.hxx>
#    include <BRepPrimAPI_MakeSphere.hxx>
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
using brepstudio::kit::convertBrepFile;
using brepstudio::kit::ConvertOptions;
using brepstudio::kit::ConvertResult;
using brepstudio::kit::deleteFacesInAssembly;
using brepstudio::kit::offsetFaceInAssembly;
using brepstudio::kit::exportMesh;
using brepstudio::kit::MeshExportMaterialMode;
using brepstudio::kit::MeshExportModelResult;
using brepstudio::kit::MeshExportOptions;
using brepstudio::kit::MeshExportResult;
using brepstudio::kit::MeshExportScope;
using brepstudio::kit::readBrepFile;
using brepstudio::kit::resolveMeshFormat;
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
    instance.id     = OccurrenceId(1u);
    instance.name   = vn::String::fromUtf8("instance");
    instance.target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::vector<Occurrence>{ instance });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// One part definition with one body placed twice under the root assembly.
vn::sptr<const Assembly> twoInstanceAssembly(const vn::sptr<const Body>& body)
{
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String::fromUtf8("part"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String::fromUtf8("first");
    occurrences[0].target = part->id();
    occurrences[0].transform.element(0, 3) = -2.0;
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String::fromUtf8("second");
    occurrences[1].target = part->id();
    occurrences[1].transform.element(0, 3) = 2.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// One part definition under one root assembly occurrence, carrying @p bodies in id order.
vn::sptr<const Assembly> onePartAssembly(const PartId part_id, std::vector<vn::sptr<const Body>> bodies)
{
    if (bodies.empty()) {
        return {};
    }
    const auto part = vn::make_shared<Part>(part_id, vn::String::fromUtf8("part"), std::move(bodies));
    Occurrence instance;
    instance.id     = OccurrenceId(1u);
    instance.name   = vn::String::fromUtf8("instance");
    instance.target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::vector<Occurrence>{ instance });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

/// Collects the chunk mesh pointers of one body record in the projected display model.
std::vector<const vn::models::Mesh*> bodyMeshes(const TessellatedAssembly& display, const PartId part,
                                                const BodyId body)
{
    std::vector<const vn::models::Mesh*> meshes;
    for (const vn::brep::AssemblyBodyRecord& record : display.topology->bodies()) {
        if (record.part != part || record.body != body) {
            continue;
        }
        for (const std::uint32_t entry : record.entries) {
            if (entry < display.model->meshes().size()) {
                meshes.push_back(display.model->meshes()[entry].mesh.get());
            }
        }
        break;
    }
    return meshes;
}

/// Checks that every span of one body's topology map addresses one of its own model entries.
bool bodySpansAddressOwnEntries(const TessellatedAssembly& display, const PartId part, const BodyId body)
{
    for (const vn::brep::AssemblyBodyRecord& record : display.topology->bodies()) {
        if (record.part != part || record.body != body || record.topology_map == nullptr) {
            continue;
        }
        const auto owns_entry = [&record](const std::uint32_t entry) {
            return std::find(record.entries.begin(), record.entries.end(), entry) != record.entries.end();
        };
        for (const vn::brep::ElementRecord& face : record.topology_map->faces()) {
            if (face.span.has_value() && !owns_entry(face.span->entry)) {
                return false;
            }
        }
        for (const vn::brep::ElementRecord& edge : record.topology_map->edges()) {
            if (edge.span.has_value() && !owns_entry(edge.span->entry)) {
                return false;
            }
        }
        return true;
    }
    return false;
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

/// Reads a whole file as bytes for a content assertion.
std::string readFileBytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)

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

TEST(BrepStudioKitTest, TessellationPacksFaceChunksBySpatialLocality)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    // The compound inserts left-cluster and right-cluster spheres alternately. Topological order therefore puts
    // both clusters in every sequential chunk; spatial chunk packing sorts by face position first, so chunks at the
    // ends of the order cover one cluster each. That is what makes a chunk's AABB useful for culling, BVH rejection
    // and line-pick bounds rejection.
    TopoDS_Compound compound;
    BRep_Builder    builder;
    builder.MakeCompound(compound);
    constexpr int kSphereCount = 36;
    for (int index = 0; index < kSphereCount; ++index) {
        const double x = (index % 2 == 0) ? -20.0 : 20.0;
        gp_Trsf      translation;
        translation.SetTranslation(gp_Vec(x, 0.0, 0.0));
        const TopoDS_Shape sphere = BRepPrimAPI_MakeSphere(0.25).Shape().Located(TopLoc_Location(translation));
        builder.Add(compound, sphere);
    }
    auto shape = vn::make_shared<vn::models::BrepShape>();
    shape->setShape(std::make_shared<const TopoDS_Shape>(compound));
    const vn::sptr<const Body> body = makeBody(BodyId(1u), shape);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(body->topology().elementCount(vn::brep::ElementKind::Face), static_cast<std::size_t>(kSphereCount));

    const auto part = vn::make_shared<Part>(PartId(1u), vn::String::fromUtf8("spheres"),
                                            std::vector<vn::sptr<const Body>>{ body });
    Occurrence occurrence;
    occurrence.id     = OccurrenceId(1u);
    occurrence.name   = vn::String::fromUtf8("spheres");
    occurrence.target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("root"), std::vector<Occurrence>{ occurrence });
    std::vector<vn::sptr<const Part>>               parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    TessellationOptions options;
    options.angle           = 0.08;
    options.compute_normals = false;
    options.faces           = true;
    options.edges           = false;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display, nullptr);

    std::size_t left_chunks  = 0u;
    std::size_t right_chunks = 0u;
    std::size_t face_entries = 0u;
    for (const vn::models::Model::Entry& entry : display->model->meshes()) {
        ASSERT_NE(entry.mesh, nullptr);
        if (entry.mesh->shapeType() == vn::models::ShapeType::LineMesh) {
            continue;
        }
        ++face_entries;
        const auto& mesh = vn::obj_cast<vn::models::TriangleMesh>(*entry.mesh);
        float       xmin = std::numeric_limits<float>::infinity();
        float       xmax = -std::numeric_limits<float>::infinity();
        for (const vn::math::Vec3f& position : mesh.positions()) {
            xmin = std::min(xmin, position.x);
            xmax = std::max(xmax, position.x);
        }
        if (xmax < 0.0f) {
            ++left_chunks;
        }
        if (xmin > 0.0f) {
            ++right_chunks;
        }
    }
    EXPECT_GT(face_entries, 2u) << "the fixture must span more than one face chunk";
    EXPECT_GT(left_chunks, 0u) << "a chunk entirely inside the left cluster proves spatial grouping";
    EXPECT_GT(right_chunks, 0u) << "a chunk entirely inside the right cluster proves spatial grouping";
#endif
}

TEST(BrepStudioKitTest, RetainSeedsACacheFromAnAlreadyBuiltProjection)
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
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);

    TessellationCache cache;
    EXPECT_EQ(cache.size(), 0u);
    cache.retain(*assembly, *display, options);
    EXPECT_EQ(cache.size(), 2u);

    const auto projected = tessellateToAssembly(*assembly, options, &cache);
    ASSERT_NE(projected.get(), nullptr);
    EXPECT_EQ(cache.size(), 2u) << "retained bodies are cache hits, not new misses";
    EXPECT_TRUE(projected->matches(*assembly));
    const vn::brep::AssemblyBodyRecord& old_second = display->topology->bodies()[1];
    const vn::brep::AssemblyBodyRecord& new_second = projected->topology->bodies()[1];
    ASSERT_EQ(old_second.entries.size(), new_second.entries.size());
    for (std::size_t index = 0u; index < old_second.entries.size(); ++index) {
        EXPECT_EQ(display->model->meshes()[old_second.entries[index]].mesh.get(),
                  projected->model->meshes()[new_second.entries[index]].mesh.get())
          << "a retained projection's mesh buffers are reused by the next projection";
    }

    TessellationCache disabled(0u);
    disabled.retain(*assembly, *display, options);
    EXPECT_EQ(disabled.size(), 0u) << "a zero-capacity cache stores nothing";
}

TEST(BrepStudioKitTest, RetainRejectsInconsistentRecordsMismatchedOptionsAndOverflow)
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
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);
    const std::span<const vn::brep::AssemblyBodyRecord> records = display->topology->bodies();
    ASSERT_EQ(records.size(), 2u);
    const std::span<const vn::brep::AssemblyNodeRecord> node_span = display->topology->nodeRecords();
    const std::vector<vn::brep::AssemblyNodeRecord>      nodes(node_span.begin(), node_span.end());
    ASSERT_FALSE(records[1].entries.empty());
    const auto expect_second_reused = [&](const TessellatedAssembly& projected) {
        ASSERT_EQ(projected.topology->bodies().size(), 2u);
        const vn::brep::AssemblyBodyRecord& old_second = records[1];
        const vn::brep::AssemblyBodyRecord& new_second = projected.topology->bodies()[1];
        ASSERT_EQ(old_second.entries.size(), new_second.entries.size());
        for (std::size_t index = 0u; index < old_second.entries.size(); ++index) {
            EXPECT_EQ(display->model->meshes()[old_second.entries[index]].mesh.get(),
                      projected.model->meshes()[new_second.entries[index]].mesh.get())
              << "the valid sibling body still reuses its retained mesh buffers";
        }
    };

    {
        std::vector<vn::brep::AssemblyBodyRecord> malformed_bodies(records.begin(), records.end());
        malformed_bodies[0].topology_map = vn::make_shared<vn::brep::TopologyMap>();
        auto malformed       = vn::make_shared<TessellatedAssembly>();
        malformed->model     = display->model;
        malformed->topology  = vn::make_shared<vn::brep::AssemblyTopology>(std::move(malformed_bodies), nodes);
        TessellationCache cache;
        cache.retain(*assembly, *malformed, options);
        EXPECT_EQ(cache.size(), 1u) << "a record whose topology-map counts disagree with its source body is skipped";
        const auto projected = tessellateToAssembly(*assembly, options, &cache);
        ASSERT_NE(projected.get(), nullptr);
        EXPECT_TRUE(projected->matches(*assembly));
        expect_second_reused(*projected);
    }

    {
        std::vector<vn::brep::ElementRecord> foreign_faces = records[0].topology_map->faces();
        bool                                 rebased       = false;
        for (vn::brep::ElementRecord& record : foreign_faces) {
            if (record.span.has_value()) {
                record.span->entry = records[1].entries[0];
                rebased            = true;
                break;
            }
        }
        ASSERT_TRUE(rebased);
        std::vector<vn::brep::AssemblyBodyRecord> malformed_bodies(records.begin(), records.end());
        malformed_bodies[0].topology_map =
          vn::make_shared<vn::brep::TopologyMap>(std::move(foreign_faces), records[0].topology_map->edges());
        auto malformed      = vn::make_shared<TessellatedAssembly>();
        malformed->model    = display->model;
        malformed->topology = vn::make_shared<vn::brep::AssemblyTopology>(std::move(malformed_bodies), nodes);
        TessellationCache cache;
        cache.retain(*assembly, *malformed, options);
        EXPECT_EQ(cache.size(), 1u) << "a span addressing another body's entry is skipped";
        const auto projected = tessellateToAssembly(*assembly, options, &cache);
        ASSERT_NE(projected.get(), nullptr);
        EXPECT_TRUE(projected->matches(*assembly));
        expect_second_reused(*projected);
    }

    {
        TessellationOptions face_only;
        face_only.edges = false;
        const auto face_display = tessellateToAssembly(*assembly, face_only);
        ASSERT_NE(face_display.get(), nullptr);
        TessellationOptions edge_only;
        edge_only.faces = false;
        edge_only.edges = true;
        TessellationCache cache;
        cache.retain(*assembly, *face_display, edge_only);
        EXPECT_EQ(cache.size(), 0u) << "a record carrying geometry kinds the options did not request is skipped";
    }

    {
        TessellationOptions without_normals;
        without_normals.edges = true;
        without_normals.compute_normals = false;
        TessellationCache cache;
        cache.retain(*assembly, *display, without_normals);
        EXPECT_EQ(cache.size(), 0u) << "a projection carrying normals is not retained for an options set that omits them";
        const auto no_normal_display = tessellateToAssembly(*assembly, without_normals);
        ASSERT_NE(no_normal_display.get(), nullptr);
        cache.retain(*assembly, *no_normal_display, options);
        EXPECT_EQ(cache.size(), 0u) << "a projection without normals is not retained for an options set that requests them";
    }

    {
        TessellationCache bounded(1u);
        bounded.retain(*assembly, *display, options);
        EXPECT_EQ(bounded.size(), 1u) << "retention stays within the cache's configured capacity";
    }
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

    // The cache replaces the edited body's superseded revision; projecting the new snapshot again hits it.
    EXPECT_EQ(cache.size(), 2u);
    const auto projected_again = tessellateToAssembly(*result.assembly, options, &cache);
    ASSERT_NE(projected_again.get(), nullptr);
    EXPECT_EQ(cache.size(), 2u);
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

TEST(BrepStudioKitTest, OffsetFaceInAssemblyReplacesOneBodyAndReusesUnchangedProjection)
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

    const vn::brep::ElementId face = first->topology().element(vn::brep::ElementKind::Face, 0u);
    const AssemblyEditResult noop = offsetFaceInAssembly(*assembly, PartId(1u), BodyId(1u), face, 0.0, options, &cache);
    EXPECT_TRUE(noop.ok);
    EXPECT_FALSE(noop.changed);
    EXPECT_EQ(noop.assembly, nullptr);
    EXPECT_EQ(noop.display, nullptr);
    EXPECT_EQ(cache.size(), 2u);

    const AssemblyEditResult result =
      offsetFaceInAssembly(*assembly, PartId(1u), BodyId(1u), face, 1.0, options, &cache);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    ASSERT_TRUE(result.changed);
    ASSERT_EQ(result.part, PartId(1u));
    ASSERT_EQ(result.body, BodyId(1u));
    ASSERT_NE(result.assembly.get(), nullptr);
    ASSERT_NE(result.display.get(), nullptr);
    EXPECT_TRUE(result.display->matches(*result.assembly));
    EXPECT_NE(result.assembly.get(), assembly.get());
    ASSERT_EQ(result.assembly->parts().size(), 1u);
    ASSERT_NE(result.assembly->parts()[0].get(), assembly->parts()[0].get());
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[1].get(), second.get()) << "the untouched body is shared";
    EXPECT_EQ(first->topology().elementCount(vn::brep::ElementKind::Face), 6u) << "the input revision is unchanged";
    EXPECT_EQ(result.assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);
    EXPECT_FALSE(result.elements.created().empty());

    const vn::brep::AssemblyTopology& old_topology = *old_display->topology;
    const vn::brep::AssemblyTopology& new_topology = *result.display->topology;
    ASSERT_EQ(new_topology.bodies().size(), 2u);
    const vn::brep::AssemblyBodyRecord& old_second = old_topology.bodies()[1];
    const vn::brep::AssemblyBodyRecord& new_second = new_topology.bodies()[1];
    ASSERT_EQ(old_second.entries.size(), new_second.entries.size());
    for (std::size_t index = 0u; index < old_second.entries.size(); ++index) {
        EXPECT_EQ(old_display->model->meshes()[old_second.entries[index]].mesh.get(),
                  result.display->model->meshes()[new_second.entries[index]].mesh.get())
          << "the untouched body reuses its cached projection";
    }
    EXPECT_EQ(cache.size(), 2u);
}

TEST(BrepStudioKitTest, TessellationCacheReplacesSupersededRevisionForFirstMiddleAndLastEdits)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid edit needs the backend";
    }
    constexpr std::size_t kBodyCount = 3u;
    std::vector<vn::sptr<const Body>> bodies;
    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        const auto id      = BodyId(static_cast<std::uint64_t>(index + 1u));
        const auto size    = 2.0f + static_cast<float>(index);
        const auto width   = 3.0f + static_cast<float>(index);
        const auto depth   = 4.0f + static_cast<float>(index);
        const char8_t* name = index == 0u ? u8"first body" : (index == 1u ? u8"middle body" : u8"last body");
        bodies.push_back(boxBody(id, size, width, depth, name));
    }
    const vn::sptr<const Assembly> assembly = onePartAssembly(PartId(1u), bodies);
    ASSERT_NE(assembly.get(), nullptr);
    for (const vn::sptr<const Body>& body : bodies) {
        ASSERT_NE(body.get(), nullptr);
    }

    TessellationOptions options;
    options.edges = true;
    TessellationCache cache(kBodyCount);
    vn::sptr<const Assembly> current_assembly = assembly;
    vn::sptr<const TessellatedAssembly> current_display = tessellateToAssembly(*current_assembly, options, &cache);
    ASSERT_NE(current_display.get(), nullptr);

    for (const std::size_t target_index : { 0u, 1u, 2u }) {
        const PartId part_id(1u);
        const BodyId target_id(static_cast<std::uint64_t>(target_index + 1u));
        vn::sptr<const Body> target_body;
        for (const vn::sptr<const Body>& candidate : current_assembly->parts()[0]->bodies()) {
            if (candidate != nullptr && candidate->id() == target_id) {
                target_body = candidate;
                break;
            }
        }
        ASSERT_NE(target_body.get(), nullptr);

        // Mirror LRU history: make the edited body's old revision the most recently used entry before the edit, so
        // an implementation that adds the new revision beside the old one evicts an unrelated body.
        const auto probe_assembly = onePartAssembly(part_id, std::vector<vn::sptr<const Body>>{ target_body });
        ASSERT_NE(probe_assembly.get(), nullptr);
        const auto probe = tessellateToAssembly(*probe_assembly, options, &cache);
        ASSERT_NE(probe.get(), nullptr);
        ASSERT_EQ(cache.size(), kBodyCount);

        std::vector<std::vector<const vn::models::Mesh*>> before_meshes;
        before_meshes.reserve(kBodyCount);
        for (std::size_t index = 0u; index < kBodyCount; ++index) {
            before_meshes.push_back(bodyMeshes(*current_display, part_id, BodyId(static_cast<std::uint64_t>(index + 1u))));
        }

        const vn::brep::ElementId face = target_body->topology().element(vn::brep::ElementKind::Face, 0u);
        const AssemblyEditResult result = deleteFacesInAssembly(
          *current_assembly, part_id, target_id, std::span<const vn::brep::ElementId>(&face, 1u), options, &cache);
        ASSERT_TRUE(result.ok) << result.reason.as_std_str();
        ASSERT_NE(result.assembly.get(), nullptr);
        ASSERT_NE(result.display.get(), nullptr);
        EXPECT_EQ(cache.size(), kBodyCount)
          << "the edited body's superseded revision is replaced, not kept beside the capacity bound";
        EXPECT_TRUE(result.display->matches(*result.assembly));

        for (std::size_t index = 0u; index < kBodyCount; ++index) {
            const BodyId body_id(static_cast<std::uint64_t>(index + 1u));
            const std::vector<const vn::models::Mesh*> after =
              bodyMeshes(*result.display, part_id, body_id);
            if (body_id == target_id) {
                EXPECT_NE(after, before_meshes[index]) << "the edited body is the one cache miss";
            }
            else {
                EXPECT_EQ(after, before_meshes[index])
                  << "an unchanged body reuses its cached meshes across the edit";
            }
        }

        const auto again = tessellateToAssembly(*result.assembly, options, &cache);
        ASSERT_NE(again.get(), nullptr);
        EXPECT_EQ(cache.size(), kBodyCount);
        for (std::size_t index = 0u; index < kBodyCount; ++index) {
            const BodyId body_id(static_cast<std::uint64_t>(index + 1u));
            EXPECT_EQ(bodyMeshes(*again, part_id, body_id), bodyMeshes(*result.display, part_id, body_id))
              << "projecting the edited snapshot again hits every body";
        }
        current_assembly = result.assembly;
        current_display  = result.display;
    }
}

TEST(BrepStudioKitTest, TessellationCachePurgesObsoleteOptionsEntriesOnStore)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    constexpr std::size_t kBodyCount = 3u;
    std::vector<vn::sptr<const Body>> bodies;
    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        bodies.push_back(boxBody(BodyId(static_cast<std::uint64_t>(index + 1u)), 2.0f + static_cast<float>(index),
                                 2.5f, 3.0f, u8"body"));
    }
    const vn::sptr<const Assembly> assembly = onePartAssembly(PartId(1u), bodies);
    ASSERT_NE(assembly.get(), nullptr);

    TessellationOptions face_only;
    face_only.edges = false;
    TessellationOptions edge_and_face;
    edge_and_face.edges = true;

    TessellationCache cache(kBodyCount * 2u);
    const auto face_display = tessellateToAssembly(*assembly, face_only, &cache);
    ASSERT_NE(face_display.get(), nullptr);
    EXPECT_EQ(cache.size(), kBodyCount);

    const auto face_hit = tessellateToAssembly(*assembly, face_only, &cache);
    ASSERT_NE(face_hit.get(), nullptr);
    EXPECT_EQ(cache.size(), kBodyCount);
    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        const BodyId body_id(static_cast<std::uint64_t>(index + 1u));
        EXPECT_EQ(bodyMeshes(*face_hit, PartId(1u), body_id), bodyMeshes(*face_display, PartId(1u), body_id));
    }

    const auto edge_display = tessellateToAssembly(*assembly, edge_and_face, &cache);
    ASSERT_NE(edge_display.get(), nullptr);
    EXPECT_EQ(cache.size(), kBodyCount)
      << "storing new options purges the obsolete options entries instead of keeping one set per body and options";

    const auto edge_hit = tessellateToAssembly(*assembly, edge_and_face, &cache);
    ASSERT_NE(edge_hit.get(), nullptr);
    EXPECT_EQ(cache.size(), kBodyCount);
    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        const BodyId body_id(static_cast<std::uint64_t>(index + 1u));
        EXPECT_EQ(bodyMeshes(*edge_hit, PartId(1u), body_id), bodyMeshes(*edge_display, PartId(1u), body_id))
          << "the active options set hits every body after the obsolete options set is purged";
    }
}

TEST(BrepStudioKitTest, TessellationCacheCapacityNHasNoThrashAcrossRepeatedProjections)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    constexpr std::size_t kBodyCount = 4u;
    std::vector<vn::sptr<const Body>> bodies;
    for (std::size_t index = 0u; index < kBodyCount; ++index) {
        bodies.push_back(boxBody(BodyId(static_cast<std::uint64_t>(index + 1u)), 2.0f + static_cast<float>(index),
                                 2.0f, 2.0f, u8"body"));
    }
    const vn::sptr<const Assembly> assembly = onePartAssembly(PartId(1u), bodies);
    ASSERT_NE(assembly.get(), nullptr);
    TessellationOptions options;
    options.edges = true;
    TessellationCache cache(kBodyCount);
    const auto first = tessellateToAssembly(*assembly, options, &cache);
    ASSERT_NE(first.get(), nullptr);
    ASSERT_EQ(cache.size(), kBodyCount);
    for (int repeat = 0; repeat < 5; ++repeat) {
        const auto projected = tessellateToAssembly(*assembly, options, &cache);
        ASSERT_NE(projected.get(), nullptr);
        EXPECT_EQ(cache.size(), kBodyCount) << "the cache sized to N bodies never thrashes on a repeat projection";
        for (std::size_t index = 0u; index < kBodyCount; ++index) {
            const BodyId body_id(static_cast<std::uint64_t>(index + 1u));
            EXPECT_EQ(bodyMeshes(*projected, PartId(1u), body_id), bodyMeshes(*first, PartId(1u), body_id));
        }
    }
}

TEST(BrepStudioKitTest, TessellationCacheHitsShareImmutableRecordsAcrossSnapshotsAndThreads)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> first  = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"first body");
    const vn::sptr<const Body> second = boxBody(BodyId(2u), 3.0f, 3.0f, 3.0f, u8"second body");
    ASSERT_NE(first.get(), nullptr);
    ASSERT_NE(second.get(), nullptr);
    const auto full_assembly    = onePartAssembly(PartId(1u), std::vector<vn::sptr<const Body>>{ first, second });
    const auto reduced_assembly = onePartAssembly(PartId(1u), std::vector<vn::sptr<const Body>>{ second });
    ASSERT_NE(full_assembly.get(), nullptr);
    ASSERT_NE(reduced_assembly.get(), nullptr);

    TessellationOptions options;
    options.edges = false;
    TessellationCache cache(2u);
    const auto full_first = tessellateToAssembly(*full_assembly, options, &cache);
    ASSERT_NE(full_first.get(), nullptr);
    ASSERT_EQ(cache.size(), 2u);
    EXPECT_TRUE(bodySpansAddressOwnEntries(*full_first, PartId(1u), BodyId(2u)));
    EXPECT_GT(bodyMeshes(*full_first, PartId(1u), BodyId(2u)).size(), 0u);

    // The reduced snapshot places the shared body at entry zero while the full snapshot places it after the first
    // body; a cache hit must rebase only the projection-local copy, never mutate the shared cached records.
    const auto reduced = tessellateToAssembly(*reduced_assembly, options, &cache);
    ASSERT_NE(reduced.get(), nullptr);
    ASSERT_TRUE(reduced->matches(*reduced_assembly));
    EXPECT_TRUE(bodySpansAddressOwnEntries(*reduced, PartId(1u), BodyId(2u)));
    EXPECT_EQ(bodyMeshes(*reduced, PartId(1u), BodyId(2u)), bodyMeshes(*full_first, PartId(1u), BodyId(2u)))
      << "a cache hit shares the immutable cached chunk meshes across snapshots";

    const auto full_again = tessellateToAssembly(*full_assembly, options, &cache);
    ASSERT_NE(full_again.get(), nullptr);
    ASSERT_TRUE(full_again->matches(*full_assembly));
    EXPECT_TRUE(bodySpansAddressOwnEntries(*full_again, PartId(1u), BodyId(2u)));

    std::atomic<bool> failed{ false };
    constexpr int     kWorkers = 4;
    std::vector<std::thread> threads;
    threads.reserve(kWorkers);
    for (int worker = 0; worker < kWorkers; ++worker) {
        threads.emplace_back([&, worker] {
            for (int iteration = 0; iteration < 4; ++iteration) {
                const Assembly& source = ((worker + iteration) % 2 == 0) ? *full_assembly : *reduced_assembly;
                const auto projected = tessellateToAssembly(source, options, &cache);
                if (projected == nullptr || !projected->matches(source) ||
                    !bodySpansAddressOwnEntries(*projected, PartId(1u), BodyId(2u))) {
                    failed = true;
                    return;
                }
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    EXPECT_FALSE(failed.load()) << "concurrent cache hits keep every projection's own span rebasing valid";
    EXPECT_LE(cache.size(), cache.capacity());
}

TEST(BrepStudioKitTest, OffsetFaceInAssemblyRefusesNonPlanarAndInvalidRequests)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid edit needs the backend";
    }
    const vn::sptr<const Body> box = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Body> other = boxBody(BodyId(2u), 4.0f, 2.0f, 2.0f, u8"other");
    const vn::sptr<const Assembly> assembly = twoBodyAssembly(box, other);
    ASSERT_NE(assembly.get(), nullptr);
    const vn::brep::ElementId face = box->topology().element(vn::brep::ElementKind::Face, 0u);
    TessellationOptions options;
    options.edges = true;
    TessellationCache cache;

    const AssemblyEditResult bad_part =
      offsetFaceInAssembly(*assembly, PartId(9u), BodyId(1u), face, 1.0, options, &cache);
    EXPECT_FALSE(bad_part.ok);
    EXPECT_EQ(bad_part.assembly, nullptr);
    const AssemblyEditResult bad_body =
      offsetFaceInAssembly(*assembly, PartId(1u), BodyId(9u), face, 1.0, options, &cache);
    EXPECT_FALSE(bad_body.ok);
    const AssemblyEditResult unknown_face =
      offsetFaceInAssembly(*assembly, PartId(1u), BodyId(1u), vn::brep::ElementId(999999u), 1.0, options, &cache);
    EXPECT_FALSE(unknown_face.ok);
    const AssemblyEditResult infinite =
      offsetFaceInAssembly(*assembly, PartId(1u), BodyId(1u), face, std::numeric_limits<double>::infinity(), options, &cache);
    EXPECT_FALSE(infinite.ok);
    EXPECT_EQ(box->topology().elementCount(vn::brep::ElementKind::Face), 6u);

    vn::models::Sphere sphere(2.0f);
    const vn::sptr<vn::models::BrepShape> sphere_shape = makeBrep(sphere);
    ASSERT_NE(sphere_shape, nullptr);
    const vn::sptr<const Body> curved = makeBody(BodyId(3u), sphere_shape);
    ASSERT_NE(curved, nullptr);
    const vn::sptr<const Assembly> curved_assembly = twoBodyAssembly(curved, other);
    ASSERT_NE(curved_assembly, nullptr);
    const AssemblyEditResult non_planar = offsetFaceInAssembly(
      *curved_assembly, PartId(1u), BodyId(3u), curved->topology().element(vn::brep::ElementKind::Face, 0u),
      1.0, options, &cache);
    EXPECT_FALSE(non_planar.ok);
    EXPECT_EQ(non_planar.assembly, nullptr);
    EXPECT_EQ(non_planar.display, nullptr);
    EXPECT_NE(non_planar.reason.as_std_str().find("planar"), std::string::npos);
    EXPECT_EQ(curved->topology().elementCount(vn::brep::ElementKind::Face), 1u);
}

TEST(BrepStudioKitTest, DeleteFacesInAssemblyReportsProgressAndStopsOnCancellation)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid edit needs the backend";
    }
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"box");
    const vn::sptr<const Body> other = boxBody(BodyId(2u), 4.0f, 2.0f, 2.0f, u8"other");
    const vn::sptr<const Assembly> assembly = twoBodyAssembly(body, other);
    ASSERT_NE(assembly, nullptr);
    const vn::brep::ElementId face = body->topology().element(vn::brep::ElementKind::Face, 0u);
    TessellationOptions options;
    options.edges = true;
    TessellationCache cache;

    vn::progress::ProgressIndicator indicator;
    const AssemblyEditResult result = deleteFacesInAssembly(
      *assembly, PartId(1u), BodyId(1u), std::span<const vn::brep::ElementId>(&face, 1u), options, &cache,
      indicator.start());
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_NEAR(indicator.position(), 1.0, 1e-9);

    std::stop_source stop_source;
    stop_source.request_stop();
    vn::progress::ProgressIndicator stopped(stop_source.get_token());
    const AssemblyEditResult cancelled = deleteFacesInAssembly(
      *assembly, PartId(1u), BodyId(1u), std::span<const vn::brep::ElementId>(&face, 1u), options, &cache,
      stopped.start());
    EXPECT_FALSE(cancelled.ok);
    EXPECT_FALSE(cancelled.changed);
    EXPECT_EQ(cancelled.assembly, nullptr);
    EXPECT_EQ(cancelled.display, nullptr);
    EXPECT_FALSE(cancelled.reason.empty());
}

TEST(BrepStudioKitTest, ReadBrepFileRefusesAStoppedRun)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const TemporaryStepFile file(makeSharedPartAssemblyStep());
    vn::progress::ProgressIndicator indicator;
    const BrepFileReadResult reported = readBrepFile(file.path(), TessellationOptions{}, indicator.start());
    ASSERT_TRUE(reported.ok()) << reported.reason.as_std_str();
    EXPECT_NEAR(indicator.position(), 1.0, 1e-9);

    std::stop_source stop_source;
    stop_source.request_stop();
    vn::progress::ProgressIndicator stopped(stop_source.get_token());
    const BrepFileReadResult cancelled = readBrepFile(file.path(), TessellationOptions{}, stopped.start());
    EXPECT_FALSE(cancelled.ok());
    EXPECT_FALSE(cancelled.reason.empty());
    EXPECT_EQ(cancelled.assembly, nullptr);
    EXPECT_EQ(cancelled.display, nullptr);
#else
    GTEST_SKIP() << "the fixture needs XCAF";
#endif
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

TEST(BrepStudioKitTest, BuildMeshExportModelPerPartAssignsDistinctStructureMaterials)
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

    const MeshExportModelResult single = buildMeshExportModel(*assembly, *display);
    ASSERT_TRUE(single.ok) << single.reason.as_std_str();
    for (const vn::models::Model::Entry& entry : single.model->meshes()) {
        EXPECT_EQ(entry.material, nullptr) << "single mode keeps the material-less projection entries";
    }

    MeshExportOptions per_part_options;
    per_part_options.material_mode = MeshExportMaterialMode::PerPart;
    const MeshExportModelResult per_part = buildMeshExportModel(*assembly, *display, per_part_options);
    ASSERT_TRUE(per_part.ok) << per_part.reason.as_std_str();
    EXPECT_EQ(per_part.nodes, 3u);
    EXPECT_EQ(per_part.triangles, expected_triangles * 2u);
    ASSERT_EQ(per_part.model->nodes().size(), 3u);
    ASSERT_TRUE(per_part.model->nodes()[0].meshes.empty()) << "the assembly root carries no faces";

    const vn::models::Model::Node& first_node  = per_part.model->nodes()[1];
    const vn::models::Model::Node& second_node = per_part.model->nodes()[2];
    ASSERT_FALSE(first_node.meshes.empty());
    ASSERT_FALSE(second_node.meshes.empty());

    const auto material_of = [&](const vn::models::Model::Node& node) -> vn::sptr<vn::models::Material> {
        const vn::models::Model::Entry& entry = per_part.model->meshes()[node.meshes.front()];
        for (const std::uint32_t mesh : node.meshes) {
            EXPECT_EQ(per_part.model->meshes()[mesh].material.get(), entry.material.get())
              << "all face entries of one part node share its structure material";
        }
        return entry.material;
    };
    const vn::sptr<vn::models::Material> first_material  = material_of(first_node);
    const vn::sptr<vn::models::Material> second_material = material_of(second_node);
    ASSERT_NE(first_material, nullptr);
    ASSERT_NE(second_material, nullptr);
    EXPECT_NE(first_material.get(), second_material.get()) << "two part occurrences get distinct materials";
    EXPECT_EQ(first_material->materialType(), vn::models::MaterialType::Color);
    EXPECT_EQ(second_material->materialType(), vn::models::MaterialType::Color);
    EXPECT_EQ(first_material->name().as_std_str(), "part_1_first");
    EXPECT_EQ(second_material->name().as_std_str(), "part_2_second");
    const vn::Colorf& first_color  = obj_cast<vn::models::ColorMaterial>(*first_material).color();
    const vn::Colorf& second_color = obj_cast<vn::models::ColorMaterial>(*second_material).color();
    EXPECT_TRUE(first_color.r != second_color.r || first_color.g != second_color.g || first_color.b != second_color.b);

    // Shared part definitions keep sharing the mesh pointer; only the derived entries and materials differ.
    EXPECT_EQ(per_part.model->meshes()[first_node.meshes.front()].mesh.get(),
              per_part.model->meshes()[second_node.meshes.front()].mesh.get());
    for (const vn::models::Model::Entry& entry : display->model->meshes()) {
        EXPECT_EQ(entry.material, nullptr) << "the display projection is never mutated";
    }
}

TEST(BrepStudioKitTest, BrepOpenAndExportPreserveUtf8NamesAndSanitizePartMaterials)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const vn::sptr<const Body> body = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"盒体");
    ASSERT_NE(body, nullptr);
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String(u8"零件_主体"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String(u8"外壳 α");
    occurrences[0].target = part->id();
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String(u8"Cover甲");
    occurrences[1].target = part->id();
    occurrences[1].transform.element(0u, 3u) = 4.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"总装"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    const auto dir = std::filesystem::temp_directory_path() /
                     std::filesystem::path(std::u8string(u8"vine_brepstudio_编码链路"));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir, ignored);
    const auto step_path = dir / std::filesystem::path(std::u8string(u8"总装.step"));
    ASSERT_EQ(BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step_path), vn::io::IoError::Ok);
    ASSERT_TRUE(std::filesystem::exists(step_path));

    const BrepFileReadResult read = readBrepFile(step_path);
    ASSERT_TRUE(read.ok()) << read.reason.as_std_str();
    EXPECT_EQ(read.display_name.as_std_str(), vn::String(u8"总装.step").as_std_str());
    EXPECT_EQ(read.assembly->parts()[0]->name().as_std_str(), vn::String(u8"零件_主体").as_std_str());
    ASSERT_NE(read.assembly->definition(read.assembly->root()), nullptr);
    EXPECT_EQ(read.assembly->definition(read.assembly->root())->name().as_std_str(), vn::String(u8"总装").as_std_str());

    bool saw_root = false;
    bool saw_first = false;
    bool saw_second = false;
    for (const vn::models::Model::Node& node : read.display->model->nodes()) {
        saw_root   = saw_root || node.name.as_std_str() == "总装";
        saw_first  = saw_first || node.name.as_std_str() == "外壳 α";
        saw_second = saw_second || node.name.as_std_str() == "Cover甲";
    }
    EXPECT_TRUE(saw_root);
    EXPECT_TRUE(saw_first);
    EXPECT_TRUE(saw_second);

    MeshExportOptions per_part_options;
    per_part_options.material_mode = MeshExportMaterialMode::PerPart;

    // glTF: valid UTF-8 JSON keeps the Unicode node names; the companion follows the Unicode path.
    const auto gltf_path = dir / std::filesystem::path(std::u8string(u8"导出模型.gltf"));
    const auto gltf_data = dir / std::filesystem::path(std::u8string(u8"导出模型.gltf.data"));
    const MeshExportResult gltf_result =
      exportMesh(*read.assembly, *read.display, gltf_path, vn::meshio::MeshFormat::Gltf, false, per_part_options);
    ASSERT_TRUE(gltf_result.ok) << gltf_result.reason.as_std_str();
    EXPECT_TRUE(std::filesystem::exists(gltf_path));
    EXPECT_TRUE(std::filesystem::exists(gltf_data));
    EXPECT_FALSE(std::filesystem::exists(dir / std::filesystem::path(std::u8string(u8"导出模型.bin"))));
    {
        const std::string gltf = readFileBytes(gltf_path);
        EXPECT_TRUE(vn::isValidUtf8(gltf)) << "the glTF JSON stays well-formed UTF-8";
        EXPECT_NE(gltf.find("总装"), std::string::npos);
        EXPECT_NE(gltf.find("外壳 α"), std::string::npos);
        EXPECT_NE(gltf.find("Cover甲"), std::string::npos);
        EXPECT_NE(gltf.find("part_1_外壳_α"), std::string::npos);
        EXPECT_NE(gltf.find("part_2_Cover甲"), std::string::npos);
        EXPECT_NE(gltf.find("%E5%AF%BC%E5%87%BA%E6%A8%A1%E5%9E%8B.gltf.data"), std::string::npos)
          << "the companion URI is percent-encoded";
    }
    {
        vn::meshio::MeshLoader::Options loader_options;
        loader_options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
        vn::meshio::MeshLoader loader(loader_options);
        auto                   loaded = loader.load(gltf_path);
        ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
        bool saw_loaded_name = false;
        bool saw_first_material = false;
        bool saw_second_material = false;
        for (const vn::models::Model::Node& node : loaded.value()->nodes()) {
            saw_loaded_name = saw_loaded_name || node.name.as_std_str() == "外壳 α";
        }
        for (const vn::models::Model::Entry& entry : loaded.value()->meshes()) {
            if (entry.material != nullptr) {
                saw_first_material  = saw_first_material || entry.material->name().as_std_str() == "part_1_外壳_α";
                saw_second_material = saw_second_material || entry.material->name().as_std_str() == "part_2_Cover甲";
            }
        }
        EXPECT_TRUE(saw_loaded_name) << "the glTF loader reads the UTF-8 node name back";
        EXPECT_TRUE(saw_first_material);
        EXPECT_TRUE(saw_second_material);
    }

    // OBJ/MTL: the material names keep valid UTF-8 text from the part names and replace only unsafe ASCII bytes
    // (the space in "外壳 α" becomes '_'), so Chinese and mixed names stay readable across the flat MTL pair.
    const auto obj_path = dir / std::filesystem::path(std::u8string(u8"导出模型.obj"));
    const auto mtl_path = dir / std::filesystem::path(std::u8string(u8"导出模型.mtl"));
    const MeshExportResult obj_result =
      exportMesh(*read.assembly, *read.display, obj_path, vn::meshio::MeshFormat::Obj, false, per_part_options);
    ASSERT_TRUE(obj_result.ok) << obj_result.reason.as_std_str();
    {
        const std::string obj = readFileBytes(obj_path);
        const std::string mtl = readFileBytes(mtl_path);
        EXPECT_TRUE(vn::isValidUtf8(obj));
        EXPECT_TRUE(vn::isValidUtf8(mtl));
        EXPECT_NE(obj.find("usemtl part_1_外壳_α"), std::string::npos);
        EXPECT_NE(obj.find("usemtl part_2_Cover甲"), std::string::npos);
        EXPECT_NE(mtl.find("newmtl part_1_外壳_α"), std::string::npos);
        EXPECT_NE(mtl.find("newmtl part_2_Cover甲"), std::string::npos);

        vn::meshio::MeshLoader::Options loader_options;
        loader_options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
        vn::meshio::MeshLoader loader(loader_options);
        auto                   loaded_obj = loader.load(obj_path);
        ASSERT_TRUE(loaded_obj) << vn::io::ioErrorName(loaded_obj.error());
        bool saw_obj_material = false;
        for (const vn::models::Model::Entry& entry : loaded_obj.value()->meshes()) {
            saw_obj_material =
              saw_obj_material || (entry.material != nullptr && entry.material->name().as_std_str() == "part_1_外壳_α");
        }
        EXPECT_TRUE(saw_obj_material) << "the OBJ loader reads the UTF-8 MTL material name back";
    }

    std::filesystem::remove_all(dir, ignored);
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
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
    export_options.selection.bodies = { vn::brep::PlacedBody{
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
        vn::brep::ElementAddress{ vn::brep::PlacedBody{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
                                  vn::brep::ElementKind::Face, face_a },
        vn::brep::ElementAddress{ vn::brep::PlacedBody{ vn::brep::OccurrencePath({ OccurrenceId(2u) }), PartId(1u), BodyId(1u) },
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

TEST(BrepStudioKitTest, BuildMeshExportModelSelectedScopesCombineAdditively)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a solid projection needs the backend";
    }
    const vn::sptr<const Body> first  = boxBody(BodyId(1u), 2.0f, 2.0f, 2.0f, u8"first");
    const vn::sptr<const Body> second = boxBody(BodyId(2u), 2.0f, 2.0f, 2.0f, u8"second");
    ASSERT_NE(first.get(), nullptr);
    ASSERT_NE(second.get(), nullptr);
    const auto part = vn::make_shared<Part>(
      PartId(1u), vn::String::fromUtf8("two"), std::vector<vn::sptr<const Body>>{ first, second });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].target = part->id();
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    const vn::sptr<const Assembly> assembly = vn::make_shared<Assembly>(
      AssemblyId(1u), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
      std::vector<vn::sptr<const Part>>{ part });
    TessellationOptions options;
    options.edges = true;
    const auto display = tessellateToAssembly(*assembly, options);
    ASSERT_NE(display.get(), nullptr);

    const std::size_t whole_occurrence_triangles = faceTriangleCount(*display);
    ASSERT_EQ(whole_occurrence_triangles, 24u) << "two box bodies, twelve triangles each";
    const vn::rptr<const vn::brep::AssemblyBodyRecord> first_body =
      display->topology->body(PartId(1u), BodyId(1u));
    ASSERT_NE(first_body, nullptr);
    const vn::brep::ElementRecord& face_record = first_body->topology_map->face(0u);
    ASSERT_TRUE(face_record.span.has_value());
    const std::size_t face_triangles = face_record.span->count;
    const vn::brep::ElementId face_id = first->topology().element(vn::brep::ElementKind::Face, 0u);
    const vn::brep::PlacedBody owner_first{
      vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u)
    };
    const vn::brep::PlacedBody owner_second{
      vn::brep::OccurrencePath({ OccurrenceId(2u) }), PartId(1u), BodyId(1u)
    };

    MeshExportOptions export_options;
    export_options.scope = MeshExportScope::Selected;
    export_options.selection.occurrences = { vn::brep::OccurrencePath({ OccurrenceId(1u) }) };
    export_options.selection.faces = { vn::brep::ElementAddress{ owner_first, vn::brep::ElementKind::Face, face_id } };
    MeshExportModelResult result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.triangles, whole_occurrence_triangles)
      << "a selected occurrence keeps both bodies even beside a face selection on it";
    EXPECT_EQ(result.nodes, 2u);

    export_options.selection.faces = { vn::brep::ElementAddress{ owner_second, vn::brep::ElementKind::Face, face_id } };
    result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.triangles, whole_occurrence_triangles + face_triangles)
      << "a face on another occurrence adds only that face, not the whole other occurrence";
    EXPECT_EQ(result.nodes, 3u);

    export_options.selection.occurrences.clear();
    export_options.selection.bodies = { owner_second };
    export_options.selection.faces = { vn::brep::ElementAddress{ owner_second, vn::brep::ElementKind::Face, face_id } };
    result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.triangles, whole_occurrence_triangles / 2u)
      << "a selected body keeps its whole entry beside a face on it";
    EXPECT_EQ(result.nodes, 2u);

    const vn::brep::ElementId second_face_id = second->topology().element(vn::brep::ElementKind::Face, 0u);
    export_options.selection.faces = { vn::brep::ElementAddress{
      vn::brep::PlacedBody{ vn::brep::OccurrencePath({ OccurrenceId(2u) }), PartId(1u), BodyId(2u) },
      vn::brep::ElementKind::Face, second_face_id } };
    result = buildMeshExportModel(*assembly, *display, export_options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_EQ(result.triangles, whole_occurrence_triangles / 2u + face_triangles)
      << "a face on another body adds to the selected body";
    EXPECT_EQ(result.nodes, 2u);
}

TEST(BrepStudioKitTest, BuildMeshExportModelRefusesMismatchedSourceAndDisplay)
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
    EXPECT_TRUE(display->matches(*assembly));

    const auto part = assembly->parts().front();
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String::fromUtf8("renamed first");
    occurrences[0].target = part->id();
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String::fromUtf8("second");
    occurrences[1].target = part->id();
    occurrences[1].transform.element(0, 3) = 7.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String::fromUtf8("assembly"), std::move(occurrences));
    const vn::sptr<const Assembly> renamed = vn::make_shared<Assembly>(
      root->id(), std::vector<vn::sptr<const AssemblyDefinition>>{ root },
      std::vector<vn::sptr<const Part>>{ part });
    EXPECT_FALSE(display->matches(*renamed)) << "a renamed/moved occurrence cannot reuse the old display pair";
    const MeshExportModelResult result = buildMeshExportModel(*renamed, *display);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.reason.empty());
    EXPECT_EQ(result.model, nullptr);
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
      vn::brep::PlacedBody{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
      vn::brep::ElementKind::Edge, body->topology().element(vn::brep::ElementKind::Edge, 0u) } };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.faces = { vn::brep::ElementAddress{
      vn::brep::PlacedBody{ vn::brep::OccurrencePath({ OccurrenceId(1u) }), PartId(1u), BodyId(1u) },
      vn::brep::ElementKind::Face, vn::brep::ElementId(99999u) } };
    EXPECT_FALSE(buildMeshExportModel(*assembly, *display, export_options).ok);

    export_options.selection.faces.clear();
    export_options.selection.bodies = { vn::brep::PlacedBody{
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

TEST(BrepStudioKitTest, ExportMeshWritesPerPartMaterialsAsObjGroups)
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

    const std::filesystem::path per_part_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_per_part.obj";
    const std::filesystem::path per_part_mtl = per_part_path.parent_path() / "vine_brepstudio_export_per_part.mtl";
    const std::filesystem::path single_path =
      std::filesystem::temp_directory_path() / "vine_brepstudio_export_single.obj";
    const std::filesystem::path single_mtl = single_path.parent_path() / "vine_brepstudio_export_single.mtl";
    const auto remove_outputs = [&]() {
        std::error_code ignored;
        std::filesystem::remove(per_part_path, ignored);
        std::filesystem::remove(per_part_mtl, ignored);
        std::filesystem::remove(single_path, ignored);
        std::filesystem::remove(single_mtl, ignored);
    };
    remove_outputs();

    const auto read_text = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };

    MeshExportOptions per_part_options;
    per_part_options.material_mode = MeshExportMaterialMode::PerPart;
    const MeshExportResult per_part =
      exportMesh(*assembly, *display, per_part_path, vn::meshio::MeshFormat::Obj, false, per_part_options);
    ASSERT_TRUE(per_part.ok) << per_part.reason.as_std_str();
    const std::string obj = read_text(per_part_path);
    const std::string mtl = read_text(per_part_mtl);
    EXPECT_NE(obj.find("usemtl part_1_first"), std::string::npos);
    EXPECT_NE(obj.find("usemtl part_2_second"), std::string::npos);
    EXPECT_NE(mtl.find("newmtl part_1_first"), std::string::npos);
    EXPECT_NE(mtl.find("newmtl part_2_second"), std::string::npos);
    EXPECT_EQ(obj.find("usemtl $Material_0"), std::string::npos)
      << "the per-part export does not also bind the default material";

    const MeshExportResult single =
      exportMesh(*assembly, *display, single_path, vn::meshio::MeshFormat::Obj, false, MeshExportOptions{});
    ASSERT_TRUE(single.ok) << single.reason.as_std_str();
    const std::string single_obj = read_text(single_path);
    EXPECT_NE(single_obj.find("usemtl $Material_0"), std::string::npos)
      << "single mode keeps the material-less entries on the writer's default material";
    EXPECT_EQ(single_obj.find("usemtl part_"), std::string::npos);
    remove_outputs();
}

TEST(BrepStudioKitTest, ConvertBrepFileDefaultsFormatToOutputExtensionAndWritesMesh)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a B-rep conversion needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const TemporaryStepFile file(makeSharedPartAssemblyStep());
    const std::filesystem::path output =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_default.stl";
    std::error_code ignored;
    std::filesystem::remove(output, ignored);

    ConvertOptions options;
    options.input  = file.path();
    options.output = output;
    options.text   = true;
    EXPECT_EQ(resolveMeshFormat(options), vn::meshio::MeshFormat::Stl) << "the extension names the format";

    const ConvertResult result = convertBrepFile(options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_TRUE(std::filesystem::exists(output));
    EXPECT_GT(result.nodes, 0u);
    EXPECT_GT(result.triangles, 0u);

    std::ifstream stream(output, std::ios::binary);
    std::string   head(5, '\0');
    stream.read(head.data(), static_cast<std::streamsize>(head.size()));
    EXPECT_EQ(head, "solid") << "text encoding writes an ASCII STL";

    vn::meshio::MeshLoader::Options loader_options;
    loader_options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    vn::meshio::MeshLoader loader(loader_options);
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    EXPECT_EQ(loaded.value()->triangleCount(), result.triangles)
      << "the result counts placed triangles, matching the written mesh";
    std::filesystem::remove(output, ignored);
#endif
}

TEST(BrepStudioKitTest, ConvertBrepFileHonoursExplicitFormatAndResolvesUnknownExtension)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a B-rep conversion needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const TemporaryStepFile file(makeSharedPartAssemblyStep());
    const std::filesystem::path output =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_explicit.meshdata";
    std::error_code ignored;
    std::filesystem::remove(output, ignored);

    ConvertOptions options;
    options.input  = file.path();
    options.output = output;
    options.format = vn::meshio::MeshFormat::Obj;
    EXPECT_EQ(resolveMeshFormat(options), vn::meshio::MeshFormat::Obj)
      << "the explicit format wins over an unknown extension";

    options.output = std::filesystem::temp_directory_path() / "vine_brepstudio_convert_explicit.stl";
    EXPECT_EQ(resolveMeshFormat(options), vn::meshio::MeshFormat::Obj)
      << "the explicit format wins over a recognised extension too";
    options.output = output;

    const ConvertResult result = convertBrepFile(options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();
    EXPECT_TRUE(std::filesystem::exists(output));
    std::ifstream in(output, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("v "), std::string::npos) << "an OBJ writer emits vertices";
    EXPECT_NE(content.find("f "), std::string::npos) << "an OBJ writer emits faces";
    std::filesystem::remove(output, ignored);

    ConvertOptions unknown;
    unknown.input  = file.path();
    unknown.output = std::filesystem::temp_directory_path() / "vine_brepstudio_convert_unknown.meshdata";
    EXPECT_EQ(resolveMeshFormat(unknown), vn::meshio::MeshFormat::Unknown);
#endif
}

TEST(BrepStudioKitTest, ConvertBrepFileHonoursPerPartMaterialMode)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a B-rep conversion needs the backend";
    }
#if defined(VN_BREPSTUDIO_TEST_HAS_OCCT)
    const TemporaryStepFile file(makeSharedPartAssemblyStep());
    const std::filesystem::path output =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_parts.obj";
    const std::filesystem::path mtl = output.parent_path() / "vine_brepstudio_convert_parts.mtl";
    const auto remove_outputs = [&]() {
        std::error_code ignored;
        std::filesystem::remove(output, ignored);
        std::filesystem::remove(mtl, ignored);
    };
    remove_outputs();

    ConvertOptions options;
    options.input         = file.path();
    options.output        = output;
    options.format        = vn::meshio::MeshFormat::Obj;
    options.material_mode = MeshExportMaterialMode::PerPart;
    const ConvertResult result = convertBrepFile(options);
    ASSERT_TRUE(result.ok) << result.reason.as_std_str();

    std::ifstream obj_in(output, std::ios::binary);
    std::string   obj((std::istreambuf_iterator<char>(obj_in)), std::istreambuf_iterator<char>());
    std::ifstream mtl_in(mtl, std::ios::binary);
    std::string   mtl_text((std::istreambuf_iterator<char>(mtl_in)), std::istreambuf_iterator<char>());
    EXPECT_NE(obj.find("usemtl part_1_first"), std::string::npos);
    EXPECT_NE(obj.find("usemtl part_2_second"), std::string::npos);
    EXPECT_NE(mtl_text.find("newmtl part_1_first"), std::string::npos);
    EXPECT_NE(mtl_text.find("newmtl part_2_second"), std::string::npos);
    remove_outputs();
#endif
}

TEST(BrepStudioKitTest, ConvertBrepFileRefusesAStoppedRunBeforeWriting)
{
    const std::filesystem::path output =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_cancelled.stl";
    std::error_code ignored;
    std::filesystem::remove(output, ignored);

    std::stop_source stop_source;
    stop_source.request_stop();
    vn::progress::ProgressIndicator indicator(stop_source.get_token());
    vn::progress::ProgressRange   range = indicator.start();

    ConvertOptions options;
    options.input  = std::filesystem::temp_directory_path() / "vine_brepstudio_convert_cancelled.step";
    options.output = output;
    const ConvertResult result = convertBrepFile(options, std::move(range));
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.reason.as_std_str().find("cancelled"), std::string::npos) << result.reason.as_std_str();
    EXPECT_FALSE(std::filesystem::exists(output)) << "a stopped conversion writes nothing";
}

TEST(BrepStudioKitTest, ConvertBrepFileRefusesMissingPathsUnknownFormatAndUnreadableInput)
{
    ConvertOptions options;
    ConvertResult result = convertBrepFile(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.reason.empty());

    options.input = std::filesystem::temp_directory_path() / "vine_brepstudio_convert_in.step";
    result        = convertBrepFile(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.reason.empty());

    const std::filesystem::path unknown_output =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_unknown.meshdata";
    std::error_code ignored;
    std::filesystem::remove(unknown_output, ignored);
    options.output = unknown_output;
    result         = convertBrepFile(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.reason.empty());
    EXPECT_FALSE(std::filesystem::exists(unknown_output)) << "an unresolved format writes nothing";

    const std::filesystem::path missing_input =
      std::filesystem::temp_directory_path() / "vine_brepstudio_convert_missing.step";
    std::filesystem::remove(missing_input, ignored);
    options.input  = missing_input;
    options.output = std::filesystem::temp_directory_path() / "vine_brepstudio_convert_missing.stl";
    std::filesystem::remove(options.output, ignored);
    result = convertBrepFile(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.reason.empty());
    EXPECT_FALSE(std::filesystem::exists(options.output)) << "an unreadable input writes nothing";
}
