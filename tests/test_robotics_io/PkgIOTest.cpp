#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <vector>

#include <vine/models/Primitive.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/geom/spatial/BvhTopology.hpp>
#include <vine/io/ZipArchive.hpp>
#include <vine/robotics/io/DeviceIO.hpp>
#include <vine/robotics/io/WorkcellIO.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Coordinate.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

using namespace vn::robotics;
using namespace vn::robotics::kinematics;
using namespace vn::robotics::workcell;
using vn::robotics::io::DeviceIO;
using vn::robotics::io::WorkcellIO;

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
        path_ = std::filesystem::temp_directory_path(ec) / ("vn_pkg_io_" + std::to_string(counter.fetch_add(1)));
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
 * @brief Builds a 3-link / 2-revolute-joint motion device with a box visual.
 */
std::unique_ptr<MotionDevice> makeRobot()
{
    auto data           = std::make_unique<MotionDeviceData>();
    data->metadata.name = u8"UR";
    data->kind          = DeviceKind::Manipulator;

    auto        base_link = std::make_unique<Link>(u8"base_link");
    auto        link1     = std::make_unique<Link>(u8"link1");
    auto        link2     = std::make_unique<Link>(u8"link2");
    Link* const base_ptr  = base_link.get();
    Link* const link1_ptr = link1.get();
    Link* const link2_ptr = link2.get();
    data->links.push_back(std::move(base_link));
    data->links.push_back(std::move(link1));
    data->links.push_back(std::move(link2));

    auto joint1 = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint1->setName(u8"joint1");
    joint1->setParentLink(base_ptr);
    joint1->setChildLink(link1_ptr);
    joint1->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint1));

    auto joint2 = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint2->setName(u8"joint2");
    joint2->setParentLink(base_ptr);
    joint2->setChildLink(link2_ptr);
    joint2->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint2));

    auto robot = std::make_unique<MotionDevice>();
    robot->init(std::move(data));
    return robot;
}

/**
 * @brief Builds a motion device whose base link carries a triangle mesh visual.
 */
std::unique_ptr<MotionDevice> makeRobotWithMesh()
{
    auto robot = makeRobot();
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    auto* const base = robot->baseLink();
    base->visuals().resize(1);
    base->visuals()[0].setShape(mesh);
    return robot;
}

/**
 * @brief Builds a @p side x @p side grid mesh: enough triangles that its tree has more than one node.
 *
 * @param side Cells per axis; the mesh holds `2 * side * side` triangles.
 * @return The mesh, positions and indices set.
 */
vn::sptr<vn::models::TriangleMesh> gridMesh(std::size_t side)
{
    const std::size_t          row_length = side + 1u;
    std::vector<vn::math::Vec3f> positions;
    positions.reserve(row_length * row_length);
    for (std::size_t row = 0; row < row_length; ++row) {
        for (std::size_t column = 0; column < row_length; ++column) {
            positions.emplace_back(static_cast<float>(column), static_cast<float>(row), 0.0f);
        }
    }
    const auto vertex = [row_length](std::size_t row, std::size_t column) {
        return static_cast<std::uint32_t>(row * row_length + column);
    };
    std::vector<std::uint32_t> indices;
    indices.reserve(side * side * 6u);
    for (std::size_t row = 0; row < side; ++row) {
        for (std::size_t column = 0; column < side; ++column) {
            const std::uint32_t a = vertex(row, column);
            const std::uint32_t b = vertex(row, column + 1u);
            const std::uint32_t c = vertex(row + 1u, column);
            const std::uint32_t d = vertex(row + 1u, column + 1u);
            indices.insert(indices.end(), { a, b, d, a, d, c });
        }
    }
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions(std::move(positions));
    mesh->setIndices(std::move(indices));
    return mesh;
}

/**
 * @brief Builds a scanner with one revolute joint and one camera.
 */
std::unique_ptr<Scanner> makeScanner()
{
    auto data           = std::make_unique<ScannerData>();
    data->metadata.name = u8"CamRig";

    auto        base_link = std::make_unique<Link>(u8"base_link");
    auto        link1     = std::make_unique<Link>(u8"link1");
    Link* const base_ptr  = base_link.get();
    Link* const link1_ptr = link1.get();
    data->links.push_back(std::move(base_link));
    data->links.push_back(std::move(link1));

    auto joint = std::make_unique<Joint>(FrameType::RevoluteJoint);
    joint->setName(u8"joint1");
    joint->setParentLink(base_ptr);
    joint->setChildLink(link1_ptr);
    joint->setDofInfos({ DofInfo{} });
    data->joints.push_back(std::move(joint));

    auto cam                        = std::make_unique<Scanner::Camera>();
    cam->frame_name                 = u8"joint1";
    cam->width                      = 640;
    cam->height                     = 480;
    cam->design_intrinsics.focal_x  = 400.0;
    cam->design_intrinsics.focal_y  = 400.0;
    cam->design_intrinsics.center_x = 320.0;
    cam->design_intrinsics.center_y = 240.0;
    data->cameras.push_back(std::move(cam));

    data->measurement_parameters.origin_frame_name   = u8"joint1";
    data->measurement_parameters.best_plane.width    = 100.0;
    data->measurement_parameters.best_plane.height   = 80.0;
    data->measurement_parameters.best_plane.distance = 500.0;

    auto scanner = std::make_unique<Scanner>();
    scanner->init(std::move(data));
    scanner->setAdditionalParameters({ { u8"scan_volume", u8"large" } });
    return scanner;
}

/**
 * @brief Builds a rigid table object with a triangle mesh visual.
 */
std::unique_ptr<RigidObject> makeTableWithMesh()
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(2.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 2.0f, 0.0f) });
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);
    return table;
}

} // namespace

TEST(PkgIOTest, DevicePkgRoundTrip)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.rsdev";

    auto     robot = makeRobot();
    DeviceIO io;
    io.savePkg(*robot, file);
    EXPECT_TRUE(std::filesystem::is_regular_file(file));

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->filePath(), file);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->deviceKind(), DeviceKind::Manipulator);
    EXPECT_EQ(r->name(), u8"UR");
    EXPECT_EQ(r->links().size(), 3u);
    EXPECT_EQ(r->joints().size(), 2u);
}

TEST(PkgIOTest, DevicePkgPrimitiveRoundTrip)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.rsdev";

    auto robot = makeRobot();
    robot->baseLink()->visuals().resize(1);
    robot->baseLink()->visuals()[0].setShape(
        vn::make_shared<vn::models::Box>(0.25f, 0.5f, 0.75f));

    DeviceIO io;
    io.savePkg(*robot, file);

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);
    const auto& visuals = loaded->baseLink()->visuals();
    ASSERT_EQ(visuals.size(), 1u);
    const auto* const box = vn::obj_cast<vn::models::Box>(visuals[0].shape().get());
    ASSERT_NE(box, nullptr);
    EXPECT_FLOAT_EQ(box->width(), 0.25f);
    EXPECT_FLOAT_EQ(box->height(), 0.5f);
    EXPECT_FLOAT_EQ(box->depth(), 0.75f);
}

TEST(PkgIOTest, DevicePkgWithMeshRoundTrip)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.rsdev";

    auto     robot = makeRobotWithMesh();
    DeviceIO io;
    io.savePkg(*robot, file);

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    const auto* const m = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(m, nullptr);
    EXPECT_EQ(m->vertexCount(), 3u);
    EXPECT_EQ(m->triangleCount(), 1u);
    EXPECT_FLOAT_EQ(m->positions()[0].x, 0.0f);
    EXPECT_FLOAT_EQ(m->positions()[2].y, 1.0f);
}

TEST(PkgIOTest, APreparedTriangleTreeTravelsWithThePackage)
{
    const TempDir temp;
    const auto    file = temp.path() / "robot.rsdev";

    auto robot = makeRobot();
    // A grid, so the stored tree really has nodes to restore (a one-triangle mesh is one leaf).
    auto* const base = robot->baseLink();
    base->visuals().resize(1);
    base->visuals()[0].setShape(gridMesh(6u));
    auto* const visual_mesh = dynamic_cast<vn::models::TriangleMesh*>(base->visuals()[0].shape().get());
    ASSERT_NE(visual_mesh, nullptr);
    ASSERT_TRUE(visual_mesh->buildBvh());
    const vn::geom::spatial::BvhTopology topology = visual_mesh->bvh().topology();
    ASSERT_GT(topology.nodes.size(), 2u) << "the tree under test must have more than a single leaf";

    DeviceIO io;
    io.savePkg(*robot, file);

    // The cache sits beside the mesh file inside the package; the mesh file itself is untouched by it.
    auto opened = vn::io::ZipArchive::open(file, vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());
    EXPECT_TRUE((*opened).exists(std::filesystem::path(u8"geoms/mesh0.vbtp")))
        << "a prepared tree is written beside the mesh file it describes";
    EXPECT_TRUE((*opened).exists(std::filesystem::path(u8"geoms/mesh0.stl")))
        << "the mesh file itself is untouched by the cache";

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    const auto* const restored = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(restored, nullptr);
    ASSERT_TRUE(restored->hasBvh()) << "the cache beside the mesh file is restored with it";
    ASSERT_NE(restored->sharedBvh(), nullptr);
    EXPECT_TRUE(restored->sharedBvh()->validate());
    EXPECT_EQ(restored->triangleCount(), visual_mesh->triangleCount());

    // Same shape, to the last node: the boxes were recomputed from the positions on the way in, nothing else moved.
    EXPECT_EQ(restored->sharedBvh()->topology(), topology)
        << "nodes, order and height are one value: the restored shape equals the stored one";
}

TEST(PkgIOTest, AMeshWithNoPreparedTreeWritesNoCache)
{
    // No buildBvh(): the package carries the mesh and nothing else, and that package loads exactly as before.
    auto               robot = makeRobotWithMesh();
    vn::io::ZipArchive package;
    DeviceIO           io;
    io.savePkg(*robot, package);

    EXPECT_TRUE(package.exists(std::filesystem::path(u8"geoms/mesh0.stl")));
    EXPECT_FALSE(package.exists(std::filesystem::path(u8"geoms/mesh0.vbtp")));

    auto zip_bytes = package.toBytes();
    ASSERT_TRUE(zip_bytes.ok());
    auto opened = vn::io::ZipArchive::open(zip_bytes.take(), vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());
    auto loaded = io.loadPkg(*opened);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded.get());
    ASSERT_NE(r, nullptr);
    const auto* const mesh = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(mesh, nullptr);
    EXPECT_FALSE(mesh->hasBvh()) << "no cache in the package, no tree on the mesh";
    EXPECT_EQ(mesh->triangleCount(), 1u);
}

TEST(PkgIOTest, DevicePkgMemoryBytes)
{
    auto     robot = makeRobot();
    DeviceIO io;

    vn::io::ZipArchive vfs;
    io.savePkg(*robot, vfs);
    ASSERT_TRUE(vfs.isFile(std::filesystem::path(u8"device.xml")));

    auto zip_bytes = vfs.toBytes();
    ASSERT_TRUE(zip_bytes.ok());
    auto opened = vn::io::ZipArchive::open(zip_bytes.take(), vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());

    auto loaded = io.loadPkg(*opened);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->joints().size(), 2u);
}

TEST(PkgIOTest, TheStoredDeviceXmlIsExactlyTheDocument)
{
    // The XML printer's CStrSize() includes the NUL it terminates its buffer with, so what is stored is CStrSize() - 1
    // bytes. A conversion that kept the NUL would put one extra byte in the archive, and every test that merely loads
    // the package back would still pass - so this reads the stored file and says what is in it.
    auto     robot = makeRobot();
    DeviceIO io;

    vn::io::ZipArchive vfs;
    io.savePkg(*robot, vfs);
    const std::filesystem::path xml_path(u8"device.xml");
    ASSERT_TRUE(vfs.isFile(xml_path));

    const auto bytes = vfs.read(xml_path);
    ASSERT_TRUE(bytes.ok());
    const std::vector<unsigned char>& xml = bytes.value();
    ASSERT_FALSE(xml.empty());
    EXPECT_EQ(std::find(xml.begin(), xml.end(), static_cast<unsigned char>(0)), xml.end())
        << "the stored document must not carry the printer's terminating NUL";
    EXPECT_EQ(xml[0], static_cast<unsigned char>('<')) << "the document starts with its XML declaration";
}

TEST(PkgIOTest, WorkcellPkgRoundTrip)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.rscell";

    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");

    auto robot = makeRobotWithMesh();
    robot->setName(u8"robot1");
    MotionDevice* const robot_ptr = static_cast<MotionDevice*>(cell->addObject(std::move(robot)));

    auto scanner = makeScanner();
    scanner->setName(u8"cam");
    cell->addObject(std::move(scanner), robot_ptr->getEnd(0));

    cell->addObject(makeTableWithMesh());

    WorkcellIO io;
    io.savePkg(*cell, file);
    EXPECT_TRUE(std::filesystem::is_regular_file(file));

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->name(), u8"demo");

    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(r->isValid());
    EXPECT_EQ(r->joints().size(), 2u);
    // The robot's mesh visual round-trips through the package geoms.
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    const auto* const rm = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(rm, nullptr);
    EXPECT_EQ(rm->vertexCount(), 3u);

    auto* const c = dynamic_cast<Scanner*>(loaded->findObject(u8"cam"));
    ASSERT_NE(c, nullptr);
    ASSERT_EQ(c->cameras().size(), 1u);
    // A part carries its own resolution and intrinsics, and the measurement volume travels with the definition.
    EXPECT_EQ(c->cameras()[0]->width, 640);
    EXPECT_DOUBLE_EQ(c->cameras()[0]->design_intrinsics.focal_x, 400.0);
    ASSERT_NE(c->measurementParameters().origin_frame, nullptr);
    EXPECT_EQ(c->measurementParameters().origin_frame->name(), u8"joint1");
    EXPECT_DOUBLE_EQ(c->measurementParameters().best_plane.distance, 500.0);
    EXPECT_EQ(c->additionalParameters().at(u8"scan_volume"), u8"large");

    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    const auto* const tm = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    ASSERT_NE(tm, nullptr);
    EXPECT_EQ(tm->vertexCount(), 3u);
    EXPECT_FLOAT_EQ(tm->positions()[1].x, 2.0f);

    // Hierarchy preserved.
    EXPECT_EQ(r->parentObject(), nullptr);
    EXPECT_EQ(c->parentObject(), static_cast<SceneObject*>(r));
}

TEST(PkgIOTest, ACoordinateRoundTripsAsASceneObjectWithNoBody)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.rscell";

    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");

    auto* const table = cell->addObject(std::make_unique<RigidObject>(u8"table"));
    ASSERT_NE(nullptr, table);

    auto coordinate = std::make_unique<Coordinate>(u8"pedestal");
    vn::math::Isometry3d pose;
    pose.translation = vn::math::Point3d(120.0, 40.0, 0.0);
    coordinate->setBaseTransform(pose);
    ASSERT_NE(nullptr, cell->addObject(std::move(coordinate), table->baseFrame()));

    WorkcellIO io;
    io.savePkg(*cell, file);

    auto loaded = io.loadPkg(file);
    ASSERT_NE(loaded, nullptr);

    // A coordinate has no body, so the ONLY things the format can write are its type, its name, its pose and its
    // mount - and all four have to come back.
    auto* const pedestal = dynamic_cast<Coordinate*>(loaded->findObject(u8"pedestal"));
    ASSERT_NE(nullptr, pedestal) << "the <obj type=\"coordinate\"> entry came back as another kind";
    EXPECT_EQ(SceneObjectKind::Coordinate, pedestal->kind());
    EXPECT_EQ(loaded->findObject(u8"table"), pedestal->parentObject());
    EXPECT_NEAR(120.0, pedestal->baseFrame()->fixedTransform().translation.x, 1.0e-9);
    EXPECT_NEAR(40.0, pedestal->baseFrame()->fixedTransform().translation.y, 1.0e-9);
}

TEST(PkgIOTest, WorkcellPkgInternalPathsAndMemory)
{
    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");
    auto robot = makeRobotWithMesh();
    robot->setName(u8"robot1");
    cell->addObject(std::move(robot));
    cell->addObject(makeTableWithMesh());

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);
    ASSERT_TRUE(vfs.isFile(std::filesystem::path(u8"workcell.xml")));
    ASSERT_TRUE(vfs.isFile(std::filesystem::path(u8"devices/robot1.rsdev")));
    // Mesh files live under geoms/ inside the package, one file per mesh.
    ASSERT_TRUE(vfs.isDirectory(std::filesystem::path(u8"geoms")));
    ASSERT_TRUE(vfs.exists(std::filesystem::path(u8"geoms/mesh0.stl")));

    // Persist to zip bytes and reopen: the whole package round-trips in memory.
    auto zip_bytes = vfs.toBytes();
    ASSERT_TRUE(zip_bytes.ok());
    auto opened = vn::io::ZipArchive::open(zip_bytes.take(), vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());

    auto loaded = io.loadPkg(*opened);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->name(), u8"demo");
    EXPECT_NE(loaded->findObject(u8"robot1"), nullptr);
    EXPECT_NE(loaded->findObject(u8"table"), nullptr);
}

TEST(PkgIOTest, NestedDevicePackage)
{
    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");
    auto robot = makeRobotWithMesh();
    robot->setName(u8"robot1");
    cell->addObject(std::move(robot));
    cell->addObject(makeTableWithMesh());

    // Devices are always stored as nested .rsdev zip entries inside a package.
    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);
    ASSERT_TRUE(vfs.isFile(std::filesystem::path(u8"workcell.xml")));
    ASSERT_TRUE(vfs.isFile(std::filesystem::path(u8"devices/robot1.rsdev")));
    EXPECT_FALSE(vfs.exists(std::filesystem::path(u8"devices/robot1.vdev")));

    std::vector<unsigned char> zip_bytes;
    {
        const auto bytes = vfs.toBytes();
        ASSERT_TRUE(bytes.ok());
        zip_bytes = bytes.value();
    }
    auto opened = vn::io::ZipArchive::open(std::move(zip_bytes), vn::io::ZipArchive::OpenMode::ReadOnly);
    ASSERT_TRUE(opened.ok());

    // The loader dispatches by extension: .rsdev opens a nested VFS and the
    // device's geoms resolve relative to the nested package root.
    auto loaded = io.loadPkg(*opened);
    ASSERT_NE(loaded, nullptr);
    auto* const r = dynamic_cast<MotionDevice*>(loaded->findObject(u8"robot1"));
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(r->baseLink()->visuals().size(), 1u);
    const auto* const rm = dynamic_cast<const vn::models::TriangleMesh*>(r->baseLink()->visuals()[0].shape().get());
    ASSERT_NE(rm, nullptr);
    EXPECT_EQ(rm->vertexCount(), 3u);
}

TEST(PkgIOTest, IndexedMeshRoundTrip)
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setIndices({ 0u, 1u, 2u });
    // Texture coordinates are what a mesh has to have for the self-describing form: binary STL has nowhere to put them.
    mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });
    mesh->setNormals(vn::models::Vec3fArray{ vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f) });
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);
    // One file for the mesh, with the header saying which arrays follow - so every array shares it.
    const auto geoms = vfs.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 1u);
    EXPECT_EQ(geoms->front().name(), std::filesystem::path(u8"mesh0.vmesh"));
    // header + positions + normals + texcoords + indices
    EXPECT_EQ(geoms->front().size, 24u + 3u * 12u + 3u * 12u + 3u * 8u + 3u * 4u);

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    const auto* const m = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    ASSERT_NE(m, nullptr);
    EXPECT_EQ(m->vertexCount(), 3u);
    EXPECT_EQ(m->triangleCount(), 1u);
    EXPECT_EQ(m->indices().size(), 3u);
    EXPECT_FLOAT_EQ(m->positions()[1].x, 1.0f);
    ASSERT_EQ(m->texcoords().size(), 3u);
    EXPECT_FLOAT_EQ(m->texcoords()[1].x, 1.0f);
    ASSERT_EQ(m->normals().size(), 3u);
    EXPECT_FLOAT_EQ(m->normals()[2].z, 1.0f);
}

TEST(PkgIOTest, VertexColorsRoundTripThroughTheSelfDescribingForm)
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    // Binary STL has nowhere to put a per-vertex colour, so a coloured mesh takes the self-describing form.
    mesh->setColors(
        vn::models::Vec4fArray{ vn::math::Vec4f(1.0f, 0.0f, 0.0f, 1.0f), vn::math::Vec4f(0.0f, 1.0f, 0.0f, 0.5f), vn::math::Vec4f(0.0f, 0.0f, 1.0f, 0.25f) });
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const auto geoms = vfs.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 1u);
    EXPECT_EQ(geoms->front().name(), std::filesystem::path(u8"mesh0.vmesh"));
    // header + positions + colours
    EXPECT_EQ(geoms->front().size, 24u + 3u * 12u + 3u * 16u);

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    const auto* const m = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    ASSERT_NE(m, nullptr);
    ASSERT_EQ(m->colors().size(), 3u);
    EXPECT_FLOAT_EQ(m->colors()[1].y, 1.0f);
    EXPECT_FLOAT_EQ(m->colors()[2].w, 0.25f);
}

TEST(PkgIOTest, SharedMeshStoredOnce)
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    // Two visuals share the exact same shape object.
    table->visuals().resize(2);
    table->visuals()[0].setShape(mesh);
    table->visuals()[1].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    // The shared mesh is written once: a single mesh file exists, and the second visual points at the same one.
    const auto geoms = vfs.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 1u);
    EXPECT_EQ(geoms->front().name(), std::filesystem::path(u8"mesh0.stl"));

    // Both visuals round-trip with the mesh.
    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->visuals().size(), 2u);
    const auto* const m0 = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    const auto* const m1 = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[1].shape().get());
    ASSERT_NE(m0, nullptr);
    ASSERT_NE(m1, nullptr);
    EXPECT_EQ(m0->vertexCount(), 3u);
    EXPECT_EQ(m1->vertexCount(), 3u);
    EXPECT_FLOAT_EQ(m0->positions()[2].x, 0.0f);
}

TEST(PkgIOTest, DamagedMeshFileIsRefused)
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setIndices({ 0u, 1u, 2u });
    // Texture coordinates put the mesh in the self-describing form, which is the form this test damages.
    mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const auto good = vfs.read(std::filesystem::path(u8"geoms/mesh0.vmesh"));
    ASSERT_TRUE(good.ok());
    const std::vector<unsigned char> file = good.value();

    // Replaces the mesh file and reports whether the object still comes back with a shape. A damaged file has to
    // leave the shape out: the alternative - reading as far as the bytes happen to go - is a smaller mesh that
    // nothing downstream can tell from the real one. An entry is never written over, so editing a package means
    // dropping the old entry first.
    const auto shapeSurvives = [&](const std::span<const unsigned char> bytes) {
        EXPECT_EQ(vfs.remove(std::filesystem::path(u8"geoms/mesh0.vmesh")), vn::io::IoError::Ok);
        EXPECT_EQ(vfs.addFile(std::filesystem::path(u8"geoms/mesh0.vmesh"), bytes), vn::io::IoError::Ok);
        auto loaded = io.loadPkg(vfs);
        EXPECT_NE(loaded, nullptr);
        if (loaded == nullptr) {
            return false;
        }
        auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
        if (t == nullptr || t->visuals().empty()) {
            return false;
        }
        return t->visuals()[0].shape() != nullptr;
    };

    EXPECT_TRUE(shapeSurvives(file)); // the package this test builds does load its mesh

    {
        std::vector<unsigned char> damaged = file;
        damaged[0]                         = 'X'; // not a mesh file at all
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        // The last four bytes are the file's last index: point it at a vertex the mesh does not have, and the claim the
        // header makes ("these indices belong to these vertices") no longer holds.
        std::vector<unsigned char> damaged = file;
        const std::uint32_t        wild    = 0xFFFFFFFFu;
        std::memcpy(damaged.data() + damaged.size() - sizeof(wild), &wild, sizeof(wild));
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged(file.begin(), file.end() - 12); // the index block is missing
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged              = file;
        const std::uint64_t        impossible_triangles = 5; // more than the file has room for
        std::memcpy(damaged.data() + 16, &impossible_triangles, sizeof(impossible_triangles));
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged = file;
        damaged.resize(file.size() + 12u); // bytes the header does not know about: the description is not the file
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged = file;
        std::uint16_t              flags   = 0;
        std::memcpy(&flags, damaged.data() + 6, sizeof(flags)); // the file carries this machine's own byte order
        flags |= 0x0100u;                                       // claims the other one
        std::memcpy(damaged.data() + 6, &flags, sizeof(flags));
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged = file;
        std::uint16_t              flags   = 0;
        std::memcpy(&flags, damaged.data() + 6, sizeof(flags));
        flags |= 0x0020u; // names a block this build has no name for, so its length cannot be worked out
        std::memcpy(damaged.data() + 6, &flags, sizeof(flags));
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged = file;
        const std::uint16_t        version = 9; // a version this build does not know
        std::memcpy(damaged.data() + 4, &version, sizeof(version));
        EXPECT_FALSE(shapeSurvives(damaged));
    }

    EXPECT_TRUE(shapeSurvives(file)); // and the refusal was the file's, not a state the package kept
}

TEST(PkgIOTest, IndexedMeshWithoutTexcoordsIsStoredAsASoup)
{
    // Binary STL has no indices, so a mesh that has no texture coordinates is written as one - which means shared vertices
    // become one copy per triangle. That is the trade: a standard file in exchange for a soup.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions(
        { vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 1.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setIndices({ 0u, 1u, 2u, 0u, 2u, 3u });
    ASSERT_EQ(mesh->vertexCount(), 4u);

    auto table = std::make_unique<RigidObject>(u8"table");
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const auto geoms = vfs.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 1u);
    EXPECT_EQ(geoms->front().name(), std::filesystem::path(u8"mesh0.stl"));
    EXPECT_EQ(geoms->front().size, 84u + 50u * 2u); // the STL prefix, then one fixed-size record per triangle

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    const auto* const soup = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    ASSERT_NE(soup, nullptr);           // a soup, not an indexed mesh, whatever went in
    EXPECT_EQ(soup->vertexCount(), 6u); // four vertices became six, because two of them are shared by both triangles
    EXPECT_EQ(soup->triangleCount(), 2u);
    // The corners stay in the order the triangles named them.
    EXPECT_FLOAT_EQ(soup->positions()[0].x, 0.0f);
    EXPECT_FLOAT_EQ(soup->positions()[3].x, 0.0f); // the shared v0, written again for the second triangle
    EXPECT_FLOAT_EQ(soup->positions()[5].y, 1.0f); // v3
}

TEST(PkgIOTest, DamagedStlFileIsRefused)
{
    auto table = std::make_unique<RigidObject>(u8"table");
    auto mesh  = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(1.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 1.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 0.0f, 0.0f),
                         vn::math::Vec3f(0.0f, 1.0f, 0.0f),
                         vn::math::Vec3f(1.0f, 1.0f, 0.0f) });
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const auto good = vfs.read(std::filesystem::path(u8"geoms/mesh0.stl"));
    ASSERT_TRUE(good.ok());
    const std::vector<unsigned char> file = good.value();
    ASSERT_EQ(file.size(), 84u + 50u * 2u);

    // Writes a triangle count into the prefix the way binary STL defines it, which is little-endian on every machine.
    const auto withCount = [&](std::uint32_t count) {
        std::vector<unsigned char> damaged = file;
        for (std::size_t byte = 0; byte < 4; ++byte) {
            damaged[80u + byte] = static_cast<unsigned char>((count >> (8u * byte)) & 0xFFu);
        }
        return damaged;
    };
    const auto shapeSurvives = [&](const std::span<const unsigned char> bytes) {
        EXPECT_EQ(vfs.remove(std::filesystem::path(u8"geoms/mesh0.stl")), vn::io::IoError::Ok);
        EXPECT_EQ(vfs.addFile(std::filesystem::path(u8"geoms/mesh0.stl"), bytes), vn::io::IoError::Ok);
        auto loaded = io.loadPkg(vfs);
        EXPECT_NE(loaded, nullptr);
        if (loaded == nullptr) {
            return false;
        }
        auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
        if (t == nullptr || t->visuals().empty()) {
            return false;
        }
        return t->visuals()[0].shape() != nullptr;
    };

    EXPECT_TRUE(shapeSurvives(file)); // the package this test builds does load its mesh

    {
        std::vector<unsigned char> damaged(file.begin(), file.end() - 10u); // the second triangle is cut short
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    EXPECT_FALSE(shapeSurvives(withCount(3))); // one triangle more than the file holds
    EXPECT_FALSE(shapeSurvives(withCount(0))); // a file without triangles holds no mesh
    {
        // Nothing but the prefix, and a count of zero: the length adds up to exactly what the count says, so only the
        // rule that a mesh file has at least one triangle can refuse this one.
        std::vector<unsigned char> damaged = withCount(0);
        damaged.resize(84u);
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        std::vector<unsigned char> damaged = file;
        damaged.resize(file.size() + 4u); // bytes the file's own count does not account for
        EXPECT_FALSE(shapeSurvives(damaged));
    }
    {
        // The text form of STL: its length is not what a binary file's count would make it, so it is refused rather than
        // read as bytes that happen to be there.
        const std::string text = "solid triangle\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nendloop\nendsolid\n";
        EXPECT_FALSE(shapeSurvives(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(text.data()), text.size())));
    }

    EXPECT_TRUE(shapeSurvives(file)); // and the refusal was the file's, not a state the package kept
}

TEST(PkgIOTest, TriangleSoupWithTexcoordsUsesTheSelfDescribingForm)
{
    // A soup has to take the self-describing form when it carries texture coordinates, and it has to come back as a soup:
    // this is the non-indexed half of that form, which nothing else in this file covers.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });

    auto table = std::make_unique<RigidObject>(u8"table");
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const auto geoms = vfs.list(std::filesystem::path(u8"geoms"));
    ASSERT_TRUE(geoms.ok());
    ASSERT_EQ(geoms->size(), 1u);
    EXPECT_EQ(geoms->front().name(), std::filesystem::path(u8"mesh0.vmesh"));
    EXPECT_EQ(geoms->front().size, 24u + 3u * 12u + 3u * 8u); // header + positions + texcoords, and no indices

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    const auto* const soup = dynamic_cast<const vn::models::TriangleMesh*>(t->visuals()[0].shape().get());
    ASSERT_NE(soup, nullptr);
    EXPECT_EQ(soup->vertexCount(), 3u);
    EXPECT_EQ(soup->triangleCount(), 1u);
    ASSERT_EQ(soup->texcoords().size(), 3u);
    EXPECT_FLOAT_EQ(soup->texcoords()[2].y, 1.0f);
}

/**
 * @brief Renames the mesh element a package's description carries.
 *
 * @param vfs The package to edit.
 * @param from The element name it has now.
 * @param to The element name to write.
 * @return true when the description was found and rewritten.
 */
bool retagMeshElement(vn::io::ZipArchive& vfs, const std::string& from, const std::string& to)
{
    const auto xml = vfs.read(std::filesystem::path(u8"workcell.xml"));
    if (!xml.ok()) {
        return false;
    }
    std::string text(xml->begin(), xml->end());
    const auto  at = text.find(from);
    if (at == std::string::npos) {
        return false;
    }
    text.replace(at, from.size(), to);
    const auto bytes = std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(text.data()), text.size());
    // An entry is never written over, so the description is dropped before it is written back.
    if (vfs.remove(std::filesystem::path(u8"workcell.xml")) != vn::io::IoError::Ok) {
        return false;
    }
    return vfs.addFile(std::filesystem::path(u8"workcell.xml"), bytes) == vn::io::IoError::Ok;
}

TEST(PkgIOTest, IndexedDescriptionOfAnStlFileIsRefused)
{
    // The element describes the file, and binary STL has no index block: an element that promises indices the file cannot
    // hold is refused rather than read as a soup behind the description's back.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });

    auto table = std::make_unique<RigidObject>(u8"table");
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);
    ASSERT_TRUE(retagMeshElement(vfs, "<triangle_mesh", "<indexed_triangle_mesh"));

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->visuals().size(), 1u);
    EXPECT_EQ(t->visuals()[0].shape(), nullptr);
}

TEST(PkgIOTest, IndexedDescriptionOfASoupVmeshIsRefused)
{
    // The same rule inside one form: the description says indexed, the file has no index block, so the two do not agree.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });

    auto table = std::make_unique<RigidObject>(u8"table");
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);
    ASSERT_TRUE(retagMeshElement(vfs, "<triangle_mesh", "<indexed_triangle_mesh"));

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->visuals().size(), 1u);
    EXPECT_EQ(t->visuals()[0].shape(), nullptr);
}

TEST(PkgIOTest, EditedMeshIsRefusedWhenThePackageIsFinallyWritten)
{
    // A ZIP records a content source and pulls it while the package is written, so a mesh edited between savePkg() and
    // the write is a mesh whose promised bytes are gone. Both forms have to refuse it instead of writing the old arrays.
    const auto refusedAfterEdit = [](const bool with_texcoords) {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
        if (with_texcoords) {
            mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });
        }

        auto table = std::make_unique<RigidObject>(u8"table");
        table->visuals().resize(1);
        table->visuals()[0].setShape(mesh);

        auto cell = std::make_unique<Workcell>();
        cell->addObject(std::move(table));

        vn::io::ZipArchive vfs;
        WorkcellIO         io;
        io.savePkg(*cell, vfs); // the source is handed over here, and pulled at write time

        // The mesh's edit contract: an edit replaces a stored array, and the holder reports it once the edit is done.
        // The package source holds the old buffers, so this revision is what tells it the mesh changed underneath.
        mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f),
                             vn::math::Vec3f(1.0f, 0.0f, 0.0f),
                             vn::math::Vec3f(0.0f, 1.0f, 0.0f),
                             vn::math::Vec3f(2.0f, 2.0f, 2.0f),
                             vn::math::Vec3f(3.0f, 2.0f, 2.0f),
                             vn::math::Vec3f(2.0f, 3.0f, 2.0f) });
        mesh->bumpRevision();

        return !vfs.toBytes().ok();
    };

    EXPECT_TRUE(refusedAfterEdit(false)) << "binary STL: the mesh was edited after it was handed over";
    EXPECT_TRUE(refusedAfterEdit(true)) << "self-describing form: the same, and it is the other source that refuses";
}

TEST(PkgIOTest, InconsistentMeshesAreRefused)
{
    // Two meshes the model lets you build but a file cannot hold: a normal array shorter than the positions, and an index
    // that names a vertex the mesh does not have. Both are refused rather than written without the offending array.
    const auto saveFails = [](const vn::sptr<vn::models::Mesh>& mesh) {
        auto table = std::make_unique<RigidObject>(u8"table");
        table->visuals().resize(1);
        table->visuals()[0].setShape(mesh);

        auto cell = std::make_unique<Workcell>();
        cell->addObject(std::move(table));

        vn::io::ZipArchive vfs;
        WorkcellIO         io;
        try {
            io.savePkg(*cell, vfs);
        }
        catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };

    {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
        mesh->setTexcoords(vn::models::Vec2fArray{ vn::math::Vec2f(0.0f, 0.0f), vn::math::Vec2f(1.0f, 0.0f), vn::math::Vec2f(0.0f, 1.0f) });
        // One normal too few for three vertices: the file would hold a normal array that says something else.
        mesh->setNormals(vn::models::Vec3fArray{ vn::math::Vec3f(0.0f, 0.0f, 1.0f), vn::math::Vec3f(0.0f, 0.0f, 1.0f) });
        EXPECT_TRUE(saveFails(mesh));
    }
    {
        auto mesh = vn::make_shared<vn::models::TriangleMesh>();
        mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
        mesh->setIndices(vn::models::UInt32Array{ 0u, 1u, 99u }); // 99 names no vertex
        EXPECT_TRUE(saveFails(mesh));
    }
}

TEST(PkgIOTest, StlEntryNamedInCapitalsIsReadAsStl)
{
    // The form is what the path says, and the case of an extension is not what anybody means by that: a file named
    // .STL is the same form as one named .stl.
    auto mesh = vn::make_shared<vn::models::TriangleMesh>();
    mesh->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });

    auto table = std::make_unique<RigidObject>(u8"table");
    table->visuals().resize(1);
    table->visuals()[0].setShape(mesh);

    auto cell = std::make_unique<Workcell>();
    cell->addObject(std::move(table));

    vn::io::ZipArchive vfs;
    WorkcellIO         io;
    io.savePkg(*cell, vfs);

    const std::string from = "geoms/mesh0.stl";
    const std::string to   = "geoms/MESH0.STL";
    const auto        xml  = vfs.read(std::filesystem::path(u8"workcell.xml"));
    const auto        stl  = vfs.read(std::filesystem::path(u8"geoms/mesh0.stl"));
    ASSERT_TRUE(xml.ok());
    ASSERT_TRUE(stl.ok());
    std::string text(xml->begin(), xml->end());
    ASSERT_NE(text.find(from), std::string::npos);
    text.replace(text.find(from), from.size(), to);
    ASSERT_EQ(vfs.addFile(std::filesystem::path(u8"geoms/MESH0.STL"), std::span<const unsigned char>(stl->data(), stl->size())), vn::io::IoError::Ok);
    ASSERT_EQ(vfs.remove(std::filesystem::path(u8"geoms/mesh0.stl")), vn::io::IoError::Ok);
    ASSERT_EQ(vfs.remove(std::filesystem::path(u8"workcell.xml")), vn::io::IoError::Ok);
    ASSERT_EQ(
        vfs.addFile(std::filesystem::path(u8"workcell.xml"), std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(text.data()), text.size())),
        vn::io::IoError::Ok);

    auto loaded = io.loadPkg(vfs);
    ASSERT_NE(loaded, nullptr);
    auto* const t = dynamic_cast<RigidObject*>(loaded->findObject(u8"table"));
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(t->visuals().size(), 1u);
    EXPECT_NE(t->visuals()[0].shape(), nullptr);
}

// A requested stop aborts a package read instead of loading it to the end; the kit that handed the token in reports
// the cancelled sentence rather than a file error.
TEST(PkgIOTest, ACancelledLoadStopsBeforeReading)
{
    const TempDir temp;
    const auto    file = temp.path() / "cell.rscell";

    auto cell = std::make_unique<Workcell>();
    cell->setName(u8"demo");
    cell->addObject(makeTableWithMesh());

    WorkcellIO io;
    io.savePkg(*cell, file);

    std::stop_source source;
    source.request_stop();
    EXPECT_THROW(io.loadPkg(file, source.get_token()), std::runtime_error);

    const auto device_file = temp.path() / "robot.rsdev";
    DeviceIO   device_io;
    auto       robot = makeRobot();
    device_io.savePkg(*robot, device_file);
    EXPECT_THROW(device_io.loadPkg(device_file, DeviceIO::LoadOptions{}, source.get_token()), std::runtime_error);
}
