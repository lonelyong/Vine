// The meshstudio operation layer: format conversion, simplification and normal generation. The cases link the
// product library the plugin's commands link (vn::MeshStudioCore), so the code the CLI and the GUI run is what
// these tests exercise - not a re-statement of it, and not a second compilation of the same header.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <vine/intrusive_ptr.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace
{

namespace ops = vn::meshstudio::ops;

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

    std::filesystem::path root_;
};

TEST_F(MeshOperationsTest, ConvertsObjToAsciiStl)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "triangle.stl";

    ops::ConvertOptions options;
    options.input  = input;
    options.output = output;
    options.text   = true;

    const ops::OperationResult result = ops::convert(options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();
    ASSERT_TRUE(std::filesystem::exists(output));

    vn::meshio::MeshLoader loader(ops::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);
    EXPECT_EQ(loaded.value()->triangleCount(), 1u);
}

TEST_F(MeshOperationsTest, DefaultsTheFormatFromTheOutputExtension)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "copy.obj";

    ops::ConvertOptions options;
    options.input  = input;
    options.output = output;
    // format stays Unknown on purpose: the extension decides.

    const ops::OperationResult result = ops::convert(options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    vn::meshio::MeshLoader loader(ops::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    EXPECT_EQ(loaded.value()->triangleCount(), 1u);
}

TEST_F(MeshOperationsTest, RefusesAnUnknownOutputFormat)
{
    ops::ConvertOptions options;
    options.input  = writeTriangleObj();
    options.output = root_ / "triangle.nope";

    const ops::OperationResult result = ops::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, RefusesAMissingPath)
{
    ops::ConvertOptions options;
    options.input = writeTriangleObj();
    // No output path.

    const ops::OperationResult result = ops::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, ReportsAnUnreadableInput)
{
    ops::ConvertOptions options;
    options.input  = root_ / "does-not-exist.obj";
    options.output = root_ / "out.stl";

    const ops::OperationResult result = ops::convert(options);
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
vn::intrusive_ptr<vn::models::Model> makePlaneModel(std::size_t cells)
{
    auto mesh = vn::make_intrusive<vn::models::TriangleMesh>();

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

    auto                    model = vn::make_intrusive<vn::models::Model>();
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

    ops::NormalsOptions options;
    options.smooth                    = true;
    const ops::OperationResult result = ops::generateNormals(*model, options);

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

    ops::NormalsOptions options;
    options.smooth                    = false;
    const ops::OperationResult result = ops::generateNormals(*model, options);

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

TEST_F(MeshOperationsTest, NormalGenerationRefusesAModelWithoutFaces)
{
    auto                    model = vn::make_intrusive<vn::models::Model>();
    vn::models::Model::Node node;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = vn::make_intrusive<vn::models::TriangleMesh>(); // No positions, so no face either.
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);

    ops::NormalsOptions        options;
    const ops::OperationResult result = ops::generateNormals(*model, options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, SimplificationReducesTheTriangleCount)
{
    auto model = makePlaneModel(8);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 128u);

    ops::SimplifyOptions options;
    options.ratio                     = 0.5;
    const ops::OperationResult result = ops::simplify(*model, options);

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

    ops::SimplifyOptions options;
    options.ratio = 0.4;

    ASSERT_TRUE(ops::simplify(*first, options).ok);
    ASSERT_TRUE(ops::simplify(*second, options).ok);
    EXPECT_EQ(firstMesh(*first)->triangleCount(), firstMesh(*second)->triangleCount());
    EXPECT_EQ(firstMesh(*first)->vertexCount(), firstMesh(*second)->vertexCount());
}

TEST_F(MeshOperationsTest, SimplificationKeepsTheNormalChannelTheSourceHad)
{
    auto model = makePlaneModel(8);

    ops::NormalsOptions normals;
    normals.smooth = true;
    ASSERT_TRUE(ops::generateNormals(*model, normals).ok);

    ops::SimplifyOptions simplify_options;
    simplify_options.ratio            = 0.5;
    const ops::OperationResult result = ops::simplify(*model, simplify_options);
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

    ops::SimplifyOptions too_small;
    too_small.ratio = 0.0;
    EXPECT_FALSE(ops::simplify(*model, too_small).ok);

    ops::SimplifyOptions too_large;
    too_large.ratio = 1.5;
    EXPECT_FALSE(ops::simplify(*model, too_large).ok);

    EXPECT_EQ(firstMesh(*model)->triangleCount(), 8u) << "a refused call must leave the model alone";
}

TEST_F(MeshOperationsTest, SimplificationOfATwoTriangleQuadChangesNothing)
{
    auto model = makePlaneModel(1);
    ASSERT_EQ(firstMesh(*model)->triangleCount(), 2u);

    ops::SimplifyOptions options;
    options.ratio                     = 0.5;
    const ops::OperationResult result = ops::simplify(*model, options);

    EXPECT_TRUE(result.ok) << result.message.as_std_str();
    EXPECT_FALSE(result.changed) << "a count this small cannot be halved; saying so is the honest answer";
    EXPECT_EQ(firstMesh(*model)->triangleCount(), 2u);
}

TEST_F(MeshOperationsTest, ConvertSimplifiesAndAuthorsNormalsBeforeWriting)
{
    // A 5x5-cell grid as OBJ: 25 quads -> 50 triangles, so a halved result is unmistakably smaller.
    const std::filesystem::path input = root_ / "grid.obj";
    {
        std::ofstream out(input);
        for (std::size_t z = 0; z <= 5u; ++z) {
            for (std::size_t x = 0; x <= 5u; ++x) {
                out << "v " << x << " 0 " << z << "\n";
            }
        }
        const auto index = [](std::size_t x, std::size_t z) { return z * 6u + x + 1u; };
        for (std::size_t z = 0; z < 5u; ++z) {
            for (std::size_t x = 0; x < 5u; ++x) {
                out << "f " << index(x, z) << " " << index(x, z + 1u) << " " << index(x + 1u, z) << "\n";
                out << "f " << index(x + 1u, z) << " " << index(x, z + 1u) << " " << index(x + 1u, z + 1u) << "\n";
            }
        }
    }

    const std::filesystem::path output = root_ / "grid.stl";

    ops::ConvertOptions options;
    options.input    = input;
    options.output   = output;
    options.text     = true;
    options.simplify = 0.5;
    ops::NormalsOptions normals;
    normals.smooth  = true;
    options.normals = normals;

    const ops::OperationResult result = ops::convert(options);
    ASSERT_TRUE(result.ok) << result.message.as_std_str();

    vn::meshio::MeshLoader loader(ops::loadOptions());
    auto                   loaded = loader.loadMerged(output);
    ASSERT_TRUE(loaded.ok());
    ASSERT_NE(loaded.value().get(), nullptr);
    EXPECT_LT(loaded.value()->triangleCount(), 50u);
    EXPECT_GT(loaded.value()->triangleCount(), 0u);
}

TEST_F(MeshOperationsTest, ConvertRefusesARatioOutsideTheRange)
{
    const std::filesystem::path input  = writeTriangleObj();
    const std::filesystem::path output = root_ / "out.stl";

    ops::ConvertOptions options;
    options.input    = input;
    options.output   = output;
    options.simplify = 2.0;

    const ops::OperationResult result = ops::convert(options);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

// 尺寸读数：节点变换要作用到叶子盒子上（"画出来的是多大"，不是"本地盒子叠在一起"）。
TEST(MeshOperationsBoundsTest, BoundsApplyTheNodeTransformsOnTheWayDown)
{
    auto mesh = vn::make_intrusive<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 2.0f, 0.0f }
    });
    mesh->setIndices({ 0u, 1u, 2u });

    auto                    model = vn::make_intrusive<vn::models::Model>();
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

    const ops::ModelBounds bounds = ops::modelBounds(*model);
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
TEST(MeshOperationsBoundsTest, BoundsAreEmptyWhenNothingIsDrawnAndSurviveACycle)
{
    ops::ModelBounds empty = ops::modelBounds(vn::models::Model{});
    EXPECT_TRUE(empty.empty);
    EXPECT_DOUBLE_EQ(empty.size().x, 0.0);

    auto mesh = vn::make_intrusive<vn::models::TriangleMesh>();
    mesh->setPositions({
      vn::math::Vec3f{ 0.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
      vn::math::Vec3f{ 0.0f, 1.0f, 0.0f }
    });
    mesh->setIndices({ 0u, 1u, 2u });

    auto                    model = vn::make_intrusive<vn::models::Model>();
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

    const ops::ModelBounds bounds = ops::modelBounds(*model);
    EXPECT_TRUE(bounds.empty) << "根没有画东西，引用不到的子树不计入，环也不展开";
}

TEST(MeshOperationsVocabularyTest, TheFormatChoicesAreTheExporterVocabulary)
{
    const auto names = ops::formatNames();
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"stl")), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), vn::String(u8"obj")), names.end());

    for (const vn::String& name : names) {
        const auto format = ops::formatFromName(name);
        EXPECT_NE(format, vn::meshio::MeshFormat::Unknown) << name.as_std_str();
        EXPECT_STREQ(vn::meshio::formatName(format), name.as_std_str().c_str());
    }
    EXPECT_EQ(ops::formatFromName(vn::String(u8"nope")), vn::meshio::MeshFormat::Unknown);
}

} // namespace
