// The meshstudio operation layer: format conversion works today, simplification and normal generation are
// declared skeletons. The cases drive the header the plugin's commands include, so the same code the CLI
// runs is what these tests exercise - not a re-statement of it.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <vine/intrusive_ptr.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Model.hpp>

#include "ops/MeshOperations.hpp"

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
class MeshOperationsTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        std::random_device random;
        root_ = std::filesystem::temp_directory_path() /
                ("vine_meshstudio_" + std::to_string(random()) + "_" + std::to_string(random()));
        std::filesystem::create_directories(root_);
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    /// Writes the one-triangle OBJ the cases start from and returns its path.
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

TEST_F(MeshOperationsTest, SimplificationIsDeclaredButNotImplemented)
{
    auto model = vn::make_intrusive<vn::models::Model>();

    ops::SimplifyOptions options;
    options.ratio = 0.5;

    const ops::OperationResult result = ops::simplify(*model, options);
    EXPECT_FALSE(result.implemented);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
}

TEST_F(MeshOperationsTest, NormalGenerationIsDeclaredButNotImplemented)
{
    auto model = vn::make_intrusive<vn::models::Model>();

    ops::NormalsOptions options;
    options.smooth = true;

    const ops::OperationResult result = ops::generateNormals(*model, options);
    EXPECT_FALSE(result.implemented);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.message.empty());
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
