#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vine/logging/Log.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Primitive.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/io/DirectoryVfs.hpp>
#include <vine/io/ZipArchive.hpp>
#include <vine/robotics/io/DeviceIO.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/Scanner.hpp>

using namespace vn::robotics;
using namespace vn::robotics::kinematics;
using namespace vn::robotics::workcell;
using vn::robotics::io::DeviceIO;

namespace
{

/**
 * @brief Creates a unique temporary directory that is removed on destruction.
 */
class TempDir {
  public:
    TempDir()
    {
        static std::atomic<unsigned long long> counter{ 0 };
        std::error_code                        ec;
        path_ = std::filesystem::temp_directory_path(ec) / ("vn_robotics_io_" + std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(path_, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    const std::filesystem::path& path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

/**
 * @brief Writes UTF-8 text to a file.
 *
 * @param path The file path.
 * @param text The text to write.
 */
void writeText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    ASSERT_TRUE(out.good());
}

/// Parses a device XML from a folder through the VFS seam (the loose-workcell door uses the same one).
std::unique_ptr<Device> parseLooseDevice(DeviceIO& io, const std::filesystem::path& file)
{
    std::filesystem::path dir = file.parent_path();
    if (dir.empty()) {
        dir = std::filesystem::path(".");
    }
    vn::io::DirectoryVfs vfs(dir);
    auto                   device = io.parseDeviceXml(vfs, file.filename());
    if (device != nullptr) {
        device->setFilePath(file);
    }
    return device;
}

/**
 * @brief Writes one triangle as a binary STL file.
 *
 * The facet normal is written as it is given rather than worked out from the vertices, so a reader that keeps the file's
 * own normal can be told apart from one that recomputes it.
 *
 * @param path The file path.
 * @param normal The facet normal to store.
 * @param a First vertex of the triangle.
 * @param b Second vertex.
 * @param c Third vertex.
 */
void writeBinaryStl(const std::filesystem::path& path,
                    const std::array<float, 3>&  normal,
                    const std::array<float, 3>&  a,
                    const std::array<float, 3>&  b,
                    const std::array<float, 3>&  c)
{
    static constexpr char kHeader[] = "binary STL written by the test";
    std::array<char, 84>  prefix{};
    std::memcpy(prefix.data(), kHeader, sizeof(kHeader) - 1);
    const std::uint32_t count = 1;
    std::memcpy(prefix.data() + 80, &count, sizeof(count));

    std::ofstream out(path, std::ios::binary);
    out.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    for (const auto* const values : { &normal, &a, &b, &c }) {
        out.write(reinterpret_cast<const char*>(values->data()), static_cast<std::streamsize>(sizeof(float) * 3));
    }
    const std::uint16_t attribute = 0;
    out.write(reinterpret_cast<const char*>(&attribute), static_cast<std::streamsize>(sizeof(attribute)));
    ASSERT_TRUE(out.good());
}

/**
 * @brief Writes @p count identical triangles as one binary STL file.
 *
 * @param path  The file path.
 * @param count Triangles to write; the prefix states it.
 */
void writeStlTriangles(const std::filesystem::path& path, std::uint32_t count)
{
    static constexpr char kHeader[] = "binary STL written by the test";
    std::array<char, 84>  prefix{};
    std::memcpy(prefix.data(), kHeader, sizeof(kHeader) - 1);
    std::memcpy(prefix.data() + 80, &count, sizeof(count));

    const std::array<float, 3> normal{ 0.0f, 0.0f, -1.0f };
    const std::array<float, 3> a{ 0.0f, 0.0f, 0.0f };
    const std::array<float, 3> b{ 1.0f, 0.0f, 0.0f };
    const std::array<float, 3> c{ 0.0f, 1.0f, 0.0f };

    std::ofstream out(path, std::ios::binary);
    out.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
    for (std::uint32_t triangle = 0; triangle < count; ++triangle) {
        for (const auto* const values : { &normal, &a, &b, &c }) {
            out.write(reinterpret_cast<const char*>(values->data()), static_cast<std::streamsize>(sizeof(float) * 3));
        }
        const std::uint16_t attribute = 0;
        out.write(reinterpret_cast<const char*>(&attribute), static_cast<std::streamsize>(sizeof(attribute)));
    }
    ASSERT_TRUE(out.good());
}

/**
 * @brief Writes a triangle-tree cache file byte for byte, in the layout the package reader expects.
 *
 * @param path           The file path.
 * @param triangle_count Triangles the tree claims to index.
 * @param depth          The tree's height.
 * @param nodes          One `{offset, count}` per node, depth-first.
 * @param order          The primitive permutation.
 */
void writeCacheBytes(const std::filesystem::path&                                         path,
                     std::uint32_t                                                        triangle_count,
                     std::uint32_t                                                        depth,
                     const std::vector<std::pair<std::uint32_t, std::uint32_t>>&          nodes,
                     const std::vector<std::uint32_t>&                                    order)
{
    const auto put = [](std::vector<char>& out, std::uint32_t value) {
        out.push_back(static_cast<char>(value & 0xFFu));
        out.push_back(static_cast<char>((value >> 8) & 0xFFu));
        out.push_back(static_cast<char>((value >> 16) & 0xFFu));
        out.push_back(static_cast<char>((value >> 24) & 0xFFu));
    };
    // magic + version 1 (little-endian) + flags 0 + the four counts.
    std::vector<char> bytes{ 'V', 'B', 'T', 'P', 1, 0, 0, 0 };
    put(bytes, triangle_count);
    put(bytes, static_cast<std::uint32_t>(nodes.size()));
    put(bytes, depth);
    put(bytes, 0); // reserved
    for (const auto& [offset, count] : nodes) {
        put(bytes, offset);
        put(bytes, count);
    }
    for (const std::uint32_t id : order) {
        put(bytes, id);
    }
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(out.good());
}

/**
 * @brief Locates one of the shared test assets.
 *
 * @param relative Path of the asset below the staged test data folder.
 * @return The absolute path of the asset.
 */
std::filesystem::path assetPath(const std::string& relative)
{
    return std::filesystem::path(VN_TEST_DATA_DIR) / relative;
}

/**
 * @brief A 2-revolute-joint manipulator in the loose .vdev XML format.
 */
const char* const kRobotVdev = R"(<device name="UR" kind="Manipulator" version="1.0">
  <metadata name="UR" model="UR10" length_unit="mm" iksolver="Pieper"/>
  <link name="base_link">
    <visual>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry><box size="0.2 0.3 0.4"/></geometry>
    </visual>
    <collision>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry><sphere radius="0.15"/></geometry>
    </collision>
  </link>
  <link name="link1"/>
  <link name="link2"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14" velocity="1.5" acceleration="2"/>
  </joint>
  <joint name="joint2" type="revolute" parent="link1" child="link2">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 1 0" xyz="0 0 0" quat="0 0 0 1" lower="-2" upper="2" velocity="1" acceleration="1"/>
  </joint>
</device>
)";

/**
 * @brief A .vdev referencing a loose STL file under geoms/.
 */
const char* const kRobotVdevMesh = R"(<device name="UR" kind="Manipulator" version="1.0">
  <metadata name="UR" length_unit="mm"/>
  <link name="base_link">
    <visual>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry>
        <triangle_mesh triangle_count="1" geometry="geoms/mesh0.stl"/>
      </geometry>
    </visual>
  </link>
  <link name="link1"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14" velocity="1.5" acceleration="2"/>
  </joint>
</device>
)";

/**
 * @brief A .vdev with a named device material library and a referencing visual.
 */
const char* const kRobotVdevMaterials = R"(<device name="UR" kind="Manipulator" version="1.0">
  <metadata name="UR" length_unit="mm"/>
  <materials>
    <material name="orange" color="1 0.6666667 0 1"/>
  </materials>
  <link name="base_link">
    <visual>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry><box size="0.2 0.3 0.4"/></geometry>
      <material name="orange"/>
    </visual>
  </link>
  <link name="link1"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14" velocity="1.5" acceleration="2"/>
  </joint>
</device>
)";

/**
 * @brief A one-joint device whose lengths are stated in metres.
 */
const char* const kMetreVdev = R"(<device name="M" kind="Manipulator" version="1.0">
  <metadata name="M" length_unit="m"/>
  <link name="base_link">
    <visual>
      <origin xyz="0.001 0 0" quat="0 0 0 1"/>
      <geometry><box size="0.2 0.3 0.4"/></geometry>
    </visual>
  </link>
  <link name="link1"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0.1 0.2 0.3" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0.01 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14"/>
  </joint>
</device>
)";

/**
 * @brief A one-joint device whose mesh file is stated in metres.
 */
const char* const kMetreMeshVdev = R"(<device name="M" kind="Manipulator" version="1.0">
  <metadata name="M" length_unit="m"/>
  <link name="base_link">
    <visual>
      <origin xyz="0 0 0" quat="0 0 0 1"/>
      <geometry>
        <triangle_mesh triangle_count="1" geometry="geoms/mesh0.stl"/>
      </geometry>
    </visual>
  </link>
  <link name="link1"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-3.14" upper="3.14"/>
  </joint>
</device>
)";

/**
 * @brief A two-joint device in metres: a revolute joint whose limits are angles and a prismatic joint whose limits are
 *        lengths (and lengths per second / per second squared).
 */
const char* const kMetrePrismaticVdev = R"(<device name="PM" kind="Manipulator" version="1.0">
  <metadata name="PM" length_unit="m"/>
  <link name="base_link"/>
  <link name="link1"/>
  <link name="link2"/>
  <joint name="joint1" type="revolute" parent="base_link" child="link1">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="revolute" axis="0 0 1" xyz="0 0 0" quat="0 0 0 1" lower="-1.5" upper="1.5" velocity="2" acceleration="3"/>
  </joint>
  <joint name="joint2" type="prismatic" parent="link1" child="link2">
    <origin xyz="0 0 0" quat="0 0 0 1"/>
    <dof type="prismatic" axis="1 0 0" xyz="0 0 0" quat="0 0 0 1" lower="0.1" upper="0.5" velocity="0.2" acceleration="0.4"/>
  </joint>
</device>
)";

/**
 * @brief Reads a virtual text entry.
 *
 * @param vfs The VFS to read from.
 * @param path The virtual path.
 * @return The text, empty when the entry is missing.
 */
std::string readEntry(vn::io::Vfs& vfs, const std::filesystem::path& path)
{
    const auto bytes = vfs.read(path);
    if (!bytes) {
        return {};
    }
    const auto& data = bytes.value();
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

} // namespace

TEST(DeviceIOTest, LoadXmlFromFolder)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kRobotVdev);

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->filePath(), file);

    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(r->isValid());
    EXPECT_EQ(r->deviceKind(), DeviceKind::Manipulator);
    EXPECT_EQ(r->name(), u8"UR");
    EXPECT_EQ(r->links().size(), 3u);
    EXPECT_EQ(r->joints().size(), 2u);
    ASSERT_NE(r->kinematics(), nullptr);
    // The file records `iksolver="Pieper"`, but a two-joint chain cannot satisfy the analytic solver's structural
    // preconditions: the recorded type is a preference, and the live model uses the solver that can actually solve it.
    EXPECT_EQ(r->kinematics()->ikSolverType(), IKSolverType::Iterative);
    ASSERT_NE(r->kinematics()->ikSolver(), nullptr);
    EXPECT_TRUE(r->kinematics()->ikSolver()->isValid());
    EXPECT_EQ(r->lowerBounds().size(), 2u);
    EXPECT_DOUBLE_EQ(r->lowerBounds()[0], -3.14);
    EXPECT_DOUBLE_EQ(r->upperBounds()[1], 2.0);

    // The base link visual / collision load from the folder.
    const auto& body = *r->links().front();
    ASSERT_EQ(body.visuals().size(), 1u);
    ASSERT_NE(body.visuals()[0].shape(), nullptr);
    EXPECT_EQ(body.visuals()[0].shape()->shapeType(), vn::models::ShapeType::Box);
    const auto* const box = vn::obj_cast<vn::models::Box>(body.visuals()[0].shape().get());
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(box->width(), 0.2f);
    ASSERT_EQ(body.collisions().size(), 1u);
    EXPECT_EQ(body.collisions()[0].shape()->shapeType(), vn::models::ShapeType::Sphere);
}

TEST(DeviceIOTest, ANonFatalLoadProblemReachesTheFrameworkLog)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kRobotVdev);

    // kRobotVdev records the Pieper solver on a two-joint chain: the loader falls back to the iterative solver. A
    // warning that only lands in the dying parse context is indistinguishable from no warning, so the call must emit
    // it through the log channel an application already has a sink on.
    std::string logged;
    struct RestoreDefaultLog {
        ~RestoreDefaultLog()
        {
            vn::logging::initDefault();
        }
    } restore;
    auto sink = vn::logging::LogSink::function([&logged](vn::logging::LogLevel, const std::string& line) { logged += line; logged += '\n'; });
    vn::logging::initDefault(vn::logging::LogConfig{ .level = vn::logging::LogLevel::Warn, .pattern = "%v", .sinks = { sink } });

    DeviceIO   io;
    const auto loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    EXPECT_NE(logged.find("iterative solver"), std::string::npos) << logged;
}

TEST(DeviceIOTest, LoadXmlFromFolderWithMesh)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kRobotVdevMesh);
    std::filesystem::create_directories(temp.path() / "geoms");
    writeBinaryStl(temp.path() / "geoms" / "mesh0.stl", { 0.0f, 0.0f, -1.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    const auto* const m = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(m, nullptr);
    EXPECT_EQ(m->vertexCount(), 3u);
    EXPECT_EQ(m->triangleCount(), 1u);
    EXPECT_FLOAT_EQ(m->positions()[2].y, 1.0f);
    // The normal the file states is the one that arrives: an STL normal is not recomputed from the winding.
    ASSERT_EQ(m->normals().size(), 3u);
    EXPECT_FLOAT_EQ(m->normals()[0].z, -1.0f);
}

TEST(DeviceIOTest, ADamagedTreeCacheIsIgnoredAndAValidOneIsRestored)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kRobotVdevMesh);
    std::filesystem::create_directories(temp.path() / "geoms");
    writeStlTriangles(temp.path() / "geoms" / "mesh0.stl", 2u);
    const auto cache = temp.path() / "geoms" / "mesh0.vbtp";

    // Loads the device and reports whether the mesh came back with a tree; every damaged cache must leave the MESH
    // loading normally and only lose the tree.
    const auto mesh_has_tree = [&]() -> std::optional<bool> {
        DeviceIO io;
        auto     loaded = parseLooseDevice(io, file);
        EXPECT_NE(loaded, nullptr);
        if (loaded == nullptr) {
            return std::nullopt;
        }
        auto* const device = dynamic_cast<MotionDevice*>(loaded.get());
        if (device == nullptr) {
            return std::nullopt;
        }
        const auto* const mesh = dynamic_cast<const vn::models::TriangleMesh*>(device->baseLink()->visuals()[0].shape().get());
        if (mesh == nullptr) {
            return std::nullopt;
        }
        EXPECT_EQ(mesh->triangleCount(), 2u) << "the mesh itself always loads";
        return mesh->hasBvh();
    };

    // No cache file: the ordinary case, and the one every package written before this feature is.
    std::filesystem::remove(cache);
    EXPECT_FALSE(mesh_has_tree().value_or(true)) << "a missing cache is simply no cache";

    // Fewer bytes than a header.
    {
        std::ofstream out(cache, std::ios::binary);
        out.write("VBT", 3);
        ASSERT_TRUE(out.good());
    }
    EXPECT_FALSE(mesh_has_tree().value_or(true)) << "a truncated cache is ignored";

    // Not this format at all (one magic byte changed).
    writeCacheBytes(cache, 2u, 0u, { { 0u, 2u } }, { 0u, 1u });
    {
        std::fstream stream(cache, std::ios::binary | std::ios::in | std::ios::out);
        stream.seekp(0);
        stream.put('X');
        ASSERT_TRUE(stream.good());
    }
    EXPECT_FALSE(mesh_has_tree().value_or(true)) << "a foreign file beside the mesh is ignored";

    // A cache for another mesh: three triangles cannot describe this two-triangle mesh.
    writeCacheBytes(cache, 3u, 0u, { { 0u, 3u } }, { 0u, 1u, 2u });
    EXPECT_FALSE(mesh_has_tree().value_or(true)) << "a triangle count that is not this mesh's is refused";

    // An order that repeats an id is not a permutation: the leaves would name the same triangle twice.
    writeCacheBytes(cache, 2u, 0u, { { 0u, 2u } }, { 0u, 0u });
    EXPECT_FALSE(mesh_has_tree().value_or(true)) << "an order that is not a permutation is refused";

    // A well-formed cache over THIS mesh: one leaf holding both triangles.
    writeCacheBytes(cache, 2u, 0u, { { 0u, 2u } }, { 0u, 1u });
    const auto restored = mesh_has_tree();
    ASSERT_TRUE(restored.has_value());
    EXPECT_TRUE(*restored) << "a valid cache is restored with the mesh";
}

TEST(DeviceIOTest, MaterialLibraryRoundTrip)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kRobotVdevMaterials);

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);

    // The named library lands on the device data.
    ASSERT_EQ(r->data()->materials.size(), 1u);
    EXPECT_EQ(r->data()->materials[0].name, u8"orange");
    const auto* const lib_color = dynamic_cast<const vn::models::ColorMaterial*>(r->data()->materials[0].material.get());
    ASSERT_NE(lib_color, nullptr);
    EXPECT_FLOAT_EQ(lib_color->color().r, 1.0f);

    // The base-link visual references the library material by name.
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    EXPECT_EQ(r->baseLink()->visuals()[0].materialName(), u8"orange");
    const auto* const vis_color = dynamic_cast<const vn::models::ColorMaterial*>(r->baseLink()->visuals()[0].material().get());
    ASSERT_NE(vis_color, nullptr);
    EXPECT_FLOAT_EQ(vis_color->color().r, 1.0f);
    EXPECT_FLOAT_EQ(vis_color->color().b, 0.0f);

    // Round-trips through a package preserving library + reference.
    const auto pkg = temp.path() / "robot.rsdev";
    io.savePkg(*loaded, pkg);
    auto reloaded = io.loadPkg(pkg);
    ASSERT_NE(reloaded, nullptr);
    auto* const rr = dynamic_cast<MotionDevice*>(reloaded.get());
    ASSERT_NE(rr, nullptr);
    ASSERT_EQ(rr->data()->materials.size(), 1u);
    EXPECT_EQ(rr->data()->materials[0].name, u8"orange");
    ASSERT_EQ(rr->baseLink()->visuals().size(), 1u);
    EXPECT_EQ(rr->baseLink()->visuals()[0].materialName(), u8"orange");
}

TEST(DeviceIOTest, MissingLinksThrows)
{
    const TempDir temp;
    const auto    file = temp.path() / "bad.vdev";

    DeviceIO io;
    writeText(file, R"(<device name="x" kind="Manipulator" version="1.0"><metadata/></device>)");
    EXPECT_THROW(parseLooseDevice(io, file), std::runtime_error);

    writeText(file, R"(<notdevice/>)");
    EXPECT_THROW(parseLooseDevice(io, file), std::runtime_error);

    writeText(file, R"(<device name="x" kind="Manipulator" version="9.9"><link name="a"/></device>)");
    EXPECT_THROW(parseLooseDevice(io, file), std::runtime_error);

    EXPECT_THROW(parseLooseDevice(io, temp.path() / "missing.vdev"), std::runtime_error);
}

TEST(DeviceIOTest, LoadsCommittedPackage)
{
    // The asset holds one binary STL file per mesh; a single refused entry would show up as a missing shape below.
    DeviceIO   io;
    const auto dev = io.loadPkg(assetPath("robots/irb_1600_10_145.rsdev"));
    ASSERT_NE(dev, nullptr);
    EXPECT_EQ(dev->name(), u8"机械臂1");

    // The fixture records `iksolver="Pieper"` with URDF-style axes and translations (no MDH-form joint origin):
    // the physical axes convert to an equivalent MDH chain, so the recorded analytic solver is actually in use
    // rather than silently falling back to the iterative one.
    auto* const motion = dynamic_cast<MotionDevice*>(dev.get());
    ASSERT_NE(motion, nullptr);
    ASSERT_NE(motion->kinematics(), nullptr);
    EXPECT_EQ(motion->kinematics()->ikSolverType(), IKSolverType::Pieper);
    ASSERT_NE(motion->kinematics()->ikSolver(), nullptr);
    EXPECT_TRUE(motion->kinematics()->ikSolver()->isValid());

    std::size_t meshes    = 0;
    std::size_t vertices  = 0;
    std::size_t triangles = 0;
    for (auto* const link : dev->links()) {
        for (const auto& visual : link->visuals()) {
            const auto* const mesh = dynamic_cast<const vn::models::Mesh*>(visual.shape().get());
            if (mesh != nullptr) {
                ++meshes;
                vertices += mesh->vertexCount();
                triangles += static_cast<const vn::models::TriangleMesh*>(mesh)->triangleCount();
            }
        }
        for (const auto& collision : link->collisions()) {
            const auto* const mesh = dynamic_cast<const vn::models::Mesh*>(collision.shape().get());
            if (mesh != nullptr) {
                ++meshes;
                vertices += mesh->vertexCount();
                triangles += static_cast<const vn::models::TriangleMesh*>(mesh)->triangleCount();
            }
        }
    }
    // Seven links carry a visual and a collision each: fourteen mesh references over thirteen files. The files hold
    // 98674 triangles (the count the asset has always had), and the shared mesh is referenced twice, so the device holds
    // 101312 of them - three vertices each, since an STL file is a soup.
    EXPECT_EQ(meshes, 14u);
    EXPECT_EQ(triangles, 101312u);
    EXPECT_EQ(vertices, triangles * 3u);
}

TEST(DeviceIOTest, ResavingTheCommittedPackageMatchesItByteForByte)
{
    // The asset is what this writer produces: load it, write it out again, and each mesh file comes back identical. That
    // holds only because the facet normals of the file are kept rather than worked out from the winding.
    const auto path   = assetPath("robots/irb_1600_10_145.rsdev");
    auto       opened = vn::io::ZipArchive::open(path, vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());
    auto&      source = opened.value();
    DeviceIO   io;
    const auto dev = io.loadPkg(source);
    ASSERT_NE(dev, nullptr);

    vn::io::ZipArchive written;
    io.savePkg(*dev, written);
    const auto geoms = written.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 14u); // 13 meshes, one of which two elements name separately
    for (const auto& entry : geoms.value()) {
        EXPECT_EQ(entry.path.extension(), std::filesystem::path(u8".stl")) << entry.path.generic_string();
    }

    const auto before = source.read(std::filesystem::path(u8"geoms/mesh0.stl"));
    const auto after  = written.read(std::filesystem::path(u8"geoms/mesh0.stl"));
    ASSERT_TRUE(before.ok());
    ASSERT_TRUE(after.ok());
    EXPECT_EQ(*after, *before);
}

TEST(DeviceIOTest, MetreFileLoadsInMillimetresAndWritesTheUnitItStates)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kMetreVdev);

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);

    // In memory every length is millimetres, and the metadata states the unit the numbers are in.
    EXPECT_EQ(r->metadata().length_unit, LengthUnit::Millimeter);
    ASSERT_EQ(r->joints().size(), 1u);
    const auto joint_tf = r->joints()[0]->fixedTransform();
    EXPECT_DOUBLE_EQ(joint_tf.translation.x, 100.0);
    EXPECT_DOUBLE_EQ(joint_tf.translation.y, 200.0);
    EXPECT_DOUBLE_EQ(joint_tf.translation.z, 300.0);
    const auto dof_origin = r->joints()[0]->dofInfos()[0].origin;
    EXPECT_DOUBLE_EQ(dof_origin.translation.x, 10.0);
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    const auto& visual = r->baseLink()->visuals()[0];
    EXPECT_DOUBLE_EQ(visual.tf().translation.x, 1.0);
    const auto* const box = vn::obj_cast<vn::models::Box>(visual.shape().get());
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(box->width(), 200.0f);
    EXPECT_FLOAT_EQ(box->height(), 300.0f);
    EXPECT_FLOAT_EQ(box->depth(), 400.0f);

    // A default save writes millimetres and says so; a reload reproduces the in-memory values.
    vn::io::ZipArchive millimetres;
    io.savePkg(*loaded, millimetres);
    EXPECT_NE(readEntry(millimetres, std::filesystem::path(u8"device.xml")).find("length_unit=\"mm\""), std::string::npos);
    auto reloaded = io.loadPkg(millimetres);
    ASSERT_NE(reloaded, nullptr);
    EXPECT_DOUBLE_EQ(reloaded->joints()[0]->fixedTransform().translation.y, 200.0);

    // A metre target writes the numbers in metres AND says metres; loading it scales them back to the same millimetres.
    DeviceIO::SaveOptions metres;
    metres.target_len_unit = LengthUnit::Meter;
    vn::io::ZipArchive metre_package;
    io.savePkg(*loaded, metre_package, metres);
    const std::string metre_xml = readEntry(metre_package, std::filesystem::path(u8"device.xml"));
    EXPECT_NE(metre_xml.find("length_unit=\"m\""), std::string::npos);
    EXPECT_NE(metre_xml.find("xyz=\"0.1 0.2 0.3\""), std::string::npos); // joint pose back in metres
    EXPECT_NE(metre_xml.find("xyz=\"0.01 0 0\""), std::string::npos);   // dof origin back in metres
    EXPECT_NE(metre_xml.find("size=\"0.2 0.3 0.4\""), std::string::npos);
    auto from_metres = io.loadPkg(metre_package);
    ASSERT_NE(from_metres, nullptr);
    EXPECT_DOUBLE_EQ(from_metres->joints()[0]->fixedTransform().translation.x, 100.0);
    EXPECT_DOUBLE_EQ(from_metres->joints()[0]->fixedTransform().translation.z, 300.0);
    const auto* const reloaded_box = vn::obj_cast<vn::models::Box>(from_metres->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(reloaded_box, nullptr);
    EXPECT_FLOAT_EQ(reloaded_box->width(), 200.0f);
}

TEST(DeviceIOTest, MetreMeshFollowsTheUnitOnLoadAndExport)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.vdev";
    writeText(file, kMetreMeshVdev);
    std::filesystem::create_directories(temp.path() / "geoms");
    // A triangle one or two metres across: in memory it has to be a thousand times that, in millimetres.
    writeBinaryStl(temp.path() / "geoms" / "mesh0.stl", { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 2.0f, 0.0f }, { 0.0f, 0.0f, 3.0f });

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    const auto* const mesh = dynamic_cast<const vn::models::TriangleMesh*>(loaded->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->positions().size(), 3u);
    EXPECT_FLOAT_EQ(mesh->positions()[0].x, 1000.0f);
    EXPECT_FLOAT_EQ(mesh->positions()[1].y, 2000.0f);
    EXPECT_FLOAT_EQ(mesh->positions()[2].z, 3000.0f);

    // Writing metres scales the vertices back; the file's unit tag describes the mesh file as well.
    DeviceIO::SaveOptions metres;
    metres.target_len_unit = LengthUnit::Meter;
    vn::io::ZipArchive package;
    io.savePkg(*loaded, package, metres);
    ASSERT_TRUE(package.isFile(std::filesystem::path(u8"geoms/mesh0.stl")));
    EXPECT_NE(readEntry(package, std::filesystem::path(u8"device.xml")).find("length_unit=\"m\""), std::string::npos);

    auto back = io.loadPkg(package);
    ASSERT_NE(back, nullptr);
    const auto* const round_tripped = dynamic_cast<const vn::models::TriangleMesh*>(back->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(round_tripped, nullptr);
    ASSERT_EQ(round_tripped->positions().size(), 3u);
    EXPECT_NEAR(round_tripped->positions()[0].x, 1000.0f, 1e-2f);
    EXPECT_NEAR(round_tripped->positions()[1].y, 2000.0f, 1e-2f);
    EXPECT_NEAR(round_tripped->positions()[2].z, 3000.0f, 1e-2f);
}

TEST(DeviceIOTest, PrismaticLimitsFollowTheFileUnit)
{
    const TempDir temp;
    const auto    file = temp.path() / "slider.vdev";
    writeText(file, kMetrePrismaticVdev);

    DeviceIO io;
    auto     loaded = parseLooseDevice(io, file);
    ASSERT_NE(loaded, nullptr);
    ASSERT_EQ(loaded->joints().size(), 2u);

    // A revolute limit is an angle, not a length: the metre file's numbers stay radians.
    const auto& revolute = loaded->joints()[0]->dofInfos()[0];
    EXPECT_DOUBLE_EQ(revolute.lower, -1.5);
    EXPECT_DOUBLE_EQ(revolute.upper, 1.5);
    EXPECT_DOUBLE_EQ(revolute.velocity_limit, 2.0);
    EXPECT_DOUBLE_EQ(revolute.acceleration_limit, 3.0);

    // A prismatic limit is a length (velocity: length/second, acceleration: length/second^2), so in memory it is in
    // millimetres like every other length.
    const auto& prismatic = loaded->joints()[1]->dofInfos()[0];
    EXPECT_DOUBLE_EQ(prismatic.lower, 100.0);
    EXPECT_DOUBLE_EQ(prismatic.upper, 500.0);
    EXPECT_DOUBLE_EQ(prismatic.velocity_limit, 200.0);
    EXPECT_DOUBLE_EQ(prismatic.acceleration_limit, 400.0);

    // Writing metres restores the file's numbers, with the same type-dependent split.
    DeviceIO::SaveOptions metres;
    metres.target_len_unit = LengthUnit::Meter;
    vn::io::ZipArchive package;
    io.savePkg(*loaded, package, metres);
    const std::string xml = readEntry(package, std::filesystem::path(u8"device.xml"));
    EXPECT_NE(xml.find("lower=\"-1.5\""), std::string::npos);
    EXPECT_NE(xml.find("upper=\"1.5\""), std::string::npos);
    EXPECT_NE(xml.find("velocity=\"2\""), std::string::npos);
    EXPECT_NE(xml.find("lower=\"0.1\""), std::string::npos);
    EXPECT_NE(xml.find("upper=\"0.5\""), std::string::npos);
    EXPECT_NE(xml.find("velocity=\"0.2\""), std::string::npos);
    EXPECT_NE(xml.find("acceleration=\"0.4\""), std::string::npos);

    // A reload of the metre file reproduces the millimetre limits.
    auto reloaded = io.loadPkg(package);
    ASSERT_NE(reloaded, nullptr);
    const auto& round_tripped = reloaded->joints()[1]->dofInfos()[0];
    EXPECT_DOUBLE_EQ(round_tripped.lower, 100.0);
    EXPECT_DOUBLE_EQ(round_tripped.upper, 500.0);
    EXPECT_DOUBLE_EQ(round_tripped.velocity_limit, 200.0);
    EXPECT_DOUBLE_EQ(round_tripped.acceleration_limit, 400.0);
}
