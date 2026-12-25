// The STEP format registration and its precision settings: Mesh Studio's "open a STEP file" half. The cases drive the
// same header-only helpers the plugin's load() and registerDocumentSurface() call, so the format table, the configured
// precision and the read path are exercised without loading the plugin.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <string>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/progress/ProgressRange.hpp>

#include <meshstudio/kit/ModelDocumentPayload.hpp>

#include "ModelDocument.hpp"
#include "ModelStepFormat.hpp"

namespace
{

/**
 * @brief Writes a sphere as a STEP file, or answers an empty path when this build has no B-rep backend.
 *
 * @param root   Directory the file is written into.
 * @param radius Sphere radius, in model units.
 * @return The written path, or an empty path when there is no backend or the export failed.
 */
std::filesystem::path writeSphereStep(const std::filesystem::path& root, const float radius = 2.0f)
{
    const std::filesystem::path            path  = root / "sphere.step";
    const vn::sptr<vn::models::BrepShape> solid = vn::brep::makeBrep(vn::models::Sphere(radius));
    if (solid == nullptr) {
        return {};
    }
    vn::brepio::BrepExporter exporter;
    if (exporter.exportAs(*solid, vn::brepio::BrepFormat::Step, path) != vn::io::IoError::Ok) {
        return {};
    }
    return path;
}

/**
 * @brief The triangles every mesh entry of @p model draws together.
 *
 * @param model Model to count; borrowed.
 * @return The summed triangle count over its triangle-mesh entries.
 */
std::size_t totalTriangles(const vn::models::Model& model)
{
    std::size_t triangles = 0;
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (const auto* mesh = vn::obj_cast<vn::models::TriangleMesh>(entry.mesh.get())) {
            triangles += mesh->triangleCount();
        }
    }
    return triangles;
}

/**
 * @brief A per-case scratch directory, removed when the case ends.
 */
class MeshStudioStepTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        std::random_device random;
        root_ = std::filesystem::temp_directory_path() /
                ("vine_meshstudio_step_" + std::to_string(random()) + "_" + std::to_string(random()));
        std::filesystem::create_directories(root_);
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    std::filesystem::path root_;
};

TEST_F(MeshStudioStepTest, ThePrecisionSettingsAreRegisteredWithBrepDefaults)
{
    vn::appfw::ConfigRegistry registry;
    ASSERT_TRUE(meshstudio::registerStepPrecision(registry));

    const vn::brep::TessellationOptions defaults;

    const vn::appfw::ConfigItem* deflection = registry.item(vn::String(meshstudio::kStepDeflectionKey));
    ASSERT_NE(deflection, nullptr);
    EXPECT_EQ(deflection->type(), vn::appfw::ConfigItemType::Double);
    ASSERT_TRUE(deflection->hasDefault());
    EXPECT_DOUBLE_EQ(deflection->defaultDouble(), defaults.deflection);
    ASSERT_TRUE(deflection->hasRange());
    EXPECT_GT(deflection->minDouble(), 0.0);

    const vn::appfw::ConfigItem* angle = registry.item(vn::String(meshstudio::kStepAngleKey));
    ASSERT_NE(angle, nullptr);
    EXPECT_EQ(angle->type(), vn::appfw::ConfigItemType::Double);
    ASSERT_TRUE(angle->hasDefault());
    EXPECT_DOUBLE_EQ(angle->defaultDouble(), defaults.angle);
    ASSERT_TRUE(angle->hasRange());
    EXPECT_GT(angle->minDouble(), 0.0);

    const vn::appfw::ConfigCategory* category = registry.category(vn::String(u8"meshstudio"));
    ASSERT_NE(category, nullptr);
    EXPECT_FALSE(category->label().empty());

    // A second registration (a plugin reload) keeps the items and answers true.
    EXPECT_TRUE(meshstudio::registerStepPrecision(registry));
}

TEST_F(MeshStudioStepTest, TheReaderUsesThePrecisionSetBeforeTheOpen)
{
    vn::appfw::ConfigManager    config;
    const auto                  format = meshstudio::stepFormatRegistration(&config);
    EXPECT_EQ(format.name, vn::String(u8"step"));
    ASSERT_EQ(format.extensions.size(), std::size_t{ 2 });
    EXPECT_EQ(format.extensions[0], vn::String(u8"stp"));
    EXPECT_EQ(format.extensions[1], vn::String(u8"step"));
    ASSERT_TRUE(static_cast<bool>(format.read));
    EXPECT_FALSE(static_cast<bool>(format.write)) << "a mesh model cannot be written back to a B-rep";

    const std::filesystem::path input = writeSphereStep(root_);
    if (input.empty()) {
        GTEST_SKIP() << "this build has no B-rep backend";
    }

    const auto open_with = [&](const double deflection, const double angle) -> std::size_t {
        // The Settings window writes these keys before the open; the reader reads them when the open starts.
        config.setDouble(vn::String(meshstudio::kStepDeflectionKey), deflection);
        config.setDouble(vn::String(meshstudio::kStepAngleKey), angle);

        std::unique_ptr<vn::Object> payload = format.read(vn::appfw::fileSource(input), vn::progress::ProgressRange{});
        const auto* model_payload = vn::obj_cast<meshstudio::kit::ModelDocumentPayload>(payload.get());
        EXPECT_NE(model_payload, nullptr);
        return model_payload != nullptr && model_payload->model != nullptr ? totalTriangles(*model_payload->model)
                                                                           : std::size_t{ 0 };
    };

    const std::size_t coarse = open_with(2.0, 2.0);
    const std::size_t fine   = open_with(0.02, 0.05);
    EXPECT_GT(coarse, std::size_t{ 0 });
    EXPECT_GT(fine, coarse) << "the values set before the open are the ones the reader uses";
}

TEST_F(MeshStudioStepTest, TheStepFormatRegistersForTheModelTypeAndResolvesByItsSuffixes)
{
    vn::appfw::DocumentManager         documents;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = meshstudio::ModelDocument::kTypeId;
    ASSERT_TRUE(documents.registerType(type));
    ASSERT_TRUE(documents.registerFormat(meshstudio::stepFormatRegistration(nullptr)));

    const auto by_name = documents.findFormat(vn::String(meshstudio::ModelDocument::kTypeId), vn::String(u8"step"));
    ASSERT_TRUE(by_name.has_value());
    EXPECT_TRUE(by_name->can_read);
    EXPECT_FALSE(by_name->can_write);
    EXPECT_TRUE(documents.readerForExtension(vn::String(u8"step")).has_value());
    EXPECT_TRUE(documents.readerForExtension(vn::String(u8"stp")).has_value());

    const auto reader = vn::appfw::DocumentFileFlow::readerForOpen(documents, vn::appfw::fileSource("part.STEP"),
                                                                   vn::String{}, vn::String{});
    ASSERT_TRUE(reader.has_value());
    EXPECT_EQ(reader->name, vn::String(u8"step"));
    EXPECT_EQ(reader->type_id, vn::String(meshstudio::ModelDocument::kTypeId));
}

TEST_F(MeshStudioStepTest, AReadStepModelCarriesChunksAndATopologyMap)
{
    const std::filesystem::path input = writeSphereStep(root_);
    if (input.empty()) {
        GTEST_SKIP() << "this build has no B-rep backend";
    }

    const auto                  format = meshstudio::stepFormatRegistration(nullptr);
    std::unique_ptr<vn::Object> payload = format.read(vn::appfw::fileSource(input), vn::progress::ProgressRange{});
    const auto* model_payload           = vn::obj_cast<meshstudio::kit::ModelDocumentPayload>(payload.get());
    ASSERT_NE(model_payload, nullptr);
    ASSERT_NE(model_payload->model.get(), nullptr);
    ASSERT_NE(model_payload->topology_map, nullptr);
    const vn::models::Model& model    = *model_payload->model;
    const vn::brep::TopologyMap& map  = *model_payload->topology_map;
    ASSERT_FALSE(model.meshes().empty());
    ASSERT_EQ(model.nodes().size(), 1u) << "one solid node over bounded chunk entries";
    const vn::models::Model::Node& solid = model.nodes()[model.root()];
    EXPECT_TRUE(solid.children.empty());
    EXPECT_EQ(solid.meshes.size(), model.meshes().size());
    EXPECT_GT(totalTriangles(model), std::size_t{ 0 });
    EXPECT_GT(map.faceCount(), std::size_t{ 0 });
    EXPECT_GT(map.edgeCount(), std::size_t{ 0 });

    bool saw_face_spans = false;
    for (std::uint32_t face = 0u; face < map.faceCount(); ++face) {
        saw_face_spans = saw_face_spans || map.face(face).span.has_value();
    }
    EXPECT_TRUE(saw_face_spans);

    // The product requests edges too: line chunks are present and are not counted as triangles or parts.
    std::size_t line_entries = 0u;
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (vn::obj_cast<vn::models::LineMesh>(entry.mesh.get()) != nullptr) {
            ++line_entries;
        }
    }
    EXPECT_GT(line_entries, 0u);
    if (model_payload->model != nullptr) {
        meshstudio::ModelDocument document(u8"sphere", model_payload->model, model_payload->topology_map);
        EXPECT_EQ(document.partCount(), 1u) << "chunk entries are not user-level parts";
        EXPECT_GT(document.triangleCount(), std::size_t{ 0 });
    }
}

} // namespace
