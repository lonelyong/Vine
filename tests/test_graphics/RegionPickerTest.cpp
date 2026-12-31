#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Picker.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/Topology.hpp>

namespace
{

using vn::sptr;
using vn::math::Rect2d;
using vn::math::Vec2d;
using vn::math::Vec2i;
using vn::math::Vec3d;

constexpr int kExtent = 400;

double pixelX(double ndc_x)
{
    return ((ndc_x + 1.0) * 0.5) * kExtent - 0.5;
}

double pixelY(double ndc_y)
{
    return ((1.0 - ndc_y) * 0.5) * kExtent - 0.5;
}

Rect2d ndcRect(double x0, double y0, double x1, double y1)
{
    return Rect2d(pixelX(x0), pixelY(y1), pixelX(x1), pixelY(y0));
}

sptr<vn::graphics::Geometry> makeQuad(double x0, double x1, double y0, double y1, const vn::String& name, float z = 0.0F)
{
    const auto f = [](double value) { return static_cast<float>(value); };
    std::vector<float> positions{
        f(x0), f(y0), z,
        f(x1), f(y0), z,
        f(x0), f(y1), z,
        f(x1), f(y1), z,
    };
    std::vector<std::uint32_t> indices{ 0U, 1U, 3U, 0U, 3U, 2U };
    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::move(positions)));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(
      vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->setPrimitive(0U, std::move(primitive));
    geometry->setName(name);
    return geometry;
}

sptr<vn::graphics::Camera> makeOrthoCamera()
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    camera->setOrthographic(-1.0, 1.0, -1.0, 1.0, 0.1, 100.0);
    camera->setAspect(1.0);
    return camera;
}

sptr<vn::graphics::Camera> makePerspectiveCamera()
{
    auto camera = vn::make_shared<vn::graphics::Camera>();
    camera->lookAt(Vec3d(0.0, 0.0, 5.0), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    camera->setPerspective(45.0, 0.1, 100.0);
    camera->setAspect(1.0);
    return camera;
}

} // namespace

TEST(RegionPickerTest, ReportsIntersectingAndContainedTrianglesInDeterministicOrder)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    auto quad = makeQuad(-0.25, 0.25, -0.25, 0.25, u8"quad");
    root->addChild(quad);

    const auto camera = makeOrthoCamera();
    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(kExtent, kExtent));

    const std::vector<vn::graphics::RegionGeometryResult> contained = picker.pickRegion(ndcRect(-0.5, -0.5, 0.5, 0.5));
    ASSERT_EQ(contained.size(), 1U);
    EXPECT_EQ(contained[0].geometry, quad);
    EXPECT_TRUE(contained[0].fullyContained);
    ASSERT_EQ(contained[0].triangles.size(), 2U);
    for (std::size_t index = 0u; index < contained[0].triangles.size(); ++index) {
        EXPECT_EQ(contained[0].triangles[index].primitiveIndex, 0U);
        EXPECT_EQ(contained[0].triangles[index].instanceIndex, std::numeric_limits<std::uint32_t>::max());
        EXPECT_EQ(contained[0].triangles[index].triangleIndex, index);
        EXPECT_TRUE(contained[0].triangles[index].contained);
    }

    // A rectangle cutting through the quad keeps the intersecting triangles but cannot contain the leaf.
    const std::vector<vn::graphics::RegionGeometryResult> crossing = picker.pickRegion(ndcRect(-0.5, -0.5, 0.0, 0.5));
    ASSERT_EQ(crossing.size(), 1U);
    EXPECT_FALSE(crossing[0].fullyContained);
    ASSERT_FALSE(crossing[0].triangles.empty());
    EXPECT_TRUE(std::all_of(crossing[0].triangles.begin(), crossing[0].triangles.end(),
                            [](const vn::graphics::RegionTriangleResult& hit) { return !hit.contained; }));

    // A finite zero-axis rectangle is a closed line: Crossing sees the triangles it touches, Enclosed cannot contain them.
    const Rect2d line(pixelX(0.0), pixelY(0.2), pixelX(0.0), pixelY(-0.2));
    const std::vector<vn::graphics::RegionGeometryResult> line_hits = picker.pickRegion(line);
    ASSERT_EQ(line_hits.size(), 1U);
    EXPECT_FALSE(line_hits[0].fullyContained);
    ASSERT_FALSE(line_hits[0].triangles.empty());
    EXPECT_TRUE(std::all_of(line_hits[0].triangles.begin(), line_hits[0].triangles.end(),
                            [](const vn::graphics::RegionTriangleResult& hit) { return !hit.contained; }));

    // Non-finite and inverted rectangles have no region to ask about.
    const double quiet_nan = std::numeric_limits<double>::quiet_NaN();
    EXPECT_TRUE(picker.pickRegion(Rect2d(quiet_nan, 0.0, 10.0, 10.0)).empty());
    EXPECT_TRUE(picker.pickRegion(Rect2d(10.0, 10.0, 0.0, 0.0)).empty());
}

TEST(RegionPickerTest, ClipsTheNearPlaneAndNeverContainsABehindCameraTriangle)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);

    // One vertex behind the camera (world z = 5.5, eye at z = 5), two in front.
    auto positions = vn::make_shared<vn::Buffer<float>>(std::vector<float>{ -0.4F, -0.4F, 0.0F,
                                                                             0.4F,  -0.4F, 0.0F,
                                                                             0.0F,  0.4F,  5.5F });
    auto geometry  = vn::make_shared<vn::graphics::Geometry>();
    geometry->setPositions(positions);
    root->addChild(geometry);

    const auto camera = makePerspectiveCamera();
    const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(kExtent, kExtent));
    const std::vector<vn::graphics::RegionGeometryResult> hits =
      picker.pickRegion(ndcRect(-1.0, -1.0, 1.0, 1.0));
    ASSERT_EQ(hits.size(), 1U);
    EXPECT_FALSE(hits[0].fullyContained);
    ASSERT_FALSE(hits[0].triangles.empty());
    EXPECT_FALSE(hits[0].triangles[0].contained);

    // A triangle wholly behind the near plane is clipped away entirely.
    scene.setRoot(nullptr);
    auto behind_root = vn::make_shared<vn::graphics::Group>();
    behind_root->addChild(makeQuad(-0.4, 0.4, -0.4, 0.4, u8"behind", 5.5F));
    scene.setRoot(behind_root);
    EXPECT_TRUE(picker.pickRegion(ndcRect(-1.0, -1.0, 1.0, 1.0)).empty());
}

TEST(RegionPickerTest, SupportsOrthographicAndPerspectiveContainedTriangles)
{
    for (const bool perspective : { false, true }) {
        vn::graphics::Scene scene;
        auto                root = vn::make_shared<vn::graphics::Group>();
        scene.setRoot(root);
        auto quad = makeQuad(-0.1, 0.1, -0.1, 0.1, u8"quad");
        root->addChild(quad);

        auto camera = perspective ? makePerspectiveCamera() : makeOrthoCamera();
        const vn::graphics::Picker picker(camera.get(), &scene, Vec2i(kExtent, kExtent));
        const auto hits = picker.pickRegion(ndcRect(-0.8, -0.8, 0.8, 0.8));
        ASSERT_EQ(hits.size(), 1U) << (perspective ? "perspective" : "orthographic");
        EXPECT_TRUE(hits[0].fullyContained);
        ASSERT_EQ(hits[0].triangles.size(), 2U);
    }
}

TEST(RegionPickerTest, UsesPresentedSnapshotExtentLayersVisibilityAndInstances)
{
    vn::graphics::Scene scene;
    auto                root = vn::make_shared<vn::graphics::Group>();
    scene.setRoot(root);
    root->addChild(makeQuad(-0.75, -0.25, -0.25, 0.25, u8"left"));
    root->addChild(makeQuad(0.25, 0.75, -0.25, 0.25, u8"right"));

    auto live = vn::make_shared<vn::graphics::Camera>();
    live->lookAt(Vec3d(-0.5, 0.0, 5.0), Vec3d(-0.5, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    live->setPerspective(45.0, 0.1, 100.0);
    live->setAspect(1.0);
    auto picture = vn::make_shared<vn::graphics::Camera>();
    picture->lookAt(Vec3d(0.5, 0.0, 5.0), Vec3d(0.5, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    picture->setPerspective(45.0, 0.1, 100.0);
    picture->setAspect(1.0);

    // Presented picture wins over the moved live camera, and the same pixel's pick agrees.
    const vn::graphics::Picker aimed(live.get(), &scene, Vec2i(kExtent, kExtent),
                                     vn::graphics::CameraSnapshot::of(*picture));
    const auto hits = aimed.pickRegion(Rect2d(kExtent * 0.5 - 50.0, kExtent * 0.5 - 50.0,
                                              kExtent * 0.5 + 50.0, kExtent * 0.5 + 50.0));
    ASSERT_EQ(hits.size(), 1U);
    EXPECT_EQ(hits[0].geometry->name(), u8"right");
    EXPECT_EQ(aimed.pick(kExtent * 0.5 - 0.5, kExtent * 0.5 - 0.5).geometry, hits[0].geometry);

    // The extent is the events' own unit: doubling both coordinates picks the same geometry.
    const vn::graphics::Picker doubled(live.get(), &scene, Vec2i(kExtent * 2, kExtent * 2),
                                       vn::graphics::CameraSnapshot::of(*picture));
    const auto doubled_hits = doubled.pickRegion(
      Rect2d(kExtent - 100.0, kExtent - 100.0, kExtent + 100.0, kExtent + 100.0));
    ASSERT_EQ(doubled_hits.size(), 1U);
    EXPECT_EQ(doubled_hits[0].geometry->name(), u8"right");

    // Layer mask excludes an overlay layer exactly as pick() does.
    auto overlay_state = vn::make_shared<vn::graphics::StateNode>();
    overlay_state->setLayers(1U << 5);
    overlay_state->addChild(makeQuad(-0.75, -0.25, -0.25, 0.25, u8"overlay", 0.5F));
    root->addChild(overlay_state);
    const vn::graphics::Picker masked(live.get(), &scene, Vec2i(kExtent, kExtent),
                                      vn::graphics::CameraSnapshot::of(*live));
    const Rect2d left_rect = ndcRect(-0.95, -0.4, -0.05, 0.4);
    const auto   with_overlay = masked.pickRegion(left_rect);
    ASSERT_GE(with_overlay.size(), 1U);
    const auto without_overlay = masked.pickRegion(left_rect, vn::graphics::kAllLayers & ~(1U << 5));
    ASSERT_EQ(without_overlay.size(), 1U);
    EXPECT_EQ(without_overlay[0].geometry->name(), u8"left");

    // A hidden node and a fully faded node contribute nothing.
    auto hidden = vn::make_shared<vn::graphics::MatrixTransform>();
    hidden->setMatrix(vn::math::translate(0.0, 0.0, 0.0));
    hidden->setVisible(false);
    hidden->addChild(makeQuad(0.25, 0.75, -0.25, 0.25, u8"hidden"));
    root->addChild(hidden);
    scene.setRoot(nullptr);
    auto visibility_root = vn::make_shared<vn::graphics::Group>();
    visibility_root->addChild(hidden);
    visibility_root->addChild(makeQuad(-0.25, 0.25, -0.25, 0.25, u8"visible"));
    scene.setRoot(visibility_root);
    const auto visible_hits =
      vn::graphics::Picker(live.get(), &scene, Vec2i(kExtent, kExtent)).pickRegion(ndcRect(-1.0, -0.5, 1.0, 0.5));
    ASSERT_EQ(visible_hits.size(), 1U);
    EXPECT_EQ(visible_hits[0].geometry->name(), u8"visible");

    // Instances are reported with their instance index and all drawn instances must be contained for the leaf.
    vn::graphics::Scene instance_scene;
    auto                 instance_root = vn::make_shared<vn::graphics::Group>();
    instance_scene.setRoot(instance_root);
    auto                 instanced = makeQuad(-0.1, 0.1, -0.1, 0.1, u8"instanced");
    std::vector<float>   matrices(32, 0.0F);
    const auto           identity = [&matrices](const std::size_t base) {
        matrices[base + 0u]  = 1.0F;
        matrices[base + 5u]  = 1.0F;
        matrices[base + 10u] = 1.0F;
        matrices[base + 15u] = 1.0F;
    };
    // Matrix is column-major 16 floats; the second instance translates x by -0.5.
    identity(0u);
    identity(16u);
    matrices[16u + 12u] = -0.5F;
    vn::graphics::Primitive primitive = *instanced->primitive(0U);
    primitive.setInstanceTransforms(vn::BufferSlice<float>::whole(
      vn::make_shared<vn::Buffer<float>>(std::move(matrices))));
    instanced->setPrimitive(0U, std::move(primitive));
    instance_root->addChild(instanced);
    const auto instance_camera = makeOrthoCamera();
    const auto instance_hits =
      vn::graphics::Picker(instance_camera.get(), &instance_scene, Vec2i(kExtent, kExtent)).pickRegion(ndcRect(-1.0, -1.0, 1.0, 1.0));
    ASSERT_EQ(instance_hits.size(), 1U);
    EXPECT_TRUE(instance_hits[0].fullyContained);
    ASSERT_EQ(instance_hits[0].triangles.size(), 4U);
    EXPECT_EQ(instance_hits[0].triangles[0].instanceIndex, 0U);
    EXPECT_EQ(instance_hits[0].triangles[2].instanceIndex, 1U);
}
