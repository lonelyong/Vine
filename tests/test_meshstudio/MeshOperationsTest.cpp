// The meshstudio kit: format conversion, simplification and normal generation. The cases link the
// product library the plugin's commands link (meshstudio::Kit), so the code the CLI and the GUI run is what
// these tests exercise - not a re-statement of it, and not a second compilation of the same header.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <stop_token>
#include <string>
#include <vector>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/progress/ProgressIndicator.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <meshstudio/kit/DeleteTrianglesOperation.hpp>
#include <meshstudio/kit/GenerateNormalsOperation.hpp>
#include <meshstudio/kit/MergeOperation.hpp>
#include <meshstudio/kit/Operations.hpp>
#include <meshstudio/kit/RenameNodeOperation.hpp>
#include <meshstudio/kit/SimplifyOperation.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "OperationDetail.hpp"

namespace
{

namespace kit = meshstudio::kit;

/**
 * @brief A per-case scratch directory, removed when the case ends.
 *
 * @details
 * - The operations are file-to-file, so every case needs real files. A unique directory per case keeps the
 *   cases independent when the suite runs in parallel.
 */
class MeshOperationsTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        std::random_device random;
        root_ = std::filesystem::temp_directory_path() / ("vine_meshstudio_" + std::to_string(random()) + "_" + std::to_string(random()));
        std::filesystem::create_directories(root_);
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    /**
     * @brief Writes the one-triangle OBJ the cases start from and returns its path.
     */
    std::filesystem::path writeTriangleObj() const
    {
        const std::filesystem::path path = root_ / "triangle.obj";
        std::ofstream               out(path);
        out << "v 0 0 0\n"
            << "v 1 0 0\n"
            << "v 0 1 0\n"
            << "f 1 2 3\n";
        return path;
    }

    /**
     * @brief Writes an OBJ grid of @p cells x @p cells quads (two triangles each) and returns its path.
     */
    std::filesystem::path writeGridObj(const std::size_t cells) const
    {
        const std::filesystem::path path = root_ / ("grid_" + std::to_string(cells) + ".obj");
        std::ofstream               out(path);
        for (std::size_t z = 0; z <= cells; ++z) {
            for (std::size_t x = 0; x <= cells; ++x) {
                out << "v " << x << " 0 " << z << "\n";
            }
        }
        const auto index = [cells](std::size_t x, std::size_t z) { return z * (cells + 1u) + x + 1u; };
        for (std::size_t z = 0; z < cells; ++z) {
            for (std::size_t x = 0; x < cells; ++x) {
                out << "f " << index(x, z) << " " << index(x, z + 1u) << " " << index(x + 1u, z) << "\n";
                out << "f " << index(x + 1u, z) << " " << index(x, z + 1u) << " " << index(x + 1u, z + 1u) << "\n";
            }
        }
        return path;
    }

    /**
     * @brief Writes a binary STL with @p facets (50 bytes each) and returns its path.
     *
     * A binary STL is a plain byte stream the loader reads through assimp's IO proxy, so it is the fixture that makes
     * the byte-level read observable: a few MB of real bytes that the proxy counts as it hands them to the parser.
     *
     * @param facets Number of triangles to write; 60 000 is about 3 MB.
     * @return The written path.
     */
    std::filesystem::path writeBinaryStl(const std::uint32_t facets) const
    {
        const std::filesystem::path path = root_ / "big.stl";
        std::ofstream               out(path, std::ios::binary);
        char                        header[80]{};
        out.write(header, sizeof header);
        out.write(reinterpret_cast<const char*>(&facets), sizeof facets);
        // One facet: 3 normal floats, 9 vertex floats (a unit triangle), then the attribute byte count.
        const float values[12] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
        const std::uint16_t attribute = 0;
        for (std::uint32_t facet = 0; facet < facets; ++facet) {
            out.write(reinterpret_cast<const char*>(values), sizeof values);
            out.write(reinterpret_cast<const char*>(&attribute), sizeof attribute);
        }
        return path;
    }

    /**
     * @brief Writes an OBJ of @p objects disconnected one-triangle objects and returns its path.
     *
     * One `o` per object makes assimp build one mesh per object, which is what gives the build stage more than one
     * step: a single-mesh format cannot show a per-mesh build being interrupted.
     *
     * @param objects Number of objects (and therefore meshes) to write.
     * @return The written path.
     */
    std::filesystem::path writeMultiObjectObj(const std::uint32_t objects) const
    {
        const std::filesystem::path path = root_ / "many.obj";
        std::ofstream               out(path);
        for (std::uint32_t object = 0; object < objects; ++object) {
            const std::uint32_t base = object * 3U + 1U;
            out << "o part" << object << '\n';
            out << "v 0 0 " << object << '\n'
                << "v 1 0 " << object << '\n'
                << "v 0 1 " << object << '\n';
            out << "f " << base << ' ' << base + 1U << ' ' << base + 2U << '\n';
        }
        return path;
    }

    std::filesystem::path root_;
};

TEST_F(MeshOperationsTest, ConvertsObjToAsciiStl)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "triangle.stl";

    kit::MeshFileOptions options;
    options.input  = input;
    options.output = output;
    options.text   = true;

    const kit::OperationResult result = kit::convert(options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(std::filesystem::exists(output));

    vn::meshio::MeshLoader loader(kit::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);
    EXPECT_EQ(loaded.value()->triangleCount(), 1u);
}

TEST_F(MeshOperationsTest, SimplifyFileWritesTheReducedMesh)
{
    // A 5x5-cell grid OBJ: 25 quads -> 50 triangles, so a halved result is unmistakably smaller.
    const std::filesystem::path input  = writeGridObj(5);
    const std::filesystem::path output = root_ / "grid.stl";

    kit::MeshFileOptions file;
    file.input  = input;
    file.output = output;
    file.text   = true;

    const kit::OperationResult result = kit::simplifyFile(file, kit::SimplifyOptions{ 0.5 });
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    vn::meshio::MeshLoader loader(kit::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);
    EXPECT_LT(loaded.value()->triangleCount(), 50u);
    EXPECT_GT(loaded.value()->triangleCount(), 0u);
}

TEST_F(MeshOperationsTest, GenerateNormalsFileWritesTheOutput)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "normals.stl";

    kit::MeshFileOptions file;
    file.input  = input;
    file.output = output;
    file.text   = true;

    const kit::OperationResult result = kit::generateNormalsFile(file, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth });
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(std::filesystem::exists(output));

    vn::meshio::MeshLoader loader(kit::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);
    EXPECT_EQ(loaded.value()->triangleCount(), 1u);
}

TEST_F(MeshOperationsTest, DefaultsTheFormatFromTheOutputExtension)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "copy.obj";

    kit::MeshFileOptions options;
    options.input  = input;
    options.output = output;
    // format stays Unknown on purpose: the extension decides.

    const kit::OperationResult result = kit::convert(options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    vn::meshio::MeshLoader loader(kit::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    EXPECT_EQ(loaded.value()->triangleCount(), 1u);
}

TEST_F(MeshOperationsTest, ResolvesTheFormatFromTheOptionOrTheExtension)
{
    kit::MeshFileOptions options;
    options.output = root_ / "copy.obj";
    EXPECT_EQ(kit::resolveFormat(options), vn::meshio::MeshFormat::Obj) << "the extension answers when --format is absent";

    options.format = vn::meshio::MeshFormat::Stl;
    EXPECT_EQ(kit::resolveFormat(options), vn::meshio::MeshFormat::Stl) << "the option wins over the extension";

    options.format = vn::meshio::MeshFormat::Unknown;
    options.output = root_ / "copy.nope";
    EXPECT_EQ(kit::resolveFormat(options), vn::meshio::MeshFormat::Unknown);
}

TEST_F(MeshOperationsTest, RefusesAnUnknownOutputFormat)
{
    kit::MeshFileOptions options;
    options.input  = writeTriangleObj();
    options.output = root_ / "triangle.nope";

    const kit::OperationResult result = kit::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, RefusesAMissingPath)
{
    kit::MeshFileOptions options;
    options.input = writeTriangleObj();
    // No output path.

    const kit::OperationResult result = kit::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, ReportsAnUnreadableInput)
{
    kit::MeshFileOptions options;
    options.input  = root_ / "does-not-exist.obj";
    options.output = root_ / "out.stl";

    const kit::OperationResult result = kit::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

namespace
{

/**
 * @brief Builds a `cells x cells` grid in the XZ plane as one indexed triangle mesh sold as a single-entry model.
 *
 * The winding is chosen so every face normal points at +Y: a normals case can then check a direction instead of
 * "some unit vector", which is what makes a swapped corner order visible.
 *
 * @param cells Cells per axis; the mesh has (cells + 1)² vertices and 2·cells² triangles.
 * @return The model, ready for the operations.
 */
vn::sptr<vn::models::Model> makePlaneModel(std::size_t cells)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();

    vn::models::Vec3fArray positions;
    positions.reserve((cells + 1u) * (cells + 1u));
    for (std::size_t z = 0; z <= cells; ++z) {
        for (std::size_t x = 0; x <= cells; ++x) {
            positions.emplace_back(static_cast<float>(x), 0.0f, static_cast<float>(z));
        }
    }

    const auto              index = [cells](std::size_t x, std::size_t z) { return static_cast<std::uint32_t>(z * (cells + 1u) + x); };
    vn::models::UInt32Array indices;
    indices.reserve(cells * cells * 6u);
    for (std::size_t z = 0; z < cells; ++z) {
        for (std::size_t x = 0; x < cells; ++x) {
            indices.insert(indices.end(), { index(x, z), index(x, z + 1u), index(x + 1u, z), index(x + 1u, z), index(x, z + 1u), index(x + 1u, z + 1u) });
        }
    }

    mesh->setPositions(std::move(positions));
    mesh->setIndices(std::move(indices));

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);
    return model;
}

/**
 * @brief The first mesh of a model, or nullptr when the model holds none.
 */
vn::models::Mesh* firstMesh(const vn::models::Model& model)
{
    if (model.meshes().empty()) {
        return nullptr;
    }
    return vn::obj_cast<vn::models::Mesh>(model.meshes().front().mesh.get());
}

} // namespace

TEST_F(MeshOperationsTest, SmoothNormalsPointOutOfThePlaneWithoutMovingTheCounts)
{
    auto model = makePlaneModel(4);
    ASSERT_NE(firstMesh(*model), nullptr);
    const std::size_t vertices  = firstMesh(*model)->vertexCount();
    const std::size_t triangles = firstMesh(*model)->triangleCount();
    ASSERT_EQ(triangles, 32u);

    kit::GenerateNormalsOptions options;
    options.shading                   = kit::NormalShading::Smooth;
    const kit::OperationResult result = kit::generateNormals(*model, options);

    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_TRUE(result.changed);
    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->normals().size(), vertices);
    EXPECT_EQ(mesh->vertexCount(), vertices) << "a smooth normal must not add a vertex";
    EXPECT_EQ(mesh->triangleCount(), triangles) << "a smooth normal must not change the faces";
    for (const auto& normal : mesh->normals()) {
        EXPECT_NEAR(normal.x, 0.0f, 1.0e-6f);
        EXPECT_NEAR(normal.y, 1.0f, 1.0e-6f);
        EXPECT_NEAR(normal.z, 0.0f, 1.0e-6f);
    }
}

TEST_F(MeshOperationsTest, FlatNormalsGiveEveryCornerItsOwnFaceNormal)
{
    auto model = makePlaneModel(2);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 8u);

    kit::GenerateNormalsOptions options;
    options.shading                   = kit::NormalShading::Flat;
    const kit::OperationResult result = kit::generateNormals(*model, options);

    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->vertexCount(), 8u * 3u) << "one vertex per corner is what makes a face normal expressible";
    EXPECT_FALSE(mesh->hasIndices());
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount());
    for (const auto& normal : mesh->normals()) {
        EXPECT_NEAR(normal.y, 1.0f, 1.0e-6f);
    }
}

TEST_F(MeshOperationsTest, SmoothNormalsJoinPerCornerVerticesAtTheSamePosition)
{
    // A folded pair of triangles in the loader's per-corner form: no indices, every face owns its corners.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                         vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 0, 0, 1 } });
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0u);

    kit::GenerateNormalsOptions   options;
    const kit::OperationResult    result = kit::generateNormals(*model, options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);
    const auto* smooth = firstMesh(*model);
    ASSERT_NE(smooth, nullptr);
    ASSERT_EQ(smooth->normals().size(), 6u);
    bool saw_mixed = false;
    for (const auto& normal : smooth->normals()) {
        if (normal.y > 0.5f && normal.z > 0.5f) {
            saw_mixed = true;
        }
    }
    EXPECT_TRUE(saw_mixed) << "corners at the shared edge smooth across their coincident positions";
}

TEST_F(MeshOperationsTest, SmoothNormalWeightingChangesTheVertexNormal)
{
    const auto normalWith = [](kit::NormalWeighting weighting) {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 4, 0, 0 }, vn::math::Vec3f{ 4, 0, 4 } });
        mesh->setIndices({ 0u, 1u, 2u, 0u, 3u, 4u });

        auto                    model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node node;
        node.meshes = { 0u };
        vn::models::Model::Entry entry;
        entry.mesh = std::move(mesh);
        model->setNodes({ std::move(node) });
        model->setMeshes({ std::move(entry) });
        model->setRoot(0u);

        kit::GenerateNormalsOptions options;
        options.shading   = kit::NormalShading::Smooth;
        options.weighting = weighting;
        const kit::OperationResult result = kit::generateNormals(*model, options);
        EXPECT_TRUE(result.ok) << result.message.as_std_str();
        return firstMesh(*model)->normals()[0];
    };

    const vn::math::Vec3f area    = normalWith(kit::NormalWeighting::Area);
    const vn::math::Vec3f angle   = normalWith(kit::NormalWeighting::Angle);
    const vn::math::Vec3f uniform = normalWith(kit::NormalWeighting::Uniform);

    // The big second face dominates by area, gives way to the 45-degree corner weight, and ties the small face
    // under equal weighting; all three therefore point somewhere distinct.
    EXPECT_NEAR(area.y, -0.998f, 1.0e-2f);
    EXPECT_NEAR(area.z, 0.062f, 1.0e-2f);
    EXPECT_NEAR(angle.y, -0.447f, 1.0e-2f);
    EXPECT_NEAR(angle.z, 0.894f, 1.0e-2f);
    EXPECT_NEAR(uniform.y, -0.707f, 1.0e-2f);
    EXPECT_NEAR(uniform.z, 0.707f, 1.0e-2f);
}

TEST_F(MeshOperationsTest, AutoNormalsSplitAtTheCreaseAngleAndStayStable)
{
    const auto makeFoldedModel = [] {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 0, 0, 1 } });
        // +Z and +Y normals meet at a right angle along the shared edge 0-1.
        mesh->setIndices({ 0u, 1u, 2u, 1u, 0u, 3u });
        auto                    model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node node;
        node.meshes = { 0u };
        vn::models::Model::Entry entry;
        entry.mesh = std::move(mesh);
        model->setNodes({ std::move(node) });
        model->setMeshes({ std::move(entry) });
        model->setRoot(0u);
        return model;
    };

    {
        auto model = makeFoldedModel();
        kit::GenerateNormalsOptions options;
        options.shading              = kit::NormalShading::Auto;
        options.crease_angle_degrees = 30.0;
        const kit::OperationResult result = kit::generateNormals(*model, options);
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        ASSERT_TRUE(result.changed);
        const auto* mesh = firstMesh(*model);
        ASSERT_NE(mesh, nullptr);
        EXPECT_EQ(mesh->normals().size(), 6u) << "a sharp crease splits the shared edge's vertices";
        for (const auto& normal : mesh->normals()) {
            EXPECT_TRUE((std::fabs(normal.z - 1.0f) < 1.0e-5f) || (std::fabs(normal.y - 1.0f) < 1.0e-5f))
              << "every corner keeps its own face normal";
        }
        const kit::OperationResult second = kit::generateNormals(*model, options);
        EXPECT_TRUE(second.ok);
        EXPECT_FALSE(second.changed) << "auto smoothing is idempotent";
    }
    {
        auto model = makeFoldedModel();
        kit::GenerateNormalsOptions options;
        options.shading              = kit::NormalShading::Auto;
        options.crease_angle_degrees = 100.0;
        const kit::OperationResult result = kit::generateNormals(*model, options);
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        ASSERT_TRUE(result.changed);
        const auto* mesh = firstMesh(*model);
        ASSERT_NE(mesh, nullptr);
        EXPECT_EQ(mesh->normals().size(), 4u) << "within the crease angle the shared edge keeps one vertex";
        const auto shared = mesh->normals()[0];
        EXPECT_NEAR(shared.y, 0.7071f, 1.0e-4f);
        EXPECT_NEAR(shared.z, 0.7071f, 1.0e-4f);
    }
    {
        // The same folded pair in per-corner form: shared geometric positions still connect across the crease.
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 0, 0, 1 } });
        auto                    model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node node;
        node.meshes = { 0u };
        vn::models::Model::Entry entry;
        entry.mesh = std::move(mesh);
        model->setNodes({ std::move(node) });
        model->setMeshes({ std::move(entry) });
        model->setRoot(0u);

        kit::GenerateNormalsOptions options;
        options.shading              = kit::NormalShading::Auto;
        options.crease_angle_degrees = 100.0;
        const kit::OperationResult result = kit::generateNormals(*model, options);
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        ASSERT_TRUE(result.changed);
        const auto* smooth = firstMesh(*model);
        ASSERT_NE(smooth, nullptr);
        EXPECT_EQ(smooth->normals().size(), 4u) << "coincident corners join when the faces fit the crease angle";
        const auto shared = smooth->normals()[0];
        EXPECT_NEAR(shared.y, 0.7071f, 1.0e-4f);
        EXPECT_NEAR(shared.z, 0.7071f, 1.0e-4f);
    }
}

TEST_F(MeshOperationsTest, NormalGenerationRefusesAModelWithoutFaces)
{
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = vn::make_shared<vn::models::TriangleMesh>(); // No positions, so no face either.
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    kit::GenerateNormalsOptions        options;
    const kit::OperationResult result = kit::generateNormals(*model, options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, SimplificationReducesTheTriangleCount)
{
    auto model = makePlaneModel(8);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 128u);

    kit::SimplifyOptions options;
    options.ratio                     = 0.5;
    const kit::OperationResult result = kit::simplify(*model, options);

    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed) << result.message.as_std_str();
    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_LT(mesh->triangleCount(), 128u);
    EXPECT_GT(mesh->triangleCount(), 0u);
    // Clustering moves vertices to the average of their cell, never outside the box the mesh already had.
    for (const auto& position : mesh->positions()) {
        EXPECT_GE(position.x, 0.0f);
        EXPECT_LE(position.x, 8.0f);
        EXPECT_GE(position.z, 0.0f);
        EXPECT_LE(position.z, 8.0f);
    }
}

TEST_F(MeshOperationsTest, SimplificationIsDeterministic)
{
    auto first  = makePlaneModel(6);
    auto second = makePlaneModel(6);

    kit::SimplifyOptions options;
    options.ratio = 0.4;

    ASSERT_TRUE(kit::simplify(*first, options).ok);
    ASSERT_TRUE(kit::simplify(*second, options).ok);
    EXPECT_EQ(firstMesh(*first)->triangleCount(), firstMesh(*second)->triangleCount());
    EXPECT_EQ(firstMesh(*first)->vertexCount(), firstMesh(*second)->vertexCount());
}

TEST_F(MeshOperationsTest, SimplificationKeepsTheNormalChannelTheSourceHad)
{
    auto model = makePlaneModel(8);

    kit::GenerateNormalsOptions normals;
    normals.shading = kit::NormalShading::Smooth;
    ASSERT_TRUE(kit::generateNormals(*model, normals).ok);

    kit::SimplifyOptions simplify_options;
    simplify_options.ratio            = 0.5;
    const kit::OperationResult result = kit::simplify(*model, simplify_options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount()) << "a reduced mesh whose source carried normals carries normals of its own triangles";
    for (const auto& normal : mesh->normals()) {
        EXPECT_NEAR(normal.y, 1.0f, 1.0e-5f);
    }
}

TEST_F(MeshOperationsTest, SimplificationRefusesARatioOutsideTheRange)
{
    auto       model = makePlaneModel(2);
    const auto mesh  = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);

    // The ends come from the kit's own definition, so a change to the domain moves this case with it.
    kit::SimplifyOptions at_lower;
    at_lower.ratio = kit::kMinimumTriangleRatio;
    EXPECT_FALSE(kit::simplify(*model, at_lower).ok) << "the lower end is exclusive: removing every triangle is no simplification";

    kit::SimplifyOptions above_upper;
    above_upper.ratio = kit::kMaximumTriangleRatio + 1.0;
    EXPECT_FALSE(kit::simplify(*model, above_upper).ok);

    EXPECT_EQ(firstMesh(*model)->triangleCount(), 8u) << "a refused call must leave the model alone";
}

TEST_F(MeshOperationsTest, SimplificationAdmitsTheUpperEndOfTheRange)
{
    auto model = makePlaneModel(2);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 8u);

    kit::SimplifyOptions options;
    options.ratio                     = kit::kMaximumTriangleRatio;
    const kit::OperationResult result = kit::simplify(*model, options);

    EXPECT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_FALSE(result.changed) << "keeping every triangle is a legal target that asks for no work";
    EXPECT_EQ(firstMesh(*model)->triangleCount(), 8u);
}

TEST_F(MeshOperationsTest, SimplificationOfATwoTriangleQuadChangesNothing)
{
    auto model = makePlaneModel(1);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 2u);

    kit::SimplifyOptions options;
    options.ratio                     = 0.5;
    const kit::OperationResult result = kit::simplify(*model, options);

    EXPECT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_FALSE(result.changed) << "a count this small cannot be halved; saying so is the honest answer";
    EXPECT_EQ(firstMesh(*model)->triangleCount(), 2u);
}

TEST_F(MeshOperationsTest, SimplificationCanLockTheBoundary)
{
    // Per-corner soup, the shape the loader produces: boundary detection must follow geometric edges, not indices.
    auto             mesh = vn::make_shared<vn::models::TriangleMesh>();
    vn::models::Vec3fArray positions;
    const auto pushVertex = [&positions](const std::size_t x, const std::size_t z) {
        positions.emplace_back(static_cast<float>(x), 0.0f, static_cast<float>(z));
    };
    for (std::size_t z = 0; z < 4u; ++z) {
        for (std::size_t x = 0; x < 4u; ++x) {
            pushVertex(x, z);
            pushVertex(x, z + 1u);
            pushVertex(x + 1u, z);
            pushVertex(x + 1u, z);
            pushVertex(x, z + 1u);
            pushVertex(x + 1u, z + 1u);
        }
    }
    mesh->setPositions(std::move(positions));
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0u);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 32u);

    kit::SimplifyOptions options;
    options.ratio    = 0.25;
    options.boundary = kit::SimplifyBoundary::Preserve;
    const kit::OperationResult result = kit::simplify(*model, options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed) << "interior cells still reduce while the boundary stays fixed";

    const auto* reduced = firstMesh(*model);
    ASSERT_NE(reduced, nullptr);
    EXPECT_LT(reduced->triangleCount(), 32u);
    const auto contains = [reduced](const float x, const float z) {
        for (const auto& position : reduced->positions()) {
            if (position.x == x && position.y == 0.0f && position.z == z) {
                return true;
            }
        }
        return false;
    };
    for (std::size_t cell = 0; cell <= 4u; ++cell) {
        const float coordinate = static_cast<float>(cell);
        EXPECT_TRUE(contains(coordinate, 0.0f));
        EXPECT_TRUE(contains(coordinate, 4.0f));
        EXPECT_TRUE(contains(0.0f, coordinate));
        EXPECT_TRUE(contains(4.0f, coordinate));
    }
}

TEST_F(MeshOperationsTest, SimplificationIgnoresUnreferencedVerticesAndCompactsTheResult)
{
    auto model = makePlaneModel(8);
    auto* source = vn::obj_cast<vn::models::TriangleMesh>(firstMesh(*model));
    ASSERT_NE(source, nullptr);
    const std::size_t before = source->triangleCount();

    // A stray vertex no triangle names must not stretch the clustering grid, steer a cell average or survive into
    // the reduced mesh.
    vn::models::Vec3fArray positions(source->positions().begin(), source->positions().end());
    positions.emplace_back(1.0e6f, 1.0e6f, 1.0e6f);
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions(std::move(positions));
    mesh->setIndices({ source->indices().begin(), source->indices().end() });
    mesh->setName(source->name());
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setMeshes({ std::move(entry) });

    const kit::OperationResult result = kit::simplify(*model, kit::SimplifyOptions{ 0.5 });
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed) << "the plane is still reducible when an unreferenced outlier is present";

    const vn::models::Mesh* reduced = firstMesh(*model);
    ASSERT_NE(reduced, nullptr);
    EXPECT_LT(reduced->triangleCount(), before);
    EXPECT_GT(reduced->triangleCount(), 0u);
    for (const vn::math::Vec3f& position : reduced->positions()) {
        EXPECT_GE(position.x, 0.0f);
        EXPECT_LE(position.x, 8.0f);
        EXPECT_GE(position.y, 0.0f);
        EXPECT_LE(position.y, 8.0f);
        EXPECT_GE(position.z, 0.0f);
        EXPECT_LE(position.z, 8.0f);
    }

    const kit::OperationResult compact = kit::compactVertices(*model);
    EXPECT_TRUE(compact.ok);
    EXPECT_FALSE(compact.changed) << "clustered output stores only the vertices surviving triangles reference";
}

TEST_F(MeshOperationsTest, GeneratingSmoothNormalsTwiceReportsNoChangeOnTheSecondRun)
{
    auto model = makePlaneModel(4);
    ASSERT_TRUE(kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth }).changed);
    const auto second = kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth });
    EXPECT_TRUE(second.ok);
    EXPECT_FALSE(second.changed) << "the normal channel already holds the computed smooth values";
    EXPECT_FALSE(second.message.empty());
}

TEST_F(MeshOperationsTest, GeneratingSmoothNormalsReplacesTheMeshInsteadOfMutatingASnapshot)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0.0f, 0.0f, 0.0f }, vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
                         vn::math::Vec3f{ 0.0f, 1.0f, 0.0f } });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setNormals({ vn::math::Vec3f{ 0.0f, 0.0f, -1.0f }, vn::math::Vec3f{ 0.0f, 0.0f, -1.0f },
                       vn::math::Vec3f{ 0.0f, 0.0f, -1.0f } });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const vn::sptr<vn::models::Mesh> snapshot = model->meshes().front().mesh;
    ASSERT_EQ(snapshot->normals().size(), 3u);
    ASSERT_NEAR(snapshot->normals()[0].z, -1.0f, 1.0e-6f);

    const kit::OperationResult result = kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth });
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);

    EXPECT_NE(model->meshes().front().mesh.get(), snapshot.get())
      << "a smooth normal edit must replace the mesh so a shallow undo snapshot keeps the old channel";
    ASSERT_EQ(snapshot->normals().size(), 3u);
    EXPECT_NEAR(snapshot->normals()[0].z, -1.0f, 1.0e-6f) << "the snapshot mesh must not be written through";
    ASSERT_EQ(model->meshes().front().mesh->normals().size(), 3u);
    EXPECT_NEAR(model->meshes().front().mesh->normals()[0].z, 1.0f, 1.0e-6f);
}

TEST(MeshOperationsSimplifyTest, ResolutionCandidatesClampToTheGridCapForHugeTargets)
{
    const auto normal = kit::detail::clusterResolutionCandidates(500000u);
    EXPECT_EQ(normal[0], 707u);
    EXPECT_EQ(normal[1], 708u);
    EXPECT_EQ(normal[2], 709u);

    // A target above the cap's capacity used to skip all candidates and fall back to resolution 2.
    const auto huge = kit::detail::clusterResolutionCandidates(20000000u);
    EXPECT_LE(huge[0], kit::detail::kMaxClusterResolution);
    EXPECT_EQ(huge[1], kit::detail::kMaxClusterResolution);
    EXPECT_EQ(huge[2], kit::detail::kMaxClusterResolution);
}

// 尺寸读数：节点变换要作用到叶子盒子上（"画出来的是多大"，不是"本地盒子叠在一起"）。
TEST(MeshOperationsBoundsTest, BoundsApplyTheNodeTransformsOnTheWayDown)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 2.0f, 0.0f }
    });
    mesh->setIndices({ 0u, 1u, 2u });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1U };
    vn::models::Model::Node shifted;
    shifted.name      = u8"shifted";
    shifted.transform = vn::math::translate<double>(10.0, 0.0, 0.0);
    shifted.meshes    = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root, shifted });
    model->setMeshes({ entry });
    model->setRoot(0U);

    const kit::ModelBounds bounds = kit::modelBounds(*model);
    ASSERT_FALSE(bounds.empty);
    EXPECT_DOUBLE_EQ(bounds.minimum.x, 10.0) << "the child's transform moved the mesh";
    EXPECT_DOUBLE_EQ(bounds.minimum.y, 0.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.x, 11.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.y, 2.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.z, 0.0);
    const vn::math::Vec3d size = bounds.size();
    EXPECT_DOUBLE_EQ(size.x, 1.0);
    EXPECT_DOUBLE_EQ(size.y, 2.0);
    EXPECT_DOUBLE_EQ(size.z, 0.0);
}

// 没有可画的顶点、节点不可达、或者节点引用成了环：空 / 不含它 / 不递归死循环。
TEST(MeshOperationsBoundsTest, BoundsIgnoreUnreferencedStoredVertices)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 2.0f, 0.0f },
      vn::math::Vec3f{ 100.0f, 100.0f, 100.0f }, // stored but no triangle names it
    });
    mesh->setIndices({ 0u, 1u, 2u });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root });
    model->setMeshes({ entry });
    model->setRoot(0U);

    const kit::ModelBounds bounds = kit::modelBounds(*model);
    ASSERT_FALSE(bounds.empty);
    EXPECT_DOUBLE_EQ(bounds.minimum.x, 0.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.x, 1.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.y, 2.0);
    EXPECT_DOUBLE_EQ(bounds.maximum.z, 0.0);
}

TEST(MeshOperationsBoundsTest, BoundsAreEmptyWhenNothingIsDrawnAndSurviveACycle)
{
    kit::ModelBounds empty = kit::modelBounds(vn::models::Model{});
    EXPECT_TRUE(empty.empty);
    EXPECT_DOUBLE_EQ(empty.size().x, 0.0);

    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 1.0f, 0.0f }
    });
    mesh->setIndices({ 0u, 1u, 2u });

    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 0U }; // 指回自己：环，第二次访问必须剪断
    vn::models::Model::Node unreachable;
    unreachable.name   = u8"unreachable";
    unreachable.meshes = { 0U }; // 根引用不到它：它不进读数
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    model->setNodes({ root, unreachable });
    model->setMeshes({ entry });
    model->setRoot(0U);

    const kit::ModelBounds bounds = kit::modelBounds(*model);
    EXPECT_TRUE(bounds.empty) << "根没有画东西，引用不到的子树不计入，环也不展开";
}

TEST(MeshOperationsVocabularyTest, TheFormatChoicesAreTheExporterVocabulary)
{
    const auto names = kit::formatNames();
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"stl")), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"obj")), names.end());
    EXPECT_EQ(names.size(), vn::meshio::allFormats().size()) << "the choices ARE meshio's table, not a range of its enum";

    for (const vn::String& name : names) {
        const auto format = kit::formatFromName(name);
        EXPECT_NE(format, vn::meshio::MeshFormat::Unknown) << name.as_std_str();
        EXPECT_STREQ(vn::meshio::formatName(format), name.as_std_str().c_str());
    }
    EXPECT_EQ(kit::formatFromName(vn::String(u8"nope")), vn::meshio::MeshFormat::Unknown);
}

TEST(MeshOperationsVocabularyTest, OptionTokensRoundTripToTheirEnums)
{
    EXPECT_EQ(kit::simplifyBoundaryFromName(vn::String(u8"preserve")), kit::SimplifyBoundary::Preserve);
    EXPECT_EQ(kit::simplifyBoundaryFromName(vn::String(u8"free")), kit::SimplifyBoundary::Free);
    EXPECT_FALSE(kit::simplifyBoundaryFromName(vn::String(u8"nope")).has_value());
    EXPECT_EQ(kit::normalShadingFromName(vn::String(u8"auto")), kit::NormalShading::Auto);
    EXPECT_EQ(kit::normalShadingFromName(vn::String(u8"flat")), kit::NormalShading::Flat);
    EXPECT_EQ(kit::normalShadingFromName(vn::String(u8"smooth")), kit::NormalShading::Smooth);
    EXPECT_FALSE(kit::normalShadingFromName(vn::String(u8"nope")).has_value());
    EXPECT_EQ(kit::normalWeightingFromName(vn::String(u8"angle")), kit::NormalWeighting::Angle);
    EXPECT_EQ(kit::normalWeightingFromName(vn::String(u8"uniform")), kit::NormalWeighting::Uniform);
    EXPECT_EQ(kit::normalWeightingFromName(vn::String(u8"area")), kit::NormalWeighting::Area);
    EXPECT_FALSE(kit::normalWeightingFromName(vn::String(u8"nope")).has_value());
    EXPECT_EQ(kit::weldSeamFromName(vn::String(u8"merge")), kit::WeldSeamMode::Merge);
    EXPECT_EQ(kit::weldSeamFromName(vn::String(u8"preserve")), kit::WeldSeamMode::Preserve);
    EXPECT_FALSE(kit::weldSeamFromName(vn::String(u8"nope")).has_value());

    for (const kit::SimplifyBoundary value : { kit::SimplifyBoundary::Free, kit::SimplifyBoundary::Preserve }) {
        EXPECT_EQ(kit::simplifyBoundaryFromName(kit::simplifyBoundaryName(value)), value);
    }
    for (const kit::NormalShading value : { kit::NormalShading::Smooth, kit::NormalShading::Auto, kit::NormalShading::Flat }) {
        EXPECT_EQ(kit::normalShadingFromName(kit::normalShadingName(value)), value);
    }
    for (const kit::NormalWeighting value : { kit::NormalWeighting::Area, kit::NormalWeighting::Angle, kit::NormalWeighting::Uniform }) {
        EXPECT_EQ(kit::normalWeightingFromName(kit::normalWeightingName(value)), value);
    }
    for (const kit::WeldSeamMode value : { kit::WeldSeamMode::Preserve, kit::WeldSeamMode::Merge }) {
        EXPECT_EQ(kit::weldSeamFromName(kit::weldSeamName(value)), value);
    }
    EXPECT_EQ(kit::simplifyBoundaryNames().size(), 2u);
    EXPECT_EQ(kit::normalShadingNames().size(), 3u);
    EXPECT_EQ(kit::normalWeightingNames().size(), 3u);
    EXPECT_EQ(kit::weldSeamNames().size(), 2u);
}

namespace
{

/// A triangle mesh with `triangles` separate triangles, each with its own three vertices.
vn::sptr<vn::models::TriangleMesh> makeTriangleSoup(std::size_t triangles, const char8_t* name = u8"")
{
    auto                   mesh = vn::make_shared<vn::models::TriangleMesh>();
    vn::models::Vec3fArray positions;
    vn::models::UInt32Array indices;
    for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
        const auto base = static_cast<float>(triangle * 2u);
        positions.emplace_back(base, 0.0f, 0.0f);
        positions.emplace_back(base + 1.0f, 0.0f, 0.0f);
        positions.emplace_back(base, 1.0f, 0.0f);
        indices.push_back(static_cast<std::uint32_t>(triangle * 3u));
        indices.push_back(static_cast<std::uint32_t>(triangle * 3u + 1u));
        indices.push_back(static_cast<std::uint32_t>(triangle * 3u + 2u));
    }
    mesh->setPositions(std::move(positions));
    mesh->setIndices(std::move(indices));
    if (name != nullptr) {
        mesh->setName(vn::String(name));
    }
    return mesh;
}

/// A model whose root draws one entry with `triangles` triangles.
vn::sptr<vn::models::Model> makeSoupModel(std::size_t triangles)
{
    vn::models::Model::Node root;
    root.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleSoup(triangles);
    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ std::move(root) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);
    return model;
}

} // namespace

TEST(MeshOperationsEditTest, DeletingTrianglesKeepsTheSurvivorsAndSharesTheVertices)
{
    auto model = makeSoupModel(5);
    const std::array<kit::TriangleRef, 3> triangles{{{ 0U, 0U }, { 0U, 2U }, { 0U, 4U }}};

    const kit::OperationResult result = kit::deleteTriangles(*model, triangles);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);

    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->triangleCount(), 2u);
    EXPECT_EQ(mesh->vertexCount(), 15u) << "a delete keeps the vertices and replaces only the index stream";

    const auto first = mesh->triangleAt(0u);
    ASSERT_TRUE(first);
    EXPECT_EQ((*first)[0], 3u);
    EXPECT_EQ((*first)[1], 4u);
    EXPECT_EQ((*first)[2], 5u);
    const auto second = mesh->triangleAt(1u);
    ASSERT_TRUE(second);
    EXPECT_EQ((*second)[0], 9u);
    EXPECT_EQ((*second)[1], 10u);
    EXPECT_EQ((*second)[2], 11u);
}

TEST(MeshOperationsEditTest, DeletingEveryTriangleOfAnEntryPrunesItAndRemapsTheReferences)
{
    vn::models::Model::Node root;
    root.meshes = { 0U, 1U };
    vn::models::Model::Entry first;
    first.mesh = makeTriangleSoup(1u, u8"first");
    vn::models::Model::Entry second;
    second.mesh = makeTriangleSoup(3u, u8"second");
    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ std::move(root) });
    model->setMeshes({ std::move(first), std::move(second) });
    model->setRoot(0U);

    const std::array<kit::TriangleRef, 1> triangles{{{ 0U, 0U }}}; // the only triangle of entry 0
    const kit::OperationResult            result = kit::deleteTriangles(*model, triangles);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);

    ASSERT_EQ(model->meshes().size(), 1u) << "an entry whose last triangle went is pruned";
    EXPECT_EQ(model->nodes()[0].meshes, std::vector<std::uint32_t>{ 0U }) << "the node reference was remapped";
    EXPECT_EQ(model->meshes()[0].mesh->name(), vn::String(u8"second"));
}

TEST(MeshOperationsEditTest, DeletingFromAQuadMeshNormalizesItToTriangles)
{
    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 1.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 1.0f, 0.0f }
    });
    quad->setIndices({ 0u, 1u, 2u, 3u });

    vn::models::Model::Node root;
    root.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = quad;
    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ std::move(root) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const std::array<kit::TriangleRef, 1> triangles{{{ 0U, 0U }}};
    const kit::OperationResult            result = kit::deleteTriangles(*model, triangles);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_NE(dynamic_cast<const vn::models::TriangleMesh*>(mesh), nullptr) << "a face edit normalizes the layout";
    ASSERT_EQ(mesh->triangleCount(), 1u);
    const auto corners = mesh->triangleAt(0u);
    ASSERT_TRUE(corners);
    EXPECT_EQ((*corners)[0], 0u) << "the quad's second triangle survives (0, 2, 3)";
    EXPECT_EQ((*corners)[1], 2u);
    EXPECT_EQ((*corners)[2], 3u);
}

TEST(MeshOperationsEditTest, MergingTheWholeModelBakesTheTransformsAndGroupsByMaterial)
{
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node left;
    left.transform = vn::math::translate<double>(2.0, 0.0, 0.0);
    left.meshes    = { 0U };
    vn::models::Model::Node top;
    top.transform = vn::math::translate<double>(0.0, 3.0, 0.0);
    top.meshes    = { 1U };

    vn::models::Model::Entry first;
    first.mesh     = makeTriangleSoup(1u, u8"left");
    first.material = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f));
    vn::models::Model::Entry second;
    second.mesh     = makeTriangleSoup(1u, u8"top");
    second.material = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(0.0f, 1.0f, 0.0f, 1.0f));

    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, left, top });
    model->setMeshes({ std::move(first), std::move(second) });
    model->setRoot(0U);

    const kit::ModelBounds before = kit::modelBounds(*model);
    const kit::MergeResult merged = kit::mergeNodes(*model, std::span<const std::uint32_t>{}, kit::MergeOptions{ kit::MergeScope::Model });
    ASSERT_TRUE(merged.result.ok) << merged.result.message.as_std_str();
    ASSERT_TRUE(merged.result.changed);

    EXPECT_EQ(model->root(), merged.node) << "merging the root makes the merged node the root";
    ASSERT_EQ(model->nodes().size(), 1u);
    ASSERT_EQ(model->meshes().size(), 2u) << "one entry per material identity";

    std::size_t triangles = 0;
    for (const vn::models::Model::Entry& entry : model->meshes()) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        ASSERT_NE(mesh, nullptr);
        triangles += mesh->triangleCount();
        EXPECT_TRUE(entry.material != nullptr);
    }
    EXPECT_EQ(triangles, 2u);

    const kit::ModelBounds after = kit::modelBounds(*model);
    ASSERT_FALSE(after.empty);
    EXPECT_NEAR(after.minimum.x, before.minimum.x, 1.0e-5);
    EXPECT_NEAR(after.minimum.y, before.minimum.y, 1.0e-5);
    EXPECT_NEAR(after.maximum.x, before.maximum.x, 1.0e-5);
    EXPECT_NEAR(after.maximum.y, before.maximum.y, 1.0e-5);
}

TEST(MeshOperationsEditTest, MergingOnePartKeepsTheOtherAndAnEntryTheyShare)
{
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node selected;
    selected.transform = vn::math::translate<double>(2.0, 0.0, 0.0);
    selected.meshes    = { 0U };
    vn::models::Model::Node untouched;
    untouched.meshes = { 0U }; // the SAME entry: editing one placement must not remove the other

    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleSoup(1u, u8"shared");

    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, selected, untouched });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const std::uint32_t   roots[] = { 1U };
    const kit::MergeResult merged  = kit::mergeNodes(*model, std::span<const std::uint32_t>{ roots, 1u }, kit::MergeOptions{ kit::MergeScope::Selection });
    ASSERT_TRUE(merged.result.ok) << merged.result.message.as_std_str();
    ASSERT_TRUE(merged.result.changed);

    ASSERT_EQ(model->meshes().size(), 2u) << "the shared entry stays for the unselected placement; the merged copy is new";
    ASSERT_EQ(model->nodes().size(), 3u) << "root + untouched node + merged node";

    // The untouched node still draws the original entry (now index 0); the merged node draws the new one (index 1).
    const vn::models::Model::Node& untouched_after = model->nodes()[1];
    ASSERT_EQ(untouched_after.meshes.size(), 1u);
    EXPECT_EQ(untouched_after.meshes[0], 0u);
    const vn::models::Model::Node& merged_after = model->nodes()[merged.node];
    ASSERT_EQ(merged_after.meshes.size(), 1u);
    EXPECT_EQ(merged_after.meshes[0], 1u);
}

TEST(MeshOperationsEditTest, MergingTheWholeModelBakesEveryPlacementOfASharedNode)
{
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node left;
    left.transform = vn::math::translate<double>(-5.0, 0.0, 0.0);
    left.children  = { 3U };
    vn::models::Model::Node right;
    right.transform = vn::math::translate<double>(5.0, 0.0, 0.0);
    right.children  = { 3U };
    vn::models::Model::Node shared;
    shared.meshes = { 0U };

    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleSoup(1u, u8"shared");
    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, left, right, shared });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const kit::MergeResult merged =
      kit::mergeNodes(*model, std::span<const std::uint32_t>{}, kit::MergeOptions{ kit::MergeScope::Model });
    ASSERT_TRUE(merged.result.ok) << merged.result.message.as_std_str();
    ASSERT_TRUE(merged.result.changed);

    ASSERT_EQ(model->nodes().size(), 1u);
    ASSERT_EQ(model->meshes().size(), 1u);
    const auto* mesh = vn::obj_cast<vn::models::Mesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->triangleCount(), 2u) << "a node referenced by two parents contributes one placement per parent";

    const kit::ModelBounds bounds = kit::modelBounds(*model);
    ASSERT_FALSE(bounds.empty);
    EXPECT_NEAR(bounds.minimum.x, -5.0, 1.0e-6);
    EXPECT_NEAR(bounds.maximum.x, 6.0, 1.0e-6) << "both placements are baked at their parent's transform";
}

TEST(MeshOperationsEditTest, MergingRefusesASelectionThatSharesANodeWithAnOutsidePart)
{
    // root -> A(1), B(2); both A and B draw node 3. Merging A would delete node 3 from B as well.
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node a;
    a.children = { 3U };
    vn::models::Model::Node b;
    b.children = { 3U };
    vn::models::Model::Node shared;
    shared.meshes = { 0U };

    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleSoup(1u);

    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, a, b, shared });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const std::uint32_t   roots[] = { 1U };
    const kit::MergeResult merged  = kit::mergeNodes(*model, std::span<const std::uint32_t>{ roots, 1u }, kit::MergeOptions{ kit::MergeScope::Selection });
    EXPECT_FALSE(merged.result.ok) << "removing the shared node would remove the outside placement too";
    EXPECT_FALSE(merged.result.message.empty());
    EXPECT_EQ(model->nodes().size(), 4u) << "a refusal leaves the model alone";
}

TEST(MeshOperationsEditTest, MergingRefusesASelectedRootDrawnFromMoreThanOneParent)
{
    // The selected node 3 itself is drawn under both A(1) and B(2): baking one placement and removing the node
    // would silently lose the other.
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node a;
    a.children = { 3U };
    vn::models::Model::Node b;
    b.children = { 3U };
    vn::models::Model::Node shared;
    shared.meshes = { 0U };

    vn::models::Model::Entry entry;
    entry.mesh = makeTriangleSoup(1u);

    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, a, b, shared });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    const std::uint32_t   roots[] = { 3U };
    const kit::MergeResult merged  = kit::mergeNodes(*model, std::span<const std::uint32_t>{ roots, 1u }, kit::MergeOptions{ kit::MergeScope::Selection });
    EXPECT_FALSE(merged.result.ok);
    EXPECT_FALSE(merged.result.message.empty());
    EXPECT_EQ(model->nodes().size(), 4u) << "a refusal leaves the model alone";
}

TEST(MeshOperationsOperationTest, AnOperationRunsTheSameAlgorithmItsFunctionRuns)
{
    auto by_function  = makePlaneModel(8);
    auto by_operation = makePlaneModel(8);

    kit::SimplifyOptions options;
    options.ratio = 0.5;
    ASSERT_TRUE(kit::simplify(*by_function, options).ok);

    kit::SimplifyOperation operation(options);
    EXPECT_EQ(operation.name(), vn::String(u8"simplify"));
    EXPECT_DOUBLE_EQ(operation.ratio(), 0.5);
    EXPECT_DOUBLE_EQ(operation.options().ratio, 0.5);
    operation.setRatio(0.4);
    EXPECT_DOUBLE_EQ(operation.options().ratio, 0.4);
    operation.setRatio(0.5);

    const kit::OperationResult result = operation.apply(*by_operation);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);
    EXPECT_EQ(firstMesh(*by_operation)->triangleCount(), firstMesh(*by_function)->triangleCount());
}

TEST(MeshOperationsOperationTest, ANormalsOperationKeepsItsSettingBetweenRuns)
{
    kit::GenerateNormalsOperation operation;
    EXPECT_TRUE(operation.isSmooth());
    operation.setSmooth(false);
    EXPECT_EQ(operation.options().shading, kit::NormalShading::Flat);

    auto model = makePlaneModel(2);
    ASSERT_TRUE(operation.apply(*model).ok);
    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->vertexCount(), 8u * 3u) << "flat mode is the setting the operation carried";
}

TEST(MeshOperationsOperationTest, ADeleteOperationKeepsTheReferencesAfterTheCallerDropsThem)
{
    auto model = makeSoupModel(5);

    kit::DeleteTrianglesOperation operation;
    {
        std::vector<kit::TriangleRef> transient{ { 0U, 0U }, { 0U, 2U }, { 0U, 4U } };
        operation.setTriangles(transient);
    } // The vector is gone; the operation must hold the references it copied.

    ASSERT_EQ(operation.triangles().size(), 3u);
    const kit::OperationResult result = operation.apply(*model);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);
    EXPECT_EQ(firstMesh(*model)->triangleCount(), 2u);
}

TEST(MeshOperationsOperationTest, AMergeOperationAppliesTheScopeItCarries)
{
    vn::models::Model::Node root;
    root.children = { 1U, 2U };
    vn::models::Model::Node left;
    left.transform = vn::math::translate<double>(2.0, 0.0, 0.0);
    left.meshes    = { 0U };
    vn::models::Model::Node right;
    right.meshes = { 1U };

    vn::models::Model::Entry first;
    first.mesh = makeTriangleSoup(1u, u8"left");
    vn::models::Model::Entry second;
    second.mesh = makeTriangleSoup(1u, u8"right");

    auto model = vn::make_shared<vn::models::Model>();
    model->setNodes({ root, left, right });
    model->setMeshes({ std::move(first), std::move(second) });
    model->setRoot(0U);

    kit::MergeOperation operation;
    EXPECT_EQ(operation.scope(), kit::MergeScope::Model);
    const kit::OperationResult result = operation.apply(*model);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(result.changed);
    EXPECT_EQ(model->nodes().size(), 1u) << "the whole model is one node after a Model-scope merge";
}

TEST(MeshOperationsOperationTest, RunOperationsAppliesEveryStepInOrderAndReportsTheSummedChange)
{
    auto model = makePlaneModel(8);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 128u);

    kit::SimplifyOperation                     simplify(kit::SimplifyOptions{ 0.5 });
    kit::GenerateNormalsOperation              normals(kit::GenerateNormalsOptions{ kit::NormalShading::Smooth });
    const std::array<const kit::Operation*, 2> chain{ &simplify, &normals };

    const kit::OperationResult result = kit::runOperations(*model, chain);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_TRUE(result.changed);

    const vn::models::Mesh* mesh = firstMesh(*model);
    ASSERT_NE(mesh, nullptr);
    EXPECT_LT(mesh->triangleCount(), 128u) << "simplify ran first";
    ASSERT_EQ(mesh->normals().size(), mesh->vertexCount()) << "the normals step ran against the reduced mesh";
}

TEST(MeshOperationsOperationTest, RunOperationsStopsAtTheFirstRefusalAndNamesTheStep)
{
    auto model = makePlaneModel(4);
    const std::size_t before = firstMesh(*model)->triangleCount();

    kit::SimplifyOperation                     bad(kit::SimplifyOptions{ 2.0 });
    kit::GenerateNormalsOperation              normals;
    const std::array<const kit::Operation*, 2> chain{ &bad, &normals };

    const kit::OperationResult result = kit::runOperations(*model, chain);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.changed);
    EXPECT_NE(result.message.as_std_str().find("simplify"), std::string::npos) << result.message.as_std_str();
    EXPECT_TRUE(firstMesh(*model)->normals().empty()) << "the step after the refusal must not run";
    EXPECT_EQ(firstMesh(*model)->triangleCount(), before);
}

TEST(MeshOperationsOperationTest, AnEmptyOperationListIsAnUnchangedSuccess)
{
    auto                       model  = makePlaneModel(2);
    const kit::OperationResult result = kit::runOperations(*model, std::span<const kit::Operation*>{});
    EXPECT_TRUE(result.ok);
    EXPECT_FALSE(result.changed);
    EXPECT_TRUE(result.message.empty());
}

TEST(MeshOperationsEditTest, MergingOneIsolatedPartIsANoOp)
{
    auto model = makeSoupModel(1u);
    const kit::MergeResult merged = kit::mergeNodes(*model, std::span<const std::uint32_t>{}, kit::MergeOptions{ kit::MergeScope::Model });
    ASSERT_TRUE(merged.result.ok) << merged.result.message.as_std_str();
    EXPECT_FALSE(merged.result.changed);
    EXPECT_EQ(merged.node, 0u);
    EXPECT_EQ(model->nodes().size(), 1u);
}

// ---------------------------------------------------------------------------------------------------------------
// The progress / cancellation seam (vn::progress::ProgressRange): what a LongRunning command hands a kit algorithm,
// and what the algorithm must do with it. These cases link the same library the commands link, and observe through a
// real ProgressIndicator - the same position/stop vocabulary the ambient host uses.
// ---------------------------------------------------------------------------------------------------------------

/**
 * @brief A real progress indicator plus the trace of positions it announced.
 *
 * @details
 * - The indicator coalesces announcements to whole percent steps, so recording `position()` from its callback is what
 *   a presenter sees - not every intermediate value the kit computed.
 * - A case can ask it to request a stop on the first announcement, which is how the cancellation cases stop a run
 *   mid-flight without a second thread.
 */
class ProgressTrace {
  public:
    ProgressTrace()
      : indicator_(source_.get_token())
    {
        indicator_.setPositionCallback([this] {
            const double position = indicator_.position();
            positions_.push_back(position);
            if (stop_on_first_ || (stop_at_ && position >= *stop_at_)) {
                source_.request_stop();
            }
        });
    }

    /**
     * @brief Starts a new run and drops what the reset itself announced.
     *
     * @return The root range covering [0, 1] for the new run.
     */
    vn::progress::ProgressRange start()
    {
        vn::progress::ProgressRange root = indicator_.start();
        positions_.clear();
        return root;
    }

    /// Requests a stop on the first position the indicator announces.
    void stopOnFirstReport()
    {
        stop_on_first_ = true;
    }

    /// Requests a stop on the first announcement at or past @p position.
    void stopAt(const double position)
    {
        stop_at_ = position;
    }

    /// The run's cancellation source.
    std::stop_source& source() noexcept
    {
        return source_;
    }

    /// The positions announced by the callback, in order.
    const std::vector<double>& positions() const noexcept
    {
        return positions_;
    }

  private:
    std::stop_source                source_;                // Produces the token the indicator observes.
    vn::progress::ProgressIndicator indicator_;             // Announces positions; the callback records them.
    std::vector<double>             positions_;             // Positions in announcement order.
    bool                            stop_on_first_{ false }; // Requests a stop on the first announcement.
    std::optional<double>           stop_at_;               // Requests a stop when this position is reached.
};

TEST(MeshOperationsContextTest, SimplifyReportsAMonotonicFractionThatReachesOne)
{
    auto              model  = makePlaneModel(32);
    const std::size_t before = firstMesh(*model)->triangleCount();

    ProgressTrace              trace;
    const kit::OperationResult result = kit::simplify(*model, kit::SimplifyOptions{ 0.5 }, trace.start());
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_TRUE(result.changed);
    EXPECT_LT(firstMesh(*model)->triangleCount(), before);

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty()) << "a run that can divide its work reports where it is";
    for (std::size_t index = 1; index < positions.size(); ++index) {
        EXPECT_LE(positions[index - 1], positions[index]) << "fraction went backwards at report " << index;
        EXPECT_GE(positions[index], 0.0);
        EXPECT_LE(positions[index], 1.0);
    }
    EXPECT_DOUBLE_EQ(positions.back(), 1.0) << "a completed run ends its scale";
}

TEST(MeshOperationsContextTest, GenerateNormalsReportsAMonotonicFractionThatReachesOne)
{
    auto              model = makePlaneModel(16);
    ProgressTrace     trace;
    const std::size_t before = firstMesh(*model)->triangleCount();

    const kit::OperationResult result = kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth }, trace.start());
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(firstMesh(*model)->triangleCount(), before);

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty()) << "a run with faces reports its triangle-weighted work";
    for (std::size_t index = 1; index < positions.size(); ++index) {
        EXPECT_LE(positions[index - 1], positions[index]) << "fraction went backwards at report " << index;
        EXPECT_GE(positions[index], 0.0);
        EXPECT_LE(positions[index], 1.0);
    }
    EXPECT_DOUBLE_EQ(positions.back(), 1.0) << "a completed run ends its scale";
}

TEST(MeshOperationsContextTest, CancellingSimplifyLeavesTheModelUntouched)
{
    auto              model  = makePlaneModel(64);
    const std::size_t before = firstMesh(*model)->triangleCount();

    ProgressTrace trace;
    trace.stopOnFirstReport(); // stop as soon as the first pass reported: nothing may be written back after that

    const kit::OperationResult result = kit::simplify(*model, kit::SimplifyOptions{ 0.25 }, trace.start());
    EXPECT_TRUE(result.ok) << "cancellation is not a failure of the operation";
    EXPECT_FALSE(result.changed);
    EXPECT_EQ(firstMesh(*model)->triangleCount(), before) << "a stopped run must not leave half a model simplified";
    EXPECT_FALSE(trace.positions().empty()) << "the fraction moved before the stop was observed";
}

TEST(MeshOperationsContextTest, AnAlreadyCancelledSimplifyReturnsWithoutTouchingTheModel)
{
    auto              model  = makePlaneModel(8);
    const std::size_t before = firstMesh(*model)->triangleCount();

    ProgressTrace trace;
    trace.source().request_stop();

    const kit::OperationResult result = kit::simplify(*model, kit::SimplifyOptions{ 0.5 }, trace.start());
    EXPECT_TRUE(result.ok);
    EXPECT_FALSE(result.changed);
    EXPECT_EQ(firstMesh(*model)->triangleCount(), before);
}

TEST(MeshOperationsContextTest, RunOperationsReportsOneMonotonicScaleAcrossItsSteps)
{
    auto                                       model = makePlaneModel(16);
    kit::SimplifyOperation                     first{ kit::SimplifyOptions{ 0.75 } };
    kit::SimplifyOperation                     second{ kit::SimplifyOptions{ 0.5 } };
    const std::array<const kit::Operation*, 2> chain{ &first, &second };

    ProgressTrace              trace;
    const kit::OperationResult result = kit::runOperations(*model, chain, trace.start());
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty());
    for (std::size_t index = 1; index < positions.size(); ++index) {
        EXPECT_LE(positions[index - 1], positions[index])
            << "a two-step chain is one scale: step two must not restart at zero (backwards at " << index << ")";
    }
    EXPECT_DOUBLE_EQ(positions.back(), 1.0);
}

TEST(MeshOperationsContextTest, CancellingNormalsMidRunLeavesTheModelUntouched)
{
    auto model = makePlaneModel(4);
    ProgressTrace trace;
    trace.stopOnFirstReport(); // stop on the mesh's progress report, before the staged normals are written back
    const kit::OperationResult result = kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth }, trace.start());
    EXPECT_TRUE(result.ok);
    EXPECT_FALSE(result.changed);
    for (const vn::models::Model::Entry& entry : model->meshes()) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        ASSERT_NE(mesh, nullptr);
        EXPECT_TRUE(mesh->normals().empty()) << "a stopped run must not leave any mesh re-authored";
    }
}

TEST(MeshOperationsContextTest, AnAlreadyCancelledNormalsRunDoesNothing)
{
    auto model = makePlaneModel(8);

    ProgressTrace trace;
    trace.source().request_stop();

    const kit::OperationResult result = kit::generateNormals(*model, kit::GenerateNormalsOptions{ kit::NormalShading::Smooth }, trace.start());
    EXPECT_TRUE(result.ok);
    EXPECT_FALSE(result.changed);
    EXPECT_TRUE(firstMesh(*model)->normals().empty()) << "a run cancelled before it started authors nothing";
}

TEST(MeshOperationsContextTest, WeldVerticesReportsAMonotonicFractionThatReachesOne)
{
    auto          model = makeSoupModel(6000);
    ProgressTrace trace;

    const kit::OperationResult result = kit::weldVertices(*model, kit::WeldOptions{ 0.0 }, trace.start());
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty()) << "a run with vertices reports where it is";
    for (std::size_t index = 1; index < positions.size(); ++index) {
        EXPECT_LE(positions[index - 1], positions[index]) << "fraction went backwards at report " << index;
        EXPECT_GE(positions[index], 0.0);
        EXPECT_LE(positions[index], 1.0);
    }
    EXPECT_DOUBLE_EQ(positions.back(), 1.0) << "a completed run ends its scale";
}

TEST(MeshOperationsContextTest, ProgressAwareEditsReportMonotonicFractionsThatReachOne)
{
    const auto expect_complete_trace = [](const ProgressTrace& trace, const char* what) {
        const std::vector<double>& positions = trace.positions();
        ASSERT_FALSE(positions.empty()) << what;
        for (std::size_t index = 1; index < positions.size(); ++index) {
            EXPECT_LE(positions[index - 1], positions[index]) << what << " went backwards at report " << index;
        }
        bool saw_interior = false;
        for (const double position : positions) {
            EXPECT_GE(position, 0.0) << what;
            EXPECT_LE(position, 1.0) << what;
            saw_interior = saw_interior || (position > 0.0 && position < 1.0);
        }
        EXPECT_TRUE(saw_interior) << what << " reports between the endpoints";
        EXPECT_DOUBLE_EQ(positions.back(), 1.0) << what;
    };

    {
        auto          model = makeSoupModel(6000);
        ProgressTrace trace;
        const auto    result = kit::compactVertices(*model, trace.start());
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        expect_complete_trace(trace, "compactVertices");
    }
    {
        auto          model = makeSoupModel(6000);
        ProgressTrace trace;
        const auto    result = kit::flipNormals(*model, trace.start());
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        expect_complete_trace(trace, "flipNormals");
    }
    {
        auto                                model = makeSoupModel(20000);
        const std::array<kit::TriangleRef, 1> selected{{{ 0u, 100u }}};
        ProgressTrace                       trace;
        const auto                          result = kit::deleteTriangles(*model, selected, trace.start());
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        EXPECT_TRUE(result.changed);
        expect_complete_trace(trace, "deleteTriangles");
    }
    {
        auto                model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node root;
        root.children = { 1u, 2u };
        vn::models::Model::Node left;
        left.meshes = { 0u };
        vn::models::Model::Node right;
        right.meshes = { 1u };
        vn::models::Model::Entry first;
        first.mesh = makeTriangleSoup(3000u);
        vn::models::Model::Entry second;
        second.mesh = makeTriangleSoup(3000u);
        model->setNodes({ root, left, right });
        model->setMeshes({ first, second });
        model->setRoot(0u);

        ProgressTrace trace;
        const kit::MergeResult result =
          kit::mergeNodes(*model, std::span<const std::uint32_t>{}, kit::MergeOptions{ kit::MergeScope::Model }, trace.start());
        ASSERT_TRUE(result.result.ok) << result.result.message.as_std_str();
        ASSERT_TRUE(result.result.changed);
        expect_complete_trace(trace, "mergeNodes");
    }
}

TEST(MeshOperationsContextTest, ProgressAwareEditsCancelWithoutTouchingTheModel)
{
    const auto wrap = [](vn::sptr<vn::models::Mesh> mesh) {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node node;
        node.meshes = { 0u };
        vn::models::Model::Entry entry;
        entry.mesh = std::move(mesh);
        model->setNodes({ node });
        model->setMeshes({ entry });
        model->setRoot(0u);
        return model;
    };

    // Weld: cancel at the first progress report.
    {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 } });
        mesh->setIndices({ 0u, 1u, 2u, 3u, 4u, 5u });
        auto model = wrap(mesh);
        const auto before = model->meshes()[0].mesh;
        ProgressTrace trace;
        trace.stopOnFirstReport();
        const auto result = kit::weldVertices(*model, kit::WeldOptions{ 0.0 }, trace.start());
        EXPECT_TRUE(result.ok) << result.message.as_std_str();
        EXPECT_FALSE(result.changed);
        EXPECT_EQ(model->meshes()[0].mesh.get(), before.get());
        EXPECT_EQ(model->meshes()[0].mesh->vertexCount(), 6u);
    }

    // Compact: an already-requested stop does nothing and reports nothing.
    {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 9, 9, 9 } });
        mesh->setIndices({ 0u, 1u, 2u });
        auto model = wrap(mesh);
        const auto before = model->meshes()[0].mesh;
        ProgressTrace trace;
        trace.source().request_stop();
        const auto result = kit::compactVertices(*model, trace.start());
        EXPECT_TRUE(result.ok);
        EXPECT_FALSE(result.changed);
        EXPECT_EQ(model->meshes()[0].mesh.get(), before.get());
        EXPECT_EQ(model->meshes()[0].mesh->vertexCount(), 4u);
    }

    // Flip normals: the cancelled run keeps the original winding and normal channel.
    {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 } });
        mesh->setIndices({ 0u, 1u, 2u });
        mesh->setNormals({ vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 } });
        auto model = wrap(mesh);
        const auto before = model->meshes()[0].mesh;
        ProgressTrace trace;
        trace.stopOnFirstReport();
        const auto result = kit::flipNormals(*model, trace.start());
        EXPECT_TRUE(result.ok);
        EXPECT_FALSE(result.changed);
        EXPECT_EQ(model->meshes()[0].mesh.get(), before.get());
        EXPECT_EQ(model->meshes()[0].mesh->triangleAt(0u).value()[0], 0u);
        EXPECT_NEAR(model->meshes()[0].mesh->normals()[0].z, 1.0f, 1.0e-6f);
    }

    // Delete triangles: the staged index stream is dropped, so every triangle stays.
    {
        auto model = makeSoupModel(2);
        const auto before = model->meshes()[0].mesh;
        const std::array<kit::TriangleRef, 1> selected{{{ 0u, 0u }}};
        ProgressTrace trace;
        trace.stopOnFirstReport();
        const auto result = kit::deleteTriangles(*model, selected, trace.start());
        EXPECT_TRUE(result.ok);
        EXPECT_FALSE(result.changed);
        EXPECT_EQ(model->meshes()[0].mesh.get(), before.get());
        EXPECT_EQ(model->meshes()[0].mesh->triangleCount(), 2u);
    }

    // Merge: the cancelled run keeps the node hierarchy and entries.
    {
        auto model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node root;
        root.children = { 1u, 2u };
        vn::models::Model::Node left;
        left.meshes = { 0u };
        vn::models::Model::Node right;
        right.meshes = { 1u };
        vn::models::Model::Entry first;
        first.mesh = makeTriangleSoup(1u);
        vn::models::Model::Entry second;
        second.mesh = makeTriangleSoup(1u);
        model->setNodes({ root, left, right });
        model->setMeshes({ first, second });
        model->setRoot(0u);
        const auto left_before = model->meshes()[0].mesh;
        ProgressTrace trace;
        trace.stopOnFirstReport();
        const kit::MergeResult result =
          kit::mergeNodes(*model, std::span<const std::uint32_t>{}, kit::MergeOptions{ kit::MergeScope::Model }, trace.start());
        EXPECT_TRUE(result.result.ok);
        EXPECT_FALSE(result.result.changed);
        EXPECT_EQ(model->nodes().size(), 3u);
        EXPECT_EQ(model->meshes().size(), 2u);
        EXPECT_EQ(model->meshes()[0].mesh.get(), left_before.get());
    }
}

// A conversion's postcondition is the WRITTEN FILE, so a run the caller stops must answer not-ok and write nothing -
// and it must say "stopped", not "broken": the fact is read from the run's own range, never from a step's message
// (ADR-2026-12-05 D14; meshstudio.md C16 / T32).
TEST_F(MeshOperationsTest, CancellingAConversionWritesNothingAndAnswersNotOk)
{
    // The loader owns the first 0.9 of the conversion's scale and reports byte/build progress inside it, so a stop
    // there lands before the export; the earlier stop check still guards a request that arrives as the read ends.
    const std::filesystem::path input  = writeBinaryStl(60'000);
    const std::filesystem::path output = root_ / "cancelled.stl";

    kit::MeshFileOptions options;
    options.input  = input;
    options.output = output;
    options.text   = true;

    ProgressTrace trace;
    trace.stopAt(0.15);

    const kit::OperationResult result = kit::convert(options, trace.start());

    ASSERT_FALSE(trace.positions().empty());
    EXPECT_GE(trace.positions().back(), 0.15);
    EXPECT_FALSE(result.ok) << "a stopped conversion did not reach its postcondition";
    EXPECT_NE(result.message.as_std_str().find("cancelled"), std::string::npos) << result.message.as_std_str();
    EXPECT_FALSE(std::filesystem::exists(output)) << "a stopped conversion must not write the output file";
}

TEST_F(MeshOperationsTest, CancellingASimplificationFileJobWritesNothing)
{
    // The load owns [0, 0.1] and simplification owns [0.1, 0.9]; a stop inside the simplification band makes the
    // operation answer an unchanged success, and the file job turns the run's own stop into a not-ok result.
    const std::filesystem::path input  = writeGridObj(12);
    const std::filesystem::path output = root_ / "cancelled_simplify.stl";

    kit::MeshFileOptions file;
    file.input  = input;
    file.output = output;
    file.text   = true;

    ProgressTrace trace;
    trace.stopAt(0.15);

    const kit::OperationResult result = kit::simplifyFile(file, kit::SimplifyOptions{ 0.5 }, trace.start());

    ASSERT_FALSE(trace.positions().empty());
    EXPECT_GE(trace.positions().back(), 0.15);
    EXPECT_FALSE(result.ok) << "a stopped file job did not reach its postcondition";
    EXPECT_NE(result.message.as_std_str().find("cancelled"), std::string::npos) << result.message.as_std_str();
    EXPECT_FALSE(std::filesystem::exists(output)) << "a stopped simplification must not write the output file";
}

// The loader now has a byte-level seam of its own, so a read reports BETWEEN the endpoints rather than only at the end:
// a fresh loader is used so the cache cannot short-circuit the read.
TEST_F(MeshOperationsTest, LoadingABinaryStlReportsByteLevelProgress)
{
    const std::filesystem::path input = writeBinaryStl(60'000); // about 3 MB of real bytes to count

    ProgressTrace          trace;
    vn::meshio::MeshLoader loader(kit::loadOptions()); // fresh instance: no cached result to skip the read
    auto                   loaded = loader.load(input, trace.start());
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty()) << "the read reports before it returns";
    bool saw_interior = false;
    for (std::size_t index = 0; index < positions.size(); ++index) {
        EXPECT_GE(positions[index], 0.0);
        EXPECT_LE(positions[index], 1.0);
        if (positions[index] > 0.0 && positions[index] < 1.0) {
            saw_interior = true; // the bar moved BETWEEN the endpoints: the read really is being counted
        }
        if (index > 0) {
            EXPECT_LE(positions[index - 1], positions[index]) << "the byte read is monotonic at report " << index;
        }
    }
    EXPECT_TRUE(saw_interior) << "the read moves between 0 and 1, not straight to done";
    EXPECT_DOUBLE_EQ(positions.back(), 1.0);

    std::cout << "[loader progress] observed:";
    for (const double position : positions) {
        std::cout << ' ' << position;
    }
    std::cout << '\n';
}

// The viewer's document mutates the model it holds in place (simplify rewrites its arrays), so the product's read path
// must not answer an object an earlier read already answered: two reads of one file are two models, and an edit to the
// first cannot reach the second (meshstudio.md 2.18 / N13).
TEST_F(MeshOperationsTest, ReadingTheSameFileTwiceAnswersTwoModelsTheEditsCannotShare)
{
    const std::filesystem::path input = writeTriangleObj();

    auto first = kit::loadModel(input);
    ASSERT_TRUE(first.ok());
    auto model = first.take();
    ASSERT_NE(model.get(), nullptr);
    model->setMeshes({}); // the edit a document command performs: it rewrites the document's own arrays

    auto second = kit::loadModel(input);
    ASSERT_TRUE(second.ok());
    EXPECT_NE(second.value().get(), model.get()) << "a second read owns a model of its own";
    ASSERT_FALSE(second.value()->meshes().empty()) << "the first model's edit cannot reach the second";
}

// A stop requested before the load is answered as Cancelled, not as a broken file and not as a model.
TEST_F(MeshOperationsTest, CancellingALoadAnswersCancelledAndReturnsNoModel)
{
    const std::filesystem::path input = writeBinaryStl(60'000);

    ProgressTrace          trace;
    trace.source().request_stop();
    vn::meshio::MeshLoader loader(kit::loadOptions());

    auto loaded = loader.load(input, trace.start());
    EXPECT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), vn::io::IoError::Cancelled);
}

// A stop requested WHILE the read runs ends the read: the IO proxy checks the same handle between slices, so the
// loader hears the user on a format (binary STL) whose importer never calls assimp's progress hook. The first
// announcement is about 6 % of the scale, so the read is abandoned after its first 256 KB slice - a full read would
// announce a dozen interior positions before the build.
TEST_F(MeshOperationsTest, CancellingALoadMidReadStopsBeforeTheWholeFileIsRead)
{
    const std::filesystem::path input = writeBinaryStl(60'000);

    ProgressTrace trace;
    trace.stopOnFirstReport();
    vn::meshio::MeshLoader loader(kit::loadOptions());

    auto loaded = loader.load(input, trace.start());
    EXPECT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), vn::io::IoError::Cancelled);

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty()) << "the stop is requested by the first report";
    EXPECT_LE(positions.size(), 4U) << "the read stopped after the slice that asked for it, not after every slice";
}

// A stop that arrives after the bytes are in is still answered: the build checks the same handle between meshes and
// between a mesh's channels, so a cancel does not wait for a whole scene to be converted. Without the check the build
// would finish and answer a model the user had already refused.
TEST_F(MeshOperationsTest, CancellingALoadDuringTheBuildAnswersCancelledAndReturnsNoModel)
{
    const std::filesystem::path input = writeMultiObjectObj(8);

    ProgressTrace trace;
    trace.stopAt(0.75); // past the read's 0.7 share, so the stop lands inside the build
    vn::meshio::MeshLoader loader(kit::loadOptions());

    auto loaded = loader.load(input, trace.start());
    EXPECT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), vn::io::IoError::Cancelled);
}

namespace
{

vn::sptr<vn::models::Model> singleMeshModel(vn::sptr<vn::models::Mesh> mesh)
{
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0u);
    return model;
}

} // namespace

TEST_F(MeshOperationsTest, FlipNormalsReversesWindingAndNegatesNormals)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 } });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setNormals({ vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 } });
    auto model = singleMeshModel(mesh);

    const auto result = kit::flipNormals(*model);
    ASSERT_TRUE(result.ok && result.changed);
    const auto* flipped = vn::obj_cast<vn::models::TriangleMesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(flipped, nullptr);
    ASSERT_EQ(flipped->indices().size(), 3u);
    EXPECT_EQ(flipped->indices()[0], 2u);
    EXPECT_EQ(flipped->indices()[1], 1u);
    EXPECT_EQ(flipped->indices()[2], 0u);
    EXPECT_NEAR(flipped->normals()[0].z, -1.0f, 1.0e-6f);
}

TEST_F(MeshOperationsTest, CompactVerticesDropsUnusedVerticesAndRemapsIndices)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                         vn::math::Vec3f{ 9, 9, 9 } });
    mesh->setIndices({ 0u, 1u, 2u });
    auto model = singleMeshModel(mesh);

    const auto result = kit::compactVertices(*model);
    ASSERT_TRUE(result.ok && result.changed);
    const auto* compacted = vn::obj_cast<vn::models::Mesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(compacted, nullptr);
    EXPECT_EQ(compacted->vertexCount(), 3u);
    EXPECT_EQ(compacted->triangleCount(), 1u);
    const auto again = kit::compactVertices(*model);
    EXPECT_TRUE(again.ok && !again.changed);
}

TEST_F(MeshOperationsTest, CompactVerticesPreservesQuadLayoutAndChannels)
{
    auto mesh = vn::make_shared<vn::models::QuadMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 1, 1, 0 },
                         vn::math::Vec3f{ 0, 1, 0 }, vn::math::Vec3f{ 9, 9, 9 } });
    mesh->setIndices({ 0u, 1u, 2u, 3u });
    mesh->setNormals({ vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 },
                       vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 } });
    mesh->setTexcoords({ vn::math::Vec2f{ 0, 0 }, vn::math::Vec2f{ 1, 0 }, vn::math::Vec2f{ 1, 1 },
                         vn::math::Vec2f{ 0, 1 }, vn::math::Vec2f{ 2, 2 } });
    auto model = singleMeshModel(mesh);

    const auto result = kit::compactVertices(*model);
    ASSERT_TRUE(result.ok && result.changed);
    const auto* compacted = vn::obj_cast<vn::models::QuadMesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(compacted, nullptr) << "compacting a quad mesh keeps its face layout";
    EXPECT_EQ(compacted->vertexCount(), 4u);
    EXPECT_EQ(compacted->quadCount(), 1u);
    EXPECT_EQ(compacted->normals().size(), 4u);
    EXPECT_EQ(compacted->texcoords().size(), 4u);
    EXPECT_NEAR(compacted->texcoords()[2].y, 1.0f, 1.0e-6f);
}

TEST_F(MeshOperationsTest, WeldVerticesPreservesMixedLayoutAndDropsCollapsedFaces)
{
    auto mesh = vn::make_shared<vn::models::MixedMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                         vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 1, 0 } });
    mesh->setIndices({ 0u, 1u, 2u, 3u, 1u, 4u, 2u, 3u, 0u, 1u });
    mesh->setFaceOffsets({ 0u, 3u, 7u, 10u });
    auto model = singleMeshModel(mesh);

    const auto result = kit::weldVertices(*model, kit::WeldOptions{ 0.0 });
    ASSERT_TRUE(result.ok && result.changed) << result.message.as_std_str();
    const auto* welded = vn::obj_cast<vn::models::MixedMesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(welded, nullptr) << "welding a mixed mesh keeps its face layout";
    EXPECT_EQ(welded->vertexCount(), 4u);
    EXPECT_EQ(welded->faceCount(), 2u) << "the triangle with two welded corners is dropped";
    EXPECT_EQ(welded->triangleCount(), 3u);
    const auto offsets = welded->faceOffsets();
    ASSERT_EQ(offsets.size(), 3u);
    EXPECT_EQ(offsets[0], 0u);
    EXPECT_EQ(offsets[1], 3u);
    EXPECT_EQ(offsets[2], 7u);
}

TEST_F(MeshOperationsTest, WeldVerticesMergesCoincidentPositionsButKeepsUvSeams)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                         vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 } });
    mesh->setIndices({ 0u, 1u, 2u, 3u, 4u, 5u });
    mesh->setTexcoords({ vn::math::Vec2f{ 0, 0 }, vn::math::Vec2f{ 1, 0 }, vn::math::Vec2f{ 0, 1 },
                         vn::math::Vec2f{ 0, 0 }, vn::math::Vec2f{ 1, 0 }, vn::math::Vec2f{ 0, 1 } });
    mesh->setNormals({ vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 },
                       vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 }, vn::math::Vec3f{ 0, 0, 1 } });
    auto model = singleMeshModel(mesh);

    kit::WeldOptions options;
    options.tolerance = 1.0e-5;
    const auto result = kit::weldVertices(*model, options);
    ASSERT_TRUE(result.ok && result.changed) << result.message.as_std_str();
    const auto* welded = vn::obj_cast<vn::models::Mesh>(model->meshes()[0].mesh.get());
    ASSERT_NE(welded, nullptr);
    EXPECT_EQ(welded->vertexCount(), 3u);
    EXPECT_EQ(welded->triangleCount(), 2u);
    EXPECT_EQ(welded->normals().size(), 3u);

    const auto again = kit::weldVertices(*model, options);
    EXPECT_TRUE(again.ok && !again.changed);
}

TEST_F(MeshOperationsTest, WeldVerticesCanMergeAcrossUvSeamsWhenAsked)
{
    const auto makeSeamMesh = [] {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 },
                             vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 1, 0, 0 }, vn::math::Vec3f{ 0, 1, 0 } });
        mesh->setIndices({ 0u, 1u, 2u, 3u, 4u, 5u });
        mesh->setTexcoords({ vn::math::Vec2f{ 0, 0 }, vn::math::Vec2f{ 1, 0 }, vn::math::Vec2f{ 0, 1 },
                             vn::math::Vec2f{ 0.5f, 0 }, vn::math::Vec2f{ 0.5f, 1 }, vn::math::Vec2f{ 1, 1 } });
        auto                    model = vn::make_shared<vn::models::Model>();
        vn::models::Model::Node node;
        node.meshes = { 0u };
        vn::models::Model::Entry entry;
        entry.mesh = std::move(mesh);
        model->setNodes({ std::move(node) });
        model->setMeshes({ std::move(entry) });
        model->setRoot(0u);
        return model;
    };

    {
        auto model = makeSeamMesh();
        const auto result = kit::weldVertices(*model, kit::WeldOptions{ 0.0 });
        EXPECT_TRUE(result.ok);
        EXPECT_FALSE(result.changed) << "the default preserves the UV seam";
        EXPECT_EQ(firstMesh(*model)->vertexCount(), 6u);
    }
    {
        auto model = makeSeamMesh();
        kit::WeldOptions options;
        options.tolerance = 0.0;
        options.uv_seams  = kit::WeldSeamMode::Merge;
        const auto result = kit::weldVertices(*model, options);
        ASSERT_TRUE(result.ok) << result.message.as_std_str();
        ASSERT_TRUE(result.changed);
        EXPECT_EQ(firstMesh(*model)->vertexCount(), 3u) << "merge mode welds across the UV seam";
    }
}

TEST_F(MeshOperationsTest, WeldVerticesRefusesAToleranceThatRemovesEveryFace)
{
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f{ 0, 0, 0 }, vn::math::Vec3f{ 0.1f, 0, 0 }, vn::math::Vec3f{ 0, 0.1f, 0 } });
    mesh->setIndices({ 0u, 1u, 2u });
    auto model = singleMeshModel(mesh);
    const auto before = model->meshes()[0].mesh;
    kit::WeldOptions options;
    options.tolerance = 100.0;
    const auto result = kit::weldVertices(*model, options);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(model->meshes()[0].mesh.get(), before.get()) << "a refused weld leaves the model untouched";
}

TEST_F(MeshOperationsTest, RenameNodeChangesTheNodeNameAndReportsNoOpAndRefusal)
{
    auto model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node root;
    root.name     = u8"root";
    root.children = { 1u };
    vn::models::Model::Node child;
    child.name   = u8"child";
    child.meshes = { 0u };
    vn::models::Model::Entry entry;
    entry.mesh = vn::make_shared<vn::models::TriangleMesh>();
    model->setNodes({ root, child });
    model->setMeshes({ entry });
    model->setRoot(0u);

    const auto* mesh_before = model->meshes()[0].mesh.get();
    const auto renamed = kit::renameNode(*model, 1u, vn::String(u8"renamed"));
    ASSERT_TRUE(renamed.ok && renamed.changed);
    EXPECT_EQ(model->nodes()[1].name, vn::String(u8"renamed"));
    EXPECT_EQ(model->meshes()[0].mesh.get(), mesh_before) << "the rename keeps the shared mesh identity";

    const auto again = kit::renameNode(*model, 1u, vn::String(u8"renamed"));
    EXPECT_TRUE(again.ok && !again.changed);

    const auto out_of_range = kit::renameNode(*model, 9u, vn::String(u8"x"));
    EXPECT_FALSE(out_of_range.ok);
    EXPECT_FALSE(out_of_range.changed);

    kit::RenameNodeOperation operation(0u, vn::String(u8"custom"));
    EXPECT_EQ(operation.name(), vn::String(u8"rename_node"));
    const auto result = operation.apply(*model);
    ASSERT_TRUE(result.ok && result.changed);
    EXPECT_EQ(model->nodes()[0].name, vn::String(u8"custom"));
}

// MeshStudio is a mesh product: STEP/IGES/BREP are BrepStudio's formats, so the kit does not claim those suffixes
// and answers Unsupported before touching the file.
TEST_F(MeshOperationsTest, DoesNotClaimBrepFileExtensions)
{
    const std::filesystem::path path = root_ / "part.step";
    {
        std::ofstream out(path);
        out << "ISO-10303-21;\n";
    }

    auto loaded = kit::loadModel(path);
    EXPECT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), vn::io::IoError::Unsupported);
}

} // namespace
