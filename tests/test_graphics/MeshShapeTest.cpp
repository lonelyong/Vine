#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

#include <vine/Ptr.hpp>
#include <vine/Object.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Cone.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/PointCloud.hpp>
#include <vine/models/Primitive.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>

using vn::models::MixedMesh;
using vn::models::QuadMesh;
using vn::models::TriangleMesh;
using vn::math::Vec2f;
using vn::math::Vec3f;
using vn::math::Vec4f;

TEST(MeshShapeTest, AnIndexedMeshIsValidOnlyInWholeTriangles)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    EXPECT_FALSE(mesh->isValid()) << "a mesh with no vertices draws nothing and is not valid";
    EXPECT_EQ(mesh->triangleCount(), 0u);

    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0) });
    EXPECT_FALSE(mesh->hasIndices());
    EXPECT_TRUE(mesh->isValid()) << "three sequential vertices already form a triangle";
    EXPECT_EQ(mesh->triangleCount(), 1u);

    mesh->setIndices({ 0u, 1u });
    EXPECT_FALSE(mesh->isValid()) << "two indices do not name a triangle";

    mesh->setIndices({ 0u, 1u, 2u });
    EXPECT_TRUE(mesh->hasIndices());
    EXPECT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->triangleCount(), 1u);
    EXPECT_EQ(mesh->vertexCount(), 3u);

    mesh->setPositions({});
    mesh->setIndices({});
    EXPECT_FALSE(mesh->isValid());
    EXPECT_EQ(mesh->triangleCount(), 0u);
    EXPECT_EQ(mesh->vertexCount(), 0u);
}

TEST(MeshShapeTest, ANonIndexedMeshIsValidOnlyInWholeTriangles)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    EXPECT_FALSE(mesh->isValid());
    EXPECT_EQ(mesh->triangleCount(), 0u);

    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0) });
    EXPECT_FALSE(mesh->hasIndices());
    EXPECT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->triangleCount(), 1u);
    EXPECT_EQ(mesh->vertexCount(), 3u);

    // The soup stores three consecutive vertices per triangle, so a vertex array that is not a multiple of three
    // cannot be drawn as triangles - it is not silently rounded down.
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0), Vec3f(1, 1, 0) });
    EXPECT_FALSE(mesh->isValid());

    mesh->setPositions({});
    EXPECT_FALSE(mesh->isValid());
    EXPECT_EQ(mesh->triangleCount(), 0u);
}

TEST(MeshShapeTest, QuadMeshUsesFourCornersAndTriangulates)
{
    auto mesh = vn::make_shared<QuadMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0) });
    mesh->setIndices({ 0u, 1u, 2u, 3u });

    ASSERT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->quadCount(), 1u);
    const auto triangle_mesh = mesh->toTriangleMesh();
    ASSERT_TRUE(triangle_mesh->isValid());
    EXPECT_EQ(triangle_mesh->triangleCount(), 2u);
    EXPECT_EQ(vn::models::UInt32Array(triangle_mesh->indices().begin(), triangle_mesh->indices().end()),
              (vn::models::UInt32Array{ 0u, 1u, 2u, 0u, 2u, 3u }));
    ASSERT_EQ(triangle_mesh->vertexCount(), mesh->vertexCount());
    EXPECT_EQ(triangle_mesh->positions()[2], mesh->positions()[2]);
}

TEST(MeshShapeTest, QuadMeshConvertsSequentialCorners)
{
    auto mesh = vn::make_shared<QuadMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0) });

    ASSERT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->vertexCount(), 4u);
    EXPECT_EQ(mesh->quadCount(), 1u);
    EXPECT_FALSE(mesh->hasIndices()) << "corners without an index array are sequential";
    EXPECT_TRUE(mesh->computeAabb().isValid());

    const auto triangle_mesh = mesh->toTriangleMesh();
    ASSERT_TRUE(triangle_mesh->isValid());
    EXPECT_EQ(vn::models::UInt32Array(triangle_mesh->indices().begin(), triangle_mesh->indices().end()),
              (vn::models::UInt32Array{ 0u, 1u, 2u, 0u, 2u, 3u }));

    mesh->setPositions({});
    EXPECT_EQ(mesh->vertexCount(), 0u);
    EXPECT_FALSE(mesh->aabb().isValid()) << "the cached box goes with the vertices it described";
    EXPECT_FALSE(mesh->isValid());
}

TEST(MeshShapeTest, QuadMeshRequiresWholeFacesOfFourCorners)
{
    auto mesh = vn::make_shared<QuadMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(2, 0, 0) });
    EXPECT_FALSE(mesh->isValid()) << "five corners are not whole quads";
    EXPECT_THROW((void)mesh->toTriangleMesh(), std::invalid_argument);

    mesh->setIndices({ 0u, 1u, 2u, 9u });
    EXPECT_FALSE(mesh->isValid()) << "an index past the last vertex is not a face";
}

TEST(MeshShapeTest, MixedMeshValidatesOffsetsAndConvertsToTriangleMesh)
{
    auto mesh = vn::make_shared<MixedMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(-1, 0, 0) });
    mesh->setFaceOffsets({ 0u, 4u, 5u });
    EXPECT_FALSE(mesh->isValid()) << "the second face has fewer than three corners";

    mesh->setFaceOffsets({ 0u, 4u, 3u, 5u });
    EXPECT_FALSE(mesh->isValid()) << "offsets must be nondecreasing and end at the corner count";
    EXPECT_THROW((void)mesh->toTriangleMesh(), std::invalid_argument);

    mesh->setFaceOffsets({ 0u, 5u });
    ASSERT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->faceCount(), 1u);
    const auto triangle_mesh = mesh->toTriangleMesh();
    ASSERT_TRUE(triangle_mesh->isValid());
    EXPECT_EQ(triangle_mesh->triangleCount(), 3u);
    EXPECT_EQ(vn::models::UInt32Array(triangle_mesh->indices().begin(), triangle_mesh->indices().end()),
              (vn::models::UInt32Array{ 0u, 1u, 2u, 0u, 2u, 3u, 0u, 3u, 4u }));

    vn::sptr<vn::Buffer<std::uint32_t>> shared_offsets = vn::make_shared<vn::Buffer<std::uint32_t>>(vn::models::UInt32Array{ 0u, 5u });
    mesh->setFaceOffsets(shared_offsets);
    EXPECT_EQ(mesh->faceOffsetsBuffer().get(), shared_offsets.get());
    EXPECT_EQ(vn::models::UInt32Array(mesh->faceOffsets().begin(), mesh->faceOffsets().end()),
              (vn::models::UInt32Array{ 0u, 5u }));
}

TEST(MeshShapeTest, MixedMeshWithSeveralFacesConvertsEveryFace)
{
    auto mesh = vn::make_shared<MixedMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(-1, 0, 0) });
    mesh->setIndices({ 0u, 1u, 2u, 0u, 1u, 2u, 3u, 0u, 1u, 2u, 3u, 4u });
    mesh->setFaceOffsets({ 0u, 3u, 7u, 12u });

    ASSERT_TRUE(mesh->isValid());
    EXPECT_EQ(mesh->faceCount(), 3u);
    const auto triangle_mesh = mesh->toTriangleMesh();
    ASSERT_TRUE(triangle_mesh->isValid());
    EXPECT_EQ(triangle_mesh->triangleCount(), 1u + 2u + 3u) << "a triangle, a quad and a pentagon fan out";
}

TEST(MeshShapeTest, AnAttributeHangsOffTheSharedStorageNotTheCaller)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0) });
    mesh->setIndices({ 0u, 1u, 2u });

    // A setter takes the array by value and moves it into a buffer, so the caller's copy going out of scope leaves the
    // mesh reading its own storage.
    vn::models::Vec4fArray colors{ Vec4f(1, 0, 0, 1), Vec4f(0, 1, 0, 1), Vec4f(0, 0, 1, 1) };
    mesh->setColors(colors);
    colors.clear();
    EXPECT_EQ(mesh->colors().size(), 3u);
    EXPECT_FLOAT_EQ(mesh->colors()[2].z, 1.0f);

    // Every attribute is optional and independent: stating one states nothing about the others.
    EXPECT_TRUE(mesh->normals().empty());
    EXPECT_TRUE(mesh->texcoords().empty());

    // An empty array REMOVES an attribute: "no colours" and "an empty colour array" are one state.
    mesh->setColors({});
    EXPECT_TRUE(mesh->colors().empty());
}

TEST(MeshShapeTest, EmptyArraysClearEveryChannelAndTheBox)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(2, 0, 0), Vec3f(0, 2, 0) });
    mesh->setIndices({ 0u, 1u, 2u });
    mesh->setNormals({ Vec3f(0, 0, 1), Vec3f(0, 0, 1), Vec3f(0, 0, 1) });
    mesh->setTexcoords({ Vec2f(0, 0), Vec2f(1, 0), Vec2f(0, 1) });
    mesh->setColors({ Vec4f(1, 1, 1, 1), Vec4f(1, 1, 1, 1), Vec4f(1, 1, 1, 1) });
    ASSERT_TRUE(mesh->computeAabb().isValid()) << "three vertices have a box";

    mesh->setPositions({});
    mesh->setIndices({});
    mesh->setNormals({});
    mesh->setTexcoords({});
    mesh->setColors({});

    EXPECT_TRUE(mesh->positions().empty());
    EXPECT_TRUE(mesh->normals().empty());
    EXPECT_TRUE(mesh->texcoords().empty());
    EXPECT_TRUE(mesh->colors().empty());
    EXPECT_EQ(mesh->triangleCount(), 0u) << "the index array goes with the vertices it named";
    EXPECT_FALSE(mesh->aabb().isValid()) << "the cached box described vertices that are gone";
    EXPECT_FALSE(mesh->isValid()) << "a mesh without vertices is not drawable, whatever its index array says";
}

TEST(MeshShapeTest, TheCachedBoxFollowsTheVertices)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0) });
    ASSERT_TRUE(mesh->computeAabb().isValid());
    EXPECT_FLOAT_EQ(mesh->aabb().max().x, 1.0f);

    // Replacing the positions moves the box, so the cache must not survive it.
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(4, 0, 0), Vec3f(0, 1, 0) });
    EXPECT_FALSE(mesh->aabb().isValid()) << "the cached box described the vertices as they were";
    EXPECT_FLOAT_EQ(mesh->computeAabb().max().x, 4.0f);
}

TEST(MeshShapeTest, ChannelSettersAnnounceTheirOwnRevision)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    const vn::models::Vec3fArray triangle{ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(0, 1, 0) };
    EXPECT_EQ(mesh->revision(), 0u);

    mesh->setPositions(triangle);
    EXPECT_EQ(mesh->revision(), 1u) << "installing a channel announces itself";
    EXPECT_EQ(mesh->positionsBuffer()->revision(), 0u) << "a replaced buffer is a new buffer, not an edited one";

    const auto positions = mesh->positionsBuffer();
    mesh->setPositions(triangle);
    EXPECT_EQ(mesh->revision(), 1u) << "re-stating the same array is a no-op";
    EXPECT_EQ(mesh->positionsBuffer().get(), positions.get()) << "the no-op keeps the buffer a geometry shares";

    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(2, 0, 0), Vec3f(0, 1, 0) });
    EXPECT_EQ(mesh->revision(), 2u);
    mesh->setIndices({ 0u, 1u, 2u });
    EXPECT_EQ(mesh->revision(), 3u);
    mesh->setIndices({ 0u, 1u, 2u });
    EXPECT_EQ(mesh->revision(), 3u);
    mesh->setNormals({ Vec3f(0, 0, 1), Vec3f(0, 0, 1), Vec3f(0, 0, 1) });
    EXPECT_EQ(mesh->revision(), 4u);
    mesh->setNormals({ Vec3f(0, 0, 1), Vec3f(0, 0, 1), Vec3f(0, 0, 1) });
    EXPECT_EQ(mesh->revision(), 4u);
    mesh->setTexcoords({ Vec2f(0, 0), Vec2f(1, 0), Vec2f(0, 1) });
    EXPECT_EQ(mesh->revision(), 5u);
    mesh->setColors({ Vec4f(1, 0, 0, 1), Vec4f(0, 1, 0, 1), Vec4f(0, 0, 1, 1) });
    EXPECT_EQ(mesh->revision(), 6u);

    // Cache writes are not content changes.
    (void)mesh->computeAabb();
    EXPECT_EQ(mesh->revision(), 6u) << "computing the cached box is not an edit";
    ASSERT_TRUE(mesh->buildBvh());
    EXPECT_EQ(mesh->revision(), 6u) << "building the cached tree is not an edit";

    // The name is diagnostics, not content.
    mesh->setName(u8"renamed");
    EXPECT_EQ(mesh->revision(), 6u);

    // Explicit reports remain the escape hatch and stay monotonic.
    mesh->bumpRevision();
    EXPECT_EQ(mesh->revision(), 7u);
    mesh->setRevision(11u);
    EXPECT_EQ(mesh->revision(), 11u);
    EXPECT_THROW(mesh->setRevision(10u), std::invalid_argument);
    EXPECT_EQ(mesh->revision(), 11u);
    mesh->setColors({ Vec4f(1, 0, 0, 1) });
    EXPECT_EQ(mesh->revision(), 12u) << "a setter bumps from whatever an explicit report left";
}

TEST(MeshShapeTest, BufferAdoptionIsValidatedAndAnnouncesItself)
{
    auto mesh = vn::make_shared<TriangleMesh>();
    EXPECT_THROW(mesh->setPositionsBuffer(nullptr), std::invalid_argument);
    EXPECT_THROW(mesh->setPositionsBuffer(vn::make_shared<vn::Buffer<float>>(std::vector<float>(4u, 0.0f))), std::invalid_argument);
    EXPECT_THROW(mesh->setNormalsBuffer(nullptr), std::invalid_argument);
    EXPECT_THROW(mesh->setTexcoordsBuffer(vn::make_shared<vn::Buffer<float>>(std::vector<float>(3u, 0.0f))), std::invalid_argument);
    EXPECT_THROW(mesh->setColorsBuffer(vn::make_shared<vn::Buffer<float>>(std::vector<float>(3u, 0.0f))), std::invalid_argument);

    const auto positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f });
    mesh->setPositionsBuffer(positions);
    EXPECT_EQ(mesh->revision(), 1u);
    EXPECT_EQ(mesh->positionsBuffer().get(), positions.get());
    mesh->setPositionsBuffer(positions);
    EXPECT_EQ(mesh->revision(), 1u) << "adopting the same buffer again is a no-op";

    // A different handle is a new channel value even if its bytes agree: that handle is what a geometry shares.
    const auto same_content = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f });
    (void)mesh->computeAabb();
    mesh->setPositionsBuffer(same_content);
    EXPECT_EQ(mesh->revision(), 2u);
    EXPECT_EQ(mesh->positionsBuffer().get(), same_content.get());
    EXPECT_FALSE(mesh->aabb().isValid()) << "a new positions handle clears the derived box";
}

TEST(MeshShapeTest, MixedMeshOffsetsAnnounceTheirOwnRevision)
{
    auto mesh = vn::make_shared<MixedMesh>();
    mesh->setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Vec3f(0, 1, 0), Vec3f(-1, 0, 0) });
    mesh->setFaceOffsets({ 0u, 5u });
    const std::uint64_t after_offsets = mesh->revision();
    mesh->setFaceOffsets({ 0u, 5u });
    EXPECT_EQ(mesh->revision(), after_offsets) << "an equal offset array is a no-op";

    const auto shared = vn::make_shared<vn::Buffer<std::uint32_t>>(vn::models::UInt32Array{ 0u, 5u });
    mesh->setFaceOffsets(shared);
    EXPECT_EQ(mesh->revision(), after_offsets + 1u) << "a new handle is a topology change";
    mesh->setFaceOffsets(shared);
    EXPECT_EQ(mesh->revision(), after_offsets + 1u) << "adopting the same handle is a no-op";
}

TEST(MeshShapeTest, PrimitiveAndPointCloudSettersAnnounceTheirOwnRevision)
{
    vn::models::Box box;
    EXPECT_EQ(box.revision(), 0u);
    box.setWidth(2.0f);
    EXPECT_EQ(box.revision(), 1u);
    box.setWidth(2.0f);
    EXPECT_EQ(box.revision(), 1u) << "re-stating the same extent is a no-op";
    box.setHeight(3.0f);
    box.setDepth(4.0f);
    EXPECT_EQ(box.revision(), 3u);
    box.setName(u8"box");
    EXPECT_EQ(box.revision(), 3u) << "a name is diagnostics, not content";

    vn::models::Cone cone;
    cone.setRadius(2.0f);
    cone.setHeight(3.0f);
    EXPECT_EQ(cone.revision(), 2u);
    vn::models::Cylinder cylinder;
    cylinder.setRadius(2.0f);
    cylinder.setHeight(3.0f);
    EXPECT_EQ(cylinder.revision(), 2u);
    vn::models::Sphere sphere;
    sphere.setRadius(2.0f);
    EXPECT_EQ(sphere.revision(), 1u);
    vn::models::Ellipsoid ellipsoid;
    ellipsoid.setRadiusX(2.0f);
    ellipsoid.setRadiusY(3.0f);
    ellipsoid.setRadiusZ(4.0f);
    EXPECT_EQ(ellipsoid.revision(), 3u);

    vn::models::PointCloud cloud;
    cloud.setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0) });
    EXPECT_EQ(cloud.revision(), 1u);
    const auto positions = cloud.positionsBuffer();
    cloud.setPositions({ Vec3f(0, 0, 0), Vec3f(1, 0, 0) });
    EXPECT_EQ(cloud.revision(), 1u) << "re-stating the same points is a no-op";
    EXPECT_EQ(cloud.positionsBuffer().get(), positions.get());
    (void)cloud.computeAabb();
    EXPECT_EQ(cloud.revision(), 1u) << "computing the cached box is not an edit";
    cloud.setNormals({ Vec3f(0, 0, 1), Vec3f(0, 0, 1) });
    EXPECT_EQ(cloud.revision(), 2u);
    cloud.setColors({ Vec4f(1, 1, 1, 1), Vec4f(1, 1, 1, 1) });
    EXPECT_EQ(cloud.revision(), 3u);
    cloud.setName(u8"points");
    EXPECT_EQ(cloud.revision(), 3u);
}

TEST(MeshShapeTest, EveryMeshTypeReportsItsOwnClassAndFamily)
{
    // The tag is written once by the construction chain, so a consumer that dispatches on the closed set (an
    // exporter, a UI row) gets the class, and a consumer that groups shapes gets the branch it is in.
    const auto triangles = vn::make_shared<TriangleMesh>();
    const auto quads     = vn::make_shared<QuadMesh>();
    const auto mixed     = vn::make_shared<MixedMesh>();

    EXPECT_EQ(triangles->shapeType(), vn::models::ShapeType::TriangleMesh);
    EXPECT_EQ(quads->shapeType(), vn::models::ShapeType::QuadMesh);
    EXPECT_EQ(mixed->shapeType(), vn::models::ShapeType::MixedMesh);

    EXPECT_EQ(triangles->shapeFamily(), vn::models::ShapeFamily::Mesh);
    EXPECT_EQ(quads->shapeFamily(), vn::models::ShapeFamily::Mesh);
    EXPECT_EQ(mixed->shapeFamily(), vn::models::ShapeFamily::Mesh);
}

TEST(MeshShapeTest, LineMeshReportsIndependentSegments)
{
    auto line = vn::make_shared<vn::models::LineMesh>();
    line->setPositions({ vn::math::Vec3f(0.0f, 0.0f, 0.0f), vn::math::Vec3f(1.0f, 0.0f, 0.0f), vn::math::Vec3f(0.0f, 1.0f, 0.0f) });
    line->setIndices({ 0u, 1u, 1u, 2u });
    ASSERT_TRUE(line->isValid());
    EXPECT_EQ(line->shapeType(), vn::models::ShapeType::LineMesh);
    EXPECT_EQ(line->shapeFamily(), vn::models::ShapeFamily::Mesh);
    EXPECT_EQ(line->triangleCount(), 0u);
    EXPECT_EQ(line->segmentCount(), 2u);
    const auto corners = line->segmentAt(1u);
    ASSERT_TRUE(corners);
    EXPECT_EQ((*corners)[0], 1u);
    EXPECT_EQ((*corners)[1], 2u);
    EXPECT_FALSE(line->segmentAt(2u));

    line->setIndices({ 0u, 1u, 2u });
    EXPECT_FALSE(line->isValid()) << "a line list holds whole pairs";
}
