#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include <vine/Ptr.hpp>
#include <vine/Colorf.hpp>
#include <vine/Object.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/io/IoError.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>

using vn::models::TriangleMesh;
using vn::models::ShapeType;
using vn::math::Vec3f;
using vn::math::Vec3d;
using vn::math::Vec4f;
using vn::meshio::allFormats;
using vn::meshio::formatFromPath;
using vn::meshio::formatInfo;
using vn::meshio::formatName;
using vn::meshio::MeshExporter;
using vn::meshio::MeshFormat;
using vn::meshio::MeshLoader;

namespace
{

/**
 * @brief Builds an indexed cube mesh with side length 2 centered at the origin.
 *
 * @return The cube mesh (12 triangles).
 */
vn::sptr<TriangleMesh> makeCube()
{
    auto mesh = vn::make_shared<TriangleMesh>();

    // 8 corners of a cube spanning [-1, 1]^3.
    mesh->setPositions({ Vec3f(-1, -1, -1), Vec3f(1, -1, -1), Vec3f(1, 1, -1), Vec3f(-1, 1, -1),
                         Vec3f(-1, -1, 1),  Vec3f(1, -1, 1),  Vec3f(1, 1, 1),  Vec3f(-1, 1, 1) });
    // front (z = -1), back (z = 1), left (x = -1), right (x = 1), bottom (y = -1), top (y = 1)
    mesh->setIndices({ 0u, 1u, 2u, 0u, 2u, 3u,
                       5u, 4u, 7u, 5u, 7u, 6u,
                       4u, 0u, 3u, 4u, 3u, 7u,
                       1u, 5u, 6u, 1u, 6u, 2u,
                       4u, 5u, 1u, 4u, 1u, 0u,
                       3u, 2u, 6u, 3u, 6u, 7u });

    return mesh;
}

/**
 * @brief Writes a minimal single-triangle binary STL file.
 *
 * @param path The output path.
 */
void writeTriangleStl(const std::filesystem::path& path)
{
    std::ofstream out(path, std::ios::binary);
    char          header[80] = {};
    out.write(header, sizeof header);
    const std::uint32_t count = 1;
    out.write(reinterpret_cast<const char*>(&count), sizeof count);
    // Normal + 3 vertices of the triangle (0,0,0) (1,0,0) (0,1,0).
    float data[12] = { 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0 };
    out.write(reinterpret_cast<const char*>(data), sizeof data);
    const std::uint16_t attr = 0;
    out.write(reinterpret_cast<const char*>(&attr), sizeof attr);
}

/**
 * @brief Scale-disabled options, so a round trip compares the geometry the file holds.
 */
MeshLoader::Options noScaling()
{
    return MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled };
}

} // namespace

TEST(MeshIoTest, FormatVocabularyIsTheReadContract)
{
    // The enum and the extension table are one list: what formatFromPath() recognises is what the loader accepts and
    // what a file picker is handed, so the two can never disagree about a format again.
    EXPECT_EQ(formatFromPath("model.stl"), MeshFormat::Stl);
    EXPECT_EQ(formatFromPath("model.obj"), MeshFormat::Obj);
    EXPECT_EQ(formatFromPath("model.FBX"), MeshFormat::Fbx);
    EXPECT_EQ(formatFromPath("scene.gltf"), MeshFormat::Gltf);
    EXPECT_EQ(formatFromPath("scene.glb"), MeshFormat::Glb);
    EXPECT_EQ(formatFromPath("scene.dae"), MeshFormat::Collada);
    EXPECT_EQ(formatFromPath("part.3mf"), MeshFormat::ThreeMf);
    EXPECT_EQ(formatFromPath("model.txt"), MeshFormat::Unknown);
    EXPECT_EQ(formatFromPath("model"), MeshFormat::Unknown) << "no extension names no format";

    for (const vn::String& extension : MeshLoader::supportedExtensions()) {
        const auto format = formatFromPath(std::filesystem::path(std::string("x") + extension.as_std_str()));
        EXPECT_NE(format, MeshFormat::Unknown) << extension.as_std_str();
        EXPECT_EQ(std::string(formatInfo(format).extension), extension.as_std_str()) << "the table row and the picker entry are the same spelling";
    }
    EXPECT_EQ(MeshLoader::supportedExtensions().size(), 8u);

    EXPECT_STREQ(formatName(MeshFormat::Collada), "collada");
    EXPECT_STREQ(formatName(MeshFormat::Unknown), "Unknown");
    EXPECT_TRUE(formatInfo(MeshFormat::Stl).has_encoding) << "STL has a binary and a text spelling";
    EXPECT_FALSE(formatInfo(MeshFormat::Obj).has_encoding);
    EXPECT_FALSE(formatInfo(MeshFormat::Gltf).streamable) << "glTF's main form needs a .gltf.data companion";
    EXPECT_FALSE(formatInfo(MeshFormat::Unknown).streamable);
}

TEST(MeshIoTest, TheFormatListIsTheTable)
{
    // The table is the only place a format is stated (C1): the list names every row and each row's own extension
    // leads back to it, so a caller that OFFERS formats (a picker, a --format choice) can neither offer one the
    // exporter cannot write nor miss one it can.
    const auto formats = allFormats();
    ASSERT_FALSE(formats.empty());

    const std::set<MeshFormat> distinct(formats.begin(), formats.end());
    EXPECT_EQ(distinct.size(), formats.size()) << "a format appears once in the list";
    EXPECT_EQ(formats.size(), MeshLoader::supportedExtensions().size()) << "one format, one extension: the list and the picker's set are one vocabulary";

    for (const MeshFormat format : formats) {
        SCOPED_TRACE(formatName(format));
        EXPECT_NE(format, MeshFormat::Unknown) << "Unknown is the absence of a format, not one of them";
        const std::string extension(formatInfo(format).extension);
        ASSERT_FALSE(extension.empty()) << "a listed format states the extension that selects it";
        EXPECT_EQ(formatFromPath(std::filesystem::path(std::string("x") + extension)), format) << "the table's own spelling must round-trip";
    }
}

TEST(MeshIoTest, DaeAndColladaAreOneFormat)
{
    // The old API accepted "collada" but refused "dae" for the same file; the enum makes both spellings one value.
    EXPECT_EQ(formatFromPath("thing.dae"), MeshFormat::Collada);

    const auto   path = std::filesystem::temp_directory_path() / "vn_meshio_thing.dae";
    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*makeCube(), MeshFormat::Collada, path), vn::io::IoError::Ok);

    MeshLoader loader(noScaling());
    auto       by_path = loader.loadMerged(path);
    ASSERT_TRUE(by_path);

    std::filesystem::remove(path);
}

TEST(MeshIoTest, TheExtensionTableNamesWhatTheLoaderActuallyReads)
{
    const auto   path = std::filesystem::temp_directory_path() / "vn_meshio_supported.ply";
    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*makeCube(), MeshFormat::Ply, path), vn::io::IoError::Ok);
    EXPECT_NE(formatFromPath(path), MeshFormat::Unknown) << "a format this module writes is a format it reads";

    MeshLoader loader(noScaling());
    EXPECT_TRUE(loader.loadMerged(path)) << "the table admits a format the loader can open";

    std::filesystem::remove(path);
}

TEST(MeshIoTest, LoadMissingFileIsNotFound)
{
    MeshLoader loader;
    auto       missing = loader.loadMerged(std::filesystem::temp_directory_path() / "vn_no_such_file.stl");
    EXPECT_FALSE(missing);
    EXPECT_EQ(missing.error(), vn::io::IoError::NotFound) << "a path that is not there is not the same failure as a broken file";
}

TEST(MeshIoTest, LoadSaysWhyItFailed)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_garbage.stl";
    {
        std::ofstream out(path, std::ios::binary);
        out << "this is not a mesh";
    }

    MeshLoader loader;
    auto       broken = loader.loadMerged(path);
    EXPECT_FALSE(broken);
    EXPECT_EQ(broken.error(), vn::io::IoError::InvalidData) << "a file that is not geometry is its own failure";

    // A stream entry answers the same way, and an extension the table does not name is refused before any read.
    std::istringstream garbage("nope");
    EXPECT_EQ(loader.load(garbage, MeshFormat::Stl).error(), vn::io::IoError::InvalidData);

    const auto unknown = std::filesystem::temp_directory_path() / "vn_meshio_model.txt";
    EXPECT_EQ(loader.loadMerged(unknown).error(), vn::io::IoError::Unsupported) << "an unnamed extension is not attempted at all";

    const auto good = std::filesystem::temp_directory_path() / "vn_meshio_good.stl";
    writeTriangleStl(good);
    EXPECT_TRUE(loader.loadMerged(good));

    std::filesystem::remove(path);
    std::filesystem::remove(good);
}

TEST(MeshIoTest, LoadAndExportObjRoundTrip)
{
    const auto cube = makeCube();
    ASSERT_TRUE(cube->isValid());
    ASSERT_EQ(cube->triangleCount(), 12u);

    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_cube.obj";

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*cube, MeshFormat::Obj, path), vn::io::IoError::Ok);
    EXPECT_TRUE(std::filesystem::exists(path));
    EXPECT_GT(std::filesystem::file_size(path), 0u);

    MeshLoader loader(noScaling());
    auto       loaded = loader.loadMerged(path);
    ASSERT_TRUE(loaded);

    const auto& itm = vn::obj_cast<TriangleMesh>(*loaded.value());
    EXPECT_EQ(itm.triangleCount(), cube->triangleCount());
    EXPECT_EQ(itm.shapeType(), ShapeType::TriangleMesh);

    std::filesystem::remove(path);
}

TEST(MeshIoTest, QuadAndMixedMeshesExportAsTriangleMeshes)
{
    MeshExporter exporter;
    MeshLoader loader(noScaling());
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_polygons.obj";

    auto quad = vn::make_shared<vn::models::QuadMesh>();
    quad->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0) });
    ASSERT_TRUE(quad->isValid());
    EXPECT_EQ(quad->toTriangleMesh()->triangleCount(), 2u);
    ASSERT_EQ(exporter.exportAs(*quad, MeshFormat::Obj, path), vn::io::IoError::Ok);
    auto quad_result = loader.loadMerged(path);
    ASSERT_TRUE(quad_result);
    EXPECT_EQ(vn::obj_cast<TriangleMesh>(*quad_result.value()).triangleCount(), 2u);

    auto mixed = vn::make_shared<vn::models::MixedMesh>();
    mixed->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(-1, 0, 0) });
    mixed->setFaceOffsets({ 0u, 5u });
    ASSERT_TRUE(mixed->isValid());
    ASSERT_EQ(exporter.exportAs(*mixed, MeshFormat::Obj, path), vn::io::IoError::Ok);
    auto mixed_result = loader.loadMerged(path);
    ASSERT_TRUE(mixed_result);
    EXPECT_EQ(vn::obj_cast<TriangleMesh>(*mixed_result.value()).triangleCount(), 3u);

    std::filesystem::remove(path);
}

TEST(MeshIoTest, LineMeshEntriesAreSkippedByTheTriangleModelExporter)
{
    auto triangle = makeCube();
    auto line     = vn::make_shared<vn::models::LineMesh>();
    line->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0) });
    line->setIndices({ 0u, 1u, 2u, 3u });

    vn::models::Model model;
    vn::models::Model::Node node;
    node.name   = u8"mixed";
    node.meshes = { 0u, 1u };
    vn::models::Model::Entry face_entry;
    face_entry.mesh = triangle;
    vn::models::Model::Entry edge_entry;
    edge_entry.mesh = line;
    model.setRoot(0u);
    model.setNodes({ node });
    model.setMeshes({ face_entry, edge_entry });

    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_line_skip.obj";
    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(model, MeshFormat::Obj, path), vn::io::IoError::Ok)
      << "an edge chunk must not make the triangle exporter reject the model";

    MeshLoader loader(noScaling());
    auto loaded = loader.load(path);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->meshes().size(), 1u) << "only the triangle entry reaches a triangle format";
    const auto& exported = vn::obj_cast<TriangleMesh>(*loaded.value()->meshes().front().mesh);
    EXPECT_EQ(exported.triangleCount(), 12u);

    std::filesystem::remove(path);
}

TEST(MeshIoTest, GltfWritesItsBufferAsAGltfDataCompanion)
{
    const auto path      = std::filesystem::temp_directory_path() / "vn_meshio_companion.gltf";
    const auto data_path = std::filesystem::temp_directory_path() / "vn_meshio_companion.gltf.data";
    const auto bin_path  = std::filesystem::temp_directory_path() / "vn_meshio_companion.bin";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*makeCube(), MeshFormat::Gltf, path), vn::io::IoError::Ok);
    EXPECT_TRUE(std::filesystem::exists(path));
    EXPECT_TRUE(std::filesystem::exists(data_path)) << "the buffer companion carries the main file's full name";
    EXPECT_FALSE(std::filesystem::exists(bin_path)) << "no standalone .bin companion remains";

    std::ifstream in(path, std::ios::binary);
    const std::string gltf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(gltf.find("vn_meshio_companion.gltf.data"), std::string::npos);
    EXPECT_EQ(gltf.find("vn_meshio_companion.bin"), std::string::npos);

    MeshLoader loader(noScaling());
    auto       loaded = loader.loadMerged(path);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    EXPECT_EQ(loaded.value()->triangleCount(), 12u) << "the loader follows the companion URI";

    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);
}

TEST(MeshIoTest, GltfCompanionRewriteLeavesMatchingNodeNamesAlone)
{
    // The emitted buffer basename can also be a node or material name; replacing the first quoted occurrence would
    // then rewrite the wrong string (or reject the export as ambiguous). The rewrite must target buffers[].uri only.
    // The non-ASCII path with a space also pins that the URI is percent-encoded and reloads through decoding.
    const auto        utf8_name = std::u8string(u8"vn_meshio_编码 named_bin");
    const auto        path      = std::filesystem::temp_directory_path() / std::filesystem::path(utf8_name + u8".gltf");
    const auto        data_path = std::filesystem::temp_directory_path() / std::filesystem::path(utf8_name + u8".gltf.data");
    const auto        bin_path  = std::filesystem::temp_directory_path() / std::filesystem::path(utf8_name + u8".bin");
    const std::string old_name  = reinterpret_cast<const char*>(utf8_name.data()) + std::string(".bin");
    std::error_code   ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);

    vn::models::Model::Entry entry;
    entry.mesh = makeCube();
    vn::models::Model::Node root;
    root.name   = vn::String::fromUtf8(old_name);
    root.meshes = { 0u };
    vn::models::Model model;
    model.setRoot(0u);
    model.setNodes({ root });
    model.setMeshes({ entry });

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(model, MeshFormat::Gltf, path), vn::io::IoError::Ok);
    EXPECT_TRUE(std::filesystem::exists(data_path));
    EXPECT_FALSE(std::filesystem::exists(bin_path)) << "no standalone .bin companion remains";

    std::ifstream in(path, std::ios::binary);
    const std::string gltf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(gltf.find("\"vn_meshio_%E7%BC%96%E7%A0%81%20named_bin.gltf.data\""), std::string::npos)
      << "the companion URI is a percent-encoded relative URI";
    std::size_t old_name_occurrences = 0u;
    for (std::size_t at = gltf.find(old_name); at != std::string::npos; at = gltf.find(old_name, at + 1u)) {
        ++old_name_occurrences;
    }
    EXPECT_EQ(old_name_occurrences, 1u) << "only the node name still carries the old .bin spelling";

    MeshLoader loader(noScaling());
    auto       loaded = loader.load(path);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    bool found_node = false;
    for (const vn::models::Model::Node& node : loaded.value()->nodes()) {
        found_node = found_node || node.name.as_std_str() == old_name;
    }
    EXPECT_TRUE(found_node) << "the node name is not part of the buffer URI rewrite";

    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);
}

TEST(MeshIoTest, LongUtf8NamesAreTruncatedOnCodePointBoundaries)
{
    // Assimp's aiString holds at most AI_MAXLEN - 1 bytes; truncating by byte count can end inside a multi-byte
    // UTF-8 sequence of a long B-rep node/mesh name and make the glTF JSON invalid UTF-8.
    const auto path      = std::filesystem::temp_directory_path() / "vn_meshio_long_utf8.gltf";
    const auto data_path = std::filesystem::temp_directory_path() / "vn_meshio_long_utf8.gltf.data";
    const auto bin_path  = std::filesystem::temp_directory_path() / "vn_meshio_long_utf8.bin";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);

    const std::string glyph = vn::String(u8"零").as_std_str();
    std::string       long_name = "x";
    for (int i = 0; i < 400; ++i) {
        long_name += glyph;
    }

    auto mesh = makeCube();
    mesh->setName(vn::String::fromUtf8(long_name));
    vn::models::Model::Entry entry;
    entry.mesh = mesh;
    vn::models::Model::Node root;
    root.name   = vn::String::fromUtf8(long_name);
    root.meshes = { 0u };
    vn::models::Model model;
    model.setRoot(0u);
    model.setNodes({ root });
    model.setMeshes({ entry });

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(model, MeshFormat::Gltf, path), vn::io::IoError::Ok);
    EXPECT_TRUE(std::filesystem::exists(data_path));

    std::ifstream in(path, std::ios::binary);
    const std::string gltf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_TRUE(vn::isValidUtf8(gltf)) << "the clipped UTF-8 name stays a whole code point sequence";

    MeshLoader loader(noScaling());
    auto       loaded = loader.load(path);
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    for (const vn::models::Model::Node& node : loaded.value()->nodes()) {
        EXPECT_TRUE(vn::isValidUtf8(node.name.as_std_str()));
    }

    std::filesystem::remove(path, ignored);
    std::filesystem::remove(data_path, ignored);
    std::filesystem::remove(bin_path, ignored);
}

TEST(MeshIoTest, VertexColorsSurviveAPlyRoundTrip)
{
    // PLY is the format family that carries per-vertex colours end to end, so it is what proves both directions.
    auto cube = makeCube();
    cube->setColors({ Vec4f(1.0f, 0.0f, 0.0f, 1.0f),
                      Vec4f(0.0f, 1.0f, 0.0f, 1.0f),
                      Vec4f(0.0f, 0.0f, 1.0f, 1.0f),
                      Vec4f(1.0f, 1.0f, 0.0f, 1.0f),
                      Vec4f(1.0f, 0.0f, 1.0f, 1.0f),
                      Vec4f(0.0f, 1.0f, 1.0f, 1.0f),
                      Vec4f(1.0f, 1.0f, 1.0f, 1.0f),
                      Vec4f(0.0f, 0.0f, 0.0f, 1.0f) });

    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_colors.ply";

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*cube, MeshFormat::Ply, path), vn::io::IoError::Ok);

    MeshLoader loader(noScaling());

    // The importer may split and reorder vertices (a generated facet normal cannot be shared around a corner), so the
    // invariants are "one colour per vertex" and "the same set of colours", not the source order.
    auto merged = loader.loadMerged(path);
    ASSERT_TRUE(merged);
    const auto& merged_mesh = *merged.value();
    ASSERT_FALSE(merged_mesh.colors().empty());
    EXPECT_EQ(merged_mesh.colors().size(), merged_mesh.positions().size());
    for (const Vec4f& expected : cube->colors()) {
        EXPECT_TRUE(std::any_of(merged_mesh.colors().begin(), merged_mesh.colors().end(), [&](const Vec4f& got) {
            return got.x == expected.x && got.y == expected.y && got.z == expected.z;
        })) << "a colour the mesh authored is missing from the round trip";
    }

    // The model entry reads the same file through the other path, so both entries agree.
    auto model = loader.load(path);
    ASSERT_TRUE(model);
    ASSERT_EQ(model.value()->meshes().size(), 1u);
    const auto& entry = model.value()->meshes().front();
    ASSERT_NE(entry.mesh.get(), nullptr);
    const auto& entry_mesh = vn::obj_cast<vn::models::Mesh>(*entry.mesh);
    ASSERT_FALSE(entry_mesh.colors().empty());
    EXPECT_EQ(entry_mesh.colors().size(), entry_mesh.positions().size());

    std::filesystem::remove(path);
}

TEST(MeshIoTest, MergedEntryPadsMeshesThatAuthorNoColourWithWhite)
{
    // One file, two meshes - and only the first one coloured. The merged entry has ONE vertex list, so the mesh that
    // authors no colour contributes OPAQUE WHITE: the multiplicative identity the shading applies.
    auto coloured_cube = makeCube();
    coloured_cube->setColors({ Vec4f(0.0f, 0.0f, 0.0f, 1.0f),
                               Vec4f(0.5f, 0.0f, 0.0f, 1.0f),
                               Vec4f(0.0f, 0.5f, 0.0f, 1.0f),
                               Vec4f(0.0f, 0.0f, 0.5f, 1.0f),
                               Vec4f(0.5f, 0.5f, 0.0f, 1.0f),
                               Vec4f(0.5f, 0.0f, 0.5f, 1.0f),
                               Vec4f(0.0f, 0.5f, 0.5f, 1.0f),
                               Vec4f(0.5f, 0.5f, 0.5f, 1.0f) });
    auto plain_cube = makeCube();

    auto model = vn::make_shared<vn::models::Model>();

    vn::models::Model::Entry first;
    first.mesh     = coloured_cube;
    first.material = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(1.0f, 0.0f, 0.0f));
    vn::models::Model::Entry second;
    second.mesh     = plain_cube;
    second.material = vn::make_shared<vn::models::ColorMaterial>(vn::Colorf(0.0f, 1.0f, 0.0f));
    model->setMeshes({ first, second });

    vn::models::Model::Node root;
    root.meshes = { 0u, 1u };
    model->setNodes({ root });
    model->setRoot(0u);

    MeshExporter exporter;
    MeshLoader   loader(noScaling());

    const auto load_merged = [&](const char* name) {
        const auto path = std::filesystem::temp_directory_path() / name;
        EXPECT_EQ(exporter.exportAs(*model, MeshFormat::Glb, path), vn::io::IoError::Ok);
        auto merged = loader.loadMerged(path);
        std::filesystem::remove(path);
        return merged;
    };
    const auto is_white = [](const Vec4f& colour) { return colour.x == 1.0f && colour.y == 1.0f && colour.z == 1.0f; };

    // Mixed: the coloured mesh keeps its colours, the plain one is padded with white.
    auto mixed = load_merged("vn_meshio_mixed_colors.glb");
    ASSERT_TRUE(mixed);
    const auto& mixed_mesh = *mixed.value();
    ASSERT_EQ(mixed_mesh.colors().size(), mixed_mesh.positions().size()) << "one colour per vertex, padded or authored";
    const std::size_t white = static_cast<std::size_t>(std::count_if(mixed_mesh.colors().begin(), mixed_mesh.colors().end(), is_white));
    EXPECT_GT(white, 0u) << "the mesh that authors no colour carries white";
    EXPECT_LT(white, mixed_mesh.colors().size()) << "the colours the other mesh authored survived the merge";

    // Both coloured: nothing is padded, so no vertex is white.
    plain_cube->setColors(vn::models::Vec4fArray(coloured_cube->colors().begin(), coloured_cube->colors().end()));
    auto both = load_merged("vn_meshio_all_colors.glb");
    ASSERT_TRUE(both);
    EXPECT_TRUE(std::none_of(both.value()->colors().begin(), both.value()->colors().end(), is_white))
        << "an unauthored vertex is the only reason a white one exists";

    // Neither coloured: the array is absent, not a white one.
    coloured_cube->setColors({});
    plain_cube->setColors({});
    auto none = load_merged("vn_meshio_no_colors.glb");
    ASSERT_TRUE(none);
    EXPECT_TRUE(none.value()->colors().empty()) << "\"no mesh authors a colour\" stays \"no colour channel\"";
}

TEST(MeshIoTest, ExportAsciiStl)
{
    const auto cube = makeCube();
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_cube_ascii.stl";

    MeshExporter exporter(MeshExporter::Options{ .scale_factor = 1.0, .encoding = MeshExporter::Encoding::Text });
    ASSERT_EQ(exporter.exportAs(*cube, MeshFormat::Stl, path), vn::io::IoError::Ok);
    EXPECT_TRUE(std::filesystem::exists(path));
    EXPECT_GT(std::filesystem::file_size(path), 0u);

    {
        std::ifstream in(path);
        std::string   first_word;
        in >> first_word;
        EXPECT_EQ(first_word, "solid") << "the text variant, not the binary one";
    }

    std::filesystem::remove(path);
}

TEST(MeshIoTest, ExportInvalidMeshIsInvalidData)
{
    TriangleMesh empty;
    MeshExporter        exporter;
    EXPECT_EQ(exporter.exportAs(empty, MeshFormat::Obj, "invalid.obj"), vn::io::IoError::InvalidData);
}

TEST(MeshIoTest, ExportUnknownFormatIsUnsupported)
{
    MeshExporter exporter;
    EXPECT_EQ(exporter.exportAs(*makeCube(), MeshFormat::Unknown, std::filesystem::temp_directory_path() / "x.bin"), vn::io::IoError::Unsupported);
}

TEST(MeshIoTest, LoadCachesSameFile)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_cache.stl";
    writeTriangleStl(path);

    MeshLoader loader(noScaling());
    auto       first  = loader.loadMerged(path);
    auto       second = loader.loadMerged(path);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_EQ(first.value().get(), second.value().get()) << "the same file is parsed once";

    // Clearing releases what the loader kept; the next load builds its own result.
    loader.clearCache();
    auto third = loader.loadMerged(path);
    ASSERT_TRUE(third);
    EXPECT_NE(first.value().get(), third.value().get()) << "a cleared cache hands out a freshly built mesh";

    std::filesystem::remove(path);
}

TEST(MeshIoTest, DifferentOptionsBuildDifferentGeometry)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_opts.stl";
    writeTriangleStl(path);

    // Options belong to the loader that holds them, so two policies are two loaders - each with its own cache.
    MeshLoader plain(noScaling());
    MeshLoader scaled(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Custom, .custom_scale_factor = 2.0 });

    auto first  = plain.loadMerged(path);
    auto second = scaled.loadMerged(path);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_NE(first.value().get(), second.value().get());

    std::filesystem::remove(path);
}

TEST(MeshIoTest, CustomScaleMultipliesVertices)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_meshio_scale.stl";
    writeTriangleStl(path);

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Custom, .custom_scale_factor = 3.0 });
    auto       mesh = loader.loadMerged(path);
    ASSERT_TRUE(mesh);

    const auto& itm       = vn::obj_cast<TriangleMesh>(*mesh.value());
    const auto& positions = itm.positions();
    ASSERT_EQ(positions.size(), 3u);

    // The source vertex (1,0,0) must become (3,0,0).
    bool has_scaled = false;
    for (const auto& v : positions) {
        if (v.x == 3.0f && v.y == 0.0f && v.z == 0.0f) {
            has_scaled = true;
        }
    }
    EXPECT_TRUE(has_scaled);

    std::filesystem::remove(path);
}

TEST(MeshIoTest, ModelToStlAppliesTransformsOnce)
{
    // STL has no node tree, so a model written to it is flattened by the writer. The transform must land exactly once:
    // a writer that bakes it and then lets the flattening pass run again would move the part by twice the offset.
    auto triangle = makeCube();

    vn::models::Model::Entry entry;
    entry.mesh = triangle;
    vn::models::Model::Node root;
    root.children = { 1u }; // the root itself draws nothing
    vn::models::Model::Node shifted;
    shifted.name                    = vn::String(u8"shifted");
    shifted.transform.element(0, 3) = 5.0; // +5 on x
    shifted.meshes                  = { 0u };

    auto model = vn::make_shared<vn::models::Model>();
    model->setMeshes({ entry });
    model->setNodes({ root, shifted });
    model->setRoot(0u);

    const auto   path = std::filesystem::temp_directory_path() / "vn_meshio_model_flat.stl";
    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*model, MeshFormat::Stl, path), vn::io::IoError::Ok);

    MeshLoader loader(noScaling());
    auto       merged = loader.loadMerged(path);
    ASSERT_TRUE(merged);

    const auto& positions = merged.value()->positions();
    ASSERT_FALSE(positions.empty());
    float min_x = positions.front().x;
    float max_x = positions.front().x;
    for (const auto& p : positions) {
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
    }
    EXPECT_FLOAT_EQ(min_x, 4.0f) << "the cube spans [-1, 1], shifted by exactly +5";
    EXPECT_FLOAT_EQ(max_x, 6.0f);

    std::filesystem::remove(path);
}
