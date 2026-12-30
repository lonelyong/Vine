#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include <vine/Object.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/PhongMaterial.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>

using vn::obj_cast;
using vn::models::TriangleMesh;
using vn::models::MaterialType;
using vn::models::Model;
using vn::meshio::MeshExporter;
using vn::meshio::MeshLoader;

namespace
{

static_assert(!std::is_base_of_v<vn::Object, Model>,
              "Model is a shared plain class, not a vn::Object: nothing queries its runtime type");
static_assert(std::is_base_of_v<vn::Object, vn::models::Shape>,
              "Shape stays a vn::Object: obj_cast and getType dispatch over its subclasses");

/** @brief A unique temporary directory that is removed when it goes out of scope. */
class TempDir {
  public:
    TempDir()
    {
        static std::atomic<unsigned long long> counter{ 0 };
        std::error_code                        ec;
        path_ = std::filesystem::temp_directory_path(ec) / ("vn_model_" + std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(path_, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&)            = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

/** @brief Writes a file, so the path entry has something to read. */
void writeFile(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    ASSERT_TRUE(out.good());
    out << text;
    ASSERT_TRUE(out.good());
}

/** @brief A two-object OBJ that names two materials from a library next to it. */
const char* const kTwoObjectObj = R"(mtllib parts.mtl
o first
v 0 0 0
v 1 0 0
v 0 1 0
vt 0 0
vt 1 0
vt 0 1
usemtl red
f 1/1 2/2 3/3
o second
v 10 0 0
v 11 0 0
v 10 1 0
usemtl green
f 4 5 6
)";

/** @brief The material library the OBJ above names: both are Phong, one has a texture the loader ignores. */
const char* const kTwoMaterialMtl = R"(newmtl red
Ka 0.1 0.1 0.1
Kd 1 0 0
Ks 1 1 1
Ns 64
map_Kd red.png
newmtl green
Ka 0.1 0.1 0.1
Kd 0 1 0
Ks 1 1 1
Ns 8
)";

/** @brief A COLLADA scene whose one node is translated, so a transform has something to carry. */
const char* const kShiftedCollada = R"(<?xml version="1.0" encoding="utf-8"?>
<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">
  <asset><up_axis>Y_UP</up_axis></asset>
  <library_geometries>
    <geometry id="tri" name="tri">
      <mesh>
        <source id="tri-pos">
          <float_array id="tri-pos-array" count="9">0 0 0 1 0 0 0 1 0</float_array>
          <technique_common>
            <accessor source="#tri-pos-array" count="3" stride="3">
              <param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/>
            </accessor>
          </technique_common>
        </source>
        <vertices id="tri-verts"><input semantic="POSITION" source="#tri-pos"/></vertices>
        <triangles count="1">
          <input semantic="VERTEX" source="#tri-verts" offset="0"/>
          <p>0 1 2</p>
        </triangles>
      </mesh>
    </geometry>
  </library_geometries>
  <library_visual_scenes>
    <visual_scene id="scene">
      <node id="shifted" name="shifted">
        <translate>10 0 0</translate>
        <instance_geometry url="#tri"/>
      </node>
    </visual_scene>
  </library_visual_scenes>
  <scene><instance_visual_scene url="#scene"/></scene>
</COLLADA>
)";

/** @brief Finds a node by name, or null. */
const Model::Node* findNode(const Model& model, const std::string& name)
{
    for (const Model::Node& node : model.nodes()) {
        if (node.name.as_std_str() == name) {
            return &node;
        }
    }
    return nullptr;
}

} // namespace

TEST(ModelLoadTest, KeepsEveryPartAndItsMaterial)
{
    const TempDir dir;
    const auto    obj_path = dir.path() / "parts.obj";
    writeFile(obj_path, kTwoObjectObj);
    writeFile(dir.path() / "parts.mtl", kTwoMaterialMtl);

    // The assertion below is about structure, not units.
    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });

    auto loaded = loader.load(obj_path);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    // Two objects are two parts, and each part is one triangle of its own.
    ASSERT_EQ(model->meshes().size(), 2u);
    EXPECT_EQ(obj_cast<TriangleMesh>(*model->meshes()[0].mesh).triangleCount(), 1u);
    EXPECT_EQ(obj_cast<TriangleMesh>(*model->meshes()[1].mesh).triangleCount(), 1u);

    // A part is in its own space: the second object keeps the coordinates the file gave it.
    const auto& second_positions = obj_cast<TriangleMesh>(*model->meshes()[1].mesh).positions();
    ASSERT_EQ(second_positions.size(), 3u);
    EXPECT_FLOAT_EQ(second_positions[0].x, 10.0f);

    // Texture coordinates survive here, unlike in the flattened entry.
    EXPECT_EQ(obj_cast<TriangleMesh>(*model->meshes()[0].mesh).texcoords().size(), 3u);

    // The material came out of the library, with the name the file declared and the shading model an MTL describes.
    const auto& red = model->meshes()[0].material;
    ASSERT_TRUE(red);
    EXPECT_EQ(red->name().as_std_str(), "red");
    EXPECT_EQ(red->materialType(), MaterialType::Phong);
    EXPECT_FLOAT_EQ(obj_cast<vn::models::PhongMaterial>(*red).diffuse().r, 1.0f);
    const auto& green = model->meshes()[1].material;
    ASSERT_TRUE(green);
    EXPECT_EQ(green->name().as_std_str(), "green");

    // The nodes name the objects, and the model's root is the node the tree starts at.
    EXPECT_NE(findNode(*model, "first"), nullptr);
    EXPECT_NE(findNode(*model, "second"), nullptr);
    EXPECT_LT(model->root(), model->nodes().size());

    // The flattened entry still reads the same file, and it holds both parts at once.
    auto loaded_merged = loader.loadMerged(obj_path);
    ASSERT_TRUE(loaded_merged);
    auto merged = loaded_merged.take();
    EXPECT_EQ(obj_cast<TriangleMesh>(*merged).triangleCount(), 2u);

    // The same path loads once: the cache hands back the very model it built.
    auto again = loader.load(obj_path);
    ASSERT_TRUE(again);
    EXPECT_EQ(again.value().get(), model.get());
}

TEST(ModelLoadTest, AnUncachedLoaderBuildsAFreshModelEveryRead)
{
    const TempDir dir;
    const auto    obj_path = dir.path() / "parts.obj";
    writeFile(obj_path, kTwoObjectObj);
    writeFile(dir.path() / "parts.mtl", kTwoMaterialMtl);

    // The product's reader: the document mutates the model it gets, so a hit must never answer the same object
    // (`meshstudio.md` 2.18). With the cache off the loader computes no fingerprint either, which is what makes a read
    // one pass over the file.
    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled, .content_cache = false });

    auto first = loader.load(obj_path);
    ASSERT_TRUE(first);
    auto second = loader.load(obj_path);
    ASSERT_TRUE(second);
    EXPECT_NE(first.value().get(), second.value().get()) << "an uncached read answers a model of its own";
    EXPECT_EQ(second.value()->meshes().size(), 2u) << "the second read still builds the whole model";
}

TEST(ModelLoadTest, ReadsPartsFromAStreamButNotTheMaterialLibrary)
{
    // A stream carries one file, so the material library the OBJ names is out of reach. What the OBJ itself spells out
    // still arrives - the parts and the material names its usemtl lines declare - while the parameters only the library
    // could supply do not.
    std::istringstream in{ kTwoObjectObj };

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });

    auto loaded = loader.load(in, vn::meshio::MeshFormat::Obj);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();
    ASSERT_EQ(model->meshes().size(), 2u);
    EXPECT_NE(findNode(*model, "first"), nullptr);

    ASSERT_TRUE(model->meshes()[0].material);
    EXPECT_EQ(model->meshes()[0].material->name().as_std_str(), "red");
    ASSERT_TRUE(model->meshes()[1].material);
    EXPECT_EQ(model->meshes()[1].material->name().as_std_str(), "green");

    const auto& without_library = obj_cast<vn::models::PhongMaterial>(*model->meshes()[0].material);
    EXPECT_FALSE(without_library.diffuse().r == 1.0f && without_library.diffuse().g == 0.0f)
        << "the library was not reachable, so its red cannot have been applied";

    // The same bytes read by path, where the library IS reachable, carry what the library declares.
    const TempDir dir;
    writeFile(dir.path() / "parts.obj", kTwoObjectObj);
    writeFile(dir.path() / "parts.mtl", kTwoMaterialMtl);

    MeshLoader by_path(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });
    auto       loaded_library = by_path.load(dir.path() / "parts.obj");
    ASSERT_TRUE(loaded_library);
    const auto with_library = loaded_library.take();
    ASSERT_TRUE(with_library->meshes()[0].material);
    const auto& from_library = obj_cast<vn::models::PhongMaterial>(*with_library->meshes()[0].material);
    EXPECT_FLOAT_EQ(from_library.diffuse().r, 1.0f);
    EXPECT_FLOAT_EQ(from_library.diffuse().g, 0.0f);
    EXPECT_FLOAT_EQ(from_library.shininess(), 64.0f);
}

TEST(ModelLoadTest, KeepsTheTransformOfANodeInsteadOfBakingIt)
{
    std::istringstream in{ kShiftedCollada };

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });

    auto loaded = loader.load(in, vn::meshio::MeshFormat::Collada);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    // The transform sits on the node...
    const Model::Node* shifted = findNode(*model, "shifted");
    ASSERT_NE(shifted, nullptr);
    EXPECT_FLOAT_EQ(static_cast<float>(shifted->transform.element(0, 3)), 10.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(shifted->transform.element(1, 3)), 0.0f);
    EXPECT_FLOAT_EQ(static_cast<float>(shifted->transform.element(3, 3)), 1.0f);

    // ...and the part's vertices are still where the file put them, so nothing was baked twice.
    ASSERT_EQ(model->meshes().size(), 1u);
    const auto& positions = obj_cast<TriangleMesh>(*model->meshes()[0].mesh).positions();
    ASSERT_EQ(positions.size(), 3u);
    EXPECT_FLOAT_EQ(positions[0].x, 0.0f);

    // The flattened entry bakes that transform, which is the difference between the two entries.
    std::istringstream again{ kShiftedCollada };
    auto               loaded_merged = loader.loadMerged(again, vn::meshio::MeshFormat::Collada);
    ASSERT_TRUE(loaded_merged);
    auto        merged           = loaded_merged.take();
    const auto& merged_positions = obj_cast<TriangleMesh>(*merged).positions();
    ASSERT_EQ(merged_positions.size(), 3u);
    EXPECT_FLOAT_EQ(merged_positions[0].x, 10.0f);
}

TEST(ModelLoadTest, ExportsTheModelAndKeepsItsPartsAndMaterials)
{
    const TempDir dir;
    writeFile(dir.path() / "parts.obj", kTwoObjectObj);
    writeFile(dir.path() / "parts.mtl", kTwoMaterialMtl);

    const auto options = MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled };
    MeshLoader loader(options);
    auto       loaded_parts = loader.load(dir.path() / "parts.obj");
    ASSERT_TRUE(loaded_parts);
    const auto model = loaded_parts.take();

    const auto   exported = dir.path() / "roundtrip.obj";
    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*model, vn::meshio::MeshFormat::Obj, exported), vn::io::IoError::Ok);
    ASSERT_TRUE(std::filesystem::exists(exported));

    MeshLoader reader(options);
    auto       loaded_reloaded = reader.load(exported);
    ASSERT_TRUE(loaded_reloaded);
    const auto reloaded = loaded_reloaded.take();
    ASSERT_EQ(reloaded->meshes().size(), 2u);
    EXPECT_NE(findNode(*reloaded, "first"), nullptr);
    EXPECT_NE(findNode(*reloaded, "second"), nullptr);

    ASSERT_TRUE(reloaded->meshes()[0].material);
    EXPECT_EQ(reloaded->meshes()[0].material->name().as_std_str(), "red");
    ASSERT_TRUE(reloaded->meshes()[1].material);
    EXPECT_EQ(reloaded->meshes()[1].material->name().as_std_str(), "green");
}

TEST(ModelLoadTest, ExportsNodeTransformsInsteadOfBakingThem)
{
    std::istringstream in{ kShiftedCollada };

    const auto options = MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled };
    MeshLoader loader(options);
    auto       loaded = loader.load(in, vn::meshio::MeshFormat::Collada);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    const TempDir dir;
    const auto    exported = dir.path() / "roundtrip.dae";

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(*model, vn::meshio::MeshFormat::Collada, exported), vn::io::IoError::Ok);

    MeshLoader reader(options);
    auto       loaded_reloaded = reader.load(exported);
    ASSERT_TRUE(loaded_reloaded);
    const auto reloaded = loaded_reloaded.take();

    // The transform is still a property of the node...
    const Model::Node* shifted = findNode(*reloaded, "shifted");
    ASSERT_NE(shifted, nullptr);
    EXPECT_FLOAT_EQ(static_cast<float>(shifted->transform.element(0, 3)), 10.0f);

    // ...and the part's vertices are still where the file put them.
    ASSERT_EQ(reloaded->meshes().size(), 1u);
    const auto& positions = obj_cast<TriangleMesh>(*reloaded->meshes()[0].mesh).positions();
    ASSERT_EQ(positions.size(), 3u);
    EXPECT_FLOAT_EQ(positions[0].x, 0.0f) << "the transform was not baked into the vertices";
}

TEST(ModelLoadTest, ACreateSourceExportsTheModelWhenPulled)
{
    std::istringstream in{ kShiftedCollada };

    const auto options = MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled };
    MeshLoader loader(options);
    auto       loaded = loader.load(in, vn::meshio::MeshFormat::Collada);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    MeshExporter exporter;
    const auto   source = exporter.createSource(model, vn::meshio::MeshFormat::Collada);
    ASSERT_NE(source, nullptr);

    std::string bytes(static_cast<std::size_t>(source->size()), '\0');
    ASSERT_FALSE(bytes.empty()) << "asking for the size is the first pull";

    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const std::size_t read = source->read(std::span<std::byte>(reinterpret_cast<std::byte*>(bytes.data()) + offset, bytes.size() - offset));
        if (read == 0) {
            break;
        }
        offset += read;
    }
    ASSERT_EQ(source->error(), vn::io::IoError::Ok);
    ASSERT_EQ(offset, bytes.size());

    std::istringstream again(bytes, std::ios::binary);
    MeshLoader         reader(options);
    auto               loaded_reloaded = reader.load(again, vn::meshio::MeshFormat::Collada);
    ASSERT_TRUE(loaded_reloaded);
    const auto reloaded = loaded_reloaded.take();
    ASSERT_EQ(reloaded->meshes().size(), 1u);
    EXPECT_NE(findNode(*reloaded, "shifted"), nullptr);
}

TEST(ModelLoadTest, AFileThatAuthorsNoMaterialReportsNone)
{
    // An STL states geometry and nothing else: no colour, no material. Some importers invent a material anyway
    // (assimp's STL loader makes one named "DefaultMaterial" with a white diffuse AND a white specular). Reporting
    // that as the file's material makes an untextured solid shade as a perfect metal - black wherever there is no
    // environment map, because a metal has no diffuse lobe - and hides the "no material" case every consumer
    // already handles. The file authored none, so the entry reports none.
    const TempDir dir;
    const auto    stl_path = dir.path() / "tetra.stl";
    writeFile(stl_path,
              "solid t\n"
              "facet normal 0 0 1\n"
              "  outer loop\n"
              "    vertex 0 0 0\n"
              "    vertex 1 0 0\n"
              "    vertex 0 1 0\n"
              "  endloop\n"
              "endfacet\n"
              "endsolid t\n");

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });

    auto loaded = loader.load(stl_path);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    ASSERT_EQ(model->meshes().size(), 1u);
    EXPECT_EQ(model->meshes()[0].material, nullptr) << "the importer's invented material is not the file's";
    EXPECT_NE(model->meshes()[0].mesh, nullptr);
}

TEST(ModelLoadTest, AMaterialLessModelExportedToPlyReportsNoMaterial)
{
    // A material-less model exported to PLY carries geometry and normals only: assimp's PLY writer has no material
    // record, and its reader fabricates an unnamed all-white diffuse/specular/ambient material when the file has no
    // material element. Keeping that material folds its white specular to metallic 1 and shades the model black
    // without an environment map, instead of reaching the consumer's "no material" fallback.
    const TempDir dir;
    const auto    path = dir.path() / "materialless.ply";

    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setNormals({ vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f),
                       vn::math::Vec3f(0.0f, 0.0f, 1.0f) });
    mesh->setIndices({ 0u, 1u, 2u });

    Model::Entry entry;
    entry.mesh = mesh;
    Model::Node root;
    root.meshes = { 0u };
    Model model;
    model.setRoot(0u);
    model.setNodes({ root });
    model.setMeshes({ entry });

    MeshExporter exporter;
    ASSERT_EQ(exporter.exportAs(model, vn::meshio::MeshFormat::Ply, path), vn::io::IoError::Ok);

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });
    auto       loaded = loader.load(path);
    ASSERT_TRUE(loaded);
    const auto reloaded = loaded.take();

    ASSERT_EQ(reloaded->meshes().size(), 1u);
    EXPECT_EQ(reloaded->meshes()[0].material, nullptr) << "the PLY importer's fabricated default is not the file's";
    EXPECT_NE(reloaded->meshes()[0].mesh, nullptr);
}

TEST(ModelLoadTest, ADuplicateCornerIsKeptBecauseWeldingIsNotOffered)
{
    // Two coplanar triangles sharing an edge: a welding pass would report four vertices, this loader reports the six
    // corners the file states. The pass is not offered because an exported CAD part carries per-face colours AND
    // per-face normals, so coincident corners never compare equal and the hash table it keeps buys nothing
    // (meshio-brepio-design.md F2).
    const TempDir dir;
    const auto    stl_path = dir.path() / "twice.stl";
    writeFile(stl_path,
              "solid t\n"
              "facet normal 0 0 1\n"
              "  outer loop\n"
              "    vertex 0 0 0\n"
              "    vertex 1 0 0\n"
              "    vertex 0 1 0\n"
              "  endloop\n"
              "endfacet\n"
              "facet normal 0 0 1\n"
              "  outer loop\n"
              "    vertex 1 0 0\n"
              "    vertex 1 1 0\n"
              "    vertex 0 1 0\n"
              "  endloop\n"
              "endfacet\n"
              "endsolid t\n");

    MeshLoader loader(MeshLoader::Options{ .scale_mode = MeshLoader::ScaleMode::Disabled });

    auto loaded = loader.load(stl_path);
    ASSERT_TRUE(loaded);
    const auto model = loaded.take();

    ASSERT_EQ(model->meshes().size(), 1u);
    ASSERT_NE(model->meshes()[0].mesh, nullptr);
    EXPECT_EQ(obj_cast<TriangleMesh>(*model->meshes()[0].mesh).triangleCount(), 2u);
    EXPECT_EQ(model->meshes()[0].mesh->vertexCount(), 6u) << "the corners the file states, not a welded set";
}
